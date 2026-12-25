#pragma once
#include "TomCat/Asset/AssetRegistry.h"
#include "TomCat/Utils/FileSystemUtils.h"

namespace TomCat::AuthoringRecovery
{
	inline std::filesystem::path Path(const AssetRegistry& registry, AssetHandle handle)
	{
		if (!uint64_t(handle) || registry.GetLibraryDirectory().empty()) return {};
		return registry.GetLibraryDirectory() / ("Recovery-" + std::to_string(uint64_t(handle)) + ".bak");
	}

	inline bool KeepPrevious(const AssetRegistry& registry, AssetHandle handle,
		std::string_view previous, std::string& error)
	{
		const auto path=Path(registry,handle);
		if (path.empty() || previous.empty()) { error="Missing recovery source or project library"; return false; }
		if (FileSystem::WriteFileAtomically(path,previous,error)) return true;
		error="Could not preserve previous asset: "+error;
		return false;
	}
}
