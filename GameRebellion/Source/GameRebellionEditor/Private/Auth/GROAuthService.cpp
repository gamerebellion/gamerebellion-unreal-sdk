#include "Auth/GROAuthService.h"

#if GR_EDITOR_SUPPORTED

#include "Api/GRHttp.h"
#include "Auth/GRAuthConfig.h"
#include "Auth/GRCredentialStore.h"
#include "Auth/GRLoopbackListener.h"
#include "Auth/GROAuthUtil.h"
#include "HAL/PlatformProcess.h"

DEFINE_LOG_CATEGORY_STATIC(LogGameRebellionAuth, Log, All);

TSharedPtr<FGROAuthService> FGROAuthService::Instance;

namespace
{
	const FTimespan SignInTimeout = FTimespan::FromMinutes(5.0);
	const FTimespan RefreshMargin = FTimespan::FromMinutes(1.0);

	bool SameIssuer(FString A, FString B)
	{
		A.RemoveFromEnd(TEXT("/"));
		B.RemoveFromEnd(TEXT("/"));
		return A.Equals(B, ESearchCase::CaseSensitive);
	}
}

FGROAuthService& FGROAuthService::Get()
{
	if (!Instance.IsValid())
	{
		Instance = MakeShared<FGROAuthService>();

		// Earlier builds kept the Linux refresh token in the editor config, unencrypted.
		for (const EGrEnvironment Each : { EGrEnvironment::Production, EGrEnvironment::Staging, EGrEnvironment::Development })
		{
			GRCredentialStore::MoveOutOfEditorConfig(FGRAuthConfig::EnvironmentName(Each) + TEXT(".refresh_token"));
		}
	}
	return *Instance;
}

void FGROAuthService::Shutdown()
{
	if (Instance.IsValid() && Instance->Listener.IsValid())
	{
		Instance->Listener->Cancel();
	}
	Instance.Reset();
}

EGrEnvironment FGROAuthService::GetEnvironment() const
{
	return FGRAuthConfig::SignInEnvironment;
}

FString FGROAuthService::EnvironmentKey(const TCHAR* Name) const
{
	// Per environment, so a Development session never answers for Production.
	return FGRAuthConfig::EnvironmentName(GetEnvironment()) + TEXT(".") + Name;
}

FString FGROAuthService::RefreshTokenAccount() const
{
	return FGRAuthConfig::EnvironmentName(GetEnvironment()) + TEXT(".refresh_token");
}

TOptional<FGRUser> FGROAuthService::CurrentUser() const
{
	const FString Email = FGRAuthConfig::GetUserValue(EnvironmentKey(TEXT("UserEmail")));
	const FString Name = FGRAuthConfig::GetUserValue(EnvironmentKey(TEXT("UserName")));
	if (Email.IsEmpty() && Name.IsEmpty())
	{
		if (const FGRUser* SessionUser = SessionUsers.Find(FGRAuthConfig::EnvironmentName(GetEnvironment())))
		{
			return *SessionUser;
		}
		return {};
	}
	return FGRUser{ Name, Email };
}

// ---- Sign-in -------------------------------------------------------------------

