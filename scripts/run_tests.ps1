# =============================================================================
# run_tests.ps1 - one-command build + run for all standalone test harnesses.
#
#   powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1          # everything (default)
#   ... -Only pmr_decoder,tablet_server                                     # subset by short name
#   ... -SkipBuild                                                          # reuse existing .exe files
#
# Harnesses:
#   pmr_decoder         self-contained decoder checks
#   pmr_feed            UDP loopback feed test (binds 127.0.0.1)
#   pmr_socket          socket pump smoke test
#   report_json         needs a Motec .ld/.ldx session file as input; SKIPPED
#                       with a clear message when no sample is found under
#                       data\samples\, samples\ or the repo root (data/ is gitignored)
#   tablet_server       binds 127.0.0.1:18765 briefly, stops itself
#   comparison_engine   diagnostic engine + legacy rule non-regression suite
#   front_understeer_units  FrontUndersteerRule evidence-unit regression (P1-1)
#
# Pure ASCII on purpose (PowerShell 5.1 reads BOM-less .ps1 as cp1252).
# Exit code: 0 = all built and passed; 1 = at least one build/test failure.
# Per-test console output is kept in scripts\<name>.log for inspection.
# =============================================================================

param(
    [string[]]$Only,      # short names to run (default: all)
    [switch]$SkipBuild,   # do not rebuild; use existing .exe files
    [int]$TimeoutSec = 180        # per-TEST timeout (seconds)
)

# Multi-TU bcc32c builds can take several minutes; keep this well above $TimeoutSec.
$buildTimeoutSec = if ($TimeoutSec -ge 600) { $TimeoutSec } else { 900 }

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$scriptDir  = $PSScriptRoot
if (-not $scriptDir) { $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path }
$repoRoot   = (Resolve-Path (Join-Path $scriptDir "..")).Path
$rsvars     = "C:\Program Files (x86)\Embarcadero\Studio\23.0\bin\rsvars.bat"

# Temp dir for the generated .bat wrappers; cleaned up before every exit.
$tempBatDir = Join-Path ([System.IO.Path]::GetTempPath()) ("mda_tests_" + [guid]::NewGuid().ToString("N").Substring(0,8))
New-Item -ItemType Directory -Force -Path $tempBatDir | Out-Null

