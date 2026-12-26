using System.Text;
using TomCat.Interop;

namespace TomCat;

// Optional TomCat.MouseInjectionApiV1 and TomCat.RuntimeServicesApiV1
// capabilities: synthetic mouse input, camera/viewport mapping, particle
// playback, gameplay time scale and runtime material overrides.
internal static unsafe partial class NativeBridge
{
	private static NativeMouseInjectionApiV1 s_mouseInjectionApi;
	private static bool s_mouseInjectionBound;
	private static NativeRuntimeServicesApiV1 s_runtimeServicesApi;
	private static bool s_runtimeServicesBound;
	private static NativeDataAssetApiV1 s_dataAssetApi;
	private static bool s_dataAssetBound;
	private static NativeRuntimeBatchApiV1 s_runtimeBatchApi;
	private static bool s_runtimeBatchBound;
	private static NativeSceneInstanceApiV1 s_sceneInstanceApi;
	private static bool s_sceneInstanceBound;
	private static NativePathGameplayApiV1 s_pathGameplay;
	private static bool s_pathBound;

	private static bool TryQueryCapability<T>(NativeApiV1* api, string capability,
		out T result) where T : unmanaged
	{
		result = default;
		if (api->Size < (uint)sizeof(NativeApiV2))
			return false;
		NativeApiV2* envelope = (NativeApiV2*)api;
		if (envelope->QueryCapability == null)
			return false;
		byte[] name = Encoding.UTF8.GetBytes(capability);
		T candidate = default;
		fixed (byte* namePointer = name)
		{
			uint required = 0;
			if (envelope->QueryCapability(new NativeUtf8View(namePointer, (ulong)name.Length),
				1, &candidate, (uint)sizeof(T), &required) != 0 || required > (uint)sizeof(T))
				return false;
		}
		result = candidate;
		return true;
	}

	private static bool TryReadMouseInjectionCapability(NativeApiV1* api,
		out NativeMouseInjectionApiV1 result)
	{
		if (!TryQueryCapability(api, "TomCat.MouseInjectionApiV1", out result))
			return false;
		return result.Version >= 1 && result.Size >= (uint)sizeof(NativeMouseInjectionApiV1)
			&& result.InjectButton != null && result.InjectButtonTap != null
			&& result.InjectPosition != null && result.ReleaseInjected != null;
	}

	private static bool TryReadRuntimeServicesCapability(NativeApiV1* api,
		out NativeRuntimeServicesApiV1 result)
	{
		if (!TryQueryCapability(api, "TomCat.RuntimeServicesApiV1", out result))
			return false;
		// ScreenToRectLocal was appended later; hosts without it still bind and
		// leave that entry null.
		uint requiredSize = (uint)sizeof(NativeRuntimeServicesApiV1) - (uint)sizeof(nint);
		return result.Version >= 1 && result.Size >= requiredSize
			&& result.GetViewportSize != null && result.ScreenToWorld != null
			&& result.WorldToScreen != null && result.ParticlePlay != null
			&& result.ParticleStop != null && result.ParticleGetState != null
			&& result.GetTimeScale != null && result.SetTimeScale != null
			&& result.MaterialSetParameter != null && result.MaterialSetTexture != null
			&& result.MaterialClearOverrides != null;
	}

