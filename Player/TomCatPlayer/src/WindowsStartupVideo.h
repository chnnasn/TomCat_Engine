#pragma once
#define GLFW_INCLUDE_NONE
#include <GLFW/include/GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/include/GLFW/glfw3native.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <cmath>
#include <wrl.h>
#include <atomic>
#include <functional>
#include <filesystem>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace TomCat {
	enum class StartupResult { Completed, Closed, Failed, LoadFailed };

	class StartupPlaybackEvents final : public Microsoft::WRL::RuntimeClass<
		Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFMediaEngineNotify>
	{
	public:
		std::atomic<bool> Ready{false};
		std::atomic<bool> Playing{false};
		std::atomic<bool> Finished{false};
		std::atomic<HRESULT> Error{S_OK};
		HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR parameter, DWORD detail) override
		{
			switch (event)
			{
			case MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE: SetEvent(reinterpret_cast<HANDLE>(parameter)); break;
			case MF_MEDIA_ENGINE_EVENT_CANPLAY: Ready.store(true); break;
			case MF_MEDIA_ENGINE_EVENT_PLAYING: Playing.store(true); break;
			case MF_MEDIA_ENGINE_EVENT_ENDED: Finished.store(true); break;
			case MF_MEDIA_ENGINE_EVENT_ERROR: Error.store(FAILED(HRESULT(detail)) ? HRESULT(detail) : E_FAIL); break;
			}
			return S_OK;
		}
	};

	inline StartupResult PlayStartupVideo(GLFWwindow* window, const std::filesystem::path& path,
		const std::function<bool(bool)>& preload)
	{
		const HWND parent = glfwGetWin32Window(window);
		const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		if (FAILED(com) && com != RPC_E_CHANGED_MODE) return StartupResult::Failed;
		RECT area{};
		GetClientRect(parent, &area);
		WNDCLASSW cls{};
		cls.hInstance = GetModuleHandleW(nullptr);
		cls.lpfnWndProc = DefWindowProcW;
		cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
		cls.lpszClassName = L"TomCatStartupVideo";
		RegisterClassW(&cls);
		const HWND canvas = CreateWindowExW(0, cls.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
			0, 0, area.right, area.bottom, parent, nullptr, cls.hInstance, nullptr);
		// Media Foundation positions HWND playback at the host origin. Center the
		// host itself inside a black canvas, independent of the video renderer.
		const HWND videoHost = canvas ? CreateWindowExW(0, cls.lpszClassName, L"", WS_CHILD,
			0, 0, 1, 1, canvas, nullptr, cls.hInstance, nullptr) : nullptr;
		if (canvas) UpdateWindow(canvas);
		glfwShowWindow(window);
		auto events = Microsoft::WRL::Make<StartupPlaybackEvents>();
		using Microsoft::WRL::ComPtr;
		ComPtr<IMFMediaEngineClassFactory> factory;
		ComPtr<IMFAttributes> attributes;
		ComPtr<IMFMediaEngine> engine;
		ComPtr<IMFMediaEngineEx> player;
		ComPtr<IMFByteStream> stream;
		const HRESULT startup = MFStartup(MF_VERSION);
		HRESULT hr = !videoHost || !events ? E_FAIL : startup;
		if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr,
			CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if (SUCCEEDED(hr)) hr = MFCreateAttributes(&attributes, 2);
		if (SUCCEEDED(hr)) hr = attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, events.Get());
		if (SUCCEEDED(hr)) hr = attributes->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, reinterpret_cast<UINT_PTR>(videoHost));
		if (SUCCEEDED(hr)) hr = factory->CreateInstance(0, attributes.Get(), &engine);
		if (SUCCEEDED(hr)) hr = engine.As(&player);
		if (SUCCEEDED(hr)) hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
			MF_FILEFLAGS_NONE, path.c_str(), &stream);
		if (SUCCEEDED(hr))
		{
			BSTR name = SysAllocString(path.c_str());
			hr = name ? player->SetSourceFromByteStream(stream.Get(), name) : E_OUTOFMEMORY;
			SysFreeString(name);
		}
		auto result = StartupResult::Failed;
		auto lastProgress = GetTickCount64();
		double previous = -1.0;
		bool requestedPlay = false;
		RECT lastVideoRect{};
		while (SUCCEEDED(hr))
		{
			glfwWaitEventsTimeout(0.012);
			if (glfwWindowShouldClose(window)) { result = StartupResult::Closed; break; }
			hr = events->Error.load();
			if (FAILED(hr)) break;
			const bool ready = events->Ready.exchange(false);
			if (ready && !requestedPlay)
			{
				hr = player->Play();
				if (FAILED(hr)) break;
				requestedPlay = true;
			}
			if (events->Finished.load())
			{
				result = StartupResult::Completed;
				break;
			}
			if (events->Playing.load())
			{
				const double duration = player->GetDuration();
				const double position = player->GetCurrentTime();
				if (position != previous)
				{
					previous = position;
					lastProgress = GetTickCount64();
				}
				if (!preload(!std::isfinite(duration) || duration - position < 1.5))
				{ result = StartupResult::LoadFailed; break; }
			}
			RECT current{};
			GetClientRect(parent, &current);
			if (!EqualRect(&area, &current))
			{
				area = current;
				MoveWindow(canvas, 0, 0, area.right, area.bottom, TRUE);
			}
			DWORD width = 0, height = 0;
			if (area.right > 0 && area.bottom > 0 &&
				SUCCEEDED(player->GetVideoAspectRatio(&width, &height)) && width && height)
			{
				const double scale = std::min(double(area.right) / width, double(area.bottom) / height);
				const LONG w = std::max(1L, LONG(std::lround(width * scale)));
				const LONG h = std::max(1L, LONG(std::lround(height * scale)));
				const LONG x = (area.right - w) / 2, y = (area.bottom - h) / 2;
				const RECT bounds{x, y, x + w, y + h};
				if (!EqualRect(&lastVideoRect, &bounds))
				{
					SetWindowPos(videoHost, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
					const RECT destination{0, 0, w, h};
					const MFARGB black{0, 0, 0, 255};
					player->UpdateVideoStream(nullptr, &destination, &black);
					lastVideoRect = bounds;
				}
			}
			if (GetTickCount64() - lastProgress > 15000) { hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT); break; }
		}
		if (canvas) ShowWindow(canvas, SW_HIDE);
		if (engine) engine->Shutdown();
		player.Reset();
		engine.Reset();
		stream.Reset();
		attributes.Reset();
		factory.Reset();
		events.Reset();
		if (canvas) DestroyWindow(canvas);
		if (SUCCEEDED(startup)) MFShutdown();
		if (SUCCEEDED(com)) CoUninitialize();
		if (result == StartupResult::Failed)
			TC_Core_Error("Startup video playback failed (HRESULT {0})", static_cast<long>(hr));
		return result;
	}
}
