"""Apply only after 2c3dc610. Isolated test build, no app enablement."""
from pathlib import Path
import hashlib, json, sys
here = Path(__file__).resolve().parent
base = Path(sys.argv[1]).resolve()
assert not base.is_relative_to(here.parents[3])
src = base/'worker/src/danmaku'
def digest(base):
    files = sorted((f.relative_to(base).as_posix(),f) for f in base.rglob('*') if f.is_file())
    return hashlib.sha256(b''.join(name.encode()+b'\0'+hashlib.sha256(f.read_bytes()).digest() for name,f in files)).hexdigest()
info = dict(worker=digest(src.parent),gui=digest(base/'gui/src'))
assert info['worker']=='1c2e5d2bdea1f70ee3a7ac94096d6343f891230d675557560b4e3cd74621f819'
assert info['gui']=='97c5d98f610f782fcedce207b99117c6033c56838b1ec5fd4b3eb08890922be0'

def sub(name,old,new):
    file=src/('Danmaku'+name)
    body=file.read_text(encoding='utf8')
    assert body.count(old)==1,(name,old)
    file.write_bytes(body.replace(old,new).encode())

# No width cache entries for forecasts. Only the normal registration of an
# actual comment can consume a current-generation, already claimed image.
sub('Controller.hpp','    bool m_asyncRaster = false;', '''    bool m_useClaimedWidth = false;
    quint64 m_widthGeneration = 0;
    bool m_asyncRaster = false;''')
sub('Controller.cpp','    m_previewBusy = true;', '''    m_widthGeneration = m_rasterGeneration;
    m_previewBusy = true;''')
# Re-authorize only an exactly checked, already claimed replacement. No
# unrelated generation can attach a width to old work.
sub('Controller.cpp','    m_previewFont=font;', '''    m_previewFont=font;
    if (sameReplacement && m_widthGeneration == generation)
        m_widthGeneration = m_rasterGeneration;''')
sub('Controller.cpp','''        const DanmakuTextSpriteCache::EnsureResult spriteResult =
            m_textSpriteCache.registerSprite(item.text, DanmakuRenderStyle::kTextPixelSize, m_renderDevicePixelRatio);''', '''        const DanmakuSpriteUpload *ready = nullptr;
        if (m_useClaimedWidth && m_widthGeneration == m_rasterGeneration &&
            !m_previewBusy && !m_previewImages.isEmpty()) {
            const auto slot = m_previewTexts.indexOf(item.text);
            if (slot >= 0 && slot < m_previewImages.size())
                ready = &m_previewImages.at(slot);
        }
        const DanmakuTextSpriteCache::EnsureResult spriteResult =
            m_textSpriteCache.registerSprite(item.text, DanmakuRenderStyle::kTextPixelSize,
                                              m_renderDevicePixelRatio, ready, ready ? &m_previewFont : nullptr);''')
sub('TextSpriteCache.hpp','EnsureResult registerSprite(const QString &text, int fontPixelSize, qreal devicePixelRatio);',
    '''EnsureResult registerSprite(const QString &text, int fontPixelSize, qreal devicePixelRatio,
                                const DanmakuSpriteUpload *ready = nullptr, const QFont *preparedFont = nullptr);''')
sub('TextSpriteCache.cpp','                                                                            qreal devicePixelRatio) {\n    const int dprMilli', '''                                                                            qreal devicePixelRatio,
        const DanmakuSpriteUpload *ready, const QFont *preparedFont) {
    const int dprMilli''')
sub('TextSpriteCache.cpp','    const int widthEstimate = ensureWidthEstimate(text, fontPixelSize);', '''    const WidthKey widthKey{text, fontPixelSize};
    if (ready && preparedFont && !m_widthCache.contains(widthKey)) {
        QFont font;
        font.setPixelSize(fontPixelSize);
        const auto dpr = dprMilli / 1000.0;
        const auto width = ready->logicalSize.width();
        if (!ready->spriteId && font == *preparedFont &&
            QFontMetrics(font).fontDpi() == QFontMetrics(*preparedFont).fontDpi() &&
            ready->logicalSize.height() == DanmakuRenderStyle::kItemHeightPx &&
            width >= DanmakuRenderStyle::kMinWidthPx && !ready->image.isNull() &&
            ready->image.size() == rasterPixelSize(width, dpr) && ready->image.devicePixelRatio() == dpr) {
            m_widthCache.insert(widthKey, width);
            Natural::note("reuseWidth", int(id), width);
        }
    }
    const int widthEstimate = ensureWidthEstimate(text, fontPixelSize);''')
# Thread CPU ticks can quantize a short paint to zero on Windows.
sub('RasterWorker.cpp','qint64 consumedCpuNs() {',"""qint64 currentCycles() {
#ifdef Q_OS_WIN
    ULONG64 cycles{};
    if (QueryThreadCycleTime(GetCurrentThread(), &cycles))
        return qint64(cycles);
#endif
    return 0;
}

qint64 consumedCpuNs() {""")
sub('RasterWorker.cpp','        const auto cpu=consumedCpuNs();','        const auto cpu=consumedCpuNs();\n        const auto cycleStart=currentCycles();')
sub('RasterWorker.cpp','cpu>=0 && endCpu>=cpu ? double(endCpu-cpu) : -1.);',
    'cpu>=0 && endCpu>=cpu ? double(endCpu-cpu) : -1.,double(currentCycles()-cycleStart));')
