// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "IDetailCustomization.h"

/**
 * The Rive file asset's Details panel: its artboards, view models and enums
 * as read from the .riv, read-only. The asset editor refreshes it when the
 * file reports its data is ready.
 */
class RIVEEDITOR_API FRiveFileDetailCustomization : public IDetailCustomization
{
public:
  static TSharedRef<IDetailCustomization> MakeInstance();
  virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;
};
