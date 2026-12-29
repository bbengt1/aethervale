#include "Misc/AutomationTest.h"

#include "AethervaleLoginStore.h"
#include "AethervaleSlateWidgets.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleLoginTest
{
	struct FTempConfig
	{
		FString Dir;
		FString File;
		FTempConfig()
		{
			Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::AutomationTransientDir(), TEXT("AethervaleLogin_") + FGuid::NewGuid().ToString()));
			IFileManager::Get().MakeDirectory(*Dir, true);
			File = FPaths::Combine(Dir, TEXT("GameUserSettings.ini"));
		}
		~FTempConfig() { IFileManager::Get().DeleteDirectory(*Dir, false, true); }
	};

	FAethervaleSavedServer Server(const FString& Name, const FString& Host, int32 Port, const FString& Email = FString())
	{
		FAethervaleSavedServer S;
		S.Name = Name;
		S.Host = Host;
		S.Port = Port;
		S.Email = Email;
		return S;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleLoginEnterSubmitTest,
	"Aethervale.Phase19C.LoginEnterSubmit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleLoginEnterSubmitTest::RunTest(const FString& Parameters)
{
	int32 Logins = 0;
	int32 Registers = 0;
	FString GotHost, GotEmail;
	int32 GotPort = 0;
	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget)
		.OnLoginSubmitted_Lambda([&](const FString& H, int32 P, const FString& E, const FString&) { ++Logins; GotHost = H; GotPort = P; GotEmail = E; })
		.OnRegisterSubmitted_Lambda([&](const FString&, int32, const FString&, const FString&) { ++Registers; });
	W->SetFields(TEXT("play.example.com"), 9000, TEXT("a@b.c"), TEXT("pw"));

	W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::OnUserMovedFocus);
	W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::OnCleared);
	W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::Default);
	TestEqual(TEXT("Non-Enter commits do nothing"), Logins, 0);

	W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::OnEnter);
	TestEqual(TEXT("Enter submits once"), Logins, 1);
	TestEqual(TEXT("Enter never registers"), Registers, 0);
	TestEqual(TEXT("Host passed"), GotHost, FString(TEXT("play.example.com")));
	TestEqual(TEXT("Port passed"), GotPort, 9000);
	TestEqual(TEXT("Email passed"), GotEmail, FString(TEXT("a@b.c")));

	TestEqual(TEXT("Tab Host->Port"), SAethervaleLoginWidget::NextTabIndex(0, false), 1);
	TestEqual(TEXT("Tab Port->Email"), SAethervaleLoginWidget::NextTabIndex(1, false), 2);
	TestEqual(TEXT("Tab Email->Password"), SAethervaleLoginWidget::NextTabIndex(2, false), 3);
	TestEqual(TEXT("Shift-Tab"), SAethervaleLoginWidget::NextTabIndex(2, true), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleRememberedLoginTest,
	"Aethervale.Phase19C.RememberedLoginFields",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleRememberedLoginTest::RunTest(const FString& Parameters)
{
	AethervaleLoginTest::FTempConfig Temp;
	FAethervaleLoginStore Store(Temp.File);
	TestFalse(TEXT("Nothing remembered initially"), Store.HasLastLogin());
	Store.RememberLogin(TEXT("realm.example.com"), 8123, TEXT("brent@example.com"));
	TestTrue(TEXT("Config written"), IFileManager::Get().FileExists(*Temp.File));

	const FAethervaleLoginStore Reloaded(Temp.File);
	TestTrue(TEXT("Remembered"), Reloaded.HasLastLogin());
	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget)
		.InitialHost(Reloaded.GetLastHost()).InitialPort(Reloaded.GetLastPort()).InitialEmail(Reloaded.GetLastEmail());
	TestEqual(TEXT("Host restored"), W->GetHostText(), FString(TEXT("realm.example.com")));
	TestEqual(TEXT("Port restored"), W->GetPortText(), FString(TEXT("8123")));
	TestEqual(TEXT("Email restored"), W->GetEmailText(), FString(TEXT("brent@example.com")));
	TestTrue(TEXT("Password empty"), W->GetPasswordText().IsEmpty());

	FString Raw;
	FFileHelper::LoadFileToString(Raw, *Temp.File);
	TestFalse(TEXT("No password key"), Raw.Contains(TEXT("password")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleSavedServersCapTest,
	"Aethervale.Phase19C.SavedServersCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleSavedServersCapTest::RunTest(const FString& Parameters)
{
	using AethervaleLoginTest::Server;
	AethervaleLoginTest::FTempConfig Temp;
	TSharedPtr<FAethervaleLoginStore> Store = MakeShared<FAethervaleLoginStore>(Temp.File);
	FString Error;
	for (int32 i = 0; i < 5; ++i)
	{
		TestTrue(TEXT("Save within cap"), Store->SaveServer(Server(FString::Printf(TEXT("Realm %d"), i), FString::Printf(TEXT("10.0.0.%d"), i), 7000 + i), Error));
	}
	TestFalse(TEXT("6th refused"), Store->SaveServer(Server(TEXT("Realm 5"), TEXT("10.0.0.5"), 7005), Error));
	TestEqual(TEXT("Refusal message"), Error, FString(TEXT("Saved servers full, delete one first.")));
	if (!TestEqual(TEXT("Still 5"), Store->GetServers().Num(), 5))
	{
		return false;
	}
	for (int32 i = 0; i < 5; ++i)
	{
		TestEqual(TEXT("Not overwritten"), Store->GetServers()[i].Host, FString::Printf(TEXT("10.0.0.%d"), i));
	}

	TestTrue(TEXT("Same name updates when full"), Store->SaveServer(Server(TEXT("realm 2"), TEXT("10.9.9.9"), 7777, TEXT("x@y.z")), Error));
	TestEqual(TEXT("Update keeps count"), Store->GetServers().Num(), 5);
	TestEqual(TEXT("Update keeps position"), Store->GetServers()[2].Host, FString(TEXT("10.9.9.9")));

	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget).LoginStore(Store);
	W->SetFields(TEXT("10.0.0.6"), 7006, TEXT(""), TEXT(""));
	W->SetServerNameText(TEXT("Realm 6"));
	TestFalse(TEXT("Widget refuses 6th"), W->SaveCurrentServer());
	TestEqual(TEXT("Widget shows refusal"), W->GetStatusText(), FString(TEXT("Saved servers full, delete one first.")));

	TestTrue(TEXT("Select"), W->SelectSavedServer(2));
	TestEqual(TEXT("Select fills host"), W->GetHostText(), FString(TEXT("10.9.9.9")));
	TestEqual(TEXT("Select fills port"), W->GetPortText(), FString(TEXT("7777")));
	TestEqual(TEXT("Select fills email"), W->GetEmailText(), FString(TEXT("x@y.z")));
	TestTrue(TEXT("Delete selected"), W->DeleteSelectedServer());
	TestFalse(TEXT("Nothing selected to delete"), W->DeleteSelectedServer());

	const FAethervaleLoginStore Reloaded(Temp.File);
	if (TestEqual(TEXT("Reload count"), Reloaded.GetServers().Num(), 4))
	{
		const TCHAR* Expected[] = {TEXT("Realm 0"), TEXT("Realm 1"), TEXT("Realm 3"), TEXT("Realm 4")};
		for (int32 i = 0; i < 4; ++i)
		{
			TestEqual(TEXT("Order kept"), Reloaded.GetServers()[i].Name, FString(Expected[i]));
		}
		TestEqual(TEXT("Port kept"), Reloaded.GetServers()[3].Port, 7004);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleNoPasswordPersistedTest,
	"Aethervale.Phase19C.NoPasswordPersisted",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleNoPasswordPersistedTest::RunTest(const FString& Parameters)
{
	AethervaleLoginTest::FTempConfig Temp;
	const FString Secret = TEXT("QaM19-Pw-7f3kZ9");
	TSharedPtr<FAethervaleLoginStore> Store = MakeShared<FAethervaleLoginStore>(Temp.File);
	bool bSubmitted = false;
	// Mirrors the controller: a successful login remembers host, port and email only.
	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget)
		.LoginStore(Store)
		.OnLoginSubmitted_Lambda([&](const FString& H, int32 P, const FString& E, const FString& Pw)
		{
			bSubmitted = (Pw == Secret);
			Store->RememberLogin(H, P, E);
		});
	W->SetFields(TEXT("127.0.0.1"), 7777, TEXT("qa@example.com"), Secret);
	W->SetServerNameText(TEXT("Local"));
	TestTrue(TEXT("Server saved"), W->SaveCurrentServer());
	W->HandleFieldCommitted(FText::FromString(Secret), ETextCommit::OnEnter);
	TestTrue(TEXT("Login submitted with password"), bSubmitted);

	TArray<FString> Files;
	IFileManager::Get().FindFilesRecursive(Files, *Temp.Dir, TEXT("*"), true, false);
	TestTrue(TEXT("Config files written"), Files.Num() > 0);
	bool bSawEmail = false;
	for (const FString& F : Files)
	{
		FString Raw;
		FFileHelper::LoadFileToString(Raw, *F);
		bSawEmail |= Raw.Contains(TEXT("qa@example.com"));
		TestFalse(TEXT("Password not on disk"), Raw.Contains(Secret));
		TestFalse(TEXT("No password key on disk"), Raw.Contains(TEXT("password")));
	}
	TestTrue(TEXT("Email was persisted"), bSawEmail);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
