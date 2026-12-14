// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RivePreviewDisplay.h"

#include "RiveEditorStyle.h"

#include "Brushes/SlateRoundedBoxBrush.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "IRiveRendererModule.h"
#include "RHI.h"
#include "Rive/RiveArtboard.h"
#include "RiveCommandBuilder.h"
#include "RiveRenderTarget.h"
#include "RiveRenderer.h"
#include "Slate/SRiveLeafWidget.h"
#include "UObject/StrongObjectPtr.h"
#include "Styling/AppStyle.h"
#include "Styling/StyleColors.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "RivePreviewDisplay"

FRiveDescriptor FRivePreviewDisplay::MakeDescriptor() const
{
  FRiveDescriptor Descriptor;
  Descriptor.FitType = Fit;
  Descriptor.Alignment = Alignment;
  return Descriptor;
}

bool FRivePreviewDisplay::IsDefault() const
{
  const FRivePreviewDisplay Default;
  return WidgetSize == Default.WidgetSize && Fit == Default.Fit &&
         Alignment == Default.Alignment && Zoom == Default.Zoom;
}

void FRivePreviewDisplay::Reset()
{
  const bool bKeepBounds = bShowWidgetBounds;
  const ERivePreviewZoomMode KeepZoomMode = ZoomMode;
  *this = FRivePreviewDisplay();
  bShowWidgetBounds = bKeepBounds;
  ZoomMode = KeepZoomMode;
}

namespace RivePreviewDisplayPrivate
{
// The zoom levels the pill and mouse wheel step through, as rendered pixels
// per widget pixel.
const float ZoomLevels[] = {1.f, 2.f, 4.f, 8.f};

// The pixel grid shows from this zoom up.
const float PixelGridZoom = 4.f;

FText GetZoomLabel(float Zoom)
{
  return Zoom <= 0.f ? LOCTEXT("ZoomFit", "Fit")
                     : FText::Format(
                           LOCTEXT("ZoomPercent", "{0}%"),
                           FText::AsNumber(FMath::RoundToInt(Zoom * 100.f)));
}

FText GetZoomPillLabel(const FRivePreviewDisplay& Display)
{
  return Display.IsMagnifying()
             ? FText::Format(
                   LOCTEXT("ZoomPixels", "{0} \u00B7 Pixels"),
                   GetZoomLabel(Display.Zoom))
             : GetZoomLabel(Display.Zoom);
}

// Magnify Pixels: Rive draws the artboard into a texture at the widget's
// real size, and the texture is drawn at the zoomed size with nearest
// filtering, so each rendered pixel shows as a square. From 400% a grid
// outlines the pixels.
class SMagnifiedPreview : public SLeafWidget
{
public:
  SLATE_BEGIN_ARGS(SMagnifiedPreview) {}
  SLATE_ATTRIBUTE(URiveArtboard*, Artboard)
  SLATE_END_ARGS()

  void Construct(
      const FArguments& InArgs,
      TSharedRef<FRivePreviewDisplay> InDisplay)
  {
    Display = InDisplay;
    Artboard = InArgs._Artboard;
  }

  virtual void Tick(const FGeometry& Geometry, const double, const float)
      override
  {
    URiveArtboard* Source = Artboard.Get();
    const FIntPoint Size = GetTextureSize(Geometry);
    if (!IsValid(Source) || Size.X <= 0 || Size.Y <= 0)
    {
      return;
    }
    if (!Texture || Texture->SizeX != Size.X || Texture->SizeY != Size.Y)
    {
      CreateTexture(Size);
    }
    ApplyLayoutSize(Source, Size);
    IRiveRendererModule::GetCommandBuilder().DrawArtboard(
        RenderTarget,
        {Source->GetNativeArtboardHandle(),
         FBox2f(FVector2f::ZeroVector, FVector2f(Size)),
         Display->Alignment,
         Display->Fit,
         1.f});
  }

  virtual int32 OnPaint(
      const FPaintArgs& Args,
      const FGeometry& Geometry,
      const FSlateRect& CullingRect,
      FSlateWindowElementList& OutDrawElements,
      int32 LayerId,
      const FWidgetStyle& Style,
      bool bParentEnabled) const override
  {
    if (!Texture)
    {
      return LayerId;
    }
    // Rive draws premultiplied alpha, already gamma encoded.
    const FVector2f Origin = GetPixelOrigin(Geometry);
    const FVector2f DrawSize = FVector2f(Texture->SizeX, Texture->SizeY) *
                               Display->Zoom;
    FSlateDrawElement::MakeBox(
        OutDrawElements,
        LayerId,
        MakePixelPaintGeometry(Geometry, Origin, DrawSize),
        &Brush,
        ESlateDrawEffect::PreMultipliedAlpha | ESlateDrawEffect::NoGamma);
    if (Display->Zoom >= PixelGridZoom)
    {
      PaintPixelGrid(
          Geometry,
          CullingRect,
          FSlateRect(Origin, Origin + DrawSize),
          OutDrawElements,
          LayerId + 1);
    }
    return LayerId + 1;
  }

  virtual FVector2D ComputeDesiredSize(float) const override
  {
    return FVector2D::ZeroVector;
  }

private:
  // The widget's real size in pixels: its zoomed size over the zoom.
  FIntPoint GetTextureSize(const FGeometry& Geometry) const
  {
    if (Display->Zoom <= 0.f)
    {
      return FIntPoint::ZeroValue;
    }
    const FVector2f Pixels = Geometry.GetLocalSize() *
                             Geometry.GetAccumulatedLayoutTransform()
                                 .GetScale() /
                             Display->Zoom;
    return FIntPoint(FMath::RoundToInt(Pixels.X), FMath::RoundToInt(Pixels.Y));
  }

