// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveViewModelMigration.h"

#include "Stats/RiveEditorStats.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "ISourceControlModule.h"
#include "K2Node_CallDelegate.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Logs/RiveEditorLog.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopedSlowTask.h"
#include "ObjectTools.h"
#include "PackageTools.h"
#include "Rive/RiveFile.h"
#include "Rive/RiveViewModelClass.h"
#include "Rive/RiveViewModelSchema.h"
#include "RiveViewModelSchemaGeneration.h"
#include "SourceControlHelpers.h"
#include "UObject/CoreRedirects.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "RiveViewModelMigration"

static const TCHAR* RedirectSection = TEXT("[CoreRedirects]");

static FString AssetPath(const FString& PackageName, const FString& Suffix = {})
{
  return PackageName + TEXT(".") +
         FPackageName::GetLongPackageAssetName(PackageName) + Suffix;
}

FString FRiveViewModelMigrationPlan::FClassMove::GetNewClassPath() const
{
  return AssetPath(SchemaPackage, TEXT("_C"));
}

FString FRiveViewModelMigrationPlan::FEnumMove::GetNewEnumPath() const
{
  return AssetPath(NewPackage);
}

namespace
{
struct FRedirect
{
  const TCHAR* Key;
  ECoreRedirectFlags Flags;
  FString OldName;
  FString NewName;
  FString OverrideClassName;

  FString ToConfigLine() const
  {
    FString Line = FString::Printf(
        TEXT("+%s=(OldName=\"%s\",NewName=\"%s\""),
        Key,
        *OldName,
        *NewName);
    if (!OverrideClassName.IsEmpty())
    {
      Line += FString::Printf(
          TEXT(",OverrideClassName=\"%s\""),
          *OverrideClassName);
    }
    return Line + TEXT(")");
  }

  FCoreRedirect ToCoreRedirect() const
  {
    FCoreRedirect Redirect(Flags, OldName, NewName);
    if (!OverrideClassName.IsEmpty())
    {
      Redirect.OverrideClassName = FCoreRedirectObjectName(OverrideClassName);
    }
    return Redirect;
  }
};
} // namespace

static void RegisterRedirects(const TArray<FRedirect>& Redirects)
{
  TArray<FCoreRedirect> CoreRedirects;
  for (const FRedirect& Redirect : Redirects)
  {
    CoreRedirects.Add(Redirect.ToCoreRedirect());
  }
  FCoreRedirects::AddRedirectList(
      CoreRedirects,
      TEXT("RiveViewModelMigration"));
}

static FString DefaultObjectPath(const FSoftObjectPath& ClassPath)
{
  return ClassPath.GetLongPackageName() + TEXT(".Default__") +
         ClassPath.GetAssetName();
}

static FRedirect MakePackageRedirect(
    const FString& OldPackage,
    const FString& NewPackage)
{
  return {
      TEXT("PackageRedirects"),
      ECoreRedirectFlags::Type_Package,
      OldPackage,
      NewPackage};
}

static TArray<FRedirect> MakeRedirects(const FRiveViewModelMigrationPlan& Plan)
{
  const FString ClassClass = URiveViewModelClass::StaticClass()->GetPathName();
  TArray<FRedirect> Redirects;
  for (const FRiveViewModelMigrationPlan::FFile& File : Plan.Files)
  {
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : File.Classes)
    {
      const FString NewClass = Move.GetNewClassPath();
      Redirects.Add(
          {TEXT("ClassRedirects"),
           ECoreRedirectFlags::Type_Class,
           Move.OldClass.ToString(),
           NewClass,
           ClassClass});
      Redirects.Add(
          {TEXT("ObjectRedirects"),
           ECoreRedirectFlags::Type_Object,
           Move.OldClass.ToString(),
           NewClass});
      Redirects.Add(
          {TEXT("ObjectRedirects"),
           ECoreRedirectFlags::Type_Object,
           DefaultObjectPath(Move.OldClass),
           DefaultObjectPath(FSoftObjectPath(NewClass))});
      for (const TPair<FName, FName>& Rename : Move.RenamedProperties)
      {
        Redirects.Add(
            {TEXT("PropertyRedirects"),
             ECoreRedirectFlags::Type_Property,
             NewClass + TEXT(".") + Rename.Key.ToString(),
             Rename.Value.ToString()});
      }
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : File.Enums)
    {
      Redirects.Add(
          {TEXT("EnumRedirects"),
           ECoreRedirectFlags::Type_Enum,
           Move.OldEnum.ToString(),
           Move.GetNewEnumPath()});
      Redirects.Add(
          {TEXT("ObjectRedirects"),
           ECoreRedirectFlags::Type_Object,
           Move.OldEnum.ToString(),
           Move.GetNewEnumPath()});
    }
  }
  return Redirects;
}

