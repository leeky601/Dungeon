<#
.SYNOPSIS
    Builds DungeonEditor (Development) and runs UE Automation tests headless (-nullrhi).

.DESCRIPTION
    Reuses the verified command line from the A1-A4 automation work:
      - Warning -> Error elevation via -ini:Engine:[/Script/AutomationController.AutomationControllerSettings]:bElevateLogWarningsToErrors=True
      - -unattended -nopause -nosplash -nullrhi -nosound -NoLiveCoding
      - a new report directory per run (Saved/Automation/Run_<timestamp>)

    The run counts as passed only if ALL of the following hold:
      - the build succeeded (unless -SkipBuild)
      - the editor exited by itself within the timeout with exit code 0
      - index.json was generated, the "TEST COMPLETE. EXIT CODE: 0" line was logged
      - "Found N automation tests" with N >= MinimumTestCount (N > 0)
      - the JSON contains N tests and succeeded == N, with
        succeededWithWarnings, failed, notRun and inProcess all 0

    Exit codes: 0 = passed, 1 = tests failed / incomplete, 2 = build or precondition failure, 3 = timeout or abnormal exit.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Scripts\RunAutomationTests.ps1

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Scripts\RunAutomationTests.ps1 -TestFilter Dungeon.Inventory.Network -SkipBuild

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File Scripts\RunAutomationTests.ps1 -EngineDir "D:\UE_5.7" -MinimumTestCount 24
#>
[CmdletBinding()]
param(
    # UE 5.7 root folder (contains Engine\). Defaults to $env:UE_5_7_ROOT, then the Epic Games Launcher default path.
    [string]$EngineDir = $(if ($env:UE_5_7_ROOT) { $env:UE_5_7_ROOT } else { 'C:\Program Files\Epic Games\UE_5.7' }),

    # Automation test filter (substring match; join several with '+'), e.g. Dungeon.Inventory or Dungeon.Equipment.Network
    [string]$TestFilter = 'Dungeon.Inventory+Dungeon.Equipment',

    # Fail if fewer tests than this are discovered (guards against a module or test file silently dropping out).
    [ValidateRange(1, [int]::MaxValue)]
    [int]$MinimumTestCount = 1,

    # Seconds before the test process is considered hung and stopped.
    [ValidateRange(60, 86400)]
    [int]$TimeoutSeconds = 900,

    [switch]$SkipBuild
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Write-Result([string]$Message, [string]$Color = 'Gray') { Write-Host $Message -ForegroundColor $Color }
function Exit-With([int]$Code, [string]$Message)
{
    $color = if ($Code -eq 0) { 'Green' } else { 'Red' }
    Write-Result $Message $color
    exit $Code
}

# ---- Paths ---------------------------------------------------------------------------------------
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$UProject = Get-ChildItem -Path $ProjectRoot -Filter '*.uproject' -File | Select-Object -First 1
if (-not $UProject) { Exit-With 2 "No .uproject found in $ProjectRoot" }
$ProjectName = [IO.Path]::GetFileNameWithoutExtension($UProject.Name)

$EditorCmd = Join-Path $EngineDir 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$BuildBat  = Join-Path $EngineDir 'Engine\Build\BatchFiles\Build.bat'
foreach ($Path in @($EditorCmd, $BuildBat))
{
    if (-not (Test-Path $Path)) { Exit-With 2 "Engine file not found: $Path (use -EngineDir or `$env:UE_5_7_ROOT)" }
}

$ReportDir = Join-Path $ProjectRoot ("Saved\Automation\Run_" + (Get-Date -Format 'yyyyMMdd_HHmmss'))
New-Item -ItemType Directory -Path $ReportDir -Force | Out-Null
$TestLog = Join-Path $ReportDir 'run.log'

Write-Result "Project : $($UProject.FullName)"
Write-Result "Engine  : $EngineDir"
Write-Result "Filter  : $TestFilter"
Write-Result "Report  : $ReportDir"

# ---- Editor must not be running for this project (never force-close it) ---------------------------
$EditorProcesses = @(Get-CimInstance Win32_Process -Filter "Name LIKE 'UnrealEditor%'" -ErrorAction SilentlyContinue)
$Blocking = @($EditorProcesses | Where-Object {
    # Unknown command line (e.g. access denied) is treated as blocking to stay on the safe side.
    (-not $_.CommandLine) -or ($_.CommandLine -like "*$($UProject.Name)*")
})
if ($Blocking.Count -gt 0)
{
    $Ids = ($Blocking | ForEach-Object { "$($_.Name)($($_.ProcessId))" }) -join ', '
    Exit-With 2 "Unreal Editor is running for this project: $Ids. Close it and run again (the script does not close it)."
}

# ---- Build ---------------------------------------------------------------------------------------
if (-not $SkipBuild)
{
    Write-Result "Building ${ProjectName}Editor Win64 Development ..."
    $BuildLog = Join-Path $ReportDir 'build.log'
    $BuildErrLog = Join-Path $ReportDir 'build.stderr.log'
    $BuildArgs = "${ProjectName}Editor Win64 Development `"-Project=$($UProject.FullName)`" -WaitMutex"
    # Start-Process + file redirection avoids PowerShell 5.1 turning native stderr into terminating errors.
    $BuildProcess = Start-Process -FilePath $BuildBat -ArgumentList $BuildArgs -NoNewWindow -PassThru `
        -RedirectStandardOutput $BuildLog -RedirectStandardError $BuildErrLog
    $null = $BuildProcess.Handle   # cache the handle so ExitCode is available after exit
    $BuildProcess.WaitForExit()
    $BuildExit = $BuildProcess.ExitCode
    if ($BuildExit -ne 0 -or -not (Select-String -Path $BuildLog -Pattern 'Result: Succeeded' -Quiet))
    {
        Get-Content $BuildLog -Tail 30 | ForEach-Object { Write-Result $_ 'DarkGray' }
        Exit-With 2 "Build failed (exit $BuildExit). See $BuildLog"
    }
    Write-Result 'Build succeeded.' 'Green'
}

# ---- Run tests -----------------------------------------------------------------------------------
$Arguments = @(
    "`"$($UProject.FullName)`""
    "-ExecCmds=`"Automation RunTests $TestFilter;Quit`""
    "`"-ini:Engine:[/Script/AutomationController.AutomationControllerSettings]:bElevateLogWarningsToErrors=True`""
    '-unattended', '-nopause', '-nosplash', '-nullrhi', '-nosound', '-NoLiveCoding'
    "-ReportExportPath=`"$ReportDir`""
    "-abslog=`"$TestLog`""
) -join ' '

Write-Result "Running tests (timeout ${TimeoutSeconds}s) ..."
$Process = Start-Process -FilePath $EditorCmd -ArgumentList $Arguments -PassThru -WindowStyle Hidden
$null = $Process.Handle   # cache the handle so ExitCode is available after exit
if (-not $Process.WaitForExit($TimeoutSeconds * 1000))
{
    # Only the process started by this script is stopped.
    Stop-Process -Id $Process.Id -Force -ErrorAction SilentlyContinue
    Exit-With 3 "Timed out after ${TimeoutSeconds}s; stopped test process $($Process.Id). See $TestLog"
}
$ProcessExit = $Process.ExitCode

# ---- Evaluate ------------------------------------------------------------------------------------
$Problems = New-Object System.Collections.Generic.List[string]

$LogText = if (Test-Path $TestLog) { Get-Content $TestLog -Raw } else { '' }
$FoundMatch = [regex]::Match($LogText, 'Found (\d+) automation tests based on')
$CompleteMatch = [regex]::Match($LogText, 'TEST COMPLETE\. EXIT CODE: (-?\d+)')
$FoundCount = if ($FoundMatch.Success) { [int]$FoundMatch.Groups[1].Value } else { 0 }

if (-not $LogText) { $Problems.Add('Test log was not written.') }
if (-not $FoundMatch.Success) { $Problems.Add("No 'Found N automation tests' line (no test matched '$TestFilter'?).") }
elseif ($FoundCount -lt $MinimumTestCount) { $Problems.Add("Found $FoundCount test(s), expected at least $MinimumTestCount.") }
if (-not $CompleteMatch.Success) { $Problems.Add("No 'TEST COMPLETE' line (abnormal exit or crash?).") }
elseif ($CompleteMatch.Groups[1].Value -ne '0') { $Problems.Add("Automation reported EXIT CODE $($CompleteMatch.Groups[1].Value).") }

$IndexPath = Join-Path $ReportDir 'index.json'
$Report = $null
if (Test-Path $IndexPath)
{
    $Report = Get-Content $IndexPath -Raw -Encoding UTF8 | ConvertFrom-Json
}
else
{
    $Problems.Add('index.json was not generated.')
}

if ($Report)
{
    $Tests = @($Report.tests)
    Write-Result ("Tests: {0} | succeeded {1} | withWarnings {2} | failed {3} | notRun {4} | inProcess {5}" -f `
        $Tests.Count, $Report.succeeded, $Report.succeededWithWarnings, $Report.failed, $Report.notRun, $Report.inProcess)

    if ($Tests.Count -ne $FoundCount) { $Problems.Add("JSON has $($Tests.Count) test(s) but $FoundCount were found.") }
    if ($Report.succeeded -ne $FoundCount) { $Problems.Add("Only $($Report.succeeded) of $FoundCount test(s) succeeded.") }
    foreach ($Field in 'succeededWithWarnings', 'failed', 'notRun', 'inProcess')
    {
        if ($Report.$Field -ne 0) { $Problems.Add("$Field = $($Report.$Field).") }
    }

    foreach ($Test in $Tests | Where-Object { $_.state -ne 'Success' -or $_.warnings -ne 0 -or $_.errors -ne 0 })
    {
        Write-Result ("  [{0}] {1} (warnings {2}, errors {3})" -f $Test.state, $Test.fullTestPath, $Test.warnings, $Test.errors) 'Yellow'
        foreach ($Entry in @($Test.entries) | Where-Object { $_.event.type -ne 'Info' } | Select-Object -First 5)
        {
            Write-Result ("      {0}: {1}" -f $Entry.event.type, $Entry.event.message) 'DarkYellow'
        }
    }
}

if ($ProcessExit -ne 0) { $Problems.Add("Editor process exit code $ProcessExit.") }

if ($Problems.Count -gt 0)
{
    $Problems | ForEach-Object { Write-Result "  - $_" 'Red' }
    $Code = if (-not $CompleteMatch.Success) { 3 } else { 1 }
    Exit-With $Code "FAILED. Report: $ReportDir"
}

Exit-With 0 "PASSED: $FoundCount test(s) matching '$TestFilter'. Report: $ReportDir"
