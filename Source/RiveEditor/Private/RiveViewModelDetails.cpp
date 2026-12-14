// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveViewModelDetails.h"

#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "IDetailGroup.h"
#include "IDetailPropertyRow.h"
#include "PropertyCustomizationHelpers.h"
#include "Styling/AppStyle.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "AssetRegistry/AssetData.h"
#include "Engine/FontFace.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Rive/RiveArtboard.h"
#include "Rive/RiveExternalFont.h"
#include "Rive/RiveFile.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "Rive/RiveViewModel.h"
#include "RiveBindingLog.h"
#include "RiveFileEditor.h"
#include "RiveTypePill.h"
#include "Styling/AppStyle.h"
#include "Widgets/Colors/SColorBlock.h"
#include "Widgets/Colors/SColorPicker.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "RiveViewModelDetails"

namespace RiveViewModelDetailsPrivate
{
// A spin box shows six decimal places at most, so a value like 1e-7 reads 0.0.
// Text that comes back as it was shown wasn't edited, so it keeps the real
// value instead of writing the rounded one.
struct FRiveNumberTypeInterface : TDefaultNumericTypeInterface<float>
{
  virtual TOptional<float> FromString(
      const FString& InString,
      const float& ExistingValue) override
  {
    return InString == ToString(ExistingValue)
               ? TOptional<float>(ExistingValue)
               : TDefaultNumericTypeInterface<float>::FromString(
                     InString,
                     ExistingValue);
  }
};

// The view model stores Rive's sRGB components as they are, not converted to
// linear. The colour picker works in linear, so convert on the way in and out.
FLinearColor RiveColorToLinear(const FLinearColor& RiveColor)
{
  return FLinearColor::FromSRGBColor(RiveColor.ToFColor(false));
}

FLinearColor LinearToRiveColor(const FLinearColor& Linear)
{
  const FColor SRGB = Linear.ToFColor(true);
  return FLinearColor(
      SRGB.R / 255.f,
      SRGB.G / 255.f,
      SRGB.B / 255.f,
      SRGB.A / 255.f);
}

// The Binding Log, for edits to report themselves in with an FScopedEdit.
TSharedPtr<FRiveBindingLog> GetLog(const TWeakPtr<FRiveFileEditor>& WeakEditor)
{
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  return Pinned ? Pinned->GetBindingLog() : nullptr;
}

// The object an image, font or artboard property holds. Null until a value
// is set from Unreal: the file's own asset has no Unreal object.
UObject* GetObjectValue(
    TWeakObjectPtr<URiveViewModel> WeakViewModel,
    const FString& Name)
{
  const FObjectProperty*
      Property = WeakViewModel.IsValid()
                     ? WeakViewModel->FindRiveProperty<FObjectProperty>(Name)
                     : nullptr;
  return Property
             ? Property->GetObjectPropertyValue_InContainer(WeakViewModel.Get())
             : nullptr;
}

// A stock asset picker (thumbnail, combo, use-selected, browse) for project
// assets of AllowedClass, with a note while the file's own asset is shown.
// IsAllowed, when set, narrows the classes further.
TSharedRef<SWidget> MakeAssetPicker(
    const UClass* AllowedClass,
    TFunction<UObject*()> GetAsset,
    TFunction<void(UObject*)> SetAsset,
    const FSlateFontInfo& Font,
    TFunction<bool(const UClass*)> IsAllowed = nullptr)
{
  return SNew(SHorizontalBox) +
         SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(
             170.f)[SNew(SObjectPropertyEntryBox)
                        .AllowedClass(AllowedClass)
                        .OnShouldFilterAsset_Lambda(
                            [IsAllowed](const FAssetData& AssetData) {
                              const UClass* Class = AssetData.GetClass();
                              return IsAllowed && Class && !IsAllowed(Class);
                            })
                        .AllowClear(false)
                        .AllowCreate(false)
                        .ThumbnailPool(
                            UThumbnailManager::Get().GetSharedThumbnailPool())
                        .ObjectPath_Lambda([GetAsset]() {
                          UObject* Asset = GetAsset();
                          return Asset ? Asset->GetPathName() : FString();
                        })
                        .OnObjectChanged_Lambda(
                            [SetAsset](const FAssetData& AssetData) {
                              SetAsset(AssetData.GetAsset());
                            })]] +
         SHorizontalBox::Slot()
             .AutoWidth()
             .VAlign(VAlign_Center)
             .Padding(
                 6.f,
                 0.f,
                 0.f,
                 0.f)[SNew(STextBlock)
                          .Font(Font)
                          .ColorAndOpacity(FSlateColor::UseSubduedForeground())
                          .Text(LOCTEXT("FromFile", "from file"))
                          .Visibility_Lambda([GetAsset]() {
                            return GetAsset() ? EVisibility::Collapsed
                                              : EVisibility::Visible;
                          })];
}

