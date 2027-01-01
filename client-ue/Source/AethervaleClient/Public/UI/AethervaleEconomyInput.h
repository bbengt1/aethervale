#pragma once

#include "CoreMinimal.h"

namespace AethervaleEconomyInput
{
	/** Counts Unicode scalar values like Rust's chars().count(), on both UTF-16 and UTF-32 platforms. */
	inline int32 CountCharacters(const FString& Text)
	{
		int32 Count = 0;
		const int32 Length = Text.Len();
		for (int32 Index = 0; Index < Length; ++Index)
		{
			const uint32 Code = static_cast<uint32>(Text[Index]);
			if (Code >= 0xD800u && Code <= 0xDBFFu && Index + 1 < Length)
			{
				const uint32 Next = static_cast<uint32>(Text[Index + 1]);
				if (Next >= 0xDC00u && Next <= 0xDFFFu)
				{
					++Index;
				}
			}
			++Count;
		}
		return Count;
	}

	/** Rust char::is_control(): Unicode category Cc (U+0000..U+001F and U+007F..U+009F). */
	inline bool IsControlCharacter(uint32 Code)
	{
		return Code <= 0x1Fu || (Code >= 0x7Fu && Code <= 0x9Fu);
	}

	/** The server allows only newline (LF) control characters in a mail body. */
	inline bool HasDisallowedControlCharacters(const FString& Text, bool bAllowNewline)
	{
		for (int32 Index = 0; Index < Text.Len(); ++Index)
		{
			const uint32 Code = static_cast<uint32>(Text[Index]);
			if (IsControlCharacter(Code) && !(bAllowNewline && Code == 0x0Au))
			{
				return true;
			}
		}
		return false;
	}

	/** Parses a whole-number gold entry. An empty entry means 0, as the field hints indicate. */
	inline bool ParseGold(const FString& Input, int32 UpperLimit, int32& OutGold, FString& OutError)
	{
		OutError.Reset();
		const FString Trimmed = Input.TrimStartAndEnd();
		int32 Value = 0;
		for (int32 Index = 0; Index < Trimmed.Len(); ++Index)
		{
			const uint32 Code = static_cast<uint32>(Trimmed[Index]);
			if (Code < 0x30u || Code > 0x39u)
			{
				OutError = TEXT("Enter gold as a non-negative whole number, using digits only.");
				return false;
			}
			const int32 Digit = static_cast<int32>(Code - 0x30u);
			// Both UI limits are 9,999,999, so Value * 10 stays well within int32.
			if (Value > (UpperLimit - Digit) / 10)
			{
				OutError = FString::Printf(TEXT("Gold cannot exceed %d."), UpperLimit);
				return false;
			}
			Value = Value * 10 + Digit;
		}
		OutGold = Value;
		return true;
	}
}
