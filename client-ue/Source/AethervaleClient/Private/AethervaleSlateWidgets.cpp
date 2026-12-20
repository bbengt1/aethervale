#include "AethervaleSlateWidgets.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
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
							.Text(FText::FromString(TEXT("10.0.1.139")))
							.HintText(FText::FromString(TEXT("Server Host")))
						]
						+ SHorizontalBox::Slot().FillWidth(0.28f)
						[
							SAssignNew(PortBox, SEditableTextBox)
							.Text(FText::FromString(TEXT("7777")))
							.HintText(FText::FromString(TEXT("Port")))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f)
					[
						SAssignNew(EmailBox, SEditableTextBox)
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
						.Text(FText::FromString(TEXT("Ready to connect (protocol v0.5)")))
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

FReply SAethervaleLoginWidget::HandleSubmit(bool bRegister)
{
	const FString Host = HostBox.IsValid() ? HostBox->GetText().ToString().TrimStartAndEnd() : TEXT("10.0.1.139");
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

	ChildSlot
	[
		SNew(SOverlay)
		// Top-left status bar
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Top)
		.Padding(FMargin(16.0f))
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.05f, 0.07f, 0.10f, 0.78f))
			.Padding(FMargin(10.0f, 6.0f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 12.0f, 0.0f)
				[
					SAssignNew(HudStatusBlock, STextBlock)
					.Text(FText::FromString(TEXT("Zone 1: Aethervale | Connected")))
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.OnClicked_Lambda([this]() { OnReturnToCharSelect.ExecuteIfBound(); return FReply::Handled(); })
					[ SNew(STextBlock).Text(FText::FromString(TEXT("Character Select"))) ]
				]
			]
		]
		// Bottom-left Zone Chat HUD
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
				.WidthOverride(440.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox)
						.HeightOverride(170.0f)
						[
							SAssignNew(ChatScrollBox, SScrollBox)
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
					[
						SAssignNew(ChatInputBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Zone chat — type and press Enter...")))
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
	ChatScrollBox->AddSlot().Padding(0.0f, 2.0f)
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
