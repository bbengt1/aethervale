#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "GraphicsPresets.h"

class STextBlock;

DECLARE_DELEGATE_OneParam(FAethervaleGraphicsCommand, const FString& /*Command*/);

/** FPS / frame-time overlay toggled with F11 (ADR-0020). */
class AETHERVALECLIENT_API SAethervaleFpsOverlay : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleFpsOverlay) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetShown(bool bShown);
	bool IsShown() const { return bIsShown; }
	void AddFrame(float DeltaSeconds);
	const FString& GetDisplayText() const { return DisplayText; }

	static FString Format(float Fps, float FrameMs, float GpuMs, const FString& PresetName, float ScreenPercentage);

private:
	aethervale::gfx::FFrameStats Stats;
	TSharedPtr<STextBlock> Label;
	FString DisplayText;
	bool bIsShown = false;
};

/** Legacy 19A compact graphics controls; emits "/gfx" commands. Replaced in the HUD by SAethervaleSettingsWidget. */
class AETHERVALECLIENT_API SAethervaleGraphicsQuickSettings : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleGraphicsQuickSettings) {}
		SLATE_EVENT(FAethervaleGraphicsCommand, OnCommand)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetOnCommand(const FAethervaleGraphicsCommand& InDelegate) { OnCommand = InDelegate; }
	void SendCommand(const FString& Command) { OnCommand.ExecuteIfBound(Command); }

	static FString NextCommand(const FString& Key, const aethervale::gfx::FGraphicsSettings& G);
	static FString ValueText(const FString& Key, const aethervale::gfx::FGraphicsSettings& G);

private:
	FAethervaleGraphicsCommand OnCommand;
};
