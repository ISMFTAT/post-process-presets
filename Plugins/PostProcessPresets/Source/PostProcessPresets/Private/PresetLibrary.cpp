#include "PresetLibrary.h"
#include "PresetCodec.h"

#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/Archive.h"
#include <filesystem>

#define LOCTEXT_NAMESPACE "PostProcessPresetsLibrary"

namespace
{
bool IsPresetId(const FString& Id)
{
    FGuid Guid;
    return FGuid::ParseExact(Id, EGuidFormats::Digits, Guid) && Guid.IsValid();
}

bool LockOk(const FSystemWideCriticalSection& Lock, FText& Error)
{
    if (Lock.IsValid()) { return true; }
    Error = LOCTEXT("LibraryBusy", "The preset library is busy. Try again in a moment.");
    return false;
}

std::filesystem::path NativePath(const FString& Path)
{
#if PLATFORM_WINDOWS
    return std::filesystem::path(*Path);
#else
    return std::filesystem::path(TCHAR_TO_UTF8(*Path));
#endif
}

bool PutFile(const FString& Directory, const FString& Id, const FString& Payload, bool bRename, FText& Error)
{
    IFileManager& Files = IFileManager::Get();
    const FString TmpFile = Directory / (Id + TEXT(".tmp"));
    const FString FinalPath = Directory / (Id + TEXT(".json"));
    if (FFileHelper::SaveStringToFile(Payload, *TmpFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        const auto Staged = NativePath(TmpFile);
        const auto Final = NativePath(FinalPath);
        std::error_code Ec;
        if (bRename)
        {
            const auto OldTime = std::filesystem::last_write_time(Final, Ec);
            if (!Ec) { std::filesystem::last_write_time(Staged, OldTime, Ec); }
        }
        if (!Ec) { std::filesystem::rename(Staged, Final, Ec); }
        if (!Ec) { Error = FText::GetEmpty(); return true; }
    }
    Files.Delete(*TmpFile, false);
    Error = FText::Format(LOCTEXT("WriteFailed", "Cannot save the preset in {0}."), FText::FromString(Directory));
    return false;
}
}

FPostProcessPresetLibrary::FPostProcessPresetLibrary(FString InDirectory)
{
    if (InDirectory.IsEmpty())
    {
        FParse::Value(FCommandLine::Get(), TEXT("PostProcessPresetsDir="), InDirectory);
    }
    if (InDirectory.IsEmpty())
    {
        InDirectory = FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("UnrealEngine/Common/PostProcessPresets"));
    }
    Directory = FPaths::ConvertRelativePathToFull(InDirectory);
    FPaths::NormalizeDirectoryName(Directory);
    MutexName = FString::Printf(TEXT("UEPostProcessPresets_%08X"), FCrc::StrCrc32(*Directory.ToLower()));
}

int32 FPostProcessPresetLibrary::ScanFiles(TFunctionRef<bool(const FString&, const PPPresets::FPreset&)> Visitor) const
{
    TArray<FString> Files;
    IFileManager::Get().FindFiles(Files, *(Directory / TEXT("*.json")), true, false);
    struct FFileEntry { FString Id; std::filesystem::file_time_type SavedAt; };
    TArray<FFileEntry> Ordered;
    for (const FString& Filename : Files)
    {
        FString Id = FPaths::GetBaseFilename(Filename);
        if (!IsPresetId(Id)) { continue; }
        std::error_code Ec;
        const auto SavedAt = std::filesystem::last_write_time(NativePath(Directory / Filename), Ec);
        Ordered.Add({MoveTemp(Id), SavedAt});
    }
    Ordered.Sort([](const FFileEntry& A, const FFileEntry& B)
    {
        return A.SavedAt == B.SavedAt ? A.Id < B.Id : A.SavedAt < B.SavedAt;
    });
    int32 Unreadable = 0;
    for (const FFileEntry& File : Ordered)
    {
        const FString& Id = File.Id;
        FString Payload;
        FText ReadError;
        PPPresets::FPreset Preset;
        if (Read(Id, Payload, ReadError) && PPPresets::Decode(Payload, Preset, ReadError))
        {
            if (!Visitor(Id, Preset)) { break; }
        }
        else if (IFileManager::Get().FileExists(*(Directory / (Id + TEXT(".json")))))
        {
            ++Unreadable;
        }
    }
    return Unreadable;
}

