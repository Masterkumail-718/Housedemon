#include "SavingChild.h"
#include "HouseDemonAwareness.h"
#include "HouseExitState.h"

#include "NavAreas/NavArea_Null.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWave.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GeometryCacheComponent.h"
#include "GeometryCache.h"
#include "UObject/ConstructorHelpers.h"
#include "TimerManager.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/ConfigCacheIni.h"
#include "Modules/ModuleManager.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"


IMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, SavingChild, "SavingChild");

namespace
{
constexpr float WalkSpeed = 345.0f;
constexpr float SprintSpeed = 570.0f;
constexpr float DropThrowSpeed = 350.0f;
constexpr float StandingEyeOffset = 77.0f;
constexpr float CrouchedEyeOffset = 43.0f;
constexpr TCHAR ControlsSection[] = TEXT("SavingChild.Controls");
constexpr TCHAR ToggleSprintKey[] = TEXT("ToggleSprint");
}

AHouseDoor::AHouseDoor()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = false;

    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Hinge")));
    RootComponent->SetMobility(EComponentMobility::Movable);
    DoorMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("DoorMesh"));
    DoorMesh->SetupAttachment(RootComponent);
    DoorMesh->SetMobility(EComponentMobility::Movable);
    DoorMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    DoorCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("DoorCollision"));
    DoorCollision->SetupAttachment(RootComponent);
    DoorCollision->SetCollisionProfileName(TEXT("BlockAllDynamic"));
    DoorCollision->SetGenerateOverlapEvents(false);
    // AI plans across the threshold and negotiates the movable panel at runtime.
    DoorCollision->SetCanEverAffectNavigation(false);

    ExitThreshold = CreateDefaultSubobject<UBoxComponent>(TEXT("SecuredExitThreshold"));
    ExitThreshold->SetupAttachment(RootComponent);
    ExitThreshold->SetAbsolute(true, true, true);
    ExitThreshold->SetCollisionProfileName(TEXT("BlockAllDynamic"));
    ExitThreshold->SetCollisionResponseToAllChannels(ECR_Ignore);
    ExitThreshold->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
    ExitThreshold->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    ExitThreshold->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ExitThreshold->SetGenerateOverlapEvents(false);
    ExitThreshold->CanCharacterStepUpOn = ECB_No;
    ExitThreshold->bDynamicObstacle = true;
    ExitThreshold->SetAreaClassOverride(UNavArea_Null::StaticClass());
    ExitThreshold->SetCanEverAffectNavigation(false);

    DoorAttenuation = CreateDefaultSubobject<USoundAttenuation>(TEXT("DoorSoundAttenuation"));
    DoorAttenuation->Attenuation.bSpatialize = true;
    DoorAttenuation->Attenuation.AttenuationShapeExtents = FVector(120., 0., 0.);
    DoorAttenuation->Attenuation.FalloffDistance = 850.f;
    static ConstructorHelpers::FObjectFinderOptional<USoundWave> Rattle(TEXT("/Game/Audio/SC_LockedDoorRattle"));
    static ConstructorHelpers::FObjectFinderOptional<USoundWave> Slam(TEXT("/Game/Audio/SC_DoorSlam_Placeholder"));
    LockedRattleSound = Rattle.Get();
    if (!LockedRattleSound)
    {
        static ConstructorHelpers::FObjectFinderOptional<USoundWave> RattleFallback(TEXT("/Game/Audio/SC_LockedDoorRattle_Placeholder"));
        LockedRattleSound = RattleFallback.Get();
    }
    SlamSound = Slam.Get();
}

