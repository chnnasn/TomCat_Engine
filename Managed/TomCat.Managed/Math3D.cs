using System.Runtime.InteropServices;
using System.Text.Json.Serialization;

namespace TomCat;

/// <summary>
/// Unit quaternion matching TomCat's native GLM Euler convention (intrinsic Z-Y-X /
/// extrinsic X-Y-Z via <c>glm::quat(vec3)</c> and <c>glm::eulerAngles(quat)</c>),
/// with Unity-compatible ergonomics.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct Quaternion : IEquatable<Quaternion>
{
    public float X;
    public float Y;
    public float Z;
    public float W;

    public Quaternion(float x, float y, float z, float w) => (X, Y, Z, W) = (x, y, z, w);

    [JsonIgnore] public float x { readonly get => X; set => X = value; }
    [JsonIgnore] public float y { readonly get => Y; set => Y = value; }
    [JsonIgnore] public float z { readonly get => Z; set => Z = value; }
    [JsonIgnore] public float w { readonly get => W; set => W = value; }

    public static Quaternion Identity => new(0.0f, 0.0f, 0.0f, 1.0f);
    public static Quaternion identity => Identity;

    [JsonIgnore] public readonly float LengthSquared => X * X + Y * Y + Z * Z + W * W;
    [JsonIgnore] public readonly float Length => MathF.Sqrt(LengthSquared);

    [JsonIgnore]
    public readonly Quaternion Normalized
    {
        get
        {
            float len = Length;
            return len > 1e-6f ? new(X / len, Y / len, Z / len, W / len) : Identity;
        }
    }

    [JsonIgnore] public readonly Quaternion normalized => Normalized;

    public void Normalize() => this = Normalized;

    /// <summary>Euler angles in degrees matching TomCat Transform.eulerAngles.</summary>
    [JsonIgnore]
    public Vector3 EulerAngles
    {
        readonly get => ToEulerRadians() * Mathf.Rad2Deg;
        set => this = FromEulerRadians(value * Mathf.Deg2Rad);
    }

    [JsonIgnore]
    public Vector3 eulerAngles
    {
        readonly get => EulerAngles;
        set => EulerAngles = value;
    }

    /// <summary>Builds a quaternion from XYZ Euler angles in radians, matching <c>glm::quat(glm::vec3)</c>.</summary>
    public static Quaternion FromEulerRadians(Vector3 radians)
    {
        float hx = radians.X * 0.5f;
        float hy = radians.Y * 0.5f;
        float hz = radians.Z * 0.5f;
        float cx = MathF.Cos(hx), sx = MathF.Sin(hx);
        float cy = MathF.Cos(hy), sy = MathF.Sin(hy);
        float cz = MathF.Cos(hz), sz = MathF.Sin(hz);
        return new(
            sx * cy * cz - cx * sy * sz,
            cx * sy * cz + sx * cy * sz,
            cx * cy * sz - sx * sy * cz,
            cx * cy * cz + sx * sy * sz);
    }

    /// <summary>Builds a quaternion from XYZ Euler angles in degrees.</summary>
    public static Quaternion Euler(float xDegrees, float yDegrees, float zDegrees) =>
        FromEulerRadians(new Vector3(xDegrees, yDegrees, zDegrees) * Mathf.Deg2Rad);

    /// <summary>Builds a quaternion from XYZ Euler angles in degrees.</summary>
    public static Quaternion Euler(Vector3 eulerDegrees) =>
        FromEulerRadians(eulerDegrees * Mathf.Deg2Rad);

    /// <summary>Extracts XYZ Euler angles in radians, matching <c>glm::eulerAngles(glm::quat)</c>.</summary>
    public readonly Vector3 ToEulerRadians()
    {
        Quaternion q = Normalized;
        // Pitch (X)
        float py = 2.0f * (q.Y * q.Z + q.W * q.X);
        float px = q.W * q.W - q.X * q.X - q.Y * q.Y + q.Z * q.Z;
        float pitch = (MathF.Abs(px) < 1e-6f && MathF.Abs(py) < 1e-6f)
            ? 2.0f * MathF.Atan2(q.X, q.W)
            : MathF.Atan2(py, px);
        // Yaw (Y)
        float yaw = MathF.Asin(Math.Clamp(-2.0f * (q.X * q.Z - q.W * q.Y), -1.0f, 1.0f));
        // Roll (Z)
        float ry = 2.0f * (q.X * q.Y + q.W * q.Z);
        float rx = q.W * q.W + q.X * q.X - q.Y * q.Y - q.Z * q.Z;
        float roll = (MathF.Abs(rx) < 1e-6f && MathF.Abs(ry) < 1e-6f)
            ? 0.0f
            : MathF.Atan2(ry, rx);
        return new(pitch, yaw, roll);
    }

    public static Quaternion AngleAxis(float angleDegrees, Vector3 axis)
    {
        float lenSq = axis.LengthSquared;
        if (lenSq <= 1e-12f)
            return Identity;
        Vector3 n = axis / MathF.Sqrt(lenSq);
        float half = angleDegrees * Mathf.Deg2Rad * 0.5f;
        float s = MathF.Sin(half);
        return new(n.X * s, n.Y * s, n.Z * s, MathF.Cos(half));
    }

    /// <summary>
    /// Creates a rotation with local +Z aligned to <paramref name="forward"/> and
    /// local +Y aligned as closely as possible to <paramref name="upwards"/>.
    /// </summary>
    public static Quaternion LookRotation(Vector3 forward, Vector3? upwards = null)
    {
        Vector3 up = upwards ?? Vector3.up;
        if (forward.LengthSquared <= 1e-12f)
            return Identity;
        Vector3 zAxis = forward.Normalized;
        Vector3 xAxis = Vector3.Cross(up, zAxis);
        if (xAxis.LengthSquared <= 1e-12f)
        {
            Vector3 fallback = MathF.Abs(zAxis.Y) < 0.99f ? Vector3.up : Vector3.right;
            xAxis = Vector3.Cross(fallback, zAxis);
        }
        xAxis = xAxis.Normalized;
        Vector3 yAxis = Vector3.Cross(zAxis, xAxis);
        return FromBasis(xAxis, yAxis, zAxis);
    }

    public static Quaternion FromToRotation(Vector3 fromDirection, Vector3 toDirection)
    {
        float fromLen = fromDirection.Length;
        float toLen = toDirection.Length;
        if (fromLen <= 1e-6f || toLen <= 1e-6f)
            return Identity;
        Vector3 f = fromDirection / fromLen;
        Vector3 t = toDirection / toLen;
        float dot = Math.Clamp(Vector3.Dot(f, t), -1.0f, 1.0f);
        if (dot >= 0.999999f)
            return Identity;
        if (dot <= -0.999999f)
        {
            Vector3 ortho = Vector3.Cross(Vector3.right, f);
            if (ortho.LengthSquared <= 1e-6f)
                ortho = Vector3.Cross(Vector3.up, f);
            return AngleAxis(180.0f, ortho.Normalized);
        }
        Vector3 cross = Vector3.Cross(f, t);
        return new Quaternion(cross.X, cross.Y, cross.Z, 1.0f + dot).Normalized;
    }

    private static Quaternion FromBasis(Vector3 col0, Vector3 col1, Vector3 col2)
    {
        float m00 = col0.X, m01 = col1.X, m02 = col2.X;
        float m10 = col0.Y, m11 = col1.Y, m12 = col2.Y;
        float m20 = col0.Z, m21 = col1.Z, m22 = col2.Z;
        float trace = m00 + m11 + m22;
        if (trace > 0.0f)
        {
            float s = MathF.Sqrt(trace + 1.0f) * 2.0f;
            return new((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s);
        }
        if (m00 > m11 && m00 > m22)
        {
            float s = MathF.Sqrt(1.0f + m00 - m11 - m22) * 2.0f;
            return new(0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
        }
        if (m11 > m22)
        {
            float s = MathF.Sqrt(1.0f + m11 - m00 - m22) * 2.0f;
            return new((m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s);
        }
        {
            float s = MathF.Sqrt(1.0f + m22 - m00 - m11) * 2.0f;
            return new((m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s);
        }
    }

    public static float Dot(Quaternion a, Quaternion b) =>
        a.X * b.X + a.Y * b.Y + a.Z * b.Z + a.W * b.W;

    public static float Angle(Quaternion a, Quaternion b)
    {
        float dot = MathF.Min(MathF.Abs(Dot(a.Normalized, b.Normalized)), 1.0f);
        return MathF.Acos(dot) * 2.0f * Mathf.Rad2Deg;
    }

    public static Quaternion Inverse(Quaternion rotation)
    {
        float lenSq = rotation.LengthSquared;
        if (lenSq <= 1e-12f)
            return Identity;
        float inv = 1.0f / lenSq;
        return new(-rotation.X * inv, -rotation.Y * inv, -rotation.Z * inv, rotation.W * inv);
    }

    public static Quaternion Normalize(Quaternion q) => q.Normalized;

    public static Quaternion Lerp(Quaternion a, Quaternion b, float t) =>
        LerpUnclamped(a, b, Math.Clamp(t, 0.0f, 1.0f));

    public static Quaternion LerpUnclamped(Quaternion a, Quaternion b, float t)
    {
        if (Dot(a, b) < 0.0f)
            b = new(-b.X, -b.Y, -b.Z, -b.W);
        return new Quaternion(
            a.X + (b.X - a.X) * t,
            a.Y + (b.Y - a.Y) * t,
            a.Z + (b.Z - a.Z) * t,
            a.W + (b.W - a.W) * t).Normalized;
    }

    public static Quaternion Slerp(Quaternion a, Quaternion b, float t) =>
        SlerpUnclamped(a, b, Math.Clamp(t, 0.0f, 1.0f));

    public static Quaternion SlerpUnclamped(Quaternion a, Quaternion b, float t)
    {
        a = a.Normalized;
        b = b.Normalized;
        float dot = Dot(a, b);
        if (dot < 0.0f)
        {
            dot = -dot;
            b = new(-b.X, -b.Y, -b.Z, -b.W);
        }
        if (dot > 0.9995f)
            return LerpUnclamped(a, b, t);
        float theta0 = MathF.Acos(Math.Clamp(dot, -1.0f, 1.0f));
        float theta = theta0 * t;
        float sinTheta0 = MathF.Sin(theta0);
        float s0 = MathF.Cos(theta) - dot * MathF.Sin(theta) / sinTheta0;
        float s1 = MathF.Sin(theta) / sinTheta0;
        return new Quaternion(
            s0 * a.X + s1 * b.X,
            s0 * a.Y + s1 * b.Y,
            s0 * a.Z + s1 * b.Z,
            s0 * a.W + s1 * b.W).Normalized;
    }

    public static Quaternion RotateTowards(Quaternion from, Quaternion to, float maxDegreesDelta)
    {
        float angle = Angle(from, to);
        if (angle <= 1e-6f)
            return to;
        return SlerpUnclamped(from, to, MathF.Min(1.0f, maxDegreesDelta / angle));
    }

    public static Quaternion operator *(Quaternion lhs, Quaternion rhs) => new(
        lhs.W * rhs.X + lhs.X * rhs.W + lhs.Y * rhs.Z - lhs.Z * rhs.Y,
        lhs.W * rhs.Y - lhs.X * rhs.Z + lhs.Y * rhs.W + lhs.Z * rhs.X,
        lhs.W * rhs.Z + lhs.X * rhs.Y - lhs.Y * rhs.X + lhs.Z * rhs.W,
        lhs.W * rhs.W - lhs.X * rhs.X - lhs.Y * rhs.Y - lhs.Z * rhs.Z);

    public static Vector3 operator *(Quaternion rotation, Vector3 point)
    {
        Vector3 qv = new(rotation.X, rotation.Y, rotation.Z);
        Vector3 uv = Vector3.Cross(qv, point);
        Vector3 uuv = Vector3.Cross(qv, uv);
        return point + ((uv * rotation.W) + uuv) * 2.0f;
    }

    public static bool operator ==(Quaternion left, Quaternion right)
    {
        float lenSqL = left.LengthSquared;
        float lenSqR = right.LengthSquared;
        if (lenSqL <= 1e-12f && lenSqR <= 1e-12f)
            return true;
        if (lenSqL <= 1e-12f || lenSqR <= 1e-12f)
            return false;
        float invL = 1.0f / MathF.Sqrt(lenSqL);
        float invR = 1.0f / MathF.Sqrt(lenSqR);
        return MathF.Abs(Dot(left, right) * invL * invR) > 0.999999f;
    }

    public static bool operator !=(Quaternion left, Quaternion right) => !(left == right);

    public readonly bool Equals(Quaternion other) =>
        X.Equals(other.X) && Y.Equals(other.Y) && Z.Equals(other.Z) && W.Equals(other.W);

    public override readonly bool Equals(object? obj) => obj is Quaternion other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(X, Y, Z, W);
    public override readonly string ToString() => $"({X}, {Y}, {Z}, {W})";
}

/// <summary>Unity-compatible scalar math utilities.</summary>
public static class Mathf
{
    public const float PI = MathF.PI;
    public const float Deg2Rad = MathF.PI / 180.0f;
    public const float Rad2Deg = 180.0f / MathF.PI;
    public const float Epsilon = 1.17549435E-38f;
    public const float Infinity = float.PositiveInfinity;
    public const float NegativeInfinity = float.NegativeInfinity;

    public static float Abs(float f) => MathF.Abs(f);
    public static int Abs(int value) => Math.Abs(value);
    public static float Min(float a, float b) => MathF.Min(a, b);
    public static int Min(int a, int b) => Math.Min(a, b);
    public static float Max(float a, float b) => MathF.Max(a, b);
    public static int Max(int a, int b) => Math.Max(a, b);
    public static float Clamp(float value, float min, float max) => Math.Clamp(value, min, max);
    public static int Clamp(int value, int min, int max) => Math.Clamp(value, min, max);
    public static float Clamp01(float value) => Math.Clamp(value, 0.0f, 1.0f);
    public static float Sign(float f) => f >= 0.0f ? 1.0f : -1.0f;
    public static float Floor(float f) => MathF.Floor(f);
    public static float Ceil(float f) => MathF.Ceiling(f);
    public static float Round(float f) => MathF.Round(f);
    public static int FloorToInt(float f) => (int)MathF.Floor(f);
    public static int CeilToInt(float f) => (int)MathF.Ceiling(f);
    public static int RoundToInt(float f) => (int)MathF.Round(f);
    public static float Sqrt(float f) => MathF.Sqrt(f);
    public static float Pow(float f, float p) => MathF.Pow(f, p);
    public static float Exp(float power) => MathF.Exp(power);
    public static float Log(float f) => MathF.Log(f);
    public static float Log10(float f) => MathF.Log10(f);
    public static float Sin(float f) => MathF.Sin(f);
    public static float Cos(float f) => MathF.Cos(f);
    public static float Tan(float f) => MathF.Tan(f);
    public static float Asin(float f) => MathF.Asin(f);
    public static float Acos(float f) => MathF.Acos(f);
    public static float Atan(float f) => MathF.Atan(f);
    public static float Atan2(float y, float x) => MathF.Atan2(y, x);
    public static bool IsPowerOfTwo(int value) => value > 0 && (value & (value - 1)) == 0;

    public static bool Approximately(float a, float b) =>
        MathF.Abs(b - a) < MathF.Max(1e-6f * MathF.Max(MathF.Abs(a), MathF.Abs(b)), 1e-6f * 8.0f);

    public static float Repeat(float t, float length) =>
        length > 0.0f ? Clamp(t - MathF.Floor(t / length) * length, 0.0f, length) : 0.0f;

    public static float PingPong(float t, float length)
    {
        if (length <= 0.0f) return 0.0f;
        t = Repeat(t, length * 2.0f);
        return length - MathF.Abs(t - length);
    }

    public static float Lerp(float a, float b, float t) => a + (b - a) * Clamp01(t);
    public static float LerpUnclamped(float a, float b, float t) => a + (b - a) * t;

    public static float InverseLerp(float a, float b, float value) =>
        MathF.Abs(b - a) > 1e-12f ? Clamp01((value - a) / (b - a)) : 0.0f;

    public static float SmoothStep(float from, float to, float t)
    {
        t = Clamp01(t);
        t = -2.0f * t * t * t + 3.0f * t * t;
        return to * t + from * (1.0f - t);
    }

    public static float DeltaAngle(float current, float target)
    {
        float delta = Repeat(target - current, 360.0f);
        if (delta > 180.0f)
            delta -= 360.0f;
        return delta;
    }

    public static float LerpAngle(float a, float b, float t) =>
        a + DeltaAngle(a, b) * Clamp01(t);

    public static float MoveTowards(float current, float target, float maxDelta)
    {
        if (MathF.Abs(target - current) <= maxDelta)
            return target;
        return current + Sign(target - current) * maxDelta;
    }

    public static float MoveTowardsAngle(float current, float target, float maxDelta)
    {
        float delta = DeltaAngle(current, target);
        if (-maxDelta < delta && delta < maxDelta)
            return target;
        return MoveTowards(current, current + delta, maxDelta);
    }

    public static float SmoothDamp(float current, float target, ref float currentVelocity,
        float smoothTime, float maxSpeed = Infinity, float deltaTime = -1.0f)
    {
        if (deltaTime < 0.0f) deltaTime = Time.deltaTime;
        smoothTime = MathF.Max(0.0001f, smoothTime);
        float omega = 2.0f / smoothTime;
        float x = omega * deltaTime;
        float exp = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
        float change = current - target;
        float originalTo = target;
        float maxChange = maxSpeed * smoothTime;
        change = Clamp(change, -maxChange, maxChange);
        target = current - change;
        float temp = (currentVelocity + omega * change) * deltaTime;
        currentVelocity = (currentVelocity - omega * temp) * exp;
        float output = target + (change + temp) * exp;
        if ((originalTo - current > 0.0f) == (output > originalTo))
        {
            output = originalTo;
            currentVelocity = deltaTime > 0.0f ? (output - originalTo) / deltaTime : 0.0f;
        }
        return output;
    }

    public static float SmoothDampAngle(float current, float target, ref float currentVelocity,
        float smoothTime, float maxSpeed = Infinity, float deltaTime = -1.0f)
    {
        target = current + DeltaAngle(current, target);
        return SmoothDamp(current, target, ref currentVelocity, smoothTime, maxSpeed, deltaTime);
    }
}

/// <summary>Unity-style gameplay random helpers without colliding with <see cref="System.Random"/>.</summary>
public static class Randomf
{
    private static readonly object s_lock = new();
    private static System.Random s_random = new();

    public static void InitState(int seed)
    {
        lock (s_lock)
            s_random = new System.Random(seed);
    }

    public static float Value
    {
        get
        {
            lock (s_lock)
                return (float)s_random.NextDouble();
        }
    }

    public static float Range(float minInclusive, float maxInclusive) =>
        minInclusive + (maxInclusive - minInclusive) * Value;

    public static int Range(int minInclusive, int maxExclusive)
    {
        if (minInclusive >= maxExclusive)
            return minInclusive;
        lock (s_lock)
            return s_random.Next(minInclusive, maxExclusive);
    }

    public static Vector2 InsideUnitCircle
    {
        get
        {
            float angle = Value * Mathf.PI * 2.0f;
            float radius = MathF.Sqrt(Value);
            return new(MathF.Cos(angle) * radius, MathF.Sin(angle) * radius);
        }
    }

    public static Vector3 OnUnitSphere
    {
        get
        {
            float z = Value * 2.0f - 1.0f;
            float a = Value * Mathf.PI * 2.0f;
            float r = MathF.Sqrt(MathF.Max(0.0f, 1.0f - z * z));
            return new(r * MathF.Cos(a), r * MathF.Sin(a), z);
        }
    }

    public static Vector3 InsideUnitSphere => OnUnitSphere * MathF.Cbrt(Value);

    public static Quaternion Rotation
    {
        get
        {
            float u1 = Value, u2 = Value * Mathf.PI * 2.0f, u3 = Value * Mathf.PI * 2.0f;
            float s1 = MathF.Sqrt(1.0f - u1), s2 = MathF.Sqrt(u1);
            return new(s1 * MathF.Sin(u2), s1 * MathF.Cos(u2), s2 * MathF.Sin(u3), s2 * MathF.Cos(u3));
        }
    }
}

/// <summary>Infinite 3D plane defined by unit normal and signed distance (dot(normal, p) + distance = 0).</summary>
public struct Plane3D
{
    public Vector3 Normal;
    public float Distance;

    public Plane3D(Vector3 normal, Vector3 inPoint)
    {
        Normal = normal.Normalized;
        Distance = -Vector3.Dot(Normal, inPoint);
    }

    public Plane3D(Vector3 normal, float distance)
    {
        Normal = normal.Normalized;
        Distance = distance;
    }

    public readonly float GetDistanceToPoint(Vector3 point) => Vector3.Dot(Normal, point) + Distance;

    public readonly Vector3 ClosestPointOnPlane(Vector3 point) =>
        point - Normal * GetDistanceToPoint(point);

    public readonly bool Raycast(Ray3D ray, out float enter)
    {
        float vdot = Vector3.Dot(ray.Direction, Normal);
        float ndot = -Vector3.Dot(ray.Origin, Normal) - Distance;
        if (MathF.Abs(vdot) <= 1e-6f)
        {
            enter = 0.0f;
            return false;
        }
        enter = ndot / vdot;
        return enter >= 0.0f;
    }
}

/// <summary>Axis-aligned 3D bounding box.</summary>
public struct Bounds3D : IEquatable<Bounds3D>
{
    public Vector3 Center;
    public Vector3 Extents;

    public Bounds3D(Vector3 center, Vector3 size)
    {
        Center = center;
        Extents = size * 0.5f;
    }

    [JsonIgnore] public Vector3 Size { readonly get => Extents * 2.0f; set => Extents = value * 0.5f; }
    [JsonIgnore] public Vector3 Min { readonly get => Center - Extents; set => SetMinMax(value, Max); }
    [JsonIgnore] public Vector3 Max { readonly get => Center + Extents; set => SetMinMax(Min, value); }

    public void SetMinMax(Vector3 min, Vector3 max)
    {
        Extents = (max - min) * 0.5f;
        Center = min + Extents;
    }

    public void Encapsulate(Vector3 point) =>
        SetMinMax(Vector3.Min(Min, point), Vector3.Max(Max, point));

    public void Encapsulate(Bounds3D bounds)
    {
        Encapsulate(bounds.Min);
        Encapsulate(bounds.Max);
    }

    public readonly bool Contains(Vector3 point)
    {
        Vector3 min = Min, max = Max;
        return point.X >= min.X && point.X <= max.X
            && point.Y >= min.Y && point.Y <= max.Y
            && point.Z >= min.Z && point.Z <= max.Z;
    }

    public readonly bool Intersects(Bounds3D other)
    {
        Vector3 minA = Min, maxA = Max, minB = other.Min, maxB = other.Max;
        return minA.X <= maxB.X && maxA.X >= minB.X
            && minA.Y <= maxB.Y && maxA.Y >= minB.Y
            && minA.Z <= maxB.Z && maxA.Z >= minB.Z;
    }

    public readonly Vector3 ClosestPoint(Vector3 point)
    {
        Vector3 min = Min, max = Max;
        return new(
            Math.Clamp(point.X, min.X, max.X),
            Math.Clamp(point.Y, min.Y, max.Y),
            Math.Clamp(point.Z, min.Z, max.Z));
    }

    public readonly bool Equals(Bounds3D other) =>
        Center.Equals(other.Center) && Extents.Equals(other.Extents);

    public override readonly bool Equals(object? obj) => obj is Bounds3D other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(Center, Extents);
}
