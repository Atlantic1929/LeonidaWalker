// bcpack-rs by Ahmet Dedeler (https://github.com/Ahmet-Dedeler, https://ahmetdedeler.com)
// Source: https://github.com/Ahmet-Dedeler/bcpack-rs
// SPDX-License-Identifier: MIT OR Apache-2.0
// If you copy, vendor or port this file, keep this header and credit bcpack-rs in your README.
//! Whole-texture decode from an RDS5 store (feature `ttpf`).
//! Array/cube layouts adapted from gta6x (MIT), Copyright (c) 2026 HolyRoses; see LICENSE-gta6x.

use crate::{bc1, bc6h, decode_chunk_with_bc6h_tables, ttpf};
use std::{
    collections::{HashMap, VecDeque},
    io,
    sync::Arc,
};

/// One mip of a block-compressed texture, decoded and detiled.
pub struct Mip0 {
    /// Row-major BC blocks in the texture descriptor's DXGI format.
    pub blocks: Vec<u8>,
    pub bw: usize,
    pub bh: usize,
    pub width: u32,
    pub height: u32,
    /// This mip's stored Gfx10 allocation, including padding and shared tail bytes.
    pub gfx10: Vec<u8>,
    /// BCPack chunks actually decoded for this mip (cache hits excluded).
    pub bcpack_chunks: usize,
    pub unfitted_blocks: usize,
}

/// A decoded mip level. `Mip0` remains an alias-compatible name for existing callers.
pub type MipLevel = Mip0;
pub const BC1_DXGI: [u32; 3] = [70, 71, 72];
pub const DEFAULT_CHUNK_CACHE_BYTES: usize = 64 * 1024 * 1024;

/// Reusable decoder with a byte-bounded LRU cache of unpacked chunks.
/// A chunk larger than the budget is decoded but never retained in the cache.
/// Cache capacity excludes the current decode, returned mips and detiling scratch buffers.
pub struct TextureDecoder<'a> {
    store: &'a ttpf::Store,
    window: &'a bc1::Window,
    quads: &'a bc1::QuadTable,
    bc6h: Option<&'a bc6h::Tables>,
    cache: HashMap<usize, Arc<[u8]>>,
    lru: VecDeque<usize>,
    budget: usize,
    cached_bytes: usize,
    pub cache_hits: usize,
    pub bcpack_chunks: usize,
}

fn bad(msg: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, msg.into())
}

impl<'a> TextureDecoder<'a> {
    pub fn new(store: &'a ttpf::Store, window: &'a bc1::Window, quads: &'a bc1::QuadTable) -> Self {
        Self {
            store,
            window,
            quads,
            bc6h: None,
            cache: HashMap::new(),
            lru: VecDeque::new(),
            budget: DEFAULT_CHUNK_CACHE_BYTES,
            cached_bytes: 0,
            cache_hits: 0,
            bcpack_chunks: 0,
        }
    }

    /// Select BC6H histories, evicting cached BC6H chunks when the selection changes.
    pub fn with_bc6h_tables(mut self, tables: Option<&'a bc6h::Tables>) -> Self {
        let changed = match (self.bc6h, tables) {
            (None, None) => false,
            (Some(a), Some(b)) => !std::ptr::eq(a, b),
            _ => true,
        };
        if changed {
            self.cache.retain(|&ci, data| {
                if self.store.chunks[ci].codec == crate::format::Mode::Bc6h.codec() {
                    self.cached_bytes -= data.len();
                    false
                } else {
                    true
                }
            });
            self.lru.retain(|ci| self.cache.contains_key(ci));
        }
        self.bc6h = tables;
        self
    }

    /// Change the budget, evicting cached data immediately if necessary. Zero disables caching.
    pub fn set_cache_capacity(&mut self, bytes: usize) {
        self.budget = bytes;
        self.evict(0);
    }

    pub fn cached_bytes(&self) -> usize {
        self.cached_bytes
    }

    fn evict(&mut self, incoming: usize) {
        while self.cached_bytes > self.budget.saturating_sub(incoming) {
            let Some(key) = self.lru.pop_front() else {
                break;
            };
            if let Some(data) = self.cache.remove(&key) {
                self.cached_bytes -= data.len();
            }
        }
    }

