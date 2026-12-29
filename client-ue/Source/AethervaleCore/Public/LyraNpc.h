#pragma once

// Side quest 21 (ADR-0021): AI-voiced Ranger Lyra, client-side logic.
//
// Plain C++20 with no Unreal dependency, so the same code is covered by the
// standalone "UE Core C++ & Python" job and by the UE automation tests.
//
// Protocol decode for the v10 messages lives ONLY in this file pair
// (LyraNpc.h / LyraNpc.cpp): the private NPC ChatBroadcast (channel "npc",
// with utterance_id) and the NpcVoice chunk message. If the protocol PR
// changes a field name or type, only DecodeNpcVoiceChunk / ReadUtteranceId
// need to change.

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "AethervaleCoreExport.h"

namespace aethervale::lyra
{
	/** Ranger Lyra, Zone 2 (build_zone_2_npcs). */
	inline constexpr std::int64_t kLyraEntityId = 1000100;
	inline constexpr const char* kLyraName = "Ranger Lyra";
	inline constexpr int kTalkMaxChars = 200;
	inline constexpr double kTalkRangeMeters = 5.0;
	inline constexpr std::size_t NPC_VOICE_MAX_CHUNK_BYTES = 8192;
	inline constexpr int NPC_VOICE_SAMPLE_RATE = 24000;
	/** Audio that has not started within this time after the text reply is given up (ADR-0021 TTS budget). */
	inline constexpr double NPC_VOICE_TTS_BUDGET_SECS = 3.0;
	/** Client wait for the first audio chunk: the server's 3 s budget plus 1 s of margin for pacing and jitter. */
	inline constexpr double kVoiceFirstChunkWaitSec = 4.0;
	/** Local "thinking" line is cleared if no reply arrives within this time (answer dropped / lost). */
	inline constexpr double kThinkingTimeoutSec = 8.0;
	inline constexpr int NPC_VOICE_JITTER_CHUNKS = 2;
	inline constexpr double NPC_VOICE_MAX_UTTERANCE_SECS = 20.0;

	inline constexpr const char* kThinkingText = "Lyra is thinking\u2026";
	inline constexpr const char* kOutOfRangeHint = "You need to be near Ranger Lyra to talk to him.";

	/** Ground-plane distance in wire coordinates, which are Y-up: uses X and Z, like the server's planar_distance. */
	inline double PlanarDistanceXZ(double Ax, double Az, double Bx, double Bz)
	{
		const double Dx = Ax - Bx;
		const double Dz = Az - Bz;
		return Dx * Dx + Dz * Dz > 0.0 ? std::sqrt(Dx * Dx + Dz * Dz) : 0.0;
	}

	// ---------------------------------------------------------------- /talk

	/** True for "/talk", "/talk ...", "/lyra", "/lyra ..." (case-insensitive command word). */
	AETHERVALECORE_API bool IsTalkCommand(const std::string& Text);

	struct FTalkInput
	{
		bool bIsTalk = false;
		/** Text after the command word, trimmed. */
		std::string Message;
		/** Trimmed message length in Unicode code points. */
		int MessageChars = 0;
		bool bTooLong = false;
		bool bEmpty = false;
	};
	AETHERVALECORE_API FTalkInput ParseTalk(const std::string& Text);

	/**
	 * Chat-box rule: when the (leading-whitespace-trimmed) text starts with /talk or /lyra,
	 * the whole input is limited to 200 characters. Returns the input unchanged otherwise.
	 */
	AETHERVALECORE_API std::string ClampChatInput(const std::string& Text);
	AETHERVALECORE_API int CountCodePoints(const std::string& Utf8);

	// ---------------------------------------------------------------- protocol decode (isolated)

	enum class EVoiceCodec : std::uint8_t { Opus, Pcm16, Unknown };

	struct FNpcVoiceChunk
	{
		std::int64_t npc_entity_id = 0;
		std::uint64_t utterance_id = 0;
		EVoiceCodec codec = EVoiceCodec::Unknown;
		std::string codec_name;
		int sample_rate = NPC_VOICE_SAMPLE_RATE;
		int chunk_index = 0;
		bool final_chunk = false;
		std::vector<std::uint8_t> audio;
	};

