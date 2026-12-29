"""Synthetic host test. Run via 3ds Max's Run Script in an empty scene."""
import sys, json, tempfile, traceback, base64
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent))
import lw_exchange as x
import max_bridge as b
from pymxs import runtime as rt
root=Path(tempfile.mkdtemp(prefix="lw-max-test-"))
log=root/"result.txt"
try:
    if int(rt.objects.count)!=0: raise RuntimeError("Use an empty scene for this test")
    from phase17_fixture import project
    affine=[0,-2,0,7, 3,0,0,-4, 0,0,.5,9]
    round_affine=b.from_max(b.to_max(affine))
    assert max(abs(a-c) for a,c in zip(affine,round_affine))<1e-4
    p=project()
    texture=root/"original.png"
    texture.write_bytes(base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jRZkAAAAASUVORK5CYII="))
    for slot in ("textureReference","normalTexture","roughnessTexture","metallicTexture"):
        p["assets"][0]["parts"][0][slot]=str(texture)
    source=root/"source.lwproj"; x.write_new(source,p)
    b.import_project(source)
    node=next(n for n in rt.objects if b.tag(n,"lwAsset")=="shell")
    node.material.materialList[1].roughness=.25
    replacement=root/"replacement.png"
    replacement.write_bytes(texture.read_bytes())
    node.material.materialList[1].base_color_map.filename=str(replacement)
    out=root/"roundtrip.lwproj"; b.export_project(source,out)
    q=x.read(out)
    assert abs(q["entities"][0]["matrix"][3]-5)<1e-4
    assert abs(q["interiors"][0]["rooms"][1]["local"][3]-2)<1e-4
    assert q["interiors"][0]["portals"][0]["front"]=="hall"
    assert q["interiors"][0]["sets"]==["Night"]
    assert len(q["assets"][0]["parts"][0]["indices"])==18
    assert abs(q["assets"][0]["parts"][0]["roughness"]-.25)<1e-4
    assert Path(q["assets"][0]["parts"][0]["textureReference"])==replacement
    for slot in ("normalTexture","roughnessTexture","metallicTexture"):
        assert Path(q["assets"][0]["parts"][0][slot])==texture
    assert len(q["collisions"][0]["indices"])==6
    assert q["collisions"][0]["surfaceIds"]==["0","0"]
    assert abs(q["collisions"][0]["matrix"][3])<1e-4
    assert any(abs(v[6]-1)<1e-4 for v in q["assets"][0]["parts"][0]["vertices"])
    original=rt.box(length=1,width=1,height=1)
    b.add_selected_asset(q,original)
    assert len(q["assets"])==2 and len(q["entities"])==2
    x.write_new(root/"with-original.lwproj",q)
    log.write_text("PASS "+str(out),encoding="utf-8")
except Exception:
    log.write_text(traceback.format_exc(),encoding="utf-8")
