"""Only modify a disposable worktree, never the main or diagnostic checkout."""
from pathlib import Path
import subprocess
import sys

scratch = Path(sys.argv[1]).resolve()
import os
base = os.environ[sys.argv[2]]
git = ["git", "-C", str(scratch)]
if (subprocess.check_output(git+["rev-parse", "HEAD"], text=True).strip() != base
        or subprocess.check_output(git+["branch", "--show-current"], text=True).strip()
        or subprocess.check_output(git+["status", "--porcelain"])):
    sys.exit("fresh detached 727bf9e1 worktree required")
def stage(name, edits):
    path = scratch / ("src/danmaku/Danmaku" + name + ".cpp")
    text = path.read_text(encoding="utf8")
    for old, new in edits:
        if text.count(old) != 1:
            sys.exit("anchor mismatch: " + old)
        text = text.replace(old, new)
    path.write_bytes(('#include "timing.hpp"\n' + text).encode())

stage("Controller", [
    ("const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();", "const qint64 nowMs = playbackPositionMs;"),
    ("bool DanmakuController::rasterizePendingSpritesWithinBudget() {",
     "bool DanmakuController::rasterizePendingSpritesWithinBudget() { stats::Span timing{stats::schedule};"),
])
worker = sys.argv[2] == 'PREVIOUS'
if worker:
    stage("RasterWorker", [
        ("m_work.emplace(", "stats::submitted=stats::now(); m_work.emplace("),
        ("work = std::move(*m_work);", "stats::queue.add(stats::submitted); work = std::move(*m_work);"),
        ("m_resultAvailable.store(true,", "stats::published=stats::now(); m_resultAvailable.store(true,"),
        ("Q_ASSERT(m_busy && m_result);","stats::adopt.add(stats::published); Q_ASSERT(m_busy && m_result);"),
    ])
anchor = "    QImage image(" + ("recipe." if worker else "") + "pixelSize, QImage::Format_RGBA8888_Premultiplied);"
stage("TextSpriteCache", [(anchor,
    "    stats::Span timing{QThread::currentThread()==stats::gui ? stats::guiPaint : stats::workerPaint};\n" + anchor)])

node = scratch / "src/danmaku/DanmakuRenderNodeItem.cpp"
text = node.read_text(encoding="utf8")
anchor = "class DanmakuRenderNode final : public QSGRenderNode, protected QOpenGLExtraFunctions {"
if text.count(anchor) != 1:
    sys.exit("unexpected node definition")
text = '#include "atlas.hpp"\n' + text.replace(anchor, anchor + '\n    friend struct ::AtlasProof;')
node.write_bytes((text + '\n#include "atlas.inc"\n').encode())
