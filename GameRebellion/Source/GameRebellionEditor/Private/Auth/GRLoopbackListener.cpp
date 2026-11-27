#include "Auth/GRLoopbackListener.h"

#if GR_EDITOR_SUPPORTED

#include "Async/Async.h"
#include "Auth/GROAuthUtil.h"
#include "Common/TcpSocketBuilder.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace
{
	constexpr int32 MaxRequestBytes = 16 * 1024;

	const TCHAR* PageStyle =
		TEXT("<style>body{font-family:-apple-system,Segoe UI,sans-serif;background:#1e1e1e;color:#e8e8e8;display:flex;")
		TEXT("align-items:center;justify-content:center;height:100vh;margin:0}main{text-align:center}")
		TEXT("h1{font-size:20px;margin:0 0 8px}p{color:#b0b0b0;margin:0}b{color:#DF07B9}</style>");

	FString SignedInPage()
	{
		return FString(TEXT("<!doctype html><html><head><meta charset=\"utf-8\"><title>GameRebellion</title>")) + PageStyle +
			TEXT("</head><body><main><h1><b>GameRebellion</b>: you're signed in</h1><p>You can close this tab and go back to Unreal.</p></main></body></html>");
	}

	FString FailedPage()
	{
		return FString(TEXT("<!doctype html><html><head><meta charset=\"utf-8\"><title>GameRebellion</title>")) + PageStyle +
			TEXT("</head><body><main><h1>Sign-in didn't complete</h1><p>Go back to Unreal to see why, and try again.</p></main></body></html>");
	}

	void DestroySocket(FSocket* Socket)
	{
		if (Socket)
		{
			Socket->Close();
			ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		}
	}
}

FGRLoopbackListener::FGRLoopbackListener(FSocket* InSocket, int32 InPort)
	: Socket(InSocket)
	, Port(InPort)
{
}

FGRLoopbackListener::~FGRLoopbackListener()
{
	DestroySocket(Socket);
}

TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> FGRLoopbackListener::Start(FString& OutError)
{
	// 127.0.0.1 and never localhost, on any free port: the authorization server accepts any port with /callback.
	FSocket* Socket = FTcpSocketBuilder(TEXT("GameRebellionSignIn"))
		.BoundToAddress(FIPv4Address(127, 0, 0, 1))
		.BoundToPort(0)
		.Listening(4)
		.Build();
	if (!Socket)
	{
		OutError = TEXT("Couldn't open a local port for the sign-in answer.");
		return nullptr;
	}

	return MakeShareable(new FGRLoopbackListener(Socket, Socket->GetPortNo()));
}

FString FGRLoopbackListener::RedirectUri() const
{
	return FString::Printf(TEXT("http://127.0.0.1:%d/callback"), Port);
}

void FGRLoopbackListener::Cancel()
{
	bCancelled = true;
}

void FGRLoopbackListener::WaitForCallback(FTimespan Timeout, TFunction<void(EGRCallbackResult, const TMap<FString, FString>&)> Done)
{
	TSharedRef<FGRLoopbackListener, ESPMode::ThreadSafe> Self = AsShared();
	Async(EAsyncExecution::Thread, [Self, Timeout, Done = MoveTemp(Done)]() mutable
	{
		const double Deadline = FPlatformTime::Seconds() + Timeout.GetTotalSeconds();
		EGRCallbackResult Result = EGRCallbackResult::TimedOut;
		TMap<FString, FString> Query;

		while (true)
		{
			if (Self->bCancelled)
			{
				Result = EGRCallbackResult::Cancelled;
				break;
			}

			if (FPlatformTime::Seconds() > Deadline)
			{
				Result = EGRCallbackResult::TimedOut;
				break;
			}

			bool bPending = false;
			if (!Self->Socket->WaitForPendingConnection(bPending, FTimespan::FromMilliseconds(250)))
			{
				Result = EGRCallbackResult::Failed;
				break;
			}

			if (!bPending)
			{
				continue;
			}

			FSocket* Client = Self->Socket->Accept(TEXT("GameRebellionSignInClient"));
			if (!Client)
			{
				continue;
			}

			const bool bCallback = HandleClient(Client, Query);
			DestroySocket(Client);
			if (bCallback)
			{
				Result = EGRCallbackResult::Received;
				break;
			}
		}

		AsyncTask(ENamedThreads::GameThread, [Done = MoveTemp(Done), Result, Query = MoveTemp(Query)]()
		{
			Done(Result, Query);
		});
	});
}

bool FGRLoopbackListener::HandleClient(FSocket* Client, TMap<FString, FString>& OutQuery)
{
	// The whole request head, then the target of "GET /callback?… HTTP/1.1".
	TArray<uint8> Head;
	uint8 Buffer[2048];
	const double Until = FPlatformTime::Seconds() + 5.0;
	auto HeadComplete = [&Head]()
	{
		for (int32 Index = 3; Index < Head.Num(); ++Index)
		{
			if (Head[Index - 3] == '\r' && Head[Index - 2] == '\n' && Head[Index - 1] == '\r' && Head[Index] == '\n')
			{
				return true;
			}
		}
		return false;
	};

	while (Head.Num() < MaxRequestBytes && !HeadComplete() && FPlatformTime::Seconds() < Until)
	{
		if (!Client->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(250)))
		{
			continue;
		}

		int32 Read = 0;
		if (!Client->Recv(Buffer, sizeof(Buffer), Read) || Read <= 0)
		{
			break;
		}
		Head.Append(Buffer, Read);
	}

	const FString Text = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Head.GetData()), Head.Num()));
	FString RequestLine;
	if (!Text.Split(TEXT("\r\n"), &RequestLine, nullptr))
	{
		RequestLine = Text;
	}

	TArray<FString> Parts;
	RequestLine.ParseIntoArray(Parts, TEXT(" "), true);
	const FString Target = Parts.Num() >= 2 && Parts[0] == TEXT("GET") ? Parts[1] : FString();

	FString Path = Target;
	FString QueryString;
	Target.Split(TEXT("?"), &Path, &QueryString);
	if (Path != TEXT("/callback") && Path != TEXT("/callback/"))
	{
		Respond(Client, TEXT("404 Not Found"), TEXT("Not found."));
		return false;
	}

	OutQuery = GROAuthUtil::ParseQuery(QueryString);
	Respond(Client, TEXT("200 OK"), OutQuery.Contains(TEXT("code")) ? SignedInPage() : FailedPage());
	return true;
}

void FGRLoopbackListener::Respond(FSocket* Client, const TCHAR* Status, const FString& Html)
{
	const FTCHARToUTF8 Body(*Html);
	const FString HeadText = FString::Printf(
		TEXT("HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"),
		Status, Body.Length());
	const FTCHARToUTF8 HeadBytes(*HeadText);

	TArray<uint8> Bytes;
	Bytes.Append(reinterpret_cast<const uint8*>(HeadBytes.Get()), HeadBytes.Length());
	Bytes.Append(reinterpret_cast<const uint8*>(Body.Get()), Body.Length());

	int32 Offset = 0;
	while (Offset < Bytes.Num())
	{
		int32 Sent = 0;
		if (!Client->Send(Bytes.GetData() + Offset, Bytes.Num() - Offset, Sent) || Sent <= 0)
		{
			return; // The browser went away; the query is all that matters.
		}
		Offset += Sent;
	}
}

#endif // GR_EDITOR_SUPPORTED
