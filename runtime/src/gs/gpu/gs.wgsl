struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var<storage, read> data: array<u32>;
@group(0) @binding(4) var<storage, read_write> clut: array<u32>;
@group(0) @binding(5) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(6) var<storage, read> cache: array<u32>;
@group(0) @binding(7) var<storage, read_write> decoded: array<u32>;

override SCALE: u32 = 1u;
override DECODED_ONLY: bool = false;

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;
const PSMCT16: u32 = 0x02u;
const PSMCT16S: u32 = 0x0Au;

const T_OFF32: u32 = 0u;
const T_OFFZ32: u32 = 2048u;
const T_OFF16: u32 = 4096u;
const T_OFF16S: u32 = 8192u;
const T_OFFZ16: u32 = 12288u;
const T_OFFZ16S: u32 = 16384u;
const T_OFF8: u32 = 20480u;
const T_OFF4: u32 = 28672u;

const CLUT_ENTRIES: u32 = 512u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

fn page_addr(bp: u32, bw: u32, x: u32, y: u32, pw: u32, ph: u32) -> u32 {
    let per_row = max(1u, bw * 64u / pw);
    return bp * 256u + ((x / pw) + (y / ph) * per_row) * 8192u;
}

fn locate(psm: u32, bp: u32, bw: u32, x: u32, y: u32) -> Loc {
    var a = 0u;
    var shift = 0u;
    var mask = 0xFFFFFFFFu;
    switch psm {
        case 0x30u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
        }
        case 0x31u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFFZ32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x01u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            mask = 0xFFFFFFu;
        }
        case 0x02u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x0Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFF16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x32u {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16 + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x3Au {
            a = page_addr(bp, bw, x, y, 64u, 64u) + tables[T_OFFZ16S + (y & 63u) * 64u + (x & 63u)];
            shift = (a & 2u) * 8u;
            mask = 0xFFFFu;
        }
        case 0x13u {
            a = page_addr(bp, bw, x, y, 128u, 64u) + tables[T_OFF8 + (y & 63u) * 128u + (x & 127u)];
            shift = (a & 3u) * 8u;
            mask = 0xFFu;
        }
        case 0x14u {
            let n = tables[T_OFF4 + (y & 127u) * 128u + (x & 127u)];
            a = page_addr(bp, bw, x, y, 128u, 128u) + n / 2u;
            shift = (a & 3u) * 8u + (n & 1u) * 4u;
            mask = 0xFu;
        }
        case 0x1Bu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFFu;
        }
        case 0x24u {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 24u;
            mask = 0xFu;
        }
        case 0x2Cu {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
            shift = 28u;
            mask = 0xFu;
        }
        default {
            a = page_addr(bp, bw, x, y, 64u, 32u) + tables[T_OFF32 + (y & 31u) * 64u + (x & 63u)];
        }
    }
    return Loc((a & 0x3FFFFFu) >> 2u, shift, mask);
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

// One descriptor per six-bit GS format. Bits 0..15 are the address fields
// decoded by addr(), 16..23 select a swizzle table in 2048-word units,
// and 24..31 give the right shift for the texel mask. Unknown formats
// follow the same 32-bit layout as locate(). Each row covers eight codes.
const RGBA32 = 0x00000056u;
const formats = array<u32, 64>(
    RGBA32, 0x08000056u, 0x10020266u, RGBA32, RGBA32, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, 0x10040266u, RGBA32, RGBA32, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, RGBA32, 0x180a0367u, 0x1c0e0777u, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, RGBA32, 0x1800c056u, RGBA32, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, RGBA32, RGBA32, 0x1c00c056u, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, RGBA32, RGBA32, 0x1c00e056u, RGBA32, RGBA32, RGBA32,
    0x00010056u, 0x08010056u, 0x10060266u, RGBA32, RGBA32, RGBA32, RGBA32, RGBA32,
    RGBA32, RGBA32, 0x10080266u, RGBA32, RGBA32, RGBA32, RGBA32, RGBA32,
);

fn fmt_of(psm: u32, bp: u32, bw: u32) -> Fmt {
    let v = formats[psm & 63u];
    let per_row = max(1u, (bw * 64u) >> (v & 15u));
    let table = ((v >> 16u) & 255u) << 11u;
    return Fmt(bp * 256u, per_row, table, v & 65535u, 0xffffffffu >> (v >> 24u));
}

fn addr(f: Fmt, x: u32, y: u32) -> Loc {
    let pws = f.bits & 15u;
    let phs = (f.bits >> 4u) & 15u;
    let amask = (f.bits >> 8u) & 3u;
    let nbit = (f.bits >> 10u) & 1u;
    let n = tables[f.table + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    let a = f.base + ((x >> pws) + (y >> phs) * f.per_row) * 8192u + (n >> nbit);
    return Loc((a & 0x3FFFFFu) >> 2u, (f.bits >> 11u) + (a & amask) * 8u + (n & nbit) * 4u, f.mask);
}

fn load_at(l: Loc, k: u32) -> u32 {
    return (atomicLoad(&vram[l.word * SCALE * SCALE + k]) >> l.shift) & l.mask;
}

fn read_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32) -> u32 {
    return load_at(addr(fmt_of(psm, bp, bw), x, y), k);
}

fn store(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    atomicAnd(&vram[w], ~(l.mask << l.shift));
    atomicOr(&vram[w], (value & l.mask) << l.shift);
}

fn write_sample(psm: u32, bp: u32, bw: u32, x: u32, y: u32, k: u32, value: u32) {
    store(addr(fmt_of(psm, bp, bw), x, y), k, value);
}

fn write_pixel(psm: u32, bp: u32, bw: u32, x: u32, y: u32, value: u32) {
    let l = addr(fmt_of(psm, bp, bw), x, y);
    for (var k = 0u; k < SCALE * SCALE; k = k + 1u) {
        store(l, k, value);
    }
}

