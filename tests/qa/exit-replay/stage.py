"""Only modify a disposable worktree, never the main or diagnostic checkout."""
from pathlib import Path
import subprocess
import sys

scratch = Path(sys.argv[1]).resolve()
base = "727bf9e1e750d6e5174a1c7d17c698e4f3e89f49"
git = ["git", "-C", str(scratch)]
if (subprocess.check_output(git+["rev-parse", "HEAD"], text=True).strip() != base
        or subprocess.check_output(git+["branch", "--show-current"], text=True).strip()
        or subprocess.check_output(git+["status", "--porcelain"])):
    sys.exit("fresh detached 727bf9e1 worktree required")
path = scratch / "src/danmaku/DanmakuController.cpp"
text = path.read_text(encoding="utf8")
for old, new in [
    ('#include <QDateTime>', '#include "hooks.hpp"\n#include <QDateTime>'),
    ("const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();",
     "const qint64 nowMs = trial::select ? playbackPositionMs : QDateTime::currentMSecsSinceEpoch();"),
    ("if (m_activeSpriteReferences.contains(demoted))\n                m_textSpriteCache.deferBakedRaster(demoted);",
     """if (m_activeSpriteReferences.contains(demoted)) {
                m_textSpriteCache.deferBakedRaster(demoted);
                if (trial::withdraw) trial::withdraw(*this, demoted);
            }"""),
    ("    auto uploads = m_textSpriteCache.rasterizePendingSprites(kSpriteRasterBudgetPerFrame,",
     """    if (trial::select) trial::select(*this, priorities);
    auto uploads = m_textSpriteCache.rasterizePendingSprites(kSpriteRasterBudgetPerFrame,"""),
    ("    if (uploads.isEmpty()) {", """    if (trial::selected) trial::selected(uploads);
    if (uploads.isEmpty()) {"""),
]:
    if text.count(old) != 1:
        sys.exit("controller anchor mismatch: " + old)
    text = text.replace(old, new)
path.write_bytes(text.encode())

node = scratch / "src/danmaku/DanmakuRenderNodeItem.cpp"
text = node.read_text(encoding="utf8")
anchor = "class DanmakuRenderNode final : public QSGRenderNode, protected QOpenGLExtraFunctions {"
if text.count(anchor) != 1:
    sys.exit("unexpected node definition")
text = '#include "atlas.hpp"\n' + text.replace(anchor, anchor + '\n    friend struct ::AtlasProof;')
node.write_bytes((text + '\n#include "atlas.inc"\n').encode())

# Observe exactly failed attempts, before any later instance changes the mapping.
text = node.read_text(encoding="utf8")
for old, new in [
    ('        page.residents.insert(spriteId);',
     '        page.residents.insert(spriteId);\n        if (FitAudit::current) FitAudit::current->changed = true;'),
    ('        return false;\n    }\n\n    void placeSpriteOnPage',
     '''        if (FitAudit::current) AtlasProof::blocked(*this, spriteId);
        return false;
    }

    void placeSpriteOnPage'''),
]:
    if text.count(old) != 1:
        sys.exit('node anchor mismatch')
    text = text.replace(old, new)
node.write_bytes(text.encode())
