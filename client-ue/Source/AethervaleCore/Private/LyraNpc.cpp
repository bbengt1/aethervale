#include "LyraNpc.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace aethervale::lyra
{
	namespace
	{
		std::string TrimCopy(const std::string& S)
		{
			std::size_t B = 0;
			std::size_t E = S.size();
			while (B < E && std::isspace(static_cast<unsigned char>(S[B]))) { ++B; }
			while (E > B && std::isspace(static_cast<unsigned char>(S[E - 1]))) { --E; }
			return S.substr(B, E - B);
		}

		std::string Lower(std::string S)
		{
			for (char& C : S) { C = static_cast<char>(std::tolower(static_cast<unsigned char>(C))); }
			return S;
		}

		bool IsCommandWord(const std::string& Word)
		{
			const std::string W = Lower(Word);
			return W == "/talk" || W == "/lyra";
		}

		/** Byte offset after N code points (or end). */
		std::size_t OffsetAfterCodePoints(const std::string& S, int N)
		{
			int Count = 0;
			std::size_t I = 0;
			while (I < S.size() && Count < N)
			{
				const unsigned char C = static_cast<unsigned char>(S[I]);
				std::size_t Len = 1;
				if ((C & 0xE0) == 0xC0) { Len = 2; }
				else if ((C & 0xF0) == 0xE0) { Len = 3; }
				else if ((C & 0xF8) == 0xF0) { Len = 4; }
				I = std::min(S.size(), I + Len);
				++Count;
			}
			return I;
		}
	}

	int CountCodePoints(const std::string& S)
	{
		int Count = 0;
		for (unsigned char C : S)
		{
			if ((C & 0xC0) != 0x80) { ++Count; }
		}
		return Count;
	}

	bool IsTalkCommand(const std::string& Text)
	{
		const std::string T = TrimCopy(Text);
		const std::size_t Sp = T.find_first_of(" \t");
		return IsCommandWord(Sp == std::string::npos ? T : T.substr(0, Sp));
	}

	FTalkInput ParseTalk(const std::string& Text)
	{
		FTalkInput R;
		const std::string T = TrimCopy(Text);
		const std::size_t Sp = T.find_first_of(" \t");
		const std::string Word = Sp == std::string::npos ? T : T.substr(0, Sp);
		if (!IsCommandWord(Word))
		{
			return R;
		}
		R.bIsTalk = true;
		R.Message = Sp == std::string::npos ? std::string() : TrimCopy(T.substr(Sp + 1));
		R.MessageChars = CountCodePoints(R.Message);
		R.bEmpty = R.Message.empty();
		R.bTooLong = R.MessageChars > kTalkMaxChars;
		return R;
	}

	std::string ClampChatInput(const std::string& Text)
	{
		// The 200-character cap applies to the /talk (or /lyra) text itself, counted in
		// Unicode characters like the server (question.chars().count()). Normal chat keeps its own limit.
		std::size_t B = 0;
		while (B < Text.size() && std::isspace(static_cast<unsigned char>(Text[B]))) { ++B; }
		std::size_t W = B;
		while (W < Text.size() && !std::isspace(static_cast<unsigned char>(Text[W]))) { ++W; }
		if (!IsCommandWord(Text.substr(B, W - B)))
		{
			return Text;
		}
		std::size_t M = W;
		while (M < Text.size() && std::isspace(static_cast<unsigned char>(Text[M]))) { ++M; }
		std::string Msg = Text.substr(M);
		// The server trims the question before counting (parse_talk trims), so trailing spaces do not count.
		const std::size_t End = Msg.find_last_not_of(" \t\r\n");
		Msg = End == std::string::npos ? std::string() : Msg.substr(0, End + 1);
		if (CountCodePoints(Msg) <= kTalkMaxChars)
		{
			return Text;
		}
		return Text.substr(0, M + OffsetAfterCodePoints(Msg, kTalkMaxChars));
	}

	// ------------------------------------------------------------ JSON

	FJsonFlat ParseFlatJson(const std::string& J)
	{
		FJsonFlat Out;
		std::size_t I = 0;
		auto SkipWs = [&]() { while (I < J.size() && std::isspace(static_cast<unsigned char>(J[I]))) { ++I; } };
		auto ParseString = [&](std::string& S) -> bool
		{
			if (I >= J.size() || J[I] != '"') { return false; }
			++I;
			while (I < J.size())
			{
				const char C = J[I++];
				if (C == '"') { return true; }
				if (C == '\\')
				{
					if (I >= J.size()) { return false; }
					const char E = J[I++];
					switch (E)
					{
					case 'n': S += '\n'; break;
					case 't': S += '\t'; break;
					case 'r': S += '\r'; break;
					case 'b': S += '\b'; break;
					case 'f': S += '\f'; break;
					case 'u':
					{
						if (I + 4 > J.size()) { return false; }
						unsigned Code = static_cast<unsigned>(std::strtoul(J.substr(I, 4).c_str(), nullptr, 16));
						I += 4;
						if (Code >= 0xD800 && Code <= 0xDBFF && I + 6 <= J.size() && J[I] == '\\' && J[I + 1] == 'u')
						{
							const unsigned Low = static_cast<unsigned>(std::strtoul(J.substr(I + 2, 4).c_str(), nullptr, 16));
							if (Low >= 0xDC00 && Low <= 0xDFFF)
							{
								Code = 0x10000 + ((Code - 0xD800) << 10) + (Low - 0xDC00);
								I += 6;
							}
						}
						if (Code < 0x80) { S += static_cast<char>(Code); }
						else if (Code < 0x800)
						{
							S += static_cast<char>(0xC0 | (Code >> 6));
							S += static_cast<char>(0x80 | (Code & 0x3F));
						}
						else if (Code < 0x10000)
						{
							S += static_cast<char>(0xE0 | (Code >> 12));
							S += static_cast<char>(0x80 | ((Code >> 6) & 0x3F));
							S += static_cast<char>(0x80 | (Code & 0x3F));
						}
						else
						{
							S += static_cast<char>(0xF0 | (Code >> 18));
							S += static_cast<char>(0x80 | ((Code >> 12) & 0x3F));
							S += static_cast<char>(0x80 | ((Code >> 6) & 0x3F));
							S += static_cast<char>(0x80 | (Code & 0x3F));
						}
						break;
					}
					default: S += E; break;
					}
				}
				else
				{
					S += C;
				}
			}
			return false;
		};
		// Skips a nested value (object/array) without interpreting it.
		auto SkipNested = [&]() -> bool
		{
			int Depth = 0;
			while (I < J.size())
			{
				const char C = J[I];
				if (C == '"')
				{
					std::string Tmp;
					if (!ParseString(Tmp)) { return false; }
					continue;
				}
				++I;
				if (C == '{' || C == '[') { ++Depth; }
				else if (C == '}' || C == ']')
				{
					--Depth;
					if (Depth == 0) { return true; }
				}
			}
			return false;
		};

		SkipWs();
		if (I >= J.size() || J[I] != '{') { return Out; }
		++I;
		SkipWs();
		if (I < J.size() && J[I] == '}') { Out.bValid = true; return Out; }
		while (I < J.size())
		{
			SkipWs();
			std::string Key;
			if (!ParseString(Key)) { return Out; }
			SkipWs();
			if (I >= J.size() || J[I] != ':') { return Out; }
			++I;
			SkipWs();
			if (I >= J.size()) { return Out; }
			const char C = J[I];
			if (C == '"')
			{
				std::string V;
				if (!ParseString(V)) { return Out; }
				Out.Strings[Key] = V;
			}
			else if (C == '{' || C == '[')
			{
				if (!SkipNested()) { return Out; }
			}
			else if (J.compare(I, 4, "true") == 0) { Out.Bools[Key] = true; I += 4; }
			else if (J.compare(I, 5, "false") == 0) { Out.Bools[Key] = false; I += 5; }
			else if (J.compare(I, 4, "null") == 0) { I += 4; }
			else
			{
				const std::size_t Start = I;
				while (I < J.size() && (std::isdigit(static_cast<unsigned char>(J[I])) || J[I] == '-' || J[I] == '+' || J[I] == '.' || J[I] == 'e' || J[I] == 'E')) { ++I; }
				if (I == Start) { return Out; }
				Out.Numbers[Key] = J.substr(Start, I - Start);
			}
			SkipWs();
			if (I < J.size() && J[I] == ',') { ++I; continue; }
			if (I < J.size() && J[I] == '}') { Out.bValid = true; return Out; }
			return Out;
		}
		return Out;
	}

	bool DecodeBase64(const std::string& In, std::vector<std::uint8_t>& Out)
	{
		Out.clear();
		auto Val = [](char C) -> int
		{
			if (C >= 'A' && C <= 'Z') { return C - 'A'; }
			if (C >= 'a' && C <= 'z') { return C - 'a' + 26; }
			if (C >= '0' && C <= '9') { return C - '0' + 52; }
			if (C == '+' || C == '-') { return 62; }
			if (C == '/' || C == '_') { return 63; }
			return -1;
		};
		std::uint32_t Buf = 0;
		int Bits = 0;
		for (char C : In)
		{
			if (C == '=' ) { break; }
			if (std::isspace(static_cast<unsigned char>(C))) { continue; }
			const int V = Val(C);
			if (V < 0) { return false; }
			Buf = (Buf << 6) | static_cast<std::uint32_t>(V);
			Bits += 6;
			if (Bits >= 8)
			{
				Bits -= 8;
				Out.push_back(static_cast<std::uint8_t>((Buf >> Bits) & 0xFF));
			}
		}
		return true;
	}

	bool ReadUtteranceId(const FJsonFlat& Msg, std::uint64_t& Out)
	{
		auto It = Msg.Numbers.find("utterance_id");
		if (It != Msg.Numbers.end())
		{
			const std::string& N = It->second;
			if (N.empty() || N.find_first_not_of("0123456789") != std::string::npos) { return false; }
			Out = std::strtoull(N.c_str(), nullptr, 10);
			return true;
		}
		auto S = Msg.Strings.find("utterance_id");
		if (S != Msg.Strings.end() && !S->second.empty() && S->second.find_first_not_of("0123456789") == std::string::npos)
		{
			Out = std::strtoull(S->second.c_str(), nullptr, 10);
			return true;
		}
		return false;
	}

	EVoiceDecode DecodeNpcVoiceChunk(const std::string& Json, FNpcVoiceChunk& Out)
	{
		const FJsonFlat M = ParseFlatJson(Json);
		if (!M.bValid) { return EVoiceDecode::NotNpcVoice; }
		auto Type = M.Strings.find("type");
		if (Type == M.Strings.end() || Type->second != "NpcVoice") { return EVoiceDecode::NotNpcVoice; }

		Out = FNpcVoiceChunk();
		if (!ReadUtteranceId(M, Out.utterance_id) || Out.utterance_id == 0) { return EVoiceDecode::Malformed; }

		auto Num = [&](const char* Key, long long& V) -> bool
		{
			auto It = M.Numbers.find(Key);
			if (It == M.Numbers.end()) { return false; }
			V = std::strtoll(It->second.c_str(), nullptr, 10);
			return true;
		};
		long long V = 0;
		if (!Num("npc_entity_id", V)) { return EVoiceDecode::Malformed; }
		Out.npc_entity_id = V;
		if (!Num("chunk_index", V) || V < 0 || V > 100000) { return EVoiceDecode::Malformed; }
		Out.chunk_index = static_cast<int>(V);
		if (!Num("sample_rate", V)) { return EVoiceDecode::Malformed; }
		Out.sample_rate = static_cast<int>(V);

		auto Fin = M.Bools.find("final");
		if (Fin == M.Bools.end()) { return EVoiceDecode::Malformed; }
		Out.final_chunk = Fin->second;

		auto Codec = M.Strings.find("codec");
		if (Codec == M.Strings.end()) { return EVoiceDecode::Malformed; }
		Out.codec_name = Codec->second;
		if (Out.codec_name == "opus") { Out.codec = EVoiceCodec::Opus; }
		else if (Out.codec_name == "pcm16") { Out.codec = EVoiceCodec::Pcm16; }
		else { Out.codec = EVoiceCodec::Unknown; }

		auto Audio = M.Strings.find("audio_b64");
		if (Audio == M.Strings.end()) { return EVoiceDecode::Malformed; }
		{
			if (!DecodeBase64(Audio->second, Out.audio)) { return EVoiceDecode::Malformed; }
		}
		if (Out.audio.size() > NPC_VOICE_MAX_CHUNK_BYTES) { return EVoiceDecode::TooLarge; }
		if (Out.sample_rate != NPC_VOICE_SAMPLE_RATE) { return EVoiceDecode::UnsupportedSampleRate; }
		if (Out.codec == EVoiceCodec::Unknown) { return EVoiceDecode::UnknownCodec; }
		if (Out.codec == EVoiceCodec::Pcm16 && (Out.audio.size() % 2) != 0) { return EVoiceDecode::Malformed; }
		if (Out.codec == EVoiceCodec::Opus && !ValidateOpusRecords(Out.audio)) { return EVoiceDecode::Malformed; }
		return EVoiceDecode::Ok;
	}

	// ------------------------------------------------------------ assembly

	void FVoiceAssembler::Begin(std::uint64_t UtteranceId, EVoiceCodec InCodec, int InSampleRate)
	{
		Id = UtteranceId;
		Codec = InCodec;
		SampleRate = InSampleRate > 0 ? InSampleRate : NPC_VOICE_SAMPLE_RATE;
		NextIndex = 0;
		FinalIndex = -1;
		bFinalSeen = false;
		bFailed = Codec == EVoiceCodec::Unknown;
		DecodedSamples = 0;
		Chunks.clear();
	}

	FVoiceAssembler::EAdd FVoiceAssembler::Add(const FNpcVoiceChunk& Chunk)
	{
		if (bFailed || Chunk.utterance_id != Id) { return EAdd::Rejected; }
		if (Chunk.audio.size() > NPC_VOICE_MAX_CHUNK_BYTES) { bFailed = true; return EAdd::Rejected; }
		if (Chunk.codec != Codec || Chunk.sample_rate != SampleRate) { bFailed = true; return EAdd::Rejected; }
		if (Chunk.chunk_index < NextIndex || Chunks.count(Chunk.chunk_index)) { return EAdd::Duplicate; }
		if (bFinalSeen && Chunk.chunk_index > FinalIndex) { return EAdd::Rejected; }
		// Memory bound: at most kMaxBufferedAhead chunks buffered ahead of the next index to play.
		if (Chunk.chunk_index > NextIndex)
		{
			int Ahead = 0;
			for (const auto& KV : Chunks) { if (KV.first > NextIndex) { ++Ahead; } }
			if (Ahead >= kMaxBufferedAhead) { bFailed = true; return EAdd::Rejected; }
		}
		Chunks[Chunk.chunk_index] = Chunk.audio;
		if (Chunk.final_chunk)
		{
			bFinalSeen = true;
			FinalIndex = Chunk.chunk_index;
		}
		return EAdd::Accepted;
	}

	bool FVoiceAssembler::DecodeChunk(EVoiceCodec InCodec, const std::vector<std::uint8_t>& Bytes, std::vector<std::int16_t>& OutPcm)
	{
		if (InCodec == EVoiceCodec::Pcm16)
		{
			const std::size_t N = Bytes.size() / 2;
			OutPcm.reserve(OutPcm.size() + N);
			for (std::size_t I = 0; I < N; ++I)
			{
				OutPcm.push_back(static_cast<std::int16_t>(static_cast<std::uint16_t>(Bytes[2 * I]) | (static_cast<std::uint16_t>(Bytes[2 * I + 1]) << 8)));
			}
			return true;
		}
		// Opus is decoded by the UE layer with the engine's Opus decoder (see UAethervaleLyraVoice).
		return false;
	}

	void FVoiceAssembler::DrainReady(std::vector<std::int16_t>& OutPcm)
	{
		if (Codec != EVoiceCodec::Pcm16)
		{
			return; // Opus chunks are pulled by the UE decoder through the same ordering (see PopReadyEncoded).
		}
		while (!bFailed)
		{
			auto It = Chunks.find(NextIndex);
			if (It == Chunks.end()) { break; }
			std::vector<std::int16_t> Pcm;
			DecodeChunk(Codec, It->second, Pcm);
			DecodedSamples += static_cast<std::int64_t>(Pcm.size());
			OutPcm.insert(OutPcm.end(), Pcm.begin(), Pcm.end());
			Chunks.erase(It);
			++NextIndex;
			if (GetDecodedSeconds() > NPC_VOICE_MAX_UTTERANCE_SECS + 1.0) { bFailed = true; }
		}
	}

	bool FVoiceAssembler::PopReadyEncoded(std::vector<std::uint8_t>& OutBytes)
	{
		if (bFailed) { return false; }
		auto It = Chunks.find(NextIndex);
		if (It == Chunks.end()) { return false; }
		OutBytes = It->second;
		Chunks.erase(It);
		++NextIndex;
		return true;
	}

	bool FVoiceAssembler::ShouldStart() const
	{
		if (bFailed) { return false; }
		const int Contiguous = NextIndex + [&]() {
			int N = 0;
			while (Chunks.count(NextIndex + N)) { ++N; }
			return N;
		}();
		if (Contiguous <= 0) { return false; }
		if (bFinalSeen && FinalIndex < Contiguous) { return true; }
		return Contiguous >= NPC_VOICE_JITTER_CHUNKS;
	}

	bool FVoiceAssembler::IsComplete() const
	{
		return bFinalSeen && NextIndex > FinalIndex;
	}
}

