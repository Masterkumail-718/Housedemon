#include "HouseDemon.h"

#include "AIController.h"
#include "Components/LightComponent.h"
#include "Engine/HitResult.h"
#include "Engine/PointLight.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "SavingChild.h"

namespace
{
const UNavigationPath* CompletePath(AHouseDemon& Demon, const FVector& Goal)
{
    const auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(
        &Demon, Demon.GetNavAgentLocation(), Goal, &Demon);
    return Path && Path->IsValid() && !Path->IsPartial() ? Path : nullptr;
}
}

void AHouseDemon::ObserveDoorEvidence(const APawn& Player, double Now)
{
    if (Now < NextDoorObservation) return;
    NextDoorObservation = Now + .25;
    const FVector Seen = Player.GetActorLocation();
    const bool bContinuous = PreviousSighting.IsSet() && Now - PreviousSightingAt <= .5;
    const FVector Previous = PreviousSighting.Get(Seen);
    PreviousSighting = Seen;
    PreviousSightingAt = Now;
    ObservedHeading = bContinuous && FVector::DistSquared2D(Seen, Previous) >= FMath::Square(12.f)
        ? (Seen - Previous).GetSafeNormal2D() : FVector::ZeroVector;

    const FVector Eyes = GetActorLocation() + FVector(0, 0, 76);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonWitnessDoor), true, this);
    Query.AddIgnoredActor(&Player);
    for (AHouseDoor* Door : TActorRange<AHouseDoor>(GetWorld()))
    {
        if (FVector::DistSquared(Door->GetActorLocation(), Seen) > FMath::Square(260.f)) continue;
        const double ClosedAt = Door->GetLastPlayerCloseTime();
        if (!Door->IsOpenRequested() && ClosedAt > ProcessedDoorClose && Now - ClosedAt <= .5)
        {
            FHitResult Hit;
            if (!GetWorld()->LineTraceSingleByChannel(Hit, Eyes, Door->GetPanelCenter(), ECC_Visibility, Query) ||
                Hit.GetActor() == Door)
            {
                ProcessedDoorClose = ClosedAt;
                ObservedDoor = Door;
                DoorObservedAt = Now;
                bObservedDoorClosed = true;
                return;
            }
        }

        FVector Center, Width;
        double HalfWidth;
        if (!bContinuous || ObservedHeading.IsNearlyZero() || !Door->IsFullyOpen() ||
            !Door->GetDoorway(Center, Width, HalfWidth))
            continue;
        const FVector Normal = FVector::CrossProduct(FVector::UpVector, Width);
        const double A = FVector::DotProduct(Previous - Center, Normal);
        const double B = FVector::DotProduct(Seen - Center, Normal);
        if (A * B >= 0. || FMath::IsNearlyEqual(A, B)) continue;
        const FVector Crossing = FMath::Lerp(Previous, Seen, A / (A - B));
        if (FMath::Abs(Crossing.Z - Center.Z) < 100. && FMath::Abs(FVector::DotProduct(Crossing - Center, Width)) <= HalfWidth)
        {
            ObservedDoor = Door;
            DoorObservedAt = Now;
            bObservedDoorClosed = false;
            return;
        }
    }
}

bool AHouseDemon::IsVisibleToPlayer(const APawn& Player, const FVector& Point, const AActor* Target) const
{
    const auto* Character = Cast<ASavingChildCharacter>(&Player);
    const FVector Eye = Character ? Character->GetEyesLocation() : Player.GetPawnViewLocation();
    if (FVector::DotProduct((Point - Eye).GetSafeNormal(), Player.GetViewRotation().Vector()) < .5) return false;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonTrickVisibility), true, &Player);
    if (Target) Query.AddIgnoredActor(Target);
    return !GetWorld()->LineTraceTestByChannel(Eye, Point, ECC_Visibility, Query);
}

bool AHouseDemon::StartTrick(AAIController& AI, EPredatorTrick Kind, AActor* Target, const FVector& Hint, double Now)
{
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    FNavLocation Point;
    if (!Nav || !Nav->ProjectPointToNavigation(Hint, Point, FVector(100, 100, 100)) ||
        !CompletePath(*this, Point.Location))
        return false;

    ClearLocalMove();
    ClearDoorWait();
    const bool bWasChasing = bChasing;
    if (bWasChasing) GetCharacterMovement()->bCanWalkOffLedges = bWalkedOffLedgesBeforeChase;
    bChasing = false;
    bInvestigating = false;
    SearchEnds = 0.;
    EvidencePoints.Reset();
    EvidenceGoal.Reset();
    const auto Move = RequestRoute(AI, Point.Location, 25.f, true, false, false);
    if (Move != EMoveOutcome::Moving && Move != EMoveOutcome::Arrived) return false;

    Trick = Kind;
    TrickActor = Target;
    TrickExpires = Now + 12.;
    NextTrickAt = Now + FMath::Max(1.f, GetIntensityTier().TrickCooldown);
    ResetProgress();
    SetRunning(false);
    static const TCHAR* Names[] = {TEXT("none"), TEXT("door open"), TEXT("door close"),
        TEXT("move marked pickup"), TEXT("toggle room light"), TEXT("feint"), TEXT("cut ahead")};
    LogBehavior(Names[static_cast<uint8>(Kind)]);
    if (bWasChasing || bChaseVisible) LogChaseEvent(Names[static_cast<uint8>(Kind)]);
    if (FMath::FRand() < GetIntensityTier().CueProbability)
    {
        const FName Cue = Kind == EPredatorTrick::ToggleLight ? FName(TEXT("Flicker")) :
            Kind == EPredatorTrick::OpenDoor || Kind == EPredatorTrick::CloseDoor ? FName(TEXT("Creak")) : FName(TEXT("Bell"));
        OnPredatorCue(Cue);
        LogBehavior(*FString::Printf(TEXT("trick cue %s"), *Cue.ToString()));
    }
    return true;
}

