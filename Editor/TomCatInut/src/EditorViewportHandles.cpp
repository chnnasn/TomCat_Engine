#include "tcpch.h"
#include "EditorViewportHandles.h"
#include "TomCat/Scene/TerrainSurfaceData.h"
#include "EditorIcons.h"
#include "panels/SceneHierarchyPanel.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Editor/EditorCamera.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/Model.h"
#include "TomCat/Scene/Advanced2D.h"
#include "TomCat/Scene/SplinePath.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Math/Math.h"
#include <ImGui/imgui.h>
#include <ImGui/imgui_internal.h>
#include <ImGuizmo.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
namespace TomCat {
	void EditorViewportHandles::FrameSceneEntity(Entity root)
	{
		glm::vec3 minimum, maximum;
		if (!GetEntityBounds(root, minimum, maximum)) return;
		m_Context.Camera.FrameBounds(minimum, maximum);
		m_Context.FocusScene();
	}

	bool EditorViewportHandles::GetEntityBounds(Entity root, glm::vec3& minimum, glm::vec3& maximum, bool includeChildren)
	{
		if (!m_Context.Scene || !root || !root.HasComponent<ID>())
			return false;
		Entity activeRoot = m_Context.Scene->FindEntityByUUID(root.GetUUID());
		if (!activeRoot)
			return false;

		struct FocusBounds
		{
			glm::vec3 Minimum{ (std::numeric_limits<float>::max)() };
			glm::vec3 Maximum{ (std::numeric_limits<float>::lowest)() };
			bool HasGeometry = false;
			std::vector<glm::vec3> Pivots;

			void Add(const glm::vec3& point)
			{
				if (!std::isfinite(point.x) || !std::isfinite(point.y)
					|| !std::isfinite(point.z))
					return;
				Minimum = glm::min(Minimum, point);
				Maximum = glm::max(Maximum, point);
				HasGeometry = true;
			}

            void AddBox(const glm::vec3& minimum, const glm::vec3& maximum, const glm::mat4& transform)
            {
                for (float x : {minimum.x, maximum.x})
                    for (float y : {minimum.y, maximum.y})
                        for (float z : {minimum.z, maximum.z})
                            Add(glm::vec3(transform * glm::vec4(x, y, z, 1.0f)));
            }

			void AddUnitQuad(const glm::mat4& transform)
			{
				constexpr glm::vec4 corners[] = {
					{ -0.5f, -0.5f, 0.0f, 1.0f },
					{  0.5f, -0.5f, 0.0f, 1.0f },
					{  0.5f,  0.5f, 0.0f, 1.0f },
					{ -0.5f,  0.5f, 0.0f, 1.0f }
				};
				for (const glm::vec4& corner : corners)
					Add(glm::vec3(transform * corner));
			}
		};

		FocusBounds bounds;
		Entity canvasOwner;
		for (Entity current = activeRoot; current;
			current = m_Context.Scene->GetParent(current))
		{
			if (current.HasComponent<Canvas>())
			{
				canvasOwner = current;
				break;
			}
		}
		if (canvasOwner)
		{
			const RuntimeUILayoutSnapshot layout =
				RuntimeUISystem::BuildEditorLayout(*m_Context.Scene,
					RuntimeUIVisibilityMode::Editor);
			std::unordered_set<uint64_t> visitedUI;
			std::function<void(Entity, bool)> collectUI =
				[&](Entity entity, bool isRoot)
			{
				if (!entity || !entity.HasComponent<ID>()
					|| (!isRoot
						&& !m_Context.Scene->IsVisibleInEditorScene(entity)))
					return;
				const UUID id = entity.GetUUID();
				if (!visitedUI.emplace(static_cast<uint64_t>(id)).second)
					return;
				const auto rectangleIt = layout.Rectangles.find(id);
				const auto transformIt = layout.Transforms.find(id);
				if (rectangleIt != layout.Rectangles.end()
					&& transformIt != layout.Transforms.end())
				{
					const UIRect& rectangle = rectangleIt->second;
					const glm::vec2 corners[4] = {
						{ rectangle.X, rectangle.Y },
						{ rectangle.X + rectangle.Width, rectangle.Y },
						{ rectangle.X + rectangle.Width,
							rectangle.Y + rectangle.Height },
						{ rectangle.X, rectangle.Y + rectangle.Height }
					};
					for (const glm::vec2& corner : corners)
						bounds.Add(glm::vec3(transformIt->second
							* glm::vec4(corner, 0.0f, 1.0f)));
				}
				if (includeChildren) for (UUID childID : m_Context.Scene->GetChildrenUUIDs(entity))
				{
					Entity child = m_Context.Scene->FindEntityByUUID(childID);
					if (child && m_Context.Scene->GetParent(child) == entity)
						collectUI(child, false);
				}
			};
			collectUI(activeRoot, true);
			if (bounds.HasGeometry)
			{
				minimum = bounds.Minimum; maximum = bounds.Maximum;
			}
			return bounds.HasGeometry;
		}

		std::unordered_set<uint64_t> visited;
		std::unordered_set<uint64_t> framedIDs;
		std::function<void(Entity, bool)> collect = [&](Entity entity, bool isRoot)
		{
			if (!entity || !entity.HasComponent<ID>()
				|| (!isRoot && !m_Context.Scene->IsVisibleInEditorScene(entity)))
				return;
			const UUID id = entity.GetUUID();
			const uint64_t rawID = static_cast<uint64_t>(id);
			if (!visited.emplace(rawID).second)
				return;
			framedIDs.emplace(rawID);

			glm::mat4 world(1.0f);
			if (entity.HasComponent<Transform>())
			{
				world = m_Context.Scene->GetRuntimeRenderTransform(id);
				bounds.Pivots.push_back(glm::vec3(world * glm::vec4(0, 0, 0, 1)));
			}

            if (entity.HasComponent<Terrain>()) {
                constexpr float width=TerrainSurfaceData::Width;
                bounds.AddBox({0,0,0},{width,0,width},world);
            }
            if (entity.HasComponent<MeshComponent>())
            {
                const MeshComponent& mesh = entity.GetComponent<MeshComponent>();
                if (mesh.Enabled)
                {
                    glm::vec3 localMinimum, localMaximum;
                    if (mesh.MeshAsset && mesh.MeshAsset->GetBounds(localMinimum, localMaximum))
                        bounds.AddBox(localMinimum, localMaximum, world);
                    if (mesh.Model && mesh.Model->GetBounds(localMinimum, localMaximum))
                        bounds.AddBox(localMinimum, localMaximum, world);
                }
            }

            if (entity.HasComponent<SkinnedMeshComponent>())
            {
                const SkinnedMeshComponent& mesh = entity.GetComponent<SkinnedMeshComponent>();
                if (mesh.Enabled)
                {
                    glm::vec3 localMinimum, localMaximum;
                    if (mesh.MeshAsset && mesh.MeshAsset->GetBounds(localMinimum, localMaximum))
                        bounds.AddBox(localMinimum, localMaximum, world);
                    if (mesh.Model && mesh.Model->GetBounds(localMinimum, localMaximum))
                        bounds.AddBox(localMinimum, localMaximum, world);
                }
            }

			if (entity.HasComponent<SpriteRenderer>()
				&& entity.GetComponent<SpriteRenderer>().Enabled)
				bounds.AddUnitQuad(world);

			if (entity.HasComponent<Tilemap2D>())
			{
				const Tilemap2D& tilemap = entity.GetComponent<Tilemap2D>();
				const Entity parent = m_Context.Scene->GetParent(entity);
				const Grid2D* grid = parent && parent.HasComponent<Grid2D>()
					? &parent.GetComponent<Grid2D>() : nullptr;
				if (tilemap.Enabled)
				{
					for (const TilemapCell& cell : tilemap.Cells)
					{
						if (static_cast<uint64_t>(cell.SpriteHandle) != 0)
							bounds.AddUnitQuad(world
								* Tilemap2DRuntime::GetCellTransform(tilemap, cell, grid));
					}
				}
			}

			if (entity.HasComponent<LineRenderer>())
			{
				const LineRenderer& line = entity.GetComponent<LineRenderer>();
				if (line.Enabled)
				{
					bounds.Add(glm::vec3(world * glm::vec4(line.Start, 1.0f)));
					bounds.Add(glm::vec3(world * glm::vec4(line.End, 1.0f)));
				}
			}

			if (entity.HasComponent<TextRenderer>())
			{
				const TextRenderer& text = entity.GetComponent<TextRenderer>();
				if (text.Enabled && !text.Text.empty() && std::isfinite(text.FontSize)
					&& text.FontSize > 0.0f)
				{
					const Ref<RuntimeFont> font = FontManager::Get().Load(text.Font,
						text.Text, text.FallbackFont, text.EmojiFont);
					if (font)
					{
						const TextLayoutResult layout = TextLayoutEngine::Build(
							font->GetAtlas(), text.Text, text.FontSize,
							std::max(0.0f, text.MaxWidth), text.Alignment,
							text.LineSpacing);
						for (const TextGlyphQuad& glyph : layout.Glyphs)
						{
							bounds.AddUnitQuad(world
								* glm::translate(glm::mat4(1.0f), {
									glyph.Rect.X + glyph.Rect.Width * 0.5f,
									glyph.Rect.Y + glyph.Rect.Height * 0.5f, 0.0f })
								* glm::scale(glm::mat4(1.0f), {
									glyph.Rect.Width, glyph.Rect.Height, 1.0f }));
						}
					}
				}
			}

			if (entity.HasComponent<ParticleSystem2D>())
			{
				const ParticleSystem2D& system = entity.GetComponent<ParticleSystem2D>();
				if (system.Enabled)
				{
					for (const Particle2D& particle : system.RuntimeParticles)
					{
						const float size = ParticleSystem2DRuntime::EvaluateSize(particle);
						if (std::isfinite(size) && size > 0.0f)
							bounds.AddUnitQuad(world
								* glm::translate(glm::mat4(1.0f),
									glm::vec3(particle.Position, 0.0f))
								* glm::scale(glm::mat4(1.0f),
									glm::vec3(size, size, 1.0f)));
					}
				}
			}

			if (entity.HasComponent<Light2D>())
			{
				const Light2D& light = entity.GetComponent<Light2D>();
				if (light.Enabled && light.Type == Light2DType::Point
					&& std::isfinite(light.Radius) && light.Radius > 0.0f)
					bounds.AddUnitQuad(world * glm::scale(glm::mat4(1.0f),
						glm::vec3(light.Radius * 2.0f, light.Radius * 2.0f, 1.0f)));
			}

			if (entity.HasComponent<BoxCollider3D>())
			{
				const auto& c = entity.GetComponent<BoxCollider3D>();
				if (c.Enabled)
				{
					const glm::vec3 h = glm::abs(c.Size);
					bounds.AddBox(c.Offset - h, c.Offset + h, world);
				}
			}

			if (entity.HasComponent<SphereCollider3D>())
			{
				const auto& c = entity.GetComponent<SphereCollider3D>();
				if (c.Enabled)
				{
					const glm::vec3 r(std::max(0.01f, std::abs(c.Radius)));
					bounds.AddBox(c.Offset - r, c.Offset + r, world);
				}
			}

			if (entity.HasComponent<CapsuleCollider3D>())
			{
				const auto& c = entity.GetComponent<CapsuleCollider3D>();
				if (c.Enabled)
				{
					const float r = std::max(0.01f, std::abs(c.Radius));
					const float hh = std::max(r, std::abs(c.Height) * 0.5f);
					const int dir = std::clamp(c.Direction, 0, 2);
					const glm::vec3 ext(dir == 0 ? hh : r, dir == 1 ? hh : r, dir == 2 ? hh : r);
					bounds.AddBox(c.Offset - ext, c.Offset + ext, world);
				}
			}

			if (entity.HasComponent<CharacterController3D>())
			{
				const auto& cc = entity.GetComponent<CharacterController3D>();
				if (cc.Enabled)
				{
					const float r = std::max(0.05f, std::abs(cc.Radius));
					const float hh = std::max(r, std::abs(cc.Height) * 0.5f);
					const glm::vec3 center = glm::vec3(world[3]) + cc.Offset;
					bounds.Add(center - glm::vec3(r, hh, r));
					bounds.Add(center + glm::vec3(r, hh, r));
				}
			}

			if (includeChildren) for (UUID childID : m_Context.Scene->GetChildrenUUIDs(entity))
			{
				Entity child = m_Context.Scene->FindEntityByUUID(childID);
				if (child && m_Context.Scene->GetParent(child) == entity)
					collect(child, false);
			}
		};
		collect(activeRoot, true);

		for (const ColliderDebugShape& shape : m_Context.Scene->GetColliderDebugShapes(
			!m_Context.IsEditing()))
		{
			if (framedIDs.contains(static_cast<uint64_t>(shape.EntityID)))
				bounds.AddUnitQuad(shape.Transform);
		}

		if (!bounds.HasGeometry)
		{
			for (const glm::vec3& pivot : bounds.Pivots)
				bounds.Add(pivot);
		}
		if (!bounds.HasGeometry)
			return false;

		const glm::vec3 center = (bounds.Minimum + bounds.Maximum) * 0.5f;
		const glm::vec3 extent = bounds.Maximum - bounds.Minimum;
		if (glm::dot(extent, extent) < 0.000001f)
		{
			bounds.Minimum = center - glm::vec3(0.5f);
			bounds.Maximum = center + glm::vec3(0.5f);
		}
		minimum = bounds.Minimum; maximum = bounds.Maximum;
		return true;
	}

