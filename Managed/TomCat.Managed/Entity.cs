using TomCat.Interop;

namespace TomCat;

/// <summary>
/// A stable proxy for an entity owned by the current scene runtime.
/// The native ABI continues to use <see cref="NativeEntityHandleV1"/>; this
/// reference type only makes chained property setters behave naturally in C#.
/// </summary>
public sealed class Entity : IEquatable<Entity>
{
    internal Entity(ulong sceneSessionId, ulong id, ulong runtimeGeneration)
    {
        SceneSessionId = sceneSessionId;
        Id = id;
        RuntimeGeneration = runtimeGeneration;
    }

    public ulong SceneSessionId { get; }
    public ulong Id { get; }
    public ulong RuntimeGeneration { get; }
    public bool IsValid => Id != 0 && NativeBridge.EntityIsAlive(this);

    public string Name
    {
        get => NativeBridge.GetEntityName(this);
        set => NativeBridge.SetEntityName(this, value);
    }

    public string Tag
    {
        get => NativeBridge.GetEntityTag(this);
        set => NativeBridge.SetEntityTag(this, value);
    }

    public uint Layer
    {
        get => NativeBridge.GetEntityLayer(this);
        set => NativeBridge.SetEntityLayer(this, value);
    }

	/// <summary>The direct parent. Assignment is committed after the current callback.</summary>
	public Entity? Parent
	{
		get => NativeBridge.GetParent(this);
		set => NativeBridge.SetParent(this, value);
	}

	public IReadOnlyList<Entity> Children => NativeBridge.GetChildren(this);

	public bool ActiveSelf
	{
		get => NativeBridge.GetActiveSelf(this);
		set => NativeBridge.SetActiveSelf(this, value);
	}

	/// <summary>
	/// Whether this Entity and every projected parent are active. Deferred
	/// ActiveSelf and Parent writes are visible immediately inside the current
	/// callback batch; lifecycle dispatch still converges from native committed
	/// state after the batch commits.
	/// </summary>
	public bool ActiveInHierarchy
	{
		get
		{
			var visited = new HashSet<Entity>();
			Entity? current = this;
			while (current is not null)
			{
				if (!visited.Add(current) || !current.ActiveSelf)
					return false;
				current = current.Parent;
			}
			return true;
		}
	}

	public void Destroy()
	{
		NativeBridge.DestroyEntity(this);
		ScriptExecutionContext.NotifyEntityDestroyed(this);
	}

    public T GetComponent<T>() where T : class
    {
        if (TryGetComponent(out T component))
            return component;
        if (typeof(T).IsAssignableTo(typeof(MonoBehaviour)) || typeof(T).IsInterface)
            throw new TomCatException($"Entity {Id} does not have script {typeof(T).Name} attached.");
        throw new TomCatException($"Entity {Id} does not have component {typeof(T).Name}.");
    }

    public bool TryGetComponent<T>(out T component) where T : class
    {
        Type targetType = typeof(T);
        if (targetType.IsAssignableTo(typeof(MonoBehaviour)))
        {
            MonoBehaviour? behaviour = ScriptComponents.FindOnEntity(this, targetType);
            component = behaviour is null ? null! : (T)(object)behaviour;
            return behaviour is not null;
        }
        if (targetType.IsInterface)
        {
            MonoBehaviour? behaviour = ScriptComponents.FindOnEntity(this, targetType);
            if (behaviour is not null)
            {
                component = (T)(object)behaviour;
                return true;
            }
            component = null!;
            return false;
        }
        if (ComponentProxyRuntime.TryGetRegisteredTypeId(targetType, out ulong typeId)
            && HasComponentWithLegacyUnifiedMatch(targetType, typeId))
        {
            component = (T)(object)ComponentProxyRuntime.Create(targetType, this);
            return true;
        }
        component = null!;
        return false;
    }

    public bool HasComponent<T>() where T : class
    {
        Type targetType = typeof(T);
        if (targetType.IsAssignableTo(typeof(MonoBehaviour)) || targetType.IsInterface)
            return ScriptComponents.FindOnEntity(this, targetType) is not null;
        if (ComponentProxyRuntime.TryGetRegisteredTypeId(targetType, out ulong typeId))
            return HasComponentWithLegacyUnifiedMatch(targetType, typeId);
        throw new TomCatException($"{targetType.FullName} is not a registered component proxy.");
    }

