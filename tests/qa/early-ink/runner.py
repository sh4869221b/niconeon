"""Extend the already isolated runner. The prior CPU, native and offscreen entry points stay byte-identical."""
from pathlib import Path
import sys

root=Path(sys.argv[1])
s=(root/'native.ps1').read_text(encoding='utf8')
def change(old,new):
    global s
    assert s.count(old)==1,old
    s=s.replace(old,new)

change("Confirm-Manifest $PSScriptRoot 'NATIVE-SHA256SUMS'", """Confirm-Manifest $PSScriptRoot 'EARLY-SHA256SUMS'
Confirm-Manifest $PSScriptRoot 'NATIVE-SHA256SUMS'""")
change('"native-$([Guid]::NewGuid())"', '"early-$([Guid]::NewGuid())"')
change("'native-gui.exe','native-worker.exe','danmaku_raster_slice_test.exe','Qt6Test.dll','pixel_audit.exe'",
       "'native-gui.exe','early-worker.exe','early-prior.exe','early-cpu.exe','early-audit.exe','Qt6Test.dll','contracts-worker.exe','contracts-prior.exe','service-worker.exe','service-prior.exe'")
change("        if ($child.ExitCode -ne 0)", """        # Explicit fail-before controls must fail only on the named regressions.
        if ($Label -in @('contracts-prior','service-prior')) {
            $failed = @($report.SelectNodes('//testcase[failure]') | ForEach-Object { $_.name })
            $want = if ($Label -eq 'contracts-prior') { 'matchingReservation,readyOverlap,inFlightOverlap' } else { 'openingResponse' }
            $n = if ($Label -eq 'contracts-prior') { 7 } else { 3 }
            if ($child.ExitCode -ne $failed.Count -or ($failed -join ',') -cne $want -or
                $report.testsuite.tests -ne "$n" -or $report.testsuite.errors -ne '0' -or $report.testsuite.skipped -ne '0') {
                throw "Unexpected before-fix result for $Label"
            }
            return
        }
        if ($child.ExitCode -ne 0)""")
change("            'CPU' {31}","""            'CPU' {31}
            'contracts-worker' {9}""")
change("        } elseif ($Backend -eq 'CPU') {", """        } elseif ($Label -eq 'contracts-worker') {
            @('matchingReservation','readyOverlap','inFlightOverlap','lanePressure','cancelJoined','retryInvalidResult','boundaryAndFilters')
        } elseif ($Label -in @('service-worker','service-refresh')) {
            @($Fixture)
        } elseif ($Backend -eq 'CPU') {""")
change("try { Invoke-Test $bundle $work 'danmaku_raster_slice_test' 'CPU' }","""foreach ($arm in @('prior','worker')) {
        try { Invoke-Test $bundle $work "contracts-$arm" 'CPU' 'firstInk' "contracts-$arm" }
        catch { $problems += $_.Exception.Message }
        try { Invoke-Test $bundle $work "service-$arm" 'CPU' 'openingResponse' "service-$arm" }
        catch { $problems += $_.Exception.Message }
    }
    try { Invoke-Test $bundle $work 'service-worker' 'CPU' 'servicePreparesBetweenEmptyTickAndDelivery' 'service-refresh' }
    catch { $problems += $_.Exception.Message }
    try { Invoke-Test $bundle $work 'early-cpu' 'CPU' }""")
change("Invoke-Test $bundle $work 'pixel_audit'","Invoke-Test $bundle $work 'early-audit'")
start=s.index("    foreach ($scenario in @('known'")
end=s.index("} finally {\n    if ([IO.Path]",start)
s=s[:start]+"""    foreach ($scenario in @('known','cold','lead','landed')) {
        if ($scenario -in @('known','cold')) {
            try { Invoke-Test $bundle $work 'native-gui' 'gui' "desktopInk:$scenario" "$scenario-gui" }
            catch { $problems += $_.Exception.Message }
        }
        foreach ($arm in @('prior','worker')) {
            try { Invoke-Test $bundle $work "early-$arm" 'worker' "desktopInk:$scenario" "$scenario-$arm" }
            catch { $problems += $_.Exception.Message }
        }
    }
    foreach ($scenario in @('firstInk','windowInk')) {
        try { Invoke-Test $bundle $work 'native-gui' 'gui' $scenario }
        catch { $problems += $_.Exception.Message }
        try { Invoke-Test $bundle $work 'early-worker' 'worker' $scenario }
        catch { $problems += $_.Exception.Message }
    }
    if ($problems.Count) { throw ($problems -join ', ') }
    Write-Host 'Data collected. Mandatory qualification is early.py on this directory.'
""" + s[end:]
(root/'early.ps1').write_bytes(s.encode())
