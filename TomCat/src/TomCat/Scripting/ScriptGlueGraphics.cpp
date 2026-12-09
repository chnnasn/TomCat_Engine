#include "tcpch.h"

#include "ScriptGlueInternal.h"

#include "TomCat/Core/Application.h"
#include "TomCat/RHI/RenderDevice.h"
#include "TomCat/Renderer/RendererAPI.h"

#include <exception>

namespace TomCat::Scripting::detail {

	namespace {

		// The renderer backend, independent of the device. Returns null when
		// the host selected no backend at all.
		const char* GraphicsBackendName()
		{
			switch (RendererAPI::GetAPI())
			{
			case RendererAPI::API::OpenGL:
#if defined(TC_PLATFORM_WEB)
				return "WebGL2";
#else
				return "OpenGL";
#endif
			case RendererAPI::API::Vulkan:
				return "Vulkan";
			default:
				return nullptr;
			}
		}

		// A headless host has no window and therefore no graphics context.
		// RenderDevice::Get() throws when the selected backend is missing from
		// this build and the Vulkan device throws when it was never started.
		bool TryReadDeviceCapabilities(RHI::DeviceCapabilities& capabilities)
		{
			Application* application = Application::TryGet();
			if (!application || !application->HasWindow())
				return false;
			try
			{
				capabilities = RHI::RenderDevice::Get().Capabilities();
				return true;
			}
			catch (const std::exception&)
			{
				return false;
			}
		}

		int32_t GraphicsGetBackendNameCallback(uint8_t* buffer, uint32_t capacity,
			uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				const char* backend = GraphicsBackendName();
				if (!backend) return Code(ScriptStatus::Unavailable);
				return WriteUtf8(backend, buffer, capacity, required);
			});
		}

		int32_t GraphicsGetDeviceNameCallback(uint8_t* buffer, uint32_t capacity,
			uint32_t* required) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				RHI::DeviceCapabilities capabilities;
				if (!TryReadDeviceCapabilities(capabilities))
					return Code(ScriptStatus::Unavailable);
				return WriteUtf8(capabilities.Name, buffer, capacity, required);
			});
		}

		int32_t GraphicsGetCapabilitiesCallback(
			NativeGraphicsCapabilitiesV1* value) noexcept
		{
			return Guard([&]()
			{
				if (!RequireMainThread()) return Code(ScriptStatus::WrongThread);
				if (!value) return Code(ScriptStatus::InvalidArgument);
				RHI::DeviceCapabilities capabilities;
				if (!TryReadDeviceCapabilities(capabilities))
					return Code(ScriptStatus::Unavailable);
				value->MaxTextureSlots = capabilities.MaxTextureSlots;
				value->MaxSampleCount = capabilities.MaxSampleCount;
				value->GpuTimestamps = capabilities.GpuTimestamps ? 1 : 0;
				value->FloatRenderTargets = capabilities.FloatRenderTargets ? 1 : 0;
				value->ComputeShaders = capabilities.ComputeShaders ? 1 : 0;
				value->AsyncPixelReadback = capabilities.AsyncPixelReadback ? 1 : 0;
				value->NativeCompressedTextureUpload =
					capabilities.NativeCompressedTextureUpload ? 1 : 0;
				value->IndependentTransferQueue =
					capabilities.IndependentTransferQueue ? 1 : 0;
				return Code(ScriptStatus::Success);
			});
		}

	}

	NativeGraphicsApiV1 BuildGraphicsApiV1()
	{
		NativeGraphicsApiV1 api;
		api.GetBackendName = &GraphicsGetBackendNameCallback;
		api.GetDeviceName = &GraphicsGetDeviceNameCallback;
		api.GetCapabilities = &GraphicsGetCapabilitiesCallback;
		return api;
	}

}
