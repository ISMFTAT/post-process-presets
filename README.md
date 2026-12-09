# Post Process Presets

Select a Post Process Volume and open **Window → Post Process Presets**. Save its settings to the local library, then open the panel in another project on the same computer to apply the preset. To share it, use **Copy preset**. The recipient can choose **Add from clipboard** and rename their copy. If a preset references a material or texture, the receiving project needs that asset at the same path.

## Installation

Download [PostProcessPresets-1.2.2-Source.zip](https://github.com/ISMFTAT/post-process-presets/releases/download/v1.2.2/PostProcessPresets-1.2.2-Source.zip). For a C++ project, copy `Plugins/PostProcessPresets` into the project's `Plugins` directory, then build its Win64 Development Editor target.

For a Blueprint-only project, run the following in PowerShell from the extracted ZIP or the repository root. Set `$engine` to your Unreal Engine installation and copy the packaged `PostProcessPresets` folder into the project's `Plugins` directory.

```powershell
$engine = 'D:\Epic Games\UE_5.5'
$descriptor = (Resolve-Path 'Plugins/PostProcessPresets/PostProcessPresets.uplugin').Path
$package = Join-Path $PWD 'Builds/PostProcessPresets'
& "$engine/Engine/Build/BatchFiles/RunUAT.bat" BuildPlugin "-Plugin=$descriptor" "-Package=$package" -TargetPlatforms=Win64
```

## Compatibility

Version 1.2.2 was tested in Unreal Editor on Windows x64 with D3D11. The reports list this plugin's tests from the compatibility run.

| Unreal Engine | Editor tests passed |
| --- | --- |
| [5.3.2](validation/5.3.2.json) | 3/3 |
| [5.5.4](validation/5.5.4.json) | 3/3 |
| [5.8.4](validation/5.8.4.json) | 3/3 |

Other engine versions and platforms are unverified.
