#include "AethervaleFabAssetRegistry.h"

#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/SoftObjectPtr.h"

#include <string>
#include <vector>

namespace
{
	std::string ToUtf8Std(const TCHAR* Str)
	{
		if (!Str || FCString::Strlen(Str) == 0)
		{
			return std::string();
		}
		FTCHARToUTF8 Conv(Str);
		return std::string(Conv.Get(), Conv.Length());
	}

	FString FromUtf8Std(const std::string& Str)
	{
		return FString(UTF8_TO_TCHAR(Str.c_str()));
	}
}

FAethervaleFabAssetRegistry::FAethervaleFabAssetRegistry()
{
	ReloadFromDisk();
}

FAethervaleFabAssetRegistry& FAethervaleFabAssetRegistry::Get()
{
	static FAethervaleFabAssetRegistry Instance;
	return Instance;
}

void FAethervaleFabAssetRegistry::ClearBindings()
{
	BindingsBySlot.Empty();
}

void FAethervaleFabAssetRegistry::ReloadFromDisk()
{
	BindingsBySlot.Empty();

	const TArray<FString> CandidatePaths = {
		FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"), TEXT("AethervaleFabBindings.json")),
		FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("LocalFabBindings.json")),
	};

	for (const FString& Path : CandidatePaths)
	{
		FString JsonText;
		if (FPaths::FileExists(Path) && FFileHelper::LoadFileToString(JsonText, *Path))
		{
			if (LoadFromJsonText(JsonText))
			{
				return;
			}
		}
	}
}

bool FAethervaleFabAssetRegistry::LoadFromJsonText(const FString& JsonText)
{
	BindingsBySlot.Empty();
	const std::string Utf8 = ToUtf8Std(*JsonText);
	std::vector<aethervale::FLocalFabBinding> Parsed;
	if (!aethervale::ParseLocalFabBindingsJson(Utf8, Parsed))
	{
		return false;
	}

	for (aethervale::FLocalFabBinding& Entry : Parsed)
	{
		const FString Key = FromUtf8Std(Entry.slot_id);
		if (!Key.IsEmpty())
		{
			BindingsBySlot.Add(Key, MoveTemp(Entry));
		}
	}
	return true;
}

const aethervale::FLocalFabBinding* FAethervaleFabAssetRegistry::FindBinding(const FString& SlotId) const
{
	return BindingsBySlot.Find(SlotId);
}

bool FAethervaleFabAssetRegistry::DoesUePackageExist(const std::string& ObjectPath)
{
	if (ObjectPath.empty())
	{
		return false;
	}
	const FSoftObjectPath SoftPath(FromUtf8Std(ObjectPath));
	const FString LongPkg = SoftPath.GetLongPackageName();
	return !LongPkg.IsEmpty() && FPackageName::DoesPackageExist(LongPkg);
}

aethervale::FResolvedAssetSlot FAethervaleFabAssetRegistry::ResolveSlot(
	const FString& SlotId,
	const TCHAR* Cc0BaselinePath,
	const TCHAR* EngineFallbackPath,
	double DefaultYawOffsetDeg,
	int32 WpoDisableDistanceCm,
	bool bRequireNanite) const
{
	aethervale::FAssetSlotDefinition Def;
	Def.slot_id = ToUtf8Std(*SlotId);
	Def.cc0_baseline_path = ToUtf8Std(Cc0BaselinePath);
	Def.engine_fallback_path = ToUtf8Std(EngineFallbackPath);
	Def.default_yaw_offset_deg = DefaultYawOffsetDeg;
	Def.wpo_disable_distance_cm = WpoDisableDistanceCm;
	Def.require_nanite = bRequireNanite;

	const aethervale::FLocalFabBinding* Local = FindBinding(SlotId);
	return aethervale::ResolveAssetSlot(Def, Local, &FAethervaleFabAssetRegistry::DoesUePackageExist);
}

UStaticMesh* FAethervaleFabAssetRegistry::TryLoadLocalFabStaticMesh(
	const FString& SlotId,
	FString* OutResolvedPath) const
{
	const aethervale::FLocalFabBinding* Binding = FindBinding(SlotId);
	if (!Binding || !DoesUePackageExist(Binding->asset_path))
	{
		return nullptr;
	}
	const FString AssetPath = FromUtf8Std(Binding->asset_path);
	TSoftObjectPtr<UStaticMesh> SoftPtr{FSoftObjectPath(AssetPath)};
	if (UStaticMesh* Loaded = SoftPtr.LoadSynchronous())
	{
		if (OutResolvedPath)
		{
			*OutResolvedPath = AssetPath;
		}
		return Loaded;
	}
	return nullptr;
}

UMaterialInterface* FAethervaleFabAssetRegistry::TryLoadLocalFabMaterial(
	const FString& SlotId,
	FString* OutResolvedPath) const
{
	const aethervale::FLocalFabBinding* Binding = FindBinding(SlotId);
	if (!Binding || !DoesUePackageExist(Binding->asset_path))
	{
		return nullptr;
	}
	const FString AssetPath = FromUtf8Std(Binding->asset_path);
	TSoftObjectPtr<UMaterialInterface> SoftPtr{FSoftObjectPath(AssetPath)};
	if (UMaterialInterface* Loaded = SoftPtr.LoadSynchronous())
	{
		if (OutResolvedPath)
		{
			*OutResolvedPath = AssetPath;
		}
		return Loaded;
	}
	return nullptr;
}

USkeletalMesh* FAethervaleFabAssetRegistry::TryLoadLocalFabSkeletalMesh(
	const FString& SlotId,
	double* OutScaleMultiplier,
	double* OutForwardYawOffsetDeg,
	FString* OutResolvedPath) const
{
	const aethervale::FLocalFabBinding* Binding = FindBinding(SlotId);
	if (!Binding || !DoesUePackageExist(Binding->asset_path))
	{
		return nullptr;
	}
	const FString AssetPath = FromUtf8Std(Binding->asset_path);
	TSoftObjectPtr<USkeletalMesh> SoftPtr{FSoftObjectPath(AssetPath)};
	if (USkeletalMesh* Loaded = SoftPtr.LoadSynchronous())
	{
		if (OutScaleMultiplier)
		{
			*OutScaleMultiplier = FMath::Clamp(Binding->scale_multiplier, 0.05, 25.0);
		}
		if (OutForwardYawOffsetDeg)
		{
			*OutForwardYawOffsetDeg = aethervale::NormalizeForwardYawOffsetDeg(Binding->forward_yaw_offset_deg);
		}
		if (OutResolvedPath)
		{
			*OutResolvedPath = AssetPath;
		}
		return Loaded;
	}
	return nullptr;
}
