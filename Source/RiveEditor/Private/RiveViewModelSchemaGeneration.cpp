// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveViewModelSchemaGeneration.h"

#include "Stats/RiveEditorStats.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "BlueprintActionDatabase.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphSchema_K2.h"
#include "K2Node.h"
#include "Engine/Blueprint.h"
#include "Engine/Engine.h"
#include "Engine/UserDefinedEnum.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/EnumEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Logs/RiveEditorLog.h"
#include "Misc/App.h"
#include "Misc/EngineVersionComparison.h"
#include "PackageTools.h"
#include "Rive/RiveArtboard.h"
#include "Rive/RiveBlobAsset.h"
#include "Rive/RiveExternalFont.h"
#include "Rive/RiveFile.h"
#include "Rive/RiveUtils.h"
#include "Rive/RiveViewModel.h"
#include "Rive/RiveViewModelClass.h"
#include "Rive/RiveViewModelSchema.h"
#include "Serialization/ArchiveReplaceObjectRef.h"
#include "UObject/LinkerLoad.h"
#include "UObject/ReferencerFinder.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectIterator.h"

static TAutoConsoleVariable<bool> CVarUseLegacyViewModelBlueprints(
    TEXT("Rive.ViewModels.UseLegacyBlueprints"),
    false,
    TEXT("Generate view model Blueprints on import instead of view model "
         "schemas."));

static const FName NAME_RiveCategory(TEXT("Rive"));

static void TrashObject(UObject* Object)
{
  const ERenameFlags Flags = REN_NonTransactional | REN_DoNotDirty |
                             REN_DontCreateRedirectors;
  const FName TrashName = MakeUniqueObjectName(
      GetTransientPackage(),
      Object->GetClass(),
      *FString::Printf(TEXT("TRASH_%s"), *Object->GetName()));
  Object->Rename(*TrashName.ToString(), GetTransientPackage(), Flags);
}

template <typename T> static T* NewProperty(FFieldVariant Owner, FName Name)
{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
  return new T(Owner, Name, RF_Public);
#else
  return new T(Owner, Name);
#endif
}

static FProperty* CreateValueProperty(
    FFieldVariant Owner,
    FName Name,
    ERiveDataType Type,
    UField* SubType)
{
  switch (Type)
  {
    case ERiveDataType::EnumType:
    {
      FByteProperty* Property = NewProperty<FByteProperty>(Owner, Name);
      Property->Enum = Cast<UEnum>(SubType);
      return Property;
    }
    case ERiveDataType::String:
      return NewProperty<FStrProperty>(Owner, Name);
    case ERiveDataType::Number:
      return NewProperty<FFloatProperty>(Owner, Name);
    case ERiveDataType::Boolean:
    {
      FBoolProperty* Property = NewProperty<FBoolProperty>(Owner, Name);
      Property->SetBoolSize(sizeof(bool), true);
      return Property;
    }
    case ERiveDataType::Color:
    case ERiveDataType::List:
    {
      FStructProperty* Property = NewProperty<FStructProperty>(Owner, Name);
      Property->Struct = Type == ERiveDataType::Color
                             ? TBaseStructure<FLinearColor>::Get()
                             : FRiveList::StaticStruct();
      return Property;
    }
    case ERiveDataType::ViewModel:
    case ERiveDataType::AssetImage:
    case ERiveDataType::AssetBlob:
    case ERiveDataType::AssetFont:
    case ERiveDataType::Artboard:
    {
      FObjectProperty* Property = NewProperty<FObjectProperty>(Owner, Name);
      Property->SetPropertyFlags(CPF_TObjectPtrWrapper);
      UClass* PropertyClass = URiveViewModel::StaticClass();
      if (UClass* NestedClass = Cast<UClass>(SubType))
      {
        PropertyClass = NestedClass;
      }
      else if (Type == ERiveDataType::AssetImage)
      {
        PropertyClass = UTexture::StaticClass();
      }
      else if (Type == ERiveDataType::AssetBlob)
      {
        PropertyClass = URiveBlobAsset::StaticClass();
      }
      else if (Type == ERiveDataType::AssetFont)
      {
        PropertyClass = URiveExternalFont::StaticClass();
      }
      else if (Type == ERiveDataType::Artboard)
      {
        PropertyClass = URiveArtboard::StaticClass();
      }
      Property->SetPropertyClass(PropertyClass);
      return Property;
    }
    case ERiveDataType::Trigger:
    case ERiveDataType::SymbolListIndex:
    case ERiveDataType::None:
      break;
  }
  return nullptr;
}

static UFunction* AddFunction(
    URiveViewModelClass* Class,
    const FString& BaseName,
    const FString& DisplayName)
{
  const FName FunctionName = MakeUniqueObjectName(
      Class,
      UFunction::StaticClass(),
      FName(*RiveUtils::SanitizeObjectName(BaseName)));
  UFunction* Function = NewObject<UFunction>(Class, FunctionName, RF_Public);
  Function->FunctionFlags = FUNC_Final | FUNC_Native | FUNC_Public |
                            FUNC_BlueprintCallable;
  Function->SetMetaData(TEXT("Category"), *NAME_RiveCategory.ToString());
  Function->SetMetaData(TEXT("DisplayName"), *DisplayName);
  Function->Next = Class->Children;
  Class->Children = Function;
  Class->AddFunctionToFunctionMap(Function, FunctionName);
  return Function;
}

