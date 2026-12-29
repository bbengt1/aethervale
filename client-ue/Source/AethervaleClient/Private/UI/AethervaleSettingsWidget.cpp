#include "AethervaleLyraClient.h"
#include "UI/AethervaleSettingsWidget.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace AethervaleSettingsUi
{
	using FGfx = aethervale::gfx::FGraphicsSettings;

	FLinearColor Parchment() { return FLinearColor(0.085f, 0.062f, 0.040f, 0.98f); }
	FLinearColor ParchmentInner() { return FLinearColor(0.050f, 0.037f, 0.025f, 0.98f); }
	FLinearColor ButtonIdle() { return FLinearColor(0.30f, 0.20f, 0.11f, 1.0f); }
	FLinearColor ButtonActive() { return FLinearColor(0.95f, 0.42f, 0.16f, 1.0f); }

	TSharedRef<STextBlock> Label(const FString& Text, int32 Size = 10, bool bBold = false, FLinearColor Color = FAethervaleUITheme::TextPrimary())
	{
		return SNew(STextBlock)
			.Text(FText::FromString(Text))
			.Font(FAethervaleUITheme::MakeFont(Size, bBold))
			.ColorAndOpacity(FSlateColor(Color));
	}

	TSharedRef<STextBlock> LiveLabel(TFunction<FString()> Text, int32 Size = 10, bool bBold = false, FLinearColor Color = FAethervaleUITheme::TextGold())
	{
		return SNew(STextBlock)
			.Text_Lambda([Text]() { return FText::FromString(Text()); })
			.Font(FAethervaleUITheme::MakeFont(Size, bBold))
			.ColorAndOpacity(FSlateColor(Color));
	}

	FString Percent(float V01) { return FString::Printf(TEXT("%d%%"), FMath::RoundToInt(V01 * 100.0f)); }
	FString TwoPlaces(float V) { return FString::Printf(TEXT("%.2f"), V); }
	FString Multiplier(float V) { return FString::Printf(TEXT("%.2fx"), V); }
	FString LevelName(int32 Level) { return FString(UTF8_TO_TCHAR(aethervale::gfx::PresetName(static_cast<aethervale::gfx::EPreset>(Level)))); }
}

