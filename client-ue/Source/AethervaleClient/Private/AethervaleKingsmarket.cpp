#include "AethervaleKingsmarket.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"
#include "LyraNpc.h"

#include <cstdint>
#include <string>
#include <vector>

namespace AethervaleTownDetail
{
	using EPaint = EAethervaleTownPaint;

	FString TerrainPath(const FString& File)
	{
		return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain"), File));
	}

	double Num(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		double Value = 0.0;
		Obj->TryGetNumberField(Key, Value);
		return Value;
	}

	EPaint AccentFor(const FString& BuildingId, int32 Index)
	{
		static const TCHAR* const Known[] = {
			TEXT("blacksmith"), TEXT("armorer"), TEXT("tailor"), TEXT("alchemist"),
			TEXT("general_goods"), TEXT("provisioner"), TEXT("bowyer"), TEXT("auction_house") };
		for (int32 i = 0; i < 8; ++i)
		{
			if (BuildingId.EndsWith(Known[i]))
			{
				return static_cast<EPaint>(static_cast<int32>(EPaint::Accent0) + i);
			}
		}
		return static_cast<EPaint>(static_cast<int32>(EPaint::Accent0) + (Index % 8));
	}

	EPaint WallPaintFor(const FString& BuildingId)
	{
		if (BuildingId.EndsWith(TEXT("auction_house"))) { return EPaint::Marble; }
		if (BuildingId.EndsWith(TEXT("blacksmith")) || BuildingId.EndsWith(TEXT("armorer"))) { return EPaint::Stone; }
		return EPaint::Plaster;
	}

	FString BuildingIdOf(const FString& ColliderId)
	{
		const int32 At = ColliderId.Find(TEXT("_wall_"), ESearchCase::CaseSensitive);
		if (At == INDEX_NONE || ColliderId.Contains(TEXT("city_wall")))
		{
			return FString();
		}
		return ColliderId.Left(At);
	}

	/** The gap between two collinear, axis-aligned wall pieces. */
	bool GapBetween(const FAethervaleTownCollider& A, const FAethervaleTownCollider& B, FAethervaleTownDoor& Out)
	{
		if (A.bCircle || B.bCircle || !FMath::IsNearlyZero(A.YawDeg) || !FMath::IsNearlyZero(B.YawDeg))
		{
			return false;
		}
		const bool bAlongX = A.HalfW >= A.HalfD;
		const double ACenter = bAlongX ? A.X : A.Z;
		const double BCenter = bAlongX ? B.X : B.Z;
		const double AHalf = bAlongX ? A.HalfW : A.HalfD;
		const double BHalf = bAlongX ? B.HalfW : B.HalfD;
		const double Lo = ACenter < BCenter ? ACenter + AHalf : BCenter + BHalf;
		const double Hi = ACenter < BCenter ? BCenter - BHalf : ACenter - AHalf;
		if (Hi <= Lo)
		{
			return false;
		}
		Out.bAlongX = bAlongX;
		Out.Width = Hi - Lo;
		Out.HalfThickness = bAlongX ? A.HalfD : A.HalfW;
		Out.X = bAlongX ? 0.5 * (Lo + Hi) : A.X;
		Out.Z = bAlongX ? A.Z : 0.5 * (Lo + Hi);
		return true;
	}

	struct FBuilder
	{
		FAethervaleTownLayout& L;

		FAethervaleTownPart& Add(EPaint Paint, bool bCyl, double X, double Z, double HW, double HD, double Y0, double Y1, double Yaw = 0.0)
		{
			FAethervaleTownPart& P = L.Parts.AddDefaulted_GetRef();
			P.Paint = Paint;
			P.bCylinder = bCyl;
			P.X = X;
			P.Z = Z;
			P.HalfW = HW;
			P.HalfD = HD;
			P.YawDeg = Yaw;
			P.YMin = Y0;
			P.YMax = Y1;
			return P;
		}

		/** Exact footprint of C between fractions F0..F1 of its height. */
		void Body(const FAethervaleTownCollider& C, EPaint Paint, double F0 = 0.0, double F1 = 1.0)
		{
			const double H = C.YMax - C.YMin;
			FAethervaleTownPart& P = Add(Paint, C.bCircle, C.X, C.Z, C.HalfW, C.HalfD, C.YMin + H * F0, C.YMin + H * F1, C.YawDeg);
			P.ColliderId = C.Id;
			P.bBody = true;
		}