	void EditorViewportHandles::RenderSceneColliderOverlays()
	{
		if (!m_Context.Scene)
			return;

		const Entity selectedEntity = m_Context.Hierarchy.GetSelectedEntity();
		if (!selectedEntity || !selectedEntity.HasComponent<ID>()
			|| !m_Context.Scene->IsVisibleInEditorScene(selectedEntity)
			|| (!selectedEntity.HasComponent<BoxCollider2D>()
				&& !selectedEntity.HasComponent<CircleCollider2D>()))
		{
			return;
		}
		const UUID selectedUUID = selectedEntity.GetUUID();

		const SceneHierarchyPanel::ColliderEditMode editMode =
			m_Context.IsEditing()
			? m_Context.Hierarchy.GetColliderEditMode()
			: SceneHierarchyPanel::ColliderEditMode::None;

		const std::vector<ColliderDebugShape> shapes =
			m_Context.Scene->GetColliderDebugShapes(!m_Context.IsEditing());
		if (shapes.empty())
			return;

		const float previousLineWidth = Renderer2D::GetLineWidth();
		Renderer2D::SetLineWidth(2.0f);
		RenderCommand::SetDepthTest(false);
		Renderer2D::BeginScene(m_Context.Camera.GetRenderView());

		for (const ColliderDebugShape& shape : shapes)
		{
			if (shape.EntityID != selectedUUID)
				continue;
			const bool edited =
				((editMode == SceneHierarchyPanel::ColliderEditMode::Box &&
					shape.Type == ColliderDebugShapeType::Box) ||
				 (editMode == SceneHierarchyPanel::ColliderEditMode::Circle &&
					shape.Type == ColliderDebugShapeType::Circle));

			const glm::vec4 color = !shape.Enabled
				? glm::vec4(0.55f, 0.58f, 0.55f, 0.9f)
				: edited
				? glm::vec4(0.45f, 1.0f, 0.35f, 1.0f)
				: glm::vec4(0.32f, 0.95f, 0.48f, 1.0f);

			if (shape.Type == ColliderDebugShapeType::Box)
				Renderer2D::DrawRect(shape.Transform, color, -1);
			else if (shape.Type == ColliderDebugShapeType::Circle)
				Renderer2D::DrawCircle(shape.Transform, color, 0.045f, 0.005f, -1);
		}

		Renderer2D::EndScene();
		RenderCommand::SetDepthTest(true);
		Renderer2D::SetLineWidth(previousLineWidth);
	}

	void EditorViewportHandles::RenderSceneCameraOverlay()
	{
		if (!m_Context.Scene)
			return;

		const Entity selected = m_Context.Hierarchy.GetSelectedEntity();
        if (selected && selected.HasComponent<Light3D>() && m_Context.Scene->IsVisibleInEditorScene(selected))
        {
            const auto& light = selected.GetComponent<Light3D>();
            auto pose = m_Context.Scene->GetRuntimeRenderTransform(selected.GetUUID());
            const glm::vec3 origin(pose[3]);
            glm::vec3 forward(pose[2]);
            if (glm::length(forward) > 0.0001f)
            {
                forward = glm::normalize(forward);
                const auto axis = std::abs(forward.y) < .95f ? glm::vec3(0,1,0) : glm::vec3(1,0,0);
                const auto right = glm::normalize(glm::cross(axis, forward));
                const auto up = glm::cross(forward, right);
                const glm::vec4 color(1,.82f,.22f,1);
                const float range = std::max(.01f,light.Range);
                auto state = RenderCommand::CaptureState();
                state->SelectOutputs(true,false);
                RenderCommand::SetDepthWrite(false);
                Renderer2D::BeginScene(Camera(m_Context.Camera.GetInfiniteFarViewProjection()), glm::mat4(1));
                auto ring = [&](glm::vec3 center, glm::vec3 x, glm::vec3 y) {
                    glm::vec3 previous = center+x;
                    for (int i=1;i<=64;++i) {
                        const float angle = glm::radians(360.f*i/64);
                        const auto point = center+x*std::cos(angle)+y*std::sin(angle);
                        Renderer2D::DrawLine(previous,point,color);
                        previous=point;
                    }
                };
                if (light.Type==1) {
                    ring(origin,range*right,range*up);
                    ring(origin,range*right,range*forward);
                    ring(origin,range*up,range*forward);
                } else if (light.Type==2) {
                    const auto end = origin+forward*range;
                    const float radius = range*std::tan(glm::radians(glm::clamp(light.OuterAngle,.1f,89.f)));
                    ring(end,radius*right,radius*up);
                    for (const auto direction : {right,-right,up,-up})
                        Renderer2D::DrawLine(origin,end+direction*radius,color);
                } else {
                    const auto tip = origin+forward;
                    Renderer2D::DrawLine(origin,tip,color);
                    for (const auto direction : {right,-right})
                        Renderer2D::DrawLine(tip,tip-.2f*forward+.12f*direction,color);
                }
                Renderer2D::EndScene();
            }
        }

		// 3D Physics collider & joint debug wireframes for the selected entity (Unity style).
		if (selected && m_Context.Scene->IsVisibleInEditorScene(selected) && selected.HasComponent<Transform>()
			&& (selected.HasComponent<BoxCollider3D>() || selected.HasComponent<SphereCollider3D>()
				|| selected.HasComponent<CapsuleCollider3D>() || selected.HasComponent<CharacterController3D>()
				|| selected.HasComponent<ParticleSystem3D>()
				|| selected.HasComponent<ReflectionProbeComponent>() || selected.HasComponent<DecalComponent>()
				|| selected.HasComponent<WaterSurfaceComponent>() || selected.HasComponent<PortalRoomComponent>()
				|| selected.HasComponent<PortalComponent>()
				|| selected.HasComponent<HingeJoint3D>() || selected.HasComponent<DistanceJoint3D>()
				|| selected.HasComponent<FixedJoint3D>() || selected.HasComponent<BallSocketJoint3D>()))
		{
			const glm::mat4 world = m_Context.Scene->GetRuntimeRenderTransform(selected.GetUUID());
			const glm::vec3 worldPos(world[3]);
			glm::vec3 worldScale(
				std::max(1.0e-4f, glm::length(glm::vec3(world[0]))),
				std::max(1.0e-4f, glm::length(glm::vec3(world[1]))),
				std::max(1.0e-4f, glm::length(glm::vec3(world[2]))));
			glm::mat3 rotBasis(
				glm::vec3(world[0]) / worldScale.x,
				glm::vec3(world[1]) / worldScale.y,
				glm::vec3(world[2]) / worldScale.z);
			if (glm::determinant(rotBasis) < 0.0f) rotBasis[0] = -rotBasis[0];
			const glm::quat worldRot = glm::normalize(glm::quat_cast(rotBasis));

			const SceneHierarchyPanel::ColliderEditMode editMode3D =
				m_Context.IsEditing()
				? m_Context.Hierarchy.GetColliderEditMode()
				: SceneHierarchyPanel::ColliderEditMode::None;
			const bool editingAny3DCollider =
				editMode3D == SceneHierarchyPanel::ColliderEditMode::Box3D
				|| editMode3D == SceneHierarchyPanel::ColliderEditMode::Sphere3D
				|| editMode3D == SceneHierarchyPanel::ColliderEditMode::Capsule3D
				|| editMode3D == SceneHierarchyPanel::ColliderEditMode::Character3D;

			auto state = RenderCommand::CaptureState();
			state->SelectOutputs(true, false);
			RenderCommand::SetDepthWrite(false);
			if (editingAny3DCollider)
				RenderCommand::SetDepthTest(false);
			Renderer2D::BeginScene(Camera(m_Context.Camera.GetInfiniteFarViewProjection()), glm::mat4(1));

			auto colliderColor3D = [](bool enabled, bool isTrigger, bool edited, const glm::vec4& defaultSolid) -> glm::vec4 {
				if (!enabled)
					return { 0.55f, 0.58f, 0.55f, 0.9f };
				if (isTrigger)
					return edited ? glm::vec4(0.35f, 1.0f, 1.0f, 1.0f) : glm::vec4(0.2f, 0.9f, 1.0f, 1.0f);
				return edited ? glm::vec4(0.45f, 1.0f, 0.35f, 1.0f) : defaultSolid;
			};

			auto drawRing = [&](const glm::vec3& center, const glm::vec3& u, const glm::vec3& v, const glm::vec4& color) {
				glm::vec3 prev = center + u;
				for (int i = 1; i <= 48; ++i)
				{
					const float a = glm::radians(360.0f * i / 48.0f);
					const glm::vec3 pt = center + u * std::cos(a) + v * std::sin(a);
					Renderer2D::DrawLine(prev, pt, color);
					prev = pt;
				}
			};

			auto drawArc = [&](const glm::vec3& center, const glm::vec3& u, const glm::vec3& v,
				float startRad, float endRad, const glm::vec4& color) {
				constexpr int steps = 24;
				glm::vec3 prev = center + u * std::cos(startRad) + v * std::sin(startRad);
				for (int i = 1; i <= steps; ++i)
				{
					const float a = glm::mix(startRad, endRad, float(i) / float(steps));
					const glm::vec3 pt = center + u * std::cos(a) + v * std::sin(a);
					Renderer2D::DrawLine(prev, pt, color);
					prev = pt;
				}
			};

			auto drawCapsule = [&](const glm::vec3& center, const glm::quat& rot, float radius, float height, int dir, const glm::vec4& color) {
				const float r = std::max(0.01f, radius);
				const float halfCyl = std::max(0.0f, height * 0.5f - r);
				const glm::vec3 axis = rot * (dir == 0 ? glm::vec3(1, 0, 0) : (dir == 2 ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0)));
				const glm::vec3 u = rot * (dir == 0 ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0));
				const glm::vec3 v = glm::cross(axis, u);
				const glm::vec3 top = center + axis * halfCyl;
				const glm::vec3 bot = center - axis * halfCyl;
				drawRing(top, u * r, v * r, color);
				drawRing(bot, u * r, v * r, color);
				for (const glm::vec3& d : { u, -u, v, -v })
					Renderer2D::DrawLine(bot + d * r, top + d * r, color);
				drawArc(top, u * r, axis * r, 0.0f, glm::pi<float>(), color);
				drawArc(top, v * r, axis * r, 0.0f, glm::pi<float>(), color);
				drawArc(bot, u * r, -axis * r, 0.0f, glm::pi<float>(), color);
				drawArc(bot, v * r, -axis * r, 0.0f, glm::pi<float>(), color);
			};

