#include "Window/SGRGameTab.h"

#if GR_EDITOR_SUPPORTED

#include "Style/GRSlateStyle.h"
#include "Styling/AppStyle.h"
#include "Window/GRWidgets.h"
#include "Window/GRWindowModel.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

namespace
{
	/** Rows the games list shows before it scrolls. */
	constexpr int32 VisibleGames = 5;

	/** Space under each game row. */
	constexpr float GameRowGap = 4.0f;

	FText StudioLabel(const TSharedPtr<FGRStudio>& Studio)
	{
		if (!Studio.IsValid())
		{
			return LOCTEXT("NoStudio", "No studio");
		}
		return Studio->RoleName.IsEmpty()
			? FText::FromString(Studio->Name)
			: FText::Format(LOCTEXT("StudioWithRole", "{0} ({1})"), FText::FromString(Studio->Name), FText::FromString(Studio->RoleName));
	}

	FText TokenLabel(const TSharedPtr<FGRSdkToken>& Token)
	{
		if (!Token.IsValid())
		{
			return FText::GetEmpty();
		}
		const FString Tail = Token->Value.Len() > 4 ? Token->Value.Right(4) : Token->Value;
		return FText::Format(LOCTEXT("TokenOption", "{0} (…{1})"), FText::FromString(Token->Label), FText::FromString(Tail));
	}
}

void SGRGameTab::Construct(const FArguments& InArgs, const TSharedRef<FGRWindowModel>& InModel)
{
	Model = InModel;

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)[ BuildGames() ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)[ BuildIntegration() ]
		+ SVerticalBox::Slot().AutoHeight()[ BuildSettings() ]
	];

	InModel->OnChanged.AddSPLambda(this, [this]() { bNeedsRebuild = true; });
	Rebuild();
}

void SGRGameTab::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

	// Before any rebuild: the row was made last tick and has been measured since.
	if (const TSharedPtr<SWidget> Row = PendingScrollRow.Pin())
	{
		PendingScrollRow.Reset();
		GamesScroll->ScrollDescendantIntoView(Row, false, EDescendantScrollDestination::IntoView);
	}

	if (bNeedsRebuild)
	{
		Rebuild();
	}
}

void SGRGameTab::Rebuild()
{
	bNeedsRebuild = false;
	RebuildGames();
	RebuildChecks();

	if (StudioCombo.IsValid())
	{
		StudioCombo->RefreshOptions();
		StudioCombo->SetSelectedItem(Model->GetSelectedStudio());
	}

	TokenOptions.Reset();
	if (const TSharedPtr<FGRGame> Game = Model->GetSelectedGame())
	{
		TokenOptions = Game->SdkTokens;
	}
	if (TokenCombo.IsValid())
	{
		TokenCombo->RefreshOptions();
		TokenCombo->SetSelectedItem(Model->GetSelectedToken());
	}
}

// ---- Games -----------------------------------------------------------------------

