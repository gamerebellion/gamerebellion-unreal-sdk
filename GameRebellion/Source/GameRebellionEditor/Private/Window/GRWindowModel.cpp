#include "Window/GRWindowModel.h"

#if GR_EDITOR_SUPPORTED

#include "Async/Async.h"
#include "Auth/GRAuthConfig.h"
#include "Auth/GRCredentialStore.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "ISettingsModule.h"
#include "Mcp/GRMcpBridge.h"
#include "Mcp/GRRelayInstaller.h"
#include "ISourceControlModule.h"
#include "ISourceControlProvider.h"
#include "Modules/ModuleManager.h"
#include "SourceControlHelpers.h"

namespace
{
	const TCHAR* StudioIdKey = TEXT("StudioId");
	const TCHAR* StudioNameKey = TEXT("StudioName");
	const TCHAR* GameIdKey = TEXT("GameId");
	const TCHAR* GameNameKey = TEXT("GameName");
	const TCHAR* SdkTokenIdKey = TEXT("SdkTokenId");

	FString Mask(const FString& Key)
	{
		return Key.Len() <= 4 ? Key : TEXT("••••") + Key.Right(4);
	}
}

FGRWindowModel::FGRWindowModel()
{
	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	bAutoInitialize = Settings->bAutoInitialize;
}

FGRWindowModel::~FGRWindowModel()
{
	if (ScanTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ScanTicker);
	}

	if (SignInCancel.IsValid() && FGROAuthService::IsRunning())
	{
		FGROAuthService::Get().CancelSignIn(SignInCancel.ToSharedRef());
	}
}

void FGRWindowModel::Initialize()
{
	User = FGROAuthService::Get().CurrentUser();
	AuthPhase = User.IsSet() ? EGRAuthPhase::SignedIn : EGRAuthPhase::SignedOut;
	RefreshChecks();
	ScanProject();

	if (IsSignedIn())
	{
		LoadGames();
		VerifySession();
	}
}

void FGRWindowModel::Notify()
{
	OnChanged.Broadcast();
}

void FGRWindowModel::SelectTab(EGRTab Tab)
{
	if (Tab != SelectedTab)
	{
		SelectedTab = Tab;
		if (Tab == EGRTab::Mcp && FDateTime::UtcNow() - AgentsCheckedUtc > FTimespan::FromSeconds(20.0))
		{
			CheckAgents();
		}
		Notify();
	}
}

// ---- MCP -------------------------------------------------------------------------

template <typename TResult>
void FGRWindowModel::RunInBackground(TUniqueFunction<TResult()> Work, TFunction<void(FGRWindowModel&, const TResult&)> Done)
{
	// Only Work crosses to the worker; the model is touched on the game thread alone.
	TSharedRef<TFuture<TResult>> Future = MakeShared<TFuture<TResult>>(Async(EAsyncExecution::Thread, MoveTemp(Work)));
	TWeakPtr<FGRWindowModel> WeakThis = AsShared();
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, Future, Done](float)
	{
		if (!Future->IsReady())
		{
			return true;
		}

		if (TSharedPtr<FGRWindowModel> This = WeakThis.Pin())
		{
			Done(*This, Future->Get());
		}
		return false;
	}), 0.1f);
}

FGRMcpEndpoints FGRWindowModel::GetEndpoints() const
{
	return FGRMcpEndpoints::For(GetAuthEnvironment());
}

FString FGRWindowModel::GetBridgeProblem() const
{
	if (!FGRMcpBridge::IsRunning())
	{
		const FString Error = FGRMcpBridge::GetLastError();
		return FString::Printf(TEXT("This editor's MCP bridge isn't running%s, so agents can't reach the project. Restart the editor."),
			Error.IsEmpty() ? TEXT("") : *(TEXT(" (") + Error + TEXT(")")));
	}
	if (!GRRelayInstaller::IsPackaged())
	{
		return FString::Printf(TEXT("The relay isn't built for %s: run tools/gr-editor-mcp/build.sh, then Connect."), *GRRelayInstaller::Rid());
	}
	return FString();
}

