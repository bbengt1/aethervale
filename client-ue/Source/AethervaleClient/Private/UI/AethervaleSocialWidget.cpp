#include "UI/AethervaleSocialWidget.h"
#include "UI/AethervaleUITheme.h"

#include "Framework/Application/SlateApplication.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

FString SAethervaleSocialWidget::GetZoneDisplayName(int32 ZoneId)
{
	switch (ZoneId)
	{
	case 1: return TEXT("Aethervale Meadow");
	case 2: return TEXT("Ashenwood Hollow");
	case 3: return TEXT("Kingsmarket");
	default: return FString::Printf(TEXT("Zone %d"), ZoneId);
	}
}

FString SAethervaleSocialWidget::FormatRankDisplay(const FString& Rank)
{
	if (Rank.Equals(TEXT("leader"), ESearchCase::IgnoreCase))
	{
		return TEXT("Leader");
	}
	if (Rank.Equals(TEXT("officer"), ESearchCase::IgnoreCase))
	{
		return TEXT("Officer");
	}
	return TEXT("Member");
}

void SAethervaleSocialWidget::Construct(const FArguments& InArgs)
{
	OnFriendAdd = InArgs._OnFriendAdd;
	OnFriendRemove = InArgs._OnFriendRemove;
	OnWhisperFriend = InArgs._OnWhisperFriend;
	OnGuildCreate = InArgs._OnGuildCreate;
	OnGuildInvite = InArgs._OnGuildInvite;
	OnGuildKick = InArgs._OnGuildKick;
	OnGuildPromote = InArgs._OnGuildPromote;
	OnGuildSetMotd = InArgs._OnGuildSetMotd;
	OnGuildLeave = InArgs._OnGuildLeave;
	OnGuildDisband = InArgs._OnGuildDisband;
	OnCloseRequested = InArgs._OnCloseRequested;

	auto MakeTabButton = [this](const FString& Label, EAethervaleSocialTab Tab, TSharedPtr<SBorder>& OutBorder) -> TSharedRef<SWidget>
	{
		return SAssignNew(OutBorder, SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(Tab == ActiveTab ? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f, 1.0f, 1.0f, 0.0f))
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FAethervaleUITheme::ObsidianInner())
				.ContentPadding(FMargin(14.0f, 4.0f))
				.OnClicked_Lambda([this, Tab]()
				{
					SetActiveTab(Tab);
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(FAethervaleUITheme::MakeFont(10, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
				]
			];
	};

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(440.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				// Title bar
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("SOCIAL  (O)")))
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(FAethervaleUITheme::ObsidianInner())
						.ContentPadding(FMargin(8.0f, 2.0f))
						.OnClicked_Lambda([this]()
						{
							SetOpen(false);
							OnCloseRequested.ExecuteIfBound();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("X")))
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
				]
				// Tab bar
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
					[
						MakeTabButton(TEXT("Friends"), EAethervaleSocialTab::Friends, TabBorderFriends)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeTabButton(TEXT("Guild"), EAethervaleSocialTab::Guild, TabBorderGuild)
					]
				]
				// Dynamic body
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(BodyContainer, SVerticalBox)
				],
				FMargin(12.0f, 10.0f),
				FAethervaleUITheme::GoldTrim(),
				FAethervaleUITheme::ObsidianBg()
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
	RebuildActiveTab();
}

void SAethervaleSocialWidget::SetOpen(bool bInOpen)
{
	bIsOpen = bInOpen;
	SetVisibility(bIsOpen ? EVisibility::Visible : EVisibility::Collapsed);
	if (bIsOpen)
	{
		RebuildActiveTab();
	}
}

