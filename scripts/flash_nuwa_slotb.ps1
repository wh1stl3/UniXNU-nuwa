<#
.SYNOPSIS
Safely flash a vendor_boot_b image onto Xiaomi 13 Pro (nuwa) slot b,
reset ABL retry counter via set_active b, verify bootable state, and optionally
wait for nuwa's USB CDC-ACM serial port (strictly excluding ENUMA).
#>
param(
    [string]$Image,
    [string]$BootImage,
    [switch]$NoReboot,
    [switch]$WaitPort,
    [int]$TimeoutSeconds = 90
)

$ErrorActionPreference = 'Stop'

function Invoke-Fastboot([string[]]$FbArgs) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = (& fastboot @FbArgs 2>&1 | Out-String)
        return [pscustomobject]@{ Code = $LASTEXITCODE; Output = $out }
    } finally {
        $ErrorActionPreference = $prev
    }
}

if (-not $Image -and -not $BootImage) {
    throw 'Specify -Image (vendor_boot_b) and/or -BootImage (boot_b)'
}
if ($Image) {
    if (-not (Test-Path -LiteralPath $Image -PathType Leaf)) {
        throw "Image not found: $Image"
    }
    $size = (Get-Item -LiteralPath $Image).Length
    $maxBytes = 96 * 1024 * 1024
    if ($size -le 0 -or $size -gt $maxBytes) {
        throw "Invalid vendor_boot image size: $size bytes (max $maxBytes bytes)"
    }
}
if ($BootImage) {
    if (-not (Test-Path -LiteralPath $BootImage -PathType Leaf)) {
        throw "BootImage not found: $BootImage"
    }
    $bootSize = (Get-Item -LiteralPath $BootImage).Length
    $maxBootBytes = 64 * 1024 * 1024
    if ($bootSize -le 0 -or $bootSize -gt $maxBootBytes) {
        throw "Invalid boot image size: $bootSize bytes (max $maxBootBytes bytes)"
    }
}

$devs = @(fastboot devices | Select-String 'fastboot' | ForEach-Object { ($_ -split '\s+')[0] })
$nuwa = $null
foreach ($s in $devs) {
    $prod = (Invoke-Fastboot @('-s', $s, 'getvar', 'product')).Output
    if ($prod -match 'product:\s*nuwa') {
        $nuwa = $s
        break
    }
}
if (-not $nuwa) {
    throw 'nuwa fastboot device not found'
}

$slotOut = (Invoke-Fastboot @('-s', $nuwa, 'getvar', 'current-slot')).Output
if ($slotOut -notmatch 'current-slot:\s*b') {
    throw "Refusing to flash: active slot is not b ($($slotOut.Trim()))"
}

if ($BootImage) {
    Write-Output "Flashing boot_b ($bootSize bytes) to nuwa slot b..."
    $flb = Invoke-Fastboot @('-s', $nuwa, 'flash', 'boot_b', $BootImage)
    if ($flb.Code -ne 0) {
        throw "fastboot flash boot_b failed (exit $($flb.Code)): $($flb.Output)"
    }
    Write-Output ($flb.Output.Trim())
}
if ($Image) {
    Write-Output "Flashing vendor_boot_b ($size bytes) to nuwa slot b..."
    $fl = Invoke-Fastboot @('-s', $nuwa, 'flash', 'vendor_boot_b', $Image)
    if ($fl.Code -ne 0) {
        throw "fastboot flash vendor_boot_b failed (exit $($fl.Code)): $($fl.Output)"
    }
    Write-Output ($fl.Output.Trim())
}

$sa = Invoke-Fastboot @('-s', $nuwa, 'set_active', 'b')
if ($sa.Code -ne 0) {
    throw "fastboot set_active b failed (exit $($sa.Code)): $($sa.Output)"
}
Write-Output ($sa.Output.Trim())

$unbootOut = (Invoke-Fastboot @('-s', $nuwa, 'getvar', 'slot-unbootable:b')).Output
$retryOut = (Invoke-Fastboot @('-s', $nuwa, 'getvar', 'slot-retry-count:b')).Output
if ($unbootOut -notmatch 'slot-unbootable:b:\s*no') {
    throw "slot-unbootable:b is not 'no': $($unbootOut.Trim())"
}
if ($retryOut -match 'slot-retry-count:b:\s*(\d+)') {
    $retries = [int]$Matches[1]
    if ($retries -le 0) {
        throw "slot-retry-count:b is $retries after set_active b"
    }
    Write-Output "Verified slot b bootable (unbootable=no, retry-count=$retries)"
} else {
    throw "Could not parse slot-retry-count:b: $($retryOut.Trim())"
}

if ($NoReboot) {
    return
}

$rb = Invoke-Fastboot @('-s', $nuwa, 'reboot')
if ($rb.Code -ne 0) {
    throw "fastboot reboot failed (exit $($rb.Code)): $($rb.Output)"
}

if (-not $WaitPort) {
    return
}

$t0 = Get-Date
$deadline = $t0.AddSeconds($TimeoutSeconds)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 2
    $elapsed = [math]::Round(((Get-Date) - $t0).TotalSeconds, 1)
    $pnp = Get-PnpDevice -Class Ports -Status OK -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -match 'VID_1209&PID_316D' -and $_.InstanceId -notmatch 'ENUMA' } |
        Select-Object -First 1
    if ($pnp -and ($pnp.FriendlyName -match '\((COM\d+)\)')) {
        Write-Output "NUWA_PORT=$($Matches[1]) elapsed=${elapsed}s"
        return
    }
    $fb = @(fastboot devices | Select-String 'fastboot' | ForEach-Object { ($_ -split '\s+')[0] })
    if ($elapsed -ge 10 -and ($fb -contains $nuwa)) {
        throw "nuwa fell back to fastboot after ${elapsed}s"
    }
}
throw "Timed out waiting for nuwa serial port after ${TimeoutSeconds}s"
