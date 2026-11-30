namespace TomCat;

/// <summary>
/// Reuses entities instead of creating and destroying them every time, for
/// bullets, minions, hit effects and similar short-lived objects. Released
/// entities are deactivated (<see cref="Entity.ActiveSelf"/> = false) and kept;
/// <see cref="Get"/> reactivates one and moves it. Create the pool in a
/// behaviour's Start and keep it on that behaviour: entities belong to the
/// current scene, so a pool must not outlive it.
/// </summary>
public sealed class EntityPool
{
	private readonly Func<Entity> _create;
	private readonly Action<Entity>? _onGet;
	private readonly Action<Entity>? _onRelease;
	private readonly Stack<(Entity Entity, ulong CreatedFrame)> _inactive = new();
	private readonly Dictionary<Entity, ulong> _active = new();

	/// <param name="create">
	/// Builds one new entity, typically <see cref="World.CreateEntity"/> plus
	/// <see cref="Entity.AddComponent{T}"/> calls.
	/// </param>
	/// <param name="onGet">Runs after an entity is activated and moved, to reset per-use state.</param>
	/// <param name="onRelease">Runs before an entity is deactivated.</param>
	/// <param name="maxInactive">Released entities beyond this count are destroyed instead of kept.</param>
	public EntityPool(Func<Entity> create, Action<Entity>? onGet = null,
		Action<Entity>? onRelease = null, int maxInactive = 256)
	{
		ArgumentNullException.ThrowIfNull(create);
		ArgumentOutOfRangeException.ThrowIfNegative(maxInactive);
		_create = create;
		_onGet = onGet;
		_onRelease = onRelease;
		MaxInactive = maxInactive;
	}

	public int MaxInactive { get; }
	public int CountActive => _active.Count;
	public int CountInactive => _inactive.Count;

	/// <summary>Creates <paramref name="count"/> inactive entities up front, so the first waves do not allocate.</summary>
	public void Prewarm(int count)
	{
		ArgumentOutOfRangeException.ThrowIfNegative(count);
		for (int index = 0; index < count && _inactive.Count < MaxInactive; ++index)
		{
			Entity entity = CreateOne();
			entity.ActiveSelf = false;
			_inactive.Push((entity, Time.FrameCount));
		}
	}

	/// <summary>Activates a pooled entity (or creates one) at <paramref name="worldPosition"/>.</summary>
	public Entity Get(Vector3 worldPosition)
	{
		Entity? entity = null;
		ulong createdFrame = 0;
		while (_inactive.Count != 0)
		{
			(Entity candidate, ulong frame) = _inactive.Pop();
			// An entity created this frame is not committed yet, so IsValid is
			// still false; anything older that is invalid was destroyed elsewhere.
			if (frame == Time.FrameCount || candidate.IsValid)
			{
				entity = candidate;
				createdFrame = frame;
				break;
			}
		}
		if (entity is null)
		{
			entity = CreateOne();
			createdFrame = Time.FrameCount;
		}
		entity.ActiveSelf = true;
		entity.GetComponent<Transform>().Position = worldPosition;
		_active[entity] = createdFrame;
		_onGet?.Invoke(entity);
		return entity;
	}

	/// <summary>
	/// Returns <paramref name="entity"/> to the pool. Returns false, and changes
	/// nothing, when the entity is not currently taken from this pool.
	/// </summary>
	public bool Release(Entity entity)
	{
		ArgumentNullException.ThrowIfNull(entity);
		if (!_active.Remove(entity, out ulong createdFrame))
			return false;
		_onRelease?.Invoke(entity);
		if (_inactive.Count >= MaxInactive)
		{
			entity.Destroy();
			return true;
		}
		entity.ActiveSelf = false;
		_inactive.Push((entity, createdFrame));
		return true;
	}

	/// <summary>Releases every entity currently taken from this pool.</summary>
	public void ReleaseAll()
	{
		foreach (Entity entity in _active.Keys.ToArray())
			Release(entity);
	}

	/// <summary>Destroys every entity the pool owns, active or inactive.</summary>
	public void Clear()
	{
		foreach (Entity entity in _active.Keys)
			DestroyIfLive(entity);
		foreach ((Entity entity, _) in _inactive)
			DestroyIfLive(entity);
		_active.Clear();
		_inactive.Clear();
	}

	private Entity CreateOne() => _create()
		?? throw new TomCatException("EntityPool factory returned null.");

	private static void DestroyIfLive(Entity entity)
	{
		if (entity.IsValid)
			entity.Destroy();
	}
}
