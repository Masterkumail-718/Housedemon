#include "HouseDemon.h"

#include "AIController.h"
#include "Components/PrimitiveComponent.h"
#include "EngineUtils.h"
#include "GeometryCache.h"
#include "Kismet/GameplayStatics.h"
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

static TAutoConsoleVariable<int32> CVarDemonDebugAwareness(TEXT("HouseDemon.DebugAwareness"), 0,
    TEXT("Log awareness, hearing, search plans and pacing decisions."));

void AHouseDemon::InitializeIntensity()
{
    const FHouseDemonIntensityTier Early;
    auto Rising = Early;
    Rising.DoorOpenDelay = .18f;
    Rising.NoiseFooledChance = .55f;
    Rising.DetectionFillRate = 1.f;
    Rising.DetectionDecayRate = .23f;
    Rising.ToySequenceCooldown = 55.f;
    Rising.PeekInterval = FVector2D(45., 70.);
    Rising.RestSeconds = FVector2D(2.5, 4.5);
    Rising.CueProbability = .7f;
    Rising.TrickCooldown = 45.f;
    Rising.bItemTrick = true;
    auto Late = Rising;
    Late.DoorOpenDelay = .10f;
    Late.NoiseFooledChance = .25f;
    Late.SearchPointCount = 3;
    Late.DetectionFillRate = 1.15f;
    Late.DetectionDecayRate = .20f;
    Late.ToySequenceCooldown = 42.f;
    Late.PeekInterval = FVector2D(35., 55.);
    Late.RestSeconds = FVector2D(2., 4.);
    Late.CueProbability = .4f;
    Late.TrickCooldown = 32.f;
    Late.bLightTrick = true;
    Late.bFakeChase = true;
    auto Final = Late;
    Final.DoorOpenDelay = .05f;
    Final.NoiseFooledChance = .12f;
    Final.DetectionFillRate = 1.30f;
    Final.DetectionDecayRate = .17f;
    Final.ToySequenceCooldown = 32.f;
    Final.PeekInterval = FVector2D(25., 40.);
    Final.RestSeconds = FVector2D(1.5, 3.5);
    Final.CueProbability = .2f;
    Final.TrickCooldown = 24.f;
    IntensityTiers = {Early, Rising, Late, Final};
    const auto AddNoise = [this](EHouseNoise Kind, float Radius, float Weight)
    {
        FHouseNoiseProfile Profile;
        Profile.Radius = Radius;
        Profile.Weight = Weight;
        HearingProfiles.Add(Kind, Profile);
    };
    AddNoise(EHouseNoise::Prone, 140.f, .18f);
    AddNoise(EHouseNoise::Crouch, 275.f, .35f);
    AddNoise(EHouseNoise::Walk, 560.f, .60f);
    AddNoise(EHouseNoise::Sprint, 900.f, .85f);
    AddNoise(EHouseNoise::Landing, 900.f, .72f);
    IgnoredNoiseKinds = {EHouseNoise::Door, EHouseNoise::Drawer, EHouseNoise::Locker};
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

bool AHouseDemon::IsAwarenessDebugEnabled() const
{
    return CVarDemonDebugAwareness.GetValueOnGameThread() != 0;
}

void AHouseDemon::LogAwareness(const TCHAR* Message) const
{
    if (!IsAwarenessDebugEnabled()) return;
    UE_LOG(LogHouseDemonBehavior, Log, TEXT("t=%.2f demon=%s tier=%d meter=%.2f menace=%.2f %s"),
        GetWorld()->GetTimeSeconds(), *GetName(), FMath::Clamp(CVarDemonIntensity.GetValueOnGameThread(), 1, 4),
        DetectionMeter, Menace, Message);
}

void AHouseDemon::UpdateAwareness(ESightZone Zone, float Exposure, const APawn* Player, double Now)
{
    const float Seconds = LastAwarenessTick > 0. ? float(FMath::Clamp(Now - LastAwarenessTick, 0., .3)) : 0.f;
    LastAwarenessTick = Now;
    const auto& Tier = GetIntensityTier();
    if (Zone == ESightZone::StandingProximity || (bChasing && Zone != ESightZone::None))
    {
        DetectionMeter = 1.f;
        return;
    }

    float Rate = -Tier.DetectionDecayRate;
    if (Player && Zone != ESightZone::None)
    {
        const auto* Character = Cast<ASavingChildCharacter>(Player);
        const auto* Body = Cast<ACharacter>(Player);
        const float Stance = Character && Character->IsProne() ? .38f : Body && Body->bIsCrouched ? .60f : 1.f;
        const float Motion = FMath::GetMappedRangeValueClamped(FVector2f(0.f, 570.f), FVector2f(.75f, 1.3f),
            float(Player->GetVelocity().Size2D()));
        const float Distance = FMath::Clamp(float(GetDistanceTo(Player) / SightRange), 0.f, 1.f);
        const bool bNear = Zone == ESightZone::Close || Zone == ESightZone::Rear;
        Rate = bNear ? (1.4f + Stance * .6f) * FMath::Max(.85f, Exposure) :
            FMath::Lerp(1.f, .45f, Distance) * Stance * Exposure;
        Rate *= Tier.DetectionFillRate * Motion;
    }
    DetectionMeter = FMath::Clamp(DetectionMeter + Rate * Seconds, 0.f, 1.f);
}

void AHouseDemon::HearNoise(const UWorld* World, const FHouseNoise& Noise)
{
    if (World != GetWorld()) return;
    const auto* Profile = HearingProfiles.Find(Noise.Kind);
    const float Radius = Profile ? Profile->Radius : 0.f;
    const double Distance = FVector::Dist(GetActorLocation(), Noise.Location);
    const bool bIgnored = Noise.bSilent || IgnoredNoiseKinds.Contains(Noise.Kind);
    const bool bHeard = !bIgnored && !bChasing && Profile && Profile->Weight > 0.f &&
        Radius > 0.f && Distance <= Radius;
    if (IsAwarenessDebugEnabled())
        LogAwareness(*FString::Printf(TEXT("noise type=%s radius=%.0f source=%s distance=%.0f result=%s"),
            *StaticEnum<EHouseNoise>()->GetNameStringByValue(static_cast<int64>(Noise.Kind)),
            Radius, *GetNameSafe(Noise.Source.Get()), Distance,
            bIgnored ? TEXT("ignored") : bHeard ? TEXT("heard") : TEXT("unheard")));
    if (!bHeard) return;

    const float Score = Profile->Weight * FMath::Lerp(1.f, .35f, float(Distance / Radius));
    if (!HeardEvidence.IsSet() || Noise.Time - HeardEvidence->Noise.Time > .65 || Score >= HeardEvidence->Score)
        HeardEvidence = FHeardEvidence{Noise, Score};
}

void AHouseDemon::RefreshSearchRestrictions()
{
    SearchExclusions.Reset();
    for (auto* Exclusion : TActorRange<AHouseDemonSearchExclusion>(GetWorld()))
        SearchExclusions.Add(Exclusion);

    SearchObjectives.Reset();
    if (SearchObjectiveTag.IsNone()) return;
    TArray<AActor*> Objectives;
    UGameplayStatics::GetAllActorsWithTag(this, SearchObjectiveTag, Objectives);
    for (auto* Objective : Objectives) SearchObjectives.Add(Objective);
}

bool AHouseDemon::IsSearchPointAllowed(const FVector& Point) const
{
    for (const auto& WeakExclusion : SearchExclusions)
        if (const auto* Exclusion = WeakExclusion.Get(); Exclusion && Exclusion->Contains(Point)) return false;

    for (const auto& WeakObjective : SearchObjectives)
        if (const auto* Objective = WeakObjective.Get(); Objective &&
            FMath::Abs(Objective->GetActorLocation().Z - Point.Z) <= 120. &&
            FVector::DistSquared2D(Objective->GetActorLocation(), Point) < FMath::Square(ObjectiveSearchGap))
            return false;
    return true;
}

void AHouseDemon::BuildSearchPoints(const FVector& Origin, int32 Count, float Radius, bool bCheckCover)
{
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    const float StartAngle = FMath::FRandRange(0.f, 360.f);
    const bool bBacktrack = FMath::FRand() < .3f;
    const int32 WalkCount = FMath::Clamp(Count, 0, 3);
    constexpr float Shrink[] = {1.f, .70f, .45f};
    const auto AddPoint = [&](int32 Step, ESearchPointKind Kind)
    {
        const bool bSpot = Kind == ESearchPointKind::Spot;
        const float Outer = Radius * Shrink[Step];
        if (Outer <= SearchInnerGap) return;
        const float Distance = FMath::Lerp(SearchInnerGap, Outer, Step % 2 ? .90f : .48f);
        const float Phase = Step == 2 && bBacktrack && !bSpot ? 18.f : Step * 137.5f + (bSpot ? 65.f : 0.f);
        for (int32 Attempt = 0; Attempt < 6; ++Attempt)
        {
            const FVector Direction = FVector::ForwardVector.RotateAngleAxis(
                StartAngle + Phase + Attempt * 60.f, FVector::UpVector);
            const FVector Guess = Origin + Direction * Distance;
            FVector Sample = Guess;
            if (bCheckCover && !bSpot && Attempt == 0)
            {
                const FVector Height(0, 0, 65);
                FHitResult Hit;
                const FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonSearchCover), false, this);
                if (GetWorld()->LineTraceSingleByChannel(Hit, Origin + Height, Guess + Height, ECC_Visibility, Query))
                {
                    const auto* Component = Hit.GetComponent();
                    if (!Cast<AHouseDoor>(Hit.GetActor()) && Component &&
                        Component->GetCollisionObjectType() != ECC_Pawn &&
                        Component->GetCollisionObjectType() != ECC_PhysicsBody)
                        Sample = Hit.ImpactPoint - Height + Hit.ImpactNormal.GetSafeNormal2D() * 50.;
                }
            }

            if (!bSpot)
            {
                FNavLocation Projected;
                if (!Nav || !Nav->ProjectPointToNavigation(Sample, Projected, FVector(85, 85, 65))) continue;
                Sample = Projected.Location;
            }
            const double ActualDistance = FVector::Dist2D(Origin, Sample);
            if (ActualDistance < SearchInnerGap || ActualDistance > Outer || !IsSearchPointAllowed(Sample)) continue;
            if (!bSpot && EvidencePoints.ContainsByPredicate([&Sample](const FSearchPoint& Other)
            {
                return Other.Kind == ESearchPointKind::Search &&
                    FVector::DistSquared2D(Other.Location, Sample) < FMath::Square(75.f);
            })) continue;

            EvidencePoints.Add({Sample, Kind, Step + 1});
            return;
        }
    };

    for (int32 Step = 0; Step < WalkCount; ++Step)
    {
        if (Step == 2) AddPoint(2, ESearchPointKind::Spot);
        AddPoint(Step, ESearchPointKind::Search);
    }
    if (WalkCount < 3) AddPoint(2, ESearchPointKind::Spot);
}

