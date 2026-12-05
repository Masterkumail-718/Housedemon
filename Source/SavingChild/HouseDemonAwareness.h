#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "HouseDemonAwareness.generated.h"

class UBoxComponent;

UENUM(BlueprintType)
enum class EHouseNoise : uint8
{
    Prone, Crouch, Walk, Sprint, Landing, Door, Drawer, Locker
};

USTRUCT(BlueprintType)
struct FHouseNoiseProfile
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Hearing", meta=(ClampMin="0", Units="cm"))
    float Radius = 0.f;

    UPROPERTY(EditAnywhere, Category="Hearing", meta=(ClampMin="0", ClampMax="1"))
    float Weight = 0.f;
};

struct FHouseNoise
{
    EHouseNoise Kind;
    FVector Location;
    TWeakObjectPtr<const AActor> Source;
    double Time;
    bool bSilent = false;
};

DECLARE_MULTICAST_DELEGATE_TwoParams(FHouseNoiseEvent, const UWorld*, const FHouseNoise&);

struct FHouseNoiseSystem
{
    static FHouseNoiseEvent OnNoise;
    static void Emit(const AActor& Source, EHouseNoise Kind, const FVector& Location, bool bSilent = false);
};

// Add this volume to places the demon must never select as search or spot points.
UCLASS()
class AHouseDemonSearchExclusion : public AActor
{
    GENERATED_BODY()

public:
    AHouseDemonSearchExclusion();
    bool Contains(const FVector& Point) const;

private:
    UPROPERTY(VisibleAnywhere, Category="Demon|Search")
    TObjectPtr<UBoxComponent> Bounds;
};
