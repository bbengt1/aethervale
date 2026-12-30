#include "AudioModel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace aethervale::audio {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string ToLower(std::string_view s) {
	std::string out;
	out.reserve(s.size());
	for (char c : s) {
		out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
	}
	return out;
}

std::string_view Trim(std::string_view s) {
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
		s.remove_prefix(1);
	}
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
		s.remove_suffix(1);
	}
	return s;
}

std::vector<std::string> SplitWords(std::string_view s) {
	std::vector<std::string> words;
	std::string cur;
	for (char c : s) {
		if (std::isspace(static_cast<unsigned char>(c))) {
			if (!cur.empty()) {
				words.push_back(cur);
				cur.clear();
			}
		} else {
			cur.push_back(c);
		}
	}
	if (!cur.empty()) {
		words.push_back(cur);
	}
	return words;
}

double DefaultFor(EAudioBus bus) {
	switch (bus) {
	case EAudioBus::Master: return 0.80;
	case EAudioBus::Music: return 0.60;
	case EAudioBus::Sfx: return 0.85;
	case EAudioBus::Ambient: return 0.70;
	}
	return 1.0;
}

// Minimal scanner for a flat JSON object of number/bool values.
struct FlatJsonScanner {
	std::string_view s;
	size_t i = 0;

	void SkipWs() {
		while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
			++i;
		}
	}
	bool Consume(char c) {
		SkipWs();
		if (i < s.size() && s[i] == c) {
			++i;
			return true;
		}
		return false;
	}
	bool ParseString(std::string& out) {
		SkipWs();
		if (i >= s.size() || s[i] != '"') {
			return false;
		}
		++i;
		out.clear();
		while (i < s.size() && s[i] != '"') {
			if (s[i] == '\\') {
				return false; // escaped keys are never used by our writer
			}
			out.push_back(s[i]);
			++i;
		}
		if (i >= s.size()) {
			return false;
		}
		++i;
		return true;
	}
};

int Percent(double v01) {
	return static_cast<int>(std::lround(ClampVolume01(v01) * 100.0));
}

} // namespace

double ClampVolume01(double value) {
	if (!std::isfinite(value)) {
		return 0.0;
	}
	return std::clamp(value, 0.0, 1.0);
}

const char* BusName(EAudioBus bus) {
	switch (bus) {
	case EAudioBus::Master: return "master";
	case EAudioBus::Music: return "music";
	case EAudioBus::Sfx: return "sfx";
	case EAudioBus::Ambient: return "ambient";
	}
	return "master";
}

bool ParseBusName(std::string_view name, EAudioBus& out_bus) {
	const std::string n = ToLower(Trim(name));
	if (n == "master" || n == "all") { out_bus = EAudioBus::Master; return true; }
	if (n == "music") { out_bus = EAudioBus::Music; return true; }
	if (n == "sfx" || n == "sound" || n == "sounds" || n == "effects") { out_bus = EAudioBus::Sfx; return true; }
	if (n == "ambient" || n == "ambience" || n == "amb") { out_bus = EAudioBus::Ambient; return true; }
	return false;
}

double FAudioSettings::GetBus(EAudioBus bus) const {
	switch (bus) {
	case EAudioBus::Master: return master;
	case EAudioBus::Music: return music;
	case EAudioBus::Sfx: return sfx;
	case EAudioBus::Ambient: return ambient;
	}
	return master;
}

void FAudioSettings::SetBus(EAudioBus bus, double value01) {
	const double v = std::isfinite(value01) ? ClampVolume01(value01) : DefaultFor(bus);
	switch (bus) {
	case EAudioBus::Master: master = v; break;
	case EAudioBus::Music: music = v; break;
	case EAudioBus::Sfx: sfx = v; break;
	case EAudioBus::Ambient: ambient = v; break;
	}
}

