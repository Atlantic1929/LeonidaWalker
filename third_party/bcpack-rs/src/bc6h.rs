// bcpack-rs by Ahmet Dedeler (https://github.com/Ahmet-Dedeler, https://ahmetdedeler.com)
// Source: https://github.com/Ahmet-Dedeler/bcpack-rs
// SPDX-License-Identifier: MIT OR Apache-2.0
// If you copy, vendor or port this file, keep this header and credit bcpack-rs in your README.
//! Native BCPack BC6H reconstruction with bundled compact-file presets.
//! Adapted from gta6x's independently validated reconstruction (MIT).
//! Copyright (c) 2026 HolyRoses; see LICENSE-gta6x.

use crate::{
    bc6h_layout::{BITS, OPS, PARTITIONS, PREFIX},
    format::{self, Mode},
    rans::{DecodeError, LaneOutput},
};
use serde_json::Value;
use std::sync::OnceLock;

fn invalid(msg: impl Into<String>) -> DecodeError {
    DecodeError::Invalid(msg.into())
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct State {
    /// RGB channels, four left-aligned 16-bit predictor fields each.
    pub endpoints: [[u16; 4]; 3],
    /// Signed, left-aligned four-bit index-position predictors, including anchors.
    pub indices: [i16; 16],
}

#[derive(Clone, Debug)]
pub struct Tables {
    endpoints: Vec<Option<[[u16; 4]; 3]>>,
    indices: Vec<Option<[i16; 16]>>,
}
impl Default for Tables {
    fn default() -> Self {
        Self::default_table().clone()
    }
}

/// Bundled BC6H endpoint and index predictor histories.
pub const DEFAULT_BC6H_JSON: &str = include_str!("../data/bc6h.json");

impl Tables {
    /// Shared bundled histories, parsed once. Custom/partial tables can still be supplied explicitly.
    pub fn default_table() -> &'static Self {
        static DEFAULT: OnceLock<Tables> = OnceLock::new();
        DEFAULT.get_or_init(|| Self::from_json(DEFAULT_BC6H_JSON).expect("embedded BC6H tables"))
    }

    /// Only the format-defined neutral entry is known. Missing presets refuse.
    pub fn empty() -> Self {
        let mut result = Self {
            endpoints: vec![None; 256],
            indices: vec![None; 256],
        };
        result.endpoints[0] = Some([[0; 4]; 3]);
        result.indices[0] = Some([0; 16]);
        result
    }
    /// Normalized bundled or caller-supplied histories.
    /// Null endpoint/index entries remain unavailable independently.
    pub fn from_json(text: &str) -> Result<Self, String> {
        let doc: Value = serde_json::from_str(text).map_err(|e| e.to_string())?;
        if doc["format"] != "bcpack-bc6h-tables-v1" {
            return Err("unsupported BC6H table format".into());
        }
        let ep = doc["endpoints"]
            .as_array()
            .filter(|v| v.len() == 256)
            .ok_or("BC6H endpoints must contain 256 entries")?;
        let ix = doc["indices"]
            .as_array()
            .filter(|v| v.len() == 256)
            .ok_or("BC6H indices must contain 256 entries")?;
        let mut result = Self::empty();
        for (slot, value) in ep.iter().enumerate() {
            if value.is_null() {
                result.endpoints[slot] = None;
                continue;
            }
            let channels = value
                .as_array()
                .filter(|v| v.len() == 3)
                .ok_or("BC6H endpoint needs three channels")?;
            let mut row = [[0; 4]; 3];
            for (channel, values) in channels.iter().enumerate() {
                let values = values
                    .as_array()
                    .filter(|v| v.len() == 4)
                    .ok_or("BC6H channel needs four fields")?;
                for (field, value) in values.iter().enumerate() {
                    row[channel][field] = value
                        .as_u64()
                        .and_then(|v| u16::try_from(v).ok())
                        .ok_or("BC6H endpoint must be a u16 integer")?;
                }
            }
            result.endpoints[slot] = Some(row);
        }
        for (slot, value) in ix.iter().enumerate() {
            if value.is_null() {
                result.indices[slot] = None;
                continue;
            }
            let values = value
                .as_array()
                .filter(|v| v.len() == 16)
                .ok_or("BC6H index needs 16 samples")?;
            let mut row = [0; 16];
            for (pixel, value) in values.iter().enumerate() {
                row[pixel] = value
                    .as_i64()
                    .filter(|v| (-8..=7).contains(v))
                    .ok_or("BC6H index must be an integer in -8..=7")?
                    as i16;
            }
            result.indices[slot] = Some(row);
        }
        if result.endpoints[0] != Some([[0; 4]; 3]) || result.indices[0] != Some([0; 16]) {
            return Err("BC6H slot zero must be the neutral state".into());
        }
        Ok(result)
    }
}

