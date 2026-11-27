#pragma once

#include "CoreMinimal.h"

/**
 * The editor side of the local Unreal MCP (UE_EDITOR_MCP_PLAN.md, Phase 2): a small
 * JSON-lines server on 127.0.0.1 that the gr-editor-mcp relay talks to, with the same
 * wire format as the Unity bridge (protocol 1).
 *
 *   relay  -> {"type":"hello","secret":"…","protocol":1}
 *   bridge <- {"id":0,"ok":true,"done":true,"text":"<engine version>"}
 *   relay  -> {"id":1,"method":"tools/call","params":{"name":"unreal_status","jobId":""}}
 *   bridge <- {"id":1,"ok":true,"done":true,"text":"…","isError":false,"jobId":"","error":""}
 *
 * Found through Saved/GameRebellion/bridge.json, which holds a per-launch secret and is
 * readable by the current user only. Socket I/O runs on worker threads; every request
 * is handled on the game thread. Nothing here holds or returns a GameRebellion token.
 */
class FGRMcpBridge
{
public:
	static constexpr int32 Protocol = 1;

	/** Starts listening and writes bridge.json. Game thread. */
	static void Start();

	/** Stops listening and deletes bridge.json. Game thread. */
	static void Stop();

	static bool IsRunning();
	static int32 GetPort();

	/** Why the bridge isn't running; empty when it is. */
	static FString GetLastError();

	/** Saved/GameRebellion: the bridge's files, per project, never committed. */
	static FString StateFolder();
	static FString BridgeFile();
};
