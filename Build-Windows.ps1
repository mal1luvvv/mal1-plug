[CmdletBinding()]
param(
    [string]$JuceSource = (Join-Path $PSScriptRoot 'vendor\JUCE'),
    [switch]$Install
)

$ErrorActionPreference = 'Stop'
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT -or -not [Environment]::Is64BitProcess) {
    throw 'Run this script in 64-bit PowerShell on Windows.'
}

$cmake = Get-Command cmake.exe -CommandType Application -TotalCount 1
$ctestPath = Join-Path (Split-Path -Parent $cmake.Source) 'ctest.exe'
if (-not (Test-Path -LiteralPath $ctestPath -PathType Leaf)) {
    throw 'CTest is missing from the local CMake installation.'
}
$jucePath = (Resolve-Path -LiteralPath $JuceSource).Path
$juceHeader = Join-Path $jucePath 'modules\juce_audio_utils\juce_audio_utils.h'
if (-not (Test-Path -LiteralPath $juceHeader -PathType Leaf)) {
    throw "Local JUCE sources not found at $jucePath."
}

$buildPath = Join-Path $PSScriptRoot 'build'
& $cmake.Source -S $PSScriptRoot -B $buildPath -G 'Visual Studio 17 2022' -A x64 "-DJUCE_SOURCE_DIR=$jucePath"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)." }
& $cmake.Source --build $buildPath --config Release --target AutoMasterAssistant_VST3 AutoMasterAssistant_Standalone AutoMasterDspTest AutoMasterPassthroughTest AutoMasterPluginTest
if ($LASTEXITCODE -ne 0) { throw "Compiler or linker failed ($LASTEXITCODE)." }
& $ctestPath --test-dir $buildPath -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Tests failed ($LASTEXITCODE)." }

function Get-Vst3Module {
    param([string]$Artifact)
    if (Test-Path -LiteralPath $Artifact -PathType Leaf) { return $Artifact }
    return (Join-Path (Join-Path $Artifact 'Contents\x86_64-win') ([IO.Path]::GetFileName($Artifact)))
}

function Confirm-X64Module {
    param([string]$ModulePath)
    $stream = [System.IO.File]::OpenRead($ModulePath)
    $reader = [System.IO.BinaryReader]::new($stream)
    try {
        if ($stream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D) {
            throw "Invalid DOS header at $ModulePath."
        }
        $stream.Position = 0x3C
        $headerPosition = $reader.ReadUInt32()
        if ($headerPosition -gt $stream.Length - 6) { throw "Invalid PE offset at $ModulePath." }
        $stream.Position = $headerPosition
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Expected a Windows x64 PE module at $ModulePath."
        }
    } finally {
        $reader.Dispose()
    }
}

$bundleName = 'MAL1 MASTER.vst3'
$built = (Resolve-Path -LiteralPath (Join-Path $buildPath "AutoMasterAssistant_artefacts\Release\VST3\$bundleName")).Path
$standalone = (Resolve-Path -LiteralPath (Join-Path $buildPath 'AutoMasterAssistant_artefacts\Release\Standalone\MAL1 MASTER.exe')).Path
$module = Get-Vst3Module $built
Confirm-X64Module $module
Confirm-X64Module $standalone
$sha = (Get-FileHash -LiteralPath $module -Algorithm SHA256).Hash
Write-Output "VST3: $built"
Write-Output "Standalone: $standalone"
Write-Output "SHA-256: $sha"
if (-not $Install) { return }

$commonFiles = (Resolve-Path -LiteralPath ([Environment]::GetFolderPath('CommonProgramFiles'))).Path
$vstDirectory = Join-Path $commonFiles 'VST3'
$destination = Join-Path $vstDirectory $bundleName
[void](New-Item -ItemType Directory -Force -Path $vstDirectory)

# Готовим полный пакет рядом с папкой сканирования. Старую сборку сохраняем для отката.
$stagingName = 'AutoMaster-Staging-' + [Guid]::NewGuid().ToString('N')
$staging = Join-Path $commonFiles $stagingName
[void](New-Item -ItemType Directory -Path $staging)
$stagedBundle = Join-Path $staging $bundleName
Copy-Item -LiteralPath $built -Destination $stagedBundle -Recurse
$stageModule = Get-Vst3Module $stagedBundle
if ((Get-FileHash -LiteralPath $stageModule -Algorithm SHA256).Hash -ne $sha) {
    throw "Staged module hash differs. Inspect $staging."
}

$backup = $null
if (Test-Path -LiteralPath $destination) {
    $backup = Join-Path $staging ($bundleName + '.previous')
    Move-Item -LiteralPath $destination -Destination $backup
}
try {
    Move-Item -LiteralPath $stagedBundle -Destination $destination
} catch {
    if ($null -ne $backup -and -not (Test-Path -LiteralPath $destination)) {
        Move-Item -LiteralPath $backup -Destination $destination
    }
    throw
}
Confirm-X64Module (Get-Vst3Module $destination)
if ($null -ne $backup) {
    Write-Output "Previous bundle: $backup"
} else {
    Remove-Item -LiteralPath $staging
}
Write-Output "Installed: $destination"
