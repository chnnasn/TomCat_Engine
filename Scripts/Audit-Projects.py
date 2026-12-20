"""Read-only project integrity checks against the schema exported by a matching Player."""
import argparse
from collections import Counter
import json
from pathlib import Path
import yaml

ROOT = Path(__file__).resolve().parents[1]
BUILTIN = {0x54434D5350520001, 0x54434D5350520002, 0x54434D464E540001, 0x54434D464E540002}
# Only include paths supported by ComponentRegistry::Prepare* on load.
MIGRATIONS = {"TomCat.MeshRenderer":(2,3), "TomCat.SpriteRenderer":(2,3),
              "TomCat.Camera":(4,5), "TomCat.Rigidbody2D":(1,2), "TomCat.PostProcess2D":(1,2),
              "TomCat.LineRenderer":(1,2), "TomCat.AudioSource":(2,3)}
# AssetList lives outside the scalar-property ABI.
LISTS = {("TomCat.MeshRenderer","MaterialSlots"):1613, ("TomCat.SkinnedMesh","MaterialSlots"):2106}
LOADER = getattr(yaml, "CSafeLoader", yaml.SafeLoader)


def load(path):
    return yaml.load(path.read_text(encoding="utf-8-sig"), Loader=LOADER)


def schema(log, errors):
    raw = log.read_bytes()
    fields, types, ids = {}, {}, {}
    for line in raw.decode("utf-16" if raw.startswith(b"\xff\xfe") else "utf-8-sig").splitlines():
        if "[Schema] " not in line:
            continue
        tid, name, version, _, pid, key, kind, asset = line.split("[Schema] ", 1)[1].split("|")
        tid, pid, version = int(tid), int(pid), int(version)
        if types.setdefault(name, (tid, version)) != (tid, version) or ids.setdefault(tid, name) != name:
            errors.append(f"registry conflict {name} {tid}")
        if (name, key) in fields or any(f["component"] == name and f["id"] == pid for f in fields.values()):
            errors.append(f"duplicate property {name}.{key} ({pid})")
        fields[name, key] = dict(component=name, typeId=tid, version=version, field=key, id=pid,
                                 kind=kind, asset=asset == "True", proxy=False, occurrences=0)
    if not fields:
        raise ValueError("No [Schema] records in log")
    proxies = load(ROOT/"Managed/TomCat.Managed/ComponentProxies.json")
    for comp in proxies["components"]:
        name = comp["stableName"]
        for p in comp.get("properties", []):
            native = "Controller" if (name, p["name"]) == ("TomCat.Animator", "ControllerHandle") else p["name"]
            f = fields.get((name, native))
            if not f or (f["typeId"], f["id"], f["kind"]) != (
                    int(str(comp["typeId"]), 0), int(str(p["propertyId"]), 0), {"Color":"Vector4"}.get(p["kind"], p["kind"])):
                errors.append(f"managed/native mismatch {name}.{p['name']}")
            else:
                f["proxy"] = True
    return fields, types


