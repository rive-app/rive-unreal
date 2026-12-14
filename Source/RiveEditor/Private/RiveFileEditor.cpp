// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveFileEditor.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Framework/MultiBox/MultiBoxExtender.h"
#include "Rive/RiveFile.h"
#include "Rive/RiveArtboard.h"
#include "Rive/RiveViewModel.h"
#include "DetailLayoutBuilder.h"
#include "PropertyEditorModule.h"
#include "RenderingThread.h"
#include "Logs/RiveEditorLog.h"
#include "RiveBindingLog.h"
#include "RiveFileLink.h"
#include "RiveViewModelDetails.h"
#include "IRiveRendererModule.h"
#include "RiveCommandBuilder.h"
#include "Slate/SRiveLeafWidget.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SGridPanel.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

const FName FRiveFileEditor::RiveViewportTabID(TEXT("RiveViewportTabID"));
const FName FRiveFileEditor::DetailsTabID(TEXT("DetailsTabID"));
const FName FRiveFileEditor::ViewModelTabID(TEXT("RiveViewModelTabID"));
const FName FRiveFileEditor::BindingLogTabID(TEXT("RiveBindingLogTabID"));
const FName FRiveFileEditor::AppIdentifier(TEXT("RiveFileApp"));

#define LOCTEXT_NAMESPACE "RiveFileAssetEditorToolkit"

FRiveFileEditor::~FRiveFileEditor()
{
  FTSTicker::GetCoreTicker().RemoveTicker(AttachArtboardTicker);
  FTSTicker::GetCoreTicker().RemoveTicker(RefreshViewportTicker);
  if (IsValid(RiveFile))
  {
    RiveFile->OnDataReady.Remove(DataReadyHandle);
  }
  if (RiveWidget)
  {
    // The render thread may still draw the last frame queued with this
    // artboard; let it finish before the widget lets go of it.
    FlushRenderingCommands();
    RiveWidget->SetArtboard(nullptr);
    RiveWidget.Reset();
  }
  PreviewArtboard.Reset();
}

void FRiveFileEditor::Initialize(
    URiveFile* InRiveFile,
    const EToolkitMode::Type InMode,
    const TSharedPtr<IToolkitHost>& InToolkitHost)
{
  if (!IsValid(InRiveFile))
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("FRiveFileEditor::Initialize InRiveFile is invalid !"));
    return;
  }

  RiveFile = InRiveFile;
  BindingLog = MakeShared<FRiveBindingLog>(RiveFile->GetName());
  DataReadyHandle = RiveFile->OnDataReady.AddSP(
      this,
      &FRiveFileEditor::OnRiveFileDataReady);

  // Setup our default layout
  const TSharedRef<FTabManager::FLayout>
      Layout = FTabManager::NewLayout(FName("RiveFileLayout_v3"))
                   ->AddArea(
                       FTabManager::NewPrimaryArea()
                           ->SetOrientation(Orient_Vertical)
                           ->Split(
                               FTabManager::NewSplitter()
                                   ->SetOrientation(Orient_Horizontal)
                                   ->Split(
                                       FTabManager::NewSplitter()
                                           ->SetSizeCoefficient(0.7f)
                                           ->SetOrientation(Orient_Vertical)
                                           ->Split(
                                               FTabManager::NewStack()
                                                   ->SetSizeCoefficient(0.75f)
                                                   ->AddTab(
                                                       RiveViewportTabID,
                                                       ETabState::OpenedTab)
                                                   ->SetHideTabWell(true))
                                           ->Split(
                                               FTabManager::NewStack()
                                                   ->SetSizeCoefficient(0.25f)
                                                   ->AddTab(
                                                       BindingLogTabID,
                                                       ETabState::OpenedTab)))
                                   ->Split(
                                       FTabManager::NewSplitter()
                                           ->SetSizeCoefficient(0.3f)
                                           ->SetOrientation(Orient_Vertical)
                                           ->Split(FTabManager::NewStack()
                                                       ->AddTab(
                                                           ViewModelTabID,
                                                           ETabState::OpenedTab)
                                                       ->AddTab(
                                                           DetailsTabID,
                                                           ETabState::OpenedTab)
                                                       ->SetForegroundTab(
                                                           ViewModelTabID)))));

  FAssetEditorToolkit::InitAssetEditor(
      InMode,
      InToolkitHost,
      FRiveFileEditor::AppIdentifier,
      Layout,
      true,
      true,
      InRiveFile);

  TSharedPtr<FExtender> ToolbarExtender = MakeShared<FExtender>();
  ToolbarExtender->AddToolBarExtension(
      "Asset",
      EExtensionHook::After,
      GetToolkitCommands(),
      FToolBarExtensionDelegate::CreateSP(this, &FRiveFileEditor::FillToolbar));
  AddToolbarExtender(ToolbarExtender);

  RegenerateMenusAndToolbars();
}

