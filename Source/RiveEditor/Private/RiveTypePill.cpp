// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveTypePill.h"

#include "Brushes/SlateRoundedBoxBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"

#define LOCTEXT_NAMESPACE "RiveTypePill"

FLinearColor GetRiveTypeColor(ERiveDataType Type)
{
  const TCHAR* Hex = TEXT("b4b4b4");
  switch (Type)
  {
    case ERiveDataType::Number:
    case ERiveDataType::SymbolListIndex:
      Hex = TEXT("8bd450");
      break;
    case ERiveDataType::String:
      Hex = TEXT("e66de6");
      break;
    case ERiveDataType::Boolean:
      Hex = TEXT("e05252");
      break;
    case ERiveDataType::Color:
      Hex = TEXT("f2c14e");
      break;
    case ERiveDataType::EnumType:
      Hex = TEXT("3cc8b4");
      break;
    case ERiveDataType::Trigger:
      Hex = TEXT("5aa9ff");
      break;
    case ERiveDataType::AssetImage:
      Hex = TEXT("ff9f43");
      break;
    case ERiveDataType::AssetFont:
      Hex = TEXT("ffd7a0");
      break;
    case ERiveDataType::Artboard:
      Hex = TEXT("c9a7ff");
      break;
    case ERiveDataType::ViewModel:
      Hex = TEXT("6d8cff");
      break;
    default:
      break;
  }
  return FLinearColor::FromSRGBColor(FColor::FromHex(Hex));
}

FText GetRiveTypeName(ERiveDataType Type)
{
  switch (Type)
  {
    case ERiveDataType::String:
      return LOCTEXT("TypeString", "String");
    case ERiveDataType::Number:
      return LOCTEXT("TypeNumber", "Number");
    case ERiveDataType::Boolean:
      return LOCTEXT("TypeBoolean", "Boolean");
    case ERiveDataType::Color:
      return LOCTEXT("TypeColor", "Color");
    case ERiveDataType::List:
      return LOCTEXT("TypeList", "List");
    case ERiveDataType::EnumType:
      return LOCTEXT("TypeEnum", "Enum");
    case ERiveDataType::Trigger:
      return LOCTEXT("TypeTrigger", "Trigger");
    case ERiveDataType::ViewModel:
      return LOCTEXT("TypeViewModel", "View Model");
    case ERiveDataType::AssetImage:
      return LOCTEXT("TypeImage", "Image");
    case ERiveDataType::Artboard:
      return LOCTEXT("TypeArtboard", "Artboard");
    case ERiveDataType::SymbolListIndex:
      return LOCTEXT("TypeListIndex", "List Index");
    case ERiveDataType::AssetBlob:
      return LOCTEXT("TypeBlob", "Blob");
    case ERiveDataType::AssetFont:
      return LOCTEXT("TypeFont", "Font");
    default:
      return LOCTEXT("TypeUnknown", "Unknown");
  }
}

TSharedRef<SWidget> MakeRiveTypePill(ERiveDataType Type)
{
  static const FSlateRoundedBoxBrush PillBrush(
      FLinearColor::White,
      3.5f,
      FVector2f(14.f, 7.f));
  return SNew(SBox)
      .WidthOverride(14.f)
      .HeightOverride(7.f)
      .VAlign(VAlign_Center)
      .ToolTipText(
          GetRiveTypeName(Type))[SNew(SImage)
                                     .Image(&PillBrush)
                                     .ColorAndOpacity(GetRiveTypeColor(Type))];
}

#undef LOCTEXT_NAMESPACE
