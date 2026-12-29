#pragma once

#include "CoreMinimal.h"
#include "Misc/ConfigCacheIni.h"

/**
 * Batched key/value access to GameUserSettings.ini (ADR-0020 Phase 19B).
 * An empty path targets the live GGameUserSettingsIni; any other path is a
 * standalone .ini file, which automation tests use for isolation.
 */
class AETHERVALECLIENT_API FAethervaleConfigStore
{
public:
	explicit FAethervaleConfigStore(const FString& InIniPath = FString());

	bool IsValid() const { return bValid; }
	bool GetString(const TCHAR* Section, const TCHAR* Key, FString& Out) const;
	bool GetInt(const TCHAR* Section, const TCHAR* Key, int32& Out) const;
	bool GetFloat(const TCHAR* Section, const TCHAR* Key, float& Out) const;
	bool GetDouble(const TCHAR* Section, const TCHAR* Key, double& Out) const;
	bool GetBool(const TCHAR* Section, const TCHAR* Key, bool& Out) const;

	void SetString(const TCHAR* Section, const TCHAR* Key, const FString& Value);
	void SetInt(const TCHAR* Section, const TCHAR* Key, int32 Value);
	void SetFloat(const TCHAR* Section, const TCHAR* Key, float Value);
	void SetDouble(const TCHAR* Section, const TCHAR* Key, double Value);
	void SetBool(const TCHAR* Section, const TCHAR* Key, bool Value);
	void Flush();

private:
	FString IniPath;
	FConfigFile File;
	bool bValid = false;
};
