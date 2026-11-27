#include "Auth/GRCredentialStore.h"

#if GR_EDITOR_SUPPORTED

#include "Misc/ConfigCacheIni.h"

const TCHAR* GRCredentialStore::Service = TEXT("com.gamerebellion.unreal-editor");

#if PLATFORM_MAC

THIRD_PARTY_INCLUDES_START
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
THIRD_PARTY_INCLUDES_END

namespace
{
	/** A CF object released when it goes out of scope. */
	template <typename T>
	struct TCFRef
	{
		explicit TCFRef(T InRef = nullptr) : Ref(InRef) {}
		~TCFRef() { if (Ref) CFRelease(Ref); }
		TCFRef(const TCFRef&) = delete;
		TCFRef& operator=(const TCFRef&) = delete;
		T Ref;
	};

	CFStringRef NewCFString(const FString& Value)
	{
		return CFStringCreateWithCString(kCFAllocatorDefault, TCHAR_TO_UTF8(*Value), kCFStringEncodingUTF8);
	}

	/** service + account of a generic password: the key every call uses. */
	CFMutableDictionaryRef NewQuery(const FString& Account)
	{
		CFMutableDictionaryRef Query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		TCFRef<CFStringRef> ServiceName(NewCFString(GRCredentialStore::Service));
		TCFRef<CFStringRef> AccountName(NewCFString(Account));
		CFDictionarySetValue(Query, kSecClass, kSecClassGenericPassword);
		CFDictionarySetValue(Query, kSecAttrService, ServiceName.Ref);
		CFDictionarySetValue(Query, kSecAttrAccount, AccountName.Ref);
		return Query;
	}

	FString Failure(const TCHAR* Action, OSStatus Status)
	{
		return FString::Printf(TEXT("Couldn't %s the GameRebellion sign-in in the macOS Keychain (error %d)."), Action, static_cast<int32>(Status));
	}
}

bool GRCredentialStore::IsSecure()
{
	return true;
}

FString GRCredentialStore::KeyringProblem()
{
	return FString();
}

void GRCredentialStore::MoveOutOfEditorConfig(const FString& Account)
{
}

bool GRCredentialStore::Read(const FString& Account, FString& OutSecret, FString& OutError)
{
	OutSecret.Empty();
	TCFRef<CFMutableDictionaryRef> Query(NewQuery(Account));
	CFDictionarySetValue(Query.Ref, kSecReturnData, kCFBooleanTrue);
	CFDictionarySetValue(Query.Ref, kSecMatchLimit, kSecMatchLimitOne);

	CFTypeRef Result = nullptr;
	const OSStatus Status = SecItemCopyMatching(Query.Ref, &Result);
	if (Status == errSecItemNotFound)
	{
		return true;
	}
	if (Status != errSecSuccess)
	{
		OutError = Failure(TEXT("read"), Status);
		return false;
	}

	TCFRef<CFDataRef> Data(static_cast<CFDataRef>(Result));
	const int32 Length = static_cast<int32>(CFDataGetLength(Data.Ref));
	OutSecret = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(CFDataGetBytePtr(Data.Ref)), Length));
	return true;
}

bool GRCredentialStore::Write(const FString& Account, const FString& Secret, FString& OutError)
{
	const FTCHARToUTF8 Utf8(*Secret);
	TCFRef<CFDataRef> Data(CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(Utf8.Get()), Utf8.Length()));
	TCFRef<CFMutableDictionaryRef> Query(NewQuery(Account));

	TCFRef<CFMutableDictionaryRef> Update(CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
	CFDictionarySetValue(Update.Ref, kSecValueData, Data.Ref);

	OSStatus Status = SecItemUpdate(Query.Ref, Update.Ref);
	if (Status == errSecItemNotFound)
	{
		CFDictionarySetValue(Query.Ref, kSecValueData, Data.Ref);
		Status = SecItemAdd(Query.Ref, nullptr);
	}

	if (Status != errSecSuccess)
	{
		OutError = Failure(TEXT("save"), Status);
		return false;
	}
	return true;
}

bool GRCredentialStore::Delete(const FString& Account, FString& OutError)
{
	TCFRef<CFMutableDictionaryRef> Query(NewQuery(Account));
	const OSStatus Status = SecItemDelete(Query.Ref);
	if (Status != errSecSuccess && Status != errSecItemNotFound)
	{
		OutError = Failure(TEXT("delete"), Status);
		return false;
	}
	return true;
}

#elif PLATFORM_WINDOWS

