//! ASTC LDR decoding, runtime/src/nvn/nvn_astc.cpp's twin (the Khronos Data Format Specification's ASTC chapter):
//! block mode, partitions, colour endpoint modes, integer sequence encoding, weight infill, void extent. HDR endpoint
//! modes and HDR void extents decode to the error colour (magenta), as the C++ does. Every texel is bit-identical to
//! the C++ decoder's (tests/rust_compare.cpp).
//!
//! What differs is the work per block: the partition hash is computed once per block instead of once per texel, the
//! weight infill's grid positions once per (block size, weight grid) and kept per thread, and the block rows of an
//! image are spread over the pool.

use crate::pool;
use std::cell::RefCell;

/// Below this many blocks an image is decoded on the calling thread.
const SPREAD_MIN_BLOCKS: u64 = 512;

/// The error colour.
const MAGENTA: [u8; 4] = [0xFF, 0, 0xFF, 0xFF];

#[derive(Clone, Copy)]
struct Block {
    w: [u64; 2],
}

impl Block {
    /// Bits [pos, pos + n), n <= 32, least significant first.
    fn get(&self, pos: u32, n: u32) -> u32 {
        if n == 0 {
            return 0;
        }
        let v = if pos >= 64 {
            self.w[1] >> (pos - 64)
        } else if pos + n <= 64 {
            self.w[0] >> pos
        } else {
            (self.w[0] >> pos) | (self.w[1] << (64 - pos))
        };
        (v & ((1u64 << n) - 1)) as u32
    }
}

/// The 21 quantization ranges, in order: levels = (3 if trits, 5 if quints, else 1) << bits.
#[derive(Clone, Copy)]
struct Range {
    trits: bool,
    quints: bool,
    bits: u32,
}

const fn rg(trits: u8, quints: u8, bits: u32) -> Range {
    Range { trits: trits != 0, quints: quints != 0, bits }
}

#[rustfmt::skip]
const RANGES: [Range; 21] = [
    rg(0, 0, 1), rg(1, 0, 0), rg(0, 0, 2), rg(0, 1, 0), rg(1, 0, 1), rg(0, 0, 3), rg(0, 1, 1),
    rg(1, 0, 2), rg(0, 0, 4), rg(0, 1, 2), rg(1, 0, 3), rg(0, 0, 5), rg(0, 1, 3), rg(1, 0, 4),
    rg(0, 0, 6), rg(0, 1, 4), rg(1, 0, 5), rg(0, 0, 7), rg(0, 1, 5), rg(1, 0, 6), rg(0, 0, 8),
];

fn ise_bits(count: u32, r: usize) -> u32 {
    let q = RANGES[r];
    count * q.bits
        + if q.trits {
            (8 * count).div_ceil(5)
        } else if q.quints {
            (7 * count).div_ceil(3)
        } else {
            0
        }
}

#[derive(Clone, Copy, Default)]
struct IseValue {
    digit: u8, // the trit or quint
    low: u32,  // the plain bits below it
}

/// Reads the bits of one encoded sequence; bits past its end read as zero (a truncated last trit/quint block).
struct Reader<'a> {
    b: &'a Block,
    pos: u32,
    end: u32,
}

impl Reader<'_> {
    fn read(&mut self, n: u32) -> u32 {
        let have = n.min(self.end.saturating_sub(self.pos));
        let v = self.b.get(self.pos, have);
        self.pos += n;
        v
    }
}

fn bit(v: u32, i: u32) -> u32 {
    (v >> i) & 1
}

fn trits_of(t: u32) -> [u8; 5] {
    let (c, t3, t4);
    if (t >> 2) & 7 == 7 {
        c = ((t >> 5) & 7) << 2 | (t & 3);
        t4 = 2;
        t3 = 2;
    } else {
        c = t & 0x1F;
        if (t >> 5) & 3 == 3 {
            t4 = 2;
            t3 = bit(t, 7);
        } else {
            t4 = bit(t, 7);
            t3 = (t >> 5) & 3;
        }
    }
    let (t0, t1, t2);
    if c & 3 == 3 {
        t2 = 2;
        t1 = bit(c, 4);
        t0 = bit(c, 3) << 1 | (bit(c, 2) & !bit(c, 3) & 1);
    } else if (c >> 2) & 3 == 3 {
        t2 = 2;
        t1 = 2;
        t0 = c & 3;
    } else {
        t2 = bit(c, 4);
        t1 = (c >> 2) & 3;
        t0 = bit(c, 1) << 1 | (bit(c, 0) & !bit(c, 1) & 1);
    }
    [t0 as u8, t1 as u8, t2 as u8, t3 as u8, t4 as u8]
}

