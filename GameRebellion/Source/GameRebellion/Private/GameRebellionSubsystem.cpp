#include "GameRebellionSubsystem.h"
#include "GameRebellionNativeLibrary.h"
#include "GameRebellionNative.h"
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

// FApp::GetBuildVersion() returns the engine branding string ("++UE5+Release-...")
// unless the project overrides BUILD_VERSION, so by itself it cannot identify a
// game build. Prefer the explicit setting, then a project-defined BUILD_VERSION,
// then ProjectVersion.
static FString GetConfiguredBuildNumber()
{
	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (Settings && !Settings->BuildNumber.IsEmpty())
	{
		return Settings->BuildNumber;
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
	// v1.0 gated this on bAutoTrackSession, which also disabled the core's session
	// tracking and with it every event. That setting is gone; see PostInitProperties.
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
		return GR_ERR_INVALID_STATE;
	}

	const UGameRebellionSettings* Settings = GetDefault<UGameRebellionSettings>();
	if (!Settings || Settings->ApiKey.IsEmpty())
	{
		UE_LOG(LogTemp, Error, TEXT("[GameRebellion] ApiKey not configured"));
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
	if (!FGameRebellionNativeLibrary::TrackJson) return GR_ERR_INVALID_STATE;
	if (!bInitialized)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameRebellion] TrackJson called before SDK init completed -- event will be dropped."));
	}
	return FGameRebellionNativeLibrary::TrackJson(GR_STR(EventName), GR_STR(JsonPayload));
}

int32 UGameRebellionSubsystem::TrackLog(const FString& Type, const FString& Category,
	const FString& Message, const FString& Description)
{
	if (!FGameRebellionNativeLibrary::TrackLog) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::TrackLog(
		GR_STR(Type), GR_STR(Category), GR_STR(Message), GR_STR(Description),
		nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
		std::nan(""), nullptr, -1);
}

int32 UGameRebellionSubsystem::TrackProgression(const FString& Type, const FString& Status,
	const FString& Progression01, const FString& Progression02, const FString& Progression03)
{
	if (!FGameRebellionNativeLibrary::TrackProgression) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::TrackProgression(
		GR_STR(Type), GR_STR(Status),
		GR_STR(Progression01), GR_STR(Progression02), GR_STR(Progression03),
		nullptr,
		std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		std::nan(""), std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		-1, std::nan(""), std::nan(""), std::nan(""), std::nan(""), std::nan(""),
		nullptr, std::nan(""), -1);
}

int32 UGameRebellionSubsystem::TrackLevelUp(double Level)
{
	if (!FGameRebellionNativeLibrary::TrackLevelUp) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::TrackLevelUp(Level);
}

int32 UGameRebellionSubsystem::TrackAchievement(const FString& Id)
{
	if (!FGameRebellionNativeLibrary::TrackAchievement) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::TrackAchievement(GR_STR(Id));
}

