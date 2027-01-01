#include "AethervaleNetSubsystem.h"
#include "LyraNpc.h"

#include "Dom/JsonObject.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#include "ProtocolV5.h"

#include <string>
#include <utility>

void UAethervaleNetSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UAethervaleNetSubsystem::Deinitialize()
{
	Disconnect();
	Super::Deinitialize();
}

bool UAethervaleNetSubsystem::ConnectToServer(const FString& Host, int32 Port)
{
	if (Port < 1 || Port > 65535)
	{
		OnDisconnected.Broadcast(TEXT("Port must be a number from 1 to 65535."));
		return false;
	}
	Disconnect();

	ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!SocketSub)
	{
		OnDisconnected.Broadcast(TEXT("Socket subsystem unavailable"));
		return false;
	}

	TSharedRef<FInternetAddr> RemoteAddr = SocketSub->CreateInternetAddr();
	FIPv4Address ParsedIp;
	if (FIPv4Address::Parse(Host, ParsedIp))
	{
		RemoteAddr->SetIp(ParsedIp.Value);
	}
	else
	{
		FAddressInfoResult AddrInfo = SocketSub->GetAddressInfo(
			*Host,
			nullptr,
			EAddressInfoFlags::Default,
			NAME_None,
			SOCKTYPE_Streaming
		);
		if (AddrInfo.ReturnCode != SE_NO_ERROR || AddrInfo.Results.Num() == 0)
		{
			OnDisconnected.Broadcast(FString::Printf(TEXT("Could not resolve host: %s"), *Host));
			return false;
		}
		RemoteAddr = AddrInfo.Results[0].Address;
	}
	RemoteAddr->SetPort(Port);

	Socket = SocketSub->CreateSocket(NAME_Stream, TEXT("AethervaleTcpSocket"), RemoteAddr->GetProtocolType());
	if (!Socket)
	{
		OnDisconnected.Broadcast(TEXT("Failed to create TCP socket"));
		return false;
	}

	Socket->SetNoDelay(true);
	Socket->SetNonBlocking(false);
	if (!Socket->Connect(*RemoteAddr))
	{
		SocketSub->DestroySocket(Socket);
		Socket = nullptr;
		OnDisconnected.Broadcast(FString::Printf(TEXT("Could not connect to %s:%d"), *Host, Port));
		return false;
	}

	Socket->SetNonBlocking(true);
	bConnected = true;
	RecvBuffer.clear();
	PingAccumulatorSec = 0.0f;

	OnConnected.Broadcast();
	SendHello();
	return true;
}

bool UAethervaleNetSubsystem::IsConnectionAliveForEnterRetry() const
{
	if (!IsConnected())
	{
		return false;
	}
	const ESocketConnectionState State = Socket->GetConnectionState();
	return State != SCS_ConnectionError && State != SCS_NotConnected;
}

void UAethervaleNetSubsystem::CancelCharacterEnterRetry()
{
	if (EnterRetry.Cancel())
	{
		OnEnterWorldStatus.Broadcast(FString());
	}
}

void UAethervaleNetSubsystem::Disconnect()
{
	ClearInventoryActions();
	HarvestNodeIds.Reset();
	bHasInventory = false;
	const bool bWasConnected = bConnected;
	bConnected = false;
	CancelCharacterEnterRetry();
	EnterRetry.ClearConnection();
	CurrentZoneEpoch = 0;
	LocalEntityId = 0;
	// The server may have committed a vendor request whose result never arrived.
	// Keep it for an identical retry by the same character.
	VendorRequestTracker.MarkRetryableFailure();
	EconomyRequestTracker.MarkRetryableFailure();
	RecvBuffer.clear();

	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			SocketSub->DestroySocket(Socket);
		}
		Socket = nullptr;
	}

	if (bWasConnected)
	{
		OnDisconnected.Broadcast(TEXT("Disconnected from server"));
	}
}

bool UAethervaleNetSubsystem::IsConnected() const
{
	return bConnected && Socket != nullptr;
}

void UAethervaleNetSubsystem::PollNetwork(float DeltaSeconds)
{
	if (!IsConnected())
	{
		CancelCharacterEnterRetry();
		return;
	}
	const uint64 RetryScheduleSeqBeforePoll = EnterRetryScheduleSeq;
	const uint64 InventoryScheduleBeforePoll = InventoryActionTracker.ScheduleSequence();

	// Drain and process any pending bytes BEFORE checking for a connection error: the server may
	// send a final frame (e.g. HelloReject / AuthReject) and then close the socket, and that data
	// must be read and surfaced to the user instead of being dropped.
	bool bRecvFailed = false;
	uint32 PendingBytes = 0;
	while (Socket && Socket->HasPendingData(PendingBytes) && PendingBytes > 0)
	{
		TArray<uint8> Chunk;
		Chunk.SetNumUninitialized(FMath::Min<uint32>(PendingBytes, 16384u));
		int32 BytesRead = 0;
		if (!Socket->Recv(Chunk.GetData(), Chunk.Num(), BytesRead, ESocketReceiveFlags::None))
		{
			// Peer closed/reset: stop reading, but still decode whatever already arrived below.
			UE_LOG(LogTemp, Warning, TEXT("AethervaleNet: Socket->Recv failed"));
			bRecvFailed = true;
			break;
		}
		if (BytesRead <= 0)
		{
			break;
		}
		RecvBuffer.insert(RecvBuffer.end(), Chunk.GetData(), Chunk.GetData() + BytesRead);
	}

	if (!RecvBuffer.empty())
	{
		const aethervale::FFrameDecodeResult Decoded = aethervale::FProtocolV5::DecodeFrames(RecvBuffer);
		if (!Decoded.error.empty())
		{
			OnServerError.Broadcast(FString(UTF8_TO_TCHAR(Decoded.error.c_str())));
			Disconnect();
			return;
		}
		for (const std::string& Payload : Decoded.payloads)
		{
			ProcessServerPayload(FString(UTF8_TO_TCHAR(Payload.c_str())));
		}
	}

	if (!IsConnected() || !Socket)
	{
		// A processed frame may already have disconnected us.
		return;
	}

	if (bRecvFailed || Socket->GetConnectionState() == SCS_ConnectionError)
	{
		ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		const int32 LastError = SocketSub ? static_cast<int32>(SocketSub->GetLastErrorCode()) : -1;
		UE_LOG(LogTemp, Warning, TEXT("AethervaleNet: socket %s (last socket error %d)"),
			bRecvFailed ? TEXT("Recv failed") : TEXT("reported SCS_ConnectionError"), LastError);
		Disconnect();
		return;
	}

	// Incoming messages above run first, so LoginOk or a disconnect cancels a due retry.
	if (EnterRetry.IsPending() && RetryScheduleSeqBeforePoll == EnterRetryScheduleSeq)
	{
		const bool bAlive = IsConnectionAliveForEnterRetry();
		const std::optional<int64_t> RetryCharacter =
			EnterRetry.Advance(static_cast<double>(DeltaSeconds) * 1000.0, bAlive);
		if (!bAlive)
		{
			Disconnect();
			return;
		}
		if (RetryCharacter.has_value())
		{
			if (!SendJsonPayload(aethervale::FProtocolV5::MakeCharacterEnterWorld(
				static_cast<uint64_t>(*RetryCharacter))))
			{
				EnterRetry.DiscardUnsentRetry();
				CancelCharacterEnterRetry();
				OnServerError.Broadcast(TEXT("Could not retry entering the world. Please try again."));
				return;
			}
		}
	}

	if (InventoryActionTracker.Size() > 0)
	{
		const std::vector<aethervale::FInventoryAction> Due =
			InventoryActionTracker.Advance(static_cast<double>(DeltaSeconds) * 1000.0, InventoryScheduleBeforePoll);
		uint64 Generation = InventoryGeneration;
		bool bStopPoll = false;
		bool bDisconnectedBySendFailure = false;
		InventoryActionTracker.ProcessDueRetries(
			Due,
			[&](const aethervale::FInventoryAction& Action) -> aethervale::EInventoryRetryCheck
			{
				if (Generation != InventoryGeneration)
				{
					return aethervale::EInventoryRetryCheck::Stop;
				}
				if (bDisconnectedBySendFailure)
				{
					// The previous failed send closed the connection. Report each remaining retry
					// without sending an old action into a newly opened connection.
					return aethervale::EInventoryRetryCheck::Send;
				}
				if (!IsConnectionAliveForEnterRetry())
				{
					Disconnect();
					bStopPoll = true;
					return aethervale::EInventoryRetryCheck::Stop;
				}
				bool bSafe = Action.zone_epoch == CurrentZoneEpoch;
				if (bSafe && Action.slot_known)
				{
					std::string CurrentItem;
					int32 CurrentQuantity = 0;
					ReadInventorySlot(Action, CurrentItem, CurrentQuantity);
					bSafe = CurrentItem == Action.slot_item
						&& (Action.kind != aethervale::EInventoryActionKind::Drop || CurrentQuantity == Action.slot_quantity);
				}
				if (!bSafe)
				{
					InventoryActionTracker.Remove(Action.sequence);
					OnServerRequestError.Broadcast(TEXT("economy_conflict"), FString(UTF8_TO_TCHAR(Action.request_id.c_str())));
					OnServerErrorCode.Broadcast(TEXT("economy_conflict"), 0);
					OnServerError.Broadcast(TEXT("Your inventory changed before the action could be retried. Please try again."));
					if (!IsConnected())
					{
						bStopPoll = true;
						return aethervale::EInventoryRetryCheck::Stop;
					}
					return aethervale::EInventoryRetryCheck::Skip;
				}
				return aethervale::EInventoryRetryCheck::Send;
			},
			[&](const aethervale::FInventoryAction& Action) -> bool
			{
				if (bDisconnectedBySendFailure)
				{
					return false;
				}
				// Resend the exact bytes; do not register this as a new action with a fresh retry budget.
				const bool bSent = SendJsonPayload(Action.payload);
				if (!bSent && !IsConnected() && Generation != InventoryGeneration)
				{
					bDisconnectedBySendFailure = true;
					Generation = InventoryGeneration;
				}
				return bSent;
			},
			[&](const aethervale::FInventoryAction&)
			{
				OnServerError.Broadcast(TEXT("Could not retry the inventory action. Please try again."));
			});
		if (bStopPoll || bDisconnectedBySendFailure)
		{
			return;
		}
	}

	// Server enforces AETHERVALE_IDLE_TIMEOUT_MS (5000 ms); ping every 1.5 s to match the Godot client.
	PingAccumulatorSec += DeltaSeconds;
	if (PingAccumulatorSec >= 1.5f)
	{
		PingAccumulatorSec = 0.0f;
		SendPing();
	}
}

void UAethervaleNetSubsystem::ClearInventoryActions()
{
	InventoryActionTracker.Clear();
	DeferredCraftFailure.Reset();
	++InventoryGeneration;
}

void UAethervaleNetSubsystem::ReadInventorySlot(const aethervale::FInventoryAction& Action, std::string& OutItem, int32& OutQuantity) const
{
	FString Item;
	OutQuantity = 0;
	if (Action.kind == aethervale::EInventoryActionKind::Unequip)
	{
		if (Action.target == "weapon") { Item = LastInventory.Equipment.Weapon; }
		else if (Action.target == "head") { Item = LastInventory.Equipment.Head; }
		else if (Action.target == "chest") { Item = LastInventory.Equipment.Chest; }
		else if (Action.target == "trinket") { Item = LastInventory.Equipment.Trinket; }
		OutQuantity = Item.IsEmpty() ? 0 : 1;
	}
	else
	{
		for (const FAethervaleBagSlot& Slot : LastInventory.Bag)
		{
			if (static_cast<int64>(Slot.Slot) == Action.target_id)
			{
				Item = Slot.ItemId;
				OutQuantity = Slot.Quantity;
				break;
			}
		}
	}
	const FTCHARToUTF8 ItemUtf8(*Item);
	OutItem.assign(ItemUtf8.Get(), static_cast<size_t>(ItemUtf8.Length()));
}

bool UAethervaleNetSubsystem::SendInventoryAction(aethervale::FInventoryAction Action)
{
	Action.zone_epoch = CurrentZoneEpoch;
	const bool bSlotAction = Action.kind == aethervale::EInventoryActionKind::Equip
		|| Action.kind == aethervale::EInventoryActionKind::Unequip
		|| Action.kind == aethervale::EInventoryActionKind::Use
		|| Action.kind == aethervale::EInventoryActionKind::Drop;
	if (bSlotAction && bHasInventory)
	{
		Action.slot_known = true;
		ReadInventorySlot(Action, Action.slot_item, Action.slot_quantity);
	}
	aethervale::FInventoryActionTracker::Prepare(Action);
	if (!SendJsonPayload(Action.payload))
	{
		return false;
	}
	InventoryActionTracker.Track(std::move(Action));
	return true;
}

