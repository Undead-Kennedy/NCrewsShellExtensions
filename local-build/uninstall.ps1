# Removes the locally built NCrews 3D Model Shell Extension (current user only).
$ErrorActionPreference = 'SilentlyContinue'
$dir   = $PSScriptRoot
$menu  = '{CB7B16EE-63F0-498A-AD7E-857BD1B560C6}'
$thumb = '{0C6D56CF-1C57-4BE1-8736-5A3D02A68187}'
$proxy = '{5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D1}'
$render = '{5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D2}'
$cls   = 'HKCU:\Software\Classes'

Start-Process "$env:WINDIR\System32\regsvr32.exe" -ArgumentList '/s', '/u', "`"$dir\ModelShellExtension.dll`"" -Wait

# Clean what the DLL's own unregister leaves behind, only where it points to this extension.
$names = '.glb', '.gltf', '.stl', '.obj', '.3mf', '.fbx', 'glb_auto_file', 'gltf_auto_file', 'stl_auto_file', 'obj_auto_file', '3mf_auto_file', 'fbx_auto_file'
foreach ($n in $names) {
    foreach ($k in '{E357FCCD-A995-4576-B01F-234630154E96}', '{BB2E617C-0920-11D1-9A0B-00C04FC2D6C1}') {
        $p = "$cls\$n\ShellEx\$k"
        if ($thumb, $proxy -contains (Get-ItemProperty -LiteralPath $p).'(default)') { Remove-Item -LiteralPath $p -Recurse }
    }
    Remove-ItemProperty -LiteralPath "$cls\$n" -Name DisableThumbnailCache
}
Remove-Item -LiteralPath "$cls\AppID\$render" -Recurse
foreach ($g in $menu, $thumb, $proxy, $render) { Remove-Item -LiteralPath "$cls\CLSID\$g" -Recurse }
Write-Host "Unregistered. Restart Windows (or Explorer), then delete: $dir"