		/** A piece inside C. Offsets and sizes are fractions of C's half extents; heights are fractions of C's height. */
		FAethervaleTownPart& In(const FAethervaleTownCollider& C, EPaint Paint, double OX, double OZ, double SW, double SD, double F0, double F1, bool bCyl = false)
		{
			const double H = C.YMax - C.YMin;
			const double Rad = FMath::DegreesToRadians(C.YawDeg);
			const double Cs = FMath::Cos(Rad);
			const double Sn = FMath::Sin(Rad);
			const double LX = OX * C.HalfW;
			const double LZ = OZ * C.HalfD;
			FAethervaleTownPart& P = Add(Paint, bCyl, C.X + LX * Cs + LZ * Sn, C.Z - LX * Sn + LZ * Cs,
				SW * C.HalfW, SD * C.HalfD, C.YMin + H * F0, C.YMin + H * F1, C.YawDeg);
			P.ColliderId = C.Id;
			return P;
		}

		void Round(const FAethervaleTownCollider& C, EPaint Paint, double Scale, double F0, double F1)
		{
			In(C, Paint, 0.0, 0.0, Scale, Scale, F0, F1, true);
		}

		void Legs(const FAethervaleTownCollider& C, EPaint Paint, double Top)
		{
			const double SW = FMath::Min(0.3, 0.07 / C.HalfW);
			const double SD = FMath::Min(0.3, 0.07 / C.HalfD);
			for (int32 i = 0; i < 4; ++i)
			{
				In(C, Paint, (i & 1) ? 1.0 - SW : SW - 1.0, (i & 2) ? 1.0 - SD : SD - 1.0, SW, SD, 0.0, Top);
			}
		}

		void Span(const FAethervaleTownDoor& D, EPaint Paint, double Y0, double Y1, double Extra = 0.0)
		{
			const double Half = 0.5 * D.Width + Extra;
			Add(Paint, false, D.X, D.Z, D.bAlongX ? Half : D.HalfThickness, D.bAlongX ? D.HalfThickness : Half, Y0, Y1);
		}

		void Light(double X, double Y, double Z, double Radius)
		{
			FAethervaleTownLight& Lt = L.Lights.AddDefaulted_GetRef();
			Lt.X = X;
			Lt.Y = Y;
			Lt.Z = Z;
			Lt.RadiusMeters = Radius;
		}

		void Battlements(const FAethervaleTownCollider& C, double Step)
		{
			if (!FMath::IsNearlyZero(C.YawDeg) || C.YMax < FAethervaleKingsmarket::MinOverheadHeight)
			{
				return;
			}
			const bool bAlongX = C.HalfW >= C.HalfD;
			const double Half = bAlongX ? C.HalfW : C.HalfD;
			const double Thick = bAlongX ? C.HalfD : C.HalfW;
			const int32 Count = FMath::Max(1, FMath::FloorToInt(Half / Step));
			for (int32 i = 0; i < Count; ++i)
			{
				const double T = -Half + (2.0 * Half) * (i + 0.5) / Count;
				const double M = FMath::Min(0.6, Half / Count * 0.5);
				Add(EPaint::DarkStone, false, C.X + (bAlongX ? T : 0.0), C.Z + (bAlongX ? 0.0 : T),
					bAlongX ? M : Thick, bAlongX ? Thick : M, C.YMax, C.YMax + 0.9);
			}
		}

		void Roof(int32 Index)
		{
			const FAethervaleTownBuilding& B = L.Buildings[Index];
			const double CX = 0.5 * (B.MinX + B.MaxX);
			const double CZ = 0.5 * (B.MinZ + B.MaxZ);
			const double HW = 0.5 * (B.MaxX - B.MinX) + 0.5;
			const double HD = 0.5 * (B.MaxZ - B.MinZ) + 0.5;
			const bool bRidgeX = HW >= HD;
			const double SpanHalf = bRidgeX ? HD : HW;
			const int32 Steps = 6;
			const double Rise = FMath::Clamp(SpanHalf * 0.4, 2.0, 5.0) / Steps;
			for (int32 i = 0; i < Steps; ++i)
			{
				const double S = 1.0 - static_cast<double>(i) / Steps;
				const double Y0 = B.WallHeight + Rise * i;
				FAethervaleTownPart& P = Add(i == 0 ? EPaint::DarkTimber : AccentFor(B.Id, Index), false, CX, CZ,
					bRidgeX ? HW : HW * S, bRidgeX ? HD * S : HD, Y0, Y0 + Rise);
				P.RoofOf = Index;
			}
		}

