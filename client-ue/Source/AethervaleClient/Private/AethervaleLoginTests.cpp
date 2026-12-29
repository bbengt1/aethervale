#include "Misc/AutomationTest.h"

#include "AethervaleLoginStore.h"
#include "AethervaleNetSubsystem.h"
#include "AethervalePlayerController.h"
#include "AethervaleSlateWidgets.h"
#include "Engine/GameInstance.h"
#include "Misc/ConfigCacheIni.h"
#include "UObject/Package.h"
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

	/** Points GGameUserSettingsIni at an isolated ini registered with GConfig for the scope's lifetime. */
	struct FScopedGConfigRedirect
	{
		FString Original;
		FString File;
		explicit FScopedGConfigRedirect(const FString& InFile)
			: Original(GGameUserSettingsIni)
			, File(InFile)
		{
			FPaths::NormalizeFilename(File);
			FFileHelper::SaveStringToFile(FString(TEXT("[AethervaleTest]\nIsolated=1\n")), *File);
			GConfig->LoadFile(File);
			GGameUserSettingsIni = File;
		}
		~FScopedGConfigRedirect()
		{
			GGameUserSettingsIni = Original;
			GConfig->UnloadFile(File);
		}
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
	if (!TestTrue(TEXT("GConfig available"), GConfig != nullptr))
	{
		return false;
	}
	AethervaleLoginTest::FTempConfig Temp;
	const FString Secret = TEXT("QaM19-Pw-7f3kZ9");
	const FString RealIni = GGameUserSettingsIni;
	FString RealBefore;
	GConfig->GetString(FAethervaleLoginStore::ConfigSection, TEXT("LastEmail"), RealBefore, RealIni);
	// A distinct base name keeps this clear of the engine's known GameUserSettings branch.
	AethervaleLoginTest::FScopedGConfigRedirect Redirect(FPaths::Combine(Temp.Dir, TEXT("AethervaleIsolatedUserSettings.ini")));
	// Default construction takes the production GConfig path.
	TSharedPtr<FAethervaleLoginStore> Store = MakeShared<FAethervaleLoginStore>();
	if (!TestFalse(TEXT("Isolated config starts empty"), Store->HasLastLogin()))
	{
		return false;
	}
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

	FString Cached;
	GConfig->GetString(FAethervaleLoginStore::ConfigSection, TEXT("LastEmail"), Cached, Redirect.File);
	TestEqual(TEXT("Saved through GConfig"), Cached, FString(TEXT("qa@example.com")));
	GConfig->Flush(false, Redirect.File);
	FString OnDisk;
	FFileHelper::LoadFileToString(OnDisk, *Redirect.File);
	TestTrue(TEXT("GConfig flushed to disk"), OnDisk.Contains(TEXT("LastEmail=qa@example.com")) && OnDisk.Contains(TEXT("Server0Name=Local")));
	const FAethervaleLoginStore Reloaded;
	TestEqual(TEXT("Reloads through GConfig"), Reloaded.GetLastEmail(), FString(TEXT("qa@example.com")));
	FString RealAfter;
	GConfig->GetString(FAethervaleLoginStore::ConfigSection, TEXT("LastEmail"), RealAfter, RealIni);
	TestEqual(TEXT("Real config untouched"), RealAfter, RealBefore);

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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleLoginPortValidationTest,
	"Aethervale.Phase19C.PortValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleLoginPortValidationTest::RunTest(const FString& Parameters)
{
	const FString Expected(TEXT("Port must be a number from 1 to 65535."));
	int32 Parsed = 0;
	TestTrue(TEXT("Lowest port"), FAethervaleLoginStore::ParsePort(TEXT("1"), Parsed) && Parsed == 1);
	TestTrue(TEXT("Highest port"), FAethervaleLoginStore::ParsePort(TEXT("65535"), Parsed) && Parsed == 65535);
	TestTrue(TEXT("Whitespace trimmed"), FAethervaleLoginStore::ParsePort(TEXT(" 8080 "), Parsed) && Parsed == 8080);

	AethervaleLoginTest::FTempConfig Temp;
	TSharedPtr<FAethervaleLoginStore> Store = MakeShared<FAethervaleLoginStore>(Temp.File);
	int32 Submits = 0;
	TSharedRef<SAethervaleLoginWidget> W = SNew(SAethervaleLoginWidget)
		.LoginStore(Store)
		.OnLoginSubmitted_Lambda([&Submits](const FString&, int32, const FString&, const FString&) { ++Submits; })
		.OnRegisterSubmitted_Lambda([&Submits](const FString&, int32, const FString&, const FString&) { ++Submits; });
	W->SetFields(TEXT("127.0.0.1"), 7777, TEXT("a@b.c"), TEXT("pw"));

	const TCHAR* BadText[] = {TEXT(""), TEXT("0"), TEXT("65536"), TEXT("70000"), TEXT("99999999999"), TEXT("-5"), TEXT("+80"), TEXT("abc"), TEXT("80abc"), TEXT("80.5")};
	for (const TCHAR* Bad : BadText)
	{
		W->SetPortText(Bad);
		W->SetStatusText(FString());
		W->HandleFieldCommitted(FText::GetEmpty(), ETextCommit::OnEnter);
		TestEqual(FString::Printf(TEXT("Login rejects '%s'"), Bad), W->GetStatusText(), Expected);
		W->SetStatusText(FString());
		W->Submit(true);
		TestEqual(FString::Printf(TEXT("Register rejects '%s'"), Bad), W->GetStatusText(), Expected);
		W->SetStatusText(FString());
		TestFalse(FString::Printf(TEXT("Save rejects '%s'"), Bad), W->SaveCurrentServer());
		TestEqual(FString::Printf(TEXT("Save error for '%s'"), Bad), W->GetStatusText(), Expected);
	}
	TestEqual(TEXT("No submit with a bad port"), Submits, 0);

	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	const int32 BadPorts[] = {-1, 0, 65536, 70000};
	for (int32 Bad : BadPorts)
	{
		FString Error;
		TestFalse(TEXT("Store refuses bad port"), Store->SaveServer(AethervaleLoginTest::Server(TEXT("Bad"), TEXT("127.0.0.1"), Bad), Error));
		TestEqual(TEXT("Store error"), Error, Expected);
		Store->RememberLogin(TEXT("127.0.0.1"), Bad, TEXT("a@b.c"));
		W->SetStatusText(FString());
		TestFalse(TEXT("Controller refuses bad port"), AAethervalePlayerController::ValidateLoginPort(Bad, &W.Get()));
		TestEqual(TEXT("Controller error"), W->GetStatusText(), Expected);
		TestFalse(TEXT("Connect refuses bad port"), Net->ConnectToServer(TEXT("127.0.0.1"), Bad));
	}
	TestEqual(TEXT("Nothing saved"), Store->GetServers().Num(), 0);
	TestFalse(TEXT("Nothing remembered"), Store->HasLastLogin());

	TestTrue(TEXT("Controller accepts valid port"), AAethervalePlayerController::ValidateLoginPort(65535, nullptr));
	W->SetPortText(TEXT("65535"));
	W->Submit(false);
	TestEqual(TEXT("Valid port submits"), Submits, 1);
	TestTrue(TEXT("Valid port saves"), W->SaveCurrentServer());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
