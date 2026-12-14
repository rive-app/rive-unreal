// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "Rive/RiveArtboard.h"

#include "RivePreviewArtboard.generated.h"

class URiveFile;
struct FArtboardDefinition;

/**
 * The artboard the Rive asset editor previews. It behaves like any other
 * artboard but can be paused, which stops it ticking so its state machine
 * stops advancing. Editor-only; nothing outside the asset editor uses it.
 */
UCLASS(Transient)
class URivePreviewArtboard : public URiveArtboard
{
  GENERATED_BODY()

public:
  /** Creates and initializes a preview artboard, the same way
   * URiveFile::CreateArtboardNamed creates a plain one. */
  static URivePreviewArtboard* Create(
      URiveFile* RiveFile,
      const FArtboardDefinition& Definition,
      const FString& StateMachineName,
      bool bAutoBindViewModel);

  virtual bool IsTickable() const override { return !bPaused; }

  void SetPaused(bool bInPaused) { bPaused = bInPaused; }
  bool IsPaused() const { return bPaused; }

private:
  bool bPaused = false;
};
