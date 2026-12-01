// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "RiveInternalTypes.h"
#include "UObject/Object.h"
#include "RiveViewModelSchema.generated.h"

class URiveFile;
class URiveViewModelClass;

template <typename ValueType>
struct TRiveNameKeyFuncs : TDefaultMapKeyFuncs<FString, ValueType, false>
{
  static bool Matches(const FString& A, const FString& B)
  {
    return A.Equals(B, ESearchCase::CaseSensitive);
  }
  static uint32 GetKeyHash(const FString& Key) { return FCrc::StrCrc32(*Key); }
};

template <typename ValueType>
using TRiveNameMap = TMap<
    FString,
    ValueType,
    FDefaultSetAllocator,
    TRiveNameKeyFuncs<ValueType>>;

USTRUCT()
struct FRiveSchemaEnum
{
  GENERATED_BODY()

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  FString RiveName;

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TObjectPtr<UEnum> Enum;

  bool operator==(const FRiveSchemaEnum& Other) const
  {
    return Enum == Other.Enum &&
           RiveName.Equals(Other.RiveName, ESearchCase::CaseSensitive);
  }
};

// The type of a Rive view model: its properties and the class generated from
// them. Instance names and default values belong to the URiveFile.
UCLASS(BlueprintType)
class RIVE_API URiveViewModelSchema : public UObject
{
  GENERATED_BODY()

public:
  const FString& GetViewModelName() const { return ViewModelName; }

  const TArray<FRivePropertyData>& GetProperties() const { return Properties; }

  URiveViewModelClass* GetGeneratedClass() const { return GeneratedClass; }

  FName FindPropertyName(const FString& RiveName) const;

  const FString* FindRiveName(FName PropertyName) const;

  // Keyed by the Rive enum name an enum property's MetaData holds.
  UEnum* FindEnum(const FString& RiveEnumName) const;

  // Keyed by the Rive view model name a view model property's MetaData holds.
  URiveViewModelSchema* FindNestedSchema(
      const FString& RiveViewModelName) const;

  bool IsNestedPropertyTyped(const FString& RivePropertyName) const
  {
    return !UntypedNestedProperties.Contains(RivePropertyName);
  }

#if WITH_EDITOR
  bool DefinitionMatches(
      const FViewModelDefinition& Definition,
      const TRiveNameMap<UEnum*>& AvailableEnums = {},
      const TMap<FString, URiveViewModelSchema*>& AvailableSchemas = {}) const;

  // Returns true when the definition's properties, enums or nested schemas
  // differ from the current ones. Existing properties keep their Unreal names.
  bool SetDefinition(
      const FViewModelDefinition& Definition,
      const TRiveNameMap<UEnum*>& AvailableEnums = {},
      const TMap<FString, URiveViewModelSchema*>& AvailableSchemas = {});

  // The Unreal property names SetDefinition would give the definition's
  // properties, in definition order.
  TArray<FName> MakePropertyNames(const FViewModelDefinition& Definition) const;

  void SetGeneratedClass(URiveViewModelClass* InClass)
  {
    GeneratedClass = InClass;
  }

  void UpdateClassMetaData() const;

  void SetNestedPropertyTyped(const FString& RivePropertyName, bool bTyped)
  {
    if (bTyped)
    {
      UntypedNestedProperties.Remove(RivePropertyName);
    }
    else
    {
      UntypedNestedProperties.Add(RivePropertyName);
    }
  }

  virtual void PostLoad() override;
  virtual bool Rename(
      const TCHAR* NewName = nullptr,
      UObject* NewOuter = nullptr,
      ERenameFlags Flags = REN_None) override;
#endif

#if WITH_EDITORONLY_DATA
  const TSoftObjectPtr<URiveFile>& GetSourceFile() const { return SourceFile; }

  void SetSourceFile(URiveFile* InFile);
#endif

private:
#if WITH_EDITORONLY_DATA
  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TSoftObjectPtr<URiveFile> SourceFile;
#endif

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  FString ViewModelName;

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TArray<FRivePropertyData> Properties;

  // Parallel to Properties. Rive names are case-sensitive and FNames are
  // not, so colliding names get a numeric suffix.
  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TArray<FName> PropertyNames;

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TArray<FRiveSchemaEnum> Enums;

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TMap<FString, TObjectPtr<URiveViewModelSchema>> NestedSchemas;

  UPROPERTY()
  TSet<FString> UntypedNestedProperties;

  UPROPERTY(VisibleAnywhere, Category = "Rive")
  TObjectPtr<URiveViewModelClass> GeneratedClass;
};
