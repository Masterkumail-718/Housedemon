#include "HouseDemonAwareness.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"

FHouseNoiseEvent FHouseNoiseSystem::OnNoise;

void FHouseNoiseSystem::Emit(const AActor& Source, EHouseNoise Kind, const FVector& Location, bool bSilent)
{
    if (const UWorld* World = Source.GetWorld())
        OnNoise.Broadcast(World, FHouseNoise{Kind, Location, &Source, World->GetTimeSeconds(), bSilent});
}

AHouseDemonSearchExclusion::AHouseDemonSearchExclusion()
{
    Bounds = CreateDefaultSubobject<UBoxComponent>(TEXT("Search Exclusion"));
    SetRootComponent(Bounds);
    Bounds->InitBoxExtent(FVector(125, 125, 110));
    Bounds->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Bounds->SetCanEverAffectNavigation(false);
    Bounds->SetGenerateOverlapEvents(false);
    SetActorHiddenInGame(true);
}

bool AHouseDemonSearchExclusion::Contains(const FVector& Point) const
{
    const FVector Local = Bounds->GetComponentTransform().InverseTransformPosition(Point).GetAbs();
    const FVector Extent = Bounds->GetUnscaledBoxExtent();
    return Local.X <= Extent.X && Local.Y <= Extent.Y && Local.Z <= Extent.Z;
}
