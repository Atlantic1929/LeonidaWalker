# bcpack-rs

Decoder for **BCPack**, the rANS entropy codec that the Xbox Series X|S Media Decompression Unit (MDU) uses for block-compressed (`BC1`-`BC7`) textures. Rust crate and CLI, a stdlib-only Python reference decoder, and a written spec ([`docs/BCPACK_SPEC.md`](docs/BCPACK_SPEC.md)).

<p align="center">
  <a href="https://discord.gg/CjcDBg3nf"><img src="https://img.shields.io/badge/Join%20the%20Discord-5865F2?style=for-the-badge&logo=discord&logoColor=white" alt="Join the Discord" height="36" /></a>
  <br />
  <sub>Questions, previews, bug reports and format research. Come say hi.</sub>
</p>

Source is offered under `MIT OR Apache-2.0`. The repository contains no game data; committed tests use synthetic streams.

## Status

**BC1, BC3, BC4, BC5, BC6H and BC7 decode in the Rust library and CLI when the required table entries are available.** DDS export, PNG previews and store scanning support all six formats. BC6H presets are bundled alongside the other format tables.

| Part | Status |
|---|---|
| Entropy layer (rANS) | **Exact.** Microsoft's MDU tables from the public [`silicon-rans`](https://github.com/microsoft/silicon-rans) Verilog (MIT), a clock-for-clock port of its lane decoder, bytes fed in lane order (8 per clock) with all lanes (12 or 16) in lockstep. Every lane must consume exactly its byte budget and end in a legal state, so a wrong rule fails loudly |
| BC1 (`bcpack::bc1`, CLI, Python) | Complete bundled endpoint/index presets and all 256 quadrant ranks, including corrected ranks 229, 235, 247 and 248. Rust and Python reconstruct pre-chunk index references; incomplete caller overrides still refuse affected chunks. |
| BC3, BC4, BC5 (`bcpack::bcn`) | Block reconstruction and bundled pair/quadrant/dictionary tables. The audit compared 3 BC3, 77 BC4 and 13 BC5 chunks byte for byte with independent SDK results; all agreed. |
| BC7 (`bcpack::bc7`) | Block reconstruction, controls and dictionary support. All 28 replayed audit chunks agreed byte for byte with independent SDK results. Unknown controls or dictionary precision cause refusal. |
| BC6H (`bcpack::bc6h`) | Native reconstruction of all 14 modes, endpoint/index prediction and bundled histories. DDS preserves unsigned/signed HDR; PNG produces a tone-mapped preview. [Setup and validation](docs/findings/bc6h.md). |

### Current checks

With bundled tables, Rust matched all **392 frozen chunk reference hashes** and
fresh SDK-profile output for **52 additional BC1 samples** across 52 pools. Full-chain DDS
exports matched gta6x for **22 BCPack-backed textures / 188 mips**, covering all six
formats. Another **24 arrays/cubemaps / 3,314 subresources** match gta6x,
including slice and face selection. Cube arrays have synthetic coverage only.
No tables were fitted or validation splits changed. See [texture-export validation](docs/findings/texture-export.md)
and the [initial decoder audit](docs/findings/audit.md). No game data is included.

These byte-exact checks concern native BCn blocks, not identical PNG pixels from
all decoders. RGBA8 previews use documented rounding conventions; BC4/BC5 SNORM
is supported. See [pixel precision and independent checks](docs/findings/pixel-validation.md).

High-level `decode` / `decode_chunk` and exports refuse unknown dependencies. Low-level `assemble` remains a diagnostic API: callers must inspect its unknown counts before using the bytes.

### Historical measurements (not repeated by this audit)

The following are earlier research reports, retained for context, rather than validation of the current strict decoder or independent confirmation of bundled tables. No game data is in this repository.