fn bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = data[w] >> s;
    if (s + count > 32u) {
        v = v | (data[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}

fn cache_bits_at(offset: u32, bit: u32, count: u32) -> u32 {
    let w = offset + bit / 32u;
    let s = bit % 32u;
    var v = cache[w] >> s;
    if (s + count > 32u) {
        v = v | (cache[w + 1u] << (32u - s));
    }
    if (count == 32u) {
        return v;
    }
    return v & ((1u << count) - 1u);
}


@compute @workgroup_size(64)
fn upload(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = gid.x + gid.y * 64u * grid.x;
    if (i >= prm(2u)) {
        return;
    }
    let records = prm(0u);
    var lo = 0u;
    var hi = prm(1u);
    while (hi - lo > 1u) {
        let mid = (lo + hi) / 2u;
        if (data[records + mid * 12u + 11u] <= i) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    let r = records + lo * 12u;
    let k = i - data[r + 11u];
    let rrw = data[r + 5u];
    let p = data[r + 6u] + k;
    var row: u32;
    var col: u32;
    if ((rrw & (rrw - 1u)) == 0u) {
        let sh = countTrailingZeros(rrw);
        row = p >> sh;
        col = p & (rrw - 1u);
    } else {
        row = p / rrw;
        col = p - row * rrw;
    }
    let x = (data[r + 3u] + col) & 0x7FFu;
    let y = (data[r + 4u] + row) & 0x7FFu;
    let bpp_flags = data[r + 10u];
    let bpp = bpp_flags & 0xFFu;
    var v = 0u;
    if ((bpp_flags & 0x80000000u) != 0u) {
        v = cache_bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    } else {
        v = bits_at(data[r + 8u], data[r + 9u] + k * bpp, bpp);
    }
    write_pixel(data[r + 2u], data[r], data[r + 1u], x, y, v);
}

@compute @workgroup_size(64)
fn copy_read(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = gid.x + gid.y * 64u * grid.x;
    let w = prm(5u);
    let n = SCALE * SCALE;
    if (i >= w * prm(6u) * n) {
        return;
    }
    let pixel = i / n;
    let k = i - pixel * n;
    let row = pixel / w;
    let col = pixel - row * w;
    let x = (prm(3u) + col) & 0x7FFu;
    let y = (prm(4u) + row) & 0x7FFu;
    scratch[i] = read_sample(prm(2u), prm(0u), prm(1u), x, y, k);
}

@compute @workgroup_size(64)
fn copy_write(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = gid.x + gid.y * 64u * grid.x;
    let w = prm(5u);
    let h = prm(6u);
    let n = SCALE * SCALE;
    if (i >= w * h * n) {
        return;
    }
    let dir = prm(7u);
    let pixel = i / n;
    let k = i - pixel * n;
    let y = pixel / w;
    let x = pixel - y * w;
    var sx = x;
    var sy = y;
    if ((dir & 1u) != 0u) {
        sx = w - 1u - x;
    }
    if ((dir & 2u) != 0u) {
        sy = h - 1u - y;
    }
    write_sample(prm(2u), prm(0u), prm(1u), (prm(3u) + x) & 0x7FFu, (prm(4u) + y) & 0x7FFu, k, scratch[(sy * w + sx) * n + k]);
}

@compute @workgroup_size(256)
fn load_clut(@builtin(local_invocation_index) k: u32) {
    // A lane owns the same two entries across the entire chain. Remap
    // the source reads so no lane has to wait for another lane's writes.
    let count = prm(1u);
    var cursor = prm(0u);
    let first = data[cursor] * CLUT_ENTRIES;
    var low = clut[first + k];
    var high = clut[first + k + 256u];
    for (var n = 0u; n < count; n++) {
        let r = cursor;
        cursor = data[r + 10u];
        let dst = data[r + 1u] * CLUT_ENTRIES;
        let cbp = data[r + 2u];
        let cpsm = data[r + 3u];
        let csm = data[r + 4u];
        let csa = data[r + 5u];
        let eight = data[r + 6u] != 0u;
        if (csm != 0u) {
            // CSM2 writes 16 or 256 consecutive entries, wrapping at 512.
            let i = (k - csa * 16u) & 255u;
            if (eight || i < 16u) {
                let cf = fmt_of(cpsm, cbp, data[r + 7u]);
                let c = load_at(addr(cf, data[r + 8u] * 16u + i, data[r + 9u]), 0u);
                if (((csa * 16u + i) & 256u) == 0u) {
                    low = c;
                } else {
                    high = c;
                }
            }
        } else if (eight) {
            let j = (k & ~0x18u) | ((k & 0x08u) << 1u) | ((k & 0x10u) >> 1u);
            low = load_at(addr(fmt_of(cpsm, cbp, 1u), j & 15u, j >> 4u), 0u);
        } else if ((k >> 4u) == (csa & 15u)) {
            low = load_at(addr(fmt_of(cpsm, cbp, 1u), k & 7u, (k >> 3u) & 1u), 0u);
        }
        clut[dst + k] = low;
        clut[dst + k + 256u] = high;
    }
}

@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    let mode_h = prm(7u);
    let halved = mode_h != 0u;
    let limit_y = select(h, (h + 1u) / 2u, halved);
    if (gid.x >= w || gid.y >= limit_y) {
        return;
    }
    let psm = prm(2u);
    let sy = gid.y;
    let df = fmt_of(psm, prm(0u), prm(1u));
    let px_x = gid.x / SCALE;
    let px_y = sy / SCALE;
    let sub = (sy - px_y * SCALE) * SCALE + (gid.x - px_x * SCALE);
    var c = load_at(addr(df, prm(3u) + px_x, prm(4u) + px_y), sub);
    if (psm == PSMCT16 || psm == PSMCT16S) {
        c = ((c & 0x1Fu) << 3u) | ((c & 0x3E0u) << 6u) | ((c & 0x7C00u) << 9u);
    }
    let out = c | 0xFF000000u;
    let base = prm(8u);
    if (mode_h == 1u) {
        let oy = gid.y * 2u;
        scratch[base + oy * w + gid.x] = out;
        if (oy + 1u < h) {
            scratch[base + (oy + 1u) * w + gid.x] = out;
        }
    } else {
        scratch[base + gid.y * w + gid.x] = out;
    }
}

struct Setup {
    flags: u32,
    fbmsk: u32,
    modes: u32,
    aref: u32,
    fix: u32,
    tpsm: u32,
    tw: u32,
    th: u32,
    cpsm: u32,
    csa: u32,
    minu: u32,
    maxu: u32,
    minv: u32,
    maxv: u32,
    ta0: u32,
    ta1: u32,
    fogcol: u32,
    clut: u32,
    dec: u32,
    tf: Fmt,
}

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_ABE: u32 = 8u;
const F_FST: u32 = 16u;
const F_ZMSK: u32 = 32u;
const F_ATE: u32 = 64u;
const F_DATE: u32 = 128u;
const F_DATM: u32 = 256u;
const F_ZTE: u32 = 512u;
const F_PABE: u32 = 1024u;
const F_COLCLAMP: u32 = 2048u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;
const F_AEM: u32 = 32768u;

fn load_decode_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = data[at];
    let tbp = data[at + 12u];
    let tbw = data[at + 13u];
    s.tpsm = data[at + 14u];
    s.tw = data[at + 15u] & 0xFFu;
    s.cpsm = data[at + 16u];
    s.csa = data[at + 17u];
    let ta = data[at + 20u];
    s.ta0 = ta & 0xFFu;
    s.ta1 = (ta >> 8u) & 0xFFu;
    s.clut = data[at + 22u];
    s.tf = fmt_of(s.tpsm, tbp, tbw);
    return s;
}

fn load_setup(at: u32) -> Setup {
    var s: Setup;
    s.flags = cur_s_flags;
    s.fbmsk = cur_s_fbmsk;
    s.modes = cur_s_modes;
    if ((s.flags & F_ATE) != 0u) {
        s.aref = data[at + 8u];
    }
    if ((s.flags & F_ABE) != 0u && ((s.modes >> 16u) & 3u) >= 2u) {
        s.fix = data[at + 9u];
    }
    if ((s.flags & F_FGE) != 0u) {
        s.fogcol = data[at + 21u];
    }
    if ((s.flags & F_TME) != 0u) {
        let twh = data[at + 15u];
        s.tw = twh & 0xFFu;
        s.th = twh >> 8u;
        if (((s.modes >> 24u) & 3u) >= 2u) {
            let mu = data[at + 18u];
            s.minu = mu & 0xFFFFu;
            s.maxu = mu >> 16u;
        }
        if (((s.modes >> 26u) & 3u) >= 2u) {
            let mv = data[at + 19u];
            s.minv = mv & 0xFFFFu;
            s.maxv = mv >> 16u;
        }
        s.dec = data[at + 24u];
        if (!DECODED_ONLY && s.dec == 0xFFFFFFFFu) {
            let tbp = data[at + 12u];
            let tbw = data[at + 13u];
            s.tpsm = data[at + 14u];
            s.cpsm = data[at + 16u];
            s.csa = data[at + 17u];
            let ta = data[at + 20u];
            s.ta0 = ta & 0xFFu;
            s.ta1 = (ta >> 8u) & 0xFFu;
            s.clut = data[at + 22u];
            s.tf = fmt_of(s.tpsm, tbp, tbw);
        }
    }
    return s;
}

fn has(s: Setup, f: u32) -> bool {
    return (s.flags & f) != 0u;
}

fn mode(s: Setup, shift: u32, bits: u32) -> u32 {
    return (s.modes >> shift) & ((1u << bits) - 1u);
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
}

fn expand16(c: u32, s: Setup) -> u32 {
    let r = (c & 0x1Fu) << 3u;
    let g = ((c >> 5u) & 0x1Fu) << 3u;
    let b = ((c >> 10u) & 0x1Fu) << 3u;
    var a = s.ta0;
    if ((c & 0x8000u) != 0u) {
        a = s.ta1;
    } else if (has(s, F_AEM) && (c & 0x7FFFu) == 0u) {
        a = 0u;
    }
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
    switch m {
        case 0u {
            return v & (size - 1);
        }
        case 1u {
            return clamp(v, 0, size - 1);
        }
        case 2u {
            return clamp(v, i32(mn), i32(mx));
        }
        default {
            return i32((u32(v) & mn) | mx);
        }
    }
}

fn wrap_coord2(v0: i32, v1: i32, size: i32, m: u32, mn: u32, mx: u32) -> vec2u {
    let v = vec2i(v0, v1);
    switch m {
        case 0u {
            return vec2u(v & vec2i(size - 1));
        }
        case 1u {
            return vec2u(clamp(v, vec2i(0), vec2i(size - 1)));
        }
        case 2u {
            return vec2u(clamp(v, vec2i(i32(mn)), vec2i(i32(mx))));
        }
        default {
            return (vec2u(v) & vec2u(mn)) | vec2u(mx);
        }
    }
}

fn texel_x(s: Setup, xi: i32) -> u32 {
    return u32(wrap_coord(xi, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu));
}

fn texel_y(s: Setup, yi: i32) -> u32 {
    return u32(wrap_coord(yi, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv));
}

var<private> snapshot_lo: u32 = 0u;
var<private> snapshot_hi: u32 = 0u;
var<private> batch_fpsm: u32 = 0u;
var<private> batch_zmax: u32 = 0u;
var<private> cur_s_flags: u32 = 0u;
var<private> cur_s_modes: u32 = 0u;
var<private> cur_s_fbmsk: u32 = 0u;
var<private> fb_cache_on: bool = false;
var<private> z_cache_on: bool = false;
var<private> fb_loaded: bool = false;
var<private> fb_dirty: bool = false;
var<private> fb_word: u32 = 0u;
var<private> z_loaded: bool = false;
var<private> z_dirty: bool = false;
var<private> z_word: u32 = 0u;
var<private> fl_idx: u32 = 0u;
var<private> zl_idx: u32 = 0u;
var<private> fl_word_addr: u32 = 0u;

fn load_fb_cached(l: Loc, k: u32) -> u32 {
    if (fb_cache_on) {
        if (!fb_loaded) {
            fb_word = atomicLoad(&vram[fl_idx]);
            fb_loaded = true;
        }
        return fb_word & l.mask;
    }
    return load_at(l, k);
}

fn load_z_cached(l: Loc, k: u32) -> u32 {
    if (z_cache_on) {
        if (!z_loaded) {
            z_word = atomicLoad(&vram[zl_idx]);
            z_loaded = true;
        }
        return z_word & l.mask;
    }
    return load_at(l, k);
}

fn load_texel(l: Loc, k: u32) -> u32 {
    if (l.word >= snapshot_lo && l.word < snapshot_hi) {
        return (scratch[(l.word - snapshot_lo) * SCALE * SCALE + k] >> l.shift) & l.mask;
    }
    if (!DECODED_ONLY && fb_cache_on && fb_loaded && l.word == fl_word_addr) {
        return (fb_word >> l.shift) & l.mask;
    }
    return load_at(l, k);
}

fn fetch(s: Setup, xi: i32, yi: i32, k: u32) -> u32 {
    let x = texel_x(s, xi);
    let y = texel_y(s, yi);
    if (DECODED_ONLY || s.dec != 0xFFFFFFFFu) {
        return decoded[s.dec + (y << s.tw) + x];
    }
    return convert(s, load_texel(addr(s.tf, x, y), k));
}

fn convert(s: Setup, raw: u32) -> u32 {
    switch s.tpsm {
        case 0x00u, 0x30u {
            return raw;
        }
        case 0x01u, 0x31u {
            var a = s.ta0;
            if (has(s, F_AEM) && (raw & 0xFFFFFFu) == 0u) {
                a = 0u;
            }
            return (raw & 0xFFFFFFu) | (a << 24u);
        }
        case 0x02u, 0x0Au, 0x32u, 0x3Au {
            return expand16(raw, s);
        }
        case 0x13u, 0x1Bu {
            let e = clut[s.clut * CLUT_ENTRIES + (raw & 255u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        case 0x14u, 0x24u, 0x2Cu {
            let e = clut[s.clut * CLUT_ENTRIES + (((s.csa & 15u) * 16u + (raw & 15u)) & 511u)];
            if (s.cpsm == PSMCT32 || s.cpsm == PSMCT24) {
                return e;
            }
            return expand16(e, s);
        }
        default {
            return raw;
        }
    }
}

fn sample(s: Setup, uin: f32, vin: f32, k: u32) -> u32 {
    if (!has(s, F_BILINEAR)) {
        return fetch(s, i32(floor(uin)), i32(floor(vin)), k);
    }
    let u = uin - 0.5;
    let v = vin - 0.5;
    let x0 = i32(floor(u));
    let y0 = i32(floor(v));
    let tx = wrap_coord2(x0, x0 + 1, 1 << s.tw, mode(s, 24u, 2u), s.minu, s.maxu);
    let ty = wrap_coord2(y0, y0 + 1, 1 << s.th, mode(s, 26u, 2u), s.minv, s.maxv);
    let tx0 = tx.x;
    let tx1 = tx.y;
    let ty0 = ty.x;
    let ty1 = ty.y;
    let fx = u - f32(x0);
    let fy = v - f32(y0);
    if (DECODED_ONLY || s.dec != 0xFFFFFFFFu) {
        let r0 = s.dec + (ty0 << s.tw);
        let r1 = s.dec + (ty1 << s.tw);
        return blend4(decoded[r0 + tx0], decoded[r0 + tx1], decoded[r1 + tx0], decoded[r1 + tx1], fx, fy);
    }
    return blend4(
        convert(s, load_texel(addr(s.tf, tx0, ty0), k)),
        convert(s, load_texel(addr(s.tf, tx1, ty0), k)),
        convert(s, load_texel(addr(s.tf, tx0, ty1), k)),
        convert(s, load_texel(addr(s.tf, tx1, ty1), k)),
        fx,
        fy,
    );
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    let top = mix(unpack4x8unorm(c00), unpack4x8unorm(c10), fx);
    let bottom = mix(unpack4x8unorm(c01), unpack4x8unorm(c11), fx);
    return pack4x8unorm(mix(top, bottom, fy));
}

fn read_frame(l: Loc, k: u32) -> u32 {
    let raw = load_fb_cached(l, k);
    switch batch_fpsm {
        case 0x01u {
            return raw | 0x80000000u;
        }
        case 0x02u, 0x0Au {
            return ((raw & 0x1Fu) << 3u) | (((raw >> 5u) & 0x1Fu) << 11u) | (((raw >> 10u) & 0x1Fu) << 19u) | ((raw & 0x8000u) << 16u);
        }
        default {
            return raw;
        }
    }
}

fn pack16(v: u32) -> u32 {
    return ((v >> 3u) & 0x1Fu) | (((v >> 11u) & 0x1Fu) << 5u) | (((v >> 19u) & 0x1Fu) << 10u) | ((v >> 16u) & 0x8000u);
}

fn write_frame(l: Loc, k: u32, c: u32, mask: u32) {
    if (fb_cache_on) {
        if (batch_fpsm == 0x01u) {
            if (!fb_loaded) {
                fb_word = atomicLoad(&vram[fl_idx]);
                fb_loaded = true;
            }
            let m = mask | 0xFF000000u;
            fb_word = (c & ~m) | (fb_word & m);
        } else if (mask != 0u) {
            if (!fb_loaded) {
                fb_word = atomicLoad(&vram[fl_idx]);
                fb_loaded = true;
            }
            fb_word = (c & ~mask) | (fb_word & mask);
        } else {
            fb_word = c;
            fb_loaded = true;
        }
        fb_dirty = true;
        return;
    }
    switch batch_fpsm {
        case 0x02u, 0x0Au {
            let old = load_at(l, k);
            let m16 = pack16(mask);
            store(l, k, (pack16(c) & ~m16) | (old & m16));
        }
        case 0x01u {
            let l32 = Loc(l.word, 0u, 0xFFFFFFFFu);
            let old = load_at(l32, k);
            let m = mask | 0xFF000000u;
            store(l32, k, (c & ~m) | (old & m));
        }
        default {
            var v = c;
            if (mask != 0u) {
                let old = load_at(l, k);
                v = (c & ~mask) | (old & mask);
            }
            store(l, k, v);
        }
    }
}

struct Attr {
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    s: f32,
    t: f32,
    q: f32,
    f: f32,
    z: u32,
}

fn plot(s: Setup, k: u32, at: Attr, fl: Loc, zl: Loc, z_tested: bool) {
    let z = min(at.z, batch_zmax);

    var dst = 0u;
    var have_dst = false;
    if (has(s, F_DATE)) {
        dst = read_frame(fl, k);
        have_dst = true;
        if (((dst & 0x80000000u) != 0u) != has(s, F_DATM)) {
            return;
        }
    }

    let zte = has(s, F_ZTE);
    if (zte && !z_tested) {
        let ztst = mode(s, 8u, 2u);
        if (ztst == 0u) {
            return;
        }
        if (ztst != 1u) {
            let old = load_z_cached(zl, k) & batch_zmax;
            if ((ztst == 2u && z < old) || (ztst == 3u && z <= old)) {
                return;
            }
        }
    }

    var r = i32(at.r);
    var g = i32(at.g);
    var b = i32(at.b);
    var a = i32(at.a);
    if (has(s, F_TME)) {
        var u: f32;
        var v: f32;
        if (has(s, F_FST)) {
            u = at.s * 0.0625;
            v = at.t * 0.0625;
        } else {
            var q = at.q;
            if (q == 0.0) {
                q = 1.0;
            }
            let inv_q = 1.0 / q;
            u = at.s * inv_q * f32(1u << s.tw);
            v = at.t * inv_q * f32(1u << s.th);
        }
        let t = sample(s, u, v, k);
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = has(s, F_TCC);
        switch mode(s, 20u, 2u) {
            case 0u {
                r = clamp255((tr * r) >> 7u);
                g = clamp255((tg * g) >> 7u);
                b = clamp255((tb * b) >> 7u);
                if (tcc) {
                    a = clamp255((ta * a) >> 7u);
                }
            }
            case 1u {
                r = tr;
                g = tg;
                b = tb;
                if (tcc) {
                    a = ta;
                }
            }
            case 2u {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = clamp255(ta + a);
                }
            }
            default {
                r = clamp255(((tr * r) >> 7u) + a);
                g = clamp255(((tg * g) >> 7u) + a);
                b = clamp255(((tb * b) >> 7u) + a);
                if (tcc) {
                    a = ta;
                }
            }
        }
    }
    var write_fb = true;
    var write_z = !has(s, F_ZMSK);
    var write_alpha = true;
    if (has(s, F_ATE)) {
        let av = u32(a);
        // Each mask contains the GS alpha-test modes that pass for one
        // comparison result, indexed by the three ATST bits.
        let passing = select(select(0x3Au, 0xE2u, av > s.aref), 0x8Eu, av < s.aref);
        if ((passing & (1u << mode(s, 0u, 3u))) == 0u) {
            let fail = mode(s, 4u, 2u);
            if (fail == 0u) {
                return;
            }
            write_z = write_z && fail == 2u;
            write_fb = fail != 2u;
            write_alpha = fail != 3u;
        }
    }

    if (write_fb) {
        if (has(s, F_FGE)) {
            let f = i32(at.f);
            let fr = i32(s.fogcol & 0xFFu);
            let fg = i32((s.fogcol >> 8u) & 0xFFu);
            let fb = i32((s.fogcol >> 16u) & 0xFFu);
            r = (f * r + (255 - f) * fr) >> 8u;
            g = (f * g + (255 - f) * fg) >> 8u;
            b = (f * b + (255 - f) * fb) >> 8u;
        }
        let colclamp = has(s, F_COLCLAMP);
        if (has(s, F_ABE) && (!has(s, F_PABE) || (a & 0x80) != 0)) {
            if (!have_dst) {
                dst = read_frame(fl, k);
            }
            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));
            let cs = vec3<i32>(r, g, b);
            let ad = i32(dst >> 24u);
            let ba = mode(s, 12u, 2u);
            let bb = mode(s, 14u, 2u);
            let bc = mode(s, 16u, 2u);
            let bd = mode(s, 18u, 2u);
            let cc = select(select(i32(s.fix), ad, bc == 1u), a, bc == 0u);
            let av = select(select(vec3i(0), cd, ba == 1u), cs, ba == 0u);
            let bv = select(select(vec3i(0), cd, bb == 1u), cs, bb == 0u);
            let dv = select(select(vec3i(0), cd, bd == 1u), cs, bd == 0u);
            var o = (((av - bv) * cc) >> vec3<u32>(7u)) + dv;
            if (colclamp) {
                o = clamp(o, vec3<i32>(0), vec3<i32>(255));
            } else {
                o = o & vec3<i32>(0xFF);
            }
            r = o.x;
            g = o.y;
            b = o.z;
        } else if (!colclamp) {
            r = r & 0xFF;
            g = g & 0xFF;
            b = b & 0xFF;
        }
        var out_a = u32(a & 0xFF);
        if (has(s, F_FBA)) {
            out_a = out_a | 0x80u;
        }
        var mask = s.fbmsk;
        if (!write_alpha) {
            mask = mask | 0xFF000000u;
        }
        write_frame(fl, k, u32(r) | (u32(g) << 8u) | (u32(b) << 16u) | (out_a << 24u), mask);
    }
    if (write_z && zte) {
        if (z_cache_on) {
            if (zl.mask == 0xFFFFFFu) {
                if (!z_loaded) {
                    z_word = atomicLoad(&vram[zl_idx]);
                    z_loaded = true;
                }
                z_word = (z_word & 0xFF000000u) | (z & 0xFFFFFFu);
            } else {
                z_word = z;
                z_loaded = true;
            }
            z_dirty = true;
        } else if (zl.mask == 0xFFFFFFu) {
            let wi = zl.word * SCALE * SCALE + k;
            let old = atomicLoad(&vram[wi]);
            atomicStore(&vram[wi], (old & 0xFF000000u) | (z & 0xFFFFFFu));
        } else {
            store(zl, k, z);
        }
    }
}

const PRIM_WORDS: u32 = 13u;
const SETUP_WORDS: u32 = 25u;
// One candidate bit for each primitive in the chunk.
const WG_CHUNK: u32 = 32u;

var<workgroup> wg_tile_xy: vec2u;
var<workgroup> wg_first: u32;
var<workgroup> wg_count: u32;
var<workgroup> wg_prim: array<u32, 512u>;
var<workgroup> wg_vxy: array<vec2f, 96u>;

fn fat(i: u32) -> f32 {
    return bitcast<f32>(data[i]);
}

fn wfat(i: u32) -> f32 {
    return bitcast<f32>(wg_prim[i]);
}

fn vertex_attr(vertex: u32) -> vec4<f32> {
    let c = data[vertex];
    return vec4<f32>(f32(c & 0xFFu), f32((c >> 8u) & 0xFFu), f32((c >> 16u) & 0xFFu), f32(c >> 24u));
}

// Restore equal channels after interpolation, before integer color conversion.
fn constant_color(a: vec4<f32>, b: vec4<f32>, c: vec4<f32>, value: vec4<f32>) -> vec4<f32> {
    return select(value, a, (a == b) & (a == c));
}

fn vertex_tex(vertex: u32, fog: u32, format: u32) -> vec4<f32> {
    if (format == 0u) {
        return vec4f(0.0, 0.0, 1.0, f32(fog & 255u));
    }
    if (format == 1u) {
        let uv = data[vertex + 1u];
        return vec4f(f32(uv & 65535u), f32(uv >> 16u), 1.0, f32(fog & 255u));
    }
    return vec4f(fat(vertex + 1u), fat(vertex + 2u), fat(vertex + 3u), f32(fog & 255u));
}

fn z_at(sp: u32, d: f32) -> u32 {
    let z0 = wg_prim[sp + 1u];
    let step = floor(d);
    if (step >= 0.0) {
        return z0 + u32(min(step, f32(0xFFFFFFFFu - z0)));
    }
    return z0 - u32(min(-step, f32(z0)));
}

fn edge_in(w: f32, inclusive: u32) -> bool {
    return select(w > 0.0, w >= 0.0, inclusive != 0u);
}

fn in_box(sp: u32, xy: u32) -> bool {
    let lo = wg_prim[sp + 2u];
    let hi = wg_prim[sp + 3u];
    return (((xy - lo) | (hi - xy)) & 0x80008000u) == 0u;
}

fn in_triangle(w: vec3f, flags: u32) -> bool {
    let inclusive = flags >> 26u;
    return edge_in(w.x, inclusive & 1u) & edge_in(w.y, inclusive & 2u) & edge_in(w.z, inclusive & 4u);
}

fn triangle_weights(sp: u32, slot: u32, sx: u32, sy: u32, px: f32, py: f32) -> vec3f {
    // All 16-bit components and their differences are exact in f32.
    let v0 = wg_vxy[slot * 3u];
    let v1 = wg_vxy[slot * 3u + 1u];
    let v2 = wg_vxy[slot * 3u + 2u];
    let vx = vec3f(v0.x, v1.x, v2.x);
    let vy = vec3f(v0.y, v1.y, v2.y);
    var dx = vx - vec3<f32>(px);
    var dy = vy - vec3<f32>(py);
    var inv = wfat(sp + 10u);
    if (SCALE == 3u) {
        // Thirds cannot be represented exactly. Evaluate the edges on
        // the integer sample grid so a shared diagonal retains its tie.
        dx = vx - vec3<f32>(f32(sx));
        dy = vy - vec3<f32>(f32(sy));
        inv /= 9.0;
    }
    let w0 = (dx.y * dy.z - dx.z * dy.y) * inv;
    let w1 = (dx.z * dy.x - dx.x * dy.z) * inv;
    let c2 = (dx.x * dy.y - dx.y * dy.x) * inv;
    return vec3f(w0, w1, c2);
}

fn shade_at(sp: u32, s: Setup, x: i32, y: i32, k: u32, px: f32, py: f32, kind: u32, weights: vec3f, fl: Loc, zl: Loc,
            vertices: vec3u, fog: u32, pz: u32, z_tested: bool) {
    let format = select(0u, select(2u, 1u, has(s, F_FST)), has(s, F_TME));
    let need_color = !(has(s, F_TME) && mode(s, 20u, 2u) == 1u && has(s, F_TCC));
    var at: Attr;
    switch kind {
        case 0u {
            let w0 = weights.x;
            let w1 = weights.y;
            let w2 = 1.0 - w0 - w1;
            var c = vec4<f32>(0.0);
            if (need_color) {
                if (has(s, F_IIP)) {
                    let a = vertex_attr(vertices.x);
                    let b = vertex_attr(vertices.y);
                    let last = vertex_attr(vertices.z);
                    c = constant_color(a, b, last, a * w0 + b * w1 + last * w2);
                } else {
                    c = vertex_attr(vertices.z);
                }
            }
            var t = vec4f(0.0, 0.0, 1.0, 0.0);
            if (has(s, F_TME) || has(s, F_FGE)) {
                t = vertex_tex(vertices.x, fog, format) * w0 + vertex_tex(vertices.y, fog >> 8u, format) * w1 + vertex_tex(vertices.z, fog >> 16u, format) * w2;
            }
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, pz);
        }
        case 1u {
            let x0 = wfat(sp + 4u);
            let y0 = wfat(sp + 5u);
            let dx = wfat(sp + 6u);
            let dy = wfat(sp + 7u);
            if (SCALE > 1u) {
                let cx = f32(x);
                let cy = f32(y);
                if (cx < min(x0, x0 + dx) || cx >= max(x0, x0 + dx) || cy < min(y0, y0 + dy) || cy >= max(y0, y0 + dy)) {
                    return;
                }
            }
            var c = vec4<f32>(0.0);
            if (need_color) {
                c = vertex_attr(vertices.y);
            }
            if (!has(s, F_TME)) {
                at = Attr(c.x, c.y, c.z, c.w, 0.0, 0.0, 1.0, f32((fog >> 8u) & 255u), pz);
            } else {
                let a = vertex_tex(vertices.x, fog, format);
                let b = vertex_tex(vertices.y, fog >> 8u, format);
                var ux = px;
                var uy = py;
                if (SCALE > 1u) {
                    let direct = s.tpsm == 0x00u || s.tpsm == 0x01u || s.tpsm == 0x02u || s.tpsm == 0x0Au || s.tpsm >= 0x30u;
                    if (!has(s, F_BILINEAR) || direct) {
                        var du = b.x - a.x;
                        var dv = b.y - a.y;
                        if (has(s, F_FST)) {
                            du = du * 0.0625;
                            dv = dv * 0.0625;
                        } else {
                            var q = b.z;
                            if (q == 0.0) {
                                q = 1.0;
                            }
                            let inv_q = 1.0 / q;
                            du = du * inv_q * f32(1u << s.tw);
                            dv = dv * inv_q * f32(1u << s.th);
                        }
                        if (abs(du) >= abs(dx) * 0.999) {
                            ux = f32(x);
                        }
                        if (abs(dv) >= abs(dy) * 0.999) {
                            uy = f32(y);
                        }
                    }
                }
                var tx = 0.0;
                var ty = 0.0;
                if (dx != 0.0) {
                    tx = (ux - x0) / dx;
                }
                if (dy != 0.0) {
                    ty = (uy - y0) / dy;
                }
                at = Attr(c.x, c.y, c.z, c.w, a.x + (b.x - a.x) * tx, a.y + (b.y - a.y) * ty, b.z, b.w, pz);
            }
        }
        case 2u {
            let x0 = wfat(sp + 4u);
            let y0 = wfat(sp + 5u);
            let x1 = wfat(sp + 6u);
            let y1 = wfat(sp + 7u);
            let steps = i32(wg_prim[sp + 9u]);
            let count = max(steps, 1);
            var guess = 0;
            if (abs(x1 - x0) >= abs(y1 - y0)) {
                if (x1 != x0) {
                    guess = i32(round((px - x0) / (x1 - x0) * f32(steps)));
                }
            } else {
                guess = i32(round((py - y0) / (y1 - y0) * f32(steps)));
            }
            var hit = -1;
            for (var k = guess - 1; k <= guess + 1; k = k + 1) {
                if (k < 0 || k >= count || hit >= 0) {
                    continue;
                }
                var t = 0.0;
                if (steps != 0) {
                    t = f32(k) / f32(steps);
                }
                if (i32(round(x0 + (x1 - x0) * t)) == x && i32(round(y0 + (y1 - y0) * t)) == y) {
                    hit = k;
                }
            }
            if (hit < 0) {
                return;
            }
            var t = 0.0;
            if (steps != 0) {
                t = f32(hit) / f32(steps);
            }
            let a = vertex_attr(vertices.x);
            let b = vertex_attr(vertices.y);
            let c = constant_color(a, b, b, a * (1.0 - t) + b * t);
            let tex = vertex_tex(vertices.x, fog, format) * (1.0 - t) + vertex_tex(vertices.y, fog >> 8u, format) * t;
            at = Attr(c.x, c.y, c.z, c.w, tex.x, tex.y, tex.z, tex.w, z_at(sp, wfat(sp + 8u) * t));
        }
        default {
            if (x != i32(wg_prim[sp + 4u]) || y != i32(wg_prim[sp + 5u])) {
                return;
            }
            let c = vertex_attr(vertices.x);
            let t = vertex_tex(vertices.x, fog, format);
            at = Attr(c.x, c.y, c.z, c.w, t.x, t.y, t.z, t.w, wg_prim[sp + 1u]);
        }
    }
    plot(s, k, at, fl, zl, z_tested);
}

