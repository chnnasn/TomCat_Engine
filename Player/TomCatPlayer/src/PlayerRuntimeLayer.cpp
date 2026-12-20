#include "PlayerRuntimeLayer.h"

#include "PlayerCommandLine.h"
#ifdef TC_PLATFORM_WINDOWS
#include "WindowsStartupVideo.h"
#endif
#include <TomCat/Debug/FrameProfiler.h>

#include <TomCat/Scripting/ManagedRuntimeFactory.h>
#include <TomCat/Scripting/ScriptEngine.h>
#include <TomCat/Module/ModuleSystem.h>
#include <TomCat/Utils/FileSystemUtils.h>
#include <TomCat/Utils/PathUtils.h>
#include <TomCat/Utils/PngWriter.h>
#include <TomCat/Renderer/Framebuffer.h>
#include <TomCat/Renderer/OutputGraph.h>

#include <system_error>
#include <TomCat/Audio/AudioEngine.h>
#include <sstream>
#include <thread>

namespace TomCat {
	namespace {

		class ScopedShadowDirectory
		{
		public:
			~ScopedShadowDirectory()
			{
				if (m_Path.empty())
					return;
				std::error_code error;
				std::filesystem::remove_all(m_Path, error);
			}

			bool Create(std::string& errorMessage)
			{
				std::error_code error;
				const std::filesystem::path root =
					std::filesystem::temp_directory_path(error);
				if (error || root.empty())
				{
					errorMessage = "the operating-system temporary directory is unavailable";
					return false;
				}
				for (uint32_t attempt = 0; attempt < 64; ++attempt)
				{
					const std::filesystem::path candidate = root /
						("TomCatPlayer-" + std::to_string(static_cast<uint64_t>(UUID())));
					error.clear();
					if (std::filesystem::create_directory(candidate, error))
					{
						m_Path = candidate;
						return true;
					}
					if (error && error != std::errc::file_exists)
					{
						errorMessage =
							"could not create a private managed Shadow directory: " +
							error.message();
						return false;
					}
				}
				errorMessage = "could not allocate a unique managed Shadow directory";
				return false;
			}

			const std::filesystem::path& GetPath() const { return m_Path; }

		private:
			std::filesystem::path m_Path;
		};

		bool WritePayload(const std::filesystem::path& path,
			const std::vector<uint8_t>& bytes, std::string& errorMessage)
		{
			if (bytes.empty())
			{
				errorMessage = "managed payload file is empty";
				return false;
			}
			return FileSystem::WriteFileAtomically(path,
				std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
				errorMessage);
		}

		bool CreateMountedManagedRuntime(
			std::shared_ptr<Scripting::IScriptRuntime>& runtime,
			std::string& errorMessage)
		{
			runtime.reset();
			AssetManager& assets = AssetManager::Get();
			if (!assets.IsCookedPackageMounted())
			{
				errorMessage = "no cooked package is mounted";
				return false;
			}
			const ManagedPackagePayload* payload = assets.GetCookedManagedPayload();
			if (!payload)
			{
				errorMessage.clear();
				return true;
			}

#ifdef __EMSCRIPTEN__
			auto candidate = Scripting::CreateWebManagedScriptRuntime(
				payload->Assembly, payload->Pdb, &errorMessage);
			if (!candidate)
				return false;
			std::string manifest;
			if (!candidate->ReadProjectMetadata(manifest) || manifest.empty())
			{
				errorMessage = "packaged C# metadata could not be loaded by the bundled WebAssembly runtime";
				return false;
			}
			runtime = std::move(candidate);
			errorMessage.clear();
			return true;
#else

			ScopedShadowDirectory shadow;
			if (!shadow.Create(errorMessage))
			{
				errorMessage = "could not stage the packaged C# assembly: " + errorMessage;
				return false;
			}

			const std::filesystem::path assembly =
				shadow.GetPath() / "Assembly-CSharp.dll";
			if (!WritePayload(assembly, payload->Assembly, errorMessage))
			{
				errorMessage = "could not stage the packaged C# assembly: " + errorMessage;
				return false;
			}
			std::filesystem::path pdb;
			if (!payload->Pdb.empty())
			{
				pdb = shadow.GetPath() / "Assembly-CSharp.pdb";
				if (!WritePayload(pdb, payload->Pdb, errorMessage))
				{
					errorMessage = "could not stage the packaged C# symbols: " + errorMessage;
					return false;
				}
			}

			const std::filesystem::path playerRoot = GetPlayerExecutableDirectory();
			if (playerRoot.empty())
			{
				errorMessage = "could not resolve the TomCatPlayer executable directory";
				return false;
			}
			auto candidate = Scripting::CreateManagedScriptRuntime(
				playerRoot / "Managed", assembly, pdb, playerRoot / "dotnet",
				&errorMessage);
			if (!candidate)
			{
				if (errorMessage.empty())
					errorMessage = "managed host initialization failed";
				return false;
			}
			std::string manifest;
			if (!candidate->ReadProjectMetadata(manifest) || manifest.empty())
			{
				errorMessage =
					"packaged C# metadata could not be loaded from Assembly-CSharp.dll";
				return false;
			}
			runtime = std::move(candidate);
			errorMessage.clear();
			return true;
#endif
		}

	}

