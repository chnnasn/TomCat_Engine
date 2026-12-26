#include "tcpch.h"
#include "TomCat/Scripting/ActionBridge.h"
#include "RuntimeUI.h"
#include "UIMapSystem.h"
#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "TomCat/Scene/SplinePath.h"
#include "UnicodeText.h"
#include "TomCat/Renderer/TextShaper.h"

#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Asset/SpriteAsset.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Renderer/Camera.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scripting/ScriptEngine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <unordered_map>
#include <mutex>
#include <list>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <yaml-cpp/yaml.h>

#include <glm/gtc/matrix_transform.hpp>

namespace TomCat {

	namespace {

		std::atomic_bool s_GameplayInputCaptured = false;
		Scene* s_PointerCaptureScene = nullptr;
		std::optional<UUID> s_PointerCaptureTarget;
		Scene* s_ControlOwnershipScene = nullptr;
		uint32_t s_ControlOwnership = 0;
		Scene* s_FixedCaptureStateScene = nullptr;
		bool s_PendingFixedGameplayInputCapture = false;
		bool s_FixedCapturePrepared = false;

		constexpr uint32_t KeyboardMoveNextOwner = 1u << 0;
		constexpr uint32_t KeyboardMovePreviousOwner = 1u << 1;
		constexpr uint32_t KeyboardSubmitOwner = 1u << 2;
		constexpr uint32_t GamepadMoveNextOwner = 1u << 3;
		constexpr uint32_t GamepadMovePreviousOwner = 1u << 4;
		constexpr uint32_t GamepadSubmitOwner = 1u << 5;

		void ClearPointerCapture()
		{
			s_PointerCaptureScene = nullptr;
			s_PointerCaptureTarget.reset();
		}

		bool IsVisible(Scene& scene, Entity entity,
			RuntimeUIVisibilityMode visibility)
		{
			// Editor mode also honors activation: an unchecked entity is gone
			// from the Scene view, and the hierarchy eye can then only hide
			// still-active entities from editing.
			return visibility == RuntimeUIVisibilityMode::Editor
				? scene.IsVisibleInEditorScene(entity)
				: scene.IsActiveInHierarchy(entity);
		}

		void ClearControlOwnership()
		{
			s_ControlOwnershipScene = nullptr;
			s_ControlOwnership = 0;
		}

		void NormalizeControlOwnership()
		{
			if (s_ControlOwnership == 0)
				s_ControlOwnershipScene = nullptr;
		}

		void ClearFixedCaptureState()
		{
			s_FixedCaptureStateScene = nullptr;
			s_PendingFixedGameplayInputCapture = false;
			s_FixedCapturePrepared = false;
		}

		bool Finite(float value) { return std::isfinite(value); }
		bool Finite(const glm::vec2& value) { return Finite(value.x) && Finite(value.y); }
		bool Finite(const glm::vec4& value)
		{
			return Finite(value.x) && Finite(value.y) && Finite(value.z) && Finite(value.w);
		}

		template<typename Component>
		Component* FindScope(Scene& scene, Entity entity)
		{
			for (Entity current = entity; current; current = scene.GetParent(current))
				if (current.HasComponent<Component>() && current.GetComponent<Component>().Enabled)
					return &current.GetComponent<Component>();
			return nullptr;
		}

		float ResolveCanvasGroupAlpha(Scene& scene, Entity entity)
		{
			float alpha = 1.0f;
			for (Entity current = entity; current; current = scene.GetParent(current))
			{
				if (current.HasComponent<CanvasGroup>())
				{
					const auto& group = current.GetComponent<CanvasGroup>();
					if (group.Enabled && Finite(group.Alpha))
						alpha *= std::clamp(group.Alpha, 0.0f, 1.0f);
				}
			}
			return alpha;
		}

		bool IsCanvasGroupInteractable(Scene& scene, Entity entity)
		{
			for (Entity current = entity; current; current = scene.GetParent(current))
			{
				if (current.HasComponent<CanvasGroup>())
				{
					const auto& group = current.GetComponent<CanvasGroup>();
					if (group.Enabled && !group.Interactable)
						return false;
				}
			}
			return true;
		}

		bool DoesCanvasGroupBlockRaycasts(Scene& scene, Entity entity)
		{
			for (Entity current = entity; current; current = scene.GetParent(current))
			{
				if (current.HasComponent<CanvasGroup>())
				{
					const auto& group = current.GetComponent<CanvasGroup>();
					if (group.Enabled && !group.BlocksRaycasts)
						return false;
				}
			}
			return true;
		}

		bool IsRaycastTarget(Scene& scene, Entity entity)
		{
			if (!DoesCanvasGroupBlockRaycasts(scene, entity))
				return false;
			return (entity.HasComponent<UIImage>() && entity.GetComponent<UIImage>().Enabled
				&& entity.GetComponent<UIImage>().RaycastTarget)
				|| (entity.HasComponent<UIText>() && entity.GetComponent<UIText>().Enabled
					&& entity.GetComponent<UIText>().RaycastTarget)
				|| (entity.HasComponent<UISlider>() && entity.GetComponent<UISlider>().Enabled)
				|| (entity.HasComponent<UIInputField>() && entity.GetComponent<UIInputField>().Enabled)
				|| (entity.HasComponent<UIScrollView>() && entity.GetComponent<UIScrollView>().Enabled)
				|| (entity.HasComponent<UIMapViewComponent>() && entity.GetComponent<UIMapViewComponent>().Enabled);
		}

		float CalculateCanvasScale(const Canvas& canvas, uint32_t width,
			uint32_t height, float dpi)
		{
			if (width == 0 || height == 0 || !Finite(dpi) || dpi <= 0.0f
				|| !Finite(canvas.ScaleFactor) || canvas.ScaleFactor <= 0.0f
				|| !Finite(canvas.ReferenceDPI) || canvas.ReferenceDPI <= 0.0f)
				return 1.0f;
			float screenScale = 1.0f;
			if (canvas.ScaleMode == CanvasScaleMode::ScaleWithScreenSize
				&& Finite(canvas.ReferenceResolution)
				&& canvas.ReferenceResolution.x > 0.0f
				&& canvas.ReferenceResolution.y > 0.0f)
			{
				const float widthScale = static_cast<float>(width)
					/ canvas.ReferenceResolution.x;
				const float heightScale = static_cast<float>(height)
					/ canvas.ReferenceResolution.y;
				const float match = std::clamp(canvas.MatchWidthOrHeight, 0.0f, 1.0f);
				screenScale = std::exp(std::log(std::max(widthScale, 1.0e-6f))
					* (1.0f - match) + std::log(std::max(heightScale, 1.0e-6f)) * match);
			}
			return std::clamp(screenScale * canvas.ScaleFactor
				* (canvas.ScaleWithDPI ? dpi / canvas.ReferenceDPI : 1.0f), 0.01f, 100.0f);
		}

		UIRect ResolveAnchors(const RectTransform& transform,
			const UIRect& parent, float scale)
		{
			const glm::vec2 parentMinimum(parent.X, parent.Y);
			const glm::vec2 parentSize(parent.Width, parent.Height);
			const glm::vec2 anchorMinimum = parentMinimum
				+ transform.AnchorMin * parentSize;
			const glm::vec2 anchorMaximum = parentMinimum
				+ transform.AnchorMax * parentSize;
			const glm::vec2 size = glm::max(glm::vec2(0.0f),
				anchorMaximum - anchorMinimum + transform.SizeDelta * scale);
			// For stretched anchors, AnchoredPosition is measured from the point in
			// the anchor rectangle selected by Pivot. Using the anchor midpoint here
			// shifts every non-centred pivot by part of the parent's size.
			const glm::vec2 anchorReference = anchorMinimum
				+ (anchorMaximum - anchorMinimum) * transform.Pivot;
			const glm::vec2 minimum = anchorReference
				+ transform.AnchoredPosition * scale - transform.Pivot * size;
			return { minimum.x, minimum.y, size.x, size.y };
		}

		bool ClipQuad(const UIRect& original, const UIRect& clip,
			const glm::vec2& uvMin, const glm::vec2& uvMax, UIRect& clipped,
			glm::vec2& clippedUVMin, glm::vec2& clippedUVMax)
		{
			clipped = UIRect::Intersect(original, clip);
			if (original.IsEmpty() || clipped.IsEmpty())
				return false;
			const float x0 = (clipped.X - original.X) / original.Width;
			const float y0 = (clipped.Y - original.Y) / original.Height;
			const float x1 = (clipped.X + clipped.Width - original.X) / original.Width;
			const float y1 = (clipped.Y + clipped.Height - original.Y) / original.Height;
			clippedUVMin = glm::mix(uvMin, uvMax, glm::vec2(x0, y0));
			clippedUVMax = glm::mix(uvMin, uvMax, glm::vec2(x1, y1));
			return true;
		}

		struct UIClipVertex
		{
			glm::vec2 Position{ 0.0f };
			glm::vec2 UV{ 0.0f };
		};

