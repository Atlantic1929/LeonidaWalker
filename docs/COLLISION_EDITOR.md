# Collision inspector and editor

Developed by suvyy on the LeonidaWalker development branch. CodeWalker is a reference for the editing workflow.

## Start

Load the full world with **World → Load** (Tile set to `all`). Expand **World project editor**, then **Collision inspector**.

- Choose **Add box** to create an original box ahead of the camera, or enter an original Wavefront OBJ path and choose **Import OBJ**.
- Choose **Overlay** to show native static bounds as shaded, colored faces and project collisions as wireframes. **Collision only** hides the world image. **Off** restores world selection. Keep **Show native world bounds** enabled. The first index scan can take about a minute. The index is cached locally. Increase the native collision range or fly closer to the ground if no bounds appear. Click a native face to inspect its path and copy it into the project for editing.
- Edit the name, project material ID, visibility, position, rotation and scale. The inspector displays the updated world-space bounds. Expand **Vertex editor** or **Triangle editor** to edit the mesh.
- To attach a collision, first set the display to Off and select a world entity. Select the collision in the list and choose **Attach to selected entity**. Its transform is stored relative to the entity and follows subsequent entity edits. **Detach** preserves its world transform.
- Duplicate or remove collisions with the inspector. Use the project Undo and Redo buttons for edits.
- Save to a new `.lwproj` file and reopen it with the matching world loaded. Collision geometry and associations are stored in version 3 projects. Versions 1 and 2 remain readable.

## Supported inputs and limits

OBJ import reads positions and polygon faces, including negative indices. Faces are triangulated as a fan, so triangulate concave faces in your modeling application first. Material libraries and textures are not loaded. The material ID is project metadata.

An explicit archive resource path can be read using the existing collision decoder for supported type 6 resources or type 3 holders. The decoder flattens supported mesh and box geometry. Other primitives and native material assignments are not preserved. Archive paths must refer to authorized local resources. Static bounds are discovered automatically by their world-space bounds. Embedded entity collision and interior collision are not automatically placed.

Project collision geometry is independent of the game archives. Attached edits follow project entities across world streaming. The viewport overlay limits drawing to 30,000 triangles per frame, while picking checks the full mesh after a bounds test. Collision-only mode hides the rendered image while the world renderer continues running.

Native resource export, collision physics simulation, and automatic embedded collision association remain future work. The overlay uses projected faces without a depth buffer and has a 20,000-face drawing limit. Colors distinguish resources and do not represent native materials. Up to 48 nearby resources are loaded at once. No game archive is modified.

The static resource layout was cross-checked against [GTA VI static bounds research](https://github.com/letilav0/VISE/blob/main/docs/re/map-entities-and-collision.md). CodeWalker provided the workflow reference.
