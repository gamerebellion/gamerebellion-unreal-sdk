#pragma once

#include "CoreMinimal.h"

struct FGRProcessResult
{
	/** The program's exit code; -1 when it couldn't start or was stopped. */
	int32 ExitCode = -1;
	FString Output;
	FString Error;
	bool bTimedOut = false;

	bool Succeeded() const { return ExitCode == 0; }
};

/**
 * Runs command-line tools such as the claude CLI, through the developer's login shell so
 * their own PATH applies (the editor started from the Dock has a minimal one).
 *
 * Values never become shell code. On macOS and Linux the shell gets each argument as its
 * own argv entry through posix_spawn and runs `exec "$0" "$@"`, so a project folder named
 * `Game $(rm -rf ~)` is only a folder name (UE_EDITOR_MCP_PLAN.md, Local security).
 * Blocking: call these off the game thread.
 */
namespace GRProcess
{
	/** Program (a name found on PATH, or a full path) with Arguments, in WorkingDirectory. */
	FGRProcessResult Run(const FString& Program, const TArray<FString>& Arguments, const FString& WorkingDirectory, double TimeoutSeconds);

	/** A fixed script, such as "command -v claude". Never build one from a path or any other value. */
	FGRProcessResult RunScript(const TCHAR* Script, const FString& WorkingDirectory, double TimeoutSeconds);

	/** An absolute Program run directly, without a shell, such as /usr/bin/atos. macOS and Linux only. */
	FGRProcessResult RunDirect(const FString& Program, const TArray<FString>& Arguments, double TimeoutSeconds);

	/** The command as a developer would type it: arguments single-quoted where needed, so it's safe to paste. */
	FString Display(const FString& Program, const TArray<FString>& Arguments);
}
