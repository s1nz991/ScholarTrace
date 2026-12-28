param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$LauncherArgs
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$AppDir = Split-Path -Parent $ScriptDir
Set-Location $AppDir

$Mode = ""
$ExplicitDbPath = ""
if ($LauncherArgs -and $LauncherArgs.Count -gt 0) {
    if ($LauncherArgs[0].StartsWith("-")) {
        $Mode = $LauncherArgs[0]
    } else {
        $ExplicitDbPath = $LauncherArgs[0]
    }
}

$HostAddr = "127.0.0.1"
$Port = if ($env:SCHOLARTRACE_PORT -and ($env:SCHOLARTRACE_PORT -match '^\d+$')) { [int]$env:SCHOLARTRACE_PORT } else { 8080 }
$StartupTimeoutSec = if ($env:SCHOLARTRACE_STARTUP_TIMEOUT_SEC -and ($env:SCHOLARTRACE_STARTUP_TIMEOUT_SEC -match '^\d+$')) { [int]$env:SCHOLARTRACE_STARTUP_TIMEOUT_SEC } else { 90 }

$BackendBin = Join-Path $AppDir "scholartrace.exe"
$DbPath = Join-Path $AppDir "data\scholartrace.db"
$PapersDir = Join-Path $AppDir "data\papers"
$WebDir = Join-Path $AppDir "web"
$WebIndex = Join-Path $WebDir "index.html"

$RuntimeDir = Join-Path $env:TEMP "scholartrace"
$PidFile = Join-Path $RuntimeDir "managed_backend.pid"
$PortFile = Join-Path $RuntimeDir "managed_backend.port"
$BackendLog = Join-Path $RuntimeDir "backend.log"
$BackendErrLog = Join-Path $RuntimeDir "backend.err.log"
$ProfileBase = if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA "ScholarTrace\browser-profile" } else { Join-Path $RuntimeDir "browser-profile" }

New-Item -ItemType Directory -Force -Path $RuntimeDir | Out-Null

function Write-Log([string]$Msg) {
    [Console]::Error.WriteLine("[ScholarTrace] $Msg")
}

function Load-EnvFile([string]$FilePath) {
    if (-not (Test-Path -LiteralPath $FilePath)) { return }
    foreach ($rawLine in Get-Content -LiteralPath $FilePath -ErrorAction SilentlyContinue) {
        $line = $rawLine.Trim()
        if ([string]::IsNullOrWhiteSpace($line) -or $line.StartsWith("#")) { continue }
        if ($line.StartsWith("export ")) { $line = $line.Substring(7).Trim() }
        $eqIdx = $line.IndexOf("=")
        if ($eqIdx -lt 1) { continue }
        $key = $line.Substring(0, $eqIdx).Trim()
        $val = $line.Substring($eqIdx + 1).Trim()
        if ($key -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') { continue }
        if (($val.StartsWith('"') -and $val.EndsWith('"') -and $val.Length -ge 2) -or
            ($val.StartsWith("'") -and $val.EndsWith("'") -and $val.Length -ge 2)) {
            $val = $val.Substring(1, $val.Length - 2)
        }
        $existing = [Environment]::GetEnvironmentVariable($key, "Process")
        if ([string]::IsNullOrEmpty($existing) -and -not [string]::IsNullOrEmpty($val)) {
            [Environment]::SetEnvironmentVariable($key, $val, "Process")
        }
    }
}

function Test-ScholarTraceHealth([int]$CheckPort) {
    try {
        $url = "http://${HostAddr}:${CheckPort}/api/health"
        $resp = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 2 -ErrorAction Stop
        if ($resp.StatusCode -eq 200 -and $resp.Content -like '*"status":"ok"*' -and $resp.Content -like '*"service":"ScholarTrace"*') {
            return $true
        }
    } catch { }
    return $false
}

function Test-PortInUse([int]$CheckPort) {
    $tcp = $null
    try {
        $tcp = New-Object System.Net.Sockets.TcpClient
        $ar = $tcp.BeginConnect($HostAddr, $CheckPort, $null, $null)
        if ($ar.AsyncWaitHandle.WaitOne(250, $false)) {
            $tcp.EndConnect($ar)
            return $true
        }
        return $false
    } catch {
        return $false
    } finally {
        if ($tcp) { $tcp.Close() }
    }
}

function Stop-ManagedBackend {
    if (-not (Test-Path -LiteralPath $PidFile)) {
        Write-Log "No launcher-managed backend PID file found."
        return
    }
    $pidText = (Get-Content -LiteralPath $PidFile -ErrorAction SilentlyContinue | Select-Object -First 1)
    if ($pidText -and ($pidText.Trim() -match '^\d+$')) {
        $mpid = [int]$pidText.Trim()
        $proc = Get-Process -Id $mpid -ErrorAction SilentlyContinue
        if ($proc -and $proc.ProcessName -like "scholartrace*") {
            Write-Log "Stopping ScholarTrace backend (PID $mpid)..."
            try {
                Stop-Process -Id $mpid -ErrorAction SilentlyContinue
                $proc.WaitForExit(10000) | Out-Null
                if (-not $proc.HasExited) {
                    Stop-Process -Id $mpid -Force -ErrorAction SilentlyContinue
                }
            } catch { }
            Write-Log "Backend stopped."
        }
    }
    Remove-Item -LiteralPath $PidFile -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $PortFile -Force -ErrorAction SilentlyContinue
}

function Find-AppBrowser {
    if ($env:SCHOLARTRACE_BROWSER -and (Test-Path -LiteralPath $env:SCHOLARTRACE_BROWSER)) {
        return $env:SCHOLARTRACE_BROWSER
    }
    $candidates = @(
        "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
        "${env:ProgramFiles}\Microsoft\Edge\Application\msedge.exe",
        "${env:ProgramFiles}\Google\Chrome\Application\chrome.exe",
        "${env:ProgramFiles(x86)}\Google\Chrome\Application\chrome.exe",
        "${env:LOCALAPPDATA}\Google\Chrome\Application\chrome.exe",
        "${env:LOCALAPPDATA}\Chromium\Application\chrome.exe",
        "${env:ProgramFiles}\BraveSoftware\Brave-Browser\Application\brave.exe"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path -LiteralPath $c)) {
            return $c
        }
    }
    return $null
}

