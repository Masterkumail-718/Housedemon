#pragma once

#include "CoreMinimal.h"
#include "AITypes.h"
#include "GameFramework/Character.h"
#include "HouseDemonAwareness.h"
#include "HouseDemon.generated.h"

class UGeometryCacheComponent;
class ASavingChildCharacter;
class AHouseDoor;
class AAIController;
class AHousePickup;
struct FPathFollowingResult;

USTRUCT(BlueprintType)
struct FHouseDemonIntensityTier
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin="0", Units="s"))
    float DoorOpenDelay = .25f;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin=".01", ClampMax="1"))
    float NoiseFooledChance = .8f;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin="2", ClampMax="3"))
    int32 SearchPointCount = 2;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin="0", ClampMax="1"))
    float CueProbability = .9f;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin="1", Units="s"))
    float TrickCooldown = 60.f;

    UPROPERTY(EditAnywhere, Category="Intensity")
    bool bDoorTrick = true;

    UPROPERTY(EditAnywhere, Category="Intensity")
    bool bItemTrick = false;

    UPROPERTY(EditAnywhere, Category="Intensity")
    bool bLightTrick = false;

    UPROPERTY(EditAnywhere, Category="Intensity")
    bool bFakeChase = false;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin=".01"))
    float DetectionFillRate = .85f;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin=".01"))
    float DetectionDecayRate = .26f;

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(ClampMin="1", Units="s"))
    float ToySequenceCooldown = 65.f;

    UPROPERTY(EditAnywhere, Category="Intensity")
    FVector2D RestSeconds = FVector2D(3., 5.);

    UPROPERTY(EditAnywhere, Category="Intensity", meta=(Units="s"))
    FVector2D PeekInterval = FVector2D(60., 90.);

    UPROPERTY(EditAnywhere, Category="Intensity")
    bool bLegacyWatchAndStalk = false;
};

UCLASS()
class AHouseDemon : public ACharacter
{
    GENERATED_BODY()

public:
    AHouseDemon();
#if WITH_EDITOR
    UFUNCTION(CallInEditor, Category="Demon|Patrol")
    void ValidatePatrol();
#endif
    void Tick(float DeltaSeconds) override;
    bool ForcePeek();

protected:
    void BeginPlay() override;
    void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    void MoveBlockedBy(const FHitResult& Impact) override;
    UFUNCTION(BlueprintImplementableEvent, Category="Demon|Cues")
    void OnPredatorCue(FName Cue);
    UFUNCTION(BlueprintImplementableEvent, Category="Demon|Cues")
    void OnBellAudibilityChanged(bool bAudible);

private:
    enum class EPredatorTrick : uint8 { None, OpenDoor, CloseDoor, MovePickup, ToggleLight, Feint, CutAhead, Stalk, WatchDoor };
    void ObserveDoorEvidence(const APawn& Player, double Now);
    bool UpdateTricks(AAIController& AI, const APawn* Player, bool bVisible, bool bProtected, double Now);
    bool StartTrick(AAIController& AI, EPredatorTrick Kind, AActor* Target, const FVector& Hint, double Now);
    void CancelTrick(AAIController& AI);
    bool CanToy(double Now) const;
    void RecordToyAction(double Now);
    void CancelPacing(AAIController& AI, const TCHAR* Reason);
    bool TryWatchArea(AAIController& AI, const FVector& Area, double Now);
    bool HasToySequenceBudget(double Now);
    TOptional<FVector> GetToyArea(double Now) const;
    void UpdateBell(bool bHunting, double Now);
    bool IsVisibleToPlayer(const APawn& Player, const FVector& Point, const AActor* Target = nullptr) const;