	bool ValidateMountedPlayerManagedRuntime(std::string& errorMessage)
	{
		std::shared_ptr<Scripting::IScriptRuntime> runtime;
		return CreateMountedManagedRuntime(runtime, errorMessage);
	}

	PlayerRuntimeLayer::PlayerRuntimeLayer(std::filesystem::path packagePath,
		uint32_t viewportWidth, uint32_t viewportHeight,
		PlayerAutomationOptions automation)
		: Layer("PlayerRuntimeLayer"), m_ShowStartupVideo(automation.ShowStartupVideo),
		m_BenchmarkFps(automation.BenchmarkFps), m_PackagePath(std::move(packagePath)),
		m_ViewportWidth(viewportWidth), m_ViewportHeight(viewportHeight),
		m_RenderDiagnosticsPath(std::move(automation.RenderDiagnosticsPath)),
		m_AudioDiagnosticsPath(std::move(automation.AudioDiagnosticsPath)),
		m_FrameTracePath(std::move(automation.FrameTracePath)),
		m_ScreenshotPath(std::move(automation.ScreenshotPath)),
		m_ExitAfterFrames(automation.Frames)
	{
	}

	void PlayerRuntimeLayer::OnAttach()
	{
		if (m_FrameTracePath.empty())
            if (const char* path = std::getenv("TC_PLAYER_FRAME_TRACE"); path && *path)
                m_FrameTracePath = UTF8ToPath(path);
		if (const char* csv = std::getenv("TC_WORLD_CSV"); csv && *csv) {
            m_WorldMetrics.open(UTF8ToPath(csv));
            if (!m_WorldMetrics) { Fail("Cannot open TC_WORLD_CSV",6); return; }
            m_WorldMetrics.imbue(std::locale::classic());
            m_WorldMetrics<<"Frame,UpdateMs,CommitMs,Scenes,Pending,ActivationMs,Queued,Running,Published,Discarded,Failed,Evicted,CacheBytes,PeakPublishMs,Overruns,PrivateBytes,Graphics\n";
        }
        if (const char* csv = std::getenv("TC_PLAYER_FRAME_CSV"); csv && *csv)
		{
			m_FrameMetrics.open(UTF8ToPath(csv));
			if (!m_FrameMetrics) TC_Core_Warn("Cannot open frame metrics file {0}",csv);
			else
			{
				m_FrameMetrics.imbue(std::locale::classic());
				m_FrameMetrics << "Frame,CpuMs,GpuMs,DrawCalls,TrackedBytes,WorkingSetBytes,PrivateBytes,AvailableBytes,LocalGpuBytes,LocalGpuBudgetBytes\n";
			}
		}
		if (m_BenchmarkFps && !m_FrameMetrics.is_open())
		{
			Fail("Benchmark requires a writable TC_PLAYER_FRAME_CSV file", 6);
			return;
		}
		if (m_BenchmarkFps)
		{
			m_Memory.Sample();
			if (auto reason = m_Memory.StopReason()) { Fail(reason, 6); return; }
		}
		if (!m_FrameTracePath.empty() || m_FrameMetrics.is_open())
			FrameProfiler::Get().SetRecording(true);
		AssetManager& assets = AssetManager::Get();
		if (assets.GetCookedPackagePath() != m_PackagePath && !assets.MountCookedPackage(m_PackagePath))
		{
			Fail("could not mount cooked package '" + PathToUTF8(m_PackagePath) + "'", 4);
			return;
		}
#ifdef TC_PLATFORM_WINDOWS
		if (m_ShowStartupVideo)
		{
			auto* window = static_cast<GLFWwindow*>(Application::Get().GetWindow().GetNativeWindow());
			const auto video = m_PackagePath.parent_path() / "Startup.mp4";
			// Give the compositor a real black game frame before it displays
			// the video. Removing the child can then never expose an empty swapchain.
			RenderCommand::SetClearColor(glm::vec4(0, 0, 0, 1));
			RenderCommand::Clear();
			Application::Get().GetWindow().Present();
			TC_Core_Info("Playing startup video: {0}", PathToUTF8(video));
			bool prepared = false;
			Ref<Scene> warmedScene;
			const auto result = PlayStartupVideo(window, video, [&](bool nearEnd)
			{
				if (!prepared) prepared = PrepareRuntime();
				if (!prepared) return false;
				assets.PumpTexturePublishes(8, 32ULL * 1024 * 1024, 3.0);
				if (nearEnd)
				{
					if (!m_SceneManager && !StartEntryScene()) return false;
					const auto scene = m_SceneManager->GetActiveScene();
					if (scene && scene != warmedScene && !m_SceneManager->HasPendingTransition())
					{
						// One zero-time update per scene runs startup callbacks. A
						// bootstrap can request its title without advancing physics.
						warmedScene = scene;
						scene->OnUpdateRuntime(Timestep(0.0f), false);
					}
					if (m_SceneManager->HasPendingTransition()
						&& !m_SceneManager->CommitPendingTransition() && !m_SceneManager->GetActiveScene())
					{
						Fail(m_SceneManager->GetLastError());
						return false;
					}
				}
				return true;
			});
			if (result != StartupResult::Completed)
			{
				if (result == StartupResult::Failed)
				{
					MessageBoxW(nullptr, L"The startup animation could not be played. Check Startup.mp4 and Windows media support.",
						L"Startup animation", MB_OK | MB_ICONERROR);
					Application::Get().Close(7);
				}
				else if (result == StartupResult::Closed) Application::Get().Close();
				return;
			}
			if (!prepared && !PrepareRuntime()) return;
			m_StartupOpacity = 1.0f;
			TC_Core_Info("Startup video completed");
		}
		else
#endif
		if (!PrepareRuntime()) return;
		if (!m_SceneManager) StartEntryScene();
	}