	/**
	 * Minimal JSON reader for flat protocol messages. Numbers are read from their
	 * literal text so 64-bit utterance ids above 2^53 are exact.
	 */
	struct FJsonFlat
	{
		std::map<std::string, std::string> Strings;
		std::map<std::string, std::string> Numbers; // raw literal
		std::map<std::string, bool> Bools;
		bool bValid = false;
	};
	AETHERVALECORE_API FJsonFlat ParseFlatJson(const std::string& Json);
	AETHERVALECORE_API bool DecodeBase64(const std::string& In, std::vector<std::uint8_t>& Out);

	/** Reads utterance_id from a parsed message. Returns false when absent or malformed. */
	AETHERVALECORE_API bool ReadUtteranceId(const FJsonFlat& Msg, std::uint64_t& Out);

	enum class EVoiceDecode : std::uint8_t { Ok, NotNpcVoice, Malformed, TooLarge, UnknownCodec, UnsupportedSampleRate };
	/** Decodes a server payload as NpcVoice. */
	AETHERVALECORE_API EVoiceDecode DecodeNpcVoiceChunk(const std::string& Json, FNpcVoiceChunk& Out);
	/**
	 * protocol v10 opus payload: one or more [u16 LE length N][N bytes Opus packet] records,
	 * packed back to back. False for N = 0, a length past the end, a partial record or no records.
	 */
	AETHERVALECORE_API bool ValidateOpusRecords(const std::vector<std::uint8_t>& Bytes);
	inline constexpr double kVoiceEndTimeoutSec = 2.0;
	inline constexpr double NPC_VOICE_END_TIMEOUT_SECS = kVoiceEndTimeoutSec;
	/** Architect rule: server may stop mid-stream without final (NPC_VOICE_STALL_SECS = 1.0). */
	inline constexpr double NPC_VOICE_STALL_SECS = 1.0;

	/**
	 * Client behavior rule 3 (protocol v10): an utterance that has not completed ends when
	 * NPC_VOICE_END_TIMEOUT_SECS (2.0 s) pass after the LAST RECEIVED chunk. bComplete is true
	 * once the final chunk has been received and every chunk up to it decoded.
	 */
	AETHERVALECORE_API bool IsVoiceEndTimedOut(double Now, double LastChunkTime, bool bComplete);

	// ---------------------------------------------------------------- chunk assembly

	/**
	 * Collects the chunks of one utterance, reorders them by chunk_index and
	 * releases decoded PCM (int16 mono) for streaming playback.
	 */
	class AETHERVALECORE_API FVoiceAssembler
	{
	public:
		enum class EAdd : std::uint8_t { Accepted, Duplicate, Rejected };

		void Begin(std::uint64_t UtteranceId, EVoiceCodec Codec, int SampleRate);
		EAdd Add(const FNpcVoiceChunk& Chunk);
		/** Decodes every chunk that is now contiguous from the next expected index. Appends int16 samples to OutPcm. */
		void DrainReady(std::vector<std::int16_t>& OutPcm);
		/** Maximum buffered chunks ahead of the next index to play; more fails the utterance. */
		static constexpr int kMaxBufferedAhead = 16;
		/** True once playback may start: jitter buffer filled (NPC_VOICE_JITTER_CHUNKS) or the final chunk is in. */
		bool ShouldStart() const;
		/** True when the final chunk has been decoded and everything is drained. */
		bool IsComplete() const;
		bool HasFailed() const { return bFailed; }
		bool IsFinalReceived() const { return bFinalSeen; }
		std::uint64_t GetUtteranceId() const { return Id; }
		EVoiceCodec GetCodec() const { return Codec; }
		int GetSampleRate() const { return SampleRate; }
		int GetChunksReceived() const { return static_cast<int>(Chunks.size()) + NextIndex; }
		int GetNextIndex() const { return NextIndex; }
		double GetDecodedSeconds() const { return SampleRate > 0 ? static_cast<double>(DecodedSamples) / SampleRate : 0.0; }
		/** Next in-order encoded chunk (used by the UE Opus decoder). Returns false when the next index is missing. */
		bool PopReadyEncoded(std::vector<std::uint8_t>& OutBytes);
		void NoteDecodedSamples(std::int64_t N) { DecodedSamples += N; }
		void MarkFailed() { bFailed = true; }
		/** Test hook / pcm16 path: decode one contiguous encoded buffer. */
		static bool DecodeChunk(EVoiceCodec Codec, const std::vector<std::uint8_t>& Bytes, std::vector<std::int16_t>& OutPcm);

