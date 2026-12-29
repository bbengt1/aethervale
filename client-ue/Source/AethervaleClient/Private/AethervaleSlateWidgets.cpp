#include "AethervaleSlateWidgets.h"
#include "UI/AethervalePerfWidgets.h"
#include "UI/AethervaleCastBar.h"
#include "UI/AethervaleDraggableFrame.h"
#include "UI/AethervaleUITheme.h"
#include "UI/AethervaleUnitFrame.h"
#include "UI/AethervalePartyFrame.h"
#include "UI/AethervaleSocialWidget.h"
#include "UI/AethervaleCraftingWidget.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervaleWorldMap.h"
#include "UI/AethervaleQuestTracker.h"
#include "UI/AethervaleCharacterSheet.h"
#include "UI/AethervaleBagGrid.h"
#include "UI/AethervaleChatPanel.h"
#include "UI/AethervaleItemTooltip.h"
#include "ItemCatalog.h"
#include <string>

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SAethervaleLoginWidget::Construct(const FArguments& InArgs)
{
	OnLoginSubmitted = InArgs._OnLoginSubmitted;
	OnRegisterSubmitted = InArgs._OnRegisterSubmitted;
	LoginStore = InArgs._LoginStore;

	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(2.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(0.0f))
				[
					SNew(SBox)
					.WidthOverride(440.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBorder)
							.BorderImage(FAethervaleUITheme::WhiteBrush())
							.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
							.Padding(FMargin(24.0f, 16.0f))
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock)
									.Text(FText::FromString(TEXT("AETHERVALE")))
									.Font(FAethervaleUITheme::MakeFont(18, true))
									.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
								]
								+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 0.0f)
								[
									SNew(STextBlock)
									.Text(FText::FromString(TEXT("REALM GATEWAY  •  UE 5.9 CLIENT")))
									.Font(FAethervaleUITheme::MakeFont(9, false))
									.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(1.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(24.0f, 18.0f, 24.0f, 20.0f)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()
							[
								BuildSavedServersPanel()
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(0.72f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SAssignNew(HostBox, SEditableTextBox)
									.Text(FText::FromString(InArgs._InitialHost.IsEmpty() ? TEXT("127.0.0.1") : InArgs._InitialHost))
									.HintText(FText::FromString(TEXT("Server Host")))
									.OnTextCommitted(this, &SAethervaleLoginWidget::HandleFieldCommitted)
									.ClearKeyboardFocusOnCommit(false)
								]
								+ SHorizontalBox::Slot().FillWidth(0.28f)
								[
									SAssignNew(PortBox, SEditableTextBox)
									.Text(FText::FromString(FString::FromInt(InArgs._InitialPort > 0 ? InArgs._InitialPort : 7777)))
									.HintText(FText::FromString(TEXT("Port")))
									.OnTextCommitted(this, &SAethervaleLoginWidget::HandleFieldCommitted)
									.ClearKeyboardFocusOnCommit(false)
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
							[
								SAssignNew(EmailBox, SEditableTextBox)
								.Text(FText::FromString(InArgs._InitialEmail))
								.HintText(FText::FromString(TEXT("Email")))
								.OnTextCommitted(this, &SAethervaleLoginWidget::HandleFieldCommitted)
								.ClearKeyboardFocusOnCommit(false)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
							[
								SAssignNew(PasswordBox, SEditableTextBox)
								.HintText(FText::FromString(TEXT("Password")))
								.IsPassword(true)
								.OnTextCommitted(this, &SAethervaleLoginWidget::HandleFieldCommitted)
								.ClearKeyboardFocusOnCommit(false)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 16.0f, 0.0f, 6.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
								[
									SNew(SButton)
									.HAlign(HAlign_Center)
									.ButtonColorAndOpacity(FLinearColor(0.32f, 0.25f, 0.12f, 0.98f))
									.ContentPadding(FMargin(12.0f, 7.0f))
									.OnClicked_Lambda([this]() { return HandleSubmit(false); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("Enter Realm (Login)")))
										.Font(FAethervaleUITheme::MakeFont(10, true))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
									]
								]
								+ SHorizontalBox::Slot().FillWidth(0.5f)
								[
									SNew(SButton)
									.HAlign(HAlign_Center)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(12.0f, 7.0f))
									.OnClicked_Lambda([this]() { return HandleSubmit(true); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("Register Account")))
										.Font(FAethervaleUITheme::MakeFont(10, false))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
							[
								SAssignNew(StatusBlock, STextBlock)
								.Text(FText::FromString(TEXT("Ready to connect (protocol v0.6)")))
								.Font(FAethervaleUITheme::MakeFont(9, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
								.AutoWrapText(true)
							]
						]
					]
				]
			]
		]
	];

	if (LoginStore.IsValid())
	{
		const TArray<FAethervaleSavedServer>& Servers = LoginStore->GetServers();
		for (int32 i = 0; i < Servers.Num(); ++i)
		{
			if (Servers[i].Host == GetHostText() && FString::FromInt(Servers[i].Port) == GetPortText())
			{
				SelectedServer = i;
				SetServerNameText(Servers[i].Name);
				break;
			}
		}
		RebuildServerList();
	}
}

void SAethervaleLoginWidget::SetStatusText(const FString& Status)
{
	if (StatusBlock.IsValid())
	{
		StatusBlock->SetText(FText::FromString(Status));
	}
}

FString SAethervaleLoginWidget::GetStatusText() const
{
	return StatusBlock.IsValid() ? StatusBlock->GetText().ToString() : FString();
}

FReply SAethervaleLoginWidget::HandleSubmit(bool bRegister)
{
	const FString Host = HostBox.IsValid() ? HostBox->GetText().ToString().TrimStartAndEnd() : TEXT("127.0.0.1");
	const int32 Port = PortBox.IsValid() ? FCString::Atoi(*PortBox->GetText().ToString()) : 7777;
	const FString Email = EmailBox.IsValid() ? EmailBox->GetText().ToString().TrimStartAndEnd() : FString();
	const FString Password = PasswordBox.IsValid() ? PasswordBox->GetText().ToString() : FString();

	if (bRegister)
	{
		OnRegisterSubmitted.ExecuteIfBound(Host, Port > 0 ? Port : 7777, Email, Password);
	}
	else
	{
		OnLoginSubmitted.ExecuteIfBound(Host, Port > 0 ? Port : 7777, Email, Password);
	}
	return FReply::Handled();
}

