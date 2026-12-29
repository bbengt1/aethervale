#pragma once

#include "CoreMinimal.h"
#include "GraphicsPresets.h"

class UWorld;

/**
 * Runtime owner of the ADR-0020 graphics settings (Milestone 19 Phase 19A).
 * Persists to GameUserSettings.ini, drives the engine scalability groups and
 * Aethervale console-variable overrides, and pushes per-preset tuning to world actors.
 */
class AETHERVALECLIENT_API FAethervaleGraphics
{
public:
	static constexpr const TCHAR* DefaultConfigSection = TEXT("/Script/AethervaleClient.AethervaleGraphicsSettings");

	/** Returns false when nothing has been saved yet (first launch). */
	/** An empty IniPath means GameUserSettings.ini; tests pass a temporary file. */
	static bool Load(aethervale::gfx::FGraphicsSettings& OutSettings, const TCHAR* Section = DefaultConfigSection, const FString& IniPath = FString());
	static void Save(const aethervale::gfx::FGraphicsSettings& Settings, const TCHAR* Section = DefaultConfigSection, const FString& IniPath = FString());
	/** Preset chosen by the first-launch benchmark. Returns false when it was never recorded. */
	static bool GetFirstLaunchPreset(aethervale::gfx::EPreset& OutPreset, const FString& IniPath = FString());
	static void RecordFirstLaunchPreset(aethervale::gfx::EPreset Preset, const FString& IniPath = FString());
	static void ClearSaved(const TCHAR* Section = DefaultConfigSection);

	/** Runs the one-time hardware benchmark and clamps it (Medium ceiling on macOS). */
	static aethervale::gfx::EPreset ChooseFirstLaunchPreset();

	/** Loads saved settings (or picks a first-launch preset) and applies them. */
	static void Initialize(UWorld* World);
	/** Restores the engine state captured before the first apply (used when PIE or tests end). */
	static void Shutdown();

	static const aethervale::gfx::FGraphicsSettings& Get();
	static aethervale::gfx::FPresetSpec GetActiveSpec();
	static bool IsActive();

	static void Apply(const aethervale::gfx::FGraphicsSettings& Settings, UWorld* World, bool bPersist);
	/** Handles "/gfx ...". Returns true when the text was a graphics command. */
	static bool HandleCommand(const FString& Text, UWorld* World, FString& OutReply, bool bPersist = true);
	static FString Describe(const aethervale::gfx::FGraphicsSettings& Settings);

	static void TickDynamicResolution(float DeltaSeconds);
	static float GetCurrentScreenPercentage();
	static float GetGpuFrameMs();

	/** Gathers PSOs for every primitive in the world. Returns the number of components gathered. */
	static int32 PrewarmPsoCache(UWorld* World);
	static int32 GetPendingPsoPrecompiles();

	static bool GetCVarFloat(const TCHAR* Name, float& OutValue);
	/** Value captured at Epic scalability before any override was applied. */
	static bool GetBaselineCVar(const TCHAR* Name, float& OutValue);
};
