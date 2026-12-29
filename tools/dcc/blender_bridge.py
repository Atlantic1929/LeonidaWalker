bl_info={"name":"LeonidaWalker Project Bridge","author":"suvyy","version":(0,1,0),"blender":(4,0,0),"category":"Import-Export"}
import bpy
import json
from mathutils import Matrix, Vector
from bpy_extras.io_utils import ImportHelper, ExportHelper
from bpy.props import StringProperty

# Keep this file beside lw_exchange.py and add this directory to Python's path.
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent))
import lw_exchange as lw

def mat(v):
    v=lw.matrix(v)
    return Matrix([v[0:4],v[4:8],v[8:12],[0,0,0,1]])

def flat(m):
    return [float(m[r][c]) for r in range(3) for c in range(4)]

def link(name,data=None):
    o=bpy.data.objects.new(name,data)
    bpy.context.collection.objects.link(o)
    return o

_maps=(("textureReference","Base Color"),("normalTexture","Normal"),
       ("roughnessTexture","Roughness"),("metallicTexture","Metallic"))

def setup_material(material,part):
    material.use_nodes=True
    nodes=material.node_tree.nodes
    links=material.node_tree.links
    shader=nodes.get("Principled BSDF")
    if not shader: return
    shader.inputs["Base Color"].default_value=part.get("baseColor",[1,1,1,1])
    shader.inputs["Alpha"].default_value=part.get("baseColor",[1,1,1,1])[3]
    material["lw_alpha_mode"]=part.get("alphaMode","OPAQUE")
    material["lw_alpha_cutoff"]=part.get("alphaCutoff",.5)
    shader.inputs["Roughness"].default_value=part.get("roughness",1)
    shader.inputs["Metallic"].default_value=part.get("metallic",0)
    for key,socket in _maps:
        path=part.get(key,"")
        if not path or path.startswith("data:"): continue
        try:
            image=bpy.data.images.load(path,check_existing=True)
            tex=nodes.new("ShaderNodeTexImage"); tex.image=image
            tex.label="LW "+socket
            if key!="textureReference": image.colorspace_settings.name="Non-Color"
            output=tex.outputs["Color"]
            if socket=="Normal":
                normal=nodes.new("ShaderNodeNormalMap")
                links.new(output,normal.inputs["Color"]); output=normal.outputs["Normal"]
            links.new(output,shader.inputs[socket])
        except (RuntimeError,TypeError):
            pass  # Keep the original reference in project metadata.

def read_material(material,part):
    if not material or not material.use_nodes: return
    shader=material.node_tree.nodes.get("Principled BSDF")
    if not shader: return
    part["baseColor"]=list(shader.inputs["Base Color"].default_value)
    part["baseColor"][3]=float(shader.inputs["Alpha"].default_value)
    part["alphaMode"]=material.get("lw_alpha_mode",part.get("alphaMode","OPAQUE"))
    part["alphaCutoff"]=float(material.get("lw_alpha_cutoff",part.get("alphaCutoff",.5)))
    part["roughness"]=float(shader.inputs["Roughness"].default_value)
    part["metallic"]=float(shader.inputs["Metallic"].default_value)
    for key,socket in _maps:
        inp=shader.inputs[socket]
        if not inp.is_linked: continue
        node=inp.links[0].from_node
        if node.type=="NORMAL_MAP" and node.inputs["Color"].is_linked:
            node=node.inputs["Color"].links[0].from_node
        if node.type=="TEX_IMAGE" and node.image and node.image.filepath:
            part[key]=bpy.path.abspath(node.image.filepath,library=node.image.library)

def asset_mesh(a):
    verts=[]; faces=[]; materials=[]; uvs=[]; normals=[]; slots=[]
    for p in a["parts"]:
        base=len(verts); verts.extend(v[:3] for v in p["vertices"])
        slot=len(materials); materials.append(p.get("material","default"))
        for i in range(0,len(p["indices"]),3):
            tri=p["indices"][i:i+3]
            faces.append([base+j for j in tri]); slots.append(slot)
            for j in tri:
                v=p["vertices"][j]; uvs.append((v[6],1-v[7])); normals.append(v[3:6])
    mesh=bpy.data.meshes.new(a["name"])
    mesh.from_pydata(verts,[],faces); mesh.update()
    for name in materials:
        material=bpy.data.materials.new(name)
        part=a["parts"][len(mesh.materials)]
        material.diffuse_color=part.get("baseColor",[1,1,1,1])
        setup_material(material,part)
        mesh.materials.append(material)
    for p,s in zip(mesh.polygons,slots): p.material_index=s; p.use_smooth=True
    uv=mesh.uv_layers.new(name="UVMap")
    for loop,co in zip(uv.data,uvs): loop.uv=co
    if normals: mesh.normals_split_custom_set(normals)
    mesh["lw_asset"]=a["id"]
    return mesh