    private static bool IsLegacyUnifiedAnimationOrParticleType(Type targetType) =>
        targetType == typeof(Animator3D) || targetType == typeof(SpriteAnimator)
        || targetType == typeof(ParticleSystem3D) || targetType == typeof(ParticleSystem2D);

    private bool HasComponentWithLegacyUnifiedMatch(Type targetType, ulong typeId)
    {
        if (NativeBridge.HasRegisteredComponent(this, typeId))
            return true;
        if (!NativeBridge.HasUnifiedAnimationParticleCapability || !IsLegacyUnifiedAnimationOrParticleType(targetType))
            return false;
        if (targetType == typeof(Animator3D) && NativeBridge.HasRegisteredComponent(this, Animator.RegisteredTypeId))
            return new Animator(this).BindingKind == AnimatorTargetKind.Skeletal;
        if (targetType == typeof(SpriteAnimator) && NativeBridge.HasRegisteredComponent(this, Animator.RegisteredTypeId))
            return new Animator(this).BindingKind == AnimatorTargetKind.Sprite;
        if (targetType == typeof(ParticleSystem3D) && NativeBridge.HasRegisteredComponent(this, ParticleSystem.RegisteredTypeId))
            return new ParticleSystem(this).Dimension == ParticleDimension.XYZ;
        if (targetType == typeof(ParticleSystem2D) && NativeBridge.HasRegisteredComponent(this, ParticleSystem.RegisteredTypeId))
            return new ParticleSystem(this).Dimension == ParticleDimension.XY;
        return false;
    }

    /// <summary>Every matching script, interface implementation, or built-in component on this entity.</summary>
    public T[] GetComponents<T>() where T : class
    {
        var results = new List<T>();
        AppendComponents(results);
        return results.ToArray();
    }

    /// <summary>First matching component on this entity or any descendant in depth-first order.</summary>
    public T? GetComponentInChildren<T>(bool includeInactive = false) where T : class
    {
        if (!includeInactive && !ActiveInHierarchy)
            return null;
        if (TryGetComponent(out T own))
            return own;
        foreach (Entity child in Children)
        {
            if (!includeInactive && !child.ActiveSelf)
                continue;
            T? found = child.GetComponentInChildren<T>(includeInactive);
            if (found is not null)
                return found;
        }
        return null;
    }

    /// <summary>Every matching component on this entity and all descendants in depth-first order.</summary>
    public T[] GetComponentsInChildren<T>(bool includeInactive = false) where T : class
    {
        var results = new List<T>();
        CollectComponentsInChildren(this, includeInactive, results);
        return results.ToArray();
    }

    /// <summary>First matching component on this entity or any ancestor walking toward the root.</summary>
    public T? GetComponentInParent<T>(bool includeInactive = false) where T : class
    {
        var visited = new HashSet<Entity>();
        for (Entity? cursor = this; cursor is not null && visited.Add(cursor); cursor = cursor.Parent)
        {
            if (!includeInactive && !cursor.ActiveInHierarchy)
                continue;
            if (cursor.TryGetComponent(out T component))
                return component;
        }
        return null;
    }

    /// <summary>Every matching component on this entity and its ancestors.</summary>
    public T[] GetComponentsInParent<T>(bool includeInactive = false) where T : class
    {
        var results = new List<T>();
        var visited = new HashSet<Entity>();
        for (Entity? cursor = this; cursor is not null && visited.Add(cursor); cursor = cursor.Parent)
        {
            if (!includeInactive && !cursor.ActiveInHierarchy)
                continue;
            cursor.AppendComponents(results);
        }
        return results.ToArray();
    }

    private void AppendComponents<T>(List<T> results) where T : class
    {
        Type targetType = typeof(T);
        if (targetType.IsAssignableTo(typeof(MonoBehaviour)) || targetType.IsInterface)
        {
            foreach (MonoBehaviour behaviour in ScriptComponents.FindAllOnEntity(this, targetType))
                results.Add((T)(object)behaviour);
            return;
        }
        if (TryGetComponent(out T component))
            results.Add(component);
    }

