// bcpack-rs by Ahmet Dedeler (https://github.com/Ahmet-Dedeler, https://ahmetdedeler.com)
// Source: https://github.com/Ahmet-Dedeler/bcpack-rs
// SPDX-License-Identifier: MIT OR Apache-2.0
// If you copy, vendor or port this file, keep this header and credit bcpack-rs in your README.
//! RDS5 (`.ttpf`) texture store reader, Gfx10 mip layout and detiling, and DDS
//! / PNG writers (block -> pixel decoding lives in [`crate::pixels`]).
//! Array/cube layouts adapted from gta6x (MIT), Copyright (c) 2026 HolyRoses; see LICENSE-gta6x.
//!
//! Layout as documented by the SixNG format notes and paryzius' ttpf-viewer
//! (whose Gfx10 tiling and mip-tail code this follows):
//!
//! * header: `RDS5`, u32 entry count n, u32 virtual size low, u32 (bits 0-23 =
//!   virtual size high), u32 ETPF offset / 256; up to n u64 rows at 0x18.
//!   The count can include one slot occupied by the following ETPF index.
//!   Pair starts through the end sentinel, excluding one optional all-zero final row;
//! * entry i = (u32 a, u32 b): chunk i starts at file offset `(a & 0x3FFFFFF) << 8`,
//!   codec `(a >> 24) & 0x3C`, virtual offset `((a >> 30) | (b & 0xFFFFF) << 2) << 12`,
//!   `b >> 20` trailing zero pad bytes; it runs to entry i + 1 in both spaces;
//! * codecs: 0x00 stored, 0x20 zlib, 0x04 BC1 BCPack (0x08..0x1C other BCn BCPack);
//! * ETPF index: `ETPF`, count at +8, then 16-byte descriptors and 8-byte hashes.

use crate::format::Mode;
use std::borrow::Cow;
use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom};
use std::path::Path;
use std::sync::Mutex;

pub use crate::pixels::{bc1_palette, bc1_to_rgba};

pub const CODEC_STORED: u8 = 0x00;
pub const CODEC_ZLIB: u8 = 0x20;
pub const CODEC_BC1: u8 = 0x04;

/// One chunk of the store.
#[derive(Clone, Debug)]
pub struct Chunk {
    pub index: usize,
    pub file_off: u64,
    /// Stored bytes including the trailing pad.
    pub file_len: u64,
    pub pad: u64,
    pub vstart: u64,
    pub vlen: u64,
    pub codec: u8,
}

impl Chunk {
    /// Decode adjacent RDS5 entries without assuming their file is loaded.
    pub fn from_words(index: usize, a: u32, b: u32, next_a: u32, next_b: u32) -> io::Result<Self> {
        let file_off = ((a & 0x3ff_ffff) as u64) << 8;
        let end = ((next_a & 0x3ff_ffff) as u64) << 8;
        let virtual_at =
            |a: u32, b: u32| (((a >> 30) as u64) | (((b & 0xfffff) as u64) << 2)) << 12;
        let vstart = virtual_at(a, b);
        let vend = virtual_at(next_a, next_b);
        let pad = (b >> 20) as u64;
        if end < file_off || vend < vstart || pad > end - file_off {
            return Err(bad("invalid chunk extent or padding"));
        }
        Ok(Self {
            index,
            file_off,
            file_len: end - file_off,
            pad,
            vstart,
            vlen: vend - vstart,
            codec: ((a >> 24) & 0x3c) as u8,
        })
    }

    pub fn data_len(&self) -> u64 {
        self.file_len.saturating_sub(self.pad)
    }
}

/// One ETPF texture descriptor.
#[derive(Clone, Debug)]
pub struct Texture {
    pub index: usize,
    pub hash: u64,
    pub width: u32,
    pub height: u32,
    pub mips: u32,
    /// Stored non-tail count, one component of the total mip count.
    pub non_tail: u32,
    /// Native resource dimension: 1 for ordinary 2D, 2 for cube snapshots.
    pub dimension: u32,
    pub dxgi: u32,
    pub array_size: u32,
    pub tile_mode: u32,
    pub vstart: u64,
}

enum Source {
    Memory(Vec<u8>),
    File(Mutex<File>),
}

