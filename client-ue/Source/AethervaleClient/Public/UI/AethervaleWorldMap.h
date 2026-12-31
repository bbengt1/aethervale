#pragma once

#include "CoreMinimal.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervaleWorldMapLayout.h"
#include "Widgets/SCompoundWidget.h"

/**
 * Full-zone toggleable World Map overlay (M key, ADR-0014 Phase 13B).
 * Displays Zone 1 bounds [-100, 100], landmarks, dirt roads, player position/facing,
 * entity blips, and active quest NPC !/? markers.
 */
class AETHERVALECLIENT_API SAethervaleWorldMap : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleWorldMap) {}
		SLATE_EVENT(FSimpleDelegate, OnCloseClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void UpdateMapState(
		FVector2D InPlayerWireXZ,
		float InPlayerYawDeg,
		const TArray<FAethervaleMapBlip>& InBlips);

	void SetZoneId(int32 InZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }

	/** M19.1 item 10: Zone view (the current zone) vs World view (every zone placed in the world). */
	enum class EMapView : uint8 { Zone, World };
	void SetMapView(EMapView InView);
	EMapView GetMapView() const { return MapView; }
	void ToggleMapView();
	/** Replaces the zone list the World view draws (tests inject fake zones; default is the repository zone data). */
	void SetWorldZones(const TArray<FAethervaleWorldZone>& InZones);
	void ToggleMap();
	void SetMapOpen(bool bOpen);
	bool IsMapOpen() const { return bMapOpen; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAethervaleWalkableBordersWorldMapLinksTest;
#endif
	class SWorldMapCanvas;

	void RefreshTitle();

	int32 ActiveZoneId = 1;
	/** Unclamped zone id from the server, used to highlight the current zone on the World view. */
	int32 CurrentZoneId = 1;
	bool bMapOpen = false;
	EMapView MapView = EMapView::Zone;
	bool bWorldZonesOverridden = false;
	TSharedPtr<STextBlock> TitleBlock;
	FSimpleDelegate OnCloseClicked;
	TSharedPtr<SWorldMapCanvas> CanvasWidget;
	class SWorldOverviewCanvas;
	TSharedPtr<SWorldOverviewCanvas> WorldCanvasWidget;
	TSharedPtr<class SWidgetSwitcher> ViewSwitcher;
	TSharedPtr<STextBlock> LegendBlock;
};