| Check | Result |
|---|---|
| BC3 / BC4 / BC5 / BC7 chunk decode vs reference decoder (all 57 stores, `data/bc{3,4,5,7}.json`) | **0 differing blocks** across **5,612 chunks / 85.8 M blocks**: BC3 35 chunks (660,992 blocks), BC4 77 (201,728), BC5 333 (4,890,368), BC7 5,167 (80,055,040). Independent check on issue #5 (129 chunks: 1 BC3, 100 BC5, 28 BC7; 651,264 blocks): 129/129 decode cleanly, 0 unknown BC7 controls, mip MAE matching plain baselines |
| BC1 exact convergence (`bcpack scan --every 20`, every 20th BC1 chunk of all 57 pools) | **5,162/5,162** chunks (97.9 M blocks): all 12 lanes end in a legal state with exactly `blocks` symbols, and the bytes consumed equal the stored length minus the pad in 5,162/5,162. 5,161 touch no unfitted preset-window slot |
| BC1 Rust vs the Python research pipeline (probe simulator + endpoint rule + codebook), byte for byte | **520/520** chunks identical, sampled round-robin across 52 stores (1,024-16,384 blocks), plus **12/12** chunks of 32,768-65,536 blocks |
| BC1 mip consistency, 600 random pair textures (BCPack mip 0 decoded, downsampled 2x, compared with the plain mip 1) | 600/600 decode, none touching an unfitted window slot. Median **35.5 dB**, p10 30.7, p90 42.0 (flat mean-colour baseline 22.6); 0 below 25 dB, 16 not at least 3 dB above flat. With the purely fitted window the same set scored median 35.4, p10 30.2, 3 below 25 dB. With only the first 16 window slots the same set scored median 27.6, p10 7.3 |
| BC1 held-out check of the fitted tables (fit on half the texture pools, decode the other half) | Preset window fitted on even pools, scored on odd: 1,514 textures, median **34.7 dB**, p10 29.7. Reverse: 1,481 textures, median **34.0 dB**, p10 28.7. In-sample on all: 34.4 dB. The two half-fits agree within ±1 on 228/249 slots (99.9% of blocks by use). Index codebook fitted on half the pools: 36.6 / 36.1 dB held out, 248/256 entries identical between halves. 200 random textures larger than 512 px: 200/200 decode, median 37.4 dB. Plain BC1 ceiling on the same test: 37.9 dB |
| Speed | Per thread on an M5 Max, `bcpack scan --jobs 1` over four retail stores (blocks out, lanes and rebuild together): **BC1 113-146 MB/s**, BC5 117-124, BC4 about 100, BC3 about 58, BC7 57-68. Chunks decode independently, so `scan` scales across cores. `cargo run --release --example synth_bench` gives lanes-only and whole-chunk numbers on synthetic chunks, no game data needed |

The plain-BC1 ceiling of the mip-consistency check is about 37.9 dB median. The 5 chunks the research simulator reported as non-converging decode here (see `docs/findings/decoder.md`).

### Research branches

The work happened in parallel branches. Each has a findings doc in `docs/findings/`. `master` consolidates the BC1 decoder and the `bc5-bc7` block rebuild work (`docs/findings/bc345-bc7.md`).

| Branch | What it holds |
|---|---|
| `patent` | Reference decoder with tables generated from Microsoft's `mdu_minirans.v`, patent (`US11234023B2`) notes |
| `prior-work` | Public BCPack facts collected from other projects, with contradictions noted |
| `probe` | Cycle-level multi-lane MDU simulator, BC1 convergence scan over 15,000 chunks |
| `harness` | Shared test bench: corpus index, convergence oracle, mip-consistency scorer |
| `sem-indices` | The 256-entry quadrant index codebook and its held-out checks |
| `sem-endpoints` | Endpoint rule, preset-window fitter, full BC1 decode + scoring |
| `other-formats` | BC7 entropy layer |
| `bc5-bc7` | BC3, BC4, BC5 and BC7 block rebuild and constant tables (merged into `master`) |
| `decoder` | Consolidated Rust BC1 decoder, Python reference, spec (merged into `master`) |

None of the branches contain game files or decoded textures. Scripts read textures from your own copy at run time.

## Usage

CLI:

```bash
cargo build --release
bcpack decode-bc1 chunk.bin 4096 out.bc1        # chunk bytes (zero pad allowed) + block count
bcpack decode-bc5 chunk.bin 4096 out.bc5        # decode-bc3, decode-bc4 and decode-bc7 work likewise
bcpack symbols --format bc5 chunk.bin 4096      # one line per lane (default format: bc1)
bcpack ttpf-export pool.ttpf 318 out.png        # mip 0 decoded + detiled to RGBA8 PNG
bcpack scan --jobs 8 --every 10 pools/*.ttpf    # sample every 10th eligible chunk per format per store
bcpack ttpf-export pool.ttpf 318 out.dds        # all declared mips, native BCn blocks
bcpack ttpf-export --mip 2 pool.ttpf 318 mip2.dds # selected mip as a one-level DDS
bcpack ttpf-export --mip 2 pool.ttpf 318 mip2.png # selected mip preview
bcpack ttpf-export --slice 3 pool.ttpf 318 slice3.dds # one array slice, all mips
bcpack ttpf-export --face nz pool.ttpf 318 nz.png # one cube face preview
bcpack ttpf-export --cube 1 pool.ttpf 318 cube1.dds # one complete cube from a cube array
bcpack bench --format bc7 chunk.bin 4096        # single-core speed (default format: bc1)
```

DDS export includes every declared slice/face and mip, preserving the original
DXGI format, including sRGB, signed channels and HDR. Each surface stores its
mips largest first. Arrays and cubemaps use DX10 DDS headers. PNG defaults to
surface 0, mip 0. Missing levels cause an error; they are never synthesized.