// A widget showing the property's current value, read from the view model
// each frame so it follows changes from the state machine. Scalar values are
// edited in place; edits go to the preview's instance only and are not saved.
TSharedRef<SWidget> MakeValueWidget(
    TWeakPtr<FRiveFileEditor> WeakEditor,
    TWeakObjectPtr<URiveViewModel> WeakViewModel,
    const FRivePropertyData& Property,
    const FString& FileValue,
    const FSlateFontInfo& Font)
{
  const FString Name = Property.Name;
  auto MakeText = [&Font](TAttribute<FText> Text, bool bMuted = false) {
    TSharedRef<STextBlock> Block = SNew(STextBlock).Font(Font).Text(Text);
    if (bMuted)
    {
      Block->SetColorAndOpacity(FSlateColor::UseSubduedForeground());
    }
    return Block;
  };

  switch (Property.Type)
  {
    case ERiveDataType::String:
      return SNew(SEditableTextBox)
          .Font(Font)
          .Text_Lambda([WeakViewModel, Name]() {
            FString Value;
            return WeakViewModel.IsValid() &&
                           WeakViewModel->GetStringValue(Name, Value)
                       ? FText::FromString(Value)
                       : FText::GetEmpty();
          })
          .OnTextCommitted_Lambda([WeakEditor,
                                   WeakViewModel,
                                   Name](const FText& Text, ETextCommit::Type) {
            if (WeakViewModel.IsValid())
            {
              const FRiveBindingLog::FScopedEdit Edit(
                  GetLog(WeakEditor),
                  TEXT("Set"));
              WeakViewModel->SetStringValue(Name, Text.ToString());
            }
          });
    case ERiveDataType::Number:
    {
      // While dragging, show the value we last set. Rive echoes each set
      // back a frame or more later, and the spin box treats a value that
      // changes under it mid-drag as external, jumping back to the old one.
      TSharedRef<TOptional<float>> DragValue = MakeShared<TOptional<float>>();
      // Rive numbers have no range, so the spin box is left unbounded, with
      // no slider fill.
      return SNew(SSpinBox<float>)
          .Font(Font)
          .TypeInterface(TSharedPtr<INumericTypeInterface<float>>(
              MakeShared<FRiveNumberTypeInterface>()))
          .Value_Lambda([WeakViewModel, Name, DragValue]() {
            if (DragValue->IsSet())
            {
              return DragValue->GetValue();
            }
            float Value = 0.f;
            if (WeakViewModel.IsValid())
            {
              WeakViewModel->GetNumberValue(Name, Value);
            }
            return Value;
          })
          .OnBeginSliderMovement_Lambda([WeakViewModel, Name, DragValue]() {
            float Value = 0.f;
            if (WeakViewModel.IsValid())
            {
              WeakViewModel->GetNumberValue(Name, Value);
            }
            *DragValue = Value;
          })
          .OnEndSliderMovement_Lambda(
              [DragValue](float) { DragValue->Reset(); })
          // Also fires when typed text is committed, straight after
          // OnValueCommitted, so it covers both.
          .OnValueChanged_Lambda(
              [WeakEditor, WeakViewModel, Name, DragValue](float Value) {
                if (DragValue->IsSet())
                {
                  *DragValue = Value;
                }
                if (WeakViewModel.IsValid())
                {
                  const FRiveBindingLog::FScopedEdit Edit(
                      GetLog(WeakEditor),
                      TEXT("Set"));
                  WeakViewModel->SetNumberValue(Name, Value);
                }
              });
    }
    case ERiveDataType::EnumType:
    {
      const FString EnumName = Property.MetaData;
      auto GetValue = [WeakViewModel, Name]() {
        FString Value;
        if (WeakViewModel.IsValid())
        {
          WeakViewModel->GetEnumValue(Name, Value);
        }
        return Value;
      };
      return SNew(SComboButton)
          .OnGetMenuContent_Lambda(
              [WeakEditor, WeakViewModel, Name, EnumName, GetValue]()
                  -> TSharedRef<SWidget> {
                FMenuBuilder MenuBuilder(true, nullptr);
                TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
                if (!Pinned)
                {
                  return MenuBuilder.MakeWidget();
                }
                for (const FString& Value : Pinned->GetEnumValues(EnumName))
                {
                  MenuBuilder.AddMenuEntry(
                      FText::FromString(Value),
                      FText::GetEmpty(),
                      FSlateIcon(),
                      FUIAction(
                          FExecuteAction::CreateLambda(
                              [WeakEditor, WeakViewModel, Name, Value]() {
                                if (WeakViewModel.IsValid())
                                {
                                  const FRiveBindingLog::FScopedEdit Edit(
                                      GetLog(WeakEditor),
                                      TEXT("Set"));
                                  WeakViewModel->SetEnumValue(Name, Value);
                                }
                              }),
                          FCanExecuteAction(),
                          FIsActionChecked::CreateLambda([GetValue, Value]() {
                            return GetValue() == Value;
                          })),
                      NAME_None,
                      EUserInterfaceActionType::RadioButton);
                }
                return MenuBuilder.MakeWidget();
              })
          .ButtonContent()
              [SNew(STextBlock).Font(Font).Text_Lambda([GetValue]() {
                return FText::FromString(GetValue());
              })];
    }
    case ERiveDataType::List:
      return MakeText(
          TAttribute<FText>::CreateLambda([WeakViewModel, Name]() {
            int32 Size = 0;
            if (WeakViewModel.IsValid())
            {
              WeakViewModel->GetListSize(Name, Size);
            }
            return FText::Format(
                LOCTEXT("ListSize", "{0} Array elements"),
                FText::AsNumber(Size));
          }),
          true);
    case ERiveDataType::Boolean:
      return SNew(SCheckBox)
          .IsChecked_Lambda([WeakViewModel, Name]() {
            bool Value = false;
            return WeakViewModel.IsValid() &&
                           WeakViewModel->GetBoolValue(Name, Value) && Value
                       ? ECheckBoxState::Checked
                       : ECheckBoxState::Unchecked;
          })
          .OnCheckStateChanged_Lambda(
              [WeakEditor, WeakViewModel, Name](ECheckBoxState State) {
                if (WeakViewModel.IsValid())
                {
                  const FRiveBindingLog::FScopedEdit Edit(
                      GetLog(WeakEditor),
                      TEXT("Set"));
                  WeakViewModel->SetBoolValue(
                      Name,
                      State == ECheckBoxState::Checked);
                }
              });
    case ERiveDataType::Color:
    {
      auto GetValue = [WeakViewModel, Name]() {
        FLinearColor Value = FLinearColor::Transparent;
        if (WeakViewModel.IsValid())
        {
          WeakViewModel->GetColorValue(Name, Value);
        }
        return Value;
      };
      // In a button, so the keyboard reaches it as well as the mouse.
      auto OpenPicker = [WeakEditor, WeakViewModel, Name, GetValue]() {
        FColorPickerArgs Args(
            RiveColorToLinear(GetValue()),
            FOnLinearColorValueChanged::CreateLambda(
                [WeakEditor, WeakViewModel, Name](FLinearColor Linear) {
                  if (WeakViewModel.IsValid())
                  {
                    const FRiveBindingLog::FScopedEdit Edit(
                        GetLog(WeakEditor),
                        TEXT("Set"));
                    WeakViewModel->SetColorValue(
                        Name,
                        LinearToRiveColor(Linear));
                  }
                }));
        Args.bUseAlpha = true;
        // The picker applies changes live, so Cancel puts the colour it
        // opened with back.
        Args.OnColorPickerCancelled = FOnColorPickerCancelled::CreateLambda(
            [WeakEditor, WeakViewModel, Name](FLinearColor Original) {
              if (WeakViewModel.IsValid())
              {
                const FRiveBindingLog::FScopedEdit Edit(
                    GetLog(WeakEditor),
                    TEXT("Set"));
                WeakViewModel->SetColorValue(Name, LinearToRiveColor(Original));
              }
            });
        OpenColorPicker(Args);
        return FReply::Handled();
      };
      return SNew(SBox).WidthOverride(170.f).HeightOverride(
          16.f)[SNew(SButton)
                    .ButtonStyle(FAppStyle::Get(), "SimpleButton")
                    .ContentPadding(0.f)
                    .OnClicked_Lambda(
                        OpenPicker)[SNew(SColorBlock)
                                        .ShowBackgroundForAlpha(true)
                                        .UseSRGB(false)
                                        .Color_Lambda(GetValue)]];
    }
    case ERiveDataType::Trigger:
      return SNew(SBox).HAlign(HAlign_Left)
          [SNew(SButton)
               .Text(LOCTEXT("FireTrigger", "Fire"))
               .ToolTipText(LOCTEXT(
                   "FireTriggerTooltip",
                   "Fire this trigger in the preview."))
               .OnClicked_Lambda([WeakEditor, WeakViewModel, Name]() {
                 if (WeakViewModel.IsValid())
                 {
                   if (TSharedPtr<FRiveBindingLog> Log = GetLog(WeakEditor))
                   {
                     Log->LogPreviewTrigger(WeakViewModel.Get(), Name);
                   }
                   WeakViewModel->SetTrigger(Name);
                 }
                 return FReply::Handled();
               })];
    case ERiveDataType::AssetImage:
    {
      // Rive can only draw these two as images; other textures (cube,
      // volume, array) aren't offered.
      auto IsDrawable = [](const UClass* Class) {
        return Class->IsChildOf<UTexture2D>() ||
               Class->IsChildOf<UTextureRenderTarget2D>();
      };
      return MakeAssetPicker(
          UTexture::StaticClass(),
          [WeakViewModel, Name]() {
            return GetObjectValue(WeakViewModel, Name);
          },
          [WeakEditor, WeakViewModel, Name, IsDrawable](UObject* Asset) {
            if (UTexture* Texture = Cast<UTexture>(Asset);
                Texture && IsDrawable(Texture->GetClass()) &&
                WeakViewModel.IsValid())
            {
              const FRiveBindingLog::FScopedEdit Edit(
                  GetLog(WeakEditor),
                  TEXT("Set"));
              WeakViewModel->SetImageValue(Name, Texture);
            }
          },
          Font,
          IsDrawable);
    }
    case ERiveDataType::AssetFont:
      // Rive fonts are decoded from a font face; picking a face makes one.
      return MakeAssetPicker(
          UFontFace::StaticClass(),
          [WeakViewModel, Name]() -> UObject* {
            URiveExternalFont* RiveFont = Cast<URiveExternalFont>(
                GetObjectValue(WeakViewModel, Name));
            return RiveFont ? RiveFont->GetFontFace() : nullptr;
          },
          [WeakEditor, WeakViewModel, Name](UObject* Asset) {
            UFontFace* Face = Cast<UFontFace>(Asset);
            if (!Face || !WeakViewModel.IsValid())
            {
              return;
            }
            if (URiveExternalFont* RiveFont = URiveExternalFont::
                    MakeExternalFont(Face))
            {
              const FRiveBindingLog::FScopedEdit Edit(
                  GetLog(WeakEditor),
                  TEXT("Set"));
              WeakViewModel->SetFontValue(Name, RiveFont);
            }
          },
          Font);
    case ERiveDataType::Artboard:
    {
      // The file's artboard is shown until one is picked; the plugin can't
      // always name it (see "Bug fixing pass"), then it reads "from file".
      auto GetValue = [WeakViewModel, Name, FileValue]() {
        URiveArtboard* Artboard = Cast<URiveArtboard>(
            GetObjectValue(WeakViewModel, Name));
        return Artboard ? Artboard->GetArtboardName() : FileValue;
      };
      return SNew(SComboButton)
          .OnGetMenuContent_Lambda(
              [WeakEditor, WeakViewModel, Name, GetValue]()
                  -> TSharedRef<SWidget> {
                FMenuBuilder MenuBuilder(true, nullptr);
                TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
                if (!Pinned)
                {
                  return MenuBuilder.MakeWidget();
                }
                for (const FString& ArtboardName : Pinned->GetArtboardNames())
                {
                  MenuBuilder.AddMenuEntry(
                      FText::FromString(ArtboardName),
                      FText::GetEmpty(),
                      FSlateIcon(),
                      FUIAction(
                          FExecuteAction::CreateLambda([WeakEditor,
                                                        WeakViewModel,
                                                        Name,
                                                        ArtboardName]() {
                            TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                            URiveArtboard*
                                Artboard = P ? P->CreateArtboardValue(
                                                   ArtboardName)
                                             : nullptr;
                            if (Artboard && WeakViewModel.IsValid())
                            {
                              const FRiveBindingLog::FScopedEdit Edit(
                                  GetLog(WeakEditor),
                                  TEXT("Set"));
                              WeakViewModel->SetArtboardValue(Name, Artboard);
                            }
                          }),
                          FCanExecuteAction(),
                          FIsActionChecked::CreateLambda(
                              [GetValue, ArtboardName]() {
                                return GetValue() == ArtboardName;
                              })),
                      NAME_None,
                      EUserInterfaceActionType::RadioButton);
                }
                return MenuBuilder.MakeWidget();
              })
          .ButtonContent()
              [SNew(STextBlock)
                   .Font(Font)
                   .Text_Lambda([GetValue]() {
                     const FString Value = GetValue();
                     return Value.IsEmpty() ? LOCTEXT("FromFile", "from file")
                                            : FText::FromString(Value);
                   })
                   .ColorAndOpacity_Lambda([GetValue]() {
                     return GetValue().IsEmpty()
                                ? FSlateColor::UseSubduedForeground()
                                : FSlateColor::UseForeground();
                   })];
    }
    default:
      // Blobs and list indices aren't designed yet; name the type.
      return MakeText(GetRiveTypeName(Property.Type), true);
  }
}

