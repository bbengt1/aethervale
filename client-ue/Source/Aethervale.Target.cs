using UnrealBuildTool;
using System.Collections.Generic;

public class AethervaleTarget : TargetRules
{
	public AethervaleTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V5;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_9;
		ExtraModuleNames.AddRange(new string[] { "AethervaleCore", "AethervaleClient" });
	}
}