namespace aethervale::lyra
{
	std::string FLyraConversation::FormatThinkingLine()
	{
		return std::string("[NPC] ") + kThinkingText;
	}

	std::string FLyraConversation::FormatReplyLine(const std::string& FromName, const std::string& Text)
	{
		return "[NPC] " + (FromName.empty() ? std::string(kLyraName) : FromName) + " says: " + Text;
	}

	bool FLyraConversation::IsThinkingText(const std::string& Text)
	{
		std::string T = Text;
		while (!T.empty() && (T.back() == '.' || T.back() == ' ')) { T.pop_back(); }
		const std::string Ellipsis = "\xe2\x80\xa6";
		if (T.size() >= 3 && T.compare(T.size() - 3, 3, Ellipsis) == 0) { T.erase(T.size() - 3); }
		while (!T.empty() && (T.back() == '.' || T.back() == ' ')) { T.pop_back(); }
		for (char& C : T) { C = static_cast<char>(std::tolower(static_cast<unsigned char>(C))); }
		return T == "lyra is thinking";
	}

	void FLyraConversation::OnTalkSent(double Now, bool bLyraFartherThan5m, std::vector<FChatOut>& Out)
	{
		if (bLyraFartherThan5m)
		{
			Out.push_back({EChatKind::Hint, std::string("[System] ") + kOutOfRangeHint});
		}
		bWaiting = true;
		TalkTime = Now;
		// No local thinking line: the server sends its own after 1 s (21B).
	}

