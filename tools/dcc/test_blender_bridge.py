import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent))
import blender_bridge as b
import lw_exchange as x
from copy import deepcopy
I=x.IDENTITY
p={"version":3,"entities":[{"model":"project://a","matrix":I.copy(),"hidden":False}],
"assets":[{"id":"a","name":"Triangle","source":"test","parts":[{"material":"brick","vertices":[[0,0,0,0,0,1,0,0],[1,0,0,0,0,1,1,0],[0,1,0,0,0,1,0,1]],"indices":[0,1,2]}]}],
"interiors":[{"id":"in","name":"Interior","world":I.copy(),"rooms":[{"id":"r","name":"Room","local":I.copy(),"half":[2,2,2]}],"portals":[],"sets":[]}],
"collisions":[{"name":"box","owner":0,"matrix":I.copy(),"vertices":[[0,0,0],[1,0,0],[0,1,0]],"indices":[0,1,2]}],"archetypes":[]}
b.import_project(deepcopy(p))
for o in b.bpy.context.scene.objects:
    if "lw_entity" in o: o.location.x=7
b.bpy.context.view_layer.update()
q=b.export_project()
assert abs(q["entities"][0]["matrix"][3]-7)<1e-5
assert len(q["assets"][0]["parts"][0]["vertices"])==3
assert q["interiors"][0]["rooms"][0]["id"]=="r"
assert len(q["collisions"])==1
assert abs(q["collisions"][0]["matrix"][3])<1e-5
b.bpy.ops.mesh.primitive_cube_add()
b.add_selected_asset(b.bpy.context.active_object)
assert len(b.export_project()["assets"])==2
b.register(); b.unregister()
print("BLENDER BRIDGE ROUNDTRIP PASSED")
