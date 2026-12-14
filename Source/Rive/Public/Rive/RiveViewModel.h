// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "INotifyFieldValueChanged.h"
#include "UObject/Object.h"
#include "UObject/ObjectKey.h"
#include "UObject/ObjectKey.h"
#include "RiveCommandBuilder.h"
#include "FieldNotificationDelegate.h"
#include "RiveInternalTypes.h"
#include "RiveViewModel.generated.h"

class URiveViewModel;
class URiveArtboard;
class URiveBlobAsset;
class URiveExternalFont;
struct FViewModelDefinition;
struct FRivePropertyData;
class URiveFile;
class UBlueprintGeneratedClass;

// Struct that represents a list property.
USTRUCT(BlueprintType)
struct FRiveList
{
  GENERATED_BODY()

  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RiveFileData")
  FString Path;

  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RiveFileData")
  int32 ListSize = 0;

  // This is not an exhaustive list of view models. It is only to prevent GC
  // of added view models.
  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RiveFileData")
  TArray<TObjectPtr<URiveViewModel>> ViewModels;
};

class URiveTriggerDelegate;
class URiveViewModelSchema;
class FRiveViewModelListener;

struct RIVE_API FRiveViewModelListenerDeleter
{
  void operator()(FRiveViewModelListener* Listener) const;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
    FRiveViewModelTriggered,
    URiveViewModel*,
    TriggeredViewModel);

/**
 *
 */
UCLASS(Blueprintable, BlueprintType)
class RIVE_API URiveViewModel : public UObject, public INotifyFieldValueChanged
{
  GENERATED_BODY()
public:
  void Initialize(
      FRiveCommandBuilder&,
      URiveFile* OwningFile,
      const FViewModelDefinition& InViewModelDefinition,
      const FString& InstanceName);

  // Initialize this view model as a reference to a nested view model instance
  // already bound to a property on the root view model, rather than creating
  // a new instance. The referenced instance's data is owned and driven by the
  // root view model. With a ListIndex, Path is a list on the root view model
  // and this references the item at that index.
  void InitializeReferenced(
      FRiveCommandBuilder& Builder,
      URiveFile* OwningFile,
      const FViewModelDefinition& InViewModelDefinition,
      rive::ViewModelInstanceHandle RootViewModel,
      const FString& Path,
      const FString& InstanceName,
      int32 ListIndex = INDEX_NONE);

  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RiveFileData")
  bool bIsGenerated = false;

  // True when this view model wraps a reference to a nested view model
  // instance bound to a property on the root view model (see
  // InitializeReferenced), rather than being a newly created instance. Its
  // data is owned and driven by the root view model.
  UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RiveFileData")
  bool bIsReferenced = false;

  // Getters for generated view model properties
  // These all use blueprint reflection to get the values. This means you must
  // check HasDefaultValues() before using these or the value returned may be
  // incorrect.

  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetBoolValue(const FString& PropertyName, bool& OutValue) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetColorValue(const FString& PropertyName, FLinearColor& OutColor) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetStringValue(const FString& PropertyName, FString& OutString) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetEnumValue(const FString& PropertyName, FString& EnumValue) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetNumberValue(const FString& PropertyName, float& OutNumber) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool GetListSize(const FString& PropertyName, int32& OutSize) const;
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool GetArtboardValue(
      const FString& PropertyName,
      URiveArtboard*& OutArtboard);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool GetViewModelValue(
      const FString& PropertyName,
      URiveViewModel*& OutViewModel);
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool ContainsListsByName(const FString& ListName) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  // This is a copy that you get. So do not expect to be able to modify the
  // list value here.
  bool GetListByName(const FString ListName, FRiveList& OutList) const;
  UFUNCTION(BlueprintPure, Category = "Rive|Data Binding")
  bool ContainsLists(FRiveList InList) const;
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetBoolValue(const FString& PropertyName, bool InValue);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetColorValue(const FString& PropertyName, FLinearColor InColor);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetStringValue(const FString& PropertyName, const FString& InString);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetEnumValue(const FString& PropertyName, const FString& InEnumValue);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetNumberValue(const FString& PropertyName, float InNumber);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetImageValue(const FString& PropertyName, UTexture* InImage);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetFontValue(const FString& PropertyName, URiveExternalFont* InFont);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetBlobValue(const FString& PropertyName, URiveBlobAsset* InBlob);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetArtboardValue(const FString& PropertyName, URiveArtboard* InArtboard);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool SetViewModelValue(
      const FString& PropertyName,
      URiveViewModel* InViewModel);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool AppendToList(const FString& ListName, URiveViewModel* Value);
  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool InsertToList(
      const FString& ListName,
      int32 Index,
      URiveViewModel* Value);

  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool ClearList(const FString& ListName);

  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool RemoveFromList(const FString& ListName, URiveViewModel* Value);

