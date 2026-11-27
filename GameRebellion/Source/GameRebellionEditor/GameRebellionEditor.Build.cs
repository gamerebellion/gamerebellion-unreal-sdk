using UnrealBuildTool;

// The GameRebellion window inside the Unreal Editor: sign-in, game selection and SDK
// settings (docs/unreal/UE_EDITOR_MCP_PLAN.md, Phase 1). Editor only: a packaged game
// never contains this module.
public class GameRebellionEditor : ModuleRules
{
	public GameRebellionEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
		});

		// The window needs UE 5.3 or newer (plan decision U7). Older engines build this
		// module empty, so the SDK itself still compiles and runs there.
		bool bSupported = Target.Version.MajorVersion > 5
			|| (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion >= 3);
		PrivateDefinitions.Add("GR_EDITOR_SUPPORTED=" + (bSupported ? "1" : "0"));
		if (!bSupported)
		{
			return;
		}

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"ApplicationCore",
			"DeveloperSettings",
			"GameRebellion",
			"HTTP",
			"InputCore",
			"Json",
			"Networking",
			"Projects",
			"Settings",
			"Slate",
			"SlateCore",
			"Sockets",
			"SourceControl",
			"ToolMenus",
			"UnrealEd",
		});

		// SHA-256 and random bytes for PKCE: the engine has no SHA-256 on every platform.
		AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL");

		// The refresh token lives in the OS credential store.
		if (Target.Platform == UnrealTargetPlatform.Mac)
		{
			PublicFrameworks.Add("Security");
		}
		else if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("Advapi32.lib");

			// unreal_compile uses Live Coding where it's enabled, as the editor's Compile button does.
			PrivateIncludePathModuleNames.Add("LiveCoding");
		}
	}
}
