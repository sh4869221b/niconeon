# Only extract Invoke-Check from a pinned runner. Never invoke the capture launcher here.
param([Parameter(Mandatory)] [string] $Runner, [switch] $ExpectSplit)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$tokens = $null
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile(
    (Resolve-Path -LiteralPath $Runner).Path, [ref] $tokens, [ref] $errors)
$defs = @($ast.FindAll({
    param($node)
    $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Invoke-Check'
}, $true))
if ($errors.Count -or $defs.Count -ne 1) { throw 'Expected exactly one valid Invoke-Check' }
. ([scriptblock]::Create($defs[0].Extent.Text))

$Python = 'python'
$work = Join-Path ([IO.Path]::GetTempPath()) ('clock argv ' + [Guid]::NewGuid().ToString('N'))
$OutputDirectory = Join-Path $work '結果 with spaces'
$null = New-Item -ItemType Directory -Path $OutputDirectory
try {
    @'
import json, sys
from pathlib import Path
(Path(sys.argv[1])/'args.json').write_text(json.dumps(sys.argv[1:]), encoding='utf8')
'@ | Set-Content -LiteralPath "$work/analyze_clock.py" -Encoding utf8
    foreach ($liveMode in $false, $true) {
        $file = Join-Path $OutputDirectory 'args.json'
        Invoke-Check -Live:$liveMode
        $argList = Get-Content -Raw -LiteralPath $file | ConvertFrom-Json -NoEnumerate
        if ($argList[0] -cne $OutputDirectory) { throw 'Directory boundary changed' }
        if (!$liveMode -and $argList.Count -ne 1) { throw 'Offline invocation received unexpected options' }
        if ($liveMode) {
            if ($ExpectSplit) {
                if ($argList.Count -ne 7 -or ($argList[1..6] -join '') -cne '--live') {
                    throw 'The unmodified runner did not reproduce the expected split'
                }
            } elseif ($argList.Count -ne 2 -or $argList[1] -cne '--live') {
                throw 'Expected the single argument --live'
            }
        }
        "original=$($ExpectSplit.IsPresent) live=$liveMode arguments_after_path=$($argList.Count - 1)"
        Remove-Item -LiteralPath $file
    }
} finally {
    Remove-Item -LiteralPath $work -Force -Recurse
}
