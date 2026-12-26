#include "tcpch.h"
#include "PhysicsRecorder.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Physics3D/Physics3DWorld.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include <algorithm>
#include <bit>

namespace TomCat {
PhysicsRecorder& PhysicsRecorder::Get()
{
	static thread_local PhysicsRecorder recorder;
	return recorder;
}

void PhysicsRecorder::Start(Scene& scene)
{
	m_Source = &scene;
	m_Frames.clear();
	m_Dropped = m_Bodies = m_Step = 0;
}

void PhysicsRecorder::Capture(Scene& scene, const Physics3DWorld& world)
{
	if (m_Source != &scene) return;
	constexpr size_t Limit = 300000;
	Frame frame{ ++m_Step };
	auto& registry = scene.GetRegistry();
	for (auto raw : registry.view<ID, Transform>())
	{
		const auto* character = registry.try_get<CharacterController3D>(raw);
		const auto* rigid = registry.try_get<Rigidbody3D>(raw);
		if (!(character && character->Enabled) && !(rigid && rigid->Enabled)) continue;
		const auto id = registry.get<ID>(raw).id;
		Body body{ id, registry.get<Transform>(raw)._Translation, {}, 0 };
		if (character && character->Enabled)
		{
			body.Flags = character->CollisionFlags;
			body.Velocity = character->Velocity;
		}
		else if (!world.GetLinearVelocity(id, body.Velocity)) continue;
		if (frame.Bodies.size() == Limit) { ++m_Dropped; return; }
		frame.Bodies.push_back(body);
	}
	if (frame.Bodies.empty()) return;
	std::ranges::sort(frame.Bodies, {}, &Body::Id);
	while (m_Frames.size() >= 600 || m_Bodies+frame.Bodies.size()>Limit)
	{
		m_Bodies -= m_Frames.front().Bodies.size();
		m_Frames.pop_front();
		++m_Dropped;
	}
	m_Bodies += frame.Bodies.size();
	m_Frames.push_back(std::move(frame));
}

bool PhysicsRecorder::Save(const std::filesystem::path& path, std::string& error) const
{
	// Same little-endian v1 wire format as TomCat.PhysicsCapture. No struct padding.
	std::string bytes;
	bytes.reserve(20+m_Frames.size()*12+m_Bodies*36);
	auto write = [&](auto value) {
		auto b=std::bit_cast<std::array<char,sizeof(value)>>(value);
		if constexpr (std::endian::native==std::endian::big) std::reverse(b.begin(),b.end());
		bytes.append(b.data(), b.size());
	};
	write(0x50434354u); write(1u); write(uint32_t(m_Frames.size())); write(m_Dropped);
	for (auto& frame : m_Frames)
	{
		write(frame.Step); write(uint32_t(frame.Bodies.size()));
		for (auto& b : frame.Bodies)
		{
			write(b.Id);
			for (float v : {b.Position.x,b.Position.y,b.Position.z,b.Velocity.x,b.Velocity.y,b.Velocity.z}) write(v);
			write(b.Flags);
		}
	}
	return FileSystem::WriteFileAtomically(path,bytes,error);
}
}