			if (selected.HasComponent<BoxCollider3D>())
			{
				const auto& c = selected.GetComponent<BoxCollider3D>();
				const bool edited = editMode3D == SceneHierarchyPanel::ColliderEditMode::Box3D;
				if (c.Enabled || edited)
				{
					const glm::vec4 color = colliderColor3D(c.Enabled, c.IsTrigger, edited, { 0.35f, 0.95f, 0.35f, 1.0f });
					const glm::vec3 center = worldPos + worldRot * (c.Offset * worldScale);
					const glm::vec3 h = glm::abs(c.Size) * worldScale;
					glm::vec3 corners[8];
					for (int i = 0; i < 8; ++i)
					{
						const glm::vec3 local{ (i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z };
						corners[i] = center + worldRot * local;
					}
					constexpr int edges[12][2] = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
					for (const auto& e : edges)
						Renderer2D::DrawLine(corners[e[0]], corners[e[1]], color);
				}
			}

			if (selected.HasComponent<SphereCollider3D>())
			{
				const auto& c = selected.GetComponent<SphereCollider3D>();
				const bool edited = editMode3D == SceneHierarchyPanel::ColliderEditMode::Sphere3D;
				if (c.Enabled || edited)
				{
					const glm::vec4 color = colliderColor3D(c.Enabled, c.IsTrigger, edited, { 0.35f, 0.95f, 0.35f, 1.0f });
					const glm::vec3 center = worldPos + worldRot * (c.Offset * worldScale);
					const float r = std::max(0.01f, std::abs(c.Radius) * std::max({ worldScale.x, worldScale.y, worldScale.z }));
					const glm::vec3 rx = worldRot * glm::vec3(r, 0, 0);
					const glm::vec3 ry = worldRot * glm::vec3(0, r, 0);
					const glm::vec3 rz = worldRot * glm::vec3(0, 0, r);
					drawRing(center, rx, ry, color);
					drawRing(center, rx, rz, color);
					drawRing(center, ry, rz, color);
				}
			}

			auto drawWireBox = [&](const glm::vec3& center, const glm::vec3& halfExt, const glm::vec4& col) {
				glm::vec3 corners[8];
				for (int i = 0; i < 8; ++i)
				{
					const glm::vec3 local{ (i & 1) ? halfExt.x : -halfExt.x, (i & 2) ? halfExt.y : -halfExt.y, (i & 4) ? halfExt.z : -halfExt.z };
					corners[i] = center + worldRot * local;
				}
				constexpr int edges[12][2] = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
				for (const auto& e : edges)
					Renderer2D::DrawLine(corners[e[0]], corners[e[1]], col);
			};
			if (selected.HasComponent<ReflectionProbeComponent>())
			{
				const auto& rp = selected.GetComponent<ReflectionProbeComponent>();
				if (rp.Enabled)
				{
					drawWireBox(worldPos, glm::max(rp.InfluenceBoxSize * 0.5f, glm::vec3(0.05f)), { 0.25f, 0.85f, 1.0f, 1.0f });
					if (rp.BoxProjection)
						drawWireBox(worldPos, glm::max(rp.ProjectionBoxSize * 0.5f, glm::vec3(0.05f)), { 1.0f, 0.85f, 0.25f, 0.9f });
				}
			}
			if (selected.HasComponent<DecalComponent>())
			{
				const auto& dc = selected.GetComponent<DecalComponent>();
				if (dc.Enabled)
				{
					const glm::vec3 h = glm::max(dc.BoxSize * 0.5f, glm::vec3(0.02f)) * worldScale;
					drawWireBox(worldPos, h, { 1.0f, 0.55f, 0.15f, 1.0f });
					Renderer2D::DrawLine(worldPos, worldPos + worldRot * glm::vec3(0.0f, 0.0f, h.z * 1.4f), { 1.0f, 0.35f, 0.15f, 1.0f });
				}
			}
			if (selected.HasComponent<PortalRoomComponent>())
			{
				const auto& pr = selected.GetComponent<PortalRoomComponent>();
				if (pr.Enabled)
					drawWireBox(worldPos, glm::max(pr.BoundsHalfExtents, glm::vec3(0.05f)), { 0.2f, 0.9f, 0.75f, 0.95f });
			}
			if (selected.HasComponent<PortalComponent>())
			{
				const auto& pc = selected.GetComponent<PortalComponent>();
				if (pc.Enabled)
				{
					const glm::vec4 col = pc.IsOpen ? glm::vec4(0.25f, 0.95f, 0.45f, 1.0f) : glm::vec4(0.95f, 0.25f, 0.25f, 1.0f);
					const glm::vec3 rx = worldRot * glm::vec3(std::max(0.05f, pc.HalfSize.x), 0.0f, 0.0f);
					const glm::vec3 ry = worldRot * glm::vec3(0.0f, std::max(0.05f, pc.HalfSize.y), 0.0f);
					const glm::vec3 c0 = worldPos - rx - ry, c1 = worldPos + rx - ry, c2 = worldPos + rx + ry, c3 = worldPos - rx + ry;
					Renderer2D::DrawLine(c0, c1, col); Renderer2D::DrawLine(c1, c2, col);
					Renderer2D::DrawLine(c2, c3, col); Renderer2D::DrawLine(c3, c0, col);
				}
			}
			if (selected.HasComponent<WaterSurfaceComponent>())
			{
				const auto& wc = selected.GetComponent<WaterSurfaceComponent>();
				if (wc.Enabled)
				{
					const glm::vec4 col(0.15f, 0.65f, 0.95f, 1.0f);
					const glm::vec3 rx = worldRot * glm::vec3(std::max(0.1f, wc.Size.x * 0.5f), 0.0f, 0.0f);
					const glm::vec3 rz = worldRot * glm::vec3(0.0f, 0.0f, std::max(0.1f, wc.Size.y * 0.5f));
					const glm::vec3 c0 = worldPos - rx - rz, c1 = worldPos + rx - rz, c2 = worldPos + rx + rz, c3 = worldPos - rx + rz;
					Renderer2D::DrawLine(c0, c1, col); Renderer2D::DrawLine(c1, c2, col);
					Renderer2D::DrawLine(c2, c3, col); Renderer2D::DrawLine(c3, c0, col);
				}
			}
			if (selected.HasComponent<SplinePathComponent>())
			{
				const auto& sp = selected.GetComponent<SplinePathComponent>();
				if (sp.Enabled && sp.Points.size() >= 2)
				{
					const SplinePath evaluated = SplinePath::FromComponent(sp, selected.ReadComponent<Transform>());
					const auto& samples = evaluated.GetSamples();
					const glm::vec4 curveCol(1.0f, 0.80f, 0.20f, 1.0f);
					for (size_t i = 0; i + 1 < samples.size(); ++i)
					{
						Renderer2D::DrawLine(
							{ samples[i].PosX, samples[i].PosY + 0.05f, samples[i].PosZ },
							{ samples[i + 1].PosX, samples[i + 1].PosY + 0.05f, samples[i + 1].PosZ },
							curveCol);
					}
					const glm::mat4 rootMat = Math::ComposeTransform(
						selected.ReadComponent<Transform>()._Translation,
						selected.ReadComponent<Transform>()._Rotation,
						selected.ReadComponent<Transform>()._Scale);
					const glm::vec4 cpCol(0.25f, 0.92f, 1.0f, 1.0f);
					const glm::vec4 tanCol(0.95f, 0.45f, 0.85f, 0.95f);
					for (const auto& cp : sp.Points)
					{
						const glm::vec3 wp = glm::vec3(rootMat * glm::vec4(cp.LocalPosition, 1.0f));
						drawWireBox(wp, glm::vec3(0.18f), cpCol);
						if (sp.Interpolation == 1)
						{
							const glm::vec3 win = glm::vec3(rootMat * glm::vec4(cp.LocalPosition + cp.InTangent, 1.0f));
							const glm::vec3 wout = glm::vec3(rootMat * glm::vec4(cp.LocalPosition + cp.OutTangent, 1.0f));
							Renderer2D::DrawLine(wp, win, tanCol);
							Renderer2D::DrawLine(wp, wout, tanCol);
							drawWireBox(win, glm::vec3(0.09f), tanCol);
							drawWireBox(wout, glm::vec3(0.09f), tanCol);
						}
					}
					const glm::vec4 evCol(0.25f, 1.0f, 0.45f, 1.0f);
					for (const auto& ev : sp.Events)
					{
						const SplineEvaluatedFrame f = evaluated.SampleDistance(ev.Distance);
						Renderer2D::DrawLine(f.Position, f.Position + glm::vec3(0.0f, 1.6f, 0.0f), evCol);
						drawWireBox(f.Position + glm::vec3(0.0f, 1.6f, 0.0f), glm::vec3(0.15f), evCol);
					}
				}
			}

			if (selected.HasComponent<CapsuleCollider3D>())
			{
				const auto& c = selected.GetComponent<CapsuleCollider3D>();
				const bool edited = editMode3D == SceneHierarchyPanel::ColliderEditMode::Capsule3D;
				if (c.Enabled || edited)
				{
					const glm::vec4 color = colliderColor3D(c.Enabled, c.IsTrigger, edited, { 0.35f, 0.95f, 0.35f, 1.0f });
					const int dir = std::clamp(c.Direction, 0, 2);
					const float hScale = dir == 0 ? worldScale.x : (dir == 2 ? worldScale.z : worldScale.y);
					const float rScale = dir == 0 ? std::max(worldScale.y, worldScale.z)
						: (dir == 2 ? std::max(worldScale.x, worldScale.y) : std::max(worldScale.x, worldScale.z));
					const glm::vec3 center = worldPos + worldRot * (c.Offset * worldScale);
					drawCapsule(center, worldRot, std::abs(c.Radius) * rScale, std::abs(c.Height) * hScale, dir, color);
				}
			}

			if (selected.HasComponent<CharacterController3D>())
			{
				const auto& cc = selected.GetComponent<CharacterController3D>();
				const bool edited = editMode3D == SceneHierarchyPanel::ColliderEditMode::Character3D;
				if (cc.Enabled || edited)
				{
					const glm::vec4 color = colliderColor3D(cc.Enabled, false, edited, { 0.35f, 0.95f, 0.65f, 1.0f });
					drawCapsule(worldPos + cc.Offset, worldRot, cc.Radius, cc.Height, 1, color);
				}
			}

			if (selected.HasComponent<ParticleSystem3D>() && selected.GetComponent<ParticleSystem3D>().Enabled)
			{
				const auto& ps = selected.GetComponent<ParticleSystem3D>();
				const glm::vec4 color(0.35f, 0.85f, 1.0f, 0.9f);
				const float safeRadius = std::isfinite(ps.Radius) ? std::max(0.05f, ps.Radius) : 0.25f;
				const float safeSpeed = std::isfinite(ps.Speed) ? std::max(0.0f, ps.Speed) : 1.0f;
				const float safeLife = std::isfinite(ps.Lifetime) ? std::clamp(ps.Lifetime, 0.05f, 2.0f) : 1.0f;
				const float safeAngle = std::isfinite(ps.ConeAngle) ? std::clamp(ps.ConeAngle, 1.0f, 85.0f) : 25.0f;
				const float r = safeRadius;
				const glm::vec3 rx = worldRot * glm::vec3(r * worldScale.x, 0, 0);
				const glm::vec3 ry = worldRot * glm::vec3(0, r * worldScale.y, 0);
				const glm::vec3 rz = worldRot * glm::vec3(0, 0, r * worldScale.z);
				if (ps.Shape == 0)
				{
					const float cross = 0.2f * std::max({ worldScale.x, worldScale.y, worldScale.z });
					const glm::vec3 cx = worldRot * glm::vec3(cross, 0, 0);
					const glm::vec3 cy = worldRot * glm::vec3(0, cross, 0);
					const glm::vec3 cz = worldRot * glm::vec3(0, 0, cross);
					Renderer2D::DrawLine(worldPos - cx, worldPos + cx, color);
					Renderer2D::DrawLine(worldPos - cy, worldPos + cy, color);
					Renderer2D::DrawLine(worldPos - cz, worldPos + cz, color);
				}
				else if (ps.Shape == 2)
				{
					drawRing(worldPos, rx, ry, color);
					drawArc(worldPos, rx, rz, 0.0f, glm::pi<float>(), color);
					drawArc(worldPos, ry, rz, 0.0f, glm::pi<float>(), color);
				}
				else if (ps.Shape == 3)
				{
					const float localLen = std::max(0.5f, safeSpeed * safeLife);
					const float localFarR = r + localLen * std::tan(glm::radians(safeAngle));
					const glm::vec3 fwd = worldRot * glm::vec3(0, 0, localLen * worldScale.z);
					const glm::vec3 fx = worldRot * glm::vec3(localFarR * worldScale.x, 0, 0);
					const glm::vec3 fy = worldRot * glm::vec3(0, localFarR * worldScale.y, 0);
					drawRing(worldPos, rx, ry, color);
					drawRing(worldPos + fwd, fx, fy, color);
					Renderer2D::DrawLine(worldPos + rx, worldPos + fwd + fx, color);
					Renderer2D::DrawLine(worldPos - rx, worldPos + fwd - fx, color);
					Renderer2D::DrawLine(worldPos + ry, worldPos + fwd + fy, color);
					Renderer2D::DrawLine(worldPos - ry, worldPos + fwd - fy, color);
				}
				else if (ps.Shape == 4)
				{
					glm::vec3 corners[8];
					for (int i = 0; i < 8; ++i)
						corners[i] = worldPos + worldRot * glm::vec3(
							((i & 1) ? r : -r) * worldScale.x,
							((i & 2) ? r : -r) * worldScale.y,
							((i & 4) ? r : -r) * worldScale.z);
					constexpr int edges[12][2] = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
					for (const auto& e : edges)
						Renderer2D::DrawLine(corners[e[0]], corners[e[1]], color);
				}
				else
				{
					drawRing(worldPos, rx, ry, color);
					drawRing(worldPos, rx, rz, color);
					drawRing(worldPos, ry, rz, color);
				}
			}

			auto drawJointLink = [&](UUID targetUUID, const glm::vec3& anchor, const glm::vec3& connectedAnchor, const glm::vec4& color) {
				const glm::vec3 a = worldPos + worldRot * anchor;
				glm::vec3 b = a;
				if (uint64_t(targetUUID))
				{
					if (Entity other = m_Context.Scene->FindEntityByUUID(targetUUID); other && other.HasComponent<Transform>())
					{
						const glm::mat4 otherWorld = m_Context.Scene->GetRuntimeRenderTransform(targetUUID);
						const glm::vec3 otherPos = glm::vec3(otherWorld[3]);
						glm::mat3 otherRotMat(1.0f);
						for (int col = 0; col < 3; ++col)
						{
							const glm::vec3 axis = glm::vec3(otherWorld[col]);
							const float len = glm::length(axis);
							otherRotMat[col] = len > 1.0e-5f ? (axis / len) : glm::vec3(col == 0, col == 1, col == 2);
						}
						const glm::quat otherRot = glm::normalize(glm::quat_cast(otherRotMat));
						b = otherPos + otherRot * connectedAnchor;
					}
				}
				Renderer2D::DrawLine(a, b, color);
				for (const glm::vec3& d : { glm::vec3(0.15f, 0, 0), glm::vec3(0, 0.15f, 0), glm::vec3(0, 0, 0.15f) })
					Renderer2D::DrawLine(a - d, a + d, color);
			};

			if (selected.HasComponent<HingeJoint3D>() && selected.GetComponent<HingeJoint3D>().Enabled)
			{
				const auto& j = selected.GetComponent<HingeJoint3D>();
				const glm::vec4 color(1.0f, 0.55f, 0.15f, 1.0f);
				drawJointLink(j.ConnectedEntity, j.Anchor, j.ConnectedAnchor, color);
				const glm::vec3 anchor = worldPos + worldRot * j.Anchor;
				const glm::vec3 axis = glm::length(j.Axis) > 1.0e-4f ? glm::normalize(worldRot * j.Axis) : glm::vec3(0, 1, 0);
				Renderer2D::DrawLine(anchor - axis * 0.5f, anchor + axis * 0.5f, color);
			}
			if (selected.HasComponent<DistanceJoint3D>() && selected.GetComponent<DistanceJoint3D>().Enabled)
			{
				const auto& j = selected.GetComponent<DistanceJoint3D>();
				drawJointLink(j.ConnectedEntity, j.Anchor, j.ConnectedAnchor, { 0.95f, 0.85f, 0.25f, 1.0f });
			}
			if (selected.HasComponent<FixedJoint3D>() && selected.GetComponent<FixedJoint3D>().Enabled)
			{
				const auto& j = selected.GetComponent<FixedJoint3D>();
				drawJointLink(j.ConnectedEntity, j.Anchor, j.ConnectedAnchor, { 0.9f, 0.4f, 0.9f, 1.0f });
			}
			if (selected.HasComponent<BallSocketJoint3D>() && selected.GetComponent<BallSocketJoint3D>().Enabled)
			{
				const auto& j = selected.GetComponent<BallSocketJoint3D>();
				drawJointLink(j.ConnectedEntity, j.Anchor, j.ConnectedAnchor, { 0.4f, 0.75f, 1.0f, 1.0f });
			}

			Renderer2D::EndScene();
		}
        std::vector<Entity> cameraEntities;
		Entity selectedCamera;
		for (const entt::entity value
			: m_Context.Scene->GetConstRegistry().view<const Transform, const C_Camera, const ID>())
		{
			Entity entity(value, m_Context.Scene.get());
			if (selected && selected == entity)
				selectedCamera = entity;
			else
				cameraEntities.push_back(entity);
		}
		Entity primary=m_Context.Scene->GetPrimaryCameraEntity();
		if (primary)
			for (auto raw : m_Context.Scene->GetConstRegistry().view<const VirtualCamera, const Transform>())
			{
				Entity e(raw,m_Context.Scene.get());
				if (e.HasComponent<C_Camera>()) continue;
				if (selected && selected==e) selectedCamera=e;
				else cameraEntities.push_back(e);
			}
		// Keep the selected outline legible when multiple cameras overlap.
		if (selectedCamera)
			cameraEntities.push_back(selectedCamera);

