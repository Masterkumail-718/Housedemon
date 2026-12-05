#include "HouseDemon.h"
#include "HouseExitState.h"

#include "AIController.h"
#include "Components/CapsuleComponent.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "SavingChild.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseDemonPeek, Log, All);

namespace
{
constexpr double PeekScanInterval = 3.;
constexpr double PeekAreaInterval = 5.;
constexpr double FirstPeekDelay = 60.;
constexpr double PeekGrid = 400.;
constexpr int32 MaxCachedPoints = 24;
constexpr int32 MaxPathChecks = 6;
constexpr int32 MaxPathSamples = 48;

TAutoConsoleVariable<float> CVarDemonPeekFrequency(TEXT("HouseDemon.PeekFrequency"), 1.f,
    TEXT("Automatic PEEK frequency multiplier. Zero disables automatic peeks."));

FAutoConsoleCommandWithWorld ForcePeekCommand(TEXT("HouseDemon.ForcePeek"),
    TEXT("Try a PEEK now, bypassing its time schedule. Detection, action budget and visibility still apply."),
    FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
    {
        if (World && World->IsGameWorld())
        {
            for (AHouseDemon* Demon : TActorRange<AHouseDemon>(World))
                if (Demon->ForcePeek()) return;
        }
        UE_LOG(LogHouseDemonPeek, Log, TEXT("ForcePeek: no demon could start a valid peek in this world"));
    }));
}

void AHouseDemon::LogPeek(const TCHAR* Message, bool bForced) const
{
    if (bForced)
    {
        UE_LOG(LogHouseDemonPeek, Log, TEXT("%s: %s"), *GetName(), Message);
    }
    else
        LogAwareness(Message);
}

void AHouseDemon::AdvancePeekSchedule(double Now)
{
    if (PeekFirstAllowedAt <= 0.) PeekFirstAllowedAt = Now + FirstPeekDelay;
    if (PeekLastClock > 0. && PeekPhase == EPeekPhase::None)
        PeekTimeRemaining -= (Now - PeekLastClock) * FMath::Max(0.f, CVarDemonPeekFrequency.GetValueOnGameThread());
    PeekLastClock = Now;
}

const TCHAR* AHouseDemon::GetPeekBlockReason(double Now) const
{
    if (bChasing) return TEXT("pursuit active");
    if (bAwarenessVisible) return TEXT("player already sensed");
    if (DetectionMeter >= .5f) return TEXT("awareness at or above 0.5");
    if (!CanToy(Now)) return TEXT("capture protection");
    if (bInvestigating || !EvidencePoints.IsEmpty() || SpotLookTarget.IsSet() || SearchEnds > Now || HeardEvidence.IsSet())
        return TEXT("investigation or look active");
    if (PeekPhase != EPeekPhase::None || Trick != EPredatorTrick::None || BreatherTravelEnds > 0. || BreatherEnds > 0.)
        return TEXT("toy action or retreat active");
    if (WaitingDoor.IsValid() || LocalTarget.IsSet() || GetCharacterMovement()->IsFalling())
        return TEXT("doorway traversal, local recovery, or airborne");
    return nullptr;
}

bool AHouseDemon::ForcePeek()
{
    const APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
    auto* AI = Cast<AAIController>(GetController());
    if (!Player || !AI)
    {
        LogPeek(TEXT("ForcePeek skipped: no player or demon controller"), true);
        return false;
    }
    const auto* Character = Cast<ASavingChildCharacter>(Player);
    float Exposure = 0.f;
    if ((Character && (Character->IsBeingCaptured() || Character->IsCaptureProtected())) ||
        SensePlayer(*Player, !bChasing, Exposure) != ESightZone::None)
    {
        LogPeek(TEXT("ForcePeek skipped: current sight or capture protection"), true);
        return false;
    }
    return TryStartPeek(*AI, *Player, GetWorld()->GetTimeSeconds(), true);
}

