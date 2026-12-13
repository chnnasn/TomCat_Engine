#pragma once

#include "TomCat/Scene/OpenWorldToolchain.h"

#include <string>

namespace TomCat {

	class Scene;

	class FoliagePanel
	{
	public:
		void OnImGuiRender(bool* open, Scene* scene, bool isPlayMode);

		FoliageBrushSettings& GetSettings() { return m_Settings; }
		FoliageBrushEngine& GetBrushEngine() { return m_Engine; }
		bool IsEraseMode() const { return m_EraseMode; }

	private:
		FoliageBrushSettings m_Settings;
		FoliageBrushEngine m_Engine;
		FoliageLodSystem m_LodSystem;
		bool m_EraseMode = false;
		std::string m_Status;
	};

} // namespace TomCat
