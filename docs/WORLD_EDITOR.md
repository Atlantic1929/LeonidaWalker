# Phase 1 world editor

Developed by suvyy on the `phase1-world-editor` branch.

## Run

Start `LeonidaWalker.exe` and configure the folder containing the archives of your authorized local game copy. Open **World**, choose tiles and load the map. Expand **World project editor** above the viewport.

- Click an object to select it. Right click without dragging also selects it.
- Hold the right mouse button and move to look around. Use WASD and Q/E to fly.
- Edit position, rotation in degrees and scale in the inspector. Choose Translate, Rotate or Scale and drag a colored axis handle in the viewport.
- Duplicate, hide or remove the selection with the project controls. Expand **Project entities** to restore hidden or removed items.
- Expand **Add from model catalog**, filter the loaded catalog and select a model to place it ten metres ahead of the camera.
- Use Undo and Redo for project changes.
- Enter a path ending in `.lwproj` and use Save project. Load the matching world before opening a saved project.

## Storage and limitations

Projects contain transforms, model paths and visibility changes. The editor keeps the game archives and streaming index read-only. Existing objects are represented by overrides; new objects reference models in the loaded catalog. The project does not contain game assets.

Source references use the world entity index and a signature of the original transform and model path. Reopening requires a matching world and catalog. A mismatch is rejected on open. Reloading a world leaves unmatched overrides unresolved and visible in the project list.

LOD parents and children are separate entities. Editing one does not automatically modify its LOD relatives. A parent can still appear at a distance after a child is hidden or moved. Review related LODs when testing edits. Native map export and custom model import are future work.

## Build and checks

Use the repository's `build.bat` with Visual Studio C++ tools, the Windows SDK including dxc, CMake on PATH and Cargo for BCPack support. The script copies the executable beside the source.

Run CTest in the build directory, normally `%TEMP%\\LeonidaWalker_build`. The project tests cover undo, redo, visibility, serialization and invalid input. The application startup smoke test can run without a game installation. Interactive editing and streaming require a local world.

For an interactive check, select a nearby object, move it, fly away and return, then save and reopen the project with the same tiles loaded. Check undo, redo, hide, restore, duplicate and catalog placement. Compare frame pacing and memory against the unmodified viewer on the target hardware.
