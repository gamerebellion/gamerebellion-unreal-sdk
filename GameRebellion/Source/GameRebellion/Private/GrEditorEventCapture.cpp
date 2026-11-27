#include "GrEditorEventCapture.h"

#if WITH_EDITOR

#include "HAL/PlatformStackWalk.h"
#include "Misc/ScopeLock.h"
#include "UObject/Class.h"
#include "UObject/Script.h"
#include "UObject/Stack.h"

namespace
{
	constexpr uint32 MaxStackDepth = 32;

	FCriticalSection Guard;
	TArray<FGrCapturedEvent> Events;
	uint64 NextSequence = 1;
	uint32 Version = 0;
	TFunction<TOptional<FGrBlueprintSite>(const UObject*, UFunction*, int32)> BlueprintResolver;

	/** The innermost Blueprint function on the script stack, and where in its bytecode it is. */
	TOptional<FGrBlueprintSite> BlueprintSite()
	{
#if DO_BLUEPRINT_GUARD
		const FBlueprintContextTracker* Tracker = FBlueprintContextTracker::TryGet();
		if (!Tracker || !BlueprintResolver)
		{
			return {};
		}

		const TArrayView<const FFrame* const> Stack = Tracker->GetCurrentScriptStack();
		for (int32 Index = Stack.Num() - 1; Index >= 0; --Index)
		{
			const FFrame* Frame = Stack[Index];
			if (!Frame || !Frame->Node || Frame->Node->Script.Num() == 0 || !Frame->Code)
			{
				continue; // A native function: the Blueprint that called it is further down.
			}

			const int32 Offset = static_cast<int32>(Frame->Code - Frame->Node->Script.GetData()) - 1;
			return BlueprintResolver(Frame->Object, Frame->Node, Offset);
		}
#endif
		return {};
	}
}

void FGrEditorEventCapture::Record(FGrCapturedEvent&& Event)
{
	Event.Time = FDateTime::Now();
	Event.Frame = GFrameCounter;

	uint64 BackTrace[MaxStackDepth] = {};
	const uint32 Depth = FPlatformStackWalk::CaptureStackBackTrace(BackTrace, MaxStackDepth);
	Event.Stack.Append(BackTrace, Depth);

	// Blueprints are only safe to look at on the game thread.
	if (IsInGameThread())
	{
		Event.Blueprint = BlueprintSite();
	}

	FScopeLock Lock(&Guard);
	Event.Sequence = NextSequence++;
	if (Events.Num() >= Capacity)
	{
		Events.RemoveAt(0, Events.Num() - Capacity + 1);
	}
	Events.Add(MoveTemp(Event));
	++Version;
}

TArray<FGrCapturedEvent> FGrEditorEventCapture::Snapshot()
{
	FScopeLock Lock(&Guard);
	return Events;
}

uint32 FGrEditorEventCapture::GetVersion()
{
	FScopeLock Lock(&Guard);
	return Version;
}

void FGrEditorEventCapture::Clear()
{
	FScopeLock Lock(&Guard);
	Events.Reset();
	++Version;
}

void FGrEditorEventCapture::SetBlueprintSiteResolver(TFunction<TOptional<FGrBlueprintSite>(const UObject*, UFunction*, int32)> Resolver)
{
	BlueprintResolver = MoveTemp(Resolver);
}

#endif // WITH_EDITOR
