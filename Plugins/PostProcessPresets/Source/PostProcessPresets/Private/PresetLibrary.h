#pragma once

#include "CoreMinimal.h"

namespace PPPresets { struct FPreset; }

struct FPostProcessPresetEntry
{
    FString Id;
    FString Name;
    int32 DisplayNumber = 0;
};

class FPostProcessPresetLibrary
{
public:
    explicit FPostProcessPresetLibrary(FString InDirectory = FString());
    bool List(TArray<FPostProcessPresetEntry>& Out, FText& Error) const;
    bool Store(const FString& Payload, FPostProcessPresetEntry& Out, bool& bDup, FText& Error) const;
    bool Read(const FString& Id, FString& OutPayload, FText& Error) const;
    bool Rename(const FString& Id, const FString& NewName, FText& Error) const;
    bool Remove(const FString& Id, FText& Error) const;

private:
    int32 ScanFiles(TFunctionRef<bool(const FString&, const PPPresets::FPreset&)> Visitor) const;
    bool Write(const FString& Name, const FString& Payload, FPostProcessPresetEntry& Out, FText& Error) const;
    FString Directory;
    FString MutexName;
};
