"""Shared LeonidaWalker project interchange helpers. Z-up, column vectors, 3x4 row-major."""
import json
import math
from pathlib import Path

IDENTITY = [1.,0.,0.,0., 0.,1.,0.,0., 0.,0.,1.,0.]

def matrix(value):
    if len(value) != 12 or not all(isinstance(x,(int,float)) and math.isfinite(x) for x in value):
        raise ValueError("Invalid affine matrix")
    return list(value)

def multiply(a,b):
    a,b=matrix(a),matrix(b)
    return [sum(a[r*4+k]*b[k*4+c] for k in range(3))+(a[r*4+3] if c==3 else 0)
            for r in range(3) for c in range(4)]

def inverse(m):
    a,b,c,x,d,e,f,y,g,h,i,z=matrix(m)
    det=a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g)
    if abs(det)<1e-9: raise ValueError("Singular matrix")
    v=[(e*i-f*h)/det,(c*h-b*i)/det,(b*f-c*e)/det,
       (f*g-d*i)/det,(a*i-c*g)/det,(c*d-a*f)/det,
       (d*h-e*g)/det,(b*g-a*h)/det,(a*e-b*d)/det]
    return [q for r in range(3) for q in
            (*v[r*3:r*3+3],-sum(v[r*3+k]*[x,y,z][k] for k in range(3)))]

def validate(p):
    if p.get("version")!=3 or not isinstance(p.get("entities"),list):
        raise ValueError("Expected a version 3 LeonidaWalker project")
    for e in p["entities"]: matrix(e["matrix"])
    for a in p.get("interiors",[]):
        matrix(a["world"])
        for r in a["rooms"]: matrix(r["local"])
    for a in p.get("assets",[]):
        for part in a["parts"]:
            if any(len(v)!=8 or not all(math.isfinite(x) for x in v) for v in part["vertices"]):
                raise ValueError("Invalid vertex")
            if len(part["indices"])%3 or any(i<0 or i>=len(part["vertices"]) for i in part["indices"]):
                raise ValueError("Invalid indices")
    return p

def read(path):
    return validate(json.loads(Path(path).read_text(encoding="utf-8-sig")))

def write_new(path,p):
    validate(p)
    with open(path,"x",encoding="utf-8") as f:
        json.dump(p,f,ensure_ascii=False,allow_nan=False,separators=(",",":"))
