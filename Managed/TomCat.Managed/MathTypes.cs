using System.Runtime.InteropServices;
using System.Text.Json.Serialization;

namespace TomCat;

[StructLayout(LayoutKind.Sequential)]
public struct Vector2 : IEquatable<Vector2>
{
    public float X;
    public float Y;

    public Vector2(float x, float y) => (X, Y) = (x, y);

    [JsonIgnore] public float x { readonly get => X; set => X = value; }
    [JsonIgnore] public float y { readonly get => Y; set => Y = value; }
    public static Vector2 zero => Zero;
    public static Vector2 one => One;
    public static Vector2 right => new(1, 0);
    public static Vector2 left => new(-1, 0);
    public static Vector2 up => new(0, 1);
    public static Vector2 down => new(0, -1);
    public static Vector2 Zero => default;
    public static Vector2 One => new(1.0f, 1.0f);
    public static Vector2 operator +(Vector2 left, Vector2 right) => new(left.X + right.X, left.Y + right.Y);
    public static Vector2 operator -(Vector2 left, Vector2 right) => new(left.X - right.X, left.Y - right.Y);
    public static Vector2 operator *(Vector2 value, float scalar) => new(value.X * scalar, value.Y * scalar);
    public static Vector2 operator *(float scalar, Vector2 value) => new(value.X * scalar, value.Y * scalar);
    /// <summary>Component-wise product.</summary>
    public static Vector2 operator *(Vector2 left, Vector2 right) => new(left.X * right.X, left.Y * right.Y);
    public static Vector2 operator /(Vector2 value, float scalar) => new(value.X / scalar, value.Y / scalar);
    /// <summary>Component-wise quotient.</summary>
    public static Vector2 operator /(Vector2 left, Vector2 right) => new(left.X / right.X, left.Y / right.Y);
    public static Vector2 operator -(Vector2 value) => new(-value.X, -value.Y);
    public static bool operator ==(Vector2 left, Vector2 right) => left.Equals(right);
    public static bool operator !=(Vector2 left, Vector2 right) => !left.Equals(right);
    [JsonIgnore] public readonly float Length => MathF.Sqrt(X * X + Y * Y);
    [JsonIgnore] public readonly float LengthSquared => X * X + Y * Y;
    /// <summary>Unit-length copy, or zero for a zero vector.</summary>
    [JsonIgnore] public readonly Vector2 Normalized => Length > 0.0f ? this / Length : default;
    public static float Dot(Vector2 left, Vector2 right) => left.X * right.X + left.Y * right.Y;
    public static float Distance(Vector2 left, Vector2 right) => (left - right).Length;
    public static Vector2 Lerp(Vector2 from, Vector2 to, float t) => from + (to - from) * t;
    /// <summary>Unity-style alias of <see cref="Length"/>.</summary>
    [JsonIgnore] public readonly float magnitude => Length;
    /// <summary>Unity-style alias of <see cref="LengthSquared"/>.</summary>
    [JsonIgnore] public readonly float sqrMagnitude => LengthSquared;
    /// <summary>Unity-style alias of <see cref="Normalized"/>.</summary>
    [JsonIgnore] public readonly Vector2 normalized => Normalized;
    /// <summary>Scales this vector to unit length in place; a zero vector stays zero.</summary>
    public void Normalize() => this = Normalized;
    /// <summary>Unit-length copy of <paramref name="value"/>, or zero for a zero vector.</summary>
    public static Vector2 Normalize(Vector2 value) => value.Normalized;
    public static float SqrDistance(Vector2 left, Vector2 right) => (left - right).LengthSquared;
    public static Vector2 LerpUnclamped(Vector2 from, Vector2 to, float t) => from + (to - from) * t;
    /// <summary>
    /// Moves <paramref name="current"/> toward <paramref name="target"/> by at most
    /// <paramref name="maxDistanceDelta"/> without overshooting. A negative delta moves away.
    /// </summary>
    public static Vector2 MoveTowards(Vector2 current, Vector2 target, float maxDistanceDelta)
    {
        Vector2 delta = target - current;
        float distance = delta.Length;
        if (distance <= maxDistanceDelta || distance == 0.0f)
            return target;
        return current + delta / distance * maxDistanceDelta;
    }
    /// <summary>Copy of <paramref name="value"/> whose length is at most <paramref name="maxLength"/>.</summary>
    public static Vector2 ClampMagnitude(Vector2 value, float maxLength)
    {
        float lengthSquared = value.LengthSquared;
        if (lengthSquared <= maxLength * maxLength)
            return value;
        return value / MathF.Sqrt(lengthSquared) * maxLength;
    }
    /// <summary>Unsigned angle between two vectors in degrees (0 to 180); zero if either is zero.</summary>
    public static float Angle(Vector2 from, Vector2 to)
    {
        float denominator = MathF.Sqrt(from.LengthSquared * to.LengthSquared);
        if (denominator <= 1e-15f)
            return 0.0f;
        float cosine = Math.Clamp(Dot(from, to) / denominator, -1.0f, 1.0f);
        return MathF.Acos(cosine) * (180.0f / MathF.PI);
    }
    public static Vector2 Min(Vector2 left, Vector2 right) => new(MathF.Min(left.X, right.X), MathF.Min(left.Y, right.Y));
    public static Vector2 Max(Vector2 left, Vector2 right) => new(MathF.Max(left.X, right.X), MathF.Max(left.Y, right.Y));
    /// <summary>The vector rotated 90 degrees counter-clockwise.</summary>
    public static Vector2 Perpendicular(Vector2 value) => new(-value.Y, value.X);
    /// <summary>Reflects <paramref name="direction"/> off a surface with unit normal <paramref name="normal"/>.</summary>
    public static Vector2 Reflect(Vector2 direction, Vector2 normal) => direction - 2.0f * Dot(direction, normal) * normal;
    public static float SignedAngle(Vector2 from, Vector2 to)
    {
        float unsignedAngle = Angle(from, to);
        float sign = MathF.Sign(from.X * to.Y - from.Y * to.X);
        return unsignedAngle * (sign == 0.0f ? 1.0f : sign);
    }
    public static Vector2 SmoothDamp(Vector2 current, Vector2 target, ref Vector2 currentVelocity,
        float smoothTime, float maxSpeed = float.PositiveInfinity, float deltaTime = -1.0f)
    {
        if (deltaTime < 0.0f) deltaTime = Time.deltaTime;
        float vx = currentVelocity.X, vy = currentVelocity.Y;
        float rx = Mathf.SmoothDamp(current.X, target.X, ref vx, smoothTime, maxSpeed, deltaTime);
        float ry = Mathf.SmoothDamp(current.Y, target.Y, ref vy, smoothTime, maxSpeed, deltaTime);
        currentVelocity = new(vx, vy);
        return new(rx, ry);
    }
    public readonly bool Equals(Vector2 other) => X.Equals(other.X) && Y.Equals(other.Y);
    public override readonly bool Equals(object? obj) => obj is Vector2 other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(X, Y);
    public override readonly string ToString() => $"({X}, {Y})";
}
[StructLayout(LayoutKind.Sequential)]
public struct Vector3 : IEquatable<Vector3>
{
    public float X;
    public float Y;
    public float Z;