  UFUNCTION(BlueprintCallable, Category = "Rive|Data Binding")
  bool RemoveFromListAtIndex(const FString& ListName, int32 Index);

  UFUNCTION(
      BlueprintCallable,
      Category = "FieldNotify",
      meta =
          (DisplayName = "Add Field Value Changed Delegate",
           ScriptName = "AddFieldValueChangedDelegate"))
  void K2_AddFieldValueChangedDelegate(
      FFieldNotificationId FieldId,
      FFieldValueChangedDynamicDelegate Delegate);

  UFUNCTION(
      BlueprintCallable,
      Category = "FieldNotify",
      meta =
          (DisplayName = "Remove Field Value Changed Delegate",
           ScriptName = "RemoveFieldValueChangedDelegate"))
  void K2_RemoveFieldValueChangedDelegate(
      FFieldNotificationId FieldId,
      FFieldValueChangedDynamicDelegate Delegate);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|Data Binding|Lists",
      meta =
          (DisplayName = "Append View Model At End Of List",
           ScriptName = "AppendToList"))
  void K2_AppendToList(FRiveList List, URiveViewModel* Value);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|Data Binding|Lists",
      meta =
          (DisplayName = "Insert View Model Into List",
           ScriptName = "InsertToList"))
  void K2_InsertToList(FRiveList List, int32 Index, URiveViewModel* Value);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|Data Binding|Lists",
      meta =
          (DisplayName = "Clear View Model List",
           ScriptName = "RemoveFromList"))
  void K2_ClearList(FRiveList List);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|Data Binding|Lists",
      meta =
          (DisplayName = "Remove View Model From List",
           ScriptName = "RemoveFromList"))
  void K2_RemoveFromList(FRiveList List, URiveViewModel* Value);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|Data Binding|Lists",
      meta =
          (DisplayName = "Remove View Model From List At Index",
           ScriptName = "RemoveFromListAtIndex"))
  void K2_RemoveFromListAtIndex(FRiveList List, int32 Index);

  void SetTrigger(const FString& TriggerName);

  UFUNCTION(
      BlueprintCallable,
      Category = "Rive|ViewModel",
      meta = (DisplayName = "Set Trigger", ScriptName = "SetTrigger"))
  void K2_SetTrigger(const FString& TriggerName);

  // C++ access to trigger callbacks
  URiveTriggerDelegate* GetTriggerDelegateForName(
      const FString& TriggerName) const
  {
    return TriggerDelegates.FindRef(TriggerName);
  }

  // INotifyFieldValueChanged Implementation
  /** Add a delegate that will be notified when the FieldId is value changed.
   */
  virtual FDelegateHandle AddFieldValueChangedDelegate(
      UE::FieldNotification::FFieldId InFieldId,
      FFieldValueChangedDelegate InNewDelegate) override
  {
    return (InFieldId.IsValid())
               ? Delegates.Add(this, InFieldId, MoveTemp(InNewDelegate))
               : FDelegateHandle();
  }

  /** Remove a delegate that was added. */
  virtual bool RemoveFieldValueChangedDelegate(
      UE::FieldNotification::FFieldId InFieldId,
      FDelegateHandle InHandle) override
  {
    if (InFieldId.IsValid() && InHandle.IsValid())
    {
      return Delegates.RemoveFrom(this, InFieldId, InHandle).bRemoved;
    }
    return false;
  }

  /** Remove all the delegate that are bound to the specified UserObject. */
  virtual int32 RemoveAllFieldValueChangedDelegates(
      FDelegateUserObjectConst InUserObject) override
  {
    if (InUserObject)
    {
      return Delegates.RemoveAll(this, InUserObject).RemoveCount;
    }
    return false;
  }

  /** Remove all the delegate that are bound to the specified Field and
   * UserObject. */
  virtual int32 RemoveAllFieldValueChangedDelegates(
      UE::FieldNotification::FFieldId InFieldId,
      FDelegateUserObjectConst InUserObject) override
  {
    if (InFieldId.IsValid() && InUserObject)
    {
      return Delegates.RemoveAll(this, InFieldId, InUserObject).RemoveCount;
    }
    return false;
  }

  /** @returns the list of all the field that can notify when their value
   * changes. */
  virtual const UE::FieldNotification::IClassDescriptor&
  GetFieldNotificationDescriptor() const
  {
    static FFieldNotificationClassDescriptor Local;
    return Local;
  }

  /** Broadcast to the registered delegate that the FieldId value changed. */
  virtual void BroadcastFieldValueChanged(
      UE::FieldNotification::FFieldId InFieldId) override;

  struct FFieldNotificationClassDescriptor
      : public UE::FieldNotification::IClassDescriptor
  {
    virtual void ForEachField(
        const UClass* Class,
        TFunctionRef<bool(UE::FieldNotification::FFieldId FielId)> Callback)
        const override;
  };

  rive::ViewModelInstanceHandle GetNativeHandle() const
  {
    return NativeViewModelInstance;
  }
  // Get a view model instance from a native handle.
  // Should only be called from the game thread.
  static URiveViewModel* GetViewModelInstance(
      rive::ViewModelInstanceHandle Handle)
  {
    check(IsInGameThread());
    URiveViewModel** InstancePtr = ViewModelInstances.Find(Handle);
    return InstancePtr != nullptr ? *InstancePtr : nullptr;
  }

  void OnViewModelDataReceived(
      uint64_t RequestId,
      rive::CommandQueue::ViewModelInstanceData Data);
  void OnViewModelListSizeReceived(std::string Path, size_t ListSize);

  DECLARE_MULTICAST_DELEGATE(FOnViewModelChanged);
  FOnViewModelChanged& OnViewModelChanged() { return ViewModelChanged; }

  FORCEINLINE void SetViewModelDefinition(
      const FViewModelDefinition& InViewModelDefinition)
  {
    ViewModelDefinition = InViewModelDefinition;
  }

  const FViewModelDefinition& GetViewModelDefinition() const
  {
    return ViewModelDefinition;
  }

  void ClearPropertyMappings();
  void SetPropertyMapping(const FName& InName, const FString& InPropertyName);

  const FString* GetPropertyMapping(const FName& InName) const;
  virtual ~URiveViewModel() override;
  virtual void BeginDestroy() override;

  // Null for view models whose class is a legacy generated Blueprint.
  const URiveViewModelSchema* GetSchema() const;

  // The Unreal property for a Rive property name. A schema can give it a
  // different name (a case collision or a reserved name gets a suffix), so
  // look properties up by Rive name here, never with FindFProperty.
  FProperty* FindPropertyForRiveName(const FString& RiveName) const;

  template <typename T> T* FindRiveProperty(const FString& RiveName) const
  {
    return CastField<T>(FindPropertyForRiveName(RiveName));
  }

  static UFunction* GetTriggerSignature();

  void SetGeneratedPropertyValue(const UFunction* Setter, const void* Value);

  void FireGeneratedTrigger(const UFunction* Fire);

