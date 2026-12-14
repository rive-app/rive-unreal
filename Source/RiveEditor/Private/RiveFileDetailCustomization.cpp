// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveFileDetailCustomization.h"

#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "EditorFramework/AssetImportData.h"
#include "EditorReimportHandler.h"
#include "HAL/PlatformProcess.h"
#include "IDetailGroup.h"
#include "Misc/Paths.h"
#include "Rive/RiveFile.h"
#include "RiveFileLink.h"
#include "RiveTypePill.h"
#include "ScopedTransaction.h"
#include "Styling/AppStyle.h"
#include "Styling/StyleColors.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableText.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "RiveFileDetailCustomization"

namespace RiveFileDetailCustomizationPrivate
{
TSharedRef<SWidget> MakeText(
    const FSlateFontInfo& Font,
    const FText& Text,
    bool bMuted = false)
{
  return SNew(STextBlock)
      .Font(Font)
      .Text(Text)
      .ColorAndOpacity(
          bMuted ? FSlateColor::UseSubduedForeground()
                 : FSlateColor::UseForeground());
}

// A pill and a name, for group headers and the properties list.
TSharedRef<SWidget> MakePillLabel(
    ERiveDataType Type,
    const FString& Name,
    const FSlateFontInfo& Font)
{
  return SNew(SHorizontalBox) +
         SHorizontalBox::Slot()
             .AutoWidth()
             .VAlign(VAlign_Center)
             .Padding(0.f, 0.f, 7.f, 0.f)[MakeRiveTypePill(Type)] +
         SHorizontalBox::Slot().AutoWidth().VAlign(
             VAlign_Center)[MakeText(Font, FText::FromString(Name))];
}

// A value that may be a long list: the column clips it, so the tooltip
// holds the whole text.
TSharedRef<SWidget> MakeValueText(
    const FSlateFontInfo& Font,
    const FText& Text,
    bool bMuted = false)
{
  return SNew(STextBlock)
      .Font(Font)
      .Text(Text)
      .ToolTipText(Text)
      .ColorAndOpacity(
          bMuted ? FSlateColor::UseSubduedForeground()
                 : FSlateColor::UseForeground());
}

// A list of names, or a muted "None" when it's empty.
FText JoinOrNone(const TArray<FString>& Names, bool& bOutNone)
{
  bOutNone = Names.IsEmpty();
  return bOutNone ? LOCTEXT("None", "None")
                  : FText::FromString(FString::Join(Names, TEXT(", ")));
}

void AddTextRow(
    IDetailGroup& Group,
    const FText& Name,
    const FText& Value,
    const FSlateFontInfo& Font,
    bool bMuted = false)
{
  Group.AddWidgetRow()
      .FilterString(FText::Format(LOCTEXT("RowFilter", "{0} {1}"), Name, Value))
      .NameContent()[MakeText(Font, Name)]
      .ValueContent()
      .MinDesiredWidth(170.f)[MakeValueText(Font, Value, bMuted)];
}

void AddArtboards(
    IDetailLayoutBuilder& DetailBuilder,
    const URiveFile& RiveFile,
    const FSlateFontInfo& Font)
{
  IDetailCategoryBuilder& Category = DetailBuilder.EditCategory(
      "Artboards",
      LOCTEXT("Artboards", "Artboards"));
  for (const FArtboardDefinition& Artboard : RiveFile.ArtboardDefinitions)
  {
    IDetailGroup& Group = Category.AddGroup(
        FName(*Artboard.Name),
        FText::FromString(Artboard.Name),
        /*bForAdvanced=*/false,
        /*bStartExpanded=*/true);
    Group.HeaderRow()
        .FilterString(FText::FromString(Artboard.Name))
        .NameContent()
            [MakePillLabel(ERiveDataType::Artboard, Artboard.Name, Font)]
        .ValueContent()[MakeText(
            Font,
            FText::Format(
                LOCTEXT("ArtboardSize", "{0} \u00D7 {1}"),
                FText::AsNumber(
                    FMath::RoundToInt(Artboard.DefaultArtboardSize.X)),
                FText::AsNumber(
                    FMath::RoundToInt(Artboard.DefaultArtboardSize.Y))),
            true)];

    const bool bHasViewModel = !Artboard.DefaultViewModel.IsEmpty();
    AddTextRow(
        Group,
        LOCTEXT("DefaultViewModel", "Default View Model"),
        bHasViewModel ? FText::FromString(Artboard.DefaultViewModel)
                      : LOCTEXT("None", "None"),
        Font,
        !bHasViewModel);
    if (bHasViewModel)
    {
      // An artboard with no instance of its own binds the view model's
      // default instance.
      FText Instance = FText::FromString(Artboard.DefaultViewModelInstance);
      if (Artboard.DefaultViewModelInstance.IsEmpty())
      {
        const FViewModelDefinition*
            ViewModel = RiveFile.ViewModelDefinitions.FindByPredicate(
                [&Artboard](const FViewModelDefinition& Definition) {
                  return Definition.Name == Artboard.DefaultViewModel;
                });
        Instance = FText::Format(
            LOCTEXT("ViewModelDefaultInstance", "View Model Default ({0})"),
            FText::FromString(
                ViewModel ? ViewModel->DefaultInstanceName : FString()));
      }
      AddTextRow(
          Group,
          LOCTEXT("DefaultViewModelInstance", "Default View Model Instance"),
          Instance,
          Font);
    }
    bool bNone = false;
    const FText StateMachines = JoinOrNone(Artboard.StateMachineNames, bNone);
    AddTextRow(
        Group,
        LOCTEXT("StateMachines", "State Machines"),
        StateMachines,
        Font,
        bNone);
  }
}

void AddViewModels(
    IDetailLayoutBuilder& DetailBuilder,
    const URiveFile& RiveFile,
    const FSlateFontInfo& Font)
{
  IDetailCategoryBuilder& Category = DetailBuilder.EditCategory(
      "ViewModels",
      LOCTEXT("ViewModels", "View Models"));
  // The first artboard's view model starts open, the rest closed, as in the
  // design; with none, the first view model.
  FString OpenViewModel = RiveFile.ArtboardDefinitions.IsEmpty()
                              ? FString()
                              : RiveFile.ArtboardDefinitions[0]
                                    .DefaultViewModel;
  if (OpenViewModel.IsEmpty() && !RiveFile.ViewModelDefinitions.IsEmpty())
  {
    OpenViewModel = RiveFile.ViewModelDefinitions[0].Name;
  }
  for (const FViewModelDefinition& ViewModel : RiveFile.ViewModelDefinitions)
  {
    IDetailGroup& Group = Category.AddGroup(
        FName(*ViewModel.Name),
        FText::FromString(ViewModel.Name),
        /*bForAdvanced=*/false,
        /*bStartExpanded=*/ViewModel.Name == OpenViewModel);
    FText Summary = FText::Format(
        LOCTEXT(
            "PropertyCount",
            "{0} {0}|plural(one=property,other=properties)"),
        ViewModel.PropertyDefinitions.Num());
    if (!ViewModel.DefaultInstanceName.IsEmpty())
    {
      Summary = FText::Format(
          LOCTEXT("PropertyCountAndDefault", "{0} \u00B7 default {1}"),
          Summary,
          FText::FromString(ViewModel.DefaultInstanceName));
    }
    Group.HeaderRow()
        .FilterString(FText::FromString(ViewModel.Name))
        .NameContent()
            [MakePillLabel(ERiveDataType::ViewModel, ViewModel.Name, Font)]
        .ValueContent()[MakeText(Font, Summary, true)];

    const bool bHasDefault = !ViewModel.DefaultInstanceName.IsEmpty();
    Group.AddWidgetRow()
        .FilterString(
            LOCTEXT("DefaultViewModelInstance", "Default View Model Instance"))
        .NameContent()[MakeText(
            Font,
            LOCTEXT("DefaultViewModelInstance", "Default View Model Instance"))]
        .ValueContent()
        .MinDesiredWidth(170.f)
            [SNew(SHorizontalBox) +
             SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[MakeText(
                 Font,
                 bHasDefault ? FText::FromString(ViewModel.DefaultInstanceName)
                             : LOCTEXT("None", "None"),
                 !bHasDefault)] +
             SHorizontalBox::Slot()
                 .AutoWidth()
                 .VAlign(VAlign_Center)
                 .Padding(8.f, 0.f, 0.f, 0.f)
                     [SNew(STextBlock)
                          .Font(Font)
                          .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                          .Text(LOCTEXT("FromRiv", "from .riv"))
                          .Visibility(
                              bHasDefault ? EVisibility::Visible
                                          : EVisibility::Collapsed)]];

    bool bNone = false;
    const FText Instances = JoinOrNone(ViewModel.InstanceNames, bNone);
    AddTextRow(
        Group,
        LOCTEXT("Instances", "Instances"),
        Instances,
        Font,
        bNone);

    TSharedRef<SWrapBox> Properties = SNew(SWrapBox).UseAllottedSize(true);
    TArray<FString> PropertyNames;
    for (const FRivePropertyData& Property : ViewModel.PropertyDefinitions)
    {
      PropertyNames.Add(Property.Name);
      Properties->AddSlot().Padding(
          0.f,
          2.f,
          10.f,
          2.f)[MakePillLabel(Property.Type, Property.Name, Font)];
    }
    Group.AddWidgetRow()
        .FilterString(FText::FromString(
            TEXT("Properties ") + FString::Join(PropertyNames, TEXT(" "))))
        .NameContent()[MakeText(Font, LOCTEXT("Properties", "Properties"))]
        .ValueContent()
        .MinDesiredWidth(170.f)
        .MaxDesiredWidth(TOptional<float>())
            [PropertyNames.IsEmpty()
                 ? MakeText(Font, LOCTEXT("None", "None"), true)
                 : StaticCastSharedRef<SWidget>(Properties)];
  }
}

void AddEnums(
    IDetailLayoutBuilder& DetailBuilder,
    const URiveFile& RiveFile,
    const FSlateFontInfo& Font)
{
  IDetailCategoryBuilder& Category = DetailBuilder.EditCategory(
      "EnumDefinitions",
      LOCTEXT("EnumDefinitions", "Enum Definitions"));
  Category.InitiallyCollapsed(true);
  // The header names the enums, so they show while the category is closed.
  TArray<FString> EnumNames;
  for (const FEnumDefinition& Enum : RiveFile.EnumDefinitions)
  {
    EnumNames.Add(Enum.Name);
  }
  // Whole-row content replaces the category's title, so it repeats it.
  Category.HeaderContent(
      SNew(SHorizontalBox) +
          SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
              [SNew(STextBlock)
                   .Font(
                       FAppStyle::GetFontStyle("DetailsView.CategoryFontStyle"))
                   .Text(LOCTEXT("EnumDefinitions", "Enum Definitions"))] +
          SHorizontalBox::Slot()
              .AutoWidth()
              .VAlign(VAlign_Center)
              .Padding(6.f, 0.f, 0.f, 0.f)[MakeText(
                  IDetailLayoutBuilder::GetDetailFont(),
                  EnumNames.IsEmpty()
                      ? LOCTEXT("NoEnums", "\u00B7 None")
                      : FText::FromString(
                            TEXT("\u00B7 ") +
                            FString::Join(EnumNames, TEXT(", "))),
                  true)],
      /*bWholeRowContent=*/true);
  for (const FEnumDefinition& Enum : RiveFile.EnumDefinitions)
  {
    bool bNone = false;
    const FText Values = JoinOrNone(Enum.Values, bNone);
    // Searchable by its values too, as the text rows are.
    Category
        .AddCustomRow(FText::Format(
            LOCTEXT("EnumFilter", "{0} {1}"),
            FText::FromString(Enum.Name),
            Values))
        .NameContent()[MakePillLabel(ERiveDataType::EnumType, Enum.Name, Font)]
        .ValueContent()
        .MinDesiredWidth(170.f)[MakeValueText(Font, Values, bNone)];
  }
}
FString GetSourceFile(TWeakObjectPtr<URiveFile> WeakFile)
{
#if WITH_EDITORONLY_DATA
  if (URiveFile* RiveFile = WeakFile.Get();
      RiveFile && RiveFile->AssetImportData)
  {
    return RiveFile->AssetImportData->GetFirstFilename();
  }
#endif
  return FString();
}

// The link Edit in Rive opens: a pasted file id or editor link, saved on the
// asset. When the source sits in a Rive CLI project whose rive.yaml names
// the file it pushes to, offer that id.
void AddRiveFileLink(
    IDetailCategoryBuilder& Category,
    TWeakObjectPtr<URiveFile> WeakFile,
    const FSlateFontInfo& Font)
{
  // A rejected entry leaves the saved link alone and says why under the box.
  TSharedRef<FText> Error = MakeShared<FText>();
  auto SetLink = [WeakFile,
                  Error](const FString& Input, ETextCommit::Type Commit) {
    URiveFile* File = WeakFile.Get();
    FString Link;
    FText Reason;
    // After a rejected entry the box shows the saved link again, and losing
    // focus commits that; it's no change, so it mustn't clear the error.
    // Enter is a choice, so the saved link entered that way does.
    if (!File || Input == RiveFileLink::Get(File))
    {
      if (Commit == ETextCommit::OnEnter)
      {
        *Error = FText::GetEmpty();
      }
      return;
    }
    if (Input.TrimStartAndEnd().IsEmpty() ||
        RiveFileLink::Parse(Input, File->GetName(), Link, Reason))
    {
      *Error = FText::GetEmpty();
      RiveFileLink::Set(File, Link);
    }
    else
    {
      *Error = Reason;
    }
  };

  Category.AddCustomRow(LOCTEXT("RiveFile", "Rive File"))
      .NameContent()[MakeText(Font, LOCTEXT("RiveFile", "Rive File"))]
      .ValueContent()
      .HAlign(HAlign_Fill)
      .MaxDesiredWidth(TOptional<float>())
          [SNew(SVerticalBox) +
           SVerticalBox::Slot().AutoHeight()
               [SNew(SHorizontalBox) +
                SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
                    [SNew(SEditableTextBox)
                         .Font(Font)
                         .HintText(LOCTEXT(
                             "RiveFileHint",
                             "Paste a Rive file link or id"))
                         .Text_Lambda([WeakFile]() {
                           return FText::FromString(
                               RiveFileLink::Get(WeakFile.Get()));
                         })
                         .OnTextCommitted_Lambda([SetLink](
                                                     const FText& Text,
                                                     ETextCommit::Type Commit) {
                           SetLink(Text.ToString(), Commit);
                         })] +
                SHorizontalBox::Slot()
                    .AutoWidth()
                    .VAlign(VAlign_Center)
                    .Padding(2.f, 0.f, 0.f, 0.f)
                        [SNew(SButton)
                             .ButtonStyle(FAppStyle::Get(), "HoverHintOnly")
                             .ToolTipText(
                                 LOCTEXT("ClearRiveFile", "Clear the link"))
                             .Visibility_Lambda([WeakFile]() {
                               return RiveFileLink::Get(WeakFile.Get())
                                              .IsEmpty()
                                          ? EVisibility::Collapsed
                                          : EVisibility::Visible;
                             })
                             .OnClicked_Lambda([WeakFile, Error]() {
                               *Error = FText::GetEmpty();
                               RiveFileLink::Set(WeakFile.Get(), FString());
                               return FReply::Handled();
                             })[SNew(SImage)
                                    .Image(FAppStyle::GetBrush("Cross"))]]] +
           SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)
               [SNew(STextBlock)
                    .Font(Font)
                    .AutoWrapText(true)
                    .ColorAndOpacity(FStyleColors::Error)
                    .Text_Lambda([Error]() { return *Error; })
                    .Visibility_Lambda([Error]() {
                      return Error->IsEmpty() ? EVisibility::Collapsed
                                              : EVisibility::Visible;
                    })]];

