// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveFileLink.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Rive/RiveFile.h"
#include "UObject/MetaData.h"
#include "UObject/Package.h"

#define LOCTEXT_NAMESPACE "RiveFileLink"

namespace RiveFileLinkPrivate
{
const TCHAR* MetaDataKey = TEXT("RiveFileLink");
const TCHAR* EditorBase = TEXT("https://editor.rive.app");
// How many folders above the source file to look for rive.yaml: a CLI
// project builds to build/<name>.riv, so one is usually enough.
constexpr int32 YamlSearchDepth = 3;

bool IsDigits(const FString& Text)
{
  if (Text.IsEmpty())
  {
    return false;
  }
  for (TCHAR C : Text)
  {
    if (!FChar::IsDigit(C))
    {
      return false;
    }
  }
  return true;
}

// The editor's url slug, as `rive open` makes it: lowercase letters and
// digits, anything else one '-'. The editor's router reads only the id.
FString Slug(const FString& Name)
{
  FString Result;
  for (TCHAR C : Name)
  {
    if (C < 0x80 && FChar::IsAlnum(C))
    {
      Result.AppendChar(FChar::ToLower(C));
    }
    else if (!Result.IsEmpty() && !Result.EndsWith(TEXT("-")))
    {
      Result.AppendChar(TEXT('-'));
    }
  }
  while (Result.EndsWith(TEXT("-")))
  {
    Result.LeftChopInline(1);
  }
  return Result.IsEmpty() ? FString(TEXT("file")) : Result;
}

// An https link to rive.app or one of its subdomains, read the way a browser
// reads it: the host ends at the first '/', '?' or '#', and a backslash
// counts as '/'. Only plain host names are accepted, so user info, ports and
// backslashes are refused rather than parsed.
bool IsRiveLink(const FString& Text)
{
  const FString Scheme = TEXT("https://");
  if (!Text.StartsWith(Scheme) || Text.Contains(TEXT("\\")))
  {
    return false;
  }
  FString Host;
  bool bHasPath = false;
  for (int32 Index = Scheme.Len(); Index < Text.Len(); ++Index)
  {
    const TCHAR C = Text[Index];
    if (C == TEXT('/') || C == TEXT('?') || C == TEXT('#'))
    {
      bHasPath = C == TEXT('/');
      break;
    }
    if (!(C < 0x80 && (FChar::IsAlnum(C) || C == TEXT('-') || C == TEXT('.'))))
    {
      return false;
    }
    Host.AppendChar(FChar::ToLower(C));
  }
  return bHasPath &&
         (Host == TEXT("rive.app") || Host.EndsWith(TEXT(".rive.app")));
}

// A YAML line without its comment: a '#' at the start or after whitespace
// starts one. Quoted strings aren't read, which the keys needed here never
// use.
FString StripYamlComment(const FString& Line)
{
  for (int32 Index = 0; Index < Line.Len(); ++Index)
  {
    if (Line[Index] == TEXT('#') &&
        (Index == 0 || FChar::IsWhitespace(Line[Index - 1])))
    {
      return Line.Left(Index).TrimEnd();
    }
  }
  return Line.TrimEnd();
}
} // namespace RiveFileLinkPrivate

FString RiveFileLink::Get(const URiveFile* RiveFile)
{
#if WITH_METADATA
  if (RiveFile)
  {
    // Checked again here, as the metadata can be edited outside this editor.
    FString Link = RiveFile->GetPackage()->GetMetaData().GetValue(
        RiveFile,
        RiveFileLinkPrivate::MetaDataKey);
    return RiveFileLinkPrivate::IsRiveLink(Link) ? Link : FString();
  }
#endif
  return FString();
}

void RiveFileLink::Set(URiveFile* RiveFile, const FString& Link)
{
#if WITH_METADATA
  if (!RiveFile || Get(RiveFile) == Link)
  {
    return;
  }
  FMetaData& MetaData = RiveFile->GetPackage()->GetMetaData();
  if (Link.IsEmpty())
  {
    MetaData.RemoveValue(RiveFile, RiveFileLinkPrivate::MetaDataKey);
  }
  else
  {
    MetaData.SetValue(RiveFile, RiveFileLinkPrivate::MetaDataKey, *Link);
  }
  RiveFile->MarkPackageDirty();
#endif
}

bool RiveFileLink::Parse(
    const FString& Input,
    const FString& AssetName,
    FString& OutLink,
    FText& OutError)
{
  using namespace RiveFileLinkPrivate;
  const FString Text = Input.TrimStartAndEnd();
  if (IsDigits(Text))
  {
    OutLink = FString::Printf(
        TEXT("%s/file/%s/%s"),
        EditorBase,
        *Slug(AssetName),
        *Text);
    return true;
  }
  // An editor link: https://<editor host>/file/<name>/<id>.
  if (IsRiveLink(Text) && !GetFileId(Text).IsEmpty())
  {
    OutLink = Text;
    return true;
  }
  OutError = LOCTEXT(
      "BadLink",
      "Paste a file id (as `rive ls` lists) or a link from the Rive editor's "
      "address bar.");
  return false;
}

FString RiveFileLink::GetFileId(const FString& Link)
{
  // The id is the segment after the name in .../file/<name>/<id>.
  int32 FileAt = Link.Find(TEXT("/file/"));
  if (FileAt == INDEX_NONE)
  {
    return FString();
  }
  TArray<FString> Segments;
  Link.Mid(FileAt + 6).ParseIntoArray(Segments, TEXT("/"));
  if (Segments.Num() < 2)
  {
    return FString();
  }
  FString Id = Segments[1];
  int32 End = INDEX_NONE;
  if (Id.FindChar(TEXT('?'), End) || Id.FindChar(TEXT('#'), End))
  {
    Id.LeftInline(End);
  }
  return RiveFileLinkPrivate::IsDigits(Id) ? Id : FString();
}

FString RiveFileLink::FindPushFileId(const FString& SourceFile)
{
  if (SourceFile.IsEmpty())
  {
    return FString();
  }
  FString Folder = FPaths::GetPath(SourceFile);
  for (int32 Depth = 0;
       Depth <= RiveFileLinkPrivate::YamlSearchDepth && !Folder.IsEmpty();
       ++Depth)
  {
    TArray<FString> Lines;
    if (FFileHelper::LoadFileToStringArray(
            Lines,
            *FPaths::Combine(Folder, TEXT("rive.yaml"))))
    {
      // A small reader for the one key needed: fileId inside the top-level
      // push block.
      bool bInPush = false;
      for (const FString& RawLine : Lines)
      {
        // Blank and comment-only lines neither start nor end a block.
        const FString Line = RiveFileLinkPrivate::StripYamlComment(RawLine);
        if (Line.TrimStart().IsEmpty())
        {
          continue;
        }
        const bool bTopLevel = !FChar::IsWhitespace(Line[0]);
        if (bTopLevel)
        {
          bInPush = Line.TrimEnd() == TEXT("push:");
          continue;
        }
        FString Key, Value;
        if (bInPush && Line.TrimStart().Split(TEXT(":"), &Key, &Value) &&
            Key == TEXT("fileId"))
        {
          Value = Value.TrimStartAndEnd();
          return RiveFileLinkPrivate::IsDigits(Value) ? Value : FString();
        }
      }
      // The nearest rive.yaml is the project's, with or without a fileId.
      return FString();
    }
    const FString Parent = FPaths::GetPath(Folder);
    if (Parent == Folder)
    {
      break;
    }
    Folder = Parent;
  }
  return FString();
}

#undef LOCTEXT_NAMESPACE
