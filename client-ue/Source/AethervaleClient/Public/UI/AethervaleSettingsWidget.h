#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleSettingsSession.h"

class SBorder;
class SVerticalBox;

enum class EAethervaleSettingsTab : uint8 { Graphics = 0, Sound = 1, Interface = 2 };

DECLARE_DELEGATE(FAethervaleSettingsCloseRequested);

/** Tabbed WoW-style Settings window on F10 (ADR-0020 Phase 19B). Has no text fields and takes no keyboard focus. */
class AETHERVALECLIENT_API SAethervaleSettingsWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleSettingsWidget) {}
		SLATE_EVENT(FAethervaleSettingsCloseRequested, OnCloseRequested)
	SLATE_END_ARGS()

	static constexpr float WindowWidth = 640.0f;
	static constexpr float WindowHeight = 600.0f;

	void Construct(const FArguments& InArgs);

	FAethervaleSettingsSession& GetSession() { return *Session; }
	void SetOpen(bool bOpen);
	void SetQuitGameHandler(TFunction<void()> InHandler) { OnQuitGame = MoveTemp(InHandler); }
	void RequestQuitGame();
	void CancelQuitGame();
	void ConfirmQuitGame();
	bool IsAwaitingQuitGame() const { return bAwaitingQuit; }
	virtual FReply OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	bool IsOpen() const { return Session->IsOpen(); }
	void TickSettings(float DeltaSeconds);

	void SetActiveTab(EAethervaleSettingsTab Tab);
	EAethervaleSettingsTab GetActiveTab() const { return ActiveTab; }
	bool IsTabBuilt(EAethervaleSettingsTab Tab) const;
	bool IsTabVisible(EAethervaleSettingsTab Tab) const;
	/** Labels of the option rows built on a tab. */
	TArray<FString> GetRowLabels(EAethervaleSettingsTab Tab) const;

	void PressApply();
	void PressRevert();
	void PressKeepDisplay();
	void PressRevertDisplay();
	void PressClose();
	const FString& GetStatus() const { return Status; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	struct FChoice
	{
		FString Label;
		TFunction<bool()> IsSelected;
		TFunction<void()> Select;
	};

	TSharedRef<SWidget> MakeButton(const FString& Label, TFunction<void()> OnPress, TFunction<bool()> IsSelected = nullptr);
	TSharedRef<SWidget> MakeTabButton(const FString& Label, EAethervaleSettingsTab Tab);
	TSharedRef<SWidget> MakePage(EAethervaleSettingsTab Tab);
	void AddHeader(EAethervaleSettingsTab Tab, const FString& Title);
	void AddRow(EAethervaleSettingsTab Tab, const FString& Label, const TSharedRef<SWidget>& Control);
	void AddChoices(EAethervaleSettingsTab Tab, const FString& Label, const TArray<FChoice>& Choices);
	void AddToggle(EAethervaleSettingsTab Tab, const FString& Label, TFunction<bool()> Get, TFunction<void(bool)> Set);
	void AddSlider(EAethervaleSettingsTab Tab, const FString& Label, float Min, float Max, float Step,
		TFunction<float()> Get, TFunction<void(float)> Set, TFunction<FString(float)> Format, bool bDeferUntilRelease = false);
	void FlushDrag();

	void BuildGraphics();
	void BuildSound();
	void BuildInterface();
	TSharedRef<SWidget> BuildConfirmDialogs();

	TSharedPtr<FAethervaleSettingsSession> Session;
	FAethervaleSettingsCloseRequested OnCloseRequested;
	EAethervaleSettingsTab ActiveTab = EAethervaleSettingsTab::Graphics;
	TSharedPtr<SVerticalBox> Pages[3];
	TArray<FString> RowLabels[3];
	FString Status;
	bool bCloseAfterConfirm = false;

	bool bDragging = false;
	bool bHasPending = false;
	bool bAwaitingQuit = false;
	TFunction<void()> OnQuitGame;
	TSharedPtr<SBorder> QuitGameDialog;
	void SetAwaitingQuitGame(bool bAwaiting);
	FString DragId;
	float PendingValue = 0.0f;
	TFunction<void(float)> PendingSet;
};