void FRiveFileEditor::FillToolbar(FToolBarBuilder& ToolbarBuilder)
{
  auto MakeLabel = [](const FText& Text) {
    return SNew(SBox)
        .VAlign(VAlign_Center)
        .Padding(FMargin(8.f, 0.f, 2.f, 0.f))[SNew(STextBlock).Text(Text)];
  };

  ToolbarBuilder.BeginSection("RiveAsset");
  ToolbarBuilder.AddToolBarButton(
      FUIAction(
          FExecuteAction::CreateSP(this, &FRiveFileEditor::ExecuteReimport),
          FCanExecuteAction::CreateSP(
              this,
              &FRiveFileEditor::CanExecuteReimport)),
      NAME_None,
      LOCTEXT("ReimportLabel", "Reimport"),
      LOCTEXT("ReimportTooltip", "Reimport the Rive file from its source"),
      FSlateIcon(FAppStyle::GetAppStyleSetName(), "AssetEditor.ReimportAsset"));
  ToolbarBuilder.AddToolBarButton(
      FUIAction(
          FExecuteAction::CreateSP(this, &FRiveFileEditor::EditInRive),
          FCanExecuteAction::CreateSP(this, &FRiveFileEditor::CanEditInRive)),
      NAME_None,
      LOCTEXT("EditInRiveLabel", "Edit in Rive"),
      TAttribute<FText>::CreateSP(this, &FRiveFileEditor::GetEditInRiveTooltip),
      FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.OpenInBrowser"));
  ToolbarBuilder.EndSection();

  ToolbarBuilder.BeginSection("RivePreview");
  ToolbarBuilder.AddWidget(MakeLabel(LOCTEXT("ArtboardLabel", "Artboard")));
  ToolbarBuilder.AddComboButton(
      FUIAction(),
      FOnGetContent::CreateSP(this, &FRiveFileEditor::MakeArtboardMenu),
      TAttribute<FText>::CreateSP(this, &FRiveFileEditor::GetArtboardLabel),
      LOCTEXT("ArtboardTooltip", "The artboard to preview"));
  ToolbarBuilder.AddWidget(
      MakeLabel(LOCTEXT("StateMachineLabel", "State Machine")));
  ToolbarBuilder.AddComboButton(
      FUIAction(),
      FOnGetContent::CreateSP(this, &FRiveFileEditor::MakeStateMachineMenu),
      TAttribute<FText>::CreateSP(this, &FRiveFileEditor::GetStateMachineLabel),
      LOCTEXT("StateMachineTooltip", "The state machine to preview"));
  ToolbarBuilder.EndSection();

  ToolbarBuilder.BeginSection("RivePlayback");
  ToolbarBuilder.AddToolBarButton(
      FUIAction(
          FExecuteAction::CreateSP(this, &FRiveFileEditor::TogglePlayback)),
      NAME_None,
      TAttribute<FText>::CreateSP(this, &FRiveFileEditor::GetPlaybackLabel),
      LOCTEXT("PlaybackTooltip", "Pause or resume the preview"),
      TAttribute<FSlateIcon>::CreateSP(
          this,
          &FRiveFileEditor::GetPlaybackIcon));
  ToolbarBuilder.AddToolBarButton(
      FUIAction(
          FExecuteAction::CreateSP(this, &FRiveFileEditor::RestartPreview)),
      NAME_None,
      LOCTEXT("RestartLabel", "Restart"),
      LOCTEXT(
          "RestartTooltip",
          "Restart the preview from the state machine's first frame"),
      FSlateIcon(FAppStyle::GetAppStyleSetName(), "Animation.Backward_End"));
  ToolbarBuilder.EndSection();
}

void FRiveFileEditor::EditInRive() const
{
  const FString Link = RiveFileLink::Get(RiveFile);
  if (!Link.IsEmpty())
  {
    FPlatformProcess::LaunchURL(*Link, nullptr, nullptr);
  }
}

bool FRiveFileEditor::CanEditInRive() const
{
  return !RiveFileLink::Get(RiveFile).IsEmpty();
}

FText FRiveFileEditor::GetEditInRiveTooltip() const
{
  return CanEditInRive()
             ? LOCTEXT(
                   "EditInRiveTooltip",
                   "Open this file in the Rive editor in your browser. Export "
                   "a new .riv when you're done, then Reimport.")
             : LOCTEXT(
                   "EditInRiveNoLink",
                   "Set Details > Source > Rive File to open this file in the "
                   "Rive editor.");
}

void FRiveFileEditor::TogglePlayback()
{
  bPreviewPaused = !bPreviewPaused;
  if (PreviewArtboard)
  {
    PreviewArtboard->SetPaused(bPreviewPaused);
  }
}

void FRiveFileEditor::RestartPreview()
{
  BindingLog->Add(
      FRiveBindingLog::EKind::Binding,
      TEXT("Restarted the preview"));
  RefreshViewport();
}

FText FRiveFileEditor::GetPlaybackLabel() const
{
  return bPreviewPaused ? LOCTEXT("PlayLabel", "Play")
                        : LOCTEXT("PauseLabel", "Pause");
}

FSlateIcon FRiveFileEditor::GetPlaybackIcon() const
{
  return FSlateIcon(
      FAppStyle::GetAppStyleSetName(),
      bPreviewPaused ? "PlayWorld.ResumePlaySession"
                     : "PlayWorld.PausePlaySession");
}

TSharedRef<SWidget> FRiveFileEditor::MakeArtboardMenu()
{
  FMenuBuilder MenuBuilder(true, nullptr);
  if (IsValid(RiveFile))
  {
    for (const FArtboardDefinition& Definition : RiveFile->ArtboardDefinitions)
    {
      MenuBuilder.AddMenuEntry(
          FText::FromString(Definition.Name),
          FText::GetEmpty(),
          FSlateIcon(),
          FUIAction(
              FExecuteAction::CreateSP(
                  this,
                  &FRiveFileEditor::SelectArtboard,
                  Definition.Name),
              FCanExecuteAction(),
              FIsActionChecked::CreateSP(
                  this,
                  &FRiveFileEditor::IsArtboardSelected,
                  Definition.Name)),
          NAME_None,
          EUserInterfaceActionType::RadioButton);
    }
  }
  return MenuBuilder.MakeWidget();
}

TSharedRef<SWidget> FRiveFileEditor::MakeStateMachineMenu()
{
  FMenuBuilder MenuBuilder(true, nullptr);
  auto AddEntry = [this,
                   &MenuBuilder](const FText& Label, const FString& Name) {
    MenuBuilder.AddMenuEntry(
        Label,
        FText::GetEmpty(),
        FSlateIcon(),
        FUIAction(
            FExecuteAction::CreateSP(
                this,
                &FRiveFileEditor::SelectStateMachine,
                Name),
            FCanExecuteAction(),
            FIsActionChecked::CreateSP(
                this,
                &FRiveFileEditor::IsStateMachineSelected,
                Name)),
        NAME_None,
        EUserInterfaceActionType::RadioButton);
  };

  AddEntry(LOCTEXT("DefaultStateMachine", "Default"), FString());
  if (const FArtboardDefinition* Definition = GetPreviewDefinition())
  {
    for (const FString& Name : Definition->StateMachineNames)
    {
      AddEntry(FText::FromString(Name), Name);
    }
  }
  return MenuBuilder.MakeWidget();
}

FText FRiveFileEditor::GetArtboardLabel() const
{
  const FArtboardDefinition* Definition = GetPreviewDefinition();
  return Definition ? FText::FromString(Definition->Name)
                    : LOCTEXT("NoArtboard", "None");
}

FText FRiveFileEditor::GetStateMachineLabel() const
{
  return PreviewStateMachineName.IsEmpty()
             ? LOCTEXT("DefaultStateMachine", "Default")
             : FText::FromString(PreviewStateMachineName);
}

void FRiveFileEditor::SelectArtboard(FString ArtboardName)
{
  // Against the artboard shown, not the stored name, which is empty while
  // the first artboard shows by default.
  if (IsArtboardSelected(ArtboardName))
  {
    return;
  }
  PreviewArtboardName = ArtboardName;
  // State machine names belong to an artboard, so start from its default.
  PreviewStateMachineName.Empty();
  BindingLog->Add(
      FRiveBindingLog::EKind::Binding,
      FString::Printf(TEXT("Showing artboard %s"), *ArtboardName));
  RefreshViewport();
}

bool FRiveFileEditor::IsArtboardSelected(FString ArtboardName) const
{
  const FArtboardDefinition* Definition = GetPreviewDefinition();
  return Definition && Definition->Name == ArtboardName;
}

void FRiveFileEditor::SelectStateMachine(FString StateMachineName)
{
  if (StateMachineName == PreviewStateMachineName)
  {
    return;
  }
  PreviewStateMachineName = StateMachineName;
  BindingLog->Add(
      FRiveBindingLog::EKind::Binding,
      StateMachineName.IsEmpty()
          ? FString(TEXT("Playing the default state machine"))
          : FString::Printf(
                TEXT("Playing state machine %s"),
                *StateMachineName));
  RefreshViewport();
}

bool FRiveFileEditor::IsStateMachineSelected(FString StateMachineName) const
{
  return PreviewStateMachineName == StateMachineName;
}

const FArtboardDefinition* FRiveFileEditor::GetPreviewDefinition() const
{
  if (!IsValid(RiveFile) || RiveFile->ArtboardDefinitions.Num() == 0)
  {
    return nullptr;
  }
  for (const FArtboardDefinition& Definition : RiveFile->ArtboardDefinitions)
  {
    if (Definition.Name == PreviewArtboardName)
    {
      return &Definition;
    }
  }
  return &RiveFile->ArtboardDefinitions[0];
}

FText FRiveFileEditor::GetBaseToolkitName() const
{
  return LOCTEXT("RiveFileAssetAppLabel", "Rive File Editor");
}

FName FRiveFileEditor::GetToolkitFName() const
{
  return FName("RiveFileEditor");
}

FLinearColor FRiveFileEditor::GetWorldCentricTabColorScale() const
{
  return FLinearColor(0.3f, 0.2f, 0.5f, 0.5f);
}

FString FRiveFileEditor::GetWorldCentricTabPrefix() const
{
  return LOCTEXT("WorldCentricTabPrefix", "RiveFile ").ToString();
}

void FRiveFileEditor::RegisterTabSpawners(
    const TSharedRef<FTabManager>& InTabManager)
{
  FAssetEditorToolkit::RegisterTabSpawners(InTabManager);

  if (!AssetEditorTabsCategory.IsValid())
  {
    // Use the first child category of the local workspace root if there is
    // one, otherwise use the root itself
    const TArray<TSharedRef<FWorkspaceItem>>&
        LocalCategories = InTabManager->GetLocalWorkspaceMenuRoot()
                              ->GetChildItems();
    AssetEditorTabsCategory = LocalCategories.Num() > 0
                                  ? LocalCategories[0]
                                  : InTabManager->GetLocalWorkspaceMenuRoot();
  }

  InTabManager
      ->RegisterTabSpawner(
          RiveViewportTabID,
          FOnSpawnTab::CreateSP(
              this,
              &FRiveFileEditor::SpawnTab_RiveViewportTab))
      .SetDisplayName(LOCTEXT("Viewport", "Viewport"))
      .SetGroup(AssetEditorTabsCategory.ToSharedRef())
      .SetIcon(FSlateIcon(
          FAppStyle::GetAppStyleSetName(),
          "LevelEditor.Tabs.Viewports"));

  InTabManager
      ->RegisterTabSpawner(
          DetailsTabID,
          FOnSpawnTab::CreateSP(this, &FRiveFileEditor::SpawnTab_DetailsTabID))
      .SetDisplayName(LOCTEXT("Details", "Details"))
      .SetGroup(AssetEditorTabsCategory.ToSharedRef())
      .SetIcon(FSlateIcon(
          FAppStyle::GetAppStyleSetName(),
          "LevelEditor.Tabs.Details"));

  InTabManager
      ->RegisterTabSpawner(
          ViewModelTabID,
          FOnSpawnTab::CreateSP(this, &FRiveFileEditor::SpawnTab_ViewModelTab))
      .SetDisplayName(LOCTEXT("ViewModelTab", "View Model"))
      .SetGroup(AssetEditorTabsCategory.ToSharedRef())
      .SetIcon(FSlateIcon(
          FAppStyle::GetAppStyleSetName(),
          "LevelEditor.Tabs.Details"));

  InTabManager
      ->RegisterTabSpawner(
          BindingLogTabID,
          FOnSpawnTab::CreateSP(this, &FRiveFileEditor::SpawnTab_BindingLogTab))
      .SetDisplayName(LOCTEXT("BindingLogTab", "Binding Log"))
      .SetGroup(AssetEditorTabsCategory.ToSharedRef())
      .SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), "Log.TabIcon"));
}