pub struct Rebuilt {
    pub blocks: Vec<u8>,
    pub dictionary_refs: usize,
}

fn merge(a: u16, b: u16) -> u16 {
    (0..8).fold(0, |v, i| {
        v | ((a >> i) & 1) << (2 * i) | ((b >> i) & 1) << (2 * i + 1)
    })
}
fn unzig(v: u16) -> i32 {
    (v >> 1) as i32 ^ -((v & 1) as i32)
}

/// Emit the public BC6H bit layout from BCPack's prediction-domain state.
/// Mode is zero-based (0..14), partition is 0..32 and must be zero for modes 10..14.
pub fn pack(mode: u8, partition: u8, state: &State) -> Result<[u8; 16], DecodeError> {
    if mode >= 14 || partition >= 32 || (mode >= 10 && partition != 0) {
        return Err(invalid("invalid BC6H mode/partition"));
    }
    let mode = mode as usize;
    let mut fields = [[0u16; 4]; 3];
    for (c, row) in fields.iter_mut().enumerate() {
        for (e, value) in row.iter_mut().enumerate() {
            *value = (state.endpoints[c][e] ^ 0x8000)
                >> (16 - BITS[if e == 0 { 0 } else { c + 1 }][mode]);
        }
    }
    let mut word = PREFIX[mode] as u128;
    let mut at = if mode < 2 { 2 } else { 5 };
    for &[ch, e, _, bits, shift] in OPS[mode] {
        let value = if ch == 3 {
            partition as u16
        } else {
            fields[ch as usize][e as usize] >> shift
        };
        word |= ((value as u128) & ((1u128 << bits) - 1)) << at;
        at += bits as usize;
    }
    let width = if mode >= 10 { 4 } else { 3 };
    for (p, &value) in state.indices.iter().enumerate() {
        if !(-8..=7).contains(&value) {
            return Err(invalid("BC6H predictor index is out of range"));
        }
        let anchor = if mode >= 10 {
            p == 0
        } else {
            PARTITIONS[partition as usize][p] & 128 != 0
        };
        let bits = width - usize::from(anchor);
        let code = ((value >> (4 - width)) + (1 << (width - 1))) as u16;
        word |= ((code as u128) & ((1u128 << bits) - 1)) << at;
        at += bits;
    }
    debug_assert_eq!(at, 128);
    Ok(word.to_le_bytes())
}

