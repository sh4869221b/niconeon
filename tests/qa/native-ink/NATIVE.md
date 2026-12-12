# Native Windows raster comparison for #65

Verify the Action artifact SHA-256 before extracting into a new directory. Use PowerShell 7 and Python 3.10+. The exact standard Windows archive is artifact 16598159981, SHA-256 98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43. Keep this ZIP intact. Set up one Intel OpenGL display with DPR 1 already in effect. Use no desktop or driver setting changes.

```powershell
pwsh -NoProfile -File ./native.ps1 -RuntimeArchive ../runtime.zip
$dir = (Get-ChildItem -Directory -Filter 'native-*').FullName
python -B ./native.py "$dir"
```

Do not use -SoftwareOpenGL or --hosted on hardware. Only test executables launch. No stock app, profile, personal media, account, system font selection, desktop capture or network input is used. The collector expands an isolated runtime, verifies qt.conf, qwindows.dll and Qt DLLs and never installs qoffscreen.dll into it. CPU runs explicitly request windows. The E2E binary verifies the actual default QPA, module locations, Qt version, GL backend and identified renderer. Device attestation intentionally accepts only Intel hardware on the assigned target and llvmpipe in hosted smoke. Failure or absence of any required evidence disqualifies a run.

The independent GUI and original worker builds reuse the source pins in source.json. native.json in the kit pins the new test fixtures. No extra width pass or glyph plan is present. CPU gates reuse unchanged executables and the whole audit from 16603825375. The exposed QQuickWindow cases compare exact RGBA readback of a frozen entered pose with four synthetic IDs and three sprites, including mixed scripts and a shared sprite. The known case offers only the ordinary 50 ms timeline window. The cold case withholds the dataset for that tick. The test requests an overlay update on both arms immediately before the first grab, before processing queued events. It verifies exactly one completed overlay sync on that grab. Both record first grab and settled frames independently, with a clean reset. The grab can trigger drawing. It is not the first swap or physical scanout. Timing is tested independently by the unchanged firstInk and windowInk fixtures, using QQuickRenderControl on native Windows GL with a private framebuffer. A QOffscreenSurface for private readback is independent of the Qt offscreen platform plugin. No evidence about video or real comments is implied. There is no user-data ingestion option.

Always run the analyzer, including after a collection error. native.json in the observations directory reports paired evidence and failures. The windows summary lists hit count, initial receipts, first visible, ID count, matching frames and total frames. Status 3 indicates rejection. Neither late recovery nor a passing stable pose overrides an early miss.

The original offscreen compatibility diagnostic remains independent and required. Its previous physical failure remains open. It uses the untouched audit.ps1, audit.py, check.py and window.py as documented in AUDIT.md, in separate processes, scratch and observations-* outputs. CI runs it even when the Windows pair fails. There is no need to repeat identical physical offscreen evidence from the prior kit. Keep this test kit intact and never copy its plugins or binaries into an installed application.
