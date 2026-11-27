#include "Mcp/GRProcess.h"

#if GR_EDITOR_SUPPORTED

#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"

#if PLATFORM_MAC || PLATFORM_LINUX
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace
{
	/** Safe bare in sh, zsh and cmd alike. */
	bool IsPlainWord(const FString& Value)
	{
		if (Value.IsEmpty())
		{
			return false;
		}
		for (const TCHAR Char : Value)
		{
			if (!FChar::IsAlnum(Char) && Char != TEXT('_') && Char != TEXT('@') && Char != TEXT('+') && Char != TEXT(':') && Char != TEXT('.') && Char != TEXT('/') && Char != TEXT('-'))
			{
				return false;
			}
		}
		return true;
	}

#if PLATFORM_MAC || PLATFORM_LINUX
	FString Shell()
	{
		return FPaths::FileExists(TEXT("/bin/zsh")) ? TEXT("/bin/zsh") : TEXT("/bin/bash");
	}

	/** Runs Argv (Argv[0] is the executable's path) with stdin closed, collecting stdout and stderr. */
	FGRProcessResult Spawn(const TArray<FString>& Argv, double TimeoutSeconds)
	{
		FGRProcessResult Result;

		TArray<TArray<ANSICHAR>> Storage;
		TArray<char*> Pointers;
		for (const FString& Argument : Argv)
		{
			const FTCHARToUTF8 Utf8(*Argument);
			TArray<ANSICHAR>& Bytes = Storage.AddDefaulted_GetRef();
			Bytes.Append(Utf8.Get(), Utf8.Length());
			Bytes.Add('\0');
		}
		for (TArray<ANSICHAR>& Bytes : Storage)
		{
			Pointers.Add(Bytes.GetData());
		}
		Pointers.Add(nullptr);

		int OutPipe[2];
		int ErrPipe[2];
		if (::pipe(OutPipe) != 0)
		{
			Result.Error = TEXT("Couldn't create a pipe.");
			return Result;
		}
		if (::pipe(ErrPipe) != 0)
		{
			::close(OutPipe[0]);
			::close(OutPipe[1]);
			Result.Error = TEXT("Couldn't create a pipe.");
			return Result;
		}

		posix_spawn_file_actions_t Actions;
		posix_spawn_file_actions_init(&Actions);
		posix_spawn_file_actions_addopen(&Actions, 0, "/dev/null", O_RDONLY, 0);
		posix_spawn_file_actions_adddup2(&Actions, OutPipe[1], 1);
		posix_spawn_file_actions_adddup2(&Actions, ErrPipe[1], 2);
		posix_spawn_file_actions_addclose(&Actions, OutPipe[0]);
		posix_spawn_file_actions_addclose(&Actions, ErrPipe[0]);
		posix_spawn_file_actions_addclose(&Actions, OutPipe[1]);
		posix_spawn_file_actions_addclose(&Actions, ErrPipe[1]);

		pid_t Pid = 0;
		const int Spawned = ::posix_spawn(&Pid, Pointers[0], &Actions, nullptr, Pointers.GetData(), environ);
		posix_spawn_file_actions_destroy(&Actions);
		::close(OutPipe[1]);
		::close(ErrPipe[1]);

		if (Spawned != 0)
		{
			::close(OutPipe[0]);
			::close(ErrPipe[0]);
			Result.Error = FString::Printf(TEXT("Couldn't start %s (error %d)."), *Argv[0], Spawned);
			return Result;
		}

		TArray<uint8> Out;
		TArray<uint8> Err;
		pollfd Fds[2] = { { OutPipe[0], POLLIN, 0 }, { ErrPipe[0], POLLIN, 0 } };
		bool bOpen[2] = { true, true };
		const double Deadline = FPlatformTime::Seconds() + TimeoutSeconds;
		while ((bOpen[0] || bOpen[1]) && FPlatformTime::Seconds() < Deadline)
		{
			for (int32 Index = 0; Index < 2; ++Index)
			{
				Fds[Index].fd = bOpen[Index] ? (Index == 0 ? OutPipe[0] : ErrPipe[0]) : -1;
				Fds[Index].revents = 0;
			}

			if (::poll(Fds, 2, 100) <= 0)
			{
				continue;
			}

			for (int32 Index = 0; Index < 2; ++Index)
			{
				if (!bOpen[Index] || Fds[Index].revents == 0)
				{
					continue;
				}

				uint8 Chunk[4096];
				const ssize_t Read = ::read(Fds[Index].fd, Chunk, sizeof(Chunk));
				if (Read > 0)
				{
					(Index == 0 ? Out : Err).Append(Chunk, static_cast<int32>(Read));
				}
				else
				{
					bOpen[Index] = false;
				}
			}
		}

		if (bOpen[0] || bOpen[1])
		{
			Result.bTimedOut = true;
			::kill(Pid, SIGKILL);
		}

		::close(OutPipe[0]);
		::close(ErrPipe[0]);

		int Status = 0;
		::waitpid(Pid, &Status, 0);
		Result.ExitCode = !Result.bTimedOut && WIFEXITED(Status) ? WEXITSTATUS(Status) : -1;
		Result.Output = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Out.GetData()), Out.Num()));
		Result.Error += FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Err.GetData()), Err.Num()));
		if (Result.bTimedOut)
		{
			Result.Error += FString::Printf(TEXT("\nStopped after %.0f s."), TimeoutSeconds);
		}
		return Result;
	}