# --- harness table: short name, exe, bcc32c args (relative to scripts\) ------
$HARNESS = @(
    # LiveChannelResolver.cpp: PmrLiveCapture.h declares ResolvedChannelTable (defined there).
    # RuleConfig.cpp: LiveChannelResolver.o references RuleConfig::instance().
    @{ Name="pmr_decoder";       Exe="test_pmr_decoder.exe";
        Args=@("-I..","-o","test_pmr_decoder.exe", "..\PmrLiveCapture.cpp", "..\LiveChannelResolver.cpp", "..\RuleConfig.cpp", "test_pmr_decoder.cpp") },
    # SessionRecorder.cpp: PmrFeedLap takes a SessionRecorder* for the .ld export buffer.
    @{ Name="pmr_feed";          Exe="test_pmr_feed.exe";
        Args=@("-I..","-o","test_pmr_feed.exe", "..\PmrLiveCapture.cpp", "..\LiveChannelResolver.cpp", "..\RuleConfig.cpp", "..\SessionRecorder.cpp", "test_pmr_feed.cpp") },
    @{ Name="pmr_socket";        Exe="test_pmr_socket.exe";
        Args=@("-I..","-o","test_pmr_socket.exe", "..\PmrLiveCapture.cpp", "..\LiveChannelResolver.cpp", "..\RuleConfig.cpp", "test_pmr_socket.cpp") },
    # VehicleDb*.cpp + ReleaseInfo.cpp: LapReportGenerator now references Ams2VehicleDb (same set as comparison_engine).
    @{ Name="report_json";       Exe="test_report_json.exe"; NeedsDataFile=$true;
        Args=@("-I..","-o","test_report_json.exe", "..\analyze_motec_setup.cpp", "..\MotecToCSV.cpp",
              "..\RuleConfig.cpp", "..\LapReportGenerator.cpp", "..\VehicleDb.cpp", "..\ReleaseInfo.cpp",
              "..\VehicleDbData_A_F.cpp","..\VehicleDbData_F_M.cpp","..\VehicleDbData_M_S.cpp","..\VehicleDbData_S_V.cpp",
              "test_report_json.cpp", "rtl.lib","vcl.lib","cp32mt.lib") },
    # No vcl/cp32mt: HttpServer + test are pure C++; cp32mt's VCL-aware CRT drags in unsatisfiable System:: symbols.
    # Explicit libs (bare names, resolved via rsvars env): psdk import set for WinAPI refs from the objects,
    # win32c cp32mti.lib for std::thread/mutex/atomic (__Mtx_*/__Cnd_*), rtle.lib last for __InitVCL/__ExitVCL. Order matters (TIL). Sockets via pragma comment in test file.
    @{ Name="tablet_server";     Exe="test_tablet_server.exe";
        Args=@("-I..","-o","test_tablet_server.exe", "..\HttpServer.cpp", "test_tablet_server.cpp",
              "rtl.lib","kernel32.lib","user32.lib","gdi32.lib","advapi32.lib","shcore.lib","wtsapi32.lib","Uxtheme.lib","windowscodecs.lib",
              "cp32mti.lib","rtle.lib") },
    @{ Name="comparison_engine"; Exe="test_comparison_engine.exe";
        Args=@("-I..","-o","test_comparison_engine.exe", "..\analyze_motec_setup.cpp", "..\MotecToCSV.cpp",
              "..\RuleConfig.cpp", "..\LapReportGenerator.cpp", "..\VehicleDb.cpp", "..\ReleaseInfo.cpp",
              "..\VehicleDbData_A_F.cpp","..\VehicleDbData_F_M.cpp","..\VehicleDbData_M_S.cpp","..\VehicleDbData_S_V.cpp",
              "test_comparison_engine.cpp", "rtl.lib","vcl.lib","cp32mt.lib","winhttp.lib") },
    # P0-3 regression: synthetic LD buffers (no sample file) exercising the
    # block-header bounds guard in DecodeMotecLd. MotecToCSV.cpp only.
    @{ Name="ld_bounds";         Exe="test_ld_bounds.exe";
        Args=@("-I..","-o","test_ld_bounds.exe", "..\MotecToCSV.cpp", "test_ld_bounds.cpp",
              "rtl.lib","cp32mt.lib","rtle.lib") },
    # P1-9 regression: synthetic .ldx documents exercising the beacon-marker
    # anchoring and plausibility gates in ReadBeaconMarkers, plus writer roundtrip.
    @{ Name="ldx_markers";       Exe="test_ldx_markers.exe";
        Args=@("-I..","-o","test_ldx_markers.exe", "..\MotecToCSV.cpp", "..\LdEncoder.cpp", "..\SessionRecorder.cpp", "test_ldx_markers.cpp",
              "rtl.lib","cp32mt.lib","rtle.lib") },
    # P1-8 regression: channel-based lap-boundary fallback in parseMotecLd when no
    # .ldx marker file is present. Builds synthetic LD files, so it needs the full
    # parser TU set (same as report_json); g_thresholds comes from analyze_motec_setup.cpp.
    @{ Name="lap_boundaries";    Exe="test_lap_boundaries.exe";
        Args=@("-I..","-o","test_lap_boundaries.exe", "..\analyze_motec_setup.cpp", "..\MotecToCSV.cpp",
              "..\RuleConfig.cpp", "..\LapReportGenerator.cpp", "..\VehicleDb.cpp", "..\ReleaseInfo.cpp",
              "..\VehicleDbData_A_F.cpp","..\VehicleDbData_F_M.cpp","..\VehicleDbData_M_S.cpp","..\VehicleDbData_S_V.cpp",
              "test_lap_boundaries.cpp", "rtl.lib","vcl.lib","cp32mt.lib") },
    # Stage 2a corner segmentation. Header-only (CornerAnalysis.h / CornerSegmenter.h come in via
    # MotecSetupAnalyzer.h), so nothing but the test TU is compiled; this harness owns g_thresholds.
    @{ Name="corner_analysis";   Exe="test_corner_analysis.exe";
        Args=@("-I..","-o","test_corner_analysis.exe", "test_corner_analysis.cpp", "rtl.lib") },
    # P1-1 regression: FrontUndersteerRule lateral-G evidence units. Drives one
    # detector straight off a hand-built DataProvider, so only RuleConfig.cpp is
    # needed (rankCauses -> RuleConfig::instance()); this harness owns g_thresholds.
    @{ Name="front_understeer_units"; Exe="test_front_understeer_units.exe";
        Args=@("-I..","-o","test_front_understeer_units.exe", "..\RuleConfig.cpp",
              "test_front_understeer_units.cpp", "rtl.lib") },
    # P2-5: AnalysisResult category -> ReportSection routing. mapAnalysisResultToReportSection is
    # inline in MotecSetupAnalyzer.h and touches nothing else, so the test TU alone is compiled.
    @{ Name="section_mapping";   Exe="test_section_mapping.exe";
        Args=@("-I..","-o","test_section_mapping.exe", "test_section_mapping.cpp", "rtl.lib") },
    # P1-12 regression: buildDataProviderFromLap ride-height fallback. The builder is inline in
    # MotecSetupAnalyzer.h; RuleConfig.cpp is only needed for the mapping.json Rake row in test H.
    @{ Name="ride_height_fallback"; Exe="test_ride_height_fallback.exe";
        Args=@("-I..","-o","test_ride_height_fallback.exe", "..\RuleConfig.cpp",
              "test_ride_height_fallback.cpp", "rtl.lib") },
    # P1-5 parity guard: mapping.json LIVE rows vs the LiveChannelResolver dispatch table.
    # Needs RuleConfig.cpp (loadChannelMappings) + LiveChannelResolver.cpp (build/validate);
    # reads ..\MotecDataAnalyser.mapping.json relative to scripts\ (the harness cwd).
    # NOTE the name: anything containing "patch" (e.g. "dispatch") makes the COFF linker
    # embed requestedExecutionLevel=highestAvailable, so the exe only runs elevated.
    @{ Name="mapping_sink_parity"; Exe="test_mapping_sink_parity.exe";
        Args=@("-I..","-o","test_mapping_sink_parity.exe", "..\LiveChannelResolver.cpp",
              "..\RuleConfig.cpp", "test_mapping_sink_parity.cpp", "rtl.lib") },
    # P2-6: reportjson::looksLikeUtf8()/toUtf8()/jsonEscape() encoding contract.
    # ReportJsonWriter.h is header-only and the test only calls inline functions,
    # so the test TU alone is compiled; this harness owns g_thresholds.
    @{ Name="json_encoding";     Exe="test_json_encoding.exe";
        Args=@("-I..","-o","test_json_encoding.exe", "test_json_encoding.cpp", "rtl.lib") },
    # P2-6: French label coverage over the LIVE rule catalog + AnalysisAlias name table.
    # RuleConfig.cpp supplies buildDefaults(); ReportLabels.h / MotecSetupAnalyzer.h are
    # header-only, so this harness owns g_thresholds.
    @{ Name="report_labels";     Exe="test_report_labels.exe";
        Args=@("-I..","-o","test_report_labels.exe", "..\RuleConfig.cpp",
              "test_report_labels.cpp", "rtl.lib") },
    # P2-7: drives the five diag:: detectors that comparison_engine never fires.
    # DiagnosticEngine.h / MotecSetupAnalyzer.h are header-only; RuleConfig.cpp
    # supplies the symptom catalog, so this harness owns g_thresholds.
    @{ Name="diagnostic_engine"; Exe="test_diagnostic_engine.exe";
        Args=@("-I..","-o","test_diagnostic_engine.exe", "..\RuleConfig.cpp",
              "test_diagnostic_engine.cpp", "rtl.lib") },
    # P2-7: self-update decision logic -- version compare, update gate, asset pick,
    # digest propagation. RuleConfig.cpp supplies JsonParser; no network is used.
    # NB: do NOT put "update"/"install"/"setup"/"patch" in the exe name -- the linker
    # embeds requestedExecutionLevel=highestAvailable and the harness silently fails unelevated.
    @{ Name="release_info";      Exe="test_release_info.exe";
        Args=@("-I..","-o","test_release_info.exe", "..\ReleaseInfo.cpp", "..\RuleConfig.cpp",
              "test_release_info.cpp", "rtl.lib","vcl.lib","cp32mt.lib","winhttp.lib","rtle.lib") },
    # Stage 2a spec 13.1 acceptance on a real session file. Needs the parser TU set
    # (same as report_json); g_thresholds comes from analyze_motec_setup.cpp.
    @{ Name="corner_realfile";   Exe="test_corner_realfile.exe"; NeedsDataFile=$true; TakesSample=$true;
        Args=@("-I..","-o","test_corner_realfile.exe", "..\analyze_motec_setup.cpp", "..\MotecToCSV.cpp",
              "..\RuleConfig.cpp", "..\LapReportGenerator.cpp", "..\VehicleDb.cpp", "..\ReleaseInfo.cpp",
              "..\VehicleDbData_A_F.cpp","..\VehicleDbData_F_M.cpp","..\VehicleDbData_M_S.cpp","..\VehicleDbData_S_V.cpp",
              "test_corner_realfile.cpp", "rtl.lib","vcl.lib","cp32mt.lib") }
)

