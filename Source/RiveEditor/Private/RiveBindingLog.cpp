// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveBindingLog.h"

#include "Engine/FontFace.h"
#include "Engine/Texture.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Logs/RiveEditorLog.h"
#include "Rive/RiveArtboard.h"
#include "Rive/RiveExternalFont.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SListView.h"

#define LOCTEXT_NAMESPACE "RiveBindingLog"

namespace RiveBindingLogPrivate
{
// How long repeated edits of one value keep updating one line, and how long
// an edit waits for Rive to echo it back.
constexpr double MergeSeconds = 1.0;
// The most lines the tab keeps. The Output Log has every one.
constexpr int32 MaxEntries = 5000;
constexpr double EchoSeconds = 5.0;

// An asset by its package path, so two assets with the same name in
// different folders log, and compare, as different values.
FString GetAssetText(const UObject* Asset)
{
  return Asset ? Asset->GetPackage()->GetName() : TEXT("none");
}

// The shortest text that reads back as the same float, so 1e-7 doesn't log as
// 0 and 0.1 doesn't log as 0.100000001.
FString GetNumberText(float Value)
{
  FString Text;
  for (int32 Digits = 6; Digits <= 9; ++Digits)
  {
    Text = FString::Printf(TEXT("%.*g"), Digits, Value);
    if (FCString::Atof(*Text) == Value)
    {
      break;
    }
  }
  return Text;
}

FString GetValueText(
    const URiveViewModel* ViewModel,
    const FRivePropertyData& Property)
{
  const FString& Name = Property.Name;
  auto GetObject = [ViewModel, &Name]() -> UObject* {
    const FObjectProperty* Field = ViewModel->FindRiveProperty<FObjectProperty>(
        Name);
    return Field ? Field->GetObjectPropertyValue_InContainer(ViewModel)
                 : nullptr;
  };
  switch (Property.Type)
  {
    case ERiveDataType::String:
    {
      FString Value;
      ViewModel->GetStringValue(Name, Value);
      return FString::Printf(TEXT("\"%s\""), *Value);
    }
    case ERiveDataType::Number:
    {
      float Value = 0.f;
      ViewModel->GetNumberValue(Name, Value);
      return GetNumberText(Value);
    }
    case ERiveDataType::Boolean:
    {
      bool Value = false;
      ViewModel->GetBoolValue(Name, Value);
      return Value ? TEXT("true") : TEXT("false");
    }
    case ERiveDataType::Color:
    {
      // The view model holds Rive's sRGB components as they are.
      FLinearColor Value;
      ViewModel->GetColorValue(Name, Value);
      return TEXT("#") + Value.ToFColor(false).ToHex();
    }
    case ERiveDataType::EnumType:
    {
      FString Value;
      ViewModel->GetEnumValue(Name, Value);
      return Value;
    }
    case ERiveDataType::AssetImage:
    {
      const UObject* Image = GetObject();
      return GetAssetText(Image);
    }
    case ERiveDataType::AssetFont:
    {
      const URiveExternalFont* Font = Cast<URiveExternalFont>(GetObject());
      const UFontFace* Face = Font ? Font->GetFontFace() : nullptr;
      return GetAssetText(Face);
    }
    case ERiveDataType::Artboard:
    {
      const URiveArtboard* Artboard = Cast<URiveArtboard>(GetObject());
      return Artboard ? Artboard->GetArtboardName() : TEXT("none");
    }
    default:
      return FString();
  }
}
} // namespace RiveBindingLogPrivate

void URiveBindingLogTriggerListener::Fired(URiveViewModel* ViewModel)
{
  if (TSharedPtr<FRiveBindingLog> Pinned = Log.Pin())
  {
    Pinned->OnTriggerFired(ViewModel, TriggerName);
  }
}

FRiveBindingLog::FRiveBindingLog(const FString& InAssetName)
    : AssetName(InAssetName)
{
  FlushTicker = FTSTicker::GetCoreTicker().AddTicker(
      FTickerDelegate::CreateRaw(this, &FRiveBindingLog::FlushMerged),
      0.25f);
}

FRiveBindingLog::~FRiveBindingLog()
{
  FTSTicker::GetCoreTicker().RemoveTicker(FlushTicker);
  if (Unwritten)
  {
    Output(*Unwritten);
  }
  UnwatchAll();
}

