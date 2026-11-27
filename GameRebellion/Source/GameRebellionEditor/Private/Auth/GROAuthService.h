#pragma once

#include "CoreMinimal.h"
#include "GameRebellionSettings.h"

class FGRLoopbackListener;
struct FGRHttpResult;

/** The developer signed in to the window. */
struct FGRUser
{
	FString Name;
	FString Email;
};

/** Set to stop a sign-in that's waiting for the browser. */
struct FGRCancel
{
	FThreadSafeBool bCancelled;
};

using FGRCancelRef = TSharedRef<FGRCancel, ESPMode::ThreadSafe>;

/**
 * The window's sign-in, to gr-backend's plugin client contract (EDITOR_MCP_ARCHITECTURE.md
 * §4): OAuth 2.1 authorization code with PKCE, in the system browser, with a loopback
 * redirect (RFC 8252), as the first-party public client gr-unity, for
 * resource=https://api.gamerebellion.com. The same contract as the Unity window.
 *
 * The refresh token lives in the OS credential store and rotates on every use; the
 * access token (15 minutes) only in memory, so a restart refreshes from the store.
 * Tokens never leave this class except to API calls, and are never logged.
 *
 * One instance for the editor session, so a closed and reopened tab keeps its session.
 * Callbacks run on the game thread.
 */
class FGROAuthService : public TSharedFromThis<FGROAuthService>
{
public:
	static FGROAuthService& Get();
	static void Shutdown();

	/** False once the module has shut the service down; Get() would make a new one. */
	static bool IsRunning() { return Instance.IsValid(); }

	/** The environment to sign in to: always Production. Each one keeps its own session. */
	EGrEnvironment GetEnvironment() const;

	/** The signed-in user for the environment, from the saved profile; unset when signed out. */
	TOptional<FGRUser> CurrentUser() const;

	/** Opens the browser and completes once the developer has signed in. Error empty and no user: cancelled. */
	void SignIn(const FGRCancelRef& Cancel, TFunction<void(const TOptional<FGRUser>& User, const FString& Error)> Done);

	/** Stops that sign-in, also while it waits for the browser; its Done then reports cancelled. */
	void CancelSignIn(const FGRCancelRef& Cancel);

	/**
	 * A current access token, refreshed when it's within a minute of expiring, or when
	 * bForceRefresh is set (after a 401). One refresh runs at a time and every caller
	 * shares it: a rotated refresh token reused after the server's grace window revokes
	 * the session. Token and Error both empty: there's no session any more.
	 */
	void GetAccessToken(bool bForceRefresh, TFunction<void(const FString& Token, const FString& Error)> Done);

	/** Forgets the session locally and revokes it on the server. */
	void SignOut();

private:
	struct FOidc
	{
		FString Issuer;
		FString AuthorizationEndpoint;
		FString TokenEndpoint;
		FString UserInfoEndpoint;
		FString RevocationEndpoint;
	};

	struct FTokens
	{
		FString AccessToken;
		FString RefreshToken;
		FString IdToken;
		int32 ExpiresIn = 0;
		FString Error;
		FString ErrorDescription;
	};

	struct FAccess
	{
		FString Token;
		FDateTime Expiry;
	};

	void Discover(TFunction<void(const FOidc* Configuration, const FString& Error)> Done);
	void ExchangeCode(const FOidc& Configuration, const FString& Code, const FString& RedirectUri, const FString& Verifier,
		TFunction<void(const TOptional<FGRUser>&, const FString&)> Done);
	void ReadUser(const FOidc& Configuration, const FTokens& Tokens, TFunction<void(const FGRUser&)> Done);
	void Refresh();
	void FinishRefresh(const FString& Token, const FString& Error);
	void Revoke(EGrEnvironment Environment, const FString& RefreshToken);

	/** Saves the rotated refresh token first, then the access token; an error when the store refused. */
	FString StoreTokens(const FTokens& Tokens);
	void SaveUser(const FGRUser& User);
	void ForgetSession();

	static FTokens ParseTokens(const FGRHttpResult& Result);
	static FString TokenError(const FTokens& Tokens, const TCHAR* Context);

	FString EnvironmentKey(const TCHAR* Name) const;
	FString RefreshTokenAccount() const;

	TMap<FString, FOidc> Configurations;
	TMap<FString, FAccess> AccessTokens;

	/** Profiles kept only for this editor session, per environment: Linux without a keyring. */
	TMap<FString, FGRUser> SessionUsers;

	bool bRefreshing = false;
	TArray<TFunction<void(const FString&, const FString&)>> RefreshWaiters;

	TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> Listener;

	static TSharedPtr<FGROAuthService> Instance;
};
