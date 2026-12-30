#pragma once

#include <algorithm>
#include <deque>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace aethervale {

enum class ECharacterRejectDecision {
	Other,
	Retry,
	Exhausted,
	JoinFailed,
	LoadFailed,
	Ignored
};

/// Decision and timing state for retries while the previous session is still saving.
class FCharacterEnterRetry {
public:
	static constexpr int MAX_RETRIES = 5;
	static constexpr uint32_t DEFAULT_DELAY_MS = 1000;
	static constexpr uint32_t MAX_DELAY_MS = 3000;

	static bool Matches(std::string_view action, std::string_view reason) {
		return action == "enter_world" && reason == "character_saving";
	}

	/// The gateway processes messages on a connection sequentially. Remember every
	/// unanswered request, including superseded ones, until its response arrives.
	void Supersede() {
		for (FOutstandingRequest& request : outstanding_) {
			request.superseded = true;
		}
	}

	/// A manual enter-world request replaces any previous attempt.
	void Begin(int64_t character_id) {
		Cancel();
		Supersede();
		character_ = character_id;
		cancelled_ = false;
		TrackRequest(character_id);
	}

	/// A retry could not be sent; no server response will arrive for it.
	void DiscardUnsentRetry() {
		if (!outstanding_.empty() && current_sequence_.has_value()
			&& outstanding_.back().sequence == *current_sequence_) {
			outstanding_.pop_back();
		}
	}

	/// Returns true when a scheduled retry or an ongoing retry sequence was cancelled.
	bool Cancel() {
		const bool was_retrying = character_.has_value() && retries_ > 0;
		if (character_.has_value()) {
			cancelled_ = true;
		}
		character_.reset();
		current_sequence_.reset();
		pending_ = false;
		retries_ = 0;
		base_delay_ms_ = DEFAULT_DELAY_MS;
		remaining_ms_ = 0.0;
		return was_retrying;
	}

	/// Reset the current attempt, retaining responses still owed on this connection.
	void Reset() {
		Cancel();
		cancelled_ = false;
	}

	/// A new connection cannot receive responses from the previous one.
	void ClearConnection() {
		Reset();
		outstanding_.clear();
	}

	/// LoginOk ends the outstanding overlap: the gateway answers any requests sent
	/// after the successful entry with generic InWorld errors, not character rejects.
	void OnLoginOk() {
		Cancel();
		outstanding_.clear();
	}

	/// Legacy generic gateway error for a failed character load. New servers report this
	/// as CharacterActionReject with reason "character_load_failed".
	/// TODO: Remove this legacy fallback after #217.
	/// Returns true if the error belongs to a superseded request.
	bool OnEnterError() {
		if (!outstanding_.empty()) {
			const FOutstandingRequest request = outstanding_.front();
			outstanding_.pop_front();
			const bool current = current_sequence_.has_value() && *current_sequence_ == request.sequence;
			if (!current && request.superseded) {
				return true;
			}
		}
		// Final failure: cancel any retry and forget the character.
		Cancel();
		cancelled_ = true;
		return false;
	}

	size_t OutstandingCount() const { return outstanding_.size(); }