void FAudioSettings::Sanitize() {
	auto fix = [](double v, EAudioBus bus) {
		return std::isfinite(v) ? ClampVolume01(v) : DefaultFor(bus);
	};
	master = fix(master, EAudioBus::Master);
	music = fix(music, EAudioBus::Music);
	sfx = fix(sfx, EAudioBus::Sfx);
	ambient = fix(ambient, EAudioBus::Ambient);
}

bool FAudioSettings::operator==(const FAudioSettings& o) const {
	return std::fabs(master - o.master) < 1e-9 && std::fabs(music - o.music) < 1e-9
		&& std::fabs(sfx - o.sfx) < 1e-9 && std::fabs(ambient - o.ambient) < 1e-9 && muted == o.muted;
}

double EffectiveBusGain(const FAudioSettings& settings, EAudioBus bus) {
	if (settings.muted) {
		return 0.0;
	}
	const double master = ClampVolume01(settings.master);
	if (bus == EAudioBus::Master) {
		return master;
	}
	return master * ClampVolume01(settings.GetBus(bus));
}

std::string SerializeAudioSettings(const FAudioSettings& settings) {
	FAudioSettings s = settings;
	s.Sanitize();
	char buf[512];
	std::snprintf(buf, sizeof(buf),
		"{\n"
		"  \"version\": 1,\n"
		"  \"master\": %.4f,\n"
		"  \"music\": %.4f,\n"
		"  \"sfx\": %.4f,\n"
		"  \"ambient\": %.4f,\n"
		"  \"muted\": %s\n"
		"}\n",
		s.master, s.music, s.sfx, s.ambient, s.muted ? "true" : "false");
	return std::string(buf);
}

bool ParseAudioSettings(std::string_view json, FAudioSettings& out) {
	out = FAudioSettings{};
	FlatJsonScanner sc{json, 0};
	if (!sc.Consume('{')) {
		return false;
	}
	sc.SkipWs();
	if (sc.i < json.size() && json[sc.i] == '}') {
		return true; // empty object -> defaults
	}
	while (true) {
		std::string key;
		if (!sc.ParseString(key) || !sc.Consume(':')) {
			out = FAudioSettings{};
			return false;
		}
		sc.SkipWs();
		const size_t start = sc.i;
		while (sc.i < json.size() && json[sc.i] != ',' && json[sc.i] != '}') {
			++sc.i;
		}
		const std::string raw = ToLower(Trim(json.substr(start, sc.i - start)));
		if (raw.empty()) {
			out = FAudioSettings{};
			return false;
		}
		const std::string k = ToLower(key);
		if (k == "muted") {
			if (raw == "true" || raw == "1") {
				out.muted = true;
			} else if (raw == "false" || raw == "0") {
				out.muted = false;
			} else {
				out = FAudioSettings{};
				return false;
			}
		} else if (k == "master" || k == "music" || k == "sfx" || k == "ambient") {
			char* end = nullptr;
			const double v = std::strtod(raw.c_str(), &end);
			if (end == raw.c_str() || !std::isfinite(v)) {
				out = FAudioSettings{};
				return false;
			}
			EAudioBus bus = EAudioBus::Master;
			ParseBusName(k, bus);
			out.SetBus(bus, v); // clamps to [0, 1]
		}
		// Unknown keys (e.g. "version") are ignored.
		if (sc.Consume(',')) {
			continue;
		}
		if (sc.Consume('}')) {
			break;
		}
		out = FAudioSettings{};
		return false;
	}
	sc.SkipWs();
	if (sc.i != json.size()) {
		out = FAudioSettings{};
		return false;
	}
	out.Sanitize();
	return true;
}

