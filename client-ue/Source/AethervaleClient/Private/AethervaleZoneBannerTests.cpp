#include "UI/AethervaleZoneBanner.h"

#include "AethervaleSlateWidgets.h"
#include "Misc/AutomationTest.h"
#include "UI/AethervaleMinimap.h"

#include <limits>

#if WITH_DEV_AUTOMATION_TESTS

// M19.1 item 9: zone entry banner timing curve.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZoneBannerAlphaTest, "Aethervale.UI.ZoneBanner.AlphaOverTime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZoneBannerAlphaTest::RunTest(const FString& Parameters)
{
	using State = FAethervaleZoneBannerState;
	TestTrue(TEXT("Total showing time is about 3 s"), FMath::IsNearlyEqual(State::TotalSeconds, 3.1f, 0.25f));
	TestEqual(TEXT("Alpha is 0 at the start"), State::ComputeAlpha(0.0f), 0.0f);
	TestTrue(TEXT("Alpha rises during fade in"),
		State::ComputeAlpha(State::FadeInSeconds * 0.5f) > 0.4f && State::ComputeAlpha(State::FadeInSeconds * 0.5f) < 0.6f);
	TestEqual(TEXT("Alpha is 1 at the end of fade in"), State::ComputeAlpha(State::FadeInSeconds), 1.0f);
	TestEqual(TEXT("Alpha holds at 1 mid-hold"), State::ComputeAlpha(State::FadeInSeconds + State::HoldSeconds * 0.5f), 1.0f);
	const float MidFadeOut = State::FadeInSeconds + State::HoldSeconds + State::FadeOutSeconds * 0.5f;
	TestTrue(TEXT("Alpha falls during fade out"), State::ComputeAlpha(MidFadeOut) > 0.4f && State::ComputeAlpha(MidFadeOut) < 0.6f);
	TestEqual(TEXT("Alpha is 0 at the end"), State::ComputeAlpha(State::TotalSeconds), 0.0f);
	TestEqual(TEXT("Alpha stays 0 after the end"), State::ComputeAlpha(State::TotalSeconds + 5.0f), 0.0f);
	TestEqual(TEXT("Negative time is 0"), State::ComputeAlpha(-1.0f), 0.0f);
	return true;
}

// M19.1 item 9: showing, expiry, and restart on a new zone.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZoneBannerStateTest, "Aethervale.UI.ZoneBanner.ShowAndRestart",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZoneBannerStateTest::RunTest(const FString& Parameters)
{
	using State = FAethervaleZoneBannerState;
	State Banner;
	TestFalse(TEXT("Hidden before any zone entry"), Banner.IsVisible());

	// Login into Zone 1.
	Banner.Show(1, FAethervaleMapProjection::GetZoneDisplayName(1));
	TestTrue(TEXT("Shown on login"), Banner.IsVisible());
	TestEqual(TEXT("Zone 1 name comes from the zone name table"), Banner.ZoneName, FAethervaleMapProjection::GetZoneDisplayName(1));
	// Architect ruling: Zone 1's display name is "Aethervale Meadow".
	TestEqual(TEXT("Zone 1 displays as Aethervale Meadow"), Banner.ZoneName, FString(TEXT("Aethervale Meadow")));
	TestEqual(TEXT("Subtitle is the zone number"), Banner.Subtitle, FString(TEXT("Zone 1")));

	Banner.Advance(State::FadeInSeconds + 0.5f);
	TestEqual(TEXT("Fully visible during the hold"), Banner.GetAlpha(), 1.0f);

	// Zone change while the banner is showing: restart with the new name, no stacking.
	Banner.Show(2, FAethervaleMapProjection::GetZoneDisplayName(2));
	TestEqual(TEXT("Restart resets the clock"), Banner.ElapsedSeconds, 0.0f);
	TestEqual(TEXT("Restart shows the new zone name"), Banner.ZoneName, FAethervaleMapProjection::GetZoneDisplayName(2));
	TestEqual(TEXT("Restart shows the new subtitle"), Banner.Subtitle, FString(TEXT("Zone 2")));
	TestEqual(TEXT("Zone 2 displays as Ashenwood Hollow"), Banner.ZoneName, FString(TEXT("Ashenwood Hollow")));
	TestTrue(TEXT("Still visible after restart"), Banner.IsVisible());

	// Rapid changes keep restarting; it expires TotalSeconds after the last one.
	Banner.Advance(1.0f);
	Banner.Show(1, FAethervaleMapProjection::GetZoneDisplayName(1));
	Banner.Advance(1.0f);
	Banner.Show(2, TEXT("Ashenwood Hollow"));
	TestEqual(TEXT("Rapid changes restart from zero"), Banner.ElapsedSeconds, 0.0f);

	Banner.Advance(State::TotalSeconds - 0.1f);
	TestTrue(TEXT("Visible just before the end"), Banner.IsVisible());
	Banner.Advance(0.2f);
	TestFalse(TEXT("Hidden after about 3 s"), Banner.IsVisible());
	TestEqual(TEXT("Alpha 0 once hidden"), Banner.GetAlpha(), 0.0f);

	// Re-entering after it faded shows it again.
	Banner.Show(2, TEXT(""));
	TestTrue(TEXT("Shows again on re-entry"), Banner.IsVisible());
	TestEqual(TEXT("Empty name falls back to the zone number"), Banner.ZoneName, FString(TEXT("Zone 2")));

	// Bad delta times don't break the clock.
	Banner.Advance(-3.0f);
	Banner.Advance(std::numeric_limits<float>::quiet_NaN());
	TestEqual(TEXT("Invalid deltas are ignored"), Banner.ElapsedSeconds, 0.0f);
	return true;
}