void SAethervaleCharSelectWidget::Construct(const FArguments& InArgs)
{
	OnEnterWorld = InArgs._OnEnterWorld;
	OnDeleteCharacter = InArgs._OnDeleteCharacter;
	OnCreateCharacter = InArgs._OnCreateCharacter;
	OnLogout = InArgs._OnLogout;

	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(2.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(0.0f))
				[
					SNew(SBox)
					.WidthOverride(580.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBorder)
							.BorderImage(FAethervaleUITheme::WhiteBrush())
							.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
							.Padding(FMargin(20.0f, 12.0f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
								[
									SNew(STextBlock)
									.Text(FText::FromString(TEXT("CHARACTER SELECT  •  UP TO 5 SLOTS")))
									.Font(FAethervaleUITheme::MakeFont(13, true))
									.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(10.0f, 4.0f))
									.OnClicked_Lambda([this]() { OnLogout.ExecuteIfBound(); return FReply::Handled(); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("Logout")))
										.Font(FAethervaleUITheme::MakeFont(9, false))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
									]
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(1.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(20.0f, 14.0f, 20.0f, 18.0f)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
								.Padding(FMargin(8.0f))
								[
									SAssignNew(CharacterListBox, SVerticalBox)
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 6.0f)
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("CREATE NEW CHARACTER")))
								.Font(FAethervaleUITheme::MakeFont(10, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
							[
								SAssignNew(NewCharNameBox, SEditableTextBox)
								.HintText(FText::FromString(TEXT("Character Name (3-16 letters)")))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(10.0f, 5.0f))
									.OnClicked_Lambda([this]() {
										SelectedClassId = TEXT("warrior");
										SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
										return FReply::Handled();
									})
									[ SNew(STextBlock).Text(FText::FromString(TEXT("Warrior"))).Font(FAethervaleUITheme::MakeFont(9, false)).ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary())) ]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(10.0f, 5.0f))
									.OnClicked_Lambda([this]() {
										SelectedClassId = TEXT("mage");
										SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
										return FReply::Handled();
									})
									[ SNew(STextBlock).Text(FText::FromString(TEXT("Mage"))).Font(FAethervaleUITheme::MakeFont(9, false)).ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary())) ]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 10.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(10.0f, 5.0f))
									.OnClicked_Lambda([this]() {
										SelectedClassId = TEXT("cleric");
										SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
										return FReply::Handled();
									})
									[ SNew(STextBlock).Text(FText::FromString(TEXT("Cleric"))).Font(FAethervaleUITheme::MakeFont(9, false)).ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary())) ]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(10.0f, 5.0f))
									.OnClicked_Lambda([this]() {
										SelectedPalette = (SelectedPalette + 1) % 6;
										SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
										return FReply::Handled();
									})
									[ SNew(STextBlock).Text(FText::FromString(TEXT("Palette (0-5)"))).Font(FAethervaleUITheme::MakeFont(9, false)).ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary())) ]
								]
								+ SHorizontalBox::Slot().FillWidth(1.0f)
								[
									SNew(SButton)
									.HAlign(HAlign_Center)
									.ButtonColorAndOpacity(FLinearColor(0.32f, 0.25f, 0.12f, 0.98f))
									.ContentPadding(FMargin(10.0f, 5.0f))
									.OnClicked_Lambda([this]() { return HandleCreateClicked(); })
									[ SNew(STextBlock).Text(FText::FromString(TEXT("Create"))).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold())) ]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
							[
								SAssignNew(StatusBlock, STextBlock)
								.Text(FText::FromString(TEXT("Select a character or create a new one.")))
								.Font(FAethervaleUITheme::MakeFont(9, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
								.AutoWrapText(true)
							]
						]
					]
				]
			]
		]
	];
}

void SAethervaleCharSelectWidget::SetCharacters(const TArray<FAethervaleCharacterSummary>& Characters)
{
	CachedCharacters = Characters;
	RebuildCharacterRows();
}

void SAethervaleCharSelectWidget::SetStatusText(const FString& Status)
{
	if (StatusBlock.IsValid())
	{
		StatusBlock->SetText(FText::FromString(Status));
	}
}

void SAethervaleCharSelectWidget::RebuildCharacterRows()
{
	if (!CharacterListBox.IsValid())
	{
		return;
	}
	CharacterListBox->ClearChildren();

	if (CachedCharacters.Num() == 0)
	{
		CharacterListBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("No characters yet. Create one below.")))
		];
		return;
	}

	for (const FAethervaleCharacterSummary& Char : CachedCharacters)
	{
		const int64 CharId = Char.CharacterId;
		const FString Label = FString::Printf(
			TEXT("%s  —  Lv %d %s (Palette %d)"),
			*Char.Name,
			Char.Level,
			*Char.ClassId,
			Char.PrimaryColor
		);
		CharacterListBox->AddSlot().AutoHeight().Padding(0.0f, 3.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(Label))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f)
			[
				SNew(SButton)
				.OnClicked_Lambda([this, CharId]() { OnEnterWorld.ExecuteIfBound(CharId); return FReply::Handled(); })
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Enter World"))) ]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.OnClicked_Lambda([this, CharId]() { OnDeleteCharacter.ExecuteIfBound(CharId); return FReply::Handled(); })
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Delete"))) ]
			]
		];
	}
}

FReply SAethervaleCharSelectWidget::HandleCreateClicked()
{
	const FString Name = NewCharNameBox.IsValid() ? NewCharNameBox->GetText().ToString().TrimStartAndEnd() : FString();
	if (Name.IsEmpty())
	{
		SetStatusText(TEXT("Enter a character name first."));
		return FReply::Handled();
	}
	OnCreateCharacter.ExecuteIfBound(Name, SelectedClassId, SelectedPalette, SelectedPalette);
	return FReply::Handled();
}

