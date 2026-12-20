"""Small failure cases for the project and soak gates. No Player or GPU needed."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def module(name):
    path = ROOT/name
    spec = importlib.util.spec_from_file_location(path.stem, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


audit = module("Scripts/Audit-Projects.py")
soak = module("Samples/BeaconValley/Soak.py")


class Integrity(unittest.TestCase):
    def test_prefab(self):
        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            assets = root/"Assets"
            assets.mkdir()
            target = assets/"test.tcprefab"
            material = assets/"paint.tcmat"
            material.write_text("")
            (assets/"paint.tcmat.tcmeta").write_text(json.dumps(dict(Asset=dict(Handle=25,Type="Material"))))
            slot = dict(PropertyId=1613,StableName="MaterialSlots",Value=[25,0])
            mesh = dict(TypeId=10,SchemaVersion=3,StableName="TomCat.MeshRenderer",Properties=[slot])
            parts = [dict(LocalID=1,Parent=0,Components=[mesh]),dict(LocalID=2,Parent=1)]
            def check():
                target.write_text(json.dumps(dict(SchemaVersion=1,RootLocalID=1,Entities=parts)))
                issues = []
                audit.project(root,{},{"TomCat.MeshRenderer":(10,3)},issues)
                return " ".join(issues)
            self.assertEqual(check(),"")
            parts[1]["Parent"] = 2
            self.assertIn("cyclic",check())
            parts[1]["Parent"] = 1
            slot["Value"] = [24]
            self.assertIn("unresolved Material",check())
            slot["Value"] = [25]
            mesh["SchemaVersion"] = 19
            self.assertIn("incompatible schema",check())

    def test_soak(self):
        with tempfile.TemporaryDirectory() as root:
            root = Path(root)
            lines = ["Renderer: Vulkan","Player render size: 1920x1080","Terrain GPU layers ready: 8",
                     "Terrain LOD 0/0/0/0","Terrain LOD 0/0/1/0"]
            for i in range(49):
                lines.extend([f"HLOD cell={i} proxy=1 detail=0",f"HLOD cell={i} proxy=0 detail=1"])
            n = 0
            for _ in range(8):
                for z in range(-3,4):
                    for x in (range(-3,4) if z%2 else range(3,-4,-1)):
                        n += 1
                        lines.append(f"arrival {x}/{z} resident=9 frame={n}")
            lines.append(f"soak complete arrivals={n} seconds=7200")
            log = root/"player.log"
            log.write_text("\n".join(lines))
            (root/"world.csv").write_text("Frame,Graphics,Scenes,Failed\n"+"".join(
                f"{i},1,10,0\n" for i in range(1,n+1)))
            (root/"frame.csv").write_text("Frame,PrivateBytes,LocalGpuBytes,LocalGpuBudgetBytes,CpuMs,GpuMs\n"+"".join(
                f"{i},{100 if i<250 else 125},50,100,8,5\n" for i in range(1,n+1)))
            result = soak.analyze(root,7200,"vulkan",full_hd=True)
            self.assertEqual(result["errors"],[])
            self.assertTrue(result["memoryAlert"])
            self.assertEqual(result["gpuGrowthPercent"],0)
            self.assertEqual(result["handoffCells"],49)
            log.write_text(log.read_text().replace("1920x1080","1280x720")+"\nHLOD cell=1 proxy=0 detail=0")
            errors = soak.analyze(root,7200,"vulkan",full_hd=True)["errors"]
            self.assertEqual(len(errors),2)


if __name__ == "__main__":
    unittest.main()
