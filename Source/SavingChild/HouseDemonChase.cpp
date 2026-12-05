#include "HouseDemon.h"

#include "AIController.h"
#include "Components/CapsuleComponent.h"
#include "Engine/HitResult.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "Navigation/PathFollowingComponent.h"
#include "SavingChild.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseDemonChase, Log, All);

namespace
{
constexpr double FeelerLength = 100.;
constexpr double SideHoldSeconds = .8;
constexpr double SteerStallSeconds = 1.;
constexpr double ModeHoldSeconds = 1.;
constexpr double RouteCommitSeconds = 1.5;
constexpr double ProgressCm = 30.;
constexpr double SlideProgressCm = 12.;
constexpr double FloorEnterCm = 110.;
constexpr double FloorLeaveCm = 90.;
static TAutoConsoleVariable<int32> CVarDebugChase(TEXT("HouseDemon.DebugChase"), 0,
    TEXT("Log House Demon sight, steering, route and interruption decisions."));

enum class EObstacle : uint8 { Clear, Step, Small, Large, Door };

struct FFeeler
{
    EObstacle Obstacle = EObstacle::Clear;
    FHitResult Hit;
    double Clearance = 1.;

    bool CanAdvance() const { return Obstacle == EObstacle::Clear || Obstacle == EObstacle::Step; }
};

const TCHAR* Describe(EObstacle Obstacle)
{
    switch (Obstacle)
    {
    case EObstacle::Clear: return TEXT("clear");
    case EObstacle::Step: return TEXT("step");
    case EObstacle::Small: return TEXT("small");
    case EObstacle::Large: return TEXT("large");
    case EObstacle::Door: return TEXT("door");
    }
    return TEXT("unknown");
}
}

void AHouseDemon::BeginChase(AAIController& AI, double Now)
{
    if (!bChasing)
    {
        bWalkedOffLedgesBeforeChase = GetCharacterMovement()->bCanWalkOffLedges;
        GetCharacterMovement()->bCanWalkOffLedges = false;
    }
    AbortRouteKeepingVelocity(AI);
    ClearDoorWait();
    ClearLocalMove();
    RouteOutcome = EMoveOutcome::None;
    bChasing = true;
    bInvestigating = false;
    SearchEnds = 0.;
    ChaseMode = EChaseMode::Steer;
    ChaseModeChangedAt = Now - ModeHoldSeconds;
    ChaseRouteID = FAIRequestID::InvalidRequest;
    ChaseRouteStartedAt = 0.;
    LastChaseRouteGoal.Reset();
    LastChaseRouteBlocker.Reset();
    LastChaseRouteAttemptAt = Now - RouteCommitSeconds;
    ChaseSteerAngle = 0.f;
    ChaseSide = 0.f;
    ChaseSideUntil = 0.;
    bChaseOtherFloor = false;
    ResetChaseProgress(Now);
}

void AHouseDemon::EndChase(AAIController& AI)
{
    GetCharacterMovement()->bCanWalkOffLedges = bWalkedOffLedgesBeforeChase;
    bChasing = false;
    ClearDoorWait();
    ClearLocalMove();
    AbortRouteKeepingVelocity(AI);
    SetRunning(false);
    ResetProgress();
    bChaseStalled = false;
}

void AHouseDemon::ResetChaseProgress(double Now)
{
    ChaseProgressPosition = GetActorLocation();
    ChaseSlideOrigin = ChaseProgressPosition;
    ChaseSlideDirection = FVector::ZeroVector;
    ChaseForwardGain = 0.;
    ChaseLastProgressAt = Now;
    bChaseStalled = false;
    bChaseSteeringAroundBlocker = false;
    ChaseFeelerBlocker.Reset();
    ChaseLargeBlockSince.Reset();
}

bool AHouseDemon::HasChaseStalled(const FVector& Forward, double Now)
{
    const FVector Here = GetActorLocation();
    const FVector Delta = Here - ChaseProgressPosition;
    ChaseProgressPosition = Here;
    const double Advance = FVector::DotProduct(Delta, Forward);
    // Measure our advance, independently of how fast a visible target moves.
    ChaseForwardGain = FMath::Max(0., ChaseForwardGain + Advance);
    const bool bSlidAlongObstacle = bChaseSteeringAroundBlocker && Advance >= -1. &&
        FVector::DotProduct(Here - ChaseSlideOrigin, ChaseSlideDirection) >= SlideProgressCm;
    if (ChaseForwardGain >= ProgressCm || bSlidAlongObstacle)
    {
        ChaseForwardGain = 0.;
        ChaseSlideOrigin = Here;
        ChaseLastProgressAt = Now;
    }
    return Now - ChaseLastProgressAt >= SteerStallSeconds;
}

