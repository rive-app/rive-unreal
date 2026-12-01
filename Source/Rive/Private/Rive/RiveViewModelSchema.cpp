// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "Rive/RiveViewModelSchema.h"

#include "Stats/RiveStats.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Rive/RiveFile.h"
#include "Rive/RiveViewModel.h"
#include "Rive/RiveUtils.h"
#include "Rive/RiveViewModelClass.h"

static bool IsSameProperty(
    const FRivePropertyData& A,
    const FRivePropertyData& B)
{
  return A.Type == B.Type &&
         A.Name.Equals(B.Name, ESearchCase::CaseSensitive) &&
         A.MetaData.Equals(B.MetaData, ESearchCase::CaseSensitive);
}

static bool IsReservedName(FName Name)
{
  const UClass* BaseClass = URiveViewModel::StaticClass();
  return BaseClass->FindPropertyByName(Name) != nullptr ||
         BaseClass->FindFunctionByName(Name) != nullptr;
}

static FName MakeUniquePropertyName(
    const FString& RiveName,
    const TArray<FName>& TakenNames)
{
  FName Candidate(*RiveName);
  int32 Suffix = 2;
  while (Candidate.IsNone() || TakenNames.Contains(Candidate) ||
         IsReservedName(Candidate))
  {
    Candidate = FName(*FString::Printf(TEXT("%s_%d"), *RiveName, Suffix++));
  }
  return Candidate;
}

FName URiveViewModelSchema::FindPropertyName(const FString& RiveName) const
{
  for (int32 Index = 0; Index < Properties.Num(); ++Index)
  {
    if (Properties[Index].Name.Equals(RiveName, ESearchCase::CaseSensitive))
    {
      return PropertyNames[Index];
    }
  }
  return NAME_None;
}

const FString* URiveViewModelSchema::FindRiveName(FName PropertyName) const
{
  const int32 Index = PropertyNames.Find(PropertyName);
  return Index != INDEX_NONE ? &Properties[Index].Name : nullptr;
}

UEnum* URiveViewModelSchema::FindEnum(const FString& RiveEnumName) const
{
  for (const FRiveSchemaEnum& Each : Enums)
  {
    if (Each.RiveName.Equals(RiveEnumName, ESearchCase::CaseSensitive))
    {
      return Each.Enum;
    }
  }
  return nullptr;
}

URiveViewModelSchema* URiveViewModelSchema::FindNestedSchema(
    const FString& RiveViewModelName) const
{
  const TObjectPtr<URiveViewModelSchema>* Schema = NestedSchemas.Find(
      RiveViewModelName);
  return Schema != nullptr ? Schema->Get() : nullptr;
}

#if WITH_EDITOR
static TArray<FRiveSchemaEnum> CollectUsedEnums(
    const FViewModelDefinition& Definition,
    const TRiveNameMap<UEnum*>& AvailableEnums)
{
  TArray<FRiveSchemaEnum> Used;
  for (const FRivePropertyData& Property : Definition.PropertyDefinitions)
  {
    if (Property.Type != ERiveDataType::EnumType)
    {
      continue;
    }
    if (UEnum* const* Enum = AvailableEnums.Find(Property.MetaData))
    {
      Used.AddUnique({Property.MetaData, *Enum});
    }
  }
  return Used;
}

static TMap<FString, TObjectPtr<URiveViewModelSchema>> CollectUsedSchemas(
    const FViewModelDefinition& Definition,
    const TMap<FString, URiveViewModelSchema*>& AvailableSchemas,
    URiveViewModelSchema* Self)
{
  TMap<FString, TObjectPtr<URiveViewModelSchema>> Used;
  for (const FRivePropertyData& Property : Definition.PropertyDefinitions)
  {
    if (Property.Type != ERiveDataType::ViewModel)
    {
      continue;
    }
    if (Property.MetaData.Equals(Definition.Name, ESearchCase::CaseSensitive))
    {
      Used.Add(Property.MetaData, Self);
    }
    else if (
        URiveViewModelSchema* const* Schema = AvailableSchemas.Find(
            Property.MetaData))
    {
      Used.Add(Property.MetaData, *Schema);
    }
  }
  return Used;
}

