#include "GameRebellionSubsystem.h"
#include "GameRebellionNativeLibrary.h"
#include "GameRebellionNative.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "GrEditorEventCapture.h"
#include "Misc/CoreDelegates.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CString.h"
#include "GenericPlatform/GenericPlatformMisc.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "GenericPlatform/GenericApplication.h"

#if PLATFORM_ANDROID
#include "Android/AndroidPlatformMisc.h"
// AndroidJavaEnv::GetJavaEnv/GetGameActivityThis and FJavaHelper, both in Core --
// no extra module dependency. Used for the one device fact UE does not expose
// (see GetDeviceName).
#include "Android/AndroidJavaEnv.h"
#endif
#if PLATFORM_IOS
#include <sys/utsname.h>
#endif

#include <cmath>

// Shorthand -- returns nullptr for empty FString, else UTF8 pointer.
// WARNING: the TCHAR_TO_UTF8 result is a temporary; only valid in the
// same statement.  For multi-arg native calls that is fine because each
// TCHAR_TO_UTF8 lives until the end of the full-expression.
#define GR_STR(s) ((s).IsEmpty() ? nullptr : TCHAR_TO_UTF8(*(s)))

// The arguments a Track call reports to the editor's Live events tab. Outside the
// editor nothing is built, so a game pays nothing for the capture.
#if WITH_EDITOR
#define GR_CAPTURE_FIELDS(...) TArray<TPair<FString, FString>>{ __VA_ARGS__ }
#else
#define GR_CAPTURE_FIELDS(...) TArray<TPair<FString, FString>>()
#endif

// UE has no FApp::GetProjectVersion(); the configured ProjectVersion lives in
// GeneralProjectSettings (DefaultGame.ini). Read it from GConfig.
static FString GetConfiguredProjectVersion()
{
	FString ProjectVersion;
	GConfig->GetString(
		TEXT("/Script/EngineSettings.GeneralProjectSettings"),
		TEXT("ProjectVersion"), ProjectVersion, GGameIni);
	return ProjectVersion;
}

// The store's build counter for this platform: Android versionCode, iOS
// CFBundleVersion. Both are packaging settings UE writes straight into the manifest
// and Info.plist, so reading them back from GConfig gives the same value the store
// sees -- and the same value the Unity SDK reports, which reads versionCode /
// CFBundleVersion through its native adapter. Without this the column held an engine
// build string in one SDK and a store counter in the other, so builds could not be
// grouped or ordered across the two.
//
// Android note: bStoreVersionOffsetArm64/x8664 shift the packaged versionCode per
// architecture; StoreVersion is the base value, which is what a per-build number
// should be.
static FString GetPlatformBuildNumber()
{
	if (GConfig == nullptr)
	{
		return FString();
	}

	FString BuildNumber;
#if PLATFORM_ANDROID
	GConfig->GetString(
		TEXT("/Script/AndroidRuntimeSettings.AndroidRuntimeSettings"),
		TEXT("StoreVersion"), BuildNumber, GEngineIni);
#elif PLATFORM_IOS
	GConfig->GetString(
		TEXT("/Script/IOSRuntimeSettings.IOSRuntimeSettings"),
		TEXT("BundleVersion"), BuildNumber, GEngineIni);
#endif
	return BuildNumber;
}

// FApp::GetBuildVersion() returns the engine branding string ("++UE5+Release-...")
// unless the project overrides BUILD_VERSION, so by itself it cannot identify a
// game build. Prefer the explicit setting, then the platform's own build counter,
// then a project-defined BUILD_VERSION, then ProjectVersion.
static FString GetConfiguredBuildNumber()
{
	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (Settings && !Settings->BuildNumber.IsEmpty())
	{
		return Settings->BuildNumber;
	}

	const FString PlatformBuildNumber = GetPlatformBuildNumber();
	if (!PlatformBuildNumber.IsEmpty())
	{
		return PlatformBuildNumber;
	}

	FString BuildVersion = FApp::GetBuildVersion();
	if (!BuildVersion.IsEmpty() && !BuildVersion.StartsWith(TEXT("++")))
	{
		return BuildVersion;
	}

	return GetConfiguredProjectVersion();
}

void UGameRebellionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	// Pre-1.0 builds gated this on bAutoTrackSession, which also disabled the core's
	// session tracking and with it every event. That setting never shipped in 1.0.0;
	// see PostInitProperties for the legacy-ini migration.
	if (Settings && Settings->bAutoInitialize && !Settings->ApiKey.IsEmpty())
	{
		InitSDK();
	}
	else
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameRebellion] Auto-init skipped (bAutoInitialize=%s, ApiKey %s) -- "
				 "Track* calls will silently fail until InitSDK() is called explicitly. "
				 "Configure Project Settings -> Plugins -> GameRebellion."),
			(Settings && Settings->bAutoInitialize) ? TEXT("true") : TEXT("false"),
			(Settings && !Settings->ApiKey.IsEmpty()) ? TEXT("set") : TEXT("empty"));
	}
}

void UGameRebellionSubsystem::Deinitialize()
{
	if (bInitialized)
	{
		ShutdownSDK(TEXT("subsystem_deinitialize"));
	}
	Super::Deinitialize();
}

