"""Add bounded, per-sprite timing to the pinned QA app in a disposable checkout."""
from pathlib import Path
import subprocess
import tempfile
import shutil
import sys

qa, scratch = (Path(arg).resolve() for arg in sys.argv[1:])
pin = "2ea38bb230c3f022ca7ad141ea2527edf75fc74a"
if (subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=qa, text=True).strip() != pin
        or subprocess.check_output(["git", "status", "--porcelain"], cwd=qa)):
    raise ValueError("supply an unmodified 2ea38bb QA checkout")
main = "727bf9e1e750d6e5174a1c7d17c698e4f3e89f49"
old_main = "3ccd6078887ee5771853a21e0f4d9b6298cd6d88"
if subprocess.check_output(["git", "rev-parse", "HEAD^{tree}"], cwd=scratch, text=True).strip() != (
        "947947708c17c6b8cbd5d6a2172c9afe53e26462"):
    sys.exit("requires the exact main tree including node recovery")
with tempfile.TemporaryDirectory() as tmp:
    copy = Path(tmp) / "observer"
    shutil.copytree(qa / "tests/qa/main-sampler", copy, ignore=shutil.ignore_patterns("__pycache__"))
    script = copy / "apply.py"
    text = script.read_text(encoding="utf8")
    if text.count(old_main) != 1:
        sys.exit("unexpected staging guard")
    script.write_text(text.replace(old_main, main).replace("3ccd607 checkout", "727bf9e checkout"), encoding="utf8")
    subprocess.run([sys.executable, script, scratch], check=True)


def edit(name, old, new):
    path = scratch / "src" / name
    text = path.read_text(encoding="utf8")
    if text.count(old) != 1:
        raise ValueError(f"unexpected anchor in {name}: {old}")
    path.write_text(text.replace(old, new), encoding="utf8")


edit("launch.hpp", "if (!QStringList", """const auto arm = qEnvironmentVariable("NICONEON_QA_QUEUE");
    detail = arm == "trace";
    if ((!detail && arm != "control") || mode != "pages8" || !QStringList""")
edit("receipts.hpp", "inline QHash<quint32, qint64> baked;",
     Path(__file__).with_name("slots.hpp").read_text(encoding="utf8") + "\ninline QHash<quint32, qint64> baked;")
edit("methods.inc", "const auto tick = qa::now();", "const auto tick = qa::now();\n    qa::lastSync = tick;")
edit("methods.inc", "hit.lastSnapshot = tick;", """if (!qa::firstSeen[size_t(id)])
            qa::firstSeen[size_t(id)] = tick;
        hit.lastSnapshot = tick;""")
edit("receipts.hpp", "QJsonArray rows, ids, swaps;", """QJsonArray rows, ids, swaps, queue, history, seen;
    for (int j=1; j<=used; ++j) {
        const auto &a = attempts[j];
        history.append(QJsonArray{qint64(a.sprite),a.started-start,a.ready-start,
                                  a.withdrawn ? a.withdrawn-start : -1,a.reason});
    }""")
edit("receipts.hpp", "        ids.append(", """        seen.append(relative(firstSeen[i]));
        if(detail) {
            const auto key = sprites[i];
            if (key > maxIds) return false;
            const auto &p = produced[key];
            const auto &a = attempts[p.latest];
            queue.append(QJsonArray{relative(p.firstStart),relative(a.started),relative(a.ready),
                                    relative(taken[key]),p.work,p.count,p.withdrawn});
        }
        ids.append(""")
edit("receipts.hpp", 'const QJsonObject data{{"mode", mode},', '''QJsonObject data{{"mode", mode},
                           {"observer",detail ? "trace" : "control"},
                           {"consumer_changes",consumerChanges},{"first_snapshot",seen},{"last_sync",lastSync-start},''')
edit("receipts.hpp", "QSaveFile output(path);", """if(detail) {
        data.insert("queue",queue);
        data.insert("attempts",history);
    }
    QSaveFile output(path);""")
edit("danmaku/DanmakuTextSpriteCache.cpp", "        auto upload = bakeSprite(id, *raster, pixelSize, dpr);",
     """        const auto started = qa::detail ? qa::now() : 0;
        auto upload = bakeSprite(id, *raster, pixelSize, dpr);
        const auto elapsed = qa::detail ? qa::now() - started : 0;""")
edit("danmaku/DanmakuTextSpriteCache.cpp", "qa::bakedNow(upload.spriteId);", """qa::bakedNow(upload.spriteId);
        if (qa::detail) qa::completed(id, started, elapsed);""")
edit("danmaku/DanmakuController.cpp", "held.removeAt(victim);",
     "if (qa::detail) qa::withdraw(demoted, m_activeSpriteReferences.contains(demoted) ? 1 : 2);\n            held.removeAt(victim);")
edit("danmaku/DanmakuController.cpp", "m_textSpriteCache.discardBakedRaster(upload.spriteId);",
     "if (qa::detail) qa::withdraw(upload.spriteId, 3);\n            m_textSpriteCache.discardBakedRaster(upload.spriteId);")
edit("danmaku/DanmakuController.cpp", "m_receivedSpriteUploads.append(upload.spriteId);", """if (qa::detail) qa::recordTake(upload.spriteId);
            m_receivedSpriteUploads.append(upload.spriteId);""")

edit("danmaku/DanmakuController.cpp", "m_observedSpriteConsumerId = consumerId;", """if (m_observedSpriteConsumerId && m_observedSpriteConsumerId != consumerId)
        ++qa::consumerChanges;
    m_observedSpriteConsumerId = consumerId;""")