		void Prop(const FAethervaleTownCollider& C, int32 Index)
		{
			const FString& S = C.Source;
			const EPaint Accent = AccentFor(FString(), Index);
			if (S == TEXT("city_wall"))
			{
				const int32 First = L.Parts.Num();
				Body(C, EPaint::Stone);
				Battlements(C, 3.0);
				for (int32 j = First; j < L.Parts.Num(); ++j) { L.Parts[j].bFortification = true; }
			}
			else if (S == TEXT("gate_tower"))
			{
				const int32 First = L.Parts.Num();
				Body(C, EPaint::DarkStone);
				Battlements(C, 1.3);
				Add(EPaint::Accent7, false, C.X, C.Z, 0.06, 0.06, C.YMax, C.YMax + 3.0);
				Add(EPaint::Accent7, false, C.X + 0.8, C.Z, 0.75, 0.04, C.YMax + 2.0, C.YMax + 3.0);
				for (int32 j = First; j < L.Parts.Num(); ++j) { L.Parts[j].bFortification = true; }
			}
			else if (S == TEXT("fountain"))
			{
				Body(C, EPaint::Marble, 0.0, 0.6);
				Round(C, EPaint::Water, 0.88, 0.6, 0.65);
				Round(C, EPaint::Marble, 0.16, 0.65, 1.0);
				Add(EPaint::Marble, true, C.X, C.Z, C.HalfW * 0.12, C.HalfW * 0.12, C.YMax, C.YMax + 1.2);
				Add(EPaint::Marble, true, C.X, C.Z, C.HalfW * 0.4, C.HalfW * 0.4, C.YMax + 1.2, C.YMax + 1.5);
				Add(EPaint::Water, true, C.X, C.Z, C.HalfW * 0.34, C.HalfW * 0.34, C.YMax + 1.5, C.YMax + 1.55);
				Add(EPaint::Water, true, C.X, C.Z, 0.12, 0.12, C.YMax + 1.55, C.YMax + 2.4);
			}
			else if (S == TEXT("counter"))
			{
				Body(C, EPaint::Timber, 0.0, 0.88);
				In(C, EPaint::DarkTimber, 0.0, 0.0, 1.0, 1.0, 0.88, 1.0);
			}
			else if (S == TEXT("tavern_table") || S == TEXT("alchemy_table"))
			{
				const bool bAlchemy = S == TEXT("alchemy_table");
				const double Top = bAlchemy ? 0.8 : 1.0;
				Body(C, EPaint::Timber, Top - 0.12, Top);
				Legs(C, EPaint::DarkTimber, Top - 0.12);
				if (bAlchemy)
				{
					for (int32 i = 0; i < 4; ++i)
					{
						const double R = 0.09;
						In(C, AccentFor(FString(), i * 2 + 1), -0.6 + 0.4 * i, 0.0, R / C.HalfW, R / C.HalfD, Top, 1.0, true);
					}
				}
			}
			else if (S == TEXT("bench"))
			{
				Body(C, EPaint::Timber, 0.8, 1.0);
				Legs(C, EPaint::DarkTimber, 0.8);
			}
			else if (S == TEXT("tavern_stool"))
			{
				Body(C, EPaint::Timber, 0.85, 1.0);
				Round(C, EPaint::DarkTimber, 0.35, 0.0, 0.85);
			}
			else if (S == TEXT("forge"))
			{
				Body(C, EPaint::DarkStone, 0.0, 0.4);
				In(C, EPaint::Fire, 0.0, 0.0, 0.7, 0.7, 0.4, 0.46);
				In(C, EPaint::DarkStone, 0.0, -0.75, 1.0, 0.25, 0.4, 1.0);
				L.bHasForge = true;
				L.ForgeWire = FVector(C.X, C.YMin + (C.YMax - C.YMin) * 0.46, C.Z);
			}
			else if (S == TEXT("anvil"))
			{
				Body(C, EPaint::DarkTimber, 0.0, 0.55);
				In(C, EPaint::Iron, 0.0, 0.0, 0.3, 0.25, 0.55, 0.8);
				In(C, EPaint::Iron, 0.0, 0.0, 0.9, 0.35, 0.8, 1.0);
			}
			else if (S == TEXT("bow_rack"))
			{
				Body(C, EPaint::DarkTimber, 0.0, 0.1);
				Legs(C, EPaint::DarkTimber, 0.95);
				In(C, EPaint::DarkTimber, 0.0, 0.0, 1.0, 1.0, 0.95, 1.0);
				for (int32 i = 0; i < 6; ++i)
				{
					const double T = -0.75 + 0.3 * i;
					if (C.HalfW >= C.HalfD) { In(C, EPaint::Timber, T, 0.0, 0.02, 0.2, 0.1, 0.9); }
					else { In(C, EPaint::Timber, 0.0, T, 0.2, 0.02, 0.1, 0.9); }
				}
			}
			else if (S == TEXT("market_stall"))
			{
				Body(C, EPaint::Timber, 0.0, 0.38);
				Legs(C, EPaint::DarkTimber, 0.9);
				In(C, Accent, 0.0, 0.0, 1.0, 1.0, 0.9, 1.0);
				In(C, EPaint::Cloth, -0.4, 0.0, 0.25, 0.5, 0.38, 0.48);
				In(C, AccentFor(FString(), Index + 3), 0.4, 0.0, 0.25, 0.5, 0.38, 0.46);
			}
			else if (S == TEXT("well"))
			{
				Body(C, EPaint::Stone, 0.0, 0.95);
				Round(C, EPaint::Water, 0.75, 0.95, 1.0);
				for (int32 i = -1; i <= 1; i += 2)
				{
					Add(EPaint::DarkTimber, false, C.X + i * C.HalfW * 0.8, C.Z, 0.06, 0.06, C.YMax, C.YMax + 1.4);
				}
				Add(EPaint::Accent0, false, C.X, C.Z, C.HalfW, C.HalfW * 0.7, C.YMax + 1.4, C.YMax + 1.6);
			}
			else if (S == TEXT("notice_board"))
			{
				Body(C, EPaint::Timber, 0.45, 1.0);
				In(C, EPaint::DarkTimber, -0.9, 0.0, 0.08, 0.6, 0.0, 0.45);
				In(C, EPaint::DarkTimber, 0.9, 0.0, 0.08, 0.6, 0.0, 0.45);
			}
			else if (S == TEXT("lamp_post"))
			{
				Body(C, EPaint::Glow, 0.86, 1.0);
				Round(C, EPaint::Iron, 0.45, 0.0, 0.86);
				Light(C.X, C.YMax + 0.3, C.Z, 14.0);
			}
			else if (S == TEXT("brazier"))
			{
				Body(C, EPaint::Iron, 0.65, 0.85);
				Round(C, EPaint::Iron, 0.25, 0.0, 0.65);
				Round(C, EPaint::Fire, 0.7, 0.85, 1.0);
			}
			else
			{
				Body(C, EPaint::Stone);
			}
		}
	};
}