int32 UGameRebellionSubsystem::InitSDK()
{
	if (!FGameRebellionNativeLibrary::IsLoaded())
	{
		UE_LOG(LogTemp, Error, TEXT("[GameRebellion] Native library not loaded"));
		RecordSdkEvent(TEXT("session_start"), GR_CAPTURE_FIELDS(), GR_ERR_INVALID_STATE,
			TEXT("The SDK didn't start: its native library isn't loaded."));
		return GR_ERR_INVALID_STATE;
	}

	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (!Settings || Settings->ApiKey.IsEmpty())
	{
		UE_LOG(LogTemp, Error, TEXT("[GameRebellion] ApiKey not configured"));
		RecordSdkEvent(TEXT("session_start"), GR_CAPTURE_FIELDS(), GR_ERR_INVALID_ARGS,
			TEXT("The SDK didn't start: there's no API key in Project Settings > Plugins > GameRebellion."));
		return GR_ERR_INVALID_ARGS;
	}

	FTCHARToUTF8 ApiKeyUtf8(*Settings->ApiKey);
	FString GameVer = GetConfiguredProjectVersion();
	FString BuildVer = GetConfiguredBuildNumber();
	FTCHARToUTF8 GameVerUtf8(*GameVer);
	FTCHARToUTF8 BuildVerUtf8(*BuildVer);

	GrConfig Cfg = {};
	Cfg.ApiKey           = ApiKeyUtf8.Get();
	Cfg.GameVersion      = GameVerUtf8.Get();
	Cfg.BuildNumber      = BuildVerUtf8.Get();
	Cfg.Environment      = static_cast<int32>(Settings->Environment);
	Cfg.BatchSizeBytes   = static_cast<uint32>(Settings->BatchSizeBytes);
	Cfg.BatchMaxEvents   = static_cast<uint32>(Settings->BatchMaxEvents);
	Cfg.FlushIntervalMs  = static_cast<uint32>(Settings->FlushIntervalMs);
	Cfg.EnableCompression = Settings->bEnableCompression ? 1 : 0;
	// Always 1, deliberately not a setting.
	//
	// In the core this now gates only session_start/session_stop emission (SdkEngine
	// keeps the SessionTracker, device provider, IP/geo fetch, memory sampler and health
	// monitor alive either way). It is pinned here regardless, for two reasons: the
	// prebuilt binaries in ThirdParty/ may predate that fix, where 0 meant "drop every
	// event, forever"; and suppressing session_start/session_stop is not a knob a game
	// needs. The struct field stays because GrConfig's layout is frozen.
	Cfg.AutoTrackSession  = 1;

	// Provide a writable directory for the durable pending-event cache, and push
	// platform/device info, BEFORE init. Both must be set before gr_initialize:
	// the cache dir is read when the SDK builds its pending-event store, and the
	// device-info override is read when the SDK builds the session_start event
	// (otherwise it falls back to the desktop provider and mislabels Android as "pc").
	// Before gr_initialize: the pipeline reads the policy when it builds the consent gate.
	// Null on a core older than the export (see the weak declaration in the loader), in
	// which case the opt-in model simply is not available -- say so rather than implying
	// the events are being held back.
	if (FGameRebellionNativeLibrary::SetConsentPolicy)
	{
		FGameRebellionNativeLibrary::SetConsentPolicy(Settings->bRequireConsent ? 1 : 0);
	}
	else if (Settings->bRequireConsent)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[GameRebellion] bRequireConsent is ON but this native core predates "
				 "gr_set_consent_policy -- events will TRANSMIT without consent. Update the "
				 "binaries in ThirdParty/GameRebellionCore/ before shipping an opt-in build."));
	}

	if (FGameRebellionNativeLibrary::SetDataDir)
	{
		// The SDK .so writes via libc, not UE's IFileManager, so it needs a real
		// absolute OS path. FPaths::ProjectSavedDir() is a staged *relative* path
		// (../../../<Project>/Saved) that resolves to a read-only location (/...) when
		// passed to a non-UE writer on Android. ConvertToAbsolutePathForExternalAppForWrite
		// maps it to the writable sandbox dir (external files dir on Android).
		const FString DataDir = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*FPaths::ProjectSavedDir());
		FGameRebellionNativeLibrary::SetDataDir(GR_STR(DataDir));
		UE_LOG(LogTemp, Log, TEXT("[GameRebellion] Data dir: %s"), *DataDir);
	}
	SendDeviceInfo();
	SendIdentifiers();

	int32 Result = FGameRebellionNativeLibrary::Initialize(&Cfg);
	if (Result == GR_OK)
	{
		bInitialized = true;
		BindLifecycleDelegates();
		StartLogDrain();
		StartMetricsCollection();
		UE_LOG(LogTemp, Log, TEXT("[GameRebellion] SDK initialized"));
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("[GameRebellion] Init failed (%d)"), Result);
	}

	RecordSdkEvent(TEXT("session_start"), GR_CAPTURE_FIELDS(
		{ TEXT("Environment"), StaticEnum<EGrEnvironment>()->GetNameStringByValue(static_cast<int64>(Settings->Environment)) },
		{ TEXT("ApiKey"), TEXT("\u2026") + Settings->ApiKey.Right(4) },
		{ TEXT("GameVersion"), GameVer },
		{ TEXT("BuildNumber"), BuildVer }), Result);
	return Result;
}

int32 UGameRebellionSubsystem::ShutdownSDK(const FString& EndReason)
{
	StopMetricsCollection();
	StopLogDrain();
	DrainNativeLogsOnce(); // capture anything emitted during shutdown/final flush
	UnbindLifecycleDelegates();
	int32 Result = GR_ERR_INVALID_STATE;
	if (FGameRebellionNativeLibrary::Shutdown)
	{
		Result = FGameRebellionNativeLibrary::Shutdown(GR_STR(EndReason));
	}
	bInitialized = false;
	RecordSdkEvent(TEXT("session_stop"), GR_CAPTURE_FIELDS({ TEXT("Reason"), EndReason }), Result);
	return Result;
}

int32 UGameRebellionSubsystem::SetConsent(bool bGranted)
{
	// false used to send 0 (GR_CONSENT_UNKNOWN), which reads as "not asked yet", not
	// as a refusal. A bool answer is a settled answer, so map it to Denied.
	return SetConsentState(bGranted ? EGrConsent::Granted : EGrConsent::Denied);
}

int32 UGameRebellionSubsystem::SetConsentState(EGrConsent Consent)
{
	if (!FGameRebellionNativeLibrary::SetConsent) return GR_ERR_INVALID_STATE;

	const EGrConsent Previous = LastConsent;
	LastConsent = Consent;

	const int32 Result = FGameRebellionNativeLibrary::SetConsent(static_cast<int32>(Consent));

	// Identifiers were pushed once at InitSDK, before the player could have answered.
	// Re-push whenever the answer changes: a later grant has to deliver the identifiers
	// that init skipped or withheld, and a later refusal has to clear the ones it sent.
	if (bInitialized && Result == GR_OK && Previous != Consent)
	{
		SendIdentifiers();
	}

	RecordSdkEvent(TEXT("consent"), GR_CAPTURE_FIELDS(
		{ TEXT("Consent"), StaticEnum<EGrConsent>()->GetNameStringByValue(static_cast<int64>(Consent)) }), Result);
	return Result;
}

int32 UGameRebellionSubsystem::SetPaused(bool bPaused)
{
	if (!FGameRebellionNativeLibrary::SetPaused) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::SetPaused(bPaused ? 1 : 0);
}