bool IsResettable(ERiveDataType Type)
{
  // Images and fonts aren't: the file's own asset can't be set back.
  return Type == ERiveDataType::String || Type == ERiveDataType::Number ||
         Type == ERiveDataType::Boolean || Type == ERiveDataType::Color ||
         Type == ERiveDataType::EnumType || Type == ERiveDataType::Artboard;
}

// One property row: the view model object it edits, and which view model
// and instance it came from, so nested rows find their own original values.
struct FPropertyRow
{
  TWeakObjectPtr<URiveViewModel> ViewModel;
  FString ViewModelName;
  FString InstanceName;
  FRivePropertyData Property;
};

bool IsBlankInstance(const FString& InstanceName)
{
  return InstanceName == GViewModelInstanceBlankName.ToString();
}

// The property's value in the row's instance as the file has it, encoded as
// in FViewModelInstanceDefaultData. --Blank-- has no saved values, so it gets
// the runtime's blank ones: 0, "", false, opaque black, the first enum value.
bool GetOriginalValue(
    const FRiveFileEditor& Editor,
    const FPropertyRow& Row,
    FString& OutValue)
{
  const FRivePropertyData& Property = Row.Property;
  if (IsBlankInstance(Row.InstanceName))
  {
    switch (Property.Type)
    {
      case ERiveDataType::Number:
        OutValue = TEXT("0");
        return true;
      case ERiveDataType::Boolean:
        OutValue = TEXT("False");
        return true;
      case ERiveDataType::Color:
        OutValue = FString::FromInt(static_cast<int32>(0xFF000000));
        return true;
      case ERiveDataType::EnumType:
      {
        const TArray<FString> Values = Editor.GetEnumValues(Property.MetaData);
        OutValue = Values.Num() > 0 ? Values[0] : FString();
        return Values.Num() > 0;
      }
      default:
        OutValue.Reset();
        return true;
    }
  }
  const FViewModelDefinition* Definition = Editor.GetViewModelDefinition(
      Row.ViewModelName);
  const FViewModelInstanceDefaultData*
      Instance = Definition
                     ? Definition->InstanceDefaults.FindByPredicate(
                           [&Row](const FViewModelInstanceDefaultData& Data) {
                             return Data.InstanceName == Row.InstanceName;
                           })
                     : nullptr;
  const FPropertyDefaultData*
      Value = Instance ? Instance->PropertyValues.FindByPredicate(
                             [&Property](const FPropertyDefaultData& Data) {
                               return Data.Name == Property.Name;
                             })
                       : nullptr;
  if (!Value)
  {
    return false;
  }
  OutValue = Value->Value;
  return true;
}

