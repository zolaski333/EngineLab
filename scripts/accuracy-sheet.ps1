<#
Writes assets/accuracy-sheet.csv, the "Accuracy sheet" the app shows (Test >
Accuracy sheet...): for every catalogue engine, its simulated peak power and
peak torque with their speeds against its maker's rated figures, the gap, the
source and the accepted exceptions of .claude/CLAUDE.md.

The simulated figures come from EngineLabDynoSweepHarness, which is
deterministic: its default sweep (500 rpm grid, 2 s settle, 1 s sample,
production mesh) gives the peaks, and its --reference-file --report-only mode
holds each engine at its maker's own speeds. The maker figures are read from
tests/reference-data/catalog-manufacturer-points.csv (the CatalogReference
gate) and accuracy-sheet-points.csv (sourced figures outside that gate). An
engine matched by neither file has no maker figure: the sheet says so and
never invents one. The app only reads the file; it never runs a sweep.

Regenerate after any change that moves the dyno (about 8 min on the reference PC; run it
under the heavy-run lock):
    . scripts/vsenv.ps1; powershell -NoProfile -File scripts/accuracy-sheet.ps1
-Check writes nothing and fails when the committed sheet differs from a fresh
run.
#>
param(
    [string]$BuildDir = 'out/build/windows-vs2022',
    [string]$Output = 'assets/accuracy-sheet.csv',
    [string]$WorkDir = '',
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$invariant = [Globalization.CultureInfo]::InvariantCulture
function Format-Number([double]$value, [int]$decimals) { $value.ToString("F$decimals", $invariant) }

$harness = Get-ChildItem -Path $BuildDir -Recurse -Filter 'EngineLabDynoSweepHarness.exe' |
    Where-Object { $_.FullName -match '\\Release\\' } | Select-Object -First 1
if (-not $harness) { throw "EngineLabDynoSweepHarness.exe (Release) not found under $BuildDir" }
if ($WorkDir -eq '') { $WorkDir = Join-Path ([IO.Path]::GetTempPath()) 'enginelab-accuracy-sheet' }
New-Item -ItemType Directory -Force $WorkDir | Out-Null

$gatePoints = 'tests/reference-data/catalog-manufacturer-points.csv'
$extraPoints = 'tests/reference-data/accuracy-sheet-points.csv'
$sweepCsv = Join-Path $WorkDir 'sweep.csv'
$runs = @(
    @{ Out = $sweepCsv; Args = @('--catalog-root', $root) },
    @{ Out = (Join-Path $WorkDir 'reference-gate.csv');
       Args = @('--catalog-root', $root, '--report-only', '--reference-file', $gatePoints) },
    @{ Out = (Join-Path $WorkDir 'reference-extra.csv');
       Args = @('--catalog-root', $root, '--report-only', '--reference-file', $extraPoints) })
# Start-Process, not `&`: Windows PowerShell 5.1 turns a native tool's stderr
# into errors (fatal under Stop) and writes `>` redirections in UTF-16.
foreach ($run in $runs) {
    $quoted = $run.Args | ForEach-Object { '"' + $_ + '"' }
    $process = Start-Process -FilePath $harness.FullName -ArgumentList $quoted -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $run.Out -RedirectStandardError "$($run.Out).stderr.txt"
    if ($process.ExitCode -ne 0) { throw "$($harness.Name) $($run.Args -join ' ') failed ($($process.ExitCode))" }
}

$sweep = Import-Csv $sweepCsv
$makerPoints = @(Import-Csv $gatePoints) + @(Import-Csv $extraPoints)
$atMakerRpm = @(Import-Csv $runs[1].Out) + @(Import-Csv $runs[2].Out)

# The accepted exceptions of .claude/CLAUDE.md, and why some engines carry no
# maker figure (tests/reference-data/catalog-manufacturer-sources.md). Each is
# an engine-name fragment, the metric it applies to ('' for both) and its text.
$notes = @(
    @{ Engine = '13B Renesis'; Metric = 'power_kw';
       Text = 'Accepted exception (CLAUDE.md): 13B power, under its maker; not the port areas nor the VDI (journal 2026-11-01, -05)' },
    @{ Engine = 'RD350LC'; Metric = '';
       Text = 'Accepted exception (CLAUDE.md): road two-strokes read 11-15 % under their makers at the production exhaust mesh (2 % at 25 mm)' },
    @{ Engine = 'Merlin-like'; Metric = '';
       Text = 'Scaled down from the real 27-litre Merlin: no maker figure applies' },
    @{ Engine = 'Radial-like'; Metric = '';
       Text = 'Stands for no precise certified model: no maker figure applies' },
    @{ Engine = 'Full System'; Metric = '';
       Text = 'A CP2 with a different exhaust: Yamaha rates only the stock MT-07' },
    @{ Engine = 'Audio Physics Lab'; Metric = '';
       Text = 'A laboratory engine for the audio model: no maker figure applies' })

function Test-Contains([string]$text, [string]$fragment) {
    $text.IndexOf($fragment, [StringComparison]::OrdinalIgnoreCase) -ge 0
}

$rows = New-Object System.Collections.Generic.List[object]
$engines = $sweep | ForEach-Object { $_.engine } | Select-Object -Unique
foreach ($engine in $engines) {
    $points = @($sweep | Where-Object { $_.engine -eq $engine })
    foreach ($metric in 'power_kw', 'torque_nm') {
        $peak = $points | Sort-Object { [double]$_.$metric } -Descending | Select-Object -First 1
        $maker = $makerPoints | Where-Object { $_.metric -eq $metric -and (Test-Contains $engine $_.engine_filter) } |
            Select-Object -First 1
        $held = $atMakerRpm | Where-Object { $_.engine -eq $engine -and $_.metric -eq $metric } | Select-Object -First 1
        $note = ($notes | Where-Object { (Test-Contains $engine $_.Engine) -and ($_.Metric -eq '' -or $_.Metric -eq $metric) } |
            ForEach-Object { $_.Text }) -join '; '
        $decimals = 1
        $row = [ordered]@{
            engine = $engine; metric = $metric
            maker_value = ''; maker_rpm = ''
            sim_peak = Format-Number ([double]$peak.$metric) $decimals
            sim_peak_rpm = Format-Number ([double]$peak.target_rpm) 0
            peak_gap_percent = ''; sim_at_maker_rpm = ''; gap_at_maker_rpm_percent = ''; hold_at_maker_rpm = ''
            source = 'no maker figure'; note = $note }
        if ($maker) {
            $expected = [double]$maker.expected
            $row.maker_value = Format-Number $expected $decimals
            $row.maker_rpm = Format-Number ([double]$maker.target_rpm) 0
            $row.peak_gap_percent = Format-Number ((([double]$row.sim_peak) - $expected) / $expected * 100.0) 1
            $row.source = $maker.source
            if (-not $held) { throw "no held point for $engine $metric" }
            $row.sim_at_maker_rpm = Format-Number ([double]$held.measured) $decimals
            $row.gap_at_maker_rpm_percent = Format-Number ((([double]$row.sim_at_maker_rpm) - $expected) / $expected * 100.0) 1
            $row.hold_at_maker_rpm = $held.hold_result
        }
        $rows.Add([pscustomobject]$row)
    }
}

$commit = (git rev-parse --short HEAD).Trim()
$lines = New-Object System.Collections.Generic.List[string]
$lines.Add('# EngineLab accuracy sheet: catalogue engines against their makers (Test > Accuracy sheet...).')
$lines.Add("# Generated by scripts/accuracy-sheet.ps1 on the physics of $commit with EngineLabDynoSweepHarness:")
$lines.Add('# peaks from its default sweep (500 rpm grid, 2 s settle, 1 s sample, production mesh); at_maker_rpm from')
$lines.Add('# --reference-file --report-only. Maker figures: tests/reference-data/catalog-manufacturer-points.csv and')
$lines.Add('# accuracy-sheet-points.csv (sources in catalog-manufacturer-sources.md). Do not edit by hand.')
foreach ($line in ($rows | ConvertTo-Csv -NoTypeInformation)) { $lines.Add($line) }

$target = Join-Path $root $Output
if ($Check) {
    $fresh = $lines | Where-Object { -not $_.StartsWith('#') }
    $committed = Get-Content $target | Where-Object { -not $_.StartsWith('#') }
    $diff = Compare-Object $committed $fresh
    if ($diff) { $diff | Format-Table -AutoSize | Out-String -Width 400; throw "$Output differs from a fresh run" }
    "$Output matches a fresh run"
} else {
    [IO.File]::WriteAllLines($target, $lines, (New-Object Text.UTF8Encoding($false)))
    "wrote $Output ($($rows.Count) rows)"
}
