// Copyright 2024-2026 Rive, Inc. All rights reserved.

#include "SRiveViewModelMigrationDialog.h"

#include "ContentBrowserModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "Rive/RiveFile.h"
#include "Styling/AppStyle.h"
#include "Styling/StyleColors.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "IContentBrowserSingleton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "RiveViewModelMigrationDialog"

void SRiveViewModelMigrationDialog::Construct(const FArguments& InArgs)
{
  Plan = InArgs._Plan;
  Window = InArgs._Window;
  Problems = Plan->Validate();

  TSharedRef<SVerticalBox> Sections = SNew(SVerticalBox);
  for (int32 Index = 0; Index < Plan->Files.Num(); ++Index)
  {
    Sections->AddSlot().AutoHeight().Padding(
        0.f,
        0.f,
        0.f,
        12.f)[MakeFileSection(Index)];
  }

  TArray<FString> Referencers;
  for (const FName& Package : Plan->ReferencingPackages)
  {
    Referencers.Add(Package.ToString());
  }
  Sections->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[MakeSection(
      LOCTEXT(
          "Referencers",
          "Assets that use these types. They are updated and saved:"),
      Referencers,
      LOCTEXT("NoReferencers", "None found."))];

  TArray<FString> Calls;
  for (const FRiveViewModelMigrationPlan::FTriggerCall& Call :
       Plan->TriggerCalls)
  {
    Calls.Add(FString::Printf(
        TEXT("%s (%s): replace Call %s with Fire %s"),
        *Call.Blueprint,
        *Call.Graph,
        *Call.Trigger,
        *Call.Trigger));
  }
  Sections->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[MakeSection(
      LOCTEXT(
          "TriggerCalls",
          "Needs fixing by hand. Schema triggers are fired with their Fire "
          "function, so these Call nodes will not compile:"),
      Calls,
      LOCTEXT("NoTriggerCalls", "Nothing."))];

  Sections->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
      [SNew(STextBlock)
           .AutoWrapText(true)
           .Text(FText::Format(
               LOCTEXT(
                   "Redirects",
                   "Added to [CoreRedirects] in {0}, so assets that are not "
                   "resaved still load:"),
               FText::FromString(
                   FRiveViewModelMigration::GetDefaultConfigFile())))];
  Sections->AddSlot().AutoHeight()
      [SNew(SMultiLineEditableTextBox)
           .IsReadOnly(true)
           .AutoWrapText(false)
           .Text(this, &SRiveViewModelMigrationDialog::GetRedirectText)];

  ChildSlot
      [SNew(SBorder)
           .BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
           .Padding(16.f)
               [SNew(SVerticalBox) +
                SVerticalBox::Slot().FillHeight(
                    1.f)[SNew(SScrollBox) + SScrollBox::Slot()[Sections]] +
                SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
                    [SNew(STextBlock)
                         .Text(LOCTEXT(
                             "OldAssets",
                             "The legacy Blueprints and enums:"))] +
                SVerticalBox::Slot().AutoHeight().Padding(8.f, 4.f)
                    [SNew(SCheckBox)
                         .Style(FAppStyle::Get(), "RadioButton")
                         .IsChecked_Lambda([this]() {
                           return bDeleteLegacyAssets
                                      ? ECheckBoxState::Unchecked
                                      : ECheckBoxState::Checked;
                         })
                         .OnCheckStateChanged_Lambda([this](ECheckBoxState) {
                           bDeleteLegacyAssets = false;
                         })[SNew(STextBlock)
                                .Text(LOCTEXT(
                                    "KeepLegacy",
                                    "Keep them, unlinked from the file."))]] +
                SVerticalBox::Slot().AutoHeight().Padding(8.f, 4.f)
                    [SNew(SCheckBox)
                         .Style(FAppStyle::Get(), "RadioButton")
                         .IsChecked_Lambda([this]() {
                           return bDeleteLegacyAssets
                                      ? ECheckBoxState::Checked
                                      : ECheckBoxState::Unchecked;
                         })
                         .OnCheckStateChanged_Lambda([this](ECheckBoxState) {
                           bDeleteLegacyAssets = true;
                         })[SNew(STextBlock)
                                .Text(LOCTEXT(
                                    "DeleteLegacy",
                                    "Delete them, and redirect their packages "
                                    "to the new ones."))]] +
                SVerticalBox::Slot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)
                    [SNew(STextBlock)
                         .AutoWrapText(true)
                         .Visibility_Lambda([this]() {
                           return bDeleteLegacyAssets ? EVisibility::Collapsed
                                                      : EVisibility::Visible;
                         })
                         .Text(LOCTEXT(
                             "KeepLegacyNote",
                             "Once you are happy with the conversion, remove "
                             "them with Clean Legacy Classes in the file's "
                             "right-click menu. It deletes them and adds the "
                             "package redirects."))] +
                SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
                    [SNew(STextBlock)
                         .AutoWrapText(true)
                         .ColorAndOpacity(FStyleColors::Error)
                         .Visibility_Lambda([this]() {
                           return Problems.IsEmpty() ? EVisibility::Collapsed
                                                     : EVisibility::Visible;
                         })
                         .Text_Lambda([this]() {
                           return FText::FromString(
                               FString::Join(Problems, TEXT("\n")));
                         })] +
                SVerticalBox::Slot()
                    .AutoHeight()
                    .HAlign(HAlign_Right)
                    .Padding(0.f, 12.f, 0.f, 0.f)
                        [SNew(SHorizontalBox) +
                         SHorizontalBox::Slot()
                             .AutoWidth()
                             .Padding(0.f, 0.f, 8.f, 0.f)
                                 [SNew(SButton)
                                      .ButtonStyle(
                                          FAppStyle::Get(),
                                          "PrimaryButton")
                                      .IsEnabled_Lambda([this]() {
                                        return !Plan->Files.IsEmpty() &&
                                               Problems.IsEmpty();
                                      })
                                      .Text(LOCTEXT("Convert", "Convert"))
                                      .OnClicked(
                                          this,
                                          &SRiveViewModelMigrationDialog::Close,
                                          true)] +
                         SHorizontalBox::Slot().AutoWidth()
                             [SNew(SButton)
                                  .Text(LOCTEXT("Cancel", "Cancel"))
                                  .OnClicked(
                                      this,
                                      &SRiveViewModelMigrationDialog::Close,
                                      false)]]]];
}

