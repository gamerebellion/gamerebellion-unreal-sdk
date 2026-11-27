#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Containers/Ticker.h"
#include "Api/GRPlatformApi.h"
#include "Auth/GROAuthService.h"
#include "GameRebellionSettings.h"
#include "Mcp/GRAgentConnector.h"
#include "Window/GRProjectInfo.h"

enum class EGRAuthPhase : uint8
{
	SignedOut,
	SigningIn,
	SignedIn,
};

enum class EGRTab : uint8
{
	Game,
	Mcp,
	LiveEvents,
};

enum class EGRMessageKind : uint8
{
	Info,
	Ok,
	Warn,
	Error,
};

struct FGRMessage
{
	FString Text;
	EGRMessageKind Kind = EGRMessageKind::Info;

	FGRMessage() = default;
	FGRMessage(const FString& InText, EGRMessageKind InKind = EGRMessageKind::Info) : Text(InText), Kind(InKind) {}

	bool IsSet() const { return !Text.IsEmpty(); }
};

enum class EGRCheckState : uint8
{
	Done,
	Partial,
	Todo,
};

struct FGRCheck
{
	FString Label;
	FString Detail;
	EGRCheckState State = EGRCheckState::Todo;
};

enum class EGRKeyAccess : uint8
{
	NoGame,
	GameDisabled,
	HiddenByRole,
	NoActiveKey,
	Available,
};

/**
 * Everything the GameRebellion window shows and does; the widgets only read it and call
 * it (the Slate counterpart of the Unity window's GRWindowModel). Game thread only.
 * OnChanged fires after anything changes that a list or a combo box shows.
 */
class FGRWindowModel : public TSharedFromThis<FGRWindowModel>
{
public:
	FGRWindowModel();
	~FGRWindowModel();

	/** Restores the session and starts loading; call once, right after construction. */
	void Initialize();

	FSimpleMulticastDelegate OnChanged;

	// ---- Tabs -------------------------------------------------------------------

	EGRTab GetSelectedTab() const { return SelectedTab; }
	void SelectTab(EGRTab Tab);

	// ---- Account ----------------------------------------------------------------

	EGRAuthPhase GetAuthPhase() const { return AuthPhase; }
	bool IsSignedIn() const { return AuthPhase == EGRAuthPhase::SignedIn; }
	const TOptional<FGRUser>& GetUser() const { return User; }
	const FGRMessage& GetAccountMessage() const { return AccountMessage; }

	/** Linux without a keyring: the sign-in lasts only until the editor closes. Unset when it's saved. */
	FGRMessage GetStorageNotice() const;

	EGrEnvironment GetAuthEnvironment() const;

	void SignIn();
	void CancelSignIn();
	void SignOut();

	// ---- Games ------------------------------------------------------------------

	const TArray<TSharedPtr<FGRStudio>>& GetStudios() const { return Studios; }
	TSharedPtr<FGRStudio> GetSelectedStudio() const { return SelectedStudio; }
	const TArray<TSharedPtr<FGRGame>>& GetGames() const { return Games; }
	TSharedPtr<FGRGame> GetSelectedGame() const { return SelectedGame; }
	bool IsLoadingGames() const { return bLoadingGames; }
	const FGRMessage& GetGamesMessage() const { return GamesMessage; }

	void SelectStudio(TSharedPtr<FGRStudio> Studio);
	void SelectGame(TSharedPtr<FGRGame> Game);
	void ReloadGames();

	// ---- Game settings ----------------------------------------------------------

	bool GetAutoInitialize() const { return bAutoInitialize; }
	TSharedPtr<FGRSdkToken> GetSelectedToken() const { return SelectedToken; }
	const FGRMessage& GetSettingsMessage() const { return SettingsMessage; }

	FString GetApiKey() const;
	FString GetApiKeyDisplay() const;
	bool IsKeyRevealed() const { return bKeyRevealed; }
	EGRKeyAccess GetKeyAccess() const;

	/** Why there's no key, and who in the studio can fix it; unset when there is one. */
	FGRMessage GetKeyNotice() const;