void AHouseDoor::BeginPlay()
{
    Super::BeginPlay();
    ClosedRotation = RootComponent->GetRelativeRotation().Quaternion();
    RestMeshRotation = DoorMesh->GetRelativeRotation().Quaternion();
    DoorCollision->SetCanEverAffectNavigation(false);

    if (const UStaticMesh* Mesh = DoorMesh->GetStaticMesh())
    {
        const FBoxSphereBounds Bounds = Mesh->GetBounds();
        const FTransform MeshTransform = DoorMesh->GetRelativeTransform();
        const FVector Extent = Bounds.BoxExtent * MeshTransform.GetScale3D().GetAbs();
        DoorCollision->SetRelativeLocationAndRotation(
            MeshTransform.TransformPosition(Bounds.Origin), MeshTransform.GetRotation());
        FVector BoxExtent(
            FMath::Max(Extent.X, 2.4), FMath::Max(Extent.Y, 2.4), FMath::Max(Extent.Z, 2.4));
        if (CollisionWidth > 0.0f)
        {
            BoxExtent.X = CollisionWidth * 0.5f;
            BoxExtent.Y = 2.4f;
            DoorCollision->SetRelativeRotation(FRotator(0.0, CollisionYaw, 0.0));
        }
        DoorCollision->SetBoxExtent(BoxExtent);
    }
    else
    {
        DoorCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    if (IsExitDoor() && DoorCollision->IsCollisionEnabled())
    {
        const FTransform Closed = GetPanelTransform(0.f);
        FVector Extent = DoorCollision->GetScaledBoxExtent();
        double& Depth = Extent.X >= Extent.Y ? Extent.Y : Extent.X;
        Depth = FMath::Max(Depth, 14.);
        ExitThreshold->SetBoxExtent(Extent + FVector(4., 4., 12.));
        ExitThreshold->SetWorldLocationAndRotation(Closed.GetLocation(), Closed.GetRotation());
    }
}

void AHouseDoor::Toggle()
{
    SetOpenRequested(!bWantsOpen);
}

void AHouseDoor::ToggleByPlayer()
{
    if (bExitLocked)
    {
        RattleLock();
        return;
    }
    if (bWantsOpen) LastPlayerCloseTime = GetWorld()->GetTimeSeconds();
    Toggle();
    FHouseNoiseSystem::Emit(*this, EHouseNoise::Door, GetPanelCenter());
}

void AHouseDoor::RequestTrickClose()
{
    if (CanTrickClose()) SetOpenRequested(false);
}

void AHouseDoor::RequestOpen()
{
    SetOpenRequested(true);
}

void AHouseDoor::SetOpenRequested(bool bOpen)
{
    if (bExitLocked || bWantsOpen == bOpen) return;
    bWantsOpen = bOpen;
    bOpeningStarted = false;
    SetActorTickEnabled(true);
}

FVector AHouseDoor::GetPanelCenter() const
{
    return DoorCollision->GetComponentLocation();
}

bool AHouseDoor::GetDoorway(FVector& Center, FVector& WidthAxis, double& HalfWidth) const
{
    if (DoorCollision->GetCollisionEnabled() == ECollisionEnabled::NoCollision) return false;
    const FTransform ClosedPanel = GetPanelTransform(0.f);
    const FVector Extent = DoorCollision->GetScaledBoxExtent();
    const bool bWidthAlongX = Extent.X >= Extent.Y;
    Center = ClosedPanel.GetLocation();
    WidthAxis = ClosedPanel.GetUnitAxis(bWidthAlongX ? EAxis::X : EAxis::Y).GetSafeNormal2D();
    HalfWidth = bWidthAlongX ? Extent.X : Extent.Y;
    return !WidthAxis.IsNearlyZero();
}

FTransform AHouseDoor::GetPanelTransform(float Alpha) const
{
    const FQuat Open = ClosedRotation * OpenOffset.Quaternion();
    FTransform Hinge(FQuat::Slerp(ClosedRotation, Open, Alpha), RootComponent->GetRelativeLocation(),
        RootComponent->GetRelativeScale3D());
    if (const USceneComponent* Parent = RootComponent->GetAttachParent())
    {
        Hinge = Hinge * Parent->GetComponentTransform();
    }
    return DoorCollision->GetRelativeTransform() * Hinge;
}

bool AHouseDoor::OpeningSweepTouches(const FVector& Center, float Radius, float HalfHeight) const
{
    if (DoorCollision->GetCollisionEnabled() == ECollisionEnabled::NoCollision) return false;

    const FVector Extent = DoorCollision->GetScaledBoxExtent();
    constexpr int32 Samples = 32;
    const double SwingRadius = FVector::Dist(GetActorLocation(), GetPanelCenter()) + Extent.Size();
    // Pad each sample by the maximum travel between samples.
    const double Padding = SwingRadius * ClosedRotation.AngularDistance(ClosedRotation * OpenOffset.Quaternion()) / Samples;
    const FVector Clearance = FVector(Radius, Radius, HalfHeight) + FVector(Padding);
    for (int32 Index = 0; Index <= Samples; ++Index)
    {
        const FTransform Panel = GetPanelTransform(FMath::Lerp(MotionAlpha, 1.f, float(Index) / Samples));
        const FTransform RigidPanel(Panel.GetRotation(), Panel.GetLocation());
        const FBox Bounds = FBox(-Extent, Extent).TransformBy(RigidPanel);
        if (Bounds.ExpandBy(Clearance).IsInsideOrOn(Center)) return true;
    }
    return false;
}

FString AHouseDoor::GetPrompt() const
{
    return (bWantsOpen ? TEXT("Close ") : TEXT("Open ")) + DoorName;
}

void AHouseDoor::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    const double Now = GetWorld()->GetTimeSeconds();
    if (RattleStartedAt >= 0.)
    {
        const double Age = Now - RattleStartedAt;
        const double Alpha = FMath::Clamp(Age / .4, 0., 1.);
        const double Shake = FMath::DegreesToRadians(1.15) * FMath::Sin(Alpha * 6. * PI) * (1. - Alpha);
        DoorMesh->SetRelativeRotation(RestMeshRotation * FQuat(FVector::UpVector, Shake));
        if (Alpha >= 1.) RattleStartedAt = -1.;
    }
    if (bExitLocked && !PrepareSecuredClose(Now)) return;

    const float Target = bWantsOpen ? 1.0f : 0.0f;
    const FCollisionObjectQueryParams PawnOnly(ECC_Pawn);
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(DoorClearance), false, this);
    // Check small arcs so a slow frame cannot move the panel through a player.
    float Remaining = DeltaSeconds * (bSlamMoving ? 4.f : 1.65f);
    while (Remaining > KINDA_SMALL_NUMBER)
    {
        if (FMath::IsNearlyEqual(MotionAlpha, Target))
        {
            if (bSlamMoving)
            {
                bSlamMoving = false;
                PlaySlam();
            }
            if (RattleStartedAt < 0.) SetActorTickEnabled(false);
            return;
        }
        const float Step = FMath::Min(Remaining, 0.035f);
        const float Next = FMath::FInterpConstantTo(MotionAlpha, Target, Step, 1.0f);
        const FTransform Box = GetPanelTransform(Next);
        if (GetWorld()->OverlapAnyTestByObjectType(Box.GetLocation(), Box.GetRotation(), PawnOnly,
                FCollisionShape::MakeBox(DoorCollision->GetScaledBoxExtent()), Query))
        {
            return;
        }

        const FQuat Open = ClosedRotation * OpenOffset.Quaternion();
        RootComponent->SetRelativeRotation(FQuat::Slerp(ClosedRotation, Open, Next));
        const bool bStartedOpening = !bOpeningStarted && Next > MotionAlpha;
        MotionAlpha = Next;
        if (bStartedOpening)
        {
            bOpeningStarted = true;
            OnOpeningStarted();
            if (!bWantsOpen || IsActorBeingDestroyed()) return;
        }
        Remaining -= Step;
    }
}

AHousePickup::AHousePickup()
{
    ItemFocus = CreateDefaultSubobject<USphereComponent>(TEXT("ItemFocus"));
    SetRootComponent(ItemFocus);
    ItemFocus->InitSphereRadius(13.0f);
    ItemFocus->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    ItemFocus->SetCollisionResponseToAllChannels(ECR_Ignore);
    ItemFocus->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
    ItemFocus->SetGenerateOverlapEvents(false);

    ItemMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ItemMesh"));
    ItemMesh->SetupAttachment(RootComponent);
    ItemMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

    Marker = CreateDefaultSubobject<UPointLightComponent>(TEXT("PickupGlow"));
    Marker->SetupAttachment(RootComponent);
    Marker->SetRelativeLocation(FVector(0, 0, 17));
    Marker->SetIntensityUnits(ELightUnits::Candelas);
    Marker->SetIntensity(4.5f);
    Marker->SetAttenuationRadius(68.0f);
    Marker->SetLightColor(FColor(255, 179, 108));
    Marker->SetCastShadows(false);
}

void AHousePickup::BeginPlay()
{
    Super::BeginPlay();
    ItemOrigin = GetActorTransform();
    bHasOrigin = true;
}

void AHousePickup::OnDroppedBodyHit(UPrimitiveComponent* Body, AActor* OtherActor,
    UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit)
{
    if (bReportedLanding || !OtherComponent || Hit.ImpactNormal.Z < .65f) return;
    const auto Type = OtherComponent->GetCollisionObjectType();
    if (Type != ECC_WorldStatic && Type != ECC_WorldDynamic) return;
    bReportedLanding = true;
    Body->SetNotifyRigidBodyCollision(false);
    FHouseNoiseSystem::Emit(*this, EHouseNoise::Landing, Hit.ImpactPoint);
}

FHouseInventoryItem AHousePickup::ToInventoryItem() const
{
    FHouseInventoryItem Item;
    Item.Name = ItemName;
    Item.Mesh = ItemMesh->GetStaticMesh();
    Item.MeshTransform = ItemMesh->GetRelativeTransform();
    Item.Origin = ItemOrigin;
    Item.bHasOrigin = bHasOrigin;
    Item.bMovableByDemon = bMovableByDemon;
    return Item;
}

