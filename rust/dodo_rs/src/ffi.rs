//! The C ABI (rust/include/dodo_rs.h). The only `unsafe` of the crate is here: turning the caller's pointers and
//! lengths into slices. Every entry point returns 0 when it did the work and nonzero otherwise (the C++ then does it):
//! null pointers, parameters the decoders refuse, and panics, which are caught here rather than unwound into C++.

use crate::{astc, bc, pool, tiling};
use std::ffi::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};

const OK: i32 = 0;
const REFUSED: i32 = 1;
const PANICKED: i32 = 2;

/// Runs `f`, a panic becoming PANICKED.
fn guarded(f: impl FnOnce() -> i32) -> i32 {
    catch_unwind(AssertUnwindSafe(f)).unwrap_or(PANICKED)
}

/// A slice from a C pointer and length; an empty slice for a zero length (whatever the pointer).
///
/// # Safety
/// `ptr` must be valid for reads of `len` bytes for the call's duration, and not written by anyone meanwhile.
unsafe fn input<'a>(ptr: *const u8, len: usize) -> Option<&'a [u8]> {
    if len == 0 {
        return Some(&[]);
    }
    if ptr.is_null() {
        return None;
    }
    // SAFETY: the caller promises `len` readable bytes at `ptr` (the header's contract), not mutated during the call.
    Some(unsafe { std::slice::from_raw_parts(ptr, len) })
}

/// A mutable slice from a C pointer and length.
///
/// # Safety
/// `ptr` must be valid for writes of `len` bytes for the call's duration, and not accessed by anyone else meanwhile
/// (in particular, it must not overlap any input).
unsafe fn output<'a>(ptr: *mut u8, len: usize) -> Option<&'a mut [u8]> {
    if len == 0 {
        return Some(&mut []);
    }
    if ptr.is_null() {
        return None;
    }
    // SAFETY: the caller promises `len` writable bytes at `ptr`, exclusively ours until we return.
    Some(unsafe { std::slice::from_raw_parts_mut(ptr, len) })
}

#[no_mangle]
pub extern "C" fn dodo_rs_enabled() -> i32 {
    i32::from(pool::enabled())
}

#[no_mangle]
pub extern "C" fn dodo_rs_threads() -> u32 {
    guarded(|| i32::try_from(pool::threads()).unwrap_or(i32::MAX)) as u32
}

#[no_mangle]
pub extern "C" fn dodo_rs_set_parallel(on: i32) {
    pool::set_parallel(on != 0);
}

#[no_mangle]
pub extern "C" fn dodo_rs_version() -> *const c_char {
    crate::version().as_ptr()
}

/// # Safety
/// As `dodo_deswizzle_levels` in dodo_rs.h: `tiled`, `dst` and `levels` valid for their lengths, `dst` not overlapping
/// the others.
#[no_mangle]
pub unsafe extern "C" fn dodo_deswizzle_levels(
    tiled: *const u8,
    tiled_len: usize,
    dst: *mut u8,
    dst_len: usize,
    levels: *const tiling::Level,
    level_count: usize,
    layers: u32,
    tiled_layer_stride: u64,
    bytes_per_block: u32,
) -> i32 {
    guarded(|| {
        // SAFETY: the header's contract, passed on.
        let (Some(src), Some(out)) = (unsafe { input(tiled, tiled_len) }, unsafe { output(dst, dst_len) }) else {
            return REFUSED;
        };
        let levels: &[tiling::Level] = if level_count == 0 {
            &[]
        } else if levels.is_null() {
            return REFUSED;
        } else {
            // SAFETY: `levels` points to `level_count` DodoLevel structs; tiling::Level is #[repr(C)] with the same
            // fields in the same order.
            unsafe { std::slice::from_raw_parts(levels, level_count) }
        };
        match tiling::deswizzle_levels(src, out, levels, layers, tiled_layer_stride, bytes_per_block) {
            Ok(()) => OK,
            Err(_) => REFUSED,
        }
    })
}

/// # Safety
/// As `dodo_deswizzle_block_linear` in dodo_rs.h.
#[no_mangle]
pub unsafe extern "C" fn dodo_deswizzle_block_linear(
    src: *const u8,
    src_len: usize,
    dst: *mut u8,
    dst_len: usize,
    width_blocks: u32,
    height_blocks: u32,
    depth: u32,
    bytes_per_block: u32,
    block_height_gobs: u32,
    block_depth_gobs: u32,
) -> i32 {
    guarded(|| {
        // SAFETY: the header's contract, passed on.
        let (Some(s), Some(d)) = (unsafe { input(src, src_len) }, unsafe { output(dst, dst_len) }) else {
            return REFUSED;
        };
        match tiling::deswizzle_block_linear(
            s,
            d,
            width_blocks,
            height_blocks,
            depth,
            bytes_per_block,
            block_height_gobs,
            block_depth_gobs,
        ) {
            Ok(()) => OK,
            Err(_) => REFUSED,
        }
    })
}

