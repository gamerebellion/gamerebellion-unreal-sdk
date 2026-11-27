#include "Auth/GRAuthConfig.h"

#if GR_EDITOR_SUPPORTED

#include "Interfaces/IPluginManager.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/EngineVersion.h"

const TCHAR* FGRAuthConfig::ClientId = TEXT("gr-unity");
const TCHAR* FGRAuthConfig::ApiResource = TEXT("https://api.gamerebellion.com");

// Identity, a refresh token, and read access to the developer's studios and games.
const TCHAR* FGRAuthConfig::Scopes = TEXT("openid profile email offline_access studios:read");

namespace
{
	const TCHAR* Section = TEXT("GameRebellion.Editor");
}

FString FGRAuthConfig::EnvironmentName(EGrEnvironment Environment)
{
	switch (Environment)
	{
	case EGrEnvironment::Development: return TEXT("Development");
	case EGrEnvironment::Staging: return TEXT("Staging");
	default: return TEXT("Production");
	}
}

FString FGRAuthConfig::AuthBaseUrl(EGrEnvironment Environment)
{
	// A fixed list, never a value from a file or a setting. Production is the
	// Development host without "dev-"; Staging is unconfirmed.
	switch (Environment)
	{
	case EGrEnvironment::Development: return TEXT("https://dev-auth.gamerebellion.com");
	case EGrEnvironment::Staging: return TEXT("https://staging-auth.gamerebellion.com");
	default: return TEXT("https://auth.gamerebellion.com");
	}
}

FString FGRAuthConfig::ApiBaseUrl(EGrEnvironment Environment)
{
	switch (Environment)
	{
	case EGrEnvironment::Development: return TEXT("https://dev-app-api.gamerebellion.com");
	case EGrEnvironment::Staging: return TEXT("https://staging-app-api.gamerebellion.com");
	default: return TEXT("https://app-api.gamerebellion.com");
	}
}

FString FGRAuthConfig::McpUrlFor(EGrEnvironment Environment)
{
	// A fixed list, never a value from a file or a server (UE_EDITOR_MCP_PLAN.md, Local security).
	switch (Environment)
	{
	case EGrEnvironment::Development: return TEXT("https://dev-api.gamerebellion.com/mcp");
	case EGrEnvironment::Staging: return TEXT("https://staging-api.gamerebellion.com/mcp");
	default: return TEXT("https://api.gamerebellion.com/mcp");
	}
}

FString FGRAuthConfig::McpServerNameFor(EGrEnvironment Environment)
{
	switch (Environment)
	{
	case EGrEnvironment::Development: return TEXT("gamerebellion-dev");
	case EGrEnvironment::Staging: return TEXT("gamerebellion-staging");
	default: return TEXT("gamerebellion");
	}
}

FString FGRAuthConfig::PluginVersion()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("GameRebellion"));
	return Plugin.IsValid() ? Plugin->GetDescriptor().VersionName : FString();
}

const FString& FGRAuthConfig::UserAgent()
{
	static const FString Value = FString::Printf(TEXT("GameRebellion-Unreal/%s (Unreal %s)"),
		PluginVersion().IsEmpty() ? TEXT("dev") : *PluginVersion(),
		*FEngineVersion::Current().ToString(EVersionComponent::Patch));
	return Value;
}

FString FGRAuthConfig::GetUserValue(const FString& Key)
{
	FString Value;
	GConfig->GetString(Section, *Key, Value, GEditorSettingsIni);
	return Value;
}

void FGRAuthConfig::SetUserValue(const FString& Key, const FString& Value)
{
	GConfig->SetString(Section, *Key, *Value, GEditorSettingsIni);
	GConfig->Flush(false, GEditorSettingsIni);
}

void FGRAuthConfig::RemoveUserValue(const FString& Key)
{
	GConfig->RemoveKey(Section, *Key, GEditorSettingsIni);
	GConfig->Flush(false, GEditorSettingsIni);
}

FString FGRAuthConfig::GetProjectValue(const FString& Key)
{
	FString Value;
	GConfig->GetString(Section, *Key, Value, GEditorPerProjectIni);
	return Value;
}

void FGRAuthConfig::SetProjectValue(const FString& Key, const FString& Value)
{
	GConfig->SetString(Section, *Key, *Value, GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
}

#endif // GR_EDITOR_SUPPORTED
