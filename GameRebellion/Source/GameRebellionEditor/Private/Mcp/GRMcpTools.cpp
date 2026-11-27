#include "Mcp/GRMcpTools.h"

#if GR_EDITOR_SUPPORTED

#include "Auth/GRAuthConfig.h"
#include "Auth/GROAuthService.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "GameRebellionBPLibrary.h"
#include "GameRebellionSettings.h"
#include "GameRebellionSubsystem.h"
#include "HAL/FileManager.h"
#include "ISourceControlModule.h"
#include "ISourceControlProvider.h"
#include "Misc/App.h"
#include "Misc/CompilationResult.h"
#include "Misc/EngineVersion.h"
#include "Misc/Guid.h"
#include "Misc/HotReloadInterface.h"
#include "Misc/OutputDevice.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Class.h"
#include "UObject/UnrealType.h"

#if PLATFORM_WINDOWS
#include "ILiveCodingModule.h"
#endif

namespace
{
	constexpr int32 MaxMessages = 20;

	// ---- Replies ---------------------------------------------------------------

	struct FBridgeReply
	{
		bool bOk = true;
		bool bDone = true;
		FString Text;
		bool bIsError = false;
		FString JobId;
		FString Error;

		static FBridgeReply Result(const FString& Text, bool bIsError = false) { FBridgeReply Reply; Reply.Text = Text; Reply.bIsError = bIsError; return Reply; }
		static FBridgeReply Pending(const FString& JobId) { FBridgeReply Reply; Reply.bDone = false; Reply.JobId = JobId; return Reply; }
		static FBridgeReply Failure(const FString& Error) { FBridgeReply Reply; Reply.bOk = false; Reply.Error = Error; return Reply; }
	};

	FString Serialize(int32 Id, const FBridgeReply& Reply)
	{
		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetNumberField(TEXT("id"), Id);
		Json->SetBoolField(TEXT("ok"), Reply.bOk);
		Json->SetBoolField(TEXT("done"), Reply.bDone);
		Json->SetStringField(TEXT("text"), Reply.Text);
		Json->SetBoolField(TEXT("isError"), Reply.bIsError);
		Json->SetStringField(TEXT("jobId"), Reply.JobId);
		Json->SetStringField(TEXT("error"), Reply.Error);

		FString Line;
		FJsonSerializer::Serialize(Json, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Line));
		return Line;
	}

	FString PrettyJson(const TSharedRef<FJsonObject>& Json)
	{
		FString Text;
		FJsonSerializer::Serialize(Json, TJsonWriterFactory<>::Create(&Text));
		return Text;
	}

	// ---- Jobs ------------------------------------------------------------------

	struct FJob
	{
		bool bDone = false;
		FString Text;
		bool bIsError = false;
		FDateTime Started;
	};

	TMap<FString, FJob> Jobs;

	FString NewJob()
	{
		// Finished jobs older than an hour are of no use to anyone.
		const FDateTime Cutoff = FDateTime::UtcNow() - FTimespan::FromHours(1.0);
		for (auto It = Jobs.CreateIterator(); It; ++It)
		{
			if (It.Value().bDone && It.Value().Started < Cutoff)
			{
				It.RemoveCurrent();
			}
		}

		const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower();
		FJob& Job = Jobs.Add(Id);
		Job.Started = FDateTime::UtcNow();
		return Id;
	}

	void FinishJob(const FString& Id, const FString& Text, bool bIsError)
	{
		if (FJob* Job = Jobs.Find(Id))
		{
			Job->bDone = true;
			Job->Text = Text;
			Job->bIsError = bIsError;
		}
	}

	FBridgeReply GetJob(const FString& Id)
	{
		const FJob* Job = Jobs.Find(Id);
		if (!Job)
		{
			return FBridgeReply::Failure(FString::Printf(TEXT("No job '%s' in this editor session."), *Id));
		}
		return Job->bDone ? FBridgeReply::Result(Job->Text, Job->bIsError) : FBridgeReply::Pending(Id);
	}

	// ---- Project facts -----------------------------------------------------------

	TArray<FString> CppModules()
	{
		TArray<FString> BuildFiles;
		const FString SourceDir = FPaths::ConvertRelativePathToFull(FPaths::GameSourceDir());
		if (IFileManager::Get().DirectoryExists(*SourceDir))
		{
			IFileManager::Get().FindFilesRecursive(BuildFiles, *SourceDir, TEXT("*.Build.cs"), true, false);
		}

		TArray<FString> Names;
		for (const FString& File : BuildFiles)
		{
			Names.Add(FPaths::GetCleanFilename(File).Replace(TEXT(".Build.cs"), TEXT("")));
		}
		return Names;
	}

	FString ProjectDirFull()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	}

	FString Masked(const FString& Key)
	{
		return Key.IsEmpty() ? TEXT("not set") : Key.Len() <= 4 ? TEXT("set") : TEXT("set, ending ") + Key.Right(4);
	}

	FString ValueOr(const FString& Value, const TCHAR* Fallback)
	{
		return Value.IsEmpty() ? FString(Fallback) : Value;
	}

	// ---- Compile -----------------------------------------------------------------

	IHotReloadInterface* HotReload()
	{
		return FModuleManager::Get().ModuleExists(TEXT("HotReload"))
			? FModuleManager::LoadModulePtr<IHotReloadInterface>(TEXT("HotReload"))
			: nullptr;
	}

