#pragma once

#include "Scene.h"
#include "Components.h"
#include "Entity.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <glm/glm.hpp>

#include "TomCat/Physics/Physics2D.h"

// Private to the Scene*.cpp translation units. Do not include from public headers.

namespace TomCat {
	static_assert(sizeof(Physics2D::BodyUserData::pointer) >= sizeof(uint64_t),
		"Butter body user data must be able to store a complete entity UUID value");
	static_assert(sizeof(Physics2D::JointUserData::pointer) >= sizeof(uint64_t));

	class SceneContactListener final : public Physics2D::ContactListener
	{
	public:
		enum class PendingType
		{
			Enter,
			Exit
		};

		struct EntityPair
		{
			uint64_t A = 0;
			uint64_t B = 0;
			bool IsTrigger = false;

			bool operator==(const EntityPair& other) const
			{
				return A == other.A && B == other.B && IsTrigger == other.IsTrigger;
			}
		};

		struct EntityPairHash
		{
			size_t operator()(const EntityPair& pair) const
			{
				const size_t first = std::hash<uint64_t>{}(pair.A);
				const size_t second = std::hash<uint64_t>{}(pair.B);
				const size_t pairHash = first ^ (second + 0x9e3779b9u + (first << 6) + (first >> 2));
				return pairHash ^ (std::hash<bool>{}(pair.IsTrigger) + 0x9e3779b9u
					+ (pairHash << 6) + (pairHash >> 2));
			}
		};

		struct PendingEvent
		{
			PendingType Type = PendingType::Enter;
			EntityPair Pair;
		};

		void BeginContact(Physics2D::Contact* contact) override
		{
			const std::optional<EntityPair> pair = GetEntityPair(contact);
			if (!pair)
				return;

			// Butter may report the same contact more than once during continuous
			// collision processing. Count each concrete contact only once.
			if (!m_ContactPairs.emplace(contact, *pair).second)
				return;

			size_t& activeCount = m_ActivePairCounts[*pair];
			++activeCount;
			if (m_InStep)
			{
				MarkStepPair(*pair);
				m_StepSawBegin.insert(*pair);
			}
		}

		void EndContact(Physics2D::Contact* contact) override
		{
			auto contactIt = m_ContactPairs.find(contact);
			if (contactIt == m_ContactPairs.end())
				return;

			const EntityPair pair = contactIt->second;
			m_ContactPairs.erase(contactIt);
			auto countIt = m_ActivePairCounts.find(pair);
			if (countIt == m_ActivePairCounts.end())
				return;

			if (countIt->second > 1)
			{
				--countIt->second;
			}
			else
				m_ActivePairCounts.erase(countIt);

			if (m_InStep)
			{
				MarkStepPair(pair);
				m_StepSawEnd.insert(pair);
			}
		}

		void BeginStep()
		{
			m_InStep = true;
			m_StepTouched.clear();
			m_StepTouchedSet.clear();
			m_StepSawBegin.clear();
			m_StepSawEnd.clear();
			m_StepInitialActive.clear();
			for (const EntityPair& pair : m_RebuildCarryActive)
			{
				m_StepInitialActive.insert(pair);
				MarkStepPair(pair);
			}
			m_RebuildCarryActive.clear();
			for (const auto& [pair, count] : m_ActivePairCounts)
				if (count > 0)
					m_StepInitialActive.insert(pair);
		}