# --- helpers ------------------------------------------------------------------
function Remove-TempBatDir() {
    if (Test-Path $tempBatDir) { Remove-Item -Recurse -Force $tempBatDir -ErrorAction SilentlyContinue }
}

function Test-WaitForExit([System.Diagnostics.Process]$p, [int]$TimeoutSec) {
    # Bounded wait: returns true if the process exited within TimeoutSec.
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while (-not $p.HasExited -and ((Get-Date) -lt $deadline)) { Start-Sleep -Milliseconds 100 }
    return $p.HasExited
}

function Stop-ProcessTree([int]$Pid_) {
    # Kill children first (cmd.exe -> bcc32c/exe), then the root. Best effort only:
    # a timeout means we are giving up on this test, so never throw here.
    try {
        Get-CimInstance Win32_Process -Filter ("ParentId = " + $Pid_) | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    } catch {}
    try { Stop-Process -Id $Pid_ -Force -ErrorAction SilentlyContinue } catch {}
}

function Write-BatFile([string]$Path, [string[]]$Lines) {
    # ASCII-only content; cmd.exe reads .bat as ANSI.
    Set-Content -LiteralPath $Path -Value ($Lines | ForEach-Object { $_ + "`r`n" }) `
                -Encoding Ascii -NoNewline
}

function Run-BatBounded([string]$Bat, [string]$LogPath, [int]$TimeoutSec) {
    # Runs a .bat file; the bat itself redirects its output to $LogPath (see Test-*Harness).
    foreach ($f in @($LogPath, $LogPath + ".err")) { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force } }
    $p = $null
    try {
        # Redirection lives INSIDE the .bat file. Do NOT pass ">" / "2>" through the argument
        # string: PS quotes any argument containing a special character, so cmd.exe receives
        # literal '>C:\...' text instead of redirection (observed: empty logs + bogus exit codes).
        #
        # Start-Process -PassThru is deliberately NOT used: its handle cannot read .ExitCode once
        # the child has exited (it returns empty), and [int]'' silently becomes 0 -- which made
        # EVERY harness report PASS even when its assertions failed. ProcessStartInfo/Process.Start
        # keeps the exit status readable after WaitForExit.
        $si = New-Object System.Diagnostics.ProcessStartInfo
        $si.FileName        = "cmd.exe"
        $si.Arguments       = '/c "' + $Bat + '"'
        $si.WorkingDirectory = Split-Path $Bat
        $si.UseShellExecute = $false
        $si.CreateNoWindow  = $true
        $p = [System.Diagnostics.Process]::Start($si)
    } catch {
        Add-Content -LiteralPath $LogPath -Value ("ERROR: " + $_.Exception.Message)
        return 1200
    }
    if (-not (Test-WaitForExit $p $TimeoutSec)) { Stop-ProcessTree $p.Id; return "timeout" }
    Start-Sleep -Milliseconds 50   # let redirected stdout flush before we read it
    try {
        $code = $p.ExitCode
        if ($null -eq $code) {
            Add-Content -LiteralPath $LogPath -Value "ERROR: exit code unavailable"
            return 1202
        }
        return [int]$code          # process exit code, or the string "timeout"
    } catch {
        Add-Content -LiteralPath $LogPath -Value ("ERROR: reading ExitCode failed: " + $_.Exception.Message)
        return 1201
    } finally {
        if ($p) { $p.Dispose() }
    }
}

function Test-BuildHarness {
    param([hashtable]$H, [string]$LogPath)
    # rsvars.bat + bcc32c must run in ONE cmd.exe process (env does not persist).
    # Redirection is inside the bat (not via Start-Process args): bcc32c's exit code becomes cmd's.
    $bat = Join-Path $tempBatDir ("build_" + $H.Name + ".tmp.bat")
    Write-BatFile -Path $bat -Lines @(
        '@echo off',
        ('call "' + $rsvars + '" >nul 2>&1'),
        ('cd /d "' + $scriptDir + '"'),
        ('del /q ' + $H.Exe),
        ('bcc32c ' + ($H.Args -join " ") + ' >"' + $LogPath + '" 2>"' + $LogPath + '.err"')
    )

    # Builds get their own (longer) timeout: a zero/short value here used to kill the build
    # instantly and orphan bcc32c, which then kept writing logs in the background.
    return (Run-BatBounded -Bat $bat -LogPath $LogPath -TimeoutSec $buildTimeoutSec)
}

function Test-RunHarness {
    param([hashtable]$H, [string[]]$ExtraArgs, [string]$LogPath, [int]$TimeoutSec = 180)
    if (-not (Test-Path (Join-Path $scriptDir $H.Exe))) { return "missing" }
    # bcc32c console apps are ANSI; a UTF-16 log would garble their output.
    try { [System.IO.File]::Delete((Join-Path $scriptDir $LogPath)) } catch {}
    # Redirection is inside the bat (not via Start-Process args): the exe's exit code becomes cmd's.
    $exePath = Join-Path $scriptDir $H.Exe
    $bat     = Join-Path $tempBatDir ("run_" + $H.Name + ".tmp.bat")
    Write-BatFile -Path $bat -Lines @(
        '@echo off',
        'chcp 65001 >nul',
        ('cd /d "' + $scriptDir + '"')
    )
    if ($ExtraArgs) {
        $exeLine = '"' + $exePath + '" ' + (($ExtraArgs | ForEach-Object { '"' + $_ + '"' }) -join " ")
    } else {
        $exeLine = '"' + $exePath + '"'
    }
    Add-Content -LiteralPath $bat -Value ($exeLine + ' >"' + $LogPath + '" 2>"' + $LogPath + '.err"') `
                -Encoding Ascii -NoNewline
    return (Run-BatBounded -Bat $bat -LogPath $LogPath -TimeoutSec $TimeoutSec)
}