#if PLATFORM_WINDOWS
	ILiveCodingModule* LiveCoding()
	{
		ILiveCodingModule* Module = FModuleManager::GetModulePtr<ILiveCodingModule>(LIVE_CODING_MODULE_NAME);
		return Module && Module->IsEnabledForSession() ? Module : nullptr;
	}

	/** The LogLiveCoding lines while a Live Coding compile runs: they carry the compiler's errors. */
	class FLiveCodingCapture : public FOutputDevice
	{
	public:
		virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			if (Category == TEXT("LogLiveCoding"))
			{
				FScopeLock Lock(&Guard);
				Text += Message;
				Text += TEXT("\n");
			}
		}

		virtual bool CanBeUsedOnAnyThread() const override { return true; }

		FString Take()
		{
			FScopeLock Lock(&Guard);
			return MoveTemp(Text);
		}

	private:
		FCriticalSection Guard;
		FString Text;
	};
#endif

	struct FCompileRun
	{
		FString JobId;
		FString Method;
		double Started = 0.0;
		bool bFinished = false;
		FDelegateHandle HotReloadHandle;
		FTSTicker::FDelegateHandle Watchdog;
#if PLATFORM_WINDOWS
		TSharedPtr<FLiveCodingCapture> Capture;
#endif
	};

	TOptional<FCompileRun> Running;
	FString LastSummary;

	bool IsErrorLine(const FString& Line)
	{
		return Line.Contains(TEXT(": error")) || Line.Contains(TEXT(": fatal error")) || Line.Contains(TEXT(" error C")) || Line.Contains(TEXT(" error LNK"));
	}

	bool IsWarningLine(const FString& Line)
	{
		return Line.Contains(TEXT(": warning")) || Line.Contains(TEXT(" warning C"));
	}

	void AppendList(FString& Text, const TCHAR* Title, TArray<FString> Lines)
	{
		if (Lines.IsEmpty())
		{
			return;
		}

		// GameRebellion-related lines first: they're the ones the agent just wrote.
		Lines.StableSort([](const FString& A, const FString& B)
		{
			return A.Contains(TEXT("GameRebellion")) && !B.Contains(TEXT("GameRebellion"));
		});

		Text += FString::Printf(TEXT("\n\n%s:"), Title);
		for (int32 Index = 0; Index < Lines.Num() && Index < MaxMessages; ++Index)
		{
			Text += TEXT("\n- ") + Lines[Index];
		}
		if (Lines.Num() > MaxMessages)
		{
			Text += FString::Printf(TEXT("\n- … and %d more"), Lines.Num() - MaxMessages);
		}
	}

	void FinishCompile(const FString& Output, ECompilationResult::Type Result)
	{
		if (!Running.IsSet() || Running->bFinished)
		{
			return;
		}

		Running->bFinished = true;
		if (IHotReloadInterface* Reload = IHotReloadInterface::GetPtr())
		{
			Reload->OnModuleCompilerFinished().Remove(Running->HotReloadHandle);
		}
		if (Running->Watchdog.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(Running->Watchdog);
		}

		TArray<FString> Errors;
		TArray<FString> Warnings;
		TArray<FString> Lines;
		Output.ParseIntoArrayLines(Lines);
		const FString ProjectDir = ProjectDirFull();
		for (FString Line : Lines)
		{
			Line.TrimStartAndEndInline();
			Line.ReplaceInline(*ProjectDir, TEXT(""));
			if (IsErrorLine(Line))
			{
				Errors.AddUnique(Line);
			}
			else if (IsWarningLine(Line))
			{
				Warnings.AddUnique(Line);
			}
		}

		const bool bSucceeded = Result == ECompilationResult::Succeeded || Result == ECompilationResult::UpToDate;
		const double Seconds = FPlatformTime::Seconds() - Running->Started;
		FString Text = FString::Printf(TEXT("Compiled with %s in %.0f s: %s. %d errors, %d warnings."),
			*Running->Method, Seconds, ECompilationResult::ToString(Result), Errors.Num(), Warnings.Num());

		switch (Result)
		{
		case ECompilationResult::Succeeded:
			Text += TEXT(" The new code is loaded in the running editor.");
			break;
		case ECompilationResult::UpToDate:
			Text += TEXT(" Nothing changed since the last build.");
			break;
		case ECompilationResult::FailedDueToHeaderChange:
			Text += TEXT(" The change touches reflected code (UCLASS, USTRUCT, UPROPERTY, UFUNCTION) that can't be loaded into a running editor. Ask the developer to close the editor and reopen the project (it offers to build), then call unreal_compile again.");
			break;
		default:
			if (Errors.IsEmpty())
			{
				Text += TEXT(" The build failed without compiler errors; the editor's Output Log has the full build log.");
			}
			break;
		}

		AppendList(Text, TEXT("Errors"), Errors);
		AppendList(Text, TEXT("Warnings"), Warnings);

		LastSummary = FString::Printf(TEXT("%s, %d errors, %d warnings, at %s (%s)"),
			ECompilationResult::ToString(Result), Errors.Num(), Warnings.Num(), *FDateTime::Now().ToString(TEXT("%H:%M:%S")), *Running->Method);
		FinishJob(Running->JobId, Text, !bSucceeded);
		Running.Reset();
	}

	FBridgeReply StartCompile()
	{
		if (Running.IsSet())
		{
			return FBridgeReply::Pending(Running->JobId); // Join the compile that's running.
		}

		if (CppModules().IsEmpty())
		{
			return FBridgeReply::Result(TEXT("This project has no C++ modules (it's Blueprint only), so there's nothing to compile."));
		}

#if PLATFORM_WINDOWS
		if (ILiveCodingModule* Live = LiveCoding())
		{
			if (Live->IsCompiling())
			{
				return FBridgeReply::Result(TEXT("A Live Coding compile is already running. Try again when it finishes."), true);
			}

			FCompileRun& Run = Running.Emplace();
			Run.JobId = NewJob();
			Run.Method = TEXT("Live Coding");
			Run.Started = FPlatformTime::Seconds();
			Run.Capture = MakeShared<FLiveCodingCapture>();
			GLog->AddOutputDevice(Run.Capture.Get());
			Live->Compile();

			Run.Watchdog = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
			{
				ILiveCodingModule* Module = LiveCoding();
				if (!Running.IsSet() || (Module && Module->IsCompiling()))
				{
					return Running.IsSet();
				}

				const FString Output = Running->Capture->Take();
				GLog->RemoveOutputDevice(Running->Capture.Get());
				Running->Watchdog.Reset();
				TArray<FString> Lines;
				Output.ParseIntoArrayLines(Lines);
				const bool bErrors = Lines.ContainsByPredicate([](const FString& Line) { return IsErrorLine(Line); });
				FinishCompile(Output, bErrors ? ECompilationResult::OtherCompilationError : ECompilationResult::Succeeded);
				return false;
			}), 0.5f);
			return FBridgeReply::Pending(Run.JobId);
		}