static TArray<FRedirect> MakeDeletedRedirects(
    const FRiveViewModelMigrationPlan& Plan)
{
  TArray<FRedirect> Redirects;
  for (const FRiveViewModelMigrationPlan::FFile& File : Plan.Files)
  {
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : File.Classes)
    {
      Redirects.Add(MakePackageRedirect(
          Move.OldClass.GetLongPackageName(),
          Move.SchemaPackage));
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : File.Enums)
    {
      Redirects.Add(MakePackageRedirect(
          Move.OldEnum.GetLongPackageName(),
          Move.NewPackage));
    }
  }
  return Redirects;
}

static void RemoveStillOnDisk(TArray<FRedirect>& Redirects)
{
  Redirects.RemoveAll([](const FRedirect& Redirect) {
    return FPackageName::DoesPackageExist(
        FPackageName::ObjectPathToPackageName(Redirect.OldName));
  });
}

static TArray<FString> ToConfigLines(const TArray<FRedirect>& Redirects)
{
  TArray<FString> Lines;
  for (const FRedirect& Redirect : Redirects)
  {
    Lines.Add(Redirect.ToConfigLine());
  }
  return Lines;
}

TArray<FString> FRiveViewModelMigrationPlan::GetRedirectLines(
    bool bLegacyAssetsDeleted) const
{
  TArray<FRedirect> Redirects = MakeRedirects(*this);
  if (bLegacyAssetsDeleted)
  {
    Redirects.Append(MakeDeletedRedirects(*this));
  }
  return ToConfigLines(Redirects);
}

bool FRiveViewModelMigration::HasLegacyClasses(const URiveFile* File)
{
  return File != nullptr && File->GetLegacyViewModelClasses().Num() > 0;
}

FString FRiveViewModelMigration::GetDefaultConfigFile()
{
  return FPaths::ConvertRelativePathToFull(
      FPaths::ProjectConfigDir() / TEXT("DefaultEngine.ini"));
}

static bool PackageExists(const FString& PackageName)
{
  return FPackageName::DoesPackageExist(PackageName) ||
         FindPackage(nullptr, *PackageName) != nullptr;
}

static const URiveViewModelSchema* FindExistingSchema(
    const FString& PackageName)
{
  if (!FPackageName::IsValidLongPackageName(PackageName) ||
      !PackageExists(PackageName))
  {
    return nullptr;
  }
  TArray<FAssetData> Assets;
  IAssetRegistry::GetChecked().GetAssetsByPackageName(*PackageName, Assets);
  for (const FAssetData& Asset : Assets)
  {
    if (Asset.IsInstanceOf<URiveViewModelSchema>())
    {
      return Cast<URiveViewModelSchema>(Asset.GetAsset());
    }
  }
  return nullptr;
}

static TArray<TPair<FName, FName>> FindRenamedProperties(
    const FViewModelDefinition& Definition,
    const FString& SchemaPackage)
{
  const URiveViewModelSchema* Schema = FindExistingSchema(SchemaPackage);
  if (Schema == nullptr)
  {
    Schema = GetDefault<URiveViewModelSchema>();
  }
  const TArray<FName> NewNames = Schema->MakePropertyNames(Definition);
  TArray<TPair<FName, FName>> Renamed;
  for (int32 Index = 0; Index < NewNames.Num(); ++Index)
  {
    const FRivePropertyData& Property = Definition.PropertyDefinitions[Index];
    const FName OldName(*Property.Name);
    if (Property.Type != ERiveDataType::SymbolListIndex &&
        OldName != NewNames[Index])
    {
      Renamed.Emplace(OldName, NewNames[Index]);
    }
  }
  return Renamed;
}

void FRiveViewModelMigrationPlan::FFile::SetSchemaFolder(const FString& Folder)
{
  SchemaFolder = Folder;
  UpdatePackages();
}

void FRiveViewModelMigrationPlan::FFile::UpdatePackages()
{
  URiveFile* RiveFile = File.Get();
  if (RiveFile == nullptr)
  {
    return;
  }
  for (FClassMove& Move : Classes)
  {
    Move.SchemaPackage = SchemaFolder / Move.AssetName;
    Move.RenamedProperties.Reset();
    if (const FViewModelDefinition*
            Definition = RiveFile->GetViewModelDefinition(Move.ViewModelName))
    {
      Move.RenamedProperties = FindRenamedProperties(
          *Definition,
          Move.SchemaPackage);
    }
  }
  for (FEnumMove& Move : Enums)
  {
    Move.NewPackage = SchemaFolder / Move.AssetName;
  }
}

static bool IsOwnSchema(const FString& PackageName, const URiveFile* File)
{
  const URiveViewModelSchema* Schema = FindExistingSchema(PackageName);
  return Schema != nullptr &&
         Schema->GetSourceFile().ToSoftObjectPath() == FSoftObjectPath(File);
}

