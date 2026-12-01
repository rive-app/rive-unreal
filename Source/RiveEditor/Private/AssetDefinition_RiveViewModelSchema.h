// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "AssetDefinitionDefault.h"
#include "AssetDefinition_RiveViewModelSchema.generated.h"

UCLASS()
class RIVEEDITOR_API UAssetDefinition_RiveViewModelSchema
    : public UAssetDefinitionDefault
{
  GENERATED_BODY()

protected:
  virtual FText GetAssetDisplayName() const override;

  virtual FLinearColor GetAssetColor() const override;

  virtual TSoftClassPtr<UObject> GetAssetClass() const override;

  virtual TConstArrayView<FAssetCategoryPath> GetAssetCategories()
      const override;
};
