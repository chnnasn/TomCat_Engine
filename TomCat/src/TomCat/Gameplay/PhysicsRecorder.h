#pragma once
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace TomCat {
class Scene;
class Physics3DWorld;

// Main-thread capture. No physics objects or entity handles escape the simulation boundary.
class PhysicsRecorder
{
public:
	struct Body { uint64_t Id; glm::vec3 Position, Velocity; uint32_t Flags; };
	struct Frame { uint64_t Step; std::vector<Body> Bodies; };
	static PhysicsRecorder& Get();
	void Start(Scene& scene);
	void Stop() { m_Source = nullptr; }
	void Detach(Scene& scene) { if (m_Source == &scene) Stop(); }
	bool Recording() const { return m_Source != nullptr; }
	void Capture(Scene& scene, const Physics3DWorld& world);
	bool Save(const std::filesystem::path& path, std::string& error) const;
	const auto& Frames() const { return m_Frames; }
	uint64_t Dropped() const { return m_Dropped; }
private:
	Scene* m_Source = nullptr;
	std::deque<Frame> m_Frames;
	uint64_t m_Step = 0, m_Dropped = 0;
	size_t m_Bodies = 0;
};
}
