// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "Rive/RiveViewModel.h"

#include "Stats/RiveStats.h"
#include "IRiveRendererModule.h"
#include "RiveRenderer.h"
#include "Logs/RiveLog.h"
#include "rive/command_queue.hpp"
#include "rive/command_server.hpp"
#include "Rive/RiveArtboard.h"
#include "Rive/RiveBlobAsset.h"
#include "Rive/RiveExternalFont.h"
#include "Rive/RiveFile.h"
#include "Rive/RiveUtils.h"
#include "Rive/RiveViewModelClass.h"
#include "Rive/RiveViewModelSchema.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Misc/EngineVersionComparison.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

#if WITH_EDITOR
#include "Misc/MessageDialog.h"
#include "Misc/FeedbackContext.h"
#endif

TMap<rive::ViewModelInstanceHandle, URiveViewModel*>
    URiveViewModel::ViewModelInstances;

static rive::DataType RiveDataTypeToDataType(ERiveDataType Type)
{
  switch (Type)
  {
    case ERiveDataType::None:
      return rive::DataType::none;
    case ERiveDataType::String:
      return rive::DataType::string;
    case ERiveDataType::Number:
      return rive::DataType::number;
    case ERiveDataType::Boolean:
      return rive::DataType::boolean;
    case ERiveDataType::Color:
      return rive::DataType::color;
    case ERiveDataType::List:
      return rive::DataType::list;
    case ERiveDataType::EnumType:
      return rive::DataType::enumType;
    case ERiveDataType::Trigger:
      return rive::DataType::trigger;
    case ERiveDataType::ViewModel:
      return rive::DataType::viewModel;
    case ERiveDataType::AssetImage:
      return rive::DataType::assetImage;
    case ERiveDataType::AssetFont:
      return rive::DataType::assetFont;
    case ERiveDataType::AssetBlob:
      return rive::DataType::assetBlob;
    case ERiveDataType::Artboard:
      return rive::DataType::artboard;
    case ERiveDataType::SymbolListIndex:
      return rive::DataType::symbolListIndex;
  }

  return rive::DataType::none;
}

class FRiveViewModelListener final
    : public rive::CommandQueue::ViewModelInstanceListener
{
public:
  FRiveViewModelListener(TWeakObjectPtr<URiveViewModel> ListeningViewModel)
      : ListeningViewModel(ListeningViewModel)
  {}

  virtual void onViewModelInstanceError(
      const rive::ViewModelInstanceHandle Handle,
      uint64_t RequestId,
      std::string Error) override
  {
    FUTF8ToTCHAR Conversion(Error.c_str());
    UE_LOG(
        LogRive,
        Error,
        TEXT("Rive View Model RequestId: %llu Error {%s}"),
        RequestId,
        Conversion.Get());
  }

  virtual void onViewModelDeleted(
      const rive::ViewModelInstanceHandle Handle,
      uint64_t RequestId) override
  {
    check(IsInGameThread());
    if (URiveViewModel* ViewModel = ListeningViewModel.Get())
    {
      UE_LOG(
          LogRive,
          Display,
          TEXT("Rive View Model Named %s deleted"),
          *ViewModel->GetName());
    }
    else
    {
      UE_LOG(
          LogRive,
          VeryVerbose,
          TEXT("Rive View Model Handle %p deleted"),
          Handle);
    }
  }

  virtual void onViewModelDataReceived(
      const rive::ViewModelInstanceHandle Handle,
      uint64_t RequestId,
      rive::CommandQueue::ViewModelInstanceData Data) override
  {
    if (URiveViewModel* ViewModel = ListeningViewModel.Get())
    {
      ViewModel->OnViewModelDataReceived(RequestId, MoveTemp(Data));
    }
  }

  virtual void onViewModelListSizeReceived(
      const rive::ViewModelInstanceHandle Handle,
      uint64_t RequestId,
      std::string Path,
      size_t Size) override
  {
    if (URiveViewModel* ViewModel = ListeningViewModel.Get())
    {
      ViewModel->OnViewModelListSizeReceived(MoveTemp(Path), Size);
    }
  }

  void SetListeningViewModel(TWeakObjectPtr<URiveViewModel> ViewModel)
  {
    ListeningViewModel = ViewModel;
  }

private:
  TWeakObjectPtr<URiveViewModel> ListeningViewModel = nullptr;
};

void FRiveViewModelListenerDeleter::operator()(
    FRiveViewModelListener* Listener) const
{
  delete Listener;
}

URiveViewModel::~URiveViewModel() = default;

#if WITH_EDITOR
void URiveViewModel::TransferTo(URiveViewModel* Replacement)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::TransferTo",
      STAT_Rive_URiveViewModel_TransferTo);
  check(Replacement != nullptr && Replacement != this);
  Replacement->NativeViewModelInstance = NativeViewModelInstance;
  Replacement->Listener = MoveTemp(Listener);
  Replacement->IgnoredTriggerCallbacks = MoveTemp(IgnoredTriggerCallbacks);
  Replacement->TriggerDelegates = MoveTemp(TriggerDelegates);
  if (Replacement->Listener.IsValid())
  {
    Replacement->Listener->SetListeningViewModel(Replacement);
  }
  if (NativeViewModelInstance != RIVE_NULL_HANDLE)
  {
    ViewModelInstances.Add(NativeViewModelInstance, Replacement);
  }
  for (const TPair<FString, TObjectPtr<URiveTriggerDelegate>>& Pair :
       Replacement->TriggerDelegates)
  {
    Pair.Value->Rename(
        nullptr,
        Replacement,
        REN_DontCreateRedirectors | REN_NonTransactional);
    Pair.Value->OwningViewModel = Replacement;
  }

  for (TPair<TObjectKey<URiveViewModel>, FChildBinding>& Pair : ChildBindings)
  {
    if (URiveViewModel* Child = Pair.Key.ResolveObjectPtr())
    {
      Child->ViewModelChanged.Remove(Pair.Value.Handle);
      Pair.Value.Handle = Child->ViewModelChanged.AddWeakLambda(
          Replacement,
          [Replacement]() { Replacement->BroadcastChanged(TEXT("Child")); });
    }
  }
  Replacement->ChildBindings = MoveTemp(ChildBindings);
  Replacement->PropertyChildren = MoveTemp(PropertyChildren);
  Replacement->ViewModelChanged = MoveTemp(ViewModelChanged);
  ChildBindings.Reset();
  PropertyChildren.Reset();
  ViewModelChanged.Clear();

  const TObjectKey<URiveViewModel> OldKey(this);
  const TObjectKey<URiveViewModel> NewKey(Replacement);
  for (TObjectIterator<URiveViewModel> It; It; ++It)
  {
    FChildBinding Binding;
    if (It->ChildBindings.RemoveAndCopyValue(OldKey, Binding))
    {
      It->ChildBindings.Add(NewKey, Binding);
    }
    for (TPair<FName, TObjectKey<URiveViewModel>>& Pair : It->PropertyChildren)
    {
      if (Pair.Value == OldKey)
      {
        Pair.Value = NewKey;
      }
    }
  }

  NativeViewModelInstance = RIVE_NULL_HANDLE;
  TriggerDelegates.Empty();
}
#endif

constexpr bool GetIsPropertyTypeWithDefault(ERiveDataType Type)
{
  switch (Type)
  {
    case ERiveDataType::String:
    case ERiveDataType::Number:
    case ERiveDataType::Boolean:
    case ERiveDataType::Color:
    case ERiveDataType::EnumType:
    case ERiveDataType::ViewModel:
    case ERiveDataType::Artboard:
      return true;
    case ERiveDataType::AssetFont:
    case ERiveDataType::AssetImage:
    case ERiveDataType::AssetBlob:
    case ERiveDataType::List:
    case ERiveDataType::Trigger:
    case ERiveDataType::SymbolListIndex:
    case ERiveDataType::None:
      break;
  }

  return false;
}

// Asking for the default (by name, or by leaving the name empty) of a type
// that exported no default instance gets a blank one: there are no values to
// load. A nested property with no instance assigned asks this way.
static FString ResolveInstanceName(
    const FViewModelDefinition& ViewModelDefinition,
    const FString& InstanceName)
{
  const bool bAsksForDefault = InstanceName == GViewModelInstanceDefaultName ||
                               InstanceName.IsEmpty();
  if (bAsksForDefault && ViewModelDefinition.DefaultInstanceName.IsEmpty())
  {
    return GViewModelInstanceBlankName.ToString();
  }
  return InstanceName;
}