void SAethervaleSocialWidget::SetActiveTab(EAethervaleSocialTab NewTab)
{
	if (ActiveTab == NewTab)
	{
		return;
	}
	ActiveTab = NewTab;
	if (TabBorderFriends.IsValid())
	{
		TabBorderFriends->SetBorderBackgroundColor(ActiveTab == EAethervaleSocialTab::Friends
			? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::GoldTrimMuted());
	}
	if (TabBorderGuild.IsValid())
	{
		TabBorderGuild->SetBorderBackgroundColor(ActiveTab == EAethervaleSocialTab::Guild
			? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::GoldTrimMuted());
	}
	RebuildActiveTab();
}

void SAethervaleSocialWidget::SetLocalCharacterName(const FString& InName)
{
	LocalCharacterName = InName;
	if (bIsOpen && ActiveTab == EAethervaleSocialTab::Guild)
	{
		RebuildActiveTab();
	}
}

void SAethervaleSocialWidget::UpdateFriends(const TArray<FAethervaleFriendEntry>& InFriends)
{
	CachedFriends = InFriends;
	if (ActiveTab == EAethervaleSocialTab::Friends)
	{
		RebuildActiveTab();
	}
}

void SAethervaleSocialWidget::UpdateGuild(const FAethervaleGuildInfo& InGuild)
{
	CachedGuild = InGuild;
	if (ActiveTab == EAethervaleSocialTab::Guild)
	{
		RebuildActiveTab();
	}
}

bool SAethervaleSocialWidget::IsAnyTextInputFocused() const
{
	if (!bIsOpen || !FSlateApplication::IsInitialized())
	{
		return false;
	}
	auto IsFocused = [](const TSharedPtr<SEditableTextBox>& Box) -> bool
	{
		return Box.IsValid() && Box->HasKeyboardFocus();
	};
	return IsFocused(AddFriendInput) || IsFocused(CreateGuildInput) ||
		IsFocused(GuildInviteInput) || IsFocused(GuildMotdInput);
}

FReply SAethervaleSocialWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}

FString SAethervaleSocialWidget::ResolveLocalGuildRank() const
{
	if (!CachedGuild.bInGuild || LocalCharacterName.IsEmpty())
	{
		return FString();
	}
	for (const FAethervaleGuildMember& M : CachedGuild.Members)
	{
		if (M.Name.Equals(LocalCharacterName, ESearchCase::IgnoreCase))
		{
			return M.Rank;
		}
	}
	return FString();
}

void SAethervaleSocialWidget::RebuildActiveTab()
{
	if (!BodyContainer.IsValid())
	{
		return;
	}
	BodyContainer->ClearChildren();
	AddFriendInput.Reset();
	CreateGuildInput.Reset();
	GuildInviteInput.Reset();
	GuildMotdInput.Reset();

	if (ActiveTab == EAethervaleSocialTab::Friends)
	{
		BuildFriendsTabContent();
	}
	else
	{
		BuildGuildTabContent();
	}
}