bool UAethervaleNetSubsystem::SendJsonPayload(const std::string& JsonPayload)
{
	if (!IsConnected())
	{
		return false;
	}

	const auto Frame = aethervale::FProtocolV5::EncodeFrame(JsonPayload);
	if (!Frame.has_value())
	{
		return false;
	}

	int32 TotalSent = 0;
	const int32 FrameLen = static_cast<int32>(Frame->size());
	while (TotalSent < FrameLen)
	{
		int32 SentNow = 0;
		if (!Socket->Send(Frame->data() + TotalSent, FrameLen - TotalSent, SentNow) || SentNow <= 0)
		{
			Disconnect();
			return false;
		}
		TotalSent += SentNow;
	}
	return true;
}

bool UAethervaleNetSubsystem::SendHello()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeHello());
}

bool UAethervaleNetSubsystem::SendAuthRegister(const FString& Email, const FString& Password)
{
	CancelCharacterEnterRetry();
	const FTCHARToUTF8 EmailUtf8(*Email);
	const FTCHARToUTF8 PassUtf8(*Password);
	return SendJsonPayload(aethervale::FProtocolV5::MakeAuthRegister(
		std::string_view(EmailUtf8.Get(), EmailUtf8.Length()),
		std::string_view(PassUtf8.Get(), PassUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendAuthLogin(const FString& Email, const FString& Password)
{
	CancelCharacterEnterRetry();
	const FTCHARToUTF8 EmailUtf8(*Email);
	const FTCHARToUTF8 PassUtf8(*Password);
	return SendJsonPayload(aethervale::FProtocolV5::MakeAuthLogin(
		std::string_view(EmailUtf8.Get(), EmailUtf8.Length()),
		std::string_view(PassUtf8.Get(), PassUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendAuthLogout()
{
	ClearInventoryActions();
	CancelCharacterEnterRetry();
	return SendJsonPayload(aethervale::FProtocolV5::MakeAuthLogout());
}

bool UAethervaleNetSubsystem::SendCharacterList()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeCharacterList());
}

bool UAethervaleNetSubsystem::SendCharacterCreate(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor)
{
	const FTCHARToUTF8 NameUtf8(*Name);
	const FTCHARToUTF8 ClassUtf8(*ClassId);
	return SendJsonPayload(aethervale::FProtocolV5::MakeCharacterCreate(
		std::string_view(NameUtf8.Get(), NameUtf8.Length()),
		std::string_view(ClassUtf8.Get(), ClassUtf8.Length()),
		static_cast<uint32_t>(FMath::Clamp(PrimaryColor, 0, 5)),
		static_cast<uint32_t>(FMath::Clamp(AccentColor, 0, 5))
	));
}

bool UAethervaleNetSubsystem::SendCharacterDelete(int64 CharacterId)
{
	if (EnterRetry.Character().has_value() && *EnterRetry.Character() == CharacterId)
	{
		CancelCharacterEnterRetry();
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeCharacterDelete(static_cast<uint64_t>(CharacterId)));
}

bool UAethervaleNetSubsystem::SendCharacterEnterWorld(int64 CharacterId)
{
	ClearInventoryActions();
	// A manual request replaces any previous attempt and starts a fresh retry budget.
	EnterRetry.Supersede();
	CancelCharacterEnterRetry();
	EnterRetry.Reset();
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeCharacterEnterWorld(static_cast<uint64_t>(CharacterId)));
	if (bSent)
	{
		EnterRetry.Begin(CharacterId);
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendReturnToCharacterSelect()
{
	ClearInventoryActions();
	CancelCharacterEnterRetry();
	return SendJsonPayload(aethervale::FProtocolV5::MakeReturnToCharacterSelect());
}

void UAethervaleNetSubsystem::MarkVendorRequestRetryable()
{
	VendorRequestTracker.MarkRetryableFailure();
}

bool UAethervaleNetSubsystem::SendMoveInput(uint32 Seq, int32 Forward, int32 Strafe, int32 Turn, double YawRad, bool bRun)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeMoveInput(Seq, Forward, Strafe, Turn, YawRad, bRun, CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendTargetSelect(TOptional<int64> TargetId)
{
	std::optional<uint64_t> TargetOpt;
	if (TargetId.IsSet() && TargetId.GetValue() > 0)
	{
		TargetOpt = static_cast<uint64_t>(TargetId.GetValue());
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeTargetSelect(TargetOpt, CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendAbilityUse(const FString& AbilityId, TOptional<int64> TargetId)
{
	const FTCHARToUTF8 AbilityUtf8(*AbilityId);
	std::optional<uint64_t> TargetOpt;
	if (TargetId.IsSet() && TargetId.GetValue() > 0)
	{
		TargetOpt = static_cast<uint64_t>(TargetId.GetValue());
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeAbilityUse(
		std::string_view(AbilityUtf8.Get(), AbilityUtf8.Length()),
		TargetOpt,
		CurrentZoneEpoch
	));
}

bool UAethervaleNetSubsystem::SendLootPickup(int64 LootId)
{
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Loot;
	Action.target_id = LootId;
	Action.payload = aethervale::FProtocolV5::MakeLootPickup(static_cast<uint64_t>(LootId), CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendItemEquip(int32 BagSlot)
{
	const int32 SafeSlot = FMath::Max(0, BagSlot);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Equip;
	Action.target_id = SafeSlot;
	Action.payload = aethervale::FProtocolV5::MakeItemEquip(static_cast<uint32_t>(SafeSlot), CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendItemUnequip(const FString& EquipSlot)
{
	const FTCHARToUTF8 SlotUtf8(*EquipSlot);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Unequip;
	Action.target.assign(SlotUtf8.Get(), static_cast<size_t>(SlotUtf8.Length()));
	Action.payload = aethervale::FProtocolV5::MakeItemUnequip(Action.target, CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendItemUse(int32 BagSlot)
{
	const int32 SafeSlot = FMath::Max(0, BagSlot);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Use;
	Action.target_id = SafeSlot;
	Action.payload = aethervale::FProtocolV5::MakeItemUse(static_cast<uint32_t>(SafeSlot), CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendItemDrop(int32 BagSlot)
{
	const int32 SafeSlot = FMath::Max(0, BagSlot);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Drop;
	Action.target_id = SafeSlot;
	Action.payload = aethervale::FProtocolV5::MakeItemDrop(static_cast<uint32_t>(SafeSlot), CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendQuestAccept(int64 NpcEntityId, const FString& QuestId)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeQuestAccept(
		static_cast<uint64_t>(FMath::Max<int64>(0, NpcEntityId)),
		TCHAR_TO_UTF8(*QuestId),
		CurrentZoneEpoch
	));
}

bool UAethervaleNetSubsystem::SendQuestAbandon(const FString& QuestId)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeQuestAbandon(TCHAR_TO_UTF8(*QuestId), CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendQuestTurnIn(int64 NpcEntityId, const FString& QuestId)
{
	const FTCHARToUTF8 QuestUtf8(*QuestId);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::QuestTurnIn;
	Action.target.assign(QuestUtf8.Get(), static_cast<size_t>(QuestUtf8.Length()));
	Action.payload = aethervale::FProtocolV5::MakeQuestTurnIn(
		static_cast<uint64_t>(FMath::Max<int64>(0, NpcEntityId)),
		Action.target,
		CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

bool UAethervaleNetSubsystem::SendVendorCatalogRequest(int64 NpcEntityId)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeVendorCatalogRequest(
		static_cast<uint64_t>(FMath::Max<int64>(0, NpcEntityId)),
		CurrentZoneEpoch
	));
}

bool UAethervaleNetSubsystem::SendVendorBuy(int64 NpcEntityId, const FString& ItemId, int32 Quantity)
{
	const uint64_t SafeNpcId = static_cast<uint64_t>(FMath::Max<int64>(0, NpcEntityId));
	const uint32_t SafeQty = static_cast<uint32_t>(FMath::Max(1, Quantity));
	const FTCHARToUTF8 ItemUtf8(*ItemId);
	const std::string ItemStr(ItemUtf8.Get(), static_cast<size_t>(ItemUtf8.Length()));
	return SendVendorRequest(aethervale::FVendorRequestKey{aethervale::EVendorActionKind::Buy, SafeNpcId, ItemStr, 0, SafeQty});
}

bool UAethervaleNetSubsystem::SendVendorSell(int64 NpcEntityId, int32 BagSlot, int32 Quantity)
{
	const uint64_t SafeNpcId = static_cast<uint64_t>(FMath::Max<int64>(0, NpcEntityId));
	const uint32_t SafeSlot = static_cast<uint32_t>(FMath::Max(0, BagSlot));
	const uint32_t SafeQty = static_cast<uint32_t>(FMath::Max(1, Quantity));
	return SendVendorRequest(aethervale::FVendorRequestKey{aethervale::EVendorActionKind::Sell, SafeNpcId, std::string(), SafeSlot, SafeQty});
}

bool UAethervaleNetSubsystem::ResendPendingVendorRequest()
{
	const std::optional<aethervale::FVendorRequestKey> Pending = VendorRequestTracker.MostRecentRequest();
	if (!Pending.has_value())
	{
		return false;
	}
	return SendVendorRequest(*Pending);
}

bool UAethervaleNetSubsystem::SendVendorRequest(const aethervale::FVendorRequestKey& Key)
{
	const std::string RequestId = VendorRequestTracker.AcquireRequestId(Key);
	LastVendorRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	// Only zone_epoch changes on a retry: the server deduplicates by the business payload.
	const std::string Payload = Key.kind == aethervale::EVendorActionKind::Buy
		? aethervale::FProtocolV5::MakeVendorBuy(Key.npc_entity_id, Key.item_id, Key.quantity, RequestId, CurrentZoneEpoch)
		: aethervale::FProtocolV5::MakeVendorSell(Key.npc_entity_id, Key.bag_slot, Key.quantity, RequestId, CurrentZoneEpoch);
	VendorRequestTracker.SetPayload(RequestId, Payload);
	const bool bSent = SendJsonPayload(Payload);
	if (!bSent)
	{
		VendorRequestTracker.MarkRetryableFailure();
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendPortalUse(const FString& PortalId)
{
	const FTCHARToUTF8 PortalUtf8(*PortalId);
	return SendJsonPayload(aethervale::FProtocolV5::MakePortalUse(
		std::string_view(PortalUtf8.Get(), PortalUtf8.Length()),
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendZoneTransferReady(uint64 TransferEpoch)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeZoneTransferReady(TransferEpoch));
}

bool UAethervaleNetSubsystem::SendWorldObjectInteract(int64 ObjectId)
{
	if (ObjectId <= 0)
	{
		return false;
	}
	std::string Payload = aethervale::FProtocolV5::MakeWorldObjectInteract(static_cast<uint64_t>(ObjectId), CurrentZoneEpoch);
	// Only harvest nodes are inventory actions. Doors and seats toggle and must never be replayed.
	if (HarvestNodeIds.Contains(ObjectId))
	{
		aethervale::FInventoryAction Action;
		Action.kind = aethervale::EInventoryActionKind::Harvest;
		Action.target_id = ObjectId;
		Action.payload = std::move(Payload);
		return SendInventoryAction(std::move(Action));
	}
	return SendJsonPayload(Payload);
}

bool UAethervaleNetSubsystem::SendEmoteSit()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeEmoteSit(CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendPartyInvite(const FString& TargetName)
{
	const FTCHARToUTF8 NameUtf8(*TargetName);
	return SendJsonPayload(aethervale::FProtocolV5::MakePartyInvite(
		std::string_view(NameUtf8.Get(), NameUtf8.Length())));
}

bool UAethervaleNetSubsystem::SendPartyInviteResponse(int64 InviteId, bool bAccept)
{
	if (InviteId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakePartyInviteResponse(static_cast<uint64_t>(InviteId), bAccept));
}

bool UAethervaleNetSubsystem::SendPartyLeave()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakePartyLeave());
}

bool UAethervaleNetSubsystem::SendPartyKick(int64 TargetCharacterId)
{
	if (TargetCharacterId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakePartyKick(static_cast<int64_t>(TargetCharacterId)));
}

bool UAethervaleNetSubsystem::SendWhisper(const FString& TargetName, const FString& Message)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	const FTCHARToUTF8 MsgUtf8(*Message);
	return SendJsonPayload(aethervale::FProtocolV5::MakeWhisperSend(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length()),
		std::string_view(MsgUtf8.Get(), MsgUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendFriendAdd(const FString& TargetName)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	return SendJsonPayload(aethervale::FProtocolV5::MakeFriendAdd(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendFriendRemove(const FString& TargetName)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	return SendJsonPayload(aethervale::FProtocolV5::MakeFriendRemove(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendFriendListRequest()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeFriendListRequest());
}

bool UAethervaleNetSubsystem::SendGuildCreate(const FString& Name)
{
	const FTCHARToUTF8 NameUtf8(*Name);
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildCreate(
		std::string_view(NameUtf8.Get(), NameUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendGuildInvite(const FString& TargetName)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildInvite(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendGuildInviteResponse(int64 GuildId, bool bAccept)
{
	if (GuildId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildInviteResponse(static_cast<int64_t>(GuildId), bAccept));
}

bool UAethervaleNetSubsystem::SendGuildLeave()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildLeave());
}

bool UAethervaleNetSubsystem::SendGuildKick(const FString& TargetName)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildKick(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendGuildPromote(const FString& TargetName, const FString& Rank)
{
	const FTCHARToUTF8 TargetUtf8(*TargetName);
	const FTCHARToUTF8 RankUtf8(*Rank);
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildPromote(
		std::string_view(TargetUtf8.Get(), TargetUtf8.Length()),
		std::string_view(RankUtf8.Get(), RankUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendGuildSetMotd(const FString& Motd)
{
	const FTCHARToUTF8 MotdUtf8(*Motd);
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildSetMotd(
		std::string_view(MotdUtf8.Get(), MotdUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendGuildDisband()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeGuildDisband());
}

bool UAethervaleNetSubsystem::SendCraftRequest(int64 StationObjectId, const FString& RecipeId)
{
	if (StationObjectId <= 0 || RecipeId.IsEmpty())
	{
		return false;
	}
	const FTCHARToUTF8 RecipeUtf8(*RecipeId);
	aethervale::FInventoryAction Action;
	Action.kind = aethervale::EInventoryActionKind::Craft;
	Action.target.assign(RecipeUtf8.Get(), static_cast<size_t>(RecipeUtf8.Length()));
	Action.payload = aethervale::FProtocolV5::MakeCraftRequest(
		static_cast<uint64_t>(StationObjectId),
		Action.target,
		CurrentZoneEpoch);
	return SendInventoryAction(std::move(Action));
}

namespace
{
	std::vector<aethervale::FEconomyItemEntry> ToCoreEconomyItems(const TArray<FAethervaleEconomyItemEntry>& Items)
	{
		std::vector<aethervale::FEconomyItemEntry> Out;
		Out.reserve(static_cast<size_t>(Items.Num()));
		for (const FAethervaleEconomyItemEntry& Entry : Items)
		{
			const FTCHARToUTF8 IdUtf8(*Entry.ItemId);
			aethervale::FEconomyItemEntry CoreItem;
			CoreItem.item_id = std::string(IdUtf8.Get(), static_cast<size_t>(IdUtf8.Length()));
			CoreItem.quantity = static_cast<uint32_t>(FMath::Max(1, Entry.Quantity));
			Out.push_back(std::move(CoreItem));
		}
		return Out;
	}

	TArray<FAethervaleEconomyItemEntry> ParseEconomyItemsArray(const TSharedPtr<FJsonObject>& Obj, const TCHAR* FieldName)
	{
		TArray<FAethervaleEconomyItemEntry> Out;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!Obj.IsValid() || !Obj->TryGetArrayField(FieldName, Arr) || !Arr)
		{
			return Out;
		}
		for (const TSharedPtr<FJsonValue>& Val : *Arr)
		{
			const TSharedPtr<FJsonObject> ItemObj = Val.IsValid() ? Val->AsObject() : nullptr;
			if (!ItemObj.IsValid())
			{
				continue;
			}
			FAethervaleEconomyItemEntry Entry;
			ItemObj->TryGetStringField(TEXT("item_id"), Entry.ItemId);
			double QtyNum = 1.0;
			ItemObj->TryGetNumberField(TEXT("quantity"), QtyNum);
			Entry.Quantity = static_cast<int32>(FMath::Clamp(QtyNum, 1.0, 200.0));
			Out.Add(MoveTemp(Entry));
		}
		return Out;
	}
}

bool UAethervaleNetSubsystem::SendTradeRequest(int64 TargetEntityId)
{
	if (TargetEntityId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeTradeRequest(
		static_cast<uint64_t>(TargetEntityId),
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendTradeRespond(int64 TradeId, bool bAccept)
{
	if (TradeId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeTradeRespond(
		static_cast<uint64_t>(TradeId),
		bAccept,
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendTradeSetOffer(int64 TradeId, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold)
{
	if (TradeId <= 0)
	{
		return false;
	}
	const std::vector<aethervale::FEconomyItemEntry> CoreItems = ToCoreEconomyItems(Items);
	const uint32_t SafeGold = static_cast<uint32_t>(FMath::Clamp(Gold, 0, 9999999));
	return SendJsonPayload(aethervale::FProtocolV5::MakeTradeSetOffer(
		static_cast<uint64_t>(TradeId),
		CoreItems,
		SafeGold,
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendTradeConfirm(int64 TradeId, int64 Revision)
{
	if (TradeId <= 0 || Revision < 0)
	{
		return false;
	}
	const std::string ActionKey = "trade_confirm:" + std::to_string(TradeId) + ":" + std::to_string(Revision);
	const std::string RequestId = EconomyRequestTracker.AcquireRequestId(ActionKey);
	LastEconomyRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeTradeConfirm(
		static_cast<uint64_t>(TradeId),
		static_cast<uint64_t>(Revision),
		RequestId,
		CurrentZoneEpoch));
	if (!bSent)
	{
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendTradeCancel(int64 TradeId)
{
	if (TradeId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeTradeCancel(
		static_cast<uint64_t>(TradeId),
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendMailList(int32 Page)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeMailList(
		static_cast<uint32_t>(FMath::Max(0, Page)),
		CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendMailRead(int64 MailId)
{
	if (MailId <= 0)
	{
		return false;
	}
	return SendJsonPayload(aethervale::FProtocolV5::MakeMailRead(MailId, CurrentZoneEpoch));
}

bool UAethervaleNetSubsystem::SendMailSend(
	const FString& RecipientName,
	const FString& Subject,
	const FString& Body,
	const TArray<FAethervaleEconomyItemEntry>& Items,
	int32 Gold)
{
	const FTCHARToUTF8 RecipientUtf8(*RecipientName);
	const FTCHARToUTF8 SubjectUtf8(*Subject);
	const FTCHARToUTF8 BodyUtf8(*Body);
	const std::vector<aethervale::FEconomyItemEntry> CoreItems = ToCoreEconomyItems(Items);
	const uint32_t SafeGold = static_cast<uint32_t>(FMath::Clamp(Gold, 0, 9999999));

	std::string ActionKey = "mail_send:";
	ActionKey.append(RecipientUtf8.Get(), static_cast<size_t>(RecipientUtf8.Length()));
	ActionKey.push_back('|');
	ActionKey.append(SubjectUtf8.Get(), static_cast<size_t>(SubjectUtf8.Length()));
	ActionKey.push_back('|');
	ActionKey.append(BodyUtf8.Get(), static_cast<size_t>(BodyUtf8.Length()));
	ActionKey.push_back('|');
	ActionKey += std::to_string(SafeGold);
	for (const aethervale::FEconomyItemEntry& Item : CoreItems)
	{
		ActionKey.push_back('|');
		ActionKey += Item.item_id;
		ActionKey.push_back(':');
		ActionKey += std::to_string(Item.quantity);
	}

	const std::string RequestId = EconomyRequestTracker.AcquireRequestId(ActionKey);
	LastEconomyRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeMailSend(
		std::string_view(RecipientUtf8.Get(), static_cast<size_t>(RecipientUtf8.Length())),
		std::string_view(SubjectUtf8.Get(), static_cast<size_t>(SubjectUtf8.Length())),
		std::string_view(BodyUtf8.Get(), static_cast<size_t>(BodyUtf8.Length())),
		CoreItems,
		SafeGold,
		RequestId,
		CurrentZoneEpoch));
	if (!bSent)
	{
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendMailClaim(int64 MailId)
{
	if (MailId <= 0)
	{
		return false;
	}
	const std::string ActionKey = "mail_claim:" + std::to_string(MailId);
	const std::string RequestId = EconomyRequestTracker.AcquireRequestId(ActionKey);
	LastEconomyRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeMailClaim(MailId, RequestId, CurrentZoneEpoch));
	if (!bSent)
	{
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendMailReturn(int64 MailId)
{
	if (MailId <= 0)
	{
		return false;
	}
	const std::string ActionKey = "mail_return:" + std::to_string(MailId);
	const std::string RequestId = EconomyRequestTracker.AcquireRequestId(ActionKey);
	LastEconomyRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeMailReturn(MailId, RequestId, CurrentZoneEpoch));
	if (!bSent)
	{
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendMailDelete(int64 MailId)
{
	if (MailId <= 0)
	{
		return false;
	}
	const std::string ActionKey = "mail_delete:" + std::to_string(MailId);
	const std::string RequestId = EconomyRequestTracker.AcquireRequestId(ActionKey);
	LastEconomyRequestId = UTF8_TO_TCHAR(RequestId.c_str());
	const bool bSent = SendJsonPayload(aethervale::FProtocolV5::MakeMailDelete(MailId, RequestId, CurrentZoneEpoch));
	if (!bSent)
	{
		EconomyRequestTracker.MarkRetryableFailure();
	}
	return bSent;
}

bool UAethervaleNetSubsystem::SendMailBlock(const FString& CharacterName)
{
	const FString Trimmed = CharacterName.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		return false;
	}
	const FTCHARToUTF8 NameUtf8(*Trimmed);
	return SendJsonPayload(aethervale::FProtocolV5::MakeMailBlock(
		std::string_view(NameUtf8.Get(), static_cast<size_t>(NameUtf8.Length()))));
}

bool UAethervaleNetSubsystem::SendMailUnblock(const FString& CharacterName)
{
	const FString Trimmed = CharacterName.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		return false;
	}
	const FTCHARToUTF8 NameUtf8(*Trimmed);
	return SendJsonPayload(aethervale::FProtocolV5::MakeMailUnblock(
		std::string_view(NameUtf8.Get(), static_cast<size_t>(NameUtf8.Length()))));
}

bool UAethervaleNetSubsystem::SendChatSend(const FString& Text, const FString& Channel)
{
	const FTCHARToUTF8 TextUtf8(*Text);
	const FTCHARToUTF8 ChanUtf8(*Channel);
	return SendJsonPayload(aethervale::FProtocolV5::MakeChatSend(
		std::string_view(TextUtf8.Get(), TextUtf8.Length()),
		std::string_view(ChanUtf8.Get(), ChanUtf8.Length()),
		CurrentZoneEpoch
	));
}

bool UAethervaleNetSubsystem::SendPing()
{
	++PingNonce;
	const uint64 NowMs = static_cast<uint64>(FPlatformTime::Seconds() * 1000.0);
	return SendJsonPayload(aethervale::FProtocolV5::MakePing(PingNonce, NowMs));
}

FAethervaleEntityState UAethervaleNetSubsystem::ParseEntityJson(const TSharedPtr<FJsonObject>& Obj)
{
	FAethervaleEntityState State;
	if (!Obj.IsValid())
	{
		return State;
	}

	double NumVal = 0.0;
	if (Obj->TryGetNumberField(TEXT("entity_id"), NumVal))
	{
		State.EntityId = static_cast<int64>(NumVal);
	}
	Obj->TryGetStringField(TEXT("name"), State.Name);
	Obj->TryGetStringField(TEXT("kind"), State.EntityKind);
	Obj->TryGetStringField(TEXT("archetype"), State.Archetype);
	Obj->TryGetStringField(TEXT("class_id"), State.ClassId);
	if (Obj->TryGetNumberField(TEXT("zone_id"), NumVal))
	{
		State.ZoneId = static_cast<int32>(NumVal);
	}

	const TSharedPtr<FJsonObject>* AppearanceObj = nullptr;
	if (Obj->TryGetObjectField(TEXT("appearance"), AppearanceObj) && AppearanceObj && AppearanceObj->IsValid())
	{
		if ((*AppearanceObj)->TryGetNumberField(TEXT("primary_color"), NumVal))
		{
			State.PrimaryColor = static_cast<int32>(NumVal);
		}
		if ((*AppearanceObj)->TryGetNumberField(TEXT("accent_color"), NumVal))
		{
			State.AccentColor = static_cast<int32>(NumVal);
		}
	}

	const TSharedPtr<FJsonObject>* PosObj = nullptr;
	if (Obj->TryGetObjectField(TEXT("position"), PosObj) && PosObj && PosObj->IsValid())
	{
		double X = 0.0, Y = 0.0, Z = 0.0;
		(*PosObj)->TryGetNumberField(TEXT("x"), X);
		(*PosObj)->TryGetNumberField(TEXT("y"), Y);
		(*PosObj)->TryGetNumberField(TEXT("z"), Z);
		State.WirePosition = FVector(X, Y, Z);
	}

	if (Obj->TryGetNumberField(TEXT("yaw"), NumVal))
	{
		State.WireYawRad = NumVal;
	}
	if (Obj->TryGetNumberField(TEXT("hp"), NumVal))
	{
		State.Hp = static_cast<int32>(NumVal);
	}
	if (Obj->TryGetNumberField(TEXT("max_hp"), NumVal))
	{
		State.MaxHp = static_cast<int32>(NumVal);
	}
	Obj->TryGetStringField(TEXT("resource_type"), State.ResourceType);
	if (Obj->TryGetNumberField(TEXT("resource"), NumVal))
	{
		State.Resource = static_cast<int32>(NumVal);
	}
	if (Obj->TryGetNumberField(TEXT("max_resource"), NumVal))
	{
		State.MaxResource = static_cast<int32>(NumVal);
	}
	if (Obj->TryGetNumberField(TEXT("level"), NumVal))
	{
		State.Level = static_cast<int32>(NumVal);
	}
	if (Obj->TryGetNumberField(TEXT("xp"), NumVal))
	{
		State.Xp = static_cast<int32>(NumVal);
	}
	if (Obj->TryGetNumberField(TEXT("xp_to_next"), NumVal))
	{
		State.XpToNext = static_cast<int32>(NumVal);
	}
	Obj->TryGetStringField(TEXT("state"), State.State);
	Obj->TryGetStringField(TEXT("posture"), State.Posture);
	if (State.Posture.IsEmpty())
	{
		State.Posture = TEXT("standing");
	}
	Obj->TryGetStringField(TEXT("guild_name"), State.GuildName);

	// v0.6.1 additive: optional equipment on player Spawn. Missing/null => unknown (class default).
	const TSharedPtr<FJsonObject>* SpawnEquipObj = nullptr;
	if (Obj->TryGetObjectField(TEXT("equipment"), SpawnEquipObj) && SpawnEquipObj && SpawnEquipObj->IsValid())
	{
		State.bHasEquipment = true;
		(*SpawnEquipObj)->TryGetStringField(TEXT("weapon"), State.Equipment.Weapon);
		(*SpawnEquipObj)->TryGetStringField(TEXT("head"), State.Equipment.Head);
		(*SpawnEquipObj)->TryGetStringField(TEXT("chest"), State.Equipment.Chest);
		(*SpawnEquipObj)->TryGetStringField(TEXT("trinket"), State.Equipment.Trinket);
	}

	if (Obj->TryGetNumberField(TEXT("target_id"), NumVal))
	{
		State.TargetId = static_cast<int64>(NumVal);
	}
	const TArray<TSharedPtr<FJsonValue>>* EffectsArr = nullptr;
	if (Obj->TryGetArrayField(TEXT("effects"), EffectsArr) && EffectsArr)
	{
		for (const TSharedPtr<FJsonValue>& Val : *EffectsArr)
		{
			const TSharedPtr<FJsonObject> EffObj = Val.IsValid() ? Val->AsObject() : nullptr;
			if (!EffObj.IsValid())
			{
				continue;
			}
			FAethervaleStatusEffect Eff;
			EffObj->TryGetStringField(TEXT("id"), Eff.EffectId);
			if (EffObj->TryGetNumberField(TEXT("remaining_ms"), NumVal))
			{
				Eff.RemainingMs = static_cast<int64>(NumVal);
			}
			State.Effects.Add(Eff);
		}
	}

	return State;
}

FAethervaleWorldObjectEntry UAethervaleNetSubsystem::ParseWorldObjectJson(const TSharedPtr<FJsonObject>& Obj)
{
	FAethervaleWorldObjectEntry Entry;
	if (!Obj.IsValid())
	{
		return Entry;
	}
	double Num = 0.0;
	if (Obj->TryGetNumberField(TEXT("object_id"), Num)) { Entry.ObjectId = static_cast<int64>(Num); }
	Obj->TryGetStringField(TEXT("kind"), Entry.Kind);
	Obj->TryGetStringField(TEXT("template_id"), Entry.TemplateId);
	Obj->TryGetStringField(TEXT("name"), Entry.Name);
	const TSharedPtr<FJsonObject>* PosObj = nullptr;
	if (Obj->TryGetObjectField(TEXT("position"), PosObj) && PosObj && PosObj->IsValid())
	{
		double X = 0.0, Y = 0.0, Z = 0.0;
		(*PosObj)->TryGetNumberField(TEXT("x"), X);
		(*PosObj)->TryGetNumberField(TEXT("y"), Y);
		(*PosObj)->TryGetNumberField(TEXT("z"), Z);
		Entry.WirePosition = FVector(X, Y, Z);
	}
	if (Obj->TryGetNumberField(TEXT("yaw"), Num)) { Entry.WireYawRad = Num; }
	Obj->TryGetStringField(TEXT("state"), Entry.State);
	if (Obj->TryGetNumberField(TEXT("occupied_by"), Num)) { Entry.OccupiedBy = static_cast<int64>(Num); }
	Obj->TryGetStringField(TEXT("station_kind"), Entry.StationKind);
	return Entry;
}

TArray<FAethervaleCharacterSummary> UAethervaleNetSubsystem::ParseCharacterListJson(const TSharedPtr<FJsonObject>& Obj)
{
	TArray<FAethervaleCharacterSummary> List;
	if (!Obj.IsValid())
	{
		return List;
	}

	const TArray<TSharedPtr<FJsonValue>>* Chars = nullptr;
	if (Obj->TryGetArrayField(TEXT("characters"), Chars) && Chars)
	{
		for (const TSharedPtr<FJsonValue>& Val : *Chars)
		{
			const TSharedPtr<FJsonObject> CharObj = Val.IsValid() ? Val->AsObject() : nullptr;
			if (!CharObj.IsValid())
			{
				continue;
			}
			FAethervaleCharacterSummary Summary;
			double Num = 0.0;
			if (CharObj->TryGetNumberField(TEXT("character_id"), Num))
			{
				Summary.CharacterId = static_cast<int64>(Num);
			}
			CharObj->TryGetStringField(TEXT("name"), Summary.Name);
			CharObj->TryGetStringField(TEXT("class_id"), Summary.ClassId);
			if (CharObj->TryGetNumberField(TEXT("level"), Num))
			{
				Summary.Level = static_cast<int32>(Num);
			}
			if (CharObj->TryGetNumberField(TEXT("zone_id"), Num))
			{
				Summary.ZoneId = static_cast<int32>(Num);
			}
			const TSharedPtr<FJsonObject>* AppearanceObj = nullptr;
			if (CharObj->TryGetObjectField(TEXT("appearance"), AppearanceObj) && AppearanceObj && AppearanceObj->IsValid())
			{
				if ((*AppearanceObj)->TryGetNumberField(TEXT("primary_color"), Num))
				{
					Summary.PrimaryColor = static_cast<int32>(Num);
				}
				if ((*AppearanceObj)->TryGetNumberField(TEXT("accent_color"), Num))
				{
					Summary.AccentColor = static_cast<int32>(Num);
				}
			}
			List.Add(Summary);
		}
	}
	return List;
}

bool UAethervaleNetSubsystem::ProcessServerPayload(const FString& JsonPayload)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonPayload);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}

	FString MsgType;
	if (!Root->TryGetStringField(TEXT("type"), MsgType))
	{
		return false;
	}

	// A failed CraftResult precedes its Error. Show it now if the next message is not that Error.
	if (DeferredCraftFailure.IsSet() && MsgType != TEXT("Error"))
	{
		const FAethervaleCraftResult Deferred = DeferredCraftFailure.GetValue();
		DeferredCraftFailure.Reset();
		OnCraftResult.Broadcast(Deferred);
	}
	if (MsgType == TEXT("HelloReject") || MsgType == TEXT("AuthReject") || MsgType == TEXT("AuthOk")
		|| MsgType == TEXT("AuthLoggedOut") || MsgType == TEXT("ReturnedToCharacterSelect"))
	{
		ClearInventoryActions();
		HarvestNodeIds.Reset();
		bHasInventory = false;
	}

	if (MsgType == TEXT("HelloReject") || MsgType == TEXT("AuthReject") || MsgType == TEXT("AuthOk")
		|| MsgType == TEXT("AuthLoggedOut") || MsgType == TEXT("ReturnedToCharacterSelect"))
	{
		CancelCharacterEnterRetry();
	}
	if (MsgType == TEXT("AuthOk") || MsgType == TEXT("AuthLoggedOut") || MsgType == TEXT("ReturnedToCharacterSelect"))
	{
		CurrentZoneEpoch = 0;
		LocalEntityId = 0;
		// Auth and character select do not resolve vendor requests; only a different
		// character entering the world, EconomyResult, or a final error does.
		VendorRequestTracker.MarkRetryableFailure();
	}

	// Protocol v12 (ADR-0023 §8.4): classify & filter incoming messages by zone_epoch.
	{
		std::optional<uint64_t> MsgEpoch;
		const TSharedPtr<FJsonValue> EpochVal = Root->TryGetField(TEXT("zone_epoch"));
		if (EpochVal.IsValid() && EpochVal->Type != EJson::Null)
		{
			double EpochNum = 0.0;
			if (EpochVal->Type == EJson::Number && EpochVal->TryGetNumber(EpochNum)
				&& FMath::IsFinite(EpochNum) && EpochNum >= 0.0 && FMath::FloorToDouble(EpochNum) == EpochNum)
			{
				MsgEpoch = static_cast<uint64_t>(EpochNum);
			}
			else
			{
				++ProtocolWarningCount;
				UE_LOG(LogTemp, Warning, TEXT("AethervaleNet: Protocol warning — dropped %s with invalid zone_epoch"), *MsgType);
				return true;
			}
		}

		aethervale::FServerEpochContext EpochCtx;
		EpochCtx.local_entity_id = LocalEntityId;
		FString ChatChanForEpoch;
		if (MsgType == TEXT("EquipmentUpdate"))
		{
			double EntNum = 0.0;
			if (Root->TryGetNumberField(TEXT("entity_id"), EntNum))
			{
				EpochCtx.entity_id = static_cast<int64_t>(EntNum);
			}
		}
		else if (MsgType == TEXT("ChatBroadcast"))
		{
			Root->TryGetStringField(TEXT("channel"), ChatChanForEpoch);
		}
		const FTCHARToUTF8 ChatChanUtf8(*ChatChanForEpoch);
		if (!ChatChanForEpoch.IsEmpty())
		{
			EpochCtx.chat_channel = std::string_view(ChatChanUtf8.Get(), static_cast<size_t>(ChatChanUtf8.Length()));
		}
		const FTCHARToUTF8 MsgTypeUtf8(*MsgType);
		const aethervale::EEpochFilterAction FilterAction = aethervale::FProtocolV5::EvaluateServerMessageEpoch(
			std::string_view(MsgTypeUtf8.Get(), static_cast<size_t>(MsgTypeUtf8.Length())),
			MsgEpoch,
			CurrentZoneEpoch,
			EpochCtx
		);
		if (FilterAction == aethervale::EEpochFilterAction::DropStale)
		{
			++StaleEpochDropCount;
			if (DeferredCraftFailure.IsSet())
			{
				const FAethervaleCraftResult Deferred = DeferredCraftFailure.GetValue();
				DeferredCraftFailure.Reset();
				OnCraftResult.Broadcast(Deferred);
			}
			return true;
		}
		if (FilterAction == aethervale::EEpochFilterAction::RejectMissingEpoch)
		{
			++ProtocolWarningCount;
			if (DeferredCraftFailure.IsSet())
			{
				const FAethervaleCraftResult Deferred = DeferredCraftFailure.GetValue();
				DeferredCraftFailure.Reset();
				OnCraftResult.Broadcast(Deferred);
			}
			UE_LOG(LogTemp, Warning, TEXT("AethervaleNet: Protocol warning — dropped %s missing required zone_epoch (current epoch %llu)"),
				*MsgType, CurrentZoneEpoch);
			return true;
		}
	}

	{
		const FTCHARToUTF8 ResponseTypeUtf8(*MsgType);
		bool bCraftSuccess = false;
		FString CraftResponseId;
		if (MsgType == TEXT("CraftResult"))
		{
			Root->TryGetBoolField(TEXT("success"), bCraftSuccess);
			Root->TryGetStringField(TEXT("request_id"), CraftResponseId);
		}
		const FTCHARToUTF8 CraftResponseIdUtf8(*CraftResponseId);
		InventoryActionTracker.OnServerResponse(
			std::string_view(ResponseTypeUtf8.Get(), static_cast<size_t>(ResponseTypeUtf8.Length())),
			bCraftSuccess,
			std::string_view(CraftResponseIdUtf8.Get(), static_cast<size_t>(CraftResponseIdUtf8.Length())));
	}

	if (MsgType == TEXT("HelloAck"))
	{
		double ProtoVer = 0.0;
		double TickRate = 0.0;
		Root->TryGetNumberField(TEXT("protocol_version"), ProtoVer);
		Root->TryGetNumberField(TEXT("server_tick_rate"), TickRate);
		const FString ServerInfo = FString::Printf(TEXT("%dHz"), static_cast<int32>(TickRate));
		OnWelcome.Broadcast(static_cast<int32>(ProtoVer), ServerInfo);
		return true;
	}

	if (MsgType == TEXT("HelloReject"))
	{
		FString Reason;
		double SupportedVer = 0.0;
		Root->TryGetStringField(TEXT("reason"), Reason);
		Root->TryGetNumberField(TEXT("supported_version"), SupportedVer);
		OnAuthError.Broadcast(FString::Printf(TEXT("Hello rejected: %s (supported v%d)"), *Reason, static_cast<int32>(SupportedVer)));
		return true;
	}

	if (MsgType == TEXT("AuthOk"))
	{
		double AccountId = 0.0;
		FString Email;
		Root->TryGetNumberField(TEXT("account_id"), AccountId);
		Root->TryGetStringField(TEXT("email"), Email);
		OnAuthOk.Broadcast(static_cast<int64>(AccountId), Email);
		OnCharacterList.Broadcast(ParseCharacterListJson(Root));
		return true;
	}

	if (MsgType == TEXT("AuthReject"))
	{
		FString Reason;
		Root->TryGetStringField(TEXT("reason"), Reason);
		OnAuthError.Broadcast(Reason);
		return true;
	}

	if (MsgType == TEXT("CharacterListOk") || MsgType == TEXT("ReturnedToCharacterSelect"))
	{
		OnCharacterList.Broadcast(ParseCharacterListJson(Root));
		return true;
	}

	if (MsgType == TEXT("CharacterCreated") || MsgType == TEXT("CharacterDeleted"))
	{
		if (IsConnected())
		{
			SendCharacterList();
		}
		return true;
	}

	if (MsgType == TEXT("CharacterActionReject"))
	{
		FString Action;
		FString Reason;
		Root->TryGetStringField(TEXT("action"), Action);
		Root->TryGetStringField(TEXT("reason"), Reason);
		std::optional<double> RetryAfterMs;
		double RetryAfterNum = 0.0;
		if (Root->TryGetNumberField(TEXT("retry_after_ms"), RetryAfterNum))
		{
			RetryAfterMs = RetryAfterNum;
		}
		const FTCHARToUTF8 ActionUtf8(*Action);
		const FTCHARToUTF8 ReasonUtf8(*Reason);
		const aethervale::ECharacterRejectDecision Decision = EnterRetry.OnReject(
			std::string_view(ActionUtf8.Get(), static_cast<size_t>(ActionUtf8.Length())),
			std::string_view(ReasonUtf8.Get(), static_cast<size_t>(ReasonUtf8.Length())),
			RetryAfterMs,
			IsConnectionAliveForEnterRetry());
		switch (Decision)
		{
		case aethervale::ECharacterRejectDecision::Retry:
			++EnterRetryScheduleSeq;
			OnEnterWorldStatus.Broadcast(UTF8_TO_TCHAR("Finishing your last save\u2026"));
			return true;
		case aethervale::ECharacterRejectDecision::Exhausted:
			OnServerError.Broadcast(TEXT("Your character is still saving. Please try again in a moment."));
			return true;
		case aethervale::ECharacterRejectDecision::JoinFailed:
			OnServerError.Broadcast(TEXT("Couldn't enter the world. Please try again."));
			return true;
		case aethervale::ECharacterRejectDecision::LoadFailed:
			// Primary detection of a failed load is the enter_world reason "character_load_failed".
			OnServerError.Broadcast(TEXT("Couldn't load your character. Please try again."));
			return true;
		case aethervale::ECharacterRejectDecision::Ignored:
			return true;
		case aethervale::ECharacterRejectDecision::Other:
			break;
		}
		if (Action == TEXT("delete") && Reason == TEXT("character_has_economy"))
		{
			OnServerError.Broadcast(TEXT("This character has active auctions or mail with items or gold. Clear them before deleting."));
			return true;
		}
		OnServerError.Broadcast(FString::Printf(TEXT("%s rejected: %s"), *Action, *Reason));
		return true;
	}

	if (MsgType == TEXT("LoginOk"))
	{
		ClearInventoryActions();
		HarvestNodeIds.Reset();
		bHasInventory = false;
		CancelCharacterEnterRetry();
		EnterRetry.OnLoginOk();
		double EpochNum = 0.0;
		if (Root->TryGetNumberField(TEXT("transfer_epoch"), EpochNum) && FMath::IsFinite(EpochNum) && EpochNum >= 0.0)
		{
			CurrentZoneEpoch = static_cast<uint64>(EpochNum);
		}
		else
		{
			CurrentZoneEpoch = 0;
		}
		double CharacterIdNum = 0.0;
		Root->TryGetNumberField(TEXT("character_id"), CharacterIdNum);
		VendorRequestTracker.OnEnterWorld(static_cast<int64_t>(CharacterIdNum));
		EconomyRequestTracker.OnEnterWorld(static_cast<int64_t>(CharacterIdNum));
		const FAethervaleEntityState SelfState = ParseEntityJson(Root);
		LocalEntityId = SelfState.EntityId;
		OnEnterWorldOk.Broadcast(SelfState.EntityId, SelfState);
		return true;
	}

	if (MsgType == TEXT("WorldSnapshot"))
	{
		FAethervaleWorldSnapshotData Snap;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("server_tick"), Num))
		{
			Snap.ServerTick = static_cast<int64>(Num);
		}
		if (Root->TryGetNumberField(TEXT("last_processed_seq"), Num))
		{
			Snap.AckSeq = static_cast<int32>(Num);
		}
		const TArray<TSharedPtr<FJsonValue>>* Entities = nullptr;
		if (Root->TryGetArrayField(TEXT("entities"), Entities) && Entities)
		{
			for (const TSharedPtr<FJsonValue>& Val : *Entities)
			{
				const TSharedPtr<FJsonObject> Obj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (Obj.IsValid())
				{
					Snap.Entities.Add(ParseEntityJson(Obj));
				}
			}
		}
		OnWorldSnapshot.Broadcast(Snap);
		return true;
	}

	if (MsgType == TEXT("Spawn"))
	{
		const FAethervaleEntityState State = ParseEntityJson(Root);
		OnEntitySpawn.Broadcast(State);
		return true;
	}

	if (MsgType == TEXT("EquipmentUpdate"))
	{
		// v0.6.1 additive: another player's equipment changed.
		FAethervaleEquipmentUpdateData Update;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("entity_id"), Num)) { Update.EntityId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("server_tick"), Num)) { Update.ServerTick = static_cast<int64>(Num); }
		const TSharedPtr<FJsonObject>* EquipObj = nullptr;
		if (Root->TryGetObjectField(TEXT("equipment"), EquipObj) && EquipObj && EquipObj->IsValid())
		{
			(*EquipObj)->TryGetStringField(TEXT("weapon"), Update.Equipment.Weapon);
			(*EquipObj)->TryGetStringField(TEXT("head"), Update.Equipment.Head);
			(*EquipObj)->TryGetStringField(TEXT("chest"), Update.Equipment.Chest);
			(*EquipObj)->TryGetStringField(TEXT("trinket"), Update.Equipment.Trinket);
		}
		OnEquipmentUpdate.Broadcast(Update);
		return true;
	}

	if (MsgType == TEXT("Despawn"))
	{
		double EntityId = 0.0;
		if (Root->TryGetNumberField(TEXT("entity_id"), EntityId))
		{
			OnEntityDespawn.Broadcast(static_cast<int64>(EntityId));
		}
		return true;
	}

	if (MsgType == TEXT("AbilityCooldown"))
	{
		FAethervaleAbilityCooldownData Cd;
		double Num = 0.0;
		Root->TryGetStringField(TEXT("ability_id"), Cd.AbilityId);
		if (Root->TryGetNumberField(TEXT("cooldown_ms"), Num)) { Cd.CooldownMs = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("ready_at_tick"), Num)) { Cd.ReadyAtTick = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("gcd_ms"), Num)) { Cd.GcdMs = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("gcd_ready_at_tick"), Num)) { Cd.GcdReadyAtTick = static_cast<int64>(Num); }
		OnAbilityCooldown.Broadcast(Cd);
		return true;
	}

	if (MsgType == TEXT("CombatEvent"))
	{
		FAethervaleCombatEventData Ev;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("server_tick"), Num)) { Ev.ServerTick = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("source_id"), Num)) { Ev.SourceId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("target_id"), Num)) { Ev.TargetId = static_cast<int64>(Num); }
		Root->TryGetStringField(TEXT("ability_id"), Ev.AbilityId);
		Root->TryGetStringField(TEXT("kind"), Ev.Kind);
		if (Root->TryGetNumberField(TEXT("amount"), Num)) { Ev.Amount = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("target_hp"), Num)) { Ev.TargetHp = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("target_max_hp"), Num)) { Ev.TargetMaxHp = static_cast<int32>(Num); }
		OnCombatEvent.Broadcast(Ev);
		return true;
	}

	if (MsgType == TEXT("ProgressionUpdate"))
	{
		FAethervaleProgressionData Prog;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("entity_id"), Num)) { Prog.EntityId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("level"), Num)) { Prog.Level = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("xp"), Num)) { Prog.Xp = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("xp_to_next"), Num)) { Prog.XpToNext = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("max_hp"), Num)) { Prog.MaxHp = static_cast<int32>(Num); }
		Root->TryGetBoolField(TEXT("leveled_up"), Prog.bLeveledUp);
		OnProgressionUpdate.Broadcast(Prog);
		return true;
	}

	if (MsgType == TEXT("InventorySync"))
	{
		FAethervaleInventoryData Inv;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("gold"), Num)) { Inv.Gold = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("bag_capacity"), Num)) { Inv.BagCapacity = static_cast<int32>(Num); }

		const TArray<TSharedPtr<FJsonValue>>* BagArr = nullptr;
		if (Root->TryGetArrayField(TEXT("bag"), BagArr) && BagArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *BagArr)
			{
				const TSharedPtr<FJsonObject> SlotObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!SlotObj.IsValid())
				{
					continue;
				}
				FAethervaleBagSlot Slot;
				if (SlotObj->TryGetNumberField(TEXT("slot"), Num)) { Slot.Slot = static_cast<int32>(Num); }
				SlotObj->TryGetStringField(TEXT("item_id"), Slot.ItemId);
				if (SlotObj->TryGetNumberField(TEXT("quantity"), Num)) { Slot.Quantity = static_cast<int32>(Num); }
				Inv.Bag.Add(Slot);
			}
		}

		const TSharedPtr<FJsonObject>* EquipObj = nullptr;
		if (Root->TryGetObjectField(TEXT("equipment"), EquipObj) && EquipObj && EquipObj->IsValid())
		{
			(*EquipObj)->TryGetStringField(TEXT("weapon"), Inv.Equipment.Weapon);
			(*EquipObj)->TryGetStringField(TEXT("head"), Inv.Equipment.Head);
			(*EquipObj)->TryGetStringField(TEXT("chest"), Inv.Equipment.Chest);
			(*EquipObj)->TryGetStringField(TEXT("trinket"), Inv.Equipment.Trinket);
		}

		const TSharedPtr<FJsonObject>* StatsObj = nullptr;
		if (Root->TryGetObjectField(TEXT("stats"), StatsObj) && StatsObj && StatsObj->IsValid())
		{
			if ((*StatsObj)->TryGetNumberField(TEXT("max_hp"), Num)) { Inv.Stats.MaxHp = static_cast<int32>(Num); }
			if ((*StatsObj)->TryGetNumberField(TEXT("bonus_hp"), Num)) { Inv.Stats.BonusHp = static_cast<int32>(Num); }
			if ((*StatsObj)->TryGetNumberField(TEXT("bonus_power"), Num)) { Inv.Stats.BonusPower = static_cast<int32>(Num); }
			if ((*StatsObj)->TryGetNumberField(TEXT("bonus_armor"), Num)) { Inv.Stats.BonusArmor = static_cast<int32>(Num); }
		}

		LastInventory = Inv;
		bHasInventory = true;
		OnInventorySync.Broadcast(Inv);
		return true;
	}

	if (MsgType == TEXT("LootSpawn"))
	{
		FAethervaleLootDropData Drop;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("loot_id"), Num)) { Drop.LootId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("owner_entity_id"), Num)) { Drop.OwnerEntityId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("gold"), Num)) { Drop.Gold = static_cast<int32>(Num); }

		const TSharedPtr<FJsonObject>* PosObj = nullptr;
		if (Root->TryGetObjectField(TEXT("position"), PosObj) && PosObj && PosObj->IsValid())
		{
			double X = 0.0, Y = 0.0, Z = 0.0;
			(*PosObj)->TryGetNumberField(TEXT("x"), X);
			(*PosObj)->TryGetNumberField(TEXT("y"), Y);
			(*PosObj)->TryGetNumberField(TEXT("z"), Z);
			Drop.WirePosition = FVector(X, Y, Z);
		}

		const TArray<TSharedPtr<FJsonValue>>* ItemsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("items"), ItemsArr) && ItemsArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *ItemsArr)
			{
				const TSharedPtr<FJsonObject> ItemObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!ItemObj.IsValid())
				{
					continue;
				}
				FAethervaleLootItem Item;
				ItemObj->TryGetStringField(TEXT("item_id"), Item.ItemId);
				if (ItemObj->TryGetNumberField(TEXT("quantity"), Num)) { Item.Quantity = static_cast<int32>(Num); }
				Drop.Items.Add(Item);
			}
		}

		OnLootSpawn.Broadcast(Drop);
		return true;
	}

	if (MsgType == TEXT("LootDespawn"))
	{
		double LootId = 0.0;
		FString Reason;
		Root->TryGetNumberField(TEXT("loot_id"), LootId);
		Root->TryGetStringField(TEXT("reason"), Reason);
		OnLootDespawn.Broadcast(static_cast<int64>(LootId), Reason);
		return true;
	}

	if (MsgType == TEXT("QuestSync"))
	{
		TArray<FAethervaleQuestEntry> Quests;
		const TArray<TSharedPtr<FJsonValue>>* QuestsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("quests"), QuestsArr) && QuestsArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *QuestsArr)
			{
				const TSharedPtr<FJsonObject> QObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!QObj.IsValid())
				{
					continue;
				}
				FAethervaleQuestEntry Entry;
				double Num = 0.0;
				QObj->TryGetStringField(TEXT("quest_id"), Entry.QuestId);
				QObj->TryGetStringField(TEXT("title"), Entry.Title);
				QObj->TryGetStringField(TEXT("description"), Entry.Description);
				QObj->TryGetStringField(TEXT("giver_archetype"), Entry.GiverArchetype);
				QObj->TryGetStringField(TEXT("status"), Entry.Status);
				QObj->TryGetStringField(TEXT("objective_text"), Entry.ObjectiveText);
				if (QObj->TryGetNumberField(TEXT("progress"), Num)) { Entry.Progress = static_cast<int32>(Num); }
				if (QObj->TryGetNumberField(TEXT("required"), Num)) { Entry.Required = static_cast<int32>(Num); }
				if (QObj->TryGetNumberField(TEXT("reward_xp"), Num)) { Entry.RewardXp = static_cast<int32>(Num); }
				if (QObj->TryGetNumberField(TEXT("reward_gold"), Num)) { Entry.RewardGold = static_cast<int32>(Num); }
				const TArray<TSharedPtr<FJsonValue>>* RewardArr = nullptr;
				if (QObj->TryGetArrayField(TEXT("reward_items"), RewardArr) && RewardArr)
				{
					for (const TSharedPtr<FJsonValue>& RVal : *RewardArr)
					{
						const TSharedPtr<FJsonObject> RObj = RVal.IsValid() ? RVal->AsObject() : nullptr;
						if (!RObj.IsValid()) { continue; }
						FAethervaleQuestRewardItem RewardItem;
						RObj->TryGetStringField(TEXT("item_id"), RewardItem.ItemId);
						if (RObj->TryGetNumberField(TEXT("quantity"), Num)) { RewardItem.Quantity = static_cast<int32>(Num); }
						Entry.RewardItems.Add(RewardItem);
					}
				}
				Quests.Add(Entry);
			}
		}
		std::vector<std::string> CompletedQuests;
		for (const FAethervaleQuestEntry& Entry : Quests)
		{
			if (Entry.Status == TEXT("completed"))
			{
				const FTCHARToUTF8 QuestIdUtf8(*Entry.QuestId);
				CompletedQuests.emplace_back(QuestIdUtf8.Get(), static_cast<size_t>(QuestIdUtf8.Length()));
			}
		}
		InventoryActionTracker.OnQuestSync(CompletedQuests);
		OnQuestSync.Broadcast(Quests);
		return true;
	}

	if (MsgType == TEXT("VendorCatalog"))
	{
		FAethervaleVendorCatalogData Catalog;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("npc_entity_id"), Num)) { Catalog.NpcEntityId = static_cast<int64>(Num); }
		Root->TryGetStringField(TEXT("npc_name"), Catalog.NpcName);
		const TArray<TSharedPtr<FJsonValue>>* ItemsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("items"), ItemsArr) && ItemsArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *ItemsArr)
			{
				const TSharedPtr<FJsonObject> IObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!IObj.IsValid()) { continue; }
				FAethervaleVendorItem Item;
				IObj->TryGetStringField(TEXT("item_id"), Item.ItemId);
				if (IObj->TryGetNumberField(TEXT("buy_price"), Num)) { Item.BuyPrice = static_cast<int32>(Num); }
				if (IObj->TryGetNumberField(TEXT("sell_price"), Num)) { Item.SellPrice = static_cast<int32>(Num); }
				if (IObj->TryGetNumberField(TEXT("stock_remaining"), Num))
				{
					Item.bLimitedStock = true;
					Item.StockRemaining = static_cast<int32>(FMath::Clamp(Num, 0.0, 1000000.0));
					if (IObj->TryGetNumberField(TEXT("restock_seconds"), Num))
					{
						Item.RestockSeconds = static_cast<int32>(FMath::Clamp(Num, 0.0, 1000000.0));
					}
				}
				Catalog.Items.Add(Item);
			}
		}
		OnVendorCatalog.Broadcast(Catalog);
		return true;
	}

	if (MsgType == TEXT("ZoneTransfer"))
	{
		ClearInventoryActions();
		HarvestNodeIds.Reset();
		FAethervaleZoneTransferData Transfer;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("from_zone_id"), Num)) { Transfer.FromZoneId = static_cast<int32>(Num); }
		if (Root->TryGetNumberField(TEXT("to_zone_id"), Num)) { Transfer.ToZoneId = static_cast<int32>(Num); }
		Root->TryGetStringField(TEXT("zone_name"), Transfer.ZoneName);
		const TSharedPtr<FJsonObject>* PosObj = nullptr;
		if (Root->TryGetObjectField(TEXT("position"), PosObj) && PosObj && PosObj->IsValid())
		{
			double X = 0.0, Y = 0.0, Z = 0.0;
			(*PosObj)->TryGetNumberField(TEXT("x"), X);
			(*PosObj)->TryGetNumberField(TEXT("y"), Y);
			(*PosObj)->TryGetNumberField(TEXT("z"), Z);
			Transfer.WirePosition = FVector(X, Y, Z);
		}
		if (Root->TryGetNumberField(TEXT("yaw"), Num)) { Transfer.WireYawRad = Num; }
		if (Root->TryGetNumberField(TEXT("world_time_hours"), Num)) { Transfer.WorldTimeHours = static_cast<float>(Num); }
		if (Root->TryGetNumberField(TEXT("day_length_seconds"), Num)) { Transfer.DayLengthSeconds = static_cast<float>(Num); }
		Root->TryGetStringField(TEXT("transfer_reason"), Transfer.TransferReason);
		Transfer.bHasLinkId = Root->TryGetStringField(TEXT("link_id"), Transfer.LinkId);
		if (Root->TryGetNumberField(TEXT("transfer_epoch"), Num) && FMath::IsFinite(Num) && Num >= 0.0)
		{
			Transfer.TransferEpoch = static_cast<int64>(Num);
			CurrentZoneEpoch = static_cast<uint64>(Num);
		}
		if (Root->TryGetNumberField(TEXT("last_processed_seq"), Num) && FMath::IsFinite(Num) && Num >= 0.0)
		{
			Transfer.LastProcessedSeq = static_cast<int64>(Num);
		}
		// An unresolved vendor request can still be retried by the same character in another zone.
		VendorRequestTracker.MarkRetryableFailure();
		OnZoneTransfer.Broadcast(Transfer);
		return true;
	}

	if (MsgType == TEXT("WorldTimeSync"))
	{
		FAethervaleWorldTimeSyncData Sync;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("time_of_day_hours"), Num)) { Sync.TimeOfDayHours = static_cast<float>(Num); }
		if (Root->TryGetNumberField(TEXT("day_length_seconds"), Num)) { Sync.DayLengthSeconds = static_cast<float>(Num); }
		if (Root->TryGetNumberField(TEXT("server_tick"), Num)) { Sync.ServerTick = static_cast<int64>(Num); }
		OnWorldTimeSync.Broadcast(Sync);
		return true;
	}

	if (MsgType == TEXT("WorldObjectSync"))
	{
		FAethervaleWorldObjectSyncData Sync;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("zone_id"), Num)) { Sync.ZoneId = static_cast<int32>(Num); }
		const TArray<TSharedPtr<FJsonValue>>* ObjArr = nullptr;
		if (Root->TryGetArrayField(TEXT("objects"), ObjArr) && ObjArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *ObjArr)
			{
				const TSharedPtr<FJsonObject> ItemObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!ItemObj.IsValid()) { continue; }
				Sync.Objects.Add(ParseWorldObjectJson(ItemObj));
			}
		}
		HarvestNodeIds.Reset();
		for (const FAethervaleWorldObjectEntry& Object : Sync.Objects)
		{
			if (Object.Kind == TEXT("harvest_node"))
			{
				HarvestNodeIds.Add(Object.ObjectId);
			}
		}
		OnWorldObjectSync.Broadcast(Sync);
		return true;
	}

	if (MsgType == TEXT("WorldObjectUpdate"))
	{
		const TSharedPtr<FJsonObject>* ItemObj = nullptr;
		if (Root->TryGetObjectField(TEXT("object"), ItemObj) && ItemObj && ItemObj->IsValid())
		{
			const FAethervaleWorldObjectEntry Object = ParseWorldObjectJson(*ItemObj);
			if (Object.Kind == TEXT("harvest_node"))
			{
				HarvestNodeIds.Add(Object.ObjectId);
			}
			OnWorldObjectUpdate.Broadcast(Object);
		}
		return true;
	}

	if (MsgType == TEXT("PartyInviteReceived"))
	{
		FAethervalePartyInviteData Invite;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("invite_id"), Num)) { Invite.InviteId = static_cast<int64>(Num); }
		Root->TryGetStringField(TEXT("from_name"), Invite.FromName);
		if (Root->TryGetNumberField(TEXT("party_id"), Num)) { Invite.PartyId = static_cast<int64>(Num); }
		OnPartyInviteReceived.Broadcast(Invite);
		return true;
	}

	if (MsgType == TEXT("PartySync"))
	{
		FAethervalePartySyncData Sync;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("party_id"), Num)) { Sync.PartyId = static_cast<int64>(Num); }
		if (Root->TryGetNumberField(TEXT("leader_character_id"), Num)) { Sync.LeaderCharacterId = static_cast<int64>(Num); }
		const TArray<TSharedPtr<FJsonValue>>* MemArr = nullptr;
		if (Root->TryGetArrayField(TEXT("members"), MemArr) && MemArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *MemArr)
			{
				const TSharedPtr<FJsonObject> MObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!MObj.IsValid()) { continue; }
				FAethervalePartyMemberData M;
				if (MObj->TryGetNumberField(TEXT("character_id"), Num)) { M.CharacterId = static_cast<int64>(Num); }
				if (MObj->TryGetNumberField(TEXT("entity_id"), Num)) { M.EntityId = static_cast<int64>(Num); }
				MObj->TryGetStringField(TEXT("name"), M.Name);
				MObj->TryGetStringField(TEXT("class_id"), M.ClassId);
				if (MObj->TryGetNumberField(TEXT("level"), Num)) { M.Level = static_cast<int32>(Num); }
				if (MObj->TryGetNumberField(TEXT("zone_id"), Num)) { M.ZoneId = static_cast<int32>(Num); }
				if (MObj->TryGetNumberField(TEXT("hp"), Num)) { M.Hp = static_cast<int32>(Num); }
				if (MObj->TryGetNumberField(TEXT("max_hp"), Num)) { M.MaxHp = static_cast<int32>(Num); }
				if (MObj->TryGetNumberField(TEXT("resource"), Num)) { M.Resource = static_cast<int32>(Num); }
				if (MObj->TryGetNumberField(TEXT("max_resource"), Num)) { M.MaxResource = static_cast<int32>(Num); }
				MObj->TryGetBoolField(TEXT("online"), M.bOnline);
				Sync.Members.Add(M);
			}
		}
		OnPartySync.Broadcast(Sync);
		return true;
	}

	if (MsgType == TEXT("WhisperReceived"))
	{
		FAethervaleWhisperMessage Whisper;
		Root->TryGetStringField(TEXT("from_name"), Whisper.FromName);
		Root->TryGetStringField(TEXT("to_name"), Whisper.ToName);
		Root->TryGetStringField(TEXT("message"), Whisper.Message);
		Root->TryGetBoolField(TEXT("outgoing"), Whisper.bOutgoing);
		OnWhisperReceived.Broadcast(Whisper);
		return true;
	}

	if (MsgType == TEXT("FriendListSync"))
	{
		TArray<FAethervaleFriendEntry> Friends;
		double Num = 0.0;
		const TArray<TSharedPtr<FJsonValue>>* FriendArr = nullptr;
		if (Root->TryGetArrayField(TEXT("friends"), FriendArr) && FriendArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *FriendArr)
			{
				const TSharedPtr<FJsonObject> FObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!FObj.IsValid()) { continue; }
				FAethervaleFriendEntry F;
				FObj->TryGetStringField(TEXT("name"), F.Name);
				FObj->TryGetStringField(TEXT("class_id"), F.ClassId);
				if (FObj->TryGetNumberField(TEXT("level"), Num)) { F.Level = static_cast<int32>(Num); }
				FObj->TryGetBoolField(TEXT("online"), F.bOnline);
				if (FObj->TryGetNumberField(TEXT("zone_id"), Num)) { F.ZoneId = static_cast<int32>(Num); }
				Friends.Add(F);
			}
		}
		OnFriendListSync.Broadcast(Friends);
		return true;
	}

	if (MsgType == TEXT("GuildInviteReceived"))
	{
		FAethervaleGuildInvite Inv;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("guild_id"), Num)) { Inv.GuildId = static_cast<int64>(Num); }
		Root->TryGetStringField(TEXT("guild_name"), Inv.GuildName);
		Root->TryGetStringField(TEXT("inviter_name"), Inv.InviterName);
		if (Root->TryGetNumberField(TEXT("timeout_secs"), Num)) { Inv.TimeoutSecs = static_cast<int32>(Num); }
		OnGuildInviteReceived.Broadcast(Inv);
		return true;
	}

	if (MsgType == TEXT("GuildSync"))
	{
		FAethervaleGuildInfo Info;
		double Num = 0.0;
		const TSharedPtr<FJsonObject>* GuildObj = nullptr;
		if (Root->TryGetObjectField(TEXT("guild"), GuildObj) && GuildObj && GuildObj->IsValid())
		{
			Info.bInGuild = true;
			if ((*GuildObj)->TryGetNumberField(TEXT("id"), Num)) { Info.GuildId = static_cast<int64>(Num); }
			(*GuildObj)->TryGetStringField(TEXT("name"), Info.Name);
			(*GuildObj)->TryGetStringField(TEXT("motd"), Info.Motd);

			const TArray<TSharedPtr<FJsonValue>>* MemArr = nullptr;
			if ((*GuildObj)->TryGetArrayField(TEXT("members"), MemArr) && MemArr)
			{
				for (const TSharedPtr<FJsonValue>& Val : *MemArr)
				{
					const TSharedPtr<FJsonObject> MObj = Val.IsValid() ? Val->AsObject() : nullptr;
					if (!MObj.IsValid()) { continue; }
					FAethervaleGuildMember M;
					if (MObj->TryGetNumberField(TEXT("character_id"), Num)) { M.CharacterId = static_cast<int64>(Num); }
					MObj->TryGetStringField(TEXT("name"), M.Name);
					MObj->TryGetStringField(TEXT("class_id"), M.ClassId);
					if (MObj->TryGetNumberField(TEXT("level"), Num)) { M.Level = static_cast<int32>(Num); }
					MObj->TryGetStringField(TEXT("rank"), M.Rank);
					MObj->TryGetBoolField(TEXT("online"), M.bOnline);
					if (MObj->TryGetNumberField(TEXT("zone_id"), Num)) { M.ZoneId = static_cast<int32>(Num); }
					Info.Members.Add(M);
				}
			}
		}
		OnGuildSync.Broadcast(Info);
		return true;
	}

	if (MsgType == TEXT("CraftRecipesSync"))
	{
		TArray<FAethervaleCraftRecipe> Recipes;
		double Num = 0.0;
		const TArray<TSharedPtr<FJsonValue>>* RecArr = nullptr;
		if (Root->TryGetArrayField(TEXT("recipes"), RecArr) && RecArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *RecArr)
			{
				const TSharedPtr<FJsonObject> RObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!RObj.IsValid()) { continue; }
				FAethervaleCraftRecipe R;
				RObj->TryGetStringField(TEXT("recipe_id"), R.RecipeId);
				RObj->TryGetStringField(TEXT("name"), R.Name);
				RObj->TryGetStringField(TEXT("station_kind"), R.StationKind);
				RObj->TryGetStringField(TEXT("output_item_id"), R.OutputItemId);
				if (RObj->TryGetNumberField(TEXT("output_quantity"), Num)) { R.OutputQuantity = static_cast<int32>(Num); }

				const TArray<TSharedPtr<FJsonValue>>* IngArr = nullptr;
				if (RObj->TryGetArrayField(TEXT("ingredients"), IngArr) && IngArr)
				{
					for (const TSharedPtr<FJsonValue>& IngVal : *IngArr)
					{
						const TSharedPtr<FJsonObject> IObj = IngVal.IsValid() ? IngVal->AsObject() : nullptr;
						if (!IObj.IsValid()) { continue; }
						FAethervaleCraftReagent Ing;
						IObj->TryGetStringField(TEXT("item_id"), Ing.ItemId);
						if (IObj->TryGetNumberField(TEXT("quantity"), Num)) { Ing.Quantity = static_cast<int32>(Num); }
						R.Reagents.Add(Ing);
					}
				}
				Recipes.Add(R);
			}
		}
		CachedCraftRecipes = Recipes;
		OnCraftRecipesSync.Broadcast(Recipes);
		return true;
	}

	if (MsgType == TEXT("CraftResult"))
	{
		FAethervaleCraftResult Res;
		double Num = 0.0;
		Root->TryGetBoolField(TEXT("success"), Res.bSuccess);
		Root->TryGetStringField(TEXT("recipe_id"), Res.RecipeId);
		Root->TryGetStringField(TEXT("output_item_id"), Res.OutputItemId);
		if (Root->TryGetNumberField(TEXT("output_quantity"), Num)) { Res.OutputQuantity = static_cast<int32>(Num); }
		Root->TryGetStringField(TEXT("error"), Res.Error);
		if (!Res.bSuccess && InventoryActionTracker.HasInFlight(aethervale::EInventoryActionKind::Craft))
		{
			// The server sends the accompanying Error next. Keep a retryable conflict silent in crafting UI.
			DeferredCraftFailure = Res;
			return true;
		}
		OnCraftResult.Broadcast(Res);
		return true;
	}

	if (MsgType == TEXT("ChatBroadcast"))
	{
		FAethervaleChatEntry Entry;
		Root->TryGetStringField(TEXT("channel"), Entry.Channel);
		Root->TryGetStringField(TEXT("from_name"), Entry.SenderName);
		Root->TryGetStringField(TEXT("text"), Entry.Text);
		double FromEntityId = 0.0;
		if (Root->TryGetNumberField(TEXT("from_entity_id"), FromEntityId))
		{
			Entry.FromEntityId = static_cast<int64>(FromEntityId);
		}
		if (Entry.Channel.Equals(TEXT("npc"), ESearchCase::IgnoreCase))
		{
			// Isolated v10 decode (LyraNpc core): utterance_id, read exactly as a 64-bit integer.
			const FTCHARToUTF8 Raw(*JsonPayload);
			const aethervale::lyra::FJsonFlat Flat = aethervale::lyra::ParseFlatJson(std::string(Raw.Get(), Raw.Length()));
			std::uint64_t Utterance = 0;
			if (Flat.bValid && aethervale::lyra::ReadUtteranceId(Flat, Utterance))
			{
				Entry.bHasUtteranceId = true;
				Entry.UtteranceId = Utterance;
			}
		}
		OnChatMessage.Broadcast(Entry);
		return true;
	}

	if (MsgType == TEXT("NpcVoice"))
	{
		OnNpcVoice.Broadcast(JsonPayload);
		return true;
	}

	if (MsgType == TEXT("Pong"))
	{
		double ClientTimeMs = 0.0;
		if (Root->TryGetNumberField(TEXT("client_time_ms"), ClientTimeMs))
		{
			const double NowMs = FPlatformTime::Seconds() * 1000.0;
			LastRttMs = FMath::Max(0.0, NowMs - ClientTimeMs);
			OnPong.Broadcast(LastRttMs);
		}
		return true;
	}

	if (MsgType == TEXT("TradeInvited"))
	{
		FAethervaleTradeInvitedData Data;
		double TradeIdNum = 0.0;
		double FromIdNum = 0.0;
		double ExpiresNum = 30000.0;
		Root->TryGetNumberField(TEXT("trade_id"), TradeIdNum);
		Root->TryGetNumberField(TEXT("from_entity_id"), FromIdNum);
		Root->TryGetStringField(TEXT("from_name"), Data.FromName);
		Root->TryGetNumberField(TEXT("expires_in_ms"), ExpiresNum);
		Data.TradeId = static_cast<int64>(TradeIdNum);
		Data.FromEntityId = static_cast<int64>(FromIdNum);
		Data.ExpiresInMs = static_cast<int64>(FMath::Max(0.0, ExpiresNum));
		OnTradeInvited.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("TradeState"))
	{
		FAethervaleTradeStateData Data;
		double TradeIdNum = 0.0;
		double RevNum = 0.0;
		double PartnerIdNum = 0.0;
		double SelfGoldNum = 0.0;
		double PartnerGoldNum = 0.0;
		Root->TryGetNumberField(TEXT("trade_id"), TradeIdNum);
		Root->TryGetNumberField(TEXT("revision"), RevNum);
		Root->TryGetNumberField(TEXT("partner_entity_id"), PartnerIdNum);
		Root->TryGetStringField(TEXT("partner_name"), Data.PartnerName);
		Root->TryGetNumberField(TEXT("self_gold"), SelfGoldNum);
		Root->TryGetBoolField(TEXT("self_confirmed"), Data.bSelfConfirmed);
		Root->TryGetNumberField(TEXT("partner_gold"), PartnerGoldNum);
		Root->TryGetBoolField(TEXT("partner_confirmed"), Data.bPartnerConfirmed);
		Data.TradeId = static_cast<int64>(TradeIdNum);
		Data.Revision = static_cast<int64>(FMath::Max(0.0, RevNum));
		Data.PartnerEntityId = static_cast<int64>(PartnerIdNum);
		Data.SelfItems = ParseEconomyItemsArray(Root, TEXT("self_items"));
		Data.SelfGold = static_cast<int32>(FMath::Clamp(SelfGoldNum, 0.0, 9999999.0));
		Data.PartnerItems = ParseEconomyItemsArray(Root, TEXT("partner_items"));
		Data.PartnerGold = static_cast<int32>(FMath::Clamp(PartnerGoldNum, 0.0, 9999999.0));
		OnTradeState.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("TradeClosed"))
	{
		FAethervaleTradeClosedData Data;
		double TradeIdNum = 0.0;
		Root->TryGetNumberField(TEXT("trade_id"), TradeIdNum);
		Root->TryGetStringField(TEXT("result"), Data.Result);
		Root->TryGetStringField(TEXT("reason"), Data.Reason);
		Data.TradeId = static_cast<int64>(TradeIdNum);
		OnTradeClosed.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("MailPage"))
	{
		FAethervaleMailPageData Data;
		double PageNum = 0.0;
		double TotalNum = 0.0;
		Root->TryGetNumberField(TEXT("page"), PageNum);
		Root->TryGetNumberField(TEXT("total_count"), TotalNum);
		Root->TryGetBoolField(TEXT("has_more"), Data.bHasMore);
		Data.Page = static_cast<int32>(FMath::Max(0.0, PageNum));
		Data.TotalCount = static_cast<int32>(FMath::Max(0.0, TotalNum));
		const TArray<TSharedPtr<FJsonValue>>* MailsArr = nullptr;
		if (Root->TryGetArrayField(TEXT("mails"), MailsArr) && MailsArr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *MailsArr)
			{
				const TSharedPtr<FJsonObject> MailObj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!MailObj.IsValid())
				{
					continue;
				}
				FAethervaleMailSummary Row;
				double IdNum = 0.0, GoldNum = 0.0, AttachNum = 0.0, CreatedNum = 0.0, ExpiresNum = 0.0;
				MailObj->TryGetNumberField(TEXT("mail_id"), IdNum);
				MailObj->TryGetStringField(TEXT("kind"), Row.Kind);
				MailObj->TryGetStringField(TEXT("sender_name"), Row.SenderName);
				MailObj->TryGetStringField(TEXT("subject"), Row.Subject);
				MailObj->TryGetNumberField(TEXT("gold"), GoldNum);
				MailObj->TryGetNumberField(TEXT("attachment_count"), AttachNum);
				MailObj->TryGetBoolField(TEXT("is_read"), Row.bIsRead);
				MailObj->TryGetBoolField(TEXT("can_return"), Row.bCanReturn);
				MailObj->TryGetNumberField(TEXT("created_at"), CreatedNum);
				MailObj->TryGetNumberField(TEXT("expires_at"), ExpiresNum);
				Row.MailId = static_cast<int64>(IdNum);
				Row.Gold = static_cast<int32>(FMath::Clamp(GoldNum, 0.0, 9999999.0));
				Row.AttachmentCount = static_cast<int32>(FMath::Max(0.0, AttachNum));
				Row.CreatedAt = static_cast<int64>(CreatedNum);
				Row.ExpiresAt = static_cast<int64>(ExpiresNum);
				Data.Mails.Add(MoveTemp(Row));
			}
		}
		OnMailPage.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("MailDetail"))
	{
		FAethervaleMailDetailData Data;
		double IdNum = 0.0, GoldNum = 0.0, CreatedNum = 0.0, ExpiresNum = 0.0;
		Root->TryGetNumberField(TEXT("mail_id"), IdNum);
		Root->TryGetStringField(TEXT("kind"), Data.Kind);
		Root->TryGetStringField(TEXT("sender_name"), Data.SenderName);
		Root->TryGetStringField(TEXT("subject"), Data.Subject);
		Root->TryGetStringField(TEXT("body"), Data.Body);
		Root->TryGetNumberField(TEXT("gold"), GoldNum);
		Root->TryGetBoolField(TEXT("is_read"), Data.bIsRead);
		Root->TryGetBoolField(TEXT("can_return"), Data.bCanReturn);
		Root->TryGetNumberField(TEXT("created_at"), CreatedNum);
		Root->TryGetNumberField(TEXT("expires_at"), ExpiresNum);
		Data.MailId = static_cast<int64>(IdNum);
		Data.Gold = static_cast<int32>(FMath::Clamp(GoldNum, 0.0, 9999999.0));
		Data.Items = ParseEconomyItemsArray(Root, TEXT("items"));
		Data.CreatedAt = static_cast<int64>(CreatedNum);
		Data.ExpiresAt = static_cast<int64>(ExpiresNum);
		OnMailDetail.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("MailNotice"))
	{
		FAethervaleMailNoticeData Data;
		double UnreadNum = 0.0, OpenNum = 0.0;
		Root->TryGetNumberField(TEXT("unread_count"), UnreadNum);
		Root->TryGetNumberField(TEXT("open_count"), OpenNum);
		Data.UnreadCount = static_cast<int32>(FMath::Max(0.0, UnreadNum));
		Data.OpenCount = static_cast<int32>(FMath::Max(0.0, OpenNum));
		OnMailNotice.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("MailBlockList"))
	{
		FAethervaleMailBlockListData Data;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		Root->TryGetArrayField(TEXT("blocked_characters"), Arr);
		if (Arr)
		{
			for (const TSharedPtr<FJsonValue>& Val : *Arr)
			{
				if (Val.IsValid() && Val->Type == EJson::String)
				{
					Data.BlockedNames.Add(Val->AsString());
				}
			}
		}
		OnMailBlockList.Broadcast(Data);
		return true;
	}

	if (MsgType == TEXT("EconomyResult"))
	{
		FAethervaleEconomyResultData Result;
		Root->TryGetStringField(TEXT("request_id"), Result.RequestId);
		Root->TryGetStringField(TEXT("status"), Result.Status);
		const FTCHARToUTF8 ReqIdUtf8(*Result.RequestId);
		VendorRequestTracker.Complete(std::string_view(ReqIdUtf8.Get(), static_cast<size_t>(ReqIdUtf8.Length())));
		EconomyRequestTracker.Complete(std::string_view(ReqIdUtf8.Get(), static_cast<size_t>(ReqIdUtf8.Length())));
		InventoryActionTracker.Complete(std::string_view(ReqIdUtf8.Get(), static_cast<size_t>(ReqIdUtf8.Length())));
		OnEconomyResult.Broadcast(Result);
		return true;
	}

	if (MsgType == TEXT("Error"))
	{
		FString Message;
		Root->TryGetStringField(TEXT("message"), Message);
		FString ErrorCode;
		Root->TryGetStringField(TEXT("code"), ErrorCode);
		// Optional correlation id: echoed on vendor, trade, mail, and inventory errors.
		// Never infer the affected vendor request from an error code.
		FString ErrorRequestId;
		const TSharedPtr<FJsonValue> RequestIdVal = Root->TryGetField(TEXT("request_id"));
		if (RequestIdVal.IsValid() && RequestIdVal->Type == EJson::String)
		{
			ErrorRequestId = RequestIdVal->AsString();
		}
		{
			const FTCHARToUTF8 ErrorRequestIdUtf8(*ErrorRequestId);
			const FTCHARToUTF8 ErrorCodeUtf8(*ErrorCode);
			VendorRequestTracker.OnError(
				std::string_view(ErrorRequestIdUtf8.Get(), static_cast<size_t>(ErrorRequestIdUtf8.Length())),
				std::string_view(ErrorCodeUtf8.Get(), static_cast<size_t>(ErrorCodeUtf8.Length())));
			EconomyRequestTracker.OnError(
				std::string_view(ErrorRequestIdUtf8.Get(), static_cast<size_t>(ErrorRequestIdUtf8.Length())),
				std::string_view(ErrorCodeUtf8.Get(), static_cast<size_t>(ErrorCodeUtf8.Length())));
		}
		double RestockNum = 0.0;
		Root->TryGetNumberField(TEXT("restock_seconds"), RestockNum);
		const int32 RestockSecs = static_cast<int32>(FMath::Clamp(RestockNum, 0.0, 1000000.0));

		FString Command;
		const TSharedPtr<FJsonValue> CommandVal = Root->TryGetField(TEXT("command"));
		if (CommandVal.IsValid() && CommandVal->Type == EJson::String)
		{
			Command = CommandVal->AsString();
		}
		const FTCHARToUTF8 CommandUtf8(*Command);
		const std::string_view CommandView(CommandUtf8.Get(), static_cast<size_t>(CommandUtf8.Length()));

		{
			const FTCHARToUTF8 RequestUtf8(*ErrorRequestId);
			const FTCHARToUTF8 InventoryErrorUtf8(*ErrorCode);
			const std::string_view RequestView(RequestUtf8.Get(), static_cast<size_t>(RequestUtf8.Length()));
			const std::string_view CodeView(InventoryErrorUtf8.Get(), static_cast<size_t>(InventoryErrorUtf8.Length()));
			if (ErrorCode == TEXT("economy_conflict"))
			{
				const std::string CraftRecipe = InventoryActionTracker.CraftRecipeForRequest(RequestView);
				if (InventoryActionTracker.OnConflict(RequestView,
						std::string_view(CommandUtf8.Get(), static_cast<size_t>(CommandUtf8.Length())))
					== aethervale::EInventoryErrorDecision::RetryScheduled)
				{
					if (DeferredCraftFailure.IsSet() && !CraftRecipe.empty()
						&& DeferredCraftFailure.GetValue().RecipeId.Equals(FString(UTF8_TO_TCHAR(CraftRecipe.c_str())), ESearchCase::CaseSensitive))
					{
						DeferredCraftFailure.Reset();
						return true;
					}
					if (!DeferredCraftFailure.IsSet())
					{
						return true;
					}
					// Preserve an unrelated crafting error that preceded this conflict.
					const FAethervaleCraftResult Deferred = DeferredCraftFailure.GetValue();
					DeferredCraftFailure.Reset();
					OnCraftResult.Broadcast(Deferred);
					return true;
				}
			}
			else
			{
				InventoryActionTracker.OnActionError(RequestView, CodeView, CommandView);
			}
		}

		if (ErrorCode == TEXT("economy_conflict") && ErrorRequestId.IsEmpty() && !Command.IsEmpty())
		{
			InventoryActionTracker.OnActionError(std::string_view(), "economy_conflict", CommandView);
		}

		if (DeferredCraftFailure.IsSet())
		{
			const FAethervaleCraftResult Deferred = DeferredCraftFailure.GetValue();
			DeferredCraftFailure.Reset();
			const uint64 GenerationBeforeDeferred = InventoryGeneration;
			OnCraftResult.Broadcast(Deferred);
			if (GenerationBeforeDeferred != InventoryGeneration)
			{
				// The callback left the session or zone; do not deliver the old error into the new one.
				return true;
			}
		}

		OnServerRequestError.Broadcast(ErrorCode, ErrorRequestId);

		if (ErrorCode == TEXT("stale_state") || ErrorCode == TEXT("zone_loading"))
		{
			// Protocol v12: handle stale_state / zone_loading quietly (clear pending action, no chat spam).
			OnServerErrorCode.Broadcast(ErrorCode, RestockSecs);
			return true;
		}
		if (ErrorCode == TEXT("in_combat"))
		{
			OnServerErrorCode.Broadcast(ErrorCode, RestockSecs);
			OnServerError.Broadcast(Message.IsEmpty() ? TEXT("You cannot do that while in combat.") : Message);
			return true;
		}
		if (ErrorCode == TEXT("persistence_failed"))
		{
			OnServerErrorCode.Broadcast(ErrorCode, RestockSecs);
			OnServerError.Broadcast(TEXT("Couldn't save your change. Nothing was changed; please try again."));
			return true;
		}

		if (ErrorCode == TEXT("economy_conflict"))
		{
			OnServerErrorCode.Broadcast(ErrorCode, RestockSecs);
			const std::string ConflictMessage(aethervale::FInventoryActionTracker::EconomyConflictMessage(CommandView));
			OnServerError.Broadcast(FString(UTF8_TO_TCHAR(ConflictMessage.c_str())));
			return true;
		}

		if (Message.IsEmpty())
		{
			Message = ErrorCode;
		}
		OnServerErrorCode.Broadcast(ErrorCode, RestockSecs);
		OnServerError.Broadcast(Message);
		return true;
	}

	return true;
}
