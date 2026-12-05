#include "HouseDemon.h"
#include "HouseExitState.h"
#include "AIController.h"
#include "Navigation/PathFollowingComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GeometryCacheComponent.h"
#include "Kismet/GameplayStatics.h"
#include "NavigationSystem.h"
#include "NavigationPath.h"
#include "TimerManager.h"
#include "SavingChild.h"
#include "GeometryCache.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "UObject/ConstructorHelpers.h"
#include "HAL/IConsoleManager.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Misc/ScopeExit.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseDemon, Log, All);

static TAutoConsoleVariable<int32> CVarDebugStalls(TEXT("HouseDemon.DebugStalls"), 0,
    TEXT("Write one House Demon movement diagnostic per stall."));

AHouseDemon::AHouseDemon()
{
    InitializeIntensity();
    static ConstructorHelpers::FObjectFinder<UGeometryCache> Search(TEXT("/Game/HouseDemon_PanelMoves/LookAround.LookAround"));
    SearchClip = Search.Object;
    static ConstructorHelpers::FObjectFinder<UGeometryCache> Run(TEXT("/Game/HouseDemon_PanelMoves/DemonRunCycle.DemonRunCycle"));
    RunClip = Run.Object;
    PrimaryActorTick.bCanEverTick = true;
    AutoPossessAI = EAutoPossessAI::PlacedInWorldOrSpawned;
    AIControllerClass = AAIController::StaticClass();
    bUseControllerRotationYaw = false;
    GetCapsuleComponent()->InitCapsuleSize(30.f, 92.f);
    // Keep the movement capsule on Pawn for door checks and character movement.
    PickupCollision = CreateDefaultSubobject<UCapsuleComponent>(TEXT("PickupCollision"));
    PickupCollision->SetupAttachment(GetCapsuleComponent());
    PickupCollision->InitCapsuleSize(30.f, 92.f);
    PickupCollision->SetCollisionObjectType(DemonPickupCollisionChannel);
    PickupCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
    PickupCollision->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
    PickupCollision->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    PickupCollision->SetGenerateOverlapEvents(false);
    PickupCollision->SetCanEverAffectNavigation(false);
    PickupCollision->CanCharacterStepUpOn = ECB_No;
    auto* Movement = GetCharacterMovement();
    Movement->MaxWalkSpeed = 125.f;
    Movement->bOrientRotationToMovement = true;
    Movement->RotationRate.Yaw = 200.f;
    WalkingDemon = CreateDefaultSubobject<UGeometryCacheComponent>(TEXT("WalkingDemon"));
    WalkingDemon->SetupAttachment(GetCapsuleComponent());
    WalkingDemon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    WalkingDemon->SetCanEverAffectNavigation(false);
    SearchPose = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("BlendedSearchPose"));
    SearchPose->SetupAttachment(WalkingDemon);
    SearchPose->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SearchPose->SetCanEverAffectNavigation(false);
    static ConstructorHelpers::FObjectFinder<USkeletalMesh> Poses(TEXT("/Game/HouseDemon_PanelMoves/DemonPoseBlend.DemonPoseBlend"));
    SearchPose->SetSkeletalMesh(Poses.Object);
    SearchPose->SetVisibility(false);
}

void AHouseDemon::BeginPlay()
{
    Super::BeginPlay();
    // The movement capsule must slide through loose physics props. Its
    // separate impact capsule still bounces the props away.
    GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
    PickupCollision->SetCapsuleSize(GetCapsuleComponent()->GetUnscaledCapsuleRadius(),
        GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight());
    auto* BounceMaterial = NewObject<UPhysicalMaterial>(this);
    BounceMaterial->Restitution = .6f;
    BounceMaterial->bOverrideRestitutionCombineMode = true;
    BounceMaterial->RestitutionCombineMode = EFrictionCombineMode::Max;
    PickupCollision->SetPhysMaterialOverride(BounceMaterial);
    WalkClip = WalkingDemon->GetGeometryCache();
    WalkingDemon->SetLooping(true);
    WalkingDemon->Play();
    FHouseNoiseSystem::OnNoise.AddUObject(this, &AHouseDemon::HearNoise);
    ResetProgress();
    if (auto* AI = Cast<AAIController>(GetController()))
        AI->GetPathFollowingComponent()->OnRequestFinished.AddUObject(this, &AHouseDemon::OnRouteFinished);
    GetWorldTimerManager().SetTimer(SightTimer, this, &AHouseDemon::UpdateDestination, .15f, true);
}

void AHouseDemon::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (auto* Pickup = CarriedPickup.Get()) Pickup->EndTrickCarry({});
    FHouseNoiseSystem::OnNoise.RemoveAll(this);
    Super::EndPlay(EndPlayReason);
}

AHouseDemon::EMoveOutcome AHouseDemon::RequestRoute(AAIController& AI, const FVector& Goal, float Radius,
    bool bIncludeAgentRadius, bool bProjectGoal, bool bAllowPartial)
{
    FAIMoveRequest Request(Goal);
    Request.SetAcceptanceRadius(Radius);
    Request.SetReachTestIncludesAgentRadius(bIncludeAgentRadius);
    Request.SetReachTestIncludesGoalRadius(bIncludeAgentRadius);
    Request.SetProjectGoalLocation(bProjectGoal);
    Request.SetAllowPartialPath(bAllowPartial);
    FNavPathSharedPtr Path;
    FPathFollowingRequestResult Result;
    if (bChasing && RouteOutcome == EMoveOutcome::Moving && AI.GetMoveStatus() != EPathFollowingStatus::Idle)
    {
        LogChaseEvent(TEXT("blocked route re-request during pursuit"));
        return RouteOutcome;
    }
    // MoveTo can finish synchronously. Handle that result below.
    RouteID = FAIRequestID::InvalidRequest;
    Result = AI.MoveTo(Request, &Path);
    RouteGoal = Goal;
    if (Path.IsValid())
    {
        const auto* Exits = GetWorld()->GetGameState<AHouseExitState>();
        if (Exits && Exits->PathCrossesLockedExit(*Path))
        {
            AbortRouteKeepingVelocity(AI);
            RouteOutcome = EMoveOutcome::Failed;
            RouteResult = TEXT("Route crosses a locked exit");
            return RouteOutcome;
        }
    }
    switch (Result.Code)
    {
    case EPathFollowingRequestResult::RequestSuccessful:
        RouteID = Result.MoveId;
        RouteOutcome = EMoveOutcome::Moving;
        RouteResult = Path.IsValid() && Path->IsPartial() ? TEXT("Moving (partial path)") : TEXT("Moving");
        break;
    case EPathFollowingRequestResult::AlreadyAtGoal:
        RouteOutcome = EMoveOutcome::Arrived;
        RouteResult = TEXT("AlreadyAtGoal");
        break;
    default:
        RouteOutcome = EMoveOutcome::Failed;
        RouteResult = TEXT("Request failed");
        break;
    }
    return RouteOutcome;
}

