#include "Window/GRProjectInfo.h"

#if GR_EDITOR_SUPPORTED

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
	constexpr int32 MaxFiles = 20000;
	constexpr int64 MaxFileBytes = 2 * 1024 * 1024;

	/** The text of a line without a trailing // comment; good enough for hints. */
	FString CodeOf(const FString& Line)
	{
		const int32 Comment = Line.Find(TEXT("//"));
		return Comment == INDEX_NONE ? Line : Line.Left(Comment);
	}

	FString RelativeToProject(const FString& Path)
	{
		FString Relative = Path;
		FPaths::MakePathRelativeTo(Relative, *FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
		return Relative;
	}
}

FString GRProjectInfo::DefaultGameIni()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectConfigDir() / TEXT("DefaultGame.ini"));
}

bool GRProjectInfo::HasSettingsSection()
{
	FString Text;
	return FFileHelper::LoadFileToString(Text, *DefaultGameIni())
		&& Text.Contains(TEXT("[/Script/GameRebellion.GameRebellionSettings]"));
}

FGRSourceScan GRProjectInfo::ScanSource()
{
	FGRSourceScan Scan;
	const FString SourceDir = FPaths::ConvertRelativePathToFull(FPaths::GameSourceDir());
	if (!IFileManager::Get().DirectoryExists(*SourceDir))
	{
		return Scan;
	}

	TArray<FString> BuildFiles;
	IFileManager::Get().FindFilesRecursive(BuildFiles, *SourceDir, TEXT("*.Build.cs"), true, false);
	Scan.bHasCppModules = BuildFiles.Num() > 0;
	for (const FString& BuildFile : BuildFiles)
	{
		FString Text;
		if (FFileHelper::LoadFileToString(Text, *BuildFile) && Text.Contains(TEXT("\"GameRebellion\"")))
		{
			Scan.ModulesWithDependency.Add(RelativeToProject(BuildFile));
		}
	}

	TArray<FString> Files;
	for (const TCHAR* Pattern : { TEXT("*.cpp"), TEXT("*.h") })
	{
		TArray<FString> Found;
		IFileManager::Get().FindFilesRecursive(Found, *SourceDir, Pattern, true, false);
		Files.Append(Found);
	}

	if (Files.Num() > MaxFiles)
	{
		Files.SetNum(MaxFiles);
		Scan.bTruncated = true;
	}

	for (const FString& File : Files)
	{
		if (IFileManager::Get().FileSize(*File) > MaxFileBytes)
		{
			continue;
		}

		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *File))
		{
			continue;
		}

		if (!Scan.bUsesSdkFromCpp && (Text.Contains(TEXT("GameRebellionSubsystem")) || Text.Contains(TEXT("GameRebellionBPLibrary"))))
		{
			Scan.bUsesSdkFromCpp = true;
		}

		if (!Text.Contains(TEXT("InitSDK")))
		{
			continue;
		}

		TArray<FString> Lines;
		Text.ParseIntoArrayLines(Lines, false);
		for (int32 Index = 0; Index < Lines.Num(); ++Index)
		{
			const FString Code = CodeOf(Lines[Index]);
			// A call, not the declaration in a header of the SDK's own shape.
			if (Code.Contains(TEXT("InitSDK(")) && !Code.Contains(TEXT("int32 InitSDK")))
			{
				Scan.InitSdkSites.Add(FString::Printf(TEXT("%s:%d"), *RelativeToProject(File), Index + 1));
			}
		}
	}

	return Scan;
}

#endif // GR_EDITOR_SUPPORTED
