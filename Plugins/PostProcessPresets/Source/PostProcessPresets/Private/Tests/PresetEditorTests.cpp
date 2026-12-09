#if WITH_DEV_AUTOMATION_TESTS

#include "PresetCodec.h"
#include "PresetLibrary.h"
#include "PostProcessVolumeRegistry.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Docking/TabManager.h"
#include "ImageUtils.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "Internationalization/TextLocalizationManager.h"
#include "Materials/MaterialInterface.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
const TCHAR* SharedPresetName = TEXT("Studio – 阴天冷调");
const TCHAR* RenamedPresetName = TEXT("暖调 · 本地收藏");

FString GetIsolatedLibraryDirectory()
{
    FString LibraryDir;
    if (FParse::Param(FCommandLine::Get(), TEXT("PostProcessPresetsTestClipboard"))
        && FParse::Value(FCommandLine::Get(), TEXT("PostProcessPresetsDir="), LibraryDir)
        && !LibraryDir.IsEmpty() && !FPaths::IsRelative(LibraryDir))
    {
        return LibraryDir;
    }
    return {};
}

TSharedPtr<SWidget> FindPresetControl(const TSharedRef<SWidget>& Root, FName Tag)
{
    if (Root->GetTag() == Tag) { return Root; }
    FChildren* Children = Root->GetChildren();
    for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
    {
        if (auto Found = FindPresetControl(Children->GetChildAt(Index), Tag)) { return Found; }
    }
    return nullptr;
}

bool ContainsHan(const FString& Label)
{
    for (TCHAR Char : Label)
    {
        if (Char >= 0x3400 && Char <= 0x9fff) { return true; }
    }
    return false;
}