/// Reconstruct checked entropy lanes. Unknown preset use is an error, never a placeholder.
pub fn assemble(lanes: &LaneOutput, tables: &Tables) -> Result<Rebuilt, DecodeError> {
    if lanes.lanes != 16
        || lanes.target == 0
        || !lanes.target.is_multiple_of(2)
        || lanes.symbols.len()
            != lanes
                .target
                .checked_mul(16)
                .ok_or_else(|| invalid("BC6H symbol count overflow"))?
    {
        return Err(invalid(
            "BC6H requires 16 equal, nonempty, even-length lanes",
        ));
    }
    for (lane, &width) in Mode::Bc6h.alphabet_bits().iter().enumerate() {
        if lanes.lane(lane).iter().any(|&v| v >= 1u16 << (width + 1)) {
            return Err(invalid(format!("BC6H lane {lane} symbol out of range")));
        }
    }
    let blocks = lanes.target / 2;
    let mut out = Vec::new();
    out.try_reserve_exact(
        blocks
            .checked_mul(16)
            .ok_or_else(|| invalid("BC6H output overflow"))?,
    )
    .map_err(|_| invalid("BC6H allocation failed"))?;
    let mut ring = [State::default(); 256];
    let mut dictionary_refs = 0;
    for i in 0..blocks {
        let at = 2 * i;
        let code = lanes.lane(15)[at] | lanes.lane(15)[at + 1] << 5;
        let mode = (code & 31) as u8;
        let part = (code >> 5) as u8;
        if mode >= 14 || part >= 32 || (mode >= 10 && part != 0) {
            return Err(invalid(format!(
                "BC6H undefined control {code} at block {i}"
            )));
        }
        let ix = format::interleave(lanes.lane(1)[at], lanes.lane(1)[at + 1]);
        let delta = format::interleave(lanes.lane(0)[at], lanes.lane(0)[at + 1]);
        let (ep, ix) = format::references(delta, ix);
        let predictor = if ep != 0 && ep <= i {
            ring[(i - ep) & 255].endpoints
        } else {
            let slot = ep.saturating_sub(i);
            if ep != 0 {
                dictionary_refs += 1;
            }
            tables.endpoints[slot].ok_or_else(|| {
                invalid(format!(
                    "BC6H endpoint preset {slot} unavailable at block {i}; supply --bc6h-tables"
                ))
            })?
        };
        let prior = if ix != 0 && ix <= i {
            ring[(i - ix) & 255].indices
        } else {
            let slot = ix.saturating_sub(i);
            if ix != 0 {
                dictionary_refs += 1;
            }
            tables.indices[slot].ok_or_else(|| {
                invalid(format!(
                    "BC6H index preset {slot} unavailable at block {i}; supply --bc6h-tables"
                ))
            })?
        };
        let mut state = State::default();
        for (c, row) in state.endpoints.iter_mut().enumerate() {
            let sh0 = 16 - BITS[0][mode as usize];
            let sh1 = 16 - BITS[c + 1][mode as usize];
            let delta = [
                unzig(merge(lanes.lane(2 + c)[at], lanes.lane(2 + c)[at + 1])),
                unzig(merge(lanes.lane(5 + c)[at], lanes.lane(5 + c)[at + 1])),
                unzig(lanes.lane(8 + c)[at]),
                unzig(lanes.lane(8 + c)[at + 1]),
            ];
            for (e, v) in row.iter_mut().enumerate() {
                let sh = if e == 0 { sh0 } else { sh1 };
                *v = predictor_add(predictor[c][e], delta[e], sh);
            }
            if mode >= 10 {
                row[2] = (((row[0] as i16 as i32) >> sh0) << sh1) as u16;
                row[3] = row[1];
            }
        }
        let width = if mode >= 10 { 4 } else { 3 };
        for y in 0..4 {
            for half in 0..2 {
                let value = lanes.lane(11 + y)[at + half];
                let mut parts = [
                    format::deinterleave(value as u8).0,
                    format::deinterleave(value as u8).1,
                ];
                if y < 3 {
                    parts.swap(0, 1);
                }
                for (k, &part) in parts.iter().enumerate() {
                    let p = 4 * y + 2 * half + k;
                    let value = (prior[p] >> (4 - width)) as i32 + unzig(part);
                    let wrap =
                        ((value + (1 << (width - 1))) & ((1 << width) - 1)) - (1 << (width - 1));
                    state.indices[p] = (wrap << (4 - width)) as i16;
                }
            }
        }
        out.extend_from_slice(&pack(mode, part, &state)?);
        ring[i & 255] = state;
    }
    Ok(Rebuilt {
        blocks: out,
        dictionary_refs,
    })
}
fn predictor_add(prior: u16, delta: i32, shift: u8) -> u16 {
    prior.wrapping_add((delta << shift) as u16) & (u16::MAX << shift)
}

pub fn decode(chunk: &[u8], unpacked_len: usize, tables: &Tables) -> Result<Rebuilt, DecodeError> {
    if unpacked_len == 0 || !unpacked_len.is_multiple_of(16) {
        return Err(invalid(
            "BC6H output must be a positive multiple of 16 bytes",
        ));
    }
    let lanes = Mode::Bc6h.decode_symbols(chunk, unpacked_len / 16)?;
    assemble(&lanes, tables)
}