TSharedRef<SWidget> SGRGameTab::BuildGames()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();

	TSharedRef<SWidget> Refresh = SNew(SButton)
		.ButtonStyle(&FAppStyle::Get(), "SimpleButton")
		.ToolTipText(LOCTEXT("ReloadGames", "Load your studios and games again"))
		.IsEnabled_Lambda([M]() { return !M->IsLoadingGames(); })
		.OnClicked_Lambda([M]() { M->ReloadGames(); return FReply::Handled(); })
		[
			SNew(SImage).Image(FAppStyle::GetBrush("Icons.Refresh")).ColorAndOpacity(FSlateColor::UseForeground())
		];

	return GRWidgets::Section(LOCTEXT("Games", "Games"),
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([M]() { return M->GetStudios().Num() > 1 ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 8.0f, 0.0f)
			[
				SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Body")).Text(LOCTEXT("Studio", "Studio"))
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			[
				SAssignNew(StudioCombo, SComboBox<TSharedPtr<FGRStudio>>)
				.OptionsSource(&M->GetStudios())
				.IsEnabled_Lambda([M]() { return !M->IsLoadingGames(); })
				.OnGenerateWidget_Lambda([](TSharedPtr<FGRStudio> Studio) -> TSharedRef<SWidget> { return SNew(STextBlock).Text(StudioLabel(Studio)); })
				.OnSelectionChanged_Lambda([M](TSharedPtr<FGRStudio> Studio, ESelectInfo::Type Type)
				{
					if (Type != ESelectInfo::Direct)
					{
						M->SelectStudio(Studio);
					}
				})
				[
					SNew(STextBlock).Text_Lambda([M]() { return StudioLabel(M->GetSelectedStudio()); })
				]
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SBox)
			.HeightOverride_Lambda([this]() { return GamesListHeight(); })
			[
				SAssignNew(GamesScroll, SScrollBox)
				+ SScrollBox::Slot()
				[
					SAssignNew(GamesBox, SVerticalBox)
				]
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 4.0f, 0.0f, 0.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]()
			{
				if (M->IsLoadingGames())
				{
					return FGRMessage(TEXT("Loading your games…"));
				}
				if (M->GetGamesMessage().IsSet())
				{
					return M->GetGamesMessage();
				}
				if (M->GetStudios().Num() == 0)
				{
					return FGRMessage(TEXT("Your account isn't in a studio yet. Create one, or ask to be invited, in the GameRebellion dashboard."), EGRMessageKind::Warn);
				}
				if (M->GetGames().Num() == 0)
				{
					return FGRMessage(TEXT("This studio has no games yet. Add one in the GameRebellion dashboard."), EGRMessageKind::Warn);
				}
				return FGRMessage();
			}))
		],
		Refresh);
}

void SGRGameTab::RebuildGames()
{
	if (!GamesBox.IsValid())
	{
		return;
	}

	GamesBox->ClearChildren();
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();
	TSharedPtr<SWidget> SelectedRow;
	for (const TSharedPtr<FGRGame>& Game : M->GetGames())
	{
		const bool bSelected = Game == M->GetSelectedGame();
		const bool bLocked = Game->bIsDisabled;

		TArray<FString> Meta;
		const FString Studio = M->StudioName(Game);
		if (!Studio.IsEmpty()) Meta.Add(Studio);
		if (!Game->Genre.IsEmpty()) Meta.Add(Game->Genre);
		if (!Game->Platform.IsEmpty()) Meta.Add(Game->Platform);
		if (bLocked) Meta.Add(TEXT("disabled by the studio's plan"));

		const FSlateBrush* Icon = bLocked ? FAppStyle::GetBrush("Icons.Lock")
			: bSelected ? FAppStyle::GetBrush("Icons.SuccessWithColor")
			: FAppStyle::GetBrush("Icons.CircleArrowDown");

		TSharedRef<SWidget> Row = SNew(SBorder)
			.BorderImage(FGRSlateStyle::Brush(bSelected ? "GR.Row.Selected" : "GR.Row"))
			.Padding(0.0f)
			[
				SNew(SButton)
				.ButtonStyle(&FAppStyle::Get(), "SimpleButton")
				.ContentPadding(FMargin(8.0f, 6.0f))
				.IsEnabled(!bLocked || bSelected)
				.ToolTipText(bLocked
					? LOCTEXT("LockedGame", "Disabled by the studio's plan: GameRebellion sends no SDK key for it.")
					: LOCTEXT("ConnectGame", "Connect this project to this game"))
				.OnClicked_Lambda([M, Game]() { M->SelectGame(Game); return FReply::Handled(); })
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(SImage)
						.Image(Icon)
						.ColorAndOpacity(bSelected || bLocked ? FSlateColor::UseForeground() : FSlateColor::UseSubduedForeground())
						.Visibility(bSelected || bLocked ? EVisibility::Visible : EVisibility::Hidden)
					]
					+ SHorizontalBox::Slot()
					.FillWidth(1.0f)
					.VAlign(VAlign_Center)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(STextBlock)
							.Font(FGRSlateStyle::Font(bSelected ? "GR.Font.BodyBold" : "GR.Font.Body"))
							.Text(FText::FromString(Game->Name))
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						[
							SNew(STextBlock)
							.Font(FGRSlateStyle::Font("GR.Font.Small"))
							.ColorAndOpacity(FSlateColor::UseSubduedForeground())
							.Text(FText::FromString(FString::Join(Meta, TEXT(" · "))))
						]
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SBorder)
						.BorderImage(FGRSlateStyle::Brush("GR.Badge"))
						.Padding(FMargin(8.0f, 1.0f))
						.Visibility(bSelected ? EVisibility::Visible : EVisibility::Collapsed)
						[
							SNew(STextBlock)
							.Font(FGRSlateStyle::Font("GR.Font.Small"))
							.Text(LOCTEXT("Connected", "Connected"))
						]
					]
				]
			];

		GamesBox->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, GameRowGap)
		[
			Row
		];

		if (bSelected)
		{
			SelectedRow = Row;
		}
	}

	// Bring the connected game into view when it changes, also after the list loads.
	const TSharedPtr<FGRGame> Selected = M->GetSelectedGame();
	if (Selected != ScrolledToGame)
	{
		ScrolledToGame = Selected;
		PendingScrollRow = SelectedRow;
	}
}