void FRiveBindingLog::Add(
    EKind Kind,
    const FString& Text,
    const FString& MergeKey)
{
  const double Now = FPlatformTime::Seconds();
  if (!MergeKey.IsEmpty() && Unwritten && Unwritten->MergeKey == MergeKey &&
      Now - Unwritten->Updated < RiveBindingLogPrivate::MergeSeconds)
  {
    Unwritten->Text = Text;
    Unwritten->Time = FDateTime::Now();
    Unwritten->Updated = Now;
    OnChanged.Broadcast();
    return;
  }
  if (Unwritten)
  {
    Output(*Unwritten);
    Unwritten.Reset();
  }
  TSharedPtr<FEntry> Entry = MakeShared<FEntry>(
      FEntry{FDateTime::Now(), Kind, Text, MergeKey, Now});
  Entries.Add(Entry);
  if (Entries.Num() > RiveBindingLogPrivate::MaxEntries)
  {
    Entries.RemoveAt(0, Entries.Num() - RiveBindingLogPrivate::MaxEntries);
  }
  if (MergeKey.IsEmpty())
  {
    Output(*Entry);
  }
  else
  {
    Unwritten = Entry;
  }
  OnChanged.Broadcast();
}

void FRiveBindingLog::Clear()
{
  if (Unwritten)
  {
    Output(*Unwritten);
    Unwritten.Reset();
  }
  Entries.Reset();
  OnChanged.Broadcast();
}

void FRiveBindingLog::Output(const FEntry& Entry) const
{
  UE_LOG(LogRiveDataBinding, Log, TEXT("%s: %s"), *AssetName, *Entry.Text);
}

bool FRiveBindingLog::FlushMerged(float DeltaTime)
{
  if (Unwritten && FPlatformTime::Seconds() - Unwritten->Updated >=
                       RiveBindingLogPrivate::MergeSeconds)
  {
    Output(*Unwritten);
    Unwritten.Reset();
  }
  return true;
}

void FRiveBindingLog::Watch(
    URiveViewModel* ViewModel,
    const FString& Path,
    const FString& InstanceKey,
    const TArray<FRivePropertyData>& Properties)
{
  if (!ViewModel)
  {
    return;
  }
  // The View Model tab rebuilds its rows often; keep existing watches.
  if (FWatched* Existing = Watched.Find(FObjectKey(ViewModel)))
  {
    Existing->Path = Path;
    return;
  }
  FWatched& Watch = Watched.Add(FObjectKey(ViewModel));
  Watch.ViewModel = ViewModel;
  Watch.Path = Path;
  Watch.InstanceKey = InstanceKey.IsEmpty() ? ViewModel->GetPathName()
                                            : InstanceKey;
  for (const FRivePropertyData& Property : Properties)
  {
    if (Property.Type == ERiveDataType::Trigger)
    {
      FMulticastDelegateProperty*
          Delegate = ViewModel->FindRiveProperty<FMulticastDelegateProperty>(
              Property.Name);
      if (!Delegate)
      {
        continue;
      }
      TStrongObjectPtr<URiveBindingLogTriggerListener> Listener(
          NewObject<URiveBindingLogTriggerListener>());
      Listener->Log = AsShared();
      Listener->TriggerName = Property.Name;
      FScriptDelegate Script;
      Script.BindUFunction(
          Listener.Get(),
          GET_FUNCTION_NAME_CHECKED(URiveBindingLogTriggerListener, Fired));
      Delegate->AddDelegate(Script, ViewModel);
      Watch.Triggers.Add(Listener);
      continue;
    }
    // A schema can rename the property, so find the field by its Unreal name.
    const FProperty* Unreal = ViewModel->FindPropertyForRiveName(Property.Name);
    const UE::FieldNotification::FFieldId
        Field = Unreal ? ViewModel->GetFieldNotificationDescriptor().GetField(
                             ViewModel->GetClass(),
                             Unreal->GetFName())
                       : UE::FieldNotification::FFieldId();
    if (!Field.IsValid())
    {
      continue;
    }
    Watch.Fields.Add(Field.GetName(), Property);
    ViewModel->AddFieldValueChangedDelegate(
        Field,
        INotifyFieldValueChanged::FFieldValueChangedDelegate::CreateSP(
            this,
            &FRiveBindingLog::OnFieldChanged));
    LastValues.FindOrAdd(
        Watch.InstanceKey + TEXT(".") + Property.Name,
        RiveBindingLogPrivate::GetValueText(ViewModel, Property));
  }
}

