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

## 14. Unreleased — Project Explorer

Development by suvyy.

1. Added a World sidebar project tree for entities, parent/child relationships, models, attached and standalone collisions, and interior and collision references.
2. Added a property inspector, resource dependency navigation, viewport selection, undo and redo.
3. Added project validation for references, hierarchy cycles, transforms, collision ownership and geometry.
4. Kept version 3 project persistence unchanged. Archetype records and editable interiors remain future work.
5. Added synthetic regression coverage for the project index and validation.
6. Built the Windows executable and passed both regression suites. Verified the Project tab in a live world viewport.
7. Widened the world sidebar and enabled scrolling for tabs on smaller windows. Live testing covered the empty project view.

## 15. Unreleased — Model assets and interior development

Development by suvyy.

1. Added project-owned model assets with OBJ, glTF and GLB import and export, Z-up conversion, material slots and project persistence.
2. Added separate GLB collision export and reference-model GLB export.
3. Added project archetypes with bounds, sphere, LOD, flags and resource associations.
4. Added interior projects, room transforms, portal vertices, entity sets, room collision associations and isolation guides.
5. Added a structured project interchange and Blender and 3ds Max bridges. A synthetic Blender 4.2.3 round trip passed. Max remains untested in its host.
6. Added the versioned LWResource model container with CRC validation. Native game resource writing remains unsupported.
7. Added synthetic asset, resource, hierarchy and interior round-trip tests. Project assets have a bounded GPU budget and use synchronous uploads.
8. Documented workflows and limitations in docs/WORLD_DEVELOPMENT.md.
9. Verified the Windows world viewport with a synthetic imported asset and interior guides. Added an audit of the existing native reader layouts.
10. Added a Blender operator for original mesh assets and verified it with a headless round-trip test.

## 16. Unreleased — Project Explorer polish

Development by suvyy.

1. Separated resource navigation and asset, archetype and interior editing into Explorer and Editors tabs.
2. Added a resizable property inspector, resource filtering, viewport focus and direct world transform fields.
3. Added a native file browser for model imports and resource links to the appropriate editor.
4. Cached the project tree and validation results until the project changes. Undo and redo invalidate the cache.
5. Preserved the existing transform basis when editing position alone.
6. Added regression coverage for project revision invalidation.
7. Built the Windows executable and passed both regression suites. Live-tested world loading, validation, the file picker, synthetic OBJ import, placement, duplication and undo.
8. Adjusted import and export controls to fit the sidebar after live inspection. Full hardware performance profiling remains pending.

## 17. Unreleased — Interior authoring and DCC integration

Development by suvyy.

1. Added viewport room-bound handles, portal placement and planar vertex dragging with grid snapping.
2. Added interior duplication, entity set assignment and management, and retained room collision isolation.
3. Extended the Max bridge with a tool panel, mesh and UV extraction, material assignments and original mesh intake.
4. Added material slot editing, texture references, alpha metadata, local texture previews and missing-file notices.
5. Added asset and archetype duplication, asset renaming, validation reports and model drag-and-drop.
6. Added project backups and periodic recovery snapshots outside the game directory.
7. Added a bounded background model decoding queue, one upload per frame and retirement of unused project GPU assets.
8. Added project performance counters and synthetic 5,000-entity regression coverage.
9. Verified the Windows Release build, CTest and original two-room round trips in Blender 4.2.3 and 3ds Max 2024 batch host.
10. Fully asynchronous GPU uploads, native game export and interactive DCC panel validation remain open. Project texture rendering was added in section 19. LWResource is editor-owned.

## 18. Roadmap moved

The current plan is in [ROADMAP.md](ROADMAP.md). Known constraints are in [LIMITATIONS.md](LIMITATIONS.md).

## 19. Unreleased — Project material rendering and embedded images

Development by suvyy.

1. Added world viewport shading for project diffuse, normal, roughness and metallic textures, including alpha masks and blended materials.
2. Added bounded background image decoding, shared texture resources and a limit of one texture upload per frame.
3. Added glTF and GLB embedded PNG and JPEG image import, project persistence and embedded image export.
4. Fixed imported texture paths and added embedded image previews in the material editor.
5. Added synthetic image URI, buffer-view image and material round-trip regression tests.
6. Built the Windows Release executable and passed both CTest suites. Live-tested file and embedded checker textures in the world viewport.
7. Rechecked the Blender 4.2.3 and 3ds Max 2024 batch round trips. Texture uploads still run on the render thread. Project textures are limited to 2048 pixels per side and a 256 MiB GPU cache. Interactive DCC validation and native game export remain pending.

## 20. Unreleased — DCC panels and texture upload pacing

Development by suvyy.

1. Split project texture uploads into chunks of up to 512 KiB per frame after background decoding.
2. Added a Blender sidebar panel for project import, export and selected mesh intake.
3. Enlarged the Max bridge panel and clarified the import and export workflow.
4. Tested the Max panel with an original two-room project and checked the exported geometry, transforms, portals and entity sets.
5. Passed the Blender 4.2.3 round trip, Windows Release build and both CTest suites.
6. Mesh uploads still run on the render thread. Native game export remains unverified and disabled.
7. Added Blender Principled material nodes and texture references for diffuse, normal, roughness and metallic slots. Added a synthetic texture round-trip check.
8. Fixed final pointer movement on short interior handle drags. Live-tested room resizing, portal vertex movement and portal placement in the Windows viewport.
9. Live-tested a 1024-pixel checker texture through incremental uploads. The updated executable is in the project folder.
10. Added 3ds Max diffuse bitmap transfer and verified its reference in the 2024 batch round trip.
11. Added a bounded worker queue for project mesh packing and GPU buffer creation. Publishing and texture references remain on the viewport thread.
12. Added cancellation checks for reused model slots and reserved memory for pending uploads.
13. Added Max Physical Material support for diffuse, normal, roughness and metallic textures, with a passing 2024 round-trip test.
14. Added an opt-in live project upload, save and reopen check.
15. Verified live project mesh upload, save, unload and reopen. Rebuilt the Windows executable.
16. Verified edited Max material values and bitmap paths on export. Added Blender alpha settings and tested material edits.
17. Ran the updated 5,001-entity live stress test at one camera position. It averaged 35.8 FPS with 27.1 ms world CPU time. Saved the sample in docs/phase17-stress-final.csv.

## 21. Unreleased — Advanced resource development

Development by suvyy.

1. Added project resource search by name, hash and type, dependency links and reverse references.
2. Added resource navigation to supported editors and the Model viewer.
3. Added editable map collections, entity membership and optional bounds and streaming-margin visualization.
4. Added LOD hierarchy inspection, duplicate placement detection and missing reference validation.
5. Added portal normals, room adjacency and containment checks, and room point-light previews for project materials.
6. Added versioned editor resource descriptions, archetype creation from descriptions and preservation of unknown description fields on re-export.
7. Added LWRS v1 validation for alignment, length, checksum and asset bounds. Native export remains disabled.
8. Cached project transforms, bounds and source suppression, with invalidation on edits and model updates.
9. Added synthetic regression tests and documented Windows viewport stress measurements at street and aerial camera positions.
10. The 5,001-entity stress test remains below 60 FPS in the recorded samples. Dense authored interior profiling and native resource serialization remain pending.
11. Optimized interior isolation to skip native world geometry and grass. A synthetic 5,001-entity isolated room measured 127.6 FPS and 6.95 ms world CPU time. This excludes the native world.
12. Clarified the README development status and documented current verification and limitations in the PR overview.
