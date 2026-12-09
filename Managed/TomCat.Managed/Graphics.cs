using TomCat.Interop;

namespace TomCat;

/// <summary>GPU capabilities reported by the active render backend.</summary>
public readonly struct GraphicsCapabilities
{
	internal GraphicsCapabilities(NativeGraphicsCapabilitiesV1 value)
	{
		MaxTextureSlots = value.MaxTextureSlots;
		MaxSampleCount = value.MaxSampleCount;
		GpuTimestamps = value.GpuTimestamps != 0;
		FloatRenderTargets = value.FloatRenderTargets != 0;
		ComputeShaders = value.ComputeShaders != 0;
		AsyncPixelReadback = value.AsyncPixelReadback != 0;
		NativeCompressedTextureUpload = value.NativeCompressedTextureUpload != 0;
		IndependentTransferQueue = value.IndependentTransferQueue != 0;
	}

	/// <summary>Texture units the device can bind in one stage.</summary>
	public uint MaxTextureSlots { get; }
	/// <summary>Highest supported sample count. 1 means no MSAA support.</summary>
	public uint MaxSampleCount { get; }
	/// <summary>True when the backend can timestamp GPU work.</summary>
	public bool GpuTimestamps { get; }
	/// <summary>True when floating-point render targets are supported.</summary>
	public bool FloatRenderTargets { get; }
	/// <summary>True when the backend exposes a compute stage.</summary>
	public bool ComputeShaders { get; }
	/// <summary>True when pixel readback can run asynchronously.</summary>
	public bool AsyncPixelReadback { get; }
	/// <summary>True when compressed textures upload without a CPU decode.</summary>
	public bool NativeCompressedTextureUpload { get; }
	/// <summary>True when uploads use a dedicated transfer queue.</summary>
	public bool IndependentTransferQueue { get; }
}

/// <summary>Render backend and GPU capability queries.</summary>
public static class GraphicsSystem
{
	/// <summary>True when the host exposes the optional graphics capability table.</summary>
	public static bool IsAvailable => NativeBridge.GraphicsIsAvailable;

	/// <summary>The active renderer backend, for example "OpenGL" or "Vulkan".</summary>
	public static string BackendName => NativeBridge.GraphicsBackendName();

	/// <summary>The GPU device name reported by the render device.</summary>
	public static string DeviceName => NativeBridge.GraphicsDeviceName();

	/// <summary>The capability set of the active render device.</summary>
	public static GraphicsCapabilities Capabilities => NativeBridge.GraphicsGetCapabilities();
}
