using UnrealBuildTool;
using System.Collections.Generic;

public class AethervaleEditorTarget : TargetRules
{
	public AethervaleEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V5;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_9;
		ExtraModuleNames.AddRange(new string[] { "AethervaleCore", "AethervaleClient" });
	}
}
