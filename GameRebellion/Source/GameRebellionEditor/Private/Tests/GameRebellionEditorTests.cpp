// Automation tests for the GameRebellion window's sign-in plumbing. Run them from the
// Session Frontend, or headless:
//   UnrealEditor-Cmd <project> -ExecCmds="Automation RunTests GameRebellion.Editor; Quit" -unattended -nullrhi
// The Network tests reach Development's auth server with made-up codes; nothing is signed in.

#include "CoreMinimal.h"

#if GR_EDITOR_SUPPORTED && WITH_DEV_AUTOMATION_TESTS

#include "Api/GRHttp.h"
#include "Async/Async.h"
#include "Auth/GRAuthConfig.h"
#include "Auth/GRCredentialStore.h"
#include "Auth/GRLoopbackListener.h"
#include "Auth/GROAuthUtil.h"
#include "Engine/GameInstance.h"
#include "GameRebellionSubsystem.h"
#include "GrEditorEventCapture.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Live/GRCallSite.h"
#include "UObject/Package.h"
#include "Mcp/GRProcess.h"
#include "Misc/Paths.h"
#include "Misc/AutomationTest.h"
#include "Misc/Base64.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "Window/GRWindowModel.h"
#include "Window/SGRGameTab.h"
#include "Window/SGRSdkWindow.h"

// A macro, not a constant: the flags are an enum class from UE 5.5 and a plain enum before.
#define GR_TEST_FLAGS (EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

namespace
{
	/** Sends one HTTP request to 127.0.0.1:Port and returns the raw answer. */
	FString SendLocalRequest(int32 Port, const FString& Request)
	{
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FSocket* Socket = Sockets->CreateSocket(NAME_Stream, TEXT("GameRebellionTestClient"), false);
		TSharedRef<FInternetAddr> Address = Sockets->CreateInternetAddr();
		Address->SetIp(FIPv4Address(127, 0, 0, 1).Value);
		Address->SetPort(Port);

		FString Answer;
		if (Socket->Connect(*Address))
		{
			const FTCHARToUTF8 Bytes(*Request);
			int32 Sent = 0;
			Socket->Send(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length(), Sent);

			TArray<uint8> Received;
			uint8 Buffer[1024];
			const double Until = FPlatformTime::Seconds() + 5.0;
			while (FPlatformTime::Seconds() < Until)
			{
				if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(200)))
				{
					continue;
				}
				int32 Read = 0;
				if (!Socket->Recv(Buffer, sizeof(Buffer), Read) || Read <= 0)
				{
					break;
				}
				Received.Append(Buffer, Read);
			}
			Answer = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Received.GetData()), Received.Num()));
		}

		Socket->Close();
		Sockets->DestroySocket(Socket);
		return Answer;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRPkceTest, "GameRebellion.Editor.Pkce", GR_TEST_FLAGS)
bool FGRPkceTest::RunTest(const FString& Parameters)
{
	// RFC 7636, appendix B.
	TestEqual(TEXT("S256 challenge of the RFC's verifier"),
		GROAuthUtil::Challenge(TEXT("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk")),
		FString(TEXT("E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM")));

	const FString Verifier = GROAuthUtil::NewVerifier();
	TestEqual(TEXT("A verifier is 43 characters"), Verifier.Len(), 43);
	TestFalse(TEXT("A verifier is base64url without padding"), Verifier.Contains(TEXT("=")) || Verifier.Contains(TEXT("+")) || Verifier.Contains(TEXT("/")));
	TestNotEqual(TEXT("Two verifiers differ"), Verifier, GROAuthUtil::NewVerifier());
	TestNotEqual(TEXT("Two states differ"), GROAuthUtil::NewState(), GROAuthUtil::NewState());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRQueryTest, "GameRebellion.Editor.Query", GR_TEST_FLAGS)