  // Layout sizes the artboard to the texture. Drawing can't apply a new size to
  // a paused or settled artboard, so a change is resized and advanced here.
  void ApplyLayoutSize(URiveArtboard* Source, FIntPoint Size)
  {
    const FIntPoint LayoutSize = Display->Fit == ERiveFitType::Layout
                                     ? Size
                                     : FIntPoint::ZeroValue;
    if (Source == Display->MagnifiedArtboard.Get() &&
        LayoutSize == Display->MagnifiedLayoutSize)
    {
      return;
    }
    if (LayoutSize != FIntPoint::ZeroValue)
    {
      Source->SetNativeArtboardSizeWithScale(LayoutSize.X, LayoutSize.Y);
    }
    else if (Display->MagnifiedLayoutSize != FIntPoint::ZeroValue)
    {
      Source->ResetNativeArtboardSize();
    }
    Display->MagnifiedArtboard = Source;
    Display->MagnifiedLayoutSize = LayoutSize;
  }

  // Set up like URiveRenderTarget2D, but nearest filtered.
  void CreateTexture(FIntPoint Size)
  {
    Texture.Reset(NewObject<UTextureRenderTarget2D>());
    Texture->RenderTargetFormat = RTF_RGBA8;
    Texture->SRGB = false;
    Texture->bForceLinearGamma = true;
    Texture->bAutoGenerateMips = false;
    Texture->bCanCreateUAV = GRHISupportsPixelShaderUAVs;
    Texture->Filter = TF_Nearest;
    Texture->AddressX = TA_Clamp;
    Texture->AddressY = TA_Clamp;
    Texture->ClearColor = FLinearColor::Transparent;
    // RTF_RGBA8 alone resolves to BGRA; the Rive renderer expects RGBA.
    Texture->InitCustomFormat(Size.X, Size.Y, PF_R8G8B8A8, true);

    RenderTarget = IRiveRendererModule::Get().GetRenderer()->CreateRenderTarget(
        TEXT("RivePreviewMagnify"),
        Texture.Get());
    RenderTarget->SetClearRenderTarget(true);
    RenderTarget->Initialize();

    Brush.SetResourceObject(Texture.Get());
    Brush.ImageSize = FVector2D(Size);
  }

  // The texture's top left in window pixels, rounded to a whole pixel. Drawn
  // from there at exactly Zoom pixels per texel, nearest filtering gives
  // every texel the same square, and the grid lines fall on texel edges.
  static FVector2f GetPixelOrigin(const FGeometry& Geometry)
  {
    const FVector2f Origin = Geometry.LocalToAbsolute(FVector2f::ZeroVector);
    return FVector2f(
        FMath::RoundToFloat(Origin.X),
        FMath::RoundToFloat(Origin.Y));
  }

  // A paint geometry for a rectangle given in window pixels.
  static FPaintGeometry MakePixelPaintGeometry(
      const FGeometry& Geometry,
      FVector2f Position,
      FVector2f Size)
  {
    const float PixelScale = Geometry.GetAccumulatedLayoutTransform()
                                 .GetScale();
    return Geometry.ToPaintGeometry(
        FVector2D(Size / PixelScale),
        FSlateLayoutTransform(FVector2D(Geometry.AbsoluteToLocal(Position))));
  }

  // One-pixel lines on the texel edges, in window pixels, only where visible.
  void PaintPixelGrid(
      const FGeometry& Geometry,
      const FSlateRect& CullingRect,
      const FSlateRect& ImageRect,
      FSlateWindowElementList& OutDrawElements,
      int32 LayerId) const
  {
    bool bOverlapping = false;
    const FSlateRect Visible = ImageRect.IntersectionWith(
        CullingRect,
        bOverlapping);
    if (!bOverlapping || Visible.IsEmpty())
    {
      return;
    }
    const float Cell = Display->Zoom;
    const FVector2f Origin = ImageRect.GetTopLeft();
    const FVector2f Min = Visible.GetTopLeft();
    const FVector2f Max = Visible.GetBottomRight();
    const FSlateBrush* White = FAppStyle::GetBrush("WhiteBrush");
    const FLinearColor Color(0.f, 0.f, 0.f, 0.3f);
    auto AddLine = [&](FVector2f Position, FVector2f Size) {
      FSlateDrawElement::MakeBox(
          OutDrawElements,
          LayerId,
          MakePixelPaintGeometry(Geometry, Position, Size),
          White,
          ESlateDrawEffect::None,
          Color);
    };
    for (int32 Column = FMath::CeilToInt((Min.X - Origin.X) / Cell);
         Origin.X + Column * Cell < Max.X;
         ++Column)
    {
      AddLine(
          FVector2f(Origin.X + Column * Cell, Min.Y),
          FVector2f(1.f, Max.Y - Min.Y));
    }
    for (int32 Row = FMath::CeilToInt((Min.Y - Origin.Y) / Cell);
         Origin.Y + Row * Cell < Max.Y;
         ++Row)
    {
      AddLine(
          FVector2f(Min.X, Origin.Y + Row * Cell),
          FVector2f(Max.X - Min.X, 1.f));
    }
  }

