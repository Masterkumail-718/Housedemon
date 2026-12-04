#include "HouseNavigationSurface.h"
#include "AI/NavigationSystemHelpers.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"

bool UHouseNavigationMesh::DoCustomNavigableGeometryExport(FNavigableGeometryExport& Export) const
{
    // The imported shell has a whole-building convex hull. AI needs its actual floors and walls.
    if (UBodySetup* Body = GetStaticMesh() ? GetStaticMesh()->GetBodySetup() : nullptr)
    {
        Body->CreatePhysicsMeshes();
        for (const auto& Triangles : Body->TriMeshGeometries)
            Export.ExportChaosTriMesh(Triangles.GetReference(), GetComponentTransform());
    }
    return false;
}

AHouseNavigationSurface::AHouseNavigationSurface()
{
    auto* Surface = CreateDefaultSubobject<UHouseNavigationMesh>(TEXT("HouseNavigation"));
    SetRootComponent(Surface);
    Surface->SetMobility(EComponentMobility::Static);
    Surface->SetVisibility(false);
    Surface->SetHiddenInGame(true);
    Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Surface->SetGenerateOverlapEvents(false);
    Surface->SetCustomNavigableGeometry(EHasCustomNavigableGeometry::EvenIfNotCollidable);
    Surface->SetCanEverAffectNavigation(true);
}