void FRiveBindingLog::UnwatchAll()
{
  for (const auto& Entry : Watched)
  {
    URiveViewModel* ViewModel = Entry.Value.ViewModel.Get();
    if (!ViewModel)
    {
      continue;
    }
    ViewModel->RemoveAllFieldValueChangedDelegates(this);
    for (const auto& Listener : Entry.Value.Triggers)
    {
      if (FMulticastDelegateProperty* Delegate = ViewModel->FindRiveProperty<
                                                 FMulticastDelegateProperty>(
              Listener->TriggerName))
      {
        FScriptDelegate Script;
        Script.BindUFunction(
            Listener.Get(),
            GET_FUNCTION_NAME_CHECKED(URiveBindingLogTriggerListener, Fired));
        Delegate->RemoveDelegate(Script, ViewModel);
      }
    }
  }
  Watched.Reset();
  LastValues.Reset();
  PendingEchoes.Reset();
}

FString FRiveBindingLog::GetPath(const URiveViewModel* ViewModel) const
{
  const FWatched* Watch = Watched.Find(FObjectKey(ViewModel));
  return Watch ? Watch->Path : FString();
}

FRiveBindingLog::FScopedEdit::FScopedEdit(
    TSharedPtr<FRiveBindingLog> InLog,
    FString InVerb)
    : Log(MoveTemp(InLog))
{
  if (Log && Log->EditDepth++ == 0)
  {
    Log->EditVerb = MoveTemp(InVerb);
    Log->EditChanges.Reset();
  }
}

FRiveBindingLog::FScopedEdit::~FScopedEdit()
{
  if (!Log || --Log->EditDepth > 0)
  {
    return;
  }
  const TArray<FChange> Changes = MoveTemp(Log->EditChanges);
  if (Changes.Num() == 1)
  {
    Log->Add(
        EKind::Edit,
        FString::Printf(
            TEXT("%s %s to %s (preview)"),
            *Log->EditVerb,
            *Changes[0].Path,
            *Changes[0].Value),
        Changes[0].MergeKey);
  }
  else if (Changes.Num() > 1)
  {
    TArray<FString> Paths;
    for (const FChange& Change : Changes)
    {
      Paths.Add(Change.Path);
    }
    Log->Add(
        EKind::Edit,
        FString::Printf(
            TEXT("%s %s (preview)"),
            *Log->EditVerb,
            *FString::Join(Paths, TEXT(", "))));
  }
}

void FRiveBindingLog::LogPreviewTrigger(
    URiveViewModel* ViewModel,
    const FString& Name)
{
  const FWatched* Watch = Watched.Find(FObjectKey(ViewModel));
  if (!Watch)
  {
    return;
  }
  const FString Key = Watch->InstanceKey + TEXT(".") + Name;
  PendingEchoes.FindOrAdd(Key).Add({FString(), FPlatformTime::Seconds()});
  Add(EKind::Edit,
      FString::Printf(TEXT("Fired %s.%s (preview)"), *Watch->Path, *Name));
}

void FRiveBindingLog::OnTriggerFired(
    URiveViewModel* ViewModel,
    const FString& Name)
{
  const FWatched* Watch = Watched.Find(FObjectKey(ViewModel));
  if (!Watch || ConsumeEcho(Watch->InstanceKey + TEXT(".") + Name, FString()))
  {
    return;
  }
  Add(EKind::Rive,
      FString::Printf(TEXT("Rive fired %s.%s"), *Watch->Path, *Name));
}

bool FRiveBindingLog::ConsumeEcho(const FString& Key, const FString& Value)
{
  TArray<TPair<FString, double>>* Pending = PendingEchoes.Find(Key);
  if (!Pending)
  {
    return false;
  }
  const double Now = FPlatformTime::Seconds();
  Pending->RemoveAll([Now](const TPair<FString, double>& Echo) {
    return Now - Echo.Value > RiveBindingLogPrivate::EchoSeconds;
  });
  // Echoes come back in order, so earlier ones were skipped or are stale.
  const int32 Index = Pending->IndexOfByPredicate(
      [&Value](const TPair<FString, double>& Echo) {
        return Echo.Key == Value;
      });
  if (Index == INDEX_NONE)
  {
    return false;
  }
  Pending->RemoveAt(0, Index + 1);
  return true;
}

