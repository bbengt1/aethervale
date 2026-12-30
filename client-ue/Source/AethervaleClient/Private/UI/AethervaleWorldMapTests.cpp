#include "UI/AethervaleWorldMapLayout.h"

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UI/AethervaleWorldMap.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	FAethervaleWorldZone MakeZone(int32 Id, const TCHAR* Name, FVector2D Origin, bool bPlaced = true)
	{
		FAethervaleWorldZone Z;
		Z.ZoneId = Id;
		Z.Name = Name;
		Z.LocalMin = FVector2D(-100.0, -100.0);
		Z.LocalMax = FVector2D(100.0, 100.0);
		Z.WorldOrigin = Origin;
		Z.bHasWorldOrigin = bPlaced;
		return Z;
	}

	bool NearlyPx(const FVector2D& A, const FVector2D& B, double Tol = 0.01)
	{
		return FMath::Abs(A.X - B.X) <= Tol && FMath::Abs(A.Y - B.Y) <= Tol;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWorldMapLayoutTest,
	"Aethervale.UI.WorldMapLayout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWorldMapLayoutTest::RunTest(const FString& Parameters)
{
	const FVector2D Canvas(600.0, 440.0);
	TArray<FAethervaleWorldZone> Zones = {
		MakeZone(1, TEXT("Aethervale Meadow"), FVector2D(0.0, 0.0)),
		MakeZone(2, TEXT("Ashenwood Hollow"), FVector2D(240.0, 0.0)),
	};

	// Architect layout: Zone 1 at the center [0,0], Ashenwood Hollow to the east [240,0].
	// World extent: zone 1 [-100,100]^2, zone 2 [140,340] x [-100,100] => x [-100,340], z [-100,100]. Spans 440 x 200.
	const FAethervaleWorldMapLayout InZone2 = FAethervaleWorldMapData::BuildLayout(Zones, 2, Canvas);
	TestEqual(TEXT("Two zones laid out"), InZone2.Zones.Num(), 2);
	if (InZone2.Zones.Num() != 2)
	{
		return false;
	}
	TestTrue(TEXT("World min"), NearlyPx(InZone2.WorldMin, FVector2D(-100.0, -100.0)));
	TestTrue(TEXT("World max"), NearlyPx(InZone2.WorldMax, FVector2D(340.0, 100.0)));

	// Padding 28 => available 544 x 384, limited by width: scale = 544 / 440.
	const double Scale = 544.0 / 440.0;
	TestTrue(TEXT("Uniform scale fits limiting axis"), FMath::IsNearlyEqual(InZone2.PixelsPerMeter, Scale, 1e-6));

	const FAethervaleWorldZoneRect* Z1 = InZone2.FindZoneRect(1);
	const FAethervaleWorldZoneRect* Z2 = InZone2.FindZoneRect(2);
	TestNotNull(TEXT("Zone 1 rect"), Z1);
	TestNotNull(TEXT("Zone 2 rect"), Z2);
	if (!Z1 || !Z2)
	{
		return false;
	}

	// Both rects are square (200 m) and the same pixel size.
	const FVector2D S1 = Z1->MaxPx - Z1->MinPx;
	const FVector2D S2 = Z2->MaxPx - Z2->MinPx;
	TestTrue(TEXT("Zone 1 rect is square"), FMath::IsNearlyEqual(S1.X, S1.Y, 0.01));
	TestTrue(TEXT("Zone rects share a size"), NearlyPx(S1, S2));
	TestTrue(TEXT("Rect size is 200 m * scale"), FMath::IsNearlyEqual(S1.X, 200.0 * Scale, 0.01));

	// Ashenwood Hollow is east of Zone 1, on the same row.
	TestTrue(TEXT("Zone 2 is east of Zone 1"), Z2->MinPx.X > Z1->MaxPx.X);
	TestTrue(TEXT("Zone 2 is level with Zone 1"), FMath::IsNearlyEqual(Z2->CenterPx.Y, Z1->CenterPx.Y, 0.01));
	TestTrue(TEXT("Zone 1 is centered horizontally in the world extent"), Z1->CenterPx.X < Canvas.X * 0.5);

	// Everything stays inside the padded canvas.
	for (const FAethervaleWorldZoneRect& R : InZone2.Zones)
	{
		TestTrue(TEXT("Rect inside canvas padding"),
			R.MinPx.X >= 28.0 - 0.01 && R.MinPx.Y >= 28.0 - 0.01 && R.MaxPx.X <= 572.0 + 0.01 && R.MaxPx.Y <= 412.0 + 0.01);
		TestEqual(TEXT("Closed corner loop"), R.CornersPx.Num(), 5);
	}
	// Width is the limiting axis, so content touches the horizontal padding and is centered vertically.
	TestTrue(TEXT("Left touches padding"), FMath::IsNearlyEqual(Z1->MinPx.X, 28.0, 0.01));
	TestTrue(TEXT("Right touches padding"), FMath::IsNearlyEqual(Z2->MaxPx.X, 572.0, 0.01));
	TestTrue(TEXT("Vertically centered"), FMath::IsNearlyEqual(Z1->MinPx.Y, Canvas.Y - Z1->MaxPx.Y, 0.01));

	// Current-zone highlight follows the current zone id.
	TestFalse(TEXT("Zone 1 not highlighted while in Zone 2"), Z1->bIsCurrentZone);
	TestTrue(TEXT("Zone 2 highlighted while in Zone 2"), Z2->bIsCurrentZone);
	const FAethervaleWorldMapLayout InZone1 = FAethervaleWorldMapData::BuildLayout(Zones, 1, Canvas);
	TestTrue(TEXT("Zone 1 highlighted while in Zone 1"), InZone1.FindZoneRect(1)->bIsCurrentZone);
	TestFalse(TEXT("Zone 2 not highlighted while in Zone 1"), InZone1.FindZoneRect(2)->bIsCurrentZone);
	TestTrue(TEXT("Layout geometry independent of current zone"), NearlyPx(InZone1.FindZoneRect(2)->MinPx, Z2->MinPx));

	// Player marker: zone-local position mapped into the current zone's area.
	FVector2D Marker;
	TestTrue(TEXT("Marker in zone 1"), FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone1, 1, FVector2D(0.0, 0.0), Marker));
	TestTrue(TEXT("Zone 1 origin maps to Zone 1 rect center"), NearlyPx(Marker, InZone1.FindZoneRect(1)->CenterPx));

	TestTrue(TEXT("Marker in zone 2"), FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone2, 2, FVector2D(0.0, 0.0), Marker));
	TestTrue(TEXT("Zone 2 origin maps to Zone 2 rect center"), NearlyPx(Marker, Z2->CenterPx));

	// Same local position in different zones lands in different places.
	FVector2D MarkerA, MarkerB;
	FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone2, 1, FVector2D(58.0, -52.0), MarkerA);
	FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone2, 2, FVector2D(58.0, -52.0), MarkerB);
	TestFalse(TEXT("Marker depends on current zone"), NearlyPx(MarkerA, MarkerB));

	// North-east local corner of zone 2 is the rect's top-right corner.
	FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone2, 2, FVector2D(100.0, -100.0), Marker);
	TestTrue(TEXT("Local NE corner maps to rect top-right"), NearlyPx(Marker, FVector2D(Z2->MaxPx.X, Z2->MinPx.Y)));
	// South-west local corner is bottom-left.
	FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone2, 2, FVector2D(-100.0, 100.0), Marker);
	TestTrue(TEXT("Local SW corner maps to rect bottom-left"), NearlyPx(Marker, FVector2D(Z2->MinPx.X, Z2->MaxPx.Y)));

	// The Zone 1 portal to Zone 2 (58, -52) sits in the north-east part of Zone 1's rect, facing Zone 2.
	FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone1, 1, FVector2D(58.0, -52.0), Marker);
	const FAethervaleWorldZoneRect* Z1b = InZone1.FindZoneRect(1);
	TestTrue(TEXT("Portal is in NE quadrant of Zone 1 rect"), Marker.X > Z1b->CenterPx.X && Marker.Y < Z1b->CenterPx.Y);

	// Unknown current zone: no marker.
	TestFalse(TEXT("No marker for unknown zone"), FAethervaleWorldMapData::ComputePlayerMarker(Zones, InZone1, 99, FVector2D::ZeroVector, Marker));

	// Empty input.
	const FAethervaleWorldMapLayout Empty = FAethervaleWorldMapData::BuildLayout({}, 1, Canvas);
	TestEqual(TEXT("Empty zone list gives empty layout"), Empty.Zones.Num(), 0);

	// Rotation: 90 degrees turns the zone but keeps it inside the canvas.
	TArray<FAethervaleWorldZone> Rotated = Zones;
	Rotated[1].WorldRotationDeg = 90.0;
	Rotated[1].LocalMax = FVector2D(50.0, 100.0); // non-square so rotation is observable
	const FAethervaleWorldMapLayout RotLayout = FAethervaleWorldMapData::BuildLayout(Rotated, 2, Canvas);
	const FAethervaleWorldZoneRect* RZ2 = RotLayout.FindZoneRect(2);
	TestNotNull(TEXT("Rotated zone rect"), RZ2);
	if (RZ2)
	{
		const FVector2D RS = RZ2->MaxPx - RZ2->MinPx;
		// Local extent is 150 m wide (X) by 200 m deep (Z); rotated 90 degrees it is 200 m wide by 150 m tall.
		TestTrue(TEXT("90 degree rotation swaps width and height"), FMath::IsNearlyEqual(RS.X / RS.Y, 200.0 / 150.0, 0.01));
	}

	// DPI / UI scale: layout is in canvas-local units, so scaling the canvas scales the result linearly.
	const FAethervaleWorldMapLayout Big = FAethervaleWorldMapData::BuildLayout(Zones, 2, Canvas * 2.0, 56.0);
	TestTrue(TEXT("Doubling canvas and padding doubles pixel scale"), FMath::IsNearlyEqual(Big.PixelsPerMeter, InZone2.PixelsPerMeter * 2.0, 1e-6));
	TestTrue(TEXT("Doubling canvas doubles rect position"), NearlyPx(Big.FindZoneRect(2)->MinPx, Z2->MinPx * 2.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWorldMapDataDrivenTest,
	"Aethervale.UI.WorldMapDataDriven",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWorldMapDataDrivenTest::RunTest(const FString& Parameters)
{
	// File name filter.
	int32 Id = 0;
	TestTrue(TEXT("zone_3.json matches"), FAethervaleWorldMapData::ParseZoneFileName(TEXT("zone_3.json"), Id) && Id == 3);
	TestTrue(TEXT("zone_12.json matches"), FAethervaleWorldMapData::ParseZoneFileName(TEXT("zone_12.json"), Id) && Id == 12);
	TestFalse(TEXT("heightmap excluded"), FAethervaleWorldMapData::ParseZoneFileName(TEXT("zone_1_heightmap.json"), Id));
	TestFalse(TEXT("tiles excluded"), FAethervaleWorldMapData::ParseZoneFileName(TEXT("zone_2_tiles.json"), Id));
	TestFalse(TEXT("other files excluded"), FAethervaleWorldMapData::ParseZoneFileName(TEXT("world.json"), Id));

	// Parsing optional placement fields.
	FAethervaleWorldZone Parsed;
	TestTrue(TEXT("Parse array origin"), FAethervaleWorldMapData::ParseZoneJson(
		TEXT("{\"zone_id\": 2, \"name\": \"Ashenwood Hollow\", \"world_origin\": [240.0, -240.0], \"world_rotation\": 15.0, \"bounds\": {\"min_x\": -100, \"max_x\": 100, \"min_z\": -100, \"max_z\": 100}}"), 0, Parsed));
	TestTrue(TEXT("Origin read"), Parsed.bHasWorldOrigin && NearlyPx(Parsed.WorldOrigin, FVector2D(240.0, -240.0)));
	TestTrue(TEXT("Rotation read"), FMath::IsNearlyEqual(Parsed.WorldRotationDeg, 15.0));
	TestEqual(TEXT("Name read"), Parsed.Name, FString(TEXT("Ashenwood Hollow")));

	TestTrue(TEXT("Parse without origin"), FAethervaleWorldMapData::ParseZoneJson(
		TEXT("{\"name\": \"Old Zone\", \"bounds\": {\"min_x\": -50, \"max_x\": 50, \"min_z\": -50, \"max_z\": 50}}"), 7, Parsed));
	TestFalse(TEXT("Missing origin flagged"), Parsed.bHasWorldOrigin);
	TestEqual(TEXT("Fallback id from file name"), Parsed.ZoneId, 7);
	TestTrue(TEXT("Bounds read"), NearlyPx(Parsed.LocalMin, FVector2D(-50.0, -50.0)));

	TestTrue(TEXT("Parse object origin"), FAethervaleWorldMapData::ParseZoneJson(
		TEXT("{\"zone_id\": 4, \"world_origin\": {\"x\": 5, \"z\": 6}, \"bounds\": {\"min_x\": -1, \"max_x\": 1, \"min_z\": -1, \"max_z\": 1}}"), 0, Parsed));
	TestTrue(TEXT("Object origin read"), Parsed.bHasWorldOrigin && NearlyPx(Parsed.WorldOrigin, FVector2D(5.0, 6.0)));
	TestEqual(TEXT("Missing name gets default"), Parsed.Name, FString(TEXT("Zone 4")));

	TestFalse(TEXT("Invalid JSON rejected"), FAethervaleWorldMapData::ParseZoneJson(TEXT("{not json"), 1, Parsed));
	TestTrue(TEXT("Unknown fields ignored (e.g. colliders)"), FAethervaleWorldMapData::ParseZoneJson(
		TEXT("{\"zone_id\": 1, \"colliders\": [{\"kind\": \"box\"}], \"bounds\": {\"min_x\": -100, \"max_x\": 100, \"min_z\": -100, \"max_z\": 100}}"), 1, Parsed));

	// Repository data: both shipped zones load with their placement.
	const FString TerrainDir = FAethervaleWorldMapData::FindTerrainDirectory();
	TestFalse(TEXT("protocol/terrain found"), TerrainDir.IsEmpty());
	const TArray<FAethervaleWorldZone> RepoZones = FAethervaleWorldMapData::LoadZonesFromDirectory(TerrainDir);
	TestTrue(TEXT("At least Zone 1 and Zone 2 load from data"), RepoZones.Num() >= 2);
	const FAethervaleWorldZone* R1 = RepoZones.FindByPredicate([](const FAethervaleWorldZone& Z) { return Z.ZoneId == 1; });
	const FAethervaleWorldZone* R2 = RepoZones.FindByPredicate([](const FAethervaleWorldZone& Z) { return Z.ZoneId == 2; });
	TestNotNull(TEXT("Zone 1 loaded"), R1);
	TestNotNull(TEXT("Zone 2 loaded"), R2);
	if (R1 && R2)
	{
		TestTrue(TEXT("Zone 1 has world_origin in data"), R1->bHasWorldOrigin);
		TestTrue(TEXT("Zone 2 has world_origin in data"), R2->bHasWorldOrigin);
		TestEqual(TEXT("Zone 1 labeled with the client UI name"), R1->Name, FString(TEXT("Aethervale Meadow")));
		TestEqual(TEXT("Zone 2 data name"), R2->Name, FString(TEXT("Ashenwood Hollow")));
		FVector2D A0, A1, B0, B1;
		R1->GetWorldBounds(A0, A1);
		R2->GetWorldBounds(B0, B1);
		const bool bOverlap = A0.X < B1.X && B0.X < A1.X && A0.Y < B1.Y && B0.Y < A1.Y;
		TestFalse(TEXT("Shipped zones do not overlap on the world map"), bOverlap);
	}

	// Kingsmarket (Zone 3, #197) ships with world_origin [120, -240]: north of the Meadow, between it and Ashenwood.
	const FAethervaleWorldZone* R3 = RepoZones.FindByPredicate([](const FAethervaleWorldZone& Z) { return Z.ZoneId == 3; });
	if (R1 && R2 && R3)
	{
		TestTrue(TEXT("Kingsmarket has world_origin in data"), R3->bHasWorldOrigin);
		const FAethervaleWorldMapLayout RepoLayout = FAethervaleWorldMapData::BuildLayout(RepoZones, 1, FVector2D(600.0, 440.0));
		const FAethervaleWorldZoneRect* M = RepoLayout.FindZoneRect(1);
		const FAethervaleWorldZoneRect* A = RepoLayout.FindZoneRect(2);
		const FAethervaleWorldZoneRect* K = RepoLayout.FindZoneRect(3);
		if (M && A && K)
		{
			TestTrue(TEXT("Ashenwood is east of the Meadow"), A->MinPx.X > M->MaxPx.X);
			TestTrue(TEXT("Kingsmarket is north of the Meadow"), K->MaxPx.Y < M->MinPx.Y);
			TestTrue(TEXT("Kingsmarket sits between the Meadow and Ashenwood"), K->CenterPx.X > M->CenterPx.X && K->CenterPx.X < A->CenterPx.X);
		}
	}

	// A fake extra zone (id 99) dropped into the directory appears automatically, with no code change.
	const FString TempDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("WorldMapDataDrivenTest")));
	IFileManager::Get().DeleteDirectory(*TempDir, false, true);
	IFileManager::Get().MakeDirectory(*TempDir, true);
	for (const FAethervaleWorldZone& Z : RepoZones)
	{
		const FString Src = FPaths::Combine(TerrainDir, FString::Printf(TEXT("zone_%d.json"), Z.ZoneId));
		FString Json;
		if (FFileHelper::LoadFileToString(Json, *Src))
		{
			FFileHelper::SaveStringToFile(Json, *FPaths::Combine(TempDir, FString::Printf(TEXT("zone_%d.json"), Z.ZoneId)));
		}
	}
	// Copy a heightmap descriptor too; it must not be mistaken for a zone.
	FFileHelper::SaveStringToFile(TEXT("{\"zone_id\": 1}"), *FPaths::Combine(TempDir, TEXT("zone_1_heightmap.json")));
	FFileHelper::SaveStringToFile(
		TEXT("{\"schema_version\": 2, \"zone_id\": 99, \"name\": \"Test City\", \"world_origin\": [0.0, -600.0], \"bounds\": {\"min_x\": -150, \"max_x\": 150, \"min_z\": -150, \"max_z\": 150}}"),
		*FPaths::Combine(TempDir, TEXT("zone_99.json")));

	const TArray<FAethervaleWorldZone> WithCity = FAethervaleWorldMapData::LoadZonesFromDirectory(TempDir);
	TestEqual(TEXT("Third zone file adds a third zone"), WithCity.Num(), RepoZones.Num() + 1);
	const FAethervaleWorldMapLayout CityLayout = FAethervaleWorldMapData::BuildLayout(WithCity, 99, FVector2D(600.0, 440.0));
	const FAethervaleWorldZoneRect* City = CityLayout.FindZoneRect(99);
	TestNotNull(TEXT("Third zone appears in the layout"), City);
	if (City)
	{
		TestEqual(TEXT("Third zone labeled from its data"), City->Label, FString(TEXT("Test City")));
		TestTrue(TEXT("Third zone highlighted when current"), City->bIsCurrentZone);
		const FAethervaleWorldZoneRect* First = CityLayout.FindZoneRect(1);
		if (First)
		{
			TestTrue(TEXT("Third zone placed north of Zone 1 per its world_origin"), City->MaxPx.Y < First->MinPx.Y);
			TestTrue(TEXT("Third zone centered over Zone 1"), FMath::IsNearlyEqual(City->CenterPx.X, First->CenterPx.X, 0.01));
			const FVector2D CitySize = City->MaxPx - City->MinPx;
			const FVector2D FirstSize = First->MaxPx - First->MinPx;
			TestTrue(TEXT("City rect is 1.5x Zone 1 (300 m vs 200 m)"), FMath::IsNearlyEqual(CitySize.X, FirstSize.X * 1.5, 0.01));
		}
		FVector2D Marker;
		TestTrue(TEXT("Marker works in the third zone"), FAethervaleWorldMapData::ComputePlayerMarker(WithCity, CityLayout, 99, FVector2D(0.0, 0.0), Marker));
		TestTrue(TEXT("Marker at third zone center"), NearlyPx(Marker, City->CenterPx));
	}

	// A zone without world_origin is auto-placed east of the placed zones and still appears.
	FFileHelper::SaveStringToFile(
		TEXT("{\"zone_id\": 98, \"name\": \"Unplaced Zone\", \"bounds\": {\"min_x\": -100, \"max_x\": 100, \"min_z\": -100, \"max_z\": 100}}"),
		*FPaths::Combine(TempDir, TEXT("zone_98.json")));
	const TArray<FAethervaleWorldZone> WithUnplaced = FAethervaleWorldMapData::LoadZonesFromDirectory(TempDir);
	TestEqual(TEXT("Unplaced zone still loads"), WithUnplaced.Num(), WithCity.Num() + 1);
	const FAethervaleWorldMapLayout UnplacedLayout = FAethervaleWorldMapData::BuildLayout(WithUnplaced, 1, FVector2D(600.0, 440.0));
	const FAethervaleWorldZoneRect* U4 = UnplacedLayout.FindZoneRect(98);
	const FAethervaleWorldZoneRect* U2 = UnplacedLayout.FindZoneRect(2);
	TestNotNull(TEXT("Unplaced zone appears"), U4);
	if (U4 && U2)
	{
		TestTrue(TEXT("Unplaced zone auto-placed east of Zone 2"), U4->MinPx.X > U2->MaxPx.X);
	}
	IFileManager::Get().DeleteDirectory(*TempDir, false, true);

	// Widget view switching.
	TSharedRef<SAethervaleWorldMap> Map = SNew(SAethervaleWorldMap);
	TestTrue(TEXT("Map starts in Zone view"), Map->GetMapView() == SAethervaleWorldMap::EMapView::Zone);
	Map->SetMapView(SAethervaleWorldMap::EMapView::World);
	TestTrue(TEXT("Switches to World view"), Map->GetMapView() == SAethervaleWorldMap::EMapView::World);
	Map->ToggleMapView();
	TestTrue(TEXT("Toggle returns to Zone view"), Map->GetMapView() == SAethervaleWorldMap::EMapView::Zone);
	Map->SetWorldZones(WithCity);
	Map->SetZoneId(2);
	Map->SetMapView(SAethervaleWorldMap::EMapView::World);
	TestTrue(TEXT("World view survives zone change"), Map->GetMapView() == SAethervaleWorldMap::EMapView::World);
	Map->SetMapOpen(true);
	TestTrue(TEXT("Map opens"), Map->IsMapOpen());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
