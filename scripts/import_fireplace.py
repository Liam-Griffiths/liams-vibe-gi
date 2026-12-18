"""Convert fireplace_room.zip to the external-buffer glTF used by both renderers."""
import json
import math
import struct
import sys
from collections import defaultdict
from pathlib import Path
from zipfile import ZipFile

output = Path(__file__).resolve().parents[1] / "models" / "FireplaceRoom"
output.mkdir(exist_ok=True)
materials = {}
positions, normals, uvs = [], [], []
faces = defaultdict(list)
images = []

with ZipFile(sys.argv[1]) as archive:
    for line in archive.read("fireplace_room.mtl").decode().splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] == "newmtl":
            material = materials[words[1]] = {}
        elif words[0] == "map_Kd":
            path = words[1].replace("\\", "/")
            name = Path(path).name
            (output / name).write_bytes(archive.read(path))
            material["texture"] = len(images)
            images.append({"uri": name})
        elif words[0] in ("Kd", "Ke", "Ks"):
            material[words[0]] = list(map(float, words[1:]))

    with archive.open("fireplace_room.obj") as obj:
        for line in obj:
            words = line.split()
            if not words:
                continue
            if words[0] == b"v":
                positions.append(tuple(map(float, words[1:4])))
            elif words[0] == b"vn":
                normals.append(tuple(map(float, words[1:4])))
            elif words[0] == b"vt":
                uvs.append((float(words[1]), 1 - float(words[2])))
            elif words[0] == b"usemtl":
                group = faces[words[1].decode()]
            elif words[0] == b"f":
                corners = [tuple(int(i) - 1 for i in word.split(b"/")) for word in words[1:]]
                for i in range(2, len(corners)):
                    group.append((corners[0], corners[i - 1], corners[i]))


def finish(key):
    source = materials[key]
    name = key.split(":")[-1]
    pbr = {"metallicFactor": 0, "roughnessFactor": 0.76}
    result = {"name": name, "pbrMetallicRoughness": pbr}
    color = source["Kd"]
    if "texture" in source:
        # Textured materials in this export often have black Kd.
        color = [1, 1, 1]
        pbr["baseColorTexture"] = {"index": source["texture"]}
        pbr["roughnessFactor"] = 0.48
    if name in ("Mirror", "BrushedStainlessSteel"):
        color = source["Ks"]
        pbr.update(metallicFactor=1, roughnessFactor=0.04 if name == "Mirror" else 0.31)
    if name == "Leaves":
        result["alphaMode"] = "MASK"
    if name == "Glass":
        color = [0.94, 0.98, 1]
        pbr["roughnessFactor"] = 0.05
        result["extensions"] = {"KHR_materials_transmission": {"transmissionFactor": 0.95}}
    if name == "FireplaceGlass":  # dark horizontal hearth slab
        color = [0.035, 0.035, 0.035]
        pbr.update(metallicFactor=0.4, roughnessFactor=0.18)
    if "Ke" in source:
        # Compensate for the composite shader attenuating visible emission.
        strength = max(source["Ke"])
        result["emissiveFactor"] = [c / strength for c in source["Ke"]]
        result["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": 2.5 * strength}}
    pbr["baseColorFactor"] = color + [1]
    return result


def face_normal(points):
    a, b, c = points
    x, y, z = (b[i] - a[i] for i in range(3))
    u, v, w = (c[i] - a[i] for i in range(3))
    n = (y*w-z*v, z*u-x*w, x*v-y*u)
    length = math.sqrt(sum(t*t for t in n))
    return tuple(t / length for t in n) if length else None


data = bytearray()
views, accessors, primitives = [], [], []


def accessor(values, kind, fmt, **bounds):
    item = struct.Struct("<" + fmt)
    views.append(dict(buffer=0, byteOffset=len(data), byteLength=len(values)*item.size))
    for value in values:
        data.extend(item.pack(*value))
    accessors.append(dict(bufferView=len(views)-1, componentType=5125 if fmt == "I" else 5126,
                          count=len(values), type=kind, **bounds))
    return len(accessors)-1


for material_id, triangles in enumerate(faces.values()):
    vertices, indices = {}, []
    for tri in triangles:
        normal = face_normal([positions[p] for p, _, _ in tri])
        if normal is None:
            continue
        for p, t, n in tri:
            vertex = (positions[p], normals[n] if any(normals[n]) else normal, uvs[t])
            indices.append((vertices.setdefault(vertex, len(vertices)),))
    points, directions, coords = zip(*vertices)
    attributes = {
        "POSITION": accessor(points, "VEC3", "3f", min=list(map(min, zip(*points))),
                             max=list(map(max, zip(*points)))),
        "NORMAL": accessor(directions, "VEC3", "3f"),
        "TEXCOORD_0": accessor(coords, "VEC2", "2f"),
    }
    primitives.append(dict(attributes=attributes, indices=accessor(indices, "SCALAR", "I"),
                           material=material_id))

scene = {
    "asset": {"version": "2.0"},
    "extensionsUsed": ["KHR_materials_emissive_strength", "KHR_materials_transmission"],
    "scene": 0, "scenes": [{"nodes": [0]}],
    "nodes": [{"mesh": 0, "translation": [-1.9, -1.3, 1.7]}],
    "meshes": [{"primitives": primitives}],
    "buffers": [{"uri": "room.bin", "byteLength": len(data)}],
    "bufferViews": views, "accessors": accessors,
    "images": images, "textures": [{"source": i} for i in range(len(images))],
    "materials": [finish(key) for key in faces],
}
(output / "room.bin").write_bytes(data)
(output / "room.gltf").write_text(json.dumps(scene, indent=2) + "\n")