// The instance a nested view model property starts with: the file stores it
// as "ViewModel/Instance". A blank parent's nested view models are blank too.
FString GetNestedInstanceName(
    const FRiveFileEditor& Editor,
    const FPropertyRow& Row)
{
  if (IsBlankInstance(Row.InstanceName))
  {
    return Row.InstanceName;
  }
  FString Original, ViewModelName, InstanceName;
  if (GetOriginalValue(Editor, Row, Original) &&
      Original.Split(TEXT("/"), &ViewModelName, &InstanceName))
  {
    return InstanceName;
  }
  return FString();
}

// Rive packs colours as ARGB; the view model holds the sRGB components.
FLinearColor UnpackRiveColor(const FString& Packed)
{
  const uint32 Color = static_cast<uint32>(FCString::Atoi(*Packed));
  return FLinearColor(
      ((Color >> 16) & 0xFF) / 255.f,
      ((Color >> 8) & 0xFF) / 255.f,
      (Color & 0xFF) / 255.f,
      ((Color >> 24) & 0xFF) / 255.f);
}

bool IsEdited(TWeakPtr<FRiveFileEditor> WeakEditor, const FPropertyRow& Row)
{
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  FString Original;
  if (!Pinned || !Row.ViewModel.IsValid() || !IsResettable(Row.Property.Type) ||
      !GetOriginalValue(*Pinned, Row, Original))
  {
    return false;
  }
  URiveViewModel* ViewModel = Row.ViewModel.Get();
  const FString& Name = Row.Property.Name;
  switch (Row.Property.Type)
  {
    case ERiveDataType::String:
    {
      FString Value;
      return ViewModel->GetStringValue(Name, Value) && Value != Original;
    }
    case ERiveDataType::Number:
    {
      float Value = 0.f;
      return ViewModel->GetNumberValue(Name, Value) &&
             !FMath::IsNearlyEqual(Value, FCString::Atof(*Original));
    }
    case ERiveDataType::Boolean:
    {
      bool Value = false;
      return ViewModel->GetBoolValue(Name, Value) &&
             Value != (Original == TEXT("True"));
    }
    case ERiveDataType::Color:
    {
      FLinearColor Value;
      return ViewModel->GetColorValue(Name, Value) &&
             !Value.Equals(UnpackRiveColor(Original), 0.5f / 255.f);
    }
    case ERiveDataType::EnumType:
    {
      FString Value;
      return ViewModel->GetEnumValue(Name, Value) && Value != Original;
    }
    case ERiveDataType::Artboard:
    {
      // An empty original means the file's artboard isn't known.
      URiveArtboard* Artboard = nullptr;
      return !Original.IsEmpty() &&
             ViewModel->GetArtboardValue(Name, Artboard) && Artboard &&
             Artboard->GetArtboardName() != Original;
    }
    default:
      return false;
  }
}

void ResetValue(TWeakPtr<FRiveFileEditor> WeakEditor, const FPropertyRow& Row)
{
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  FString Original;
  if (!Pinned || !Row.ViewModel.IsValid() ||
      !GetOriginalValue(*Pinned, Row, Original))
  {
    return;
  }
  URiveViewModel* ViewModel = Row.ViewModel.Get();
  const FString& Name = Row.Property.Name;
  const FRiveBindingLog::FScopedEdit Edit(
      Pinned->GetBindingLog(),
      TEXT("Reset"));
  switch (Row.Property.Type)
  {
    case ERiveDataType::String:
      ViewModel->SetStringValue(Name, Original);
      break;
    case ERiveDataType::Number:
      ViewModel->SetNumberValue(Name, FCString::Atof(*Original));
      break;
    case ERiveDataType::Boolean:
      ViewModel->SetBoolValue(Name, Original == TEXT("True"));
      break;
    case ERiveDataType::Color:
      ViewModel->SetColorValue(Name, UnpackRiveColor(Original));
      break;
    case ERiveDataType::EnumType:
      ViewModel->SetEnumValue(Name, Original);
      break;
    case ERiveDataType::Artboard:
      if (URiveArtboard* Artboard = Pinned->CreateArtboardValue(Original))
      {
        ViewModel->SetArtboardValue(Name, Artboard);
      }
      break;
    default:
      break;
  }
}

