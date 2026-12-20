#include "AethervaleNetSubsystem.h"

#include "Dom/JsonObject.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#include "ProtocolV5.h"

#include <string>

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

void UAethervaleNetSubsystem::Disconnect()
{
	const bool bWasConnected = bConnected;
	bConnected = false;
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
		return;
	}

	if (Socket->GetConnectionState() == SCS_ConnectionError)
	{
		Disconnect();
		return;
	}

	uint32 PendingBytes = 0;
	while (Socket && Socket->HasPendingData(PendingBytes) && PendingBytes > 0)
	{
		TArray<uint8> Chunk;
		Chunk.SetNumUninitialized(FMath::Min<uint32>(PendingBytes, 16384u));
		int32 BytesRead = 0;
		if (!Socket->Recv(Chunk.GetData(), Chunk.Num(), BytesRead, ESocketReceiveFlags::None))
		{
			Disconnect();
			return;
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

	PingAccumulatorSec += DeltaSeconds;
	if (PingAccumulatorSec >= 5.0f)
	{
		PingAccumulatorSec = 0.0f;
		SendPing();
	}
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
	const FTCHARToUTF8 EmailUtf8(*Email);
	const FTCHARToUTF8 PassUtf8(*Password);
	return SendJsonPayload(aethervale::FProtocolV5::MakeAuthRegister(
		std::string_view(EmailUtf8.Get(), EmailUtf8.Length()),
		std::string_view(PassUtf8.Get(), PassUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendAuthLogin(const FString& Email, const FString& Password)
{
	const FTCHARToUTF8 EmailUtf8(*Email);
	const FTCHARToUTF8 PassUtf8(*Password);
	return SendJsonPayload(aethervale::FProtocolV5::MakeAuthLogin(
		std::string_view(EmailUtf8.Get(), EmailUtf8.Length()),
		std::string_view(PassUtf8.Get(), PassUtf8.Length())
	));
}

bool UAethervaleNetSubsystem::SendAuthLogout()
{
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
	return SendJsonPayload(aethervale::FProtocolV5::MakeCharacterDelete(static_cast<uint64_t>(CharacterId)));
}

bool UAethervaleNetSubsystem::SendCharacterEnterWorld(int64 CharacterId)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeCharacterEnterWorld(static_cast<uint64_t>(CharacterId)));
}

bool UAethervaleNetSubsystem::SendReturnToCharacterSelect()
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeReturnToCharacterSelect());
}

bool UAethervaleNetSubsystem::SendMoveInput(uint32 Seq, int32 Forward, int32 Strafe, int32 Turn, double YawRad, bool bRun)
{
	return SendJsonPayload(aethervale::FProtocolV5::MakeMoveInput(Seq, Forward, Strafe, Turn, YawRad, bRun));
}

bool UAethervaleNetSubsystem::SendChatSend(const FString& Text, const FString& Channel)
{
	const FTCHARToUTF8 TextUtf8(*Text);
	const FTCHARToUTF8 ChanUtf8(*Channel);
	return SendJsonPayload(aethervale::FProtocolV5::MakeChatSend(
		std::string_view(TextUtf8.Get(), TextUtf8.Length()),
		std::string_view(ChanUtf8.Get(), ChanUtf8.Length())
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
	Obj->TryGetStringField(TEXT("class_id"), State.ClassId);
	if (Obj->TryGetNumberField(TEXT("primary_color"), NumVal))
	{
		State.PrimaryColor = static_cast<int32>(NumVal);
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
	else
	{
		double X = 0.0, Y = 0.0, Z = 0.0;
		Obj->TryGetNumberField(TEXT("x"), X);
		Obj->TryGetNumberField(TEXT("y"), Y);
		Obj->TryGetNumberField(TEXT("z"), Z);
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

	return State;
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

	if (MsgType == TEXT("Welcome"))
	{
		double ProtoVer = 0.0;
		FString ServerVer;
		Root->TryGetNumberField(TEXT("protocol_version"), ProtoVer);
		Root->TryGetStringField(TEXT("server_version"), ServerVer);
		OnWelcome.Broadcast(static_cast<int32>(ProtoVer), ServerVer);
		return true;
	}

	if (MsgType == TEXT("AuthOk"))
	{
		double AccountId = 0.0;
		FString Email;
		Root->TryGetNumberField(TEXT("account_id"), AccountId);
		Root->TryGetStringField(TEXT("email"), Email);
		OnAuthOk.Broadcast(static_cast<int64>(AccountId), Email);
		return true;
	}

	if (MsgType == TEXT("AuthError"))
	{
		FString Message;
		Root->TryGetStringField(TEXT("message"), Message);
		if (Message.IsEmpty())
		{
			Root->TryGetStringField(TEXT("code"), Message);
		}
		OnAuthError.Broadcast(Message);
		return true;
	}

	if (MsgType == TEXT("CharacterListResult"))
	{
		TArray<FAethervaleCharacterSummary> List;
		const TArray<TSharedPtr<FJsonValue>>* Chars = nullptr;
		if (Root->TryGetArrayField(TEXT("characters"), Chars) && Chars)
		{
			for (const TSharedPtr<FJsonValue>& Val : *Chars)
			{
				const TSharedPtr<FJsonObject> Obj = Val.IsValid() ? Val->AsObject() : nullptr;
				if (!Obj.IsValid())
				{
					continue;
				}
				FAethervaleCharacterSummary Summary;
				double Num = 0.0;
				if (Obj->TryGetNumberField(TEXT("character_id"), Num))
				{
					Summary.CharacterId = static_cast<int64>(Num);
				}
				Obj->TryGetStringField(TEXT("name"), Summary.Name);
				Obj->TryGetStringField(TEXT("class_id"), Summary.ClassId);
				if (Obj->TryGetNumberField(TEXT("level"), Num))
				{
					Summary.Level = static_cast<int32>(Num);
				}
				if (Obj->TryGetNumberField(TEXT("zone_id"), Num))
				{
					Summary.ZoneId = static_cast<int32>(Num);
				}
				if (Obj->TryGetNumberField(TEXT("primary_color"), Num))
				{
					Summary.PrimaryColor = static_cast<int32>(Num);
				}
				if (Obj->TryGetNumberField(TEXT("accent_color"), Num))
				{
					Summary.AccentColor = static_cast<int32>(Num);
				}
				List.Add(Summary);
			}
		}
		OnCharacterList.Broadcast(List);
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

	if (MsgType == TEXT("EnterWorldOk"))
	{
		double EntityId = 0.0;
		Root->TryGetNumberField(TEXT("entity_id"), EntityId);
		FAethervaleEntityState SelfState = ParseEntityJson(Root);
		const TSharedPtr<FJsonObject>* SelfObj = nullptr;
		if (Root->TryGetObjectField(TEXT("self_entity"), SelfObj) && SelfObj && SelfObj->IsValid())
		{
			SelfState = ParseEntityJson(*SelfObj);
		}
		if (SelfState.EntityId == 0)
		{
			SelfState.EntityId = static_cast<int64>(EntityId);
		}
		OnEnterWorldOk.Broadcast(SelfState.EntityId, SelfState);
		return true;
	}

	if (MsgType == TEXT("WorldSnapshot"))
	{
		FAethervaleWorldSnapshotData Snap;
		double Num = 0.0;
		if (Root->TryGetNumberField(TEXT("tick"), Num))
		{
			Snap.ServerTick = static_cast<int64>(Num);
		}
		if (Root->TryGetNumberField(TEXT("last_processed_input_seq"), Num) ||
			Root->TryGetNumberField(TEXT("ack_seq"), Num))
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

	if (MsgType == TEXT("EntitySpawn"))
	{
		const TSharedPtr<FJsonObject>* EntityObj = nullptr;
		FAethervaleEntityState State = (Root->TryGetObjectField(TEXT("entity"), EntityObj) && EntityObj)
			? ParseEntityJson(*EntityObj)
			: ParseEntityJson(Root);
		OnEntitySpawn.Broadcast(State);
		return true;
	}

	if (MsgType == TEXT("EntityDespawn"))
	{
		double EntityId = 0.0;
		if (Root->TryGetNumberField(TEXT("entity_id"), EntityId))
		{
			OnEntityDespawn.Broadcast(static_cast<int64>(EntityId));
		}
		return true;
	}

	if (MsgType == TEXT("ChatMessage"))
	{
		FAethervaleChatEntry Entry;
		Root->TryGetStringField(TEXT("channel"), Entry.Channel);
		Root->TryGetStringField(TEXT("sender_name"), Entry.SenderName);
		if (Entry.SenderName.IsEmpty())
		{
			Root->TryGetStringField(TEXT("from"), Entry.SenderName);
		}
		Root->TryGetStringField(TEXT("text"), Entry.Text);
		OnChatMessage.Broadcast(Entry);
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

	if (MsgType == TEXT("ServerError") || MsgType == TEXT("Error"))
	{
		FString Message;
		Root->TryGetStringField(TEXT("message"), Message);
		if (Message.IsEmpty())
		{
			Root->TryGetStringField(TEXT("code"), Message);
		}
		OnServerError.Broadcast(Message);
		return true;
	}

	return true;
}
