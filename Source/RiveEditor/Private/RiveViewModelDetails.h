// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "IDetailCustomization.h"

class FRiveFileEditor;
class URiveViewModel;

namespace RiveViewModelDetailsPrivate
{
// The object an image, font or artboard property holds, found by Rive name.
// Declared here so tests can reach it.
RIVEEDITOR_API UObject* GetObjectValue(
    TWeakObjectPtr<URiveViewModel> WeakViewModel,
    const FString& Name);
} // namespace RiveViewModelDetailsPrivate

/**
 * Rows for the asset editor's View Model tab. The tab's details view shows
 * the preview's bound URiveViewModel; this replaces its generated properties
 * with a Binding category (view model, preview instance) and one row per
 * view model property, with a type pill and the current value.
 */
class FRiveViewModelDetails : public IDetailCustomization
{
public:
  static TSharedRef<IDetailCustomization> MakeInstance(
      TWeakPtr<FRiveFileEditor> InEditor);

  virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;

private:
  explicit FRiveViewModelDetails(TWeakPtr<FRiveFileEditor> InEditor)
      : Editor(MoveTemp(InEditor))
  {}

  TWeakPtr<FRiveFileEditor> Editor;
};