	// Called from Bind under s_bindGate.
	private static void PublishRuntimeServiceCapabilities(NativeApiV1* api)
	{
		if (!s_mouseInjectionBound && TryReadMouseInjectionCapability(api, out var mouse))
		{
			s_mouseInjectionApi = mouse;
			Volatile.Write(ref s_mouseInjectionBound, true);
		}
		if (!s_runtimeServicesBound && TryReadRuntimeServicesCapability(api, out var services))
		{
			s_runtimeServicesApi = services;
			Volatile.Write(ref s_runtimeServicesBound, true);
		}
		if (!s_dataAssetBound && TryQueryCapability(api, "TomCat.DataAssetApiV1", out NativeDataAssetApiV1 dataApi)
			&& dataApi.Version >= 1 && dataApi.Size >= (uint)sizeof(NativeDataAssetApiV1)
			&& dataApi.ReadAssetBytes != null)
		{
			s_dataAssetApi = dataApi;
			Volatile.Write(ref s_dataAssetBound, true);
		}
		if (!s_runtimeBatchBound && TryQueryCapability(api, "TomCat.RuntimeBatchApiV1", out NativeRuntimeBatchApiV1 batchApi)
			&& batchApi.Version >= 1 && batchApi.Size >= (uint)sizeof(NativeRuntimeBatchApiV1)
			&& batchApi.AcquireRead != null && batchApi.ReleaseRead != null && batchApi.EnqueueCommand != null)
		{
			s_runtimeBatchApi = batchApi;
			Volatile.Write(ref s_runtimeBatchBound, true);
		}
		if (!s_pathBound && TryQueryCapability(api, "TomCat.PathGameplayApiV1", out NativePathGameplayApiV1 paths)
			&& paths.Version >= 1 && paths.Size >= (uint)sizeof(NativePathGameplayApiV1)
			&& paths.GetOwner != null && paths.SetFollowing != null && paths.TakeCommand != null)
		{
			s_pathGameplay = paths;
			Volatile.Write(ref s_pathBound, true);
		}
		if (!s_sceneInstanceBound && TryQueryCapability(api, "TomCat.SceneInstanceApiV1", out NativeSceneInstanceApiV1 instApi)
			&& instApi.Version >= 1 && instApi.Size >= (uint)sizeof(NativeSceneInstanceApiV1)
			&& instApi.InstantiateFromSceneAsset != null && instApi.IsAlive != null
			&& instApi.ResolveEntityByName != null && instApi.UnloadInstance != null
			&& instApi.SetStateValue != null && instApi.GetStateValue != null)
		{
			s_sceneInstanceApi = instApi;
			Volatile.Write(ref s_sceneInstanceBound, true);
		}
	}

	private static NativeEntityHandleV1 ToContextHandle(Entity? context) =>
		context is null
			? default
			: new NativeEntityHandleV1(context.SceneSessionId, context.Id, context.RuntimeGeneration);

	internal static bool TryGetOwner(Entity entity, out string placementKey, out ulong templateId)
	{
		placementKey = string.Empty;
		templateId = 0;
		if (!Volatile.Read(ref s_pathBound)) return false;
		EnsureMainThread();
		uint required = 0;
		ulong local = 0;
		var handle = ToContextHandle(entity);
		s_pathGameplay.GetOwner(handle, null, 0, &required, &local);
		if (required == 0 || required > int.MaxValue) return false;
		byte[] buffer = new byte[required];
		fixed (byte* ptr = buffer)
		{
			if (s_pathGameplay.GetOwner(handle, ptr, required, &required, &local) != 0) return false;
			placementKey = Encoding.UTF8.GetString(buffer, 0, (int)required);
			templateId = local;
			return true;
		}
	}

	internal static bool SetSplineFollowing(Entity entity, bool enabled)
	{
		if (!Volatile.Read(ref s_pathBound)) return false;
		EnsureMainThread();
		return s_pathGameplay.SetFollowing(ToContextHandle(entity), enabled ? 1 : 0) == 0;
	}

	internal static bool TakeRuntimeCommand(Entity entity, out NativeRuntimeBatchCommandV1 command)
	{
		command = default;
		if (!Volatile.Read(ref s_pathBound)) return false;
		EnsureMainThread();
		fixed (NativeRuntimeBatchCommandV1* ptr = &command)
			return s_pathGameplay.TakeCommand(ToContextHandle(entity), ptr) == 0;
	}

	internal static ulong SceneInstanceInstantiate(Entity? context, ulong sceneAssetHandle,
		string placementKey, Vector3 position, Vector3 rotation, Vector3 scale)
	{
		if (!Volatile.Read(ref s_sceneInstanceBound) || sceneAssetHandle == 0)
			return 0;
		EnsureMainThread();
		byte[] keyBytes = Encoding.UTF8.GetBytes(placementKey ?? string.Empty);
		ulong packed = 0;
		fixed (byte* keyPtr = keyBytes)
		{
			int status = s_sceneInstanceApi.InstantiateFromSceneAsset(
				ToContextHandle(context),
				sceneAssetHandle,
				new NativeUtf8View(keyPtr, (ulong)keyBytes.Length),
				ToNative(position),
				ToNative(rotation),
				ToNative(scale),
				&packed);
			return status == 0 ? packed : 0;
		}
	}

