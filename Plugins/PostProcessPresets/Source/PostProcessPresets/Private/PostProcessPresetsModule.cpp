#include "Modules/ModuleManager.h"

#include "Components/SceneComponent.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Framework/Docking/TabManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "InputCoreTypes.h"
#include "LevelUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/MessageDialog.h"
#include "Misc/Parse.h"
#include "PostProcessPresetPreview.h"
#include "PostProcessVolumeRegistry.h"
#include "PresetCodec.h"
#include "PresetLibrary.h"
#include "ScopedTransaction.h"
#include "Selection.h"
#include "ToolMenus.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "PostProcessPresets"

namespace
{
const FName PresetsTabId(TEXT("PostProcessPresets"));
using FEntry = TSharedPtr<FPostProcessPresetEntry>;

APostProcessVolume* SelectedVolume()
{
    if (!GEditor || GEditor->PlayWorld || GEditor->GetSelectedActorCount() != 1)
    {
        return nullptr;
    }
    auto* Volume = Cast<APostProcessVolume>(GEditor->GetSelectedActors()->GetSelectedObject(0));
    const UWorld* World = GEditor->GetEditorWorldContext().World();
    return IsValid(Volume) && IsValid(World) && World->WorldType == EWorldType::Editor &&
        Volume->GetWorld() == World ? Volume : nullptr;
}

void RedrawViews()
{
    if (GEditor && !IsEngineExitRequested())
    {
        GEditor->RedrawLevelEditingViewports(false);
    }
}

void ClipText(FString& Text, bool bCopy)
{
#if WITH_DEV_AUTOMATION_TESTS
    if (GIsAutomationTesting && FParse::Param(FCommandLine::Get(), TEXT("PostProcessPresetsTestClipboard")))
    {
        static FString TestClip;
        if (bCopy) { TestClip = Text; } else { Text = TestClip; }
        return;
    }
#endif
    if (bCopy) { FPlatformApplicationMisc::ClipboardCopy(*Text); } else { FPlatformApplicationMisc::ClipboardPaste(Text); }
}

class SPostProcessPresetPanel final : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SPostProcessPresetPanel) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&)
    {
        ChildSlot
        [
            SNew(SScrollBox)
            + SScrollBox::Slot().Padding(12)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 7)
                [
                    SNew(STextBlock).Tag("PP.Target").AutoWrapText(true)
                    .Text_Lambda([]()
                    {
                        const auto* Volume = SelectedVolume();
                        return Volume ? FText::Format(LOCTEXT("Target", "Selected volume: {0}"), FText::FromString(Volume->GetActorLabel()))
                            : LOCTEXT("SelectVolume", "Select one Post Process Volume in the level.");
                    })
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().FillWidth(1).Padding(0, 0, 6, 0)
                    [
                        SAssignNew(NameBox, SEditableTextBox).Tag("PP.Name")
                        .HintText(LOCTEXT("PresetName", "Preset name"))
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton).Tag("PP.Save").Text(LOCTEXT("SavePreset", "Save preset"))
                        .IsEnabled_Lambda([this]() { return CanCapture(); }).OnClicked(this, &SPostProcessPresetPanel::Save)
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 12)
                [ SNew(SSeparator) ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 5)
                [ SNew(STextBlock).Text(LOCTEXT("LocalLibrary", "My presets on this computer")) ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().FillWidth(1).Padding(0, 0, 6, 0)
                    [
                        SAssignNew(Presets, SComboBox<FEntry>).Tag("PP.Presets").OptionsSource(&Entries)
                        .OnGenerateWidget_Lambda([this](FEntry Entry) { return SNew(STextBlock).Text(EntryLabel(Entry)); })
                        .OnSelectionChanged(this, &SPostProcessPresetPanel::Select)
                        [ SNew(STextBlock).Text_Lambda([this]() { return EntryLabel(Selected); }) ]
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton).Tag("PP.Refresh").Text(LOCTEXT("Refresh", "Refresh"))
                        .OnClicked_Lambda([this]() { Refresh(Selected ? Selected->Id : FString()); return FReply::Handled(); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
                    [
                        SNew(SButton).Tag("PP.Rename").Text(LOCTEXT("Rename", "Rename"))
                        .IsEnabled_Lambda([this]() { return Chosen.IsSet() && RenameRow->GetVisibility() == EVisibility::Collapsed; })
                        .OnClicked(this, &SPostProcessPresetPanel::BeginRename)
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    SAssignNew(RenameRow, SHorizontalBox).Visibility(EVisibility::Collapsed)
                    + SHorizontalBox::Slot().FillWidth(1).Padding(0, 6, 6, 0)
                    [
                        SAssignNew(RenameBox, SEditableTextBox).Tag("PP.RenameName")
                        .SelectAllTextWhenFocused(true).ClearKeyboardFocusOnCommit(false)
                        .OnKeyDownHandler_Lambda([this](const FGeometry&, const FKeyEvent& Key)
                        {
                            return Key.GetKey() == EKeys::Escape ? CancelRename() : FReply::Unhandled();
                        })
                        .OnTextCommitted_Lambda([this](const FText&, ETextCommit::Type Commit)
                        {
                            if (Commit == ETextCommit::OnEnter) { ConfirmRename(); }
                        })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 6, 6, 0)
                    [
                        SNew(SButton).Tag("PP.RenameConfirm").Text(LOCTEXT("ConfirmRename", "Confirm"))
                        .OnClicked(this, &SPostProcessPresetPanel::ConfirmRename)
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 6, 0, 0)
                    [
                        SNew(SButton).Tag("PP.RenameCancel").Text(LOCTEXT("CancelRename", "Cancel"))
                        .OnClicked(this, &SPostProcessPresetPanel::CancelRename)
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                    [
                        SNew(SButton).Tag("PP.Preview").Text(LOCTEXT("Preview", "Preview"))
                        .IsEnabled_Lambda([this]() { return Chosen.IsSet() && SelectedVolume() && !Preview.IsValid(); })
                        .OnClicked_Lambda([this]() { UsePreset(true); return FReply::Handled(); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                    [
                        SNew(SButton).Tag("PP.Cancel").Text(LOCTEXT("StopPreview", "Stop preview"))
                        .IsEnabled_Lambda([this]() { return Preview.IsValid(); })
                        .OnClicked_Lambda([this]() { StopPreview(); Status = FText::GetEmpty(); return FReply::Handled(); })
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton).Tag("PP.Apply").Text(LOCTEXT("Apply", "Apply to volume"))
                        .IsEnabled_Lambda([this]()
                        {
                            auto* Target = SelectedVolume();
                            return Chosen.IsSet() && Target && Target->IsEditable() && !FLevelUtils::IsLevelLocked(Target);
                        }).OnClicked_Lambda([this]() { UsePreset(false); return FReply::Handled(); })
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
                [
                    SNew(SHorizontalBox)
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                    [
                        SNew(SButton).Tag("PP.Copy").Text(LOCTEXT("Copy", "Copy preset"))
                        .IsEnabled_Lambda([this]() { return Chosen.IsSet(); }).OnClicked(this, &SPostProcessPresetPanel::Copy)
                    ]
                    + SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 6, 0)
                    [
                        SNew(SButton).Tag("PP.Import").Text(LOCTEXT("Paste", "Add from clipboard"))
                        .OnClicked(this, &SPostProcessPresetPanel::Import)
                    ]
                    + SHorizontalBox::Slot().AutoWidth()
                    [
                        SNew(SButton).Tag("PP.Remove").Text(LOCTEXT("Remove", "Remove"))
                        .IsEnabled_Lambda([this]() { return Selected.IsValid(); }).OnClicked(this, &SPostProcessPresetPanel::Remove)
                    ]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
                [
                    SNew(STextBlock).Tag("PP.Dependencies").AutoWrapText(true)
                    .Text_Lambda([this]() { return Dependencies; })
                    .Visibility_Lambda([this]() { return Dependencies.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
                [
                    SNew(STextBlock).Tag("PP.Status").AutoWrapText(true)
                    .Text_Lambda([this]() { return Status; })
                ]
            ]
        ];

        USelection::SelectionChangedEvent.AddSP(this, &SPostProcessPresetPanel::OnSelectionChanged);
        USelection::SelectNoneEvent.AddSP(this, &SPostProcessPresetPanel::StopPreview);
        FEditorDelegates::PreBeginPIE.AddSP(this, &SPostProcessPresetPanel::PrePlay);
        FEditorDelegates::PreSaveWorldWithContext.AddSP(this, &SPostProcessPresetPanel::BeforeSave);
        FWorldDelegates::OnWorldCleanup.AddSP(this, &SPostProcessPresetPanel::WorldCleanup);
        FCoreUObjectDelegates::OnObjectPropertyChanged.AddSP(this, &SPostProcessPresetPanel::OnObjectEdited);
        GEngine->OnLevelActorDeleted().AddSP(this, &SPostProcessPresetPanel::OnActorDeleted);
        Refresh(FString());
    }

    virtual ~SPostProcessPresetPanel() override
    {
        StopPreview();
        USelection::SelectionChangedEvent.RemoveAll(this);
        USelection::SelectNoneEvent.RemoveAll(this);
        FEditorDelegates::PreBeginPIE.RemoveAll(this);
        FEditorDelegates::PreSaveWorldWithContext.RemoveAll(this);
        FWorldDelegates::OnWorldCleanup.RemoveAll(this);
        FCoreUObjectDelegates::OnObjectPropertyChanged.RemoveAll(this);
        if (GEngine) { GEngine->OnLevelActorDeleted().RemoveAll(this); }
    }

    void StopPreview()
    {
        if (!Preview.IsValid()) { return; }
        if (UWorld* World = Preview->EditorWorld.Get())
        {
            APostProcessVolume* Source = Preview->Source.Get();
            const bool bRestore = Source && !Source->IsActorBeingDestroyed() && Source->GetWorld() == World
                && Source->GetRootComponent() && Source->GetRootComponent()->IsRegistered();
            PPPresets::ReplaceRegisteredVolume(*World, Preview.Get(), bRestore ? Source : nullptr);
        }
        Preview.Reset();
        Status = FText::GetEmpty();
        RedrawViews();
    }

private:
    FPostProcessPresetLibrary Library;
    TArray<FEntry> Entries;
    TSharedPtr<SComboBox<FEntry>> Presets;
    TSharedPtr<SEditableTextBox> NameBox;
    TSharedPtr<SHorizontalBox> RenameRow;
    TSharedPtr<SEditableTextBox> RenameBox;
    FEntry Selected;
    TOptional<PPPresets::FPreset> Chosen;
    FText Dependencies, Status;
    TStrongObjectPtr<UPostProcessPresetPreview> Preview;

    FText EntryLabel(const FEntry& Entry) const
    {
        if (!Entry) { return Entries.IsEmpty() ? LOCTEXT("EmptyList", "No saved presets") : LOCTEXT("Choose", "Choose a preset"); }
        if (Entry->DisplayNumber > 0)
        {
            return FText::Format(LOCTEXT("DuplicateName", "{0} ({1})"), FText::FromString(Entry->Name), FText::AsNumber(Entry->DisplayNumber));
        }
        return FText::FromString(Entry->Name);
    }

    void OnSelectionChanged(UObject*)
    {
        if (Preview.IsValid() && (Preview->Source.Get() != SelectedVolume() || !Preview->Source.IsValid())) { StopPreview(); }
    }
    void PrePlay(bool) { StopPreview(); }
    void BeforeSave(UWorld* World, FObjectPreSaveContext) { if (Preview.IsValid() && Preview->EditorWorld.Get() == World) { StopPreview(); } }
    void WorldCleanup(UWorld* World, bool, bool) { if (Preview.IsValid() && Preview->EditorWorld.Get() == World) { StopPreview(); } }
    void OnObjectEdited(UObject* Object, FPropertyChangedEvent&)
    {
        if (Preview.IsValid() && Preview->Source.Get() == Object) { StopPreview(); }
    }
    void OnActorDeleted(AActor* Actor)
    {
        if (Preview.IsValid() && (!Preview->Source.IsValid() || Preview->Source.Get() == Actor)) { StopPreview(); }
    }

    void Select(FEntry Entry, ESelectInfo::Type)
    {
        if (RenameRow) { RenameRow->SetVisibility(EVisibility::Collapsed); }
        StopPreview();
        Selected = Entry;
        Chosen.Reset();
        Dependencies = Status = FText::GetEmpty();
        if (!Entry) { return; }
        FString Payload;
        PPPresets::FPreset Decoded;
        if (!Library.Read(Entry->Id, Payload, Status) || !PPPresets::Decode(Payload, Decoded, Status)) { return; }
        if (!Decoded.Dependencies.IsEmpty())
        {
            Dependencies = FText::Format(LOCTEXT("Dependencies", "Required assets (shared separately):\n{0}"),
                FText::FromString(FString::Join(Decoded.Dependencies, TEXT("\n"))));
        }
        Chosen.Emplace(MoveTemp(Decoded));
    }

    bool Refresh(FString WantId)
    {
        TArray<FPostProcessPresetEntry> Found;
        FText Error;
        const bool bOk = Library.List(Found, Error);
        Presets->ClearSelection();
        Entries.Reset(Found.Num());
        FEntry Next;
        for (FPostProcessPresetEntry& Entry : Found)
        {
            FEntry Item = MakeShared<FPostProcessPresetEntry>(MoveTemp(Entry));
            Entries.Add(Item);
            if (Item->Id == WantId) { Next = Item; }
        }
        Presets->RefreshOptions();
        if (!Next && Entries.Num() > 0) { Next = Entries[0]; }
        if (Next) { Presets->SetSelectedItem(Next); } else { Select(nullptr, ESelectInfo::Direct); }
        if (!bOk) { Status = Error; }
        return bOk && (!Next || Chosen.IsSet());
    }

    bool CanCapture() const
    {
        return !Preview.IsValid() && SelectedVolume() && !NameBox->GetText().ToString().TrimStartAndEnd().IsEmpty();
    }

    bool AddSel(const FString& Payload, const FText& AddedMessage)
    {
        FPostProcessPresetEntry Entry;
        bool bDup = false;
        if (!Library.Store(Payload, Entry, bDup, Status)) { return false; }
        const bool bFresh = Refresh(Entry.Id);
        if (!Selected || Selected->Id != Entry.Id || !Chosen.IsSet()) { return false; }
        const FText Message = FText::Format(bDup
            ? LOCTEXT("AlreadyInLibrary", "An identical preset already exists in your library. Selected {0}.")
            : AddedMessage, EntryLabel(Selected));
        Status = bFresh ? Message : FText::Join(FText::FromString(TEXT("\n")), Message, Status);
        return !bDup;
    }

    FReply Save()
    {
        if (!CanCapture()) { return FReply::Handled(); }
        const FString Name = NameBox->GetText().ToString().TrimStartAndEnd();
        PPPresets::FPreset NewPreset;
        FString Payload;
        if (PPPresets::Capture(SelectedVolume()->Settings, Name, NewPreset, Status)
            && PPPresets::Encode(NewPreset, Payload, Status)
            && AddSel(Payload, LOCTEXT("Saved", "Saved {0} to your local library.")))
        {
            NameBox->SetText(FText::GetEmpty());
        }
        return FReply::Handled();
    }

    FReply Copy()
    {
        FString Payload;
        if (Chosen.IsSet() && PPPresets::PackShare(*Chosen, Payload, Status))
        {
            ClipText(Payload, true);
            Status = LOCTEXT("Copied", "Preset copied to the clipboard.");
        }
        return FReply::Handled();
    }

    FReply BeginRename()
    {
        if (!Selected) { return FReply::Handled(); }
        RenameBox->SetText(FText::FromString(Selected->Name));
        RenameRow->SetVisibility(EVisibility::Visible);
        return FReply::Handled().SetUserFocus(RenameBox.ToSharedRef(), EFocusCause::SetDirectly);
    }

    FReply CancelRename()
    {
        RenameRow->SetVisibility(EVisibility::Collapsed);
        return FReply::Handled().SetUserFocus(Presets.ToSharedRef(), EFocusCause::SetDirectly);
    }

    FReply ConfirmRename()
    {
        if (!Selected || RenameRow->GetVisibility() != EVisibility::Visible) { return FReply::Handled(); }
        const FString Id = Selected->Id;
        const FString NewName = RenameBox->GetText().ToString().TrimStartAndEnd();
        if (!Library.Rename(Id, NewName, Status)) { return FReply::Handled(); }
        if (Refresh(Id))
        {
            Status = FText::Format(LOCTEXT("Renamed", "Renamed to {0}."), FText::FromString(NewName));
        }
        return FReply::Handled().SetUserFocus(Presets.ToSharedRef(), EFocusCause::SetDirectly);
    }

    FReply Import()
    {
        FString Payload;
        ClipText(Payload, false);
        AddSel(Payload, LOCTEXT("Imported", "Added {0} to your local library."));
        return FReply::Handled();
    }

    FReply Remove()
    {
        const auto Item = Selected;
        if (Item && FMessageDialog::Open(EAppMsgType::YesNo,
            FText::Format(LOCTEXT("ConfirmRemove", "Remove {0} from this computer's preset library?"), EntryLabel(Item))) == EAppReturnType::Yes
            && Library.Remove(Item->Id, Status))
        {
            Refresh(FString());
        }
        return FReply::Handled();
    }

    void UsePreset(bool bPreview)
    {
        APostProcessVolume* Target = SelectedVolume();
        if (!Target || !Chosen.IsSet() || (!bPreview && (!Target->IsEditable() || FLevelUtils::IsLevelLocked(Target)))) { return; }
        TArray<FString> Missing, Unknown;
        FPostProcessSettings Result = Target->Settings;
        if (!PPPresets::Apply(*Chosen, Result, Missing, Unknown, Status)) { return; }
        StopPreview();
        if (bPreview)
        {
            UWorld* World = Target->GetWorld();
            Preview.Reset(NewObject<UPostProcessPresetPreview>(GetTransientPackage(), NAME_None, RF_Transient));
            Preview->Source = Target;
            Preview->EditorWorld = World;
            Preview->Settings = MoveTemp(Result);
            if (!PPPresets::ReplaceRegisteredVolume(*World, Target, Preview.Get()))
            {
                Preview.Reset();
                Status = LOCTEXT("Unavailable", "This volume is not registered in the editor world.");
                return;
            }
            Status = LOCTEXT("Previewing", "Previewing in the selected volume. Apply to keep these settings.");
        }
        else
        {
            FProperty* Property = APostProcessVolume::StaticClass()->FindPropertyByName(GET_MEMBER_NAME_CHECKED(APostProcessVolume, Settings));
            check(Property);
            if (!Property->Identical(&Target->Settings, &Result))
            {
                const FScopedTransaction Transaction(LOCTEXT("ApplyTransaction", "Apply Post Process Preset"));
                Target->Modify();
                Target->PreEditChange(Property);
                Target->Settings = MoveTemp(Result);
                FPropertyChangedEvent Changed(Property, EPropertyChangeType::ValueSet);
                Target->PostEditChangeProperty(Changed);
            }
            Status = LOCTEXT("Applied", "Applied to the selected volume.");
        }
        if (Missing.Num() > 0)
        {
            Status = FText::Format(LOCTEXT("Missing", "{0}\nUnavailable assets (not applied):\n{1}"), Status,
                FText::FromString(FString::Join(Missing, TEXT("\n"))));
        }
        if (Unknown.Num() > 0)
        {
            Status = FText::Format(LOCTEXT("Unknown", "{0}\nUnsupported settings (not applied):\n{1}"), Status,
                FText::FromString(FString::Join(Unknown, TEXT("\n"))));
        }
        RedrawViews();
    }
};
}

class FPostProcessPresetsModule final : public IModuleInterface
{
public:
    virtual void StartupModule() override
    {
        if (IsRunningCommandlet()) { return; }
        FTabManager::RegisterDefaultTabWindowSize(PresetsTabId, FVector2D(500, 354));
        FGlobalTabmanager::Get()->RegisterNomadTabSpawner(PresetsTabId, FOnSpawnTab::CreateRaw(this, &FPostProcessPresetsModule::Spawn))
            .SetDisplayName(LOCTEXT("PanelTitle", "Post Process Presets")).SetMenuType(ETabSpawnerMenuType::Hidden);
        UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FPostProcessPresetsModule::RegisterMenus));
    }

    virtual void ShutdownModule() override
    {
        if (IsRunningCommandlet()) { return; }
        UToolMenus::UnRegisterStartupCallback(this);
        UToolMenus::UnregisterOwner(this);
        if (const auto Tab = OpenTab.Pin()) { Tab->RequestCloseTab(); }
        FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(PresetsTabId);
        FTabManager::UnregisterDefaultTabWindowSize(PresetsTabId);
    }

private:
    TWeakPtr<SDockTab> OpenTab;
    TSharedRef<SDockTab> Spawn(const FSpawnTabArgs&)
    {
        const auto Panel = SNew(SPostProcessPresetPanel);
        const auto Tab = SNew(SDockTab).TabRole(ETabRole::NomadTab)
            .OnTabClosed_Lambda([Weak = TWeakPtr<SPostProcessPresetPanel>(Panel)](TSharedRef<SDockTab>)
            {
                if (const auto Live = Weak.Pin()) { Live->StopPreview(); }
            })
            [ Panel ];
        OpenTab = Tab;
        return Tab;
    }

    void RegisterMenus()
    {
        FToolMenuOwnerScoped Owner(this);
        UToolMenus::Get()->ExtendMenu("LevelEditor.MainMenu.Window")->FindOrAddSection("WindowLayout").AddMenuEntry(
            "PostProcessPresets.Open", LOCTEXT("PanelTitle", "Post Process Presets"),
            LOCTEXT("OpenHint", "Save, preview and share presets for Post Process Volumes."),
            FSlateIcon(), FUIAction(FExecuteAction::CreateLambda([] { FGlobalTabmanager::Get()->TryInvokeTab(PresetsTabId); })));
    }
};

IMPLEMENT_MODULE(FPostProcessPresetsModule, PostProcessPresets)
#undef LOCTEXT_NAMESPACE
