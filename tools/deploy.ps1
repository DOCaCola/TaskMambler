#requires -Version 7.3
<#
.SYNOPSIS
Installs the Release build you have already tested on this machine.
.DESCRIPTION
Running this script approves the selected executable. No rebuild or tests run.
Use -WhatIf to inspect the source, SHA-256 and destination without installing.
.PARAMETER BuildDir
Configured CMake build directory. Defaults to the msvc-x64 preset.
#>
[CmdletBinding(SupportsShouldProcess)]
param(
    [string] $BuildDir = "$PSScriptRoot\..\build\msvc-x64"
)

$ErrorActionPreference = 'Stop'
$source = Get-Item -LiteralPath (Join-Path $BuildDir 'bin\Release\TaskMambler.exe')
$destination = Join-Path $env:ProgramW6432 'Task Mambler'
$installed = Join-Path $destination 'TaskMambler.exe'
$cache = Join-Path $BuildDir 'CMakeCache.txt'
$entry = Select-String -LiteralPath $cache -Pattern '^INNO_SETUP_7_COMPILER:[^=]+=(.+)$'
if (!$entry -or !(Test-Path -LiteralPath $entry.Matches[0].Groups[1].Value -PathType Leaf)) {
    throw "Configure $BuildDir with Inno Setup 7.1.1 or later before deploying."
}
$compiler = $entry.Matches[0].Groups[1].Value

# Keep the tested bytes stable between identification and packaging. Building
# the CMake setup target here could relink the application after testing.
$file = [IO.File]::OpenRead($source.FullName)
try {
    $info = $source.VersionInfo
    if ($info.ProductName -ne 'Task Mambler' -or $info.OriginalFilename -ne 'TaskMambler.exe') {
        throw "Unexpected application in $($source.FullName)"
    }
    $hash = (Get-FileHash -InputStream $file -Algorithm SHA256).Hash
    Write-Output "Task Mambler $($info.ProductVersion)  $($source.FullName)"
    Write-Output "SHA-256  $hash"
    if (!$PSCmdlet.ShouldProcess($installed, 'Install tested Release build')) { return }

    $stage = [IO.Directory]::CreateTempSubdirectory('TaskMambler-')
    $setup = Join-Path $stage.FullName 'TaskMambler-Setup.exe'
    try {
        & $compiler --quiet "--output-dir=$stage" --output-filename=TaskMambler-Setup `
            "--define=AppVersion=$($info.ProductVersion)" "--define=AppBinary=$($source.FullName)" `
            "$PSScriptRoot\..\installer\TaskMambler.iss"
        if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed ($LASTEXITCODE)." }

        $options = '/SP-', '/VERYSILENT', '/SUPPRESSMSGBOXES',
                   '/NORESTART', '/RESTARTEXITCODE=3010', "/DIR=`"$destination`""
        $run = Start-Process -FilePath $setup -ArgumentList $options -Verb RunAs `
            -WindowStyle Hidden -Wait -PassThru
        if ($run.ExitCode -eq 3010) { throw 'Setup requires a restart to finish installation.' }
        if ($run.ExitCode -ne 0) { throw "Setup failed ($($run.ExitCode))." }
    } finally {
        [IO.File]::Delete($setup)
        $stage.Delete()
    }
} finally {
    $file.Dispose()
}

if ((Get-FileHash -LiteralPath $installed -Algorithm SHA256).Hash -ne $hash) {
    throw "The installed executable does not match the tested build."
}
Write-Output "Verified $installed"