void URiveViewModel::Initialize(
    FRiveCommandBuilder& Builder,
    URiveFile* OwningFile,
    const FViewModelDefinition& InViewModelDefinition,
    const FString& RequestedInstanceName)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::Initialize",
      STAT_Rive_URiveViewModel_Initialize);
  if (!IsValid(OwningFile))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::Initialize Invalid Rive File"));
    return;
  }

  if (InViewModelDefinition.Name.IsEmpty())
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::Initialize Invalid ViewModelDefinition"));
    return;
  }

  ViewModelDefinition = InViewModelDefinition;

  const FString InstanceName = ResolveInstanceName(
      ViewModelDefinition,
      RequestedInstanceName);
  const bool bIsBlankInstance = InstanceName == GViewModelInstanceBlankName;
  Listener.Reset(new FRiveViewModelListener(this));

  if (bIsBlankInstance)
  {
    NativeViewModelInstance = Builder.CreateBlankViewModel(
        OwningFile->GetNativeFileHandle(),
        ViewModelDefinition.Name,
        Listener.Get());
  }
  else if (
      InstanceName == GViewModelInstanceDefaultName || InstanceName.IsEmpty())
  {
    NativeViewModelInstance = Builder.CreateDefaultViewModel(
        OwningFile->GetNativeFileHandle(),
        ViewModelDefinition.Name,
        Listener.Get());
  }
  else
  {
    NativeViewModelInstance = Builder.CreateViewModel(
        OwningFile->GetNativeFileHandle(),
        ViewModelDefinition.Name,
        InstanceName,
        Listener.Get());
  }

  SetupGeneratedProperties(Builder, OwningFile, InstanceName);
}

void URiveViewModel::InitializeReferenced(
    FRiveCommandBuilder& Builder,
    URiveFile* OwningFile,
    const FViewModelDefinition& InViewModelDefinition,
    rive::ViewModelInstanceHandle RootViewModel,
    const FString& Path,
    const FString& InstanceName,
    int32 ListIndex)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::InitializeReferenced",
      STAT_Rive_URiveViewModel_InitializeReferenced);
  if (!IsValid(OwningFile))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::InitializeReferenced Invalid Rive File"));
    return;
  }

  if (InViewModelDefinition.Name.IsEmpty())
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::InitializeReferenced Invalid "
             "ViewModelDefinition"));
    return;
  }

  if (RootViewModel == RIVE_NULL_HANDLE)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::InitializeReferenced Invalid root view "
             "model"));
    return;
  }

  ViewModelDefinition = InViewModelDefinition;
  bIsReferenced = true;
  Listener.Reset(new FRiveViewModelListener(this));

  // The runtime reaches a list item through its list and index; a path
  // can't index into a list.
  NativeViewModelInstance = ListIndex == INDEX_NONE ? Builder.RefViewModel(
                                                          RootViewModel,
                                                          Path,
                                                          Listener.Get())
                                                    : Builder.RefListViewModel(
                                                          RootViewModel,
                                                          Path,
                                                          ListIndex,
                                                          Listener.Get());

  SetupGeneratedProperties(Builder, OwningFile, InstanceName);
}

void URiveViewModel::SetupGeneratedProperties(
    FRiveCommandBuilder& Builder,
    URiveFile* OwningFile,
    const FString& InstanceName)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::SetupGeneratedProperties",
      STAT_Rive_URiveViewModel_SetupGeneratedProperties);
  // This handle should not exist in the map.
  check(!ViewModelInstances.Contains(NativeViewModelInstance));
  ViewModelInstances.Add(NativeViewModelInstance, this);

  if (GetSchema() != nullptr)
  {
    bIsGenerated = true;
  }

  // A blank instance holds its type's zero values rather than any instance's,
  // so it reads no defaults and needs no instance exported to read them from.
  const bool bIsBlankInstance = InstanceName == GViewModelInstanceBlankName;
  // There is no reason to auto-subscribe if we aren't a generated view model.
  if (bIsGenerated)
  {
    int32 DefaultValueIndex = 0;
    const FViewModelInstanceDefaultData* ViewModelDefault = nullptr;
    if (!bIsBlankInstance)
    {
      const FString ResolvedInstanceName = (InstanceName ==
                                                GViewModelInstanceDefaultName ||
                                            InstanceName.IsEmpty())
                                               ? ViewModelDefinition
                                                     .DefaultInstanceName
                                               : InstanceName;
      ViewModelDefault = ViewModelDefinition.InstanceDefaults.FindByPredicate(
          [ResolvedInstanceName](const auto& ViewModelDefault) {
            return ViewModelDefault.InstanceName == ResolvedInstanceName;
          });
    }
    const bool bIsGeneratedClass = GetSchema() != nullptr ||
                                   Cast<UBlueprintGeneratedClass>(GetClass());
    if (!bIsBlankInstance && !ViewModelDefault)
    {
      TArray<FString> ExportedInstances;
      for (const FViewModelInstanceDefaultData& Default :
           ViewModelDefinition.InstanceDefaults)
      {
        ExportedInstances.Add(Default.InstanceName);
      }
      UE_LOG(
          LogRive,
          Error,
          TEXT("URiveViewModel::Initialize No View Model Default for '%s' "
               "instance '%s' (default instance '%s'). Exported "
               "instances: [%s]"),
          *ViewModelDefinition.Name,
          *InstanceName,
          *ViewModelDefinition.DefaultInstanceName,
          *FString::Join(ExportedInstances, TEXT(", ")));
      return;
    }
    if (!bIsGeneratedClass)
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("URiveViewModel::Initialize Class is not a generated class !"));
      return;
    }
    for (int32 Index = 0; Index < ViewModelDefinition.PropertyDefinitions.Num();
         ++Index)
    {
      const auto& PropertyDefinition = ViewModelDefinition
                                           .PropertyDefinitions[Index];

      // Blank all the way down. With no instance to name its type, the
      // property's own definition carries it.
      if (bIsBlankInstance &&
          PropertyDefinition.Type == ERiveDataType::ViewModel)
      {
        // The editor forbids a view model holding its own type; creating one
        // would recurse forever, so leave it empty as the native builder does.
        if (PropertyDefinition.MetaData == ViewModelDefinition.Name)
        {
          UE_LOG(
              LogRive,
              Error,
              TEXT("View model '%s' holds its own type through '%s'; Rive "
                   "forbids this, so the property is left empty."),
              *ViewModelDefinition.Name,
              *PropertyDefinition.Name);
          continue;
        }
        SetNestedViewModel(
            OwningFile,
            PropertyDefinition,
            PropertyDefinition.MetaData,
            GViewModelInstanceBlankName.ToString());
        continue;
      }

      if (ViewModelDefault &&
          GetIsPropertyTypeWithDefault(PropertyDefinition.Type))
      {
        const FPropertyDefaultData&
            DefaultData = ViewModelDefault->PropertyValues[DefaultValueIndex++];
        if (DefaultData.Name != PropertyDefinition.Name)
        {
          UE_LOG(
              LogRive,
              Warning,
              TEXT(
                  "URiveViewModel::Initialize Default Property Name Mismatch !"));
          continue;
        }
        const FString& DefaultValue = DefaultData.Value;
        switch (PropertyDefinition.Type)
        {
          case ERiveDataType::String:
          {
            if (FStrProperty* Prop = FindRiveProperty<FStrProperty>(
                    PropertyDefinition.Name))
            {
              Prop->SetPropertyValue_InContainer(this, DefaultValue);
            }
          }
          break;
          case ERiveDataType::Number:
          {
            if (FFloatProperty* Prop = FindRiveProperty<FFloatProperty>(
                    PropertyDefinition.Name))
            {
              Prop->SetPropertyValue_InContainer(
                  this,
                  FCString::Atof(*DefaultValue));
            }
          }
          break;
          case ERiveDataType::Boolean:
          {
            if (FBoolProperty* Prop = FindRiveProperty<FBoolProperty>(
                    PropertyDefinition.Name))
            {
              Prop->SetPropertyValue_InContainer(
                  this,
                  DefaultValue == TEXT("True") ? true : false);
            }
          }
          break;
          case ERiveDataType::Color:
          {
            if (FStructProperty* Prop = FindRiveProperty<FStructProperty>(
                    PropertyDefinition.Name))
            {
              FLinearColor*
                  ColorValue = Prop->ContainerPtrToValuePtr<FLinearColor>(this);
              rive::ColorInt ColorInt = FCString::Atoi(*DefaultValue);
              float Values[4];
              rive::UnpackColorToRGBA32F(ColorInt, Values);
              ColorValue->R = Values[0];
              ColorValue->G = Values[1];
              ColorValue->B = Values[2];
              ColorValue->A = Values[3];
            }
          }
          break;
          case ERiveDataType::EnumType:
          {
            if (FByteProperty* Prop = FindRiveProperty<FByteProperty>(
                    PropertyDefinition.Name))
            {
              UEnum* Enum = Prop->GetIntPropertyEnum();
              if (ensure(Enum))
              {
                Prop->SetPropertyValue_InContainer(
                    this,
                    Enum->GetIndexByNameString(DefaultValue));
              }
            }
          }
          break;
          case ERiveDataType::ViewModel:
          {
            FString ViewModelType;
            FString ViewModelInstanceName;
            ensure(DefaultValue.Split(
                TEXT("/"),
                &ViewModelType,
                &ViewModelInstanceName));
            if (ViewModelInstanceName.IsEmpty())
            {
              if (ViewModelType == ViewModelDefinition.Name)
              {
                UE_LOG(
                    LogRive,
                    Error,
                    TEXT("View model '%s' holds its own type through '%s'; "
                         "Rive forbids this, so the property is left empty."),
                    *ViewModelDefinition.Name,
                    *PropertyDefinition.Name);
                break;
              }
              CreateUnassignedNestedViewModel(
                  OwningFile,
                  PropertyDefinition,
                  ViewModelType);
              break;
            }
            SetNestedViewModel(
                OwningFile,
                PropertyDefinition,
                ViewModelType,
                ViewModelInstanceName);
          }
          break;
          case ERiveDataType::Artboard:
          case ERiveDataType::AssetFont:
          case ERiveDataType::AssetImage:
          case ERiveDataType::AssetBlob:
          case ERiveDataType::List:
          case ERiveDataType::None:
          case ERiveDataType::Trigger:
          case ERiveDataType::SymbolListIndex:
            continue;
        }
      }

      // These properties do not have subscriptions.
      if (PropertyDefinition.Type == ERiveDataType::ViewModel ||
          PropertyDefinition.Type == ERiveDataType::SymbolListIndex ||
          PropertyDefinition.Type == ERiveDataType::AssetImage ||
          PropertyDefinition.Type == ERiveDataType::AssetFont ||
          PropertyDefinition.Type == ERiveDataType::AssetBlob ||
          PropertyDefinition.Type == ERiveDataType::Artboard)
      {
        continue;
      }

      Builder.SubscribeToProperty(
          NativeViewModelInstance,
          PropertyDefinition.Name,
          RiveDataTypeToDataType(PropertyDefinition.Type));

      if (PropertyDefinition.Type == ERiveDataType::Trigger)
      {
        FScriptDelegate GenericDelegate;
        const FString TriggerName = GET_FUNCTION_NAME_STRING_CHECKED(
            URiveTriggerDelegate,
            SetTrigger);
        URiveTriggerDelegate* TriggerDelegate = NewObject<URiveTriggerDelegate>(
            this,
            FName(PropertyDefinition.Name + TEXT("_TriggerDelegate")));
        TriggerDelegate->OwningViewModel = this;
        TriggerDelegate->TriggerIndex = Index;
        TriggerDelegates.Add(PropertyDefinition.Name, TriggerDelegate);
        GenericDelegate.BindUFunction(TriggerDelegate, FName(TriggerName));
        auto DelegateProperty = FindRiveProperty<FMulticastDelegateProperty>(
            PropertyDefinition.Name);
        if (DelegateProperty && GetSchema() == nullptr)
        {
          DelegateProperty->AddDelegate(GenericDelegate, this);
        }
      }
      else if (PropertyDefinition.Type == ERiveDataType::List)
      {
        Builder.GetPropertyListSize(
            NativeViewModelInstance,
            PropertyDefinition.Name);
      }
    }
  }
}

