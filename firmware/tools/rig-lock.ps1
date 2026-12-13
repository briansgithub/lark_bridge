<#
.SYNOPSIS
    Acquire, inspect, or release the shared LarkBridge rig lock file.

.DESCRIPTION
    Coordinates access to the shared bench rig, S31/32UE boards, and Pixel 9 Pro
    via C:\Users\user1\AppData\Local\Temp\lbclk\RIG_LOCK (2-hour stale threshold).

.EXAMPLE
    .\rig-lock.ps1 check
    .\rig-lock.ps1 take -Owner antigravity -Reason "p1_rig run"
    .\rig-lock.ps1 release -Owner antigravity
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)]
    [ValidateSet('check', 'take', 'release')]
    [string]$Action,

    [string]$Owner = '',
    [string]$Reason = '',
    [int]$StaleHours = 2,
    [switch]$Force,
    [string]$Path = 'C:\Users\user1\AppData\Local\Temp\lbclk\RIG_LOCK'
)

$ErrorActionPreference = 'Stop'

function Get-LockState {
    if (-not (Test-Path -LiteralPath $Path)) {
        return [pscustomobject]@{ Exists = $false; Active = $false; AgeMinutes = 0.0; Content = '' }
    }
    $item = Get-Item -LiteralPath $Path
    $age = (Get-Date) - $item.LastWriteTime
    $content = ((Get-Content -LiteralPath $Path -Raw -ErrorAction SilentlyContinue) -as [string])
    if ($null -eq $content) { $content = '' }
    $content = $content.Trim()
    return [pscustomobject]@{
        Exists     = $true
        Active     = ($age.TotalHours -lt $StaleHours)
        AgeMinutes = [math]::Round($age.TotalMinutes, 1)
        Content    = $content
    }
}

$state = Get-LockState

switch ($Action) {
    'check' {
        if (-not $state.Exists) {
            Write-Output "FREE: $Path"
            exit 0
        }
        if ($state.Active) {
            Write-Output "HELD ($($state.AgeMinutes) min old): $($state.Content)"
            exit 1
        }
        Write-Output "STALE ($($state.AgeMinutes) min old, >= ${StaleHours}h): $($state.Content)"
        exit 0
    }
    'take' {
        if (-not $Owner) { $Owner = $env:USERNAME }
        if ($state.Exists -and $state.Active -and -not $Force) {
            Write-Error "RIG_LOCK is held ($($state.AgeMinutes) min old): $($state.Content)"
            exit 1
        }
        $dir = Split-Path -Parent $Path
        if ($dir -and -not (Test-Path -LiteralPath $dir)) {
            New-Item -ItemType Directory -Path $dir -Force | Out-Null
        }
        $ts = Get-Date -Format 'o'
        $line = if ($Reason) { "$Owner $ts $Reason" } else { "$Owner $ts" }
        Set-Content -LiteralPath $Path -Value $line -Encoding UTF8
        Write-Output "ACQUIRED: $line"
        exit 0
    }
    'release' {
        if (-not $state.Exists) {
            Write-Output "ALREADY FREE: $Path"
            exit 0
        }
        if ($Owner -and -not $Force -and $state.Content -and -not $state.Content.StartsWith("$Owner ")) {
            Write-Error "RIG_LOCK is held by another owner ('$($state.Content)'). Pass -Force to override."
            exit 1
        }
        Remove-Item -LiteralPath $Path -Force
        Write-Output "RELEASED: $Path"
        exit 0
    }
}
