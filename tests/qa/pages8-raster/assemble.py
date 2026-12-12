"""Reuse the exact archive, launcher, collector and scope of the previous Windows study."""
from pathlib import Path
import shutil
import sys

qa, kit = map(Path, sys.argv[1:])
root = Path(__file__).resolve().parent
for name in ("fixed.py", "split.py", "ledger.py", "pair.py", "README.md"):
    shutil.copyfile(root / name, kit / name)
shutil.copyfile(qa / "analyze.py", kit / "analyze.py")
runner = (qa / "run.py").read_text(encoding="utf8")
def change(before, after):
    global runner
    if runner.count(before) != 1:
        raise ValueError("unexpected launcher anchor")
    runner = runner.replace(before, after)

change("from analyze import MODES", "from ledger import observe")
change('env["NICONEON_QA_ATLAS_MODE"] = args.mode', '''env["NICONEON_QA_ATLAS_MODE"] = "pages8"
        env["NICONEON_QA_QUEUE"] = args.observer''')
change('    errors = []', '    errors = []\n    diagnostic = None')
change('            result = inspect(payload)', '''            result = inspect(payload)
            diagnostic = observe(payload, args.output / "ids.csv")
            if payload["observer"] != args.observer:
                errors.append("wrong observation mode")''')
change('payload["mode"] != args.mode', 'payload["mode"] != "pages8"')
change('"qa_mode": args.mode', '"qa_mode":"pages8", "observer":args.observer, "diagnostic":diagnostic')
change('parser.add_argument("--mode", choices=MODES, default="pages8")',
       'parser.add_argument("--observer", choices=("control","trace"), required=True)')
(kit / "run.py").write_text(runner, encoding="utf8")