static void FinishFunction(UFunction* Function)
{
  Function->Bind();
  Function->StaticLink(true);
}

static UFunction* AddSetter(
    URiveViewModelClass* Class,
    const FRivePropertyData& Data,
    FName PropertyName,
    UField* SubType)
{
  UFunction* Function = AddFunction(
      Class,
      TEXT("Set_") + Data.Name,
      TEXT("Set ") + Data.Name);
  Function->SetMetaData(TEXT("BlueprintInternalUseOnly"), TEXT("true"));
  FProperty* Param = CreateValueProperty(
      Function,
      TEXT("Value"),
      Data.Type,
      SubType);
  Param->SetPropertyFlags(CPF_Parm);
  Function->AddCppProperty(Param);
  Class->AddSetterFunction(Function, PropertyName);
  FinishFunction(Function);
  return Function;
}

static void AddValueProperty(
    URiveViewModelClass* Class,
    const FRivePropertyData& Data,
    FName PropertyName,
    UField* SubType = nullptr)
{
  FProperty* Property = CreateValueProperty(
      Class,
      PropertyName,
      Data.Type,
      SubType);
  if (Property == nullptr)
  {
    return;
  }

  const bool bIsList = Data.Type == ERiveDataType::List;
  Property->SetPropertyFlags(
      CPF_Edit | CPF_BlueprintVisible |
      (bIsList ? CPF_BlueprintReadOnly : CPF_None));
  Property->SetMetaData(TEXT("Category"), *NAME_RiveCategory.ToString());
  if (Data.Type == ERiveDataType::String)
  {
    Property->SetMetaData(TEXT("MultiLine"), TEXT("true"));
  }
  Class->AddCppProperty(Property);
  if (bIsList)
  {
    return;
  }

  Property->SetMetaData(FBlueprintMetadata::MD_FieldNotify, TEXT(""));
  Class->AddFieldNotify(PropertyName);
  const UFunction* Setter = AddSetter(Class, Data, PropertyName, SubType);
  Property->SetMetaData(
      FBlueprintMetadata::MD_PropertySetFunction,
      *Setter->GetName());
}

static void AddTrigger(
    URiveViewModelClass* Class,
    const FRivePropertyData& Data,
    FName PropertyName)
{
  FMulticastInlineDelegateProperty*
      Property = NewProperty<FMulticastInlineDelegateProperty>(
          Class,
          PropertyName);
  Property->SignatureFunction = URiveViewModel::GetTriggerSignature();
  Property->SetPropertyFlags(CPF_BlueprintAssignable);
  Property->SetMetaData(TEXT("Category"), *NAME_RiveCategory.ToString());
  Class->AddCppProperty(Property);

  UFunction* Function = AddFunction(
      Class,
      TEXT("Fire_") + Data.Name,
      TEXT("Fire ") + Data.Name);
  Class->AddTriggerFunction(Function, PropertyName);
  FinishFunction(Function);
}

static void InitializeClass(
    URiveViewModelClass* Class,
    URiveViewModelSchema* Schema)
{
  UClass* ParentClass = URiveViewModel::StaticClass();
  Class->PropertyLink = ParentClass->PropertyLink;
  Class->SetSuperStruct(ParentClass);
  Class->ClassWithin = ParentClass->ClassWithin;
  Class->ClassConfigName = ParentClass->ClassConfigName;
  Class->ClassFlags |= CLASS_NotPlaceable;
  Class->SetSchema(Schema);
}

// Moves the class and its default object out of the package intact, so its
// remaining instances stay consistent with their layout until replaced.
static UObject* RetireClass(URiveViewModelClass* Class)
{
  UObject* DefaultObject = Class->GetDefaultObject(false);
  if (DefaultObject != nullptr)
  {
    TrashObject(DefaultObject);
  }
  Class->ClassFlags |= CLASS_NewerVersionExists;
  TrashObject(Class);
  return DefaultObject;
}

static void ConstructClass(URiveViewModelClass* Class)
{
  Class->Bind();
  Class->StaticLink(true);
  Class->AssembleReferenceTokenStream(true);
  Class->GetDefaultObject<URiveViewModel>()->bIsGenerated = true;
}

static bool HasNodeDependingOn(const UBlueprint* Blueprint, const UClass* Class)
{
  TArray<UEdGraph*> Graphs;
  Blueprint->GetAllGraphs(Graphs);
  for (const UEdGraph* Graph : Graphs)
  {
    TArray<UK2Node*> Nodes;
    if (Graph != nullptr)
    {
      Graph->GetNodesOfClass(Nodes);
    }
    for (const UK2Node* Node : Nodes)
    {
      TArray<UStruct*> Dependencies;
      if (Node->HasExternalDependencies(&Dependencies) &&
          Dependencies.Contains(Class))
      {
        return true;
      }
    }
  }
  return false;
}