TSharedRef<SWidget> MakeNameWidget(
    const FRivePropertyData& Property,
    const FSlateFontInfo& Font)
{
  return SNew(SHorizontalBox) +
         SHorizontalBox::Slot()
             .AutoWidth()
             .VAlign(VAlign_Center)
             .Padding(0.f, 0.f, 7.f, 0.f)[MakeRiveTypePill(Property.Type)] +
         SHorizontalBox::Slot().AutoWidth().VAlign(
             VAlign_Center)[SNew(STextBlock)
                                .Font(Font)
                                .Text(FText::FromString(Property.Name))];
}

void SetUpRow(
    FDetailWidgetRow& Row,
    TWeakPtr<FRiveFileEditor> WeakEditor,
    const FPropertyRow& Record,
    const FSlateFontInfo& Font)
{
  // Shown by rows whose file value has no Unreal object yet (artboards).
  FString FileValue;
  if (TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin())
  {
    GetOriginalValue(*Pinned, Record, FileValue);
  }
  if (IsResettable(Record.Property.Type))
  {
    Row.OverrideResetToDefault(FResetToDefaultOverride::Create(
        TAttribute<bool>::CreateLambda(
            [WeakEditor, Record]() { return IsEdited(WeakEditor, Record); }),
        FSimpleDelegate::CreateLambda(
            [WeakEditor, Record]() { ResetValue(WeakEditor, Record); })));
  }
  Row.FilterString(FText::FromString(Record.Property.Name))
      .NameContent()[MakeNameWidget(Record.Property, Font)]
      .ValueContent()
      .MinDesiredWidth(170.f)[MakeValueWidget(
          WeakEditor,
          Record.ViewModel,
          Record.Property,
          FileValue,
          Font)];
}

FDetailWidgetRow& AddRow(IDetailCategoryBuilder& Category, const FString& Name)
{
  return Category.AddCustomRow(FText::FromString(Name));
}

FDetailWidgetRow& AddRow(IDetailGroup& Group, const FString&)
{
  return Group.AddWidgetRow();
}

IDetailGroup& AddGroup(IDetailCategoryBuilder& Category, const FString& Name)
{
  return Category.AddGroup(
      FName(*Name),
      FText::FromString(Name),
      /*bForAdvanced=*/false,
      /*bStartExpanded=*/true);
}

IDetailGroup& AddGroup(IDetailGroup& Group, const FString& Name)
{
  return Group.AddGroup(
      FName(*Name),
      FText::FromString(Name),
      /*bInStartExpanded=*/true);
}

TSharedRef<SWidget> MakeMutedText(
    const FSlateFontInfo& Font,
    TAttribute<FText> Text)
{
  return SNew(STextBlock)
      .Font(Font)
      .ColorAndOpacity(FSlateColor::UseSubduedForeground())
      .Text(MoveTemp(Text));
}

// A view model instance already open on the path from the root: the same
// object, or the same named instance (each reference makes a new object).
struct FOpenInstance
{
  const URiveViewModel* ViewModel;
  FString Key;
};

FString MakeInstanceKey(const FString& ViewModelName, const FString& Instance)
{
  // Blank and unnamed instances aren't shared, so they only match by object.
  return Instance.IsEmpty() || IsBlankInstance(Instance)
             ? FString()
             : ViewModelName + TEXT("/") + Instance;
}

bool IsOpen(
    const TArray<FOpenInstance>& Path,
    const URiveViewModel* ViewModel,
    const FString& Key)
{
  return Path.ContainsByPredicate([&](const FOpenInstance& Open) {
    return Open.ViewModel == ViewModel || (!Key.IsEmpty() && Open.Key == Key);
  });
}

template <typename FParent>
void AddPropertyRows(
    FParent& Parent,
    TWeakPtr<FRiveFileEditor> WeakEditor,
    URiveViewModel* ViewModel,
    const FString& ViewModelName,
    const FString& InstanceName,
    const FString& DisplayPath,
    const FSlateFontInfo& Font,
    TArray<FPropertyRow>& AllRows,
    TArray<FOpenInstance>& Path,
    bool bReadOnly = false);

// The Add menu for a list: the instances of the view models already in it,
// or of every view model when it's empty, plus each one's --Blank--.
TSharedRef<SWidget> MakeAddListItemMenu(
    TWeakPtr<FRiveFileEditor> WeakEditor,
    TWeakObjectPtr<URiveViewModel> WeakOwner,
    const FString& ListName)
{
  FMenuBuilder Menu(true, nullptr);
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  if (!Pinned || !WeakOwner.IsValid())
  {
    return Menu.MakeWidget();
  }
  TArray<FString> Types;
  if (const FRiveFileEditor::FPreviewList* List = Pinned->GetPreviewList(
          WeakOwner.Get(),
          ListName))
  {
    for (const FRiveFileEditor::FPreviewListItem& Item : List->Items)
    {
      if (!Item.ViewModelName.IsEmpty())
      {
        Types.AddUnique(Item.ViewModelName);
      }
    }
  }
  if (Types.IsEmpty())
  {
    Types = Pinned->GetViewModelNames();
  }
  for (const FString& Type : Types)
  {
    const FViewModelDefinition* Definition = Pinned->GetViewModelDefinition(
        Type);
    if (!Definition)
    {
      continue;
    }
    TArray<FString> Instances = Definition->InstanceNames;
    Instances.Add(GViewModelInstanceBlankName.ToString());
    Menu.BeginSection(NAME_None, FText::FromString(Type));
    for (const FString& Instance : Instances)
    {
      Menu.AddMenuEntry(
          FText::FromString(Instance),
          FText::Format(
              LOCTEXT("AddListItemTip", "Add a new {0} instance to {1}"),
              FText::FromString(Type),
              FText::FromString(ListName)),
          FSlateIcon(),
          FUIAction(FExecuteAction::CreateLambda(
              [WeakEditor, WeakOwner, ListName, Type, Instance]() {
                TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                if (P && WeakOwner.IsValid())
                {
                  P->AddPreviewListItem(
                      WeakOwner.Get(),
                      ListName,
                      Type,
                      Instance);
                }
              })));
    }
    Menu.EndSection();
  }
  return Menu.MakeWidget();
}