#endif

		IHotReloadInterface* Reload = HotReload();
		if (!Reload)
		{
			return FBridgeReply::Result(TEXT("Neither Live Coding nor Hot Reload is available in this editor, so it can't compile from here. Ask the developer to build the project from their IDE."), true);
		}

		if (Reload->IsCurrentlyCompiling())
		{
			return FBridgeReply::Result(TEXT("A compile is already running in the editor. Try again when it finishes."), true);
		}

		FCompileRun& Run = Running.Emplace();
		Run.JobId = NewJob();
		Run.Method = TEXT("Hot Reload");
		Run.Started = FPlatformTime::Seconds();
		const FString JobId = Run.JobId;
		Run.HotReloadHandle = Reload->OnModuleCompilerFinished().AddLambda([](const FString& Output, ECompilationResult::Type Result, bool)
		{
			FinishCompile(Output, Result);
		});

		// The editor's own Compile button: builds the game modules with UnrealBuildTool and loads them.
		const ECompilationResult::Type Started = Reload->DoHotReloadFromEditor(EHotReloadFlags::None);

		// It may have finished (or failed to start) inside that call, or never started at all.
		if (Running.IsSet() && !Running->bFinished && !Reload->IsCurrentlyCompiling())
		{
			FinishCompile(FString(), Started);
		}
		else if (Running.IsSet())
		{
			Running->Watchdog = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
			{
				if (!Running.IsSet())
				{
					return false;
				}

				IHotReloadInterface* Module = IHotReloadInterface::GetPtr();
				if (Module && Module->IsCurrentlyCompiling())
				{
					return true;
				}

				// Compiling stopped without the finished event: report rather than hang.
				Running->Watchdog.Reset();
				FinishCompile(TEXT(""), ECompilationResult::OtherCompilationError);
				return false;
			}), 5.0f);
		}

		return GetJob(JobId);
	}

	// ---- Tools -------------------------------------------------------------------

	FString Status()
	{
		const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
		const TOptional<FGRUser> User = FGROAuthService::Get().CurrentUser();
		const TArray<FString> Modules = CppModules();
		ISourceControlModule& SourceControl = ISourceControlModule::Get();

		TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
		Report->SetStringField(TEXT("projectPath"), ProjectDirFull().LeftChop(1));
		Report->SetStringField(TEXT("projectName"), FApp::GetProjectName());
		Report->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString(EVersionComponent::Patch));
		Report->SetStringField(TEXT("pluginVersion"), ValueOr(FGRAuthConfig::PluginVersion(), TEXT("unknown")));
		Report->SetStringField(TEXT("projectType"), Modules.IsEmpty()
			? FString(TEXT("Blueprint only (no C++ modules): GameRebellion calls go in Blueprints, which the agent can't edit"))
			: FString::Printf(TEXT("C++ modules: %s"), *FString::Join(Modules, TEXT(", "))));

		TSharedRef<FJsonObject> SettingsJson = MakeShared<FJsonObject>();
		SettingsJson->SetStringField(TEXT("file"), TEXT("Config/DefaultGame.ini [/Script/GameRebellion.GameRebellionSettings]"));
		SettingsJson->SetStringField(TEXT("environment"), FGRAuthConfig::EnvironmentName(Settings->Environment));
		SettingsJson->SetStringField(TEXT("apiKey"), Masked(Settings->ApiKey));
		SettingsJson->SetBoolField(TEXT("autoInitialize"), Settings->bAutoInitialize);
		SettingsJson->SetBoolField(TEXT("requireConsent"), Settings->bRequireConsent);
		SettingsJson->SetBoolField(TEXT("autoCollectMetrics"), Settings->bAutoCollectMetrics);
		Report->SetObjectField(TEXT("settings"), SettingsJson);

		Report->SetStringField(TEXT("signedInAs"), User.IsSet() ? ValueOr(User->Email, *User->Name) : TEXT("nobody (Window > GameRebellion to sign in)"));
		Report->SetStringField(TEXT("signInEnvironment"), FGRAuthConfig::EnvironmentName(FGROAuthService::Get().GetEnvironment()));
		Report->SetStringField(TEXT("studio"), ValueOr(FGRAuthConfig::GetProjectValue(TEXT("StudioName")), TEXT("none")));
		Report->SetStringField(TEXT("connectedGame"), ValueOr(FGRAuthConfig::GetProjectValue(TEXT("GameName")), TEXT("none")));
		Report->SetStringField(TEXT("connectedGameId"), ValueOr(FGRAuthConfig::GetProjectValue(TEXT("GameId")), TEXT("none")));
		Report->SetStringField(TEXT("sourceControl"), SourceControl.IsEnabled() ? SourceControl.GetProvider().GetName().ToString() : TEXT("none"));
		Report->SetStringField(TEXT("compileMethod"), ValueOr(GRMcpTools::CompileMethod(), TEXT("none: build from the IDE")));
		Report->SetBoolField(TEXT("isCompiling"), GRMcpTools::IsCompiling());
		Report->SetBoolField(TEXT("isPlayingInEditor"), GEditor && GEditor->PlayWorld != nullptr);
		Report->SetStringField(TEXT("lastCompile"), GRMcpTools::LastCompileSummary());
		return PrettyJson(Report);
	}

	FString TypeOf(const FProperty* Property)
	{
		FString Type = Property->GetCPPType();
		if (Property->HasAnyPropertyFlags(CPF_ConstParm))
		{
			Type = TEXT("const ") + Type;
		}
		if (Property->HasAnyPropertyFlags(CPF_ReferenceParm | CPF_OutParm) && !Property->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			Type += TEXT("&");
		}
		return Type;
	}

	void DescribeFunctions(FString& Text, UClass* Class, const TCHAR* Caller)
	{
		TArray<UFunction*> Functions;
		for (TFieldIterator<UFunction> It(Class, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			if (It->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure))
			{
				Functions.Add(*It);
			}
		}
		Functions.Sort([](const UFunction& A, const UFunction& B) { return A.GetName() < B.GetName(); });

		for (UFunction* Function : Functions)
		{
			FString Return = TEXT("void");
			TArray<FString> Parameters;
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				if (It->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					Return = It->GetCPPType();
					continue;
				}

				FString Parameter = TypeOf(*It) + TEXT(" ") + It->GetName();
				const FString Default = Function->GetMetaData(*FString::Printf(TEXT("CPP_Default_%s"), *It->GetName()));
				if (!Default.IsEmpty())
				{
					// As C++ spells it: a string default is a TEXT literal.
					Parameter += TEXT(" = ") + (CastField<FStrProperty>(*It) ? FString::Printf(TEXT("TEXT(\"%s\")"), *Default) : Default);
				}
				Parameters.Add(Parameter);
			}

			Text += FString::Printf(TEXT("- %s%s %s(%s)"), Function->HasAnyFunctionFlags(FUNC_Static) ? TEXT("static ") : TEXT(""),
				*Return, *Function->GetName(), *FString::Join(Parameters, TEXT(", ")));

			FString Tip = Function->GetToolTipText().ToString();
			Tip.ReplaceInline(TEXT("\n"), TEXT(" "));
			if (!Tip.IsEmpty() && Tip != Function->GetName() && Tip != FName::NameToDisplayString(Function->GetName(), false))
			{
				Text += TEXT(" -- ") + Tip;
			}
			Text += TEXT("\n");
		}
		Text += FString::Printf(TEXT("  (C++: %s)\n"), Caller);
	}

	void DescribeEnum(FString& Text, const UEnum* Enum)
	{
		TArray<FString> Values;
		for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
		{
			Values.Add(FString::Printf(TEXT("%s = %lld"), *Enum->GetNameStringByIndex(Index), Enum->GetValueByIndex(Index)));
		}
		Text += FString::Printf(TEXT("- %s: %s\n"), *Enum->GetName(), *FString::Join(Values, TEXT(", ")));
	}

	FString SdkReference()
	{
		FString Text = FString::Printf(TEXT("GameRebellion plugin %s for Unreal: its public API, read by reflection from the installed plugin.\n\n"),
			*ValueOr(FGRAuthConfig::PluginVersion(), TEXT("(unknown version)")));
		Text += TEXT("Using it from C++:\n");
		Text += TEXT("- Add \"GameRebellion\" to PublicDependencyModuleNames in your module's Build.cs.\n");
		Text += TEXT("- #include \"GameRebellionSubsystem.h\" and reach the subsystem from anything with a world: ");
		Text += TEXT("GetGameInstance()->GetSubsystem<UGameRebellionSubsystem>(), or UGameplayStatics::GetGameInstance(this)->GetSubsystem<UGameRebellionSubsystem>(). It exists once per game instance.\n");
		Text += TEXT("- The SDK starts by itself when Auto Initialize is on and an API key is set (see unreal_status). Don't call InitSDK() then.\n");
		Text += TEXT("- Calls return the SDK's result code: 0 (GR_OK) when the event was accepted, negative on failure (-2 invalid arguments, -3 not initialized).\n");
		Text += TEXT("Using it from Blueprints: the same functions, in the GameRebellion category, on the GameRebellion Subsystem node or as GameRebellion library nodes.\n\n");

		Text += TEXT("UGameRebellionSubsystem (UGameInstanceSubsystem):\n");
		DescribeFunctions(Text, UGameRebellionSubsystem::StaticClass(), TEXT("Subsystem->Function(...)"));
		Text += TEXT("\nUGameRebellionBPLibrary (static helpers that find the subsystem from a world context):\n");
		DescribeFunctions(Text, UGameRebellionBPLibrary::StaticClass(), TEXT("UGameRebellionBPLibrary::Function(WorldContextObject, ...)"));

		Text += TEXT("\nEnums:\n");
		DescribeEnum(Text, StaticEnum<EGrEnvironment>());
		DescribeEnum(Text, StaticEnum<EGrConsent>());

		Text += TEXT("\nSettings (Project Settings > Plugins > GameRebellion, saved in Config/DefaultGame.ini):\n");
		for (TFieldIterator<FProperty> It(UGameRebellionSettings::StaticClass(), EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			if (!It->HasAnyPropertyFlags(CPF_Config))
			{
				continue;
			}

			FString Tip = It->GetToolTipText().ToString();
			Tip.ReplaceInline(TEXT("\n"), TEXT(" "));
			Text += FString::Printf(TEXT("- %s %s%s\n"), *It->GetCPPType(), *It->GetName(), Tip.IsEmpty() ? TEXT("") : *(TEXT(" -- ") + Tip));
		}
		return Text;
	}

	FBridgeReply Call(const FString& Tool)
	{
		if (Tool == TEXT("unreal_status"))
		{
			return FBridgeReply::Result(Status());
		}
		if (Tool == TEXT("unreal_get_sdk_reference"))
		{
			return FBridgeReply::Result(SdkReference());
		}
		if (Tool == TEXT("unreal_compile"))
		{
			return StartCompile();
		}
		return FBridgeReply::Result(FString::Printf(TEXT("Unknown tool '%s'."), *Tool), true);
	}
}