// Saved referencers come from the asset registry, which also covers widget
// view bindings. Unsaved Blueprints are only found by scanning their nodes.
static TSet<UBlueprint*> FindLoadedDependents(const UClass* Class)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::FindClassDependents",
      STAT_Rive_FRiveViewModelSchemaGeneration_FindClassDependents);
  TSet<UBlueprint*> Dependents;
  TArray<FName> Referencers;
  IAssetRegistry::GetChecked().GetReferencers(
      Class->GetOutermost()->GetFName(),
      Referencers);
  for (const FName& PackageName : Referencers)
  {
    const FString PackageString = PackageName.ToString();
    if (UPackage* Package = FindPackage(nullptr, *PackageString))
    {
      if (UBlueprint* Blueprint = FindObjectFast<UBlueprint>(
              Package,
              *FPackageName::GetLongPackageAssetName(PackageString)))
      {
        Dependents.Add(Blueprint);
      }
    }
  }

  for (TObjectIterator<UBlueprint> It; It; ++It)
  {
    if (!It->HasAnyFlags(RF_ClassDefaultObject) &&
        HasNodeDependingOn(*It, Class))
    {
      Dependents.Add(*It);
    }
  }
  return Dependents;
}

static bool HasPinOfEnum(const UBlueprint* Blueprint, const UEnum* Enum)
{
  for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
  {
    if (Variable.VarType.PinSubCategoryObject == Enum)
    {
      return true;
    }
  }
  TArray<UEdGraph*> Graphs;
  Blueprint->GetAllGraphs(Graphs);
  for (const UEdGraph* Graph : Graphs)
  {
    if (Graph == nullptr)
    {
      continue;
    }
    for (const UEdGraphNode* Node : Graph->Nodes)
    {
      if (Node == nullptr)
      {
        continue;
      }
      for (const UEdGraphPin* Pin : Node->Pins)
      {
        if (Pin->PinType.PinSubCategoryObject == Enum)
        {
          return true;
        }
      }
    }
  }
  return false;
}

static TSet<UBlueprint*> FindLoadedDependents(const UEnum* Enum)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::FindEnumDependents",
      STAT_Rive_FRiveViewModelSchemaGeneration_FindEnumDependents);
  TSet<UBlueprint*> Dependents;
  for (TObjectIterator<UBlueprint> It; It; ++It)
  {
    if (!It->HasAnyFlags(RF_ClassDefaultObject) && HasPinOfEnum(*It, Enum))
    {
      Dependents.Add(*It);
    }
  }
  return Dependents;
}

// Blueprints queued while any generation call is running are compiled once,
// when the outermost call returns, so an import that changes several enums
// and classes compiles each dependent a single time.
class FRecompileBatch
{
public:
  FRecompileBatch() { ++Depth; }

  ~FRecompileBatch()
  {
    if (--Depth > 0)
    {
      return;
    }
    TSet<TWeakObjectPtr<UBlueprint>> ToCompile = MoveTemp(Pending);
    for (const TWeakObjectPtr<UBlueprint>& Blueprint : ToCompile)
    {
      if (Blueprint.IsValid())
      {
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(
            Blueprint.Get());
        FKismetEditorUtilities::CompileBlueprint(Blueprint.Get());
      }
    }
  }

  static void Add(const TSet<UBlueprint*>& Blueprints)
  {
    for (UBlueprint* Blueprint : Blueprints)
    {
      Pending.Add(Blueprint);
    }
  }

private:
  static inline int32 Depth = 0;
  static inline TSet<TWeakObjectPtr<UBlueprint>> Pending;
};

static void QueueRecompile(
    const TSet<UBlueprint*>& Dependents,
    const URiveViewModelClass* Class)
{
  for (UBlueprint* Blueprint : Dependents)
  {
    FBlueprintEditorUtils::RefreshExternalBlueprintDependencyNodes(
        Blueprint,
        const_cast<URiveViewModelClass*>(Class));
  }
  FRecompileBatch::Add(Dependents);
}

static void CopyMatchingProperties(
    const URiveViewModel* Source,
    URiveViewModel* Destination)
{
  for (TFieldIterator<FProperty> It(Source->GetClass()); It; ++It)
  {
    const FProperty* SourceProperty = *It;
    const FProperty* DestinationProperty = Destination->GetClass()
                                               ->FindPropertyByName(
                                                   SourceProperty->GetFName());
    if (DestinationProperty != nullptr &&
        DestinationProperty->SameType(SourceProperty))
    {
      DestinationProperty->CopyCompleteValue(
          DestinationProperty->ContainerPtrToValuePtr<void>(Destination),
          SourceProperty->ContainerPtrToValuePtr<void>(Source));
    }
  }
}

