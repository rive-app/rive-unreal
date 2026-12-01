// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "RiveViewModelSchemaDetailCustomization.h"

#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "IDetailGroup.h"
#include "Rive/RiveViewModelSchema.h"
#include "RivePropertyTypeDisplay.h"
#include "RiveViewModelSchemaGeneration.h"
#include "Styling/SlateStyleMacros.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "RiveViewModelSchemaDetailCustomization"

static FString GetTypeText(const FRivePropertyData& Property)
{
  switch (Property.Type)
  {
    case ERiveDataType::EnumType:
      return TEXT("Enum: ") + Property.MetaData;
    case ERiveDataType::ViewModel:
      return TEXT("View Model: ") + Property.MetaData;
    default:
      return RivePropertyTypeDisplay::GetText(Property.Type);
  }
}

static FString GetNameToolTip(
    const URiveViewModelSchema* Schema,
    const FRivePropertyData& Property)
{
  FString ToolTip = RivePropertyTypeDisplay::GetText(Property.Type) +
                    TEXT(" Property");
  const FName UnrealName = Schema->FindPropertyName(Property.Name);
  if (!UnrealName.IsNone() && UnrealName.ToString() != Property.Name)
  {
    ToolTip += TEXT("\nUnreal name: ") + UnrealName.ToString();
  }
  return ToolTip;
}

static void SetNestedPropertyTyped(
    TWeakObjectPtr<URiveViewModelSchema> WeakSchema,
    const FString& PropertyName,
    bool bTyped)
{
  URiveViewModelSchema* Schema = WeakSchema.Get();
  if (Schema == nullptr ||
      Schema->IsNestedPropertyTyped(PropertyName) == bTyped)
  {
    return;
  }
  Schema->Modify();
  Schema->SetNestedPropertyTyped(PropertyName, bTyped);
  FRiveViewModelSchemaGeneration::GenerateClass(Schema);
  Schema->MarkPackageDirty();
}

static TSharedRef<SWidget> MakeAnyViewModelCheckBox(
    TWeakObjectPtr<URiveViewModelSchema> WeakSchema,
    const FRivePropertyData& Property)
{
  const FString PropertyName = Property.Name;
  return SNew(SCheckBox)
      .IsChecked_Lambda([WeakSchema, PropertyName]() {
        const URiveViewModelSchema* Schema = WeakSchema.Get();
        return Schema != nullptr && !Schema->IsNestedPropertyTyped(PropertyName)
                   ? ECheckBoxState::Checked
                   : ECheckBoxState::Unchecked;
      })
      .OnCheckStateChanged_Lambda(
          [WeakSchema, PropertyName](ECheckBoxState State) {
            SetNestedPropertyTyped(
                WeakSchema,
                PropertyName,
                State != ECheckBoxState::Checked);
          })
      .ToolTipText(FText::Format(
          LOCTEXT(
              "AnyViewModelToolTip",
              "Generate this property and its setter as a plain Rive View "
              "Model instead of {0}, so it accepts any view model. Rive does "
              "not enforce nested view model types."),
          FText::FromString(Property.MetaData)))
          [SNew(STextBlock)
               .Font(DEFAULT_FONT("Regular", 8))
               .Text(LOCTEXT("AnyViewModel", "Any view model"))];
}

TSharedRef<IDetailCustomization> FRiveViewModelSchemaDetailCustomization::
    MakeInstance()
{
  return MakeShareable(new FRiveViewModelSchemaDetailCustomization);
}

void FRiveViewModelSchemaDetailCustomization::CustomizeDetails(
    IDetailLayoutBuilder& DetailBuilder)
{
  TArray<TWeakObjectPtr<URiveViewModelSchema>>
      Schemas = DetailBuilder
                    .GetObjectsOfTypeBeingCustomized<URiveViewModelSchema>();
  if (Schemas.Num() != 1 || !Schemas[0].IsValid())
  {
    return;
  }
  const TWeakObjectPtr<URiveViewModelSchema> WeakSchema = Schemas[0];
  const URiveViewModelSchema* Schema = WeakSchema.Get();

  for (const TCHAR* Hidden :
       {TEXT("Properties"),
        TEXT("PropertyNames"),
        TEXT("Enums"),
        TEXT("NestedSchemas")})
  {
    DetailBuilder.HideProperty(Hidden, URiveViewModelSchema::StaticClass());
  }

  IDetailCategoryBuilder& Category = DetailBuilder.EditCategory("Rive");
  IDetailGroup& PropertiesGroup = Category.AddGroup(
      TEXT("View Model Properties"),
      LOCTEXT("ViewModelProperties", "View Model Properties"));

  for (const FRivePropertyData& Property : Schema->GetProperties())
  {
    TSharedRef<SHorizontalBox>
        Value = SNew(SHorizontalBox) +
                SHorizontalBox::Slot()
                    .VAlign(VAlign_Center)
                    .AutoWidth()[SNew(STextBlock)
                                     .Font(DEFAULT_FONT("Regular", 8))
                                     .Text(FText::FromString(
                                         GetTypeText(Property)))];
    if (Property.Type == ERiveDataType::ViewModel)
    {
      Value->AddSlot()
          .VAlign(VAlign_Center)
          .Padding(10.f, 0.f)
          .AutoWidth()[MakeAnyViewModelCheckBox(WeakSchema, Property)];
    }

    PropertiesGroup.AddWidgetRow()
        .FilterString(FText::FromString(Property.Name))
        .NameContent()
            [SNew(SHorizontalBox) +
             SHorizontalBox::Slot()
                 .VAlign(VAlign_Center)
                 .AutoWidth()[SNew(STextBlock)
                                  .Font(FAppStyle::Get().GetFontStyle(
                                      "FontAwesome.11"))
                                  .Text(FText::FromString(
                                      RivePropertyTypeDisplay::GetIcon(
                                          Property.Type)))] +
             SHorizontalBox::Slot()
                 .VAlign(VAlign_Center)
                 .Padding(10.f, 0.f)
                 .AutoWidth()[SNew(STextBlock)
                                  .Font(DEFAULT_FONT("Regular", 8))
                                  .Text(FText::FromString(Property.Name))
                                  .ToolTipText(FText::FromString(
                                      GetNameToolTip(Schema, Property)))]]
        .ValueContent()
        .MinDesiredWidth(250.f)[Value];
  }
}

#undef LOCTEXT_NAMESPACE
