#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class STextBlock;

/**
 * M19.1 item 9: WoW-style zone entry banner.
 *
 * Pure timing/state logic lives in FAethervaleZoneBannerState so automation tests can drive it
 * without Slate. SAethervaleZoneBanner is the HUD widget that renders the state.
 */
struct AETHERVALECLIENT_API FAethervaleZoneBannerState
{
	/** Fade in, hold, fade out: about 3 s total. */
	static constexpr float FadeInSeconds = 0.5f;
	static constexpr float HoldSeconds = 2.0f;
	static constexpr float FadeOutSeconds = 0.6f;
	static constexpr float TotalSeconds = FadeInSeconds + HoldSeconds + FadeOutSeconds;

	/**
	 * Reconnect behavior is pending the Architect's ADR. Default: a reconnect that re-enters the
	 * world shows the banner like a normal login. Flip to false to suppress it on reconnect.
	 */
	static constexpr bool bShowOnReconnect = true;

	bool bActive = false;
	float ElapsedSeconds = 0.0f;
	int32 ZoneId = 0;
	FString ZoneName;
	FString Subtitle;

	/**
	 * Starts (or restarts) the banner with this zone. A new showing always replaces the current one,
	 * so rapid zone changes never stack banners. An empty name falls back to "Zone N".
	 */
	void Show(int32 InZoneId, const FString& InZoneName);

	/** Advances the clock; deactivates once TotalSeconds has elapsed. */
	void Advance(float DeltaSeconds);

	void Hide();

	bool IsVisible() const { return bActive; }

	/** Current opacity in [0, 1]. */
	float GetAlpha() const { return bActive ? ComputeAlpha(ElapsedSeconds) : 0.0f; }

	/** Opacity curve for a banner that has been showing for ElapsedSeconds. */
	static float ComputeAlpha(float ElapsedSeconds);

	/** Whether entering the world should show the banner (login always; reconnect per bShowOnReconnect). */
	static bool ShouldShowOnEnterWorld(bool bReconnect, bool bShowReconnect = bShowOnReconnect);

	/** Smaller second line, e.g. "Zone 2". */
	static FString MakeSubtitle(int32 InZoneId);
};

/**
 * Large zone name with a smaller subtitle, drawn in the upper-middle of the HUD.
 * Hit-test invisible, so it never blocks clicks or movement input.
 */
class AETHERVALECLIENT_API SAethervaleZoneBanner : public SCompoundWidget
{
public:
	/**
	 * Top of the banner, in HUD units below the top edge (scaled with the HUD UI scale).
	 * The top-center target frame starts at 52 and, with its "Invite to Party" button, ends near 150;
	 * the party invite modal starts at 156 and the guild invite modal at 240. 300 clears all of them.
	 * NPC speech bubbles are anchored above the NPC's head, which sits around the middle of the
	 * screen while talking, so the banner stays above them.
	 */
	static constexpr float TopOffsetHudUnits = 300.0f;

	SLATE_BEGIN_ARGS(SAethervaleZoneBanner) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ShowZone(int32 ZoneId, const FString& ZoneName);
	void HideBanner();

	const FAethervaleZoneBannerState& GetState() const { return State; }

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	void Refresh();

	FAethervaleZoneBannerState State;
	TSharedPtr<STextBlock> NameBlock;
	TSharedPtr<STextBlock> SubtitleBlock;
};
