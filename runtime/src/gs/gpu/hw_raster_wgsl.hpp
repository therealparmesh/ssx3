#pragma once

namespace ps2::gs::gpu {

#define PS2_HW_COMMON_WGSL R"wgsl(
struct Params {
    v: array<vec4<u32>, 16>,
}

override SCALE: u32 = 1u;

const PSMCT32: u32 = 0x00u;
const PSMCT24: u32 = 0x01u;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

struct Loc {
    word: u32,
    shift: u32,
    mask: u32,
}

struct Fmt {
    base: u32,
    per_row: u32,
    table: u32,
    bits: u32,
    mask: u32,
}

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
)wgsl"

inline constexpr char kHwImportColorShader[] = PS2_HW_COMMON_WGSL
    R"wgsl(
@group(0) @binding(0) var<storage, read> vram: array<u32>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var rt_color: texture_storage_2d<rgba8unorm, write>;

@compute @workgroup_size(8, 8)
fn vram_to_rt_color(@builtin(global_invocation_id) gid: vec3<u32>) {
    let sx = gid.x;
    let sy = gid.y;
    let rt_w = prm(3u);
    let rt_h = prm(4u);
    if (sx >= rt_w || sy >= rt_h) {
        return;
    }
    let px_x = sx / SCALE;
    let px_y = sy / SCALE;
    let rx = sx - px_x * SCALE;
    let ry = sy - px_y * SCALE;
    let k = ry * SCALE + rx;
    let ff = fmt_of(prm(2u), prm(0u), prm(1u));
    let l = addr(ff, px_x, px_y);
    let raw = (vram[l.word * SCALE * SCALE + k] >> l.shift) & l.mask;
    textureStore(rt_color, vec2<u32>(sx, sy), unpack4x8unorm(raw));
}
)wgsl";

inline constexpr char kHwImportDepthShader[] = PS2_HW_COMMON_WGSL
    R"wgsl(
@group(0) @binding(0) var<storage, read> vram: array<u32>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;

@vertex
fn vram_to_rt_depth_vs(@builtin(vertex_index) vid: u32) -> @builtin(position) vec4<f32> {
    let x = select(-1.0, 3.0, vid == 1u);
    let y = select(-1.0, 3.0, vid == 2u);
    return vec4<f32>(x, y, 0.0, 1.0);
}

@fragment
fn vram_to_rt_depth_fs(@builtin(position) pos: vec4<f32>) -> @builtin(frag_depth) f32 {
    let sx = u32(pos.x);
    let sy = u32(pos.y);
    let px_x = sx / SCALE;
    let px_y = sy / SCALE;
    let rx = sx - px_x * SCALE;
    let ry = sy - px_y * SCALE;
    let k = ry * SCALE + rx;
    let zf = fmt_of(prm(2u), prm(0u), prm(1u));
    let l = addr(zf, px_x, px_y);
    let z_raw = (vram[l.word * SCALE * SCALE + k] >> l.shift) & l.mask;
    let zmax = prm(5u);
    return f32(min(z_raw, zmax)) / f32(zmax);
}
)wgsl";

inline constexpr char kHwExportShader[] = PS2_HW_COMMON_WGSL
    R"wgsl(
@group(0) @binding(0) var<storage, read_write> vram: array<atomic<u32>>;
@group(0) @binding(1) var<storage, read> tables: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@group(0) @binding(3) var rt_color: texture_2d<f32>;
@group(0) @binding(4) var rt_depth: texture_depth_2d;

fn store_vram(l: Loc, k: u32, value: u32) {
    let w = l.word * SCALE * SCALE + k;
    if (l.mask == 0xFFFFFFFFu) {
        atomicStore(&vram[w], value);
        return;
    }
    atomicAnd(&vram[w], ~(l.mask << l.shift));
    atomicOr(&vram[w], (value & l.mask) << l.shift);
}