void SAethervaleSettingsWidget::Construct(const FArguments& InArgs)
{
	using namespace AethervaleSettingsUi;
	OnCloseRequested = InArgs._OnCloseRequested;
	Session = MakeShared<FAethervaleSettingsSession>();
	for (TSharedPtr<SVerticalBox>& Page : Pages)
	{
		Page = SNew(SVerticalBox);
	}
	BuildGraphics();
	BuildSound();
	BuildInterface();

	TSharedRef<SWidget> Content =
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FLinearColor(0.20f, 0.05f, 0.03f, 1.0f))
			.Padding(FMargin(10.0f, 5.0f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					Label(TEXT("SETTINGS  (F10)"), 13, true, FAethervaleUITheme::TextGold())
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 6.0f, 0.0f)
				[
					SNew(SButton)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					.IsFocusable(false)
					.ContentPadding(FMargin(8.0f, 3.0f))
					.ButtonColorAndOpacity(FAethervaleUITheme::QuitButton())
					.OnClicked_Lambda([this]()
					{
						Session->PlayClick();
						RequestQuitGame();
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Quit Game")))
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					MakeButton(TEXT("Close [Esc]"), [this]() { PressClose(); })
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)[ MakeTabButton(TEXT("Graphics"), EAethervaleSettingsTab::Graphics) ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)[ MakeTabButton(TEXT("Sound"), EAethervaleSettingsTab::Sound) ]
			+ SHorizontalBox::Slot().AutoWidth()[ MakeTabButton(TEXT("Interface"), EAethervaleSettingsTab::Interface) ]
		]
		+ SVerticalBox::Slot().FillHeight(1.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(ParchmentInner())
				.Padding(FMargin(12.0f, 8.0f))
				[
					SNew(SOverlay)
					+ SOverlay::Slot()[ MakePage(EAethervaleSettingsTab::Graphics) ]
					+ SOverlay::Slot()[ MakePage(EAethervaleSettingsTab::Sound) ]
					+ SOverlay::Slot()[ MakePage(EAethervaleSettingsTab::Interface) ]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.AutoWrapText(true)
				.Font(FAethervaleUITheme::MakeFont(9, false))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
				.Text_Lambda([this]()
				{
					if (Session->HasStagedDisplayChange())
					{
						return FText::FromString(TEXT("Press Apply to switch the display mode."));
					}
					return FText::FromString(Status.IsEmpty() ? FString(TEXT("Changes take effect immediately. Revert undoes them.")) : Status);
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 6.0f, 0.0f)
			[
				SNew(SBox).WidthOverride(110.0f)[ MakeButton(TEXT("Revert"), [this]() { PressRevert(); }) ]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(110.0f)[ MakeButton(TEXT("Apply"), [this]() { PressApply(); }, []() { return true; }) ]
			]
		];

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(WindowWidth)
		.HeightOverride(WindowHeight)
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			[
				SNew(SBox)
				.IsEnabled_Lambda([this]() { return !Session->IsAwaitingDisplayConfirm() && !Session->IsAwaitingLayoutReset() && !bAwaitingQuit; })
				[
					FAethervaleUITheme::MakeOrnatePanel(Content, FMargin(12.0f, 10.0f), FAethervaleUITheme::GoldTrim(), Parchment())
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				BuildConfirmDialogs()
			]
			+ SOverlay::Slot().HAlign(HAlign_Fill).VAlign(VAlign_Fill)
			[
				SAssignNew(QuitGameDialog, SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.45f))
				.Visibility(EVisibility::Collapsed)
				.HAlign(HAlign_Center)
				.VAlign(VAlign_Center)
				[
					SNew(SBox)
					.WidthOverride(380.0f)
					[
						FAethervaleUITheme::MakeOrnatePanel(
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.0f, 0.0f, 0.0f, 12.0f)
							[
								Label(TEXT("Quit Aethervale?"), 12, true)
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									MakeButton(TEXT("Quit"), [this]() { ConfirmQuitGame(); })
								]
								+ SHorizontalBox::Slot().FillWidth(1.0f)
								[
									MakeButton(TEXT("Cancel"), [this]() { CancelQuitGame(); })
								]
							],
							FMargin(16.0f, 14.0f), FAethervaleUITheme::GoldTrimBright(), FLinearColor(0.06f, 0.045f, 0.03f, 1.0f))
					]
				]
			]
		]
	];
	SetVisibility(EVisibility::Collapsed);
}

TSharedRef<SWidget> SAethervaleSettingsWidget::MakeButton(const FString& InLabel, TFunction<void()> OnPress, TFunction<bool()> IsSelected)
{
	using namespace AethervaleSettingsUi;
	return SNew(SButton)
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		.IsFocusable(false)
		.ContentPadding(FMargin(8.0f, 3.0f))
		.ButtonColorAndOpacity_Lambda([IsSelected]() { return FSlateColor(IsSelected && IsSelected() ? ButtonActive() : ButtonIdle()); })
		.OnClicked_Lambda([this, OnPress]()
		{
			Session->PlayClick();
			OnPress();
			return FReply::Handled();
		})
		[
			SNew(STextBlock)
			.Text(FText::FromString(InLabel))
			.Font(FAethervaleUITheme::MakeFont(9, true))
			.ColorAndOpacity_Lambda([IsSelected]()
			{
				return FSlateColor(IsSelected && IsSelected() ? FAethervaleUITheme::TextGold() : FAethervaleUITheme::TextPrimary());
			})
		];
}

TSharedRef<SWidget> SAethervaleSettingsWidget::MakeTabButton(const FString& InLabel, EAethervaleSettingsTab Tab)
{
	return SNew(SBorder)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		.BorderBackgroundColor_Lambda([this, Tab]() { return FSlateColor(ActiveTab == Tab ? FAethervaleUITheme::GoldTrimBright() : FAethervaleUITheme::GoldTrimMuted()); })
		.Padding(FMargin(1.0f, 1.0f, 1.0f, 0.0f))
		[
			SNew(SBox).WidthOverride(120.0f)
			[
				MakeButton(InLabel, [this, Tab]() { SetActiveTab(Tab); }, [this, Tab]() { return ActiveTab == Tab; })
			]
		];
}

TSharedRef<SWidget> SAethervaleSettingsWidget::MakePage(EAethervaleSettingsTab Tab)
{
	return SNew(SScrollBox)
		.Visibility_Lambda([this, Tab]() { return ActiveTab == Tab ? EVisibility::Visible : EVisibility::Collapsed; })
		+ SScrollBox::Slot().Padding(FMargin(0.0f, 0.0f, 8.0f, 0.0f))
		[
			Pages[static_cast<int32>(Tab)].ToSharedRef()
		];
}

