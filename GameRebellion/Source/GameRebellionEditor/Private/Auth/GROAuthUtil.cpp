#include "Auth/GROAuthUtil.h"

#if GR_EDITOR_SUPPORTED

#include "Dom/JsonObject.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "Misc/Base64.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

THIRD_PARTY_INCLUDES_START
#define UI UI_ST
#include <openssl/rand.h>
#include <openssl/sha.h>
#undef UI
THIRD_PARTY_INCLUDES_END

FString GROAuthUtil::Base64Url(const uint8* Data, int32 Length)
{
	FString Encoded = FBase64::Encode(Data, static_cast<uint32>(Length), EBase64Mode::UrlSafe);
	while (Encoded.EndsWith(TEXT("=")))
	{
		Encoded.LeftChopInline(1);
	}
	return Encoded;
}

FString GROAuthUtil::RandomString(int32 ByteCount)
{
	TArray<uint8> Bytes;
	Bytes.SetNumZeroed(ByteCount);
	// RAND_bytes draws on the OS's cryptographic generator; failure is fatal for sign-in.
	verify(RAND_bytes(Bytes.GetData(), ByteCount) == 1);
	return Base64Url(Bytes.GetData(), Bytes.Num());
}

FString GROAuthUtil::RandomHex(int32 ByteCount)
{
	TArray<uint8> Bytes;
	Bytes.SetNumZeroed(ByteCount);
	verify(RAND_bytes(Bytes.GetData(), ByteCount) == 1);
	return BytesToHex(Bytes.GetData(), Bytes.Num()).ToLower();
}

FString GROAuthUtil::NewVerifier()
{
	return RandomString(32);
}

FString GROAuthUtil::NewState()
{
	return RandomString(16);
}

FString GROAuthUtil::Challenge(const FString& Verifier)
{
	const FTCHARToUTF8 Ascii(*Verifier);
	uint8 Digest[SHA256_DIGEST_LENGTH];
	SHA256(reinterpret_cast<const unsigned char*>(Ascii.Get()), Ascii.Length(), Digest);
	return Base64Url(Digest, SHA256_DIGEST_LENGTH);
}

FString GROAuthUtil::FormEncode(const TArray<TPair<FString, FString>>& Fields)
{
	FString Query;
	for (const TPair<FString, FString>& Field : Fields)
	{
		if (!Query.IsEmpty())
		{
			Query += TEXT("&");
		}
		Query += FGenericPlatformHttp::UrlEncode(Field.Key) + TEXT("=") + FGenericPlatformHttp::UrlEncode(Field.Value);
	}
	return Query;
}

TMap<FString, FString> GROAuthUtil::ParseQuery(const FString& Query)
{
	TMap<FString, FString> Values;
	TArray<FString> Pairs;
	Query.ParseIntoArray(Pairs, TEXT("&"), true);
	for (const FString& Pair : Pairs)
	{
		FString Key = Pair;
		FString Value;
		Pair.Split(TEXT("="), &Key, &Value);
		Key.ReplaceInline(TEXT("+"), TEXT(" "));
		Value.ReplaceInline(TEXT("+"), TEXT(" "));
		Values.Add(FGenericPlatformHttp::UrlDecode(Key), FGenericPlatformHttp::UrlDecode(Value));
	}
	return Values;
}

FGRClaims GROAuthUtil::ClaimsFromJson(const TSharedPtr<FJsonObject>& Object)
{
	FGRClaims Claims;
	if (Object.IsValid())
	{
		Object->TryGetStringField(TEXT("sub"), Claims.Sub);
		Object->TryGetStringField(TEXT("name"), Claims.Name);
		Object->TryGetStringField(TEXT("given_name"), Claims.GivenName);
		Object->TryGetStringField(TEXT("family_name"), Claims.FamilyName);
		Object->TryGetStringField(TEXT("email"), Claims.Email);
	}
	return Claims;
}

TOptional<FGRClaims> GROAuthUtil::ReadClaims(const FString& Jwt)
{
	TArray<FString> Parts;
	Jwt.ParseIntoArray(Parts, TEXT("."), false);
	if (Parts.Num() < 2)
	{
		return {};
	}

	FString Payload = Parts[1];
	while (Payload.Len() % 4 != 0)
	{
		Payload += TEXT("=");
	}

	TArray<uint8> Bytes;
	if (!FBase64::Decode(Payload, Bytes, EBase64Mode::UrlSafe))
	{
		return {};
	}

	const FString Json = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num()));
	TSharedPtr<FJsonObject> Object;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Object) || !Object.IsValid())
	{
		return {};
	}
	return ClaimsFromJson(Object);
}

#endif // GR_EDITOR_SUPPORTED