    public Vector3(float x, float y, float z) => (X, Y, Z) = (x, y, z);

    [JsonIgnore] public float x { readonly get => X; set => X = value; }
    [JsonIgnore] public float y { readonly get => Y; set => Y = value; }
    [JsonIgnore] public float z { readonly get => Z; set => Z = value; }
    public static Vector3 zero => Zero;
    public static Vector3 one => One;
    public static Vector3 right => new(1, 0, 0);
    public static Vector3 left => new(-1, 0, 0);
    public static Vector3 up => new(0, 1, 0);
    public static Vector3 down => new(0, -1, 0);
    public static Vector3 forward => new(0, 0, 1);
    public static Vector3 back => new(0, 0, -1);
    public static Vector3 Zero => default;
    public static Vector3 One => new(1.0f, 1.0f, 1.0f);
    public static Vector3 operator +(Vector3 left, Vector3 right) => new(left.X + right.X, left.Y + right.Y, left.Z + right.Z);
    public static Vector3 operator -(Vector3 left, Vector3 right) => new(left.X - right.X, left.Y - right.Y, left.Z - right.Z);
    public static Vector3 operator *(Vector3 value, float scalar) => new(value.X * scalar, value.Y * scalar, value.Z * scalar);
    public static Vector3 operator *(float scalar, Vector3 value) => new(value.X * scalar, value.Y * scalar, value.Z * scalar);
    /// <summary>Component-wise product.</summary>
    public static Vector3 operator *(Vector3 left, Vector3 right) => new(left.X * right.X, left.Y * right.Y, left.Z * right.Z);
    public static Vector3 operator /(Vector3 value, float scalar) => new(value.X / scalar, value.Y / scalar, value.Z / scalar);
    /// <summary>Component-wise quotient.</summary>
    public static Vector3 operator /(Vector3 left, Vector3 right) => new(left.X / right.X, left.Y / right.Y, left.Z / right.Z);
    public static Vector3 operator -(Vector3 value) => new(-value.X, -value.Y, -value.Z);
    public static bool operator ==(Vector3 left, Vector3 right) => left.Equals(right);
    public static bool operator !=(Vector3 left, Vector3 right) => !left.Equals(right);
    [JsonIgnore] public readonly float Length => MathF.Sqrt(X * X + Y * Y + Z * Z);
    [JsonIgnore] public readonly float LengthSquared => X * X + Y * Y + Z * Z;
    /// <summary>Unit-length copy, or zero for a zero vector.</summary>
    [JsonIgnore] public readonly Vector3 Normalized => Length > 0.0f ? this / Length : default;
    public static float Dot(Vector3 left, Vector3 right) => left.X * right.X + left.Y * right.Y + left.Z * right.Z;
    public static float Distance(Vector3 left, Vector3 right) => (left - right).Length;
    public static Vector3 Lerp(Vector3 from, Vector3 to, float t) => from + (to - from) * t;
    /// <summary>Unity-style alias of <see cref="Length"/>.</summary>
    [JsonIgnore] public readonly float magnitude => Length;
    /// <summary>Unity-style alias of <see cref="LengthSquared"/>.</summary>
    [JsonIgnore] public readonly float sqrMagnitude => LengthSquared;
    /// <summary>Unity-style alias of <see cref="Normalized"/>.</summary>
    [JsonIgnore] public readonly Vector3 normalized => Normalized;
    /// <summary>Scales this vector to unit length in place; a zero vector stays zero.</summary>
    public void Normalize() => this = Normalized;
    /// <summary>Unit-length copy of <paramref name="value"/>, or zero for a zero vector.</summary>
    public static Vector3 Normalize(Vector3 value) => value.Normalized;
    public static float SqrDistance(Vector3 left, Vector3 right) => (left - right).LengthSquared;
    public static Vector3 LerpUnclamped(Vector3 from, Vector3 to, float t) => from + (to - from) * t;
    /// <summary>
    /// Moves <paramref name="current"/> toward <paramref name="target"/> by at most
    /// <paramref name="maxDistanceDelta"/> without overshooting. A negative delta moves away.
    /// </summary>
    public static Vector3 MoveTowards(Vector3 current, Vector3 target, float maxDistanceDelta)
    {
        Vector3 delta = target - current;
        float distance = delta.Length;
        if (distance <= maxDistanceDelta || distance == 0.0f)
            return target;
        return current + delta / distance * maxDistanceDelta;
    }
    /// <summary>Copy of <paramref name="value"/> whose length is at most <paramref name="maxLength"/>.</summary>
    public static Vector3 ClampMagnitude(Vector3 value, float maxLength)
    {
        float lengthSquared = value.LengthSquared;
        if (lengthSquared <= maxLength * maxLength)
            return value;
        return value / MathF.Sqrt(lengthSquared) * maxLength;
    }
    /// <summary>Unsigned angle between two vectors in degrees (0 to 180); zero if either is zero.</summary>
    public static float Angle(Vector3 from, Vector3 to)
    {
        float denominator = MathF.Sqrt(from.LengthSquared * to.LengthSquared);
        if (denominator <= 1e-15f)
            return 0.0f;
        float cosine = Math.Clamp(Dot(from, to) / denominator, -1.0f, 1.0f);
        return MathF.Acos(cosine) * (180.0f / MathF.PI);
    }
    public static Vector3 Min(Vector3 left, Vector3 right) => new(MathF.Min(left.X, right.X), MathF.Min(left.Y, right.Y), MathF.Min(left.Z, right.Z));
    public static Vector3 Max(Vector3 left, Vector3 right) => new(MathF.Max(left.X, right.X), MathF.Max(left.Y, right.Y), MathF.Max(left.Z, right.Z));
    public static Vector3 Cross(Vector3 left, Vector3 right) => new(
        left.Y * right.Z - left.Z * right.Y,
        left.Z * right.X - left.X * right.Z,
        left.X * right.Y - left.Y * right.X);
    /// <summary>Projects <paramref name="value"/> onto <paramref name="onNormal"/>; zero if the normal is zero.</summary>
    public static Vector3 Project(Vector3 value, Vector3 onNormal)
    {
        float lengthSquared = onNormal.LengthSquared;
        return lengthSquared <= 1e-15f ? default : onNormal * (Dot(value, onNormal) / lengthSquared);
    }
    /// <summary>Reflects <paramref name="direction"/> off a surface with unit normal <paramref name="normal"/>.</summary>
    public static Vector3 Reflect(Vector3 direction, Vector3 normal) => direction - 2.0f * Dot(direction, normal) * normal;
    public static Vector3 ProjectOnPlane(Vector3 vector, Vector3 planeNormal) =>
        vector - Project(vector, planeNormal);
    public static float SignedAngle(Vector3 from, Vector3 to, Vector3 axis)
    {
        float unsignedAngle = Angle(from, to);
        Vector3 cross = Cross(from, to);
        float sign = Dot(axis, cross) < 0.0f ? -1.0f : 1.0f;
        return unsignedAngle * sign;
    }
    public static Vector3 SmoothDamp(Vector3 current, Vector3 target, ref Vector3 currentVelocity,
        float smoothTime, float maxSpeed = float.PositiveInfinity, float deltaTime = -1.0f)
    {
        if (deltaTime < 0.0f) deltaTime = Time.deltaTime;
        float vx = currentVelocity.X, vy = currentVelocity.Y, vz = currentVelocity.Z;
        float rx = Mathf.SmoothDamp(current.X, target.X, ref vx, smoothTime, maxSpeed, deltaTime);
        float ry = Mathf.SmoothDamp(current.Y, target.Y, ref vy, smoothTime, maxSpeed, deltaTime);
        float rz = Mathf.SmoothDamp(current.Z, target.Z, ref vz, smoothTime, maxSpeed, deltaTime);
        currentVelocity = new(vx, vy, vz);
        return new(rx, ry, rz);
    }
    public readonly bool Equals(Vector3 other) => X.Equals(other.X) && Y.Equals(other.Y) && Z.Equals(other.Z);
    public override readonly bool Equals(object? obj) => obj is Vector3 other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(X, Y, Z);
    public override readonly string ToString() => $"({X}, {Y}, {Z})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Vector4 : IEquatable<Vector4>
{
    public float X;
    public float Y;
    public float Z;
    public float W;

    public Vector4(float x, float y, float z, float w) => (X, Y, Z, W) = (x, y, z, w);

    [JsonIgnore] public float x { readonly get => X; set => X = value; }
    [JsonIgnore] public float y { readonly get => Y; set => Y = value; }
    [JsonIgnore] public float z { readonly get => Z; set => Z = value; }
    [JsonIgnore] public float w { readonly get => W; set => W = value; }
    public static Vector4 zero => Zero;
    public static Vector4 one => One;
    public static Vector4 Zero => default;
    public static Vector4 One => new(1.0f, 1.0f, 1.0f, 1.0f);
    public readonly bool Equals(Vector4 other) => X.Equals(other.X) && Y.Equals(other.Y) && Z.Equals(other.Z) && W.Equals(other.W);
    public override readonly bool Equals(object? obj) => obj is Vector4 other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(X, Y, Z, W);
    public override readonly string ToString() => $"({X}, {Y}, {Z}, {W})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Color : IEquatable<Color>
{
    public float R;
    public float G;
    public float B;
    public float A;

    public Color(float r, float g, float b, float a = 1.0f) => (R, G, B, A) = (r, g, b, a);

    [JsonIgnore] public float r { readonly get => R; set => R = value; }
    [JsonIgnore] public float g { readonly get => G; set => G = value; }
    [JsonIgnore] public float b { readonly get => B; set => B = value; }
    [JsonIgnore] public float a { readonly get => A; set => A = value; }
    public static Color white => White;
    public static Color black => Black;
    public static Color red => Red;
    public static Color green => Green;
    public static Color blue => Blue;
    public static Color yellow => Yellow;
    public static Color cyan => Cyan;
    public static Color magenta => Magenta;
    public static Color gray => Gray;
    public static Color clear => Clear;
    public static Color White => new(1.0f, 1.0f, 1.0f, 1.0f);
    public static Color Black => new(0.0f, 0.0f, 0.0f, 1.0f);
    public static Color Red => new(1.0f, 0.0f, 0.0f, 1.0f);
    public static Color Green => new(0.0f, 1.0f, 0.0f, 1.0f);
    public static Color Blue => new(0.0f, 0.0f, 1.0f, 1.0f);
    public static Color Yellow => new(1.0f, 0.92f, 0.016f, 1.0f);
    public static Color Cyan => new(0.0f, 1.0f, 1.0f, 1.0f);
    public static Color Magenta => new(1.0f, 0.0f, 1.0f, 1.0f);
    public static Color Gray => new(0.5f, 0.5f, 0.5f, 1.0f);
    public static Color Clear => new(0.0f, 0.0f, 0.0f, 0.0f);
    public static Color Lerp(Color a, Color b, float t) => LerpUnclamped(a, b, Math.Clamp(t, 0.0f, 1.0f));
    public static Color LerpUnclamped(Color a, Color b, float t) => new(
        a.R + (b.R - a.R) * t, a.G + (b.G - a.G) * t, a.B + (b.B - a.B) * t, a.A + (b.A - a.A) * t);
    public readonly bool Equals(Color other) => R.Equals(other.R) && G.Equals(other.G) && B.Equals(other.B) && A.Equals(other.A);
    public override readonly bool Equals(object? obj) => obj is Color other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(R, G, B, A);
    public override readonly string ToString() => $"({R}, {G}, {B}, {A})";
}

[StructLayout(LayoutKind.Sequential)]
public struct Matrix4 : IEquatable<Matrix4>
{
    public float M11, M12, M13, M14;
    public float M21, M22, M23, M24;
    public float M31, M32, M33, M34;
    public float M41, M42, M43, M44;

    public static Matrix4 Identity => new() { M11 = 1, M22 = 1, M33 = 1, M44 = 1 };

    /// <summary>Transforms a 3D point using GLM column-major layout (columns stored in M1x..M4x).</summary>
    public readonly Vector3 MultiplyPoint(Vector3 point) => new(
        M11 * point.X + M21 * point.Y + M31 * point.Z + M41,
        M12 * point.X + M22 * point.Y + M32 * point.Z + M42,
        M13 * point.X + M23 * point.Y + M33 * point.Z + M43);

    /// <summary>Transforms a 3D vector (ignores translation) using GLM column-major layout.</summary>
    public readonly Vector3 MultiplyVector(Vector3 vector) => new(
        M11 * vector.X + M21 * vector.Y + M31 * vector.Z,
        M12 * vector.X + M22 * vector.Y + M32 * vector.Z,
        M13 * vector.X + M23 * vector.Y + M33 * vector.Z);

    public static Matrix4 FromTRS(Vector3 translation, Quaternion rotation, Vector3 scale)
    {
        Vector3 rx = (rotation * Vector3.right) * scale.X;
        Vector3 ry = (rotation * Vector3.up) * scale.Y;
        Vector3 rz = (rotation * Vector3.forward) * scale.Z;
        return new Matrix4
        {
            M11 = rx.X, M12 = rx.Y, M13 = rx.Z, M14 = 0.0f,
            M21 = ry.X, M22 = ry.Y, M23 = ry.Z, M24 = 0.0f,
            M31 = rz.X, M32 = rz.Y, M33 = rz.Z, M34 = 0.0f,
            M41 = translation.X, M42 = translation.Y, M43 = translation.Z, M44 = 1.0f
        };
    }

    public readonly bool Equals(Matrix4 other) =>
        M11 == other.M11 && M12 == other.M12 && M13 == other.M13 && M14 == other.M14 &&
        M21 == other.M21 && M22 == other.M22 && M23 == other.M23 && M24 == other.M24 &&
        M31 == other.M31 && M32 == other.M32 && M33 == other.M33 && M34 == other.M34 &&
        M41 == other.M41 && M42 == other.M42 && M43 == other.M43 && M44 == other.M44;
    public override readonly bool Equals(object? obj) => obj is Matrix4 other && Equals(other);
    public override readonly int GetHashCode() => HashCode.Combine(
        HashCode.Combine(M11, M12, M13, M14), HashCode.Combine(M21, M22, M23, M24),
        HashCode.Combine(M31, M32, M33, M34), HashCode.Combine(M41, M42, M43, M44));
}