TSharedRef<SDockTab> FRiveFileEditor::SpawnTab_BindingLogTab(
    const FSpawnTabArgs& Args)
{
  return SNew(SDockTab).Label(LOCTEXT(
      "BindingLogTab",
      "Binding Log"))[MakeBindingLogWidget(BindingLog.ToSharedRef())];
}

TSharedRef<SDockTab> FRiveFileEditor::SpawnTab_RiveViewportTab(
    const FSpawnTabArgs& Args)
{
  check(Args.GetTabId() == FRiveFileEditor::RiveViewportTabID);

  ViewportContainer = SNew(SBox);
  RefreshViewport();

  TSharedRef<SDockTab>
      SpawnedTab = SNew(SDockTab)
                       .Label(LOCTEXT("ViewportTab_Title", "Viewport"))
                       .OnTabClosed(
                           SDockTab::FOnTabClosedCallback::CreateLambda(
                               [this](TSharedRef<SDockTab> ClosedTab) {

                               }));

  SpawnedTab->SetContent(
      SNew(SOverlay) + SOverlay::Slot()[ViewportContainer.ToSharedRef()] +
      // One row, so the display pills wrap in the space the zoom pill leaves.
      SOverlay::Slot()
          .VAlign(VAlign_Top)
          .Padding(6.f)
              [SNew(SHorizontalBox) +
               SHorizontalBox::Slot()
                   .FillWidth(1.f)
                   .Padding(0.f, 0.f, 4.f, 0.f)[MakePreviewDisplayPills(
                       PreviewDisplay,
                       FSimpleDelegate::CreateSP(
                           this,
                           &FRiveFileEditor::ApplyPreviewDisplay))] +
               SHorizontalBox::Slot().AutoWidth().VAlign(
                   VAlign_Top)[MakePreviewZoomPill(
                   PreviewDisplay,
                   FSimpleDelegate::CreateSP(
                       this,
                       &FRiveFileEditor::ApplyPreviewDisplay))]]);

  return SpawnedTab;
}

void FRiveFileEditor::RefreshViewport()
{
  if (!ViewportContainer)
  {
    // The viewport tab hasn't spawned yet; it calls this when it does.
    return;
  }

  if (RiveWidget)
  {
    // The render thread may still draw the last frame queued with this
    // artboard; let it finish before the widget lets go of it.
    FlushRenderingCommands();
    RiveWidget->SetArtboard(nullptr);
  }
  PreviewArtboard.Reset();
  ResetPreviewLists();
  bViewportShowsPreview = false;
  BindingLog->UnwatchAll();

  auto MakeMessage = [](const FText& Message) {
    return SNew(SBox)
        .HAlign(HAlign_Center)
        .VAlign(VAlign_Center)[SNew(STextBlock).Text(Message)];
  };

  if (!IsValid(RiveFile) || !RiveFile->GetHasData())
  {
    ViewportContainer->SetContent(
        MakeMessage(LOCTEXT("ViewportLoading", "Loading the Rive file...")));
    RefreshViewModelTab();
    return;
  }

  if (RiveFile->ArtboardDefinitions.Num() == 0)
  {
    ViewportContainer->SetContent(MakeMessage(
        LOCTEXT("ViewportNoArtboards", "This file has no artboards.")));
    RefreshViewModelTab();
    return;
  }

  // Bind the preview's view model instance so the preview shows data-driven
  // content. This is the editor's own artboard only; widgets and game code
  // still decide auto-binding for themselves.
  const FArtboardDefinition& Definition = *GetPreviewDefinition();
  if (const FString* Picked = PreviewViewModelByArtboard.Find(Definition.Name);
      Picked && !Picked->IsEmpty() && !GetViewModelDefinition(*Picked))
  {
    // A reimport can remove the picked view model.
    PreviewViewModelByArtboard.Remove(Definition.Name);
  }
  if (!PreviewStateMachineName.IsEmpty() &&
      !Definition.StateMachineNames.Contains(PreviewStateMachineName))
  {
    // A reimport can remove the picked state machine.
    PreviewStateMachineName.Empty();
  }
  PreviewArtboard.Reset(URivePreviewArtboard::Create(
      RiveFile,
      Definition,
      PreviewStateMachineName,
      !Definition.DefaultViewModel.IsEmpty() &&
          GetPreviewViewModelName() == Definition.DefaultViewModel));
  if (PreviewArtboard)
  {
    PreviewArtboard->SetPaused(bPreviewPaused);
  }
  ApplyPreviewInstance();
  if (const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition();
      ViewModel && PreviewArtboard && PreviewArtboard->GetBoundViewModel())
  {
    const FString Instance = GetPreviewInstanceName();
    FString Note;
    if (Definition.DefaultViewModel.IsEmpty())
    {
      Note = TEXT(" (no default view model)");
    }
    else if (ViewModel->Name != Definition.DefaultViewModel)
    {
      Note = FString::Printf(
          TEXT(" (default view model: %s)"),
          *Definition.DefaultViewModel);
    }
    else if (Instance == GetDefaultInstanceName())
    {
      Note = TEXT(" (default)");
    }
    BindingLog->Add(
        FRiveBindingLog::EKind::Binding,
        FString::Printf(
            TEXT("Bound %s instance \"%s\" to %s%s"),
            *ViewModel->Name,
            *Instance,
            *Definition.Name,
            *Note));
  }
  // TODO: Rework with the binding refactor. The viewport still draws this
  // artboard, which can look like real data.
  else if (
      ViewModel && !RiveFile->GetGeneratedClassForViewModel(*ViewModel->Name))
  {
    BindingLog->Add(
        FRiveBindingLog::EKind::Binding,
        FString::Printf(
            TEXT("%s is unbound: the %s view model class wasn't found"),
            *Definition.Name,
            *ViewModel->Name));
  }
  RefreshViewModelTab();
  if (!RiveWidget)
  {
    RiveWidget = SNew(SRiveLeafWidget);
  }
  bViewportShowsPreview = true;
  ApplyPreviewDisplay();

  // The command server creates the artboard's instance when this frame's
  // commands run. Hand the artboard to the widget on the next tick, so it
  // isn't drawn before its instance exists.
  FTSTicker::GetCoreTicker().RemoveTicker(AttachArtboardTicker);
  AttachArtboardTicker = FTSTicker::GetCoreTicker().AddTicker(
      FTickerDelegate::CreateSP(this, &FRiveFileEditor::AttachPreviewArtboard));
}