void FGROAuthService::SignIn(const FGRCancelRef& Cancel, TFunction<void(const TOptional<FGRUser>& User, const FString& Error)> Done)
{
	TWeakPtr<FGROAuthService> WeakThis = AsShared();
	Discover([WeakThis, Cancel, Done](const FOidc* Configuration, const FString& DiscoverError)
	{
		TSharedPtr<FGROAuthService> This = WeakThis.Pin();
		if (!This.IsValid() || Cancel->bCancelled)
		{
			Done({}, FString());
			return;
		}

		if (!Configuration)
		{
			Done({}, DiscoverError);
			return;
		}

		FString ListenError;
		TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> Listener = FGRLoopbackListener::Start(ListenError);
		if (!Listener.IsValid())
		{
			Done({}, ListenError);
			return;
		}

		This->Listener = Listener;
		const FString Verifier = GROAuthUtil::NewVerifier();
		const FString State = GROAuthUtil::NewState();
		const FString RedirectUri = Listener->RedirectUri();
		const FOidc Oidc = *Configuration;

		// The system browser, never an embedded view: the editor never sees the password.
		const FString Url = Oidc.AuthorizationEndpoint + TEXT("?") + GROAuthUtil::FormEncode({
			{ TEXT("response_type"), TEXT("code") },
			{ TEXT("client_id"), FGRAuthConfig::ClientId },
			{ TEXT("redirect_uri"), RedirectUri },
			{ TEXT("code_challenge"), GROAuthUtil::Challenge(Verifier) },
			{ TEXT("code_challenge_method"), TEXT("S256") },
			{ TEXT("state"), State },
			{ TEXT("resource"), FGRAuthConfig::ApiResource },
			{ TEXT("scope"), FGRAuthConfig::Scopes },
		});

		FString LaunchError;
		FPlatformProcess::LaunchURL(*Url, nullptr, &LaunchError);
		if (!LaunchError.IsEmpty())
		{
			This->Listener.Reset();
			Done({}, FString::Printf(TEXT("Couldn't open the browser: %s"), *LaunchError));
			return;
		}

		Listener->WaitForCallback(SignInTimeout,
			[WeakThis, Cancel, Done, Oidc, Verifier, State, RedirectUri](EGRCallbackResult Result, const TMap<FString, FString>& Callback)
			{
				TSharedPtr<FGROAuthService> This = WeakThis.Pin();
				if (!This.IsValid())
				{
					return;
				}

				This->Listener.Reset();
				switch (Result)
				{
				case EGRCallbackResult::Cancelled:
					Done({}, FString());
					return;
				case EGRCallbackResult::TimedOut:
					Done({}, FString::Printf(TEXT("Sign-in timed out after %d minutes. Try again."), static_cast<int32>(SignInTimeout.GetTotalMinutes())));
					return;
				case EGRCallbackResult::Failed:
					Done({}, TEXT("The local sign-in listener stopped. Try again."));
					return;
				default:
					break;
				}

				const FString* ReturnedState = Callback.Find(TEXT("state"));
				if (!ReturnedState || *ReturnedState != State)
				{
					Done({}, TEXT("The sign-in answer didn't match this request, so it was ignored. Try again."));
					return;
				}

				// RFC 9207: the answer must come from the server this request went to.
				const FString* Issuer = Callback.Find(TEXT("iss"));
				if (!Issuer || !SameIssuer(*Issuer, Oidc.Issuer))
				{
					Done({}, TEXT("The sign-in answer came from an unexpected server, so it was ignored. Try again."));
					return;
				}

				if (const FString* Error = Callback.Find(TEXT("error")))
				{
					const FString* Description = Callback.Find(TEXT("error_description"));
					Done({}, *Error == TEXT("access_denied")
						? FString(TEXT("Sign-in was cancelled in the browser."))
						: FString::Printf(TEXT("Sign-in failed: %s."), Description ? **Description : **Error));
					return;
				}

				const FString* Code = Callback.Find(TEXT("code"));
				if (!Code || Code->IsEmpty())
				{
					Done({}, TEXT("The sign-in answer had no authorization code. Try again."));
					return;
				}

				// The code lives about a minute: exchange it straight away.
				This->ExchangeCode(Oidc, *Code, RedirectUri, Verifier, Done);
			});

	});
}

void FGROAuthService::CancelSignIn(const FGRCancelRef& Cancel)
{
	Cancel->bCancelled = true;
	if (Listener.IsValid())
	{
		Listener->Cancel();
	}
}

void FGROAuthService::ExchangeCode(const FOidc& Configuration, const FString& Code, const FString& RedirectUri, const FString& Verifier,
	TFunction<void(const TOptional<FGRUser>&, const FString&)> Done)
{
	TWeakPtr<FGROAuthService> WeakThis = AsShared();
	GRHttp::PostForm(Configuration.TokenEndpoint, {
		{ TEXT("grant_type"), TEXT("authorization_code") },
		{ TEXT("client_id"), FGRAuthConfig::ClientId },
		{ TEXT("code"), Code },
		{ TEXT("redirect_uri"), RedirectUri },
		{ TEXT("code_verifier"), Verifier },
		{ TEXT("resource"), FGRAuthConfig::ApiResource },
	},
	[WeakThis, Configuration, Done](const FGRHttpResult& Result)
	{
		TSharedPtr<FGROAuthService> This = WeakThis.Pin();
		if (!This.IsValid())
		{
			return;
		}

		const FTokens Tokens = ParseTokens(Result);
		if (!Tokens.Error.IsEmpty())
		{
			Done({}, TokenError(Tokens, TEXT("Couldn't finish signing in")));
			return;
		}

		if (Tokens.AccessToken.IsEmpty())
		{
			Done({}, FString::Printf(TEXT("Couldn't finish signing in: %s"), *Result.Describe()));
			return;
		}

		if (Tokens.RefreshToken.IsEmpty())
		{
			Done({}, TEXT("The sign-in server returned no refresh token, so the session couldn't be kept."));
			return;
		}

		const FString StoreError = This->StoreTokens(Tokens);
		if (!StoreError.IsEmpty())
		{
			Done({}, StoreError);
			return;
		}

		This->ReadUser(Configuration, Tokens, [WeakThis, Done](const FGRUser& User)
		{
			TSharedPtr<FGROAuthService> This = WeakThis.Pin();
			if (!This.IsValid())
			{
				return;
			}

			This->SaveUser(User);
			Done(User, FString());
		});
	});
}