int32 UGameRebellionSubsystem::SetNetworkOnline(bool bOnline)
{
	if (!FGameRebellionNativeLibrary::SetNetworkOnline) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::SetNetworkOnline(bOnline ? 1 : 0);
}

int32 UGameRebellionSubsystem::Flush()
{
	if (!FGameRebellionNativeLibrary::Flush) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::Flush();
}

int32 UGameRebellionSubsystem::GetState() const
{
	if (!FGameRebellionNativeLibrary::GetState) return GR_STATE_UNINITIALIZED;
	return FGameRebellionNativeLibrary::GetState();
}

FString UGameRebellionSubsystem::GetLastError() const
{
	if (!FGameRebellionNativeLibrary::GrGetLastError) return TEXT("Library not loaded");
	char Buf[4096] = {};
	FGameRebellionNativeLibrary::GrGetLastError(Buf, sizeof(Buf));
	return FString(UTF8_TO_TCHAR(Buf));
}

FString UGameRebellionSubsystem::DrainLogs() const
{
	if (!FGameRebellionNativeLibrary::DrainLogs) return FString();
	char Buf[16384] = {};
	FGameRebellionNativeLibrary::DrainLogs(Buf, sizeof(Buf));
	return FString(UTF8_TO_TCHAR(Buf));
}

int32 UGameRebellionSubsystem::TrackJson(const FString& EventName, const FString& JsonPayload)
{
	if (!FGameRebellionNativeLibrary::TrackJson)
	{
		return FinishTrack(*EventName, GR_CAPTURE_FIELDS({ TEXT("Json"), JsonPayload }), GR_ERR_INVALID_STATE);
	}
	if (!bInitialized)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameRebellion] TrackJson called before SDK init completed -- event will be dropped."));
	}
	return FinishTrack(*EventName, GR_CAPTURE_FIELDS({ TEXT("Json"), JsonPayload }),
		FGameRebellionNativeLibrary::TrackJson(GR_STR(EventName), GR_STR(JsonPayload)));
}

int32 UGameRebellionSubsystem::TrackLog(const FString& Type, const FString& Category,
	const FString& Message, const FString& Description)
{
	TArray<TPair<FString, FString>> Fields = GR_CAPTURE_FIELDS({ TEXT("Type"), Type }, { TEXT("Category"), Category }, { TEXT("Message"), Message }, { TEXT("Description"), Description });
	if (!FGameRebellionNativeLibrary::TrackLog) return FinishTrack(TEXT("Log"), MoveTemp(Fields), GR_ERR_INVALID_STATE);
	return FinishTrack(TEXT("Log"), MoveTemp(Fields), FGameRebellionNativeLibrary::TrackLog(
		GR_STR(Type), GR_STR(Category), GR_STR(Message), GR_STR(Description),
		nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
		std::nan(""), nullptr, -1));
}

int32 UGameRebellionSubsystem::TrackProgression(const FString& Type, const FString& Status,
	const FString& Progression01, const FString& Progression02, const FString& Progression03)
{
	TArray<TPair<FString, FString>> Fields = GR_CAPTURE_FIELDS({ TEXT("Type"), Type }, { TEXT("Status"), Status },
		{ TEXT("Progression01"), Progression01 }, { TEXT("Progression02"), Progression02 }, { TEXT("Progression03"), Progression03 });
	if (!FGameRebellionNativeLibrary::TrackProgression) return FinishTrack(TEXT("Progression"), MoveTemp(Fields), GR_ERR_INVALID_STATE);
	return FinishTrack(TEXT("Progression"), MoveTemp(Fields), FGameRebellionNativeLibrary::TrackProgression(
		GR_STR(Type), GR_STR(Status),
		GR_STR(Progression01), GR_STR(Progression02), GR_STR(Progression03),
		nullptr,
		std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		std::nan(""), std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		-1, std::nan(""), std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		nullptr, std::nan(""), -1));
}

int32 UGameRebellionSubsystem::TrackLevelUp(double Level)
{
	TArray<TPair<FString, FString>> Fields = GR_CAPTURE_FIELDS({ TEXT("Level"), FString::SanitizeFloat(Level, 0) });
	if (!FGameRebellionNativeLibrary::TrackLevelUp) return FinishTrack(TEXT("LevelUp"), MoveTemp(Fields), GR_ERR_INVALID_STATE);
	return FinishTrack(TEXT("LevelUp"), MoveTemp(Fields), FGameRebellionNativeLibrary::TrackLevelUp(Level));
}

int32 UGameRebellionSubsystem::TrackAchievement(const FString& Id)
{
	TArray<TPair<FString, FString>> Fields = GR_CAPTURE_FIELDS({ TEXT("Id"), Id });
	if (!FGameRebellionNativeLibrary::TrackAchievement) return FinishTrack(TEXT("Achievement"), MoveTemp(Fields), GR_ERR_INVALID_STATE);
	return FinishTrack(TEXT("Achievement"), MoveTemp(Fields), FGameRebellionNativeLibrary::TrackAchievement(GR_STR(Id)));
}

int32 UGameRebellionSubsystem::TrackTransaction(double Amount, const FString& Currency,
	const FString& Type, const FString& Description)
{
	TArray<TPair<FString, FString>> Fields = GR_CAPTURE_FIELDS({ TEXT("Amount"), FString::SanitizeFloat(Amount) }, { TEXT("Currency"), Currency }, { TEXT("Type"), Type }, { TEXT("Description"), Description });
	if (!FGameRebellionNativeLibrary::TrackTransaction) return FinishTrack(TEXT("Transaction"), MoveTemp(Fields), GR_ERR_INVALID_STATE);
	return FinishTrack(TEXT("Transaction"), MoveTemp(Fields), FGameRebellionNativeLibrary::TrackTransaction(
		Amount, GR_STR(Currency), GR_STR(Type), GR_STR(Description),
		nullptr, std::nan(""), nullptr, nullptr, nullptr));
}

#if WITH_EDITOR
namespace
{
	/** The PIE instance a game instance plays in: 0 for the first, higher with several players. */
	int32 PieInstanceOf(const UGameInstance* GameInstance)
	{
		const FWorldContext* Context = GameInstance ? GameInstance->GetWorldContext() : nullptr;
		return Context ? Context->PIEInstance : -1;
	}
}
#endif

