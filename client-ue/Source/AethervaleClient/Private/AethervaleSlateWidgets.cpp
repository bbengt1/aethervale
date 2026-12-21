#include "AethervaleSlateWidgets.h"
#include "ItemCatalog.h"
#include <string>

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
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

	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.06f, 0.08f, 0.12f, 0.92f))
			.Padding(FMargin(28.0f))
			[
				SNew(SBox)
				.WidthOverride(420.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 16.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("AETHERVALE — UE 5.9 CLIENT")))
						.ColorAndOpacity(FLinearColor(0.92f, 0.80f, 0.42f, 1.0f))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(0.72f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SAssignNew(HostBox, SEditableTextBox)
							.Text(FText::FromString(InArgs._InitialHost.IsEmpty() ? TEXT("127.0.0.1") : InArgs._InitialHost))
							.HintText(FText::FromString(TEXT("Server Host")))
						]
						+ SHorizontalBox::Slot().FillWidth(0.28f)
						[
							SAssignNew(PortBox, SEditableTextBox)
							.Text(FText::FromString(FString::FromInt(InArgs._InitialPort > 0 ? InArgs._InitialPort : 7777)))
							.HintText(FText::FromString(TEXT("Port")))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
					[
						SAssignNew(EmailBox, SEditableTextBox)
						.Text(FText::FromString(InArgs._InitialEmail))
						.HintText(FText::FromString(TEXT("Email")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
					[
						SAssignNew(PasswordBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Password")))
						.IsPassword(true)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 14.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.OnClicked_Lambda([this]() { return HandleSubmit(false); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Login")))
							]
						]
						+ SHorizontalBox::Slot().FillWidth(0.5f)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.OnClicked_Lambda([this]() { return HandleSubmit(true); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Register")))
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
					[
						SAssignNew(StatusBlock, STextBlock)
						.Text(FText::FromString(TEXT("Ready to connect (protocol v0.6)")))
						.AutoWrapText(true)
					]
				]
			]
		]
	];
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
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.06f, 0.08f, 0.12f, 0.92f))
			.Padding(FMargin(24.0f))
			[
				SNew(SBox)
				.WidthOverride(560.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 12.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("CHARACTER SELECT (UP TO 5 SLOTS)")))
							.ColorAndOpacity(FLinearColor(0.92f, 0.80f, 0.42f, 1.0f))
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() { OnLogout.ExecuteIfBound(); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Logout")))
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
					[
						SAssignNew(CharacterListBox, SVerticalBox)
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 14.0f, 0.0f, 6.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("CREATE NEW CHARACTER")))
						.ColorAndOpacity(FLinearColor(0.80f, 0.86f, 0.96f, 1.0f))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
					[
						SAssignNew(NewCharNameBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Character Name (3-16 letters)")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() {
								SelectedClassId = TEXT("warrior");
								SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
								return FReply::Handled();
							})
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Warrior"))) ]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() {
								SelectedClassId = TEXT("mage");
								SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
								return FReply::Handled();
							})
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Mage"))) ]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 12.0f, 0.0f)
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() {
								SelectedClassId = TEXT("cleric");
								SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
								return FReply::Handled();
							})
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Cleric"))) ]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() {
								SelectedPalette = (SelectedPalette + 1) % 6;
								SetStatusText(FString::Printf(TEXT("Selected: %s | Palette %d"), *SelectedClassId, SelectedPalette));
								return FReply::Handled();
							})
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Cycle Palette (0-5)"))) ]
						]
						+ SHorizontalBox::Slot().FillWidth(1.0f)
						[
							SNew(SButton)
							.HAlign(HAlign_Center)
							.OnClicked_Lambda([this]() { return HandleCreateClicked(); })
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Create"))) ]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
					[
						SAssignNew(StatusBlock, STextBlock)
						.Text(FText::FromString(TEXT("Select a character or create a new one.")))
						.AutoWrapText(true)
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

	HotbarSlotLabels.SetNum(4);

	ChildSlot
	[
		SNew(SOverlay)
		// Top-left Player Unit Frame & status bar
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f))
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.05f, 0.07f, 0.10f, 0.82f))
			.Padding(FMargin(10.0f, 8.0f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 10.0f, 0.0f)
					[
						SAssignNew(HudStatusBlock, STextBlock)
						.Text(FText::FromString(TEXT("Zone 1: Aethervale | Connected")))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { ToggleInventory(); return FReply::Handled(); })
						[ SNew(STextBlock).Text(FText::FromString(TEXT("Bag [I]"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnReturnToCharSelect.ExecuteIfBound(); return FReply::Handled(); })
						[ SNew(STextBlock).Text(FText::FromString(TEXT("Char Select"))) ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(PlayerVitalsBlock, STextBlock)
					.Text(FText::FromString(TEXT("Lv 1 | HP 100/100 | Resource 0/100 | XP 0/100")))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 2.0f)
				[
					SNew(SBox).HeightOverride(10.0f)
					[
						SAssignNew(PlayerHpBar, SProgressBar)
						.Percent(1.0f)
						.FillColorAndOpacity(FLinearColor(0.16f, 0.78f, 0.30f, 1.0f))
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 2.0f)
				[
					SNew(SBox).HeightOverride(8.0f)
					[
						SAssignNew(PlayerResourceBar, SProgressBar)
						.Percent(1.0f)
						.FillColorAndOpacity(FLinearColor(0.22f, 0.52f, 0.96f, 1.0f))
					]
				]
			]
		]
		// Top-center Target Unit Frame
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(TargetFrameContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.18f, 0.06f, 0.06f, 0.86f))
			.Padding(FMargin(12.0f, 8.0f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 10.0f, 0.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SAssignNew(TargetVitalsBlock, STextBlock)
						.Text(FText::FromString(TEXT("No Target")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 0.0f)
					[
						SNew(SBox).HeightOverride(10.0f).MinDesiredWidth(240.0f)
						[
							SAssignNew(TargetHpBar, SProgressBar)
							.Percent(1.0f)
							.FillColorAndOpacity(FLinearColor(0.86f, 0.20f, 0.18f, 1.0f))
						]
					]
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.OnClicked_Lambda([this]() { OnClearTargetClicked.ExecuteIfBound(); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("X"))) ]
				]
			]
		]
		// Top-right Compact Quest Tracker Overlay (ADR-0011)
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f, 64.0f, 16.0f, 16.0f))
		[
			SAssignNew(QuestTrackerContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.05f, 0.08f, 0.13f, 0.84f))
			.Padding(FMargin(10.0f))
			[
				SNew(SBox)
				.WidthOverride(280.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Quests")))
						.ColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.82f, 0.30f, 1.0f)))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SAssignNew(QuestTrackerListBox, SVerticalBox)
					]
				]
			]
		]
		// Center-left Quest Dialog Modal (Captain Aldric)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(QuestDialogContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.06f, 0.08f, 0.14f, 0.94f))
			.Padding(FMargin(14.0f))
			[
				SNew(SBox)
				.WidthOverride(420.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SAssignNew(QuestDialogHeaderBlock, STextBlock)
							.Text(FText::FromString(TEXT("Captain Aldric — Quests")))
							.ColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.82f, 0.30f, 1.0f)))
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() { CloseQuestDialog(); return FReply::Handled(); })
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Close"))) ]
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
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
		// Center-left Vendor Buy/Sell Panel (Merchant Mara)
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(16.0f))
		[
			SAssignNew(VendorContainer, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.06f, 0.10f, 0.10f, 0.94f))
			.Padding(FMargin(14.0f))
			[
				SNew(SBox)
				.WidthOverride(440.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SAssignNew(VendorHeaderBlock, STextBlock)
							.Text(FText::FromString(TEXT("Merchant Mara | Your Gold: 0g")))
							.ColorAndOpacity(FSlateColor(FLinearColor(0.45f, 0.92f, 0.58f, 1.0f)))
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.OnClicked_Lambda([this]() { CloseVendorPanel(); return FReply::Handled(); })
							[ SNew(STextBlock).Text(FText::FromString(TEXT("Close"))) ]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("Buy Stock:")))
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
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
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("Sell From Bag:")))
					]
					+ SVerticalBox::Slot().AutoHeight()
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
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FLinearColor(0.05f, 0.07f, 0.10f, 0.84f))
				.Padding(FMargin(8.0f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(3.0f, 0.0f)
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnAbilitySlotClicked.ExecuteIfBound(0); return FReply::Handled(); })
						[ SAssignNew(HotbarSlotLabels[0], STextBlock).Text(FText::FromString(TEXT("[1] Ability 1"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(3.0f, 0.0f)
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnAbilitySlotClicked.ExecuteIfBound(1); return FReply::Handled(); })
						[ SAssignNew(HotbarSlotLabels[1], STextBlock).Text(FText::FromString(TEXT("[2] Ability 2"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(3.0f, 0.0f)
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnAbilitySlotClicked.ExecuteIfBound(2); return FReply::Handled(); })
						[ SAssignNew(HotbarSlotLabels[2], STextBlock).Text(FText::FromString(TEXT("[3] Ability 3"))) ]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(3.0f, 0.0f)
					[
						SNew(SButton)
						.OnClicked_Lambda([this]() { OnAbilitySlotClicked.ExecuteIfBound(3); return FReply::Handled(); })
						[ SAssignNew(HotbarSlotLabels[3], STextBlock).Text(FText::FromString(TEXT("[4] Ability 4"))) ]
					]
				]
			]
		]
		// Bottom-left Zone Chat & Combat Log HUD
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(16.0f))
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.05f, 0.07f, 0.10f, 0.80f))
			.Padding(FMargin(10.0f))
			[
				SNew(SBox)
				.WidthOverride(420.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SBox)
						.HeightOverride(150.0f)
						[
							SAssignNew(ChatScrollBox, SScrollBox)
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SAssignNew(ChatInputBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Zone chat (Enter to send) | Tab: Target | 1-4: Cast | E: Loot | I: Bag")))
						.OnTextCommitted(this, &SAethervaleZoneChatWidget::HandleChatCommitted)
					]
				]
			]
		]
	];
}