// M19.1 item 9: reconnect switch (pending ADR) and the HUD widget.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZoneBannerWidgetTest, "Aethervale.UI.ZoneBanner.ReconnectAndWidget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZoneBannerWidgetTest::RunTest(const FString& Parameters)
{
	using State = FAethervaleZoneBannerState;
	TestTrue(TEXT("Login always shows the banner"), State::ShouldShowOnEnterWorld(false, true));
	TestTrue(TEXT("Login shows even if reconnect display is off"), State::ShouldShowOnEnterWorld(false, false));
	TestTrue(TEXT("Reconnect shows when enabled"), State::ShouldShowOnEnterWorld(true, true));
	TestFalse(TEXT("Reconnect hidden when disabled"), State::ShouldShowOnEnterWorld(true, false));
	TestTrue(TEXT("Default reconnect behavior is to show"), State::bShowOnReconnect);
	TestEqual(TEXT("Default reconnect follows the switch"), State::ShouldShowOnEnterWorld(true), State::bShowOnReconnect);

	// The banner sits below the top-center target frame (ends near 150) and the invite modals (guild at 240).
	TestTrue(TEXT("Banner top clears the target frame and invite modals"), SAethervaleZoneBanner::TopOffsetHudUnits >= 280.0f);

	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	TSharedPtr<SAethervaleZoneBanner> Widget = Hud->GetZoneBanner();
	if (!TestTrue(TEXT("HUD owns a zone banner"), Widget.IsValid()))
	{
		return false;
	}
	TestFalse(TEXT("Widget starts hidden"), Widget->GetState().IsVisible());
	TestTrue(TEXT("Hidden banner is collapsed"), Widget->GetVisibility() == EVisibility::Collapsed);

	Hud->ShowZoneBanner(2, FAethervaleMapProjection::GetZoneDisplayName(2));
	TestTrue(TEXT("Widget shows on zone entry"), Widget->GetState().IsVisible());
	TestEqual(TEXT("Widget shows the zone name"), Widget->GetState().ZoneName, FAethervaleMapProjection::GetZoneDisplayName(2));
	TestTrue(TEXT("Banner never blocks input"), Widget->GetVisibility() == EVisibility::HitTestInvisible);

	Widget->Tick(FGeometry(), 0.0, 1.0f);
	Hud->ShowZoneBanner(1, FAethervaleMapProjection::GetZoneDisplayName(1));
	TestEqual(TEXT("Widget restarts on a new zone"), Widget->GetState().ElapsedSeconds, 0.0f);
	TestEqual(TEXT("Widget shows the new zone"), Widget->GetState().ZoneName, FAethervaleMapProjection::GetZoneDisplayName(1));

	for (int32 Step = 0; Step < 40; ++Step)
	{
		Widget->Tick(FGeometry(), 0.0, 0.1f);
	}
	TestFalse(TEXT("Widget hides after the showing time"), Widget->GetState().IsVisible());
	TestTrue(TEXT("Widget collapses after the showing time"), Widget->GetVisibility() == EVisibility::Collapsed);
	return true;
}

#endif
