#pragma once

#include "Components/SceneComponent.h"
#include "Engine/PostProcessVolume.h"
#include "PostProcessPresetPreview.generated.h"

UCLASS(Transient)
class UPostProcessPresetPreview : public UObject, public IInterface_PostProcessVolume
{
    GENERATED_BODY()

public:
    TWeakObjectPtr<APostProcessVolume> Source;
    TWeakObjectPtr<UWorld> EditorWorld;

    UPROPERTY(Transient)
    FPostProcessSettings Settings;

    virtual bool EncompassesPoint(FVector Point, float SphereRadius, float* OutDistanceToPoint) override
    {
        APostProcessVolume* Volume = Source.Get();
        return Volume && static_cast<IInterface_PostProcessVolume*>(Volume)->EncompassesPoint(Point, SphereRadius, OutDistanceToPoint);
    }

    virtual FPostProcessVolumeProperties GetProperties() const override
    {
        FPostProcessVolumeProperties Result{};
        if (const APostProcessVolume* Volume = Source.Get())
        {
            Result = static_cast<const IInterface_PostProcessVolume*>(Volume)->GetProperties();
            Result.bIsEnabled &= Volume->GetRootComponent() && Volume->GetRootComponent()->IsRegistered() && !Volume->IsActorBeingDestroyed();
        }
        Result.Settings = &Settings;
        return Result;
    }

#if DEBUG_POST_PROCESS_VOLUME_ENABLE
    virtual FString GetDebugName() const override
    {
        return Source.IsValid() ? Source->GetName() : GetName();
    }
#endif
};
