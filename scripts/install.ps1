$ErrorActionPreference = "Stop"

$Repo = if ($env:MACRODUCK_REPO) { $env:MACRODUCK_REPO } else { "lexvicacom/macroduck" }
$Version = if ($env:MACRODUCK_VERSION) { $env:MACRODUCK_VERSION } else { "latest" }
$InstallDir = if ($env:MACRODUCK_INSTALL_DIR) { $env:MACRODUCK_INSTALL_DIR } else { Join-Path $env:LOCALAPPDATA "macroduck\bin" }

$Asset = "macroduck-windows-amd64.exe"
$BaseUrl = if ($Version -eq "latest") {
    "https://github.com/$Repo/releases/latest/download"
} else {
    "https://github.com/$Repo/releases/download/$Version"
}

$TmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("macroduck-install-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $TmpDir | Out-Null

try {
    $BinTmp = Join-Path $TmpDir $Asset
    Write-Host "Downloading $Asset ($Version) from $Repo..."
    Invoke-WebRequest -Uri "$BaseUrl/$Asset" -OutFile $BinTmp -UseBasicParsing

    $SumsTmp = Join-Path $TmpDir "SHA256SUMS.txt"
    try {
        Invoke-WebRequest -Uri "$BaseUrl/SHA256SUMS.txt" -OutFile $SumsTmp -UseBasicParsing
        $Expected = $null
        foreach ($Line in Get-Content $SumsTmp) {
            if ($Line -match "^([0-9a-fA-F]{64})\s+\*?$Asset$") {
                $Expected = $Matches[1].ToLowerInvariant()
                break
            }
        }
        if ($Expected) {
            $Actual = (Get-FileHash -Path $BinTmp -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($Actual -ne $Expected) {
                throw "SHA-256 mismatch for $Asset (expected $Expected, got $Actual)"
            }
            Write-Host "Verified SHA-256 checksum."
        }
    } catch {
        if ($_.Exception.Message -like "SHA-256 mismatch*") {
            throw
        }
        Write-Warning "Could not verify SHA256SUMS.txt: $($_.Exception.Message)"
    }

    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    $Dest = Join-Path $InstallDir "macroduck.exe"
    Move-Item -Path $BinTmp -Destination $Dest -Force
    Write-Host "Installed macroduck to $Dest"

    $PathEntries = ($env:PATH -split ";") | ForEach-Object { $_.TrimEnd("\") }
    if ($PathEntries -notcontains $InstallDir.TrimEnd("\")) {
        Write-Host ""
        Write-Host "Note: $InstallDir is not in your PATH. Add it in PowerShell with:"
        Write-Host "  [Environment]::SetEnvironmentVariable('PATH', `"$InstallDir;`" + [Environment]::GetEnvironmentVariable('PATH', 'User'), 'User')"
    }
} finally {
    Remove-Item -Path $TmpDir -Recurse -Force -ErrorAction SilentlyContinue
}