  // Read once: rive.yaml can change, but not while this panel is open.
  const FString PushFileId = RiveFileLink::FindPushFileId(
      GetSourceFile(WeakFile));
  if (PushFileId.IsEmpty())
  {
    return;
  }
  Category.AddCustomRow(LOCTEXT("PushFileId", "push.fileId"))
      .Visibility(
          TAttribute<EVisibility>::CreateLambda([WeakFile, PushFileId]() {
            return RiveFileLink::GetFileId(RiveFileLink::Get(WeakFile.Get())) ==
                           PushFileId
                       ? EVisibility::Collapsed
                       : EVisibility::Visible;
          }))
      .ValueContent()
      .HAlign(HAlign_Fill)
      .MaxDesiredWidth(TOptional<float>())
          [SNew(SHorizontalBox) +
           SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
               [SNew(STextBlock)
                    .Font(Font)
                    .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                    .AutoWrapText(true)
                    .Text(FText::Format(
                        LOCTEXT(
                            "PushFileIdFound",
                            "rive.yaml next to the source pushes to file {0}"),
                        FText::FromString(PushFileId)))] +
           SHorizontalBox::Slot()
               .AutoWidth()
               .VAlign(VAlign_Center)
               .Padding(6.f, 0.f, 0.f, 0.f)
                   [SNew(SButton)
                        .Text(LOCTEXT("UsePushFileId", "Use it"))
                        .ToolTipText(LOCTEXT(
                            "UsePushFileIdTip",
                            "Link this asset to the file the Rive CLI project "
                            "pushes to"))
                        .OnClicked_Lambda([SetLink, PushFileId]() {
                          SetLink(PushFileId, ETextCommit::OnEnter);
                          return FReply::Handled();
                        })]];
}