void AHousePickup::ApplyInventoryItem(const FHouseInventoryItem& Item)
{
    ItemName = Item.Name;
    ItemMesh->SetStaticMesh(Item.Mesh);
    ItemMesh->SetRelativeTransform(Item.MeshTransform);
    ItemOrigin = Item.Origin;
    bHasOrigin = Item.bHasOrigin;
    bMovableByDemon = Item.bMovableByDemon;
}

bool AHousePickup::CanBeMovedByDemon() const
{
    return bMovableByDemon && bHasOrigin && !bTrickCarried && GetVelocity().SizeSquared() < FMath::Square(10.f);
}

bool AHousePickup::FindTrickPlacement(const FVector& Floor, FVector& OutLocation) const
{
    const FBoxSphereBounds Bounds = ItemMesh->Bounds;
    const FVector Extent = Bounds.BoxExtent.ComponentMax(FVector(1.));
    const FVector Offset = Bounds.Origin - GetActorLocation();
    OutLocation = Floor + FVector(0, 0, Extent.Z - Offset.Z + 2.);
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(DemonItemPlacement), false, this);
    return !GetWorld()->OverlapBlockingTestByChannel(OutLocation + Offset, FQuat::Identity, ECC_PhysicsBody,
        FCollisionShape::MakeBox(Extent), Query);
}

void AHousePickup::BeginTrickCarry()
{
    if (!CanBeMovedByDemon()) return;
    bTrickCarried = true;
    if (auto* Body = Cast<UPrimitiveComponent>(GetRootComponent()))
    {
        bWasSimulating = Body->IsSimulatingPhysics();
        if (bWasSimulating) Body->SetSimulatePhysics(false);
    }
    SetActorHiddenInGame(true);
    SetActorEnableCollision(false);
}

void AHousePickup::EndTrickCarry(const TOptional<FVector>& Destination)
{
    if (!bTrickCarried) return;
    if (Destination.IsSet()) SetActorLocation(Destination.GetValue());
    SetActorHiddenInGame(false);
    SetActorEnableCollision(true);
    if (auto* Body = Cast<UPrimitiveComponent>(GetRootComponent()); Body && bWasSimulating)
    {
        bReportedLanding = true;
        Body->SetNotifyRigidBodyCollision(false);
        Body->SetSimulatePhysics(true);
    }
    bTrickCarried = false;
}

void AHousePickup::StartDroppedPhysics(const FHouseInventoryItem& Item, const FTransform& BodyTransform,
    const FVector& HalfExtent, const FVector& LaunchVelocity)
{
    ApplyInventoryItem(Item);
    ItemFocus->SetSphereRadius(FMath::Max(13.0, HalfExtent.GetMax()));

    // Placed pickups stay fixed. A dropped pickup gets a box body independent of its render mesh.
    UBoxComponent* Body = NewObject<UBoxComponent>(this, TEXT("DroppedBody"));
    AddInstanceComponent(Body);
    Body->InitBoxExtent(HalfExtent);
    Body->SetCollisionObjectType(ECC_PhysicsBody);
    Body->SetCollisionResponseToAllChannels(ECR_Ignore);
    Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
    Body->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Block);
    Body->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
    Body->SetCollisionResponseToChannel(DemonPickupCollisionChannel, ECR_Block);
    Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    Body->SetGenerateOverlapEvents(false);
    Body->BodyInstance.bUseCCD = true;
    Body->OnComponentHit.AddDynamic(this, &AHousePickup::OnDroppedBodyHit);
    Body->SetNotifyRigidBodyCollision(true);
    Body->SetWorldTransform(BodyTransform);
    Body->RegisterComponent();
    SetRootComponent(Body);
    ItemFocus->AttachToComponent(Body, FAttachmentTransformRules::KeepWorldTransform);
    Body->SetSimulatePhysics(true);
    Body->SetPhysicsLinearVelocity(LaunchVelocity);
}

ASavingChildCharacter::ASavingChildCharacter()
{
    PrimaryActorTick.bCanEverTick = true;
    static ConstructorHelpers::FObjectFinder<UGeometryCache> Scream(TEXT("/Game/HouseDemon_PanelMoves/ZombieScream.ZombieScream"));
    ScreamClip = Scream.Object;
    GetCapsuleComponent()->InitCapsuleSize(26, 89);
    bUseControllerRotationYaw = true;
    UCharacterMovementComponent* Movement = GetCharacterMovement();
    Movement->MaxWalkSpeed = WalkSpeed;
    Movement->MaxWalkSpeedCrouched = 175.0f;
    Movement->SetCrouchedHalfHeight(53.0f);
    Movement->GetNavAgentPropertiesRef().bCanCrouch = true;

    Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Eyes"));
    Camera->SetupAttachment(GetCapsuleComponent());
    Camera->SetRelativeLocation(FVector(0, 0, StandingEyeOffset));
    Camera->bUsePawnControlRotation = true;
    Camera->SetFieldOfView(90);

    Inventory.SetNum(InventoryCapacity);
    HeldItem = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HeldItem"));
    HeldItem->SetupAttachment(Camera);
    HeldItem->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    HeldItem->SetGenerateOverlapEvents(false);
    HeldItem->SetOnlyOwnerSee(true);
    HeldItem->SetCastShadow(false);
    HeldItem->SetLightingChannels(true, true, false);
    HeldItem->SetVisibility(false);

    HeldItemLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("HeldItemLight"));
    HeldItemLight->SetupAttachment(Camera);
    HeldItemLight->SetRelativeLocation(FVector(10, -7, 1));
    HeldItemLight->SetLightingChannels(false, true, false);
    HeldItemLight->SetIntensityUnits(ELightUnits::Candelas);
    HeldItemLight->SetIntensity(0.3f);
    HeldItemLight->SetAttenuationRadius(32.0f);
    HeldItemLight->SetCastShadows(false);
    HeldItemLight->SetVisibility(false);

    Flashlight = CreateDefaultSubobject<USpotLightComponent>(TEXT("Flashlight"));
    Flashlight->SetupAttachment(Camera);
    Flashlight->SetRelativeLocation(FVector(12, 8, -6));
    Flashlight->SetIntensityUnits(ELightUnits::Candelas);
    Flashlight->SetIntensity(2500);
    Flashlight->SetAttenuationRadius(1900);
    Flashlight->SetInnerConeAngle(15);
    Flashlight->SetOuterConeAngle(30);
    Flashlight->SetLightColor(FColor(236, 241, 255));
    Flashlight->SetVisibility(false);
}