void AHouseDemon::OnRouteFinished(FAIRequestID RequestID, const FPathFollowingResult& Result)
{
    if (RouteID != RequestID) return;
    RouteID = FAIRequestID::InvalidRequest;
    const auto* AI = Cast<AAIController>(GetController());
    // UE may report success at the end of a partial path. Its goal flag excludes those paths.
    if (Result.IsSuccess())
        RouteOutcome = AI && AI->GetPathFollowingComponent()->DidMoveReachGoal()
            ? EMoveOutcome::Arrived : EMoveOutcome::Partial;
    else
        RouteOutcome = Result.Code == EPathFollowingResult::Aborted &&
            !Result.HasFlag(FPathFollowingResultFlags::InvalidPath) ? EMoveOutcome::Aborted : EMoveOutcome::Failed;
    RouteResult = Result.ToString();
    if (RouteOutcome == EMoveOutcome::Partial) RouteResult += TEXT(" (partial path)");
}

void AHouseDemon::RecordFloorSample(const FVector& Point, const FHitResult& Hit, bool bWalkable)
{
    if (CVarDebugStalls.GetValueOnGameThread() == 0) return;
    LastFloorSample = FString::Printf(TEXT("t=%.2f probe=%s result=%s hit=%s"),
        GetWorld()->GetTimeSeconds(), *Point.ToCompactString(),
        bWalkable ? TEXT("walkable") : Hit.bBlockingHit ? TEXT("unwalkable") : TEXT("no floor"),
        Hit.bBlockingHit ? *Hit.ImpactPoint.ToCompactString() : TEXT("none"));
}

void AHouseDemon::RecordBlocker(const FHitResult& Hit)
{
    if (CVarDebugStalls.GetValueOnGameThread() == 0) return;
    LastBlocker = FString::Printf(TEXT("t=%.2f %s/%s at %s"), GetWorld()->GetTimeSeconds(),
        *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()), *Hit.ImpactPoint.ToCompactString());
}

void AHouseDemon::MoveBlockedBy(const FHitResult& Impact)
{
    Super::MoveBlockedBy(Impact);
    RecordBlocker(Impact);
    if (const auto* Door = CrossingDoor.Get(); Door && Impact.GetActor() == Door && !Door->IsOpenRequested())
        bCrossingBlockedByPanel = true;
}

void AHouseDemon::LogStall(const TCHAR* Reason, const TCHAR* Mode, const FVector& Goal)
{
    ++RecoveryCount;
    if (CVarDebugStalls.GetValueOnGameThread() != 0)
    {
        UE_LOG(LogHouseDemon, Log,
            TEXT("t=%.2f demon=%s stall=%s destination=%s mode=%s path=%s blocker={%s} floor={%s} last_progress=%.2f recovery=%u"),
            GetWorld()->GetTimeSeconds(), *GetName(), Reason, *Goal.ToCompactString(), Mode,
            RouteResult.IsEmpty() ? TEXT("none") : *RouteResult,
            LastBlocker.IsEmpty() ? TEXT("not sampled") : *LastBlocker,
            LastFloorSample.IsEmpty() ? TEXT("not sampled") : *LastFloorSample,
            LastProgressTime, RecoveryCount);
    }
    LastBlocker.Reset();
    LastFloorSample.Reset();
}

void AHouseDemon::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (LocalTarget.IsSet())
    {
        const FVector Offset = LocalTarget.GetValue() - GetActorLocation();
        const double Reach = LocalMode == ELocalMove::DoorCrossing && CrossingExit.IsSet() ? 4. : 12.;
        if (Offset.SizeSquared2D() <= FMath::Square(Reach) || FVector::DotProduct(Offset, LocalDirection) <= 0.)
        {
            if (LocalMode == ELocalMove::DoorCrossing && CrossingExit.IsSet())
            {
                LocalTarget = CrossingExit;
                CrossingExit.Reset();
                LocalDirection = (LocalTarget.GetValue() - GetActorLocation()).GetSafeNormal2D();
                ResetProgress();
                AddMovementInput(LocalDirection, 1.f);
            }
            else
            {
                if (LocalMode == ELocalMove::DoorRetreat)
                    GetCharacterMovement()->StopMovementImmediately();
                if (LocalMode == ELocalMove::Investigate)
                {
                    RouteOutcome = EMoveOutcome::Arrived;
                    RouteResult = TEXT("Local arrival");
                }
                LocalTarget.Reset();
            }
        }
        else
        {
            AddMovementInput(Offset.GetSafeNormal2D(), 1.f);
        }
    }
    else
    {
        TickChaseSteering();
        if (!bChasing && SpotLookTarget.IsSet())
        {
            const FRotator Current = GetActorRotation();
            const float GoalYaw = (SpotLookTarget.GetValue() - GetActorLocation()).Rotation().Yaw;
            const float Yaw = FMath::FixedTurn(Current.Yaw, GoalYaw, GetCharacterMovement()->RotationRate.Yaw * DeltaSeconds);
            SetActorRotation(FRotator(0, Yaw, 0));
        }
    }
    UpdateSearchBlend(DeltaSeconds);
    UpdateBodyMovement(DeltaSeconds);
}

void AHouseDemon::UpdateBodyMovement(float DeltaSeconds)
{
    auto* Movement = GetCharacterMovement();
    const bool bVaryPace = !bChasing && !bUsingRunGait && !WaitingDoor.IsValid() &&
        LocalMode != ELocalMove::DoorCrossing && !IsRecovering() && BreatherTravelEnds <= 0.;
    const float Variation = FMath::Clamp(NonChasePaceVariation, 0.f, .25f);
    const double Phase = GetWorld()->GetTimeSeconds() / FMath::Max(1.f, NonChasePacePeriod) * (2. * PI);
    const float DesiredPace = bVaryPace ? 1.f + Variation * float(FMath::Sin(Phase)) : 1.f;
    WalkPace = bChasing || bUsingRunGait ? 1.f : FMath::FInterpTo(WalkPace, DesiredPace, DeltaSeconds, 2.f);
    const float BaseSpeed = bUsingRunGait ? 400.f : 125.f;
    Movement->MaxWalkSpeed = BaseSpeed * WalkPace;
    Movement->RotationRate.Yaw = bChasing ? 200.f : FMath::Clamp(NonChaseTurnRate, 1.f, 200.f);
    // Normalize against the authored gait. A faster walk also plays its
    // cache faster so the existing feet keep pace with the capsule.
    WalkingDemon->SetPlaybackSpeed(FMath::Clamp(GetVelocity().Size2D() / BaseSpeed, 0.f,
        bChasing || bUsingRunGait ? 1.f : 1.f + Variation));
}

