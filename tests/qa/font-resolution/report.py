"""Summarize exact synthetic diagnostics. Exit 3 if any original gate failed or is missing."""
import json
import math
import re
import subprocess
import sys
from pathlib import Path
from xml.etree import ElementTree

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
failed = []


def read(folder, label):
    return (folder / (label + ".log")).read_text(encoding="utf8").splitlines()


def records(log, marker):
    return [json.loads(line.split(marker + " ", 1)[1]) for line in log if marker + " " in line]


def require(ok, message):
    if not ok:
        failed.append(message)


def junit(folder, label, cases=3):
    result = ElementTree.parse(folder / (label + ".xml")).getroot()
    return int(result.attrib["tests"]) == cases and all(
        int(result.attrib[key]) == 0 for key in ("failures", "errors", "skipped"))


def oracle(folder, script, output, *args):
    proc = subprocess.run([sys.executable, "-B", str(here / script), *map(str, args)],
                          stdout=subprocess.PIPE, check=False)
    require(proc.returncode == 0, folder.name + "/" + script)
    if not proc.stdout:
        return {}
    data = json.loads(proc.stdout)
    (folder / output).write_bytes(proc.stdout)
    return data


def stats(values):
    return [sorted(values)[math.ceil(q * len(values)) - 1] for q in (.5, .95, 1)] if values else []


def arm(name):
    folder = root / name
    audit = oracle(folder, "audit.py", "audit.json", folder)
    result = {"offscreen": {k: [v.get("strict"), v.get("checks"), v.get("mismatches")] for k, v in audit.items()},
              "windows": {}, "burst": {}}
    for label in ("windows-burst-1", "windows-gui-first", "windows-worker-first"):
        rows = records(read(folder, label), "PIXEL_AUDIT")
        expected = ([("burst", i) for i in range(32)] if "burst" in label else
                    [(t, i) for i in range(46) for t in
                     ("first-cross", "second-cross", "gui-repeat", "worker-repeat", "ref-vs-gui")])
        complete = [(r["test"], r["index"]) for r in rows] == expected
        ok = junit(folder, label) and complete and all(r["equal"] for r in rows)
        require(ok, name + "/" + label)
        result["windows"][label] = {"strict": ok, "complete": complete, "rows": len(rows),
                                    "different": [[r["test"], r["index"]] for r in rows if not r["equal"]]}
    for label in ("audit-full", "burst-1", "burst-2", "windows-burst-1"):
        log = read(folder, label)
        entries = [line.split("METRIC_TOTAL ", 1)[1] for line in log if "METRIC_TOTAL " in line]
        gpu = [int(m[1]) for line in log if (m := re.search(r"gui_append_us (\d+)", line))]
        sample = {"guiAppendUs": gpu}
        if name == "width":
            require(len(entries) == 1, label + " width coverage")
            if entries:
                sample.update({k: int(v) for k,v in re.findall(r"(\w+) (-?\d+)", entries[0])})
                require(sample.get("calls") == 32 and sample.get("skipped") == 0, label + " width count")
        result["burst"][label] = sample
    result["gl"] = {}
    for prefix, script, filename, count in (("", "check.py", "comparison.json",42),
                                            ("timeline-", "window.py", "timeline.json",46)):
        labels = [prefix + k for k in ("gui", "worker")]
        if all((folder / (label + ".log")).exists() and junit(folder, label, count) for label in labels):
            data = oracle(folder, script, filename, *(folder / (label + ".log") for label in labels))
            result["gl"][script] = data.get("first_frame_equivalent_in_sample", {
                k: [v["first_visible"],v["ids"],v["matching_images"],v["frames"]]
                for k, v in data.items() if isinstance(v,dict) and "first_visible" in v})
        else:
            require(False, name + " GL unavailable " + script)
            result["gl"][script] = None
    return result


def probes(qpa, order, mode):
    folder = root / "probes"
    label = f"{qpa}-{order}-{mode}"
    log = read(folder, label)
    cancel = [s.split("METRIC_CANCEL ",1)[1] for s in log if "METRIC_CANCEL " in s]
    require(len(cancel) == 1, label+" generation cut")
    rows = records(log, "FONT_PROBE")
    images = records(log, "PIXEL_AUDIT")
    keys = ["mixed","ja","ar","ascii","accent","emoji","ja1","ar1"]
    j = keys.index(order)
    keys[0], keys[j] = keys[j], keys[0]
    require(junit(folder, label) and len(images) == 8 and [r["key"] for r in rows] == keys, label)
    require(any(r.get("controlValidated") for r in rows), label+" geometry negative controls")
    for i, (r, pixel) in enumerate(zip(rows, images, strict=True)):
        require((r["qpa"],r["order"],r["mode"],r["index"]) == (qpa,order,mode,i), label+" identity")
        require(pixel["index"] == i and r["equal"] == pixel["equal"] and r["changed"] == pixel["changed"],
                label+" pixels")
    both = lambda r,k: r["worker"][k] and r["gui"][k]
    return {"cancel": cancel, "different": [r["key"] for r in rows if not r["equal"]],
            "probeUnstable": [r["key"] for r in rows if not both(r,"repeat") or not both(r,"lineMatches")],
            "delta": {r["key"]:[k for k,v in r["delta"].items() if v is False] for r in rows if not r["equal"]},
            "guiRunDiff": [r["key"] for r in rows if not r["gui"]["localRunsMatch"]],
            "unresolved": [r["key"] for r in rows if not r["resolved"]],
            "resolvedButDifferent": [r["key"] for r in rows if r["resolved"] and not r["replayEqualsGui"]],
            "guiPlanNs": stats([r["gui"]["planNs"] for r in rows]),
            "payloadBytes": stats([r["gui"]["planBytes"] for r in rows]),
            "workerMetricNs": stats([r["worker"]["beforeNs"] for r in rows]),
            "workerPaintNs": stats([r["worker"]["paintNs"] for r in rows]),
            "workerReplayNs": stats([r["resolveNs"] for r in rows if r["resolved"]])}


result = {}
for name in ("original","width"):
    try:
        result[name] = arm(name)
    except (ValueError, OSError, ElementTree.ParseError, KeyError) as e:
        failed.append(name + " incomplete " + type(e).__name__)
result["probes"] = {}
for platform in ("offscreen","windows"):
    for first in ("mixed","ja","ar"):
        for step in ("none","leading","width"):
            name = f"{platform}-{first}-{step}"
            try:
                result["probes"][name] = probes(platform, first, step)
            except (ValueError, OSError, ElementTree.ParseError, KeyError) as e:
                failed.append(name + " incomplete " + type(e).__name__)
result["failedOrMissing"] = failed
(root / "resolution.json").write_text(json.dumps(result,indent=2)+"\n",encoding="utf8")
print(json.dumps(result,ensure_ascii=True))
sys.exit(3 if failed else 0)
