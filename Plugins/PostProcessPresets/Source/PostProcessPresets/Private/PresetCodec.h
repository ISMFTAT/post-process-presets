#pragma once

#include "CoreMinimal.h"

class FJsonObject;
struct FPostProcessSettings;

namespace PPPresets
{
    constexpr int32 MaxPresetChars = 256 * 1024;
    constexpr int32 MaxNameChars = 96;

    struct FPreset
    {
        FString Name;
        TSharedPtr<FJsonObject> Settings;
        TArray<FString> Dependencies;
    };

    bool Capture(const FPostProcessSettings& Source, const FString& Name, FPreset& Out, FText& Error);
    bool Encode(const FPreset& Preset, FString& OutJson, FText& Error);
    bool PackShare(const FPreset& Preset, FString& OutJson, FText& Error);
    bool Decode(const FString& Json, FPreset& Out, FText& Error);
    bool SameCfg(const FPreset& Left, const FPreset& Right);
    bool Apply(const FPreset& Preset, FPostProcessSettings& InOut, TArray<FString>& MissingAssets,
        TArray<FString>& UnknownFields, FText& Error);
}
