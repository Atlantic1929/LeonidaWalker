# Changelog

Development by suvyy.

## 01. Unreleased — Phase 1 world editor

1. Added a separate world project layer with transform overrides, duplicates, catalog placement, hiding and removal.
2. Added viewport selection, selection bounds, XYZ transform handles and an editable transform inspector.
3. Added project undo and redo and versioned .lwproj files.
4. Project overrides remain in memory while models stream out and back in. Rebinding checks source model and transform signatures when the world reloads.
5. Game archives and the original world index are never written by the editor.
6. Native map export, custom model import, archetypes, collision editing and interior editing remain future work.

## 02. Unreleased — Entity editing improvements

1. Added rotation rings, Ctrl-click multi-selection and group translation, rotation and scaling.
2. Added local and world transform modes, grid snapping and ground snapping against loaded geometry.
3. Added project parent/child relationships and optional linked LOD-family transformations.
4. Added interior and collision reference fields to project entities.
5. Updated selection bounds from model bounds and edited transforms.
6. Extended project persistence to version 2 with hierarchy and association data. Version 1 projects remain readable.
7. Preserved project overrides across streaming and added tests for transform math, hierarchy serialization and cycle rejection.
8. Fixed reopening overrides when multiple catalog entries share a model path.
9. Fixed restoring hidden entities and added a list selection toggle.
10. Added scrolling and clipped rendering for large project lists and cached catalog filtering.
11. Fixed gizmo transforms to apply the final pointer position on release.
12. Tested full-world loading, project reopening, catalog placement, viewport transform handles, group edits, undo and redo, ground snapping and linked LOD edits on the local Windows build.

## 03. Unreleased — Phase 2 collision inspector and editor

1. Added project collision wireframes with overlay and collision-only display, viewport picking, bounds and material ID inspection.
2. Added original boxes, OBJ import, vertex and triangle editing, duplication, hiding and removal.
3. Added read-only import of supported native collision mesh and box geometry from explicit archive paths.
4. Added entity attachment and detachment. Attached collision transforms follow project entity edits across streaming.
5. Added collision undo and redo and version 3 project persistence. Versions 1 and 2 remain readable.
6. Added regression coverage for collision geometry, transforms, picking, persistence and OBJ validation.
7. Verified the Windows build and CTest suite. Manually exercised full-world loading, box creation, OBJ import, display modes, project reopening and attachment.
8. Native material assignments and unsupported primitives are not retained by the existing decoder. Native export remains future work.

## 04. Unreleased — Native world collision display

1. Added automatic indexing and nearby loading of static native bounds from read-only archives.
2. Added filled, shaded collision overlays, native bound picking and copying into projects.
3. Added a configurable viewing range, indexing progress and a reusable bounds index cache.
4. Corrected the composite bound child count offset and added bounds header regression tests.
5. Verified the Windows build, CTest, native overlay, face selection and copying a local bound into the project. Cached projected faces when the camera is stationary.

## 05. Unreleased — Native collision extension

1. Added asynchronous decoding of embedded drawable and fragment collision bounds, with entity and child transforms.
2. Indexed interior placements and added nearby interior collision previews, room filtering and project copying. Interior resources are resolved by physics reference or an unambiguous matching asset or interior name.
3. Preserved raw per-triangle native surface IDs in version 3 projects. Added surface coloring, a legend and ID filtering. Native material names remain unknown where no verified mapping is available.
4. Added distance culling, shared decoded geometry and bounded collision caches. Copied native bounds are replaced by project previews while the project edit exists.
5. Added synthetic tests for nested transforms, primitive bounds, material IDs, malformed data and project persistence. The world index is rebuilt once for the new interior placement data.

## 06. Unreleased — Collision viewport coverage

1. Removed fixed limits on visible static bounds, embedded instances, interior placements and native preview triangles.
2. Added conservative view culling and near-plane clipping for collision surfaces. Increased the default collision range to 10 km.
3. Kept asynchronous decoding and byte-limited caches. The viewport still streams supported geometry within the configured range.
4. Added synthetic view-culling tests. A live aerial overlay test showed low frame rates as geometry accumulated. The current overlay uses CPU projection and ImGui drawing and needs a GPU depth-tested rendering pass to reach the performance target.

## 07. Unreleased — Collision viewport performance

1. Restored the nearest 48 static bounds, 256 entity candidates, 64 interiors and 20,000 native preview triangles as temporary performance limits.
2. Restored the 2 km default range and reduced instance decode batches. Full viewport coverage remains limited pending a GPU depth-tested renderer.