void SAethervaleSettingsWidget::AddHeader(EAethervaleSettingsTab Tab, const FString& Title)
{
	Pages[static_cast<int32>(Tab)]->AddSlot().AutoHeight().Padding(0.0f, 10.0f, 0.0f, 4.0f)
	[
		AethervaleSettingsUi::Label(Title, 11, true, FAethervaleUITheme::TextGold())
	];
}

void SAethervaleSettingsWidget::AddRow(EAethervaleSettingsTab Tab, const FString& InLabel, const TSharedRef<SWidget>& Control)
{
	RowLabels[static_cast<int32>(Tab)].Add(InLabel);
	Pages[static_cast<int32>(Tab)]->AddSlot().AutoHeight().Padding(0.0f, 3.0f)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(0.38f).VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
		[
			SNew(STextBlock)
			.AutoWrapText(true)
			.Text(FText::FromString(InLabel))
			.Font(FAethervaleUITheme::MakeFont(10, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
		]
		+ SHorizontalBox::Slot().FillWidth(0.62f).VAlign(VAlign_Center)
		[
			Control
		]
	];
}

void SAethervaleSettingsWidget::AddChoices(EAethervaleSettingsTab Tab, const FString& InLabel, const TArray<FChoice>& Choices)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
	for (const FChoice& Choice : Choices)
	{
		Row->AddSlot().FillWidth(1.0f).Padding(1.0f, 0.0f)[ MakeButton(Choice.Label, Choice.Select, Choice.IsSelected) ];
	}
	AddRow(Tab, InLabel, Row);
}

void SAethervaleSettingsWidget::AddToggle(EAethervaleSettingsTab Tab, const FString& InLabel, TFunction<bool()> Get, TFunction<void(bool)> Set)
{
	AddChoices(Tab, InLabel, {
		FChoice{TEXT("On"), [Get]() { return Get(); }, [Set]() { Set(true); }},
		FChoice{TEXT("Off"), [Get]() { return !Get(); }, [Set]() { Set(false); }}});
}

