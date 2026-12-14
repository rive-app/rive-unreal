// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "Containers/Ticker.h"
#include "FieldNotificationId.h"
#include "Rive/RiveViewModel.h"
#include "UObject/ObjectKey.h"
#include "UObject/StrongObjectPtr.h"

#include "RiveBindingLog.generated.h"

class FRiveBindingLog;
class SWidget;

/** Hears one trigger fire in Rive. Triggers aren't field notifies, so the log
 * binds one of these to the trigger's delegate on the view model. */
UCLASS(Transient)
class URiveBindingLogTriggerListener : public UObject
{
  GENERATED_BODY()

public:
  UFUNCTION()
  void Fired(URiveViewModel* ViewModel);

  TWeakPtr<FRiveBindingLog> Log;
  FString TriggerName;
};

/**
 * The asset editor's Binding Log: what the preview's data binding did, one
 * line per event, each also written to LogRiveDataBinding. It watches the
 * view models the View Model tab shows, so changes Rive makes show too.
 * See "Binding Log" in Plugins/Rive/docs/architecture.md.
 */
class RIVEEDITOR_API FRiveBindingLog : public TSharedFromThis<FRiveBindingLog>
{
public:
  enum class EKind : uint8
  {
    /** Instance bound, artboard or state machine picked, preview restarted. */
    Binding,
    /** Values set, reset or fired, and list edits, from the View Model tab. */
    Edit,
    /** Values Rive changed itself, such as from the state machine. */
    Rive,
  };

  struct FEntry
  {
    FDateTime Time;
    EKind Kind;
    FString Text;
    /** Repeated edits of one value (a drag) update one line. */
    FString MergeKey;
    double Updated = 0.0;
  };

  explicit FRiveBindingLog(const FString& InAssetName);
  ~FRiveBindingLog();

  void Add(EKind Kind, const FString& Text, const FString& MergeKey = {});
  void Clear();
  const TArray<TSharedPtr<FEntry>>& GetEntries() const { return Entries; }
  FSimpleMulticastDelegate OnChanged;

  /** Logs changes to a shown view model's values. InstanceKey names the
   * instance, so views of one instance through several objects agree. */
  void Watch(
      URiveViewModel* ViewModel,
      const FString& Path,
      const FString& InstanceKey,
      const TArray<FRivePropertyData>& Properties);
  void UnwatchAll();
  /** Where a watched view model is shown, such as "Player.stats". */
  FString GetPath(const URiveViewModel* ViewModel) const;

  /** Value changes inside one of these are the View Model tab's own edits:
   * logged as one line when it ends, and their echoes from Rive dropped. */
  class FScopedEdit
  {
  public:
    FScopedEdit(TSharedPtr<FRiveBindingLog> InLog, FString InVerb);
    ~FScopedEdit();

  private:
    TSharedPtr<FRiveBindingLog> Log;
  };

  /** A trigger fired from the View Model tab, and one heard from Rive. */
  void LogPreviewTrigger(URiveViewModel* ViewModel, const FString& Name);
  void OnTriggerFired(URiveViewModel* ViewModel, const FString& Name);

private:
  struct FWatched
  {
    TWeakObjectPtr<URiveViewModel> ViewModel;
    FString Path;
    FString InstanceKey;
    TMap<FName, FRivePropertyData> Fields;
    TArray<TStrongObjectPtr<URiveBindingLogTriggerListener>> Triggers;
  };
  struct FChange
  {
    FString Path;
    FString Value;
    FString MergeKey;
  };

  void OnFieldChanged(UObject* Object, UE::FieldNotification::FFieldId Field);
  /** Drops the pending echo of an edit; true if Value was one. */
  bool ConsumeEcho(const FString& Key, const FString& Value);
  void Output(const FEntry& Entry) const;
  bool FlushMerged(float DeltaTime);

  FString AssetName;
  TArray<TSharedPtr<FEntry>> Entries;
  /** The last line while it may still merge; written out once it can't. */
  TSharedPtr<FEntry> Unwritten;
  FTSTicker::FDelegateHandle FlushTicker;

  TMap<FObjectKey, FWatched> Watched;
  /** Last value logged per instance property, and edits awaiting an echo. */
  TMap<FString, FString> LastValues;
  TMap<FString, TArray<TPair<FString, double>>> PendingEchoes;

  int32 EditDepth = 0;
  FString EditVerb;
  TArray<FChange> EditChanges;
};

/** The Binding Log tab's contents: Clear, search, filters and the lines. */
RIVEEDITOR_API TSharedRef<SWidget> MakeBindingLogWidget(
    TSharedRef<FRiveBindingLog> Log);
