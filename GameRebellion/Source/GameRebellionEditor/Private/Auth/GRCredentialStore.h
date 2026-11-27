#pragma once

#include "CoreMinimal.h"

/**
 * Secrets in the OS credential store: the macOS Keychain, the Windows Credential
 * Manager, or on Linux the desktop keyring through libsecret (GNOME Keyring, KDE Wallet,
 * KeePassXC: anything serving the Secret Service API), as in the Unity window.
 *
 * A Linux machine with no keyring keeps secrets in memory until the editor closes,
 * never on disk. KeyringProblem() says why, for the window.
 *
 * Items belong to the service "com.gamerebellion.unreal-editor", one per account name.
 * They're separate from the Unity window's items even though both use the same OAuth
 * client: refresh tokens rotate, and two open editors sharing one would revoke each
 * other's session. Values are never logged.
 */
namespace GRCredentialStore
{
	extern const TCHAR* Service;

	/** False when secrets last only until the editor closes: Linux without a keyring. */
	bool IsSecure();

	/** Why this machine keeps secrets only until the editor closes; empty when they're saved. */
	FString KeyringProblem();

	/**
	 * Earlier builds kept Linux secrets in the editor's per-user config, unencrypted.
	 * Moves the one for Account, if any, to where secrets go now. Nothing to do elsewhere.
	 */
	void MoveOutOfEditorConfig(const FString& Account);

	/** True when the store answered; OutSecret is empty when there's no such item. */
	bool Read(const FString& Account, FString& OutSecret, FString& OutError);

	bool Write(const FString& Account, const FString& Secret, FString& OutError);

	/** True when the item is gone, including when there was none. */
	bool Delete(const FString& Account, FString& OutError);
}
