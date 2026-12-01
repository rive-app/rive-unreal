// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/SoftObjectPath.h"

class URiveFile;
struct FAssetData;

// What converting legacy view model Blueprints to schemas will do. See
// "View model migration" in Plugins/Rive/docs/architecture.md.
struct RIVEEDITOR_API FRiveViewModelMigrationPlan
{
  struct RIVEEDITOR_API FClassMove
  {
    FString ViewModelName;
    FSoftObjectPath OldClass;
    // Defaults to the name a normal import would use.
    FString AssetName;
    FString SchemaPackage;
    TArray<TPair<FName, FName>> RenamedProperties;

    FString GetNewClassPath() const;
  };

  struct RIVEEDITOR_API FEnumMove
  {
    FString EnumName;
    FSoftObjectPath OldEnum;
    FString AssetName;
    FString NewPackage;

    FString GetNewEnumPath() const;
  };

  struct RIVEEDITOR_API FFile
  {
    TWeakObjectPtr<URiveFile> File;
    // Where this file's schemas and enums go. Defaults to the file's folder.
    FString SchemaFolder;
    TArray<FClassMove> Classes;
    TArray<FEnumMove> Enums;
    // Legacy classes whose view model is no longer in the file.
    TArray<FString> MissingViewModels;

    void SetSchemaFolder(const FString& Folder);
    // Recomputes the new packages from SchemaFolder and the asset names.
    void UpdatePackages();
  };

  struct FTriggerCall
  {
    FString Blueprint;
    FString Graph;
    FString Trigger;
  };

  TArray<FFile> Files;
  TArray<FName> LegacyPackages;
  TArray<FName> ReferencingPackages;
  TArray<FTriggerCall> TriggerCalls;

  // The [CoreRedirects] entries, as written to the config file. Package
  // redirects are only safe once the legacy assets are deleted.
  TArray<FString> GetRedirectLines(bool bLegacyAssetsDeleted) const;

  // Invalid names, clashing packages and existing assets in the way. Run
  // refuses a plan with any.
  TArray<FString> Validate() const;
};

struct RIVEEDITOR_API FRiveViewModelMigration
{
  struct FOptions
  {
    // Saves the schemas, enums, files and every package that changed.
    bool bSave = true;
    bool bDeleteLegacyAssets = false;
    // Defaults to the project's DefaultEngine.ini.
    FString ConfigFile;
#if WITH_DEV_AUTOMATION_TESTS
    bool bFailSaveForTests = false;
#endif
  };

  static bool HasLegacyClasses(const URiveFile* File);

  // Loads the packages that reference the legacy classes and enums so their
  // trigger calls can be reported. An empty SchemaFolder means each file's
  // own folder.
  static FRiveViewModelMigrationPlan MakePlan(
      const TArray<URiveFile*>& Files,
      const FString& SchemaFolder = FString());

  static bool Run(
      const FRiveViewModelMigrationPlan& Plan,
      const FOptions& Options,
      FString& OutError);

  struct FLegacyAsset
  {
    FSoftObjectPath Asset;
    FString NewPackage;
  };

  // Legacy Blueprints and enums still on disk whose class or enum is
  // redirected to one of the file's schemas.
  static TArray<FLegacyAsset> FindConvertedLegacyAssets(const URiveFile* File);

  // The same question from the asset registry, without loading the file.
  static bool HasConvertedLegacyAssets(const FAssetData& File);

  // Deletes the assets, then adds redirects for the ones gone to the config
  // file. An empty ConfigFile means the project's DefaultEngine.ini.
  static bool DeleteLegacyAssets(
      const TArray<FLegacyAsset>& Assets,
      const FString& ConfigFile,
      FString& OutError);

  static bool IsFolderRedirected(
      const FString& Folder,
      const FString& ConfigFile = FString());

  static FString GetDefaultConfigFile();
};