void FGRWindowModel::CheckAgents()
{
	if (bCheckingAgents)
	{
		return;
	}

	bCheckingAgents = true;
	ClaudeStatus = { EGRAgentState::Checking, TEXT("Checking\u2026") };
	Notify();

	const FGRMcpEndpoints Endpoints = GetEndpoints();
	RunInBackground<FGRAgentStatus>([Endpoints]() { return GRClaudeCode::Status(Endpoints); },
		[](FGRWindowModel& Model, const FGRAgentStatus& Status)
		{
			Model.ClaudeStatus = Status;
			Model.bCheckingAgents = false;
			Model.AgentsCheckedUtc = FDateTime::UtcNow();
			Model.Notify();
		});
}

void FGRWindowModel::ConnectClaudeCode()
{
	if (bConnecting)
	{
		return;
	}

	const FString InstallError = GRRelayInstaller::Install();
	if (!InstallError.IsEmpty())
	{
		McpMessage = FGRMessage(InstallError, EGRMessageKind::Error);
		Notify();
		return;
	}

	bConnecting = true;
	McpMessage = FGRMessage(TEXT("Registering both servers with Claude Code\u2026"));
	Notify();

	const FGRMcpEndpoints Endpoints = GetEndpoints();
	RunInBackground<TPair<bool, FString>>([Endpoints]()
		{
			bool bOk = false;
			FString Message = GRClaudeCode::Connect(Endpoints, bOk);
			return TPair<bool, FString>(bOk, Message);
		},
		[](FGRWindowModel& Model, const TPair<bool, FString>& Result)
		{
			Model.bConnecting = false;
			Model.McpMessage = FGRMessage(Result.Value, Result.Key ? EGRMessageKind::Ok : EGRMessageKind::Error);
			Model.AgentsCheckedUtc = FDateTime();
			Model.Notify();
			Model.CheckAgents();
		});
}

void FGRWindowModel::CopyGenericConfig()
{
	FPlatformApplicationMisc::ClipboardCopy(*GetEndpoints().GenericConfig());
	McpMessage = FGRMessage(TEXT("Copied an mcpServers block with both servers. Paste it into your agent's MCP settings: Cursor ~/.cursor/mcp.json, Gemini CLI ~/.gemini/settings.json, a project's .mcp.json, and so on. Connect installs the relay it points to."), EGRMessageKind::Ok);
	Notify();
}

void FGRWindowModel::CopyCodexConfig()
{
	FPlatformApplicationMisc::ClipboardCopy(*GetEndpoints().CodexConfig());
	McpMessage = FGRMessage(TEXT("Copied both servers for Codex. Paste them into ~/.codex/config.toml. Connect installs the relay they point to."), EGRMessageKind::Ok);
	Notify();
}

void FGRWindowModel::CopyClaudeCommands()
{
	FPlatformApplicationMisc::ClipboardCopy(*GetEndpoints().ClaudeCommands());
	McpMessage = FGRMessage(TEXT("Copied the two claude mcp add commands. Run them in the folder you start Claude Code in."), EGRMessageKind::Ok);
	Notify();
}

// ---- Account ---------------------------------------------------------------------

EGrEnvironment FGRWindowModel::GetAuthEnvironment() const
{
	return FGROAuthService::Get().GetEnvironment();
}

void FGRWindowModel::SignIn()
{
	if (AuthPhase != EGRAuthPhase::SignedOut)
	{
		return;
	}

	AuthPhase = EGRAuthPhase::SigningIn;
	AccountMessage = FGRMessage();
	SignInCancel = MakeShared<FGRCancel, ESPMode::ThreadSafe>();
	Notify();

	TWeakPtr<FGRWindowModel> WeakThis = AsShared();
	FGROAuthService::Get().SignIn(SignInCancel.ToSharedRef(), [WeakThis](const TOptional<FGRUser>& SignedIn, const FString& Error)
	{
		TSharedPtr<FGRWindowModel> This = WeakThis.Pin();
		if (!This.IsValid())
		{
			return;
		}

		This->SignInCancel.Reset();
		if (!SignedIn.IsSet())
		{
			This->AuthPhase = EGRAuthPhase::SignedOut;
			This->AccountMessage = Error.IsEmpty() ? FGRMessage() : FGRMessage(Error, EGRMessageKind::Error);
			This->Notify();
			return;
		}

		This->User = SignedIn;
		This->AuthPhase = EGRAuthPhase::SignedIn;
		This->SelectedTab = EGRTab::Game;
		This->RefreshChecks();
		This->Notify();
		This->LoadGames();
	});
}

