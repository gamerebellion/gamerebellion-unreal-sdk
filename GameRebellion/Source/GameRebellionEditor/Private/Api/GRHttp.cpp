#include "Api/GRHttp.h"

#if GR_EDITOR_SUPPORTED

#include "Auth/GRAuthConfig.h"
#include "Auth/GROAuthUtil.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	constexpr float TimeoutSeconds = 30.0f;

	void Send(const TSharedRef<IHttpRequest, ESPMode::ThreadSafe>& Request, FGRHttpDone Done)
	{
		const FString Host = GRHttp::Host(Request->GetURL());
		Request->SetHeader(TEXT("User-Agent"), FGRAuthConfig::UserAgent());
		Request->SetHeader(TEXT("Accept"), TEXT("application/json"));
		Request->SetTimeout(TimeoutSeconds);
		Request->OnProcessRequestComplete().BindLambda(
			[Done, Host](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
			{
				FGRHttpResult Result;
				Result.Host = Host;
				Result.bConnected = bConnected && Response.IsValid();
				if (Result.bConnected)
				{
					Result.Status = Response->GetResponseCode();
					Result.Body = Response->GetContentAsString();
					Result.WwwAuthenticate = Response->GetHeader(TEXT("WWW-Authenticate"));
				}
				Done(Result);
			});

		if (!Request->ProcessRequest())
		{
			FGRHttpResult Result;
			Result.Host = Host;
			Done(Result);
		}
	}
}

FString FGRHttpResult::Describe() const
{
	if (!bConnected)
	{
		return FString::Printf(TEXT("Couldn't reach %s. Check your connection and try again."), *Host);
	}

	const FString Hint = Body.Contains(TEXT("1010"))
		? TEXT(" Cloudflare refused this client (error 1010): tell the GameRebellion backend team.")
		: FString();
	return FString::Printf(TEXT("%s answered %d.%s"), *Host, Status, *Hint);
}

void GRHttp::Get(const FString& Url, const FString& BearerToken, FGRHttpDone Done)
{
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("GET"));
	if (!BearerToken.IsEmpty())
	{
		Request->SetHeader(TEXT("Authorization"), TEXT("Bearer ") + BearerToken);
	}
	Send(Request, MoveTemp(Done));
}

void GRHttp::PostForm(const FString& Url, const TArray<TPair<FString, FString>>& Fields, FGRHttpDone Done)
{
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Url);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/x-www-form-urlencoded"));
	Request->SetContentAsString(GROAuthUtil::FormEncode(Fields));
	Send(Request, MoveTemp(Done));
}

FString GRHttp::Host(const FString& Url)
{
	FString Rest = Url;
	int32 Scheme = Rest.Find(TEXT("://"));
	if (Scheme != INDEX_NONE)
	{
		Rest.RightChopInline(Scheme + 3);
	}

	int32 End = INDEX_NONE;
	for (const TCHAR Separator : { TEXT('/'), TEXT('?'), TEXT('#') })
	{
		int32 Index;
		if (Rest.FindChar(Separator, Index) && (End == INDEX_NONE || Index < End))
		{
			End = Index;
		}
	}
	return End == INDEX_NONE ? Rest : Rest.Left(End);
}

TSharedPtr<FJsonValue> GRHttp::Parse(const FString& Body)
{
	TSharedPtr<FJsonValue> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Root))
	{
		return nullptr;
	}
	return Root;
}

TSharedPtr<FJsonObject> GRHttp::ParseObject(const FString& Body)
{
	const TSharedPtr<FJsonValue> Root = Parse(Body);
	return Root.IsValid() && Root->Type == EJson::Object ? Root->AsObject() : nullptr;
}

FString GRHttp::Text(const TSharedPtr<FJsonObject>& Object, std::initializer_list<const TCHAR*> Names)
{
	if (!Object.IsValid())
	{
		return FString();
	}

	for (const TCHAR* Name : Names)
	{
		const TSharedPtr<FJsonValue> Value = Object->TryGetField(Name);
		if (!Value.IsValid())
		{
			continue;
		}

		if (Value->Type == EJson::String && !Value->AsString().IsEmpty())
		{
			return Value->AsString();
		}

		if (Value->Type == EJson::Number)
		{
			// Ids are often numbers: print whole numbers without a decimal point.
			const double Number = Value->AsNumber();
			return FMath::IsNearlyEqual(Number, FMath::RoundToDouble(Number))
				? FString::Printf(TEXT("%lld"), static_cast<int64>(Number))
				: FString::SanitizeFloat(Number);
		}
	}
	return FString();
}

bool GRHttp::Bool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Name)
{
	if (!Object.IsValid())
	{
		return false;
	}

	const TSharedPtr<FJsonValue> Value = Object->TryGetField(Name);
	if (!Value.IsValid())
	{
		return false;
	}

	switch (Value->Type)
	{
	case EJson::Boolean: return Value->AsBool();
	case EJson::String: return Value->AsString().Equals(TEXT("true"), ESearchCase::IgnoreCase);
	case EJson::Number: return Value->AsNumber() != 0.0;
	default: return false;
	}
}

TSharedPtr<FJsonObject> GRHttp::Object(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Name)
{
	if (!Parent.IsValid())
	{
		return nullptr;
	}

	const TSharedPtr<FJsonValue> Value = Parent->TryGetField(Name);
	return Value.IsValid() && Value->Type == EJson::Object ? Value->AsObject() : nullptr;
}

const TArray<TSharedPtr<FJsonValue>>* GRHttp::Array(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Name)
{
	if (!Parent.IsValid())
	{
		return nullptr;
	}

	const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
	return Parent->TryGetArrayField(Name, Values) ? Values : nullptr;
}

#endif // GR_EDITOR_SUPPORTED
