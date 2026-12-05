#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "SavingChild.generated.h"

class UBoxComponent;
class UCameraComponent;
class UPointLightComponent;
class USpotLightComponent;
class USphereComponent;
class UStaticMeshComponent;
class USoundBase;
class USoundAttenuation;
class UAudioComponent;
class SWidget;
class SWidgetSwitcher;
class UGeometryCacheComponent;

// Object channel declared as DemonPickupCollision in DefaultEngine.ini.
inline constexpr ECollisionChannel DemonPickupCollisionChannel = ECC_GameTraceChannel1;

USTRUCT()
struct FHouseInventoryItem
{
    GENERATED_BODY()

    UPROPERTY()
    FString Name;

    UPROPERTY()
    TObjectPtr<UStaticMesh> Mesh = nullptr;

    UPROPERTY()
    FTransform MeshTransform = FTransform::Identity;

    UPROPERTY()
    FTransform Origin = FTransform::Identity;

    UPROPERTY()
    bool bMovableByDemon = false;

    UPROPERTY()
    bool bHasOrigin = false;

    bool IsOccupied() const { return !Name.IsEmpty(); }
};

UCLASS()
class AHouseDoor : public AActor
{
    GENERATED_BODY()

public:
    AHouseDoor();
    void Tick(float DeltaSeconds) override;
    void Toggle();
    void ToggleByPlayer();
    void RequestOpen();
    void RequestTrickClose();
    bool CanTrickClose() const { return bSafeToCloseForTrick && !IsExitDoor(); }
    bool IsExitDoor() const;
    bool IsFrontDoor() const;
    bool IsExitLocked() const { return bExitLocked; }
    void SetExitLocked(bool bLocked, bool bSlamFront = false);
    bool GetEntryThreshold(FVector& Center, FVector& Width, FVector& Inward, double& HalfWidth, double& HalfHeight) const;
    bool CrossesLockedThreshold(const FVector& Start, const FVector& End) const;
    double GetLastPlayerCloseTime() const { return LastPlayerCloseTime; }
    bool IsOpenRequested() const { return bWantsOpen; }
    bool IsFullyOpen() const { return FMath::IsNearlyEqual(MotionAlpha, 1.f); }
    bool OpeningSweepTouches(const FVector& Center, float Radius, float HalfHeight) const;
    FVector GetPanelCenter() const;
    bool GetDoorway(FVector& Center, FVector& WidthAxis, double& HalfWidth) const;
    FString GetPrompt() const;

protected:
    UFUNCTION(BlueprintImplementableEvent, Category = "Door")
    void OnOpeningStarted();

private:
    void SetOpenRequested(bool bOpen);
    void RattleLock();
    bool PrepareSecuredClose(double Now);
    void PlaySlam();
    FTransform GetPanelTransform(float Alpha) const;
    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UStaticMeshComponent> DoorMesh;

    UPROPERTY(EditAnywhere, Category = "Door")
    FString DoorName = TEXT("door");

    UPROPERTY(EditAnywhere, Category = "Door")
    FRotator OpenOffset = FRotator(0.0, 95.0, 0.0);

    UPROPERTY(EditAnywhere, Category = "Door", meta = (ClampMin = "0"))
    float CollisionWidth = 0.0f;

    UPROPERTY(EditAnywhere, Category = "Door")
    float CollisionYaw = 0.0f;

    UPROPERTY(EditAnywhere, Category="Door|Demon", meta=(ToolTip="Enable only if an alternate player route stays available."))
    bool bSafeToCloseForTrick = false;

    UPROPERTY(EditAnywhere, Category="Door|Exit", meta=(ToolTip="Local direction pointing into the house. Used on the door tagged FrontDoor."))
    FVector EntryInwardHint = FVector(0, 1, 0);

    UPROPERTY(EditAnywhere, Category="Door|Audio")
    TObjectPtr<USoundBase> LockedRattleSound;

    UPROPERTY(EditAnywhere, Category="Door|Audio")
    TObjectPtr<USoundBase> SlamSound;

    UPROPERTY()
    TObjectPtr<USoundAttenuation> DoorAttenuation;

    TWeakObjectPtr<UAudioComponent> RattleAudio;
    void BeginPlay() override;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UBoxComponent> DoorCollision;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UBoxComponent> ExitThreshold;

    FQuat ClosedRotation = FQuat::Identity;
    FQuat RestMeshRotation = FQuat::Identity;
    float MotionAlpha = 0.0f;
    bool bWantsOpen = false;
    bool bOpeningStarted = false;
    bool bExitLocked = false;
    bool bSlamPending = false;
    bool bSlamMoving = false;
    double CloseAfter = 0.;
    double SlamWaitUntil = 0.;
    double NextSecuredCloseCheck = 0.;
    double RattleStartedAt = -1.;
    double NextRattleAt = 0.;
    double LastPlayerCloseTime = -1.;
};

