# Changelog

## Unreleased — Phase 1 world editor

Development by suvyy, built on LeonidaWalker.

- Added a separate world project layer with transform overrides, duplicates, catalog placement, hiding and removal.
- Added viewport selection, selection bounds, XYZ transform handles and an editable transform inspector.
- Added project undo and redo and versioned .lwproj files.
- Project overrides remain in memory while models stream out and back in. Rebinding checks source model and transform signatures when the world reloads.
- Game archives and the original world index are never written by the editor.

Native map export, custom model import, archetypes, collision and interior editing remain future work.