TSharedRef<SWidget> SRiveViewModelMigrationDialog::MakeFileSection(
    int32 FileIndex)
{
  const FRiveViewModelMigrationPlan::FFile& File = Plan->Files[FileIndex];
  TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
  Box->AddSlot().AutoHeight().Padding(
      0.f,
      0.f,
      0.f,
      4.f)[SNew(STextBlock)
               .Font(FAppStyle::GetFontStyle("NormalFontBold"))
               .Text(FText::FromString(GetPathNameSafe(File.File.Get())))];
  Box->AddSlot().AutoHeight().Padding(12.f, 0.f, 0.f, 4.f)
      [SNew(SHorizontalBox) +
       SHorizontalBox::Slot()
           .AutoWidth()
           .VAlign(VAlign_Center)
           .Padding(0.f, 0.f, 8.f, 0.f)
               [SNew(STextBlock)
                    .Text(LOCTEXT("SchemaFolder", "Save schemas to"))] +
       SHorizontalBox::Slot().AutoWidth()
           [SNew(SComboButton)
                .ToolTipText(LOCTEXT(
                    "SchemaFolderTip",
                    "The content folder the schemas and enums are created "
                    "in. Defaults to the file's folder."))
                .OnGetMenuContent(
                    this,
                    &SRiveViewModelMigrationDialog::MakeFolderPicker,
                    FileIndex)
                .ButtonContent()[SNew(STextBlock)
                                     .Text_Lambda([this, FileIndex]() {
                                       return FText::FromString(
                                           Plan->Files[FileIndex].SchemaFolder);
                                     })]]];

  for (int32 Index = 0; Index < File.Classes.Num(); ++Index)
  {
    Box->AddSlot().AutoHeight().Padding(12.f, 2.f)[MakeNameRow(
        FText::FromString(File.Classes[Index].ViewModelName),
        FileIndex,
        Index,
        false)];
    Box->AddSlot().AutoHeight().Padding(
        24.f,
        0.f)[SNew(STextBlock)
                 .AutoWrapText(true)
                 .Visibility_Lambda([this, FileIndex, Index]() {
                   return Plan->Files[FileIndex]
                                  .Classes[Index]
                                  .RenamedProperties.IsEmpty()
                              ? EVisibility::Collapsed
                              : EVisibility::Visible;
                 })
                 .Text_Lambda([this, FileIndex, Index]() {
                   TArray<FString> Lines;
                   for (const TPair<FName, FName>& Rename :
                        Plan->Files[FileIndex].Classes[Index].RenamedProperties)
                   {
                     Lines.Add(FString::Printf(
                         TEXT("property %s is renamed %s"),
                         *Rename.Key.ToString(),
                         *Rename.Value.ToString()));
                   }
                   return FText::FromString(FString::Join(Lines, TEXT("\n")));
                 })];
  }
  for (int32 Index = 0; Index < File.Enums.Num(); ++Index)
  {
    Box->AddSlot().AutoHeight().Padding(12.f, 2.f)[MakeNameRow(
        FText::Format(
            LOCTEXT("EnumLabel", "Enum {0}"),
            FText::FromString(File.Enums[Index].EnumName)),
        FileIndex,
        Index,
        true)];
  }
  for (const FString& Missing : File.MissingViewModels)
  {
    Box->AddSlot().AutoHeight().Padding(
        12.f,
        2.f)[SNew(STextBlock)
                 .AutoWrapText(true)
                 .Text(FText::Format(
                     LOCTEXT(
                         "Missing",
                         "{0} is no longer in the file (or its Blueprint is "
                         "missing) and is not converted"),
                     FText::FromString(Missing)))];
  }
  return Box;
}

