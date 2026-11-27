#include "Window/GRWidgets.h"

#if GR_EDITOR_SUPPORTED

#include "Style/GRSlateStyle.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

FSlateColor GRWidgets::ColorFor(EGRMessageKind Kind)
{
	switch (Kind)
	{
	case EGRMessageKind::Ok: return FGRSlateStyle::Color("GR.Color.Ok");
	case EGRMessageKind::Warn: return FGRSlateStyle::Color("GR.Color.Warn");
	case EGRMessageKind::Error: return FGRSlateStyle::Color("GR.Color.Error");
	default: return FSlateColor::UseSubduedForeground();
	}
}

FSlateColor GRWidgets::ColorFor(EGRCheckState State)
{
	switch (State)
	{
	case EGRCheckState::Done: return FGRSlateStyle::Color("GR.Color.Ok");
	case EGRCheckState::Partial: return FGRSlateStyle::Color("GR.Color.Warn");
	default: return FSlateColor::UseSubduedForeground();
	}
}

TSharedRef<SWidget> GRWidgets::Message(TAttribute<FGRMessage> Message)
{
	return SNew(STextBlock)
		.Font(FGRSlateStyle::Font("GR.Font.Body"))
		.AutoWrapText(true)
		.Text_Lambda([Message]() { return FText::FromString(Message.Get().Text); })
		.ColorAndOpacity_Lambda([Message]() { return ColorFor(Message.Get().Kind); })
		.Visibility_Lambda([Message]() { return Message.Get().IsSet() ? EVisibility::Visible : EVisibility::Collapsed; });
}

TSharedRef<SWidget> GRWidgets::Section(const FText& Title, TSharedRef<SWidget> Content, TSharedPtr<SWidget> HeaderExtra)
{
	return SNew(SBorder)
		.BorderImage(FGRSlateStyle::Brush("GR.Card"))
		.Padding(FMargin(12.0f, 10.0f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Heading"))
					.Text(Title)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					HeaderExtra.IsValid() ? HeaderExtra.ToSharedRef() : SNullWidget::NullWidget
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				Content
			]
		];
}

TSharedRef<SWidget> GRWidgets::Note(TAttribute<FText> Text)
{
	return SNew(STextBlock)
		.Font(FGRSlateStyle::Font("GR.Font.Small"))
		.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		.AutoWrapText(true)
		.Text(Text)
		.Visibility_Lambda([Text]() { return Text.Get().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; });
}

TSharedRef<SWidget> GRWidgets::PrimaryButton(TAttribute<FText> Text, FSimpleDelegate OnClicked, TAttribute<bool> IsEnabled)
{
	return SNew(SButton)
		.ButtonStyle(&FGRSlateStyle::Get().GetWidgetStyle<FButtonStyle>("GR.Button.Primary"))
		.ContentPadding(FMargin(14.0f, 4.0f))
		.HAlign(HAlign_Center)
		.IsEnabled(IsEnabled)
		.OnClicked_Lambda([OnClicked]() { OnClicked.ExecuteIfBound(); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.Font(FGRSlateStyle::Font("GR.Font.BodyBold"))
			.Text(Text)
		];
}

TSharedRef<SWidget> GRWidgets::Button(TAttribute<FText> Text, FSimpleDelegate OnClicked, TAttribute<bool> IsEnabled, TAttribute<FText> ToolTip)
{
	return SNew(SButton)
		.Text(Text)
		.ToolTipText(ToolTip)
		.IsEnabled(IsEnabled)
		.OnClicked_Lambda([OnClicked]() { OnClicked.ExecuteIfBound(); return FReply::Handled(); });
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