void FGRWindowModel::CancelSignIn()
{
	if (SignInCancel.IsValid())
	{
		FGROAuthService::Get().CancelSignIn(SignInCancel.ToSharedRef());
	}
}

void FGRWindowModel::VerifySession()
{
	// A restored session may have been revoked or have expired: a refresh tells.
	// Offline, the window stays signed in.
	TWeakPtr<FGRWindowModel> WeakThis = AsShared();
	FGROAuthService::Get().GetAccessToken(false, [WeakThis](const FString& Token, const FString& Error)
	{
		TSharedPtr<FGRWindowModel> This = WeakThis.Pin();
		if (!This.IsValid() || !This->IsSignedIn() || !Token.IsEmpty())
		{
			return;
		}

		if (Error.IsEmpty())
		{
			This->EndSession(FGRMessage(GRCredentialStore::IsSecure()
				? TEXT("Your GameRebellion session has ended. Sign in again.")
				: TEXT("Your GameRebellion session has ended. Sign in again: without a keyring, the editor keeps your sign-in only until it closes."),
				EGRMessageKind::Error));
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[GameRebellion] Couldn't check the saved session: %s"), *Error);
		}
	});
}

FGRMessage FGRWindowModel::GetStorageNotice() const
{
	const FString Problem = GRCredentialStore::KeyringProblem();
	if (Problem.IsEmpty())
	{
		return FGRMessage();
	}

	return FGRMessage(FString::Printf(TEXT("Unreal can't save your sign-in on this machine: no keyring answered (%s). ")
		TEXT("You'll sign in again each time the editor starts. A Secret Service keyring such as GNOME Keyring, KDE Wallet or KeePassXC fixes this."), *Problem),
		EGRMessageKind::Warn);
}

void FGRWindowModel::SignOut()
{
	if (IsSignedIn())
	{
		FGROAuthService::Get().SignOut();
		EndSession(FGRMessage(TEXT("Signed out.")));
	}
}

void FGRWindowModel::EndSession(const FGRMessage& Message)
{
	++LoadVersion;
	User.Reset();
	AuthPhase = EGRAuthPhase::SignedOut;
	Studios.Reset();
	SelectedStudio.Reset();
	Games.Reset();
	SelectedGame.Reset();
	SelectedToken.Reset();
	bLoadingGames = false;
	bKeyRevealed = false;
	GamesMessage = FGRMessage();
	SettingsMessage = FGRMessage();
	AccountMessage = Message;
	RefreshChecks();
	Notify();
}

// ---- Games -----------------------------------------------------------------------

void FGRWindowModel::SelectGame(TSharedPtr<FGRGame> Game)
{
	// A game disabled by the studio's plan can't be newly connected.
	if (!IsSignedIn() || !Game.IsValid() || Game == SelectedGame || Game->bIsDisabled)
	{
		return;
	}

	ConnectGame(Game);
	RefreshChecks();
	Notify();
}

void FGRWindowModel::SelectStudio(TSharedPtr<FGRStudio> Studio)
{
	if (IsSignedIn() && Studio.IsValid() && Studio != SelectedStudio)
	{
		LoadStudioGames(Studio, BeginLoad());
	}
}

void FGRWindowModel::ReloadGames()
{
	if (IsSignedIn())
	{
		LoadGames();
	}
}

void FGRWindowModel::LoadGames()
{
	const int32 Version = BeginLoad();
	TWeakPtr<FGRWindowModel> WeakThis = AsShared();
	GRPlatformApi::GetStudios([WeakThis, Version](TArray<TSharedPtr<FGRStudio>> Loaded, const FGRApiError& Error)
	{
		TSharedPtr<FGRWindowModel> This = WeakThis.Pin();
		if (!This.IsValid() || !This->IsCurrent(Version))
		{
			return;
		}

		if (Error.IsSet())
		{
			This->FailLoad(Version, Error);
			return;
		}

		This->Studios = MoveTemp(Loaded);

		// The project's earlier studio, else the account's default, else the first.
		// A studio is safe to default; the game never is.
		const FString SavedId = FGRAuthConfig::GetProjectValue(StudioIdKey);
		TSharedPtr<FGRStudio> Studio;
		for (const TSharedPtr<FGRStudio>& Candidate : This->Studios)
		{
			if (Candidate->Id == SavedId) { Studio = Candidate; break; }
		}
		for (const TSharedPtr<FGRStudio>& Candidate : This->Studios)
		{
			if (!Studio.IsValid() && Candidate->bIsDefault) { Studio = Candidate; }
		}
		if (!Studio.IsValid() && This->Studios.Num() > 0)
		{
			Studio = This->Studios[0];
		}

		This->LoadStudioGames(Studio, Version);
	});
}

