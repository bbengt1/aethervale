#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SBorder;
class SEditableTextBox;
class SScrollBox;
class STextBlock;
class SVerticalBox;

enum class EAethervaleSocialTab : uint8
{
	Friends,
	Guild
};

DECLARE_DELEGATE_OneParam(FAethervaleSocialStringAction, const FString& /*Value*/);
DECLARE_DELEGATE_TwoParams(FAethervaleSocialPromoteAction, const FString& /*TargetName*/, const FString& /*Rank*/);
DECLARE_DELEGATE_TwoParams(FAethervaleGuildInviteResponseAction, int64 /*GuildId*/, bool /*bAccept*/);
DECLARE_DELEGATE(FAethervaleSocialSimpleAction);

/**
 * Tabbed WoW-style Social Window (O key): Friends list + Guild roster/management (ADR-0019).
 */
class AETHERVALECLIENT_API SAethervaleSocialWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleSocialWidget) {}
		SLATE_EVENT(FAethervaleSocialStringAction, OnFriendAdd)
		SLATE_EVENT(FAethervaleSocialStringAction, OnFriendRemove)
		SLATE_EVENT(FAethervaleSocialStringAction, OnWhisperFriend)
		SLATE_EVENT(FAethervaleSocialStringAction, OnGuildCreate)
		SLATE_EVENT(FAethervaleSocialStringAction, OnGuildInvite)
		SLATE_EVENT(FAethervaleSocialStringAction, OnGuildKick)
		SLATE_EVENT(FAethervaleSocialPromoteAction, OnGuildPromote)
		SLATE_EVENT(FAethervaleSocialStringAction, OnGuildSetMotd)
		SLATE_EVENT(FAethervaleSocialSimpleAction, OnGuildLeave)
		SLATE_EVENT(FAethervaleSocialSimpleAction, OnGuildDisband)
		SLATE_EVENT(FAethervaleSocialSimpleAction, OnCloseRequested)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void SetOpen(bool bInOpen);
	bool IsOpen() const { return bIsOpen; }
	void ToggleOpen() { SetOpen(!bIsOpen); }

	void SetActiveTab(EAethervaleSocialTab NewTab);
	EAethervaleSocialTab GetActiveTab() const { return ActiveTab; }

	void SetLocalCharacterName(const FString& InName);
	void UpdateFriends(const TArray<FAethervaleFriendEntry>& InFriends);
	void UpdateGuild(const FAethervaleGuildInfo& InGuild);

	/** True when any text input inside the Social window has keyboard focus. */
	bool IsAnyTextInputFocused() const;

	int32 GetFriendCount() const { return CachedFriends.Num(); }
	int32 GetGuildMemberCount() const { return CachedGuild.bInGuild ? CachedGuild.Members.Num() : 0; }
	bool IsInGuild() const { return CachedGuild.bInGuild; }

	static FString GetZoneDisplayName(int32 ZoneId);
	static FString FormatRankDisplay(const FString& Rank);

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RebuildActiveTab();
	void BuildFriendsTabContent();
	void BuildGuildTabContent();
	FString ResolveLocalGuildRank() const;

	FAethervaleSocialStringAction OnFriendAdd;
	FAethervaleSocialStringAction OnFriendRemove;
	FAethervaleSocialStringAction OnWhisperFriend;
	FAethervaleSocialStringAction OnGuildCreate;
	FAethervaleSocialStringAction OnGuildInvite;
	FAethervaleSocialStringAction OnGuildKick;
	FAethervaleSocialPromoteAction OnGuildPromote;
	FAethervaleSocialStringAction OnGuildSetMotd;
	FAethervaleSocialSimpleAction OnGuildLeave;
	FAethervaleSocialSimpleAction OnGuildDisband;
	FAethervaleSocialSimpleAction OnCloseRequested;

	bool bIsOpen = false;
	EAethervaleSocialTab ActiveTab = EAethervaleSocialTab::Friends;
	FString LocalCharacterName;
	TArray<FAethervaleFriendEntry> CachedFriends;
	FAethervaleGuildInfo CachedGuild;

	TSharedPtr<SBorder> TabBorderFriends;
	TSharedPtr<SBorder> TabBorderGuild;
	TSharedPtr<SVerticalBox> BodyContainer;

	TSharedPtr<SEditableTextBox> AddFriendInput;
	TSharedPtr<SEditableTextBox> CreateGuildInput;
	TSharedPtr<SEditableTextBox> GuildInviteInput;
	TSharedPtr<SEditableTextBox> GuildMotdInput;
};

/**
 * Centered Guild Invite confirmation modal with live countdown (ADR-0019).
 */
class AETHERVALECLIENT_API SAethervaleGuildInviteModal : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleGuildInviteModal) {}
		SLATE_EVENT(FAethervaleGuildInviteResponseAction, OnInviteResponse)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ShowInvite(const FAethervaleGuildInvite& Invite);
	void DismissInvite();
	void TickCountdown(float DeltaSeconds);

	bool IsInviteActive() const { return ActiveGuildId > 0; }
	int64 GetActiveGuildId() const { return ActiveGuildId; }
	float GetRemainingSeconds() const { return RemainingSeconds; }

private:
	void Respond(bool bAccept);

	FAethervaleGuildInviteResponseAction OnInviteResponse;
	int64 ActiveGuildId = 0;
	float RemainingSeconds = 0.0f;

	TSharedPtr<STextBlock> PromptText;
	TSharedPtr<STextBlock> CountdownText;
};