TArray<FString> FRiveViewModelMigrationPlan::Validate() const
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::Validate",
      STAT_Rive_FRiveViewModelMigration_Validate);
  TArray<FString> Problems;
  TMap<FString, FString> Claimed;
  auto Check = [&](const FString& What,
                   const FString& AssetName,
                   const FString& Package,
                   const URiveFile* OwnSchemaFile) {
    FText Reason;
    if (AssetName.IsEmpty())
    {
      Problems.Add(FString::Printf(TEXT("%s needs an asset name."), *What));
      return;
    }
    if (!FName(*AssetName)
             .IsValidXName(
                 INVALID_OBJECTNAME_CHARACTERS INVALID_LONGPACKAGE_CHARACTERS,
                 &Reason) ||
        !FPackageName::IsValidLongPackageName(Package, false, &Reason))
    {
      Problems.Add(FString::Printf(TEXT("%s: %s"), *What, *Reason.ToString()));
      return;
    }
    if (const FString* Other = Claimed.Find(Package))
    {
      Problems.Add(FString::Printf(
          TEXT("%s and %s are both named %s."),
          **Other,
          *What,
          *Package));
      return;
    }
    Claimed.Add(Package, What);
    if (PackageExists(Package) &&
        (OwnSchemaFile == nullptr || !IsOwnSchema(Package, OwnSchemaFile)))
    {
      Problems.Add(FString::Printf(
          TEXT("%s: an asset already exists at %s."),
          *What,
          *Package));
    }
  };
  for (const FFile& Planned : Files)
  {
    for (const FClassMove& Move : Planned.Classes)
    {
      Check(
          FString::Printf(TEXT("View model %s"), *Move.ViewModelName),
          Move.AssetName,
          Move.SchemaPackage,
          Planned.File.Get());
    }
    for (const FEnumMove& Move : Planned.Enums)
    {
      Check(
          FString::Printf(TEXT("Enum %s"), *Move.EnumName),
          Move.AssetName,
          Move.NewPackage,
          nullptr);
    }
  }
  return Problems;
}

static FRiveViewModelMigrationPlan::FFile PlanFile(
    URiveFile* File,
    const FString& SchemaFolder)
{
  FRiveViewModelMigrationPlan::FFile Planned;
  Planned.File = File;
  FString LegacyFolder;
  for (const TPair<FName, FGeneratedClassEntry>& Pair :
       File->GetLegacyViewModelClasses())
  {
    const FSoftObjectPath OldClass = Pair.Value.Entry.ToSoftObjectPath();
    const FViewModelDefinition* Definition = File->GetViewModelDefinition(
        Pair.Key.ToString());
    if (Definition == nullptr || OldClass.IsNull() ||
        !FPackageName::DoesPackageExist(OldClass.GetLongPackageName()))
    {
      Planned.MissingViewModels.Add(Pair.Key.ToString());
      continue;
    }
    LegacyFolder = FPackageName::GetLongPackagePath(
        OldClass.GetLongPackageName());
    FRiveViewModelMigrationPlan::FClassMove& Move = Planned.Classes
                                                        .AddDefaulted_GetRef();
    Move.ViewModelName = Definition->Name;
    Move.OldClass = OldClass;
    Move.AssetName = FPackageName::GetLongPackageAssetName(
        FRiveViewModelSchemaGeneration::GetSchemaPackageName(
            File,
            Definition->Name));
  }

  if (!LegacyFolder.IsEmpty())
  {
    for (const FEnumDefinition& Definition : File->EnumDefinitions)
    {
      const FString OldPackage = UPackageTools::SanitizePackageName(
          LegacyFolder + TEXT("/E") +
          ObjectTools::SanitizeObjectName(Definition.Name));
      if (!FPackageName::DoesPackageExist(OldPackage))
      {
        continue;
      }
      FRiveViewModelMigrationPlan::FEnumMove& Move = Planned.Enums
                                                         .AddDefaulted_GetRef();
      Move.EnumName = Definition.Name;
      Move.OldEnum = FSoftObjectPath(AssetPath(OldPackage));
      Move.AssetName = FPackageName::GetLongPackageAssetName(
          FRiveViewModelSchemaGeneration::GetEnumPackageName(
              File,
              Definition.Name));
    }
  }
  Planned.SetSchemaFolder(
      SchemaFolder.IsEmpty()
          ? FPackageName::GetLongPackagePath(File->GetOutermost()->GetName())
          : SchemaFolder);
  return Planned;
}

static void FindTriggerCalls(FRiveViewModelMigrationPlan& Plan)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::FindTriggerCalls",
      STAT_Rive_FRiveViewModelMigration_FindTriggerCalls);
  TSet<FSoftObjectPath> LegacyClasses;
  for (const FRiveViewModelMigrationPlan::FFile& File : Plan.Files)
  {
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : File.Classes)
    {
      LegacyClasses.Add(Move.OldClass);
    }
  }
  const TSet<FName> LegacyPackages(Plan.LegacyPackages);
  for (TObjectIterator<UBlueprint> It; It; ++It)
  {
    if (It->HasAnyFlags(RF_ClassDefaultObject) ||
        LegacyPackages.Contains(It->GetOutermost()->GetFName()))
    {
      continue;
    }
    TArray<UK2Node_CallDelegate*> Calls;
    FBlueprintEditorUtils::GetAllNodesOfClass(*It, Calls);
    for (const UK2Node_CallDelegate* Call : Calls)
    {
      const UClass* Owner = Call->DelegateReference.GetMemberParentClass(
          Call->GetBlueprintClassFromNode());
      if (Owner != nullptr && LegacyClasses.Contains(FSoftObjectPath(Owner)))
      {
        Plan.TriggerCalls.Add(
            {It->GetPathName(),
             Call->GetGraph()->GetName(),
             Call->DelegateReference.GetMemberName().ToString()});
      }
    }
  }
}

