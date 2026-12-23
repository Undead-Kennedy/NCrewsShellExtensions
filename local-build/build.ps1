# Builds ModelShellExtension.dll against the official prebuilt Open3D 0.19 package.
# Needs: Visual Studio or Build Tools with the C++ x64 workload. Output: local-build\dist
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path $PSScriptRoot
$work = Join-Path $PSScriptRoot '_work'
$dist = Join-Path $PSScriptRoot 'dist'
if (Test-Path $dist) { throw "Remove the previous output first: $dist" }
$null = New-Item -ItemType Directory -Force $work, "$work\obj", "$work\json", $dist

$deps = @(
    @{ Name = 'open3d.zip'; Dir = 'open3d'; Sha = 'a39a205e4d9db029e2a98313acae20d8cc8e3f60f89437ee4f3f00cdc231dc87'
       Url = 'https://github.com/isl-org/Open3D/releases/download/v0.19.0/open3d-devel-windows-amd64-0.19.0.zip' }
    @{ Name = 'tinyxml2.zip'; Dir = 'tinyxml2'; Sha = '6c60b185d3570d37196d5bde17ca4f63b44a9936b515450db75ac8de5e560910'
       Url = 'https://github.com/leethomason/tinyxml2/archive/refs/tags/10.0.0.zip' }
    @{ Name = 'webp.zip'; Dir = 'webp'; Sha = 'e8fe3bc7eb09774e69261a42bf9fa8a37ab5f3eecaab199f6420e6f9e822090c'
       Url = 'https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.5.0-windows-x64.zip' }
    @{ Name = 'tbb.tar.gz'; Dir = 'tbb'; Sha = 'c7bb7aa69c254d91b8f0041a71c5bcc3936acb64408a1719aec0b2b7639dd84f'
       Url = 'https://github.com/oneapi-src/oneTBB/archive/refs/tags/v2021.12.0.tar.gz' }
    @{ Name = 'json\json.hpp'; Dir = ''; Sha = '9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6'
       Url = 'https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp' }
)
foreach ($d in $deps) {
    $file = Join-Path $work $d.Name
    if (-not (Test-Path $file)) { Invoke-WebRequest -UseBasicParsing $d.Url -OutFile $file }
    if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $d.Sha) { throw "SHA-256 mismatch: $file" }
    if ($d.Dir -and -not (Test-Path "$work\$($d.Dir)")) {
        $null = New-Item -ItemType Directory "$work\$($d.Dir)"
        & "$env:WINDIR\System32\tar.exe" -xf $file -C "$work\$($d.Dir)"
        if ($LASTEXITCODE) { throw "Could not extract $file" }
    }
}
$o3d  = "$work\open3d\open3d-devel-windows-amd64-0.19.0"
$xml  = "$work\tinyxml2\tinyxml2-10.0.0"
$webp = "$work\webp\libwebp-1.5.0-windows-x64"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ x64 tools not found.' }

# No /arch:AVX2 here: the prebuilt Open3D is not built with it, and Eigen's alignment
# (so the layout of shared types) would differ between the two DLLs.
$src = "$root\source"
$cl = @('/nologo /c /MP4 /MD /O2 /EHsc /std:c++17 /permissive- /openmp /sdl /W1 /bigobj'
    '/DUNICODE /D_UNICODE /DNDEBUG /D_WINDOWS /DWIN32 /DWINDOWS /DNOMINMAX /D_USE_MATH_DEFINES'
    '/DFMT_HEADER_ONLY=0 /DFMT_USE_WINDOWS_H=0 /DFMT_STRING_ALIAS=1 /D_GLIBCXX_USE_CXX11_ABI=1 /DGLEW_STATIC'
    '/D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /D_ENABLE_EXTENDED_ALIGNED_STORAGE')
foreach ($i in "$root\inc\ModelShellExtension", "$root\inc", "$o3d\include", "$o3d\include\open3d\3rdparty",
               "$work\tbb\oneTBB-2021.12.0\include", $xml, "$webp\include", "$work\json") { $cl += "/I`"$i`"" }
$cl += "/Fo`"$work\obj\\`""
$cl += Get-ChildItem "$src\ModelShellExtension\*.cpp" | ForEach-Object { "`"$($_.FullName)`"" }
foreach ($f in "$src\Renderers\GLBTextureExtractor.cpp", "$src\Renderers\RenderGLTFToImage.cpp",
               "$src\Renderers\RenderToImageCommon.cpp", "$xml\tinyxml2.cpp") { $cl += "`"$f`"" }
$cl | Set-Content "$work\cl.rsp" -Encoding Unicode

@("/nologo /DLL /NODEFAULTLIB:LIBCMT /OUT:`"$dist\ModelShellExtension.dll`" /IMPLIB:`"$work\obj\ModelShellExtension.lib`""
  "/DEF:`"$src\ModelShellExtension\ModelShellExtension.def`" /LIBPATH:`"$o3d\lib`" /LIBPATH:`"$webp\lib`""
  "`"$work\obj\*.obj`""
  'Open3D.lib tbb12.lib libwebp.lib kernel32.lib user32.lib gdi32.lib gdiplus.lib shell32.lib shlwapi.lib'
  'ole32.lib oleaut32.lib uuid.lib advapi32.lib Ws2_32.lib') | Set-Content "$work\link.rsp" -Encoding Unicode

$px = "$src\ModelThumbnailProxy\ModelThumbnailProxy"
@('/nologo /LD /MT /O2 /EHsc /std:c++17 /permissive- /sdl /W3 /DUNICODE /D_UNICODE'
  "/Fo`"$work\proxy.obj`" /Fe`"$dist\ModelThumbnailProxy.dll`" `"$px.cpp`""
  "/link /DEF:`"$px.def`" /IMPLIB:`"$work\proxy.lib`" ole32.lib shell32.lib shlwapi.lib uuid.lib user32.lib") |
    Set-Content "$work\proxy.rsp" -Encoding Unicode

"@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul || exit /b 1`r`n@cl @cl.rsp || exit /b 1`r`n@link @link.rsp || exit /b 1`r`n@cl @proxy.rsp" |
    Set-Content "$work\compile.cmd" -Encoding Default
Push-Location $work
try { & "$env:ComSpec" /c .\compile.cmd; if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" } } finally { Pop-Location }

Copy-Item "$o3d\bin\Open3D.dll", "$o3d\bin\tbb12.dll", "$root\LICENSE.txt",
          "$PSScriptRoot\install.ps1", "$PSScriptRoot\uninstall.ps1" $dist
Copy-Item "$o3d\bin\resources" $dist -Recurse
Write-Host "BUILD_OK: $dist"
