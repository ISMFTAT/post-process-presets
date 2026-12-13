# Post Process Presets

Save the look of a Post Process Volume and try it in another Unreal project on the same computer. Preview the grade under the new scene's lighting before changing the volume.

![Previewing a saved preset on a Post Process Volume in Unreal Editor](media/demo.gif)

Select a volume and open **Window → Post Process Presets**. Enter a name and click **Save preset**. The preset appears in the local library.

![Saving the courtyard grade as Cool Stone in the local library](media/save.gif)

In the other project, select the target volume and choose the preset in the same panel. Use **Preview** and **Stop preview** to compare the two looks.

To share a preset, click **Copy preset** and send the text. The recipient can import it with **Add from clipboard**. Both projects need any referenced materials and textures at the same asset paths.

## Technical Implementation

In the first clip, the image turns blue during preview, but the target volume's saturation stays at 1.0. Only **Apply to volume** writes the preset value of 0.64. One Undo restores the previous settings.

During preview, a temporary object takes the volume's place in the editor world's list of post-process volumes. It uses the original volume's bounds and blend properties with a separate copy of the preset settings. Changing the selection ends the preview.

The local library stores each preset as a JSON file. The compact clipboard format omits default values unless the artist has enabled an override. If you check Bloom Intensity and leave the slider at its default, the plugin keeps both the checkbox state and the value.

## Key Source Files

| File | Where to start |
| --- | --- |
| [PostProcessPresetsModule.cpp](Plugins/PostProcessPresets/Source/PostProcessPresets/Private/PostProcessPresetsModule.cpp#L428) | `UsePreset` handles temporary previews and undoable edits. |
| [PresetCodec.cpp](Plugins/PostProcessPresets/Source/PostProcessPresets/Private/PresetCodec.cpp#L487) | `PackShare` builds the clipboard text. `Decode` restores missing defaults and checks the settings. |
| [PresetLibrary.cpp](Plugins/PostProcessPresets/Source/PostProcessPresets/Private/PresetLibrary.cpp#L168) | `Store` checks for identical settings, even if the incoming preset has a different name. |

## Installation

Download [Post Process Presets 1.2.2 source](https://github.com/ISMFTAT/post-process-presets/releases/download/v1.2.2/PostProcessPresets-1.2.2-Source.zip) and extract the ZIP.

For a C++ project, copy `Plugins/PostProcessPresets` into your project's `Plugins` folder and build the project's **Development Editor** target for Win64.

For a Blueprint-only project, open PowerShell in the extracted folder and set `$engine` to your Unreal Engine installation.

```powershell
$engine = 'D:\Epic Games\UE_5.5'
$plugin = (Resolve-Path 'Plugins/PostProcessPresets/PostProcessPresets.uplugin').Path
$package = Join-Path $PWD 'Builds/PostProcessPresets'
& "$engine/Engine/Build/BatchFiles/RunUAT.bat" BuildPlugin "-Plugin=$plugin" "-Package=$package" -TargetPlatforms=Win64
```

Copy `Builds/PostProcessPresets` into your project's `Plugins` folder and reopen the project.

## Compatibility

The tests for version 1.2.2 check that sharing preserves the original settings and that Undo restores the previous look. A second editor process reopens the saved library to verify that presets carry over between sessions. Each report covers Win64 with D3D11.

| Unreal Engine | Tests passed |
| --- | --- |
| [5.3.2](validation/5.3.2.json) | 3/3 |
| [5.5.4](validation/5.5.4.json) | 3/3 |
| [5.8.4](validation/5.8.4.json) | 3/3 |
