"""Instrument only the pinned CPU fixture after the pristine timeline stage has completed."""
from pathlib import Path
from hashlib import sha256
import json
import sys

HERE = Path(__file__).resolve().parent
STAGE = Path(sys.argv[1]).resolve()
PARENT = '86c67d6d9559540b35e6199fae0957b4235ed866'
meta = json.loads((STAGE/'source.json').read_bytes())
assert meta['preview_patch_sha256'] == '95cc8c91a4152d32d89fa0e2ee3020a4fad135e735b94ad8e7f840fd1fb58da2'
assert meta['staged_src_sha256']['worker'] == 'b6bb47f1ab70ddf0c6a0d26945d27a0428c1d6bae97255f61c74d8941453ce5c'
assert meta['main'] == '03c080b5b08caac9446f4648b16967850efe7db4'
path = STAGE/'worker/tests/unit/danmaku_raster_slice_test.cpp'
digest = sha256(path.read_bytes()).hexdigest()
assert digest == 'be46cc299dc45ae6cd75c356c45cad759aecde26d1f2f0a949dd295f27321d05'
source = path.read_text(encoding='utf8')
assert source.splitlines()[323].strip() == 'QCOMPARE(upload.image, expected[next++].image);'
assert source.count('class DanmakuRasterSliceTest : public QObject') == 1
source = source.replace('class DanmakuRasterSliceTest : public QObject',
                        (HERE/'metrics.inc').read_text(encoding='utf8')+'\nclass DanmakuRasterSliceTest : public QObject')
decl = '    void stopDoesNotWaitForPaint();'
assert source.count(decl)==1
source = source.replace(decl, decl+'''
    void pixelDiagnosticsControls();
    void pixelSourceOrder_data();
    void pixelSourceOrder();''')
prior = '            QCOMPARE(upload.spriteId, firstScene->instances[2 * next].spriteId);'
assert source.count(prior)==1
source = source.replace(prior, '''            const auto sample = PixelAudit::compare("burst", int(next), upload, expected[next]);
'''+prior)
compare = '            QCOMPARE(upload.image, expected[next++].image);'
assert source.count(compare)==1
source = source.replace(compare,compare+'''
            QVERIFY(sample["equal"].toBool());''')
source = source.replace('QTEST_MAIN(DanmakuRasterSliceTest)',
                        (HERE/'controls.inc').read_text(encoding='utf8')+'\nQTEST_MAIN(DanmakuRasterSliceTest)')
path.write_bytes(source.encode())
report = dict(base=PARENT, original_test_sha256=digest, test_sha256=sha256(path.read_bytes()).hexdigest(),
              preprocessed_worker_src_sha256=meta['staged_src_sha256']['worker'])
(STAGE/'diagnostic.json').write_bytes((json.dumps(report,indent=2)+'\n').encode())
print(report)