bool AHouseDemon::CanPlayerSeePeek(const APawn& Player, const FVector& Feet, bool bRequireInFrame) const
{
    const auto* Character = Cast<ASavingChildCharacter>(&Player);
    const FVector Eye = Character ? Character->GetEyesLocation() : Player.GetPawnViewLocation();
    const FVector Head = Feet + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 76.);
    if (bRequireInFrame)
    {
        const auto* PC = Cast<APlayerController>(Player.GetController());
        if (!PC) return IsVisibleToPlayer(Player, Head, this);

        int32 Width = 0, Height = 0;
        FVector2D Screen;
        PC->GetViewportSize(Width, Height);
        if (Width <= 0 || Height <= 0) return IsVisibleToPlayer(Player, Head, this);
        if (!PC->ProjectWorldLocationToScreen(Head, Screen) || Screen.X < 0. || Screen.X >= Width ||
            Screen.Y < 0. || Screen.Y >= Height)
            return false;
    }

    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonPeekPlayerView), true, &Player);
    Query.AddIgnoredActor(this);
    if (!GetWorld()->LineTraceTestByChannel(Eye, Head, ECC_Visibility, Query)) return true;
    return !bRequireInFrame && !GetWorld()->LineTraceTestByChannel(
        Eye, Feet + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight()), ECC_Visibility, Query);
}

