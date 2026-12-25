#include "tcpch.h"
#include "UIMapSystem.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace TomCat {

	namespace {

		glm::vec2 Rotate2D(const glm::vec2& v, float angleRad) noexcept
		{
			const float c = std::cos(angleRad);
			const float s = std::sin(angleRad);
			return { c * v.x - s * v.y, s * v.x + c * v.y };
		}

		// Liang-Barsky segment clipping against [minX, maxX] x [minY, maxY]
		bool ClipSegmentToRect(glm::vec2& a, glm::vec2& b, float minX, float minY, float maxX, float maxY) noexcept
		{
			const glm::vec2 d = b - a;
			float t0 = 0.0f;
			float t1 = 1.0f;
			auto clip = [&](float p, float q) -> bool
			{
				if (std::abs(p) <= 1e-8f)
					return q >= 0.0f;
				const float r = q / p;
				if (p < 0.0f)
				{
					if (r > t1) return false;
					if (r > t0) t0 = r;
				}
				else
				{
					if (r < t0) return false;
					if (r < t1) t1 = r;
				}
				return true;
			};

			if (!clip(-d.x, a.x - minX)) return false;
			if (!clip(d.x, maxX - a.x)) return false;
			if (!clip(-d.y, a.y - minY)) return false;
			if (!clip(d.y, maxY - a.y)) return false;

			const glm::vec2 newA = a + d * t0;
			const glm::vec2 newB = a + d * t1;
			a = newA;
			b = newB;
			return true;
		}

	} // namespace

	bool MapCalibration::ConfigureTwoPoint(const MapAnchorPair& a, const MapAnchorPair& b, std::string& outError)
	{
		outError.clear();
		const glm::vec2 dp = b.WorldPlane - a.WorldPlane;
		const glm::vec2 du = b.MapUV - a.MapUV;
		if (std::abs(dp.x) < 1e-4f || std::abs(dp.y) < 1e-4f ||
			std::abs(du.x) < 1e-5f || std::abs(du.y) < 1e-5f)
		{
			outError = "Two-point map calibration rejected: world or UV axis span is too small.";
			return false;
		}

		const float sx = du.x / dp.x;
		const float sy = du.y / dp.y;
		if (!std::isfinite(sx) || !std::isfinite(sy))
		{
			outError = "Two-point map calibration produced non-finite scale.";
			return false;
		}

		m_WorldToUVMat = glm::mat2(sx, 0.0f, 0.0f, sy);
		m_WorldToUVOffset = a.MapUV - m_WorldToUVMat * a.WorldPlane;
		m_UVToWorldMat = glm::mat2(1.0f / sx, 0.0f, 0.0f, 1.0f / sy);
		m_UVToWorldOffset = a.WorldPlane - m_UVToWorldMat * a.MapUV;
		m_Mode = MapCalibrationMode::TwoPointAxisAligned;
		m_Valid = true;
		++m_Version;
		return true;
	}

	bool MapCalibration::ConfigureThreePoint(
		const MapAnchorPair& p0,
		const MapAnchorPair& p1,
		const MapAnchorPair& p2,
		std::string& outError)
	{
		outError.clear();
		// Columns: P = [p1 - p0, p2 - p0], U = [u1 - u0, u2 - u0]
		const glm::vec2 dp1 = p1.WorldPlane - p0.WorldPlane;
		const glm::vec2 dp2 = p2.WorldPlane - p0.WorldPlane;
		const glm::vec2 du1 = p1.MapUV - p0.MapUV;
		const glm::vec2 du2 = p2.MapUV - p0.MapUV;

		const glm::mat2 P(dp1, dp2);
		const glm::mat2 U(du1, du2);
		const float detP = glm::determinant(P);
		const float detU = glm::determinant(U);

		if (!std::isfinite(detP) || !std::isfinite(detU) ||
			std::abs(detP) < 1e-4f || std::abs(detU) < 1e-7f)
		{
			outError = "Three-point affine calibration rejected: anchor points are near-collinear or degenerate.";
			return false;
		}

		const glm::mat2 A = U * glm::inverse(P);
		const float detA = glm::determinant(A);
		if (!std::isfinite(detA) || std::abs(detA) < 1e-10f)
		{
			outError = "Three-point affine matrix is ill-conditioned.";
			return false;
		}

		const glm::mat2 invA = glm::inverse(A);
		m_WorldToUVMat = A;
		m_WorldToUVOffset = p0.MapUV - A * p0.WorldPlane;
		m_UVToWorldMat = invA;
		m_UVToWorldOffset = p0.WorldPlane - invA * p0.MapUV;
		m_Mode = MapCalibrationMode::ThreePointAffine;
		m_Valid = true;
		++m_Version;
		return true;
	}

	glm::vec2 MapCalibration::WorldToUV(const glm::vec2& worldPlane) const noexcept
	{
		if (!m_Valid)
			return { 0.0f, 0.0f };
		return m_WorldToUVMat * worldPlane + m_WorldToUVOffset;
	}

	glm::vec2 MapCalibration::UVToWorld(const glm::vec2& uv) const noexcept
	{
		if (!m_Valid)
			return { 0.0f, 0.0f };
		return m_UVToWorldMat * uv + m_UVToWorldOffset;
	}

	glm::vec2 UIMapSystem::WorldToWidgetLocal(const UIMapViewConfig& view, const glm::vec2& worldPlane) noexcept
	{
		const glm::vec2 delta = worldPlane - view.WorldCenter;
		const glm::vec2 rotated = Rotate2D(delta, -view.RotationRadians);
		return view.WidgetCenter + rotated * view.PixelsPerMeter;
	}

	glm::vec2 UIMapSystem::WidgetLocalToWorld(const UIMapViewConfig& view, const glm::vec2& widgetLocal) noexcept
	{
		const float invK = std::abs(view.PixelsPerMeter) > 1e-6f ? (1.0f / view.PixelsPerMeter) : 0.0f;
		const glm::vec2 delta = (widgetLocal - view.WidgetCenter) * invK;
		return view.WorldCenter + Rotate2D(delta, view.RotationRadians);
	}

	bool UIMapSystem::IsPointInsideMapMask(const UIMapViewConfig& view, const glm::vec2& widgetLocal) noexcept
	{
		const glm::vec2 half = view.WidgetSize * 0.5f;
		const glm::vec2 d = widgetLocal - view.WidgetCenter;
		if (std::abs(d.x) > half.x || std::abs(d.y) > half.y)
			return false;

		if (view.MaskShape == UIMaskShape::Circle)
		{
			const float rx = std::max(half.x, 1e-5f);
			const float ry = std::max(half.y, 1e-5f);
			const float nx = d.x / rx;
			const float ny = d.y / ry;
			return (nx * nx + ny * ny) <= 1.0f;
		}
		if (view.MaskShape == UIMaskShape::RoundedRect)
		{
			const float r = std::clamp(view.CornerRadius, 0.0f, std::min(half.x, half.y));
			if (r <= 0.0f)
				return true;
			const float qx = std::abs(d.x) - (half.x - r);
			const float qy = std::abs(d.y) - (half.y - r);
			const float ox = std::max(qx, 0.0f);
			const float oy = std::max(qy, 0.0f);
			return (ox * ox + oy * oy) <= (r * r);
		}
		return true;
	}

	void UIMapSystem::ComputeWorldQueryAABB(
		const UIMapViewConfig& view,
		float extraWorldMargin,
		glm::vec2& outMin,
		glm::vec2& outMax) noexcept
	{
		const glm::vec2 half = view.WidgetSize * 0.5f;
		const glm::vec2 corners[4] = {
			view.WidgetCenter + glm::vec2(-half.x, -half.y),
			view.WidgetCenter + glm::vec2( half.x, -half.y),
			view.WidgetCenter + glm::vec2( half.x,  half.y),
			view.WidgetCenter + glm::vec2(-half.x,  half.y)
		};
		outMin = glm::vec2(std::numeric_limits<float>::max());
		outMax = glm::vec2(std::numeric_limits<float>::lowest());
		for (const auto& c : corners)
		{
			const glm::vec2 w = WidgetLocalToWorld(view, c);
			outMin = glm::min(outMin, w);
			outMax = glm::max(outMax, w);
		}
		outMin -= glm::vec2(extraWorldMargin);
		outMax += glm::vec2(extraWorldMargin);
	}

	std::vector<UIMapClippedSegment> UIMapSystem::ClipWorldPolylineToView(
		const UIMapViewConfig& view,
		const std::vector<glm::vec2>& worldPoints)
	{
		std::vector<UIMapClippedSegment> segments;
		if (worldPoints.size() < 2)
			return segments;

		const glm::vec2 half = view.WidgetSize * 0.5f;
		const float minX = view.WidgetCenter.x - half.x;
		const float minY = view.WidgetCenter.y - half.y;
		const float maxX = view.WidgetCenter.x + half.x;
		const float maxY = view.WidgetCenter.y + half.y;

		for (size_t i = 0; i + 1 < worldPoints.size(); ++i)
		{
			glm::vec2 a = WorldToWidgetLocal(view, worldPoints[i]);
			glm::vec2 b = WorldToWidgetLocal(view, worldPoints[i + 1]);
			if (ClipSegmentToRect(a, b, minX, minY, maxX, maxY))
				segments.push_back({ a, b });
		}
		return segments;
	}

	std::vector<UIMapProjectedMarker> UIMapSystem::ProjectMarkers(
		const UIMapViewConfig& view,
		const std::vector<UIMapTrackedMarker>& markers)
	{
		std::vector<UIMapProjectedMarker> projected;
		projected.reserve(markers.size());

		const glm::vec2 half = view.WidgetSize * 0.5f;
		const float circleRadius = std::min(half.x, half.y);

		for (const auto& m : markers)
		{
			if (!m.Visible)
				continue;

			const glm::vec2 local = WorldToWidgetLocal(view, m.WorldPos);
			const bool inside = IsPointInsideMapMask(view, local);

			if (inside)
			{
				projected.push_back({ m.TargetId, m.TargetGeneration, local, m.Rotation - view.RotationRadians,
					m.IconId, m.ColorRGBA, false });
			}
			else if (m.ClampToEdgeWhenOutside)
			{
				const glm::vec2 diff = local - view.WidgetCenter;
				const float dist = glm::length(diff);
				if (dist <= 1e-5f)
					continue;
				const glm::vec2 dir = diff / dist;
				glm::vec2 clamped = local;

				if (view.MaskShape == UIMaskShape::Circle)
				{
					const float r = std::max(0.0f, circleRadius - view.EdgeMargin - m.IconRadius);
					clamped = view.WidgetCenter + dir * r;
				}
				else
				{
					const float maxX = std::max(0.0f, half.x - view.EdgeMargin - m.IconRadius);
					const float maxY = std::max(0.0f, half.y - view.EdgeMargin - m.IconRadius);
					const float tx = std::abs(dir.x) > 1e-6f ? (maxX / std::abs(dir.x)) : std::numeric_limits<float>::max();
					const float ty = std::abs(dir.y) > 1e-6f ? (maxY / std::abs(dir.y)) : std::numeric_limits<float>::max();
					clamped = view.WidgetCenter + dir * std::min(tx, ty);
				}

				const float arrowAngle = std::atan2(dir.y, dir.x);
				projected.push_back({ m.TargetId, m.TargetGeneration, clamped, arrowAngle,
					m.IconId, m.ColorRGBA, true });
			}
		}
		return projected;
	}

	bool UIMapSystem::HitTestMap(
		const UIMapViewConfig& view,
		const std::vector<UIMapProjectedMarker>& projectedMarkers,
		const glm::vec2& widgetLocal,
		float markerHitRadius,
		glm::vec2& outWorldPlane,
		uint64_t& outHitTargetId)
	{
		outHitTargetId = 0;
		if (!IsPointInsideMapMask(view, widgetLocal))
			return false;

		const float r2 = markerHitRadius * markerHitRadius;
		float bestDistSq = r2;
		for (const auto& pm : projectedMarkers)
		{
			const glm::vec2 diff = pm.WidgetLocalPos - widgetLocal;
			const float d2 = glm::dot(diff, diff);
			if (d2 <= bestDistSq)
			{
				bestDistSq = d2;
				outHitTargetId = pm.TargetId;
			}
		}

		outWorldPlane = WidgetLocalToWorld(view, widgetLocal);
		return true;
	}

	void UIMapSystem::PublishMarkersToRuntimeBatch(
		const std::vector<UIMapTrackedMarker>& markers,
		const glm::vec2& chunkOrigin)
	{
		std::vector<MapMarkerSample> samples;
		samples.reserve(markers.size());
		for (size_t i = 0; i < markers.size(); ++i)
		{
			const auto& m = markers[i];
			if (!m.Visible)
				continue;
			MapMarkerSample s;
			s.LocalX = m.WorldPos.x - chunkOrigin.x;
			s.LocalY = m.WorldPos.y - chunkOrigin.y;
			s.Rotation = m.Rotation;
			s.Size = m.IconRadius * 2.0f;
			s.IconId = m.IconId;
			s.ColorRGBA = m.ColorRGBA;
			s.LookupSlot = static_cast<uint32_t>(i);
			s.Flags = m.ClampToEdgeWhenOutside ? 1u : 0u;
			samples.push_back(s);
		}
		RuntimeBatchService::Get().MapMarkers().Publish(std::move(samples));
	}

}