void SAethervaleSettingsWidget::AddSlider(EAethervaleSettingsTab Tab, const FString& InLabel, float Min, float Max, float Step,
	TFunction<float()> Get, TFunction<void(float)> Set, TFunction<FString(float)> Format, bool bDeferUntilRelease)
{
	const FString Id = FString::Printf(TEXT("%d:%s"), static_cast<int32>(Tab), *InLabel);
	TFunction<float()> Shown = [this, Id, Get]() { return (bHasPending && DragId == Id) ? PendingValue : Get(); };
	AddRow(Tab, InLabel,
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
		[
			SNew(SSlider)
			.MinValue(Min)
			.MaxValue(Max)
			.StepSize(Step)
			.IsFocusable(false)
			.Value_Lambda([Shown]() { return Shown(); })
			.OnMouseCaptureBegin_Lambda([this, Id, Set, bDeferUntilRelease]()
			{
				if (bDeferUntilRelease)
				{
					FlushDrag();
					bDragging = true;
					DragId = Id;
					PendingSet = Set;
				}
			})
			.OnMouseCaptureEnd_Lambda([this]() { FlushDrag(); })
			.OnValueChanged_Lambda([this, Id, Min, Max, Step, Get, Set](float Raw)
			{
				const float V = FMath::Clamp(FMath::RoundToFloat(Raw / Step) * Step, Min, Max);
				if (bDragging && DragId == Id)
				{
					PendingValue = V;
					bHasPending = true;
				}
				else if (!FMath::IsNearlyEqual(V, Get(), 0.0001f))
				{
					Set(V);
				}
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(64.0f).HAlign(HAlign_Right)
			[
				AethervaleSettingsUi::LiveLabel([Shown, Format]() { return Format(Shown()); }, 10, true)
			]
		]);
}

void SAethervaleSettingsWidget::FlushDrag()
{
	const bool bCommit = bHasPending && PendingSet;
	TFunction<void(float)> Set = PendingSet;
	const float V = PendingValue;
	bDragging = false;
	bHasPending = false;
	DragId.Reset();
	PendingSet = nullptr;
	if (bCommit)
	{
		Set(V);
	}
}

void SAethervaleSettingsWidget::BuildGraphics()
{
	using namespace AethervaleSettingsUi;
	using namespace aethervale::gfx;
	const EAethervaleSettingsTab Tab = EAethervaleSettingsTab::Graphics;
	FAethervaleSettingsSession* S = Session.Get();

	AddHeader(Tab, TEXT("QUALITY"));
	Pages[0]->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 2.0f)
	[
		LiveLabel([S]()
		{
			FString Text = TEXT("Current preset: ") + S->GetPresetLabel();
			const FString First = S->GetFirstLaunchLabel();
			if (!First.IsEmpty())
			{
				Text += TEXT("    (first-launch benchmark picked ") + First + TEXT(")");
			}
			return Text;
		}, 10, true)
	];
	TArray<FChoice> Presets;
	for (int32 L = 0; L < 4; ++L)
	{
		const EPreset P = static_cast<EPreset>(L);
		Presets.Add(FChoice{LevelName(L), [S, P]() { return S->GetGraphics().preset == P; }, [S, P]() { S->SelectPreset(P); }});
	}
	AddChoices(Tab, TEXT("Quality Preset"), Presets);

	auto LevelChoices = [S](int FGfx::* Field)
	{
		TArray<FChoice> Out;
		for (int32 L = 0; L < 4; ++L)
		{
			Out.Add(FChoice{LevelName(L), [S, Field, L]() { return S->GetGraphics().*Field == L; },
				[S, Field, L]() { S->EditGraphics([Field, L](FGfx& G) { G.*Field = L; }); }});
		}
		return Out;
	};
	auto GfxToggle = [this, S, Tab](const TCHAR* Name, bool FGfx::* Field)
	{
		AddToggle(Tab, Name, [S, Field]() { return S->GetGraphics().*Field; },
			[S, Field](bool bOn) { S->EditGraphics([Field, bOn](FGfx& G) { G.*Field = bOn; }); });
	};
	auto GfxSlider = [this, S, Tab](const TCHAR* Name, float FGfx::* Field, float Min, float Max, float Step, TFunction<FString(float)> Format, bool bDefer)
	{
		AddSlider(Tab, Name, Min, Max, Step, [S, Field]() { return S->GetGraphics().*Field; },
			[S, Field](float V) { S->EditGraphics([Field, V](FGfx& G) { G.*Field = V; }); }, Format, bDefer);
	};

	AddSlider(Tab, TEXT("Screen Percentage"), 25.0f, 100.0f, 1.0f,
		[S]() { const float P = S->GetGraphics().screen_percentage; return P > 0.0f ? P : 100.0f; },
		[S](float V) { S->EditGraphics([V](FGfx& G) { G.screen_percentage = V; }); },
		[S](float V) { return S->GetGraphics().screen_percentage > 0.0f ? FString::Printf(TEXT("%.0f%%"), V) : FString(TEXT("Auto")); });
	GfxSlider(TEXT("View Distance"), &FGfx::view_distance_scale, 0.4f, 1.5f, 0.05f, Percent, true);
	GfxSlider(TEXT("Foliage Density"), &FGfx::foliage_density, 0.1f, 1.0f, 0.05f, Percent, true);
	AddChoices(Tab, TEXT("Shadow Quality"), LevelChoices(&FGfx::shadow_level));
	AddChoices(Tab, TEXT("Global Illumination"), LevelChoices(&FGfx::gi_level));

	AddHeader(Tab, TEXT("DISPLAY"));
	Pages[0]->AddSlot().AutoHeight()
	[
		SNew(STextBlock)
		.Visibility_Lambda([S]() { return S->IsDisplayAvailable() ? EVisibility::Collapsed : EVisibility::Visible; })
		.AutoWrapText(true)
		.Text(FText::FromString(TEXT("Resolution and window mode can be changed when running the standalone game.")))
		.Font(FAethervaleUITheme::MakeFont(9, false))
		.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
	];
	AddRow(Tab, TEXT("Resolution"),
		SNew(SHorizontalBox)
		.IsEnabled_Lambda([S]() { return S->IsDisplayAvailable(); })
		+ SHorizontalBox::Slot().AutoWidth()[ MakeButton(TEXT("<"), [S]() { S->CycleResolution(-1); }) ]
		+ SHorizontalBox::Slot().FillWidth(1.0f).HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			LiveLabel([S]() { const FIntPoint R = S->GetStagedDisplay().Resolution; return FString::Printf(TEXT("%d x %d"), R.X, R.Y); }, 10, true)
		]
		+ SHorizontalBox::Slot().AutoWidth()[ MakeButton(TEXT(">"), [S]() { S->CycleResolution(1); }) ]);
	TSharedRef<SHorizontalBox> Modes = SNew(SHorizontalBox).IsEnabled_Lambda([S]() { return S->IsDisplayAvailable(); });
	const EAethervaleWindowMode ModeList[] = {EAethervaleWindowMode::Windowed, EAethervaleWindowMode::Borderless, EAethervaleWindowMode::Fullscreen};
	for (EAethervaleWindowMode M : ModeList)
	{
		Modes->AddSlot().FillWidth(1.0f).Padding(1.0f, 0.0f)
		[
			MakeButton(FAethervaleUserSettings::WindowModeName(M), [S, M]() { S->StageWindowMode(M); }, [S, M]() { return S->GetStagedDisplay().Mode == M; })
		];
	}
	AddRow(Tab, TEXT("Window Mode"), Modes);

	TArray<FChoice> Caps;
	const int32 CapList[] = {30, 60, 120, 0};
	for (int32 Cap : CapList)
	{
		Caps.Add(FChoice{Cap > 0 ? FString::FromInt(Cap) : FString(TEXT("Unlimited")), [S, Cap]() { return S->GetGraphics().frame_cap == Cap; },
			[S, Cap]() { S->EditGraphics([Cap](FGfx& G) { G.frame_cap = Cap; }); }});
	}
	AddChoices(Tab, TEXT("Frame Rate Cap"), Caps);
	GfxToggle(TEXT("VSync"), &FGfx::vsync);
	GfxToggle(TEXT("Dynamic Resolution"), &FGfx::dynamic_resolution);
	AddToggle(Tab, TEXT("Show FPS [F11]"), [S]() { return S->GetShowFps(); }, [S](bool bOn) { S->SetShowFps(bOn); });

	AddHeader(Tab, TEXT("IMAGE CLARITY"));
	TArray<FChoice> Aa;
	const EAntiAliasing AaList[] = {EAntiAliasing::Tsr, EAntiAliasing::Taa, EAntiAliasing::Fxaa, EAntiAliasing::Off};
	for (EAntiAliasing A : AaList)
	{
		Aa.Add(FChoice{FString(UTF8_TO_TCHAR(AntiAliasingName(A))), [S, A]() { return S->GetGraphics().anti_aliasing == A; },
			[S, A]() { S->EditGraphics([A](FGfx& G) { G.anti_aliasing = A; }); }});
	}
	AddChoices(Tab, TEXT("Anti-Aliasing"), Aa);
	Pages[static_cast<int32>(Tab)]->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
	[
		SNew(STextBlock)
		.AutoWrapText(true)
		.Text(FText::FromString(TEXT("Only TSR upscales; other modes render at 100%.")))
		.Font(FAethervaleUITheme::MakeFont(9, false))
		.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
	];
	GfxSlider(TEXT("Motion Blur"), &FGfx::motion_blur, 0.0f, kMaxMotionBlur, 0.05f, TwoPlaces, false);
	GfxSlider(TEXT("Sharpening"), &FGfx::sharpen, 0.0f, kMaxSharpen, 0.05f, TwoPlaces, false);
}