void CapturePresetPanel(FAutomationTestBase& Test, const TSharedRef<SWidget>& Content, const TCHAR* Language)
{
    FString ReportPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("ReportExportPath="), ReportPath)) { return; }
    TArray<FColor> Pixels;
    FIntVector Size;
    auto& Slate = FSlateApplication::Get();
    Slate.Tick(ESlateTickType::Widgets);
    if (!Test.TestTrue(TEXT("Read rendered preset panel"), Slate.TakeScreenshot(Content, Pixels, Size))) { return; }
    for (auto& Pixel : Pixels) { Pixel.A = 255; }
    TArray64<uint8> PNG;
    FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, PNG);
    const FString Output = FPaths::GetPath(ReportPath) / FString::Printf(TEXT("Panel-%s.png"), Language);
    Test.TestTrue(TEXT("Write panel screenshot"), FFileHelper::SaveArrayToFile(PNG, *Output));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPostProcessCodecTest, "PostProcessPresets.Codec",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPostProcessCodecTest::RunTest(const FString&)
{
    using namespace PPPresets;
    FPostProcessSettings Source;
    Source.bOverride_BloomIntensity = true;
    Source.BloomIntensity = 2.75f;
    Source.bOverride_AutoExposureBias = false;
    Source.AutoExposureBias = -1.25f;
    Source.bOverride_ColorSaturation = true;
    Source.ColorSaturation = FVector4(.45, .55, .65, .95);
    auto* Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
    auto* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/DefaultPostProcessMaterial.DefaultPostProcessMaterial"));
    if (!TestTrue(TEXT("Engine fixtures loaded"), Texture && Material)) { return false; }
    Source.ColorGradingLUT = Texture;
    Source.bOverride_ColorGradingLUT = true;
    Source.WeightedBlendables.Array.Emplace(.65f, Material);
    FPreset Preset, Decoded;
    FText Error;
    FString Json;
    if (!TestTrue(TEXT("Capture settings"), Capture(Source, SharedPresetName, Preset, Error))
        || !TestTrue(TEXT("Encode share text"), Encode(Preset, Json, Error))
        || !TestTrue(TEXT("Decode share text"), Decode(Json, Decoded, Error))) { return false; }
    TestEqual(TEXT("Unicode name survives sharing"), Decoded.Name, FString(SharedPresetName));
    TestTrue(TEXT("Both hard asset references listed"), Decoded.Dependencies.Contains(Texture->GetPathName())
        && Decoded.Dependencies.Contains(Material->GetPathName()));
    FPostProcessSettings Destination;
    TArray<FString> Missing, Unknown;
    if (!TestTrue(TEXT("Apply readable share data"), Apply(Decoded, Destination, Missing, Unknown, Error))) { return false; }
    TestTrue(TEXT("No missing or unsupported fields on this engine"), Missing.IsEmpty() && Unknown.IsEmpty());
    TestTrue(TEXT("Bloom value and enabled checkbox restored"), Destination.bOverride_BloomIntensity && Destination.BloomIntensity == 2.75f);
    TestTrue(TEXT("Disabled checkbox retains its authored value"), !Destination.bOverride_AutoExposureBias && Destination.AutoExposureBias == -1.25f);
    TestTrue(TEXT("Color vector restored"), Destination.ColorSaturation.Equals(Source.ColorSaturation, .0001));
    TestTrue(TEXT("LUT restored"), Destination.ColorGradingLUT == Texture && Destination.bOverride_ColorGradingLUT);
    TestTrue(TEXT("Material and weight restored"), Destination.WeightedBlendables.Array.Num() == 1
        && Destination.WeightedBlendables.Array[0].Object == Material && Destination.WeightedBlendables.Array[0].Weight == .65f);

    const FString MissingTexture = TEXT("/Game/PresetTestMissing/AbsentLut.AbsentLut");
    const FString MissingMaterial = TEXT("/Game/PresetTestMissing/AbsentMaterial.AbsentMaterial");
    FString Broken = Json.Replace(*Texture->GetPathName(), *MissingTexture).Replace(*Material->GetPathName(), *MissingMaterial);
    if (!TestTrue(TEXT("Missing assets still decode"), Decode(Broken, Decoded, Error))) { return false; }
    Decoded.Settings->SetNumberField(TEXT("FutureSettingForTest"), .5);
    Destination.bOverride_ColorGradingLUT = false;
    Destination.BloomIntensity = 0;
    Destination.WeightedBlendables.Array[0].Weight = .25f;
    if (!TestTrue(TEXT("Missing and future settings permit partial application"), Apply(Decoded, Destination, Missing, Unknown, Error))) { return false; }
    TestTrue(TEXT("Missing paths clearly identified"), Missing.Contains(MissingTexture) && Missing.Contains(MissingMaterial));
    TestTrue(TEXT("Unsupported future property reported"), Unknown.Contains(TEXT("FutureSettingForTest")));
    TestTrue(TEXT("Available numeric settings applied"), Destination.BloomIntensity == 2.75f);
    TestTrue(TEXT("Target LUT, override and blendables preserved"), Destination.ColorGradingLUT == Texture
        && !Destination.bOverride_ColorGradingLUT && Destination.WeightedBlendables.Array.Num() == 1
        && Destination.WeightedBlendables.Array[0].Weight == .25f);
    TestFalse(TEXT("Arbitrary clipboard prose rejected"), Decode(TEXT("paste me"), Decoded, Error));
    TestFalse(TEXT("Oversize clipboard rejected"), Decode(FString::ChrN(MaxPresetChars + 1, TEXT('a')), Decoded, Error));
    TestFalse(TEXT("Malformed scalar rejected"), Decode(TEXT("{\"format\":\"UE.PostProcessPreset\",\"version\":1,\"name\":\"bad\",\"settings\":{\"BloomIntensity\":\"many\"}}"), Decoded, Error));

    FPostProcessSettings CompactSource;
    CompactSource.bOverride_BloomIntensity = true;
    CompactSource.bOverride_AutoExposureBias = false;
    CompactSource.AutoExposureBias = -1.5f;
    FString Share;
    if (!TestTrue(TEXT("Create compact text for chat"), Capture(CompactSource, SharedPresetName, Preset, Error)
        && PackShare(Preset, Share, Error) && Decode(Share, Decoded, Error))) { return false; }
    TestTrue(TEXT("Simple share fits a 2,000-character message"), Share.Len() < 2000);
    AddInfo(FString::Printf(TEXT("Two-field shared preset is %d characters"), Share.Len()));
    Destination.bOverride_VignetteIntensity = true;
    Destination.bOverride_BloomIntensity = false;
    Destination.bOverride_AutoExposureBias = true;
    TestTrue(TEXT("Applying compact preset restores authored fields and clears previous overrides"),
        Apply(Decoded, Destination, Missing, Unknown, Error) && Destination.bOverride_BloomIntensity
        && Destination.BloomIntensity == CompactSource.BloomIntensity && !Destination.bOverride_VignetteIntensity
        && !Destination.bOverride_AutoExposureBias && Destination.AutoExposureBias == -1.5f);
    FPreset Sparse, Reordered;
    const FString SparseShare = TEXT(R"({"format":"UE.PostProcessPreset","version":1,"name":"v1","settings":{"BloomIntensity":2,"bOverride_BloomIntensity":true}})");
    const FString ReorderedShare = TEXT(R"({"format":"UE.PostProcessPreset","version":1,"name":"renamed","settings":{"bOverride_BloomIntensity":true,"BloomIntensity":2.0}})");
    if (!TestTrue(TEXT("Decode earlier partial presets"), Decode(SparseShare, Sparse, Error)
        && Decode(ReorderedShare, Reordered, Error))) { return false; }
    TestTrue(TEXT("Content matching ignores key order, number formatting and display name"), SameCfg(Sparse, Reordered));
    TestTrue(TEXT("Sharing a partial preset preserves its exact set of fields"),
        PackShare(Sparse, Share, Error) && Decode(Share, Decoded, Error) && SameCfg(Sparse, Decoded));
    Reordered.Settings->SetNumberField(TEXT("FutureSettingForTest"), .5);
    TestFalse(TEXT("A different newer-version setting remains distinct"), SameCfg(Sparse, Reordered));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPostProcessPresetWorkspaceTest, "PostProcessPresets.EditorWorkflow",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPostProcessPresetWorkspaceTest::RunTest(const FString&)
{
    if (GetIsolatedLibraryDirectory().IsEmpty()) { AddInfo(TEXT("Run the isolated editor fixture with Run-PostProcessPresetsTest.ps1.")); return true; }
    auto* World = FAutomationEditorCommonUtils::CreateNewMap();
    auto* Volume = World->SpawnActor<APostProcessVolume>();
    if (!TestNotNull(TEXT("Transient map post process volume"), Volume)) { return false; }
    Volume->SetActorLocation(FVector(100, 200, 300));
    const FVector Location = Volume->GetActorLocation();
    Volume->Priority = 8;
    Volume->BlendRadius = 246.f;
    Volume->BlendWeight = .64f;
    Volume->bUnbound = false;
    Volume->Settings.BloomIntensity = 4.25f;
    Volume->Settings.bOverride_BloomIntensity = true;
    GEditor->SelectNone(false, true, false);
    GEditor->SelectActor(Volume, true, true);
    auto Tab = FGlobalTabmanager::Get()->TryInvokeTab(FTabId("PostProcessPresets"));
    if (!TestTrue(TEXT("Post Process Presets panel opened"), Tab.IsValid())) { return false; }
    auto& Slate = FSlateApplication::Get();
    auto Tick = [&Slate]() { Slate.Tick(ESlateTickType::Widgets); };
    auto& I18N = FInternationalization::Get();
    const FString OldLanguage = I18N.GetCurrentLanguage()->GetName();
    ON_SCOPE_EXIT
    {
        Tab->RequestCloseTab();
        I18N.SetCurrentLanguage(OldLanguage);
        FTextLocalizationManager::Get().WaitForAsyncTasks();
        FAutomationEditorCommonUtils::CreateNewMap();
    };
    auto Panel = Tab->GetContent();
    const auto Click = [&](const TCHAR* Tag)
    {
        auto Control = FindPresetControl(Panel, Tag);
        if (!TestTrue(FString(Tag) + TEXT(" button available"), Control && Control->GetType() == FName("SButton") && Control->IsEnabled())) { return false; }
        StaticCastSharedPtr<SButton>(Control)->SimulateClick();
        Tick();
        return true;
    };
    Tick();
    const auto Name = FindPresetControl(Panel, "PP.Name");
    if (!TestTrue(TEXT("Name input available"), Name && Name->GetType() == FName("SEditableTextBox"))) { return false; }
    const auto NameInput = StaticCastSharedPtr<SEditableTextBox>(Name);
    NameInput->SetText(FText::FromString(SharedPresetName));
    Tick();
    if (!Click(TEXT("PP.Save")) || !Click(TEXT("PP.Copy"))) { return false; }
    FPostProcessPresetLibrary Library;
    FText Error;
    TArray<FPostProcessPresetEntry> Entries;
    if (!TestTrue(TEXT("Single saved preset needs no suffix"), Library.List(Entries, Error)
        && Entries.Num() == 1 && Entries[0].DisplayNumber == 0)) { return false; }
    const FString OriginalId = Entries[0].Id;

    Volume->Settings.bOverride_BloomIntensity = false;
    NameInput->SetText(FText::FromString(SharedPresetName));
    Tick();
    if (!Click(TEXT("PP.Save"))) { return false; }
    const auto Combo = StaticCastSharedPtr<SComboBox<TSharedPtr<FPostProcessPresetEntry>>>(FindPresetControl(Panel, "PP.Presets"));
    const auto Status = StaticCastSharedPtr<STextBlock>(FindPresetControl(Panel, "PP.Status"));
    if (!TestTrue(TEXT("Newer same-name variation is selected as the second entry"), Status.IsValid() && Combo.IsValid()
        && Combo->GetSelectedItem().IsValid() && Combo->GetSelectedItem()->Id != OriginalId
        && Combo->GetSelectedItem()->DisplayNumber == 2)) { return false; }
    const FString VariationId = Combo->GetSelectedItem()->Id;
    for (const TCHAR* Language : { TEXT("en"), TEXT("zh-Hans") })
    {
        I18N.SetCurrentLanguage(Language);
        FTextLocalizationManager::Get().WaitForAsyncTasks();
        Tick();
        if (!Click(TEXT("PP.Import"))) { return false; }
        const bool bChinese = FString(Language) == TEXT("zh-Hans");
        const FString Message = Status->GetText().ToString();
        TestTrue(TEXT("Duplicate import identifies and selects the original numbered variation"),
            Combo->GetSelectedItem().IsValid() && Combo->GetSelectedItem()->Id == OriginalId
            && Combo->GetSelectedItem()->DisplayNumber == 1 && Message.Contains(SharedPresetName)
            && Message.Contains(TEXT("1")) && Message.Contains(bChinese ? TEXT("已存在") : TEXT("already exists")));
        TestTrue(TEXT("Repeated paste leaves both original variations intact"), Library.List(Entries, Error) && Entries.Num() == 2);
        TestTrue(TEXT("Open tab follows editor language"), !Tab->GetTabLabel().IsEmpty()
            && ContainsHan(Tab->GetTabLabel().ToString()) == bChinese);

        NameInput->SetText(FText::FromString(bChinese ? TEXT("换个名字") : SharedPresetName));
        Tick();
        if (!Click(TEXT("PP.Save"))) { return false; }
        const auto Saved = Combo->GetSelectedItem();
        const FString SaveMessage = Status->GetText().ToString();
        TestTrue(TEXT("Saving the same settings under either name selects the existing second entry"),
            Saved && Saved->Id == VariationId && Saved->Name == SharedPresetName && Saved->DisplayNumber == 2
            && SaveMessage.Contains(SharedPresetName) && SaveMessage.Contains(TEXT("2"))
            && SaveMessage.Contains(bChinese ? TEXT("已存在") : TEXT("already exists")));
        TestTrue(TEXT("Duplicate save leaves both differently configured presets intact"),
            Library.List(Entries, Error) && Entries.Num() == 2 && Entries[0].Id == OriginalId && Entries[1].Id == VariationId);
        CapturePresetPanel(*this, Panel, Language);
    }
    if (!Click(TEXT("PP.Import"))) { return false; }

    FString Payload;
    PPPresets::FPreset Renamed;
    if (!TestTrue(TEXT("Read original for a renamed share"), Library.Read(OriginalId, Payload, Error)
        && PPPresets::Decode(Payload, Renamed, Error))) { return false; }
    Renamed.Name = TEXT("Alternate name");
    FPostProcessPresetEntry Found;
    bool bDup = false;
    TestTrue(TEXT("Renamed compact share selects the same stored preset without changing its name"),
        PPPresets::PackShare(Renamed, Payload, Error) && Library.Store(Payload, Found, bDup, Error)
        && bDup && Found.Id == OriginalId && Found.Name == SharedPresetName);

    Volume->Settings.BloomIntensity = .31f;
    Volume->Settings.bOverride_BloomIntensity = false;
    if (!Click(TEXT("PP.Preview"))) { return false; }
    auto HasRenderValue = [&](float Value)
    {
        for (auto&& Entry : PPPresets::GetRegisteredVolumes(*World))
        {
            const auto* Provider = PPPresets::VolumeAddress(Entry);
            const auto Props = Provider->GetProperties();
            if (Props.Settings && FMath::IsNearlyEqual(Props.Settings->BloomIntensity, Value)) { return true; }
        }
        return false;
    };
    TestTrue(TEXT("Viewport preview exposes saved appearance without modifying actor"),
        HasRenderValue(4.25f) && !PPPresets::ContainsVolume(*World, Volume) && Volume->Settings.BloomIntensity == .31f);
    if (!Click(TEXT("PP.Cancel"))) { return false; }
    TestTrue(TEXT("Cancel restores original render provider and values"), PPPresets::ContainsVolume(*World, Volume) && HasRenderValue(.31f));
    if (!Click(TEXT("PP.Preview"))) { return false; }
    GEditor->SelectNone(true, true, false);
    Tick();
    TestTrue(TEXT("Selection change ends preview safely"), PPPresets::ContainsVolume(*World, Volume) && HasRenderValue(.31f));
    GEditor->SelectActor(Volume, true, true);
    Tick();
    if (!Click(TEXT("PP.Preview")) || !Click(TEXT("PP.Apply"))) { return false; }
    TestTrue(TEXT("Apply commits parameters to the selected volume"), PPPresets::ContainsVolume(*World, Volume)
        && Volume->Settings.BloomIntensity == 4.25f && Volume->Settings.bOverride_BloomIntensity);
    TestTrue(TEXT("Placement, volume bounds and blend settings are preserved"), Volume->GetActorLocation().Equals(Location)
        && Volume->Priority == 8 && Volume->BlendRadius == 246.f && Volume->BlendWeight == .64f && !Volume->bUnbound);
    TestTrue(TEXT("Undo restores pre-preview settings in one transaction"), GEditor->UndoTransaction()
        && Volume->Settings.BloomIntensity == .31f && !Volume->Settings.bOverride_BloomIntensity);
    TestTrue(TEXT("Redo restores applied settings"), GEditor->RedoTransaction() && Volume->Settings.BloomIntensity == 4.25f);

    if (!TestTrue(TEXT("Clear original from the isolated recipient library"), Library.Remove(OriginalId, Error))
        || !Click(TEXT("PP.Refresh")) || !Click(TEXT("PP.Import"))) { return false; }
    if (!TestTrue(TEXT("First import creates and selects a new local entry"), Combo->GetSelectedItem().IsValid()
        && Combo->GetSelectedItem()->Name == SharedPresetName && Combo->GetSelectedItem()->Id != OriginalId
        && Library.List(Entries, Error) && Entries.Num() == 2)) { return false; }
    const FString ImportedId = Combo->GetSelectedItem()->Id;
    if (!Click(TEXT("PP.Rename"))) { return false; }
    const auto RenameBox = StaticCastSharedPtr<SEditableTextBox>(FindPresetControl(Panel, "PP.RenameName"));
    if (!TestTrue(TEXT("Rename field shows the original name without its numeric suffix"), RenameBox.IsValid()
        && RenameBox->GetText().ToString() == SharedPresetName)) { return false; }
    RenameBox->SetText(FText::FromString(TEXT("discard")));
    Tick();
    if (!Click(TEXT("PP.RenameCancel")) || !Click(TEXT("PP.Rename"))) { return false; }
    TestTrue(TEXT("Cancel keeps the saved name"), RenameBox->GetText().ToString() == SharedPresetName);
    TestFalse(TEXT("Empty names are rejected"), Library.Rename(ImportedId, TEXT("  "), Error));
    RenameBox->SetText(FText::FromString(RenamedPresetName));
    Tick();
    if (!Click(TEXT("PP.RenameConfirm"))) { return false; }
    TestTrue(TEXT("Renaming keeps the selected entry and removes the obsolete number"),
        Combo->GetSelectedItem().IsValid() && Combo->GetSelectedItem()->Id == ImportedId
        && Combo->GetSelectedItem()->Name == RenamedPresetName && Combo->GetSelectedItem()->DisplayNumber == 0);
    if (!Click(TEXT("PP.Import"))) { return false; }
    TestTrue(TEXT("Pasting original share after rename reselects the renamed preset"),
        Combo->GetSelectedItem().IsValid() && Combo->GetSelectedItem()->Id == ImportedId
        && Status->GetText().ToString().Contains(RenamedPresetName) && Library.List(Entries, Error) && Entries.Num() == 2);
    if (!Click(TEXT("PP.Copy"))) { return false; }

    if (!TestTrue(TEXT("Remove renamed fixture before re-importing its new share"), Library.Remove(ImportedId, Error))
        || !Click(TEXT("PP.Refresh")) || !Click(TEXT("PP.Import"))) { return false; }
    TestTrue(TEXT("Sharing an imported and renamed preset uses the new name"),
        Combo->GetSelectedItem().IsValid() && Combo->GetSelectedItem()->Name == RenamedPresetName
        && Combo->GetSelectedItem()->Id != ImportedId && Library.List(Entries, Error) && Entries.Num() == 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPostProcessPresetReopenTest, "PostProcessPresets.ReopenLibrary",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPostProcessPresetReopenTest::RunTest(const FString&)
{
    const FString LibraryDir = GetIsolatedLibraryDirectory();
    if (LibraryDir.IsEmpty()) { AddInfo(TEXT("Requires the first editor's isolated preset library.")); return true; }
    FPostProcessPresetLibrary Library;
    TArray<FPostProcessPresetEntry> Entries;
    FText Error;
    if (!TestTrue(TEXT("Fresh process reads library written in prior session"), Library.List(Entries, Error) && Entries.Num() == 2)) { return false; }
    FString Payload, OriginalId, VariantId, VariantPayload;
    for (const auto& Entry : Entries)
    {
        PPPresets::FPreset Data;
        FPostProcessSettings Result;
        TArray<FString> Missing, Unknown;
        if (!TestTrue(TEXT("Persistent preset decodes and applies"), Library.Read(Entry.Id, Payload, Error)
            && PPPresets::Decode(Payload, Data, Error) && PPPresets::Apply(Data, Result, Missing, Unknown, Error)
            && Result.BloomIntensity == 4.25f)) { return false; }
        if (Result.bOverride_BloomIntensity)
        {
            OriginalId = Entry.Id;
            TestTrue(TEXT("Another project sees the imported preset's new name"), Entry.Name == RenamedPresetName && Entry.DisplayNumber == 0);
        }
        else
        {
            VariantId = Entry.Id;
            VariantPayload = Payload;
            TestTrue(TEXT("Another project sees the unrenamed variation without a suffix"), Entry.Name == SharedPresetName && Entry.DisplayNumber == 0);
        }
    }
    TestFalse(TEXT("Library rejects path traversal"), Library.Read(TEXT("../outside"), Payload, Error));
    if (!TestTrue(TEXT("Remove one variation without affecting the other"), !VariantId.IsEmpty() && !OriginalId.IsEmpty()
        && Library.Remove(VariantId, Error) && Library.Read(OriginalId, Payload, Error)
        && Library.List(Entries, Error) && Entries.Num() == 1 && Entries[0].DisplayNumber == 0)) { return false; }
    FPostProcessPresetEntry Imported;
    bool bDup = true;
    PPPresets::FPreset Variant;
    if (!TestTrue(TEXT("Read independently edited variation for sharing"), PPPresets::Decode(VariantPayload, Variant, Error))) { return false; }
    Variant.Name = RenamedPresetName;
    TestTrue(TEXT("A share with the same name and a different override is added"),
        PPPresets::PackShare(Variant, VariantPayload, Error) && Library.Store(VariantPayload, Imported, bDup, Error)
        && !bDup && Imported.Id != OriginalId);
    const FString LegacyId = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString LegacyPath = LibraryDir / (LegacyId + TEXT(".json"));
    if (!TestTrue(TEXT("Seed a duplicate file written by an earlier version in the isolated library"),
        FFileHelper::SaveStringToFile(Payload, *LegacyPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))) { return false; }
    TestTrue(TEXT("Import preserves both identical legacy entries and the distinct variation"),
        Library.Store(Payload, Imported, bDup, Error) && bDup
        && (Imported.Id == OriginalId || Imported.Id == LegacyId)
        && Library.List(Entries, Error) && Entries.Num() == 3
        && Entries.ContainsByPredicate([&OriginalId](const FPostProcessPresetEntry& Entry) { return Entry.Id == OriginalId; })
        && Entries.ContainsByPredicate([&LegacyId](const FPostProcessPresetEntry& Entry) { return Entry.Id == LegacyId; }));
    return true;
}

#endif
