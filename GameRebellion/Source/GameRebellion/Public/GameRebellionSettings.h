#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameRebellionSettings.generated.h"

UENUM(BlueprintType)
enum class EGrEnvironment : uint8
{
	// Values MUST match the native C ABI contract (core GrEnvironment / Unity SDK):
	// the subsystem sends the raw numeric value to gr_initialize, and the core maps
	// 0->Production, 1->Staging, 2->Development. Do NOT reorder without changing the
	// core's GrConfigModel.FromCStruct in lockstep. (Config is serialized by name,
	// so existing DefaultGame.ini "Environment=..." values are unaffected.)
	Production  = 0,
	Staging     = 1,
	Development = 2
};

UENUM(BlueprintType)
enum class EGrConsent : uint8
{
	// Values MUST match the native C ABI (GR_CONSENT_*) and the Unity host's
	// GameRebellion.Consent enum -- the subsystem passes the raw numeric value
	// straight to gr_set_consent.

	/** No signal from the game yet. Transmits unless bRequireConsent is set. */
	Unknown = 0,
	/** The player agreed. Everything transmits. */
	Granted = 1,
	/** The player declined. Analytics events are gated. */
	Denied  = 2
};

UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="GameRebellion"))
class GAMEREBELLION_API UGameRebellionSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UGameRebellionSettings();

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	FString ApiKey;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	EGrEnvironment Environment = EGrEnvironment::Production;

	/** Build identifier reported to analytics (e.g. CI build number). When empty,
	 *  falls back to the project-defined BUILD_VERSION, then to ProjectVersion. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	FString BuildNumber;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion|Batching",
		meta=(ClampMin="1024", UIMin="1024"))
	int32 BatchSizeBytes = 65536;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion|Batching",
		meta=(ClampMin="1", UIMin="1"))
	int32 BatchMaxEvents = 100;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion|Batching",
		meta=(ClampMin="1000", UIMin="1000"))
	int32 FlushIntervalMs = 30000;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	bool bEnableCompression = false;

	/** Initialize the SDK automatically when the game instance starts (requires ApiKey).
	 *  Turn this off to gate initialization behind your own consent prompt and call
	 *  InitSDK() yourself. This controls only WHEN the SDK initializes; session tracking
	 *  is always on, because the native core has no usable mode without a live session. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	bool bAutoInitialize = true;

	/** Require explicit consent before anything is transmitted (opt-in model).
	 *
	 *  Off by default, which matches how AppsFlyer, Adjust and GameAnalytics all behave
	 *  when a game sends no consent signal: events flow until the player explicitly
	 *  declines via SetConsentState(Denied).
	 *
	 *  Turn it on for an opt-in model -- typically EU/GDPR builds. Events are then
	 *  withheld in memory (never written to the event cache) until SetConsentState is
	 *  called: granted replays them, so the session_start from launch is not lost;
	 *  denied discards them. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion|Privacy")
	bool bRequireConsent = false;

	/** Sample FPS every frame and refresh battery/connection periodically, the way
	 *  the Unity SDK's metrics collector does. Without this, session_stop carries no
	 *  avg_fps/min_fps and health events carry no fps at all. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="GameRebellion")
	bool bAutoCollectMetrics = true;

	// Migrates projects written against the pre-1.0 single-flag semantics. See the .cpp.
	virtual void PostInitProperties() override;

	virtual FName GetCategoryName() const override { return FName(TEXT("Plugins")); }
};
