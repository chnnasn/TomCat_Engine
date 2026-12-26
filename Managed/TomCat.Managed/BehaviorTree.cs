namespace TomCat;

public enum Sense { Sight, Noise, Damage }
public readonly record struct TargetMemory(ulong EntityId, ulong Generation, Vector3 Position,
    Sense Sense, double Time, double Expires, float Threat);

public sealed class Perception
{
    private readonly Dictionary<ulong, TargetMemory> targets = new();
    public bool Observe(ulong id, ulong generation, Vector3 observer, Vector3 point, Sense sense,
        float radius, double now, double lifetime, bool lineOfSight = false)
    {
        if (id==0 || !double.IsFinite(now) || !(lifetime > 0) || !double.IsFinite(lifetime)
            || (sense == Sense.Sight && !lineOfSight)) return false;
        float distance = (point-observer).Length;
        if (!(distance <= radius) || !float.IsFinite(radius)) return false;
        if (targets.TryGetValue(id, out var previous))
        {
            if (previous.Generation > generation || previous.Generation == generation && previous.Time > now) return false;
            if (previous.Generation == generation && previous.Sense == Sense.Sight &&
                previous.Time == now && sense == Sense.Noise) return false;
        }
        float weight = sense switch { Sense.Damage => 3, Sense.Sight => 2, _ => 1 };
        targets[id] = new(id,generation,point,sense,now,now+lifetime,weight/(1+distance));
        return true;
    }
    public TargetMemory? Best(double now)
    {
        TargetMemory? best = null;
        foreach (var m in targets.Values)
            if (now >= m.Time && now <= m.Expires && (best is not TargetMemory b ||
                m.Threat > b.Threat || m.Threat == b.Threat && m.EntityId < b.EntityId)) best=m;
        return best;
    }
    public void Forget(ulong id, ulong generation)
    {
        if (targets.TryGetValue(id,out var m) && generation==m.Generation) targets.Remove(id);
    }
    public void Clear() => targets.Clear();
}

/// <summary>Immutable reactive selectors and sequences. State and cancellation belong to each runner.</summary>
public sealed class BehaviorTree
{
    public sealed record Node(string Kind, string Key, Node[]? Children = null);
    public sealed record Definition(int Version, Node Root);
    private readonly Node root;
    public static BehaviorTree Load(ulong asset) => new(NativeBridge.ReadGameplay<Definition>(asset,24));
    public BehaviorTree(Definition definition)
    {
        if (definition.Version != 1) throw new InvalidDataException("Unsupported behavior version");
        int remaining = 2048;
        Node Validate(Node node,int depth)
        {
            if (depth>32 || --remaining<0 || node==null || string.IsNullOrWhiteSpace(node.Key))
                throw new InvalidDataException("Invalid behavior node");
            if (node.Kind is "Task" or "Condition")
            {
                if (node.Children is { Length: >0 }) throw new InvalidDataException(node.Key);
                return node;
            }
            if (node.Kind is not ("Selector" or "Sequence") || node.Children is not { Length: >0 })
                throw new InvalidDataException(node.Key);
            return node with { Children = Array.ConvertAll(node.Children, child => Validate(child,depth+1)) };
        }
        root=Validate(definition.Root,0);
    }

    public sealed class Runner(BehaviorTree tree)
    {
        public Dictionary<string,bool> Blackboard { get; } = new(StringComparer.Ordinal);
        public string? ActiveTask { get; private set; }
        public string? LastCondition { get; private set; }
        public event Action<string>? Interrupted;
        public string? Tick()
        {
            string? next=null;
            Evaluate(tree.root,ref next);
            if (next!=ActiveTask)
            {
                if (ActiveTask is string old) Interrupted?.Invoke(old);
                ActiveTask=next;
            }
            return ActiveTask;
        }
        private bool Evaluate(Node node, ref string? task)
        {
            switch (node.Kind)
            {
                case "Condition":
                    LastCondition=node.Key;
                    return Blackboard.GetValueOrDefault(node.Key);
                case "Task":
                    task=node.Key;
                    return true;
                case "Selector":
                    foreach (var child in node.Children!)
                        if (Evaluate(child,ref task)) return true;
                    return false;
                default:
                    var candidate=task;
                    foreach (var child in node.Children!)
                        if (!Evaluate(child,ref candidate)) return false;
                    task=candidate;
                    return true;
            }
        }
        public void Stop()
        {
            if (ActiveTask is string old) Interrupted?.Invoke(old);
            ActiveTask=null;
            Blackboard.Clear();
            LastCondition=null;
        }
    }
}