	ECharacterRejectDecision OnReject(std::string_view action, std::string_view reason,
		std::optional<double> retry_after_ms, bool connected) {
		if (action == "enter_world" && !outstanding_.empty()) {
			const FOutstandingRequest request = outstanding_.front();
			outstanding_.pop_front();
			if (!current_sequence_.has_value() || *current_sequence_ != request.sequence) {
				if (request.superseded || Matches(action, reason)) {
					return ECharacterRejectDecision::Ignored;
				}
				// Preserve the existing error for a terminal rejection after cancellation.
				if (IsLoadFailed(reason)) {
					return ECharacterRejectDecision::LoadFailed;
				}
				return IsJoinFailed(reason) ? ECharacterRejectDecision::JoinFailed : ECharacterRejectDecision::Other;
			}
			current_sequence_.reset();
			return HandleReject(action, reason, retry_after_ms, connected);
		}
		return HandleReject(action, reason, retry_after_ms, connected);
	}

private:
	ECharacterRejectDecision HandleReject(std::string_view action, std::string_view reason,
		std::optional<double> retry_after_ms, bool connected) {
		if (action == "enter_world" && IsJoinFailed(reason)) {
			// Joining the zone failed: this is terminal and is never retried automatically.
			Cancel();
			cancelled_ = true;
			return ECharacterRejectDecision::JoinFailed;
		}
		if (action == "enter_world" && IsLoadFailed(reason)) {
			// The character could not be loaded: terminal, regardless of any retry_after_ms.
			Cancel();
			cancelled_ = true;
			return ECharacterRejectDecision::LoadFailed;
		}
		if (!Matches(action, reason)) {
			if (action == "enter_world") {
				Cancel();
				cancelled_ = false;
			}
			return ECharacterRejectDecision::Other;
		}
		if (!connected) {
			Cancel();
			return ECharacterRejectDecision::Ignored;
		}
		if (!character_.has_value()) {
			if (cancelled_) {
				cancelled_ = false;
				return ECharacterRejectDecision::Ignored;
			}
			return ECharacterRejectDecision::Other;
		}
		if (pending_) {
			return ECharacterRejectDecision::Ignored;
		}
		if (retries_ >= MAX_RETRIES) {
			Cancel();
			cancelled_ = false;
			return ECharacterRejectDecision::Exhausted;
		}
		if (retries_ == 0) {
			base_delay_ms_ = DEFAULT_DELAY_MS;
			if (retry_after_ms.has_value() && std::isfinite(*retry_after_ms)
				&& *retry_after_ms >= 0.0 && *retry_after_ms <= 4294967295.0
				&& std::floor(*retry_after_ms) == *retry_after_ms) {
				base_delay_ms_ = static_cast<uint32_t>(*retry_after_ms);
			}
		}
		double delay = static_cast<double>(base_delay_ms_);
		for (int i = 0; i < retries_; ++i) {
			delay *= 1.5;
		}
		remaining_ms_ = std::min(delay, static_cast<double>(MAX_DELAY_MS));
		pending_ = true;
		++retries_;
		return ECharacterRejectDecision::Retry;
	}

public:
	/// Advances the timer and returns the character to resend, if the retry is due.
	std::optional<int64_t> Advance(double delta_ms, bool connected) {
		if (!connected) {
			Cancel();
			return std::nullopt;
		}
		if (!pending_ || !character_.has_value()) {
			return std::nullopt;
		}
		if (std::isfinite(delta_ms) && delta_ms > 0.0) {
			remaining_ms_ -= delta_ms;
		}
		if (remaining_ms_ > 0.0) {
			return std::nullopt;
		}
		pending_ = false;
		remaining_ms_ = 0.0;
		TrackRequest(*character_);
		return character_;
	}

public:
	bool IsPending() const { return pending_; }
	int RetryCount() const { return retries_; }
	double RemainingMs() const { return remaining_ms_; }
	std::optional<int64_t> Character() const { return character_; }

private:
	static bool IsJoinFailed(std::string_view reason) { return reason == "zone_join_failed"; }
	static bool IsLoadFailed(std::string_view reason) { return reason == "character_load_failed"; }

	struct FOutstandingRequest {
		uint64_t sequence = 0;
		int64_t character_id = 0;
		bool superseded = false;
	};

	void TrackRequest(int64_t character_id) {
		const uint64_t sequence = ++next_sequence_;
		outstanding_.push_back(FOutstandingRequest{sequence, character_id, false});
		current_sequence_ = sequence;
	}

	std::deque<FOutstandingRequest> outstanding_;
	uint64_t next_sequence_ = 0;
	std::optional<uint64_t> current_sequence_;
	std::optional<int64_t> character_;
	bool pending_ = false;
	bool cancelled_ = false;
	int retries_ = 0;
	uint32_t base_delay_ms_ = DEFAULT_DELAY_MS;
	double remaining_ms_ = 0.0;
};

} // namespace aethervale