void SAethervaleZoneChatWidget::Construct(const FArguments& InArgs)
{
	OnChatSubmitted = InArgs._OnChatSubmitted;
	OnReturnToCharSelect = InArgs._OnReturnToCharSelect;
	OnAbilitySlotClicked = InArgs._OnAbilitySlotClicked;
	OnClearTargetClicked = InArgs._OnClearTargetClicked;
	OnLootNearbyClicked = InArgs._OnLootNearbyClicked;
	OnItemEquipClicked = InArgs._OnItemEquipClicked;
	OnItemUnequipClicked = InArgs._OnItemUnequipClicked;
	OnItemUseClicked = InArgs._OnItemUseClicked;
	OnItemDropClicked = InArgs._OnItemDropClicked;
	OnQuestAcceptClicked = InArgs._OnQuestAcceptClicked;
	OnQuestAbandonClicked = InArgs._OnQuestAbandonClicked;
	OnQuestTurnInClicked = InArgs._OnQuestTurnInClicked;
	OnVendorBuyClicked = InArgs._OnVendorBuyClicked;
	OnVendorSellClicked = InArgs._OnVendorSellClicked;
	OnMuteToggleClicked = InArgs._OnMuteToggleClicked;
	OnMouseSensitivityChanged = InArgs._OnMouseSensitivityChanged;
	OnPartyMemberClicked = InArgs._OnPartyMemberClicked;
	OnPartyKickClicked = InArgs._OnPartyKickClicked;
	OnPartyLeaveClicked = InArgs._OnPartyLeaveClicked;
	OnPartyInviteResponded = InArgs._OnPartyInviteResponded;
	OnInviteTargetClicked = InArgs._OnInviteTargetClicked;
	OnFriendAddClicked = InArgs._OnFriendAddClicked;
	OnFriendRemoveClicked = InArgs._OnFriendRemoveClicked;
	OnGuildCreateClicked = InArgs._OnGuildCreateClicked;
	OnGuildInviteClicked = InArgs._OnGuildInviteClicked;
	OnGuildInviteResponded = InArgs._OnGuildInviteResponded;
	OnGuildKickClicked = InArgs._OnGuildKickClicked;
	OnGuildPromoteClicked = InArgs._OnGuildPromoteClicked;
	OnGuildSetMotdClicked = InArgs._OnGuildSetMotdClicked;
	OnGuildLeaveClicked = InArgs._OnGuildLeaveClicked;
	OnGuildDisbandClicked = InArgs._OnGuildDisbandClicked;
	OnCraftClicked = InArgs._OnCraftClicked;

	FAethervaleHudLayoutStore::LoadFromFile(FAethervaleHudLayoutStore::GetDefaultLayoutFilePath(), SavedLayoutOffsets);
	auto GetSavedOffset = [this](const TCHAR* Id) -> FVector2D
	{
		if (const FVector2D* Found = SavedLayoutOffsets.Find(FString(Id)))
		{
			return *Found;
		}
		return FVector2D::ZeroVector;
	};

	ChildSlot
	[
		SNew(SOverlay)
		// Top-left Status Bar + Ornate Draggable Player Unit Frame (ADR-0014 Phase 13A)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 6.0f)
			[
				FAethervaleUITheme::MakeOrnatePanel(
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 10.0f, 0.0f)
					[
						SAssignNew(HudStatusBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						.Text(FText::FromString(TEXT("Zone 1: Aethervale | Connected")))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]() { ToggleCharacterSheet(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Char [C]"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]() { ToggleInventory(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Bag [B]"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]() { ToggleWorldMap(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Map [M]"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.ToolTipText(FText::FromString(TEXT("Toggle sound (/mute, /volume <bus> <0-100>)")))
						.OnClicked_Lambda([this]() { OnMuteToggleClicked.ExecuteIfBound(); return FReply::Handled(); })
						[ SAssignNew(AudioMuteLabel, STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Sound: On"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.ToolTipText(FText::FromString(TEXT("Settings & Mouse Sensitivity [O / F10 / Esc]")))
						.OnClicked_Lambda([this]() { ToggleSettingsPanel(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Settings"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 5.0f, 0.0f)
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]() { ResetHudLayout(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Reset UI"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]() { OnReturnToCharSelect.ExecuteIfBound(); return FReply::Handled(); })
						[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("Char Select"))) ]
					],
					FMargin(8.0f, 4.0f),
					FAethervaleUITheme::GoldTrimMuted(),
					FAethervaleUITheme::ObsidianBg())
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Left)
			[
				SAssignNew(PlayerDragFrame, SAethervaleDraggableFrame)
				.FrameId(TEXT("player_frame"))
				.InitialOffset(GetSavedOffset(TEXT("player_frame")))
				.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
				[
					SAssignNew(PlayerUnitFrame, SAethervaleUnitFrame)
					.bIsPlayerFrame(true)
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Left)
			.Padding(0.0f, 8.0f, 0.0f, 0.0f)
			[
				SAssignNew(PartyFrameWidget, SAethervalePartyFrame)
				.OnMemberClicked_Lambda([this](int64 EntityId) { OnPartyMemberClicked.ExecuteIfBound(EntityId); })
				.OnKickClicked_Lambda([this](int64 CharId) { OnPartyKickClicked.ExecuteIfBound(CharId); })
				.OnLeaveClicked_Lambda([this]() { OnPartyLeaveClicked.ExecuteIfBound(); })
			]
		]
		// Top-center Ornate Draggable Target Unit Frame
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f, 52.0f, 16.0f, 16.0f))
		[
			SAssignNew(TargetDragFrame, SAethervaleDraggableFrame)
			.FrameId(TEXT("target_frame"))
			.InitialOffset(GetSavedOffset(TEXT("target_frame")))
			.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SAssignNew(TargetUnitFrame, SAethervaleUnitFrame)
					.bIsPlayerFrame(false)
					.OnClearTargetClicked_Lambda([this]() { OnClearTargetClicked.ExecuteIfBound(); })
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.HAlign(HAlign_Right)
				.Padding(0.0f, 2.0f, 0.0f, 0.0f)
				[
					SAssignNew(InviteTargetContainer, SBorder)
					.Visibility(EVisibility::Collapsed)
					.BorderImage(FAethervaleUITheme::WhiteBrush())
					.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
					.Padding(FMargin(2.0f))
					[
						SNew(SButton)
						.ContentPadding(FMargin(6.0f, 2.0f))
						.OnClicked_Lambda([this]()
						{
							if (!CurrentTargetDisplayName.IsEmpty())
							{
								OnInviteTargetClicked.ExecuteIfBound(CurrentTargetDisplayName);
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Invite to Party")))
							.Font(FAethervaleUITheme::MakeFont(8, true))
							.ColorAndOpacity(FSlateColor(FLinearColor(0.667f, 0.671f, 0.996f, 1.0f)))
						]
					]
				]
			]
		]
		// Top-center Party Invite Modal (ADR-0018 Phase 17C)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 156.0f, 0.0f, 0.0f))
		[
			SAssignNew(PartyInviteModal, SAethervalePartyInviteModal)
			.OnInviteResponse_Lambda([this](int64 InviteId, bool bAccept)
			{
				OnPartyInviteResponded.ExecuteIfBound(InviteId, bAccept);
			})
		]
		// Top-center Guild Invite Modal (ADR-0019 Phase 18B)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 240.0f, 0.0f, 0.0f))
		[
			SAssignNew(GuildInviteModal, SAethervaleGuildInviteModal)
			.OnInviteResponse_Lambda([this](int64 GuildId, bool bAccept)
			{
				OnGuildInviteResponded.ExecuteIfBound(GuildId, bAccept);
			})
		]
		// Centered Tabbed Social Window (O key, ADR-0019 Phase 18B)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(SocialWidget, SAethervaleSocialWidget)
			.OnFriendAdd_Lambda([this](const FString& Name) { OnFriendAddClicked.ExecuteIfBound(Name); })
			.OnFriendRemove_Lambda([this](const FString& Name) { OnFriendRemoveClicked.ExecuteIfBound(Name); })
			.OnWhisperFriend_Lambda([this](const FString& Name) { PrefillWhisper(Name); })
			.OnGuildCreate_Lambda([this](const FString& Name) { OnGuildCreateClicked.ExecuteIfBound(Name); })
			.OnGuildInvite_Lambda([this](const FString& Name) { OnGuildInviteClicked.ExecuteIfBound(Name); })
			.OnGuildKick_Lambda([this](const FString& Name) { OnGuildKickClicked.ExecuteIfBound(Name); })
			.OnGuildPromote_Lambda([this](const FString& Name, const FString& Rank) { OnGuildPromoteClicked.ExecuteIfBound(Name, Rank); })
			.OnGuildSetMotd_Lambda([this](const FString& Motd) { OnGuildSetMotdClicked.ExecuteIfBound(Motd); })
			.OnGuildLeave_Lambda([this]() { OnGuildLeaveClicked.ExecuteIfBound(); })
			.OnGuildDisband_Lambda([this]() { OnGuildDisbandClicked.ExecuteIfBound(); })
		]
		// Centered Crafting Window (ADR-0019 Phase 18C)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(CraftingWidget, SAethervaleCraftingWidget)
			.OnCraftClicked_Lambda([this](int64 StationId, const FString& RecipeId)
			{
				OnCraftClicked.ExecuteIfBound(StationId, RecipeId);
			})
		]
		// Top-right Ornate Minimap + Collapsible Quest Tracker (ADR-0014 Phase 13B)
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SAssignNew(MinimapDragFrame, SAethervaleDraggableFrame)
				.FrameId(TEXT("minimap"))
				.InitialOffset(GetSavedOffset(TEXT("minimap")))
				.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
				[
					SAssignNew(MinimapWidget, SAethervaleMinimap)
					.OnToggleWorldMapClicked_Lambda([this]() { ToggleWorldMap(); })
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			[
				SAssignNew(QuestTrackerDragFrame, SAethervaleDraggableFrame)
				.FrameId(TEXT("quest_tracker"))
				.InitialOffset(GetSavedOffset(TEXT("quest_tracker")))
				.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
				[
					SAssignNew(QuestTrackerWidget, SAethervaleQuestTracker)
				]
			]
		]
		// Center Full-Zone World Map Overlay [M] (ADR-0014 Phase 13B)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(WorldMapWidget, SAethervaleWorldMap)
		]
		// Center-left Quest Dialog Modal (Captain Aldric)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(QuestDialogContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(2.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(0.0f))
				[
					SNew(SBox)
					.WidthOverride(440.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBorder)
							.BorderImage(FAethervaleUITheme::WhiteBrush())
							.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
							.Padding(FMargin(14.0f, 10.0f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
								[
									SAssignNew(QuestDialogHeaderBlock, STextBlock)
									.Text(FText::FromString(TEXT("Captain Aldric — Quests")))
									.Font(FAethervaleUITheme::MakeFont(12, true))
									.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(7.0f, 2.0f))
									.OnClicked_Lambda([this]() { CloseQuestDialog(); return FReply::Handled(); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("X")))
										.Font(FAethervaleUITheme::MakeFont(9, true))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
									]
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(1.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(12.0f)
						[
							SNew(SBorder)
							.BorderImage(FAethervaleUITheme::WhiteBrush())
							.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
							.Padding(FMargin(8.0f))
							[
								SNew(SBox)
								.MaxDesiredHeight(320.0f)
								[
									SNew(SScrollBox)
									+ SScrollBox::Slot()
									[
										SAssignNew(QuestDialogListBox, SVerticalBox)
									]
								]
							]
						]
					]
				]
			]
		]
		// Center-left Vendor Buy/Sell Panel (Merchant Mara)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(VendorContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(2.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(0.0f))
				[
					SNew(SBox)
					.WidthOverride(460.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBorder)
							.BorderImage(FAethervaleUITheme::WhiteBrush())
							.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
							.Padding(FMargin(14.0f, 10.0f))
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
								[
									SAssignNew(VendorHeaderBlock, STextBlock)
									.Text(FText::FromString(TEXT("Merchant Mara  •  Your Gold: 0g")))
									.Font(FAethervaleUITheme::MakeFont(12, true))
									.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
									.ContentPadding(FMargin(7.0f, 2.0f))
									.OnClicked_Lambda([this]() { CloseVendorPanel(); return FReply::Handled(); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("X")))
										.Font(FAethervaleUITheme::MakeFont(9, true))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
									]
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(1.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(12.0f)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("BUY STOCK")))
								.Font(FAethervaleUITheme::MakeFont(9, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
								.Padding(FMargin(8.0f))
								[
									SNew(SBox)
									.MaxDesiredHeight(180.0f)
									[
										SNew(SScrollBox)
										+ SScrollBox::Slot()
										[
											SAssignNew(VendorStockListBox, SVerticalBox)
										]
									]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 4.0f)
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("SELL FROM BAG")))
								.Font(FAethervaleUITheme::MakeFont(9, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SBorder)
								.BorderImage(FAethervaleUITheme::WhiteBrush())
								.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
								.Padding(FMargin(8.0f))
								[
									SNew(SBox)
									.MaxDesiredHeight(140.0f)
									[
										SNew(SScrollBox)
										+ SScrollBox::Slot()
										[
											SAssignNew(VendorSellListBox, SVerticalBox)
										]
									]
								]
							]
						]
					]
				]
			]
		]
		// Centered Settings Panel (Mouse Sensitivity, persisted in GameUserSettings.ini)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SAssignNew(SettingsContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.5f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
				.Padding(FMargin(16.0f))
				[
					SNew(SBox)
					.WidthOverride(360.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("SETTINGS")))
								.Font(FAethervaleUITheme::MakeFont(12, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.ContentPadding(FMargin(8.0f, 2.0f))
								.OnClicked_Lambda([this]() { SetSettingsPanelOpen(false); return FReply::Handled(); })
								[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, true)).Text(FText::FromString(TEXT("Close [Esc]"))) ]
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 4.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("Mouse Camera & Turn Sensitivity")))
								.Font(FAethervaleUITheme::MakeFont(10, true))
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SAssignNew(MouseSensitivityValueText, STextBlock)
								.Text(FText::FromString(TEXT("1.00x")))
								.Font(FAethervaleUITheme::MakeFont(10, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 10.0f)
						[
							SAssignNew(MouseSensitivitySlider, SSlider)
							.MinValue(0.25f)
							.MaxValue(3.0f)
							.StepSize(0.05f)
							.Value_Lambda([this]() { return MouseSensitivityScale; })
							.OnValueChanged_Lambda([this](float NewVal)
							{
								SetMouseSensitivityScale(NewVal);
								OnMouseSensitivityChanged.ExecuteIfBound(MouseSensitivityScale);
							})
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton).HAlign(HAlign_Center)
								.OnClicked_Lambda([this]() { SetMouseSensitivityScale(0.5f); OnMouseSensitivityChanged.ExecuteIfBound(MouseSensitivityScale); return FReply::Handled(); })
								[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, false)).Text(FText::FromString(TEXT("0.5x"))) ]
							]
							+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton).HAlign(HAlign_Center)
								.OnClicked_Lambda([this]() { SetMouseSensitivityScale(1.0f); OnMouseSensitivityChanged.ExecuteIfBound(MouseSensitivityScale); return FReply::Handled(); })
								[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, true)).Text(FText::FromString(TEXT("1.0x"))) ]
							]
							+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton).HAlign(HAlign_Center)
								.OnClicked_Lambda([this]() { SetMouseSensitivityScale(1.5f); OnMouseSensitivityChanged.ExecuteIfBound(MouseSensitivityScale); return FReply::Handled(); })
								[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, false)).Text(FText::FromString(TEXT("1.5x"))) ]
							]
							+ SHorizontalBox::Slot().FillWidth(1.0f)
							[
								SNew(SButton).HAlign(HAlign_Center)
								.OnClicked_Lambda([this]() { SetMouseSensitivityScale(2.0f); OnMouseSensitivityChanged.ExecuteIfBound(MouseSensitivityScale); return FReply::Handled(); })
								[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, false)).Text(FText::FromString(TEXT("2.0x"))) ]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SAssignNew(GraphicsQuickSettings, SAethervaleGraphicsQuickSettings)
						]
					]
				]
			]
		]
		// Right-side Toggleable Inventory & Equipment Drawer
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(InventoryContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.06f, 0.08f, 0.12f, 0.90f))
			.Padding(FMargin(12.0f))
			[
				SNew(SBox)
				.WidthOverride(340.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SAssignNew(InventoryHeaderBlock, STextBlock)
						.Text(FText::FromString(TEXT("Inventory | 0g | Power +0 | Armor +0")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 2.0f)
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("Equipped:")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SAssignNew(EquipmentListBox, SVerticalBox)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f)
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("Bag:")))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox)
						.MaxDesiredHeight(220.0f)
						[
							SNew(SScrollBox)
							+ SScrollBox::Slot()
							[
								SAssignNew(BagListBox, SVerticalBox)
							]
						]
					]
				]
			]
		]
		// Bottom-center Nearby Loot Prompt + 4-Slot Ability Hotbar
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(16.0f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SAssignNew(LootPromptContainer, SBorder)
				.Visibility(EVisibility::Collapsed)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FLinearColor(0.20f, 0.16f, 0.04f, 0.88f))
				.Padding(FMargin(10.0f, 6.0f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SAssignNew(LootPromptBlock, STextBlock)
						.Text(FText::FromString(TEXT("Loot nearby")))
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnLootNearbyClicked.ExecuteIfBound(); return FReply::Handled(); })
						[ SNew(STextBlock).Text(FText::FromString(TEXT("[E] Interact"))) ]
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SAssignNew(CastBarDragFrame, SAethervaleDraggableFrame)
				.FrameId(TEXT("cast_bar"))
				.InitialOffset(GetSavedOffset(TEXT("cast_bar")))
				.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
				[
					SAssignNew(SpellCastBar, SAethervaleCastBar)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SAssignNew(ActionBarDragFrame, SAethervaleDraggableFrame)
				.FrameId(TEXT("action_bar"))
				.InitialOffset(GetSavedOffset(TEXT("action_bar")))
				.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
				[
					SAssignNew(ActionBarWidget, SAethervaleActionBar)
					.OnSlotClicked_Lambda([this](int32 SlotIdx) { OnAbilitySlotClicked.ExecuteIfBound(SlotIdx); })
				]
			]
		]
		// Bottom-left Zone Chat & Combat Log HUD
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(ChatPanelWidget, SAethervaleChatPanel)
			.OnChatSubmitted_Lambda([this](const FString& Msg) { OnChatSubmitted.ExecuteIfBound(Msg); })
		]
		// Center-left Draggable Character Sheet [C] (ADR-0014 Phase 13C)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(CharacterSheetDragFrame, SAethervaleDraggableFrame)
			.FrameId(TEXT("character_sheet"))
			.InitialOffset(GetSavedOffset(TEXT("character_sheet")))
			.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
			[
				SAssignNew(CharacterSheetWidget, SAethervaleCharacterSheet)
				.OnUnequipSlot_Lambda([this](const FString& SlotName) { OnItemUnequipClicked.ExecuteIfBound(SlotName); })
			]
		]
		// Bottom-right Draggable Bag Grid [B] / [I] (ADR-0014 Phase 13C)
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(16.0f, 16.0f, 16.0f, 96.0f))
		[
			SAssignNew(BagGridDragFrame, SAethervaleDraggableFrame)
			.FrameId(TEXT("bag_grid"))
			.InitialOffset(GetSavedOffset(TEXT("bag_grid")))
			.OnOffsetCommitted(this, &SAethervaleZoneChatWidget::HandleFrameOffsetCommitted)
			[
				SAssignNew(BagGridWidget, SAethervaleBagGrid)
				.OnEquipSlot_Lambda([this](int32 SlotIdx) { OnItemEquipClicked.ExecuteIfBound(SlotIdx); })
				.OnUseSlot_Lambda([this](int32 SlotIdx) { OnItemUseClicked.ExecuteIfBound(SlotIdx); })
				.OnDropSlot_Lambda([this](int32 SlotIdx) { OnItemDropClicked.ExecuteIfBound(SlotIdx); })
				.OnSellSlot_Lambda([this](int32 SlotIdx) { OnVendorSellClicked.ExecuteIfBound(CachedVendorCatalog.NpcEntityId, SlotIdx, 1); })
			]
		]
	];
	if (TargetUnitFrame.IsValid())
	{
		TargetUnitFrame->SetVisibility(EVisibility::Collapsed);
	}
}

