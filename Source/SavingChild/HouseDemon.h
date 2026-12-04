#pragma once

#include "CoreMinimal.h"
#include "AITypes.h"
#include "GameFramework/Character.h"
#include "HouseDemon.generated.h"

class UGeometryCacheComponent;
class ASavingChildCharacter;
class AAIController;
struct FPathFollowingResult;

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

protected:
    void BeginPlay() override;
    void MoveBlockedBy(const FHitResult& Impact) override;

private:
    bool SeesPlayer(const APawn& Player) const;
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
    enum class ELocalMove : uint8 { None, Approach, Detour, Investigate, Recovery };
    bool HasWalkableRoute(const FVector& Start, const FVector& End,
        const AActor* IgnoredActor = nullptr, FVector* CheckedEnd = nullptr);
    bool TryDetour(AAIController& AI, const FVector& ApproachGoal, const AActor* IgnoredActor);
    void SetLocalMove(AAIController& AI, const FVector& Target, ELocalMove Mode, double Expires = 0.);
    void ClearLocalMove();
    bool IsRecovering() const { return LocalMode == ELocalMove::Recovery; }
    void UpdateChase(AAIController& AI, const APawn& Player, double Now);
    void UpdateInvestigation(AAIController& AI, double Now);
    void UpdatePatrol(AAIController& AI, double Now);
    void ResetProgress();
    bool HasStalled(const AAIController& AI, const FVector& Goal);
    void BeginRecovery(AAIController& AI, const TCHAR* Reason, const TCHAR* Mode, const FVector& Goal);

    TOptional<FVector> LocalTarget;
    ELocalMove LocalMode = ELocalMove::None;
    double LocalMoveExpires = 0.;
    FAIRequestID ProgressRouteID = FAIRequestID::InvalidRequest;
    TOptional<FVector> ProgressGoal;
    double BestPathRemaining = TNumericLimits<double>::Max();
    double BestLocalRemaining = TNumericLimits<double>::Max();
    double LastProgressTime = 0.;
    double NextRouteAttempt = 0.;
    double RetryDirectAfter = 0.;
    int32 InvestigationRetries = 0;
    float SteeringSide = 1.f;
    FVector LastSeen = FVector::ZeroVector;
    double SearchEnds = 0;
    bool bInvestigating = false;
    bool bChasing = false;
};