  TSharedPtr<FRivePreviewDisplay> Display;
  TAttribute<URiveArtboard*> Artboard;
  TStrongObjectPtr<UTextureRenderTarget2D> Texture;
  TSharedPtr<FRiveRenderTarget> RenderTarget;
  FSlateBrush Brush;
};

struct FSizeChoice
{
  /** The aspect ratio, which is what changes the picture. */
  FText Ratio;
  /** A reference size, for the fits that compare it with the artboard's own
   * size (None, Scale Down, Layout). */
  FIntPoint Size;
  /** What screens have this ratio, for the tooltip. */
  FText Hint;
};

struct FSizeGroup
{
  FText Heading;
  TArray<FSizeChoice> Choices;
};

// Aspect ratios, each with one reference size: a fixed size is scaled to fit
// the viewport, so sizes of one ratio look the same. Fill Viewport comes
// before them all.
TArray<FSizeGroup> GetSizeGroups()
{
  return {
      {LOCTEXT("SizeLandscape", "Landscape"),
       {{LOCTEXT("Ratio16x9", "16:9"),
         FIntPoint(1920, 1080),
         LOCTEXT("Hint16x9", "Most monitors and TVs")},
        {LOCTEXT("Ratio16x10", "16:10"),
         FIntPoint(1920, 1200),
         LOCTEXT("Hint16x10", "Many laptops")},
        {LOCTEXT("Ratio4x3", "4:3"),
         FIntPoint(1024, 768),
         LOCTEXT("Hint4x3", "Older displays, tablets held sideways")},
        {LOCTEXT("Ratio21x9", "21:9"),
         FIntPoint(2560, 1080),
         LOCTEXT("Hint21x9", "Ultrawide monitors")}}},
      {LOCTEXT("SizePortrait", "Portrait"),
       {{LOCTEXT("Ratio9x16", "9:16"),
         FIntPoint(1080, 1920),
         LOCTEXT("Hint9x16", "Older phones, vertical video")},
        {LOCTEXT("Ratio9x195", "9:19.5"),
         FIntPoint(1170, 2532),
         LOCTEXT("Hint9x195", "Modern iPhones")},
        {LOCTEXT("Ratio9x20", "9:20"),
         FIntPoint(1080, 2400),
         LOCTEXT("Hint9x20", "Many Android phones")},
        {LOCTEXT("Ratio3x4", "3:4"),
         FIntPoint(1536, 2048),
         LOCTEXT("Hint3x4", "Tablets")}}},
      {LOCTEXT("SizeSquare", "Square"),
       {{LOCTEXT("Ratio1x1", "1:1"),
         FIntPoint(1024, 1024),
         LOCTEXT("Hint1x1", "Icons, tiles, social posts")}}},
  };
}

FText FormatSize(FIntPoint Size)
{
  const FNumberFormattingOptions
      NoGrouping = FNumberFormattingOptions::DefaultNoGrouping();
  return FText::Format(
      LOCTEXT("SizeLabel", "{0} \u00D7 {1}"),
      FText::AsNumber(Size.X, &NoGrouping),
      FText::AsNumber(Size.Y, &NoGrouping));
}

// The pill shows the ratio alone: "Fill Viewport" or "16:9".
FText GetSizeLabel(FIntPoint Size)
{
  if (Size == FIntPoint::ZeroValue)
  {
    return LOCTEXT("FillViewport", "Fill Viewport");
  }
  for (const FSizeGroup& Group : GetSizeGroups())
  {
    for (const FSizeChoice& Choice : Group.Choices)
    {
      if (Choice.Size == Size)
      {
        return Choice.Ratio;
      }
    }
  }
  return FormatSize(Size);
}

// The widget's bounds as a dashed outline. Dash lengths are in screen
// pixels, so a widget scaled down to fit keeps the same dashes.
class SDashedBounds : public SLeafWidget
{
public:
  SLATE_BEGIN_ARGS(SDashedBounds) {}
  SLATE_END_ARGS()

  // Visibility comes from the frame: hit-test invisible, or collapsed.
  void Construct(const FArguments&) {}

  virtual int32 OnPaint(
      const FPaintArgs& Args,
      const FGeometry& Geometry,
      const FSlateRect& CullingRect,
      FSlateWindowElementList& OutDrawElements,
      int32 LayerId,
      const FWidgetStyle& Style,
      bool bParentEnabled) const override
  {
    const FVector2f Size = Geometry.GetLocalSize();
    TArray<FVector2f> Points = {
        FVector2f(0.5f, 0.5f),
        FVector2f(Size.X - 0.5f, 0.5f),
        FVector2f(Size.X - 0.5f, Size.Y - 0.5f),
        FVector2f(0.5f, Size.Y - 0.5f),
        FVector2f(0.5f, 0.5f),
    };
    FSlateDrawElement::MakeDashedLines(
        OutDrawElements,
        LayerId,
        Geometry.ToPaintGeometry(),
        MoveTemp(Points),
        ESlateDrawEffect::None,
        FLinearColor(1.f, 1.f, 1.f, 0.35f),
        1.f,
        4.f);
    return LayerId;
  }

  virtual FVector2D ComputeDesiredSize(float) const override
  {
    return FVector2D::ZeroVector;
  }
};

// Lays the preview out at its widget size in pixels: the viewport's own size
// for Fill Viewport, or the fixed size scaled down to fit. The scale it
// draws at goes to the leaf widget as its view scale.
class SPreviewViewport : public SCompoundWidget
{
public:
  SLATE_BEGIN_ARGS(SPreviewViewport) {}
  SLATE_DEFAULT_SLOT(FArguments, Content)
  SLATE_END_ARGS()

