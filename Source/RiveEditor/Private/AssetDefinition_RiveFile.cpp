// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "AssetDefinition_RiveFile.h"

#include "ContentBrowserMenuContexts.h"
#include "EditorAssetLibrary.h"
// #include "RiveFileAssetToolkit.h"
#include "PackageTools.h"
#include "RiveFileEditor.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/RiveWidgetFactory.h"
#include "Logs/RiveEditorLog.h"
#include "Rive/RiveFile.h"

#include "EditorFramework/AssetImportData.h"
#include "Factories/RiveRenderTargetFactory.h"
#include "Rive/RiveUtils.h"
#include "RiveViewModelMigration.h"
#include "SRiveViewModelMigrationDialog.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Misc/MessageDialog.h"
#include "Widgets/Notifications/SNotificationList.h"

#define LOCTEXT_NAMESPACE "URiveFile_AssetDefinitionDefault"

namespace MenuExtension_RiveFile
{
void ExecuteCreateWidget(const FToolMenuContext& InContext)
{
  const UContentBrowserAssetContextMenuContext*
      CBContext = UContentBrowserAssetContextMenuContext::FindContextWithAssets(
          InContext);

  TArray<URiveFile*> RiveFiles = CBContext->LoadSelectedObjects<URiveFile>();
  for (URiveFile* RiveFile : RiveFiles)
  {
    if (IsValid(RiveFile))
    {
      FRiveWidgetFactory(RiveFile).Create();
    }
  }
}

void ExecuteCreateRenderTarget(const FToolMenuContext& InContext)
{
  const UContentBrowserAssetContextMenuContext*
      CBContext = UContentBrowserAssetContextMenuContext::FindContextWithAssets(
          InContext);

  TArray<URiveFile*> RiveFileObjects = CBContext
                                           ->LoadSelectedObjects<URiveFile>();
  for (URiveFile* RiveFile : RiveFileObjects)
  {
    if (IsValid(RiveFile))
    {
      FRiveRenderTargetFactory(RiveFile).Create();
    }
  }
}

void DeleteConvertedLegacyAssets(URiveFile* File)
{
  const TArray<FRiveViewModelMigration::FLegacyAsset>
      Assets = FRiveViewModelMigration::FindConvertedLegacyAssets(File);
  if (Assets.IsEmpty())
  {
    FMessageDialog::Open(
        EAppMsgType::Ok,
        FText::Format(
            LOCTEXT(
                "RiveFile_NoLegacyAssets",
                "{0} has no legacy view model assets left to remove."),
            FText::FromString(File->GetName())));
    return;
  }
  TArray<FString> Names;
  for (const FRiveViewModelMigration::FLegacyAsset& Asset : Assets)
  {
    Names.Add(Asset.Asset.GetLongPackageName());
  }
  if (FMessageDialog::Open(
          EAppMsgType::OkCancel,
          FText::Format(
              LOCTEXT(
                  "RiveFile_ConfirmDeleteLegacy",
                  "Delete the legacy view model assets converted from {0}, "
                  "and redirect their packages to the schemas in "
                  "DefaultEngine.ini?\n\n{1}"),
              FText::FromString(File->GetName()),
              FText::FromString(FString::Join(Names, TEXT("\n"))))) !=
      EAppReturnType::Ok)
  {
    return;
  }
  FString Error;
  if (!FRiveViewModelMigration::DeleteLegacyAssets(Assets, FString(), Error))
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("Removing legacy view model assets did not finish: %s"),
        *Error);
    FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(Error));
  }
}

bool HasConvertedLegacyAssets(
    const UContentBrowserAssetContextMenuContext* Context)
{
  return Context->SelectedAssets.ContainsByPredicate(
      &FRiveViewModelMigration::HasConvertedLegacyAssets);
}

void ExecuteCleanLegacyClasses(const FToolMenuContext& InContext)
{
  const UContentBrowserAssetContextMenuContext*
      CBContext = UContentBrowserAssetContextMenuContext::FindContextWithAssets(
          InContext);
  for (const FAssetData& Asset : CBContext->SelectedAssets)
  {
    if (FRiveViewModelMigration::HasConvertedLegacyAssets(Asset))
    {
      if (URiveFile* RiveFile = Cast<URiveFile>(Asset.GetAsset()))
      {
        DeleteConvertedLegacyAssets(RiveFile);
      }
    }
  }
}