# Load user-private and project-local .env safely
if ($env:APPDATA) {
    Load-EnvFile (Join-Path $env:APPDATA "ScholarTrace\env")
}
Load-EnvFile (Join-Path $AppDir ".env")

# Re-read PORT if set in .env
if ($env:SCHOLARTRACE_PORT -and ($env:SCHOLARTRACE_PORT -match '^\d+$')) {
    $Port = [int]$env:SCHOLARTRACE_PORT
}

# Ensure portable Poppler or .semantic-venv on PATH for child processes if present
$PopplerBins = @(
    (Join-Path $AppDir ".tools\poppler\Library\bin"),
    (Join-Path $AppDir ".tools\poppler\bin")
)
foreach ($pb in $PopplerBins) {
    if (Test-Path -LiteralPath $pb) {
        $env:PATH = "$pb;$env:PATH"
    }
}

switch ($Mode) {
    "--stop" {
        Stop-ManagedBackend
        exit 0
    }
    "--status" {
        $checkPort = $Port
        if (Test-Path -LiteralPath $PortFile) {
            $savedP = (Get-Content -LiteralPath $PortFile -ErrorAction SilentlyContinue | Select-Object -First 1)
            if ($savedP -and ($savedP.Trim() -match '^\d+$')) { $checkPort = [int]$savedP.Trim() }
        }
        if (Test-ScholarTraceHealth $checkPort) {
            $resp = Invoke-WebRequest -Uri "http://${HostAddr}:${checkPort}/api/health" -UseBasicParsing -TimeoutSec 2
            Write-Output $resp.Content
            exit 0
        } else {
            Write-Log "ScholarTrace backend is not running on http://${HostAddr}:${checkPort}."
            exit 1
        }
    }
    "--help" {
        Write-Output "Usage: launch.bat [--backend-only | --status | --stop | --help]"
        exit 0
    }
    "-h" {
        Write-Output "Usage: launch.bat [--backend-only | --status | --stop | --help]"
        exit 0
    }
}

# Pre-flight validation
if (-not (Test-Path -LiteralPath $BackendBin)) {
    Write-Log "ERROR: scholartrace.exe was not found at $BackendBin."
    Write-Log "Run setup-windows.bat first to build the backend and verify dependencies."
    exit 1
}
if (-not (Test-Path -LiteralPath $WebIndex)) {
    Write-Log "ERROR: Compiled frontend bundle not found at $WebIndex."
    exit 1
}

# Optional explicit database path argument or SCHOLARTRACE_DB env var
if (-not [string]::IsNullOrWhiteSpace($ExplicitDbPath)) {
    if (-not (Test-Path -LiteralPath $ExplicitDbPath)) {
        Write-Log "ERROR: Specified database file not found: $ExplicitDbPath"
        exit 1
    }
    $DbPath = (Resolve-Path -LiteralPath $ExplicitDbPath).Path
    $PapersDir = Join-Path (Split-Path -Parent $DbPath) "papers"
} elseif (-not [string]::IsNullOrWhiteSpace($env:SCHOLARTRACE_DB)) {
    if (-not (Test-Path -LiteralPath $env:SCHOLARTRACE_DB)) {
        Write-Log "ERROR: SCHOLARTRACE_DB file not found: $($env:SCHOLARTRACE_DB)"
        exit 1
    }
    $DbPath = (Resolve-Path -LiteralPath $env:SCHOLARTRACE_DB).Path
    $PapersDir = Join-Path (Split-Path -Parent $DbPath) "papers"
}
if (-not [string]::IsNullOrWhiteSpace($env:SCHOLARTRACE_PAPERS_DIR)) {
    $PapersDir = $env:SCHOLARTRACE_PAPERS_DIR
}
Write-Log "Using database: $DbPath"

# Ensure data directory exists (never overwrites existing DB!)
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $DbPath) | Out-Null
New-Item -ItemType Directory -Force -Path $PapersDir | Out-Null