FAudioCommand ParseAudioCommand(std::string_view text) {
	FAudioCommand cmd;
	const std::vector<std::string> words = SplitWords(Trim(text));
	if (words.empty()) {
		return cmd;
	}
	const std::string head = ToLower(words[0]);
	if (head == "/mute" || head == "/unmute") {
		if (words.size() == 1) {
			cmd.kind = head == "/unmute" ? EAudioCommandKind::SetMute : EAudioCommandKind::ToggleMute;
			cmd.mute = false;
			return cmd;
		}
		const std::string arg = ToLower(words[1]);
		if (words.size() == 2 && (arg == "on" || arg == "1" || arg == "true")) {
			cmd.kind = EAudioCommandKind::SetMute;
			cmd.mute = true;
			return cmd;
		}
		if (words.size() == 2 && (arg == "off" || arg == "0" || arg == "false")) {
			cmd.kind = EAudioCommandKind::SetMute;
			cmd.mute = false;
			return cmd;
		}
		cmd.kind = EAudioCommandKind::UsageError;
		cmd.error = "Usage: /mute [on|off]";
		return cmd;
	}
	if (head != "/volume" && head != "/vol") {
		return cmd;
	}
	if (words.size() == 1) {
		cmd.kind = EAudioCommandKind::ShowStatus;
		return cmd;
	}
	auto parse_percent = [&](const std::string& tok, double& out01) {
		char* end = nullptr;
		const double v = std::strtod(tok.c_str(), &end);
		if (end == tok.c_str() || *end != '\0' || !std::isfinite(v)) {
			return false;
		}
		out01 = std::clamp(v, 0.0, 100.0) / 100.0;
		return true;
	};
	if (words.size() == 2) {
		double v01 = 0.0;
		if (parse_percent(words[1], v01)) {
			cmd.kind = EAudioCommandKind::SetVolume;
			cmd.bus = EAudioBus::Master;
			cmd.value01 = v01;
			return cmd;
		}
		cmd.kind = EAudioCommandKind::UsageError;
		cmd.error = "Usage: /volume [master|music|sfx|ambient] <0-100>";
		return cmd;
	}
	if (words.size() == 3) {
		EAudioBus bus = EAudioBus::Master;
		double v01 = 0.0;
		if (ParseBusName(words[1], bus) && parse_percent(words[2], v01)) {
			cmd.kind = EAudioCommandKind::SetVolume;
			cmd.bus = bus;
			cmd.value01 = v01;
			return cmd;
		}
	}
	cmd.kind = EAudioCommandKind::UsageError;
	cmd.error = "Usage: /volume [master|music|sfx|ambient] <0-100>";
	return cmd;
}

std::string DescribeAudioSettings(const FAudioSettings& settings) {
	char buf[256];
	std::snprintf(buf, sizeof(buf), "Audio: Master %d%%, Music %d%%, SFX %d%%, Ambient %d%%%s",
		Percent(settings.master), Percent(settings.music), Percent(settings.sfx), Percent(settings.ambient),
		settings.muted ? " (MUTED)" : "");
	return std::string(buf);
}

std::string ApplyAudioCommand(const FAudioCommand& command, FAudioSettings& settings) {
	char buf[256];
	switch (command.kind) {
	case EAudioCommandKind::ToggleMute:
		settings.muted = !settings.muted;
		return settings.muted ? "Sound muted. Type /mute to unmute." : "Sound unmuted. " + DescribeAudioSettings(settings);
	case EAudioCommandKind::SetMute:
		settings.muted = command.mute;
		return settings.muted ? "Sound muted. Type /mute to unmute." : "Sound unmuted. " + DescribeAudioSettings(settings);
	case EAudioCommandKind::SetVolume: {
		settings.SetBus(command.bus, command.value01);
		std::string bus = BusName(command.bus);
		bus[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(bus[0])));
		std::snprintf(buf, sizeof(buf), "%s volume set to %d%%.%s", bus.c_str(), Percent(command.value01),
			settings.muted ? " (Sound is muted; type /mute to unmute.)" : "");
		return std::string(buf);
	}
	case EAudioCommandKind::ShowStatus:
		return DescribeAudioSettings(settings) + ". Usage: /volume [master|music|sfx|ambient] <0-100>, /mute [on|off]";
	case EAudioCommandKind::UsageError:
		return command.error;
	case EAudioCommandKind::NotAudioCommand:
	default:
		return std::string();
	}
}