		void EndStep()
		{
			if (!m_InStep)
				return;
			m_InStep = false;

			for (const EntityPair& pair : m_StepTouched)
			{
				const bool initiallyActive = m_StepInitialActive.find(pair) != m_StepInitialActive.end();
				const auto finalIt = m_ActivePairCounts.find(pair);
				const bool finallyActive = finalIt != m_ActivePairCounts.end() && finalIt->second > 0;
				if (!initiallyActive && finallyActive)
					m_PendingEvents.push_back({ PendingType::Enter, pair });
				else if (initiallyActive && !finallyActive)
					m_PendingEvents.push_back({ PendingType::Exit, pair });
				else if (!initiallyActive && !finallyActive
					&& m_StepSawBegin.find(pair) != m_StepSawBegin.end()
					&& m_StepSawEnd.find(pair) != m_StepSawEnd.end())
				{
					// Preserve a complete transient contact, but coalesce any number
					// of callbacks into one Enter followed by one Exit.
					m_PendingEvents.push_back({ PendingType::Enter, pair });
					m_PendingEvents.push_back({ PendingType::Exit, pair });
				}
			}

			m_StepInitialActive.clear();
			m_StepTouched.clear();
			m_StepTouchedSet.clear();
			m_StepSawBegin.clear();
			m_StepSawEnd.clear();
		}

		std::vector<PendingEvent> TakePendingEvents()
		{
			std::vector<PendingEvent> events;
			events.swap(m_PendingEvents);
			return events;
		}

		void PrepareForWorldRebuild()
		{
			for (const auto& [pair, count] : m_ActivePairCounts)
				if (count > 0)
					m_RebuildCarryActive.insert(pair);
			m_ContactPairs.clear();
			m_ActivePairCounts.clear();
			m_PendingEvents.clear();
			m_InStep = false;
			m_StepInitialActive.clear();
			m_StepTouched.clear();
			m_StepTouchedSet.clear();
			m_StepSawBegin.clear();
			m_StepSawEnd.clear();
		}

		void SeedExistingContacts(Physics2D::World* world)
		{
			if (!world)
				return;
			for (Physics2D::Contact* contact = world->GetContactList(); contact;
				contact = contact->GetNext())
			{
				if (!contact->IsTouching())
					continue;
				const std::optional<EntityPair> pair = GetEntityPair(contact);
				if (!pair || !m_ContactPairs.emplace(contact, *pair).second)
					continue;
				++m_ActivePairCounts[*pair];
			}
		}

		void DiscardEntity(UUID uuid)
		{
			const uint64_t value = static_cast<uint64_t>(uuid);
			auto containsEntity = [value](const EntityPair& pair)
			{
				return pair.A == value || pair.B == value;
			};

			m_PendingEvents.erase(std::remove_if(m_PendingEvents.begin(), m_PendingEvents.end(),
				[&](const PendingEvent& event) { return containsEntity(event.Pair); }),
				m_PendingEvents.end());
			for (auto it = m_ActivePairCounts.begin(); it != m_ActivePairCounts.end();)
			{
				if (containsEntity(it->first))
					it = m_ActivePairCounts.erase(it);
				else
					++it;
			}
			for (auto it = m_ContactPairs.begin(); it != m_ContactPairs.end();)
			{
				if (containsEntity(it->second))
					it = m_ContactPairs.erase(it);
				else
					++it;
			}
			auto eraseStepPairs = [&](auto& pairs)
			{
				for (auto it = pairs.begin(); it != pairs.end();)
				{
					if (containsEntity(*it))
						it = pairs.erase(it);
					else
						++it;
				}
			};
			eraseStepPairs(m_StepInitialActive);
			eraseStepPairs(m_StepTouchedSet);
			eraseStepPairs(m_StepSawBegin);
			eraseStepPairs(m_StepSawEnd);
			eraseStepPairs(m_RebuildCarryActive);
			m_StepTouched.erase(std::remove_if(m_StepTouched.begin(), m_StepTouched.end(),
				containsEntity), m_StepTouched.end());
		}

		void Clear()
		{
			m_ContactPairs.clear();
			m_ActivePairCounts.clear();
			m_PendingEvents.clear();
			m_InStep = false;
			m_StepInitialActive.clear();
			m_StepTouched.clear();
			m_StepTouchedSet.clear();
			m_StepSawBegin.clear();
			m_StepSawEnd.clear();
			m_RebuildCarryActive.clear();
		}

	private:
		void MarkStepPair(const EntityPair& pair)
		{
			if (m_StepTouchedSet.insert(pair).second)
				m_StepTouched.push_back(pair);
		}