void AHouseDemon::LogSearchPlan() const
{
    if (!IsAwarenessDebugEnabled()) return;
    LogAwareness(*FString::Printf(TEXT("search origin=%s points=%d"),
        *SearchOrigin.Get(FVector::ZeroVector).ToCompactString(), EvidencePoints.Num()));
    for (const auto& Point : EvidencePoints)
        LogAwareness(*FString::Printf(TEXT("search plan kind=%s step=%d lead=%d point=%s"),
            Point.Kind == ESearchPointKind::Spot ? TEXT("SPOT") : TEXT("SEARCH"),
            Point.ShrinkStep, Point.bLead, *Point.Location.ToCompactString()));
}

void AHouseDemon::PlanLostSightSearch(double Now)
{
    EvidenceGoal.Reset();
    EvidencePoints.Reset();
    ActiveEvidenceScore = 0.f;
    SearchOrigin = LastSeen;
    SearchOriginTime = Now;
    RefreshSearchRestrictions();
    const auto& Tier = GetIntensityTier();
    BuildSearchPoints(LastSeen, Tier.SearchPointCount, LostSightSearchRadius, Tier.SearchPointCount >= 3);
    LogSearchPlan();
}

void AHouseDemon::ConsiderNoise(AAIController& AI, double Now, bool bProtected)
{
    if (bProtected)
    {
        HeardEvidence.Reset();
        return;
    }
    if (!HeardEvidence.IsSet()) return;
    if (Now - HeardEvidence->Noise.Time > 3.)
    {
        HeardEvidence.Reset();
        return;
    }
    if (Now < NextNoiseResponse || WaitingDoor.IsValid() || LocalMode == ELocalMove::DoorCrossing) return;

    const auto Evidence = HeardEvidence.GetValue();
    HeardEvidence.Reset();
    if (SearchOrigin.IsSet() && (bInvestigating || SpotLookTarget.IsSet() || SearchEnds > Now) &&
        Evidence.Noise.Kind != EHouseNoise::Landing && Now - SearchOriginTime < 5. &&
        (Evidence.Score < ActiveEvidenceScore || FVector::DistSquared2D(SearchOrigin.GetValue(),
            Evidence.Noise.Location) < FMath::Square(180.f))) return;

    CancelPacing(AI, TEXT("heard new evidence"));
    ClearSpot();
    SearchEnds = 0.;
    bInvestigating = false;
    NextNoiseResponse = Now + 1.;
    SearchOrigin = Evidence.Noise.Location;
    SearchOriginTime = Now;
    ActiveEvidenceScore = Evidence.Score;
    EvidencePoints.Reset();
    RefreshSearchRestrictions();

    const auto& Tier = GetIntensityTier();
    const FVector Origin = SearchOrigin.GetValue();
    if (IsSearchPointAllowed(Origin)) EvidencePoints.Add({Origin, ESearchPointKind::Search, 0, true});
    const bool bFooled = Evidence.Noise.Kind == EHouseNoise::Landing && FMath::FRand() < Tier.NoiseFooledChance;
    BuildSearchPoints(Origin, bFooled ? 0 : Tier.SearchPointCount, ImpactSearchRadius, Tier.SearchPointCount >= 3);
    LogAwareness(bFooled ? TEXT("search reason=fooled by landing") : TEXT("search reason=heard evidence"));
    LogSearchPlan();
    NextEvidencePoint(AI, Now);
}