void ASavingChildCharacter::BeginPlay()
{
    Super::BeginPlay();
    int32 Level = 0;
    GConfig->GetInt(TEXT("SavingChild.Graphics"), TEXT("Torch intensity"), Level, GGameUserSettingsIni);
    SetTorchIntensity(Level);
}

void ASavingChildCharacter::SetTorchIntensity(int32 Level)
{
    constexpr float Candelas[] = {2500.f, 15000.f, 75000.f, 300000.f};
    constexpr float RangeCm[] = {1900.f, 4000.f, 8000.f, 14000.f};
    Level = FMath::Clamp(Level, 0, TorchIntensityLevels - 1);
    Flashlight->SetIntensity(Candelas[Level]);
    Flashlight->SetAttenuationRadius(RangeCm[Level]);
}

void ASavingChildCharacter::SetupPlayerInputComponent(UInputComponent* Input)
{
    Super::SetupPlayerInputComponent(Input);
    Input->BindAxis("MoveForward", this, &ASavingChildCharacter::MoveForward);
    Input->BindAxis("MoveRight", this, &ASavingChildCharacter::MoveRight);
    Input->BindAxis("Turn", this, &APawn::AddControllerYawInput);
    Input->BindAxis("LookUp", this, &APawn::AddControllerPitchInput);
    Input->BindAction("Interact", IE_Pressed, this, &ASavingChildCharacter::Interact);
    Input->BindAction("DropItem", IE_Pressed, this, &ASavingChildCharacter::DropSelectedItem);
    for (int32 Slot = 0; Slot < InventoryCapacity; ++Slot)
    {
        const FName Action(*FString::Printf(TEXT("InventorySlot%d"), Slot + 1));
        FInputActionBinding Binding(Action, IE_Pressed);
        Binding.ActionDelegate.GetDelegateForManualSet().BindUObject(
            this, &ASavingChildCharacter::SelectInventorySlot, Slot);
        Input->AddActionBinding(MoveTemp(Binding));
    }
    Input->BindAction("Flashlight", IE_Pressed, this, &ASavingChildCharacter::ToggleFlashlight);
    Input->BindAction("Crouch", IE_Pressed, this, &ASavingChildCharacter::ToggleCrouch);
    Input->BindAction("Prone", IE_Pressed, this, &ASavingChildCharacter::ToggleProne);
    Input->BindAction("Jump", IE_Pressed, this, &ASavingChildCharacter::TryJump);
    Input->BindAction("Jump", IE_Released, this, &ACharacter::StopJumping);
    Input->BindAction("Sprint", IE_Pressed, this, &ASavingChildCharacter::SprintPressed);
}

void ASavingChildCharacter::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);

    UCharacterMovementComponent* Movement = GetCharacterMovement();
    if (CaptureVisual)
    {
        const float Elapsed = GetWorld()->GetTimeSeconds() - CaptureBegan;
        const float Lift = FMath::SmoothStep(0.f, .20f, Elapsed);
        Camera->ClearAdditiveOffset();
        Camera->AddAdditiveOffset(FTransform(FRotator(6.f * Lift, 0.f, -3.f * Lift), FVector(0,0,5.f * Lift)), 0.f);
        CaptureVisual->TickAtThisTime(FMath::Min(CaptureClipStart + Elapsed, CaptureClipEnd), true, false, false);
    }
    UpdateProne();
    Movement->MaxWalkSpeedCrouched = bIsProne ? 90.f : 175.f;
    const ASavingChildPlayerController* Player = Cast<ASavingChildPlayerController>(GetController());
    const bool bWantsSprint = Player && (Player->UsesToggleSprint() ? bSprintToggled :
        Player->IsInputKeyDown(EKeys::LeftShift) || Player->IsInputKeyDown(EKeys::RightShift));
    Movement->MaxWalkSpeed = bWantsSprint && !bIsCrouched && !Movement->bWantsToCrouch
        ? SprintSpeed : WalkSpeed;

    FVector EyeOffset = Camera->GetRelativeLocation();
    EyeOffset.Z = FMath::FInterpTo(EyeOffset.Z,
        bIsProne ? 13.f : bIsCrouched ? CrouchedEyeOffset : StandingEyeOffset, DeltaSeconds, 18.0f);
    Camera->SetRelativeLocation(EyeOffset);
    UpdateHeldItem(DeltaSeconds);
    UpdateFootsteps(DeltaSeconds);
}

void ASavingChildCharacter::UpdateFootsteps(float DeltaSeconds)
{
    const double Speed = GetVelocity().Size2D();
    if (IsCaptureProtected() || !GetCharacterMovement()->IsMovingOnGround() || Speed < 25.)
    {
        FootstepDistance = 0.f;
        return;
    }
    const EHouseNoise Kind = bIsProne ? EHouseNoise::Prone : bIsCrouched ? EHouseNoise::Crouch :
        Speed > WalkSpeed + 25.f ? EHouseNoise::Sprint : EHouseNoise::Walk;
    const float Stride = bIsProne ? 35.f : bIsCrouched ? 50.f : Kind == EHouseNoise::Sprint ? 105.f : 75.f;
    FootstepDistance += float(Speed * DeltaSeconds);
    if (FootstepDistance >= Stride)
    {
        FootstepDistance = FMath::Fmod(FootstepDistance, Stride);
        FHouseNoiseSystem::Emit(*this, Kind, GetNavAgentLocation());
    }
}

void ASavingChildCharacter::ToggleCrouch()
{
    if (bWantsProne || bIsProne)
    {
        bWantsProne = false;
        return;
    }
    if (GetCharacterMovement()->bWantsToCrouch)
    {
        UnCrouch();
        return;
    }

    bSprintToggled = false;
    Crouch();
}

void ASavingChildCharacter::TryJump()
{
    if (!bWantsProne && !bIsProne && !GetCharacterMovement()->bWantsToCrouch)
        Jump();
}

void ASavingChildCharacter::ToggleProne()
{
    if (!GetCharacterMovement()->IsMovingOnGround()) return;
    bWantsProne = !bWantsProne;
    bSprintToggled = false;
    Crouch();
}

void ASavingChildCharacter::UpdateProne()
{
    if (!bIsCrouched || bWantsProne == bIsProne) return;
    auto* Capsule = GetCapsuleComponent();
    const float HalfHeight = bWantsProne ? 27.f : 53.f;
    const float DeltaZ = (HalfHeight - Capsule->GetUnscaledCapsuleHalfHeight()) * Capsule->GetShapeScale();
    const FVector Offset(0, 0, DeltaZ);
    const FVector Location = GetActorLocation() + Offset;
    const FCollisionShape Shape = FCollisionShape::MakeCapsule(Capsule->GetScaledCapsuleRadius(),
        HalfHeight * Capsule->GetShapeScale() - .1f);
    if (DeltaZ > 0 && GetWorld()->OverlapBlockingTestByProfile(Location, FQuat::Identity,
        Capsule->GetCollisionProfileName(), Shape, FCollisionQueryParams(SCENE_QUERY_STAT(ProneClearance), false, this)))
        return;

    Capsule->SetCapsuleHalfHeight(HalfHeight, false);
    Capsule->MoveComponent(Offset, GetActorQuat(), false, nullptr, MOVECOMP_NoFlags, ETeleportType::TeleportPhysics);
    GetCharacterMovement()->bForceNextFloorCheck = true;
    Camera->AddRelativeLocation(-Offset);
    bIsProne = bWantsProne;
}