		struct CameraOverlayGeometry
		{
			int EntityID = -1;
			bool Selected = false;
			bool HasFrustum = false;
			glm::vec2 DeadZone{0};
			std::optional<glm::vec3> Target;
			SceneCamera::ProjectionType Projection =
				SceneCamera::ProjectionType::Perspective;
			float OrthographicSize = 1.0f;
			glm::mat4 CameraWorld{ 1.0f };
			std::array<glm::vec3, 8> LocalCorners{};
			std::array<glm::vec3, 8> WorldCorners{};
		};
		std::vector<CameraOverlayGeometry> geometries;
		geometries.reserve(cameraEntities.size());
		for (Entity entity : cameraEntities)
		{
			const bool isSelected = selectedCamera && selectedCamera == entity;
			if (!m_Context.Scene->IsVisibleInEditorScene(entity))
				continue;
			const bool virtualCamera=!entity.HasComponent<C_Camera>();
			SceneCamera camera = (virtualCamera ? primary : entity).ReadComponent<C_Camera>()._Camera;
			CameraOverlayGeometry geometry;
			geometry.CameraWorld=m_Context.Scene->GetRuntimeCameraTransform(entity.GetUUID());
			if (virtualCamera)
			{
				auto pose=ResolveVirtualPose(*m_Context.Scene,entity,primary);
				geometry.CameraWorld=pose.Transform();
				const auto& v=entity.ReadComponent<VirtualCamera>();
				if (camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic)
				{
					camera.SetOrthographicSize(pose.Lens);
					if (v.FollowEnabled) geometry.DeadZone=v.DeadZone;
				}
				else camera.SetPerspectiveVerticalFOV(pose.Lens);
				const uint64_t id=v.LookAtEnabled ? v.LookAt : v.FollowEnabled ? v.Follow : 0;
				if (id && m_Context.Scene->FindEntityByUUID(UUID(id)))
					geometry.Target=glm::vec3(m_Context.Scene->GetRuntimeRenderTransform(UUID(id))[3]);
			}
			geometry.EntityID = static_cast<int>(
				static_cast<entt::entity>(entity));
			geometry.Selected = isSelected;
			geometry.Projection = camera.GetProjectionType();
			// Full visible height (the gizmo sizes against the view height,
			// while GetOrthographicSize is Unity half height).
			geometry.OrthographicSize = camera.GetOrthographicSize() * 2.0f;


			// The icon is the Camera entity's stable selection target. Keep the
			// entry even when an extreme Far/FOV cannot be represented as finite
			// frustum vertices; only the optional line geometry depends on corners.
			const glm::vec3 iconPosition = glm::vec3(geometry.CameraWorld[3]);
			if (!std::isfinite(iconPosition.x) || !std::isfinite(iconPosition.y)
				|| !std::isfinite(iconPosition.z))
				continue;

			if (camera.TryGetLocalFrustumCorners(geometry.LocalCorners))
			{
				bool valid = true;
				for (size_t index = 0; index < geometry.LocalCorners.size(); ++index)
				{
					const glm::vec4 world = geometry.CameraWorld
						* glm::vec4(geometry.LocalCorners[index], 1.0f);
					if (!std::isfinite(world.x) || !std::isfinite(world.y)
						|| !std::isfinite(world.z) || !std::isfinite(world.w))
					{
						valid = false;
						break;
					}
					geometry.WorldCorners[index] = glm::vec3(world);
				}
				geometry.HasFrustum = valid;
			}
			geometries.push_back(std::move(geometry));
		}
		if (geometries.empty())
			return;

		// The overlay gets an infinite far plane. The normal Scene render keeps
		// its finite projection and depth precision, while authored Camera Far has
		// no editor-only visualization ceiling.
		Camera overlayCamera(m_Context.Camera.GetInfiniteFarViewProjection());
		const float previousLineWidth = Renderer2D::GetLineWidth();
		Renderer2D::SetLineWidth(1.5f);
		RenderCommand::SetDepthTest(false);
		Renderer2D::BeginScene(overlayCamera, glm::mat4(1.0f));
		for (const CameraOverlayGeometry& geometry : geometries)
		{
			if (!geometry.HasFrustum)
				continue;
			const auto& corners = geometry.WorldCorners;

			const glm::vec4 color = geometry.Selected
				? glm::vec4(0.28f, 0.68f, 1.0f, 1.0f)
				: glm::vec4(0.78f, 0.78f, 0.78f, 0.72f);
			auto drawLoop = [&](size_t first)
			{
				for (size_t index = 0; index < 4; ++index)
					Renderer2D::DrawLine(corners[first + index],
						corners[first + ((index + 1) % 4)], color,
						geometry.EntityID);
			};
			drawLoop(0);
			drawLoop(4);
			if (geometry.Selected && geometry.Target)
			{
				Renderer2D::DrawLine(glm::vec3(geometry.CameraWorld[3]),*geometry.Target,color,geometry.EntityID);
				if (geometry.DeadZone.x>0 || geometry.DeadZone.y>0)
				{
					glm::vec3 center=0.5f*(corners[0]+corners[2]);
					auto point=[&](int i) {
						return center+(corners[1]-corners[0])*geometry.DeadZone.x*(i==1 || i==2 ? .5f : -.5f)
							+(corners[3]-corners[0])*geometry.DeadZone.y*(i>=2 ? .5f : -.5f);
					};
					for (int i=0;i<4;++i) Renderer2D::DrawLine(point(i),point((i+1)%4),color,geometry.EntityID);
				}
			}
			for (size_t index = 0; index < 4; ++index)
				Renderer2D::DrawLine(corners[index], corners[index + 4],
					color, geometry.EntityID);
			if (geometry.Selected && geometry.Projection
				== SceneCamera::ProjectionType::Orthographic)
			{
				const float markerSize = geometry.OrthographicSize * 0.035f;
				for (size_t index = 0; index < 4; ++index)
				{
					const glm::vec3 center = (geometry.LocalCorners[index]
						+ geometry.LocalCorners[(index + 1) % 4]) * 0.5f;
					const glm::mat4 markerTransform = geometry.CameraWorld
						* glm::translate(glm::mat4(1.0f), center)
						* glm::scale(glm::mat4(1.0f), glm::vec3(
							markerSize, markerSize, 1.0f));
					Renderer2D::DrawQuad(markerTransform, color,
						geometry.EntityID);
				}
			}
		}
		Renderer2D::EndScene();