void FRiveFileEditor::ApplyPreviewDisplay()
{
  if (!RiveWidget)
  {
    return;
  }
  RiveWidget->SetRiveDescriptor(PreviewDisplay->MakeDescriptor());
  // The frame depends on the widget size, so rebuild it around the widget.
  if (bViewportShowsPreview && ViewportContainer)
  {
    ViewportContainer->SetContent(MakePreviewFrame(
        PreviewDisplay,
        RiveWidget.ToSharedRef(),
        TAttribute<URiveArtboard*>::CreateSP(
            this,
            &FRiveFileEditor::GetAttachedPreviewArtboard)));
  }
}

URiveArtboard* FRiveFileEditor::GetAttachedPreviewArtboard() const
{
  return AttachArtboardTicker.IsValid() ? nullptr : PreviewArtboard.Get();
}

bool FRiveFileEditor::AttachPreviewArtboard(float DeltaTime)
{
  AttachArtboardTicker.Reset();
  if (RiveWidget && PreviewArtboard)
  {
    RiveWidget->SetArtboard(PreviewArtboard.Get());
  }
  return false;
}

void FRiveFileEditor::OnRiveFileDataReady(TObjectPtr<URiveFile> InRiveFile)
{
  // TODO: Rework with the binding refactor. The import factory generates the
  // view model classes from this same delegate, which runs its listeners last
  // bound first, so this waits a tick for them. It relies on that order and on
  // generation finishing during the broadcast.
  FTSTicker::GetCoreTicker().RemoveTicker(RefreshViewportTicker);
  RefreshViewportTicker = FTSTicker::GetCoreTicker().AddTicker(
      FTickerDelegate::CreateSP(this, &FRiveFileEditor::RefreshViewportOnTick));
  // A reimport refills the definitions the Details tab shows.
  if (DetailsAssetView)
  {
    DetailsAssetView->ForceRefresh();
  }
}

bool FRiveFileEditor::RefreshViewportOnTick(float DeltaTime)
{
  RefreshViewportTicker.Reset();
  RefreshViewport();
  return false;
}

TArray<FString> FRiveFileEditor::GetViewModelChoices() const
{
  TArray<FString> Choices;
  if (!GetPreviewDefinition())
  {
    return Choices;
  }
  const FString Default = GetDefaultViewModelName();
  if (!Default.IsEmpty() && GetViewModelDefinition(Default))
  {
    Choices.Add(Default);
  }
  for (const FViewModelDefinition& ViewModel : RiveFile->ViewModelDefinitions)
  {
    if (ViewModel.Name != Default)
    {
      Choices.Add(ViewModel.Name);
    }
  }
  Choices.Add(FString());
  return Choices;
}

FString FRiveFileEditor::GetDefaultViewModelName() const
{
  const FArtboardDefinition* Artboard = GetPreviewDefinition();
  return Artboard ? Artboard->DefaultViewModel : FString();
}

FString FRiveFileEditor::GetPreviewViewModelName() const
{
  const FArtboardDefinition* Artboard = GetPreviewDefinition();
  if (!Artboard)
  {
    return FString();
  }
  // A pick whose view model a reimport removed falls back to the default.
  if (const FString* Picked = PreviewViewModelByArtboard.Find(Artboard->Name);
      Picked && (Picked->IsEmpty() || GetViewModelDefinition(*Picked)))
  {
    return *Picked;
  }
  return Artboard->DefaultViewModel;
}

bool FRiveFileEditor::CanPickViewModel() const
{
  // A view model binds to the artboard's state machine. The runtime adds
  // one named "Auto Generated State Machine" to an artboard with none
  // (rive::Artboard::initialize), but the preview can't create it as the
  // default, so it doesn't count.
  const FArtboardDefinition* Artboard = GetPreviewDefinition();
  return Artboard && Artboard->StateMachineNames.ContainsByPredicate(
                         [](const FString& Name) {
                           return Name != TEXT("Auto Generated State Machine");
                         });
}

void FRiveFileEditor::SelectPreviewViewModel(FString ViewModelName)
{
  const FArtboardDefinition* Artboard = GetPreviewDefinition();
  if (!Artboard || !CanPickViewModel() ||
      ViewModelName == GetPreviewViewModelName() ||
      (!ViewModelName.IsEmpty() && !GetViewModelDefinition(ViewModelName)))
  {
    return;
  }
  if (ViewModelName == Artboard->DefaultViewModel)
  {
    PreviewViewModelByArtboard.Remove(Artboard->Name);
  }
  else
  {
    PreviewViewModelByArtboard.Add(Artboard->Name, ViewModelName);
  }
  if (ViewModelName.IsEmpty())
  {
    BindingLog->Add(
        FRiveBindingLog::EKind::Binding,
        FString::Printf(TEXT("Bound no view model to %s"), *Artboard->Name));
  }
  RefreshViewport();
}

URiveArtboard* FRiveFileEditor::GetPreviewArtboard() const
{
  return PreviewArtboard.Get();
}

const FViewModelDefinition* FRiveFileEditor::GetPreviewViewModelDefinition()
    const
{
  const FString Name = GetPreviewViewModelName();
  return Name.IsEmpty() ? nullptr : GetViewModelDefinition(Name);
}

TArray<FString> FRiveFileEditor::GetPreviewInstanceChoices() const
{
  TArray<FString> Choices;
  if (const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition())
  {
    Choices = ViewModel->InstanceNames;
    Choices.Add(GViewModelInstanceBlankName.ToString());
  }
  return Choices;
}

TArray<FString> FRiveFileEditor::GetViewModelNames() const
{
  TArray<FString> Names;
  if (RiveFile)
  {
    for (const FViewModelDefinition& Definition :
         RiveFile->ViewModelDefinitions)
    {
      Names.Add(Definition.Name);
    }
  }
  return Names;
}

URiveViewModel* FRiveFileEditor::GetPreviewViewModel() const
{
  return PreviewArtboard ? PreviewArtboard->GetBoundViewModel() : nullptr;
}

TArray<FString> FRiveFileEditor::GetArtboardNames() const
{
  TArray<FString> Names;
  if (RiveFile)
  {
    for (const FArtboardDefinition& Definition : RiveFile->ArtboardDefinitions)
    {
      Names.Add(Definition.Name);
    }
  }
  return Names;
}

URiveArtboard* FRiveFileEditor::CreateArtboardValue(
    const FString& ArtboardName) const
{
  return RiveFile ? RiveFile->CreateArtboardNamed(
                        ArtboardName,
                        /*inAutoBindViewModel=*/false)
                  : nullptr;
}

const FRiveFileEditor::FPreviewList* FRiveFileEditor::GetPreviewList(
    URiveViewModel* Owner,
    const FString& ListName)
{
  if (!Owner)
  {
    return nullptr;
  }
  const FPreviewList* List = PreviewLists.Find({FObjectKey(Owner), ListName});
  if (!List)
  {
    ReadPreviewList(Owner, ListName);
    return nullptr;
  }
  return List->bReady ? List : nullptr;
}

