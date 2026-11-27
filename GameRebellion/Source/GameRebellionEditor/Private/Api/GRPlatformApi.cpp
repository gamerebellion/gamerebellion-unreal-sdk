#include "Api/GRPlatformApi.h"

#if GR_EDITOR_SUPPORTED

#include "Api/GRHttp.h"
#include "Auth/GRAuthConfig.h"
#include "Auth/GROAuthService.h"
#include "GenericPlatform/GenericPlatformHttp.h"

namespace
{
	constexpr int32 MaxPages = 20;

	using FItems = TArray<TSharedPtr<FJsonObject>>;
	using FListDone = TFunction<void(FItems Items, const FGRApiError& Error)>;

	FGRApiError ApiError(EGRApiError Kind, const FString& Message)
	{
		FGRApiError Error;
		Error.Kind = Kind;
		Error.Message = Message;
		return Error;
	}

	/** The error code a 401/403 names in WWW-Authenticate (RFC 6750), e.g. insufficient_scope. */
	FString ChallengeError(const FString& Header)
	{
		const int32 Start = Header.Find(TEXT("error=\""));
		if (Start == INDEX_NONE)
		{
			return FString();
		}

		const int32 ValueStart = Start + 7;
		const int32 End = Header.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, ValueStart);
		return End > ValueStart ? Header.Mid(ValueStart, End - ValueStart) : FString();
	}

	/** One GET, with one retry on a 401 after a forced refresh. */
	void GetJson(const FString& Url, const FString& Path, int32 Attempt, TFunction<void(TSharedPtr<FJsonValue>, const FGRApiError&)> Done)
	{
		FGROAuthService::Get().GetAccessToken(Attempt > 0, [Url, Path, Attempt, Done](const FString& Token, const FString& TokenError)
		{
			if (Token.IsEmpty())
			{
				Done(nullptr, TokenError.IsEmpty()
					? ApiError(EGRApiError::SignInAgain, TEXT("Your GameRebellion session has ended. Sign in again."))
					: ApiError(EGRApiError::Failed, TokenError));
				return;
			}

			GRHttp::Get(Url, Token, [Url, Path, Attempt, Done](const FGRHttpResult& Result)
			{
				if (Result.IsSuccess())
				{
					const TSharedPtr<FJsonValue> Root = GRHttp::Parse(Result.Body);
					Done(Root, Root.IsValid() ? FGRApiError() : ApiError(EGRApiError::Failed, Path + TEXT(" didn't answer with JSON.")));
					return;
				}

				if (!Result.bConnected)
				{
					Done(nullptr, ApiError(EGRApiError::Failed, Result.Describe()));
					return;
				}

				if (Result.Status == 401 && Attempt == 0)
				{
					GetJson(Url, Path, Attempt + 1, Done);
					return;
				}

				// DRF's {"detail", "code"}, or OAuth's {"error", "error_description"}.
				const TSharedPtr<FJsonObject> Body = GRHttp::ParseObject(Result.Body);
				const FString Detail = GRHttp::Text(Body, { TEXT("detail"), TEXT("error_description"), TEXT("message"), TEXT("error") });
				const FString Code = GRHttp::Text(Body, { TEXT("code"), TEXT("error") });

				switch (Result.Status)
				{
				case 401:
					Done(nullptr, ApiError(EGRApiError::SignInAgain, TEXT("Your GameRebellion session has ended. Sign in again.")));
					return;
				case 403:
					if (Code == TEXT("insufficient_scope") || ChallengeError(Result.WwwAuthenticate) == TEXT("insufficient_scope"))
					{
						Done(nullptr, ApiError(EGRApiError::SignInAgain,
							TEXT("Sign in again to let the editor read your studios: your sign-in is from before that permission existed.")));
						return;
					}
					Done(nullptr, ApiError(EGRApiError::Failed, TEXT("Your role in this studio doesn't allow this. Ask a studio owner or admin for access.")));
					return;
				case 404:
					Done(nullptr, ApiError(EGRApiError::NotFound, TEXT("You're not a member of that studio any more.")));
					return;
				default:
					Done(nullptr, ApiError(EGRApiError::Failed, FString::Printf(TEXT("%s answered %d: %s"), *Path, Result.Status,
						Detail.IsEmpty() ? *Result.Describe() : *Detail)));
					return;
				}
			});
		});
	}

	/** All items of a list endpoint, following DRF's "next" links. */
	void GetPages(const FString& Url, const FString& Path, int32 Page, TSharedRef<FItems> Items, FListDone Done)
	{
		GetJson(Url, Path, 0, [Path, Page, Items, Done](TSharedPtr<FJsonValue> Root, const FGRApiError& Error)
		{
			if (Error.IsSet())
			{
				Done(FItems(), Error);
				return;
			}

			const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
			TSharedPtr<FJsonObject> Envelope;
			if (Root->Type == EJson::Array)
			{
				List = &Root->AsArray();
			}
			else if (Root->Type == EJson::Object)
			{
				Envelope = Root->AsObject();
				for (const TCHAR* Name : { TEXT("results"), TEXT("data"), TEXT("items") })
				{
					if ((List = GRHttp::Array(Envelope, Name)) != nullptr)
					{
						break;
					}
				}
			}

			if (!List)
			{
				Done(FItems(), ApiError(EGRApiError::Failed, Path + TEXT(" answered in a shape the window doesn't know yet.")));
				return;
			}

			for (const TSharedPtr<FJsonValue>& Value : *List)
			{
				if (Value.IsValid() && Value->Type == EJson::Object)
				{
					Items->Add(Value->AsObject());
				}
			}

			const FString Next = GRHttp::Text(Envelope, { TEXT("next") });
			if (Next.IsEmpty() || Page + 1 >= MaxPages)
			{
				Done(*Items, FGRApiError());
				return;
			}
			GetPages(Next, Path, Page + 1, Items, Done);
		});
	}

	void GetList(const FString& Path, FListDone Done)
	{
		const FString Url = FGRAuthConfig::ApiBaseUrl(FGROAuthService::Get().GetEnvironment()) + Path;
		GetPages(Url, Path, 0, MakeShared<FItems>(), MoveTemp(Done));
	}

	FString JoinPlatforms(const TArray<TSharedPtr<FJsonValue>>* Values)
	{
		if (!Values)
		{
			return FString();
		}

		TArray<FString> Names;
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			FString Name;
			if (Value.IsValid() && Value->Type == EJson::String)
			{
				Name = Value->AsString();
			}
			else if (Value.IsValid() && Value->Type == EJson::Object)
			{
				Name = GRHttp::Text(Value->AsObject(), { TEXT("name"), TEXT("platform"), TEXT("slug") });
			}

			if (!Name.IsEmpty())
			{
				Names.Add(Name);
			}
		}
		return FString::Join(Names, TEXT(", "));
	}
}