void AHouseDemon::RefreshPeekCandidates(const APawn& Player, double Now)
{
    if (Now < NextPeekScan) return;
    NextPeekScan = Now + PeekScanInterval;
    PeekCandidates.Reset();
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav) return;
    if (!PeekArea.IsSet() || Now >= NextPeekAreaRefresh)
    {
        const FVector Feet = Player.GetNavAgentLocation();
        PeekArea = FVector(FMath::GridSnap(Feet.X, PeekGrid), FMath::GridSnap(Feet.Y, PeekGrid),
            FMath::GridSnap(Feet.Z, 80.));
        NextPeekAreaRefresh = Now + PeekAreaInterval;
    }

    RefreshSearchRestrictions();
    const FVector Area = PeekArea.GetValue();
    const double HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const double Radius = GetCapsuleComponent()->GetScaledCapsuleRadius();
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonPeekCoarseSight), true, this);
    const auto FindCoverPair = [&](const FVector& Hint, const FVector& Edge, bool bDoorway)
    {
        if (PeekCandidates.Num() >= MaxCachedPoints) return;
        FNavLocation Reveal;
        if (!Nav->ProjectPointToNavigation(Hint, Reveal, FVector(65, 65, 85)) ||
            !IsSearchPointAllowed(Reveal.Location))
            return;

        const FVector Head = Reveal.Location + FVector(0, 0, HalfHeight + 76.);
        // Take samples inside the coarse cell so a snapped center inside a wall
        // doesn't suppress the whole cell. These offsets do not depend on the player.
        const FVector Across = FVector::CrossProduct(FVector::UpVector, (Head - Area).GetSafeNormal2D());
        TOptional<FVector> CoarseEye;
        for (const double Offset : {0., -140., 140.})
        {
            const FVector Eye = Area + FVector(0, 0, 115.) + Across * Offset;
            if (!GetWorld()->LineTraceTestByChannel(Eye, Head, ECC_Visibility, Query))
            {
                CoarseEye = Eye;
                break;
            }
        }
        if (!CoarseEye.IsSet()) return;

        for (const double Side : {-1., 1.})
        {
            FNavLocation Cover;
            if (!Nav->ProjectPointToNavigation(Reveal.Location + Edge * Side * 120., Cover, FVector(48, 48, 65)) ||
                !IsSearchPointAllowed(Cover.Location))
                continue;
            const FVector Step = Reveal.Location - Cover.Location;
            if (Step.SizeSquared2D() < FMath::Square(45.) || Step.SizeSquared2D() > FMath::Square(170.) ||
                FMath::Abs(Step.Z) > GetCharacterMovement()->MaxStepHeight ||
                FVector::DotProduct(Step.GetSafeNormal2D(), (Area - Cover.Location).GetSafeNormal2D()) > .22)
                continue;
            if (GetWorld()->LineTraceTestByChannel(CoarseEye.GetValue(),
                Cover.Location + FVector(0, 0, HalfHeight + 76.), ECC_Visibility, Query) &&
                !PeekCandidates.ContainsByPredicate([&Reveal, &Cover](const FPeekCandidate& Other)
                {
                    return FVector::DistSquared2D(Reveal.Location, Other.Reveal) < FMath::Square(55.) &&
                        FVector::DistSquared2D(Cover.Location, Other.Cover) < FMath::Square(55.);
                }))
            {
                PeekCandidates.Add({Reveal.Location, Cover.Location, bDoorway});
                return;
            }
        }
    };

    const double MaxDistance = FMath::Max(1.f, FMath::Max(PeekMinDistance, PeekMaxDistance));
    int32 CheckedDoors = 0;
    for (AHouseDoor* Door : TActorRange<AHouseDoor>(GetWorld()))
    {
        FVector Center, Width;
        double HalfWidth;
        if (!Door->IsFullyOpen() || !Door->GetDoorway(Center, Width, HalfWidth) ||
            FMath::Abs(Center.Z - Area.Z) > 240. || HalfWidth <= Radius ||
            FVector::DistSquared2D(Center, Area) > FMath::Square(MaxDistance + PeekGrid))
            continue;
        const FVector Normal = FVector::CrossProduct(FVector::UpVector, Width);
        const double FarSide = FVector::DotProduct(Center - Area, Normal) >= 0. ? 1. : -1.;
        Center.Z = Area.Z;
        for (const double Side : {-1., 1.})
            FindCoverPair(Center + Width * Side * FMath::Max(0., HalfWidth - Radius - 8.) +
                Normal * FarSide * (Radius + 36.), Width, true);
        if (++CheckedDoors >= 8) break;
    }

    // Project pairs on adjacent navigation near a sightline. Opposite visibility
    // for the two points identifies a corner or opening edge on a walkable floor.
    const double StartAngle = ++PeekScanCount * 13.;
    const double MinDistance = FMath::Max(1.f, PeekMinDistance);
    const double PreferredMin = FMath::Clamp(PeekPreferredDistance.X, MinDistance, MaxDistance);
    const double PreferredMax = FMath::Clamp(PeekPreferredDistance.Y, PreferredMin, MaxDistance);
    for (int32 DirectionIndex = 0; DirectionIndex < 12 && PeekCandidates.Num() < MaxCachedPoints; ++DirectionIndex)
    {
        const FVector Along = FVector::ForwardVector.RotateAngleAxis(StartAngle + DirectionIndex * 30., FVector::UpVector);
        const FVector Across = FVector::CrossProduct(FVector::UpVector, Along);
        for (const double Range : {PreferredMin, (PreferredMin + PreferredMax) * .5, PreferredMax,
            FMath::Lerp(MinDistance, PreferredMin, .4), FMath::Lerp(PreferredMax, MaxDistance, .65)})
            FindCoverPair(Area + Along * Range, Across, false);
    }
    PeekCandidates.Sort([&Area, PreferredMin, PreferredMax](const FPeekCandidate& A, const FPeekCandidate& B)
    {
        const auto Score = [&Area, PreferredMin, PreferredMax](const FPeekCandidate& Candidate)
        {
            const double Distance = FVector::Dist2D(Candidate.Reveal, Area);
            return FMath::Abs(Distance - FMath::Clamp(Distance, PreferredMin, PreferredMax)) +
                (Candidate.bDoorway ? 0. : 25.);
        };
        return Score(A) < Score(B);
    });
}