FVector ASavingChildCharacter::GetEyesLocation() const
{
    return Camera->GetComponentLocation();
}

bool ASavingChildCharacter::IsCaptureProtected() const
{
    return bBeingCaptured || GetWorld()->GetTimeSeconds() < ProtectedUntil;
}

bool ASavingChildCharacter::BeginCapture(UGeometryCacheComponent* DemonMesh, const TArray<FVector>& Destinations)
{
    auto* PC = Cast<APlayerController>(GetController());
    if (IsCaptureProtected() || !PC || !PC->PlayerCameraManager || !DemonMesh->GetGeometryCache() || Destinations.IsEmpty())
        return false;

    bBeingCaptured = true;
    ReturnSelectedItemToOrigin();
    bSprintToggled = false;
    StopJumping();
    GetCharacterMovement()->DisableMovement();
    DisableInput(PC);
    const bool bRestoreFlashlight = Flashlight->IsVisible();
    Flashlight->SetVisibility(false);

    auto* Face = NewObject<UGeometryCacheComponent>(this);
    Face->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Face->SetCanEverAffectNavigation(false);
    Face->SetupAttachment(Camera);
    Face->SetRelativeTransform(FTransform(FRotator(0, 90, 0), FVector(99, -4, -131), DemonMesh->GetRelativeScale3D()));
    Face->SetGeometryCache(ScreamClip ? ScreamClip.Get() : DemonMesh->GetGeometryCache());
    constexpr float CaptureStart = 33.f / 30.f; // Source frame 1 starts at time zero.
    const float Start = ScreamClip ? CaptureStart : 0.f;
    CaptureClipStart = Start;
    CaptureBegan = GetWorld()->GetTimeSeconds();
    Face->SetManualTick(true);
    Face->RegisterComponent();
    Face->SetLooping(false);
    CaptureClipEnd = FMath::Max(Start, Face->GetDuration() - (ScreamClip ? 1.f : 0.f));
    Face->TickAtThisTime(Start, true, false, false);
    CaptureVisual = Face;
    const TWeakObjectPtr<UPrimitiveComponent> WorldDemon(DemonMesh);
    PC->HiddenPrimitiveComponents.AddUnique(WorldDemon);
    auto* Light = NewObject<UPointLightComponent>(this);
    Light->SetupAttachment(Camera);
    Light->SetRelativeLocation(FVector(10, 0, 12));
    Light->SetIntensity(650.f);
    Light->SetAttenuationRadius(135.f);
    Light->SetLightColor(FLinearColor(1.f, .55f, .36f));
    Light->SetCastShadows(false);
    Light->RegisterComponent();

    FTimerHandle Hold;
    GetWorldTimerManager().SetTimer(Hold, FTimerDelegate::CreateWeakLambda(this, [this, PC, Face, Light, Destinations, bRestoreFlashlight, WorldDemon]
    {
        if (IsValid(PC) && IsValid(PC->PlayerCameraManager))
            PC->PlayerCameraManager->StartCameraFade(0.f, 1.f, .38f, FLinearColor::Black, false, true);
        FTimerHandle Blackout;
        GetWorldTimerManager().SetTimer(Blackout, FTimerDelegate::CreateWeakLambda(this, [this, PC, Face, Light, Destinations, bRestoreFlashlight, WorldDemon]
        {
            CaptureVisual = nullptr;
            Camera->ClearAdditiveOffset();
            if (IsValid(PC)) PC->HiddenPrimitiveComponents.Remove(WorldDemon);
            Face->DestroyComponent();
            Light->DestroyComponent();
            const float Height = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
            for (const FVector& Floor : Destinations)
            {
                FHitResult Hit;
                const FCollisionQueryParams Query(SCENE_QUERY_STAT(CaptureFloor), true, this);
                if (GetWorld()->LineTraceSingleByChannel(Hit, Floor + FVector(0,0,30), Floor - FVector(0,0,45),
                    ECC_WorldStatic, Query) && Hit.ImpactNormal.Z > .7f &&
                    TeleportTo(Hit.ImpactPoint + FVector(0,0,Height + 3.f), GetActorRotation(), false, false))
                    break;
            }
            Flashlight->SetVisibility(bRestoreFlashlight);
            if (IsValid(PC) && IsValid(PC->PlayerCameraManager))
                PC->PlayerCameraManager->StartCameraFade(1.f, 0.f, .65f, FLinearColor::Black);
            GetCharacterMovement()->SetMovementMode(MOVE_Walking);
            FTimerHandle Recovery;
            GetWorldTimerManager().SetTimer(Recovery, FTimerDelegate::CreateWeakLambda(this, [this, PC]
            {
                if (IsValid(PC)) EnableInput(PC);
                ProtectedUntil = GetWorld()->GetTimeSeconds() + 3.;
                bBeingCaptured = false;
            }), .65f, false);
        }), .44f, false);
    }), FMath::Max(.01f, CaptureClipEnd - Start - .38f), false);
    return true;
}

void ASavingChildCharacter::SprintPressed()
{
    const ASavingChildPlayerController* Player = Cast<ASavingChildPlayerController>(GetController());
    if (Player && Player->UsesToggleSprint() && !bIsCrouched && !GetCharacterMovement()->bWantsToCrouch)
    {
        bSprintToggled = !bSprintToggled;
    }
}

void ASavingChildCharacter::OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
    Super::OnStartCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
    Camera->AddRelativeLocation(FVector(0, 0, HalfHeightAdjust));
}

void ASavingChildCharacter::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
    Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);
    Camera->AddRelativeLocation(FVector(0, 0, -HalfHeightAdjust));
}

void ASavingChildCharacter::MoveForward(float Value)
{
    AddMovementInput(GetActorForwardVector(), Value);
}

void ASavingChildCharacter::MoveRight(float Value)
{
    AddMovementInput(GetActorRightVector(), Value);
}

AActor* ASavingChildCharacter::TraceFocus() const
{
    FHitResult Hit;
    const FVector Start = Camera->GetComponentLocation();
    const FVector End = Start + Camera->GetForwardVector() * 255.0f;
    GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility,
        FCollisionQueryParams(SCENE_QUERY_STAT(Interaction), false, this));
    return Hit.GetActor();
}