void SAethervaleZoneChatWidget::AppendChatMessage(const FString& Line)
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	ChatScrollBox->AddSlot()
	[
		SNew(STextBlock)
		.Text(FText::FromString(Line))
		.AutoWrapText(true)
	];
	ChatScrollBox->ScrollToEnd();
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
	if (!PlayerVitalsBlock.IsValid())
	{
		return;
	}
	FString EffStr;
	for (const FAethervaleStatusEffect& Eff : SelfState.Effects)
	{
		if (!EffStr.IsEmpty())
		{
			EffStr += TEXT(", ");
		}
		EffStr += FString::Printf(TEXT("%s(%.1fs)"), *Eff.EffectId, static_cast<double>(Eff.RemainingMs) / 1000.0);
	}
	const FString ResLabel = SelfState.ResourceType.IsEmpty() ? TEXT("Res") : SelfState.ResourceType.ToUpper();
	FString Line = FString::Printf(
		TEXT("%s [Lv %d %s] | HP %d/%d | %s %d/%d | XP %d/%d"),
		*SelfState.Name,
		SelfState.Level,
		*SelfState.ClassId,
		SelfState.Hp,
		SelfState.MaxHp,
		*ResLabel,
		SelfState.Resource,
		SelfState.MaxResource,
		SelfState.Xp,
		SelfState.XpToNext
	);
	if (!EffStr.IsEmpty())
	{
		Line += FString::Printf(TEXT(" | Buffs: %s"), *EffStr);
	}
	PlayerVitalsBlock->SetText(FText::FromString(Line));

	if (PlayerHpBar.IsValid())
	{
		const float HpPct = (SelfState.MaxHp > 0)
			? FMath::Clamp(static_cast<float>(SelfState.Hp) / static_cast<float>(SelfState.MaxHp), 0.0f, 1.0f)
			: 0.0f;
		PlayerHpBar->SetPercent(HpPct);
	}
	if (PlayerResourceBar.IsValid())
	{
		const float ResPct = (SelfState.MaxResource > 0)
			? FMath::Clamp(static_cast<float>(SelfState.Resource) / static_cast<float>(SelfState.MaxResource), 0.0f, 1.0f)
			: 0.0f;
		PlayerResourceBar->SetPercent(ResPct);
		const bool bIsRage = SelfState.ResourceType.Equals(TEXT("rage"), ESearchCase::IgnoreCase);
		PlayerResourceBar->SetFillColorAndOpacity(bIsRage
			? FLinearColor(0.90f, 0.34f, 0.14f, 1.0f)
			: FLinearColor(0.22f, 0.52f, 0.96f, 1.0f));
	}
}