FRiveViewModelMigrationPlan FRiveViewModelMigration::MakePlan(
    const TArray<URiveFile*>& Files,
    const FString& SchemaFolder)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::MakePlan",
      STAT_Rive_FRiveViewModelMigration_MakePlan);
  FRiveViewModelMigrationPlan Plan;
  TSet<FName> FilePackages;
  for (URiveFile* File : Files)
  {
    if (!HasLegacyClasses(File))
    {
      continue;
    }
    FilePackages.Add(File->GetOutermost()->GetFName());
    FRiveViewModelMigrationPlan::FFile Planned = PlanFile(File, SchemaFolder);
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : Planned.Classes)
    {
      Plan.LegacyPackages.AddUnique(*Move.OldClass.GetLongPackageName());
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      Plan.LegacyPackages.AddUnique(*Move.OldEnum.GetLongPackageName());
    }
    Plan.Files.Add(MoveTemp(Planned));
  }

  IAssetRegistry& Registry = IAssetRegistry::GetChecked();
  for (const FName& LegacyPackage : Plan.LegacyPackages)
  {
    TArray<FName> Referencers;
    Registry.GetReferencers(LegacyPackage, Referencers);
    for (const FName& Referencer : Referencers)
    {
      if (!Plan.LegacyPackages.Contains(Referencer) &&
          !FilePackages.Contains(Referencer))
      {
        Plan.ReferencingPackages.AddUnique(Referencer);
      }
    }
  }

  FScopedSlowTask Task(
      Plan.ReferencingPackages.Num(),
      LOCTEXT("LoadingReferencers", "Loading assets that use view models"));
  for (const FName& Package : Plan.ReferencingPackages)
  {
    Task.EnterProgressFrame();
    if (FindPackage(nullptr, *Package.ToString()) == nullptr)
    {
      LoadPackage(nullptr, *Package.ToString(), LOAD_None);
    }
  }
  FindTriggerCalls(Plan);
  return Plan;
}

static bool MakeWritable(const FString& Path, FString& OutError)
{
  if (!IFileManager::Get().FileExists(*Path) ||
      !IFileManager::Get().IsReadOnly(*Path))
  {
    return true;
  }
  if (ISourceControlModule::Get().IsEnabled() &&
      USourceControlHelpers::CheckOutFile(Path, true))
  {
    return true;
  }
  if (FPlatformFileManager::Get().GetPlatformFile().SetReadOnly(*Path, false))
  {
    return true;
  }
  OutError = FString::Printf(TEXT("%s is read-only"), *Path);
  return false;
}