FOptionalSize SGRGameTab::GamesListHeight() const
{
	FChildren* Rows = GamesBox.IsValid() ? GamesBox->GetChildren() : nullptr;
	if (Rows == nullptr || Rows->Num() <= VisibleGames)
	{
		return FOptionalSize();
	}

	// Desired sizes are fresh here: Slate measures the rows before the box that holds them.
	float Height = 0.0f;
	for (int32 Index = 0; Index < VisibleGames; ++Index)
	{
		Height += Rows->GetChildAt(Index)->GetDesiredSize().Y + GameRowGap;
	}
	return Height;
}

// ---- Integration -----------------------------------------------------------------

TSharedRef<SWidget> SGRGameTab::BuildIntegration()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();
	TSharedRef<SWidget> Refresh = SNew(SButton)
		.ButtonStyle(&FAppStyle::Get(), "SimpleButton")
		.ToolTipText(LOCTEXT("RefreshIntegration", "Check the project again"))
		.OnClicked_Lambda([M]() { M->RefreshIntegration(); return FReply::Handled(); })
		[
			SNew(SImage).Image(FAppStyle::GetBrush("Icons.Refresh")).ColorAndOpacity(FSlateColor::UseForeground())
		];

	return GRWidgets::Section(LOCTEXT("Integration", "Integration"), SAssignNew(ChecksBox, SVerticalBox), Refresh);
}

void SGRGameTab::RebuildChecks()
{
	if (!ChecksBox.IsValid())
	{
		return;
	}

	ChecksBox->ClearChildren();
	for (const FGRCheck& Check : Model->GetChecks())
	{
		ChecksBox->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 2.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 8.0f, 0.0f)
			[
				SNew(SImage)
				.Image(FGRSlateStyle::Brush("GR.Dot"))
				.ColorAndOpacity(GRWidgets::ColorFor(Check.State))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 12.0f, 0.0f)
			[
				SNew(SBox)
				.MinDesiredWidth(120.0f)
				[
					SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Body")).Text(FText::FromString(Check.Label))
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Font(FGRSlateStyle::Font("GR.Font.Body"))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
				.AutoWrapText(true)
				.Text(FText::FromString(Check.Detail))
			]
		];
	}
}

// ---- Game settings ---------------------------------------------------------------