namespace RiveFileEditorLists
{
// Hears one list item's answers on its own reference to the item, so the
// owner's listener and its replies are left alone.
class FItemListener final : public rive::CommandQueue::ViewModelInstanceListener
{
public:
  using FOnAnswer = TFunction<void(FRiveFileEditor::EListItemAnswer, FString)>;
  explicit FItemListener(FOnAnswer InOnAnswer) : OnAnswer(MoveTemp(InOnAnswer))
  {}

  virtual void onViewModelInstanceViewModelNameReceived(
      const rive::ViewModelInstanceHandle,
      uint64_t,
      std::string Name) override
  {
    OnAnswer(
        FRiveFileEditor::EListItemAnswer::ViewModelName,
        UTF8_TO_TCHAR(Name.c_str()));
  }

  virtual void onViewModelInstanceNameReceived(
      const rive::ViewModelInstanceHandle,
      uint64_t,
      std::string Name) override
  {
    OnAnswer(
        FRiveFileEditor::EListItemAnswer::InstanceName,
        UTF8_TO_TCHAR(Name.c_str()));
  }

  virtual void onViewModelInstanceError(
      const rive::ViewModelInstanceHandle,
      uint64_t,
      std::string) override
  {
    OnAnswer(FRiveFileEditor::EListItemAnswer::Error, FString());
  }

private:
  FOnAnswer OnAnswer;
};
} // namespace RiveFileEditorLists

// The references and listeners of one read. Listeners go first, so a deleted
// reference reports to nobody.
struct FRiveFileEditor::FListRead
{
  uint32 Request = 0;
  TArray<FPreviewListItem> Items;
  TArray<bool> Answered;
  int32 Remaining = 0;
  TArray<TUniquePtr<RiveFileEditorLists::FItemListener>> Listeners;
  TArray<rive::ViewModelInstanceHandle> Handles;

  ~FListRead()
  {
    Listeners.Reset();
    if (IRiveRendererModule::IsAvailable())
    {
      FRiveCommandBuilder& Builder = IRiveRendererModule::GetCommandBuilder();
      for (const rive::ViewModelInstanceHandle Handle : Handles)
      {
        Builder.DestroyViewModel(Handle);
      }
    }
  }
};

namespace RiveFileEditorLists
{
// Drops a read on the next game thread task: its listeners may be the ones
// the command queue is calling right now.
void Retire(TSharedPtr<FRiveFileEditor::FListRead> Read)
{
  if (Read.IsValid())
  {
    AsyncTask(ENamedThreads::GameThread, [Read = MoveTemp(Read)]() {});
  }
}
} // namespace RiveFileEditorLists

void FRiveFileEditor::ReadPreviewList(
    URiveViewModel* Owner,
    const FString& ListName)
{
  const TPair<FObjectKey, FString> Key(FObjectKey(Owner), ListName);
  FPreviewList& List = PreviewLists.FindOrAdd(Key);
  // A newer read, or a rebuilt preview, makes this one's answer stale.
  const uint32 Request = List.Request = ++PreviewListRequests;
  int32 Size = 0;
  Owner->GetListSize(ListName, Size);
  List.ReadSize = Size;
  if (List.ExpectedSize == INDEX_NONE)
  {
    List.ExpectedSize = Size;
  }
  WatchListOwner(Owner);

  TSharedPtr<FListRead> Read = MakeShared<FListRead>();
  Read->Request = Request;
  Read->Items.SetNum(Size);
  Read->Answered.Init(false, Size);
  Read->Remaining = Size;
  TSharedPtr<FListRead> Previous;
  ListReads.RemoveAndCopyValue(Key, Previous);
  RiveFileEditorLists::Retire(MoveTemp(Previous));
  ListReads.Add(Key, Read);

  // Each item is referenced through its list, as a nested view model is
  // through its path, then asked which view model and instance it is.
  TWeakPtr<FRiveFileEditor> WeakEditor = StaticCastSharedRef<FRiveFileEditor>(
      AsShared());
  FRiveCommandBuilder& Builder = IRiveRendererModule::GetCommandBuilder();
  for (int32 Index = 0; Index < Size; ++Index)
  {
    Read->Listeners.Add(MakeUnique<RiveFileEditorLists::FItemListener>(
        [WeakEditor, Key, Request, Index](
            EListItemAnswer Answer,
            FString Value) {
          if (TSharedPtr<FRiveFileEditor> This = WeakEditor.Pin())
          {
            This->OnListItemAnswer(Key, Request, Index, Answer, Value);
          }
        }));
    const rive::ViewModelInstanceHandle Handle = Builder.RefListViewModel(
        Owner->GetNativeHandle(),
        ListName,
        Index,
        Read->Listeners.Last().Get());
    Read->Handles.Add(Handle);
    Builder.RequestViewModelName(Handle);
    Builder.RequestViewModelInstanceName(Handle);
  }
  if (Size == 0)
  {
    AsyncTask(ENamedThreads::GameThread, [WeakEditor, Key, Request]() {
      if (TSharedPtr<FRiveFileEditor> This = WeakEditor.Pin())
      {
        This->FinishListRead(Key, Request);
      }
    });
  }
}

void FRiveFileEditor::OnListItemAnswer(
    const TPair<FObjectKey, FString>& Key,
    uint32 Request,
    int32 Index,
    EListItemAnswer Answer,
    const FString& Value)
{
  const TSharedPtr<FListRead> Read = ListReads.FindRef(Key);
  if (!Read || Read->Request != Request ||
      !Read->Answered.IsValidIndex(Index) || Read->Answered[Index])
  {
    return;
  }
  // The queue answers in order: the view model's name, then the
  // instance's, so the instance's name ends the item.
  switch (Answer)
  {
    case EListItemAnswer::ViewModelName:
      Read->Items[Index].ViewModelName = Value;
      return;
    case EListItemAnswer::InstanceName:
      Read->Items[Index].InstanceName = Value;
      break;
    case EListItemAnswer::Error:
      break;
  }
  Read->Answered[Index] = true;
  if (--Read->Remaining == 0)
  {
    TWeakPtr<FRiveFileEditor> WeakEditor = StaticCastSharedRef<FRiveFileEditor>(
        AsShared());
    AsyncTask(ENamedThreads::GameThread, [WeakEditor, Key, Request]() {
      if (TSharedPtr<FRiveFileEditor> This = WeakEditor.Pin())
      {
        This->FinishListRead(Key, Request);
      }
    });
  }
}