void UGameRebellionSubsystem::RecordSdkEvent(const TCHAR* Name, TArray<TPair<FString, FString>>&& Fields, int32 Result, const TCHAR* Problem) const
{
#if WITH_EDITOR
	FGrCapturedEvent Event;
	Event.Name = Name;
	Event.bFromSdk = true;
	Event.Result = Result;
	for (TPair<FString, FString>& Field : Fields)
	{
		if (!Field.Value.IsEmpty())
		{
			Event.Fields.Add(MoveTemp(Field));
		}
	}
	Event.PieInstance = PieInstanceOf(GetGameInstance());
	Event.Problem = Problem ? FString(Problem)
		: Result != GR_OK ? FString::Printf(TEXT("The SDK returned code %d."), Result)
		: FString();
	FGrEditorEventCapture::Record(MoveTemp(Event));
#endif
}

int32 UGameRebellionSubsystem::FinishTrack(const TCHAR* Name, TArray<TPair<FString, FString>>&& Fields, int32 Result) const
{
#if WITH_EDITOR
	FGrCapturedEvent Event;
	Event.Name = Name;
	Event.Result = Result;
	for (TPair<FString, FString>& Field : Fields)
	{
		if (!Field.Value.IsEmpty())
		{
			Event.Fields.Add(MoveTemp(Field));
		}
	}

	Event.PieInstance = PieInstanceOf(GetGameInstance());

	if (!bInitialized)
	{
		Event.Problem = TEXT("Dropped: the SDK isn't initialized (no API key, Auto Initialize off, or InitSDK() not called yet).");
	}
	else if (Result != GR_OK)
	{
		const TCHAR* Meaning = Result == GR_ERR_INVALID_ARGS ? TEXT("invalid arguments")
			: Result == GR_ERR_INVALID_STATE ? TEXT("the SDK isn't ready")
			: TEXT("an SDK error");
		Event.Problem = FString::Printf(TEXT("The SDK rejected it (code %d: %s)."), Result, Meaning);
	}
	else if (LastConsent == EGrConsent::Denied)
	{
		Event.Note = TEXT("Not sent: the player declined consent (SetConsentState Denied).");
	}
	else if (LastConsent == EGrConsent::Unknown && GetDefault<UGameRebellionSettings>()->bRequireConsent)
	{
		Event.Note = TEXT("Held until the player grants consent (Require Consent is on).");
	}

	FGrEditorEventCapture::Record(MoveTemp(Event));
#endif
	return Result;
}

int32 UGameRebellionSubsystem::RecordFrame(double Fps)
{
	if (!FGameRebellionNativeLibrary::RecordFrame) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::RecordFrame(Fps);
}

int32 UGameRebellionSubsystem::RecordMemory(double MemoryMB)
{
	if (!FGameRebellionNativeLibrary::RecordMemory) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::RecordMemory(MemoryMB);
}

// ── Native SDK log draining (diagnostics) ──

void UGameRebellionSubsystem::StartLogDrain()
{
	if (LogDrainTickerHandle.IsValid())
	{
		return;
	}
	// Drain every 3s on the game thread. The native call is a cheap buffer copy.
	LogDrainTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UGameRebellionSubsystem::TickLogDrain), 3.0f);
}

void UGameRebellionSubsystem::StopLogDrain()
{
	if (LogDrainTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(LogDrainTickerHandle);
		LogDrainTickerHandle.Reset();
	}
}

bool UGameRebellionSubsystem::TickLogDrain(float /*DeltaTime*/)
{
	DrainNativeLogsOnce();
	return true; // keep ticking
}

void UGameRebellionSubsystem::DrainNativeLogsOnce()
{
	if (!FGameRebellionNativeLibrary::DrainLogs)
	{
		return;
	}
	const FString Logs = DrainLogs();
	if (Logs.IsEmpty())
	{
		return;
	}
	TArray<FString> Lines;
	Logs.ParseIntoArrayLines(Lines);
	for (const FString& Line : Lines)
	{
		if (!Line.IsEmpty())
		{
			UE_LOG(LogTemp, Log, TEXT("[GameRebellion][sdk] %s"), *Line);
		}
	}
}

// ── Lifecycle delegates ──

void UGameRebellionSubsystem::BindLifecycleDelegates()
{
	DeactivateHandle = FCoreDelegates::ApplicationWillDeactivateDelegate
		.AddUObject(this, &UGameRebellionSubsystem::OnAppWillDeactivate);
	ReactivateHandle = FCoreDelegates::ApplicationHasReactivatedDelegate
		.AddUObject(this, &UGameRebellionSubsystem::OnAppHasReactivated);
	TerminateHandle = FCoreDelegates::GetApplicationWillTerminateDelegate()
		.AddUObject(this, &UGameRebellionSubsystem::OnAppWillTerminate);
}

void UGameRebellionSubsystem::UnbindLifecycleDelegates()
{
	FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
	FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(ReactivateHandle);
	FCoreDelegates::GetApplicationWillTerminateDelegate().Remove(TerminateHandle);
}

void UGameRebellionSubsystem::OnAppWillDeactivate()
{
	if (bInitialized && FGameRebellionNativeLibrary::SetPaused)
	{
		FGameRebellionNativeLibrary::SetPaused(1);
	}
}

void UGameRebellionSubsystem::OnAppHasReactivated()
{
	if (bInitialized && FGameRebellionNativeLibrary::SetPaused)
	{
		FGameRebellionNativeLibrary::SetPaused(0);
	}
}

void UGameRebellionSubsystem::OnAppWillTerminate()
{
	if (bInitialized)
	{
		ShutdownSDK(TEXT("app_terminate"));
	}
}

// ── Device info ──

namespace GameRebellionHostInfo
{
	/// Hardware make and model, mobile only. UE does not override
	/// GetDeviceMakeAndModel() on Android or iOS, so it falls through to the generic
	/// implementation and composes a CPU string ("Qualcomm|SM8350") instead of the
	/// device. Desktop is deliberately left unset: the SDK reads the DMI/registry/
	/// sysctl model itself, so Unity and Unreal report the same string for one machine.
	static FString GetHardwareModel()
	{
#if PLATFORM_ANDROID
		const FString Make = FAndroidMisc::GetDeviceMake();
		const FString Model = FAndroidMisc::GetDeviceModel();
		if (Make.IsEmpty()) return Model;
		if (Model.IsEmpty()) return Make;
		return Make + TEXT(" ") + Model;
#elif PLATFORM_IOS
		// "iPhone14,3" -- identical to what the Unity SDK reports via uname().machine.
		utsname SystemInfo;
		if (uname(&SystemInfo) == 0)
		{
			return FString(UTF8_TO_TCHAR(SystemInfo.machine));
		}
		return FString();
#else
		return FString();
#endif
	}

