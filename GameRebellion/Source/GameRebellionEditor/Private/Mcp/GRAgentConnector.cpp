#include "Mcp/GRAgentConnector.h"

#if GR_EDITOR_SUPPORTED

#include "Auth/GRAuthConfig.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Mcp/GRProcess.h"
#include "Mcp/GRRelayInstaller.h"
#include "Misc/Paths.h"

namespace
{
	constexpr double CommandTimeoutSeconds = 30.0;

	FString JsonEscape(const FString& Value)
	{
		FString Escaped;
		for (const TCHAR Char : Value)
		{
			if (Char == TEXT('"') || Char == TEXT('\\'))
			{
				Escaped.AppendChar(TEXT('\\'));
				Escaped.AppendChar(Char);
			}
			else if (Char < 0x20)
			{
				Escaped += FString::Printf(TEXT("\\u%04x"), static_cast<int32>(Char));
			}
			else
			{
				Escaped.AppendChar(Char);
			}
		}
		return Escaped;
	}

	/** One server as `claude mcp get` describes it; unset fields mean Claude Code doesn't have it. */
	struct FRegistration
	{
		FString Status;
		FString Url;
		FString Command;
		FString Args;

		bool IsListed() const { return !Status.IsEmpty(); }

		/** "Connected" answers; anything about auth needs a sign-in; the rest ("Failed to connect") doesn't answer. */
		EGRAgentState Health() const
		{
			if (Status.Contains(TEXT("auth"), ESearchCase::IgnoreCase))
			{
				return EGRAgentState::NeedsSignIn;
			}
			const bool bConnected = Status.Contains(TEXT("Connected"), ESearchCase::CaseSensitive)
				&& !Status.Contains(TEXT("fail"), ESearchCase::IgnoreCase)
				&& !Status.Contains(TEXT("not"), ESearchCase::IgnoreCase);
			return bConnected ? EGRAgentState::Ready : EGRAgentState::Problem;
		}

		static FRegistration Parse(const FString& Output)
		{
			FRegistration Registration;
			TArray<FString> Lines;
			Output.ParseIntoArrayLines(Lines);
			for (FString Line : Lines)
			{
				Line.TrimStartAndEndInline();
				auto Field = [&Line](const TCHAR* Name, FString& Into)
				{
					const FString Prefix = FString(Name) + TEXT(":");
					if (Into.IsEmpty() && Line.StartsWith(Prefix, ESearchCase::CaseSensitive))
					{
						Into = Line.RightChop(Prefix.Len()).TrimStartAndEnd();
					}
				};
				Field(TEXT("Status"), Registration.Status);
				Field(TEXT("URL"), Registration.Url);
				Field(TEXT("Command"), Registration.Command);
				Field(TEXT("Args"), Registration.Args);
			}
			return Registration;
		}
	};

	bool SameUrl(FString A, FString B)
	{
		A.RemoveFromEnd(TEXT("/"));
		B.RemoveFromEnd(TEXT("/"));
		return A.Equals(B, ESearchCase::IgnoreCase);
	}

	bool SamePath(const FString& A, const FString& B)
	{
		return FPaths::IsSamePath(A, B);
	}

	/** The desktop app's copy on macOS: claude-code/<version>/<build>/claude.app/Contents/MacOS/claude. */
	FString DesktopAppCli()
	{
#if PLATFORM_MAC
		const FString Root = FPlatformMisc::GetEnvironmentVariable(TEXT("HOME")) / TEXT("Library/Application Support/Claude/claude-code");
		TArray<FString> Versions;
		IFileManager::Get().FindFiles(Versions, *(Root / TEXT("*")), false, true);
		Versions.Sort([](const FString& A, const FString& B)
		{
			// Newest first, comparing dotted numbers.
			TArray<FString> PartsA;
			TArray<FString> PartsB;
			A.ParseIntoArray(PartsA, TEXT("."));
			B.ParseIntoArray(PartsB, TEXT("."));
			for (int32 Index = 0; Index < FMath::Max(PartsA.Num(), PartsB.Num()); ++Index)
			{
				const int32 NumberA = PartsA.IsValidIndex(Index) ? FCString::Atoi(*PartsA[Index]) : 0;
				const int32 NumberB = PartsB.IsValidIndex(Index) ? FCString::Atoi(*PartsB[Index]) : 0;
				if (NumberA != NumberB)
				{
					return NumberA > NumberB;
				}
			}
			return false;
		});

		for (const FString& Version : Versions)
		{
			TArray<FString> Builds;
			IFileManager::Get().FindFiles(Builds, *(Root / Version / TEXT("*")), false, true);
			for (const FString& Build : Builds)
			{
				const FString Cli = Root / Version / Build / TEXT("claude.app/Contents/MacOS/claude");
				if (FPaths::FileExists(Cli))
				{
					return Cli;
				}
			}
		}
#endif
		return FString();
	}