    private static void CollectComponentsInChildren<T>(Entity current, bool includeInactive,
        List<T> results) where T : class
    {
        if (!includeInactive && !current.ActiveInHierarchy)
            return;
        current.AppendComponents(results);
        foreach (Entity child in current.Children)
        {
            if (!includeInactive && !child.ActiveSelf)
                continue;
            CollectComponentsInChildren(child, includeInactive, results);
        }
    }

    public T AddComponent<T>() where T : class, IEntityComponent
    {
		if (typeof(T).IsAssignableTo(typeof(MonoBehaviour)))
		{
			NativeBridge.AbortDeferredCommandBatch(this,
				$"{typeof(T).FullName} is a script class; scripts are attached in the "
				+ "Inspector or instantiated with the prefab that carries them");
			throw new TomCatException(
				$"{typeof(T).FullName} is a script class and cannot be added as a "
				+ "runtime component; attach it in the Inspector.");
		}
		if (!ComponentProxy<T>.TryGetRegisteredTypeId(out ulong typeId))
		{
			NativeBridge.AbortDeferredCommandBatch(this,
				$"{typeof(T).FullName} is not a registered component proxy");
			throw new TomCatException(
				$"{typeof(T).FullName} is not a registered component proxy.");
		}
		// Prevent creating a duplicate legacy runtime when a compatible unified component already exists.
		if (IsLegacyUnifiedAnimationOrParticleType(typeof(T))
			&& NativeBridge.HasUnifiedAnimationParticleCapability
			&& !NativeBridge.HasRegisteredComponent(this, typeId)
			&& HasComponentWithLegacyUnifiedMatch(typeof(T), typeId))
		{
			return ComponentProxy<T>.Create(this);
		}
		NativeBridge.AddRegisteredComponent(this, typeId);
		try
		{
			return ComponentProxy<T>.Create(this);
		}
		catch
		{
			NativeBridge.AbortDeferredCommandBatch(this,
				$"{typeof(T).FullName} could not create its component proxy");
			throw;
		}
    }

    public void RemoveComponent<T>() where T : class, IEntityComponent
	{
		if (typeof(T).IsAssignableTo(typeof(MonoBehaviour)))
		{
			NativeBridge.AbortDeferredCommandBatch(this,
				$"{typeof(T).FullName} is a script class; remove the behaviour with "
				+ "RemoveFromEntity() instead of RemoveComponent");
			throw new TomCatException(
				$"{typeof(T).FullName} is a script class; call RemoveFromEntity() on "
				+ "the behaviour instance instead.");
		}
		if (ComponentProxy<T>.TryGetRegisteredTypeId(out ulong typeId))
		{
			if (IsLegacyUnifiedAnimationOrParticleType(typeof(T))
				&& NativeBridge.HasUnifiedAnimationParticleCapability
				&& !NativeBridge.HasRegisteredComponent(this, typeId)
				&& HasComponentWithLegacyUnifiedMatch(typeof(T), typeId))
			{
				ulong unifiedId = (typeof(T) == typeof(Animator3D) || typeof(T) == typeof(SpriteAnimator))
					? Animator.RegisteredTypeId : ParticleSystem.RegisteredTypeId;
				NativeBridge.RemoveRegisteredComponent(this, unifiedId);
				return;
			}
			NativeBridge.RemoveRegisteredComponent(this, typeId);
			return;
		}
		NativeBridge.AbortDeferredCommandBatch(this,
			$"{typeof(T).FullName} is not a registered component proxy");
		throw new TomCatException(
			$"{typeof(T).FullName} is not a registered component proxy.");
	}

    public bool Equals(Entity? other) => other is not null &&
        SceneSessionId == other.SceneSessionId && Id == other.Id &&
        RuntimeGeneration == other.RuntimeGeneration;
    public override bool Equals(object? obj) => obj is Entity other && Equals(other);
    public override int GetHashCode() => HashCode.Combine(SceneSessionId, Id, RuntimeGeneration);
    public static bool operator ==(Entity? left, Entity? right) =>
        ReferenceEquals(left, right) || (left is not null && left.Equals(right));
    public static bool operator !=(Entity? left, Entity? right) => !(left == right);
    public override string ToString() => $"Entity({Id}, session={SceneSessionId}, generation={RuntimeGeneration})";
}

public interface IEntityComponent
{
    Entity Entity { get; }
}