	/// OS version string, formatted exactly as the Unity SDK's native adapters format
	/// it -- "Android 14 (API 34)" and "iOS 18.1" -- so the same device reads the same
	/// in both SDKs. Desktop returns empty: the SDK formats it there itself
	/// ("macOS 26.6.2 (arm64)"), which is again identical for both engines.
	static FString GetOsVersion()
	{
#if PLATFORM_ANDROID
		FString Label;
		FString SubVersion;
		FPlatformMisc::GetOSVersions(Label, SubVersion);          // "Android", "14"
		const int32 ApiLevel = FAndroidMisc::GetAndroidBuildVersion();
		if (!SubVersion.IsEmpty() && ApiLevel > 0)
		{
			return FString::Printf(TEXT("Android %s (API %d)"), *SubVersion, ApiLevel);
		}
		return SubVersion.IsEmpty() ? FString() : TEXT("Android ") + SubVersion;
#elif PLATFORM_IOS
		const FString Version = FPlatformMisc::GetOSVersion();    // "18.1"
		return Version.IsEmpty() ? FString() : TEXT("iOS ") + Version;
#else
		return FString();
#endif
	}

#if PLATFORM_ANDROID
	/// Battery charge, 0-100, read from BatteryManager. -1 when unavailable.
	///
	/// Android does NOT go through FPlatformMisc::GetBatteryLevel(), because on
	/// Android that function cannot return anything but zero:
	///
	///   FAndroidMisc::GetBatteryLevel() returns CurrentBatteryState.Level, a static
	///   zero-initialised struct in AndroidPlatformMisc.cpp. Its only writer is the
	///   JNI callback Java_com_epicgames_unreal_BatteryReceiver_dispatchEvent, which
	///   fires from BatteryReceiver.java -- whose startReceiver() is never called by
	///   the engine. Nothing in Engine/Build/Android or UnrealBuildTool references
	///   the class outside its own file, in 5.5 or 5.8: the receiver is dead code.
	///   (And if it were registered, startReceiver seeds state from
	///   activity.getIntent() -- the launch intent -- rather than the sticky
	///   broadcast registerReceiver returns, so the initial value would be empty
	///   anyway.)
	///
	/// So the engine reported a flat 0% for a phone at 87% while the Unity SDK, which
	/// reads BatteryManager through its Java adapter, reported the real charge on the
	/// same handset. This is that same read, done in plain JNI:
	/// registerReceiver(null, ACTION_BATTERY_CHANGED) returns the current sticky
	/// broadcast immediately without registering anything (so there is nothing to
	/// unregister), and EXTRA_LEVEL/EXTRA_SCALE carry the charge.
	///
	/// Same rules as the device-name read below: plain JNI on system classes, every
	/// failure path returns "unavailable", exceptions cleared rather than routed
	/// through AndroidJavaEnv::CheckJavaException(), which asserts.
	static int32 ReadAndroidBatteryPercent()
	{
		JNIEnv* Env = AndroidJavaEnv::GetJavaEnv();
		jobject Activity = AndroidJavaEnv::GetGameActivityThis();
		if (Env == nullptr || Activity == nullptr)
		{
			return -1;
		}

		int32 Percent = -1;

		jclass ActivityClass = Env->GetObjectClass(Activity);
		jclass FilterClass   = Env->FindClass("android/content/IntentFilter");
		jclass IntentClass   = Env->FindClass("android/content/Intent");

		if (ActivityClass != nullptr && FilterClass != nullptr && IntentClass != nullptr)
		{
			jmethodID FilterCtor = Env->GetMethodID(
				FilterClass, "<init>", "(Ljava/lang/String;)V");
			jmethodID RegisterReceiver = Env->GetMethodID(
				ActivityClass, "registerReceiver",
				"(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)"
				"Landroid/content/Intent;");
			jmethodID GetIntExtra = Env->GetMethodID(
				IntentClass, "getIntExtra", "(Ljava/lang/String;I)I");

			if (FilterCtor != nullptr && RegisterReceiver != nullptr && GetIntExtra != nullptr)
			{
				jstring Action = Env->NewStringUTF("android.intent.action.BATTERY_CHANGED");
				jobject Filter = Env->NewObject(FilterClass, FilterCtor, Action);

				// A null receiver means "just hand me the current sticky broadcast".
				// ACTION_BATTERY_CHANGED is a protected system broadcast, so this needs
				// no RECEIVER_EXPORTED flag even on API 34+; the Unity SDK's Java
				// adapter makes the identical call and works on Android 15.
				jobject BatteryIntent = (Filter != nullptr)
					? Env->CallObjectMethod(Activity, RegisterReceiver, nullptr, Filter)
					: nullptr;

				if (Env->ExceptionCheck())
				{
					Env->ExceptionClear();
				}
				else if (BatteryIntent != nullptr)
				{
					jstring LevelKey = Env->NewStringUTF("level");
					jstring ScaleKey = Env->NewStringUTF("scale");

					const jint Level = Env->CallIntMethod(BatteryIntent, GetIntExtra, LevelKey, -1);
					const jint Scale = Env->CallIntMethod(BatteryIntent, GetIntExtra, ScaleKey, -1);

					if (Env->ExceptionCheck())
					{
						Env->ExceptionClear();
					}
					else if (Level >= 0 && Scale > 0)
					{
						Percent = static_cast<int32>((Level * 100) / Scale);
					}

					if (LevelKey != nullptr) Env->DeleteLocalRef(LevelKey);
					if (ScaleKey != nullptr) Env->DeleteLocalRef(ScaleKey);
				}

				if (BatteryIntent != nullptr) Env->DeleteLocalRef(BatteryIntent);
				if (Filter != nullptr)        Env->DeleteLocalRef(Filter);
				if (Action != nullptr)        Env->DeleteLocalRef(Action);
			}
		}

		if (Env->ExceptionCheck())
		{
			Env->ExceptionClear();
		}
		if (IntentClass != nullptr)   Env->DeleteLocalRef(IntentClass);
		if (FilterClass != nullptr)   Env->DeleteLocalRef(FilterClass);
		if (ActivityClass != nullptr) Env->DeleteLocalRef(ActivityClass);

		return Percent;
	}
#endif