	bool PlayerRuntimeLayer::StartEntryScene()
	{
		auto& assets = AssetManager::Get();
		const bool hasWindow = Application::Get().HasWindow();
		m_SceneManager = CreateScope<SceneManager>();
		if (hasWindow)
		{
			m_NativeResolution = assets.GetCookedPlayerSettings().DefaultIsNativeResolution;
			UpdatePresentation(Application::Get().GetWindow());
		}
		else
		{
			m_SceneManager->SetViewportSize(m_ViewportWidth, m_ViewportHeight);
			m_SceneManager->SetRuntimeUIViewportMetrics(glm::vec2(0.0f), 1.0f);
		}
		if (!m_SceneManager->ConfigureCookedPackage()
			|| !m_SceneManager->ActivateRuntime()
			|| !m_SceneManager->LoadEntryScene())
		{
			Fail("could not start the entry Scene runtime: "
				+ m_SceneManager->GetLastError());
			return false;
		}
		if (!m_RenderDiagnosticsPath.empty())
		{
			Renderer2D::SetSceneDiagnosticsEnabled(true);
			TC_Core_Info("Writing 2D render diagnostics to '{0}'",
				PathToUTF8(m_RenderDiagnosticsPath));
		}
		const AssetHandle entryScene = m_SceneManager->GetActiveSceneHandle();
		TC_Core_Info("TomCat Player started '{0}' (entry Scene {1})",
			PathToUTF8(assets.GetCookedPackagePath()),
			static_cast<uint64_t>(entryScene));
		return true;
	}

