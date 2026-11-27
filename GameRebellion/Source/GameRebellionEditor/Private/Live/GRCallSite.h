#pragma once

#include "CoreMinimal.h"
#include "GrEditorEventCapture.h"

/** A line of the project's C++. */
struct FGRCodeSite
{
	/** Absolute path, for opening it. */
	FString File;
	int32 Line = 0;
	FString Function;

	/** "Source/MyGame/MyGameMode.cpp:52", relative to the project. */
	FString Display() const;
};

/** What a captured event's call stack says about who sent it. */
struct FGRResolvedStack
{
	/** The first frame in the project's own code below the SDK; unset when there is none (a Blueprint call). */
	TOptional<FGRCodeSite> Site;

	/** Up to six frames from the project's code, innermost first, as "Function (File:Line)". */
	TArray<FString> Frames;
};

/** Turns captured events into places in the project, and opens them. Game thread. */
namespace GRCallSite
{
	/** Set as the capture's resolver: the Blueprint node behind a bytecode offset. */
	TOptional<FGrBlueprintSite> ResolveBlueprint(const UObject* Object, UFunction* Function, int32 CodeOffset);

	/**
	 * Symbolizes call stacks; in each, the first frame in the project's own code (outside the
	 * SDK) is the site. On macOS through atos, which reads the debug information editor builds
	 * keep in their object files; elsewhere through the engine's symbolizer. Blocking (atos is
	 * a process per library), and safe off the game thread on macOS.
	 */
	TArray<FGRResolvedStack> ResolveStacks(const TArray<TArray<uint64>>& Stacks);

	FGRResolvedStack ResolveStack(const TArray<uint64>& Stack);

	/** Opens the file at the line in the developer's IDE. */
	bool OpenCode(const FGRCodeSite& Site);

	/** Opens the Blueprint and focuses the node, or opens the Blueprint when the node is gone. */
	bool OpenBlueprint(const FGrBlueprintSite& Site);
}
