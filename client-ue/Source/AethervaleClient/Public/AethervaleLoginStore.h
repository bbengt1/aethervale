#pragma once

#include "CoreMinimal.h"

/** One saved server. There is deliberately no password field. */
struct FAethervaleSavedServer
{
	FString Name;
	FString Host;
	int32 Port = 7777;
	FString Email; // optional
};

/**
 * Remembered login fields and saved servers (ADR-0020 Phase 19C), stored in GameUserSettings.ini.
 * Passwords are never accepted or written.
 */
class AETHERVALECLIENT_API FAethervaleLoginStore
{
public:
	static constexpr int32 MaxSavedServers = 5;
	static constexpr const TCHAR* ConfigSection = TEXT("/Script/AethervaleClient.AethervaleLoginSettings");
	static constexpr const TCHAR* FullMessage = TEXT("Saved servers full, delete one first.");

	static constexpr const TCHAR* InvalidPortMessage = TEXT("Port must be a number from 1 to 65535.");
	static bool IsValidPort(int32 Port) { return Port >= 1 && Port <= 65535; }
	/** Accepts only decimal digits (surrounding whitespace allowed) in 1-65535. */
	static bool ParsePort(const FString& Text, int32& OutPort);

	/** Empty path uses the per-machine GameUserSettings.ini; otherwise a standalone ini file (tests). */
	explicit FAethervaleLoginStore(const FString& InFilePath = FString());

	bool HasLastLogin() const { return !LastHost.IsEmpty(); }
	const FString& GetLastHost() const { return LastHost; }
	int32 GetLastPort() const { return LastPort; }
	const FString& GetLastEmail() const { return LastEmail; }
	void RememberLogin(const FString& Host, int32 Port, const FString& Email);

	const TArray<FAethervaleSavedServer>& GetServers() const { return Servers; }
	int32 FindServer(const FString& Name) const;
	/** Adds or updates (same name, case-insensitive). Returns false with OutError set when refused. */
	bool SaveServer(const FAethervaleSavedServer& Server, FString& OutError);
	bool DeleteServer(int32 Index);

private:
	void Load();
	void Persist() const;

	FString FilePath;
	FString LastHost;
	int32 LastPort = 7777;
	FString LastEmail;
	TArray<FAethervaleSavedServer> Servers;
};
