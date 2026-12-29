#include "AethervaleConfigStore.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

FAethervaleConfigStore::FAethervaleConfigStore(const FString& InIniPath)
	: IniPath(InIniPath)
{
	if (IniPath.IsEmpty())
	{
		bValid = GConfig != nullptr && !GGameUserSettingsIni.IsEmpty();
		return;
	}
	bValid = true;
	if (FPaths::FileExists(IniPath))
	{
		File.Read(IniPath);
	}
}

bool FAethervaleConfigStore::GetString(const TCHAR* Section, const TCHAR* Key, FString& Out) const
{
	if (!bValid)
	{
		return false;
	}
	FString Value;
	const bool bFound = IniPath.IsEmpty() ? GConfig->GetString(Section, Key, Value, GGameUserSettingsIni) : File.GetString(Section, Key, Value);
	if (bFound)
	{
		Out = Value;
	}
	return bFound;
}

bool FAethervaleConfigStore::GetInt(const TCHAR* Section, const TCHAR* Key, int32& Out) const
{
	FString Value;
	if (!GetString(Section, Key, Value))
	{
		return false;
	}
	Out = FCString::Atoi(*Value);
	return true;
}

bool FAethervaleConfigStore::GetFloat(const TCHAR* Section, const TCHAR* Key, float& Out) const
{
	FString Value;
	if (!GetString(Section, Key, Value))
	{
		return false;
	}
	Out = FCString::Atof(*Value);
	return true;
}

bool FAethervaleConfigStore::GetDouble(const TCHAR* Section, const TCHAR* Key, double& Out) const
{
	FString Value;
	if (!GetString(Section, Key, Value))
	{
		return false;
	}
	Out = FCString::Atod(*Value);
	return true;
}

bool FAethervaleConfigStore::GetBool(const TCHAR* Section, const TCHAR* Key, bool& Out) const
{
	FString Value;
	if (!GetString(Section, Key, Value))
	{
		return false;
	}
	Out = FCString::ToBool(*Value);
	return true;
}

void FAethervaleConfigStore::SetString(const TCHAR* Section, const TCHAR* Key, const FString& Value)
{
	if (!bValid)
	{
		return;
	}
	if (IniPath.IsEmpty())
	{
		GConfig->SetString(Section, Key, *Value, GGameUserSettingsIni);
	}
	else
	{
		File.SetString(Section, Key, *Value);
	}
}

void FAethervaleConfigStore::SetInt(const TCHAR* Section, const TCHAR* Key, int32 Value)
{
	SetString(Section, Key, FString::FromInt(Value));
}

void FAethervaleConfigStore::SetFloat(const TCHAR* Section, const TCHAR* Key, float Value)
{
	// Nine significant digits round-trip a float exactly.
	SetString(Section, Key, FString::Printf(TEXT("%.9g"), static_cast<double>(Value)));
}

void FAethervaleConfigStore::SetDouble(const TCHAR* Section, const TCHAR* Key, double Value)
{
	SetString(Section, Key, FString::Printf(TEXT("%.17g"), Value));
}

void FAethervaleConfigStore::SetBool(const TCHAR* Section, const TCHAR* Key, bool Value)
{
	SetString(Section, Key, Value ? TEXT("True") : TEXT("False"));
}

void FAethervaleConfigStore::Flush()
{
	if (!bValid)
	{
		return;
	}
	if (IniPath.IsEmpty())
	{
		GConfig->Flush(false, GGameUserSettingsIni);
		return;
	}
	const FString Dir = FPaths::GetPath(IniPath);
	if (!Dir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Dir, true);
	}
	File.Write(IniPath);
}