def import_project(p):
    text=bpy.data.texts.get("LeonidaWalker project data") or bpy.data.texts.new("LeonidaWalker project data")
    text.clear(); text.write(json.dumps(p))
    meshes={a["id"]:asset_mesh(a) for a in p.get("assets",[])}
    entities=[]
    for i,e in enumerate(p["entities"]):
        path=e.get("model",""); aid=path[10:] if path.startswith("project://") else ""
        o=link(path or "Entity",meshes.get(aid))
        o["lw_entity"]=i; o.matrix_world=mat(e["matrix"])
        o.hide_set(bool(e.get("hidden") or e.get("removed")))
        entities.append(o)
    for i,e in enumerate(p["entities"]):
        parent=e.get("parent",-1)
        if 0<=parent<len(entities):
            entities[i].parent=entities[parent]
            entities[i].matrix_parent_inverse=Matrix.Identity(4)
            entities[i].matrix_basis=mat(p["entities"][parent]["matrix"]).inverted() @ mat(e["matrix"])
    bpy.context.view_layer.update()
    roots={}
    for a in p.get("interiors",[]):
        root=link(a["name"]); root["lw_interior"]=a["id"]; root.matrix_world=mat(a["world"]); roots[a["id"]]=root
        for r in a["rooms"]:
            o=link(r["name"]); o["lw_room"]=r["id"]; o["lw_interior_id"]=a["id"]
            o.empty_display_type='CUBE'; o.empty_display_size=1
            o.parent=root; o.matrix_parent_inverse=Matrix.Identity(4); o.matrix_basis=mat(r["local"])
            o["lw_half"]=r["half"]
        for t in a["portals"]:
            m=bpy.data.meshes.new("Portal"); m.from_pydata(t["vertices"],[],[(0,1,2,3)]); m.update()
            o=link("Portal",m); o["lw_portal"]=t["id"]; o["lw_interior_id"]=a["id"]; o.matrix_world=mat(a["world"])
            o["lw_front"]=t["front"]; o["lw_back"]=t["back"]
    for i,c in enumerate(p.get("collisions",[])):
        m=bpy.data.meshes.new(c["name"]); idx=c["indices"]
        m.from_pydata(c["vertices"],[],[idx[j:j+3] for j in range(0,len(idx),3)]); m.update()
        o=link(c["name"],m); o["lw_collision"]=i
        owner=c.get("owner",-1)
        if 0<=owner<len(entities):
            o.parent=entities[owner]; o.matrix_parent_inverse=Matrix.Identity(4); o.matrix_basis=mat(c["matrix"])
        else: o.matrix_world=mat(c["matrix"])
        o.display_type='WIRE'; o.hide_set(bool(c.get("hidden")))
    bpy.context.view_layer.update()

def export_project():
    bpy.context.view_layer.update()
    text=bpy.data.texts.get("LeonidaWalker project data")
    if not text: raise ValueError("Import a LeonidaWalker project first")
    p=lw.validate(json.loads(text.as_string()))
    objects=list(bpy.context.scene.objects)
    entity={}
    for o in objects:
        if "lw_entity" in o:
            i=int(o["lw_entity"]); p["entities"][i]["matrix"]=flat(o.matrix_world); entity[i]=o
        if "lw_interior" in o:
            a=next(a for a in p["interiors"] if a["id"]==o["lw_interior"]); a["world"]=flat(o.matrix_world)
    for o in objects:
        if "lw_room" in o or "lw_portal" in o:
            a=next(a for a in p["interiors"] if a["id"]==o["lw_interior_id"])
            root=mat(a["world"])
            if "lw_room" in o:
                r=next(r for r in a["rooms"] if r["id"]==o["lw_room"])
                r["local"]=flat(root.inverted() @ o.matrix_world); r["half"]=list(o["lw_half"])
            else:
                t=next(t for t in a["portals"] if t["id"]==o["lw_portal"])
                if len(o.data.vertices)!=4: raise ValueError("Portal must have four vertices")
                transform=root.inverted() @ o.matrix_world
                t["vertices"]=[list(transform @ v.co) for v in o.data.vertices]
                t["front"]=o.get("lw_front",t["front"]); t["back"]=o.get("lw_back",t["back"])
        if "lw_collision" in o:
            c=p["collisions"][int(o["lw_collision"])]; owner=c.get("owner",-1)
            base=entity[owner].matrix_world if owner in entity else Matrix.Identity(4)
            c["matrix"]=flat(base.inverted() @ o.matrix_world)
            o.data.calc_loop_triangles()
            vertices=[list(v.co) for v in o.data.vertices]
            indices=[i for tri in o.data.loop_triangles for i in tri.vertices]
            if c.get("surfaceIds") and len(c["surfaceIds"])!=len(indices)//3:
                raise ValueError("Collision topology changed; surface IDs must be reassigned")
            c["vertices"]=vertices; c["indices"]=indices
    # Preserve material metadata while rebuilding edited project asset geometry.
    for a in p.get("assets",[]):
        mesh=next((m for m in bpy.data.meshes if m.get("lw_asset")==a["id"]),None)
        if not mesh: continue
        mesh.calc_loop_triangles()
        uv=mesh.uv_layers.active
        groups={}
        for tri in mesh.loop_triangles:
            slot=tri.material_index
            if slot not in groups:
                old=a["parts"][slot] if slot<len(a["parts"]) else {}
                material=mesh.materials[slot] if slot<len(mesh.materials) else None
                groups[slot]={**old,"material":material.name if material else "default","vertices":[],"indices":[]}
                if material:
                    groups[slot]["baseColor"]=list(material.diffuse_color)
                    read_material(material,groups[slot])
            part=groups[slot]
            for li in tri.loops:
                loop=mesh.loops[li]; v=mesh.vertices[loop.vertex_index]
                normal=mesh.corner_normals[li].vector
                tex=uv.data[li].uv if uv else (0,0)
                part["indices"].append(len(part["vertices"]))
                part["vertices"].append([*v.co,*normal,tex[0],1-tex[1]])
        a["parts"]=[groups[k] for k in sorted(groups)]
    return lw.validate(p)

