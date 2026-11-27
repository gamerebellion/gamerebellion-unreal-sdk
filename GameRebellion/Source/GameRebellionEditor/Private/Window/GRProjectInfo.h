#pragma once

#include "CoreMinimal.h"

/** What a look through the project's C++ found, for the Integration checklist. */
struct FGRSourceScan
{
	/** "Source/MyGame/MyGameMode.cpp:42" for each InitSDK() call. */
	TArray<FString> InitSdkSites;

	/** The project has C++ modules (Source/ with a *.Build.cs). */
	bool bHasCppModules = false;

	/** Some C++ file uses the SDK (its headers or UGameRebellionSubsystem). */
	bool bUsesSdkFromCpp = false;

	/** "Source/MyGame/MyGame.Build.cs" for each module that lists "GameRebellion". */
	TArray<FString> ModulesWithDependency;

	bool bTruncated = false;
};

/** The project's GameRebellion setup, as the window reads it. */
namespace GRProjectInfo
{
	/** Config/DefaultGame.ini, as a full path. */
	FString DefaultGameIni();

	/** Whether DefaultGame.ini has a [/Script/GameRebellion.GameRebellionSettings] section. */
	bool HasSettingsSection();

	/** Scans Source/ for the checklist. Blocking: call it off the game thread. */
	FGRSourceScan ScanSource();
}