void AHouseDemon::TickChaseSteering()
{
    if (!bChasing || WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing ||
        (ChaseMode == EChaseMode::Route && RouteID == ChaseRouteID && RouteOutcome == EMoveOutcome::Moving))
        return;
    const FVector Forward = (LastSeen - GetNavAgentLocation()).GetSafeNormal2D();
    if (!Forward.IsNearlyZero())
        AddMovementInput(Forward.RotateAngleAxis(ChaseSteerAngle, FVector::UpVector));
}

bool AHouseDemon::UpdateChase(AAIController& AI, const APawn* Player, double Now)
{
    const FVector Feet = GetNavAgentLocation();
    const FVector Goal = LastSeen;
    const FVector Offset = Goal - Feet;
    const FVector Forward = Offset.GetSafeNormal2D();
    const double Distance = Offset.Size2D();
    const auto* Capsule = GetCapsuleComponent();
    const auto* Movement = GetCharacterMovement();
    const bool bWasOtherFloor = bChaseOtherFloor;
    bChaseOtherFloor = FMath::Abs(Offset.Z) > (bWasOtherFloor ? FloorLeaveCm : FloorEnterCm);
    const bool bFloorChanged = bChaseOtherFloor != bWasOtherFloor;
    const bool bRouting = ChaseMode == EChaseMode::Route && RouteOutcome == EMoveOutcome::Moving && RouteID == ChaseRouteID;
    const bool bDebug = CVarDebugChase.GetValueOnGameThread() != 0;

    if (WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing)
    {
        if (UpdateDoorTraversal(AI, Player, Now))
        {
            ResetChaseProgress(Now);
            ChaseDecisionReason = TEXT("physical door traversal");
            return true;
        }
        ChaseDecisionReason = TEXT("door cleared or released");
    }

    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonChaseFeeler), false, this);
    if (Player) Query.AddIgnoredActor(Player);
    const FCollisionResponseParams Responses(Capsule->GetCollisionResponseToChannels());
    const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
    const FVector Start = GetActorLocation() + FVector(0, 0, 2);
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(
        Capsule->GetScaledCapsuleRadius() - 1.f, Capsule->GetScaledCapsuleHalfHeight() - 1.f);
    const double Length = FMath::Min(FeelerLength, Distance);
    const auto Probe = [&](float Angle)
    {
        FFeeler Result;
        const FVector Direction = Forward.RotateAngleAxis(Angle, FVector::UpVector);
        if (Length > 1. && GetWorld()->SweepSingleByChannel(Result.Hit, Start, Start + Direction * Length,
            FQuat::Identity, Channel, Shape, Query, Responses))
        {
            Result.Clearance = FMath::Clamp(Result.Hit.Distance / Length, 0., 1.);
            const auto* Door = Cast<AHouseDoor>(Result.Hit.GetActor());
            if (Door && Door->IsExitLocked())
            {
                Result.Obstacle = EObstacle::Large;
            }
            else if (Door && (!Door->IsOpenRequested() || !Door->IsFullyOpen()))
            {
                Result.Obstacle = EObstacle::Door;
            }
            else
            {
                const double Height = Result.Hit.ImpactPoint.Z - Feet.Z;
                const auto* Component = Result.Hit.GetComponent();
                const bool bLowContact = !Result.Hit.bStartPenetrating && Height >= -2. && Height <= Movement->MaxStepHeight;
                const bool bStep = bLowContact && Movement->CanStepUp(Result.Hit) &&
                    !GetWorld()->LineTraceTestByChannel(Feet + FVector(0, 0, Movement->MaxStepHeight + 2.),
                        Feet + FVector(0, 0, Movement->MaxStepHeight + 2.) +
                            Direction * (Result.Hit.Distance + Capsule->GetScaledCapsuleRadius()),
                        Channel, Query, Responses);
                const bool bSmallProp = Component && Component->Bounds.BoxExtent.GetMax() <= 45. &&
                    (Component->Mobility == EComponentMobility::Movable ||
                        Component->Bounds.BoxExtent.Z * 2. <= Movement->MaxStepHeight);
                Result.Obstacle = bStep ? EObstacle::Step : bSmallProp ? EObstacle::Small : EObstacle::Large;
            }
        }
        if (bDebug)
            ChaseFeelerSummary += FString::Printf(TEXT("%+.0f=%s/%.0fcm "), Angle, Describe(Result.Obstacle),
                Result.CanAdvance() ? Length : Result.Hit.Distance);
        return Result;
    };

    const FFeeler Direct = Probe(0.f);
    if ((bRouting || Direct.Obstacle == EObstacle::Door) &&
        UpdateDoorTraversal(AI, Player, Now, Direct.Obstacle == EObstacle::Door ? &Direct.Hit : nullptr))
    {
        ResetChaseProgress(Now);
        ChaseDecisionReason = TEXT("closed panel physically blocks pursuit");
        return true;
    }

    if (!bChaseVisible && Distance <= 45. && FMath::Abs(Offset.Z) <= Movement->MaxStepHeight &&
        Direct.CanAdvance())
    {
        ChaseDecisionReason = TEXT("arrived at last sighting");
        return false;
    }

    if (ChaseMode == EChaseMode::Route)
    {
        const bool bFloorReached = bChaseRouteForFloor && !bChaseOtherFloor && Direct.CanAdvance();
        if (bRouting && !bFloorReached &&
            (Now - ChaseRouteStartedAt < RouteCommitSeconds || !Direct.CanAdvance() || bChaseOtherFloor))
        {
            bChaseStalled = false;
            ChaseDecisionReason = TEXT("following committed route");
            return true;
        }
        if (!bFloorChanged && !bFloorReached && Now - ChaseModeChangedAt < ModeHoldSeconds)
        {
            ChaseDecisionReason = TEXT("route ended; steer while mode timer settles");
            return true;
        }
        AbortRouteKeepingVelocity(AI);
        ChaseMode = EChaseMode::Steer;
        ChaseModeChangedAt = Now;
        ChaseRouteID = FAIRequestID::InvalidRequest;
        ResetChaseProgress(Now);
        ChaseDecisionReason = bFloorReached ? TEXT("same floor, clear feeler") : bRouting ?
            TEXT("committed route complete enough for direct approach") : TEXT("route ended; steer to target");
    }

    bChaseStalled = HasChaseStalled(Forward, Now);
    const bool bLargeBlock = Direct.Obstacle == EObstacle::Large;
    if (!bLargeBlock)
    {
        ChaseLargeBlockSince.Reset();
        ChaseFeelerBlocker.Reset();
    }
    else if (!ChaseLargeBlockSince.IsSet() || ChaseFeelerBlocker.Get() != Direct.Hit.GetComponent())
    {
        ChaseFeelerBlocker = Direct.Hit.GetComponent();
        ChaseLargeBlockSince = Now;
    }
    const bool bLargeStall = bChaseStalled && ChaseLargeBlockSince.IsSet() &&
        Now - ChaseLargeBlockSince.GetValue() >= SteerStallSeconds;
    const bool bNewRouteEpisode = !LastChaseRouteGoal.IsSet() ||
        bLastChaseRouteForFloor != bChaseOtherFloor ||
        FVector::DistSquared2D(LastChaseRouteOrigin, Feet) >= FMath::Square(120.) ||
        (bChaseOtherFloor && FVector::DistSquared(LastChaseRouteGoal.GetValue(), Goal) >= FMath::Square(150.)) ||
        (!bChaseOtherFloor && (LastChaseRouteBlocker.Get() != Direct.Hit.GetComponent() ||
            FVector::DotProduct((LastChaseRouteGoal.GetValue() - Feet).GetSafeNormal2D(), Forward) < .5));
    if ((bChaseOtherFloor || bLargeStall) && bNewRouteEpisode &&
        (bFloorChanged || (Now - ChaseModeChangedAt >= ModeHoldSeconds &&
            Now - LastChaseRouteAttemptAt >= RouteCommitSeconds)))
    {
        const bool bHadAttempt = LastChaseRouteGoal.IsSet();
        LastChaseRouteGoal = Goal;
        LastChaseRouteOrigin = Feet;
        LastChaseRouteBlocker = Direct.Hit.GetComponent();
        LastChaseRouteAttemptAt = Now;
        bLastChaseRouteForFloor = bChaseOtherFloor;
        ChaseDecisionReason = bChaseOtherFloor ? TEXT("route request: other floor") :
            TEXT("route request: large obstacle, no steering or slide progress");
        LogChaseEvent(bHadAttempt ? TEXT("route request for a new obstruction or floor episode") : ChaseDecisionReason);
        if (RequestRoute(AI, Goal, 5.f, true, true, false) == EMoveOutcome::Moving)
        {
            ChaseMode = EChaseMode::Route;
            ChaseRouteID = RouteID;
            ChaseModeChangedAt = ChaseRouteStartedAt = Now;
            bChaseRouteForFloor = bChaseOtherFloor;
            ChaseSteerAngle = 0.f;
            return true;
        }
        if (const auto* Door = Cast<AHouseDoor>(Direct.Hit.GetActor()); Door && Door->IsExitLocked() && !bChaseVisible)
        {
            EndChase(AI);
            ChaseDecisionReason = TEXT("last sighting unreachable beyond secured exit");
            return true;
        }
        ChaseDecisionReason = TEXT("route unavailable; keep steering");
    }

    float BestAngle = 0.f;
    if (!Direct.CanAdvance())
    {
        double BestScore = Direct.Clearance;
        const float PreferredSide = Now < ChaseSideUntil ? ChaseSide : 0.f;
        for (float Angle : {20.f, -20.f, 40.f, -40.f, 70.f, -70.f, 100.f, -100.f})
        {
            const FFeeler Candidate = Probe(Angle);
            // The outer feelers describe the obstacle. They never produce a
            // backward input vector.
            if (FMath::Abs(Angle) >= 90.f) continue;
            const double Clearance = Candidate.CanAdvance() ? 1. : Candidate.Clearance;
            const bool bOppositeSide = PreferredSide != 0.f && FMath::Sign(Angle) != PreferredSide;
            const double Score = Clearance * (Candidate.CanAdvance() ? 2. : 1.) -
                FMath::Abs(Angle) / 240. - (bOppositeSide ? 2. : 0.);
            if (Score <= BestScore) continue;
            BestScore = Score;
            BestAngle = Angle;
        }
        if (!FMath::IsNearlyZero(BestAngle) && (Now >= ChaseSideUntil || ChaseSide != FMath::Sign(BestAngle)))
        {
            ChaseSide = FMath::Sign(BestAngle);
            ChaseSideUntil = Now + SideHoldSeconds;
        }
    }
    ChaseSteerAngle = BestAngle;
    bChaseSteeringAroundBlocker = !Direct.CanAdvance();
    FVector Slide = Forward.RotateAngleAxis(BestAngle, FVector::UpVector);
    if (bChaseSteeringAroundBlocker && FMath::IsNearlyZero(BestAngle))
    {
        const FVector Normal = Direct.Hit.ImpactNormal.GetSafeNormal2D();
        Slide = FVector::VectorPlaneProject(Forward, Normal).GetSafeNormal2D();
    }
    if (FVector::DotProduct(ChaseSlideDirection, Slide) < .5)
        ChaseSlideOrigin = GetActorLocation();
    ChaseSlideDirection = Slide;
    return true;
}

