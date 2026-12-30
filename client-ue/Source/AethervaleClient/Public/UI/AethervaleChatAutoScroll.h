#pragma once

#include "CoreMinimal.h"

/**
 * Issue #178: pure decision logic for chat auto-scroll ("tailing").
 *
 * Standard MMO behaviour:
 *  - While the reader is at (or within a small threshold of) the bottom, new lines keep the
 *    view pinned to the newest line.
 *  - If the reader scrolled up to read history, new lines never yank the view down; instead a
 *    "New messages" marker is offered. Scrolling back to the bottom (or clicking the marker)
 *    resumes tailing and hides the marker.
 *
 * Kept free of Slate types so it can be unit tested without a rendered window.
 */
struct FAethervaleChatScrollState
{
	/** Reader is following the newest line. */
	bool bPinnedToBottom = true;
	/** Visible lines arrived while the reader was scrolled up. */
	bool bHasUnseenMessages = false;
};

namespace AethervaleChatAutoScroll
{
	/** Slate units above the bottom that still count as "at the bottom" (well under one chat line). */
	inline constexpr float DefaultBottomThreshold = 6.0f;

	/** True when ScrollOffset is within Threshold of the end of the scrollable range. */
	inline bool IsAtBottom(float ScrollOffset, float ScrollOffsetOfEnd, float Threshold = DefaultBottomThreshold)
	{
		// Nothing to scroll (content fits, or not laid out yet): treat as bottom.
		if (ScrollOffsetOfEnd <= 0.0f)
		{
			return true;
		}
		return (ScrollOffsetOfEnd - ScrollOffset) <= FMath::Max(Threshold, 0.0f);
	}

	/** The reader moved the view (mouse wheel, scroll bar, touch). */
	inline void OnUserScrolled(FAethervaleChatScrollState& State, float ScrollOffset, float ScrollOffsetOfEnd,
		float Threshold = DefaultBottomThreshold)
	{
		if (IsAtBottom(ScrollOffset, ScrollOffsetOfEnd, Threshold))
		{
			State.bPinnedToBottom = true;
			State.bHasUnseenMessages = false;
		}
		else
		{
			State.bPinnedToBottom = false;
		}
	}

	/**
	 * A line became visible in the active tab (appended, or a replaced line such as
	 * "Lyra is thinking..." -> the reply). Returns true when the view should follow to the end.
	 */
	inline bool OnVisibleLineChanged(FAethervaleChatScrollState& State)
	{
		if (State.bPinnedToBottom)
		{
			State.bHasUnseenMessages = false;
			return true;
		}
		State.bHasUnseenMessages = true;
		return false;
	}

	/** The reader clicked the "New messages" marker (or the view was reset, e.g. tab switch). */
	inline void JumpToBottom(FAethervaleChatScrollState& State)
	{
		State.bPinnedToBottom = true;
		State.bHasUnseenMessages = false;
	}

	/** Whether the clickable "New messages" marker should be shown. */
	inline bool ShouldShowNewMessagesMarker(const FAethervaleChatScrollState& State)
	{
		return !State.bPinnedToBottom && State.bHasUnseenMessages;
	}

	/**
	 * Per-frame check, after layout. While pinned, follow whenever the view is not at the bottom:
	 * covers ScrollToEnd being consumed before the new line was laid out, and a wrapped line
	 * growing taller after it was added. Never follows while the reader is scrolled up.
	 */
	inline bool ShouldScrollToEndAfterLayout(const FAethervaleChatScrollState& State, float ScrollOffset,
		float ScrollOffsetOfEnd, float Threshold = DefaultBottomThreshold)
	{
		return State.bPinnedToBottom && !IsAtBottom(ScrollOffset, ScrollOffsetOfEnd, Threshold);
	}

	/**
	 * Scroll offset that keeps the same text in view after the oldest lines were trimmed at the
	 * history cap: the content above the view shrank by TrimmedHeight, so move up by that much.
	 */
	inline float OffsetAfterTrim(float ScrollOffset, float TrimmedHeight)
	{
		return FMath::Max(ScrollOffset - FMath::Max(TrimmedHeight, 0.0f), 0.0f);
	}

}