fn quints_of(q: u32) -> [u8; 3] {
    let (q0, q1, q2);
    if (q >> 1) & 3 == 3 && (q >> 5) & 3 == 0 {
        q2 = bit(q, 0) << 2 | (bit(q, 4) & !bit(q, 0) & 1) << 1 | (bit(q, 3) & !bit(q, 0) & 1);
        q1 = 4;
        q0 = 4;
    } else {
        let c;
        if (q >> 1) & 3 == 3 {
            q2 = 4;
            c = ((q >> 3) & 3) << 3 | ((!q >> 5) & 3) << 1 | (q & 1);
        } else {
            q2 = (q >> 5) & 3;
            c = q & 0x1F;
        }
        if c & 7 == 5 {
            q1 = 4;
            q0 = (c >> 3) & 3;
        } else {
            q1 = (c >> 3) & 3;
            q0 = c & 7;
        }
    }
    [q0 as u8, q1 as u8, q2 as u8]
}

fn ise_decode(b: &Block, pos: u32, out: &mut [IseValue], r: usize) {
    let q = RANGES[r];
    let m = q.bits;
    let count = out.len();
    let mut rd = Reader { b, pos, end: pos + ise_bits(count as u32, r) };
    if q.trits {
        for group in out.chunks_mut(5) {
            let mut low = [0u32; 5];
            let mut t = 0;
            low[0] = rd.read(m);
            t |= rd.read(2);
            low[1] = rd.read(m);
            t |= rd.read(2) << 2;
            low[2] = rd.read(m);
            t |= rd.read(1) << 4;
            low[3] = rd.read(m);
            t |= rd.read(2) << 5;
            low[4] = rd.read(m);
            t |= rd.read(1) << 7;
            let d = trits_of(t);
            for (j, v) in group.iter_mut().enumerate() {
                *v = IseValue { digit: d[j], low: low[j] };
            }
        }
    } else if q.quints {
        for group in out.chunks_mut(3) {
            let mut low = [0u32; 3];
            let mut v = 0;
            low[0] = rd.read(m);
            v |= rd.read(3);
            low[1] = rd.read(m);
            v |= rd.read(2) << 3;
            low[2] = rd.read(m);
            v |= rd.read(2) << 5;
            let d = quints_of(v);
            for (j, o) in group.iter_mut().enumerate() {
                *o = IseValue { digit: d[j], low: low[j] };
            }
        }
    } else {
        for o in out.iter_mut() {
            *o = IseValue { digit: 0, low: rd.read(m) };
        }
    }
}

fn replicate(v: u32, from: u32, to: u32) -> u32 {
    if from == 0 {
        return 0;
    }
    let mut r = 0u32;
    let mut n = 0;
    while n < to {
        let take = from.min(to - n);
        r = r << take | v >> (from - take);
        n += take;
    }
    r
}

fn unquantize_color(v: IseValue, r: usize) -> u8 {
    let q = RANGES[r];
    let m = q.bits;
    if !q.trits && !q.quints {
        return replicate(v.low, m, 8) as u8;
    }
    let a = if v.low & 1 != 0 { 0x1FF } else { 0 };
    let bits = v.low >> 1;
    let (mut b, c);
    b = 0;
    if q.trits {
        const C: [u32; 7] = [0, 204, 93, 44, 22, 11, 5];
        c = C[m as usize];
        match m {
            2 => b = (bits & 1) * 0x116, // b000b0bb0
            3 => b = bits << 7 | bits << 2 | bits,
            4 => b = bits << 6 | bits,
            5 => b = bits << 5 | bits >> 2,
            6 => b = bits << 4 | bits >> 4,
            _ => {}
        }
    } else {
        const C: [u32; 6] = [0, 113, 54, 26, 13, 6];
        c = C[m as usize];
        match m {
            2 => b = (bits & 1) * 0x10C, // b0000bb00
            3 => b = bits << 7 | bits << 1 | bits >> 1,
            4 => b = bits << 6 | bits >> 1,
            5 => b = bits << 5 | bits >> 3,
            _ => {}
        }
    }
    let t = (u32::from(v.digit) * c + b) ^ a;
    ((a & 0x80) | (t >> 2)) as u8
}

