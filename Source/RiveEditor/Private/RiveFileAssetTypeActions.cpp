// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveFileAssetTypeActions.h"

#include "Containers/Ticker.h"
#include "RiveFileEditor.h"
#include "Rive/RiveFile.h"

#define LOCTEXT_NAMESPACE "AssetTypeActions"

FRiveFileAssetTypeActions::FRiveFileAssetTypeActions(
    EAssetTypeCategories::Type InAssetCategory)
    : AssetCategory(InAssetCategory)
{}

FText FRiveFileAssetTypeActions::GetName() const
{
  return LOCTEXT("FRiveFileAssetTypeActionsName", "Rive File");
}

FColor FRiveFileAssetTypeActions::GetTypeColor() const { return FColor::Red; }

UClass* FRiveFileAssetTypeActions::GetSupportedClass() const
{
  return URiveFile::StaticClass();
}

FText FRiveFileAssetTypeActions::GetAssetDescription(
    const FAssetData& AssetData) const
{
  return FAssetTypeActions_Base::GetAssetDescription(AssetData);
}

bool FRiveFileAssetTypeActions::IsImportedAsset() const { return true; }

void FRiveFileAssetTypeActions::OpenAssetEditor(
    const TArray<UObject*>& InObjects,
    TSharedPtr<IToolkitHost> EditWithinLevelEditor)
{
  for (UObject* Obj : InObjects)
  {
    if (URiveFile* RiveFile = Cast<URiveFile>(Obj))
    {
      auto Lamda = [EditWithinLevelEditor](TObjectPtr<URiveFile> RiveFile) {
        const TSharedRef<FRiveFileEditor>
            EditorToolkit = MakeShared<FRiveFileEditor>();
        EditorToolkit->Initialize(
            RiveFile,
            EToolkitMode::Standalone,
            EditWithinLevelEditor);
      };

      if (RiveFile->GetHasData())
      {
        Lamda(RiveFile);
      }
      else
      {
        // TODO: Rework with the binding refactor. Waits a tick for the view
        // model classes, as FRiveFileEditor::OnRiveFileDataReady does.
        RiveFile->OnDataReady.AddLambda(
            [Lamda](TObjectPtr<URiveFile> ReadyFile) {
              TWeakObjectPtr<URiveFile> WeakFile(ReadyFile);
              FTSTicker::GetCoreTicker().AddTicker(
                  FTickerDelegate::CreateLambda([Lamda, WeakFile](float) {
                    if (URiveFile* File = WeakFile.Get())
                    {
                      Lamda(File);
                    }
                    return false;
                  }));
            });
      }
    }
  }
}

uint32 FRiveFileAssetTypeActions::GetCategories() { return AssetCategory; }

#undef LOCTEXT_NAMESPACE
