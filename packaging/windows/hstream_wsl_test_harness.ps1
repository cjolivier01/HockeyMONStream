# Runs one function of hstream-wsl.ps1 under PowerShell 7 on Linux for
# hstream_wsl_test, against a stand-in wsl, and prints how it ended:
#
#   RESULT: completed | RESULT: returned: TEXT | RESULT: threw: MESSAGE
#
# The calls it made are in SCENARIO/trace, in order.
#
# What is the script's own: every function, taken from its text (the parser's
# top-level function definitions, written to a file and dot-sourced, so that
# $PSScriptRoot is the directory standing for the installation directory), and
# its top-level constants, evaluated from its text.  What is replaced, because
# it needs Windows: the registry lookup of the distribution, the downloads (the
# release's HStream package is copied from -ReleasePackage), the preparation of
# Ubuntu (recorded, not run), the Videos folder, and wsl.exe (-Wsl).
#
# The installer runs under Windows PowerShell 5.1, and this is PowerShell 7.
# One difference matters to the script and is put back: 5.1 does not bind an
# empty path to Test-Path, where PowerShell 7 answers false.  How 5.1 passes
# arguments to wsl.exe and what it does with a native program's stderr are not
# shown here.
param(
    [Parameter(Mandatory = $true)][string]$Script,
    [Parameter(Mandatory = $true)][string]$Helper,
    [Parameter(Mandatory = $true)][string]$Scenario,
    [Parameter(Mandatory = $true)][string]$Wsl,
    [Parameter(Mandatory = $true)][string]$ReleasePackage,
    [string]$Selected = "",
    [string]$Release = "",
    [string]$Tag = "v1.2.3",
    [string]$Call = "Install-HStream"
)
$ErrorActionPreference = "Stop"

$parseTokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile($Script, [ref]$parseTokens, [ref]$parseErrors)
if ($parseErrors.Count -ne 0) {
    "RESULT: threw: the script does not parse: line $($parseErrors[0].Extent.StartLineNumber): $($parseErrors[0].Message)"
    exit 0
}

$installation = Join-Path $Scenario "installation-directory"
New-Item -ItemType Directory -Force -Path $installation | Out-Null
Copy-Item -LiteralPath $Helper -Destination (Join-Path $installation "install-hstream-deb") -Force
$functionAsts = @($ast.FindAll(
        { param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $false))
$functionFile = Join-Path $installation "hstream-wsl.functions.ps1"
Set-Content -LiteralPath $functionFile -Value (($functionAsts | ForEach-Object { $_.Extent.Text }) -join "`n`n")

# The script's parameters, as the installer's command line gives them.
$Action = "Install"
$VersionTag = $Tag
$Repository = "owner/repository"
$DistroName = "HStream"
$DeepStreamDeb = $Selected
$DeepStreamRelease = $Release

$env:LOCALAPPDATA = Join-Path $Scenario "localappdata"
$env:PROCESSOR_ARCHITECTURE = "AMD64"
$env:HSTREAM_WSL_TEST_SCENARIO = $Scenario
New-Item -ItemType Directory -Force -Path $env:LOCALAPPDATA | Out-Null

# The script's top-level constants, from its own text.  The ones that need
# Windows fail here; the one the functions under test use is set below.
foreach ($statement in $ast.EndBlock.Statements) {
    if ($statement -is [System.Management.Automation.Language.AssignmentStatementAst]) {
        try { . ([ScriptBlock]::Create($statement.Extent.Text)) } catch { }
    }
}
$ErrorActionPreference = "Stop"
$WslExecutable = $Wsl

. $functionFile

function Add-Trace([string]$Text) {
    Add-Content -LiteralPath (Join-Path $Scenario "trace") -Value $Text
}
function Write-Stage([string]$Message) {
    Add-Trace "stage: $Message"
}
function Get-WslDistroRegistration([string]$Name) {
    return [PSCustomObject]@{
        RegistrationId = "11111111-2222-3333-4444-555555555555"
        BasePath = (Join-Path $env:LOCALAPPDATA "HStream/WSL-registered")
    }
}
function Download-VerifiedFile {
    param(
        [string]$Uri, [string]$Destination, [string]$ChecksumUri = "", [string]$ChecksumName = "",
        [string]$ExpectedHash = "", [string]$GitHubRepository = "", [string]$GitHubReleaseTag = ""
    )
    Add-Trace "download: $Uri"
    Copy-Item -LiteralPath $ReleasePackage -Destination $Destination -Force
}
function Initialize-HStreamDistro {
    Add-Trace "Initialize-HStreamDistro"
}
function Set-HStreamVideoImportDirectory {
    Add-Trace "Set-HStreamVideoImportDirectory"
}
function Test-Path {
    param(
        [Parameter(Position = 0)][string]$Path,
        [string]$LiteralPath,
        [string]$PathType = "Any"
    )
    if ($PSBoundParameters.ContainsKey("LiteralPath")) {
        if ($LiteralPath -eq "") {
            throw "Cannot bind argument to parameter 'LiteralPath' because it is an empty string."
        }
        return Microsoft.PowerShell.Management\Test-Path -LiteralPath $LiteralPath -PathType $PathType
    }
    if ($Path -eq "") {
        throw "Cannot bind argument to parameter 'Path' because it is an empty string."
    }
    return Microsoft.PowerShell.Management\Test-Path -Path $Path -PathType $PathType
}

try {
    switch ($Call) {
        "Install-HStream" {
            Install-HStream
            "RESULT: completed"
        }
        "Get-WslDeepStreamPackage" {
            $answer = Get-WslDeepStreamPackage -Name $DistroName -Helper (Join-Path $installation "install-hstream-deb")
            "RESULT: returned: $answer"
        }
        default { throw "unknown -Call $Call" }
    }
} catch {
    "RESULT: threw: $($_.Exception.Message)"
}