internal static class ComponentProxyRuntime
{
	internal static IEntityComponent Create(Type componentType, Entity entity)
	{
		if (GeneratedRegisteredComponentProxies.TryCreate(componentType, entity,
			out IEntityComponent registeredComponent))
			return registeredComponent;
		RegisteredComponentAttribute? attribute = componentType
			.GetCustomAttributes(typeof(RegisteredComponentAttribute), inherit: false)
			.OfType<RegisteredComponentAttribute>().SingleOrDefault();
		if (attribute is null)
			throw new TomCatException($"Unsupported component proxy {componentType.FullName}.");
		var constructor = componentType.GetConstructor(
			System.Reflection.BindingFlags.Instance |
			System.Reflection.BindingFlags.Public |
			System.Reflection.BindingFlags.NonPublic,
			binder: null, types: new[] { typeof(Entity) }, modifiers: null);
		if (constructor is null)
			throw new TomCatException($"Registered component proxy {componentType.FullName} must declare a constructor accepting Entity.");
		return (IEntityComponent)constructor.Invoke(new object[] { entity });
	}

	internal static bool TryGetRegisteredTypeId(Type componentType, out ulong typeId)
	{
		if (GeneratedRegisteredComponentProxies.TryGetTypeId(componentType, out typeId))
			return true;
		RegisteredComponentAttribute? attribute = componentType
			.GetCustomAttributes(typeof(RegisteredComponentAttribute), inherit: false)
			.OfType<RegisteredComponentAttribute>().SingleOrDefault();
		typeId = attribute?.ComponentTypeId ?? 0;
		return typeId != 0;
	}
}

internal static class ComponentProxy<T> where T : class, IEntityComponent
{
	internal static T Create(Entity entity)
    {
		if (GeneratedRegisteredComponentProxies.TryCreate(entity,
			out T registeredComponent))
			return registeredComponent;
		// Do not cache reflection results: T may belong to the collectible Play
		// AssemblyLoadContext and a default-context static reference would pin it.
		if (GetExtensionAttribute() is null)
			throw new TomCatException($"Unsupported component proxy {typeof(T).FullName}.");
		var constructor = typeof(T).GetConstructor(
			System.Reflection.BindingFlags.Instance |
			System.Reflection.BindingFlags.Public |
			System.Reflection.BindingFlags.NonPublic,
			binder: null, types: new[] { typeof(Entity) }, modifiers: null);
		if (constructor is null)
			throw new TomCatException($"Registered component proxy {typeof(T).FullName} must declare a constructor accepting Entity.");
		return (T)constructor.Invoke(new object[] { entity });
    }

	internal static bool TryGetRegisteredTypeId(out ulong typeId)
	{
		return GeneratedRegisteredComponentProxies.TryGetTypeId<T>(out typeId)
			|| TryGetExtensionTypeId(out typeId);
	}

	internal static ulong GetRegisteredTypeId(string operation)
	{
		if (TryGetRegisteredTypeId(out ulong typeId))
			return typeId;
		throw new TomCatException($"{operation} is not backed by a registered component type.");
	}

	private static RegisteredComponentAttribute? GetExtensionAttribute() =>
		typeof(T).GetCustomAttributes(typeof(RegisteredComponentAttribute), inherit: false)
			.OfType<RegisteredComponentAttribute>().SingleOrDefault();

	private static bool TryGetExtensionTypeId(out ulong typeId)
	{
		RegisteredComponentAttribute? attribute = GetExtensionAttribute();
		typeId = attribute?.ComponentTypeId ?? 0;
		return typeId != 0;
	}
}