void FGROAuthService::ReadUser(const FOidc& Configuration, const FTokens& Tokens, TFunction<void(const FGRUser&)> Done)
{
	// Who signed in, from /userinfo; the ID token (same claims) if that call fails.
	auto Finish = [Tokens, Done](FGRClaims Claims)
	{
		if (Claims.Email.IsEmpty() && Claims.Sub.IsEmpty())
		{
			Claims = GROAuthUtil::ReadClaims(Tokens.IdToken).Get(FGRClaims());
		}

		const FString FullName = (Claims.GivenName + TEXT(" ") + Claims.FamilyName).TrimStartAndEnd();
		FGRUser User;
		User.Email = Claims.Email;
		User.Name = !Claims.Name.IsEmpty() ? Claims.Name : !FullName.IsEmpty() ? FullName : Claims.Email;
		Done(User);
	};

	if (Configuration.UserInfoEndpoint.IsEmpty())
	{
		Finish(FGRClaims());
		return;
	}

	GRHttp::Get(Configuration.UserInfoEndpoint, Tokens.AccessToken, [Finish](const FGRHttpResult& Result)
	{
		if (!Result.IsSuccess())
		{
			UE_LOG(LogGameRebellionAuth, Warning, TEXT("%s Reading the profile from the ID token instead."), *Result.Describe());
			Finish(FGRClaims());
			return;
		}
		Finish(GROAuthUtil::ClaimsFromJson(GRHttp::ParseObject(Result.Body)));
	});
}

// ---- Tokens --------------------------------------------------------------------

void FGROAuthService::GetAccessToken(bool bForceRefresh, TFunction<void(const FString& Token, const FString& Error)> Done)
{
	if (!bForceRefresh)
	{
		if (const FAccess* Access = AccessTokens.Find(FGRAuthConfig::EnvironmentName(GetEnvironment())))
		{
			if (!Access->Token.IsEmpty() && FDateTime::UtcNow() + RefreshMargin < Access->Expiry)
			{
				Done(Access->Token, FString());
				return;
			}
		}
	}

	RefreshWaiters.Add(MoveTemp(Done));
	if (!bRefreshing)
	{
		bRefreshing = true;
		Refresh();
	}
}

void FGROAuthService::Refresh()
{
	FString RefreshToken;
	FString StoreError;
	if (!GRCredentialStore::Read(RefreshTokenAccount(), RefreshToken, StoreError))
	{
		FinishRefresh(FString(), StoreError);
		return;
	}

	if (RefreshToken.IsEmpty())
	{
		ForgetSession();
		FinishRefresh(FString(), FString());
		return;
	}

	TWeakPtr<FGROAuthService> WeakThis = AsShared();
	Discover([WeakThis, RefreshToken](const FOidc* Configuration, const FString& DiscoverError)
	{
		TSharedPtr<FGROAuthService> This = WeakThis.Pin();
		if (!This.IsValid())
		{
			return;
		}

		if (!Configuration)
		{
			This->FinishRefresh(FString(), DiscoverError);
			return;
		}

		GRHttp::PostForm(Configuration->TokenEndpoint, {
			{ TEXT("grant_type"), TEXT("refresh_token") },
			{ TEXT("client_id"), FGRAuthConfig::ClientId },
			{ TEXT("refresh_token"), RefreshToken },
			{ TEXT("resource"), FGRAuthConfig::ApiResource },
		},
		[WeakThis](const FGRHttpResult& Result)
		{
			TSharedPtr<FGROAuthService> This = WeakThis.Pin();
			if (!This.IsValid())
			{
				return;
			}

			const FTokens Tokens = ParseTokens(Result);
			if (Tokens.Error == TEXT("invalid_grant"))
			{
				// Expired (30 days unused), revoked, or reused after rotation.
				This->ForgetSession();
				This->FinishRefresh(FString(), FString());
				return;
			}

			if (!Tokens.Error.IsEmpty())
			{
				This->FinishRefresh(FString(), TokenError(Tokens, TEXT("Couldn't refresh the GameRebellion session")));
				return;
			}

			if (Tokens.AccessToken.IsEmpty())
			{
				This->FinishRefresh(FString(), FString::Printf(TEXT("Couldn't refresh the GameRebellion session: %s"), *Result.Describe()));
				return;
			}

			// Before anything else: the old refresh token is now spent.
			const FString StoreError = This->StoreTokens(Tokens);
			This->FinishRefresh(StoreError.IsEmpty() ? Tokens.AccessToken : FString(), StoreError);
		});
	});
}