static void ReplaceReferences(
    const TMap<UObject*, UObject*>& OldToNew,
    const TSet<UBlueprint*>& Dependents,
    const UClass* OldClass)
{
  TArray<UObject*> Referencees;
  OldToNew.GenerateKeyArray(Referencees);
  TSet<UObject*> Referencers(
      FReferencerFinder::GetAllReferencers(Referencees, nullptr));
  for (UBlueprint* Blueprint : Dependents)
  {
    Referencers.Add(Blueprint);
  }
  for (UObject* Referencer : Referencers)
  {
    if (!OldToNew.Contains(Referencer) && !Referencer->IsIn(OldClass))
    {
      FArchiveReplaceObjectRef<UObject>(
          Referencer,
          OldToNew,
          EArchiveReplaceObjectFlags::IgnoreOuterRef |
              EArchiveReplaceObjectFlags::IgnoreArchetypeRef);
    }
  }
}

// Live view models of the old class are replaced by new instances that take
// over their Rive instance; references to them and to the class follow.
static void ReplaceViewModels(
    URiveViewModelClass* OldClass,
    UObject* OldDefaultObject,
    URiveViewModelClass* NewClass,
    const TSet<UBlueprint*>& Dependents)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::ReplaceViewModels",
      STAT_Rive_FRiveViewModelSchemaGeneration_ReplaceViewModels);
  TMap<UObject*, UObject*> OldToNew;
  OldToNew.Add(OldClass, NewClass);
  if (OldDefaultObject != nullptr)
  {
    OldToNew.Add(OldDefaultObject, NewClass->GetDefaultObject());
  }

  TArray<UObject*> Instances;
  GetObjectsOfClass(OldClass, Instances, false, RF_ClassDefaultObject);
  TArray<URiveViewModel*> Replaced;
  for (UObject* Instance : Instances)
  {
    URiveViewModel* Old = Cast<URiveViewModel>(Instance);
    if (!IsValid(Old))
    {
      continue;
    }
    URiveViewModel* New = NewObject<URiveViewModel>(Old->GetOuter(), NewClass);
    CopyMatchingProperties(Old, New);
    Old->TransferTo(New);
    OldToNew.Add(Old, New);
    Replaced.Add(Old);
  }

  ReplaceReferences(OldToNew, Dependents, OldClass);
  for (URiveViewModel* Old : Replaced)
  {
    Old->MarkAsGarbage();
  }
  if (GEngine)
  {
    GEngine->NotifyToolsOfObjectReplacement(OldToNew);
  }
}

// Goes through the editor's save so source control checks the file out, or
// adds it when "Add New Files when Modified" is on.
static void SavePackage(UPackage* Package)
{
  const bool bSaved = FApp::IsUnattended()
                          ? UEditorLoadingAndSavingUtils::SavePackages(
                                {Package},
                                false)
                          : FEditorFileUtils::PromptForCheckoutAndSave(
                                {Package},
                                false,
                                false) == FEditorFileUtils::PR_Success;
  if (!bSaved)
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("Failed to save %s"),
        *Package->GetName());
  }
}

static UPackage* FindOrCreatePackage(const FString& PackageName)
{
  UPackage* Package = FindPackage(nullptr, *PackageName);
  if (!Package && FPackageName::DoesPackageExist(PackageName))
  {
    Package = UPackageTools::LoadPackage(*PackageName);
  }
  if (!Package)
  {
    Package = CreatePackage(*PackageName);
  }
  Package->FullyLoad();
  return Package;
}

static void SetEnumerators(
    UUserDefinedEnum* Enum,
    TArray<TPair<FName, int64>>& Names)
{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
  Enum->SetEnums(Names, UEnum::ECppForm::Namespaced);
#else
  Enum->SetEnums(
      Names,
      UEnum::ECppForm::Namespaced,
      UEnum::EUnderlyingType::uint8,
      EEnumFlags::None,
      UEnum::EAddMaxKeyIfMissing::Yes);
#endif
}

static TArray<FString> GetEnumeratorNames(const UEnum* Enum)
{
  TArray<FString> Names;
  for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
  {
    Names.Add(Enum->GetNameStringByIndex(Index));
  }
  return Names;
}

static void AppendEnumerators(
    UUserDefinedEnum* Enum,
    const TArray<FString>& Values)
{
  TArray<TPair<FName, int64>> Names;
  for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
  {
    Names.Emplace(Enum->GetNameByIndex(Index), Index);
  }
  for (const FString& Value : Values)
  {
    Names.Emplace(*Enum->GenerateFullEnumName(*Value), Names.Num());
  }
  SetEnumerators(Enum, Names);
  FEnumEditorUtils::EnsureAllDisplayNamesExist(Enum);
}