void SAethervaleZoneChatWidget::AppendChatMessage(const FString& Line)
{
	if (ChatPanelWidget.IsValid())
	{
		ChatPanelWidget->AppendMessage(Line);
	}
}

void SAethervaleZoneChatWidget::SetHudStatus(const FString& StatusLine)
{
	if (HudStatusBlock.IsValid())
	{
		HudStatusBlock->SetText(FText::FromString(StatusLine));
	}
}

void SAethervaleZoneChatWidget::SetPlayerVitals(const FAethervaleEntityState& SelfState)
{
	if (PlayerUnitFrame.IsValid())
	{
		PlayerUnitFrame->UpdatePlayerState(SelfState);
	}
	if (CharacterSheetWidget.IsValid())
	{
		FString ClassLabel = SelfState.ClassId.IsEmpty() ? SelfState.Archetype : SelfState.ClassId;
		if (!ClassLabel.IsEmpty())
		{
			ClassLabel = ClassLabel.Left(1).ToUpper() + ClassLabel.Mid(1).ToLower();
		}
		CharacterSheetWidget->UpdateCharacterIdentity(SelfState.Name, ClassLabel, SelfState.Level);
	}
	if (SelfState.Hp <= 0 || SelfState.State.Equals(TEXT("dead"), ESearchCase::IgnoreCase))
	{
		CancelSpellCast();
	}
}

