#include "SavingChild.h"

#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "HouseDemonAwareness.h"
#include "HouseExitState.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"

DEFINE_LOG_CATEGORY_STATIC(LogHouseDoor, Log, All);

namespace
{
const FName ExitDoorTag(TEXT("ExitDoor"));
const FName FrontDoorTag(TEXT("FrontDoor"));
constexpr double SlamDelay = .4;
constexpr double SlamClearanceWait = 2.;
constexpr double ClearanceCheckInterval = .12;
constexpr double RattleCooldown = .6;
}

bool AHouseDoor::IsExitDoor() const
{
    return ActorHasTag(ExitDoorTag) || IsFrontDoor();
}

bool AHouseDoor::IsFrontDoor() const
{
    return ActorHasTag(FrontDoorTag);
}

bool AHouseDoor::GetEntryThreshold(FVector& Center, FVector& Width, FVector& Inward, double& HalfWidth, double& HalfHeight) const
{
    if (!IsFrontDoor() || !GetDoorway(Center, Width, HalfWidth)) return false;
    HalfHeight = DoorCollision->GetScaledBoxExtent().Z;
    Inward = FVector::CrossProduct(FVector::UpVector, Width).GetSafeNormal2D();
    const USceneComponent* Parent = RootComponent->GetAttachParent();
    const FQuat ClosedWorld = Parent ? Parent->GetComponentQuat() * ClosedRotation : ClosedRotation;
    const FVector Hint = ClosedWorld.RotateVector(EntryInwardHint).GetSafeNormal2D();
    const double Alignment = FVector::DotProduct(Inward, Hint);
    if (FMath::Abs(Alignment) < .2) return false;
    if (Alignment < 0.) Inward *= -1.;
    return true;
}

bool AHouseDoor::CrossesLockedThreshold(const FVector& Start, const FVector& End) const
{
    if (!bExitLocked || !DoorCollision->IsCollisionEnabled()) return false;
    const FTransform& Transform = ExitThreshold->GetComponentTransform();
    const FVector Extent = ExitThreshold->GetUnscaledBoxExtent() + FVector(0, 0, 35.);
    const FVector LocalStart = Transform.InverseTransformPosition(Start);
    const FVector LocalEnd = Transform.InverseTransformPosition(End);
    // Reject routes through the seal while Recast is rebuilding. A route
    // starting just inside the seal can still move away from it.
    const FBox Bounds(-Extent, Extent);
    if (Bounds.IsInsideOrOn(LocalStart) && !Bounds.IsInsideOrOn(LocalEnd))
    {
        const bool bWidthAlongX = Extent.X >= Extent.Y;
        const double StartDepth = bWidthAlongX ? LocalStart.Y : LocalStart.X;
        const double EndDepth = bWidthAlongX ? LocalEnd.Y : LocalEnd.X;
        if (StartDepth * EndDepth > 0. && FMath::Abs(EndDepth) > FMath::Abs(StartDepth)) return false;
    }
    return FMath::LineBoxIntersection(Bounds, LocalStart, LocalEnd, LocalEnd - LocalStart);
}