void URiveViewModel::SetNestedViewModel(
    URiveFile* OwningFile,
    const FRivePropertyData& PropertyDefinition,
    const FString& ViewModelType,
    const FString& ViewModelInstanceName)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::SetNestedViewModel",
      STAT_Rive_URiveViewModel_SetNestedViewModel);
  FObjectProperty* Prop = FindRiveProperty<FObjectProperty>(
      PropertyDefinition.Name);
  if (!Prop)
    return;

  TObjectPtr<URiveViewModel>
      NestedViewModel = URiveFile::CreateReferencedViewModelByName(
          OwningFile,
          ViewModelType,
          ViewModelInstanceName,
          NativeViewModelInstance,
          PropertyDefinition.Name);
  if (NestedViewModel && !NestedViewModel->IsA(Prop->PropertyClass))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("Cannot set %s to %s: it holds %s"),
        *PropertyDefinition.Name,
        *NestedViewModel->GetClass()->GetName(),
        *Prop->PropertyClass->GetName());
    return;
  }
  if (NestedViewModel)
  {
    SetPropertyChild(Prop->GetFName(), NestedViewModel);
    Prop->SetPropertyValue_InContainer(this, NestedViewModel);
  }
}

void URiveViewModel::CreateUnassignedNestedViewModel(
    URiveFile* OwningFile,
    const FRivePropertyData& PropertyDefinition,
    const FString& ViewModelType)
{
  // Nothing in the file to reference, so make the child as any caller would
  // (its default, else blank) and assign it, which sets it natively too.
  URiveViewModel* NestedViewModel = URiveFile::CreateViewModelByName(
      OwningFile,
      ViewModelType,
      TEXT(""));
  if (NestedViewModel)
  {
    SetViewModelValue(PropertyDefinition.Name, NestedViewModel);
  }
}

bool URiveViewModel::GetBoolValue(const FString& PropertyName, bool& OutValue)
    const
{
  check(bIsGenerated);
  if (auto BoolProperty = FindRiveProperty<FBoolProperty>(PropertyName))
  {
    OutValue = BoolProperty->GetPropertyValue_InContainer(this);
    return true;
  }

  return false;
}

bool URiveViewModel::GetColorValue(
    const FString& PropertyName,
    FLinearColor& OutColor) const
{
  check(bIsGenerated);
  if (auto BoolProperty = FindRiveProperty<FStructProperty>(PropertyName))
  {
    if (const auto LinearColor = BoolProperty
                                     ->ContainerPtrToValuePtr<FLinearColor>(
                                         this))
    {
      OutColor = *LinearColor;
      return true;
    }
  }
  return false;
}

bool URiveViewModel::GetStringValue(
    const FString& PropertyName,
    FString& OutString) const
{
  check(bIsGenerated);
  if (auto StrProperty = FindRiveProperty<FStrProperty>(PropertyName))
  {
    OutString = StrProperty->GetPropertyValue_InContainer(this);
    return true;
  }
  return false;
}

bool URiveViewModel::GetEnumValue(
    const FString& PropertyName,
    FString& EnumValue) const
{
  check(bIsGenerated);
  if (auto EnumProperty = FindRiveProperty<FByteProperty>(PropertyName))
  {
    const uint64
        EnumIndex = EnumProperty->GetUnsignedIntPropertyValue_InContainer(this);
    // The short name, as Rive names it and as SetEnumValue accepts it.
    EnumValue = EnumProperty->GetIntPropertyEnum()->GetNameStringByIndex(
        EnumIndex);

    return true;
  }
  return false;
}

bool URiveViewModel::GetNumberValue(
    const FString& PropertyName,
    float& OutNumber) const
{
  check(bIsGenerated);
  if (auto FloatProperty = FindRiveProperty<FFloatProperty>(PropertyName))
  {
    OutNumber = FloatProperty->GetPropertyValue_InContainer(this);
    return true;
  }
  return false;
}

bool URiveViewModel::GetListSize(const FString& PropertyName, int32& OutSize)
    const
{
  check(bIsGenerated);
  if (auto ListProperty = FindRiveProperty<FStructProperty>(PropertyName))
  {
    if (const auto List = ListProperty->ContainerPtrToValuePtr<FRiveList>(this))
    {
      OutSize = List->ListSize;
      return true;
    }
  }
  return false;
}

