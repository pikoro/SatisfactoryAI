using UnrealBuildTool;

public class SatisfactoryAI : ModuleRules
{
    public SatisfactoryAI(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "HTTPServer",
            "Json",
            "JsonUtilities",
            "FactoryGame",
            "SML"
        });
    }
}
