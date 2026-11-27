#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

/** Where a Blueprint call came from, resolved by the editor module while the Blueprint is loaded. */
struct FGrBlueprintSite
{
	/** The Blueprint asset, e.g. /Game/Blueprints/BP_GameMode. */
	FString Asset;
	FString Graph;
	FString Node;
	FGuid NodeGuid;
};

/** One Track call as the editor saw it in Play In Editor. */
struct FGrCapturedEvent
{
	/** Increases with every event in the editor session, so a list can tell new ones apart. */
	uint64 Sequence = 0;

	FDateTime Time;
	uint64 Frame = 0;

	/** The PIE instance that sent it: 0 for the first, higher with several players; -1 outside PIE. */
	int32 PieInstance = -1;

	/** The Track method, e.g. TrackProgression, or the custom event's name for TrackJson. */
	FString Name;

	/** The SDK's own event (session_start, session_stop, consent) rather than a Track call the game made. */
	bool bFromSdk = false;

	/** The arguments the game passed, as name and value. */
	TArray<TPair<FString, FString>> Fields;

	/** The SDK's result code: 0 when it accepted the event. */
	int32 Result = 0;

	/** Why the SDK dropped or rejected it; empty when it took it. */
	FString Problem;

	/** Why it may not be sent yet (consent); empty otherwise. */
	FString Note;

	/** Raw program counters, innermost first; the editor turns them into file:line. */
	TArray<uint64> Stack;

	/** Set when the call came from a Blueprint. */
	TOptional<FGrBlueprintSite> Blueprint;
};

/**
 * Editor only: records every GameRebellion Track call made in Play In Editor, accepted or
 * dropped, for the GameRebellion window's Live events tab (UE_EDITOR_MCP_PLAN.md, Phase 4).
 * In memory, the last 2,000 calls; the editor clears it when PIE starts. Safe to call
 * from any thread. Compiled out of every non-editor build.
 */
class GAMEREBELLION_API FGrEditorEventCapture
{
public:
	static constexpr int32 Capacity = 2000;

	/** Fills in the time, frame, call stack and Blueprint site, and stores the event. */
	static void Record(FGrCapturedEvent&& Event);

	/** The stored events, oldest first. */
	static TArray<FGrCapturedEvent> Snapshot();

	/** Changes whenever an event is added or the list is cleared. */
	static uint32 GetVersion();

	static void Clear();

	/**
	 * Set by the editor module: turns the calling Blueprint function and bytecode offset
	 * into an asset, graph and node. Called on the thread that records, while the
	 * Blueprint is still loaded.
	 */
	static void SetBlueprintSiteResolver(TFunction<TOptional<FGrBlueprintSite>(const UObject*, UFunction*, int32)> Resolver);
};

#endif // WITH_EDITOR
