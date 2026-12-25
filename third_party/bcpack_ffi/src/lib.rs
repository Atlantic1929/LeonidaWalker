//! LeonidaWalker için bcpack-rs'e (https://github.com/Ahmet-Dedeler/bcpack-rs, MIT OR Apache-2.0)
//! küçük bir C arayüzü. Panikler yakalanır ve hata mesajı olarak döner.

use bcpack::format::Mode;
use std::panic::{catch_unwind, AssertUnwindSafe};

fn write_err(err: *mut u8, err_len: usize, msg: &str) {
    if err.is_null() || err_len == 0 {
        return;
    }
    let b = msg.as_bytes();
    let n = b.len().min(err_len - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(b.as_ptr(), err, n);
        *err.add(n) = 0;
    }
}

/// Bir BCPack parçasını (dizindeki kodek baytı ile, dolgu dahil) BCn bloklarına açar.
/// `blocks`: parçanın sanal uzunluğu / blok baytı. Başarıda 0, hatada -1 döner.
#[no_mangle]
pub extern "C" fn bcpack_decode(
    codec: u8,
    chunk: *const u8,
    chunk_len: usize,
    blocks: usize,
    out: *mut u8,
    out_len: usize,
    err: *mut u8,
    err_len: usize,
) -> i32 {
    let r = catch_unwind(AssertUnwindSafe(|| -> Result<(), String> {
        let mode = Mode::from_codec(codec).ok_or_else(|| format!("bilinmeyen BCPack kodeği {codec:#x}"))?;
        if chunk.is_null() || out.is_null() {
            return Err("boş işaretçi".into());
        }
        let need = blocks.checked_mul(mode.block_bytes()).ok_or("taşma")?;
        if out_len < need {
            return Err("çıktı tamponu küçük".into());
        }
        let src = unsafe { std::slice::from_raw_parts(chunk, chunk_len) };
        let window = bcpack::bc1::Window::default_table();
        let quads = bcpack::bc1::QuadTable::default_table();
        let d = bcpack::decode_chunk(mode, src, blocks, &window, &quads).map_err(|e| e.to_string())?;
        if d.blocks.len() != need {
            return Err(format!("beklenmeyen çıktı boyutu {} (beklenen {need})", d.blocks.len()));
        }
        unsafe { std::ptr::copy_nonoverlapping(d.blocks.as_ptr(), out, need) };
        Ok(())
    }));
    match r {
        Ok(Ok(())) => 0,
        Ok(Err(e)) => {
            write_err(err, err_len, &e);
            -1
        }
        Err(_) => {
            write_err(err, err_len, "BCPack çözücüsü beklenmedik şekilde durdu");
            -1
        }
    }
}

/// BC6H bloklarını (satır satır, bw x bh) ton eşlemeli 8 bit RGBA önizlemeye çevirir.
#[no_mangle]
pub extern "C" fn bcpack_bc6h_rgba(
    blocks: *const u8,
    blocks_len: usize,
    bw: usize,
    bh: usize,
    w: usize,
    h: usize,
    signed: i32,
    out: *mut u8,
    out_len: usize,
) -> i32 {
    let r = catch_unwind(AssertUnwindSafe(|| -> Option<()> {
        if blocks.is_null() || out.is_null() {
            return None;
        }
        let src = unsafe { std::slice::from_raw_parts(blocks, blocks_len) };
        let px = bcpack::pixels::bc6h_to_rgba(src, bw, bh, w, h, signed != 0).ok()?;
        if px.len() > out_len {
            return None;
        }
        unsafe { std::ptr::copy_nonoverlapping(px.as_ptr(), out, px.len()) };
        Some(())
    }));
    matches!(r, Ok(Some(()))) as i32 - 1
}