TSharedRef<SWidget> SRiveViewModelMigrationDialog::MakeNameRow(
    const FText& Label,
    int32 FileIndex,
    int32 ItemIndex,
    bool bEnum)
{
  const FRiveViewModelMigrationPlan::FFile& File = Plan->Files[FileIndex];
  const FString& AssetName = bEnum ? File.Enums[ItemIndex].AssetName
                                   : File.Classes[ItemIndex].AssetName;
  return SNew(SHorizontalBox) +
         SHorizontalBox::Slot().AutoWidth().VAlign(
             VAlign_Center)[SNew(SBox).MinDesiredWidth(
             240.f)[SNew(STextBlock).Text(Label)]] +
         SHorizontalBox::Slot()
             .AutoWidth()
             .VAlign(VAlign_Center)
             .Padding(
                 8.f,
                 0.f)[SNew(STextBlock).Text(FText::FromString(TEXT("→")))] +
         SHorizontalBox::Slot().FillWidth(1.f).MaxWidth(360.f)
             [SNew(SEditableTextBox)
                  .Text(FText::FromString(AssetName))
                  .ToolTipText(LOCTEXT(
                      "AssetNameTip",
                      "The new asset's name. Defaults to the name an import "
                      "would give it."))
                  .OnTextChanged(
                      this,
                      &SRiveViewModelMigrationDialog::SetAssetName,
                      FileIndex,
                      ItemIndex,
                      bEnum)];
}

