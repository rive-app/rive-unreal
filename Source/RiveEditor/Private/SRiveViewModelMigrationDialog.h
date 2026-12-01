// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "RiveViewModelMigration.h"
#include "Widgets/SCompoundWidget.h"

class SWindow;

class SRiveViewModelMigrationDialog : public SCompoundWidget
{
public:
  SLATE_BEGIN_ARGS(SRiveViewModelMigrationDialog) {}
  SLATE_ARGUMENT(FRiveViewModelMigrationPlan*, Plan)
  SLATE_ARGUMENT(TWeakPtr<SWindow>, Window)
  SLATE_END_ARGS()

  void Construct(const FArguments& InArgs);

  // Shows the plan modally and applies the user's choices to it. Returns
  // false when the user cancels.
  static bool Show(
      FRiveViewModelMigrationPlan& Plan,
      FRiveViewModelMigration::FOptions& InOutOptions);

private:
  TSharedRef<SWidget> MakeSection(
      const FText& Title,
      const TArray<FString>& Lines,
      const FText& Empty = FText());
  TSharedRef<SWidget> MakeFileSection(int32 FileIndex);
  TSharedRef<SWidget> MakeNameRow(
      const FText& Label,
      int32 FileIndex,
      int32 ItemIndex,
      bool bEnum);
  TSharedRef<SWidget> MakeFolderPicker(int32 FileIndex);
  void SetFolder(const FString& Folder, int32 FileIndex);
  void SetAssetName(
      const FText& Name,
      int32 FileIndex,
      int32 ItemIndex,
      bool bEnum);
  FText GetRedirectText() const;
  FReply Close(bool bConvert);

  FRiveViewModelMigrationPlan* Plan = nullptr;
  TWeakPtr<SWindow> Window;
  TArray<FString> Problems;
  bool bDeleteLegacyAssets = false;
  bool bConvert = false;
};
