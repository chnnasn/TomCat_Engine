"""Deterministic, self-contained low-poly glTF. Coordinates are metres above the feet."""
import base64
import json
import math
import struct


def write_ranger(assets, base, filename="Ranger", height_scale=1.0, combat=None):
    binary = bytearray()
    views, accessors, nodes, joints = [], [], [], []

    def data(values, kind, code="f", bounds=False):
        while len(binary) % 4:
            binary.append(0)
        start = len(binary)
        for v in values:
            binary.extend(struct.pack("<" + code*len(v), *v))
        views.append(dict(buffer=0, byteOffset=start, byteLength=len(binary)-start))
        acc = dict(bufferView=len(views)-1, componentType=5126 if code=="f" else 5123,
                   type=kind, count=len(values))
        if bounds:
            acc.update(min=list(map(min,zip(*values))), max=list(map(max,zip(*values))))
        accessors.append(acc)
        return len(accessors)-1

    def bone(name, parent, pos):
        pos = tuple(c * height_scale for c in pos)
        relative = pos
        if parent is not None:
            nodes[parent].setdefault("children", []).append(len(nodes))
            relative = [p-q for p,q in zip(pos,joints[parent])]
        nodes.append(dict(name=name, translation=relative))
        joints.append(pos)

    bone("Hips",None,(0,.95,0))
    bone("Spine",0,(0,1.08,0))
    bone("Chest",1,(0,1.28,0))
    bone("Neck",2,(0,1.49,0))
    bone("Head",3,(0,1.64,0))
    for side,s in (("Left",-1),("Right",1)):
        bone(side+"UpperArm",2,(s*.36,1.4,0))
        bone(side+"LowerArm",len(nodes)-1,(s*.43,1.15,0))
        bone(side+"Hand",len(nodes)-1,(s*.45,.9,.05))
    for side,s in (("Left",-1),("Right",1)):
        bone(side+"UpperLeg",0,(s*.16,.91,0))
        bone(side+"LowerLeg",len(nodes)-1,(s*.16,.54,.03))
        bone(side+"Foot",len(nodes)-1,(s*.16,.14,0))

    colors = [(.93,.36,.035),(.055,.11,.16),(.07,.63,.71),(.94,.67,.29),(.35,.22,.14)]
    groups = [[] for _ in colors]

    def box(b, color, center, size, eye=False):
        groups[color].append((b, tuple(c * height_scale for c in center), tuple(c * height_scale for c in size), eye))

    box(0,1,(0,.95,0),(.5,.18,.34))
    box(1,0,(0,1.11,0),(.54,.24,.37))
    box(2,0,(0,1.34,0),(.59,.26,.4))
    box(3,2,(0,1.48,0),(.43,.12,.43))
    box(4,3,(0,1.68,0),(.46,.37,.42))
    box(4,1,(0,1.86,0),(.56,.21,.54))
    box(4,0,(0,1.8,.045),(.61,.06,.69))
    box(4,3,(0,1.86,-.28),(.21,.055,.03))
    box(2,4,(0,1.21,-.3),(.45,.54,.26))
    box(2,1,(0,1.35,-.44),(.46,.18,.06))
    box(2,2,(0,1.34,-.48),(.34,.044,.02))
    for i,s in enumerate((-1,1)):
        box(4,1,(s*.1,1.67,.218),(.047,.078,.027),True)
        box(5+3*i,0,(s*.38,1.29,0),(.19,.31,.3))
        box(6+3*i,0,(s*.43,1.045,.02),(.17,.25,.23))
        box(7+3*i,1,(s*.45,.89,.05),(.17,.17,.2))
        box(11+3*i,1,(s*.16,.73,0),(.22,.4,.3))
        box(12+3*i,1,(s*.16,.36,0),(.2,.39,.27))
        box(13+3*i,4,(s*.16,.115,.066),(.24,.23,.4))
        box(13+3*i,3,(s*.16,.19,-.135),(.18,.038,.015))
    if combat:
        # The same rig drives the copper guard and the player. The blade follows the hand.
        guard = combat == "guard"
        colors[:] = ([(.57,.08,.09),(.12,.065,.12),(.99,.28,.06),(.48,.62,.28),(.24,.13,.19)]
                     if guard else [(.045,.34,.41),(.04,.08,.14),(.18,.91,.88),(.99,.68,.28),(.32,.15,.08)])
        box(10,4,(.45,.89,.13),(.08,.085,.52))
        box(10,3,(.45,.89,.37),(.13,.39,.08))
        box(10,2,(.45,.89,.94),(.078,.15,1.06))
        box(10,3,(.45,.925,1.49),(.043,.075,.14))
        for sign in (-1,1):
            box(2,1,(sign*.338,1.411,0),(.26,.205,.44))
            box(2,3,(sign*.342,1.46,0),(.28,.048,.45))
            if guard:
                box(4,3,(sign*.3,1.997,0),(.11,.31,.12))
                box(4,3,(sign*.36,1.68,0),(.27,.14,.07))
            else:
                box(2,0,(sign*.22,.86,-.27),(.17,.68,.065))
        box(4,2,(0,1.87,.28),(.09,.13,.08))
    primitives=[]
    for mat,parts in enumerate(groups):
        points,normals,indices,skin,blink = [],[],[],[],[]
        for joint,center,size,eye in parts:
            for axis in range(3):
                u,v = (axis+1)%3,(axis+2)%3
                for sign in (-1,1):
                    start=len(points)
                    for a,b in ((-1,-1),(1,-1),(1,1),(-1,1)):
                        corner,normal=[0]*3,[0]*3
                        normal[axis]=corner[axis]=sign
                        corner[u],corner[v]=a,sign*b
                        points.append([c+d*k*.5 for c,d,k in zip(center,size,corner)])
                        normals.append(normal)
                        blink.append((0,-corner[1]*.035 if eye else 0,0))
                        skin.append((joint,0,0,0))
                    indices.extend((start+k,) for k in (0,1,2,0,2,3))
        attrs=dict(POSITION=data(points,"VEC3",bounds=True),NORMAL=data(normals,"VEC3"),
                   JOINTS_0=data(skin,"VEC4","H"),WEIGHTS_0=data([(1,0,0,0)]*len(points),"VEC4"))
        primitives.append(dict(attributes=attrs,indices=data(indices,"SCALAR","H"),material=mat,
                               targets=[dict(POSITION=data(blink,"VEC3",bounds=True))]))
    matrices=[(1,0,0,0,0,1,0,0,0,0,1,0,-x,-y,-z,1) for x,y,z in joints]
    skin=dict(joints=list(range(len(joints))),skeleton=0,inverseBindMatrices=data(matrices,"MAT4"))
    nodes.append(dict(name="Outfit",mesh=0,skin=0))
    animations=[]
    clips = [("Idle",2.0),("Walk",.68)]
    if combat:
        clips += [("Slash",.62),("Cleave",.62),("Evade",.36)]
    for name,period in clips:
        samples=17
        times=data([(period*k/(samples-1),) for k in range(samples)],"SCALAR",bounds=True)
        samplers,channels=[],[]
        for j in (1,4,5,8,11,12,14,15):
            rotations=[]
            for k in range(samples):
                phase=k*math.tau/(samples-1)
                swing=math.sin(phase)*(1 if j in (5,14,15) else -1)
                if name=="Idle":
                    angle=.035*math.sin(phase+.25*j) if j<10 else 0
                elif j in (12,15):
                    angle=.62*max(0,math.cos(phase)*(1 if j==12 else -1))
                elif j in (1,4):
                    angle=.04*math.sin(phase*2)
                else:
                    angle=.52*swing
                if name in ("Slash","Cleave"):
                    # Wind-up, fast cut, follow-through and return to guard.
                    t=k/(samples-1)
                    cut = (min(1,t/.24) - 1.85*max(0,min(1,(t-.24)/.22)) + .85*max(0,(t-.46)/.54))
                    extent = math.sin(math.pi*t)
                    angle = {8:-.85*extent - .72*cut, 5:.43*extent, 1:.12*extent, 11:-.42*extent, 14:.35*extent}.get(j,0)
                    if j==1:
                        yaw = cut*(1 if name=="Slash" else -1)*1.23
                        rotations.append((0,math.sin(yaw/2),0,math.cos(yaw/2)))
                        continue
                elif name=="Evade":
                    angle = (.85 if j==1 else -.65 if j in (11,14) else .42)*math.sin(phase/2)
                rotations.append((math.sin(angle/2),0,0,math.cos(angle/2)))
            channels.append(dict(sampler=len(samplers),target=dict(node=j,path="rotation")))
            samplers.append(dict(input=times,output=data(rotations,"VEC4"),interpolation="LINEAR"))
        animations.append(dict(name=name,channels=channels,samplers=samplers))
    materials=[dict(name=f"Fabric{i}",pbrMetallicRoughness=dict(baseColorFactor=[*c,1],
                metallicFactor=0,roughnessFactor=.78)) for i,c in enumerate(colors)]
    document=dict(asset=dict(version="2.0"),scene=0,scenes=[dict(nodes=[0,len(nodes)-1])],
        nodes=nodes,skins=[skin],meshes=[dict(primitives=primitives,weights=[0],extras=dict(targetNames=["Blink"]))],
        materials=materials,animations=animations,accessors=accessors,bufferViews=views,
        buffers=[dict(byteLength=len(binary),uri="data:application/octet-stream;base64,"+
                      base64.b64encode(binary).decode("ascii"))])
    (assets/f"{filename}.gltf").write_text(json.dumps(document,separators=(",",":")),encoding="utf-8")
    children=[dict(Handle=base+i,PersistentID=key,Name=name,Type=kind) for i,key,name,kind in (
        (21,"skeleton","Skeleton","Skeleton"),(22,"clip/Idle","Idle","SkeletalClip"),
        (23,"clip/Walk","Walk","SkeletalClip"))]
    children.extend(dict(Handle=base+24+i,PersistentID="clip/"+name,Name=name,Type="SkeletalClip")
                    for i,(name,_) in enumerate(clips[2:]))
    meta=dict(SchemaVersion=2,Asset=dict(Handle=base+20,Type="Mesh",ImportSettings={},SubAssets=children))
    (assets/f"{filename}.gltf.tcmeta").write_text(json.dumps(meta,indent=2),encoding="utf-8")
