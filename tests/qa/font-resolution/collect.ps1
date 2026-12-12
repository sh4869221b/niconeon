    $overall = @()
    $platform = 'offscreen'
    $mode = 'none'
    $order = 'mixed'
    foreach ($arm in @('original', 'width')) {
        $results = Join-Path $observations $arm
        New-Item -ItemType Directory -Path $results | Out-Null
        Write-Host "CPU gate $arm"
        $bare = if ($arm -eq 'width') { 'width_cpu' } else { 'danmaku_raster_slice_test' }
        $audit = if ($arm -eq 'width') { 'width_audit' } else { 'pixel_audit' }
        $glWorker = if ($arm -eq 'width') { 'width_gl' } else { 'worker' }
        $problems = @()
        $platform = 'offscreen'
        try { Invoke-Test $bundle $work $bare 'CPU' }
        catch { $problems += $_.Exception.Message }
        $schedule = [ordered]@{
            'audit-full' = 'firstInk'
            'burst-1' = 'boundedBurstPreservesIdsAndPixels'
            'burst-2' = 'boundedBurstPreservesIdsAndPixels'
            'gui-first' = 'pixelSourceOrder:gui-first'
            'worker-first' = 'pixelSourceOrder:worker-first'
            'controls' = 'pixelDiagnosticsControls'
        }
        foreach ($k in $schedule.Keys) {
            try { Invoke-Test $bundle $work $audit 'CPU' $schedule[$k] $k }
            catch { $problems += $_.Exception.Message }
        }
        # Independent CPU control with the ordinary Windows platform integration.
        $platform = 'windows'
        foreach ($k in @('burst-1','gui-first','worker-first')) {
            try { Invoke-Test $bundle $work $audit 'CPU' $schedule[$k] "windows-$k" }
            catch { $problems += $_.Exception.Message }
        }
        if ($problems.Count) {
            $overall += "$arm CPU failed. Its GL was not run. $($problems -join ', ')"
            continue
        }
        foreach ($fixture in @('firstInk','windowInk')) {
            try { Invoke-Test $bundle $work 'gui' 'gui' $fixture }
            catch { $problems += $_.Exception.Message }
            try { Invoke-Test $bundle $work $glWorker 'worker' $fixture }
            catch { $problems += $_.Exception.Message }
        }
        if ($problems.Count) { $overall += "$arm GL failed. $($problems -join ', ')" }
    }
    # Isolated fresh processes prevent the probes themselves from warming the strict tests.
    $results = Join-Path $observations 'probes'
    New-Item -ItemType Directory -Path $results | Out-Null
    foreach ($platform in @('offscreen','windows')) {
        foreach ($order in @('mixed','ja','ar')) {
            foreach ($mode in @('none','leading','width')) {
                try { Invoke-Test $bundle $work 'font_probe_test' 'CPU' 'resolution' "$platform-$order-$mode" }
                catch { $overall += $_.Exception.Message }
            }
        }
    }
    Write-Host "Run python -B report.py $observations even when a CPU arm failed."
    if ($overall.Count) { throw ($overall -join [Environment]::NewLine) }
