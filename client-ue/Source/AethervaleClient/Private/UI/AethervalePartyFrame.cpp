#include "UI/AethervalePartyFrame.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

FLinearColor SAethervalePartyFrame::GetClassAccentColor(const FString& ClassId)
{
	const FString Lower = ClassId.ToLower();
	if (Lower == TEXT("mage"))
	{
		return FLinearColor(0.41f, 0.80f, 0.94f, 1.0f); // Frost Blue
	}
	if (Lower == TEXT("cleric"))
	{
		return FLinearColor(0.96f, 0.94f, 0.82f, 1.0f); // Radiant Ivory
	}
	return FLinearColor(0.78f, 0.61f, 0.43f, 1.0f); // Warrior Tan
}

FString SAethervalePartyFrame::GetZoneDisplayName(int32 ZoneId)
{
	if (ZoneId == 2)
	{
		return TEXT("Ashenwood Hollow");
	}
	if (ZoneId == 3)
	{
		return TEXT("Kingsmarket");
	}
	return TEXT("Aethervale Meadow");
}

void SAethervalePartyFrame::Construct(const FArguments& InArgs)
{
	OnMemberClicked = InArgs._OnMemberClicked;
	OnKickClicked = InArgs._OnKickClicked;
	OnLeaveClicked = InArgs._OnLeaveClicked;

	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(228.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(6.0f, 5.0f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot()
						.FillWidth(1.0f)
						.VAlign(VAlign_Center)
						[
							SAssignNew(HeaderText, STextBlock)
							.Text(FText::FromString(TEXT("Party")))
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.ColorAndOpacity(FSlateColor(FLinearColor(0.667f, 0.671f, 0.996f, 1.0f)))
						]
						+ SHorizontalBox::Slot()
						.AutoWidth()
						.VAlign(VAlign_Center)
						[
							SNew(SButton)
							.ContentPadding(FMargin(5.0f, 1.0f))
							.OnClicked_Lambda([this]()
							{
								OnLeaveClicked.ExecuteIfBound();
								return FReply::Handled();
							})
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("Leave")))
								.Font(FAethervaleUITheme::MakeFont(8, false))
							]
						]
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SAssignNew(MembersBox, SVerticalBox)
					]
				]
			]
		]
	];
}

void SAethervalePartyFrame::UpdatePartyState(const FAethervalePartySyncData& InParty, int64 InLocalEntityId, int32 InLocalZoneId)
{
	CachedParty = InParty;
	LocalEntityId = InLocalEntityId;
	LocalZoneId = InLocalZoneId;

	if (!IsInParty())
	{
		RenderedTeammateCount = 0;
		if (MembersBox.IsValid())
		{
			MembersBox->ClearChildren();
		}
		SetVisibility(EVisibility::Collapsed);
		return;
	}

	SetVisibility(EVisibility::Visible);
	if (HeaderText.IsValid())
	{
		HeaderText->SetText(FText::FromString(FString::Printf(TEXT("Party (%d/5)"), CachedParty.Members.Num())));
	}
	RebuildRows();
}