void SAethervaleZoneChatWidget::SetTargetVitals(bool bHasTarget, const FString& TargetLine, float TargetHpFraction)
{
	if (TargetUnitFrame.IsValid())
	{
		TargetUnitFrame->UpdateTargetSummaryFallback(bHasTarget, TargetLine, TargetHpFraction);
	}
}

void SAethervaleZoneChatWidget::SetTargetEntityVitals(
	bool bHasTarget,
	const FString& DisplayName,
	int32 Level,
	const FString& EntityKind,
	const FString& Archetype,
	int32 Hp,
	int32 MaxHp,
	const FString& StateText,
	const TArray<FAethervaleStatusEffect>& Effects)
{
	CurrentTargetDisplayName = bHasTarget ? DisplayName : FString();
	if (TargetUnitFrame.IsValid())
	{
		TargetUnitFrame->UpdateTargetState(bHasTarget, DisplayName, Level, EntityKind, Archetype, Hp, MaxHp, StateText, Effects);
	}
	if (InviteTargetContainer.IsValid())
	{
		const bool bCanInvite = bHasTarget && EntityKind.Equals(TEXT("player"), ESearchCase::IgnoreCase);
		InviteTargetContainer->SetVisibility(bCanInvite ? EVisibility::Visible : EVisibility::Collapsed);
	}
}

void SAethervaleZoneChatWidget::SetHotbarLabels(const TArray<FString>& Labels)
{
	if (!ActionBarWidget.IsValid())
	{
		return;
	}
	TArray<FAethervaleActionSlotView> Views;
	Views.Reserve(Labels.Num());
	for (int32 i = 0; i < Labels.Num(); ++i)
	{
		FAethervaleActionSlotView SlotView;
		SlotView.Keybind = FString::Printf(TEXT("%d"), i + 1);
		SlotView.DisplayName = Labels[i];
		SlotView.ShortGlyph = Labels[i].Left(2).ToUpper();
		SlotView.bAssigned = !Labels[i].IsEmpty();
		Views.Add(SlotView);
	}
	ActionBarWidget->UpdateSlots(Views);
}

void SAethervaleZoneChatWidget::SetActionBarSlots(const TArray<FAethervaleActionSlotView>& SlotViews)
{
	if (ActionBarWidget.IsValid())
	{
		ActionBarWidget->UpdateSlots(SlotViews);
	}
}

void SAethervaleZoneChatWidget::StartSpellCast(const FString& SpellName, float DurationSec)
{
	if (SpellCastBar.IsValid())
	{
		SpellCastBar->StartCast(SpellName, DurationSec);
	}
}

void SAethervaleZoneChatWidget::TickSpellCast(float DeltaSeconds)
{
	if (SpellCastBar.IsValid())
	{
		SpellCastBar->TickCast(DeltaSeconds);
	}
}

void SAethervaleZoneChatWidget::CancelSpellCast()
{
	if (SpellCastBar.IsValid())
	{
		SpellCastBar->CancelCast();
	}
}

bool SAethervaleZoneChatWidget::IsSpellCasting() const
{
	return SpellCastBar.IsValid() && SpellCastBar->IsCasting();
}

void SAethervaleZoneChatWidget::ResetHudLayout()
{
	SavedLayoutOffsets.Reset();
	if (PlayerDragFrame.IsValid()) { PlayerDragFrame->ResetOffset(); }
	if (TargetDragFrame.IsValid()) { TargetDragFrame->ResetOffset(); }
	if (CastBarDragFrame.IsValid()) { CastBarDragFrame->ResetOffset(); }
	if (ActionBarDragFrame.IsValid()) { ActionBarDragFrame->ResetOffset(); }
	if (MinimapDragFrame.IsValid()) { MinimapDragFrame->ResetOffset(); }
	if (QuestTrackerDragFrame.IsValid()) { QuestTrackerDragFrame->ResetOffset(); }
	if (CharacterSheetDragFrame.IsValid()) { CharacterSheetDragFrame->ResetOffset(); }
	if (BagGridDragFrame.IsValid()) { BagGridDragFrame->ResetOffset(); }
	FAethervaleHudLayoutStore::SaveToFile(FAethervaleHudLayoutStore::GetDefaultLayoutFilePath(), SavedLayoutOffsets);
}

void SAethervaleZoneChatWidget::HandleFrameOffsetCommitted(const FString& FrameId, FVector2D NewOffset)
{
	SavedLayoutOffsets.Add(FrameId, NewOffset);
	FAethervaleHudLayoutStore::SaveToFile(FAethervaleHudLayoutStore::GetDefaultLayoutFilePath(), SavedLayoutOffsets);
}

void SAethervaleZoneChatWidget::SetNearbyLoot(bool bHasLoot, const FString& LootSummary)
{
	if (LootPromptContainer.IsValid())
	{
		LootPromptContainer->SetVisibility(bHasLoot ? EVisibility::Visible : EVisibility::Collapsed);
	}
	if (LootPromptBlock.IsValid() && bHasLoot)
	{
		LootPromptBlock->SetText(FText::FromString(LootSummary));
	}
}