void SAethervaleSettingsWidget::BuildSound()
{
	using namespace AethervaleSettingsUi;
	const EAethervaleSettingsTab Tab = EAethervaleSettingsTab::Sound;
	FAethervaleSettingsSession* S = Session.Get();
	AddHeader(Tab, TEXT("VOLUME"));
	auto Add = [this, S, Tab](const TCHAR* Name, EAethervaleSoundChannel Ch)
	{
		AddSlider(Tab, Name, 0.0f, 1.0f, 0.01f, [S, Ch]() { return S->GetVolume(Ch); }, [S, Ch](float V) { S->SetVolume(Ch, V); }, Percent);
	};
	Add(TEXT("Master"), EAethervaleSoundChannel::Master);
	Add(TEXT("Music"), EAethervaleSoundChannel::Music);
	Add(TEXT("Ambient"), EAethervaleSoundChannel::Ambient);
	Add(TEXT("Effects"), EAethervaleSoundChannel::Effects);
	Add(TEXT("UI"), EAethervaleSoundChannel::Ui);
	if (FAethervaleLyraFeature::IsEnabled())
	{
		Add(TEXT("NPC Voice"), EAethervaleSoundChannel::NpcVoice);
	}
	AddHeader(Tab, TEXT("MUTING"));
	AddToggle(Tab, TEXT("Mute All Sound"), [S]() { return S->IsMuted(); }, [S](bool bOn) { S->SetMuted(bOn); });
	AddToggle(Tab, TEXT("Mute when game is in background"), [S]() { return S->GetMuteInBackground(); }, [S](bool bOn) { S->SetMuteInBackground(bOn); });
}

