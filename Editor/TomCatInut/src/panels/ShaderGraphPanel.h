#pragma once
#include "../DraftHistory.h"

#include "TomCat/Renderer/ShaderGraph.h"
#include "TomCat/Scene/Entity.h"

#include <filesystem>
#include <string>

namespace TomCat {

	class Scene;

	class ShaderGraphPanel
	{
	public:
		ShaderGraphPanel();

		void SetProjectRoot(const std::filesystem::path& projectRoot) { m_ProjectRoot = projectRoot; }
		void OnImGuiRender(bool* open, Scene* scene = nullptr, Entity selectedEntity = {});

		ShaderGraphAsset& GetGraph() { return m_Graph; }
		const ShaderGraphCompileResult& GetLastCompiled() const { return m_LastGood; }

	private:
		void Recompile();

		std::filesystem::path m_ProjectRoot;
		ShaderGraphAsset m_Graph;
		DraftHistory<ShaderGraphAsset> m_History;
		bool m_Edited=false;
		ShaderGraphCompileResult m_LastCompile;
		ShaderGraphCompileResult m_LastGood;
		int m_SelectedNodeIndex = 0;
		int m_LinkToNodeId = 6;
		int m_LinkToPort = 0;
		float m_Zoom = 1.0f;
		glm::vec2 m_Pan{ 0.0f, 0.0f };
		std::string m_Status;
	};

} // namespace TomCat
