#include "HouseDemon.h"

#include "AIController.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "SavingChild.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseDemonBehavior, Log, All);

static TAutoConsoleVariable<int32> CVarDemonIntensity(TEXT("HouseDemon.Intensity"), 1,
    TEXT("House Demon intensity. 1 Early, 2 Rising, 3 Late, 4 Final."));
static TAutoConsoleVariable<int32> CVarDemonDebugBehavior(TEXT("HouseDemon.DebugBehavior"), 0,
    TEXT("Log House Demon behavior decisions and events."));

void AHouseDemon::InitializeIntensity()
{
    const FHouseDemonIntensityTier Early;
    auto Rising = Early;
    Rising.DoorOpenDelay = .18f;
    Rising.NoiseFooledChance = .55f;
    Rising.SearchPointCount = 2;
    Rising.CueProbability = .7f;
    Rising.TrickCooldown = 45.f;
    Rising.bItemTrick = true;
    auto Late = Rising;
    Late.DoorOpenDelay = .10f;
    Late.NoiseFooledChance = .25f;
    Late.SearchPointCount = 4;
    Late.CueProbability = .4f;
    Late.TrickCooldown = 32.f;
    Late.bLightTrick = true;
    Late.bFakeChase = true;
    auto Final = Late;
    Final.DoorOpenDelay = .05f;
    Final.NoiseFooledChance = .12f;
    Final.SearchPointCount = 6;
    Final.CueProbability = .2f;
    Final.TrickCooldown = 24.f;
    IntensityTiers = {Early, Rising, Late, Final};
}

const FHouseDemonIntensityTier& AHouseDemon::GetIntensityTier() const
{
    static const FHouseDemonIntensityTier Early;
    const int32 Index = FMath::Clamp(CVarDemonIntensity.GetValueOnGameThread(), 1, 4) - 1;
    return IntensityTiers.IsValidIndex(Index) ? IntensityTiers[Index] :
        IntensityTiers.IsEmpty() ? Early : IntensityTiers.Last();
}

float AHouseDemon::GetTierDoorDelay() const
{
    // Preserve the placed actor's existing baseline adjustment.
    return FMath::Max(0.f, DoorOpenDelay + GetIntensityTier().DoorOpenDelay - .25f);
}

void AHouseDemon::LogBehavior(const TCHAR* Decision) const
{
    if (CVarDemonDebugBehavior.GetValueOnGameThread() == 0) return;
    UE_LOG(LogHouseDemonBehavior, Log, TEXT("t=%.2f demon=%s tier=%d menace=%.2f decision=%s"),
        GetWorld()->GetTimeSeconds(), *GetName(), FMath::Clamp(CVarDemonIntensity.GetValueOnGameThread(), 1, 4),
        Menace, Decision);
}

void AHouseDemon::HearLanding(const UWorld* World, const FVector& Location, double Time)
{
    if (bChasing || World != GetWorld() ||
        FVector::DistSquared(GetActorLocation(), Location) > FMath::Square(LandingHearingRadius))
        return;
    HeardLanding = Location;
    HeardLandingTime = Time;
}

