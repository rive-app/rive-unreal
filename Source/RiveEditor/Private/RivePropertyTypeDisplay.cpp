// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RivePropertyTypeDisplay.h"

#include "Logs/RiveEditorLog.h"

FString RivePropertyTypeDisplay::GetIcon(ERiveDataType Type)
{
  switch (Type)
  {
    case ERiveDataType::Artboard:
      return FString(TEXT("\xf247"));
    case ERiveDataType::AssetImage:
      return FString(TEXT("\xf03e"));
    case ERiveDataType::AssetFont:
      return FString(TEXT("\xf034")); // FontAwesome icon for text-height
    case ERiveDataType::AssetBlob:
      return FString(TEXT("\xf15b")); // FontAwesome icon for file
    case ERiveDataType::Boolean:
      return FString(TEXT("\xf046")); // FontAwesome icon for check-square
    case ERiveDataType::Color:
      return FString(TEXT("\xf53f")); // FontAwesome icon for palette
    case ERiveDataType::EnumType:
      return FString(TEXT("\xf022")); // FontAwesome icon for list
    case ERiveDataType::Number:
      return FString(TEXT("\xf1ec")); // FontAwesome icon for calculator
    case ERiveDataType::String:
      return FString(TEXT("\xf031")); // FontAwesome icon for font
    case ERiveDataType::Trigger:
      return FString(TEXT("\xf0e7")); // FontAwesome icon for bolt
    case ERiveDataType::List:
      return FString(TEXT("\xf00b")); // FontAwesome icon for list
    case ERiveDataType::SymbolListIndex:
      return FString(TEXT("\xf0e7"));
    case ERiveDataType::ViewModel:
      return FString(TEXT("\xf542")); // FontAwesome icon for Project Diagram
    default:
      return FString(TEXT("\xf128")); // FontAwesome icon for
                                      // question-circle (unknown type)
  }
}

FString RivePropertyTypeDisplay::GetText(ERiveDataType Type)
{
  switch (Type)
  {
    case ERiveDataType::Boolean:
      return FString(TEXT("Boolean"));
    case ERiveDataType::Color:
      return FString(TEXT("Color"));
    case ERiveDataType::EnumType:
      return FString(TEXT("Enum"));
    case ERiveDataType::Number:
      return FString(TEXT("Number"));
    case ERiveDataType::String:
      return FString(TEXT("String"));
    case ERiveDataType::Trigger:
      return FString(TEXT("Trigger"));
    case ERiveDataType::List:
      return FString(TEXT("List"));
    case ERiveDataType::ViewModel:
      return FString(TEXT("ViewModel"));
    case ERiveDataType::AssetImage:
      return FString(TEXT("Texture"));
    case ERiveDataType::AssetFont:
      return FString(TEXT("Font"));
    case ERiveDataType::AssetBlob:
      return FString(TEXT("Blob"));
    case ERiveDataType::Artboard:
      return FString(TEXT("Artboard"));
    case ERiveDataType::SymbolListIndex:
      return FString(TEXT("Symbol List Index"));
    case ERiveDataType::None:
      UE_LOG(
          LogRiveEditor,
          Warning,
          TEXT(
              "Getting ERiveDataType Text value for \"None\" Which is likey not intended!"));
      return FString(TEXT("None"));
  }

  UE_LOG(
      LogRiveEditor,
      Warning,
      TEXT("GetTextForPropertyType \"Type\" is invalid."));
  return FString(TEXT("Invalid"));
}
