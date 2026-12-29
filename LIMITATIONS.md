# Known limitations

Development by suvyy.

1. **Native export** — Original archives remain read-only. LWResource and LWRS are editor-owned formats. Native game serialization and compatibility are unverified and export is disabled.
2. **Resource graph** — Indexes project resources and references. It does not yet scan all native archives or resolve every native dependency and unknown field.
3. **Map collections** — Streaming margins are visualization settings. They do not change native streaming behavior.
4. **Interior previews** — Room lights affect nearby project materials. They do not reproduce the full native lighting system. Containment and visibility checks are geometric warnings.
5. **Performance** — The full-world 5,001-entity samples measured about 28–30 FPS. The isolated synthetic room reached about 128 FPS with native world geometry and grass excluded. Complex authored interiors need further profiling.
6. **Models and materials** — Static triangle meshes and supported material slots are available. Animation, skinning, morph targets and complete shader graphs remain unsupported.
7. **Resource descriptions** — Other descriptions can be imported for inspection and re-export. Archetype descriptions can create project archetypes. Descriptions do not contain model geometry.
8. **Uploads** — Project uploads are paced and bounded. Some publishing and texture work remains on the viewport thread.

See [ROADMAP.md](ROADMAP.md) for planned work and [CHANGELOG.md](CHANGELOG.md) for history.
