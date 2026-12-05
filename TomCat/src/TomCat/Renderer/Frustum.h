#pragma once
#include <glm/glm.hpp>
#include <array>
#include <cmath>

namespace TomCat {
    struct RenderBounds {
        glm::vec3 Center{}, Extent{};
        bool Valid = false;

        static RenderBounds Transform(const glm::vec3& lo, const glm::vec3& hi, const glm::mat4& model)
        {
            const glm::vec3 half = (hi - lo) * 0.5f;
            return {glm::vec3(model * glm::vec4((lo + hi) * 0.5f, 1)),
                glm::abs(glm::vec3(model[0])) * half.x + glm::abs(glm::vec3(model[1])) * half.y
                    + glm::abs(glm::vec3(model[2])) * half.z, true};
        }
    };

    class Frustum {
    public:
        explicit Frustum(const glm::mat4& vp, bool zeroToOne = false)
        {
            const auto rows = glm::transpose(vp);
            m_Planes = {rows[3]+rows[0], rows[3]-rows[0], rows[3]+rows[1],
                rows[3]-rows[1], zeroToOne ? rows[2] : rows[3]+rows[2], rows[3]-rows[2]};
            for (auto& plane : m_Planes) {
                float length = glm::length(glm::vec3(plane));
                if (length > 0) plane /= length;
            }
        }

        bool Intersects(const RenderBounds& box) const
        {
            if (!box.Valid) return true;
            for (const auto& plane : m_Planes) {
                const glm::vec3 n(plane);
                const float radius = glm::dot(glm::abs(n), box.Extent);
                if (glm::dot(n, box.Center) + plane.w + radius < -1e-5f) return false;
            }
            return true;
        }
    private:
        std::array<glm::vec4, 6> m_Planes;
    };
}