void SAethervaleZoneChatWidget::SetTargetVitals(bool bHasTarget, const FString& TargetLine, float TargetHpFraction)
{
	if (TargetFrameContainer.IsValid())
	{
		TargetFrameContainer->SetVisibility(bHasTarget ? EVisibility::Visible : EVisibility::Collapsed);
	}
	if (TargetVitalsBlock.IsValid() && bHasTarget)
	{
		TargetVitalsBlock->SetText(FText::FromString(TargetLine));
	}
	if (TargetHpBar.IsValid() && bHasTarget)
	{
		TargetHpBar->SetPercent(FMath::Clamp(TargetHpFraction, 0.0f, 1.0f));
	}
}

void SAethervaleZoneChatWidget::SetHotbarLabels(const TArray<FString>& Labels)
{
	const int32 Count = FMath::Min(HotbarSlotLabels.Num(), Labels.Num());
	for (int32 i = 0; i < Count; ++i)
	{
		if (HotbarSlotLabels[i].IsValid())
		{
			HotbarSlotLabels[i]->SetText(FText::FromString(Labels[i]));
		}
	}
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
	RebuildInventoryRows();
	if (bVendorPanelOpen)
	{
		RebuildVendorRows();
	}
}

void SAethervaleZoneChatWidget::ToggleInventory()
{
	bInventoryOpen = !bInventoryOpen;
	if (InventoryContainer.IsValid())
	{
		InventoryContainer->SetVisibility(bInventoryOpen ? EVisibility::Visible : EVisibility::Collapsed);
	}
}

bool SAethervaleZoneChatWidget::IsChatInputFocused() const
{
	return ChatInputBox.IsValid() && ChatInputBox->HasKeyboardFocus();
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
	if (VendorContainer.IsValid())
	{
		VendorContainer->SetVisibility(EVisibility::Visible);
	}
	RebuildVendorRows();
}

void SAethervaleZoneChatWidget::CloseVendorPanel()
{
	bVendorPanelOpen = false;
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
