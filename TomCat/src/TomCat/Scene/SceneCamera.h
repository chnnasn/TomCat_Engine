#pragma once

#include "TomCat/Renderer/Camera.h"

#include <array>

namespace TomCat {

	class SceneCamera : public Camera
	{

	public:
		enum class ProjectionType { Perspective = 0, Orthographic = 1 };

	public:
		SceneCamera();
		virtual ~SceneCamera() = default;

		bool SetOrthographic(float size, float nearClip, float farClip);
		bool SetPerspective(float verticalFOV, float nearClip, float farClip);

		bool SetViewportSize(uint32_t width, uint32_t height);

		float GetPerspectiveVerticalFOV() const { return m_PerspectiveFOV; }
		bool SetPerspectiveVerticalFOV(float verticalFov);
		float GetPerspectiveNearClip() const { return m_PerspectiveNear; }
		bool SetPerspectiveNearClip(float nearClip);
		float GetPerspectiveFarClip() const { return m_PerspectiveFar; }
		bool SetPerspectiveFarClip(float farClip);

		// Unity-aligned half height: the distance from the camera to the top
		// (or bottom) edge of the orthographic view. The visible height is
		// twice this value. Legacy full-height payloads halve on load.
		float GetOrthographicSize() const { return m_OrthographicSize; }
		bool SetOrthographicSize(float size);
		float GetOrthographicNearClip() const { return m_OrthographicNear; }
		bool SetOrthographicNearClip(float nearClip);
		float GetOrthographicFarClip() const { return m_OrthographicFar; }
		bool SetOrthographicFarClip(float farClip);

		ProjectionType GetProjectionType() const { return m_ProjectionType; }
		bool SetProjectionType(ProjectionType type);

		// TomCat authoring uses local +Z as 3D forward. Returns near-plane corners
		// first, then far-plane corners, in that +Z local camera space. The order
		// within each plane is bottom-left, bottom-right, top-right, top-left.
		bool TryGetLocalFrustumCorners(
			std::array<glm::vec3, 8>& corners) const;

	private:
		bool TryCalculateProjection(ProjectionType type, glm::mat4& projection) const;
		bool RecalculateProjection();
	private:
	ProjectionType m_ProjectionType = ProjectionType::Orthographic;

		float m_PerspectiveFOV = glm::radians(45.0f);
		float m_PerspectiveNear = 0.01f, m_PerspectiveFar = 1000.0f;

		// Half of the 10-unit visible height the legacy default showed.
		float m_OrthographicSize = 5.0f;
		float m_OrthographicNear = 0.0f, m_OrthographicFar = 1000.0f;

		float m_AspectRatio = 1.0f;
	};

}
