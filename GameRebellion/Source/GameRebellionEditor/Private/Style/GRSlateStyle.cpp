#include "Style/GRSlateStyle.h"

#if GR_EDITOR_SUPPORTED

#include "Brushes/SlateImageBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Interfaces/IPluginManager.h"
#include "Styling/AppStyle.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "Styling/StyleColors.h"

TSharedPtr<FSlateStyleSet> FGRSlateStyle::Instance;

namespace
{
	// The only literal colours in the GameRebellion editor code.
	const FLinearColor BrandMagenta = FLinearColor(FColor(0xDF, 0x07, 0xB9));
	const FLinearColor BrandMagentaHover = FLinearColor(FColor(0xF0, 0x2C, 0xCC));
	const FLinearColor BrandMagentaPressed = FLinearColor(FColor(0xB8, 0x05, 0x99));
}

FName FGRSlateStyle::GetStyleSetName()
{
	static const FName Name(TEXT("GameRebellionEditorStyle"));
	return Name;
}

const ISlateStyle& FGRSlateStyle::Get()
{
	check(Instance.IsValid());
	return *Instance;
}

void FGRSlateStyle::Initialize()
{
	if (Instance.IsValid())
	{
		return;
	}

	TSharedRef<FSlateStyleSet> Style = MakeShared<FSlateStyleSet>(GetStyleSetName());

	// Resources/ of the plugin, wherever it's installed: the project's Plugins/ or the engine's (Fab).
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("GameRebellion"));
	Style->SetContentRoot(Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("Resources") : FString());

	const FString Logo = Style->RootToContentDir(TEXT("GRLogo"), TEXT(".png"));
	Style->Set("GR.Logo.Large", new FSlateImageBrush(Logo, FVector2D(88.0, 88.0)));
	Style->Set("GR.Logo.Small", new FSlateImageBrush(Logo, FVector2D(20.0, 20.0)));
	Style->Set("GR.Logo.Icon", new FSlateImageBrush(Logo, FVector2D(16.0, 16.0)));

	// Theme colours stay linked to the editor theme: they're stored as style colours, not values.
	Style->Set("GR.Color.Accent", FSlateColor(BrandMagenta));
	Style->Set("GR.Color.Ok", FStyleColors::Success);
	Style->Set("GR.Color.Warn", FStyleColors::Warning);
	Style->Set("GR.Color.Error", FStyleColors::Error);
	Style->Set("GR.Color.Idle", FStyleColors::Foreground);

	// A section card, a selected game row, and the status dot (tinted per state).
	Style->Set("GR.Card", new FSlateRoundedBoxBrush(FStyleColors::Panel, 4.0f));
	Style->Set("GR.Row", new FSlateRoundedBoxBrush(FStyleColors::Recessed, 3.0f));
	Style->Set("GR.Row.Selected", new FSlateRoundedBoxBrush(FStyleColors::Recessed, 3.0f, BrandMagenta, 1.0f));
	Style->Set("GR.Dot", new FSlateRoundedBoxBrush(FStyleColors::White, 4.0f, FVector2D(8.0, 8.0)));
	Style->Set("GR.Badge", new FSlateRoundedBoxBrush(BrandMagenta, 8.0f));

	Style->Set("GR.Font.Title", FCoreStyle::GetDefaultFontStyle("Bold", 16));
	Style->Set("GR.Font.Heading", FCoreStyle::GetDefaultFontStyle("Bold", 11));
	Style->Set("GR.Font.Body", FCoreStyle::GetDefaultFontStyle("Regular", 10));
	Style->Set("GR.Font.BodyBold", FCoreStyle::GetDefaultFontStyle("Bold", 10));
	Style->Set("GR.Font.Small", FCoreStyle::GetDefaultFontStyle("Regular", 8));
	Style->Set("GR.Font.Mono", FCoreStyle::GetDefaultFontStyle("Mono", 9));

	// The editor's primary button, in the brand colour.
	FButtonStyle Primary = FAppStyle::Get().GetWidgetStyle<FButtonStyle>("PrimaryButton");
	Primary.Normal.TintColor = FSlateColor(BrandMagenta);
	Primary.Hovered.TintColor = FSlateColor(BrandMagentaHover);
	Primary.Pressed.TintColor = FSlateColor(BrandMagentaPressed);
	Style->Set("GR.Button.Primary", Primary);

	FSlateStyleRegistry::RegisterSlateStyle(*Style);
	Instance = Style;
}

void FGRSlateStyle::Shutdown()
{
	if (Instance.IsValid())
	{
		FSlateStyleRegistry::UnRegisterSlateStyle(*Instance);
		Instance.Reset();
	}
}

#endif // GR_EDITOR_SUPPORTED
