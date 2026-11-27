#pragma once

// libsecret's Secret Service calls for the Linux credential store (GRCredentialStore.cpp):
// GNOME Keyring, KDE Wallet, KeePassXC. Loaded with dlopen on first use, so there's no
// link-time dependency and a machine without libsecret only loses the keyring.
//
// Only the "v" variants, which take a GHashTable of attributes: the others take C
// varargs. No engine types, so it can be tried against a real keyring outside Unreal.
// Linux only.

#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>

namespace GRLibSecret
{
	/** GLib's GError. */
	struct FGError
	{
		unsigned int Domain;
		int Code;
		char* Message;
	};

	struct FApi
	{
		void* (*SchemaNewv)(const char* Name, int Flags, void* AttributeNamesAndTypes) = nullptr;
		void (*SchemaUnref)(void* Schema) = nullptr;
		int (*PasswordStorevSync)(const void* Schema, void* Attributes, const char* Collection, const char* Label, const char* Password, void* Cancellable, FGError** Error) = nullptr;
		char* (*PasswordLookupvSync)(const void* Schema, void* Attributes, void* Cancellable, FGError** Error) = nullptr;
		int (*PasswordClearvSync)(const void* Schema, void* Attributes, void* Cancellable, FGError** Error) = nullptr;
		void (*PasswordFree)(char* Password) = nullptr;
		void* (*HashTableNew)(void* HashFunc, void* KeyEqualFunc) = nullptr;
		void (*HashTableInsert)(void* Table, void* Key, void* Value) = nullptr;
		void (*HashTableUnref)(void* Table) = nullptr;
		void (*ErrorFree)(FGError* Error) = nullptr;

		// Passed by address to HashTableNew.
		void* StrHash = nullptr;
		void* StrEqual = nullptr;
	};

	template <typename T>
	inline bool FindFunction(void* Library, const char* Name, T& Out, char* Error, size_t ErrorSize)
	{
		Out = reinterpret_cast<T>(dlsym(Library, Name));
		if (!Out)
		{
			snprintf(Error, ErrorSize, "%s is missing: libsecret or GLib is too old", Name);
			return false;
		}
		return true;
	}