void GRPlatformApi::GetStudios(TFunction<void(TArray<TSharedPtr<FGRStudio>> Studios, const FGRApiError& Error)> Done)
{
	GetList(TEXT("/v1/studios/"), [Done](FItems Items, const FGRApiError& Error)
	{
		TArray<TSharedPtr<FGRStudio>> Studios;
		for (const TSharedPtr<FJsonObject>& Item : Items)
		{
			const FString Id = GRHttp::Text(Item, { TEXT("id"), TEXT("uuid"), TEXT("pk") });
			if (Id.IsEmpty())
			{
				continue;
			}

			TSharedPtr<FGRStudio> Studio = MakeShared<FGRStudio>();
			Studio->Id = Id;
			Studio->Name = GRHttp::Text(Item, { TEXT("name"), TEXT("title"), TEXT("display_name"), TEXT("slug") });
			if (Studio->Name.IsEmpty())
			{
				Studio->Name = Id;
			}
			Studio->Role = GRHttp::Text(Item, { TEXT("role") });
			if (Studio->Role.IsEmpty())
			{
				Studio->Role = GRHttp::Text(GRHttp::Object(Item, TEXT("role")), { TEXT("name"), TEXT("code") });
			}
			Studio->RoleName = GRHttp::Text(Item, { TEXT("role_name") });
			if (Studio->RoleName.IsEmpty())
			{
				Studio->RoleName = Studio->Role;
			}
			Studio->bIsDefault = GRHttp::Bool(Item, TEXT("is_default"));
			Studios.Add(Studio);
		}
		Done(MoveTemp(Studios), Error);
	});
}

