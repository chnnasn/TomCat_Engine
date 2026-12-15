#pragma once

#include "TomCat/Core/UUID.h"
#include "TomCat/Scene/OpenWorldToolchain.h"
#include "TomCat/Scene/TerrainSurfaceV2.h"

#include <glm/glm.hpp>
#include <string>

namespace TomCat {

	class Scene;
	class EditorViewportHandles;

	class FoliagePanel
	{
	public:
		void OnImGuiRender(bool* open, Scene* scene, bool isPlayMode);
		void Canvas(const EditorViewportHandles& view, Scene* scene,
			const TerrainSurfaceV2* activeTerrain, const glm::mat4* terrainWorld, bool hover);
		void History(Scene* scene, bool forward);

		FoliageBrushSettings& GetSettings() { return m_Settings; }
		FoliageBrushEngine& GetBrushEngine() { return m_Engine; }
		bool IsEraseMode() const { return m_EraseMode; }
		bool Active() const { return m_BrushActive; }
		void Deactivate() { m_BrushActive = false; m_StrokeActive = false; m_Connected = false; }

	private:
		void SyncEngineToSceneFoliage(Scene* scene);
		void SyncSceneFoliageToEngine(Scene* scene);
		UUID EnsureTargetFoliageEntity(Scene* scene);

		FoliageBrushSettings m_Settings;
		FoliageBrushEngine m_Engine;
		FoliageLodSystem m_LodSystem;
		UUID m_TargetFoliageEntity{ 0 };
		bool m_BrushActive = false;
		bool m_EraseMode = false;
		bool m_StrokeActive = false;
		bool m_Connected = false;
		uint64_t m_NextStrokeId = 1;
		glm::vec2 m_LastXZ{ 0.0f };
		glm::vec2 m_LastMouse{ 0.0f };
		std::string m_Status;
	};

} // namespace TomCat
