"""Write millimetre 3MF plates with named parts and flush colour regions."""
from collections import Counter
import xml.etree.ElementTree as ET
from zipfile import ZipFile, ZIP_DEFLATED

import FreeCAD as App
import MeshPart

CONTENT = """<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/>
</Types>"""
RELS = """<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/>
</Relationships>"""


def triangles(solid):
    mesh = MeshPart.meshFromShape(Shape=solid, LinearDeflection=.035,
                                  AngularDeflection=.2, Relative=False)
    points, faces = mesh.Topology
    edges = Counter((a, b) for i, j, k in faces for a, b in ((i, j), (j, k), (k, i)))
    if not mesh.isSolid() or any(n != 1 or edges[b, a] != 1 for (a, b), n in edges.items()):
        raise ValueError("Non-manifold or inconsistently oriented mesh")
    if abs(mesh.Volume - solid.Volume) > .005 * solid.Volume:
        raise ValueError(f"Mesh volume {mesh.Volume} differs from solid {solid.Volume}")
    return points, faces


def write_plate(path, parts, *, offsets=None):
    root = ET.Element("model", unit="millimeter", **{"xml:lang": "en-US"},
                      xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02")
    resources = ET.SubElement(root, "resources")
    build = ET.SubElement(root, "build")
    palette = ET.SubElement(resources, "basematerials", id="1")
    for color, code in (("Graphite", "30363D"), ("Ink", "F5F4F0"), ("Fix", "FF3B30")):
        ET.SubElement(palette, "base", name=color, displaycolor="#" + code)
    lid = ET.Element("object", id="10", type="model", name="Face down lid")
    components = ET.SubElement(lid, "components")
    # Pack to a common bed. Rotate the face group together and stand the
    # keeper on its long flat inside face with the cable semicircle vertical.
    if offsets is None:
        offsets = {"Base": (5, 5), "Lid": (61, 5), "Frame": (117, 5),
                   "Keeper": (117, 69) if "Frame" in parts else (61, 5)}
    for index, (name, shape) in enumerate(parts.items(), 2):
        group = "Lid" if name in ("AlphaLoc", "Dot") else name
        color = {"AlphaLoc": 1, "Dot": 2}.get(name, 0)
        obj = ET.SubElement(resources, "object", id=str(index), type="model",
                            name=name, pid="1", pindex=str(color))
        mesh = ET.SubElement(obj, "mesh")
        vertices = ET.SubElement(mesh, "vertices")
        triangles_node = ET.SubElement(mesh, "triangles")
        placed = shape.copy()
        reference = parts[group].copy()
        if group == "Lid" or group.endswith("Keeper"):
            for part in (placed, reference):
                part.rotate(App.Vector(), App.Vector(0, 1, 0), 180 if group == "Lid" else -90)
        bounds = reference.optimalBoundingBox()
        x0, y0 = offsets[group]
        placed.translate(App.Vector(x0-bounds.XMin, y0-bounds.YMin, -bounds.ZMin))
        points, faces = triangles(placed)
        for x, y, z in points:
            ET.SubElement(vertices, "vertex", x=f"{x:.5f}", y=f"{y:.5f}", z=f"{z:.5f}")
        for i, j, k in faces:
            ET.SubElement(triangles_node, "triangle", v1=str(i), v2=str(j), v3=str(k))
        if group == "Lid":
            ET.SubElement(components, "component", objectid=str(index))
        else:
            ET.SubElement(build, "item", objectid=str(index))
    if len(components):
        resources.append(lid)
        ET.SubElement(build, "item", objectid="10")
    with ZipFile(path, "w", compression=ZIP_DEFLATED) as zf:
        for name, payload in (("[Content_Types].xml", CONTENT), ("_rels/.rels", RELS),
                              ("3D/3dmodel.model", ET.tostring(root, encoding="utf-8", xml_declaration=True))):
            zf.writestr(name, payload)
