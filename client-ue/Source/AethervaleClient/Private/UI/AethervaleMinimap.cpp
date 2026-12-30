#include "UI/AethervaleMinimap.h"
#include "AethervaleKingsmarket.h"

#include "AethervaleTerrainActor.h"
#include "Layout/Clipping.h"
#include "Rendering/DrawElements.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

double FAethervaleMapProjection::ClampZoomMeters(double ZoomMeters)
{
	return FMath::Clamp(ZoomMeters, MinZoomMeters, MaxZoomMeters);
}

bool FAethervaleMapProjection::ClipMinimapRect(
	FVector2D RectMin,
	FVector2D RectSize,
	FVector2D CanvasSize,
	FVector2D& OutMin,
	FVector2D& OutSize)
{
	OutMin = FVector2D::ZeroVector;
	OutSize = FVector2D::ZeroVector;
	if (CanvasSize.X <= 0.0 || CanvasSize.Y <= 0.0 || RectSize.X <= 0.0 || RectSize.Y <= 0.0)
	{
		return false;
	}

	const double MinX = FMath::Clamp(RectMin.X, 0.0, CanvasSize.X);
	const double MinY = FMath::Clamp(RectMin.Y, 0.0, CanvasSize.Y);
	const double MaxX = FMath::Clamp(RectMin.X + RectSize.X, 0.0, CanvasSize.X);
	const double MaxY = FMath::Clamp(RectMin.Y + RectSize.Y, 0.0, CanvasSize.Y);
	if (MaxX - MinX <= KINDA_SMALL_NUMBER || MaxY - MinY <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	OutMin = FVector2D(MinX, MinY);
	OutSize = FVector2D(MaxX - MinX, MaxY - MinY);
	return true;
}

FVector2D FAethervaleMapProjection::ComputeMinimapForwardDir(float UnrealYawDeg)
{
	const float Rad = FMath::DegreesToRadians(UnrealYawDeg);
	// Wire delta for a UE forward (cos yaw, sin yaw): wire.x = UE.y = sin yaw, wire.z = -UE.x = -cos yaw.
	// Map screen: +wire.x -> right, +wire.z -> down.
	return FVector2D(FMath::Sin(Rad), -FMath::Cos(Rad));
}

void FAethervaleMapProjection::BuildPlayerArrowVertices(
	FVector2D Anchor,
	float UnrealYawDeg,
	float Scale,
	TArray<FVector2D>& OutVertices)
{
	const FVector2D Fwd = ComputeMinimapForwardDir(UnrealYawDeg);
	const FVector2D Right(-Fwd.Y, Fwd.X);
	const float S = FMath::Max(Scale, 0.1f);

	// Offsets along forward: tip +8, tails -5, notch -2.5. Centroid along forward = (8 - 5 - 2.5 - 5) / 4 = -1.125.
	// Shift forward by +1.125 so the centroid, not the bounding box, sits on the player anchor.
	constexpr float CentroidShift = 1.125f;
	const FVector2D Tip = Anchor + Fwd * ((8.0f + CentroidShift) * S);
	const FVector2D LeftTail = Anchor + Fwd * ((-5.0f + CentroidShift) * S) + Right * (5.0f * S);
	const FVector2D Notch = Anchor + Fwd * ((-2.5f + CentroidShift) * S);
	const FVector2D RightTail = Anchor + Fwd * ((-5.0f + CentroidShift) * S) - Right * (5.0f * S);

	OutVertices.Reset();
	OutVertices.Add(Tip);
	OutVertices.Add(LeftTail);
	OutVertices.Add(Notch);
	OutVertices.Add(RightTail);
	OutVertices.Add(Tip);
}

FVector2D FAethervaleMapProjection::ProjectWorldToMinimap(
	FVector2D TargetWireXZ,
	FVector2D PlayerWireXZ,
	double ZoomRadiusMeters,
	FVector2D CanvasSizePx,
	bool& bOutInsideBounds)
{
	const double SafeRadius = ClampZoomMeters(ZoomRadiusMeters);
	const FVector2D Delta = TargetWireXZ - PlayerWireXZ;
	const FVector2D Half = CanvasSizePx * 0.5;
	// +X is East (right), +Z is South (down), -Z is North (up).
	const double NormX = Delta.X / SafeRadius;
	const double NormY = Delta.Y / SafeRadius;
	bOutInsideBounds = (FMath::Abs(NormX) <= 0.96 && FMath::Abs(NormY) <= 0.96);

	const double ClampedX = FMath::Clamp(NormX, -0.94, 0.94);
	const double ClampedY = FMath::Clamp(NormY, -0.94, 0.94);
	return FVector2D(Half.X + ClampedX * Half.X, Half.Y + ClampedY * Half.Y);
}

FVector2D FAethervaleMapProjection::ProjectWorldToZoneMap(
	FVector2D TargetWireXZ,
	FVector2D ZoneMinXZ,
	FVector2D ZoneMaxXZ,
	FVector2D CanvasSizePx)
{
	const double SpanX = FMath::Max(1.0, ZoneMaxXZ.X - ZoneMinXZ.X);
	const double SpanZ = FMath::Max(1.0, ZoneMaxXZ.Y - ZoneMinXZ.Y);
	const double U = FMath::Clamp((TargetWireXZ.X - ZoneMinXZ.X) / SpanX, 0.0, 1.0);
	const double V = FMath::Clamp((TargetWireXZ.Y - ZoneMinXZ.Y) / SpanZ, 0.0, 1.0);
	return FVector2D(U * CanvasSizePx.X, V * CanvasSizePx.Y);
}

const TArray<FAethervaleMapLandmark>& FAethervaleMapProjection::GetZone1Landmarks()
{
	static const TArray<FAethervaleMapLandmark> Landmarks = {
		{ FVector2D(0.0, 0.0), TEXT("Starter Camp"), false, 7.0f },
		{ FVector2D(-22.0, 8.0), TEXT("Moonlit Pond"), true, 11.0f },
		{ FVector2D(8.0, -8.0), TEXT("Training Grounds"), false, 4.5f },
		{ FVector2D(20.0, -20.0), TEXT("Wolf Woods NE"), false, 6.0f },
		{ FVector2D(-22.0, -18.0), TEXT("Wolf Woods NW"), false, 6.0f },
		{ FVector2D(-28.0, 22.0), TEXT("Boar Ridge"), false, 6.0f, false },
		{ FVector2D(15.0, 24.0), TEXT("South Glade"), false, 6.0f, false },
		{ FVector2D(58.0, -52.0), TEXT("Runestone Portal"), false, 5.0f, true },
	};
	return Landmarks;
}

const TArray<FAethervaleMapLandmark>& FAethervaleMapProjection::GetZoneLandmarks(int32 ZoneId)
{
	if (ZoneId == 2)
	{
		static const TArray<FAethervaleMapLandmark> Zone2Landmarks = {
			{ FVector2D(0.0, 0.0), TEXT("Ashenwood Sanctuary"), false, 8.0f, false },
			{ FVector2D(0.0, -58.0), TEXT("Northern Ruins"), false, 11.0f, false },
			{ FVector2D(-42.0, -12.0), TEXT("Mossy Creek"), true, 12.0f, false },
			{ FVector2D(-14.0, 12.0), TEXT("Runestone Portal"), false, 5.0f, true },
		};
		return Zone2Landmarks;
	}
	if (ZoneId == FAethervaleZones::Kingsmarket)
	{
		// Buildings come from the same colliders as the 3D town.
		static const TArray<FAethervaleMapLandmark> Zone3Landmarks = []()
		{
			TArray<FAethervaleMapLandmark> Out;
			TArray<FAethervaleTownCollider> Colliders;
			FAethervaleKingsmarket::LoadColliders(Colliders);
			const FAethervaleTownLayout Town = FAethervaleKingsmarket::BuildLayout(Colliders);
			Out.Add({ FVector2D(0.0, 0.0), TEXT("Market Square"), false, 12.0f, false });
			for (const FAethervaleTownBuilding& Bd : Town.Buildings)
			{
				FString Label = Bd.Name.IsEmpty() ? Bd.Id : Bd.Name;
				Label.RemoveFromStart(TEXT("Kingsmarket "));
				Out.Add({ FVector2D(0.5 * (Bd.MinX + Bd.MaxX), 0.5 * (Bd.MinZ + Bd.MaxZ)), Label, false,
					static_cast<float>(0.5 * FMath::Min(Bd.MaxX - Bd.MinX, Bd.MaxZ - Bd.MinZ)), false });
			}
			if (Town.bHasGate)
			{
				Out.Add({ FVector2D(Town.Gate.X, Town.Gate.Z), TEXT("Main Gate"), false, 4.0f, false });
			}
			for (const FAethervaleTownPortal& Portal : FAethervaleKingsmarket::GetPortals())
			{
				Out.Add({ Portal.WireXZ, TEXT("Portal"), false, 5.0f, true });
			}
			return Out;
		}();
		return Zone3Landmarks;
	}
	return GetZone1Landmarks();
}

FString FAethervaleMapProjection::GetZoneDisplayName(int32 ZoneId)
{
	if (ZoneId == FAethervaleZones::Kingsmarket)
	{
		return TEXT("Kingsmarket");
	}
	return (ZoneId == 2) ? TEXT("Ashenwood Hollow") : TEXT("Aethervale Meadow");
}

class SAethervaleMinimap::SMinimapCanvas : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SMinimapCanvas) {}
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

	void SetState(FVector2D InPlayerXZ, float InYawDeg, double InZoomMeters, const TArray<FAethervaleMapBlip>& InBlips)
	{
		PlayerXZ = InPlayerXZ;
		PlayerYawDeg = InYawDeg;
		ZoomMeters = InZoomMeters;
		Blips = InBlips;
	}

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		return FVector2D(180.0f, 180.0f);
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

		// Keep every map element (water basins especially) inside the minimap canvas.
		OutDrawElements.PushClip(FSlateClippingZone(AllottedGeometry));

		// 1. Twilight meadow terrain backdrop
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform()),
			Brush,
			ESlateDrawEffect::None,
			(ActiveZoneId == 2) ? FLinearColor(0.07f, 0.10f, 0.12f, 0.96f) : FLinearColor(0.08f, 0.14f, 0.09f, 0.96f));

		// Subtle radar crosshair grid
		++LayerId;
		const FLinearColor GridColor(0.28f, 0.34f, 0.28f, 0.30f);
		TArray<FVector2D> HLine = { FVector2D(0.0, Size.Y * 0.5), FVector2D(Size.X, Size.Y * 0.5) };
		TArray<FVector2D> VLine = { FVector2D(Size.X * 0.5, 0.0), FVector2D(Size.X * 0.5, Size.Y) };
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), HLine, ESlateDrawEffect::None, GridColor, true, 1.0f);
		FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), VLine, ESlateDrawEffect::None, GridColor, true, 1.0f);

		// 2. Pond & Starter Camp landmarks
		++LayerId;
		const double PxPerMeter = (Size.X * 0.5) / FAethervaleMapProjection::ClampZoomMeters(ZoomMeters);
		for (const FAethervaleMapLandmark& Lm : FAethervaleMapProjection::GetZoneLandmarks(ActiveZoneId))
		{
			bool bInBounds = false;
			const FVector2D Pos = FAethervaleMapProjection::ProjectWorldToMinimap(Lm.WireXZ, PlayerXZ, ZoomMeters, Size, bInBounds);
			if (!bInBounds && !Lm.bIsWater)
			{
				continue;
			}
			const float RadPx = FMath::Clamp(static_cast<float>(Lm.RadiusMeters * PxPerMeter), 4.0f, 44.0f);
			if (Lm.bIsWater)
			{
				FVector2D ClippedMin = FVector2D::ZeroVector;
				FVector2D ClippedSize = FVector2D::ZeroVector;
				if (FAethervaleMapProjection::ClipMinimapRect(
						Pos - FVector2D(RadPx, RadPx * 0.75f),
						FVector2D(RadPx * 2.0f, RadPx * 1.5f),
						Size,
						ClippedMin,
						ClippedSize))
				{
					FSlateDrawElement::MakeBox(
						OutDrawElements,
						LayerId,
						AllottedGeometry.ToPaintGeometry(ClippedSize, FSlateLayoutTransform(ClippedMin)),
						Brush,
						ESlateDrawEffect::None,
						FLinearColor(0.11f, 0.34f, 0.58f, 0.88f));
				}
			}
			else if (Lm.bIsPortal)
			{
				FSlateDrawElement::MakeBox(
					OutDrawElements,
					LayerId,
					AllottedGeometry.ToPaintGeometry(
						FVector2D(10.0f, 10.0f),
						FSlateLayoutTransform(Pos - FVector2D(5.0f, 5.0f))),
					Brush,
					ESlateDrawEffect::None,
					FLinearColor(0.22f, 0.92f, 0.84f, 0.95f));
			}
			else if (Lm.Label == TEXT("Starter Camp") || Lm.Label == TEXT("Ashenwood Sanctuary") || ActiveZoneId == FAethervaleZones::Kingsmarket)
			{
				FSlateDrawElement::MakeBox(
					OutDrawElements,
					LayerId,
					AllottedGeometry.ToPaintGeometry(
						FVector2D(RadPx * 2.0f, RadPx * 2.0f),
						FSlateLayoutTransform(Pos - FVector2D(RadPx, RadPx))),
					Brush,
					ESlateDrawEffect::None,
					FLinearColor(0.36f, 0.28f, 0.18f, 0.65f));
			}
		}

		// 3. Zone 1 dirt roads
		++LayerId;
		const FLinearColor RoadColor(0.54f, 0.44f, 0.30f, 0.75f);
		for (const FAethervaleTerrainPath& Path : CachedPaths)
		{
			if (Path.PointsWireXZ.Num() < 2)
			{
				continue;
			}
			TArray<FVector2D> ScreenPts;
			ScreenPts.Reserve(Path.PointsWireXZ.Num());
			for (const FVector2D& Pt : Path.PointsWireXZ)
			{
				bool bDummy = false;
				ScreenPts.Add(FAethervaleMapProjection::ProjectWorldToMinimap(Pt, PlayerXZ, ZoomMeters, Size, bDummy));
			}
			FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), ScreenPts, ESlateDrawEffect::None, RoadColor, true, 2.2f);
		}

		// 4. Entity blips & !/? quest markers
		++LayerId;
		const FSlateFontInfo MarkerFont = FAethervaleUITheme::MakeFont(10, true);
		for (const FAethervaleMapBlip& Blip : Blips)
		{
			if (!Blip.bIsAlive)
			{
				continue;
			}
			bool bInBounds = false;
			const FVector2D Pos = FAethervaleMapProjection::ProjectWorldToMinimap(Blip.WireXZ, PlayerXZ, ZoomMeters, Size, bInBounds);
			if (!bInBounds && Blip.QuestMarker.IsEmpty())
			{
				continue;
			}

			const FLinearColor Color = Blip.bIsTargeted
				? FAethervaleUITheme::GoldTrimBright()
				: FAethervaleUITheme::GetHostilityColor(Blip.EntityKind, Blip.Archetype);

			const float BlipSize = Blip.bIsTargeted ? 7.0f : 5.5f;
			FSlateDrawElement::MakeBox(
				OutDrawElements,
				LayerId,
				AllottedGeometry.ToPaintGeometry(
					FVector2D(BlipSize, BlipSize),
					FSlateLayoutTransform(Pos - FVector2D(BlipSize * 0.5f, BlipSize * 0.5f))),
				Brush,
				ESlateDrawEffect::None,
				Color);

			if (!Blip.QuestMarker.IsEmpty())
			{
				FSlateDrawElement::MakeText(
					OutDrawElements,
					LayerId + 1,
					AllottedGeometry.ToPaintGeometry(FVector2D(16.0f, 16.0f), FSlateLayoutTransform(Pos + FVector2D(-4.0f, -15.0f))),
					FText::FromString(Blip.QuestMarker),
					MarkerFont,
					ESlateDrawEffect::None,
					FAethervaleUITheme::GoldTrimBright());
			}
		}

		// 5. Centered Player Facing Arrow (gold chevron)
		LayerId += 2;
		const FVector2D Center = Size * 0.5f;
		// PlayerYawDeg is the Unreal actor yaw. UE yaw 0 faces North (screen up), not East.
		TArray<FVector2D> Arrow;
		FAethervaleMapProjection::BuildPlayerArrowVertices(Center, PlayerYawDeg, 1.0f, Arrow);
		FSlateDrawElement::MakeLines(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(),
			Arrow,
			ESlateDrawEffect::None,
			FAethervaleUITheme::GoldTrimBright(),
			true,
			2.0f);

		// Cardinal 'N' badge at top-center
		++LayerId;
		FSlateDrawElement::MakeText(
			OutDrawElements,
			LayerId,
			AllottedGeometry.ToPaintGeometry(FVector2D(16.0f, 14.0f), FSlateLayoutTransform(FVector2D(Size.X * 0.5f - 4.0f, 2.0f))),
			FText::FromString(TEXT("N")),
			FAethervaleUITheme::MakeFont(8, true),
			ESlateDrawEffect::None,
			FAethervaleUITheme::TextGold());

		OutDrawElements.PopClip();
		return LayerId;
	}

