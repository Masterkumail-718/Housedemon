using UnrealBuildTool;

public class SavingChildEditorTarget : TargetRules
{
    public SavingChildEditorTarget(TargetInfo target) : base(target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.V5;
        IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_4;
        ExtraModuleNames.Add("SavingChild");
    }
}
