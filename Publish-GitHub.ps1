[CmdletBinding()]
param([string]$RepositoryUrl)

$ErrorActionPreference = 'Stop'

function Get-GitHubRepositoryPage {
    param([string]$Address)

    $uri = $null
    if (-not [Uri]::TryCreate($Address.Trim(), [UriKind]::Absolute, [ref]$uri) -or
        $uri.Scheme -ne 'https' -or $uri.Host -ne 'github.com' -or
        -not $uri.IsDefaultPort -or $uri.UserInfo) {
        return
    }

    # Берём владельца и репозиторий. Хвост URL страницы ветки или файла не относится к Git remote.
    $segments = $uri.AbsolutePath.Trim('/').Split('/')
    if ($segments.Length -lt 2) { return }
    $owner = $segments[0]
    $repository = $segments[1] -replace '\.git$', ''
    if ($owner -notmatch '^[A-Za-z0-9][A-Za-z0-9-]*$' -or
        $repository -notmatch '^[A-Za-z0-9_.-]+$' -or $repository -in '.', '..') {
        return
    }
    return "https://github.com/$owner/$repository"
}

if ([string]::IsNullOrWhiteSpace($RepositoryUrl)) {
    do {
        $address = Read-Host 'Paste a GitHub repository or branch page URL'
        if ([string]::IsNullOrWhiteSpace($address)) { throw 'No GitHub URL entered.' }
        $repositoryPage = Get-GitHubRepositoryPage $address
        if (-not $repositoryPage) { Write-Host 'Use an HTTPS link to a repository at github.com.' }
    } until ($repositoryPage)
} else {
    $repositoryPage = Get-GitHubRepositoryPage $RepositoryUrl
    if (-not $repositoryPage) { throw 'Use an HTTPS link to a repository at github.com.' }
}
$gitPath = (Get-Command git.exe -CommandType Application -TotalCount 1).Source
$projectRoot = (Resolve-Path -LiteralPath $PSScriptRoot).Path
$workflowPath = '.github/workflows/build.yml'
$legacyWorkflow = '.github/workflows/build-windows.yml'
$builderPath = 'Build-Windows.ps1'

$workflow = Get-Content -LiteralPath (Join-Path $projectRoot $workflowPath) -Raw
$builder = Get-Content -LiteralPath (Join-Path $projectRoot $builderPath) -Raw
if (-not $workflow.TrimStart().StartsWith('name: Build MAL1 MASTER Windows x64') -or
    -not $builder.TrimStart().StartsWith('[CmdletBinding()]')) {
    throw 'Extract a fresh copy of the complete MAL1 MASTER archive before running this script.'
}

