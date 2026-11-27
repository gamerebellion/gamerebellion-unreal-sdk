# Changelog

All notable changes to the GameRebellion Unreal Engine plugin.

The plugin carries its own version number and its own release tag
(`unreal-vX.Y.Z`), so it can move independently of the core SDK. Each entry
records the core version the release was built against.

## 1.1.0

Built against GameRebellion core 1.1.0.

### Added

- **GameRebellion editor window** (**Window → GameRebellion**), in a new
  Editor-only module, `GameRebellionEditor` (Win64, Mac, Linux; never packaged
  into a game):
  - **Game**: sign in with your GameRebellion account, connect the project to
    one of your games, and set up the SDK's settings from it.
  - **Live events**: every `Track…` call made in Play In Editor, with its
    arguments and the SDK's answer, plus the SDK's own `session_start`,
    `session_stop` and consent events.
  - **MCP**: connects an AI coding agent to the open editor. One click
    registers it with Claude Code; for Cursor, Gemini CLI or Codex the tab gives
    the config to paste.
- **Editor tools for AI agents** (MCP): `unreal_status`,
  `unreal_get_sdk_reference` and `unreal_compile`, served by the bundled
  `gr-editor-mcp` relay (`Resources/McpRelay/`, for macOS, Windows x64 and
  Linux x64). The relay only talks to the editor on 127.0.0.1.

### Changed

- Native core 1.1.0 on every platform. When the server rejects an event
  (HTTP 422), the log now shows the server's validation messages at Warning
  level, without verbose logging turned on.

## 1.0.0

First public release of the Unreal Engine plugin. Built against GameRebellion
core 1.0.0.

### Added

- `UGameRebellionSubsystem` (`UGameInstanceSubsystem`) — the SDK entry point.
  Auto-initializes on game instance start when `bAutoInitialize` is on (the
  default) and `ApiKey` is set. Turn `bAutoInitialize` off to gate
  initialization behind your own consent prompt and call `InitSDK()` yourself;
  it controls only *when* the SDK initializes. Session tracking itself is
  always on — the native core has no usable mode without a live session.
- Blueprint access via `UGameRebellionBPLibrary` static wrappers, plus every
  subsystem function directly through a **Get GameInstance Subsystem** node.
- Typed events: `TrackProgression`, `TrackLevelUp`, `TrackAchievement`,
  `TrackTransaction`, `TrackLog`. Generic `TrackJson` for any other event in the
  schema.
- Metrics: `RecordFrame`, `RecordMemory`.
- Automatic session lifecycle tracking, wired to UE's app deactivate /
  reactivate / terminate delegates.
- Project Settings page under **Plugins → GameRebellion**
  (`UGameRebellionSettings`, persisted to `Config/DefaultGame.ini`).
- Consent and transport control: `SetConsent`, `SetPaused`, `SetNetworkOnline`,
  `Flush`, `GetState`, `GetLastError`.
- Native SDK diagnostics drained into `UE_LOG`, so transport and pipeline
  messages appear in the engine log, `adb logcat`, and the Xcode console.
- Platform support: Win64, Mac (universal), Linux x64, Android arm64-v8a, iOS.

### Notes

- **Source-only distribution.** The plugin ships no `Binaries/` and carries no
  `EngineVersion` field in its `.uplugin`, so it is not pinned to the engine
  version it was built against — your project's UBT compiles it. Verified
  against UE 5.5.
- **iOS** links the SDK statically at compile time (Apple disallows `dlopen` of
  non-embedded code). All other platforms load the native library at runtime.
- **Android** bundles `libssl.so` / `libcrypto.so`, staged into the APK by the
  plugin's UPL. Android ships no loadable public OpenSSL, and the .NET crypto
  shim `dlopen`s these on the first HTTPS request.
- Android ships arm64-v8a only.
