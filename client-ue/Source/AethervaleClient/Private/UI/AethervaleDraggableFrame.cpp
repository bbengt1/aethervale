#include "UI/AethervaleDraggableFrame.h"

#include "Dom/JsonObject.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

FString FAethervaleHudLayoutStore::GetDefaultLayoutFilePath()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"), TEXT("AethervaleHudLayout.json"));
}

FVector2D FAethervaleHudLayoutStore::ClampFrameOffsetToViewport(
	FVector2D Offset,
	FVector2D DefaultAnchorPos,
	FVector2D FrameSize,
	FVector2D ViewportSize)
{
	if (ViewportSize.X <= 1.0f || ViewportSize.Y <= 1.0f)
	{
		return Offset;
	}
	const float MaxX = FMath::Max(0.0f, ViewportSize.X - FMath::Max(0.0f, FrameSize.X));
	const float MaxY = FMath::Max(0.0f, ViewportSize.Y - FMath::Max(0.0f, FrameSize.Y));
	const float DesiredX = DefaultAnchorPos.X + Offset.X;
	const float DesiredY = DefaultAnchorPos.Y + Offset.Y;
	const float ClampedX = FMath::Clamp(DesiredX, 0.0f, MaxX);
	const float ClampedY = FMath::Clamp(DesiredY, 0.0f, MaxY);
	return FVector2D(ClampedX - DefaultAnchorPos.X, ClampedY - DefaultAnchorPos.Y);
}

FString FAethervaleHudLayoutStore::SerializeHudLayoutJson(const TMap<FString, FVector2D>& Offsets)
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetNumberField(TEXT("version"), 1);

	TSharedRef<FJsonObject> FramesObj = MakeShared<FJsonObject>();
	TArray<FString> Keys;
	Offsets.GetKeys(Keys);
	Keys.Sort();
	for (const FString& Key : Keys)
	{
		const FVector2D& Off = Offsets[Key];
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetNumberField(TEXT("x"), static_cast<double>(Off.X));
		Entry->SetNumberField(TEXT("y"), static_cast<double>(Off.Y));
		FramesObj->SetObjectField(Key, Entry);
	}
	Root->SetObjectField(TEXT("frames"), FramesObj);

	FString Output;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Output);
	FJsonSerializer::Serialize(Root, Writer);
	return Output;
}

bool FAethervaleHudLayoutStore::DeserializeHudLayoutJson(const FString& JsonText, TMap<FString, FVector2D>& OutOffsets)
{
	OutOffsets.Reset();
	if (JsonText.IsEmpty())
	{
		return false;
	}

	TSharedPtr<FJsonObject> Root;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}

	const TSharedPtr<FJsonObject>* FramesObj = nullptr;
	if (!Root->TryGetObjectField(TEXT("frames"), FramesObj) || !FramesObj || !FramesObj->IsValid())
	{
		return false;
	}

	for (const auto& Pair : (*FramesObj)->Values)
	{
		const TSharedPtr<FJsonObject>* Entry = nullptr;
		if (Pair.Value.IsValid() && Pair.Value->TryGetObject(Entry) && Entry && Entry->IsValid())
		{
			double X = 0.0;
			double Y = 0.0;
			if ((*Entry)->TryGetNumberField(TEXT("x"), X) && (*Entry)->TryGetNumberField(TEXT("y"), Y))
			{
				if (FMath::IsFinite(X) && FMath::IsFinite(Y))
				{
					OutOffsets.Add(FString(Pair.Key), FVector2D(static_cast<float>(X), static_cast<float>(Y)));
				}
			}
		}
	}
	return true;
}

bool FAethervaleHudLayoutStore::LoadFromFile(const FString& FilePath, TMap<FString, FVector2D>& OutOffsets)
{
	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *FilePath))
	{
		return false;
	}
	return DeserializeHudLayoutJson(JsonText, OutOffsets);
}