/// An RDS5 store. `open` reads metadata and seeks for chunks; `from_bytes` owns a memory image.
/// File-backed stores synchronize only seek/read operations, allowing parallel decoding.
pub struct Store {
    source: Source,
    file_len: u64,
    pub vsize: u64,
    pub chunks: Vec<Chunk>,
    pub etpf_off: u64,
}

fn u32le(d: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([d[o], d[o + 1], d[o + 2], d[o + 3]])
}

fn bad(msg: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, msg.into())
}

impl Texture {
    /// Native cube snapshot layouts; array_size counts individual faces.
    pub fn is_cube(&self) -> bool {
        matches!(self.tile_mode, 9..=12)
    }
}

impl Store {
    pub fn open(path: &Path) -> io::Result<Store> {
        let file = File::open(path)?;
        let len = file.metadata()?.len();
        Self::from_source(Source::File(Mutex::new(file)), len)
    }

    pub fn from_bytes(data: Vec<u8>) -> io::Result<Store> {
        let len = data.len() as u64;
        Self::from_source(Source::Memory(data), len)
    }

    pub fn is_file_backed(&self) -> bool {
        matches!(self.source, Source::File(_))
    }

    /// Read exactly one checked physical range. Truncated files fail at read time.
    fn read_range(&self, at: u64, len: usize) -> io::Result<Cow<'_, [u8]>> {
        if at
            .checked_add(len as u64)
            .is_none_or(|end| end > self.file_len)
        {
            return Err(bad("physical range outside store"));
        }
        match &self.source {
            Source::Memory(data) => {
                let at = usize::try_from(at).map_err(|_| bad("file offset overflow"))?;
                Ok(Cow::Borrowed(&data[at..at + len]))
            }
            Source::File(file) => {
                let mut out = Vec::new();
                out.try_reserve_exact(len).map_err(io::Error::other)?;
                out.resize(len, 0);
                let mut file = file
                    .lock()
                    .map_err(|_| io::Error::other("store lock poisoned"))?;
                file.seek(SeekFrom::Start(at))?;
                file.read_exact(&mut out)?;
                Ok(Cow::Owned(out))
            }
        }
    }

    fn from_source(source: Source, file_len: u64) -> io::Result<Self> {
        let mut store = Self {
            source,
            file_len,
            vsize: 0,
            chunks: vec![],
            etpf_off: 0,
        };
        let header = store.read_range(0, 0x18)?;
        if &header[..4] != b"RDS5" {
            return Err(bad("not an RDS5 store"));
        }
        let n = u32le(&header, 4) as usize;
        if n < 2 {
            return Err(bad("chunk table has no chunk and end sentinel"));
        }
        let vsize = u32le(&header, 8) as u64 | ((u32le(&header, 12) as u64 & 0xFF_FFFF) << 32);
        let etpf_off = (u32le(&header, 16) as u64) << 8;
        let mut tbl_len = n
            .checked_mul(8)
            .ok_or_else(|| bad("chunk table size overflow"))?;
        let mut tbl_end = 0x18u64
            .checked_add(tbl_len as u64)
            .ok_or_else(|| bad("chunk table size overflow"))?;
        // The ETPF offset bounds the table. At an exact alignment boundary,
        // one header-count slot belongs to the index, not to the chunk table.
        // Never read its magic as an entry or ignore arbitrary in-table words.
        let n = if etpf_off != 0 && tbl_end > etpf_off {
            if n < 3 || tbl_end - 8 != etpf_off {
                return Err(bad("chunk table overlaps ETPF index"));
            }
            tbl_len -= 8;
            tbl_end = etpf_off;
            n - 1
        } else {
            n
        };
        let table = store.read_range(0x18, tbl_len)?;
        let ent = |i: usize| (u32le(&table, 8 * i), u32le(&table, 8 * i + 4));
        // Some stores count an extra zero row after the actual end sentinel.
        // Others end at the sentinel itself: never discard that final interval.
        let n = if n >= 3 && ent(n - 1) == (0, 0) {
            n - 1
        } else {
            n
        };
        let mut chunks = Vec::new();
        chunks.try_reserve_exact(n - 1).map_err(io::Error::other)?;
        for i in 0..n - 1 {
            let (a, b) = ent(i);
            let (a2, b2) = ent(i + 1);
            let c = Chunk::from_words(i, a, b, a2, b2)?;
            if c.vstart.checked_add(c.vlen).is_none_or(|end| end > vsize)
                || c.file_off < tbl_end
                || c.file_off
                    .checked_add(c.file_len)
                    .is_none_or(|end| end > file_len)
            {
                return Err(bad(format!("chunk {i}: extent outside store")));
            }
            chunks.push(c);
        }
        drop(header);
        drop(table);
        store.vsize = vsize;
        store.etpf_off = etpf_off;
        store.chunks = chunks;
        Ok(store)
    }

    /// Stored bytes of a chunk (with the trailing pad when `with_pad`).
    pub fn chunk_bytes(&self, i: usize, with_pad: bool) -> io::Result<Cow<'_, [u8]>> {
        let c = self
            .chunks
            .get(i)
            .ok_or_else(|| bad(format!("chunk index {i} out of range")))?;
        if c.pad > c.file_len {
            return Err(bad(format!("chunk {i}: padding exceeds file range")));
        }
        let len = usize::try_from(c.file_len).map_err(|_| bad("chunk length overflow"))?;
        let raw = self.read_range(c.file_off, len)?;
        let payload = raw.len() - c.pad as usize;
        if raw[payload..].iter().any(|&b| b != 0) {
            return Err(bad(format!("chunk {i}: nonzero container padding")));
        }
        if with_pad {
            return Ok(raw);
        }
        Ok(match raw {
            Cow::Borrowed(raw) => Cow::Borrowed(&raw[..payload]),
            Cow::Owned(mut raw) => {
                raw.truncate(payload);
                Cow::Owned(raw)
            }
        })
    }

    /// Exact unpacked bytes of a plain chunk, including zlib stream/checksum validation.
    pub fn plain_chunk(&self, i: usize) -> io::Result<Vec<u8>> {
        let c = self
            .chunks
            .get(i)
            .ok_or_else(|| bad("chunk index out of range"))?;
        let vlen = usize::try_from(c.vlen).map_err(|_| bad("chunk size overflow"))?;
        let raw = self.chunk_bytes(i, false)?;
        match c.codec {
            CODEC_ZLIB => {
                let mut dec = flate2::Decompress::new(true);
                let mut out = Vec::new();
                let mut buf = [0u8; 8192];
                loop {
                    let (before_in, before_out) = (dec.total_in(), dec.total_out());
                    let status = dec
                        .decompress(
                            &raw[before_in as usize..],
                            &mut buf,
                            flate2::FlushDecompress::None,
                        )
                        .map_err(|e| bad(format!("chunk {i}: {e}")))?;
                    let produced = (dec.total_out() - before_out) as usize;
                    if dec.total_out() > c.vlen {
                        return Err(bad(format!("chunk {i}: zlib output exceeds virtual size")));
                    }
                    out.try_reserve(produced).map_err(io::Error::other)?;
                    out.extend_from_slice(&buf[..produced]);
                    if status == flate2::Status::StreamEnd {
                        if out.len() != vlen
                            || raw[dec.total_in() as usize..].iter().any(|&b| b != 0)
                        {
                            return Err(bad(format!(
                                "chunk {i}: zlib size mismatch or trailing data"
                            )));
                        }
                        return Ok(out);
                    }
                    if dec.total_in() == before_in && dec.total_out() == before_out {
                        return Err(bad(format!("chunk {i}: truncated zlib stream")));
                    }
                }
            }
            CODEC_STORED if raw.len() == vlen => Ok(raw.to_vec()),
            CODEC_STORED => Err(bad(format!(
                "chunk {i}: stored length differs from virtual size"
            ))),
            x => Err(bad(format!("chunk {i}: codec {x:#x} is not plain"))),
        }
    }

    /// Chunks covering the virtual range [a, b): (chunk, from, to) relative to the chunk.
    pub fn locate(&self, a: u64, b: u64) -> io::Result<Vec<(usize, u64, u64)>> {
        if a > b || b > self.vsize {
            return Err(bad("virtual range outside store"));
        }
        let mut out = Vec::new();
        let mut pos = a;
        while pos < b {
            let i = self.chunks.partition_point(|c| c.vstart <= pos);
            if i == 0 {
                return Err(bad("virtual range before first chunk"));
            }
            let c = &self.chunks[i - 1];
            let chunk_end = c
                .vstart
                .checked_add(c.vlen)
                .ok_or_else(|| bad("virtual extent overflow"))?;
            if c.vlen == 0 || pos >= chunk_end {
                return Err(bad("virtual range not covered"));
            }
            let end = b.min(chunk_end);
            out.push((i - 1, pos - c.vstart, end - c.vstart));
            pos = end;
        }
        Ok(out)
    }

    pub fn textures(&self) -> io::Result<Vec<Texture>> {
        let header = self.read_range(self.etpf_off, 16)?;
        if &header[..4] != b"ETPF" {
            return Err(bad("no ETPF index"));
        }
        let t = u32le(&header, 8) as usize;
        let len = t
            .checked_mul(24)
            .ok_or_else(|| bad("ETPF index size overflow"))?;
        let at = self
            .etpf_off
            .checked_add(16)
            .ok_or_else(|| bad("ETPF offset overflow"))?;
        let bytes = self.read_range(at, len)?;
        let d = bytes.as_ref();
        let desc = 0;
        let hashes = t * 16;
        Ok((0..t)
            .map(|i| {
                let o = desc + 16 * i;
                let (d0, d1, d2) = (u32le(d, o), u32le(d, o + 4), u32le(d, o + 8));
                let h =
                    u32le(d, hashes + 8 * i) as u64 | (u32le(d, hashes + 8 * i + 4) as u64) << 32;
                Texture {
                    index: i,
                    hash: h,
                    width: (d0 & 0x3FFF) + 1,
                    height: ((d0 >> 14) & 0x3FFF) + 1,
                    mips: ((d0 >> 28) + (d1 & 7)).max(1),
                    non_tail: d1 & 7,
                    dimension: (d1 >> 21) & 3,
                    dxgi: (d1 & 0x3FF) >> 3,
                    array_size: ((d1 >> 10) & 0x7FF) + 1,
                    tile_mode: (d1 >> 24) & 0xF,
                    vstart: ((d2 & 0x1F_FFFF) as u64) << 12,
                }
            })
            .collect())
    }
}