def add_selected_asset(obj):
    import uuid
    if not obj or obj.type!="MESH": raise ValueError("Select a mesh")
    text=bpy.data.texts.get("LeonidaWalker project data") or bpy.data.texts.new("LeonidaWalker project data")
    p=json.loads(text.as_string()) if text.as_string().strip() else {"version":3,"entities":[],"assets":[],"collisions":[],"archetypes":[],"interiors":[]}
    mesh=obj.data
    mesh.calc_loop_triangles()
    uv=mesh.uv_layers.active
    aid=uuid.uuid4().hex
    parts={}
    for tri in mesh.loop_triangles:
        slot=tri.material_index
        if slot not in parts:
            name=mesh.materials[slot].name if slot<len(mesh.materials) and mesh.materials[slot] else "default"
            parts[slot]={"material":name,"vertices":[],"indices":[]}
            if slot<len(mesh.materials): read_material(mesh.materials[slot],parts[slot])
        part=parts[slot]
        for li in tri.loops:
            v=mesh.vertices[mesh.loops[li].vertex_index]
            normal=mesh.corner_normals[li].vector
            tex=uv.data[li].uv if uv else (0,0)
            part["indices"].append(len(part["vertices"]))
            part["vertices"].append([*v.co,*normal,tex[0],1-tex[1]])
    if not parts: raise ValueError("Mesh has no triangles")
    p["assets"].append({"id":aid,"name":obj.name,"source":"Blender","parts":[parts[k] for k in sorted(parts)]})
    index=len(p["entities"])
    p["entities"].append({"model":"project://"+aid,"matrix":flat(obj.matrix_world),"source":-1,"signature":0,
                          "parent":-1,"hidden":False,"removed":False})
    lw.validate(p)
    obj.data["lw_asset"]=aid
    obj["lw_entity"]=index
    text.clear(); text.write(json.dumps(p))

class LWAddAsset(bpy.types.Operator):
    bl_idname="object.leonida_add_asset"; bl_label="Add selected mesh to LeonidaWalker project"
    def execute(self,context):
        try: add_selected_asset(context.active_object)
        except Exception as e: self.report({'ERROR'},str(e)); return {'CANCELLED'}
        return {'FINISHED'}

class LWImport(bpy.types.Operator,ImportHelper):
    bl_idname="import_scene.leonida_project"; bl_label="Import LeonidaWalker project"
    filename_ext=".lwproj"
    filter_glob: StringProperty(default="*.lwproj",options={'HIDDEN'})
    def execute(self,context):
        try: import_project(lw.read(self.filepath))
        except Exception as e: self.report({'ERROR'},str(e)); return {'CANCELLED'}
        return {'FINISHED'}

class LWExport(bpy.types.Operator,ExportHelper):
    bl_idname="export_scene.leonida_project"; bl_label="Export LeonidaWalker project"
    filename_ext=".lwproj"
    filter_glob: StringProperty(default="*.lwproj",options={'HIDDEN'})
    def execute(self,context):
        try: lw.write_new(self.filepath,export_project())
        except Exception as e: self.report({'ERROR'},str(e)); return {'CANCELLED'}
        return {'FINISHED'}

class LWProjectPanel(bpy.types.Panel):
    bl_idname="VIEW3D_PT_leonida_project"
    bl_label="LeonidaWalker Project"
    bl_space_type='VIEW_3D'
    bl_region_type='UI'
    bl_category="Leonida"

    def draw(self,context):
        layout=self.layout
        layout.operator(LWImport.bl_idname,text="Import project",icon='IMPORT')
        layout.operator(LWExport.bl_idname,text="Export project",icon='EXPORT')
        layout.separator()
        row=layout.row()
        row.enabled=context.active_object is not None and context.active_object.type=='MESH'
        row.operator(LWAddAsset.bl_idname,text="Add selected mesh",icon='MESH_DATA')

_classes=(LWImport,LWExport,LWAddAsset,LWProjectPanel)
def register():
    for cls in _classes: bpy.utils.register_class(cls)
def unregister():
    for cls in reversed(_classes): bpy.utils.unregister_class(cls)
if __name__=="__main__": register()
