#include "Window/SGRSdkWindow.h"

#if GR_EDITOR_SUPPORTED

#include "Style/GRSlateStyle.h"
#include "Window/GRWidgets.h"
#include "Window/GRWindowModel.h"
#include "Window/SGRGameTab.h"
#include "Window/SGRLiveEventsTab.h"
#include "Window/SGRMcpTab.h"
#include "Window/SGRSignInView.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SSegmentedControl.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

void SGRSdkWindow::Construct(const FArguments& InArgs)
{
	Model = MakeShared<FGRWindowModel>();
	Model->Initialize();
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();

	ChildSlot
	[
		SNew(SWidgetSwitcher)
		.WidgetIndex_Lambda([M]() { return M->IsSignedIn() ? 1 : 0; })
		+ SWidgetSwitcher::Slot()
		[
			SNew(SGRSignInView, M)
		]
		+ SWidgetSwitcher::Slot()
		[
			BuildMain()
		]
	];
}

TSharedRef<SWidget> SGRSdkWindow::BuildMain()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(12.0f, 10.0f, 12.0f, 6.0f)
		[
			BuildHeader()
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(12.0f, 0.0f, 12.0f, 8.0f)
		.HAlign(HAlign_Left)
		[
			SNew(SSegmentedControl<EGRTab>)
			.Value_Lambda([M]() { return M->GetSelectedTab(); })
			.OnValueChanged_Lambda([M](EGRTab Tab) { M->SelectTab(Tab); })
			+ SSegmentedControl<EGRTab>::Slot(EGRTab::Game).Text(LOCTEXT("GameTab", "Game"))
			+ SSegmentedControl<EGRTab>::Slot(EGRTab::Mcp).Text(LOCTEXT("McpTab", "MCP"))
			+ SSegmentedControl<EGRTab>::Slot(EGRTab::LiveEvents).Text(LOCTEXT("LiveEventsTab", "Live events"))
		]
		+ SVerticalBox::Slot()
		.FillHeight(1.0f)
		[
			SNew(SWidgetSwitcher)
			.WidgetIndex_Lambda([M]() { return static_cast<int32>(M->GetSelectedTab()); })
			+ SWidgetSwitcher::Slot()
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				.Padding(12.0f, 0.0f, 12.0f, 12.0f)
				[
					SNew(SGRGameTab, M)
				]
			]
			+ SWidgetSwitcher::Slot()
			[
				SNew(SScrollBox)
				+ SScrollBox::Slot()
				.Padding(12.0f, 0.0f, 12.0f, 12.0f)
				[
					SNew(SGRMcpTab, M)
				]
			]
			+ SWidgetSwitcher::Slot()
			.Padding(12.0f, 0.0f, 12.0f, 12.0f)
			[
				SNew(SGRLiveEventsTab)
			]
		];
}

TSharedRef<SWidget> SGRSdkWindow::BuildHeader()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();

	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		.Padding(0.0f, 0.0f, 8.0f, 0.0f)
		[
			SNew(SImage).Image(FGRSlateStyle::Brush("GR.Logo.Small"))
		]
		+ SHorizontalBox::Slot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		[
			SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Heading")).Text(LOCTEXT("HeaderTitle", "GameRebellion"))
		]
		+ SHorizontalBox::Slot()
		.FillWidth(1.0f)
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Center)
		.Padding(8.0f, 0.0f)
		[
			SNew(STextBlock)
			.Font(FGRSlateStyle::Font("GR.Font.Body"))
			.ColorAndOpacity(FSlateColor::UseSubduedForeground())
			.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			.Text_Lambda([M]()
			{
				const TOptional<FGRUser>& User = M->GetUser();
				return User.IsSet() ? FText::FromString(User->Email.IsEmpty() ? User->Name : User->Email) : FText::GetEmpty();
			})
			.ToolTipText_Lambda([M]()
			{
				return M->GetStorageNotice().IsSet()
					? LOCTEXT("SignInNotSaved", "Signed in until the editor closes: this machine has no keyring to save it.")
					: FText::GetEmpty();
			})
		]
		+ SHorizontalBox::Slot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		[
			GRWidgets::Button(LOCTEXT("SignOut", "Sign out"), FSimpleDelegate::CreateLambda([M]() { M->SignOut(); }))
		];
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