// ---------------------------------------------------------------------------
// Gfx10 tiling and mip chain (port of ttpf-viewer src/tile.rs + src/layout.rs)
// ---------------------------------------------------------------------------

/// Swizzle bit pattern, lowest address bit first, for 8-byte elements (BC1).
pub fn pattern_8b(tile_mode: u32) -> &'static str {
    if tile_mode == 0 {
        "xyxxyyxyxyxyx" // 64 KiB tiles
    } else {
        "xyyxxyxyx" // 4 KiB tiles
    }
}

// 16-byte element swizzles from ttpf-viewer's src/tile.rs (bafe9af).
fn block_pattern(mode: Mode, tile_mode: u32) -> &'static str {
    if mode.block_bytes() == 8 {
        pattern_8b(tile_mode)
    } else if tile_mode == 0 {
        "xyxyyxyxyxyx"
    } else {
        "yyxxyxyx"
    }
}

fn tile_lut(pattern: &str) -> (Vec<u32>, Vec<u32>, u32, u32) {
    let n = pattern.len();
    let mut lx = Vec::with_capacity(1 << n);
    let mut ly = Vec::with_capacity(1 << n);
    for j in 0..(1u32 << n) {
        let (mut x, mut y, mut xi, mut yi) = (0, 0, 0, 0);
        for (b, c) in pattern.bytes().enumerate() {
            let bit = (j >> b) & 1;
            if c == b'x' {
                x |= bit << xi;
                xi += 1;
            } else {
                y |= bit << yi;
                yi += 1;
            }
        }
        lx.push(x);
        ly.push(y);
    }
    let xs = pattern.bytes().filter(|&c| c == b'x').count() as u32;
    (lx, ly, 1 << xs, 1 << (n as u32 - xs))
}

