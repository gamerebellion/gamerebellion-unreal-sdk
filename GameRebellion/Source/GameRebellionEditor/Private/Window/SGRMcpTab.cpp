#include "Window/SGRMcpTab.h"

#if GR_EDITOR_SUPPORTED

#include "Mcp/GRMcpBridge.h"
#include "Style/GRSlateStyle.h"
#include "Styling/AppStyle.h"
#include "Window/GRWidgets.h"
#include "Window/GRWindowModel.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

namespace
{
	FSlateColor StateColor(EGRAgentState State)
	{
		switch (State)
		{
		case EGRAgentState::Ready: return FGRSlateStyle::Color("GR.Color.Ok");
		case EGRAgentState::NeedsSignIn: return FGRSlateStyle::Color("GR.Color.Warn");
		case EGRAgentState::Problem: return FGRSlateStyle::Color("GR.Color.Error");
		default: return FSlateColor::UseSubduedForeground();
		}
	}

	TSharedRef<SWidget> ServerRow(const FText& Label, TAttribute<FText> Name, TAttribute<FText> Where)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(0.0f, 2.0f, 12.0f, 2.0f)
			[
				SNew(SBox)
				.MinDesiredWidth(90.0f)
				[
					SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Body")).Text(Label)
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.Padding(0.0f, 2.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.BodyBold")).Text(Name)
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Mono"))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.AutoWrapText(true)
					.Text(Where)
				]
			];
	}
}

void SGRMcpTab::Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel)
{
	Model = InModel;
	TSharedRef<FGRWindowModel> M = InModel;

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 8.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]()
			{
				const FString Problem = M->GetBridgeProblem();
				return Problem.IsEmpty() ? FGRMessage() : FGRMessage(Problem, EGRMessageKind::Error);
			}))
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)[ BuildAgents() ]
		+ SVerticalBox::Slot().AutoHeight()[ BuildServers() ]
	];
}

TSharedRef<SWidget> SGRMcpTab::BuildAgents()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();
	auto IsBusy = [M]() { return M->IsConnecting() || M->IsCheckingAgents(); };

	TSharedRef<SWidget> Refresh = SNew(SButton)
		.ButtonStyle(&FAppStyle::Get(), "SimpleButton")
		.ToolTipText(LOCTEXT("RefreshAgents", "Ask Claude Code again"))
		.IsEnabled_Lambda([IsBusy]() { return !IsBusy(); })
		.OnClicked_Lambda([M]() { M->CheckAgents(); return FReply::Handled(); })
		[
			SNew(SImage).Image(FAppStyle::GetBrush("Icons.Refresh")).ColorAndOpacity(FSlateColor::UseForeground())
		];

	auto NeedsConnect = [M]()
	{
		const EGRAgentState State = M->GetClaudeStatus().State;
		return State == EGRAgentState::NotSetUp;
	};

	return GRWidgets::Section(LOCTEXT("CodingAgents", "Coding agents"),
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Top)
			.Padding(0.0f, 5.0f, 8.0f, 0.0f)
			[
				SNew(SImage)
				.Image(FGRSlateStyle::Brush("GR.Dot"))
				.ColorAndOpacity_Lambda([M]() { return StateColor(M->GetClaudeStatus().State); })
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.BodyBold")).Text(LOCTEXT("ClaudeCode", "Claude Code"))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Body"))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.AutoWrapText(true)
					.Text_Lambda([M]() { return FText::FromString(M->GetClaudeStatus().Detail); })
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(8.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.Visibility_Lambda([NeedsConnect]() { return NeedsConnect() ? EVisibility::Visible : EVisibility::Collapsed; })
				[
					GRWidgets::PrimaryButton(
						MakeAttributeLambda([M]() { return M->IsConnecting() ? LOCTEXT("Connecting", "Connecting…") : LOCTEXT("Connect", "Connect"); }),
						FSimpleDelegate::CreateLambda([M]() { M->ConnectClaudeCode(); }),
						MakeAttributeLambda([IsBusy]() { return !IsBusy(); }))
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(8.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.Visibility_Lambda([NeedsConnect]() { return NeedsConnect() ? EVisibility::Collapsed : EVisibility::Visible; })
				[
					GRWidgets::Button(
						MakeAttributeLambda([M]() { return M->IsConnecting() ? LOCTEXT("Reconnecting", "Connecting…") : LOCTEXT("Reconnect", "Reconnect"); }),
						FSimpleDelegate::CreateLambda([M]() { M->ConnectClaudeCode(); }),
						MakeAttributeLambda([IsBusy]() { return !IsBusy(); }),
						LOCTEXT("ReconnectTip", "Install the relay again and register both servers with Claude Code"))
				]
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 10.0f, 0.0f, 0.0f)
		[
			GRWidgets::Note(LOCTEXT("OtherAgents", "Codex, Cursor, VS Code and Gemini CLI: one-click Connect comes next. For now, Copy config below gives you both servers to paste into their settings."))
		],
		Refresh);
}

