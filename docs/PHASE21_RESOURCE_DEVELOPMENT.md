# Phase 21 — Resource development

Development by suvyy.

## Workflow

1. Open World → Project → Explorer → Resource graph. Search by name, hexadecimal or decimal hash, or resource type. Select a result to inspect dependencies and reverse references.
2. Project-owned models, archetypes and interiors can open their editors. Known loaded model paths and project collision geometry can open in the Model viewer.
3. Create map collections and move selected project entities into them. Show map extents to display content bounds and the configurable streaming margin. These are editor visualization settings and do not modify native streaming.
4. Inspect parent and LOD child links in the entity inspector. Validate reports duplicate placements, missing project references, invalid map membership, disconnected rooms and containment warnings.
5. In the interior editor, show portal normals and room adjacency. Select a placement room and entity set for isolation previews. Edit the room light in the interior draft, apply it, then enable Preview room light. The point light is centered on the room origin and affects nearby project materials.
6. Export or import .lwdesc descriptions for inspection. Archetype descriptions can create a new project archetype. Unknown description fields are retained when re-exporting the document. Other descriptions are inspection documents and do not recreate geometry.
7. Validate .lwresource checks the editor-owned LWRS v1 container, checksum, length and asset bounds. Reports can be exported from the project validation panel.

## Architecture and boundaries

The resource graph indexes project assets and references. External references remain explicitly unresolved until supported by the existing loaded model catalog. It does not scan every archive or infer undocumented native properties. Name hashes use the case-insensitive Jenkins one-at-a-time hash of the basename without its extension, with explicit #xxxxxxxx names preserved.

Project version 3 accepts optional map collections and room light fields. Older files default to no maps and disabled room lights. Undo and redo include map collections. Original archives remain read-only.

The CodeWalker reference was reviewed for its map and MLO editing workflows, including EditYmapPanel and EditYtypMloPortalPanel. The implementation uses LeonidaWalker's own data model and UI. Native reader observations are recorded in NATIVE_RESOURCE_AUDIT.md. Unknown native fields remain unverified. LWRS is an editor-owned format and does not establish game compatibility. Native export remains disabled.

## Performance and validation

The viewport caches project entity bounds and transforms and recomputes changed entries after edits. Model updates invalidate affected cached inputs. Source suppression is cached with the project revision. Native world scanning, vegetation, sorting and GPU submission remain significant costs.

The 5,001-entity synthetic stress fixture was run at two camera positions. See phase21-street.csv and phase21-aerial.csv for final run measurements. The stage profiles were collected separately with TTPF_PERF enabled before the isolation optimization and include profiler overhead. These samples are not a guarantee of 60 FPS. The dense isolated synthetic room run is recorded in phase21-dense-isolated.csv. Isolation skips native world geometry and grass. The fixture uses repeated box meshes on a grid and is not a substitute for a dense authored interior or a hardware-wide benchmark.

Windows Release and CTest cover project persistence, graph search, map undo/redo, description preservation, resource validation, room lights and containment. The live viewport smoke test enables synthetic map extents, portal normals and a room light. Native archive writing is unavailable.