bool URiveViewModel::GetArtboardValue(
    const FString& PropertyName,
    URiveArtboard*& OutArtboard)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (ObjectProperty->PropertyClass != URiveArtboard::StaticClass())
    {
      return false;
    }

    auto ValuePtr = ObjectProperty->ContainerPtrToValuePtr<URiveArtboard*>(
        this);
    if (ensureMsgf(
            ValuePtr,
            TEXT("URiveViewModel::GetArtboardValue Value Ptr is invalid")))
    {
      OutArtboard = *ValuePtr;
      return true;
    }
  }
  return false;
}

bool URiveViewModel::GetViewModelValue(
    const FString& PropertyName,
    URiveViewModel*& OutViewModel)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (!ObjectProperty->PropertyClass->IsChildOf<URiveViewModel>())
    {
      return false;
    }

    auto ValuePtr = ObjectProperty->ContainerPtrToValuePtr<URiveViewModel*>(
        this);
    if (ensureMsgf(
            ValuePtr,
            TEXT("URiveViewModel::GetViewModelValue ValuePtr is invalid")))
    {
      OutViewModel = *ValuePtr;
      return true;
    }
  }

  return false;
}

bool URiveViewModel::ContainsListsByName(const FString& ListName) const
{
  if (auto ListProperty = FindRiveProperty<FStructProperty>(ListName))
  {
    if (auto List = ListProperty->ContainerPtrToValuePtr<FRiveList>(this))
    {
      return true;
    }
  }

  return false;
}

bool URiveViewModel::GetListByName(const FString ListName, FRiveList& OutList)
    const
{
  if (auto ListProperty = FindRiveProperty<FStructProperty>(ListName))
  {
    if (auto List = ListProperty->ContainerPtrToValuePtr<FRiveList>(this))
    {
      OutList = *List;
      return true;
    }
  }

  return false;
}

bool URiveViewModel::ContainsLists(FRiveList InList) const
{
  if (auto ListProperty = FindRiveProperty<FStructProperty>(InList.Path))
  {
    if (auto List = ListProperty->ContainerPtrToValuePtr<FRiveList>(this))
    {
      return List == &InList;
    }
  }

  return false;
}

bool URiveViewModel::SetBoolValue(const FString& PropertyName, bool Value)
{
  check(bIsGenerated);
  if (auto BoolProperty = FindRiveProperty<FBoolProperty>(PropertyName))
  {
    return CommitPropertyValue(BoolProperty, &Value, TEXT("SetBoolValue"));
  }

  return false;
}

bool URiveViewModel::SetColorValue(
    const FString& PropertyName,
    FLinearColor Color)
{
  check(bIsGenerated);
  auto ColorProperty = FindRiveProperty<FStructProperty>(PropertyName);
  if (ColorProperty &&
      ColorProperty->Struct == TBaseStructure<FLinearColor>::Get())
  {
    return CommitPropertyValue(ColorProperty, &Color, TEXT("SetColorValue"));
  }
  return false;
}

bool URiveViewModel::SetStringValue(
    const FString& PropertyName,
    const FString& String)
{
  check(bIsGenerated);
  if (auto StrProperty = FindRiveProperty<FStrProperty>(PropertyName))
  {
    return CommitPropertyValue(StrProperty, &String, TEXT("SetStringValue"));
  }
  return false;
}

bool URiveViewModel::SetEnumValue(
    const FString& PropertyName,
    const FString& EnumValue)
{
  check(bIsGenerated);
  if (auto EnumProperty = FindRiveProperty<FByteProperty>(PropertyName))
  {
    const uint8 EnumIndex = static_cast<uint8>(
        EnumProperty->GetIntPropertyEnum()->GetIndexByNameString(EnumValue));
    return CommitPropertyValue(EnumProperty, &EnumIndex, TEXT("SetEnumValue"));
  }
  return false;
}

bool URiveViewModel::SetNumberValue(const FString& PropertyName, float Number)
{
  check(bIsGenerated);
  if (auto FloatProperty = FindRiveProperty<FFloatProperty>(PropertyName))
  {
    return CommitPropertyValue(FloatProperty, &Number, TEXT("SetNumberValue"));
  }
  return false;
}

bool URiveViewModel::SetImageValue(
    const FString& PropertyName,
    UTexture* InImage)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (ObjectProperty->PropertyClass != UTexture::StaticClass())
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid Property %s For Image Value Set"),
          *PropertyName);
      return false;
    }
    const TObjectPtr<UObject> Value = InImage;
    return CommitPropertyValue(ObjectProperty, &Value, TEXT("SetImageValue"));
  }
  return false;
}

bool URiveViewModel::SetFontValue(
    const FString& PropertyName,
    URiveExternalFont* InFont)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (ObjectProperty->PropertyClass != URiveExternalFont::StaticClass())
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid Property %s For Font Value Set"),
          *PropertyName);
      return false;
    }
    if (InFont != nullptr &&
        InFont->GetState() == ERiveExternalFontState::Released)
    {
      // Its handle is gone. Rejecting it here keeps the previous font in
      // the property and on the server.
      UE_LOG(
          LogRive,
          Error,
          TEXT("SetFontValue: Font %s was released; make a new font to bind "
               "it."),
          *InFont->GetName());
      return false;
    }
    const TObjectPtr<UObject> Value = InFont;
    return CommitPropertyValue(ObjectProperty, &Value, TEXT("SetFontValue"));
  }
  return false;
}

bool URiveViewModel::SetBlobValue(
    const FString& PropertyName,
    URiveBlobAsset* InBlob)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (ObjectProperty->PropertyClass != URiveBlobAsset::StaticClass())
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid Property %s For Blob Value Set"),
          *PropertyName);
      return false;
    }
    const TObjectPtr<UObject> Value = InBlob;
    return CommitPropertyValue(ObjectProperty, &Value, TEXT("SetBlobValue"));
  }
  return false;
}

bool URiveViewModel::SetArtboardValue(
    const FString& PropertyName,
    URiveArtboard* InArtboard)
{
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (ObjectProperty->PropertyClass != URiveArtboard::StaticClass())
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid Property %s For Artboard Value Set"),
          *PropertyName);
      return false;
    }
    const TObjectPtr<UObject> Value = InArtboard;
    return CommitPropertyValue(
        ObjectProperty,
        &Value,
        TEXT("SetArtboardValue"));
  }
  return false;
}

bool URiveViewModel::SetViewModelValue(
    const FString& PropertyName,
    URiveViewModel* InViewModel)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::SetViewModelValue",
      STAT_Rive_URiveViewModel_SetViewModelValue);
  check(bIsGenerated);
  if (auto ObjectProperty = FindRiveProperty<FObjectProperty>(PropertyName))
  {
    if (!ObjectProperty->PropertyClass->IsChildOf<URiveViewModel>())
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid Property %s For View Model Value Set"),
          *PropertyName);
      return false;
    }
    if (InViewModel != nullptr &&
        !InViewModel->IsA(ObjectProperty->PropertyClass))
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Cannot set %s to %s: it holds %s"),
          *PropertyName,
          *InViewModel->GetClass()->GetName(),
          *ObjectProperty->PropertyClass->GetName());
      return false;
    }

    const TObjectPtr<UObject> Value = InViewModel;
    return CommitPropertyValue(
        ObjectProperty,
        &Value,
        TEXT("SetViewModelValue"));
  }
  return false;
}

bool URiveViewModel::AppendToList(
    const FString& ListName,
    URiveViewModel* Value)
{
  if (!ContainsListsByName(ListName))
    return false;

  BindChild(Value);

  auto RiveRenderer = IRiveRendererModule::Get().GetRenderer();
  check(RiveRenderer);
  auto& Builder = RiveRenderer->GetCommandBuilder();
  Builder.AppendViewModelList(
      NativeViewModelInstance,
      ListName,
      Value->NativeViewModelInstance);
  UpdateListWithViewModelData(ListName, Value, false);
  BroadcastChanged(TEXT("AppendToList"));
  return true;
}