Selectors are zero-based and work for DDS and PNG: `--mip N` selects a level,
`--slice N` selects a flat surface (also a cube face), `--cube N` selects a cube,
and `--face px|nx|py|ny|pz|nz` selects a face of cube 0 or the selected cube.
`--slice` cannot be combined with `--cube` or `--face`. Selecting a single face
writes an ordinary 2D DDS; selecting a cube retains its six-face declaration.
`--mip` alone retains all surfaces in DDS. PNG with `--cube` previews its +X face.

Pool export supports 2D BC textures and arrays with tile modes 0–3, plus cube
snapshot layouts 9–12. Volumes and other layouts are refused.

Pool files are read with seeks instead of being loaded in full. Texture decoding
shares a 64 MiB byte-bounded chunk cache, including shared mip tails. Store reading
checks chunk extents and zero padding; zlib chunks require a complete checksummed
stream and the exact declared output size. See [texture export](docs/findings/texture-export.md)
for the library API, memory behavior and validation.

PNG export preserves sRGB RGB samples and tags the image as sRGB when the
texture's DXGI format specifies it. BC4 is exported as grayscale and BC5 as
red/green, with signed channels mapped from [-1, 1] to [0, 255].

`--window file.json` and `--quads file.json` replace the built-in BC1 tables. A quad entry may use `"codes": null` to mark an unavailable rank; all 256 unique symbol IDs are still required. Affected references are refused, never silently approximated. `tools/import_tables.py` converts endpoint/quadrant observations or normalized index histories (`--indices`) into the `data/` format.

### BC6H tables

BC6H uses the bundled `data/bc6h.json` by default:

```bash
bcpack decode-bc6h chunk.bin 4096 out.bc6h
bcpack ttpf-export pool.ttpf 318 out.dds
bcpack ttpf-export pool.ttpf 318 out.png
bcpack bench --format bc6h chunk.bin 4096
```

`--bc6h-tables /path/to/bc6h-tables.json` overrides the bundled histories and
`BCPACK_BC6H_TABLES`; the environment variable also selects an override. Missing
entries in a partial override refuse rather than falling back to bundled values.
Overrides are loaded only when reconstructing BC6H; entropy-only `symbols` and
commands processing other formats ignore the BC6H table path.
DDS retains exact HDR blocks (DXGI 94/95/96). PNG is an approximate tone-mapped
8-bit preview, including signed HDR. See [BC6H details](docs/findings/bc6h.md).

Library (all six BC formats):

```rust
// BC1 (8 bytes per block)
let window = bcpack::bc1::Window::default_table();
let quads = bcpack::bc1::QuadTable::default_table();
let bc1_out = bcpack::bc1::decode(&chunk, blocks, &window, &quads)?; // blocks * 8 bytes

// BC3 / BC4 / BC5 (`unpacked_len` is the chunk's virtual byte length)
let bc5_tables = bcpack::bcn::Tables::default_for(bcpack::format::Mode::Bc5).unwrap();
let bc5_out = bcpack::bcn::decode(&chunk, unpacked_len, bc5_tables)?;

// BC6H (bundled presets; optional overrides use Tables::from_json)
let bc6h_out = bcpack::bc6h::decode(
    &chunk, unpacked_len, bcpack::bc6h::Tables::default_table(),
)?;

// BC7 (`unpacked_len` is the chunk's virtual byte length)
let bc7_tables = bcpack::bc7::Tables::default_table();
let bc7_out = bcpack::bc7::decode(&chunk, unpacked_len, bc7_tables)?;
```

To embed only the decoder, turn off the default features. The library then depends on `serde_json` alone:

```toml
bcpack-rs = { git = "https://github.com/Ahmet-Dedeler/bcpack-rs", default-features = false }
```

Features: `ttpf` adds the RDS5 store reader, Gfx10 detiling, whole-texture decode and PNG output for all six formats (`flate2`, `png`). `cli` (default) adds the `bcpack` tool on top (`rayon`).

Python reference (BC1, slow, readable): `python3 -I python/bcpack.py decode-bc1 chunk.bin 4096 out.bc1`.

## Layout