	internal static bool SceneInstanceIsAlive(Entity? context, ulong packedHandle)
	{
		if (!Volatile.Read(ref s_sceneInstanceBound) || packedHandle == 0)
			return false;
		EnsureMainThread();
		return s_sceneInstanceApi.IsAlive(ToContextHandle(context), packedHandle) == 1;
	}

	internal static Entity? SceneInstanceResolveEntityByName(Entity? context, ulong packedHandle, string entityName)
	{
		if (!Volatile.Read(ref s_sceneInstanceBound) || packedHandle == 0 || string.IsNullOrEmpty(entityName))
			return null;
		EnsureMainThread();
		byte[] nameBytes = Encoding.UTF8.GetBytes(entityName);
		NativeEntityHandleV1 found = default;
		fixed (byte* namePtr = nameBytes)
		{
			int status = s_sceneInstanceApi.ResolveEntityByName(
				ToContextHandle(context),
				packedHandle,
				new NativeUtf8View(namePtr, (ulong)nameBytes.Length),
				&found);
			if (status != 0 || found.EntityId == 0)
				return null;
			if (found.SceneSessionId == 0 || found.RuntimeGeneration == 0)
				return null;
			return new Entity(found.SceneSessionId, found.EntityId, found.RuntimeGeneration);
		}
	}

	internal static bool SceneInstanceUnload(Entity? context, ulong packedHandle, bool saveState)
	{
		if (!Volatile.Read(ref s_sceneInstanceBound) || packedHandle == 0)
			return false;
		EnsureMainThread();
		return s_sceneInstanceApi.UnloadInstance(ToContextHandle(context), packedHandle, saveState ? 1 : 0) == 0;
	}

	internal static bool SceneInstanceSetState(Entity? context, string placementKey, string key, string value)
	{
		if (!Volatile.Read(ref s_sceneInstanceBound) || string.IsNullOrEmpty(placementKey) || string.IsNullOrEmpty(key))
			return false;
		EnsureMainThread();
		byte[] pkBytes = Encoding.UTF8.GetBytes(placementKey);
		byte[] kBytes = Encoding.UTF8.GetBytes(key);
		byte[] vBytes = Encoding.UTF8.GetBytes(value ?? string.Empty);
		fixed (byte* pkPtr = pkBytes)
		fixed (byte* kPtr = kBytes)
		fixed (byte* vPtr = vBytes)
		{
			return s_sceneInstanceApi.SetStateValue(
				ToContextHandle(context),
				new NativeUtf8View(pkPtr, (ulong)pkBytes.Length),
				new NativeUtf8View(kPtr, (ulong)kBytes.Length),
				new NativeUtf8View(vPtr, (ulong)vBytes.Length)) == 0;
		}
	}

	internal static bool SceneInstanceTryGetState(Entity? context, string placementKey, string key, out string value)
	{
		value = string.Empty;
		if (!Volatile.Read(ref s_sceneInstanceBound) || string.IsNullOrEmpty(placementKey) || string.IsNullOrEmpty(key))
			return false;
		EnsureMainThread();
		byte[] pkBytes = Encoding.UTF8.GetBytes(placementKey);
		byte[] kBytes = Encoding.UTF8.GetBytes(key);
		fixed (byte* pkPtr = pkBytes)
		fixed (byte* kPtr = kBytes)
		{
			var pkView = new NativeUtf8View(pkPtr, (ulong)pkBytes.Length);
			var kView = new NativeUtf8View(kPtr, (ulong)kBytes.Length);
			uint required = 0;
			int probe = s_sceneInstanceApi.GetStateValue(ToContextHandle(context), pkView, kView, null, 0, &required);
			if (probe == 0 && required == 0)
				return true;
			if (required == 0)
				return false;
			byte[] buf = new byte[required];
			fixed (byte* bufPtr = buf)
			{
				uint written = 0;
				int status = s_sceneInstanceApi.GetStateValue(ToContextHandle(context), pkView, kView, bufPtr, required, &written);
				if (status != 0)
					return false;
				value = Encoding.UTF8.GetString(buf, 0, (int)Math.Min(written, (uint)buf.Length));
				return true;
			}
		}
	}

