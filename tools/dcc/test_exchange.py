import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parent))
import lw_exchange as x
import tempfile
m=[0.,-2.,0.,10., 3.,0.,0.,-4., 0.,0.,4.,8.]
assert all(abs(a-b)<1e-6 for a,b in zip(x.multiply(m,x.inverse(m)),x.IDENTITY))
p={"version":3,"entities":[{"matrix":m}],"assets":[],"interiors":[],"archetypes":[]}
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/"roundtrip.lwproj"
    x.write_new(path,p)
    assert x.read(path)==p
    try: x.write_new(path,p)
    except FileExistsError: pass
    else: raise AssertionError("Existing file overwritten")
print("Interchange tests passed")