void AHouseDemon::SetRunning(bool bRun)
{
    bUsingRunGait = bRun;
    UGeometryCache* Desired = bRun && RunClip ? RunClip.Get() : WalkClip.Get();
    if (!Desired || Desired == WalkingDemon->GetGeometryCache()) return;
    const float Phase = FMath::Fmod(WalkingDemon->GetAnimationTime(), WalkingDemon->GetDuration()) / WalkingDemon->GetDuration();
    WalkingDemon->SetGeometryCache(Desired);
    WalkingDemon->SetStartTimeOffset(Phase * WalkingDemon->GetDuration());
    WalkingDemon->SetLooping(true);
    WalkingDemon->PlayFromStart();
    GetCharacterMovement()->MaxWalkSpeed = bRun ? 400.f : 125.f;
}

void AHouseDemon::UpdateSearchBlend(float DeltaSeconds)
{
    const bool Searching = SearchEnds > 0;
    if (!Searching && SearchWeight == 0.f) return;
    SearchWeight = FMath::FInterpConstantTo(SearchWeight, Searching ? 1.f : 0.f, DeltaSeconds, 1.f / .38f);
    const float Alpha = FMath::SmoothStep(0.f, 1.f, SearchWeight);
    SearchPose->SetVisibility(SearchWeight > 0.f);
    WalkingDemon->SetVisibility(SearchWeight == 0.f);
    if (SearchWeight == 0.f) return;

    SearchTime = FMath::Min(SearchTime + DeltaSeconds, 134.f / 30.f);
    SearchPose->ClearMorphTargets();
    // Each target stores a pose relative to the same neutral mesh. Interpolate
    // adjacent samples within each clip, then crossfade the two clip poses.
    auto Sample = [this](TCHAR Clip, float Frame, int32 Last, float Weight)
    {
        Frame = FMath::Clamp(Frame, 0.f, float(Last));
        const int32 Lower = FMath::FloorToInt(Frame / 3.f) * 3;
        const int32 Upper = FMath::Min(Lower + 3, Last);
        const float Fraction = Upper == Lower ? 0.f : (Frame - Lower) / (Upper - Lower);
        SearchPose->SetMorphTarget(FName(*FString::Printf(TEXT("%c%03d"), Clip, Lower)), Weight * (1.f - Fraction));
        if (Upper != Lower)
            SearchPose->SetMorphTarget(FName(*FString::Printf(TEXT("%c%03d"), Clip, Upper)), Weight * Fraction);
    };
    const float WalkFrame = FMath::Fmod(WalkingDemon->GetAnimationTime(), WalkingDemon->GetDuration()) * 30.f;
    Sample('W', WalkFrame, 34, 1.f - Alpha);
    Sample('L', SearchTime * 30.f, 134, Alpha);
}
AHouseDemon::ESightZone AHouseDemon::SensePlayer(const APawn& Player, bool bUseMeterCones, float& Exposure) const
{
    Exposure = 0.f;
    const FVector Eyes = GetActorLocation() + FVector(0, 0, 76);
    const auto* Character = Cast<ASavingChildCharacter>(&Player);
    const FVector EyeTarget = Character ? Character->GetEyesLocation() : Player.GetPawnViewLocation();
    const FVector Delta = EyeTarget - Eyes;
    if (Delta.SizeSquared() > FMath::Square(SightRange)) return ESightZone::None;

    const auto* Body = Cast<ACharacter>(&Player);
    constexpr float AllAngleDetectionDistanceCm = 300.f;
    const double ActorDistanceSquared = GetSquaredDistanceTo(&Player);
    const bool bStandingNear = Body && !Body->bIsCrouched &&
        ActorDistanceSquared <= FMath::Square(AllAngleDetectionDistanceCm);
    const double Dot = FVector::DotProduct(GetActorForwardVector(), Delta.GetSafeNormal2D());
    const bool bNormal = Dot >= FMath::Cos(FMath::DegreesToRadians(ViewAngle * .5f));
    const bool bClose = bUseMeterCones && ActorDistanceSquared <= FMath::Square(AllAngleDetectionDistanceCm) &&
        Dot >= FMath::Cos(FMath::DegreesToRadians(CloseConeDegrees * .5f));
    const bool bRear = bUseMeterCones && Dot < 0. && ActorDistanceSquared <= FMath::Square(RearCheckRadius);
    if (!bStandingNear && !bNormal && !bClose && !bRear) return ESightZone::None;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonSight), true, this);
    Query.AddIgnoredActor(&Player);
    const bool bEyesVisible = !GetWorld()->LineTraceTestByChannel(Eyes, EyeTarget, ECC_Visibility, Query);
    if (!bUseMeterCones)
        return bEyesVisible ? (bStandingNear ? ESightZone::StandingProximity : ESightZone::Normal) : ESightZone::None;
    if (bStandingNear && bEyesVisible)
    {
        Exposure = 1.f;
        return ESightZone::StandingProximity;
    }

    // One additional silhouette ray distinguishes partial cover from a
    // completely visible player. Active pursuit keeps its original eye trace.
    const FVector BodyTarget = FMath::Lerp(Player.GetNavAgentLocation(), EyeTarget, .55);
    const bool bBodyVisible = !GetWorld()->LineTraceTestByChannel(Eyes, BodyTarget, ECC_Visibility, Query);
    if (!bEyesVisible && !bBodyVisible) return ESightZone::None;
    Exposure = bEyesVisible ? (bBodyVisible ? 1.f : .55f) : .28f;
    return bClose ? ESightZone::Close : bRear ? ESightZone::Rear : ESightZone::Normal;
}

AHouseDoor* AHouseDemon::FindBlockingDoor(const FVector& RouteTarget, const APawn* Player, FHitResult& Hit,
    double MaxDistance) const
{
    const auto* Capsule = GetCapsuleComponent();
    const FVector Center = GetActorLocation() + FVector(0, 0, 2);
    const FVector Segment = (RouteTarget - GetActorLocation()).GetClampedToMaxSize(MaxDistance);
    if (Segment.IsNearlyZero()) return nullptr;

    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonDoor), false, this);
    if (Player) Query.AddIgnoredActor(Player);
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(
        Capsule->GetScaledCapsuleRadius(), Capsule->GetScaledCapsuleHalfHeight() - 1.f);
    if (!GetWorld()->SweepSingleByChannel(Hit, Center, Center + Segment, FQuat::Identity,
        Capsule->GetCollisionObjectType(), Shape, Query, FCollisionResponseParams(Capsule->GetCollisionResponseToChannels())))
        return nullptr;
    auto* Door = Cast<AHouseDoor>(Hit.GetActor());
    return Door && !Door->IsExitLocked() && (!Door->IsFullyOpen() || !Door->IsOpenRequested()) ? Door : nullptr;
}

