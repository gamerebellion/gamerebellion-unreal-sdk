#pragma once

#include "CoreMinimal.h"

/** What /userinfo (or the ID token) says about the developer. */
struct FGRClaims
{
	FString Sub;
	FString Name;
	FString GivenName;
	FString FamilyName;
	FString Email;
};

/** PKCE (RFC 7636), random state, form encoding, and reading a JWT's claims. */
namespace GROAuthUtil
{
	/** A code verifier: 32 random bytes, base64url, so 43 characters. */
	FString NewVerifier();

	FString NewState();

	/** The S256 code challenge for Verifier. */
	FString Challenge(const FString& Verifier);

	/** Fresh random bytes from the OS's generator, as a base64url string. */
	FString RandomString(int32 ByteCount);

	/** Fresh random bytes from the OS's generator, as lower-case hex. */
	FString RandomHex(int32 ByteCount);

	FString Base64Url(const uint8* Data, int32 Length);

	/** key=value&… with every key and value percent-encoded. */
	FString FormEncode(const TArray<TPair<FString, FString>>& Fields);

	/** The parameters of a query string, decoded. */
	TMap<FString, FString> ParseQuery(const FString& Query);

	/**
	 * The payload of a JWT, unverified. Only for showing who signed in: the token came
	 * straight from the token endpoint over TLS, and every API that accepts it verifies it.
	 */
	TOptional<FGRClaims> ReadClaims(const FString& Jwt);

	FGRClaims ClaimsFromJson(const TSharedPtr<class FJsonObject>& Object);
}
