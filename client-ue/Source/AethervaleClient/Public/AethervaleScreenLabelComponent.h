#pragma once

#include "CoreMinimal.h"
#include "Components/WidgetComponent.h"
#include "AethervaleScreenLabelComponent.generated.h"

class STextBlock;
class SVerticalBox;
class SBox;
class AActor;

/**
 * Screen-space world label (Milestone 19 nameplate fix).
 *
 * UWidgetComponent in EWidgetSpace::Screen projects the anchor's world location to the
 * viewport and draws the Slate text in the screen-space UI layer, which composites after
 * TSR/TAA and temporal upscaling. The text therefore never enters the scene colour,
 * velocity or temporal history buffers and stays crisp while the owner or camera moves,
 * under every anti-aliasing mode. Because screen-space widgets are not depth tested,
 * callers hide the label with IsAnchorOccluded() to keep the old world-space occlusion.
 */
UCLASS(ClassGroup = (Aethervale), meta = (BlueprintSpawnableComponent))
class AETHERVALECLIENT_API UAethervaleScreenLabelComponent : public UWidgetComponent
{
	GENERATED_BODY()

public:
	UAethervaleScreenLabelComponent();

	virtual void BeginPlay() override;

	/** Single-line (or multi-line) label used by loot, world objects, combat text and quest markers. */
	void SetLabel(const FString& Text, const FColor& Color, int32 FontPx);

	/**
	 * Overhead nameplate: NameLine, optional <Guild Name> line, DetailLine ("[Lv N] hp / max").
	 * Name and guild use NameFontPx; the detail line uses DetailFontPx.
	 */
	void SetNameplateLines(const FString& NameLine, const FString& GuildLine, const FString& DetailLine,
		const FColor& Color, int32 NameFontPx, int32 DetailFontPx);

	/** Word-wrapped speech bubble, limited to MaxLines; longer text ends with an ellipsis. */
	void SetWrappedLabel(const FString& Text, const FColor& Color, int32 FontPx, float MaxWidth, int32 MaxLines);

	/** Bottom-centre the label on its anchor, with transparent space below the text (Slate units). */
	void SetBottomAnchoredSpacing(float Spacing);

	void SetLabelOpacity(float Opacity);

	float GetWrapWidth() const { return WrapWidth; }
	float GetBottomSpacing() const { return BottomSpacing; }
	/** Measured size of the rendered label, in Slate units. */
	FVector2D MeasureLabelSize() const;
	/** Measured size of the main text block only, excluding bubble spacing. */
	FVector2D MeasureMainTextSize() const;
	FString GetRenderedText() const;

	const FString& GetLabelString() const { return LabelString; }
	bool IsScreenSpace() const { return GetWidgetSpace() == EWidgetSpace::Screen; }

	/** True when the anchor is in front of the camera but world geometry blocks the view of it. */
	static bool IsAnchorOccluded(const UWorld* World, const FVector& CameraLocation, const FVector& AnchorLocation, const AActor* Owner);

	/** True when AnchorLocation is behind (or beside) the camera. */
	/** Interface UI scale (75-150%), cached briefly so per-frame label updates don't re-read the ini. */
	static float GetInterfaceUiScale();

	static bool IsBehindCamera(const FVector& CameraLocation, const FVector& CameraForward, const FVector& AnchorLocation);

private:
	void EnsureSlate();
	void ApplyStyle();

	TSharedPtr<SVerticalBox> RootBox;
	TSharedPtr<STextBlock> NameText;
	TSharedPtr<STextBlock> GuildText;
	TSharedPtr<STextBlock> DetailText;
	TSharedPtr<SBox> BottomSpacer;

	float WrapWidth = 0.0f;
	float BottomSpacing = 0.0f;

	FString LabelString;
	FString GuildString;
	FString DetailString;
	bool bNameplateLayout = false;
	FColor LabelColor = FColor::White;
	int32 NameFontPx = 13;
	int32 DetailFontPx = 12;
	float LabelOpacity = 1.0f;
};
