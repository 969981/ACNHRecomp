//! dodo_rs: Project Dodo's runtime pieces in Rust (README "Rust").
//!
//! - `tiling`: Maxwell block-linear untiling of texture uploads (runtime/src/nvn/nvn_tiling.cpp);
//! - `astc`: ASTC LDR decoding for GPUs without ASTC (runtime/src/nvn/nvn_astc.cpp);
//! - `bc`: BC1-5 and BC7 decoding for GPUs without BC (runtime/src/nvn/nvn_bc_decode.cpp).
//!
//! Each is bit-identical to the C++ it stands in for (tests/rust_compare.cpp) and spreads its work over one shared
//! thread pool (`pool`). The C ABI is in `ffi` (rust/include/dodo_rs.h); NX_RUST=0 turns it off at run time.

pub mod astc;
pub mod bc;
pub mod ffi;
pub mod pool;
pub mod tiling;

/// What `dodo_rs_version()` returns: the crate's version and what it was compiled for, e.g.
/// "dodo_rs 0.1.0 (x86_64, x86-64-v3)".
pub fn version() -> &'static std::ffi::CStr {
    static TEXT: std::sync::OnceLock<std::ffi::CString> = std::sync::OnceLock::new();
    TEXT.get_or_init(|| {
        let level = if cfg!(all(target_arch = "x86_64", target_feature = "avx2", target_feature = "fma")) {
            "x86-64-v3"
        } else if cfg!(all(target_arch = "x86_64", target_feature = "sse4.2", target_feature = "popcnt")) {
            "x86-64-v2"
        } else if cfg!(all(target_arch = "aarch64", target_feature = "aes", target_feature = "rdm")) {
            "armv8.2-a+crypto"
        } else {
            "baseline"
        };
        let text = format!("dodo_rs {} ({}, {level})", env!("CARGO_PKG_VERSION"), std::env::consts::ARCH);
        std::ffi::CString::new(text).unwrap_or_default()
    })
}