EAudioPhase PhaseForHour(double time_of_day_hours) {
	if (!std::isfinite(time_of_day_hours)) {
		return EAudioPhase::Day;
	}
	double h = std::fmod(time_of_day_hours, 24.0);
	if (h < 0.0) {
		h += 24.0;
	}
	if (h >= 5.5 && h < 8.0) return EAudioPhase::Dawn;
	if (h >= 8.0 && h < 17.0) return EAudioPhase::Day;
	if (h >= 17.0 && h < 20.0) return EAudioPhase::Dusk;
	return EAudioPhase::Night;
}

const char* PhaseName(EAudioPhase phase) {
	switch (phase) {
	case EAudioPhase::Dawn: return "Dawn";
	case EAudioPhase::Day: return "Day";
	case EAudioPhase::Dusk: return "Dusk";
	case EAudioPhase::Night: return "Night";
	}
	return "Day";
}

bool IsNightSidePhase(EAudioPhase phase) {
	return phase == EAudioPhase::Dusk || phase == EAudioPhase::Night;
}

std::string SelectMusicTrack(int zone_id, double time_of_day_hours) {
	const int zone = zone_id == 2 ? 2 : 1;
	const bool night = IsNightSidePhase(PhaseForHour(time_of_day_hours));
	return std::string("music_zone") + std::to_string(zone) + (night ? "_night" : "_day");
}

std::string SelectAmbientTrack(int zone_id, double time_of_day_hours) {
	const int zone = zone_id == 2 ? 2 : 1;
	const bool night = IsNightSidePhase(PhaseForHour(time_of_day_hours));
	return std::string("ambient_zone") + std::to_string(zone) + (night ? "_night" : "_day");
}

std::vector<std::string> AllMusicAndAmbientTracks() {
	std::vector<std::string> out;
	for (const char* layer : {"music", "ambient"}) {
		for (int zone = 1; zone <= 2; ++zone) {
			for (const char* tod : {"day", "night"}) {
				out.push_back(std::string(layer) + "_zone" + std::to_string(zone) + "_" + tod);
			}
		}
	}
	return out;
}

bool FCrossfadeState::SetTarget(const std::string& track, double crossfade_seconds) {
	if (track == current_track) {
		return false;
	}
	if (current_track.empty()) {
		// First selection starts immediately at full gain.
		current_track = track;
		outgoing_track.clear();
		elapsed = 0.0;
		return true;
	}
	// If a fade is already running and we flip back to the outgoing track, swap voices.
	outgoing_track = current_track;
	current_track = track;
	elapsed = 0.0;
	duration = std::isfinite(crossfade_seconds)
		? std::clamp(crossfade_seconds, kMinCrossfadeSeconds, kMaxCrossfadeSeconds)
		: kDefaultCrossfadeSeconds;
	return true;
}

void FCrossfadeState::Tick(double delta_seconds) {
	if (outgoing_track.empty()) {
		return;
	}
	if (std::isfinite(delta_seconds) && delta_seconds > 0.0) {
		elapsed += delta_seconds;
	}
	if (elapsed >= duration) {
		outgoing_track.clear();
		elapsed = 0.0;
	}
}

double FCrossfadeState::CurrentGain() const {
	if (current_track.empty()) {
		return 0.0;
	}
	if (outgoing_track.empty()) {
		return 1.0;
	}
	const double t = std::clamp(elapsed / std::max(duration, 1e-6), 0.0, 1.0);
	return std::sin(t * kPi * 0.5);
}

double FCrossfadeState::OutgoingGain() const {
	if (outgoing_track.empty()) {
		return 0.0;
	}
	const double t = std::clamp(elapsed / std::max(duration, 1e-6), 0.0, 1.0);
	return std::cos(t * kPi * 0.5);
}

