# Runs a command inside the Visual Studio x64 developer environment.
#
# NOTE: this file must stay pure ASCII. Windows PowerShell 5.1 reads BOM-less
# scripts as ANSI, and cp1252-decoded multibyte characters can inject curly
# quotes that the 5.1 parser treats as string delimiters.
#
# Any build/test invocation should go through this wrapper so cl/clang-cl, link,
# and the Windows SDK are on PATH/INCLUDE/LIB regardless of the calling shell:
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --preset local
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 cmake --build --preset local
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 ctest --preset local

param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$Command,

    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$CommandArgs
)

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) {
    Write-Error "vswhere.exe not found at '$vswhere' - is Visual Studio installed?"
    exit 1
}

$vsRoot = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) {
    Write-Error 'No Visual Studio installation with the C++ toolset was found.'
    exit 1
}

$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat not found under '$vsRoot'."
    exit 1
}

# Import the environment vcvars64 produces into this process. A temp .cmd file
# avoids nested-quote parsing quirks in Windows PowerShell 5.1.
$tempScript = Join-Path $env:TEMP ("anvil_vsenv_{0}.cmd" -f $PID)
$tempLines = @('@echo off', ('call "{0}" >nul 2>&1' -f $vcvars), 'set')
Set-Content -Path $tempScript -Value $tempLines -Encoding Ascii
try {
    & $env:ComSpec /d /c $tempScript | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') {
            [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2])
        }
    }
} finally {
    Remove-Item $tempScript -Force -ErrorAction SilentlyContinue
}

if ($null -eq $CommandArgs) { $CommandArgs = @() }
& $Command @CommandArgs
exit $LASTEXITCODE
