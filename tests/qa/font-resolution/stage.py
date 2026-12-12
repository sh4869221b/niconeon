"""Add the metric-order arm only to the disposable worker tree. No application target."""
from hashlib import sha256
from pathlib import Path
import json
import sys

here = Path(__file__).resolve().parent
stage = Path(sys.argv[1]).resolve()
root = stage / "worker"
src = root / "src"
unit = root / "tests/unit"
test = unit / "danmaku_raster_slice_test.cpp"
cpp = src / "danmaku/DanmakuRasterWorker.cpp"
hpp = cpp.with_suffix(".hpp")
cmake = root / "cmake/Tests.cmake"
pristine = stage / "strict.cpp"


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def tree():
    paths = sorted((x.relative_to(src).as_posix(), x) for x in src.rglob("*") if x.is_file())
    return sha256(b"".join(name.encode()+b"\0"+sha256(x.read_bytes()).digest() for name,x in paths)).hexdigest()


def change(path, before, after):
    data = path.read_text(encoding="utf8")
    if data.count(before) != 1:
        raise RuntimeError(f"not the pinned input: {path.name}")
    path.write_bytes(data.replace(before, after).encode())


origin = tree()
assert origin == "b6bb47f1ab70ddf0c6a0d26945d27a0428c1d6bae97255f61c74d8941453ce5c"
assert digest(pristine) == "be46cc299dc45ae6cd75c356c45cad759aecde26d1f2f0a949dd295f27321d05"
assert digest(test) == "1e673793d9a19cdee7d557bc397e69cfe63194936cb304e53f11a8dde8b1b09b"
assert digest(cpp) == "14c3203e837cb9f1918d610b9d202ef7bcf049bf9e20331a056af60151b29f1e"
assert digest(hpp) == "32be1e39e5703a0fa68a9ceb78efc8de8febd432d43cea9f91d1dbe42362ae41"
bare = unit / "width_cpu.cpp"
bare.write_bytes(pristine.read_bytes())
change(bare, '"danmaku_raster_slice_test.moc"', '"width_cpu.moc"')
change(hpp, '    const BeforePaint m_beforePaint;', '''    const BeforePaint m_beforePaint;
    friend class FontProbeTest;
    // Scalar QA counters only. No text, font, image or additional result slots.
    std::atomic<quint64> m_metricCalls{0}, m_metricNs{0}, m_metricSkipped{0}, m_metricDifferent{0};''')
change(cpp, '#include <utility>', '#include <utility>\n#include <QElapsedTimer>')
point = '            if (preview && !DanmakuTextSpriteCache::sizePreview(recipe, work.previewBytes))'
change(cpp, point, '''            // The preview path already measures locally. For ordinary short keys,
            // exercise the same script lookup before QPainter as on the GUI.
            // The original dimensions, request, admission and paint remain authoritative.
            if (!preview) {
                if (recipe.text.size() <= 128) {
                    QElapsedTimer timer;
                    timer.start();
                    const int measured = DanmakuTextSpriteCache::measureWidth(recipe.text, recipe.font);
                    m_metricNs.fetch_add(timer.nsecsElapsed(), std::memory_order_relaxed);
                    m_metricCalls.fetch_add(1, std::memory_order_relaxed);
                    if (measured != recipe.logicalSize.width())
                        m_metricDifferent.fetch_add(1, std::memory_order_relaxed);
                } else {
                    m_metricSkipped.fetch_add(1, std::memory_order_relaxed);
                }
            }
''' + point)
point = '    QSignalSpy wakes(&control.m_rasterWorker, &DanmakuRasterWorker::resultReady);'
change(test, point, point + '''
    qint64 guiAppendUs = -1;
    const auto metricReport = qScopeGuard([&] {
        const auto &worker = control.m_rasterWorker;
        qInfo() << "METRIC_TOTAL calls" << worker.m_metricCalls.load() << "ns" << worker.m_metricNs.load()
                << "different" << worker.m_metricDifferent.load() << "skipped" << worker.m_metricSkipped.load()
                << "guiAppendUs" << guiAppendUs;
    });''')
point = '    const auto appendUs = elapsed.nsecsElapsed() / 1000;'
change(test, point, point + '\n    guiAppendUs = appendUs;')
point = '    QCOMPARE(gate.attempts.load(), distinct);'
change(test, point, point + '''
    QCOMPARE(control.m_rasterWorker.m_metricCalls.load(), quint64(distinct));
    QCOMPARE(control.m_rasterWorker.m_metricSkipped.load(), quint64(0));''')
probe = unit / "font_probe_test.cpp"
probe.write_bytes((here / "font_probe_test.inc").read_text(encoding="utf8").replace(
    "// INSERT_METRICS", (here.parent / "raster-equality/metrics.inc").read_text(encoding="utf8")).encode())
point = 'niconeon_test(danmaku_raster_slice_test tests/unit/danmaku_raster_slice_test.cpp niconeon_render)'
change(cmake, point, point + '''
niconeon_test(width_cpu tests/unit/width_cpu.cpp niconeon_render)
niconeon_test(font_probe_test tests/unit/font_probe_test.cpp niconeon_render)''')
meta = {"audit": "40564820f9ed97982b4ece637275df37433d9b97", "before": origin, "after": tree(),
        "worker_max_extra_utf16": 128, "staged": {x.relative_to(root).as_posix(): digest(x)
                                                for x in (cpp,hpp,test,bare,probe,cmake)}}
(stage / "font.json").write_bytes((json.dumps(meta, indent=2)+"\n").encode())
print(json.dumps(meta))