void FGRWindowModel::LoadStudioGames(TSharedPtr<FGRStudio> Studio, int32 Version)
{
	SelectedStudio = Studio;
	Games.Reset();
	ConnectGame(nullptr);
	if (!Studio.IsValid())
	{
		EndLoad(Version);
		return;
	}

	FGRAuthConfig::SetProjectValue(StudioIdKey, Studio->Id);
	FGRAuthConfig::SetProjectValue(StudioNameKey, Studio->Name);
	Notify();

	TWeakPtr<FGRWindowModel> WeakThis = AsShared();
	GRPlatformApi::GetGames(Studio->Id, [WeakThis, Version](TArray<TSharedPtr<FGRGame>> Loaded, const FGRApiError& Error)
	{
		TSharedPtr<FGRWindowModel> This = WeakThis.Pin();
		if (!This.IsValid() || !This->IsCurrent(Version))
		{
			return;
		}

		if (Error.IsSet())
		{
			This->FailLoad(Version, Error);
			return;
		}

		This->Games = MoveTemp(Loaded);

		// Restore the project's earlier choice, but never pick for the developer: which
		// game a project belongs to is theirs to say. A game disabled since stays
		// connected, so the window can say why its key is gone.
		const FString SavedId = FGRAuthConfig::GetProjectValue(GameIdKey);
		TSharedPtr<FGRGame> Saved;
		for (const TSharedPtr<FGRGame>& Game : This->Games)
		{
			if (!SavedId.IsEmpty() && Game->Id == SavedId) { Saved = Game; break; }
		}
		This->ConnectGame(Saved);
		This->EndLoad(Version);
	});
}

void FGRWindowModel::ConnectGame(TSharedPtr<FGRGame> Game)
{
	SelectedGame = Game;
	bKeyRevealed = false;
	SettingsMessage = FGRMessage();
	SelectedToken.Reset();
	if (!Game.IsValid())
	{
		return;
	}

	const FString SavedTokenId = FGRAuthConfig::GetProjectValue(SdkTokenIdKey);
	for (const TSharedPtr<FGRSdkToken>& Token : Game->SdkTokens)
	{
		if (Token->Id == SavedTokenId) { SelectedToken = Token; break; }
	}
	if (!SelectedToken.IsValid() && Game->SdkTokens.Num() > 0)
	{
		SelectedToken = Game->SdkTokens[0];
	}

	FGRAuthConfig::SetProjectValue(GameIdKey, Game->Id);
	FGRAuthConfig::SetProjectValue(GameNameKey, Game->Name);
}

int32 FGRWindowModel::BeginLoad()
{
	bLoadingGames = true;
	GamesMessage = FGRMessage();
	Notify();
	return ++LoadVersion;
}

void FGRWindowModel::EndLoad(int32 Version)
{
	if (IsCurrent(Version))
	{
		bLoadingGames = false;
		RefreshChecks();
		Notify();
	}
}

void FGRWindowModel::FailLoad(int32 Version, const FGRApiError& Error)
{
	if (!IsCurrent(Version))
	{
		return;
	}

	if (Error.Kind == EGRApiError::SignInAgain)
	{
		// The saved session is no use any more: forget it (and revoke it) for real.
		FGROAuthService::Get().SignOut();
		EndSession(FGRMessage(Error.Message, EGRMessageKind::Error));
		return;
	}

	if (Error.Kind == EGRApiError::NotFound && SelectedStudio.IsValid())
	{
		// A studio the developer has left: forget the choice so the next load picks another.
		FGRAuthConfig::SetProjectValue(StudioIdKey, FString());
	}

	bLoadingGames = false;
	GamesMessage = FGRMessage(Error.Message, EGRMessageKind::Error);
	Notify();
}

FString FGRWindowModel::StudioName(const TSharedPtr<FGRGame>& Game) const
{
	for (const TSharedPtr<FGRStudio>& Studio : Studios)
	{
		if (Game.IsValid() && Studio->Id == Game->StudioId)
		{
			return Studio->Name;
		}
	}
	return FString();
}

