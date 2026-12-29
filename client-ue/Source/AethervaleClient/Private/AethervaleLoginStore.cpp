#include "AethervaleLoginStore.h"

#include "Misc/ConfigCacheIni.h"

namespace AethervaleLoginStoreImpl
{
	FString Clean(const FString& In)
	{
		FString Out = In.TrimStartAndEnd();
		Out.ReplaceInline(TEXT("\r"), TEXT(""));
		Out.ReplaceInline(TEXT("\n"), TEXT(""));
		return Out;
	}

	// Only for repairing hand-edited or corrupt saved data; user input is validated instead.
	int32 CleanPort(int32 Port) { return FAethervaleLoginStore::IsValidPort(Port) ? Port : 7777; }

	FString Key(int32 Index, const TCHAR* Field) { return FString::Printf(TEXT("Server%d%s"), Index, Field); }
}

bool FAethervaleLoginStore::ParsePort(const FString& Text, int32& OutPort)
{
	const FString Digits = Text.TrimStartAndEnd();
	if (Digits.IsEmpty())
	{
		return false;
	}
	int32 Value = 0;
	for (int32 i = 0; i < Digits.Len(); ++i)
	{
		const TCHAR Ch = Digits[i];
		if (Ch < TEXT('0') || Ch > TEXT('9'))
		{
			return false;
		}
		Value = Value * 10 + (Ch - TEXT('0'));
		if (Value > 65535)
		{
			return false;
		}
	}
	if (!IsValidPort(Value))
	{
		return false;
	}
	OutPort = Value;
	return true;
}

FAethervaleLoginStore::FAethervaleLoginStore(const FString& InFilePath)
	: FilePath(InFilePath)
{
	Load();
}

void FAethervaleLoginStore::Load()
{
	using namespace AethervaleLoginStoreImpl;
	FConfigFile File;
	if (!FilePath.IsEmpty())
	{
		File.Read(FilePath);
	}
	auto Get = [this, &File](const FString& K) -> FString
	{
		FString V;
		if (!FilePath.IsEmpty())
		{
			File.GetString(ConfigSection, *K, V);
		}
		else if (GConfig && !GGameUserSettingsIni.IsEmpty())
		{
			GConfig->GetString(ConfigSection, *K, V, GGameUserSettingsIni);
		}
		return V;
	};

	LastHost = Clean(Get(TEXT("LastHost")));
	LastPort = CleanPort(FCString::Atoi(*Get(TEXT("LastPort"))));
	LastEmail = Clean(Get(TEXT("LastEmail")));
	Servers.Reset();
	const int32 Count = FMath::Clamp(FCString::Atoi(*Get(TEXT("ServerCount"))), 0, static_cast<int32>(MaxSavedServers));
	for (int32 i = 0; i < Count; ++i)
	{
		FAethervaleSavedServer S;
		S.Name = Clean(Get(Key(i, TEXT("Name"))));
		S.Host = Clean(Get(Key(i, TEXT("Host"))));
		S.Port = CleanPort(FCString::Atoi(*Get(Key(i, TEXT("Port")))));
		S.Email = Clean(Get(Key(i, TEXT("Email"))));
		if (!S.Name.IsEmpty() && !S.Host.IsEmpty() && FindServer(S.Name) == INDEX_NONE)
		{
			Servers.Add(S);
		}
	}
}

void FAethervaleLoginStore::Persist() const
{
	using namespace AethervaleLoginStoreImpl;
	const bool bFile = !FilePath.IsEmpty();
	if (!bFile && (!GConfig || GGameUserSettingsIni.IsEmpty()))
	{
		return;
	}
	FConfigFile File;
	auto Set = [this, &File, bFile](const FString& K, const FString& V)
	{
		if (bFile)
		{
			File.SetString(ConfigSection, *K, *V);
		}
		else
		{
			GConfig->SetString(ConfigSection, *K, *V, GGameUserSettingsIni);
		}
	};

	Set(TEXT("LastHost"), LastHost);
	Set(TEXT("LastPort"), FString::FromInt(LastPort));
	Set(TEXT("LastEmail"), LastEmail);
	Set(TEXT("ServerCount"), FString::FromInt(Servers.Num()));
	for (int32 i = 0; i < MaxSavedServers; ++i)
	{
		// Unused slots are blanked so deleted entries do not linger.
		const FAethervaleSavedServer S = Servers.IsValidIndex(i) ? Servers[i] : FAethervaleSavedServer();
		Set(Key(i, TEXT("Name")), S.Name);
		Set(Key(i, TEXT("Host")), S.Host);
		Set(Key(i, TEXT("Port")), Servers.IsValidIndex(i) ? FString::FromInt(S.Port) : FString());
		Set(Key(i, TEXT("Email")), S.Email);
	}

	if (bFile)
	{
		File.Write(FilePath);
	}
	else
	{
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

void FAethervaleLoginStore::RememberLogin(const FString& Host, int32 Port, const FString& Email)
{
	using namespace AethervaleLoginStoreImpl;
	if (!IsValidPort(Port))
	{
		return;
	}
	LastHost = Clean(Host);
	if (LastHost.IsEmpty())
	{
		LastHost = TEXT("127.0.0.1");
	}
	LastPort = Port;
	LastEmail = Clean(Email);
	Persist();
}

int32 FAethervaleLoginStore::FindServer(const FString& Name) const
{
	const FString Wanted = AethervaleLoginStoreImpl::Clean(Name);
	return Servers.IndexOfByPredicate([&Wanted](const FAethervaleSavedServer& S) { return S.Name.Equals(Wanted, ESearchCase::IgnoreCase); });
}

bool FAethervaleLoginStore::SaveServer(const FAethervaleSavedServer& Server, FString& OutError)
{
	using namespace AethervaleLoginStoreImpl;
	OutError.Reset();
	FAethervaleSavedServer S;
	S.Host = Clean(Server.Host);
	S.Port = Server.Port;
	S.Email = Clean(Server.Email);
	S.Name = Clean(Server.Name);
	if (S.Host.IsEmpty())
	{
		OutError = TEXT("Enter a server host first.");
		return false;
	}
	if (!IsValidPort(S.Port))
	{
		OutError = InvalidPortMessage;
		return false;
	}
	if (S.Name.IsEmpty())
	{
		S.Name = FString::Printf(TEXT("%s:%d"), *S.Host, S.Port);
	}
	const int32 Existing = FindServer(S.Name);
	if (Existing != INDEX_NONE)
	{
		Servers[Existing] = S;
	}
	else if (Servers.Num() >= MaxSavedServers)
	{
		OutError = FullMessage;
		return false;
	}
	else
	{
		Servers.Add(S);
	}
	Persist();
	return true;
}

bool FAethervaleLoginStore::DeleteServer(int32 Index)
{
	if (!Servers.IsValidIndex(Index))
	{
		return false;
	}
	Servers.RemoveAt(Index);
	Persist();
	return true;
}
