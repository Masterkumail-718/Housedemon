#include "HouseDemon.h"
#include "AIController.h"
#include "Navigation/PathFollowingComponent.h"
#include "Components/CapsuleComponent.h"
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

DEFINE_LOG_CATEGORY_STATIC(LogHouseDemon, Log, All);

static TAutoConsoleVariable<int32> CVarDebugStalls(TEXT("HouseDemon.DebugStalls"), 0,
    TEXT("Write one House Demon movement diagnostic per stall."));

AHouseDemon::AHouseDemon()
{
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
    ResetProgress();
    if (auto* AI = Cast<AAIController>(GetController()))
        AI->GetPathFollowingComponent()->OnRequestFinished.AddUObject(this, &AHouseDemon::OnRouteFinished);
    GetWorldTimerManager().SetTimer(SightTimer, this, &AHouseDemon::UpdateDestination, .15f, true);
}

AHouseDemon::EMoveOutcome AHouseDemon::RequestRoute(AAIController& AI, const FVector& Goal, float Radius,
    bool bIncludeAgentRadius, bool bProjectGoal, bool bAllowPartial)
{
    // MoveTo can finish immediately or abort the previous request inside the call.
    RouteID = FAIRequestID::InvalidRequest;
    RouteGoal = Goal;
    FAIMoveRequest Request(Goal);
    Request.SetAcceptanceRadius(Radius);
    Request.SetReachTestIncludesAgentRadius(bIncludeAgentRadius);
    Request.SetReachTestIncludesGoalRadius(bIncludeAgentRadius);
    Request.SetProjectGoalLocation(bProjectGoal);
    Request.SetAllowPartialPath(bAllowPartial);
    FNavPathSharedPtr Path;
    const FPathFollowingRequestResult Result = AI.MoveTo(Request, &Path);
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
        if (Offset.SizeSquared2D() <= FMath::Square(12.f))
        {
            if (LocalMode == ELocalMove::Investigate)
            {
                RouteOutcome = EMoveOutcome::Arrived;
                RouteResult = TEXT("Local arrival");
            }
            LocalTarget.Reset();
        }
        else
        {
            AddMovementInput(Offset.GetSafeNormal2D(), 1.f);
        }
    }
    UpdateSearchBlend(DeltaSeconds);
    WalkingDemon->SetPlaybackSpeed(FMath::Clamp(GetVelocity().Size2D() / GetCharacterMovement()->MaxWalkSpeed, 0.f, 1.f));
}

void AHouseDemon::SetRunning(bool bRun)
{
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
bool AHouseDemon::SeesPlayer(const APawn& Player) const
{
    const FVector Eyes = GetActorLocation() + FVector(0, 0, 76);
    FVector Target = Player.GetPawnViewLocation();
    if (const auto* Character = Cast<ASavingChildCharacter>(&Player))
        Target = Character->GetEyesLocation();
    const auto* Body = Cast<ACharacter>(&Player);
    constexpr float AllAngleDetectionDistanceCm = 300.f;
    const bool NearStandingPlayer = Body && !Body->bIsCrouched &&
        FVector::DistSquared(GetActorLocation(), Player.GetActorLocation()) <= FMath::Square(AllAngleDetectionDistanceCm);
    const FVector Delta = Target - Eyes;
    if (Delta.SizeSquared() > FMath::Square(SightRange) ||
        (!NearStandingPlayer && FVector::DotProduct(GetActorForwardVector(), Delta.GetSafeNormal2D()) <
        FMath::Cos(FMath::DegreesToRadians(ViewAngle * .5f))))
    {
        return false;
    }
    FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonSight), true, this);
    Query.AddIgnoredActor(&Player);
    return !GetWorld()->LineTraceTestByChannel(Eyes, Target, ECC_Visibility, Query);
}

