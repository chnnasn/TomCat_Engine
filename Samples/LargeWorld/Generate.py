"""Generate a fresh, editable 7x7 TomCat project. Requires PyYAML and Advanced2DRegression."""
import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import yaml

HERE = Path(__file__).resolve().parent
BASE = 830000000000000000


def write(path, text):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(text, encoding="utf-8")


def metadata(path, handle, kind):
    write(path.with_name(path.name+".tcmeta"),
          f"SchemaVersion: 2\nAsset:\n  Handle: {handle}\n  Type: {kind}\n  ImportSettings: {{}}\n  SubAssets: []\n")


def update(obj, kind, **changes):
    component = next(c for c in obj["Components"] if c["StableName"] == "TomCat."+kind)
    for field in component["Properties"]:
        if field["StableName"] in changes:
            field["Value"] = changes.pop(field["StableName"])
    assert not changes, changes


def transform(obj, position, rotation, scale):
    for name in ("Transform", "LocalTransform"):
        obj[name] = dict(Translation=position, Rotation=rotation, Scale=scale)
    update(obj, "Transform", Translation=position, Rotation=rotation, Scale=scale,
           LocalTranslation=position, LocalRotation=rotation, LocalScale=scale)


def generate(folder, tool):
    folder.mkdir(parents=True, exist_ok=False)
    assets = folder/"Assets"
    demo = HERE.parent/"Cinematics"
    write(folder/"Project.tcproj", (demo/"Project.tcproj").read_text().replace("Cinematics", "LargeWorld")
          .replace("Six Second Sprint", "World partition route"))
    for name in ("ProjectSettings.json", "PlayerSettings.json"):
        write(folder/"ProjectSettings"/name,(demo/"ProjectSettings"/name).read_text().replace("Cinematics","LargeWorld"))
    write(assets/"WorldRoute.cs", (HERE/"WorldRoute.cs").read_text())
    metadata(assets/"WorldRoute.cs", BASE+2, "CSharpScript")
    subprocess.run([str(tool.resolve()), "--write-terrain", str(assets/"Terrain")], check=True)
    for z in range(2):
        for x in range(2):
            for i, (ext, kind) in enumerate([("obj","Mesh"), ("png","Texture2D")]):
                metadata(assets/"Terrain"/f"Tile{x}{z}.{ext}", BASE+10+2*(x+2*z)+i, kind)
    scenes = []

    class SceneWriter(yaml.SafeDumper):
        def ignore_aliases(self, data):
            return True

    # Scene 11 compares the serialized mirror, including flow style for vectors.
    SceneWriter.add_representer(list, lambda d, xs: d.represent_sequence(
        "tag:yaml.org,2002:seq", xs, flow_style=all(isinstance(x,(float,int)) for x in xs)))

    def scene(name, handle, entities):
        path = assets/(name+".tomcat")
        write(path, yaml.dump(dict(SchemaVersion=11, SceneName=name, Entities=entities),
                              Dumper=SceneWriter, sort_keys=False))
        metadata(path, handle, "Scene")
        scenes.append(dict(handle=handle, enabled=True, pathHint=path.name))

    samples = yaml.safe_load((demo/"Assets/Sprint.tomcat").read_text())["Entities"]
    camera, actor = samples[0], samples[4]
    camera["Components"].pop()
    camera["Camera"]["Camera"]["PerspectiveFar"] = 850
    update(camera, "Camera", PerspectiveFarClip=850)
    transform(camera, [128,85,32], [.5,0,0], [1,1,1])
    script = actor["CSharpScripts"]["Scripts"][0]
    script.update(ScriptHandle=BASE+2, ClassName="WorldRoute")
    camera["CSharpScripts"] = actor["CSharpScripts"]
    component = actor["Components"][-2]
    component["Properties"] = actor["CSharpScripts"]
    camera["Components"].append(component)
    scene("Root", BASE+1, [camera,samples[5]])
    for n in range(49):
        x, z = n%7-3, n//7-3
        tile = deepcopy(samples[6])
        name = f"Cell_{x}_{z}"
        tile["Entity"] = 10000+n
        tile["Tag"]["Tag"] = name
        update(tile,"ID",Value=tile["Entity"])
        update(tile,"Tag",Name=name)
        painted = x in (0,1) and z in (0,1)
        h = BASE+10+2*(x+z*2) if painted else 0
        transform(tile, [256*x,0,256*z] if painted else [256*x+128,-.5,256*z+128],
                  [0,0,0],[1,1,1] if painted else [256,1,256])
        update(tile,"MeshRenderer",Mesh=h,Primitive=0 if h else 1,UseTexture=painted,
               Albedo=h+1 if painted else 0,Color=[1,1,1,1] if painted else [.25,.4+.02*x,.25+.03*z,1])
        values = [("Enabled",True),("IsTrigger",False),("CollisionLayer",1),("CollisionMask",65535),
                  ("MeshHandle",h),("Convex",False),("Density",1),("Friction",.5),("Restitution",0)]
        tile["Components"].append(dict(TypeId=0x9f00000000000026,StableName="TomCat.MeshCollider3D",
            SchemaVersion=1,Properties=[dict(PropertyId=2800+i,StableName=k,Value=v)
                                        for i,(k,v) in enumerate(values)]))
        scene(name,BASE+100+n,[tile])
    write(folder/"ProjectSettings/BuildSettings.json",
          json.dumps(dict(schemaVersion=1,entrySceneHandle=BASE+1,scenes=scenes),indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--tool",type=Path,default=HERE.parents[1]/"build/windows/bin/Debug/Advanced2DRegression/Advanced2DRegression.exe")
    args = parser.parse_args()
    generate(args.output,args.tool)
