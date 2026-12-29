"""Original two-room fixture. All dimensions are in meters."""
from copy import deepcopy
from lw_exchange import IDENTITY

def translated(x,y,z):
    m=IDENTITY.copy()
    m[3],m[7],m[11]=x,y,z
    return m

def project():
    # A floor and two wall panels, with original UVs and normals.
    vertices=[]; indices=[]
    for corners,normal in [
        ([(-4,-2,0),(4,-2,0),(4,2,0),(-4,2,0)],(0,0,1)),
        ([(-4,2,0),(4,2,0),(4,2,3),(-4,2,3)],(0,-1,0)),
        ([(-4,-2,0),(-4,2,0),(-4,2,3),(-4,-2,3)],(1,0,0))]:
        n=len(vertices)
        for pos,uv in zip(corners,[(0,0),(1,0),(1,1),(0,1)]):
            vertices.append([*pos,*normal,*uv])
        indices.extend(n+i for i in (0,1,2,0,2,3))
    part={"material":"Original plaster","baseColor":[.7,.5,.3,1],
          "metallic":0,"roughness":.8,"alphaMode":"OPAQUE",
          "vertices":vertices,"indices":indices}
    collision={"name":"Floor collision","owner":0,"matrix":IDENTITY.copy(),
               "material":0,"vertices":[[-4,-2,0],[4,-2,0],[4,2,0],[-4,2,0]],
               "indices":[0,1,2,0,2,3],"surfaceIds":["0","0"]}
    return {"version":3,"assets":[{"id":"shell","name":"Two-room shell","source":"Synthetic",
                                    "parts":[part]}],
            "entities":[{"model":"project://shell","matrix":translated(5,2,1),
                         "parent":-1,"source":-1,"signature":0,"interior":"inside",
                         "room":"hall","entitySet":"Night","hidden":False,"removed":False}],
            "interiors":[{"id":"inside","name":"Original interior","world":translated(5,2,1),
                          "rooms":[{"id":"hall","name":"Hall","local":translated(-2,0,1.5),"half":[2,2,1.5]},
                                   {"id":"office","name":"Office","local":translated(2,0,1.5),"half":[2,2,1.5]}],
                          "portals":[{"id":"door","front":"hall","back":"office",
                                      "vertices":[[0,-1,0],[0,1,0],[0,1,2],[0,-1,2]]}],
                          "sets":["Night"]}],
            "collisions":[collision],"archetypes":[]}