$projectFiles = @(
    $workflowPath, '.gitignore', $builderPath, 'CMakeLists.txt',
    'FL-STUDIO-CHECKLIST.txt', 'GITHUB-ACTIONS.txt', 'Package-Windows.ps1',
    'Publish-GitHub.ps1', 'START-GITHUB-BUILD.cmd'
    foreach ($directory in @('Source', 'Tests')) {
        Get-ChildItem -LiteralPath (Join-Path $projectRoot $directory) -File -Recurse |
            Where-Object Extension -In '.cpp', '.h', '.py' |
            ForEach-Object { $_.FullName.Substring($projectRoot.Length + 1).Replace('\', '/') }
    }
)

$tempRoot = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).Path.TrimEnd(
    [IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar)
$cloneName = 'automaster-publish-' + [Guid]::NewGuid().ToString('N')
$clone = Join-Path $tempRoot $cloneName

function Invoke-RepositoryGit {
    param([string[]]$Arguments)
    $result = & $gitPath -C $clone @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Git command failed: $($Arguments[0]) (exit code $LASTEXITCODE)."
    }
    return $result
}

try {
    Write-Host "Repository: $repositoryPage"
    & $gitPath clone --depth 1 --no-checkout -- $repositoryPage $clone
    if ($LASTEXITCODE -ne 0) { throw 'Git clone failed. Check the URL and GitHub sign-in.' }

    $branch = (Invoke-RepositoryGit -Arguments @('symbolic-ref', '--short', 'HEAD')).Trim()
    $parentCommit = & $gitPath -C $clone rev-parse --verify --quiet HEAD
    $headExitCode = $LASTEXITCODE
    if ($headExitCode -eq 0) {
        # Разрешаем исходную запись с точкой только при загрузке дерева в индекс.
        [void](Invoke-RepositoryGit -Arguments @('-c', 'core.protectNTFS=false', 'read-tree', $parentCommit))
    } elseif ($headExitCode -ne 1) {
        throw 'Could not read the default branch.'
    }

    # Work in the Git index. Windows never has to check out the mistyped name.
    [void](Invoke-RepositoryGit -Arguments @('-c', 'core.protectNTFS=false', 'update-index', '--force-remove', '--', "$workflowPath.", "$legacyWorkflow."))
    if (@(Invoke-RepositoryGit -Arguments @('ls-files', '--', $legacyWorkflow)).Count -gt 0) {
        $previousWorkflow = (Invoke-RepositoryGit -Arguments @('show', ":$legacyWorkflow")) -join "`n"
        if ($previousWorkflow.StartsWith('name: Build Windows x64') -and $previousWorkflow.Contains('.\Build-Windows.ps1')) {
            [void](Invoke-RepositoryGit -Arguments @('update-index', '--force-remove', '--', $legacyWorkflow))
        }
    }
    foreach ($relative in $projectFiles) {
        $source = (Resolve-Path -LiteralPath (Join-Path $projectRoot $relative)).Path
        $object = (Invoke-RepositoryGit -Arguments @('hash-object', '-w', '--no-filters', '--', $source)).Trim()
        [void](Invoke-RepositoryGit -Arguments @('update-index', '--add', '--cacheinfo', "100644,$object,$relative"))
    }

    $ident = @()
    $authorName = & $gitPath -C $clone config --get user.name
    $authorEmail = & $gitPath -C $clone config --get user.email
    if ([string]::IsNullOrWhiteSpace($authorName) -or [string]::IsNullOrWhiteSpace($authorEmail)) {
        $ident = @('-c', 'user.name=MAL1 MASTER build setup', '-c', 'user.email=automaster-build@users.noreply.github.com')
    }
    $tree = (Invoke-RepositoryGit -Arguments @('write-tree')).Trim()
    $expectedWorkflow = (Invoke-RepositoryGit -Arguments @('rev-parse', "${tree}:$workflowPath")).Trim()
    $unwantedWorkflow = @(Invoke-RepositoryGit -Arguments @('ls-tree', '-r', '--name-only', $tree, '--', "$workflowPath."))
    if (-not $expectedWorkflow -or $unwantedWorkflow.Count -ne 0) {
        throw 'The verified workflow path is missing or the mistyped workflow remains.'
    }

    $commitArguments = $ident + @('commit-tree', $tree, '-m', 'Update MAL1 MASTER and Windows build')
    if ($headExitCode -eq 0) { $commitArguments += @('-p', $parentCommit) }
    $commit = (Invoke-RepositoryGit -Arguments $commitArguments).Trim()
    [void](Invoke-RepositoryGit -Arguments @('push', 'origin', "${commit}:refs/heads/$branch"))
    Write-Host "Pushed $commit to $branch."
    Write-Host "Build status: $repositoryPage/actions"
} finally {
    if (Test-Path -LiteralPath $clone -PathType Container) {
        $resolvedClone = (Resolve-Path -LiteralPath $clone).Path
        if ([IO.Path]::GetDirectoryName($resolvedClone) -eq $tempRoot -and
            [IO.Path]::GetFileName($resolvedClone) -eq $cloneName) {
            Remove-Item -LiteralPath $resolvedClone -Recurse -Force
        }
    }
}