def project(folder, fields, types, errors):
    assets = folder/"Assets"
    if not assets.is_dir():
        raise ValueError(f"Missing Assets in {folder}")
    handles = {}
    totals = Counter()
    custom = Counter()
    migrations = Counter()
    def error(message):
        errors.append(f"{folder.name}/{message}")

    for file in sorted(assets.rglob("*.tcmeta")):
        src = file.with_suffix("")
        meta = load(file)["Asset"]
        if not src.is_file():
            error(f"{file.name}: source missing")
        for entry in [meta, *(meta.get("SubAssets") or [])]:
            handle = entry["Handle"]
            if not handle or handle in BUILTIN or handle in handles:
                error(f"{file.name}: invalid or duplicate handle {handle}")
            handles[handle] = (entry["Type"], src)
        totals["files"] += 1

    def ref(value, context, kind=None):
        if not value or value in BUILTIN:
            return
        if value not in handles or (kind and handles[value][0] != kind):
            error(f"{context}: unresolved {kind or 'asset'} {value}")

    settings = folder/"ProjectSettings/BuildSettings.json"
    if settings.exists():
        build = load(settings)
        enabled = [s["handle"] for s in build["scenes"] if s["enabled"]]
        if enabled and (build["entrySceneHandle"] not in enabled or len(enabled)!=len(set(enabled))):
            error("invalid build entry or repeated scene")
        for handle in enabled:
            ref(handle, "BuildSettings", "Scene")

    for path in sorted(assets.rglob("*")):
        if path.suffix.lower() not in (".tomcat",".tcprefab"):
            continue
        doc = load(path)
        prefab = path.suffix.lower() == ".tcprefab"
        totals["prefabs" if prefab else "scenes"] += 1
        if doc["SchemaVersion"] != (1 if prefab else 11):
            error(f"{path.name}: migration required")
        parents = {}
        for obj in doc["Entities"]:
            totals["entities"] += 1
            eid = obj["LocalID" if prefab else "Entity"]
            here = f"{path.name}#{eid}"
            if not eid or eid in parents:
                error(here+" duplicate or zero entity")
            parents[eid] = obj.get("Parent",0)
            seen = set()
            for c in obj.get("Components",[]):
                name = c["StableName"]
                where = f"{here} {name}"
                if name in seen:
                    error(where+" duplicate component")
                seen.add(name)
                if name in types:
                    tid, version = types[name]
                    if tid != c["TypeId"]:
                        error(where+" type ID mismatch")
                    if version != c["SchemaVersion"]:
                        if MIGRATIONS.get(name) == (c["SchemaVersion"], version):
                            migrations[name] += 1
                        else:
                            error(where+" incompatible schema")
                props = c["Properties"]
                if not isinstance(props,list):
                    custom[name] += 1
                    continue
                keys = set()
                for p in props:
                    key = p["StableName"]
                    if (name,key) in LISTS:
                        if key in keys or p["PropertyId"] != LISTS[name,key] or not isinstance(p["Value"], list):
                            error(where+" invalid material list")
                        else:
                            totals["materialLists"] += 1
                            for value in p["Value"]:
                                ref(value, where+"."+key, "Material")
                        keys.add(key)
                        continue
                    f = fields.get((name,key))
                    if key in keys or not f or f["id"] != p["PropertyId"]:
                        error(f"{where}.{key} duplicate or unknown property ID")
                        continue
                    keys.add(key)
                    f["occurrences"] += 1
                    if f["asset"] and isinstance(p["Value"], int):
                        ref(p["Value"], f"{where}.{key}")
                    if name == "TomCat.ID" and p["Value"] != eid:
                        error(where+" inconsistent ID mirror")
            for script in obj.get("CSharpScripts",{}).get("Scripts",[]):
                ref(script.get("ScriptHandle"), here, "CSharpScript")
                for p in script.get("Fields",[]):
                    if p.get("Type") == "AssetRef":
                        ref(p["Value"],here+"."+p["Name"])
        if prefab and [k for k,v in parents.items() if v==0] != [doc["RootLocalID"]]:
            error(path.name+" invalid Prefab root")
        for eid in parents:
            node, chain = eid, set()
            while node:
                if node not in parents or node in chain:
                    error(f"{path.name}#{eid}: missing or cyclic parent {node}")
                    break
                chain.add(node)
                node = parents[node]
    return dict(project=folder.name, handles=len(handles), customCodecs=dict(custom), compatibleMigrations=dict(migrations), **totals)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("report", type=Path)
    parser.add_argument("projects", nargs="*", type=Path)
    args = parser.parse_args()
    errors = []
    fields, types = schema(args.log, errors)
    rows = []
    projects = args.projects or [x.parent for x in sorted((ROOT/"Samples").glob("*/Project.tcproj"))]
    for folder in projects:
        try:
            rows.append(project(folder, fields, types, errors))
        except (ValueError, OSError, TypeError, KeyError, AttributeError, yaml.YAMLError) as e:
            errors.append(f"{folder}: {e}")
    result = dict(components=len(types), fields=len(fields), proxyFields=sum(f["proxy"] for f in fields.values()),
                  observedFields=sum(f["occurrences"]>0 for f in fields.values()), projects=rows, errors=errors,
                  registry=list(fields.values()))
    args.report.parent.mkdir(exist_ok=True,parents=True)
    args.report.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding="utf-8")
    for k in ("components","fields","proxyFields","observedFields"):
        print(k,result[k])
    print(len(rows),"projects,",len(errors),"errors")
    for e in errors[:12]:
        print(e)
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
