namespace TomCat;

/// <summary>Engine sprites that every scripted package ships.</summary>
public static class BuiltInSprites
{
	/// <summary>White square, one world unit wide; tint it with SpriteRenderer.Color.</summary>
	public static AssetRef<Texture2DAsset> Square => new(0x54434D5350520002UL);
	/// <summary>White circle, one world unit wide.</summary>
	public static AssetRef<Texture2DAsset> Circle => new(0x54434D5350520001UL);
}

/// <summary>
/// World-space progress bar (health, build progress, cooldown) made of two
/// tinted <see cref="BuiltInSprites.Square"/> sprites parented to an entity,
/// so it follows the entity without any per-frame code. The bar inherits the
/// owner's rotation and scale; parent it to an unscaled child if that matters.
/// </summary>
public sealed class SpriteBar
{
	private readonly SpriteRenderer _background;
	private readonly SpriteRenderer _fill;
	private readonly Transform _fillTransform;
	private float _value = 1.0f;

	private SpriteBar(Entity root, SpriteRenderer background, SpriteRenderer fill, Vector2 size)
	{
		Root = root;
		_background = background;
		_fill = fill;
		_fillTransform = fill.Entity.GetComponent<Transform>();
		Size = size;
	}

	/// <summary>The bar's root entity, a child of the owner. Destroying the owner destroys the bar.</summary>
	public Entity Root { get; }

	/// <summary>Bar size in the owner's local units.</summary>
	public Vector2 Size { get; }

	/// <summary>
	/// Creates a bar above <paramref name="owner"/>.
	/// </summary>
	/// <param name="localOffset">Bar centre relative to the owner, e.g. (0, 0.8, 0).</param>
	/// <param name="orderInLayer">The background uses this order and the fill the next one.</param>
	public static SpriteBar Create(Entity owner, Vector2 size, Vector3 localOffset,
		Color fillColor, Color backgroundColor, int sortingLayer = 0, int orderInLayer = 100)
	{
		ArgumentNullException.ThrowIfNull(owner);
		if (!(size.X > 0.0f) || !(size.Y > 0.0f))
			throw new ArgumentOutOfRangeException(nameof(size), "SpriteBar size must be positive.");
		Entity root = World.CreateEntity("SpriteBar", default, owner);
		root.GetComponent<Transform>().LocalPosition = localOffset;
		SpriteRenderer background = CreateLayer(root, "Background", size, backgroundColor,
			sortingLayer, orderInLayer);
		SpriteRenderer fill = CreateLayer(root, "Fill", size, fillColor,
			sortingLayer, orderInLayer + 1);
		return new SpriteBar(root, background, fill, size);
	}

	/// <summary>Filled fraction, clamped to 0..1. The fill shrinks toward the left edge.</summary>
	public float Value
	{
		get => _value;
		set
		{
			float clamped = float.IsFinite(value) ? Math.Clamp(value, 0.0f, 1.0f) : 0.0f;
			if (clamped == _value)
				return;
			_value = clamped;
			ApplyValue();
		}
	}

	/// <summary>Sets <see cref="Value"/> from a current/maximum pair; a non-positive maximum empties the bar.</summary>
	public void SetValue(float current, float maximum) =>
		Value = maximum > 0.0f ? current / maximum : 0.0f;

	public Color FillColor { get => _fill.Color; set => _fill.Color = value; }
	public Color BackgroundColor { get => _background.Color; set => _background.Color = value; }

	/// <summary>Shows or hides the whole bar.</summary>
	public bool Visible { get => Root.ActiveSelf; set => Root.ActiveSelf = value; }

	private void ApplyValue()
	{
		_fill.Enabled = _value > 0.0f;
		float width = Size.X * _value;
		_fillTransform.LocalScale = new Vector3(MathF.Max(width, 1e-4f), Size.Y, 1.0f);
		// Keep the left edge fixed: the sprite is centred on its entity.
		_fillTransform.LocalPosition = new Vector3((width - Size.X) * 0.5f, 0.0f, 0.0f);
	}

	private static SpriteRenderer CreateLayer(Entity root, string name, Vector2 size,
		Color color, int sortingLayer, int orderInLayer)
	{
		Entity entity = World.CreateEntity(name, default, root);
		Transform transform = entity.GetComponent<Transform>();
		transform.LocalPosition = Vector3.Zero;
		transform.LocalScale = new Vector3(size.X, size.Y, 1.0f);
		SpriteRenderer sprite = entity.AddComponent<SpriteRenderer>();
		sprite.Sprite = BuiltInSprites.Square;
		sprite.Color = color;
		sprite.SortingLayer = sortingLayer;
		sprite.OrderInLayer = orderInLayer;
		return sprite;
	}
}
