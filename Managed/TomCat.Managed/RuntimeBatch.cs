using System.Runtime.InteropServices;
using TomCat.Interop;

namespace TomCat;

/// <summary>Fixed 32-byte POD matching native MapMarkerSample for zero-copy batch reads.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct MapMarkerSample
{
    public float LocalX;
    public float LocalY;
    public float Rotation;
    public float Size;
    public uint IconId;
    public uint ColorRGBA;
    public uint LookupSlot;
    public uint Flags;
}

/// <summary>Fixed 32-byte POD matching native SplineSamplePoint for zero-copy batch reads.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct SplineSamplePoint
{
    public float Distance;
    public float PosX;
    public float PosY;
    public float PosZ;
    public float TanX;
    public float TanY;
    public float TanZ;
    public float Roll;
}

public enum RuntimeBatchChannel : uint
{
    MapMarkers = 1,
    SplineSamples = 2
}

/// <summary>
/// Minimal zero-copy synchronous read-only batch access & bounded command dispatch (v1.2 Ch.02).
/// </summary>
public static unsafe class RuntimeBatch
{
    public delegate void BatchReadAction<T>(ReadOnlySpan<T> batch, uint dataVersion, ulong publishGeneration) where T : unmanaged;

    /// <summary>
    /// Borrows the contiguous native MapMarkerSample buffer for the duration of <paramref name="reader"/>.
    /// Validates stride, alignment, and lease release even if <paramref name="reader"/> throws.
    /// </summary>
    public static bool ReadMapMarkers(BatchReadAction<MapMarkerSample> reader) =>
        ReadChannel(RuntimeBatchChannel.MapMarkers, 1u, reader);

    /// <summary>
    /// Borrows the contiguous native SplineSamplePoint buffer for the duration of <paramref name="reader"/>.
    /// </summary>
    public static bool ReadSplineSamples(BatchReadAction<SplineSamplePoint> reader) =>
        ReadChannel(RuntimeBatchChannel.SplineSamples, 1u, reader);

    private static bool ReadChannel<T>(RuntimeBatchChannel channel, uint layoutVersion, BatchReadAction<T> reader)
        where T : unmanaged
    {
        ArgumentNullException.ThrowIfNull(reader);
        uint expectedStride = (uint)sizeof(T);
        if (!NativeBridge.RuntimeBatchTryAcquireRead((uint)channel, expectedStride, layoutVersion, out NativeRuntimeBatchViewV1 view))
            return false;

        try
        {
            if (view.Stride != expectedStride || view.LayoutVersion != layoutVersion || view.Count > int.MaxValue)
                return false;
            ReadOnlySpan<T> span = (view.Count == 0 || view.Data == null)
                ? ReadOnlySpan<T>.Empty
                : new ReadOnlySpan<T>(view.Data, (int)view.Count);
            reader(span, view.DataVersion, view.PublishGeneration);
            return true;
        }
        finally
        {
            _ = NativeBridge.RuntimeBatchReleaseRead((uint)channel, view.LeaseToken);
        }
    }

    /// <summary>Consume once from the scene gameplay inbox after fixed-step validation.</summary>
    public static bool TryTakeCommand(Entity context, out NativeRuntimeBatchCommandV1 command) =>
        NativeBridge.TakeRuntimeCommand(context, out command);

    /// <summary>When enabling, project the character onto its assigned path at its current position.</summary>
    public static bool SetSplineFollowing(Entity entity, bool enabled) =>
        NativeBridge.SetSplineFollowing(entity, enabled);

    /// <summary>Enqueues a fixed-size command to the authoritative native command queue. Returns false if full.</summary>
    public static bool EnqueueCommand(uint commandType, ulong targetInstanceId, uint targetGeneration,
        uint sequenceId, float param0 = 0.0f, float param1 = 0.0f, uint flags = 0)
    {
        NativeRuntimeBatchCommandV1 cmd = new()
        {
            CommandType = commandType,
            TargetGeneration = targetGeneration,
            SequenceId = sequenceId,
            Flags = flags,
            TargetInstanceId = targetInstanceId,
            Param0 = param0,
            Param1 = param1
        };
        return NativeBridge.RuntimeBatchEnqueueCommand(in cmd);
    }
}
