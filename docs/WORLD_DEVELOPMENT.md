# World development workflow

Development by suvyy.

## Project assets

In World → Project → Editors → Model assets, enter a local OBJ, glTF, GLB or LWResource path and import. Models can also be dropped onto the world window. Place the selected asset in the world. Project files contain the imported mesh data, so reopening does not require the original file. OBJ is interpreted as Z-up. glTF is converted from Y-up to Z-up, including node transforms. OBJ and glTF export use the original asset origin. Export to a new path with the desired extension.

The importer supports static triangle meshes and material slots. Skinning, animation, compressed primitives and morph targets are unsupported. The material editor stores factors, texture references and alpha settings. Local images can be previewed in the editor. The world shades diffuse, normal, roughness and metallic textures with alpha settings. PNG and JPEG images embedded in glTF and GLB are retained in project data. Imported external textures use absolute paths. glTF export embeds available absolute PNG and JPEG paths. Packed metallic/roughness maps are supported when both slots reference the same image. Complete shader graphs are unsupported. OBJ export writes an MTL companion. glTF export writes a BIN companion.

## Archetypes and interiors

Create an archetype using a resolved model path from the project or catalog. Edit its bounds, sphere, LOD distance, flags and collision reference, then apply. Place instances from the archetype editor. Flags are stored as project metadata. They do not imply verified game behavior.

Create an interior in the Interior editor. Apply room and portal drafts before using the viewport handles. Choose a room or portal and use the corresponding viewport edit button. Portal placement intersects the interior's local XY plane. Drag the cyan handles to adjust bounds or vertices, with the snap setting in meters. Front and back room assignments remain editable in the portal draft. Place an archetype in a chosen room, assign its entity set in the inspector, and use isolation to preview a room. Project collision objects can be associated with a room. Moving a room through the interior editor moves its associated entities and standalone collisions.

## Interchange

The version 3 .lwproj JSON document is the structured interchange. Its optional assets, archetypes and interiors arrays extend existing project files. Matrices are row-major 3x4 affine matrices acting on column vectors. Coordinates are Z-up. Asset vertices contain XYZ, normal XYZ and UV in that order. Collision transforms are owner-local when an owner is present, otherwise world-space. Room transforms are interior-local. Portal vertices are interior-local.

The shared tools/dcc/lw_exchange.py validates basic structure and provides affine conversion helpers. Keep the bridge scripts beside it. In 3ds Max, run max_bridge.py through the Python host and call show_panel(). Choose the source project, import it, and export to a new project file. The panel can queue a selected original mesh. Blender provides a Leonida sidebar panel with import, export and selected mesh operators. Register blender_bridge.py in the Blender Python console using runpy.run_path with the script path and call its register() function. Both bridges transfer mesh geometry, UVs, transforms and project metadata. Blender maps supported Principled shader image connections back to project texture references. Max Physical Materials support diffuse, normal, roughness and metallic bitmap references. Collision topology changes with existing surface IDs require reassignment. Max uses system units converted to meters. Modified instances sharing an asset must have matching mesh edits.

## Verification

The original two-room fixture passed in Blender 4.2.3 and the 3ds Max 2024 batch host. Run Blender with `--background --factory-startup --python-exit-code 1 --python tools/dcc/test_phase17_blender.py`. Run 3dsmaxbatch.exe with `tools/dcc/test_max_host.ms` after updating the script's absolute path if the checkout moves. Inspect the newest `lw-max-test-*/result.txt` under the Windows temporary directory for the assertion result. The test requires an empty Max scene.

The Windows Release build and both CTest targets passed. Regression coverage includes material round trips and a 5,000-entity project save, reopen, validation and undo/redo. A live world smoke run rendered the synthetic project. File and embedded texture shading were checked in the live world viewport. The Max panel was opened and used to import and export the original two-room fixture, and the output was checked. The Blender sidebar registration and texture reference round trip passed the background test. Live viewport tests verified room resizing, portal vertex movement and portal placement.

## Resource support

LWResource is an editor-owned container for original model assets. Version 1 uses a little-endian header containing LWRS, version, type, payload length and CRC32, followed by UTF-8 asset JSON. The reader validates the header, checksum and geometry. This format is not a native game resource.

Existing native readers remain read-only. No game archive writer or validated native game resource serializer is available. Game resource formats require independently verified layouts and authorized round-trip fixtures before export can be enabled. Never write to original archives.

## Performance

Project model decoding runs in a bounded background queue. Project mesh packing and GPU buffer creation run on one bounded worker. The viewport publishes completed meshes on the render thread. Project texture uploads are split into chunks of at most 512 KiB per frame after background decoding. GPU copies are submitted through the renderer queue. A 256 MiB estimated GPU budget bounds resident project assets. Unused assets are retired after they leave project history. Project → Project performance shows CPU, RAM, GPU memory and frame timing. Project texture allocation and chunked texture updates still use the render thread. Mesh copies use the existing graphics queue, without a dedicated copy queue.

The latest synthetic 5,001-entity live smoke run measured 35.8 FPS, 27.1 ms world CPU time, 1,771 draws, 2.47 GiB working set and 1.40 GiB local GPU memory at one camera position. See phase17-stress-final.csv. This includes the loaded world and is not a comprehensive benchmark. The performance panel reports peak process GPU engine utilization when Windows exposes its counters. Additional camera positions and sustained GPU utilization remain to be measured.

## Recovery and reports

Saving over a valid project creates a timestamped backup beside it. Recovery snapshots are written every 60 seconds while the world is open under LocalAppData/LeonidaWalker/recovery. Open a snapshot explicitly from the World project editor. In Project Explorer, run Validate and export the report to a new text file. Original game archives remain read-only.

See [Native resource audit](NATIVE_RESOURCE_AUDIT.md) for the existing reader scope.