int32 FAethervaleTownLayout::FindBuildingAt(double X, double Z) const
{
	for (int32 i = 0; i < Buildings.Num(); ++i)
	{
		if (Buildings[i].Contains(X, Z))
		{
			return i;
		}
	}
	return INDEX_NONE;
}

FString FAethervaleKingsmarket::ZoneFilePath()
{
	return AethervaleTownDetail::TerrainPath(TEXT("zone_3.json"));
}

bool FAethervaleKingsmarket::ParseColliders(const FString& Json, TArray<FAethervaleTownCollider>& OutColliders)
{
	using AethervaleTownDetail::Num;
	OutColliders.Reset();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
	if (!Root->TryGetArrayField(TEXT("colliders"), List) || !List)
	{
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Val : *List)
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Val.IsValid() || !Val->TryGetObject(Obj) || !Obj || !Obj->IsValid())
		{
			continue;
		}
		FAethervaleTownCollider C;
		FString Type;
		(*Obj)->TryGetStringField(TEXT("id"), C.Id);
		(*Obj)->TryGetStringField(TEXT("source"), C.Source);
		(*Obj)->TryGetStringField(TEXT("type"), Type);
		C.X = Num(*Obj, TEXT("x"));
		C.Z = Num(*Obj, TEXT("z"));
		C.YMin = Num(*Obj, TEXT("y_min"));
		C.YMax = Num(*Obj, TEXT("y_max"));
		if (Type == TEXT("circle"))
		{
			C.bCircle = true;
			C.HalfW = C.HalfD = Num(*Obj, TEXT("r"));
		}
		else if (Type == TEXT("obb"))
		{
			C.HalfW = Num(*Obj, TEXT("half_w"));
			C.HalfD = Num(*Obj, TEXT("half_d"));
			C.YawDeg = Num(*Obj, TEXT("yaw_deg"));
		}
		else
		{
			continue;
		}
		if (C.HalfW > 0.0 && C.HalfD > 0.0 && C.YMax > C.YMin)
		{
			OutColliders.Add(MoveTemp(C));
		}
	}
	return OutColliders.Num() > 0;
}

