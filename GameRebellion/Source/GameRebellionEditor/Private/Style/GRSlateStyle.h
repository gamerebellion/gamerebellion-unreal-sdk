#pragma once

#include "CoreMinimal.h"
#include "Styling/ISlateStyle.h"

/**
 * Every colour, brush and font the GameRebellion window uses, by name. Widget code
 * asks for "GR.Color.Ok" or "GR.Button.Primary" and never writes a colour itself, so
 * the look lives in one file. Neutral colours come from the editor's own style, so the
 * tab follows editor themes; the brand magenta is kept for the primary action.
 */
class FGRSlateStyle
{
public:
	static void Initialize();
	static void Shutdown();

	static const ISlateStyle& Get();
	static FName GetStyleSetName();

	static const FSlateBrush* Brush(FName Name) { return Get().GetBrush(Name); }
	static FSlateFontInfo Font(FName Name) { return Get().GetFontStyle(Name); }
	static FSlateColor Color(FName Name) { return Get().GetSlateColor(Name); }

private:
	static TSharedPtr<class FSlateStyleSet> Instance;
};
