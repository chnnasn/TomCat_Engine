#pragma once

#include <filesystem>
#include <string>

namespace TomCat::Web {

	// Browser side persistence for the Web player.
	//
	// Emscripten's MEMFS is session local, so the player mounts an IndexedDB
	// backed file system on the per game data root. The restore of the
	// persisted data runs once at boot and every later save write is flushed
	// with FS.syncfs(false, callback), which keeps the saves across reloads.
	class Persistence
	{
	public:
		// Installs the browser module, mounts the IndexedDB file system on the
		// data root and starts the restore of the persisted data. The watch
		// directory is the save directory whose changes trigger a flush.
		// Returns false and fills error when the browser refused the mount.
		bool Initialize(const std::filesystem::path& dataRoot,
			const std::filesystem::path& watchDirectory, std::string& error);

		// Detects new save writes and flushes them to IndexedDB. Returns an
		// empty string when the browser reported no failure, otherwise the
		// browser diagnostic.
		[[nodiscard]] std::string Poll();

		// Requests a final flush. The browser writes asynchronously, so the
		// host has to keep the module alive until the write settled.
		void Flush();

		// True once the restore of the persisted data finished.
		[[nodiscard]] bool IsReady() const;

	private:
		[[nodiscard]] std::string TakeBrowserError();

		bool m_Installed = false;
	};

}