void FGROAuthService::FinishRefresh(const FString& Token, const FString& Error)
{
	bRefreshing = false;
	TArray<TFunction<void(const FString&, const FString&)>> Waiters = MoveTemp(RefreshWaiters);
	RefreshWaiters.Reset();
	for (const TFunction<void(const FString&, const FString&)>& Waiter : Waiters)
	{
		Waiter(Token, Error);
	}
}

FString FGROAuthService::StoreTokens(const FTokens& Tokens)
{
	if (!Tokens.RefreshToken.IsEmpty())
	{
		FString StoreError;
		if (!GRCredentialStore::Write(RefreshTokenAccount(), Tokens.RefreshToken, StoreError))
		{
			return StoreError;
		}
	}

	FAccess& Access = AccessTokens.FindOrAdd(FGRAuthConfig::EnvironmentName(GetEnvironment()));
	Access.Token = Tokens.AccessToken;
	Access.Expiry = FDateTime::UtcNow() + FTimespan::FromSeconds(Tokens.ExpiresIn > 0 ? Tokens.ExpiresIn : 900);
	return FString();
}

// ---- Sign-out ------------------------------------------------------------------

void FGROAuthService::SignOut()
{
	FString RefreshToken;
	FString StoreError;
	if (!GRCredentialStore::Read(RefreshTokenAccount(), RefreshToken, StoreError))
	{
		UE_LOG(LogGameRebellionAuth, Warning, TEXT("%s"), *StoreError);
	}

	const EGrEnvironment Environment = GetEnvironment();
	ForgetSession();
	if (!RefreshToken.IsEmpty())
	{
		Revoke(Environment, RefreshToken);
	}
}

void FGROAuthService::SaveUser(const FGRUser& User)
{
	// The profile lasts as long as the refresh token: across restarts when that's in a
	// credential store, otherwise (Linux without a keyring) until the editor closes, so
	// the window doesn't greet a restarted editor as signed in.
	const FString EnvironmentName = FGRAuthConfig::EnvironmentName(GetEnvironment());
	if (GRCredentialStore::IsSecure())
	{
		FGRAuthConfig::SetUserValue(EnvironmentKey(TEXT("UserName")), User.Name);
		FGRAuthConfig::SetUserValue(EnvironmentKey(TEXT("UserEmail")), User.Email);
		SessionUsers.Remove(EnvironmentName);
	}
	else
	{
		SessionUsers.Add(EnvironmentName, User);
		FGRAuthConfig::RemoveUserValue(EnvironmentKey(TEXT("UserName")));
		FGRAuthConfig::RemoveUserValue(EnvironmentKey(TEXT("UserEmail")));
	}
}

void FGROAuthService::ForgetSession()
{
	AccessTokens.Remove(FGRAuthConfig::EnvironmentName(GetEnvironment()));
	SessionUsers.Remove(FGRAuthConfig::EnvironmentName(GetEnvironment()));
	FGRAuthConfig::RemoveUserValue(EnvironmentKey(TEXT("UserName")));
	FGRAuthConfig::RemoveUserValue(EnvironmentKey(TEXT("UserEmail")));

	FString StoreError;
	if (!GRCredentialStore::Delete(RefreshTokenAccount(), StoreError))
	{
		UE_LOG(LogGameRebellionAuth, Warning, TEXT("%s"), *StoreError);
	}
}

