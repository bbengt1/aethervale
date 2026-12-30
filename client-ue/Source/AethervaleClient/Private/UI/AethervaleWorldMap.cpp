#include "UI/AethervaleWorldMap.h"
#include "AethervaleKingsmarket.h"

#include "UI/AethervaleWorldMapLayout.h"

#include "UI/AethervaleMinimap.h"

#include "AethervaleTerrainActor.h"
#include "Rendering/DrawElements.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/Text/STextBlock.h"

class SAethervaleWorldMap::SWorldMapCanvas : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SWorldMapCanvas) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		CachedPaths = AAethervaleTerrainActor::LoadZone1Paths(nullptr);
	}

	void SetZoneId(int32 InZoneId)
	{
		const int32 Clamped = FAethervaleZones::Resolve(InZoneId);
		if (ActiveZoneId != Clamped)
		{
			ActiveZoneId = Clamped;
			CachedPaths = AAethervaleTerrainActor::LoadZonePaths(ActiveZoneId, nullptr);
		}
	}

	void SetState(FVector2D InPlayerXZ, float InYawDeg, const TArray<FAethervaleMapBlip>& InBlips)
	{
		PlayerXZ = InPlayerXZ;
		PlayerYawDeg = InYawDeg;
		Blips = InBlips;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(600.0f, 440.0f);
	}

	virtual int32 OnPaint(
		const FPaintArgs& Args,
		const FGeometry& AllottedGeometry,
		const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements,
		int32 LayerId,
		const FWidgetStyle& InWidgetStyle,
		bool bParentEnabled) const override
	{
		const FVector2D Size = AllottedGeometry.GetLocalSize();
		const FSlateBrush* Brush = FAethervaleUITheme::WhiteBrush();
		const FVector2D ZoneMin(FAethervaleMapProjection::Zone1MinCoord, FAethervaleMapProjection::Zone1MinCoord);
		const FVector2D ZoneMax(FAethervaleMapProjection::Zone1MaxCoord, FAethervaleMapProjection::Zone1MaxCoord);

		// 1. Aged parchment-obsidian valley canvas
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform()),
			Brush,
			ESlateDrawEffect::None,
			(ActiveZoneId == 2) ? FLinearColor(0.08f, 0.10f, 0.13f, 0.98f) : FLinearColor(0.09f, 0.13f, 0.09f, 0.98f));

		// Subtle 4x4 grid lines
		++LayerId;
		const FLinearColor GridColor(0.32f, 0.36f, 0.28f, 0.24f);
		for (int32 i = 1; i < 4; ++i)
		{
			const float Frac = static_cast<float>(i) / 4.0f;
			TArray<FVector2D> HL = { FVector2D(0.0, Size.Y * Frac), FVector2D(Size.X, Size.Y * Frac) };
			TArray<FVector2D> VL = { FVector2D(Size.X * Frac, 0.0), FVector2D(Size.X * Frac, Size.Y) };
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), HL, ESlateDrawEffect::None, GridColor, true, 1.0f);
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), VL, ESlateDrawEffect::None, GridColor, true, 1.0f);
		}

		// 2. Dirt roads
		++LayerId;
		const FLinearColor RoadColor(0.58f, 0.47f, 0.31f, 0.85f);
		for (const FAethervaleTerrainPath& Path : CachedPaths)
		{
			if (Path.PointsWireXZ.Num() < 2)
			{
				continue;
			}
			TArray<FVector2D> Pts;
			Pts.Reserve(Path.PointsWireXZ.Num());
			for (const FVector2D& Pt : Path.PointsWireXZ)
			{
				Pts.Add(FAethervaleMapProjection::ProjectWorldToZoneMap(Pt, ZoneMin, ZoneMax, Size));
			}
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), Pts, ESlateDrawEffect::None, RoadColor, true, 3.0f);
		}

		// 3. Landmarks & labels
		++LayerId;
		const FSlateFontInfo LandmarkFont = FAethervaleUITheme::MakeFont(9, true);
		for (const FAethervaleMapLandmark& Lm : FAethervaleMapProjection::GetZoneLandmarks(ActiveZoneId))
		{
			const FVector2D Pos = FAethervaleMapProjection::ProjectWorldToZoneMap(Lm.WireXZ, ZoneMin, ZoneMax, Size);
			const float RadPx = FMath::Max(8.0f, Lm.RadiusMeters * static_cast<float>(Size.X / 200.0));
			const FLinearColor LmColor = Lm.bIsWater
				? FLinearColor(0.11f, 0.36f, 0.62f, 0.90f)
				: FLinearColor(0.42f, 0.33f, 0.21f, 0.55f);

			FSlateDrawElement::MakeBox(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(
					FVector2D(RadPx * 2.0f, RadPx * 1.4f),
					FSlateLayoutTransform(Pos - FVector2D(RadPx, RadPx * 0.7f))),
				Brush,
				ESlateDrawEffect::None,
				LmColor);

			FSlateDrawElement::MakeText(
				OutDrawElements,
				LayerId + 1,
				AllottedGeometry.ToPaintGeometry(FVector2D(140.0f, 18.0f), FSlateLayoutTransform(Pos + FVector2D(-38.0f, RadPx * 0.8f))),
				FText::FromString(Lm.Label),
				LandmarkFont,
				ESlateDrawEffect::None,
				FAethervaleUITheme::TextPrimary());
		}

		// 4. Live entity blips & quest markers
		LayerId += 2;
		const FSlateFontInfo MarkerFont = FAethervaleUITheme::MakeFont(12, true);
		for (const FAethervaleMapBlip& Blip : Blips)
		{
			if (!Blip.bIsAlive)
			{
				continue;
			}
			const FVector2D Pos = FAethervaleMapProjection::ProjectWorldToZoneMap(Blip.WireXZ, ZoneMin, ZoneMax, Size);
			const FLinearColor Color = FAethervaleUITheme::GetHostilityColor(Blip.EntityKind, Blip.Archetype);
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(FVector2D(7.0f, 7.0f), FSlateLayoutTransform(Pos - FVector2D(3.5f, 3.5f))),
				Brush,
				ESlateDrawEffect::None,
				Color);

			if (!Blip.QuestMarker.IsEmpty())
			{
				FSlateDrawElement::MakeText(
					OutDrawElements,
					LayerId + 1,
					AllottedGeometry.ToPaintGeometry(FVector2D(18.0f, 18.0f), FSlateLayoutTransform(Pos + FVector2D(-5.0f, -18.0f))),
					FText::FromString(Blip.QuestMarker),
					MarkerFont,
					ESlateDrawEffect::None,
					FAethervaleUITheme::GoldTrimBright());
			}
		}

		// 5. Player facing arrow
		LayerId += 2;
		const FVector2D PPos = FAethervaleMapProjection::ProjectWorldToZoneMap(PlayerXZ, ZoneMin, ZoneMax, Size);
		// Same Unreal-yaw -> north-up screen mapping as the minimap; centroid sits on the projected player position.
		TArray<FVector2D> Arrow;
		FAethervaleMapProjection::BuildPlayerArrowVertices(PPos, PlayerYawDeg, 1.25f, Arrow);
		FSlateDrawElement::MakeLines(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(),
			Arrow,
			ESlateDrawEffect::None,
			FAethervaleUITheme::GoldTrimBright(),
			true,
			2.5f);

		return LayerId;
	}

