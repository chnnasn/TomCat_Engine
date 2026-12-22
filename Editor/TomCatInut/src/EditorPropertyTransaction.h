#pragma once

#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Entity.h"
#include <type_traits>
#include <vector>

namespace TomCat::EditorProperties {

// A multi-selection edit is one operation. Preserve all selected values when a
// later target rejects the value, including a setter that mutates before failure.
inline bool SetAll(const PropertyDescriptor& property, const std::vector<Entity>& targets,
    const PropertyValue& value, std::string& error, int editedAxis = -1)
{
    std::vector<PropertyValue> before;
    before.reserve(targets.size());
    for (Entity target : targets) before.push_back(property.Get(target));
    size_t attempted = 0;
    for (Entity target : targets)
    {
        // A mixed vector edit only writes the axis under the pointer. Other
        // components may have a different value on every selected entity.
        auto apply = [&] {
            if (editedAxis < 0) return property.Set(target, value, error);
            PropertyValue merged = before[attempted-1];
            auto merge = [&](auto* dst) {
                if (!dst || editedAxis >= dst->length()) return false;
                const auto* src = std::get_if<std::decay_t<decltype(*dst)>>(&value);
                if (!src) return false;
                (*dst)[editedAxis] = (*src)[editedAxis];
                return true;
            };
            if (!merge(std::get_if<glm::vec2>(&merged)) && !merge(std::get_if<glm::vec3>(&merged)) &&
                !merge(std::get_if<glm::vec4>(&merged))) {
                error = "Invalid property axis";
                return false;
            }
            return property.Set(target, merged, error);
        };
        ++attempted;
        if (apply()) continue;
        for (size_t i = attempted; i > 0; --i)
        {
            std::string rollback;
            if (!property.Set(targets[i - 1], before[i - 1], rollback))
                error += "; rollback failed: " + rollback;
        }
        return false;
    }
    error.clear();
    return true;
}

}