bool FAethervaleKingsmarket::LoadColliders(TArray<FAethervaleTownCollider>& OutColliders)
{
	OutColliders.Reset();
	FString Json;
	const FString Path = ZoneFilePath();
	return FPaths::FileExists(Path) && FFileHelper::LoadFileToString(Json, *Path) && ParseColliders(Json, OutColliders);
}

FAethervaleTownLayout FAethervaleKingsmarket::BuildLayout(const TArray<FAethervaleTownCollider>& Colliders)
{
	using namespace AethervaleTownDetail;
	FAethervaleTownLayout L;
	L.Colliders = Colliders;
	FBuilder B{ L };

	// Buildings come from wall pieces named <building>_wall_<side>[_a|_b].
	TArray<int32> OwnerOf;
	OwnerOf.Init(INDEX_NONE, Colliders.Num());
	for (int32 i = 0; i < Colliders.Num(); ++i)
	{
		const FAethervaleTownCollider& C = Colliders[i];
		const FString Id = BuildingIdOf(C.Id);
		if (Id.IsEmpty() || C.bCircle)
		{
			continue;
		}
		int32 Index = L.Buildings.IndexOfByPredicate([&Id](const FAethervaleTownBuilding& Bd) { return Bd.Id == Id; });
		if (Index == INDEX_NONE)
		{
			Index = L.Buildings.AddDefaulted();
			FAethervaleTownBuilding& Bd = L.Buildings[Index];
			Bd.Id = Id;
			Bd.Name = C.Source;
			Bd.MinX = C.X - C.HalfW;
			Bd.MaxX = C.X + C.HalfW;
			Bd.MinZ = C.Z - C.HalfD;
			Bd.MaxZ = C.Z + C.HalfD;
		}
		FAethervaleTownBuilding& Bd = L.Buildings[Index];
		Bd.MinX = FMath::Min(Bd.MinX, C.X - C.HalfW);
		Bd.MaxX = FMath::Max(Bd.MaxX, C.X + C.HalfW);
		Bd.MinZ = FMath::Min(Bd.MinZ, C.Z - C.HalfD);
		Bd.MaxZ = FMath::Max(Bd.MaxZ, C.Z + C.HalfD);
		Bd.WallHeight = FMath::Max(Bd.WallHeight, C.YMax);
		OwnerOf[i] = Index;
	}

	const FAethervaleTownCollider* Fountain = nullptr;
	const FAethervaleTownCollider* GateWest = nullptr;
	const FAethervaleTownCollider* GateEast = nullptr;
	for (int32 i = 0; i < Colliders.Num(); ++i)
	{
		const FAethervaleTownCollider& C = Colliders[i];
		if (OwnerOf[i] == INDEX_NONE)
		{
			B.Prop(C, i);
			if (C.Source == TEXT("fountain")) { Fountain = &C; }
			if (C.Id.EndsWith(TEXT("city_wall_south_west"))) { GateWest = &C; }
			if (C.Id.EndsWith(TEXT("city_wall_south_east"))) { GateEast = &C; }
			continue;
		}
		FAethervaleTownBuilding& Bd = L.Buildings[OwnerOf[i]];
		const int32 FirstWallPart = L.Parts.Num();
		B.Body(C, WallPaintFor(Bd.Id), 0.0, 0.15);
		B.In(C, WallPaintFor(Bd.Id) == EPaint::Stone ? EPaint::DarkStone : WallPaintFor(Bd.Id), 0.0, 0.0, 1.0, 1.0, 0.15, 0.94);
		B.In(C, EPaint::DarkTimber, 0.0, 0.0, 1.0, 1.0, 0.94, 1.0);
		for (int32 j = FirstWallPart; j < L.Parts.Num(); ++j)
		{
			L.Parts[j].WallOf = OwnerOf[i];
		}
		if (C.Id.EndsWith(TEXT("_a")))
		{
			const FString PairId = C.Id.LeftChop(2) + TEXT("_b");
			const FAethervaleTownCollider* Pair = Colliders.FindByPredicate([&PairId](const FAethervaleTownCollider& O) { return O.Id == PairId; });
			if (Pair && GapBetween(C, *Pair, Bd.Door))
			{
				Bd.Door.Owner = Bd.Id;
				Bd.bHasDoor = true;
			}
		}
	}

	for (int32 i = 0; i < L.Buildings.Num(); ++i)
	{
		FAethervaleTownBuilding& Bd = L.Buildings[i];
		const double CX = 0.5 * (Bd.MinX + Bd.MaxX);
		const double CZ = 0.5 * (Bd.MinZ + Bd.MaxZ);
		B.Add(EPaint::Timber, false, CX, CZ, 0.5 * (Bd.MaxX - Bd.MinX) - 0.05, 0.5 * (Bd.MaxZ - Bd.MinZ) - 0.05, 0.0, 0.05);

		// Derive the interior from the existing walls without changing any collider.
		aethervale::FInteriorBounds& Interior = Bd.Interior;
		Interior.min = { Bd.MinX, 0.05, Bd.MinZ };
		Interior.max = { Bd.MaxX, Bd.WallHeight - CeilingThickness, Bd.MaxZ };
		for (int32 c = 0; c < Colliders.Num(); ++c)
		{
			if (OwnerOf[c] != i)
			{
				continue;
			}
			const FAethervaleTownCollider& Wall = Colliders[c];
			if (Wall.HalfW >= Wall.HalfD)
			{
				if (Wall.Z < CZ) { Interior.min.z = FMath::Max(Interior.min.z, Wall.Z + Wall.HalfD); }
				else { Interior.max.z = FMath::Min(Interior.max.z, Wall.Z - Wall.HalfD); }
			}
			else
			{
				if (Wall.X < CX) { Interior.min.x = FMath::Max(Interior.min.x, Wall.X + Wall.HalfW); }
				else { Interior.max.x = FMath::Min(Interior.max.x, Wall.X - Wall.HalfW); }
			}
		}

		// One solid slab directly under the roof. Its edges reach halfway into the walls,
		// sealing the joint without changing the exterior wall faces.
		const double CeilingMinX = 0.5 * (Bd.MinX + Interior.min.x);
		const double CeilingMaxX = 0.5 * (Bd.MaxX + Interior.max.x);
		const double CeilingMinZ = 0.5 * (Bd.MinZ + Interior.min.z);
		const double CeilingMaxZ = 0.5 * (Bd.MaxZ + Interior.max.z);
		{
			FAethervaleTownPart& Ceiling = B.Add(
				Bd.Id.EndsWith(TEXT("auction_house")) ? EPaint::Plaster : EPaint::DarkTimber, false,
				0.5 * (CeilingMinX + CeilingMaxX), 0.5 * (CeilingMinZ + CeilingMaxZ),
				0.5 * (CeilingMaxX - CeilingMinX), 0.5 * (CeilingMaxZ - CeilingMinZ),
				Interior.max.y, Bd.WallHeight);
			Ceiling.CeilingOf = i;
		}

		if (Bd.WallHeight >= MinOverheadHeight + 1.0)
		{
			B.Roof(i);
			if (Bd.bHasDoor)
			{
				const int32 FirstLintel = L.Parts.Num();
				const double LintelY = FMath::Min(3.2, Bd.WallHeight - 1.0);
				B.Span(Bd.Door, AccentFor(Bd.Id, i), LintelY, LintelY + 0.8);
				B.Span(Bd.Door, WallPaintFor(Bd.Id), LintelY + 0.8, Bd.WallHeight);
				for (int32 j = FirstLintel; j < L.Parts.Num(); ++j)
				{
					L.Parts[j].WallOf = i;
				}
			}
		}
		B.Light(CX, FMath::Min(4.5, Bd.WallHeight - 0.5), CZ, FMath::Max(Bd.MaxX - Bd.MinX, Bd.MaxZ - Bd.MinZ));
	}

	if (GateWest && GateEast && GapBetween(*GateWest, *GateEast, L.Gate))
	{
		L.bHasGate = true;
		L.Gate.Owner = TEXT("gate");
		if (GateWest->YMax >= 7.0)
		{
			B.Span(L.Gate, EPaint::DarkStone, 6.0, GateWest->YMax);
			L.Parts.Last().bFortification = true;
		}
	}

	// The square fills the open ground between the fountain and the nearest building on each side.
	if (Fountain)
	{
		const double Reach = 26.0;
		L.SquareMinX = Fountain->X - Reach;
		L.SquareMaxX = Fountain->X + Reach;
		L.SquareMinZ = Fountain->Z - Reach;
		L.SquareMaxZ = Fountain->Z + Reach;
		for (const FAethervaleTownBuilding& Bd : L.Buildings)
		{
			const bool bCrossX = Bd.MinX < Fountain->X && Bd.MaxX > Fountain->X;
			const bool bNearZ = Bd.MinZ < Fountain->Z + 20.0 && Bd.MaxZ > Fountain->Z - 20.0;
			if (bNearZ && Bd.MaxX <= Fountain->X) { L.SquareMinX = FMath::Max(L.SquareMinX, Bd.MaxX); }
			if (bNearZ && Bd.MinX >= Fountain->X) { L.SquareMaxX = FMath::Min(L.SquareMaxX, Bd.MinX); }
			if (bCrossX && Bd.MaxZ <= Fountain->Z) { L.SquareMinZ = FMath::Max(L.SquareMinZ, Bd.MaxZ); }
			if (bCrossX && Bd.MinZ >= Fountain->Z) { L.SquareMaxZ = FMath::Min(L.SquareMaxZ, Bd.MinZ); }
		}
		L.bHasSquare = true;
		B.Add(EPaint::Paving, false, 0.5 * (L.SquareMinX + L.SquareMaxX), 0.5 * (L.SquareMinZ + L.SquareMaxZ),
			0.5 * (L.SquareMaxX - L.SquareMinX), 0.5 * (L.SquareMaxZ - L.SquareMinZ), 0.0, 0.03);
		B.Add(EPaint::DarkStone, true, Fountain->X, Fountain->Z, Fountain->HalfW + 2.0, Fountain->HalfW + 2.0, 0.0, 0.04);
		if (L.bHasGate && L.Gate.Z > L.SquareMaxZ)
		{
			B.Add(EPaint::Paving, false, L.Gate.X, 0.5 * (L.SquareMaxZ + L.Gate.Z), 0.5 * L.Gate.Width, 0.5 * (L.Gate.Z - L.SquareMaxZ), 0.0, 0.03);
		}
	}
	return L;
}