	/// Charge as a percentage, 0-100 -- the SDK-wide scale, matching what the core's
	/// own providers report on every platform (PAYLOAD_FIELDS.md). NaN means unknown,
	/// which the SDK reads as "not supplied" and leaves the field off the payload.
	///
	/// Android reads BatteryManager directly (see above). Everywhere else
	/// FPlatformMisc::GetBatteryLevel() is already 0-100 and passes through unscaled;
	/// it is implemented only on Android and iOS -- on iOS IOSAppDelegate enables
	/// battery monitoring and keeps the value current -- and returns -1 on desktop,
	/// where the SDK reads the battery itself.
	///
	/// The zero rejection applies only to the engine path, where a zero cannot be
	/// told apart from an unpopulated cache. The Android read has no such ambiguity:
	/// its zero comes from EXTRA_LEVEL and is a real, if brief, reading.
	static double GetBatteryPercent()
	{
#if PLATFORM_ANDROID
		const int32 Percent = ReadAndroidBatteryPercent();
		if (Percent < 0 || Percent > 100)
		{
			return std::nan("");
		}
		return static_cast<double>(Percent);
#else
		const int32 Level = FPlatformMisc::GetBatteryLevel();
		if (Level <= 0 || Level > 100)
		{
			return std::nan("");
		}
		return static_cast<double>(Level);
#endif
	}

	static FString GetConnectionType()
	{
		switch (FPlatformMisc::GetNetworkConnectionType())
		{
		case ENetworkConnectionType::WiFi:         return TEXT("wifi");
		case ENetworkConnectionType::Cell:         return TEXT("cellular");
		case ENetworkConnectionType::Ethernet:     return TEXT("ethernet");
		case ENetworkConnectionType::Bluetooth:    return TEXT("bluetooth");
		case ENetworkConnectionType::WiMAX:        return TEXT("wimax");
		case ENetworkConnectionType::None:
		case ENetworkConnectionType::AirplaneMode: return TEXT("none");
		default:
			// Unknown (every desktop platform) -- leave unset so the SDK's own
			// interface probe answers instead.
			return FString();
		}
	}

	/// The device's screen, not the size the game renders at.
	///
	/// FDisplayMetrics is the wrong source on Android: RebuildDisplayMetrics() there
	/// returns FAndroidWindow::GetScreenRect(), which is the surface size *after*
	/// r.MobileContentScaleFactor -- and CSF is a multiplier of 1280x720, which the
	/// stock Android device profiles set to 1.0. A 1080x2340 phone therefore reports
	/// 592x1280 (1280 long edge, aspect-corrected, floored to a multiple of 8): a
	/// graphics setting dressed up as a device fact, and nothing like the 1080x2340
	/// the Unity SDK reports for the same phone (DisplayMetrics.getRealMetrics).
	///
	/// GameActivity publishes the real display size as the config-rule variables
	/// screenWidth/screenHeight, so read those first. They come from
	/// Display.getRealSize() when fullscreen-immersive packaging is on (the UE
	/// default, bFullScreen=True) and from Display.getSize() -- the display minus the
	/// system bars -- when it is off. Either is the display; neither moves with the
	/// render scale.
	///
	/// iOS keeps FDisplayMetrics: the view frame times contentScaleFactor, which is
	/// the panel in pixels at the default CSF of 0 (= native scale). A device profile
	/// that lowers r.MobileContentScaleFactor shrinks it the same way Android's does,
	/// which would need a UIScreen read the plugin has no ObjC++ adapter for.
	static FString GetScreenResolution()
	{
#if PLATFORM_ANDROID
		const FString* const WidthVar  = FAndroidMisc::GetConfigRulesVariable(TEXT("screenWidth"));
		const FString* const HeightVar = FAndroidMisc::GetConfigRulesVariable(TEXT("screenHeight"));
		if (WidthVar != nullptr && HeightVar != nullptr)
		{
			const int32 DisplayWidth  = FCString::Atoi(**WidthVar);
			const int32 DisplayHeight = FCString::Atoi(**HeightVar);
			if (DisplayWidth > 0 && DisplayHeight > 0)
			{
				return FString::Printf(TEXT("%dx%d"), DisplayWidth, DisplayHeight);
			}
		}
		// No config rules (they are parsed before native init, so this should not
		// happen) -- fall through and report the render surface rather than nothing.
#endif
		FDisplayMetrics Metrics;
		FDisplayMetrics::RebuildDisplayMetrics(Metrics);
		if (Metrics.PrimaryDisplayWidth <= 0 || Metrics.PrimaryDisplayHeight <= 0)
		{
			return FString();
		}
		return FString::Printf(TEXT("%dx%d"), Metrics.PrimaryDisplayWidth, Metrics.PrimaryDisplayHeight);
	}

