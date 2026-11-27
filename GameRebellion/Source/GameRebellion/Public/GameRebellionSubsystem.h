#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "GameRebellionSettings.h"
#include "GameRebellionSubsystem.generated.h"

UCLASS()
class GAMEREBELLION_API UGameRebellionSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 InitSDK();

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 ShutdownSDK(const FString& EndReason = TEXT("normal"));

	/** Two-state shim: true -> Granted, false -> Denied. Prefer SetConsentState. */
	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 SetConsent(bool bGranted);

	/** Records the player's choice. Denied gates every event; Granted releases anything
	 *  withheld while bRequireConsent held it back (so the launch session_start survives
	 *  a consent prompt). Call as soon as the answer is known. */
	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 SetConsentState(EGrConsent Consent);

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 SetPaused(bool bPaused);

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 SetNetworkOnline(bool bOnline);

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 Flush();

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 GetState() const;

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	FString GetLastError() const;

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	FString DrainLogs() const;

	UFUNCTION(BlueprintCallable, Category="GameRebellion")
	int32 TrackJson(const FString& EventName, const FString& JsonPayload);

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Events")
	int32 TrackLog(const FString& Type, const FString& Category = TEXT(""),
		const FString& Message = TEXT(""), const FString& Description = TEXT(""));

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Events")
	int32 TrackProgression(const FString& Type, const FString& Status,
		const FString& Progression01 = TEXT(""), const FString& Progression02 = TEXT(""),
		const FString& Progression03 = TEXT(""));

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Events")
	int32 TrackLevelUp(double Level);

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Events")
	int32 TrackAchievement(const FString& Id);

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Events")
	int32 TrackTransaction(double Amount, const FString& Currency,
		const FString& Type = TEXT(""), const FString& Description = TEXT(""));

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Metrics")
	int32 RecordFrame(double Fps);

	UFUNCTION(BlueprintCallable, Category="GameRebellion|Metrics")
	int32 RecordMemory(double MemoryMB);

private:
	/**
	 * Every Track call ends here. In the editor it reports the call, its arguments and the
	 * SDK's answer to the GameRebellion window's Live events tab (FGrEditorEventCapture);
	 * in any other build it only returns Result.
	 */
	int32 FinishTrack(const TCHAR* Name, TArray<TPair<FString, FString>>&& Fields, int32 Result) const;

	/** Editor only, like FinishTrack: reports the SDK's own session_start, session_stop and consent. */
	void RecordSdkEvent(const TCHAR* Name, TArray<TPair<FString, FString>>&& Fields, int32 Result, const TCHAR* Problem = nullptr) const;

	void BindLifecycleDelegates();
	void UnbindLifecycleDelegates();
	void SendDeviceInfo();
	void SendIdentifiers();

	// Per-frame metrics collection (FPS, and memory on platforms where the SDK
	// cannot read it itself). See TickMetrics.
	void StartMetricsCollection();
	void StopMetricsCollection();
	bool TickMetrics(float DeltaTime);

	FTSTicker::FDelegateHandle MetricsTickerHandle;
	float MemorySampleAccumulator = 0.0f;
	float DeviceInfoRefreshAccumulator = 0.0f;

	// Periodically drains the native SDK's internal log buffer to UE_LOG so the
	// transport/auth/pipeline diagnostics (e.g. "[Transport] Batch sent successfully"
	// or "[Transport] Validation error (422)") are visible in logcat/the UE log.
	void StartLogDrain();
	void StopLogDrain();
	bool TickLogDrain(float DeltaTime);
	void DrainNativeLogsOnce();

	FTSTicker::FDelegateHandle LogDrainTickerHandle;

	void OnAppWillDeactivate();
	void OnAppHasReactivated();
	void OnAppWillTerminate();

	bool bInitialized = false;

	// Last answer passed to SetConsentState. Drives whether SendIdentifiers collects,
	// and whether a consent change needs to re-push. Unknown until the game answers.
	EGrConsent LastConsent = EGrConsent::Unknown;

	FDelegateHandle DeactivateHandle;
	FDelegateHandle ReactivateHandle;
	FDelegateHandle TerminateHandle;
};
