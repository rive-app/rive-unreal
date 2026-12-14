// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveEditorModule.h"

#include "Stats/RiveEditorStats.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "BlueprintActionDatabase.h"
#include "Rive/RiveViewModelClass.h"
#include "Rive/RiveViewModelSchema.h"
#include "IRiveRendererModule.h"
#include "ISettingsEditorModule.h"
#include "ISettingsModule.h"
#include "PropertyEditorModule.h"
#include "RiveDescriptorCustomization.h"
#include "RiveEditorStyle.h"
#include "RiveFileDetailCustomization.h"
#include "RiveFileAssetTypeActions.h"
#include "RiveFileThumbnailRenderer.h"
#include "RiveViewModelSchemaDetailCustomization.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Logs/RiveEditorLog.h"
#include "Rive/RiveDescriptor.h"
#include "Rive/RiveFile.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "Widgets/Notifications/SNotificationList.h"

#if PLATFORM_WINDOWS
#include "WindowsTargetSettings.h"
#endif

#define LOCTEXT_NAMESPACE "RiveEditorModule"

// The action database only discovers classes that are loaded when it starts
// or that it is told about, and schema classes load with their schema.
static void RefreshSchemaClassActions(UObject* Asset)
{
  const URiveViewModelSchema* Schema = Cast<URiveViewModelSchema>(Asset);
  FBlueprintActionDatabase* ActionDatabase = FBlueprintActionDatabase::TryGet();
  if (Schema && Schema->GetGeneratedClass() && ActionDatabase)
  {
    ActionDatabase->RefreshClassActions(Schema->GetGeneratedClass());
  }
}

static bool IsViewModelSchema(const FAssetData& Asset)
{
  return Asset.AssetClassPath ==
         URiveViewModelSchema::StaticClass()->GetClassPathName();
}

static void LoadViewModelSchema(const FAssetData& Asset)
{
  if (IsViewModelSchema(Asset) &&
      FindPackage(nullptr, *Asset.PackageName.ToString()) == nullptr)
  {
    LoadPackageAsync(Asset.PackageName.ToString());
  }
}

void FRiveEditorModule::LoadAllViewModelSchemas()
{
  RIVE_EDITOR_SCOPE_COUNTER(
      "FRiveEditorModule::LoadAllViewModelSchemas",
      STAT_Rive_FRiveEditorModule_LoadAllViewModelSchemas);
  IAssetRegistry& Registry = IAssetRegistry::GetChecked();
  TArray<FAssetData> Assets;
  Registry.GetAssetsByClass(
      URiveViewModelSchema::StaticClass()->GetClassPathName(),
      Assets);
  for (const FAssetData& Asset : Assets)
  {
    LoadViewModelSchema(Asset);
  }
  UE_LOG(
      LogRiveEditor,
      Display,
      TEXT("Loading %d Rive view model schemas"),
      Assets.Num());
  OnAssetAddedHandle = Registry.OnAssetAdded().AddStatic(&LoadViewModelSchema);
}

void FRiveEditorModule::StartupModule()
{
  OnAssetLoadedHandle = FCoreUObjectDelegates::OnAssetLoaded.AddStatic(
      &RefreshSchemaClassActions);

  if (!IsRunningCommandlet())
  {
    IAssetRegistry&
        Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(
                       "AssetRegistry")
                       .Get();
    if (Registry.IsLoadingAssets())
    {
      OnFilesLoadedHandle = Registry.OnFilesLoaded().AddRaw(
          this,
          &FRiveEditorModule::LoadAllViewModelSchemas);
    }
    else
    {
      LoadAllViewModelSchemas();
    }
  }

  FRiveEditorStyle::Initialize();
  UThumbnailManager::Get().RegisterCustomRenderer(
      URiveFile::StaticClass(),
      URiveFileThumbnailRenderer::StaticClass());

  FPropertyEditorModule&
      PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>(
          "PropertyEditor");
  PropertyModule.RegisterCustomClassLayout(
      URiveFile::StaticClass()->GetFName(),
      FOnGetDetailCustomizationInstance::CreateStatic(
          &FRiveFileDetailCustomization::MakeInstance));
  PropertyModule.RegisterCustomClassLayout(
      URiveViewModelSchema::StaticClass()->GetFName(),
      FOnGetDetailCustomizationInstance::CreateStatic(
          &FRiveViewModelSchemaDetailCustomization::MakeInstance));
  PropertyModule.RegisterCustomPropertyTypeLayout(
      FRiveDescriptor::StaticStruct()->GetFName(),
      FOnGetPropertyTypeCustomizationInstance::CreateStatic(
          &FRiveDescriptorCustomization::MakeInstance));

  IAssetTools&
      AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(
                       "AssetTools")
                       .Get();
  RiveAssetCategory = AssetTools.RegisterAdvancedAssetCategory(
      FName(TEXT("Rive")),
      LOCTEXT("RiveFileCategory", "Rive"));
  RegisterAssetTypeActions(
      AssetTools,
      MakeShareable(new FRiveFileAssetTypeActions(RiveAssetCategory)));
}

void FRiveEditorModule::ShutdownModule()
{
  FCoreUObjectDelegates::OnAssetLoaded.Remove(OnAssetLoadedHandle);
  if (IAssetRegistry* Registry = IAssetRegistry::Get())
  {
    Registry->OnFilesLoaded().Remove(OnFilesLoadedHandle);
    Registry->OnAssetAdded().Remove(OnAssetAddedHandle);
  }

  FRiveEditorStyle::Shutdown();
  if (RHINotification)
  {
    RHINotification->SetExpireDuration(0.0f);
    RHINotification->ExpireAndFadeout();
    RHINotification.Reset();
  }

  if (UObjectInitialized())
  {
    UThumbnailManager::Get().UnregisterCustomRenderer(URiveFile::StaticClass());
  }

  if (FModuleManager::Get().IsModuleLoaded("PropertyEditor"))
  {
    FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<
        FPropertyEditorModule>("PropertyEditor");
    PropertyModule.UnregisterCustomClassLayout(
        URiveFile::StaticClass()->GetFName());
    PropertyModule.UnregisterCustomClassLayout(
        URiveViewModelSchema::StaticClass()->GetFName());
    PropertyModule.UnregisterCustomPropertyTypeLayout(
        FRiveDescriptor::StaticStruct()->GetFName());
  }

  // Unregister all the asset types that we registered
  if (FModuleManager::Get().IsModuleLoaded("AssetTools"))
  {
    IAssetTools&
        AssetTools = FModuleManager::GetModuleChecked<FAssetToolsModule>(
                         "AssetTools")
                         .Get();
    for (int32 Index = 0; Index < CreatedAssetTypeActions.Num(); ++Index)
    {
      AssetTools.UnregisterAssetTypeActions(
          CreatedAssetTypeActions[Index].ToSharedRef());
    }
  }
  CreatedAssetTypeActions.Empty();

  if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<
          ISettingsModule>("Settings"))
  {
    SettingsModule->UnregisterSettings("Project", "Plugins", "Rive");
  }
}

void FRiveEditorModule::RegisterAssetTypeActions(
    IAssetTools& AssetTools,
    TSharedRef<IAssetTypeActions> Action)
{
  AssetTools.RegisterAssetTypeActions(Action);
  CreatedAssetTypeActions.Add(Action);
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FRiveEditorModule, RiveEditor)
