// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "Containers/Ticker.h"
#include "RivePreviewArtboard.h"
#include "RivePreviewDisplay.h"
#include "Rive/RiveViewModel.h"
#include "Toolkits/AssetEditorToolkit.h"
#include "UObject/ObjectKey.h"
#include "UObject/StrongObjectPtr.h"

class FRiveBindingLog;
class URiveFile;
class URiveViewModel;
class IDetailsView;
class FToolBarBuilder;
class SBox;
class SRiveLeafWidget;
struct FArtboardDefinition;
struct FViewModelDefinition;

class RIVEEDITOR_API FRiveFileEditor : public FAssetEditorToolkit
{
public:
  virtual ~FRiveFileEditor() override;
  void Initialize(
      URiveFile* InRiveFile,
      const EToolkitMode::Type InMode,
      const TSharedPtr<IToolkitHost>& InToolkitHost);

  //~ BEGIN IToolkit interface
  virtual FText GetBaseToolkitName() const override;
  virtual FName GetToolkitFName() const override;
  virtual FLinearColor GetWorldCentricTabColorScale() const override;
  virtual FString GetWorldCentricTabPrefix() const override;
  virtual void RegisterTabSpawners(
      const TSharedRef<class FTabManager>& TabManager) override;
  //~ END : IToolkit Interface

public:
  TSharedRef<SDockTab> SpawnTab_RiveViewportTab(const FSpawnTabArgs& Args);

  TSharedRef<SDockTab> SpawnTab_DetailsTabID(const FSpawnTabArgs& Args);
  TSharedRef<SDockTab> SpawnTab_ViewModelTab(const FSpawnTabArgs& Args);
  TSharedRef<SDockTab> SpawnTab_BindingLogTab(const FSpawnTabArgs& Args);

  /** The Binding Log, for the View Model tab to report its edits to. */
  TSharedPtr<FRiveBindingLog> GetBindingLog() const { return BindingLog; }

  /** Shows another of the file's artboards, as the toolbar's artboard menu
   * does. */
  void SelectArtboard(FString ArtboardName);

  /** The view model the preview binds: the artboard's default unless one
   * was picked for that artboard, any of the file's or none (empty). Picks
   * last for this editor session and are never saved. See "Preview view
   * model" in Plugins/Rive/docs/architecture.md. */
  TArray<FString> GetViewModelChoices() const;
  FString GetDefaultViewModelName() const;
  FString GetPreviewViewModelName() const;
  bool CanPickViewModel() const;
  void SelectPreviewViewModel(FString ViewModelName);
  /** The preview's artboard, for tests that read what the command server
   * bound to its state machine. */
  URiveArtboard* GetPreviewArtboard() const;

  /** The preview's view model, its instances and the instance the preview
   * shows, for the View Model tab. The picked instance lasts for this editor
   * session, per view model, and is never saved. */
  const FViewModelDefinition* GetPreviewViewModelDefinition() const;
  TArray<FString> GetPreviewInstanceChoices() const;
  FString GetDefaultInstanceName() const;
  FString GetPreviewInstanceName() const;
  void SelectPreviewInstance(FString InstanceName);
  /** The values of one of the file's enums, for enum property rows. */
  TArray<FString> GetEnumValues(const FString& EnumName) const;
  /** Any of the file's view models by name, for nested view model rows. */
  const FViewModelDefinition* GetViewModelDefinition(const FString& Name) const;
  TArray<FString> GetViewModelNames() const;
  /** The view model bound to the preview artboard, if any. */
  URiveViewModel* GetPreviewViewModel() const;
  /** The file's artboards, and a new one to set as an artboard value. */
  TArray<FString> GetArtboardNames() const;
  URiveArtboard* CreateArtboardValue(const FString& ArtboardName) const;