bool AHouseDemon::TryStartPeek(AAIController& AI, const APawn& Player, double Now, bool bForced)
{
    if (!bForced && (PeekFirstAllowedAt <= 0. || Now < NextPeekAttempt || Now < PeekFirstAllowedAt || PeekTimeRemaining > 0. ||
        CVarDemonPeekFrequency.GetValueOnGameThread() <= 0.f))
        return false;

    if (const TCHAR* Reason = GetPeekBlockReason(Now))
    {
        if (bForced) LogPeek(*FString::Printf(TEXT("ForcePeek skipped: %s"), Reason), true);
        return false;
    }
    if (!HasToySequenceBudget(Now))
    {
        if (bForced) LogPeek(TEXT("ForcePeek skipped: shared toy action budget exhausted"), true);
        return false;
    }

    NextPeekAttempt = Now + PeekScanInterval;
    if (CanPlayerSeePeek(Player, GetNavAgentLocation(), false))
    {
        if (bForced || IsAwarenessDebugEnabled()) LogPeek(TEXT("peek skipped: starting position exposed"), bForced);
        return false;
    }

    RefreshPeekCandidates(Player, Now);
    const FVector Feet = GetNavAgentLocation();
    const FVector PlayerFeet = Player.GetNavAgentLocation();
    const double HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector CenterOffset(0, 0, HalfHeight);
    const double MinDistance = FMath::Max(1.f, PeekMinDistance);
    const double MaxDistance = FMath::Max(MinDistance, double(PeekMaxDistance));
    int32 ViewRejected = 0;
    int32 RangeRejected = 0;
    int32 EdgeRejected = 0;
    int32 PathChecks = 0;
    int32 ExposedPaths = 0;
    int32 UnusablePaths = 0;
    RefreshSearchRestrictions();

    for (const FPeekCandidate& Candidate : PeekCandidates)
    {
        const double Distance = FVector::Dist2D(Candidate.Reveal, PlayerFeet);
        if (Distance < MinDistance || Distance > MaxDistance ||
            Distance + 10. < FVector::Dist2D(Candidate.Cover, PlayerFeet))
        {
            ++RangeRejected;
            continue;
        }
        if (!CanPlayerSeePeek(Player, Candidate.Reveal, true) || CanPlayerSeePeek(Player, Candidate.Cover, false))
        {
            ++ViewRejected;
            continue;
        }
        if (!IsSearchPointAllowed(Candidate.Reveal) || !IsSearchPointAllowed(Candidate.Cover) ||
            !HasWalkableRoute(Candidate.Cover + CenterOffset, Candidate.Reveal + CenterOffset) ||
            !HasWalkableRoute(Candidate.Reveal + CenterOffset, Candidate.Cover + CenterOffset))
        {
            ++EdgeRejected;
            continue;
        }

        ++PathChecks;
        auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(this, Feet, Candidate.Cover, this);
        const bool bAtCover = FVector::DistSquared(Feet, Candidate.Cover) <= FMath::Square(12.);
        const auto* Exits = GetWorld()->GetGameState<AHouseExitState>();
        if (!bAtCover && (!Path || !Path->IsValid() || Path->IsPartial() || Path->PathPoints.Num() < 2 ||
            (Exits && Exits->PathCrossesLockedExit(*Path->GetPath()))))
        {
            ++UnusablePaths;
            if (PathChecks >= MaxPathChecks) break;
            continue;
        }

        double Length = 0.;
        int32 Samples = 0;
        bool bHiddenPath = true;
        if (!bAtCover)
        {
            FVector From = Feet;
            for (const FVector& To : Path->PathPoints)
            {
                const double LegLength = FVector::Dist(From, To);
                Length += LegLength;
                const int32 Steps = FMath::Max(1, FMath::CeilToInt(LegLength / 60.));
                if (Samples + Steps > MaxPathSamples)
                {
                    bHiddenPath = false;
                    ++UnusablePaths;
                    break;
                }
                Samples += Steps;
                for (int32 Step = 1; Step <= Steps; ++Step)
                {
                    const FVector Sample = FMath::Lerp(From, To, double(Step) / Steps);
                    if (FVector::DistSquared2D(Sample, PlayerFeet) < FMath::Square(MinDistance) ||
                        CanPlayerSeePeek(Player, Sample, false))
                    {
                        ++ExposedPaths;
                        bHiddenPath = false;
                        break;
                    }
                }
                if (!bHiddenPath) break;
                From = To;
            }
        }
        if (!bHiddenPath)
        {
            if (PathChecks >= MaxPathChecks) break;
            continue;
        }

        if (!bAtCover)
        {
            // Follow the path that passed the visibility samples.
            FAIMoveRequest Request(Candidate.Cover);
            Request.SetAcceptanceRadius(10.f);
            Request.SetReachTestIncludesAgentRadius(false);
            Request.SetReachTestIncludesGoalRadius(false);
            Request.SetAllowPartialPath(false);
            Request.SetProjectGoalLocation(false);
            Path->EnableRecalculationOnInvalidation(ENavigationOptionFlag::Disable);
            AbortRouteKeepingVelocity(AI);
            RouteID = FAIRequestID::InvalidRequest;
            RouteID = AI.RequestMove(Request, Path->GetPath());
            if (!RouteID.IsValid())
            {
                ++UnusablePaths;
                if (PathChecks >= MaxPathChecks) break;
                continue;
            }
            RouteGoal = Candidate.Cover;
            RouteOutcome = EMoveOutcome::Moving;
            RouteResult = TEXT("Moving to peek cover");
        }
        else
        {
            AI.StopMovement();
            RouteOutcome = EMoveOutcome::Arrived;
        }

        PeekReveal = Candidate.Reveal;
        PeekCover = Candidate.Cover;
        PeekPhase = EPeekPhase::Approach;
        PeekPhaseEnds = Now + 3. + Length / 85.;
        bForcedPeek = bForced;
        const FVector2D Interval = GetIntensityTier().PeekInterval;
        const double Short = FMath::Max(1., FMath::Min(Interval.X, Interval.Y));
        const double Long = FMath::Max(Short, FMath::Max(Interval.X, Interval.Y));
        PeekTimeRemaining = FMath::FRandRange(Short, Long);
        SetRunning(false);
        ResetProgress();
        RecordToyAction(Now);
        if (bForced || IsAwarenessDebugEnabled())
            LogPeek(*FString::Printf(TEXT("peek start candidates=%d point=%s cover=%s kind=%s distance=%.0f view=clear approach=hidden samples=%d"),
                PeekCandidates.Num(), *PeekReveal.ToCompactString(), *PeekCover.ToCompactString(),
                Candidate.bDoorway ? TEXT("doorway") : TEXT("corner"), Distance, Samples), bForced);
        return true;
    }

    if (bForced || IsAwarenessDebugEnabled())
        LogPeek(*FString::Printf(TEXT("peek skipped candidates=%d range_rejected=%d view_rejected=%d edge_rejected=%d exposed_approaches=%d unusable_paths=%d"),
            PeekCandidates.Num(), RangeRejected, ViewRejected, EdgeRejected, ExposedPaths, UnusablePaths), bForced);
    return false;
}

