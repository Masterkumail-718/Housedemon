using UnrealBuildTool;

public class SavingChild : ModuleRules
{
    public SavingChild(ReadOnlyTargetRules target) : base(target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore" });
        PrivateDependencyModuleNames.AddRange(new[] { "Slate", "SlateCore", "AIModule", "NavigationSystem", "GeometryCache", "PhysicsCore" });
    }
}