	bool PlayerRuntimeLayer::PrepareRuntime()
	{
		auto& assets = AssetManager::Get();
		const bool hasWindow = Application::Get().HasWindow();
		std::string moduleError;
		if (!ModuleSystem::Get().LoadCookedModules(assets.GetCookedModulePayload(), moduleError))
		{ Fail("could not load packaged native modules: " + moduleError, 5); return false; }
		std::string shaderError;
		if (hasWindow && !assets.PreloadCookedShaders(shaderError))
		{
			Fail("could not publish packaged shaders: " + shaderError);
			return false;
		}
		const size_t texturePreloadCount = hasWindow
			? assets.BeginCookedTexturePreload() : 0;
		if (texturePreloadCount != 0)
			TC_Core_Info("Queued {0} packaged textures for bounded preload",
				texturePreloadCount);

		Scripting::ScriptEngine::Get().SetRuntime({});
		std::shared_ptr<Scripting::IScriptRuntime> runtime;
		std::string runtimeError;
		if (!CreateMountedManagedRuntime(runtime, runtimeError))
		{
			Fail("could not initialize the packaged C# runtime: " + runtimeError);
			return false;
		}
		if (runtime)
			Scripting::ScriptEngine::Get().SetRuntime(std::move(runtime));

		return true;
	}

	void PlayerRuntimeLayer::WriteFrameMetrics(bool final)
	{
		// Leave the latest frames in the ring for asynchronous GPU timestamps.
		// Stream older summaries so long benchmarks do not retain full traces.
		auto history = FrameProfiler::Get().Summaries();
		const size_t pending = final ? 0 : (m_BenchmarkFps ? 4 : 32);
		for (size_t i=0; i+pending<history.size(); ++i)
		{
			const auto& f = history[i];
			if (f.ID <= m_LastMetric) continue;
			const auto& r = f.Resources;
			m_FrameMetrics << f.ID << ',' << f.CpuMilliseconds << ',' << f.GpuMilliseconds
				<< ',' << f.DrawCalls << ',' << r.TextureBytes+r.BufferBytes+r.FramebufferBytes
				<< ',' << m_Memory.Working << ',' << m_Memory.Private << ',' << m_Memory.Free
				<< ',' << m_Memory.Local << ',' << m_Memory.Budget << '\n';
			m_LastMetric = f.ID;
		}
		m_FrameMetrics.flush();
	}

	void PlayerRuntimeLayer::OnDetach()
	{
		if (!m_AudioDiagnosticsPath.empty()) WriteAudioDiagnostics();
		if (m_FrameMetrics.is_open())
		{
			WriteFrameMetrics(true);
			m_FrameMetrics.close();
			FrameProfiler::Get().SetRecording(false);
		}
		if (!m_FrameTracePath.empty())
		{
			FrameProfiler::Get().SetRecording(false);
			if (!FrameProfiler::Get().ExportTrace(m_FrameTracePath))
				TC_Core_Warn("Could not export Player frame trace to {0}", PathToUTF8(m_FrameTracePath));
		}
		if (!m_RenderDiagnosticsPath.empty())
		{
			WriteRenderDiagnostics();
			Renderer2D::SetSceneDiagnosticsEnabled(false);
		}
		if (m_SceneManager)
			m_SceneManager->Stop();
		m_SceneManager.reset();
		Scripting::ScriptEngine::Get().SetRuntime({});
		AssetManager::Get().UnmountCookedPackage();
		std::string moduleError;
		if (!ModuleSystem::Get().UnloadAllModules(moduleError))
			TC_Core_Error("Packaged module cleanup failed: {0}", moduleError);
	}

