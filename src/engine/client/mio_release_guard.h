#ifndef ENGINE_CLIENT_MIO_RELEASE_GUARD_H
#define ENGINE_CLIENT_MIO_RELEASE_GUARD_H
#include <base/detect.h>
#include <base/hash_ctxt.h>
#include <base/io.h>

#include <engine/external/ed25519/ed25519.h>

#include <cstring>
#include <string>
#if defined(CONF_MIO_HARDENED_RELEASE)
#include <generated/mio_release_key.h>
#endif
#if defined(CONF_PLATFORM_LINUX)
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#elif defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

// clang-format off
#include <windows.h>
#include <werapi.h>
// clang-format on
#endif

namespace MioReleaseGuard
{
	struct SProtection
	{
		bool m_CoreDisabled = false;
		bool m_AttachRestricted = false;
		bool m_WerHeapDisabled = false;
	};
	inline SProtection RestrictDumps()
	{
		SProtection Result;
#if defined(CONF_PLATFORM_LINUX)
		rlimit Limit{0, 0};
		Result.m_CoreDisabled = setrlimit(RLIMIT_CORE, &Limit) == 0;
		Result.m_AttachRestricted = prctl(PR_SET_DUMPABLE, 0L) == 0;
#elif defined(CONF_FAMILY_WINDOWS)
		Result.m_WerHeapDisabled = SUCCEEDED(WerSetFlags(WER_FAULT_REPORTING_FLAG_NOHEAP));
#endif
		return Result;
	}
	inline std::string ExecutablePath()
	{
#if defined(CONF_PLATFORM_LINUX)
		char aPath[4096];
		const ssize_t Size = readlink("/proc/self/exe", aPath, sizeof(aPath) - 1);
		if(Size <= 0 || Size >= ssize_t(sizeof(aPath) - 1))
			return {};
		aPath[Size] = 0;
		return aPath;
#elif defined(CONF_FAMILY_WINDOWS)
		wchar_t aPath[32768];
		const DWORD Size = GetModuleFileNameW(nullptr, aPath, std::size(aPath));
		if(Size == 0 || Size >= std::size(aPath))
			return {};
		const auto Path = windows_wide_to_utf8(aPath);
		return Path ? *Path : std::string();
#else
		return {};
#endif
	}
	inline bool VerifyFile(const char *pPath, const unsigned char *pPublicKey)
	{
		const std::string SignaturePath = std::string(pPath) + ".integrity";
		IOHANDLE Signature = io_open(SignaturePath.c_str(), IOFLAG_READ);
		if(!Signature)
			return false;
		unsigned char aRecord[104];
		const bool Read = io_length(Signature) == sizeof(aRecord) && io_read(Signature, aRecord, sizeof(aRecord)) == sizeof(aRecord) && !io_error(Signature);
		io_close(Signature);
		if(!Read || std::memcmp(aRecord, "MIOREL01", 8) != 0 || ed25519_verify(aRecord + 40, aRecord, 40, pPublicKey) != 1)
			return false;
		IOHANDLE File = io_open(pPath, IOFLAG_READ);
		if(!File)
			return false;
		SHA256_CTX Context;
		sha256_init(&Context);
		unsigned char aBuffer[65536];
		unsigned Count;
		while((Count = io_read(File, aBuffer, sizeof(aBuffer))) != 0)
			sha256_update(&Context, aBuffer, Count);
		const bool Ok = !io_error(File);
		io_close(File);
		const auto Digest = sha256_finish(&Context);
		return Ok && std::memcmp(aRecord + 8, Digest.data, sizeof(Digest.data)) == 0;
	}
	inline bool VerifyCurrentRelease()
	{
#if defined(CONF_MIO_HARDENED_RELEASE)
		const auto Path = ExecutablePath();
		return !Path.empty() && VerifyFile(Path.c_str(), g_aMioReleasePublicKey);
#else
		return true;
#endif
	}
}
#endif
