using UnrealBuildTool;

public class PostProcessPresets : ModuleRules
{
    public PostProcessPresets(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bUseUnity = false;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "Json", "AssetRegistry", "ApplicationCore",
            "Slate", "SlateCore", "InputCore", "UnrealEd", "LevelEditor", "ToolMenus"
        });
    }
}
