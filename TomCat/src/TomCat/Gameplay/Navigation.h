#pragma once
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace TomCat {
class Scene;
struct AgentProfile
{
	float Radius = .4f, Height = 1.8f, Climb = .3f, Slope = 45, Cell = .2f, CellHeight = .1f;
};
struct NavigationGeometry
{
	std::vector<float> Vertices;
	std::vector<int> Indices;
	void AddBox(const glm::mat4& transform, glm::vec3 center, glm::vec3 halfSize);
	static NavigationGeometry FromScene(Scene& scene);
};
enum class PathStatus { Complete, Partial, Unreachable, Stale };
struct NavigationPath
{
	uint64_t Revision = 0;
	PathStatus Status = PathStatus::Unreachable;
	std::vector<glm::vec3> Corners;
};
class NavigationMesh
{
public:
	// Optional world XZ raster window for a single leg in a large streamed world.
	bool Bake(const NavigationGeometry& geo, const AgentProfile& profile = {},
		std::optional<glm::vec4> window = {});
	NavigationPath Find(glm::vec3 from, glm::vec3 to, uint64_t revision = 0) const;
	uint64_t Revision() const { return m_Revision; }
private:
	struct Data;
	std::shared_ptr<Data> m_Data;
	uint64_t m_Revision = 0;
};
}