	static double GetFreeStorageMB(const FString& Path)
	{
		uint64 TotalBytes = 0;
		uint64 FreeBytes = 0;
		if (Path.IsEmpty() || !FPlatformMisc::GetDiskTotalAndFreeSpace(Path, TotalBytes, FreeBytes))
		{
			return std::nan("");
		}
		return static_cast<double>(FreeBytes) / (1024.0 * 1024.0);
	}

#if PLATFORM_ANDROID
	/// Settings.Global.DEVICE_NAME -- the name the user gave the phone ("Dmytro's
	/// Pixel"), which is what the Unity SDK reports for computer_name on Android
	/// through its Java adapter (GRAndroidNativeAdapter.getDeviceName). This mirrors
	/// that read, including the pre-API-25 bluetooth-name fallback, so one phone
	/// reads the same in both SDKs; without it computer_name was simply missing from
	/// every Unreal Android session.
	///
	/// Deliberately plain JNI: the plugin ships no Java, no AAR and no UPL Java
	/// additions (see GameRebellion_APL.xml), and both classes here are system
	/// classes the bootstrap loader finds, so FindClass works without the engine's
	/// class loader. Exceptions are cleared rather than routed through
	/// AndroidJavaEnv::CheckJavaException(), which asserts.
	///
	/// Every failure path returns empty, which reaches the SDK as "not supplied".
	static FString ReadAndroidSetting(const char* SettingsClassName, const char* SettingKey)
	{
		JNIEnv* Env = AndroidJavaEnv::GetJavaEnv();
		jobject Activity = AndroidJavaEnv::GetGameActivityThis();
		if (Env == nullptr || Activity == nullptr)
		{
			return FString();
		}

		FString Result;

		jclass ActivityClass = Env->GetObjectClass(Activity);
		jclass SettingsClass = Env->FindClass(SettingsClassName);
		if (ActivityClass != nullptr && SettingsClass != nullptr)
		{
			jmethodID GetContentResolver = Env->GetMethodID(
				ActivityClass, "getContentResolver", "()Landroid/content/ContentResolver;");
			jmethodID GetSetting = Env->GetStaticMethodID(
				SettingsClass, "getString",
				"(Landroid/content/ContentResolver;Ljava/lang/String;)Ljava/lang/String;");

			if (GetContentResolver != nullptr && GetSetting != nullptr)
			{
				jobject Resolver = Env->CallObjectMethod(Activity, GetContentResolver);
				if (!Env->ExceptionCheck() && Resolver != nullptr)
				{
					jstring Key = Env->NewStringUTF(SettingKey);
					jstring Value = static_cast<jstring>(
						Env->CallStaticObjectMethod(SettingsClass, GetSetting, Resolver, Key));

					if (Env->ExceptionCheck())
					{
						Env->ExceptionClear();
					}
					else
					{
						// FStringFromLocalRef is null-safe and releases the ref.
						Result = FJavaHelper::FStringFromLocalRef(Env, Value);
					}

					if (Key != nullptr) Env->DeleteLocalRef(Key);
				}
				if (Resolver != nullptr) Env->DeleteLocalRef(Resolver);
			}
		}

		// A failed FindClass/GetMethodID leaves an exception pending; clear it before
		// handing control back to Java-adjacent engine code.
		if (Env->ExceptionCheck())
		{
			Env->ExceptionClear();
		}
		if (SettingsClass != nullptr) Env->DeleteLocalRef(SettingsClass);
		if (ActivityClass != nullptr) Env->DeleteLocalRef(ActivityClass);

		return Result.TrimStartAndEnd();
	}
#endif

	/// The device's own name. Desktop is left to the SDK (it reads the machine name,
	/// via scutil on macOS).
	static FString GetDeviceName()
	{
#if PLATFORM_IOS
		FString Name = FPlatformProcess::ComputerName();   // gethostname()
		Name.RemoveFromEnd(TEXT(".local"));
		return Name;
#elif PLATFORM_ANDROID
		FString Name = ReadAndroidSetting("android/provider/Settings$Global", "device_name");
		if (Name.IsEmpty())
		{
			Name = ReadAndroidSetting("android/provider/Settings$Secure", "bluetooth_name");
		}
		return Name;
#else
		return FString();
#endif
	}

	// app_install_time / app_update_time are deliberately NOT pushed from here.
	//
	// The plugin no longer formats timestamps at all. It used to hand-format these two
	// to match the core's IClock.Iso8601 pattern ("...fff+00:00" rather than
	// FDateTime::ToIso8601()'s equally valid "...Z"), because two notations in one
	// column is a parsing problem for whoever reads it. With the core resolving them,
	// there is one formatter again and no copy to keep in step.
	//
	// This used to stat the writable app directory on mobile and call its creation
	// time the install time. That directory is created on first launch rather than at
	// install, and "clear data" recreates it, so the value was really a first-launch
	// timestamp -- while the Unity SDK reported PackageManager.firstInstallTime for
	// the same phone. Two engines, two meanings, one column.
	//
	// The core resolves both fields instead: the real install date wherever a platform
	// exposes one, and otherwise a first-launch timestamp it records once and persists
	// beside the device id (Adapters/FirstLaunch.cs). That is the same value this used
	// to compute, resolved in one place for both engines and both platforms, and it no
	// longer needs FPlatformProcess::ExecutablePath() -- which is a hard Fatal on
	// Android and had to be #if'd out.
}

void UGameRebellionSubsystem::SendDeviceInfo()
{
	if (!FGameRebellionNativeLibrary::SetDeviceInfo) return;

	// Map UE platform names to the SDK's canonical vocabulary ("android"/"ios"/"pc").
	// The NativeAOT build runs as linux-bionic and would otherwise self-detect as a
	// Linux PC, mislabeling mobile events.
	FString Platform;
	{
		const FString UePlatform = FPlatformProperties::PlatformName();
		if (UePlatform.Equals(TEXT("Android"), ESearchCase::IgnoreCase))      Platform = TEXT("android");
		else if (UePlatform.Equals(TEXT("IOS"), ESearchCase::IgnoreCase))     Platform = TEXT("ios");
		else                                                                  Platform = TEXT("pc");
	}
	// Everything below is either engine-only knowledge or a platform value the SDK
	// cannot read for itself. Anything left empty is sent as null, which the SDK reads
	// as "not supplied" and fills from its own platform provider -- so on desktop the
	// storage/connection/local-IP/app-timestamp fields come from the SDK, and both
	// engines report the same values on the same machine.
	const FString DataDir = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*FPaths::ProjectSavedDir());

	FString DeviceModel  = GameRebellionHostInfo::GetHardwareModel();
	FString OsVersion    = GameRebellionHostInfo::GetOsVersion();
	FString GameVersion  = GetConfiguredProjectVersion();
	FString BuildNumber  = GetConfiguredBuildNumber();
	FString ComputerName = GameRebellionHostInfo::GetDeviceName();
	FString ScreenRes    = GameRebellionHostInfo::GetScreenResolution();
	FString ConnType     = GameRebellionHostInfo::GetConnectionType();

	FTCHARToUTF8 PlatformU(*Platform);
	FTCHARToUTF8 ModelU(*DeviceModel);
	FTCHARToUTF8 OsU(*OsVersion);
	FTCHARToUTF8 GameVerU(*GameVersion);
	FTCHARToUTF8 BuildU(*BuildNumber);
	FTCHARToUTF8 CompU(*ComputerName);
	FTCHARToUTF8 ScreenU(*ScreenRes);
	FTCHARToUTF8 ConnU(*ConnType);

	GrDeviceInfo Info = {};
	Info.Platform        = PlatformU.Get();
	Info.DeviceModel     = DeviceModel.IsEmpty() ? nullptr : ModelU.Get();
	Info.OsVersion       = OsVersion.IsEmpty() ? nullptr : OsU.Get();
	Info.GameVersion     = GameVersion.IsEmpty() ? nullptr : GameVerU.Get();
	Info.BuildNumber     = BuildNumber.IsEmpty() ? nullptr : BuildU.Get();
	// Left null on every platform: the SDK resolves the app timestamps -- see the note
	// where GetAppTimes used to live.
	Info.AppInstallTime  = nullptr;
	Info.AppUpdateTime   = nullptr;
	Info.BatteryLevel    = GameRebellionHostInfo::GetBatteryPercent();
	Info.FreeStorageMB   = GameRebellionHostInfo::GetFreeStorageMB(DataDir);
	// Memory is sampled by the SDK on its own cadence (a value pushed here would be a
	// snapshot from init and would never move). iOS is the exception -- see TickMetrics.
	Info.MemoryUsageMB   = std::nan("");
	// Deliberately not set: the SDK owns the device id. FPlatformMisc::GetDeviceId()
	// is empty on every desktop platform (only iOS/Android override it), and an empty
	// string here used to ship as "device_id": "". The platform identifiers it does
	// provide go through SendIdentifiers() instead, and the SDK derives its own id.
	Info.DeviceId        = nullptr;
	Info.Timezone        = nullptr;
	Info.ScreenResolution = ScreenRes.IsEmpty() ? nullptr : ScreenU.Get();
	Info.ConnectionType  = ConnType.IsEmpty() ? nullptr : ConnU.Get();
	Info.LocalIp         = nullptr;
	Info.ComputerName    = ComputerName.IsEmpty() ? nullptr : CompU.Get();

	FGameRebellionNativeLibrary::SetDeviceInfo(&Info);
}

