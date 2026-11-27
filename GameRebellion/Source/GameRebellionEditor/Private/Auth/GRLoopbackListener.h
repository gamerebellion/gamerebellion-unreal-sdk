#pragma once

#include "CoreMinimal.h"

class FSocket;

enum class EGRCallbackResult : uint8
{
	Received,
	Cancelled,
	TimedOut,
	Failed,
};

/**
 * Receives the browser's redirect back from the authorize page (RFC 8252 loopback
 * redirect): a one-request HTTP server on 127.0.0.1, on a port the OS picks. Requests
 * other than GET /callback, such as a favicon, get a 404 and the wait goes on.
 */
class FGRLoopbackListener : public TSharedFromThis<FGRLoopbackListener, ESPMode::ThreadSafe>
{
public:
	static TSharedPtr<FGRLoopbackListener, ESPMode::ThreadSafe> Start(FString& OutError);
	~FGRLoopbackListener();

	FString RedirectUri() const;

	/** Waits on a worker thread; Done runs on the game thread with the callback's query parameters. Call once. */
	void WaitForCallback(FTimespan Timeout, TFunction<void(EGRCallbackResult, const TMap<FString, FString>&)> Done);

	/** Ends the wait early; Done then reports Cancelled. */
	void Cancel();

private:
	FGRLoopbackListener(FSocket* InSocket, int32 InPort);

	/** Reads one request; true when it was the callback, with its parameters in OutQuery. */
	static bool HandleClient(FSocket* Client, TMap<FString, FString>& OutQuery);
	static void Respond(FSocket* Client, const TCHAR* Status, const FString& Html);

	FSocket* Socket = nullptr;
	int32 Port = 0;
	FThreadSafeBool bCancelled;
};
