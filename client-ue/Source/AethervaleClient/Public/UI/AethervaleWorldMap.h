#pragma once

#include "CoreMinimal.h"
#include "UI/AethervaleMinimap.h"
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
	void ToggleMap();
	void SetMapOpen(bool bOpen);
	bool IsMapOpen() const { return bMapOpen; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	class SWorldMapCanvas;

	int32 ActiveZoneId = 1;
	bool bMapOpen = false;
	TSharedPtr<STextBlock> TitleBlock;
	FSimpleDelegate OnCloseClicked;
	TSharedPtr<SWorldMapCanvas> CanvasWidget;
};
