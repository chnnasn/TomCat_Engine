#pragma once

#include <string>
#include <cstdint>

namespace TomCat::AutomationAssets {
    bool Supports(const std::string& extension);
    std::string Schema(const std::string& extension, uint64_t clip);
    bool Check(const std::string& extension, const std::string& source, std::string& error);
}