  void Construct(
      const FArguments& InArgs,
      TSharedRef<FRivePreviewDisplay> InDisplay,
      TSharedRef<SRiveLeafWidget> InLeaf)
  {
    Display = InDisplay;
    Leaf = InLeaf;
    // Zoomed in, the widget is far larger than the viewport; clipping here
    // keeps Rive drawing only the visible part.
    SetClipping(EWidgetClipping::ClipToBounds);
    ChildSlot[InArgs._Content.Widget];
  }

  virtual void OnArrangeChildren(
      const FGeometry& Geometry,
      FArrangedChildren& ArrangedChildren) const override
  {
    // The viewport or widget size may have changed since the pan was set, so
    // keep it inside the new limits.
    ClampPan(Geometry);
    const FLayout Layout = ComputeLayout(Geometry);
    if (Layout.Scale != AppliedScale)
    {
      AppliedScale = Layout.Scale;
      if (TSharedPtr<SRiveLeafWidget> Pinned = Leaf.Pin())
      {
        Pinned->SetViewScale(Layout.Scale);
      }
    }
    ArrangedChildren.AddWidget(
        Geometry.MakeChild(ChildSlot.GetWidget(), Layout.Offset, Layout.Size));
  }

  virtual FReply OnMouseWheel(
      const FGeometry& Geometry,
      const FPointerEvent& Event) override
  {
    const FLayout Layout = ComputeLayout(Geometry);
    if (Layout.Size.X <= 0.f || Layout.Size.Y <= 0.f)
    {
      return FReply::Handled();
    }
    const float Current = Layout.Scale;
    float Next = Display->Zoom;
    if (Event.GetWheelDelta() > 0.f)
    {
      for (float Level : ZoomLevels)
      {
        if (Level > Current + KINDA_SMALL_NUMBER)
        {
          Next = Level;
          break;
        }
      }
    }
    else
    {
      // Stepping below the fit goes back to Fit to Viewport.
      Next = 0.f;
      for (float Level : ZoomLevels)
      {
        if (Level < Current - KINDA_SMALL_NUMBER &&
            Level > Layout.FitScale + KINDA_SMALL_NUMBER)
        {
          Next = Level;
        }
      }
    }
    if (Next != Display->Zoom)
    {
      // Keep the point under the cursor where it is.
      const FVector2f Cursor = Geometry.AbsoluteToLocal(
          Event.GetScreenSpacePosition());
      const FVector2f Along = (Cursor - Layout.Offset) / Layout.Size;
      Display->Zoom = Next;
      const FLayout Zoomed = ComputeLayout(Geometry, /*bApplyPan=*/false);
      Display->Pan = Next <= 0.f ? FVector2f::ZeroVector
                                 : Cursor - Along * Zoomed.Size - Zoomed.Offset;
      ClampPan(Geometry);
    }
    return FReply::Handled();
  }

  virtual FReply OnMouseButtonDown(
      const FGeometry& Geometry,
      const FPointerEvent& Event) override
  {
    const FKey Button = Event.GetEffectingButton();
    if ((Button == EKeys::LeftMouseButton ||
         Button == EKeys::MiddleMouseButton) &&
        CanPan(Geometry))
    {
      bPanning = true;
      return FReply::Handled().CaptureMouse(SharedThis(this));
    }
    return FReply::Unhandled();
  }

  virtual FReply OnMouseButtonUp(
      const FGeometry& Geometry,
      const FPointerEvent& Event) override
  {
    if (bPanning)
    {
      bPanning = false;
      return FReply::Handled().ReleaseMouseCapture();
    }
    return FReply::Unhandled();
  }

  virtual FReply OnMouseMove(
      const FGeometry& Geometry,
      const FPointerEvent& Event) override
  {
    if (!bPanning)
    {
      return FReply::Unhandled();
    }
    Display->Pan += FVector2f(Event.GetCursorDelta()) /
                    Geometry.GetAccumulatedLayoutTransform().GetScale();
    ClampPan(Geometry);
    return FReply::Handled();
  }

  virtual void OnMouseCaptureLost(const FCaptureLostEvent&) override
  {
    bPanning = false;
  }

  virtual FCursorReply OnCursorQuery(
      const FGeometry& Geometry,
      const FPointerEvent&) const override
  {
    if (bPanning)
    {
      return FCursorReply::Cursor(EMouseCursor::GrabHandClosed);
    }
    return CanPan(Geometry) ? FCursorReply::Cursor(EMouseCursor::GrabHand)
                            : FCursorReply::Unhandled();
  }

private:
  struct FLayout
  {
    /** Rendered pixels per widget pixel, and what Fit to Viewport gives. */
    float Scale = 1.f;
    float FitScale = 1.f;
    FVector2f Offset = FVector2f::ZeroVector;
    FVector2f Size = FVector2f::ZeroVector;
  };