bool URiveViewModel::InsertToList(
    const FString& ListName,
    int32 Index,
    URiveViewModel* Value)
{
  if (!ContainsListsByName(ListName))
    return false;

  BindChild(Value);

  auto RiveRenderer = IRiveRendererModule::Get().GetRenderer();
  check(RiveRenderer);
  auto& Builder = RiveRenderer->GetCommandBuilder();
  Builder.InsertViewModelList(
      NativeViewModelInstance,
      ListName,
      Value->NativeViewModelInstance,
      Index);
  UpdateListWithViewModelData(ListName, Value, false);

  BroadcastChanged(TEXT("InsertToList"));

  return true;
}

bool URiveViewModel::ClearList(const FString& ListName)
{
  if (!ContainsListsByName(ListName))
    return false;

  auto& Builder = IRiveRendererModule::Get().GetCommandBuilder();
  Builder.ClearViewModelList(NativeViewModelInstance, ListName);
  BroadcastChanged(TEXT("ClearList"));
  ClearListData(ListName);
  return true;
}

bool URiveViewModel::RemoveFromList(
    const FString& ListName,
    URiveViewModel* Value)
{
  if (!ContainsListsByName(ListName))
    return false;

  auto RiveRenderer = IRiveRendererModule::Get().GetRenderer();
  check(RiveRenderer);
  auto& Builder = RiveRenderer->GetCommandBuilder();
  Builder.RemoveViewModelList(
      NativeViewModelInstance,
      ListName,
      Value->GetNativeHandle());
  UnbindChild(Value, UpdateListWithViewModelData(ListName, Value, true));
  BroadcastChanged(TEXT("RemoveFromList"));
  return true;
}

bool URiveViewModel::RemoveFromListAtIndex(const FString& ListName, int32 Index)
{
  if (!ContainsListsByName(ListName))
    return false;

  auto RiveRenderer = IRiveRendererModule::Get().GetRenderer();
  check(RiveRenderer);
  auto& Builder = RiveRenderer->GetCommandBuilder();
  TWeakObjectPtr<URiveViewModel> WeakThis(this);
  Builder.RunOnceImmediate([ListPath = ListName,
                            WeakThis,
                            Handle = NativeViewModelInstance,
                            Index](rive::CommandServer* Server) {
    auto VM = Server->getViewModelInstance(Handle);
    if (VM)
    {
      auto PropertyList = VM->propertyList(TCHAR_TO_UTF8(*ListPath));
      if (PropertyList && PropertyList->size() > Index)
      {
        auto ViewModel = PropertyList->instanceAt(Index);
        if (ViewModel)
        {
          auto NestedHandle = Server->getHandleForInstance(ViewModel.get());
          AsyncTask(
              ENamedThreads::GameThread,
              [ListPath, WeakThis, NestedHandle, Index]() {
                // Make sure this view model still exsists
                // when trying to modify the list.
                if (auto StrongThis = WeakThis.Pin())
                {
                  // Items the file created have no Unreal
                  // object; only ones added from here do.
                  URiveViewModel* ViewModelToRemove = ViewModelInstances
                                                          .FindRef(
                                                              NestedHandle);
                  if (ViewModelToRemove)
                  {
                    StrongThis->UnbindChild(
                        ViewModelToRemove,
                        StrongThis->UpdateListWithViewModelData(
                            ListPath,
                            ViewModelToRemove,
                            true,
                            false));
                  }
                }
              });
        }
        else
        {
          UE_LOG(
              LogRive,
              Error,
              TEXT("Could not find nested view model at index %i for list %s"),
              Index,
              *ListPath);
        }
      }
      else
      {
        UE_LOG(
            LogRive,
            Error,
            TEXT(
                "Invalid Index (%i) for removing list index on view model list %s"),
            Index,
            *ListPath);
      }
    }
    else
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("Invalid view model root for removing list index %i on List %s"),
          Index,
          *ListPath);
    }
  });
  Builder.RemoveViewModelList(NativeViewModelInstance, ListName, Index);
  BroadcastChanged(TEXT("RemoveFromListAtIndex"));
  return true;
}

void URiveViewModel::K2_AddFieldValueChangedDelegate(
    FFieldNotificationId InFieldId,
    FFieldValueChangedDynamicDelegate InDelegate)
{
  if (InFieldId.IsValid())
  {
    const UE::FieldNotification::FFieldId
        FieldId = GetFieldNotificationDescriptor().GetField(
            GetClass(),
            InFieldId.FieldName);
    ensureMsgf(
        FieldId.IsValid(),
        TEXT("The field should be compiled correctly."));
    Delegates.Add(this, FieldId, InDelegate);
  }
}

void URiveViewModel::K2_RemoveFieldValueChangedDelegate(
    FFieldNotificationId InFieldId,
    FFieldValueChangedDynamicDelegate InDelegate)
{
  RemoveFieldValueChangedDelegate(InFieldId, MoveTemp(InDelegate));
}

void URiveViewModel::K2_AppendToList(FRiveList List, URiveViewModel* Value)
{
  AppendToList(List.Path, Value);
}

void URiveViewModel::K2_InsertToList(
    FRiveList List,
    int32 Index,
    URiveViewModel* Value)
{
  InsertToList(List.Path, Index, Value);
}

void URiveViewModel::K2_ClearList(FRiveList List) { ClearList(List.Path); }

void URiveViewModel::K2_RemoveFromList(FRiveList List, URiveViewModel* Value)
{
  RemoveFromList(List.Path, Value);
}

void URiveViewModel::K2_RemoveFromListAtIndex(FRiveList List, int32 Index)
{
  RemoveFromListAtIndex(List.Path, Index);
}

void URiveViewModel::SetTrigger(const FString& TriggerName)
{
  if (bIsInDataCallback)
    return;
  SendTrigger(TriggerName);
}

void URiveViewModel::K2_SetTrigger(const FString& TriggerName)
{
  if (bIsInDataCallback)
    return;

  IgnoredTriggerCallbacks.Add(*TriggerName);
  SetTrigger(TriggerName);
}

void URiveViewModel::SendTrigger(const FString& TriggerName)
{
  auto& Builder = IRiveRendererModule::Get().GetCommandBuilder();
  Builder.SetViewModelTrigger(NativeViewModelInstance, TriggerName);
  BroadcastChanged(TEXT("SetTrigger"));
}

static void ProcessLegacyTrigger(
    URiveViewModel* ViewModel,
    const FMulticastDelegateProperty* DelegateProperty,
    const FString& TriggerName)
{
  auto Delegate = DelegateProperty->GetMulticastDelegate(
      DelegateProperty->ContainerPtrToValuePtr<void>(ViewModel));
  if (!Delegate)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("Multicast Delegate for Delegate Property %s is null"),
        *TriggerName);
    return;
  }
  // FindDelegateSignature would assert if ambiguous, but we don't care so
  // bypass it.
  const FString SigName = TriggerName +
                          FString(HEADER_GENERATED_DELEGATE_SIGNATURE_SUFFIX);
  auto SignatureFunction = ViewModel->GetClass()->FindFunctionByName(
      *SigName,
      EIncludeSuperFlag::ExcludeSuper);
  if (!ensure(SignatureFunction))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("Failed to find delegate signature for trigger \"%s\" on view "
             "model \"%s\" with class \"%s\" !"),
        *TriggerName,
        *ViewModel->GetName(),
        *ViewModel->GetClass()->GetName());
    return;
  }

  if (SignatureFunction->ParmsSize <= 0)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("SignatureFunction->ParmsSize is invalid. Try re-importing riv "
             "file."));
    return;
  }

  uint8* Parameters = (uint8*)FMemory_Alloca_Aligned(
      SignatureFunction->ParmsSize,
      SignatureFunction->GetMinAlignment());
  FMemory::Memzero(Parameters, SignatureFunction->ParmsSize);
  if (FProperty* InputProperty = CastField<FProperty>(
          SignatureFunction->ChildProperties))
  {
    if (auto ObjectProperty = CastField<FObjectProperty>(InputProperty);
        ensure(ObjectProperty))
    {
      ObjectProperty->SetObjectPropertyValue_InContainer(Parameters, ViewModel);
    }
    else
    {
      UE_LOG(LogRive, Error, TEXT("Failed to get delegate input property"));
    }
  }
#if UE_VERSION_OLDER_THAN(5, 8, 0)
  Delegate->ProcessMulticastDelegate<UObject>(Parameters);
#else
  Delegate->ProcessDelegate<UObject>(Parameters);
#endif
}

