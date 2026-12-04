<#
.SYNOPSIS
    Builds the portable Litsx2 package from a compiled bin directory.

.DESCRIPTION
    Copies only the whitelisted runtime files (the executable, the top-level
    runtime DLLs and the Qt plugin/data directories) into a clean staging
    folder, writes the portable marker, refuses to continue if any user data
    (settings, cache, BIOS, logs, memory cards, ...) ends up in the staging
    folder, and zips the result.

    The include list is a whitelist on purpose: anything a build starts
    producing stays out of the package until it is added here deliberately.

.PARAMETER BinDir
    Directory containing litsx2.exe and its runtime files. Defaults to
    <repo>\bin, which is where the CMake install step puts them.

.PARAMETER OutDir
    Output directory for the staging folder, the zip and SHA256SUMS.
    Defaults to <repo>\dist.

.PARAMETER NoZip
    Only build the staging folder, skip the zip and the checksum.

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\package-portable.ps1

.EXAMPLE
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\package-portable.ps1 -BinDir bin -OutDir dist
#>
[CmdletBinding()]
param(
    [string]$BinDir,
    [string]$OutDir,
    [switch]$NoZip
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $PSScriptRoot
if (-not $BinDir) { $BinDir = Join-Path $RepoRoot 'bin' }
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot 'dist' }

$PackageName = 'Litsx2-portable'
$ExeName = 'litsx2.exe'
$ZipName = 'Litsx2-portable.zip'
$ChecksumName = 'SHA256SUMS'

# Everything that makes up the portable package, relative to BinDir. The Qt
# plugins are installed into QtPlugins and located through qt.conf, which is
# the layout the Windows build produces.
$IncludeFiles = @($ExeName, '*.dll', 'qt.conf')
$IncludeDirs = @(
    'D3D12',
    'QtPlugins',
    'resources',
    'translations'
)

# Never allowed at the top level of the package: user data, downloads and
# build leftovers. Shipping any of these leaks someone's setup.
$ForbiddenDirs = @(
    'inis', 'cache', 'bios', 'logs', 'snaps', 'sstates', 'memcards', 'cheats',
    'covers', 'gamesettings', 'textures', 'videos', 'patches', 'docs', 'utils', 'shaders'
)
$ForbiddenFilePatterns = @('*.ini', '*.log', '*.zip', '*.pdb', '*.lib', '*.exp', '*.ilk', '*.bsc')

function Fail([string]$Message) {
    Write-Host "error: $Message" -ForegroundColor Red
    exit 1
}

function Show-List([string]$Label, [string[]]$Items) {
    if ($Items.Count -eq 0) { return }
    Write-Host "$Label"
    foreach ($item in $Items) { Write-Host "  - $item" }
}

if (-not (Test-Path -LiteralPath $BinDir -PathType Container)) {
    Fail "bin directory not found: $BinDir (build and install first)"
}
$BinDir = (Resolve-Path -LiteralPath $BinDir).ProviderPath
if (-not (Test-Path -LiteralPath (Join-Path $BinDir $ExeName) -PathType Leaf)) {
    Fail "$ExeName not found in $BinDir (build and install first)"
}

# OutDir may be relative (the release workflow passes "-OutDir dist"). Resolve it
# before anything is written, so the zip entry names are cut from full paths.
if (-not [System.IO.Path]::IsPathRooted($OutDir)) {
    $OutDir = [System.IO.Path]::GetFullPath((Join-Path (Get-Location).ProviderPath $OutDir))
}

$Staging = Join-Path $OutDir $PackageName
if (Test-Path -LiteralPath $Staging) {
    Remove-Item -LiteralPath $Staging -Recurse -Force
}
New-Item -ItemType Directory -Path $Staging -Force | Out-Null

$CopiedNames = New-Object System.Collections.Generic.List[string]

foreach ($pattern in $IncludeFiles) {
    $found = @(Get-ChildItem -LiteralPath $BinDir -File -Filter $pattern)
    if ($pattern -eq $ExeName -and $found.Count -ne 1) {
        Fail "expected exactly one $ExeName in $BinDir, found $($found.Count)"
    }
    foreach ($file in $found) {
        Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $Staging $file.Name)
        $CopiedNames.Add($file.Name)
    }
}