/// # Safety
/// As `dodo_astc_decode_image` in dodo_rs.h; `invalid` null or valid for one write.
#[no_mangle]
pub unsafe extern "C" fn dodo_astc_decode_image(
    blocks: *const u8,
    blocks_len: usize,
    width: u32,
    height: u32,
    slices: u32,
    bw: u32,
    bh: u32,
    srgb: i32,
    rgba: *mut u8,
    rgba_len: usize,
    invalid: *mut u64,
) -> i32 {
    guarded(|| {
        // SAFETY: the header's contract, passed on.
        let (Some(src), Some(out)) = (unsafe { input(blocks, blocks_len) }, unsafe { output(rgba, rgba_len) }) else {
            return REFUSED;
        };
        match astc::decode_image(src, width, height, slices, bw, bh, srgb != 0, out) {
            Ok(bad) => {
                if !invalid.is_null() {
                    // SAFETY: non-null, and the caller promises it is valid for one write.
                    unsafe { invalid.write(bad) };
                }
                OK
            }
            Err(_) => REFUSED,
        }
    })
}

/// # Safety
/// As `dodo_bc_decode` in dodo_rs.h.
#[no_mangle]
pub unsafe extern "C" fn dodo_bc_decode(
    kind: u32,
    blocks: *const u8,
    blocks_len: usize,
    width: u32,
    height: u32,
    slices: u32,
    out: *mut u8,
    out_len: usize,
) -> i32 {
    guarded(|| {
        let Some(kind) = bc::Kind::from_u32(kind) else {
            return REFUSED;
        };
        // SAFETY: the header's contract, passed on.
        let (Some(src), Some(dst)) = (unsafe { input(blocks, blocks_len) }, unsafe { output(out, out_len) }) else {
            return REFUSED;
        };
        match bc::decode(kind, src, width, height, slices, dst) {
            Ok(()) => OK,
            Err(_) => REFUSED,
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn null_pointers_are_refused() {
        let mut out = [0u8; 64];
        // SAFETY: null pointers with nonzero lengths, which the entry points must refuse without reading.
        unsafe {
            assert_eq!(dodo_bc_decode(9, std::ptr::null(), 16, 4, 4, 1, out.as_mut_ptr(), 64), REFUSED);
            assert_eq!(dodo_bc_decode(9, [0u8; 16].as_ptr(), 16, 4, 4, 1, std::ptr::null_mut(), 64), REFUSED);
            assert_eq!(dodo_bc_decode(0, [0u8; 16].as_ptr(), 16, 4, 4, 1, out.as_mut_ptr(), 64), REFUSED);
            let mut bad = 0;
            assert_eq!(
                dodo_astc_decode_image(std::ptr::null(), 16, 4, 4, 1, 4, 4, 0, out.as_mut_ptr(), 64, &mut bad),
                REFUSED
            );
            assert_eq!(
                dodo_deswizzle_levels(std::ptr::null(), 512, out.as_mut_ptr(), 64, std::ptr::null(), 1, 1, 0, 4),
                REFUSED
            );
        }
    }

    #[test]
    fn work_is_done_through_the_abi() {
        let blk = [0u8; 16]; // ASTC reserved mode: magenta, one invalid block
        let mut out = [0u8; 64];
        let mut bad = 0;
        // SAFETY: valid pointers and lengths.
        let r = unsafe { dodo_astc_decode_image(blk.as_ptr(), 16, 4, 4, 1, 4, 4, 0, out.as_mut_ptr(), 64, &mut bad) };
        assert_eq!((r, bad), (OK, 1));
        assert!(out.chunks(4).all(|t| t == [0xFF, 0, 0xFF, 0xFF]));
        assert_eq!(guarded(|| panic!("caught")), PANICKED);
    }

    #[test]
    fn version_names_the_crate() {
        // SAFETY: a NUL-terminated static string.
        let v = unsafe { std::ffi::CStr::from_ptr(dodo_rs_version()) };
        assert!(v.to_str().unwrap().starts_with("dodo_rs "));
    }
}