// Removes, appends, then reorders through the enum editor's own operations,
// so loaded values and pin defaults follow their enumerator by name.
static void UpdateEnumerators(
    UUserDefinedEnum* Enum,
    const TArray<FString>& Values)
{
  const TArray<FString> Current = GetEnumeratorNames(Enum);
  for (int32 Index = Current.Num() - 1; Index >= 0; --Index)
  {
    if (!Values.Contains(Current[Index]))
    {
      FEnumEditorUtils::RemoveEnumeratorFromUserDefinedEnum(Enum, Index);
    }
  }

  TArray<FString> Added;
  for (const FString& Value : Values)
  {
    if (!Current.Contains(Value))
    {
      Added.Add(Value);
    }
  }
  if (Added.Num() > 0)
  {
    FEnumEditorUtils::FEnumEditorManager::Get().PreChange(
        Enum,
        FEnumEditorUtils::Changed);
    Enum->Modify();
    AppendEnumerators(Enum, Added);
    FEnumEditorUtils::PostEditUndo(Enum);
  }

  for (int32 Target = 0; Target < Values.Num(); ++Target)
  {
    const int32 Index = GetEnumeratorNames(Enum).IndexOfByKey(Values[Target]);
    if (Index != Target)
    {
      FEnumEditorUtils::MoveEnumeratorInUserDefinedEnum(Enum, Index, Target);
    }
  }
}

bool FRiveViewModelSchemaGeneration::IsEnabled()
{
  return !CVarUseLegacyViewModelBlueprints.GetValueOnGameThread();
}

void FRiveViewModelSchemaGeneration::GenerateClass(URiveViewModelSchema* Schema)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::GenerateClass",
      STAT_Rive_FRiveViewModelSchemaGeneration_GenerateClass);
  FRecompileBatch Batch;
  UPackage* Package = Schema->GetOutermost();
  const FName ClassName(*(Schema->GetName() + TEXT("_C")));
  URiveViewModelClass* OldClass = Schema->GetGeneratedClass();
  UObject* OldDefaultObject = nullptr;
  TSet<UBlueprint*> Dependents;
  if (OldClass != nullptr)
  {
    Dependents = FindLoadedDependents(OldClass);
    OldDefaultObject = RetireClass(OldClass);
  }
  else if (
      UObject* Existing = StaticFindObjectFast(nullptr, Package, ClassName))
  {
    TrashObject(Existing);
  }

  URiveViewModelClass* Class = NewObject<URiveViewModelClass>(
      Package,
      ClassName,
      RF_Public);
  InitializeClass(Class, Schema);

  const TArray<FRivePropertyData>& Properties = Schema->GetProperties();
  for (int32 Index = Properties.Num() - 1; Index >= 0; --Index)
  {
    const FRivePropertyData& Data = Properties[Index];
    const FName PropertyName = Schema->FindPropertyName(Data.Name);
    if (Data.Type == ERiveDataType::Trigger)
    {
      AddTrigger(Class, Data, PropertyName);
    }
    else if (Data.Type == ERiveDataType::EnumType)
    {
      if (UEnum* Enum = Schema->FindEnum(Data.MetaData))
      {
        AddValueProperty(Class, Data, PropertyName, Enum);
      }
      else
      {
        UE_LOG(
            LogRiveEditor,
            Error,
            TEXT("View model schema %s: no enum '%s' for property '%s'"),
            *Schema->GetName(),
            *Data.MetaData,
            *Data.Name);
      }
    }
    else if (Data.Type == ERiveDataType::ViewModel)
    {
      URiveViewModelSchema* Nested = Schema->IsNestedPropertyTyped(Data.Name)
                                         ? Schema->FindNestedSchema(
                                               Data.MetaData)
                                         : nullptr;
      UClass* NestedClass = Nested == Schema    ? Class
                            : Nested != nullptr ? Nested->GetGeneratedClass()
                                                : nullptr;
      AddValueProperty(Class, Data, PropertyName, NestedClass);
    }
    else
    {
      AddValueProperty(Class, Data, PropertyName);
    }
  }

  ConstructClass(Class);
  Schema->SetGeneratedClass(Class);
  Schema->UpdateClassMetaData();

  if (OldClass != nullptr)
  {
    FLinkerLoad::PRIVATE_PatchNewObjectIntoExport(OldClass, Class);
    if (OldDefaultObject != nullptr)
    {
      FLinkerLoad::PRIVATE_PatchNewObjectIntoExport(
          OldDefaultObject,
          Class->GetDefaultObject());
    }
    ReplaceViewModels(OldClass, OldDefaultObject, Class, Dependents);
  }

  if (FBlueprintActionDatabase* ActionDatabase = FBlueprintActionDatabase::
          TryGet())
  {
    if (OldClass != nullptr)
    {
      ActionDatabase->RefreshClassActions(OldClass);
    }
    ActionDatabase->RefreshClassActions(Class);
  }

  if (OldClass != nullptr)
  {
    QueueRecompile(Dependents, Class);
  }
  Class->MarkPackageDirty();
}