void AHouseDemon::UpdateDestination()
{
    auto* AI = Cast<AAIController>(GetController());
    if (!AI) return;

    APawn* Player = UGameplayStatics::GetPlayerPawn(this, 0);
    auto* Character = Cast<ASavingChildCharacter>(Player);
    if (Character && Character->IsBeingCaptured()) return;

    const double Now = GetWorld()->GetTimeSeconds();
    const bool bDetected = Player && (!Character || !Character->IsCaptureProtected()) && SeesPlayer(*Player);
    if (bDetected)
    {
        if (!bChasing)
        {
            if (!IsRecovering())
            {
                ClearLocalMove();
                AI->StopMovement();
            }
            ResetProgress();
            NextRouteAttempt = Now;
        }
        bChasing = true;
        bInvestigating = false;
        SearchEnds = 0;
        LastSeen = Player->GetNavAgentLocation();
        if (Character && TryCapture(*Character))
        {
            ClearLocalMove();
            SearchWeight = 0.f;
            SearchPose->SetVisibility(false);
            WalkingDemon->SetVisibility(true);
            AI->StopMovement();
            bChasing = false;
            ResetProgress();
            return;
        }
    }
    else if (bChasing)
    {
        bChasing = false;
        bInvestigating = true;
        InvestigationRetries = 0;
        if (!IsRecovering()) ClearLocalMove();
        AI->StopMovement();
        RouteOutcome = EMoveOutcome::None;
        NextRouteAttempt = Now;
        ResetProgress();
    }

    constexpr float RunStartDistanceCm = 1000.f;
    SetRunning(bDetected && FVector::DistSquared(GetActorLocation(), Player->GetActorLocation()) >= FMath::Square(RunStartDistanceCm));

    // Finish a short, collision-checked escape step before requesting another route.
    // Sight, capture and switching objectives still run every decision tick.
    if (IsRecovering())
    {
        if (LocalTarget.IsSet() && Now < LocalMoveExpires &&
            HasWalkableRoute(GetActorLocation(), LocalTarget.GetValue()))
            return;
        ClearLocalMove();
        ResetProgress();
    }

    if (bChasing)
    {
        UpdateChase(*AI, *Player, Now);
        return;
    }
    if (bInvestigating)
    {
        UpdateInvestigation(*AI, Now);
        if (bInvestigating) return;
    }
    if (SearchEnds > Now) return;
    SearchEnds = 0.;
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
        FHitResult Blocker;
        if (GetWorld()->SweepSingleByProfile(Blocker, PreviousCenter, Center, FQuat::Identity,
            Capsule->GetCollisionProfileName(), Shape, Query))
        {
            RecordBlocker(Blocker);
            return false;
        }
        PreviousCenter = Center;
    }
    // The route is for a specific floor. Reject an unrelated walkable surface above or below it.
    if (FMath::Abs(PreviousCenter.Z - End.Z) > MaxStep + 2.f) return false;
    if (CheckedEnd) *CheckedEnd = PreviousCenter;
    return true;
}

void AHouseDemon::SetLocalMove(AAIController& AI, const FVector& Target, ELocalMove Mode, double Expires)
{
    if (AI.GetMoveStatus() != EPathFollowingStatus::Idle)
        AI.GetPathFollowingComponent()->AbortMove(*this, FPathFollowingResultFlags::NewRequest,
            FAIRequestID::CurrentRequest, EPathFollowingVelocityMode::Keep);
    LocalTarget = Target;
    LocalMode = Mode;
    LocalMoveExpires = Expires;
}

void AHouseDemon::ClearLocalMove()
{
    LocalTarget.Reset();
    LocalMode = ELocalMove::None;
    LocalMoveExpires = 0.;
}

bool AHouseDemon::TryDetour(AAIController& AI, const FVector& ApproachGoal, const AActor* IgnoredActor)
{
    const FVector Here = GetActorLocation();
    const FVector Forward = (ApproachGoal - Here).GetSafeNormal2D();
    if (Forward.IsNearlyZero()) return false;
    const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward);
    for (float Width : {40.f, 75.f, 115.f})
    {
        for (float Sign : {SteeringSide, -SteeringSide})
        {
            const FVector Bypass = Here + Forward * 30.f + Side * (Width * Sign);
            FVector CheckedEnd = Bypass;
            if (HasWalkableRoute(Here, Bypass, IgnoredActor, &CheckedEnd) &&
                HasWalkableRoute(CheckedEnd, ApproachGoal, IgnoredActor))
            {
                SetLocalMove(AI, CheckedEnd, ELocalMove::Detour, GetWorld()->GetTimeSeconds() + 2.);
                return true;
            }
        }
    }
    return false;
}

