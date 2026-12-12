"""Extend only the staged natural runner. Never run the standard executable."""
from pathlib import Path
import sys

out=Path(sys.argv[1]).resolve()
here=Path(__file__).resolve().parent
src=here.parent/'natural-ink'
assert not out.is_relative_to(here.parents[2])


def replace(text,old,new,n=1):
    assert text.count(old)==n, old
    return text.replace(old,new)


run=(src/'run.ps1').read_text(encoding='utf8')
run=replace(run,"'gui.exe','worker.exe'", "'worker.exe','early_contract_test.exe','early_strict_test.exe','Qt6Test.dll'",2)
run=replace(run,"'natural.json','compare.py'", "'natural.json','opportunity.json','opportunity.py','audit.py','reservations.py','dense.py','original.json'")
run=replace(run,"    $arms = @('gui','early','confirmed')","""    $entryOrder = 'fifo'
    Run-Arm 'early_strict_test' 'unit' 'unit'
    Run-Arm 'early_contract_test' 'unit' 'unit'
    $arms = @('confirmed','direct','lead','warm')""")
run=replace(run,"                Run-Arm $arm","""                if ($scenario -eq 'fresh' -and $arm -in @('direct','warm')) { continue }
                Run-Arm $arm""")
start=run.index("    foreach ($sample in")
end=run.index("} finally {",start)
run=run[:start]+"""    $out = $results
    $orders = @('fifo','entry')
    if ($Reverse) { [array]::Reverse($orders) }
    foreach ($order in $orders) { New-Item -ItemType Directory -Path "$out/$order" | Out-Null }
    foreach ($sample in 'timing','pixels') {
        foreach ($scenario in 'fresh','late') {
            foreach ($arm in $arms) {
                if ($scenario -eq 'fresh' -and $arm -in @('direct','warm')) { continue }
                foreach ($entryOrder in $orders) {
                    $results = Join-Path $out $entryOrder
                    Run-Arm $arm $scenario $sample
                }
            }
        }
        [array]::Reverse($orders)
    }
    $results = $out
"""+run[end:]
run=replace(run,'Run compare.py','Run dense.py')
child=(src/'child.ps1').read_text(encoding='utf8')
child=replace(child,"if ($Arm -eq 'gui') { 'gui.exe' }", """if ($Sample -eq 'unit') { "$Arm.exe" }""")
child=replace(child,"$proc = $null","""$child.Environment['NICONEON_ENTRY_ORDER']=$entryOrder
$child.Environment['QT_DISABLE_SHADER_DISK_CACHE']='1'
$child.Environment['QSG_RHI_DISABLE_SHADER_DISK_CACHE']='1'
$child.Environment['QML_DISK_CACHE']='aot'
$child.Environment['MESA_SHADER_CACHE_DISABLE']='true'
if ($Sample -eq 'unit') {
    $child.ArgumentList.Add('-o')
    $child.ArgumentList.Add("$sessionPath/test.log,txt")
}
$proc = $null""")
first=child.index('    $report = Get-Item')
last=child.index('    $entries = ',first)
child=child[:first]+"""    $unitFailed = $false
    if ($Sample -eq 'unit') {
        $report = Get-Item -LiteralPath "$sessionPath/test.log"
        if ($report.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or $report.PSIsContainer -or
            $report.Length -gt 1MB) { throw 'Unexpected unit test result' }
        $safe = @(Get-Content -LiteralPath $report.FullName | Where-Object { $_ -match '^(PASS |FAIL!|SKIP |Totals:)' })
        $safe | Set-Content -LiteralPath "$results/$Arm.log" -Encoding utf8NoBOM
        $safe | Where-Object { $_ -notmatch '^PASS ' } | ForEach-Object { Write-Host $_ }
        $unitFailed = ($safe -match '^(FAIL!|SKIP )').Count -gt 0 -or
            ($safe -match '^Totals: [0-9]+ passed, 0 failed, 0 skipped,').Count -ne 1
        Remove-Item -LiteralPath $report.FullName
    } else {
"""+''.join('    '+line for line in child[first:last].splitlines(True))+"""    }
"""+child[last:]
child=replace(child,"    if ($proc.ExitCode -or !$seen -or $profileResidue) { throw 'G1 QA isolated profile or exit check failed' }",
"""    $failed = $proc.ExitCode -or ($Sample -ne 'unit' -and !$seen) -or $unitFailed -or $profileResidue""")
child=replace(child,"    if ($remaining)", """    if ($failed) { throw 'Isolated tests, profile or process exit failed' }
    if ($remaining)""")
# Only the list of arms using the confirmed path changes. No data rewriting.
audit=replace((src/'compare.py').read_text(encoding='utf8'), "arm=='confirmed'",
              "arm in ('confirmed','direct','lead','warm')",2)
audit=audit[:audit.index('def main():')]
for name,text in [('run.ps1',run),('child.ps1',child),('audit.py',audit)]:
    (out/name).write_bytes(text.encode('utf8'))
