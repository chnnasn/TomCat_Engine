"""Create two independent, cookable test projects. Never write into the original samples."""
import hashlib
from pathlib import Path
import shutil
import sys

here = Path(__file__).resolve().parent
root = here.parents[2]
output = Path(sys.argv[1])
for station in (False, True):
    name = 'NightStation' if station else 'Production3D'
    project = output / name
    shutil.copytree(root / 'Samples' / name, project,
                    ignore=shutil.ignore_patterns('Library', 'Temp', 'Logs', '.vs', 'bin', 'obj'))
    assets = project / 'Assets'
    scene = assets / ('NightStation.tomcat' if station else 'Scene/sample.tomcat')
    script = assets / ('SprintSignals.cs' if station else 'Scripts/ArmatureDemo.cs')
    handle = 820000000000000009 if station else 810000000000000009
    field_id = hashlib.sha256(f'{handle}:{script.stem}:Combo'.encode()).hexdigest()[:32]
    def fields(indent):
        return 'Fields:\n' + '\n'.join(' ' * indent + x for x in [
            '- FieldID: ' + field_id,
            '  Name: Combo',
            '  Type: AssetRef',
            '  TypeName: TomCat.AssetRef<TomCat.AnimationMontageAsset>',
            '  Value: 830000000000000010'])
    text = scene.read_text(encoding='utf-8').replace('Fields: []', fields(12), 1)
    text = text.replace('Fields:\n                []', fields(16), 1)
    assert text.count(field_id) == 2
    scene.write_text(text, encoding='utf-8')
    code = (here / 'Demo.cs').read_text(encoding='utf-8').replace('MontageDemo', script.stem)
    combo = (here / 'Combo.tcmontage').read_text(encoding='utf-8')
    if station:
        code = code.replace('animator = GetComponent', 'animator = World.Find("Sprinter")!.GetComponent')
        combo = combo.replace('810000000000000006', '820000000000000004').replace('FullBody', 'UpperBody')
        controller = assets / 'Locomotion.tccontroller'
        graph = controller.read_text(encoding='utf-8').replace('Version: 4', 'Version: 5')
        graph = graph.replace('    - { Id: 4, Op: 9, Name: Left contact, A: 3,',
                              '    - { Id: 9, Op: 11, SlotKey: UpperBody, A: 3, Bone: Spine }\n'
                              '    - { Id: 4, Op: 9, Name: Left contact, A: 9,')
        assert 'SlotKey: UpperBody' in graph
        controller.write_text(graph, encoding='utf-8')
    script.write_text(code, encoding='utf-8')
    (assets / 'Combo.tcmontage').write_text(combo, encoding='utf-8')
    (assets / 'Combo.tcmontage.tcmeta').write_text(
        'SchemaVersion: 2\nAsset:\n  Handle: 830000000000000010\n  Type: AnimationMontage\n'
        '  ImportSettings: {}\n  SubAssets: []\n', encoding='utf-8')