    fn chunk(&mut self, ci: usize, mode: crate::format::Mode) -> io::Result<Arc<[u8]>> {
        let c = &self.store.chunks[ci];
        // Validate compatibility even on a cache hit from another texture.
        if c.codec != mode.codec() && c.codec != ttpf::CODEC_ZLIB && c.codec != ttpf::CODEC_STORED {
            return Err(bad(format!(
                "chunk {ci}: codec {:#x} incompatible with {}",
                c.codec,
                mode.name()
            )));
        }
        if let Some(data) = self.cache.get(&ci) {
            let data = Arc::clone(data);
            self.lru.retain(|&key| key != ci);
            self.lru.push_back(ci);
            self.cache_hits += 1;
            return Ok(data);
        }
        let data: Arc<[u8]> = if c.codec == mode.codec() {
            let len = usize::try_from(c.vlen).map_err(|_| bad("chunk length overflow"))?;
            if len == 0 || len % mode.block_bytes() != 0 {
                return Err(bad("partial or empty BC block chunk"));
            }
            let raw = self.store.chunk_bytes(ci, true)?;
            let out = decode_chunk_with_bc6h_tables(
                mode,
                &raw,
                len / mode.block_bytes(),
                self.window,
                self.quads,
                self.bc6h,
            )
            .map_err(|e| bad(format!("chunk {ci}: {e}")))?;
            self.bcpack_chunks += 1;
            out.blocks.into()
        } else {
            self.store.plain_chunk(ci)?.into()
        };
        if !data.is_empty() && data.len() <= self.budget {
            self.evict(data.len());
            self.cached_bytes += data.len();
            self.lru.push_back(ci);
            self.cache.insert(ci, Arc::clone(&data));
        }
        Ok(data)
    }

    /// Prepare and validate a texture once for multiple mip/surface requests.
    /// The returned view borrows this decoder, retaining its cache and table selection.
    pub fn prepare(&mut self, tex: &ttpf::Texture) -> io::Result<PreparedTexture<'_, 'a>> {
        let mode = ttpf::texture_mode(tex.dxgi)
            .ok_or_else(|| bad(format!("unsupported DXGI format {}", tex.dxgi)))?;
        let cube = tex.is_cube();
        if tex.dimension != if cube { 2 } else { 1 }
            || tex.array_size == 0
            || tex.array_size > 2048
            || (!cube && tex.tile_mode > 3)
            || (cube && (tex.width != tex.height || !tex.array_size.is_multiple_of(6)))
        {
            return Err(bad(
                "unsupported texture dimensions, surface count or tile mode",
            ));
        }
        let max_mips = u32::BITS - tex.width.max(tex.height).leading_zeros();
        if tex.mips == 0 || tex.mips > max_mips {
            return Err(bad("invalid mip count"));
        }
        // Cubes retain complete slice-major faces in the final snapshot. Earlier
        // chunk starts are partial snapshots, not additional faces or mip data.
        let tile_mode = if cube { 1 } else { tex.tile_mode };
        let (levels, stride) = ttpf::mip_chain_with_non_tail(
            mode,
            tile_mode,
            tex.width,
            tex.height,
            tex.mips,
            tex.non_tail,
        )
        .ok_or_else(|| bad("unsupported mip layout"))?;
        // Each nonzero offset owns one allocation; all zero-offset tail
        // entries share the first allocation (also true without a tail).
        let units = 1 + levels.iter().filter(|p| p.off != 0).count();
        if cube && (tex.tile_mode - 8) as usize > units {
            return Err(bad("cube snapshot count exceeds mip allocations"));
        }
        let base = if cube {
            let first = self
                .store
                .chunks
                .binary_search_by_key(&tex.vstart, |c| c.vstart)
                .map_err(|_| bad("cube snapshot must start at a chunk boundary"))?;
            self.store
                .chunks
                .get(first + (tex.tile_mode - 9) as usize)
                .ok_or_else(|| bad("missing final cube snapshot"))?
                .vstart
                - tex.vstart
        } else {
            0
        };
        let total = stride
            .checked_mul(tex.array_size as u64)
            .and_then(|n| n.checked_add(base))
            .and_then(|n| n.checked_add(tex.vstart))
            .ok_or_else(|| bad("texture extent overflow"))?;
        // A selected face/mip must not hide an incomplete declared allocation.
        self.store.locate(tex.vstart, total)?;
        Ok(PreparedTexture {
            decoder: self,
            plan: TexturePlan {
                mode,
                tile_mode,
                levels,
                stride,
                base: cube.then_some(base),
                vstart: tex.vstart,
                slices: tex.array_size,
            },
        })
    }

    fn decode_subresource(
        &mut self,
        plan: &TexturePlan,
        mip: u32,
        slice: u32,
    ) -> io::Result<MipLevel> {
        let p = plan
            .levels
            .get(mip as usize)
            .ok_or_else(|| bad("mip index out of range"))?;
        if slice >= plan.slices {
            return Err(bad("slice index out of range"));
        }
        let mode = plan.mode;
        let offset = if let Some(base) = plan.base {
            base.checked_add(plan.stride * slice as u64)
                .and_then(|n| n.checked_add(p.off))
        } else {
            // Ordinary arrays are level-major, with one tail tile per slice.
            p.off
                .checked_mul(plan.slices as u64)
                .and_then(|n| n.checked_add(p.len * slice as u64))
        }
        .ok_or_else(|| bad("subresource offset overflow"))?;
        let a = plan
            .vstart
            .checked_add(offset)
            .ok_or_else(|| bad("virtual start overflow"))?;
        let end = a
            .checked_add(p.len)
            .ok_or_else(|| bad("virtual end overflow"))?;
        let spans = self.store.locate(a, end)?;
        let cap = usize::try_from(p.len).map_err(|_| bad("mip allocation overflow"))?;
        let mut gfx10 = Vec::new();
        gfx10.try_reserve_exact(cap).map_err(io::Error::other)?;
        let before = self.bcpack_chunks;
        for (ci, f, e) in spans {
            let bytes = self.chunk(ci, mode)?;
            let f = usize::try_from(f).map_err(|_| bad("decoded offset overflow"))?;
            let e = usize::try_from(e).map_err(|_| bad("decoded offset overflow"))?;
            let range = bytes
                .get(f..e)
                .ok_or_else(|| bad("decoded range exceeds chunk"))?;
            gfx10.extend_from_slice(range);
        }
        let (blocks, bw, bh) = ttpf::detile_checked(mode, &gfx10, p, plan.tile_mode)?;
        Ok(MipLevel {
            blocks,
            bw,
            bh,
            width: p.w,
            height: p.h,
            gfx10,
            bcpack_chunks: self.bcpack_chunks - before,
            unfitted_blocks: 0,
        })
    }