// Adds the lines to the file's [CoreRedirects] section, creating it if
// needed, and leaves everything else in the file as it was.
static bool AppendRedirectLines(
    const FString& Path,
    const TArray<FString>& NewLines,
    FString& OutError)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::AppendRedirectLines",
      STAT_Rive_FRiveViewModelMigration_AppendRedirectLines);
  FString Text;
  if (IFileManager::Get().FileExists(*Path) &&
      !FFileHelper::LoadFileToString(Text, *Path))
  {
    OutError = FString::Printf(TEXT("Could not read %s"), *Path);
    return false;
  }
  const FString Newline = Text.Contains(TEXT("\r\n")) ? TEXT("\r\n")
                                                      : TEXT("\n");
  TArray<FString> Lines;
  Text.ParseIntoArrayLines(Lines, false);
  while (Lines.Num() > 0 && Lines.Last().IsEmpty())
  {
    Lines.Pop();
  }

  TArray<FString> ToAdd;
  for (const FString& Line : NewLines)
  {
    if (!Lines.ContainsByPredicate([&Line](const FString& Existing) {
          return Existing.TrimStartAndEnd() == Line;
        }))
    {
      ToAdd.Add(Line);
    }
  }
  if (ToAdd.Num() == 0)
  {
    return true;
  }

  int32 Insert = INDEX_NONE;
  for (int32 Index = 0; Index < Lines.Num(); ++Index)
  {
    if (Lines[Index].TrimStartAndEnd() == RedirectSection)
    {
      Insert = Index + 1;
      while (Insert < Lines.Num() &&
             !Lines[Insert].TrimStart().StartsWith(TEXT("[")))
      {
        ++Insert;
      }
      while (Insert > Index + 1 &&
             Lines[Insert - 1].TrimStartAndEnd().IsEmpty())
      {
        --Insert;
      }
      break;
    }
  }
  if (Insert == INDEX_NONE)
  {
    if (Lines.Num() > 0)
    {
      Lines.Add(FString());
    }
    Lines.Add(RedirectSection);
    Insert = Lines.Num();
  }
  Lines.Insert(ToAdd, Insert);

  if (!MakeWritable(Path, OutError))
  {
    return false;
  }
  if (!FFileHelper::SaveStringToFile(
          FString::Join(Lines, *Newline) + Newline,
          *Path,
          FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
  {
    OutError = FString::Printf(TEXT("Could not write %s"), *Path);
    return false;
  }
  return true;
}

static bool IsSavable(const UPackage* Package)
{
  return Package != nullptr && Package != GetTransientPackage() &&
         !FPackageName::IsTempPackage(Package->GetName());
}

// The packages already on disk that Run saves. Checking them out before
// anything changes means a refused checkout leaves the project untouched.
static bool CheckOutExistingPackages(
    const FRiveViewModelMigrationPlan& Plan,
    FString& OutError)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::CheckOutExistingPackages",
      STAT_Rive_FRiveViewModelMigration_CheckOutExistingPackages);
  TArray<UPackage*> Packages;
  auto AddExisting = [&Packages](const FString& PackageName) {
    if (!FPackageName::IsValidLongPackageName(PackageName) ||
        !FPackageName::DoesPackageExist(PackageName))
    {
      return;
    }
    UPackage* Package = FindPackage(nullptr, *PackageName);
    if (Package == nullptr)
    {
      Package = LoadPackage(nullptr, *PackageName, LOAD_None);
    }
    if (IsSavable(Package))
    {
      Packages.AddUnique(Package);
    }
  };
  for (const FRiveViewModelMigrationPlan::FFile& Planned : Plan.Files)
  {
    if (const URiveFile* File = Planned.File.Get())
    {
      AddExisting(File->GetOutermost()->GetName());
    }
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : Planned.Classes)
    {
      AddExisting(Move.SchemaPackage);
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      AddExisting(Move.NewPackage);
    }
  }
  for (const FName& PackageName : Plan.ReferencingPackages)
  {
    AddExisting(PackageName.ToString());
  }
  if (Packages.IsEmpty())
  {
    return true;
  }
  if (!FEditorFileUtils::PromptToCheckoutPackages(false, Packages))
  {
    OutError = TEXT("The checkout was cancelled.");
    return false;
  }
  TArray<FString> ReadOnly;
  for (const UPackage* Package : Packages)
  {
    FString Filename;
    if (FPackageName::DoesPackageExist(Package->GetName(), &Filename) &&
        IFileManager::Get().IsReadOnly(*Filename))
    {
      ReadOnly.Add(Package->GetName());
    }
  }
  if (!ReadOnly.IsEmpty())
  {
    OutError = FString::Printf(
        TEXT("These packages are read-only: %s"),
        *FString::Join(ReadOnly, TEXT(", ")));
    return false;
  }
  return true;
}

static bool SavePackages(const TSet<UPackage*>& Packages, FString& OutError)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::SavePackages",
      STAT_Rive_FRiveViewModelMigration_SavePackages);
  TArray<UPackage*> ToSave;
  for (UPackage* Package : Packages)
  {
    if (IsSavable(Package) &&
        (Package->IsDirty() ||
         !FPackageName::DoesPackageExist(Package->GetName())))
    {
      ToSave.Add(Package);
    }
  }
  if (ToSave.IsEmpty())
  {
    return true;
  }
  TArray<UPackage*> Failed;
  if (FEditorFileUtils::PromptForCheckoutAndSave(
          ToSave,
          false,
          false,
          &Failed,
          true) == FEditorFileUtils::PR_Success)
  {
    return true;
  }
  TArray<FString> Names;
  for (const UPackage* Package : Failed)
  {
    Names.Add(Package->GetName());
  }
  OutError = FString::Printf(
      TEXT("Could not save %s. They are converted in memory; save them by "
           "hand."),
      *FString::Join(Names, TEXT(", ")));
  return false;
}

static bool FailSaveForTests(
    const FRiveViewModelMigration::FOptions& Options,
    FString& OutError)
{
#if WITH_DEV_AUTOMATION_TESTS
  if (Options.bFailSaveForTests)
  {
    OutError = TEXT("Saving was disabled for a test.");
    return true;
  }
#endif
  return false;
}

static bool ForceDelete(TArray<UObject*>& Assets, FString& OutError)
{
  if (Assets.IsEmpty())
  {
    return true;
  }
  const int32 Deleted = ObjectTools::ForceDeleteObjects(Assets, false);
  if (Deleted == Assets.Num())
  {
    return true;
  }
  OutError = FString::Printf(
      TEXT("Deleted %d of %d legacy view model assets; delete the rest by "
           "hand."),
      Deleted,
      Assets.Num());
  return false;
}