void SAethervaleZoneChatWidget::SetInventory(const FAethervaleInventoryData& Inventory)
{
	CachedInventory = Inventory;
	if (InventoryHeaderBlock.IsValid())
	{
		InventoryHeaderBlock->SetText(FText::FromString(FString::Printf(
			TEXT("Inventory | %dg | MaxHP %d (+%d) | Power +%d | Armor +%d"),
			CachedInventory.Gold,
			CachedInventory.Stats.MaxHp,
			CachedInventory.Stats.BonusHp,
			CachedInventory.Stats.BonusPower,
			CachedInventory.Stats.BonusArmor
		)));
	}
	if (CharacterSheetWidget.IsValid())
	{
		CharacterSheetWidget->UpdateInventory(Inventory);
	}
	if (CraftingWidget.IsValid())
	{
		CraftingWidget->UpdateInventory(Inventory);
	}
	if (BagGridWidget.IsValid())
	{
		BagGridWidget->UpdateInventory(Inventory);
	}
	RebuildInventoryRows();
	if (bVendorPanelOpen)
	{
		RebuildVendorRows();
	}
}

void SAethervaleZoneChatWidget::ToggleInventory()
{
	SetBagOpen(!IsBagOpen());
}

void SAethervaleZoneChatWidget::SetBagOpen(bool bOpen)
{
	bInventoryOpen = bOpen;
	if (BagGridWidget.IsValid())
	{
		BagGridWidget->SetBagOpen(bOpen);
	}
	if (InventoryContainer.IsValid())
	{
		InventoryContainer->SetVisibility(EVisibility::Collapsed);
	}
}

bool SAethervaleZoneChatWidget::IsBagOpen() const
{
	return BagGridWidget.IsValid() && BagGridWidget->IsBagOpen();
}

void SAethervaleZoneChatWidget::ToggleCharacterSheet()
{
	SetCharacterSheetOpen(!IsCharacterSheetOpen());
}

void SAethervaleZoneChatWidget::SetCharacterSheetOpen(bool bOpen)
{
	if (CharacterSheetWidget.IsValid())
	{
		CharacterSheetWidget->SetSheetOpen(bOpen);
	}
}

bool SAethervaleZoneChatWidget::IsCharacterSheetOpen() const
{
	return CharacterSheetWidget.IsValid() && CharacterSheetWidget->IsSheetOpen();
}

bool SAethervaleZoneChatWidget::IsChatInputFocused() const
{
	const bool bChatFocused = ChatPanelWidget.IsValid() && ChatPanelWidget->IsChatInputFocused();
	const bool bSocialFocused = SocialWidget.IsValid() && SocialWidget->IsAnyTextInputFocused();
	return bChatFocused || bSocialFocused;
}

void SAethervaleZoneChatWidget::RebuildInventoryRows()
{
	if (EquipmentListBox.IsValid())
	{
		EquipmentListBox->ClearChildren();
		const TPair<FString, FString> EquipSlots[] = {
			{TEXT("weapon"), CachedInventory.Equipment.Weapon},
			{TEXT("head"), CachedInventory.Equipment.Head},
			{TEXT("chest"), CachedInventory.Equipment.Chest},
			{TEXT("trinket"), CachedInventory.Equipment.Trinket},
		};
		for (const auto& Pair : EquipSlots)
		{
			const FString SlotName = Pair.Key;
			const FString ItemLabel = Pair.Value.IsEmpty() ? TEXT("(empty)") : Pair.Value;
			EquipmentListBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Printf(TEXT("%s: %s"), *SlotName, *ItemLabel)))
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.IsEnabled(!Pair.Value.IsEmpty())
					.OnClicked_Lambda([this, SlotName]() { OnItemUnequipClicked.ExecuteIfBound(SlotName); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Unequip"))) ]
				]
			];
		}
	}

	if (BagListBox.IsValid())
	{
		BagListBox->ClearChildren();
		if (CachedInventory.Bag.Num() == 0)
		{
			BagListBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("(Bag is empty)")))
			];
			return;
		}

		for (const FAethervaleBagSlot& Slot : CachedInventory.Bag)
		{
			const int32 BagSlotIdx = Slot.Slot;
			BagListBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Printf(TEXT("[%d] %s x%d"), BagSlotIdx, *Slot.ItemId, Slot.Quantity)))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.OnClicked_Lambda([this, BagSlotIdx]() { OnItemEquipClicked.ExecuteIfBound(BagSlotIdx); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Eq"))) ]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.OnClicked_Lambda([this, BagSlotIdx]() { OnItemUseClicked.ExecuteIfBound(BagSlotIdx); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Use"))) ]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.OnClicked_Lambda([this, BagSlotIdx]() { OnItemDropClicked.ExecuteIfBound(BagSlotIdx); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Drop"))) ]
				]
			];
		}
	}
}

void SAethervaleZoneChatWidget::HandleChatCommitted(const FText& Text, ETextCommit::Type CommitType)
{
	if (CommitType != ETextCommit::OnEnter)
	{
		return;
	}
	const FString Trimmed = Text.ToString().TrimStartAndEnd();
	if (!Trimmed.IsEmpty())
	{
		OnChatSubmitted.ExecuteIfBound(Trimmed);
	}
	if (ChatInputBox.IsValid())
	{
		ChatInputBox->SetText(FText::GetEmpty());
	}
}

void SAethervaleZoneChatWidget::SetQuests(const TArray<FAethervaleQuestEntry>& Quests)
{
	CachedQuests = Quests;
	if (QuestTrackerWidget.IsValid())
	{
		QuestTrackerWidget->UpdateQuests(Quests);
	}
	RebuildQuestTracker();
	if (bQuestDialogOpen)
	{
		RebuildQuestDialogRows();
	}
}

void SAethervaleZoneChatWidget::OpenQuestDialog(int64 NpcEntityId, const FString& NpcName)
{
	CloseVendorPanel();
	ActiveQuestNpcId = NpcEntityId;
	ActiveQuestNpcName = NpcName.IsEmpty() ? TEXT("Captain Aldric") : NpcName;
	bQuestDialogOpen = true;
	if (QuestDialogHeaderBlock.IsValid())
	{
		QuestDialogHeaderBlock->SetText(FText::FromString(FString::Printf(TEXT("%s — Quests"), *ActiveQuestNpcName)));
	}
	if (QuestDialogContainer.IsValid())
	{
		QuestDialogContainer->SetVisibility(EVisibility::Visible);
	}
	RebuildQuestDialogRows();
}

void SAethervaleZoneChatWidget::CloseQuestDialog()
{
	bQuestDialogOpen = false;
	if (QuestDialogContainer.IsValid())
	{
		QuestDialogContainer->SetVisibility(EVisibility::Collapsed);
	}
}

void SAethervaleZoneChatWidget::OpenVendorPanel(const FAethervaleVendorCatalogData& Catalog)
{
	CloseQuestDialog();
	CachedVendorCatalog = Catalog;
	bVendorPanelOpen = true;
	if (BagGridWidget.IsValid()) { BagGridWidget->SetVendorOpen(true); }
	if (VendorContainer.IsValid())
	{
		VendorContainer->SetVisibility(EVisibility::Visible);
	}
	RebuildVendorRows();
}

void SAethervaleZoneChatWidget::CloseVendorPanel()
{
	bVendorPanelOpen = false;
	if (BagGridWidget.IsValid()) { BagGridWidget->SetVendorOpen(false); }
	if (VendorContainer.IsValid())
	{
		VendorContainer->SetVisibility(EVisibility::Collapsed);
	}
}

