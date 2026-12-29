# Changelog

## Unreleased — Native world collision display

Development by suvyy.

- Added automatic indexing and nearby loading of static native bounds from read-only archives.
- Added filled, shaded collision overlays, native bound picking and copying into projects.
- Added a configurable viewing range, indexing progress and a reusable bounds index cache.
- Corrected the composite bound child count offset and added bounds header regression tests.
- Verified the Windows build, CTest, native overlay, face selection and copying a local bound into the project. Cached projected faces when the camera is stationary.

## Unreleased — Phase 2 collision inspector and editor

Development by suvyy.

- Added project collision wireframes with overlay and collision-only display, viewport picking, bounds and material ID inspection.
- Added original boxes, OBJ import, vertex and triangle editing, duplication, hiding and removal.
- Added read-only import of supported native collision mesh and box geometry from explicit archive paths.
- Added entity attachment and detachment. Attached collision transforms follow project entity edits across streaming.
- Added collision undo and redo and version 3 project persistence. Versions 1 and 2 remain readable.
- Added regression coverage for collision geometry, transforms, picking, persistence and OBJ validation.
- Verified the Windows build and CTest suite. Manually exercised full-world loading, box creation, OBJ import, display modes, project reopening and attachment.
- Native material assignments and unsupported primitives are not retained by the existing decoder. Native export remains future work.

## Unreleased — Entity editing improvements

Development by suvyy.

- Added rotation rings, Ctrl-click multi-selection and group translation, rotation and scaling.
- Added local and world transform modes, grid snapping and ground snapping against loaded geometry.
- Added project parent/child relationships and optional linked LOD-family transformations.
- Added interior and collision reference fields to project entities.
- Updated selection bounds from model bounds and edited transforms.
- Extended project persistence to version 2 with hierarchy and association data. Version 1 projects remain readable.
- Preserved project overrides across streaming and added tests for transform math, hierarchy serialization and cycle rejection.
- Fixed reopening overrides when multiple catalog entries share a model path.
- Fixed restoring hidden entities and added a list selection toggle.
- Added scrolling and clipped rendering for large project lists and cached catalog filtering.
- Fixed gizmo transforms to apply the final pointer position on release.
- Tested full-world loading, project reopening, catalog placement, viewport transform handles, group edits, undo and redo, ground snapping and linked LOD edits on the local Windows build.

## Unreleased — Phase 1 world editor

Development by suvyy, built on LeonidaWalker.

- Added a separate world project layer with transform overrides, duplicates, catalog placement, hiding and removal.
- Added viewport selection, selection bounds, XYZ transform handles and an editable transform inspector.
- Added project undo and redo and versioned .lwproj files.
- Project overrides remain in memory while models stream out and back in. Rebinding checks source model and transform signatures when the world reloads.
- Game archives and the original world index are never written by the editor.

Native map export, custom model import, archetypes, collision editing and interior editing remain future work.