void SAethervaleSocialWidget::BuildFriendsTabContent()
{
	TArray<FAethervaleFriendEntry> Sorted = CachedFriends;
	Sorted.Sort([](const FAethervaleFriendEntry& A, const FAethervaleFriendEntry& B)
	{
		if (A.bOnline != B.bOnline) { return A.bOnline; }
		return A.Name < B.Name;
	});

	int32 OnlineCount = 0;
	for (const FAethervaleFriendEntry& F : Sorted)
	{
		if (F.bOnline) { ++OnlineCount; }
	}

	BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
	[
		SNew(STextBlock)
		.Text(FText::FromString(FString::Printf(TEXT("Friends: %d online / %d total"), OnlineCount, Sorted.Num())))
		.Font(FAethervaleUITheme::MakeFont(9, false))
		.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
	];

	TSharedRef<SScrollBox> ListScroll = SNew(SScrollBox);
	if (Sorted.Num() == 0)
	{
		ListScroll->AddSlot().Padding(4.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("No friends yet. Add a player by name below.")))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
		];
	}
	else
	{
		for (const FAethervaleFriendEntry& Friend : Sorted)
		{
			const FString FriendName = Friend.Name;
			const FString SubInfo = Friend.bOnline
				? FString::Printf(TEXT("Lv %d %s - %s"), Friend.Level, *Friend.ClassId, *GetZoneDisplayName(Friend.ZoneId))
				: FString::Printf(TEXT("Lv %d %s - Offline"), Friend.Level, *Friend.ClassId);
			const FLinearColor NameColor = Friend.bOnline
				? FAethervaleUITheme::GetClassColor(Friend.ClassId)
				: FAethervaleUITheme::TextMuted();
			const FLinearColor StatusColor = Friend.bOnline
				? FAethervaleUITheme::TextSuccess()
				: FAethervaleUITheme::TextMuted();

			ListScroll->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
				.Padding(FMargin(8.0f, 5.0f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(FriendName))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(NameColor))
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(SubInfo))
							.Font(FAethervaleUITheme::MakeFont(8, false))
							.ColorAndOpacity(FSlateColor(StatusColor))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(4.0f, 0.0f)
					[
						SNew(SButton)
						.IsEnabled(Friend.bOnline)
						.ButtonColorAndOpacity(FLinearColor(0.28f, 0.14f, 0.30f, 1.0f))
						.ContentPadding(FMargin(7.0f, 2.0f))
						.OnClicked_Lambda([this, FriendName]()
						{
							OnWhisperFriend.ExecuteIfBound(FriendName);
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Whisper")))
							.Font(FAethervaleUITheme::MakeFont(8, true))
							.ColorAndOpacity(FSlateColor(FLinearColor(1.0f, 0.494f, 1.0f, 1.0f)))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(FLinearColor(0.26f, 0.10f, 0.10f, 1.0f))
						.ContentPadding(FMargin(7.0f, 2.0f))
						.OnClicked_Lambda([this, FriendName]()
						{
							OnFriendRemove.ExecuteIfBound(FriendName);
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Remove")))
							.Font(FAethervaleUITheme::MakeFont(8, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextDanger()))
						]
					]
				]
			];
		}
	}

	BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
	[
		SNew(SBox)
		.HeightOverride(210.0f)
		[
			ListScroll
		]
	];

	// Add Friend bar
	BodyContainer->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
		[
			SAssignNew(AddFriendInput, SEditableTextBox)
			.HintText(FText::FromString(TEXT("Character name to add...")))
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.16f, 0.36f, 0.22f, 1.0f))
			.ContentPadding(FMargin(10.0f, 4.0f))
			.OnClicked_Lambda([this]()
			{
				if (AddFriendInput.IsValid())
				{
					const FString Name = AddFriendInput->GetText().ToString().TrimStartAndEnd();
					if (!Name.IsEmpty())
					{
						OnFriendAdd.ExecuteIfBound(Name);
						AddFriendInput->SetText(FText::GetEmpty());
					}
				}
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("Add Friend")))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
			]
		]
	];
}

