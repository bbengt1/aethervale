#pragma once

// Milestone 19.1 item 1 (ADR-0022 section 2): WoW-style NPC interaction.
//
// Friendly NPCs (quest givers and vendors) are talked to by right-clicking them,
// or by pressing E while that NPC is the current target. Walking up to an NPC no
// longer interacts or shows a prompt by itself.
//
// Plain C++20 with no Unreal dependency, so the same decision logic is covered by
// the standalone "UE Core C++ & Python" job and by the UE automation tests.

#include <cmath>
#include <cstdint>
#include <string>

namespace aethervale::interaction {

/** Same radius as the server's INTERACT_RANGE for friendly NPCs (meters, planar). */
inline constexpr double kNpcInteractRangeMeters = 5.0;
/** Server LOOT_PICKUP_RANGE and PORTAL_INTERACT_RANGE (meters, planar). */
inline constexpr double kLootPickupRangeMeters = 5.0;
inline constexpr double kPortalInteractRangeMeters = 4.5;

/** Right-click travel (screen px) at or below which a press/release counts as a click, not a camera drag. */
inline constexpr double kRightClickDragTolerancePx = 8.0;

enum class EInteractDecision : std::uint8_t {
	/** Not an NPC interaction: the caller keeps its existing loot / portal / world-object behavior. */
	None,
	/** Talk to / browse the NPC. */
	Interact,
	/** The NPC is targeted but out of range: show "too far away" and send nothing. */
	TooFarAway,
};

/** With nothing targeted, E focuses the nearest usable thing within this distance (meters). */
inline constexpr double kFocusRangeMeters = 5.0;

/** What pressing E does. */
enum class EKeyPressAction : std::uint8_t {
	Nothing,
	/** Interact with the current target (NPC or world object). */
	Interact,
	/** Current target is usable but out of range: show "too far away". */
	TooFarAway,
	/** Nothing targeted: make the nearest usable thing within 5 m the current target, without interacting. */
	FocusNearest,
};

struct FKeyPressInput {
	bool bHasTarget = false;
	/** The current target is a living friendly NPC or a usable world object. */
	bool bTargetUsable = false;
	double TargetDistanceMeters = 0.0;
	double TargetRangeMeters = kNpcInteractRangeMeters;
	bool bUsableWithinFocusRange = false;
};

/**
 * E pressed (or the prompt's [E] button).
 * With a target set, E only ever acts on that target: interact, too far away, or nothing if the
 * target is not usable (mob, other player, occupied seat). It never falls back to proximity.
 * With nothing targeted, E (and F, which behaves exactly like E) never interacts: it focuses the
 * nearest usable thing within 5 m (friendly NPC, seat, gate, harvest node, crafting station, loot
 * drop or portal), and a second press (now with that target set) interacts. If nothing usable is
 * within 5 m, the press does nothing.
 */
inline EKeyPressAction DecideKeyPress(const FKeyPressInput& In) {
	if (In.bHasTarget) {
		if (!In.bTargetUsable) {
			return EKeyPressAction::Nothing;
		}
		return In.TargetDistanceMeters <= In.TargetRangeMeters ? EKeyPressAction::Interact : EKeyPressAction::TooFarAway;
	}
	if (In.bUsableWithinFocusRange) {
		return EKeyPressAction::FocusNearest;
	}
	return EKeyPressAction::Nothing;
}

/** True when the planar distance is within the NPC interact range (inclusive, like the server). */
inline bool IsWithinNpcInteractRange(double DistanceMeters) {
	return DistanceMeters <= kNpcInteractRangeMeters;
}

/**
 * E pressed (or the prompt's [E] button).
 * bTargetIsFriendlyNpc: the current target exists, is alive, and is a quest giver or vendor.
 * Proximity to any NPC is deliberately not an input: no target means no NPC interaction.
 */
inline EInteractDecision DecideKeyInteract(bool bHasTarget, bool bTargetIsFriendlyNpc, double TargetDistanceMeters) {
	if (!bHasTarget || !bTargetIsFriendlyNpc) {
		return EInteractDecision::None;
	}
	return IsWithinNpcInteractRange(TargetDistanceMeters) ? EInteractDecision::Interact : EInteractDecision::TooFarAway;
}

/**
 * World objects (seats, gates/doors, harvest nodes, crafting stations), per the Architect's M19.1 ruling:
 * right-click without drag, or E while the object is the current target. Each object keeps its own
 * server-matching range (2.5 m seat/harvest, 3.0 m door, 4.0 m crafting station).
 * bObjectInteractable: the object can currently be used (seat free or own, harvest node ready, ...).
 */
inline EInteractDecision DecideObjectInteract(bool bHasObject, bool bObjectInteractable, double DistanceMeters, double RangeMeters) {
	if (!bHasObject || !bObjectInteractable) {
		return EInteractDecision::None;
	}
	return DistanceMeters <= RangeMeters ? EInteractDecision::Interact : EInteractDecision::TooFarAway;
}

/** Planar ground distance in wire coordinates, which are Y-up meters (ground plane is X/Z). */
inline double PlanarDistanceXZ(double Ax, double Az, double Bx, double Bz) {
	const double Dx = Ax - Bx;
	const double Dz = Az - Bz;
	return std::sqrt(Dx * Dx + Dz * Dz);
}

/**
 * Right-click released.
 * bClickedFriendlyNpc: the entity picked under the cursor is a living quest giver or vendor.
 * A right-click that hit nothing, or hit something that is not a friendly NPC, decides None
 * (right-click keeps steering the camera and does not change the target).
 */
inline EInteractDecision DecideRightClickInteract(bool bClickedFriendlyNpc, double ClickedDistanceMeters) {
	if (!bClickedFriendlyNpc) {
		return EInteractDecision::None;
	}
	return IsWithinNpcInteractRange(ClickedDistanceMeters) ? EInteractDecision::Interact : EInteractDecision::TooFarAway;
}

/** True when a right-click press/release moved no more than the drag tolerance (a click, not a drag). */
inline bool IsRightClickNotDrag(double PressX, double PressY, double ReleaseX, double ReleaseY) {
	const double Dx = ReleaseX - PressX;
	const double Dy = ReleaseY - PressY;
	return Dx * Dx + Dy * Dy <= kRightClickDragTolerancePx * kRightClickDragTolerancePx;
}

/**
 * The proximity prompt for friendly NPCs ("Talk to X (Quests)" / "Browse X (Vendor)") is removed.
 * Always false; kept as a named rule so tests pin the behavior.
 */
inline bool ShouldShowFriendlyNpcProximityPrompt(bool /*bFriendlyNpcWithinRange*/) {
	return false;
}

/**
 * HUD interaction prompt. Only the currently targeted/selected thing shows one, and only if it is
 * usable. Proximity alone never shows a prompt. Every prompt names [E]; F is a silent alias.
 * Action is the action text, optionally already prefixed with "[E] ".
 */
inline bool ShouldShowSelectedPrompt(bool bSelected, bool bUsable) {
	return bSelected && bUsable;
}

inline std::string BuildSelectedPrompt(bool bSelected, bool bUsable, const std::string& Action) {
	if (!ShouldShowSelectedPrompt(bSelected, bUsable) || Action.empty()) {
		return std::string();
	}
	return Action.rfind("[E] ", 0) == 0 ? Action : "[E] " + Action;
}

}  // namespace aethervale::interaction