void FRiveFileEditor::FinishListRead(
    const TPair<FObjectKey, FString>& Key,
    uint32 Request)
{
  const TSharedPtr<FListRead> Read = ListReads.FindRef(Key);
  if (!Read || Read->Request != Request)
  {
    return;
  }
  ListReads.Remove(Key);
  FPreviewList* List = PreviewLists.Find(Key);
  URiveViewModel* Owner = Cast<URiveViewModel>(Key.Key.ResolveObjectPtr());
  if (!List || List->Request != Request || !Owner || !RiveFile)
  {
    return;
  }
  const TArray<FPreviewListItem>& Items = Read->Items;
  // Items added here are the view models this editor made and appended, so
  // they can be edited. The file's get a view-only reference, kept across
  // reads when the same instance is still there: match old view-only items
  // to new in order, by view model and name.
  const TArray<FPreviewListItem> OldItems = MoveTemp(List->Items);
  const TArray<TStrongObjectPtr<URiveViewModel>> OldViewModels = MoveTemp(
      List->ViewModels);
  const TArray<bool> OldEditable = MoveTemp(List->Editable);
  List->Items = Items;
  List->ViewModels.Reset();
  List->Editable.Reset();
  int32 NextOld = 0;
  for (int32 Index = 0; Index < Items.Num(); ++Index)
  {
    const FPreviewAddedItem* Added = List->Added.FindByPredicate(
        [Index](const FPreviewAddedItem& Item) { return Item.Index == Index; });
    if (Added && Added->ViewModel.IsValid())
    {
      List->ViewModels.Add(Added->ViewModel);
      List->Editable.Add(true);
      continue;
    }
    List->Editable.Add(false);
    int32 Old = NextOld;
    while (Old < OldItems.Num() &&
           (OldEditable[Old] ||
            OldItems[Old].ViewModelName != Items[Index].ViewModelName ||
            OldItems[Old].InstanceName != Items[Index].InstanceName))
    {
      ++Old;
    }
    if (OldItems.IsValidIndex(Old) && OldViewModels.IsValidIndex(Old) &&
        OldViewModels[Old].IsValid())
    {
      List->ViewModels.Add(OldViewModels[Old]);
      NextOld = Old + 1;
      continue;
    }
    List->ViewModels.Emplace(
        MakeViewOnlyListItem(Owner, Key.Value, Index, Items[Index]));
  }
  List->Applied = Request;
  List->bReady = true;
  // One refresh once every list being read is in.
  for (const auto& Entry : PreviewLists)
  {
    if (Entry.Value.Request != Entry.Value.Applied)
    {
      return;
    }
  }
  RefreshViewModelTab();
}

URiveViewModel* FRiveFileEditor::MakeViewOnlyListItem(
    URiveViewModel* Owner,
    const FString& ListName,
    int32 Index,
    const FPreviewListItem& Item) const
{
  const FViewModelDefinition* Definition = GetViewModelDefinition(
      Item.ViewModelName);
  UClass* Class = Definition ? RiveFile->GetGeneratedClassForViewModel(
                                   *Definition->Name)
                             : nullptr;
  if (!Class)
  {
    return nullptr;
  }
  // Not bound to the owner: nothing edits it, and it still hears Rive.
  URiveViewModel* ViewModel = NewObject<URiveViewModel>(
      GetTransientPackage(),
      Class);
  ViewModel->InitializeReferenced(
      IRiveRendererModule::GetCommandBuilder(),
      RiveFile,
      *Definition,
      Owner->GetNativeHandle(),
      ListName,
      Item.InstanceName,
      Index);
  return ViewModel;
}

void FRiveFileEditor::ExpectListSize(FPreviewList& List, int32 Size)
{
  // An edit that leaves the size as it was reports nothing.
  if (Size != List.ExpectedSize)
  {
    List.ExpectedSize = Size;
    List.PendingSizes.Add(Size);
  }
}

void FRiveFileEditor::WatchListOwner(URiveViewModel* Owner)
{
  const FObjectKey Key(Owner);
  if (ListOwners.Contains(Key))
  {
    return;
  }
  // Rive reports a list's new size after any change to it, ours or its
  // own, and the owner broadcasts a change once it has it.
  ListOwners.Add(
      Key,
      Owner->OnViewModelChanged().AddSP(
          this,
          &FRiveFileEditor::OnListOwnerChanged,
          TWeakObjectPtr<URiveViewModel>(Owner)));
}

void FRiveFileEditor::OnListOwnerChanged(
    TWeakObjectPtr<URiveViewModel> WeakOwner)
{
  URiveViewModel* Owner = WeakOwner.Get();
  if (!Owner)
  {
    return;
  }
  TArray<FString> Stale;
  for (auto& Entry : PreviewLists)
  {
    int32 Size = 0;
    if (Entry.Key.Key != FObjectKey(Owner) ||
        !Owner->GetListSize(Entry.Key.Value, Size) ||
        Size == Entry.Value.ReadSize)
    {
      continue;
    }
    // A size one of this editor's edits will report, or reports as it
    // catches up, keeps track of the items added here; any other means Rive
    // changed the list itself.
    FPreviewList& List = Entry.Value;
    const int32 Pending = List.PendingSizes.IndexOfByKey(Size);
    if (Pending != INDEX_NONE)
    {
      List.PendingSizes.RemoveAt(0, Pending + 1);
    }
    else if (Size != List.ExpectedSize)
    {
      List.Added.Reset();
      List.PendingSizes.Reset();
      List.ExpectedSize = Size;
    }
    Stale.Add(Entry.Key.Value);
  }
  for (const FString& ListName : Stale)
  {
    ReadPreviewList(Owner, ListName);
  }
}

void FRiveFileEditor::ResetPreviewLists()
{
  for (const auto& Entry : ListOwners)
  {
    if (URiveViewModel* Owner = Cast<URiveViewModel>(
            Entry.Key.ResolveObjectPtr()))
    {
      Owner->OnViewModelChanged().Remove(Entry.Value);
    }
  }
  ListOwners.Reset();
  for (auto& Entry : ListReads)
  {
    RiveFileEditorLists::Retire(MoveTemp(Entry.Value));
  }
  ListReads.Reset();
  PreviewLists.Reset();
}

void FRiveFileEditor::AddPreviewListItem(
    URiveViewModel* Owner,
    const FString& ListName,
    const FString& ViewModelName,
    const FString& InstanceName)
{
  if (!Owner || !RiveFile)
  {
    return;
  }
  if (URiveViewModel* Item = URiveFile::CreateViewModelByName(
          RiveFile,
          ViewModelName,
          InstanceName))
  {
    Owner->AppendToList(ListName, Item);
    // Kept to edit through: AppendToList binds it to the owner, so its
    // edits reach the preview. It goes at the end.
    if (FPreviewList* List = PreviewLists.Find({FObjectKey(Owner), ListName}))
    {
      List->Added.Add({List->ExpectedSize, TStrongObjectPtr(Item)});
      ExpectListSize(*List, List->ExpectedSize + 1);
    }
    BindingLog->Add(
        FRiveBindingLog::EKind::Edit,
        FString::Printf(
            TEXT("Added %s \"%s\" to %s.%s (preview)"),
            *ViewModelName,
            *InstanceName,
            *BindingLog->GetPath(Owner),
            *ListName));
  }
}

void FRiveFileEditor::RemovePreviewListItem(
    URiveViewModel* Owner,
    const FString& ListName,
    int32 Index)
{
  if (Owner)
  {
    Owner->RemoveFromListAtIndex(ListName, Index);
    if (FPreviewList* List = PreviewLists.Find({FObjectKey(Owner), ListName}))
    {
      List->Added.RemoveAll([Index](const FPreviewAddedItem& Item) {
        return Item.Index == Index;
      });
      for (FPreviewAddedItem& Item : List->Added)
      {
        Item.Index -= Item.Index > Index ? 1 : 0;
      }
      ExpectListSize(*List, FMath::Max(0, List->ExpectedSize - 1));
    }
    BindingLog->Add(
        FRiveBindingLog::EKind::Edit,
        FString::Printf(
            TEXT("Removed %s.%s[%d] (preview)"),
            *BindingLog->GetPath(Owner),
            *ListName,
            Index));
  }
}

void FRiveFileEditor::ClearPreviewList(
    URiveViewModel* Owner,
    const FString& ListName)
{
  if (Owner)
  {
    Owner->ClearList(ListName);
    if (FPreviewList* List = PreviewLists.Find({FObjectKey(Owner), ListName}))
    {
      List->Added.Reset();
      ExpectListSize(*List, 0);
    }
    BindingLog->Add(
        FRiveBindingLog::EKind::Edit,
        FString::Printf(
            TEXT("Cleared %s.%s (preview)"),
            *BindingLog->GetPath(Owner),
            *ListName));
  }
}