	void PlayerRuntimeLayer::OnUpdate(Timestep timestep)
	{
		if (!m_SceneManager)
			return;
		if (m_BenchmarkFps)
		{
			// Limit wall time independently of the fixed simulation delta. Never
			// catch up with a burst of frames after a slow frame or a stall.
			std::this_thread::sleep_until(m_NextFrame);
			m_NextFrame = std::chrono::steady_clock::now() + std::chrono::nanoseconds(
				(1000000000LL+m_BenchmarkFps-1)/m_BenchmarkFps);
		}
		const auto updateStart=std::chrono::steady_clock::now();
        if(m_WorldMetrics.is_open() && m_Frame%60==0 && !m_FrameMetrics.is_open()) m_Memory.Sample(false);
        if (m_FrameMetrics.is_open() && m_Frame % (m_BenchmarkFps ? m_BenchmarkFps : 60) == 0)
		{
			m_Memory.Sample();
			WriteFrameMetrics(false);
			if (m_BenchmarkFps)
			{
				const char* reason = m_Memory.StopReason();
				if (reason || !m_FrameMetrics)
				{
					Fail(reason ? reason : "Cannot write benchmark metrics", 6);
					return;
				}
			}
		}
		const bool hasWindow = Application::Get().HasWindow();
		if (hasWindow)
		{
			UpdatePresentation(Application::Get().GetWindow());
		}
		const Ref<Scene> renderedScene = m_SceneManager->GetActiveScene();
		if (const Ref<Scene>& scene = renderedScene)
		{
            if (m_PresentationTarget) m_PresentationTarget->Bind();
            auto update = [&] {
                scene->OnUpdateRuntime(timestep, hasWindow);
            };
            auto reveal = [&] {
#ifdef TC_PLATFORM_WINDOWS
			if (m_StartupOpacity > 0.0f)
			{
				if (m_StartupFrameReady)
				{
					const double now = glfwGetTime();
					const float step = m_LastRevealTime > 0.0 ? static_cast<float>(std::clamp(now - m_LastRevealTime, 0.0, 1.0 / 30.0)) : 0.0f;
					m_LastRevealTime = now;
					m_StartupOpacity = std::max(0.0f, m_StartupOpacity - step / 0.4f);
				}
				auto state = RenderCommand::CaptureState();
				RenderCommand::SetDepthTest(false);
				RenderCommand::SetDepthWrite(false);
				RenderCommand::SetBlending(true);
				Renderer2D::BeginScene(RenderCameraView{});
				Renderer2D::DrawQuad(glm::vec2(0), glm::vec2(2), glm::vec4(0, 0, 0, m_StartupOpacity));
				Renderer2D::EndScene();
			}
#endif
            };
            if (hasWindow && m_PresentationTarget)
            {
                ExecuteOutputGraph(m_RenderWidth, m_RenderHeight, m_PresentationTarget, {
                    {"SceneComposite", update},
                    {"StartupFade", reveal},
                    {"WindowBlit", [&] {
                        m_PresentationTarget->PresentToWindow(m_PresentX, m_PresentY, m_PresentWidth, m_PresentHeight);
                    }, RGUsage::TransferRead}
                });
            }
            else { update(); reveal(); }
        }
		if (!m_RenderDiagnosticsPath.empty() && (m_Frame % 60) == 0)
			WriteRenderDiagnostics();
		if (!m_AudioDiagnosticsPath.empty() && (m_Frame % 60) == 0) WriteAudioDiagnostics();
		++m_Frame;
		if (m_ExitAfterFrames != 0 && m_Frame >= m_ExitAfterFrames
			&& m_SceneManager)
		{
			int exitCode = 0;
			if (!m_ScreenshotPath.empty())
			{
				std::string error;
				bool captured = false;
				ExecuteOutputGraph(m_RenderWidth, m_RenderHeight, m_PresentationTarget, {
					{"Screenshot", [&]{ captured = WriteScreenshot(error); }, RGUsage::TransferRead}
				});
				if (captured)
					TC_Core_Info("Screenshot of frame {0} written to '{1}'", m_Frame,
						PathToUTF8(m_ScreenshotPath));
				else
				{
					TC_Core_Error("TomCat Player: screenshot failed: {0}", error);
					exitCode = 8;
				}
			}
			if (!m_RenderDiagnosticsPath.empty())
				WriteRenderDiagnostics();
			m_ExitAfterFrames = 0;
			Application::Get().Close(exitCode);
		}
		const auto commitStart=std::chrono::steady_clock::now();
        if (!m_SceneManager->CommitPendingTransition()
            && !m_SceneManager->GetActiveScene()) {
            Fail("Scene transition failed without a recoverable active Scene: "+m_SceneManager->GetLastError());
            return;
        }
        if(m_WorldMetrics.is_open()) {
            const auto end=std::chrono::steady_clock::now();
            const auto& s=AssetManager::Get().GetStreamStats();
            const auto activation=m_SceneManager->GetActivationStatistics();
            m_WorldMetrics<<m_Frame<<','<<std::chrono::duration<double,std::milli>(end-updateStart).count()
                <<','<<std::chrono::duration<double,std::milli>(end-commitStart).count()
                <<','<<m_SceneManager->GetLoadedSceneHandles().size()<<','<<m_SceneManager->HasPendingTransition()
                <<','<<activation.LastMilliseconds<<','<<s.Queued<<','<<s.Running<<','<<s.Published
                <<','<<s.Discarded<<','<<s.Failed<<','<<s.Evicted<<','<<s.Bytes<<','<<s.PeakPublishMs
                <<','<<s.Overruns<<','<<m_Memory.Private<<','<<hasWindow<<'\n';
            if(m_Frame%60==0) m_WorldMetrics.flush();
        }
#ifdef TC_PLATFORM_WINDOWS
		if (m_StartupOpacity > 0.0f)
		{
			const auto stream = AssetManager::Get().GetTextureStreamingStats();
			m_StartupFrameReady = renderedScene && renderedScene == m_SceneManager->GetActiveScene()
				&& !m_SceneManager->HasPendingTransition()
                && !AssetManager::Get().GetStreamStats().Queued && !AssetManager::Get().GetStreamStats().Running
                && !stream.BacklogCount && !stream.PendingCount && !stream.PreparedCount && !stream.JobsInFlight;
		}
#endif
	}

