"""Prepare pristine disposable GUI / one-slot raster trees. No product edits in the checkout."""
from hashlib import sha256
from pathlib import Path
import json
import subprocess
import sys
import tempfile
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
MAIN = '03c080b5b08caac9446f4648b16967850efe7db4'
OLD = '727bf9e1e750d6e5174a1c7d17c698e4f3e89f49'
SLICE = 'fa1e0c6805feaeb1a3f97dd35f13fd67c5498173'
FIXTURE = 'tests/e2e/rendernode_alignment_e2e.cpp'


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT)


def pin_sources(out):
    git('diff', '--exit-code', OLD, MAIN, '--', 'src', 'CMakeLists.txt', 'tests', 'scripts/deps')
    git('merge-base', '--is-ancestor', OLD, SLICE)
    changed = git('diff', '--name-only', OLD, SLICE).decode().splitlines()
    if any(not (p.startswith(('src/danmaku/', 'src/app/ApplicationController.')) or p in
                ('CMakeLists.txt', 'cmake/Tests.cmake', 'tests/unit/danmaku_raster_slice_test.cpp')) for p in changed):
        raise RuntimeError('unexpected slice')
    out.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryFile() as f:
        subprocess.run(['git', '-c', 'core.autocrlf=false', 'archive', '--format=zip', MAIN], cwd=ROOT, stdout=f, check=True)
        with zipfile.ZipFile(f) as archive:
            for arm in ('gui', 'worker'):
                archive.extractall(out / arm)
    subprocess.run(['git', '-c', 'core.autocrlf=false', 'apply', '--whitespace=error', '-'], cwd=out/'worker', check=True,
                   input=git('diff', '--binary', OLD, SLICE))
    for path in changed:
        if path == 'cmake/Tests.cmake':
            continue  # Main retains #113; the slice adds only the unit test declaration.
        if (out/'worker'/path).read_bytes() != git('show', SLICE+':'+path):
            raise RuntimeError('source mismatch '+path)
    cmake = (out/'worker/cmake/Tests.cmake').read_bytes().splitlines(keepends=True)
    if b''.join(l for l in cmake if b'danmaku_raster_slice_test' not in l) != (out/'gui/cmake/Tests.cmake').read_bytes():
        raise RuntimeError('unexpected test registration delta')


    subprocess.run(['git', '-c', 'core.autocrlf=false', 'apply', '--whitespace=error', '-'], cwd=out/'worker', check=True,
                   input=(HERE/'preview.patch').read_text(encoding='utf8').encode())


def instrument(out):
    template = git('show', MAIN+':'+FIXTURE).decode()
    declaration = '    void repackedSpritesMatchFrameImage_data();'
    marker = 'int main(int argc, char **argv) {'
    if template.count(declaration) != 1 or template.count(marker) != 1:
        raise RuntimeError('mismatched fixture')
    # Reuse the production test's real Qt Quick / OpenGL window and foreground oracle.
    fixture = template.split('void RenderNodeAlignmentE2E::repackedSpritesMatchFrameImage() {')[1]
    setup = fixture[fixture.index('    QSurfaceFormat format;'):fixture.index('    DanmakuController controller;')]
    probe = (HERE/'probe.inc').read_text(encoding='utf8').replace('    // INSERT_WINDOW', setup)
    text = template.replace(declaration, '    void firstInk_data();\n    void firstInk();\n'+declaration)
    draw = probe[probe.index('    int pulses = 0;'):probe.index('    const QStringList ids')]
    window = (HERE/'window.inc').read_text(encoding='utf8').replace('    // INSERT_WINDOW', setup).replace('    // INSERT_DRAW', draw)
    text = text.replace(declaration, '    void windowInk_data();\n    void windowInk();\n'+declaration)
    text = text.replace(marker, probe+'\n'+window+'\n'+marker)
    manifest = dict(main=MAIN, old=OLD, slice=SLICE, upstream_source_trees={}, fixtures={}, staged_src_sha256={},
                    preview_patch_sha256=sha256((HERE/'preview.patch').read_text(encoding='utf8').encode()).hexdigest())
    for arm, rev in [('gui', MAIN), ('worker', SLICE)]:
        fixture = out/arm/FIXTURE
        if fixture.read_bytes() != template.encode():
            raise RuntimeError('not a fresh stage')
        source = (('#define INK_WORKER 1\n' if arm == 'worker' else '')+text).encode()
        fixture.write_bytes(source)
        cmake = out/arm/'cmake/Tests.cmake'
        needle = 'rendernode_alignment_e2e PRIVATE niconeon_render Qt6::Test'
        tests = cmake.read_text()
        assert tests.count(needle) == 1
        cmake.write_bytes(tests.replace(needle, needle.replace('Qt6::Test','niconeon_domain Qt6::Test')).encode())
        base = out/arm/'src'
        paths = sorted((f.relative_to(base).as_posix(), f) for f in base.rglob('*') if f.is_file())
        manifest['staged_src_sha256'][arm] = sha256(b''.join(
            name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name, f in paths)).hexdigest()
        manifest['upstream_source_trees'][arm] = git('rev-parse', rev+':src').decode().strip()
        manifest['fixtures'][arm] = sha256(source).hexdigest()
    (out/'source.json').write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf8')


if __name__ == '__main__':
    directory = Path(sys.argv[1]).resolve()
    if directory.is_relative_to(ROOT):
        raise RuntimeError('use a fresh directory outside the checkout')
    pin_sources(directory)
    instrument(directory)
