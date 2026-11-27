#include "Window/SGRLiveEventsTab.h"

#if GR_EDITOR_SUPPORTED

#include "Async/Async.h"
#include "Editor.h"
#include "GameRebellionSettings.h"
#include "Style/GRSlateStyle.h"
#include "Auth/GRAuthConfig.h"
#include "Window/GRWidgets.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

namespace
{
	constexpr double RefreshSeconds = 0.25;
}

void SGRLiveEventsTab::Construct(const FArguments& InArgs)
{
	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Font(FGRSlateStyle::Font("GR.Font.BodyBold"))
				.Text_Lambda([this]() { return Summary(); })
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			[
				GRWidgets::Button(LOCTEXT("ClearEvents", "Clear"),
					FSimpleDelegate::CreateLambda([]() { FGrEditorEventCapture::Clear(); }),
					MakeAttributeLambda([this]() { return Items.Num() > 0; }))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SBox)
			.Visibility_Lambda([this]() { return Items.IsEmpty() ? EVisibility::Visible : EVisibility::Collapsed; })
			[
				GRWidgets::Note(MakeAttributeLambda([]()
				{
					const FString Environment = FGRAuthConfig::EnvironmentName(GetDefault<UGameRebellionSettings>()->Environment);
					return FText::Format(LOCTEXT("LiveEmpty",
						"Play in the editor: every GameRebellion event your game sends shows up here, with the C++ line or Blueprint node that sent it, "
						"next to the SDK's own session_start, session_stop and consent, dimmed. Events the SDK drops or holds back are marked, with the reason. "
						"In Play In Editor the SDK really sends, to the environment in Project Settings ({0}), the same as a build. "
						"Its periodic health events (FPS, memory) aren't listed."), FText::FromString(Environment));
				}))
			]
		]
		+ SVerticalBox::Slot()
		.FillHeight(1.0f)
		[
			SAssignNew(List, SListView<TSharedPtr<FGRLiveEvent>>)
			.ListItemsSource(&Items)
			.SelectionMode(ESelectionMode::Single)
			.OnGenerateRow(this, &SGRLiveEventsTab::MakeRow)
			.OnMouseButtonDoubleClick(this, &SGRLiveEventsTab::Open)
			.Visibility_Lambda([this]() { return Items.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 6.0f, 0.0f, 0.0f)
		[
			SNew(SBox)
			.Visibility_Lambda([this]() { return Items.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
			[
				GRWidgets::Note(LOCTEXT("LiveHint", "Double-click an event to open the C++ line or Blueprint node that sent it; hover for its fields and call stack. Each play session starts a new list."))
			]
		]
	];

	Refresh();
}

bool SGRLiveEventsTab::IsPlaying() const
{
	return GEditor && GEditor->PlayWorld != nullptr;
}

FText SGRLiveEventsTab::Summary() const
{
	int32 Game = 0;
	int32 Sdk = 0;
	int32 Dropped = 0;
	int32 Held = 0;
	for (const TSharedPtr<FGRLiveEvent>& Item : Items)
	{
		(Item->Event.bFromSdk ? Sdk : Game) += 1;
		Dropped += Item->IsDropped() ? 1 : 0;
		Held += Item->IsHeld() ? 1 : 0;
	}

	FString Text = Game == 1 ? TEXT("1 event") : FString::Printf(TEXT("%d events"), Game);
	if (Sdk > 0)
	{
		Text += FString::Printf(TEXT(" (+%d from the SDK)"), Sdk);
	}
	if (Dropped > 0)
	{
		Text += FString::Printf(TEXT(", %d dropped"), Dropped);
	}
	if (Held > 0)
	{
		Text += FString::Printf(TEXT(", %d held for consent"), Held);
	}

	if (IsPlaying())
	{
		return FText::FromString(TEXT("Recording: ") + Text);
	}
	return Items.IsEmpty() ? FText::GetEmpty() : FText::FromString(TEXT("Last play session: ") + Text);
}

void SGRLiveEventsTab::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	FinishResolving();
	if (InCurrentTime >= NextRefresh)
	{
		NextRefresh = InCurrentTime + RefreshSeconds;
		Refresh();
		ResolvePending();
	}
}

void SGRLiveEventsTab::ResolvePending()
{
	if (Resolving.IsSet())
	{
		return;
	}

	TArray<TArray<uint64>> Stacks;
	ResolvingSequences.Reset();
	for (const TSharedPtr<FGRLiveEvent>& Item : Items)
	{
		if (!Item->bResolved && Stacks.Num() < 200)
		{
			Stacks.Add(Item->Event.Stack);
			ResolvingSequences.Add(Item->Event.Sequence);
		}
	}
	if (Stacks.IsEmpty())
	{
		return;
	}

#if PLATFORM_MAC
	// atos takes a moment per library: off the game thread, so playing never stutters.
	Resolving = Async(EAsyncExecution::Thread, [Stacks = MoveTemp(Stacks)]() { return GRCallSite::ResolveStacks(Stacks); });
#else
	TPromise<TArray<FGRResolvedStack>> Promise;
	Resolving = Promise.GetFuture();
	Promise.SetValue(GRCallSite::ResolveStacks(Stacks));
#endif
}

void SGRLiveEventsTab::FinishResolving()
{
	if (!Resolving.IsSet() || !Resolving->IsReady())
	{
		return;
	}

	const TArray<FGRResolvedStack> Stacks = Resolving->Get();
	Resolving.Reset();
	for (int32 Index = 0; Index < ResolvingSequences.Num() && Index < Stacks.Num(); ++Index)
	{
		if (TSharedPtr<FGRLiveEvent>* Item = BySequence.Find(ResolvingSequences[Index]))
		{
			ApplyStack(**Item, Stacks[Index]);
		}
	}
	ResolvingSequences.Reset();
	if (List.IsValid())
	{
		List->RebuildList();
	}
}

void SGRLiveEventsTab::Refresh()
{
	const uint32 Version = FGrEditorEventCapture::GetVersion();
	if (Version == ShownVersion)
	{
		return;
	}
	ShownVersion = Version;

	// Keep the rows already worked out; only new events get a new one.
	TMap<uint64, TSharedPtr<FGRLiveEvent>> Previous = MoveTemp(BySequence);
	BySequence.Reset();
	Items.Reset();
	for (FGrCapturedEvent& Event : FGrEditorEventCapture::Snapshot())
	{
		TSharedPtr<FGRLiveEvent> Item;
		if (TSharedPtr<FGRLiveEvent>* Known = Previous.Find(Event.Sequence))
		{
			Item = *Known;
		}
		else
		{
			Item = MakeShared<FGRLiveEvent>();
			Item->Event = MoveTemp(Event);
		}
		BySequence.Add(Item->Event.Sequence, Item);
		Items.Add(Item);
	}

	if (List.IsValid())
	{
		List->RequestListRefresh();
		if (IsPlaying() && Items.Num() > 0)
		{
			List->RequestScrollIntoView(Items.Last());
		}
	}
}

void SGRLiveEventsTab::Describe(FGRLiveEvent& Item) const
{
	if (Item.bDescribed)
	{
		return;
	}
	Item.bDescribed = true;

	const FGrCapturedEvent& Event = Item.Event;
	Item.Time = Event.Time.ToString(TEXT("%H:%M:%S.%s"));

	TArray<FString> Fields;
	for (const TPair<FString, FString>& Field : Event.Fields)
	{
		Fields.Add(Field.Key + TEXT("=") + Field.Value);
	}
	Item.Payload = FString::Join(Fields, TEXT("  "));

	FString Details;
	if (Event.bFromSdk)
	{
		Details += TEXT("Sent by the SDK itself, not by a Track call in your game.\n\n");
	}
	if (Item.IsDropped())
	{
		Details += Event.Problem + TEXT("\n\n");
	}
	if (Item.IsHeld())
	{
		Details += Event.Note + TEXT("\n\n");
	}
	Details += Fields.IsEmpty() ? TEXT("(no fields set)") : FString::Join(Fields, TEXT("\n"));
	Details += FString::Printf(TEXT("\n\nResult code %d, frame %llu"), Event.Result, Event.Frame);
	if (Event.PieInstance > 0)
	{
		Details += FString::Printf(TEXT(", PIE client %d"), Event.PieInstance);
	}
	if (Event.Blueprint.IsSet())
	{
		const FGrBlueprintSite& Blueprint = Event.Blueprint.GetValue();
		Details += FString::Printf(TEXT("\n\nBlueprint: %s\nGraph: %s%s"), *Blueprint.Asset, *Blueprint.Graph,
			Blueprint.Node.IsEmpty() ? TEXT("") : *(TEXT("\nNode: ") + Blueprint.Node));
	}
	Item.Details = Details;
	Item.Site = TEXT("\u2026");
}

void SGRLiveEventsTab::ApplyStack(FGRLiveEvent& Item, const FGRResolvedStack& Stack) const
{
	Describe(Item);
	Item.bResolved = true;
	Item.Code = Stack.Site;
	Item.Frames = Stack.Frames;

	// The C++ line when the project's code called the SDK; the Blueprint node when a Blueprint did.
	if (Item.Code.IsSet())
	{
		Item.Site = Item.Code->Display();
	}
	else if (Item.Event.Blueprint.IsSet())
	{
		const FGrBlueprintSite& Blueprint = Item.Event.Blueprint.GetValue();
		Item.Site = FPaths::GetBaseFilename(Blueprint.Asset) + (Blueprint.Node.IsEmpty() ? FString() : TEXT(": ") + Blueprint.Node);
	}
	else
	{
		Item.Site = !Item.Frames.IsEmpty() ? Item.Frames[0]
			: Item.Event.bFromSdk ? TEXT("(by the SDK)")
			: TEXT("(no caller in the project)");
	}

	if (Item.Frames.Num() > 0)
	{
		Item.Details += TEXT("\n\nSent from:\n") + FString::Join(Item.Frames, TEXT("\n"));
	}
}

TSharedRef<ITableRow> SGRLiveEventsTab::MakeRow(TSharedPtr<FGRLiveEvent> Item, const TSharedRef<STableViewBase>& Owner)
{
	Describe(*Item);

	const FSlateColor NameColor = Item->IsDropped() ? FGRSlateStyle::Color("GR.Color.Error")
		: Item->IsHeld() ? FGRSlateStyle::Color("GR.Color.Warn")
		: Item->Event.bFromSdk ? FSlateColor::UseSubduedForeground()
		: FSlateColor::UseForeground();
	const FSlateColor PayloadColor = Item->IsDropped() ? FGRSlateStyle::Color("GR.Color.Error")
		: Item->Event.bFromSdk ? FSlateColor::UseSubduedForeground()
		: FSlateColor::UseForeground();
	const FString Payload = Item->IsDropped() ? Item->Event.Problem + TEXT("  ") + Item->Payload
		: Item->IsHeld() ? Item->Event.Note + TEXT("  ") + Item->Payload
		: Item->Payload;

	return SNew(STableRow<TSharedPtr<FGRLiveEvent>>, Owner)
		.ToolTipText(FText::FromString(Item->Details))
		.Padding(FMargin(4.0f, 2.0f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(84.0f)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Mono"))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.Text(FText::FromString(Item->Time))
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(4.0f, 0.0f)
			[
				SNew(SBox)
				.WidthOverride(110.0f)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.BodyBold"))
					.ColorAndOpacity(NameColor)
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Text(FText::FromString(Item->Event.Name))
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			.Padding(4.0f, 0.0f)
			[
				SNew(STextBlock)
				.Font(FGRSlateStyle::Font("GR.Font.Body"))
				.ColorAndOpacity(PayloadColor)
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.Text(FText::FromString(Payload))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(4.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.MaxDesiredWidth(220.0f)
				[
					SNew(STextBlock)
					.Font(FGRSlateStyle::Font("GR.Font.Small"))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Text(FText::FromString(Item->Site))
				]
			]
		];
}

void SGRLiveEventsTab::Open(TSharedPtr<FGRLiveEvent> Item) const
{
	if (!Item.IsValid())
	{
		return;
	}

	if (Item->Code.IsSet())
	{
		GRCallSite::OpenCode(Item->Code.GetValue());
	}
	else if (Item->Event.Blueprint.IsSet())
	{
		GRCallSite::OpenBlueprint(Item->Event.Blueprint.GetValue());
	}
}

#undef LOCTEXT_NAMESPACE

#endif // GR_EDITOR_SUPPORTED