	void PlayerRuntimeLayer::OnEvent(Event& event)
	{
		EventDispatcher dispatcher(event);
		dispatcher.Dispatch<WindowResizeEvent>(
			TC_Bind_Event_Fn(PlayerRuntimeLayer::OnWindowResize));
	}

	void PlayerRuntimeLayer::UpdatePresentation(Window& window)
    {
        const uint32_t w = window.GetFramebufferWidth(), h = window.GetFramebufferHeight();
        if (!w || !h) return;
        const auto mode = window.GetDisplayMode();
        const bool scale = !m_NativeResolution &&
            (mode == WindowDisplayMode::Borderless || mode == WindowDisplayMode::MaximizedWindow);
        const auto rw = scale ? m_ViewportWidth : w, rh = scale ? m_ViewportHeight : h;
        if (rw != m_RenderWidth || rh != m_RenderHeight)
        {
            m_RenderWidth = rw;
            m_RenderHeight = rh;
            if (m_FrameMetrics.is_open()) TC_Core_Info("Player render size: {0}x{1}", rw, rh);
            m_SceneManager->SetViewportSize(rw, rh);
        }
        const auto scene = m_SceneManager->GetActiveScene();
        const bool scene3D = scene && (
            !scene->GetRegistry().view<MeshComponent>().empty() ||
            !scene->GetRegistry().view<SkinnedMeshComponent>().empty() ||
            !scene->GetRegistry().view<Environment3D>().empty() ||
            !scene->GetRegistry().view<ParticleSystem3D>().empty());
        if (scene3D || rw != w || rh != h || !m_ScreenshotPath.empty())
        {
            if (!m_PresentationTarget || scene3D != m_Presentation3D)
            {
                FramebufferSpecification spec;
                spec.Width = rw;
                spec.Height = rh;
                spec.Attachments = {scene3D ? Framebuffer::SceneColorFormat() : FramebufferTextureFormat::RGBA8,
                    FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::Depth};
                m_PresentationTarget = Framebuffer::Create(spec);
                m_Presentation3D = scene3D;
            }
            else if (m_PresentationTarget->GetSpecification().Width != rw ||
                m_PresentationTarget->GetSpecification().Height != rh)
                m_PresentationTarget->Resize(rw, rh);
        }
        else if (m_PresentationTarget)
        {
            m_PresentationTarget.reset();
            RenderCommand::SetViewport(0, 0, w, h);
        }
        const double factor = std::min(double(w)/rw, double(h)/rh);
        m_PresentWidth = std::clamp(uint32_t(std::lround(rw*factor)), 1u, w);
        m_PresentHeight = std::clamp(uint32_t(std::lround(rh*factor)), 1u, h);
        m_PresentX = (w-m_PresentWidth)/2;
        m_PresentY = (h-m_PresentHeight)/2;
        const float sx = window.GetScreenToFramebufferScaleX(), sy = window.GetScreenToFramebufferScaleY();
        m_SceneManager->SetRuntimeUIViewportMetrics({m_PresentX/sx, (h-m_PresentHeight-m_PresentY)/sy},
            window.GetDPIScale(), {sx*rw/m_PresentWidth, sy*rh/m_PresentHeight});
    }