@compute @workgroup_size(8, 8)
fn rt_to_vram(@builtin(global_invocation_id) gid: vec3<u32>) {
    let origin = prm(6u);
    let size = prm(7u);
    let rw = size & 0xFFFFu;
    let rh = size >> 16u;
    if (gid.x >= rw || gid.y >= rh) {
        return;
    }
    let sx = (origin & 0xFFFFu) + gid.x;
    let sy = (origin >> 16u) + gid.y;
    let rt_wh = prm(5u);
    let rt_w = rt_wh & 0xFFFFu;
    let rt_h = rt_wh >> 16u;
    if (sx >= rt_w || sy >= rt_h) {
        return;
    }
    let px_x = sx / SCALE;
    let px_y = sy / SCALE;
    let rx = sx - px_x * SCALE;
    let ry = sy - px_y * SCALE;
    let k = ry * SCALE + rx;
    let fbw = prm(1u);
    let fz = prm(8u);
    let flags = fz & 3u;
    if ((flags & 1u) != 0u) {
        let fpsm = prm(2u);
        let c = pack4x8unorm(textureLoad(rt_color, vec2<i32>(i32(sx), i32(sy)), 0));
        let fl = addr(fmt_of(fpsm, prm(0u), fbw), px_x, px_y);
        let wi = fl.word * SCALE * SCALE + k;
        if (fpsm == PSMCT24) {
            let old = atomicLoad(&vram[wi]);
            atomicStore(&vram[wi], (old & 0xFF000000u) | (c & 0xFFFFFFu));
        } else {
            atomicStore(&vram[wi], c);
        }
    }
    if ((flags & 2u) != 0u) {
        let zpsm = prm(4u);
        let zmax = fz >> 2u;
        let df = textureLoad(rt_depth, vec2<i32>(i32(sx), i32(sy)), 0);
        let z = min(u32(round(clamp(df, 0.0, 1.0) * f32(zmax))), zmax);
        let zl = addr(fmt_of(zpsm, prm(3u), fbw), px_x, px_y);
        if (zl.mask == 0xFFFFFFu) {
            let wi = zl.word * SCALE * SCALE + k;
            let old = atomicLoad(&vram[wi]);
            atomicStore(&vram[wi], (old & 0xFF000000u) | (z & 0xFFFFFFu));
        } else {
            store_vram(zl, k, z);
        }
    }
}
)wgsl";

inline constexpr char kHwAtlasPackShader[] = R"wgsl(
struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read> decoded: array<u32>;
@group(0) @binding(1) var<uniform> params: Params;
@group(0) @binding(2) var atlas: texture_storage_2d<rgba8unorm, write>;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

@compute @workgroup_size(8, 8)
fn pack_atlas(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(1u);
    let h = prm(2u);
    if (gid.x >= w + 2u || gid.y >= h + 2u) {
        return;
    }
    // Wrap a 1-px border on all sides so REPEAT bilinear sampling never bleeds across tiles.
    let tx = (gid.x + w - 1u) & (w - 1u);
    let ty = (gid.y + h - 1u) & (h - 1u);
    let c = decoded[prm(0u) + ty * w + tx];
    textureStore(atlas, vec2<u32>(prm(3u) + gid.x, prm(4u) + gid.y), unpack4x8unorm(c));
}
)wgsl";

#define PS2_HW_DRAW_BODY_WGSL R"wgsl(
struct Params {
    v: array<vec4<u32>, 16>,
}

@group(0) @binding(0) var<storage, read> data: array<u32>;
@group(0) @binding(1) var<storage, read> decoded: array<u32>;
@group(0) @binding(2) var<storage, read> params: array<vec4<u32>>;
@group(0) @binding(3) var atlas_tex: texture_2d<f32>;
@group(0) @binding(4) var atlas_samp: sampler;

override SCALE: u32 = 1u;

const ATLAS_INV: f32 = 1.0 / 2048.0;

const PRIM_WORDS: u32 = 13u;
const SETUP_WORDS: u32 = 25u;

const F_IIP: u32 = 1u;
const F_TME: u32 = 2u;
const F_FGE: u32 = 4u;
const F_FST: u32 = 16u;
const F_ATE: u32 = 64u;
const F_FBA: u32 = 4096u;
const F_TCC: u32 = 8192u;
const F_BILINEAR: u32 = 16384u;

struct VsOut {
    @builtin(position) pos: vec4<f32>,
    @location(0) @interpolate(linear) color: vec4<f32>,
    @location(1) @interpolate(flat) flat_color: vec4<f32>,
    @location(2) @interpolate(linear) stqf: vec4<f32>,
    @location(3) @interpolate(flat) setup_and_mask: u32,
    @location(4) @interpolate(flat) param_base: u32,
}

