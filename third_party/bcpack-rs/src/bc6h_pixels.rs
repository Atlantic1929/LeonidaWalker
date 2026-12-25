// bcpack-rs by Ahmet Dedeler (https://github.com/Ahmet-Dedeler, https://ahmetdedeler.com)
// Source: https://github.com/Ahmet-Dedeler/bcpack-rs
// SPDX-License-Identifier: MIT OR Apache-2.0
// If you copy, vendor or port this file, keep this header and credit bcpack-rs in your README.
//! BC6H half-float decode and approximate 8-bit HDR previews.
//! Adapted from gta6x / bcdec (MIT / Unlicense).
//! Copyright (c) 2026 HolyRoses; Copyright (c) 2022 Sergii Kudlai.
//! See LICENSE-gta6x and LICENSE-bcdec.

use crate::bc6h_layout::{BITS, OPS, PARTITIONS, PREFIX};
const W3: [i32; 8] = [0, 9, 18, 27, 37, 46, 55, 64];
const W4: [i32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];
fn sign(v: i32, bits: u8) -> i32 {
    (v << (32 - bits)) >> (32 - bits)
}
fn unquantize(v: i32, bits: u8, signed: bool) -> i32 {
    if !signed {
        if bits >= 15 {
            v
        } else if v == 0 {
            0
        } else if v == (1 << bits) - 1 {
            65535
        } else {
            ((v << 16) + 32768) >> bits
        }
    } else if bits >= 16 {
        v
    } else {
        let a = v.abs();
        let u = if a == 0 {
            0
        } else if a >= (1 << (bits - 1)) - 1 {
            32767
        } else {
            ((a << 15) + 16384) >> (bits - 1)
        };
        if v < 0 {
            -u
        } else {
            u
        }
    }
}
fn finish(v: i32, signed: bool) -> u16 {
    if !signed {
        ((v * 31) >> 6) as u16
    } else {
        let value = (v.abs() * 31) >> 5;
        (if v < 0 && value != 0 {
            0x8000 | value
        } else {
            value
        }) as u16
    }
}
/// Decode native BC6H to exact RGB half-float bit patterns. Reserved modes
/// return black with opaque alpha in the RGBA API, as the public format specifies.
pub fn decode_half(block: &[u8; 16], signed: bool) -> [[u16; 3]; 16] {
    let word = u128::from_le_bytes(*block);
    let prefix = (word & 3) as u8;
    let prefix = if prefix > 1 {
        (word & 31) as u8
    } else {
        prefix
    };
    let Some(mode) = PREFIX.iter().position(|&p| p == prefix) else {
        return [[0; 3]; 16];
    };
    let mut at = if mode < 2 { 2 } else { 5 };
    let mut fields = [[0i32; 4]; 3];
    let mut partition = 0;
    for &[ch, e, rev, bits, shift] in OPS[mode] {
        let mut v = ((word >> at) & ((1u128 << bits) - 1)) as u32;
        at += bits as usize;
        if rev != 0 {
            v = v.reverse_bits() >> (32 - bits);
        }
        if ch == 3 {
            partition = v as usize;
        } else {
            fields[ch as usize][e as usize] |= (v as i32) << shift;
        }
    }
    let endpoints = if mode >= 10 { 2 } else { 4 };
    let bits = BITS[0][mode];
    for (c, row) in fields.iter_mut().enumerate() {
        if signed {
            row[0] = sign(row[0], bits);
        }
        if (mode != 9 && mode != 10) || signed {
            for v in row.iter_mut().take(endpoints).skip(1) {
                *v = sign(*v, BITS[c + 1][mode]);
            }
        }
        if mode != 9 && mode != 10 {
            for e in 1..endpoints {
                row[e] = (row[e] + row[0]) & ((1 << bits) - 1);
                if signed {
                    row[e] = sign(row[e], bits);
                }
            }
        }
        for v in row.iter_mut().take(endpoints) {
            *v = unquantize(*v, bits, signed);
        }
    }
    let width = if mode >= 10 { 4 } else { 3 };
    let weights = if mode >= 10 { &W4[..] } else { &W3[..] };
    let mut pixels = [[0u16; 3]; 16];
    for (p, pixel) in pixels.iter_mut().enumerate() {
        let marker = if mode >= 10 {
            if p == 0 {
                128
            } else {
                0
            }
        } else {
            PARTITIONS[partition][p]
        };
        let bits = width - usize::from(marker & 128 != 0);
        let ix = ((word >> at) & ((1u128 << bits) - 1)) as usize;
        at += bits;
        let e = 2 * (marker & 1) as usize;
        let w = weights[ix];
        for (c, v) in pixel.iter_mut().enumerate() {
            *v = finish(
                (fields[c][e] * (64 - w) + fields[c][e + 1] * w + 32) >> 6,
                signed,
            );
        }
    }
    pixels
}
fn half_float(v: u16) -> f64 {
    let sign = if v & 0x8000 != 0 { -1.0 } else { 1.0 };
    let exp = (v >> 10) & 31;
    let fraction = v & 1023;
    sign * if exp == 0 {
        (fraction as f64) * 2f64.powi(-24)
    } else if exp == 31 {
        if fraction == 0 {
            f64::INFINITY
        } else {
            f64::NAN
        }
    } else {
        (1.0 + fraction as f64 / 1024.0) * 2f64.powi(exp as i32 - 15)
    }
}
pub(crate) fn block_rgba(block: &[u8], pixels: &mut [[u8; 4]; 16], signed: bool) {
    for (pixel, hdr) in pixels.iter_mut().zip(decode_half(
        block.try_into().expect("16-byte BC6H block"),
        signed,
    )) {
        for (c, &v) in hdr.iter().enumerate() {
            let linear = half_float(v).max(0.0);
            let mapped = if linear.is_infinite() {
                1.0
            } else {
                linear / (1.0 + linear)
            };
            pixel[c] = (mapped.clamp(0.0, 1.0).powf(1.0 / 2.2) * 255.0 + 0.5) as u8;
        }
        pixel[3] = 255;
    }
}