    enum class EPeekPhase : uint8 { None, Approach, Reveal, Hold, Withdraw };
    struct FPeekCandidate
    {
        FVector Reveal;
        FVector Cover;
        bool bDoorway;
    };
    void AdvancePeekSchedule(double Now);
    const TCHAR* GetPeekBlockReason(double Now) const;
    void RefreshPeekCandidates(const APawn& Player, double Now);
    bool TryStartPeek(AAIController& AI, const APawn& Player, double Now, bool bForced = false);
    bool UpdatePeek(AAIController& AI, const APawn& Player, double Now);
    void EndPeek(AAIController& AI, const TCHAR* Reason);
    bool CanPlayerSeePeek(const APawn& Player, const FVector& Feet, bool bRequireInFrame) const;
    void LogPeek(const TCHAR* Message, bool bForced = false) const;

    EPeekPhase PeekPhase = EPeekPhase::None;
    TArray<FPeekCandidate> PeekCandidates;
    TOptional<FVector> PeekArea;
    FVector PeekReveal = FVector::ZeroVector;
    FVector PeekCover = FVector::ZeroVector;
    double NextPeekAreaRefresh = 0.;
    double NextPeekScan = 0.;
    double NextPeekAttempt = 0.;
    double PeekPhaseEnds = 0.;
    double PeekLastClock = 0.;
    double PeekFirstAllowedAt = 0.;
    double PeekTimeRemaining = 0.;
    int32 PeekScanCount = 0;
    bool bForcedPeek = false;

    UPROPERTY(EditAnywhere, Category="Demon|Peek", meta=(ClampMin="1", Units="cm"))
    float PeekMinDistance = 900.f;

    UPROPERTY(EditAnywhere, Category="Demon|Peek", meta=(Units="cm"))
    FVector2D PeekPreferredDistance = FVector2D(1200., 2500.);

    UPROPERTY(EditAnywhere, Category="Demon|Peek", meta=(ClampMin="1", Units="cm"))
    float PeekMaxDistance = 3500.f;

    UPROPERTY(EditAnywhere, Category="Demon|Peek", meta=(ClampMin="1", Units="cm"))
    float PeekWithdrawDistance = 800.f;

