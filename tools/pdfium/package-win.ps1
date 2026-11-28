param(
    [string]$PackageRoot
)

$ErrorActionPreference = 'Stop'
$stage = 'resolve_source'
$utf8 = New-Object Text.UTF8Encoding $false
$base = Join-Path $env:LOCALAPPDATA 'pa-pdfium'
$source = Join-Path $base 'src\pdfium'
if ([string]::IsNullOrWhiteSpace($PackageRoot)) {
    $package = Join-Path $base 'pkg\windows-x64'
} else {
    $package = [IO.Path]::GetFullPath($PackageRoot)
}
$repository = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$licenseList = Join-Path $PSScriptRoot 'license-files.list'
$noticeSource = Join-Path $repository 'THIRD_PARTY_NOTICES.md'

try {
    $stage = 'read_pdfium_pin'
    $pdfiumModule = [IO.File]::ReadAllText((Join-Path $repository 'cmake\Pdfium.cmake'), [Text.Encoding]::UTF8)
    $revisionMatch = [regex]::Match($pdfiumModule, '(?m)^set\(PA_PDFIUM_REVISION ([0-9a-f]{40})\)')
    $windowsBlock = [regex]::Match($pdfiumModule, '(?s)if\(WIN32\)(.*?)else\(\)')
    $shaMatch = [regex]::Match($windowsBlock.Groups[1].Value, 'set\(PA_PDFIUM_SHA256 ([0-9a-f]{64})\)')
    if (-not $revisionMatch.Success -or -not $shaMatch.Success) {
        throw 'pdfium_pin_missing'
    }
    $expectedRevision = $revisionMatch.Groups[1].Value
    $expectedLibrarySha = $shaMatch.Groups[1].Value

    $stage = 'prepare_destination'
    if (Test-Path -LiteralPath $package) {
        throw 'package_destination_exists'
    }

    $stage = 'validate_source'
    if (-not (Test-Path -LiteralPath $source -PathType Container)) {
        throw 'source_missing'
    }
    $revision = (& git -C $source rev-parse HEAD 2>$null | Select-Object -First 1)
    if ($LASTEXITCODE -ne 0 -or $revision.Trim() -ne $expectedRevision) {
        throw 'source_revision_mismatch'
    }
    $gitStatus = @(& git -C $source status --porcelain 2>$null)
    if ($LASTEXITCODE -ne 0 -or $gitStatus.Count -ne 0) {
        throw 'source_dirty'
    }

    $library = Join-Path $source 'out\win-release\obj\pdfium.lib'
    if (-not (Test-Path -LiteralPath $library -PathType Leaf)) {
        throw 'library_missing'
    }
    if ((Get-FileHash -LiteralPath $library -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expectedLibrarySha) {
        throw 'library_sha_mismatch'
    }
    if (-not (Test-Path -LiteralPath (Join-Path $source 'out\win-release\args.gn') -PathType Leaf)) {
        throw 'build_args_missing'
    }
    if (-not (Test-Path -LiteralPath (Join-Path $source 'LICENSE') -PathType Leaf) -or
        -not (Test-Path -LiteralPath $licenseList -PathType Leaf) -or
        -not (Test-Path -LiteralPath $noticeSource -PathType Leaf)) {
        throw 'license_manifest_missing'
    }

    $stage = 'validate_license_list'
    $entries = @()
    $targets = @{}
    foreach ($line in [IO.File]::ReadAllLines($licenseList, [Text.Encoding]::UTF8)) {
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        $parts = $line.Split('|')
        if ($parts.Length -ne 3) { throw 'license_manifest_invalid' }
        $sourceRelative = $parts[0]
        $targetRelative = $parts[1]
        $role = $parts[2]
        if ([IO.Path]::IsPathRooted($sourceRelative) -or
            [IO.Path]::IsPathRooted($targetRelative) -or
            $sourceRelative -match '(^|[\\/])\.\.([\\/]|$)' -or
            $targetRelative -match '(^|[\\/])\.\.([\\/]|$)' -or
            $role -notin @('license', 'metadata')) {
            throw 'license_manifest_invalid'
        }
        $sourcePath = Join-Path $source ($sourceRelative -replace '/', '\')
        if (-not (Test-Path -LiteralPath $sourcePath -PathType Leaf)) {
            throw 'license_source_missing'
        }
        $targetPath = $targetRelative -replace '/', '\'
        if ($targets.ContainsKey($targetPath)) {
            throw 'license_manifest_duplicate'
        }
        $targets[$targetPath] = $true
        $entries += [pscustomobject]@{ Source = $sourcePath; Target = $targetPath; Role = $role }
    }
    if ($entries.Count -eq 0) { throw 'license_manifest_empty' }

    $stage = 'prepare_destination'
    $parent = Split-Path -Parent $package
    if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
        New-Item -ItemType Directory -Path $parent | Out-Null
    }
    New-Item -ItemType Directory -Path $package | Out-Null
    $include = Join-Path $package 'include'
    $cppInclude = Join-Path $include 'cpp'
    $libraryDirectory = Join-Path $package 'lib'
    $licenses = Join-Path $package 'LICENSES'
    New-Item -ItemType Directory -Path $include, $cppInclude, $libraryDirectory, $licenses | Out-Null

    $stage = 'copy_runtime'
    Copy-Item -Path (Join-Path $source 'public\*.h') -Destination $include
    Copy-Item -Path (Join-Path $source 'public\cpp\*.h') -Destination $cppInclude
    Copy-Item -LiteralPath $library -Destination $libraryDirectory
    Copy-Item -LiteralPath (Join-Path $source 'out\win-release\args.gn') -Destination $package

    $stage = 'copy_licenses'
    foreach ($entry in $entries) {
        $destination = Join-Path $licenses $entry.Target
        $destinationDirectory = Split-Path -Parent $destination
        if (-not (Test-Path -LiteralPath $destinationDirectory -PathType Container)) {
            New-Item -ItemType Directory -Path $destinationDirectory | Out-Null
        }
        Copy-Item -LiteralPath $entry.Source -Destination $destination
    }
    Copy-Item -LiteralPath $noticeSource -Destination (Join-Path $licenses 'THIRD_PARTY_NOTICES.md')

    $stage = 'write_revision'
    $revisionLine = (& git -C $source log -1 --format='%H %cI' 2>$null | Select-Object -First 1)
    if ($LASTEXITCODE -ne 0) { throw 'source_revision_read_failed' }
    [IO.File]::WriteAllText((Join-Path $package 'REVISION'), $revisionLine + [Environment]::NewLine, $utf8)

    $stage = 'write_manifest'
    $hashes = foreach ($file in Get-ChildItem -LiteralPath $package -File -Recurse) {
        $relative = $file.FullName.Substring($package.Length).TrimStart('\', '/') -replace '\\', '/'
        '{0}  {1}' -f (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), $relative
    }
    $manifest = Join-Path $package 'SHA256SUMS'
    [IO.File]::WriteAllLines($manifest, [string[]]$hashes, $utf8)
    $manifestCount = @(Get-Content -LiteralPath $manifest).Count
    if ($manifestCount -ne $hashes.Count) { throw 'manifest_incomplete' }

    $totalBytes = (Get-ChildItem -LiteralPath $package -File -Recurse | Measure-Object Length -Sum).Sum
    $stage = 'complete'
    Write-Output ('package_ready revision=' + $expectedRevision + ' files=' + $hashes.Count + ' license_entries=' + $entries.Count + ' bytes=' + $totalBytes)
} catch {
    [Console]::Error.WriteLine('package_failed stage=' + $stage)
    exit 1
}
