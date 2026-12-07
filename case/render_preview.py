"""Shaded preview PNG of the case parts, rendered off-screen with VTK (installed with CadQuery)."""
import os
import sys

import vtk
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import case_model as cm  # noqa: E402

OUT = os.path.dirname(os.path.abspath(__file__))
TILE = (560, 420)


def render_tile(shape, cam_dir, title, color=(0.32, 0.34, 0.38), extra=None, view_up=None):
    ren = vtk.vtkRenderer()
    ren.SetBackground(0.94, 0.95, 0.96)
    for shp, col in [(shape, color)] + (extra or []):
        poly = shp.val().toVtkPolyData(0.05, 0.2)
        normals = vtk.vtkPolyDataNormals()
        normals.SetInputData(poly)
        normals.SetFeatureAngle(35)
        mapper = vtk.vtkPolyDataMapper()
        mapper.SetInputConnection(normals.GetOutputPort())
        actor = vtk.vtkActor()
        actor.SetMapper(mapper)
        actor.GetProperty().SetColor(*col)
        actor.GetProperty().SetSpecular(0.15)
        ren.AddActor(actor)
        edges = vtk.vtkFeatureEdges()
        edges.SetInputConnection(normals.GetOutputPort())
        edges.BoundaryEdgesOn(); edges.FeatureEdgesOn(); edges.SetFeatureAngle(35)
        edges.ManifoldEdgesOff(); edges.NonManifoldEdgesOff()
        em = vtk.vtkPolyDataMapper(); em.SetInputConnection(edges.GetOutputPort()); em.ScalarVisibilityOff()
        ea = vtk.vtkActor(); ea.SetMapper(em); ea.GetProperty().SetColor(0.08, 0.08, 0.1); ea.GetProperty().SetLineWidth(1.2)
        ren.AddActor(ea)
    cam = ren.GetActiveCamera()
    cam.SetFocalPoint(0, 0, 0)
    cam.SetPosition(*cam_dir)
    cam.SetViewUp(*(view_up or (0, 1, 0)))
    ren.ResetCamera()
    cam.Zoom(1.25)
    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.AddRenderer(ren)
    win.SetSize(*TILE)
    win.Render()
    w2i = vtk.vtkWindowToImageFilter(); w2i.SetInput(win); w2i.Update()
    png = vtk.vtkPNGWriter()
    tmp = os.path.join(OUT, "_tile.png")
    png.SetFileName(tmp); png.SetInputConnection(w2i.GetOutputPort()); png.Write()
    im = Image.open(tmp).convert("RGB")
    os.remove(tmp)
    ImageDraw.Draw(im).text((10, 8), title, fill=(30, 30, 30))
    return im


if __name__ == "__main__":
    bezel, shell, leg = cm.make_bezel(), cm.make_back_shell(), cm.make_leg()
    for name, s in (("bezel", bezel), ("back_shell", shell), ("leg", leg)):
        v = s.val()
        bb = v.BoundingBox()
        print(f"{name:11s} valid={v.isValid()} solids={len(s.solids().vals())} "
              f"size={bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm vol={v.Volume()/1000:.1f} cm3")

    # bezel: Z=0 is the front face, +Z backwards -> front view camera at -Z
    tiles = [
        render_tile(bezel, (-0.6, 0.45, -1.0), "Bezel - front"),
        render_tile(bezel, (0.6, 0.45, 1.0), "Bezel - back (display drops in here)"),
        render_tile(shell, (0.6, 0.5, 1.0), "Back shell - inside, ESP32 board (purple) face down on ribs",
                    extra=[(cm.make_esp_mock(), (0.45, 0.2, 0.55))]),
        render_tile(shell, (-0.6, 0.45, -1.0), "Back shell - outside (leg socket, vents, BOOT/RST, USB)"),
    ]
    # assembled clock standing on a table (grey slab), side view and rear 3/4 view
    import cadquery as cq
    table = cq.Workplane("XY").box(160, 140, 3, centered=(True, True, False)).translate((0, 30, -3))
    parts = [(cm.place_on_table(bezel), (0.25, 0.27, 0.3)),
             (cm.place_on_table(cm.to_case(shell)), (0.4, 0.42, 0.46)),
             (cm.place_on_table(leg), (0.6, 0.62, 0.66)),
             (cm.place_on_table(cm.make_display_mock()), (0.05, 0.08, 0.16))]
    tiles.append(render_tile(table, (1.0, 0.0, 0.25), "Standing on a table - side view (15 deg lean)",
                             color=(0.8, 0.8, 0.78), extra=parts, view_up=(0, 0, 1)))
    tiles.append(render_tile(table, (0.9, 1.3, 0.8), "Standing on a table - from behind (plug-in leg)",
                             color=(0.8, 0.8, 0.78), extra=parts, view_up=(0, 0, 1)))
    sheet = Image.new("RGB", (TILE[0] * 3, TILE[1] * 2), (255, 255, 255))
    for i, t in enumerate(tiles):
        sheet.paste(t, ((i % 3) * TILE[0], (i // 3) * TILE[1]))
    path = os.path.join(OUT, "case_preview.png")
    sheet.save(path)
    print("wrote", path)