# One isolated test app binary. Only its explicit worker mode can opt in.
sub('Controller.cpp','    connect(&m_rasterWorker, &DanmakuRasterWorker::resultReady,',
    '''    if (m_asyncRaster && qEnvironmentVariable("NICONEON_QA_WIDTH") == "claimed")
        m_useClaimedWidth = true;
    if (m_asyncRaster && qEnvironmentVariableIsSet("NICONEON_QA_WIDTH"))
        Natural::note("widthMode", int(m_useClaimedWidth));
    connect(&m_rasterWorker, &DanmakuRasterWorker::resultReady,''')
info['trial']=digest(src.parent)
for arm in ('worker','gui'):
    unit=base/arm/'tests/unit'
    old=(unit/'fault_test.cpp').read_text(encoding='utf8')
    prelude=old.split('#include "natural/Trace.hpp"')[0]
    setup=old[old.index('    qputenv'):old.index('        QVERIFY(attestGl(&context));')]
    main=old[old.index('int main(int argc'):].replace('fault_test.moc','width_test.moc')
    main=main.replace('    niconeon::configureGraphicsEnvironment();','    entered=Natural::now();\n    niconeon::configureGraphicsEnvironment();')
    main=main.replace('    RenderNodeAlignmentE2E test;', '    qtReady=Natural::now();\n    RenderNodeAlignmentE2E test;')
    file=unit/'width_test.cpp'
    setup=setup[setup.index('    QSurfaceFormat format;'):].replace('    const QSize viewport(1012, 610);','')
    case=(here/'entry.inc').read_text(encoding='utf8').replace('    // INSERT_GL_SETUP',setup)
    file.write_bytes((prelude+(here/'measure.inc').read_text(encoding='utf8')+case+main).encode())
    info[arm+'-driver']=hashlib.sha256(file.read_bytes()).hexdigest()
    with (base/arm/'cmake/Tests.cmake').open('a',encoding='utf8') as f:
        f.write('''
niconeon_test(width_test tests/unit/width_test.cpp niconeon_render niconeon_domain Qt6::GuiPrivate)
if(WIN32)
  target_link_libraries(width_test PRIVATE psapi)
endif()
''')
(base/'width.json').write_text(json.dumps(info,indent=2),encoding='utf8')
run=(base/'run.ps1').read_text(encoding='utf8')
run=run.replace("'worker.exe',","'width-gui.exe','width-worker.exe','worker.exe',")
run=run.replace("'media/sm90001.mp4',","'width.json','width.py','archived.json','media/sm90001.mp4',")
lo,hi=run.index("    $entryOrder='entry'"),run.index("} finally {")
run=run[:lo]+"""    $order=@('gui','jit','images','width')
    if ($Reverse) { [array]::Reverse($order) }
    foreach ($scene in 'known','mixed','unknown','seek','cancel','revoked','drift') {
        foreach ($probe in $order) { Run-Arm "ink-$probe-$scene" $scene 'unit' }
        [array]::Reverse($order)
    }
    $entryOrder='entry'
    $out=$results
    $arms=@('images','width')
    $policy='one'
    if ($Reverse) { [array]::Reverse($arms) }
    foreach ($name in $arms) { New-Item -ItemType Directory -Path "$out/$name" | Out-Null }
    foreach ($sampleName in 'timing','pixels') {
        foreach ($choice in $arms) {
            $results=Join-Path $out $choice
            Run-Arm 'lead' 'late' $sampleName
        }
        [array]::Reverse($arms)
    }
    $results=$out
    foreach ($probe in 'direct','split','thread-direct','thread-split','after-direct','after-split') {
        Run-Arm "font-$probe" 'font' 'unit'
    }
"""+run[hi:]
run=run.replace('Natural observations','Width observations').replace('Run qualify.py','Run width.py')
child=(base/'child.ps1').read_text(encoding='utf8')
child=child.replace('FAULT_JSON|NATIVE_GL','WIDTH_JSON|FAULT_JSON|NATIVE_GL')
child=child.replace('if ($Sample -eq \'unit\') { "$Arm.exe" } else { \'worker.exe\' }',
    '''if ($Arm -like 'ink-gui-*') { 'width-gui.exe' } elseif ($Arm -like 'ink-*' -or $Arm -like 'font-*') { 'width-worker.exe' } elseif ($Sample -ne 'unit') { 'worker.exe' } else { "$Arm.exe" }''')
child=child.replace("-notmatch '^PASS '","-notmatch '^(PASS |QINFO .* WIDTH_JSON )'")
child=child.replace("$child.Environment['NICONEON_HELD_RECEIPT']='one'", """$child.Environment['NICONEON_HELD_RECEIPT']='one'
    $child.Environment['NICONEON_QA_WIDTH']=$(if ($choice -eq 'width') { 'claimed' } else { 'images' })""")
assert run.count("'width-gui.exe'")==2 and 'width-worker.exe' in child
(base/'run.ps1').write_bytes(run.encode())
(base/'child.ps1').write_bytes(child.encode())