const FViewModelDefinition* FRiveFileEditor::GetViewModelDefinition(
    const FString& Name) const
{
  return RiveFile ? RiveFile->ViewModelDefinitions.FindByPredicate(
                        [&Name](const FViewModelDefinition& Definition) {
                          return Definition.Name == Name;
                        })
                  : nullptr;
}

TArray<FString> FRiveFileEditor::GetEnumValues(const FString& EnumName) const
{
  if (RiveFile)
  {
    for (const FEnumDefinition& Enum : RiveFile->EnumDefinitions)
    {
      if (Enum.Name == EnumName)
      {
        return Enum.Values;
      }
    }
  }
  return {};
}

FString FRiveFileEditor::GetDefaultInstanceName() const
{
  const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition();
  if (!ViewModel)
  {
    return FString();
  }
  // The artboard's own default instance belongs to its default view model.
  const FArtboardDefinition* Artboard = GetPreviewDefinition();
  if (Artboard && ViewModel->Name == Artboard->DefaultViewModel &&
      !Artboard->DefaultViewModelInstance.IsEmpty())
  {
    return Artboard->DefaultViewModelInstance;
  }
  return ViewModel->DefaultInstanceName;
}

FString FRiveFileEditor::GetPreviewInstanceName() const
{
  if (const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition())
  {
    if (const FString* Picked = PreviewInstanceByViewModel.Find(
            ViewModel->Name))
    {
      return *Picked;
    }
  }
  return GetDefaultInstanceName();
}

void FRiveFileEditor::SelectPreviewInstance(FString InstanceName)
{
  const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition();
  if (!ViewModel || InstanceName == GetPreviewInstanceName())
  {
    return;
  }
  PreviewInstanceByViewModel.Add(ViewModel->Name, InstanceName);
  // Rebuild the preview rather than rebinding the running state machine, so
  // each instance starts from a fresh state machine, as it would in game.
  RefreshViewport();
}

void FRiveFileEditor::ApplyPreviewInstance()
{
  const FViewModelDefinition* ViewModel = GetPreviewViewModelDefinition();
  if (!PreviewArtboard || !ViewModel)
  {
    return;
  }
  const FString* Picked = PreviewInstanceByViewModel.Find(ViewModel->Name);
  if (Picked && !GetPreviewInstanceChoices().Contains(*Picked))
  {
    // A reimport can remove the picked instance.
    PreviewInstanceByViewModel.Remove(ViewModel->Name);
    Picked = nullptr;
  }
  if (!Picked && ViewModel->Name == GetDefaultViewModelName())
  {
    // Auto-bind already bound the default instance.
    return;
  }
  if (URiveViewModel* Instance = URiveFile::CreateViewModelByName(
          RiveFile,
          ViewModel->Name,
          Picked ? *Picked : GetDefaultInstanceName()))
  {
    PreviewArtboard->SetViewModel(Instance);
  }
}

void FRiveFileEditor::RefreshViewModelTab()
{
  if (!ViewModelDetailsView)
  {
    return;
  }
  URiveViewModel* ViewModel = PreviewArtboard && GetPreviewViewModelDefinition()
                                  ? PreviewArtboard->GetBoundViewModel()
                                  : nullptr;
  ViewModelDetailsView->SetObject(ViewModel, true);

  // TODO: Rework with the binding refactor. The artboard draws without its
  // view model classes, but nothing here can show or edit its values.
  if (ViewModelTabSwitcher)
  {
    const FViewModelDefinition* Definition = GetPreviewViewModelDefinition();
    const bool bMissingClasses = !IsValid(RiveFile) ||
                                 !RiveFile->GetHasData() ||
                                 (Definition &&
                                  !RiveFile->GetGeneratedClassForViewModel(
                                      *Definition->Name));
    ViewModelTabSwitcher->SetActiveWidgetIndex(bMissingClasses ? 1 : 0);
  }
}

TSharedRef<SWidget> FRiveFileEditor::MakeViewModelPicker()
{
  const FSlateFontInfo Font = IDetailLayoutBuilder::GetDetailFont();
  const TWeakPtr<FRiveFileEditor>
      WeakEditor = StaticCastSharedRef<FRiveFileEditor>(AsShared());
  auto Label = [](const FString& Name, const FString& Default) {
    if (Name.IsEmpty())
    {
      return LOCTEXT("NoViewModel", "None");
    }
    return Name == Default ? FText::Format(
                                 LOCTEXT("DefaultViewModel", "{0} (default)"),
                                 FText::FromString(Name))
                           : FText::FromString(Name);
  };
  // Shown while the pick isn't the artboard's default.
  auto Note = [WeakEditor]() {
    TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
    const FArtboardDefinition* Artboard = P ? P->GetPreviewDefinition()
                                            : nullptr;
    if (!Artboard || Artboard->DefaultViewModel.IsEmpty() ||
        P->GetPreviewViewModelName() == Artboard->DefaultViewModel)
    {
      return FText::GetEmpty();
    }
    return FText::Format(
        LOCTEXT(
            "NotDefaultViewModel",
            "Not {0}'s default view model ({1}). Binds made for {1} may not "
            "resolve."),
        FText::FromString(Artboard->Name),
        FText::FromString(Artboard->DefaultViewModel));
  };

  return SNew(SVerticalBox).Visibility_Lambda([WeakEditor]() {
    TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
    return P && P->GetPreviewDefinition() ? EVisibility::Visible
                                          : EVisibility::Collapsed;
  }) +
         SVerticalBox::Slot().AutoHeight().Padding(8.f, 6.f, 8.f, 4.f)
             [SNew(SHorizontalBox) +
              SHorizontalBox::Slot()
                  .AutoWidth()
                  .VAlign(VAlign_Center)
                  .Padding(0.f, 0.f, 12.f, 0.f)
                      [SNew(STextBlock)
                           .Font(Font)
                           .Text(LOCTEXT("ViewModelPicker", "View Model"))] +
              SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                  [SNew(SBox).MinDesiredWidth(170.f)
                       [SNew(SComboButton)
                            .IsEnabled_Lambda([WeakEditor]() {
                              TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                              return P && P->CanPickViewModel();
                            })
                            .ToolTipText_Lambda([WeakEditor]() {
                              TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                              const FArtboardDefinition*
                                  Artboard = P ? P->GetPreviewDefinition()
                                               : nullptr;
                              if (!Artboard || P->CanPickViewModel())
                              {
                                return FText::GetEmpty();
                              }
                              return FText::Format(
                                  LOCTEXT(
                                      "NoStateMachineToBind",
                                      "{0} has no state machine, so no view "
                                      "model can be bound."),
                                  FText::FromString(Artboard->Name));
                            })
                            .OnGetMenuContent_Lambda(
                                [WeakEditor, Label]() -> TSharedRef<SWidget> {
                                  FMenuBuilder MenuBuilder(true, nullptr);
                                  TSharedPtr<FRiveFileEditor> P = WeakEditor
                                                                      .Pin();
                                  if (!P)
                                  {
                                    return MenuBuilder.MakeWidget();
                                  }
                                  const FString
                                      Default = P->GetDefaultViewModelName();
                                  for (const FString& Name :
                                       P->GetViewModelChoices())
                                  {
                                    MenuBuilder.AddMenuEntry(
                                        Label(Name, Default),
                                        FText::GetEmpty(),
                                        FSlateIcon(),
                                        FUIAction(
                                            FExecuteAction::CreateLambda(
                                                [WeakEditor, Name]() {
                                                  if (TSharedPtr<
                                                          FRiveFileEditor>
                                                          E = WeakEditor.Pin())
                                                  {
                                                    E->SelectPreviewViewModel(
                                                        Name);
                                                  }
                                                }),
                                            FCanExecuteAction(),
                                            FIsActionChecked::CreateLambda(
                                                [WeakEditor, Name]() {
                                                  TSharedPtr<FRiveFileEditor>
                                                      E = WeakEditor.Pin();
                                                  return E &&
                                                         E->GetPreviewViewModelName() ==
                                                             Name;
                                                })),
                                        NAME_None,
                                        EUserInterfaceActionType::RadioButton);
                                  }
                                  return MenuBuilder.MakeWidget();
                                })
                            .ButtonContent()
                                [SNew(STextBlock)
                                     .Font(Font)
                                     .Text_Lambda([WeakEditor, Label]() {
                                       TSharedPtr<FRiveFileEditor>
                                           P = WeakEditor.Pin();
                                       return P ? Label(
                                                      P->GetPreviewViewModelName(),
                                                      P->GetDefaultViewModelName())
                                                : FText::GetEmpty();
                                     })]]]] +
         SVerticalBox::Slot().AutoHeight().Padding(
             8.f,
             0.f,
             8.f,
             6.f)[SNew(STextBlock)
                      .Font(Font)
                      .AutoWrapText(true)
                      .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                      .Text_Lambda(Note)
                      .Visibility_Lambda([Note]() {
                        return Note().IsEmpty() ? EVisibility::Collapsed
                                                : EVisibility::Visible;
                      })];
}

