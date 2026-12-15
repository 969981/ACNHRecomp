//! The switch (NX_RUST) and the thread pool every function shares.
//!
//! The pool is the crate's own (not rayon's global one), made at first use with NX_RUST_THREADS threads, else one per
//! logical CPU. Its threads sleep when there is no work. A call that runs on it blocks the calling thread (the
//! renderer's replay thread) until every piece is done, as the C++ it replaces did.

use rayon::prelude::*;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::OnceLock;

static ENABLED: OnceLock<bool> = OnceLock::new();
static POOL: OnceLock<Option<rayon::ThreadPool>> = OnceLock::new();
static PARALLEL: AtomicBool = AtomicBool::new(true);

/// NX_RUST=0 (or off, false, no): the C++ paths, for A/B comparisons. Read once.
pub fn enabled() -> bool {
    *ENABLED.get_or_init(|| match std::env::var("NX_RUST") {
        Ok(v) => !matches!(v.trim().to_ascii_lowercase().as_str(), "0" | "off" | "false" | "no"),
        Err(_) => true,
    })
}

fn wanted_threads() -> usize {
    std::env::var("NX_RUST_THREADS")
        .ok()
        .and_then(|v| v.trim().parse::<usize>().ok())
        .filter(|&n| n > 0)
        .unwrap_or_else(|| std::thread::available_parallelism().map_or(1, |n| n.get()))
        .min(64)
}

fn pool() -> Option<&'static rayon::ThreadPool> {
    POOL.get_or_init(|| {
        let n = wanted_threads();
        if n <= 1 {
            return None;
        }
        // A pool that cannot be made (no threads left): every call runs on the caller's thread.
        rayon::ThreadPoolBuilder::new().num_threads(n).thread_name(|i| format!("dodo-rs-{i}")).build().ok()
    })
    .as_ref()
}

/// Threads the work is spread over (1: the calling thread only).
pub fn threads() -> usize {
    pool().map_or(1, |p| p.current_num_threads())
}

/// Benchmarks and tests: false runs every call on the calling thread.
pub fn set_parallel(on: bool) {
    PARALLEL.store(on, Ordering::Relaxed);
}

/// Whether work of `units` (bytes written, roughly) is worth spreading: below `min_units` the hand-off to the pool
/// costs more than it saves.
pub fn worth_spreading(units: u64, min_units: u64) -> bool {
    PARALLEL.load(Ordering::Relaxed) && units >= min_units && threads() > 1
}

/// Runs `f` on every task, on the pool when `parallel`, and sums what it returns. Tasks own disjoint output slices,
/// so no task sees another's writes.
pub fn run_tasks<T, F>(tasks: Vec<T>, parallel: bool, f: F) -> u64
where
    T: Send,
    F: Fn(T) -> u64 + Sync + Send,
{
    match pool() {
        Some(p) if parallel && tasks.len() > 1 => p.install(|| tasks.into_par_iter().map(&f).sum()),
        _ => tasks.into_iter().map(f).sum(),
    }
}