fn unquantize_weight(v: IseValue, r: usize) -> u8 {
    let q = RANGES[r];
    let m = q.bits;
    let w = if !q.trits && !q.quints {
        replicate(v.low, m, 6)
    } else if m == 0 {
        const T: [u32; 3] = [0, 32, 63];
        const Q: [u32; 5] = [0, 16, 32, 47, 63];
        if q.trits {
            T[usize::from(v.digit)]
        } else {
            Q[usize::from(v.digit)]
        }
    } else {
        let a = if v.low & 1 != 0 { 0x7F } else { 0 };
        let bits = v.low >> 1;
        let mut b = 0;
        let c;
        if q.trits {
            c = match m {
                1 => 50,
                2 => 23,
                _ => 11,
            };
            if m == 2 {
                b = (bits & 1) * 0x45; // b000b0b
            } else if m == 3 {
                b = bits << 5 | bits;
            }
        } else {
            c = if m == 1 { 28 } else { 13 };
            if m == 2 {
                b = (bits & 1) * 0x42; // b0000b0
            }
        }
        let t = (u32::from(v.digit) * c + b) ^ a;
        (a & 0x20) | (t >> 2)
    };
    (if w > 32 { w + 1 } else { w }) as u8
}

/// The weight grid (x, y), dual plane and weight range of a block mode; None for the reserved ones.
fn decode_mode(mode: u32) -> Option<(u32, u32, bool, usize)> {
    let mut r = (mode >> 4) & 1;
    let mut h = (mode >> 9) & 1;
    let mut d = (mode >> 10) & 1;
    let a = (mode >> 5) & 3;
    let (x, y);
    if mode & 3 != 0 {
        r |= (mode & 3) << 1;
        let mut b = (mode >> 7) & 3;
        match (mode >> 2) & 3 {
            0 => (x, y) = (b + 4, a + 2),
            1 => (x, y) = (b + 8, a + 2),
            2 => (x, y) = (a + 2, b + 8),
            _ => {
                b &= 1;
                if mode & 0x100 != 0 {
                    (x, y) = (b + 2, a + 2);
                } else {
                    (x, y) = (a + 2, b + 6);
                }
            }
        }
    } else {
        if (mode >> 2) & 3 == 0 {
            return None;
        }
        r |= ((mode >> 2) & 3) << 1;
        let b = (mode >> 9) & 3;
        match (mode >> 7) & 3 {
            0 => (x, y) = (12, a + 2),
            1 => (x, y) = (a + 2, 12),
            2 => {
                (x, y) = (a + 6, b + 6);
                d = 0;
                h = 0;
            }
            _ => match (mode >> 5) & 3 {
                0 => (x, y) = (6, 10),
                1 => (x, y) = (10, 6),
                _ => return None,
            },
        }
    }
    let range = r as i32 - 2 + 6 * h as i32;
    if r >= 2 && range <= 11 {
        Some((x, y, d != 0, range as usize))
    } else {
        None
    }
}

fn clamp8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

/// bit_transfer_signed: `a` becomes a signed 6-bit offset, `b` the base with a's top bit.
fn transfer(a: &mut i32, b: &mut i32) {
    *b = (*b >> 1) | (*a & 0x80);
    *a = (*a >> 1) & 0x3F;
    if *a & 0x20 != 0 {
        *a -= 0x40;
    }
}

fn set(r: i32, g: i32, b: i32, a: i32) -> [u8; 4] {
    [clamp8(r), clamp8(g), clamp8(b), clamp8(a)]
}

fn blue_contract(r: i32, g: i32, b: i32, a: i32) -> [u8; 4] {
    set((r + b) >> 1, (g + b) >> 1, b, a)
}

