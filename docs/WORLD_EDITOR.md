# World editor

Developed by suvyy on the `phase1-world-editor` branch.

## Run

Start `LeonidaWalker.exe` and configure the folder containing the archives of your authorized local game copy. Open **World**, enter `all` in Tile and press **Load**. Expand **World project editor** above the viewport.

- Click an object to select it. Ctrl-click toggles selection. Hold the right mouse button and move to look around. Use WASD and Q/E to fly.
- Choose Translate, Rotate or Scale and drag the colored handles. Rotate uses rings. With multiple objects selected, rotation and scaling use the average selection position as the pivot.
- **Local** uses the active object's axes. With it off, handles use world axes. **Grid snap** snaps translation to the grid step, rotation to 15 degrees and scale to 0.1 increments.
- **Snap to ground** moves the selection vertically using a downward probe at the active object's position. It uses currently loaded, drawn solid geometry and can fail when the surface is unavailable.
- Edit numeric position, rotation and scale in the inspector. Duplicate, hide or remove selected objects with the project controls. Project entities can be restored from the list.
- In Project entities, enable **Toggle list selection** to select multiple rows. Large lists scroll independently of the viewport.
- To parent objects, select the children first and the intended parent last, then choose **Parent to active**. Transforming a parent also transforms its project children. **Unparent** detaches selected entities.
- **Link LOD family** includes the source LOD ancestors and descendants, including siblings. This can affect many objects. Enable it only when you intend to move the whole family.
- Under **Associations**, create project metadata if needed, then edit interior and collision reference strings. These are project annotations. They do not edit native room or collision resources.
- Expand **Add from model catalog**, filter the loaded catalog and select a model to place it ahead of the camera.
- Use Undo and Redo for project changes. Enter a path ending in `.lwproj` and choose Save project. Load the matching world before opening a saved project.

## Storage and limitations

Projects contain transforms, model paths, visibility, parent links and association references. Version 3 projects retain version 1 and 2 read compatibility. The editor keeps game archives and the original streaming index read-only. Projects do not contain game assets.

Source references use the world entity index and a signature of the original transform and model path. Reopening requires a matching world and catalog. A mismatch is rejected on open. Overrides persist as models stream out and back in.

The collision inspector is documented in [Collision inspector and editor](COLLISION_EDITOR.md). Native map export, custom model import, archetype editing and interior editing remain future work. LOD linking is optional. Without it, editing a single source entity can leave its other LODs at their original locations.

## Build and checks

Use `build.bat` with Visual Studio C++ tools, the Windows SDK including dxc, CMake on PATH and Cargo for BCPack support. The script copies the executable beside the source.

Run CTest in the build directory, normally `%TEMP%\\LeonidaWalker_build`. Tests cover project serialization, undo and redo, affine transforms, snapping and cycle rejection. Interactive editing requires a local world.

For a streaming check, select a nearby object, move it, fly away and return, then save and reopen the project with the same world loaded. Check undo, redo, hide, restore, duplicate and catalog placement. Measure frame times and memory over a longer flight on the target hardware.