public sealed unsafe class Transform : IEntityComponent
{
    internal Transform(Entity entity) => Entity = entity;
    public GameObject gameObject => new(Entity);
    public Vector3 position { get => Position; set => Position = value; }
    public Vector3 localPosition { get => LocalPosition; set => LocalPosition = value; }
    public Vector3 localScale { get => LocalScale; set => LocalScale = value; }
    public Vector3 lossyScale => Scale;
    public Vector3 eulerAngles { get => RotationEuler * (180f / MathF.PI); set => RotationEuler = value * (MathF.PI / 180f); }
    public Vector3 localEulerAngles { get => LocalRotationEuler * (180f / MathF.PI); set => LocalRotationEuler = value * (MathF.PI / 180f); }
    public Quaternion Rotation { get => Quaternion.FromEulerRadians(RotationEuler); set => RotationEuler = value.ToEulerRadians(); }
    public Quaternion rotation { get => Rotation; set => Rotation = value; }
    public Quaternion LocalRotation { get => Quaternion.FromEulerRadians(LocalRotationEuler); set => LocalRotationEuler = value.ToEulerRadians(); }
    public Quaternion localRotation { get => LocalRotation; set => LocalRotation = value; }
    /// <summary>Unit local +Z axis in world space (TomCat camera/light forward convention).</summary>
    public Vector3 Forward => (Rotation * Vector3.forward).Normalized;
    public Vector3 forward { get => Forward; set => Rotation = Quaternion.LookRotation(value); }
    public Vector3 Right => (Rotation * Vector3.right).Normalized;
    public Vector3 right { get => Right; set => Rotation = Quaternion.FromToRotation(Vector3.right, value); }
    public Vector3 Up => (Rotation * Vector3.up).Normalized;
    public Vector3 up { get => Up; set => Rotation = Quaternion.FromToRotation(Vector3.up, value); }
    public Transform? Parent
    {
        get => Entity.Parent?.GetComponent<Transform>();
        set => Entity.Parent = value?.Entity;
    }
    public Transform? parent { get => Parent; set => Parent = value; }
    public int childCount => Entity.Children.Count;
    public Transform GetChild(int index) => Entity.Children[index].GetComponent<Transform>();

    public void LookAt(Vector3 worldPosition, Vector3? worldUp = null)
    {
        Vector3 dir = worldPosition - Position;
        if (dir.LengthSquared > 1e-12f)
            Rotation = Quaternion.LookRotation(dir, worldUp);
    }

    public void LookAt(Transform target, Vector3? worldUp = null)
    {
        ArgumentNullException.ThrowIfNull(target);
        LookAt(target.Position, worldUp);
    }

    public void Rotate(Vector3 eulerDegrees, bool worldSpace = false)
    {
        Quaternion delta = Quaternion.Euler(eulerDegrees);
        if (worldSpace)
            Rotation = delta * Rotation;
        else
            LocalRotation = LocalRotation * delta;
    }

    public void Rotate(Vector3 axis, float angleDegrees, bool worldSpace = false)
    {
        Quaternion delta = Quaternion.AngleAxis(angleDegrees, axis);
        if (worldSpace)
            Rotation = delta * Rotation;
        else
            LocalRotation = LocalRotation * delta;
    }

    public void Translate(Vector3 translation, bool worldSpace = false)
    {
        Position = worldSpace ? Position + translation : Position + (Rotation * translation);
    }

    public Vector3 TransformPoint(Vector3 localPoint) => WorldMatrix.MultiplyPoint(localPoint);
    public Vector3 TransformDirection(Vector3 localDirection) => Rotation * localDirection;
    public Vector3 InverseTransformDirection(Vector3 worldDirection) => Quaternion.Inverse(Rotation) * worldDirection;

    public Vector3 InverseTransformPoint(Vector3 worldPoint)
    {
        Vector3 offset = worldPoint - Position;
        Vector3 unrotated = Quaternion.Inverse(Rotation) * offset;
        Vector3 s = Scale;
        return new(
            MathF.Abs(s.X) > 1e-6f ? unrotated.X / s.X : 0.0f,
            MathF.Abs(s.Y) > 1e-6f ? unrotated.Y / s.Y : 0.0f,
            MathF.Abs(s.Z) > 1e-6f ? unrotated.Z / s.Z : 0.0f);
    }

    public Entity Entity { get; }

    public Vector3 Position
    {
        get => NativeBridge.GetTransformVector(Entity, NativeBridge.TransformGetPosition, "Transform.Position");
        set => NativeBridge.SetTransformVector(Entity, value, NativeBridge.TransformSetPosition, "Transform.Position");
    }

    public Vector3 RotationEuler
    {
        get => NativeBridge.GetTransformVector(Entity, NativeBridge.TransformGetRotationEuler, "Transform.RotationEuler");
        set => NativeBridge.SetTransformVector(Entity, value, NativeBridge.TransformSetRotationEuler, "Transform.RotationEuler");
    }