void FRiveBindingLog::OnFieldChanged(
    UObject* Object,
    UE::FieldNotification::FFieldId Field)
{
  const FWatched* Watch = Watched.Find(FObjectKey(Object));
  const FRivePropertyData* Property = Watch
                                          ? Watch->Fields.Find(Field.GetName())
                                          : nullptr;
  URiveViewModel* ViewModel = Watch ? Watch->ViewModel.Get() : nullptr;
  if (!Property || !ViewModel)
  {
    return;
  }
  const FString Key = Watch->InstanceKey + TEXT(".") + Property->Name;
  const FString Value = RiveBindingLogPrivate::GetValueText(
      ViewModel,
      *Property);
  const FString Path = Watch->Path + TEXT(".") + Property->Name;
  if (EditDepth > 0)
  {
    if (LastValues.FindRef(Key) == Value)
    {
      return;
    }
    LastValues.Add(Key, Value);
    PendingEchoes.FindOrAdd(Key).Add({Value, FPlatformTime::Seconds()});
    EditChanges.Add({Path, Value, TEXT("edit:") + Key});
    return;
  }
  if (ConsumeEcho(Key, Value) || LastValues.FindRef(Key) == Value)
  {
    return;
  }
  LastValues.Add(Key, Value);
  Add(EKind::Rive,
      FString::Printf(TEXT("Rive set %s to %s"), *Path, *Value),
      TEXT("rive:") + Key);
}

namespace RiveBindingLogPrivate
{
class SBindingLog : public SCompoundWidget
{
public:
  SLATE_BEGIN_ARGS(SBindingLog) {}
  SLATE_END_ARGS()

  void Construct(const FArguments& InArgs, TSharedRef<FRiveBindingLog> InLog)
  {
    Log = InLog;
    InLog->OnChanged.AddSP(this, &SBindingLog::MarkDirty);
    const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Mono", 9);

    ChildSlot
        [SNew(SVerticalBox) +
         SVerticalBox::Slot().AutoHeight().Padding(4.f)
             [SNew(SHorizontalBox) +
              SHorizontalBox::Slot().AutoWidth().Padding(0.f, 0.f, 4.f, 0.f)
                  [SNew(SButton)
                       .Text(LOCTEXT("Clear", "Clear"))
                       .ToolTipText(LOCTEXT(
                           "ClearTip",
                           "Remove every line from the Binding Log."))
                       .OnClicked_Lambda([this]() {
                         if (TSharedPtr<FRiveBindingLog> P = Log.Pin())
                         {
                           P->Clear();
                         }
                         return FReply::Handled();
                       })] +
              SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                  [SNew(SSearchBox)
                       .HintText(LOCTEXT("SearchLog", "Search Log"))
                       .OnTextChanged_Lambda([this](const FText& Text) {
                         SearchText = Text;
                         Refresh();
                       })] +
              SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 0.f, 0.f)
                  [SNew(SComboButton)
                       .ComboButtonStyle(
                           &FAppStyle::Get().GetWidgetStyle<FComboButtonStyle>(
                               "SimpleComboButton"))
                       .OnGetMenuContent(this, &SBindingLog::MakeFilterMenu)
                       .ButtonContent()
                           [SNew(STextBlock)
                                .Text(LOCTEXT("Filters", "Filters"))]]] +
         SVerticalBox::Slot().FillHeight(1.f).Padding(4.f, 0.f, 4.f, 4.f)
             [SNew(SBorder)
                  .BorderImage(FAppStyle::GetBrush("Brushes.Recessed"))
                  .Padding(4.f)
                      [SAssignNew(
                           ListView,
                           SListView<TSharedPtr<FRiveBindingLog::FEntry>>)
                           .ListItemsSource(&Shown)
                           .SelectionMode(ESelectionMode::Multi)
                           .OnGenerateRow_Lambda([this, Font](
                                                     TSharedPtr<
                                                         FRiveBindingLog::
                                                             FEntry> Entry,
                                                     const TSharedRef<
                                                         STableViewBase>&
                                                         Owner) {
                             return SNew(
                                 STableRow<TSharedPtr<FRiveBindingLog::FEntry>>,
                                 Owner)
                                 [SNew(STextBlock)
                                      .Font(Font)
                                      .HighlightText_Lambda(
                                          [this]() { return SearchText; })
                                      .ColorAndOpacity(
                                          Entry->Kind ==
                                                  FRiveBindingLog::EKind::Rive
                                              ? FSlateColor::
                                                    UseSubduedForeground()
                                              : FSlateColor::UseForeground())
                                      .Text_Lambda([Entry]() {
                                        return FText::FromString(FString::Printf(
                                            TEXT("[%s]LogRiveDataBinding: %s"),
                                            *Entry->Time.ToString(
                                                TEXT("%H:%M:%S")),
                                            *Entry->Text));
                                      })];
                           })]]];
    Refresh();
  }

