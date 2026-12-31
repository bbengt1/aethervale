#pragma once

#include "UI/AethervaleWorldMap.h"

#include "Rendering/DrawElements.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/SLeafWidget.h"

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
		Links = FAethervaleWorldMapData::GetLinks();
	}

	const TArray<FAethervaleWorldLink>& GetLinks() const { return Links; }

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
