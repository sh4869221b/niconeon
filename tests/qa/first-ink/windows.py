"""On a disposable Windows QA runner only: use the standard runtime with isolated test exes."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

import check
import stage

# The 03c080b5 Windows CI release-windows-binaries archive (outer Actions zip).
EXPECTED = '98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43'


def digest(path):
    with path.open('rb') as src:
        return hashlib.file_digest(src, 'sha256').hexdigest()


def run(archive, ucrt, out):
    if sys.platform != 'win32' or os.environ.get('GITHUB_ACTIONS') != 'true':
        raise RuntimeError('disposable Windows Actions runner required')
    if digest(archive) != EXPECTED:
        raise RuntimeError('require exact Windows runtime artifact 16598159981')
    out.mkdir(exist_ok=False)
    with tempfile.TemporaryDirectory(dir=os.environ['RUNNER_TEMP']) as scratch:
        root = Path(scratch)
        stage.pin_sources(root/'src')
        stage.instrument(root/'src')
        shutil.copyfile(root/'src/source.json', out/'source.json')
        with zipfile.ZipFile(archive) as z:
            inner = z.extract('niconeon-windows-x86_64-binaries.zip', root)
        with zipfile.ZipFile(inner) as z:
            z.extractall(root/'bin')
        bundle = root/'bin/niconeon-windows-x86_64'
        for name in ('Core', 'Gui', 'OpenGL', 'Quick', 'Qml'):
            dll = f'Qt6{name}.dll'
            if digest(ucrt/'bin'/dll) != digest(bundle/dll):
                raise RuntimeError('different Qt binary '+dll)
        shutil.copyfile(ucrt/'bin/Qt6Test.dll', bundle/'Qt6Test.dll')
        # Never run niconeon.exe. Each target uses its own temporary directory.
        paths = {}
        for arm in ('gui', 'worker'):
            src = root/'src'/arm
            subprocess.run(['cmake', '--preset', 'windows-release', '-DNICONEON_BUILD_APP=OFF',
                            '-DNICONEON_BUILD_UI_E2E=ON', '-DBUILD_TESTING=ON'], cwd=src, check=True)
            subprocess.run(['cmake', '--build', '--preset', 'windows-release', '--target',
                            'rendernode_alignment_e2e', '--parallel', '4'], cwd=src, check=True)
            exe = bundle/f'first-ink-{arm}.exe'
            shutil.copyfile(src/'build/windows-release/rendernode_alignment_e2e.exe', exe)
            paths[arm] = exe
        hashes = {f.name: digest(f) for f in [*paths.values(), bundle/'Qt6Test.dll', archive]}
        (out/'binaries.json').write_text(json.dumps(hashes, indent=2)+'\n')
        results = {}
        for arm, exe in paths.items():
            temp = root/arm
            temp.mkdir()
            env = {k: os.environ[k] for k in ('SystemRoot', 'WINDIR', 'SystemDrive')}
            env.update(TEMP=str(temp), TMP=str(temp), PATH=os.environ['SystemRoot']+'\\System32',
                       QML_DISK_CACHE='aot', QT_DISABLE_SHADER_DISK_CACHE='1',
                       QSG_RHI_DISABLE_SHADER_DISK_CACHE='1', QT_OPENGL='software',
                       QT_HASH_SEED='0', QT_SCALE_FACTOR='1', NICONEON_REQUIRE_OPENGL='1',
                       QSG_RHI_BACKEND='opengl')
            results[arm] = subprocess.run([exe, 'firstInk', '-o', f'{out/arm}.log,txt',
                                           '-o', f'{out/arm}.xml,junitxml'], cwd=temp, env=env,
                                          timeout=180, check=False).returncode
        if any(results.values()):
            raise RuntimeError(results)
        value = check.compare(*(check.read((out/f'{a}.log').read_text(encoding='utf8')) for a in paths))
        (out/'comparison.json').write_text(json.dumps(value, indent=2)+'\n')
        return 0 if value['first_frame_equivalent_in_sample'] else 3


if __name__ == '__main__':
    sys.exit(run(*(Path(x).resolve() for x in sys.argv[1:])))