bool FRiveViewModelMigration::Run(
    const FRiveViewModelMigrationPlan& Plan,
    const FOptions& Options,
    FString& OutError)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::Run",
      STAT_Rive_FRiveViewModelMigration_Run);
  const TArray<FString> Problems = Plan.Validate();
  if (!Problems.IsEmpty())
  {
    OutError = FString::Join(Problems, TEXT(" "));
    return false;
  }
  if (GEditor != nullptr && GEditor->IsPlaySessionInProgress())
  {
    OutError = TEXT("Stop Play In Editor before converting view models.");
    return false;
  }
  if (Options.bSave && !CheckOutExistingPackages(Plan, OutError))
  {
    return false;
  }
  const FString ConfigFile = Options.ConfigFile.IsEmpty()
                                 ? GetDefaultConfigFile()
                                 : Options.ConfigFile;
  if (!MakeWritable(ConfigFile, OutError))
  {
    return false;
  }

  FScopedSlowTask Task(
      4,
      LOCTEXT("Converting", "Converting view models to schemas"));
  Task.EnterProgressFrame();

  TMap<UClass*, URiveViewModelClass*> Classes;
  TMap<UEnum*, UEnum*> Enums;
  TSet<UPackage*> Excluded;
  TSet<UPackage*> Changed;
  TArray<UObject*> LegacyAssets;
  for (const FRiveViewModelMigrationPlan::FFile& Planned : Plan.Files)
  {
    URiveFile* File = Planned.File.Get();
    if (File == nullptr)
    {
      continue;
    }
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : Planned.Classes)
    {
      if (UClass* OldClass = Cast<UClass>(Move.OldClass.TryLoad()))
      {
        Excluded.Add(OldClass->GetOutermost());
        Classes.Add(OldClass, nullptr);
        if (UObject* Blueprint = OldClass->ClassGeneratedBy)
        {
          LegacyAssets.Add(Blueprint);
        }
      }
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      if (UEnum* OldEnum = Cast<UEnum>(Move.OldEnum.TryLoad()))
      {
        Excluded.Add(OldEnum->GetOutermost());
        Enums.Add(OldEnum, nullptr);
        LegacyAssets.Add(OldEnum);
      }
    }
  }

  Task.EnterProgressFrame();
  for (const FRiveViewModelMigrationPlan::FFile& Planned : Plan.Files)
  {
    URiveFile* File = Planned.File.Get();
    if (File == nullptr)
    {
      continue;
    }
    TMap<FString, FString> SchemaPackages;
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : Planned.Classes)
    {
      SchemaPackages.Add(Move.ViewModelName, Move.SchemaPackage);
    }
    TRiveNameMap<FString> EnumPackages;
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      EnumPackages.Add(Move.EnumName, Move.NewPackage);
    }
    FRiveViewModelSchemaGeneration::GenerateForFile(
        File,
        Planned.SchemaFolder,
        false,
        SchemaPackages,
        EnumPackages);
    for (const FRiveViewModelMigrationPlan::FClassMove& Move : Planned.Classes)
    {
      UClass* OldClass = FindObject<UClass>(nullptr, *Move.OldClass.ToString());
      const URiveViewModelSchema* Schema = File->GetViewModelSchema(
          *Move.ViewModelName);
      if (OldClass != nullptr && Schema != nullptr &&
          Schema->GetGeneratedClass() != nullptr)
      {
        Classes.Add(OldClass, Schema->GetGeneratedClass());
      }
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      UEnum* OldEnum = FindObject<UEnum>(nullptr, *Move.OldEnum.ToString());
      UEnum* NewEnum = FindObject<UEnum>(nullptr, *Move.GetNewEnumPath());
      if (OldEnum != nullptr && NewEnum != nullptr)
      {
        Enums.Add(OldEnum, NewEnum);
      }
    }
    for (const TPair<FName, TObjectPtr<URiveViewModelSchema>>& Pair :
         File->GetViewModelSchemas())
    {
      if (Pair.Value != nullptr)
      {
        Changed.Add(Pair.Value->GetOutermost());
      }
    }
    for (const FEnumDefinition& Definition : File->EnumDefinitions)
    {
      for (const TPair<FName, TObjectPtr<URiveViewModelSchema>>& Pair :
           File->GetViewModelSchemas())
      {
        if (const UEnum* Enum = Pair.Value
                                    ? Pair.Value->FindEnum(Definition.Name)
                                    : nullptr)
        {
          Changed.Add(Enum->GetOutermost());
          break;
        }
      }
    }
    for (const FRiveViewModelMigrationPlan::FEnumMove& Move : Planned.Enums)
    {
      if (UPackage* Package = FindPackage(nullptr, *Move.NewPackage))
      {
        Changed.Add(Package);
      }
    }
    File->ClearLegacyViewModelClasses();
    File->MarkPackageDirty();
    Changed.Add(File->GetOutermost());
  }
  for (auto It = Classes.CreateIterator(); It; ++It)
  {
    if (It->Value == nullptr)
    {
      It.RemoveCurrent();
    }
  }
  for (auto It = Enums.CreateIterator(); It; ++It)
  {
    if (It->Value == nullptr)
    {
      It.RemoveCurrent();
    }
  }

  Task.EnterProgressFrame();
  const TArray<FRedirect> Redirects = MakeRedirects(Plan);
  RegisterRedirects(Redirects);
  Changed.Append(
      FRiveViewModelSchemaGeneration::ReplaceTypes(Classes, Enums, Excluded));

  Task.EnterProgressFrame();
  bool bSaved = !Options.bSave || (!FailSaveForTests(Options, OutError) &&
                                   SavePackages(Changed, OutError));
  if (bSaved)
  {
    bSaved = AppendRedirectLines(
        ConfigFile,
        ToConfigLines(Redirects),
        OutError);
  }
  if (Options.bDeleteLegacyAssets && !bSaved)
  {
    OutError += TEXT(" The legacy assets were kept; once the new assets are "
                     "saved, remove them with Clean Legacy Classes.");
  }
  else if (Options.bDeleteLegacyAssets)
  {
    FString DeleteError;
    if (!ForceDelete(LegacyAssets, DeleteError))
    {
      UE_LOG(LogRiveEditor, Warning, TEXT("%s"), *DeleteError);
    }
    TArray<FRedirect> Deleted = MakeDeletedRedirects(Plan);
    RemoveStillOnDisk(Deleted);
    RegisterRedirects(Deleted);
    bSaved = AppendRedirectLines(ConfigFile, ToConfigLines(Deleted), OutError);
  }

  for (const FRiveViewModelMigrationPlan::FTriggerCall& Call :
       Plan.TriggerCalls)
  {
    UE_LOG(
        LogRiveEditor,
        Warning,
        TEXT("%s (%s) calls trigger '%s' on a legacy view model. Replace the "
             "Call node with Fire %s."),
        *Call.Blueprint,
        *Call.Graph,
        *Call.Trigger,
        *Call.Trigger);
  }
  return bSaved;
}

