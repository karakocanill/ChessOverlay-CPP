<#
.SYNOPSIS
    Downloads the official Stockfish Windows AVX2 binary into bin\stockfish.exe.
.DESCRIPTION
    Fetches the latest Windows x86-64 AVX2 release archive from the official
    Stockfish GitHub repository, extracts stockfish.exe into .\bin\stockfish.exe,
    and cleans up temporary download files.
    Stockfish is GPLv3 and is kept separate from this MIT-licensed source repo.
#>

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$binDir   = Join-Path $repoRoot "bin"
$destExe  = Join-Path $binDir "stockfish.exe"
$tmpDir   = Join-Path ([System.IO.Path]::GetTempPath()) "stockfish_dl_$([System.Guid]::NewGuid().ToString('N').Substring(0,8))"

New-Item -ItemType Directory -Force -Path $binDir | Out-Null
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

try {
    Write-Host "[1/4] Querying latest official Stockfish release..." -ForegroundColor Cyan
    $headers = @{ "User-Agent" = "ChessOverlay-CPP-Setup" }
    $release = Invoke-RestMethod -Uri "https://api.github.com/repos/official-stockfish/Stockfish/releases/latest" -Headers $headers

    $asset = $release.assets | Where-Object { $_.name -match "stockfish-windows-x86-64-avx2\.zip$" } | Select-Object -First 1
    if (-not $asset) {
        $asset = $release.assets | Where-Object { $_.name -match "stockfish-windows-x86-64.*\.zip$" } | Select-Object -First 1
    }
    if (-not $asset) {
        throw "Could not find a suitable Windows x86-64 Stockfish release archive in $($release.tag_name)."
    }

    $zipPath = Join-Path $tmpDir $asset.name
    Write-Host "[2/4] Downloading $($asset.name) ($($release.tag_name))..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zipPath -Headers $headers

    Write-Host "[3/4] Extracting archive..." -ForegroundColor Cyan
    Expand-Archive -Path $zipPath -DestinationPath $tmpDir -Force

    $foundExe = Get-ChildItem -Path $tmpDir -Recurse -Filter "stockfish*.exe" | Sort-Object Length -Descending | Select-Object -First 1
    if (-not $foundExe) {
        throw "Extracted archive did not contain a stockfish*.exe executable."
    }

    Copy-Item -Path $foundExe.FullName -Destination $destExe -Force
    Write-Host "[4/4] Installed Stockfish ($($release.tag_name)) to:" -ForegroundColor Green
    Write-Host "      $destExe" -ForegroundColor Green
}
finally {
    if (Test-Path $tmpDir) {
        Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue
    }
}