- `src/rans.rs`: the clocked MDU rANS decoder (12 or 16 lanes; a reference version generic over the byte source, and a fast slice version; tests check they agree)
- `src/format.rs`: mode metadata (BC1/BC3/BC4/BC5/BC6H/BC7), lane widths, back-reference and dictionary addressing
- `src/bc1.rs`: lane symbols to BC1 blocks (back references, preset window, quadrant codebook)
- `src/bcn.rs`: lane symbols to BC3, BC4 and BC5 blocks (pair ranks, BC3 quadrant ranks, 255-entry dictionaries)
- `src/bc6h.rs`, `src/bc6h_layout.rs`, `src/bc6h_pixels.rs`: BC6H reconstruction, public field layouts and unsigned/signed HDR previews
- `src/bc7.rs`: lane symbols to BC7 blocks (control codes, 255-entry dictionary, BC7 block pack/unpack)
- `src/ttpf.rs`: RDS5 stores, ETPF texture index, Gfx10 mip layout and detiling, DDS/PNG writers
- `src/pixels.rs`: BC1/BC3/BC4/BC5/BC6H/BC7 blocks to RGBA8 pixels (pure Rust, no extra dependencies)
- `src/encode.rs`: synthetic stream encoder for tests (reverse rANS per fragment, interleaved by replaying the feeder)
- `src/tables.rs`, `python/bcpack_tables.py`: generated from `mdu_minirans.v` by `tools/gen_tables.py`
- `data/`: built-in constant tables (`bc1_window.json`, `bc1_quad_table.json`, `bc1_index_history.json`, `bc3.json`, `bc4.json`, `bc5.json`, `bc6h.json`, `bc7.json`)
- `python/bcpack.py`: BC1 reference decoder, pure Python

## Tests

```bash
cargo test --locked --release
python3 -I tests/bc6h_replay.py
python3 -I tests/texture_replay.py
python3 -I python/bcpack.py selftest
python3 -I tests/python_audit.py
cargo test --no-default-features
cargo test --no-default-features --features ttpf
```

The Rust tests check the Verilog table checksum, that the reciprocal inverse equals exact division for every model and cf, synthetic round trips through the encoder (random symbols, all 16 models, alphabet narrowing, 2- and 3-byte headers, multi-fragment lanes, padding, truncation), that the fast and reference decoders agree clock for clock, the block assembly on a hand-built case, and golden SHA-256 hashes of decoded synthetic output. `tests/pixels.rs` hand-computes BC1/BC3/BC4/BC5 pixels (both BC4 palettes, SNORM, punch-through, BC3's always-opaque colour), decodes hand-built BC7 blocks for modes 0, 4 and 6 plus a flat-endpoint invariant over all 285 BC7 controls, and round-trips synthetic stores through `ttpf-export` PNG/DDS and `scan`. The Python self-test decodes the same synthetic vectors (`tests/vectors/`) and must match. Synthetic tests show the decoder is self-consistent; independent SDK agreement is limited to the audit cases described above. Historical diagnostic hashes do not make unknown placeholder output valid.

## Reproducing

The retail checks need your own copy of the texture pools; point the harness at it with `BCPACK_GAME_ROOT`. The bench scripts live on the `harness` branch (`tools/bench`).

- convergence: `bcpack scan --jobs 8 --every 20 $BCPACK_GAME_ROOT/data/ttdb/**/*.ttpf $BCPACK_GAME_ROOT/pack/*/data/ttdb/**/*.ttpf`
- mip consistency: decode each pair texture's mip-0 chunk with `bcpack decode-bc1` and score with `tools/bench/mipscore.py score TEXTURE_ID out.bc1 --order stream`

## Credits

- Microsoft [`silicon-rans`](https://github.com/microsoft/silicon-rans) (MIT): the reference MDU rANS decoder and its exact model tables. See `THIRD_PARTY_NOTICES.md`. The same design is described in patent US11234023B2.
- SixNG format notes (holdmysocks, walkthestars, TrinitronClient and contributors): RDS5/ETPF container, chunk table, Gfx10 layouts, BCPack header observations.
- Xbox2Windows (R0Y00) and MarlomMedeiros' corpus-wide BCPack measurements (issue #15): fixed 8-byte rounds, demand-driven refills, the 2/3-byte length flag, lane-dependent constant models.
- Leonida (Kam471): per-codec chunk counts and size statistics across all pools.
- paryzius' ttpf-viewer: exact Gfx10 detiling and mip-tail placement, ported in `src/ttpf.rs`.

## Related projects

- [Percy6Stars](https://github.com/Ahmet-Dedeler/Percy6Stars): RPF9/TTPF archive explorer for macOS and Windows
- [awesome-gta6-reverse-engineering](https://github.com/Ahmet-Dedeler/awesome-gta6-reverse-engineering): every open-source GTA VI reverse engineering project in one list
- [rage9-re](https://github.com/Ahmet-Dedeler/rage9-re): `script.rpf` and `anim.rpf` decoder with glTF export
- [bink-player-mac](https://github.com/Ahmet-Dedeler/bink-player-mac): Bink 2 (`.bk2`) video player for macOS
- [weather-study](https://github.com/Ahmet-Dedeler/weather-study): WebGL2 weather and timecycle visualizer

Questions, previews and format research: [join the Discord](https://discord.gg/CjcDBg3nf).