void URiveViewModel::OnViewModelDataReceived(
    uint64_t RequestId,
    rive::CommandQueue::ViewModelInstanceData Data)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::OnViewModelDataReceived",
      STAT_Rive_URiveViewModel_OnViewModelDataReceived);
  const FString PropName(UTF8_TO_TCHAR(Data.metaData.name.c_str()));
  FProperty* Property = FindPropertyForRiveName(PropName);
  if (!Property)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("Failed to find property \"%s\" for view model named "
             "\"%s\" with class \"%s\" on sub update !"),
        *PropName,
        *GetName(),
        *GetClass()->GetName());
    return;
  }

  // Don't process trigger requests we made via "call" in blueprints. One
  // marker per call, so two calls before either callback arrives suppress
  // one callback each rather than the first clearing both.
  if (IgnoredTriggerCallbacks.RemoveSingle(Property->GetFName()) > 0)
  {
    return;
  }

  UE_LOG(
      LogRive,
      VeryVerbose,
      TEXT("URiveViewModel::OnViewModelDataReceived %s property updated "
           "for view model %s"),
      *PropName,
      *GetName());

  bIsInDataCallback = true;
  bool bChanged = false;
  switch (Data.metaData.type)
  {
    case rive::DataType::string:
      if (auto StrProperty = CastField<FStrProperty>(Property))
      {
        const FString Value(UTF8_TO_TCHAR(Data.stringValue.c_str()));
        bChanged = ApplyIncomingValue(StrProperty, &Value);
      }
      break;
    case rive::DataType::boolean:
      if (auto BoolProperty = CastField<FBoolProperty>(Property))
      {
        const bool Value = Data.boolValue;
        bChanged = ApplyIncomingValue(BoolProperty, &Value);
      }
      break;
    case rive::DataType::color:
      if (auto StructProperty = CastField<FStructProperty>(Property))
      {
        float Channels[4];
        rive::UnpackColorToRGBA32F(Data.colorValue, Channels);
        const FLinearColor Value(
            Channels[0],
            Channels[1],
            Channels[2],
            Channels[3]);
        bChanged = ApplyIncomingValue(StructProperty, &Value);
      }
      break;
    case rive::DataType::enumType:
      if (auto ByteProperty = CastField<FByteProperty>(Property))
      {
        const FName EnumName(UTF8_TO_TCHAR(Data.stringValue.c_str()));
        const uint8 Value = static_cast<uint8>(
            ByteProperty->GetIntPropertyEnum()->GetIndexByName(EnumName));
        bChanged = ApplyIncomingValue(ByteProperty, &Value);
      }
      break;
    case rive::DataType::trigger:
      if (auto DelegateProperty = CastField<FMulticastDelegateProperty>(
              Property))
      {
        if (GetSchema())
        {
          BroadcastGeneratedTrigger(DelegateProperty, PropName);
        }
        else
        {
          ProcessLegacyTrigger(this, DelegateProperty, PropName);
        }
      }
      break;
    case rive::DataType::number:
      if (auto FloatProperty = CastField<FFloatProperty>(Property))
      {
        const float Value = Data.numberValue;
        bChanged = ApplyIncomingValue(FloatProperty, &Value);
      }
      break;
    case rive::DataType::list:
      // now we request the new list size since we know it changed
      IRiveRendererModule::GetCommandBuilder().GetPropertyListSize(
          NativeViewModelInstance,
          PropName);
      break;
    // Valid values but nothing to do
    case rive::DataType::viewModel:
    case rive::DataType::artboard:
    case rive::DataType::assetImage:
    case rive::DataType::assetBlob:
    case rive::DataType::assetFont:
      break;
    // Invalid values
    case rive::DataType::none:
    case rive::DataType::input:
    case rive::DataType::integer:
    case rive::DataType::symbolListIndex:
      UE_LOG(
          LogRive,
          Error,
          TEXT(
              "URiveViewModel::OnViewModelDataReceived Invalid property type received for update"));
      break;
  }

  if (bChanged)
  {
    BroadcastPropertyChanged(Property);
  }

  BroadcastChanged(TEXT("OnViewModelDataReceived"));
  bIsInDataCallback = false;
}

void URiveViewModel::OnViewModelListSizeReceived(
    std::string Path,
    size_t ListSize)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::OnViewModelListSizeReceived",
      STAT_Rive_URiveViewModel_OnViewModelListSizeReceived);
  const FString ListPath(UTF8_TO_TCHAR(Path.c_str()));
  FStructProperty* Property = FindRiveProperty<FStructProperty>(ListPath);
  if (!Property)
  {
    UE_LOG(LogRive, Error, TEXT("Failed to find list property to update !"));
    return;
  }

  FRiveList* List = Property->ContainerPtrToValuePtr<FRiveList>(this);
  if (!List)
  {
    UE_LOG(LogRive, Error, TEXT("Failed to find list property to update !"));
    return;
  }
  List->ListSize = static_cast<int32>(ListSize);
  BroadcastPropertyChanged(Property);
  BroadcastChanged(TEXT("OnViewModelListSizeReceived"));
}

void URiveViewModel::BindChild(URiveViewModel* Child)
{
  if (Child == nullptr)
  {
    return;
  }

  FChildBinding& Binding = ChildBindings.FindOrAdd(Child);
  if (Binding.Count++ == 0)
  {
    Binding.Handle = Child->ViewModelChanged.AddWeakLambda(this, [this]() {
      BroadcastChanged(TEXT("Child"));
    });
  }
}

void URiveViewModel::UnbindChild(
    TObjectKey<URiveViewModel> Child,
    int32 Occurrences)
{
  FChildBinding* Binding = ChildBindings.Find(Child);
  if (Binding == nullptr || Occurrences <= 0)
  {
    return;
  }

  Binding->Count -= Occurrences;
  if (Binding->Count > 0)
  {
    return;
  }

  if (URiveViewModel* BoundChild = Child.ResolveObjectPtr())
  {
    BoundChild->ViewModelChanged.Remove(Binding->Handle);
  }
  ChildBindings.Remove(Child);
}

void URiveViewModel::SetPropertyChild(FName Property, URiveViewModel* Child)
{
  const TObjectKey<URiveViewModel> NewChild(Child);
  if (const TObjectKey<URiveViewModel>* OldChild = PropertyChildren.Find(
          Property))
  {
    if (*OldChild == NewChild)
    {
      return;
    }
    UnbindChild(*OldChild);
  }

  if (Child == nullptr)
  {
    PropertyChildren.Remove(Property);
    return;
  }
  PropertyChildren.Add(Property, NewChild);
  BindChild(Child);
}

void URiveViewModel::ClearPropertyMappings() { PropertyNameMap.Empty(); }

void URiveViewModel::SetPropertyMapping(
    const FName& InName,
    const FString& InPropertyName)
{
  if (PropertyNameMap.Contains(InName))
  {
    UE_LOG(
        LogRive,
        Warning,
        TEXT("Duplicate property name mapping: %s"),
        *InName.ToString());
  }

  PropertyNameMap.Add(InName, InPropertyName);
}

const FString* URiveViewModel::GetPropertyMapping(const FName& InName) const
{
  auto Value = PropertyNameMap.Find(InName);
#if WITH_EDITOR
  if (!Value)
  {
    FFormatNamedArguments Arguments;
    Arguments.Add(TEXT("Name"), FText::FromString(InName.ToString()));
    // Show a Yes/No dialog
    EAppReturnType::Type Response = FMessageDialog::Open(
        EAppMsgType::Ok,
        FText::Format(
            FTextFormat::FromString(
                TEXT("Mapping for {Name} missing, Please re-import riv file.")),
            Arguments));
  }
#endif
  return Value;
}

void URiveViewModel::BeginDestroy()
{
  if (NativeViewModelInstance != RIVE_NULL_HANDLE)
  {
    auto RiveRenderer = IRiveRendererModule::Get().GetRenderer();
    check(RiveRenderer);
    auto& Builder = RiveRenderer->GetCommandBuilder();
    for (auto PropertyDefinition : ViewModelDefinition.PropertyDefinitions)
    {
      if (PropertyDefinition.Type == ERiveDataType::ViewModel)
        continue;
      Builder.UnsubscribeFromProperty(
          NativeViewModelInstance,
          PropertyDefinition.Name,
          RiveDataTypeToDataType(PropertyDefinition.Type));
    }
    Builder.DestroyViewModel(NativeViewModelInstance);
    ensure(ViewModelInstances.Contains(NativeViewModelInstance));
    ViewModelInstances.Remove(NativeViewModelInstance);
  }
  UObject::BeginDestroy();
}

