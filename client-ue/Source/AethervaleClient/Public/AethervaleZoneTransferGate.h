#pragma once

#include "CoreMinimal.h"

/**
 * Pure state machine for the client-side zone transfer loading gate (ADR-0023 §8.3, #222).
 * Suppresses movement input and gameplay interactions from the moment ZoneTransfer arrives
 * until destination load + ZoneTransferReady for the matching epoch completes.
 */
struct AETHERVALECLIENT_API FAethervaleZoneTransferGate
{
	bool bLoading = false;
	uint64 ActiveTransferEpoch = 0;
	FString LastTransferReason;
	FString LastLinkId;

	void BeginTransfer(uint64 TransferEpoch, const FString& TransferReason, const FString& LinkId)
	{
		bLoading = true;
		ActiveTransferEpoch = TransferEpoch;
		LastTransferReason = TransferReason;
		LastLinkId = LinkId;
	}

	bool CompleteTransfer(uint64 ReadyEpoch)
	{
		if (!bLoading || ReadyEpoch != ActiveTransferEpoch)
		{
			return false;
		}
		bLoading = false;
		return true;
	}

	void Reset()
	{
		bLoading = false;
		ActiveTransferEpoch = 0;
		LastTransferReason.Empty();
		LastLinkId.Empty();
	}

	bool IsLoading() const { return bLoading; }
	bool CanAcceptMovementInput() const { return !bLoading; }
	bool CanAcceptInteraction() const { return !bLoading; }
};