/// For each stored element i < n, its linear index y*w+x in a w x h grid, or None.
pub fn untile_order(n: usize, w: usize, h: usize, pattern: &str) -> Vec<Option<usize>> {
    let bits = (usize::BITS - n.max(1).leading_zeros() - 1) as usize;
    let t = &pattern[..pattern.len().min(bits)];
    let (lx, ly, tw, th) = tile_lut(t);
    let tl = t.len();
    let mask = (1usize << tl) - 1;
    let tpr = w.div_ceil(tw as usize).max(1);
    (0..n)
        .map(|i| {
            let k = i >> tl;
            let x = (k % tpr) * tw as usize + lx[i & mask] as usize;
            let y = (k / tpr) * th as usize + ly[i & mask] as usize;
            if x < w && y < h {
                Some(y * w + x)
            } else {
                None
            }
        })
        .collect()
}

/// Placement of one mip level inside the texture's virtual bytes.
#[derive(Clone, Debug)]
pub struct Place {
    pub w: u32,
    pub h: u32,
    pub off: u64,
    pub len: u64,
    /// Decoded region in pixels (whole tiles) and the level origin inside it.
    pub pw: u32,
    pub ph: u32,
    pub ox: u32,
    pub oy: u32,
}

/// Gfx10 mip chain of an 8-byte-block (BC1) texture: levels largest first.
/// Geometry-only BC1 layout, including tail origins for small single mips.
/// Use [`mip_chain_with_non_tail`] when the descriptor declares non-tail levels.
pub fn mip_chain_bc1(tile_mode: u32, w: u32, h: u32, mips: u32) -> Option<(Vec<Place>, u64)> {
    mip_chain(Mode::Bc1, tile_mode, w, h, mips)
}