	/** Keys belong to the environment the developer signed in to; says so when the settings target another, which Apply switches. */
	FString GetKeyEnvironmentNote() const;

	void SelectToken(TSharedPtr<FGRSdkToken> Token);
	void SetAutoInitialize(bool bEnabled);
	void ToggleKeyReveal();
	void CopyKey();

	/** Writes ApiKey, Environment (the key's, Production) and Auto Initialize to Config/DefaultGame.ini. */
	void Apply();

	/** Project Settings > Plugins > GameRebellion, for every other setting. */
	void OpenProjectSettings();

	// ---- MCP --------------------------------------------------------------------

	const FGRAgentStatus& GetClaudeStatus() const { return ClaudeStatus; }
	bool IsCheckingAgents() const { return bCheckingAgents; }
	bool IsConnecting() const { return bConnecting; }
	const FGRMessage& GetMcpMessage() const { return McpMessage; }

	/** Both servers for the environment the developer signed in to. */
	FGRMcpEndpoints GetEndpoints() const;

	/** Why agents can't reach this editor (bridge not running, relay not built); empty when they can. */
	FString GetBridgeProblem() const;

	/** Asks Claude Code what it has for this project. Takes a few seconds; runs in the background. */
	void CheckAgents();

	/** Installs the relay and registers both servers with Claude Code. */
	void ConnectClaudeCode();

	void CopyGenericConfig();
	void CopyCodexConfig();
	void CopyClaudeCommands();

	// ---- Integration ------------------------------------------------------------

	const TArray<FGRCheck>& GetChecks() const { return Checks; }
	void RefreshIntegration();

	FString StudioName(const TSharedPtr<FGRGame>& Game) const;

private:
	void Notify();

	void VerifySession();
	void EndSession(const FGRMessage& Message);

	void LoadGames();
	void LoadStudioGames(TSharedPtr<FGRStudio> Studio, int32 Version);
	void ConnectGame(TSharedPtr<FGRGame> Game);
	int32 BeginLoad();
	bool IsCurrent(int32 Version) const { return Version == LoadVersion; }
	void EndLoad(int32 Version);
	void FailLoad(int32 Version, const FGRApiError& Error);

	/** Checks out or makes sure Config/DefaultGame.ini can be written; an error message when it can't. */
	FString PrepareDefaultGameIni(FString& OutNote) const;

	void ScanProject();
	bool PollScan(float DeltaTime);
	void RefreshChecks();
	FGRCheck KeyCheck() const;
	FGRCheck InitializationCheck() const;

	EGRTab SelectedTab = EGRTab::Game;

	EGRAuthPhase AuthPhase = EGRAuthPhase::SignedOut;
	TOptional<FGRUser> User;
	FGRMessage AccountMessage;
	TSharedPtr<FGRCancel, ESPMode::ThreadSafe> SignInCancel;

	TArray<TSharedPtr<FGRStudio>> Studios;
	TSharedPtr<FGRStudio> SelectedStudio;
	TArray<TSharedPtr<FGRGame>> Games;
	TSharedPtr<FGRGame> SelectedGame;
	bool bLoadingGames = false;
	FGRMessage GamesMessage;
	int32 LoadVersion = 0;

	bool bAutoInitialize = true;
	bool bKeyRevealed = false;
	TSharedPtr<FGRSdkToken> SelectedToken;
	FGRMessage SettingsMessage;

	FGRAgentStatus ClaudeStatus = { EGRAgentState::Checking, TEXT("Checking\u2026") };
	bool bCheckingAgents = false;
	bool bConnecting = false;
	FGRMessage McpMessage;
	FDateTime AgentsCheckedUtc;

	/** Runs Work on a worker thread and Done with its result on the game thread, if the model is still there. */
	template <typename TResult>
	void RunInBackground(TUniqueFunction<TResult()> Work, TFunction<void(FGRWindowModel&, const TResult&)> Done);

	TOptional<FGRSourceScan> SourceScan;

	/** The scan runs on a worker; the game thread picks up its result from a ticker. */
	TFuture<FGRSourceScan> ScanFuture;
	FTSTicker::FDelegateHandle ScanTicker;
	TArray<FGRCheck> Checks;
};