void ASavingChildCharacter::Interact()
{
    AActor* Focus = TraceFocus();
    if (AHouseDoor* Door = Cast<AHouseDoor>(Focus))
    {
        Door->ToggleByPlayer();
        return;
    }

    AHousePickup* Pickup = Cast<AHousePickup>(Focus);
    if (!IsValid(Pickup))
    {
        return;
    }
    const int32 FreeSlot = Inventory.IndexOfByPredicate(
        [](const FHouseInventoryItem& Item) { return !Item.IsOccupied(); });
    if (FreeSlot == INDEX_NONE)
    {
        ShowNotice(TEXT("Inventory full"));
        return;
    }

    FHouseInventoryItem Item = Pickup->ToInventoryItem();
    if (Pickup->Destroy())
    {
        ShowNotice(TEXT("Picked up ") + Item.Name);
        if (!Inventory[SelectedSlot].IsOccupied())
        {
            SelectInventorySlot(FreeSlot);
        }
        Inventory[FreeSlot] = MoveTemp(Item);
    }
}

bool ASavingChildCharacter::HasFreeInventorySlot() const
{
    return Inventory.ContainsByPredicate([](const FHouseInventoryItem& Item) { return !Item.IsOccupied(); });
}

void ASavingChildCharacter::SelectInventorySlot(int32 Slot)
{
    SelectedSlot = Slot;
}

void ASavingChildCharacter::ReturnSelectedItemToOrigin()
{
    FHouseInventoryItem& Item = Inventory[SelectedSlot];
    if (!Item.IsOccupied() || !Item.bHasOrigin) return;
    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    if (auto* Restored = GetWorld()->SpawnActor<AHousePickup>(AHousePickup::StaticClass(), Item.Origin, Params))
    {
        Restored->ApplyInventoryItem(Item);
        Item = FHouseInventoryItem();
    }
}

void ASavingChildCharacter::DropSelectedItem()
{
    FHouseInventoryItem& Item = Inventory[SelectedSlot];
    if (!Item.IsOccupied())
    {
        return;
    }

    const FBoxSphereBounds Bounds = Item.Mesh ? Item.Mesh->GetBounds()
        : FBoxSphereBounds(FVector::ZeroVector, FVector(4.0), 7.0);
    const FVector HalfExtent = (Bounds.BoxExtent * Item.MeshTransform.GetScale3D().GetAbs())
        .ComponentMax(FVector(1.5));
    const FQuat BodyRotation = Item.MeshTransform.GetRotation();
    const FVector Start = Camera->GetComponentLocation();
    const FVector AimDirection = Camera->GetForwardVector();
    FVector Center = Start + AimDirection * 72.0;
    FHitResult Hit;
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(DropClearance), false, this);
    const FCollisionShape Shape = FCollisionShape::MakeBox(HalfExtent);
    if (GetWorld()->SweepSingleByChannel(Hit, Start, Center, BodyRotation, ECC_PhysicsBody,
            Shape, Query))
    {
        if (Hit.bStartPenetrating || Hit.Distance < 20.0)
        {
            ShowNotice(TEXT("No room to drop"));
            return;
        }
        Center = Hit.Location + Hit.Normal * 0.75;
    }
    if (GetWorld()->OverlapBlockingTestByChannel(Center, BodyRotation, ECC_PhysicsBody, Shape, Query))
    {
        ShowNotice(TEXT("No room to drop"));
        return;
    }

    FActorSpawnParameters SpawnParams;
    SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    const FVector PickupOrigin = Center - Item.MeshTransform.TransformPosition(Bounds.Origin);
    AHousePickup* Dropped = GetWorld()->SpawnActor<AHousePickup>(
        PickupOrigin, FRotator::ZeroRotator, SpawnParams);
    if (!Dropped)
    {
        return;
    }

    Dropped->StartDroppedPhysics(Item, FTransform(BodyRotation, Center), HalfExtent,
        AimDirection * DropThrowSpeed);
    ShowNotice(TEXT("Dropped ") + Item.Name);
    Item = FHouseInventoryItem();
    if (DisplayedSlot == SelectedSlot)
    {
        HeldItem->SetVisibility(false);
        HeldItemLight->SetVisibility(false);
        HeldItem->SetStaticMesh(nullptr);
        DisplayedSlot = INDEX_NONE;
        HeldItemAlpha = 0.0f;
    }
}

void ASavingChildCharacter::UpdateHeldItem(float DeltaSeconds)
{
    const FHouseInventoryItem& Selected = Inventory[SelectedSlot];
    const int32 DesiredSlot = Selected.Mesh ? SelectedSlot : INDEX_NONE;
    if (DesiredSlot != DisplayedSlot)
    {
        HeldItemAlpha = FMath::Max(0.0f, HeldItemAlpha - DeltaSeconds / 0.14f);
        if (HeldItemAlpha == 0.0f)
        {
            DisplayedSlot = DesiredSlot;
            HeldItem->SetStaticMesh(Selected.Mesh);
        }
    }
    else if (DisplayedSlot != INDEX_NONE)
    {
        HeldItemAlpha = FMath::Min(1.0f, HeldItemAlpha + DeltaSeconds / 0.18f);
    }

    const UStaticMesh* DisplayMesh = HeldItem->GetStaticMesh();
    const bool bShowHeldItem = DisplayMesh && HeldItemAlpha > 0.0f;
    HeldItem->SetVisibility(bShowHeldItem);
    HeldItemLight->SetVisibility(bShowHeldItem);
    if (!DisplayMesh)
    {
        return;
    }

    const FBoxSphereBounds Bounds = DisplayMesh->GetBounds();
    const double LongestSide = FMath::Max(1.0, Bounds.BoxExtent.GetMax() * 2.0);
    const double Scale = 7.8 / LongestSide;
    const FRotator Rotation(16.0, -18.0, -9.0);
    int32 Width = 0;
    int32 Height = 0;
    if (const APlayerController* PlayerController = Cast<APlayerController>(GetController()))
    {
        PlayerController->GetViewportSize(Width, Height);
    }
    const double HalfViewHeight = Width > 0 && Height > 0 ? 20.0 * Height / Width : 11.25;
    const double HeightOffset = FMath::InterpEaseInOut(
        -HalfViewHeight - 7.0, -HalfViewHeight * 0.62, static_cast<double>(HeldItemAlpha), 2.0);
    const FVector Position = FVector(20.0, -14.0, HeightOffset)
        - Rotation.RotateVector(Bounds.Origin * Scale);
    HeldItem->SetRelativeTransform(FTransform(Rotation, Position, FVector(Scale)));
}

void ASavingChildCharacter::ToggleFlashlight()
{
    Flashlight->SetVisibility(!Flashlight->IsVisible());
}

bool ASavingChildCharacter::IsFlashlightOn() const
{
    return Flashlight->IsVisible();
}

