#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameStateBase.h"
#include "HouseExitState.generated.h"

class AHouseDoor;
struct FNavigationPath;

UCLASS()
class AHouseExitState : public AGameStateBase
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintPure, Category="House|Exits")
    bool HasTriggeredEntry() const { return bEntryTriggered; }

    UFUNCTION(BlueprintPure, Category="House|Exits")
    bool AreExitsLocked() const { return bExitsLocked; }

    void TriggerEntry();
    void SetExitsLocked(bool bLocked);
    bool PathCrossesLockedExit(const FNavigationPath& Path) const;

protected:
    void BeginPlay() override;

private:
    void CheckEntry();
    void ApplyExitLocks(bool bLocked, bool bSlamFront);

    UPROPERTY(Transient)
    bool bEntryTriggered = false;

    UPROPERTY(Transient)
    bool bExitsLocked = false;

    FTimerHandle EntryTimer;
    TArray<TWeakObjectPtr<AHouseDoor>> ExitDoors;
    TWeakObjectPtr<AHouseDoor> FrontDoor;
    TWeakObjectPtr<const APawn> PreviousPlayer;
    TOptional<FVector> PreviousFeet;
    bool bCrossedInward = false;
};

bool IsHouseDoorDebugEnabled();
