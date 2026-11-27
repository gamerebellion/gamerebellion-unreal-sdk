#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class FGRWindowModel;

/**
 * The GameRebellion tab: the sign-in screen while signed out; otherwise a header (logo,
 * who's signed in, Sign out) over the Game, MCP and Live events tabs. Owns the model.
 */
class SGRSdkWindow : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGRSdkWindow) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	TSharedRef<SWidget> BuildMain();
	TSharedRef<SWidget> BuildHeader();

	TSharedPtr<FGRWindowModel> Model;
};