$MissingDirs = @()
foreach ($dir in $IncludeDirs) {
    $source = Join-Path $BinDir $dir
    if (-not (Test-Path -LiteralPath $source -PathType Container)) {
        $MissingDirs += $dir
        continue
    }
    Copy-Item -LiteralPath $source -Destination $Staging -Recurse
    $CopiedNames.Add($dir)
}
if ($MissingDirs.Count -gt 0) {
    Fail ("missing runtime directories in ${BinDir}: " + ($MissingDirs -join ', '))
}

# Same marker file the emulator looks for at startup: with it present, the
# configuration, memory cards and save states stay next to the executable.
# It must stay empty: the emulator appends the file's content to the program
# directory to build its data root, so any text in it becomes a subdirectory.
$MarkerPath = Join-Path $Staging 'portable.txt'
$MarkerSource = Join-Path $BinDir 'portable.txt'
if (Test-Path -LiteralPath $MarkerSource -PathType Leaf) {
    Copy-Item -LiteralPath $MarkerSource -Destination $MarkerPath
}
else {
    New-Item -ItemType File -Path $MarkerPath -Force | Out-Null
}
$CopiedNames.Add('portable.txt')

# The Catalan translation is the reason this fork exists; a package without it
# is a broken package even if every file copied fine.
if (-not (Test-Path -LiteralPath (Join-Path $Staging 'translations\litsx2-qt_ca-ES.qm'))) {
    Fail 'translations\litsx2-qt_ca-ES.qm is missing from the package'
}

$Entries = @(Get-ChildItem -LiteralPath $Staging)
$Forbidden = @()
foreach ($entry in $Entries) {
    if ($ForbiddenDirs -contains $entry.Name.ToLowerInvariant()) {
        $Forbidden += $entry.Name
        continue
    }
    foreach ($pattern in $ForbiddenFilePatterns) {
        if ($entry.Name -like $pattern) { $Forbidden += $entry.Name; break }
    }
}
if ($Forbidden.Count -gt 0) {
    Fail ('refusing to package user data or build leftovers: ' + ($Forbidden -join ', '))
}

$Excluded = @()
foreach ($item in @(Get-ChildItem -LiteralPath $BinDir)) {
    if (-not $CopiedNames.Contains($item.Name)) { $Excluded += $item.Name }
}

$FileCount = @(Get-ChildItem -LiteralPath $Staging -Recurse -File).Count
$StagingSize = [math]::Round(((Get-ChildItem -LiteralPath $Staging -Recurse -File | Measure-Object -Property Length -Sum).Sum / 1MB), 2)

if ($NoZip) {
    Write-Host "Staging folder: $Staging ($FileCount files, $StagingSize MB)"
    Show-List 'Left out of the package (not in the include list):' $Excluded
    exit 0
}

# The zip has a single root folder so users unzip and get one clean directory.
# Entries are added by hand instead of with Compress-Archive (or
# ZipFile.CreateFromDirectory): those write the entry names with backslashes on
# Windows PowerShell, which produces an archive that unzip on Linux/macOS
# cannot extract. Zip entry names must use forward slashes.
$ZipPath = Join-Path $OutDir $ZipName
if (Test-Path -LiteralPath $ZipPath) { Remove-Item -LiteralPath $ZipPath -Force }
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$StagingRoot = (Resolve-Path -LiteralPath $Staging).ProviderPath
$StagingPrefix = $StagingRoot.TrimEnd('\') + '\'
$Archive = [System.IO.Compression.ZipFile]::Open($ZipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    $files = @(Get-ChildItem -LiteralPath $Staging -Recurse -File | Sort-Object -Property FullName)
    foreach ($file in $files) {
        if (-not $file.FullName.StartsWith($StagingPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
            Fail "unexpected file outside the staging folder: $($file.FullName)"
        }
        $relative = $file.FullName.Substring($StagingPrefix.Length).Replace('\', '/')
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $Archive, $file.FullName, "$PackageName/$relative", [System.IO.Compression.CompressionLevel]::Optimal)
    }
}
finally {
    $Archive.Dispose()
}

$Hash = (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
# Unix line ending so `sha256sum -c SHA256SUMS` accepts the file as-is.
[System.IO.File]::WriteAllText((Join-Path $OutDir $ChecksumName), "$Hash  $ZipName`n", (New-Object System.Text.UTF8Encoding($false)))

$ZipSize = [math]::Round((Get-Item -LiteralPath $ZipPath).Length / 1MB, 2)

Write-Host ""
Write-Host "Package : $ZipPath"
Write-Host "Contents: $FileCount files, $StagingSize MB (zip $ZipSize MB)"
Write-Host "SHA256  : $Hash"
Show-List 'Left out of the package (not in the include list):' $Excluded
