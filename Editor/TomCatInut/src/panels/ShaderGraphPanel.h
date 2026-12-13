#pragma once

#include "TomCat/Renderer/ShaderGraph.h"

#include <string>

namespace TomCat {

	class ShaderGraphPanel
	{
	public:
		ShaderGraphPanel();

		void OnImGuiRender(bool* open);

		ShaderGraphAsset& GetGraph() { return m_Graph; }
		const ShaderGraphCompileResult& GetLastCompiled() const { return m_LastGood; }

	private:
		void Recompile();

		ShaderGraphAsset m_Graph;
		ShaderGraphCompileResult m_LastCompile;
		ShaderGraphCompileResult m_LastGood;
		int m_SelectedNodeIndex = 0;
		float m_Zoom = 1.0f;
		glm::vec2 m_Pan{ 0.0f, 0.0f };
	};

} // namespace TomCat
