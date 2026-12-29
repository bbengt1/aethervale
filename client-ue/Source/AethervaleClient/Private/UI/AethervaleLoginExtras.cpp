// ADR-0020 Phase 19C: Enter-to-login, Tab order and saved servers for SAethervaleLoginWidget.
#include "AethervaleSlateWidgets.h"

#include "Framework/Application/SlateApplication.h"
#include "Input/Events.h"
#include "InputCoreTypes.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/Text/STextBlock.h"

namespace AethervaleLoginExtras
{
	FString TextOf(const TSharedPtr<SEditableTextBox>& Box)
	{
		return Box.IsValid() ? Box->GetText().ToString() : FString();
	}

	void SetTextOf(const TSharedPtr<SEditableTextBox>& Box, const FString& Text)
	{
		if (Box.IsValid())
		{
			Box->SetText(FText::FromString(Text));
		}
	}

	TSharedRef<SWidget> MakeButton(const TCHAR* Label, TFunction<void()> OnClick)
	{
		return SNew(SButton)
			.IsFocusable(false)
			.VAlign(VAlign_Center)
			.ContentPadding(FMargin(8.0f, 3.0f))
			.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
			[
				SNew(STextBlock).Text(FText::FromString(Label)).Font(FAethervaleUITheme::MakeFont(9, true))
			];
	}
}

void SAethervaleLoginWidget::HandleFieldCommitted(const FText& Text, ETextCommit::Type CommitType)
{
	if (CommitType == ETextCommit::OnEnter)
	{
		// Submitting may tear this widget down; keep it alive until the call returns.
		TSharedRef<SWidget> KeepAlive = AsShared();
		HandleSubmit(false);
	}
}

int32 SAethervaleLoginWidget::NextTabIndex(int32 Current, bool bBackward)
{
	return (Current + (bBackward ? 3 : 1)) % 4;
}

FReply SAethervaleLoginWidget::OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Tab && FSlateApplication::IsInitialized())
	{
		const TSharedPtr<SEditableTextBox> Order[4] = {HostBox, PortBox, EmailBox, PasswordBox};
		for (int32 i = 0; i < 4; ++i)
		{
			if (Order[i].IsValid() && (Order[i]->HasKeyboardFocus() || Order[i]->HasFocusedDescendants()))
			{
				const TSharedPtr<SEditableTextBox>& Next = Order[NextTabIndex(i, InKeyEvent.IsShiftDown())];
				if (Next.IsValid())
				{
					FSlateApplication::Get().SetKeyboardFocus(Next, EFocusCause::Navigation);
					return FReply::Handled();
				}
			}
		}
	}
	return SCompoundWidget::OnPreviewKeyDown(MyGeometry, InKeyEvent);
}

void SAethervaleLoginWidget::SetFields(const FString& Host, int32 Port, const FString& Email, const FString& Password)
{
	using namespace AethervaleLoginExtras;
	SetTextOf(HostBox, Host);
	SetTextOf(PortBox, FString::FromInt(Port));
	SetTextOf(EmailBox, Email);
	SetTextOf(PasswordBox, Password);
}

FString SAethervaleLoginWidget::GetHostText() const { return AethervaleLoginExtras::TextOf(HostBox); }
FString SAethervaleLoginWidget::GetPortText() const { return AethervaleLoginExtras::TextOf(PortBox); }
FString SAethervaleLoginWidget::GetEmailText() const { return AethervaleLoginExtras::TextOf(EmailBox); }
FString SAethervaleLoginWidget::GetPasswordText() const { return AethervaleLoginExtras::TextOf(PasswordBox); }
void SAethervaleLoginWidget::SetPortText(const FString& Text) { AethervaleLoginExtras::SetTextOf(PortBox, Text); }
void SAethervaleLoginWidget::SetServerNameText(const FString& Name) { AethervaleLoginExtras::SetTextOf(ServerNameBox, Name); }