  /** Which view model and instance an item of a list is. InstanceName is
   * empty for an unnamed instance. */
  struct FPreviewListItem
  {
    FString ViewModelName;
    FString InstanceName;
  };
  /** An item added in this editor, and where it is in its list now. */
  struct FPreviewAddedItem
  {
    int32 Index = 0;
    TStrongObjectPtr<URiveViewModel> ViewModel;
  };
  /** A list on the preview: which instance each item is, and a view model
   * per item to show it through. Only items added in this editor can be
   * edited (Editable); the file's are view-only. Read through the command
   * queue, so the first call returns nullptr and refreshes the View Model tab
   * once it's read. See "List rows" in Plugins/Rive/docs/architecture.md. */
  struct FPreviewList
  {
    TArray<FPreviewListItem> Items;
    TArray<TStrongObjectPtr<URiveViewModel>> ViewModels;
    TArray<bool> Editable;
    /** The latest read asked for, and the one these items came from. */
    uint32 Request = 0;
    uint32 Applied = 0;
    bool bReady = false;
    /** The owner's list size the latest read started from. */
    int32 ReadSize = INDEX_NONE;
    /** Items added here, kept where they are as this editor edits the list.
     * A size change this editor didn't make loses track of them, so they're
     * forgotten and shown view-only from then on. */
    TArray<FPreviewAddedItem> Added;
    /** The size after this editor's edits, and the sizes those edits will
     * report, oldest first. */
    int32 ExpectedSize = INDEX_NONE;
    TArray<int32> PendingSizes;
  };
  /** One item's answer to a list read: its view model's name, its
   * instance's name, or an error. The instance's name, or an error, ends the
   * item. A read's references and listeners live in an FListRead. */
  enum class EListItemAnswer : uint8
  {
    ViewModelName,
    InstanceName,
    Error
  };
  struct FListRead;
  const FPreviewList* GetPreviewList(
      URiveViewModel* Owner,
      const FString& ListName);
  /** Preview-only list edits. A list is read again once its owner reports a
   * new size, so every view of one instance follows. */
  void AddPreviewListItem(
      URiveViewModel* Owner,
      const FString& ListName,
      const FString& ViewModelName,
      const FString& InstanceName);
  void RemovePreviewListItem(
      URiveViewModel* Owner,
      const FString& ListName,
      int32 Index);
  void ClearPreviewList(URiveViewModel* Owner, const FString& ListName);

private:
  /** Binds the picked instance, if one was picked, to the preview artboard. */
  void ApplyPreviewInstance();
  /** Points the View Model tab at the preview's bound view model. */
  void RefreshViewModelTab();
  /** Reads a list's items, keeping its current rows until they arrive. */
  void ReadPreviewList(URiveViewModel* Owner, const FString& ListName);
  void OnListItemAnswer(
      const TPair<FObjectKey, FString>& Key,
      uint32 Request,
      int32 Index,
      EListItemAnswer Answer,
      const FString& Value);
  void FinishListRead(const TPair<FObjectKey, FString>& Key, uint32 Request);
  /** A view-only view model for a list item from the file. */
  URiveViewModel* MakeViewOnlyListItem(
      URiveViewModel* Owner,
      const FString& ListName,
      int32 Index,
      const FPreviewListItem& Item) const;
  /** Records a size this editor's edit will make Rive report. */
  void ExpectListSize(FPreviewList& List, int32 Size);
  /** Re-reads an owner's lists when it reports a new size for them. */
  void WatchListOwner(URiveViewModel* Owner);
  void OnListOwnerChanged(TWeakObjectPtr<URiveViewModel> WeakOwner);
  void ResetPreviewLists();
  TSharedRef<SWidget> MakeViewModelSummary();
  /** The View Model tab's view model picker. Above the tab's details, so it
   * stays while nothing is bound. */
  TSharedRef<SWidget> MakeViewModelPicker();

  /** Fills the viewport tab from the file's current data. Runs when the tab
   * spawns and again each time the file reports its data is ready, which
   * covers a file still loading when the editor opens, and reimports. */
  void RefreshViewport();
  void OnRiveFileDataReady(TObjectPtr<URiveFile> InRiveFile);
  bool RefreshViewportOnTick(float DeltaTime);
  bool AttachPreviewArtboard(float DeltaTime);

