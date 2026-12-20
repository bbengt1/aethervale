using UnrealBuildTool;
using System.Collections.Generic;

public class AethervaleEditorTarget : TargetRules
{
	public AethervaleEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.AddRange(new string[] { "AethervaleCore", "AethervaleClient" });
	}
}