	internal static bool RuntimeBatchTryAcquireRead(uint channelId, uint expectedStride, uint expectedLayoutVersion,
		out NativeRuntimeBatchViewV1 view)
	{
		view = default;
		if (!Volatile.Read(ref s_runtimeBatchBound))
			return false;
		EnsureMainThread();
		fixed (NativeRuntimeBatchViewV1* ptr = &view)
			return s_runtimeBatchApi.AcquireRead(channelId, expectedStride, expectedLayoutVersion, ptr) == 0;
	}

	internal static bool RuntimeBatchReleaseRead(uint channelId, ulong leaseToken)
	{
		if (!Volatile.Read(ref s_runtimeBatchBound) || leaseToken == 0)
			return false;
		EnsureMainThread();
		return s_runtimeBatchApi.ReleaseRead(channelId, leaseToken) == 0;
	}

	internal static bool RuntimeBatchEnqueueCommand(in NativeRuntimeBatchCommandV1 command)
	{
		if (!Volatile.Read(ref s_runtimeBatchBound))
			return false;
		EnsureMainThread();
		NativeRuntimeBatchCommandV1 copy = command;
		return s_runtimeBatchApi.EnqueueCommand(&copy) == 0;
	}

	internal static byte[]? TryReadDataAssetBytes(ulong assetHandle)
	{
		if (assetHandle == 0 || !Volatile.Read(ref s_dataAssetBound))
			return null;
		EnsureMainThread();
		uint required = 0;
		int probe = s_dataAssetApi.ReadAssetBytes(assetHandle, null, 0, &required);
		if (probe == 0 && required == 0)
			return Array.Empty<byte>();
		if (required == 0)
			return null;
		byte[] buffer = new byte[required];
		fixed (byte* ptr = buffer)
		{
			uint written = 0;
			int status = s_dataAssetApi.ReadAssetBytes(assetHandle, ptr, required, &written);
			if (status != 0)
				return null;
			if (written != required)
				Array.Resize(ref buffer, (int)written);
			return buffer;
		}
	}

	private static void RequireMouseInjection(string operation)
	{
		EnsureMainThread();
		if (!Volatile.Read(ref s_mouseInjectionBound))
			throw new TomCatException(
				$"{operation} requires the optional TomCat.MouseInjectionApiV1 capability.");
	}

	private static void RequireRuntimeServices(string operation)
	{
		EnsureMainThread();
		if (!Volatile.Read(ref s_runtimeServicesBound))
			throw new TomCatException(
				$"{operation} requires the optional TomCat.RuntimeServicesApiV1 capability.");
	}

	// ---- Mouse injection ----

	internal static void InputInjectMouseButton(MouseButton button, bool pressed)
	{
		const string operation = "Input.SimulateMouseButton";
		RequireMouseInjection(operation);
		Check(s_mouseInjectionApi.InjectButton((uint)button, pressed ? 1 : 0), operation);
	}

	internal static void InputInjectMouseButtonTap(MouseButton button, uint holdFrames)
	{
		const string operation = "Input.SimulateMouseClick";
		RequireMouseInjection(operation);
		Check(s_mouseInjectionApi.InjectButtonTap((uint)button, holdFrames), operation);
	}

	internal static void InputInjectMousePosition(Vector2 position)
	{
		const string operation = "Input.SimulateMousePosition";
		RequireMouseInjection(operation);
		Check(s_mouseInjectionApi.InjectPosition(new NativeVector2 { X = position.X, Y = position.Y }),
			operation);
	}

	internal static void InputReleaseInjectedMouse()
	{
		const string operation = "Input.ReleaseSimulatedMouse";
		RequireMouseInjection(operation);
		Check(s_mouseInjectionApi.ReleaseInjected(), operation);
	}

	// ---- Viewport and camera mapping ----

	internal static (uint Width, uint Height) GetViewportSize(Entity context)
	{
		const string operation = "Application.ViewportSize";
		RequireRuntimeServices(operation);
		uint width = 0, height = 0;
		Check(s_runtimeServicesApi.GetViewportSize(ToNative(context), &width, &height), operation);
		return (width, height);
	}

	internal static Vector3 CameraScreenToWorld(Entity camera, Vector2 screen)
	{
		const string operation = "Camera.ScreenToWorldPoint";
		RequireRuntimeServices(operation);
		NativeVector3 world = default;
		Check(s_runtimeServicesApi.ScreenToWorld(ToNative(camera),
			new NativeVector2 { X = screen.X, Y = screen.Y }, &world), operation);
		return new Vector3(world.X, world.Y, world.Z);
	}