# --- select harnesses ---------------------------------------------------------
$selected = if ($Only) { @($HARNESS | Where-Object { $Only -contains $_.Name }) } else { $HARNESS }
if (-not $selected.Count) { Write-Host "No matching harness in: $($Only -join ', ')" ; Remove-TempBatDir; exit 1 }

# --- locate a sample .ld/.ldx for report_json ----------------------------------
$sampleFile = $null
foreach ($dir in @((Join-Path $repoRoot "data\samples"), (Join-Path $repoRoot "samples"))) {
    if (Test-Path $dir) {
        # Recurse into subdirs (AMS2/, AC_EVO/); use .Extension to avoid PS5.1 -Include quirks.
        $f = Get-ChildItem -LiteralPath $dir -Recurse -File |
             Where-Object { $_.Extension -eq ".ld" -or $_.Extension -eq ".ldx" } | Select-Object -First 1
        if ($f) { $sampleFile = $f.FullName; break }
    }
}
if (-not $sampleFile) {
    # Fallback: repo root, proper extension filter (avoids matching .gitignore etc.)
    $f = Get-ChildItem -LiteralPath $repoRoot -Recurse -Depth 4 -File |
         Where-Object { ($_.Extension -eq ".ld" -or $_.Extension -eq ".ldx") } |
         Where-Object { $_.FullName -notmatch "\\(Win32|scripts)\\" } | Select-Object -First 1
    if ($f) { $sampleFile = $f.FullName }
}

