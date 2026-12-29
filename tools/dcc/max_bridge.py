"""3ds Max 2024 project bridge. Run show_panel() inside the Max Python host.

Coordinates are Z-up. Project distances are meters, Max distances are system units.
Exports always create a new project file.
"""
import json
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import lw_exchange as lw
from pymxs import runtime as rt

def units():
    return float(rt.units.decodeValue("1m"))

def to_max(v):
    s=units()
    return rt.matrix3(*(rt.point3(v[c],v[4+c],v[8+c]) for c in range(3)),
                      rt.point3(v[3]*s,v[7]*s,v[11]*s))

def from_max(m):
    rows=[m.row1,m.row2,m.row3,m.row4]; s=units()
    return [float(getattr(rows[c],("x","y","z")[r]))/(s if c==3 else 1)
            for r in range(3) for c in range(4)]

def prop(node,key,value):
    rt.setUserProp(node,key,str(value))

def tag(node,key):
    v=rt.getUserProp(node,key)
    return None if v is None else str(v)

def mesh_node(name,vertices,indices):
    s=units()
    node=rt.mesh(vertices=rt.Array(*(rt.point3(*(x*s for x in v[:3])) for v in vertices)),
                 faces=rt.Array(*(rt.point3(*(i+1 for i in indices[j:j+3]))
                                  for j in range(0,len(indices),3))))
    node.name=name
    return node

def make_material(part):
    mat=rt.PhysicalMaterial(name=part["material"])
    color=part.get("baseColor",[1,1,1,1])
    mat.base_color=rt.color(*(max(0,min(255,x*255)) for x in color[:3]))
    mat.roughness=part.get("roughness",1)
    mat.metalness=part.get("metallic",0)
    if part.get("alphaMode")=="BLEND": mat.transparency=1-color[3]
    for key,slot,enabled in (("textureReference","base_color_map","base_color_map_on"),
                             ("normalTexture","bump_map","bump_map_on"),
                             ("roughnessTexture","roughness_map","roughness_map_on"),
                             ("metallicTexture","metalness_map","metalness_map_on")):
        path=part.get(key,"")
        if not path or path.startswith("data:") or not Path(path).is_file(): continue
        texture=rt.bitmapTexture(filename=path)
        if key=="normalTexture":
            normal=rt.Normal_Bump(); normal.normal_map=texture; texture=normal
        rt.setProperty(mat,rt.Name(slot),texture)
        rt.setProperty(mat,rt.Name(enabled),True)
    return mat

def read_material(mat,part):
    if not rt.isKindOf(mat,rt.PhysicalMaterial): return
    color=mat.base_color
    part["baseColor"]=[color.r/255,color.g/255,color.b/255,part.get("baseColor",[1,1,1,1])[3]]
    if part.get("alphaMode")=="BLEND": part["baseColor"][3]=1-float(mat.transparency)
    part["roughness"]=float(mat.roughness)
    part["metallic"]=float(mat.metalness)
    for key,slot in (("textureReference","base_color_map"),("normalTexture","bump_map"),
                     ("roughnessTexture","roughness_map"),("metallicTexture","metalness_map")):
        texture=rt.getProperty(mat,rt.Name(slot))
        if texture is not None and hasattr(texture,"normal_map"): texture=texture.normal_map
        if texture is not None and hasattr(texture,"filename"): part[key]=str(texture.filename)

