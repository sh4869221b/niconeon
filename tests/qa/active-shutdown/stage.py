"""Insert blocking observation points only in a disposable Windows source archive."""
import hashlib
from pathlib import Path
import sys

TAPS = (
    ("src/storage/Store.cpp", 'return std::unexpected(sqlError(QStringLiteral("save ng user"), query));', "Insert"),
    ("src/comments/CommentTimeline.cpp", 'result.emitComments.append(comment);', "Comment"),
    ("src/danmaku/DanmakuUpdateWorker.cpp", '{m_changedMask.data() + first, size_t(size)}, m_simdMode);', "Chunk"),
)
source = Path(sys.argv[1]).resolve()
if source == Path.cwd().resolve() or (source / ".git").exists():
    raise SystemExit("stage only in an archive")
for name, anchor, stage in TAPS:
    path = source / name
    before = path.read_bytes()
    if before.count(anchor.encode()) != 1:
        raise SystemExit(f"unexpected checkpoint site in {name}")
    probe = f"\n        activeqa::checkpoint(activeqa::Operation::{stage});".encode()
    after = b'#include "OperationTap.hpp"\n' + before.replace(anchor.encode(), anchor.encode() + probe)
    path.write_bytes(after)
    print(name, hashlib.sha256(before).hexdigest(), hashlib.sha256(after).hexdigest(), stage)
