// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "RiveTypes.h"
#include "Styling/SlateStyle.h"

/**
 * The Rive editor's own Slate brushes, loaded from SVGs in the plugin's
 * Content/Editor/Slate folder. Registered while the RiveEditor module is
 * loaded.
 */
class FRiveEditorStyle
{
public:
  static void Initialize();
  static void Shutdown();

  static const ISlateStyle& Get();
  static FName GetStyleSetName();

  /** The brush name for a fit type's icon, such as "Rive.Fit.Cover". */
  static FName GetFitIconName(ERiveFitType Fit);

private:
  static TSharedPtr<FSlateStyleSet> StyleSet;
};