private:
	FVector2D PlayerXZ = FVector2D::ZeroVector;
	float PlayerYawDeg = 0.0f;
	TArray<FAethervaleMapBlip> Blips;
	int32 ActiveZoneId = 1;
	TArray<FAethervaleTerrainPath> CachedPaths;
};

/**
 * World view canvas (M19.1 item 10): every zone from the zone data drawn at its world placement,
 * labeled with its name, the current zone highlighted, and the player marker inside the current zone.
 */
class SAethervaleWorldMap::SWorldOverviewCanvas : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SWorldOverviewCanvas) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Zones = FAethervaleWorldMapData::GetZones();
	}

	void SetZones(const TArray<FAethervaleWorldZone>& InZones)
	{
		Zones = InZones;
	}

	void SetCurrentZoneId(int32 InZoneId)
	{
		CurrentZoneId = InZoneId;
	}

	void SetPlayer(FVector2D InPlayerXZ, float InYawDeg)
	{
		PlayerXZ = InPlayerXZ;
		PlayerYawDeg = InYawDeg;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(600.0f, 440.0f);
	}

	virtual int32 OnPaint(
		const FPaintArgs& Args,
		const FGeometry& AllottedGeometry,
		const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements,
		int32 LayerId,
		const FWidgetStyle& InWidgetStyle,
		bool bParentEnabled) const override
	{
		const FVector2D Size = AllottedGeometry.GetLocalSize();
		const FSlateBrush* Brush = FAethervaleUITheme::WhiteBrush();

		// Deep night-parchment backdrop for the whole world.
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform()),
			Brush,
			ESlateDrawEffect::None,
			FLinearColor(0.05f, 0.06f, 0.08f, 0.98f));

		const FAethervaleWorldMapLayout Layout = FAethervaleWorldMapData::BuildLayout(Zones, CurrentZoneId, Size, 28.0, &Links);
		if (Layout.Zones.Num() == 0)
		{
			FSlateDrawElement::MakeText(
				OutDrawElements,
				LayerId + 1,
				AllottedGeometry.ToPaintGeometry(FVector2D(Size.X, 20.0f), FSlateLayoutTransform(FVector2D(0.0, Size.Y * 0.5 - 10.0))),
				FText::FromString(TEXT("No zone data found (protocol/terrain/zone_<id>.json)")),
				FAethervaleUITheme::MakeFont(10, false),
				ESlateDrawEffect::None,
				FAethervaleUITheme::TextMuted());
			return LayerId + 1;
		}

		// Zone regions.
		++LayerId;
		const int32 FillLayer = LayerId;
		const int32 BorderLayer = LayerId + 1;
		const int32 LabelLayer = LayerId + 2;
		for (const FAethervaleWorldZoneRect& Rect : Layout.Zones)
		{
			const FVector2D RectSize = Rect.MaxPx - Rect.MinPx;
			const bool bRotated = Rect.CornersPx.Num() >= 2 && !FMath::IsNearlyEqual(Rect.CornersPx[0].Y, Rect.CornersPx[1].Y, 0.01);

			FLinearColor Fill = (Rect.ZoneId == 2) ? FLinearColor(0.08f, 0.10f, 0.13f, 0.98f) : FLinearColor(0.09f, 0.13f, 0.09f, 0.98f);
			if (Rect.bIsCurrentZone)
			{
				Fill = FLinearColor(
					FMath::Min(1.0f, static_cast<float>(Fill.R) + 0.16f),
					FMath::Min(1.0f, static_cast<float>(Fill.G) + 0.15f),
					FMath::Min(1.0f, static_cast<float>(Fill.B) + 0.06f),
					1.0f);
			}

			if (bRotated)
			{
				// Rotated zones: fill the axis-aligned bounds faintly; the outline shows the true shape.
				Fill.A = 0.6f;
			}
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				FillLayer,
				AllottedGeometry.ToPaintGeometry(RectSize, FSlateLayoutTransform(Rect.MinPx)),
				Brush,
				ESlateDrawEffect::None,
				Fill);

			const FLinearColor Border = Rect.bIsCurrentZone
				? FAethervaleUITheme::GoldTrimBright()
				: FAethervaleUITheme::GoldTrimMuted();
			FSlateDrawElement::MakeLines(
				OutDrawElements,
				BorderLayer,
				AllottedGeometry.ToPaintGeometry(),
				Rect.CornersPx,
				ESlateDrawEffect::None,
				Border,
				true,
				Rect.bIsCurrentZone ? 3.0f : 1.5f);

			// Zone name centered near the top of the region; "(You are here)" under it for the current zone.
			const FString Label = Rect.Label;
			// Slate text is left-aligned in its box; approximate the glyph width to center the label.
			const double LabelW = Label.Len() * 6.5;
			const double LabelBoxW = FMath::Max(LabelW * 1.3, 80.0);
			const FVector2D LabelPos(Rect.CenterPx.X - LabelBoxW * 0.5, Rect.MinPx.Y + 6.0);
			FSlateDrawElement::MakeText(
				OutDrawElements,
				LabelLayer,
				AllottedGeometry.ToPaintGeometry(FVector2D(LabelBoxW, 18.0f), FSlateLayoutTransform(LabelPos)),
				FText::FromString(Label),
				FAethervaleUITheme::MakeFont(10, true),
				ESlateDrawEffect::None,
				Rect.bIsCurrentZone ? FAethervaleUITheme::TextGold() : FAethervaleUITheme::TextPrimary());
			if (Rect.bIsCurrentZone)
			{
				FSlateDrawElement::MakeText(
					OutDrawElements,
					LabelLayer,
					AllottedGeometry.ToPaintGeometry(FVector2D(LabelBoxW, 14.0f), FSlateLayoutTransform(FVector2D(Rect.CenterPx.X - LabelBoxW * 0.5 + (LabelBoxW - 14.0 * 4.6) * 0.5, LabelPos.Y + 16.0))),
					FText::FromString(TEXT("(You are here)")),
					FAethervaleUITheme::MakeFont(8, false),
					ESlateDrawEffect::None,
					FAethervaleUITheme::GoldTrimBright());
			}
		}

		// Walkable zone border corridors from protocol/terrain/zone_links.json (ADR-0023 §8.2, #222).
		const FLinearColor CorridorColor(0.58f, 0.48f, 0.30f, 0.95f);
		for (const FAethervaleWorldLinkQuad& Link : Layout.Links)
		{
			if (Link.CornersPx.Num() >= 5)
			{
				FSlateDrawElement::MakeLines(
					OutDrawElements,
					BorderLayer,
					AllottedGeometry.ToPaintGeometry(),
					Link.CornersPx,
					ESlateDrawEffect::None,
					CorridorColor,
					true,
					1.5f);
			}
			const TArray<FVector2D> Centerline = {Link.StartPx, Link.EndPx};
			FSlateDrawElement::MakeLines(
				OutDrawElements,
				BorderLayer,
				AllottedGeometry.ToPaintGeometry(),
				Centerline,
				ESlateDrawEffect::None,
				FAethervaleUITheme::GoldTrimMuted(),
				true,
				2.0f);
		}

		// Player marker inside the current zone (with world_rotation applied, N31).
		LayerId += 3;
		FVector2D MarkerPx;
		if (FAethervaleWorldMapData::ComputePlayerMarker(Zones, Layout, CurrentZoneId, PlayerXZ, MarkerPx))
		{
			const float WorldYawDeg = FAethervaleWorldMapData::ComputePlayerMarkerYawDeg(Zones, CurrentZoneId, PlayerYawDeg);
			TArray<FVector2D> Arrow;
			FAethervaleMapProjection::BuildPlayerArrowVertices(MarkerPx, WorldYawDeg, 1.25f, Arrow);
			FSlateDrawElement::MakeLines(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(),
				Arrow,
				ESlateDrawEffect::None,
				FAethervaleUITheme::GoldTrimBright(),
				true,
				2.5f);
		}

		return LayerId;
	}

