#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.generated.h"

UENUM(BlueprintType)
enum class EAethervaleClientPhase : uint8
{
	Login UMETA(DisplayName = "Login"),
	CharacterSelect UMETA(DisplayName = "Character Select"),
	InWorld UMETA(DisplayName = "In World"),
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCharacterSummary
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 CharacterId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ClassId = TEXT("warrior");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Level = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 PrimaryColor = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 AccentColor = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEntityState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 EntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString EntityKind = TEXT("player");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ClassId = TEXT("warrior");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 PrimaryColor = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FVector WirePosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	double WireYawRad = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Hp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxHp = 100;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleWorldSnapshotData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ServerTick = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 AckSeq = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleEntityState> Entities;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleChatEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Channel = TEXT("zone");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString SenderName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Text;
};

namespace AethervalePalettes
{
	inline FLinearColor GetPaletteColor(int32 PaletteIndex)
	{
		switch (FMath::Clamp(PaletteIndex, 0, 5))
		{
		case 0: return FLinearColor(0.24f, 0.46f, 0.86f, 1.0f); // Royal Blue
		case 1: return FLinearColor(0.80f, 0.22f, 0.24f, 1.0f); // Crimson
		case 2: return FLinearColor(0.20f, 0.66f, 0.36f, 1.0f); // Emerald
		case 3: return FLinearColor(0.88f, 0.72f, 0.24f, 1.0f); // Gold
		case 4: return FLinearColor(0.56f, 0.34f, 0.82f, 1.0f); // Violet
		default: return FLinearColor(0.24f, 0.26f, 0.32f, 1.0f); // Obsidian
		}
	}
}
