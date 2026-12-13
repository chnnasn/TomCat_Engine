#include "RuntimeUIRegression.h"

#include "TomCat/Asset/AssetJobSystem.h"
#include "TomCat/Asset/AssetManager.h"
#include "TomCat/Core/ApplicationPaths.h"
#include "TomCat/Core/Input.h"
#include "TomCat/Debug/FrameProfiler.h"
#include <cstdlib>

#include "TomCat/Core/MouseCodes.h"
#include "TomCat/Events/MouseEvent.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Camera.h"
#include "TomCat/Editor/EditorCamera.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/TextShaper.h"
#include "TomCat/Renderer/Framebuffer.h"
#include "TomCat/Renderer/RenderCommand.h"
#include "TomCat/Renderer/Renderer.h"
#include "TomCat/Renderer/Renderer2D.h"
#include "TomCat/Runtime/RuntimeUI.h"
#include "TomCat/Runtime/UnicodeText.h"
#include "TomCat/Scene/ComponentRegistry.h"
#include "TomCat/Scene/Components.h"
#include "TomCat/Scene/Entity.h"
#include "TomCat/Scene/Scene.h"
#include "TomCat/Scene/SceneCamera.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scripting/IScriptRuntime.h"
#include "TomCat/Scripting/ScriptEngine.h"

#include <yaml-cpp/yaml.h>

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "OpenGLColorGradeRegression.h"
#include "OpenGLClearRegression.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#ifdef TC_PLATFORM_WINDOWS
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <Windows.h>
#include <psapi.h>
#pragma comment(lib, "Psapi.lib")
#endif

namespace {
	constexpr const char* MixedUTF8 =
		"TomCat \xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x98\x80";
	constexpr const char* PlayChineseUTF8 =
		"Play \xE6\xB8\xB8\xE6\x88\x8F";
	constexpr const char* ExitEmojiUTF8 = "Exit \xF0\x9F\x98\x80";
	// Self-authored, minimal TrueType fixtures. Keeping CJK and emoji in separate
	// faces makes the fallback order observable without relying on optional host
	// fonts in CI or redistributing a third-party font.
	constexpr std::string_view SyntheticCJKFontBase64 = R"(
AAEAAAAKAIAAAwAgT1MvMpMMsXsAAAEoAAAAYGNtYXB89DcxAAABlAAAADxnbHlmpSZsXQAAAdwAAACcaGVhZC8COgwAAACsAAAANmhoZWEE7gIeAAAA5AAAACRobXR4AlgAAAAAAYgAAAAKbG9jYQBiAEIAAAHQAAAACm1heHAACQASAAABCAAAACBuYW1laJAh1AAAAngAAAFlcG9zdEhZemYAAAPgAAAAOgABAAAAAQAAbBA9ZF8PPPUAAQPoAAAAAObK+zgAAAAA5sr7OABGAAACEgK8AAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYAAAAjAHMAAEAAAAAAAAAAAAAAAAAAAABAAEAAAAEABAABAAAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACAAAAAAAAAAAAAAAPz8/PwAATi1lhwMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAAAAAAAAAAAAAAAAACAAAAAwAAABQAAwABAAAAFAAEACgAAAAGAAQAAQACTi1lh///AABOLWWH//+x1Zp8AAEAAAAAAAAAAAAUABQALgBOAAAAAgBQAAACCAK8AAMABwAAMyERIRMhESFQAbj+SFABGP7oArz9qAH0AAMARgAoAhICqAADAAcACwAANyERIRMzESMTMxEjRgHM/jRkUFC0UFAoAoD90AHg/iAB4AAEAEYAKAISAqgAAwAHAAsADwAANyERIRMhNSE1ITUhNSE1IUYBzP40UAEs/tQBLP7UASz+1CgCgP3QWnhaeFAAAAAKAH4AAQAAAAAAAQASAAAAAQAAAAAAAgAHABIAAQAAAAAAAwAaABkAAQAAAAAABAAaABkAAQAAAAAABgAaADMAAwABBAkAAQAkAE0AAwABBAkAAgAOAHEAAwABBAkAAwA0AH8AAwABBAkABAA0AH8AAwABBAkABgA0ALNUb21DYXRTeW50aGV0aWNDSktSZWd1bGFyVG9tQ2F0U3ludGhldGljQ0pLIFJlZ3VsYXJUb21DYXRTeW50aGV0aWNDSkstUmVndWxhcgBUAG8AbQBDAGEAdABTAHkAbgB0AGgAZQB0AGkAYwBDAEoASwBSAGUAZwB1AGwAYQByAFQAbwBtAEMAYQB0AFMAeQBuAHQAaABlAHQAaQBjAEMASgBLACAAUgBlAGcAdQBsAGEAcgBUAG8AbQBDAGEAdABTAHkAbgB0AGgAZQB0AGkAYwBDAEoASwAtAFIAZQBnAHUAbABhAHIAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAAAwECAQMHdW5pNEUyRAd1bmk2NTg3AAA=
)";
	constexpr std::string_view SyntheticEmojiFontBase64 = R"(
AAEAAAAKAIAAAwAgT1MvMkTfRfMAAAEoAAAAYGNtYXAAHuy0AAABkAAAAFBnbHlmMSMU6AAAAegAAABkaGVhZC8COgwAAACsAAAANmhoZWEE7gIeAAAA5AAAACRobXR4AlgAAAAAAYgAAAAIbG9jYQAUAEYAAAHgAAAACG1heHAACAASAAABCAAAACBuYW1lF2F0AwAAAkwAAAF3cG9zdDytYkgAAAPEAAAALwABAAAAAQAApG/kf18PPPUAAQPoAAAAAObK+zgAAAAA5sr7OABGAAACEgK8AAAAAwACAAAAAAAAAAEAAAMg/zgAAAJYAAAAjAHMAAEAAAAAAAAAAAAAAAAAAAABAAEAAAADABAABAAAAAAAAgAAAAAAAAAAAAAAAAAAAAAAAwJYAZAABQAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAgAAAAAAAAAAAAAAPz8/PwAA/////wMg/zgAAAMgAMgAAAAAAAAAAAAAAAAAAAAgAAACWAAAAAAAAAAAAAMAAAADAAAAHAADAAEAAAAcAAMACgAAADQABAAYAAAAAgACAAAAAP//AAD//wABAAAADAAAAAAAHAAAAAAAAAABAAH2AAAB9gAAAAACAAAAFAAUADIAAgBQAAACCAK8AAMABwAAMyERIRMhESFQAbj+SFABGP7oArz9qAH0AAQARgAoAhICqAADAAcACwAPAAA3IREhFzM1IxczNSMDMzUjRgHM/jRkUFC0UFCl5uYoAoD6UFBQ/phQAAAACgB+AAEAAAAAAAEAFAAAAAEAAAAAAAIABwAUAAEAAAAAAAMAHAAbAAEAAAAAAAQAHAAbAAEAAAAAAAYAHAA3AAMAAQQJAAEAKABTAAMAAQQJAAIADgB7AAMAAQQJAAMAOACJAAMAAQQJAAQAOACJAAMAAQQJAAYAOADBVG9tQ2F0U3ludGhldGljRW1vamlSZWd1bGFyVG9tQ2F0U3ludGhldGljRW1vamkgUmVndWxhclRvbUNhdFN5bnRoZXRpY0Vtb2ppLVJlZ3VsYXIAVABvAG0AQwBhAHQAUwB5AG4AdABoAGUAdABpAGMARQBtAG8AagBpAFIAZQBnAHUAbABhAHIAVABvAG0AQwBhAHQAUwB5AG4AdABoAGUAdABpAGMARQBtAG8AagBpACAAUgBlAGcAdQBsAGEAcgBUAG8AbQBDAGEAdABTAHkAbgB0AGgAZQB0AGkAYwBFAG0AbwBqAGkALQBSAGUAZwB1AGwAYQByAAACAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAMAAAADAQIGdTFGNjAwAA==
)";

	void RequireUI(bool condition, const char* message)
	{
		if (!condition)
			throw std::runtime_error(message);
	}

	bool Near(float first, float second, float epsilon = 1.0e-3f)
	{
		return std::abs(first - second) <= epsilon;
	}

	class ScopedRuntimePackageRoot final
	{
	public:
		explicit ScopedRuntimePackageRoot(const std::filesystem::path& root)
			: m_Previous(TomCat::ApplicationPaths::GetRuntimePackageRoot())
		{
			TomCat::ApplicationPaths::SetRuntimePackageRoot(root);
		}

		~ScopedRuntimePackageRoot()
		{
			if (m_Previous)
				TomCat::ApplicationPaths::SetRuntimePackageRoot(*m_Previous);
			else
				TomCat::ApplicationPaths::ClearRuntimePackageRoot();
		}

		ScopedRuntimePackageRoot(const ScopedRuntimePackageRoot&) = delete;
		ScopedRuntimePackageRoot& operator=(const ScopedRuntimePackageRoot&) = delete;

	private:
		std::optional<std::filesystem::path> m_Previous;
	};

	std::filesystem::path GetExecutableDirectory()
	{
#ifdef TC_PLATFORM_WINDOWS
		std::array<wchar_t, 32768> buffer{};
		const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
			static_cast<DWORD>(buffer.size()));
		RequireUI(length != 0 && length < buffer.size(),
			"Physics regression executable path is unavailable");
		return std::filesystem::path(
			std::wstring(buffer.data(), length)).parent_path();
#else
		return std::filesystem::current_path();
