#pragma once

#include "CoreMinimal.h"

/** One of the developer's studios (GET /v1/studios/). */
struct FGRStudio
{
	FString Id;
	FString Name;

	/** owner, admin, member or viewer; empty when the API doesn't say. */
	FString Role;

	/** role_name, as the dashboard shows it ("Viewer"); falls back to Role. */
	FString RoleName;

	/** The studio picked when the project hasn't chosen one. */
	bool bIsDefault = false;
};

/** An active SDK key of a game (sdk_tokens). */
struct FGRSdkToken
{
	FString Id;
	FString Label;

	/** What the game uses as ApiKey. */
	FString Value;
};

/** One of a studio's connected games (GET /v1/studios/{id}/games/, newest first). */
struct FGRGame
{
	FString Id;
	FString StudioId;
	FString Name;
	FString Genre;
	FString Platform;

	/** Switched off by the studio's plan; the server sends no SDK key for it. */
	bool bIsDisabled = false;

	/** True when the server withholds keys from the developer's role. */
	bool bKeysHidden = false;

	/** The game's active SDK keys; empty when it has none, or when they're hidden. */
	TArray<TSharedPtr<FGRSdkToken>> SdkTokens;
};

enum class EGRApiError : uint8
{
	None,

	/** The session ended (401 after a refresh), or the token predates a scope the API needs (403 insufficient_scope). */
	SignInAgain,

	/** 404: the developer isn't a member of that studio any more. */
	NotFound,

	Failed,
};

struct FGRApiError
{
	EGRApiError Kind = EGRApiError::None;
	FString Message;

	bool IsSet() const { return Kind != EGRApiError::None; }
};

/**
 * The GameRebellion app API, read with the window's token, which needs studios:read
 * (EDITOR_BACKEND_REQUIREMENTS.md). The same endpoints and the same lenient reading as
 * the Unity window: a bare array or DRF's {results, next}, numeric or text ids.
 * Callbacks run on the game thread.
 */
namespace GRPlatformApi
{
	void GetStudios(TFunction<void(TArray<TSharedPtr<FGRStudio>> Studios, const FGRApiError& Error)> Done);

	/** The studio's connected games, newest first, each with its SDK keys when the role allows. */
	void GetGames(const FString& StudioId, TFunction<void(TArray<TSharedPtr<FGRGame>> Games, const FGRApiError& Error)> Done);
}