  // Sizes are in pixels, so 1920 x 1080 means that many rendered pixels at
  // 100%, whatever the editor's DPI scale.
  FLayout ComputeLayout(const FGeometry& Geometry, bool bApplyPan = true) const
  {
    FLayout Layout;
    const float PixelScale = Geometry.GetAccumulatedLayoutTransform()
                                 .GetScale();
    const FVector2f Available = Geometry.GetLocalSize();
    const FVector2f AvailablePx = Available * PixelScale;
    const bool bFixed = Display->WidgetSize != FIntPoint::ZeroValue;
    const FVector2f WidgetPx = bFixed ? FVector2f(Display->WidgetSize)
                                      : AvailablePx;
    if (bFixed && WidgetPx.X > 0.f && WidgetPx.Y > 0.f)
    {
      Layout.FitScale = FMath::Min(
          1.f,
          FMath::Min(AvailablePx.X / WidgetPx.X, AvailablePx.Y / WidgetPx.Y));
    }
    Layout.Scale = Display->Zoom > 0.f ? Display->Zoom : Layout.FitScale;
    Layout.Size = WidgetPx * Layout.Scale / PixelScale;
    Layout.Offset = (Available - Layout.Size) * 0.5f;
    if (bApplyPan)
    {
      Layout.Offset += Display->Pan;
    }
    // On whole window pixels, so the preview's edges stay crisp.
    const FVector2f Absolute = Geometry.LocalToAbsolute(Layout.Offset);
    Layout.Offset = Geometry.AbsoluteToLocal(FVector2f(
        FMath::RoundToFloat(Absolute.X),
        FMath::RoundToFloat(Absolute.Y)));
    return Layout;
  }

  bool CanPan(const FGeometry& Geometry) const
  {
    const FLayout Layout = ComputeLayout(Geometry);
    const FVector2f Available = Geometry.GetLocalSize();
    return Layout.Size.X > Available.X + 1.f ||
           Layout.Size.Y > Available.Y + 1.f;
  }

  // A widget smaller than the viewport stays centred on that axis; a larger
  // one can be dragged until its edge meets the viewport's.
  void ClampPan(const FGeometry& Geometry) const
  {
    const FLayout Layout = ComputeLayout(Geometry, /*bApplyPan=*/false);
    const FVector2f Slack = (Layout.Size - Geometry.GetLocalSize()) * 0.5f;
    Display->Pan.X = Slack.X > 0.f
                         ? FMath::Clamp(Display->Pan.X, -Slack.X, Slack.X)
                         : 0.f;
    Display->Pan.Y = Slack.Y > 0.f
                         ? FMath::Clamp(Display->Pan.Y, -Slack.Y, Slack.Y)
                         : 0.f;
  }

  TSharedPtr<FRivePreviewDisplay> Display;
  TWeakPtr<SRiveLeafWidget> Leaf;
  mutable float AppliedScale = -1.f;
  bool bPanning = false;
};

// Labels come from the enums' display names, the same text a Rive Widget
// descriptor's Fit Type and Alignment dropdowns show.
FText GetFitLabel(ERiveFitType Fit)
{
  return StaticEnum<ERiveFitType>()->GetDisplayNameTextByValue(
      static_cast<int64>(Fit));
}

FText GetAlignmentLabel(ERiveAlignment Alignment)
{
  return StaticEnum<ERiveAlignment>()->GetDisplayNameTextByValue(
      static_cast<int64>(Alignment));
}

// Every fit, in ERiveFitType's order.
TArray<ERiveFitType> GetFits()
{
  const UEnum* Enum = StaticEnum<ERiveFitType>();
  TArray<ERiveFitType> Fits;
  // NumEnums counts the _MAX entry UHT adds.
  for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
  {
    if (!Enum->HasMetaData(TEXT("Hidden"), Index))
    {
      Fits.Add(static_cast<ERiveFitType>(Enum->GetValueByIndex(Index)));
    }
  }
  return Fits;
}

// A small 3 x 3 grid with the anchor lit, for the Alignment pill's icon.
TSharedRef<SWidget> MakeAlignmentIcon(TFunction<ERiveAlignment()> GetAlignment)
{
  TSharedRef<SUniformGridPanel> Grid = SNew(SUniformGridPanel)
                                           .SlotPadding(FMargin(0.5f));
  for (int32 Index = 0; Index < 9; ++Index)
  {
    Grid->AddSlot(
        Index % 3,
        Index / 3)[SNew(SBox).WidthOverride(3.f).HeightOverride(
        3.f)[SNew(SImage)
                 .Image(FAppStyle::GetBrush("WhiteBrush"))
                 .ColorAndOpacity_Lambda([GetAlignment, Index]() {
                   return static_cast<int32>(GetAlignment()) == Index
                              ? FSlateColor::UseForeground()
                              : FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.25f));
                 })]];
  }
  return SNew(SBox)
      .WidthOverride(12.f)
      .HeightOverride(12.f)
      .VAlign(VAlign_Center)
      .HAlign(HAlign_Center)[Grid];
}

// A rounded pill like a level viewport's toolbar, opening MenuContent.
TSharedRef<SWidget> MakePill(
    TSharedRef<SWidget> Icon,
    TAttribute<FText> Label,
    const FText& Tooltip,
    FOnGetContent MenuContent)
{
  static const FSlateRoundedBoxBrush PillBrush(FStyleColors::Dropdown, 4.f);
  TSharedRef<SHorizontalBox>
      Content = SNew(SHorizontalBox) +
                SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Icon];
  if (Label.IsSet())
  {
    Content->AddSlot()
        .AutoWidth()
        .VAlign(VAlign_Center)
        .Padding(5.f, 0.f, 0.f, 0.f)[SNew(STextBlock).Text(Label)];
  }
  return SNew(SBorder)
      .BorderImage(&PillBrush)
      .Padding(0.f)[SNew(SComboButton)
                        .ComboButtonStyle(
                            &FAppStyle::Get().GetWidgetStyle<FComboButtonStyle>(
                                "SimpleComboButton"))
                        .HasDownArrow(Label.IsSet())
                        .ContentPadding(FMargin(6.f, 3.f))
                        .ToolTipText(Tooltip)
                        .OnGetMenuContent(MenuContent)
                        .ButtonContent()[Content]];
}

