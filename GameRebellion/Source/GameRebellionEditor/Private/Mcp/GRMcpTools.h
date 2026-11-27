#pragma once

#include "CoreMinimal.h"

/**
 * The unreal_* tools the bridge runs, on the game thread. Their names, descriptions and
 * input schemas live in Resources/McpRelay/tools.unreal.json, which the relay serves to
 * the agent. Every tool is read-only on project files; unreal_compile does what the
 * editor's Compile button does.
 */
namespace GRMcpTools
{
	/** One request line from the relay, answered with one reply line. Game thread. */
	FString HandleRequest(const FString& Line);

	/** The answer to a valid hello. */
	FString HelloReply();

	/** A reply that says the request couldn't be handled. */
	FString FailureReply(const FString& Error);

	/** "Live Coding", "Hot Reload", or empty when the project can't be compiled from the editor. */
	FString CompileMethod();

	bool IsCompiling();

	FString LastCompileSummary();
}