$SpawnedHere = $false
$BackendProc = $null

# Check if ScholarTrace is already running or if port is occupied by another app
if (Test-ScholarTraceHealth $Port) {
    Write-Log "Reusing already-running ScholarTrace backend on http://${HostAddr}:${Port}."
} else {
    if (Test-PortInUse $Port) {
        Write-Log "Port $Port is occupied by another application. Searching for a free local port..."
        $foundFree = $false
        for ($cand = $Port + 1; $cand -le ($Port + 20); $cand++) {
            if (Test-ScholarTraceHealth $cand) {
                $Port = $cand
                $foundFree = $true
                Write-Log "Reusing running ScholarTrace backend on http://${HostAddr}:${Port}."
                break
            }
            if (-not (Test-PortInUse $cand)) {
                $Port = $cand
                $foundFree = $true
                Write-Log "Selected available port $Port."
                break
            }
        }
        if (-not $foundFree) {
            Write-Log "ERROR: Ports $Port through $($Port + 20) are all occupied. Set SCHOLARTRACE_PORT to a free port."
            exit 1
        }
    }

    if (-not (Test-ScholarTraceHealth $Port)) {
        Write-Log "Starting ScholarTrace C17 backend on http://${HostAddr}:${Port} ..."
        $BackendProc = Start-Process -FilePath $BackendBin `
            -ArgumentList @("serve", "--port", "$Port", "--db", $DbPath, "--papers-dir", $PapersDir, "--web", $WebDir) `
            -WorkingDirectory $AppDir `
            -WindowStyle Hidden `
            -RedirectStandardOutput $BackendLog `
            -RedirectStandardError $BackendErrLog `
            -PassThru

        Set-Content -LiteralPath $PidFile -Value $BackendProc.Id -Encoding ASCII
        Set-Content -LiteralPath $PortFile -Value $Port -Encoding ASCII
        $SpawnedHere = $true

        # Poll /api/health until ready or backend crashes
        $deadline = (Get-Date).AddSeconds($StartupTimeoutSec)
        $ready = $false
        while ((Get-Date) -lt $deadline) {
            if (Test-ScholarTraceHealth $Port) {
                $ready = $true
                break
            }
            if ($BackendProc.HasExited) {
                Write-Log "ERROR: ScholarTrace backend exited unexpectedly (code $($BackendProc.ExitCode))."
                if (Test-Path -LiteralPath $BackendErrLog) {
                    Write-Log "--- Backend stderr ---"
                    Get-Content -LiteralPath $BackendErrLog -Tail 20 | ForEach-Object { Write-Log $_ }
                }
                if (Test-Path -LiteralPath $BackendLog) {
                    Write-Log "--- Backend stdout ---"
                    Get-Content -LiteralPath $BackendLog -Tail 20 | ForEach-Object { Write-Log $_ }
                }
                Remove-Item -LiteralPath $PidFile -Force -ErrorAction SilentlyContinue
                exit 1
            }
            Start-Sleep -Milliseconds 300
        }

        if (-not $ready) {
            Write-Log "ERROR: Timed out after ${StartupTimeoutSec}s waiting for http://${HostAddr}:${Port}/api/health."
            Stop-ManagedBackend
            exit 1
        }
        Write-Log "Backend ready at http://${HostAddr}:${Port}."
        try {
            $healthObj = Invoke-RestMethod -Uri "http://${HostAddr}:${Port}/api/health" -TimeoutSec 2 -ErrorAction SilentlyContinue
            if ($healthObj -and $null -ne $healthObj.indexed_papers) {
                Write-Log "Indexed papers loaded: $($healthObj.indexed_papers)"
                if ([int]$healthObj.indexed_papers -lt 10) {
                    Write-Log "Note: small local corpus ($($healthObj.indexed_papers) papers). Copy your Ubuntu data\scholartrace.db here or pass its path to launch.bat."
                }
            }
        } catch { }
    }
}

if ($Mode -eq "--backend-only") {
    exit 0
}

$AppUrl = "http://${HostAddr}:${Port}/"
$BrowserExe = Find-AppBrowser

if ($BrowserExe) {
    New-Item -ItemType Directory -Force -Path $ProfileBase | Out-Null
    Write-Log "Opening ScholarTrace desktop window ($BrowserExe)..."
    $browserProc = Start-Process -FilePath $BrowserExe `
        -ArgumentList @(
            "--app=$AppUrl",
            "--user-data-dir=$ProfileBase",
            "--no-first-run",
            "--no-default-browser-check",
            "--disable-extensions",
            "--window-size=1440,920"
        ) `
        -PassThru

    try {
        $browserProc.WaitForExit()
    } finally {
        if ($SpawnedHere) {
            Stop-ManagedBackend
        }
    }
} else {
    Write-Log "Edge/Chrome not found; opening $AppUrl in default browser."
    Write-Log "Close this console window or run 'launch.bat --stop' to stop ScholarTrace."
    Start-Process $AppUrl
    if ($SpawnedHere -and $BackendProc) {
        try {
            $BackendProc.WaitForExit()
        } finally {
            Stop-ManagedBackend
        }
    }
}
exit 0