    bool PlayerRuntimeLayer::OnWindowResize(WindowResizeEvent& event)
	{
		if (m_SceneManager)
		{
			UpdatePresentation(Application::Get().GetWindow());
		}
		return false;
	}

	bool PlayerRuntimeLayer::WriteScreenshot(std::string& error)
	{
		if (!m_PresentationTarget)
		{
			error = "no rendered frame is available";
			return false;
		}
		const auto& specification = m_PresentationTarget->GetSpecification();
		const auto width = specification.Width;
		const auto height = specification.Height;
		std::vector<uint8_t> pixels;
		if (!m_PresentationTarget->ReadColorAttachment(0, pixels))
		{
			error = "framebuffer readback failed";
			return false;
		}
		// Screenshots are opaque, like what the window shows.
		for (size_t alpha = 3; alpha < pixels.size(); alpha += 4)
			pixels[alpha] = 255;
		const std::vector<uint8_t> png = EncodePngRGBABottomUp(width, height, pixels);
		if (png.empty())
		{
			error = "PNG encoding failed";
			return false;
		}
		std::error_code directoryError;
		if (m_ScreenshotPath.has_parent_path())
			std::filesystem::create_directories(m_ScreenshotPath.parent_path(), directoryError);
		return FileSystem::WriteFileAtomically(m_ScreenshotPath, std::string_view(
			reinterpret_cast<const char*>(png.data()), png.size()), error);
	}

    void PlayerRuntimeLayer::WriteAudioDiagnostics()
    {
        const auto scene = m_SceneManager ? m_SceneManager->GetActiveScene() : nullptr;
        if (!scene) return;
        auto& audio = AudioEngine::Get();
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "{\"frame\":" << m_Frame << ",\"sources\":[";
        bool first = true;
        for (const UUID id : scene->GetEntityOrder())
        {
            auto entity = scene->FindEntityByUUID(id);
            if (!entity || !entity.HasComponent<AudioSource>()) continue;
            const auto& source = entity.GetComponent<AudioSource>();
            const auto state = audio.GetState(source.RuntimeVoice);
            if (!first) out << ',';
            first = false;
            out << "{\"entity\":\"" << static_cast<uint64_t>(id)
                << "\",\"configuredClip\":\"" << static_cast<uint64_t>(source.Clip)
                << "\",\"playingClip\":\"" << static_cast<uint64_t>(source.RuntimeClipHandle)
                << "\",\"state\":\"" << (state == AudioPlaybackState::Playing ? "playing" :
                    state == AudioPlaybackState::Paused ? "paused" : "stopped")
                << "\",\"bus\":" << (source.Bus == UINT32_MAX ? source.MixerGroup : source.Bus)
                << ",\"sourceVolume\":" << source.Volume
                << ",\"effectiveVolume\":" << audio.GetVoiceVolume(source.RuntimeVoice) << '}';
        }
        out << "]}";
        std::string error;
        if (!FileSystem::WriteFileAtomically(m_AudioDiagnosticsPath, out.str(), error))
        {
            TC_Core_Warn("Audio diagnostics could not be written: {0}", error);
            m_AudioDiagnosticsPath.clear();
        }
    }

	void PlayerRuntimeLayer::WriteRenderDiagnostics()
	{
		const std::string json = Renderer2D::GetSceneDiagnostics().ToJson(m_Frame);
		std::string error;
		if (!FileSystem::WriteFileAtomically(m_RenderDiagnosticsPath, json, error))
		{
			TC_Core_Warn("Render diagnostics could not be written: {0}", error);
			// Stop retrying every second after a persistent failure.
			m_RenderDiagnosticsPath.clear();
			Renderer2D::SetSceneDiagnosticsEnabled(false);
		}
	}

	void PlayerRuntimeLayer::Fail(const std::string& message, int exitCode)
	{
		TC_Core_Error("TomCat Player: {0}", message);
		if (m_SceneManager)
			m_SceneManager->Stop();
		m_SceneManager.reset();
		Scripting::ScriptEngine::Get().SetRuntime({});
		AssetManager::Get().UnmountCookedPackage();
		Application::Get().Close(exitCode);
	}

}