void SAethervaleSettingsWidget::BuildInterface()
{
	using namespace AethervaleSettingsUi;
	const EAethervaleSettingsTab Tab = EAethervaleSettingsTab::Interface;
	FAethervaleSettingsSession* S = Session.Get();
	AddHeader(Tab, TEXT("CONTROLS"));
	AddSlider(Tab, TEXT("Mouse Sensitivity"), 0.25f, 3.0f, 0.05f, [S]() { return S->GetMouseSensitivity(); }, [S](float V) { S->SetMouseSensitivity(V); }, Multiplier);
	TArray<FChoice> Quick;
	const float QuickList[] = {0.5f, 1.0f, 1.5f, 2.0f};
	for (float Q : QuickList)
	{
		Quick.Add(FChoice{FString::Printf(TEXT("%.1fx"), Q), [S, Q]() { return FMath::IsNearlyEqual(S->GetMouseSensitivity(), Q, 0.001f); }, [S, Q]() { S->SetMouseSensitivity(Q); }});
	}
	AddChoices(Tab, TEXT("Sensitivity Presets"), Quick);

	AddHeader(Tab, TEXT("INTERFACE"));
	// Applied on release: rescaling mid-drag would move the slider out from under the cursor.
	AddSlider(Tab, TEXT("UI Scale"), FAethervaleUserSettings::MinUiScale, FAethervaleUserSettings::MaxUiScale, 0.05f,
		[S]() { return S->GetUiScale(); }, [S](float V) { S->SetUiScale(V); }, Percent, true);
	AddToggle(Tab, TEXT("Show FPS [F11]"), [S]() { return S->GetShowFps(); }, [S](bool bOn) { S->SetShowFps(bOn); });
	AddRow(Tab, TEXT("HUD Layout"), MakeButton(TEXT("Reset UI Layout"), [S]() { S->RequestLayoutReset(); }));
}

TSharedRef<SWidget> SAethervaleSettingsWidget::BuildConfirmDialogs()
{
	using namespace AethervaleSettingsUi;
	FAethervaleSettingsSession* S = Session.Get();
	return SNew(SBox)
		.WidthOverride(380.0f)
		.Visibility_Lambda([S]() { return (S->IsAwaitingDisplayConfirm() || S->IsAwaitingLayoutReset()) ? EVisibility::Visible : EVisibility::Collapsed; })
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					LiveLabel([S]() { return FString(S->IsAwaitingDisplayConfirm() ? TEXT("Keep these settings?") : TEXT("Reset UI layout?")); }, 12, true)
				]
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					LiveLabel([S]()
					{
						return S->IsAwaitingDisplayConfirm()
							? FString::Printf(TEXT("Reverting in %d seconds."), FMath::Max(0, FMath::CeilToInt(S->GetDisplayConfirmRemaining())))
							: FString(TEXT("Every HUD frame returns to its default position."));
					}, 10, false, FAethervaleUITheme::TextPrimary())
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([S]() { return S->IsAwaitingDisplayConfirm() ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)[ MakeButton(TEXT("Keep"), [this]() { PressKeepDisplay(); }, []() { return true; }) ]
					+ SHorizontalBox::Slot().FillWidth(1.0f)[ MakeButton(TEXT("Revert"), [this]() { PressRevertDisplay(); }) ]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([S]() { return (!S->IsAwaitingDisplayConfirm() && S->IsAwaitingLayoutReset()) ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						MakeButton(TEXT("Reset"), [this, S]() { S->ConfirmLayoutReset(); Status = TEXT("UI layout reset to defaults."); }, []() { return true; })
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f)[ MakeButton(TEXT("Cancel"), [S]() { S->CancelLayoutReset(); }) ]
				],
				FMargin(16.0f, 14.0f), FAethervaleUITheme::GoldTrimBright(), FLinearColor(0.06f, 0.045f, 0.03f, 1.0f))
		];
}

