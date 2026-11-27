#pragma once

#include "CoreMinimal.h"

/**
 * Copies the gr-editor-mcp relay and its tool list from the plugin
 * (Resources/McpRelay/<rid>/ and Resources/McpRelay/tools.unreal.json) to
 * ~/.gamerebellion/bin. The plugin's path changes with each install; the installed
 * path doesn't, so agent configs never go stale. The Unity package installs the same
 * binary there, with its own tools.json beside it.
 */
namespace GRRelayInstaller
{
	/** The .NET runtime identifier the relay is built for on this machine: osx-arm64, win-x64… */
	FString Rid();

	FString PackagedExe();
	FString PackagedTools();
	bool IsPackaged();

	FString InstallFolder();
	FString InstalledExe();
	bool IsInstalled();

	/** Installs or updates the relay and its tool list; an error message when it couldn't. */
	FString Install();
}