void AHouseDemon::ClearSpot()
{
    SpotLookTarget.Reset();
    SpotTurnEnds = 0.;
    bToySpot = false;
}

void AHouseDemon::StartLookAround(double Now, float DurationLimit)
{
    if (!SearchClip) return;
    const float ClipDuration = SearchClip->CalculateDuration();
    SearchEnds = Now + (DurationLimit > 0.f ? FMath::Min(DurationLimit, ClipDuration) : ClipDuration);
    SearchTime = 0.f;
    SetRunning(false);
}

bool AHouseDemon::BeginSpot(AAIController& AI, const FVector& FacingPoint, double Now, bool bToy)
{
    if (!IsSearchPointAllowed(FacingPoint) || !IsSearchPointAllowed(GetNavAgentLocation())) return false;
    bInvestigating = false;
    ClearDoorWait();
    ClearLocalMove();
    AI.StopMovement();
    RouteOutcome = EMoveOutcome::None;
    SpotLookTarget = FacingPoint;
    SpotTurnEnds = Now + 2.;
    bToySpot = bToy;
    LogAwareness(*FString::Printf(TEXT("SPOT aim=%s"), *FacingPoint.ToCompactString()));
    return true;
}

bool AHouseDemon::UpdateSpot(double Now)
{
    if (!SpotLookTarget.IsSet()) return false;
    const FVector Point = SpotLookTarget.GetValue();
    const FVector Direction = (Point - GetActorLocation()).GetSafeNormal2D();
    if (Now < SpotTurnEnds && !Direction.IsNearlyZero() &&
        FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, Direction.Rotation().Yaw)) > 7.)
        return true;

    RefreshSearchRestrictions();
    const bool bAllowed = IsSearchPointAllowed(Point) && IsSearchPointAllowed(GetNavAgentLocation());
    SpotLookTarget.Reset();
    if (bAllowed)
        StartLookAround(Now, bToySpot ? 1.65f : 2.2f);
    else
    {
        ClearSpot();
        LogAwareness(TEXT("SPOT abort reason=restricted point"));
    }
    if (SearchEnds <= Now) bToySpot = false;
    return bAllowed;
}

