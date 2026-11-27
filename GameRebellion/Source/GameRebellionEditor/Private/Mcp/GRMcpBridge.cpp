#include "Mcp/GRMcpBridge.h"

#if GR_EDITOR_SUPPORTED

#include "Async/Async.h"
#include "Auth/GRAuthConfig.h"
#include "Auth/GROAuthUtil.h"
#include "Common/TcpSocketBuilder.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Mcp/GRMcpTools.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

#if PLATFORM_MAC || PLATFORM_LINUX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

DEFINE_LOG_CATEGORY_STATIC(LogGameRebellionMcp, Log, All);

namespace
{
	constexpr int32 MaxLineBytes = 1 << 20;
	constexpr double HelloTimeoutSeconds = 10.0;
	constexpr double IdleTimeoutSeconds = 60.0;
	// Under the relay's 30-second request timeout, so the agent hears why rather than a bare timeout.
	constexpr double GameThreadTimeoutSeconds = 25.0;

	/** What the listener and its connections share; connections keep it alive until they finish. */
	struct FBridgeState
	{
		FSocket* Listener = nullptr;
		FString Secret;
		FString HelloReply;
		FThreadSafeBool bRunning;

		~FBridgeState()
		{
			if (Listener)
			{
				Listener->Close();
				ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Listener);
			}
		}
	};

	using FStateRef = TSharedRef<FBridgeState, ESPMode::ThreadSafe>;

	TSharedPtr<FBridgeState, ESPMode::ThreadSafe> State;
	int32 Port = 0;
	FString LastError;

	/** One line at a time from a socket, refusing anything longer than MaxLineBytes. */
	class FLineReader
	{
	public:
		explicit FLineReader(FSocket* InSocket) : Socket(InSocket) {}

		bool ReadLine(FString& OutLine, double TimeoutSeconds, const FBridgeState& Bridge)
		{
			const double Until = FPlatformTime::Seconds() + TimeoutSeconds;
			while (true)
			{
				const int32 NewLine = Buffer.Find('\n');
				if (NewLine != INDEX_NONE)
				{
					int32 Length = NewLine;
					if (Length > 0 && Buffer[Length - 1] == '\r')
					{
						--Length;
					}
					OutLine = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Buffer.GetData()), Length));
					Buffer.RemoveAt(0, NewLine + 1);
					return true;
				}

				if (Buffer.Num() > MaxLineBytes || !Bridge.bRunning || FPlatformTime::Seconds() > Until)
				{
					return false;
				}

				if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromMilliseconds(250)))
				{
					continue;
				}

				uint8 Chunk[4096];
				int32 Read = 0;
				if (!Socket->Recv(Chunk, sizeof(Chunk), Read) || Read <= 0)
				{
					return false;
				}
				Buffer.Append(Chunk, Read);
			}
		}

	private:
		FSocket* Socket;
		TArray<uint8> Buffer;
	};

	bool SendLine(FSocket* Socket, const FString& Line)
	{
		const FTCHARToUTF8 Utf8(*(Line + TEXT("\n")));
		const uint8* Data = reinterpret_cast<const uint8*>(Utf8.Get());
		int32 Offset = 0;
		while (Offset < Utf8.Length())
		{
			int32 Sent = 0;
			if (!Socket->Send(Data + Offset, Utf8.Length() - Offset, Sent) || Sent <= 0)
			{
				return false;
			}
			Offset += Sent;
		}
		return true;
	}

	/** A web page can reach 127.0.0.1 too: anything that speaks HTTP is dropped before the handshake. */
	bool LooksLikeHttp(const FString& FirstLine)
	{
		for (const TCHAR* Verb : { TEXT("GET "), TEXT("POST "), TEXT("PUT "), TEXT("HEAD "), TEXT("OPTIONS "), TEXT("DELETE "), TEXT("PATCH "), TEXT("CONNECT ") })
		{
			if (FirstLine.StartsWith(Verb, ESearchCase::CaseSensitive))
			{
				return true;
			}
		}
		return FirstLine.Contains(TEXT(" HTTP/"));
	}

	bool FixedTimeEquals(const FString& A, const FString& B)
	{
		if (A.Len() != B.Len())
		{
			return false;
		}

		uint32 Difference = 0;
		for (int32 Index = 0; Index < A.Len(); ++Index)
		{
			Difference |= static_cast<uint32>(A[Index] ^ B[Index]);
		}
		return Difference == 0;
	}

	bool IsValidHello(const FString& Line, const FString& Secret)
	{
		TSharedPtr<FJsonObject> Hello;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Line), Hello) || !Hello.IsValid())
		{
			return false;
		}

		FString Type;
		FString Offered;
		int32 Protocol = 0;
		Hello->TryGetStringField(TEXT("type"), Type);
		Hello->TryGetStringField(TEXT("secret"), Offered);
		Hello->TryGetNumberField(TEXT("protocol"), Protocol);
		return Type == TEXT("hello") && Protocol == FGRMcpBridge::Protocol && FixedTimeEquals(Offered, Secret);
	}

	/** Runs one request on the game thread and waits for its reply, giving up when the bridge stops. */
	FString HandleOnGameThread(const FString& Line, const FBridgeState& Bridge)
	{
		TPromise<FString> Promise;
		TFuture<FString> Future = Promise.GetFuture();
		AsyncTask(ENamedThreads::GameThread, [Line, Promise = MoveTemp(Promise)]() mutable
		{
			Promise.SetValue(GRMcpTools::HandleRequest(Line));
		});

		const double Until = FPlatformTime::Seconds() + GameThreadTimeoutSeconds;
		while (!Future.WaitFor(FTimespan::FromMilliseconds(250)))
		{
			if (!Bridge.bRunning || FPlatformTime::Seconds() > Until)
			{
				return GRMcpTools::FailureReply(TEXT("The Unreal Editor is busy (still starting up, a modal dialog, or a long task) and didn't take the request within 25 s. Try again in a moment."));
			}
		}
		return Future.Get();
	}

	void ServeConnection(FStateRef Bridge, FSocket* Client)
	{
		FLineReader Reader(Client);
		FString Line;
		if (Reader.ReadLine(Line, HelloTimeoutSeconds, *Bridge) && !LooksLikeHttp(Line) && IsValidHello(Line, Bridge->Secret))
		{
			if (SendLine(Client, Bridge->HelloReply))
			{
				while (Bridge->bRunning && Reader.ReadLine(Line, IdleTimeoutSeconds, *Bridge))
				{
					if (!SendLine(Client, HandleOnGameThread(Line, *Bridge)))
					{
						break;
					}
				}
			}
		}

		Client->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Client);
	}

	void AcceptLoop(FStateRef Bridge)
	{
		while (Bridge->bRunning)
		{
			bool bPending = false;
			if (!Bridge->Listener->WaitForPendingConnection(bPending, FTimespan::FromMilliseconds(250)))
			{
				break;
			}

			if (!bPending)
			{
				continue;
			}

			if (FSocket* Client = Bridge->Listener->Accept(TEXT("GameRebellionMcpClient")))
			{
				Async(EAsyncExecution::Thread, [Bridge, Client]() { ServeConnection(Bridge, Client); });
			}
		}
	}

	FString NewSecret()
	{
		// 32 random bytes as hex: JSON writers never escape it, and it compares byte for byte.
		return GROAuthUtil::RandomHex(32);
	}

	/** Writes the file for the current user only (0600 on macOS and Linux), through a temp file and a rename. */
	bool WritePrivateFile(const FString& Path, const FString& Text, FString& OutError)
	{
		const FString Temp = Path + TEXT(".tmp");
#if PLATFORM_MAC || PLATFORM_LINUX
		const FTCHARToUTF8 Bytes(*Text);
		const int File = ::open(TCHAR_TO_UTF8(*Temp), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
		if (File < 0)
		{
			OutError = FString::Printf(TEXT("Couldn't write %s."), *Temp);
			return false;
		}
		const bool bWritten = ::write(File, Bytes.Get(), Bytes.Length()) == static_cast<ssize_t>(Bytes.Length());
		::fchmod(File, S_IRUSR | S_IWUSR); // In case the file was already there with wider permissions.
		::close(File);
		if (!bWritten)
		{
			OutError = FString::Printf(TEXT("Couldn't write %s."), *Temp);
			return false;
		}
#else
		// Windows: the project folder's own permissions apply (an owner-only ACL is still to do).
		if (!FFileHelper::SaveStringToFile(Text, *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("Couldn't write %s."), *Temp);
			return false;
		}
#endif
		if (!IFileManager::Get().Move(*Path, *Temp, true, true))
		{
			OutError = FString::Printf(TEXT("Couldn't write %s."), *Path);
			return false;
		}
		return true;
	}

	bool WriteBridgeFile(int32 InPort, const FString& Secret, FString& OutError)
	{
		const FString Folder = FGRMcpBridge::StateFolder();
		IFileManager::Get().MakeDirectory(*Folder, true);
#if PLATFORM_MAC || PLATFORM_LINUX
		::chmod(TCHAR_TO_UTF8(*Folder), S_IRWXU);
#endif

		TSharedRef<FJsonObject> Info = MakeShared<FJsonObject>();
		Info->SetNumberField(TEXT("protocol"), FGRMcpBridge::Protocol);
		Info->SetNumberField(TEXT("port"), InPort);
		Info->SetStringField(TEXT("secret"), Secret);
		Info->SetNumberField(TEXT("pid"), FPlatformProcess::GetCurrentProcessId());
		Info->SetStringField(TEXT("projectPath"), FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()).LeftChop(1));
		Info->SetStringField(TEXT("engine"), TEXT("unreal"));
		Info->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString(EVersionComponent::Patch));
		Info->SetStringField(TEXT("sdkVersion"), FGRAuthConfig::PluginVersion());

		FString Text;
		FJsonSerializer::Serialize(Info, TJsonWriterFactory<>::Create(&Text));
		return WritePrivateFile(FGRMcpBridge::BridgeFile(), Text, OutError);
	}
}

