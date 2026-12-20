using UnrealBuildTool;
using System.Collections.Generic;

public class AethervaleTarget : TargetRules
{
	public AethervaleTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.AddRange(new string[] { "AethervaleCore", "AethervaleClient" });
	}
}