bool FAethervaleKingsmarket::LoadHeightmap(int32 ZoneId, aethervale::FHeightmapSampler& OutSampler)
{
	const FString Path = AethervaleTownDetail::TerrainPath(FString::Printf(TEXT("zone_%d_heightmap.r16"), ZoneId));
	if (OutSampler.LoadFromR16File(std::string(TCHAR_TO_UTF8(*Path))))
	{
		return true;
	}
	if (ZoneId != FAethervaleZones::Kingsmarket)
	{
		return false;
	}
	aethervale::HeightmapConfig Cfg;
	Cfg.water_level = -0.6;
	// 10000 * 0.001 - 10 = 0 m.
	return OutSampler.LoadFromSamples(std::vector<uint16_t>(static_cast<size_t>(Cfg.width) * Cfg.height, static_cast<uint16_t>(10000)), Cfg);
}

FTransform FAethervaleKingsmarket::PartTransform(const FAethervaleTownPart& Part)
{
	const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({ Part.X, 0.5 * (Part.YMin + Part.YMax), Part.Z });
	const double Yaw = aethervale::FAethervaleCoords::WireYawToUnrealDeg(Part.YawDeg * aethervale::FAethervaleCoords::DEG_TO_RAD);
	// Wire local Z is Unreal local X; the engine primitives are 1 m across.
	return FTransform(FRotator(0.0, Yaw, 0.0), FVector(U.x, U.y, U.z), FVector(2.0 * Part.HalfD, 2.0 * Part.HalfW, Part.YMax - Part.YMin));
}

