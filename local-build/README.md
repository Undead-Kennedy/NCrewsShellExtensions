# Local build of the 3D Model Shell Extension

Changes in this fork, compared with [the original project](https://github.com/nathancrews/NCrewsShellExtensions):

- **Unique temp files** (`ModelThumbnail.cpp`): two thumbnails rendered at the same time could get the same temp file name, so one or both failed.
- **Bounds check** (`GLBTextureExtractor.cpp`): a malformed `.glb` with a negative or overflowing buffer offset is now rejected instead of read out of bounds.
- **FBX support**: thumbnails and the right-click menu now also cover `.fbx`. Textures stored in separate files are not shown in thumbnails.
- **Scale and camera** (`RenderGLTFToImage.cpp`): models are normalized to a fixed size and framed by their bounding box. Very large models used to render blank, and some were cut off at the edges.
- **`local-build/`**: scripts that build against the official Open3D 0.19 package, with no hard-coded paths.

## Build and install

Needs Visual Studio or its Build Tools with the C++ x64 workload. From the repository root:

```powershell
powershell -ExecutionPolicy Bypass -File local-build\build.ps1
powershell -ExecutionPolicy Bypass -File local-build\dist\install.ps1
```

`install.ps1` installs for the current user only. `.3mf` thumbnails stay with the handler Windows already has, unless you pass `-Replace3mf`.
To remove it, run `uninstall.ps1` from the install folder. The options app is not built by these scripts.
