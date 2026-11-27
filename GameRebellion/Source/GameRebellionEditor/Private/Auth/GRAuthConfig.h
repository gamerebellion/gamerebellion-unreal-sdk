#pragma once

#include "CoreMinimal.h"
#include "GameRebellionSettings.h"

/**
 * The window's OAuth client and where each GameRebellion environment lives. Unreal
 * uses the same backend API and the same first-party public client as the Unity
 * window (gr-unity, plan decision U2); the User-Agent tells the backend which
 * plugin called.
 *
 * Two kinds of saved values, neither inside the project's committed files:
 * - per user, every project: the editor's global settings (GEditorSettingsIni);
 * - per user, this project: Saved/Config/<Platform>Editor/EditorPerProjectUserSettings.ini.
 */
struct FGRAuthConfig
{
	static const TCHAR* ClientId;
	static const TCHAR* ApiResource;
	static const TCHAR* Scopes;

	/** The environment the window signs in to, and that Connect points gr-mcp at. Always Production: there's no picker. */
	static constexpr EGrEnvironment SignInEnvironment = EGrEnvironment::Production;

	static FString EnvironmentName(EGrEnvironment Environment);

	/** The authorization server for the environment. Fixed: there's no override. */
	static FString AuthBaseUrl(EGrEnvironment Environment);

	/** The app API (studios, games) for the environment. Fixed: there's no override. */
	static FString ApiBaseUrl(EGrEnvironment Environment);

	/** gr-mcp, the hosted MCP server, for the environment: what Connect registers with an agent. */
	static FString McpUrlFor(EGrEnvironment Environment);

	/** gamerebellion, gamerebellion-staging or gamerebellion-dev, as gr-mcp's setup notes name them. */
	static FString McpServerNameFor(EGrEnvironment Environment);

	/** "GameRebellion-Unreal/<plugin> (Unreal <engine>)": Cloudflare can block anonymous clients. */
	static const FString& UserAgent();

	static FString PluginVersion();

	static FString GetUserValue(const FString& Key);
	static void SetUserValue(const FString& Key, const FString& Value);
	static void RemoveUserValue(const FString& Key);

	static FString GetProjectValue(const FString& Key);
	static void SetProjectValue(const FString& Key, const FString& Value);
};