	/** The claude CLI to run: the one on the login shell's PATH, else the desktop app's copy; empty if neither. */
	FString FindClaudeCli(const FString& WorkingDirectory)
	{
		const FGRProcessResult Found = GRProcess::RunScript(TEXT("command -v claude"), WorkingDirectory, CommandTimeoutSeconds);
		if (Found.Succeeded())
		{
			FString First;
			Found.Output.TrimStartAndEnd().Split(TEXT("\n"), &First, nullptr);
			First = First.IsEmpty() ? Found.Output.TrimStartAndEnd() : First.TrimStartAndEnd();
			// A path is used as is; anything else (an alias, a function) by name.
			return First.StartsWith(TEXT("/")) ? First : TEXT("claude");
		}
		return DesktopAppCli();
	}

	FRegistration Describe(const FString& Cli, const FString& Name, const FString& WorkingDirectory)
	{
		const FGRProcessResult Result = GRProcess::Run(Cli, { TEXT("mcp"), TEXT("get"), Name }, WorkingDirectory, CommandTimeoutSeconds);
		return FRegistration::Parse(Result.Output + TEXT("\n") + Result.Error);
	}

	FString Failure(const FGRProcessResult& Result)
	{
		FString Text = (Result.Error + TEXT("\n") + Result.Output).TrimStartAndEnd();
		return Text.IsEmpty() ? FString::Printf(TEXT("claude exited with %d."), Result.ExitCode) : Text;
	}
}

FGRMcpEndpoints FGRMcpEndpoints::For(EGrEnvironment Environment)
{
	FGRMcpEndpoints Endpoints;
	Endpoints.HostedName = FGRAuthConfig::McpServerNameFor(Environment);
	Endpoints.HostedUrl = FGRAuthConfig::McpUrlFor(Environment);
	Endpoints.LocalName = TEXT("gamerebellion-unreal");
	Endpoints.RelayPath = GRRelayInstaller::InstalledExe();
	Endpoints.ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	Endpoints.ProjectPath.RemoveFromEnd(TEXT("/"));
	return Endpoints;
}

TArray<FString> FGRMcpEndpoints::ClaudeHostedAddArguments() const
{
	return { TEXT("mcp"), TEXT("add"), TEXT("--transport"), TEXT("http"), TEXT("--scope"), TEXT("user"), HostedName, HostedUrl };
}

TArray<FString> FGRMcpEndpoints::ClaudeLocalAddArguments() const
{
	return { TEXT("mcp"), TEXT("add"), TEXT("--scope"), TEXT("local"), LocalName, TEXT("--"), RelayPath, TEXT("--project"), ProjectPath };
}

FString FGRMcpEndpoints::ClaudeCommands() const
{
	return GRProcess::Display(TEXT("claude"), ClaudeHostedAddArguments()) + TEXT("\n") + GRProcess::Display(TEXT("claude"), ClaudeLocalAddArguments());
}

FString FGRMcpEndpoints::GenericConfig() const
{
	return FString::Printf(TEXT(
		"{\n"
		"  \"mcpServers\": {\n"
		"    \"%s\": { \"type\": \"http\", \"url\": \"%s\" },\n"
		"    \"%s\": { \"type\": \"stdio\", \"command\": \"%s\", \"args\": [\"--project\", \"%s\"] }\n"
		"  }\n"
		"}\n"),
		*HostedName, *HostedUrl, *LocalName, *JsonEscape(RelayPath), *JsonEscape(ProjectPath));
}

FString FGRMcpEndpoints::CodexConfig() const
{
	// TOML basic strings take the same escapes as JSON.
	return FString::Printf(TEXT(
		"# ~/.codex/config.toml\n"
		"[mcp_servers.%s]\n"
		"url = \"%s\"\n\n"
		"[mcp_servers.%s]\n"
		"command = \"%s\"\n"
		"args = [\"--project\", \"%s\"]\n"),
		*HostedName, *HostedUrl, *LocalName, *JsonEscape(RelayPath), *JsonEscape(ProjectPath));
}

FString GRClaudeCode::WorkingDirectory(const FString& ProjectPath)
{
	for (FString Directory = ProjectPath; !Directory.IsEmpty(); )
	{
		if (IFileManager::Get().DirectoryExists(*(Directory / TEXT(".git"))) || FPaths::FileExists(Directory / TEXT(".git")))
		{
			return Directory;
		}

		const FString Parent = FPaths::GetPath(Directory);
		if (Parent == Directory)
		{
			break;
		}
		Directory = Parent;
	}
	return ProjectPath;
}