void SAethervaleZoneChatWidget::RebuildQuestTracker()
{
	if (!QuestTrackerListBox.IsValid() || !QuestTrackerContainer.IsValid())
	{
		return;
	}
	QuestTrackerListBox->ClearChildren();

	int32 ActiveCount = 0;
	for (const FAethervaleQuestEntry& Q : CachedQuests)
	{
		if (Q.Status != TEXT("in_progress") && Q.Status != TEXT("ready"))
		{
			continue;
		}
		++ActiveCount;
		const bool bReady = (Q.Status == TEXT("ready"));
		const FString Line = bReady
			? FString::Printf(TEXT("[READY] %s — Return to Captain Aldric"), *Q.Title)
			: FString::Printf(TEXT("%s: %s (%d/%d)"), *Q.Title, *Q.ObjectiveText, Q.Progress, Q.Required);
		QuestTrackerListBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Line))
			.AutoWrapText(true)
			.ColorAndOpacity(FSlateColor(bReady
				? FLinearColor(0.45f, 0.96f, 0.55f, 1.0f)
				: FLinearColor(0.92f, 0.94f, 0.98f, 1.0f)))
		];
	}

	QuestTrackerContainer->SetVisibility(ActiveCount > 0 ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleZoneChatWidget::RebuildQuestDialogRows()
{
	if (!QuestDialogListBox.IsValid())
	{
		return;
	}
	QuestDialogListBox->ClearChildren();

	if (CachedQuests.Num() == 0)
	{
		QuestDialogListBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("No quests available right now.")))
		];
		return;
	}

	for (const FAethervaleQuestEntry& Q : CachedQuests)
	{
		const FString QuestIdCopy = Q.QuestId;
		const int64 NpcIdCopy = ActiveQuestNpcId;

		FString RewardStr = FString::Printf(TEXT("Rewards: %d XP, %dg"), Q.RewardXp, Q.RewardGold);
		for (const FAethervaleQuestRewardItem& RI : Q.RewardItems)
		{
			const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(TCHAR_TO_UTF8(*RI.ItemId));
			const FString ItemLabel = Def ? UTF8_TO_TCHAR(std::string(Def->name).c_str()) : RI.ItemId;
			RewardStr += FString::Printf(TEXT(", %dx %s"), RI.Quantity, *ItemLabel);
		}

		const FString StatusTag = Q.Status.ToUpper();
		const FString HeaderLine = FString::Printf(
			TEXT("[%s] %s (%d/%d)"),
			*StatusTag,
			*Q.Title,
			Q.Progress,
			Q.Required
		);

		TSharedRef<SHorizontalBox> ActionRow = SNew(SHorizontalBox);
		if (Q.Status == TEXT("available"))
		{
			ActionRow->AddSlot().AutoWidth().Padding(0.0f, 4.0f, 6.0f, 0.0f)
			[
				SNew(SButton)
				.OnClicked_Lambda([this, NpcIdCopy, QuestIdCopy]()
				{
					OnQuestAcceptClicked.ExecuteIfBound(NpcIdCopy, QuestIdCopy);
					return FReply::Handled();
				})
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Accept"))) ]
			];
		}
		else if (Q.Status == TEXT("ready"))
		{
			ActionRow->AddSlot().AutoWidth().Padding(0.0f, 4.0f, 6.0f, 0.0f)
			[
				SNew(SButton)
				.OnClicked_Lambda([this, NpcIdCopy, QuestIdCopy]()
				{
					OnQuestTurnInClicked.ExecuteIfBound(NpcIdCopy, QuestIdCopy);
					return FReply::Handled();
				})
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Turn In"))) ]
			];
		}
		else if (Q.Status == TEXT("in_progress"))
		{
			ActionRow->AddSlot().AutoWidth().Padding(0.0f, 4.0f, 6.0f, 0.0f)
			[
				SNew(SButton)
				.OnClicked_Lambda([this, QuestIdCopy]()
				{
					OnQuestAbandonClicked.ExecuteIfBound(QuestIdCopy);
					return FReply::Handled();
				})
				[ SNew(STextBlock).Text(FText::FromString(TEXT("Abandon"))) ]
			];
		}

		QuestDialogListBox->AddSlot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.10f, 0.13f, 0.20f, 0.85f))
			.Padding(FMargin(8.0f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::FromString(HeaderLine))
					.ColorAndOpacity(FSlateColor(Q.Status == TEXT("ready")
						? FLinearColor(0.45f, 0.96f, 0.55f, 1.0f)
						: FLinearColor(0.96f, 0.88f, 0.55f, 1.0f)))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Q.Description))
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(RewardStr))
					.AutoWrapText(true)
					.ColorAndOpacity(FSlateColor(FLinearColor(0.75f, 0.86f, 0.98f, 1.0f)))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					ActionRow
				]
			]
		];
	}
}

void SAethervaleZoneChatWidget::RebuildVendorRows()
{
	if (VendorHeaderBlock.IsValid())
	{
		const FString VendorTitle = CachedVendorCatalog.NpcName.IsEmpty()
			? TEXT("Merchant Mara")
			: CachedVendorCatalog.NpcName;
		VendorHeaderBlock->SetText(FText::FromString(FString::Printf(
			TEXT("%s | Your Gold: %dg"),
			*VendorTitle,
			CachedInventory.Gold
		)));
	}

	if (VendorStockListBox.IsValid())
	{
		VendorStockListBox->ClearChildren();
		const int64 NpcIdCopy = CachedVendorCatalog.NpcEntityId;
		for (const FAethervaleVendorItem& Stock : CachedVendorCatalog.Items)
		{
			const FString ItemIdCopy = Stock.ItemId;
			const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(TCHAR_TO_UTF8(*Stock.ItemId));
			const FString ItemLabel = Def ? UTF8_TO_TCHAR(std::string(Def->name).c_str()) : Stock.ItemId;

			VendorStockListBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Printf(
						TEXT("%s — %dg"),
						*ItemLabel,
						Stock.BuyPrice
					)))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)
				[
					SNew(SButton)
					.OnClicked_Lambda([this, NpcIdCopy, ItemIdCopy]()
					{
						OnVendorBuyClicked.ExecuteIfBound(NpcIdCopy, ItemIdCopy, 1);
						return FReply::Handled();
					})
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Buy"))) ]
				]
			];
		}
	}

	if (VendorSellListBox.IsValid())
	{
		VendorSellListBox->ClearChildren();
		const int64 NpcIdCopy = CachedVendorCatalog.NpcEntityId;
		int32 OccupiedCount = 0;
		for (const FAethervaleBagSlot& SlotData : CachedInventory.Bag)
		{
			if (SlotData.ItemId.IsEmpty() || SlotData.Quantity <= 0)
			{
				continue;
			}
			++OccupiedCount;
			const int32 BagSlotIdx = SlotData.Slot;
			const int32 QtyCopy = SlotData.Quantity;
			const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(TCHAR_TO_UTF8(*SlotData.ItemId));
			const FString ItemLabel = Def ? UTF8_TO_TCHAR(std::string(Def->name).c_str()) : SlotData.ItemId;
			const int32 UnitSell = Def ? static_cast<int32>(Def->sell_value) : 0;

			VendorSellListBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(FString::Printf(
						TEXT("[%d] %s x%d (%dg ea)"),
						BagSlotIdx,
						*ItemLabel,
						QtyCopy,
						UnitSell
					)))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4.0f, 0.0f)
				[
					SNew(SButton)
					.OnClicked_Lambda([this, NpcIdCopy, BagSlotIdx, QtyCopy]()
					{
						OnVendorSellClicked.ExecuteIfBound(NpcIdCopy, BagSlotIdx, QtyCopy);
						return FReply::Handled();
					})
					[ SNew(STextBlock).Text(FText::FromString(QtyCopy > 1 ? TEXT("Sell All") : TEXT("Sell"))) ]
				]
			];
		}

		if (OccupiedCount == 0)
		{
			VendorSellListBox->AddSlot().AutoHeight()
			[
				SNew(STextBlock).Text(FText::FromString(TEXT("(No items in bag to sell)")))
			];
		}
	}
}