void AHouseDemon::ClearDoorWait()
{
    WaitingDoor.Reset();
    PausedPatrolGoal.Reset();
    DoorOpenAt.Reset();
    DoorWaitExpires = 0.;
    if (LocalMode == ELocalMove::DoorRetreat) ClearLocalMove();
}

bool AHouseDemon::TryOpenDoorway(AAIController& AI, AHouseDoor& Door, const FVector& Goal, double Now,
    const TOptional<FVector>& PatrolGoal, bool bJustOpened)
{
    if (Door.IsExitLocked() || !Door.IsOpenRequested() || !Door.IsFullyOpen() ||
        (RecentCrossingDoor.Get() == &Door && Now < CrossingRetryAfter))
        return false;

    const FVector Here = GetActorLocation();
    const auto* Capsule = GetCapsuleComponent();
    const double Radius = Capsule->GetScaledCapsuleRadius();
    const double HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
    FVector Center, WidthAxis;
    double HalfWidth;
    if (!Door.GetDoorway(Center, WidthAxis, HalfWidth) || HalfWidth <= Radius ||
        FMath::Abs(Center.Z - Here.Z) > HalfHeight)
        return false;
    Center.Z = Here.Z;

    const FVector Normal = FVector::CrossProduct(FVector::UpVector, WidthAxis);
    const double HereDepth = FVector::DotProduct(Here - Center, Normal);
    const double GoalDepth = FVector::DotProduct(Goal - Center, Normal);
    const bool bGoalCrossesPlane = !FMath::IsNearlyZero(GoalDepth) && HereDepth * GoalDepth <= 0.;
    if ((!bGoalCrossesPlane && !bJustOpened) || FMath::Abs(HereDepth) > (bJustOpened ? 240. : 145.))
        return false;
    if (!bJustOpened)
    {
        const FVector Intersection = FMath::Lerp(Here, Goal, HereDepth / (HereDepth - GoalDepth));
        if (FMath::Abs(FVector::DotProduct(Intersection - Center, WidthAxis)) > HalfWidth + Radius)
            return false;
    }

    const double Side = bGoalCrossesPlane ? FMath::Sign(GoalDepth) :
        FMath::IsNearlyZero(HereDepth) ? FMath::Sign(FVector::DotProduct(DoorApproach, Normal)) : -FMath::Sign(HereDepth);
    const double Depth = Radius + 24.;
    const FVector Through = Normal * Side;
    const FVector Entry = Center - Through * Depth;
    const FVector Exit = Center + Through * Depth;
    const double EntryDistance = FVector::DotProduct(Entry - Here, Through);
    const double ExitPlaneFraction = -HereDepth * Side / (Depth - HereDepth * Side);
    const FVector DirectIntersection = FMath::Lerp(Here, Exit, ExitPlaneFraction);
    const bool bAlign = EntryDistance > 8. &&
        FMath::Abs(FVector::DotProduct(DirectIntersection - Center, WidthAxis)) > HalfWidth - Radius - 2.;

    const auto* Movement = GetCharacterMovement();
    const auto HasFloor = [Movement, HalfHeight](const FVector& Point)
    {
        // Check support once while moving. CharacterMovement handles the
        // physical panel, walls and steps during the crossing itself.
        for (const double Lift : {2., double(Movement->MaxStepHeight)})
        {
            FFindFloorResult Floor;
            Movement->FindFloor(Point + FVector(0, 0, Lift), Floor, false);
            if (Floor.IsWalkableFloor() &&
                FMath::Abs(Floor.HitResult.ImpactPoint.Z - (Point.Z - HalfHeight)) <= Movement->MaxStepHeight)
                return true;
        }
        return false;
    };
    if (!HasFloor(Center) || !HasFloor(Exit) || (bAlign && !HasFloor(Entry))) return false;

    CrossingDoor = &Door;
    CrossingPatrolGoal = PatrolGoal;
    CrossingExit = bAlign ? TOptional<FVector>(Exit) : TOptional<FVector>();
    const FVector First = bAlign ? Entry : Exit;
    const double Distance = FVector::Dist2D(Here, First) + FVector::Dist2D(First, Exit);
    ResetProgress();
    SetLocalMove(AI, First, ELocalMove::DoorCrossing, Now + Distance / 125. + .65);
    return true;
}

