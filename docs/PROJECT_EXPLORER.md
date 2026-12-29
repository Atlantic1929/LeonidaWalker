# Project Explorer

Development by suvyy.

## Scope

The World sidebar's Project tab inspects the current nondestructive project. Expand Entities to see parent/child relationships and attached collision objects. Models, interior references and collision references expose the entities that use each resource. Standalone collisions appear under Collisions. Select an item to inspect its transform and associations. The inspector can select entities or collisions in the viewport. Undo and redo use the existing project history.

Validate checks project references, source identities, hierarchy cycles, transforms, collision ownership and mesh indices. Results are a snapshot. Run validation again after editing. Validation of unresolved models depends on the loaded world and does not verify archive contents.

## Architecture and next dependency

The CodeWalker [project explorer](https://github.com/dexyfex/CodeWalker/tree/master/CodeWalker/Project) informed the separation of resource navigation, properties and project editing. Its GTA V formats and UI implementation were not imported. The explorer indexes this fork's version 3 project data without changing its serialization.

Project archetypes and interiors are now editable. Model assets can be imported into the project. See WORLD_DEVELOPMENT.md for the workflow and limitations. Native archive writing remains unsupported and original archives remain read-only.

## Navigation

Use Explorer for the resource tree and properties. Drag the divider to resize the inspector. Use Editors for model assets, archetypes and interiors. Resource inspector buttons open the corresponding editor. Focus selected moves the camera to an entity or collision. Browse selects a local model file for import.