FString FGRMcpBridge::StateFolder()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("GameRebellion"));
}

FString FGRMcpBridge::BridgeFile()
{
	return StateFolder() / TEXT("bridge.json");
}

bool FGRMcpBridge::IsRunning()
{
	return State.IsValid() && State->bRunning;
}

int32 FGRMcpBridge::GetPort()
{
	return IsRunning() ? Port : 0;
}

FString FGRMcpBridge::GetLastError()
{
	return LastError;
}

void FGRMcpBridge::Start()
{
	if (IsRunning())
	{
		return;
	}

	FSocket* Listener = FTcpSocketBuilder(TEXT("GameRebellionMcpBridge"))
		.BoundToAddress(FIPv4Address(127, 0, 0, 1))
		.BoundToPort(0)
		.Listening(8)
		.Build();
	if (!Listener)
	{
		LastError = TEXT("Couldn't listen on 127.0.0.1.");
		UE_LOG(LogGameRebellionMcp, Warning, TEXT("%s"), *LastError);
		return;
	}

	FStateRef Bridge = MakeShared<FBridgeState, ESPMode::ThreadSafe>();
	Bridge->Listener = Listener;
	Bridge->Secret = NewSecret();
	Bridge->HelloReply = GRMcpTools::HelloReply();

	FString WriteError;
	if (!WriteBridgeFile(Listener->GetPortNo(), Bridge->Secret, WriteError))
	{
		LastError = WriteError;
		UE_LOG(LogGameRebellionMcp, Warning, TEXT("%s"), *LastError);
		return; // Bridge goes out of scope and closes the socket.
	}

	Port = Listener->GetPortNo();
	LastError.Empty();
	Bridge->bRunning = true;
	State = Bridge;
	Async(EAsyncExecution::Thread, [Bridge]() { AcceptLoop(Bridge); });
	UE_LOG(LogGameRebellionMcp, Log, TEXT("MCP bridge listening on 127.0.0.1:%d"), Port);
}

void FGRMcpBridge::Stop()
{
	if (State.IsValid())
	{
		State->bRunning = false;
		State.Reset(); // The accept loop and open connections finish within a quarter second.
	}

	IFileManager::Get().Delete(*BridgeFile(), false, true, true);
	Port = 0;
}

#endif // GR_EDITOR_SUPPORTED
