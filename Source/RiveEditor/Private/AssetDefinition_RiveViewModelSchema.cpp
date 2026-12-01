// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "AssetDefinition_RiveViewModelSchema.h"

#include "Rive/RiveViewModelSchema.h"

#define LOCTEXT_NAMESPACE "UAssetDefinition_RiveViewModelSchema"

FText UAssetDefinition_RiveViewModelSchema::GetAssetDisplayName() const
{
  return LOCTEXT("AssetTypeActions_RiveViewModelSchema", "Rive View Model");
}

FLinearColor UAssetDefinition_RiveViewModelSchema::GetAssetColor() const
{
  return FLinearColor(1.f, 0.3f, 0.3f);
}

TSoftClassPtr<UObject> UAssetDefinition_RiveViewModelSchema::GetAssetClass()
    const
{
  return URiveViewModelSchema::StaticClass();
}

TConstArrayView<FAssetCategoryPath> UAssetDefinition_RiveViewModelSchema::
    GetAssetCategories() const
{
  static const FAssetCategoryPath Categories[] = {EAssetCategoryPaths::Misc};
  return Categories;
}

#undef LOCTEXT_NAMESPACE
