"""Generate an independent native entry point. Retain the original offscreen diagnostic verbatim."""
from pathlib import Path
import sys

source = (Path(__file__).resolve().parent.parent/'raster-equality/audit.ps1').read_text(encoding='utf8')
def change(before,after):
    global source
    assert source.count(before)==1,before
    source=source.replace(before,after)

change("    if ($Backend -eq 'CPU') {", """    $start.Environment['NICONEON_QA_DEVICE'] = if ($SoftwareOpenGL) { 'hosted' } else { 'intel' }
    if ($Backend -eq 'CPU') {""")
change("        $start.Environment['QT_QPA_PLATFORM'] = 'offscreen'\n        $start.Environment['QT_QUICK_BACKEND'] = 'software'",
       """        $start.Environment['QT_QPA_PLATFORM'] = 'windows'""")
# QPA discovery for the Quick windows is the application's, with all overrides removed.
change("        $start.Environment['QSG_RHI_BACKEND'] = 'opengl'\n","")
change("'audit-full' {34}", """'audit-full' {34}
            'known-gui' {3}
            'cold-gui' {3}
            'known-worker' {3}
            'cold-worker' {3}""")
change("        } elseif ($Fixture -eq 'windowInk') {","""        } elseif ($Fixture -like 'desktopInk:*') {
            @("desktopInk($($Fixture.Split(':')[1]))")
        } elseif ($Fixture -eq 'windowInk') {""")
change("Confirm-Manifest $PSScriptRoot 'AUDIT-SHA256SUMS'", """Confirm-Manifest $PSScriptRoot 'NATIVE-SHA256SUMS'
Confirm-Manifest $PSScriptRoot 'AUDIT-SHA256SUMS'""")
change('"observations-$([Guid]::NewGuid())"', '"native-$([Guid]::NewGuid())"')
change("'gui.exe','worker.exe',", "'native-gui.exe','native-worker.exe',")
change("""    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'platforms/qoffscreen.dll') -Destination (Join-Path $bundle 'platforms')""",
"""    Confirm-Manifest $bundle 'shipping-sha256.txt'
    $plugins = @(Get-ChildItem -LiteralPath (Join-Path $bundle 'platforms') -File -Force)
    if ($plugins.Count -ne 1 -or $plugins[0].Name -ine 'qwindows.dll') { throw 'Unexpected packaged QPA' }
    if (Get-ChildItem -LiteralPath $bundle -Filter 'qoffscreen*.dll' -File -Recurse) { throw 'Diagnostic QPA in shipping tree' }""")
change('    $log = Join-Path $results "$Label.log"', '    $log = Join-Path $Temp "$Label.log"')
change("        if (Test-Path $log) { Get-Content -LiteralPath $log | Where-Object { $_ -match 'FAIL!|SKIP|Totals:|raster_slice comments' } }",
"""        $safe = @(Get-Content -LiteralPath $log | Where-Object {
            $_ -match '^Totals:|^FAIL!|^SKIP|^QINFO .* (NATIVE_GL|NATIVE_SCENE|PIXEL_AUDIT|raster_slice comments|INK_GL|WINDOW_GL) ' -or
            $_ -match 'fallback=(atlas_vertices|frame_image)'
        })
        $safe | Set-Content -Encoding utf8NoBOM -LiteralPath (Join-Path $results "$Label.log")
        $safe | Where-Object { $_ -match '^FAIL!|^SKIP|^Totals:|raster_slice comments|NATIVE_SCENE' }""")
change('        $report.Save((Join-Path',"""        foreach ($node in @($report.SelectNodes('//*[@file]'))) { $node.RemoveAttribute('file') }
        foreach ($node in @($report.SelectNodes('//failure|//error|//skipped'))) { $node.RemoveAll() }
        $report.Save((Join-Path""")
change('        if ($child.ExitCode -ne 0)',"""        if ($safe -match 'fallback=(atlas_vertices|frame_image)') { throw 'Unexpected render fallback' }
        if ($child.ExitCode -ne 0)""")
start=source.index("    foreach ($arm in @('gui','worker'))")
end=source.index("} finally {\n    if ([IO.Path]",start)
source=source[:start]+"""    foreach ($scenario in @('known','cold','firstInk','windowInk')) {
        foreach ($arm in @('gui','worker')) {
            try {
                if ($scenario -in @('known','cold')) {
                    Invoke-Test $bundle $work "native-$arm" $arm "desktopInk:$scenario" "$scenario-$arm"
                } else {
                    Invoke-Test $bundle $work "native-$arm" $arm $scenario
                }
            } catch { $problems += $_.Exception.Message }
        }
    }
    if ($problems.Count) { throw ($problems -join ', ') }
    Write-Host 'Data collected. Run native.py on this directory for the independent mandatory comparison.'
""" + source[end:]
Path(sys.argv[1]).write_bytes(source.encode())
