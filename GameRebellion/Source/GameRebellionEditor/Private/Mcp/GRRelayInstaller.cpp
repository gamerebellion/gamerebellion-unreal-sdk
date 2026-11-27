#include "Mcp/GRRelayInstaller.h"

#if GR_EDITOR_SUPPORTED

#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if PLATFORM_MAC || PLATFORM_LINUX
#include <sys/stat.h>
#endif

namespace
{
	FString ExeName()
	{
		return PLATFORM_WINDOWS ? TEXT("gr-editor-mcp.exe") : TEXT("gr-editor-mcp");
	}

	FString PackagedFolder()
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("GameRebellion"));
		return Plugin.IsValid() ? FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Resources") / TEXT("McpRelay")) : FString();
	}

	/** Copies only when the bytes differ: beside the target first, then swapped in, so a running relay keeps its file. */
	bool CopyIfChanged(const FString& From, const FString& To)
	{
		TArray<uint8> Source;
		if (!FFileHelper::LoadFileToArray(Source, *From))
		{
			return false;
		}

		TArray<uint8> Existing;
		if (FFileHelper::LoadFileToArray(Existing, *To) && Existing == Source)
		{
			return true;
		}

		const FString Temp = To + TEXT(".tmp");
		return FFileHelper::SaveArrayToFile(Source, *Temp) && IFileManager::Get().Move(*To, *Temp, true, true);
	}

	void SetMode(const FString& Path, int Mode)
	{
#if PLATFORM_MAC || PLATFORM_LINUX
		::chmod(TCHAR_TO_UTF8(*Path), static_cast<mode_t>(Mode));
#endif
	}
}

FString GRRelayInstaller::Rid()
{
#if PLATFORM_MAC
	return PLATFORM_CPU_ARM_FAMILY ? TEXT("osx-arm64") : TEXT("osx-x64");
#elif PLATFORM_WINDOWS
	return PLATFORM_CPU_ARM_FAMILY ? TEXT("win-arm64") : TEXT("win-x64");
#else
	return PLATFORM_CPU_ARM_FAMILY ? TEXT("linux-arm64") : TEXT("linux-x64");
#endif
}

FString GRRelayInstaller::PackagedExe()
{
	const FString Folder = PackagedFolder();
	return Folder.IsEmpty() ? FString() : Folder / Rid() / ExeName();
}

FString GRRelayInstaller::PackagedTools()
{
	const FString Folder = PackagedFolder();
	return Folder.IsEmpty() ? FString() : Folder / TEXT("tools.unreal.json");
}

bool GRRelayInstaller::IsPackaged()
{
	return !PackagedExe().IsEmpty() && FPaths::FileExists(PackagedExe()) && FPaths::FileExists(PackagedTools());
}

FString GRRelayInstaller::InstallFolder()
{
	const FString Home = FPlatformMisc::GetEnvironmentVariable(PLATFORM_WINDOWS ? TEXT("USERPROFILE") : TEXT("HOME"));
	return Home / TEXT(".gamerebellion") / TEXT("bin");
}

FString GRRelayInstaller::InstalledExe()
{
	return InstallFolder() / ExeName();
}

bool GRRelayInstaller::IsInstalled()
{
	return FPaths::FileExists(InstalledExe()) && FPaths::FileExists(InstallFolder() / TEXT("tools.unreal.json"));
}

FString GRRelayInstaller::Install()
{
	if (!IsPackaged())
	{
		return FString::Printf(TEXT("The relay isn't built for %s: run tools/gr-editor-mcp/build.sh, then try again."), *Rid());
	}

	const FString Folder = InstallFolder();
	if (!IFileManager::Get().MakeDirectory(*Folder, true))
	{
		return FString::Printf(TEXT("Couldn't create %s."), *Folder);
	}
	SetMode(Folder, 0700); // Other accounts can't replace the relay agents start.

	if (!CopyIfChanged(PackagedExe(), InstalledExe()) || !CopyIfChanged(PackagedTools(), Folder / TEXT("tools.unreal.json")))
	{
		return FString::Printf(TEXT("Couldn't copy the relay to %s."), *Folder);
	}
	SetMode(InstalledExe(), 0755);
	return FString();
}

#endif // GR_EDITOR_SUPPORTED