# Prefer an AMS2 sample for corner_realfile: that profile exposes a lap-distance
# channel, so it is the only one that can reach the geometric identity tier.
$sampleFileAms2 = $null
foreach ($dir in @((Join-Path $repoRoot "data\samples\AMS2"), (Join-Path $repoRoot "data\samples"))) {
    if (Test-Path $dir) {
        $f = Get-ChildItem -LiteralPath $dir -Recurse -File |
             Where-Object { ($_.Extension -eq ".ld" -or $_.Extension -eq ".ldx") -and $_.FullName -match "AMS2" } |
             Sort-Object Length -Descending | Select-Object -First 1
        if ($f) { $sampleFileAms2 = $f.FullName; break }
    }
}

# --- build --------------------------------------------------------------------
Write-Host ""
$builtOk = @{}   # name -> true for harnesses built successfully in THIS run; a stale .exe from an
                 # earlier session must never mask a failed build (false-positive guard)
if (-not $SkipBuild) {
    Write-Host "=== Building $($selected.Count) harness(es) (bcc32c via rsvars.bat) ===" -ForegroundColor Cyan
    foreach ($h in $selected) {
        $log = Join-Path $scriptDir ("build_" + $h.Name + ".log")
        Write-Host ("  build " + $h.Name.PadRight(18)) -NoNewline
        if ((Test-BuildHarness -H $h -LogPath $log) -eq 0) {   # exit code; 0 = success (PS: bare 0 is falsy!)
            Write-Host " OK" -ForegroundColor Green
            $builtOk[$h.Name] = $true
        } else {
            Write-Host (" FAILED -> scripts\build_" + $h.Name + ".log") -ForegroundColor Red
        }
    }
}

