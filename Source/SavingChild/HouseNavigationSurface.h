#pragma once
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "HouseNavigationSurface.generated.h"

UCLASS()
class UHouseNavigationMesh : public UStaticMeshComponent
{
    GENERATED_BODY()
public:
    bool DoCustomNavigableGeometryExport(FNavigableGeometryExport& Export) const override;
};

UCLASS()
class AHouseNavigationSurface : public AActor
{
    GENERATED_BODY()
public:
    AHouseNavigationSurface();
};
