[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$ArchivePath,
    [string]$ReleasePath = (Join-Path $PSScriptRoot 'build\AutoMasterAssistant_artefacts\Release')
)

$ErrorActionPreference = 'Stop'
$bundleName = 'AutoMaster Assistant.vst3'
$programName = 'AutoMaster Assistant.exe'
$bundle = (Resolve-Path -LiteralPath (Join-Path $ReleasePath "VST3\$bundleName")).Path
$program = (Resolve-Path -LiteralPath (Join-Path $ReleasePath "Standalone\$programName")).Path
$archiveFile = [IO.Path]::GetFullPath($ArchivePath)
$temporaryFile = $archiveFile + '.' + [Guid]::NewGuid().ToString('N') + '.tmp'

$packageFiles = [ordered]@{}
if (Test-Path -LiteralPath $bundle -PathType Container) {
    foreach ($file in Get-ChildItem -LiteralPath $bundle -File -Recurse -Force) {
        $relative = [IO.Path]::GetRelativePath($bundle, $file.FullName).Replace('\', '/')
        $packageFiles["$bundleName/$relative"] = $file.FullName
    }
    $moduleEntry = "$bundleName/Contents/x86_64-win/$bundleName"
} else {
    $packageFiles[$bundleName] = $bundle
    $moduleEntry = $bundleName
}
if (-not $packageFiles.Contains($moduleEntry)) { throw "VST3 module missing: $moduleEntry" }

$packageFiles[$programName] = $program
$packageFiles['FL-STUDIO-CHECKLIST.txt'] = Join-Path $PSScriptRoot 'FL-STUDIO-CHECKLIST.txt'
$packageFiles['Tests/compare_wav.py'] = Join-Path $PSScriptRoot 'Tests\compare_wav.py'

try {
    $zip = [IO.Compression.ZipFile]::Open($temporaryFile, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entry in $packageFiles.GetEnumerator()) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $entry.Value, $entry.Key, [IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {
        $zip.Dispose()
    }
    Move-Item -LiteralPath $temporaryFile -Destination $archiveFile -Force
} finally {
    if (Test-Path -LiteralPath $temporaryFile) { Remove-Item -LiteralPath $temporaryFile }
}

$sha = (Get-FileHash -LiteralPath $archiveFile -Algorithm SHA256).Hash
Write-Output "Windows package: $archiveFile"
Write-Output "SHA-256: $sha"
