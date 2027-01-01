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
struct AETHERVALECLIENT_API FAethervaleStatusEffect
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString EffectId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 RemainingMs = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEquipmentLoadout
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Weapon;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Head;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Chest;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Trinket;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEntityState
{
	GENERATED_BODY()

	/** v0.7: active zone id (1 = Aethervale Meadow, 2 = Ashenwood Hollow). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 EntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString EntityKind = TEXT("player");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Archetype;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ClassId = TEXT("warrior");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 PrimaryColor = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 AccentColor = 3;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FVector WirePosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	double WireYawRad = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Hp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxHp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ResourceType = TEXT("rage");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Resource = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxResource = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Level = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Xp = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 XpToNext = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString State = TEXT("alive");

	/** v0.8 additive: authoritative posture ("standing" | "seated", ADR-0018). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Posture = TEXT("standing");

	/** v0.9 additive: guild name for <Guild Name> nameplate display (ADR-0019). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString GuildName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TargetId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleStatusEffect> Effects;

	/** v0.6.1 additive: true when a player Spawn carried an `equipment` object. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasEquipment = false;

	/** v0.6.1 additive: equipment from a player Spawn (valid only when bHasEquipment). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FAethervaleEquipmentLoadout Equipment;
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

	/** ChatBroadcast.from_entity_id (0 if absent); used to play emotes on the sender (ADR-0013 §3.2). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 FromEntityId = 0;

	/** Side quest 21 (protocol v10): utterance_id on the private NPC ChatBroadcast. */
	bool bHasUtteranceId = false;
	uint64 UtteranceId = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleAbilityCooldownData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString AbilityId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 CooldownMs = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ReadyAtTick = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 GcdMs = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 GcdReadyAtTick = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCombatEventData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ServerTick = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 SourceId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TargetId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString AbilityId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Kind;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Amount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 TargetHp = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 TargetMaxHp = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleProgressionData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 EntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Level = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Xp = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 XpToNext = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxHp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bLeveledUp = false;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleBagSlot
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Slot = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;
};

/** v0.6.1 additive S -> C EquipmentUpdate for another player in the zone. */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEquipmentUpdateData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 EntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FAethervaleEquipmentLoadout Equipment;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ServerTick = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCharacterStats
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxHp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 BonusHp = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 BonusPower = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 BonusArmor = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleInventoryData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Gold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 BagCapacity = 16;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleBagSlot> Bag;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FAethervaleEquipmentLoadout Equipment;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FAethervaleCharacterStats Stats;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleLootItem
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleLootDropData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 LootId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 OwnerEntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FVector WirePosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Gold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleLootItem> Items;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleQuestRewardItem
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleQuestEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString QuestId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Title;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Description;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString GiverArchetype = TEXT("quest_giver");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Status = TEXT("available");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ObjectiveText;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Progress = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Required = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 RewardXp = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 RewardGold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleQuestRewardItem> RewardItems;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleVendorItem
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 BuyPrice = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 SellPrice = 0;

	// Protocol v0.11 (Kingsmarket spec 8.1): present only on limited items, per player.
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bLimitedStock = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 StockRemaining = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 RestockSeconds = 0;
};

USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleVendorCatalogData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 NpcEntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString NpcName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleVendorItem> Items;
};

/** v0.7 S -> C ZoneTransfer payload (ADR-0015). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleZoneTransferData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 FromZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ToZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ZoneName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FVector WirePosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	double WireYawRad = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	float WorldTimeHours = 18.5f;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	float DayLengthSeconds = 1200.0f;

	/** Protocol v12: "portal" or "border". */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString TransferReason;

	/** Protocol v12: present on "border" transfers (e.g. "z1_z2"), absent on "portal". */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasLinkId = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString LinkId;

	/** Protocol v12: monotonically increasing zone epoch set by this transfer. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TransferEpoch = 0;

	/** Protocol v12: last processed movement input sequence number. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 LastProcessedSeq = 0;
};

/** Protocol v12 S -> C account-level EconomyResult payload (ADR-0023). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEconomyResultData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString RequestId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Status;
};

/** v0.7 S -> C WorldTimeSync payload (ADR-0015). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleWorldTimeSyncData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	float TimeOfDayHours = 18.5f;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	float DayLengthSeconds = 1200.0f;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ServerTick = 0;
};

/** v0.8 S -> C interactive world object entry (WorldObjectSync / WorldObjectUpdate, ADR-0018). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleWorldObjectEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ObjectId = 0;

	/** "seat", "door", or "harvest_node". */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Kind;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString TemplateId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FVector WirePosition = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	double WireYawRad = 0.0;

	/** "ready" / "depleted" for harvest_node, "closed" / "open" for door, "ready" for seat. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString State = TEXT("ready");

	/** EntityId currently occupying a seat (0 when unoccupied). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 OccupiedBy = 0;

	/** v0.9 additive: crafting station kind ("alchemy" | "blacksmithing", ADR-0019). */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString StationKind;
};

