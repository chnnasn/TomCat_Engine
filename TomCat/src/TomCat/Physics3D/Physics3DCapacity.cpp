#include "tcpch.h"
#include "TomCat/Physics3D/Physics3DEvents.h"

namespace TomCat {

	namespace {

#ifdef TC_PLATFORM_WEB
		// The web build keeps the conservative defaults so a low-memory
		// device never allocates a desktop-sized simulation, and runs Jolt on
		// a single-threaded job system.
		constexpr uint32_t kDefaultMaxBodies = 8192u;
		constexpr uint32_t kDefaultMaxBodyPairs = 8192u;
		constexpr uint32_t kDefaultMaxContactConstraints = 2048u;
		constexpr uint32_t kMaxWorkerThreads = 1u;
#else
		constexpr uint32_t kDefaultMaxBodies = 65536u;
		constexpr uint32_t kDefaultMaxBodyPairs = 65536u;
		constexpr uint32_t kDefaultMaxContactConstraints = 10240u;
		constexpr uint32_t kMaxWorkerThreads = static_cast<uint32_t>(Physics3DMaximumWorkerThreads);
#endif

	}

	Physics3DCapacity ResolvePhysics3DCapacity(const Physics3DSettings& settings)
	{
		Physics3DCapacity capacity;
		capacity.MaxBodies = settings.MaxBodies > 0 ? settings.MaxBodies : kDefaultMaxBodies;
		capacity.MaxBodyPairs = settings.MaxBodyPairs > 0 ? settings.MaxBodyPairs : kDefaultMaxBodyPairs;
		capacity.MaxContactConstraints = settings.MaxContactConstraints > 0
			? settings.MaxContactConstraints : kDefaultMaxContactConstraints;
		capacity.WorkerThreads = settings.WorkerThreads > 0
			? static_cast<uint32_t>(settings.WorkerThreads) : 0u;

		// The backend cannot honour more than these values; clamping keeps the
		// world alive and the caller reports the downgrade.
		auto clamp = [&capacity](uint32_t& value, uint32_t limit)
		{
			if (value > limit)
			{
				value = limit;
				capacity.Clamped = true;
			}
		};
		clamp(capacity.MaxBodies, Physics3DMaximumBodies);
		clamp(capacity.MaxBodyPairs, Physics3DMaximumBodyPairs);
		clamp(capacity.MaxContactConstraints, Physics3DMaximumContactConstraints);
		clamp(capacity.WorkerThreads, kMaxWorkerThreads);
		return capacity;
	}

	std::string DescribePhysics3DCapacityClamp(const Physics3DSettings& requested,
		const Physics3DCapacity& effective)
	{
		std::string report;
		const auto append = [&report](const char* name, uint32_t requestedValue,
			uint32_t effectiveValue)
		{
			// A zero request means "use the platform default", not a clamp.
			if (requestedValue == 0 || effectiveValue >= requestedValue)
				return;
			if (!report.empty())
				report += ", ";
			report += name;
			report += " ";
			report += std::to_string(requestedValue);
			report += " -> ";
			report += std::to_string(effectiveValue);
		};
		append("MaxBodies", requested.MaxBodies, effective.MaxBodies);
		append("MaxBodyPairs", requested.MaxBodyPairs, effective.MaxBodyPairs);
		append("MaxContactConstraints", requested.MaxContactConstraints,
			effective.MaxContactConstraints);
		append("WorkerThreads",
			requested.WorkerThreads > 0 ? static_cast<uint32_t>(requested.WorkerThreads) : 0u,
			effective.WorkerThreads);
		return report;
	}

}