URiveViewModelSchema* FRiveViewModelSchemaGeneration::GenerateSchema(
    const FString& PackageName,
    const FViewModelDefinition& Definition,
    bool bSave,
    const TRiveNameMap<UEnum*>& Enums,
    URiveFile* SourceFile,
    const TMap<FString, URiveViewModelSchema*>& Schemas)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::GenerateSchema",
      STAT_Rive_FRiveViewModelSchemaGeneration_GenerateSchema);
  FRecompileBatch Batch;
  const FString SanitizedPackageName = UPackageTools::SanitizePackageName(
      PackageName);
  UPackage* Package = FindOrCreatePackage(SanitizedPackageName);
  const FString AssetName = FPackageName::GetLongPackageAssetName(
      SanitizedPackageName);
  UObject* Existing = StaticFindObjectFast(nullptr, Package, *AssetName);
  URiveViewModelSchema* Schema = Cast<URiveViewModelSchema>(Existing);
  if (Existing != nullptr && Schema == nullptr)
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("Cannot create view model schema %s: an asset of type %s "
             "already exists there"),
        *SanitizedPackageName,
        *Existing->GetClass()->GetName());
    return nullptr;
  }

  const bool bIsNew = Schema == nullptr;
  if (bIsNew)
  {
    Schema = NewObject<URiveViewModelSchema>(
        Package,
        *AssetName,
        RF_Public | RF_Standalone | RF_Transactional);
  }
  const bool bSourceChanged = SourceFile != nullptr &&
                              Schema->GetSourceFile() !=
                                  TSoftObjectPtr<URiveFile>(SourceFile);
  if (!bIsNew)
  {
    if (!bSourceChanged &&
        Schema->DefinitionMatches(Definition, Enums, Schemas) &&
        Schema->GetGeneratedClass() != nullptr)
    {
      return Schema;
    }
    Schema->Modify();
  }
  if (SourceFile != nullptr)
  {
    Schema->SetSourceFile(SourceFile);
  }

  if (Schema->SetDefinition(Definition, Enums, Schemas) ||
      Schema->GetGeneratedClass() == nullptr)
  {
    GenerateClass(Schema);
  }
  else if (bSourceChanged)
  {
    Schema->UpdateClassMetaData();
  }

  if (bIsNew)
  {
    FAssetRegistryModule::AssetCreated(Schema);
  }
  Package->MarkPackageDirty();
  if (bSave)
  {
    SavePackage(Package);
  }
  return Schema;
}

UUserDefinedEnum* FRiveViewModelSchemaGeneration::GenerateEnum(
    const FString& PackageName,
    const FEnumDefinition& Definition,
    bool bSave)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::GenerateEnum",
      STAT_Rive_FRiveViewModelSchemaGeneration_GenerateEnum);
  FRecompileBatch Batch;
  const FString SanitizedPackageName = UPackageTools::SanitizePackageName(
      PackageName);
  UPackage* Package = FindOrCreatePackage(SanitizedPackageName);
  const FString AssetName = FPackageName::GetLongPackageAssetName(
      SanitizedPackageName);
  UObject* Existing = StaticFindObjectFast(nullptr, Package, *AssetName);
  UUserDefinedEnum* Enum = Cast<UUserDefinedEnum>(Existing);
  if (Existing != nullptr && Enum == nullptr)
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("Cannot create view model enum %s: an asset of type %s already "
             "exists there"),
        *SanitizedPackageName,
        *Existing->GetClass()->GetName());
    return nullptr;
  }

  if (Enum == nullptr)
  {
    Enum = Cast<UUserDefinedEnum>(FEnumEditorUtils::CreateUserDefinedEnum(
        Package,
        *AssetName,
        RF_Public | RF_Standalone | RF_Transactional));
    AppendEnumerators(Enum, Definition.Values);
    FAssetRegistryModule::AssetCreated(Enum);
  }
  else if (GetEnumeratorNames(Enum) != Definition.Values)
  {
    UpdateEnumerators(Enum, Definition.Values);
    FRecompileBatch::Add(FindLoadedDependents(Enum));
  }
  else
  {
    return Enum;
  }

  Package->MarkPackageDirty();
  if (bSave)
  {
    SavePackage(Package);
  }
  return Enum;
}

static void AppendNestedFirst(
    const FViewModelDefinition& Definition,
    const TArray<FViewModelDefinition>& Definitions,
    TSet<const FViewModelDefinition*>& Visited,
    TArray<const FViewModelDefinition*>& Ordered)
{
  bool bAlreadyVisited = false;
  Visited.Add(&Definition, &bAlreadyVisited);
  if (bAlreadyVisited)
  {
    return;
  }
  for (const FRivePropertyData& Property : Definition.PropertyDefinitions)
  {
    if (Property.Type != ERiveDataType::ViewModel)
    {
      continue;
    }
    if (const FViewModelDefinition* Nested = Definitions.FindByPredicate(
            [&Property](const FViewModelDefinition& Candidate) {
              return Candidate.Name.Equals(
                  Property.MetaData,
                  ESearchCase::CaseSensitive);
            }))
    {
      AppendNestedFirst(*Nested, Definitions, Visited, Ordered);
    }
  }
  Ordered.Add(&Definition);
}

static TArray<const FViewModelDefinition*> NestedFirst(
    const TArray<FViewModelDefinition>& Definitions)
{
  TSet<const FViewModelDefinition*> Visited;
  TArray<const FViewModelDefinition*> Ordered;
  for (const FViewModelDefinition& Definition : Definitions)
  {
    AppendNestedFirst(Definition, Definitions, Visited, Ordered);
  }
  return Ordered;
}