// Where the .riv was imported from, which Reimport reads. Replaces the stock
// File Path rows; keeps their change-path button, and adds one that shows
// the file in Explorer.
void AddSource(
    IDetailLayoutBuilder& DetailBuilder,
    URiveFile& RiveFile,
    const FSlateFontInfo& Font)
{
  IDetailCategoryBuilder& Category = DetailBuilder.EditCategory(
      "Source",
      LOCTEXT("Source", "Source"));
  TWeakObjectPtr<URiveFile> WeakFile = &RiveFile;
  AddRiveFileLink(Category, WeakFile, Font);
  auto Exists = [WeakFile]() {
    const FString Path = GetSourceFile(WeakFile);
    return !Path.IsEmpty() && FPaths::FileExists(Path);
  };
  Category.AddCustomRow(LOCTEXT("SourceFile", "Source File"))
      .NameContent()[MakeText(Font, LOCTEXT("SourceFile", "Source File"))]
      .ValueContent()
      .HAlign(HAlign_Fill)
      .MaxDesiredWidth(TOptional<float>())
          [SNew(SHorizontalBox) +
           SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
               [SNew(SEditableText)
                    .IsReadOnly(true)
                    .Font(Font)
                    .Text_Lambda([WeakFile]() {
                      const FString Path = GetSourceFile(WeakFile);
                      return Path.IsEmpty() ? LOCTEXT("NoSource", "None")
                                            : FText::FromString(Path);
                    })
                    .ToolTipText_Lambda([WeakFile]() {
                      return FText::FromString(GetSourceFile(WeakFile));
                    })
                    .ColorAndOpacity_Lambda([Exists]() {
                      return Exists() ? FSlateColor::UseForeground()
                                      : FSlateColor::UseSubduedForeground();
                    })] +
           SHorizontalBox::Slot()
               .AutoWidth()
               .VAlign(VAlign_Center)
               .Padding(6.f, 0.f, 0.f, 0.f)
                   [SNew(STextBlock)
                        .Font(Font)
                        .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                        .Text(LOCTEXT("SourceMissing", "missing"))
                        .ToolTipText(LOCTEXT(
                            "SourceMissingTip",
                            "There is no file at this path, so Reimport will "
                            "ask for one."))
                        .Visibility_Lambda([WeakFile, Exists]() {
                          return GetSourceFile(WeakFile).IsEmpty() || Exists()
                                     ? EVisibility::Collapsed
                                     : EVisibility::Visible;
                        })] +
           SHorizontalBox::Slot()
               .AutoWidth()
               .VAlign(VAlign_Center)
               .Padding(4.f, 0.f, 0.f, 0.f)
                   [SNew(SButton)
                        .ButtonStyle(FAppStyle::Get(), "SimpleButton")
                        .ToolTipText(LOCTEXT(
                            "ShowSource",
                            "Show the source file in Explorer"))
                        .IsEnabled_Lambda(Exists)
                        .OnClicked_Lambda([WeakFile]() {
                          FPlatformProcess::ExploreFolder(
                              *GetSourceFile(WeakFile));
                          return FReply::Handled();
                        })[SNew(SImage)
                               .Image(FAppStyle::GetBrush("Icons.FolderOpen"))
                               .ColorAndOpacity(
                                   FSlateColor::UseForeground())]] +
           SHorizontalBox::Slot()
               .AutoWidth()
               .VAlign(VAlign_Center)
               .Padding(2.f, 0.f, 0.f, 0.f)
                   [SNew(SButton)
                        .ToolTipText(LOCTEXT(
                            "ChangeSource",
                            "Choose a different .riv to reimport from"))
                        .OnClicked_Lambda([WeakFile]() {
#if WITH_EDITORONLY_DATA
                          URiveFile* File = WeakFile.Get();
                          if (!File || !File->AssetImportData)
                          {
                            return FReply::Handled();
                          }
                          TArray<FString> Paths;
                          FReimportManager::Instance()->GetNewReimportPath(
                              File,
                              Paths);
                          if (Paths.Num() == 1 && !Paths[0].IsEmpty())
                          {
                            const FScopedTransaction Transaction(LOCTEXT(
                                "ChangeSourceTransaction",
                                "Change source file path"));
                            File->AssetImportData->Modify();
                            File->AssetImportData->UpdateFilenameOnly(
                                FPaths::ConvertRelativePathToFull(Paths[0]));
                          }
#endif
                          return FReply::Handled();
                        })[SNew(STextBlock)
                               .Font(Font)
                               .Text(LOCTEXT("ChangeSourceLabel", "..."))]]];
}
} // namespace RiveFileDetailCustomizationPrivate