// A list: its size with add and remove-all, then a group per item that
// expands to the item's properties. Items added here are edited; the file's
// are view-only, as is everything inside a view-only item (bReadOnly). The
// items are read through the command queue, so the first pass shows a
// placeholder and the tab refreshes once they arrive.
template <typename FParent>
void AddListRows(
    FParent& Parent,
    TWeakPtr<FRiveFileEditor> WeakEditor,
    URiveViewModel* Owner,
    const FString& OwnerPath,
    const FRivePropertyData& Property,
    const FSlateFontInfo& Font,
    TArray<FPropertyRow>& AllRows,
    TArray<FOpenInstance>& Path,
    bool bReadOnly)
{
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  const FString ListName = Property.Name;
  TWeakObjectPtr<URiveViewModel> WeakOwner = Owner;
  IDetailGroup& Group = AddGroup(Parent, ListName);
  Group.HeaderRow()
      .FilterString(FText::FromString(ListName))
      .NameContent()[MakeNameWidget(Property, Font)]
      .ValueContent()
      .MinDesiredWidth(170.f)
          [SNew(SHorizontalBox) +
           SHorizontalBox::Slot().AutoWidth().VAlign(
               VAlign_Center)[MakeMutedText(
               Font,
               TAttribute<FText>::CreateLambda([WeakOwner, ListName]() {
                 int32 Size = 0;
                 if (WeakOwner.IsValid())
                 {
                   WeakOwner->GetListSize(ListName, Size);
                 }
                 return FText::Format(
                     LOCTEXT("ListSize", "{0} Array elements"),
                     FText::AsNumber(Size));
               }))] +
           SHorizontalBox::Slot()
               .AutoWidth()
               .VAlign(VAlign_Center)
               .Padding(6.f, 0.f, 0.f, 0.f)
                   [SNew(SComboButton)
                        .Visibility(
                            bReadOnly ? EVisibility::Collapsed
                                      : EVisibility::Visible)
                        .HasDownArrow(false)
                        .ContentPadding(FMargin(2.f))
                        .ButtonStyle(FAppStyle::Get(), "SimpleButton")
                        .ToolTipText(LOCTEXT("AddListItem", "Add an item"))
                        .OnGetMenuContent_Lambda(
                            [WeakEditor, WeakOwner, ListName]() {
                              return MakeAddListItemMenu(
                                  WeakEditor,
                                  WeakOwner,
                                  ListName);
                            })
                        .ButtonContent()
                            [SNew(SImage)
                                 .Image(FAppStyle::GetBrush("Icons.PlusCircle"))
                                 .ColorAndOpacity(
                                     FSlateColor::UseForeground())]] +
           SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
               [bReadOnly ? SNullWidget::NullWidget
                          : PropertyCustomizationHelpers::MakeEmptyButton(
                                FSimpleDelegate::CreateLambda(
                                    [WeakEditor, WeakOwner, ListName]() {
                                      TSharedPtr<FRiveFileEditor>
                                          P = WeakEditor.Pin();
                                      if (P && WeakOwner.IsValid())
                                      {
                                        P->ClearPreviewList(
                                            WeakOwner.Get(),
                                            ListName);
                                      }
                                    }),
                                LOCTEXT("ClearList", "Remove all items"))]];

  const FRiveFileEditor::FPreviewList* List = Pinned ? Pinned->GetPreviewList(
                                                           Owner,
                                                           ListName)
                                                     : nullptr;
  if (!List)
  {
    Group.AddWidgetRow().NameContent()[MakeMutedText(
        Font,
        LOCTEXT("ReadingList", "Reading items..."))];
    return;
  }
  // Copies: an item's rows can read a nested list, which adds to the editor's
  // list map and can move this list's storage.
  const TArray<FRiveFileEditor::FPreviewListItem> Items = List->Items;
  const TArray<TStrongObjectPtr<URiveViewModel>> ViewModels = List->ViewModels;
  const TArray<bool> Editable = List->Editable;
  for (int32 Index = 0; Index < Items.Num(); ++Index)
  {
    // Only items added in this editor can be edited; the file's are shown.
    const bool bItemReadOnly = bReadOnly || !Editable.IsValidIndex(Index) ||
                               !Editable[Index];
    const FRiveFileEditor::FPreviewListItem& Item = Items[Index];
    URiveViewModel* ItemViewModel = ViewModels.IsValidIndex(Index)
                                        ? ViewModels[Index].Get()
                                        : nullptr;
    const FString Key = MakeInstanceKey(Item.ViewModelName, Item.InstanceName);
    const bool bShownAbove = ItemViewModel && IsOpen(Path, ItemViewModel, Key);
    FText Label = Item.ViewModelName.IsEmpty()
                      ? LOCTEXT("EmptyListItem", "None")
                  : Item.InstanceName.IsEmpty()
                      ? FText::FromString(Item.ViewModelName)
                      : FText::Format(
                            LOCTEXT("ListItemLabel", "{0}: {1}"),
                            FText::FromString(Item.ViewModelName),
                            FText::FromString(Item.InstanceName));
    if (bShownAbove)
    {
      Label = FText::Format(
          LOCTEXT("ListItemShownAbove", "{0} (shown above)"),
          Label);
    }
    else if (bItemReadOnly && !bReadOnly)
    {
      Label = FText::Format(
          LOCTEXT("ListItemViewOnly", "{0} (view only)"),
          Label);
    }
    IDetailGroup& ItemGroup = AddGroup(
        Group,
        FString::Printf(TEXT("%s_%d"), *ListName, Index));
    ItemGroup.HeaderRow()
        .NameContent()[SNew(STextBlock)
                           .Font(Font)
                           .Text(FText::Format(
                               LOCTEXT("ListIndex", "Index [ {0} ]"),
                               FText::AsNumber(Index)))]
        .ValueContent()
        .MinDesiredWidth(170.f)
            [SNew(SHorizontalBox) +
             SHorizontalBox::Slot().AutoWidth().VAlign(
                 VAlign_Center)[MakeMutedText(Font, Label)] +
             SHorizontalBox::Slot()
                 .AutoWidth()
                 .VAlign(VAlign_Center)
                 .Padding(6.f, 0.f, 0.f, 0.f)
                     [bReadOnly
                          ? SNullWidget::NullWidget
                          // The same menu UE gives a set or map element:
                          // the item drop-down with only Delete in it.
                          : PropertyCustomizationHelpers::
                                MakeInsertDeleteDuplicateButton(
                                    FExecuteAction(),
                                    FExecuteAction::CreateLambda([WeakEditor,
                                                                  WeakOwner,
                                                                  ListName,
                                                                  Index]() {
                                      TSharedPtr<FRiveFileEditor>
                                          P = WeakEditor.Pin();
                                      if (P && WeakOwner.IsValid())
                                      {
                                        P->RemovePreviewListItem(
                                            WeakOwner.Get(),
                                            ListName,
                                            Index);
                                      }
                                    }),
                                    FExecuteAction())]];
    if (!ItemViewModel || bShownAbove)
    {
      continue;
    }
    Path.Add({ItemViewModel, Key});
    // An item with no instance name was made blank (--Blank-- here, or by
    // Rive), so its rows reset to the blank values.
    AddPropertyRows(
        ItemGroup,
        WeakEditor,
        ItemViewModel,
        Item.ViewModelName,
        Item.InstanceName.IsEmpty() ? GViewModelInstanceBlankName.ToString()
                                    : Item.InstanceName,
        FString::Printf(TEXT("%s.%s[%d]"), *OwnerPath, *ListName, Index),
        Font,
        AllRows,
        Path,
        bItemReadOnly);
    Path.Pop();
  }
}