TSharedRef<SWidget> SGRMcpTab::BuildServers()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();

	return GRWidgets::Section(LOCTEXT("Servers", "Servers"),
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			ServerRow(LOCTEXT("HostedServer", "gr-mcp"),
				MakeAttributeLambda([M]() { return FText::FromString(M->GetEndpoints().HostedName); }),
				MakeAttributeLambda([M]() { return FText::FromString(M->GetEndpoints().HostedUrl); }))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 6.0f, 0.0f, 0.0f)
		[
			ServerRow(LOCTEXT("LocalServer", "This project"),
				MakeAttributeLambda([M]() { return FText::FromString(M->GetEndpoints().LocalName); }),
				MakeAttributeLambda([M]()
				{
					const FGRMcpEndpoints Endpoints = M->GetEndpoints();
					return FText::FromString(FString::Printf(TEXT("%s --project %s"), *Endpoints.RelayPath, *Endpoints.ProjectPath));
				}))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 4.0f, 0.0f, 0.0f)
		[
			GRWidgets::Note(MakeAttributeLambda([]()
			{
				return FGRMcpBridge::IsRunning()
					? FText::Format(LOCTEXT("BridgeListening", "This editor's bridge is listening on 127.0.0.1:{0}."), FText::AsNumber(FGRMcpBridge::GetPort(), &FNumberFormattingOptions::DefaultNoGrouping()))
					: FText::GetEmpty();
			}))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 10.0f, 0.0f, 0.0f)
		[
			SNew(SWrapBox)
			.UseAllottedSize(true)
			.InnerSlotPadding(FVector2D(6.0f, 6.0f))
			+ SWrapBox::Slot()
			[
				GRWidgets::Button(LOCTEXT("CopyConfig", "Copy config"), FSimpleDelegate::CreateLambda([M]() { M->CopyGenericConfig(); }), true,
					LOCTEXT("CopyConfigTip", "Both servers as an mcpServers block, for Cursor, Gemini CLI, VS Code or a .mcp.json"))
			]
			+ SWrapBox::Slot()
			[
				GRWidgets::Button(LOCTEXT("CopyCodex", "Copy for Codex"), FSimpleDelegate::CreateLambda([M]() { M->CopyCodexConfig(); }), true,
					LOCTEXT("CopyCodexTip", "Both servers for ~/.codex/config.toml"))
			]
			+ SWrapBox::Slot()
			[
				GRWidgets::Button(LOCTEXT("CopyClaude", "Copy claude commands"), FSimpleDelegate::CreateLambda([M]() { M->CopyClaudeCommands(); }), true,
					LOCTEXT("CopyClaudeTip", "The two claude mcp add commands Connect runs, to run yourself"))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 8.0f, 0.0f, 0.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]() { return M->GetMcpMessage(); }))
		]);
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