FGRAgentStatus GRClaudeCode::Status(const FGRMcpEndpoints& Endpoints)
{
	const FString Directory = WorkingDirectory(Endpoints.ProjectPath);
	const FString Cli = FindClaudeCli(Directory);
	if (Cli.IsEmpty())
	{
		return { EGRAgentState::NotSetUp, TEXT("No Claude Code CLI found, on your PATH or in the Claude desktop app.") };
	}

	const FRegistration Hosted = Describe(Cli, Endpoints.HostedName, Directory);
	const FRegistration Local = Describe(Cli, Endpoints.LocalName, Directory);

	if (!Hosted.IsListed() && !Local.IsListed())
	{
		return { EGRAgentState::NotSetUp, TEXT("Not set up for this project yet. Connect registers both servers.") };
	}
	if (!Hosted.IsListed())
	{
		return { EGRAgentState::NotSetUp, FString::Printf(TEXT("%s isn't registered. Reconnect adds it."), *Endpoints.HostedName) };
	}
	if (!SameUrl(Hosted.Url, Endpoints.HostedUrl))
	{
		return { EGRAgentState::NotSetUp, FString::Printf(TEXT("%s points at %s, not %s. Reconnect fixes it."), *Endpoints.HostedName, *Hosted.Url, *Endpoints.HostedUrl) };
	}
	if (!Local.IsListed())
	{
		return { EGRAgentState::NotSetUp, FString::Printf(TEXT("%s isn't registered for %s. Reconnect adds it."), *Endpoints.LocalName, *Directory) };
	}
	if (!Local.Args.Contains(Endpoints.ProjectPath))
	{
		return { EGRAgentState::NotSetUp, FString::Printf(TEXT("%s serves another Unreal project. Reconnect points it at this one."), *Endpoints.LocalName) };
	}
	if (!SamePath(Local.Command, Endpoints.RelayPath))
	{
		return { EGRAgentState::NotSetUp, FString::Printf(TEXT("%s starts %s, not the GameRebellion relay. Reconnect updates it."), *Endpoints.LocalName, *Local.Command) };
	}
	if (Local.Health() != EGRAgentState::Ready)
	{
		return { EGRAgentState::Problem, FString::Printf(TEXT("Claude Code can't start %s (%s). Reconnect reinstalls it."), *Endpoints.LocalName, *Local.Status) };
	}

	switch (Hosted.Health())
	{
	case EGRAgentState::NeedsSignIn:
		return { EGRAgentState::NeedsSignIn, FString::Printf(TEXT("Claude Code's %s server isn't signed in. In Claude Code, run /mcp, pick %s and choose Authenticate. A GameRebellion connector in the Claude app doesn't count here: it's a second server with its own sign-in, so authenticate %s even if the connector says connected."), *Endpoints.HostedName, *Endpoints.HostedName, *Endpoints.HostedName) };
	case EGRAgentState::Problem:
		return { EGRAgentState::Problem, FString::Printf(TEXT("Claude Code can't reach %s (%s)."), *Endpoints.HostedName, *Hosted.Status) };
	default:
		return { EGRAgentState::Ready, TEXT("Ready: both servers are set up for this project, and you're signed in to gr-mcp.") };
	}
}

FString GRClaudeCode::Connect(const FGRMcpEndpoints& Endpoints, bool& bOutOk)
{
	bOutOk = false;
	const FString Directory = WorkingDirectory(Endpoints.ProjectPath);
	const FString Cli = FindClaudeCli(Directory);
	if (Cli.IsEmpty())
	{
		return TEXT("No Claude Code CLI found, on your PATH or in the Claude desktop app, so nothing was registered. Install Claude Code, or use Copy config.");
	}

	// gr-mcp: an entry with the right URL may already be signed in, so it's left alone.
	// One pointing elsewhere is replaced: its sign-in is for another server.
	const FRegistration Existing = Describe(Cli, Endpoints.HostedName, Directory);
	const bool bSameUrl = Existing.IsListed() && SameUrl(Existing.Url, Endpoints.HostedUrl);
	if (Existing.IsListed() && !bSameUrl)
	{
		GRProcess::Run(Cli, { TEXT("mcp"), TEXT("remove"), Endpoints.HostedName, TEXT("-s"), TEXT("user") }, Directory, CommandTimeoutSeconds);
	}
	if (!bSameUrl)
	{
		const FGRProcessResult Hosted = GRProcess::Run(Cli, Endpoints.ClaudeHostedAddArguments(), Directory, CommandTimeoutSeconds);
		if (!Hosted.Succeeded())
		{
			return FString::Printf(TEXT("Couldn't register %s: %s"), *Endpoints.HostedName, *Failure(Hosted));
		}
	}

	// The local server: re-registering replaces an older entry, such as one for another project.
	GRProcess::Run(Cli, { TEXT("mcp"), TEXT("remove"), TEXT("--scope"), TEXT("local"), Endpoints.LocalName }, Directory, CommandTimeoutSeconds);
	const FGRProcessResult Local = GRProcess::Run(Cli, Endpoints.ClaudeLocalAddArguments(), Directory, CommandTimeoutSeconds);
	if (!Local.Succeeded())
	{
		return FString::Printf(TEXT("Couldn't register %s: %s"), *Endpoints.LocalName, *Failure(Local));
	}

	bOutOk = true;
	return FString::Printf(TEXT("Registered %s and %s with Claude Code for %s. Start a new Claude Code session there, run /mcp, pick %s (not the Claude app's GameRebellion connector) and choose Authenticate."),
		*Endpoints.HostedName, *Endpoints.LocalName, *Directory, *Endpoints.HostedName);
}

#endif // GR_EDITOR_SUPPORTED
