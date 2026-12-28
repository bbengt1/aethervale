#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SVerticalBox;
class STextBlock;

DECLARE_DELEGATE_OneParam(FAethervalePartyTargetAction, int64 /*EntityId*/);
DECLARE_DELEGATE_OneParam(FAethervalePartyKickAction, int64 /*CharacterId*/);
DECLARE_DELEGATE(FAethervalePartyLeaveAction);
DECLARE_DELEGATE_TwoParams(FAethervalePartyInviteResponseAction, int64 /*InviteId*/, bool /*bAccept*/);

/**
 * Classic WoW-style Party Unit Frames panel (left HUD, up to 4 teammates below the player frame, ADR-0018).
 */
class AETHERVALECLIENT_API SAethervalePartyFrame : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervalePartyFrame) {}
		SLATE_EVENT(FAethervalePartyTargetAction, OnMemberClicked)
		SLATE_EVENT(FAethervalePartyKickAction, OnKickClicked)
		SLATE_EVENT(FAethervalePartyLeaveAction, OnLeaveClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Updates the party frame from a v0.8 PartySync payload. Hides automatically when solo/disbanded. */
	void UpdatePartyState(const FAethervalePartySyncData& InParty, int64 InLocalEntityId, int32 InLocalZoneId);

	/** True when currently showing an active party (>= 2 members). */
	bool IsInParty() const { return CachedParty.PartyId > 0 && CachedParty.Members.Num() >= 2; }

	/** Number of teammate rows currently rendered (excluding the local player). */
	int32 GetTeammateRowCount() const { return RenderedTeammateCount; }

	static FLinearColor GetClassAccentColor(const FString& ClassId);
	static FString GetZoneDisplayName(int32 ZoneId);

private:
	void RebuildRows();

	FAethervalePartyTargetAction OnMemberClicked;
	FAethervalePartyKickAction OnKickClicked;
	FAethervalePartyLeaveAction OnLeaveClicked;

	FAethervalePartySyncData CachedParty;
	int64 LocalEntityId = 0;
	int32 LocalZoneId = 1;
	int32 RenderedTeammateCount = 0;

	TSharedPtr<STextBlock> HeaderText;
	TSharedPtr<SVerticalBox> MembersBox;
};

/**
 * Centered Party Invite confirmation modal with live 30 s countdown (ADR-0018).
 */
class AETHERVALECLIENT_API SAethervalePartyInviteModal : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervalePartyInviteModal) {}
		SLATE_EVENT(FAethervalePartyInviteResponseAction, OnInviteResponse)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ShowInvite(const FAethervalePartyInviteData& Invite, float TimeoutSeconds = 30.0f);
	void DismissInvite();
	void TickCountdown(float DeltaSeconds);

	bool IsInviteActive() const { return ActiveInviteId > 0; }
	int64 GetActiveInviteId() const { return ActiveInviteId; }
	float GetRemainingSeconds() const { return RemainingSeconds; }

private:
	void Respond(bool bAccept);

	FAethervalePartyInviteResponseAction OnInviteResponse;
	int64 ActiveInviteId = 0;
	float RemainingSeconds = 0.0f;

	TSharedPtr<STextBlock> PromptText;
	TSharedPtr<STextBlock> CountdownText;
};