static void UnregisterRemovedSchemas(URiveFile* File)
{
  TArray<FName> Removed;
  for (const TPair<FName, TObjectPtr<URiveViewModelSchema>>& Pair :
       File->GetViewModelSchemas())
  {
    const bool bStillDefined = File->ViewModelDefinitions.ContainsByPredicate(
        [&Pair](const FViewModelDefinition& Definition) {
          return FName(*Definition.Name) == Pair.Key;
        });
    if (!bStillDefined)
    {
      UE_LOG(
          LogRiveEditor,
          Warning,
          TEXT("View model '%s' was removed from %s. Its schema %s is no "
               "longer used by the file; delete it once nothing references "
               "it."),
          *Pair.Key.ToString(),
          *File->GetPathName(),
          *GetPathNameSafe(Pair.Value));
      Removed.Add(Pair.Key);
    }
  }
  for (const FName& ViewModelName : Removed)
  {
    File->UnregisterViewModelSchema(ViewModelName);
  }
}

static FString GetGeneratedPackageName(
    const URiveFile* File,
    const FString& Prefix,
    const FString& RiveName,
    const FString& FolderPath)
{
  const FString Folder = FolderPath.IsEmpty()
                             ? FPackageName::GetLongPackagePath(
                                   File->GetOutermost()->GetName())
                             : FolderPath;
  return UPackageTools::SanitizePackageName(
      Folder + TEXT("/") + Prefix +
      RiveUtils::SanitizeObjectName(File->GetName()) + TEXT("_") +
      RiveUtils::SanitizeObjectName(RiveName));
}

FString FRiveViewModelSchemaGeneration::GetSchemaPackageName(
    const URiveFile* File,
    const FString& ViewModelName,
    const FString& FolderPath)
{
  return GetGeneratedPackageName(File, FString(), ViewModelName, FolderPath);
}

FString FRiveViewModelSchemaGeneration::GetEnumPackageName(
    const URiveFile* File,
    const FString& EnumName,
    const FString& FolderPath)
{
  return GetGeneratedPackageName(File, TEXT("E"), EnumName, FolderPath);
}

TSet<UPackage*> FRiveViewModelSchemaGeneration::ReplaceTypes(
    const TMap<UClass*, URiveViewModelClass*>& Classes,
    const TMap<UEnum*, UEnum*>& Enums,
    const TSet<UPackage*>& Excluded)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::ReplaceTypes",
      STAT_Rive_FRiveViewModelSchemaGeneration_ReplaceTypes);
  FRecompileBatch Batch;
  TSet<UBlueprint*> Dependents;
  TMap<UObject*, UObject*> OldToNew;
  OldToNew.Reserve(Classes.Num() * 2 + Enums.Num());
  TArray<URiveViewModel*> Replaced;
  for (const TPair<UClass*, URiveViewModelClass*>& Pair : Classes)
  {
    Dependents.Append(FindLoadedDependents(Pair.Key));
    OldToNew.Add(Pair.Key, Pair.Value);
    if (UObject* OldDefaultObject = Pair.Key->GetDefaultObject(false))
    {
      OldToNew.Add(OldDefaultObject, Pair.Value->GetDefaultObject());
    }
    TArray<UObject*> Instances;
    GetObjectsOfClass(Pair.Key, Instances, false, RF_ClassDefaultObject);
    for (UObject* Instance : Instances)
    {
      URiveViewModel* Old = Cast<URiveViewModel>(Instance);
      if (!IsValid(Old) || Excluded.Contains(Old->GetOutermost()))
      {
        continue;
      }
      URiveViewModel* New = NewObject<URiveViewModel>(
          Old->GetOuter(),
          Pair.Value);
      CopyMatchingProperties(Old, New);
      Old->TransferTo(New);
      OldToNew.Add(Old, New);
      Replaced.Add(Old);
    }
  }
  for (const TPair<UEnum*, UEnum*>& Pair : Enums)
  {
    Dependents.Append(FindLoadedDependents(Pair.Key));
    OldToNew.Add(Pair.Key, Pair.Value);
  }
  for (auto It = Dependents.CreateIterator(); It; ++It)
  {
    if (Excluded.Contains((*It)->GetOutermost()))
    {
      It.RemoveCurrent();
    }
  }

  TArray<UObject*> Referencees;
  OldToNew.GenerateKeyArray(Referencees);
  TSet<UObject*> Referencers(
      FReferencerFinder::GetAllReferencers(Referencees, nullptr));
  for (UBlueprint* Blueprint : Dependents)
  {
    Referencers.Add(Blueprint);
  }
  TSet<UPackage*> Changed;
  for (UObject* Referencer : Referencers)
  {
    if (OldToNew.Contains(Referencer) ||
        Excluded.Contains(Referencer->GetOutermost()))
    {
      continue;
    }
    FArchiveReplaceObjectRef<UObject> Archive(
        Referencer,
        OldToNew,
        EArchiveReplaceObjectFlags::IgnoreOuterRef |
            EArchiveReplaceObjectFlags::IgnoreArchetypeRef);
    if (Archive.GetCount() > 0)
    {
      Changed.Add(Referencer->GetOutermost());
    }
  }
  for (URiveViewModel* Old : Replaced)
  {
    Old->MarkAsGarbage();
  }
  if (GEngine)
  {
    GEngine->NotifyToolsOfObjectReplacement(OldToNew);
  }

  for (UBlueprint* Blueprint : Dependents)
  {
    FBlueprintEditorUtils::RefreshExternalBlueprintDependencyNodes(Blueprint);
    Changed.Add(Blueprint->GetOutermost());
  }
  FRecompileBatch::Add(Dependents);
  if (FBlueprintActionDatabase* ActionDatabase = FBlueprintActionDatabase::
          TryGet())
  {
    for (const TPair<UClass*, URiveViewModelClass*>& Pair : Classes)
    {
      ActionDatabase->RefreshClassActions(Pair.Value);
    }
  }
  return Changed;
}