@compute @workgroup_size(64)
fn decode(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = gid.x + gid.y * 64u * grid.x;
    let total = prm(2u);
    if (i >= total) {
        return;
    }
    let records = prm(0u);
    let count = prm(1u);
    var lo = 0u;
    var hi = count;
    while (lo + 1u < hi) {
        let mid = (lo + hi) >> 1u;
        if (i < data[records + mid * 4u + 3u]) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    let rec = records + lo * 4u;
    let local_i = i - data[rec + 3u];
    let s = load_decode_setup(data[rec]);
    let x = local_i & ((1u << s.tw) - 1u);
    let y = local_i >> s.tw;
    decoded[data[rec + 1u] + local_i] = convert(s, load_at(addr(s.tf, x, y), 0u));
}

@compute @workgroup_size(64)
fn snapshot(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = gid.x + gid.y * 64u * grid.x;
    if (i >= prm(1u)) {
        return;
    }
    scratch[i] = atomicLoad(&vram[prm(0u) * SCALE * SCALE + i]);
}

@compute @workgroup_size(64)
fn resolve(@builtin(global_invocation_id) gid: vec3<u32>, @builtin(num_workgroups) grid: vec3u) {
    let i = prm(0u) + gid.x + gid.y * 64u * grid.x;
    if (i >= 1048576u) {
        return;
    }
    scratch[i] = atomicLoad(&vram[i * SCALE * SCALE]);
}

@compute @workgroup_size(16, 16)
fn raster(@builtin(workgroup_id) wid: vec3<u32>, @builtin(local_invocation_id) lid: vec3<u32>,
          @builtin(num_workgroups) grid: vec3u) {
    let index = wid.x + wid.y * grid.x;
    let grid_mode = prm(7u) & 3u;
    let no_wrap = (prm(7u) & 4u) != 0u;
    let direct = grid_mode == 2u;
    if (!direct && index >= prm(3u)) {
        return;
    }
    if (lid.x == 0u && lid.y == 0u) {
        if (direct) {
            wg_tile_xy = wid.xy + vec2u(prm(0u) & 0xFFFFu, prm(0u) >> 16u);
            wg_first = 0u;
            // Direct grids carry the primitive count instead of a list offset.
            wg_count = prm(4u);
        } else if (SCALE == 1u && grid_mode == 1u) {
            let tile = prm(0u) + index;
            let header = data[tile];
            wg_tile_xy = vec2u(header & 127u, (header >> 7u) & 127u);
            let f = header >> 14u;
            wg_first = f;
            wg_count = (data[tile + 1u] >> 14u) - f;
        } else {
            let tile = prm(0u) + index * 2u;
            let origin = data[tile];
            wg_tile_xy = vec2u(origin & 0xFFFFu, origin >> 16u);
            let f = data[tile + 1u];
            wg_first = f;
            wg_count = data[tile + 3u] - f;
        }
    }
    let count = workgroupUniformLoad(&wg_count);
    let tile_xy = wg_tile_xy;
    let first = wg_first;
    let sx = tile_xy.x * 16u + lid.x;
    let sy = tile_xy.y * 16u + lid.y;
    let ux = sx / SCALE;
    let uy = sy / SCALE;
    let rx = sx - ux * SCALE;
    let ry = sy - uy * SCALE;
    let x = i32(ux);
    let y = i32(uy);
    let k = ry * SCALE + rx;
    let px = f32(x) + f32(rx) / f32(SCALE);
    let py = f32(y) + f32(ry) / f32(SCALE);
    let lists = prm(4u);
    let prims = prm(1u);
    let setups = prm(2u);
    let attributes = prm(8u);
    // The CPU clips inclusive bounds to the scissor and the 11-bit GS grid.
    // Each difference fits in a signed half-word. A borrow from x can
    // change y only when x is already outside and its sign bit rejects it.
    let xy = u32(x) | (u32(y) << 16u);
    // gpu::draw ends the batch when the frame or depth target changes.
    // Only addresses are invariant. Read the current values for each hit.
    let fbw = data[setups + 2u];
    batch_fpsm = data[setups + 3u];
    let ff = fmt_of(batch_fpsm, data[setups + 1u], fbw);
    let zf = fmt_of(data[setups + 6u], data[setups + 5u], fbw);
    batch_zmax = data[setups + 23u];
    let fl = addr(ff, u32(x), u32(y));
    let zl = addr(zf, u32(x), u32(y));
    snapshot_lo = prm(5u);
    snapshot_hi = prm(6u);
    fl_idx = fl.word * SCALE * SCALE + k;
    zl_idx = zl.word * SCALE * SCALE + k;
    fl_word_addr = fl.word;
    fb_cache_on = (DECODED_ONLY || no_wrap) && fl.mask >= 0xFFFFFFu && fl.word != zl.word;
    z_cache_on = (DECODED_ONLY || no_wrap) && zl.mask >= 0xFFFFFFu && fl.word != zl.word;
    fb_loaded = false;
    fb_dirty = false;
    z_loaded = false;
    z_dirty = false;
    for (var base = 0u; base < count; base = base + WG_CHUNK) {
        let chunk_n = min(WG_CHUNK, count - base);
        for (var s = lid.y; s < chunk_n; s = s + 16u) {
            let h = first + base + s;
            var p = prims;
            if (direct) {
                p += h * PRIM_WORDS;
            } else {
                p += ((data[lists + (h >> 1u)] >> ((h & 1u) * 16u)) & 0xFFFFu) * PRIM_WORDS;
            }
            let dst = s * 16u;
            if (lid.x < PRIM_WORDS) {
                let w = data[p + lid.x];
                wg_prim[dst + lid.x] = w;
                if (lid.x >= 4u && lid.x <= 6u) {
                    let origin = data[p + 7u];
                    let vx = (f32(w & 65535u) - f32(origin & 65535u)) * 0.0625;
                    let vy = (f32(w >> 16u) - f32(origin >> 16u)) * 0.0625;
                    if (SCALE == 3u) {
                        wg_vxy[s * 3u + (lid.x - 4u)] = vec2f(vx * 3.0, vy * 3.0);
                    } else {
                        wg_vxy[s * 3u + (lid.x - 4u)] = vec2f(vx, vy);
                    }
                }
            } else {
                let setup_at = setups + (data[p] & 65535u) * SETUP_WORDS;
                let off = select(select(0u, 7u, lid.x == 14u), 4u, lid.x == 15u);
                wg_prim[dst + lid.x] = data[setup_at + off];
            }
        }
        workgroupBarrier();
        // Dense tiles mix many small triangles. Compact the candidates at
        // each pixel before entering the longer shading loop. A low bit is
        // an earlier primitive, so clearing it preserves color/depth order.
        var hits = 0u;
        if (DECODED_ONLY) {
            for (var i = 0u; i < chunk_n; i++) {
                let sp = i * 16u;
                let inside = in_box(sp, xy);
                hits |= select(0u, 1u << i, inside);
            }
            // Keep coverage separate from shading so neighboring lanes
            // can process their surviving fragments together. Interpolate
            // again below instead of storing up to 32 weights per pixel.
            var check = hits;
            while (check != 0u) {
                let j = firstTrailingBit(check);
                check &= check - 1u;
                let sp = j * 16u;
                let flags = wg_prim[sp + 11u];
                if (((flags >> 24u) & 3u) == 0u) {
                    let w = triangle_weights(sp, j, sx, sy, px, py);
                    if (!in_triangle(w, flags)) {
                        hits &= ~(1u << j);
                    }
                }
            }
        }
        var index = 0u;
        loop {
            var j = index;
            if (DECODED_ONLY) {
                if (hits == 0u) { break; }
                j = firstTrailingBit(hits);
                hits &= hits - 1u;
            } else {
                if (index >= chunk_n) { break; }
                index++;
                if (!in_box(j * 16u, xy)) { continue; }
            }
            let sp = j * 16u;
            let flags = wg_prim[sp + 11u];
            let kind = (flags >> 24u) & 3u;
            var weights: vec3f;
            if (kind == 0u) {
                weights = triangle_weights(sp, j, sx, sy, px, py);
                if (!DECODED_ONLY && !in_triangle(weights, flags)) { continue; }
            }
            let packed = wg_prim[sp];
            let s_flags = wg_prim[sp + 13u];
            let s_modes = wg_prim[sp + 14u];
            let scanmsk = (s_modes >> 28u) & 3u;
            if ((scanmsk == 2u && (y & 1) == 0) || (scanmsk == 3u && (y & 1) != 0)) {
                continue;
            }
            var pz = 0u;
            let z_tested = kind != 2u;
            if ((s_flags & F_ZTE) != 0u && z_tested) {
                let ztst = (s_modes >> 8u) & 3u;
                if (ztst == 0u) {
                    continue;
                }
                if (ztst != 1u || (s_flags & F_ZMSK) == 0u) {
                    if (kind == 0u) {
                        let w2 = 1.0 - weights.x - weights.y;
                        pz = min(z_at(sp, wfat(sp + 8u) * weights.y + wfat(sp + 9u) * w2), batch_zmax);
                    } else {
                        pz = min(wg_prim[sp + 1u], batch_zmax);
                    }
                    if (ztst != 1u) {
                        let old_z = load_z_cached(zl, k) & batch_zmax;
                        if ((ztst == 2u && pz < old_z) || (ztst == 3u && pz <= old_z)) {
                            continue;
                        }
                    }
                }
            }
            cur_s_flags = s_flags;
            cur_s_modes = s_modes;
            cur_s_fbmsk = wg_prim[sp + 15u];
            let s = load_setup(setups + (packed & 65535u) * SETUP_WORDS);
            let pair = wg_prim[sp + 12u];
            let vertices = vec3u(attributes) + vec3u(pair & 65535u, pair >> 16u, packed >> 16u);
            shade_at(sp, s, x, y, k, px, py, kind, weights, fl, zl, vertices, flags, pz, z_tested);
        }
        if (base + WG_CHUNK < count) {
            workgroupBarrier();
        }
    }
    if (fb_dirty) {
        atomicStore(&vram[fl_idx], fb_word);
    }
    if (z_dirty) {
        atomicStore(&vram[zl_idx], z_word);
    }
}
