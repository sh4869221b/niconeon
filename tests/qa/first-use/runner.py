"""Build a companion for the original, unchanged CPU and native pixel oracles."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
s = (root/'early.ps1').read_text(encoding='utf8')


def change(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)


change("Confirm-Manifest $PSScriptRoot 'EARLY-SHA256SUMS'",
       "Confirm-Manifest $PSScriptRoot 'FIRST-USE-SHA256SUMS'\nConfirm-Manifest $PSScriptRoot 'EARLY-SHA256SUMS'")
change('"early-$([Guid]::NewGuid())"', '"clock-$([Guid]::NewGuid())"')
change("'native-gui.exe','early-worker.exe'", "'first-use.exe','native-gui.exe','early-worker.exe'")
change('(NATIVE_GL|NATIVE_SCENE|PIXEL_AUDIT', '(USE_TRACE|NATIVE_GL|NATIVE_SCENE|PIXEL_AUDIT')
# Keep the original cold firstInk/windowInk pairs and every CPU gate.
# The 4 before/after contract tests run only on the corresponding pinned binaries.
begin = s.index("    foreach ($scenario in @('known','cold','lead','landed'))")
end = s.index("    foreach ($scenario in @('firstInk','windowInk'))", begin)
s = s[:begin]+"""    foreach ($scenario in @('known','cold')) {
        try { Invoke-Test $bundle $work 'native-gui' 'gui' "desktopInk:$scenario" "$scenario-gui" }
        catch { $problems += $_.Exception.Message }
    }
    foreach ($scenario in @('lead','thread','ascii','other','warm','process','probe','expose',
                             'service','landed','known','cold','warmCold','repeatLead','repeatService')) {
        $fixture = switch ($scenario) {
            'repeatLead' { 'lead' }
            'repeatService' { 'service' }
            default { $scenario }
        }
        try { Invoke-Test $bundle $work 'first-use' 'worker' "desktopInk:$fixture" "$scenario-worker" }
        catch { $problems += $_.Exception.Message }
    }
"""+s[end:]
change('Mandatory qualification is early.py', 'Mandatory qualification is first-use.py')
(root/'first-use.ps1').write_bytes(s.encode())