static void AddPreviousNames(
    ECoreRedirectFlags Type,
    const UObject* NewObject,
    const FString& StripSuffix,
    TArray<FRiveViewModelMigration::FLegacyAsset>& OutAssets)
{
  if (NewObject == nullptr)
  {
    return;
  }
  TArray<FCoreRedirectObjectName> PreviousNames;
  FCoreRedirects::FindPreviousNames(
      Type,
      FCoreRedirectObjectName(NewObject->GetPathName()),
      PreviousNames);
  const FString NewPackage = NewObject->GetOutermost()->GetName();
  for (const FCoreRedirectObjectName& Previous : PreviousNames)
  {
    const FString OldPackage = Previous.PackageName.ToString();
    if (OldPackage == NewPackage ||
        !FPackageName::IsValidLongPackageName(OldPackage) ||
        !FPackageName::DoesPackageExist(OldPackage))
    {
      continue;
    }
    if (OutAssets.ContainsByPredicate(
            [&OldPackage](
                const FRiveViewModelMigration::FLegacyAsset& Existing) {
              return Existing.Asset.GetLongPackageName() == OldPackage;
            }))
    {
      continue;
    }
    FSoftObjectPath Asset;
    TArray<FAssetData> InPackage;
    IAssetRegistry::GetChecked().GetAssetsByPackageName(*OldPackage, InPackage);
    for (const FAssetData& Data : InPackage)
    {
      if (Data.IsInstanceOf<UBlueprint>() || Data.IsInstanceOf<UEnum>())
      {
        Asset = Data.GetSoftObjectPath();
        break;
      }
    }
    if (Asset.IsNull())
    {
      FString AssetName = Previous.ObjectName.ToString();
      AssetName.RemoveFromEnd(StripSuffix);
      Asset = FSoftObjectPath(OldPackage + TEXT(".") + AssetName);
    }
    OutAssets.Add({Asset, NewPackage});
  }
}

TArray<FRiveViewModelMigration::FLegacyAsset> FRiveViewModelMigration::
    FindConvertedLegacyAssets(const URiveFile* File)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::FindConvertedLegacyAssets",
      STAT_Rive_FRiveViewModelMigration_FindConvertedLegacyAssets);
  TArray<FLegacyAsset> Assets;
  if (File == nullptr)
  {
    return Assets;
  }
  for (const TPair<FName, TObjectPtr<URiveViewModelSchema>>& Pair :
       File->GetViewModelSchemas())
  {
    if (Pair.Value == nullptr)
    {
      continue;
    }
    AddPreviousNames(
        ECoreRedirectFlags::Type_Class,
        Pair.Value->GetGeneratedClass(),
        TEXT("_C"),
        Assets);
    for (const FEnumDefinition& Definition : File->EnumDefinitions)
    {
      AddPreviousNames(
          ECoreRedirectFlags::Type_Enum,
          Pair.Value->FindEnum(Definition.Name),
          FString(),
          Assets);
    }
  }
  return Assets;
}