// ---- Game settings ---------------------------------------------------------------

FString FGRWindowModel::GetApiKey() const
{
	return SelectedToken.IsValid() ? SelectedToken->Value : FString();
}

EGRKeyAccess FGRWindowModel::GetKeyAccess() const
{
	if (!SelectedGame.IsValid()) return EGRKeyAccess::NoGame;
	if (SelectedGame->bIsDisabled) return EGRKeyAccess::GameDisabled;
	if (SelectedGame->bKeysHidden) return EGRKeyAccess::HiddenByRole;
	if (GetApiKey().IsEmpty()) return EGRKeyAccess::NoActiveKey;
	return EGRKeyAccess::Available;
}

FString FGRWindowModel::GetApiKeyDisplay() const
{
	const FString Key = GetApiKey();
	if (!Key.IsEmpty())
	{
		return bKeyRevealed ? Key : Mask(Key);
	}

	switch (GetKeyAccess())
	{
	case EGRKeyAccess::NoGame: return bLoadingGames ? TEXT("Loading…") : TEXT("None");
	case EGRKeyAccess::GameDisabled: return TEXT("None: the game is disabled");
	case EGRKeyAccess::HiddenByRole: return TEXT("Hidden for your role");
	default: return TEXT("None");
	}
}

FGRMessage FGRWindowModel::GetKeyNotice() const
{
	const FString Studio = SelectedStudio.IsValid() ? SelectedStudio->Name : TEXT("your studio");
	switch (GetKeyAccess())
	{
	case EGRKeyAccess::GameDisabled:
		return FGRMessage(FString::Printf(TEXT("%s is disabled by %s's plan, so GameRebellion sends no SDK key for it. Ask a studio owner to re-enable it."),
			*SelectedGame->Name, *Studio), EGRMessageKind::Warn);
	case EGRKeyAccess::HiddenByRole:
	{
		const FString Role = SelectedStudio.IsValid() && !SelectedStudio->RoleName.IsEmpty() ? FString::Printf(TEXT(" (%s)"), *SelectedStudio->RoleName) : FString();
		return FGRMessage(FString::Printf(TEXT("Your role in %s%s can't see SDK keys. Ask a studio owner or admin for a role that can, or for the key itself."),
			*Studio, *Role), EGRMessageKind::Warn);
	}
	case EGRKeyAccess::NoActiveKey:
		return FGRMessage(FString::Printf(TEXT("%s has no active SDK key. Ask a studio owner or admin to create one in the GameRebellion dashboard."),
			*SelectedGame->Name), EGRMessageKind::Warn);
	default:
		return FGRMessage();
	}
}

FString FGRWindowModel::GetKeyEnvironmentNote() const
{
	const EGrEnvironment SettingsEnvironment = GetDefault<UGameRebellionSettings>()->Environment;
	if (GetApiKey().IsEmpty() || SettingsEnvironment == GetAuthEnvironment())
	{
		return FString();
	}
	return FString::Printf(TEXT("Config/DefaultGame.ini targets %s. Apply switches it to %s, where this key works."),
		*FGRAuthConfig::EnvironmentName(SettingsEnvironment), *FGRAuthConfig::EnvironmentName(GetAuthEnvironment()));
}

void FGRWindowModel::SelectToken(TSharedPtr<FGRSdkToken> Token)
{
	if (Token.IsValid() && Token != SelectedToken)
	{
		SelectedToken = Token;
		bKeyRevealed = false;
		FGRAuthConfig::SetProjectValue(SdkTokenIdKey, Token->Id);
		SettingsMessage = FGRMessage();
		RefreshChecks();
		Notify();
	}
}

void FGRWindowModel::SetAutoInitialize(bool bEnabled)
{
	if (bEnabled != bAutoInitialize)
	{
		bAutoInitialize = bEnabled;
		SettingsMessage = FGRMessage();
		Notify();
	}
}

void FGRWindowModel::ToggleKeyReveal()
{
	if (!GetApiKey().IsEmpty())
	{
		bKeyRevealed = !bKeyRevealed;
		Notify();
	}
}

void FGRWindowModel::CopyKey()
{
	if (!GetApiKey().IsEmpty())
	{
		FPlatformApplicationMisc::ClipboardCopy(*GetApiKey());
		SettingsMessage = FGRMessage(TEXT("API key copied to the clipboard."), EGRMessageKind::Ok);
		Notify();
	}
}

