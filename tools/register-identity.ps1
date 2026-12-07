# One-time setup so WinIsland can show WhatsApp / Outlook / ... notifications.
# Windows only lets apps with an identity read notifications, so this:
#   1. builds a tiny package that points at bin\WinIsland.exe (no files are moved),
#   2. signs it with a certificate created on this PC (private key never leaves CurrentUser\My),
#   3. trusts that certificate (asks for admin once),
#   4. registers the package for your user.
# Run with -Remove to undo everything.
param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$subject = 'CN=WinIsland Local'

if ($Remove) {
    Get-AppxPackage -Name WinIsland | Remove-AppxPackage
    $c = Get-ChildItem Cert:\CurrentUser\My | Where-Object Subject -eq $subject
    $thumbs = ($c | ForEach-Object Thumbprint) -join ','
    $c | Remove-Item
    if ($thumbs) {
        Start-Process powershell -Verb RunAs -Wait -ArgumentList "-NoProfile -Command `"'$thumbs'.Split(',') | ForEach-Object { Remove-Item Cert:\LocalMachine\TrustedPeople\`$_ -ErrorAction SilentlyContinue }`""
    }
    "WinIsland identity removed."
    return
}

$kits = "${env:ProgramFiles(x86)}\Windows Kits\10\bin"
$bin = Get-ChildItem $kits -Directory | Where-Object Name -like '10.*' | Sort-Object Name -Descending |
    ForEach-Object { Join-Path $_.FullName 'x64' } | Where-Object { Test-Path (Join-Path $_ 'makeappx.exe') } | Select-Object -First 1
if (-not $bin) { throw 'makeappx.exe not found (Windows SDK).' }

$work = Join-Path $root 'obj\package'
Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$work\Assets" | Out-Null
Copy-Item "$root\res\package\AppxManifest.xml" $work

# Logos from the app icon
Add-Type -AssemblyName System.Drawing
# island.ico stores PNG images; take the largest one straight from the file
$bytes = [IO.File]::ReadAllBytes("$root\res\island.ico")
$count = [BitConverter]::ToUInt16($bytes, 4)
$best = 0; $bestSize = 0; $bestOff = 0
for ($i = 0; $i -lt $count; $i++) {
    $e = 6 + 16 * $i
    $w = $bytes[$e]; if ($w -eq 0) { $w = 256 }
    if ($w -gt $best) { $best = $w; $bestSize = [BitConverter]::ToUInt32($bytes, $e + 8); $bestOff = [BitConverter]::ToUInt32($bytes, $e + 12) }
}
$ms = New-Object IO.MemoryStream (, $bytes[$bestOff..($bestOff + $bestSize - 1)])
$src = [System.Drawing.Image]::FromStream($ms)
foreach ($a in @(@('StoreLogo', 50), @('Square44x44Logo', 44), @('Square150x150Logo', 150))) {
    $b = New-Object System.Drawing.Bitmap $a[1], $a[1]
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.InterpolationMode = 'HighQualityBicubic'
    $g.DrawImage($src, 0, 0, $a[1], $a[1])
    $b.Save("$work\Assets\$($a[0]).png", [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $b.Dispose()
}

$msix = Join-Path $root 'obj\WinIsland-identity.msix'
& "$bin\makeappx.exe" pack /d $work /p $msix /nv /o | Out-Null
if ($LASTEXITCODE) { throw 'makeappx failed' }

# Signing certificate (created once, kept in your user certificate store)
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subject -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type Custom -Subject $subject -KeyUsage DigitalSignature -FriendlyName 'WinIsland local signing' `
        -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(5) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
}
& "$bin\signtool.exe" sign /fd SHA256 /sha1 $cert.Thumbprint /s My $msix | Out-Null
if ($LASTEXITCODE) { throw 'signtool failed' }

# Trust it for app packages on this PC (admin prompt)
$trusted = Test-Path "Cert:\LocalMachine\TrustedPeople\$($cert.Thumbprint)"
if (-not $trusted) {
    $cer = Join-Path $root 'obj\WinIsland-local.cer'
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    Start-Process powershell -Verb RunAs -Wait -ArgumentList "-NoProfile -Command Import-Certificate -FilePath '$cer' -CertStoreLocation Cert:\LocalMachine\TrustedPeople"
    if (-not (Test-Path "Cert:\LocalMachine\TrustedPeople\$($cert.Thumbprint)")) { throw 'The certificate was not trusted (admin prompt declined?).' }
}

Get-AppxPackage -Name WinIsland | Remove-AppxPackage -ErrorAction SilentlyContinue
Add-AppxPackage -Path $msix -ExternalLocation (Join-Path $root 'bin')
"WinIsland identity registered. Restart WinIsland, then allow it under Settings > Privacy & security > Notifications."