	bool FLyraConversation::OnChatBroadcast(double Now, const std::string& Channel, std::int64_t FromEntityId, const std::string& FromName,
		const std::string& Text, bool bHasUtteranceId, std::uint64_t InUtteranceId, FChatOut& OutLine, bool& bReplaceThinking)
	{
		bReplaceThinking = false;
		std::string Ch = Channel;
		for (char& C : Ch) { C = static_cast<char>(std::tolower(static_cast<unsigned char>(C))); }
		if (Ch != "npc")
		{
			return false;
		}
		(void)FromEntityId;
		if (IsThinkingText(Text))
		{
			// The server may send its own thinking line after ~1 s; the local one already covers it.
			if (bThinkingShown)
			{
				OutLine = {EChatKind::Thinking, std::string()};
				return true;
			}
			bThinkingShown = true;
			bWaiting = true;
			TalkTime = Now;
			OutLine = {EChatKind::Thinking, FormatThinkingLine()};
			return true;
		}

		bReplaceThinking = bThinkingShown;
		bThinkingShown = false;
		bWaiting = false;
		bHasReply = true;
		ReplyText = Text;
		bHasUtterance = bHasUtteranceId;
		UtteranceId = bHasUtteranceId ? InUtteranceId : 0;
		ReplyTime = Now;
		bBubbleVisible = true;
		BubbleUntil = Now + BubbleSecondsFor(Text);
		bAudioAllowed = bHasUtteranceId;
		bAudioStarted = false;
		bFirstChunkReceived = false;
		OutLine = {EChatKind::Reply, FormatReplyLine(FromName, Text)};
		return true;
	}