// The muted note under a menu.
TSharedRef<SWidget> MakeMenuNote(const FText& Text)
{
  return SNew(SBox).MaxDesiredWidth(200.f).Padding(FMargin(
      10.f,
      4.f,
      10.f,
      6.f))[SNew(STextBlock)
                .Text(Text)
                .AutoWrapText(true)
                .Font(FAppStyle::GetFontStyle("SmallFont"))
                .ColorAndOpacity(FSlateColor::UseSubduedForeground())];
}

TSharedRef<SWidget> MakeOptionsMenu(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  FMenuBuilder Menu(true, nullptr);
  Menu.BeginSection(NAME_None, LOCTEXT("ViewportSection", "Viewport"));
  Menu.AddMenuEntry(
      LOCTEXT("ResetDisplay", "Reset Preview Display"),
      LOCTEXT(
          "ResetDisplayTip",
          "Go back to Fill Viewport, Contain, Center and Fit to Viewport."),
      FSlateIcon(),
      FUIAction(
          FExecuteAction::CreateLambda([Display, OnChanged]() {
            Display->Reset();
            OnChanged.ExecuteIfBound();
          }),
          FCanExecuteAction::CreateLambda(
              [Display]() { return !Display->IsDefault(); })));
  Menu.EndSection();
  Menu.AddSeparator();
  Menu.AddWidget(
      MakeMenuNote(LOCTEXT(
          "ResetNote",
          "Reset goes back to what the editor draws by default: Fill "
          "Viewport, Contain, Center, Fit to Viewport.")),
      FText::GetEmpty());
  return Menu.MakeWidget();
}

TSharedRef<SWidget> MakeSizeMenu(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  FMenuBuilder Menu(true, nullptr);
  auto AddSize =
      [&Menu, Display, OnChanged](FIntPoint Size, FText Label, FText Tooltip) {
        Menu.AddMenuEntry(
            Label,
            Tooltip,
            FSlateIcon(),
            FUIAction(
                FExecuteAction::CreateLambda([Display, OnChanged, Size]() {
                  Display->WidgetSize = Size;
                  OnChanged.ExecuteIfBound();
                }),
                FCanExecuteAction(),
                FIsActionChecked::CreateLambda(
                    [Display, Size]() { return Display->WidgetSize == Size; })),
            NAME_None,
            EUserInterfaceActionType::RadioButton);
      };
  Menu.BeginSection(NAME_None, LOCTEXT("SizeSection", "Widget Size"));
  AddSize(
      FIntPoint::ZeroValue,
      GetSizeLabel(FIntPoint::ZeroValue),
      LOCTEXT("FillViewportTip", "The widget fills the viewport."));
  Menu.EndSection();
  for (const FSizeGroup& Group : GetSizeGroups())
  {
    Menu.BeginSection(NAME_None, Group.Heading);
    for (const FSizeChoice& Choice : Group.Choices)
    {
      AddSize(
          Choice.Size,
          FText::Format(
              LOCTEXT("RatioWithSize", "{0} \u00B7 {1}"),
              Choice.Ratio,
              FormatSize(Choice.Size)),
          Choice.Hint);
    }
    Menu.EndSection();
  }
  // With the sizes, so everything about the widget's box is in one place.
  Menu.AddSeparator();
  Menu.AddMenuEntry(
      LOCTEXT("ShowBounds", "Show Widget Bounds"),
      LOCTEXT("ShowBoundsTip", "Outline the preview widget's bounds."),
      FSlateIcon(),
      FUIAction(
          FExecuteAction::CreateLambda([Display, OnChanged]() {
            Display->bShowWidgetBounds = !Display->bShowWidgetBounds;
            OnChanged.ExecuteIfBound();
          }),
          FCanExecuteAction(),
          FIsActionChecked::CreateLambda(
              [Display]() { return Display->bShowWidgetBounds; })),
      NAME_None,
      EUserInterfaceActionType::ToggleButton);
  Menu.AddSeparator();
  Menu.AddWidget(
      MakeMenuNote(LOCTEXT(
          "SizeNote",
          "Preview only. Each ratio is scaled down to fit the viewport; its "
          "size matters for None, Scale Down and Layout. A Rive Widget's size "
          "comes from its UMG layout.")),
      FText::GetEmpty());
  return Menu.MakeWidget();
}

TSharedRef<SWidget> MakeFitMenu(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  FMenuBuilder Menu(true, nullptr);
  Menu.BeginSection(NAME_None, LOCTEXT("FitSection", "Fit"));
  for (const ERiveFitType Fit : GetFits())
  {
    Menu.AddMenuEntry(
        GetFitLabel(Fit),
        FText::GetEmpty(),
        FSlateIcon(
            FRiveEditorStyle::GetStyleSetName(),
            FRiveEditorStyle::GetFitIconName(Fit)),
        FUIAction(
            FExecuteAction::CreateLambda([Display, OnChanged, Fit]() {
              Display->Fit = Fit;
              OnChanged.ExecuteIfBound();
            }),
            FCanExecuteAction(),
            FIsActionChecked::CreateLambda(
                [Display, Fit]() { return Display->Fit == Fit; })),
        NAME_None,
        EUserInterfaceActionType::RadioButton);
  }
  Menu.EndSection();
  Menu.AddSeparator();
  Menu.AddWidget(
      MakeMenuNote(LOCTEXT(
          "FitNote",
          "Preview only. A Rive Widget sets Fit on its descriptor.")),
      FText::GetEmpty());
  return Menu.MakeWidget();
}

