// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"

class URiveFile;

/**
 * The link from a Rive file asset to the file in a Rive account that Edit in
 * Rive opens. An imported .riv doesn't know where it came from, so the user
 * sets it. It's saved in the asset's package metadata: editor-only, kept
 * across reimports, and with no change to URiveFile.
 */
namespace RiveFileLink
{
/** The saved editor link, or empty. */
FString Get(const URiveFile* RiveFile);
/** Saves the link, or removes it when empty, and marks the asset dirty. */
void Set(URiveFile* RiveFile, const FString& Link);

/** Reads a pasted file id or editor link into the link to save. Returns
 * false, with a reason, for anything else. */
bool Parse(
    const FString& Input,
    const FString& AssetName,
    FString& OutLink,
    FText& OutError);
/** The file id in a saved link, or empty. */
FString GetFileId(const FString& Link);

/** push.fileId from a rive.yaml in the source file's folder or the folders
 * above it, as a Rive CLI project has, or empty. */
FString FindPushFileId(const FString& SourceFile);
} // namespace RiveFileLink
