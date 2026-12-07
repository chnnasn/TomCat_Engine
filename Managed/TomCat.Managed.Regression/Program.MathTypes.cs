namespace TomCat.Managed.Regression;

internal static partial class Program
{
	private static void VerifyVectorMath()
	{
		static bool Near(float expected, float actual) => MathF.Abs(expected - actual) <= 1e-5f;

		var direction = new Vector3(3.0f, 0.0f, 4.0f);
		direction.Normalize();
		Check(Near(0.6f, direction.X) && Near(0.8f, direction.Z) && Near(1.0f, direction.magnitude),
			"Vector3.Normalize() did not normalize in place");
		Vector3 zero = Vector3.Zero;
		zero.Normalize();
		Check(zero == Vector3.Zero && Vector3.Normalize(Vector3.Zero) == Vector3.Zero,
			"normalizing a zero Vector3 must stay zero");

		Vector3 step = Vector3.MoveTowards(Vector3.Zero, new Vector3(10.0f, 0.0f, 0.0f), 2.5f);
		Check(Near(2.5f, step.X) && Near(0.0f, step.Y), "Vector3.MoveTowards partial step");
		Vector3 arrive = Vector3.MoveTowards(new Vector3(9.0f, 0.0f, 0.0f), new Vector3(10.0f, 0.0f, 0.0f), 5.0f);
		Check(arrive == new Vector3(10.0f, 0.0f, 0.0f), "Vector3.MoveTowards must not overshoot");
		Vector2 step2 = Vector2.MoveTowards(Vector2.Zero, new Vector2(0.0f, 4.0f), 1.0f);
		Check(Near(1.0f, step2.Y) && Near(0.0f, step2.X), "Vector2.MoveTowards partial step");

		Vector2 clamped = Vector2.ClampMagnitude(new Vector2(6.0f, 8.0f), 5.0f);
		Check(Near(3.0f, clamped.X) && Near(4.0f, clamped.Y), "Vector2.ClampMagnitude");
		Check(Near(90.0f, Vector3.Angle(Vector3.right, Vector3.up))
			&& Near(0.0f, Vector2.Angle(Vector2.zero, Vector2.up)), "Vector Angle");
		Check(Vector3.Cross(Vector3.right, Vector3.up) == Vector3.forward, "Vector3.Cross");
		Check(Vector2.Perpendicular(Vector2.right) == Vector2.up, "Vector2.Perpendicular");
		Vector3 projected = Vector3.Project(new Vector3(2.0f, 3.0f, 0.0f), new Vector3(5.0f, 0.0f, 0.0f));
		Check(Near(2.0f, projected.X) && Near(0.0f, projected.Y), "Vector3.Project");
		Check(Near(25.0f, Vector2.SqrDistance(Vector2.zero, new Vector2(3.0f, 4.0f))), "Vector2.SqrDistance");
		Check(Near(90.0f, Vector2.SignedAngle(Vector2.right, Vector2.up)), "Vector2.SignedAngle");
		Check(Near(-90.0f, Vector3.SignedAngle(Vector3.right, Vector3.forward, Vector3.up)), "Vector3.SignedAngle");
		Vector3 onPlane = Vector3.ProjectOnPlane(new Vector3(3.0f, 7.0f, -2.0f), Vector3.up);
		Check(Near(3.0f, onPlane.X) && Near(0.0f, onPlane.Y) && Near(-2.0f, onPlane.Z), "Vector3.ProjectOnPlane");

		// Quaternion Euler/LookRotation/Slerp/Matrix4 TRS checks
		Quaternion q90Y = Quaternion.Euler(0.0f, 90.0f, 0.0f);
		Vector3 rotated = q90Y * Vector3.forward;
		Check(Near(1.0f, rotated.X) && Near(0.0f, rotated.Y) && Near(0.0f, rotated.Z), "Quaternion 90Y * forward");
		Vector3 backEuler = q90Y.EulerAngles;
		Check(MathF.Abs(backEuler.Y - 90.0f) <= 1e-3f, "Quaternion Euler roundtrip");
		Quaternion lookRight = Quaternion.LookRotation(Vector3.right, Vector3.up);
		Vector3 lookFwd = lookRight * Vector3.forward;
		Check(Near(1.0f, lookFwd.X) && Near(0.0f, lookFwd.Y) && Near(0.0f, lookFwd.Z), "Quaternion.LookRotation");
		Quaternion halfTurn = Quaternion.Slerp(Quaternion.Identity, q90Y, 0.5f);
		Check(MathF.Abs(Quaternion.Angle(Quaternion.Identity, halfTurn) - 45.0f) <= 1e-3f, "Quaternion.Slerp/Angle");
		Check(default(Quaternion) == default(Quaternion), "default(Quaternion) reflexivity");
		Check(q90Y == new Quaternion(-q90Y.X, -q90Y.Y, -q90Y.Z, -q90Y.W), "Quaternion antipodal equality");
		Check(new Quaternion(10.0f, 0.0f, 0.0f, 0.0f) != new Quaternion(1.0f, 1.0f, 1.0f, 1.0f), "Quaternion non-unit inequality");
		Matrix4 trs = Matrix4.FromTRS(new Vector3(1.0f, 2.0f, 3.0f), q90Y, new Vector3(2.0f, 2.0f, 2.0f));
		Vector3 transformed = trs.MultiplyPoint(Vector3.forward);
		Check(Near(3.0f, transformed.X) && Near(2.0f, transformed.Y) && Near(3.0f, transformed.Z), "Matrix4.FromTRS/MultiplyPoint");

		// Plane3D & Bounds3D
		Plane3D ground = new(Vector3.up, 0.0f);
		Check(ground.Raycast(new Ray3D(new Vector3(0.0f, 5.0f, 0.0f), new Vector3(0.0f, -1.0f, 0.0f)), out float enter) && Near(5.0f, enter),
			"Plane3D.Raycast hit");
		Bounds3D bounds = new(new Vector3(0.0f, 1.0f, 0.0f), new Vector3(2.0f, 2.0f, 2.0f));
		Check(bounds.Contains(new Vector3(0.5f, 1.5f, -0.5f)) && !bounds.Contains(new Vector3(2.0f, 1.0f, 0.0f)), "Bounds3D.Contains");

		// Mathf & LayerMask
		Check(Near(0.5f, Mathf.InverseLerp(10.0f, 20.0f, 15.0f)), "Mathf.InverseLerp");
		Check(Near(10.0f, Mathf.DeltaAngle(355.0f, 5.0f)), "Mathf.DeltaAngle");
		LayerMask mask = LayerMask.Nothing.WithLayer(1).WithLayer(3);
		Check(mask.Contains(1) && mask.Contains(3) && !mask.Contains(2), "LayerMask bits");

		// AnimationCurve & Gradient
		AnimationCurve curve = AnimationCurve.Linear(0.0f, 0.0f, 1.0f, 10.0f);
		Check(Near(5.0f, curve.Evaluate(0.5f)), "AnimationCurve.Evaluate");
		Gradient grad = new();
		grad.SetKeys([new GradientColorKey(Color.Black, 0.0f), new GradientColorKey(Color.White, 1.0f)],
			[new GradientAlphaKey(0.0f, 0.0f), new GradientAlphaKey(1.0f, 1.0f)]);
		Color mid = grad.Evaluate(0.5f);
		Check(Near(0.5f, mid.R) && Near(0.5f, mid.A), "Gradient.Evaluate");

		// ScriptableObject JSON round-trip (including Vector2/Vector3/Quaternion/Color/LayerMask/AssetRef)
		string tempDataPath = Path.Combine(Path.GetTempPath(), $"tc_so_test_{Guid.NewGuid():N}.tcdata");
		try
		{
			var authored = ScriptableObject.CreateInstance<SampleWeaponData>();
			authored.Name = "GhostBlade";
			authored.Damage = 42.5f;
			authored.Offset = new Vector3(1.0f, 2.0f, 3.0f);
			authored.Rotation = q90Y;
			authored.Tint = Color.Cyan;
			authored.HitMask = mask;
			authored.Icon = new AssetRef<Texture2DAsset>(12345UL);
			authored.Falloff = curve;
			authored.Save(tempDataPath);
			var loaded = ScriptableObject.Load<SampleWeaponData>(tempDataPath);
			Check(loaded.Name == "GhostBlade" && Near(42.5f, loaded.Damage)
				&& loaded.Offset == new Vector3(1.0f, 2.0f, 3.0f)
				&& loaded.Rotation == q90Y
				&& loaded.HitMask.Contains(3)
				&& loaded.Icon.Handle == 12345UL
				&& Near(5.0f, loaded.Falloff.Evaluate(0.5f)), "ScriptableObject Load/Save");
			var cloned = ScriptableObject.Instantiate(loaded);
			Check(cloned.Name == "GhostBlade" && cloned.Offset == loaded.Offset, "ScriptableObject Instantiate");
			ScriptableObject.ClearCache();
		}
		finally
		{
			if (File.Exists(tempDataPath)) File.Delete(tempDataPath);
		}
	}

	private sealed class SampleWeaponData : ScriptableObject
	{
		public float Damage { get; set; }
		public Vector3 Offset { get; set; }
		public Quaternion Rotation { get; set; }
		public Color Tint { get; set; }
		public LayerMask HitMask { get; set; }
		public AssetRef<Texture2DAsset> Icon { get; set; }
		public AnimationCurve Falloff { get; set; } = new();
	}
}
