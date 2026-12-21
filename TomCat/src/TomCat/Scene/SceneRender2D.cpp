#include "tcpch.h"
#include "Scene.h"
#include "Entity.h"
#include "Advanced2D.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Asset/AssetManager.h"

namespace TomCat {
		void Scene::Render2DComponents(const glm::mat4& viewProjection,
			RuntimeUIVisibilityMode visibility)
		{
			auto& scene=*this;
            auto& registry=m_Registry;
            auto& chunks=m_ChunkCache;
			auto isVisible = [&scene, visibility](ekit::Entity value)
			{
				Entity entity(value, &scene);
				return visibility == RuntimeUIVisibilityMode::Editor
					? scene.IsVisibleInEditorScene(entity)
					: scene.IsActiveInHierarchy(entity);
			};
			glm::vec3 ambientLight(1.0f);
			std::vector<Renderer2D::PointLightData> pointLights;
			bool hasLighting = false;
			auto lightView = registry.view<Transform, Light2D>();
			for (const ekit::Entity entity : lightView)
			{
				const Light2D& light = lightView.get<Light2D>(entity);
				if (!isVisible(entity) || !light.Enabled || light.Intensity <= 0.0f)
					continue;
				if (!hasLighting)
				{
					hasLighting = true;
					ambientLight = glm::vec3(0.05f);
				}
				if (light.Type == Light2DType::Global)
				{
					ambientLight += glm::vec3(light.Color) * light.Intensity;
					continue;
				}
				const glm::mat4 lightTransform = scene.GetRuntimeRenderTransform(
					registry.get<ID>(entity).id);
				Renderer2D::PointLightData point;
				point.Position = glm::vec3(lightTransform * glm::vec4(0, 0, 0, 1));
				point.Color = glm::vec3(light.Color);
				point.Intensity = light.Intensity;
				point.Radius = light.Radius;
				point.Falloff = light.Falloff;
				pointLights.push_back(point);
			}
			std::vector<Renderer2D::ShadowEdge> shadowEdges;
            for (auto value : registry.view<Transform, SpriteRenderer>()) {
                const auto& sprite = registry.get<SpriteRenderer>(value);
                if (!sprite.Enabled || !sprite.CastShadows || !isVisible(value)) continue;
                if (shadowEdges.size() >= 64) break;
                const auto matrix = scene.GetRuntimeRenderTransform(registry.get<ID>(value).id)
                    * Renderer2D::GetSpriteLocalTransform(sprite.SpriteHandle);
                constexpr glm::vec2 corners[] = {{-.5f,-.5f},{.5f,-.5f},{.5f,.5f},{-.5f,.5f}};
                for (int edge=0; edge<4; ++edge) shadowEdges.push_back({glm::vec2(matrix*glm::vec4(corners[edge],0,1)), glm::vec2(matrix*glm::vec4(corners[(edge+1)%4],0,1)),registry.GetPickingID(value)});
            }
            Renderer2D::Set2DLighting(ambientLight, pointLights, shadowEdges);

			// Counters behind --render-diag. They are cheap enough to keep on;
			// the per-item draw order is only captured while diagnostics are on.
			Renderer2D::SceneRenderDiagnostics diagnostics;
			const bool captureDrawOrder = Renderer2D::IsSceneDiagnosticsEnabled();
			struct SpriteRenderItem
			{
				Renderer2D::SpriteSortKey SortKey;
				glm::mat4 WorldTransform{ 1.0f };
				SpriteRenderer Renderer;
				glm::vec4 Color{ 1.0f };
				int EntityID = -1;
				bool ColoredQuad = false;
			};
			std::vector<SpriteRenderItem> sprites;
            const auto& visibleSprites = chunks.SelectSprites(scene, viewProjection, visibility == RuntimeUIVisibilityMode::Editor, diagnostics);
            sprites.reserve(visibleSprites.size());
            for (const auto& visible : visibleSprites)
            {
                const auto entity = visible.Entity;
                const auto& sprite = registry.get<SpriteRenderer>(entity);
                const auto& worldTransform = visible.World;
                const uint64_t sortableEntityID = uint64_t(registry.get<ID>(entity).id);
				sprites.push_back({ Renderer2D::MakeSpriteSortKey(sprite,
					sortableEntityID), worldTransform, sprite, sprite._Color,
					registry.GetPickingID(entity), false });
			}

			auto stableChildID = [](uint64_t entityID, int32_t x, int32_t y,
				uint64_t salt)
			{
				uint64_t hash = entityID ^ salt;
				hash ^= static_cast<uint32_t>(x) + 0x9e3779b9ULL + (hash << 6)
					+ (hash >> 2);
				hash ^= static_cast<uint32_t>(y) + 0x9e3779b9ULL + (hash << 6)
					+ (hash >> 2);
				return hash;
			};
			chunks.PruneTilemaps(registry);
			auto tilemapView = registry.view<Transform, Tilemap2D>();
			for (const ekit::Entity entity : tilemapView)
			{
				const Tilemap2D& tilemap = tilemapView.get<Tilemap2D>(entity);
				const TilemapRenderer2D* tileRenderer =
					registry.try_get<TilemapRenderer2D>(entity);
				if (!isVisible(entity) || !tilemap.Enabled
					|| (tileRenderer && !tileRenderer->Enabled))
					continue;
				const UUID entityUUID = registry.get<ID>(entity).id;
				const uint64_t sortableEntityID = static_cast<uint64_t>(entityUUID);
				const Entity tilemapEntity(entity, &scene);
				const Entity gridEntity = scene.GetParent(tilemapEntity);
				const Grid2D* grid = gridEntity && gridEntity.HasComponent<Grid2D>()
					? &gridEntity.GetComponent<Grid2D>() : nullptr;
				const glm::mat4 rootTransform =
					scene.GetRuntimeRenderTransform(entityUUID);
                const auto& visibleCells = chunks.SelectTiles(entity, tilemap, grid, viewProjection * rootTransform, diagnostics);
                for (const auto& visible : visibleCells)
                {
                    const auto& cell = tilemap.Cells[visible.Index];
                    const glm::mat4 worldTransform = rootTransform * visible.Local;
					SpriteRenderer renderer;
					renderer.SpriteHandle = cell.SpriteHandle;
					renderer._Color = cell.Tint;
					renderer.SortingLayer = tileRenderer
						? tileRenderer->SortingLayer : tilemap.SortingLayer;
					renderer.OrderInLayer = tileRenderer
						? tileRenderer->OrderInLayer : tilemap.OrderInLayer;
					sprites.push_back({
						Renderer2D::MakeSpriteSortKey(renderer,
							sortableEntityID,
							tileRenderer ? Tilemap2DRuntime::GetCellRenderOrder(
								cell.Coordinate, tileRenderer->SortOrder) : 0),
						worldTransform, std::move(renderer), cell.Tint,
						registry.GetPickingID(entity), false });
				}
			}

			auto particleView = registry.view<Transform, ParticleSystem2D>();
			for (const ekit::Entity entity : particleView)
			{
				const ParticleSystem2D& system = particleView.get<ParticleSystem2D>(entity);
				if (!isVisible(entity) || !system.Enabled)
					continue;
				const UUID entityUUID = registry.get<ID>(entity).id;
				const uint64_t sortableEntityID = static_cast<uint64_t>(entityUUID);
				const glm::mat4 rootTransform =
					scene.GetRuntimeRenderTransform(entityUUID);
				for (size_t index = 0; index < system.RuntimeParticles.size(); ++index)
				{
					const Particle2D& particle = system.RuntimeParticles[index];
					const float size = ParticleSystem2DRuntime::EvaluateSize(particle);
					if (size <= 0.0f)
						continue;
					const glm::mat4 worldTransform = rootTransform
						* glm::translate(glm::mat4(1.0f), glm::vec3(particle.Position, 0.0f))
						* glm::scale(glm::mat4(1.0f), glm::vec3(size, size, 1.0f));
					if (!Renderer2D::IsQuadVisible(worldTransform, viewProjection))
						continue;
					SpriteRenderer renderer;
					renderer.SpriteHandle = system.SpriteHandle;
					renderer._Color = ParticleSystem2DRuntime::EvaluateColor(system,
						particle);
					renderer.SortingLayer = system.SortingLayer;
					renderer.OrderInLayer = system.OrderInLayer;
					sprites.push_back({
						Renderer2D::MakeSpriteSortKey(renderer,
							stableChildID(sortableEntityID, static_cast<int32_t>(index),
								0, 0x50415254ULL)),
						worldTransform, renderer, renderer._Color,
						registry.GetPickingID(entity),
						static_cast<uint64_t>(system.SpriteHandle) == 0 });
				}
			}

			// Unified ParticleSystemComponent (XY + Sprite render adapter, Local & World space).
			auto unifiedParticleView = registry.view<Transform, ParticleSystemComponent>();
			for (const ekit::Entity entity : unifiedParticleView)
			{
				const auto& ps = unifiedParticleView.get<ParticleSystemComponent>(entity);
				if (!isVisible(entity) || !ps.Config.Enabled
					|| ps.Config.Dimension != ParticleDimension::XY
					|| ps.Config.RenderMode != ParticleRenderMode::Sprite)
					continue;
				const auto& particles = ps.Runtime.Simulation.PlaneParticles;
				if (particles.empty())
					continue;
				const UUID entityUUID = registry.get<ID>(entity).id;
				const uint64_t sortableEntityID = static_cast<uint64_t>(entityUUID);
				const bool worldSpace = ps.Config.SimulationSpace == ParticleSimulationSpace::World;
				const glm::mat4 rootTransform = worldSpace ? glm::mat4(1.0f)
					: scene.GetRuntimeRenderTransform(entityUUID);
				for (size_t index = 0; index < particles.size(); ++index)
				{
					const ParticlePlaneState& particle = particles[index];
					const float size = ParticleCore::EvaluatePlaneSize(ps.Config, particle);
					if (size <= 0.0f)
						continue;
					glm::mat4 localPose = glm::translate(glm::mat4(1.0f), glm::vec3(particle.Position, 0.0f));
					if (std::abs(particle.Rotation) > 1e-4f)
						localPose = glm::rotate(localPose, particle.Rotation, glm::vec3(0.0f, 0.0f, 1.0f));
					localPose = glm::scale(localPose, glm::vec3(size, size, 1.0f));
					const glm::mat4 worldTransform = worldSpace ? localPose : (rootTransform * localPose);
					if (!Renderer2D::IsQuadVisible(worldTransform, viewProjection))
						continue;
					SpriteRenderer renderer;
					renderer.SpriteHandle = ps.Config.SpriteAsset;
					renderer._Color = ParticleCore::EvaluateColor(ps.Config, particle.Age, particle.MaxAge);
					renderer.SortingLayer = ps.Config.SortingLayer;
					renderer.OrderInLayer = ps.Config.OrderInLayer;
					sprites.push_back({
						Renderer2D::MakeSpriteSortKey(renderer,
							stableChildID(sortableEntityID, static_cast<int32_t>(index),
								0, 0x55504152ULL)),
						worldTransform, renderer, renderer._Color,
						registry.GetPickingID(entity),
						static_cast<uint64_t>(ps.Config.SpriteAsset) == 0 });
				}
			}
			std::sort(sprites.begin(), sprites.end(),
				[](const SpriteRenderItem& left, const SpriteRenderItem& right)
				{
					return Renderer2D::SpriteSortLess(left.SortKey, right.SortKey);
				});
			for (const SpriteRenderItem& item : sprites)
			{
				if (item.ColoredQuad)
					Renderer2D::DrawLitQuad(item.WorldTransform, item.Color,
						item.EntityID);
				else
				{
					SpriteRenderer renderer = item.Renderer;
					Renderer2D::DrawSprite(item.WorldTransform, renderer,
						item.EntityID);
				}
			}

			{
				const glm::mat4 inverseVP = glm::inverse(viewProjection);
				glm::vec2 minimum(std::numeric_limits<float>::max());
				glm::vec2 maximum(std::numeric_limits<float>::lowest());
				for (const glm::vec2 ndc : { glm::vec2(-1, -1), glm::vec2(1, 1),
					glm::vec2(-1, 1), glm::vec2(1, -1) })
				{
					glm::vec4 world = inverseVP * glm::vec4(ndc, 0.0f, 1.0f);
					if (world.w != 0.0f)
						world /= world.w;
					minimum = glm::min(minimum, glm::vec2(world));
					maximum = glm::max(maximum, glm::vec2(world));
				}
				diagnostics.ViewMin = minimum;
				diagnostics.ViewMax = maximum;
				if (captureDrawOrder)
				{
					const size_t captured = std::min(sprites.size(),
						Renderer2D::SceneRenderDiagnostics::MaxDrawOrderItems);
					diagnostics.DrawOrder.reserve(captured);
					for (size_t index = 0; index < captured; ++index)
					{
						const SpriteRenderItem& item = sprites[index];
						diagnostics.DrawOrder.push_back({ item.SortKey.SortingLayer,
							item.SortKey.OrderInLayer, item.SortKey.EntityID,
							static_cast<uint64_t>(item.Renderer.SpriteHandle),
							item.ColoredQuad });
					}
				}
				Renderer2D::SubmitSceneDiagnostics(std::move(diagnostics));
			}

			const float previousLineWidth = Renderer2D::GetLineWidth();
			bool renderedLine = false;
			auto lineView = registry.view<Transform, LineRenderer>();
			for (const ekit::Entity entity : lineView)
			{
				auto [transform, line] = lineView.get<Transform, LineRenderer>(entity);
				if (!isVisible(entity)
					|| !line.Enabled
					|| !std::isfinite(line.Width) || line.Width <= 0.0f)
					continue;

				const glm::mat4 worldTransform = scene.GetRuntimeRenderTransform(
					registry.get<ID>(entity).id);
				Renderer2D::SetLineWidth(line.Width);
				auto finiteVec3 = [](const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
				if (line.Points.size() >= 2)
				{
					for (size_t i = 0; i + 1 < line.Points.size(); ++i)
					{
						if (!finiteVec3(line.Points[i]) || !finiteVec3(line.Points[i + 1]))
							continue;
						const glm::vec3 a = line.WorldSpace ? line.Points[i] : glm::vec3(worldTransform * glm::vec4(line.Points[i], 1.0f));
						const glm::vec3 b = line.WorldSpace ? line.Points[i + 1] : glm::vec3(worldTransform * glm::vec4(line.Points[i + 1], 1.0f));
						Renderer2D::DrawLine(a, b, line._Color, registry.GetPickingID(entity));
					}
				}
				else if (finiteVec3(line.Start) && finiteVec3(line.End))
				{
					const glm::vec3 worldStart = line.WorldSpace ? line.Start : glm::vec3(worldTransform * glm::vec4(line.Start, 1.0f));
					const glm::vec3 worldEnd = line.WorldSpace ? line.End : glm::vec3(worldTransform * glm::vec4(line.End, 1.0f));
					Renderer2D::DrawLine(worldStart, worldEnd, line._Color, registry.GetPickingID(entity));
				}
				renderedLine = true;
			}

			if (!scene.m_DebugLines.empty())
			{
				Renderer2D::SetLineWidth(1.5f);
				for (const auto& dbg : scene.m_DebugLines)
					Renderer2D::DrawLine(dbg.Start, dbg.End, dbg.Color, -1);
				renderedLine = true;
			}

			if (renderedLine)
				Renderer2D::SetLineWidth(previousLineWidth);

			RuntimeUISystem::RenderWorldText(scene, registry, visibility);
		}
}