void AHouseDemon::BuildSearchPoints(const FVector& Origin, int32 Count, float Radius, bool bCheckCover)
{
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav) return;

    const float StartAngle = FMath::FRandRange(0.f, 360.f);
    for (int32 Index = 0; Index < FMath::Clamp(Count, 0, 8); ++Index)
    {
        // Alternate near and far points. The search deliberately leaves some
        // ground to cover on the return leg.
        const FVector Direction = FVector::ForwardVector.RotateAngleAxis(StartAngle + Index * 137.5f, FVector::UpVector);
        const FVector Guess = Origin + Direction * Radius * (Index % 2 == 0 ? .45f : .90f);
        FVector Sample = Guess;
        if (bCheckCover)
        {
            const FVector CheckHeight(0, 0, 65);
            FHitResult Hit;
            FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonSearchCover), false, this);
            if (GetWorld()->LineTraceSingleByChannel(Hit, Origin + CheckHeight, Guess + CheckHeight, ECC_Visibility, Query))
            {
                const auto* Component = Hit.GetComponent();
                if (!Cast<AHouseDoor>(Hit.GetActor()) && Component &&
                    Component->GetCollisionObjectType() != ECC_Pawn &&
                    Component->GetCollisionObjectType() != ECC_PhysicsBody)
                {
                    // Check an accessible side of the obstruction inferred
                    // from the route probe, without inspecting the player.
                    const FVector AlongCover = FVector::CrossProduct(FVector::UpVector, Hit.ImpactNormal).GetSafeNormal2D();
                    Sample = Hit.ImpactPoint - CheckHeight + Hit.ImpactNormal.GetSafeNormal2D() * 50. +
                        AlongCover * (Index % 2 == 0 ? 75. : -75.);
                }
            }
        }
        FNavLocation Point;
        if (Nav->ProjectPointToNavigation(Sample, Point, FVector(85, 85, 65)) &&
            !EvidencePoints.ContainsByPredicate([&Point](const FVector& Other)
            {
                return FVector::DistSquared(Other, Point.Location) < FMath::Square(75.f);
            }))
            EvidencePoints.Add(Point.Location);
    }
}

void AHouseDemon::PlanLostSightSearch()
{
    EvidenceGoal.Reset();
    EvidencePoints.Reset();
    const auto& Tier = GetIntensityTier();
    if (Tier.SearchPointCount <= 1 || FMath::FRand() < FMath::Clamp(Tier.NoiseFooledChance, .01f, 1.f))
    {
        LogBehavior(TEXT("search last sighting only"));
        return;
    }
    BuildSearchPoints(LastSeen, Tier.SearchPointCount - 1, LostSightSearchRadius, Tier.SearchPointCount >= 4);
    LogBehavior(TEXT("extend search around last sighting"));
}

void AHouseDemon::ConsiderLanding(AAIController& AI, double Now, bool bProtected)
{
    if (bChasing || !HeardLanding.IsSet() || WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing) return;
    const FVector Landing = HeardLanding.GetValue();
    HeardLanding.Reset();
    if (bProtected || Now - HeardLandingTime > 3.) return;

    const auto& Tier = GetIntensityTier();
    EvidencePoints.Reset();
    if (FMath::FRand() < FMath::Clamp(Tier.NoiseFooledChance, .01f, 1.f))
    {
        EvidencePoints.Add(Landing);
        LogBehavior(TEXT("fooled by landing"));
    }
    else
    {
        BuildSearchPoints(Landing, Tier.SearchPointCount, ImpactSearchRadius);
        LogBehavior(TEXT("search area near landing"));
    }
    if (!EvidencePoints.IsEmpty()) NextEvidencePoint(AI, Now);
}

bool AHouseDemon::NextEvidencePoint(AAIController& AI, double Now)
{
    EvidenceGoal.Reset();
    if (EvidencePoints.IsEmpty()) return false;
    EvidenceGoal = EvidencePoints[0];
    EvidencePoints.RemoveAt(0);
    SightDoor.Reset();
    ClearDoorWait();
    ClearLocalMove();
    AbortRouteKeepingVelocity(AI);
    RouteOutcome = EMoveOutcome::None;
    SearchEnds = 0.;
    InvestigationRetries = 0;
    bInvestigating = true;
    NextRouteAttempt = Now;
    ResetProgress();
    LogBehavior(TEXT("investigate evidence point"));
    return true;
}

