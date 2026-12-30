#pragma once

// Milestone 19.1 item 5 (ADR-0022 section 6): quest givers and vendors stand idle by default
// and only play talking gestures while engaged with the local player.
//
// Plain C++20 with no Unreal dependency, so the same state machine is covered by the
// standalone "UE Core C++ & Python" job and by the UE automation tests.

#include "LyraNpc.h"

namespace aethervale::npctalk {

/** What this client knows about one friendly NPC this frame. All of it is local to this player. */
struct FNpcTalkInputs {
	/** This NPC is the one the local player opened a quest dialog / vendor panel with (InteractingNpcId). */
	bool bDialogInteraction = false;
	/** Lyra only: the local player sent /talk and is waiting for her reply ("thinking"). */
	bool bLyraAwaitingReply = false;
	/** Lyra only: her reply speech bubble is showing. */
	bool bLyraBubbleVisible = false;
	/** Lyra only: her voiced reply is playing. */
	bool bLyraVoicePlaying = false;
};

enum class ENpcTalkState {
	Idle,
	Talking,
};

/** True while the NPC is engaged with the local player. */
inline bool IsEngagedWithLocalPlayer(const FNpcTalkInputs& In) {
	return In.bDialogInteraction || In.bLyraAwaitingReply || In.bLyraBubbleVisible || In.bLyraVoicePlaying;
}

inline ENpcTalkState EvaluateTalkState(const FNpcTalkInputs& In) {
	return IsEngagedWithLocalPlayer(In) ? ENpcTalkState::Talking : ENpcTalkState::Idle;
}

/** Talking gesture loop plays only in the Talking state. */
inline bool ShouldPlayTalkingLoop(ENpcTalkState State) {
	return State == ENpcTalkState::Talking;
}

/**
 * Facing transitions. The NPC faces the local player while talking and returns to its home
 * facing when the conversation ends. Dialog interactions already drive facing through
 * BeginNpcInteraction / EndNpcInteraction, so this only adds facing for Lyra /talk.
 */
struct FTalkFacingTransition {
	bool bBeginFacing = false;
	bool bEndFacing = false;
};

inline FTalkFacingTransition ComputeFacingTransition(bool bWasTalkingForLyra, bool bIsTalkingForLyra, bool bDialogInteraction) {
	FTalkFacingTransition Out;
	if (!bWasTalkingForLyra && bIsTalkingForLyra && !bDialogInteraction) {
		Out.bBeginFacing = true;
	}
	// Do not end facing if a dialog interaction with the same NPC is still active.
	if (bWasTalkingForLyra && !bIsTalkingForLyra && !bDialogInteraction) {
		Out.bEndFacing = true;
	}
	return Out;
}

/**
 * Facing for every friendly NPC engaged with the local player (Aldric, Mara, Bram and Lyra):
 * quest or vendor dialog open, or Lyra's /talk. Ends when the NPC is no longer engaged.
 */
enum class EFacingAction {
	None,
	Begin,
	Update,
	End,
};

inline EFacingAction DecideNpcFacing(bool bEngaged, bool bWasEngaged, bool bIsFacingTarget) {
	if (bEngaged) {
		return bIsFacingTarget ? EFacingAction::Update : EFacingAction::Begin;
	}
	if (bWasEngaged || bIsFacingTarget) {
		return EFacingAction::End;
	}
	return EFacingAction::None;
}

/** Server INTERACT_RANGE, on the wire X/Z ground plane (wire coordinates are Y-up). */
inline bool IsWithinTalkRange(double PlayerX, double PlayerZ, double NpcX, double NpcZ) {
	return aethervale::lyra::PlanarDistanceXZ(PlayerX, PlayerZ, NpcX, NpcZ) <= 5.0;
}

}  // namespace aethervale::npctalk