private:
	FVector2D PlayerXZ = FVector2D::ZeroVector;
	float PlayerYawDeg = 0.0f;
	double ZoomMeters = FAethervaleMapProjection::DefaultZoomMeters;
	TArray<FAethervaleMapBlip> Blips;
	int32 ActiveZoneId = 1;
	TArray<FAethervaleTerrainPath> CachedPaths;
};

void SAethervaleMinimap::Construct(const FArguments& InArgs)
{
	OnToggleWorldMapClicked = InArgs._OnToggleWorldMapClicked;

	ChildSlot
	[
		FAethervaleUITheme::MakeOrnatePanel(
			SNew(SVerticalBox)
			// Header row: Zone name + Zoom + / - + Map [M]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 4.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.VAlign(VAlign_Center)
				[
					SAssignNew(ZoneTitleBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					.Text(FText::FromString(TEXT("Aethervale Meadow")))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(4.0f, 0.0f))
					.OnClicked_Lambda([this]() { ZoomIn(); return FReply::Handled(); })
					[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("+"))) ]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(2.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(4.0f, 0.0f))
					.OnClicked_Lambda([this]() { ZoomOut(); return FReply::Handled(); })
					[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("-"))) ]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(2.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.ContentPadding(FMargin(4.0f, 0.0f))
					.OnClicked_Lambda([this]() { OnToggleWorldMapClicked.ExecuteIfBound(); return FReply::Handled(); })
					[ SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(8, true)).Text(FText::FromString(TEXT("M"))) ]
				]
			]
			// Radar canvas
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
				.Padding(FMargin(1.0f))
				[
					SNew(SBox)
					.WidthOverride(180.0f)
					.HeightOverride(180.0f)
					[
						SAssignNew(CanvasWidget, SMinimapCanvas)
					]
				]
			]
			// World clock row (Phase 14B)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 3.0f, 0.0f, 0.0f)
			[
				SAssignNew(ClockBlock, STextBlock)
				.Font(FAethervaleUITheme::MakeFont(8, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
				.Text(FText::FromString(TEXT("18:30 · Dusk")))
			]
			// Coords + zoom footer
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 0.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				[
					SAssignNew(CoordsBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
					.Text(FText::FromString(TEXT("0.0, 0.0")))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				[
					SAssignNew(ZoomBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					.Text(FText::FromString(TEXT("48m")))
				]
			],
			FMargin(8.0f, 6.0f),
			FAethervaleUITheme::GoldTrim(),
			FAethervaleUITheme::ObsidianBg())
	];
}

void SAethervaleMinimap::UpdateMapState(
	FVector2D InPlayerWireXZ,
	float InPlayerYawDeg,
	const TArray<FAethervaleMapBlip>& InBlips)
{
	PlayerWireXZ = InPlayerWireXZ;
	PlayerYawDeg = InPlayerYawDeg;
	Blips = InBlips;

	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetState(PlayerWireXZ, PlayerYawDeg, ZoomRadiusMeters, Blips);
	}
	if (CoordsBlock.IsValid())
	{
		CoordsBlock->SetText(FText::FromString(FString::Printf(TEXT("%.1f, %.1f"), PlayerWireXZ.X, PlayerWireXZ.Y)));
	}
}