bool AHouseDemon::UpdateDoorTraversal(AAIController& AI, const APawn* Player, double Now, const FHitResult* ChaseDoorHit)
{
    const auto* Capsule = GetCapsuleComponent();
    const FVector Here = GetActorLocation();
    const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
    const float Radius = Capsule->GetScaledCapsuleRadius();
    const auto* Follower = AI.GetPathFollowingComponent();

    if (LocalMode == ELocalMove::DoorCrossing)
    {
        const bool bFinished = !LocalTarget.IsSet();
        const bool bLocked = CrossingDoor.IsValid() && CrossingDoor->IsExitLocked();
        if (!bLocked && !bFinished && !bCrossingBlockedByPanel && CrossingDoor.IsValid() && Now < LocalMoveExpires &&
            !HasStalled(AI, LocalTarget.GetValue()))
            return true;

        const TOptional<FVector> PatrolGoal = CrossingPatrolGoal;
        RecentCrossingDoor = CrossingDoor;
        CrossingRetryAfter = Now + .65;
        ClearLocalMove();
        ResetProgress();
        NextRouteAttempt = Now;
        if (!bLocked && bFinished && PatrolGoal.IsSet() && !bChasing && !bInvestigating &&
            RequestRoute(AI, PatrolGoal.GetValue(), 25.f, true, false, false) == EMoveOutcome::Moving)
            return true;
    }

    if (auto* Door = WaitingDoor.Get())
    {
        if (Door->IsExitLocked())
        {
            ClearDoorWait();
            ResetProgress();
            NextRouteAttempt = Now;
            return false;
        }
        const bool bPlayerChangedSides = bChasing && bChaseVisible && FVector::DistSquared2D(LastSeen, DoorChaseGoal) > FMath::Square(100.f) &&
            FVector::DotProduct(LastSeen - DoorContact, DoorApproach) < -Radius;
        const bool bOpened = Door->IsOpenRequested() && Door->IsFullyOpen();
        if (bOpened || bPlayerChangedSides || Now >= DoorWaitExpires)
        {
            const TOptional<FVector> PatrolGoal = PausedPatrolGoal;
            if (!bOpened && !bPlayerChangedSides)
            {
                DeferredDoor = Door;
                DoorRetryAfter = Now + 3.;
                if (SightDoor.Get() == Door) SightDoor.Reset();
            }
            ClearDoorWait();
            ResetProgress();
            NextRouteAttempt = Now;
            if (bOpened && bInvestigating && InvestigationRetries > 0) --InvestigationRetries;
            if (bOpened && !bPlayerChangedSides && TryOpenDoorway(AI, *Door,
                PatrolGoal.IsSet() ? PatrolGoal.GetValue() : LastSeen, Now, PatrolGoal, true))
                return true;
            if (bOpened && PatrolGoal.IsSet() && !bChasing && !bInvestigating &&
                RequestRoute(AI, PatrolGoal.GetValue(), 25.f, true, false, false) == EMoveOutcome::Moving)
                return true;
            return false;
        }

        if (LocalTarget.IsSet())
        {
            if (HasWalkableRoute(Here, LocalTarget.GetValue())) return true;
            ClearLocalMove();
            GetCharacterMovement()->StopMovementImmediately();
        }
        if (Door->OpeningSweepTouches(Here, Radius, HalfHeight))
        {
            // If a door closes while the demon is beside it, back up along the
            // approach direction to leave room for the swing.
            for (float Distance : {40.f, 80.f, 120.f, 160.f})
            {
                const FVector Staging = Here - DoorApproach * Distance;
                FVector CheckedEnd;
                if (HasWalkableRoute(Here, Staging, nullptr, &CheckedEnd) &&
                    !Door->OpeningSweepTouches(CheckedEnd, Radius + 12.f, HalfHeight))
                {
                    SetLocalMove(AI, CheckedEnd, ELocalMove::DoorRetreat);
                    break;
                }
            }
            DoorOpenAt.Reset();
            return true;
        }
        if (!Door->IsOpenRequested())
        {
            if (!DoorOpenAt.IsSet()) DoorOpenAt = Now + GetTierDoorDelay();
            if (Now >= DoorOpenAt.GetValue())
            {
                Door->RequestOpen();
                DoorOpenAt.Reset();
            }
        }
        return true;
    }

    if (DoorWaitExpires > 0.) ClearDoorWait();
    if (IsRecovering() || SearchEnds > Now) return false;
    TOptional<FVector> RouteTarget;
    if (LocalTarget.IsSet())
        RouteTarget = LocalTarget;
    else if (RouteOutcome == EMoveOutcome::Moving)
        RouteTarget = Follower->GetCurrentTargetLocation() + FVector(0, 0, HalfHeight);
    else if (bChasing || bInvestigating)
        RouteTarget = GetInvestigationGoal() + FVector(0, 0, HalfHeight);

    FHitResult Hit;
    AHouseDoor* Door = nullptr;
    if (bChasing)
    {
        if (ChaseMode == EChaseMode::Route && RouteOutcome == EMoveOutcome::Moving && RouteTarget.IsSet())
            Door = FindBlockingDoor(RouteTarget.GetValue(), Player, Hit, 100.);
        else if (ChaseDoorHit)
        {
            Hit = *ChaseDoorHit;
            Door = Cast<AHouseDoor>(Hit.GetActor());
        }
    }
    else if (RouteTarget.IsSet())
    {
        Door = FindBlockingDoor(RouteTarget.GetValue(), Player, Hit);
    }
    if (!Door && bInvestigating && SightDoor.IsValid())
    {
        // Only the first obstruction is eligible, and only if it is the door
        // that interrupted sight during pursuit.
        FVector Panel = SightDoor->GetPanelCenter();
        Panel.Z = Here.Z;
        if (FindBlockingDoor(Panel, Player, Hit) == SightDoor.Get())
        {
            Door = SightDoor.Get();
            RouteTarget = Panel;
        }
    }
    if (!bChasing && RouteTarget.IsSet())
    {
        TArray<FOverlapResult> Nearby;
        GetWorld()->OverlapMultiByObjectType(Nearby, Here, FQuat::Identity,
            FCollisionObjectQueryParams(ECC_WorldDynamic), FCollisionShape::MakeSphere(240.f),
            FCollisionQueryParams(SCENE_QUERY_STAT(DemonOpenDoorway), false, this));
        const TOptional<FVector> PatrolGoal = !bChasing && !bInvestigating && RouteOutcome == EMoveOutcome::Moving
            ? TOptional<FVector>(RouteGoal) : TOptional<FVector>();
        for (const auto& Overlap : Nearby)
        {
            auto* OpenDoor = Cast<AHouseDoor>(Overlap.GetActor());
            if (!OpenDoor) continue;
            // Traverse an open threshold before stopping for a closed panel
            // farther along the same route.
            const FVector OpenRouteGoal = Door ? Hit.Location : RouteTarget.GetValue();
            if (TryOpenDoorway(AI, *OpenDoor, OpenRouteGoal, Now, PatrolGoal)) return true;
            // A nav route can miss a walkable threshold. A visible chase can
            // use the local crossing even when Recast found a long alternative.
            if (!Door && (bChasing || (bInvestigating &&
                (RouteOutcome != EMoveOutcome::Moving || Follower->HasPartialPath()))) &&
                TryOpenDoorway(AI, *OpenDoor, GetInvestigationGoal(), Now, PatrolGoal))
                return true;
        }
    }
    if (!Door || Door->IsExitLocked() || !RouteTarget.IsSet() ||
        (DeferredDoor.Get() == Door && Now < DoorRetryAfter)) return false;

    if (!bChasing && !bInvestigating && RouteOutcome == EMoveOutcome::Moving)
        PausedPatrolGoal = RouteGoal;
    WaitingDoor = Door;
    DoorApproach = (RouteTarget.GetValue() - Here).GetSafeNormal2D();
    DoorContact = Hit.ImpactPoint;
    DoorChaseGoal = LastSeen;
    const float Delay = GetTierDoorDelay();
    DoorWaitExpires = Now + Delay + 2.5;
    AI.StopMovement();
    ClearLocalMove();
    GetCharacterMovement()->StopMovementImmediately();
    if (!Door->OpeningSweepTouches(Here, Radius, HalfHeight))
    {
        DoorOpenAt = Now + Delay;
        if (Delay <= 0.f)
        {
            Door->RequestOpen();
            DoorOpenAt.Reset();
        }
    }
    return true;
}