void ASavingChildCharacter::ShowNotice(const FString& Message)
{
    Notice = Message;
    NoticeUntil = GetWorld()->GetTimeSeconds() + 2.5;
}

FString ASavingChildCharacter::GetNotice() const
{
    return GetWorld()->GetTimeSeconds() < NoticeUntil ? Notice : FString();
}

void ASavingChildHUD::DrawHUD()
{
    Super::DrawHUD();

    const ASavingChildCharacter* Player = Cast<ASavingChildCharacter>(GetOwningPawn());
    if (!Canvas || !Player || !GEngine || Player->IsBeingCaptured() || GetOwningPlayerController()->IsPaused())
    {
        return;
    }

    UFont* Font = GEngine->GetSmallFont();
    const float Scale = FMath::Clamp(Canvas->ClipX / 1280.0f, 0.72f, 2.0f);
    const float MidX = Canvas->ClipX * 0.5f;
    const float MidY = Canvas->ClipY * 0.5f;
    const FLinearColor Text(0.93, 0.92, 0.86);
    const FLinearColor Gold(0.92, 0.73, 0.44);
    const FLinearColor Panel(0.02, 0.023, 0.028, 0.88);
    const auto DrawCentered = [&](const FString& Label, float X, float Y, float Size, FLinearColor Color)
    {
        float Width, Height;
        GetTextSize(Label, Width, Height, Font, Size * Scale);
        DrawRect(Panel, X - Width / 2 - 6 * Scale, Y - 2 * Scale, Width + 12 * Scale, Height + 4 * Scale);
        DrawText(Label, Color, X - Width / 2, Y, Font, Size * Scale);
    };

    DrawRect(Text, MidX - 1.5f * Scale, MidY - 1.5f * Scale, 3 * Scale, 3 * Scale);

    AActor* Focus = Player->TraceFocus();
    if (const AHouseDoor* Door = Cast<AHouseDoor>(Focus))
    {
        if (!Door->IsExitLocked())
            DrawCentered(TEXT("[E] ") + Door->GetPrompt(), MidX, MidY + 18 * Scale, 1.15f, Text);
    }
    else if (const AHousePickup* Pickup = Cast<AHousePickup>(Focus))
    {
        const FString Prompt = !Player->HasFreeInventorySlot()
            ? TEXT("Inventory full") : TEXT("[E] Pick up ") + Pickup->GetItemName();
        DrawCentered(Prompt, MidX, MidY + 18 * Scale, 1.15f, Text);
    }

    const TArray<FHouseInventoryItem>& Items = Player->GetInventory();
    const float BarY = Canvas->ClipY - 57 * Scale;
    const float SlotWidth = 118 * Scale;
    const float SlotGap = 5 * Scale;
    const float FullWidth = ASavingChildCharacter::InventoryCapacity * (SlotWidth + SlotGap) - SlotGap;
    const FString Notice = Player->GetNotice();
    if (!Notice.IsEmpty())
    {
        DrawCentered(Notice, MidX, BarY - 31 * Scale, 1.1f, Gold);
    }
    for (int32 Index = 0; Index < ASavingChildCharacter::InventoryCapacity; ++Index)
    {
        const float X = MidX - FullWidth / 2 + Index * (SlotWidth + SlotGap);
        const bool bFilled = Items[Index].IsOccupied();
        const bool bSelected = Index == Player->GetSelectedSlot();
        DrawRect(bSelected ? FLinearColor(0.13, 0.10, 0.07, 0.95) : Panel, X, BarY, SlotWidth, 35 * Scale);
        DrawRect(bSelected ? Gold : FLinearColor(0.28, 0.29, 0.30),
            X, BarY, SlotWidth, (bSelected ? 2.0f : 1.0f) * Scale);
        DrawText(FString::FromInt(Index + 1), bSelected ? Gold : Text,
            X + 7 * Scale, BarY + 9 * Scale, Font, Scale);
        DrawText(bFilled ? Items[Index].Name : TEXT("Empty"),
            bFilled ? Text : FLinearColor(0.47, 0.48, 0.50),
            X + 21 * Scale, BarY + 9 * Scale, Font, Scale);
    }

    DrawText(TEXT("WASD Move    Shift Sprint    Space Jump    C Crouch    Z Prone    E Interact    1–5 Select    Q Drop    P Pause"),
        Text, 22 * Scale, 24 * Scale, Font, Scale);
    DrawCentered(Player->IsFlashlightOn() ? TEXT("[F] Flashlight on") : TEXT("[F] Flashlight off"),
        Canvas->ClipX - 83 * Scale, 24 * Scale, 1.0f, Text);
}

void ASavingChildPlayerController::BeginPlay()
{
    Super::BeginPlay();
    GConfig->GetBool(ControlsSection, ToggleSprintKey, bToggleSprint, GGameUserSettingsIni);
    if (IsLocalController()) LoadGraphics();
}

void ASavingChildPlayerController::SetupInputComponent()
{
    Super::SetupInputComponent();
    InputComponent->BindAction("PauseMenu", IE_Pressed, this,
        &ASavingChildPlayerController::TogglePauseMenu).bExecuteWhenPaused = true;
}