	private:
		std::uint64_t Id = 0;
		EVoiceCodec Codec = EVoiceCodec::Unknown;
		int SampleRate = NPC_VOICE_SAMPLE_RATE;
		int NextIndex = 0;
		int FinalIndex = -1;
		bool bFinalSeen = false;
		bool bFailed = false;
		std::int64_t DecodedSamples = 0;
		std::map<int, std::vector<std::uint8_t>> Chunks;
	};

	// ---------------------------------------------------------------- conversation state

	enum class EChatKind : std::uint8_t { Thinking, Reply, Hint };

	struct FChatOut
	{
		EChatKind Kind = EChatKind::Reply;
		std::string Line;
	};

	/**
	 * Tracks one player's conversation with Lyra: the local thinking line, the
	 * private reply, the speech bubble timer and the audio lifetime rules.
	 * Pure state; the UE layer renders what it reports.
	 */
	class AETHERVALECORE_API FLyraConversation
	{
	public:
		/** The player submitted /talk. bLyraFartherThan5m adds the friendly local hint (the text is still sent). */
		void OnTalkSent(double Now, bool bLyraFartherThan5m, std::vector<FChatOut>& Out);

		/**
		 * A ChatBroadcast arrived. Returns true when it was consumed as a Lyra line
		 * (thinking or reply) and OutLine holds the formatted chat line.
		 * bReplaceThinking asks the UI to replace the pending thinking line.
		 */
		bool OnChatBroadcast(double Now, const std::string& Channel, std::int64_t FromEntityId, const std::string& FromName,
			const std::string& Text, bool bHasUtteranceId, std::uint64_t UtteranceId, FChatOut& OutLine, bool& bReplaceThinking);

		/** Formats a Lyra reply as the NPC-colored chat line. */
		static std::string FormatReplyLine(const std::string& FromName, const std::string& Text);
		static std::string FormatThinkingLine();
		static bool IsThinkingText(const std::string& Text);

		/** True if a chunk for this utterance should be accepted (known, current, not expired). */
		bool AcceptsAudioFor(std::uint64_t UtteranceId) const;

		/** Periodic checks. Sets bStopAudio when playback must stop; bHideBubble when the bubble expired. */
		void Tick(double Now, double DistanceToLyraMeters, bool bLyraPresent, bool bAudioPlaying, bool bAudioFinished,
			bool& bStopAudio, bool& bHideBubble);

		/** Zone change, logout or disconnect: clears everything. */
		void Reset();

		bool IsWaiting() const { return bWaiting; }
		bool IsThinkingShown() const { return bThinkingShown; }
		bool HasReply() const { return bHasReply; }
		const std::string& GetReplyText() const { return ReplyText; }
		std::uint64_t GetUtteranceId() const { return UtteranceId; }
		bool HasUtteranceId() const { return bHasUtterance; }
		bool IsBubbleVisible() const { return bBubbleVisible; }
		void HideBubble() { bBubbleVisible = false; }
		bool IsAudioAllowed() const { return bAudioAllowed; }
		void StopAudioAllowed() { bAudioAllowed = false; }
		double GetReplyTime() const { return ReplyTime; }
		bool IsAudioStarted() const { return bAudioStarted; }
		void MarkAudioStarted() { bAudioStarted = true; }
		/** Any chunk of the current utterance arrived; the first-chunk wait no longer applies. */
		void MarkFirstChunkReceived() { bFirstChunkReceived = true; }
		bool IsFirstChunkReceived() const { return bFirstChunkReceived; }

		/** Bubble display time from the reply length. */
		static double BubbleSecondsFor(const std::string& Text);

	private:
		bool bWaiting = false;
		bool bThinkingShown = false;
		double TalkTime = 0.0;
		bool bHasReply = false;
		std::string ReplyText;
		bool bHasUtterance = false;
		std::uint64_t UtteranceId = 0;
		double ReplyTime = 0.0;
		bool bBubbleVisible = false;
		double BubbleUntil = 0.0;
		bool bAudioAllowed = false;
		bool bAudioStarted = false;
		bool bFirstChunkReceived = false;
	};
}
