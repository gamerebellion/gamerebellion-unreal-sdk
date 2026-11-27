#pragma once

#include "CoreMinimal.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/SCompoundWidget.h"

class FGRWindowModel;
class SScrollBox;
class SVerticalBox;
struct FGRGame;
struct FGRSdkToken;
struct FGRStudio;

/**
 * The Game tab: the account's games (clicking one connects this project to it; five
 * show and the rest scroll), the Integration checklist, and the connected game's
 * settings with Apply.
 */
class SGRGameTab : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGRGameTab) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel);

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	TSharedRef<SWidget> BuildGames();
	TSharedRef<SWidget> BuildIntegration();
	TSharedRef<SWidget> BuildSettings();

	/** Rebuilds the parts made of rows: the games, the checklist, and the options of the combo boxes. */
	void Rebuild();
	void RebuildGames();
	void RebuildChecks();

	/** The height of the first VisibleGames rows, so the rest scroll; unset when there are no more than that. */
	FOptionalSize GamesListHeight() const;

	TSharedPtr<FGRWindowModel> Model;

	/** Set when the model changes; the rows are rebuilt on the next tick, never inside the click that changed them. */
	bool bNeedsRebuild = true;

	TSharedPtr<SScrollBox> GamesScroll;
	TSharedPtr<SVerticalBox> GamesBox;

	/** The connected game last scrolled into view, so a rebuild scrolls only when it changes. */
	TSharedPtr<FGRGame> ScrolledToGame;

	/** Its row, scrolled to on the next tick, once Slate has measured the new rows. */
	TWeakPtr<SWidget> PendingScrollRow;
	TSharedPtr<SVerticalBox> ChecksBox;
	TSharedPtr<SComboBox<TSharedPtr<FGRStudio>>> StudioCombo;
	TSharedPtr<SComboBox<TSharedPtr<FGRSdkToken>>> TokenCombo;
	TArray<TSharedPtr<FGRSdkToken>> TokenOptions;
};