void ExecuteConvertViewModels(const FToolMenuContext& InContext)
{
  const UContentBrowserAssetContextMenuContext*
      CBContext = UContentBrowserAssetContextMenuContext::FindContextWithAssets(
          InContext);

  TArray<URiveFile*> Files;
  for (URiveFile* RiveFile : CBContext->LoadSelectedObjects<URiveFile>())
  {
    if (FRiveViewModelMigration::HasLegacyClasses(RiveFile))
    {
      Files.Add(RiveFile);
    }
  }
  if (Files.IsEmpty())
  {
    FMessageDialog::Open(
        EAppMsgType::Ok,
        LOCTEXT(
            "RiveFile_NothingToConvert",
            "None of the selected files have view model Blueprints to "
            "convert."));
    return;
  }

  FRiveViewModelMigrationPlan Plan = FRiveViewModelMigration::MakePlan(Files);
  FRiveViewModelMigration::FOptions Options;
  if (!SRiveViewModelMigrationDialog::Show(Plan, Options))
  {
    return;
  }

  FString Error;
  if (!FRiveViewModelMigration::Run(Plan, Options, Error))
  {
    UE_LOG(
        LogRiveEditor,
        Error,
        TEXT("View model conversion did not finish: %s"),
        *Error);
    FMessageDialog::Open(
        EAppMsgType::Ok,
        FText::Format(
            LOCTEXT(
                "RiveFile_ConvertFailed",
                "View model conversion did not finish: {0}"),
            FText::FromString(Error)));
    return;
  }
  FNotificationInfo Info(FText::Format(
      LOCTEXT(
          "RiveFile_Converted",
          "Converted the view models of {0} file(s) to schemas. {1} trigger "
          "call(s) need fixing by hand; see the Output Log."),
      Plan.Files.Num(),
      Plan.TriggerCalls.Num()));
  Info.ExpireDuration = 8.f;
  FSlateNotificationManager::Get().AddNotification(Info)->SetCompletionState(
      SNotificationItem::CS_Success);
}

