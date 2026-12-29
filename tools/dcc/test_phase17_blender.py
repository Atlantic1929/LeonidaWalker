"""Run with Blender --background --python test_phase17_blender.py."""
import sys
import bpy
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent))
import blender_bridge as bridge
import lw_exchange as lw
from phase17_fixture import project
import tempfile

p=project()
with tempfile.TemporaryDirectory() as tmp:
    path=str(Path(tmp)/"original.png")
    image=bpy.data.images.new("Original test",width=2,height=2)
    image.filepath_raw=path
    image.file_format="PNG"
    image.save()
    p["assets"][0]["parts"][0]["textureReference"]=path
    bridge.import_project(p)
    obj=next(o for o in bpy.context.scene.objects if o.get("lw_entity")==0)
    material=obj.data.materials[0]
    material.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value=.25
    material.node_tree.nodes["Principled BSDF"].inputs["Alpha"].default_value=.4
    material["lw_alpha_mode"]="BLEND"
    q=bridge.export_project()
    assert Path(q["assets"][0]["parts"][0]["textureReference"])==Path(path)
    assert abs(q["assets"][0]["parts"][0]["roughness"]-.25)<1e-5
    assert abs(q["assets"][0]["parts"][0]["baseColor"][3]-.4)<1e-5
    assert q["assets"][0]["parts"][0]["alphaMode"]=="BLEND"
bridge.import_project(p)
q=bridge.export_project()
assert len(q["assets"][0]["parts"][0]["indices"])==18
assert len(q["collisions"][0]["indices"])==6
assert q["collisions"][0]["surfaceIds"]==["0","0"]
assert q["interiors"][0]["sets"]==["Night"]
assert q["interiors"][0]["portals"][0]["back"]=="office"
assert abs(q["interiors"][0]["rooms"][1]["local"][3]-2)<1e-5
assert abs(q["entities"][0]["matrix"][3]-5)<1e-5
assert any(abs(v[6]-1)<1e-5 for v in q["assets"][0]["parts"][0]["vertices"])
bridge.register()
assert bpy.types.VIEW3D_PT_leonida_project is not None
bridge.unregister()
print("PHASE 17 BLENDER ROUNDTRIP PASS")