void AHouseDoor::SetExitLocked(bool bLocked, bool bSlamFront)
{
    if (!IsExitDoor() || (bExitLocked == bLocked && !bSlamFront)) return;
    bExitLocked = bLocked;
    bSlamPending = bLocked && bSlamFront && MotionAlpha > KINDA_SMALL_NUMBER;
    bSlamMoving = false;
    if (bLocked)
    {
        const double Now = GetWorld()->GetTimeSeconds();
        bWantsOpen = false;
        bOpeningStarted = false;
        CloseAfter = Now + (bSlamPending ? SlamDelay : 0.);
        SlamWaitUntil = CloseAfter + SlamClearanceWait;
        NextSecuredCloseCheck = Now;
        if (DoorCollision->IsCollisionEnabled())
        {
            ExitThreshold->SetCanEverAffectNavigation(true);
            PrepareSecuredClose(Now);
        }
        else
            UE_LOG(LogHouseDoor, Warning, TEXT("Tagged exit %s has no panel collision."), *GetName());
    }
    else
    {
        ExitThreshold->SetCanEverAffectNavigation(false);
        ExitThreshold->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    if (IsHouseDoorDebugEnabled())
        UE_LOG(LogHouseDoor, Log, TEXT("%s exit locked=%d slam_pending=%d"), *GetName(), bLocked, bSlamPending);
    SetActorTickEnabled(true);
}

bool AHouseDoor::PrepareSecuredClose(double Now)
{
    if (!DoorCollision->IsCollisionEnabled()) return true;

    const FCollisionObjectQueryParams PawnOnly(ECC_Pawn);
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(SecuredExitClearance), false, this);
    const auto IsOccupied = [&](const FVector& Origin, const FQuat& Rotation, const FVector& Extent)
    {
        return GetWorld()->OverlapAnyTestByObjectType(Origin, Rotation, PawnOnly, FCollisionShape::MakeBox(Extent), Query);
    };
    if (!ExitThreshold->IsCollisionEnabled())
    {
        if (Now < NextSecuredCloseCheck) return false;
        if (IsOccupied(ExitThreshold->GetComponentLocation(), ExitThreshold->GetComponentQuat(), ExitThreshold->GetScaledBoxExtent()))
        {
            NextSecuredCloseCheck = Now + ClearanceCheckInterval;
            return false;
        }
        ExitThreshold->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    }
    if (!bSlamPending) return true;
    if (Now < CloseAfter || Now < NextSecuredCloseCheck) return false;

    // If the short dramatic window expires, fall back to the normal
    // pawn-checked closing motion as soon as the sweep can move safely.
    if (Now >= SlamWaitUntil)
    {
        bSlamPending = false;
        if (IsHouseDoorDebugEnabled()) UE_LOG(LogHouseDoor, Log, TEXT("%s slam clearance timed out; using safe close"), *GetName());
        return true;
    }
    constexpr int32 Samples = 24;
    const FVector Extent = DoorCollision->GetScaledBoxExtent();
    const double Radius = FVector::Dist(GetActorLocation(), GetPanelCenter()) + Extent.Size();
    const double Arc = ClosedRotation.AngularDistance(ClosedRotation * OpenOffset.Quaternion());
    const FVector Padded = Extent + FVector(Radius * Arc * MotionAlpha / Samples);
    for (int32 Step = 0; Step <= Samples; ++Step)
    {
        const FTransform Panel = GetPanelTransform(MotionAlpha * (1.f - float(Step) / Samples));
        if (IsOccupied(Panel.GetLocation(), Panel.GetRotation(), Padded))
        {
            NextSecuredCloseCheck = Now + ClearanceCheckInterval;
            return false;
        }
    }
    bSlamPending = false;
    bSlamMoving = true;
    return true;
}

void AHouseDoor::PlaySlam()
{
    if (SlamSound)
        UGameplayStatics::PlaySoundAtLocation(this, SlamSound, GetPanelCenter(), 1.f, 1.f, 0.f, DoorAttenuation);
    else
        UE_LOG(LogHouseDoor, Warning, TEXT("%s missing the exit slam sound."), *GetName());
    if (IsHouseDoorDebugEnabled()) UE_LOG(LogHouseDoor, Log, TEXT("%s slammed and latched"), *GetName());
}

void AHouseDoor::RattleLock()
{
    const double Now = GetWorld()->GetTimeSeconds();
    if (Now < NextRattleAt) return;
    NextRattleAt = Now + RattleCooldown;
    RattleStartedAt = Now;
    SetActorTickEnabled(true);
    if (LockedRattleSound)
    {
        if (auto* Playing = RattleAudio.Get()) Playing->Stop();
        RattleAudio = UGameplayStatics::SpawnSoundAtLocation(this, LockedRattleSound, GetPanelCenter(),
            FRotator::ZeroRotator, 1.f, FMath::FRandRange(.95f, 1.05f), 0.f, DoorAttenuation);
    }
    else
        UE_LOG(LogHouseDoor, Warning, TEXT("%s missing the locked-rattle sound."), *GetName());
    FHouseNoiseSystem::Emit(*this, EHouseNoise::Door, GetPanelCenter(), true);
    if (IsHouseDoorDebugEnabled()) UE_LOG(LogHouseDoor, Log, TEXT("%s locked rattle (silent to demon)"), *GetName());
}