FString FGRWindowModel::PrepareDefaultGameIni(FString& OutNote) const
{
	const FString Path = GRProjectInfo::DefaultGameIni();
	ISourceControlModule& SourceControl = ISourceControlModule::Get();
	if (SourceControl.IsEnabled() && SourceControl.GetProvider().IsAvailable())
	{
		if (!USourceControlHelpers::CheckOutOrAddFile(Path, true))
		{
			return FString::Printf(TEXT("Couldn't check out Config/DefaultGame.ini (%s). Nothing was changed."),
				*USourceControlHelpers::LastErrorMsg().ToString());
		}
		OutNote = FString::Printf(TEXT(" Checked out in %s."), *SourceControl.GetProvider().GetName().ToString());
		return FString();
	}

	if (IFileManager::Get().FileExists(*Path) && IFileManager::Get().IsReadOnly(*Path))
	{
		return TEXT("Config/DefaultGame.ini is read-only. Check it out or make it writable, then Apply again. Nothing was changed.");
	}
	return FString();
}

void FGRWindowModel::Apply()
{
	const FString Key = GetApiKey();
	if (Key.IsEmpty())
	{
		return;
	}

	// A key works only in the environment it was issued for: the one signed in to.
	const EGrEnvironment Environment = GetAuthEnvironment();
	UGameRebellionSettings* Settings = GetMutableDefault<UGameRebellionSettings>();
	if (Settings->ApiKey == Key && Settings->Environment == Environment && Settings->bAutoInitialize == bAutoInitialize && GRProjectInfo::HasSettingsSection())
	{
		SettingsMessage = FGRMessage(TEXT("Config/DefaultGame.ini already has these settings."), EGRMessageKind::Ok);
		Notify();
		return;
	}

	FString Note;
	const FString Problem = PrepareDefaultGameIni(Note);
	if (!Problem.IsEmpty())
	{
		SettingsMessage = FGRMessage(Problem, EGRMessageKind::Error);
		Notify();
		return;
	}

	Settings->ApiKey = Key;
	Settings->Environment = Environment;
	Settings->bAutoInitialize = bAutoInitialize;
	if (!Settings->TryUpdateDefaultConfigFile(FString(), false))
	{
		SettingsMessage = FGRMessage(TEXT("Couldn't write Config/DefaultGame.ini. Check that it's writable, then Apply again."), EGRMessageKind::Error);
	}
	else
	{
		SettingsMessage = FGRMessage(FString::Printf(TEXT("Saved to Config/DefaultGame.ini: %s, key %s%s.%s"),
			*FGRAuthConfig::EnvironmentName(Environment), *Mask(Key),
			bAutoInitialize ? TEXT(", starts with the game") : TEXT(", started by your InitSDK() call"), *Note), EGRMessageKind::Ok);
	}

	RefreshChecks();
	Notify();
}

void FGRWindowModel::OpenProjectSettings()
{
	FModuleManager::LoadModuleChecked<ISettingsModule>("Settings").ShowViewer("Project", "Plugins", "GameRebellionSettings");
}

// ---- Integration -----------------------------------------------------------------

void FGRWindowModel::RefreshIntegration()
{
	RefreshChecks();
	ScanProject();
	Notify();
}

void FGRWindowModel::ScanProject()
{
	if (ScanTicker.IsValid())
	{
		return; // One scan at a time; the running one will report.
	}

	// Nothing that belongs to the model crosses to the worker: it only reads files.
	ScanFuture = Async(EAsyncExecution::ThreadPool, []() { return GRProjectInfo::ScanSource(); });
	ScanTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSP(this, &FGRWindowModel::PollScan), 0.2f);
}

bool FGRWindowModel::PollScan(float DeltaTime)
{
	if (!ScanFuture.IsReady())
	{
		return true;
	}

	SourceScan = ScanFuture.Get();
	ScanFuture.Reset();
	ScanTicker.Reset();
	RefreshChecks();
	Notify();
	return false;
}

