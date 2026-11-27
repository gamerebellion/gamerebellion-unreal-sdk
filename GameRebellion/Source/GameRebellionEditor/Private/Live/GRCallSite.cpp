#include "Live/GRCallSite.h"

#if GR_EDITOR_SUPPORTED

#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "HAL/PlatformStackWalk.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetDebugUtilities.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Mcp/GRProcess.h"
#include "Misc/Paths.h"
#include "SourceCodeNavigation.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Class.h"

#if PLATFORM_MAC
#include <dlfcn.h>
#endif
#if PLATFORM_MAC || PLATFORM_LINUX
#include <stdlib.h>
#endif

namespace
{
	constexpr int32 MaxFrames = 6;

	FString ProjectDir()
	{
		static const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		return Dir;
	}

	/** The path with every symlink resolved, or the path itself when it doesn't exist here. */
	FString RealPath(const FString& Path)
	{
#if PLATFORM_MAC || PLATFORM_LINUX
		if (char* Resolved = realpath(TCHAR_TO_UTF8(*Path), nullptr))
		{
			FString Real = UTF8_TO_TCHAR(Resolved);
			free(Resolved);
			return Real;
		}
#endif
		return Path;
	}

	/** The project folder with its symlinks resolved, ending in a slash like ProjectDir(). */
	const FString& RealProjectDir()
	{
		static const FString Dir = [] { FString Real = RealPath(ProjectDir()); return Real.EndsWith(TEXT("/")) ? Real : Real + TEXT("/"); }();
		return Dir;
	}

	/**
	 * Whether a file is in the project. The project path and the paths that dyld or the
	 * debug info report don't always take the same route to it: on a Mac, /var and /tmp
	 * are symlinks into /private, and a project can be opened through a symlinked folder.
	 */
	bool IsInProject(const FString& Path)
	{
		return Path.StartsWith(ProjectDir()) || RealPath(Path).StartsWith(RealProjectDir());
	}

	/** The SDK's own runtime module: its frames are the Track call itself, never the caller. */
	bool IsSdkModule(FString Module)
	{
		Module = FPaths::GetBaseFilename(Module);
		return Module == TEXT("UnrealEditor-GameRebellion") || Module == TEXT("GameRebellion");
	}
}

FString FGRCodeSite::Display() const
{
	FString Relative = File;
	if (!File.StartsWith(ProjectDir()) && RealPath(File).StartsWith(RealProjectDir()))
	{
		Relative = RealPath(File);
		FPaths::MakePathRelativeTo(Relative, *RealProjectDir());
	}
	else
	{
		FPaths::MakePathRelativeTo(Relative, *ProjectDir());
	}
	return Line > 0 ? FString::Printf(TEXT("%s:%d"), *Relative, Line) : Relative;
}

TOptional<FGrBlueprintSite> GRCallSite::ResolveBlueprint(const UObject* Object, UFunction* Function, int32 CodeOffset)
{
	if (!Function)
	{
		return {};
	}

	FGrBlueprintSite Site;
	if (UEdGraphNode* Node = FKismetDebugUtilities::FindSourceNodeForCodeLocation(Object, Function, CodeOffset, true))
	{
		if (const UBlueprint* Blueprint = FBlueprintEditorUtils::FindBlueprintForNode(Node))
		{
			Site.Asset = Blueprint->GetOutermost()->GetName();
		}
		if (const UEdGraph* Graph = Node->GetGraph())
		{
			Site.Graph = Graph->GetName();
		}
		Site.Node = Node->GetNodeTitle(ENodeTitleType::ListView).ToString();
		Site.NodeGuid = Node->NodeGuid;
	}

	// Without debug data the function still says which Blueprint and graph it was.
	if (Site.Asset.IsEmpty())
	{
		const UClass* Class = Function->GetOuterUClass();
		const UObject* GeneratedBy = Class ? Class->ClassGeneratedBy.Get() : nullptr;
		Site.Asset = GeneratedBy ? GeneratedBy->GetOutermost()->GetName() : (Class ? Class->GetPathName() : FString());
		Site.Graph = Function->GetName();
	}
	return Site;
}

namespace
{
	void AddFrame(FGRResolvedStack& Resolved, const FGRCodeSite& Site)
	{
		if (Resolved.Frames.Num() >= MaxFrames)
		{
			return;
		}
		if (!Resolved.Site.IsSet() && !Site.File.IsEmpty())
		{
			Resolved.Site = Site;
		}
		Resolved.Frames.Add(Site.File.IsEmpty() ? Site.Function : FString::Printf(TEXT("%s (%s)"), *Site.Function, *Site.Display()));
	}

#if PLATFORM_MAC
	/** "Func(args) (in Module.dylib) (/full/path/File.cpp:42)", as atos -fullPath prints it. */
	FGRCodeSite ParseAtosLine(const FString& Line)
	{
		FGRCodeSite Site;
		FString Function = Line;
		Line.Split(TEXT(" (in "), &Function, nullptr);
		Site.Function = Function.TrimStartAndEnd();

		int32 Open = INDEX_NONE;
		if (Line.EndsWith(TEXT(")")) && Line.FindLastChar(TEXT('('), Open))
		{
			const FString Location = Line.Mid(Open + 1, Line.Len() - Open - 2);
			FString File;
			FString LineNumber;
			if (Location.Split(TEXT(":"), &File, &LineNumber, ESearchCase::CaseSensitive, ESearchDir::FromEnd) && LineNumber.IsNumeric() && File.StartsWith(TEXT("/")))
			{
				Site.File = File;
				Site.Line = FCString::Atoi(*LineNumber);
			}
		}
		return Site;
	}
#endif
}

