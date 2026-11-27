#pragma once

#include "CoreMinimal.h"
#include "Window/GRWindowModel.h"

class SWidget;

/** Small building blocks the window's views share. */
namespace GRWidgets
{
	/** The style colour for a message or check state. */
	FSlateColor ColorFor(EGRMessageKind Kind);
	FSlateColor ColorFor(EGRCheckState State);

	/** A wrapping line of text in the message's colour; collapsed while the message is empty. */
	TSharedRef<SWidget> Message(TAttribute<FGRMessage> Message);

	/** A titled card with an optional control on the right of its header. */
	TSharedRef<SWidget> Section(const FText& Title, TSharedRef<SWidget> Content, TSharedPtr<SWidget> HeaderExtra = nullptr);

	/** Muted, wrapping explanatory text. */
	TSharedRef<SWidget> Note(TAttribute<FText> Text);

	/** The brand-coloured primary button. */
	TSharedRef<SWidget> PrimaryButton(TAttribute<FText> Text, FSimpleDelegate OnClicked, TAttribute<bool> IsEnabled = true);

	/** A regular editor button. */
	TSharedRef<SWidget> Button(TAttribute<FText> Text, FSimpleDelegate OnClicked, TAttribute<bool> IsEnabled = true, TAttribute<FText> ToolTip = FText());
}