void SAethervaleSettingsWidget::SetAwaitingQuitGame(bool bAwaiting)
{
	bAwaitingQuit = bAwaiting;
	if (QuitGameDialog.IsValid())
	{
		QuitGameDialog->SetVisibility(bAwaiting ? EVisibility::Visible : EVisibility::Collapsed);
	}
}

void SAethervaleSettingsWidget::CancelQuitGame()
{
	SetAwaitingQuitGame(false);
}

void SAethervaleSettingsWidget::RequestQuitGame()
{
	if (IsOpen() && !Session->IsAwaitingDisplayConfirm() && !Session->IsAwaitingLayoutReset())
	{
		SetAwaitingQuitGame(true);
	}
}

void SAethervaleSettingsWidget::ConfirmQuitGame()
{
	if (!bAwaitingQuit)
	{
		return;
	}
	SetAwaitingQuitGame(false);
	// Quitting disconnects, which can destroy this widget.
	TSharedRef<SWidget> KeepAlive = AsShared();
	FlushDrag();
	if (OnQuitGame)
	{
		TFunction<void()> Quit = OnQuitGame;
		Quit();
	}
}

FReply SAethervaleSettingsWidget::OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (bAwaitingQuit && InKeyEvent.GetKey() == FAethervaleHotkeys::Back())
	{
		CancelQuitGame();
		return FReply::Handled();
	}
	return SCompoundWidget::OnPreviewKeyDown(MyGeometry, InKeyEvent);
}

void SAethervaleSettingsWidget::SetOpen(bool bOpen)
{
	SetAwaitingQuitGame(false);
	if (bOpen)
	{
		if (!Session->IsOpen())
		{
			Status.Reset();
			Session->Begin();
		}
	}
	else
	{
		FlushDrag();
		bCloseAfterConfirm = false;
		Session->End();
	}
	SetVisibility(bOpen ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleSettingsWidget::TickSettings(float DeltaSeconds)
{
	const bool bWasWaiting = Session->IsAwaitingDisplayConfirm();
	Session->Tick(DeltaSeconds);
	if (bWasWaiting && !Session->IsAwaitingDisplayConfirm())
	{
		bCloseAfterConfirm = false;
		Status = TEXT("Display change reverted.");
	}
}

void SAethervaleSettingsWidget::SetActiveTab(EAethervaleSettingsTab Tab)
{
	FlushDrag();
	ActiveTab = Tab;
}

bool SAethervaleSettingsWidget::IsTabBuilt(EAethervaleSettingsTab Tab) const
{
	const TSharedPtr<SVerticalBox>& Page = Pages[static_cast<int32>(Tab)];
	return Page.IsValid() && Page->NumSlots() > 0;
}

bool SAethervaleSettingsWidget::IsTabVisible(EAethervaleSettingsTab Tab) const
{
	return IsOpen() && ActiveTab == Tab;
}

TArray<FString> SAethervaleSettingsWidget::GetRowLabels(EAethervaleSettingsTab Tab) const
{
	return RowLabels[static_cast<int32>(Tab)];
}

void SAethervaleSettingsWidget::PressApply()
{
	FlushDrag();
	if (Session->Apply())
	{
		PressClose();
	}
	else
	{
		bCloseAfterConfirm = true;
	}
}

void SAethervaleSettingsWidget::PressRevert()
{
	FlushDrag();
	Session->Revert();
	Status = TEXT("Settings reverted.");
}

void SAethervaleSettingsWidget::PressKeepDisplay()
{
	Session->KeepDisplayChanges();
	if (bCloseAfterConfirm)
	{
		PressClose();
	}
}

void SAethervaleSettingsWidget::PressRevertDisplay()
{
	Session->RevertDisplayChanges();
	bCloseAfterConfirm = false;
	Status = TEXT("Display change reverted.");
}

void SAethervaleSettingsWidget::PressClose()
{
	if (OnCloseRequested.IsBound())
	{
		OnCloseRequested.Execute();
	}
	else
	{
		SetOpen(false);
	}
}

FReply SAethervaleSettingsWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}

FReply SAethervaleSettingsWidget::OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}