static FDelayedAutoRegisterHelper DelayedAutoRegister(
    EDelayedRegisterRunPhase::EndOfEngineInit,
    [] {
      UToolMenus::RegisterStartupCallback(
          FSimpleMulticastDelegate::FDelegate::CreateLambda([]() {
            FToolMenuOwnerScoped OwnerScoped(UE_MODULE_NAME);
            UToolMenu*
                Menu = UE::ContentBrowser::ExtendToolMenu_AssetContextMenu(
                    URiveFile::StaticClass());

            FToolMenuSection& Section = Menu->FindOrAddSection(
                "GetAssetActions");
            Section.AddDynamicEntry(
                NAME_None,
                FNewToolMenuSectionDelegate::CreateLambda(
                    [](FToolMenuSection& InSection) {
                      if (const UContentBrowserAssetContextMenuContext*
                              Context = UContentBrowserAssetContextMenuContext::
                                  FindContextWithAssets(InSection))
                      {
                        {
                          const TAttribute<FText> Label = LOCTEXT(
                              "RiveFile_CreateWidget",
                              "Create Rive Widget");
                          const TAttribute<FText> ToolTip = LOCTEXT(
                              "RiveFile_CreateWidgetTooltip",
                              "Creates a new Rive Widget "
                              "asset using this file.");
                          const FSlateIcon Icon = FSlateIcon(
                              FAppStyle::GetAppStyleSetName(),
                              "ClassIcon.WidgetBlueprint");
                          const FToolMenuExecuteAction
                              UIAction = FToolMenuExecuteAction::CreateStatic(
                                  &ExecuteCreateWidget);
                          InSection.AddMenuEntry(
                              "RiveFile_CreateWidget",
                              Label,
                              ToolTip,
                              Icon,
                              UIAction);
                        }

                        {
                          const TAttribute<FText> Label = LOCTEXT(
                              "RiveFile_CreateRenderTarget",
                              "Create Rive Render Target");
                          const TAttribute<FText> ToolTip = LOCTEXT(
                              "RiveFile_CreateWidgetTooltip",
                              "Creates a new Rive Render "
                              "Target using this file.");
                          const FSlateIcon Icon = FSlateIcon(
                              FAppStyle::GetAppStyleSetName(),
                              "ClassIcon.Texture2D");
                          const FToolMenuExecuteAction
                              UIAction = FToolMenuExecuteAction::CreateStatic(
                                  &ExecuteCreateRenderTarget);
                          InSection.AddMenuEntry(
                              "RiveFile_CreateRenderTarget",
                              Label,
                              ToolTip,
                              Icon,
                              UIAction);
                        }

                        {
                          const TAttribute<FText> Label = LOCTEXT(
                              "RiveFile_ConvertViewModels",
                              "Convert View Models to Schemas");
                          const TAttribute<FText> ToolTip = LOCTEXT(
                              "RiveFile_ConvertViewModelsTooltip",
                              "Replaces the file's generated view model "
                              "Blueprints with view model schemas, and "
                              "shows what will change first.");
                          const FSlateIcon Icon = FSlateIcon(
                              FAppStyle::GetAppStyleSetName(),
                              "ClassIcon.Blueprint");
                          const FToolMenuExecuteAction
                              UIAction = FToolMenuExecuteAction::CreateStatic(
                                  &ExecuteConvertViewModels);
                          InSection.AddMenuEntry(
                              "RiveFile_ConvertViewModels",
                              Label,
                              ToolTip,
                              Icon,
                              UIAction);
                        }

                        if (HasConvertedLegacyAssets(Context))
                        {
                          const TAttribute<FText> Label = LOCTEXT(
                              "RiveFile_CleanLegacyClasses",
                              "Clean Legacy Classes");
                          const TAttribute<FText> ToolTip = LOCTEXT(
                              "RiveFile_CleanLegacyClassesTooltip",
                              "Deletes the legacy view model Blueprints "
                              "this file was converted from.");
                          const FSlateIcon Icon = FSlateIcon(
                              FAppStyle::GetAppStyleSetName(),
                              "ClassIcon.Default");
                          const FToolMenuExecuteAction
                              UIAction = FToolMenuExecuteAction::CreateStatic(
                                  &ExecuteCleanLegacyClasses);
                          InSection.AddMenuEntry(
                              "RiveFile_CleanLegacyClasses",
                              Label,
                              ToolTip,
                              Icon,
                              UIAction);
                        }
                      }
                    }));
          }));
    });
} // namespace MenuExtension_RiveFile

FText UAssetDefinition_RiveFile::GetAssetDisplayName() const
{
  return LOCTEXT("AssetTypeActions_RiveFile", "Rive File");
}

FLinearColor UAssetDefinition_RiveFile::GetAssetColor() const
{
  return FLinearColor::Red;
}

TSoftClassPtr<> UAssetDefinition_RiveFile::GetAssetClass() const
{
  return URiveFile::StaticClass();
}

TConstArrayView<FAssetCategoryPath> UAssetDefinition_RiveFile::
    GetAssetCategories() const
{
  static const FAssetCategoryPath Categories[] = {EAssetCategoryPaths::Misc};

  return Categories;
}

EAssetCommandResult UAssetDefinition_RiveFile::OpenAssets(
    const FAssetOpenArgs& OpenArgs) const
{
  for (URiveFile* RiveFile : OpenArgs.LoadObjects<URiveFile>())
  {
    const TSharedRef<FRiveFileEditor>
        EditorToolkit = MakeShared<FRiveFileEditor>();
    EditorToolkit->Initialize(
        RiveFile,
        OpenArgs.GetToolkitMode(),
        OpenArgs.ToolkitHost);
  }

  return EAssetCommandResult::Handled;
}

EAssetCommandResult UAssetDefinition_RiveFile::GetSourceFiles(
    const FAssetSourceFilesArgs& InArgs,
    TFunctionRef<bool(const FAssetSourceFilesResult& InSourceFile)>
        SourceFileFunc) const
{
  for (URiveFile* RiveFile : InArgs.LoadObjects<URiveFile>())
  {
    FAssetSourceFilesResult ImportInfoResult;
    ImportInfoResult.FilePath = RiveFile->AssetImportData->GetFirstFilename();
    if (SourceFileFunc(ImportInfoResult))
    {
      return EAssetCommandResult::Handled;
    }
  }
  return EAssetCommandResult::Unhandled;
}

#undef LOCTEXT_NAMESPACE
