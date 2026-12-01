// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Rive/RiveViewModelSchema.h"

class URiveFile;
class URiveViewModelClass;
class URiveViewModelSchema;
class UUserDefinedEnum;
struct FEnumDefinition;
struct FViewModelDefinition;

// Generates URiveViewModelSchema assets and their classes for a .riv's view
// models. Classes are built directly from the schema, with no Blueprint.
struct RIVEEDITOR_API FRiveViewModelSchemaGeneration
{
  // True when imports should generate schemas instead of view model
  // Blueprints (off with Rive.ViewModels.UseLegacyBlueprints).
  static bool IsEnabled();

  // Generates an enum per Rive enum and a schema per view model. Each goes
  // to its package in SchemaPackages or EnumPackages (keyed by Rive name),
  // else where the file's schemas already have it, else into FolderPath, or
  // next to the file when FolderPath is empty.
  static void GenerateForFile(
      URiveFile* File,
      const FString& FolderPath = FString(),
      bool bSave = true,
      const TMap<FString, FString>& SchemaPackages = {},
      const TRiveNameMap<FString>& EnumPackages = {});

  // Enumerator names are the Rive value names. An existing enum is edited
  // in place, and left untouched when its values already match.
  static UUserDefinedEnum* GenerateEnum(
      const FString& PackageName,
      const FEnumDefinition& Definition,
      bool bSave = true);

  // Enums and Schemas map Rive enum and view model names to the types enum
  // and nested view model properties use; a missing nested schema leaves its
  // property as URiveViewModel.
  static URiveViewModelSchema* GenerateSchema(
      const FString& PackageName,
      const FViewModelDefinition& Definition,
      bool bSave = true,
      const TRiveNameMap<UEnum*>& Enums = {},
      URiveFile* SourceFile = nullptr,
      const TMap<FString, URiveViewModelSchema*>& Schemas = {});

  // Rebuilds the schema's class in place and recompiles loaded Blueprints
  // that reference it.
  static void GenerateClass(URiveViewModelSchema* Schema);

  // Where GenerateForFile puts a view model's schema and an enum, next to
  // the file when FolderPath is empty.
  static FString GetSchemaPackageName(
      const URiveFile* File,
      const FString& ViewModelName,
      const FString& FolderPath = FString());
  static FString GetEnumPackageName(
      const URiveFile* File,
      const FString& EnumName,
      const FString& FolderPath = FString());

  // Points loaded objects outside Excluded at the new classes and enums,
  // replaces live view models and recompiles dependent Blueprints. Returns
  // the packages that changed.
  static TSet<UPackage*> ReplaceTypes(
      const TMap<UClass*, URiveViewModelClass*>& Classes,
      const TMap<UEnum*, UEnum*>& Enums,
      const TSet<UPackage*>& Excluded);
};