FString GRMcpTools::HandleRequest(const FString& Line)
{
	TSharedPtr<FJsonObject> Request;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Line), Request) || !Request.IsValid())
	{
		return Serialize(0, FBridgeReply::Failure(TEXT("The request isn't JSON.")));
	}

	int32 Id = 0;
	FString Method;
	FString Name;
	FString JobId;
	Request->TryGetNumberField(TEXT("id"), Id);
	Request->TryGetStringField(TEXT("method"), Method);
	const TSharedPtr<FJsonObject>* Params = nullptr;
	if (Request->TryGetObjectField(TEXT("params"), Params) && Params && Params->IsValid())
	{
		(*Params)->TryGetStringField(TEXT("name"), Name);
		(*Params)->TryGetStringField(TEXT("jobId"), JobId);
	}

	if (Method == TEXT("ping"))
	{
		return Serialize(Id, FBridgeReply::Result(TEXT("pong")));
	}
	if (Method == TEXT("tools/call"))
	{
		return Serialize(Id, Call(Name));
	}
	if (Method == TEXT("job/get"))
	{
		return Serialize(Id, GetJob(JobId));
	}
	return Serialize(Id, FBridgeReply::Failure(FString::Printf(TEXT("Unknown method '%s'."), *Method)));
}

FString GRMcpTools::HelloReply()
{
	return Serialize(0, FBridgeReply::Result(FEngineVersion::Current().ToString(EVersionComponent::Patch)));
}

FString GRMcpTools::FailureReply(const FString& Error)
{
	return Serialize(0, FBridgeReply::Failure(Error));
}

FString GRMcpTools::CompileMethod()
{
#if PLATFORM_WINDOWS
	if (LiveCoding())
	{
		return TEXT("Live Coding");
	}
#endif
	return FModuleManager::Get().ModuleExists(TEXT("HotReload")) ? TEXT("Hot Reload (the editor's Compile button)") : FString();
}

bool GRMcpTools::IsCompiling()
{
	if (Running.IsSet())
	{
		return true;
	}
#if PLATFORM_WINDOWS
	if (ILiveCodingModule* Live = LiveCoding())
	{
		return Live->IsCompiling();
	}
#endif
	const IHotReloadInterface* Reload = IHotReloadInterface::GetPtr();
	return Reload && Reload->IsCurrentlyCompiling();
}

FString GRMcpTools::LastCompileSummary()
{
	return LastSummary.IsEmpty() ? TEXT("none in this editor session") : LastSummary;
}

#endif // GR_EDITOR_SUPPORTED
