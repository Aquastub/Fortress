$ErrorActionPreference = 'Stop'

$repo = 'Aquastub/Fortress'
$releaseTag = 'ci-latest'
$outDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'out'
$required = @('gameserver.dll', 'injector.exe', 'polish58-v1.built')
$temp = Join-Path ([IO.Path]::GetTempPath()) ("fortress-native-" + [guid]::NewGuid().ToString('N'))

try {
    New-Item -ItemType Directory -Force -Path $temp | Out-Null
    $headers = @{ 'User-Agent' = 'FortressGame-native-updater'; 'Accept' = 'application/vnd.github+json' }
    $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/tags/$releaseTag" -Headers $headers
    $zipAsset = $release.assets | Where-Object { $_.name -eq 'FortressGame-Windows-x86.zip' } | Select-Object -First 1
    $hashAsset = $release.assets | Where-Object { $_.name -eq 'FortressGame-Windows-x86.zip.sha256' } | Select-Object -First 1
    if (-not $zipAsset -or -not $hashAsset) { throw "The CI release is missing its build ZIP or checksum." }

    $zipPath = Join-Path $temp 'FortressGame-Windows-x86.zip'
    $hashPath = Join-Path $temp 'FortressGame-Windows-x86.zip.sha256'
    Invoke-WebRequest -Uri $zipAsset.browser_download_url -OutFile $zipPath -Headers @{ 'User-Agent' = 'FortressGame-native-updater' }
    Invoke-WebRequest -Uri $hashAsset.browser_download_url -OutFile $hashPath -Headers @{ 'User-Agent' = 'FortressGame-native-updater' }

    $expectedHash = ((Get-Content -Raw $hashPath).Trim() -split '\s+')[0].ToLowerInvariant()
    $actualHash = (Get-FileHash -Algorithm SHA256 $zipPath).Hash.ToLowerInvariant()
    if ($expectedHash -notmatch '^[0-9a-f]{64}$' -or $actualHash -ne $expectedHash) {
        throw 'The downloaded CI build failed SHA-256 verification.'
    }

    $extractDir = Join-Path $temp 'package'
    Expand-Archive -LiteralPath $zipPath -DestinationPath $extractDir -Force
    foreach ($name in $required) {
        if (-not (Test-Path (Join-Path $extractDir $name) -PathType Leaf)) {
            throw "The downloaded build is incomplete: missing $name"
        }
    }

    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    foreach ($name in $required) {
        $staged = Join-Path $outDir ($name + '.new')
        Copy-Item -LiteralPath (Join-Path $extractDir $name) -Destination $staged -Force
    }
    foreach ($name in $required) {
        Move-Item -LiteralPath (Join-Path $outDir ($name + '.new')) -Destination (Join-Path $outDir $name) -Force
    }

    Write-Host "Installed verified FortressGame CI build $($release.tag_name) ($($release.target_commitish))."
    exit 0
}
catch {
    Write-Host "Could not obtain a verified FortressGame build from GitHub Actions: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host 'No local MSVC build will be attempted, and the launcher must not start an unverified old DLL.' -ForegroundColor Yellow
    exit 1
}
finally {
    if (Test-Path $temp) { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
}