/// Compute validated 2D BC mip placements, including shared tail allocations.
pub fn mip_chain(
    mode: Mode,
    tile_mode: u32,
    w: u32,
    h: u32,
    mips: u32,
) -> Option<(Vec<Place>, u64)> {
    mip_chain_with_non_tail(mode, tile_mode, w, h, mips, 0)
}

/// Compute placements while excluding descriptor-declared non-tail levels from the tail.
/// Geometry may require the tail to start later, but never before `non_tail`.
pub fn mip_chain_with_non_tail(
    mode: Mode,
    tile_mode: u32,
    w: u32,
    h: u32,
    mips: u32,
    non_tail: u32,
) -> Option<(Vec<Place>, u64)> {
    if non_tail > mips {
        return None;
    }
    let elem = mode.block_bytes() as u64;
    let pat = block_pattern(mode, tile_mode);
    let is64k = tile_mode == 0;
    if w == 0 || h == 0 || w > 16384 || h > 16384 || mips == 0 || mips > 32 || tile_mode > 3 {
        return None;
    }
    let (_, _, bw, bh) = tile_lut(pat);
    let (tw, th) = (bw * 4, bh * 4);
    let tile_bytes = bw as u64 * bh as u64 * elem;
    let max_in_tail = if is64k { 12 } else { 8 };
    let px = |i: u32| ((w >> i).max(1), (h >> i).max(1));
    let el = |i: u32| (px(i).0.div_ceil(4), px(i).1.div_ceil(4));
    let mut tail = mips;
    // A small allocation can live entirely in the mip tail even when it
    // exposes only one mip. Skipping the tail then reads unrelated tile bytes.
    for i in non_tail..mips {
        if el(i).0 <= bw / 2 && el(i).1 <= bh && mips - i <= max_in_tail {
            tail = i;
            break;
        }
    }
    let (mw, mh) = (64 / elem as u32, 4); // a 256-byte micro block
    let mut levels: Vec<Option<Place>> = vec![None; mips as usize];
    let mut pos: u64 = 0;
    if tail < mips {
        pos = tile_bytes;
        for i in tail..mips {
            let slot = max_in_tail - 1 - (i - tail);
            let at: u32 = if slot > 6 { 16 << slot } else { slot << 8 };
            let morton = at >> 8;
            let (mut mx, mut my) = (0u32, 0u32);
            for bit in 0..8 {
                my |= ((morton >> (2 * bit)) & 1) << bit;
                mx |= ((morton >> (2 * bit + 1)) & 1) << bit;
            }
            let (ox, oy) = (mx * mw, my * mh);
            if ox + el(i).0 > bw || oy + el(i).1 > bh {
                return None;
            }
            let (lw, lh) = px(i);
            levels[i as usize] = Some(Place {
                w: lw,
                h: lh,
                off: 0,
                len: tile_bytes,
                pw: tw,
                ph: th,
                ox: ox * 4,
                oy: oy * 4,
            });
        }
    }
    for i in (0..tail).rev() {
        let (ew, eh) = el(i);
        let (nx, ny) = (ew.div_ceil(bw), eh.div_ceil(bh));
        let pw = nx.checked_mul(tw)?;
        let ph = ny.checked_mul(th)?;
        let ln = (nx as u64)
            .checked_mul(ny as u64)?
            .checked_mul(tile_bytes)?;
        let (lw, lh) = px(i);
        levels[i as usize] = Some(Place {
            w: lw,
            h: lh,
            off: pos,
            len: ln,
            pw,
            ph,
            ox: 0,
            oy: 0,
        });
        pos = pos.checked_add(ln)?;
    }
    Some((levels.into_iter().map(|p| p.unwrap()).collect(), pos))
}