void GRPlatformApi::GetGames(const FString& StudioId, TFunction<void(TArray<TSharedPtr<FGRGame>> Games, const FGRApiError& Error)> Done)
{
	const FString Path = FString::Printf(TEXT("/v1/studios/%s/games/"), *FGenericPlatformHttp::UrlEncode(StudioId));
	GetList(Path, [StudioId, Done](FItems Items, const FGRApiError& Error)
	{
		TArray<TSharedPtr<FGRGame>> Games;
		for (const TSharedPtr<FJsonObject>& Item : Items)
		{
			const FString Id = GRHttp::Text(Item, { TEXT("id"), TEXT("uuid"), TEXT("pk") });
			if (Id.IsEmpty())
			{
				continue;
			}

			TSharedPtr<FGRGame> Game = MakeShared<FGRGame>();
			Game->Id = Id;
			Game->StudioId = StudioId;
			Game->Name = GRHttp::Text(Item, { TEXT("name"), TEXT("title") });
			if (Game->Name.IsEmpty())
			{
				Game->Name = Id;
			}
			Game->Genre = GRHttp::Text(Item, { TEXT("main_genre") });
			if (Game->Genre.IsEmpty())
			{
				Game->Genre = GRHttp::Text(GRHttp::Object(Item, TEXT("main_genre")), { TEXT("name"), TEXT("title") });
			}
			Game->Platform = JoinPlatforms(GRHttp::Array(Item, TEXT("platforms")));
			if (Game->Platform.IsEmpty())
			{
				Game->Platform = GRHttp::Text(Item, { TEXT("platform") });
			}
			Game->bIsDisabled = GRHttp::Bool(Item, TEXT("is_disabled"));

			// sdk_tokens: active keys only. The server filters them by role, by leaving the
			// field out or by sending keys without a token_value: either way, hidden.
			const TArray<TSharedPtr<FJsonValue>>* Entries = GRHttp::Array(Item, TEXT("sdk_tokens"));
			Game->bKeysHidden = Entries == nullptr;
			if (Entries)
			{
				for (const TSharedPtr<FJsonValue>& Entry : *Entries)
				{
					const TSharedPtr<FJsonObject> Object = Entry.IsValid() && Entry->Type == EJson::Object ? Entry->AsObject() : nullptr;
					const FString Value = GRHttp::Text(Object, { TEXT("token_value") });
					if (Value.IsEmpty())
					{
						continue;
					}

					TSharedPtr<FGRSdkToken> Token = MakeShared<FGRSdkToken>();
					Token->Id = GRHttp::Text(Object, { TEXT("id") });
					Token->Label = GRHttp::Text(Object, { TEXT("token_label") });
					if (Token->Label.IsEmpty())
					{
						Token->Label = TEXT("SDK key");
					}
					Token->Value = Value;
					Game->SdkTokens.Add(Token);
				}
				Game->bKeysHidden = Game->SdkTokens.IsEmpty() && Entries->Num() > 0;
			}
			Games.Add(Game);
		}
		Done(MoveTemp(Games), Error);
	});
}

#endif // GR_EDITOR_SUPPORTED