bool URiveViewModelSchema::DefinitionMatches(
    const FViewModelDefinition& Definition,
    const TRiveNameMap<UEnum*>& AvailableEnums,
    const TMap<FString, URiveViewModelSchema*>& AvailableSchemas) const
{
  if (!ViewModelName.Equals(Definition.Name, ESearchCase::CaseSensitive) ||
      Properties.Num() != Definition.PropertyDefinitions.Num() ||
      Enums != CollectUsedEnums(Definition, AvailableEnums) ||
      !NestedSchemas.OrderIndependentCompareEqual(CollectUsedSchemas(
          Definition,
          AvailableSchemas,
          const_cast<URiveViewModelSchema*>(this))))
  {
    return false;
  }
  for (int32 Index = 0; Index < Properties.Num(); ++Index)
  {
    if (!IsSameProperty(
            Properties[Index],
            Definition.PropertyDefinitions[Index]))
    {
      return false;
    }
  }
  return true;
}

bool URiveViewModelSchema::SetDefinition(
    const FViewModelDefinition& Definition,
    const TRiveNameMap<UEnum*>& AvailableEnums,
    const TMap<FString, URiveViewModelSchema*>& AvailableSchemas)
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModelSchema::SetDefinition",
      STAT_Rive_URiveViewModelSchema_SetDefinition);
  if (DefinitionMatches(Definition, AvailableEnums, AvailableSchemas))
  {
    return false;
  }

  PropertyNames = MakePropertyNames(Definition);
  ViewModelName = Definition.Name;
  Properties = Definition.PropertyDefinitions;
  Enums = CollectUsedEnums(Definition, AvailableEnums);
  NestedSchemas = CollectUsedSchemas(Definition, AvailableSchemas, this);
  return true;
}

TArray<FName> URiveViewModelSchema::MakePropertyNames(
    const FViewModelDefinition& Definition) const
{
  TArray<FName> NewNames;
  NewNames.Reserve(Definition.PropertyDefinitions.Num());
  for (const FRivePropertyData& Property : Definition.PropertyDefinitions)
  {
    NewNames.Add(FindPropertyName(Property.Name));
  }
  for (int32 Index = 0; Index < NewNames.Num(); ++Index)
  {
    if (NewNames[Index].IsNone())
    {
      NewNames[Index] = MakeUniquePropertyName(
          Definition.PropertyDefinitions[Index].Name,
          NewNames);
    }
  }
  return NewNames;
}

void URiveViewModelSchema::UpdateClassMetaData() const
{
  if (GeneratedClass == nullptr)
  {
    return;
  }
  GeneratedClass->SetMetaData(TEXT("DisplayName"), *ViewModelName);
  FString ToolTip = TEXT("Rive view model ") + ViewModelName;
  if (!SourceFile.IsNull())
  {
    ToolTip += TEXT(" from ") +
               SourceFile.ToSoftObjectPath().GetLongPackageName();
  }
  GeneratedClass->SetMetaData(TEXT("ToolTip"), *ToolTip);
}

static TSoftObjectPtr<URiveFile> FindReferencingFile(const UPackage* Package)
{
  IAssetRegistry* Registry = IAssetRegistry::Get();
  if (Registry == nullptr)
  {
    return nullptr;
  }
  TArray<FName> Referencers;
  Registry->GetReferencers(Package->GetFName(), Referencers);
  for (const FName& Referencer : Referencers)
  {
    TArray<FAssetData> Assets;
    Registry->GetAssetsByPackageName(Referencer, Assets);
    for (const FAssetData& Asset : Assets)
    {
      if (Asset.AssetClassPath == URiveFile::StaticClass()->GetClassPathName())
      {
        return TSoftObjectPtr<URiveFile>(Asset.GetSoftObjectPath());
      }
    }
  }
  return nullptr;
}

bool URiveViewModelSchema::Rename(
    const TCHAR* NewName,
    UObject* NewOuter,
    ERenameFlags Flags)
{
  if (IsValid(GeneratedClass) && GeneratedClass->GetOuter() == GetOutermost() &&
      !RiveUtils::RenamePackageSibling(
          GeneratedClass,
          (NewName != nullptr ? FString(NewName) : GetName()) + TEXT("_C"),
          NewOuter,
          Flags))
  {
    return false;
  }
  return Super::Rename(NewName, NewOuter, Flags);
}

void URiveViewModelSchema::PostLoad()
{
  RIVE_SCOPE_COUNTER(
      "URiveViewModelSchema::PostLoad",
      STAT_Rive_URiveViewModelSchema_PostLoad);
  Super::PostLoad();
  if (SourceFile.IsNull())
  {
    SourceFile = FindReferencingFile(GetPackage());
  }
  UpdateClassMetaData();
}
#endif

#if WITH_EDITORONLY_DATA
void URiveViewModelSchema::SetSourceFile(URiveFile* InFile)
{
  SourceFile = InFile;
}
#endif