void SAethervaleSocialWidget::BuildGuildTabContent()
{
	if (!CachedGuild.bInGuild)
	{
		BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 8.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("You are not in a guild. Found a new guild charter for 10 gold, or accept an invite from a Guild Leader / Officer.")))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
			.AutoWrapText(true)
		];

		BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
			[
				SAssignNew(CreateGuildInput, SEditableTextBox)
				.HintText(FText::FromString(TEXT("Guild name (3-24 chars)...")))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.22f, 0.36f, 0.16f, 1.0f))
				.ContentPadding(FMargin(10.0f, 4.0f))
				.OnClicked_Lambda([this]()
				{
					if (CreateGuildInput.IsValid())
					{
						const FString GName = CreateGuildInput->GetText().ToString().TrimStartAndEnd();
						if (!GName.IsEmpty())
						{
							OnGuildCreate.ExecuteIfBound(GName);
							CreateGuildInput->SetText(FText::GetEmpty());
						}
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("Create Guild (10g)")))
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
				]
			]
		];
		return;
	}

	const FString LocalRank = ResolveLocalGuildRank();
	const bool bIsLeader = LocalRank.Equals(TEXT("leader"), ESearchCase::IgnoreCase);
	const bool bIsOfficer = LocalRank.Equals(TEXT("officer"), ESearchCase::IgnoreCase);
	const bool bCanManage = bIsLeader || bIsOfficer;

	TArray<FAethervaleGuildMember> Sorted = CachedGuild.Members;
	auto RankOrder = [](const FString& R) -> int32
	{
		if (R.Equals(TEXT("leader"), ESearchCase::IgnoreCase)) { return 0; }
		if (R.Equals(TEXT("officer"), ESearchCase::IgnoreCase)) { return 1; }
		return 2;
	};
	Sorted.Sort([&RankOrder](const FAethervaleGuildMember& A, const FAethervaleGuildMember& B)
	{
		if (A.bOnline != B.bOnline) { return A.bOnline; }
		const int32 RA = RankOrder(A.Rank);
		const int32 RB = RankOrder(B.Rank);
		if (RA != RB) { return RA < RB; }
		return A.Name < B.Name;
	});

	int32 OnlineCount = 0;
	for (const FAethervaleGuildMember& M : Sorted)
	{
		if (M.bOnline) { ++OnlineCount; }
	}

	// Guild header
	BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
		[
			SNew(STextBlock)
			.Text(FText::FromString(FString::Printf(TEXT("<%s>"), *CachedGuild.Name)))
			.Font(FAethervaleUITheme::MakeFont(12, true))
			.ColorAndOpacity(FSlateColor(FLinearColor(0.25f, 1.0f, 0.25f, 1.0f)))
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(STextBlock)
			.Text(FText::FromString(FString::Printf(TEXT("%d / %d online"), OnlineCount, Sorted.Num())))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
		]
	];

	// MOTD display
	const FString MotdLine = CachedGuild.Motd.IsEmpty()
		? TEXT("MOTD: (none)")
		: FString::Printf(TEXT("MOTD: %s"), *CachedGuild.Motd);
	BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
	[
		SNew(SBorder)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
		.Padding(FMargin(8.0f, 5.0f))
		[
			SNew(STextBlock)
			.Text(FText::FromString(MotdLine))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
			.AutoWrapText(true)
		]
	];

	// Editable MOTD for Leader/Officer
	if (bCanManage)
	{
		BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
			[
				SAssignNew(GuildMotdInput, SEditableTextBox)
				.HintText(FText::FromString(TEXT("Set Guild MOTD...")))
				.Text(FText::FromString(CachedGuild.Motd))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FAethervaleUITheme::HeaderBg())
				.ContentPadding(FMargin(8.0f, 3.0f))
				.OnClicked_Lambda([this]()
				{
					if (GuildMotdInput.IsValid())
					{
						OnGuildSetMotd.ExecuteIfBound(GuildMotdInput->GetText().ToString().TrimStartAndEnd());
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("Save MOTD")))
					.Font(FAethervaleUITheme::MakeFont(8, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
				]
			]
		];
	}

	// Roster scrollbox
	TSharedRef<SScrollBox> RosterScroll = SNew(SScrollBox);
	for (const FAethervaleGuildMember& Member : Sorted)
	{
		const FString MemberName = Member.Name;
		const bool bIsSelf = !LocalCharacterName.IsEmpty() && MemberName.Equals(LocalCharacterName, ESearchCase::IgnoreCase);
		const bool bTargetIsLeader = Member.Rank.Equals(TEXT("leader"), ESearchCase::IgnoreCase);
		const bool bTargetIsOfficer = Member.Rank.Equals(TEXT("officer"), ESearchCase::IgnoreCase);
		const bool bCanKickThis = !bIsSelf && (bIsLeader ? !bTargetIsLeader : (bIsOfficer && !bTargetIsLeader && !bTargetIsOfficer));
		const bool bCanPromoteThis = !bIsSelf && bIsLeader && !bTargetIsLeader;
		const FString NextRank = bTargetIsOfficer ? TEXT("member") : TEXT("officer");
		const FString PromoteLabel = bTargetIsOfficer ? TEXT("Demote") : TEXT("Promote");

		const FString MetaText = Member.bOnline
			? FString::Printf(TEXT("%s | Lv %d %s - %s"), *FormatRankDisplay(Member.Rank), Member.Level, *Member.ClassId, *GetZoneDisplayName(Member.ZoneId))
			: FString::Printf(TEXT("%s | Lv %d %s - Offline"), *FormatRankDisplay(Member.Rank), Member.Level, *Member.ClassId);
		const FLinearColor NameColor = Member.bOnline
			? FAethervaleUITheme::GetClassColor(Member.ClassId)
			: FAethervaleUITheme::TextMuted();

		TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(MemberName))
					.Font(FAethervaleUITheme::MakeFont(10, true))
					.ColorAndOpacity(FSlateColor(NameColor))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(MetaText))
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(Member.bOnline ? FAethervaleUITheme::TextPrimary() : FAethervaleUITheme::TextMuted()))
				]
			];

		if (bCanPromoteThis)
		{
			Row->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(3.0f, 0.0f)
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FAethervaleUITheme::HeaderBg())
				.ContentPadding(FMargin(6.0f, 2.0f))
				.OnClicked_Lambda([this, MemberName, NextRank]()
				{
					OnGuildPromote.ExecuteIfBound(MemberName, NextRank);
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(PromoteLabel))
					.Font(FAethervaleUITheme::MakeFont(8, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
				]
			];
		}

		if (bCanKickThis)
		{
			Row->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(3.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.28f, 0.10f, 0.10f, 1.0f))
				.ContentPadding(FMargin(6.0f, 2.0f))
				.OnClicked_Lambda([this, MemberName]()
				{
					OnGuildKick.ExecuteIfBound(MemberName);
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("Kick")))
					.Font(FAethervaleUITheme::MakeFont(8, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextDanger()))
				]
			];
		}

		RosterScroll->AddSlot().Padding(0.0f, 2.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
			.Padding(FMargin(8.0f, 4.0f))
			[
				Row
			]
		];
	}

	BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
	[
		SNew(SBox)
		.HeightOverride(170.0f)
		[
			RosterScroll
		]
	];

	// Invite bar for Leader / Officer
	if (bCanManage)
	{
		BodyContainer->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
			[
				SAssignNew(GuildInviteInput, SEditableTextBox)
				.HintText(FText::FromString(TEXT("Player name to invite...")))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FLinearColor(0.16f, 0.36f, 0.22f, 1.0f))
				.ContentPadding(FMargin(10.0f, 3.0f))
				.OnClicked_Lambda([this]()
				{
					if (GuildInviteInput.IsValid())
					{
						const FString Target = GuildInviteInput->GetText().ToString().TrimStartAndEnd();
						if (!Target.IsEmpty())
						{
							OnGuildInvite.ExecuteIfBound(Target);
							GuildInviteInput->SetText(FText::GetEmpty());
						}
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("Invite")))
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
				]
			]
		];
	}

	// Footer actions: Leave Guild (+ Disband for Leader)
	TSharedRef<SHorizontalBox> Footer = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.32f, 0.14f, 0.14f, 1.0f))
			.ContentPadding(FMargin(10.0f, 4.0f))
			.OnClicked_Lambda([this]()
			{
				OnGuildLeave.ExecuteIfBound();
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("Leave Guild")))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextDanger()))
			]
		]
		+ SHorizontalBox::Slot().FillWidth(1.0f)
		[
			SNew(SSpacer)
		];

	if (bIsLeader)
	{
		Footer->AddSlot().AutoWidth()
		[
			SNew(SButton)
			.ButtonColorAndOpacity(FLinearColor(0.42f, 0.10f, 0.10f, 1.0f))
			.ContentPadding(FMargin(10.0f, 4.0f))
			.OnClicked_Lambda([this]()
			{
				OnGuildDisband.ExecuteIfBound();
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("Disband Guild")))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextDanger()))
			]
		];
	}

	BodyContainer->AddSlot().AutoHeight()
	[
		Footer
	];
}