void AHouseDemon::UpdateDestination()
{
    auto* AI = Cast<AAIController>(GetController());
    if (!AI) return;

    const double Now = GetWorld()->GetTimeSeconds();
    ChaseDecisionReason = TEXT("holding course");
    ChaseFeelerSummary.Reset();
    ON_SCOPE_EXIT
    {
        LogChaseDecision(Now);
        if (IsAwarenessDebugEnabled())
            LogAwareness(*FString::Printf(TEXT("decision visible=%d chasing=%d pending_noise=%d search_points=%d"),
                bAwarenessVisible, bChasing, HeardEvidence.IsSet(), EvidencePoints.Num()));
    };

    APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
    auto* Character = Cast<ASavingChildCharacter>(Player);
    if (Player) AdvancePeekSchedule(Now);
    bChaseVisible = false;
    bAwarenessVisible = false;
    if (Character && Character->IsBeingCaptured())
    {
        if (PeekPhase != EPeekPhase::None) EndPeek(*AI, TEXT("capture in progress"));
        ChaseDecisionReason = TEXT("capture in progress");
        return;
    }

    const bool bProtected = Character && Character->IsCaptureProtected();
    if (bProtected) TrickSafeAfter = Now + 1.5;
    float Exposure = 0.f;
    const ESightZone Zone = Player && !bProtected ? SensePlayer(*Player, !bChasing, Exposure) : ESightZone::None;
    bAwarenessVisible = Zone != ESightZone::None;
    UpdateAwareness(Zone, Exposure, Player, Now);
    bChaseVisible = bAwarenessVisible && (bChasing || DetectionMeter >= 1.f);
    const bool bNearby = Player && GetSquaredDistanceTo(Player) <= FMath::Square(MenaceRadius);
    if (bAwarenessVisible)
    {
        LastSeen = Player->GetNavAgentLocation();
        bHasSighting = true;
        ObserveDoorEvidence(*Player, Now);
    }

    if (bChasing || bAwarenessVisible || DetectionMeter >= .5f || bProtected)
        CancelPacing(*AI, bProtected ? TEXT("capture protection") :
            bChasing ? TEXT("active pursuit") : bAwarenessVisible ? TEXT("player visible") : TEXT("detection threshold"));

    if (bChaseVisible || bChasing)
    {
        HeardEvidence.Reset();
        EvidenceGoal.Reset();
        EvidencePoints.Reset();
        ClearSpot();
        if (!bChasing)
        {
            BeginChase(*AI, Now);
            ChaseDecisionReason = TEXT("player detected");
        }
        if (bChaseVisible && Character && TryCapture(*Character))
        {
            EndChase(*AI);
            DetectionMeter = 0.f;
            SearchWeight = 0.f;
            SearchPose->SetVisibility(false);
            WalkingDemon->SetVisibility(true);
            AI->StopMovement();
            UpdateBell(false, Now);
            ChaseDecisionReason = TEXT("capture");
            LogChaseEvent(TEXT("capture"));
            return;
        }

        UpdateMenace(*AI, bAwarenessVisible, bNearby, bProtected, Now);
        constexpr float RunStartDistanceCm = 1000.f;
        const FVector Target = bChaseVisible ? Player->GetActorLocation() :
            LastSeen + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
        SetRunning(FVector::DistSquared(GetActorLocation(), Target) >= FMath::Square(RunStartDistanceCm));
        UpdateBell(true, Now);
        LogBehavior(bChaseVisible ? TEXT("chase") : TEXT("chase last seen"));
        if (UpdateChase(*AI, Player, Now)) return;

        EndChase(*AI);
        PlanLostSightSearch(Now);
        bInvestigating = true;
        bEvidenceLead = true;
        InvestigationRetries = 0;
        RouteOutcome = EMoveOutcome::Arrived;
        NextRouteAttempt = Now;
        UpdateInvestigation(*AI, Now);
        return;
    }

    if (!Player && PeekPhase != EPeekPhase::None) EndPeek(*AI, TEXT("no player pawn"));
    const bool bPeeking = Player && PeekPhase != EPeekPhase::None && UpdatePeek(*AI, *Player, Now);
    // An exposed peek withdraws before using the same noise as investigation evidence.
    if (!bPeeking && !bAwarenessVisible) ConsiderNoise(*AI, Now, bProtected);
    if (UpdateMenace(*AI, bAwarenessVisible, bNearby, bProtected, Now)) return;
    if (bPeeking || (Player && !bProtected && TryStartPeek(*AI, *Player, Now)))
    {
        UpdateBell(false, Now);
        return;
    }
    if ((!bInvestigating || Trick != EPredatorTrick::None) && !bToySpot &&
        UpdateTricks(*AI, Player, bAwarenessVisible, bProtected, Now))
    {
        UpdateBell(false, Now);
        return;
    }
    UpdateBell(bInvestigating, Now);
    LogBehavior(bInvestigating ? TEXT("investigate") : SearchEnds > Now ? TEXT("look around") : TEXT("patrol"));
    SetRunning(false);
    if (UpdateSpot(Now)) return;
    if (UpdateDoorTraversal(*AI, Player, Now)) return;

    if (IsRecovering())
    {
        if (LocalTarget.IsSet() && Now < LocalMoveExpires &&
            HasWalkableRoute(GetActorLocation(), LocalTarget.GetValue()))
            return;
        ClearLocalMove();
        ResetProgress();
    }

    if (bInvestigating)
    {
        UpdateInvestigation(*AI, Now);
        if (bInvestigating) return;
    }
    if (SearchEnds > Now) return;
    SearchEnds = 0.;
    bToySpot = false;
    if (NextEvidencePoint(*AI, Now)) return;
    UpdatePatrol(*AI, Now);
}

bool AHouseDemon::HasWalkableRoute(const FVector& Start, const FVector& End, const AActor* IgnoredActor, FVector* CheckedEnd)
{
    const auto* Capsule = GetCapsuleComponent();
    const auto* Movement = GetCharacterMovement();
    const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
    const float Radius = Capsule->GetScaledCapsuleRadius();
    const float MaxStep = Movement->MaxStepHeight;
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Radius, HalfHeight - 1.f);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonLocalRoute), false, this);
    if (IgnoredActor) Query.AddIgnoredActor(IgnoredActor);
    const auto Sweep = [&](const FVector& From, const FVector& To, FHitResult& Hit)
    {
        return !From.Equals(To) && GetWorld()->SweepSingleByProfile(Hit, From, To, FQuat::Identity,
            Capsule->GetCollisionProfileName(), Shape, Query);
    };

    const int32 Segments = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(Start, End) / (Radius * .5f)));
    double FloorZ = Start.Z - HalfHeight;
    FVector PreviousCenter = Start;
    for (int32 Index = 0; Index <= Segments; ++Index)
    {
        FVector Probe = FMath::Lerp(Start, End, float(Index) / Segments);
        Probe.Z = FloorZ;
        FHitResult Floor;
        const bool bWalkable = GetWorld()->LineTraceSingleByProfile(Floor,
            Probe + FVector(0, 0, MaxStep + 2.f), Probe - FVector(0, 0, MaxStep + 2.f),
            Capsule->GetCollisionProfileName(), Query) && Movement->IsWalkable(Floor) &&
            FMath::Abs(Floor.ImpactPoint.Z - FloorZ) <= MaxStep;
        RecordFloorSample(Probe, Floor, bWalkable);
        if (!bWalkable) return false;

        FloorZ = Floor.ImpactPoint.Z;
        const FVector Center(Probe.X, Probe.Y, FloorZ + HalfHeight + 2.f);
        // Clear the edge at the higher floor height before settling. A
        // diagonal sweep would lower the capsule while its back still
        // overlaps the upper tread, rejecting even small walkable steps.
        const double ClearanceZ = FMath::Max(PreviousCenter.Z, Center.Z);
        const FVector RaisedStart(PreviousCenter.X, PreviousCenter.Y, ClearanceZ);
        const FVector RaisedEnd(Center.X, Center.Y, ClearanceZ);
        FHitResult Blocker;
        if (Sweep(PreviousCenter, RaisedStart, Blocker) || Sweep(RaisedStart, RaisedEnd, Blocker))
        {
            RecordBlocker(Blocker);
            return false;
        }
        PreviousCenter = Center;
        if (Sweep(RaisedEnd, Center, Blocker))
        {
            if (Blocker.bStartPenetrating || !Movement->IsWalkable(Blocker))
            {
                RecordBlocker(Blocker);
                return false;
            }
            // At a ledge the capsule can remain supported by the upper floor
            // until its footprint clears. Carry that supported height forward.
            PreviousCenter.Z = FMath::Min(ClearanceZ, Blocker.Location.Z + 1.f);
        }
    }
    // The route is for a specific floor. Reject an unrelated walkable surface above or below it.
    if (FMath::Abs(PreviousCenter.Z - End.Z) > MaxStep + 2.f) return false;
    if (CheckedEnd) *CheckedEnd = PreviousCenter;
    return true;
}

