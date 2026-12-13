#pragma once

#include <TomCat.h>
#include <TomCat/Scene/SceneManager.h>

#include <filesystem>
#include <fstream>
#include "PlayerMemory.h"
#include <chrono>
#include <string>

namespace TomCat {

	// Validates the managed payload of the currently mounted package against the
	// runtime files beside TomCatPlayer.exe. Script-free packages succeed without
	// initializing CoreCLR.
	bool ValidateMountedPlayerManagedRuntime(std::string& errorMessage);

	struct PlayerAutomationOptions
	{
		std::filesystem::path RenderDiagnosticsPath;
		std::filesystem::path AudioDiagnosticsPath;
		std::filesystem::path FrameTracePath;
		// Captured after frame Frames renders; the Player then exits.
		std::filesystem::path ScreenshotPath;
		// 0 runs until the game quits.
		uint32_t Frames = 0;
		bool ShowStartupVideo = false;
		uint32_t BenchmarkFps = 0;
	};

	class PlayerRuntimeLayer final : public Layer
	{
	public:
		explicit PlayerRuntimeLayer(std::filesystem::path packagePath,
			uint32_t viewportWidth = 1280, uint32_t viewportHeight = 720,
			PlayerAutomationOptions automation = {});

		void OnAttach() override;
		void OnDetach() override;
		void OnUpdate(Timestep timestep) override;
		void OnEvent(Event& event) override;

	private:
		bool PrepareRuntime();
		bool StartEntryScene();
		bool m_ShowStartupVideo = false;
#ifdef TC_PLATFORM_WINDOWS
		bool m_StartupFrameReady = false;
		float m_StartupOpacity = 0.0f;
		double m_LastRevealTime = 0.0;
#endif
		void UpdatePresentation(Window& window);
        Ref<Framebuffer> m_PresentationTarget;
        bool m_Presentation3D = false;
        uint32_t m_PresentX = 0, m_PresentY = 0, m_PresentWidth = 0, m_PresentHeight = 0;
        uint32_t m_RenderWidth = 0, m_RenderHeight = 0;
        bool m_NativeResolution = false;
        bool OnWindowResize(WindowResizeEvent& event);
		void Fail(const std::string& message, int exitCode = 5);
		void WriteRenderDiagnostics();
		void WriteAudioDiagnostics();
		void WriteFrameMetrics(bool final);
		std::ofstream m_FrameMetrics, m_WorldMetrics;
		uint64_t m_LastMetric = 0;
		PlayerMemory m_Memory;
		uint32_t m_BenchmarkFps = 0;
		std::chrono::steady_clock::time_point m_NextFrame{};
		bool WriteScreenshot(std::string& error);

	private:
		std::filesystem::path m_PackagePath;
		uint32_t m_ViewportWidth = 1280;
		uint32_t m_ViewportHeight = 720;
		Scope<SceneManager> m_SceneManager;
		std::filesystem::path m_RenderDiagnosticsPath;
		std::filesystem::path m_AudioDiagnosticsPath;
		std::filesystem::path m_FrameTracePath;
		std::filesystem::path m_ScreenshotPath;
		uint32_t m_ExitAfterFrames = 0;
		uint64_t m_Frame = 0;
	};

}