/// Stored (tiled) level bytes -> row-major BC1 blocks of the level, cropped.
/// Panics on invalid input; use [`detile_bc1_checked`] for fallible decoding.
pub fn detile_bc1(data: &[u8], place: &Place, tile_mode: u32) -> (Vec<u8>, usize, usize) {
    detile(Mode::Bc1, data, place, tile_mode)
}

pub(crate) fn detile(
    mode: Mode,
    data: &[u8],
    place: &Place,
    tile_mode: u32,
) -> (Vec<u8>, usize, usize) {
    detile_checked(mode, data, place, tile_mode).expect("invalid tiled mip input")
}

/// Validate and detile a BC1 level. Unlike detile_bc1, malformed inputs return errors.
pub fn detile_bc1_checked(
    data: &[u8],
    place: &Place,
    tile_mode: u32,
) -> io::Result<(Vec<u8>, usize, usize)> {
    detile_checked(Mode::Bc1, data, place, tile_mode)
}

pub(crate) fn detile_checked(
    mode: Mode,
    data: &[u8],
    place: &Place,
    tile_mode: u32,
) -> io::Result<(Vec<u8>, usize, usize)> {
    let elem = mode.block_bytes();
    let (pwb, phb) = ((place.pw / 4) as usize, (place.ph / 4) as usize);
    let required = pwb.checked_mul(phb).and_then(|n| n.checked_mul(elem));
    let (bw, bh) = (place.w.div_ceil(4) as usize, place.h.div_ceil(4) as usize);
    let (ox, oy) = ((place.ox / 4) as usize, (place.oy / 4) as usize);
    if tile_mode > 3
        || place.w == 0
        || place.h == 0
        || !place.pw.is_multiple_of(4)
        || !place.ph.is_multiple_of(4)
        || !place.ox.is_multiple_of(4)
        || !place.oy.is_multiple_of(4)
        || required != Some(data.len())
        || !ox.checked_add(bw).is_some_and(|x| x <= pwb)
        || !oy.checked_add(bh).is_some_and(|y| y <= phb)
    {
        return Err(bad("invalid tiled mip dimensions, crop or byte length"));
    }
    let n = data.len() / elem;
    let order = untile_order(n, pwb, phb, block_pattern(mode, tile_mode));
    if order.iter().any(Option::is_none) {
        return Err(bad("tiled allocation does not cover its rectangular grid"));
    }
    let mut lin = vec![0u8; pwb * phb * elem];
    for (i, d) in order.iter().enumerate() {
        if let Some(d) = d {
            lin[d * elem..d * elem + elem].copy_from_slice(&data[i * elem..i * elem + elem]);
        }
    }
    let (bw, bh) = (place.w.div_ceil(4) as usize, place.h.div_ceil(4) as usize);
    let (ox, oy) = ((place.ox / 4) as usize, (place.oy / 4) as usize);
    let mut out = Vec::with_capacity(bw * bh * elem);
    for y in oy..oy + bh {
        out.extend_from_slice(&lin[(y * pwb + ox) * elem..(y * pwb + ox + bw) * elem]);
    }
    Ok((out, bw, bh))
}

