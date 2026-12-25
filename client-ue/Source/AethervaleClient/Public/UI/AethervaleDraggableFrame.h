#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

DECLARE_DELEGATE_TwoParams(FAethervaleFrameOffsetCommitted, const FString& /*FrameId*/, FVector2D /*NewOffset*/);

/**
 * Pure C++ HUD layout math and JSON persistence for AethervaleHudLayout.json (ADR-0014 §2.3).
 */
struct AETHERVALECLIENT_API FAethervaleHudLayoutStore
{
	static FString GetDefaultLayoutFilePath();

	/**
	 * Clamp a frame's user offset so its rectangle [DefaultAnchorPos + Offset, +FrameSize]
	 * stays fully inside [0, ViewportSize].
	 */
	static FVector2D ClampFrameOffsetToViewport(
		FVector2D Offset,
		FVector2D DefaultAnchorPos,
		FVector2D FrameSize,
		FVector2D ViewportSize);

	static FString SerializeHudLayoutJson(const TMap<FString, FVector2D>& Offsets);
	static bool DeserializeHudLayoutJson(const FString& JsonText, TMap<FString, FVector2D>& OutOffsets);

	static bool LoadFromFile(const FString& FilePath, TMap<FString, FVector2D>& OutOffsets);
	static bool SaveToFile(const FString& FilePath, const TMap<FString, FVector2D>& Offsets);
};

/**
 * Reusable movable HUD container with viewport clamping and input-isolation guards so
 * dragging or clicking a HUD frame never leaks mouse events into 3D camera rotation.
 */
class AETHERVALECLIENT_API SAethervaleDraggableFrame : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleDraggableFrame)
		: _FrameId(TEXT("frame"))
		, _InitialOffset(FVector2D::ZeroVector)
	{}
		SLATE_ARGUMENT(FString, FrameId)
		SLATE_ARGUMENT(FVector2D, InitialOffset)
		SLATE_EVENT(FAethervaleFrameOffsetCommitted, OnOffsetCommitted)
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	const FString& GetFrameId() const { return FrameId; }
	FVector2D GetFrameOffset() const { return CurrentOffset; }
	void SetFrameOffset(FVector2D NewOffset);
	void ResetOffset();
	void ClampToGeometry(const FGeometry& MyGeometry, const FVector2D& ViewportSize);

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	FString FrameId;
	FVector2D CurrentOffset = FVector2D::ZeroVector;
	FVector2D DragStartOffset = FVector2D::ZeroVector;
	FVector2D DragStartScreenPos = FVector2D::ZeroVector;
	FVector2D LastClampedViewportSize = FVector2D::ZeroVector;
	bool bDragging = false;
	FAethervaleFrameOffsetCommitted OnOffsetCommitted;
};