		bool TransformUIPosition(const glm::mat4& transform,
			const glm::vec2& position, glm::vec2& output)
		{
			const glm::vec4 transformed = transform
				* glm::vec4(position, 0.0f, 1.0f);
			if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y)
				|| !std::isfinite(transformed.w)
				|| std::abs(transformed.w) <= 0.000001f)
				return false;
			output = glm::vec2(transformed) / transformed.w;
			return Finite(output);
		}

		bool InvertUITransform(const glm::mat4& transform, glm::mat4& inverse)
		{
			const float determinant = glm::determinant(transform);
			if (!std::isfinite(determinant) || std::abs(determinant) <= 0.000001f)
				return false;
			inverse = glm::inverse(transform);
			for (glm::length_t column = 0; column < 4; ++column)
				for (glm::length_t row = 0; row < 4; ++row)
					if (!std::isfinite(inverse[column][row]))
						return false;
			return true;
		}

		std::vector<UIClipVertex> ClipPolygonToRectangle(
			std::vector<UIClipVertex> polygon, const UIRect& rectangle)
		{
			if (polygon.size() < 3 || rectangle.IsEmpty())
				return {};
			for (int edge = 0; edge < 4 && polygon.size() >= 3; ++edge)
			{
				const bool xAxis = edge < 2;
				const bool lowerEdge = (edge % 2) == 0;
				const float boundary = xAxis
					? (lowerEdge ? rectangle.X : rectangle.X + rectangle.Width)
					: (lowerEdge ? rectangle.Y : rectangle.Y + rectangle.Height);
				auto coordinate = [xAxis](const UIClipVertex& vertex)
				{
					return xAxis ? vertex.Position.x : vertex.Position.y;
				};
				auto inside = [lowerEdge, boundary, &coordinate](
					const UIClipVertex& vertex)
				{
					return lowerEdge ? coordinate(vertex) >= boundary
						: coordinate(vertex) <= boundary;
				};

				std::vector<UIClipVertex> output;
				output.reserve(polygon.size() + 1);
				UIClipVertex previous = polygon.back();
				bool previousInside = inside(previous);
				for (const UIClipVertex& current : polygon)
				{
					const bool currentInside = inside(current);
					if (currentInside != previousInside)
					{
						const float denominator = coordinate(current)
							- coordinate(previous);
						if (std::isfinite(denominator)
							&& std::abs(denominator) > 0.000001f)
						{
							const float amount = std::clamp((boundary
								- coordinate(previous)) / denominator,
								0.0f, 1.0f);
							output.push_back({ glm::mix(previous.Position,
								current.Position, amount),
								glm::mix(previous.UV, current.UV, amount) });
						}
					}
					if (currentInside)
						output.push_back(current);
					previous = current;
					previousInside = currentInside;
				}
				polygon = std::move(output);
			}
			return polygon.size() >= 3 ? polygon : std::vector<UIClipVertex>{};
		}

		std::vector<UIClipVertex> ClipPolygonToClipRegions(
			std::vector<UIClipVertex> polygon,
			const std::vector<RuntimeUIClipRegion>& clipRegions)
		{
			if (polygon.size() < 3)
				return {};

			// v1.3 single-layer non-rectangular mask enforcement: at most 1 Circle/RoundedRect
			// mask per ancestor chain; deeper non-rect combinations conservatively hide output.
			uint32_t nonRectMaskCount = 0;
			for (const RuntimeUIClipRegion& region : clipRegions)
			{
				if (region.Shape == UIMaskShape::Circle || region.Shape == UIMaskShape::RoundedRect)
					++nonRectMaskCount;
			}
			if (nonRectMaskCount > 1)
				return {};

			auto clipPolygonToConvexMask = [](std::vector<UIClipVertex> input, const RuntimeUIClipRegion& region)
				-> std::vector<UIClipVertex>
			{
				input = ClipPolygonToRectangle(std::move(input), region.Rectangle);
				if (input.size() < 3 || region.Shape == UIMaskShape::Rect)
					return input;

				auto clipHalfPlane = [](const std::vector<UIClipVertex>& poly,
					const glm::vec2& planePoint, const glm::vec2& inwardNormal) -> std::vector<UIClipVertex>
				{
					if (poly.empty())
						return {};
					std::vector<UIClipVertex> out;
					out.reserve(poly.size() + 2);
					auto eval = [&](const glm::vec2& p) { return glm::dot(p - planePoint, inwardNormal); };
					UIClipVertex prev = poly.back();
					float prevD = eval(prev.Position);
					bool prevIn = prevD >= -1.0e-5f;
					for (const UIClipVertex& curr : poly)
					{
						const float currD = eval(curr.Position);
						const bool currIn = currD >= -1.0e-5f;
						auto intersect = [&]() -> UIClipVertex
						{
							const float denom = prevD - currD;
							const float t = std::abs(denom) > 1.0e-7f ? std::clamp(prevD / denom, 0.0f, 1.0f) : 0.0f;
							return { glm::mix(prev.Position, curr.Position, t), glm::mix(prev.UV, curr.UV, t) };
						};
						if (currIn)
						{
							if (!prevIn) out.push_back(intersect());
							out.push_back(curr);
						}
						else if (prevIn)
						{
							out.push_back(intersect());
						}
						prev = curr;
						prevD = currD;
						prevIn = currIn;
					}
					return out;
				};

				const UIRect& rect = region.Rectangle;
				const float halfW = rect.Width * 0.5f;
				const float halfH = rect.Height * 0.5f;
				const glm::vec2 center(rect.X + halfW, rect.Y + halfH);

				if (region.Shape == UIMaskShape::Circle)
				{
					constexpr int kSegments = 48;
					constexpr float kTwoPi = 6.283185307179586f;
					for (int i = 0; i < kSegments && input.size() >= 3; ++i)
					{
						const float a0 = (static_cast<float>(i) / kSegments) * kTwoPi;
						const float a1 = (static_cast<float>(i + 1) / kSegments) * kTwoPi;
						const glm::vec2 p0 = center + glm::vec2(std::cos(a0) * halfW, std::sin(a0) * halfH);
						const glm::vec2 p1 = center + glm::vec2(std::cos(a1) * halfW, std::sin(a1) * halfH);
						const glm::vec2 edge = p1 - p0;
						const glm::vec2 inward(-edge.y, edge.x); // CCW inward normal
						input = clipHalfPlane(input, p0, inward);
					}
					return input;
				}

				if (region.Shape == UIMaskShape::RoundedRect)
				{
					const float r = std::clamp(region.CornerRadius, 0.0f, std::min(halfW, halfH));
					if (r <= 1.0e-4f)
						return input;
					constexpr int kCornerSteps = 8;
					constexpr float kHalfPi = 1.5707963267948966f;
					const glm::vec2 cornerCenters[4] = {
						{ rect.X + rect.Width - r, rect.Y + rect.Height - r }, // TR: 0 .. pi/2
						{ rect.X + r,              rect.Y + rect.Height - r }, // TL: pi/2 .. pi
						{ rect.X + r,              rect.Y + r },               // BL: pi .. 3pi/2
						{ rect.X + rect.Width - r, rect.Y + r }                // BR: 3pi/2 .. 2pi
					};
					for (int c = 0; c < 4 && input.size() >= 3; ++c)
					{
						const float baseAngle = static_cast<float>(c) * kHalfPi;
						for (int s = 0; s < kCornerSteps && input.size() >= 3; ++s)
						{
							const float a0 = baseAngle + (static_cast<float>(s) / kCornerSteps) * kHalfPi;
							const float a1 = baseAngle + (static_cast<float>(s + 1) / kCornerSteps) * kHalfPi;
							const glm::vec2 p0 = cornerCenters[c] + glm::vec2(std::cos(a0) * r, std::sin(a0) * r);
							const glm::vec2 p1 = cornerCenters[c] + glm::vec2(std::cos(a1) * r, std::sin(a1) * r);
							const glm::vec2 edge = p1 - p0;
							const glm::vec2 inward(-edge.y, edge.x);
							input = clipHalfPlane(input, p0, inward);
						}
					}
					return input;
				}
				return input;
			};

			for (const RuntimeUIClipRegion& region : clipRegions)
			{
				glm::mat4 inverse(1.0f);
				if (!InvertUITransform(region.Transform, inverse))
					return {};
				for (UIClipVertex& vertex : polygon)
				{
					glm::vec2 local;
					if (!TransformUIPosition(inverse, vertex.Position, local))
						return {};
					vertex.Position = local;
				}
				polygon = clipPolygonToConvexMask(std::move(polygon), region);
				if (polygon.size() < 3)
					return {};
				for (UIClipVertex& vertex : polygon)
				{
					glm::vec2 transformed;
					if (!TransformUIPosition(region.Transform, vertex.Position,
						transformed))
						return {};
					vertex.Position = transformed;
				}
			}
			return polygon;
		}

		std::vector<UIClipVertex> BuildClippedUIPolygon(
			const UIRect& rectangle, const glm::mat4& elementTransform,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			const glm::vec2& uvMin, const glm::vec2& uvMax)
		{
			if (rectangle.IsEmpty() || !Finite(uvMin) || !Finite(uvMax))
				return {};
			const glm::vec2 localPositions[4] = {
				{ rectangle.X, rectangle.Y },
				{ rectangle.X + rectangle.Width, rectangle.Y },
				{ rectangle.X + rectangle.Width, rectangle.Y + rectangle.Height },
				{ rectangle.X, rectangle.Y + rectangle.Height }
			};
			const glm::vec2 textureCoordinates[4] = {
				{ uvMin.x, uvMin.y }, { uvMax.x, uvMin.y },
				{ uvMax.x, uvMax.y }, { uvMin.x, uvMax.y }
			};
			std::vector<UIClipVertex> polygon;
			polygon.reserve(8);
			for (size_t index = 0; index < 4; ++index)
			{
				glm::vec2 transformed;
				if (!TransformUIPosition(elementTransform, localPositions[index],
					transformed))
					return {};
				polygon.push_back({ transformed, textureCoordinates[index] });
			}
			return ClipPolygonToClipRegions(std::move(polygon), clipRegions);
		}

		void DrawUIPolygon(const std::vector<UIClipVertex>& polygon, const Ref<Texture2D>& texture,
			const glm::vec4& color, int entityID)
		{
			for (size_t index = 1; index + 1 < polygon.size(); ++index)
			{
				const std::array<glm::vec3, 4> positions = {{
					{ polygon[0].Position, 0.0f },
					{ polygon[index].Position, 0.0f },
					{ polygon[index + 1].Position, 0.0f },
					{ polygon[0].Position, 0.0f }
				}};
				const std::array<glm::vec2, 4> textureCoordinates = {{
					polygon[0].UV, polygon[index].UV,
					polygon[index + 1].UV, polygon[0].UV
				}};
				Renderer2D::DrawTexturedQuadVertices(positions, texture,
					textureCoordinates, color, entityID);
			}
		}

		void DrawClippedUIQuad(const UIRect& rectangle,
			const glm::mat4& elementTransform,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			const Ref<Texture2D>& texture, const glm::vec2& uvMin,
			const glm::vec2& uvMax, const glm::vec4& color, int entityID)
		{
			const std::vector<UIClipVertex> polygon = BuildClippedUIPolygon(
				rectangle, elementTransform, clipRegions, uvMin, uvMax);
			DrawUIPolygon(polygon, texture, color, entityID);
		}

		void DrawClippedRadial360UIQuad(const UIRect& rectangle,
			const glm::mat4& elementTransform,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			const Ref<Texture2D>& texture, const glm::vec2& uvMin,
			const glm::vec2& uvMax, const glm::vec4& color, float fillAmount,
			int entityID)
		{
			const float fill = std::clamp(fillAmount, 0.0f, 1.0f);
			if (fill <= 0.0f || rectangle.IsEmpty() || !Finite(uvMin) || !Finite(uvMax))
				return;
			if (fill >= 0.9999f)
			{
				DrawClippedUIQuad(rectangle, elementTransform, clipRegions,
					texture, uvMin, uvMax, color, entityID);
				return;
			}
			// Clockwise radial sweep from 12 o'clock (normalized rect coords [0,1]x[0,1], y-up).
			auto samplePoint = [&](const glm::vec2& norm, UIClipVertex& out) -> bool
			{
				const glm::vec2 local(rectangle.X + norm.x * rectangle.Width,
					rectangle.Y + norm.y * rectangle.Height);
				glm::vec2 transformed;
				if (!TransformUIPosition(elementTransform, local, transformed))
					return false;
				out = { transformed, glm::mix(uvMin, uvMax, norm) };
				return true;
			};
			auto clipAndDrawTriangle = [&](const UIClipVertex& a, const UIClipVertex& b, const UIClipVertex& c)
			{
				std::vector<UIClipVertex> poly = ClipPolygonToClipRegions({ a, b, c }, clipRegions);
				for (size_t i = 1; i + 1 < poly.size(); ++i)
				{
					const std::array<glm::vec3, 4> positions = {{
						{ poly[0].Position, 0.0f },
						{ poly[i].Position, 0.0f },
						{ poly[i + 1].Position, 0.0f },
						{ poly[0].Position, 0.0f }
					}};
					const std::array<glm::vec2, 4> uvs = {{
						poly[0].UV, poly[i].UV, poly[i + 1].UV, poly[0].UV
					}};
					Renderer2D::DrawTexturedQuadVertices(positions, texture, uvs, color, entityID);
				}
			};
			// 8 perimeter landmarks at 45-degree increments clockwise from top-center.
			const glm::vec2 ring[9] = {
				{ 0.5f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.5f }, { 1.0f, 0.0f },
				{ 0.5f, 0.0f }, { 0.0f, 0.0f }, { 0.0f, 0.5f }, { 0.0f, 1.0f },
				{ 0.5f, 1.0f }
			};
			const float totalAngle = fill * 6.283185307179586f;
			UIClipVertex center{};
			if (!samplePoint({ 0.5f, 0.5f }, center))
				return;
			constexpr float sectorStep = 0.7853981633974483f; // pi/4
			for (int s = 0; s < 8; ++s)
			{
				const float startAngle = s * sectorStep;
				if (totalAngle <= startAngle + 1e-5f)
					break;
				const float endAngle = std::min(totalAngle, (s + 1) * sectorStep);
				UIClipVertex v0{}, v1{};
				if (!samplePoint(ring[s], v0))
					return;
				glm::vec2 endNorm = ring[s + 1];
				if (endAngle < (s + 1) * sectorStep - 1e-5f)
				{
					const float dx = std::sin(endAngle);
					const float dy = std::cos(endAngle);
					const float scale = 0.5f / std::max(std::abs(dx), std::abs(dy));
					endNorm = { 0.5f + dx * scale, 0.5f + dy * scale };
				}
				if (!samplePoint(endNorm, v1))
					return;
				// Emit CCW winding matching DrawClippedUIQuad.
				clipAndDrawTriangle(center, v1, v0);
			}
		}

		glm::vec4 UnpackRGBA32(uint32_t rgba)
		{
			return {
				static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f,
				static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
				static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f,
				static_cast<float>(rgba & 0xFFu) / 255.0f
			};
		}

		void BuildUIMapViewState(Scene& scene, Entity mapEntity,
			const UIMapViewComponent& mapView, const UIRect& rect,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			UIMapViewConfig& outView,
			std::vector<UIMapTrackedMarker>& outMarkers)
		{
			outView = {};
			outView.WidgetSize = { rect.Width, rect.Height };
			outView.WidgetCenter = { rect.Width * 0.5f, rect.Height * 0.5f };
			outView.PixelsPerMeter = std::max(0.1f, mapView.PixelsPerMeter);
			outView.MaskShape = UIMaskShape::Rect;
			outView.CornerRadius = 0.0f;
			outView.EdgeMargin = 10.0f;

			if (mapEntity.HasComponent<RectTransform>())
			{
				const auto& rt = mapEntity.ReadComponent<RectTransform>();
				if (rt.ClipChildren && rt.MaskShape != UIMaskShape::Rect)
				{
					outView.MaskShape = rt.MaskShape;
					outView.CornerRadius = rt.MaskCornerRadius;
				}
			}
			if (outView.MaskShape == UIMaskShape::Rect)
			{
				for (auto it = clipRegions.rbegin(); it != clipRegions.rend(); ++it)
				{
					if (it->Shape != UIMaskShape::Rect)
					{
						outView.MaskShape = it->Shape;
						outView.CornerRadius = it->CornerRadius;
						break;
					}
				}
			}

			int32_t plane = 0; // 0 = XZ
			if (static_cast<uint64_t>(mapView.AnchorEntity) != 0)
			{
				Entity anchorEnt = scene.FindEntityByUUID(mapView.AnchorEntity);
				if (anchorEnt && anchorEnt.HasComponent<MapAnchorComponent>() && scene.IsActiveInHierarchy(anchorEnt))
				{
					const auto& anchor = anchorEnt.ReadComponent<MapAnchorComponent>();
					if (anchor.Enabled)
					{
						plane = anchor.ProjectionPlane;
						outView.Plane = plane == 1 ? MapProjectionPlane::XY : MapProjectionPlane::XZ;
						const MapAnchorPair a{ anchor.WorldPointA, anchor.MapUVA };
						const MapAnchorPair b{ anchor.WorldPointB, anchor.MapUVB };
						std::string error;
						if (anchor.CalibrationMode == 1)
							outView.Calibration.ConfigureThreePoint(a, b, { anchor.WorldPointC, anchor.MapUVC }, error);
						else
							outView.Calibration.ConfigureTwoPoint(a, b, error);
						if (outView.Calibration.IsValid())
							outView.WorldCenter = outView.Calibration.UVToWorld({ 0.5f, 0.5f });
					}
				}
			}

			auto toPlane = [plane](const glm::vec3& pos) -> glm::vec2
			{
				return plane == 1 ? glm::vec2(pos.x, pos.y) : glm::vec2(pos.x, pos.z);
			};

			bool foundCenter = false;
			if (static_cast<uint64_t>(mapView.FollowTargetEntity) != 0)
			{
				Entity follow = scene.FindEntityByUUID(mapView.FollowTargetEntity);
				if (follow && follow.HasComponent<Transform>())
				{
					const auto& tc = follow.ReadComponent<Transform>();
					outView.WorldCenter = toPlane(tc._Translation);
					outView.RotationRadians = mapView.RotateWithTarget ? (plane == 1 ? tc._Rotation.z : tc._Rotation.y) : 0.0f;
					foundCenter = true;
				}
			}

			outMarkers.clear();
			bool readFromBatch = false;
			if (scene.IsRuntimeRunning())
			{
				RuntimeBatchChannel<MapMarkerSample>::ScopedRead lease(RuntimeBatchService::Get().MapMarkers());
				if (lease.Valid() && !lease.Span().empty())
				{
					readFromBatch = true;
					outMarkers.reserve(lease.Span().size());
					for (const MapMarkerSample& s : lease.Span())
					{
						UIMapTrackedMarker m{};
						UUID id{ 0 };
						float worldY = 0.0f;
						if (!scene.ResolveMapMarker(lease.Lease().PublishGeneration, s.LookupSlot, id, worldY))
						{
							readFromBatch = false;
							outMarkers.clear();
							break;
						}
						Entity live = scene.FindEntityByUUID(id);
						if (!live || !live.HasComponent<MapMarkerComponent>()) continue;
						m.TargetId = static_cast<uint64_t>(id);
						m.WorldPos = { s.LocalX, plane == 1 ? worldY : s.LocalY };
						m.Rotation = plane == 1 && live.ReadComponent<MapMarkerComponent>().FollowEntityHeading
							? live.ReadComponent<Transform>()._Rotation.z : s.Rotation;
						m.IconRadius = std::max(2.0f, s.Size * 0.5f);
						m.IconId = s.IconId;
						m.ColorRGBA = s.ColorRGBA;
						m.ClampToEdgeWhenOutside = (s.Flags & 1u) != 0u;
						m.Visible = true;
						if (!foundCenter && s.IconId == 1u)
						{
							outView.WorldCenter = m.WorldPos;
							outView.RotationRadians = mapView.RotateWithTarget ? m.Rotation : 0.0f;
							foundCenter = true;
						}
						outMarkers.push_back(m);
					}
				}
			}

			if (!readFromBatch)
			{
				auto& reg = scene.GetRegistry();
				for (auto raw : reg.view<ID, Transform, MapMarkerComponent>())
				{
					Entity ent(raw, &scene);
					const auto& mm = reg.get<MapMarkerComponent>(raw);
					if (!mm.Enabled || !scene.IsActiveInHierarchy(ent))
						continue;
					const auto& tc = reg.get<Transform>(raw);
					UIMapTrackedMarker m{};
					m.TargetId = static_cast<uint64_t>(reg.get<ID>(raw).id);
					m.WorldPos = toPlane(tc._Translation);
					m.Rotation = mm.FollowEntityHeading ? (plane == 1 ? tc._Rotation.z : tc._Rotation.y) : 0.0f;
					m.IconRadius = std::max(2.0f, mm.IconSize * 0.5f);
					m.IconId = mm.IconId;
					const auto clampByte = [](float c) -> uint32_t
					{
						return static_cast<uint32_t>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
					};
					m.ColorRGBA = (clampByte(mm.Color.r) << 24) | (clampByte(mm.Color.g) << 16)
						| (clampByte(mm.Color.b) << 8) | clampByte(mm.Color.a);
					m.ClampToEdgeWhenOutside = mm.ClampToEdge;
					m.Visible = true;
					if (!foundCenter && mm.IconId == 1u)
					{
						outView.WorldCenter = m.WorldPos;
						outView.RotationRadians = mapView.RotateWithTarget ? m.Rotation : 0.0f;
						foundCenter = true;
					}
					outMarkers.push_back(m);
				}
			}
		}

		void DrawClippedOrientedUILine(const glm::vec2& aLocal, const glm::vec2& bLocal,
			float thickness, const glm::mat4& elementTransform,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			const glm::vec4& color, int entityID)
		{
			const glm::vec2 d = bLocal - aLocal;
			const float len = glm::length(d);
			if (len <= 1e-4f || thickness <= 0.0f)
				return;
			const glm::vec2 n(-d.y / len, d.x / len);
			const glm::vec2 half = n * (thickness * 0.5f);
			const glm::vec2 pts[4] = { aLocal - half, bLocal - half, bLocal + half, aLocal + half };
			std::vector<UIClipVertex> poly;
			poly.reserve(4);
			for (int i = 0; i < 4; ++i)
			{
				glm::vec2 tr;
				if (!TransformUIPosition(elementTransform, pts[i], tr))
					return;
				poly.push_back({ tr, { 0.0f, 0.0f } });
			}
			poly = ClipPolygonToClipRegions(std::move(poly), clipRegions);
			for (size_t i = 1; i + 1 < poly.size(); ++i)
			{
				const std::array<glm::vec3, 4> positions = {{
					{ poly[0].Position, 0.0f },
					{ poly[i].Position, 0.0f },
					{ poly[i + 1].Position, 0.0f },
					{ poly[0].Position, 0.0f }
				}};
				const std::array<glm::vec2, 4> uvs = {{
					{ 0.0f, 0.0f }, { 1.0f, 0.0f }, { 1.0f, 1.0f }, { 0.0f, 1.0f }
				}};
				Renderer2D::DrawTexturedQuadVertices(positions, {}, uvs, color, entityID);
			}
		}

		void DrawUIMapViewWidget(Scene& scene, Entity entity,
			UIMapViewComponent& mapView, const UIRect& rect,
			const glm::mat4& elementTransform,
			const std::vector<RuntimeUIClipRegion>& clipRegions,
			float groupAlpha, int entityID)
		{
			if (rect.IsEmpty())
				return;

			UIMapViewConfig view{};
			std::vector<UIMapTrackedMarker> tracked;
			BuildUIMapViewState(scene, entity, mapView, rect, clipRegions, view, tracked);

			Ref<Texture2D> mapTex;
			if (static_cast<uint64_t>(mapView.MapTexture) != 0)
				mapTex = AssetManager::Get().LoadTexture(mapView.MapTexture);
			glm::vec4 bg = mapView.BackgroundColor;
			bg.a *= groupAlpha;
			if (mapTex && view.Calibration.IsValid())
			{
				// Inverse-project the four UV corners into the same metric view as
				// markers and hit testing. Clip before sampling to avoid texture wrap.
				DrawClippedUIQuad(rect, elementTransform, clipRegions, {}, {0,0}, {1,1}, bg, entityID);
				std::vector<UIClipVertex> polygon;
				for (glm::vec2 uv : std::array<glm::vec2, 4>{{ {0,0}, {1,0}, {1,1}, {0,1} }})
				{
					auto position = UIMapSystem::WorldToWidgetLocal(view, view.Calibration.UVToWorld(uv));
					polygon.push_back({ position + glm::vec2(rect.X, rect.Y), uv });
				}
				polygon = ClipPolygonToRectangle(std::move(polygon), rect);
				for (auto& vertex : polygon)
					if (!TransformUIPosition(elementTransform, vertex.Position, vertex.Position)) return;
				DrawUIPolygon(ClipPolygonToClipRegions(std::move(polygon), clipRegions),
					mapTex, {1, 1, 1, groupAlpha}, entityID);
			}
			else
				DrawClippedUIQuad(rect, elementTransform, clipRegions, mapTex,
					{ 0.0f, 0.0f }, { 1.0f, 1.0f }, mapTex ? glm::vec4(1.0f, 1.0f, 1.0f, groupAlpha) : bg, entityID);

			if (!mapTex)
			{
				glm::vec4 gridColor = mapView.BorderColor;
				gridColor.a *= 0.25f * groupAlpha;
				const glm::vec2 mid(rect.X + rect.Width * 0.5f, rect.Y + rect.Height * 0.5f);
				DrawClippedOrientedUILine({ rect.X, mid.y }, { rect.X + rect.Width, mid.y },
					1.0f, elementTransform, clipRegions, gridColor, entityID);
				DrawClippedOrientedUILine({ mid.x, rect.Y }, { mid.x, rect.Y + rect.Height },
					1.0f, elementTransform, clipRegions, gridColor, entityID);
			}

			uint32_t routeSegCount = 0;
			if (mapView.ShowSplineRoute)
			{
				std::vector<glm::vec2> splinePts;
				auto drawRoute = [&](std::span<const SplineSamplePoint> samples)
				{
					splinePts.clear();
					splinePts.reserve(samples.size());
					for (const auto& s : samples)
						splinePts.push_back({s.PosX, view.Plane == MapProjectionPlane::XY ? s.PosY : s.PosZ});
					const auto segments = UIMapSystem::ClipWorldPolylineToView(view, splinePts);
					glm::vec4 routeCol = mapView.RouteColor;
					routeCol.a *= groupAlpha;
					for (const auto& seg : segments)
					{
						DrawClippedOrientedUILine(
							{ rect.X + seg.A.x, rect.Y + seg.A.y },
							{ rect.X + seg.B.x, rect.Y + seg.B.y },
							3.0f, elementTransform, clipRegions, routeCol, entityID);
						++routeSegCount;
					}
				};
				RuntimeBatchChannel<SplineSamplePoint>::ScopedRead lease(RuntimeBatchService::Get().SplineSamples());
				const auto& ranges = lease.Lease().Ranges;
				auto& reg = scene.GetRegistry();
				for (auto raw : reg.view<ID, Transform, SplinePathComponent>())
				{
					Entity route(raw, &scene);
					const auto& sp = reg.get<SplinePathComponent>(raw);
					if (!sp.Enabled || !sp.ShowInMinimap || !scene.IsActiveInHierarchy(route) || sp.Points.size() < 2) continue;
					if (scene.IsRuntimeRunning() && sp.PublishToRuntimeBatch && ranges)
					{
						const uint64_t id = static_cast<uint64_t>(route.GetUUID());
						auto it = std::lower_bound(ranges->begin(), ranges->end(), id,
							[](const auto& r, uint64_t key) { return r.ProducerId < key; });
						if (it != ranges->end() && it->ProducerId == id)
						{
							drawRoute(lease.Span().subspan(it->Offset, it->Count));
							continue;
						}
					}
					drawRoute(SplinePath::FromComponent(sp, reg.get<Transform>(raw)).GetSamples());
				}
			}
			mapView.LastRenderedRouteSegments = routeSegCount;

			const auto projected = UIMapSystem::ProjectMarkers(view, tracked);
			uint32_t renderedMarkers = 0;
			for (const auto& m : projected)
			{
				if (m.ClampedToEdge && !mapView.ShowEdgeIndicators)
					continue;
				const float size = (m.IconId == 1u) ? 10.0f : (m.ClampedToEdge ? 9.0f : 8.0f);
				const glm::vec2 center(rect.X + m.WidgetLocalPos.x, rect.Y + m.WidgetLocalPos.y);
				glm::vec4 col = UnpackRGBA32(m.ColorRGBA);
				col.a *= groupAlpha;
				const UIRect iconRect{ center.x - size * 0.5f, center.y - size * 0.5f, size, size };
				DrawClippedUIQuad(iconRect, elementTransform, clipRegions, {},
					{ 0.0f, 0.0f }, { 1.0f, 1.0f }, col, entityID);
				if (m.IconId == 1u || m.ClampedToEdge)
				{
					const float ang = m.Rotation - view.RotationRadians;
					const glm::vec2 tip = center + glm::vec2(std::sin(ang), std::cos(ang)) * (size * 0.95f);
					DrawClippedOrientedUILine(center, tip, 2.5f, elementTransform, clipRegions, col, entityID);
				}
				++renderedMarkers;
			}
			mapView.LastRenderedMarkerCount = renderedMarkers;
		}

		glm::vec4 MultiplyColor(const glm::vec4& first, const glm::vec4& second)
		{
			return first * second;
		}

		void DrawScreenText(const UIText& text, const UIRect& rectangle,
			const std::vector<RuntimeUIClipRegion>& inheritedClipRegions,
			float canvasScale,
			const glm::mat4& elementTransform, int entityID, float horizontalOffset = 0.0f,
			bool parseMarkup = true, float groupAlpha = 1.0f)
		{
			if (!text.Enabled || text.Text.empty() || !Finite(text.FontSize)
				|| text.FontSize <= 0.0f || !Finite(canvasScale)
				|| canvasScale <= 0.0f || !Finite(text.Color))
				return;
			// Rich-text color tags shape and measure against the stripped text
			// so wrapping, alignment and hit boxes ignore the markup itself.
			RichTextMarkup markup;
			if (parseMarkup)
				markup = ParseRichTextColorTags(text.Text, text.Color);
			else
				markup.Visible = text.Text;
			Ref<RuntimeFont> font = FontManager::Get().Load(text.Font, markup.Visible,
				text.FallbackFont, text.EmojiFont);
			if (!font || !font->GetTexture())
				return;
			const TextLayoutResult layout = TextLayoutEngine::Build(font->GetAtlas(),
				markup.Visible, text.FontSize * canvasScale,
				text.Wrap ? rectangle.Width : 0.0f,
				text.Alignment, text.LineSpacing);
			glm::vec2 origin(rectangle.X - horizontalOffset,
				rectangle.Y + std::max(0.0f, rectangle.Height - layout.Height));
			if (parseMarkup && !text.Wrap)
			{
				const float spareWidth = rectangle.Width - layout.Width;
				if (text.Alignment == TextAlignment::Center) origin.x += spareWidth * 0.5f;
				else if (text.Alignment == TextAlignment::Right) origin.x += spareWidth;
			}
			// Align the visible glyph block, including wrapped lines and fallback faces.
			if (parseMarkup && text.VerticalAlignment == TextVerticalAlignment::Middle)
				origin.y = rectangle.Y + (rectangle.Height - layout.Height) * 0.5f;
			else if (parseMarkup && text.VerticalAlignment != TextVerticalAlignment::Top && !layout.Glyphs.empty())
			{
				float bottom = layout.Glyphs.front().Rect.Y;
				float top = bottom;
				for (const auto& glyph : layout.Glyphs)
				{
					bottom = std::min(bottom, glyph.Rect.Y);
					top = std::max(top, glyph.Rect.Y + glyph.Rect.Height);
				}
				origin.y = rectangle.Y - bottom;
				if (text.VerticalAlignment == TextVerticalAlignment::Midline)
					origin.y += (rectangle.Height - (top - bottom)) * 0.5f;
			}
			std::vector<RuntimeUIClipRegion> clipRegions = inheritedClipRegions;
			clipRegions.push_back({ rectangle, elementTransform });
			const bool drawOutline = Finite(text.OutlineWidth) && text.OutlineWidth > 0.0f
				&& Finite(text.OutlineColor) && text.OutlineColor.a > 0.0f;
			if (drawOutline)
			{
				const float offset = text.OutlineWidth * canvasScale;
				std::vector<RuntimeUIClipRegion> outlineClipRegions = inheritedClipRegions;
				const UIRect expandedRect = horizontalOffset > 0.0f
					? rectangle
					: UIRect{ rectangle.X - offset, rectangle.Y - offset,
						rectangle.Width + offset * 2.0f, rectangle.Height + offset * 2.0f };
				outlineClipRegions.push_back({ expandedRect, elementTransform });
				const glm::vec2 offsets[4] = {
					{ -offset, -offset }, { offset, -offset },
					{ -offset,  offset }, { offset,  offset }
				};
				for (const TextGlyphQuad& glyph : layout.Glyphs)
				{
					glm::vec4 fgColor = RichTextColorAt(markup, glyph.SourceBegin, text.Color);
					fgColor.a *= groupAlpha;
					if (fgColor.a <= 0.0001f) continue;
					glm::vec4 outCol = text.OutlineColor;
					outCol.a *= fgColor.a;
					for (const glm::vec2& delta : offsets)
					{
						const UIRect outlineRect{ origin.x + glyph.Rect.X + delta.x,
							origin.y + glyph.Rect.Y + delta.y, glyph.Rect.Width, glyph.Rect.Height };
						DrawClippedUIQuad(outlineRect, elementTransform, outlineClipRegions,
							font->GetTexture(), glyph.UVMin, glyph.UVMax,
							outCol, entityID);
					}
				}
			}
			for (const TextGlyphQuad& glyph : layout.Glyphs)
			{
				const RichTextStyleSpan style = RichTextStyleAt(markup, glyph.SourceBegin, text.Color);
				const float sz = std::clamp(style.SizeScale, 0.25f, 4.0f);
				const float scaledW = glyph.Rect.Width * sz;
				const float scaledH = glyph.Rect.Height * sz;
				const UIRect original{ origin.x + glyph.Rect.X,
					origin.y + glyph.Rect.Y, scaledW, scaledH };
				glm::vec4 glyphColor = style.Color;
				glyphColor.a *= groupAlpha;
				DrawClippedUIQuad(original, elementTransform, clipRegions,
					font->GetTexture(), glyph.UVMin, glyph.UVMax,
					glyphColor, entityID);
				if (style.Bold)
				{
					const UIRect boldQuad{ original.X + std::max(0.75f, 0.04f * text.FontSize * canvasScale),
						original.Y, original.Width, original.Height };
					DrawClippedUIQuad(boldQuad, elementTransform, clipRegions,
						font->GetTexture(), glyph.UVMin, glyph.UVMax,
						glyphColor, entityID);
				}
			}
		}

		void RenderUILayout(Scene& scene, const RuntimeUILayoutSnapshot& layout,
			RuntimeUIVisibilityMode visibility, const glm::mat4& viewProjection)
		{
			// Script-only and otherwise UI-free scenes must not touch the graphics
			// backend. This also keeps server/headless updates valid before a
			// Renderer2D context exists.
			if (layout.RenderOrder.empty())
				return;

			Camera renderCamera(viewProjection);
			RenderCommand::SetDepthTest(false);
			Renderer2D::BeginScene(renderCamera, glm::mat4(1.0f));
			for (UUID id : layout.RenderOrder)
			{
				Entity entity = scene.FindEntityByUUID(id);
				if (!entity || !IsVisible(scene, entity, visibility))
					continue;
				const auto rectangle = layout.Rectangles.find(id);
				const auto clip = layout.Clips.find(id);
				const auto elementTransform = layout.Transforms.find(id);
				const auto clipRegions = layout.ClipRegions.find(id);
				if (rectangle == layout.Rectangles.end()
					|| clip == layout.Clips.end()
					|| elementTransform == layout.Transforms.end()
					|| clipRegions == layout.ClipRegions.end())
					continue;
				const float groupAlpha = ResolveCanvasGroupAlpha(scene, entity);
				if (groupAlpha <= 0.0001f)
					continue;

				if (entity.HasComponent<UIImage>())
				{
					auto& image = entity.GetComponent<UIImage>();
					if (image.Enabled && Finite(image.Color))
					{
						Ref<Texture2D> texture;
						glm::vec2 sourceUVMin(0.0f), sourceUVMax(1.0f);
						float sourceWidth = rectangle->second.Width;
						float sourceHeight = rectangle->second.Height;
						glm::vec4 sliceBorder = image.SliceBorder;
						float sourceAspect = rectangle->second.Width
							/ std::max(rectangle->second.Height, 1.0e-6f);
						if (static_cast<uint64_t>(image.Image) != 0)
						{
							AssetManager& assets = AssetManager::Get();
							texture = assets.LoadTexture(image.Image);
							if (texture && texture->GetHeight() > 0)
							{
								sourceWidth = static_cast<float>(texture->GetWidth());
								sourceHeight = static_cast<float>(texture->GetHeight());
								sourceAspect = sourceWidth / sourceHeight;
							}
							ResolvedSpriteAsset resolved;
							SpriteRenderGeometry spriteGeometry;
							if (texture && assets.ResolveSpriteAsset(image.Image, resolved)
								&& resolved.IsSubAsset
								&& BuildSpriteRenderGeometry(resolved.Data,
									texture->GetWidth(), texture->GetHeight(), spriteGeometry))
							{
								sourceUVMin = { spriteGeometry.UMin, spriteGeometry.VMin };
								sourceUVMax = { spriteGeometry.UMax, spriteGeometry.VMax };
								sourceWidth = static_cast<float>(resolved.Data.Width);
								sourceHeight = static_cast<float>(resolved.Data.Height);
								sourceAspect = spriteGeometry.Width
									/ std::max(spriteGeometry.Height, 1.0e-6f);
								if (resolved.Data.BorderLeft > 0.0f || resolved.Data.BorderBottom > 0.0f
									|| resolved.Data.BorderRight > 0.0f || resolved.Data.BorderTop > 0.0f)
								{
									sliceBorder = { resolved.Data.BorderLeft, resolved.Data.BorderBottom,
										resolved.Data.BorderRight, resolved.Data.BorderTop };
								}
							}
						}

						UIImageGeometry geometry;
						if (RuntimeUISystem::BuildImageGeometry(rectangle->second,
							rectangle->second, sourceAspect, sourceUVMin, sourceUVMax,
							image.PreserveAspect, geometry))
						{
							glm::vec4 color = image.Color;
							if (const auto* theme = FindScope<UITheme>(scene, entity))
								color *= theme->ImageColor;
							if (entity.HasComponent<UIButton>()
								&& entity.GetComponent<UIButton>().Enabled)
							{
								const auto& button = entity.GetComponent<UIButton>();
								const bool buttonInteractable = button.Interactable && IsCanvasGroupInteractable(scene, entity);
								glm::vec4 state = !buttonInteractable
									? button.DisabledColor
									: button.RuntimePressed ? button.PressedColor
									: button.RuntimeHovered ? button.HoverColor
									: button.RuntimeFocused ? button.SelectedColor
									: button.NormalColor;
								const float multiplier = std::isfinite(
									button.ColorMultiplier)
									? std::clamp(button.ColorMultiplier, 0.0f, 5.0f)
									: 1.0f;
								color = MultiplyColor(color, state * multiplier);
							}
							color.a *= groupAlpha;
							if (static_cast<uint64_t>(image.Image) == 0 || texture)
							{
								const float fill = Finite(image.FillAmount)
									? std::clamp(image.FillAmount, 0.0f, 1.0f) : 1.0f;
								if (image.FillMethod == UIImageFillMethod::Horizontal)
								{
									if (fill > 0.0f)
									{
										UIRect filled = geometry.Rect;
										filled.Width *= fill;
										glm::vec2 uvMax = geometry.UVMax;
										uvMax.x = glm::mix(geometry.UVMin.x, geometry.UVMax.x, fill);
										DrawClippedUIQuad(filled, elementTransform->second,
											clipRegions->second, texture, geometry.UVMin, uvMax, color,
											static_cast<int>(static_cast<entt::entity>(entity)));
									}
								}
								else if (image.FillMethod == UIImageFillMethod::Vertical)
								{
									if (fill > 0.0f)
									{
										UIRect filled = geometry.Rect;
										filled.Height *= fill;
										glm::vec2 uvMax = geometry.UVMax;
										uvMax.y = glm::mix(geometry.UVMin.y, geometry.UVMax.y, fill);
										DrawClippedUIQuad(filled, elementTransform->second,
											clipRegions->second, texture, geometry.UVMin, uvMax, color,
											static_cast<int>(static_cast<entt::entity>(entity)));
									}
								}
								else if (image.FillMethod == UIImageFillMethod::Radial360)
								{
									DrawClippedRadial360UIQuad(geometry.Rect, elementTransform->second,
										clipRegions->second, texture, geometry.UVMin, geometry.UVMax,
										color, fill, static_cast<int>(static_cast<entt::entity>(entity)));
								}
								else if (image.ImageType == UIImageType::Sliced
									&& image.FillMethod == UIImageFillMethod::None)
								{
									const auto slices = RuntimeUISystem::BuildSlicedImageGeometry(
										geometry.Rect, sourceWidth, sourceHeight,
										geometry.UVMin, geometry.UVMax, sliceBorder, image.FillCenter);
									for (const auto& patch : slices)
									{
										DrawClippedUIQuad(patch.Rect,
											elementTransform->second, clipRegions->second,
											texture, patch.UVMin, patch.UVMax, color,
											static_cast<int>(static_cast<entt::entity>(entity)));
									}
								}
								else
								{
									DrawClippedUIQuad(geometry.Rect,
										elementTransform->second, clipRegions->second,
										texture, geometry.UVMin, geometry.UVMax, color,
										static_cast<int>(static_cast<entt::entity>(entity)));
								}
							}
						}
					}
				}

				if (entity.HasComponent<UISlider>() && entity.GetComponent<UISlider>().Enabled)
				{
					const auto& slider = entity.GetComponent<UISlider>();
					UIRect fill = rectangle->second;
					const float amount = slider.Maximum > slider.Minimum
						? std::clamp((slider.Value - slider.Minimum) / (slider.Maximum - slider.Minimum), 0.0f, 1.0f) : 0.0f;
					if (slider.Vertical) fill.Height *= amount; else fill.Width *= amount;
					glm::vec4 accent = slider.FillColor;
					if (const auto* theme = FindScope<UITheme>(scene, entity)) accent = theme->AccentColor;
					if (!slider.Interactable || !IsCanvasGroupInteractable(scene, entity)) accent.a *= 0.5f;
					glm::vec4 trackColor = slider.TrackColor;
					trackColor.a *= groupAlpha;
					accent.a *= groupAlpha;
					DrawClippedUIQuad(rectangle->second, elementTransform->second, clipRegions->second,
						{}, { 0.0f, 0.0f }, { 1.0f, 1.0f }, trackColor, static_cast<int>(static_cast<entt::entity>(entity)));
					DrawClippedUIQuad(fill, elementTransform->second, clipRegions->second,
						{}, { 0.0f, 0.0f }, { 1.0f, 1.0f }, accent, static_cast<int>(static_cast<entt::entity>(entity)));
				}
				if (entity.HasComponent<UIMapViewComponent>() && entity.GetComponent<UIMapViewComponent>().Enabled)
				{
					DrawUIMapViewWidget(scene, entity, entity.GetComponent<UIMapViewComponent>(),
						rectangle->second, elementTransform->second, clipRegions->second,
						groupAlpha, static_cast<int>(static_cast<entt::entity>(entity)));
				}
				if (entity.HasComponent<UIText>() || entity.HasComponent<UIInputField>())
				{
					UIText text = entity.HasComponent<UIText>() ? entity.GetComponent<UIText>() : UIText{};
					float horizontalOffset = 0.0f;
					std::optional<UIRect> caretRectangle;
					std::vector<RuntimeUIClipRegion> inputClipRegions = clipRegions->second;
					inputClipRegions.push_back({ rectangle->second, elementTransform->second });
					text.Text = RuntimeUISystem::ResolveText(scene, entity);
					if (const auto* theme = FindScope<UITheme>(scene, entity))
					{
						text.Color *= theme->TextColor;
						text.FontSize *= theme->FontScale;
						if (static_cast<uint64_t>(theme->Font) != 0) text.Font = theme->Font;
					}
					if (entity.HasComponent<UIInputField>())
					{
						const auto& field = entity.GetComponent<UIInputField>();
						text.Enabled = text.Enabled && field.Enabled;
						text.Wrap = false;
						text.Text = field.Password ? std::string(UnicodeText::GraphemeBoundaries(field.Text).size() - 1, '*') : field.Text;
						if (field.RuntimeFocused && text.Enabled)
						{
							size_t caret = std::min<size_t>(field.RuntimeCaret, field.Text.size());
							size_t anchor = std::min<size_t>(field.RuntimeSelectionAnchor, field.Text.size());
							auto repairBoundary = [&field](size_t value)
							{
								while (value > 0 && value < field.Text.size()
									&& (static_cast<unsigned char>(field.Text[value]) & 0xc0) == 0x80) --value;
								return value;
							};
							caret = repairBoundary(caret);
							anchor = repairBoundary(anchor);
							if (field.Password)
							{
								caret = UnicodeText::GraphemeBoundaries(std::string_view(field.Text).substr(0, caret)).size() - 1;
								anchor = UnicodeText::GraphemeBoundaries(std::string_view(field.Text).substr(0, anchor)).size() - 1;
							}
							if (!field.RuntimePreedit.empty()) {
                                std::string preedit = field.Password ? std::string(UnicodeText::GraphemeBoundaries(field.RuntimePreedit).size() - 1, '*') : field.RuntimePreedit;
                                text.Text.insert(caret, preedit);
                                caret += field.Password ? UnicodeText::GraphemeBoundaries(std::string_view(field.RuntimePreedit).substr(0, field.RuntimePreeditCaret)).size() - 1 : field.RuntimePreeditCaret;
                                anchor = caret;
                            }
                            if (const auto font = FontManager::Get().Load(text.Font, text.Text, text.FallbackFont, text.EmojiFont))
							{
								const float scale = layout.Scales.at(id);
								const TextLayoutResult caretLayout = TextLayoutEngine::Build(font->GetAtlas(), text.Text, text.FontSize * scale, 0, TextAlignment::Left, text.LineSpacing);
                                const float caretX = caretLayout.Carets.contains(caret) ? caretLayout.Carets.at(caret).x : caretLayout.Width;
                                const float anchorX = caretLayout.Carets.contains(anchor) ? caretLayout.Carets.at(anchor).x : caretLayout.Width;
								horizontalOffset = std::max(0.0f, caretX - rectangle->second.Width + 8.0f * scale);
								const float bottom = rectangle->second.Y + std::max(0.0f, rectangle->second.Height - caretLayout.Height);
								if (caret != anchor)
								{
									glm::vec4 selectionColor{ 0.3f, 0.6f, 1.0f, 1.0f };
									if (const auto* theme = FindScope<UITheme>(scene, entity)) selectionColor = theme->AccentColor;
									selectionColor.a *= 0.45f * groupAlpha;
									const UIRect selection{ rectangle->second.X + std::min(caretX, anchorX) - horizontalOffset,
										bottom, std::abs(caretX - anchorX), caretLayout.Height };
									DrawClippedUIQuad(selection, elementTransform->second, inputClipRegions,
										{}, { 0.0f, 0.0f }, { 1.0f, 1.0f }, selectionColor, static_cast<int>(static_cast<entt::entity>(entity)));
								}
								caretRectangle = UIRect{ rectangle->second.X + caretX - horizontalOffset,
									bottom, std::max(1.0f, scale), caretLayout.Height };
                                if (!field.RuntimePreedit.empty()) {
                                    const size_t start = field.Password ? UnicodeText::GraphemeBoundaries(std::string_view(field.Text).substr(0,field.RuntimeCaret)).size()-1 : field.RuntimeCaret;
                                    const size_t end = start + (field.Password ? UnicodeText::GraphemeBoundaries(field.RuntimePreedit).size()-1 : field.RuntimePreedit.size());
                                    const float x0 = caretLayout.Carets.contains(start) ? caretLayout.Carets.at(start).x : caretX;
                                    const float x1 = caretLayout.Carets.contains(end) ? caretLayout.Carets.at(end).x : caretX;
                                    glm::vec4 preeditColor = text.Color;
                                    preeditColor.a *= groupAlpha;
                                    DrawClippedUIQuad({rectangle->second.X+std::min(x0,x1)-horizontalOffset,bottom,std::max(1.f,std::abs(x1-x0)),std::max(1.f,scale)},elementTransform->second,inputClipRegions,{}, {0,0},{1,1},preeditColor,static_cast<int>(static_cast<entt::entity>(entity)));
                                }
							}
						}
						else if (field.Text.empty()) { text.Text = field.Placeholder; text.Color.a *= 0.5f; }
					}
					// Input fields render and measure their own raw text so the
					// caret byte offsets stay in sync; markup is display-only.
					DrawScreenText(text, rectangle->second,
						clipRegions->second, layout.Scales.at(id),
						elementTransform->second,
						static_cast<int>(static_cast<entt::entity>(entity)), horizontalOffset,
						!entity.HasComponent<UIInputField>(), groupAlpha);
					if (caretRectangle)
					{
						glm::vec4 caretColor = text.Color;
						caretColor.a *= groupAlpha;
						DrawClippedUIQuad(*caretRectangle, elementTransform->second, inputClipRegions,
							{}, { 0.0f, 0.0f }, { 1.0f, 1.0f }, caretColor, static_cast<int>(static_cast<entt::entity>(entity)));
					}
				}
			}
			Renderer2D::EndScene();
			RenderCommand::SetDepthTest(true);
		}

		struct LayoutBuilder
		{
			Scene& SceneValue;
			entt::registry& Registry;
			RuntimeUILayoutSnapshot& Snapshot;
			RuntimeUIVisibilityMode Visibility;
			bool WriteRuntimeRectangles = true;
			std::set<uint64_t> Visited;

			void LayoutChildren(Entity parent, const UIRect& parentRect,
				const UIRect& inheritedClip, float scale,
				const glm::mat4& parentTransform,
				const std::vector<RuntimeUIClipRegion>& inheritedClipRegions)
			{
				UIRect contentRect = parentRect;
                UIScrollView* virtualList = parent.HasComponent<UIScrollView>() ? &parent.GetComponent<UIScrollView>() : nullptr;
                const bool virtualized = virtualList && virtualList->Enabled && virtualList->Virtualized
                    && Finite(virtualList->VirtualItemHeight) && virtualList->VirtualItemHeight >= 1.0f;
                if (virtualized) {
                    const float row = virtualList->VirtualItemHeight;
                    virtualList->ContentSize.y = std::max(parentRect.Height / scale, row * virtualList->VirtualItemCount);
                    const double offset = std::clamp<double>(virtualList->Offset.y, 0.0, std::max(0.0f, virtualList->ContentSize.y - parentRect.Height / scale));
                    virtualList->Offset.y = static_cast<float>(offset);
                    const uint32_t top = static_cast<uint32_t>(std::min<double>(virtualList->VirtualItemCount, std::floor(offset / row)));
                    virtualList->RuntimeFirstVisibleIndex = top - std::min(top, std::min(virtualList->VirtualOverscan, 1024u));
                    virtualList->RuntimeVisibleCount = static_cast<uint32_t>(std::min<double>(
                        virtualList->VirtualItemCount - virtualList->RuntimeFirstVisibleIndex,
                        std::ceil(parentRect.Height / scale / row) + 1 + 2.0 * std::min(virtualList->VirtualOverscan, 1024u)));
                }
                if (virtualList && !virtualized) { virtualList->RuntimeFirstVisibleIndex = 0; virtualList->RuntimeVisibleCount = 0; }
                uint32_t virtualSlot = 0;
				if (parent.HasComponent<UIScrollView>() && parent.GetComponent<UIScrollView>().Enabled)
				{
					auto& scroll = parent.GetComponent<UIScrollView>();
					const glm::vec2 content = glm::max(glm::vec2(parentRect.Width, parentRect.Height), scroll.ContentSize * scale);
					const glm::vec2 maximum = glm::max(glm::vec2(0.0f), content / scale - glm::vec2(parentRect.Width, parentRect.Height) / scale);
					const glm::vec2 offset = glm::clamp(scroll.Offset, glm::vec2(0.0f), maximum);
					contentRect = { parentRect.X - (scroll.Horizontal ? offset.x * scale : 0.0f),
						parentRect.Y + parentRect.Height - content.y + (scroll.Vertical ? offset.y * scale : 0.0f), content.x, content.y };
				}
				UILayoutGroup* group = parent.HasComponent<UILayoutGroup>()
					? &parent.GetComponent<UILayoutGroup>() : nullptr;
				const glm::vec4 safePadding = (group && Finite(group->Padding))
					? glm::max(glm::vec4(0.0f), group->Padding) : glm::vec4(0.0f);
				const float safeSpacing = (group && Finite(group->Spacing))
					? std::max(0.0f, group->Spacing) : 0.0f;
				float horizontalCursor = contentRect.X + safePadding.x * scale;
				float verticalCursor = contentRect.Y + contentRect.Height - safePadding.w * scale;
				int32_t gridIndex = 0;
				float gridRowHeight = 0.0f;
				std::vector<float> gridColumnWidths;
				std::vector<float> flexAllocatedSizes;
				bool useFlexibleSizing = false;
				if (group && group->Enabled && (group->Direction == UILayoutDirection::Horizontal || group->Direction == UILayoutDirection::Vertical))
				{
					const bool horiz = group->Direction == UILayoutDirection::Horizontal;
					float sumMin = 0.0f;
					float sumPref = 0.0f;
					float sumFlex = 0.0f;
					size_t countActive = 0;
					struct ChildMeasure { float Min = 0.0f; float Pref = 0.0f; float Flex = 0.0f; };
					std::vector<ChildMeasure> measures;
					uint32_t preSlot = 0;
					for (UUID childID : SceneValue.GetChildrenUUIDs(parent))
					{
						const uint32_t slot = preSlot++;
						if (virtualized && slot >= virtualList->RuntimeVisibleCount) continue;
						Entity child = SceneValue.FindEntityByUUID(childID);
						if (!child || !child.HasComponent<RectTransform>() || child.HasComponent<Canvas>()
							|| !IsVisible(SceneValue, child, Visibility))
							continue;
						const auto& rt = child.GetComponent<RectTransform>();
						if (rt.IgnoreLayout) continue;
						const bool hasHints = (rt.MinSize.x > 0.0f || rt.MinSize.y > 0.0f
							|| rt.PreferredSize.x >= 0.0f || rt.PreferredSize.y >= 0.0f
							|| rt.FlexibleSize.x > 0.0f || rt.FlexibleSize.y > 0.0f);
						if (hasHints) useFlexibleSizing = true;
						const UIRect base = ResolveAnchors(rt, contentRect, scale);
						float minV = std::max(0.0f, (horiz ? rt.MinSize.x : rt.MinSize.y) * scale);
						float prefRaw = horiz ? rt.PreferredSize.x : rt.PreferredSize.y;
						float prefV = prefRaw >= 0.0f ? std::max(minV, prefRaw * scale)
							: std::max(minV, horiz ? base.Width : base.Height);
						float flexV = std::max(0.0f, horiz ? rt.FlexibleSize.x : rt.FlexibleSize.y);
						measures.push_back({ minV, prefV, flexV });
						sumMin += minV;
						sumPref += prefV;
						sumFlex += flexV;
						++countActive;
					}
					if (useFlexibleSizing && countActive > 0)
					{
						const float totalPad = horiz ? (safePadding.x + safePadding.z) * scale : (safePadding.y + safePadding.w) * scale;
						const float totalSpacing = countActive > 1 ? static_cast<float>(countActive - 1) * safeSpacing * scale : 0.0f;
						const float avail = std::max(0.0f, (horiz ? contentRect.Width : contentRect.Height) - totalPad - totalSpacing);
						flexAllocatedSizes.resize(measures.size(), 0.0f);
						if (avail <= sumMin)
						{
							for (size_t i = 0; i < measures.size(); ++i)
								flexAllocatedSizes[i] = measures[i].Min;
						}
						else if (avail <= sumPref)
						{
							const float extra = avail - sumMin;
							const float denom = std::max(1e-5f, sumPref - sumMin);
							for (size_t i = 0; i < measures.size(); ++i)
								flexAllocatedSizes[i] = measures[i].Min + extra * ((measures[i].Pref - measures[i].Min) / denom);
						}
						else
						{
							const float surplus = avail - sumPref;
							for (size_t i = 0; i < measures.size(); ++i)
								flexAllocatedSizes[i] = measures[i].Pref + (sumFlex > 1e-5f ? surplus * (measures[i].Flex / sumFlex) : 0.0f);
						}
					}
				}
				size_t flexCursor = 0;
				if (group && group->Enabled && group->Direction == UILayoutDirection::Grid && !group->ControlChildSize)
				{
					const int32_t cols = std::max(1, group->GridColumns);
					gridColumnWidths.assign(static_cast<size_t>(cols), 0.0f);
					int32_t preIdx = 0;
					uint32_t preSlot = 0;
					for (UUID childID : SceneValue.GetChildrenUUIDs(parent))
					{
						const uint32_t slot = preSlot++;
						if (virtualized && slot >= virtualList->RuntimeVisibleCount) continue;
						Entity child = SceneValue.FindEntityByUUID(childID);
						if (!child || !child.HasComponent<RectTransform>()
							|| child.HasComponent<Canvas>()
							|| !IsVisible(SceneValue, child, Visibility)
							|| Visited.count(static_cast<uint64_t>(childID)) != 0)
							continue;
						const UIRect measured = ResolveAnchors(child.GetComponent<RectTransform>(), contentRect, scale);
						const size_t colIdx = static_cast<size_t>(preIdx % cols);
						gridColumnWidths[colIdx] = std::max(gridColumnWidths[colIdx], std::max(0.0f, measured.Width));
						++preIdx;
					}
				}
				for (UUID childID : SceneValue.GetChildrenUUIDs(parent))
				{
                    const uint32_t slot = virtualSlot++;
                    if (virtualized && slot >= virtualList->RuntimeVisibleCount) continue;
					Entity child = SceneValue.FindEntityByUUID(childID);
					if (!child || !child.HasComponent<RectTransform>()
						|| child.HasComponent<Canvas>()
						|| !IsVisible(SceneValue, child, Visibility))
						continue;
					if (!Visited.emplace(static_cast<uint64_t>(childID)).second)
					{
						Snapshot.LayoutDiagnostics.push_back("Cyclic UI hierarchy detected at entity " + std::to_string(static_cast<uint64_t>(childID)));
						continue;
					}
					auto& rectTransform = child.GetComponent<RectTransform>();
					UIRect rectangle = ResolveAnchors(rectTransform, contentRect, scale);
					if (group && group->Enabled && !rectTransform.IgnoreLayout)
					{
						glm::vec2 controlled(rectangle.Width, rectangle.Height);
						if (group->ControlChildSize && Finite(group->ChildSize))
							controlled = glm::max(glm::vec2(0.0f), group->ChildSize * scale);
						if (useFlexibleSizing && flexCursor < flexAllocatedSizes.size())
						{
							const float alloc = flexAllocatedSizes[flexCursor++];
							if (group->Direction == UILayoutDirection::Horizontal) controlled.x = alloc;
							else controlled.y = alloc;
						}
						if (group->Direction == UILayoutDirection::Horizontal)
						{
							rectangle = { horizontalCursor,
								contentRect.Y + safePadding.y * scale,
								controlled.x, controlled.y };
							horizontalCursor += controlled.x + safeSpacing * scale;
						}
						else if (group->Direction == UILayoutDirection::Grid)
						{
							const int32_t cols = std::max(1, group->GridColumns);
							const int32_t col = gridIndex % cols;
							if (col == 0 && gridIndex > 0)
							{
								horizontalCursor = contentRect.X + safePadding.x * scale;
								verticalCursor -= gridRowHeight + safeSpacing * scale;
								gridRowHeight = 0.0f;
							}
							rectangle = { horizontalCursor, verticalCursor - controlled.y,
								controlled.x, controlled.y };
							const float colAdvance = (!gridColumnWidths.empty() && static_cast<size_t>(col) < gridColumnWidths.size())
								? std::max(controlled.x, gridColumnWidths[static_cast<size_t>(col)])
								: controlled.x;
							horizontalCursor += colAdvance + safeSpacing * scale;
							gridRowHeight = std::max(gridRowHeight, controlled.y);
							++gridIndex;
						}
						else
						{
							verticalCursor -= controlled.y;
							rectangle = { contentRect.X + safePadding.x * scale,
								verticalCursor, controlled.x, controlled.y };
							verticalCursor -= safeSpacing * scale;
						}
					}
                    if (virtualized) {
                        const float height = virtualList->VirtualItemHeight * scale;
                        const double index = static_cast<double>(virtualList->RuntimeFirstVisibleIndex) + slot;
                        rectangle = { parentRect.X, parentRect.Y + parentRect.Height - static_cast<float>((index + 1) * height - virtualList->Offset.y * scale), parentRect.Width, height };
                    }
					const UIRect clip = UIRect::Intersect(rectangle, inheritedClip);
					if (WriteRuntimeRectangles)
					{
						rectTransform.RuntimeRect = rectangle.ToVector();
						rectTransform.RuntimeClipRect = clip.ToVector();
						rectTransform.RuntimeScale = scale;
					}
					Snapshot.Rectangles[childID] = rectangle;
					Snapshot.Clips[childID] = clip;
					Snapshot.Scales[childID] = scale;
					glm::mat4 localTransform(1.0f);
					if (child.HasComponent<Transform>())
					{
						const Transform& authored = child.GetComponent<Transform>();
						const float rotation = std::isfinite(authored._LocalRotation.z)
							? authored._LocalRotation.z : 0.0f;
						const float scaleX = std::isfinite(authored._LocalScale.x)
							? authored._LocalScale.x : 1.0f;
						const float scaleY = std::isfinite(authored._LocalScale.y)
							? authored._LocalScale.y : 1.0f;
						const glm::vec2 pivot{
							rectangle.X + rectangle.Width * rectTransform.Pivot.x,
							rectangle.Y + rectangle.Height * rectTransform.Pivot.y };
						localTransform = glm::translate(glm::mat4(1.0f),
							glm::vec3(pivot, 0.0f))
							* glm::rotate(glm::mat4(1.0f), rotation,
								glm::vec3(0.0f, 0.0f, 1.0f))
							* glm::scale(glm::mat4(1.0f),
								glm::vec3(scaleX, scaleY, 1.0f))
							* glm::translate(glm::mat4(1.0f),
								glm::vec3(-pivot, 0.0f));
					}
					const glm::mat4 accumulatedTransform = parentTransform
						* localTransform;
					Snapshot.Transforms[childID] = accumulatedTransform;
					Snapshot.ClipRegions[childID] = inheritedClipRegions;
					Snapshot.RenderOrder.push_back(childID);
					const bool clipsChildren = rectTransform.ClipChildren
						|| (child.HasComponent<UIScrollView>() && child.GetComponent<UIScrollView>().Enabled);
					const UIRect childClip = clipsChildren
						? clip : inheritedClip;
					std::vector<RuntimeUIClipRegion> childClipRegions =
						inheritedClipRegions;
					if (clipsChildren)
						childClipRegions.push_back({ rectangle,
							accumulatedTransform, rectTransform.MaskShape,
							rectTransform.MaskCornerRadius * scale });
					LayoutChildren(child, rectangle, childClip, scale,
						accumulatedTransform, childClipRegions);
				}
			}
		};

		bool ContainsTransformedPoint(const RuntimeUILayoutSnapshot& layout,
			UUID id, const glm::vec2& point)
		{
			const auto rectangle = layout.Rectangles.find(id);
			const auto transform = layout.Transforms.find(id);
			const auto clipRegions = layout.ClipRegions.find(id);
			if (rectangle == layout.Rectangles.end()
				|| transform == layout.Transforms.end()
				|| clipRegions == layout.ClipRegions.end())
				return false;
			glm::mat4 inverse(1.0f);
			if (!InvertUITransform(transform->second, inverse))
				return false;
			glm::vec2 local;
			if (!TransformUIPosition(inverse, point, local)
				|| !rectangle->second.Contains(local))
				return false;
			uint32_t nonRectMaskCount = 0;
			for (const RuntimeUIClipRegion& region : clipRegions->second)
			{
				if (region.Shape == UIMaskShape::Circle || region.Shape == UIMaskShape::RoundedRect)
				{
					++nonRectMaskCount;
					if (nonRectMaskCount > 1)
						return false;
				}
				if (!InvertUITransform(region.Transform, inverse)
					|| !TransformUIPosition(inverse, point, local)
					|| !region.ContainsLocalPoint(local))
					return false;
			}
			return true;
		}


		bool CanFocus(Scene& scene, Entity entity)
		{
			if (!IsCanvasGroupInteractable(scene, entity))
				return false;
			return (entity.HasComponent<UIButton>() && entity.GetComponent<UIButton>().Enabled && entity.GetComponent<UIButton>().Interactable)
				|| (entity.HasComponent<UISlider>() && entity.GetComponent<UISlider>().Enabled && entity.GetComponent<UISlider>().Interactable)
				|| (entity.HasComponent<UIInputField>() && entity.GetComponent<UIInputField>().Enabled && entity.GetComponent<UIInputField>().Interactable);
		}

		bool HasFocus(Entity entity)
		{
			return (entity.HasComponent<UIButton>() && entity.GetComponent<UIButton>().RuntimeFocused)
				|| (entity.HasComponent<UISlider>() && entity.GetComponent<UISlider>().RuntimeFocused)
				|| (entity.HasComponent<UIInputField>() && entity.GetComponent<UIInputField>().RuntimeFocused);
		}

		void SetFocus(Entity entity, bool focused)
		{
			if (entity.HasComponent<UIButton>()) entity.GetComponent<UIButton>().RuntimeFocused = focused;
			if (entity.HasComponent<UISlider>()) entity.GetComponent<UISlider>().RuntimeFocused = focused;
			if (entity.HasComponent<UIInputField>())
			{
				auto& field = entity.GetComponent<UIInputField>();
				if (focused && !field.RuntimeFocused)
					field.RuntimeCaret = field.RuntimeSelectionAnchor = static_cast<uint32_t>(field.Text.size());
				if (!focused) { if (field.RuntimeFocused && !field.RuntimePreedit.empty()) Input::CancelComposition(); field.RuntimePreedit.clear(); field.RuntimePreeditCaret = 0; }
                field.RuntimeFocused = focused;
			}
		}

        size_t PreviousCharacter(const std::string& text, size_t position) { return UnicodeText::Previous(text, position); }
        size_t NextCharacter(const std::string& text, size_t position) { return UnicodeText::Next(text, position); }

		void EditInputField(UIInputField& field, const RuntimeUIInputFrame& input)
		{
			if (input.DisplayFrame != 0 && field.RuntimeLastInputFrame == input.DisplayFrame) return;
			field.RuntimeLastInputFrame = input.DisplayFrame;
            field.RuntimePreedit = input.Composing && !field.ReadOnly ? input.Preedit : std::string{};
            field.RuntimePreeditCaret = std::min<uint32_t>(input.PreeditCaret, static_cast<uint32_t>(field.RuntimePreedit.size()));
            if (input.Composing && input.TextInput.empty()) return;
			field.RuntimeCaret = static_cast<uint32_t>(std::min<size_t>(field.RuntimeCaret, field.Text.size()));
			field.RuntimeSelectionAnchor = static_cast<uint32_t>(std::min<size_t>(field.RuntimeSelectionAnchor, field.Text.size()));
			// C# may replace Text while focused. Repair indices to UTF-8 boundaries.
			while (field.RuntimeCaret < field.Text.size() && (static_cast<unsigned char>(field.Text[field.RuntimeCaret]) & 0xc0) == 0x80) --field.RuntimeCaret;
			while (field.RuntimeSelectionAnchor < field.Text.size() && (static_cast<unsigned char>(field.Text[field.RuntimeSelectionAnchor]) & 0xc0) == 0x80) --field.RuntimeSelectionAnchor;
            const auto boundaries = UnicodeText::GraphemeBoundaries(field.Text);
            auto repair = [&](uint32_t offset) { return static_cast<uint32_t>(*std::prev(std::upper_bound(boundaries.begin(), boundaries.end(), offset))); };
            field.RuntimeCaret = repair(field.RuntimeCaret);
            field.RuntimeSelectionAnchor = repair(field.RuntimeSelectionAnchor);
			if (input.SelectAll) { field.RuntimeSelectionAnchor = 0; field.RuntimeCaret = static_cast<uint32_t>(field.Text.size()); }
			if (input.CaretHome) field.RuntimeCaret = 0;
			if (input.CaretEnd) field.RuntimeCaret = static_cast<uint32_t>(field.Text.size());
			if (input.CaretLeft || input.CaretRight) {
                std::vector<size_t> stops;
                for (const auto& cluster : UnicodeText::VisualClusters(field.Text)) {
                    const size_t start=cluster.RTL ? cluster.End : cluster.Begin;
                    const size_t end=cluster.RTL ? cluster.Begin : cluster.End;
                    if (stops.empty() || stops.back()!=start) stops.push_back(start);
                    if (stops.back()!=end) stops.push_back(end);
                }
                auto current=std::find(stops.begin(),stops.end(),field.RuntimeCaret);
                if (current!=stops.end()) {
                    if (input.CaretLeft && current!=stops.begin()) --current;
                    else if (input.CaretRight && std::next(current)!=stops.end()) ++current;
                    field.RuntimeCaret=static_cast<uint32_t>(*current);
                }
            }
			if (!input.ExtendSelection && (input.CaretHome || input.CaretEnd || input.CaretLeft || input.CaretRight))
				field.RuntimeSelectionAnchor = field.RuntimeCaret;
			bool cutSelection = false;
			if ((input.Copy || input.Cut) && !field.Password && input.WriteClipboard
				&& field.RuntimeCaret != field.RuntimeSelectionAnchor)
			{
				const size_t first = std::min(field.RuntimeCaret, field.RuntimeSelectionAnchor);
				const size_t last = std::max(field.RuntimeCaret, field.RuntimeSelectionAnchor);
				const bool copied = input.WriteClipboard(field.Text.substr(first, last - first));
				cutSelection = copied && input.Cut && !field.ReadOnly;
			}
			if (field.ReadOnly) return;
			const std::string before = field.Text;
			const std::string& insertedText = input.Paste ? input.ClipboardText : input.TextInput;
			bool valid = false;
			FontAtlasBuilder::DecodeUTF8(insertedText, &valid);
			if (input.Backspace || input.Delete || cutSelection || (valid && !insertedText.empty()))
			{
				size_t first = std::min(field.RuntimeCaret, field.RuntimeSelectionAnchor);
				size_t last = std::max(field.RuntimeCaret, field.RuntimeSelectionAnchor);
				if (first == last && input.Backspace) first = PreviousCharacter(field.Text, first);
				else if (first == last && input.Delete) last = NextCharacter(field.Text, last);
				field.Text.erase(first, last - first);
				field.RuntimeCaret = field.RuntimeSelectionAnchor = static_cast<uint32_t>(first);
				if (valid)
				{
					std::string insertion;
					const auto insertionEdges = UnicodeText::GraphemeBoundaries(insertedText);
                    for (size_t edge = 1; edge < insertionEdges.size(); ++edge)
					{
                        const size_t pos = insertionEdges[edge - 1], next = insertionEdges[edge];
						const unsigned char firstByte = static_cast<unsigned char>(insertedText[pos]);
						if (firstByte >= 32 && firstByte != 127
							&& field.Text.size() + insertion.size() + next - pos <= 65536)
						{ insertion.append(insertedText, pos, next - pos); }
					}
                    // Count the composed string: an inserted accent/ZWJ may join an
                    // existing cluster even when the field is already at its limit.
                    const auto edges = UnicodeText::GraphemeBoundaries(insertion);
                    auto fits = [&](size_t bytes) {
                        auto candidate = field.Text;
                        candidate.insert(field.RuntimeCaret, insertion, 0, bytes);
                        return UnicodeText::GraphemeBoundaries(candidate).size() - 1 <= field.CharacterLimit;
                    };
                    if (!fits(insertion.size())) {
                        size_t low = 0, high = edges.size() - 1;
                        while (low < high) {
                            const size_t middle = low + (high - low + 1) / 2;
                            if (fits(edges[middle])) low = middle; else high = middle - 1;
                        }
                        insertion.resize(edges[low]);
                    }
					field.Text.insert(field.RuntimeCaret, insertion);
					field.RuntimeCaret += static_cast<uint32_t>(insertion.size());
					field.RuntimeSelectionAnchor = field.RuntimeCaret;
				}
			}
			if (before != field.Text) ++field.RuntimeChangeSerial;
		}

		struct ExtendedInteraction { bool Handled = false; bool OwnsKeyboard = false; };

		ExtendedInteraction UpdateExtendedControls(Scene& scene, entt::registry& registry,
			const RuntimeUILayoutSnapshot& layout, RuntimeUIInputFrame& input,
			bool enabled, bool wrapNavigation)
		{
			ExtendedInteraction result;
			std::vector<Entity> focusable;
			for (UUID id : layout.RenderOrder)
			{
				Entity entity = scene.FindEntityByUUID(id);
				if (entity && CanFocus(scene, entity)) focusable.push_back(entity);
			}
			for (auto value : registry.view<UIInputField>())
			{
				Entity entity(value, &scene);
				if (!enabled || !layout.Rectangles.contains(entity.GetUUID()) || !CanFocus(scene, entity))
					SetFocus(entity, false);
			}
			for (auto value : registry.view<UISlider>())
			{
				Entity entity(value, &scene);
				auto& slider = entity.GetComponent<UISlider>();
				if (!enabled || !layout.Rectangles.contains(entity.GetUUID()) || !CanFocus(scene, entity))
					slider.RuntimeFocused = slider.RuntimeDragging = false;
			}
			if (!enabled) return result;
			const glm::vec2 point(input.PointerPosition.x, static_cast<float>(layout.ViewportHeight) - input.PointerPosition.y);
			Entity hit;
			for (auto item = layout.RenderOrder.rbegin(); item != layout.RenderOrder.rend(); ++item)
			{
				Entity entity = scene.FindEntityByUUID(*item);
				if (entity && IsRaycastTarget(scene, entity) && ContainsTransformedPoint(layout, *item, point)) { hit = entity; break; }
			}
			if (input.MousePressed)
			{
				Entity target;
				for (Entity current = hit; current; current = scene.GetParent(current))
					if (CanFocus(scene, current)) { target = current; break; }
				for (Entity entity : focusable) SetFocus(entity, entity == target);
				if (target && target.HasComponent<UISlider>()) target.GetComponent<UISlider>().RuntimeDragging = true;
			}
			if ((input.FocusNext || input.FocusPrevious) && !focusable.empty())
			{
				auto found = std::find_if(focusable.begin(), focusable.end(), HasFocus);
				size_t index = found == focusable.end() ? (input.FocusPrevious ? focusable.size() - 1 : 0)
					: static_cast<size_t>(std::distance(focusable.begin(), found));
				if (found != focusable.end())
				{
					if (input.FocusPrevious) index = index > 0 ? index - 1 : wrapNavigation ? focusable.size() - 1 : index;
					else index = index + 1 < focusable.size() ? index + 1 : wrapNavigation ? 0 : index;
				}
				for (size_t i = 0; i < focusable.size(); ++i) SetFocus(focusable[i], i == index);
				input.KeyboardMoveNext = input.KeyboardMovePrevious = false;
				result.Handled = true;
			}
			if (input.NavUp || input.NavDown || input.NavLeft || input.NavRight)
			{
				auto found = std::find_if(focusable.begin(), focusable.end(), HasFocus);
				Entity focusedEntity = found != focusable.end() ? *found : Entity{};
				bool sliderConsumedAxis = false;
				if (focusedEntity && focusedEntity.HasComponent<UISlider>())
				{
					const auto& slider = focusedEntity.GetComponent<UISlider>();
					const float step = slider.WholeNumbers ? std::max(1.0f, slider.Step) : slider.Step > 0.0f ? slider.Step : (slider.Maximum - slider.Minimum) * 0.01f;
					if (!slider.Vertical && (input.NavLeft || input.NavRight))
					{
						RuntimeUISystem::SetSliderValue(focusedEntity, slider.Value + (input.NavRight ? step : -step));
						sliderConsumedAxis = true;
						result.Handled = true;
					}
					else if (slider.Vertical && (input.NavUp || input.NavDown))
					{
						RuntimeUISystem::SetSliderValue(focusedEntity, slider.Value + (input.NavUp ? step : -step));
						sliderConsumedAxis = true;
						result.Handled = true;
					}
				}
				if (!sliderConsumedAxis && !focusable.empty())
				{
					const UINavigationDirection dir = input.NavUp ? UINavigationDirection::Up
						: input.NavDown ? UINavigationDirection::Down
						: input.NavLeft ? UINavigationDirection::Left
						: UINavigationDirection::Right;
					const UUID currentId = focusedEntity ? focusedEntity.GetUUID() : focusable.front().GetUUID();
					const UUID nextId = RuntimeUISystem::FindSpatialNavigationTarget(layout, scene, currentId, dir, focusable);
					if (static_cast<uint64_t>(nextId) != 0)
					{
						Entity nextEntity = scene.FindEntityByUUID(nextId);
						if (nextEntity)
						{
							for (Entity e : focusable) SetFocus(e, e == nextEntity);
							if (auto itRect = layout.Rectangles.find(nextId); itRect != layout.Rectangles.end())
							{
								const UIRect elemRect = itRect->second;
								for (Entity p = scene.GetParent(nextEntity); p; p = scene.GetParent(p))
								{
									if (!p.HasComponent<UIScrollView>() || !layout.Rectangles.contains(p.GetUUID())) continue;
									auto& sv = p.GetComponent<UIScrollView>();
									if (!sv.Enabled) continue;
									const UIRect vp = layout.Rectangles.at(p.GetUUID());
									const float sc = std::max(1e-5f, layout.Scales.at(p.GetUUID()));
									if (sv.Vertical)
									{
										if (elemRect.Y < vp.Y)
											sv.Offset.y += (vp.Y - elemRect.Y) / sc;
										else if (elemRect.Y + elemRect.Height > vp.Y + vp.Height)
											sv.Offset.y = std::max(0.0f, sv.Offset.y - ((elemRect.Y + elemRect.Height) - (vp.Y + vp.Height)) / sc);
									}
									if (sv.Horizontal)
									{
										if (elemRect.X < vp.X)
											sv.Offset.x = std::max(0.0f, sv.Offset.x - (vp.X - elemRect.X) / sc);
										else if (elemRect.X + elemRect.Width > vp.X + vp.Width)
											sv.Offset.x += ((elemRect.X + elemRect.Width) - (vp.X + vp.Width)) / sc;
									}
								}
							}
							result.Handled = true;
						}
					}
				}
			}
			if (Finite(input.ScrollDelta) && input.ScrollDelta != glm::vec2(0.0f))
			{
				for (Entity current = hit; current; current = scene.GetParent(current))
				{
					if (!current.HasComponent<UIScrollView>() || !layout.Rectangles.contains(current.GetUUID())) continue;
					auto& scroll = current.GetComponent<UIScrollView>();
					if (!scroll.Enabled || !IsCanvasGroupInteractable(scene, current)) continue;
					result.Handled = true;
					const auto& rect = layout.Rectangles.at(current.GetUUID());
					const float scale = layout.Scales.at(current.GetUUID());
					const glm::vec2 maximum = glm::max(glm::vec2(0.0f), scroll.ContentSize - glm::vec2(rect.Width, rect.Height) / scale);
					glm::vec2 delta(scroll.Horizontal ? -input.ScrollDelta.x : 0.0f, scroll.Vertical ? -input.ScrollDelta.y : 0.0f);
					if (scroll.Horizontal && !scroll.Vertical && delta.x == 0.0f) delta.x = -input.ScrollDelta.y;
					const glm::vec2 next = glm::clamp(scroll.Offset + delta * scroll.ScrollSpeed, glm::vec2(0.0f), maximum);
					if (next != scroll.Offset) { scroll.Offset = next; result.Handled = true; break; }
				}
			}
			for (Entity entity : focusable)
			{
				if (entity.HasComponent<UISlider>())
				{
					auto& slider = entity.GetComponent<UISlider>();
					if (slider.RuntimeDragging)
					{
						if (input.MousePressed || input.MouseHeld || input.MouseReleased)
						{
							glm::mat4 inverse;
							glm::vec2 local;
							const auto& rect = layout.Rectangles.at(entity.GetUUID());
							if (InvertUITransform(layout.Transforms.at(entity.GetUUID()), inverse) && TransformUIPosition(inverse, point, local))
							{
								const float amount = slider.Vertical ? (local.y - rect.Y) / std::max(rect.Height, 0.001f) : (local.x - rect.X) / std::max(rect.Width, 0.001f);
								RuntimeUISystem::SetSliderValue(entity, slider.Minimum + std::clamp(amount, 0.0f, 1.0f) * (slider.Maximum - slider.Minimum));
							}
							result.Handled = true;
						}
						if (input.MouseReleased || (!input.MouseHeld && !input.MousePressed)) slider.RuntimeDragging = false;
					}
					if (slider.RuntimeFocused)
					{
						result.OwnsKeyboard = true;
						result.Handled = result.Handled || input.KeyboardMoveNextHeld || input.KeyboardMovePreviousHeld
							|| input.GamepadMoveNextHeld || input.GamepadMovePreviousHeld;
						const float step = slider.WholeNumbers ? std::max(1.0f, slider.Step) : slider.Step > 0.0f ? slider.Step : (slider.Maximum - slider.Minimum) * 0.01f;
						if (input.KeyboardMoveNext || input.GamepadMoveNext) { RuntimeUISystem::SetSliderValue(entity, slider.Value + step); result.Handled = true; }
						if (input.KeyboardMovePrevious || input.GamepadMovePrevious) { RuntimeUISystem::SetSliderValue(entity, slider.Value - step); result.Handled = true; }
					}
				}
				if (entity.HasComponent<UIInputField>() && entity.GetComponent<UIInputField>().RuntimeFocused)
				{
					auto& field = entity.GetComponent<UIInputField>();
					EditInputField(field, input);
					result.OwnsKeyboard = true;
					// All gameplay input is suppressed while typing, including held movement keys.
					result.Handled = true;
					if (input.Cancel) field.RuntimeFocused = false;
				}
			}
			if (result.OwnsKeyboard)
			{
				input.KeyboardMoveNext = input.KeyboardMovePrevious = input.KeyboardSubmit = false;
				input.GamepadMoveNext = input.GamepadMovePrevious = input.GamepadSubmit = false;
			}
			return result;
		}

		bool WouldCaptureGameplayInput(Scene& scene, entt::registry& registry,
			uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
			const RuntimeUIInputFrame& input)
		{
			UIEventSystem* eventSystem = nullptr;
			uint64_t eventSystemID = (std::numeric_limits<uint64_t>::max)();
			for (const entt::entity value : registry.view<UIEventSystem, ID>())
			{
				Entity entity(value, &scene);
				auto& candidate = registry.get<UIEventSystem>(value);
				const uint64_t id = static_cast<uint64_t>(entity.GetUUID());
				if (candidate.Enabled && scene.IsActiveInHierarchy(entity)
					&& id < eventSystemID)
				{
					eventSystem = &candidate;
					eventSystemID = id;
				}
			}
			if (!eventSystem || !eventSystem->ConsumeGameplayInput
				|| !input.WindowFocused)
				return false;

			const auto layoutSnapshot = RuntimeUISystem::AcquireLayout(
				scene, registry, viewportWidth, viewportHeight, dpi);
			const auto& layout = *layoutSnapshot;

			for (UUID id : layout.RenderOrder)
			{
				Entity entity = scene.FindEntityByUUID(id);
				if (!entity || !CanFocus(scene, entity)) continue;
				if (entity.HasComponent<UIInputField>() && entity.GetComponent<UIInputField>().RuntimeFocused)
					return true;
				if (entity.HasComponent<UISlider>())
				{
					const auto& slider = entity.GetComponent<UISlider>();
					if ((slider.RuntimeDragging && (input.MouseHeld || input.MouseReleased))
						|| (slider.RuntimeFocused && (input.KeyboardMoveNext || input.KeyboardMovePrevious
							|| input.GamepadMoveNext || input.GamepadMovePrevious || input.KeyboardMoveNextHeld
							|| input.KeyboardMovePreviousHeld || input.GamepadMoveNextHeld || input.GamepadMovePreviousHeld))) return true;
				}
				if (input.FocusNext || input.FocusPrevious) return true;
			}
			std::vector<Entity> buttons;
			for (UUID id : layout.RenderOrder)
			{
				Entity entity = scene.FindEntityByUUID(id);
				if (!entity || !entity.HasComponent<UIButton>()
					|| !entity.HasComponent<RectTransform>())
					continue;
				const auto& button = entity.GetComponent<UIButton>();
				if (button.Enabled && button.Interactable
					&& IsCanvasGroupInteractable(scene, entity)
					&& scene.IsActiveInHierarchy(entity))
					buttons.push_back(entity);
			}

			const glm::vec2 mousePoint(input.PointerPosition.x,
				static_cast<float>(viewportHeight) - input.PointerPosition.y);
			bool pointerHandled = false;
			for (auto item = layout.RenderOrder.rbegin();
				item != layout.RenderOrder.rend(); ++item)
			{
				Entity target = scene.FindEntityByUUID(*item);
				if (!target || !ContainsTransformedPoint(layout, *item, mousePoint))
					continue;
				if (!IsRaycastTarget(scene, target))
					continue;
				if (input.ScrollDelta != glm::vec2(0.0f))
				{
					for (Entity current = target; current; current = scene.GetParent(current))
						if (current.HasComponent<UIScrollView>() && current.GetComponent<UIScrollView>().Enabled
							&& IsCanvasGroupInteractable(scene, current))
							return true;
				}
				pointerHandled = true;
				break;
			}

			const bool hadPressed = std::any_of(buttons.begin(), buttons.end(),
				[](Entity entity)
				{ return entity.GetComponent<UIButton>().RuntimePressed; });
			bool validPointerCapture = false;
			if (s_PointerCaptureScene == &scene && s_PointerCaptureTarget)
			{
				Entity captured = scene.FindEntityByUUID(*s_PointerCaptureTarget);
				validPointerCapture = captured && scene.IsActiveInHierarchy(captured)
					&& IsRaycastTarget(scene, captured);
			}
			// Mirror UpdateWithInput's capture transition without mutating it:
			// a new press replaces the old target, while an idle frame releases it.
			if (input.MousePressed)
				validPointerCapture = pointerHandled;
			else if (!input.MouseHeld && !input.MouseReleased)
				validPointerCapture = false;
			bool handled = (input.MousePressed && pointerHandled)
				|| (input.MouseHeld && (validPointerCapture || hadPressed))
				|| (input.MouseReleased
					&& (pointerHandled || validPointerCapture || hadPressed));

			struct ControlState
			{
				uint32_t Ownership;
				bool Pressed;
				bool Held;
				bool Released;
			};
			const std::array<ControlState, 6> controls = {{
				{ KeyboardMoveNextOwner, input.KeyboardMoveNext,
					input.KeyboardMoveNextHeld, input.KeyboardMoveNextReleased },
				{ KeyboardMovePreviousOwner, input.KeyboardMovePrevious,
					input.KeyboardMovePreviousHeld,
					input.KeyboardMovePreviousReleased },
				{ KeyboardSubmitOwner, input.KeyboardSubmit,
					input.KeyboardSubmitHeld, input.KeyboardSubmitReleased },
				{ GamepadMoveNextOwner, input.GamepadMoveNext,
					input.GamepadMoveNextHeld, input.GamepadMoveNextReleased },
				{ GamepadMovePreviousOwner, input.GamepadMovePrevious,
					input.GamepadMovePreviousHeld, input.GamepadMovePreviousReleased },
				{ GamepadSubmitOwner, input.GamepadSubmit,
					input.GamepadSubmitHeld, input.GamepadSubmitReleased }
			}};
			if (s_ControlOwnershipScene == &scene)
			{
				for (const ControlState& control : controls)
				{
					if ((s_ControlOwnership & control.Ownership) != 0
						&& (control.Pressed || control.Held || control.Released))
					{
						handled = true;
						break;
					}
				}
			}

			const bool navigationPressed = input.KeyboardMoveNext
				|| input.KeyboardMovePrevious || input.GamepadMoveNext
				|| input.GamepadMovePrevious;
			const bool submitPressed = input.KeyboardSubmit || input.GamepadSubmit;
			return handled || (!buttons.empty()
				&& (navigationPressed || submitPressed));
		}

		void PublishDisplayGameplayInputCapture(Scene& scene, bool captured)
		{
			if (s_FixedCaptureStateScene != &scene)
			{
				s_FixedCaptureStateScene = &scene;
				s_PendingFixedGameplayInputCapture = false;
				s_FixedCapturePrepared = false;
			}
			if (!s_FixedCapturePrepared)
				s_PendingFixedGameplayInputCapture =
					s_PendingFixedGameplayInputCapture || captured;
			s_FixedCapturePrepared = false;
			s_GameplayInputCaptured.store(captured, std::memory_order_release);
		}

	}

	bool UIRect::Contains(const glm::vec2& point) const
	{
		return !IsEmpty() && point.x >= X && point.y >= Y
			&& point.x <= X + Width && point.y <= Y + Height;
	}

	UIRect UIRect::Intersect(const UIRect& first, const UIRect& second)
	{
		const float minimumX = std::max(first.X, second.X);
		const float minimumY = std::max(first.Y, second.Y);
		const float maximumX = std::min(first.X + first.Width,
			second.X + second.Width);
		const float maximumY = std::min(first.Y + first.Height,
			second.Y + second.Height);
		return { minimumX, minimumY, std::max(0.0f, maximumX - minimumX),
			std::max(0.0f, maximumY - minimumY) };
	}

	bool RuntimeUIClipRegion::ContainsLocalPoint(const glm::vec2& localPoint) const
	{
		if (!Rectangle.Contains(localPoint))
			return false;
		if (Shape == UIMaskShape::Circle)
		{
			const float rx = std::max(Rectangle.Width * 0.5f, 1.0e-5f);
			const float ry = std::max(Rectangle.Height * 0.5f, 1.0e-5f);
			const float cx = Rectangle.X + rx;
			const float cy = Rectangle.Y + ry;
			const float dx = (localPoint.x - cx) / rx;
			const float dy = (localPoint.y - cy) / ry;
			return (dx * dx + dy * dy) <= 1.0f;
		}
		if (Shape == UIMaskShape::RoundedRect)
		{
			const float r = std::clamp(CornerRadius, 0.0f, std::min(Rectangle.Width, Rectangle.Height) * 0.5f);
			if (r <= 0.0f) return true;
			const float halfW = Rectangle.Width * 0.5f;
			const float halfH = Rectangle.Height * 0.5f;
			const float cx = Rectangle.X + halfW;
			const float cy = Rectangle.Y + halfH;
			const float qx = std::abs(localPoint.x - cx) - (halfW - r);
			const float qy = std::abs(localPoint.y - cy) - (halfH - r);
			const float ox = std::max(qx, 0.0f);
			const float oy = std::max(qy, 0.0f);
			return (ox * ox + oy * oy) <= (r * r);
		}
		return true;
	}

	RichTextMarkup ParseRichTextColorTags(std::string_view text,
		const glm::vec4& baseColor)
	{
		RichTextMarkup result;
		result.Visible.reserve(text.size());
		result.VisibleToSourceOffset.reserve(text.size());
		auto hexDigit = [](char value) -> int
		{
			if (value >= '0' && value <= '9') return value - '0';
			if (value >= 'a' && value <= 'f') return value - 'a' + 10;
			if (value >= 'A' && value <= 'F') return value - 'A' + 10;
			return -1;
		};
		auto matches = [text](size_t offset, std::string_view literal) -> bool
		{
			if (offset + literal.size() > text.size())
				return false;
			auto lower = [](char value) -> char
			{
				return value >= 'A' && value <= 'Z'
					? static_cast<char>(value - 'A' + 'a') : value;
			};
			for (size_t index = 0; index < literal.size(); ++index)
				if (lower(text[offset + index]) != lower(literal[index]))
					return false;
			return true;
		};
		std::vector<glm::vec4> colorStack;
		std::vector<bool> boldStack;
		std::vector<float> sizeStack;
		std::vector<std::string> linkStack;
		glm::vec4 activeColor = baseColor;
		bool activeBold = false;
		float activeSizeScale = 1.0f;
		std::string activeLink;

		size_t colorSpanBegin = 0;
		bool colorSpanActive = false;
		size_t styleSpanBegin = 0;

		auto closeColorSpan = [&](size_t end)
		{
			if (colorSpanActive && end > colorSpanBegin)
				result.Spans.push_back({ { colorSpanBegin, end }, activeColor });
			colorSpanActive = false;
		};
		auto closeStyleSpan = [&](size_t end)
		{
			if (end > styleSpanBegin && (activeColor != baseColor || activeBold || activeSizeScale != 1.0f || !activeLink.empty()))
				result.StyleSpans.push_back({ styleSpanBegin, end, activeColor, activeBold, activeSizeScale, activeLink });
			styleSpanBegin = end;
		};
		auto activateColor = [&](const glm::vec4& color, size_t position)
		{
			closeColorSpan(position);
			closeStyleSpan(position);
			activeColor = color;
			colorSpanBegin = position;
			colorSpanActive = color != baseColor;
		};

		for (size_t index = 0; index < text.size();)
		{
			if (matches(index, "</color>"))
			{
				if (colorStack.empty())
				{
					result.Visible.push_back(text[index]);
					result.VisibleToSourceOffset.push_back(index);
					++index;
					continue;
				}
				const glm::vec4 restored = colorStack.back();
				colorStack.pop_back();
				activateColor(restored, result.Visible.size());
				index += 8;
				continue;
			}
			if (matches(index, "<color=#"))
			{
				size_t cursor = index + 8;
				uint32_t channels[8] = {};
				size_t digits = 0;
				while (cursor < text.size() && digits < 8 && hexDigit(text[cursor]) >= 0)
				{
					channels[digits] = static_cast<uint32_t>(hexDigit(text[cursor]));
					++digits;
					++cursor;
				}
				if ((digits == 6 || digits == 8) && cursor < text.size() && text[cursor] == '>')
				{
					constexpr float scale = 1.0f / 255.0f;
					glm::vec4 color(0.0f, 0.0f, 0.0f, 1.0f);
					color.r = (channels[0] * 16 + channels[1]) * scale;
					color.g = (channels[2] * 16 + channels[3]) * scale;
					color.b = (channels[4] * 16 + channels[5]) * scale;
					color.a = digits == 8 ? (channels[6] * 16 + channels[7]) * scale : 1.0f;
					colorStack.push_back(activeColor);
					activateColor(color, result.Visible.size());
					index = cursor + 1;
					continue;
				}
			}
			if (matches(index, "<b>"))
			{
				closeStyleSpan(result.Visible.size());
				boldStack.push_back(activeBold);
				activeBold = true;
				index += 3;
				continue;
			}
			if (matches(index, "</b>"))
			{
				if (!boldStack.empty())
				{
					closeStyleSpan(result.Visible.size());
					activeBold = boldStack.back();
					boldStack.pop_back();
					index += 4;
					continue;
				}
			}
			if (matches(index, "<size="))
			{
				size_t close = text.find('>', index + 6);
				if (close != std::string_view::npos && close > index + 6 && close - (index + 6) <= 12)
				{
					std::string numStr(text.substr(index + 6, close - (index + 6)));
					char* endPtr = nullptr;
					float val = std::strtof(numStr.c_str(), &endPtr);
					if (endPtr && *endPtr == '\0' && std::isfinite(val) && val > 0.0f)
					{
						closeStyleSpan(result.Visible.size());
						sizeStack.push_back(activeSizeScale);
						activeSizeScale = val > 4.0f ? std::clamp(val / 24.0f, 0.25f, 4.0f) : std::clamp(val, 0.25f, 4.0f);
						index = close + 1;
						continue;
					}
				}
			}
			if (matches(index, "</size>"))
			{
				if (!sizeStack.empty())
				{
					closeStyleSpan(result.Visible.size());
					activeSizeScale = sizeStack.back();
					sizeStack.pop_back();
					index += 7;
					continue;
				}
			}
			if (matches(index, "<link="))
			{
				size_t close = text.find('>', index + 6);
				if (close != std::string_view::npos && close > index + 6 && close - (index + 6) <= 128)
				{
					closeStyleSpan(result.Visible.size());
					linkStack.push_back(activeLink);
					activeLink = std::string(text.substr(index + 6, close - (index + 6)));
					index = close + 1;
					continue;
				}
			}
			if (matches(index, "</link>"))
			{
				if (!linkStack.empty())
				{
					closeStyleSpan(result.Visible.size());
					activeLink = linkStack.back();
					linkStack.pop_back();
					index += 7;
					continue;
				}
			}
			if (matches(index, "<icon="))
			{
				size_t close = text.find("/>", index + 6);
				if (close != std::string_view::npos && close > index + 6 && close - (index + 6) <= 64)
				{
					result.InlineIcons.push_back({ result.Visible.size(),
						std::string(text.substr(index + 6, close - (index + 6))), activeSizeScale });
					index = close + 2;
					continue;
				}
			}
			result.Visible.push_back(text[index]);
			result.VisibleToSourceOffset.push_back(index);
			++index;
		}
		closeColorSpan(result.Visible.size());
		closeStyleSpan(result.Visible.size());
		return result;
	}

	glm::vec4 RichTextColorAt(const RichTextMarkup& markup, size_t byteOffset,
		const glm::vec4& baseColor)
	{
		for (const auto& span : markup.Spans)
			if (byteOffset >= span.first.first && byteOffset < span.first.second)
				return span.second;
		return baseColor;
	}

	RichTextStyleSpan RichTextStyleAt(const RichTextMarkup& markup, size_t byteOffset,
		const glm::vec4& baseColor)
	{
		for (const auto& span : markup.StyleSpans)
			if (byteOffset >= span.Begin && byteOffset < span.End)
				return span;
		return { byteOffset, byteOffset, baseColor, false, 1.0f, {} };
	}

	namespace {
		// Text layout is a pure function of its inputs, and a FontAtlasData is
		// immutable once built, so identical requests (the same label every frame,
		// or the IME and draw passes of one frame) reuse the shaped result.
		struct TextLayoutCacheKey
		{
			const FontAtlasData* Atlas = nullptr;
			uint64_t AtlasHash = 0;
			size_t GlyphCount = 0;
			std::string Text;
			float FontSize = 0, MaximumWidth = 0, LineSpacing = 0;
			TextAlignment Alignment = TextAlignment::Left;
			bool operator==(const TextLayoutCacheKey&) const = default;
		};
		struct TextLayoutCacheKeyHash
		{
			size_t operator()(const TextLayoutCacheKey& key) const noexcept
			{
				size_t hash = std::hash<std::string>{}(key.Text);
				auto mix = [&](size_t value) { hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2); };
				mix(std::hash<const void*>{}(key.Atlas));
				mix(static_cast<size_t>(key.AtlasHash));
				mix(key.GlyphCount);
				mix(std::hash<float>{}(key.FontSize));
				mix(std::hash<float>{}(key.MaximumWidth));
				mix(std::hash<float>{}(key.LineSpacing));
				mix(static_cast<size_t>(key.Alignment));
				return hash;
			}
		};
		struct TextLayoutCache
		{
			static constexpr size_t Capacity = 1024;
			static constexpr size_t MaximumTextBytes = 4096;
			std::mutex Mutex;
			std::list<std::pair<TextLayoutCacheKey, TextLayoutResult>> Entries;
			std::unordered_map<TextLayoutCacheKey,
				decltype(Entries)::iterator, TextLayoutCacheKeyHash> Index;
			uint64_t Hits = 0, Misses = 0;
		};
		TextLayoutCache& GetTextLayoutCache()
		{
			static TextLayoutCache cache;
			return cache;
		}
	}

	TextLayoutEngine::CacheStats TextLayoutEngine::GetCacheStats()
	{
		auto& cache = GetTextLayoutCache();
		std::scoped_lock lock(cache.Mutex);
		return { cache.Hits, cache.Misses, cache.Entries.size() };
	}

	void TextLayoutEngine::ClearCache()
	{
		auto& cache = GetTextLayoutCache();
		std::scoped_lock lock(cache.Mutex);
		cache.Entries.clear();
		cache.Index.clear();
	}

	TextLayoutResult TextLayoutEngine::Build(const FontAtlasData& atlas,
		std::string_view utf8, float fontSize, float maximumWidth,
		TextAlignment alignment, float lineSpacing)
	{
		if (utf8.size() > TextLayoutCache::MaximumTextBytes)
			return BuildUncached(atlas, utf8, fontSize, maximumWidth, alignment, lineSpacing);
		TextLayoutCacheKey key{ &atlas, atlas.DeterministicHash, atlas.Glyphs.size(),
			std::string(utf8), fontSize, maximumWidth, lineSpacing, alignment };
		auto& cache = GetTextLayoutCache();
		{
			std::scoped_lock lock(cache.Mutex);
			if (const auto found = cache.Index.find(key); found != cache.Index.end())
			{
				cache.Entries.splice(cache.Entries.begin(), cache.Entries, found->second);
				++cache.Hits;
				return found->second->second;
			}
			++cache.Misses;
		}
		TextLayoutResult result = BuildUncached(atlas, utf8, fontSize, maximumWidth,
			alignment, lineSpacing);
		std::scoped_lock lock(cache.Mutex);
		if (!cache.Index.contains(key))
		{
			cache.Entries.emplace_front(key, result);
			cache.Index.emplace(std::move(key), cache.Entries.begin());
			if (cache.Entries.size() > TextLayoutCache::Capacity)
			{
				cache.Index.erase(cache.Entries.back().first);
				cache.Entries.pop_back();
			}
		}
		return result;
	}

	TextLayoutResult TextLayoutEngine::BuildUncached(const FontAtlasData& atlas,
		std::string_view utf8, float fontSize, float maximumWidth,
		TextAlignment alignment, float lineSpacing)
	{
		TC_PROFILE_SCOPE("Text layout");
		TextLayoutResult result;
		if (atlas.PixelHeight <= 0.0f || !Finite(fontSize) || fontSize <= 0.0f
			|| !Finite(maximumWidth) || maximumWidth < 0.0f
			|| !Finite(lineSpacing) || lineSpacing <= 0.0f)
			return result;
		const float scale = fontSize / atlas.PixelHeight;
		const float lineHeight = atlas.LineHeight * scale * lineSpacing;
		struct PendingGlyph { const FontGlyph* Glyph = nullptr; float X = 0.0f; float Y = 0.0f; size_t SourceBegin = 0; };
		struct Line { std::vector<PendingGlyph> Glyphs; float Width = 0.0f; };
		std::vector<Line> lines(1);
        // Wrap logical graphemes first, then reorder each display line. A wrapped
        // RTL paragraph must never have its complete visual string wrapped backwards.
        const auto shapedParagraph=TextShaper::Shape(atlas,utf8);
        std::map<size_t,float> advances;
        for(const auto& glyph:shapedParagraph) advances[glyph.Begin]+=glyph.Advance*scale;
        const auto boundaries = UnicodeText::GraphemeBoundaries(utf8);
        std::vector<std::pair<size_t,size_t>> ranges;
        size_t begin=0; float width=0;
        for (size_t i=1;i<boundaries.size();++i) {
            auto cluster=utf8.substr(boundaries[i-1],boundaries[i]-boundaries[i-1]);
            if (cluster.find('\n') != std::string_view::npos) { ranges.push_back({begin,boundaries[i-1]}); begin=boundaries[i]; width=0; continue; }
            float advance=0;
            if (!shapedParagraph.empty()) advance=advances[boundaries[i-1]];
            else for (auto codepoint : FontAtlasBuilder::DecodeUTF8(cluster)) if (const auto* glyph=atlas.Find(codepoint)) advance += glyph->Advance*scale;
            if (maximumWidth>0 && boundaries[i-1]>begin && width+advance>maximumWidth) { ranges.push_back({begin,boundaries[i-1]}); begin=boundaries[i-1]; width=0; }
            width+=advance;
        }
        ranges.push_back({begin,utf8.size()}); lines.clear();
        for (const auto& [first,last] : ranges) {
            lines.emplace_back(); auto& line=lines.back();
            const float y=static_cast<float>(lines.size()-1)*lineHeight;
            result.Carets[first]={0,y};
            const auto shaped=TextShaper::Shape(atlas,utf8.substr(first,last-first));
            if(!shaped.empty()) {
                for(size_t i=0;i<shaped.size();) {
                    const auto& cluster=shaped[i];const float start=line.Width;size_t end=i;
                    while(end<shaped.size() && shaped[end].Begin==cluster.Begin) {
                        const auto& item=shaped[end++];
                        const FontGlyph* glyph=nullptr;
                        if(auto found=atlas.Glyphs.find(item.Key);found!=atlas.Glyphs.end()) glyph=&found->second;
                        else { auto cps=FontAtlasBuilder::DecodeUTF8(utf8.substr(first+item.Begin,item.End-item.Begin));if(!cps.empty()) glyph=atlas.Find(cps.front()); }
                        if(glyph) line.Glyphs.push_back({glyph,line.Width+item.X*scale,item.Y*scale,first+item.Begin});
                        line.Width+=item.Advance*scale;
                    }
                    const auto clusterEdges=UnicodeText::GraphemeBoundaries(utf8.substr(first+cluster.Begin,cluster.End-cluster.Begin));
                    for(size_t edge=0;edge<clusterEdges.size();++edge) {
                        const float t=clusterEdges.size()>1 ? float(edge)/float(clusterEdges.size()-1) : 0;
                        result.Carets[first+cluster.Begin+clusterEdges[edge]]={cluster.RTL ? line.Width+(start-line.Width)*t : start+(line.Width-start)*t,y};
                    }
                    i=end;
                }
            } else
            for (const auto& cluster : UnicodeText::VisualClusters(utf8.substr(first,last-first))) {
                const float start=line.Width;
                for (uint32_t codepoint : FontAtlasBuilder::DecodeUTF8(cluster.Text)) {
                    if (codepoint=='\r') continue;
                    if (const auto* glyph=atlas.Find(codepoint)) { line.Glyphs.push_back({glyph,line.Width,0.0f,first+cluster.Begin}); line.Width+=glyph->Advance*scale; }
                }
                result.Carets[first+cluster.Begin]={cluster.RTL ? line.Width : start,y};
                result.Carets[first+cluster.End]={cluster.RTL ? start : line.Width,y};
            }
        }
		result.LineCount = static_cast<uint32_t>(lines.size());
		result.Height = std::max(lineHeight,
			static_cast<float>(lines.size()) * lineHeight);
		for (const Line& line : lines)
			result.Width = std::max(result.Width, line.Width);
		const float alignmentWidth = maximumWidth > 0.0f ? maximumWidth : result.Width;
		for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex)
		{
			const Line& line = lines[lineIndex];
			float alignmentOffset = 0.0f;
			if (alignment == TextAlignment::Center)
				alignmentOffset = (alignmentWidth - line.Width) * 0.5f;
			else if (alignment == TextAlignment::Right)
				alignmentOffset = alignmentWidth - line.Width;
			const float baseline = result.Height - atlas.Ascent * scale
				- static_cast<float>(lineIndex) * lineHeight;
			for (const PendingGlyph& pending : line.Glyphs)
			{
				const FontGlyph& glyph = *pending.Glyph;
				if (glyph.Width <= 0.0f || glyph.Height <= 0.0f)
					continue;
				TextGlyphQuad quad;
				quad.Codepoint = glyph.Codepoint;
				quad.Rect = { alignmentOffset + pending.X + glyph.OffsetX * scale,
					baseline + pending.Y + glyph.OffsetY * scale, glyph.Width * scale,
					glyph.Height * scale };
				quad.UVMin = glyph.UVMin;
				quad.UVMax = glyph.UVMax;
				quad.UsesFallback = glyph.UsesFallback;
				quad.SourceBegin = pending.SourceBegin;
				result.Glyphs.push_back(quad);
			}
		}
		return result;
	}

	namespace { std::atomic<uint64_t> s_LayoutBuildCount = 0; }
	uint64_t RuntimeUISystem::GetLayoutBuildCount() { return s_LayoutBuildCount.load(std::memory_order_relaxed); }

	namespace {
		struct LayoutCache {
			Scene* Owner = nullptr;
			std::vector<uint64_t> Inputs, Scratch;
			std::shared_ptr<const RuntimeUILayoutSnapshot> Snapshot;
		};

		// Compare exact scalar bits, not hashes or struct padding. This intentionally
		// remains O(N): native and managed callers can mutate raw components without
		// passing a setter. Only layout-relevant state participates; text, color and
		// focus changes do not invalidate geometry. Reuse avoids recursive layout,
		// sorting and allocation of the maps/clip stacks, not this safety scan.
		void CaptureLayoutInputs(Scene& scene, entt::registry& registry,
			uint32_t width, uint32_t height, float dpi, RuntimeUIVisibilityMode visibility,
			std::vector<uint64_t>& out)
		{
			out.clear();
			auto scalar = [&](auto value) { out.push_back(static_cast<uint64_t>(value)); };
			auto number = [&](float value) { scalar(std::bit_cast<uint32_t>(value)); };
			auto v2 = [&](glm::vec2 value) { number(value.x); number(value.y); };
			auto v4 = [&](glm::vec4 value) { number(value.x); number(value.y); number(value.z); number(value.w); };
			scalar(width); scalar(height); number(dpi); scalar(visibility);
			for (auto value : registry.view<ID>()) {
				const auto* rect = registry.try_get<RectTransform>(value);
				const auto* canvas = registry.try_get<Canvas>(value);
				if (!rect && !canvas) continue;
				Entity entity(value, &scene);
				scalar(entt::to_integral(value)); scalar(entity.GetUUID());
				scalar(IsVisible(scene, entity, visibility));
				const auto& children = scene.GetChildrenUUIDs(entity);
				scalar(children.size());
				for (UUID child : children) scalar(child);
				scalar(rect != nullptr);
				if (rect) {
					v2(rect->AnchorMin); v2(rect->AnchorMax); v2(rect->Pivot);
					v2(rect->AnchoredPosition); v2(rect->SizeDelta); scalar(rect->ClipChildren);
					scalar(rect->MaskShape); number(rect->MaskCornerRadius);
					v2(rect->MinSize); v2(rect->PreferredSize); v2(rect->FlexibleSize); scalar(rect->IgnoreLayout);
					// Also detect replaced/reset output components. These are captured
					// after a build, so the builder's own writes do not invalidate it.
					v4(rect->RuntimeRect); v4(rect->RuntimeClipRect); number(rect->RuntimeScale);
				}
				scalar(canvas != nullptr);
				if (canvas) {
					scalar(canvas->Enabled); scalar(canvas->RenderMode); scalar(canvas->ScaleMode); v2(canvas->ReferenceResolution);
					number(canvas->MatchWidthOrHeight); number(canvas->ScaleFactor);
					number(canvas->ReferenceDPI); scalar(canvas->SortingOrder); scalar(canvas->ScaleWithDPI);
					number(canvas->WorldPixelsPerUnit); scalar(canvas->DepthTest);
				}
				const auto* transform = registry.try_get<Transform>(value);
				scalar(transform != nullptr);
				if (transform) { number(transform->_LocalRotation.z); v2(glm::vec2(transform->_LocalScale)); }
				const auto* scroll = registry.try_get<UIScrollView>(value);
				scalar(scroll != nullptr);
				if (scroll) {
					scalar(scroll->Enabled); scalar(scroll->Horizontal); scalar(scroll->Vertical);
					v2(scroll->ContentSize); v2(scroll->Offset); scalar(scroll->Virtualized);
					scalar(scroll->VirtualItemCount); number(scroll->VirtualItemHeight); scalar(scroll->VirtualOverscan);
					scalar(scroll->RuntimeFirstVisibleIndex); scalar(scroll->RuntimeVisibleCount);
				}
				const auto* group = registry.try_get<UILayoutGroup>(value);
				scalar(group != nullptr);
				if (group) {
					scalar(group->Enabled); scalar(group->Direction); number(group->Spacing); v4(group->Padding);
					scalar(group->ControlChildSize); v2(group->ChildSize); scalar(group->GridColumns);
				}
			}
		}
	}

	std::shared_ptr<const RuntimeUILayoutSnapshot> RuntimeUISystem::AcquireLayout(Scene& scene,
		entt::registry& registry, uint32_t width, uint32_t height, float dpi,
		RuntimeUIVisibilityMode visibility)
	{
		auto* cache = registry.ctx().find<LayoutCache>();
		if (!cache) cache = &registry.ctx().emplace<LayoutCache>();
		CaptureLayoutInputs(scene, registry, width, height, dpi, visibility, cache->Scratch);
		if (cache->Owner == &scene && cache->Snapshot && cache->Inputs == cache->Scratch)
			return cache->Snapshot;
		auto snapshot = std::make_shared<RuntimeUILayoutSnapshot>(
			BuildLayoutUncached(scene, registry, width, height, dpi, visibility));
		// Virtualized lists normalize their offsets/content during layout.
		CaptureLayoutInputs(scene, registry, width, height, dpi, visibility, cache->Inputs);
		cache->Owner = &scene;
		cache->Snapshot = std::move(snapshot);
		return cache->Snapshot;
	}

	RuntimeUILayoutSnapshot RuntimeUISystem::BuildLayout(Scene& scene,
		entt::registry& registry, uint32_t width, uint32_t height, float dpi,
		RuntimeUIVisibilityMode visibility)
	{
		return *AcquireLayout(scene, registry, width, height, dpi, visibility);
	}

	RuntimeUILayoutSnapshot RuntimeUISystem::BuildLayoutUncached(Scene& scene,
		entt::registry& registry, uint32_t viewportWidth, uint32_t viewportHeight,
		float dpi, RuntimeUIVisibilityMode visibility)
	{
		s_LayoutBuildCount.fetch_add(1, std::memory_order_relaxed);
		RuntimeUILayoutSnapshot snapshot;
		snapshot.ViewportWidth = viewportWidth;
		snapshot.ViewportHeight = viewportHeight;
		snapshot.DPI = dpi;
		if (viewportWidth == 0 || viewportHeight == 0)
			return snapshot;
		struct CanvasItem { Entity Value; int32_t Order = 0; uint64_t ID = 0; };
		std::vector<CanvasItem> canvases;
		for (const entt::entity value : registry.view<Canvas, ID>())
		{
			Entity entity(value, &scene);
			const Canvas& canvas = registry.get<Canvas>(value);
			if (canvas.Enabled && canvas.RenderMode == CanvasRenderMode::ScreenSpaceOverlay
				&& IsVisible(scene, entity, visibility))
				canvases.push_back({ entity, canvas.SortingOrder,
					static_cast<uint64_t>(entity.GetUUID()) });
		}
		std::sort(canvases.begin(), canvases.end(), [](const CanvasItem& left,
			const CanvasItem& right)
		{
			return left.Order != right.Order ? left.Order < right.Order
				: left.ID < right.ID;
		});
		LayoutBuilder builder{ scene, registry, snapshot, visibility };
		const UIRect viewport{ 0.0f, 0.0f, static_cast<float>(viewportWidth),
			static_cast<float>(viewportHeight) };
		for (const CanvasItem& item : canvases)
		{
			builder.Visited.emplace(item.ID);
			const float scale = CalculateCanvasScale(item.Value.GetComponent<Canvas>(),
				viewportWidth, viewportHeight, dpi);
			snapshot.Rectangles[item.Value.GetUUID()] = viewport;
			snapshot.Clips[item.Value.GetUUID()] = viewport;
			snapshot.Scales[item.Value.GetUUID()] = scale;
			// A Canvas that also carries a RectTransform reports the viewport, so
			// scripts can map points into the Canvas root like any other rect.
			if (builder.WriteRuntimeRectangles
				&& item.Value.HasComponent<RectTransform>())
			{
				Entity canvasEntity = item.Value;
				auto& canvasRect = canvasEntity.GetComponent<RectTransform>();
				canvasRect.RuntimeRect = viewport.ToVector();
				canvasRect.RuntimeClipRect = viewport.ToVector();
				canvasRect.RuntimeScale = scale;
			}
			snapshot.Transforms[item.Value.GetUUID()] = glm::mat4(1.0f);
			const std::vector<RuntimeUIClipRegion> viewportClipRegions = {
				{ viewport, glm::mat4(1.0f) }
			};
			snapshot.ClipRegions[item.Value.GetUUID()] = viewportClipRegions;
			snapshot.RenderOrder.push_back(item.Value.GetUUID());
			builder.LayoutChildren(item.Value, viewport, viewport, scale,
				glm::mat4(1.0f), viewportClipRegions);
		}
		return snapshot;
	}

	RuntimeUILayoutSnapshot RuntimeUISystem::BuildLayout(Scene& scene,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		RuntimeUIVisibilityMode visibility)
	{
		return BuildLayout(scene, scene.m_Registry, viewportWidth, viewportHeight,
			dpi, visibility);
	}

	glm::mat4 RuntimeUISystem::GetEditorCanvasTransform(
		const glm::vec2&)
	{
		const float worldUnitsPerPixel = 1.0f / EditorCanvasPixelsPerUnit;
		// Canvas authoring coordinates match runtime layout coordinates: local
		// (0, 0, 0) is the lower-left corner and the plane grows toward +X/+Y.
		return glm::scale(glm::mat4(1.0f), glm::vec3(
				worldUnitsPerPixel, worldUnitsPerPixel, 1.0f));
	}

	RuntimeUILayoutSnapshot RuntimeUISystem::BuildEditorLayout(Scene& scene,
		entt::registry& registry, RuntimeUIVisibilityMode visibility)
	{
		RuntimeUILayoutSnapshot snapshot;
		snapshot.DPI = 96.0f;
		struct CanvasItem { Entity Value; int32_t Order = 0; uint64_t ID = 0; };
		std::vector<CanvasItem> canvases;
		for (const entt::entity value : registry.view<Canvas, ID>())
		{
			Entity entity(value, &scene);
			const Canvas& canvas = registry.get<Canvas>(value);
			if (canvas.Enabled && canvas.RenderMode == CanvasRenderMode::ScreenSpaceOverlay
				&& IsVisible(scene, entity, visibility))
				canvases.push_back({ entity, canvas.SortingOrder,
					static_cast<uint64_t>(entity.GetUUID()) });
		}
		std::sort(canvases.begin(), canvases.end(), [](const CanvasItem& left,
			const CanvasItem& right)
		{
			return left.Order != right.Order ? left.Order < right.Order
				: left.ID < right.ID;
		});

		LayoutBuilder builder{ scene, registry, snapshot, visibility, false };
		for (const CanvasItem& item : canvases)
		{
			const Canvas& canvas = item.Value.GetComponent<Canvas>();
			const glm::vec2 referenceResolution = Finite(canvas.ReferenceResolution)
				&& glm::all(glm::greaterThan(canvas.ReferenceResolution,
					glm::vec2(0.0f)))
				? canvas.ReferenceResolution : glm::vec2(1920.0f, 1080.0f);
			const UIRect canvasRectangle{ 0.0f, 0.0f,
				referenceResolution.x, referenceResolution.y };
			const float scale = std::clamp(Finite(canvas.ScaleFactor)
				? canvas.ScaleFactor : 1.0f, 0.01f, 100.0f);
			const glm::mat4 canvasTransform = GetEditorCanvasTransform(
				referenceResolution);

			snapshot.ViewportWidth = std::max(snapshot.ViewportWidth,
				static_cast<uint32_t>(std::ceil(referenceResolution.x)));
			snapshot.ViewportHeight = std::max(snapshot.ViewportHeight,
				static_cast<uint32_t>(std::ceil(referenceResolution.y)));
			builder.Visited.emplace(item.ID);
			snapshot.Rectangles[item.Value.GetUUID()] = canvasRectangle;
			snapshot.Clips[item.Value.GetUUID()] = canvasRectangle;
			snapshot.Scales[item.Value.GetUUID()] = scale;
			snapshot.Transforms[item.Value.GetUUID()] = canvasTransform;
			const std::vector<RuntimeUIClipRegion> canvasClipRegions = {
				{ canvasRectangle, canvasTransform }
			};
			snapshot.ClipRegions[item.Value.GetUUID()] = canvasClipRegions;
			snapshot.RenderOrder.push_back(item.Value.GetUUID());
			builder.LayoutChildren(item.Value, canvasRectangle, canvasRectangle,
				scale, canvasTransform, canvasClipRegions);
		}
		return snapshot;
	}

	RuntimeUILayoutSnapshot RuntimeUISystem::BuildEditorLayout(Scene& scene,
		RuntimeUIVisibilityMode visibility)
	{
		return BuildEditorLayout(scene, scene.m_Registry, visibility);
	}

	glm::vec2 RuntimeUISystem::MapPointerToViewport(
		const glm::vec2& screenPosition, const glm::vec2& viewportOrigin,
		const glm::vec2& screenToFramebufferScale)
	{
		if (!Finite(screenPosition) || !Finite(viewportOrigin)
			|| !Finite(screenToFramebufferScale)
			|| glm::any(glm::lessThanEqual(screenToFramebufferScale,
				glm::vec2(0.0f))))
			return { -1.0f, -1.0f };
		return (screenPosition - viewportOrigin) * screenToFramebufferScale;
	}

	bool RuntimeUISystem::BuildImageGeometry(const UIRect& rectangle,
		const UIRect& clip, float sourceAspect, const glm::vec2& uvMin,
		const glm::vec2& uvMax, bool preserveAspect, UIImageGeometry& output)
	{
		output = {};
		if (rectangle.IsEmpty() || clip.IsEmpty() || !Finite(uvMin)
			|| !Finite(uvMax) || glm::any(glm::lessThanEqual(uvMax, uvMin)))
			return false;
		UIRect fitted = rectangle;
		if (preserveAspect)
		{
			if (!Finite(sourceAspect) || sourceAspect <= 0.0f)
				return false;
			const float targetAspect = rectangle.Width / rectangle.Height;
			if (targetAspect > sourceAspect)
			{
				fitted.Width = rectangle.Height * sourceAspect;
				fitted.X += (rectangle.Width - fitted.Width) * 0.5f;
			}
			else if (targetAspect < sourceAspect)
			{
				fitted.Height = rectangle.Width / sourceAspect;
				fitted.Y += (rectangle.Height - fitted.Height) * 0.5f;
			}
		}
		return ClipQuad(fitted, clip, uvMin, uvMax, output.Rect,
			output.UVMin, output.UVMax);
	}

	void RuntimeUISystem::Reset(entt::registry& registry)
	{
        for (const auto entity : registry.view<UIInputField>())
            if (registry.get<UIInputField>(entity).RuntimeFocused) { Input::SetRuntimeIMEEnabled(false); break; }
		for (const auto entity : registry.view<UISlider>())
		{
			auto& slider = registry.get<UISlider>(entity);
			slider.RuntimeDragging = slider.RuntimeFocused = false;
			slider.RuntimeChangeSerial = 0;
		}
		for (const auto entity : registry.view<UIInputField>())
		{
			auto& field = registry.get<UIInputField>(entity);
			field.RuntimeFocused = false;
			field.RuntimeCaret = field.RuntimeSelectionAnchor = 0;
            field.RuntimePreedit.clear(); field.RuntimePreeditCaret = 0;
			field.RuntimeChangeSerial = 0;
			field.RuntimeLastInputFrame = 0;
		}

		for (const entt::entity entity : registry.view<UIButton>())
		{
			auto& button = registry.get<UIButton>(entity);
			button.RuntimeHovered = false;
			button.RuntimePressed = false;
			button.RuntimeFocused = false;
			button.RuntimeClickedThisFrame = false;
			button.RuntimeClickSerial = 0;
		}
		for (const entt::entity entity : registry.view<RectTransform>())
		{
			auto& rectangle = registry.get<RectTransform>(entity);
			rectangle.RuntimeRect = glm::vec4(0.0f);
			rectangle.RuntimeClipRect = glm::vec4(0.0f);
			rectangle.RuntimeScale = 1.0f;
		}
		s_GameplayInputCaptured.store(false, std::memory_order_release);
		ClearPointerCapture();
		ClearControlOwnership();
		ClearFixedCaptureState();
	}

	// One shared UI focus. Both fixed-step capture and Update use the lowest active player slot.
	static uint32_t UIPlayerSlot(Scene& scene)
	{
		uint32_t slot = Input::MaximumGamepads;
		auto players = scene.GetRegistry().view<PlayerInputComponent>();
		for (auto raw : players)
		{
			const auto& player = players.get<PlayerInputComponent>(raw);
			if (player.Enabled && player.PlayerSlot < slot && scene.IsActiveInHierarchy(Entity(raw,&scene)))
				slot = player.PlayerSlot;
		}
		return Scripting::PairedGamepad(scene,slot == Input::MaximumGamepads ? 0 : slot);
	}

	void RuntimeUISystem::PrepareFixedInputCapture(Scene& scene,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		glm::vec2 viewportOrigin, glm::vec2 screenToFramebufferScale)
	{
		auto& source = Scripting::ScriptEngine::Get();
		const auto mouse = source.GetMousePosition();
		RuntimeUIInputFrame input;
		input.PointerPosition = MapPointerToViewport({ mouse.X, mouse.Y },
			viewportOrigin, screenToFramebufferScale);
		input.WindowFocused = source.IsWindowFocused() || Input::HasInjectedPointer();
		input.MousePressed = source.WasMouseButtonPressed(0);
		input.MouseHeld = source.IsMouseButtonHeld(0);
		input.MouseReleased = source.WasMouseButtonReleased(0);
		const auto scroll = source.GetScrollDelta();
		input.ScrollDelta = { scroll.X, scroll.Y };
		input.TextInput = Input::GetTextInput();
        const auto& composition = Input::GetComposition();
        input.Composing = composition.Active;
        input.Preedit = composition.Text;
        input.PreeditCaret = composition.Caret;
		input.DisplayFrame = Input::GetFrameSnapshot().FrameNumber;
		const bool control = source.IsKeyHeld(341) || source.IsKeyHeld(345);
		input.Copy = control && source.WasKeyPressed(67);
		input.Cut = control && source.WasKeyPressed(88);
		input.Paste = control && source.WasKeyPressed(86);
		if (input.Paste) input.ClipboardText = Input::GetClipboardText();
		input.WriteClipboard = [](const std::string& value) { return Input::SetClipboardText(value); };
		const auto pressedOrRepeated = [&source](uint32_t key)
		{
			if (source.WasKeyPressed(key)) return true;
			const auto& events = Input::GetFrameSnapshot().Events;
			return std::any_of(events.begin(), events.end(), [key](const InputEventQueue::Event& event)
			{ return event.Source == InputEventQueue::Device::Keyboard && event.Code == key
				&& event.Transition == InputEventQueue::Action::Repeated; });
		};
		input.Backspace = pressedOrRepeated(259);
		input.Delete = pressedOrRepeated(261);
		input.CaretLeft = pressedOrRepeated(263);
		input.CaretRight = pressedOrRepeated(262);
		input.CaretHome = pressedOrRepeated(268);
		input.CaretEnd = pressedOrRepeated(269);
		input.ExtendSelection = source.IsKeyHeld(340) || source.IsKeyHeld(344);
		input.SelectAll = source.WasKeyPressed(65) && (source.IsKeyHeld(341) || source.IsKeyHeld(345));
		input.Cancel = source.WasKeyPressed(256);
		input.FocusNext = source.WasKeyPressed(258) && !input.ExtendSelection;
		input.FocusPrevious = source.WasKeyPressed(258) && input.ExtendSelection;
		input.KeyboardMoveNext = source.WasKeyPressed(258)
			|| source.WasKeyPressed(264) || source.WasKeyPressed(262);
		input.KeyboardMoveNextHeld = source.IsKeyHeld(258)
			|| source.IsKeyHeld(264) || source.IsKeyHeld(262);
		input.KeyboardMoveNextReleased = source.WasKeyReleased(258)
			|| source.WasKeyReleased(264) || source.WasKeyReleased(262);
		input.KeyboardMovePrevious = source.WasKeyPressed(265)
			|| source.WasKeyPressed(263);
		input.KeyboardMovePreviousHeld = source.IsKeyHeld(265)
			|| source.IsKeyHeld(263);
		input.KeyboardMovePreviousReleased = source.WasKeyReleased(265)
			|| source.WasKeyReleased(263);
		input.KeyboardSubmit = source.WasKeyPressed(257)
			|| source.WasKeyPressed(32);
		input.KeyboardSubmitHeld = source.IsKeyHeld(257)
			|| source.IsKeyHeld(32);
		input.KeyboardSubmitReleased = source.WasKeyReleased(257)
			|| source.WasKeyReleased(32);
		const auto uiSlot = UIPlayerSlot(scene);
		input.GamepadMoveNext = source.WasGamepadButtonPressed(uiSlot, 13)
			|| source.WasGamepadButtonPressed(uiSlot, 12);
		input.GamepadMoveNextHeld = source.IsGamepadButtonHeld(uiSlot, 13)
			|| source.IsGamepadButtonHeld(uiSlot, 12);
		input.GamepadMoveNextReleased = source.WasGamepadButtonReleased(uiSlot, 13)
			|| source.WasGamepadButtonReleased(uiSlot, 12);
		input.GamepadMovePrevious = source.WasGamepadButtonPressed(uiSlot, 11)
			|| source.WasGamepadButtonPressed(uiSlot, 14);
		input.GamepadMovePreviousHeld = source.IsGamepadButtonHeld(uiSlot, 11)
			|| source.IsGamepadButtonHeld(uiSlot, 14);
		input.GamepadMovePreviousReleased = source.WasGamepadButtonReleased(uiSlot, 11)
			|| source.WasGamepadButtonReleased(uiSlot, 14);
		input.GamepadSubmit = source.WasGamepadButtonPressed(uiSlot, 0);
		input.GamepadSubmitHeld = source.IsGamepadButtonHeld(uiSlot, 0);
		input.GamepadSubmitReleased = source.WasGamepadButtonReleased(uiSlot, 0);
		PrepareFixedInputCaptureWithInput(scene, viewportWidth, viewportHeight, dpi,
			input);
	}

	void RuntimeUISystem::PrepareFixedInputCaptureWithInput(Scene& scene,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		const RuntimeUIInputFrame& input)
	{
		if (s_FixedCaptureStateScene == &scene && s_FixedCapturePrepared)
			return;
		if (s_FixedCaptureStateScene != &scene)
		{
			s_FixedCaptureStateScene = &scene;
			s_PendingFixedGameplayInputCapture = false;
			s_FixedCapturePrepared = false;
		}

		const bool captured = s_PendingFixedGameplayInputCapture
			|| WouldCaptureGameplayInput(scene, scene.m_Registry, viewportWidth,
				viewportHeight, dpi, input);
		s_PendingFixedGameplayInputCapture = false;
		s_FixedCapturePrepared = true;
		s_GameplayInputCaptured.store(captured, std::memory_order_release);
	}

	void RuntimeUISystem::Update(Scene& scene, entt::registry& registry,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		glm::vec2 viewportOrigin, glm::vec2 screenToFramebufferScale)
	{
		auto& source = Scripting::ScriptEngine::Get();
		const auto mouse = source.GetMousePosition();
		RuntimeUIInputFrame input;
		input.PointerPosition = MapPointerToViewport({ mouse.X, mouse.Y },
			viewportOrigin, screenToFramebufferScale);
		input.WindowFocused = source.IsWindowFocused() || Input::HasInjectedPointer();
		input.MousePressed = source.WasMouseButtonPressed(0);
		input.MouseHeld = source.IsMouseButtonHeld(0);
		input.MouseReleased = source.WasMouseButtonReleased(0);
		const auto scroll = source.GetScrollDelta();
		input.ScrollDelta = { scroll.X, scroll.Y };
		input.TextInput = Input::GetTextInput();
        const auto& composition = Input::GetComposition();
        input.Composing = composition.Active;
        input.Preedit = composition.Text;
        input.PreeditCaret = composition.Caret;
		input.DisplayFrame = Input::GetFrameSnapshot().FrameNumber;
		const bool control = source.IsKeyHeld(341) || source.IsKeyHeld(345);
		input.Copy = control && source.WasKeyPressed(67);
		input.Cut = control && source.WasKeyPressed(88);
		input.Paste = control && source.WasKeyPressed(86);
		if (input.Paste) input.ClipboardText = Input::GetClipboardText();
		input.WriteClipboard = [](const std::string& value) { return Input::SetClipboardText(value); };
		const auto pressedOrRepeated = [&source](uint32_t key)
		{
			if (source.WasKeyPressed(key)) return true;
			const auto& events = Input::GetFrameSnapshot().Events;
			return std::any_of(events.begin(), events.end(), [key](const InputEventQueue::Event& event)
			{ return event.Source == InputEventQueue::Device::Keyboard && event.Code == key
				&& event.Transition == InputEventQueue::Action::Repeated; });
		};
		input.Backspace = pressedOrRepeated(259);
		input.Delete = pressedOrRepeated(261);
		input.CaretLeft = pressedOrRepeated(263);
		input.CaretRight = pressedOrRepeated(262);
		input.CaretHome = pressedOrRepeated(268);
		input.CaretEnd = pressedOrRepeated(269);
		input.ExtendSelection = source.IsKeyHeld(340) || source.IsKeyHeld(344);
		input.SelectAll = source.WasKeyPressed(65) && (source.IsKeyHeld(341) || source.IsKeyHeld(345));
		input.Cancel = source.WasKeyPressed(256);
		input.FocusNext = source.WasKeyPressed(258) && !input.ExtendSelection;
		input.FocusPrevious = source.WasKeyPressed(258) && input.ExtendSelection;
		input.KeyboardMoveNext = source.WasKeyPressed(258)
			|| source.WasKeyPressed(264) || source.WasKeyPressed(262);
		input.KeyboardMoveNextHeld = source.IsKeyHeld(258)
			|| source.IsKeyHeld(264) || source.IsKeyHeld(262);
		input.KeyboardMoveNextReleased = source.WasKeyReleased(258)
			|| source.WasKeyReleased(264) || source.WasKeyReleased(262);
		input.KeyboardMovePrevious = source.WasKeyPressed(265)
			|| source.WasKeyPressed(263);
		input.KeyboardMovePreviousHeld = source.IsKeyHeld(265)
			|| source.IsKeyHeld(263);
		input.KeyboardMovePreviousReleased = source.WasKeyReleased(265)
			|| source.WasKeyReleased(263);
		input.KeyboardSubmit = source.WasKeyPressed(257)
			|| source.WasKeyPressed(32);
		input.KeyboardSubmitHeld = source.IsKeyHeld(257)
			|| source.IsKeyHeld(32);
		input.KeyboardSubmitReleased = source.WasKeyReleased(257)
			|| source.WasKeyReleased(32);
		const auto uiSlot = UIPlayerSlot(scene);
		input.GamepadMoveNext = source.WasGamepadButtonPressed(uiSlot, 13)
			|| source.WasGamepadButtonPressed(uiSlot, 12);
		input.GamepadMoveNextHeld = source.IsGamepadButtonHeld(uiSlot, 13)
			|| source.IsGamepadButtonHeld(uiSlot, 12);
		input.GamepadMoveNextReleased = source.WasGamepadButtonReleased(uiSlot, 13)
			|| source.WasGamepadButtonReleased(uiSlot, 12);
		input.GamepadMovePrevious = source.WasGamepadButtonPressed(uiSlot, 11)
			|| source.WasGamepadButtonPressed(uiSlot, 14);
		input.GamepadMovePreviousHeld = source.IsGamepadButtonHeld(uiSlot, 11)
			|| source.IsGamepadButtonHeld(uiSlot, 14);
		input.GamepadMovePreviousReleased = source.WasGamepadButtonReleased(uiSlot, 11)
			|| source.WasGamepadButtonReleased(uiSlot, 14);
		input.GamepadSubmit = source.WasGamepadButtonPressed(uiSlot, 0);
		input.GamepadSubmitHeld = source.IsGamepadButtonHeld(uiSlot, 0);
		input.GamepadSubmitReleased = source.WasGamepadButtonReleased(uiSlot, 0);
		UpdateWithInput(scene, registry, viewportWidth, viewportHeight, dpi, input);
        // Recheck after callbacks: reuse geometry unless layout inputs changed.
        bool anyFocused = false;
        for (auto value : registry.view<UIInputField>())
            if (registry.get<UIInputField>(value).RuntimeFocused) { anyFocused = true; break; }
        if (!anyFocused) {
            Input::SetRuntimeIMEEnabled(false);
            return;
        }
        const auto candidateSnapshot = AcquireLayout(scene, registry, viewportWidth, viewportHeight, dpi);
        const auto& candidateLayout = *candidateSnapshot;
        bool hasInput = false;
        for (auto value : registry.view<UIInputField, ID>()) {
            const auto& field = registry.get<UIInputField>(value);
            const auto id = registry.get<ID>(value).id;
            if (!field.RuntimeFocused || !candidateLayout.Rectangles.contains(id)) continue;
            hasInput = true;
            const auto& rect = candidateLayout.Rectangles.at(id);
            const float scale = candidateLayout.Scales.at(id);
            UIText text = registry.all_of<UIText>(value) ? registry.get<UIText>(value) : UIText{};
            size_t caret = std::min<size_t>(field.RuntimeCaret, field.Text.size());
            std::string displayed = field.Text;
            displayed.insert(caret, field.RuntimePreedit);
            caret += std::min<size_t>(field.RuntimePreeditCaret, field.RuntimePreedit.size());
            if (field.Password) {
                caret = UnicodeText::GraphemeBoundaries(std::string_view(displayed).substr(0, caret)).size() - 1;
                displayed.assign(UnicodeText::GraphemeBoundaries(displayed).size() - 1, '*');
            }
            if (const auto* theme = FindScope<UITheme>(scene, Entity(value, &scene))) {
                text.FontSize *= theme->FontScale;
                if (static_cast<uint64_t>(theme->Font) != 0) text.Font = theme->Font;
            }
            float x = 0, height = rect.Height;
            if (const auto font = FontManager::Get().Load(text.Font, displayed, text.FallbackFont, text.EmojiFont)) {
                const auto layout = TextLayoutEngine::Build(font->GetAtlas(), displayed, text.FontSize * scale, 0, TextAlignment::Left, text.LineSpacing);
                x = layout.Carets.contains(caret) ? layout.Carets.at(caret).x : layout.Width;
                height = layout.Height;
            }
            glm::vec2 point;
            if (TransformUIPosition(candidateLayout.Transforms.at(id), {rect.X + std::min(x, std::max(0.f, rect.Width - 8.f * scale)), rect.Y + std::max(0.f, rect.Height - height)}, point)
                && screenToFramebufferScale.x > 0 && screenToFramebufferScale.y > 0)
                Input::SetIMECandidatePosition(viewportOrigin.x + point.x / screenToFramebufferScale.x,
                    viewportOrigin.y + (viewportHeight - point.y) / screenToFramebufferScale.y);
            break;
        }
        Input::SetRuntimeIMEEnabled(hasInput);

	}

	void RuntimeUISystem::UpdateWithInput(Scene& scene, entt::registry& registry,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		const RuntimeUIInputFrame& sourceInput)
	{
		RuntimeUIInputFrame input = sourceInput;
        if (input.Composing) {
            input.Backspace = input.Delete = input.CaretLeft = input.CaretRight = input.CaretHome = input.CaretEnd = false;
            input.Cancel = input.FocusNext = input.FocusPrevious = input.KeyboardSubmit = input.KeyboardMoveNext = input.KeyboardMovePrevious = false;
            input.SelectAll = input.Copy = input.Cut = input.Paste = false;
        }
		if (s_PointerCaptureScene != &scene)
			ClearPointerCapture();
		if (s_ControlOwnershipScene != &scene)
			ClearControlOwnership();
		const auto layoutSnapshot = AcquireLayout(scene, registry,
			viewportWidth, viewportHeight, dpi);
		const auto& layout = *layoutSnapshot;
		UIEventSystem* eventSystem = nullptr;
		uint64_t eventSystemID = (std::numeric_limits<uint64_t>::max)();
		for (const entt::entity value : registry.view<UIEventSystem, ID>())
		{
			Entity entity(value, &scene);
			auto& candidate = registry.get<UIEventSystem>(value);
			const uint64_t id = static_cast<uint64_t>(entity.GetUUID());
			if (candidate.Enabled && scene.IsActiveInHierarchy(entity)
				&& id < eventSystemID)
			{
				eventSystem = &candidate;
				eventSystemID = id;
			}
		}
		for (const entt::entity value : registry.view<UIButton>())
		{
			auto& button = registry.get<UIButton>(value);
			button.RuntimeHovered = false;
			button.RuntimeClickedThisFrame = false;
		}
		const ExtendedInteraction extended = UpdateExtendedControls(scene, registry,
			layout, input, eventSystem && input.WindowFocused,
			eventSystem && eventSystem->WrapNavigation);
		if (!eventSystem)
		{
			for (const entt::entity value : registry.view<UIButton>())
			{
				auto& button = registry.get<UIButton>(value);
				button.RuntimePressed = false;
				button.RuntimeFocused = false;
			}
			PublishDisplayGameplayInputCapture(scene, false);
			ClearPointerCapture();
			ClearControlOwnership();
			return;
		}
		if (!input.WindowFocused)
		{
			for (const entt::entity value : registry.view<UIButton>())
				registry.get<UIButton>(value).RuntimePressed = false;
			PublishDisplayGameplayInputCapture(scene, false);
			ClearPointerCapture();
			ClearControlOwnership();
			return;
		}
		struct Candidate { Entity Value; UIRect Rect; };
		std::vector<Candidate> buttons;
		for (size_t index = 0; index < layout.RenderOrder.size(); ++index)
		{
			const UUID id = layout.RenderOrder[index];
			Entity entity = scene.FindEntityByUUID(id);
			if (!entity || !entity.HasComponent<UIButton>()
				|| !entity.HasComponent<RectTransform>())
				continue;
			auto& button = entity.GetComponent<UIButton>();
			if (!button.Enabled || !button.Interactable
				|| !IsCanvasGroupInteractable(scene, entity)
				|| !scene.IsActiveInHierarchy(entity))
				continue;
			buttons.push_back({ entity, layout.Rectangles.at(id) });
		}
		for (const entt::entity value : registry.view<UIButton>())
		{
			const auto found = std::find_if(buttons.begin(), buttons.end(),
				[value](const Candidate& item)
				{
					return static_cast<entt::entity>(item.Value) == value;
				});
			if (found == buttons.end())
			{
				auto& button = registry.get<UIButton>(value);
				button.RuntimePressed = false;
				button.RuntimeFocused = false;
			}
		}
		auto focused = buttons.end();
		bool retainedPressed = false;
		for (auto current = buttons.begin(); current != buttons.end(); ++current)
		{
			auto& button = current->Value.GetComponent<UIButton>();
			if (button.RuntimeFocused && focused == buttons.end())
				focused = current;
			else if (button.RuntimeFocused)
				button.RuntimeFocused = false;
			if (button.RuntimePressed
				&& (!button.RuntimeFocused || retainedPressed))
				button.RuntimePressed = false;
			else if (button.RuntimePressed)
				retainedPressed = true;
		}
		if (!extended.OwnsKeyboard && !buttons.empty() && focused == buttons.end())
		{
			buttons.front().Value.GetComponent<UIButton>().RuntimeFocused = true;
			focused = buttons.begin();
		}

		const glm::vec2 mousePoint(input.PointerPosition.x,
			static_cast<float>(viewportHeight) - input.PointerPosition.y);
		Candidate* hovered = nullptr;
		bool pointerHandled = false;
		std::optional<UUID> pointerTarget;
		for (auto item = layout.RenderOrder.rbegin();
			item != layout.RenderOrder.rend(); ++item)
		{
			Entity target = scene.FindEntityByUUID(*item);
			if (!target || !ContainsTransformedPoint(layout, *item, mousePoint))
				continue;
			if (!IsRaycastTarget(scene, target))
				continue;

			// The first graphic in reverse render order owns the pointer. Bubble the
			// hit to an interactable ancestor button; a non-button overlay still
			// consumes the pointer and deliberately blocks buttons underneath.
			pointerHandled = true;
			pointerTarget = target.GetUUID();
			for (Entity current = target; current; current = scene.GetParent(current))
			{
				auto button = std::find_if(buttons.begin(), buttons.end(),
					[current](const Candidate& candidate)
					{ return candidate.Value == current; });
				if (button != buttons.end())
				{
					hovered = &*button;
					break;
				}
			}
			break;
		}
		if (hovered)
			hovered->Value.GetComponent<UIButton>().RuntimeHovered = true;
		// Hover only updates visual state. Gameplay is captured for the current
		// frame only when the UI actually consumes a pointer action, navigation,
		// or submit; a stationary cursor over a HUD must not suppress WASD.
		const bool hadPressed = std::any_of(buttons.begin(), buttons.end(),
			[](const Candidate& item)
			{ return item.Value.GetComponent<UIButton>().RuntimePressed; });
		if (input.MousePressed)
		{
			if (pointerHandled && pointerTarget)
			{
				s_PointerCaptureScene = &scene;
				s_PointerCaptureTarget = pointerTarget;

				// Interactive UIMapView click -> World/Target hit test & RuntimeBatchCommand enqueue
				Entity mapTarget = scene.FindEntityByUUID(*pointerTarget);
				if (mapTarget && mapTarget.HasComponent<UIMapViewComponent>()
					&& mapTarget.GetComponent<UIMapViewComponent>().Enabled)
				{
					auto rectIt = layout.Rectangles.find(*pointerTarget);
					auto trIt = layout.Transforms.find(*pointerTarget);
					auto clipIt = layout.ClipRegions.find(*pointerTarget);
					if (rectIt != layout.Rectangles.end() && trIt != layout.Transforms.end()
						&& clipIt != layout.ClipRegions.end())
					{
						glm::mat4 inv(1.0f);
						glm::vec2 localPt(0.0f);
						if (InvertUITransform(trIt->second, inv) && TransformUIPosition(inv, mousePoint, localPt))
						{
							auto& mapView = mapTarget.GetComponent<UIMapViewComponent>();
							UIMapViewConfig cfg{};
							std::vector<UIMapTrackedMarker> tracked;
							BuildUIMapViewState(scene, mapTarget, mapView, rectIt->second, clipIt->second, cfg, tracked);
							const auto projected = UIMapSystem::ProjectMarkers(cfg, tracked);
							const glm::vec2 widgetLocal(localPt.x - rectIt->second.X, localPt.y - rectIt->second.Y);
							glm::vec2 clickedWorld(0.0f);
							uint64_t hitTargetId = 0;
							if (UIMapSystem::HitTestMap(cfg, projected, widgetLocal, mapView.MarkerHitRadius, clickedWorld, hitTargetId))
							{
								mapView.LastClickedWorldPos = clickedWorld;
								mapView.LastClickedTargetId = hitTargetId;
								++mapView.ClickSerial;
								RuntimeBatchCommand cmd{};
								cmd.CommandType = hitTargetId != 0 ? 101u : 100u;
								cmd.TargetInstanceId = hitTargetId;
								cmd.TargetGeneration = 0;
								cmd.SequenceId = mapView.ClickSerial;
								cmd.Param0 = clickedWorld.x;
								cmd.Param1 = clickedWorld.y;
								if (!RuntimeBatchService::Get().Commands().Enqueue(cmd))
									TC_Core_Warn("Map click command queue full");
							}
						}
					}
				}
			}
			else
				ClearPointerCapture();
		}
		else if (!input.MouseHeld && !input.MouseReleased)
		{
			// Recover cleanly if focus loss prevented a release transition.
			ClearPointerCapture();
		}
		bool validPointerCapture = false;
		if (s_PointerCaptureScene == &scene && s_PointerCaptureTarget)
		{
			Entity captured = scene.FindEntityByUUID(*s_PointerCaptureTarget);
			validPointerCapture = captured && scene.IsActiveInHierarchy(captured)
				&& IsRaycastTarget(scene, captured);
			if (!validPointerCapture)
				ClearPointerCapture();
		}
		bool handledInteraction = extended.Handled || (input.MousePressed && pointerHandled)
			|| (input.MouseHeld && (validPointerCapture || hadPressed));

		if (input.MousePressed && hovered)
		{
			for (Candidate& item : buttons)
				item.Value.GetComponent<UIButton>().RuntimeFocused = false;
			auto& button = hovered->Value.GetComponent<UIButton>();
			button.RuntimeFocused = true;
			button.RuntimePressed = true;
			focused = std::find_if(buttons.begin(), buttons.end(),
				[hovered](const Candidate& item) { return item.Value == hovered->Value; });
		}
		if (input.MouseReleased)
		{
			handledInteraction = handledInteraction || pointerHandled || hadPressed
				|| validPointerCapture;
			for (Candidate& item : buttons)
			{
				auto& button = item.Value.GetComponent<UIButton>();
				if (button.RuntimePressed && hovered && item.Value == hovered->Value)
				{
					button.RuntimeClickedThisFrame = true;
					++button.RuntimeClickSerial;
				}
				button.RuntimePressed = false;
			}
			ClearPointerCapture();
		}

		struct ControlState
		{
			uint32_t Ownership;
			bool Pressed;
			bool Held;
			bool Released;
		};
		const std::array<ControlState, 6> controls = {{
			{ KeyboardMoveNextOwner, input.KeyboardMoveNext,
				input.KeyboardMoveNextHeld, input.KeyboardMoveNextReleased },
			{ KeyboardMovePreviousOwner, input.KeyboardMovePrevious,
				input.KeyboardMovePreviousHeld, input.KeyboardMovePreviousReleased },
			{ KeyboardSubmitOwner, input.KeyboardSubmit,
				input.KeyboardSubmitHeld, input.KeyboardSubmitReleased },
			{ GamepadMoveNextOwner, input.GamepadMoveNext,
				input.GamepadMoveNextHeld, input.GamepadMoveNextReleased },
			{ GamepadMovePreviousOwner, input.GamepadMovePrevious,
				input.GamepadMovePreviousHeld, input.GamepadMovePreviousReleased },
			{ GamepadSubmitOwner, input.GamepadSubmit,
				input.GamepadSubmitHeld, input.GamepadSubmitReleased }
		}};
		bool ownedControlHandled = false;
		for (const ControlState& control : controls)
		{
			if ((s_ControlOwnership & control.Ownership) == 0)
				continue;
			if (!control.Pressed && !control.Held && !control.Released)
				s_ControlOwnership &= ~control.Ownership;
			else
				ownedControlHandled = true;
		}
		NormalizeControlOwnership();
		handledInteraction = handledInteraction || ownedControlHandled;

		uint32_t pressedOwnership = 0;
		const bool moveNext = input.KeyboardMoveNext || input.GamepadMoveNext;
		const bool movePrevious = input.KeyboardMovePrevious
			|| input.GamepadMovePrevious;
		if ((moveNext || movePrevious) && focused != buttons.end())
		{
			handledInteraction = true;
			if (input.KeyboardMoveNext)
				pressedOwnership |= KeyboardMoveNextOwner;
			if (input.KeyboardMovePrevious)
				pressedOwnership |= KeyboardMovePreviousOwner;
			if (input.GamepadMoveNext)
				pressedOwnership |= GamepadMoveNextOwner;
			if (input.GamepadMovePrevious)
				pressedOwnership |= GamepadMovePreviousOwner;
			size_t index = static_cast<size_t>(std::distance(buttons.begin(), focused));
			if (moveNext)
				index = index + 1 < buttons.size() ? index + 1
					: eventSystem->WrapNavigation ? 0 : index;
			else
				index = index > 0 ? index - 1
					: eventSystem->WrapNavigation ? buttons.size() - 1 : index;
			for (Candidate& item : buttons)
				item.Value.GetComponent<UIButton>().RuntimeFocused = false;
			buttons[index].Value.GetComponent<UIButton>().RuntimeFocused = true;
			focused = buttons.begin() + static_cast<std::ptrdiff_t>(index);
		}
		const bool submit = input.KeyboardSubmit || input.GamepadSubmit;
		if (submit && focused != buttons.end())
		{
			handledInteraction = true;
			if (input.KeyboardSubmit)
				pressedOwnership |= KeyboardSubmitOwner;
			if (input.GamepadSubmit)
				pressedOwnership |= GamepadSubmitOwner;
			auto& button = focused->Value.GetComponent<UIButton>();
			button.RuntimeClickedThisFrame = true;
			++button.RuntimeClickSerial;
		}
		if (pressedOwnership != 0 && focused != buttons.end())
		{
			s_ControlOwnership |= pressedOwnership;
			s_ControlOwnershipScene = &scene;
		}
		PublishDisplayGameplayInputCapture(scene,
			eventSystem->ConsumeGameplayInput && handledInteraction);
		for (const ControlState& control : controls)
		{
			if ((s_ControlOwnership & control.Ownership) != 0
				&& control.Released && !control.Held)
				s_ControlOwnership &= ~control.Ownership;
		}
		NormalizeControlOwnership();

		// Persistent callbacks are dispatched after all focus/click state for this
		// UI frame is committed and before Scene invokes the normal OnUpdate phase.
		// Copy listeners first because a callback may destroy its own Button or any
		// later target through the managed deferred-command transaction.
		struct PendingButtonClick
		{
			UUID Button;
			std::vector<UIButtonOnClickListener> Listeners;
		};
		std::vector<PendingButtonClick> pendingClicks;
		for (const Candidate& item : buttons)
		{
			if (!item.Value || !item.Value.HasComponent<UIButton>())
				continue;
			const UIButton& button = item.Value.GetComponent<UIButton>();
			if (button.RuntimeClickedThisFrame && !button.OnClick.empty())
				pendingClicks.push_back({ item.Value.GetUUID(), button.OnClick });
		}
		for (const PendingButtonClick& click : pendingClicks)
		{
			for (const UIButtonOnClickListener& listener : click.Listeners)
			{
				const bool assigned = static_cast<uint64_t>(listener.TargetEntity) != 0
					&& static_cast<uint64_t>(listener.TargetAttachmentID) != 0
					&& static_cast<uint64_t>(listener.ScriptAsset) != 0
					&& !listener.MethodName.empty();
				if (!listener.Enabled || !assigned)
					continue;
				const Scripting::ScriptStatus status =
					Scripting::ScriptEngine::Get().InvokeMethod(scene,
						listener.TargetEntity, listener.TargetAttachmentID,
						static_cast<uint64_t>(listener.ScriptAsset),
						listener.MethodName);
				if (status != Scripting::ScriptStatus::Success)
				{
					TC_Core_Warn("UIButton {0} OnClick listener {1} failed with status {2}",
						static_cast<uint64_t>(click.Button), listener.MethodName,
						static_cast<int32_t>(status));
				}
			}
		}
	}

	void RuntimeUISystem::UpdateWithInput(Scene& scene, uint32_t viewportWidth,
		uint32_t viewportHeight, float dpi, const RuntimeUIInputFrame& input)
	{
		UpdateWithInput(scene, scene.m_Registry, viewportWidth, viewportHeight,
			dpi, input);
	}

	void RuntimeUISystem::RenderWorldText(Scene& scene, entt::registry& registry,
		RuntimeUIVisibilityMode visibility)
	{
		for (const entt::entity value : registry.view<Transform, TextRenderer>())
		{
			Entity entity(value, &scene);
			auto& text = registry.get<TextRenderer>(value);
			if (!text.Enabled || text.Text.empty()
				|| !IsVisible(scene, entity, visibility)
				|| !Finite(text.FontSize) || text.FontSize <= 0.0f)
				continue;
			const RichTextMarkup markup = ParseRichTextColorTags(text.Text,
				text.Color);
			Ref<RuntimeFont> font = FontManager::Get().Load(text.Font, markup.Visible,
				text.FallbackFont, text.EmojiFont);
			if (!font || !font->GetTexture())
				continue;
			const TextLayoutResult layout = TextLayoutEngine::Build(font->GetAtlas(),
				markup.Visible, text.FontSize, std::max(0.0f, text.MaxWidth),
				text.Alignment, text.LineSpacing);
			const glm::mat4 world = scene.GetRuntimeRenderTransform(entity.GetUUID());
			for (const TextGlyphQuad& glyph : layout.Glyphs)
			{
				const glm::mat4 local = glm::translate(glm::mat4(1.0f), {
					glyph.Rect.X + glyph.Rect.Width * 0.5f,
					glyph.Rect.Y + glyph.Rect.Height * 0.5f, 0.0f })
					* glm::scale(glm::mat4(1.0f), {
						glyph.Rect.Width, glyph.Rect.Height, 1.0f });
				Renderer2D::DrawTexturedQuadRegion(world * local,
					font->GetTexture(), glyph.UVMin, glyph.UVMax,
					RichTextColorAt(markup, glyph.SourceBegin, text.Color),
					static_cast<int>(value));
			}
		}
	}

	void RuntimeUISystem::RenderWorldText(Scene& scene,
		RuntimeUIVisibilityMode visibility)
	{
		RenderWorldText(scene, scene.m_Registry, visibility);
	}

	void RuntimeUISystem::RenderScreen(Scene& scene, entt::registry& registry,
		uint32_t viewportWidth, uint32_t viewportHeight, float dpi,
		RuntimeUIVisibilityMode visibility)
	{
		if (viewportWidth == 0 || viewportHeight == 0)
			return;
		const auto layoutSnapshot = AcquireLayout(scene, registry,
			viewportWidth, viewportHeight, dpi, visibility);
		const auto& layout = *layoutSnapshot;
		RenderUILayout(scene, layout, visibility,
			glm::ortho(0.0f, static_cast<float>(viewportWidth), 0.0f,
				static_cast<float>(viewportHeight), -1.0f, 1.0f));
	}

	void RuntimeUISystem::RenderScreen(Scene& scene, uint32_t viewportWidth,
		uint32_t viewportHeight, float dpi, RuntimeUIVisibilityMode visibility)
	{
		RenderScreen(scene, scene.m_Registry, viewportWidth, viewportHeight, dpi,
			visibility);
	}

	void RuntimeUISystem::RenderEditorCanvas(Scene& scene,
		entt::registry& registry, const glm::mat4& editorViewProjection,
		RuntimeUIVisibilityMode visibility)
	{
		const RuntimeUILayoutSnapshot layout = BuildEditorLayout(scene, registry,
			visibility);
		RenderUILayout(scene, layout, visibility, editorViewProjection);
	}

	void RuntimeUISystem::RenderEditorCanvas(Scene& scene,
		const glm::mat4& editorViewProjection,
		RuntimeUIVisibilityMode visibility)
	{
		RenderEditorCanvas(scene, scene.m_Registry, editorViewProjection,
			visibility);
	}


	std::string RuntimeUISystem::ResolveText(Scene& scene, Entity entity)
	{
		if (!entity) return {};
		const std::string fallback = entity.HasComponent<UIText>() ? entity.GetComponent<UIText>().Text : std::string{};
		if (!entity.HasComponent<UILocalizedText>() || !entity.GetComponent<UILocalizedText>().Enabled) return fallback;
		const auto& key = entity.GetComponent<UILocalizedText>().Key;
		auto* localization = FindScope<UILocalization>(scene, entity);
		if (!localization || key.empty()) return fallback;
		if (localization->RuntimeTableSource != localization->Table)
		{
			localization->RuntimeTranslations.clear();
			localization->RuntimeTableSource = localization->Table;
			try
			{
				if (localization->Table.size() <= 65536)
				{
					const auto table = YAML::Load(localization->Table);
					if (table.IsMap())
						for (const auto& locale : table)
							if (locale.first.IsScalar() && locale.second.IsMap())
								for (const auto& entry : locale.second)
									if (entry.first.IsScalar() && entry.second.IsScalar())
										localization->RuntimeTranslations[locale.first.as<std::string>()][entry.first.as<std::string>()] = entry.second.as<std::string>();
				}
			}
			catch (const std::exception&) { localization->RuntimeTranslations.clear(); }
		}
        YAML::Node parameters;
        try {
            if (entity.HasComponent<UILocalizedText>()) {
                const auto& value = entity.GetComponent<UILocalizedText>().Parameters;
                if (value.size() > 65536) return fallback;
                parameters = YAML::Load(value);
                if (!parameters.IsMap() || parameters.size() > 64) return fallback;
            }
            for (const auto& locale : { localization->Locale, localization->FallbackLocale }) {
                const auto language = localization->RuntimeTranslations.find(locale);
                if (language == localization->RuntimeTranslations.end()) continue;
                auto translated = language->second.end();
                if (parameters.IsMap() && parameters["count"]) {
                    const auto category = UnicodeText::PluralCategory(locale, parameters["count"].as<double>());
                    translated = language->second.find(key + "." + category);
                    if (translated == language->second.end()) translated = language->second.find(key + ".other");
                }
                if (translated == language->second.end()) translated = language->second.find(key);
                if (translated == language->second.end()) continue;
                const std::string& pattern = translated->second;
                std::string result;
                for (size_t offset = 0; offset < pattern.size();) {
                    if (pattern.compare(offset, 2, "{{") == 0) { result += '{'; offset += 2; continue; }
                    if (pattern[offset] != '{') { result += pattern[offset++]; continue; }
                    const auto end = pattern.find('}', offset + 1);
                    if (end == std::string::npos) return fallback;
                    std::string name = pattern.substr(offset + 1, end - offset - 1);
                    const bool number = name.ends_with(":number");
                    if (number) name.resize(name.size() - 7);
                    if (!parameters.IsMap() || !parameters[name] || !parameters[name].IsScalar()) return fallback;
                    result += number ? UnicodeText::FormatNumber(locale, parameters[name].as<double>()) : parameters[name].as<std::string>();
                    if (result.size() > 65536) return fallback;
                    offset = end + 1;
                }
                return result;
            }
        } catch (const std::exception&) { return fallback; }

		return fallback;
	}

	bool RuntimeUISystem::SetSliderValue(Entity entity, float value)
	{
		if (!entity || !entity.HasComponent<UISlider>() || !Finite(value)) return false;
		auto& slider = entity.GetComponent<UISlider>();
		if (!Finite(slider.Minimum) || !Finite(slider.Maximum) || slider.Maximum < slider.Minimum) return false;
		value = std::clamp(value, slider.Minimum, slider.Maximum);
		if (slider.WholeNumbers) value = std::round(value);
		else if (Finite(slider.Step) && slider.Step > 0.0f)
			value = slider.Minimum + std::round((value - slider.Minimum) / slider.Step) * slider.Step;
		value = std::clamp(value, slider.Minimum, slider.Maximum);
		if (slider.Value != value) { slider.Value = value; ++slider.RuntimeChangeSerial; }
		return true;
	}

	bool RuntimeUISystem::IsGameplayInputCaptured()
	{
		return s_GameplayInputCaptured.load(std::memory_order_acquire);
	}

	bool RuntimeUISystem::WasButtonClicked(Entity entity)
	{
		return entity && entity.HasComponent<UIButton>()
			&& entity.GetComponent<UIButton>().RuntimeClickedThisFrame;
	}

	uint64_t RuntimeUISystem::GetButtonClickSerial(Entity entity)
	{
		return entity && entity.HasComponent<UIButton>()
			? entity.GetComponent<UIButton>().RuntimeClickSerial : 0;
	}

	bool RuntimeUISystem::FocusButton(Scene& scene, entt::registry& registry,
		Entity entity)
	{
		if (!entity || !entity.HasComponent<UIButton>())
			return false;
		auto& target = entity.GetComponent<UIButton>();
		if (!target.Enabled || !target.Interactable || !IsCanvasGroupInteractable(scene, entity) || !scene.IsActiveInHierarchy(entity))
			return false;
		for (const entt::entity value : registry.view<UIButton>())
			registry.get<UIButton>(value).RuntimeFocused = value == static_cast<entt::entity>(entity);
		return true;
	}

	bool RuntimeUISystem::FocusButton(Scene& scene, Entity entity)
	{
		return FocusButton(scene, scene.m_Registry, entity);
	}

	std::vector<UIImageGeometry> RuntimeUISystem::BuildSlicedImageGeometry(
		const UIRect& rectangle, float sourceWidth, float sourceHeight,
		const glm::vec2& uvMin, const glm::vec2& uvMax,
		const glm::vec4& borderLBRT, bool fillCenter)
	{
		std::vector<UIImageGeometry> patches;
		if (rectangle.IsEmpty() || sourceWidth <= 1.0e-5f || sourceHeight <= 1.0e-5f)
			return patches;

		float left = std::max(0.0f, borderLBRT.x);
		float bottom = std::max(0.0f, borderLBRT.y);
		float right = std::max(0.0f, borderLBRT.z);
		float top = std::max(0.0f, borderLBRT.w);

		const float srcBorderH = left + right;
		const float srcBorderV = bottom + top;
		if (srcBorderH > sourceWidth && srcBorderH > 1.0e-5f)
		{
			const float s = sourceWidth / srcBorderH;
			left *= s; right *= s;
		}
		if (srcBorderV > sourceHeight && srcBorderV > 1.0e-5f)
		{
			const float s = sourceHeight / srcBorderV;
			bottom *= s; top *= s;
		}

		float dstLeft = left, dstRight = right, dstBottom = bottom, dstTop = top;
		const float dstScaleX = (dstLeft + dstRight) > rectangle.Width && (dstLeft + dstRight) > 1.0e-5f
			? rectangle.Width / (dstLeft + dstRight) : 1.0f;
		const float dstScaleY = (dstBottom + dstTop) > rectangle.Height && (dstBottom + dstTop) > 1.0e-5f
			? rectangle.Height / (dstBottom + dstTop) : 1.0f;
		const float uniformScale = std::min(dstScaleX, dstScaleY);
		dstLeft *= uniformScale;
		dstRight *= uniformScale;
		dstBottom *= uniformScale;
		dstTop *= uniformScale;

		const float xs[4] = { rectangle.X, rectangle.X + dstLeft, rectangle.X + rectangle.Width - dstRight, rectangle.X + rectangle.Width };
		const float ys[4] = { rectangle.Y, rectangle.Y + dstBottom, rectangle.Y + rectangle.Height - dstTop, rectangle.Y + rectangle.Height };

		const float uSpan = uvMax.x - uvMin.x;
		const float vSpan = uvMax.y - uvMin.y;
		const float us[4] = {
			uvMin.x,
			uvMin.x + uSpan * (left / sourceWidth),
			uvMax.x - uSpan * (right / sourceWidth),
			uvMax.x
		};
		const float vs[4] = {
			uvMin.y,
			uvMin.y + vSpan * (bottom / sourceHeight),
			uvMax.y - vSpan * (top / sourceHeight),
			uvMax.y
		};

		patches.reserve(9);
		for (int row = 0; row < 3; ++row)
		{
			for (int col = 0; col < 3; ++col)
			{
				if (!fillCenter && row == 1 && col == 1)
					continue;
				const float w = xs[col + 1] - xs[col];
				const float h = ys[row + 1] - ys[row];
				if (w <= 1.0e-4f || h <= 1.0e-4f)
					continue;
				patches.push_back({
					{ xs[col], ys[row], w, h },
					{ us[col], vs[row] },
					{ us[col + 1], vs[row + 1] }
				});
			}
		}
		return patches;
	}

	std::string RuntimeUISystem::HitTestRichTextLink(const RichTextMarkup& markup,
		const TextLayoutResult& layout, const glm::vec2& origin,
		const glm::vec2& point)
	{
		for (const TextGlyphQuad& glyph : layout.Glyphs)
		{
			const UIRect rect{ origin.x + glyph.Rect.X, origin.y + glyph.Rect.Y,
				glyph.Rect.Width, glyph.Rect.Height };
			if (!rect.Contains(point))
				continue;
			const RichTextStyleSpan style = RichTextStyleAt(markup, glyph.SourceBegin, glm::vec4(1.0f));
			if (!style.LinkId.empty())
				return style.LinkId;
		}
		return {};
	}

	UUID RuntimeUISystem::FindSpatialNavigationTarget(const RuntimeUILayoutSnapshot& layout,
		Scene& scene, UUID currentId, UINavigationDirection direction,
		const std::vector<Entity>& candidates)
	{
		Entity current = scene.FindEntityByUUID(currentId);
		if (current && current.HasComponent<UIButton>())
		{
			const auto& btn = current.GetComponent<UIButton>();
			UUID explicitId = UUID(0);
			switch (direction)
			{
				case UINavigationDirection::Up: explicitId = btn.NavUp; break;
				case UINavigationDirection::Down: explicitId = btn.NavDown; break;
				case UINavigationDirection::Left: explicitId = btn.NavLeft; break;
				case UINavigationDirection::Right: explicitId = btn.NavRight; break;
			}
			if (static_cast<uint64_t>(explicitId) != 0)
			{
				Entity target = scene.FindEntityByUUID(explicitId);
				if (target && CanFocus(scene, target))
					return explicitId;
			}
		}

		auto curIt = layout.Rectangles.find(currentId);
		if (curIt == layout.Rectangles.end())
			return UUID(0);
		const glm::vec2 curCenter(curIt->second.X + curIt->second.Width * 0.5f,
			curIt->second.Y + curIt->second.Height * 0.5f);
		glm::vec2 dirVec(0.0f);
		switch (direction)
		{
			case UINavigationDirection::Up: dirVec = { 0.0f, 1.0f }; break;
			case UINavigationDirection::Down: dirVec = { 0.0f, -1.0f }; break;
			case UINavigationDirection::Left: dirVec = { -1.0f, 0.0f }; break;
			case UINavigationDirection::Right: dirVec = { 1.0f, 0.0f }; break;
		}

		UUID bestId(0);
		float bestScore = std::numeric_limits<float>::infinity();
		for (Entity cand : candidates)
		{
			const UUID cid = cand.GetUUID();
			if (cid == currentId) continue;
			auto it = layout.Rectangles.find(cid);
			if (it == layout.Rectangles.end()) continue;
			const glm::vec2 cCenter(it->second.X + it->second.Width * 0.5f,
				it->second.Y + it->second.Height * 0.5f);
			const glm::vec2 delta = cCenter - curCenter;
			const float primary = glm::dot(delta, dirVec);
			if (primary <= 1.0e-3f)
				continue;
			const float dist = glm::length(delta);
			const float perp = std::sqrt(std::max(0.0f, dist * dist - primary * primary));
			const float score = primary + perp * 2.5f;
			if (score < bestScore)
			{
				bestScore = score;
				bestId = cid;
			}
		}
		return bestId;
	}

	namespace {
		struct ModalFocusEntry
		{
			UUID ModalRoot{ 0 };
			UUID SavedFocus{ 0 };
		};
		std::unordered_map<const Scene*, std::vector<ModalFocusEntry>> s_ModalFocusStacks;
	}

	void RuntimeUISystem::PushModalFocusScope(Scene& scene, UUID modalRootId)
	{
		UUID savedFocus(0);
		auto& reg = scene.GetRegistry();
		for (auto e : reg.view<UIButton>())
			if (reg.get<UIButton>(e).RuntimeFocused) { savedFocus = Entity(e, &scene).GetUUID(); break; }
		if (static_cast<uint64_t>(savedFocus) == 0)
		{
			for (auto e : reg.view<UISlider>())
				if (reg.get<UISlider>(e).RuntimeFocused) { savedFocus = Entity(e, &scene).GetUUID(); break; }
		}
		s_ModalFocusStacks[&scene].push_back({ modalRootId, savedFocus });

		Entity root = scene.FindEntityByUUID(modalRootId);
		if (root)
		{
			std::vector<UUID> queue = { modalRootId };
			for (size_t i = 0; i < queue.size(); ++i)
			{
				Entity cur = scene.FindEntityByUUID(queue[i]);
				if (!cur) continue;
				if (CanFocus(scene, cur))
				{
					FocusButton(scene, cur);
					return;
				}
				for (UUID c : scene.GetChildrenUUIDs(cur))
					queue.push_back(c);
			}
		}
	}

	void RuntimeUISystem::PopModalFocusScope(Scene& scene)
	{
		auto it = s_ModalFocusStacks.find(&scene);
		if (it == s_ModalFocusStacks.end() || it->second.empty())
			return;
		const ModalFocusEntry top = it->second.back();
		it->second.pop_back();
		if (static_cast<uint64_t>(top.SavedFocus) != 0)
		{
			Entity prev = scene.FindEntityByUUID(top.SavedFocus);
			if (prev && CanFocus(scene, prev))
				FocusButton(scene, prev);
		}
	}

	glm::mat4 RuntimeUISystem::BuildWorldCanvasTransform(Scene& scene, Entity canvasEntity,
		const Canvas& canvas)
	{
		const float ppu = std::max(1.0f, canvas.WorldPixelsPerUnit);
		const float invScale = 1.0f / ppu;
		const glm::vec2 refRes = glm::max(glm::vec2(1.0f), canvas.ReferenceResolution);
		const glm::mat4 world = scene.GetRuntimeRenderTransform(canvasEntity.GetUUID());
		return world
			* glm::scale(glm::mat4(1.0f), glm::vec3(invScale, invScale, invScale))
			* glm::translate(glm::mat4(1.0f), glm::vec3(-refRes.x * 0.5f, -refRes.y * 0.5f, 0.0f));
	}

	WorldCanvasHit RuntimeUISystem::RaycastWorldCanvas(Scene& scene, Entity canvasEntity,
		const glm::vec3& rayOrigin, const glm::vec3& rayDirection,
		float maxOcclusionDistance, RuntimeUIVisibilityMode visibility)
	{
		WorldCanvasHit hit;
		if (!canvasEntity || !canvasEntity.HasComponent<Canvas>())
			return hit;
		const Canvas& canvas = canvasEntity.GetComponent<Canvas>();
		if (!canvas.Enabled || canvas.RenderMode != CanvasRenderMode::WorldSpace)
			return hit;

		const float dirLen = glm::length(rayDirection);
		if (dirLen <= 1.0e-6f)
			return hit;
		const glm::vec3 dir = rayDirection / dirLen;

		const glm::mat4 canvasToWorld = BuildWorldCanvasTransform(scene, canvasEntity, canvas);
		const float det = glm::determinant(canvasToWorld);
		if (!std::isfinite(det) || std::abs(det) <= 1.0e-10f)
			return hit;
		const glm::mat4 worldToCanvas = glm::inverse(canvasToWorld);

		const glm::vec3 localOrigin = glm::vec3(worldToCanvas * glm::vec4(rayOrigin, 1.0f));
		const glm::vec3 localDir = glm::vec3(worldToCanvas * glm::vec4(dir, 0.0f));
		if (std::abs(localDir.z) <= 1.0e-6f)
			return hit;

		const float t = -localOrigin.z / localDir.z;
		if (t < 0.0f)
			return hit;
		const glm::vec3 worldHitPoint = rayOrigin + dir * t;
		const float worldDist = glm::length(worldHitPoint - rayOrigin);
		if (canvas.DepthTest && worldDist > maxOcclusionDistance)
			return hit;

		const glm::vec2 canvasPt(localOrigin.x + localDir.x * t, localOrigin.y + localDir.y * t);
		const glm::vec2 refRes = glm::max(glm::vec2(1.0f), canvas.ReferenceResolution);
		if (canvasPt.x < 0.0f || canvasPt.y < 0.0f || canvasPt.x > refRes.x || canvasPt.y > refRes.y)
			return hit;

		RuntimeUILayoutSnapshot snapshot;
		snapshot.ViewportWidth = static_cast<uint32_t>(refRes.x);
		snapshot.ViewportHeight = static_cast<uint32_t>(refRes.y);
		snapshot.DPI = canvas.ReferenceDPI;
		const UIRect rootRect{ 0.0f, 0.0f, refRes.x, refRes.y };
		LayoutBuilder builder{ scene, scene.GetRegistry(), snapshot, visibility, false };
		builder.Visited.emplace(static_cast<uint64_t>(canvasEntity.GetUUID()));
		snapshot.Rectangles[canvasEntity.GetUUID()] = rootRect;
		snapshot.Clips[canvasEntity.GetUUID()] = rootRect;
		snapshot.Scales[canvasEntity.GetUUID()] = 1.0f;
		snapshot.Transforms[canvasEntity.GetUUID()] = glm::mat4(1.0f);
		const std::vector<RuntimeUIClipRegion> rootClip = { { rootRect, glm::mat4(1.0f) } };
		snapshot.ClipRegions[canvasEntity.GetUUID()] = rootClip;
		snapshot.RenderOrder.push_back(canvasEntity.GetUUID());
		builder.LayoutChildren(canvasEntity, rootRect, rootRect, 1.0f, glm::mat4(1.0f), rootClip);

		hit.Hit = true;
		hit.CanvasEntity = canvasEntity.GetUUID();
		hit.CanvasLocalPoint = canvasPt;
		hit.Distance = worldDist;
		for (auto it = snapshot.RenderOrder.rbegin(); it != snapshot.RenderOrder.rend(); ++it)
		{
			Entity elem = scene.FindEntityByUUID(*it);
			if (elem && elem != canvasEntity && IsRaycastTarget(scene, elem)
				&& ContainsTransformedPoint(snapshot, *it, canvasPt))
			{
				hit.HitElement = *it;
				break;
			}
		}
		return hit;
	}

	void RuntimeUISystem::RenderWorldCanvases(Scene& scene, const glm::mat4& viewProjection,
		RuntimeUIVisibilityMode visibility)
	{
		auto& registry = scene.GetRegistry();
		for (const entt::entity value : registry.view<Canvas, ID>())
		{
			Entity entity(value, &scene);
			const Canvas& canvas = registry.get<Canvas>(value);
			if (!canvas.Enabled || canvas.RenderMode != CanvasRenderMode::WorldSpace
				|| !IsVisible(scene, entity, visibility))
				continue;

			const glm::vec2 refRes = glm::max(glm::vec2(1.0f), canvas.ReferenceResolution);
			RuntimeUILayoutSnapshot snapshot;
			snapshot.ViewportWidth = static_cast<uint32_t>(refRes.x);
			snapshot.ViewportHeight = static_cast<uint32_t>(refRes.y);
			snapshot.DPI = canvas.ReferenceDPI;
			const UIRect rootRect{ 0.0f, 0.0f, refRes.x, refRes.y };
			LayoutBuilder builder{ scene, registry, snapshot, visibility, false };
			builder.Visited.emplace(static_cast<uint64_t>(entity.GetUUID()));
			snapshot.Rectangles[entity.GetUUID()] = rootRect;
			snapshot.Clips[entity.GetUUID()] = rootRect;
			snapshot.Scales[entity.GetUUID()] = 1.0f;
			snapshot.Transforms[entity.GetUUID()] = glm::mat4(1.0f);
			const std::vector<RuntimeUIClipRegion> rootClip = { { rootRect, glm::mat4(1.0f) } };
			snapshot.ClipRegions[entity.GetUUID()] = rootClip;
			snapshot.RenderOrder.push_back(entity.GetUUID());
			builder.LayoutChildren(entity, rootRect, rootRect, 1.0f, glm::mat4(1.0f), rootClip);

			const glm::mat4 worldMvp = viewProjection * BuildWorldCanvasTransform(scene, entity, canvas);
			RenderCommand::SetDepthTest(canvas.DepthTest);
			RenderUILayout(scene, snapshot, visibility, worldMvp);
		}
	}

}
