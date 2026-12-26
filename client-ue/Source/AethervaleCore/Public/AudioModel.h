#pragma once

// Milestone 14 Phase 14C (ADR-0015 §2.4) — pure C++20 audio model.
// No Unreal headers: compiled both by UBT (inside AethervaleCore) and by the
// standalone Tier-1 CI unit test (clang++ ... test_aethervale_core.cpp).

#include <string>
#include <string_view>
#include <vector>

#include "AethervaleCoreExport.h"

namespace aethervale::audio {

enum class EAudioBus : int {
	Master = 0,
	Music = 1,
	Sfx = 2,
	Ambient = 3,
};

inline constexpr int kAudioBusCount = 4;
inline constexpr double kDefaultCrossfadeSeconds = 1.75; // ADR-0015: 1.5–2.0 s
inline constexpr double kMinCrossfadeSeconds = 1.5;
inline constexpr double kMaxCrossfadeSeconds = 2.0;

/// Persisted in FPaths::ProjectSavedDir() / "Config" / "AethervaleAudioSettings.json".
/// Bus volumes are linear gains in [0, 1]; chat commands use 0–100 percent.
struct AETHERVALECORE_API FAudioSettings {
	double master = 0.80;
	double music = 0.60;
	double sfx = 0.85;
	double ambient = 0.70;
	bool muted = false;

	double GetBus(EAudioBus bus) const;
	void SetBus(EAudioBus bus, double value01);
	/// Clamp every bus into [0, 1]; non-finite values fall back to defaults.
	void Sanitize();
	bool operator==(const FAudioSettings& other) const;
	bool operator!=(const FAudioSettings& other) const { return !(*this == other); }
};

AETHERVALECORE_API double ClampVolume01(double value);
AETHERVALECORE_API const char* BusName(EAudioBus bus);
/// Case-insensitive bus lookup ("master", "music", "sfx"/"sound"/"effects", "ambient"/"ambience").
AETHERVALECORE_API bool ParseBusName(std::string_view name, EAudioBus& out_bus);

/// Effective linear gain for a bus: 0 when muted, else Master * Bus (Master alone for Master).
AETHERVALECORE_API double EffectiveBusGain(const FAudioSettings& settings, EAudioBus bus);

AETHERVALECORE_API std::string SerializeAudioSettings(const FAudioSettings& settings);
/// Tolerant parser: missing keys keep defaults, out-of-range values are clamped,
/// malformed JSON returns false and leaves `out` at defaults.
AETHERVALECORE_API bool ParseAudioSettings(std::string_view json, FAudioSettings& out);

// --- Chat commands -----------------------------------------------------------

enum class EAudioCommandKind : int {
	NotAudioCommand = 0,
	ToggleMute,
	SetMute,
	SetVolume,
	ShowStatus,
	UsageError,
};

struct AETHERVALECORE_API FAudioCommand {
	EAudioCommandKind kind = EAudioCommandKind::NotAudioCommand;
	EAudioBus bus = EAudioBus::Master;
	double value01 = 0.0;
	bool mute = false;
	std::string error;
};

/// Recognises `/mute`, `/mute on|off`, `/volume`, `/volume <0-100>`, `/volume <bus> <0-100>`.
AETHERVALECORE_API FAudioCommand ParseAudioCommand(std::string_view text);
/// Applies a parsed command to settings. Returns the system chat reply (without "[System] ").
AETHERVALECORE_API std::string ApplyAudioCommand(const FAudioCommand& command, FAudioSettings& settings);
AETHERVALECORE_API std::string DescribeAudioSettings(const FAudioSettings& settings);

// --- Zone & time-of-day track selection --------------------------------------

enum class EAudioPhase : int {
	Dawn = 0,
	Day = 1,
	Dusk = 2,
	Night = 3,
};

/// Matches AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel boundaries:
/// Dawn 05:30–08:00, Day 08:00–17:00, Dusk 17:00–20:00, Night 20:00–05:30.
AETHERVALECORE_API EAudioPhase PhaseForHour(double time_of_day_hours);
AETHERVALECORE_API const char* PhaseName(EAudioPhase phase);

/// Day-side palette for Dawn/Day, night-side palette for Dusk/Night, so the
/// music/ambience crossfades begin exactly at the 05:30 dawn and 17:00 dusk boundaries.
AETHERVALECORE_API bool IsNightSidePhase(EAudioPhase phase);

/// Track ids double as file basenames inside Content/Audio (e.g. "music_zone2_night").
AETHERVALECORE_API std::string SelectMusicTrack(int zone_id, double time_of_day_hours);
AETHERVALECORE_API std::string SelectAmbientTrack(int zone_id, double time_of_day_hours);
AETHERVALECORE_API std::vector<std::string> AllMusicAndAmbientTracks();

/// Two-voice equal-power crossfade state machine for one layer (music or ambient).
struct AETHERVALECORE_API FCrossfadeState {
	std::string current_track;
	std::string outgoing_track;
	double elapsed = 0.0;
	double duration = kDefaultCrossfadeSeconds;

	/// Starts (or retargets) a crossfade to `track`. Returns true if the target changed.
	bool SetTarget(const std::string& track, double crossfade_seconds = kDefaultCrossfadeSeconds);
	void Tick(double delta_seconds);
	bool IsCrossfading() const { return !outgoing_track.empty(); }
	/// Equal-power gains in [0, 1].
	double CurrentGain() const;
	double OutgoingGain() const;
};

// --- SFX ----------------------------------------------------------------------

enum class EAudioSfx : int {
	None = 0,
	FootstepWalk,
	FootstepRun,
	MeleeSwing,
	MeleeHit,
	SpellFireballCast,
	SpellFireballImpact,
	SpellFrostNova,
	SpellArcaneCast,
	SpellArcaneImpact,
	SpellSmite,
	SpellHeal,
	LevelUp,
	LootPickup,
	QuestAccept,
	QuestComplete,
	VendorBuy,
	VendorSell,
	PortalActivate,
	UiClick,
	Count,
};

AETHERVALECORE_API const char* SfxName(EAudioSfx sfx);
AETHERVALECORE_API std::vector<EAudioSfx> AllSfx();

/// Maps a server CombatEvent (kind + ability_id) to the cast/swing and impact SFX.
struct AETHERVALECORE_API FCombatSfxChoice {
	EAudioSfx action = EAudioSfx::None; // swing / cast, attributed to the source
	EAudioSfx impact = EAudioSfx::None; // hit / impact / heal shimmer, attributed to the target
};
AETHERVALECORE_API FCombatSfxChoice SelectCombatSfx(std::string_view kind, std::string_view ability_id);

/// Distance-driven footstep cadence. Walk cadence ~0.52 s, run cadence ~0.33 s.
class AETHERVALECORE_API FFootstepCadence {
public:
	static constexpr double kWalkStrideMeters = 1.30;
	static constexpr double kRunStrideMeters = 2.30;
	static constexpr double kRunSpeedThresholdMps = 4.5;
	static constexpr double kMinMovingSpeedMps = 0.35;

	/// Accumulates travelled distance; returns how many footsteps fired this tick (0..2).
	int Update(double delta_seconds, double horizontal_speed_mps, bool b_grounded = true);
	bool LastStepWasRun() const { return last_step_run_; }
	void Reset();

private:
	double accumulated_meters_ = 0.0;
	bool last_step_run_ = false;
};

} // namespace aethervale::audio
