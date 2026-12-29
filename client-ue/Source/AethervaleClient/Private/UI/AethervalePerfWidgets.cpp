#include "UI/AethervalePerfWidgets.h"

#include "AethervaleGraphicsSettings.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SAethervaleFpsOverlay::Construct(const FArguments& InArgs)
{
	DisplayText = TEXT("-- FPS");
	SetVisibility(EVisibility::Collapsed);
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 8.0f, 0.0f, 0.0f))
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
			.Padding(FMargin(8.0f, 3.0f))
			[
				SAssignNew(Label, STextBlock)
				.Text(FText::FromString(DisplayText))
				.Font(FAethervaleUITheme::MakeFont(10, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
			]
		]
	];
}

void SAethervaleFpsOverlay::SetShown(bool bShown)
{
	bIsShown = bShown;
	SetVisibility(bShown ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
}

FString SAethervaleFpsOverlay::Format(float Fps, float FrameMs, float GpuMs, const FString& PresetName, float ScreenPercentage)
{
	FString Text = FString::Printf(TEXT("%.0f FPS | %.1f ms"), Fps, FrameMs);
	if (GpuMs > 0.0f)
	{
		Text += FString::Printf(TEXT(" | GPU %.1f ms"), GpuMs);
	}
	Text += FString::Printf(TEXT(" | %s"), *PresetName);
	if (ScreenPercentage > 0.0f)
	{
		Text += FString::Printf(TEXT(" %.0f%%"), ScreenPercentage);
	}
	return Text;
}

void SAethervaleFpsOverlay::AddFrame(float DeltaSeconds)
{
	if (!bIsShown || !Stats.Add(DeltaSeconds))
	{
		return;
	}
	DisplayText = Format(Stats.fps, Stats.frame_ms, FAethervaleGraphics::GetGpuFrameMs(),
		FString(UTF8_TO_TCHAR(aethervale::gfx::PresetName(FAethervaleGraphics::Get().preset))),
		FAethervaleGraphics::GetCurrentScreenPercentage());
	if (Label.IsValid())
	{
		Label->SetText(FText::FromString(DisplayText));
		Label->SetColorAndOpacity(FSlateColor(Stats.fps < 30.0f ? FAethervaleUITheme::TextDanger() : FAethervaleUITheme::TextPrimary()));
	}
}

FString SAethervaleGraphicsQuickSettings::NextCommand(const FString& Key, const aethervale::gfx::FGraphicsSettings& G)
{
	using namespace aethervale::gfx;
	if (Key == TEXT("preset"))
	{
		const EPreset Next = static_cast<EPreset>((G.base_level + 1) % 4);
		return FString(TEXT("/gfx ")) + FString(UTF8_TO_TCHAR(PresetName(Next)));
	}
	if (Key == TEXT("cap"))
	{
		const int32 Next = G.frame_cap == 30 ? 60 : G.frame_cap == 60 ? 120 : G.frame_cap == 120 ? 0 : 30;
		return FString::Printf(TEXT("/gfx cap %d"), Next);
	}
	if (Key == TEXT("aa"))
	{
		const EAntiAliasing Next = G.anti_aliasing == EAntiAliasing::Tsr ? EAntiAliasing::Taa
			: G.anti_aliasing == EAntiAliasing::Taa ? EAntiAliasing::Fxaa
			: G.anti_aliasing == EAntiAliasing::Fxaa ? EAntiAliasing::Off : EAntiAliasing::Tsr;
		return FString(TEXT("/gfx aa ")) + FString(UTF8_TO_TCHAR(AntiAliasingName(Next)));
	}
	return FString(TEXT("/gfx ")) + Key + TEXT(" toggle");
}

FString SAethervaleGraphicsQuickSettings::ValueText(const FString& Key, const aethervale::gfx::FGraphicsSettings& G)
{
	using namespace aethervale::gfx;
	auto OnOff = [](bool bOn) { return FString(bOn ? TEXT("On") : TEXT("Off")); };
	if (Key == TEXT("preset")) return FString(UTF8_TO_TCHAR(PresetName(G.preset)));
	if (Key == TEXT("cap")) return G.frame_cap > 0 ? FString::FromInt(G.frame_cap) : FString(TEXT("Unlimited"));
	if (Key == TEXT("aa")) return FString(UTF8_TO_TCHAR(AntiAliasingName(G.anti_aliasing)));
	if (Key == TEXT("vsync")) return OnOff(G.vsync);
	if (Key == TEXT("dynres")) return OnOff(G.dynamic_resolution);
	if (Key == TEXT("blur")) return FString::Printf(TEXT("%.2f"), G.motion_blur);
	if (Key == TEXT("sharpen")) return FString::Printf(TEXT("%.2f"), G.sharpen);
	return OnOff(G.show_fps);
}

void SAethervaleGraphicsQuickSettings::Construct(const FArguments& InArgs)
{
	OnCommand = InArgs._OnCommand;
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
	Box->AddSlot().AutoHeight().Padding(0.0f, 14.0f, 0.0f, 6.0f)
	[
		SNew(STextBlock)
		.Text(FText::FromString(TEXT("GRAPHICS")))
		.Font(FAethervaleUITheme::MakeFont(11, true))
		.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
	];

	auto AddCycle = [this, &Box](const TCHAR* Title, const TCHAR* InKey)
	{
		const FString Key(InKey);
		Box->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(Title)).Font(FAethervaleUITheme::MakeFont(10, false))
			]
			+ SHorizontalBox::Slot().FillWidth(0.5f)
			[
				SNew(SButton).HAlign(HAlign_Center).IsFocusable(false)
				.OnClicked_Lambda([this, Key]()
				{
					SendCommand(NextCommand(Key, FAethervaleGraphics::Get()));
					return FReply::Handled();
				})
				[
					SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(9, true))
					.Text_Lambda([Key]() { return FText::FromString(ValueText(Key, FAethervaleGraphics::Get())); })
				]
			]
		];
	};
	AddCycle(TEXT("Quality Preset"), TEXT("preset"));
	AddCycle(TEXT("Frame Rate Cap"), TEXT("cap"));
	AddCycle(TEXT("VSync"), TEXT("vsync"));
	AddCycle(TEXT("Dynamic Resolution"), TEXT("dynres"));
	AddCycle(TEXT("Anti-Aliasing"), TEXT("aa"));
	AddCycle(TEXT("Show FPS [F11]"), TEXT("fps"));

	auto AddSlider = [this, &Box](const TCHAR* Title, const TCHAR* InKey, float MaxValue, bool bBlur)
	{
		const FString Key(InKey);
		Box->AddSlot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 2.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f)
			[
				SNew(STextBlock).Text(FText::FromString(Title)).Font(FAethervaleUITheme::MakeFont(10, false))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(STextBlock).Font(FAethervaleUITheme::MakeFont(10, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
				.Text_Lambda([Key]() { return FText::FromString(ValueText(Key, FAethervaleGraphics::Get())); })
			]
		];
		Box->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
		[
			SNew(SSlider)
			.MinValue(0.0f)
			.MaxValue(MaxValue)
			.StepSize(0.05f)
			.IsFocusable(false)
			.Value_Lambda([bBlur]() { return bBlur ? FAethervaleGraphics::Get().motion_blur : FAethervaleGraphics::Get().sharpen; })
			.OnValueChanged_Lambda([this, Key](float NewVal)
			{
				SendCommand(FString::Printf(TEXT("/gfx %s %.2f"), *Key, NewVal));
			})
		];
	};
	AddSlider(TEXT("Motion Blur"), TEXT("blur"), aethervale::gfx::kMaxMotionBlur, true);
	AddSlider(TEXT("Sharpening"), TEXT("sharpen"), aethervale::gfx::kMaxSharpen, false);

	ChildSlot
	[
		Box
	];
}