#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include <wincred.h>
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"

namespace
{
	FString Target(const FString& Account)
	{
		return FString(GRCredentialStore::Service) + TEXT("/") + Account;
	}

	FString Failure(const TCHAR* Action, uint32 Error)
	{
		return FString::Printf(TEXT("Couldn't %s the GameRebellion sign-in in Windows Credential Manager (error %u)."), Action, Error);
	}
}

bool GRCredentialStore::IsSecure()
{
	return true;
}

FString GRCredentialStore::KeyringProblem()
{
	return FString();
}

void GRCredentialStore::MoveOutOfEditorConfig(const FString& Account)
{
}

bool GRCredentialStore::Read(const FString& Account, FString& OutSecret, FString& OutError)
{
	OutSecret.Empty();
	PCREDENTIALW Credential = nullptr;
	if (!CredReadW(*Target(Account), CRED_TYPE_GENERIC, 0, &Credential))
	{
		const uint32 Error = GetLastError();
		if (Error == ERROR_NOT_FOUND)
		{
			return true;
		}
		OutError = Failure(TEXT("read"), Error);
		return false;
	}

	OutSecret = FString(FUTF8ToTCHAR(reinterpret_cast<const ANSICHAR*>(Credential->CredentialBlob), static_cast<int32>(Credential->CredentialBlobSize)));
	CredFree(Credential);
	return true;
}

bool GRCredentialStore::Write(const FString& Account, const FString& Secret, FString& OutError)
{
	const FTCHARToUTF8 Utf8(*Secret);
	FString TargetName = Target(Account);
	FString UserName = FPlatformProcess::UserName();

	CREDENTIALW Credential = {};
	Credential.Type = CRED_TYPE_GENERIC;
	Credential.TargetName = TargetName.GetCharArray().GetData();
	Credential.CredentialBlobSize = static_cast<DWORD>(Utf8.Length());
	Credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<ANSICHAR*>(Utf8.Get()));
	Credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
	Credential.UserName = UserName.GetCharArray().GetData();

	if (!CredWriteW(&Credential, 0))
	{
		OutError = Failure(TEXT("save"), GetLastError());
		return false;
	}
	return true;
}

bool GRCredentialStore::Delete(const FString& Account, FString& OutError)
{
	if (!CredDeleteW(*Target(Account), CRED_TYPE_GENERIC, 0))
	{
		const uint32 Error = GetLastError();
		if (Error != ERROR_NOT_FOUND)
		{
			OutError = Failure(TEXT("delete"), Error);
			return false;
		}
	}
	return true;
}

#else

#include "Auth/GRLibSecret.h"

namespace
{
	// Where earlier builds kept secrets: the editor's per-user config, unencrypted.
	const TCHAR* EditorConfigSection = TEXT("GameRebellion.Credentials");

	// An item that never exists: looking it up shows whether a keyring answers,
	// without unlocking anything.
	const TCHAR* KeyringCheckAccount = TEXT("keyring-check");

	/**
	 * The keyring when there is one, otherwise memory until the editor closes. The first
	 * time the keyring fails, the rest of the editor session uses memory, so a secret is
	 * never looked for in the other place.
	 */
	struct FLinuxCredentials
	{
		GRLibSecret::FApi Api;
		bool bChecked = false;
		FString Problem;
		TMap<FString, FString> InMemory;
	};

	FLinuxCredentials& LinuxCredentials()
	{
		static FLinuxCredentials Credentials;
		return Credentials;
	}

	void GiveUpOnKeyring(const ANSICHAR* Reason)
	{
		FLinuxCredentials& Credentials = LinuxCredentials();
		Credentials.Problem = UTF8_TO_TCHAR(Reason);
		UE_LOG(LogTemp, Warning, TEXT("[GameRebellion] No keyring for the sign-in (%s): it's kept only until the editor closes."), *Credentials.Problem);
	}

	/** False when the keyring failed: it's then given up for the session. */
	bool KeyringRead(const FString& Account, FString& OutSecret)
	{
		FLinuxCredentials& Credentials = LinuxCredentials();
		const FTCHARToUTF8 ServiceUtf8(GRCredentialStore::Service);
		const FTCHARToUTF8 AccountUtf8(*Account);
		ANSICHAR Error[512] = {};
		ANSICHAR* Secret = nullptr;
		if (!GRLibSecret::Lookup(Credentials.Api, ServiceUtf8.Get(), AccountUtf8.Get(), Secret, Error, sizeof(Error)))
		{
			GiveUpOnKeyring(Error);
			return false;
		}

		OutSecret.Empty();
		if (Secret)
		{
			OutSecret = UTF8_TO_TCHAR(Secret);
			Credentials.Api.PasswordFree(Secret); // Also wipes it.
		}
		return true;
	}