FLinearColor FAethervaleKingsmarket::PaintColor(EAethervaleTownPaint Paint)
{
	switch (Paint)
	{
	case EAethervaleTownPaint::Stone: return FLinearColor(0.36f, 0.34f, 0.31f);
	case EAethervaleTownPaint::DarkStone: return FLinearColor(0.20f, 0.19f, 0.18f);
	case EAethervaleTownPaint::Paving: return FLinearColor(0.42f, 0.39f, 0.34f);
	case EAethervaleTownPaint::Plaster: return FLinearColor(0.72f, 0.64f, 0.50f);
	case EAethervaleTownPaint::Marble: return FLinearColor(0.78f, 0.76f, 0.70f);
	case EAethervaleTownPaint::Timber: return FLinearColor(0.36f, 0.22f, 0.11f);
	case EAethervaleTownPaint::DarkTimber: return FLinearColor(0.16f, 0.09f, 0.05f);
	case EAethervaleTownPaint::Iron: return FLinearColor(0.08f, 0.08f, 0.09f);
	case EAethervaleTownPaint::Water: return FLinearColor(0.10f, 0.35f, 0.60f);
	case EAethervaleTownPaint::Fire: return FLinearColor(1.0f, 0.35f, 0.05f);
	case EAethervaleTownPaint::Glow: return FLinearColor(1.0f, 0.80f, 0.40f);
	case EAethervaleTownPaint::Cloth: return FLinearColor(0.80f, 0.75f, 0.62f);
	case EAethervaleTownPaint::PortalGlow: return FLinearColor(0.35f, 0.80f, 0.96f);
	case EAethervaleTownPaint::Accent0: return FLinearColor(0.45f, 0.12f, 0.06f);
	case EAethervaleTownPaint::Accent1: return FLinearColor(0.18f, 0.22f, 0.30f);
	case EAethervaleTownPaint::Accent2: return FLinearColor(0.38f, 0.12f, 0.36f);
	case EAethervaleTownPaint::Accent3: return FLinearColor(0.08f, 0.32f, 0.30f);
	case EAethervaleTownPaint::Accent4: return FLinearColor(0.60f, 0.30f, 0.10f);
	case EAethervaleTownPaint::Accent5: return FLinearColor(0.50f, 0.08f, 0.08f);
	case EAethervaleTownPaint::Accent6: return FLinearColor(0.14f, 0.30f, 0.10f);
	case EAethervaleTownPaint::Accent7: return FLinearColor(0.75f, 0.55f, 0.12f);
	default: return FLinearColor(0.5f, 0.5f, 0.5f);
	}
}

