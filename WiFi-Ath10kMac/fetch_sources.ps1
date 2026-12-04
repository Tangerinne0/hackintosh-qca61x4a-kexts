# PowerShell helper to fetch upstream Ath10kMac + MacKernelSDK + QCA firmware on Windows WITHOUT requiring git
$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$UpstreamDir = Join-Path $ScriptDir "upstream"
New-Item -ItemType Directory -Force -Path $UpstreamDir | Out-Null

function Download-GitHubZip {
    param(
        [string]$ArchiveUrl,
        [string]$TargetDir
    )
    if (Test-Path $TargetDir) {
        Write-Host "[OK] Already present: $TargetDir"
        return
    }
    $TmpZip = Join-Path $env:TEMP ("gh_" + [Guid]::NewGuid().ToString("N") + ".zip")
    $TmpExtract = Join-Path $env:TEMP ("gh_ext_" + [Guid]::NewGuid().ToString("N"))
    Write-Host "==> Downloading $ArchiveUrl ..."
    Invoke-WebRequest -Uri $ArchiveUrl -OutFile $TmpZip -UseBasicParsing
    Expand-Archive -Path $TmpZip -DestinationPath $TmpExtract -Force
    $InnerFolder = Get-ChildItem -Path $TmpExtract -Directory | Select-Object -First 1
    Move-Item -Path $InnerFolder.FullName -Destination $TargetDir
    Remove-Item -Recurse -Force $TmpZip, $TmpExtract -ErrorAction SilentlyContinue
    Write-Host "[SAVED] Extracted to $TargetDir"
}

$Ath10kDir = Join-Path $UpstreamDir "Ath10kMac"
Download-GitHubZip -ArchiveUrl "https://github.com/jonasw8/Ath10kMac/archive/refs/heads/main.zip" -TargetDir $Ath10kDir

$SdkDir = Join-Path $Ath10kDir "MacKernelSDK"
Download-GitHubZip -ArchiveUrl "https://github.com/acidanthera/MacKernelSDK/archive/refs/heads/master.zip" -TargetDir $SdkDir

Write-Host "==> Applying QCA61x4A (168C:003E / 11AD:0847 rev 0x32) patch..."
python (Join-Path $ScriptDir "patches\apply_qca6174_liteon_084711ad.py") $Ath10kDir
Write-Host "==> Ready! Commit/push to GitHub Actions or copy to macOS to run ./bootstrap_and_build.sh"