void FGRWindowModel::RefreshChecks()
{
	Checks.Reset();

	const FString Version = FGRAuthConfig::PluginVersion();
	Checks.Add({ TEXT("Plugin installed"), Version.IsEmpty() ? TEXT("GameRebellion") : FString::Printf(TEXT("Version %s"), *Version), EGRCheckState::Done });

	Checks.Add(GRProjectInfo::HasSettingsSection()
		? FGRCheck{ TEXT("Settings"), TEXT("Config/DefaultGame.ini"), EGRCheckState::Done }
		: FGRCheck{ TEXT("Settings"), TEXT("Not saved yet: Apply writes them to Config/DefaultGame.ini"), EGRCheckState::Todo });

	if (!IsSignedIn())
	{
		Checks.Add({ TEXT("Game connected"), TEXT("Sign in to pick your game"), EGRCheckState::Todo });
	}
	else if (!SelectedGame.IsValid())
	{
		Checks.Add({ TEXT("Game connected"), bLoadingGames ? TEXT("Loading your games…") : TEXT("Pick your game above"), EGRCheckState::Todo });
	}
	else
	{
		const FString Studio = StudioName(SelectedGame);
		const FString Name = Studio.IsEmpty() ? SelectedGame->Name : FString::Printf(TEXT("%s (%s)"), *SelectedGame->Name, *Studio);
		Checks.Add(SelectedGame->bIsDisabled
			? FGRCheck{ TEXT("Game connected"), Name + TEXT(": disabled by the studio's plan"), EGRCheckState::Partial }
			: FGRCheck{ TEXT("Game connected"), Name, EGRCheckState::Done });
	}

	Checks.Add(KeyCheck());
	Checks.Add(InitializationCheck());

	// A C++ project that calls the SDK has to list the module in its Build.cs.
	if (SourceScan.IsSet() && SourceScan->bUsesSdkFromCpp)
	{
		Checks.Add(SourceScan->ModulesWithDependency.Num() > 0
			? FGRCheck{ TEXT("C++ dependency"), SourceScan->ModulesWithDependency[0], EGRCheckState::Done }
			: FGRCheck{ TEXT("C++ dependency"), TEXT("Add \"GameRebellion\" to your module's Build.cs dependencies"), EGRCheckState::Todo });
	}
}

FGRCheck FGRWindowModel::KeyCheck() const
{
	const FString Saved = GetDefault<UGameRebellionSettings>()->ApiKey;
	const FString Key = GetApiKey();

	if (Key.IsEmpty())
	{
		return Saved.IsEmpty()
			? FGRCheck{ TEXT("SDK key"), IsSignedIn() ? TEXT("No key to use yet") : TEXT("Not set"), EGRCheckState::Todo }
			: FGRCheck{ TEXT("SDK key"), FString::Printf(TEXT("%s, set by hand"), *Mask(Saved)), EGRCheckState::Partial };
	}

	if (Saved == Key)
	{
		return { TEXT("SDK key"), SelectedToken->Label, EGRCheckState::Done };
	}

	return Saved.IsEmpty()
		? FGRCheck{ TEXT("SDK key"), TEXT("Not in the project yet: Apply saves it"), EGRCheckState::Todo }
		: FGRCheck{ TEXT("SDK key"), TEXT("The project has a different key: Apply replaces it"), EGRCheckState::Partial };
}

FGRCheck FGRWindowModel::InitializationCheck() const
{
	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (Settings->bAutoInitialize && !Settings->ApiKey.IsEmpty())
	{
		return { TEXT("Initialization"), TEXT("Starts with the game (Auto Initialize)"), EGRCheckState::Done };
	}

	if (!SourceScan.IsSet())
	{
		return { TEXT("Initialization"), TEXT("Looking for InitSDK() calls…"), EGRCheckState::Partial };
	}

	if (SourceScan->InitSdkSites.Num() > 0)
	{
		const FString Where = SourceScan->InitSdkSites[0];
		return { TEXT("Initialization"), SourceScan->InitSdkSites.Num() == 1
			? FString::Printf(TEXT("InitSDK() in %s"), *Where)
			: FString::Printf(TEXT("InitSDK() in %s and %d more"), *Where, SourceScan->InitSdkSites.Num() - 1), EGRCheckState::Done };
	}

	return { TEXT("Initialization"), Settings->bAutoInitialize
		? TEXT("Auto Initialize is on, but there's no key yet")
		: TEXT("Turn on Auto Initialize, or call InitSDK() yourself (Blueprint calls aren't checked yet)"), EGRCheckState::Todo };
}

#endif // GR_EDITOR_SUPPORTED