@vertex
fn hw_vs(@builtin(vertex_index) vidx: u32, @builtin(instance_index) inst: u32) -> VsOut {
    let pbase = inst * 16u;
    let pv0 = params[pbase];
    let pv1 = params[pbase + 1u];
    let pid = vidx / 3u;
    let vid = vidx % 3u;
    let p = pv0.x + pid * PRIM_WORDS;
    let packed = data[p];
    let setup_idx = packed & 0xFFFFu;
    let setup_at = pv0.y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];

    let xy = data[p + 4u + vid];
    let origin = data[p + 7u];
    let vx = (f32(xy & 0xFFFFu) - f32(origin & 0xFFFFu)) * 0.0625;
    let vy = (f32(xy >> 16u) - f32(origin >> 16u)) * 0.0625;

    let rt_w = f32(pv0.w & 0xFFFFu);
    let rt_h = f32(pv0.w >> 16u);
    let x_ndc = ((vx * f32(SCALE) + 0.5) / rt_w) * 2.0 - 1.0;
    let y_ndc = 1.0 - ((vy * f32(SCALE) + 0.5) / rt_h) * 2.0;

    let z0 = data[p + 1u];
    var z_f = f32(z0);
    if (vid == 1u) {
        z_f = z_f + bitcast<f32>(data[p + 8u]);
    } else if (vid == 2u) {
        z_f = z_f + bitcast<f32>(data[p + 9u]);
    }
    let zmax = f32(pv1.y);
    let z_ndc = clamp(z_f, 0.0, zmax) / zmax;

    let attr_base = pv0.z;
    let pair = data[p + 12u];
    let a0 = attr_base + (pair & 0xFFFFu);
    let a1 = attr_base + (pair >> 16u);
    let a2 = attr_base + (packed >> 16u);
    let attr_idx = select(select(a0, a1, vid == 1u), a2, vid == 2u);

    let c0_u = data[a0];
    let c1_u = data[a1];
    let c2_u = data[a2];
    let c_u = select(select(c0_u, c1_u, vid == 1u), c2_u, vid == 2u);
    let color = vec4<f32>(f32(c_u & 0xFFu), f32((c_u >> 8u) & 0xFFu), f32((c_u >> 16u) & 0xFFu), f32(c_u >> 24u));
    let flat_color = vec4<f32>(f32(c2_u & 0xFFu), f32((c2_u >> 8u) & 0xFFu), f32((c2_u >> 16u) & 0xFFu), f32(c2_u >> 24u));
    var const_mask = 0u;
    if ((s_flags & F_IIP) == 0u) {
        const_mask = 15u;
    } else {
        if ((c0_u & 0xFFu) == (c1_u & 0xFFu) && (c0_u & 0xFFu) == (c2_u & 0xFFu)) {
            const_mask = const_mask | 1u;
        }
        if (((c0_u >> 8u) & 0xFFu) == ((c1_u >> 8u) & 0xFFu) && ((c0_u >> 8u) & 0xFFu) == ((c2_u >> 8u) & 0xFFu)) {
            const_mask = const_mask | 2u;
        }
        if (((c0_u >> 16u) & 0xFFu) == ((c1_u >> 16u) & 0xFFu) && ((c0_u >> 16u) & 0xFFu) == ((c2_u >> 16u) & 0xFFu)) {
            const_mask = const_mask | 4u;
        }
        if ((c0_u >> 24u) == (c1_u >> 24u) && (c0_u >> 24u) == (c2_u >> 24u)) {
            const_mask = const_mask | 8u;
        }
    }

    let fog_flags = data[p + 11u];
    let fog = f32((fog_flags >> (8u * vid)) & 0xFFu);
    var stqf = vec4<f32>(0.0, 0.0, 1.0, fog);
    if ((s_flags & F_TME) != 0u) {
        if ((s_flags & F_FST) != 0u) {
            let uv = data[attr_idx + 1u];
            stqf = vec4<f32>(f32(uv & 0xFFFFu), f32(uv >> 16u), 1.0, fog);
        } else {
            stqf = vec4<f32>(
                bitcast<f32>(data[attr_idx + 1u]),
                bitcast<f32>(data[attr_idx + 2u]),
                bitcast<f32>(data[attr_idx + 3u]),
                fog,
            );
        }
    }

    var out: VsOut;
    out.pos = vec4<f32>(x_ndc, y_ndc, z_ndc, 1.0);
    out.color = color;
    out.flat_color = flat_color;
    out.stqf = stqf;
    out.setup_and_mask = setup_idx | (const_mask << 16u);
    out.param_base = pbase;
    return out;
}

