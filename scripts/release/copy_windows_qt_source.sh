#!/usr/bin/env bash
# Must run before windeployqt adjusts deployment paths in copied QtCore DLLs.
set -euo pipefail
[[ $# -eq 2 ]] || { echo "usage: $0 <license-directory> <qt-prefix>" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
source_dir="$2/share/niconeon/windows-qt-source"
/usr/bin/python3 - "$source_dir" "$2" "$here/../deps" "${NICONEON_WINDOWS_QT_EVIDENCE_MODE:-}" <<'PY'
import hashlib, pathlib, re, sys
source, prefix, deps = map(pathlib.Path, sys.argv[1:4])
mode = sys.argv[4]
def verify(manifest, root):
    seen = set()
    for line in manifest.read_text().splitlines():
        if not line.strip():
            continue
        m = re.fullmatch(r'([0-9a-f]{64}) [ *](.+)', line)
        if not m:
            raise SystemExit('malformed Qt manifest')
        name = m[2]
        path = pathlib.PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts or '\\' in name or name in seen:
            raise SystemExit('unsafe/duplicate Qt manifest path')
        target = root / path
        if not target.resolve().is_relative_to(root.resolve()):
            raise SystemExit('Qt manifest path escapes its root')
        if not target.is_file() or hashlib.sha256(target.read_bytes()).hexdigest() != m[1]:
            raise SystemExit('Qt evidence/runtime mismatch: ' + str(target))
        seen.add(name)
    if not seen:
        raise SystemExit('empty Qt manifest')
    return seen
common = ('PKGBUILD', 'PKGBUILD.upstream', 'README.txt', 'package-inventory.txt',
          'runtime.sha256', 'qt-sources.sha256', 'windows-qt-recipe.sha256')
signature = 'mingw-w64-ucrt-x86_64-qt6-base-6.12.1-2-any.pkg.tar.zst.sig'
if mode == 'source-rebuild':
    specific = ('build_windows_qt.sh', 'build.log', 'CMakeCache.txt', 'packages.sha256')
elif mode in ('', 'msys2-prebuilt'):
    specific = ('published-package.sha256', 'published.BUILDINFO', 'install.log',
                'signature-policy.txt', signature)
else:
    raise SystemExit('unrecognized Windows Qt evidence mode')
for name in common + specific:
    if not (source / name).is_file():
        raise SystemExit('missing Qt evidence: ' + name)
evidence = verify(source / 'evidence.sha256', source)
actual = {'./' + p.relative_to(source).as_posix() for p in source.rglob('*')
          if p.is_file() and p.name != 'evidence.sha256'}
if evidence != actual:
    raise SystemExit('incomplete Qt evidence manifest')
verify(deps / 'windows-qt-recipe.sha256', source / 'recipe')
if mode in ('', 'msys2-prebuilt'):
    if (source / 'signature-policy.txt').read_text().splitlines() != ['PackageRequired PackageTrustedOnly']:
        raise SystemExit('published Qt package signature policy mismatch')
    pin = (deps / 'windows-qt-prebuilt.sha256').read_text()
    if (source / 'published-package.sha256').read_text() != pin:
        raise SystemExit('published Qt package pin mismatch')
    matches = [line for line in pin.splitlines()
               if re.fullmatch(r'[0-9a-f]{64} [ *]' + re.escape(signature), line)]
    if len(matches) != 1 or hashlib.sha256((source / signature).read_bytes()).hexdigest() != matches[0][:64]:
        raise SystemExit('published Qt package signature mismatch')
    recipe = (source / 'recipe' / 'PKGBUILD').read_bytes()
    if any((source / name).read_bytes() != recipe for name in ('PKGBUILD', 'PKGBUILD.upstream')):
        raise SystemExit('published Qt recipe copies do not match the pinned recipe')
    buildinfo = (source / 'published.BUILDINFO').read_text().splitlines()
    expected_fields = ('pkgname = mingw-w64-ucrt-x86_64-qt6-base', 'pkgver = 6.12.1-2',
                       'pkgbuild_sha256sum = ' + hashlib.sha256(recipe).hexdigest())
    for field in expected_fields:
        key = field.split(' = ', 1)[0] + ' = '
        if [line for line in buildinfo if line.startswith(key)] != [field]:
            raise SystemExit('published Qt package recipe/version mismatch')

expected = '\n'.join((deps / 'windows-qt-sources.sha256').read_text().splitlines()) + '\n'
if (source / 'qt-sources.sha256').read_text() != expected:
    raise SystemExit('Qt source pins mismatch')
verify(source / 'qt-sources.sha256', source)
names = verify(source / 'runtime.sha256', prefix)
if not {'bin/Qt6Core.dll', 'bin/Qt6Network.dll'} <= names or any(not n.endswith('.dll') for n in names):
    raise SystemExit('incomplete QtBase DLL manifest')
if not list((source / 'LICENSES').glob('*')):
    raise SystemExit('missing Qt licenses')
PY
mkdir -p "$1/windows-qt-source"
cp -R "$source_dir/." "$1/windows-qt-source/"
