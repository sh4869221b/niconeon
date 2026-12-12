"""Fail-closed controls for scope, budget, disjointness, timing and upload provenance."""
import json
from pathlib import Path
import sys
import tempfile

from fit import certificate, ints, validate_failure


def reject(fn):
    try:
        fn()
    except (ValueError, KeyError):
        return
    raise AssertionError("invalid evidence accepted")


def check_output(root):
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp)/"invalid.json"
        for test in ("missing", "ninth_page", "collision", "rotated", "misclassified"):
            doc=json.loads((root/"shelves.full.json").read_bytes())
            rows=doc["packed"]
            if test=="missing":
                rows.pop()
            elif test=="ninth_page":
                doc["page"]=8
            elif test=="collision":
                rows[1][1:3]=rows[0][1:3]
            elif test=="rotated":
                rows[0][3:5]=rows[0][3:5][::-1]
            else:
                doc["ink_only"]=True
            path.write_text(json.dumps(doc),encoding="ascii")
            reject(lambda: certificate(path,False))
    f, = ints(root/"shelves.failed")
    validate_failure(f,1,{"take_ms":409},409,409,1150)
    reject(lambda:validate_failure(dict(f,sealed=0),1,{"take_ms":409},409,409,1150))
    reject(lambda:validate_failure(f,1,{"take_ms":410},409,409,1150))
    reject(lambda:validate_failure(f,1,{"take_ms":409},409,410,1150))
    print("8 negative controls rejected")


if __name__=="__main__":
    check_output(Path(sys.argv[1]))