/** v0.8 S -> C WorldObjectSync payload (ADR-0018). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleWorldObjectSyncData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleWorldObjectEntry> Objects;
};

/** v0.8 S -> C PartyInviteReceived payload (ADR-0018). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervalePartyInviteData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 InviteId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString FromName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 PartyId = 0;
};

/** v0.8 S -> C single party member inside PartySync (ADR-0018). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervalePartyMemberData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 CharacterId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 EntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ClassId = TEXT("warrior");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Level = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Hp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxHp = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Resource = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 MaxResource = 100;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bOnline = true;
};

/** v0.8 S -> C PartySync payload (ADR-0018). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervalePartySyncData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 PartyId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 LeaderCharacterId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervalePartyMemberData> Members;
};

/** v0.9 S -> C WhisperReceived payload (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleWhisperMessage
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString FromName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ToName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Message;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bOutgoing = false;
};

/** v0.9 S -> C single friend entry inside FriendListSync (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleFriendEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ClassId = TEXT("warrior");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Level = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bOnline = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;
};

/** v0.9 S -> C single guild member inside GuildSync (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleGuildMember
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

	/** "leader", "officer", or "member". */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Rank = TEXT("member");

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bOnline = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 ZoneId = 1;
};

/** v0.9 S -> C GuildSync payload (ADR-0019). bInGuild == false when unguilded / guild == null. */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleGuildInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bInGuild = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 GuildId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Motd;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleGuildMember> Members;
};

/** v0.9 S -> C GuildInviteReceived payload (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleGuildInvite
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 GuildId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString GuildName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString InviterName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 TimeoutSecs = 30;
};

/** v0.9 S -> C single reagent requirement inside CraftRecipesSync (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCraftReagent
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;
};

/** v0.9 S -> C single crafting recipe inside CraftRecipesSync (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCraftRecipe
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString RecipeId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Name;

	/** "alchemy" or "blacksmithing". */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString StationKind;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString OutputItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 OutputQuantity = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleCraftReagent> Reagents;
};

/** v0.9 S -> C CraftResult payload (ADR-0019). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleCraftResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bSuccess = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString RecipeId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString OutputItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 OutputQuantity = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Error;
};

/** v12 Economy item entry used in direct trade offers and mail attachments (ADR-0023 §3.4, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleEconomyItemEntry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;

	bool operator==(const FAethervaleEconomyItemEntry& Other) const
	{
		return ItemId == Other.ItemId && Quantity == Other.Quantity;
	}
};

/** v12 S -> C TradeInvited payload (zone-scoped, ADR-0023 §4, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleTradeInvitedData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TradeId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 FromEntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString FromName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ExpiresInMs = 30000;
};

/** v12 S -> C TradeState payload (zone-scoped, ADR-0023 §4, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleTradeStateData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TradeId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 Revision = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 PartnerEntityId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString PartnerName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleEconomyItemEntry> SelfItems;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 SelfGold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bSelfConfirmed = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleEconomyItemEntry> PartnerItems;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 PartnerGold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bPartnerConfirmed = false;
};

/** v12 S -> C TradeClosed payload (zone-scoped, ADR-0023 §4, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleTradeClosedData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TradeId = 0;

	/** "completed" | "cancelled" | "declined" | "expired" | "failed" */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Result;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Reason;
};

/** v12 S -> C single mail summary row inside MailPage (ADR-0023 §5, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleMailSummary
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 MailId = 0;

	/** "player" | "returned" | "system" */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Kind;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString SenderName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Subject;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Gold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 AttachmentCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bIsRead = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bCanReturn = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 CreatedAt = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ExpiresAt = 0;
};

/** v12 S -> C MailPage payload (account-level, ADR-0023 §5, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleMailPageData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Page = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 TotalCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasMore = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleMailSummary> Mails;
};

/** v12 S -> C MailDetail payload (account-level, ADR-0023 §5, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleMailDetailData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 MailId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Kind;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString SenderName;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Subject;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Body;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Gold = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleEconomyItemEntry> Items;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bIsRead = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bCanReturn = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 CreatedAt = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 ExpiresAt = 0;
};

/** v12 S -> C MailNotice payload (account-level, ADR-0023 §5, §7). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleMailNoticeData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 UnreadCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 OpenCount = 0;
};

/** v12 S -> C MailBlockList payload (account-level, full authoritative block list). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleMailBlockListData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FString> BlockedNames;
};


/** v12 S -> C single auction row inside AuctionPage (ADR-0023 §6, §7; #219). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleAuctionListing
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 AuctionId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString ItemId;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Quantity = 1;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 StartBid = 0;

	/** Current highest bid; 0 when nobody has bid yet. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 CurrentBid = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasBid = false;

	/** Buyout price; 0 when the listing has no buyout. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Buyout = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasBuyout = false;

	/** Optimistic-concurrency version sent back as expected_version. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 Version = 0;

	/** "active" | "sold" | "expired" | "canceled" */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FString Status;

	/** Seconds left as reported by the server; negative when the server did not send it. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int64 TimeLeftSeconds = -1;

	/** Local receipt time (FPlatformTime::Seconds) used to count time_left_s down. */
	double ReceivedAtSeconds = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bIsOwn = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bIsHighestBidder = false;
};

/** v12 S -> C AuctionPage payload (zone-scoped, ADR-0023 §6, §7; #219). */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleAuctionPageData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 Page = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	int32 TotalCount = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bHasMore = false;

	/** True when this page answers an AuctionSearch with mine = true. */
	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	bool bMine = false;

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	TArray<FAethervaleAuctionListing> Auctions;
};

/** v12 S -> C AuctionUpdated payload, nested under "auction" (zone-scoped, ADR-0023 §6, §7; #219).
 * Sent only to the acting player, right after their EconomyResult; other changes appear on the next search. */
USTRUCT(BlueprintType)
struct AETHERVALECLIENT_API FAethervaleAuctionUpdatedData
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Aethervale")
	FAethervaleAuctionListing Auction;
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