void AHouseDemon::CancelTrick(AAIController& AI)
{
    if (auto* Pickup = CarriedPickup.Get()) Pickup->EndTrickCarry({});
    CarriedPickup.Reset();
    TrickActor.Reset();
    Trick = EPredatorTrick::None;
    ClearDoorWait();
    ClearLocalMove();
    AbortRouteKeepingVelocity(AI);
    RouteOutcome = EMoveOutcome::None;
    ResetProgress();
}

bool AHouseDemon::UpdateTricks(AAIController& AI, const APawn* Player, bool bVisible, bool bProtected, double Now)
{
    if (bProtected) TrickSafeAfter = Now + 1.5;
    if ((bVisible || bChasing) && !GetIntensityTier().bAllowDuringChase) return false;
    const bool bCaptureNear = bVisible && Player &&
        FVector::DistSquared2D(GetActorLocation(), Player->GetActorLocation()) <= FMath::Square(98.f) &&
        FMath::Abs(GetActorLocation().Z - Player->GetActorLocation().Z) <= 115.f;
    const FVector Feet = GetNavAgentLocation();
    if (Trick != EPredatorTrick::None)
    {
        const bool bFake = Trick == EPredatorTrick::Feint || Trick == EPredatorTrick::CutAhead;
        if (bProtected || bCaptureNear || Now >= TrickExpires || (bVisible && !bFake && !CarriedPickup.IsValid()))
        {
            CancelTrick(AI);
            LogBehavior(TEXT("trick interrupted"));
            return false;
        }
        if (UpdateDoorTraversal(AI, Player, Now)) return true;
        if (RouteOutcome == EMoveOutcome::Moving && !HasStalled(AI, RouteGoal)) return true;

        if (RouteOutcome == EMoveOutcome::Arrived)
        {
            switch (Trick)
            {
            case EPredatorTrick::OpenDoor:
                if (auto* Door = Cast<AHouseDoor>(TrickActor.Get())) Door->RequestOpen();
                break;
            case EPredatorTrick::CloseDoor:
                if (auto* Door = Cast<AHouseDoor>(TrickActor.Get())) Door->RequestTrickClose();
                break;
            case EPredatorTrick::ToggleLight:
                if (const auto* Light = Cast<APointLight>(TrickActor.Get()))
                    if (auto* Component = Light->GetLightComponent()) Component->SetVisibility(!Component->IsVisible());
                break;
            case EPredatorTrick::MovePickup:
                if (auto* Pickup = Cast<AHousePickup>(TrickActor.Get()); Pickup && Player)
                {
                    if (CarriedPickup.IsValid())
                    {
                        FVector Destination;
                        if (Pickup->FindTrickPlacement(RouteGoal, Destination) &&
                            !IsVisibleToPlayer(*Player, Destination, Pickup))
                        {
                            Pickup->EndTrickCarry(TOptional<FVector>(Destination));
                            CarriedPickup.Reset();
                            LogBehavior(TEXT("placed pickup out of sight"));
                        }
                    }
                    else if (Pickup->CanBeMovedByDemon() &&
                        FVector::DistSquared2D(Feet, Pickup->GetActorLocation()) <= FMath::Square(125.f) &&
                        !IsVisibleToPlayer(*Player, Pickup->GetActorLocation(), Pickup))
                    {
                        const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
                        for (const float Angle : {65.f, -65.f, 120.f, -120.f})
                        {
                            const FVector Hint = Feet + GetActorForwardVector().RotateAngleAxis(Angle, FVector::UpVector) * 240.f;
                            FNavLocation Point;
                            if (!Nav || !Nav->ProjectPointToNavigation(Hint, Point, FVector(75, 75, 55)) ||
                                FVector::DistSquared2D(Feet, Point.Location) < FMath::Square(140.f) ||
                                IsVisibleToPlayer(*Player, Point.Location + FVector(0, 0, 18), Pickup) ||
                                !CompletePath(*this, Point.Location))
                                continue;
                            if (RequestRoute(AI, Point.Location, 25.f, true, false, false) != EMoveOutcome::Moving)
                                continue;
                            Pickup->BeginTrickCarry();
                            CarriedPickup = Pickup;
                            ResetProgress();
                            LogBehavior(TEXT("picked up marked item out of sight"));
                            return true;
                        }
                    }
                }
                break;
            default:
                break;
            }
            LogBehavior(TEXT("trick route finished"));
        }
        CancelTrick(AI);
        return false;
    }

    if (bProtected || bCaptureNear || !Player || Now < TrickSafeAfter || Now < NextTrickCheck ||
        Now < NextTrickAt || WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing)
        return false;
    NextTrickCheck = Now + 2.;
    const auto& Tier = GetIntensityTier();
    if (bVisible)
    {
        if (!Tier.bFakeChase || !bChasing) return false;
        if (!ObservedHeading.IsNearlyZero())
        {
            const FVector Ahead = LastSeen + ObservedHeading * 450.f;
            const auto* AheadPath = CompletePath(*this, Ahead);
            if (AheadPath && AheadPath->PathPoints.Num() >= 2)
            {
                const FVector First = (AheadPath->PathPoints[1] - Feet).GetSafeNormal2D();
                const auto* DirectPath = CompletePath(*this, LastSeen);
                if (DirectPath && DirectPath->PathPoints.Num() >= 2 &&
                    FVector::DotProduct(First, (DirectPath->PathPoints[1] - Feet).GetSafeNormal2D()) < .65 &&
                    StartTrick(AI, EPredatorTrick::CutAhead, nullptr, Ahead, Now))
                    return true;
            }
        }
        return StartTrick(AI, EPredatorTrick::Feint, nullptr, Feet + (Feet - LastSeen).GetSafeNormal2D() * 240.f, Now);
    }

    if (Tier.bDoorTrick && Now - DoorObservedAt < 14.)
    {
        if (auto* Door = ObservedDoor.Get(); Door &&
            ((bObservedDoorClosed && !Door->IsOpenRequested()) ||
                (!bObservedDoorClosed && Door->CanTrickClose() && Door->IsFullyOpen())))
        {
            FVector Center, Width;
            double HalfWidth;
            if (Door->GetDoorway(Center, Width, HalfWidth))
            {
                const FVector Normal = FVector::CrossProduct(FVector::UpVector, Width);
                const double Side = FMath::Sign(FVector::DotProduct(Feet - Center, Normal));
                FVector Stage = Center + Normal * Side * 150.;
                Stage.Z = Feet.Z;
                if (FVector::DistSquared2D(Stage, Feet) <= FMath::Square(700.f) &&
                    StartTrick(AI, bObservedDoorClosed ? EPredatorTrick::OpenDoor : EPredatorTrick::CloseDoor, Door, Stage, Now))
                {
                    ObservedDoor.Reset();
                    return true;
                }
            }
        }
    }
    if (Tier.bItemTrick)
    {
        for (AHousePickup* Pickup : TActorRange<AHousePickup>(GetWorld()))
        {
            if (Pickup->CanBeMovedByDemon() && FVector::DistSquared2D(Pickup->GetActorLocation(), Feet) <= FMath::Square(500.f) &&
                !IsVisibleToPlayer(*Player, Pickup->GetActorLocation(), Pickup) &&
                StartTrick(AI, EPredatorTrick::MovePickup, Pickup, Pickup->GetActorLocation(), Now))
                return true;
        }
    }
    if (Tier.bLightTrick)
    {
        for (APointLight* Light : TActorRange<APointLight>(GetWorld()))
        {
            const auto* Component = Light->GetLightComponent();
            FVector Stage = Light->GetActorLocation();
            Stage.Z = Feet.Z;
            const FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonRoomLight), true, this);
            if (Component && Component->Mobility == EComponentMobility::Movable &&
                FVector::DistSquared(Light->GetActorLocation(), GetActorLocation()) <= FMath::Square(430.f) &&
                !GetWorld()->LineTraceTestByChannel(GetActorLocation(), Light->GetActorLocation(), ECC_Visibility, Query) &&
                StartTrick(AI, EPredatorTrick::ToggleLight, Light, Stage, Now))
                return true;
        }
    }
    return false;
}

void AHouseDemon::UpdateBell(bool bHunting, double Now)
{
    bool bAudible = bHunting && bBellAudible;
    if (bHunting && Now >= NextBellRoll)
    {
        NextBellRoll = Now + 2.5;
        bAudible = FMath::FRand() < GetIntensityTier().CueProbability;
    }
    if (bAudible == bBellAudible) return;
    bBellAudible = bAudible;
    OnBellAudibilityChanged(bAudible);
    LogBehavior(bAudible ? TEXT("bell audible") : TEXT("bell silent"));
}