def asset_node(a):
    vertices=[]; faces=[]; slots=[]; uvs=[]
    for slot,part in enumerate(a["parts"]):
        base=len(vertices); vertices.extend(part["vertices"])
        ix=part["indices"]
        for j in range(0,len(ix),3):
            faces.extend(base+n for n in ix[j:j+3]); slots.append(slot+1)
    node=mesh_node(a["name"],vertices,faces)
    rt.setNumTVerts(node,len(vertices),False)
    rt.buildTVFaces(node)
    for i,v in enumerate(vertices,1): rt.setTVert(node,i,rt.point3(v[6],1-v[7],0))
    for j in range(0,len(faces),3):
        rt.setTVFace(node,j//3+1,rt.point3(*(i+1 for i in faces[j:j+3])))
    mats=rt.MultiMaterial(numsubs=len(a["parts"]))
    for i,part in enumerate(a["parts"],1):
        mat=make_material(part)
        mats.materialList[i]=mat
    node.material=mats
    for j,slot in enumerate(slots,1): rt.setFaceMatID(node,j,slot)
    prop(node,"lwAsset",a["id"])
    return node

def mesh_data(node):
    """Extract corner UVs and normals in object space, in project meters."""
    mesh=rt.snapshotAsMesh(node)
    s=units()
    result={}
    for face in range(1,int(rt.getNumFaces(mesh))+1):
        f=rt.getFace(mesh,face)
        ids=[int(f.x),int(f.y),int(f.z)]
        slot=int(rt.getFaceMatID(mesh,face))-1
        vertices,indices=result.setdefault(slot,([],[]))
        tv=rt.getTVFace(mesh,face) if int(rt.getNumTVerts(mesh)) else None
        for corner,idx in enumerate(ids):
            v=rt.getVert(mesh,idx); n=rt.getNormal(mesh,idx)
            uv=rt.getTVert(mesh,int((tv.x,tv.y,tv.z)[corner])) if tv is not None else None
            indices.append(len(vertices))
            vertices.append([v.x/s,v.y/s,v.z/s,n.x,n.y,n.z,
                             uv.x if uv is not None else 0,1-uv.y if uv is not None else 0])
    return result

def export_asset(node, asset):
    from copy import deepcopy
    parts=[]
    for slot,(vertices,indices) in sorted(mesh_data(node).items()):
        if slot<0: raise ValueError("Invalid material slot")
        part=deepcopy(asset["parts"][slot]) if slot<len(asset["parts"]) else {"material":"Material "+str(slot+1)}
        mat=node.material
        if mat is not None:
            try:
                if hasattr(mat,"materialList"): mat=mat.materialList[slot+1]
                if mat is not None:
                    part["material"]=str(mat.name)
                    if rt.isKindOf(mat,rt.PhysicalMaterial): read_material(mat,part)
                    else:
                        color=mat.diffuse
                        part["baseColor"]=[color.r/255,color.g/255,color.b/255,part.get("baseColor",[1,1,1,1])[3]]
            except (AttributeError,RuntimeError,IndexError):
                pass
        part["vertices"]=vertices; part["indices"]=indices
        parts.append(part)
    if not parts: raise ValueError("Empty asset mesh")
    return parts

def add_selected_asset(project, node):
    if node is None:
        raise ValueError("Select an original mesh in 3ds Max")
    import uuid
    aid="max-"+uuid.uuid4().hex
    asset={"id":aid,"name":str(node.name),"source":"3ds Max","parts":[]}
    asset["parts"]=export_asset(node,asset)
    project.setdefault("assets",[]).append(asset)
    project["entities"].append({"model":"project://"+aid,"matrix":from_max(node.transform),
                                "source":-1,"signature":0,"parent":-1,"hidden":False,"removed":False})

def import_project(path):
    p=lw.read(path); entities={}
    for i,e in enumerate(p["entities"]):
        model=e.get("model","")
        aid=model[10:] if model.startswith("project://") else ""
        a=next((a for a in p.get("assets",[]) if a["id"]==aid),None)
        node=asset_node(a) if a else rt.Point()
        node.name="LW entity "+str(i); node.transform=to_max(e["matrix"])
        prop(node,"lwEntity",i); entities[i]=node
        if e.get("hidden") or e.get("removed"): rt.hide(node)
    for i,e in enumerate(p["entities"]):
        parent=e.get("parent",-1)
        if parent in entities:
            entities[i].parent=entities[parent]
            entities[i].transform=to_max(e["matrix"])
    for a in p.get("interiors",[]):
        root=rt.Point(); root.name=a["name"]; root.transform=to_max(a["world"])
        prop(root,"lwRoot",a["id"])
        for r in a["rooms"]:
            n=rt.Point(); n.name=r["name"]; n.parent=root
            n.transform=to_max(lw.multiply(a["world"],r["local"]))
            prop(n,"lwRoom",r["id"]); prop(n,"lwInterior",a["id"])
            prop(n,"lwHalf",json.dumps(r["half"]))
        for t in a["portals"]:
            n=mesh_node("Portal",t["vertices"],[0,1,2,0,2,3])
            n.parent=root; n.transform=to_max(a["world"])
            prop(n,"lwPortal",t["id"]); prop(n,"lwInterior",a["id"])
            prop(n,"lwFront",t["front"]); prop(n,"lwBack",t["back"])
    for i,c in enumerate(p.get("collisions",[])):
        n=mesh_node(c["name"],c["vertices"],c["indices"]); owner=c.get("owner",-1)
        if owner in entities: n.parent=entities[owner]
        m=lw.multiply(p["entities"][owner]["matrix"],c["matrix"]) if owner in entities else c["matrix"]
        n.transform=to_max(m); prop(n,"lwCollision",i)
    return p

def export_project(original_path,new_path):
    p=lw.read(original_path)
    interiors={a["id"]:a for a in p.get("interiors",[])}
    objects=list(rt.objects)
    assets={a["id"]:a for a in p.get("assets",[])}
    edited={}
    for node in objects:
        i=tag(node,"lwEntity")
        if i is not None: p["entities"][int(i)]["matrix"]=from_max(node.transform)
        iid=tag(node,"lwRoot")
        if iid in interiors: interiors[iid]["world"]=from_max(node.transform)
    for node in objects:
        aid=tag(node,"lwAsset")
        if aid in assets:
            parts=export_asset(node,assets[aid])
            if aid in edited and edited[aid]!=parts:
                raise ValueError("Instances of asset "+aid+" have different mesh edits; use a unique asset")
            edited[aid]=parts
        iid=tag(node,"lwInterior"); rid=tag(node,"lwRoom"); tid=tag(node,"lwPortal")
        if iid in interiors and rid is not None:
            a=interiors[iid]; r=next(r for r in a["rooms"] if r["id"]==rid)
            r["local"]=lw.multiply(lw.inverse(a["world"]),from_max(node.transform))
            half=tag(node,"lwHalf")
            if half: r["half"]=json.loads(half)
        if iid in interiors and tid is not None:
            a=interiors[iid]; t=next(t for t in a["portals"] if t["id"]==tid)
            local=lw.multiply(lw.inverse(a["world"]),from_max(node.transform))
            mesh=rt.snapshotAsMesh(node); verts=[]
            for j in range(1,int(rt.getNumVerts(mesh))+1):
                v=rt.getVert(mesh,j); xyz=[v.x/units(),v.y/units(),v.z/units()]
                verts.append([sum(local[r*4+k]*xyz[k] for k in range(3))+local[r*4+3] for r in range(3)])
            if len(verts)!=4: raise ValueError("Portal requires four vertices")
            t["vertices"]=verts; t["front"]=tag(node,"lwFront") or t["front"]; t["back"]=tag(node,"lwBack") or t["back"]
        i=tag(node,"lwCollision")
        if i is not None:
            c=p["collisions"][int(i)]; owner=c.get("owner",-1); m=from_max(node.transform)
            c["matrix"]=lw.multiply(lw.inverse(p["entities"][owner]["matrix"]),m) if owner>=0 else m
            parts=mesh_data(node); vertices=[]; indices=[]
            for _,(vs,ix) in sorted(parts.items()):
                offset=len(vertices); vertices.extend(v[:3] for v in vs)
                indices.extend(offset+j for j in ix)
            if not indices: raise ValueError("Empty collision mesh")
            c["vertices"]=vertices; c["indices"]=indices
            if c.get("surfaceIds") and len(c["surfaceIds"])!=len(indices)//3:
                raise ValueError("Collision topology changed; surface IDs must be reassigned")
    for aid,parts in edited.items(): assets[aid]["parts"]=parts
    lw.write_new(new_path,p)

def show_panel():
    """Open a modeless Max tool window. Keep the source project as the metadata template."""
    from PySide2 import QtWidgets
    import qtmax
    class Panel(QtWidgets.QDialog):
        def __init__(self):
            super().__init__(qtmax.GetQMaxMainWindow())
            self.setWindowTitle("LeonidaWalker Project Bridge")
            self.setMinimumWidth(420)
            self.resize(480,260)
            layout=QtWidgets.QVBoxLayout(self)
            heading=QtWidgets.QLabel("Project interchange")
            layout.addWidget(heading)
            layout.addWidget(QtWidgets.QLabel("Import into an empty scene. Export writes a new project file."))
            self.source=QtWidgets.QLineEdit(); layout.addWidget(self.source)
            self.source.setPlaceholderText("Source .lwproj")
            def button(label,fn):
                b=QtWidgets.QPushButton(label); layout.addWidget(b); b.clicked.connect(fn)
            def browse():
                path,_=QtWidgets.QFileDialog.getOpenFileName(self,"Choose project","","LeonidaWalker (*.lwproj)")
                if path: self.source.setText(path)
            def run(fn):
                try: fn(); self.status.setText("Completed")
                except Exception as exc: self.status.setText(str(exc))
            def save():
                path,_=QtWidgets.QFileDialog.getSaveFileName(self,"New project","","LeonidaWalker (*.lwproj)")
                if path:
                    if not self.added: export_project(self.source.text(),path)
                    else:
                        import tempfile
                        with tempfile.TemporaryDirectory() as d:
                            intermediate=Path(d)/"edited.lwproj"
                            export_project(self.source.text(),intermediate)
                            project=lw.read(intermediate)
                            for node in self.added: add_selected_asset(project,node)
                            lw.write_new(path,project)
            self.added=[]
            def add():
                if rt.selection.count!=1: raise ValueError("Select one original mesh")
                node=rt.selection[0]
                if node not in self.added: self.added.append(node)
                self.status.setText("Queued "+str(node.name))
            button("Choose source",browse)
            button("Import project",lambda:run(lambda:import_project(self.source.text())))
            button("Queue selected original mesh",lambda:run(add))
            button("Export edited project",lambda:run(save))
            self.status=QtWidgets.QLabel("Ready"); self.status.setWordWrap(True); layout.addWidget(self.status)
    global _panel
    _panel=Panel(); _panel.show()