// ── Metrics ──

void UGameRebellionSubsystem::StartMetricsCollection()
{
	if (MetricsTickerHandle.IsValid())
	{
		return;
	}

	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (Settings && !Settings->bAutoCollectMetrics)
	{
		return;
	}

	MemorySampleAccumulator = 0.0f;
	DeviceInfoRefreshAccumulator = 0.0f;
	// 0.0f interval = every frame, which is what FPS sampling needs.
	MetricsTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UGameRebellionSubsystem::TickMetrics), 0.0f);
}

void UGameRebellionSubsystem::StopMetricsCollection()
{
	if (MetricsTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(MetricsTickerHandle);
		MetricsTickerHandle.Reset();
	}
}

bool UGameRebellionSubsystem::TickMetrics(float DeltaTime)
{
	if (!bInitialized)
	{
		return true;
	}

	// FPS every frame: the SDK filters min-FPS spikes by consecutive-frame streaks,
	// so a coarser cadence would change what min_fps means. Matches the Unity SDK's
	// per-frame collector.
	if (DeltaTime > 0.0f && FGameRebellionNativeLibrary::RecordFrame)
	{
		FGameRebellionNativeLibrary::RecordFrame(1.0 / static_cast<double>(DeltaTime));
	}

#if PLATFORM_IOS
	// The SDK samples memory itself wherever it can read it. iOS is the one platform
	// it cannot (no /proc, and System.Diagnostics.Process is unsupported), so push
	// phys_footprint from here on the same 0.5s cadence the SDK uses elsewhere.
	MemorySampleAccumulator += DeltaTime;
	if (MemorySampleAccumulator >= 0.5f)
	{
		MemorySampleAccumulator = 0.0f;
		if (FGameRebellionNativeLibrary::RecordMemory)
		{
			const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
			FGameRebellionNativeLibrary::RecordMemory(
				static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0));
		}
	}
#endif

	// Battery, connection type and free storage are read when device info is pushed,
	// so refresh them slowly; session_stop reports whatever the latest push carried.
	DeviceInfoRefreshAccumulator += DeltaTime;
	if (DeviceInfoRefreshAccumulator >= 30.0f)
	{
		DeviceInfoRefreshAccumulator = 0.0f;
		SendDeviceInfo();
	}

	return true;
}

// ── Platform identifiers ──

void UGameRebellionSubsystem::SendIdentifiers()
{
	// Null when running against a core predating the export -- nothing to do.
	if (!FGameRebellionNativeLibrary::SetIdentifiers) return;

	// A settled refusal suppresses collection. Reading the advertising ID is itself
	// processing, so don't do it just to have the core null the value afterwards.
	// Unknown still collects: absence of an answer is not a refusal.
	if (LastConsent == EGrConsent::Denied)
	{
		UE_LOG(LogTemp, Log,
			TEXT("[GameRebellion] Consent denied -- skipping advertising/vendor ID collection"));
		FGameRebellionNativeLibrary::SetIdentifiers(nullptr, nullptr, nullptr, nullptr);
		return;
	}

	FString Aaid, AndroidId, Idfa, Idfv;

#if PLATFORM_ANDROID
	// FAndroidMisc overrides GetDeviceId() with Settings.Secure.ANDROID_ID.
	AndroidId = FPlatformMisc::GetDeviceId();
	// GAID. Empty without Play Services, or once the user deletes their ad id.
	Aaid      = FPlatformMisc::GetUniqueAdvertisingId();
#elif PLATFORM_IOS
	// FIOSPlatformMisc overrides GetDeviceId() with identifierForVendor.
	Idfv = FPlatformMisc::GetDeviceId();
	// IDFA is deliberately not collected: it needs an ATT prompt and an ObjC++
	// adapter the Unreal plugin does not link.
#endif

	FTCHARToUTF8 AaidU(*Aaid);
	FTCHARToUTF8 AndroidIdU(*AndroidId);
	FTCHARToUTF8 IdfaU(*Idfa);
	FTCHARToUTF8 IdfvU(*Idfv);

	FGameRebellionNativeLibrary::SetIdentifiers(
		Aaid.IsEmpty()      ? nullptr : AaidU.Get(),
		AndroidId.IsEmpty() ? nullptr : AndroidIdU.Get(),
		Idfa.IsEmpty()      ? nullptr : IdfaU.Get(),
		Idfv.IsEmpty()      ? nullptr : IdfvU.Get());
}
