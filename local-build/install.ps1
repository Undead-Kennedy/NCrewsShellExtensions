# Installs the build next to this script for the current user (no admin rights needed).
# By default .3mf thumbnails stay with the handler Windows already has; -Replace3mf takes them over.
param([switch]$Replace3mf)
$ErrorActionPreference = 'Stop'
$dst = Join-Path $env:LOCALAPPDATA 'Programs\NCrews Model Shell Extension'
if (-not (Test-Path "$PSScriptRoot\ModelShellExtension.dll")) { throw 'Run build.ps1 first, then dist\install.ps1.' }
if (Test-Path $dst) { throw "Already installed. Run uninstall.ps1 and delete the folder first: $dst" }
$null = New-Item -ItemType Directory $dst
Copy-Item "$PSScriptRoot\*" $dst -Recurse

$p = Start-Process "$env:WINDIR\System32\regsvr32.exe" -ArgumentList '/s', "`"$dst\ModelShellExtension.dll`"" -Wait -PassThru
if ($p.ExitCode) { throw "regsvr32 failed ($($p.ExitCode))" }

if (-not $Replace3mf) {
    $thumb = '{0C6D56CF-1C57-4BE1-8736-5A3D02A68187}'
    foreach ($n in '.3mf', '3mf_auto_file') {
        foreach ($k in '{E357FCCD-A995-4576-B01F-234630154E96}', '{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}') {
            $r = "HKCU:\Software\Classes\$n\ShellEx\$k"
            if ((Test-Path -LiteralPath $r) -and (Get-ItemProperty -LiteralPath $r).'(default)' -eq $thumb) { Remove-Item -LiteralPath $r -Recurse }
        }
    }
}
Write-Host "Installed: $dst"