void SAethervaleMinimap::ZoomIn()
{
	ZoomRadiusMeters = FAethervaleMapProjection::ClampZoomMeters(ZoomRadiusMeters - 12.0);
	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetState(PlayerWireXZ, PlayerYawDeg, ZoomRadiusMeters, Blips);
	}
	if (ZoomBlock.IsValid())
	{
		ZoomBlock->SetText(FText::FromString(FString::Printf(TEXT("%.0fm"), ZoomRadiusMeters)));
	}
}

void SAethervaleMinimap::ZoomOut()
{
	ZoomRadiusMeters = FAethervaleMapProjection::ClampZoomMeters(ZoomRadiusMeters + 12.0);
	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetState(PlayerWireXZ, PlayerYawDeg, ZoomRadiusMeters, Blips);
	}
	if (ZoomBlock.IsValid())
	{
		ZoomBlock->SetText(FText::FromString(FString::Printf(TEXT("%.0fm"), ZoomRadiusMeters)));
	}
}

void SAethervaleMinimap::SetZoneId(int32 InZoneId)
{
	const int32 Clamped = FAethervaleZones::Resolve(InZoneId);
	ActiveZoneId = Clamped;
	if (CanvasWidget.IsValid())
	{
		CanvasWidget->SetZoneId(Clamped);
	}
	if (ZoneTitleBlock.IsValid())
	{
		ZoneTitleBlock->SetText(FText::FromString(FAethervaleMapProjection::GetZoneDisplayName(Clamped)));
	}
}

void SAethervaleMinimap::SetWorldClockText(const FString& InClockText)
{
	if (LastClockText == InClockText)
	{
		return;
	}
	LastClockText = InClockText;
	if (ClockBlock.IsValid())
	{
		ClockBlock->SetText(FText::FromString(InClockText));
	}
}
