"""Build an isolated five-track stress project using only the shipped sample."""
import argparse
import json
import shutil
from pathlib import Path


def replace_once(text, needle, replacement):
    if text.count(needle) != 1:
        raise ValueError(f"Unexpected sample structure at {needle!r}")
    return text.replace(needle, replacement)


def generate(folder, actors, clips):
    source = Path(__file__).resolve().parents[2] / "Samples/Cinematics"
    folder.mkdir(parents=True, exist_ok=False)
    for name in ["ProjectSettings", "Assets"]:
        shutil.copytree(source / name, folder / name)
    shutil.copy2(source / "Project.tcproj", folder)

    build = folder / "ProjectSettings/BuildSettings.json"
    settings = json.loads(build.read_text(encoding="utf-8"))
    scene = next(s for s in settings["scenes"] if s["pathHint"] == "Encore/Encore.tomcat")
    settings.update(entrySceneHandle=scene["handle"], scenes=[scene])
    build.write_text(json.dumps(settings, indent=2), encoding="utf-8")

    assets = folder / "Assets"
    path = assets / "Encore/Encore.tomcat"
    scene_text = path.read_text(encoding="utf-8")
    template = scene_text[scene_text.index("  - Entity: 904\n"):scene_text.index("  - Entity: 905\n")]
    if "AlwaysUpdate: true" not in template:
        raise ValueError("Stress actors require uncullable bone updates")
    # Keep GPU coverage constant. Copies evaluate bones offscreen on every fixed step.
    for i in range(1, actors):
        actor = template.replace("904\n", f"{10000+i}\n").replace("Sprinter", f"Runner {i}")
        actor = actor.replace("Translation: [0, 0, 0]", f"Translation: [{1000+i}, 0, 0]")
        for key in ["Translation", "LocalTranslation"]:
            actor = replace_once(actor, "StableName: " + key + "\n            Value: [0, 0, 0]",
                                 "StableName: " + key + f"\n            Value: [{1000+i}, 0, 0]")
        scene_text += actor
    path.write_text(scene_text, encoding="utf-8")

    controller = assets / "Encore/Stride.tccontroller"
    text = controller.read_text(encoding="utf-8")
    controller.write_text(replace_once(text, "FloatValue: 0\n", "FloatValue: 2.5\n"), encoding="utf-8")
    path = assets / "Encore/Encore.tctimeline"
    text = path.read_text(encoding="utf-8")
    start = text.index("        - Id: 4\n")
    end = text.index("    - Id: 3\n      Name: Signal", start)
    step = 360000 // clips
    segments = "".join(
        f"        - {{Id: {100+i}, StartTick: {i*step}, DurationTicks: {step}, "
        f"Source: 820000000000000107, SourceIn: {i*step}, TreeId: 30, ParameterId: 10}}\n"
        for i in range(clips))
    path.write_text(text[:start] + segments + text[end:], encoding="utf-8")

    script = assets / "SprintSignals.cs"
    text = script.read_text(encoding="utf-8")
    timing = """
    private int frames;
    private long previous;
    private readonly double[] samples = new double[120];
    private void Update()
    {
        long now = System.Diagnostics.Stopwatch.GetTimestamp();
        if (frames >= 30 && frames < 150)
            samples[frames-30] = (now-previous) * 1000.0 / System.Diagnostics.Stopwatch.Frequency;
        previous = now;
        if (++frames == 150)
        {
            System.Array.Sort(samples);
            Log.Info($"[CineBench] update intervals in ms n=120 p50={samples[59]:F3} p95={samples[113]:F3} p99={samples[118]:F3}");
        }"""
    script.write_text(replace_once(text, "    private void Update()\n    {", timing), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="New project directory, must not exist")
    parser.add_argument("--actors", type=int, choices=[1, 50, 200], default=200)
    parser.add_argument("--clips", type=int, choices=[10, 1000], default=1000)
    args = parser.parse_args()
    generate(args.output, args.actors, args.clips)