bool AHouseDemon::UpdatePeek(AAIController& AI, const APawn& Player, double Now)
{
    const FVector Feet = GetNavAgentLocation();
    const FVector PlayerFeet = Player.GetNavAgentLocation();
    const bool bTooClose = FVector::DistSquared2D(Feet, PlayerFeet) < FMath::Square(PeekWithdrawDistance);
    const bool bHeardNoise = HeardEvidence.IsSet() && Now - HeardEvidence->Noise.Time <= 3.;
    const bool bDisabled = !bForcedPeek && CVarDemonPeekFrequency.GetValueOnGameThread() <= 0.f;
    const TCHAR* RetreatReason = bDisabled ? TEXT("frequency disabled") : bTooClose ? TEXT("player approached") :
        bHeardNoise ? TEXT("heard noise") : nullptr;

    if (PeekPhase == EPeekPhase::Approach)
    {
        const bool bExposed = CanPlayerSeePeek(Player, Feet, false);
        if (RetreatReason || bExposed || Now >= PeekPhaseEnds)
        {
            EndPeek(AI, RetreatReason ? RetreatReason : bExposed ? TEXT("approach became exposed") : TEXT("approach timed out"));
            return false;
        }
        if (RouteOutcome == EMoveOutcome::Moving && !HasStalled(AI, PeekCover)) return true;
        const FVector Move = PeekReveal - Feet;
        const double RevealDistance = FVector::Dist2D(PeekReveal, PlayerFeet);
        RefreshSearchRestrictions();
        if (RouteOutcome != EMoveOutcome::Arrived || FVector::DistSquared(Feet, PeekCover) > FMath::Square(25.) ||
            RevealDistance < PeekMinDistance || RevealDistance > PeekMaxDistance ||
            RevealDistance + 10. < FVector::Dist2D(Feet, PlayerFeet) ||
            FVector::DotProduct(Move.GetSafeNormal2D(), (PlayerFeet - Feet).GetSafeNormal2D()) > .22 ||
            !IsSearchPointAllowed(PeekReveal) || !CanPlayerSeePeek(Player, PeekReveal, true) ||
            !HasWalkableRoute(GetActorLocation(), PeekReveal + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight())))
        {
            EndPeek(AI, TEXT("route or reveal no longer fair and reachable"));
            return false;
        }
        PeekPhase = EPeekPhase::Reveal;
        PeekPhaseEnds = Now + 2.5;
        SetLocalMove(AI, GetActorLocation() + Move, ELocalMove::Peek, PeekPhaseEnds);
        return true;
    }

    if (PeekPhase == EPeekPhase::Reveal && !RetreatReason)
    {
        // Finish the short, lateral reveal only if the player still has a view.
        if (!CanPlayerSeePeek(Player, PeekReveal, true))
            RetreatReason = TEXT("reveal left player's view");
        else if (LocalTarget.IsSet() && Now < PeekPhaseEnds)
            return true;
        else if (FVector::DistSquared(Feet, PeekReveal) <= FMath::Square(22.) && CanPlayerSeePeek(Player, Feet, true))
        {
            ClearLocalMove();
            GetCharacterMovement()->StopMovementImmediately();
            PeekPhase = EPeekPhase::Hold;
            const float Short = float(FMath::Max(.1, FMath::Min(PeekHoldSeconds.X, PeekHoldSeconds.Y)));
            const float Long = float(FMath::Max(double(Short), FMath::Max(PeekHoldSeconds.X, PeekHoldSeconds.Y)));
            const float Duration = FMath::FRandRange(Short, Long);
            PeekPhaseEnds = Now + Duration;
            StartLookAround(Now, Duration);
            if (bForcedPeek || IsAwarenessDebugEnabled())
                LogPeek(*FString::Printf(TEXT("peek hold duration=%.2f distance=%.0f view=clear"),
                    Duration, FVector::Dist2D(Feet, PlayerFeet)), bForcedPeek);
            return true;
        }
        else
            RetreatReason = TEXT("reveal blocked");
    }

    if (PeekPhase == EPeekPhase::Hold && !RetreatReason && Now < PeekPhaseEnds) return true;

    if (PeekPhase != EPeekPhase::Withdraw)
    {
        SearchEnds = 0.;
        PeekPhase = EPeekPhase::Withdraw;
        PeekPhaseEnds = Now + 2.5;
        SetLocalMove(AI, GetActorLocation() + PeekCover - Feet, ELocalMove::Peek, PeekPhaseEnds);
        LogPeek(*FString::Printf(TEXT("peek withdraw reason=%s"), RetreatReason ? RetreatReason : TEXT("hold complete")),
            bForcedPeek);
        return true;
    }

    if (LocalTarget.IsSet() && Now < PeekPhaseEnds) return true;
    const bool bBackInCover = FVector::DistSquared(Feet, PeekCover) <= FMath::Square(22.) &&
        !CanPlayerSeePeek(Player, Feet, false);
    EndPeek(AI, bBackInCover ? TEXT("back in cover") : TEXT("cover blocked or now visible"));
    return false;
}

void AHouseDemon::EndPeek(AAIController& AI, const TCHAR* Reason)
{
    if (bForcedPeek || IsAwarenessDebugEnabled())
        LogPeek(*FString::Printf(TEXT("peek %s reason=%s"),
            PeekPhase == EPeekPhase::Withdraw ? TEXT("end") : TEXT("abort"), Reason), bForcedPeek);
    PeekPhase = EPeekPhase::None;
    bForcedPeek = false;
    SearchEnds = 0.;
    ClearLocalMove();
    AbortRouteKeepingVelocity(AI);
    RouteOutcome = EMoveOutcome::None;
    ResetProgress();
}