void AHouseDemon::UpdateChase(AAIController& AI, const APawn& Player, double Now)
{
    const FVector Goal = LastSeen;
    const bool bMoving = LocalTarget.IsSet() || RouteOutcome == EMoveOutcome::Moving;
    if (bMoving && HasStalled(AI, Goal))
    {
        BeginRecovery(AI, TEXT("no progress"), TEXT("Chase"), Goal);
        return;
    }

    const FVector Here = GetActorLocation();
    const FVector Offset = Goal + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) - Here;
    const FVector ApproachGoal = Here + Offset.GetSafeNormal2D() * FMath::Min(Offset.Size2D(), 320.);
    if (LocalMode == ELocalMove::Detour && LocalTarget.IsSet() && Now < LocalMoveExpires &&
        HasWalkableRoute(Here, LocalTarget.GetValue(), &Player))
        return;
    const bool bSameFloor = FMath::Abs(Offset.Z) < 110.f;
    const bool bCouldSteer = bSameFloor && Offset.Size2D() > 12.f;
    const bool bRetryRoute = Now >= NextRouteAttempt &&
        (RouteOutcome != EMoveOutcome::Moving || FVector::DistSquared(Goal, RouteGoal) > FMath::Square(25.f));
    if (bCouldSteer && Offset.Size2D() <= 320.f && Now >= RetryDirectAfter)
    {
        FVector CheckedEnd;
        if (HasWalkableRoute(Here, ApproachGoal, &Player, &CheckedEnd))
        {
            SetLocalMove(AI, CheckedEnd, ELocalMove::Approach);
            return;
        }
    }

    ClearLocalMove();
    if (bRetryRoute)
    {
        NextRouteAttempt = Now + .45;
        RequestRoute(AI, Goal, 5.f, true, true, true);
    }
    if (RouteOutcome == EMoveOutcome::Moving && !AI.GetPathFollowingComponent()->HasPartialPath()) return;
    if (bCouldSteer && Offset.Size2D() > 320.f && Now >= RetryDirectAfter)
    {
        FVector CheckedEnd;
        if (HasWalkableRoute(Here, ApproachGoal, &Player, &CheckedEnd))
        {
            SetLocalMove(AI, CheckedEnd, ELocalMove::Approach);
            return;
        }
    }
    if (bCouldSteer && TryDetour(AI, ApproachGoal, &Player)) return;
    if (bRetryRoute && RouteOutcome != EMoveOutcome::Moving)
        BeginRecovery(AI, TEXT("route unavailable"), TEXT("Chase"), Goal);
}

void AHouseDemon::UpdateInvestigation(AAIController& AI, double Now)
{
    if (LocalTarget.IsSet())
    {
        if (HasStalled(AI, LastSeen) || !HasWalkableRoute(GetActorLocation(), LocalTarget.GetValue()))
            BeginRecovery(AI, TEXT("local route interrupted"), TEXT("Investigate"), LastSeen);
        return;
    }
    if (RouteOutcome == EMoveOutcome::Moving)
    {
        if (HasStalled(AI, LastSeen))
            BeginRecovery(AI, TEXT("no progress"), TEXT("Investigate"), LastSeen);
        return;
    }

    const FVector Feet = GetNavAgentLocation();
    const bool bAtLastSeen = FVector::Dist2D(Feet, LastSeen) <= 45.f &&
        FMath::Abs(Feet.Z - LastSeen.Z) <= GetCharacterMovement()->MaxStepHeight;
    if (bAtLastSeen && RouteOutcome == EMoveOutcome::Arrived)
    {
        bInvestigating = false;
        if (SearchClip)
        {
            if (SearchWeight <= 0.f) SearchTime = 0.f;
            SearchEnds = Now + SearchClip->CalculateDuration() - SearchTime;
        }
        ResetProgress();
        return;
    }
    if (Now < NextRouteAttempt) return;

    if (InvestigationRetries >= 3)
    {
        bInvestigating = false;
        ResetProgress();
        return;
    }

    const FVector GoalCenter = LastSeen + FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    const bool bCanFinishOnFoot = RouteOutcome == EMoveOutcome::Partial ||
        RouteOutcome == EMoveOutcome::Failed || RouteOutcome == EMoveOutcome::Arrived;
    if (bCanFinishOnFoot && FVector::Dist2D(Feet, LastSeen) <= 320.f)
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
    const EMoveOutcome Outcome = RequestRoute(AI, LastSeen, 15.f, true, true, InvestigationRetries == 1);
    if (Outcome == EMoveOutcome::Moving || (Outcome == EMoveOutcome::Arrived && bAtLastSeen)) return;
    BeginRecovery(AI, TEXT("route did not reach last sighting"), TEXT("Investigate"), LastSeen);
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
    const double Now = GetWorld()->GetTimeSeconds();
    LogStall(Reason, Mode, Goal);
    AI.StopMovement();
    ClearLocalMove();
    ResetProgress();
    SteeringSide *= -1.f;
    if (bInvestigating && InvestigationRetries == 0) ++InvestigationRetries;
    NextRouteAttempt = Now + .65;
    RetryDirectAfter = Now + 1.25;

    const FVector Here = GetActorLocation();
    const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    const float HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector Feet = Here - FVector(0, 0, HalfHeight);
    // Prefer a step toward navigation. Falling back to collision-only steps lets
    // the demon back out of gaps in the navmesh without relocating it.
    for (const bool bRequireNav : {true, false})
    {
        for (float Angle : {65.f, -65.f, 110.f, -110.f, 180.f, 0.f})
        {
            const FVector Direction = GetActorForwardVector().RotateAngleAxis(Angle * SteeringSide, FVector::UpVector);
            FVector Target = Here + Direction * 70.f;
            if (bRequireNav)
            {
                FNavLocation Point;
                if (!Nav || !Nav->ProjectPointToNavigation(Feet + Direction * 70.f, Point, FVector(20,20,32)) ||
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