TSharedRef<IDetailCustomization> FRiveFileDetailCustomization::MakeInstance()
{
  return MakeShareable(new FRiveFileDetailCustomization);
}

void FRiveFileDetailCustomization::CustomizeDetails(
    IDetailLayoutBuilder& DetailBuilder)
{
  using namespace RiveFileDetailCustomizationPrivate;

  TArray<TWeakObjectPtr<URiveFile>>
      RiveFiles = DetailBuilder.GetSelectedObjectsOfType<URiveFile>();
  URiveFile* RiveFile = RiveFiles.Num() == 1 ? RiveFiles[0].Get() : nullptr;

  // The rows below replace the stock ones. GeneratedClassMap was a second,
  // raw View Models group.
  DetailBuilder.HideProperty(
      GET_MEMBER_NAME_CHECKED(URiveFile, ArtboardDefinitions));
  DetailBuilder.HideProperty(
      GET_MEMBER_NAME_CHECKED(URiveFile, ViewModelDefinitions));
  DetailBuilder.HideProperty(
      GET_MEMBER_NAME_CHECKED(URiveFile, EnumDefinitions));
  // Private, so named rather than checked.
  DetailBuilder.HideProperty(DetailBuilder.GetProperty(
      FName(TEXT("GeneratedClassMap")),
      URiveFile::StaticClass()));
  // Shown as the Source category instead. The import data's own rows sit in
  // a "File Path" category of their own, so hiding the property isn't enough.
  DetailBuilder.HideProperty(DetailBuilder.GetProperty(
      FName(TEXT("AssetImportData")),
      URiveFile::StaticClass()));
  DetailBuilder.HideCategory("File Path");
  if (!RiveFile)
  {
    return;
  }

  const FSlateFontInfo Font = IDetailLayoutBuilder::GetDetailFont();
  AddArtboards(DetailBuilder, *RiveFile, Font);
  AddViewModels(DetailBuilder, *RiveFile, Font);
  AddEnums(DetailBuilder, *RiveFile, Font);
  AddSource(DetailBuilder, *RiveFile, Font);

  DetailBuilder.SortCategories(
      [](const TMap<FName, IDetailCategoryBuilder*>& Categories) {
        const FName Order[] =
            {"Artboards", "ViewModels", "EnumDefinitions", "Source"};
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Order); ++Index)
        {
          if (IDetailCategoryBuilder* const* Category = Categories.Find(
                  Order[Index]))
          {
            (*Category)->SetSortOrder(Index);
          }
        }
      });
}

#undef LOCTEXT_NAMESPACE