    UPROPERTY(EditAnywhere, Category="Demon|Peek", meta=(Units="s"))
    FVector2D PeekHoldSeconds = FVector2D(1.5, 3.);
    EPredatorTrick Trick = EPredatorTrick::None;
    TWeakObjectPtr<AActor> TrickActor;
    TWeakObjectPtr<AHousePickup> CarriedPickup;
    TWeakObjectPtr<AHouseDoor> ObservedDoor;
    TOptional<FVector> PreviousSighting;
    FVector ObservedHeading = FVector::ZeroVector;
    double PreviousSightingAt = 0.;
    double NextDoorObservation = 0.;
    double DoorObservedAt = -1.;
    double ProcessedDoorClose = -1.;
    double NextTrickCheck = 0.;
    double NextTrickAt = 0.;
    double TrickExpires = 0.;
    double TrickSafeAfter = 0.;
    double NextBellRoll = 0.;
    bool bObservedDoorClosed = false;
    bool bBellAudible = false;
    int32 ToyActionsInSequence = 0;
    double ToySequenceEnds = 0.;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="1"))
    int32 MaxToyActionsInSequence = 3;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="1", Units="s"))
    float ToyEvidenceLifetime = 26.f;

    UPROPERTY(EditAnywhere, Category="Demon|Movement", meta=(ClampMin="1", ClampMax="200", Units="deg/s"))
    float NonChaseTurnRate = 120.f;

    UPROPERTY(EditAnywhere, Category="Demon|Movement", meta=(ClampMin="0", ClampMax=".25"))
    float NonChasePaceVariation = .15f;

    UPROPERTY(EditAnywhere, Category="Demon|Movement", meta=(ClampMin="1", Units="s"))
    float NonChasePacePeriod = 6.f;

    bool bUsingRunGait = false;
    float WalkPace = 1.f;
    void UpdateBodyMovement(float DeltaSeconds);
    UPROPERTY(EditAnywhere, Category="Demon|Intensity")
    TArray<FHouseDemonIntensityTier> IntensityTiers;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="1", Units="cm"))
    float MenaceRadius = 900.f;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="0", ClampMax="1"))
    float MenaceVisibleRate = .13f;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="0", ClampMax="1"))
    float MenaceNearbyRate = .035f;

    UPROPERTY(EditAnywhere, Category="Demon|Intensity", meta=(ClampMin="0", ClampMax="1"))
    float MenaceDecayRate = .10f;

    const FHouseDemonIntensityTier& GetIntensityTier() const;
    void InitializeIntensity();
    float GetTierDoorDelay() const;
    void LogBehavior(const TCHAR* Decision) const;
    bool UpdateMenace(AAIController& AI, bool bVisible, bool bNearby, bool bProtected, double Now);
    float Menace = 0.f;
    double MenaceSampleTime = 0.;
    double NextBreatherAttempt = 0.;
    double BreatherTravelEnds = 0.;
    double BreatherEnds = 0.;
    bool bHasSighting = false;

    UPROPERTY(EditAnywhere, Category="Demon|Hearing")
    TMap<EHouseNoise, FHouseNoiseProfile> HearingProfiles;

    UPROPERTY(EditAnywhere, Category="Demon|Hearing")
    TArray<EHouseNoise> IgnoredNoiseKinds;

    UPROPERTY(EditAnywhere, Category="Demon|Hearing", meta=(ClampMin="1", Units="cm"))
    float ImpactSearchRadius = 360.f;

    UPROPERTY(EditAnywhere, Category="Demon|Search", meta=(ClampMin="1", Units="cm"))
    float LostSightSearchRadius = 500.f;

    UPROPERTY(EditAnywhere, Category="Demon|Search", meta=(ClampMin="1", Units="cm"))
    float SearchInnerGap = 100.f;

    UPROPERTY(EditAnywhere, Category="Demon|Search", meta=(ClampMin="1", Units="cm"))
    float ObjectiveSearchGap = 145.f;

    UPROPERTY(EditAnywhere, Category="Demon|Search")
    FName SearchObjectiveTag = TEXT("DemonSearchGoal");

    UPROPERTY(EditAnywhere, Category="Demon|Awareness", meta=(ClampMin="120", ClampMax="360", Units="deg"))
    float CloseConeDegrees = 220.f;

    UPROPERTY(EditAnywhere, Category="Demon|Awareness", meta=(ClampMin="0", Units="cm"))
    float RearCheckRadius = 150.f;

    enum class ESightZone : uint8 { None, Normal, Close, Rear, StandingProximity };
    enum class ESearchPointKind : uint8 { Search, Spot };
    struct FSearchPoint { FVector Location; ESearchPointKind Kind; int32 ShrinkStep; bool bLead = false; };
    struct FHeardEvidence { FHouseNoise Noise; float Score; };
    void UpdateAwareness(ESightZone Zone, float Exposure, const APawn* Player, double Now);
    bool IsAwarenessDebugEnabled() const;
    void LogAwareness(const TCHAR* Message) const;
    void HearNoise(const UWorld* World, const FHouseNoise& Noise);
    void ConsiderNoise(AAIController& AI, double Now, bool bProtected);
    void BuildSearchPoints(const FVector& Origin, int32 Count, float Radius, bool bCheckCover);
    void PlanLostSightSearch(double Now);
    void RefreshSearchRestrictions();
    bool IsSearchPointAllowed(const FVector& Point) const;
    bool BeginSpot(AAIController& AI, const FVector& FacingPoint, double Now, bool bToy);
    bool UpdateSpot(double Now);
    void ClearSpot();
    void StartLookAround(double Now, float DurationLimit = 0.f);
    void LogSearchPlan() const;
    bool NextEvidencePoint(AAIController& AI, double Now);
    FVector GetInvestigationGoal() const { return EvidenceGoal.IsSet() ? EvidenceGoal.GetValue() : LastSeen; }
    TOptional<FHeardEvidence> HeardEvidence;
    TOptional<FVector> EvidenceGoal;
    TArray<FSearchPoint> EvidencePoints;
    TArray<TWeakObjectPtr<AHouseDemonSearchExclusion>> SearchExclusions;
    TArray<TWeakObjectPtr<AActor>> SearchObjectives;
    TOptional<FVector> SearchOrigin;
    TOptional<FVector> SpotLookTarget;
    double SearchOriginTime = 0.;
    double SpotTurnEnds = 0.;
    double NextNoiseResponse = 0.;
    double LastAwarenessTick = 0.;
    float DetectionMeter = 0.f;
    float ActiveEvidenceScore = 0.f;
    bool bAwarenessVisible = false;
    bool bEvidenceLead = false;
    bool bToySpot = false;

    ESightZone SensePlayer(const APawn& Player, bool bUseMeterCones, float& Exposure) const;
    void UpdateDestination();
    bool TryCapture(ASavingChildCharacter& Player);
    enum class EMoveOutcome : uint8 { None, Moving, Arrived, Partial, Aborted, Failed };
    EMoveOutcome RequestRoute(AAIController& AI, const FVector& Goal, float Radius,
        bool bIncludeAgentRadius, bool bProjectGoal, bool bAllowPartial);
    void OnRouteFinished(FAIRequestID RequestID, const FPathFollowingResult& Result);
    void LogStall(const TCHAR* Reason, const TCHAR* Mode, const FVector& Goal);
    void RecordFloorSample(const FVector& Point, const FHitResult& Hit, bool bWalkable);
    void RecordBlocker(const FHitResult& Hit);

    FAIRequestID RouteID = FAIRequestID::InvalidRequest;
    FVector RouteGoal = FVector::ZeroVector;
    EMoveOutcome RouteOutcome = EMoveOutcome::None;
    FString RouteResult;
    FString LastBlocker;
    FString LastFloorSample;
    uint32 RecoveryCount = 0;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UGeometryCacheComponent> WalkingDemon;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<class UCapsuleComponent> PickupCollision;

    UPROPERTY(EditAnywhere, Category="Demon|Sight", meta=(ClampMin="1", Units="cm"))
    float SightRange = 10000.f;

    UPROPERTY(EditAnywhere, Category="Demon|Sight", meta=(ClampMin="1", ClampMax="180", Units="deg"))
    float ViewAngle = 120.f;

    UPROPERTY(EditInstanceOnly, Category="Demon|Patrol")
    TArray<FVector> RoomLocations;

    UPROPERTY(EditAnywhere, Category="Demon|Doors", meta=(ClampMin="0", Units="s"))
    float DoorOpenDelay = .25f;

    AHouseDoor* FindBlockingDoor(const FVector& RouteTarget, const APawn* Player, FHitResult& Hit,
        double MaxDistance = 240.) const;
    bool UpdateDoorTraversal(AAIController& AI, const APawn* Player, double Now, const FHitResult* ChaseDoorHit = nullptr);
    bool TryOpenDoorway(AAIController& AI, AHouseDoor& Door, const FVector& Goal, double Now,
        const TOptional<FVector>& PatrolGoal, bool bJustOpened = false);
    void ClearDoorWait();
    TWeakObjectPtr<AHouseDoor> SightDoor;
    TWeakObjectPtr<AHouseDoor> WaitingDoor;
    TWeakObjectPtr<AHouseDoor> DeferredDoor;
    TWeakObjectPtr<AHouseDoor> CrossingDoor;
    TWeakObjectPtr<AHouseDoor> RecentCrossingDoor;
    TOptional<FVector> CrossingExit;
    TOptional<FVector> CrossingPatrolGoal;
    FVector DoorApproach = FVector::ZeroVector;
    FVector DoorContact = FVector::ZeroVector;
    FVector DoorChaseGoal = FVector::ZeroVector;
    TOptional<FVector> PausedPatrolGoal;
    TOptional<double> DoorOpenAt;
    double DoorWaitExpires = 0.;
    double DoorRetryAfter = 0.;
    double CrossingRetryAfter = 0.;
    bool bCrossingBlockedByPanel = false;

    FTimerHandle SightTimer;
    UPROPERTY()
    TObjectPtr<class UGeometryCache> SearchClip;
    UPROPERTY()
    TObjectPtr<class UGeometryCache> WalkClip;
    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USkeletalMeshComponent> SearchPose;
    float SearchWeight = 0.f;
    float SearchTime = 0.f;
    void UpdateSearchBlend(float DeltaSeconds);
    UPROPERTY()
    TObjectPtr<class UGeometryCache> RunClip;
    void SetRunning(bool bRun);
    enum class ELocalMove : uint8 { None, Investigate, Recovery, DoorRetreat, DoorCrossing, Peek };
    bool HasWalkableRoute(const FVector& Start, const FVector& End,
        const AActor* IgnoredActor = nullptr, FVector* CheckedEnd = nullptr);
    void SetLocalMove(AAIController& AI, const FVector& Target, ELocalMove Mode, double Expires = 0.);
    void ClearLocalMove();
    bool IsRecovering() const { return LocalMode == ELocalMove::Recovery; }
    void AbortRouteKeepingVelocity(AAIController& AI);
    void BeginChase(AAIController& AI, double Now);
    void EndChase(AAIController& AI);
    bool UpdateChase(AAIController& AI, const APawn* Player, double Now);
    void TickChaseSteering();
    void ResetChaseProgress(double Now);
    bool HasChaseStalled(const FVector& Forward, double Now);
    void LogChaseDecision(double Now) const;
    void LogChaseEvent(const TCHAR* Reason) const;
    void UpdateInvestigation(AAIController& AI, double Now);
    void UpdatePatrol(AAIController& AI, double Now);
    void ResetProgress();
    bool HasStalled(const AAIController& AI, const FVector& Goal);
    void BeginRecovery(AAIController& AI, const TCHAR* Reason, const TCHAR* Mode, const FVector& Goal);

    TOptional<FVector> LocalTarget;
    FVector LocalDirection = FVector::ZeroVector;
    ELocalMove LocalMode = ELocalMove::None;
    double LocalMoveExpires = 0.;
    FAIRequestID ProgressRouteID = FAIRequestID::InvalidRequest;
    TOptional<FVector> ProgressGoal;
    double BestPathRemaining = TNumericLimits<double>::Max();
    double BestLocalRemaining = TNumericLimits<double>::Max();
    double LastProgressTime = 0.;
    double NextRouteAttempt = 0.;
    int32 InvestigationRetries = 0;
    float SteeringSide = 1.f;
    FVector LastSeen = FVector::ZeroVector;
    double SearchEnds = 0;
    bool bInvestigating = false;
    bool bChasing = false;
    enum class EChaseMode : uint8 { Steer, Route };
    EChaseMode ChaseMode = EChaseMode::Steer;
    bool bChaseVisible = false;
    bool bChaseStalled = false;
    bool bChaseOtherFloor = false;
    bool bChaseRouteForFloor = false;
    bool bWalkedOffLedgesBeforeChase = true;
    float ChaseSteerAngle = 0.f;
    float ChaseSide = 0.f;
    double ChaseSideUntil = 0.;
    double ChaseModeChangedAt = 0.;
    double ChaseRouteStartedAt = 0.;
    FAIRequestID ChaseRouteID = FAIRequestID::InvalidRequest;
    TOptional<FVector> LastChaseRouteGoal;
    FVector LastChaseRouteOrigin = FVector::ZeroVector;
    TWeakObjectPtr<UPrimitiveComponent> LastChaseRouteBlocker;
    double LastChaseRouteAttemptAt = 0.;
    bool bLastChaseRouteForFloor = false;
    FVector ChaseProgressPosition = FVector::ZeroVector;
    FVector ChaseSlideOrigin = FVector::ZeroVector;
    FVector ChaseSlideDirection = FVector::ZeroVector;
    TWeakObjectPtr<UPrimitiveComponent> ChaseFeelerBlocker;
    TOptional<double> ChaseLargeBlockSince;
    double ChaseLastProgressAt = 0.;
    double ChaseForwardGain = 0.;
    bool bChaseSteeringAroundBlocker = false;
    const TCHAR* ChaseDecisionReason = TEXT("none");
    FString ChaseFeelerSummary;
};