void ASavingChildPlayerController::TogglePauseMenu()
{
    if (const auto* PlayerPawn = Cast<ASavingChildCharacter>(GetPawn()); PlayerPawn && PlayerPawn->IsBeingCaptured())
        return;
    if (PauseMenu.IsValid())
    {
        if (SetPause(false))
        {
            RemovePauseMenu();
            SetShowMouseCursor(false);
            SetInputMode(FInputModeGameOnly());
        }
        return;
    }

    UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
    if (!Viewport || !IsLocalController() || !SetPause(true))
    {
        return;
    }

    const FSlateBrush* Background = FCoreStyle::Get().GetBrush("WhiteBrush");
    const auto Title = [](const FText& Text)
    {
        return SNew(STextBlock)
            .Text(Text)
            .Font(FCoreStyle::GetDefaultFontStyle("Bold", 26))
            .ColorAndOpacity(FLinearColor(0.92f, 0.73f, 0.44f));
    };
    const auto Button = [this](const FText& Text, FReply (ASavingChildPlayerController::*OnClick)())
    {
        return SNew(SButton)
            .ContentPadding(FMargin(14, 9))
            .Text(Text)
            .OnClicked(FOnClicked::CreateUObject(this, OnClick));
    };

    ResumeButton = Button(NSLOCTEXT("SavingChild", "Resume", "Resume"),
        &ASavingChildPlayerController::ResumeFromMenu);
    SprintModeButton = SNew(SButton)
        .ContentPadding(FMargin(14, 9))
        .Text_UObject(this, &ASavingChildPlayerController::GetSprintModeLabel)
        .OnClicked(FOnClicked::CreateUObject(this, &ASavingChildPlayerController::ChangeSprintMode));

    const TPair<FText, FText> Controls[] = {
        {NSLOCTEXT("SavingChild", "Move", "Move"), FText::FromString(TEXT("W / A / S / D"))},
        {NSLOCTEXT("SavingChild", "Look", "Look"), NSLOCTEXT("SavingChild", "Mouse", "Mouse")},
        {NSLOCTEXT("SavingChild", "Sprint", "Sprint"), FText::FromString(TEXT("Shift"))},
        {NSLOCTEXT("SavingChild", "Crouch", "Crouch / stand"), FText::FromString(TEXT("C"))},
        {FText::FromString(TEXT("Jump")), FText::FromString(TEXT("Space"))},
        {FText::FromString(TEXT("Prone / crouch")), FText::FromString(TEXT("Z"))},
        {NSLOCTEXT("SavingChild", "Interact", "Interact"), FText::FromString(TEXT("E"))},
        {NSLOCTEXT("SavingChild", "SelectSlot", "Select inventory slot"), FText::FromString(TEXT("1–5"))},
        {NSLOCTEXT("SavingChild", "DropItem", "Drop selected item"), FText::FromString(TEXT("Q"))},
        {NSLOCTEXT("SavingChild", "Flashlight", "Flashlight"), FText::FromString(TEXT("F"))},
        {NSLOCTEXT("SavingChild", "Pause", "Pause"), NSLOCTEXT("SavingChild", "PauseKeys", "P / Esc in Standalone")}
    };
    const TSharedRef<SVerticalBox> Mappings = SNew(SVerticalBox);
    for (const TPair<FText, FText>& Control : Controls)
    {
        Mappings->AddSlot().AutoHeight().Padding(0, 4)
        [
            SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1)
            [
                SNew(STextBlock).Text(Control.Key)
            ]
            + SHorizontalBox::Slot().AutoWidth()
            [
                SNew(STextBlock).Text(Control.Value)
            ]
        ];
    }

    MenuPages = SNew(SWidgetSwitcher)
        + SWidgetSwitcher::Slot()
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 24)
            [
                Title(NSLOCTEXT("SavingChild", "Paused", "Paused"))
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                ResumeButton.ToSharedRef()
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
            [
                Button(NSLOCTEXT("SavingChild", "Settings", "Settings"),
                    &ASavingChildPlayerController::OpenSettings)
            ]
            + SVerticalBox::Slot().AutoHeight()
            [
                Button(NSLOCTEXT("SavingChild", "Quit", "Quit Game"),
                    &ASavingChildPlayerController::QuitFromMenu)
            ]
        ]
        + SWidgetSwitcher::Slot()
        [
            SNew(SScrollBox)
            + SScrollBox::Slot()
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 14)
                [
                    Title(NSLOCTEXT("SavingChild", "Controls", "Controls"))
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Mappings
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 16, 0, 8)
                [
                    SprintModeButton.ToSharedRef()
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)
                [
                    Button(FText::FromString(TEXT("Graphics")), &ASavingChildPlayerController::OpenGraphics)
                ]
                + SVerticalBox::Slot().AutoHeight()
                [
                    Button(NSLOCTEXT("SavingChild", "Back", "Back"),
                        &ASavingChildPlayerController::CloseSettings)
                ]
            ]
        ]
        + SWidgetSwitcher::Slot()[BuildGraphicsPage()];

    PauseMenu = SNew(SOverlay)
        + SOverlay::Slot()
        [
            SNew(SBorder)
            .BorderImage(Background)
            .BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.65f))
        ]
        + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
        [
            SNew(SBox).WidthOverride_Lambda([this]() -> FOptionalSize
            {
                return MenuPages->GetActiveWidgetIndex() == 2 ? 720.f : 380.f;
            }).MaxDesiredHeight(650.f)
            [
                SNew(SBorder)
                .BorderImage(Background)
                .BorderBackgroundColor(FLinearColor(0.025f, 0.023f, 0.022f))
                .Padding(FMargin(28.0f))
                [
                    MenuPages.ToSharedRef()
                ]
            ]
        ];

    Viewport->AddViewportWidgetContent(PauseMenu.ToSharedRef(), 20);
    SetShowMouseCursor(true);
    FocusMenu(ResumeButton);
}

void ASavingChildPlayerController::FocusMenu(const TSharedPtr<SWidget>& Widget)
{
    FInputModeGameAndUI MenuInput;
    MenuInput.SetWidgetToFocus(Widget);
    MenuInput.SetHideCursorDuringCapture(false);
    SetInputMode(MenuInput);
}

void ASavingChildPlayerController::RemovePauseMenu()
{
    if (PauseMenu.IsValid())
    {
        if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
        {
            Viewport->RemoveViewportWidgetContent(PauseMenu.ToSharedRef());
        }
        PauseMenu.Reset();
        MenuPages.Reset();
        ResumeButton.Reset();
        SprintModeButton.Reset();
    }
}

FReply ASavingChildPlayerController::OpenSettings()
{
    MenuPages->SetActiveWidgetIndex(1);
    FocusMenu(SprintModeButton);
    return FReply::Handled();
}

FReply ASavingChildPlayerController::CloseSettings()
{
    MenuPages->SetActiveWidgetIndex(0);
    FocusMenu(ResumeButton);
    return FReply::Handled();
}

FReply ASavingChildPlayerController::ChangeSprintMode()
{
    bToggleSprint = !bToggleSprint;
    if (ASavingChildCharacter* ControlledCharacter = Cast<ASavingChildCharacter>(GetPawn()))
    {
        ControlledCharacter->ResetToggleSprint();
    }
    GConfig->SetBool(ControlsSection, ToggleSprintKey, bToggleSprint, GGameUserSettingsIni);
    GConfig->Flush(false, GGameUserSettingsIni);
    return FReply::Handled();
}

FText ASavingChildPlayerController::GetSprintModeLabel() const
{
    return bToggleSprint
        ? NSLOCTEXT("SavingChild", "SprintToggle", "Sprint mode   •   Toggle")
        : NSLOCTEXT("SavingChild", "SprintHold", "Sprint mode   •   Hold");
}

FReply ASavingChildPlayerController::ResumeFromMenu()
{
    TogglePauseMenu();
    return FReply::Handled();
}

FReply ASavingChildPlayerController::QuitFromMenu()
{
    UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
    return FReply::Handled();
}

void ASavingChildPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    RemovePauseMenu();
    Super::EndPlay(EndPlayReason);
}

ASavingChildGameMode::ASavingChildGameMode()
{
    DefaultPawnClass = ASavingChildCharacter::StaticClass();
    GameStateClass = AHouseExitState::StaticClass();
    PlayerControllerClass = ASavingChildPlayerController::StaticClass();
    HUDClass = ASavingChildHUD::StaticClass();
}