TSharedRef<SWidget> MakeAlignmentMenu(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  static const FSlateRoundedBoxBrush CellBrush(FLinearColor::White, 3.f);
  TSharedRef<SUniformGridPanel> Grid = SNew(SUniformGridPanel)
                                           .SlotPadding(FMargin(2.f));
  // The nine alignments in grid order, row by row from the top left,
  // matching ERiveAlignment's values.
  for (int32 Index = 0; Index < 9; ++Index)
  {
    const ERiveAlignment Alignment = static_cast<ERiveAlignment>(Index);
    Grid->AddSlot(Index % 3, Index / 3)
        [SNew(SButton)
             .ButtonStyle(FAppStyle::Get(), "SimpleButton")
             .ContentPadding(0.f)
             .ToolTipText(GetAlignmentLabel(Alignment))
             .OnClicked_Lambda([Display, OnChanged, Alignment]() {
               Display->Alignment = Alignment;
               OnChanged.ExecuteIfBound();
               FSlateApplication::Get().DismissAllMenus();
               return FReply::Handled();
             })[SNew(SBorder)
                    .BorderImage(&CellBrush)
                    .BorderBackgroundColor_Lambda([Display, Alignment]() {
                      return Display->Alignment == Alignment
                                 ? FStyleColors::Primary
                                 : FStyleColors::Recessed;
                    })
                    .HAlign(HAlign_Center)
                    .VAlign(VAlign_Center)
                        [SNew(SBox).WidthOverride(28.f).HeightOverride(
                            22.f)[SNew(SBox)
                                      .HAlign(HAlign_Center)
                                      .VAlign(VAlign_Center)
                                          [SNew(SBox)
                                               .WidthOverride(5.f)
                                               .HeightOverride(
                                                   5.f)[SNew(SImage).Image(
                                                   FAppStyle::GetBrush(
                                                       "WhiteBrush"))]]]]]];
  }
  FMenuBuilder Menu(true, nullptr);
  Menu.BeginSection(NAME_None, LOCTEXT("AlignmentSection", "Alignment"));
  Menu.AddWidget(
      SNew(SBox).Padding(FMargin(8.f, 2.f, 8.f, 6.f))[Grid],
      FText::GetEmpty(),
      /*bNoIndent=*/true);
  Menu.EndSection();
  Menu.AddSeparator();
  Menu.AddWidget(
      MakeMenuNote(LOCTEXT(
          "AlignmentNote",
          "Preview only. A Rive Widget sets Alignment on its descriptor.")),
      FText::GetEmpty());
  return Menu.MakeWidget();
}
TSharedRef<SWidget> MakeZoomMenu(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  FMenuBuilder Menu(true, nullptr);
  auto AddZoom = [&Menu, Display, OnChanged](float Zoom, FText Label) {
    Menu.AddMenuEntry(
        Label,
        FText::GetEmpty(),
        FSlateIcon(),
        FUIAction(
            FExecuteAction::CreateLambda([Display, OnChanged, Zoom]() {
              Display->Zoom = Zoom;
              // Each level starts centred; Fit to Viewport re-centres.
              Display->Pan = FVector2f::ZeroVector;
              OnChanged.ExecuteIfBound();
            }),
            FCanExecuteAction(),
            FIsActionChecked::CreateLambda(
                [Display, Zoom]() { return Display->Zoom == Zoom; })),
        NAME_None,
        EUserInterfaceActionType::RadioButton);
  };
  Menu.BeginSection(NAME_None, LOCTEXT("ZoomSection", "Zoom"));
  AddZoom(0.f, LOCTEXT("ZoomFitToViewport", "Fit to Viewport"));
  for (float Level : ZoomLevels)
  {
    AddZoom(Level, GetZoomLabel(Level));
  }
  Menu.EndSection();

  // Each mode shows its description under its name.
  auto AddMode = [&Menu, Display, OnChanged](
                     ERivePreviewZoomMode Mode,
                     FText Label,
                     FText Description) {
    Menu.AddMenuEntry(
        FUIAction(
            FExecuteAction::CreateLambda([Display, OnChanged, Mode]() {
              Display->ZoomMode = Mode;
              OnChanged.ExecuteIfBound();
            }),
            FCanExecuteAction(),
            FIsActionChecked::CreateLambda(
                [Display, Mode]() { return Display->ZoomMode == Mode; })),
        SNew(SBox).MaxDesiredWidth(220.f)
            [SNew(SVerticalBox) +
             SVerticalBox::Slot().AutoHeight()[SNew(STextBlock).Text(Label)] +
             SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 2.f)
                 [SNew(STextBlock)
                      .Text(Description)
                      .AutoWrapText(true)
                      .Font(FAppStyle::GetFontStyle("SmallFont"))
                      .ColorAndOpacity(FSlateColor::UseSubduedForeground())]],
        NAME_None,
        Description,
        EUserInterfaceActionType::RadioButton);
  };
  Menu.BeginSection(NAME_None, LOCTEXT("ZoomModeSection", "Zoom Mode"));
  AddMode(
      ERivePreviewZoomMode::Rerender,
      LOCTEXT("ZoomRerender", "Re-render"),
      LOCTEXT(
          "ZoomRerenderTip",
          "Rive draws again at the zoomed size. Vectors stay sharp; embedded "
          "images show their own resolution."));
  AddMode(
      ERivePreviewZoomMode::MagnifyPixels,
      LOCTEXT("ZoomMagnify", "Magnify Pixels"),
      LOCTEXT(
          "ZoomMagnifyTip",
          "Enlarges what Unreal already rendered, nearest filtered, to check "
          "pixel accuracy."));
  Menu.EndSection();
  Menu.AddSeparator();
  Menu.AddWidget(
      MakeMenuNote(LOCTEXT("ZoomNote", "Mouse wheel zooms, drag pans.")),
      FText::GetEmpty());
  return Menu.MakeWidget();
}
} // namespace RivePreviewDisplayPrivate