#if WITH_EDITOR
  // Hands this view model's Rive instance to Replacement, which takes its
  // place when the schema class is regenerated. Field notify bindings are not
  // carried over.
  void TransferTo(URiveViewModel* Replacement);
#endif

protected:
  void OnUpdatedField(UE::FieldNotification::FFieldId InFieldId);

  // Set when the blueprint is generated
  UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Category = Rive)
  FViewModelDefinition ViewModelDefinition;

private:
  // Shared setup for both Initialize and InitializeReferenced: applies
  // blueprint default values, subscribes to properties, and wires up nested
  // view models/triggers. Assumes NativeViewModelInstance is already set.
  void SetupGeneratedProperties(
      FRiveCommandBuilder& Builder,
      URiveFile* OwningFile,
      const FString& InstanceName);

  // Creates the nested view model a ViewModel property refers to and sets it
  // on that property.
  void SetNestedViewModel(
      URiveFile* OwningFile,
      const FRivePropertyData& PropertyDefinition,
      const FString& ViewModelType,
      const FString& ViewModelInstanceName);

  // For a ViewModel property the file left unassigned: creates a child of
  // ViewModelType and assigns it, natively as well as here.
  void CreateUnassignedNestedViewModel(
      URiveFile* OwningFile,
      const FRivePropertyData& PropertyDefinition,
      const FString& ViewModelType);

  bool RemoveFieldValueChangedDelegate(
      FFieldNotificationId FieldId,
      const FFieldValueChangedDynamicDelegate& Delegate);

  bool CommitPropertyValue(
      FProperty* Property,
      const void* Value,
      const TCHAR* Context);

  void PushPropertyToRive(const FProperty* Property, const FString& RiveName);

  void BroadcastPropertyChanged(const FProperty* Property);

  bool ApplyIncomingValue(FProperty* Property, const void* Value);

  void SendTrigger(const FString& TriggerName);

  void BroadcastGeneratedTrigger(
      const FMulticastDelegateProperty* Property,
      const FString& TriggerName);

  void ClearListData(const FString& ListPath);

  int32 UpdateListWithViewModelData(
      const FString& ListPath,
      URiveViewModel* Value,
      bool bRemove,
      bool bRemoveAll = true);

  rive::ViewModelInstanceHandle NativeViewModelInstance = RIVE_NULL_HANDLE;

  TUniquePtr<FRiveViewModelListener, FRiveViewModelListenerDeleter> Listener;

  // Map of every rive handle to view model instance. This is used to lookup
  // an existing view model instance for liststs or other callbacks that use
  // Native Handles.
  static TMap<rive::ViewModelInstanceHandle, URiveViewModel*>
      ViewModelInstances;

  UE::FieldNotification::FFieldMulticastDelegate Delegates;

  // Used for forwarding trigger names to the delegate callback without having
  // to make changes to how multicast delegates work
  UPROPERTY(Transient)
  TMap<FString, TObjectPtr<URiveTriggerDelegate>> TriggerDelegates;

  // Used for triggers so that we don't accidentally call the delegate twice.
  TArray<FName> IgnoredTriggerCallbacks;

  struct FChildBinding
  {
    FDelegateHandle Handle;
    int32 Count = 0;
  };

  void BindChild(URiveViewModel* Child);
  void UnbindChild(TObjectKey<URiveViewModel> Child, int32 Occurrences = 1);
  void SetPropertyChild(FName Property, URiveViewModel* Child);
  void BroadcastChanged(const TCHAR* Context);

  FOnViewModelChanged ViewModelChanged;
  TMap<TObjectKey<URiveViewModel>, FChildBinding> ChildBindings;
  TMap<FName, TObjectKey<URiveViewModel>> PropertyChildren;
  bool bIsBroadcastingChanged = false;

  // Checked in SetTrigger to make sure we don't infinite recurse when a
  // trigger is fired from the riv state machine
  bool bIsInDataCallback = false;

  // FNames are case-insensitive. However, Rive properties are case-sensitive.
  // So we need a mapping of FNames => FString to get the case-sensitive
  // version.
  UPROPERTY()
  TMap<FName, FString> PropertyNameMap;

  friend class URiveTriggerDelegate;
  friend class URiveArtboard;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
    FRiveTriggerSignature,
    URiveViewModel*,
    ViewModel,
    const FString&,
    TriggerName);

UCLASS(Blueprintable, BlueprintType)
class URiveTriggerDelegate : public UObject
{
  GENERATED_BODY()
public:
  int32 TriggerIndex = -1;

  TWeakObjectPtr<URiveViewModel> OwningViewModel;

  UFUNCTION(BlueprintCallable, Category = "Rive | Triggers")
  void SetTrigger();

  FRiveTriggerSignature OnTrigger;
};