TArray<FGRResolvedStack> GRCallSite::ResolveStacks(const TArray<TArray<uint64>>& Stacks)
{
	TArray<FGRResolvedStack> Resolved;
	Resolved.SetNum(Stacks.Num());

	// All the frames come from a handful of libraries and files: resolve each one's symlinks once.
	TMap<FString, bool> InProject;
	auto IsProjectPath = [&InProject](const FString& Path) -> bool
	{
		if (const bool* Known = InProject.Find(Path))
		{
			return *Known;
		}
		return InProject.Add(Path, IsInProject(Path));
	};

#if PLATFORM_MAC
	// A frame is the project's when its library is under the project folder: the game's
	// modules and its plugins, hot-reloaded copies included, but not the SDK's runtime.
	struct FModule
	{
		uint64 Base = 0;
		TArray<uint64> Addresses;
	};
	TMap<FString, FModule> Modules;
	TArray<TArray<TPair<FString, uint64>>> ProjectFrames;
	ProjectFrames.SetNum(Stacks.Num());

	for (int32 StackIndex = 0; StackIndex < Stacks.Num(); ++StackIndex)
	{
		for (const uint64 ProgramCounter : Stacks[StackIndex])
		{
			Dl_info Info;
			if (!dladdr(reinterpret_cast<const void*>(ProgramCounter), &Info) || !Info.dli_fname)
			{
				continue;
			}

			const FString Library = UTF8_TO_TCHAR(Info.dli_fname);
			if (IsSdkModule(Library) || !IsProjectPath(Library))
			{
				continue;
			}

			// A return address points after the call: one byte back lands on the calling line.
			const uint64 Address = ProgramCounter - 1;
			FModule& Module = Modules.FindOrAdd(Library);
			Module.Base = reinterpret_cast<uint64>(Info.dli_fbase);
			Module.Addresses.AddUnique(Address);
			ProjectFrames[StackIndex].Emplace(Library, Address);
		}
	}

	TMap<uint64, FGRCodeSite> Symbols;
	for (const TPair<FString, FModule>& Module : Modules)
	{
		TArray<FString> Arguments = { TEXT("-fullPath"), TEXT("-o"), Module.Key, TEXT("-l"), FString::Printf(TEXT("0x%llx"), Module.Value.Base) };
		for (const uint64 Address : Module.Value.Addresses)
		{
			Arguments.Add(FString::Printf(TEXT("0x%llx"), Address));
		}

		const FGRProcessResult Result = GRProcess::RunDirect(TEXT("/usr/bin/atos"), Arguments, 30.0);
		TArray<FString> Lines;
		Result.Output.ParseIntoArrayLines(Lines);
		for (int32 Index = 0; Index < Lines.Num() && Index < Module.Value.Addresses.Num(); ++Index)
		{
			Symbols.Add(Module.Value.Addresses[Index], ParseAtosLine(Lines[Index]));
		}
	}

	for (int32 StackIndex = 0; StackIndex < Stacks.Num(); ++StackIndex)
	{
		for (const TPair<FString, uint64>& Frame : ProjectFrames[StackIndex])
		{
			FGRCodeSite Site;
			if (const FGRCodeSite* Known = Symbols.Find(Frame.Value))
			{
				Site = *Known;
			}
			if (Site.Function.IsEmpty())
			{
				Site.Function = FPaths::GetBaseFilename(Frame.Key);
			}
			AddFrame(Resolved[StackIndex], Site);
		}
	}
#else
	static const bool bStackWalkReady = FPlatformStackWalk::InitStackWalking();
	(void)bStackWalkReady;

	for (int32 StackIndex = 0; StackIndex < Stacks.Num(); ++StackIndex)
	{
		for (const uint64 ProgramCounter : Stacks[StackIndex])
		{
			FProgramCounterSymbolInfo Info;
			FPlatformStackWalk::ProgramCounterToSymbolInfo(ProgramCounter, Info);

			const FString File = ANSI_TO_TCHAR(Info.Filename);
			if (IsSdkModule(ANSI_TO_TCHAR(Info.ModuleName)) || File.IsEmpty())
			{
				continue;
			}

			const FString Full = FPaths::ConvertRelativePathToFull(File);
			if (!IsProjectPath(Full))
			{
				continue; // Engine code: the Blueprint VM, the game loop.
			}

			FGRCodeSite Site;
			Site.File = Full;
			Site.Line = Info.LineNumber;
			Site.Function = ANSI_TO_TCHAR(Info.FunctionName);
			AddFrame(Resolved[StackIndex], Site);
		}
	}
#endif

	return Resolved;
}

FGRResolvedStack GRCallSite::ResolveStack(const TArray<uint64>& Stack)
{
	return ResolveStacks({ Stack })[0];
}

bool GRCallSite::OpenCode(const FGRCodeSite& Site)
{
	return FSourceCodeNavigation::OpenSourceFile(Site.File, Site.Line);
}

bool GRCallSite::OpenBlueprint(const FGrBlueprintSite& Site)
{
	if (Site.Asset.IsEmpty())
	{
		return false;
	}

	UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *(Site.Asset + TEXT(".") + FPaths::GetBaseFilename(Site.Asset)));
	if (!Blueprint)
	{
		return false;
	}

	if (Site.NodeGuid.IsValid())
	{
		TArray<UEdGraph*> Graphs;
		Blueprint->GetAllGraphs(Graphs);
		for (UEdGraph* Graph : Graphs)
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node && Node->NodeGuid == Site.NodeGuid)
				{
					FKismetEditorUtilities::BringKismetToFocusAttentionOnObject(Node);
					return true;
				}
			}
		}
	}

	return GEditor && GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Blueprint);
}

#endif // GR_EDITOR_SUPPORTED
