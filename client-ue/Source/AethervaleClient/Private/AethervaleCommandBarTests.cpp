#include "Misc/AutomationTest.h"

#include "AethervaleNetSubsystem.h"
#include "AethervalePlayerController.h"
#include "AethervaleSettingsSession.h"
#include "AethervaleSlateWidgets.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Input/Events.h"
#include "Layout/Children.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UI/AethervaleSettingsWidget.h"
#include "UObject/Package.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleCommandBarTest
{
	struct FTempLayout
	{
		FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("CommandBar_") + FGuid::NewGuid().ToString());
		~FTempLayout() { IFileManager::Get().DeleteDirectory(*Dir, false, true); }
		FString File() const { return FPaths::Combine(Dir, TEXT("AethervaleHudLayout.json")); }
	};

	void Collect(const TSharedRef<SWidget>& Widget, TArray<TSharedRef<SWidget>>& Out)
	{
		Out.Add(Widget);
		if (FChildren* Children = Widget->GetChildren())
		{
			for (int32 Index = 0; Index < Children->Num(); ++Index)
			{
				Collect(Children->GetChildAt(Index), Out);
			}
		}
	}

	TArray<FString> Texts(const TSharedRef<SWidget>& Widget)
	{
		TArray<TSharedRef<SWidget>> All;
		Collect(Widget, All);
		TArray<FString> Out;
		for (const TSharedRef<SWidget>& W : All)
		{
			if (W->GetType() == FName(TEXT("STextBlock")))
			{
				Out.Add(StaticCastSharedRef<STextBlock>(W)->GetText().ToString());
			}
		}
		return Out;
	}

	FString ButtonText(const TSharedRef<SWidget>& Button)
	{
		return FString::Join(Texts(Button), TEXT(""));
	}

	TArray<TSharedRef<SWidget>> Buttons(const TSharedRef<SWidget>& Widget)
	{
		TArray<TSharedRef<SWidget>> All;
		Collect(Widget, All);
		return All.FilterByPredicate([](const TSharedRef<SWidget>& W) { return W->GetType() == FName(TEXT("SButton")); });
	}

	TSharedPtr<SButton> FindButton(const TSharedRef<SWidget>& Widget, const FString& Label)
	{
		for (const TSharedRef<SWidget>& B : Buttons(Widget))
		{
			if (ButtonText(B) == Label)
			{
				return StaticCastSharedRef<SButton>(B);
			}
		}
		return nullptr;
	}

	bool IsShown(const TSharedRef<SWidget>& Widget, const SWidget* Root)
	{
		TSharedPtr<SWidget> Current = Widget;
		while (Current.IsValid())
		{
			if (!Current->GetVisibility().IsVisible())
			{
				return false;
			}
			if (Current.Get() == Root)
			{
				return true;
			}
			Current = Current->GetParentWidget();
		}
		return false;
	}

	bool HasShownText(const TSharedRef<SWidget>& Root, const FString& Text)
	{
		TArray<TSharedRef<SWidget>> All;
		Collect(Root, All);
		for (const TSharedRef<SWidget>& W : All)
		{
			if (W->GetType() == FName(TEXT("STextBlock"))
				&& StaticCastSharedRef<STextBlock>(W)->GetText().ToString() == Text
				&& IsShown(W, &Root.Get()))
			{
				return true;
			}
		}
		return false;
	}

	int32 ChildIndex(const TSharedPtr<SWidget>& Parent, const TSharedPtr<SWidget>& Child)
	{
		if (Parent.IsValid() && Child.IsValid())
		{
			if (FChildren* Children = Parent->GetChildren())
			{
				for (int32 Index = 0; Index < Children->Num(); ++Index)
				{
					if (&Children->GetChildAt(Index).Get() == Child.Get())
					{
						return Index;
					}
				}
			}
		}
		return INDEX_NONE;
	}

	/** Loopback server for checking that cancelling Quit leaves the connection open. */
	struct FLoopback
	{
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FSocket* Listener = nullptr;
		UAethervaleNetSubsystem* Net = nullptr;
		int32 Disconnects = 0;

		bool Start()
		{
			if (!Sockets)
			{
				return false;
			}
			TSharedRef<FInternetAddr> Addr = Sockets->CreateInternetAddr();
			Listener = Sockets->CreateSocket(NAME_Stream, TEXT("AethervaleQuitTestListener"), Addr->GetProtocolType());
			if (!Listener)
			{
				return false;
			}
			FIPv4Address LoopbackIp;
			FIPv4Address::Parse(TEXT("127.0.0.1"), LoopbackIp);
			Addr->SetIp(LoopbackIp.Value);
			Addr->SetPort(0);
			if (!Listener->Bind(*Addr) || !Listener->Listen(4))
			{
				return false;
			}
			Net = NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
			Net->OnDisconnected.AddLambda([this](const FString&) { ++Disconnects; });
			return Net->ConnectToServer(TEXT("127.0.0.1"), Listener->GetPortNo());
		}

		~FLoopback()
		{
			if (Net)
			{
				Net->OnDisconnected.Clear();
				Net->Disconnect();
			}
			if (Listener && Sockets)
			{
				Listener->Close();
				Sockets->DestroySocket(Listener);
			}
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCommandBarSettingsTest, "Aethervale.UI.CommandBarAndSettingsControls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCommandBarSettingsTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCommandBarTest;
	FTempLayout Temp;
	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget).LayoutFilePath(Temp.File());
	TSharedPtr<SHorizontalBox> Bar = Hud->GetCommandBar();
	TSharedPtr<SAethervaleSettingsWidget> W = Hud->GetSettingsWidget();
	if (!TestTrue(TEXT("Command bar exists"), Bar.IsValid()) || !TestTrue(TEXT("Settings exists"), W.IsValid()))
	{
		return false;
	}

	TArray<FString> Labels;
	for (const TSharedRef<SWidget>& B : Buttons(Bar.ToSharedRef()))
	{
		Labels.Add(ButtonText(B));
	}
	const TArray<FString> Expected = {TEXT("Char [C]"), TEXT("Bag [B]"), TEXT("Map [M]"), TEXT("Settings"), TEXT("Char Select")};
	TestTrue(TEXT("Command bar keeps the other buttons in order"), Labels == Expected);
	TestEqual(TEXT("Command bar has only the status text and remaining buttons"), Bar->GetChildren()->Num(), Expected.Num() + 1);

	for (const FString& Removed : {FString(TEXT("Sound: On")), FString(TEXT("Sound: Muted")), FString(TEXT("Reset UI"))})
	{
		TestFalse(FString::Printf(TEXT("Command bar has no %s button"), *Removed), Texts(Bar.ToSharedRef()).Contains(Removed));
	}
	for (int32 Index = 1; Index < Bar->GetChildren()->Num(); ++Index)
	{
		TestTrue(TEXT("Remaining command bar buttons are visible"), Bar->GetChildren()->GetChildAt(Index)->GetVisibility().IsVisible());
	}

	TestTrue(TEXT("F10 opens Settings"), Hud->HandlePanelHotkey(EKeys::F10) && Hud->IsSettingsPanelOpen());
	TestTrue(TEXT("Settings has a Sound tab"), FindButton(W.ToSharedRef(), TEXT("Sound")).IsValid());
	W->SetActiveTab(EAethervaleSettingsTab::Sound);
	TestTrue(TEXT("Sound tab is visible"), W->IsTabVisible(EAethervaleSettingsTab::Sound));
	TestTrue(TEXT("Sound tab has Mute All Sound"), HasShownText(W.ToSharedRef(), TEXT("Mute All Sound")));
	FAethervaleSettingsSession& S = W->GetSession();
	S.SetMuted(true);
	TestTrue(TEXT("Settings mutes sound"), S.IsMuted());
	S.SetMuted(false);
	TestFalse(TEXT("Settings unmutes sound"), S.IsMuted());

	W->SetActiveTab(EAethervaleSettingsTab::Interface);
	TSharedPtr<SButton> Reset = FindButton(W.ToSharedRef(), TEXT("Reset UI Layout"));
	if (!TestTrue(TEXT("Interface tab has Reset UI Layout"), Reset.IsValid() && IsShown(Reset.ToSharedRef(), W.Get())))
	{
		return false;
	}
	const FVector2D Offset(40.0, 25.0);
	Hud->MoveFrame(TEXT("chat_panel"), Offset);
	Reset->SimulateClick();
	TestTrue(TEXT("Reset UI Layout asks for confirmation"), S.IsAwaitingLayoutReset());
	TSharedPtr<SButton> Confirm = FindButton(W.ToSharedRef(), TEXT("Reset"));
	if (TestTrue(TEXT("Reset confirmation button exists"), Confirm.IsValid()))
	{
		Confirm->SimulateClick();
	}
	TestTrue(TEXT("Confirmed reset restores the frame"), Hud->GetFrameOffset(TEXT("chat_panel")).Equals(FVector2D::ZeroVector, 0.01));
	Hud->SetSettingsPanelOpen(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleSettingsQuitTest, "Aethervale.UI.SettingsQuitGame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleSettingsQuitTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCommandBarTest;
	FTempLayout Temp;
	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget).LayoutFilePath(Temp.File());
	TSharedPtr<SAethervaleSettingsWidget> W = Hud->GetSettingsWidget();
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()) || !TestTrue(TEXT("Settings exists"), W.IsValid()))
	{
		return false;
	}

	int32 Quits = 0;
	bool bDisconnectedBeforeExit = false;
	// Stand-in for the engine exit: disconnect, but never quit the editor running the test.
	W->SetQuitGameHandler([&]()
	{
		++Quits;
		AAethervalePlayerController::DisconnectForLogout(Loop.Net);
		bDisconnectedBeforeExit = !Loop.Net->IsConnected();
	});

	Hud->HandlePanelHotkey(EKeys::F10);
	TSharedPtr<SButton> Quit = FindButton(W.ToSharedRef(), TEXT("Quit Game"));
	TSharedPtr<SButton> Close = FindButton(W.ToSharedRef(), TEXT("Close [Esc]"));
	if (!TestTrue(TEXT("Settings has Quit Game"), Quit.IsValid()) || !TestTrue(TEXT("Settings has Close"), Close.IsValid()))
	{
		W->SetQuitGameHandler(nullptr);
		return false;
	}
	TSharedPtr<SWidget> Header = Quit->GetParentWidget();
	TestTrue(TEXT("Quit Game and Close share a row"), Header.IsValid() && Header == Close->GetParentWidget());
	const int32 QuitIndex = ChildIndex(Header, Quit);
	const int32 CloseIndex = ChildIndex(Header, Close);
	TestTrue(TEXT("Quit Game is directly left of Close"), QuitIndex != INDEX_NONE && QuitIndex + 1 == CloseIndex);

	TestFalse(TEXT("No prompt initially"), HasShownText(W.ToSharedRef(), TEXT("Quit Aethervale?")));
	Quit->SimulateClick();
	TestTrue(TEXT("Quit Game shows confirmation"), W->IsAwaitingQuitGame() && HasShownText(W.ToSharedRef(), TEXT("Quit Aethervale?")));
	TestEqual(TEXT("Opening the prompt does not quit"), Quits, 0);
	TestTrue(TEXT("Prompt keeps the connection"), Loop.Net->IsConnected());

	TSharedPtr<SButton> PromptQuit = FindButton(W.ToSharedRef(), TEXT("Quit"));
	TSharedPtr<SWidget> PromptRow = PromptQuit.IsValid() ? PromptQuit->GetParentWidget() : nullptr;
	TSharedPtr<SButton> Cancel;
	if (PromptRow.IsValid())
	{
		Cancel = FindButton(PromptRow.ToSharedRef(), TEXT("Cancel"));
	}
	if (TestTrue(TEXT("Prompt shows Quit and Cancel buttons"),
			PromptQuit.IsValid() && Cancel.IsValid() && IsShown(Cancel.ToSharedRef(), W.Get())))
	{
		Cancel->SimulateClick();
	}
	TestFalse(TEXT("Cancel hides the prompt"), W->IsAwaitingQuitGame() || HasShownText(W.ToSharedRef(), TEXT("Quit Aethervale?")));
	TestTrue(TEXT("Cancel leaves Settings open"), Hud->IsSettingsPanelOpen());
	TestTrue(TEXT("Cancel leaves the player connected"), Loop.Net->IsConnected());

	Quit->SimulateClick();
	TestTrue(TEXT("Prompt reopens"), W->IsAwaitingQuitGame());
	const FKeyEvent Escape(EKeys::Escape, FModifierKeysState(), 0, false, 0, 0);
	W->OnPreviewKeyDown(FGeometry(), Escape);
	TestFalse(TEXT("Escape hides the prompt"), W->IsAwaitingQuitGame() || HasShownText(W.ToSharedRef(), TEXT("Quit Aethervale?")));
	TestTrue(TEXT("Escape leaves Settings open"), Hud->IsSettingsPanelOpen());
	TestTrue(TEXT("Escape leaves the player connected"), Loop.Net->IsConnected());
	TestEqual(TEXT("Cancelled quits send no disconnect"), Loop.Disconnects, 0);
	TestEqual(TEXT("Cancelled quits do not exit"), Quits, 0);

	W->ConfirmQuitGame();
	TestEqual(TEXT("Confirm without a prompt does nothing"), Quits, 0);

	Quit->SimulateClick();
	TSharedPtr<SButton> Confirm = FindButton(W.ToSharedRef(), TEXT("Quit"));
	if (TestTrue(TEXT("Prompt has a Quit button"), Confirm.IsValid() && IsShown(Confirm.ToSharedRef(), W.Get())))
	{
		Confirm->SimulateClick();
	}
	TestEqual(TEXT("Confirming quits once"), Quits, 1);
	TestTrue(TEXT("Confirming disconnects before exiting"), bDisconnectedBeforeExit);
	TestEqual(TEXT("One disconnect sent"), Loop.Disconnects, 1);

	W->SetQuitGameHandler(nullptr);
	Hud->SetSettingsPanelOpen(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLoginQuitTest, "Aethervale.UI.LoginQuitGame",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLoginQuitTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCommandBarTest;
	int32 Logins = 0;
	int32 Quits = 0;
	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget)
		.OnLoginSubmitted_Lambda([&](const FString&, int32, const FString&, const FString&) { ++Logins; })
		.OnQuitGame_Lambda([&]() { ++Quits; });
	W->SetFields(TEXT("play.example.com"), 9000, TEXT("a@b.c"), TEXT("pw"));

	TSharedPtr<SButton> Login = FindButton(W, TEXT("Enter Realm (Login)"));
	TSharedPtr<SButton> Quit = FindButton(W, TEXT("Quit Game"));
	if (!TestTrue(TEXT("Login button exists"), Login.IsValid()) || !TestTrue(TEXT("Login screen has Quit Game"), Quit.IsValid()))
	{
		return false;
	}
	TSharedPtr<SWidget> LoginRow = Login->GetParentWidget();
	TSharedPtr<SWidget> Form = LoginRow.IsValid() ? LoginRow->GetParentWidget() : nullptr;
	const int32 RowIndex = ChildIndex(Form, LoginRow);
	TestTrue(TEXT("Quit Game is directly under Login"),
		RowIndex != INDEX_NONE && Quit->GetParentWidget() == Form && ChildIndex(Form, Quit) == RowIndex + 1);
	TestTrue(TEXT("Quit Game is visible"), IsShown(Quit.ToSharedRef(), &W.Get()));
	TestFalse(TEXT("Quit Game does not take keyboard focus"), Quit->SupportsKeyboardFocus());

	W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::OnEnter);
	TestEqual(TEXT("Enter submits login"), Logins, 1);
	TestEqual(TEXT("Enter does not quit"), Quits, 0);
	TestEqual(TEXT("Tab cycles fields"), SAethervaleLoginWidget::NextTabIndex(3, false), 0);
	TestEqual(TEXT("Shift-Tab cycles fields backward"), SAethervaleLoginWidget::NextTabIndex(0, true), 3);

	Quit->SimulateClick();
	TestEqual(TEXT("Clicking Quit Game quits immediately"), Quits, 1);
	TestEqual(TEXT("Quitting does not submit login"), Logins, 1);
	TestFalse(TEXT("Login shows no quit confirmation"), Texts(W).Contains(FString(TEXT("Quit Aethervale?"))));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