	internal static Vector2 CameraWorldToScreen(Entity camera, Vector3 world)
	{
		const string operation = "Camera.WorldToScreenPoint";
		RequireRuntimeServices(operation);
		NativeVector2 screen = default;
		Check(s_runtimeServicesApi.WorldToScreen(ToNative(camera),
			new NativeVector3 { X = world.X, Y = world.Y, Z = world.Z }, &screen), operation);
		return new Vector2(screen.X, screen.Y);
	}

	// Returns false when the rect has not been laid out yet (inactive, or before
	// the first runtime UI update); other failures throw.
	internal static bool TryScreenToRectLocal(Entity rect, Vector2 screen, out Vector2 local)
	{
		const string operation = "RectTransform.ScreenPointToLocalPoint";
		RequireRuntimeServices(operation);
		if (s_runtimeServicesApi.ScreenToRectLocal == null)
			throw new TomCatException(
				$"{operation} requires a host whose TomCat.RuntimeServicesApiV1 provides ScreenToRectLocal.");
		NativeVector2 result = default;
		int status = s_runtimeServicesApi.ScreenToRectLocal(ToNative(rect),
			new NativeVector2 { X = screen.X, Y = screen.Y }, &result);
		if (status == -2) // ScriptStatus::InvalidState
		{
			local = default;
			return false;
		}
		Check(status, operation);
		local = new Vector2(result.X, result.Y);
		return true;
	}

	// ---- Particles ----

	internal static void ParticlePlay(Entity entity, bool restart)
	{
		const string operation = "ParticleSystem2D.Play";
		RequireRuntimeServices(operation);
		Check(s_runtimeServicesApi.ParticlePlay(ToNative(entity), restart ? 1 : 0), operation);
	}

	internal static void ParticleStop(Entity entity, bool clear)
	{
		const string operation = "ParticleSystem2D.Stop";
		RequireRuntimeServices(operation);
		Check(s_runtimeServicesApi.ParticleStop(ToNative(entity), clear ? 1 : 0), operation);
	}

	internal static (bool Playing, uint AliveCount) ParticleGetState(Entity entity)
	{
		const string operation = "ParticleSystem2D.State";
		RequireRuntimeServices(operation);
		int playing = 0;
		uint alive = 0;
		Check(s_runtimeServicesApi.ParticleGetState(ToNative(entity), &playing, &alive), operation);
		return (playing != 0, alive);
	}

	// ---- Time scale ----

	internal static bool TryGetNativeTimeScale(out float scale)
	{
		scale = 1.0f;
		if (!Volatile.Read(ref s_runtimeServicesBound))
			return false;
		float value = 1.0f;
		if (s_runtimeServicesApi.GetTimeScale(&value) != 0)
			return false;
		scale = value;
		return true;
	}

	internal static bool TrySetNativeTimeScale(float scale)
	{
		if (!Volatile.Read(ref s_runtimeServicesBound))
			return false;
		Check(s_runtimeServicesApi.SetTimeScale(scale), "Time.timeScale");
		return true;
	}

	// ---- Material overrides ----

	internal static void MaterialSetParameter(ulong material, string name, uint type,
		NativeVector4 value, string operation)
	{
		RequireRuntimeServices(operation);
		ArgumentException.ThrowIfNullOrEmpty(name);
		byte[] bytes = s_strictUtf8.GetBytes(name);
		fixed (byte* pointer = bytes)
			Check(s_runtimeServicesApi.MaterialSetParameter(material,
				new NativeUtf8View(pointer, (ulong)bytes.Length), type, value), operation);
	}

	internal static void MaterialSetTexture(ulong material, string name, ulong texture)
	{
		const string operation = "MaterialAssets.SetTexture";
		RequireRuntimeServices(operation);
		ArgumentException.ThrowIfNullOrEmpty(name);
		byte[] bytes = s_strictUtf8.GetBytes(name);
		fixed (byte* pointer = bytes)
			Check(s_runtimeServicesApi.MaterialSetTexture(material,
				new NativeUtf8View(pointer, (ulong)bytes.Length), texture), operation);
	}

	internal static void MaterialClearOverrides()
	{
		const string operation = "MaterialAssets.ClearOverrides";
		RequireRuntimeServices(operation);
		Check(s_runtimeServicesApi.MaterialClearOverrides(), operation);
	}
}