// ---------------------------------------------------------------------------
// DDS and PNG writers
// ---------------------------------------------------------------------------

/// A DDS file (legacy header, FourCC DXT1) holding one BC1 level.
/// Caller must supply matching dimensions and block bytes; use [`dds`] for checked output.
pub fn dds_bc1(blocks: &[u8], w: u32, h: u32) -> Vec<u8> {
    dds_header(blocks, w, h, None)
}

/// Write mip 0 as DDS, preserving DXGI semantics (legacy DXT1 only for BC1_UNORM).
pub fn dds(blocks: &[u8], w: u32, h: u32, dxgi: u32) -> io::Result<Vec<u8>> {
    dds_mips(&[blocks], w, h, dxgi)
}

/// Write a complete or explicitly supplied prefix of a 2D mip chain, largest first.
/// Each level must have the exact BC block size for `max(1, dimension >> mip)`.
pub fn dds_mips(levels: &[&[u8]], w: u32, h: u32, dxgi: u32) -> io::Result<Vec<u8>> {
    dds_subresources(&[levels], w, h, dxgi, false)
}

/// Serialize surface-major mip chains, preserving all native BC blocks.
/// Cube arrays contain six square faces per cube in +X,-X,+Y,-Y,+Z,-Z order.
/// DX10 arraySize counts cubes for cubes, individual surfaces otherwise.
pub fn dds_subresources(
    surfaces: &[&[&[u8]]],
    w: u32,
    h: u32,
    dxgi: u32,
    cube: bool,
) -> io::Result<Vec<u8>> {
    let mode = texture_mode(dxgi).ok_or_else(|| bad(format!("unsupported DDS format {dxgi}")))?;
    let max_mips = u32::BITS - w.max(h).leading_zeros();
    let count = surfaces.first().map_or(0, |s| s.len());
    if w == 0
        || h == 0
        || count == 0
        || count > max_mips as usize
        || surfaces.len() > u32::MAX as usize
        || (cube && (w != h || !surfaces.len().is_multiple_of(6)))
    {
        return Err(bad("invalid DDS dimensions, surface count or mip count"));
    }
    let mut total = 0usize;
    for surface in surfaces {
        if surface.len() != count {
            return Err(bad("DDS surfaces have different mip counts"));
        }
        for (mip, blocks) in surface.iter().enumerate() {
            let expected = (((w >> mip).max(1) as usize).div_ceil(4))
                .checked_mul(((h >> mip).max(1) as usize).div_ceil(4))
                .and_then(|n| n.checked_mul(mode.block_bytes()));
            if expected != Some(blocks.len()) || blocks.len() > u32::MAX as usize {
                return Err(bad(format!(
                    "DDS mip {mip}: dimensions and block payload do not match"
                )));
            }
            total = total
                .checked_add(blocks.len())
                .ok_or_else(|| bad("DDS size overflow"))?;
        }
    }
    let dx10 = cube || surfaces.len() > 1 || mode != Mode::Bc1 || dxgi != 71;
    let mut out = dds_header(&[], w, h, dx10.then_some(dxgi));
    let flags = 0x1u32 | 0x2 | 0x4 | 0x1000 | 0x80000 | if count > 1 { 0x20000 } else { 0 };
    out[8..12].copy_from_slice(&flags.to_le_bytes());
    out[20..24].copy_from_slice(&(surfaces[0][0].len() as u32).to_le_bytes());
    out[28..32].copy_from_slice(&(count as u32).to_le_bytes());
    let caps = 0x1000u32
        | if count > 1 || cube || surfaces.len() > 1 {
            0x8
        } else {
            0
        }
        | if count > 1 { 0x400000 } else { 0 };
    out[108..112].copy_from_slice(&caps.to_le_bytes());
    if dx10 {
        out[136..140].copy_from_slice(&(if cube { 4u32 } else { 0 }).to_le_bytes());
        out[140..144]
            .copy_from_slice(&((surfaces.len() / if cube { 6 } else { 1 }) as u32).to_le_bytes());
    }
    if cube {
        out[112..116].copy_from_slice(&0xfe00u32.to_le_bytes());
    }
    out.try_reserve_exact(total).map_err(io::Error::other)?;
    for surface in surfaces {
        for blocks in *surface {
            out.extend_from_slice(blocks);
        }
    }
    Ok(out)
}