// ============================================================================
// SAethervaleGuildInviteModal
// ============================================================================

void SAethervaleGuildInviteModal::Construct(const FArguments& InArgs)
{
	OnInviteResponse = InArgs._OnInviteResponse;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(340.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("GUILD INVITATION")))
					.Font(FAethervaleUITheme::MakeFont(11, true))
					.ColorAndOpacity(FSlateColor(FLinearColor(0.25f, 1.0f, 0.25f, 1.0f)))
					.Justification(ETextJustify::Center)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 4.0f)
				[
					SAssignNew(PromptText, STextBlock)
					.Text(FText::GetEmpty())
					.Font(FAethervaleUITheme::MakeFont(10, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
					.Justification(ETextJustify::Center)
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SAssignNew(CountdownText, STextBlock)
					.Text(FText::GetEmpty())
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
					.Justification(ETextJustify::Center)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(FLinearColor(0.16f, 0.42f, 0.22f, 1.0f))
						.HAlign(HAlign_Center)
						.ContentPadding(FMargin(8.0f, 5.0f))
						.OnClicked_Lambda([this]()
						{
							Respond(true);
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Accept")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(4.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(FLinearColor(0.38f, 0.14f, 0.14f, 1.0f))
						.HAlign(HAlign_Center)
						.ContentPadding(FMargin(8.0f, 5.0f))
						.OnClicked_Lambda([this]()
						{
							Respond(false);
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Decline")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
				],
				FMargin(14.0f, 10.0f),
				FAethervaleUITheme::GoldTrim(),
				FAethervaleUITheme::ObsidianBg()
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleGuildInviteModal::ShowInvite(const FAethervaleGuildInvite& Invite)
{
	ActiveGuildId = Invite.GuildId;
	RemainingSeconds = FMath::Max(1.0f, static_cast<float>(Invite.TimeoutSecs > 0 ? Invite.TimeoutSecs : 30));

	if (PromptText.IsValid())
	{
		PromptText->SetText(FText::FromString(FString::Printf(
			TEXT("%s invited you to join <%s>."), *Invite.InviterName, *Invite.GuildName)));
	}
	if (CountdownText.IsValid())
	{
		CountdownText->SetText(FText::FromString(FString::Printf(
			TEXT("Expires in %ds"), FMath::CeilToInt(RemainingSeconds))));
	}
	SetVisibility(EVisibility::Visible);
}

void SAethervaleGuildInviteModal::DismissInvite()
{
	ActiveGuildId = 0;
	RemainingSeconds = 0.0f;
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleGuildInviteModal::TickCountdown(float DeltaSeconds)
{
	if (ActiveGuildId <= 0)
	{
		return;
	}
	RemainingSeconds -= FMath::Max(0.0f, DeltaSeconds);
	if (RemainingSeconds <= 0.0f)
	{
		DismissInvite();
		return;
	}
	if (CountdownText.IsValid())
	{
		CountdownText->SetText(FText::FromString(FString::Printf(
			TEXT("Expires in %ds"), FMath::CeilToInt(RemainingSeconds))));
	}
}

void SAethervaleGuildInviteModal::Respond(bool bAccept)
{
	const int64 GuildId = ActiveGuildId;
	DismissInvite();
	if (GuildId > 0)
	{
		OnInviteResponse.ExecuteIfBound(GuildId, bAccept);
	}
}