  virtual void Tick(const FGeometry&, const double, const float) override
  {
    if (bDirty)
    {
      Refresh();
    }
  }

private:
  // Many lines can arrive in a frame, so the list rebuilds once per frame.
  void MarkDirty() { bDirty = true; }

  bool IsShown(const FRiveBindingLog::FEntry& Entry) const
  {
    if (HiddenKinds.Contains(Entry.Kind))
    {
      return false;
    }
    const FString& Search = SearchText.ToString();
    return Search.IsEmpty() || Entry.Text.Contains(Search);
  }

  void Refresh()
  {
    bDirty = false;
    TSharedPtr<FRiveBindingLog> Pinned = Log.Pin();
    if (!Pinned || !ListView)
    {
      return;
    }
    // Follow new lines unless the user has scrolled up to read.
    const bool bAtEnd = ListView->GetScrollDistanceRemaining().Y <= 0.f;
    Shown.Reset();
    for (const TSharedPtr<FRiveBindingLog::FEntry>& Entry :
         Pinned->GetEntries())
    {
      if (IsShown(*Entry))
      {
        Shown.Add(Entry);
      }
    }
    ListView->RequestListRefresh();
    if (bAtEnd)
    {
      ListView->ScrollToBottom();
    }
  }

  TSharedRef<SWidget> MakeFilterMenu()
  {
    FMenuBuilder Menu(/*bShouldCloseWindowAfterMenuSelection=*/false, nullptr);
    auto AddKind = [this, &Menu](
                       FRiveBindingLog::EKind Kind,
                       const FText& Label,
                       const FText& Tip) {
      Menu.AddMenuEntry(
          Label,
          Tip,
          FSlateIcon(),
          FUIAction(
              FExecuteAction::CreateLambda([this, Kind]() {
                if (HiddenKinds.Remove(Kind) == 0)
                {
                  HiddenKinds.Add(Kind);
                }
                Refresh();
              }),
              FCanExecuteAction(),
              FIsActionChecked::CreateLambda(
                  [this, Kind]() { return !HiddenKinds.Contains(Kind); })),
          NAME_None,
          EUserInterfaceActionType::ToggleButton);
    };
    AddKind(
        FRiveBindingLog::EKind::Binding,
        LOCTEXT("FilterBinding", "Bindings"),
        LOCTEXT(
            "FilterBindingTip",
            "Instances bound, artboards and state machines picked."));
    AddKind(
        FRiveBindingLog::EKind::Edit,
        LOCTEXT("FilterEdit", "Preview Edits"),
        LOCTEXT(
            "FilterEditTip",
            "Values set, reset or fired, and list edits, from the View Model "
            "tab."));
    AddKind(
        FRiveBindingLog::EKind::Rive,
        LOCTEXT("FilterRive", "Changes from Rive"),
        LOCTEXT(
            "FilterRiveTip",
            "Values Rive changed itself, such as from the state machine."));
    return Menu.MakeWidget();
  }

  TWeakPtr<FRiveBindingLog> Log;
  TSharedPtr<SListView<TSharedPtr<FRiveBindingLog::FEntry>>> ListView;
  TArray<TSharedPtr<FRiveBindingLog::FEntry>> Shown;
  TSet<FRiveBindingLog::EKind> HiddenKinds;
  FText SearchText;
  bool bDirty = false;
};
} // namespace RiveBindingLogPrivate

TSharedRef<SWidget> MakeBindingLogWidget(TSharedRef<FRiveBindingLog> Log)
{
  return SNew(RiveBindingLogPrivate::SBindingLog, Log);
}

#undef LOCTEXT_NAMESPACE
