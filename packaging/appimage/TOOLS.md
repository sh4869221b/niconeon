# Verified AppImage packaging tools

The packaging script downloads specific official GitHub release **asset IDs**, using
`Accept: application/octet-stream` and following redirects, and verifies the checked-in
SHA-256 before running them. It never discovers a new digest or falls back to `continuous`
at packaging time. A cached tool is also verified before reuse; a mismatched download stops
packaging before any tool executes.

Validated on 2026-11-12, with the linuxdeploy pin refreshed and reverified on 2026-12-11:

| Tool | Official asset metadata | Upstream build | SHA-256 |
| --- | --- | --- | --- |
| appimagetool | [715388534](https://api.github.com/repos/AppImage/appimagetool/releases/assets/715388534) | maintained AppImage/appimagetool, 2026-11-06 continuous release | e8c1169c4af66c3184d7ee110713d4be04befe671fa358e2c1591ee840553b03 |
| type2 runtime | [657374641](https://api.github.com/repos/AppImage/type2-runtime/releases/assets/657374641) | runtime-x86_64, 2026-10-19 continuous release | 617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46 |
| linuxdeploy | [817816807](https://api.github.com/repos/linuxdeploy/linuxdeploy/releases/assets/817816807) | commit 07333c6, build 375 | 36afdc02a991409fc418c110ecc23b1d0e89b792b437551d64a165c585efb0a1 |
| linuxdeploy-plugin-qt | [525032210](https://api.github.com/repos/linuxdeploy/linuxdeploy-plugin-qt/releases/assets/525032210) | commit 9b9fca1, build 256; unchanged binary | cfc1055b2b9dbc08412b579f20990b7b41a17b61beaa5847dc9477c96c9e9617 |

All four hashes also match the official GitHub API `digest` fields. The obsolete
AppImageKit appimagetool has been replaced with its maintained successor. The new tool
would download a moving runtime by default, so packaging supplies the separately verified
runtime with `--runtime-file`; no unverified runtime download is permitted. Asset IDs avoid following replacement uploads, but upstream can
delete an asset: a 404 or changed bytes must fail, not silently select another build.

## 2026-12-11 deleted linuxdeploy asset

The Linux AppImage CI fetched and verified appimagetool and its runtime, then
failed with HTTP 404 on linuxdeploy asset 699514588. As of 2026-12-11 the old
official asset endpoint returns 404, and the official release lists replacement
asset 817816807 (19,851,768 bytes). Its x86-64 AppImage was downloaded by asset
ID and its SHA-256 matched the official digest. The successful [build 375](https://github.com/linuxdeploy/linuxdeploy/actions/runs/46668631235) uses the
same source commit `07333c6e942c7d71782b66be924c5d867f9dfdfc` as build 373; the
artifact bytes are different. The tool source and checksum verification rules
are unchanged, and we continue to fail on absent or unexpected binaries.

## 2026-11-06 checksum failure investigation

The old linuxdeploy pin was build 369, SHA-256
`8aea8da0f7f7039d2a2cecb14657d752a222a5e1d3825caeef186c82f751cdd1` (19,806,712 bytes).
It was verified against the AppImage inside official [build 369](https://github.com/linuxdeploy/linuxdeploy/actions/runs/36815113236),
artifact `11141506107`. The moving `continuous` URL now serves build 373, uploaded
2026-11-01 (19,855,864 bytes), whose actual hash matches the digest of asset `699514588`
in [release 430855031](https://api.github.com/repos/linuxdeploy/linuxdeploy/releases/430855031).
The release links to successful [build 373](https://github.com/linuxdeploy/linuxdeploy/actions/runs/41349296615).
Both runs use source commit `07333c6e942c7d71782b66be924c5d867f9dfdfc`.

The [upstream workflow](https://github.com/linuxdeploy/linuxdeploy/blob/07333c6e942c7d71782b66be924c5d867f9dfdfc/.github/workflows/main.yml)
rebuilds monthly, and its [build script](https://github.com/linuxdeploy/linuxdeploy/blob/07333c6e942c7d71782b66be924c5d867f9dfdfc/ci/build.sh)
fetches build inputs that are not all commit-pinned. Equal source commits therefore do not
imply equal binary bytes. This update checks official release/run/asset identity and hashes;
it does not claim signed build provenance or a reproducible rebuild. The checksum gate that
caught the replacement remains enabled. The previous source pin is retained instead of
downgrading to the older source in the latest named linuxdeploy release.

The [GitHub release asset API](https://docs.github.com/en/rest/releases/assets#get-a-release-asset)
supports these public downloads without credentials. Tests cover verified cache reuse,
replacement of corrupt caches, the binary request header, and rejection of corrupt downloads.

To use a different reviewed build, override its URL and matching SHA-256 together. No release is
published by the local packaging scripts; they write only under `dist/`.
