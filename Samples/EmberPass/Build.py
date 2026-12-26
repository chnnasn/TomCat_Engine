"""Generate an action RPG with one editable 7x7 Terrain in Root.tomcat."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import re
import struct
import random
import wave
import sys
import yaml

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "BeaconValley"))
from Generate import BASE, BIN, generate
from Ranger import write_ranger

MOVES = ["Normal_" + str(i) for i in range(1, 6)] + ["Rush_ATK", "Skill", "FinishSkill"]


def tuning(project):
    values = [(20, 2.5, n) for n in [1, 1, 2, 3, 2]] + [(20, 3, 2), (20, 3.5, 0), (30, 4.5, 3)]
    speed, sight = 2.8, 12
    if project:
        def read(name, *keys):
            path, = (project / "Assets").rglob(name + ".asset")
            text = path.read_text(encoding="utf-8-sig")
            return [float(re.search(r"^  " + key + r": ([-0-9.]+)\s*$", text, re.M)[1]) for key in keys]
        values = [read("Anbi_" + move, "_comboDamage", "_attackDistance", "_ATKCount") for move in MOVES]
        speed, sight = read("EnemySO", "chaseSpeed", "viewDistance")
    if any(not (0 < dmg <= 1000 and 0 < reach <= 20 and 0 <= hits <= 5 and int(hits) == hits)
           for dmg, reach, hits in values) or not (0 < speed < 20 and 0 < sight < 100):
        raise ValueError("Unexpected combat profile")
    return values, speed, sight


def make_moves(assets, values):
    montage = dict(Version=1, SlotKey="FullBody", Entry=1, BlendIn=0, BlendOut=0,
                   Segments=[], Sections=[], Notifies=[])
    for i, (_, _, hits) in enumerate(values):
        montage["Segments"].append(dict(Id=i+1, Clip=BASE+24+i%2, In=0, Out=36000, Rate=1))
        montage["Sections"].append(dict(Id=i+1, Name=MOVES[i], Start=i*36000, Next=0))
        for n in range(max(1, int(hits))):
            montage["Notifies"].append(dict(Id=10*i+n+1, Section=i+1, Key="Hit", Offset=13200+n*3600, Duration=0))
        montage["Notifies"].append(dict(Id=10*i+9, Section=i+1, Key="Chain", Offset=19800, Duration=15000))
    (assets/"Blade.tcmontage").write_text(yaml.safe_dump({"TomCatAnimationMontage": montage}, sort_keys=False), encoding="utf-8")
    meta = dict(SchemaVersion=2, Asset=dict(Handle=BASE+50, Type="AnimationMontage", ImportSettings={}, SubAssets=[]))
    (assets/"Blade.tcmontage.tcmeta").write_text(json.dumps(meta), encoding="utf-8")


class SceneLoader(yaml.SafeLoader):
    # Scene 11 checks both typed properties and their legacy mirrors. Preserve -0.
    pass


def number(loader, node):
    return "-0" if node.value == "-0" else loader.construct_yaml_int(node)


SceneLoader.add_constructor("tag:yaml.org,2002:int", number)


class SceneWriter(yaml.SafeDumper):
    def represent_sequence(self, tag, sequence, flow_style=None):
        return super().represent_sequence(tag, sequence, flow_style=all(
            not isinstance(v, (dict, list)) for v in sequence))


def make_combat_audio(assets):
    # A short seeded impact transient. Keep audio randomness independent of combat.
    rng = random.Random(572)
    pcm = bytearray()
    low = 0.
    for i in range(7200):
        t = i / 48000
        noise = rng.uniform(-1,1)
        low += .13 * (noise-low)
        value = (.22*noise*(.001**(t/.04)) + low*(.001**(t/.15)))
        pcm.extend(struct.pack("<h", round(25000*value)))
    with wave.open(str(assets/"Strike.wav"),"wb") as clip:
        clip.setparams((1,2,48000,0,"NONE","not compressed"))
        clip.writeframes(pcm)
    graph = dict(Version=1,EventName="Hit",MaxPolyphony=8,
        Nodes=[dict(Id=1,Kind="EventEntry",Name="Hit",Pos=[0,0]),
               dict(Id=2,Kind="Clip",Name="Strike",ClipHandle=BASE+54,Pos=[220,0]),
               dict(Id=3,Kind="Output",Name="SFX",BusId=2,MixerGroup=2,Pos=[440,0])],
        Edges=[dict(Id=1,FromNode=1,FromPort="Out",ToNode=2,ToPort="In",Kind="Trigger"),
               dict(Id=2,FromNode=2,FromPort="Clip",ToNode=3,ToPort="In",Kind="ClipRef")])
    (assets/"Strike.tcsound").write_text(yaml.safe_dump(dict(TomCatSoundGraph=graph)),encoding="utf-8")
    bank=dict(Version=1,Events=[dict(Key="Hit",GraphAssetHandle=BASE+55)])
    (assets/"Combat.tcaudiobank").write_text(json.dumps(bank),encoding="utf-8")
    for offset,name,kind in [(54,"Strike.wav","Audio"),(55,"Strike.tcsound","SoundGraph"),(56,"Combat.tcaudiobank","AudioBank")]:
        settings={"AlwaysPackage":"true"} if kind=="AudioBank" else {}
        meta=dict(SchemaVersion=2,Asset=dict(Handle=BASE+offset,Type=kind,ImportSettings=settings,SubAssets=[]))
        (assets/(name+".tcmeta")).write_text(json.dumps(meta),encoding="utf-8")


def configure_scene(assets):
    path = assets/"Root.tomcat"
    scene = yaml.load(path.read_text(encoding="utf-8"), Loader=SceneLoader)
    entities = scene["Entities"]
    by_name = {e["Tag"]["Tag"]: e for e in entities}

    def component(e, key):
        return next(c for c in e["Components"] if c["StableName"] == "TomCat."+key)

    def set_props(e, key, **kw):
        props = {p["StableName"]: p for p in component(e, key)["Properties"]}
        for k, v in kw.items():
            props[k]["Value"] = v

    def clone(name, tag, identity):
        e = copy.deepcopy(by_name[name])
        e["Entity"] = identity
        e["Tag"]["Tag"] = tag
        set_props(e, "ID", Value=identity)
        set_props(e, "Tag", Name=tag)
        entities.append(e)
        return e

    def shape(tag, identity, position, scale, color):
        # Match the native float32 emitter in both projections of Transform.
        def native(v):
            number = float(format(struct.unpack("f",struct.pack("f",v))[0], ".9g"))
            return int(number) if number.is_integer() else number
        position, scale = [native(v) for v in position], [native(v) for v in scale]
        item = clone("Gate", tag, identity)
        for t in ("Transform", "LocalTransform"):
            item[t]["Translation"] = position[:]
            item[t]["Scale"] = scale[:]
        set_props(item, "Transform", Translation=position[:], LocalTranslation=position[:],
                  Scale=scale[:], LocalScale=scale[:])
        set_props(item, "MeshRenderer", Color=color[:])
        return item

    copper, stone, blue = [1,.46,.09,1], [.085,.16,.21,1], [.07,.8,.83,1]
    # Landmark silhouettes are offset from the route, leaving the ramp unobstructed.
    for i, x in enumerate((259.65,268.35)):
        for part,(height,width,color) in enumerate(((.35,1.55,stone),(2.1,1.08,stone),
                                                   (3.86,1.44,copper),(4.23,1.29,stone),(4.72,.44,blue))):
            shape(f"Seal tower {i}.{part}", 86000+10*i+part, [x,20+height,267.9],
                  [width,3.1 if part==1 else .56,width], color)
    shape("Architrave",86020,[264,24.2,267.9],[8.9,.65,1.25],stone)
    shape("Copper lintel",86021,[264,24.55,267.9],[10,.15,1.55],copper)
    for i in range(7):
        shape(f"Seal tooth {i}",86022+i,[261+i,23.78,267.25],[.16,.47,.15],blue)
    for i in range(3):
        shape(f"Health{i}", 86100+i, [0,-20,0], [1,.065,.045], copper)
        shape(f"Back{i}", 86110+i, [0,-20,0], [1.24,.1,.04], stone)
    for i in range(8):
        shape(f"Spark{i}",86120+i,[0,-20,0],[.065,.065,.22],blue)
    hero = by_name["Ranger"]
    for i in range(3):
        guard = clone("Ranger", f"Warden{i}", 85001+i)
        set_props(guard, "SkinnedMesh", Mesh=BASE+60, Skeleton=BASE+61)
        pos = [250+3*i, 20, 251]
        for t in ("Transform", "LocalTransform"):
            guard[t]["Translation"] = pos[:]
        set_props(guard, "Transform", Translation=pos[:], LocalTranslation=pos[:])
    # Give the player a unified skeletal Animator with a real cooked montage dependency.
    hero["Components"].remove(component(hero, "Animator3D"))
    hero["Components"].append(dict(TypeId=11457157452030541869, StableName="TomCat.Animator", SchemaVersion=1,
        Properties=dict(Enabled=True, BindingKind=1, ControllerHandle=0, PlayOnStart=True, Speed=1, LoopOverride=1,
                        AlwaysUpdate=True, BlendDuration=.1, DefaultMotion=dict(Kind=2, Asset=BASE+22, Name="", EntryId=0),
                        ClipOverrides=[], EmbeddedClips=[], EmbeddedInitialState="", EmbeddedParameters=[],
                        EmbeddedStates=[], EmbeddedTransitions=[])))
    field = dict(FieldID=hashlib.sha256(f"{BASE+2}:EmberPass:Blade".encode()).hexdigest()[:32],
                 Name="Blade", Type="AssetRef", TypeName="TomCat.AssetRef<TomCat.AnimationMontageAsset>", Value=BASE+50)

    def bind(node):
        if isinstance(node, dict):
            for k, v in node.items():
                if k == "Fields" and v == []:
                    node[k] = [field.copy()]
                elif v == "BeaconValley":
                    node[k] = "EmberPass"
                else:
                    bind(v)
        elif isinstance(node, list):
            for v in node:
                bind(v)
    bind(by_name["Main Camera"])
    by_name["Main Camera"]["Components"].append(dict(TypeId=0x9f00000000000048,
        StableName="TomCat.PlayerInput", SchemaVersion=1,
        Properties=[dict(PropertyId=5100+i, StableName=k, Value=v) for i,(k,v) in enumerate([
            ("Enabled",True), ("Actions",BASE+51), ("DefaultMap",1), ("PlayerSlot",0)])]))
    for index, (name, y, offset, size, px, caption) in enumerate([
            ("Objective", 1, -52, [880, 50], 23, "EMBER PASS     /     The lost flame"),
            ("Vitals", 0, 100, [880, 48], 21, "Preparing expedition"),
            ("Controls", 0, 55, [920, 38], 17, "WASD move   RMB look   TAB lock   G cycle   LMB strike   SHIFT evade   Q skill   F finish   E use"),
            ("Threat", 1, -102, [640, 38], 18, "Cross the pass")]):
        e = by_name[name] if not index else clone("Objective", name, 85100+index)
        set_props(e, "RectTransform", AnchorMin=[.5,y], AnchorMax=[.5,y], AnchoredPosition=[0,offset], SizeDelta=size)
        set_props(e, "UIText", Text=caption, FontSize=px)
        set_props(e, "UIImage", Color=[.025,.055,.083,.89] if index != 3 else [.25,.095,.072,.87])
    assert sum(e["Entity"] == 11005 for e in entities) == 1
    path.write_text(yaml.dump(scene, Dumper=SceneWriter, sort_keys=False, width=180), encoding="utf-8")


def write_script(assets, values, speed, sight):
    code = (HERE/"EmberPass.cs").read_text(encoding="utf-8")
    profile = ",\n        ".join(f'new("{name}", {int(dmg)}, {reach:g}f)' for name,(dmg,reach,_) in zip(MOVES,values))
    code = code.replace("/*PROFILE*/", profile).replace("/*SPEED*/2.8f", f"{speed:g}f").replace("/*SIGHT*/12f", f"{sight:g}f")
    (assets/"EmberPass.cs").write_text(code, encoding="utf-8")


def build(folder, reference):
    values, speed, sight = tuning(reference)
    generate(folder, BIN/"Physics3DRegression/Physics3DRegression.exe", single_terrain=True, full_hd=True)
    assets = folder/"Assets"
    write_ranger(assets, BASE, combat="hero")
    write_ranger(assets, BASE+40, "Warden", combat="guard")
    make_moves(assets, values)
    make_combat_audio(assets)
    configure_scene(assets)
    (assets/"BeaconValley.cs").rename(assets/"EmberPass.cs")
    (assets/"BeaconValley.cs.tcmeta").rename(assets/"EmberPass.cs.tcmeta")
    write_script(assets, values, speed, sight)
    for offset, name, kind in [(51,"PlayerControls.tcinput","InputActions"),
                               (52,"Guard.tcbt","BehaviorTree"), (53,"Hit.tcvfx","VisualEffect")]:
        (assets/name).write_bytes((HERE/name).read_bytes())
        meta = dict(SchemaVersion=2, Asset=dict(Handle=BASE+offset, Type=kind,
                    ImportSettings={"AlwaysPackage":"true"}, SubAssets=[]))
        (assets/(name+".tcmeta")).write_text(json.dumps(meta), encoding="utf-8")
    for f in (folder/"Project.tcproj",folder/"ProjectSettings/PlayerSettings.json"):
        f.write_text(f.read_text(encoding="utf-8").replace("BeaconValley","EmberPass").replace("Beacon Valley","Ember Pass"),encoding="utf-8")
    hashes = {p.relative_to(folder).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in sorted(assets.rglob("*")) if p.is_file()}
    (folder/"baseline.json").write_text(json.dumps(hashes, indent=2), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--reference", type=Path)
    args = parser.parse_args()
    build(args.output, args.reference)
