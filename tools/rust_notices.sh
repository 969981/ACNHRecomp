#!/bin/bash
# The licence texts of the Rust code the player links (README "Rust"; rust/rust.cmake): each crate of rust/Cargo.lock
# but our own (MIT OR Apache-2.0; their LICENSE-MIT, from cargo's download of them) as LICENSE-<crate>.txt, and Rust's
# standard library (its COPYRIGHT-library.html, from the toolchain) as LICENSE-rust-std.txt. Called by the release
# scripts when the build has the Rust library in it.
# usage: tools/rust_notices.sh <folder>
cd "$(dirname "$0")/.." || exit 1
DIR=${1:?folder}
CARGO=${CARGO_HOME:-$HOME/.cargo}
command -v cygpath >/dev/null && CARGO=$(cygpath -u "$CARGO")  # Git Bash: C:\Users\... as /c/Users/...
REG=$CARGO/registry/src
# name and version of every package of the lock file but dodo_rs
awk '/^\[\[package\]\]/ {n = ""} /^name = / {gsub(/"/, "", $3); n = $3} /^version = / {gsub(/"/, "", $3); if (n != "" && n != "dodo_rs") print n, $3}' \
    rust/Cargo.lock | while read -r name version; do
  tools/copy_notice.sh "$DIR" "$name" required "$REG"/*/"$name-$version"/LICENSE-MIT* || exit 1
done || exit 1
SYSROOT=$(rustc --print sysroot 2>/dev/null)
tools/copy_notice.sh "$DIR" rust-std optional "$SYSROOT/share/doc/rust/COPYRIGHT-library.html"

