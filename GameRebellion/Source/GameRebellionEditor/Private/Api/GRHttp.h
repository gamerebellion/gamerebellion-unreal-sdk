#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

/** One HTTP exchange; error answers included, since OAuth errors arrive as 400s with a JSON body. */
struct FGRHttpResult
{
	/** False when no answer arrived at all: offline, DNS, TLS, timeout. */
	bool bConnected = false;
	int32 Status = 0;
	FString Body;
	FString WwwAuthenticate;
	FString Host;

	bool IsSuccess() const { return bConnected && Status >= 200 && Status < 300; }

	/** "Couldn't reach host" or "host answered 503": for a request that didn't give what was needed. */
	FString Describe() const;
};

using FGRHttpDone = TFunction<void(const FGRHttpResult&)>;

/**
 * HTTP and JSON for the window: the engine's HTTP module with a named User-Agent and a
 * 30-second timeout. Completion callbacks run on the game thread. Tokens are never logged.
 */
namespace GRHttp
{
	void Get(const FString& Url, const FString& BearerToken, FGRHttpDone Done);
	void PostForm(const FString& Url, const TArray<TPair<FString, FString>>& Fields, FGRHttpDone Done);

	FString Host(const FString& Url);

	/** The body as JSON, object or array; null when it isn't JSON. */
	TSharedPtr<FJsonValue> Parse(const FString& Body);
	TSharedPtr<FJsonObject> ParseObject(const FString& Body);

	/** The first of Names that holds a non-empty string or a number, as text; empty otherwise. */
	FString Text(const TSharedPtr<FJsonObject>& Object, std::initializer_list<const TCHAR*> Names);
	bool Bool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Name);
	TSharedPtr<FJsonObject> Object(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Name);
	const TArray<TSharedPtr<FJsonValue>>* Array(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Name);
}
