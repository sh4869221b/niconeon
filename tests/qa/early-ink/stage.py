"""Stage the measured control and an explicit, independently hashable product-shaped change."""
from pathlib import Path
from hashlib import sha256
import json
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = Path(sys.argv[1]).resolve()
assert not ROOT.is_relative_to(HERE.parents[2])
original = json.loads((ROOT / 'native.json').read_bytes())
assert original['source']['worker'] == 'b6bb47f1ab70ddf0c6a0d26945d27a0428c1d6bae97255f61c74d8941453ce5c'
report = {'main': '03c080b5b08caac9446f4648b16967850efe7db4',
          'control': '86be4b0b3e3f8062f47bf201551ff92cca7c7bac',
          'patch': sha256((HERE/'early.patch').read_text(encoding='utf8').encode()).hexdigest()}


def digest(base):
    tree = sorted((f.relative_to(base).as_posix(), f) for f in base.rglob('*') if f.is_file())
    return sha256(b''.join(name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest()


def modify(path, old, new):
    source = path.read_text(encoding='utf8')
    assert source.count(old) == 1, old
    path.write_bytes(source.replace(old,new).encode())


def template(name):
    return (HERE/name).read_text(encoding='utf8')


def trace(src):
    header = '#include "danmaku/timing.hpp"\n'
    (src/'danmaku/timing.hpp').write_bytes(template('timing.hpp').encode())
    action = src/'danmaku/DanmakuController.cpp'
    job = src/'danmaku/DanmakuRasterWorker.cpp'
    for f in (action,job):
        f.write_bytes(header.encode()+f.read_bytes())
    for token, prefix in [
        ('m_previewBusy = true;', 'EarlyClock::request.mark();'),
        ('m_rasterWorker.submit(m_rasterGeneration, std::move(recipes));','EarlyClock::actual.mark();'),
        ('const bool preview = std::exchange(m_previewBusy, false);',
         'if (m_previewBusy || (!result->uploads.isEmpty() && !result->uploads.front().spriteId)) EarlyClock::claim.mark();'),
        ('const auto index = m_previewTexts.indexOf(recipe.text);', None),
        ('m_pendingSpriteUploads.append(std::move(image));', 'EarlyClock::handoff.mark();'),
        ('m_pendingSpriteUploads.append(std::move(upload));', None)]:
        if prefix:
            modify(action,token,prefix+'\n    '+token)
    modify(action, 'for (auto &upload : result->uploads)\n        m_pendingSpriteUploads.append(std::move(upload));',
           'for (auto &upload : result->uploads) { EarlyClock::handoff.mark(); m_pendingSpriteUploads.append(std::move(upload)); }')
    text=action.read_text(encoding='utf8')
    start=text.rindex('m_rasterWorker.yieldPreview();')
    action.write_bytes((text[:start]+'++EarlyClock::preempt; '+text[start:]).encode())
    for cond,code in [('index < 0 || index >= m_previewImages.size() || recipe.font != m_previewFont',1),
                      ('image.image.size() != recipe.pixelSize || image.image.devicePixelRatio() != recipe.dpr',2)]:
        src_text=action.read_text(encoding='utf8')
        needle=cond+')\n                break;'
        assert 1 <= src_text.count(needle) <= 2
        action.write_bytes(src_text.replace(needle,cond+') { EarlyClock::mismatch.store('+str(code)+'); break; }').encode())
    if 'm_admittedPreview' in action.read_text(encoding='utf8'):
        modify(action,'if (ordered.size() != m_admittedPreview.size()) {',
               'if (ordered.size() != m_admittedPreview.size()) { EarlyClock::mismatch.store(3);')
    modify(job,'const bool preview = work.previewBytes > 0;',
           'const bool preview = work.previewBytes > 0; if (preview) EarlyClock::start.mark();')
    modify(job,'if (m_beforePaint)','if (preview) EarlyClock::sized.mark();\n            if (m_beforePaint)')
    modify(job,'result.uploads.append(DanmakuTextSpriteCache::paint(recipe));',
           'result.uploads.append(DanmakuTextSpriteCache::paint(recipe)); if (preview) EarlyClock::paint.mark();')
    modify(job,'work.recipes.clear();','if (preview && interrupted()) EarlyClock::cancelled.mark();\n        work.recipes.clear();')
    modify(job,'m_resultAvailable.store(true, std::memory_order_release);',
           'if (preview) { EarlyClock::produced.store(int(m_result->uploads.size())); EarlyClock::publish.mark(); }\n            m_resultAvailable.store(true, std::memory_order_release);')


base=ROOT/'worker'
shutil.copytree(base, ROOT/'prior')
strict=base/'tests/unit/danmaku_raster_slice_test.cpp'
shutil.copyfile(strict,strict.with_name('early_strict_test.cpp'))
subprocess.run([sys.executable, '-B', str(HERE.parent/'raster-equality/stage_audit.py'),str(ROOT)],check=True)
modify(strict.with_name('early_strict_test.cpp'),'danmaku_raster_slice_test.moc','early_strict_test.moc')
subprocess.run(['git','-c','core.autocrlf=false','apply','--whitespace=error','-'],
               cwd=base,input=template('early.patch').encode(),check=True)
for arm in ['prior','worker']:
    d=ROOT/arm
    product=d/'src'
    candidate=arm=='worker'
    report[arm]={'action':digest(product)}
    if not candidate:
        assert report[arm]['action']==original['source']['worker']
    trace(product)
    report[arm]['measured']=digest(product)
    unit=d/'tests/unit'
    defns=('#define EARLY_CANDIDATE 1\n' if candidate else '')
    file=unit/'early_contract_test.cpp'
    file.write_bytes((defns+(unit/'danmaku_raster_slice_test.cpp').read_text(encoding='utf8').split('class DanmakuRasterSliceTest :')[0].split('namespace PixelAudit')[0]+template('contracts.inc')).encode())
    service=unit/'application_controller_test.cpp'
    modify(service,'    void previewDoesNotAdvanceOrBypassFilters() {',template('service.inc')+'\n    void previewDoesNotAdvanceOrBypassFilters() {')
    cmake=d/'cmake/Tests.cmake'
    with cmake.open('ab') as f:
        f.write(b'\nniconeon_test(early_contract_test tests/unit/early_contract_test.cpp niconeon_render niconeon_domain)\n')
        if candidate:
            f.write(b'niconeon_test(early_strict_test tests/unit/early_strict_test.cpp niconeon_render)\n')
    fixture=d/'tests/e2e/rendernode_alignment_e2e.cpp'
    assert sha256(fixture.read_bytes()).hexdigest()==original['tests']['worker']
    from surface import adapt
    fixture.write_bytes((defns+adapt(fixture.read_text(encoding='utf8'))).encode())
    report[arm]['tests']={p.name:sha256(p.read_bytes()).hexdigest() for p in (fixture,service,file,unit/'danmaku_raster_slice_test.cpp',cmake)}
    if candidate:
        report[arm]['tests']['early_strict_test.cpp']=sha256(strict.with_name('early_strict_test.cpp').read_bytes()).hexdigest()
(ROOT/'early.json').write_bytes((json.dumps(report,indent=2)+'\n').encode())
print(report)
