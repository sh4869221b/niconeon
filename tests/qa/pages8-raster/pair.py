"""Run a native pages8 observer pair without changing workload or rendering policy."""
import argparse
import json
from pathlib import Path
from types import SimpleNamespace
from analyze import names
from ledger import observe
from split import check


def compare(root):
    from run import digest, inspect
    data, receipts = {}, {}
    for arm in ("control", "trace"):
        folder = root / arm
        raw = folder / "app-profile.json"
        r = json.loads((folder / "summary.json").read_text(encoding="utf8"))
        x = json.loads(raw.read_bytes())
        check(not r["diagnostic_collection_errors"] and r["app_profile_sha256"] == digest(raw))
        check(x["observer"] == r["observer"] == arm and inspect(x) == r["summary"] and
              observe(x) == r["diagnostic"])
        data[arm], receipts[arm] = x, r
    a, b = data.values()
    ca, cb = receipts.values()
    check(all(a[k] == b[k] for k in ("overlay","rate","gl_version","gl_renderer","mode")))
    check(all(ca[k] == cb[k] for k in ("source","candidate_archive_sha256","fixture_sha256","exe_sha256")))
    result = {"same_admission_order": a["admitted"] == b["admitted"],
              "same_source_order": a["emitted"] == b["emitted"], "arms": receipts,
              "formal_performance_gate": False}
    for label, field in (("admission",5), ("first_bake",6), ("node",7), ("placement",8), ("gl",3)):
        one, two = ({name for name,row in zip(names(x["rate"]),x["ids"],strict=True) if row[field] > 0}
                    for x in (a,b))
        result[label] = dict(equal=one == two, only_control=sorted(one-two), only_trace=sorted(two-one))
    return result


if __name__ == "__main__":
    from run import run
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("candidate_archive", "video", "output"):
        parser.add_argument(field, type=lambda val: Path(val).resolve())
    parser.add_argument("--reverse", action="store_true")
    parser.add_argument("--rate", type=int, choices=(40,400), default=400)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    failed = False
    for observer in (("trace","control") if args.reverse else ("control","trace")):
        failed |= run(SimpleNamespace(**{**vars(args),"output":args.output / observer,"observer":observer}))
    if failed:
        raise SystemExit("incomplete evidence, see each arm's summary.json")
    pair = compare(args.output)
    (args.output / "pair.json").write_text(json.dumps(pair, indent=2), encoding="utf8")
    print("same admitted IDs", pair["admission"]["equal"], "same GL IDs", pair["gl"]["equal"])