		static std::optional<EntityPair> GetEntityPair(Physics2D::Contact* contact)
		{
			if (!contact || !contact->GetFixtureA() || !contact->GetFixtureB())
				return std::nullopt;

			Physics2D::Body* bodyA = contact->GetFixtureA()->GetBody();
			Physics2D::Body* bodyB = contact->GetFixtureB()->GetBody();
			if (!bodyA || !bodyB)
				return std::nullopt;

			const uint64_t uuidA = static_cast<uint64_t>(bodyA->GetUserData().pointer);
			const uint64_t uuidB = static_cast<uint64_t>(bodyB->GetUserData().pointer);
			if (uuidA == 0 || uuidB == 0 || uuidA == uuidB)
				return std::nullopt;

			return EntityPair{ std::min(uuidA, uuidB), std::max(uuidA, uuidB),
				contact->GetFixtureA()->IsSensor() || contact->GetFixtureB()->IsSensor() };
		}

		std::unordered_map<const Physics2D::Contact*, EntityPair> m_ContactPairs;
		std::unordered_map<EntityPair, size_t, EntityPairHash> m_ActivePairCounts;
		std::vector<PendingEvent> m_PendingEvents;
		bool m_InStep = false;
		std::unordered_set<EntityPair, EntityPairHash> m_StepInitialActive;
		std::vector<EntityPair> m_StepTouched;
		std::unordered_set<EntityPair, EntityPairHash> m_StepTouchedSet;
		std::unordered_set<EntityPair, EntityPairHash> m_StepSawBegin;
		std::unordered_set<EntityPair, EntityPairHash> m_StepSawEnd;
		std::unordered_set<EntityPair, EntityPairHash> m_RebuildCarryActive;
	};

	class SceneContactFilter2D final : public Physics2D::ContactFilter
	{
	public:
		explicit SceneContactFilter2D(Scene* scene)
			: m_Scene(scene)
		{
		}

		bool ShouldCollide(Physics2D::Fixture* fixtureA, Physics2D::Fixture* fixtureB) override
		{
			// Fixture category/mask filtering remains an independent first gate.
			if (!Physics2D::ContactFilter::ShouldCollide(fixtureA, fixtureB))
				return false;
			if (!m_Scene || !fixtureA || !fixtureB
				|| !fixtureA->GetBody() || !fixtureB->GetBody())
				return false;

			const UUID uuidA(static_cast<uint64_t>(
				fixtureA->GetBody()->GetUserData().pointer));
			const UUID uuidB(static_cast<uint64_t>(
				fixtureB->GetBody()->GetUserData().pointer));
			Entity entityA = m_Scene->FindEntityByUUID(uuidA);
			Entity entityB = m_Scene->FindEntityByUUID(uuidB);
			if (!entityA || !entityB || !entityA.HasComponent<EntityMetadata>()
				|| !entityB.HasComponent<EntityMetadata>())
				return false;

			const uint8_t layerA = entityA.GetComponent<EntityMetadata>().Layer;
			const uint8_t layerB = entityB.GetComponent<EntityMetadata>().Layer;
			// Project files and cooked packages reject asymmetric matrices. Requiring
			// both directed bits here also keeps direct Scene API input deterministic.
			return m_Scene->m_Physics2DSettings.CanLayersCollide(layerA, layerB)
				&& m_Scene->m_Physics2DSettings.CanLayersCollide(layerB, layerA);
		}

	private:
		Scene* m_Scene = nullptr;
	};

	namespace SceneDetail {

		inline bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		inline bool IsFinite(const glm::vec2& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y);
		}

		inline bool IsFinite(const glm::mat4& value)
		{
			for (glm::length_t column = 0; column < 4; ++column)
			{
				for (glm::length_t row = 0; row < 4; ++row)
				{
					if (!std::isfinite(value[column][row]))
						return false;
				}
			}
			return true;
		}

		void HydrateSpriteAnimatorController(SpriteAnimator& animator);

	}
}