void AHouseDemon::SetLocalMove(AAIController& AI, const FVector& Target, ELocalMove Mode, double Expires)
{
    AbortRouteKeepingVelocity(AI);
    LocalTarget = Target;
    LocalDirection = (Target - GetActorLocation()).GetSafeNormal2D();
    LocalMode = Mode;
    LocalMoveExpires = Expires;
}

void AHouseDemon::AbortRouteKeepingVelocity(AAIController& AI)
{
    if (AI.GetMoveStatus() != EPathFollowingStatus::Idle)
        AI.GetPathFollowingComponent()->AbortMove(*this, FPathFollowingResultFlags::NewRequest,
            FAIRequestID::CurrentRequest, EPathFollowingVelocityMode::Keep);
}

void AHouseDemon::ClearLocalMove()
{
    if (LocalMode == ELocalMove::DoorCrossing)
    {
        CrossingDoor.Reset();
        CrossingExit.Reset();
        CrossingPatrolGoal.Reset();
        bCrossingBlockedByPanel = false;
    }
    LocalTarget.Reset();
    LocalMode = ELocalMove::None;
    LocalMoveExpires = 0.;
}

void AHouseDemon::UpdateInvestigation(AAIController& AI, double Now)
{
    const FVector Goal = GetInvestigationGoal();
    if (LocalTarget.IsSet())
    {
        if (HasStalled(AI, Goal) || !HasWalkableRoute(GetActorLocation(), LocalTarget.GetValue()))
            BeginRecovery(AI, TEXT("local route interrupted"), TEXT("Investigate"), Goal);
        return;
    }
    if (RouteOutcome == EMoveOutcome::Moving)
    {
        if (HasStalled(AI, Goal))
            BeginRecovery(AI, TEXT("no progress"), TEXT("Investigate"), Goal);
        return;
    }

    const FVector Feet = GetNavAgentLocation();
    const bool bAtInvestigationGoal = FVector::Dist2D(Feet, Goal) <= 45.f &&
        FMath::Abs(Feet.Z - Goal.Z) <= GetCharacterMovement()->MaxStepHeight;
    if (bAtInvestigationGoal && RouteOutcome == EMoveOutcome::Arrived)
    {
        bInvestigating = false;
        SightDoor.Reset();
        RefreshSearchRestrictions();
        if ((!EvidenceGoal.IsSet() || bEvidenceLead) && IsSearchPointAllowed(Feet))
            StartLookAround(Now);
        ResetProgress();
        return;
    }
    if (Now < NextRouteAttempt) return;

    if (InvestigationRetries >= 3)
    {
        bInvestigating = false;
        SightDoor.Reset();
        ResetProgress();
        return;
    }

    const FVector GoalCenter = Goal + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    const bool bCanFinishOnFoot = RouteOutcome == EMoveOutcome::Partial ||
        RouteOutcome == EMoveOutcome::Failed || RouteOutcome == EMoveOutcome::Arrived;
    if (bCanFinishOnFoot && FVector::Dist2D(Feet, Goal) <= 320.f)
    {
        FVector CheckedEnd;
        if (HasWalkableRoute(GetActorLocation(), GoalCenter, nullptr, &CheckedEnd))
        {
            ++InvestigationRetries;
            SetLocalMove(AI, CheckedEnd, ELocalMove::Investigate);
            return;
        }
    }

    ++InvestigationRetries;
    const EMoveOutcome Outcome = RequestRoute(AI, Goal, 15.f, true, true, InvestigationRetries == 1);
    if (Outcome == EMoveOutcome::Moving || (Outcome == EMoveOutcome::Arrived && bAtInvestigationGoal)) return;
    BeginRecovery(AI, TEXT("route did not reach last sighting"), TEXT("Investigate"), Goal);
}

void AHouseDemon::UpdatePatrol(AAIController& AI, double Now)
{
    if (RouteOutcome == EMoveOutcome::Moving)
    {
        if (HasStalled(AI, RouteGoal))
            BeginRecovery(AI, TEXT("no progress"), TEXT("Patrol"), RouteGoal);
        return;
    }
    if (Now < NextRouteAttempt || RoomLocations.IsEmpty()) return;

    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    const int32 FirstRoom = FMath::RandHelper(RoomLocations.Num());
    FVector AttemptedGoal = RoomLocations[FirstRoom];
    for (int32 Step = 0; Nav && Step < RoomLocations.Num(); ++Step)
    {
        const FVector Room = RoomLocations[(FirstRoom + Step) % RoomLocations.Num()];
        FNavLocation Point;
        if (Nav->ProjectPointToNavigation(Room, Point, FVector(70,70,90)) &&
            FVector::Dist(Point.Location, GetNavAgentLocation()) > 90.f)
        {
            AttemptedGoal = Point.Location;
            if (RequestRoute(AI, Point.Location, 25.f, true, false, false) == EMoveOutcome::Moving)
            {
                ResetProgress();
                return;
            }
        }
    }
    RouteOutcome = EMoveOutcome::Failed;
    RouteResult = TEXT("No reachable patrol destination");
    const auto* Exits = GetWorld()->GetGameState<AHouseExitState>();
    if (Exits && Exits->AreExitsLocked())
    {
        // A demon caught on the exterior stays on its reachable navigation.
        // An isolated or unnavigated position rests and retries without pushing a seal.
        FNavLocation Nearby;
        const FVector Feet = GetNavAgentLocation();
        for (int32 Attempt = 0; Nav && Attempt < 3; ++Attempt)
        {
            if (Nav->GetRandomReachablePointInRadius(Feet, 350.f, Nearby) &&
                FVector::DistSquared2D(Feet, Nearby.Location) > FMath::Square(90.) &&
                RequestRoute(AI, Nearby.Location, 25.f, true, false, false) == EMoveOutcome::Moving)
            {
                ResetProgress();
                return;
            }
        }
        NextRouteAttempt = Now + 2.;
        return;
    }
    BeginRecovery(AI, TEXT("no reachable patrol destination"), TEXT("Patrol"), AttemptedGoal);
}