void URiveViewModel::OnUpdatedField(UE::FieldNotification::FFieldId InFieldId)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::OnUpdatedField",
      STAT_Rive_URiveViewModel_OnUpdatedField);
  auto Varient = InFieldId.ToVariant(this);
  if (!ensure(Varient.IsValid()))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::OnUpdatedField Invalid FieldId %s."),
        *InFieldId.GetName().GetPlainNameString());
    return;
  }
  auto Property = Varient.GetProperty();
  if (!ensure(Property))
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::OnUpdatedField Field %s is not a property."),
        *InFieldId.GetName().GetPlainNameString());
    return;
  }

  BroadcastChanged(TEXT("OnUpdatedField"));

  auto PropFName = Property->GetFName();
  auto PropNamePtr = GetPropertyMapping(PropFName);
  if (!PropNamePtr)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::OnUpdatedField Failed to find property "
             "name for %s."),
        *PropFName.ToString());
    return;
  }
  PushPropertyToRive(Property, *PropNamePtr);
}

void URiveViewModel::PushPropertyToRive(
    const FProperty* Property,
    const FString& PropName)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::PushPropertyToRive",
      STAT_Rive_URiveViewModel_PushPropertyToRive);
  auto& Builder = IRiveRendererModule::Get().GetCommandBuilder();
  if (auto StrProperty = CastField<FStrProperty>(Property))
  {
    const FString StringValue = StrProperty->GetPropertyValue_InContainer(this);
    Builder.SetViewModelString(NativeViewModelInstance, PropName, StringValue);
  }
  else if (auto ByteProperty = CastField<FByteProperty>(Property))
  {
    UEnum* EnumValue = ByteProperty->GetIntPropertyEnum();
    const uint64
        EnumIndex = ByteProperty->GetUnsignedIntPropertyValue_InContainer(this);
    const FName NameValue = EnumValue->GetNameByIndex(EnumIndex);
    FString StringValue = NameValue.ToString();
    FString Left, Right;
    if (StringValue.Split("::", &Left, &Right))
    {
      StringValue = Right;
    }
    Builder.SetViewModelEnum(NativeViewModelInstance, PropName, StringValue);
  }
  else if (auto BoolProperty = CastField<FBoolProperty>(Property))
  {
    const bool BoolValue = BoolProperty->GetPropertyValue_InContainer(this);
    Builder.SetViewModelBool(NativeViewModelInstance, PropName, BoolValue);
  }
  else if (auto FloatProperty = CastField<FFloatProperty>(Property))
  {
    const float FloatValue = FloatProperty->GetPropertyValue_InContainer(this);
    Builder.SetViewModelNumber(NativeViewModelInstance, PropName, FloatValue);
  }
  else if (auto StructProperty = CastField<FStructProperty>(Property))
  {
    if (StructProperty->Struct->GetFName() == NAME_LinearColor)
    {
      const FLinearColor*
          StructValue = StructProperty->ContainerPtrToValuePtr<FLinearColor>(
              this);
      Builder.SetViewModelColor(
          NativeViewModelInstance,
          PropName,
          *StructValue);
    }
  }
  else if (auto ObjectProperty = CastField<FObjectProperty>(Property))
  {
    auto ObjectClass = ObjectProperty->PropertyClass;
    auto Object = ObjectProperty->GetObjectPropertyValue_InContainer(this);

    if (ObjectClass->IsChildOf<URiveViewModel>())
    {
      URiveViewModel* ViewModelObject = Cast<URiveViewModel>(Object);
      SetPropertyChild(ObjectProperty->GetFName(), ViewModelObject);
      if (ViewModelObject)
      {
        // Var was set.
        Builder.SetViewModelViewModel(
            NativeViewModelInstance,
            PropName,
            ViewModelObject->NativeViewModelInstance);
      }
    }
    else if (ObjectClass == UTexture::StaticClass())
    {
      if (UTexture* TextureObject = Cast<UTexture>(Object))
      {
        // Var was set.
        Builder.SetViewModelImage(
            NativeViewModelInstance,
            PropName,
            TextureObject);
      }
    }
    else if (ObjectClass == URiveExternalFont::StaticClass())
    {
      URiveExternalFont* Font = Cast<URiveExternalFont>(Object);
      if (Font != nullptr &&
          Font->GetState() == ERiveExternalFontState::Released)
      {
        // Only a direct property set (a Blueprint Set node) gets here;
        // SetFontValue rejects released fonts first. The previous value is
        // already overwritten, so clear both sides rather than leave the
        // property naming a font the server is not showing. This runs before
        // the field's delegates broadcast, so listeners read the null.
        UE_LOG(
            LogRive,
            Error,
            TEXT("URiveViewModel::OnUpdatedField Font %s was released; "
                 "clearing the property. Make a new font to bind it."),
            *Font->GetName());
        ObjectProperty->SetObjectPropertyValue_InContainer(this, nullptr);
        Font = nullptr;
      }
      // A null font clears the property.
      Builder.SetViewModelFont(
          NativeViewModelInstance,
          PropName,
          Font != nullptr ? Font->GetNativeHandle() : RIVE_NULL_HANDLE);
    }
    else if (ObjectClass == URiveBlobAsset::StaticClass())
    {
      // A null blob clears the property.
      URiveBlobAsset* BlobObject = Cast<URiveBlobAsset>(Object);
      Builder.SetViewModelBlob(
          NativeViewModelInstance,
          PropName,
          BlobObject != nullptr ? BlobObject->GetNativeBlobHandle()
                                : RIVE_NULL_HANDLE);
    }
    else if (ObjectClass == URiveArtboard::StaticClass())
    {
      if (URiveArtboard* ArtboardObject = Cast<URiveArtboard>(Object))
      {
        // Var was set.
        Builder.SetViewModelArtboard(
            NativeViewModelInstance,
            PropName,
            ArtboardObject->GetNativeArtboardHandle());
      }
    }
    else
    {
      UE_LOG(
          LogRive,
          Error,
          TEXT("URiveViewModel::OnUpdatedField Unsupported Object "
               "Type %s."),
          *ObjectClass->GetName());
    }
  }
  else
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("URiveViewModel::OnUpdatedField Unsupported Property "
             "%s."),
        *Property->GetName());
  }
}

void URiveViewModel::BroadcastFieldValueChanged(
    UE::FieldNotification::FFieldId InFieldId)
{
  if (GetSchema() == nullptr)
  {
    OnUpdatedField(InFieldId);
  }
  if (InFieldId.IsValid())
  {
    Delegates.Broadcast(this, InFieldId);
  }
}

const URiveViewModelSchema* URiveViewModel::GetSchema() const
{
  const URiveViewModelClass* Class = Cast<URiveViewModelClass>(GetClass());
  return Class != nullptr ? Class->GetSchema() : nullptr;
}

UFunction* URiveViewModel::GetTriggerSignature()
{
  static UFunction* Signature = FindObjectChecked<UFunction>(
      URiveViewModel::StaticClass()->GetOutermost(),
      TEXT("RiveViewModelTriggered__DelegateSignature"));
  return Signature;
}

FProperty* URiveViewModel::FindPropertyForRiveName(
    const FString& RiveName) const
{
  if (const URiveViewModelSchema* Schema = GetSchema())
  {
    const FName PropertyName = Schema->FindPropertyName(RiveName);
    return PropertyName.IsNone() ? nullptr
                                 : GetClass()->FindPropertyByName(PropertyName);
  }
  return FindFProperty<FProperty>(GetClass(), *RiveName);
}

// FString equality ignores case, but Rive strings are case-sensitive.
static bool AreValuesEqual(
    const FProperty* Property,
    const void* A,
    const void* B)
{
  if (CastField<FStrProperty>(Property))
  {
    return static_cast<const FString*>(A)->Equals(
        *static_cast<const FString*>(B),
        ESearchCase::CaseSensitive);
  }
  return Property->Identical(A, B);
}

