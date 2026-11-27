#pragma once

#include "CoreMinimal.h"
#include "GameRebellionSettings.h"

/** Whether a coding agent can work on this project, as the agent itself reports it. */
enum class EGRAgentState : uint8
{
	Checking,

	/** Both servers registered for this project, and signed in to gr-mcp. */
	Ready,

	/** Registered, but the agent still has to sign in to gr-mcp. */
	NeedsSignIn,

	/** A server is missing or points elsewhere; Connect fixes it. */
	NotSetUp,

	/** Registered, but a server doesn't answer the agent. */
	Problem,
};

struct FGRAgentStatus
{
	EGRAgentState State = EGRAgentState::Checking;

	/** One or two sentences for the developer: what's wrong and what to do. */
	FString Detail;
};

/**
 * The two MCP servers an agent needs: hosted gr-mcp for the signed-in environment, and
 * the local relay that reaches this project's editor. Plain strings, so a worker thread
 * can use a copy. Make one on the game thread.
 */
struct FGRMcpEndpoints
{
	FString HostedName;
	FString HostedUrl;
	FString LocalName;
	FString RelayPath;
	FString ProjectPath;

	static FGRMcpEndpoints For(EGrEnvironment Environment);

	TArray<FString> ClaudeHostedAddArguments() const;
	TArray<FString> ClaudeLocalAddArguments() const;

	/** Both claude commands as a developer would type them, quoted so they're safe to paste. */
	FString ClaudeCommands() const;

	/** An mcpServers block with both servers, for any agent that reads one (Cursor, Gemini CLI, a .mcp.json…). */
	FString GenericConfig() const;

	/** The same two servers for Codex's ~/.codex/config.toml. */
	FString CodexConfig() const;
};

/**
 * Registers both servers with Claude Code through its CLI: gr-mcp at user scope (Claude
 * Code signs in to it itself, through /mcp) and the Unreal MCP at local scope for the
 * repository the project lives in, or the project folder when there's no git repository
 * (a Perforce workspace). Nothing is written into files the developer commits.
 *
 * The CLI is the one on the login shell's PATH, or the copy the Claude desktop app keeps
 * on macOS. Both functions block: call them off the game thread.
 */
namespace GRClaudeCode
{
	FGRAgentStatus Status(const FGRMcpEndpoints& Endpoints);

	/** One line saying what happened; bOutOk is false when something failed. The relay must be installed first. */
	FString Connect(const FGRMcpEndpoints& Endpoints, bool& bOutOk);

	/** The folder Claude Code's local scope belongs to: the git root above the project, or the project folder. */
	FString WorkingDirectory(const FString& ProjectPath);
}
