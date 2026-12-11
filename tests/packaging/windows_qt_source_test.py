#!/usr/bin/env python3
"""Offline tests of the unchanged Windows Qt source copier with synthetic pins."""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipIf(os.name == "nt", "Run shell fixture tests on Linux or MSYS Python")
class WindowsQtSourceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="windows-qt-source-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.prefix = self.root / "qt prefix"
        self.source = self.prefix / "share/niconeon/windows-qt-source"
        self.source.mkdir(parents=True)
        self.deps = self.root / "scripts/deps"
        self.deps.mkdir(parents=True)
        self.script = self.root / "scripts/release/copy_windows_qt_source.sh"
        self.script.parent.mkdir()
        shutil.copyfile(ROOT / "scripts/release/copy_windows_qt_source.sh", self.script)
        self.destination = self.root / "license destination"
        for name in ("PKGBUILD", "PKGBUILD.upstream", "README.txt", "build_windows_qt.sh",
                     "build.log", "CMakeCache.txt", "package-inventory.txt", "packages.sha256",
                     "LICENSES/LGPL-3.0.txt", "recipe/PKGBUILD", "recipe/platform.patch",
                     "qtbase-everywhere-src-6.12.1.tar.xz"):
            path = self.source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("synthetic fixture: " + name)
        recipe = self.manifest(self.source / "recipe", ["PKGBUILD", "platform.patch"])
        qt = self.manifest(self.source, ["qtbase-everywhere-src-6.12.1.tar.xz"])
        for name, content in (("windows-qt-recipe.sha256", recipe), ("qt-sources.sha256", qt)):
            (self.deps / ("windows-qt-sources.sha256" if name == "qt-sources.sha256" else name)).write_text(content)
            (self.source / name).write_text(content)
        (self.prefix / "bin").mkdir()
        for name in ("Qt6Core.dll", "Qt6Network.dll"):
            (self.prefix / "bin" / name).write_bytes(("fake DLL " + name).encode())
        (self.source / "runtime.sha256").write_text(
            self.manifest(self.prefix, ["bin/Qt6Core.dll", "bin/Qt6Network.dll"]))
        self.refresh()

    @staticmethod
    def manifest(root, names):
        return "".join(hashlib.sha256((root / name).read_bytes()).hexdigest()
                       + "  " + name + "\n" for name in names)

    def refresh(self):
        names = sorted("./" + p.relative_to(self.source).as_posix()
                       for p in self.source.rglob("*")
                       if p.is_file() and p.name != "evidence.sha256")
        (self.source / "evidence.sha256").write_text(self.manifest(self.source, names))

    def run_copier(self, success=False, mode="source-rebuild"):
        result = subprocess.run(["bash", str(self.script), str(self.destination), str(self.prefix)],
                                capture_output=True, text=True,
                                env=dict(os.environ, NICONEON_WINDOWS_QT_EVIDENCE_MODE=mode))
        if success:
            self.assertEqual(result.returncode, 0, result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertFalse((self.destination / "windows-qt-source").exists())

    def prebuilt_fixture(self):
        for name in ("build_windows_qt.sh", "build.log", "CMakeCache.txt", "packages.sha256"):
            (self.source / name).unlink()
        recipe = (self.source / "recipe/PKGBUILD").read_bytes()
        for name in ("PKGBUILD", "PKGBUILD.upstream"):
            (self.source / name).write_bytes(recipe)
        self.sig = self.source / "mingw-w64-ucrt-x86_64-qt6-base-6.12.1-2-any.pkg.tar.zst.sig"
        self.sig.write_bytes(b"synthetic detached signature")
        pin = ("0" * 64 + " *" + self.sig.name.removesuffix(".sig") + "\n"
               + self.manifest(self.source, [self.sig.name]))
        (self.deps / "windows-qt-prebuilt.sha256").write_text(pin)
        (self.source / "published-package.sha256").write_text(pin)
        (self.source / "published.BUILDINFO").write_text(
            "pkgname = mingw-w64-ucrt-x86_64-qt6-base\n"
            "pkgver = 6.12.1-2\n"
            "pkgbuild_sha256sum = " + hashlib.sha256(recipe).hexdigest() + "\n")
        (self.source / "signature-policy.txt").write_text("PackageRequired PackageTrustedOnly\n")
        (self.source / "install.log").write_text("synthetic verification record")
        self.refresh()

    def test_published_probe_accepts_matching_recipe_and_signature(self):
        self.prebuilt_fixture()
        self.run_copier(success=True, mode="msys2-prebuilt")

    def test_standard_mode_accepts_the_signed_package_evidence(self):
        self.prebuilt_fixture()
        self.run_copier(success=True, mode="")

    def test_explicit_source_mode_does_not_accept_prebuilt_evidence(self):
        self.prebuilt_fixture()
        self.run_copier()

    def test_standard_mode_does_not_accept_source_build_evidence(self):
        self.run_copier(mode="")

    def test_unknown_evidence_mode_fails(self):
        self.run_copier(mode="misspelled")

    def test_probe_rejects_replaced_signature_even_if_manifest_is_regenerated(self):
        self.prebuilt_fixture()
        self.sig.write_bytes(b"not the pinned signature")
        self.refresh()
        self.run_copier(mode="msys2-prebuilt")

    def test_probe_rejects_relabelled_package_pin(self):
        self.prebuilt_fixture()
        (self.source / "published-package.sha256").write_text("wrong archive")
        self.refresh()
        self.run_copier(mode="msys2-prebuilt")

    def test_probe_rejects_wrong_recipe_in_buildinfo(self):
        self.prebuilt_fixture()
        path = self.source / "published.BUILDINFO"
        path.write_text(path.read_text().split("pkgbuild_sha256sum = ")[0]
                        + "pkgbuild_sha256sum = " + "0" * 64 + "\n")
        self.refresh()
        self.run_copier(mode="msys2-prebuilt")

    def test_probe_rejects_nonrequired_or_untrusted_signatures(self):
        self.prebuilt_fixture()
        for policy in ("PackageOptional PackageTrustedOnly", "PackageRequired PackageTrustAll"):
            (self.source / "signature-policy.txt").write_text(policy + "\n")
            self.refresh()
            self.run_copier(mode="msys2-prebuilt")

    def test_probe_rejects_changed_dll(self):
        self.prebuilt_fixture()
        (self.prefix / "bin/Qt6Core.dll").write_bytes(b"not the signed DLL")
        self.run_copier(mode="msys2-prebuilt")

    def run_download_fixture(self, cache, payload):
        script = (ROOT / "scripts/deps/install_windows_qt_prebuilt.sh").read_text()
        start = script.index("fetch_pinned() {")
        end = script.index("\n}\n", start) + len("\n}\n")
        downloads = self.root / "cache"
        downloads.mkdir()
        work = self.root / "work"
        work.mkdir()
        candidate = downloads / "qt-input.tar"
        if cache is not None:
            candidate.write_bytes(cache)
        output = self.root / "qt-input.tar"
        calls = self.root / "network"
        fetch = work / "fetch.sh"
        fetch.write_text("#!/usr/bin/env bash\nset -euo pipefail\n"
                         + script[start:end]
                         + 'curl() { echo called > "$calls"; printf %s "$payload" > "${@: -2:1}"; }\n'
                         + 'fetch_pinned https://example.invalid "$output" "$digest"\n')
        expected = b"verified Qt input"
        env = dict(os.environ, work=str(work), downloads=str(downloads),
                   calls=str(calls), output=str(output), payload=payload,
                   digest=hashlib.sha256(expected).hexdigest())
        result = subprocess.run(["bash", str(fetch)], env=env, capture_output=True, text=True)
        return result, calls, output, candidate, expected

    def test_prebuilt_download_cache_hit_is_checked(self):
        result, calls, output, _, expected = self.run_download_fixture(b"verified Qt input", "unused")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(calls.exists())
        self.assertEqual(output.read_bytes(), expected)

    def test_corrupt_download_cache_is_replaced_only_with_expected_bytes(self):
        result, calls, output, candidate, expected = self.run_download_fixture(b"corrupt", "verified Qt input")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(calls.exists())
        self.assertEqual(output.read_bytes(), expected)
        self.assertEqual(candidate.read_bytes(), expected)

    def test_wrong_remote_bytes_are_not_promoted_to_cache(self):
        result, calls, output, candidate, _ = self.run_download_fixture(None, "wrong")
        self.assertNotEqual(result.returncode, 0)
        self.assertTrue(calls.exists())
        self.assertFalse(output.exists())
        self.assertFalse(candidate.exists())

    def run_builder_fixture(self, base_version="6.12.1-2", declarative_version="6.12.1-1", tools_version="6.12.1-1"):
        builder = self.deps / "build_windows_qt.sh"
        shutil.copyfile(ROOT / "scripts/deps/build_windows_qt.sh", builder)
        mock = self.root / "mock-bin"
        mock.mkdir()
        (mock / "pacman").write_text(
            '#!/usr/bin/env bash\n'
            'case "${2:-}" in\n'
            '  mingw-w64-ucrt-x86_64-qt6-base) printf "%s %s\\n" "$2" "$QTBASE_VERSION" ;;\n'
            '  mingw-w64-ucrt-x86_64-qt6-declarative) printf "%s %s\\n" "$2" "$QTDECL_VERSION" ;;\n'
            '  mingw-w64-ucrt-x86_64-qt6-tools) printf "%s %s\\n" "$2" "$QTTOOLS_VERSION" ;;\n'
            '  "") echo "fixture 1" ;;\n'
            '  *) exit 91 ;;\nesac\n')
        payload = b"synthetic upstream recipe\n"
        digest = hashlib.sha256(payload).hexdigest()
        (self.deps / "windows-qt-recipe.sha256").write_bytes(
            (digest + "  PKGBUILD\r\n").encode())
        (self.deps / "windows-qt-sources.sha256").write_bytes(
            ("0" * 64 + "  qtbase-everywhere-src-6.12.1.tar.xz\r\n").encode())
        log = self.root / "curl-urls"
        (mock / "curl").write_text(
            '#!/usr/bin/env bash\n'
            'url="${@: -1}"; output="${@: -2:1}"\n'
            'printf "%s\\n" "$url" >> "$CURL_TEST_LOG"\n'
            '[[ "$url" != *$\'\\r\'* ]] || exit 3\n'
            'printf "synthetic upstream recipe\\n" > "$output"\n')
        for executable in mock.iterdir():
            executable.chmod(0o755)
        environment = dict(os.environ, MSYSTEM="UCRT64", MINGW_PREFIX="/ucrt64",
                           QTBASE_VERSION=base_version, QTDECL_VERSION=declarative_version,
                           QTTOOLS_VERSION=tools_version,
                           NICONEON_WINDOWS_QT_WORK_DIR=str(self.root / "build-cache"),
                           CURL_TEST_LOG=str(log), PATH=str(mock) + os.pathsep + os.environ["PATH"])
        result = subprocess.run(["bash", str(builder)], env=environment,
                                capture_output=True, text=True)
        return result, log

    def test_builder_crlf_manifests_keep_checksums_enforced(self):
        # Exercise the real builder with the audited package pair, without
        # network or Windows tools. The intentionally wrong Qt source must fail.
        result, log = self.run_builder_fixture()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("PKGBUILD: OK", result.stdout)
        self.assertIn("qtbase-everywhere-src-6.12.1.tar.xz: FAILED", result.stdout)
        urls = log.read_bytes().splitlines()
        self.assertEqual(len(urls), 2)
        self.assertNotIn(b"\r", log.read_bytes())
        self.assertTrue(urls[0].endswith(b"/PKGBUILD"))
        self.assertTrue(urls[1].endswith(b"/qtbase-everywhere-src-6.12.1.tar.xz"))

    def test_builder_rejects_newer_qtbase_before_download(self):
        result, log = self.run_builder_fixture(base_version="6.12.1-3")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("qt6-base (expected 6.12.1-2;", result.stderr)
        self.assertFalse(log.exists())

    def test_builder_rejects_unreviewed_qtdeclarative_before_download(self):
        result, log = self.run_builder_fixture(declarative_version="6.12.1-2")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("qt6-declarative (expected 6.12.1-1;", result.stderr)
        self.assertFalse(log.exists())

    def test_builder_rejects_unreviewed_qttools_before_download(self):
        result, log = self.run_builder_fixture(tools_version="6.12.1-2")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("qt6-tools (expected 6.12.1-1;", result.stderr)
        self.assertFalse(log.exists())

    def run_postinstall_fixture(self, include_core=True, archive_version="6.12.1-2",
                                installed_version="6.12.1-2"):
        builder = (ROOT / "scripts/deps/build_windows_qt.sh").read_text()
        # Execute the real postinstall block, redirecting its fixed MSYS prefix
        # into this isolated fixture. Package installation alone is mocked.
        runtime = self.root / "runtime"
        (runtime / "bin").mkdir(parents=True)
        names = ["Qt6Network.dll"] + (["Qt6Core.dll"] if include_core else [])
        for name in names:
            (runtime / "bin" / name).write_bytes(b"binary DLL fixture\r\n\x00")
        work = self.root / "postinstall-work"
        (work / "packages").mkdir(parents=True)
        package = work / "packages" / f"mingw-w64-ucrt-x86_64-qt6-base-{archive_version}-any.pkg.tar.zst"
        package.write_bytes(b"fake package")
        (work / "packages.sha256").write_text(
            self.manifest(work, ["packages/" + package.name]))
        mock = self.root / "postinstall-bin"
        mock.mkdir()
        (mock / "pacman").write_text(
            '#!/usr/bin/env bash\n'
            'case "$1" in\n'
            '  -Q) printf "mingw-w64-ucrt-x86_64-qt6-base %s\\n" "$INSTALLED_VERSION" ;;\n'
            '  -Qlq) printf "%s\\n" ' + " ".join(str(runtime / "bin" / n) for n in names)
            + ' ;;\n  --noconfirm) exit 0 ;;\n  *) exit 91 ;;\nesac\n')
        (mock / "pacman").chmod(0o755)
        header = builder[builder.index('set -Eeuo pipefail'):builder.index('[[ ${MSYSTEM:')]
        body = builder[builder.index('# Always reinstall'):].replace('/ucrt64', str(runtime))
        script = self.root / "postinstall.sh"
        script.write_text(header + '\nwork="$TEST_WORK"\nsource_dir="$TEST_SOURCE"\n'
                          'identity=fixture\ninventory=fixture\ncommit=fixture\n' + body)
        environment = dict(os.environ, TEST_WORK=str(work), TEST_SOURCE=str(self.source),
                           INSTALLED_VERSION=installed_version,
                           PATH=str(mock) + os.pathsep + os.environ['PATH'])
        return subprocess.run(['bash', str(script)], env=environment,
                              capture_output=True, text=True), work

    def test_postinstall_binary_hash_markers_preserved(self):
        result, work = self.run_postinstall_fixture()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for name in ('runtime.sha256', 'evidence.sha256'):
            manifest = (self.source / name).read_text()
            self.assertIn(' *', manifest)
        self.assertTrue((work / 'complete').is_file())

    def test_postinstall_missing_core_has_diagnostic(self):
        result, work = self.run_postinstall_fixture(include_core=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Missing required runtime manifest entry: bin/Qt6Core.dll', result.stderr)
        self.assertFalse((work / 'complete').exists())

    def test_postinstall_rejects_old_package_archive(self):
        result, work = self.run_postinstall_fixture(archive_version="6.12.1-1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("expected exactly one QtBase binary package", result.stderr)
        self.assertFalse((work / "complete").exists())

    def test_postinstall_rejects_wrong_installed_version(self):
        result, work = self.run_postinstall_fixture(installed_version="6.12.1-1")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unexpected installed QtBase package after reinstall:", result.stderr)
        self.assertFalse((work / "complete").exists())

    def test_valid_binary_marker_bundle(self):
        runtime = self.source / 'runtime.sha256'
        runtime.write_text(runtime.read_text().replace('  ', ' *'))
        self.refresh()
        evidence = self.source / 'evidence.sha256'
        evidence.write_text(evidence.read_text().replace('  ', ' *'))
        self.run_copier(True)

    def test_valid_bundle(self):
        self.run_copier(True)
        self.assertEqual((self.destination / "windows-qt-source/PKGBUILD").read_bytes(),
                         (self.source / "PKGBUILD").read_bytes())

    def test_missing_required_file(self):
        (self.source / "build.log").unlink()
        self.refresh()
        self.run_copier()

    def test_corrupt_evidence(self):
        (self.source / "PKGBUILD").write_text("corrupt")
        self.run_copier()

    def test_missing_evidence_entry(self):
        p = self.source / "evidence.sha256"
        p.write_text("\n".join(p.read_text().splitlines()[1:]) + "\n")
        self.run_copier()

    def test_source_hash_even_with_refreshed_evidence(self):
        (self.source / "qtbase-everywhere-src-6.12.1.tar.xz").write_text("corrupt")
        self.refresh()
        self.run_copier()

    def test_recipe_hash_even_with_refreshed_evidence(self):
        (self.source / "recipe/PKGBUILD").write_text("corrupt")
        self.refresh()
        self.run_copier()

    def test_changed_source_pins(self):
        (self.source / "qt-sources.sha256").write_text("0" * 64 + "  other.tar.xz\n")
        self.refresh()
        self.run_copier()

    def test_missing_runtime(self):
        (self.prefix / "bin/Qt6Core.dll").unlink()
        self.run_copier()

    def test_corrupt_runtime(self):
        (self.prefix / "bin/Qt6Network.dll").write_bytes(b"changed")
        self.run_copier()

    def test_missing_required_runtime_entry(self):
        (self.source / "runtime.sha256").write_text(self.manifest(self.prefix, ["bin/Qt6Core.dll"]))
        self.refresh()
        self.run_copier()

    def test_runtime_manifest_traversal(self):
        p = self.source / "runtime.sha256"
        p.write_text(p.read_text() + "0" * 64 + "  ../outside.dll\n")
        self.refresh()
        self.run_copier()

    def test_duplicate_runtime_entry(self):
        p = self.source / "runtime.sha256"
        p.write_text(p.read_text() * 2)
        self.refresh()
        self.run_copier()

    def test_evidence_manifest_traversal(self):
        p = self.source / "evidence.sha256"
        p.write_text(p.read_text() + "0" * 64 + "  ../outside\n")
        self.run_copier()

    def test_missing_licenses(self):
        shutil.rmtree(self.source / "LICENSES")
        self.refresh()
        self.run_copier()


if __name__ == "__main__":
    unittest.main()