static FString FindExistingEnumPackage(
    const URiveFile* File,
    const FString& EnumName)
{
  for (const TPair<FName, TObjectPtr<URiveViewModelSchema>>& Pair :
       File->GetViewModelSchemas())
  {
    if (const UEnum* Enum = Pair.Value ? Pair.Value->FindEnum(EnumName)
                                       : nullptr)
    {
      return Enum->GetOutermost()->GetName();
    }
  }
  return FString();
}

static TArray<const FEnumDefinition*> FindGeneratableEnums(
    const URiveFile* File)
{
  TArray<const FEnumDefinition*> Definitions;
  int32 Nameless = 0;
  for (const FEnumDefinition& Definition : File->EnumDefinitions)
  {
    Nameless += Definition.Name.IsEmpty() ? 1 : 0;
    Definitions.Add(&Definition);
  }
  if (Nameless > 1)
  {
    UE_LOG(
        LogRiveEditor,
        Warning,
        TEXT("%s has %d enums with no name, which older Rive exporters wrote "
             "for built-in enums. Their properties can't be told apart and "
             "are left out. Re-export the file to get them."),
        *File->GetName(),
        Nameless);
    Definitions.RemoveAll([](const FEnumDefinition* Definition) {
      return Definition->Name.IsEmpty();
    });
  }
  return Definitions;
}

void FRiveViewModelSchemaGeneration::GenerateForFile(
    URiveFile* File,
    const FString& FolderPath,
    bool bSave,
    const TMap<FString, FString>& SchemaPackages,
    const TRiveNameMap<FString>& EnumPackages)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelSchemaGeneration::GenerateForFile",
      STAT_Rive_FRiveViewModelSchemaGeneration_GenerateForFile);
  FRecompileBatch Batch;
  File->Modify();
  UnregisterRemovedSchemas(File);
  const TArray<const FEnumDefinition*> Definitions = FindGeneratableEnums(File);
  TRiveNameMap<FString> Packages;
  TSet<FString> Claimed;
  for (const FEnumDefinition* Each : Definitions)
  {
    const FEnumDefinition& Definition = *Each;
    FString Package = EnumPackages.FindRef(Definition.Name);
    if (Package.IsEmpty())
    {
      Package = FindExistingEnumPackage(File, Definition.Name);
    }
    if (!Package.IsEmpty())
    {
      Packages.Add(Definition.Name, Package);
      Claimed.Add(Package);
    }
  }
  for (const FEnumDefinition* Each : Definitions)
  {
    const FEnumDefinition& Definition = *Each;
    if (Packages.Contains(Definition.Name))
    {
      continue;
    }
    const FString Base = GetEnumPackageName(File, Definition.Name, FolderPath);
    FString Package = Base;
    for (int32 Suffix = 1; Claimed.Contains(Package); ++Suffix)
    {
      Package = FString::Printf(TEXT("%s_%d"), *Base, Suffix);
    }
    Packages.Add(Definition.Name, Package);
    Claimed.Add(Package);
  }
  TRiveNameMap<UEnum*> Enums;
  for (const FEnumDefinition* Definition : Definitions)
  {
    if (UEnum* Enum = GenerateEnum(
            Packages.FindRef(Definition->Name),
            *Definition,
            bSave))
    {
      Enums.Add(Definition->Name, Enum);
    }
  }

  TMap<FString, URiveViewModelSchema*> Schemas;
  for (const FViewModelDefinition* Definition :
       NestedFirst(File->ViewModelDefinitions))
  {
    FString Package = SchemaPackages.FindRef(Definition->Name);
    if (Package.IsEmpty())
    {
      if (const URiveViewModelSchema* Existing = File->GetViewModelSchema(
              *Definition->Name))
      {
        Package = Existing->GetOutermost()->GetName();
      }
    }
    if (Package.IsEmpty())
    {
      Package = GetSchemaPackageName(File, Definition->Name, FolderPath);
    }
    if (URiveViewModelSchema* Schema = GenerateSchema(
            Package,
            *Definition,
            bSave,
            Enums,
            File,
            Schemas))
    {
      Schemas.Add(Definition->Name, Schema);
      File->RegisterViewModelSchema(*Definition->Name, Schema);
    }
  }

  if (bSave)
  {
    SavePackage(File->GetOutermost());
  }
}