    public Vector3 Scale
    {
        get => NativeBridge.GetTransformVector(Entity, NativeBridge.TransformGetScale, "Transform.Scale");
        set => NativeBridge.SetTransformVector(Entity, value, NativeBridge.TransformSetScale, "Transform.Scale");
    }

    public Matrix4 WorldMatrix => NativeBridge.GetWorldMatrix(Entity);

	public Vector3 LocalPosition
	{
		get => NativeBridge.GetTransformVector(Entity, NativeBridge.TransformGetLocalPosition,
			"Transform.LocalPosition");
		set => NativeBridge.SetTransformVector(Entity, value, NativeBridge.TransformSetLocalPosition,
			"Transform.LocalPosition");
	}

	public Vector3 LocalRotationEuler
	{
		get => NativeBridge.GetTransformVector(Entity,
			NativeBridge.TransformGetLocalRotationEuler, "Transform.LocalRotationEuler");
		set => NativeBridge.SetTransformVector(Entity, value,
			NativeBridge.TransformSetLocalRotationEuler, "Transform.LocalRotationEuler");
	}

	public Vector3 LocalScale
	{
		get => NativeBridge.GetTransformVector(Entity, NativeBridge.TransformGetLocalScale,
			"Transform.LocalScale");
		set => NativeBridge.SetTransformVector(Entity, value, NativeBridge.TransformSetLocalScale,
			"Transform.LocalScale");
	}
}

public sealed unsafe partial class Rigidbody2D
{
    public Vector2 linearVelocity { get => LinearVelocity; set => LinearVelocity = value; }
    public Vector2 LinearVelocity
    {
        get => NativeBridge.GetRigidbodyVelocity(Entity);
        set => NativeBridge.SetRigidbodyVector(Entity, value, NativeBridge.RigidbodySetLinearVelocity,
            "Rigidbody2D.LinearVelocity");
    }

    public void ApplyForce(Vector2 force) => NativeBridge.SetRigidbodyVector(Entity, force,
        NativeBridge.RigidbodyApplyForce, "Rigidbody2D.ApplyForce");

    public void ApplyLinearImpulse(Vector2 impulse) => NativeBridge.SetRigidbodyVector(Entity, impulse,
        NativeBridge.RigidbodyApplyLinearImpulse, "Rigidbody2D.ApplyLinearImpulse");
}

public enum RigidbodyBodyType
{
	Static = 0,
	Dynamic = 1,
	Kinematic = 2
}

public sealed partial class DistanceJoint2D
{
	public Entity? ConnectedEntity
	{
		get
		{
			ulong id = NativeBridge.GetRegisteredUInt64(Entity, RegisteredTypeId, 601, "DistanceJoint2D.ConnectedEntity");
			return id == 0 ? null : new Entity(Entity.SceneSessionId, id, Entity.RuntimeGeneration);
		}
		set
		{
			if (value is not null && (value.SceneSessionId != Entity.SceneSessionId
				|| value.RuntimeGeneration != Entity.RuntimeGeneration))
			{
				const string reason =
					"DistanceJoint2D.ConnectedEntity must belong to the same scene runtime";
				NativeBridge.AbortDeferredCommandBatch(Entity, reason);
				throw new ArgumentException(
					"ConnectedEntity must belong to the same scene runtime.", nameof(value));
			}
			NativeBridge.SetRegisteredUInt64(Entity, RegisteredTypeId, 601, value?.Id ?? 0, "DistanceJoint2D.ConnectedEntity");
		}
	}
}

public sealed partial class RevoluteJoint2D
{
	/// <summary>Entity this hinge is connected to; null for no connection.</summary>
	public Entity? ConnectedEntity
	{
		get
		{
			ulong id = NativeBridge.GetRegisteredUInt64(Entity, RegisteredTypeId, 1801, "RevoluteJoint2D.ConnectedEntity");
			return id == 0 ? null : new Entity(Entity.SceneSessionId, id, Entity.RuntimeGeneration);
		}
		set
		{
			if (value is not null && (value.SceneSessionId != Entity.SceneSessionId
				|| value.RuntimeGeneration != Entity.RuntimeGeneration))
			{
				const string reason =
					"RevoluteJoint2D.ConnectedEntity must belong to the same scene runtime";
				NativeBridge.AbortDeferredCommandBatch(Entity, reason);
				throw new ArgumentException(
					"ConnectedEntity must belong to the same scene runtime.", nameof(value));
			}
			NativeBridge.SetRegisteredUInt64(Entity, RegisteredTypeId, 1801, value?.Id ?? 0, "RevoluteJoint2D.ConnectedEntity");
		}
	}
}

