"""Reproduce the synthetic QML app, apply the small trial diff only in its staging area."""
from pathlib import Path
from hashlib import sha256
import sys, json, subprocess

here=Path(__file__).resolve().parent
root=Path(sys.argv[1]).resolve()
assert not root.is_relative_to(here.parents[2])
app=root/'worker'


def digest(base):
    tree=sorted((f.relative_to(base).as_posix(), f) for f in base.rglob('*') if f.is_file())
    return sha256(b''.join(name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest()


def read(name):
    return (here/name).read_text(encoding='utf8')


pin=json.loads((root/'natural.json').read_bytes())
assert digest(app/'src')==pin['worker']['after']=='37d83a4018b71ba2f67adac8dd9c2c542f401099efa85843243c671fffe6055c'
subprocess.run(['git','-c','core.autocrlf=false','apply','--whitespace=error','-'],input=read('opportunity.patch').encode(),
               cwd=app,check=True)
p=app/'tests/unit/early_contract_test.cpp'
original=json.loads((root/'early.json').read_bytes())
assert sha256(p.read_bytes()).hexdigest()==original['worker']['tests'][p.name]
anchor='    void matchingReservation() {'
source=p.read_text(encoding='utf8')
assert source.count(anchor)==1
p.write_bytes(('#include "natural/Trace.hpp"\n'+source.replace(anchor,read('contracts.inc')+'\n'+anchor)).encode())
(root/'opportunity.json').write_bytes((json.dumps(dict(original=pin,worker=digest(app/'src'),
    tests=sha256(p.read_bytes()).hexdigest(),patch=sha256(read('opportunity.patch').encode()).hexdigest()),indent=2)+'\n').encode())
