#include "HouseExitState.h"

#include "AIController.h"
#include "HouseDemon.h"
#include "Navigation/PathFollowingComponent.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "NavigationPath.h"
#include "SavingChild.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseExits, Log, All);

namespace
{
constexpr float EntryPollSeconds = .075f;
constexpr double EntryDepth = 150.;

TAutoConsoleVariable<int32> CVarDoorDebug(TEXT("HouseDoors.Debug"), 0,
    TEXT("Log house entry, exit locks, slam and rattle events."));

AHouseExitState* GetExitState(UWorld* World)
{
    return World && World->IsGameWorld() ? World->GetGameState<AHouseExitState>() : nullptr;
}

FAutoConsoleCommandWithWorld LockExits(TEXT("HouseDoors.LockExits"), TEXT("Secure the tagged exits now."),
    FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
    {
        if (auto* State = GetExitState(World)) State->SetExitsLocked(true);
    }));
FAutoConsoleCommandWithWorld UnlockExits(TEXT("HouseDoors.UnlockExits"), TEXT("Unlock the tagged exits for testing."),
    FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
    {
        if (auto* State = GetExitState(World)) State->SetExitsLocked(false);
    }));
FAutoConsoleCommandWithWorld TriggerEntryCommand(TEXT("HouseDoors.TriggerEntry"), TEXT("Fire the one-shot entry sequence."),
    FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
    {
        if (auto* State = GetExitState(World)) State->TriggerEntry();
    }));
}

bool IsHouseDoorDebugEnabled()
{
    return CVarDoorDebug.GetValueOnGameThread() != 0;
}

void AHouseExitState::BeginPlay()
{
    Super::BeginPlay();
    for (AHouseDoor* Door : TActorRange<AHouseDoor>(GetWorld()))
    {
        if (!Door->IsFrontDoor()) continue;
        if (FrontDoor.IsValid())
        {
            UE_LOG(LogHouseExits, Warning, TEXT("Multiple FrontDoor tags. Automatic entry is disabled."));
            FrontDoor.Reset();
            return;
        }
        FrontDoor = Door;
    }
    if (FrontDoor.IsValid())
        GetWorldTimerManager().SetTimer(EntryTimer, this, &AHouseExitState::CheckEntry, EntryPollSeconds, true);
    else if (IsHouseDoorDebugEnabled())
        UE_LOG(LogHouseExits, Log, TEXT("No FrontDoor tag. Automatic entry is disabled."));
}

void AHouseExitState::CheckEntry()
{
    const auto* Player = Cast<ASavingChildCharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
    const auto* Door = FrontDoor.Get();
    if (!Door || !Player || Player->IsBeingCaptured() || Player->IsCaptureProtected())
    {
        PreviousFeet.Reset();
        bCrossedInward = false;
        return;
    }

    FVector Center, Width, Inward;
    double HalfWidth, HalfHeight;
    if (!Door->GetEntryThreshold(Center, Width, Inward, HalfWidth, HalfHeight)) return;

    const FVector Feet = Player->GetNavAgentLocation();
    const FVector Previous = PreviousFeet.Get(Feet);
    PreviousFeet = Feet;
    const bool bSamePlayer = PreviousPlayer.Get() == Player;
    PreviousPlayer = Player;
    if (!bSamePlayer || FVector::DistSquared(Feet, Previous) > FMath::Square(250.))
    {
        bCrossedInward = false;
        return;
    }

    const double Before = FVector::DotProduct(Previous - Center, Inward);
    const double Inside = FVector::DotProduct(Feet - Center, Inward);
    if (Inside < 0.) bCrossedInward = false;
    if (Before < 0. && Inside >= 0.)
    {
        const FVector Crossing = FMath::Lerp(Previous, Feet, -Before / (Inside - Before));
        bCrossedInward = FMath::Abs(FVector::DotProduct(Crossing - Center, Width)) <= HalfWidth &&
            FMath::Abs(Crossing.Z - Center.Z) <= HalfHeight + 30.;
    }
    if (bCrossedInward && Inside >= EntryDepth && Inside > Before)
        TriggerEntry();
}

void AHouseExitState::TriggerEntry()
{
    if (bEntryTriggered)
    {
        if (IsHouseDoorDebugEnabled()) UE_LOG(LogHouseExits, Log, TEXT("Entry already fired this playthrough."));
        return;
    }
    bEntryTriggered = true;
    GetWorldTimerManager().ClearTimer(EntryTimer);
    if (IsHouseDoorDebugEnabled()) UE_LOG(LogHouseExits, Log, TEXT("Player entry triggered."));
    ApplyExitLocks(true, true);
}

void AHouseExitState::SetExitsLocked(bool bLocked)
{
    ApplyExitLocks(bLocked, false);
}

void AHouseExitState::ApplyExitLocks(bool bLocked, bool bSlamFront)
{
    bExitsLocked = bLocked;
    ExitDoors.Reset();
    for (AHouseDoor* Door : TActorRange<AHouseDoor>(GetWorld()))
    {
        if (!Door->IsExitDoor()) continue;
        ExitDoors.Add(Door);
        Door->SetExitLocked(bLocked, bSlamFront && FrontDoor.Get() == Door);
    }
    if (bLocked)
    {
        for (AHouseDemon* Demon : TActorRange<AHouseDemon>(GetWorld()))
        {
            auto* AI = Cast<AAIController>(Demon->GetController());
            if (!AI || !AI->GetPathFollowingComponent()) continue;
            const auto Path = AI->GetPathFollowingComponent()->GetPath();
            if (Path.IsValid() && PathCrossesLockedExit(*Path)) AI->StopMovement();
        }
    }
    if (IsHouseDoorDebugEnabled())
        UE_LOG(LogHouseExits, Log, TEXT("Exit lock=%d doors=%d"), bLocked, ExitDoors.Num());
}

bool AHouseExitState::PathCrossesLockedExit(const FNavigationPath& Path) const
{
    if (!bExitsLocked) return false;
    const auto& Points = Path.GetPathPoints();
    for (const auto& WeakDoor : ExitDoors)
    {
        const auto* Door = WeakDoor.Get();
        if (!Door || !Door->IsExitLocked()) continue;
        for (int32 Index = 1; Index < Points.Num(); ++Index)
            if (Door->CrossesLockedThreshold(Points[Index - 1].Location, Points[Index].Location))
                return true;
    }
    return false;
}