TSharedRef<SWidget> FRiveFileEditor::MakeViewModelSummary()
{
  const FSlateFontInfo Font = IDetailLayoutBuilder::GetDetailFont();
  auto MakeCell = [this, &Font](TFunction<FText()> GetText) {
    return SNew(STextBlock).Font(Font).Text_Lambda(MoveTemp(GetText));
  };

  return SNew(SVerticalBox) +
         SVerticalBox::Slot().AutoHeight().Padding(10.f, 8.f, 10.f, 4.f)
             [SNew(SGridPanel).FillColumn(0, 1.f).FillColumn(1, 1.f) +
              SGridPanel::Slot(0, 0).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                return FText::Format(
                    LOCTEXT("SummaryArtboard", "Artboard: {0}"),
                    GetArtboardLabel());
              })] +
              SGridPanel::Slot(1, 0).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                const FViewModelDefinition*
                    ViewModel = GetPreviewViewModelDefinition();
                return FText::Format(
                    LOCTEXT("SummaryViewModel", "View Model: {0}"),
                    ViewModel ? FText::FromString(ViewModel->Name)
                              : LOCTEXT("SummaryNone", "None"));
              })] +
              SGridPanel::Slot(0, 1).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                const FArtboardDefinition* Artboard = GetPreviewDefinition();
                const FVector2D Size = Artboard ? Artboard->DefaultArtboardSize
                                                : FVector2D::ZeroVector;
                return FText::Format(
                    LOCTEXT("SummarySize", "Size: {0} x {1}"),
                    FText::AsNumber(FMath::RoundToInt(Size.X)),
                    FText::AsNumber(FMath::RoundToInt(Size.Y)));
              })] +
              SGridPanel::Slot(1, 1).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                const FViewModelDefinition*
                    ViewModel = GetPreviewViewModelDefinition();
                return ViewModel
                           ? FText::Format(
                                 LOCTEXT(
                                     "SummaryInstances",
                                     "Instances: {0} (+ Blank)"),
                                 FText::AsNumber(
                                     ViewModel->InstanceNames.Num()))
                           : LOCTEXT("SummaryNoInstances", "Instances: None");
              })] +
              SGridPanel::Slot(0, 2).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                return FText::Format(
                    LOCTEXT("SummaryStateMachine", "State Machine: {0}"),
                    GetStateMachineLabel());
              })] +
              SGridPanel::Slot(1, 2).Padding(
                  FMargin(0.f, 1.f))[MakeCell([this]() {
                return FText::Format(
                    LOCTEXT("SummaryBound", "Bound: {0}"),
                    GetPreviewViewModelDefinition()
                        ? FText::FromString(GetPreviewInstanceName())
                        : LOCTEXT("SummaryNone", "None"));
              })]] +
         SVerticalBox::Slot().AutoHeight().Padding(
             10.f,
             2.f,
             10.f,
             6.f)[SNew(STextBlock)
                      .Font(Font)
                      .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                      .AutoWrapText(true)
                      .Text_Lambda([this]() {
                        return GetPreviewViewModelDefinition()
                                   ? LOCTEXT(
                                         "SummaryNeverSaved",
                                         "Preview values reset when the editor "
                                         "closes. They are never saved.")
                                   : LOCTEXT(
                                         "SummaryNoViewModel",
                                         "This artboard has no view model.");
                      })];
}

TSharedRef<SDockTab> FRiveFileEditor::SpawnTab_ViewModelTab(
    const FSpawnTabArgs& Args)
{
  FPropertyEditorModule& PropertyEditorModule = FModuleManager::
      LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");

  FDetailsViewArgs DetailsViewArgs;
  DetailsViewArgs.NameAreaSettings = FDetailsViewArgs::HideNameArea;
  DetailsViewArgs.bHideSelectionTip = true;
  DetailsViewArgs.bAllowSearch = true;
  ViewModelDetailsView = PropertyEditorModule.CreateDetailView(DetailsViewArgs);
  ViewModelDetailsView->RegisterInstancedCustomPropertyLayout(
      URiveViewModel::StaticClass(),
      FOnGetDetailCustomizationInstance::CreateStatic(
          &FRiveViewModelDetails::MakeInstance,
          TWeakPtr<FRiveFileEditor>(
              StaticCastSharedRef<FRiveFileEditor>(AsShared()))));

  TSharedRef<SDockTab> Tab =
      SNew(SDockTab).Label(LOCTEXT("ViewModelTabTitle", "View Model"))
          [SNew(SVerticalBox) +
           SVerticalBox::Slot().AutoHeight()[MakeViewModelPicker()] +
           SVerticalBox::Slot().FillHeight(1.f)
               [SAssignNew(ViewModelTabSwitcher, SWidgetSwitcher) +
                SWidgetSwitcher::Slot()
                    [SNew(SVerticalBox) +
                     SVerticalBox::Slot().AutoHeight()[MakeViewModelSummary()] +
                     SVerticalBox::Slot().FillHeight(
                         1.f)[ViewModelDetailsView.ToSharedRef()]] +
                SWidgetSwitcher::Slot()
                    .HAlign(HAlign_Center)
                    .VAlign(VAlign_Center)
                    .Padding(16.f)
                        [SNew(STextBlock)
                             .AutoWrapText(true)
                             .Justification(ETextJustify::Center)
                             .Text(LOCTEXT(
                                 "ViewModelTabNoClasses",
                                 "This artboard's view model classes weren't found."
                                 "\n\nUntil they're available, it's shown unbound and may "
                                 "not look as you expect."
                                 "\n\nThey may still be generating."
                                 "\n\nIf they don't appear, reimport the file to create them."))]]];
  RefreshViewModelTab();
  return Tab;
}

TSharedRef<SDockTab> FRiveFileEditor::SpawnTab_DetailsTabID(
    const FSpawnTabArgs& Args)
{
  DetailsTab = SNew(SDockTab).Label(LOCTEXT("DetailsTitle", "Details"));

  FPropertyEditorModule& PropertyEditorModule = FModuleManager::
      LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");

  FDetailsViewArgs DetailsViewArgs;
  DetailsViewArgs.NameAreaSettings = FDetailsViewArgs::HideNameArea;
  DetailsViewArgs.bHideSelectionTip = true;
  DetailsViewArgs.bAllowSearch = true;
  DetailsAssetView = PropertyEditorModule.CreateDetailView(DetailsViewArgs);

  if (RiveFile)
  {
    DetailsAssetView->SetObject(RiveFile);
  }

  DetailsTab->SetContent(DetailsAssetView.ToSharedRef());

  return DetailsTab.ToSharedRef();
}

#undef LOCTEXT_NAMESPACE
