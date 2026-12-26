#pragma once

#include "TomCat/Core/RuntimeBatchBuffer.h"
#include "TomCat/Scene/Components.h"

#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace TomCat {

	enum class MapProjectionPlane : uint8_t
	{
		XZ = 0, // 3D world top-down
		XY = 1  // 2D world
	};

	enum class MapCalibrationMode : uint8_t
	{
		TwoPointAxisAligned = 0,
		ThreePointAffine = 1
	};

	struct MapAnchorPair
	{
		glm::vec2 WorldPlane{ 0.0f };
		glm::vec2 MapUV{ 0.0f };
	};

	// Bidirectional World <-> Map UV calibration (v1.2 Ch.05 & v1.1 Ch.07).
	// Retains last valid calibration when given degenerate or near-collinear anchors.
	class MapCalibration final
	{
	public:
		bool ConfigureTwoPoint(const MapAnchorPair& a, const MapAnchorPair& b, std::string& outError);
		bool ConfigureThreePoint(const MapAnchorPair& p0, const MapAnchorPair& p1, const MapAnchorPair& p2, std::string& outError);

		[[nodiscard]] bool IsValid() const noexcept { return m_Valid; }
		[[nodiscard]] uint32_t GetVersion() const noexcept { return m_Version; }
		[[nodiscard]] MapCalibrationMode GetMode() const noexcept { return m_Mode; }

		[[nodiscard]] glm::vec2 WorldToUV(const glm::vec2& worldPlane) const noexcept;
		[[nodiscard]] glm::vec2 UVToWorld(const glm::vec2& uv) const noexcept;

	private:
		bool m_Valid = false;
		uint32_t m_Version = 0;
		MapCalibrationMode m_Mode = MapCalibrationMode::TwoPointAxisAligned;
		glm::mat2 m_WorldToUVMat{ 1.0f };
		glm::vec2 m_WorldToUVOffset{ 0.0f };
		glm::mat2 m_UVToWorldMat{ 1.0f };
		glm::vec2 m_UVToWorldOffset{ 0.0f };
	};

	struct UIMapViewConfig
	{
		glm::vec2 WorldCenter{ 0.0f };
		glm::vec2 WidgetCenter{ 100.0f, 100.0f };
		glm::vec2 WidgetSize{ 200.0f, 200.0f };
		float PixelsPerMeter = 1.0f;
		float RotationRadians = 0.0f; // theta: 0 = fixed North, player yaw = player-up
		UIMaskShape MaskShape = UIMaskShape::Circle;
		float CornerRadius = 0.0f;
		float EdgeMargin = 8.0f;
		MapProjectionPlane Plane = MapProjectionPlane::XZ;
		MapCalibration Calibration;
	};

	struct UIMapTrackedMarker
	{
		uint64_t TargetId = 0; // Entity UUID or SceneInstance packed handle
		uint32_t TargetGeneration = 0;
		glm::vec2 WorldPos{ 0.0f };
		float Rotation = 0.0f;
		float IconRadius = 6.0f;
		uint32_t IconId = 0;
		uint32_t ColorRGBA = 0xFFFFFFFFu;
		bool ClampToEdgeWhenOutside = false;
		bool Visible = true;
	};

	struct UIMapProjectedMarker
	{
		uint64_t TargetId = 0;
		uint32_t TargetGeneration = 0;
		glm::vec2 WidgetLocalPos{ 0.0f };
		float Rotation = 0.0f;
		uint32_t IconId = 0;
		uint32_t ColorRGBA = 0xFFFFFFFFu;
		bool ClampedToEdge = false;
	};

	struct UIMapClippedSegment
	{
		glm::vec2 A{ 0.0f };
		glm::vec2 B{ 0.0f };
	};

	// No-camera UI Map projection, culling, route clipping, edge-arrow clamping & hit testing (V4).
	class UIMapSystem final
	{
	public:
		// Forward: x = q + k * R(-theta) * (p - c)
		[[nodiscard]] static glm::vec2 WorldToWidgetLocal(
			const UIMapViewConfig& view,
			const glm::vec2& worldPlane) noexcept;

		// Inverse: p = c + R(theta) * (x - q) / k
		[[nodiscard]] static glm::vec2 WidgetLocalToWorld(
			const UIMapViewConfig& view,
			const glm::vec2& widgetLocal) noexcept;

		// Exact analytical shape containment matching RuntimeUIClipRegion::ContainsLocalPoint.
		[[nodiscard]] static bool IsPointInsideMapMask(
			const UIMapViewConfig& view,
			const glm::vec2& widgetLocal) noexcept;

		// Computes conservative world-space AABB covering the rotated view + margin.
		static void ComputeWorldQueryAABB(
			const UIMapViewConfig& view,
			float extraWorldMargin,
			glm::vec2& outMin,
			glm::vec2& outMax) noexcept;

		// Clips a world-space polyline (e.g. Spline route) into visible widget-local segments
		// using Liang-Barsky clipping (handles segments whose endpoints are both outside the view).
		[[nodiscard]] static std::vector<UIMapClippedSegment> ClipWorldPolylineToView(
			const UIMapViewConfig& view,
			const std::vector<glm::vec2>& worldPoints);

		// Projects & culls markers, clamping tracked off-radius objectives onto the mask edge
		// and preserving their true TargetId/Generation for click hit-testing.
		[[nodiscard]] static std::vector<UIMapProjectedMarker> ProjectMarkers(
			const UIMapViewConfig& view,
			const std::vector<UIMapTrackedMarker>& markers);

		// Hit-tests a click at `widgetLocal`. Rejects clicks outside the map mask (e.g. corners
		// of a circular minimap), hits clamped edge arrows returning their TRUE TargetId, or
		// converts the click back to world-plane coordinates.
		[[nodiscard]] static bool HitTestMap(
			const UIMapViewConfig& view,
			const std::vector<UIMapProjectedMarker>& projectedMarkers,
			const glm::vec2& widgetLocal,
			float markerHitRadius,
			glm::vec2& outWorldPlane,
			uint64_t& outHitTargetId);

		// Extracts contiguous 32-byte MapMarkerSample array and publishes to RuntimeBatchService.
		static void PublishMarkersToRuntimeBatch(
			const std::vector<UIMapTrackedMarker>& markers,
			const glm::vec2& chunkOrigin = glm::vec2(0.0f));
	};

}