	/** Loads the functions; false with the reason in Error when libsecret or GLib is missing. */
	inline bool Load(FApi& Api, char* Error, size_t ErrorSize)
	{
		// Never closed: the functions are used for the rest of the session.
		void* Secret = dlopen("libsecret-1.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!Secret)
		{
			snprintf(Error, ErrorSize, "libsecret isn't installed");
			return false;
		}

		void* GLib = dlopen("libglib-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!GLib)
		{
			snprintf(Error, ErrorSize, "GLib isn't installed");
			return false;
		}

		return FindFunction(Secret, "secret_schema_newv", Api.SchemaNewv, Error, ErrorSize)
			&& FindFunction(Secret, "secret_schema_unref", Api.SchemaUnref, Error, ErrorSize)
			&& FindFunction(Secret, "secret_password_storev_sync", Api.PasswordStorevSync, Error, ErrorSize)
			&& FindFunction(Secret, "secret_password_lookupv_sync", Api.PasswordLookupvSync, Error, ErrorSize)
			&& FindFunction(Secret, "secret_password_clearv_sync", Api.PasswordClearvSync, Error, ErrorSize)
			&& FindFunction(Secret, "secret_password_free", Api.PasswordFree, Error, ErrorSize)
			&& FindFunction(GLib, "g_hash_table_new", Api.HashTableNew, Error, ErrorSize)
			&& FindFunction(GLib, "g_hash_table_insert", Api.HashTableInsert, Error, ErrorSize)
			&& FindFunction(GLib, "g_hash_table_unref", Api.HashTableUnref, Error, ErrorSize)
			&& FindFunction(GLib, "g_error_free", Api.ErrorFree, Error, ErrorSize)
			&& FindFunction(GLib, "g_str_hash", Api.StrHash, Error, ErrorSize)
			&& FindFunction(GLib, "g_str_equal", Api.StrEqual, Error, ErrorSize);
	}

	/**
	 * The schema and the attributes that name one item: service and account, as on macOS
	 * and Windows, so `secret-tool lookup service <Service> account <Account>` finds it too.
	 * The strings must outlive the query.
	 */
	class FQuery
	{
	public:
		FQuery(const FApi& InApi, const char* Service, const char* Account)
			: Api(InApi)
		{
			// The values are SECRET_SCHEMA_ATTRIBUTE_STRING, which is 0.
			Types = Api.HashTableNew(Api.StrHash, Api.StrEqual);
			Api.HashTableInsert(Types, const_cast<char*>("service"), nullptr);
			Api.HashTableInsert(Types, const_cast<char*>("account"), nullptr);
			Schema = Api.SchemaNewv(Service, 0, Types); // SECRET_SCHEMA_NONE: items also match on the schema name.

			Attributes = Api.HashTableNew(Api.StrHash, Api.StrEqual);
			Api.HashTableInsert(Attributes, const_cast<char*>("service"), const_cast<char*>(Service));
			Api.HashTableInsert(Attributes, const_cast<char*>("account"), const_cast<char*>(Account));
		}

		~FQuery()
		{
			if (Schema)
			{
				Api.SchemaUnref(Schema);
			}
			Api.HashTableUnref(Attributes);
			Api.HashTableUnref(Types);
		}

		FQuery(const FQuery&) = delete;
		FQuery& operator=(const FQuery&) = delete;

		const FApi& Api;
		void* Types = nullptr;
		void* Attributes = nullptr;
		void* Schema = nullptr;
	};

	/** True when there was no error; otherwise copies its message to Error and frees it. */
	inline bool Succeeded(const FApi& Api, FGError* GError, char* Error, size_t ErrorSize)
	{
		if (!GError)
		{
			return true;
		}
		snprintf(Error, ErrorSize, "%s", GError->Message ? GError->Message : "unknown error");
		Api.ErrorFree(GError);
		return false;
	}

	/**
	 * Looks the item up. OutSecret is null when there's none; otherwise free it with
	 * Api.PasswordFree, which also wipes it. False with Error set when the keyring failed.
	 */
	inline bool Lookup(const FApi& Api, const char* Service, const char* Account, char*& OutSecret, char* Error, size_t ErrorSize)
	{
		OutSecret = nullptr;
		FQuery Query(Api, Service, Account);
		if (!Query.Schema)
		{
			snprintf(Error, ErrorSize, "libsecret rejected the item's schema");
			return false;
		}

		FGError* GError = nullptr;
		OutSecret = Api.PasswordLookupvSync(Query.Schema, Query.Attributes, nullptr, &GError);
		return Succeeded(Api, GError, Error, ErrorSize);
	}

	/** Saves the secret in the default keyring, replacing the item with the same attributes. */
	inline bool Store(const FApi& Api, const char* Service, const char* Account, const char* Label, const char* Secret, char* Error, size_t ErrorSize)
	{
		FQuery Query(Api, Service, Account);
		if (!Query.Schema)
		{
			snprintf(Error, ErrorSize, "libsecret rejected the item's schema");
			return false;
		}

		FGError* GError = nullptr;
		const int bStored = Api.PasswordStorevSync(Query.Schema, Query.Attributes, nullptr, Label, Secret, nullptr, &GError);
		if (!Succeeded(Api, GError, Error, ErrorSize))
		{
			return false;
		}
		if (!bStored)
		{
			snprintf(Error, ErrorSize, "the keyring didn't save it");
			return false;
		}
		return true;
	}

	/** Removes the item; true when there was none. */
	inline bool Clear(const FApi& Api, const char* Service, const char* Account, char* Error, size_t ErrorSize)
	{
		FQuery Query(Api, Service, Account);
		if (!Query.Schema)
		{
			snprintf(Error, ErrorSize, "libsecret rejected the item's schema");
			return false;
		}

		FGError* GError = nullptr;
		Api.PasswordClearvSync(Query.Schema, Query.Attributes, nullptr, &GError); // False with no error: nothing to remove.
		return Succeeded(Api, GError, Error, ErrorSize);
	}
}