private:
	TArray<FAethervaleWorldZone> Zones;
	TArray<FAethervaleWorldLink> Links;
	int32 CurrentZoneId = 1;
	FVector2D PlayerXZ = FVector2D::ZeroVector;
	float PlayerYawDeg = 0.0f;
};

void SAethervaleWorldMap::Construct(const FArguments& InArgs)
{
	OnCloseClicked = InArgs._OnCloseClicked;
	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		FAethervaleUITheme::MakeOrnatePanel(
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.VAlign(VAlign_Center)
				[
					SAssignNew(TitleBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(13, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					.Text(FText::FromString(TEXT("AETHERVALE WORLD MAP — ZONE 1: AETHERVALE")))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0.0f, 0.0f, 4.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(8.0f, 2.0f))
					.OnClicked_Lambda([this]()
					{
						SetMapView(EMapView::Zone);
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.Text(FText::FromString(TEXT("Zone")))
						.ColorAndOpacity_Lambda([this]()
						{
							return FSlateColor(MapView == EMapView::Zone ? FAethervaleUITheme::TextGold() : FAethervaleUITheme::TextMuted());
						})
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0.0f, 0.0f, 10.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(8.0f, 2.0f))
					.OnClicked_Lambda([this]()
					{
						SetMapView(EMapView::World);
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.Text(FText::FromString(TEXT("World")))
						.ColorAndOpacity_Lambda([this]()
						{
							return FSlateColor(MapView == EMapView::World ? FAethervaleUITheme::TextGold() : FAethervaleUITheme::TextMuted());
						})
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				[
					SNew(SButton)
					.ContentPadding(FMargin(8.0f, 2.0f))
					.OnClicked_Lambda([this]()
					{
						SetMapOpen(false);
						OnCloseClicked.ExecuteIfBound();
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.Text(FText::FromString(TEXT("Close [M]")))
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
				.Padding(FMargin(1.5f))
				[
					SNew(SBox)
					.WidthOverride(600.0f)
					.HeightOverride(440.0f)
					[
						SAssignNew(ViewSwitcher, SWidgetSwitcher)
						.WidgetIndex(0)
						+ SWidgetSwitcher::Slot()
						[
							SAssignNew(CanvasWidget, SWorldMapCanvas)
						]
						+ SWidgetSwitcher::Slot()
						[
							SAssignNew(WorldCanvasWidget, SWorldOverviewCanvas)
						]
					]
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 6.0f, 0.0f, 0.0f)
			[
				SAssignNew(LegendBlock, STextBlock)
				.Font(FAethervaleUITheme::MakeFont(8, false))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
				.Text(FText::FromString(TEXT("Legend:  Gold Arrow = You  |  Green = Friendly NPC  |  Red = Hostile Mob  |  Blue = Player  |  ! / ? = Quest")))
			],
			FMargin(12.0f, 10.0f),
			FAethervaleUITheme::GoldTrimBright(),
			FAethervaleUITheme::ObsidianBg())
	];
}

void SAethervaleWorldMap::UpdateMapState(
	FVector2D InPlayerWireXZ,
	float InPlayerYawDeg,
	const TArray<FAethervaleMapBlip>& InBlips)
{
	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetState(InPlayerWireXZ, InPlayerYawDeg, InBlips);
	}
	if (WorldCanvasWidget.IsValid())
	{
		WorldCanvasWidget->SetPlayer(InPlayerWireXZ, InPlayerYawDeg);
	}
}

void SAethervaleWorldMap::ToggleMap()
{
	SetMapOpen(!bMapOpen);
}

void SAethervaleWorldMap::SetMapOpen(bool bOpen)
{
	bMapOpen = bOpen;
	SetVisibility(bMapOpen ? EVisibility::Visible : EVisibility::Collapsed);
}

FReply SAethervaleWorldMap::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}

void SAethervaleWorldMap::SetZoneId(int32 InZoneId)
{
	const int32 Clamped = FAethervaleZones::Resolve(InZoneId);
	ActiveZoneId = Clamped;
	CurrentZoneId = (InZoneId > 0) ? InZoneId : 1;
	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetZoneId(Clamped);
	}
	if (WorldCanvasWidget.IsValid())
	{
		WorldCanvasWidget->SetCurrentZoneId(CurrentZoneId);
	}
	RefreshTitle();
}

void SAethervaleWorldMap::RefreshTitle()
{
	if (!TitleBlock.IsValid())
	{
		return;
	}
	if (MapView == EMapView::World)
	{
		TitleBlock->SetText(FText::FromString(TEXT("AETHERVALE WORLD MAP — WORLD")));
		return;
	}
	const FString Title = FString::Printf(
		TEXT("AETHERVALE WORLD MAP — ZONE %d: %s"),
		ActiveZoneId,
		*FAethervaleMapProjection::GetZoneDisplayName(ActiveZoneId).ToUpper());
	TitleBlock->SetText(FText::FromString(Title));
}

void SAethervaleWorldMap::SetMapView(EMapView InView)
{
	MapView = InView;
	const bool bWorld = (MapView == EMapView::World);
	if (ViewSwitcher.IsValid())
	{
		ViewSwitcher->SetActiveWidgetIndex(bWorld ? 1 : 0);
	}
	if (bWorld && WorldCanvasWidget.IsValid())
	{
		// Pick up zone data that may have been unavailable at construction.
		if (FAethervaleWorldMapData::GetZones().Num() > 0 && !bWorldZonesOverridden)
		{
			WorldCanvasWidget->SetZones(FAethervaleWorldMapData::GetZones());
		}
		WorldCanvasWidget->SetCurrentZoneId(CurrentZoneId);
	}
	if (LegendBlock.IsValid())
	{
		LegendBlock->SetText(FText::FromString(bWorld
			? TEXT("World:  Gold outline = Your current zone  |  Gold Arrow = You  |  Use the Zone / World tabs to switch views")
			: TEXT("Legend:  Gold Arrow = You  |  Green = Friendly NPC  |  Red = Hostile Mob  |  Blue = Player  |  ! / ? = Quest")));
	}
	RefreshTitle();
}

void SAethervaleWorldMap::ToggleMapView()
{
	SetMapView(MapView == EMapView::World ? EMapView::Zone : EMapView::World);
}

void SAethervaleWorldMap::SetWorldZones(const TArray<FAethervaleWorldZone>& InZones)
{
	bWorldZonesOverridden = true;
	if (WorldCanvasWidget.IsValid())
	{
		WorldCanvasWidget->SetZones(InZones);
	}
}
