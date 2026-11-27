#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "GrEditorEventCapture.h"
#include "Live/GRCallSite.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class ITableRow;
class STableViewBase;

/** One row of the Live events tab: a captured event, with its call site worked out once. */
struct FGRLiveEvent
{
	FGrCapturedEvent Event;

	bool bDescribed = false;

	/** Set once the call stack has been symbolized; until then the site reads "…". */
	bool bResolved = false;
	TOptional<FGRCodeSite> Code;
	TArray<FString> Frames;

	FString Time;
	FString Payload;
	FString Site;
	FString Details;

	bool IsDropped() const { return !Event.Problem.IsEmpty(); }
	bool IsHeld() const { return !Event.Note.IsEmpty(); }
};

/**
 * The Live events tab: every GameRebellion Track call made in Play In Editor, with the C++
 * line or Blueprint node that sent it (UE_EDITOR_MCP_PLAN.md, Phase 4). A virtualized list,
 * refreshed at most four times a second; double-click opens where the event came from.
 */
class SGRLiveEventsTab : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGRLiveEventsTab) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	void Refresh();

	/** Time, payload and the parts of the details that don't need symbols. */
	void Describe(FGRLiveEvent& Item) const;

	/** The site and call stack, once symbolized. */
	void ApplyStack(FGRLiveEvent& Item, const FGRResolvedStack& Stack) const;

	/** Symbolizes the stacks of events not resolved yet, on a worker on macOS. */
	void ResolvePending();
	void FinishResolving();

	TSharedRef<ITableRow> MakeRow(TSharedPtr<FGRLiveEvent> Item, const TSharedRef<STableViewBase>& Owner);
	void Open(TSharedPtr<FGRLiveEvent> Item) const;

	FText Summary() const;
	bool IsPlaying() const;

	TArray<TSharedPtr<FGRLiveEvent>> Items;
	TMap<uint64, TSharedPtr<FGRLiveEvent>> BySequence;
	TSharedPtr<SListView<TSharedPtr<FGRLiveEvent>>> List;
	uint32 ShownVersion = MAX_uint32;
	TOptional<TFuture<TArray<FGRResolvedStack>>> Resolving;
	TArray<uint64> ResolvingSequences;
	double NextRefresh = 0.0;
};
