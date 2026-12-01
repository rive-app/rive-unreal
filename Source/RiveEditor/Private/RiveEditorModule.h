// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "IAssetTools.h"
#include "IRiveEditorModule.h"

class FRiveEditorModule final : public IRiveEditorModuleModule
{
  //~ BEGIN : IModuleInterface Interface

public:
  virtual void StartupModule() override;
  virtual void ShutdownModule() override;
  //~ END : IModuleInterface Interface

private:
  void RegisterAssetTypeActions(
      IAssetTools& AssetTools,
      TSharedRef<IAssetTypeActions> Action);

  void LoadAllViewModelSchemas();

  EAssetTypeCategories::Type RiveAssetCategory = EAssetTypeCategories::None;

  /** All created asset type actions.  Cached here so that we can unregister
   * them during shutdown.
   */
  TArray<TSharedPtr<IAssetTypeActions>> CreatedAssetTypeActions;
  TSharedPtr<SNotificationItem> RHINotification;
  FDelegateHandle OnBeginFrameHandle;
  FDelegateHandle OnAssetLoadedHandle;
  FDelegateHandle OnFilesLoadedHandle;
  FDelegateHandle OnAssetAddedHandle;
};