void AHouseDemon::LogChaseDecision(double Now) const
{
    if (CVarDebugChase.GetValueOnGameThread() == 0) return;
    const bool bDoor = WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing;
    const TCHAR* State = bChasing ? (bChaseVisible ? TEXT("Chase") : TEXT("LastSeen")) :
        bInvestigating ? TEXT("Investigate") : SearchEnds > Now ? TEXT("Search") : TEXT("Inactive");
    UE_LOG(LogHouseDemonChase, Log,
        TEXT("t=%.2f state=%s visible=%d target_cm=%.0f speed_cm_s=%.0f angle=%.0f feelers=[%s] mode=%s route_age=%.2f stall=%d reason=%s"),
        Now, State, bChaseVisible, bChasing || bChaseVisible ? FVector::Dist(GetNavAgentLocation(), LastSeen) : 0.,
        GetVelocity().Size2D(), ChaseSteerAngle, ChaseFeelerSummary.IsEmpty() ? TEXT("none") : *ChaseFeelerSummary,
        bDoor ? TEXT("Door") : bChasing && ChaseMode == EChaseMode::Route ? TEXT("Route") : TEXT("Steer"),
        bChasing && ChaseMode == EChaseMode::Route ? Now - ChaseRouteStartedAt : 0., bChaseStalled, ChaseDecisionReason);
}

void AHouseDemon::LogChaseEvent(const TCHAR* Reason) const
{
    if (CVarDebugChase.GetValueOnGameThread() != 0)
        UE_LOG(LogHouseDemonChase, Log, TEXT("t=%.2f event=%s"), GetWorld()->GetTimeSeconds(), Reason);
}