void SAethervaleZoneChatWidget::UpdateMapState(
	FVector2D PlayerWireXZ,
	float PlayerYawDeg,
	const TArray<FAethervaleMapBlip>& Blips)
{
	if (MinimapWidget.IsValid())
	{
		MinimapWidget->UpdateMapState(PlayerWireXZ, PlayerYawDeg, Blips);
	}
	if (WorldMapWidget.IsValid())
	{
		WorldMapWidget->UpdateMapState(PlayerWireXZ, PlayerYawDeg, Blips);
	}
}

void SAethervaleZoneChatWidget::SetAudioMuted(bool bMuted)
{
	if (bAudioMuted == bMuted)
	{
		return;
	}
	bAudioMuted = bMuted;
	if (AudioMuteLabel.IsValid())
	{
		AudioMuteLabel->SetText(FText::FromString(bMuted ? TEXT("Sound: Muted") : TEXT("Sound: On")));
	}
}

void SAethervaleZoneChatWidget::SetMouseSensitivityScale(float InScale)
{
	MouseSensitivityScale = FMath::Clamp(InScale, 0.25f, 3.0f);
	if (MouseSensitivityValueText.IsValid())
	{
		MouseSensitivityValueText->SetText(FText::FromString(FString::Printf(TEXT("%.2fx"), MouseSensitivityScale)));
	}
}

void SAethervaleZoneChatWidget::ToggleSettingsPanel()
{
	SetSettingsPanelOpen(!bSettingsPanelOpen);
}

void SAethervaleZoneChatWidget::SetSettingsPanelOpen(bool bOpen)
{
	bSettingsPanelOpen = bOpen;
	if (SettingsContainer.IsValid())
	{
		SettingsContainer->SetVisibility(bSettingsPanelOpen ? EVisibility::Visible : EVisibility::Collapsed);
	}
}

void SAethervaleZoneChatWidget::SetZoneId(int32 InZoneId)
{
	const int32 ClampedZone = (InZoneId == 2) ? 2 : 1;
	if (HudStatusBlock.IsValid())
	{
		HudStatusBlock->SetText(FText::FromString(FString::Printf(
			TEXT("Zone %d: %s | Connected"),
			ClampedZone,
			*FAethervaleMapProjection::GetZoneDisplayName(ClampedZone))));
	}
	if (MinimapWidget.IsValid())
	{
		MinimapWidget->SetZoneId(ClampedZone);
	}
	if (WorldMapWidget.IsValid())
	{
		WorldMapWidget->SetZoneId(ClampedZone);
	}
}

void SAethervaleZoneChatWidget::SetWorldClockText(const FString& InClockText)
{
	if (MinimapWidget.IsValid())
	{
		MinimapWidget->SetWorldClockText(InClockText);
	}
}

void SAethervaleZoneChatWidget::ToggleWorldMap()
{
	if (WorldMapWidget.IsValid())
	{
		WorldMapWidget->ToggleMap();
	}
}

void SAethervaleZoneChatWidget::SetWorldMapOpen(bool bOpen)
{
	if (WorldMapWidget.IsValid())
	{
		WorldMapWidget->SetMapOpen(bOpen);
	}
}

bool SAethervaleZoneChatWidget::IsWorldMapOpen() const
{
	return WorldMapWidget.IsValid() && WorldMapWidget->IsMapOpen();
}

void SAethervaleZoneChatWidget::UpdatePartyState(const FAethervalePartySyncData& InParty, int64 InLocalEntityId, int32 InLocalZoneId)
{
	if (PartyFrameWidget.IsValid())
	{
		PartyFrameWidget->UpdatePartyState(InParty, InLocalEntityId, InLocalZoneId);
	}
}

void SAethervaleZoneChatWidget::ShowPartyInvite(const FAethervalePartyInviteData& Invite, float TimeoutSeconds)
{
	if (PartyInviteModal.IsValid())
	{
		PartyInviteModal->ShowInvite(Invite, TimeoutSeconds);
	}
}

void SAethervaleZoneChatWidget::DismissPartyInvite()
{
	if (PartyInviteModal.IsValid())
	{
		PartyInviteModal->DismissInvite();
	}
}

void SAethervaleZoneChatWidget::TickPartyInvite(float DeltaSeconds)
{
	if (PartyInviteModal.IsValid())
	{
		PartyInviteModal->TickCountdown(DeltaSeconds);
	}
}

void SAethervaleZoneChatWidget::ToggleSocialPanel()
{
	if (SocialWidget.IsValid())
	{
		SocialWidget->ToggleOpen();
	}
}

void SAethervaleZoneChatWidget::SetSocialPanelOpen(bool bOpen)
{
	if (SocialWidget.IsValid())
	{
		SocialWidget->SetOpen(bOpen);
	}
}

bool SAethervaleZoneChatWidget::IsSocialPanelOpen() const
{
	return SocialWidget.IsValid() && SocialWidget->IsOpen();
}

void SAethervaleZoneChatWidget::SetLocalCharacterName(const FString& InName)
{
	if (SocialWidget.IsValid())
	{
		SocialWidget->SetLocalCharacterName(InName);
	}
}

void SAethervaleZoneChatWidget::UpdateFriends(const TArray<FAethervaleFriendEntry>& InFriends)
{
	if (SocialWidget.IsValid())
	{
		SocialWidget->UpdateFriends(InFriends);
	}
}

void SAethervaleZoneChatWidget::UpdateGuild(const FAethervaleGuildInfo& InGuild)
{
	if (SocialWidget.IsValid())
	{
		SocialWidget->UpdateGuild(InGuild);
	}
}

void SAethervaleZoneChatWidget::ShowGuildInvite(const FAethervaleGuildInvite& Invite)
{
	if (GuildInviteModal.IsValid())
	{
		GuildInviteModal->ShowInvite(Invite);
	}
}

void SAethervaleZoneChatWidget::DismissGuildInvite()
{
	if (GuildInviteModal.IsValid())
	{
		GuildInviteModal->DismissInvite();
	}
}

void SAethervaleZoneChatWidget::TickGuildInvite(float DeltaSeconds)
{
	if (GuildInviteModal.IsValid())
	{
		GuildInviteModal->TickCountdown(DeltaSeconds);
	}
}

void SAethervaleZoneChatWidget::PrefillWhisper(const FString& TargetName)
{
	if (ChatPanelWidget.IsValid() && !TargetName.IsEmpty())
	{
		ChatPanelWidget->SetChatInputText(FString::Printf(TEXT("/w %s "), *TargetName));
	}
}

void SAethervaleZoneChatWidget::OpenCraftingStation(
	int64 StationObjectId,
	const FString& StationName,
	const FString& StationKind,
	const TArray<FAethervaleCraftRecipe>& AllRecipes)
{
	if (CraftingWidget.IsValid())
	{
		CraftingWidget->OpenStation(StationObjectId, StationName, StationKind, AllRecipes, CachedInventory);
	}
}

void SAethervaleZoneChatWidget::CloseCraftingStation()
{
	if (CraftingWidget.IsValid())
	{
		CraftingWidget->CloseStation();
	}
}

bool SAethervaleZoneChatWidget::IsCraftingOpen() const
{
	return CraftingWidget.IsValid() && CraftingWidget->IsOpen();
}

int64 SAethervaleZoneChatWidget::GetActiveCraftingStationId() const
{
	return CraftingWidget.IsValid() ? CraftingWidget->GetActiveStationObjectId() : 0;
}

void SAethervaleZoneChatWidget::UpdateCraftRecipes(const TArray<FAethervaleCraftRecipe>& AllRecipes)
{
	if (CraftingWidget.IsValid())
	{
		CraftingWidget->UpdateRecipes(AllRecipes);
	}
}

void SAethervaleZoneChatWidget::ShowCraftResult(const FAethervaleCraftResult& Result)
{
	if (CraftingWidget.IsValid())
	{
		CraftingWidget->ShowCraftResult(Result);
	}
}