bool AHouseDemon::NextEvidencePoint(AAIController& AI, double Now)
{
    EvidenceGoal.Reset();
    if (EvidencePoints.IsEmpty()) return false;
    RefreshSearchRestrictions();
    while (!EvidencePoints.IsEmpty())
    {
        const auto Point = EvidencePoints[0];
        EvidencePoints.RemoveAt(0);
        if (!IsSearchPointAllowed(Point.Location)) continue;
        if (Point.Kind == ESearchPointKind::Spot)
        {
            if (BeginSpot(AI, Point.Location, Now, false)) return true;
            continue;
        }
        EvidenceGoal = Point.Location;
        bEvidenceLead = Point.bLead;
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
        LogAwareness(*FString::Printf(TEXT("SEARCH selected step=%d point=%s"),
            Point.ShrinkStep, *Point.Location.ToCompactString()));
        return true;
    }
    return false;
}

bool AHouseDemon::UpdateMenace(AAIController& AI, bool bVisible, bool bNearby, bool bProtected, double Now)
{
    const float Seconds = MenaceSampleTime > 0. ? float(FMath::Clamp(Now - MenaceSampleTime, 0., .3)) : 0.f;
    MenaceSampleTime = Now;
    const float Rate = bNearby && !bProtected ? bVisible ? MenaceVisibleRate : MenaceNearbyRate : -MenaceDecayRate;
    Menace = FMath::Clamp(Menace + Rate * Seconds, 0.f, 1.f);
    if (bProtected || !CanToy(Now)) return false;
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
            NextBreatherAttempt = Now + 2.;
            ResetProgress();
            LogBehavior(TEXT("breather route interrupted"));
            return false;
        }
        const FVector2D Rest = GetIntensityTier().RestSeconds;
        BreatherEnds = Now + FMath::FRandRange(float(FMath::Max(.1, FMath::Min(Rest.X, Rest.Y))),
            float(FMath::Max(.1, FMath::Max(Rest.X, Rest.Y))));
        LogAwareness(*FString::Printf(TEXT("retreat rest seconds=%.2f"), BreatherEnds - Now));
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
        NextBreatherAttempt = Now + 2.;
        ResetProgress();
        LogBehavior(TEXT("breather finished"));
        return false;
    }

    if (Menace < 1.f || !bNearby || Now < NextBreatherAttempt || WaitingDoor.IsValid() ||
        LocalMode == ELocalMove::DoorCrossing || bInvestigating || !EvidencePoints.IsEmpty() ||
        SpotLookTarget.IsSet() || SearchEnds > Now || Trick != EPredatorTrick::None ||
        PeekPhase != EPeekPhase::None || !HasToySequenceBudget(Now))
        return false;

    NextBreatherAttempt = Now + 2.;
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav) return false;
    const FVector Feet = GetNavAgentLocation();
    RefreshSearchRestrictions();
    const auto Area = GetToyArea(Now);
    FVector Away = Area.IsSet() ? (Feet - Area.GetValue()).GetSafeNormal2D() : -GetActorForwardVector();
    if (Away.IsNearlyZero()) Away = -GetActorForwardVector();
    for (const float Angle : {0.f, 45.f, -45.f, 90.f, -90.f})
    {
        const FVector Hint = Feet + Away.RotateAngleAxis(Angle, FVector::UpVector) * 450.f;
        FNavLocation Candidate;
        if (!Nav->ProjectPointToNavigation(Hint, Candidate, FVector(100, 100, 75)) ||
            FVector::DistSquared2D(Feet, Candidate.Location) < FMath::Square(200.f) ||
            !IsSearchPointAllowed(Candidate.Location) ||
            (Area.IsSet() && FVector::DistSquared2D(Area.GetValue(), Candidate.Location) <=
                FVector::DistSquared2D(Area.GetValue(), Feet)))
            continue;
        const auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(this, Feet, Candidate.Location, this);
        if (!Path || !Path->IsValid() || Path->IsPartial()) continue;
        if (RequestRoute(AI, Candidate.Location, 25.f, true, false, false) != EMoveOutcome::Moving) continue;

        RecordToyAction(Now);
        LogAwareness(TEXT("toy action=retreat reason=menace peak"));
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
