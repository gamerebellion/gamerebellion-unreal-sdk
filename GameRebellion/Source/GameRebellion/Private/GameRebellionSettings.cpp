#include "GameRebellionSettings.h"

#include "Misc/ConfigCacheIni.h"

UGameRebellionSettings::UGameRebellionSettings()
{
}

void UGameRebellionSettings::PostInitProperties()
{
	// Loads the [/Script/GameRebellion.GameRebellionSettings] section into this CDO.
	Super::PostInitProperties();

	// Pre-1.0 tester builds shipped a single bAutoTrackSession that did double duty: it
	// gated the subsystem's auto-init AND the core's session tracking. Anyone who set it
	// False meant "don't auto-init" (that is what the docs told them to do), and got a
	// sessionless core as collateral damage -- which silently drops every event,
	// because the native core gates all gr_track_*/gr_record_* on an active session.
	//
	// bAutoTrackSession was removed before 1.0.0 (it had no working "off" state), and
	// bAutoInitialize now carries the only meaning anyone actually wanted.
	// Read the legacy key straight from the ini -- there is no property behind it any
	// more -- so those projects keep the deferred-init behaviour they asked for instead
	// of silently starting to auto-initialize on upgrade. Idempotent: once
	// bAutoInitialize is present in the ini, this stops firing.
	const TCHAR* Section = TEXT("/Script/GameRebellion.GameRebellionSettings");

	bool bUnusedNewValue = false;
	const bool bHasNewKey = GConfig->GetBool(Section, TEXT("bAutoInitialize"), bUnusedNewValue, GGameIni);

	bool bLegacyValue = true;
	const bool bHasLegacyKey = GConfig->GetBool(Section, TEXT("bAutoTrackSession"), bLegacyValue, GGameIni);

	if (!bHasNewKey && bHasLegacyKey && !bLegacyValue)
	{
		bAutoInitialize = false;

		UE_LOG(LogTemp, Warning,
			TEXT("[GameRebellion] Migrated legacy setting: 'bAutoTrackSession=False' in DefaultGame.ini "
				 "used to mean 'do not auto-initialize', so bAutoInitialize has been set to False. "
				 "bAutoTrackSession no longer exists -- session tracking is always on, because the "
				 "native core drops every event without a live session. Please replace the key in "
				 "DefaultGame.ini with 'bAutoInitialize=False'."));
	}
}