	bool FLyraConversation::AcceptsAudioFor(std::uint64_t InUtteranceId) const
	{
		return bHasReply && bHasUtterance && bAudioAllowed && InUtteranceId == UtteranceId;
	}

	void FLyraConversation::Tick(double Now, double DistanceToLyraMeters, bool bLyraPresent, bool bAudioPlaying, bool bAudioFinished,
		bool& bStopAudio, bool& bHideBubble)
	{
		bStopAudio = false;
		bHideBubble = false;
		const bool bOutOfRange = !bLyraPresent || DistanceToLyraMeters > kTalkRangeMeters;

		if (bWaiting && Now - TalkTime > kThinkingTimeoutSec)
		{
			// Stop waiting, but the thinking line is still in the chat log: a late reply still replaces it.
			bWaiting = false;
		}

		if (bHasReply)
		{
			if (bAudioAllowed)
			{
				if (bOutOfRange)
				{
					bAudioAllowed = false;
					bStopAudio = bAudioPlaying || bAudioStarted;
				}
				else if (!bFirstChunkReceived && !bAudioStarted && !bAudioPlaying && Now - ReplyTime > kVoiceFirstChunkWaitSec)
				{
					// Audio never arrived (late, failed or TTS off). The text stays.
					bAudioAllowed = false;
				}
				if (bAudioFinished)
				{
					bAudioAllowed = false;
				}
			}
			if (bBubbleVisible)
			{
				const bool bHoldForAudio = bAudioPlaying && !bOutOfRange;
				if (bOutOfRange || (Now >= BubbleUntil && !bHoldForAudio))
				{
					bBubbleVisible = false;
					bHideBubble = true;
				}
			}
		}
	}

	void FLyraConversation::Reset()
	{
		*this = FLyraConversation();
	}

	double FLyraConversation::BubbleSecondsFor(const std::string& Text)
	{
		const double Sec = 2.5 + 0.06 * static_cast<double>(CountCodePoints(Text));
		return std::min(15.0, std::max(3.0, Sec));
	}
}

namespace aethervale::lyra
{
	bool ValidateOpusRecords(const std::vector<std::uint8_t>& Bytes)
	{
		std::size_t Off = 0;
		int Count = 0;
		while (Off < Bytes.size())
		{
			if (Off + 2 > Bytes.size()) { return false; }
			const std::size_t N = static_cast<std::size_t>(Bytes[Off]) | (static_cast<std::size_t>(Bytes[Off + 1]) << 8);
			if (N == 0 || Off + 2 + N > Bytes.size()) { return false; }
			Off += 2 + N;
			++Count;
		}
		return Count > 0;
	}
}

namespace aethervale::lyra
{
	bool IsVoiceEndTimedOut(double Now, double LastChunkTime, bool bComplete)
	{
		if (bComplete) { return false; }
		return Now - LastChunkTime >= kVoiceEndTimeoutSec;
	}
}