	bool KeyringWrite(const FString& Account, const FString& Secret)
	{
		FLinuxCredentials& Credentials = LinuxCredentials();
		const FTCHARToUTF8 ServiceUtf8(GRCredentialStore::Service);
		const FTCHARToUTF8 AccountUtf8(*Account);
		const FTCHARToUTF8 LabelUtf8(*FString::Printf(TEXT("GameRebellion sign-in for the Unreal Editor (%s)"), *Account));
		const FTCHARToUTF8 SecretUtf8(*Secret);
		ANSICHAR Error[512] = {};
		if (!GRLibSecret::Store(Credentials.Api, ServiceUtf8.Get(), AccountUtf8.Get(), LabelUtf8.Get(), SecretUtf8.Get(), Error, sizeof(Error)))
		{
			GiveUpOnKeyring(Error);
			return false;
		}
		return true;
	}

	bool KeyringDelete(const FString& Account, FString& OutError)
	{
		FLinuxCredentials& Credentials = LinuxCredentials();
		const FTCHARToUTF8 ServiceUtf8(GRCredentialStore::Service);
		const FTCHARToUTF8 AccountUtf8(*Account);
		ANSICHAR Error[512] = {};
		if (!GRLibSecret::Clear(Credentials.Api, ServiceUtf8.Get(), AccountUtf8.Get(), Error, sizeof(Error)))
		{
			GiveUpOnKeyring(Error);
			OutError = FString::Printf(TEXT("Couldn't delete the GameRebellion sign-in from the keyring: %s"), UTF8_TO_TCHAR(Error));
			return false;
		}
		return true;
	}
}

FString GRCredentialStore::KeyringProblem()
{
	FLinuxCredentials& Credentials = LinuxCredentials();
	if (!Credentials.bChecked)
	{
		Credentials.bChecked = true;
		ANSICHAR Error[512] = {};
		FString Ignored;
		if (!GRLibSecret::Load(Credentials.Api, Error, sizeof(Error)))
		{
			GiveUpOnKeyring(Error);
		}
		else
		{
			KeyringRead(KeyringCheckAccount, Ignored);
		}
	}
	return Credentials.Problem;
}

bool GRCredentialStore::IsSecure()
{
	return KeyringProblem().IsEmpty();
}

bool GRCredentialStore::Read(const FString& Account, FString& OutSecret, FString& OutError)
{
	OutSecret.Empty();
	MoveOutOfEditorConfig(Account);
	if (IsSecure() && KeyringRead(Account, OutSecret))
	{
		return true;
	}

	if (const FString* Secret = LinuxCredentials().InMemory.Find(Account))
	{
		OutSecret = *Secret;
	}
	return true;
}

bool GRCredentialStore::Write(const FString& Account, const FString& Secret, FString& OutError)
{
	FLinuxCredentials& Credentials = LinuxCredentials();
	if (GConfig->RemoveKey(EditorConfigSection, *Account, GEditorSettingsIni))
	{
		GConfig->Flush(false, GEditorSettingsIni);
	}
	if (IsSecure() && KeyringWrite(Account, Secret))
	{
		Credentials.InMemory.Remove(Account);
		return true;
	}

	Credentials.InMemory.Add(Account, Secret);
	return true;
}

bool GRCredentialStore::Delete(const FString& Account, FString& OutError)
{
	LinuxCredentials().InMemory.Remove(Account);
	if (GConfig->RemoveKey(EditorConfigSection, *Account, GEditorSettingsIni))
	{
		GConfig->Flush(false, GEditorSettingsIni);
	}
	return !IsSecure() || KeyringDelete(Account, OutError);
}

void GRCredentialStore::MoveOutOfEditorConfig(const FString& Account)
{
	FString Secret;
	if (!GConfig->GetString(EditorConfigSection, *Account, Secret, GEditorSettingsIni))
	{
		return;
	}

	GConfig->RemoveKey(EditorConfigSection, *Account, GEditorSettingsIni);
	GConfig->Flush(false, GEditorSettingsIni);
	if (!Secret.IsEmpty())
	{
		FString Ignored;
		Write(Account, Secret, Ignored);
	}
}

#endif

#endif // GR_EDITOR_SUPPORTED