UCLASS()
class AHousePickup : public AActor
{
    GENERATED_BODY()

public:
    AHousePickup();
    const FString& GetItemName() const { return ItemName; }
    FHouseInventoryItem ToInventoryItem() const;
    void ApplyInventoryItem(const FHouseInventoryItem& Item);
    bool CanBeMovedByDemon() const;
    bool FindTrickPlacement(const FVector& Floor, FVector& OutLocation) const;
    void BeginTrickCarry();
    void EndTrickCarry(const TOptional<FVector>& Destination);
    void StartDroppedPhysics(const FHouseInventoryItem& Item, const FTransform& BodyTransform,
        const FVector& HalfExtent, const FVector& LaunchVelocity);

private:
    void BeginPlay() override;
    UPROPERTY(EditAnywhere, Category="Inventory|Demon")
    bool bMovableByDemon = false;
    FTransform ItemOrigin = FTransform::Identity;
    bool bHasOrigin = false;
    bool bTrickCarried = false;
    bool bWasSimulating = false;
    UFUNCTION()
    void OnDroppedBodyHit(UPrimitiveComponent* Body, AActor* OtherActor,
        UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit);
    bool bReportedLanding = false;
    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UStaticMeshComponent> ItemMesh;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USphereComponent> ItemFocus;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UPointLightComponent> Marker;
    
    UPROPERTY(EditAnywhere, Category = "Inventory")
    FString ItemName = TEXT("Item");
};

UCLASS()
class ASavingChildCharacter : public ACharacter
{
    GENERATED_BODY()

public:
    ASavingChildCharacter();
    void Tick(float DeltaSeconds) override;
    AActor* TraceFocus() const;
    const TArray<FHouseInventoryItem>& GetInventory() const { return Inventory; }
    int32 GetSelectedSlot() const { return SelectedSlot; }
    bool HasFreeInventorySlot() const;
    FString GetNotice() const;
    bool IsFlashlightOn() const;
    void SetTorchIntensity(int32 Level);
    static constexpr int32 TorchIntensityLevels = 4;
    void ResetToggleSprint() { bSprintToggled = false; }
    FVector GetEyesLocation() const;
    bool IsProne() const { return bIsProne; }
    bool IsCaptureProtected() const;
    bool IsBeingCaptured() const { return bBeingCaptured; }
    bool BeginCapture(UGeometryCacheComponent* DemonMesh, const TArray<FVector>& Destinations);

    static constexpr int32 InventoryCapacity = 5;

protected:
    void BeginPlay() override;
    void SetupPlayerInputComponent(UInputComponent* Input) override;
    void OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;
    void OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;

private:
    void MoveForward(float Value);
    void MoveRight(float Value);
    void Interact();
    void DropSelectedItem();
    void ReturnSelectedItemToOrigin();
    void SelectInventorySlot(int32 Slot);
    void UpdateHeldItem(float DeltaSeconds);
    void UpdateFootsteps(float DeltaSeconds);
    float FootstepDistance = 0.f;
    void ToggleFlashlight();
    void ToggleCrouch();
    void ToggleProne();
    void UpdateProne();
    void TryJump();
    void SprintPressed();
    void ShowNotice(const FString& Message);

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UCameraComponent> Camera;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UStaticMeshComponent> HeldItem;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UPointLightComponent> HeldItemLight;

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<USpotLightComponent> Flashlight;

    UPROPERTY(VisibleInstanceOnly, Category = "Inventory")
    TArray<FHouseInventoryItem> Inventory;

    FString Notice;
    double NoticeUntil = 0.0;
    int32 SelectedSlot = 0;
    int32 DisplayedSlot = INDEX_NONE;
    float HeldItemAlpha = 0.0f;
    bool bSprintToggled = false;
    bool bWantsProne = false;
    bool bIsProne = false;
    UPROPERTY()
    TObjectPtr<class UGeometryCache> ScreamClip;
    UPROPERTY(Transient)
    TObjectPtr<UGeometryCacheComponent> CaptureVisual;
    double CaptureBegan = 0;
    float CaptureClipStart = 0;
    float CaptureClipEnd = 0;
    bool bBeingCaptured = false;
    double ProtectedUntil = 0;
};

UCLASS()
class ASavingChildHUD : public AHUD
{
    GENERATED_BODY()

public:
    void DrawHUD() override;
};

UCLASS()
class ASavingChildPlayerController : public APlayerController
{
    GENERATED_BODY()

public:
    bool UsesToggleSprint() const { return bToggleSprint; }

protected:
    void BeginPlay() override;
    void SetupInputComponent() override;
    void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    void TogglePauseMenu();
    void RemovePauseMenu();
    void FocusMenu(const TSharedPtr<SWidget>& Widget);
    FReply OpenSettings();
    FReply CloseSettings();
    FReply OpenGraphics();
    TSharedRef<SWidget> BuildGraphicsPage();
    void LoadGraphics();
    void ApplyGraphics();
    void ApplyGraphicsRendererOptions();
    TArray<FIntPoint> GraphicsResolutions;
    TArray<int32> GraphicsValues;
    TArray<int32> SavedGraphicsValues;
    FReply ChangeSprintMode();
    FText GetSprintModeLabel() const;
    FReply ResumeFromMenu();
    FReply QuitFromMenu();

    TSharedPtr<SWidget> PauseMenu;
    TSharedPtr<SWidgetSwitcher> MenuPages;
    TSharedPtr<SWidget> ResumeButton;
    TSharedPtr<SWidget> SprintModeButton;
    bool bToggleSprint = false;
};

UCLASS()
class ASavingChildGameMode : public AGameModeBase
{
    GENERATED_BODY()

public:
    ASavingChildGameMode();
};