bool FAethervaleHudLayoutStore::SaveToFile(const FString& FilePath, const TMap<FString, FVector2D>& Offsets)
{
	const FString Dir = FPaths::GetPath(FilePath);
	if (!Dir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Dir, true);
	}
	const FString JsonText = SerializeHudLayoutJson(Offsets);
	return FFileHelper::SaveStringToFile(JsonText, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void SAethervaleDraggableFrame::Construct(const FArguments& InArgs)
{
	FrameId = InArgs._FrameId;
	OnOffsetCommitted = InArgs._OnOffsetCommitted;
	SetFrameOffset(InArgs._InitialOffset);

	ChildSlot
	[
		InArgs._Content.Widget
	];
}

void SAethervaleDraggableFrame::SetFrameOffset(FVector2D NewOffset)
{
	CurrentOffset = NewOffset;
	SetRenderTransform(FSlateRenderTransform(CurrentOffset));
}

void SAethervaleDraggableFrame::ResetOffset()
{
	bDragging = false;
	SetFrameOffset(FVector2D::ZeroVector);
}

void SAethervaleDraggableFrame::ClampToGeometry(const FGeometry& MyGeometry, const FVector2D& ViewportSize)
{
	const float Scale = FMath::Max(0.01f, MyGeometry.Scale);
	const FVector2D FrameSize = MyGeometry.GetLocalSize();
	if (FrameSize.X <= 0.5 || FrameSize.Y <= 0.5 || ViewportSize.X <= 1.0 || ViewportSize.Y <= 1.0)
	{
		return;
	}
	FVector2D WinOrigin = FVector2D::ZeroVector;
	if (FSlateApplication::IsInitialized())
	{
		if (const TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(AsShared()))
		{
			WinOrigin = Window->GetPositionInScreen() / Scale;
		}
	}
	const FVector2D CurrentPos = (MyGeometry.GetAbsolutePosition() / Scale) - WinOrigin;
	const FVector2D DefaultAnchorPos = CurrentPos - CurrentOffset;
	const FVector2D Clamped = FAethervaleHudLayoutStore::ClampFrameOffsetToViewport(
		CurrentOffset, DefaultAnchorPos, FrameSize, ViewportSize);
	if (!Clamped.Equals(CurrentOffset, 0.5f))
	{
		SetFrameOffset(Clamped);
	}
}

void SAethervaleDraggableFrame::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

	if (bDragging || !FSlateApplication::IsInitialized())
	{
		return;
	}
	if (const TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(AsShared()))
	{
		const float Scale = FMath::Max(0.01f, AllottedGeometry.Scale);
		const FVector2D WinSize = Window->GetClientSizeInScreen() / Scale;
		if (WinSize.X > 1.0 && WinSize.Y > 1.0 && !WinSize.Equals(LastClampedViewportSize, 1.0))
		{
			LastClampedViewportSize = WinSize;
			ClampToGeometry(AllottedGeometry, WinSize);
		}
	}
}

FReply SAethervaleDraggableFrame::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		bDragging = true;
		DragStartOffset = CurrentOffset;
		DragStartScreenPos = MouseEvent.GetScreenSpacePosition();
		return FReply::Handled().CaptureMouse(SharedThis(this));
	}
	// Consume other clicks on the HUD frame so they don't leak into 3D camera drag.
	return FReply::Handled();
}

FReply SAethervaleDraggableFrame::OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (!bDragging)
	{
		return FReply::Unhandled();
	}

	const float Scale = FMath::Max(0.01f, MyGeometry.Scale);
	const FVector2D DeltaLocal = (MouseEvent.GetScreenSpacePosition() - DragStartScreenPos) / Scale;
	FVector2D Candidate = DragStartOffset + DeltaLocal;

	// Clamp live to active viewport if available.
	if (FSlateApplication::IsInitialized())
	{
		const FVector2D FrameSize = MyGeometry.GetLocalSize();
		const TSharedPtr<SWindow> Window = FSlateApplication::Get().FindWidgetWindow(AsShared());
		if (Window.IsValid())
		{
			const FVector2D WinSize = Window->GetClientSizeInScreen() / Scale;
			const FVector2D WinOrigin = Window->GetPositionInScreen() / Scale;
			const FVector2D CurLocalPos = (MyGeometry.GetAbsolutePosition() / Scale) - WinOrigin;
			const FVector2D DefaultAnchor = CurLocalPos - CurrentOffset;
			Candidate = FAethervaleHudLayoutStore::ClampFrameOffsetToViewport(
				Candidate, DefaultAnchor, FrameSize, WinSize);
		}
	}

	SetFrameOffset(Candidate);
	return FReply::Handled();
}

FReply SAethervaleDraggableFrame::OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (bDragging && MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		bDragging = false;
		OnOffsetCommitted.ExecuteIfBound(FrameId, CurrentOffset);
		return FReply::Handled().ReleaseMouseCapture();
	}
	return FReply::Handled();
}