void SAethervalePartyFrame::RebuildRows()
{
	if (!MembersBox.IsValid())
	{
		return;
	}
	MembersBox->ClearChildren();
	RenderedTeammateCount = 0;

	int64 LocalCharacterId = 0;
	for (const FAethervalePartyMemberData& M : CachedParty.Members)
	{
		if (M.EntityId == LocalEntityId && LocalEntityId > 0)
		{
			LocalCharacterId = M.CharacterId;
			break;
		}
	}
	const bool bLocalIsLeader = (LocalCharacterId > 0 && LocalCharacterId == CachedParty.LeaderCharacterId);

	for (const FAethervalePartyMemberData& M : CachedParty.Members)
	{
		if (LocalEntityId > 0 && M.EntityId == LocalEntityId)
		{
			continue;
		}

		++RenderedTeammateCount;
		const bool bIsLeader = (M.CharacterId == CachedParty.LeaderCharacterId);
		const bool bSameZone = (M.ZoneId == LocalZoneId);
		const float HpPct = (M.MaxHp > 0) ? FMath::Clamp(static_cast<float>(M.Hp) / static_cast<float>(M.MaxHp), 0.0f, 1.0f) : 0.0f;
		const float ResPct = (M.MaxResource > 0) ? FMath::Clamp(static_cast<float>(M.Resource) / static_cast<float>(M.MaxResource), 0.0f, 1.0f) : 0.0f;
		const bool bUsesRage = M.ClassId.Equals(TEXT("warrior"), ESearchCase::IgnoreCase);
		const FLinearColor HpColor = (HpPct > 0.5f)
			? FLinearColor(0.18f, 0.72f, 0.28f, 1.0f)
			: (HpPct > 0.25f ? FLinearColor(0.86f, 0.68f, 0.16f, 1.0f) : FLinearColor(0.84f, 0.22f, 0.22f, 1.0f));
		const FLinearColor ResColor = bUsesRage
			? FLinearColor(0.76f, 0.20f, 0.20f, 1.0f)
			: FLinearColor(0.20f, 0.48f, 0.88f, 1.0f);

		const FString DisplayTitle = bIsLeader
			? FString::Printf(TEXT("[L] %s"), *M.Name)
			: M.Name;
		const FLinearColor NameColor = M.bOnline
			? GetClassAccentColor(M.ClassId)
			: FLinearColor(0.55f, 0.55f, 0.58f, 1.0f);

		const int64 TargetEntityId = M.EntityId;
		const int64 KickCharId = M.CharacterId;

		TSharedRef<SHorizontalBox> TopRow = SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(DisplayTitle))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(NameColor))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(4.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(TEXT("Lv.%d"), M.Level)))
				.Font(FAethervaleUITheme::MakeFont(8, false))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
			];

		if (bLocalIsLeader)
		{
			TopRow->AddSlot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(4.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(3.0f, 0.0f))
					.OnClicked_Lambda([this, KickCharId]()
					{
						OnKickClicked.ExecuteIfBound(KickCharId);
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("x")))
						.Font(FAethervaleUITheme::MakeFont(8, true))
						.ColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.40f, 0.40f, 1.0f)))
					]
				];
		}

		TSharedRef<SVerticalBox> CardBody = SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				TopRow
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.HeightOverride(12.0f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SNew(SProgressBar)
						.Percent(HpPct)
						.FillColorAndOpacity(HpColor)
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(FString::Printf(TEXT("%d / %d"), M.Hp, M.MaxHp)))
						.Font(FAethervaleUITheme::MakeFont(7, true))
						.ColorAndOpacity(FSlateColor(FLinearColor::White))
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 1.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.HeightOverride(6.0f)
				[
					SNew(SProgressBar)
					.Percent(ResPct)
					.FillColorAndOpacity(ResColor)
				]
			];

		if (!M.bOnline || !bSameZone)
		{
			const FString StatusStr = !M.bOnline
				? TEXT("Offline")
				: FString::Printf(TEXT("Zone: %s"), *GetZoneDisplayName(M.ZoneId));
			CardBody->AddSlot()
				.AutoHeight()
				.Padding(0.0f, 2.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(StatusStr))
					.Font(FAethervaleUITheme::MakeFont(7, false))
					.ColorAndOpacity(FSlateColor(FLinearColor(0.68f, 0.70f, 0.78f, 1.0f)))
				];
		}

		MembersBox->AddSlot()
			.AutoHeight()
			.Padding(0.0f, 2.0f)
			[
				SNew(SButton)
				.ContentPadding(FMargin(4.0f, 3.0f))
				.OnClicked_Lambda([this, TargetEntityId, bSameZone, bOnline = M.bOnline]()
				{
					if (bSameZone && bOnline && TargetEntityId > 0)
					{
						OnMemberClicked.ExecuteIfBound(TargetEntityId);
					}
					return FReply::Handled();
				})
				[
					CardBody
				]
			];
	}
}

void SAethervalePartyInviteModal::Construct(const FArguments& InArgs)
{
	OnInviteResponse = InArgs._OnInviteResponse;
	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(320.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(2.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(14.0f, 12.0f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Party Invitation")))
						.Font(FAethervaleUITheme::MakeFont(11, true))
						.ColorAndOpacity(FSlateColor(FLinearColor(0.667f, 0.671f, 0.996f, 1.0f)))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SAssignNew(PromptText, STextBlock)
						.Text(FText::GetEmpty())
						.Font(FAethervaleUITheme::MakeFont(9, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						.AutoWrapText(true)
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 10.0f)
					[
						SAssignNew(CountdownText, STextBlock)
						.Text(FText::GetEmpty())
						.Font(FAethervaleUITheme::MakeFont(8, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot()
						.FillWidth(1.0f)
						.Padding(0.0f, 0.0f, 4.0f, 0.0f)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.OnClicked_Lambda([this]()
							{
								Respond(true);
								return FReply::Handled();
							})
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("Accept")))
								.Font(FAethervaleUITheme::MakeFont(9, true))
							]
						]
						+ SHorizontalBox::Slot()
						.FillWidth(1.0f)
						.Padding(4.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.OnClicked_Lambda([this]()
							{
								Respond(false);
								return FReply::Handled();
							})
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("Decline")))
								.Font(FAethervaleUITheme::MakeFont(9, false))
							]
						]
					]
				]
			]
		]
	];
}

void SAethervalePartyInviteModal::ShowInvite(const FAethervalePartyInviteData& Invite, float TimeoutSeconds)
{
	ActiveInviteId = Invite.InviteId;
	RemainingSeconds = FMath::Max(1.0f, TimeoutSeconds);
	if (PromptText.IsValid())
	{
		PromptText->SetText(FText::FromString(
			FString::Printf(TEXT("%s has invited you to join their party."), *Invite.FromName)));
	}
	if (CountdownText.IsValid())
	{
		CountdownText->SetText(FText::FromString(
			FString::Printf(TEXT("Expires in %ds"), FMath::CeilToInt(RemainingSeconds))));
	}
	SetVisibility(EVisibility::Visible);
}

void SAethervalePartyInviteModal::DismissInvite()
{
	ActiveInviteId = 0;
	RemainingSeconds = 0.0f;
	SetVisibility(EVisibility::Collapsed);
}

void SAethervalePartyInviteModal::TickCountdown(float DeltaSeconds)
{
	if (ActiveInviteId <= 0)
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
		CountdownText->SetText(FText::FromString(
			FString::Printf(TEXT("Expires in %ds"), FMath::CeilToInt(RemainingSeconds))));
	}
}

void SAethervalePartyInviteModal::Respond(bool bAccept)
{
	const int64 InviteId = ActiveInviteId;
	DismissInvite();
	if (InviteId > 0)
	{
		OnInviteResponse.ExecuteIfBound(InviteId, bAccept);
	}
}