// Adds a row per property of the view model, recording each in AllRows for
// reset all. A nested view model becomes a group of its own properties,
// edited through the instance the parent references, unless that instance is
// already open above it: then a plain row says so, which ends a loop.
template <typename FParent>
void AddPropertyRows(
    FParent& Parent,
    TWeakPtr<FRiveFileEditor> WeakEditor,
    URiveViewModel* ViewModel,
    const FString& ViewModelName,
    const FString& InstanceName,
    const FString& DisplayPath,
    const FSlateFontInfo& Font,
    TArray<FPropertyRow>& AllRows,
    TArray<FOpenInstance>& Path,
    bool bReadOnly)
{
  TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
  const FViewModelDefinition* Definition = Pinned
                                               ? Pinned->GetViewModelDefinition(
                                                     ViewModelName)
                                               : nullptr;
  if (!Definition || !ViewModel)
  {
    return;
  }
  if (TSharedPtr<FRiveBindingLog> Log = Pinned->GetBindingLog())
  {
    Log->Watch(
        ViewModel,
        DisplayPath,
        MakeInstanceKey(ViewModelName, InstanceName),
        Definition->PropertyDefinitions);
  }
  for (const FRivePropertyData& Property : Definition->PropertyDefinitions)
  {
    const FPropertyRow Record{ViewModel, ViewModelName, InstanceName, Property};
    URiveViewModel* Nested = nullptr;
    if (Property.Type == ERiveDataType::ViewModel &&
        (!ViewModel->GetViewModelValue(Property.Name, Nested) || !Nested))
    {
      AddRow(Parent, Property.Name)
          .FilterString(FText::FromString(Property.Name))
          .NameContent()[MakeNameWidget(Property, Font)]
          .ValueContent()[SNew(STextBlock)
                              .Font(Font)
                              .ColorAndOpacity(
                                  FSlateColor::UseSubduedForeground())
                              .Text(LOCTEXT("NoInstance", "None"))];
      continue;
    }
    if (Property.Type == ERiveDataType::ViewModel)
    {
      const FString NestedInstance = GetNestedInstanceName(*Pinned, Record);
      const FString Key = MakeInstanceKey(Property.MetaData, NestedInstance);
      if (IsOpen(Path, Nested, Key))
      {
        AddRow(Parent, Property.Name)
            .FilterString(FText::FromString(Property.Name))
            .NameContent()[MakeNameWidget(Property, Font)]
            .ValueContent()[SNew(STextBlock)
                                .Font(Font)
                                .ColorAndOpacity(
                                    FSlateColor::UseSubduedForeground())
                                .Text(FText::Format(
                                    LOCTEXT(
                                        "InstanceShownAbove",
                                        "{0}: {1} (shown above)"),
                                    FText::FromString(Property.MetaData),
                                    FText::FromString(NestedInstance)))];
        continue;
      }
      IDetailGroup& Group = AddGroup(Parent, Property.Name);
      Group.HeaderRow()
          .FilterString(FText::FromString(Property.Name))
          .NameContent()[MakeNameWidget(Property, Font)]
          .ValueContent()[SNew(STextBlock)
                              .Font(Font)
                              .ColorAndOpacity(
                                  FSlateColor::UseSubduedForeground())
                              .Text(FText::FromString(Property.MetaData))];
      Path.Add({Nested, Key});
      AddPropertyRows(
          Group,
          WeakEditor,
          Nested,
          Property.MetaData,
          NestedInstance,
          DisplayPath + TEXT(".") + Property.Name,
          Font,
          AllRows,
          Path,
          bReadOnly);
      Path.Pop();
      continue;
    }
    if (Property.Type == ERiveDataType::List)
    {
      AddListRows(
          Parent,
          WeakEditor,
          ViewModel,
          DisplayPath,
          Property,
          Font,
          AllRows,
          Path,
          bReadOnly);
      continue;
    }
    FDetailWidgetRow& Row = AddRow(Parent, Property.Name);
    SetUpRow(Row, WeakEditor, Record, Font);
    if (bReadOnly)
    {
      // Shown, not edited, and left out of reset all.
      Row.IsEnabled(false);
    }
    else
    {
      AllRows.Add(Record);
    }
  }
}

} // namespace RiveViewModelDetailsPrivate

TSharedRef<IDetailCustomization> FRiveViewModelDetails::MakeInstance(
    TWeakPtr<FRiveFileEditor> InEditor)
{
  return MakeShareable(new FRiveViewModelDetails(MoveTemp(InEditor)));
}

