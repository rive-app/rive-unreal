// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "RiveInternalTypes.h"

class SWidget;

/** The coloured pill the asset editor shows before a view model property's
 * name, like a variable's type in a Blueprint. Colours as in the asset editor
 * design notes; the tooltip names the type. */
FLinearColor GetRiveTypeColor(ERiveDataType Type);
FText GetRiveTypeName(ERiveDataType Type);
TSharedRef<SWidget> MakeRiveTypePill(ERiveDataType Type);