bool URiveViewModel::CommitPropertyValue(
    FProperty* Property,
    const void* Value,
    const TCHAR* Context)
{
  void* Destination = Property->ContainerPtrToValuePtr<void>(this);
  const URiveViewModelSchema* Schema = GetSchema();
  if (Schema == nullptr)
  {
    Property->CopyCompleteValue(Destination, Value);
    BroadcastChanged(Context);
    BroadcastFieldValueChanged(GetFieldNotificationDescriptor().GetField(
        GetClass(),
        Property->GetFName()));
    return true;
  }

  if (AreValuesEqual(Property, Destination, Value))
  {
    return true;
  }
  if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(
          Property);
      ObjectProperty != nullptr &&
      ObjectProperty->PropertyClass->IsChildOf<URiveViewModel>())
  {
    SetPropertyChild(
        Property->GetFName(),
        Cast<URiveViewModel>(ObjectProperty->GetObjectPropertyValue(Value)));
  }
  Property->CopyCompleteValue(Destination, Value);
  if (const FString* RiveName = Schema->FindRiveName(Property->GetFName()))
  {
    BroadcastChanged(Context);
    PushPropertyToRive(Property, *RiveName);
  }
  BroadcastPropertyChanged(Property);
  return true;
}

bool URiveViewModel::ApplyIncomingValue(FProperty* Property, const void* Value)
{
  void* Destination = Property->ContainerPtrToValuePtr<void>(this);
  if (GetSchema() != nullptr && AreValuesEqual(Property, Destination, Value))
  {
    return false;
  }
  Property->CopyCompleteValue(Destination, Value);
  return true;
}

void URiveViewModel::BroadcastPropertyChanged(const FProperty* Property)
{
  const UE::FieldNotification::FFieldId
      FieldId = GetFieldNotificationDescriptor().GetField(
          GetClass(),
          Property->GetFName());
  if (FieldId.IsValid())
  {
    Delegates.Broadcast(this, FieldId);
  }
}

void URiveViewModel::SetGeneratedPropertyValue(
    const UFunction* Setter,
    const void* Value)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::SetGeneratedPropertyValue",
      STAT_Rive_URiveViewModel_SetGeneratedPropertyValue);
  const URiveViewModelClass* Class = Cast<URiveViewModelClass>(
      Setter->GetOwnerClass());
  FProperty* Property = Class != nullptr ? Class->FindSetterProperty(Setter)
                                         : nullptr;
  if (Property == nullptr)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("No property for generated setter %s on view model %s"),
        *Setter->GetName(),
        *GetName());
    return;
  }

  CommitPropertyValue(Property, Value, TEXT("GeneratedSetter"));
}

void URiveViewModel::FireGeneratedTrigger(const UFunction* Fire)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::FireGeneratedTrigger",
      STAT_Rive_URiveViewModel_FireGeneratedTrigger);
  const URiveViewModelClass* Class = Cast<URiveViewModelClass>(
      Fire->GetOwnerClass());
  const FMulticastDelegateProperty*
      Property = Class != nullptr ? CastField<FMulticastDelegateProperty>(
                                        Class->FindTriggerProperty(Fire))
                                  : nullptr;
  const FString* TriggerName = Property != nullptr && Class->GetSchema()
                                   ? Class->GetSchema()->FindRiveName(
                                         Property->GetFName())
                                   : nullptr;
  if (TriggerName == nullptr)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT("No trigger for generated function %s on view model %s"),
        *Fire->GetName(),
        *GetName());
    return;
  }

  IgnoredTriggerCallbacks.Add(Property->GetFName());
  SendTrigger(*TriggerName);
  BroadcastGeneratedTrigger(Property, *TriggerName);
}

void URiveViewModel::BroadcastGeneratedTrigger(
    const FMulticastDelegateProperty* Property,
    const FString& TriggerName)
{
  struct FTriggerParams
  {
    URiveViewModel* TriggeredViewModel;
  };
  FTriggerParams Params{this};
  if (auto Delegate = Property->GetMulticastDelegate(
          Property->ContainerPtrToValuePtr<void>(this)))
  {
#if UE_VERSION_OLDER_THAN(5, 8, 0)
    Delegate->ProcessMulticastDelegate<UObject>(&Params);
#else
    Delegate->ProcessDelegate<UObject>(&Params);
#endif
  }
  if (URiveTriggerDelegate* TriggerDelegate = TriggerDelegates.FindRef(
          TriggerName))
  {
    TriggerDelegate->OnTrigger.Broadcast(this, TriggerName);
  }
}

bool URiveViewModel::RemoveFieldValueChangedDelegate(
    FFieldNotificationId InFieldId,
    const FFieldValueChangedDynamicDelegate& InDelegate)
{
  auto RemoveResult = Delegates.Remove(InDelegate);
  return RemoveResult.bRemoved;
}

void URiveViewModel::ClearListData(const FString& ListPath)
{
  FStructProperty* Property = FindRiveProperty<FStructProperty>(ListPath);
  if (!Property)
  {
    UE_LOG(LogRive, Error, TEXT("Failed to find list property to update !"));
    return;
  }

  FRiveList* List = Property->ContainerPtrToValuePtr<FRiveList>(this);
  if (!List)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT(
            "URiveViewModel::UpdateListWithViewModelData Failed to find list property to update !"));
    return;
  }

  for (URiveViewModel* Item : List->ViewModels)
  {
    UnbindChild(Item);
  }
  List->ViewModels.Empty();
}

int32 URiveViewModel::UpdateListWithViewModelData(
    const FString& ListPath,
    URiveViewModel* Value,
    bool bRemove,
    bool bRemoveAll)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::UpdateListWithViewModelData",
      STAT_Rive_URiveViewModel_UpdateListWithViewModelData);
  FStructProperty* Property = FindRiveProperty<FStructProperty>(ListPath);
  if (!Property)
  {
    UE_LOG(LogRive, Error, TEXT("Failed to find list property to update !"));
    return 0;
  }

  FRiveList* List = Property->ContainerPtrToValuePtr<FRiveList>(this);
  if (!List)
  {
    UE_LOG(
        LogRive,
        Error,
        TEXT(
            "URiveViewModel::UpdateListWithViewModelData Failed to find list property to update !"));
    return 0;
  }
  if (bRemove)
  {
    return bRemoveAll ? List->ViewModels.Remove(Value)
                      : List->ViewModels.RemoveSingle(Value);
  }
  List->ViewModels.Add(Value);
  return 1;
}

void URiveViewModel::BroadcastChanged(const TCHAR* Context)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModel::BroadcastChanged",
      STAT_Rive_URiveViewModel_BroadcastChanged);
  if (bIsBroadcastingChanged)
  {
    return;
  }

  UE_LOG(
      LogRive,
      VeryVerbose,
      TEXT("View model %s changed: %s"),
      *GetName(),
      Context);
  TGuardValue<bool> Guard(bIsBroadcastingChanged, true);
  ViewModelChanged.Broadcast();
}

void URiveViewModel::FFieldNotificationClassDescriptor::ForEachField(
    const UClass* Class,
    TFunctionRef<bool(::UE::FieldNotification::FFieldId FieldId)> Callback)
    const
{
  if (const URiveViewModelClass* SchemaClass = Cast<const URiveViewModelClass>(
          Class))
  {
    const TArray<FName>& FieldNotifies = SchemaClass->GetFieldNotifies();
    for (int32 Index = 0; Index < FieldNotifies.Num(); ++Index)
    {
      if (!Callback(
              UE::FieldNotification::FFieldId(FieldNotifies[Index], Index)))
      {
        return;
      }
    }
  }
  else if (
      const UBlueprintGeneratedClass*
          BPClass = Cast<const UBlueprintGeneratedClass>(Class))
  {
    BPClass->ForEachFieldNotify(Callback, true);
  }
}

void URiveTriggerDelegate::SetTrigger()
{
  if (auto ViewModel = OwningViewModel.Pin())
  {
    check(TriggerIndex >= 0);
    check(ViewModel->ViewModelDefinition.PropertyDefinitions.IsValidIndex(
        TriggerIndex));

    const auto& TriggerName = ViewModel->ViewModelDefinition
                                  .PropertyDefinitions[TriggerIndex]
                                  .Name;
    const auto& TriggerType = ViewModel->ViewModelDefinition
                                  .PropertyDefinitions[TriggerIndex]
                                  .Type;
    check(TriggerType == ERiveDataType::Trigger)
        ViewModel->K2_SetTrigger(TriggerName);

    OnTrigger.Broadcast(ViewModel.Get(), TriggerName);
  }
}