void FGROAuthService::Revoke(EGrEnvironment Environment, const FString& RefreshToken)
{
	const FString BaseUrl = FGRAuthConfig::AuthBaseUrl(Environment);
	const FOidc* Known = Configurations.Find(BaseUrl);
	const FString Endpoint = Known ? Known->RevocationEndpoint : BaseUrl + TEXT("/oauth/revoke/");
	GRHttp::PostForm(Endpoint, {
		{ TEXT("token"), RefreshToken },
		{ TEXT("token_type_hint"), TEXT("refresh_token") },
		{ TEXT("client_id"), FGRAuthConfig::ClientId },
	},
	[](const FGRHttpResult& Result)
	{
		// Signed out locally either way; an unrevoked refresh token expires after 30 days unused.
		if (!Result.IsSuccess())
		{
			UE_LOG(LogGameRebellionAuth, Warning, TEXT("Couldn't revoke the session on the server: %s"), *Result.Describe());
		}
	});
}

// ---- Discovery and parsing -------------------------------------------------------

void FGROAuthService::Discover(TFunction<void(const FOidc* Configuration, const FString& Error)> Done)
{
	const FString BaseUrl = FGRAuthConfig::AuthBaseUrl(GetEnvironment());
	if (const FOidc* Known = Configurations.Find(BaseUrl))
	{
		Done(Known, FString());
		return;
	}

	TWeakPtr<FGROAuthService> WeakThis = AsShared();
	GRHttp::Get(BaseUrl + TEXT("/.well-known/openid-configuration"), FString(), [WeakThis, BaseUrl, Done](const FGRHttpResult& Result)
	{
		TSharedPtr<FGROAuthService> This = WeakThis.Pin();
		if (!This.IsValid())
		{
			return;
		}

		const TSharedPtr<FJsonObject> Json = Result.IsSuccess() ? GRHttp::ParseObject(Result.Body) : nullptr;
		FOidc Configuration;
		Configuration.Issuer = GRHttp::Text(Json, { TEXT("issuer") });
		Configuration.AuthorizationEndpoint = GRHttp::Text(Json, { TEXT("authorization_endpoint") });
		Configuration.TokenEndpoint = GRHttp::Text(Json, { TEXT("token_endpoint") });
		Configuration.UserInfoEndpoint = GRHttp::Text(Json, { TEXT("userinfo_endpoint") });
		Configuration.RevocationEndpoint = GRHttp::Text(Json, { TEXT("revocation_endpoint") });

		if (Configuration.Issuer.IsEmpty() || Configuration.AuthorizationEndpoint.IsEmpty() || Configuration.TokenEndpoint.IsEmpty())
		{
			Done(nullptr, Result.bConnected && Result.IsSuccess()
				? FString::Printf(TEXT("%s doesn't publish an OpenID configuration. Try again in a moment."), *BaseUrl)
				: Result.Describe());
			return;
		}

		// The contract fixes the paths; discovery may leave revocation out.
		if (Configuration.RevocationEndpoint.IsEmpty())
		{
			Configuration.RevocationEndpoint = BaseUrl + TEXT("/oauth/revoke/");
		}

		Done(&This->Configurations.Add(BaseUrl, Configuration), FString());
	});
}

FGROAuthService::FTokens FGROAuthService::ParseTokens(const FGRHttpResult& Result)
{
	FTokens Tokens;
	const TSharedPtr<FJsonObject> Json = Result.bConnected ? GRHttp::ParseObject(Result.Body) : nullptr;
	if (!Json.IsValid())
	{
		return Tokens;
	}

	Tokens.AccessToken = GRHttp::Text(Json, { TEXT("access_token") });
	Tokens.RefreshToken = GRHttp::Text(Json, { TEXT("refresh_token") });
	Tokens.IdToken = GRHttp::Text(Json, { TEXT("id_token") });
	Tokens.ExpiresIn = FCString::Atoi(*GRHttp::Text(Json, { TEXT("expires_in") }));
	Tokens.Error = GRHttp::Text(Json, { TEXT("error") });
	Tokens.ErrorDescription = GRHttp::Text(Json, { TEXT("error_description") });
	return Tokens;
}

FString FGROAuthService::TokenError(const FTokens& Tokens, const TCHAR* Context)
{
	if (Tokens.Error == TEXT("invalid_target"))
	{
		return FString::Printf(TEXT("%s: the server rejected the API resource (%s)."), Context, FGRAuthConfig::ApiResource);
	}
	return FString::Printf(TEXT("%s: %s."), Context, Tokens.ErrorDescription.IsEmpty() ? *Tokens.Error : *Tokens.ErrorDescription);
}

#endif // GR_EDITOR_SUPPORTED