void AHouseDemon::ResetProgress()
{
    LastProgressTime = GetWorld()->GetTimeSeconds();
    ProgressRouteID = FAIRequestID::InvalidRequest;
    ProgressGoal.Reset();
    BestPathRemaining = TNumericLimits<double>::Max();
    BestLocalRemaining = TNumericLimits<double>::Max();
}

bool AHouseDemon::HasStalled(const AAIController& AI, const FVector& Goal)
{
    const FVector Feet = GetNavAgentLocation();
    const auto* Follower = AI.GetPathFollowingComponent();
    const auto Path = Follower->GetPath();
    double Remaining;
    const bool bFollowingPath = RouteOutcome == EMoveOutcome::Moving && Path.IsValid() && !Path->GetPathPoints().IsEmpty();
    double& BestRemaining = bFollowingPath ? BestPathRemaining : BestLocalRemaining;
    if (bFollowingPath)
    {
        const auto& Points = Path->GetPathPoints();
        const int32 Next = FMath::Min(int32(Follower->GetNextPathIndex()), Points.Num() - 1);
        Remaining = FVector::Dist(Feet, Points[Next].Location);
        for (int32 Index = Next + 1; Index < Points.Num(); ++Index)
            Remaining += FVector::Dist(Points[Index - 1].Location, Points[Index].Location);
        if (ProgressRouteID != RouteID)
        {
            ProgressRouteID = RouteID;
            BestRemaining = Remaining;
        }
    }
    else
    {
        // Side steps count only when they advance toward the objective. Keep the
        // reference fixed across small changes in the visible player's position.
        if (!ProgressGoal.IsSet() || FVector::DistSquared2D(Feet, ProgressGoal.GetValue()) < FMath::Square(45.f))
        {
            ProgressGoal = Goal;
            BestRemaining = FVector::Dist2D(Feet, Goal);
        }
        Remaining = FVector::Dist2D(Feet, ProgressGoal.GetValue());
    }

    const double Now = GetWorld()->GetTimeSeconds();
    if (Remaining <= BestRemaining - 30.f)
    {
        BestRemaining = Remaining;
        LastProgressTime = Now;
    }
    return Now - LastProgressTime >= 1.6;
}

void AHouseDemon::BeginRecovery(AAIController& AI, const TCHAR* Reason, const TCHAR* Mode, const FVector& Goal)
{
    if (bChasing)
    {
        LogChaseEvent(TEXT("blocked legacy recovery step during pursuit"));
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    LogStall(Reason, Mode, Goal);
    AI.StopMovement();
    ClearLocalMove();
    ResetProgress();
    SteeringSide *= -1.f;
    if (bInvestigating && InvestigationRetries == 0) ++InvestigationRetries;
    NextRouteAttempt = Now + .65;

    const FVector Here = GetActorLocation();
    constexpr double StepDistance = 70.;
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    const float HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector Feet = Here - FVector(0, 0, HalfHeight);
    // Patrol and investigation can recover onto nearby navigation.
    for (const bool bRequireNav : {true, false})
    {
        for (float Angle : {65.f, -65.f, 110.f, -110.f, 180.f, 0.f})
        {
            const FVector Direction = GetActorForwardVector().RotateAngleAxis(Angle * SteeringSide, FVector::UpVector);
            FVector Target = Here + Direction * StepDistance;
            if (bRequireNav)
            {
                FNavLocation Point;
                if (!Nav || !Nav->ProjectPointToNavigation(Feet + Direction * StepDistance, Point, FVector(20,20,32)) ||
                    FVector::Dist2D(Feet, Point.Location) < 30.f)
                    continue;
                Target = Point.Location + FVector(0, 0, HalfHeight);
            }
            FVector CheckedEnd;
            if (!HasWalkableRoute(Here, Target, nullptr, &CheckedEnd)) continue;
            SetLocalMove(AI, CheckedEnd, ELocalMove::Recovery, Now + 1.);
            return;
        }
    }
}

bool AHouseDemon::TryCapture(ASavingChildCharacter& Player)
{
    const FVector Difference = Player.GetActorLocation() - GetActorLocation();
    if (Difference.SizeSquared2D() > FMath::Square(98.f) || FMath::Abs(Difference.Z) > 115.f)
        return false;

    TArray<FVector> Destinations = RoomLocations;
    const FVector Origin = GetActorLocation();
    Destinations.Sort([Origin](const FVector& A, const FVector& B)
    {
        return FVector::DistSquared(Origin, A) > FVector::DistSquared(Origin, B);
    });
    Destinations.RemoveAll([Origin](const FVector& Point) { return FVector::Dist2D(Origin, Point) < 300.f; });
    return Player.BeginCapture(WalkingDemon, Destinations);
}


#if WITH_EDITOR
#include "StaticMeshCompiler.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "NavMesh/RecastNavMesh.h"

void AHouseDemon::ValidatePatrol()
{
    FStaticMeshCompilingManager::Get().FinishAllCompilation();
    auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav) return;

    for (TActorIterator<ANavMeshBoundsVolume> It(GetWorld()); It; ++It) Nav->OnNavigationBoundsUpdated(*It);
    for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It) Nav->UpdateActorAndComponentsInNavOctree(**It);
    Nav->Tick(0.1f);
    for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
    {
        auto* Data = Nav->GetMutableDataForObject(*It->GetStaticMeshComponent());
        if (Data) Nav->DemandLazyDataGathering(*Data);
        UE_LOG(LogTemp, Display, TEXT("House shell collision bytes %d nav volumes %d"), Data ? Data->CollisionData.Num() : -1, Nav->GetNavigationBounds().Num());
    }
    Nav->Build();
    auto* Recast = Cast<ARecastNavMesh>(Nav->GetDefaultNavDataInstance());
    if (!Recast) return;
    UE_LOG(LogTemp, Display, TEXT("House patrol navigation bounds %s, tiles %d"), *Recast->GetBounds().ToString(), Recast->GetNavMeshTilesCount());
    for (const FVector& Room : RoomLocations)
    {
        FNavLocation Goal;
        const bool bProjected = Nav->ProjectPointToNavigation(Room, Goal, FVector(80,80,90), Recast);
        UE_LOG(LogTemp, Display, TEXT("House patrol room %s projected %d at %s"), *Room.ToString(), bProjected, *Goal.Location.ToString());
    }
}
#endif