TSharedRef<SWidget> MakePreviewZoomPill(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  using namespace RivePreviewDisplayPrivate;
  return MakePill(
      SNew(SImage)
          .Image(FAppStyle::GetBrush("Icons.Search"))
          .ColorAndOpacity(FSlateColor::UseForeground()),
      TAttribute<FText>::CreateLambda(
          [Display]() { return GetZoomPillLabel(*Display); }),
      LOCTEXT("ZoomTip", "Zoom the preview"),
      FOnGetContent::CreateLambda(
          [Display, OnChanged]() { return MakeZoomMenu(Display, OnChanged); }));
}

TSharedRef<SWidget> MakePreviewDisplayPills(
    TSharedRef<FRivePreviewDisplay> Display,
    FSimpleDelegate OnChanged)
{
  using namespace RivePreviewDisplayPrivate;
  auto Icon = [](FName Brush) {
    return SNew(SImage)
        .Image(FAppStyle::GetBrush(Brush))
        .ColorAndOpacity(FSlateColor::UseForeground());
  };
  // Wraps instead of running under the zoom pill when the viewport is narrow.
  return SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(
             FVector2D(4.f, 4.f)) +
         SWrapBox::Slot()[MakePill(
             Icon("EditorViewportToolBar.OptionsDropdown"),
             TAttribute<FText>(),
             LOCTEXT("OptionsTip", "Viewport options"),
             FOnGetContent::CreateLambda([Display, OnChanged]() {
               return MakeOptionsMenu(Display, OnChanged);
             }))] +
         SWrapBox::Slot()[MakePill(
             Icon("Icons.Layout"),
             TAttribute<FText>::CreateLambda(
                 [Display]() { return GetSizeLabel(Display->WidgetSize); }),
             LOCTEXT("SizeTip", "The preview widget's size"),
             FOnGetContent::CreateLambda([Display, OnChanged]() {
               return MakeSizeMenu(Display, OnChanged);
             }))] +
         SWrapBox::Slot()[MakePill(
             SNew(SImage)
                 .Image_Lambda([Display]() {
                   return FRiveEditorStyle::Get().GetBrush(
                       FRiveEditorStyle::GetFitIconName(Display->Fit));
                 })
                 .ColorAndOpacity(FSlateColor::UseForeground()),
             TAttribute<FText>::CreateLambda(
                 [Display]() { return GetFitLabel(Display->Fit); }),
             LOCTEXT("FitTip", "How the artboard fits the viewport"),
             FOnGetContent::CreateLambda([Display, OnChanged]() {
               return MakeFitMenu(Display, OnChanged);
             }))] +
         SWrapBox::Slot()[MakePill(
             MakeAlignmentIcon([Display]() { return Display->Alignment; }),
             TAttribute<FText>::CreateLambda(
                 [Display]() { return GetAlignmentLabel(Display->Alignment); }),
             LOCTEXT("AlignmentTip", "Where the artboard sits in the viewport"),
             FOnGetContent::CreateLambda([Display, OnChanged]() {
               return MakeAlignmentMenu(Display, OnChanged);
             }))];
}

TSharedRef<SWidget> MakePreviewFrame(
    TSharedRef<FRivePreviewDisplay> Display,
    TSharedRef<SRiveLeafWidget> PreviewWidget,
    TAttribute<URiveArtboard*> Artboard)
{
  using namespace RivePreviewDisplayPrivate;
  PreviewWidget->SetVisibility(
      TAttribute<EVisibility>::CreateLambda([Display]() {
        return Display->IsMagnifying() ? EVisibility::Collapsed
                                       : EVisibility::Visible;
      }));
  // Clipped, so a fit that overflows (Cover, None) is cropped at the bounds,
  // as a Rive Widget is in UMG.
  TSharedRef<SWidget>
      Bounded = SNew(SOverlay).Clipping(EWidgetClipping::ClipToBounds) +
                SOverlay::Slot()[PreviewWidget] +
                SOverlay::Slot()[SNew(SMagnifiedPreview, Display)
                                     .Artboard(Artboard)
                                     .Visibility_Lambda([Display]() {
                                       return Display->IsMagnifying()
                                                  ? EVisibility::
                                                        HitTestInvisible
                                                  : EVisibility::Collapsed;
                                     })] +
                SOverlay::Slot()[SNew(SDashedBounds)
                                     .Visibility(
                                         Display->bShowWidgetBounds
                                             ? EVisibility::HitTestInvisible
                                             : EVisibility::Collapsed)];
  // Room for the pills above, and a margin so the bounds show at the sides.
  return SNew(SBox).Padding(FMargin(
      12.f,
      40.f,
      12.f,
      12.f))[SNew(SPreviewViewport, Display, PreviewWidget)[Bounded]];
}

#undef LOCTEXT_NAMESPACE
