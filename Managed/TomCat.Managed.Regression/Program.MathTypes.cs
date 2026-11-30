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
	}
}
