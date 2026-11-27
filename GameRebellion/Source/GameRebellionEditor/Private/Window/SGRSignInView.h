#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class FGRWindowModel;

/** The signed-out screen: logo and Sign in with GameRebellion. It always signs in to Production, with no server settings. */
class SGRSignInView : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGRSignInView) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel);

private:
	TSharedPtr<FGRWindowModel> Model;
};