bool SAethervaleLoginWidget::SaveCurrentServer()
{
	if (!LoginStore.IsValid())
	{
		return false;
	}
	FAethervaleSavedServer S;
	S.Name = AethervaleLoginExtras::TextOf(ServerNameBox);
	S.Host = GetHostText();
	if (!FAethervaleLoginStore::ParsePort(GetPortText(), S.Port))
	{
		S.Port = 0; // SaveServer refuses it with the invalid-port message.
	}
	S.Email = GetEmailText();
	FString Error;
	if (!LoginStore->SaveServer(S, Error))
	{
		SetStatusText(Error);
		return false;
	}
	SelectedServer = LoginStore->FindServer(S.Name);
	if (SelectedServer == INDEX_NONE)
	{
		// A blank name was replaced by host:port.
		SelectedServer = LoginStore->FindServer(FString::Printf(TEXT("%s:%d"), *S.Host.TrimStartAndEnd(), S.Port));
	}
	if (LoginStore->GetServers().IsValidIndex(SelectedServer))
	{
		const FString& Name = LoginStore->GetServers()[SelectedServer].Name;
		SetServerNameText(Name);
		SetStatusText(FString::Printf(TEXT("Saved server \"%s\"."), *Name));
	}
	RebuildServerList();
	return true;
}

bool SAethervaleLoginWidget::SelectSavedServer(int32 Index)
{
	using namespace AethervaleLoginExtras;
	if (!LoginStore.IsValid() || !LoginStore->GetServers().IsValidIndex(Index))
	{
		return false;
	}
	const FAethervaleSavedServer& S = LoginStore->GetServers()[Index];
	SelectedServer = Index;
	bServerListOpen = false;
	SetTextOf(ServerNameBox, S.Name);
	SetTextOf(HostBox, S.Host);
	SetTextOf(PortBox, FString::FromInt(S.Port));
	if (!S.Email.IsEmpty())
	{
		SetTextOf(EmailBox, S.Email);
	}
	return true;
}

bool SAethervaleLoginWidget::DeleteSelectedServer()
{
	if (!LoginStore.IsValid() || !LoginStore->DeleteServer(SelectedServer))
	{
		SetStatusText(TEXT("Select a saved server to delete."));
		return false;
	}
	SelectedServer = INDEX_NONE;
	SetServerNameText(FString());
	SetStatusText(TEXT("Saved server deleted."));
	RebuildServerList();
	return true;
}

void SAethervaleLoginWidget::RebuildServerList()
{
	if (!ServerListBox.IsValid() || !LoginStore.IsValid())
	{
		return;
	}
	ServerListBox->ClearChildren();
	const TArray<FAethervaleSavedServer>& Servers = LoginStore->GetServers();
	for (int32 i = 0; i < Servers.Num(); ++i)
	{
		ServerListBox->AddSlot().AutoHeight().Padding(0.0f, 1.0f)
		[
			SNew(SButton)
			.IsFocusable(false)
			.OnClicked_Lambda([this, i]() { SelectSavedServer(i); return FReply::Handled(); })
			[
				SNew(STextBlock)
				.Font(FAethervaleUITheme::MakeFont(9, false))
				.Text(FText::FromString(FString::Printf(TEXT("%s  (%s:%d)"), *Servers[i].Name, *Servers[i].Host, Servers[i].Port)))
			]
		];
	}
}

TSharedRef<SWidget> SAethervaleLoginWidget::BuildSavedServersPanel()
{
	using namespace AethervaleLoginExtras;
	if (!LoginStore.IsValid())
	{
		return SNullWidget::NullWidget;
	}
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(8.0f, 4.0f))
			.OnClicked_Lambda([this]() { bServerListOpen = !bServerListOpen; return FReply::Handled(); })
			[
				SNew(STextBlock)
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.Text_Lambda([this]()
				{
					const TArray<FAethervaleSavedServer>& Servers = LoginStore->GetServers();
					const FString Label = Servers.IsValidIndex(SelectedServer)
						? Servers[SelectedServer].Name
						: FString::Printf(TEXT("Saved servers (%d/%d)"), Servers.Num(), static_cast<int32>(FAethervaleLoginStore::MaxSavedServers));
					return FText::FromString(Label + (bServerListOpen ? TEXT("  ^") : TEXT("  v")));
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SAssignNew(ServerListBox, SVerticalBox)
			.Visibility_Lambda([this]() { return bServerListOpen ? EVisibility::Visible : EVisibility::Collapsed; })
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 10.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
			[
				SAssignNew(ServerNameBox, SEditableTextBox)
				.HintText(FText::FromString(TEXT("Server name")))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
			[
				MakeButton(TEXT("Save"), [this]() { SaveCurrentServer(); })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				MakeButton(TEXT("Delete"), [this]() { DeleteSelectedServer(); })
			]
		];
}
