#include "Window/SGRSignInView.h"

#if GR_EDITOR_SUPPORTED

#include "Style/GRSlateStyle.h"
#include "Window/GRWidgets.h"
#include "Window/GRWindowModel.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

void SGRSignInView::Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel)
{
	Model = InModel;
	TSharedRef<FGRWindowModel> M = InModel;

	auto IsSigningIn = [M]() { return M->GetAuthPhase() == EGRAuthPhase::SigningIn; };

	ChildSlot
	[
		SNew(SScrollBox)
		+ SScrollBox::Slot()
		.HAlign(HAlign_Center)
		.Padding(16.0f, 32.0f)
		[
			SNew(SBox)
			.MaxDesiredWidth(380.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.HAlign(HAlign_Center)
				[
					SNew(SImage).Image(FGRSlateStyle::Brush("GR.Logo.Large"))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.HAlign(HAlign_Center)
				.Padding(0.0f, 12.0f, 0.0f, 4.0f)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Title"))
					.Text(LOCTEXT("SignInTitle", "GameRebellion"))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 16.0f)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Body"))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.Justification(ETextJustify::Center)
					.AutoWrapText(true)
					.Text(LOCTEXT("SignInSubtitle", "Sign in to connect this project to your game, follow its integration and set up your AI agent."))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.HAlign(HAlign_Center)
				[
					SNew(SBox)
					.Visibility_Lambda([IsSigningIn]() { return IsSigningIn() ? EVisibility::Collapsed : EVisibility::Visible; })
					[
						GRWidgets::PrimaryButton(LOCTEXT("SignIn", "Sign in with GameRebellion"),
							FSimpleDelegate::CreateLambda([M]() { M->SignIn(); }))
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.HAlign(HAlign_Center)
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([IsSigningIn]() { return IsSigningIn() ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(STextBlock)
						.Font(FGRSlateStyle::Font("GR.Font.Body"))
						.Justification(ETextJustify::Center)
						.AutoWrapText(true)
						.Text(LOCTEXT("Waiting", "Finish signing in in your browser. This window updates when you're done."))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.HAlign(HAlign_Center)
					[
						GRWidgets::Button(LOCTEXT("CancelSignIn", "Cancel"), FSimpleDelegate::CreateLambda([M]() { M->CancelSignIn(); }))
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 12.0f, 0.0f, 0.0f)
				[
					GRWidgets::Message(MakeAttributeLambda([M]() { return M->GetAccountMessage(); }))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 8.0f, 0.0f, 0.0f)
				[
					GRWidgets::Message(MakeAttributeLambda([M]() { return M->GetStorageNotice(); }))
				]
			]
		]
	];
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