void SRiveViewModelMigrationDialog::SetAssetName(
    const FText& Name,
    int32 FileIndex,
    int32 ItemIndex,
    bool bEnum)
{
  FRiveViewModelMigrationPlan::FFile& File = Plan->Files[FileIndex];
  FString& AssetName = bEnum ? File.Enums[ItemIndex].AssetName
                             : File.Classes[ItemIndex].AssetName;
  AssetName = Name.ToString().TrimStartAndEnd();
  File.UpdatePackages();
  Problems = Plan->Validate();
}

TSharedRef<SWidget> SRiveViewModelMigrationDialog::MakeFolderPicker(
    int32 FileIndex)
{
  FPathPickerConfig Config;
  Config.DefaultPath = Plan->Files[FileIndex].SchemaFolder;
  Config.bAllowReadOnlyFolders = false;
  Config.OnPathSelected = FOnPathSelected::CreateSP(
      this,
      &SRiveViewModelMigrationDialog::SetFolder,
      FileIndex);
  FContentBrowserModule&
      ContentBrowser = FModuleManager::LoadModuleChecked<FContentBrowserModule>(
          "ContentBrowser");
  return SNew(SBox).WidthOverride(320.f).HeightOverride(
      400.f)[ContentBrowser.Get().CreatePathPicker(Config)];
}

void SRiveViewModelMigrationDialog::SetFolder(
    const FString& Folder,
    int32 FileIndex)
{
  if (Folder.IsEmpty())
  {
    return;
  }
  Plan->Files[FileIndex].SetSchemaFolder(Folder);
  Problems = Plan->Validate();
  FSlateApplication::Get().DismissAllMenus();
}

TSharedRef<SWidget> SRiveViewModelMigrationDialog::MakeSection(
    const FText& Title,
    const TArray<FString>& Lines,
    const FText& Empty)
{
  TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
  Box->AddSlot().AutoHeight().Padding(
      0.f,
      0.f,
      0.f,
      4.f)[SNew(STextBlock)
               .AutoWrapText(true)
               .Font(FAppStyle::GetFontStyle("NormalFontBold"))
               .Text(Title)];
  if (Lines.IsEmpty() && !Empty.IsEmpty())
  {
    Box->AddSlot().AutoHeight().Padding(
        12.f,
        0.f)[SNew(STextBlock).Text(Empty)];
  }
  for (const FString& Line : Lines)
  {
    Box->AddSlot().AutoHeight().Padding(
        12.f,
        0.f)[SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Line))];
  }
  return Box;
}

FText SRiveViewModelMigrationDialog::GetRedirectText() const
{
  return FText::FromString(
      FString::Join(Plan->GetRedirectLines(bDeleteLegacyAssets), TEXT("\n")));
}

FReply SRiveViewModelMigrationDialog::Close(bool bInConvert)
{
  bConvert = bInConvert;
  if (TSharedPtr<SWindow> Pinned = Window.Pin())
  {
    Pinned->RequestDestroyWindow();
  }
  return FReply::Handled();
}

bool SRiveViewModelMigrationDialog::Show(
    FRiveViewModelMigrationPlan& Plan,
    FRiveViewModelMigration::FOptions& InOutOptions)
{
  TSharedRef<SWindow> Window = SNew(SWindow)
                                   .Title(LOCTEXT(
                                       "Title",
                                       "Convert View Models to Schemas"))
                                   .ClientSize(FVector2D(900.f, 640.f))
                                   .SupportsMinimize(false)
                                   .SupportsMaximize(false);
  TSharedRef<SRiveViewModelMigrationDialog>
      Dialog = SNew(SRiveViewModelMigrationDialog).Plan(&Plan).Window(Window);
  Dialog->bDeleteLegacyAssets = InOutOptions.bDeleteLegacyAssets;
  Window->SetContent(Dialog);

  FSlateApplication::Get().AddModalWindow(
      Window,
      FGlobalTabmanager::Get()->GetRootWindow());

  InOutOptions.bDeleteLegacyAssets = Dialog->bDeleteLegacyAssets;
  return Dialog->bConvert;
}

#undef LOCTEXT_NAMESPACE