  /** Toolbar pickers for the artboard and state machine the preview shows.
   * The choice lasts for this editor session and is never saved. */
  void FillToolbar(FToolBarBuilder& ToolbarBuilder);
  /** Reimport on the toolbar runs the same reimport as Asset > Reimport and
   * the Content Browser. */
  void ExecuteReimport() { Reimport_Execute(); }
  bool CanExecuteReimport() const { return CanReimport(); }
  /** Edit in Rive opens the asset's Rive File link (Details > Source) in the
   * browser; disabled until one is set. */
  void EditInRive() const;
  bool CanEditInRive() const;
  FText GetEditInRiveTooltip() const;
  TSharedRef<SWidget> MakeArtboardMenu();
  TSharedRef<SWidget> MakeStateMachineMenu();
  FText GetArtboardLabel() const;
  FText GetStateMachineLabel() const;
  bool IsArtboardSelected(FString ArtboardName) const;
  void SelectStateMachine(FString StateMachineName);
  bool IsStateMachineSelected(FString StateMachineName) const;

  /** Playback. Pausing stops the preview artboard ticking; Restart builds a
   * fresh artboard. Paused stays paused across restarts and switches. */
  void TogglePlayback();
  void RestartPreview();
  FText GetPlaybackLabel() const;
  FSlateIcon GetPlaybackIcon() const;

  /** The artboard to preview: the picked one if the file still has it,
   * otherwise the file's first artboard. Null when the file has none. */
  const FArtboardDefinition* GetPreviewDefinition() const;

  /** Additional Tab to select mesh/actor to add a 3D preview in the scene. */
  static const FName RiveViewportTabID;
  static const FName DetailsTabID;
  static const FName ViewModelTabID;
  static const FName BindingLogTabID;
  static const FName AppIdentifier;

  TSharedPtr<SDockTab> DetailsTab;
  TSharedPtr<IDetailsView> DetailsAssetView;
  TSharedPtr<IDetailsView> ViewModelDetailsView;
  TSharedPtr<class SWidgetSwitcher> ViewModelTabSwitcher;
  TSharedPtr<FRiveBindingLog> BindingLog;
  /** Picked preview instance per view model name. */
  TMap<FString, FString> PreviewInstanceByViewModel;
  /** Picked view model per artboard name; empty is none. */
  TMap<FString, FString> PreviewViewModelByArtboard;
  /** Lists read from the preview, by owning view model and list name. */
  TMap<TPair<FObjectKey, FString>, FPreviewList> PreviewLists;
  uint32 PreviewListRequests = 0;
  /** Reads in flight, by list, and the owners whose sizes are watched. */
  TMap<TPair<FObjectKey, FString>, TSharedPtr<FListRead>> ListReads;
  TMap<FObjectKey, FDelegateHandle> ListOwners;
  TSharedPtr<SRiveLeafWidget> RiveWidget;
  TSharedPtr<SBox> ViewportContainer;
  FDelegateHandle DataReadyHandle;
  FTSTicker::FDelegateHandle AttachArtboardTicker;
  FTSTicker::FDelegateHandle RefreshViewportTicker;

  /** Preview choices; empty means the first artboard and the artboard's
   * default state machine. */
  FString PreviewArtboardName;
  FString PreviewStateMachineName;
  bool bPreviewPaused = false;
  /** Fit and Alignment from the viewport's pills; session-only. */
  TSharedRef<FRivePreviewDisplay>
      PreviewDisplay = MakeShared<FRivePreviewDisplay>();
  void ApplyPreviewDisplay();
  /** The preview artboard once the leaf widget has it, so the magnified view
   * doesn't draw it before its instance exists. */
  URiveArtboard* GetAttachedPreviewArtboard() const;
  /** True while the viewport shows the preview, not a message. */
  bool bViewportShowsPreview = false;

  /** The viewport's artboard. The leaf widget only holds a weak pointer, so
   * without this the artboard is collected and the viewport goes blank. */
  TStrongObjectPtr<URivePreviewArtboard> PreviewArtboard;

  /** The rive file asset being edited. */
  TObjectPtr<URiveFile> RiveFile;
};
