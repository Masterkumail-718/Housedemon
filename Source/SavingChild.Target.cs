using UnrealBuildTool;

public class SavingChildTarget : TargetRules
{
    public SavingChildTarget(TargetInfo target) : base(target)
    {
        Type = TargetType.Game;
        DefaultBuildSettings = BuildSettingsVersion.V5;
        IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_4;
        ExtraModuleNames.Add("SavingChild");
    }
}
