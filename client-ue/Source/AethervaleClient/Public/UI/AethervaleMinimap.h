#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

struct AETHERVALECLIENT_API FAethervaleMapBlip
{
	FVector2D WireXZ = FVector2D::ZeroVector;
	FString Label;
	FString EntityKind;   // "player", "npc", "mob"
	FString Archetype;
	FString QuestMarker;  // "", "!", "?"
	bool bIsAlive = true;
	bool bIsTargeted = false;
};

struct AETHERVALECLIENT_API FAethervaleMapLandmark
{
	FVector2D WireXZ = FVector2D::ZeroVector;
	FString Label;
	bool bIsWater = false;
	float RadiusMeters = 6.0f;
	bool bIsPortal = false;
};

/**
 * Pure C++ map projection & landmark helpers shared by SAethervaleMinimap and SAethervaleWorldMap.
 */
struct AETHERVALECLIENT_API FAethervaleMapProjection
{
	static constexpr double MinZoomMeters = 20.0;
	static constexpr double MaxZoomMeters = 100.0;
	static constexpr double DefaultZoomMeters = 48.0;
	static constexpr double Zone1MinCoord = -100.0;
	static constexpr double Zone1MaxCoord = 100.0;

	static double ClampZoomMeters(double ZoomMeters);

	/**
	 * Project a world Wire (X, Z) point into local pixel coordinates on the player-centered minimap.
	 * North is -Z (up on screen), East is +X (right on screen).
	 */
	static FVector2D ProjectWorldToMinimap(
		FVector2D TargetWireXZ,
		FVector2D PlayerWireXZ,
		double ZoomRadiusMeters,
		FVector2D CanvasSizePx,
		bool& bOutInsideBounds);

	/**
	 * Project a world Wire (X, Z) point into full-zone World Map pixel coordinates.
	 */
	static FVector2D ProjectWorldToZoneMap(
		FVector2D TargetWireXZ,
		FVector2D ZoneMinXZ,
		FVector2D ZoneMaxXZ,
		FVector2D CanvasSizePx);

	/**
	 * Clamp a minimap rectangle (top-left + size, canvas pixels) to the inner canvas bounds.
	 * Returns false when the rectangle lies fully outside or the canvas is empty, so callers skip drawing.
	 * Used so water basins (Mossy Creek, Moonlit Pond) never paint past the minimap border.
	 */
	static bool ClipMinimapRect(
		FVector2D RectMin,
		FVector2D RectSize,
		FVector2D CanvasSize,
		FVector2D& OutMin,
		FVector2D& OutSize);

	/**
	 * Unit forward direction on a north-up map (screen +X right, +Y down) for an Unreal actor yaw in degrees.
	 * UE yaw 0 faces UE +X, which is wire -Z (North, screen up); UE yaw +90 faces UE +Y = wire +X (East, screen right).
	 * Equals normalize(Project(pos + forward) - Project(pos)) for both the minimap and the world map.
	 */
	static FVector2D ComputeMinimapForwardDir(float UnrealYawDeg);

	/**
	 * Closed gold chevron (tip, left tail, notch, right tail, tip) whose vertex centroid is Anchor,
	 * pointing along ComputeMinimapForwardDir(UnrealYawDeg). Scale 1 = minimap size.
	 */
	static void BuildPlayerArrowVertices(FVector2D Anchor, float UnrealYawDeg, float Scale, TArray<FVector2D>& OutVertices);

	static const TArray<FAethervaleMapLandmark>& GetZone1Landmarks();
	static const TArray<FAethervaleMapLandmark>& GetZoneLandmarks(int32 ZoneId);
	static FString GetZoneDisplayName(int32 ZoneId);
};

class STextBlock;

/**
 * Top-right ornate WoW-style Zone 1 Minimap (ADR-0014 Phase 13B):
 * - Slate OnPaint radar with pond, starter camp, and Zone 1 dirt roads
 * - Player facing arrow, friendly NPC !/? quest markers, hostile/player blips
 * - + / - zoom controls and [M] World Map button
 */
class AETHERVALECLIENT_API SAethervaleMinimap : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleMinimap) {}
		SLATE_EVENT(FSimpleDelegate, OnToggleWorldMapClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void UpdateMapState(
		FVector2D InPlayerWireXZ,
		float InPlayerYawDeg,
		const TArray<FAethervaleMapBlip>& InBlips);

	void SetZoneId(int32 InZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }
	void SetWorldClockText(const FString& InClockText);
	const FString& GetWorldClockText() const { return LastClockText; }

	void ZoomIn();
	void ZoomOut();
	double GetZoomRadiusMeters() const { return ZoomRadiusMeters; }

private:
	class SMinimapCanvas;

	FSimpleDelegate OnToggleWorldMapClicked;
	double ZoomRadiusMeters = FAethervaleMapProjection::DefaultZoomMeters;
	FVector2D PlayerWireXZ = FVector2D::ZeroVector;
	float PlayerYawDeg = 0.0f;
	TArray<FAethervaleMapBlip> Blips;

	TSharedPtr<SMinimapCanvas> CanvasWidget;
	int32 ActiveZoneId = 1;
	FString LastClockText;
	TSharedPtr<STextBlock> ZoneTitleBlock;
	TSharedPtr<STextBlock> ClockBlock;
	TSharedPtr<STextBlock> CoordsBlock;
	TSharedPtr<STextBlock> ZoomBlock;
};
