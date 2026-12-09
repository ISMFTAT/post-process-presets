#pragma once

#include "Engine/World.h"
#include "Interfaces/Interface_PostProcessVolume.h"
#include "Runtime/Launch/Resources/Version.h"
#include "UObject/WeakInterfacePtr.h"

namespace PPPresets
{
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
inline auto GetRegisteredVolumes(UWorld& World)
{
    return World.GetPostProcessVolumeIterator();
}
#else
inline const TArray<IInterface_PostProcessVolume*>& GetRegisteredVolumes(UWorld& World)
{
    return World.PostProcessVolumes;
}
#endif

inline const IInterface_PostProcessVolume* VolumeAddress(const IInterface_PostProcessVolume* Volume) { return Volume; }
inline const IInterface_PostProcessVolume* VolumeAddress(const IInterface_PostProcessVolume& Volume) { return &Volume; }

inline bool ContainsVolume(UWorld& World, const IInterface_PostProcessVolume* Volume)
{
    for (auto&& Registered : GetRegisteredVolumes(World))
    {
        if (VolumeAddress(Registered) == Volume) { return true; }
    }
    return false;
}

inline bool ReplaceRegisteredVolume(UWorld& World, IInterface_PostProcessVolume* Outgoing, IInterface_PostProcessVolume* Replacement)
{
#if ENGINE_MAJOR_VERSION > 5 || (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 8)
    if (!World.RemovePostProcessVolume(Outgoing)) { return false; }
    if (Replacement && !ContainsVolume(World, Replacement))
    {
        World.AddPostProcessVolume(TWeakInterfacePtr<IInterface_PostProcessVolume>(Replacement));
    }
#else
    auto& Volumes = World.PostProcessVolumes;
    const int32 Index = Volumes.IndexOfByKey(Outgoing);
    if (Index == INDEX_NONE) { return false; }
    if (Replacement && !Volumes.Contains(Replacement)) { Volumes[Index] = Replacement; }
    else { Volumes.RemoveAt(Index); }
#endif
    return true;
}
}