const char* SfxName(EAudioSfx sfx) {
	switch (sfx) {
	case EAudioSfx::FootstepWalk: return "sfx_footstep_01";
	case EAudioSfx::FootstepRun: return "sfx_footstep_01";
	case EAudioSfx::MeleeSwing: return "sfx_melee_swing";
	case EAudioSfx::MeleeHit: return "sfx_melee_hit";
	case EAudioSfx::SpellFireballCast: return "sfx_fireball_cast";
	case EAudioSfx::SpellFireballImpact: return "sfx_fireball_impact";
	case EAudioSfx::SpellFrostNova: return "sfx_frost_nova";
	case EAudioSfx::SpellArcaneCast: return "sfx_arcane_cast";
	case EAudioSfx::SpellArcaneImpact: return "sfx_arcane_impact";
	case EAudioSfx::SpellSmite: return "sfx_smite";
	case EAudioSfx::SpellHeal: return "sfx_heal";
	case EAudioSfx::LevelUp: return "sfx_level_up";
	case EAudioSfx::LootPickup: return "sfx_loot_pickup";
	case EAudioSfx::QuestAccept: return "sfx_quest_accept";
	case EAudioSfx::QuestComplete: return "sfx_quest_complete";
	case EAudioSfx::VendorBuy: return "sfx_vendor_buy";
	case EAudioSfx::VendorSell: return "sfx_vendor_sell";
	case EAudioSfx::PortalActivate: return "sfx_portal_activate";
	case EAudioSfx::UiClick: return "sfx_ui_click";
	case EAudioSfx::None:
	case EAudioSfx::Count:
	default:
		return "";
	}
}

std::vector<EAudioSfx> AllSfx() {
	std::vector<EAudioSfx> out;
	for (int i = 1; i < static_cast<int>(EAudioSfx::Count); ++i) {
		out.push_back(static_cast<EAudioSfx>(i));
	}
	return out;
}

FCombatSfxChoice SelectCombatSfx(std::string_view kind, std::string_view ability_id) {
	FCombatSfxChoice choice;
	const std::string k = ToLower(kind);
	const std::string a = ToLower(ability_id);

	const bool fireball = a.find("fireball") != std::string::npos || a.find("fire") != std::string::npos;
	const bool frost = a.find("frost") != std::string::npos || a.find("ice") != std::string::npos;
	const bool arcane = a.find("arcane") != std::string::npos;
	const bool holy = a.find("smite") != std::string::npos || a.find("holy") != std::string::npos;
	const bool heal = a.find("heal") != std::string::npos || a.find("renew") != std::string::npos
		|| a.find("second_wind") != std::string::npos || a.find("blessing") != std::string::npos;
	const bool spell = fireball || frost || arcane || holy || heal;

	if (k == "heal" || k == "hot_tick") {
		if (k == "heal") {
			choice.action = EAudioSfx::SpellHeal;
		}
		return choice;
	}
	if (k == "buff") {
		choice.action = heal ? EAudioSfx::SpellHeal : (holy ? EAudioSfx::SpellSmite : EAudioSfx::SpellArcaneCast);
		return choice;
	}
	if (k == "damage" || k == "dot_tick") {
		if (k == "damage") {
			if (fireball) choice.action = EAudioSfx::SpellFireballCast;
			else if (frost) choice.action = EAudioSfx::SpellFrostNova;
			else if (arcane) choice.action = EAudioSfx::SpellArcaneCast;
			else if (holy) choice.action = EAudioSfx::SpellSmite;
			else choice.action = EAudioSfx::MeleeSwing;
		}
		if (fireball) choice.impact = EAudioSfx::SpellFireballImpact;
		else if (frost) choice.impact = EAudioSfx::SpellFrostNova;
		else if (arcane || holy) choice.impact = EAudioSfx::SpellArcaneImpact;
		else if (spell) choice.impact = EAudioSfx::SpellArcaneImpact;
		else choice.impact = EAudioSfx::MeleeHit;
		return choice;
	}
	return choice;
}

