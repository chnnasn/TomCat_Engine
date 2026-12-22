#pragma once
#include "TomCat/Module/ModuleSystem.h"
#include <algorithm>
#include <functional>

namespace TomCat {
    // Shared by startup and CLI preflight. No module code is loaded here.
    inline bool ResolveModuleOrder(const std::vector<std::pair<std::filesystem::path, ModuleManifest>>& discovered,
        TomCatModule::HostKind host, std::vector<size_t>& order, std::string& error)
    {
        order.clear();
        error.clear();
		std::vector<uint8_t> state(discovered.size());
		std::function<bool(size_t)> visit = [&](size_t index)
		{
			if (state[index] == 2) return true;
			if (state[index] == 1) { error = "cyclic module dependency"; return false; }
			state[index] = 1;
			for (const auto& name : discovered[index].second.Dependencies)
			{
				const auto found = std::find_if(discovered.begin(), discovered.end(),
					[&](const auto& value) { return value.second.Name == name && value.second.Enabled; });
				if (found == discovered.end() || (host == TomCatModule::HostKind::Player && !found->second.Runtime))
				{ error = "missing or unavailable module dependency: " + name; return false; }
				if (!visit(static_cast<size_t>(found - discovered.begin()))) return false;
			}
			state[index] = 2; order.push_back(index); return true;
		};
		for (size_t index = 0; index < discovered.size(); ++index)
			if (discovered[index].second.Enabled
				&& (host != TomCatModule::HostKind::Player || discovered[index].second.Runtime)
				&& !visit(index)) return false;
        return true;
    }
}
