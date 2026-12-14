// Copyright 2024-2026 Rive, Inc. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Rive/RiveDescriptor.h"
#include "RiveTypes.h"

class SRiveLeafWidget;
class SWidget;
class URiveArtboard;

/** How the viewport shows a zoomed preview. */
enum class ERivePreviewZoomMode : uint8
{
  /** Rive draws again at the zoomed size, so vectors stay sharp. */
  Rerender,
  /** The widget's own rendered pixels, enlarged with nearest filtering. */
  MagnifyPixels,
};

/**
 * How the asset editor's viewport displays the preview: the widget size, and
 * the Fit and Alignment a UMG Rive Widget would set on its descriptor. Lasts
 * for the editor session and is never saved.
 */
struct FRivePreviewDisplay
{
  /** The preview widget's size; zero fills the viewport. */
  FIntPoint WidgetSize = FIntPoint::ZeroValue;
  ERiveFitType Fit = ERiveFitType::Contain;
  ERiveAlignment Alignment = ERiveAlignment::Center;
  /** A view option, so Reset leaves it alone. */
  bool bShowWidgetBounds = true;
  /** Rendered pixels per widget pixel; zero fits the widget to the
   * viewport. */
  float Zoom = 0.f;
  /** How far the zoomed widget is dragged from the centre, in Slate units. */
  FVector2f Pan = FVector2f::ZeroVector;
  /** A view option, so Reset leaves it alone. */
  ERivePreviewZoomMode ZoomMode = ERivePreviewZoomMode::Rerender;
  /** The artboard Magnify Pixels last applied a size to, and that size; zero
   * when not sized for Layout. Kept here because any display change rebuilds
   * the viewport's widgets. */
  TWeakObjectPtr<URiveArtboard> MagnifiedArtboard;
  FIntPoint MagnifiedLayoutSize = FIntPoint::ZeroValue;

  /** True while the viewport shows the widget's pixels enlarged: Magnify
   * Pixels at a zoom level. Fit to Viewport always re-renders. */
  bool IsMagnifying() const
  {
    return ZoomMode == ERivePreviewZoomMode::MagnifyPixels && Zoom > 0.f;
  }

  /** The descriptor the viewport's leaf widget draws with. */
  FRiveDescriptor MakeDescriptor() const;
  /** True while size, Fit, Alignment and zoom are as the editor draws by
   * default. */
  bool IsDefault() const;
  void Reset();
};

/** The pills along the top left of the viewport: viewport options, widget
 * size, Fit and Alignment. Each opens a menu; OnChanged runs after any
 * choice. */
TSharedRef<SWidget> MakePreviewDisplayPills(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged);

/** The zoom pill for the top right of the viewport: Fit to Viewport, 100% to
 * 800%, and the zoom mode. */
TSharedRef<SWidget> MakePreviewZoomPill(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged);

/** The preview widget laid out for the current widget size: filling the
 * viewport, or at the fixed size scaled down to fit it, with the dashed
 * widget bounds over it, zoomed and panned. The scale goes to the widget as
 * its view scale, so every fit scales with it. While magnifying, Artboard is
 * drawn at the widget's real size and enlarged instead. The mouse wheel zooms
 * and a drag pans. Leaves room at the top for the pills. */
TSharedRef<SWidget> MakePreviewFrame(
    TSharedRef<FRivePreviewDisplay> Display,
    TSharedRef<SRiveLeafWidget> PreviewWidget,
    TAttribute<URiveArtboard*> Artboard);