TSharedRef<SWidget> SGRGameTab::BuildSettings()
{
	TSharedRef<FGRWindowModel> M = Model.ToSharedRef();
	auto HasKey = [M]() { return !M->GetApiKey().IsEmpty(); };

	auto Label = [](const FText& Text)
	{
		return SNew(SBox)
			.MinDesiredWidth(110.0f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Body")).Text(Text)
			];
	};

	return GRWidgets::Section(LOCTEXT("GameSettings", "Game settings"),
		SNew(SVerticalBox)
		.IsEnabled_Lambda([M]() { return M->GetSelectedGame().IsValid(); })
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[ Label(LOCTEXT("ApiKey", "API key")) ]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Font(FGRSlateStyle::Font("GR.Font.Mono"))
				.Text_Lambda([M]() { return FText::FromString(M->GetApiKeyDisplay()); })
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(4.0f, 0.0f, 0.0f, 0.0f)
			[
				GRWidgets::Button(
					MakeAttributeLambda([M]() { return M->IsKeyRevealed() ? LOCTEXT("Hide", "Hide") : LOCTEXT("Show", "Show"); }),
					FSimpleDelegate::CreateLambda([M]() { M->ToggleKeyReveal(); }),
					MakeAttributeLambda(HasKey))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(4.0f, 0.0f, 0.0f, 0.0f)
			[
				GRWidgets::Button(LOCTEXT("Copy", "Copy"), FSimpleDelegate::CreateLambda([M]() { M->CopyKey(); }), MakeAttributeLambda(HasKey))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			.Visibility_Lambda([M]()
			{
				const TSharedPtr<FGRGame> Game = M->GetSelectedGame();
				return Game.IsValid() && Game->SdkTokens.Num() > 1 ? EVisibility::Visible : EVisibility::Collapsed;
			})
			+ SHorizontalBox::Slot().AutoWidth()[ Label(LOCTEXT("Key", "Key")) ]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			[
				SAssignNew(TokenCombo, SComboBox<TSharedPtr<FGRSdkToken>>)
				.OptionsSource(&TokenOptions)
				.OnGenerateWidget_Lambda([](TSharedPtr<FGRSdkToken> Token) -> TSharedRef<SWidget> { return SNew(STextBlock).Text(TokenLabel(Token)); })
				.OnSelectionChanged_Lambda([M](TSharedPtr<FGRSdkToken> Token, ESelectInfo::Type Type)
				{
					if (Type != ESelectInfo::Direct)
					{
						M->SelectToken(Token);
					}
				})
				[
					SNew(STextBlock).Text_Lambda([M]() { return TokenLabel(M->GetSelectedToken()); })
				]
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]() { return M->GetKeyNotice(); }))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]()
			{
				const FString Note = M->GetKeyEnvironmentNote();
				return Note.IsEmpty() ? FGRMessage() : FGRMessage(Note, EGRMessageKind::Warn);
			}))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 10.0f)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([M]() { return M->GetAutoInitialize() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([M](ECheckBoxState State) { M->SetAutoInitialize(State == ECheckBoxState::Checked); })
			.ToolTipText(LOCTEXT("AutoInitTip", "Auto Initialize: the SDK starts when the game instance starts. Turn it off to start it yourself with InitSDK(), for example after a consent prompt."))
			[
				SNew(STextBlock).Font(FGRSlateStyle::Font("GR.Font.Body")).Text(LOCTEXT("AutoInit", "Start the SDK with the game"))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SWrapBox)
			.UseAllottedSize(true)
			.InnerSlotPadding(FVector2D(6.0f, 6.0f))
			+ SWrapBox::Slot()
			[
				GRWidgets::PrimaryButton(LOCTEXT("Apply", "Apply to project"),
					FSimpleDelegate::CreateLambda([M]() { M->Apply(); }),
					MakeAttributeLambda(HasKey))
			]
			+ SWrapBox::Slot()
			[
				GRWidgets::Button(LOCTEXT("AllSettings", "All settings…"),
					FSimpleDelegate::CreateLambda([M]() { M->OpenProjectSettings(); }),
					true,
					LOCTEXT("AllSettingsTip", "Project Settings > Plugins > GameRebellion: batching, consent, metrics and the rest"))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 8.0f, 0.0f, 0.0f)
		[
			GRWidgets::Message(MakeAttributeLambda([M]() { return M->GetSettingsMessage(); }))
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 6.0f, 0.0f, 0.0f)
		[
			GRWidgets::Note(LOCTEXT("ApplyNote", "Apply writes the key, Environment = Production and Auto Initialize to Config/DefaultGame.ini, which you commit with the project. The key ships inside the game either way."))
		]);
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