/// Endpoints of one partition from its colour values (0..255). None for the HDR modes.
fn endpoints(cem: u32, c: &[u8]) -> Option<[[u8; 4]; 2]> {
    let mut v = [0i32; 8];
    let n = ((cem >> 2) + 1) as usize * 2;
    for (k, x) in v.iter_mut().enumerate().take(n) {
        *x = i32::from(c[k]);
    }
    let [mut v0, mut v1, mut v2, mut v3, mut v4, mut v5, mut v6, mut v7] = v;
    Some(match cem {
        0 => [set(v0, v0, v0, 255), set(v1, v1, v1, 255)],
        1 => {
            let l0 = (v0 >> 2) | (v1 & 0xC0);
            let l1 = 255.min(l0 + (v1 & 0x3F));
            [set(l0, l0, l0, 255), set(l1, l1, l1, 255)]
        }
        4 => [set(v0, v0, v0, v2), set(v1, v1, v1, v3)],
        5 => {
            transfer(&mut v1, &mut v0);
            transfer(&mut v3, &mut v2);
            [set(v0, v0, v0, v2), set(v0 + v1, v0 + v1, v0 + v1, v2 + v3)]
        }
        6 => [set((v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, 255), set(v0, v1, v2, 255)],
        10 => [set((v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, v4), set(v0, v1, v2, v5)],
        8 | 12 => {
            let (a0, a1) = if cem == 12 { (v6, v7) } else { (255, 255) };
            if v1 + v3 + v5 >= v0 + v2 + v4 {
                [set(v0, v2, v4, a0), set(v1, v3, v5, a1)]
            } else {
                [blue_contract(v1, v3, v5, a1), blue_contract(v0, v2, v4, a0)]
            }
        }
        9 | 13 => {
            transfer(&mut v1, &mut v0);
            transfer(&mut v3, &mut v2);
            transfer(&mut v5, &mut v4);
            if cem == 13 {
                transfer(&mut v7, &mut v6);
            } else {
                v6 = 255;
                v7 = 0;
            }
            if v1 + v3 + v5 >= 0 {
                [set(v0, v2, v4, v6), set(v0 + v1, v2 + v3, v4 + v5, v6 + v7)]
            } else {
                [blue_contract(v0 + v1, v2 + v3, v4 + v5, v6 + v7), blue_contract(v0, v2, v4, v6)]
            }
        }
        _ => return None, // 2, 3, 7, 11, 14, 15: HDR
    })
}

fn hash52(mut p: u32) -> u32 {
    p ^= p >> 15;
    p = p.wrapping_sub(p << 17);
    p = p.wrapping_add(p << 7);
    p = p.wrapping_add(p << 4);
    p ^= p >> 5;
    p = p.wrapping_add(p << 16);
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    p
}

/// The partition pattern of one block: the spec's per-texel function with everything that depends only on the
/// seed and the partition count computed once (z = 0: 2D textures).
struct Partitioner {
    s: [u32; 8],
    add: [u32; 4],
    count: u32,
    small: bool,
}

impl Partitioner {
    fn new(seed: u32, count: u32, small: bool) -> Self {
        let seed = seed + (count - 1) * 1024;
        let rnum = hash52(seed);
        let mut s = [
            rnum & 0xF,
            (rnum >> 4) & 0xF,
            (rnum >> 8) & 0xF,
            (rnum >> 12) & 0xF,
            (rnum >> 16) & 0xF,
            (rnum >> 20) & 0xF,
            (rnum >> 24) & 0xF,
            (rnum >> 28) & 0xF,
        ];
        for v in &mut s {
            *v *= *v;
        }
        let (sh1, sh2) = if seed & 1 != 0 {
            (if seed & 2 != 0 { 4 } else { 5 }, if count == 3 { 6 } else { 5 })
        } else {
            (if count == 3 { 6 } else { 5 }, if seed & 2 != 0 { 4 } else { 5 })
        };
        for (k, v) in s.iter_mut().enumerate() {
            *v >>= if k & 1 != 0 { sh2 } else { sh1 };
        }
        // s[8..12] multiply z, which is 0 here.
        Partitioner { s, add: [rnum >> 14, rnum >> 10, rnum >> 6, rnum >> 2], count, small }
    }

    fn of(&self, x: u32, y: u32) -> usize {
        let (x, y) = if self.small { (x << 1, y << 1) } else { (x, y) };
        let s = &self.s;
        let a = (s[0] * x + s[1] * y + self.add[0]) & 0x3F;
        let b = (s[2] * x + s[3] * y + self.add[1]) & 0x3F;
        let c = if self.count < 3 { 0 } else { (s[4] * x + s[5] * y + self.add[2]) & 0x3F };
        let d = if self.count < 4 { 0 } else { (s[6] * x + s[7] * y + self.add[3]) & 0x3F };
        if a >= b && a >= c && a >= d {
            0
        } else if b >= c && b >= d {
            1
        } else if c >= d {
            2
        } else {
            3
        }
    }
}

/// One texel's place in the weight grid: the four grid points (as indices of the grid) and their weights.
#[derive(Clone, Copy, Default)]
struct Infill {
    at: [u8; 4], // grid indices (at most 64 weights)
    w: [u8; 4],
    s: u8, // the texel's column and row
    t: u8,
}

/// The weight infill of a block size and weight grid, which many blocks of an image share.
struct InfillTable {
    key: (u32, u32, u32, u32),
    texels: Vec<Infill>,
}

impl InfillTable {
    fn new(bw: u32, bh: u32, wx: u32, wy: u32) -> Self {
        let (bwi, bhi, wxi, wyi) = (bw as i32, bh as i32, wx as i32, wy as i32);
        let ds = (1024 + bwi / 2) / (bwi - 1);
        let dt = (1024 + bhi / 2) / (bhi - 1);
        let mut texels = Vec::with_capacity((bw * bh) as usize);
        for t in 0..bhi {
            for s in 0..bwi {
                let gs = (ds * s * (wxi - 1) + 32) >> 6;
                let gt = (dt * t * (wyi - 1) + 32) >> 6;
                let (js, fs) = ((gs >> 4).min(wxi - 1), gs & 15);
                let (jt, ft) = ((gt >> 4).min(wyi - 1), gt & 15);
                let w11 = (fs * ft + 8) >> 4;
                let (w10, w01) = (ft - w11, fs - w11);
                let w00 = 16 - fs - ft + w11;
                let s1 = (js + 1).min(wxi - 1);
                let t1 = (jt + 1).min(wyi - 1);
                let idx = |x: i32, y: i32| (y * wxi + x) as u8;
                texels.push(Infill {
                    at: [idx(js, jt), idx(s1, jt), idx(js, t1), idx(s1, t1)],
                    w: [w00 as u8, w01 as u8, w10 as u8, w11 as u8],
                    s: s as u8,
                    t: t as u8,
                });
            }
        }
        InfillTable { key: (bw, bh, wx, wy), texels }
    }
}

thread_local! {
    /// The last infill table this thread used: an image's blocks mostly share one weight grid.
    static INFILL: RefCell<Option<InfillTable>> = const { RefCell::new(None) };
}

fn error_block(rgba: &mut [u8]) -> bool {
    for t in rgba.chunks_exact_mut(4) {
        t.copy_from_slice(&MAGENTA);
    }
    false
}

/// One 16-byte block of bw x bh texels (2..12) into bw * bh RGBA8 texels, rows of bw. `srgb`: the sRGB decode mode.
/// Invalid and HDR blocks decode to magenta; false for those.
pub fn decode_block(src: &[u8; 16], bw: u32, bh: u32, srgb: bool, rgba: &mut [u8]) -> bool {
    let rgba = &mut rgba[..(bw * bh * 4) as usize];
    let b = Block {
        w: [
            u64::from_le_bytes(src[0..8].try_into().expect("8 bytes")),
            u64::from_le_bytes(src[8..16].try_into().expect("8 bytes")),
        ],
    };
    let mode = b.get(0, 11);
    if mode & 0x1FF == 0x1FC {
        // void extent: one colour (the extent coordinates are only a hint)
        if mode & 0x200 != 0 {
            return error_block(rgba); // HDR
        }
        let c: [u8; 4] = std::array::from_fn(|k| (b.get(64 + 16 * k as u32, 16) >> 8) as u8);
        for t in rgba.chunks_exact_mut(4) {
            t.copy_from_slice(&c);
        }
        return true;
    }
    let Some((wx, wy, dual, wrange)) = decode_mode(mode) else {
        return error_block(rgba);
    };
    if wx > bw || wy > bh {
        return error_block(rgba);
    }
    let partitions = b.get(11, 2) + 1;
    let planes = if dual { 2 } else { 1 };
    let nweights = wx * wy * planes;
    if nweights > 64 {
        return error_block(rgba);
    }
    let wbits = ise_bits(nweights, wrange);
    if !(24..=96).contains(&wbits) || (dual && partitions == 4) {
        return error_block(rgba);
    }
    let mut below = 128 - wbits;
    let mut color_start = 17;
    let mut cem = [0u32; 4];
    let mut seed = 0;
    if partitions == 1 {
        cem[0] = b.get(13, 4);
    } else {
        seed = b.get(13, 10);
        color_start = 29;
        let enc = b.get(23, 6);
        if enc & 3 == 0 {
            for c in cem.iter_mut().take(partitions as usize) {
                *c = enc >> 2;
            }
        } else {
            let extra = 3 * partitions - 4;
            below -= extra;
            let all = enc >> 2 | b.get(below, extra) << 4;
            let base = (enc & 3) - 1;
            for (p, c) in cem.iter_mut().enumerate().take(partitions as usize) {
                let p = p as u32;
                *c = (((all >> p) & 1) + base) << 2 | ((all >> (partitions + 2 * p)) & 3);
            }
        }
    }
    let mut ccs = 0;
    if dual {
        below -= 2;
        ccs = b.get(below, 2);
    }
    let ncolors: u32 = cem.iter().take(partitions as usize).map(|c| ((c >> 2) + 1) * 2).sum();
    if ncolors > 18 || below < color_start {
        return error_block(rgba);
    }
    let Some(crange) = (0..=20usize).rev().find(|&r| ise_bits(ncolors, r) <= below - color_start) else {
        return error_block(rgba);
    };
    if crange < 4 {
        return error_block(rgba); // fewer than 6 levels: not a legal encoding
    }
    let mut cv = [IseValue::default(); 18];
    ise_decode(&b, color_start, &mut cv[..ncolors as usize], crange);
    let mut colors = [0u8; 18];
    for (c, v) in colors.iter_mut().zip(&cv[..ncolors as usize]) {
        *c = unquantize_color(*v, crange);
    }
    let mut ep = [[[0u8; 4]; 2]; 4];
    let mut at = 0usize;
    for p in 0..partitions as usize {
        let Some(e) = endpoints(cem[p], &colors[at..]) else {
            return error_block(rgba);
        };
        ep[p] = e;
        at += ((cem[p] >> 2) + 1) as usize * 2;
    }

    // The weights are stored from bit 127 down.
    let rev = Block { w: [b.w[1].reverse_bits(), b.w[0].reverse_bits()] };
    let mut wv = [IseValue::default(); 64];
    ise_decode(&rev, 0, &mut wv[..nweights as usize], wrange);
    let mut w = [[0u8; 64]; 2]; // per plane, in grid order
    for (k, v) in wv[..nweights as usize].iter().enumerate() {
        w[k % planes as usize][k / planes as usize] = unquantize_weight(*v, wrange);
    }

    let part = (partitions > 1).then(|| Partitioner::new(seed, partitions, bw * bh < 31));
    // Endpoints widened once: srgb ? e << 8 | 0x80 : e * 257.
    let mut wide = [[[0u32; 4]; 2]; 4];
    for (p, pair) in ep.iter().enumerate().take(partitions as usize) {
        for e in 0..2 {
            for c in 0..4 {
                let v = u32::from(pair[e][c]);
                wide[p][e][c] = if srgb { v << 8 | 0x80 } else { v * 257 };
            }
        }
    }
    INFILL.with(|cell| {
        let mut cache = cell.borrow_mut();
        if cache.as_ref().map(|t| t.key) != Some((bw, bh, wx, wy)) {
            *cache = Some(InfillTable::new(bw, bh, wx, wy));
        }
        let table = cache.as_ref().expect("made above");
        for (inf, o) in table.texels.iter().zip(rgba.chunks_exact_mut(4)) {
            // Grid indices are < 64 (at most 64 weights): the masks only spare the bounds checks.
            let infill = |g: &[u8; 64]| {
                let sum = u32::from(g[usize::from(inf.at[0]) & 63]) * u32::from(inf.w[0])
                    + u32::from(g[usize::from(inf.at[1]) & 63]) * u32::from(inf.w[1])
                    + u32::from(g[usize::from(inf.at[2]) & 63]) * u32::from(inf.w[2])
                    + u32::from(g[usize::from(inf.at[3]) & 63]) * u32::from(inf.w[3]);
                (sum + 8) >> 4
            };
            let pw = [infill(&w[0]), if dual { infill(&w[1]) } else { 0 }];
            let p = part.as_ref().map_or(0, |pt| pt.of(u32::from(inf.s), u32::from(inf.t)));
            for c in 0..4 {
                let wt = if dual && c as u32 == ccs { pw[1] } else { pw[0] };
                let (c0, c1) = (wide[p & 3][0][c], wide[p & 3][1][c]); // p < 4: no bounds check
                o[c] = (((c0 * (64 - wt) + c1 * wt + 32) >> 6) >> 8) as u8;
            }
        }
    });
    true
}

/// Parameters `decode_image` refuses (the C++ keeps them).
#[derive(Debug, PartialEq, Eq)]
pub struct BadImage;

/// `nx::nvn::astc_decode_image`: rows of ceil(width / bw) blocks, `slices` images, into RGBA8 rows of `width`
/// texels. Returns the number of invalid blocks.
#[allow(clippy::too_many_arguments)] // nx::nvn::astc_decode_image's own parameters
pub fn decode_image(
    blocks: &[u8],
    width: u32,
    height: u32,
    slices: u32,
    bw: u32,
    bh: u32,
    srgb: bool,
    rgba: &mut [u8],
) -> Result<u64, BadImage> {
    if !(2..=12).contains(&bw) || !(2..=12).contains(&bh) {
        return Err(BadImage);
    }
    if width == 0 || height == 0 || slices == 0 {
        return Ok(0);
    }
    let (bx, by) = (width.div_ceil(bw) as usize, height.div_ceil(bh) as usize);
    let n_blocks = (bx as u64) * (by as u64) * u64::from(slices);
    let row_bytes = width as usize * 4;
    let slice_bytes = (row_bytes as u64).checked_mul(u64::from(height)).ok_or(BadImage)?;
    let out_bytes = slice_bytes.checked_mul(u64::from(slices)).ok_or(BadImage)?;
    if n_blocks.checked_mul(16).ok_or(BadImage)? > blocks.len() as u64 || out_bytes > rgba.len() as u64 {
        return Err(BadImage);
    }
    let slice_bytes = usize::try_from(slice_bytes).map_err(|_| BadImage)?;
    let out_bytes = usize::try_from(out_bytes).map_err(|_| BadImage)?;
    // A task per row of blocks: it writes bh texel rows (fewer at the bottom) of its own.
    let mut tasks = Vec::with_capacity(by * slices as usize);
    for (z, slice) in rgba[..out_bytes].chunks_mut(slice_bytes).enumerate() {
        for (y, rows) in slice.chunks_mut(row_bytes * bh as usize).enumerate() {
            tasks.push((z * by + y, rows));
        }
    }
    let row_blocks = &blocks[..bx * by * slices as usize * 16];
    let parallel = pool::worth_spreading(n_blocks, SPREAD_MIN_BLOCKS);
    Ok(pool::run_tasks(tasks, parallel, |(row, out)| {
        let mut bad = 0;
        let mut texels = [0u8; 12 * 12 * 4];
        let rows = out.len() / row_bytes;
        let src = &row_blocks[row * bx * 16..][..bx * 16];
        for (x, block) in src.chunks_exact(16).enumerate() {
            let block: &[u8; 16] = block.try_into().expect("16 bytes");
            bad += u64::from(!decode_block(block, bw, bh, srgb, &mut texels));
            let w = (bw as usize).min(width as usize - x * bw as usize);
            for r in 0..rows {
                let d = &mut out[r * row_bytes + x * bw as usize * 4..][..w * 4];
                d.copy_from_slice(&texels[r * bw as usize * 4..][..w * 4]);
            }
        }
        bad
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn void_extent_ldr_and_hdr() {
        // LDR void extent: 0x1FC mode, colour (0x1234, 0x5678, 0x9ABC, 0xFFFF) -> top bytes.
        let mut blk = [0u8; 16];
        let lo: u64 = 0x1FC | (0xFFFu64 << 12); // the void-extent mode, HDR bit 9 clear, extent bits set
        blk[..8].copy_from_slice(&lo.to_le_bytes());
        let hi: u64 = 0x1234 | (0x5678 << 16) | (0x9ABC << 32) | (0xFFFF << 48);
        blk[8..].copy_from_slice(&hi.to_le_bytes());
        let mut out = [0u8; 4 * 4 * 4];
        assert!(decode_block(&blk, 4, 4, false, &mut out));
        assert!(out.chunks(4).all(|t| t == [0x12, 0x56, 0x9A, 0xFF]));
        let lo = lo | 0x200;
        blk[..8].copy_from_slice(&lo.to_le_bytes());
        assert!(!decode_block(&blk, 4, 4, false, &mut out));
        assert!(out.chunks(4).all(|t| t == MAGENTA));
    }

    #[test]
    fn reserved_mode_is_magenta() {
        let blk = [0u8; 16]; // mode 0: reserved
        let mut out = [0u8; 12 * 12 * 4];
        assert!(!decode_block(&blk, 12, 12, true, &mut out));
        assert!(out.chunks(4).all(|t| t == MAGENTA));
    }

    #[test]
    fn partition_matches_the_specs_function() {
        // The per-texel function of the C++ (and the spec), for comparison with the precomputed one.
        fn partition_of(mut seed: u32, mut x: u32, mut y: u32, count: u32, small: bool) -> usize {
            if small {
                x <<= 1;
                y <<= 1;
            }
            seed += (count - 1) * 1024;
            let rnum = hash52(seed);
            let mut s = [
                rnum & 0xF,
                (rnum >> 4) & 0xF,
                (rnum >> 8) & 0xF,
                (rnum >> 12) & 0xF,
                (rnum >> 16) & 0xF,
                (rnum >> 20) & 0xF,
                (rnum >> 24) & 0xF,
                (rnum >> 28) & 0xF,
                (rnum >> 18) & 0xF,
                (rnum >> 22) & 0xF,
                (rnum >> 26) & 0xF,
                rnum.rotate_left(2) & 0xF,
            ];
            for v in &mut s {
                *v *= *v;
            }
            let (sh1, sh2) = if seed & 1 != 0 {
                (if seed & 2 != 0 { 4 } else { 5 }, if count == 3 { 6 } else { 5 })
            } else {
                (if count == 3 { 6 } else { 5 }, if seed & 2 != 0 { 4 } else { 5 })
            };
            let sh3 = if seed & 0x10 != 0 { sh1 } else { sh2 };
            for (k, v) in s.iter_mut().enumerate().take(8) {
                *v >>= if k & 1 != 0 { sh2 } else { sh1 };
            }
            for v in s.iter_mut().skip(8) {
                *v >>= sh3;
            }
            let z = 0;
            let a = (s[0] * x + s[1] * y + s[10] * z + (rnum >> 14)) & 0x3F;
            let b = (s[2] * x + s[3] * y + s[11] * z + (rnum >> 10)) & 0x3F;
            let c = if count < 3 { 0 } else { (s[4] * x + s[5] * y + s[8] * z + (rnum >> 6)) & 0x3F };
            let d = if count < 4 { 0 } else { (s[6] * x + s[7] * y + s[9] * z + (rnum >> 2)) & 0x3F };
            if a >= b && a >= c && a >= d {
                0
            } else if b >= c && b >= d {
                1
            } else if c >= d {
                2
            } else {
                3
            }
        }
        for count in 2..=4 {
            for seed in 0..1024 {
                for small in [false, true] {
                    let p = Partitioner::new(seed, count, small);
                    for y in 0..12 {
                        for x in 0..12 {
                            assert_eq!(p.of(x, y), partition_of(seed, x, y, count, small));
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn every_texel_written_for_random_blocks() {
        let mut s = 0x1234_5678u32;
        let mut next = || {
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            s
        };
        for &(bw, bh) in &[
            (4, 4),
            (5, 4),
            (5, 5),
            (6, 5),
            (6, 6),
            (8, 5),
            (8, 6),
            (8, 8),
            (10, 5),
            (10, 6),
            (10, 8),
            (10, 10),
            (12, 10),
            (12, 12),
        ] {
            for _ in 0..2000 {
                let blk: [u8; 16] = std::array::from_fn(|_| next() as u8);
                let mut out = [0xA5u8; 12 * 12 * 4];
                decode_block(&blk, bw, bh, next() & 1 != 0, &mut out);
                assert!(out[(bw * bh * 4) as usize..].iter().all(|&v| v == 0xA5));
            }
        }
    }

    #[test]
    fn refuses_short_buffers() {
        let blocks = vec![0u8; 16 * 3];
        let mut out = vec![0u8; 10 * 4 * 4];
        assert_eq!(decode_image(&blocks, 10, 4, 1, 4, 4, false, &mut out), Ok(3));
        assert_eq!(decode_image(&blocks[..47], 10, 4, 1, 4, 4, false, &mut out), Err(BadImage));
        assert_eq!(decode_image(&blocks, 10, 4, 1, 4, 4, false, &mut out[..159]), Err(BadImage));
        assert_eq!(decode_image(&blocks, 10, 4, 1, 1, 4, false, &mut out), Err(BadImage));
    }
}