		// Renderer2D flushes lines after quads. Draw icons in a second pass so the
		// frustum cannot slice through the camera silhouette.
		const Ref<Texture2D> cameraIcon = m_Context.Icons
			? m_Context.Icons->Get(EditorIcon::Camera) : Ref<Texture2D>{};
		if (cameraIcon)
		{
			Renderer2D::BeginScene(overlayCamera, glm::mat4(1.0f));
			for (const CameraOverlayGeometry& geometry : geometries)
			{
				// Give the billboard a world-space size so dollying toward a camera
				// visibly enlarges it. A constant pixel size hid all zoom feedback in
				// the initial empty scene, whose distant frustum is viewed end-on.
				// Retain a minimum pixel size for picking distant cameras.
				const glm::vec3 iconPosition = glm::vec3(geometry.CameraWorld[3]);
				const float viewDepth = glm::dot(iconPosition
					- m_Context.Camera.GetPosition(),
					m_Context.Camera.GetForwardDirection());
				if (!std::isfinite(viewDepth) || viewDepth <= 0.0001f)
					continue;
				const float projectionY = std::abs(
					m_Context.Camera.GetProjection()[1][1]);
				const float viewportHeight = std::max(1.0f,
					m_Context.Bounds[1].y - m_Context.Bounds[0].y);
				const float depthScale = m_Context.Camera.IsOrthographic()
					? 1.0f : viewDepth;
				const float minimumPickSize = 24.0f * 2.0f * depthScale
					/ (projectionY * viewportHeight);
				const float iconWorldSize = std::max(0.5f, minimumPickSize);
				if (!std::isfinite(iconWorldSize) || iconWorldSize <= 0.0f)
					continue;

				glm::mat4 iconTransform(1.0f);
				iconTransform[0] = glm::vec4(
					m_Context.Camera.GetRightDirection() * iconWorldSize, 0.0f);
				iconTransform[1] = glm::vec4(
					m_Context.Camera.GetUpDirection() * iconWorldSize, 0.0f);
				iconTransform[2] = glm::vec4(
					m_Context.Camera.GetForwardDirection(), 0.0f);
				iconTransform[3] = glm::vec4(iconPosition, 1.0f);
				Renderer2D::DrawQuad(iconTransform, cameraIcon, 1.0f,
					geometry.Selected
						? glm::vec4(0.56f, 0.82f, 1.0f, 1.0f)
						: glm::vec4(1.0f),
					geometry.EntityID, false);
			}
			Renderer2D::EndScene();
		}
		RenderCommand::SetDepthTest(true);
		Renderer2D::SetLineWidth(previousLineWidth);
	}

	void EditorViewportHandles::RenderSceneCanvasOverlay()
	{
		if (!m_Context.Scene)
			return;
		const RuntimeUILayoutSnapshot layout = RuntimeUISystem::BuildEditorLayout(
			*m_Context.Scene, RuntimeUIVisibilityMode::Editor);
		if (layout.RenderOrder.empty())
			return;

		Entity selectedCanvas;
		for (Entity current = m_Context.Hierarchy.GetSelectedEntity(); current;
			current = m_Context.Scene->GetParent(current))
		{
			if (current.HasComponent<Canvas>())
			{
				selectedCanvas = current;
				break;
			}
		}

		const float previousLineWidth = Renderer2D::GetLineWidth();
		Renderer2D::SetLineWidth(1.5f);
		RenderCommand::SetDepthTest(false);
		Renderer2D::BeginScene(m_Context.Camera.GetRenderView());
		std::vector<Entity> canvasEntities;
		for (const entt::entity value : m_Context.Scene->GetConstRegistry().view<const Canvas, const ID>())
		{
			Entity canvas(value, m_Context.Scene.get());
			if (!selectedCanvas || selectedCanvas != canvas)
				canvasEntities.push_back(canvas);
		}
		// Multiple screen-space Canvases share an authoring origin by default, so
		// render the selected owner last to preserve its blue outline.
		if (selectedCanvas)
			canvasEntities.push_back(selectedCanvas);
		for (Entity canvas : canvasEntities)
		{
			const int entityID = static_cast<int>(
				static_cast<entt::entity>(canvas));
			const bool isSelected = selectedCanvas && selectedCanvas == canvas;
			if (!canvas.GetComponent<Canvas>().Enabled
				|| !m_Context.Scene->IsVisibleInEditorScene(canvas))
				continue;
			const auto rectangleIt = layout.Rectangles.find(canvas.GetUUID());
			const auto transformIt = layout.Transforms.find(canvas.GetUUID());
			if (rectangleIt == layout.Rectangles.end()
				|| transformIt == layout.Transforms.end())
				continue;

			const UIRect& rectangle = rectangleIt->second;
			const glm::vec2 localCorners[4] = {
				{ rectangle.X, rectangle.Y },
				{ rectangle.X + rectangle.Width, rectangle.Y },
				{ rectangle.X + rectangle.Width, rectangle.Y + rectangle.Height },
				{ rectangle.X, rectangle.Y + rectangle.Height }
			};
			glm::vec3 worldCorners[4]{};
			bool valid = true;
			for (size_t index = 0; index < std::size(localCorners); ++index)
			{
				const glm::vec4 world = transformIt->second
					* glm::vec4(localCorners[index], 0.0f, 1.0f);
				valid &= std::isfinite(world.x) && std::isfinite(world.y)
					&& std::isfinite(world.z) && std::isfinite(world.w);
				worldCorners[index] = glm::vec3(world);
			}
			if (!valid)
				continue;

			const glm::vec4 color = isSelected
				? glm::vec4(0.24f, 0.64f, 1.0f, 1.0f)
				: glm::vec4(0.78f, 0.78f, 0.78f, 0.5f);
			for (size_t index = 0; index < std::size(worldCorners); ++index)
				Renderer2D::DrawLine(worldCorners[index],
					worldCorners[(index + 1) % std::size(worldCorners)], color,
					entityID);

			if (isSelected)
			{
				const float width = glm::length(worldCorners[1] - worldCorners[0]);
				const float height = glm::length(worldCorners[3] - worldCorners[0]);
				const float markerSize = std::clamp(
					std::min(width, height) * 0.018f, 0.08f, 0.24f);
				for (const glm::vec3& corner : worldCorners)
				{
					const glm::mat4 markerTransform = glm::translate(
						glm::mat4(1.0f), corner)
						* glm::scale(glm::mat4(1.0f), glm::vec3(
							markerSize, markerSize, 1.0f));
					Renderer2D::DrawCircle(markerTransform, color, 1.0f,
						0.01f, entityID);
				}
			}
		}
		Renderer2D::EndScene();
		RenderCommand::SetDepthTest(true);
		Renderer2D::SetLineWidth(previousLineWidth);
	}

	bool EditorViewportHandles::WorldToScreen(const glm::vec3& worldPosition, glm::vec2& screenPosition) const
	{
		const glm::vec2 viewportSize = m_Context.Bounds[1] - m_Context.Bounds[0];
		if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return false;

		const glm::vec4 clip = m_Context.Camera.GetViewProjection() * glm::vec4(worldPosition, 1.0f);
		if (!std::isfinite(clip.w) || clip.w <= 0.000001f)
			return false;
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y))
			return false;

		screenPosition.x = m_Context.Bounds[0].x + (ndc.x * 0.5f + 0.5f) * viewportSize.x;
		screenPosition.y = m_Context.Bounds[0].y + (0.5f - ndc.y * 0.5f) * viewportSize.y;
		return std::isfinite(screenPosition.x) && std::isfinite(screenPosition.y);
	}

	bool EditorViewportHandles::ScreenToWorldOnPlane(const glm::vec2& screenPosition, float worldZ,
		glm::vec2& worldPosition) const
	{
		const glm::vec2 viewportSize = m_Context.Bounds[1] - m_Context.Bounds[0];
		if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return false;

		const float ndcX = ((screenPosition.x - m_Context.Bounds[0].x) / viewportSize.x) * 2.0f - 1.0f;
		const float ndcY = 1.0f - ((screenPosition.y - m_Context.Bounds[0].y) / viewportSize.y) * 2.0f;
		const glm::mat4 inverseViewProjection = glm::inverse(m_Context.Camera.GetViewProjection());
		glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
		glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
		if (std::abs(nearPoint.w) <= 0.000001f || std::abs(farPoint.w) <= 0.000001f)
			return false;
		nearPoint /= nearPoint.w;
		farPoint /= farPoint.w;

		const glm::vec3 ray = glm::vec3(farPoint - nearPoint);
		if (!std::isfinite(ray.z) || std::abs(ray.z) <= 0.000001f)
			return false;
		const float distance = (worldZ - nearPoint.z) / ray.z;
		const glm::vec3 intersection = glm::vec3(nearPoint) + ray * distance;
		if (!std::isfinite(intersection.x) || !std::isfinite(intersection.y))
			return false;

		worldPosition = { intersection.x, intersection.y };
		return true;
	}

	bool EditorViewportHandles::ScreenToWorldRay(const glm::vec2& screenPosition,
		glm::vec3& rayOrigin, glm::vec3& rayDirection) const
	{
		const glm::vec2 viewportSize = m_Context.Bounds[1] - m_Context.Bounds[0];
		if (viewportSize.x <= 0.0f || viewportSize.y <= 0.0f)
			return false;

		const float ndcX = ((screenPosition.x - m_Context.Bounds[0].x) / viewportSize.x) * 2.0f - 1.0f;
		const float ndcY = 1.0f - ((screenPosition.y - m_Context.Bounds[0].y) / viewportSize.y) * 2.0f;
		const glm::mat4 inverseViewProjection = glm::inverse(m_Context.Camera.GetViewProjection());
		glm::vec4 nearPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
		glm::vec4 farPoint = inverseViewProjection * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
		if (std::abs(nearPoint.w) <= 0.000001f || std::abs(farPoint.w) <= 0.000001f)
			return false;
		nearPoint /= nearPoint.w;
		farPoint /= farPoint.w;

		const glm::vec3 delta = glm::vec3(farPoint - nearPoint);
		const float len = glm::length(delta);
		if (!std::isfinite(len) || len <= 0.000001f)
			return false;
		rayOrigin = glm::vec3(nearPoint);
		rayDirection = delta / len;
		return std::isfinite(rayOrigin.x) && std::isfinite(rayOrigin.y) && std::isfinite(rayOrigin.z);
	}

	void EditorViewportHandles::ResetRectTransformEditState()
	{
		if (m_ViewportState.UIRectTransactionActive)
		{
			m_ViewportState.UIRectTransactionActive = false;
			m_Context.CommitTransaction();
		}
		m_ViewportState.UIRectDragActive = false;
		m_ViewportState.UIRectHandleHovered = false;
		m_ViewportState.UIRectEditEntity = UUID(0);
	}

	bool EditorViewportHandles::UI_RectTransformHandles()
	{
		Entity selected = m_Context.Hierarchy.GetSelectedEntity();
		if (!m_Context.Scene || !selected
			|| !m_Context.Scene->IsVisibleInEditorScene(selected))
		{
			ResetRectTransformEditState();
			return false;
		}

		// A screen-space Canvas owns the reference-resolution plane drawn by
		// RenderSceneCanvasOverlay. Its ordinary Transform does not move runtime UI.
		if (selected.HasComponent<Canvas>())
		{
			ResetRectTransformEditState();
			return true;
		}
		if (!selected.HasComponent<RectTransform>())
		{
			ResetRectTransformEditState();
			return false;
		}

		const glm::vec2 viewportDisplaySize = m_Context.Bounds[1] - m_Context.Bounds[0];
		if (viewportDisplaySize.x <= 0.0f || viewportDisplaySize.y <= 0.0f)
		{
			ResetRectTransformEditState();
			return true;
		}

		const RuntimeUILayoutSnapshot layout = RuntimeUISystem::BuildEditorLayout(
			*m_Context.Scene, RuntimeUIVisibilityMode::Editor);
		const UUID selectedID = selected.GetUUID();
		const auto rectangleIt = layout.Rectangles.find(selectedID);
		const auto scaleIt = layout.Scales.find(selectedID);
		const auto uiTransformIt = layout.Transforms.find(selectedID);
		if (rectangleIt == layout.Rectangles.end() || scaleIt == layout.Scales.end()
			|| uiTransformIt == layout.Transforms.end()
			|| !std::isfinite(scaleIt->second) || scaleIt->second <= 0.0f)
		{
			ResetRectTransformEditState();
			return true;
		}

		const UIRect& rectangle = rectangleIt->second;
		auto toSceneScreen = [&](const glm::vec2& point, ImVec2& output)
		{
			const glm::vec4 transformed = uiTransformIt->second
				* glm::vec4(point, 0.0f, 1.0f);
			glm::vec2 screen;
			if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y)
				|| !std::isfinite(transformed.z)
				|| !WorldToScreen(glm::vec3(transformed), screen))
				return false;
			output = ImVec2(screen.x, screen.y);
			return true;
		};
		const glm::vec2 localCorners[4] = {
			{ rectangle.X, rectangle.Y },
			{ rectangle.X + rectangle.Width, rectangle.Y },
			{ rectangle.X + rectangle.Width, rectangle.Y + rectangle.Height },
			{ rectangle.X, rectangle.Y + rectangle.Height }
		};
		ImVec2 rectCorners[4]{};
		bool visible = true;
		for (size_t index = 0; index < std::size(localCorners); ++index)
			visible &= toSceneScreen(localCorners[index], rectCorners[index]);
		const glm::vec2 pivotPosition{
			rectangle.X + rectangle.Width * selected.GetComponent<RectTransform>().Pivot.x,
			rectangle.Y + rectangle.Height * selected.GetComponent<RectTransform>().Pivot.y };
		glm::vec2 centerPosition{ rectangle.X + rectangle.Width * 0.5f,
			rectangle.Y + rectangle.Height * 0.5f };
		if (!m_Context.Scene->GetChildrenUUIDs(selected).empty()) {
			if (m_Context.UsePivot())
				centerPosition = pivotPosition;
			else {
				glm::vec3 minimum, maximum;
				if (GetEntityBounds(selected, minimum, maximum)
					&& std::abs(glm::determinant(uiTransformIt->second)) > 0.000001f)
					centerPosition = glm::vec2(glm::inverse(uiTransformIt->second)
						* glm::vec4((minimum + maximum) * 0.5f, 1.0f));
			}
		}
		ImVec2 pivotScreen{};
		visible &= toSceneScreen(centerPosition, pivotScreen);
		if (!visible)
		{
			ResetRectTransformEditState();
			return true;
		}

		ImDrawList* draw = ImGui::GetWindowDrawList();
		ImGui::PushClipRect(ImVec2(m_Context.Bounds[0].x, m_Context.Bounds[0].y),
			ImVec2(m_Context.Bounds[1].x, m_Context.Bounds[1].y), true);
		const ImU32 outline = IM_COL32(72, 166, 255, 255);
		draw->AddPolyline(rectCorners, 4, outline, ImDrawFlags_Closed, 1.5f);
		draw->AddCircleFilled(pivotScreen, 4.0f, outline);
		draw->AddLine(ImVec2(pivotScreen.x - 9.0f, pivotScreen.y),
			ImVec2(pivotScreen.x + 9.0f, pivotScreen.y), outline, 1.5f);
		draw->AddLine(ImVec2(pivotScreen.x, pivotScreen.y - 9.0f),
			ImVec2(pivotScreen.x, pivotScreen.y + 9.0f), outline, 1.5f);
		ImGui::PopClipRect();

		Entity parent = m_Context.Scene->GetParent(selected);
		const bool layoutControlled = parent && parent.HasComponent<UILayoutGroup>()
			&& parent.GetComponent<UILayoutGroup>().Enabled;
		glm::mat4 parentCanvasTransform(1.0f);
		if (parent && parent.HasComponent<ID>())
		{
			const auto parentTransformIt = layout.Transforms.find(parent.GetUUID());
			if (parentTransformIt != layout.Transforms.end())
				parentCanvasTransform = parentTransformIt->second;
		}
		const float parentDeterminant = glm::determinant(parentCanvasTransform);
		const bool parentTransformInvertible = std::isfinite(parentDeterminant)
			&& std::abs(parentDeterminant) > 0.000001f;
		const glm::mat4 inverseParentCanvasTransform = parentTransformInvertible
			? glm::inverse(parentCanvasTransform) : glm::mat4(1.0f);
		const bool translateTool = m_Context.GizmoType == ImGuizmo::OPERATION::TRANSLATE;
		const bool rotateTool = m_Context.GizmoType == ImGuizmo::OPERATION::ROTATE;
		const bool scaleTool = m_Context.GizmoType == ImGuizmo::OPERATION::SCALE;
		const bool supportedTool = translateTool || rotateTool || scaleTool;
		const bool transformToolAvailable = translateTool
			|| selected.HasComponent<Transform>();
		// A layout group authors its children's positions. Rotation and scale remain
		// independent, matching Unity's driven RectTransform behaviour.
		const bool canManipulate = m_Context.IsEditing()
			&& supportedTool && transformToolAvailable
			&& parentTransformInvertible && (!translateTool || !layoutControlled)
			&& (!m_Context.PointerBlocked() || m_ViewportState.UIRectDragActive);

		if (m_ViewportState.UIRectTransactionActive && m_ViewportState.UIRectEditEntity != selectedID)
			ResetRectTransformEditState();

		const ImVec2 mouse = ImGui::GetMousePos();
		const bool rectangleHovered = m_Context.CanvasHovered()
			&& (ImTriangleContainsPoint(rectCorners[0], rectCorners[1],
				rectCorners[2], mouse)
				|| ImTriangleContainsPoint(rectCorners[0], rectCorners[2],
					rectCorners[3], mouse));
		bool gizmoHovered = false;
		bool gizmoUsing = false;
		bool manipulated = false;
		glm::mat4 gizmoTransform(1.0f);
		glm::vec2 gizmoPosition = pivotPosition;
		if (canManipulate)
		{
			glm::vec3 gizmoRotation(0.0f);
			glm::vec3 gizmoScale(1.0f);
			if (selected.HasComponent<Transform>())
			{
				const auto& authoredTransform = selected.GetComponent<Transform>();
				gizmoRotation.z = authoredTransform._LocalRotation.z;
				gizmoScale.x = std::abs(authoredTransform._LocalScale.x) > 0.0001f
					? authoredTransform._LocalScale.x : 0.0001f;
				gizmoScale.y = std::abs(authoredTransform._LocalScale.y) > 0.0001f
					? authoredTransform._LocalScale.y : 0.0001f;
			}
			// Runtime UI composes each RectTransform in canvas space. Include the
			// accumulated parent frame so nested rotated/scaled controls receive a
			// gizmo at the visible rectangle center and with the same visible axes.
			// Single UI handles use the rectangle's geometric center. Anchors and
			// the authored layout pivot still determine placement in the canvas.
			gizmoPosition = glm::vec2(inverseParentCanvasTransform * uiTransformIt->second
				* glm::vec4(centerPosition, 0.0f, 1.0f));
			gizmoTransform = parentCanvasTransform * Math::ComposeTransform(
				{ gizmoPosition.x, gizmoPosition.y, 0.0f },
				gizmoRotation, gizmoScale);

			// Use the real Scene camera for both Canvas content and its gizmo. In 2D
			// mode the depth axis is edge-on, leaving the planar X/Y controls visible
			// without changing ImGuizmo itself.
			glm::mat4 gizmoView(1.0f);
			glm::mat4 gizmoProjection(1.0f);
			m_Context.Camera.GetRightHandedToolMatrices(gizmoView,
				gizmoProjection);
			ImGuizmo::AllowAxisFlip(false);
			ImGuizmo::SetOrthographic(m_Context.Camera.IsOrthographic());
			ImGuizmo::SetDrawlist();
			ImGuizmo::SetRect(m_Context.Bounds[0].x, m_Context.Bounds[0].y,
				viewportDisplaySize.x, viewportDisplaySize.y);
			ImGuizmo::SetID(static_cast<int>(static_cast<uint64_t>(selectedID)
				& 0x7fffffffULL));

			float snapValues[3] = { 0.0f, 0.0f, 0.0f };
			float* snap = nullptr;
			if (ImGui::GetIO().KeyCtrl)
			{
				if (translateTool)
				{
					const float canvasPixel = scaleIt->second
						/ RuntimeUISystem::EditorCanvasPixelsPerUnit;
					snapValues[0] = canvasPixel;
					snapValues[1] = canvasPixel;
					snapValues[2] = canvasPixel;
				}
				else if (rotateTool)
					snapValues[0] = snapValues[1] = snapValues[2] = 15.0f;
				else
					snapValues[0] = snapValues[1] = snapValues[2] = 0.1f;
				snap = snapValues;
			}

			manipulated = ImGuizmo::Manipulate(glm::value_ptr(gizmoView),
				glm::value_ptr(gizmoProjection),
				static_cast<ImGuizmo::OPERATION>(m_Context.GizmoType),
				m_Context.UseLocal()
					? ImGuizmo::LOCAL : ImGuizmo::WORLD,
				glm::value_ptr(gizmoTransform), nullptr, snap);
			gizmoUsing = ImGuizmo::IsUsing();
			gizmoHovered = ImGuizmo::IsOver(
				static_cast<ImGuizmo::OPERATION>(m_Context.GizmoType));
		}

		// The native mouse event is dispatched before this ImGui pass. Preserve the
		// result for the next event so transparent text/image pixels cannot select
		// world geometry underneath the RectTransform or its ImGuizmo handles.
		m_ViewportState.UIRectHandleHovered = rectangleHovered
			|| (canManipulate && (gizmoHovered || gizmoUsing));
		if (rectangleHovered && translateTool && layoutControlled)
			ImGui::SetTooltip("Position is controlled by the parent UI Layout Group");

		if (gizmoUsing && !m_ViewportState.UIRectTransactionActive)
		{
			const char* label = translateTool ? "Move UI Element"
				: (rotateTool ? "Rotate UI Element" : "Scale UI Element");
			m_Context.BeginTransaction(label);
			m_ViewportState.UIRectTransactionActive = m_Context.HasTransaction();
			m_ViewportState.UIRectEditEntity = selectedID;
		}
		m_ViewportState.UIRectDragActive = gizmoUsing;

		if (manipulated && m_ViewportState.UIRectTransactionActive
			&& m_ViewportState.UIRectEditEntity == selectedID)
		{
			glm::vec3 translation{}, rotation{}, scale{};
			const glm::mat4 localGizmoTransform = inverseParentCanvasTransform
				* gizmoTransform;
			if (Math::DecomposeTransform(localGizmoTransform,
				translation, rotation, scale))
			{
				bool changed = false;
				if (translateTool)
				{
					glm::vec2 position = selected.GetComponent<RectTransform>()
						.AnchoredPosition
						+ (glm::vec2(translation) - gizmoPosition) / scaleIt->second;
					if (ImGui::GetIO().KeyCtrl)
						position = glm::round(position);
					auto& rectTransform = selected.GetComponent<RectTransform>();
					if (rectTransform.AnchoredPosition != position)
					{
						rectTransform.AnchoredPosition = position;
						changed = true;
					}
				}
				else
				{
					auto& authoredTransform = selected.GetComponent<Transform>();
					glm::vec3 localRotation = authoredTransform._LocalRotation;
					glm::vec3 localScale = authoredTransform._LocalScale;
					if (rotateTool)
						localRotation.z = rotation.z;
					else
					{
						localScale.x = scale.x;
						localScale.y = scale.y;
					}
					const glm::mat4 localTransform = Math::ComposeTransform(
						authoredTransform._LocalTranslation, localRotation, localScale);
					changed = m_Context.Scene->SetLocalTransform(selected, localTransform);
					if (changed) {
						// Keep the visible center stationary when rotating/scaling an
						// off-center pivot: center = pivot + rotationScale * offset.
						const glm::vec2 offset = centerPosition - pivotPosition;
						const glm::vec2 rotatedOffset = glm::vec2(Math::ComposeTransform(
							glm::vec3(0.0f), localRotation, localScale) * glm::vec4(offset, 0.0f, 0.0f));
						selected.GetComponent<RectTransform>().AnchoredPosition +=
							(glm::vec2(translation) - rotatedOffset - pivotPosition) / scaleIt->second;
					}
				}
				if (changed)
					m_Context.UpdateTransaction();
			}
		}

		if (m_ViewportState.UIRectTransactionActive && !gizmoUsing)
			ResetRectTransformEditState();
		return true;
	}

	void EditorViewportHandles::ResetColliderEditState()
	{
		if (m_ViewportState.ColliderTransactionActive)
		{
			m_ViewportState.ColliderTransactionActive = false;
			m_Context.CommitTransaction();
		}
		m_ViewportState.ActiveColliderHandle = ColliderEditHandle::None;
		m_ViewportState.ColliderEditEntity = UUID(0);
		m_ViewportState.ColliderDragStartMouseWorld = { 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartCenter = { 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartHalfSize = { 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartRadius = 0.0f;
		m_ViewportState.ColliderDragPlaneZ = 0.0f;
		m_ViewportState.ColliderDragStartOffset3D = { 0.0f, 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartSize3D = { 0.5f, 0.5f, 0.5f };
		m_ViewportState.ColliderDragStartHeight3D = 2.0f;
		m_ViewportState.ColliderDragStartCenter3D = { 0.0f, 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartAxisDir3D = { 1.0f, 0.0f, 0.0f };
		m_ViewportState.ColliderDragStartAxisT = 0.0f;
		m_ViewportState.ColliderDragStartPlaneHit3D = { 0.0f, 0.0f, 0.0f };
		m_ViewportState.ColliderDragPlaneNormal3D = { 0.0f, 0.0f, 1.0f };
		m_ViewportState.ColliderHandleHovered = false;
	}

	void EditorViewportHandles::UI_ColliderEditHandles()
	{
		m_ViewportState.ColliderHandleHovered = false;
		const SceneHierarchyPanel::ColliderEditMode editMode = m_Context.Hierarchy.GetColliderEditMode();
		Entity selectedEntity = m_Context.Hierarchy.GetSelectedEntity();
		if (!m_Context.IsEditing() ||
			editMode == SceneHierarchyPanel::ColliderEditMode::None ||
			!m_Context.Scene ||
			!selectedEntity || !selectedEntity.HasComponent<Transform>() ||
			!selectedEntity.HasComponent<ID>() ||
			!m_Context.Scene->IsVisibleInEditorScene(selectedEntity))
		{
			ResetColliderEditState();
			return;
		}

		const UUID selectedUUID = selectedEntity.GetUUID();
		if (m_ViewportState.ActiveColliderHandle != ColliderEditHandle::None &&
			m_ViewportState.ColliderEditEntity != selectedUUID)
			ResetColliderEditState();

		const bool is3DMode =
			editMode == SceneHierarchyPanel::ColliderEditMode::Box3D
			|| editMode == SceneHierarchyPanel::ColliderEditMode::Sphere3D
			|| editMode == SceneHierarchyPanel::ColliderEditMode::Capsule3D
			|| editMode == SceneHierarchyPanel::ColliderEditMode::Character3D;

		if (is3DMode)
		{
			const glm::mat4 world = m_Context.Scene->GetRuntimeRenderTransform(selectedUUID);
			const glm::vec3 worldPos(world[3]);
			glm::vec3 worldScale(
				std::max(1.0e-4f, glm::length(glm::vec3(world[0]))),
				std::max(1.0e-4f, glm::length(glm::vec3(world[1]))),
				std::max(1.0e-4f, glm::length(glm::vec3(world[2]))));
			glm::mat3 rotBasis(
				glm::vec3(world[0]) / worldScale.x,
				glm::vec3(world[1]) / worldScale.y,
				glm::vec3(world[2]) / worldScale.z);
			if (glm::determinant(rotBasis) < 0.0f) rotBasis[0] = -rotBasis[0];
			const glm::quat worldRot = glm::normalize(glm::quat_cast(rotBasis));
			const glm::quat invWorldRot = glm::conjugate(worldRot);

			const glm::vec3 camPos = m_Context.Camera.GetPosition();
			const glm::vec3 camForward = m_Context.Camera.GetForwardDirection();
			const float handleRadius = 6.0f;
			const bool orientationBlocksActivation =
				m_Context.PointerBlocked()
				&& m_ViewportState.ActiveColliderHandle == ColliderEditHandle::None;

			auto projectRayToAxis = [](const glm::vec3& rayOrigin, const glm::vec3& rayDir,
				const glm::vec3& axisOrigin, const glm::vec3& axisDir, float& outT) -> bool
			{
				const glm::vec3 w0 = rayOrigin - axisOrigin;
				const float b = glm::dot(rayDir, axisDir);
				const float d = glm::dot(rayDir, w0);
				const float e = glm::dot(axisDir, w0);
				const float denom = 1.0f - b * b;
				if (!std::isfinite(denom) || denom <= 1.0e-4f)
					return false;
				outT = (e - b * d) / denom;
				return std::isfinite(outT);
			};

			auto intersectRayPlane = [](const glm::vec3& rayOrigin, const glm::vec3& rayDir,
				const glm::vec3& planePoint, const glm::vec3& planeNormal, glm::vec3& outHit) -> bool
			{
				const float denom = glm::dot(rayDir, planeNormal);
				if (!std::isfinite(denom) || std::abs(denom) <= 1.0e-5f)
					return false;
				const float t = glm::dot(planePoint - rayOrigin, planeNormal) / denom;
				outHit = rayOrigin + rayDir * t;
				return std::isfinite(outHit.x) && std::isfinite(outHit.y) && std::isfinite(outHit.z);
			};

			struct Handle3DItem
			{
				ColliderEditHandle Handle = ColliderEditHandle::None;
				const char* ID = "";
				glm::vec3 WorldPos{ 0.0f };
				glm::vec3 AxisDir{ 1.0f, 0.0f, 0.0f };
				bool IsOffset = false;
				float ViewDepth = 0.0f;
			};

			glm::vec3 colliderCenterWorld = worldPos;
			glm::vec3 currentOffset(0.0f);
			glm::vec3 currentSize(0.5f);
			float currentRadius = 0.5f;
			float currentHeight = 2.0f;
			int capsuleDir = 1;
			std::vector<Handle3DItem> handles;
			handles.reserve(7);

			const glm::vec3 axisX = worldRot * glm::vec3(1.0f, 0.0f, 0.0f);
			const glm::vec3 axisY = worldRot * glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::vec3 axisZ = worldRot * glm::vec3(0.0f, 0.0f, 1.0f);

			auto pushHandle = [&](ColliderEditHandle h, const char* id, const glm::vec3& pos,
				const glm::vec3& axis, bool isOffset)
			{
				handles.push_back({ h, id, pos, axis, isOffset, glm::dot(pos - camPos, camForward) });
			};

			if (editMode == SceneHierarchyPanel::ColliderEditMode::Box3D && selectedEntity.HasComponent<BoxCollider3D>())
			{
				const auto& c = selectedEntity.GetComponent<BoxCollider3D>();
				currentOffset = c.Offset;
				currentSize = glm::abs(c.Size);
				colliderCenterWorld = worldPos + worldRot * (c.Offset * worldScale);
				const glm::vec3 h = currentSize * worldScale;
				pushHandle(ColliderEditHandle::Box3DNegX, "Box3DNegX", colliderCenterWorld - axisX * h.x, -axisX, false);
				pushHandle(ColliderEditHandle::Box3DPosX, "Box3DPosX", colliderCenterWorld + axisX * h.x, axisX, false);
				pushHandle(ColliderEditHandle::Box3DNegY, "Box3DNegY", colliderCenterWorld - axisY * h.y, -axisY, false);
				pushHandle(ColliderEditHandle::Box3DPosY, "Box3DPosY", colliderCenterWorld + axisY * h.y, axisY, false);
				pushHandle(ColliderEditHandle::Box3DNegZ, "Box3DNegZ", colliderCenterWorld - axisZ * h.z, -axisZ, false);
				pushHandle(ColliderEditHandle::Box3DPosZ, "Box3DPosZ", colliderCenterWorld + axisZ * h.z, axisZ, false);
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Sphere3D && selectedEntity.HasComponent<SphereCollider3D>())
			{
				const auto& c = selectedEntity.GetComponent<SphereCollider3D>();
				currentOffset = c.Offset;
				currentRadius = std::abs(c.Radius);
				colliderCenterWorld = worldPos + worldRot * (c.Offset * worldScale);
				const float r = std::max(0.01f, currentRadius * std::max({ worldScale.x, worldScale.y, worldScale.z }));
				pushHandle(ColliderEditHandle::Sphere3DNegX, "Sphere3DNegX", colliderCenterWorld - axisX * r, -axisX, false);
				pushHandle(ColliderEditHandle::Sphere3DPosX, "Sphere3DPosX", colliderCenterWorld + axisX * r, axisX, false);
				pushHandle(ColliderEditHandle::Sphere3DNegY, "Sphere3DNegY", colliderCenterWorld - axisY * r, -axisY, false);
				pushHandle(ColliderEditHandle::Sphere3DPosY, "Sphere3DPosY", colliderCenterWorld + axisY * r, axisY, false);
				pushHandle(ColliderEditHandle::Sphere3DNegZ, "Sphere3DNegZ", colliderCenterWorld - axisZ * r, -axisZ, false);
				pushHandle(ColliderEditHandle::Sphere3DPosZ, "Sphere3DPosZ", colliderCenterWorld + axisZ * r, axisZ, false);
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Capsule3D && selectedEntity.HasComponent<CapsuleCollider3D>())
			{
				const auto& c = selectedEntity.GetComponent<CapsuleCollider3D>();
				currentOffset = c.Offset;
				currentRadius = std::abs(c.Radius);
				currentHeight = std::abs(c.Height);
				capsuleDir = std::clamp(c.Direction, 0, 2);
				const float hScale = capsuleDir == 0 ? worldScale.x : (capsuleDir == 2 ? worldScale.z : worldScale.y);
				const float rScale = capsuleDir == 0 ? std::max(worldScale.y, worldScale.z)
					: (capsuleDir == 2 ? std::max(worldScale.x, worldScale.y) : std::max(worldScale.x, worldScale.z));
				const glm::vec3 capAxis = capsuleDir == 0 ? axisX : (capsuleDir == 2 ? axisZ : axisY);
				const glm::vec3 capU = capsuleDir == 0 ? axisY : axisX;
				const glm::vec3 capV = glm::cross(capAxis, capU);
				colliderCenterWorld = worldPos + worldRot * (c.Offset * worldScale);
				const float r = std::max(0.01f, currentRadius * rScale);
				const float halfH = std::max(r, currentHeight * hScale * 0.5f);
				pushHandle(ColliderEditHandle::Capsule3DNegAxis, "Cap3DNegAxis", colliderCenterWorld - capAxis * halfH, -capAxis, false);
				pushHandle(ColliderEditHandle::Capsule3DPosAxis, "Cap3DPosAxis", colliderCenterWorld + capAxis * halfH, capAxis, false);
				pushHandle(ColliderEditHandle::Capsule3DNegU, "Cap3DNegU", colliderCenterWorld - capU * r, -capU, false);
				pushHandle(ColliderEditHandle::Capsule3DPosU, "Cap3DPosU", colliderCenterWorld + capU * r, capU, false);
				pushHandle(ColliderEditHandle::Capsule3DNegV, "Cap3DNegV", colliderCenterWorld - capV * r, -capV, false);
				pushHandle(ColliderEditHandle::Capsule3DPosV, "Cap3DPosV", colliderCenterWorld + capV * r, capV, false);
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Character3D && selectedEntity.HasComponent<CharacterController3D>())
			{
				const auto& cc = selectedEntity.GetComponent<CharacterController3D>();
				currentOffset = cc.Offset;
				currentRadius = std::max(0.05f, std::abs(cc.Radius));
				currentHeight = std::max(2.0f * currentRadius, std::abs(cc.Height));
				colliderCenterWorld = worldPos + cc.Offset;
				const float halfH = std::max(currentRadius, currentHeight * 0.5f);
				pushHandle(ColliderEditHandle::Capsule3DNegAxis, "CC3DNegAxis", colliderCenterWorld - axisY * halfH, -axisY, false);
				pushHandle(ColliderEditHandle::Capsule3DPosAxis, "CC3DPosAxis", colliderCenterWorld + axisY * halfH, axisY, false);
				pushHandle(ColliderEditHandle::Capsule3DNegU, "CC3DNegU", colliderCenterWorld - axisX * currentRadius, -axisX, false);
				pushHandle(ColliderEditHandle::Capsule3DPosU, "CC3DPosU", colliderCenterWorld + axisX * currentRadius, axisX, false);
				pushHandle(ColliderEditHandle::Capsule3DNegV, "CC3DNegV", colliderCenterWorld - axisZ * currentRadius, -axisZ, false);
				pushHandle(ColliderEditHandle::Capsule3DPosV, "CC3DPosV", colliderCenterWorld + axisZ * currentRadius, axisZ, false);
			}
			else
			{
				ResetColliderEditState();
				return;
			}

			// Draw back-to-front so closer 3D handles render on top and win clicks.
			std::sort(handles.begin(), handles.end(), [](const Handle3DItem& a, const Handle3DItem& b) {
				return a.ViewDepth > b.ViewDepth;
			});
			// Submit the center offset diamond last so it remains reachable on tiny colliders.
			pushHandle(ColliderEditHandle::Offset3D, "Offset3D", colliderCenterWorld, camForward, true);

			const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
			ImDrawList* draw = ImGui::GetWindowDrawList();
			ImGui::PushClipRect(ImVec2(m_Context.Bounds[0].x, m_Context.Bounds[0].y),
				ImVec2(m_Context.Bounds[1].x, m_Context.Bounds[1].y), true);
			ImGui::PushID("ColliderEditHandles3D");
			ImGui::PushID(static_cast<int>(selectedEntity));

			for (const Handle3DItem& item : handles)
			{
				glm::vec2 screenPosition;
				if (!WorldToScreen(item.WorldPos, screenPosition))
					continue;
				if (screenPosition.x < m_Context.Bounds[0].x - handleRadius ||
					screenPosition.x > m_Context.Bounds[1].x + handleRadius ||
					screenPosition.y < m_Context.Bounds[0].y - handleRadius ||
					screenPosition.y > m_Context.Bounds[1].y + handleRadius)
					continue;

				const ImVec2 minimum(screenPosition.x - handleRadius, screenPosition.y - handleRadius);
				const ImVec2 maximum(screenPosition.x + handleRadius, screenPosition.y + handleRadius);
				ImGui::PushID(item.ID);
				bool hovered = false;
				bool active = false;
				if (!orientationBlocksActivation)
				{
					ImGui::SetCursorScreenPos(minimum);
					ImGui::InvisibleButton("##handle3d", ImVec2(handleRadius * 2.0f, handleRadius * 2.0f));
					hovered = ImGui::IsItemHovered();
					active = m_ViewportState.ActiveColliderHandle == item.Handle && ImGui::IsItemActive();
				}
				m_ViewportState.ColliderHandleHovered = m_ViewportState.ColliderHandleHovered || hovered || active;
				if (hovered || active)
					ImGui::SetMouseCursor(item.IsOffset ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Hand);

				if (!orientationBlocksActivation && ImGui::IsItemActivated())
				{
					const ImVec2 mouse = ImGui::GetMousePos();
					glm::vec3 rayOrigin, rayDir;
					if (ScreenToWorldRay({ mouse.x, mouse.y }, rayOrigin, rayDir))
					{
						bool ready = false;
						float startT = 0.0f;
						glm::vec3 startHit(0.0f);
						if (item.IsOffset)
							ready = intersectRayPlane(rayOrigin, rayDir, colliderCenterWorld, camForward, startHit);
						else
							ready = projectRayToAxis(rayOrigin, rayDir, colliderCenterWorld, item.AxisDir, startT);

						if (ready)
						{
							m_Context.BeginTransaction("Collider Drag");
							m_ViewportState.ColliderTransactionActive = m_Context.HasTransaction();
							m_ViewportState.ActiveColliderHandle = item.Handle;
							m_ViewportState.ColliderEditEntity = selectedUUID;
							m_ViewportState.ColliderDragStartOffset3D = currentOffset;
							m_ViewportState.ColliderDragStartSize3D = currentSize;
							m_ViewportState.ColliderDragStartRadius = currentRadius;
							m_ViewportState.ColliderDragStartHeight3D = currentHeight;
							m_ViewportState.ColliderDragStartCenter3D = colliderCenterWorld;
							m_ViewportState.ColliderDragStartAxisDir3D = item.AxisDir;
							m_ViewportState.ColliderDragStartAxisT = startT;
							m_ViewportState.ColliderDragStartPlaneHit3D = startHit;
							m_ViewportState.ColliderDragPlaneNormal3D = camForward;
						}
					}
				}

				const ImU32 handleColor = active
					? IM_COL32(255, 176, 65, 255)
					: hovered ? IM_COL32(220, 255, 185, 255) : IM_COL32(115, 235, 110, 255);
				if (item.IsOffset)
				{
					const ImVec2 top(screenPosition.x, screenPosition.y - handleRadius);
					const ImVec2 rightPoint(screenPosition.x + handleRadius, screenPosition.y);
					const ImVec2 bottom(screenPosition.x, screenPosition.y + handleRadius);
					const ImVec2 leftPoint(screenPosition.x - handleRadius, screenPosition.y);
					draw->AddQuadFilled(top, rightPoint, bottom, leftPoint, IM_COL32(25, 25, 25, 255));
					draw->AddQuadFilled(ImVec2(top.x, top.y + 1.5f),
						ImVec2(rightPoint.x - 1.5f, rightPoint.y),
						ImVec2(bottom.x, bottom.y - 1.5f),
						ImVec2(leftPoint.x + 1.5f, leftPoint.y), handleColor);
				}
				else
				{
					draw->AddRectFilled(minimum, maximum, IM_COL32(25, 25, 25, 255), 1.0f);
					draw->AddRectFilled(ImVec2(minimum.x + 1.5f, minimum.y + 1.5f),
						ImVec2(maximum.x - 1.5f, maximum.y - 1.5f), handleColor, 1.0f);
				}
				ImGui::PopID();
			}

			ImGui::PopID();
			ImGui::PopID();
			ImGui::PopClipRect();
			ImGui::SetCursorScreenPos(savedCursor);

			if (m_ViewportState.ActiveColliderHandle == ColliderEditHandle::None)
				return;
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				if (m_ViewportState.ColliderTransactionActive)
				{
					m_ViewportState.ColliderTransactionActive = false;
					m_Context.CommitTransaction();
				}
				m_ViewportState.ActiveColliderHandle = ColliderEditHandle::None;
				return;
			}

			const ImVec2 mouse = ImGui::GetMousePos();
			glm::vec3 rayOrigin, rayDir;
			if (!ScreenToWorldRay({ mouse.x, mouse.y }, rayOrigin, rayDir))
				return;

			const bool symmetric = ImGui::GetIO().KeyAlt;
			constexpr float minExtent = 0.005f;

			if (m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Offset3D)
			{
				glm::vec3 hit(0.0f);
				if (!intersectRayPlane(rayOrigin, rayDir, m_ViewportState.ColliderDragStartCenter3D,
					m_ViewportState.ColliderDragPlaneNormal3D, hit))
					return;
				const glm::vec3 worldDelta = hit - m_ViewportState.ColliderDragStartPlaneHit3D;
				if (editMode == SceneHierarchyPanel::ColliderEditMode::Character3D && selectedEntity.HasComponent<CharacterController3D>())
				{
					auto& cc = selectedEntity.GetComponent<CharacterController3D>();
					const glm::vec3 newOffset = m_ViewportState.ColliderDragStartOffset3D + worldDelta;
					if (glm::length(cc.Offset - newOffset) > 1.0e-5f)
					{
						cc.Offset = newOffset;
						m_Context.UpdateTransaction();
					}
				}
				else
				{
					const glm::vec3 localDelta = (invWorldRot * worldDelta) / worldScale;
					const glm::vec3 newOffset = m_ViewportState.ColliderDragStartOffset3D + localDelta;
					if (editMode == SceneHierarchyPanel::ColliderEditMode::Box3D && selectedEntity.HasComponent<BoxCollider3D>())
					{
						auto& c = selectedEntity.GetComponent<BoxCollider3D>();
						if (glm::length(c.Offset - newOffset) > 1.0e-5f) { c.Offset = newOffset; m_Context.UpdateTransaction(); }
					}
					else if (editMode == SceneHierarchyPanel::ColliderEditMode::Sphere3D && selectedEntity.HasComponent<SphereCollider3D>())
					{
						auto& c = selectedEntity.GetComponent<SphereCollider3D>();
						if (glm::length(c.Offset - newOffset) > 1.0e-5f) { c.Offset = newOffset; m_Context.UpdateTransaction(); }
					}
					else if (editMode == SceneHierarchyPanel::ColliderEditMode::Capsule3D && selectedEntity.HasComponent<CapsuleCollider3D>())
					{
						auto& c = selectedEntity.GetComponent<CapsuleCollider3D>();
						if (glm::length(c.Offset - newOffset) > 1.0e-5f) { c.Offset = newOffset; m_Context.UpdateTransaction(); }
					}
				}
				return;
			}

			float currentT = 0.0f;
			if (!projectRayToAxis(rayOrigin, rayDir, m_ViewportState.ColliderDragStartCenter3D,
				m_ViewportState.ColliderDragStartAxisDir3D, currentT))
				return;
			const float deltaWorld = currentT - m_ViewportState.ColliderDragStartAxisT;

			if (editMode == SceneHierarchyPanel::ColliderEditMode::Box3D && selectedEntity.HasComponent<BoxCollider3D>())
			{
				int axisIdx = 0;
				float sign = 1.0f;
				switch (m_ViewportState.ActiveColliderHandle)
				{
				case ColliderEditHandle::Box3DNegX: axisIdx = 0; sign = -1.0f; break;
				case ColliderEditHandle::Box3DPosX: axisIdx = 0; sign = 1.0f; break;
				case ColliderEditHandle::Box3DNegY: axisIdx = 1; sign = -1.0f; break;
				case ColliderEditHandle::Box3DPosY: axisIdx = 1; sign = 1.0f; break;
				case ColliderEditHandle::Box3DNegZ: axisIdx = 2; sign = -1.0f; break;
				case ColliderEditHandle::Box3DPosZ: axisIdx = 2; sign = 1.0f; break;
				default: return;
				}
				const float scaleAxis = worldScale[axisIdx];
				const float startWorldHalf = m_ViewportState.ColliderDragStartSize3D[axisIdx] * scaleAxis;
				const float requestedWorldHalf = startWorldHalf + (symmetric ? deltaWorld : deltaWorld * 0.5f);
				const float newWorldHalf = std::max(scaleAxis * minExtent, requestedWorldHalf);
				glm::vec3 newSize = m_ViewportState.ColliderDragStartSize3D;
				glm::vec3 newOffset = m_ViewportState.ColliderDragStartOffset3D;
				newSize[axisIdx] = newWorldHalf / scaleAxis;
				if (!symmetric)
					newOffset[axisIdx] += sign * (newWorldHalf - startWorldHalf) / scaleAxis;
				auto& c = selectedEntity.GetComponent<BoxCollider3D>();
				if (glm::length(c.Size - newSize) > 1.0e-5f || glm::length(c.Offset - newOffset) > 1.0e-5f)
				{
					c.Size = newSize;
					c.Offset = newOffset;
					m_Context.UpdateTransaction();
				}
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Sphere3D && selectedEntity.HasComponent<SphereCollider3D>())
			{
				const float maxScale = std::max({ worldScale.x, worldScale.y, worldScale.z });
				const float startWorldR = m_ViewportState.ColliderDragStartRadius * maxScale;
				const float newWorldR = std::max(maxScale * minExtent, startWorldR + deltaWorld);
				const float newRadius = newWorldR / maxScale;
				auto& c = selectedEntity.GetComponent<SphereCollider3D>();
				if (std::abs(c.Radius - newRadius) > 1.0e-5f)
				{
					c.Radius = newRadius;
					m_Context.UpdateTransaction();
				}
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Capsule3D && selectedEntity.HasComponent<CapsuleCollider3D>())
			{
				auto& c = selectedEntity.GetComponent<CapsuleCollider3D>();
				const int dir = std::clamp(c.Direction, 0, 2);
				const float hScale = dir == 0 ? worldScale.x : (dir == 2 ? worldScale.z : worldScale.y);
				const float rScale = dir == 0 ? std::max(worldScale.y, worldScale.z)
					: (dir == 2 ? std::max(worldScale.x, worldScale.y) : std::max(worldScale.x, worldScale.z));
				const bool isPole = m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DNegAxis
					|| m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DPosAxis;
				if (isPole)
				{
					const float sign = m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DPosAxis ? 1.0f : -1.0f;
					const float worldR = std::max(0.01f, m_ViewportState.ColliderDragStartRadius * rScale);
					const float startWorldHalfH = std::max(worldR, m_ViewportState.ColliderDragStartHeight3D * hScale * 0.5f);
					const float requestedWorldHalfH = startWorldHalfH + (symmetric ? deltaWorld : deltaWorld * 0.5f);
					const float newWorldHalfH = std::max(worldR, requestedWorldHalfH);
					const float newHeight = (newWorldHalfH * 2.0f) / hScale;
					glm::vec3 newOffset = m_ViewportState.ColliderDragStartOffset3D;
					if (!symmetric)
						newOffset[dir] += sign * (newWorldHalfH - startWorldHalfH) / hScale;
					if (std::abs(c.Height - newHeight) > 1.0e-5f || glm::length(c.Offset - newOffset) > 1.0e-5f)
					{
						c.Height = newHeight;
						c.Offset = newOffset;
						m_Context.UpdateTransaction();
					}
				}
				else
				{
					const float startWorldR = m_ViewportState.ColliderDragStartRadius * rScale;
					const float newWorldR = std::max(rScale * minExtent, startWorldR + deltaWorld);
					const float newRadius = newWorldR / rScale;
					const float minHeightForRadius = (newWorldR * 2.0f) / hScale;
					const float newHeight = std::max(m_ViewportState.ColliderDragStartHeight3D, minHeightForRadius);
					if (std::abs(c.Radius - newRadius) > 1.0e-5f || std::abs(c.Height - newHeight) > 1.0e-5f)
					{
						c.Radius = newRadius;
						c.Height = newHeight;
						m_Context.UpdateTransaction();
					}
				}
			}
			else if (editMode == SceneHierarchyPanel::ColliderEditMode::Character3D && selectedEntity.HasComponent<CharacterController3D>())
			{
				auto& cc = selectedEntity.GetComponent<CharacterController3D>();
				const bool isPole = m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DNegAxis
					|| m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DPosAxis;
				if (isPole)
				{
					const float sign = m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Capsule3DPosAxis ? 1.0f : -1.0f;
					const float r = std::max(0.05f, m_ViewportState.ColliderDragStartRadius);
					const float startHalfH = std::max(r, m_ViewportState.ColliderDragStartHeight3D * 0.5f);
					const float requestedHalfH = startHalfH + (symmetric ? deltaWorld : deltaWorld * 0.5f);
					const float newHalfH = std::max(r, requestedHalfH);
					const float newHeight = newHalfH * 2.0f;
					glm::vec3 newOffset = m_ViewportState.ColliderDragStartOffset3D;
					if (!symmetric)
						newOffset += axisY * (sign * (newHalfH - startHalfH));
					if (std::abs(cc.Height - newHeight) > 1.0e-5f || glm::length(cc.Offset - newOffset) > 1.0e-5f)
					{
						cc.Height = newHeight;
						cc.Offset = newOffset;
						m_Context.UpdateTransaction();
					}
				}
				else
				{
					const float newRadius = std::max(0.05f, m_ViewportState.ColliderDragStartRadius + deltaWorld);
					const float newHeight = std::max(m_ViewportState.ColliderDragStartHeight3D, newRadius * 2.0f);
					if (std::abs(cc.Radius - newRadius) > 1.0e-5f || std::abs(cc.Height - newHeight) > 1.0e-5f)
					{
						cc.Radius = newRadius;
						cc.Height = newHeight;
						m_Context.UpdateTransaction();
					}
				}
			}
			return;
		}

		const ColliderDebugShapeType expectedType =
			editMode == SceneHierarchyPanel::ColliderEditMode::Box
			? ColliderDebugShapeType::Box : ColliderDebugShapeType::Circle;
		const std::vector<ColliderDebugShape> shapes = m_Context.Scene->GetColliderDebugShapes(false);
		const auto shapeIt = std::find_if(shapes.begin(), shapes.end(),
			[&](const ColliderDebugShape& shape)
			{
				return shape.EntityID == selectedUUID && shape.Type == expectedType;
			});
		if (shapeIt == shapes.end())
		{
			ResetColliderEditState();
			return;
		}

		const ColliderDebugShape& shape = *shapeIt;
		const Transform& transform = selectedEntity.GetComponent<Transform>();
		const float scaleX = std::abs(transform._Scale.x);
		const float scaleY = std::abs(transform._Scale.y);
		const float maximumScale = std::max(scaleX, scaleY);
		if (scaleX <= 0.000001f || scaleY <= 0.000001f ||
			(editMode == SceneHierarchyPanel::ColliderEditMode::Circle && maximumScale <= 0.000001f))
		{
			ResetColliderEditState();
			return;
		}

		const float cosine = std::cos(shape.Rotation);
		const float sine = std::sin(shape.Rotation);
		const glm::vec2 right(cosine, sine);
		const glm::vec2 up(-sine, cosine);
		const glm::vec2 center = shape.Center;
		const float handleRadius = 6.0f;
		const bool orientationBlocksActivation =
			m_Context.PointerBlocked()
			&& m_ViewportState.ActiveColliderHandle == ColliderEditHandle::None;
		const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
		ImDrawList* draw = ImGui::GetWindowDrawList();
		ImGui::PushClipRect(ImVec2(m_Context.Bounds[0].x, m_Context.Bounds[0].y),
			ImVec2(m_Context.Bounds[1].x, m_Context.Bounds[1].y), true);
		ImGui::PushID("ColliderEditHandles");
		ImGui::PushID(static_cast<int>(selectedEntity));

		auto submitHandle = [&](ColliderEditHandle handle, const char* id,
			const glm::vec2& worldPosition, ImGuiMouseCursor cursor, bool offsetHandle)
		{
			glm::vec2 screenPosition;
			if (!WorldToScreen(glm::vec3(worldPosition, transform._Translation.z), screenPosition))
				return;
			if (screenPosition.x < m_Context.Bounds[0].x - handleRadius ||
				screenPosition.x > m_Context.Bounds[1].x + handleRadius ||
				screenPosition.y < m_Context.Bounds[0].y - handleRadius ||
				screenPosition.y > m_Context.Bounds[1].y + handleRadius)
				return;

			const ImVec2 minimum(screenPosition.x - handleRadius, screenPosition.y - handleRadius);
			const ImVec2 maximum(screenPosition.x + handleRadius, screenPosition.y + handleRadius);
			ImGui::PushID(id);
			bool hovered = false;
			bool active = false;
			if (!orientationBlocksActivation)
			{
				ImGui::SetCursorScreenPos(minimum);
				ImGui::InvisibleButton("##handle",
					ImVec2(handleRadius * 2.0f, handleRadius * 2.0f));
				hovered = ImGui::IsItemHovered();
				active = m_ViewportState.ActiveColliderHandle == handle && ImGui::IsItemActive();
			}
			m_ViewportState.ColliderHandleHovered = m_ViewportState.ColliderHandleHovered || hovered || active;
			if (hovered || active)
				ImGui::SetMouseCursor(cursor);

			if (!orientationBlocksActivation && ImGui::IsItemActivated())
			{
				glm::vec2 mouseWorld;
				const ImVec2 mouse = ImGui::GetMousePos();
				if (ScreenToWorldOnPlane({ mouse.x, mouse.y }, transform._Translation.z, mouseWorld))
				{
					m_Context.BeginTransaction("Collider Drag");
					m_ViewportState.ColliderTransactionActive =
						m_Context.HasTransaction();
					m_ViewportState.ActiveColliderHandle = handle;
					m_ViewportState.ColliderEditEntity = selectedUUID;
					m_ViewportState.ColliderDragStartMouseWorld = mouseWorld;
					m_ViewportState.ColliderDragStartCenter = shape.Center;
					m_ViewportState.ColliderDragStartHalfSize = shape.HalfSize;
					m_ViewportState.ColliderDragStartRadius = shape.Radius;
					m_ViewportState.ColliderDragPlaneZ = transform._Translation.z;
				}
			}

			const ImU32 handleColor = active
				? IM_COL32(255, 176, 65, 255)
				: hovered ? IM_COL32(220, 255, 185, 255) : IM_COL32(115, 235, 110, 255);
			if (offsetHandle)
			{
				const ImVec2 top(screenPosition.x, screenPosition.y - handleRadius);
				const ImVec2 rightPoint(screenPosition.x + handleRadius, screenPosition.y);
				const ImVec2 bottom(screenPosition.x, screenPosition.y + handleRadius);
				const ImVec2 leftPoint(screenPosition.x - handleRadius, screenPosition.y);
				draw->AddQuadFilled(top, rightPoint, bottom, leftPoint, IM_COL32(25, 25, 25, 255));
				draw->AddQuadFilled(ImVec2(top.x, top.y + 1.5f),
					ImVec2(rightPoint.x - 1.5f, rightPoint.y),
					ImVec2(bottom.x, bottom.y - 1.5f),
					ImVec2(leftPoint.x + 1.5f, leftPoint.y), handleColor);
			}
			else
			{
				draw->AddRectFilled(minimum, maximum, IM_COL32(25, 25, 25, 255), 1.0f);
				draw->AddRectFilled(ImVec2(minimum.x + 1.5f, minimum.y + 1.5f),
					ImVec2(maximum.x - 1.5f, maximum.y - 1.5f), handleColor, 1.0f);
			}
			ImGui::PopID();
		};

		if (editMode == SceneHierarchyPanel::ColliderEditMode::Box)
		{
			const glm::vec2 halfSize = shape.HalfSize;
			submitHandle(ColliderEditHandle::BoxLeft, "Left", center - right * halfSize.x,
				ImGuiMouseCursor_ResizeEW, false);
			submitHandle(ColliderEditHandle::BoxRight, "Right", center + right * halfSize.x,
				ImGuiMouseCursor_ResizeEW, false);
			submitHandle(ColliderEditHandle::BoxBottom, "Bottom", center - up * halfSize.y,
				ImGuiMouseCursor_ResizeNS, false);
			submitHandle(ColliderEditHandle::BoxTop, "Top", center + up * halfSize.y,
				ImGuiMouseCursor_ResizeNS, false);
			submitHandle(ColliderEditHandle::BoxBottomLeft, "BottomLeft",
				center - right * halfSize.x - up * halfSize.y, ImGuiMouseCursor_ResizeNESW, false);
			submitHandle(ColliderEditHandle::BoxBottomRight, "BottomRight",
				center + right * halfSize.x - up * halfSize.y, ImGuiMouseCursor_ResizeNWSE, false);
			submitHandle(ColliderEditHandle::BoxTopLeft, "TopLeft",
				center - right * halfSize.x + up * halfSize.y, ImGuiMouseCursor_ResizeNWSE, false);
			submitHandle(ColliderEditHandle::BoxTopRight, "TopRight",
				center + right * halfSize.x + up * halfSize.y, ImGuiMouseCursor_ResizeNESW, false);
		}
		else
		{
			submitHandle(ColliderEditHandle::CircleLeft, "CircleLeft", center - right * shape.Radius,
				ImGuiMouseCursor_ResizeEW, false);
			submitHandle(ColliderEditHandle::CircleRight, "CircleRight", center + right * shape.Radius,
				ImGuiMouseCursor_ResizeEW, false);
			submitHandle(ColliderEditHandle::CircleBottom, "CircleBottom", center - up * shape.Radius,
				ImGuiMouseCursor_ResizeNS, false);
			submitHandle(ColliderEditHandle::CircleTop, "CircleTop", center + up * shape.Radius,
				ImGuiMouseCursor_ResizeNS, false);
		}

		// Submit the offset handle last so it remains reachable for very small
		// colliders whose resize handles overlap the center.
		submitHandle(ColliderEditHandle::Offset, "Offset", center, ImGuiMouseCursor_ResizeAll, true);

		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopClipRect();
		ImGui::SetCursorScreenPos(savedCursor);

		if (m_ViewportState.ActiveColliderHandle == ColliderEditHandle::None)
			return;
		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			if (m_ViewportState.ColliderTransactionActive)
			{
				m_ViewportState.ColliderTransactionActive = false;
				m_Context.CommitTransaction();
			}
			m_ViewportState.ActiveColliderHandle = ColliderEditHandle::None;
			return;
		}

		const ImVec2 mouse = ImGui::GetMousePos();
		glm::vec2 mouseWorld;
		if (!ScreenToWorldOnPlane({ mouse.x, mouse.y }, m_ViewportState.ColliderDragPlaneZ, mouseWorld))
			return;
		const glm::vec2 mouseDelta = mouseWorld - m_ViewportState.ColliderDragStartMouseWorld;

		auto centerToOffset = [&](const glm::vec2& worldCenter, glm::vec2& offset)
		{
			const glm::vec2 relative = worldCenter - glm::vec2(transform._Translation);
			const float transformCosine = std::cos(transform._Rotation.z);
			const float transformSine = std::sin(transform._Rotation.z);
			const glm::vec2 scaledLocal(
				transformCosine * relative.x + transformSine * relative.y,
				-transformSine * relative.x + transformCosine * relative.y);
			if (std::abs(transform._Scale.x) <= 0.000001f ||
				std::abs(transform._Scale.y) <= 0.000001f)
				return false;
			offset = { scaledLocal.x / transform._Scale.x, scaledLocal.y / transform._Scale.y };
			return std::isfinite(offset.x) && std::isfinite(offset.y);
		};

		constexpr float minimumComponentExtent = 0.001f;
		if (editMode == SceneHierarchyPanel::ColliderEditMode::Box &&
			selectedEntity.HasComponent<BoxCollider2D>())
		{
			glm::vec2 newCenter = m_ViewportState.ColliderDragStartCenter;
			glm::vec2 newHalfSize = m_ViewportState.ColliderDragStartHalfSize;
			bool resizeX = false;
			bool resizeY = false;
			float signX = 0.0f;
			float signY = 0.0f;

			switch (m_ViewportState.ActiveColliderHandle)
			{
			case ColliderEditHandle::BoxLeft: resizeX = true; signX = -1.0f; break;
			case ColliderEditHandle::BoxRight: resizeX = true; signX = 1.0f; break;
			case ColliderEditHandle::BoxBottom: resizeY = true; signY = -1.0f; break;
			case ColliderEditHandle::BoxTop: resizeY = true; signY = 1.0f; break;
			case ColliderEditHandle::BoxBottomLeft:
				resizeX = resizeY = true; signX = signY = -1.0f; break;
			case ColliderEditHandle::BoxBottomRight:
				resizeX = resizeY = true; signX = 1.0f; signY = -1.0f; break;
			case ColliderEditHandle::BoxTopLeft:
				resizeX = resizeY = true; signX = -1.0f; signY = 1.0f; break;
			case ColliderEditHandle::BoxTopRight:
				resizeX = resizeY = true; signX = signY = 1.0f; break;
			default: break;
			}

			if (m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Offset)
				newCenter += mouseDelta;
			if (resizeX)
			{
				const glm::vec2 outward = right * signX;
				const float requestedHalfSize = m_ViewportState.ColliderDragStartHalfSize.x +
					glm::dot(mouseDelta, outward) * 0.5f;
				newHalfSize.x = std::max(scaleX * minimumComponentExtent, requestedHalfSize);
				newCenter += outward * (newHalfSize.x - m_ViewportState.ColliderDragStartHalfSize.x);
			}
			if (resizeY)
			{
				const glm::vec2 outward = up * signY;
				const float requestedHalfSize = m_ViewportState.ColliderDragStartHalfSize.y +
					glm::dot(mouseDelta, outward) * 0.5f;
				newHalfSize.y = std::max(scaleY * minimumComponentExtent, requestedHalfSize);
				newCenter += outward * (newHalfSize.y - m_ViewportState.ColliderDragStartHalfSize.y);
			}

			auto& collider = selectedEntity.GetComponent<BoxCollider2D>();
			glm::vec2 newOffset;
			if (centerToOffset(newCenter, newOffset))
			{
				const glm::vec2 newSize(newHalfSize.x / scaleX, newHalfSize.y / scaleY);
				if (glm::length(collider.Offset - newOffset) > 0.000001f ||
					glm::length(collider.Size - newSize) > 0.000001f)
				{
					collider.Offset = newOffset;
					collider.Size = newSize;
					m_Context.UpdateTransaction();
				}
			}
		}
		else if (editMode == SceneHierarchyPanel::ColliderEditMode::Circle &&
			selectedEntity.HasComponent<CircleCollider2D>())
		{
			auto& collider = selectedEntity.GetComponent<CircleCollider2D>();
			if (m_ViewportState.ActiveColliderHandle == ColliderEditHandle::Offset)
			{
				glm::vec2 newOffset;
				if (centerToOffset(m_ViewportState.ColliderDragStartCenter + mouseDelta, newOffset) &&
					glm::length(collider.Offset - newOffset) > 0.000001f)
				{
					collider.Offset = newOffset;
					m_Context.UpdateTransaction();
				}
			}
			else
			{
				glm::vec2 outward(0.0f);
				switch (m_ViewportState.ActiveColliderHandle)
				{
				case ColliderEditHandle::CircleLeft: outward = -right; break;
				case ColliderEditHandle::CircleRight: outward = right; break;
				case ColliderEditHandle::CircleBottom: outward = -up; break;
				case ColliderEditHandle::CircleTop: outward = up; break;
				default: break;
				}
				if (glm::dot(outward, outward) > 0.0f)
				{
					const float worldRadius = std::max(maximumScale * minimumComponentExtent,
						m_ViewportState.ColliderDragStartRadius + glm::dot(mouseDelta, outward));
					const float newRadius = worldRadius / maximumScale;
					if (std::abs(collider.Radius - newRadius) > 0.000001f)
					{
						collider.Radius = newRadius;
						m_Context.UpdateTransaction();
					}
				}
			}
		}
	}


}