## 08. Unreleased — Individual collision parts

1. Preserve native composite leaf bounds and individual mesh polygons during decoding.
2. Select and move only the clicked collision part. Project overrides hide the matching native part while leaving the rest visible.
3. Added regression checks for part extraction and material preservation.
4. Added Focus collision to frame the selected part up close.
5. Verified in the Windows executable by focusing a native collision, dragging its translation gizmo, and checking undo and redo against the inspector bounds.

## 09. Unreleased — Collision transform gizmos

1. Selecting a native collision creates a nondestructive project override ready for editing.
2. Added viewport translation, rotation and scale gizmos for project collisions, with local coordinates, grid snapping and undo support.
3. Gizmos pivot around the collision bounds center. Original archives remain read-only.

## 10. Unreleased — Collision picking

1. Route left and right viewport clicks through the world viewport hit target for collision selection.
2. Show the copy action for embedded and interior collisions even when static world bounds are hidden.

## 11. Unreleased — DirectX 12 collision rendering

1. Replaced CPU-projected collision faces with a native DirectX 12 pass using the world depth buffer.
2. Added shared GPU vertex and index buffers, instanced draws, material colors, X-ray, wireframe and collision-only modes.
3. Added frustum and distance culling, adaptive upload and GPU memory budgets, and fence-safe resource retirement.
4. Kept project collision picking, transform gizmos, edits, persistence and undo/redo. Original archives remain read-only.
5. Added a fixed-camera benchmark with CSV output for frame times, process CPU usage, GPU engine usage when available, local VRAM usage, collision triangles and draw calls.
6. Built the Windows executable and passed both regression test suites. The native overlay was visually checked on the RX 6750 XT.
7. Replaced fixed nearby collision and interior counts with memory-based decoding budgets.
8. The preliminary aerial benchmark recorded 65.82 FPS disabled and 59.45 FPS enabled. This run preceded removal of the fixed nearby counts. Results are in collision-benchmark-20261229-005003-063.csv. Close-up and dense-interior benchmark results remain unverified.

## 12. Unreleased — World editor panel layout

1. Moved map loading, time, weather and home controls into a full-width top toolbar.
2. Moved entity and collision controls into dedicated side-panel tabs.
3. Moved viewport statistics and navigation help into the Viewport tab to keep the map clear.
4. Made the side panel width adapt to the window size.
5. Switched to the matching inspector tab when selecting an entity or collision.
6. Built the Windows executable and passed both regression suites.

7. Added selected collision names, source paths, transforms and material IDs to Info. Clicking a collision opens Info automatically.

8. Added Open in Model viewer for selected collisions, including original project geometry.

9. Fixed a crash opening collision geometry before the model viewer graphics device was initialized.
10. Verified the collision handoff with a synthetic box in the Windows executable and captured the rendered viewer.

## 13. Unreleased — OBJ material export

1. Added MTL material definitions and OBJ material references.
2. Added diffuse texture PNG export from available atlas textures, with a warning when textures cannot be exported.
3. Added asynchronous texture loading before export.
4. Verified synthetic OBJ, MTL and PNG output, including red and green pixel values, on the Windows renderer.

5. Added Save OBJ to the Model viewer, preserving visible parts and available base textures.
6. Verified the ss_20_build_03a export in Blender 4.2 with 33 UV meshes and all 27 referenced texture files loaded. Layered game shaders use a base-texture approximation in MTL.

7. Baked representative game palette tints into exported paint textures to improve Blender colors.
8. Re-exported ss_20_build_03a and verified Blender loads every material image. Per-vertex variation and layered weathering remain approximated.

9. Confirmed the exported brown paint appears in Blender. For native Z-up orientation, import with Forward -Y and Up Z.

## 14. Future roadmap

1. ✅ **World editor** — Selection, transforms, project persistence and undo/redo.
2. ✅ **Collision editor** — Native previews, picking, editing and project persistence.
3. ✅ **DX12 collision pass** — Instanced rendering, culling and adaptive budgets. Further profiling remains planned.
4. ✅ **OBJ material export** — MTL and available diffuse textures.
5. **Custom model importer** — Import original models into nondestructive project assets with validation.
6. **Archetype editor** — Edit project archetypes and their resource references.
7. **MLO editor** — Edit interior rooms, portals and collision associations.
8. **DCC integration** — Explore Blender and 3ds Max workflows.
9. **Native export** — Validate generated resources before offering export. Keep original archives read-only.