bool FPostProcessPresetLibrary::List(TArray<FPostProcessPresetEntry>& Out, FText& Error) const
{
    Out.Reset();
    Error = FText::GetEmpty();
    const int32 Unreadable = ScanFiles([&Out](const FString& Id, const PPPresets::FPreset& Preset)
    {
        Out.Add({Id, Preset.Name});
        return true;
    });
    Out.StableSort([](const FPostProcessPresetEntry& A, const FPostProcessPresetEntry& B)
    {
        return A.Name.Compare(B.Name, ESearchCase::IgnoreCase) < 0;
    });
    for (int32 First = 0; First < Out.Num();)
    {
        int32 End = First + 1;
        while (End < Out.Num() && Out[First].Name.Equals(Out[End].Name, ESearchCase::IgnoreCase)) { ++End; }
        if (End - First > 1)
        {
            for (int32 Index = First; Index < End; ++Index) { Out[Index].DisplayNumber = Index - First + 1; }
        }
        First = End;
    }
    if (Unreadable)
    {
        Error = FText::Format(LOCTEXT("Unreadable", "Some presets could not be read ({0})."), FText::AsNumber(Unreadable));
    }
    return Unreadable == 0;
}

bool FPostProcessPresetLibrary::Read(const FString& Id, FString& OutPayload, FText& Error) const
{
    OutPayload.Reset();
    Error = FText::GetEmpty();
    if (!IsPresetId(Id))
    {
        Error = LOCTEXT("InvalidEntry", "Select a preset from your library.");
        return false;
    }
    const FString Path = Directory / (Id + TEXT(".json"));
    TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path));
    if (!Reader || Reader->TotalSize() <= 0 || Reader->TotalSize() > 4LL * PPPresets::MaxPresetChars
        || !FFileHelper::LoadFileToString(OutPayload, *Reader) || Reader->IsError())
    {
        Error = LOCTEXT("ReadFailed", "Cannot read this preset. Refresh the library and try again.");
        return false;
    }
    return true;
}

bool FPostProcessPresetLibrary::Store(const FString& Payload, FPostProcessPresetEntry& Out, bool& bDup, FText& Error) const
{
    Out = {};
    bDup = false;
    PPPresets::FPreset Incoming;
    if (!PPPresets::Decode(Payload, Incoming, Error)) { return false; }

    FSystemWideCriticalSection Lock(MutexName, FTimespan::FromSeconds(1));
    if (!LockOk(Lock, Error)) { return false; }
    ScanFiles([&](const FString& Id, const PPPresets::FPreset& Existing)
    {
        if (!PPPresets::SameCfg(Incoming, Existing)) { return true; }
        const bool bSameName = Existing.Name.Equals(Incoming.Name, ESearchCase::CaseSensitive);
        if (Out.Id.IsEmpty() || bSameName) { Out = {Id, Existing.Name}; }
        return !bSameName;
    });
    if (!Out.Id.IsEmpty())
    {
        bDup = true;
        Error = FText::GetEmpty();
        return true;
    }
    FString FullJson;
    return PPPresets::Encode(Incoming, FullJson, Error) && Write(Incoming.Name, FullJson, Out, Error);
}

bool FPostProcessPresetLibrary::Write(const FString& Name, const FString& Payload, FPostProcessPresetEntry& Out, FText& Error) const
{
    IFileManager& Files = IFileManager::Get();
    if (!Files.MakeDirectory(*Directory, true))
    {
        Error = FText::Format(LOCTEXT("DirectoryFailed", "Cannot create the preset library at {0}."), FText::FromString(Directory));
        return false;
    }

    const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    if (!PutFile(Directory, Id, Payload, false, Error)) { return false; }
    Out = {Id, Name};
    return true;
}

bool FPostProcessPresetLibrary::Rename(const FString& Id, const FString& NewName, FText& Error) const
{
    FSystemWideCriticalSection Lock(MutexName, FTimespan::FromSeconds(1));
    if (!LockOk(Lock, Error)) { return false; }
    FString Payload;
    PPPresets::FPreset Preset;
    if (!Read(Id, Payload, Error) || !PPPresets::Decode(Payload, Preset, Error)) { return false; }
    const FString Trimmed = NewName.TrimStartAndEnd();
    if (Preset.Name.Equals(Trimmed, ESearchCase::CaseSensitive)) { return true; }
    Preset.Name = Trimmed;
    return PPPresets::Encode(Preset, Payload, Error) && PutFile(Directory, Id, Payload, true, Error);
}

bool FPostProcessPresetLibrary::Remove(const FString& Id, FText& Error) const
{
    FSystemWideCriticalSection Lock(MutexName, FTimespan::FromSeconds(1));
    if (!LockOk(Lock, Error)) { return false; }
    if (!IsPresetId(Id) || !IFileManager::Get().Delete(*(Directory / (Id + TEXT(".json"))), true))
    {
        Error = LOCTEXT("RemoveFailed", "Cannot remove this preset. Refresh the library and try again.");
        return false;
    }
    Error = FText::GetEmpty();
    return true;
}

#undef LOCTEXT_NAMESPACE