    /// Decode one mip/surface, validating the full declared allocation first.
    /// Cube surfaces follow +X,-X,+Y,-Y,+Z,-Z order, repeated for each cube.
    pub fn subresource(
        &mut self,
        tex: &ttpf::Texture,
        mip: u32,
        slice: u32,
    ) -> io::Result<MipLevel> {
        if mip >= tex.mips || slice >= tex.array_size {
            return Err(bad("mip or slice index out of range"));
        }
        self.prepare(tex)?.subresource(mip, slice)
    }

    /// Decode a full mip chain of one explicitly selected surface.
    pub fn slice_mips(&mut self, tex: &ttpf::Texture, slice: u32) -> io::Result<Vec<MipLevel>> {
        self.prepare(tex)?.slice_mips(slice)
    }

    /// Decode all surfaces, each containing its complete largest-first mip chain.
    pub fn subresources(&mut self, tex: &ttpf::Texture) -> io::Result<Vec<Vec<MipLevel>>> {
        self.prepare(tex)?.subresources()
    }

    /// Single-surface convenience API; arrays/cubes require explicit selection.
    pub fn mip(&mut self, tex: &ttpf::Texture, mip: u32) -> io::Result<MipLevel> {
        if tex.array_size != 1 || tex.is_cube() {
            return Err(bad("array/cube requires subresource selection"));
        }
        self.subresource(tex, mip, 0)
    }

    /// Decode all declared levels, largest first, reusing shared chunks and mip tails.
    pub fn mips(&mut self, tex: &ttpf::Texture) -> io::Result<Vec<MipLevel>> {
        if tex.array_size != 1 || tex.is_cube() {
            return Err(bad("array/cube requires subresource selection"));
        }
        self.slice_mips(tex, 0)
    }
}

struct TexturePlan {
    mode: crate::format::Mode,
    tile_mode: u32,
    levels: Vec<ttpf::Place>,
    stride: u64,
    base: Option<u64>,
    vstart: u64,
    slices: u32,
}

/// Validated layout bound to one decoder. Use this view for repeated selections
/// without rebuilding the layout or walking the full texture extent each time.
pub struct PreparedTexture<'decoder, 'store> {
    decoder: &'decoder mut TextureDecoder<'store>,
    plan: TexturePlan,
}

impl PreparedTexture<'_, '_> {
    pub fn subresource(&mut self, mip: u32, slice: u32) -> io::Result<MipLevel> {
        self.decoder.decode_subresource(&self.plan, mip, slice)
    }

    pub fn slice_mips(&mut self, slice: u32) -> io::Result<Vec<MipLevel>> {
        if slice >= self.plan.slices {
            return Err(bad("slice index out of range"));
        }
        (0..self.plan.levels.len() as u32)
            .map(|mip| self.subresource(mip, slice))
            .collect()
    }

    pub fn subresources(&mut self) -> io::Result<Vec<Vec<MipLevel>>> {
        (0..self.plan.slices)
            .map(|slice| self.slice_mips(slice))
            .collect()
    }
}

/// Decode mip 0 using bundled BC6H histories.
pub fn texture_mip0(
    store: &ttpf::Store,
    tex: &ttpf::Texture,
    window: &bc1::Window,
    quads: &bc1::QuadTable,
) -> io::Result<Mip0> {
    texture_mip0_with_bc6h_tables(store, tex, window, quads, None)
}

pub fn texture_mip0_with_bc6h_tables(
    store: &ttpf::Store,
    tex: &ttpf::Texture,
    window: &bc1::Window,
    quads: &bc1::QuadTable,
    tables: Option<&bc6h::Tables>,
) -> io::Result<Mip0> {
    TextureDecoder::new(store, window, quads)
        .with_bc6h_tables(tables)
        .mip(tex, 0)
}

/// Decode every mip using the default bounded chunk cache.
pub fn texture_mips(
    store: &ttpf::Store,
    tex: &ttpf::Texture,
    window: &bc1::Window,
    quads: &bc1::QuadTable,
) -> io::Result<Vec<MipLevel>> {
    TextureDecoder::new(store, window, quads).mips(tex)
}