bool FGRQueryTest::RunTest(const FString& Parameters)
{
	const TMap<FString, FString> Query = GROAuthUtil::ParseQuery(TEXT("code=a%2Bb&state=x+y&iss=https%3A%2F%2Fdev-auth.gamerebellion.com&empty="));
	TestEqual(TEXT("Percent-decoded"), Query.FindRef(TEXT("code")), FString(TEXT("a+b")));
	TestEqual(TEXT("Plus is a space"), Query.FindRef(TEXT("state")), FString(TEXT("x y")));
	TestEqual(TEXT("A URL value"), Query.FindRef(TEXT("iss")), FString(TEXT("https://dev-auth.gamerebellion.com")));
	TestTrue(TEXT("An empty value is kept"), Query.Contains(TEXT("empty")));

	const FString Form = GROAuthUtil::FormEncode({ { TEXT("redirect_uri"), TEXT("http://127.0.0.1:5000/callback") }, { TEXT("scope"), TEXT("openid studios:read") } });
	const TMap<FString, FString> RoundTrip = GROAuthUtil::ParseQuery(Form);
	TestEqual(TEXT("Form encoding round-trips a URL"), RoundTrip.FindRef(TEXT("redirect_uri")), FString(TEXT("http://127.0.0.1:5000/callback")));
	TestEqual(TEXT("Form encoding round-trips a space"), RoundTrip.FindRef(TEXT("scope")), FString(TEXT("openid studios:read")));

	TestEqual(TEXT("Host of a URL"), GRHttp::Host(TEXT("https://dev-auth.gamerebellion.com/oauth/token/?x=1")), FString(TEXT("dev-auth.gamerebellion.com")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRJwtTest, "GameRebellion.Editor.Jwt", GR_TEST_FLAGS)
bool FGRJwtTest::RunTest(const FString& Parameters)
{
	const FString Payload = FBase64::Encode(FString(TEXT("{\"sub\":\"42\",\"email\":\"dev@studio.test\",\"given_name\":\"Dev\",\"family_name\":\"Eloper\"}")), EBase64Mode::UrlSafe);
	const TOptional<FGRClaims> Claims = GROAuthUtil::ReadClaims(TEXT("eyJhbGciOiJSUzI1NiJ9.") + Payload.Replace(TEXT("="), TEXT("")) + TEXT(".signature"));
	if (TestTrue(TEXT("Claims read"), Claims.IsSet()))
	{
		TestEqual(TEXT("email"), Claims->Email, FString(TEXT("dev@studio.test")));
		TestEqual(TEXT("given_name"), Claims->GivenName, FString(TEXT("Dev")));
	}
	TestFalse(TEXT("Not a JWT"), GROAuthUtil::ReadClaims(TEXT("nonsense")).IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRCredentialStoreTest, "GameRebellion.Editor.CredentialStore", GR_TEST_FLAGS)
bool FGRCredentialStoreTest::RunTest(const FString& Parameters)
{
	const FString Account = TEXT("AutomationTest.refresh_token");
	const FString Secret = TEXT("not-a-real-token-✓");
	FString Error;
	FString Read;

	TestTrue(TEXT("Write"), GRCredentialStore::Write(Account, Secret, Error));
	TestTrue(TEXT("Read"), GRCredentialStore::Read(Account, Read, Error));
	TestEqual(TEXT("Round trip, non-ASCII included"), Read, Secret);

	TestTrue(TEXT("Overwrite"), GRCredentialStore::Write(Account, TEXT("rotated"), Error));
	GRCredentialStore::Read(Account, Read, Error);
	TestEqual(TEXT("The rotated value replaces the old one"), Read, FString(TEXT("rotated")));

	TestTrue(TEXT("Delete"), GRCredentialStore::Delete(Account, Error));
	TestTrue(TEXT("Read after delete"), GRCredentialStore::Read(Account, Read, Error));
	TestTrue(TEXT("Gone"), Read.IsEmpty());
	TestTrue(TEXT("Deleting a missing item is fine"), GRCredentialStore::Delete(Account, Error));
	TestTrue(TEXT("No error left over"), Error.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRLoopbackListenerTest, "GameRebellion.Editor.LoopbackListener", GR_TEST_FLAGS)
bool FGRLoopbackListenerTest::RunTest(const FString& Parameters)
{
	FString Error;
	TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> Listener = FGRLoopbackListener::Start(Error);
	if (!TestTrue(TEXT("Listening"), Listener.IsValid()))
	{
		return false;
	}

	FString Uri = Listener->RedirectUri();
	TestTrue(TEXT("Loopback IP, not localhost"), Uri.StartsWith(TEXT("http://127.0.0.1:")) && Uri.EndsWith(TEXT("/callback")));
	FString PortText = Uri.RightChop(17);
	PortText.LeftChopInline(9);
	const int32 Port = FCString::Atoi(*PortText);

	struct FState
	{
		bool bDone = false;
		EGRCallbackResult Result = EGRCallbackResult::Failed;
		TMap<FString, FString> Query;
		FString Favicon;
		FString Callback;
	};
	TSharedRef<FState, ESPMode::ThreadSafe> State = MakeShared<FState, ESPMode::ThreadSafe>();

	Listener->WaitForCallback(FTimespan::FromSeconds(20.0), [State](EGRCallbackResult Result, const TMap<FString, FString>& Query)
	{
		State->Result = Result;
		State->Query = Query;
		State->bDone = true;
	});

	// Requests from another thread, as the browser would send them.
	Async(EAsyncExecution::Thread, [State, Port]()
	{
		State->Favicon = SendLocalRequest(Port, TEXT("GET /favicon.ico HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
		State->Callback = SendLocalRequest(Port, TEXT("GET /callback?code=abc&state=s1&iss=https%3A%2F%2Fdev-auth.gamerebellion.com HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
	});

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Listener]()
	{
		if (!State->bDone || State->Callback.IsEmpty())
		{
			return false;
		}

		TestTrue(TEXT("Other paths get a 404"), State->Favicon.StartsWith(TEXT("HTTP/1.1 404")));
		TestTrue(TEXT("The callback gets the signed-in page"), State->Callback.StartsWith(TEXT("HTTP/1.1 200")) && State->Callback.Contains(TEXT("you're signed in")));
		TestTrue(TEXT("Received"), State->Result == EGRCallbackResult::Received);
		TestEqual(TEXT("code"), State->Query.FindRef(TEXT("code")), FString(TEXT("abc")));
		TestEqual(TEXT("iss"), State->Query.FindRef(TEXT("iss")), FString(TEXT("https://dev-auth.gamerebellion.com")));
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRLoopbackCancelTest, "GameRebellion.Editor.LoopbackCancel", GR_TEST_FLAGS)
bool FGRLoopbackCancelTest::RunTest(const FString& Parameters)
{
	FString Error;
	TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> Listener = FGRLoopbackListener::Start(Error);
	if (!TestTrue(TEXT("Listening"), Listener.IsValid()))
	{
		return false;
	}

	TSharedRef<TOptional<EGRCallbackResult>, ESPMode::ThreadSafe> Outcome = MakeShared<TOptional<EGRCallbackResult>, ESPMode::ThreadSafe>();
	Listener->WaitForCallback(FTimespan::FromSeconds(20.0), [Outcome](EGRCallbackResult Result, const TMap<FString, FString>&) { *Outcome = Result; });
	Listener->Cancel();

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Outcome]()
	{
		if (!Outcome->IsSet())
		{
			return false;
		}
		TestTrue(TEXT("Cancel ends the wait"), Outcome->GetValue() == EGRCallbackResult::Cancelled);
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRWindowConstructTest, "GameRebellion.Editor.Window", GR_TEST_FLAGS)
bool FGRWindowConstructTest::RunTest(const FString& Parameters)
{
	// What Window > GameRebellion builds: the sign-in view, the header and tabs, and the Game tab with its rows.
	TSharedRef<SGRSdkWindow> Window = SNew(SGRSdkWindow);
	TestTrue(TEXT("The window has content"), Window->GetChildren()->Num() > 0);

	TSharedRef<FGRWindowModel> Model = MakeShared<FGRWindowModel>();
	Model->Initialize();
	TestTrue(TEXT("The checklist has its rows"), Model->GetChecks().Num() >= 5);
	TSharedRef<SGRGameTab> GameTab = SNew(SGRGameTab, Model);
	TestTrue(TEXT("The Game tab has content"), GameTab->GetChildren()->Num() > 0);
	return true;
}

#if PLATFORM_MAC || PLATFORM_LINUX
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRProcessTest, "GameRebellion.Editor.Process", GR_TEST_FLAGS)
bool FGRProcessTest::RunTest(const FString& Parameters)
{
	// Hostile values, as a project folder could be named: none of them may run.
	const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("GameRebellionProcessTest $(touch canary)"));
	const FString Canary = Folder / TEXT("canary");
	IFileManager::Get().MakeDirectory(*Folder, true);
	IFileManager::Get().Delete(*Canary, false, true, true);

	const TArray<FString> Hostile = { TEXT("a b"), TEXT("$(touch canary)"), TEXT("`touch canary`"), TEXT("semi; touch canary"), TEXT("it's"), TEXT("q\"q"), TEXT("$HOME") };
	TArray<FString> Arguments = { TEXT("%s|") };
	Arguments.Append(Hostile);
	const FGRProcessResult Result = GRProcess::Run(TEXT("printf"), Arguments, Folder, 20.0);

	TestEqual(TEXT("printf ran"), Result.ExitCode, 0);
	TestEqual(TEXT("Every value arrives as itself"), Result.Output, FString::Join(Hostile, TEXT("|")) + TEXT("|"));
	TestFalse(TEXT("Nothing ran: no canary in the working folder"), FPaths::FileExists(Canary));

	const FGRProcessResult Pwd = GRProcess::Run(TEXT("pwd"), {}, Folder, 20.0);
	TestEqual(TEXT("The hostile folder is the working directory"), FPaths::ConvertRelativePathToFull(Pwd.Output.TrimStartAndEnd()).Replace(TEXT("/private/"), TEXT("/")), Folder.Replace(TEXT("/private/"), TEXT("/")));

	TestEqual(TEXT("Shown commands are single-quoted"), GRProcess::Display(TEXT("claude"), { TEXT("mcp"), TEXT("--project"), TEXT("/a b/it's") }),
		FString(TEXT("claude mcp --project '/a b/it'\\''s'")));

	IFileManager::Get().DeleteDirectory(*Folder, false, true);
	return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRCaptureTest, "GameRebellion.Editor.Capture", GR_TEST_FLAGS)
bool FGRCaptureTest::RunTest(const FString& Parameters)
{
	// A subsystem that was never initialized: the call is recorded as dropped, with its fields and caller.
	FGrEditorEventCapture::Clear();
	UGameInstance* GameInstance = NewObject<UGameInstance>(GetTransientPackage());
	UGameRebellionSubsystem* Subsystem = NewObject<UGameRebellionSubsystem>(GameInstance);
	const int32 CallLine = __LINE__ + 1;
	Subsystem->TrackProgression(TEXT("Progression"), TEXT("Complete"), TEXT("level-3"));

	const TArray<FGrCapturedEvent> Events = FGrEditorEventCapture::Snapshot();
	if (!TestEqual(TEXT("One event recorded"), Events.Num(), 1))
	{
		return false;
	}

	const FGrCapturedEvent& Event = Events[0];
	TestEqual(TEXT("Name"), Event.Name, FString(TEXT("Progression")));
	TestTrue(TEXT("Fields as passed, empty ones left out"),
		Event.Fields.Num() == 3 && Event.Fields[1].Key == TEXT("Status") && Event.Fields[1].Value == TEXT("Complete") && Event.Fields[2].Value == TEXT("level-3"));
	TestFalse(TEXT("Marked dropped: the SDK isn't initialized"), Event.Problem.IsEmpty());
	TestTrue(TEXT("A call stack was captured"), Event.Stack.Num() > 3);
	TestFalse(TEXT("Not from a Blueprint"), Event.Blueprint.IsSet());

	const FGRResolvedStack Stack = GRCallSite::ResolveStack(Event.Stack);
	AddInfo(FString::Printf(TEXT("Site: %s; frames: %s"), Stack.Site.IsSet() ? *Stack.Site->Display() : TEXT("none"), *FString::Join(Stack.Frames, TEXT(" | "))));
	if (TestTrue(TEXT("The caller is found in the project's code"), Stack.Site.IsSet()))
	{
		TestTrue(TEXT("The caller is this file"), Stack.Site->File.EndsWith(TEXT("GameRebellionEditorTests.cpp")));
		TestTrue(TEXT("At the calling line"), FMath::Abs(Stack.Site->Line - CallLine) <= 1);
	}

	// The SDK's own events are recorded too, marked as such.
	FGrEditorEventCapture::Clear();
	Subsystem->ShutdownSDK(TEXT("automation_test"));
	const TArray<FGrCapturedEvent> SdkEvents = FGrEditorEventCapture::Snapshot();
	if (TestEqual(TEXT("session_stop recorded"), SdkEvents.Num(), 1))
	{
		TestEqual(TEXT("Its name"), SdkEvents[0].Name, FString(TEXT("session_stop")));
		TestTrue(TEXT("Marked as the SDK's own"), SdkEvents[0].bFromSdk);
		TestTrue(TEXT("With the reason"), SdkEvents[0].Fields.Num() == 1 && SdkEvents[0].Fields[0].Value == TEXT("automation_test"));
	}

	FGrEditorEventCapture::Clear();
	TestEqual(TEXT("Clear empties the list"), FGrEditorEventCapture::Snapshot().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGRNetworkDiscoveryTest, "GameRebellion.Editor.Network.Development", GR_TEST_FLAGS)
bool FGRNetworkDiscoveryTest::RunTest(const FString& Parameters)
{
	struct FState
	{
		bool bDiscovered = false;
		bool bTokenAnswered = false;
		bool bUserInfoAnswered = false;
		FString Issuer;
		FString TokenEndpoint;
		FString UserInfoEndpoint;
		FGRHttpResult Token;
		FGRHttpResult UserInfo;
	};
	TSharedRef<FState> State = MakeShared<FState>();

	const FString BaseUrl = FGRAuthConfig::AuthBaseUrl(EGrEnvironment::Development);
	GRHttp::Get(BaseUrl + TEXT("/.well-known/openid-configuration"), FString(), [State](const FGRHttpResult& Result)
	{
		const TSharedPtr<FJsonObject> Json = GRHttp::ParseObject(Result.Body);
		State->Issuer = GRHttp::Text(Json, { TEXT("issuer") });
		State->TokenEndpoint = GRHttp::Text(Json, { TEXT("token_endpoint") });
		State->UserInfoEndpoint = GRHttp::Text(Json, { TEXT("userinfo_endpoint") });
		State->bDiscovered = true;
		if (State->TokenEndpoint.IsEmpty())
		{
			return;
		}

		// A made-up code: the server must answer with an OAuth error, not a Cloudflare block.
		GRHttp::PostForm(State->TokenEndpoint, {
			{ TEXT("grant_type"), TEXT("authorization_code") },
			{ TEXT("client_id"), FGRAuthConfig::ClientId },
			{ TEXT("code"), TEXT("made-up-code") },
			{ TEXT("redirect_uri"), TEXT("http://127.0.0.1:5000/callback") },
			{ TEXT("code_verifier"), GROAuthUtil::NewVerifier() },
			{ TEXT("resource"), FGRAuthConfig::ApiResource },
		},
		[State](const FGRHttpResult& Token)
		{
			State->Token = Token;
			State->bTokenAnswered = true;
		});

		GRHttp::Get(State->UserInfoEndpoint, TEXT("made-up-token"), [State](const FGRHttpResult& UserInfo)
		{
			State->UserInfo = UserInfo;
			State->bUserInfoAnswered = true;
		});
	});

	const double Deadline = FPlatformTime::Seconds() + 60.0;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Deadline]()
	{
		const bool bAllAnswered = State->bDiscovered && (State->TokenEndpoint.IsEmpty() || (State->bTokenAnswered && State->bUserInfoAnswered));
		if (!bAllAnswered && FPlatformTime::Seconds() < Deadline)
		{
			return false;
		}

		TestTrue(TEXT("Discovery answered"), State->bDiscovered);
		TestFalse(TEXT("Discovery names an issuer"), State->Issuer.IsEmpty());
		TestFalse(TEXT("Discovery names a token endpoint"), State->TokenEndpoint.IsEmpty());

		const FString Error = GRHttp::Text(GRHttp::ParseObject(State->Token.Body), { TEXT("error") });
		AddInfo(FString::Printf(TEXT("Token endpoint: %d, error=%s"), State->Token.Status, *Error));
		TestTrue(TEXT("The token endpoint rejects a made-up code with an OAuth error (no Cloudflare block)"), State->Token.Status == 400 && !Error.IsEmpty());
		TestFalse(TEXT("Not Cloudflare error 1010"), State->Token.Body.Contains(TEXT("1010")));

		AddInfo(FString::Printf(TEXT("userinfo with a made-up token: %d"), State->UserInfo.Status));
		TestTrue(TEXT("userinfo refuses a made-up token"), State->UserInfo.Status == 401 || State->UserInfo.Status == 403);
		return true;
	}));
	return true;
}

#undef GR_TEST_FLAGS

#endif // GR_EDITOR_SUPPORTED && WITH_DEV_AUTOMATION_TESTS