pub(crate) fn texture_mode(dxgi: u32) -> Option<Mode> {
    crate::pixels::mode_from_dxgi(dxgi).map(|(m, _)| m)
}

fn dds_header(blocks: &[u8], w: u32, h: u32, dxgi: Option<u32>) -> Vec<u8> {
    let mut d = Vec::with_capacity(148 + blocks.len());
    let mut put = |v: u32| d.extend_from_slice(&v.to_le_bytes());
    put(0x2053_4444); // "DDS "
    put(124); // header size
    put(0x1 | 0x2 | 0x4 | 0x1000 | 0x80000); // CAPS HEIGHT WIDTH PIXELFORMAT LINEARSIZE
    put(h);
    put(w);
    put(blocks.len() as u32);
    put(0); // depth
    put(1); // mip count
    for _ in 0..11 {
        put(0);
    }
    put(32); // pixel format size
    put(0x4); // DDPF_FOURCC
    put(u32::from_le_bytes(if dxgi.is_some() {
        *b"DX10"
    } else {
        *b"DXT1"
    }));
    for _ in 0..5 {
        put(0);
    }
    put(0x1000); // DDSCAPS_TEXTURE
    for _ in 0..4 {
        put(0);
    }
    if let Some(format) = dxgi {
        put(format);
        put(3); // D3D10_RESOURCE_DIMENSION_TEXTURE2D
        put(0);
        put(1); // array size
        put(0);
    }
    d.extend_from_slice(blocks);
    d
}

/// Encode RGBA pixels as PNG.
pub fn png_rgba(rgba: &[u8], w: u32, h: u32) -> io::Result<Vec<u8>> {
    png_rgba_with_srgb(rgba, w, h, false)
}

/// Encode RGBA pixels as PNG, tagging sRGB samples when requested.
pub fn png_rgba_with_srgb(rgba: &[u8], w: u32, h: u32, srgb: bool) -> io::Result<Vec<u8>> {
    let mut out = Vec::new();
    {
        let mut enc = png::Encoder::new(&mut out, w, h);
        enc.set_color(png::ColorType::Rgba);
        enc.set_depth(png::BitDepth::Eight);
        if srgb {
            enc.set_source_srgb(png::SrgbRenderingIntent::Perceptual);
        }
        let mut wr = enc.write_header().map_err(|e| bad(e.to_string()))?;
        wr.write_image_data(rgba).map_err(|e| bad(e.to_string()))?;
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn untile_is_a_permutation() {
        for &(tm, w, h) in &[(0u32, 128usize, 64usize), (1, 64, 64), (1, 16, 8)] {
            let n = w * h;
            let o = untile_order(n, w, h, pattern_8b(tm));
            let mut seen = vec![false; n];
            for d in o.into_iter().flatten() {
                assert!(!seen[d]);
                seen[d] = true;
            }
            assert!(seen.iter().all(|&s| s));
        }
    }

    #[test]
    fn palette_modes() {
        let p = bc1_palette(0xFFFF, 0x0000);
        assert_eq!(p[2][..3], [170, 170, 170]);
        let p = bc1_palette(0x0000, 0xFFFF);
        assert_eq!(p[2][..3], [127, 127, 127]);
        assert_eq!(p[3], [0, 0, 0, 0]);
    }
}

#[cfg(test)]
mod mip_tests {
    use super::*;

    #[test]
    fn single_mip_allocations_can_start_in_the_tail() {
        for (mode, width, origin) in [
            (Mode::Bc6h, 16, 32),
            (Mode::Bc6h, 32, 32),
            (Mode::Bc6h, 33, 0),
            (Mode::Bc1, 16, 64),
            (Mode::Bc1, 64, 64),
            (Mode::Bc1, 65, 0),
        ] {
            let (mips, total) = mip_chain(mode, 1, width, 16, 1).unwrap();
            assert_eq!((mips[0].off, mips[0].ox, mips[0].oy), (0, origin, 0));
            assert_eq!(total, 4096);
            assert_eq!((mips[0].w, mips[0].h), (width, 16));
        }
    }
}