int32 UGameRebellionSubsystem::TrackTransaction(double Amount, const FString& Currency,
	const FString& Type, const FString& Description)
{
	if (!FGameRebellionNativeLibrary::TrackTransaction) return GR_ERR_INVALID_STATE;
	return FGameRebellionNativeLibrary::TrackTransaction(
		Amount, GR_STR(Currency), GR_STR(Type), GR_STR(Description),
		nullptr, std::nan(""), nullptr, nullptr, nullptr);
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

	/// GetBatteryLevel() is 0-100; the SDK field (and the Unity SDK) is a 0-1
	/// fraction. Reporting the raw value would put this platform 100x off.
	static double GetBatteryFraction()
	{
		const int32 Level = FPlatformMisc::GetBatteryLevel();
		if (Level < 0 || Level > 100)
		{
			return std::nan("");
		}
		return static_cast<double>(Level) / 100.0;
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

	/// The device's own name. Desktop is left to the SDK (it reads the machine name,
	/// via scutil on macOS). Android needs a Java call the plugin does not make yet,
	/// so it stays unset there rather than reporting the model in a name field.
	static FString GetDeviceName()
	{
#if PLATFORM_IOS
		FString Name = FPlatformProcess::ComputerName();   // gethostname()
		Name.RemoveFromEnd(TEXT(".local"));
		return Name;
#else
		return FString();
#endif
	}

	/// Timestamp in the exact shape the SDK core emits for every other timestamp in
	/// the payload: "yyyy-MM-ddTHH:mm:ss.fff+00:00" (the core's IClock.Iso8601
	/// pattern, applied to a UTC DateTimeOffset). FDateTime::ToIso8601() would give
	/// the equally valid "...Z" form, which would put two different notations in the
	/// same column depending on which engine sent the event.
	///
	/// UE file timestamps are UTC, so the offset is always +00:00.
	static FString FormatTimestamp(const FDateTime& Utc)
	{
		return FString::Printf(
			TEXT("%04d-%02d-%02dT%02d:%02d:%02d.%03d+00:00"),
			Utc.GetYear(), Utc.GetMonth(), Utc.GetDay(),
			Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond(), Utc.GetMillisecond());
	}

	/// Install/update timestamps for mobile; desktop is left to the SDK, which reads
	/// them from the executable. The writable app directory is created when the app is
	/// installed and survives updates, so its creation time is the install time.
	static void GetAppTimes(const FString& DataDir, FString& OutInstall, FString& OutUpdate)
	{
#if PLATFORM_ANDROID || PLATFORM_IOS
		const FFileStatData DirStat = IFileManager::Get().GetStatData(*DataDir);
		if (DirStat.bIsValid && DirStat.CreationTime != FDateTime::MinValue())
		{
			OutInstall = FormatTimestamp(DirStat.CreationTime);
		}

		// iOS ONLY. FAndroidPlatformProcess inherits FGenericPlatformProcess without
		// overriding ExecutablePath(), and the generic version is a hard
		// UE_LOG(LogHAL, Fatal) -- calling it on Android kills the app during subsystem
		// init, before gr_initialize ever runs. Android has no executable to stat
		// anyway (the game is a .so inside an APK), so it falls through to the
		// install-time value below.
#if PLATFORM_IOS
		const FString ExePath = FPlatformProcess::ExecutablePath();
		if (!ExePath.IsEmpty())
		{
			const FFileStatData ExeStat = IFileManager::Get().GetStatData(*ExePath);
			if (ExeStat.bIsValid && ExeStat.ModificationTime != FDateTime::MinValue())
			{
				OutUpdate = FormatTimestamp(ExeStat.ModificationTime);
			}
		}
#endif

		if (OutUpdate.IsEmpty())
		{
			OutUpdate = OutInstall;
		}
#endif
	}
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
	FString InstallTime;
	FString UpdateTime;
	GameRebellionHostInfo::GetAppTimes(DataDir, InstallTime, UpdateTime);

	FTCHARToUTF8 PlatformU(*Platform);
	FTCHARToUTF8 ModelU(*DeviceModel);
	FTCHARToUTF8 OsU(*OsVersion);
	FTCHARToUTF8 GameVerU(*GameVersion);
	FTCHARToUTF8 BuildU(*BuildNumber);
	FTCHARToUTF8 CompU(*ComputerName);
	FTCHARToUTF8 ScreenU(*ScreenRes);
	FTCHARToUTF8 ConnU(*ConnType);
	FTCHARToUTF8 InstallU(*InstallTime);
	FTCHARToUTF8 UpdateU(*UpdateTime);

	GrDeviceInfo Info = {};
	Info.Platform        = PlatformU.Get();
	Info.DeviceModel     = DeviceModel.IsEmpty() ? nullptr : ModelU.Get();
	Info.OsVersion       = OsVersion.IsEmpty() ? nullptr : OsU.Get();
	Info.GameVersion     = GameVersion.IsEmpty() ? nullptr : GameVerU.Get();
	Info.BuildNumber     = BuildNumber.IsEmpty() ? nullptr : BuildU.Get();
	Info.AppInstallTime  = InstallTime.IsEmpty() ? nullptr : InstallU.Get();
	Info.AppUpdateTime   = UpdateTime.IsEmpty() ? nullptr : UpdateU.Get();
	Info.BatteryLevel    = GameRebellionHostInfo::GetBatteryFraction();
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