bool AHouseDemon::UpdateMenace(AAIController& AI, bool bVisible, bool bNearby, bool bProtected, double Now)
{
    const float Seconds = MenaceSampleTime > 0. ? float(FMath::Clamp(Now - MenaceSampleTime, 0., .3)) : 0.f;
    MenaceSampleTime = Now;
    const float Rate = bNearby && !bProtected ? bVisible ? MenaceVisibleRate : MenaceNearbyRate : -MenaceDecayRate;
    if (!bAllowMenaceDuringChase && (bChasing || bVisible))
    {
        Menace = FMath::Clamp(Menace + Rate * Seconds, 0.f, 1.f);
        return false;
    }
    if (BreatherTravelEnds > 0.)
    {
        if (Now < BreatherTravelEnds &&
            (RouteOutcome == EMoveOutcome::Moving || WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing))
        {
            if (RouteOutcome == EMoveOutcome::Moving && HasStalled(AI, RouteGoal))
            {
                BreatherTravelEnds = 0.;
                AI.StopMovement();
            }
            else
            {
                UpdateDoorTraversal(AI, nullptr, Now);
                LogBehavior(TEXT("breather travel"));
                return true;
            }
        }
        const bool bReachedRetreat = RouteOutcome == EMoveOutcome::Arrived;
        BreatherTravelEnds = 0.;
        ClearLocalMove();
        ClearDoorWait();
        AI.StopMovement();
        if (!bReachedRetreat)
        {
            NextBreatherAttempt = Now + MenaceBreatherDuration;
            ResetProgress();
            LogBehavior(TEXT("breather route interrupted"));
            return false;
        }
        BreatherEnds = Now + MenaceBreatherDuration;
        LogBehavior(TEXT("breather pause"));
    }
    if (BreatherEnds > 0.)
    {
        if (Now < BreatherEnds)
        {
            LogBehavior(TEXT("breather resting"));
            return true;
        }
        BreatherEnds = 0.;
        NextBreatherAttempt = Now + MenaceBreatherDuration;
        ResetProgress();
        LogBehavior(TEXT("breather finished"));
        return false;
    }

    Menace = FMath::Clamp(Menace + Rate * Seconds, 0.f, 1.f);
    if (Menace < 1.f || !bNearby || bProtected || Now < NextBreatherAttempt || WaitingDoor.IsValid() ||
        LocalMode == ELocalMove::DoorCrossing)
        return false;

    NextBreatherAttempt = Now + 2.;
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav) return false;
    const FVector Feet = GetNavAgentLocation();
    FVector Away = bHasSighting ? (Feet - LastSeen).GetSafeNormal2D() : -GetActorForwardVector();
    if (Away.IsNearlyZero()) Away = -GetActorForwardVector();
    for (const float Angle : {0.f, 45.f, -45.f, 90.f, -90.f})
    {
        const FVector Hint = Feet + Away.RotateAngleAxis(Angle, FVector::UpVector) * 450.f;
        FNavLocation Candidate;
        if (!Nav->ProjectPointToNavigation(Hint, Candidate, FVector(100, 100, 75)) ||
            FVector::DistSquared2D(Feet, Candidate.Location) < FMath::Square(200.f))
            continue;
        // Must have a complete route before interrupting an existing chase.
        const auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(this, Feet, Candidate.Location, this);
        if (!Path || !Path->IsValid() || Path->IsPartial()) continue;

        const bool bWasChasing = bChasing;
        bChasing = false;
        if (RequestRoute(AI, Candidate.Location, 25.f, true, false, false) != EMoveOutcome::Moving)
        {
            bChasing = bWasChasing;
            continue;
        }
        if (bWasChasing) GetCharacterMovement()->bCanWalkOffLedges = bWalkedOffLedgesBeforeChase;
        if (bWasChasing || bVisible) LogChaseEvent(TEXT("breather started with chase opt-in"));
        ClearLocalMove();
        ClearDoorWait();
        bInvestigating = false;
        SearchEnds = 0.;
        SetRunning(false);
        ResetProgress();
        Menace = 0.f;
        BreatherTravelEnds = Now + 7.;
        LogBehavior(TEXT("breather started"));
        return true;
    }
    LogBehavior(TEXT("breather skipped: no reachable retreat"));
    return false;
}
