// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveEditorStyle.h"

#include "Interfaces/IPluginManager.h"
#include "Styling/SlateStyleMacros.h"
#include "Styling/SlateStyleRegistry.h"

#define RootToContentDir Style->RootToContentDir

TSharedPtr<FSlateStyleSet> FRiveEditorStyle::StyleSet;

namespace RiveEditorStylePrivate
{
// Each fit type's brush name and the SVG it loads (Icons/Fit_<File>.svg).
struct FFitIcon
{
  ERiveFitType Fit;
  const TCHAR* Name;
};

const FFitIcon FitIcons[] = {
    {ERiveFitType::Fill, TEXT("Fill")},
    {ERiveFitType::Contain, TEXT("Contain")},
    {ERiveFitType::Cover, TEXT("Cover")},
    {ERiveFitType::FitWidth, TEXT("FitWidth")},
    {ERiveFitType::FitHeight, TEXT("FitHeight")},
    {ERiveFitType::None, TEXT("None")},
    {ERiveFitType::ScaleDown, TEXT("ScaleDown")},
    {ERiveFitType::Layout, TEXT("Layout")},
};
} // namespace RiveEditorStylePrivate

void FRiveEditorStyle::Initialize()
{
  if (StyleSet)
  {
    return;
  }
  TSharedRef<FSlateStyleSet> Style = MakeShared<FSlateStyleSet>(
      GetStyleSetName());
  const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(
      TEXT("Rive"));
  if (Plugin)
  {
    Style->SetContentRoot(
        Plugin->GetContentDir() / TEXT("Editor") / TEXT("Slate"));
  }
  const FVector2D Icon16(16.f, 16.f);
  for (const RiveEditorStylePrivate::FFitIcon& Icon :
       RiveEditorStylePrivate::FitIcons)
  {
    Style->Set(
        GetFitIconName(Icon.Fit),
        new IMAGE_BRUSH_SVG(
            FString::Printf(TEXT("Icons/Fit_%s"), Icon.Name),
            Icon16));
  }
  FSlateStyleRegistry::RegisterSlateStyle(*Style);
  StyleSet = Style;
}

void FRiveEditorStyle::Shutdown()
{
  if (StyleSet)
  {
    FSlateStyleRegistry::UnRegisterSlateStyle(*StyleSet);
    StyleSet.Reset();
  }
}

const ISlateStyle& FRiveEditorStyle::Get() { return *StyleSet; }

FName FRiveEditorStyle::GetStyleSetName()
{
  static const FName Name(TEXT("RiveEditorStyle"));
  return Name;
}

FName FRiveEditorStyle::GetFitIconName(ERiveFitType Fit)
{
  for (const RiveEditorStylePrivate::FFitIcon& Icon :
       RiveEditorStylePrivate::FitIcons)
  {
    if (Icon.Fit == Fit)
    {
      return FName(*FString::Printf(TEXT("Rive.Fit.%s"), Icon.Name));
    }
  }
  return NAME_None;
}

#undef RootToContentDir