fn clamp255(v: i32) -> i32 {
    return clamp(v, 0, 255);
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

fn wrap_coord2(v0: i32, v1: i32, size: i32, m: u32, mn: u32, mx: u32) -> vec2<u32> {
    let v = vec2<i32>(v0, v1);
    switch m {
        case 0u {
            return vec2<u32>(v & vec2<i32>(size - 1));
        }
        case 1u {
            return vec2<u32>(clamp(v, vec2<i32>(0), vec2<i32>(size - 1)));
        }
        case 2u {
            return vec2<u32>(clamp(v, vec2<i32>(i32(mn)), vec2<i32>(i32(mx))));
        }
        default {
            return (vec2<u32>(v) & vec2<u32>(mn)) | vec2<u32>(mx);
        }
    }
}

fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
    let top = mix(unpack4x8unorm(c00), unpack4x8unorm(c10), fx);
    let bottom = mix(unpack4x8unorm(c01), unpack4x8unorm(c11), fx);
    return pack4x8unorm(mix(top, bottom, fy));
}

fn hw_shade_pre_ate(in: VsOut, setup_at: u32, s_flags: u32, s_modes: u32) -> vec4<f32> {
    let const_mask = in.setup_and_mask >> 16u;
    let cx = select(in.color.x, in.flat_color.x, (const_mask & 1u) != 0u);
    let cy = select(in.color.y, in.flat_color.y, (const_mask & 2u) != 0u);
    let cz = select(in.color.z, in.flat_color.z, (const_mask & 4u) != 0u);
    let cw = select(in.color.w, in.flat_color.w, (const_mask & 8u) != 0u);
    var r = clamp255(i32(cx));
    var g = clamp255(i32(cy));
    var b = clamp255(i32(cz));
    var a = clamp255(i32(cw));

    if ((s_flags & F_TME) != 0u) {
        let twh = data[setup_at + 15u];
        let tw = twh & 0xFFu;
        let th = twh >> 8u;
        let dec = data[setup_at + 24u];
        let wms = (s_modes >> 24u) & 3u;
        let wmt = (s_modes >> 26u) & 3u;
        var minu = 0u;
        var maxu = 0u;
        if (wms >= 2u) {
            let mu = data[setup_at + 18u];
            minu = mu & 0xFFFFu;
            maxu = mu >> 16u;
        }
        var minv = 0u;
        var maxv = 0u;
        if (wmt >= 2u) {
            let mv = data[setup_at + 19u];
            minv = mv & 0xFFFFu;
            maxv = mv >> 16u;
        }
        var u: f32;
        var v: f32;
        if ((s_flags & F_FST) != 0u) {
            u = in.stqf.x * 0.0625;
            v = in.stqf.y * 0.0625;
        } else {
            var q = in.stqf.z;
            if (q == 0.0) {
                q = 1.0;
            }
            let inv_q = 1.0 / q;
            u = in.stqf.x * inv_q * f32(1u << tw);
            v = in.stqf.y * inv_q * f32(1u << th);
        }
        var t: u32;
        let setup_idx = in.setup_and_mask & 0xFFFFu;
        let axy = data[params[in.param_base + 1u].x + setup_idx];
        if (axy != 0xFFFFFFFFu && wms < 3u && wmt < 3u) {
            let ax = axy & 0xFFFFu;
            let ay = axy >> 16u;
            if ((s_flags & F_BILINEAR) != 0u) {
                let wf = f32(1u << tw);
                let hf = f32(1u << th);
                var su: f32;
                var sv: f32;
                if (wms == 0u) {
                    su = fract(u / wf) * wf;
                } else if (wms == 1u) {
                    su = clamp(u, 0.5, wf - 0.5);
                } else {
                    su = clamp(u, f32(minu) + 0.5, f32(maxu) + 0.5);
                }
                if (wmt == 0u) {
                    sv = fract(v / hf) * hf;
                } else if (wmt == 1u) {
                    sv = clamp(v, 0.5, hf - 0.5);
                } else {
                    sv = clamp(v, f32(minv) + 0.5, f32(maxv) + 0.5);
                }
                let uv = vec2<f32>(f32(ax) + su, f32(ay) + sv) * ATLAS_INV;
                t = pack4x8unorm(textureSampleLevel(atlas_tex, atlas_samp, uv, 0.0));
            } else {
                let tx = wrap_coord(i32(floor(u)), 1 << tw, wms, minu, maxu);
                let ty = wrap_coord(i32(floor(v)), 1 << th, wmt, minv, maxv);
                t = pack4x8unorm(textureLoad(atlas_tex, vec2<i32>(i32(ax) + tx, i32(ay) + ty), 0));
            }
        } else if ((s_flags & F_BILINEAR) == 0u) {
            let tx = u32(wrap_coord(i32(floor(u)), 1 << tw, wms, minu, maxu));
            let ty = u32(wrap_coord(i32(floor(v)), 1 << th, wmt, minv, maxv));
            t = decoded[dec + (ty << tw) + tx];
        } else {
            let uu = u - 0.5;
            let vv = v - 0.5;
            let x0 = i32(floor(uu));
            let y0 = i32(floor(vv));
            let tx = wrap_coord2(x0, x0 + 1, 1 << tw, wms, minu, maxu);
            let ty = wrap_coord2(y0, y0 + 1, 1 << th, wmt, minv, maxv);
            let fx = uu - f32(x0);
            let fy = vv - f32(y0);
            let r0 = dec + (ty.x << tw);
            let r1 = dec + (ty.y << tw);
            t = blend4(decoded[r0 + tx.x], decoded[r0 + tx.y], decoded[r1 + tx.x], decoded[r1 + tx.y], fx, fy);
        }
        let tr = i32(t & 0xFFu);
        let tg = i32((t >> 8u) & 0xFFu);
        let tb = i32((t >> 16u) & 0xFFu);
        let ta = i32(t >> 24u);
        let tcc = (s_flags & F_TCC) != 0u;
        switch (s_modes >> 20u) & 3u {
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
    return vec4<f32>(f32(r), f32(g), f32(b), f32(a));
}

fn hw_apply_fog(c: vec4<f32>, fog_in: f32, setup_at: u32, s_flags: u32) -> vec4<f32> {
    var r = i32(c.x);
    var g = i32(c.y);
    var b = i32(c.z);
    if ((s_flags & F_FGE) != 0u) {
        let f = clamp255(i32(fog_in));
        let fogcol = data[setup_at + 21u];
        let fr = i32(fogcol & 0xFFu);
        let fg = i32((fogcol >> 8u) & 0xFFu);
        let fb = i32((fogcol >> 16u) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8u;
        g = (f * g + (255 - f) * fg) >> 8u;
        b = (f * b + (255 - f) * fb) >> 8u;
    }
    return vec4<f32>(f32(r), f32(g), f32(b), c.w);
}

fn hw_finalize_color(c: vec4<f32>, fog_in: f32, setup_at: u32, s_flags: u32) -> vec4<f32> {
    let fc = hw_apply_fog(c, fog_in, setup_at, s_flags);
    var out_a = u32(i32(fc.w) & 0xFF);
    if ((s_flags & F_FBA) != 0u) {
        out_a = out_a | 0x80u;
    }
    return vec4<f32>(fc.x, fc.y, fc.z, f32(out_a)) / 255.0;
}

fn hw_fs_discard_test(in: VsOut, setup_at: u32, s_flags: u32, s_modes: u32) -> vec4<f32> {
    let scanmsk = (s_modes >> 28u) & 3u;
    if (scanmsk >= 2u) {
        let y = u32(in.pos.y) / SCALE;
        if ((scanmsk == 2u && (y & 1u) == 0u) || (scanmsk == 3u && (y & 1u) != 0u)) {
            discard;
        }
    }
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    if ((s_flags & F_ATE) != 0u) {
        let av = u32(c.w);
        let aref = data[setup_at + 8u];
        let passing = select(select(0x3Au, 0xE2u, av > aref), 0x8Eu, av < aref);
        if ((passing & (1u << (s_modes & 7u))) == 0u) {
            let fail = (s_modes >> 4u) & 3u;
            if (fail == 0u) {
                discard;
            }
        }
    }
    return c;
}
)wgsl"

inline constexpr char kHwDrawShader[] = PS2_HW_DRAW_BODY_WGSL
    R"wgsl(
@fragment
fn hw_fs_opaque(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    return hw_finalize_color(c, in.stqf.w, setup_at, s_flags);
}

@fragment
fn hw_fs(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_fs_discard_test(in, setup_at, s_flags, s_modes);
    return hw_finalize_color(c, in.stqf.w, setup_at, s_flags);
}

fn hw_pack_as_add(c: vec4<f32>, fog_in: f32, setup_at: u32, s_flags: u32) -> vec4<f32> {
    let fc = hw_apply_fog(c, fog_in, setup_at, s_flags);
    let a = i32(fc.w);
    let r = clamp255((i32(fc.x) * a) >> 7u);
    let g = clamp255((i32(fc.y) * a) >> 7u);
    let b = clamp255((i32(fc.z) * a) >> 7u);
    var out_a = u32(a & 0xFF);
    if ((s_flags & F_FBA) != 0u) {
        out_a = out_a | 0x80u;
    }
    return vec4<f32>(f32(r), f32(g), f32(b), f32(out_a)) / 255.0;
}

@fragment
fn hw_fs_as_add_opaque(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    return hw_pack_as_add(c, in.stqf.w, setup_at, s_flags);
}

@fragment
fn hw_fs_as_add(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_fs_discard_test(in, setup_at, s_flags, s_modes);
    return hw_pack_as_add(c, in.stqf.w, setup_at, s_flags);
}

@fragment
fn hw_fs_as_srca_opaque(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    let fc = hw_apply_fog(c, in.stqf.w, setup_at, s_flags);
    return vec4<f32>(fc.xyz / 255.0, min(fc.w, 128.0) / 128.0);
}

@fragment
fn hw_fs_as_srca(in: VsOut) -> @location(0) vec4<f32> {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_fs_discard_test(in, setup_at, s_flags, s_modes);
    let fc = hw_apply_fog(c, in.stqf.w, setup_at, s_flags);
    return vec4<f32>(fc.xyz / 255.0, min(fc.w, 128.0) / 128.0);
}
)wgsl";

inline constexpr char kHwDrawDsShader[] = "enable dual_source_blending;\n" PS2_HW_DRAW_BODY_WGSL
                                          R"wgsl(
struct DsOut {
    @location(0) @blend_src(0) c0: vec4<f32>,
    @location(0) @blend_src(1) c1: vec4<f32>,
}

fn hw_pack_ds(c: vec4<f32>, fog_in: f32, setup_at: u32, s_flags: u32, rev: bool) -> DsOut {
    let fin = hw_finalize_color(c, fog_in, setup_at, s_flags);
    let f = min(c.w, 128.0) / 128.0;
    let w = select(f, 1.0 - f, rev);
    return DsOut(fin, vec4<f32>(w, w, w, 1.0));
}

@fragment
fn hw_fs_ds_lerp_opaque(in: VsOut) -> DsOut {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    return hw_pack_ds(c, in.stqf.w, setup_at, s_flags, false);
}

@fragment
fn hw_fs_ds_lerp(in: VsOut) -> DsOut {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_fs_discard_test(in, setup_at, s_flags, s_modes);
    return hw_pack_ds(c, in.stqf.w, setup_at, s_flags, false);
}

@fragment
fn hw_fs_ds_lerp_rev_opaque(in: VsOut) -> DsOut {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_shade_pre_ate(in, setup_at, s_flags, s_modes);
    return hw_pack_ds(c, in.stqf.w, setup_at, s_flags, true);
}

@fragment
fn hw_fs_ds_lerp_rev(in: VsOut) -> DsOut {
    let setup_idx = in.setup_and_mask & 0xFFFFu;
    let setup_at = params[in.param_base].y + setup_idx * SETUP_WORDS;
    let s_flags = data[setup_at];
    let s_modes = data[setup_at + 7u];
    let c = hw_fs_discard_test(in, setup_at, s_flags, s_modes);
    return hw_pack_ds(c, in.stqf.w, setup_at, s_flags, true);
}
)wgsl";

inline constexpr char kHwDisplayShader[] = R"wgsl(
struct Params {
    v: array<vec4<u32>, 16>,
}

override SCALE: u32 = 1u;

@group(0) @binding(0) var hw_color: texture_2d<f32>;
@group(0) @binding(1) var<storage, read_write> scratch: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;

fn prm(i: u32) -> u32 {
    return params.v[i / 4u][i % 4u];
}

@compute @workgroup_size(16, 16)
fn hw_display(@builtin(global_invocation_id) gid: vec3<u32>) {
    let w = prm(5u) * SCALE;
    let h = prm(6u) * SCALE;
    let mode_h = prm(7u);
    let halved = mode_h != 0u;
    let limit_y = select(h, (h + 1u) / 2u, halved);
    if (gid.x >= w || gid.y >= limit_y) {
        return;
    }
    let sx = prm(3u) * SCALE + gid.x;
    let sy = prm(4u) * SCALE + gid.y;
    let c = pack4x8unorm(textureLoad(hw_color, vec2<u32>(sx, sy), 0));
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
)wgsl";

#undef PS2_HW_COMMON_WGSL
#undef PS2_HW_DRAW_BODY_WGSL

} // namespace ps2::gs::gpu
