using System;
using TomCat;

public sealed class PhysicsDemo : MonoBehaviour
{
    private float elapsed;
    private int spawned;

    private void Start()
    {
        Transform.Position = new Vector3(5f, 4.5f, -9f);
        Transform.RotationEuler = new Vector3(.26f, -.43f, 0f);
        var ground = World.Find("Ground")
            ?? throw new InvalidOperationException("Physics3D requires a Ground entity.");
        var collider = ground.AddComponent<BoxCollider3D>();
        collider.Size = new Vector3(.5f, .5f, .05f);
        collider.Offset = new Vector3(0f, 0f, -.05f);
        collider.Friction = .65f;
    }

    private void Update()
    {
        elapsed += Time.deltaTime;
        if (spawned >= 12 || elapsed < 4f + spawned * .45f)
            return;
        var box = World.CreateEntity("Dynamic box " + (spawned + 1));
        var transform = box.GetComponent<Transform>();
        transform.Position = new Vector3((spawned % 3 - 1) * 1.05f, 4f + .15f * spawned, 1.5f);
        transform.RotationEuler = new Vector3(.12f * (spawned % 2), .2f * spawned, .09f);
        var mesh = box.AddComponent<MeshRenderer>();
        mesh.Primitive = 1;
        var collider = box.AddComponent<BoxCollider3D>();
        collider.Size = new Vector3(.5f, .5f, .5f);
        collider.Friction = .6f;
        collider.Restitution = .15f;
        var body = box.AddComponent<Rigidbody3D>();
        body.Type = 1;
        body.Mass = 1f;
        spawned++;
    }
}
