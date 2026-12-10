#include "WebPersistence.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include "WebPersistenceJs.h"
#include <vector>

// The browser module is installed into the Emscripten module object. The
// calls below run inside the module scope, so they reach FS and IndexedDB
// without any host cooperation.
//
// The UTF-8 strings are decoded in the browser with TextDecoder and the
// diagnostic is written back into a buffer the caller owns, so the module
// does not depend on the Emscripten string helpers: their availability in
// the module scope changed with LEGACY_RUNTIME, and EM_JS_DEPS does not
// exist in every Emscripten release.
EM_JS(int, tc_web_persistence_boot, (const char* dataRoot, const char* watchDirectory), {
	const api = Module['tomcatPersistence'];
	if (!api) return -1;
	const decode = (ptr) => {
		let end = ptr;
		while (HEAPU8[end]) ++end;
		// Copy out of the WASM heap so TextDecoder works even on SharedArrayBuffer (pthreads).
		return new TextDecoder('utf-8').decode(HEAPU8.slice(ptr, end));
	};
	return api.boot(decode(dataRoot), decode(watchDirectory));
});

EM_JS(int, tc_web_persistence_poll, (), {
	const api = Module['tomcatPersistence'];
	return api ? api.poll() : 0;
});

EM_JS(int, tc_web_persistence_flush, (), {
	const api = Module['tomcatPersistence'];
	return api ? api.flush() : 0;
});

EM_JS(int, tc_web_persistence_ready, (), {
	const api = Module['tomcatPersistence'];
	return api && api.isReady() ? 1 : 0;
});

EM_JS(int, tc_web_persistence_has_error, (), {
	const api = Module['tomcatPersistence'];
	return api && api.hasError() ? 1 : 0;
});

// Copies the pending diagnostic into the caller's buffer as UTF-8 and
// returns its length. The caller owns the buffer, so the browser never
// allocates memory the engine has to release.
EM_JS(int, tc_web_persistence_take_error, (char* buffer, int capacity), {
	const api = Module['tomcatPersistence'];
	if (!api || !buffer || capacity <= 0) return 0;
	const message = api.takeError();
	if (!message) return 0;
	const bytes = new TextEncoder().encode(message);
	const count = Math.min(bytes.length, capacity - 1);
	HEAPU8.set(bytes.subarray(0, count), buffer);
	HEAPU8[buffer + count] = 0;
	return count;
});
#endif

namespace TomCat::Web {

	bool Persistence::Initialize(const std::filesystem::path& dataRoot,
		const std::filesystem::path& watchDirectory, std::string& error)
	{
		error.clear();
#ifdef __EMSCRIPTEN__
		// Installing the module is idempotent: a second boot keeps the mount.
		emscripten_run_script(TomCat::Web::kPersistenceModuleSource);
		const int status = tc_web_persistence_boot(dataRoot.string().c_str(),
			watchDirectory.string().c_str());
		if (status != 0)
		{
			error = TakeBrowserError();
			if (error.empty())
				error = "The browser refused to mount the IndexedDB file system on " +
					dataRoot.string();
			return false;
		}
		m_Installed = true;
		return true;
#else
		(void)dataRoot;
		(void)watchDirectory;
		return true;
#endif
	}

	std::string Persistence::Poll()
	{
		if (!m_Installed) return {};
#ifdef __EMSCRIPTEN__
		tc_web_persistence_poll();
		return TakeBrowserError();
#else
		return {};
#endif
	}

	void Persistence::Flush()
	{
		if (!m_Installed) return;
#ifdef __EMSCRIPTEN__
		tc_web_persistence_flush();
#endif
	}

	bool Persistence::IsReady() const
	{
		if (!m_Installed) return true;
#ifdef __EMSCRIPTEN__
		return tc_web_persistence_ready() != 0;
#else
		return true;
#endif
	}

	std::string Persistence::TakeBrowserError()
	{
#ifdef __EMSCRIPTEN__
		if (!tc_web_persistence_has_error()) return {};
		std::vector<char> buffer(1024);
		const int written = tc_web_persistence_take_error(buffer.data(),
			static_cast<int>(buffer.size()));
		if (written <= 0) return {};
		return std::string(buffer.data(), static_cast<size_t>(written));
#else
		return {};
#endif
	}

}
