"""Generate a pinned variant of the existing isolated audit runner, reusing all gates."""
from pathlib import Path
import sys

here = Path(__file__).resolve().parent
parent = here.parent / 'raster-equality/audit.ps1'
s = parent.read_text(encoding='utf-8')
s = s[:s.index('    # Preserve the exact original gate.')] + (here/'collect.ps1').read_text(encoding='utf-8') + s[s.index('} finally {\n    if ([IO.Path]'):]
s = s.replace("'Qt6Test.dll','pixel_audit.exe'", "'Qt6Test.dll','pixel_audit.exe','width_cpu.exe','width_audit.exe','width_gl.exe','font_probe_test.exe'")
s = s.replace("Confirm-Manifest $PSScriptRoot 'AUDIT-SHA256SUMS'", """Confirm-Manifest $PSScriptRoot 'FONT-SHA256SUMS'
Confirm-Manifest $PSScriptRoot 'AUDIT-SHA256SUMS'""")
s = s.replace('$results = Join-Path $PSScriptRoot', '$observations = Join-Path $PSScriptRoot')
s = s.replace('-Path $results | Out-Null\nWrite-Host "Observations: $results"', '-Path $observations | Out-Null\nWrite-Host "Observations: $observations"')
s = s.replace("$start.Environment['QT_QPA_PLATFORM'] = 'offscreen'", """$start.Environment['QT_QPA_PLATFORM'] = $platform
        $start.Environment['NICONEON_FONT_PLATFORM'] = $platform
        $start.Environment['NICONEON_FONT_MODE'] = $mode
        $start.Environment['NICONEON_FONT_ORDER'] = $order""")
s = s.replace("if ($Fixture -eq 'pixelDiagnosticsControls') {", """if ($Fixture -eq 'resolution') {
            @('resolution')
        } elseif ($Fixture -eq 'pixelDiagnosticsControls') {""")
# Never export arbitrary Qt/font diagnostics. Both raw streams are scratch-only.
s = s.replace('$log = Join-Path $results "$Label.log"', '$log = Join-Path $Temp "$Name-$Label.log"')
s = s.replace('''if (Test-Path $log) { Get-Content -LiteralPath $log | Where-Object { $_ -match 'FAIL!|SKIP|Totals:|raster_slice comments' } }''',
'''$safe = @(Get-Content -LiteralPath $log | Where-Object {
            $_ -match '^Totals:|^FAIL!|^SKIP|^QINFO .* (FONT_PROBE|PIXEL_AUDIT|METRIC_CANCEL|METRIC_TOTAL|raster_slice comments|INK_GL|WINDOW_GL|INK_RENDERER) ' -or
            $_ -match 'fallback=frame_image'
        })
        $safe | Set-Content -Encoding utf8NoBOM -LiteralPath (Join-Path $results "$Label.log")
        $safe | Where-Object { $_ -match '^FAIL!|^SKIP|^Totals:|METRIC_CANCEL|METRIC_TOTAL|raster_slice comments' }''')
# Keep testcase identities/status, remove host paths and diagnostics from XML.
s = s.replace('$report.Save((Join-Path', '''foreach ($node in @($report.SelectNodes('//*[@file]'))) { $node.RemoveAttribute('file') }
        foreach ($node in @($report.SelectNodes('//failure|//error|//skipped'))) { $node.RemoveAll() }
        $report.Save((Join-Path''')
for guard in ('FONT-SHA256SUMS','-Path $observations | Out-Null','width_cpu.exe','NICONEON_FONT_MODE','resolution\') {',
              '$safe = @','WaitForExit(90000)','RemoveAttribute(\'file\')'):
    if guard not in s:
        raise ValueError(guard)
Path(sys.argv[1]).write_bytes(s.encode())