int FFootstepCadence::Update(double delta_seconds, double horizontal_speed_mps, bool b_grounded) {
	if (!b_grounded || !std::isfinite(delta_seconds) || !std::isfinite(horizontal_speed_mps)
		|| delta_seconds <= 0.0 || horizontal_speed_mps < kMinMovingSpeedMps) {
		if (!b_grounded || horizontal_speed_mps < kMinMovingSpeedMps) {
			// Keep a partial stride so stop/start doesn't double-step, but decay it slowly.
			accumulated_meters_ *= 0.5;
		}
		return 0;
	}
	const bool running = horizontal_speed_mps >= kRunSpeedThresholdMps;
	const double stride = running ? kRunStrideMeters : kWalkStrideMeters;
	accumulated_meters_ += horizontal_speed_mps * std::min(delta_seconds, 0.25);
	int steps = 0;
	while (accumulated_meters_ >= stride && steps < 2) {
		accumulated_meters_ -= stride;
		++steps;
		last_step_run_ = running;
	}
	if (accumulated_meters_ >= stride) {
		accumulated_meters_ = 0.0; // drop backlog after hitches
	}
	return steps;
}

namespace {
constexpr const char* kFootstepNames[kFootstepVariantCount] = {
	"sfx_footstep_01", "sfx_footstep_02", "sfx_footstep_03",
	"sfx_footstep_04", "sfx_footstep_05", "sfx_footstep_06",
};
}

const char* FootstepVariantName(int index) {
	return index >= 0 && index < kFootstepVariantCount ? kFootstepNames[index] : "";
}

bool IsFootstepSfx(EAudioSfx sfx) {
	return sfx == EAudioSfx::FootstepWalk || sfx == EAudioSfx::FootstepRun;
}

bool IsFootstepVariantName(std::string_view name) {
	for (const char* candidate : kFootstepNames) {
		if (name == candidate) return true;
	}
	return false;
}

FFootstepVariantPicker::FFootstepVariantPicker(std::uint32_t seed, int variant_count)
	: state_(seed), variant_count_(std::clamp(variant_count, 0, kFootstepVariantCount)) {}

FFootstepVariantPicker::FFootstepVariantPicker(FRandom random, int variant_count)
	: random_(std::move(random)), variant_count_(std::clamp(variant_count, 0, kFootstepVariantCount)) {}

void FFootstepVariantPicker::SetSeed(std::uint32_t seed) {
	random_ = nullptr;
	state_ = seed;
	previous_ = -1;
}

double FFootstepVariantPicker::Random01() {
	double value = 0.0;
	if (random_) {
		value = random_();
	} else {
		// xorshift32; zero is remapped because it is a fixed point.
		if (state_ == 0) state_ = 0x9E3779B9u;
		state_ ^= state_ << 13;
		state_ ^= state_ >> 17;
		state_ ^= state_ << 5;
		value = static_cast<double>(state_ - 1u) / 4294967295.0;
		if (value >= 1.0) value = 0.0;
	}
	if (!std::isfinite(value) || value < 0.0) return 0.0;
	if (value >= 1.0) return std::nextafter(1.0, 0.0);
	return value;
}

FFootstepChoice FFootstepVariantPicker::Next(bool running) {
	FFootstepChoice choice;
	if (variant_count_ <= 0) return choice;

	int index = 0;
	const double u = Random01();
	if (previous_ < 0 || variant_count_ == 1) {
		index = std::min(variant_count_ - 1, static_cast<int>(u * variant_count_));
	} else {
		// Choose uniformly among all variants except the previous one.
		index = std::min(variant_count_ - 2, static_cast<int>(u * (variant_count_ - 1)));
		if (index >= previous_) ++index;
	}
	previous_ = index;
	const float pitch_delta = static_cast<float>(Random01() * 2.0 - 1.0) * kPitchVariation;
	const float volume_delta = static_cast<float>(Random01() * 2.0 - 1.0) * kVolumeVariation;
	choice.index = index;
	choice.name = FootstepVariantName(index);
	choice.pitch = (running ? kRunPitch : kWalkPitch) * (1.0f + pitch_delta);
	choice.volume = (running ? kRunVolume : kWalkVolume) * (1.0f + volume_delta);
	return choice;
}

void FFootstepCadence::Reset() {
	accumulated_meters_ = 0.0;
	last_step_run_ = false;
}

} // namespace aethervale::audio