public sealed partial class WeldJoint2D
{
	/// <summary>Entity this weld is connected to; null for no connection.</summary>
	public Entity? ConnectedEntity
	{
		get
		{
			ulong id = NativeBridge.GetRegisteredUInt64(Entity, RegisteredTypeId, 1901, "WeldJoint2D.ConnectedEntity");
			return id == 0 ? null : new Entity(Entity.SceneSessionId, id, Entity.RuntimeGeneration);
		}
		set
		{
			if (value is not null && (value.SceneSessionId != Entity.SceneSessionId
				|| value.RuntimeGeneration != Entity.RuntimeGeneration))
			{
				const string reason =
					"WeldJoint2D.ConnectedEntity must belong to the same scene runtime";
				NativeBridge.AbortDeferredCommandBatch(Entity, reason);
				throw new ArgumentException(
					"ConnectedEntity must belong to the same scene runtime.", nameof(value));
			}
			NativeBridge.SetRegisteredUInt64(Entity, RegisteredTypeId, 1901, value?.Id ?? 0, "WeldJoint2D.ConnectedEntity");
		}
	}
}

/// <summary>Controls the deterministic sprite animation attached to an entity.</summary>
public sealed partial class SpriteAnimator
{
	public bool IsPlaying => NativeBridge.GetGameplayBool(Entity,
		NativeComponentTypeV1.SpriteAnimator, 702, "SpriteAnimator.IsPlaying");

	public uint CurrentFrame => NativeBridge.GetGameplayUInt32(Entity,
		NativeComponentTypeV1.SpriteAnimator, 703, "SpriteAnimator.CurrentFrame");

	public string CurrentState => NativeBridge.SpriteAnimatorGetCurrentState(Entity);

	/// <summary>
	/// Starts a named clip. Returns false when the clip is missing or not playable.
	/// </summary>
	public bool Play(string clip, bool restart = true) =>
		NativeBridge.SpriteAnimatorPlay(Entity, clip, restart);

	/// <summary>Stops playback while preserving the currently displayed frame.</summary>
	public void Stop() => NativeBridge.SpriteAnimatorStop(Entity);

	public void SetBool(string parameter, bool value) =>
		NativeBridge.SpriteAnimatorSetBool(Entity, parameter, value);

	public void SetInt(string parameter, int value) =>
		NativeBridge.SpriteAnimatorSetInt(Entity, parameter, value);

	public void SetFloat(string parameter, float value) =>
		NativeBridge.SpriteAnimatorSetFloat(Entity, parameter, value);

	public void SetTrigger(string parameter) =>
		NativeBridge.SpriteAnimatorSetTrigger(Entity, parameter, reset: false);

	public void ResetTrigger(string parameter) =>
		NativeBridge.SpriteAnimatorSetTrigger(Entity, parameter, reset: true);
}

public enum CameraProjectionType
{
	Perspective = 0,
	Orthographic = 1
}

public readonly struct Collision2D(Entity self, Entity other)
{
    public Entity Self { get; } = self;
    public Entity Other { get; } = other;
}

public readonly struct Trigger2D(Entity self, Entity other)
{
    public Entity Self { get; } = self;
    public Entity Other { get; } = other;
}

public readonly struct RaycastHit2D(Entity entity, Vector2 point, Vector2 normal, float fraction,
    bool isTrigger, uint collisionLayer)
{
    public Entity Entity { get; } = entity;
    public Vector2 Point { get; } = point;
    public Vector2 Normal { get; } = normal;
    public float Fraction { get; } = fraction;
    public bool IsTrigger { get; } = isTrigger;
    public uint CollisionLayer { get; } = collisionLayer;
}

public readonly struct PhysicsQueryHit2D(Entity entity, bool isTrigger, uint collisionLayer)
{
    public Entity Entity { get; } = entity;
    public bool IsTrigger { get; } = isTrigger;
    public uint CollisionLayer { get; } = collisionLayer;
}