#endif
	}

	std::vector<uint8_t> DecodeBase64(std::string_view encoded)
	{
		auto digit = [](char value)
		{
			if (value >= 'A' && value <= 'Z') return value - 'A';
			if (value >= 'a' && value <= 'z') return value - 'a' + 26;
			if (value >= '0' && value <= '9') return value - '0' + 52;
			if (value == '+') return 62;
			if (value == '/') return 63;
			return -1;
		};
		std::vector<uint8_t> bytes;
		uint32_t buffer = 0;
		int availableBits = 0;
		for (char value : encoded)
		{
			if (value == '=')
				break;
			const int decoded = digit(value);
			if (decoded < 0)
				continue;
			buffer = (buffer << 6) | static_cast<uint32_t>(decoded);
			availableBits += 6;
			if (availableBits >= 8)
			{
				availableBits -= 8;
				bytes.push_back(static_cast<uint8_t>(
					(buffer >> availableBits) & 0xffu));
			}
		}
		return bytes;
	}

	std::vector<uint8_t> ReadBinary(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		RequireUI(static_cast<bool>(input), "could not open Runtime UI binary fixture");
		return { std::istreambuf_iterator<char>(input),
			std::istreambuf_iterator<char>() };
	}

	void WriteBinary(const std::filesystem::path& path,
		const std::vector<uint8_t>& bytes)
	{
		std::filesystem::create_directories(path.parent_path());
		std::ofstream output(path, std::ios::binary | std::ios::trunc);
		RequireUI(static_cast<bool>(output), "could not create Runtime UI fixture");
		if (!bytes.empty())
			output.write(reinterpret_cast<const char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size()));
		RequireUI(output.good(), "could not write Runtime UI fixture");
	}

	struct UIFixture
	{
		TomCat::Ref<TomCat::Scene> Scene;
		TomCat::Entity Canvas;
		TomCat::Entity Panel;
		TomCat::Entity First;
		TomCat::Entity Second;
	};

	UIFixture BuildUIFixture(TomCat::AssetHandle font = TomCat::AssetHandle(0),
		TomCat::AssetHandle image = TomCat::AssetHandle(0),
		TomCat::AssetHandle fallbackFont = TomCat::AssetHandle(0),
		TomCat::AssetHandle emojiFont = TomCat::AssetHandle(0))
	{
		UIFixture result;
		result.Scene = TomCat::CreateRef<TomCat::Scene>();
		result.Scene->SetSceneName("Runtime UI regression");
		result.Canvas = result.Scene->CreateEntityWithUUID(TomCat::UUID(10001),
			"Canvas");
		auto& canvas = result.Canvas.AddComponent<TomCat::Canvas>();
		canvas.ReferenceResolution = { 1920.0f, 1080.0f };
		canvas.MatchWidthOrHeight = 0.5f;
		result.Canvas.AddComponent<TomCat::UIEventSystem>();

		result.Panel = result.Scene->CreateEntityWithUUID(TomCat::UUID(10002),
			"Clipped panel");
		auto& panelRect = result.Panel.AddComponent<TomCat::RectTransform>();
		panelRect.AnchorMin = panelRect.AnchorMax = { 0.5f, 0.5f };
		panelRect.Pivot = { 0.5f, 0.5f };
		panelRect.SizeDelta = { 400.0f, 100.0f };
		panelRect.ClipChildren = true;
		auto& panelImage = result.Panel.AddComponent<TomCat::UIImage>();
		panelImage.Image = image;
		panelImage.PreserveAspect = true;
		auto& group = result.Panel.AddComponent<TomCat::UILayoutGroup>();
		group.Direction = TomCat::UILayoutDirection::Vertical;
		group.Padding = { 10.0f, 10.0f, 10.0f, 10.0f };
		group.Spacing = 5.0f;
		group.ControlChildSize = true;
		group.ChildSize = { 120.0f, 60.0f };
		RequireUI(result.Scene->SetParent(result.Panel, result.Canvas),
			"could not parent Runtime UI panel");

		result.First = result.Scene->CreateEntityWithUUID(TomCat::UUID(10003),
			"First button");
		result.First.AddComponent<TomCat::RectTransform>();
		result.First.AddComponent<TomCat::UIImage>();
		result.First.AddComponent<TomCat::UIButton>();
		auto& firstText = result.First.AddComponent<TomCat::UIText>();
		firstText.Font = font;
		firstText.FallbackFont = fallbackFont;
		firstText.EmojiFont = emojiFont;
		firstText.Text = PlayChineseUTF8;
		firstText.Alignment = TomCat::TextAlignment::Center;
		RequireUI(result.Scene->SetParent(result.First, result.Panel),
			"could not parent first Runtime UI button");

		result.Second = result.Scene->CreateEntityWithUUID(TomCat::UUID(10004),
			"Second button");
		result.Second.AddComponent<TomCat::RectTransform>();
		result.Second.AddComponent<TomCat::UIImage>();
		result.Second.AddComponent<TomCat::UIButton>();
		auto& secondText = result.Second.AddComponent<TomCat::UIText>();
		secondText.Font = font;
		secondText.FallbackFont = fallbackFont;
		secondText.EmojiFont = emojiFont;
		secondText.Text = ExitEmojiUTF8;
		RequireUI(result.Scene->SetParent(result.Second, result.Panel),
			"could not parent second Runtime UI button");
		return result;
	}

	class HiddenOpenGLContext final
	{
	public:
		HiddenOpenGLContext()
		{
			if (glfwInit() != GLFW_TRUE)
			{
				m_UnavailableReason = "GLFW initialization is unavailable";
				return;
			}
			m_GLFWInitialized = true;
			glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
			glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
			glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
			glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
			m_Window = glfwCreateWindow(64, 64, "TomCat Runtime UI Golden", nullptr,
				nullptr);
			if (!m_Window)
			{
				m_UnavailableReason = "an OpenGL 4.6 context is unavailable";
				Cleanup();
				return;
			}
			glfwMakeContextCurrent(m_Window);
			if (gladLoadGLLoader(reinterpret_cast<GLADloadproc>(
				glfwGetProcAddress)) == 0 || !GLAD_GL_VERSION_4_6)
			{
				m_UnavailableReason = "OpenGL 4.6 entry points are unavailable";
				Cleanup();
				return;
			}
			// Mark first so a partially initialized Renderer2D is released if shader
			// creation throws. Constructors do not run their destructor on failure.
			m_RendererInitialized = true;
			try
			{
				TomCat::Renderer::Init();
			}
			catch (...)
			{
				Cleanup();
				throw;
			}
		}

		~HiddenOpenGLContext()
		{
			Cleanup();
		}

		bool IsAvailable() const { return m_RendererInitialized; }
		const std::string& GetUnavailableReason() const
		{
			return m_UnavailableReason;
		}

		HiddenOpenGLContext(const HiddenOpenGLContext&) = delete;
		HiddenOpenGLContext& operator=(const HiddenOpenGLContext&) = delete;

	private:
		void Cleanup()
		{
			if (m_RendererInitialized)
			{
				TomCat::FontManager::Get().ReleaseAll();
				TomCat::AssetManager::Get().ReleaseAll();
				TomCat::Renderer::Shutdown();
				m_RendererInitialized = false;
			}
			if (m_Window)
			{
				glfwDestroyWindow(m_Window);
				m_Window = nullptr;
			}
			if (m_GLFWInitialized)
			{
				glfwTerminate();
				m_GLFWInitialized = false;
			}
		}

		GLFWwindow* m_Window = nullptr;
		bool m_GLFWInitialized = false;
		bool m_RendererInitialized = false;
		std::string m_UnavailableReason;
	};

	std::vector<uint8_t> CaptureRuntimeUI(TomCat::Scene& scene, uint32_t width,
		uint32_t height, float dpi)
	{
		TomCat::FramebufferSpecification specification;
		specification.Width = width;
		specification.Height = height;
		specification.Attachments = { TomCat::FramebufferTextureFormat::RGBA8 };
		TomCat::Ref<TomCat::Framebuffer> framebuffer =
			TomCat::Framebuffer::Create(specification);
		RequireUI(framebuffer != nullptr,
			"could not create the Runtime UI screenshot framebuffer");
		framebuffer->Bind();
		TomCat::RenderCommand::SetClearColor({ 8.0f / 255.0f, 12.0f / 255.0f,
			18.0f / 255.0f, 1.0f });
		TomCat::RenderCommand::Clear();
		TomCat::RuntimeUISystem::RenderScreen(scene, width, height, dpi);
		glFinish();
		std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4u);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, static_cast<GLsizei>(width),
			static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		const GLenum readError = glGetError();
		framebuffer->Unbind();
		RequireUI(readError == GL_NO_ERROR,
			"OpenGL failed to read the Runtime UI RGBA screenshot");
		return pixels;
	}

	std::vector<uint8_t> CaptureEditModeGamePreview(TomCat::Scene& scene,
		uint32_t width, uint32_t height)
	{
		TomCat::FramebufferSpecification specification;
		specification.Width = width;
		specification.Height = height;
		specification.Attachments = { TomCat::FramebufferTextureFormat::RGBA8 };
		TomCat::Ref<TomCat::Framebuffer> framebuffer =
			TomCat::Framebuffer::Create(specification);
		RequireUI(framebuffer != nullptr,
			"could not create the edit-mode Game preview framebuffer");
		framebuffer->Bind();
		TomCat::RenderCommand::SetClearColor({ 8.0f / 255.0f, 12.0f / 255.0f,
			18.0f / 255.0f, 1.0f });
		TomCat::RenderCommand::Clear();
		scene.OnViewportResize(width, height);
		scene.OnRenderRuntime();
		glFinish();
		std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4u);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, static_cast<GLsizei>(width),
			static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		const GLenum readError = glGetError();
		framebuffer->Unbind();
		RequireUI(readError == GL_NO_ERROR,
			"OpenGL failed to read the edit-mode Game preview screenshot");
		return pixels;
	}

	std::vector<uint8_t> CaptureEditorUI(TomCat::Scene& scene,
		uint32_t targetWidth, uint32_t targetHeight,
		TomCat::EditorCamera& camera)
	{
		TomCat::FramebufferSpecification specification;
		specification.Width = targetWidth;
		specification.Height = targetHeight;
		specification.Attachments = { TomCat::FramebufferTextureFormat::RGBA8 };
		TomCat::Ref<TomCat::Framebuffer> framebuffer =
			TomCat::Framebuffer::Create(specification);
		RequireUI(framebuffer != nullptr,
			"could not create the Editor UI screenshot framebuffer");
		framebuffer->Bind();
		TomCat::RenderCommand::SetClearColor({ 8.0f / 255.0f, 12.0f / 255.0f,
			18.0f / 255.0f, 1.0f });
		TomCat::RenderCommand::Clear();
		camera.SetViewportSize(static_cast<float>(targetWidth),
			static_cast<float>(targetHeight));
		scene.OnUpdateEditor(TomCat::Timestep(0.0f), camera.GetRenderView());
		glFinish();
		std::vector<uint8_t> pixels(
			static_cast<size_t>(targetWidth) * targetHeight * 4u);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, static_cast<GLsizei>(targetWidth),
			static_cast<GLsizei>(targetHeight), GL_RGBA, GL_UNSIGNED_BYTE,
			pixels.data());
		const GLenum readError = glGetError();
		framebuffer->Unbind();
		RequireUI(readError == GL_NO_ERROR,
			"OpenGL failed to read the Editor UI RGBA screenshot");
		return pixels;
	}

	std::vector<uint8_t> CaptureWorldText(TomCat::Scene& scene, uint32_t width,
		uint32_t height, const TomCat::Camera& camera,
		const glm::mat4& cameraTransform)
	{
		TomCat::FramebufferSpecification specification;
		specification.Width = width;
		specification.Height = height;
		specification.Attachments = { TomCat::FramebufferTextureFormat::RGBA8 };
		TomCat::Ref<TomCat::Framebuffer> framebuffer =
			TomCat::Framebuffer::Create(specification);
		RequireUI(framebuffer != nullptr,
			"could not create the World Text screenshot framebuffer");
		framebuffer->Bind();
		TomCat::RenderCommand::SetClearColor({ 8.0f / 255.0f, 12.0f / 255.0f,
			18.0f / 255.0f, 1.0f });
		TomCat::RenderCommand::Clear();
		TomCat::Renderer2D::BeginScene(camera, cameraTransform);
		TomCat::RuntimeUISystem::RenderWorldText(scene);
		TomCat::Renderer2D::EndScene();
		glFinish();
		std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4u);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, static_cast<GLsizei>(width),
			static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		const GLenum readError = glGetError();
		framebuffer->Unbind();
		RequireUI(readError == GL_NO_ERROR,
			"OpenGL failed to read the World Text RGBA screenshot");
		return pixels;
	}

	struct PixelBounds
	{
		uint32_t MinimumX = 0;
		uint32_t MaximumX = 0;
		uint32_t Count = 0;
	};

	class UICallbackRuntime final : public TomCat::Scripting::IScriptRuntime
	{
	public:
		using ScriptStatus = TomCat::Scripting::ScriptStatus;
		bool IsReady() const override { return true; }
		ScriptStatus CreateSceneRuntime(uint64_t, uint64_t) override
		{ return ScriptStatus::Success; }
		ScriptStatus InstantiateAll(std::span<const TomCat::Scripting::NativeScriptAttachmentV1>) override
		{ return ScriptStatus::Success; }
		ScriptStatus ApplySerializedFields(std::string_view) override
		{ return ScriptStatus::Success; }
		ScriptStatus InvokeCreateAll() override { return ScriptStatus::Success; }
		ScriptStatus InvokeMethod(uint64_t attachmentId,
			std::string_view methodName) override
		{
			Invocations.emplace_back(attachmentId, methodName);
			Calls.emplace_back("InvokeMethod");
			return ScriptStatus::Success;
		}
		ScriptStatus SetEnabled(uint64_t, bool) override
		{ return ScriptStatus::Success; }
		ScriptStatus UpdateAll(float) override
		{ Calls.emplace_back("UpdateAll"); return ScriptStatus::Success; }
		ScriptStatus FixedUpdateAll(float) override { return ScriptStatus::Success; }
		ScriptStatus DispatchPhysicsEvents(
			std::span<const TomCat::Scripting::NativePhysicsEventV1>) override
		{ return ScriptStatus::Success; }
		ScriptStatus DestroyAll() override { return ScriptStatus::Success; }

		std::vector<std::pair<uint64_t, std::string>> Invocations;
		std::vector<std::string> Calls;
	};

	PixelBounds FindContentBounds(const std::vector<uint8_t>& pixels,
		uint32_t width, uint32_t height)
	{
		PixelBounds bounds{ width, 0, 0 };
		for (uint32_t y = 0; y < height; ++y)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				const size_t offset = (static_cast<size_t>(y) * width + x) * 4u;
				if (pixels[offset] == 8 && pixels[offset + 1] == 12
					&& pixels[offset + 2] == 18)
					continue;
				bounds.MinimumX = std::min(bounds.MinimumX, x);
				bounds.MaximumX = std::max(bounds.MaximumX, x);
				++bounds.Count;
			}
		}
		return bounds;
	}

	uint8_t ScreenshotClass(const uint8_t* pixel)
	{
		if (pixel[0] < 20 && pixel[1] < 24 && pixel[2] < 30)
			return 0;
		if (pixel[0] > 120 && pixel[0] > pixel[1] * 2)
			return 1;
		if (pixel[1] > 120 && pixel[1] > pixel[0] * 2)
			return 2;
		if (pixel[2] > 100 && pixel[2] > pixel[0] * 2)
			return 3;
		if (pixel[0] > 170 && pixel[1] > 170 && pixel[2] > 170)
			return 4;
		return 5;
	}

	uint64_t ScreenshotGoldenHash(std::span<const uint8_t> pixels,
		uint32_t width, uint32_t height)
	{
		uint64_t hash = 1469598103934665603ull;
		for (uint32_t row = 0; row < 45; ++row)
		{
			for (uint32_t column = 0; column < 80; ++column)
			{
				const uint32_t x = std::min(width - 1,
					static_cast<uint32_t>((column + 0.37) * width / 80.0));
				const uint32_t y = std::min(height - 1,
					static_cast<uint32_t>((row + 0.41) * height / 45.0));
				const size_t offset = (static_cast<size_t>(y) * width + x) * 4u;
				hash ^= ScreenshotClass(pixels.data() + offset);
				hash *= 1099511628211ull;
			}
		}
		return hash;
	}

	void TestUTF8AndDeterministicFontAtlas()
	{
		const TomCat::AssetHandle defaultFont =
			TomCat::GetDefaultRuntimeFontHandle();
		const TomCat::BuiltInFontAsset* builtInFont =
			TomCat::FindBuiltInFontAsset(defaultFont);
		RequireUI(static_cast<uint64_t>(defaultFont)
				== TomCat::BuiltInLegacyRuntimeFontHandleValue
			&& builtInFont && builtInFont->Name == "Legacy Runtime"
			&& TomCat::TextRenderer{}.Font == defaultFont
			&& TomCat::UIText{}.Font == defaultFont,
			"runtime text components do not default to the stable built-in font");
		bool valid = false;
		const std::vector<uint32_t> decoded = TomCat::FontAtlasBuilder::DecodeUTF8(
			MixedUTF8, &valid);
		RequireUI(valid && std::find(decoded.begin(), decoded.end(), 0x4e2du)
			!= decoded.end() && std::find(decoded.begin(), decoded.end(), 0x6587u)
			!= decoded.end() && std::find(decoded.begin(), decoded.end(), 0x1f600u)
			!= decoded.end(), "UTF-8 Chinese/English/emoji decoding failed");
		const std::string malformed("\xf0\x28\x8c\x28", 4);
		const std::vector<uint32_t> repaired =
			TomCat::FontAtlasBuilder::DecodeUTF8(malformed, &valid);
		RequireUI(!valid && !repaired.empty()
			&& repaired.front() == TomCat::FontAtlasBuilder::ReplacementCodepoint,
			"malformed UTF-8 did not produce a replacement glyph");
		const std::filesystem::path fontPath = TomCat::GetBuiltInFontAssetPath(
			TomCat::GetDefaultRuntimeFontHandle());
		RequireUI(!fontPath.empty(), "could not locate OpenSans font fixture");
		const std::vector<uint8_t> bytes = ReadBinary(fontPath);
		const std::vector<uint32_t> requested(decoded.begin(), decoded.end());
		TomCat::FontAtlasData first, second;
		RequireUI(TomCat::FontAtlasBuilder::Build(bytes, requested, first)
			&& TomCat::FontAtlasBuilder::Build(bytes, requested, second),
			"valid OpenSans font did not build an atlas");
		RequireUI(first.DeterministicHash == second.DeterministicHash
			&& first.Width == second.Width && first.Height == second.Height
			&& first.PixelsRGBA == second.PixelsRGBA,
			"font atlas output is not deterministic");
		const TomCat::FontGlyph* latin = first.Find('T');
		const TomCat::FontGlyph* chinese = first.Find(0x4e2d);
		const TomCat::FontGlyph* emoji = first.Find(0x1f600);
		RequireUI(latin && !latin->UsesFallback && chinese && chinese->UsesFallback
			&& emoji && emoji->UsesFallback,
			"source, missing CJK, or emoji fallback glyph selection is wrong");

		// The built-in CJK fallback supplies real glyphs for Chinese in a font
		// chain behind OpenSans, while Latin still comes from OpenSans.
		const TomCat::BuiltInFontAsset* cjk = TomCat::FindBuiltInFontAsset(
			TomCat::AssetHandle(TomCat::BuiltInCjkFallbackFontHandleValue));
		RequireUI(cjk && TomCat::IsBuiltInAssetHandleValue(
				TomCat::BuiltInCjkFallbackFontHandleValue),
			"the built-in CJK fallback font is not registered");
		const std::filesystem::path cjkPath = TomCat::GetBuiltInFontAssetPath(
			TomCat::AssetHandle(TomCat::BuiltInCjkFallbackFontHandleValue));
		RequireUI(!cjkPath.empty(), "could not locate the built-in CJK fallback font");
		const std::vector<uint8_t> builtInCjkBytes = ReadBinary(cjkPath);
		const std::array<std::span<const uint8_t>, 2> builtInChain = {
			std::span<const uint8_t>(bytes), std::span<const uint8_t>(builtInCjkBytes) };
		TomCat::FontAtlasData builtInChained;
		RequireUI(TomCat::FontAtlasBuilder::Build(builtInChain, requested, builtInChained),
			"OpenSans + Noto Sans SC chain did not build an atlas");
		const TomCat::FontGlyph* builtInLatin = builtInChained.Find('T');
		const TomCat::FontGlyph* builtInChinese = builtInChained.Find(0x4e2d);
		const TomCat::FontGlyph* builtInChinese2 = builtInChained.Find(0x6587);
		RequireUI(builtInLatin && builtInLatin->SourceIndex == 0
			&& builtInChinese && builtInChinese->SourceIndex == 1
			&& !builtInChinese->IsProceduralFallback && builtInChinese->AlphaCoverage > 0
			&& builtInChinese2 && builtInChinese2->SourceIndex == 1
			&& !builtInChinese2->IsProceduralFallback && builtInChinese2->AlphaCoverage > 0,
			"the built-in CJK fallback did not supply real Chinese glyphs");
		for (const auto& [codepoint, glyph] : first.Glyphs)
		{
			if (glyph.AlphaCoverage == 0)
				continue;
			const uint32_t left = static_cast<uint32_t>(std::lround(
				glyph.UVMin.x * static_cast<float>(first.Width)));
			const uint32_t right = static_cast<uint32_t>(std::lround(
				glyph.UVMax.x * static_cast<float>(first.Width)));
			const uint32_t bottom = static_cast<uint32_t>(std::lround(
				glyph.UVMin.y * static_cast<float>(first.Height)));
			const uint32_t top = static_cast<uint32_t>(std::lround(
				glyph.UVMax.y * static_cast<float>(first.Height)));
			RequireUI(left < right && bottom < top && right <= first.Width
				&& top <= first.Height,
				"font glyph UV rectangle escaped its atlas");
			uint32_t sampledCoverage = 0;
			for (uint32_t y = bottom; y < top; ++y)
			{
				for (uint32_t x = left; x < right; ++x)
				{
					const size_t alpha = (static_cast<size_t>(y) * first.Width
						+ x) * 4u + 3u;
					if (first.PixelsRGBA[alpha] != 0)
						++sampledCoverage;
				}
			}
			RequireUI(sampledCoverage == glyph.AlphaCoverage,
				"font glyph UVs did not address their rasterized atlas pixels");
		}

		const std::vector<uint8_t> cjkBytes =
			DecodeBase64(SyntheticCJKFontBase64);
		const std::vector<uint8_t> emojiBytes =
			DecodeBase64(SyntheticEmojiFontBase64);
		const std::array<std::span<const uint8_t>, 3> sourceChain = {
			std::span<const uint8_t>(bytes),
			std::span<const uint8_t>(cjkBytes),
			std::span<const uint8_t>(emojiBytes)
		};
		TomCat::FontAtlasData chained, chainedAgain;
		RequireUI(TomCat::FontAtlasBuilder::Build(sourceChain, requested, chained)
			&& TomCat::FontAtlasBuilder::Build(
				sourceChain, requested, chainedAgain),
			"primary/CJK/emoji font chain did not build an atlas");
		latin = chained.Find('T');
		chinese = chained.Find(0x4e2d);
		const TomCat::FontGlyph* secondChinese = chained.Find(0x6587);
		emoji = chained.Find(0x1f600);
		RequireUI(chained.DeterministicHash == chainedAgain.DeterministicHash
			&& chained.PixelsRGBA == chainedAgain.PixelsRGBA
			&& latin && latin->SourceIndex == 0 && !latin->UsesFallback
			&& latin->AlphaCoverage > 0
			&& chinese && secondChinese
			&& chinese->SourceIndex == 1 && secondChinese->SourceIndex == 1
			&& chinese->UsesFallback && secondChinese->UsesFallback
			&& !chinese->IsProceduralFallback
			&& chinese->AlphaCoverage > 0 && secondChinese->AlphaCoverage > 0
			&& emoji && emoji->SourceIndex == 2 && emoji->UsesFallback
			&& !emoji->IsProceduralFallback && emoji->AlphaCoverage > 0,
			"font chain did not rasterize real Latin/CJK/emoji glyphs in order");

		std::vector<uint32_t> excessive;
		excessive.reserve(70000);
		for (uint32_t value = 0x1000; excessive.size() < 70000; ++value)
			if (value < 0xd800 || value > 0xdfff)
				excessive.push_back(value);
		TomCat::FontAtlasData unchanged;
		unchanged.Width = 7;
		RequireUI(!TomCat::FontAtlasBuilder::Build(
			std::span<const uint8_t>{}, excessive, unchanged)
			&& unchanged.Width == 7,
			"oversized codepoint set was not rejected transactionally");

		const TomCat::TextLayoutResult normal = TomCat::TextLayoutEngine::Build(
			first, "TomCat", 24.0f, 0.0f, TomCat::TextAlignment::Left);
		const TomCat::TextLayoutResult dpi150 = TomCat::TextLayoutEngine::Build(
			first, "TomCat", 36.0f, 0.0f, TomCat::TextAlignment::Left);
		RequireUI(normal.Width > 0.0f && Near(dpi150.Width, normal.Width * 1.5f)
			&& Near(dpi150.Height, normal.Height * 1.5f),
			"UIText font metrics did not scale with Canvas DPI");
		{
			// Repeated identical layouts are served from the memo cache and
			// return exactly what an uncached build produces.
			const auto before = TomCat::TextLayoutEngine::GetCacheStats();
			const TomCat::TextLayoutResult cached = TomCat::TextLayoutEngine::Build(
				first, "TomCat", 24.0f, 0.0f, TomCat::TextAlignment::Left);
			const TomCat::TextLayoutResult uncached = TomCat::TextLayoutEngine::BuildUncached(
				first, "TomCat", 24.0f, 0.0f, TomCat::TextAlignment::Left);
			const auto after = TomCat::TextLayoutEngine::GetCacheStats();
			RequireUI(after.Hits == before.Hits + 1 && after.Misses == before.Misses
				&& cached.Width == uncached.Width && cached.Height == uncached.Height
				&& cached.Glyphs.size() == uncached.Glyphs.size()
				&& cached.Carets.size() == uncached.Carets.size(),
				"text layout cache missed an identical request or changed its result");
			(void)TomCat::TextLayoutEngine::Build(first, "TomCat", 25.0f, 0.0f, TomCat::TextAlignment::Left);
			RequireUI(TomCat::TextLayoutEngine::GetCacheStats().Misses == after.Misses + 1,
				"text layout cache reused a result for a different font size");
		}
		auto glyphsFitLine = [](const TomCat::TextLayoutResult& layout)
		{
			return !layout.Glyphs.empty() && std::all_of(layout.Glyphs.begin(),
				layout.Glyphs.end(), [&layout](const TomCat::TextGlyphQuad& glyph)
				{
					return glyph.Rect.Y >= -0.01f
						&& glyph.Rect.Y + glyph.Rect.Height
							<= layout.Height + 0.01f;
				});
		};
		RequireUI(glyphsFitLine(normal),
			"OpenSans glyph baseline escaped the first line and would be clipped");

		const std::array<uint32_t, 1> missingGlyph = { 0x4e2du };
		TomCat::FontAtlasData proceduralAtlas;
		RequireUI(TomCat::FontAtlasBuilder::Build(
			std::span<const uint8_t>{}, missingGlyph, proceduralAtlas),
			"procedural fallback atlas could not be built");
		const TomCat::TextLayoutResult proceduralLayout =
			TomCat::TextLayoutEngine::Build(proceduralAtlas, "\xe4\xb8\xad",
				24.0f, 0.0f, TomCat::TextAlignment::Left);
		RequireUI(glyphsFitLine(proceduralLayout),
			"procedural replacement glyph escaped the first line and was clipped");
	}

	void TestLayoutClippingAspectAndInput()
	{
		// Activation is the master switch of the Scene view; the hierarchy
		// eye only hides still-active entities from editing. Every state of
		// the two flags must resolve through IsVisibleInEditorScene.
		{
			TomCat::Scene scene;
			TomCat::Entity parent = scene.CreateEntity("Gate parent");
			TomCat::Entity child = scene.CreateEntity("Gate child");
			RequireUI(scene.SetParent(child, parent), "gate fixture parent failed");
			RequireUI(scene.IsVisibleInEditorScene(parent) && scene.IsVisibleInEditorScene(child),
				"an active, unhidden entity must be visible in the Scene view");
			RequireUI(scene.SetEditorHidden(parent, true),
				"could not editor-hide the gate parent");
			RequireUI(!scene.IsVisibleInEditorScene(parent) && !scene.IsVisibleInEditorScene(child),
				"the eye must hide an active entity and its children from the Scene view");
			RequireUI(scene.SetEditorHidden(parent, false),
				"could not restore the gate parent");
			parent.GetComponent<TomCat::Tag>().ActiveSelf = false;
			RequireUI(!scene.IsVisibleInEditorScene(parent) && !scene.IsVisibleInEditorScene(child),
				"an unchecked entity must be gone from the Scene view regardless of the eye");
			parent.GetComponent<TomCat::Tag>().ActiveSelf = true;
			RequireUI(scene.IsVisibleInEditorScene(parent),
				"re-checking the entity must bring it back to the Scene view");
			RequireUI(scene.SetEditorHidden(parent, true), "could not re-hide for the final gate state");
			parent.GetComponent<TomCat::Tag>().ActiveSelf = false;
			RequireUI(!scene.IsVisibleInEditorScene(parent),
				"unchecking must dominate an open-or-closed eye");
		}
		UIFixture fixture = BuildUIFixture();
		fixture.Canvas.GetComponent<TomCat::Tag>().ActiveSelf = false;
		const TomCat::RuntimeUILayoutSnapshot inactiveGameplay =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f);
		const TomCat::RuntimeUILayoutSnapshot inactiveEditor =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f,
				TomCat::RuntimeUIVisibilityMode::Editor);
		RequireUI(inactiveGameplay.RenderOrder.empty()
			&& inactiveEditor.RenderOrder.empty(),
			"an unchecked entity must leave the Scene view as well");
		fixture.Canvas.GetComponent<TomCat::Tag>().ActiveSelf = true;
		RequireUI(fixture.Scene->SetEditorHidden(fixture.Canvas, true),
			"could not hide the Runtime UI fixture in the Scene view");
		const TomCat::RuntimeUILayoutSnapshot hiddenGameplay =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f);
		const TomCat::RuntimeUILayoutSnapshot hiddenEditor =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f,
				TomCat::RuntimeUIVisibilityMode::Editor);
		RequireUI(hiddenGameplay.Rectangles.contains(fixture.Canvas.GetUUID())
			&& hiddenGameplay.Rectangles.contains(fixture.First.GetUUID())
			&& hiddenEditor.RenderOrder.empty(),
			"editor-only hidden state leaked into gameplay UI visibility");
		RequireUI(fixture.Scene->SetEditorHidden(fixture.Canvas, false),
			"could not restore the Runtime UI fixture Scene visibility");
		TomCat::Entity stretched = fixture.Scene->CreateEntityWithUUID(
			TomCat::UUID(10006), "Stretched pivot probe");
		auto& stretchedRect = stretched.AddComponent<TomCat::RectTransform>();
		stretchedRect.AnchorMin = { 0.25f, 0.25f };
		stretchedRect.AnchorMax = { 0.75f, 0.75f };
		stretchedRect.Pivot = { 0.0f, 1.0f };
		stretchedRect.SizeDelta = { 0.0f, 0.0f };
		RequireUI(fixture.Scene->SetParent(stretched, fixture.Canvas),
			"could not parent stretched RectTransform probe");
		struct Viewport { uint32_t Width; uint32_t Height; float BaseScale; };
		const Viewport viewports[] = {
			{ 1920, 1080, 1.0f },
			{ 1440, 1080, std::sqrt(0.75f) },
			{ 2560, 1080, std::sqrt(4.0f / 3.0f) }
		};
		for (const Viewport& viewport : viewports)
		{
			for (float dpi : { 96.0f, 144.0f, 192.0f })
			{
				const float scale = viewport.BaseScale * dpi / 96.0f;
				const TomCat::RuntimeUILayoutSnapshot first =
					TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene,
						viewport.Width, viewport.Height, dpi);
				const TomCat::RuntimeUILayoutSnapshot second =
					TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene,
						viewport.Width, viewport.Height, dpi);
				const TomCat::UIRect panel = first.Rectangles.at(TomCat::UUID(10002));
				const TomCat::UIRect button = first.Rectangles.at(TomCat::UUID(10003));
				const TomCat::UIRect clipped = first.Clips.at(TomCat::UUID(10004));
				const TomCat::UIRect stretchedValue = first.Rectangles.at(
					TomCat::UUID(10006));
				RequireUI(Near(first.Scales.at(TomCat::UUID(10001)), scale)
					&& Near(panel.Width, 400.0f * scale)
					&& Near(panel.Height, 100.0f * scale)
					&& Near(panel.X, (viewport.Width - panel.Width) * 0.5f)
					&& Near(panel.Y, (viewport.Height - panel.Height) * 0.5f),
					"16:9/4:3/ultrawide or DPI Canvas layout is wrong");
				RequireUI(Near(button.X, panel.X + 10.0f * scale)
					&& Near(button.Y, panel.Y + 30.0f * scale)
					&& Near(button.Width, 120.0f * scale)
					&& Near(button.Height, 60.0f * scale)
					&& Near(clipped.Height, 25.0f * scale),
					"layout group or Rect clipping geometry is wrong");
				RequireUI(Near(stretchedValue.X, viewport.Width * 0.25f)
					&& Near(stretchedValue.Y, viewport.Height * 0.25f)
					&& Near(stretchedValue.Width, viewport.Width * 0.5f)
					&& Near(stretchedValue.Height, viewport.Height * 0.5f),
					"stretched RectTransform did not apply Pivot inside its anchor range");
				RequireUI(first.Rectangles.at(TomCat::UUID(10003)).X
					== second.Rectangles.at(TomCat::UUID(10003)).X
					&& first.Clips.at(TomCat::UUID(10004)).Height
					== second.Clips.at(TomCat::UUID(10004)).Height,
					"Runtime UI layout is not deterministic");
			}
		}

		TomCat::UIImageGeometry geometry;
		RequireUI(TomCat::RuntimeUISystem::BuildImageGeometry(
			{ 0.0f, 0.0f, 200.0f, 100.0f }, { 75.0f, 0.0f, 50.0f, 100.0f },
			1.0f, { 0.25f, 0.5f }, { 0.75f, 1.0f }, true, geometry)
			&& Near(geometry.Rect.X, 75.0f) && Near(geometry.Rect.Width, 50.0f)
			&& Near(geometry.UVMin.x, 0.375f) && Near(geometry.UVMax.x, 0.625f),
			"UIImage PreserveAspect/sub-sprite UV clipping composition is wrong");
		const glm::vec2 mapped = TomCat::RuntimeUISystem::MapPointerToViewport(
			{ 470.0f, 350.0f }, { 400.0f, 300.0f });
		RequireUI(mapped == glm::vec2(70.0f, 50.0f),
			"Editor Game viewport pointer-origin mapping is wrong");

		const TomCat::RuntimeUILayoutSnapshot layout =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f);
		const TomCat::UIRect firstRect = layout.Rectangles.at(TomCat::UUID(10003));
		const TomCat::UIRect secondRect = layout.Rectangles.at(TomCat::UUID(10004));
		const TomCat::UIRect secondVisible = TomCat::UIRect::Intersect(secondRect,
			layout.Clips.at(TomCat::UUID(10004)));
		TomCat::RuntimeUIInputFrame input;
		input.PointerPosition = { firstRect.X + 10.0f,
			1080.0f - (firstRect.Y + 10.0f) };
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.First.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& !TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UI hover did not focus deterministically or suppressed Gameplay");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"idle UIEventSystem permanently captured Gameplay input");
		input.PointerPosition = { firstRect.X + 10.0f,
			1080.0f - (firstRect.Y + 10.0f) };
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UI pointer press did not capture Gameplay for its frame");
		input.MousePressed = false;
		input.MouseHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UI pointer hold did not retain Gameplay capture");
		input.MouseHeld = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured()
			&& TomCat::RuntimeUISystem::WasButtonClicked(fixture.First)
			&& TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 1,
			"mouse release did not capture or click the focused button");

		TomCat::Entity overlay = fixture.Scene->CreateEntityWithUUID(
			TomCat::UUID(10005), "Raycast overlay");
		auto& overlayRect = overlay.AddComponent<TomCat::RectTransform>();
		overlayRect.AnchorMin = overlayRect.AnchorMax = { 0.0f, 0.0f };
		overlayRect.Pivot = { 0.0f, 0.0f };
		overlayRect.AnchoredPosition = { firstRect.X, firstRect.Y };
		overlayRect.SizeDelta = { firstRect.Width, firstRect.Height };
		auto& overlayImage = overlay.AddComponent<TomCat::UIImage>();
		auto& overlayText = overlay.AddComponent<TomCat::UIText>();
		overlayText.RaycastTarget = true;
		RequireUI(fixture.Scene->SetParent(overlay, fixture.Canvas),
			"could not parent Runtime UI raycast overlay");
		input = {};
		input.PointerPosition = { firstRect.X + 10.0f,
			1080.0f - (firstRect.Y + 10.0f) };
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!fixture.First.GetComponent<TomCat::UIButton>().RuntimePressed
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"topmost UIImage raycast target did not block the button below");
		overlayImage.RaycastTarget = false;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!fixture.First.GetComponent<TomCat::UIButton>().RuntimePressed,
			"topmost UIText raycast target did not block the button below");
		overlayText.RaycastTarget = false;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.First.GetComponent<TomCat::UIButton>().RuntimePressed,
			"RaycastTarget=false overlay did not pass through to the button below");
		input.MousePressed = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 2,
			"raycast pass-through did not complete the underlying button click");

		input = {};
		input.KeyboardMoveNext = true;
		input.KeyboardMoveNextHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.Second.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard navigation press did not move focus or capture Gameplay");
		input = {};
		input.KeyboardMoveNextHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.Second.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard navigation hold repeated or lost Gameplay ownership");
		input = {};
		input.KeyboardMoveNextReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.Second.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard navigation release frame was not owned by Runtime UI");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard navigation ownership survived its release frame");
		input = {};
		input.KeyboardMoveNext = true;
		input.KeyboardMoveNextHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.First.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"next keyboard navigation press did not start a new UI interaction");
		input = {};
		input.KeyboardMoveNextReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		input = {};
		input.KeyboardSubmit = true;
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 3
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard submit press did not click or capture Gameplay");
		input = {};
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 3
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"held keyboard submit repeated its click or lost Gameplay ownership");
		input = {};
		input.KeyboardSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 3
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard submit release repeated its click or leaked to Gameplay");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard submit ownership survived its release frame");
		input = {};
		input.KeyboardSubmit = true;
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 4
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"next keyboard submit press did not produce one new click");
		input = {};
		input.KeyboardSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		input = {};
		input.GamepadMovePrevious = true;
		input.GamepadMovePreviousHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.Second.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad navigation press did not move focus or capture Gameplay");
		input = {};
		input.GamepadMovePreviousHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.Second.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad navigation hold repeated or lost Gameplay ownership");
		input = {};
		input.GamepadMovePreviousReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad navigation release frame was not owned by Runtime UI");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad navigation ownership survived its release frame");
		input = {};
		input.GamepadMovePrevious = true;
		input.GamepadMovePreviousHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(fixture.First.GetComponent<TomCat::UIButton>().RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"next gamepad navigation press did not start a new UI interaction");
		input = {};
		input.GamepadMovePreviousReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		input = {};
		input.GamepadSubmit = true;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 5
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad submit press did not click or capture Gameplay");
		input = {};
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 5
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"held gamepad submit repeated its click or lost Gameplay ownership");
		input = {};
		input.GamepadSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 5
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad submit release repeated its click or leaked to Gameplay");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad submit ownership survived its release frame");
		input = {};
		input.GamepadSubmit = true;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::GetButtonClickSerial(fixture.First) == 6,
			"next gamepad submit press did not produce one new click");
		input = {};
		input.GamepadSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		auto& firstButton = fixture.First.GetComponent<TomCat::UIButton>();
		auto& secondButton = fixture.Second.GetComponent<TomCat::UIButton>();
		firstButton.RuntimeFocused = true;
		secondButton.RuntimeFocused = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(firstButton.RuntimeFocused && !secondButton.RuntimeFocused,
			"Runtime UI did not repair duplicate focus deterministically");
		input = {};
		input.KeyboardSubmit = true;
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"focused control did not acquire keyboard Submit ownership");
		firstButton.RuntimePressed = true;
		firstButton.Enabled = false;
		input = {};
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!firstButton.RuntimeFocused && !firstButton.RuntimePressed
			&& secondButton.RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"disabled focused button retained state or transferred its held input");
		input = {};
		input.KeyboardSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"disabled focused button leaked its owned keyboard release to Gameplay");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"disabled focused button kept ownership after keyboard release");
		firstButton.Enabled = true;
		RequireUI(TomCat::RuntimeUISystem::FocusButton(*fixture.Scene, fixture.First),
			"could not focus first button for pointer-refocus ownership regression");

		input = {};
		input.GamepadSubmit = true;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		input = {};
		input.GamepadSubmitHeld = true;
		input.MousePressed = true;
		input.PointerPosition = { secondVisible.X + secondVisible.Width * 0.5f,
			1080.0f - (secondVisible.Y + secondVisible.Height * 0.5f) };
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(secondButton.RuntimeFocused
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"mouse refocus transferred an already-owned gamepad Submit to Gameplay");
		input.MousePressed = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		input = {};
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"mouse refocus ended held gamepad ownership before physical release");
		input = {};
		input.GamepadSubmitReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"mouse-refocused gamepad release frame leaked to Gameplay");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"mouse-refocused gamepad ownership survived physical release");

		input = {};
		input.GamepadSubmit = true;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad Submit did not acquire ownership before focus loss");
		input = {};
		input.WindowFocused = false;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"window focus loss did not clear gamepad ownership");
		input = {};
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"held gamepad input reacquired ownership after window focus returned");

		input = {};
		input.KeyboardSubmit = true;
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"keyboard Submit did not acquire ownership before scene stop");
		fixture.Scene->OnRuntimeStop();
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"scene stop did not clear Runtime UI control ownership");
		input = {};
		input.KeyboardSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"held keyboard input reacquired ownership after scene stop");

		input = {};
		input.GamepadSubmit = true;
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"gamepad Submit did not acquire ownership before scene switch");
		UIFixture switched = BuildUIFixture();
		input = {};
		input.GamepadSubmitHeld = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*switched.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"scene switch transferred held gamepad ownership to the next scene");

		fixture.Canvas.GetComponent<TomCat::UIEventSystem>().ConsumeGameplayInput = false;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UIEventSystem ConsumeGameplayInput=false still captured Gameplay");
	}

	void TestRectTransformTransformAndHitTesting()
	{
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity canvas = scene->CreateEntityWithUUID(
			TomCat::UUID(10101), "Transform Canvas");
		auto& canvasComponent = canvas.AddComponent<TomCat::Canvas>();
		canvasComponent.ReferenceResolution = { 1920.0f, 1080.0f };
		canvas.AddComponent<TomCat::UIEventSystem>();

		TomCat::Entity button = scene->CreateEntityWithUUID(
			TomCat::UUID(10102), "Transformed Button");
		auto& rectTransform = button.AddComponent<TomCat::RectTransform>();
		rectTransform.AnchorMin = rectTransform.AnchorMax = { 0.5f, 0.5f };
		rectTransform.Pivot = { 0.25f, 0.75f };
		rectTransform.AnchoredPosition = { 60.0f, -30.0f };
		rectTransform.SizeDelta = { 160.0f, 40.0f };
		button.AddComponent<TomCat::UIImage>();
		button.AddComponent<TomCat::UIButton>();
		RequireUI(scene->SetParent(button, canvas),
			"could not parent transformed Runtime UI button");
		auto& authoredTransform = button.GetComponent<TomCat::Transform>();
		authoredTransform._LocalRotation.z = glm::radians(90.0f);
		authoredTransform._LocalScale = { 1.5f, 0.5f, 1.0f };

		const TomCat::RuntimeUILayoutSnapshot layout =
			TomCat::RuntimeUISystem::BuildLayout(*scene, 1920, 1080, 96.0f);
		const TomCat::UIRect rectangle = layout.Rectangles.at(button.GetUUID());
		const glm::mat4 transform = layout.Transforms.at(button.GetUUID());
		const glm::vec2 pivot(rectangle.X + rectangle.Width * rectTransform.Pivot.x,
			rectangle.Y + rectangle.Height * rectTransform.Pivot.y);
		const glm::vec4 transformedPivot = transform * glm::vec4(pivot, 0.0f, 1.0f);
		RequireUI(Near(transformedPivot.x, pivot.x)
			&& Near(transformedPivot.y, pivot.y),
			"RectTransform rotation/scale did not preserve its Pivot");

		const glm::vec2 sample = pivot + glm::vec2(20.0f, 8.0f);
		const glm::vec4 transformedSample = transform
			* glm::vec4(sample, 0.0f, 1.0f);
		// Scale (20, 8) to (30, 4), then rotate it 90 degrees around Pivot.
		RequireUI(Near(transformedSample.x, pivot.x - 4.0f)
			&& Near(transformedSample.y, pivot.y + 30.0f),
			"RectTransform rotation/scale matrix was not composed around Pivot");

		auto toPointer = [](const glm::vec2& bottomLeftPoint)
		{
			return glm::vec2(bottomLeftPoint.x, 1080.0f - bottomLeftPoint.y);
		};
		// This point is inside the authored axis-aligned rectangle, but its inverse
		// transformed point lies above the button. It must not use the stale AABB.
		const glm::vec2 localOutside = pivot + glm::vec2(0.0f, 20.0f);
		const glm::vec4 visuallyOutside = transform
			* glm::vec4(localOutside, 0.0f, 1.0f);
		RequireUI(rectangle.Contains(glm::vec2(visuallyOutside)),
			"transformed hit-test negative probe no longer overlaps the source AABB");
		TomCat::RuntimeUIInputFrame input;
		input.PointerPosition = toPointer(glm::vec2(visuallyOutside));
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*scene, 1920, 1080, 96.0f, input);
		RequireUI(!button.GetComponent<TomCat::UIButton>().RuntimePressed
			&& !TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UIButton hit testing used its untransformed source rectangle");

		// This point starts inside the local rectangle and rotates well outside the
		// source AABB. It must still hit the visible transformed button.
		const glm::vec2 localInside = pivot + glm::vec2(80.0f, 0.0f);
		const glm::vec4 visuallyInside = transform
			* glm::vec4(localInside, 0.0f, 1.0f);
		RequireUI(!rectangle.Contains(glm::vec2(visuallyInside)),
			"transformed hit-test positive probe did not leave the source AABB");
		input = {};
		input.PointerPosition = toPointer(glm::vec2(visuallyInside));
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*scene, 1920, 1080, 96.0f, input);
		RequireUI(button.GetComponent<TomCat::UIButton>().RuntimePressed
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UIButton did not hit its rotated/scaled visible region");
		input.MousePressed = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*scene, 1920, 1080, 96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*scene, 1920, 1080, 96.0f, {});

		// Ancestor clipping remains in the ancestor's transformed coordinate space.
		// A rotated child must neither rotate the parent's mask nor receive pointer
		// input outside that mask.
		auto clippedScene = TomCat::CreateRef<TomCat::Scene>();
		TomCat::Entity clippedCanvas = clippedScene->CreateEntityWithUUID(
			TomCat::UUID(10103), "Clipped Canvas");
		clippedCanvas.AddComponent<TomCat::Canvas>();
		clippedCanvas.AddComponent<TomCat::UIEventSystem>();
		TomCat::Entity clipParent = clippedScene->CreateEntityWithUUID(
			TomCat::UUID(10104), "Clip Parent");
		auto& parentRect = clipParent.AddComponent<TomCat::RectTransform>();
		parentRect.AnchorMin = parentRect.AnchorMax = { 0.0f, 0.0f };
		parentRect.Pivot = { 0.0f, 0.0f };
		parentRect.AnchoredPosition = { 50.0f, 50.0f };
		parentRect.SizeDelta = { 100.0f, 100.0f };
		parentRect.ClipChildren = true;
		RequireUI(clippedScene->SetParent(clipParent, clippedCanvas),
			"could not parent Runtime UI clipping mask");

		TomCat::Entity clippedButton = clippedScene->CreateEntityWithUUID(
			TomCat::UUID(10105), "Rotated Clipped Button");
		auto& clippedRect = clippedButton.AddComponent<TomCat::RectTransform>();
		clippedRect.AnchorMin = clippedRect.AnchorMax = { 0.0f, 0.0f };
		clippedRect.Pivot = { 0.5f, 0.5f };
		clippedRect.AnchoredPosition = { 100.0f, 50.0f };
		clippedRect.SizeDelta = { 100.0f, 50.0f };
		clippedButton.AddComponent<TomCat::UIImage>();
		clippedButton.AddComponent<TomCat::UIButton>();
		RequireUI(clippedScene->SetParent(clippedButton, clipParent),
			"could not parent rotated Runtime UI clipping probe");
		clippedButton.GetComponent<TomCat::Transform>()._LocalRotation.z =
			glm::radians(90.0f);

		const TomCat::RuntimeUILayoutSnapshot clippedLayout =
			TomCat::RuntimeUISystem::BuildLayout(*clippedScene, 1920, 1080, 96.0f);
		RequireUI(clippedLayout.ClipRegions.at(clippedButton.GetUUID()).size() == 2,
			"rotated child did not inherit viewport and parent clip regions");
		auto clippedPointer = [](const glm::vec2& bottomLeftPoint)
		{
			return glm::vec2(bottomLeftPoint.x, 1080.0f - bottomLeftPoint.y);
		};
		input = {};
		input.PointerPosition = clippedPointer({ 160.0f, 75.0f });
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*clippedScene, 1920, 1080,
			96.0f, input);
		RequireUI(!clippedButton.GetComponent<TomCat::UIButton>().RuntimePressed
			&& !TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"rotated child accepted input outside its unrotated parent clip");

		input = {};
		input.PointerPosition = clippedPointer({ 140.0f, 125.0f });
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*clippedScene, 1920, 1080,
			96.0f, input);
		RequireUI(clippedButton.GetComponent<TomCat::UIButton>().RuntimePressed
			&& TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"rotated child rejected input inside its parent clip");
		input.MousePressed = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*clippedScene, 1920, 1080,
			96.0f, input);
		TomCat::RuntimeUISystem::UpdateWithInput(*clippedScene, 1920, 1080,
			96.0f, {});
	}

	void TestEditorCanvasLayout()
	{
		TomCat::Scene scene;
		RequireUI(!scene.HasGameViewRenderSource(),
			"empty Scene unexpectedly reported a Game view render source");
		TomCat::Entity wideCanvas = scene.CreateEntityWithUUID(
			TomCat::UUID(12001), "Wide Canvas");
		auto& wide = wideCanvas.AddComponent<TomCat::Canvas>();
		wide.ReferenceResolution = { 1920.0f, 1080.0f };
		wide.ScaleFactor = 1.5f;
		TomCat::Entity squareCanvas = scene.CreateEntityWithUUID(
			TomCat::UUID(12002), "Square Canvas");
		squareCanvas.AddComponent<TomCat::Canvas>().ReferenceResolution =
			{ 800.0f, 800.0f };
		RequireUI(scene.HasActiveCanvas() && scene.HasGameViewRenderSource(),
			"Scene did not report its enabled Canvas as a Game view render source");
		wide.Enabled = false;
		squareCanvas.GetComponent<TomCat::Canvas>().Enabled = false;
		RequireUI(!scene.HasActiveCanvas() && !scene.HasGameViewRenderSource(),
			"Scene reported a disabled Canvas as a Game view render source");
		wide.Enabled = true;
		squareCanvas.GetComponent<TomCat::Canvas>().Enabled = true;

		TomCat::Entity child = scene.CreateEntityWithUUID(
			TomCat::UUID(12003), "Editor Canvas Child");
		auto& childRect = child.AddComponent<TomCat::RectTransform>();
		childRect.AnchoredPosition = { 10.0f, -20.0f };
		childRect.SizeDelta = { 100.0f, 50.0f };
		childRect.RuntimeRect = { 7.0f, 8.0f, 9.0f, 10.0f };
		childRect.RuntimeClipRect = { 11.0f, 12.0f, 13.0f, 14.0f };
		RequireUI(scene.SetParent(child, wideCanvas),
			"could not parent Editor Canvas layout probe");

		const TomCat::RuntimeUILayoutSnapshot editor =
			TomCat::RuntimeUISystem::BuildEditorLayout(scene);
		const TomCat::UIRect& wideRoot = editor.Rectangles.at(wideCanvas.GetUUID());
		const TomCat::UIRect& squareRoot = editor.Rectangles.at(squareCanvas.GetUUID());
		RequireUI(Near(wideRoot.Width, 1920.0f)
			&& Near(wideRoot.Height, 1080.0f)
			&& Near(squareRoot.Width, 800.0f)
			&& Near(squareRoot.Height, 800.0f),
			"Editor Canvas roots did not use their own reference resolutions");

		auto transformedPoint = [&](TomCat::Entity entity, const glm::vec2& point)
		{
			return editor.Transforms.at(entity.GetUUID())
				* glm::vec4(point, 0.0f, 1.0f);
		};
		const glm::vec4 wideCenter = transformedPoint(wideCanvas,
			{ wideRoot.Width * 0.5f, wideRoot.Height * 0.5f });
		const glm::vec4 wideMinimum = transformedPoint(wideCanvas, { 0.0f, 0.0f });
		const glm::vec4 wideMaximum = transformedPoint(wideCanvas,
			{ wideRoot.Width, wideRoot.Height });
		const glm::vec4 squareCenter = transformedPoint(squareCanvas,
			{ squareRoot.Width * 0.5f, squareRoot.Height * 0.5f });
		RequireUI(Near(wideMinimum.x, 0.0f) && Near(wideMinimum.y, 0.0f)
			&& Near(wideMaximum.x, 19.2f) && Near(wideMaximum.y, 10.8f)
			&& Near(wideCenter.x, 9.6f) && Near(wideCenter.y, 5.4f)
			&& Near(squareCenter.x, 4.0f) && Near(squareCenter.y, 4.0f),
			"Editor Canvas did not start at the lower-left origin and grow along +X/+Y");

		const TomCat::UIRect& childValue = editor.Rectangles.at(child.GetUUID());
		RequireUI(Near(editor.Scales.at(child.GetUUID()), 1.5f)
			&& Near(childValue.X, 900.0f) && Near(childValue.Y, 472.5f)
			&& Near(childValue.Width, 150.0f) && Near(childValue.Height, 75.0f),
			"Editor Canvas child lost pixel-based RectTransform semantics");
		RequireUI(childRect.RuntimeRect == glm::vec4(7.0f, 8.0f, 9.0f, 10.0f)
			&& childRect.RuntimeClipRect == glm::vec4(11.0f, 12.0f, 13.0f, 14.0f),
			"Editor Canvas layout polluted runtime RectTransform diagnostics");

		const TomCat::RuntimeUILayoutSnapshot runtime =
			TomCat::RuntimeUISystem::BuildLayout(scene, 320, 240, 96.0f);
		const TomCat::UIRect& runtimeRoot = runtime.Rectangles.at(wideCanvas.GetUUID());
		RequireUI(Near(runtimeRoot.Width, 320.0f)
			&& Near(runtimeRoot.Height, 240.0f)
			&& childRect.RuntimeRect != glm::vec4(7.0f, 8.0f, 9.0f, 10.0f),
			"Runtime Canvas stopped mapping layout to the real viewport");
	}

	void TestEditorCameraFrameBounds()
	{
		TomCat::EditorCamera camera(30.0f, 16.0f / 9.0f, 0.1f, 100.0f);
		camera.SetViewportSize(1600.0f, 900.0f);
		const glm::vec3 minimum(-400.0f, -120.0f, -80.0f);
		const glm::vec3 maximum(400.0f, 120.0f, 80.0f);
		camera.FrameBounds(minimum, maximum);
		RequireUI(glm::length(camera.GetFocalPoint()
			- (minimum + maximum) * 0.5f) <= 1.0e-3f,
			"EditorCamera::FrameBounds did not center the requested bounds");

		const glm::mat4 viewProjection = camera.GetViewProjection();
		for (int x = 0; x < 2; ++x)
		{
			for (int y = 0; y < 2; ++y)
			{
				for (int z = 0; z < 2; ++z)
				{
					const glm::vec3 corner(
						x == 0 ? minimum.x : maximum.x,
						y == 0 ? minimum.y : maximum.y,
						z == 0 ? minimum.z : maximum.z);
					const glm::vec4 clip = viewProjection * glm::vec4(corner, 1.0f);
					RequireUI(std::isfinite(clip.w) && clip.w > 0.0f,
						"EditorCamera::FrameBounds placed a corner behind the camera");
					const glm::vec3 ndc = glm::vec3(clip) / clip.w;
					RequireUI(std::isfinite(ndc.x) && std::isfinite(ndc.y)
						&& std::isfinite(ndc.z)
						&& std::abs(ndc.x) <= 1.0f + 1.0e-3f
						&& std::abs(ndc.y) <= 1.0f + 1.0e-3f
						&& ndc.z >= -1.0f - 1.0e-3f
						&& ndc.z <= 1.0f + 1.0e-3f,
						"EditorCamera::FrameBounds clipped a large bounds corner");
				}
			}
		}
	}

	void TestEditorCameraScrollZoom()
	{
		TomCat::EditorCamera camera(30.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
		camera.SetViewportSize(1600.0f, 900.0f);
		// Reproduce a fresh Scene view: no framing, rotation or prior pan, and
		// no edits to a scene camera. The very first wheel must move the view.
		const glm::vec3 initialPosition = camera.GetPosition();
		const glm::vec3 initialFocus = camera.GetFocalPoint();
		auto projectedWidth = [&camera]()
		{
			const glm::vec4 left = camera.GetViewProjection() * glm::vec4(-0.25f, 0.0f, 0.0f, 1.0f);
			const glm::vec4 right = camera.GetViewProjection() * glm::vec4(0.25f, 0.0f, 0.0f, 1.0f);
			return right.x / right.w - left.x / left.w;
		};
		const float initialWidth = projectedWidth();
		TomCat::MouseScrolledEvent firstScroll(0.0f, 1.0f);
		camera.OnEvent(firstScroll);
		RequireUI(glm::dot(camera.GetPosition() - initialPosition,
			camera.GetForwardDirection()) > 0.0f
			&& projectedWidth() > initialWidth * 1.04f
			&& camera.GetFocalPoint() == initialFocus,
			"first wheel in an untouched Scene must dolly and enlarge world geometry");

		camera.SetDistance(1000.0f);
		const float farDistanceBefore = camera.GetDistance();
		TomCat::MouseScrolledEvent farScroll(0.0f, 1.0f);
		camera.OnEvent(farScroll);
		const float farDistanceAfter = camera.GetDistance();
		RequireUI(std::isfinite(farDistanceAfter) && farDistanceAfter > 0.0f,
			"EditorCamera scroll produced an invalid distance from far away");
		RequireUI(farDistanceAfter < farDistanceBefore * 0.975f,
			"EditorCamera scroll did not noticeably approach from far away");

		camera.SetDistance(0.12f);
		const float nearDistanceBefore = camera.GetDistance();
		const glm::vec3 focalPointBefore = camera.GetFocalPoint();
		const glm::vec3 forward = camera.GetForwardDirection();
		TomCat::MouseScrolledEvent crossingScroll(0.0f, 10.0f);
		camera.OnEvent(crossingScroll);
		const float nearDistanceAfter = camera.GetDistance();
		const glm::vec3 focalDelta = camera.GetFocalPoint() - focalPointBefore;
		RequireUI(std::isfinite(nearDistanceAfter) && nearDistanceAfter > 0.0f
			&& nearDistanceAfter <= nearDistanceBefore,
			"EditorCamera scroll jumped away or produced an invalid minimum distance");
		RequireUI(glm::dot(focalDelta, forward) > 0.1f,
			"EditorCamera scroll stopped instead of advancing through its orbit floor");
	}

	void TestEditorCameraAxisViews()
	{
		using AxisView = TomCat::EditorCamera::AxisView;
		struct AxisExpectation
		{
			AxisView View;
			glm::vec3 CameraSide;
		};
		const std::array<AxisExpectation, 6> expectations = { {
			{ AxisView::PositiveX, { 1.0f, 0.0f, 0.0f } },
			{ AxisView::NegativeX, { -1.0f, 0.0f, 0.0f } },
			{ AxisView::PositiveY, { 0.0f, 1.0f, 0.0f } },
			{ AxisView::NegativeY, { 0.0f, -1.0f, 0.0f } },
			{ AxisView::PositiveZ, { 0.0f, 0.0f, 1.0f } },
			{ AxisView::NegativeZ, { 0.0f, 0.0f, -1.0f } }
		} };

		auto checkInitialView = [](const TomCat::EditorCamera& camera)
		{
			const auto& view = camera.GetViewMatrix();
			RequireUI(!camera.IsOrthographic() && camera.GetProjection()[2][3] == 1.0f
				&& Near(camera.GetPitch(), glm::radians(45.0f), 1.0e-5f)
				&& Near(camera.GetYaw(), glm::radians(-45.0f), 1.0e-5f)
				&& view[0].x > 0 && view[0].y < 0
				&& std::abs(view[1].x) < 1.0e-5f && view[1].y > 0
				&& view[2].x > 0 && view[2].y > 0,
				"3D Scene view must start in 45-degree perspective with X down-right and Z up-right");
		};
		checkInitialView(TomCat::EditorCamera{});
		TomCat::EditorCamera camera(45.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
		camera.SetViewportSize(1600.0f, 900.0f);
		checkInitialView(camera);
		camera.SnapToAxis(AxisView::PositiveX);
		camera.Set2DMode(true);
		const auto view2D = camera.GetViewProjection();
		camera.Reset3DView();
		RequireUI(camera.GetViewProjection() == view2D, "3D reset changed the active 2D view");
		camera.Set2DMode(false);
		checkInitialView(camera);
		camera.SnapToAxis(AxisView::NegativeZ);
		camera.Reset3DView();
		checkInitialView(camera);

		// Start the mouse orbit test from an explicit, axis-aligned reference.
		camera.SnapToAxis(AxisView::NegativeZ);
		camera.SetOrthographic(false);
		camera.SetDistance(27.0f);
		RequireUI(glm::length(camera.GetForwardDirection()
			- glm::vec3(0.0f, 0.0f, 1.0f)) <= 1.0e-5f
			&& glm::length(glm::cross(camera.GetRightDirection(),
				camera.GetUpDirection()) - camera.GetForwardDirection()) <= 1.0e-5f,
			"EditorCamera did not use the Unity +X/+Y/+Z authoring basis");

		// Drive a representative elevated, rear-left orbit through the same mouse
		// path used by the Scene window. In Unity's +Z-forward basis, +X must
		// project to the upper-left and +Z to the lower-left at this view.
		TomCat::Input::ClearState();
		TomCat::Input::NotifyMousePosition(0.0f, 0.0f);
		TomCat::Input::BeginFrame();
		camera.OnUpdate(TomCat::Timestep(0.0f), false);
		TomCat::Input::NotifyMouseButton(
			static_cast<uint32_t>(TomCat::Mouse::ButtonRight),
			TomCat::InputEventQueue::Action::Pressed, 0.0);
		TomCat::Input::NotifyMousePosition(600.0f, 150.0f);
		TomCat::Input::BeginFrame();
		camera.OnUpdate(TomCat::Timestep(0.0f), true);
		const glm::mat4 referenceView = camera.GetViewMatrix();
		const glm::vec3 viewX = glm::vec3(referenceView
			* glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
		const glm::vec3 viewY = glm::vec3(referenceView
			* glm::vec4(0.0f, 1.0f, 0.0f, 0.0f));
		const glm::vec3 viewZ = glm::vec3(referenceView
			* glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
		RequireUI(camera.GetForwardDirection().x > 0.1f
			&& camera.GetForwardDirection().y < -0.1f
			&& viewX.x < -0.1f && viewX.y > 0.1f
			&& viewY.y > 0.1f
			&& viewZ.x < -0.1f && viewZ.y < -0.1f,
			"EditorCamera mirrored the Unity reference X/Z screen directions");
		glm::mat4 toolView(1.0f);
		glm::mat4 toolProjection(1.0f);
		camera.GetRightHandedToolMatrices(toolView, toolProjection);
		const glm::mat4 sceneViewProjection = camera.GetViewProjection();
		const glm::mat4 toolViewProjection = toolProjection * toolView;
		float maximumMatrixError = 0.0f;
		for (int column = 0; column < 4; ++column)
			for (int row = 0; row < 4; ++row)
				maximumMatrixError = std::max(maximumMatrixError,
					std::abs(sceneViewProjection[column][row]
						- toolViewProjection[column][row]));
		const glm::vec3 toolCameraBack = glm::normalize(glm::vec3(
			glm::inverse(toolView)[2]));
		RequireUI(maximumMatrixError <= 1.0e-5f
			&& glm::length(toolCameraBack + camera.GetForwardDirection())
				<= 1.0e-5f,
			"right-handed editor-tool adapter changed Scene projection or camera axes");
		TomCat::Input::ClearState();

		const glm::vec3 focalPoint = camera.GetFocalPoint();
		const float distance = camera.GetDistance();
		for (const AxisExpectation& expectation : expectations)
		{
			RequireUI(glm::length(TomCat::EditorCamera::GetWorldAxis(expectation.View)
				- expectation.CameraSide) <= 1.0e-5f,
				"EditorCamera axis mapping no longer follows +X right, +Y up, +Z forward");
			camera.SnapToAxis(expectation.View);
			const glm::vec3 actualSide = glm::normalize(camera.GetPosition()
				- camera.GetFocalPoint());
			const glm::vec3 actualForward = glm::normalize(
				camera.GetForwardDirection());
			RequireUI(camera.IsOrthographic(),
				"EditorCamera axis snap did not enter orthographic projection");
			RequireUI(glm::length(actualSide - expectation.CameraSide) <= 1.0e-4f
				&& glm::length(actualForward + expectation.CameraSide) <= 1.0e-4f,
				"EditorCamera axis snap selected the wrong side or look direction");
			RequireUI(glm::length(camera.GetFocalPoint() - focalPoint) <= 1.0e-5f
				&& Near(camera.GetDistance(), distance, 1.0e-5f),
				"EditorCamera axis snap changed its focus or orbit distance");
		}

		camera.SnapToAxis(AxisView::PositiveZ);
		const glm::vec3 focalPlanePoint = camera.GetFocalPoint()
			+ camera.GetRightDirection() * 3.0f + camera.GetUpDirection() * 2.0f;
		auto toNDC = [&camera](const glm::vec3& point)
		{
			const glm::vec4 clip = camera.GetViewProjection() * glm::vec4(point, 1.0f);
			return glm::vec3(clip) / clip.w;
		};
		const glm::vec3 orthographicNDC = toNDC(focalPlanePoint);
		camera.SetOrthographic(false);
		const glm::vec3 perspectiveNDC = toNDC(focalPlanePoint);
		RequireUI(glm::length(glm::vec2(orthographicNDC)
			- glm::vec2(perspectiveNDC)) <= 1.0e-4f,
			"EditorCamera projection toggle changed focal-plane screen scale");
		RequireUI(glm::length(camera.GetFocalPoint() - focalPoint) <= 1.0e-5f
			&& Near(camera.GetDistance(), distance, 1.0e-5f),
			"EditorCamera projection toggle changed its focus or orbit distance");

		camera.SetDistance(1000000.0f);
		const glm::vec3 distantFocusNDC = toNDC(camera.GetFocalPoint());
		RequireUI(std::isfinite(distantFocusNDC.z)
			&& distantFocusNDC.z >= -1.0f - 1.0e-3f
			&& distantFocusNDC.z <= 1.0f + 1.0e-3f,
			"EditorCamera finite projection clipped its focus at a large distance");
	}

	void TestEditorCamera2DProjection()
	{
		TomCat::EditorCamera editor(45.0f, 16.0f / 9.0f, 0.1f, 1000.0f);
		TomCat::SceneCamera sceneCamera;
		RequireUI(sceneCamera.GetOrthographicNearClip() >= 0.0f
			&& sceneCamera.GetOrthographicFarClip() > sceneCamera.GetOrthographicNearClip(),
			"new orthographic cameras must use forward, nonnegative clip distances");
		const glm::mat4 originalProjection = sceneCamera.GetProjection();
		RequireUI(!sceneCamera.SetOrthographic(10.0f, -1.0f, 1.0f)
			&& !sceneCamera.SetOrthographicNearClip(-0.01f)
			&& !sceneCamera.SetOrthographicFarClip(-1.0f)
			&& !sceneCamera.SetOrthographicFarClip(0.0f)
			&& sceneCamera.GetProjection() == originalProjection,
			"invalid signed clip distances must be rejected without changing projection");
		RequireUI(sceneCamera.SetViewportSize(1600, 900)
			&& sceneCamera.SetOrthographic(10.0f, 0.0f, 2.0f),
			"could not configure the 2D camera outline fixture");
		std::array<glm::vec3, 8> corners{};
		RequireUI(sceneCamera.TryGetLocalFrustumCorners(corners),
			"could not get the 2D camera outline corners");
		auto projectedSeparation = [&](const glm::mat4& viewProjection)
		{
			float separation = 0.0f;
			for (size_t i = 0; i < 4; ++i)
			{
				const glm::vec4 nearClip = viewProjection * glm::vec4(corners[i], 1.0f);
				const glm::vec4 farClip = viewProjection * glm::vec4(corners[i + 4], 1.0f);
				separation = std::max(separation, glm::length(
					glm::vec2(nearClip) / nearClip.w - glm::vec2(farClip) / farClip.w));
			}
			return separation;
		};
		RequireUI(projectedSeparation(editor.GetViewProjection()) > 0.01f,
			"perspective fixture must reproduce the separated near/far outlines");
		editor.SnapToAxis(TomCat::EditorCamera::AxisView::PositiveX);
		editor.SetOrthographic(false);
		const glm::vec3 original3DForward = editor.GetForwardDirection();
		editor.Set2DMode(true);
		editor.Set2DMode(true); // Repeated per-frame synchronization must be harmless.
		editor.SetOrthographic(false);
		editor.SnapToAxis(TomCat::EditorCamera::AxisView::PositiveX);
		editor.SetViewportSize(900.0f, 600.0f);
		editor.SetDistance(20.0f);
		RequireUI(editor.IsOrthographic()
			&& glm::length(editor.GetForwardDirection() - glm::vec3(0, 0, 1)) < 1.0e-5f
			&& projectedSeparation(editor.GetViewProjection()) < 1.0e-5f
			&& projectedSeparation(editor.GetInfiniteFarViewProjection()) < 1.0e-5f,
			"2D Scene view must overlap camera near/far outlines without perspective");
		editor.Set2DMode(false);
		RequireUI(!editor.IsOrthographic()
			&& glm::length(editor.GetForwardDirection() - original3DForward) < 1.0e-5f
			&& projectedSeparation(editor.GetViewProjection()) > 0.01f,
			"leaving 2D did not restore the 3D orientation and perspective projection");
		editor.SetOrthographic(true);
		editor.Set2DMode(true);
		editor.Set2DMode(false);
		RequireUI(editor.IsOrthographic(),
			"leaving 2D did not preserve a previously orthographic 3D view");
	}

	void TestSceneCameraFrustumCorners()
	{
		TomCat::SceneCamera camera;
		RequireUI(camera.SetViewportSize(1600, 900),
			"SceneCamera rejected a valid frustum test viewport");

		const std::array<glm::vec3, 8> expectedNDC = {
			glm::vec3(-1.0f, -1.0f, -1.0f),
			glm::vec3( 1.0f, -1.0f, -1.0f),
			glm::vec3( 1.0f,  1.0f, -1.0f),
			glm::vec3(-1.0f,  1.0f, -1.0f),
			glm::vec3(-1.0f, -1.0f,  1.0f),
			glm::vec3( 1.0f, -1.0f,  1.0f),
			glm::vec3( 1.0f,  1.0f,  1.0f),
			glm::vec3(-1.0f,  1.0f,  1.0f)
		};
		auto getVerifiedCorners = [&expectedNDC](const TomCat::SceneCamera& source)
		{
			std::array<glm::vec3, 8> corners{};
			RequireUI(source.TryGetLocalFrustumCorners(corners),
				"SceneCamera could not calculate valid local frustum corners");
			for (size_t index = 0; index < corners.size(); ++index)
			{
				const glm::vec4 clip = source.GetProjection()
					* glm::vec4(corners[index], 1.0f);
				RequireUI(std::isfinite(clip.w)
					&& std::abs(clip.w) > 1.0e-6f,
					"SceneCamera frustum corner produced an invalid clip w");
				const glm::vec3 ndc = glm::vec3(clip) / clip.w;
				RequireUI(glm::length(ndc - expectedNDC[index]) <= 1.0e-3f,
					"SceneCamera local frustum corner did not project back to NDC");
			}
			return corners;
		};

		RequireUI(camera.SetPerspective(glm::radians(60.0f), 0.5f, 16.0f),
			"SceneCamera rejected the perspective frustum test values");
		const glm::vec4 perspectiveNearClip = camera.GetProjection()
			* glm::vec4(0.0f, 0.0f, 0.5f, 1.0f);
		const glm::vec4 perspectiveFarClip = camera.GetProjection()
			* glm::vec4(0.0f, 0.0f, 16.0f, 1.0f);
		const glm::vec4 perspectiveBehindClip = camera.GetProjection()
			* glm::vec4(0.0f, 0.0f, -0.5f, 1.0f);
		RequireUI(perspectiveNearClip.w > 0.0f
			&& perspectiveFarClip.w > 0.0f
			&& Near(perspectiveNearClip.z / perspectiveNearClip.w, -1.0f)
			&& Near(perspectiveFarClip.z / perspectiveFarClip.w, 1.0f)
			&& perspectiveBehindClip.w < 0.0f,
			"SceneCamera perspective projection did not use local +Z as forward");

		const glm::mat4 cameraWorld = glm::rotate(glm::mat4(1.0f),
			glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
		const glm::vec3 worldForward = glm::vec3(cameraWorld
			* glm::vec4(0.0f, 0.0f, 1.0f, 0.0f));
		const glm::vec4 rotatedForwardClip = camera.GetProjection()
			* glm::inverse(cameraWorld)
			* glm::vec4(worldForward, 1.0f);
		const glm::vec3 rotatedForwardNDC = glm::vec3(rotatedForwardClip)
			/ rotatedForwardClip.w;
		RequireUI(worldForward.x > 0.0f
			&& rotatedForwardClip.w > 0.0f
			&& Near(rotatedForwardNDC.x, 0.0f)
			&& Near(rotatedForwardNDC.y, 0.0f),
			"SceneCamera rotated +90 degrees around Y did not face world +X");

		TomCat::Scene cameraPoseScene;
		TomCat::Entity cameraEntity = cameraPoseScene.CreateEntityWithUUID(
			TomCat::UUID(12020), "Scaled Camera");
		auto& authoredCameraTransform =
			cameraEntity.GetComponent<TomCat::Transform>();
		authoredCameraTransform._Translation = { 3.0f, 4.0f, 5.0f };
		authoredCameraTransform._Rotation =
			{ 0.0f, glm::radians(90.0f), 0.0f };
		authoredCameraTransform._Scale = { 2.0f, 3.0f, -4.0f };
		const glm::mat4 scaleFreeCameraPose =
			cameraPoseScene.GetRuntimeCameraTransform(cameraEntity.GetUUID());
		const glm::vec3 scaleFreeForward = glm::normalize(glm::vec3(
			scaleFreeCameraPose * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)));
		RequireUI(Near(glm::length(glm::vec3(scaleFreeCameraPose[0])), 1.0f)
			&& Near(glm::length(glm::vec3(scaleFreeCameraPose[1])), 1.0f)
			&& Near(glm::length(glm::vec3(scaleFreeCameraPose[2])), 1.0f)
			&& glm::length(glm::vec3(scaleFreeCameraPose[3])
				- authoredCameraTransform._Translation) <= 1.0e-4f
			&& glm::length(scaleFreeForward - glm::vec3(1.0f, 0.0f, 0.0f))
				<= 1.0e-4f,
			"Camera Transform scale changed its pose or reversed +Z forward");

		const auto perspectiveFar16 = getVerifiedCorners(camera);
		RequireUI(camera.SetPerspectiveFarClip(64.0f),
			"SceneCamera rejected the enlarged perspective far plane");
		const auto perspectiveFar64 = getVerifiedCorners(camera);
		for (size_t index = 0; index < 4; ++index)
		{
			RequireUI(Near(perspectiveFar16[index].z,
				perspectiveFar64[index].z),
				"Perspective far clip change moved the near-plane corners");
			RequireUI(perspectiveFar64[index + 4].z
				> perspectiveFar16[index + 4].z,
				"Perspective far clip change did not extend the far-plane corners");
		}
		constexpr float HugeFar = 1.0e30f;
		RequireUI(camera.SetPerspective(glm::radians(60.0f), 0.01f, HugeFar),
			"SceneCamera imposed an artificial perspective Far limit");
		std::array<glm::vec3, 8> hugePerspective{};
		RequireUI(camera.TryGetLocalFrustumCorners(hugePerspective),
			"SceneCamera could not construct a very large perspective frustum");
		auto nearRelative = [](float value, float expected)
		{
			return std::abs(value - expected)
				<= std::max(1.0f, std::abs(expected)) * 1.0e-5f;
		};
		for (size_t index = 0; index < 4; ++index)
		{
			RequireUI(nearRelative(hugePerspective[index].z, 0.01f)
				&& nearRelative(hugePerspective[index + 4].z, HugeFar)
				&& std::isfinite(hugePerspective[index + 4].x)
				&& std::isfinite(hugePerspective[index + 4].y),
				"very large perspective Far did not produce finite direct geometry");
		}

		auto requireOrthographicDepthInvariant = [](const auto& corners)
		{
			for (size_t index = 0; index < 4; ++index)
			{
				RequireUI(Near(corners[index].x, corners[index + 4].x)
					&& Near(corners[index].y, corners[index + 4].y),
					"Orthographic frustum x/y changed with depth");
			}
		};

		RequireUI(camera.SetOrthographic(12.0f, 1.0f, 9.0f),
			"SceneCamera rejected the orthographic frustum test values");
		const glm::vec4 orthographicNearClip = camera.GetProjection()
			* glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
		const glm::vec4 orthographicFarClip = camera.GetProjection()
			* glm::vec4(0.0f, 0.0f, 9.0f, 1.0f);
		RequireUI(Near(orthographicNearClip.z / orthographicNearClip.w, -1.0f)
			&& Near(orthographicFarClip.z / orthographicFarClip.w, 1.0f)
			&& orthographicNearClip.z < orthographicFarClip.z,
			"SceneCamera orthographic near/far planes did not advance along local +Z");
		const auto orthographicOriginal = getVerifiedCorners(camera);
		requireOrthographicDepthInvariant(orthographicOriginal);
		RequireUI(camera.SetOrthographicNearClip(2.5f),
			"SceneCamera rejected the changed orthographic near plane");
		const auto orthographicNearChanged = getVerifiedCorners(camera);
		requireOrthographicDepthInvariant(orthographicNearChanged);
		for (size_t index = 0; index < 4; ++index)
		{
			RequireUI(!Near(orthographicOriginal[index].z,
				orthographicNearChanged[index].z)
				&& Near(orthographicOriginal[index + 4].z,
					orthographicNearChanged[index + 4].z),
				"Orthographic near clip did not exclusively move the near-plane z");
		}

		RequireUI(camera.SetOrthographicFarClip(18.0f),
			"SceneCamera rejected the changed orthographic far plane");
		const auto orthographicFarChanged = getVerifiedCorners(camera);
		requireOrthographicDepthInvariant(orthographicFarChanged);
		for (size_t index = 0; index < 4; ++index)
		{
			RequireUI(Near(orthographicNearChanged[index].z,
				orthographicFarChanged[index].z)
				&& !Near(orthographicNearChanged[index + 4].z,
					orthographicFarChanged[index + 4].z),
				"Orthographic far clip did not exclusively move the far-plane z");
		}
		RequireUI(camera.SetOrthographic(12.0f, 1.0f, HugeFar),
			"SceneCamera imposed an artificial orthographic Far limit");
		std::array<glm::vec3, 8> hugeOrthographic{};
		RequireUI(camera.TryGetLocalFrustumCorners(hugeOrthographic),
			"SceneCamera could not construct a very large orthographic volume");
		for (size_t index = 0; index < 4; ++index)
		{
			RequireUI(nearRelative(hugeOrthographic[index].z, 1.0f)
				&& nearRelative(hugeOrthographic[index + 4].z, HugeFar)
				&& Near(hugeOrthographic[index].x,
					hugeOrthographic[index + 4].x)
				&& Near(hugeOrthographic[index].y,
					hugeOrthographic[index + 4].y),
				"very large orthographic Far did not extend only its depth plane");
		}

		TomCat::EditorCamera overlayCamera(30.0f, 16.0f / 9.0f,
			0.1f, 1000.0f);
		const glm::mat4 infiniteViewProjection =
			overlayCamera.GetInfiniteFarViewProjection();
		for (float distance : { 2000.0f, 1.0e12f, HugeFar })
		{
			const glm::vec3 point = overlayCamera.GetPosition()
				+ overlayCamera.GetForwardDirection() * distance;
			const glm::vec4 clip = infiniteViewProjection
				* glm::vec4(point, 1.0f);
			const float ndcZ = clip.z / clip.w;
			RequireUI(std::isfinite(ndcZ) && ndcZ >= -1.0f
				&& ndcZ <= 1.0f,
				"Scene Camera overlay projection retained a finite Far ceiling");
		}

		overlayCamera.SnapToAxis(TomCat::EditorCamera::AxisView::PositiveZ);
		const glm::mat4 orthographicOverlayProjection =
			overlayCamera.GetInfiniteFarViewProjection();
		for (float distance : { 2000.0f, 1.0e12f, HugeFar })
		{
			const glm::vec3 point = overlayCamera.GetPosition()
				+ overlayCamera.GetForwardDirection() * distance;
			const glm::vec4 clip = orthographicOverlayProjection
				* glm::vec4(point, 1.0f);
			const glm::vec3 ndc = glm::vec3(clip) / clip.w;
			RequireUI(std::isfinite(ndc.x) && std::isfinite(ndc.y)
				&& std::isfinite(ndc.z) && ndc.z >= -1.0f && ndc.z <= 1.0f,
				"Orthographic Scene Camera overlay projection retained a finite Far ceiling");
		}
	}

	void TestFixedInputCaptureSnapshot()
	{
		UIFixture fixture = BuildUIFixture();
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		const TomCat::RuntimeUILayoutSnapshot layout =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080,
				96.0f);
		const TomCat::UIRect firstRect =
			layout.Rectangles.at(fixture.First.GetUUID());
		const glm::vec2 pointer(firstRect.X + 10.0f,
			1080.0f - (firstRect.Y + 10.0f));
		auto& button = fixture.First.GetComponent<TomCat::UIButton>();
		const bool focusedBefore = button.RuntimeFocused;
		const bool pressedBefore = button.RuntimePressed;
		const bool hoveredBefore = button.RuntimeHovered;
		const uint64_t clickSerialBefore = button.RuntimeClickSerial;

		TomCat::RuntimeUIInputFrame press;
		press.PointerPosition = pointer;
		press.MousePressed = true;
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, press);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"fixed input prepass did not capture a current-frame UI press");
		RequireUI(button.RuntimeFocused == focusedBefore
			&& button.RuntimePressed == pressedBefore
			&& button.RuntimeHovered == hoveredBefore
			&& button.RuntimeClickSerial == clickSerialBefore,
			"fixed input prepass dispatched or mutated Runtime UI interaction state");

		// A catch-up substep has no one-shot edges. The frozen decision must remain
		// stable until the display UI update, rather than exposing held input to
		// Gameplay on the second physics tick.
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, {});
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured()
			&& button.RuntimeClickSerial == clickSerialBefore,
			"catch-up fixed substep recomputed or dispatched the UI capture");

		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, press);
		RequireUI(button.RuntimePressed
			&& button.RuntimeClickSerial == clickSerialBefore,
			"display UI update did not commit the prepared press exactly once");

		TomCat::RuntimeUIInputFrame release;
		release.PointerPosition = pointer;
		release.MouseReleased = true;
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, release);
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"fixed input prepass did not preserve pointer ownership on release");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, release);
		RequireUI(button.RuntimeClickSerial == clickSerialBefore + 1,
			"display UI update did not dispatch one click after fixed preparation");

		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"display UI update requeued an interaction already seen by fixed input");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		// If several display frames pass without a physics tick, their UI capture
		// must follow ScriptEngine's accumulated fixed edge batch.
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, press);
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, release);
		RequireUI(button.RuntimeClickSerial == clickSerialBefore + 2,
			"no-fixed display frames did not complete their UI click");
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, {});
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"UI capture from no-fixed display frames was lost before physics");
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, {});
		RequireUI(TomCat::RuntimeUISystem::IsGameplayInputCaptured()
			&& button.RuntimeClickSerial == clickSerialBefore + 2,
			"accumulated UI capture was not stable across catch-up substeps");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, {});
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"consumed accumulated UI capture survived into another fixed frame");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});

		fixture.Canvas.GetComponent<TomCat::UIEventSystem>()
			.ConsumeGameplayInput = false;
		TomCat::RuntimeUISystem::PrepareFixedInputCaptureWithInput(
			*fixture.Scene, 1920, 1080, 96.0f, press);
		RequireUI(!TomCat::RuntimeUISystem::IsGameplayInputCaptured(),
			"fixed input prepass ignored ConsumeGameplayInput=false");
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, {});
	}

    void TestFragmentLighting() {
        std::cout << "P1 GPU test begin" << std::endl;
        using namespace TomCat;
        HiddenOpenGLContext context;
        RequireUI(context.IsAvailable(), "P1 lighting requires OpenGL validation");
        FramebufferSpecification spec; spec.Width=spec.Height=64; spec.Attachments={FramebufferTextureFormat::RGBA8};
        auto target=Framebuffer::Create(spec); target->Bind();
        Camera camera(glm::ortho(-1.f,1.f,-1.f,1.f));
        Renderer2D::PointLightData light; light.Position={0,0,1}; light.Radius=.5f;
        auto capture=[&](std::span<const Renderer2D::ShadowEdge> edges) {
            RenderCommand::SetClearColor({0,0,0,1}); RenderCommand::Clear();
            Renderer2D::Set2DLighting({0,0,0},std::span(&light,1),edges);
            Renderer2D::BeginScene(camera,glm::mat4(1));
            Renderer2D::DrawLitQuad(glm::scale(glm::mat4(1),{2,2,1}),{1,1,1,1},-1);
            Renderer2D::EndScene();
            std::array<uint8_t,4> pixel{}; glReadBuffer(GL_COLOR_ATTACHMENT0); glReadPixels(36,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel.data()); return pixel[0];
        };
        std::cout << "P1 GPU light readback" << std::endl;
        RequireUI(capture({})>100,"light inside a large quad was lost (vertex lighting regression)");
        const Renderer2D::ShadowEdge edge{{.05f,-1},{.05f,1}};
        std::cout << "P1 GPU shadow readback" << std::endl;
        RequireUI(capture(std::span(&edge,1))<5,"occluder did not shadow fragment");
        RequireUI(glGetError()==GL_NO_ERROR,"fragment lighting GL error");
        RenderCommand::SetClearColor({.8f,.2f,.1f,1}); RenderCommand::Clear();
        PostProcessPipeline::Get().ApplyColorGrade(-1,0,0);
        std::array<uint8_t,4> gray{}; glReadBuffer(GL_COLOR_ATTACHMENT0); glReadPixels(32,32,1,1,GL_RGBA,GL_UNSIGNED_BYTE,gray.data());
        RequireUI(std::abs(int(gray[0])-int(gray[1]))<=1 && std::abs(int(gray[1])-int(gray[2]))<=1 && gray[0]>20 && gray[0]<60,"postprocess exposure/saturation pixel mismatch");
        RequireUI(glGetError()==GL_NO_ERROR,"postprocess GL state error");
        target->Unbind(); Renderer2D::Set2DLighting({1,1,1},{});
        OpenGLColorGradeRegression::Run();
        OpenGLColorGradeRegression::RunPaletteAndMaskPasses();
        OpenGLClearRegression::Run();
    }

    void RunProductionSoak() {
        using namespace TomCat;
        const auto seconds=std::clamp(std::atoi(std::getenv("TOMCAT_SOAK_SECONDS")),1,86400);
        const char* out=std::getenv("TOMCAT_SOAK_OUTPUT");
        RequireUI(out && *out,"soak output directory required");
        std::filesystem::create_directories(out);
        std::ofstream frames(std::filesystem::path(out)/"frames.csv"), cycles(std::filesystem::path(out)/"cycles.csv");
        frames << "cycle,phase,frame_ms,draws\n"; cycles << "cycle,private_bytes,textures,buffers,framebuffers\n";
        HiddenOpenGLContext context; RequireUI(context.IsAvailable(),"soak requires OpenGL 4.6");
        FramebufferSpecification spec;spec.Width=1280;spec.Height=720;spec.Attachments={FramebufferTextureFormat::RGBA8};
        auto target=Framebuffer::Create(spec);
        auto authored=CreateRef<Scene>();
        for(uint32_t i=0;i<5000;++i) {
            auto entity=authored->CreateEntityWithUUID(UUID(uint64_t(i)+1),"soak entity");
            auto& t=entity.GetComponent<Transform>();t._LocalTranslation={float(i%100)-50,float(i/100)-25,0};
        }
        std::string document,error; RequireUI(SceneSerializer(authored).SerializeDocument(document,error),"soak serialize failed");
        auto parsed=YAML::Load(document);authored.reset();
        Camera camera(glm::ortho(-50.f,50.f,-28.125f,28.125f));
        auto draw=[&]() {
            target->Bind();RenderCommand::SetClearColor({0,0,0,1});RenderCommand::Clear();Renderer2D::ResetStats();
            Renderer2D::BeginScene(camera,glm::mat4(1));
            for(unsigned i=0;i<5000;++i) Renderer2D::DrawQuad(glm::translate(glm::mat4(1),{float(i%100)-50,float(i/100)-25,0}),{.2f,.7f,.3f,1});
            Renderer2D::EndScene();glFinish();target->Unbind();glfwPollEvents();
            RequireUI(Renderer2D::GetStats().DrawCalls>0 && glGetError()==GL_NO_ERROR,"soak did not render valid frames");
        };
        draw(); const auto baseline=ProfileResourceTracker::Get().Snapshot();
        const auto start=std::chrono::steady_clock::now();uint32_t cycle=0;
        do {
            ++cycle; auto scene=CreateRef<Scene>();
            {
                auto task=SceneSerializer::DecodeIncrementally(scene,parsed,"ProductionSoak",false);
                while(!task.Done()) {
                    const auto frame=std::chrono::steady_clock::now();task.Advance(32,2);draw();
                    frames<<cycle<<",decode,"<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frame).count()<<','<<Renderer2D::GetStats().DrawCalls<<'\n';
                }
                RequireUI(task.Succeeded(),"soak decode failed");
            }
            {
                auto task=scene->StartRuntimeIncrementally();
                while(!task.Done()) {
                    const auto frame=std::chrono::steady_clock::now();task.Advance(32,2);draw();
                    frames<<cycle<<",activate,"<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frame).count()<<','<<Renderer2D::GetStats().DrawCalls<<'\n';
                }
                RequireUI(task.Succeeded(),"soak activation failed");
            }
            for(unsigned i=0;i<120;++i) {
                const auto frame=std::chrono::steady_clock::now();scene->OnUpdateRuntime(Timestep(1.f/60),false);draw();
                frames<<cycle<<",runtime,"<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frame).count()<<','<<Renderer2D::GetStats().DrawCalls<<'\n';
            }
            const auto unload=std::chrono::steady_clock::now();scene->OnRuntimeStop();scene.reset();draw();
            frames<<cycle<<",unload,"<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-unload).count()<<','<<Renderer2D::GetStats().DrawCalls<<'\n';
            PROCESS_MEMORY_COUNTERS_EX memory{};memory.cb=sizeof(memory);
            RequireUI(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory)),"process memory query failed");
            auto resources=ProfileResourceTracker::Get().Snapshot();
            cycles<<cycle<<','<<memory.PrivateUsage<<','<<resources.TextureCount<<','<<resources.BufferCount<<','<<resources.FramebufferCount<<'\n';
            RequireUI(resources.TextureCount==baseline.TextureCount && resources.BufferCount==baseline.BufferCount && resources.FramebufferCount==baseline.FramebufferCount,"resources leaked across soak cycle");
            frames.flush();cycles.flush();std::cout<<"SOAK cycle="<<cycle<<" private_bytes="<<memory.PrivateUsage<<std::endl;
        } while(std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<seconds);
        RequireUI(frames.good() && cycles.good(),"soak report write failed");
    }

    void TestLargeSceneDecodeBudget() {
        std::cout << "P1 large scene author" << std::endl;
        using namespace TomCat;
        auto authored = CreateRef<Scene>();
        for (uint32_t i=0;i<5000;++i) authored->CreateEntityWithUUID(UUID(static_cast<uint64_t>(i)+1), "budget entity " + std::to_string(i));
        std::string document,error;
        std::cout << "P1 large scene serialize" << std::endl;
        RequireUI(SceneSerializer(authored).SerializeDocument(document,error),"large scene fixture serialization failed");
        auto decoded = CreateRef<Scene>();
        std::cout << "P1 large scene decode" << std::endl;
        auto parsed = YAML::Load(document);
        std::cout << "P1 large scene parsed" << std::endl;
        auto task = SceneSerializer::DecodeIncrementally(decoded,parsed,"LargeSceneBudget",false);
        uint32_t frames=0;
        while (!task.Done() && frames<10000) {
            RequireUI(task.Advance(32,2.0)<=32,"activation exceeded unit budget"); ++frames;
            if(frames%1000==0) std::cout << "P1 decode frames=" << frames << std::endl;
        }
        RequireUI(task.Succeeded() && frames>100,"large scene was not spread across frames");
        std::cout << "P1 large scene: entities=5000 frames=" << frames << " peak_ms=" << task.PeakMilliseconds << " overrun_frames=" << task.OverrunFrames << '\n';
        auto cancelled = CreateRef<Scene>();
        { auto partial=SceneSerializer::DecodeIncrementally(cancelled,parsed,"CancelBudget",false); partial.Advance(8,2); }
        std::string empty; RequireUI(SceneSerializer(cancelled).SerializeDocument(empty,error) && YAML::Load(empty)["Entities"].size()==0,"cancelled decode published partial entities");
    }

    void TestComplexShaping() {
        using namespace TomCat;
        auto directory=std::filesystem::path(__FILE__).parent_path().parent_path()/"Fixtures/Shaping";
        for(const auto& [file,text] : std::vector<std::pair<std::string,std::string>>{{"NotoSansDevanagari.ttf","क्षि"},{"NotoNaskhArabic.ttf","لا"}}) {
            const auto bytes=ReadBinary(directory/file);auto codepoints=FontAtlasBuilder::DecodeUTF8(text);FontAtlasData atlas;
            RequireUI(FontAtlasBuilder::Build(bytes,codepoints,atlas),"shaping fixture atlas failed");
            std::set<uint32_t> closure;auto shaped=TextShaper::Shape(atlas,text,&closure);
            RequireUI(!shaped.empty() && !closure.empty(),"OpenType shaping produced no glyphs");
            for(auto glyph:shaped) RequireUI((glyph.Key-TextShaper::GlyphKeyBase)%65536!=0 && glyph.Begin<glyph.End,"OpenType shaping produced missing glyph or invalid cluster");
            codepoints.insert(codepoints.end(),closure.begin(),closure.end());
            RequireUI(FontAtlasBuilder::Build(bytes,codepoints,atlas),"shaped glyph atlas failed");
            for(auto glyph:shaped) RequireUI(atlas.Glyphs.contains(glyph.Key),"shaped glyph missing from atlas");
            auto layout=TextLayoutEngine::Build(atlas,text,32,0,TextAlignment::Left);
            RequireUI(!layout.Glyphs.empty() && layout.Width>0 && layout.Carets.contains(0) && layout.Carets.contains(text.size()),"shaped layout lost pixels/carets");
            RequireUI(shaped.size()<codepoints.size(),"shaping did not consume source font");
            if(file=="NotoSansDevanagari.ttf") RequireUI(shaped.front().Begin==0 && shaped.front().End==text.size(),"Indic conjunct did not form one shaping cluster");
            if(file=="NotoNaskhArabic.ttf") RequireUI(layout.Carets.at(0).x>layout.Carets.at(text.size()).x,"Arabic caret direction is wrong");
        }
        std::cout<<"PASS HarfBuzz Indic/Arabic shaping, glyph atlas and caret mapping\n";
    }

    void TestRichTextColorTags() {
        using namespace TomCat;
        const glm::vec4 base{1.0f, 1.0f, 1.0f, 1.0f};
        const glm::vec4 red{1.0f, 0.0f, 0.0f, 1.0f};
        const glm::vec4 green{0.0f, 1.0f, 0.0f, 1.0f};
        {
            const RichTextMarkup m = ParseRichTextColorTags("A<color=#FF0000>B</color>C", base);
            RequireUI(m.Visible == "ABC", "open/close tags must be stripped");
            RequireUI(m.Spans.size() == 1
                && m.Spans[0].first.first == 1 && m.Spans[0].first.second == 2
                && m.Spans[0].second == red,
                "a single span must cover exactly the tagged range");
            RequireUI(RichTextColorAt(m, 0, base) == base
                && RichTextColorAt(m, 1, base) == red
                && RichTextColorAt(m, 2, base) == base,
                "color lookup must resolve base, span and base again");
        }
        {
            const RichTextMarkup m = ParseRichTextColorTags("<color=#00ff0080>X", base);
            RequireUI(m.Visible == "X" && m.Spans.size() == 1
                && m.Spans[0].first.first == 0 && m.Spans[0].first.second == 1
                && Near(m.Spans[0].second.g, 1.0f)
                && Near(m.Spans[0].second.a, 128.0f / 255.0f),
                "8-digit hex and an unclosed span must color to the end");
        }
        {
            const RichTextMarkup m = ParseRichTextColorTags(
                "<color=#FF0000>A<color=#00FF00>B</color>C</color>D", base);
            RequireUI(m.Visible == "ABCD" && m.Spans.size() == 3,
                "nested spans resolved to the wrong run count");
            RequireUI(m.Spans[0].first.first == 0 && m.Spans[0].first.second == 1
                && m.Spans[1].first.first == 1 && m.Spans[1].first.second == 2
                && m.Spans[2].first.first == 2 && m.Spans[2].first.second == 3,
                "nested spans must tile the visible range without overlap");
            RequireUI(m.Spans[0].second == red && m.Spans[1].second == green
                && m.Spans[2].second == red,
                "a nested close must restore the enclosing color");
        }
        for (const char* literal : {"<color=red>X</color>", "<color=#12>X", "A</color>B",
            "<color=#GG0000>X", "<color=#FF0000X>Y"})
        {
            const RichTextMarkup m = ParseRichTextColorTags(literal, base);
            RequireUI(m.Visible == literal && m.Spans.empty(),
                "malformed markup must render literally");
        }
        {
            const RichTextMarkup m = ParseRichTextColorTags("<COLOR=#ff0000>a</COLOR>", base);
            RequireUI(m.Visible == "a" && m.Spans.size() == 1
                && m.Spans[0].second == red,
                "tag matching must be case-insensitive");
        }
        // Glyphs carry their source byte offset so spans resolve per glyph.
        {
            const std::array<uint32_t, 2> codepoints = { 'A', 'B' };
            TomCat::FontAtlasData atlas;
            RequireUI(TomCat::FontAtlasBuilder::Build(
                std::span<const uint8_t>{}, codepoints, atlas),
                "procedural rich-text atlas could not be built");
            const TomCat::TextLayoutResult layout = TomCat::TextLayoutEngine::Build(
                atlas, "AB", 24.0f, 0.0f, TomCat::TextAlignment::Left);
            RequireUI(layout.Glyphs.size() == 2
                && layout.Glyphs[0].SourceBegin == 0
                && layout.Glyphs[1].SourceBegin == 1,
                "glyph quads must carry their source byte offsets");
            const RichTextMarkup m = ParseRichTextColorTags(
                "<color=#FF0000>A</color>B", base);
            RequireUI(m.Visible == "AB", "span markup changed the visible text");
            const TomCat::TextLayoutResult spanLayout = TomCat::TextLayoutEngine::Build(
                atlas, m.Visible, 24.0f, 0.0f, TomCat::TextAlignment::Left);
            RequireUI(spanLayout.Glyphs.size() == 2
                && RichTextColorAt(m, spanLayout.Glyphs[0].SourceBegin, base) == red
                && RichTextColorAt(m, spanLayout.Glyphs[1].SourceBegin, base) == base,
                "per-glyph color lookup missed the tagged glyph");
        }
        std::cout << "PASS rich-text color tags, spans and per-glyph mapping\n";
    }

    void TestUnicodeProduction() {
        using namespace TomCat;
        const std::string combining = "e\xcc\x81";
        const std::string family = "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7";
        RequireUI(UnicodeText::GraphemeBoundaries(combining + family).size() == 3, "combining/ZWJ clusters split");
        RequireUI(UnicodeText::Previous(combining + family, combining.size()+family.size()) == combining.size(), "grapheme backspace boundary wrong");
        RequireUI(UnicodeText::PluralCategory("ru", 2) == "few" && UnicodeText::PluralCategory("ar", 0) == "zero", "CLDR plural rules missing");
        RequireUI(UnicodeText::FormatNumber("de",1234.5) == "1.234,5", "locale number formatting wrong");
        const std::string hebrew = "\xd7\x90\xd7\x91\xd7\x92";
        const auto visual = UnicodeText::VisualClusters(hebrew);
        RequireUI(visual.size() == 3 && visual.front().Begin == 4 && visual.front().RTL, "bidi logical mapping wrong");
        Input::NotifyComposition(true, combining, static_cast<uint32_t>(combining.size()));
        RequireUI(Input::GetComposition().Active && Input::GetTextInput().empty(), "preedit leaked into committed text");
        Input::NotifyWindowFocus(false, 0);
        RequireUI(!Input::GetComposition().Active, "composition survived focus loss");
        Input::ClearState();
    }

	void TestProductUIControls()
	{
		using namespace TomCat;
		auto scene = CreateRef<Scene>();
		Entity canvas = scene->CreateEntity("Product UI");
		canvas.AddComponent<Canvas>().ScaleMode = CanvasScaleMode::ConstantPixelSize;
		canvas.AddComponent<UIEventSystem>();
		canvas.AddComponent<UITheme>().FontScale = 1.25f;
		auto createControl = [&](const char* name, float y, glm::vec2 size)
		{
			Entity entity = scene->CreateEntity(name);
			auto& transform = entity.AddComponent<RectTransform>();
			transform.AnchorMin = transform.AnchorMax = transform.Pivot = { 0.0f, 1.0f };
			transform.AnchoredPosition = { 10.0f, -y };
			transform.SizeDelta = size;
			RequireUI(scene->SetParent(entity, canvas), "could not parent product UI control");
			return entity;
		};
		Entity sliderEntity = createControl("Volume", 10.0f, { 200.0f, 30.0f });
		auto& slider = sliderEntity.AddComponent<UISlider>();
		slider.Minimum = -10.0f; slider.Maximum = 10.0f; slider.Step = 1.0f;
		Entity inputEntity = createControl("Name", 60.0f, { 200.0f, 30.0f });
		auto& field = inputEntity.AddComponent<UIInputField>();
		field.CharacterLimit = 3;
		Entity scrollEntity = createControl("List", 110.0f, { 200.0f, 80.0f });
		auto& scroll = scrollEntity.AddComponent<UIScrollView>();
		scroll.ContentSize = { 200.0f, 400.0f };
		scrollEntity.AddComponent<UILayoutGroup>().ControlChildSize = true;
		Entity item = scene->CreateEntity("List item");
		item.AddComponent<RectTransform>();
		item.AddComponent<UIText>().Text = "Fallback";
		item.AddComponent<UILocalizedText>().Key = "play";
		RequireUI(scene->SetParent(item, scrollEntity), "could not parent scroll item");
		auto& localization = canvas.AddComponent<UILocalization>();
		localization.Table = "{en: {play: Play}, zh: {play: '\xE6\xB8\xB8\xE6\x88\x8F'}}";
		const auto* localizationDescriptor = ComponentRegistry::Get().Find(UUID(ComponentIds::UILocalization));
		RequireUI(localizationDescriptor != nullptr, "localization descriptor is missing");
		const auto tableProperty = std::find_if(localizationDescriptor->Properties.begin(), localizationDescriptor->Properties.end(),
			[](const PropertyDescriptor& property) { return property.StableName == "Table"; });
		std::string validationError;
		RequireUI(tableProperty != localizationDescriptor->Properties.end()
			&& !tableProperty->Set(canvas, PropertyValue(std::string("{en: {play: one, play: two}}")), validationError)
			&& !validationError.empty(), "duplicate localization keys were accepted");
		RequireUI(RuntimeUISystem::ResolveText(*scene, item) == "Play", "default locale failed");
		localization.Locale = "zh";
		RequireUI(RuntimeUISystem::ResolveText(*scene, item) == "\xE6\xB8\xB8\xE6\x88\x8F", "language switch failed");
		localization.Locale = "missing";
		RequireUI(RuntimeUISystem::ResolveText(*scene, item) == "Play", "fallback locale failed");
		item.GetComponent<UILocalizedText>().Key = "missing";
		RequireUI(RuntimeUISystem::ResolveText(*scene, item) == "Fallback", "missing key lost authored text");
		item.GetComponent<UILocalizedText>().Key = "play";
		RuntimeUIInputFrame input;
		auto update = [&]() { RuntimeUISystem::UpdateWithInput(*scene, 400, 300, 96.0f, input); };
		input.PointerPosition = { 160.0f, 20.0f }; input.MousePressed = input.MouseHeld = true;
		update();
		RequireUI(Near(slider.Value, 5.0f) && slider.RuntimeDragging && RuntimeUISystem::IsGameplayInputCaptured(), "slider press failed");
		input.MousePressed = false; input.PointerPosition.x = 800.0f; update();
		RequireUI(Near(slider.Value, 10.0f), "slider drag did not clamp outside rectangle");
		input.MouseHeld = false; input.MouseReleased = true; update();
		RequireUI(!slider.RuntimeDragging, "slider retained released drag");
		input = {}; input.KeyboardMovePrevious = true; update();
		RequireUI(Near(slider.Value, 9.0f), "slider keyboard decrement failed");
		input = {}; input.FocusNext = true; update();
		RequireUI(field.RuntimeFocused && !slider.RuntimeFocused, "tab navigation did not reach input");
		input = {}; input.TextInput = "\xE4\xB8\xAD\xF0\x9F\x98\x80" "AB"; update();
		RequireUI(field.Text == "\xE4\xB8\xAD\xF0\x9F\x98\x80" "A" && field.RuntimeChangeSerial == 1, "Unicode character limit split a codepoint");
		input = {}; input.Backspace = true; update(); update();
		RequireUI(field.Text == "\xE4\xB8\xAD", "backspace split a supplementary codepoint");
		input = {}; input.SelectAll = true; input.TextInput = "OK"; update();
		RequireUI(field.Text == "OK", "select-all replacement failed");
		field.ReadOnly = true; input.TextInput = "X"; update();
		RequireUI(field.Text == "OK", "read-only field accepted text");
		field.ReadOnly = false;
		std::string clipboard;
		auto bindClipboard = [&]() { input.WriteClipboard = [&clipboard](const std::string& value) { clipboard = value; return true; }; };
		input = {}; input.SelectAll = input.Copy = true; bindClipboard(); update();
		RequireUI(clipboard == "OK" && field.Text == "OK", "copy changed input text or lost selection");
		input.Copy = false; input.Cut = true;
		input.WriteClipboard = [](const std::string&) { return false; }; update();
		RequireUI(field.Text == "OK", "failed clipboard write still removed cut selection");
		bindClipboard();
		input.Copy = false; input.Cut = true; update();
		RequireUI(field.Text.empty() && clipboard == "OK", "cut did not copy and remove selection");
		input = {}; input.Paste = true; input.ClipboardText = "\xE4\xB8\xAD\xF0\x9F\x98\x80" "AB\n"; update();
		RequireUI(field.Text == "\xE4\xB8\xAD\xF0\x9F\x98\x80" "A", "clipboard paste bypassed Unicode limit");
		field.Password = true;
		clipboard = "unchanged";
		input = {}; input.SelectAll = input.Cut = true; bindClipboard(); update();
		RequireUI(clipboard == "unchanged" && !field.Text.empty(), "password cut leaked or removed text");
		field.Password = false; field.ReadOnly = true;
		input = {}; input.Paste = true; input.ClipboardText = "replaced"; update();
		RequireUI(field.Text == "\xE4\xB8\xAD\xF0\x9F\x98\x80" "A", "read-only field accepted paste");
		field.ReadOnly = false;
		input = {}; input.SelectAll = true; input.TextInput = "OK"; update();
		field.CharacterLimit = 8;
		input = {}; input.DisplayFrame = 700; input.TextInput = "!"; update(); update();
		RequireUI(field.Text == "OK!", "same display-frame text was committed twice");
        field.CharacterLimit = 1;
        input = {}; input.SelectAll = true; input.TextInput = "e"; update();
        input = {}; input.TextInput = "\xcc\x81"; update();
        RequireUI(field.Text == "e\xcc\x81", "combining accent rejected at grapheme limit");
        input = {}; input.TextInput = "x"; update();
        RequireUI(field.Text == "e\xcc\x81", "new grapheme exceeded limit");
        input = {}; input.Backspace = true; update();
        RequireUI(field.Text.empty(), "backspace split combined grapheme");
		field.CharacterLimit = 3;
		input = {}; input.SelectAll = true; input.TextInput = "OK"; update();
		input = {}; input.WindowFocused = false; update();
		RequireUI(!field.RuntimeFocused && !RuntimeUISystem::IsGameplayInputCaptured(), "focus loss retained text capture");
		const auto before = RuntimeUISystem::BuildLayout(*scene, 400, 300, 96.0f);
		input = {}; input.PointerPosition = { 20.0f, 150.0f }; input.ScrollDelta.y = -2.0f; update();
		const auto after = RuntimeUISystem::BuildLayout(*scene, 400, 300, 96.0f);
		RequireUI(Near(scroll.Offset.y, 80.0f) && Near(after.Rectangles.at(item.GetUUID()).Y - before.Rectangles.at(item.GetUUID()).Y, 80.0f)
			&& !after.ClipRegions.at(item.GetUUID()).empty(), "scroll did not move content within its viewport clip");
		input.ScrollDelta.y = -100.0f; update();
		RequireUI(Near(scroll.Offset.y, 320.0f), "scroll exceeded content extent");
        scroll.Virtualized = true; scroll.VirtualItemCount = 100000; scroll.VirtualItemHeight = 20; scroll.Offset.y = 10000;
        auto virtualLayout = RuntimeUISystem::BuildLayout(*scene,400,300,96);
        RequireUI(scroll.RuntimeFirstVisibleIndex == 498 && scroll.RuntimeVisibleCount <= 10 && virtualLayout.RenderOrder.size() < 20, "virtual list expanded logical rows");
        scroll.Virtualized = false;
        field.RuntimeFocused = true;
        const auto committed = field.Text;
        input = {}; input.Composing = true; input.Preedit = "candidate"; input.PreeditCaret = 3; input.Backspace = true; update();
        RequireUI(field.Text == committed && field.RuntimePreedit == "candidate", "preedit modified committed text");
        input = {}; update();

		std::string document, error;
		RequireUI(SceneSerializer(scene).SerializeDocument(document, error), "product UI serialization failed");
		auto loaded = CreateRef<Scene>();
		RequireUI(SceneSerializer(loaded).DeserializeDocument(std::vector<uint8_t>(document.begin(), document.end()), "ProductUI.tomcat", false), "product UI deserialization failed");
		auto loadedField = loaded->FindEntityByUUID(inputEntity.GetUUID());
		RequireUI(loadedField.HasComponent<UIInputField>() && loadedField.GetComponent<UIInputField>().Text == "OK"
			&& !loadedField.GetComponent<UIInputField>().RuntimeFocused && loadedField.GetComponent<UIInputField>().RuntimeChangeSerial == 0
			&& loaded->FindEntityByUUID(canvas.GetUUID()).HasComponent<UITheme>()
			&& RuntimeUISystem::ResolveText(*loaded, loaded->FindEntityByUUID(item.GetUUID())) == "Play", "UI authoring/transient round-trip failed");
		Input::ClearState(); Input::NotifyCharacter(0x4e2d); Input::NotifyCharacter(0x1f600); Input::NotifyCharacter(0xd800); Input::BeginFrame();
		RequireUI(Input::GetTextInput() == "\xE4\xB8\xAD\xF0\x9F\x98\x80", "text snapshot lost IME commit or accepted invalid Unicode");
		Input::BeginFrame();
		RequireUI(Input::GetTextInput().empty(), "text input repeated across frames");
		Input::ClearState();
	}

	void TestSceneAndPrefabRoundTrip()
	{
		UIFixture fixture = BuildUIFixture(TomCat::AssetHandle(4242),
			TomCat::AssetHandle(4343), TomCat::AssetHandle(4244),
			TomCat::AssetHandle(4245));
		const TomCat::UUID sourceAttachment(0x12345678u);
		TomCat::CSharpScriptEntry script;
		script.AttachmentID = sourceAttachment;
		script.ScriptAsset = TomCat::AssetHandle(0x87654321u);
		script.LastKnownClassName = "Game.MenuController";
		fixture.Second.AddComponent<TomCat::CSharpScripts>().Scripts.push_back(script);
		TomCat::UIButtonOnClickListener assignedListener;
		assignedListener.TargetEntity = fixture.Second.GetUUID();
		assignedListener.TargetAttachmentID = sourceAttachment;
		assignedListener.ScriptAsset = script.ScriptAsset;
		assignedListener.MethodName = "Play";
		TomCat::UIButtonOnClickListener targetOnlyListener;
		targetOnlyListener.TargetEntity = fixture.Second.GetUUID();
		auto& serializedButton = fixture.First.GetComponent<TomCat::UIButton>();
		serializedButton.DisabledColor = { 0.13f, 0.27f, 0.41f, 0.55f };
		serializedButton.ColorMultiplier = 1.75f;
		serializedButton.OnClick = { assignedListener, targetOnlyListener };
		serializedButton.RuntimeClickSerial = 99;
		std::string document, error;
		RequireUI(TomCat::SceneSerializer(fixture.Scene).SerializeDocument(document,
			error), "Runtime UI Scene 11 serialization failed");
		RequireUI(document.find("TomCat.UIText") != std::string::npos
			&& document.find(PlayChineseUTF8) != std::string::npos,
			"Runtime UI registered components/text are missing from Scene 11");
		auto decoded = TomCat::CreateRef<TomCat::Scene>();
		RequireUI(TomCat::SceneSerializer(decoded).DeserializeDocument(
			std::vector<uint8_t>(document.begin(), document.end()),
			"RuntimeUIRegression.tomcat", false),
			"Runtime UI Scene 11 deserialization failed");
		TomCat::Entity loaded = decoded->FindEntityByUUID(TomCat::UUID(10003));
		const auto& loadedButton = loaded.GetComponent<TomCat::UIButton>();
		const auto& loadedListeners = loadedButton.OnClick;
		RequireUI(loaded && loaded.HasComponent<TomCat::RectTransform>()
			&& loaded.HasComponent<TomCat::UIImage>()
			&& loaded.HasComponent<TomCat::UIText>()
			&& loaded.HasComponent<TomCat::UIButton>()
			&& loaded.GetComponent<TomCat::UIText>().Text == PlayChineseUTF8
			&& loaded.GetComponent<TomCat::UIText>().Font
				== TomCat::AssetHandle(4242)
			&& loaded.GetComponent<TomCat::UIText>().FallbackFont
				== TomCat::AssetHandle(4244)
			&& loaded.GetComponent<TomCat::UIText>().EmojiFont
				== TomCat::AssetHandle(4245)
			&& loadedListeners.size() == 2
			&& loadedListeners[0].TargetEntity == fixture.Second.GetUUID()
			&& loadedListeners[0].TargetAttachmentID == sourceAttachment
			&& loadedListeners[0].ScriptAsset == script.ScriptAsset
			&& loadedListeners[0].MethodName == "Play"
			&& loadedListeners[1].TargetEntity == fixture.Second.GetUUID()
			&& static_cast<uint64_t>(loadedListeners[1].TargetAttachmentID) == 0
			&& static_cast<uint64_t>(loadedListeners[1].ScriptAsset) == 0
			&& loadedListeners[1].MethodName.empty()
			&& Near(loadedButton.DisabledColor.r, 0.13f)
			&& Near(loadedButton.DisabledColor.g, 0.27f)
			&& Near(loadedButton.DisabledColor.b, 0.41f)
			&& Near(loadedButton.DisabledColor.a, 0.55f)
			&& Near(loadedButton.ColorMultiplier, 1.75f)
			&& loadedButton.RuntimeClickSerial == 0,
			"Runtime UI authoring fields or transient reset did not round-trip");

		const YAML::Node root = YAML::Load(document);
		YAML::Node v2Document = YAML::Clone(root);
		bool downgradedV2Button = false;
		for (YAML::Node entityNode : v2Document["Entities"])
		{
			if (entityNode["Entity"].as<uint64_t>() != 10003)
				continue;
			for (YAML::Node component : entityNode["Components"])
			{
				if (component["StableName"].as<std::string>() != "TomCat.UIButton")
					continue;
				YAML::Node v2Fields(YAML::NodeType::Sequence);
				for (const YAML::Node& field : component["Properties"]["Fields"])
				{
					const std::string stableName = field["StableName"].as<std::string>();
					if (stableName != "DisabledColor"
						&& stableName != "ColorMultiplier")
						v2Fields.push_back(YAML::Clone(field));
				}
				component["SchemaVersion"] = 2;
				component["Properties"]["Fields"] = v2Fields;
				downgradedV2Button = true;
			}
		}
		YAML::Emitter v2Output;
		v2Output << v2Document;
		auto migratedV2 = TomCat::CreateRef<TomCat::Scene>();
		RequireUI(downgradedV2Button && v2Output.good()
			&& !TomCat::SceneSerializer(migratedV2).DeserializeDocument(
				std::vector<uint8_t>(v2Output.c_str(),
					v2Output.c_str() + std::strlen(v2Output.c_str())),
				"RuntimeUIRegression-v2.tomcat", false),
			"old UIButton v2 must be rejected");
		YAML::Node v1Document = YAML::Clone(v2Document);
		bool downgradedButton = false;
		for (YAML::Node entityNode : v1Document["Entities"])
		{
			if (entityNode["Entity"].as<uint64_t>() != 10003)
				continue;
			for (YAML::Node component : entityNode["Components"])
			{
				if (component["StableName"].as<std::string>() != "TomCat.UIButton")
					continue;
				component["SchemaVersion"] = 1;
				component["Properties"] = component["Properties"]["Fields"];
				downgradedButton = true;
			}
		}
		YAML::Emitter v1Output;
		v1Output << v1Document;
		auto migratedV1 = TomCat::CreateRef<TomCat::Scene>();
		RequireUI(downgradedButton && v1Output.good()
			&& !TomCat::SceneSerializer(migratedV1).DeserializeDocument(
				std::vector<uint8_t>(v1Output.c_str(),
					v1Output.c_str() + std::strlen(v1Output.c_str())),
				"RuntimeUIRegression-v1.tomcat", false),
			"old UIButton v1 must be rejected");
		bool sawFont = false, sawFallbackFont = false, sawEmojiFont = false;
		bool sawImage = false;
		RequireUI(TomCat::AssetReferenceVisitor::VisitScene(root,
			[&](const TomCat::SerializedAssetReference& reference)
			{
				sawFont = sawFont || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::Font
					&& static_cast<uint64_t>(reference.Handle) == 4242
					&& reference.ExpectedType == TomCat::AssetType::Font);
				sawFallbackFont = sawFallbackFont || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::Font
					&& static_cast<uint64_t>(reference.Handle) == 4244
					&& reference.ExpectedType == TomCat::AssetType::Font);
				sawEmojiFont = sawEmojiFont || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::Font
					&& static_cast<uint64_t>(reference.Handle) == 4245
					&& reference.ExpectedType == TomCat::AssetType::Font);
				sawImage = sawImage || (reference.Kind
					== TomCat::SerializedAssetReferenceKind::UIImage
					&& static_cast<uint64_t>(reference.Handle) == 4343
					&& reference.ExpectedType == TomCat::AssetType::Texture2D);
				return true;
			}, error) && sawFont && sawFallbackFont && sawEmojiFont && sawImage,
			"Scene/Cook traversal missed a UIText font-chain or UIImage asset");

		TomCat::Entity duplicateRoot = fixture.Scene->DuplicateEntity(fixture.Canvas);
		RequireUI(duplicateRoot, "Runtime UI duplicate hierarchy root was not created");
		TomCat::Entity duplicateFirst;
		TomCat::Entity duplicateSecond;
		std::vector<TomCat::Entity> pending{ duplicateRoot };
		while (!pending.empty())
		{
			TomCat::Entity current = pending.back();
			pending.pop_back();
			if (current.HasComponent<TomCat::UIButton>()
				&& !current.GetComponent<TomCat::UIButton>().OnClick.empty())
				duplicateFirst = current;
			if (current.HasComponent<TomCat::CSharpScripts>())
				duplicateSecond = current;
			for (TomCat::UUID child : fixture.Scene->GetChildrenUUIDs(current))
				pending.push_back(fixture.Scene->FindEntityByUUID(child));
		}
		RequireUI(duplicateFirst && duplicateSecond,
			"Runtime UI duplicate hierarchy lost callback button descendants");
		RequireUI(duplicateSecond.HasComponent<TomCat::CSharpScripts>(),
			"Runtime UI duplicate callback target lost CSharpScripts");
		const TomCat::UUID duplicateAttachment = duplicateSecond
			.GetComponent<TomCat::CSharpScripts>().Scripts.front().AttachmentID;
		const auto& duplicateListeners =
			duplicateFirst.GetComponent<TomCat::UIButton>().OnClick;
		RequireUI(duplicateListeners.size() == 2
			&& duplicateListeners[0].TargetEntity == duplicateSecond.GetUUID()
			&& duplicateListeners[0].TargetAttachmentID == duplicateAttachment
			&& duplicateAttachment != sourceAttachment
			&& duplicateListeners[1].TargetEntity == duplicateSecond.GetUUID(),
			"DuplicateEntity did not remap UIButton entity and attachment targets");

		TomCat::PrefabArchive archive;
		RequireUI(TomCat::PrefabArchiveCodec::CaptureSubtree(fixture.Scene,
			fixture.Canvas, archive, error), "Runtime UI Prefab capture failed");
		std::string prefabDocument;
		RequireUI(TomCat::PrefabArchiveCodec::Encode(archive, prefabDocument, error),
			"Runtime UI Prefab encode failed");
		TomCat::PrefabArchive decodedPrefab;
		RequireUI(TomCat::PrefabArchiveCodec::Decode(
			std::vector<uint8_t>(prefabDocument.begin(), prefabDocument.end()),
			"RuntimeUIRegression.tcprefab", decodedPrefab, error),
			"Runtime UI Prefab decode failed");
		TomCat::Scene destination;
		TomCat::PrefabInstantiateOptions options;
		options.ResolveAssets = false;
		TomCat::PrefabInstantiationResult instance;
		RequireUI(TomCat::PrefabArchiveCodec::Instantiate(decodedPrefab, destination,
			options, instance, error) && instance.Entities.size() == 4
			&& instance.Root.HasComponent<TomCat::Canvas>()
			&& instance.Root.HasComponent<TomCat::UIEventSystem>(),
			"Runtime UI Prefab did not instantiate its complete hierarchy");
		TomCat::Entity prefabFirst;
		TomCat::Entity prefabSecond;
		for (TomCat::Entity created : instance.Entities)
		{
			if (created.GetName() == "First button") prefabFirst = created;
			if (created.GetName() == "Second button") prefabSecond = created;
		}
		RequireUI(prefabFirst && prefabSecond
			&& prefabSecond.HasComponent<TomCat::CSharpScripts>()
			&& !prefabSecond.GetComponent<TomCat::CSharpScripts>().Scripts.empty(),
			"Prefab instance lost UIButton callback target script");
		const TomCat::UUID prefabAttachment = prefabSecond
			.GetComponent<TomCat::CSharpScripts>().Scripts.front().AttachmentID;
		const auto& prefabListeners =
			prefabFirst.GetComponent<TomCat::UIButton>().OnClick;
		RequireUI(prefabListeners.size() == 2
			&& prefabListeners[0].TargetEntity == prefabSecond.GetUUID()
			&& prefabListeners[0].TargetAttachmentID == prefabAttachment
			&& prefabAttachment != sourceAttachment
			&& prefabListeners[1].TargetEntity == prefabSecond.GetUUID(),
			"Prefab instantiate did not remap UIButton entity and attachment targets");
	}

	void TestPersistentButtonCallbacks()
	{
		UIFixture fixture = BuildUIFixture();
		constexpr uint64_t ScriptAsset = 70001;
		const TomCat::UUID attachment(70002);
		TomCat::CSharpScriptEntry entry;
		entry.AttachmentID = attachment;
		entry.ScriptAsset = TomCat::AssetHandle(ScriptAsset);
		entry.LastKnownClassName = "Game.MenuController";
		fixture.Second.AddComponent<TomCat::CSharpScripts>().Scripts.push_back(entry);
		TomCat::UIButtonOnClickListener listener;
		listener.TargetEntity = fixture.Second.GetUUID();
		listener.TargetAttachmentID = attachment;
		listener.ScriptAsset = TomCat::AssetHandle(ScriptAsset);
		listener.MethodName = "Play";
		fixture.First.GetComponent<TomCat::UIButton>().OnClick.push_back(listener);

		auto runtime = std::make_shared<UICallbackRuntime>();
		TomCat::Scripting::ScriptEngine::Get().SetRuntime(runtime);
		const uint64_t session = TomCat::Scripting::ScriptEngine::Get().StartScene(
			*fixture.Scene, 17);
		RequireUI(session != 0, "could not start Runtime UI callback script session");
		runtime->Calls.clear();

		const TomCat::RuntimeUILayoutSnapshot layout =
			TomCat::RuntimeUISystem::BuildLayout(*fixture.Scene, 1920, 1080, 96.0f);
		const TomCat::UIRect rectangle = layout.Rectangles.at(fixture.First.GetUUID());
		TomCat::RuntimeUIInputFrame input;
		input.PointerPosition = { rectangle.X + 5.0f,
			1080.0f - (rectangle.Y + 5.0f) };
		input.MousePressed = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(runtime->Invocations.empty(),
			"UIButton invoked OnClick on pointer press instead of release");
		input.MousePressed = false;
		input.MouseReleased = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		TomCat::Scripting::ScriptEngine::Get().UpdateAll(session, 1.0f / 60.0f);
		RequireUI(runtime->Invocations.size() == 1
			&& runtime->Invocations[0].first == static_cast<uint64_t>(attachment)
			&& runtime->Invocations[0].second == "Play"
			&& runtime->Calls.size() == 2
			&& runtime->Calls[0] == "InvokeMethod"
			&& runtime->Calls[1] == "UpdateAll",
			"mouse release did not invoke the exact listener once before OnUpdate");

		input = {};
		input.KeyboardSubmit = true;
		TomCat::RuntimeUISystem::UpdateWithInput(*fixture.Scene, 1920, 1080,
			96.0f, input);
		RequireUI(runtime->Invocations.size() == 2,
			"keyboard Submit did not invoke UIButton.OnClick exactly once");
		TomCat::Scripting::ScriptEngine::Get().StopScene(session);
		TomCat::Scripting::ScriptEngine::Get().SetRuntime({});
	}

	class TemporaryUIProject final
	{
	public:
		TemporaryUIProject()
		{
			TomCat::AssetManager::Get().Shutdown();
			Root = std::filesystem::temp_directory_path()
				/ ("tomcat_runtime_ui_" + std::to_string(
					static_cast<uint64_t>(TomCat::UUID())));
		}
		~TemporaryUIProject()
		{
			TomCat::AssetManager::Get().Shutdown();
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
		std::filesystem::path Root;
	};

	std::vector<uint8_t> MakeTwoByOneTGA()
	{
		std::vector<uint8_t> bytes(18 + 8, 0);
		bytes[2] = 2;
		bytes[12] = 2;
		bytes[14] = 1;
		bytes[16] = 32;
		bytes[17] = 0x28;
		bytes[18] = 0; bytes[19] = 0; bytes[20] = 255; bytes[21] = 255;
		bytes[22] = 0; bytes[23] = 255; bytes[24] = 0; bytes[25] = 255;
		return bytes;
	}

	TomCat::FontStreamingStats WaitForFontPreparation()
	{
		TomCat::FontManager& fonts = TomCat::FontManager::Get();
		const auto deadline = std::chrono::steady_clock::now()
			+ std::chrono::seconds(10);
		for (;;)
		{
			// A zero publication budget retries the non-blocking backlog without
			// touching Texture2D, so this helper is valid without an OpenGL context.
			(void)fonts.PumpPublishes(0, 0);
			const TomCat::FontStreamingStats stats = fonts.GetStreamingStats();
			if (stats.PreparedCount > 0 && stats.JobsInFlight == 0)
				return stats;
			if (std::chrono::steady_clock::now() >= deadline)
				throw std::runtime_error(
					"timed out waiting for asynchronous font preparation");
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

	void TestRichTextAndFlipRendering()
	{
		using namespace TomCat;
		HiddenOpenGLContext context;
		RequireUI(context.IsAvailable(),
			"rich text/flip rendering requires an OpenGL context");
		auto& fonts = FontManager::Get();
		(void)fonts.Load(AssetHandle(BuiltInLegacyRuntimeFontHandleValue), "AB");
		(void)WaitForFontPreparation();
		(void)fonts.PumpPublishes();
		const auto font = fonts.Load(AssetHandle(BuiltInLegacyRuntimeFontHandleValue), "AB");
		RequireUI(font && font->GetTexture(),
			"built-in legacy font did not publish for pixel validation");

		FramebufferSpecification specification;
		specification.Width = specification.Height = 128;
		specification.Attachments = { FramebufferTextureFormat::RGBA8 };
		auto target = Framebuffer::Create(specification);
		RequireUI(target != nullptr, "flip/rich-text target framebuffer missing");
		target->Bind();
		const Camera camera(glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f));

		// Flip mirrors the texture region: an asymmetric left-red/right-blue
		// texture must swap halves under ApplySpriteFlip.
		const auto texture = Texture2D::Create(4, 4);
		std::vector<uint8_t> texels(4 * 4 * 4);
		for (uint32_t y = 0; y < 4; ++y)
			for (uint32_t x = 0; x < 4; ++x)
			{
				texels[(y * 4 + x) * 4 + 0] = x < 2 ? 255 : 0;
				texels[(y * 4 + x) * 4 + 2] = x < 2 ? 0 : 255;
				texels[(y * 4 + x) * 4 + 3] = 255;
			}
		texture->SetData(texels.data(), static_cast<uint32_t>(texels.size()));
		auto drawMirrored = [&](bool flipX)
		{
			RenderCommand::SetClearColor({ 0, 0, 0, 1 });
			RenderCommand::Clear();
			Renderer2D::BeginScene(camera, glm::mat4(1));
			glm::vec2 uvMin(0.0f), uvMax(1.0f);
			Renderer2D::ApplySpriteFlip(flipX, false, uvMin, uvMax);
			Renderer2D::DrawTexturedQuadRegion(
				glm::scale(glm::mat4(1), glm::vec3(2.0f, 2.0f, 1.0f)),
				texture, uvMin, uvMax, { 1, 1, 1, 1 }, -1);
			Renderer2D::EndScene();
		};
		auto sample = [&](float ndcX, float ndcY)
		{
			std::array<uint8_t, 4> pixel{};
			glReadBuffer(GL_COLOR_ATTACHMENT0);
			glReadPixels(static_cast<int>((ndcX * 0.5f + 0.5f) * 128.0f),
				static_cast<int>((ndcY * 0.5f + 0.5f) * 128.0f),
				1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
			return pixel;
		};
		drawMirrored(false);
		RequireUI(sample(-0.5f, 0.0f)[0] > 200 && sample(-0.5f, 0.0f)[2] < 50
			&& sample(0.5f, 0.0f)[2] > 200 && sample(0.5f, 0.0f)[0] < 50,
			"unflipped asymmetric texture must show red then blue halves");
		drawMirrored(true);
		RequireUI(sample(-0.5f, 0.0f)[2] > 200 && sample(-0.5f, 0.0f)[0] < 50
			&& sample(0.5f, 0.0f)[0] > 200 && sample(0.5f, 0.0f)[2] < 50,
			"FlipX must mirror the texture region across the quad");
		RequireUI(glGetError() == GL_NO_ERROR,
			"sprite flip rendering produced a GL error");

		// Rich text: a tagged glyph renders its span color, plain glyphs stay
		// on the component color.
		Scene scene;
		Entity text = scene.CreateEntity("Rich Text");
		auto& transform = text.GetComponent<Transform>();
		transform._Translation = { -0.6f, -0.55f, 0.0f };
		transform._LocalTranslation = transform._Translation;
		auto& renderer = text.AddComponent<TextRenderer>();
		renderer.Font = AssetHandle(BuiltInLegacyRuntimeFontHandleValue);
		renderer.Text = "<color=#FF0000>A</color>B";
		renderer.FontSize = 1.0f;
		renderer.Color = { 1, 1, 1, 1 };
		const TextLayoutResult layout = TextLayoutEngine::Build(
			font->GetAtlas(), "AB", renderer.FontSize, 0.0f, TextAlignment::Left);
		RequireUI(layout.Glyphs.size() == 2,
			"rich text visible layout must keep both glyphs");
		RenderCommand::SetClearColor({ 0, 0, 0, 1 });
		RenderCommand::Clear();
		Renderer2D::BeginScene(camera, glm::mat4(1));
		RuntimeUISystem::RenderWorldText(scene);
		Renderer2D::EndScene();
		std::vector<uint8_t> richPixels(128 * 128 * 4);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glReadPixels(0, 0, 128, 128, GL_RGBA, GL_UNSIGNED_BYTE,
			richPixels.data());
		size_t redGlyphPixels = 0;
		size_t whiteGlyphPixels = 0;
		for (size_t offset = 0; offset < richPixels.size(); offset += 4)
		{
			if (richPixels[offset] > 150 && richPixels[offset + 1] < 100
				&& richPixels[offset + 2] < 100)
				++redGlyphPixels;
			else if (richPixels[offset] > 150 && richPixels[offset + 1] > 150
				&& richPixels[offset + 2] > 150)
				++whiteGlyphPixels;
		}
		RequireUI(redGlyphPixels > 5,
			"the tagged glyph did not render its span color");
		RequireUI(whiteGlyphPixels > 5,
			"the untagged glyph did not keep the component color");
		RequireUI(glGetError() == GL_NO_ERROR,
			"rich text rendering produced a GL error");
		std::cout << "PASS sprite flip and rich-text color pixel readback (red="
			<< redGlyphPixels << " white=" << whiteGlyphPixels << ")\n";
		target->Unbind();
		std::cout << "PASS sprite flip and rich-text color pixel readback\n";
	}

	void TestCoinRunnerHUD()
	{
		HiddenOpenGLContext context;
		RequireUI(context.IsAvailable(), "CoinRunner HUD requires an OpenGL context");
		TemporaryUIProject environment;
		TomCat::ProjectConfig config;
		config.Name = "HUD Source Poll";
		auto project = TomCat::Project::CreateNew(environment.Root / "Project.tcproj", config);
		auto& assets = TomCat::AssetManager::Get();
		RequireUI(project && assets.SetProject(project), "could not create HUD polling project");
		auto scene = TomCat::CreateRef<TomCat::Scene>();
		std::filesystem::path root;
		for (auto dir : { GetExecutableDirectory(), std::filesystem::current_path() })
		{
			for (int depth = 0; depth < 8 && !dir.empty(); ++depth)
			{
				if (std::filesystem::is_regular_file(dir / "Samples/CoinRunner/Assets/Scene/level.tomcat"))
				{
					root = dir;
					break;
				}
				if (!dir.has_parent_path() || dir == dir.parent_path())
					break;
				dir = dir.parent_path();
			}
			if (!root.empty())
				break;
		}
		RequireUI(!root.empty() && TomCat::SceneSerializer(scene).Deserialize(root / "Samples/CoinRunner/Assets/Scene/level.tomcat"),
			"could not load checked-in CoinRunner scene");
		auto score = scene->FindEntityByUUID(TomCat::UUID(0xC01A000000000200ULL));
		RequireUI(score && score.HasComponent<TomCat::UIText>(), "CoinRunner score text is missing");
		auto& label = score.GetComponent<TomCat::UIText>();
		label.Color = {1,1,1,1};
		auto& fonts = TomCat::FontManager::Get();
		(void)fonts.Load(label.Font, label.Text);
		(void)WaitForFontPreparation();
		(void)fonts.PumpPublishes();
		RequireUI(fonts.Load(label.Font, label.Text) != nullptr, "CoinRunner font was not published");
		const auto publishedFont = fonts.Load(label.Font, label.Text);
		for (const glm::uvec2 size : {glm::uvec2(1280,720), glm::uvec2(1920,1080)})
			for (float scale : {1.0f, 1.5f, 1.75f, 2.0f})
			{
				RequireUI(assets.Refresh(false), "script discovery refresh failed");
				RequireUI(fonts.Load(label.Font, label.Text) == publishedFont,
					"unchanged script discovery discarded the visible font atlas");
				scene->SetRuntimeUIViewportMetrics({0,0}, scale, {1,1});
				const auto layout = TomCat::RuntimeUISystem::BuildLayout(*scene, size.x, size.y, 96.0f*scale);
				const auto found = layout.Rectangles.find(score.GetUUID());
				RequireUI(found != layout.Rectangles.end() && found->second.Y >= 0
					&& found->second.Y + found->second.Height <= size.y,
					"CoinRunner HUD escaped the viewport at high DPI");
				const auto pixels = CaptureEditModeGamePreview(*scene, size.x, size.y);
				size_t whitePixels = 0;
				for (size_t j=0; j<pixels.size(); j+=4)
					if (pixels[j]>240 && pixels[j+1]>240 && pixels[j+2]>240) ++whitePixels;
				RequireUI(whitePixels > 50, "CoinRunner Game view contains no visible score glyphs");
			}
		// Undo replaces the scene while retaining the already published font atlas.
		for (int restore = 0; restore < 3; ++restore)
		{
			std::string document, error;
			RequireUI(TomCat::SceneArchiveCodec::Encode(scene, document, error), "HUD snapshot encode failed");
			auto restored = TomCat::CreateRef<TomCat::Scene>();
			RequireUI(TomCat::SceneArchiveCodec::Decode({document.begin(), document.end()}, restored,
				root / "Samples/CoinRunner/Assets/Scene/level.tomcat", true), "HUD snapshot restore failed");
			scene = std::move(restored);
			auto visible = [](const std::vector<uint8_t>& pixels) {
				size_t count = 0;
				for (size_t j = 0; j < pixels.size(); j += 4)
					if (pixels[j] > 240 && pixels[j+1] > 240 && pixels[j+2] > 240) ++count;
				return count > 50;
			};
			RequireUI(visible(CaptureEditModeGamePreview(*scene, 1280, 720)), "HUD vanished from Game after undo restore");
			TomCat::EditorCamera camera(30.0f, 16.0f/9.0f, 0.1f, 1000.0f);
			camera.Set2DMode(true);
			camera.SetViewportSize(1280, 720);
			const auto resolution = scene->FindEntityByUUID(TomCat::UUID(0xC01A000000000202ULL)).GetComponent<TomCat::Canvas>().ReferenceResolution;
			const auto canvas = TomCat::RuntimeUISystem::GetEditorCanvasTransform(resolution);
			camera.FrameBounds(glm::vec3(canvas * glm::vec4(0,0,0,1)), glm::vec3(canvas * glm::vec4(resolution,0,1)));
			RequireUI(visible(CaptureEditorUI(*scene, 1280, 720, camera)), "HUD vanished from Scene after undo restore");
		}
		// Visual coverage above complements the headless gameplay/save smoke.
		RequireUI(assets.Refresh(), "explicit resource refresh failed");
		RequireUI(fonts.Load(TomCat::GetDefaultRuntimeFontHandle(), "Score") != publishedFont,
			"explicit refresh must still invalidate cached resources");
		std::cout << "PASS CoinRunner HUD pixels, unchanged source polls, Scene/Game undo restore and explicit invalidation" << std::endl;
	}

	void TestCookedRuntimeUIRoundTrip()
	{
		TemporaryUIProject environment;
		TomCat::ProjectConfig config;
		config.Name = "Runtime UI Cook Regression";
		config.Template = "2D";
		config.AssetDirectory = "Assets";
		config.StartScene = "Main.tomcat";
		auto project = TomCat::Project::CreateNew(
			environment.Root / "Project.tcproj", config);
		RequireUI(project != nullptr, "could not create Runtime UI Cook project");
		const std::filesystem::path sourceFont = TomCat::GetBuiltInFontAssetPath(
			TomCat::GetDefaultRuntimeFontHandle());
		RequireUI(!sourceFont.empty(), "could not locate Cook font source");
		const std::filesystem::path fontPath = project->GetAssetPath() / "UIFont.ttf";
		const std::filesystem::path fallbackFontPath =
			project->GetAssetPath() / "UIFallback.ttf";
		const std::filesystem::path emojiFontPath =
			project->GetAssetPath() / "UIEmoji.ttf";
		const std::filesystem::path imagePath = project->GetAssetPath() / "Panel.tga";
		const std::vector<uint8_t> fontBytes = ReadBinary(sourceFont);
		WriteBinary(fontPath, fontBytes);
		WriteBinary(fallbackFontPath, DecodeBase64(SyntheticCJKFontBase64));
		WriteBinary(emojiFontPath, DecodeBase64(SyntheticEmojiFontBase64));
		WriteBinary(imagePath, MakeTwoByOneTGA());

		TomCat::AssetManager& assets = TomCat::AssetManager::Get();
		RequireUI(assets.SetProject(project),
			"could not initialize assets for Runtime UI Cook");
		const TomCat::AssetMetadata* fontMetadata = assets.Registry().GetMetadata(fontPath);
		const TomCat::AssetMetadata* fallbackFontMetadata =
			assets.Registry().GetMetadata(fallbackFontPath);
		const TomCat::AssetMetadata* emojiFontMetadata =
			assets.Registry().GetMetadata(emojiFontPath);
		const TomCat::AssetMetadata* imageMetadata = assets.Registry().GetMetadata(imagePath);
		RequireUI(fontMetadata && fontMetadata->Type == TomCat::AssetType::Font
			&& fallbackFontMetadata
			&& fallbackFontMetadata->Type == TomCat::AssetType::Font
			&& emojiFontMetadata
			&& emojiFontMetadata->Type == TomCat::AssetType::Font
			&& imageMetadata && imageMetadata->Type == TomCat::AssetType::Texture2D,
			"Runtime UI font-chain/image source types were not imported");
		const TomCat::AssetHandle fontHandle = fontMetadata->Handle;
		const TomCat::AssetHandle fallbackFontHandle = fallbackFontMetadata->Handle;
		const TomCat::AssetHandle emojiFontHandle = emojiFontMetadata->Handle;
		const TomCat::AssetHandle imageHandle = imageMetadata->Handle;
		const TomCat::AssetLoadResult importedFont =
			assets.LoadImportedArtifact(fontHandle);
		RequireUI(importedFont.Succeeded()
			&& importedFont.Artifact.Format == "font/sfnt-v1",
			"SFNT font importer did not publish the expected artifact");

		UIFixture fixture = BuildUIFixture(fontHandle, imageHandle,
			fallbackFontHandle, emojiFontHandle);
		TomCat::Entity legacyDefaultText = fixture.Scene->CreateEntityWithUUID(
			TomCat::UUID(10008), "Legacy default font probe");
		auto& legacyText = legacyDefaultText.AddComponent<TomCat::TextRenderer>();
		legacyText.Font = TomCat::AssetHandle(0);
		legacyText.Text = "Legacy Runtime";
		const TomCat::AssetLoadResult builtInFont = assets.LoadImportedArtifact(
			TomCat::GetDefaultRuntimeFontHandle());
		RequireUI(builtInFont.Succeeded()
			&& builtInFont.Artifact.Type == TomCat::AssetType::Font
			&& !builtInFont.Artifact.Bytes.empty(),
			"authoring could not load the built-in default font");
		const std::filesystem::path scenePath = project->GetAssetPath() / "Main.tomcat";
		RequireUI(TomCat::SceneSerializer(fixture.Scene).Serialize(scenePath),
			"could not serialize Runtime UI Cook scene");
		const TomCat::AssetMetadata* sceneMetadata = assets.Registry().GetMetadata(scenePath);
		RequireUI(sceneMetadata && sceneMetadata->Type == TomCat::AssetType::Scene,
			"Runtime UI Cook scene was not imported");
		const TomCat::AssetHandle sceneHandle = sceneMetadata->Handle;
		RequireUI(project->SetStartScene("Main.tomcat")
			&& project->SetStartSceneHandle(sceneHandle) && project->Save(),
			"could not configure Runtime UI entry Scene");
		const auto fontReferences = assets.FindReferences(fontHandle);
		const auto fallbackFontReferences = assets.FindReferences(fallbackFontHandle);
		const auto emojiFontReferences = assets.FindReferences(emojiFontHandle);
		const auto imageReferences = assets.FindReferences(imageHandle);
		const auto referencesScene = [&](const auto& references)
		{
			return std::any_of(references.begin(), references.end(),
				[&](const TomCat::AssetReference& reference)
				{ return reference.ReferencingAsset == sceneHandle; });
		};
		RequireUI(referencesScene(fontReferences)
			&& referencesScene(fallbackFontReferences)
			&& referencesScene(emojiFontReferences)
			&& referencesScene(imageReferences),
			"Runtime UI font-chain/image were absent from the reference graph");

		assets.ClearManagedCookPayload();
		const std::filesystem::path packagePath =
			environment.Root / "Build" / "RuntimeUI.tcpak";
		RequireUI(assets.CookToPackage(packagePath),
			"Cook rejected valid Runtime UI Font/UIImage dependencies");
		assets.Shutdown();
		RequireUI(assets.MountCookedPackage(packagePath),
			"could not mount Runtime UI Cook package");
		std::vector<uint8_t> cookedPrimary;
		std::vector<uint8_t> cookedFallback;
		std::vector<uint8_t> cookedEmoji;
		std::vector<uint8_t> cookedImage;
		std::vector<uint8_t> cookedBuiltInFont;
		TomCat::AssetType type = TomCat::AssetType::None;
		RequireUI(assets.ReadAssetBytes(fontHandle, cookedPrimary, &type)
			&& type == TomCat::AssetType::Font && !cookedPrimary.empty()
			&& assets.ReadAssetBytes(fallbackFontHandle, cookedFallback, &type)
			&& type == TomCat::AssetType::Font && !cookedFallback.empty()
			&& assets.ReadAssetBytes(emojiFontHandle, cookedEmoji, &type)
			&& type == TomCat::AssetType::Font && !cookedEmoji.empty()
			&& assets.ReadAssetBytes(imageHandle, cookedImage, &type)
			&& type == TomCat::AssetType::Texture2D && !cookedImage.empty()
			&& assets.ReadAssetBytes(TomCat::GetDefaultRuntimeFontHandle(),
				cookedBuiltInFont, &type)
			&& type == TomCat::AssetType::Font && !cookedBuiltInFont.empty(),
			"Cook omitted a Runtime UI font-chain or image dependency");
		const std::array<std::span<const uint8_t>, 3> cookedFontChain = {
			std::span<const uint8_t>(cookedPrimary),
			std::span<const uint8_t>(cookedFallback),
			std::span<const uint8_t>(cookedEmoji)
		};
		const std::vector<uint32_t> cookedCodepoints =
			TomCat::FontAtlasBuilder::DecodeUTF8(MixedUTF8);
		TomCat::FontAtlasData cookedAtlas;
		RequireUI(TomCat::FontAtlasBuilder::Build(cookedFontChain,
			cookedCodepoints, cookedAtlas),
			"Cooked Player font-chain bytes could not build a glyph atlas");
		const TomCat::FontGlyph* latin = cookedAtlas.Find('T');
		const TomCat::FontGlyph* cjk = cookedAtlas.Find(0x4e2d);
		const TomCat::FontGlyph* emoji = cookedAtlas.Find(0x1f600);
		RequireUI(latin && latin->SourceIndex == 0 && latin->AlphaCoverage > 0
			&& cjk && cjk->SourceIndex == 1 && cjk->AlphaCoverage > 0
			&& emoji && emoji->SourceIndex == 2 && emoji->AlphaCoverage > 0,
			"Cooked Player did not preserve primary/CJK/emoji fallback selection");

		TomCat::FontManager& fonts = TomCat::FontManager::Get();
		fonts.ReleaseAll();
		TomCat::AssetJobSystem& jobs = TomCat::AssetJobSystem::Get();
		const TomCat::AssetJobSystem::Limits previousJobLimits = jobs.GetLimits();
		TomCat::AssetJobSystem::Limits singleWorkerLimits = previousJobLimits;
		singleWorkerLimits.WorkerCount = 1;
		jobs.Configure(singleWorkerLimits);
		RequireUI(!fonts.Load(fontHandle, MixedUTF8, fallbackFontHandle,
			emojiFontHandle),
			"first FontManager load synchronously published an atlas");
		const TomCat::FontStreamingStats preparedStats = WaitForFontPreparation();
		RequireUI(preparedStats.PreparedCount == 1
			&& preparedStats.PreparedBytes > 0
			&& preparedStats.PublishedCount == 0,
			"font preparation touched GL or escaped the bounded prepared queue");
		fonts.Release(fontHandle);
		const TomCat::FontStreamingStats releasedStats = fonts.GetStreamingStats();
		RequireUI(releasedStats.BacklogCount == 0
			&& releasedStats.JobsInFlight == 0
			&& releasedStats.PreparedCount == 0
			&& releasedStats.PreparedBytes == 0
			&& releasedStats.PublishedCount == 0,
			"font release retained prepared or published generation state");
		(void)fonts.Load(fontHandle, MixedUTF8, fallbackFontHandle, emojiFontHandle);
		fonts.ReleaseAll();
		const TomCat::FontStreamingStats cancelledStats = fonts.GetStreamingStats();
		RequireUI(cancelledStats.BacklogCount == 0
			&& cancelledStats.JobsInFlight == 0
			&& cancelledStats.PreparedCount == 0
			&& cancelledStats.PreparedBytes == 0
			&& cancelledStats.PublishedCount == 0,
			"font ReleaseAll did not wait for generation cancellation");
		jobs.Configure(previousJobLimits);

		auto loaded = TomCat::CreateRef<TomCat::Scene>();
		RequireUI(TomCat::SceneSerializer(loaded).Deserialize(sceneHandle),
			"Player path could not deserialize cooked Runtime UI Scene 11");
		TomCat::Entity button = loaded->FindEntityByUUID(TomCat::UUID(10003));
		RequireUI(button && button.HasComponent<TomCat::UIText>()
			&& button.HasComponent<TomCat::UIButton>()
			&& button.GetComponent<TomCat::UIText>().Font == fontHandle
			&& button.GetComponent<TomCat::UIText>().FallbackFont
				== fallbackFontHandle
			&& button.GetComponent<TomCat::UIText>().EmojiFont == emojiFontHandle
			&& button.GetComponent<TomCat::UIText>().Text == PlayChineseUTF8,
			"cooked Player Runtime UI fields did not round-trip");

		TomCat::Entity panel = loaded->FindEntityByUUID(TomCat::UUID(10002));
		TomCat::Entity second = loaded->FindEntityByUUID(TomCat::UUID(10004));
		RequireUI(panel && second, "cooked Player UI screenshot hierarchy is incomplete");
		panel.GetComponent<TomCat::UIImage>().Image = TomCat::AssetHandle(0);
		panel.GetComponent<TomCat::UIImage>().PreserveAspect = false;
		panel.GetComponent<TomCat::UIImage>().Color = {
			32.0f / 255.0f, 64.0f / 255.0f, 176.0f / 255.0f, 1.0f };
		button.GetComponent<TomCat::UIImage>().Color = {
			208.0f / 255.0f, 40.0f / 255.0f, 48.0f / 255.0f, 1.0f };
		second.GetComponent<TomCat::UIImage>().Color = {
			40.0f / 255.0f, 184.0f / 255.0f, 72.0f / 255.0f, 1.0f };
		second.GetComponent<TomCat::UIText>().Alignment = TomCat::TextAlignment::Center;

		struct ScreenshotCase
		{
			uint32_t Width;
			uint32_t Height;
			float DPI;
			uint64_t Golden;
		};
		const ScreenshotCase screenshotCases[] = {
			{ 1920, 1080, 96.0f, 4695793982536209286ull },
			{ 1920, 1080, 144.0f, 9333402107257602237ull },
			{ 1920, 1080, 192.0f, 5341880840297431473ull },
			{ 1440, 1080, 96.0f, 7007483290274739818ull },
			{ 1440, 1080, 144.0f, 14558682433443321873ull },
			{ 1440, 1080, 192.0f, 1809843449510516968ull },
			{ 2560, 1080, 96.0f, 5765257838663896052ull },
			{ 2560, 1080, 144.0f, 14767166016224927295ull },
			{ 2560, 1080, 192.0f, 17044906059224153490ull }
		};
		HiddenOpenGLContext context;
		if (!context.IsAvailable())
		{
			std::cout << "SKIP Runtime UI RGBA golden screenshots: "
				<< context.GetUnavailableReason() << std::endl;
			return;
		}

		// Scene view renders Canvas content on a stable reference-resolution plane.
		// The same content remains a full-screen overlay in Runtime/Game view.
		TomCat::Scene editorPlaneScene;
		TomCat::Entity editorCanvas = editorPlaneScene.CreateEntityWithUUID(
			TomCat::UUID(10901), "Editor Plane Canvas");
		auto& editorCanvasComponent = editorCanvas.AddComponent<TomCat::Canvas>();
		editorCanvasComponent.ReferenceResolution = { 400.0f, 200.0f };
		TomCat::Entity editorBackground = editorPlaneScene.CreateEntityWithUUID(
			TomCat::UUID(10902), "Editor Plane Background");
		auto& backgroundRect = editorBackground.AddComponent<TomCat::RectTransform>();
		backgroundRect.AnchorMin = { 0.0f, 0.0f };
		backgroundRect.AnchorMax = { 1.0f, 1.0f };
		backgroundRect.SizeDelta = { 0.0f, 0.0f };
		editorBackground.AddComponent<TomCat::UIImage>().Color =
			{ 1.0f, 0.0f, 1.0f, 1.0f };
		RequireUI(editorPlaneScene.SetParent(editorBackground, editorCanvas),
			"could not parent Editor Canvas background");
		TomCat::Entity editorMarker = editorPlaneScene.CreateEntityWithUUID(
			TomCat::UUID(10903), "Editor Plane Marker");
		auto& markerRect = editorMarker.AddComponent<TomCat::RectTransform>();
		markerRect.AnchorMin = markerRect.AnchorMax = { 0.5f, 0.5f };
		markerRect.SizeDelta = { 40.0f, 20.0f };
		editorMarker.AddComponent<TomCat::UIImage>().Color =
			{ 1.0f, 1.0f, 0.0f, 1.0f };
		RequireUI(editorPlaneScene.SetParent(editorMarker, editorCanvas),
			"could not parent Editor Canvas marker");

		constexpr uint32_t EditorCaptureSize = 512;
		constexpr uint32_t RuntimeWidth = 320;
		constexpr uint32_t RuntimeHeight = 240;
		RequireUI(!editorPlaneScene.GetPrimaryCameraEntity()
			&& editorPlaneScene.HasActiveCanvas(),
			"edit-mode Game preview fixture must use Canvas without a Camera");
		const std::vector<uint8_t> runtimeBefore = CaptureEditModeGamePreview(
			editorPlaneScene, RuntimeWidth, RuntimeHeight);
		TomCat::EditorCamera editorCamera(30.0f, 1.0f, 0.1f, 100.0f);
		editorCamera.Set2DMode(true);
		editorCamera.SetViewportSize(static_cast<float>(EditorCaptureSize),
			static_cast<float>(EditorCaptureSize));
		const glm::mat4 canvasToWorld =
			TomCat::RuntimeUISystem::GetEditorCanvasTransform({ 400.0f, 200.0f });
		const glm::vec3 canvasMinimum = glm::vec3(canvasToWorld
			* glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
		const glm::vec3 canvasMaximum = glm::vec3(canvasToWorld
			* glm::vec4(400.0f, 200.0f, 0.0f, 1.0f));
		editorCamera.FrameBounds(canvasMinimum, canvasMaximum);
		const std::vector<uint8_t> editorBaseline = CaptureEditorUI(
			editorPlaneScene, EditorCaptureSize, EditorCaptureSize, editorCamera);

		struct ColorExtent
		{
			uint32_t MinimumX = 0;
			uint32_t MinimumY = 0;
			uint32_t MaximumX = 0;
			uint32_t MaximumY = 0;
			uint32_t Count = 0;
			double SumX = 0.0;
			double SumY = 0.0;
			float Width() const { return Count ? static_cast<float>(MaximumX - MinimumX + 1) : 0.0f; }
			float Height() const { return Count ? static_cast<float>(MaximumY - MinimumY + 1) : 0.0f; }
			glm::vec2 Center() const
			{
				return Count ? glm::vec2(static_cast<float>(SumX / Count),
					static_cast<float>(SumY / Count)) : glm::vec2(0.0f);
			}
		};
		auto findColor = [](const std::vector<uint8_t>& pixels, uint32_t width,
			uint32_t height, bool yellow)
		{
			ColorExtent extent;
			extent.MinimumX = width;
			extent.MinimumY = height;
			for (uint32_t y = 0; y < height; ++y)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const size_t offset = (static_cast<size_t>(y) * width + x) * 4u;
					const bool matches = yellow
						? pixels[offset] > 220 && pixels[offset + 1] > 220
							&& pixels[offset + 2] < 40
						: pixels[offset] > 220 && pixels[offset + 1] < 40
							&& pixels[offset + 2] > 220;
					if (!matches)
						continue;
					extent.MinimumX = std::min(extent.MinimumX, x);
					extent.MinimumY = std::min(extent.MinimumY, y);
					extent.MaximumX = std::max(extent.MaximumX, x);
					extent.MaximumY = std::max(extent.MaximumY, y);
					extent.SumX += x;
					extent.SumY += y;
					++extent.Count;
				}
			}
			return extent;
		};

		const ColorExtent baselinePlane = findColor(editorBaseline,
			EditorCaptureSize, EditorCaptureSize, false);
		const ColorExtent baselineMarker = findColor(editorBaseline,
			EditorCaptureSize, EditorCaptureSize, true);
		RequireUI(baselinePlane.Count > 50000 && baselineMarker.Count > 500
			&& Near(baselinePlane.Width() / baselinePlane.Height(), 2.0f, 0.04f),
			"Editor Canvas did not preserve its 2:1 reference-resolution plane");

		const glm::vec3 panOffset(0.2f, 0.0f, 0.0f);
		editorCamera.FrameBounds(canvasMinimum + panOffset,
			canvasMaximum + panOffset);
		const std::vector<uint8_t> editorPanned = CaptureEditorUI(
			editorPlaneScene, EditorCaptureSize, EditorCaptureSize, editorCamera);
		const ColorExtent pannedPlane = findColor(editorPanned,
			EditorCaptureSize, EditorCaptureSize, false);
		const ColorExtent pannedMarker = findColor(editorPanned,
			EditorCaptureSize, EditorCaptureSize, true);
		RequireUI(std::abs(pannedPlane.Width() - baselinePlane.Width()) <= 3.0f
			&& std::abs(pannedPlane.Height() - baselinePlane.Height()) <= 3.0f
			&& baselineMarker.Center().x - pannedMarker.Center().x > 15.0f
			&& std::abs(baselineMarker.Center().y - pannedMarker.Center().y) <= 2.0f,
			"Editor Canvas did not move with the Scene camera");

		editorCamera.FrameBounds(canvasMinimum, canvasMaximum);
		TomCat::MouseScrolledEvent zoomOut(0.0f, -4.0f);
		editorCamera.OnEvent(zoomOut);
		const std::vector<uint8_t> editorZoomed = CaptureEditorUI(
			editorPlaneScene, EditorCaptureSize, EditorCaptureSize, editorCamera);
		const ColorExtent zoomedPlane = findColor(editorZoomed,
			EditorCaptureSize, EditorCaptureSize, false);
		const ColorExtent zoomedMarker = findColor(editorZoomed,
			EditorCaptureSize, EditorCaptureSize, true);
		RequireUI(zoomedPlane.Width() < baselinePlane.Width() * 0.92f
			&& zoomedPlane.Height() < baselinePlane.Height() * 0.92f
			&& Near(zoomedPlane.Width() / zoomedPlane.Height(), 2.0f, 0.04f)
			&& glm::length(zoomedMarker.Center() - baselineMarker.Center()) <= 2.0f,
			"Editor Canvas did not zoom around the Scene camera focal point");

		const std::vector<uint8_t> runtimeAfter = CaptureEditModeGamePreview(
			editorPlaneScene, RuntimeWidth, RuntimeHeight);
		const ColorExtent runtimePlane = findColor(runtimeAfter,
			RuntimeWidth, RuntimeHeight, false);
		RequireUI(runtimeAfter == runtimeBefore && runtimePlane.Width() >= 318.0f
			&& runtimePlane.Height() >= 238.0f
			&& Near(runtimePlane.Width() / runtimePlane.Height(), 4.0f / 3.0f,
				0.03f),
			"Canvas without a Camera was missing or changed in edit-mode Game preview");

		TomCat::Scene clippedRenderScene;
		TomCat::Entity clippedCanvas = clippedRenderScene.CreateEntityWithUUID(
			TomCat::UUID(11001), "Clipped Render Canvas");
		clippedCanvas.AddComponent<TomCat::Canvas>().ScaleMode =
			TomCat::CanvasScaleMode::ConstantPixelSize;
		TomCat::Entity clipParent = clippedRenderScene.CreateEntityWithUUID(
			TomCat::UUID(11002), "Clipped Render Parent");
		auto& parentRect = clipParent.AddComponent<TomCat::RectTransform>();
		parentRect.AnchorMin = parentRect.AnchorMax = { 0.0f, 0.0f };
		parentRect.Pivot = { 0.0f, 0.0f };
		parentRect.AnchoredPosition = { 50.0f, 50.0f };
		parentRect.SizeDelta = { 100.0f, 100.0f };
		parentRect.ClipChildren = true;
		RequireUI(clippedRenderScene.SetParent(clipParent, clippedCanvas),
			"could not parent render clipping mask");
		TomCat::Entity clippedImage = clippedRenderScene.CreateEntityWithUUID(
			TomCat::UUID(11003), "Rotated Clipped Image");
		auto& clippedRect = clippedImage.AddComponent<TomCat::RectTransform>();
		clippedRect.AnchorMin = clippedRect.AnchorMax = { 0.0f, 0.0f };
		clippedRect.Pivot = { 0.5f, 0.5f };
		clippedRect.AnchoredPosition = { 100.0f, 50.0f };
		clippedRect.SizeDelta = { 100.0f, 50.0f };
		clippedImage.AddComponent<TomCat::UIImage>().Color =
			{ 1.0f, 0.0f, 0.0f, 1.0f };
		RequireUI(clippedRenderScene.SetParent(clippedImage, clipParent),
			"could not parent rotated render clipping probe");
		clippedImage.GetComponent<TomCat::Transform>()._LocalRotation.z =
			glm::radians(90.0f);
		constexpr uint32_t ClipCaptureSize = 200;
		const std::vector<uint8_t> clippedPixels = CaptureRuntimeUI(
			clippedRenderScene, ClipCaptureSize, ClipCaptureSize, 96.0f);
		auto pixel = [&clippedPixels](uint32_t x, uint32_t y)
		{
			const size_t offset = (static_cast<size_t>(y) * ClipCaptureSize + x) * 4u;
			return std::array<uint8_t, 4>{ clippedPixels[offset],
				clippedPixels[offset + 1], clippedPixels[offset + 2],
				clippedPixels[offset + 3] };
		};
		const std::array<uint8_t, 4> outsideClip = pixel(160, 75);
		const std::array<uint8_t, 4> insideClip = pixel(140, 125);
		RequireUI(outsideClip[0] == 8 && outsideClip[1] == 12
			&& outsideClip[2] == 18 && insideClip[0] > 240
			&& insideClip[1] < 8 && insideClip[2] < 8,
			"rotated UIImage rendering did not respect its ancestor clip space");

		const std::string screenshotText =
			button.GetComponent<TomCat::UIText>().Text + " "
			+ second.GetComponent<TomCat::UIText>().Text;
		RequireUI(!fonts.Load(fontHandle, "Runtime UI", fallbackFontHandle,
			emojiFontHandle),
			"screenshot font unexpectedly bypassed asynchronous preparation");
		(void)WaitForFontPreparation();
		RequireUI(fonts.PumpPublishes(1,
			32ULL * 1024ULL * 1024ULL) == 1,
			"prepared screenshot font was not published on the GL thread");
		const TomCat::Ref<TomCat::RuntimeFont> originalFont = fonts.Load(
			fontHandle, "Runtime UI", fallbackFontHandle, emojiFontHandle);
		RequireUI(originalFont && originalFont->GetTexture()
			&& !originalFont->GetAtlas().Glyphs.contains(0x1f600u),
			"published base screenshot font was not visible to render calls");
		const TomCat::Ref<TomCat::RuntimeFont> growingFont = fonts.Load(
			fontHandle, screenshotText, fallbackFontHandle, emojiFontHandle);
		RequireUI(growingFont == originalFont && growingFont->GetTexture(),
			"glyph growth discarded the previously published atlas");
		(void)WaitForFontPreparation();
		RequireUI(fonts.Load(fontHandle, screenshotText, fallbackFontHandle,
			emojiFontHandle) == originalFont,
			"prepared glyph growth became visible before main-thread publication");
		RequireUI(fonts.PumpPublishes(1,
			32ULL * 1024ULL * 1024ULL) == 1,
			"prepared glyph growth was not published on the GL thread");
		const TomCat::Ref<TomCat::RuntimeFont> grownFont = fonts.Load(
			fontHandle, screenshotText, fallbackFontHandle, emojiFontHandle);
		RequireUI(grownFont && grownFont != originalFont
			&& grownFont->GetAtlas().Glyphs.contains(0x1f600u)
			&& originalFont->GetTexture()
			&& !originalFont->GetAtlas().Glyphs.contains(0x1f600u),
			"glyph growth did not atomically replace and preserve the old atlas");

		TomCat::Scene worldTextScene;
		TomCat::Entity worldTextParent = worldTextScene.CreateEntity("World Text Parent");
		TomCat::Entity worldText = worldTextScene.CreateEntity("World Text");
		RequireUI(worldTextScene.SetParent(worldText, worldTextParent),
			"could not parent the World Text transform probe");
		auto& parentTransform = worldTextParent.GetComponent<TomCat::Transform>();
		parentTransform._Translation = { -1.0f, 0.0f, 0.0f };
		parentTransform._LocalTranslation = parentTransform._Translation;
		auto& worldTextTransform = worldText.GetComponent<TomCat::Transform>();
		worldTextTransform._Translation = { 3.0f, 0.0f, 0.0f };
		worldTextTransform._LocalTranslation = { 0.0f, 0.0f, 0.0f };
		auto& worldTextRenderer = worldText.AddComponent<TomCat::TextRenderer>();
		worldTextRenderer.Font = fontHandle;
		worldTextRenderer.FallbackFont = fallbackFontHandle;
		worldTextRenderer.EmojiFont = emojiFontHandle;
		worldTextRenderer.Text = "UI";
		worldTextRenderer.FontSize = 1.0f;
		const TomCat::Camera worldCamera(glm::ortho(-4.0f, 4.0f,
			-4.0f, 4.0f, -1.0f, 1.0f));
		constexpr uint32_t WorldCaptureSize = 128;
		const PixelBounds initialWorldBounds = FindContentBounds(
			CaptureWorldText(worldTextScene, WorldCaptureSize, WorldCaptureSize,
				worldCamera, glm::mat4(1.0f)),
			WorldCaptureSize, WorldCaptureSize);
		parentTransform._Translation.x = 1.0f;
		parentTransform._LocalTranslation.x = 1.0f;
		const PixelBounds movedParentBounds = FindContentBounds(
			CaptureWorldText(worldTextScene, WorldCaptureSize, WorldCaptureSize,
				worldCamera, glm::mat4(1.0f)),
			WorldCaptureSize, WorldCaptureSize);
		const glm::mat4 movedCamera = glm::translate(glm::mat4(1.0f),
			glm::vec3(1.0f, 0.0f, 0.0f));
		const PixelBounds movedCameraBounds = FindContentBounds(
			CaptureWorldText(worldTextScene, WorldCaptureSize, WorldCaptureSize,
				worldCamera, movedCamera),
			WorldCaptureSize, WorldCaptureSize);
		RequireUI(initialWorldBounds.Count > 0 && movedParentBounds.Count > 0
			&& movedCameraBounds.Count > 0
			&& Near(static_cast<float>(movedParentBounds.MinimumX)
				- static_cast<float>(initialWorldBounds.MinimumX), 32.0f, 2.0f)
			&& Near(static_cast<float>(movedCameraBounds.MinimumX)
				- static_cast<float>(movedParentBounds.MinimumX), -16.0f, 2.0f),
			"World Text did not follow its parent transform and camera projection");
		const PixelBounds screenOnlyBounds = FindContentBounds(
			CaptureRuntimeUI(worldTextScene, WorldCaptureSize, WorldCaptureSize, 96.0f),
			WorldCaptureSize, WorldCaptureSize);
		RequireUI(screenOnlyBounds.Count == 0,
			"World Text leaked into the Canvas screen-space render pass");

		for (const ScreenshotCase& screenshot : screenshotCases)
		{
			const std::vector<uint8_t> pixels = CaptureRuntimeUI(*loaded,
				screenshot.Width, screenshot.Height, screenshot.DPI);
			const uint64_t actual = ScreenshotGoldenHash(pixels,
				screenshot.Width, screenshot.Height);
			if (actual != screenshot.Golden)
			{
				throw std::runtime_error("Runtime UI RGBA golden mismatch for "
					+ std::to_string(screenshot.Width) + "x"
					+ std::to_string(screenshot.Height) + " @ "
					+ std::to_string(screenshot.DPI) + " DPI: expected "
					+ std::to_string(screenshot.Golden) + ", got "
					+ std::to_string(actual));
			}
		}

		// Use the actual font advances and RGBA output to verify selection geometry,
		// including UTF-8 byte indices mapped to password glyphs. The existing
		// published font already contains ASCII, these CJK characters and emoji.
		TomCat::Scene selectionScene;
		auto selectionCanvas = selectionScene.CreateEntity("Selection Canvas");
		selectionCanvas.AddComponent<TomCat::Canvas>().ScaleMode = TomCat::CanvasScaleMode::ConstantPixelSize;
		selectionCanvas.AddComponent<TomCat::UITheme>().AccentColor = { 0.0f, 0.0f, 1.0f, 1.0f };
		auto selectionParent = selectionScene.CreateEntity("Selection Mask");
		auto& selectionMask = selectionParent.AddComponent<TomCat::RectTransform>();
		selectionMask.AnchorMin = selectionMask.AnchorMax = selectionMask.Pivot = { 0.0f, 0.0f };
		selectionMask.AnchoredPosition = { 20.0f, 20.0f };
		selectionMask.SizeDelta = { 100.0f, 50.0f };
		selectionMask.ClipChildren = true;
		RequireUI(selectionScene.SetParent(selectionParent, selectionCanvas), "could not parent selection mask");
		auto selectionEntity = selectionScene.CreateEntity("Selected Input");
		auto& selectionRect = selectionEntity.AddComponent<TomCat::RectTransform>();
		selectionRect.AnchorMin = selectionRect.AnchorMax = selectionRect.Pivot = { 0.0f, 0.0f };
		selectionRect.AnchoredPosition = { 10.0f, 0.0f };
		selectionRect.SizeDelta = { 140.0f, 50.0f };
		RequireUI(selectionScene.SetParent(selectionEntity, selectionParent), "could not parent selected input");
		auto& selectionText = selectionEntity.AddComponent<TomCat::UIText>();
		selectionText.Font = fontHandle;
		selectionText.FallbackFont = fallbackFontHandle;
		selectionText.EmojiFont = emojiFontHandle;
		selectionText.FontSize = 24.0f;
		auto& selectedField = selectionEntity.AddComponent<TomCat::UIInputField>();
		selectedField.Text = "Wi\xE6\xB8\xB8\xE6\x88\x8F\xF0\x9F\x98\x80iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii";
		selectedField.RuntimeFocused = true;
		selectedField.RuntimeSelectionAnchor = 1;
		selectedField.RuntimeCaret = 8; // i + two three-byte CJK characters selected.
		const auto& selectionAtlas = grownFont->GetAtlas();
		auto glyphAdvance = [&selectionAtlas](uint32_t codepoint)
		{
			const auto* glyph = selectionAtlas.Find(codepoint);
			RequireUI(glyph != nullptr, "selection fixture glyph is missing");
			return glyph->Advance * 24.0f / selectionAtlas.PixelHeight;
		};
		auto selectionBounds = [&selectionScene](float dpi)
		{
			const auto pixels = CaptureRuntimeUI(selectionScene, 400, 200, dpi);
			ColorExtent extent;
			extent.MinimumX = 400; extent.MinimumY = 200;
			for (uint32_t y = 0; y < 200; ++y)
				for (uint32_t x = 0; x < 400; ++x)
				{
					const size_t offset = (static_cast<size_t>(y) * 400 + x) * 4;
					if (pixels[offset] >= 50 || pixels[offset + 1] >= 50 || pixels[offset + 2] <= 80) continue;
					extent.MinimumX = std::min(extent.MinimumX, x); extent.MaximumX = std::max(extent.MaximumX, x);
					extent.MinimumY = std::min(extent.MinimumY, y); extent.MaximumY = std::max(extent.MaximumY, y);
					++extent.Count;
				}
			return extent;
		};
		for (float dpi : { 96.0f, 192.0f })
		{
			const float scale = dpi / 96.0f;
			selectedField.Password = false;
			const auto normalSelection = selectionBounds(dpi);
			float selectedAdvance=0,anchorAdvance=0;
            for(const auto& glyph:TomCat::TextShaper::Shape(selectionAtlas,selectedField.Text)) {
                if(glyph.Begin<1) anchorAdvance+=glyph.Advance*24.f/selectionAtlas.PixelHeight;
                else if(glyph.Begin<8) selectedAdvance+=glyph.Advance*24.f/selectionAtlas.PixelHeight;
            }
			RequireUI(normalSelection.Count > 0 && Near(static_cast<float>(normalSelection.MinimumX), (30.0f + anchorAdvance) * scale, 1.0f)
				&& Near(normalSelection.Width(), selectedAdvance * scale, 1.0f)
				&& Near(normalSelection.Height(), selectionAtlas.LineHeight * 24.0f / selectionAtlas.PixelHeight * scale, 1.0f),
				"normal input selection did not follow font advances and DPI");
			selectedField.Password = true;
			const auto passwordSelection = selectionBounds(dpi);
			RequireUI(passwordSelection.Count > 0 && Near(static_cast<float>(passwordSelection.MinimumX), (30.0f + glyphAdvance('*')) * scale, 1.0f)
				&& Near(passwordSelection.Width(), glyphAdvance('*') * 3.0f * scale, 1.0f),
				"password selection used UTF-8 byte lengths instead of masked glyph metrics");
		}
		selectedField.Password = false;
		selectedField.RuntimeSelectionAnchor = 0;
		selectedField.RuntimeCaret = static_cast<uint32_t>(selectedField.Text.size());
		for (float dpi : { 96.0f, 192.0f })
		{
			const float scale = dpi / 96.0f;
			const auto clippedSelection = selectionBounds(dpi);
			RequireUI(clippedSelection.Count > 0 && Near(static_cast<float>(clippedSelection.MinimumX), 30.0f * scale, 1.0f)
				&& Near(clippedSelection.Width(), 90.0f * scale, 1.0f),
				"scrolled selection escaped its field or ancestor clip");
		}
		selectionMask.SizeDelta.x = 300.0f;
		const auto fieldClippedSelection = selectionBounds(96.0f);
		RequireUI(fieldClippedSelection.Count > 0 && Near(static_cast<float>(fieldClippedSelection.MinimumX), 30.0f, 1.0f)
			&& Near(fieldClippedSelection.Width(), 132.0f, 1.0f),
			"input selection did not scroll with the visible caret or clip at the field boundary");
	}

}

#include "FontSourceReuseRegression.h"

namespace TomCat::Tests {

	void TestUpdateLayoutBuildCount()
	{
		// Input, focused IME and drawing acquire the same immutable geometry.
		UIFixture fixture = BuildUIFixture();
		auto& registry = fixture.Scene->GetRegistry();
		const uint64_t before = TomCat::RuntimeUISystem::GetLayoutBuildCount();
		TomCat::RuntimeUISystem::Update(*fixture.Scene, registry, 1280, 720, 96.0f);
		RequireUI(TomCat::RuntimeUISystem::GetLayoutBuildCount() - before == 1,
			"Runtime UI built an IME layout without a focused input field");
		auto& field = fixture.Second.AddComponent<TomCat::UIInputField>();
		field.RuntimeFocused = true;
		const uint64_t focusedBefore = TomCat::RuntimeUISystem::GetLayoutBuildCount();
		TomCat::RuntimeUISystem::Update(*fixture.Scene, registry, 1280, 720, 96.0f);
		RequireUI(TomCat::RuntimeUISystem::GetLayoutBuildCount() == focusedBefore,
			"Focused IME rebuilt unchanged geometry");
		TomCat::Input::SetRuntimeIMEEnabled(false);
	}

	void TestLayoutCacheInvalidation()
	{
		using namespace TomCat;
		auto fixture = BuildUIFixture();
		auto& scene = *fixture.Scene;
		auto acquire = [&] { return RuntimeUISystem::AcquireLayout(scene, scene.GetRegistry(), 1280, 720); };
		auto first = acquire();
		RequireUI(acquire() == first, "unchanged layout did not reuse its snapshot");
		fixture.First.GetComponent<RectTransform>().AnchoredPosition.x += 17;
		auto moved = acquire();
		RequireUI(moved != first, "direct RectTransform write used stale layout");
		RequireUI(acquire() == moved, "layout output writes invalidated their own snapshot");
		fixture.Panel.GetComponent<Transform>()._LocalRotation.z += 0.2f;
		auto rotated = acquire();
		RequireUI(rotated != moved, "ancestor rotation used stale layout");
		RequireUI(scene.SetParent(fixture.First, fixture.Canvas), "cache fixture reparent failed");
		auto reparented = acquire();
		RequireUI(reparented != rotated, "reparent used stale layout");
		fixture.Canvas.GetComponent<Canvas>().ScaleFactor = 1.5f;
		auto scaled = acquire();
		RequireUI(scaled != reparented, "canvas scale used stale layout");
		auto& scroll = fixture.Panel.AddComponent<UIScrollView>();
		scroll.Virtualized = true; scroll.VirtualItemCount = 100; scroll.Offset.y = 100000;
		auto virtualized = acquire();
		RequireUI(acquire() == virtualized, "normalized virtual list failed to stabilize");
		scroll.Offset.y = 0;
		RequireUI(acquire() != virtualized, "scroll used stale layout");
		auto viewport = RuntimeUISystem::AcquireLayout(scene, scene.GetRegistry(), 640, 360, 144);
		RequireUI(viewport->ViewportWidth == 640 && viewport->DPI == 144, "viewport/DPI was omitted from layout inputs");
		RequireUI(first->ViewportWidth == 1280, "replacement mutated an in-flight snapshot");
		auto restored = acquire();
		RequireUI(restored->ViewportWidth == 1280 && acquire() == restored, "viewport switch failed to stabilize");
		const UUID deleted = fixture.Second.GetUUID();
		scene.DestroyEntity(fixture.Second);
		RequireUI(acquire()->Rectangles.count(deleted) == 0, "deleted entity retained cached geometry");
	}

	void TestUIDeepeningFeatures()
	{
		using namespace TomCat;

		// 1. 9-slice geometry & proportional compression when rect < border sum.
		{
			const UIRect big{ 0.0f, 0.0f, 200.0f, 100.0f };
			const auto slices = RuntimeUISystem::BuildSlicedImageGeometry(
				big, 64.0f, 64.0f, { 0.0f, 0.0f }, { 1.0f, 1.0f }, { 16.0f, 16.0f, 16.0f, 16.0f }, true);
			RequireUI(slices.size() == 9, "9-slice did not produce 9 patches");
			RequireUI(std::abs(slices[0].Rect.Width - 16.0f) < 0.01f && std::abs(slices[0].Rect.Height - 16.0f) < 0.01f,
				"9-slice corner distorted on normal rect");
			RequireUI(std::abs(slices[4].Rect.Width - 168.0f) < 0.01f && std::abs(slices[4].Rect.Height - 68.0f) < 0.01f,
				"9-slice center stretch incorrect");

			// Compressed small button (width 16 < left+right 32 -> uniform scale 0.5).
			const UIRect tiny{ 0.0f, 0.0f, 16.0f, 16.0f };
			const auto tinySlices = RuntimeUISystem::BuildSlicedImageGeometry(
				tiny, 64.0f, 64.0f, { 0.0f, 0.0f }, { 1.0f, 1.0f }, { 16.0f, 16.0f, 16.0f, 16.0f }, true);
			RequireUI(tinySlices.size() == 4, "Compressed 9-slice should collapse center and keep 4 corners");
			RequireUI(std::abs(tinySlices[0].Rect.Width - 8.0f) < 0.01f, "Compressed 9-slice border did not scale proportionally");
		}

		// 2. Non-rectangular Circle & RoundedRect Mask hit testing.
		{
			RuntimeUIClipRegion circleMask{ { 0.0f, 0.0f, 100.0f, 100.0f }, glm::mat4(1.0f), UIMaskShape::Circle, 0.0f };
			RequireUI(circleMask.ContainsLocalPoint({ 50.0f, 50.0f }), "Circle mask rejected center");
			RequireUI(!circleMask.ContainsLocalPoint({ 2.0f, 2.0f }), "Circle mask accepted outside corner");

			RuntimeUIClipRegion roundedMask{ { 0.0f, 0.0f, 100.0f, 100.0f }, glm::mat4(1.0f), UIMaskShape::RoundedRect, 20.0f };
			RequireUI(roundedMask.ContainsLocalPoint({ 50.0f, 50.0f }), "RoundedRect mask rejected center");
			RequireUI(!roundedMask.ContainsLocalPoint({ 1.0f, 1.0f }), "RoundedRect mask accepted clipped corner");
		}

		// 3. RichText bold, size, inline icon, link tags + unknown literal preservation.
		{
			const glm::vec4 base(1.0f);
			const auto markup = ParseRichTextColorTags(
				"Hi <b><size=1.5><link=docs>Link</link></size></b><icon=coin/><unknown>", base);
			RequireUI(markup.Visible == "Hi Link<unknown>", "RichText visible text mismatch");
			RequireUI(markup.InlineIcons.size() == 1 && markup.InlineIcons[0].Name == "coin",
				"RichText inline icon missing");
			const auto linkStyle = RichTextStyleAt(markup, 3, base);
			RequireUI(linkStyle.Bold && std::abs(linkStyle.SizeScale - 1.5f) < 0.01f && linkStyle.LinkId == "docs",
				"RichText nested bold/size/link span failed");
			RequireUI(markup.VisibleToSourceOffset.size() == markup.Visible.size(),
				"RichText source-offset mapping size mismatch");
		}

		// 4. Flexible auto-layout sizing (Min / Preferred / Flexible).
		{
			Scene scene;
			Entity canvas = scene.CreateEntity("Canvas");
			auto& c = canvas.AddComponent<Canvas>();
			c.ScaleMode = CanvasScaleMode::ConstantPixelSize;
			Entity row = scene.CreateEntity("Row");
			scene.SetParent(row, canvas);
			auto& rowRt = row.AddComponent<RectTransform>();
			rowRt.AnchorMin = { 0.0f, 0.0f }; rowRt.AnchorMax = { 0.0f, 0.0f };
			rowRt.Pivot = { 0.0f, 0.0f }; rowRt.SizeDelta = { 300.0f, 40.0f };
			auto& lg = row.AddComponent<UILayoutGroup>();
			lg.Direction = UILayoutDirection::Horizontal;
			lg.Spacing = 0.0f;

			Entity a = scene.CreateEntity("A");
			scene.SetParent(a, row);
			auto& aRt = a.AddComponent<RectTransform>();
			aRt.MinSize = { 40.0f, 20.0f }; aRt.PreferredSize = { 50.0f, 20.0f }; aRt.FlexibleSize = { 1.0f, 0.0f };

			Entity b = scene.CreateEntity("B");
			scene.SetParent(b, row);
			auto& bRt = b.AddComponent<RectTransform>();
			bRt.MinSize = { 40.0f, 20.0f }; bRt.PreferredSize = { 50.0f, 20.0f }; bRt.FlexibleSize = { 3.0f, 0.0f };

			const auto snap = RuntimeUISystem::BuildLayout(scene, 800, 600);
			// Surplus = 300 - 100 = 200; A gets 50 + 50 = 100, B gets 50 + 150 = 200.
			RequireUI(std::abs(snap.Rectangles.at(a.GetUUID()).Width - 100.0f) < 0.5f,
				"Flexible layout item A width incorrect");
			RequireUI(std::abs(snap.Rectangles.at(b.GetUUID()).Width - 200.0f) < 0.5f,
				"Flexible layout item B width incorrect");
		}

		// 5. Spatial focus navigation, modal focus stack, and slider non-conflict.
		{
			Scene scene;
			Entity ev = scene.CreateEntity("EventSystem");
			ev.AddComponent<UIEventSystem>();
			Entity canvas = scene.CreateEntity("Canvas");
			canvas.AddComponent<Canvas>().ScaleMode = CanvasScaleMode::ConstantPixelSize;

			Entity btnTop = scene.CreateEntity("BtnTop");
			scene.SetParent(btnTop, canvas);
			auto& topRt = btnTop.AddComponent<RectTransform>();
			topRt.AnchorMin = topRt.AnchorMax = { 0.0f, 0.0f };
			topRt.AnchoredPosition = { 100.0f, 300.0f }; topRt.SizeDelta = { 100.0f, 40.0f };
			btnTop.AddComponent<UIButton>();

			Entity sliderEnt = scene.CreateEntity("SliderMid");
			scene.SetParent(sliderEnt, canvas);
			auto& midRt = sliderEnt.AddComponent<RectTransform>();
			midRt.AnchorMin = midRt.AnchorMax = { 0.0f, 0.0f };
			midRt.AnchoredPosition = { 100.0f, 200.0f }; midRt.SizeDelta = { 100.0f, 40.0f };
			auto& slider = sliderEnt.AddComponent<UISlider>();
			slider.Value = 0.5f; slider.Step = 0.1f; slider.Vertical = false;

			Entity btnBot = scene.CreateEntity("BtnBot");
			scene.SetParent(btnBot, canvas);
			auto& botRt = btnBot.AddComponent<RectTransform>();
			botRt.AnchorMin = botRt.AnchorMax = { 0.0f, 0.0f };
			botRt.AnchoredPosition = { 100.0f, 100.0f }; botRt.SizeDelta = { 100.0f, 40.0f };
			btnBot.AddComponent<UIButton>();

			RuntimeUISystem::FocusButton(scene, btnTop);
			RuntimeUIInputFrame inDown{}; inDown.NavDown = true;
			RuntimeUISystem::UpdateWithInput(scene, 800, 600, 96.0f, inDown);
			RequireUI(sliderEnt.GetComponent<UISlider>().RuntimeFocused, "NavDown did not move focus to slider");

			// Horizontal slider: NavRight adjusts value without stealing focus; NavDown navigates to BtnBot.
			RuntimeUIInputFrame inRight{}; inRight.NavRight = true;
			RuntimeUISystem::UpdateWithInput(scene, 800, 600, 96.0f, inRight);
			RequireUI(sliderEnt.GetComponent<UISlider>().Value > 0.55f && sliderEnt.GetComponent<UISlider>().RuntimeFocused,
				"Horizontal slider NavRight did not adjust value");

			RuntimeUISystem::UpdateWithInput(scene, 800, 600, 96.0f, inDown);
			RequireUI(btnBot.GetComponent<UIButton>().RuntimeFocused,
				"NavDown did not leave horizontal slider to BtnBot");

			// Modal focus stack save & restore.
			RuntimeUISystem::PushModalFocusScope(scene, btnTop.GetUUID());
			RequireUI(btnTop.GetComponent<UIButton>().RuntimeFocused, "Modal push did not focus modal button");
			RuntimeUISystem::PopModalFocusScope(scene);
			RequireUI(btnBot.GetComponent<UIButton>().RuntimeFocused, "Modal pop did not restore previous focus");
		}

		// 6. World-Space Canvas raycast and depth occlusion.
		{
			Scene scene;
			Entity worldCanvas = scene.CreateEntity("WorldCanvas");
			auto& tr = worldCanvas.GetComponent<Transform>();
			tr._Translation = tr._LocalTranslation = { 0.0f, 1.0f, -5.0f };
			auto& c = worldCanvas.AddComponent<Canvas>();
			c.RenderMode = CanvasRenderMode::WorldSpace;
			c.ReferenceResolution = { 200.0f, 100.0f };
			c.WorldPixelsPerUnit = 100.0f; // 2m x 1m world plane
			c.DepthTest = true;

			Entity btn = scene.CreateEntity("DoorBtn");
			scene.SetParent(btn, worldCanvas);
			auto& rt = btn.AddComponent<RectTransform>();
			rt.AnchorMin = { 0.0f, 0.0f }; rt.AnchorMax = { 1.0f, 1.0f }; rt.SizeDelta = { 0.0f, 0.0f };
			btn.AddComponent<UIImage>().RaycastTarget = true;

			// Unoccluded ray from origin towards -Z hits center of WorldCanvas at distance 5m.
			const auto hit = RuntimeUISystem::RaycastWorldCanvas(scene, worldCanvas,
				{ 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, 10.0f);
			RequireUI(hit.Hit && hit.HitElement == btn.GetUUID() && std::abs(hit.Distance - 5.0f) < 0.05f,
				"WorldSpace Canvas raycast missed button");

			// Wall at 3m occludes DepthTest=true WorldCanvas.
			const auto occluded = RuntimeUISystem::RaycastWorldCanvas(scene, worldCanvas,
				{ 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, 3.0f);
			RequireUI(!occluded.Hit, "WorldSpace Canvas should be occluded by wall at 3m when DepthTest=true");

			// Explicit DepthTest=false allows pass-through.
			c.DepthTest = false;
			const auto through = RuntimeUISystem::RaycastWorldCanvas(scene, worldCanvas,
				{ 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, 3.0f);
			RequireUI(through.Hit, "WorldSpace Canvas with DepthTest=false should pass through");
		}
	}

	void RunRuntimeUIRegression()
	{
		const std::filesystem::path executableDirectory = GetExecutableDirectory();
		const ScopedRuntimePackageRoot packageRoot(executableDirectory);
		const std::filesystem::path expectedFont = executableDirectory /
			"Packages/fonts/opensans/OpenSans-Regular.ttf";
		std::error_code error;
		RequireUI(std::filesystem::is_regular_file(expectedFont, error) && !error,
			"built-in default font was not copied beside PhysicsRegression");
		RequireUI(TomCat::GetBuiltInFontAssetPath(
			TomCat::GetDefaultRuntimeFontHandle()) == expectedFont,
			"built-in default font did not resolve from the executable package root");
		if (std::getenv("TOMCAT_SOAK_SECONDS")) { RunProductionSoak(); return; }
		TestUTF8AndDeterministicFontAtlas();
		TestLayoutClippingAspectAndInput();
		TestRectTransformTransformAndHitTesting();
		TestEditorCanvasLayout();
		TestEditorCameraFrameBounds();
		TestEditorCameraScrollZoom();
		TestEditorCameraAxisViews();
		TestEditorCamera2DProjection();
		TestSceneCameraFrustumCorners();
		TestFixedInputCaptureSnapshot();
		TestUpdateLayoutBuildCount();
		TestLayoutCacheInvalidation();
		TestFragmentLighting();
        TestLargeSceneDecodeBudget();
        TestUnicodeProduction();
        TestComplexShaping();
        TestRichTextColorTags();
        TestRichTextAndFlipRendering();
        TestProductUIControls();
		TestSceneAndPrefabRoundTrip();
		TestPersistentButtonCallbacks();
		TestCoinRunnerHUD();
		TestCookedRuntimeUIRoundTrip();
		TestPublishedFontSourceReuse();
		TestUIDeepeningFeatures();
	}

}