# --- run ----------------------------------------------------------------------
Write-Host ""
$passCount = 0; $failList = @(); $skipList = @()
foreach ($h in $selected) {
    if (-not (Test-Path (Join-Path $scriptDir $h.Exe))) {
        Write-Host ("  " + $h.Name.PadRight(18)) -NoNewline
        Write-Host " SKIPPED (build failed or --SkipBuild with no .exe)" -ForegroundColor Yellow
        if ($SkipBuild) { $skipList += $h.Name } else { $failList += $h.Name }
        continue
    }

    # A build that just FAILED must not be run against a stale exe from an earlier session.
    if (-not $SkipBuild -and -not $builtOk.ContainsKey($h.Name)) {
        Write-Host ("  " + $h.Name.PadRight(18)) -NoNewline
        Write-Host " SKIPPED (build failed; refusing to run stale .exe)" -ForegroundColor Yellow
        if ($failList -notcontains $h.Name) { $failList += $h.Name }   # already listed by the build loop
        continue
    }

    # report_json needs a session file; skip cleanly when none is available.
    if (($h.ContainsKey("NeedsDataFile") -and $h.NeedsDataFile) -and -not $sampleFile) {
        Write-Host ("  " + $h.Name.PadRight(18)) -NoNewline
        Write-Host " SKIPPED (no .ld/.ldx sample under data\samples\, samples\ or repo root)" -ForegroundColor Yellow
        $skipList += $h.Name
        continue
    }

    # Only the two file-driven harnesses take the sample .ld/.ldx (argv[1]);
    # other harnesses are self-contained, and tablet_server treats any argument
    # as a usage error. corner_realfile prefers an AMS2 sample because that is
    # the profile that exposes a lap-distance channel (spec 13.1 wants a
    # position-capable profile); any other file still exercises the Tier 3 path.
    $extra = @()
    if ($h.ContainsKey("TakesSample") -and $h.TakesSample -and $sampleFile) {
        $sf = $sampleFile
        if ($h.Name -eq "corner_realfile" -and $sampleFileAms2) { $sf = $sampleFileAms2 }
        $extra = @($sf)
    } elseif ($h.Name -eq "report_json" -and $sampleFile) { $extra = @($sampleFile) }
    Write-Host ("  run   " + $h.Name.PadRight(18)) -NoNewline
    $rc = Test-RunHarness -H $h -ExtraArgs $extra `
                          -LogPath (Join-Path $scriptDir ($h.Name + ".log")) -TimeoutSec $TimeoutSec
    switch ($rc) {
        0       { Write-Host " PASS" -ForegroundColor Green;   $passCount++ }
        "timeout"{ Write-Host (" TIMEOUT after " + $TimeoutSec + "s") -ForegroundColor Red; $failList += $h.Name }
        default { Write-Host (" FAILED (exit " + $rc + ") -> scripts\" + $h.Name + ".log" ) -ForegroundColor Red; $failList += $h.Name }
    }
}

# --- summary ------------------------------------------------------------------
Write-Host ""
$skipNote = if ($skipList) { "; skipped: $($skipList -join ', ')" } else { "" }
if (-not $SkipBuild) { Write-Host ("Built " + $selected.Count + " harness(es).") }
if ($failList) {
    Write-Host ("RESULT: FAIL -- failed: $($failList -join ', ')") -ForegroundColor Red
    Remove-TempBatDir; exit 1
} else {
    Write-Host ("RESULT: PASS -- " + $passCount + "/" + $selected.Count + " passed" + $skipNote) -ForegroundColor Green
    Remove-TempBatDir; exit 0
}
