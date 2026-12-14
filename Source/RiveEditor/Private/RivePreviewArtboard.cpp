// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RivePreviewArtboard.h"

#include "IRiveRendererModule.h"
#include "Rive/RiveFile.h"
#include "RiveRenderer.h"

URivePreviewArtboard* URivePreviewArtboard::Create(
    URiveFile* RiveFile,
    const FArtboardDefinition& Definition,
    const FString& StateMachineName,
    bool bAutoBindViewModel)
{
  FRiveRenderer* Renderer = IRiveRendererModule::Get().GetRenderer();
  if (!IsValid(RiveFile) || Renderer == nullptr)
  {
    return nullptr;
  }

  // Same as URiveFile::CreateArtboardNamed: make sure the file has finished
  // loading before an artboard is created from it.
  RiveFile->ConditionalPostLoad();

  URivePreviewArtboard* Artboard = NewObject<URivePreviewArtboard>(
      RiveFile,
      MakeUniqueObjectName(
          RiveFile,
          URivePreviewArtboard::StaticClass(),
          TEXT("URivePreviewArtboard")));
  Artboard->Initialize(
      RiveFile,
      Definition,
      StateMachineName,
      bAutoBindViewModel,
      Renderer->GetCommandBuilder());
  return Artboard;
}