const TArray<FAethervaleTownPortal>& FAethervaleKingsmarket::GetPortals()
{
	static const TArray<FAethervaleTownPortal> Portals = {
		{ TEXT("portal_z3_to_z1"), FAethervaleZones::Starter, FVector2D(-14.0, 62.0) },
		{ TEXT("portal_z3_to_z2"), FAethervaleZones::Ashenwood, FVector2D(14.0, 62.0) },
	};
	return Portals;
}

const FAethervaleTownPortal* FAethervaleKingsmarket::FindPortalNear(const FVector2D& WireXZ, double RangeMeters)
{
	for (const FAethervaleTownPortal& Portal : GetPortals())
	{
		if (aethervale::lyra::PlanarDistanceXZ(WireXZ.X, WireXZ.Y, Portal.WireXZ.X, Portal.WireXZ.Y) <= RangeMeters)
		{
			return &Portal;
		}
	}
	return nullptr;
}

const TArray<FAethervaleTownPortal>& FAethervaleKingsmarket::GetEntrances()
{
	// Server #202 PORTALS: arrival is inside the south gate, near (0, 60).
	static const TArray<FAethervaleTownPortal> Entrances = {
		{ TEXT("portal_z1_to_z3"), FAethervaleZones::Kingsmarket, FVector2D(-61.0, -52.0), FAethervaleZones::Starter },
		{ TEXT("portal_z2_to_z3"), FAethervaleZones::Kingsmarket, FVector2D(14.0, 12.0), FAethervaleZones::Ashenwood },
	};
	return Entrances;
}

const FAethervaleTownPortal* FAethervaleKingsmarket::FindEntranceNear(int32 FromZoneId, const FVector2D& WireXZ, double RangeMeters)
{
	for (const FAethervaleTownPortal& Portal : GetEntrances())
	{
		if (Portal.FromZoneId == FromZoneId
			&& aethervale::lyra::PlanarDistanceXZ(WireXZ.X, WireXZ.Y, Portal.WireXZ.X, Portal.WireXZ.Y) <= RangeMeters)
		{
			return &Portal;
		}
	}
	return nullptr;
}

const TArray<FAethervaleTownPortal>& FAethervaleKingsmarket::GetZonePortals(int32 ZoneId)
{
	static const TArray<FAethervaleTownPortal> Zone1 = []()
	{
		TArray<FAethervaleTownPortal> Out;
		Out.Add({ TEXT("portal_z1_to_z2"), FAethervaleZones::Ashenwood, FVector2D(58.0, -52.0), FAethervaleZones::Starter });
		for (const FAethervaleTownPortal& Entrance : GetEntrances())
		{
			if (Entrance.FromZoneId == FAethervaleZones::Starter) { Out.Add(Entrance); }
		}
		return Out;
	}();
	static const TArray<FAethervaleTownPortal> Zone2 = []()
	{
		TArray<FAethervaleTownPortal> Out;
		Out.Add({ TEXT("portal_z2_to_z1"), FAethervaleZones::Starter, FVector2D(-14.0, 12.0), FAethervaleZones::Ashenwood });
		for (const FAethervaleTownPortal& Entrance : GetEntrances())
		{
			if (Entrance.FromZoneId == FAethervaleZones::Ashenwood) { Out.Add(Entrance); }
		}
		return Out;
	}();
	const int32 Zone = FAethervaleZones::Resolve(ZoneId);
	if (Zone == FAethervaleZones::Kingsmarket) { return GetPortals(); }
	return Zone == FAethervaleZones::Ashenwood ? Zone2 : Zone1;
}