#endif
}

FGRProcessResult GRProcess::Run(const FString& Program, const TArray<FString>& Arguments, const FString& WorkingDirectory, double TimeoutSeconds)
{
#if PLATFORM_MAC || PLATFORM_LINUX
	// $0 is the program, $1 the folder, the rest its arguments: the script itself is fixed text.
	TArray<FString> Argv = { Shell(), TEXT("-lc"), TEXT("cd -- \"$1\" || exit 97; shift; exec \"$0\" \"$@\""), Program, WorkingDirectory };
	Argv.Append(Arguments);
	return Spawn(Argv, TimeoutSeconds);
#elif PLATFORM_WINDOWS
	// cmd parses its command line, so every value is a plain word or a quoted path without quotes
	// (Windows file names can't contain one). The program must be a command name, such as "claude".
	FGRProcessResult Result;
	if (!IsPlainWord(Program))
	{
		Result.Error = FString::Printf(TEXT("'%s' isn't a plain command name."), *Program);
		return Result;
	}

	FString Line = TEXT("/d /c ") + Program;
	for (const FString& Argument : Arguments)
	{
		if (Argument.Contains(TEXT("\"")) || Argument.Contains(TEXT("%")))
		{
			Result.Error = TEXT("An argument contains a quote or a percent sign, which cmd would interpret.");
			return Result;
		}
		Line += IsPlainWord(Argument) ? TEXT(" ") + Argument : TEXT(" \"") + Argument + TEXT("\"");
	}

	FPlatformProcess::ExecProcess(TEXT("cmd.exe"), *Line, &Result.ExitCode, &Result.Output, &Result.Error, *WorkingDirectory);
	return Result;
#else
	FGRProcessResult Result;
	Result.Error = TEXT("Not supported on this platform.");
	return Result;
#endif
}

FGRProcessResult GRProcess::RunScript(const TCHAR* Script, const FString& WorkingDirectory, double TimeoutSeconds)
{
#if PLATFORM_MAC || PLATFORM_LINUX
	return Spawn({ Shell(), TEXT("-lc"), TEXT("cd -- \"$0\" || exit 97; ") + FString(Script), WorkingDirectory }, TimeoutSeconds);
#elif PLATFORM_WINDOWS
	FGRProcessResult Result;
	FPlatformProcess::ExecProcess(TEXT("cmd.exe"), *(TEXT("/d /c ") + FString(Script)), &Result.ExitCode, &Result.Output, &Result.Error, *WorkingDirectory);
	return Result;
#else
	FGRProcessResult Result;
	Result.Error = TEXT("Not supported on this platform.");
	return Result;
#endif
}

FGRProcessResult GRProcess::RunDirect(const FString& Program, const TArray<FString>& Arguments, double TimeoutSeconds)
{
#if PLATFORM_MAC || PLATFORM_LINUX
	TArray<FString> Argv = { Program };
	Argv.Append(Arguments);
	return Spawn(Argv, TimeoutSeconds);
#else
	FGRProcessResult Result;
	Result.Error = TEXT("Not supported on this platform.");
	return Result;
#endif
}

FString GRProcess::Display(const FString& Program, const TArray<FString>& Arguments)
{
	auto Quote = [](const FString& Value) -> FString
	{
		if (IsPlainWord(Value))
		{
			return Value;
		}
#if PLATFORM_WINDOWS
		return TEXT("\"") + Value + TEXT("\"");
#else
		return TEXT("'") + Value.Replace(TEXT("'"), TEXT("'\\''")) + TEXT("'");
#endif
	};

	TArray<FString> Parts = { Quote(Program) };
	for (const FString& Argument : Arguments)
	{
		Parts.Add(Quote(Argument));
	}
	return FString::Join(Parts, TEXT(" "));
}

#endif // GR_EDITOR_SUPPORTED