void FRiveViewModelDetails::CustomizeDetails(
    IDetailLayoutBuilder& DetailBuilder)
{
  using namespace RiveViewModelDetailsPrivate;

  // The generated properties are replaced by the rows below.
  TArray<FName> CategoryNames;
  DetailBuilder.GetCategoryNames(CategoryNames);
  for (const FName& CategoryName : CategoryNames)
  {
    DetailBuilder.HideCategory(CategoryName);
  }

  TSharedPtr<FRiveFileEditor> PinnedEditor = Editor.Pin();
  const FViewModelDefinition*
      Definition = PinnedEditor ? PinnedEditor->GetPreviewViewModelDefinition()
                                : nullptr;
  if (!Definition)
  {
    return;
  }

  TArray<TWeakObjectPtr<UObject>> Objects;
  DetailBuilder.GetObjectsBeingCustomized(Objects);
  TWeakObjectPtr<URiveViewModel> WeakViewModel = Objects.Num() == 1
                                                     ? Cast<URiveViewModel>(
                                                           Objects[0].Get())
                                                     : nullptr;
  const FSlateFontInfo Font = DetailBuilder.GetDetailFont();
  TWeakPtr<FRiveFileEditor> WeakEditor = Editor;
  // Every editable row, nested ones included, for reset all. Filled below.
  TSharedRef<TArray<FPropertyRow>> AllRows = MakeShared<TArray<FPropertyRow>>();

  // Fixed ids, unlike the labels: a view model named Binding, or after a
  // generated category hidden above, would otherwise share its section.
  IDetailCategoryBuilder& Binding = DetailBuilder.EditCategory(
      "RiveViewModelTabBinding",
      LOCTEXT("BindingCategory", "Binding"));
  Binding.AddCustomRow(LOCTEXT("PreviewInstanceRow", "Preview Instance"))
      .NameContent()[SNew(STextBlock)
                         .Font(Font)
                         .Text(
                             LOCTEXT("PreviewInstanceRow", "Preview Instance"))]
      .ValueContent()
      .MinDesiredWidth(170.f)
          [SNew(SComboButton)
               .OnGetMenuContent_Lambda([WeakEditor]() -> TSharedRef<SWidget> {
                 FMenuBuilder MenuBuilder(true, nullptr);
                 TSharedPtr<FRiveFileEditor> Pinned = WeakEditor.Pin();
                 if (!Pinned)
                 {
                   return MenuBuilder.MakeWidget();
                 }
                 const FString Default = Pinned->GetDefaultInstanceName();
                 for (const FString& Name : Pinned->GetPreviewInstanceChoices())
                 {
                   const FText Label = Name == Default
                                           ? FText::Format(
                                                 LOCTEXT(
                                                     "DefaultInstance",
                                                     "{0} (default)"),
                                                 FText::FromString(Name))
                                           : FText::FromString(Name);
                   MenuBuilder.AddMenuEntry(
                       Label,
                       FText::GetEmpty(),
                       FSlateIcon(),
                       FUIAction(
                           FExecuteAction::CreateLambda([WeakEditor, Name]() {
                             if (TSharedPtr<FRiveFileEditor> P = WeakEditor
                                                                     .Pin())
                             {
                               P->SelectPreviewInstance(Name);
                             }
                           }),
                           FCanExecuteAction(),
                           FIsActionChecked::CreateLambda([WeakEditor, Name]() {
                             TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                             return P && P->GetPreviewInstanceName() == Name;
                           })),
                       NAME_None,
                       EUserInterfaceActionType::RadioButton);
                 }
                 return MenuBuilder.MakeWidget();
               })
               .ButtonContent()
                   [SNew(SHorizontalBox) +
                    SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
                        [SNew(STextBlock)
                             .Font(Font)
                             .Text_Lambda([WeakEditor]() {
                               TSharedPtr<FRiveFileEditor> P = WeakEditor.Pin();
                               return P ? FText::FromString(
                                              P->GetPreviewInstanceName())
                                        : FText::GetEmpty();
                             })] +
                    SHorizontalBox::Slot()
                        .AutoWidth()
                        .VAlign(VAlign_Center)
                        .Padding(6.f, 0.f, 0.f, 0.f)
                            [SNew(STextBlock)
                                 .Font(IDetailLayoutBuilder::
                                           GetDetailFontItalic())
                                 .ColorAndOpacity(
                                     FSlateColor::UseSubduedForeground())
                                 .Text(LOCTEXT("DefaultTag", "default"))
                                 .Visibility_Lambda([WeakEditor]() {
                                   TSharedPtr<FRiveFileEditor> P = WeakEditor
                                                                       .Pin();
                                   return P && P->GetPreviewInstanceName() ==
                                                      P->GetDefaultInstanceName()
                                              ? EVisibility::Visible
                                              : EVisibility::Collapsed;
                                 })]]]
      // On this row the reset arrow resets every edited value, nested ones
      // included.
      .OverrideResetToDefault(FResetToDefaultOverride::Create(
          TAttribute<bool>::CreateLambda([WeakEditor, AllRows]() {
            return AllRows->ContainsByPredicate([&](const FPropertyRow& Row) {
              return IsEdited(WeakEditor, Row);
            });
          }),
          FSimpleDelegate::CreateLambda([WeakEditor, AllRows]() {
            // One Binding Log line for all of them.
            const FRiveBindingLog::FScopedEdit Edit(
                GetLog(WeakEditor),
                TEXT("Reset"));
            for (const FPropertyRow& Row : *AllRows)
            {
              if (IsEdited(WeakEditor, Row))
              {
                ResetValue(WeakEditor, Row);
              }
            }
          })));

  IDetailCategoryBuilder& Properties = DetailBuilder.EditCategory(
      "RiveViewModelTabProperties",
      FText::FromString(Definition->Name));
  TArray<FOpenInstance> Path{
      {WeakViewModel.Get(),
       MakeInstanceKey(
           Definition->Name,
           PinnedEditor->GetPreviewInstanceName())}};
  AddPropertyRows(
      Properties,
      WeakEditor,
      WeakViewModel.Get(),
      Definition->Name,
      PinnedEditor->GetPreviewInstanceName(),
      Definition->Name,
      Font,
      *AllRows,
      Path);
}

#undef LOCTEXT_NAMESPACE
