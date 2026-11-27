#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

#if GR_EDITOR_SUPPORTED

#include "Auth/GRAuthConfig.h"
#include "Auth/GROAuthService.h"
#include "Containers/Ticker.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Editor.h"
#include "GameRebellionSettings.h"
#include "GrEditorEventCapture.h"
#include "Live/GRCallSite.h"
#include "Mcp/GRMcpBridge.h"
#include "Misc/App.h"
#include "Style/GRSlateStyle.h"
#include "ToolMenus.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Window/SGRSdkWindow.h"

#define LOCTEXT_NAMESPACE "GameRebellionEditor"

namespace
{
	const FName TabName(TEXT("GameRebellion"));

	void OpenTab()
	{
		FGlobalTabmanager::Get()->TryInvokeTab(TabName);
	}
}

/**
 * The GameRebellion editor module: the GameRebellion tab under Window, and a first-run
 * toast that points to it (docs/unreal/UE_EDITOR_MCP_PLAN.md, Phase 1).
 */
class FGameRebellionEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		if (IsRunningCommandlet())
		{
			return;
		}

		FGRSlateStyle::Initialize();

		FGlobalTabmanager::Get()->RegisterNomadTabSpawner(TabName, FOnSpawnTab::CreateRaw(this, &FGameRebellionEditorModule::SpawnTab))
			.SetDisplayName(LOCTEXT("TabTitle", "GameRebellion"))
			.SetTooltipText(LOCTEXT("TabTooltip", "Sign in, connect this project to your game and set up the SDK."))
			.SetIcon(FSlateIcon(FGRSlateStyle::GetStyleSetName(), "GR.Logo.Icon"))
			.SetMenuType(ETabSpawnerMenuType::Hidden);

		UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FGameRebellionEditorModule::RegisterMenus));

		// Live events: each Play In Editor session starts a new list, and Blueprint calls
		// are traced back to their node while the Blueprint is loaded.
		FGrEditorEventCapture::SetBlueprintSiteResolver(&GRCallSite::ResolveBlueprint);
		PieHandle = FEditorDelegates::PreBeginPIE.AddLambda([](bool) { FGrEditorEventCapture::Clear(); });

		// The local MCP: coding agents reach this editor through the relay. Not in CI or
		// unattended runs, which get no listening socket.
		if (!FApp::IsUnattended())
		{
			FGRMcpBridge::Start();
		}

		// A few seconds in, once the editor has settled.
		ToastHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([this](float)
		{
			ToastHandle.Reset();
			ShowFirstRunToast();
			return false;
		}), 5.0f);
		bStarted = true;
	}

	virtual void ShutdownModule() override
	{
		if (!bStarted)
		{
			return;
		}

		if (ToastHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(ToastHandle);
		}

		UToolMenus::UnRegisterStartupCallback(this);
		UToolMenus::UnregisterOwner(this);
		if (FSlateApplication::IsInitialized())
		{
			FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(TabName);
		}

		FEditorDelegates::PreBeginPIE.Remove(PieHandle);
		FGrEditorEventCapture::SetBlueprintSiteResolver(nullptr);
		FGRMcpBridge::Stop();
		FGROAuthService::Shutdown();
		FGRSlateStyle::Shutdown();
	}

private:
	TSharedRef<SDockTab> SpawnTab(const FSpawnTabArgs& Args)
	{
		return SNew(SDockTab)
			.TabRole(ETabRole::NomadTab)
			[
				SNew(SGRSdkWindow)
			];
	}

	void RegisterMenus()
	{
		FToolMenuOwnerScoped OwnerScoped(this);
		UToolMenu* Menu = UToolMenus::Get()->ExtendMenu("LevelEditor.MainMenu.Window");
		FToolMenuSection& Section = Menu->FindOrAddSection("GameRebellion", LOCTEXT("MenuSection", "GameRebellion"));
		Section.AddMenuEntry(
			"OpenGameRebellion",
			LOCTEXT("MenuLabel", "GameRebellion"),
			LOCTEXT("MenuTooltip", "Sign in, connect this project to your game and set up the SDK."),
			FSlateIcon(FGRSlateStyle::GetStyleSetName(), "GR.Logo.Icon"),
			FUIAction(FExecuteAction::CreateStatic(&OpenTab)));
	}

	/** Once per project, while the project has no key: "Sign in to GameRebellion to finish setup". */
	void ShowFirstRunToast()
	{
		if (FApp::IsUnattended() || FGRAuthConfig::GetProjectValue(TEXT("FirstRunShown")) == TEXT("1"))
		{
			return;
		}

		FGRAuthConfig::SetProjectValue(TEXT("FirstRunShown"), TEXT("1"));
		if (!GetDefault<UGameRebellionSettings>()->ApiKey.IsEmpty())
		{
			return;
		}

		FNotificationInfo Info(LOCTEXT("FirstRunToast", "Sign in to GameRebellion to finish setting up the SDK for this project."));
		Info.Image = FGRSlateStyle::Brush("GR.Logo.Small");
		Info.bFireAndForget = true;
		Info.ExpireDuration = 15.0f;
		Info.ButtonDetails.Add(FNotificationButtonInfo(
			LOCTEXT("FirstRunOpen", "Open GameRebellion"),
			FText(),
			FSimpleDelegate::CreateStatic(&OpenTab),
			SNotificationItem::CS_None));
		FSlateNotificationManager::Get().AddNotification(Info);
	}

	FTSTicker::FDelegateHandle ToastHandle;
	FDelegateHandle PieHandle;
	bool bStarted = false;
};

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FGameRebellionEditorModule, GameRebellionEditor)

#else

// UE older than 5.3: the window isn't available, and the SDK works without it.
IMPLEMENT_MODULE(FDefaultModuleImpl, GameRebellionEditor)

#endif // GR_EDITOR_SUPPORTED