bool FRiveViewModelMigration::HasConvertedLegacyAssets(const FAssetData& File)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::HasConvertedLegacyAssets",
      STAT_Rive_FRiveViewModelMigration_HasConvertedLegacyAssets);
  if (File.IsAssetLoaded())
  {
    return !FindConvertedLegacyAssets(Cast<URiveFile>(File.GetAsset()))
                .IsEmpty();
  }
  IAssetRegistry& Registry = IAssetRegistry::GetChecked();
  TArray<FName> Dependencies;
  Registry.GetDependencies(File.PackageName, Dependencies);
  for (const FName& Dependency : Dependencies)
  {
    TArray<FAssetData> Assets;
    Registry.GetAssetsByPackageName(Dependency, Assets);
    for (const FAssetData& Asset : Assets)
    {
      if (!Asset.IsInstanceOf<URiveViewModelSchema>())
      {
        continue;
      }
      TArray<FCoreRedirectObjectName> PreviousNames;
      FCoreRedirects::FindPreviousNames(
          ECoreRedirectFlags::Type_Class,
          FCoreRedirectObjectName(
              Asset.GetSoftObjectPath().ToString() + TEXT("_C")),
          PreviousNames);
      for (const FCoreRedirectObjectName& Previous : PreviousNames)
      {
        const FString OldPackage = Previous.PackageName.ToString();
        if (OldPackage != Asset.PackageName.ToString() &&
            FPackageName::IsValidLongPackageName(OldPackage) &&
            FPackageName::DoesPackageExist(OldPackage))
        {
          return true;
        }
      }
    }
  }
  return false;
}

bool FRiveViewModelMigration::IsFolderRedirected(
    const FString& Folder,
    const FString& ConfigFile)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::IsFolderRedirected",
      STAT_Rive_FRiveViewModelMigration_IsFolderRedirected);
  FConfigFile Config;
  if (ConfigFile.IsEmpty())
  {
    FConfigCacheIni::LoadLocalIniFile(Config, TEXT("Engine"), true);
  }
  else
  {
    Config.Combine(ConfigFile);
  }
  const FConfigSection* Section = Config.FindSection(TEXT("CoreRedirects"));
  if (Section == nullptr)
  {
    return false;
  }
  const FString Prefix = Folder + TEXT("/");
  for (FConfigSection::TConstIterator It(*Section); It; ++It)
  {
    FString OldName;
    if (FParse::Value(*It.Value().GetValue(), TEXT("OldName="), OldName) &&
        OldName.StartsWith(Prefix))
    {
      return true;
    }
  }
  return false;
}

bool FRiveViewModelMigration::DeleteLegacyAssets(
    const TArray<FLegacyAsset>& Assets,
    const FString& ConfigFile,
    FString& OutError)
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveViewModelMigration::DeleteLegacyAssets",
      STAT_Rive_FRiveViewModelMigration_DeleteLegacyAssets);
  if (GEditor != nullptr && GEditor->IsPlaySessionInProgress())
  {
    OutError = TEXT("Stop Play In Editor before deleting view model assets.");
    return false;
  }
  const FString Config = ConfigFile.IsEmpty() ? GetDefaultConfigFile()
                                              : ConfigFile;
  if (!MakeWritable(Config, OutError))
  {
    return false;
  }
  TArray<UObject*> Objects;
  TArray<FString> RedirectedFiles;
  TArray<FRedirect> Redirects;
  for (const FLegacyAsset& Asset : Assets)
  {
    const FString Package = Asset.Asset.GetLongPackageName();
    Redirects.Add(MakePackageRedirect(Package, Asset.NewPackage));
    // Not loaded and already redirected, so it can't load. Nothing can
    // reference it either, so its file is deleted directly.
    const FCoreRedirectObjectName PackageName(NAME_None, NAME_None, *Package);
    UObject* Object = Asset.Asset.ResolveObject();
    if (Object == nullptr && FCoreRedirects::GetRedirectedName(
                                 ECoreRedirectFlags::Type_Package,
                                 PackageName) != PackageName)
    {
      FString Filename;
      if (FPackageName::DoesPackageExist(Package, &Filename))
      {
        RedirectedFiles.Add(FPaths::ConvertRelativePathToFull(Filename));
      }
      continue;
    }
    if (Object == nullptr)
    {
      Object = Asset.Asset.TryLoad();
    }
    if (Object == nullptr)
    {
      OutError = FString::Printf(
          TEXT("Could not load %s"),
          *Asset.Asset.ToString());
      return false;
    }
    Objects.Add(Object);
  }

  bool bDeleted = ForceDelete(Objects, OutError);
  TArray<FString> NotDeleted;
  for (const FString& Filename : RedirectedFiles)
  {
    const bool bMarked = ISourceControlModule::Get().IsEnabled() &&
                         USourceControlHelpers::MarkFileForDelete(Filename);
    if (!bMarked && IFileManager::Get().FileExists(*Filename) &&
        !IFileManager::Get().Delete(*Filename, false, true))
    {
      NotDeleted.Add(Filename);
    }
  }
  if (!RedirectedFiles.IsEmpty())
  {
    IAssetRegistry::GetChecked().ScanModifiedAssetFiles(RedirectedFiles);
  }
  if (!NotDeleted.IsEmpty())
  {
    OutError = FString::Printf(
        TEXT("Could not delete %s"),
        *FString::Join(NotDeleted, TEXT(", ")));
    bDeleted = false;
  }
  RemoveStillOnDisk(Redirects);
  RegisterRedirects(Redirects);
  FString WriteError;
  if (!AppendRedirectLines(Config, ToConfigLines(Redirects), WriteError))
  {
    OutError = bDeleted ? WriteError : OutError + TEXT(" ") + WriteError;
    return false;
  }
  return bDeleted;
}

#undef LOCTEXT_NAMESPACE
