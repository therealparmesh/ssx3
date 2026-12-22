struct Blit {
    width: u32,
    height: u32,
    current: u32,
    previous: u32,
    blend: u32,
    out_width: u32,
    out_height: u32,
    pad: u32,
}

@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> blit: Blit;
@group(0) @binding(2) var tex_cur: texture_2d<f32>;
@group(0) @binding(3) var tex_prev: texture_2d<f32>;
@group(0) @binding(4) var tex_samp: sampler;

struct VertexOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn vs(@builtin(vertex_index) i: u32) -> VertexOut {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    var o: VertexOut;
    o.position = vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = vec2<f32>(p.x, 1.0 - p.y);
    return o;
}

fn sample_at(base: u32, o00: u32, o10: u32, o01: u32, o11: u32, f: vec2<f32>) -> vec4<f32> {
    let c00 = unpack4x8unorm(pixels[base + o00]);
    if (f.x == 0.0 && f.y == 0.0) {
        return c00;
    }
    if (f.x == 0.0) {
        let c01 = unpack4x8unorm(pixels[base + o01]);
        return mix(c00, c01, f.y);
    }
    let c10 = unpack4x8unorm(pixels[base + o10]);
    let top = mix(c00, c10, f.x);
    if (f.y == 0.0) {
        return top;
    }
    let c01 = unpack4x8unorm(pixels[base + o01]);
    let c11 = unpack4x8unorm(pixels[base + o11]);
    return mix(top, mix(c01, c11, f.x), f.y);
}

@fragment
fn fs(in: VertexOut) -> @location(0) vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
    let t = in.uv * size;
    let d = fract(t) - 0.5;
    let region = 0.5 - 0.5 / scale;
    let p = floor(t) + (d - clamp(d, -region, region)) * scale;
    let origin = floor(p);
    let f = p - origin;
    let max_x = i32(blit.width) - 1;
    let max_y = i32(blit.height) - 1;
    let x0 = u32(clamp(i32(origin.x), 0, max_x));
    let x1 = u32(clamp(i32(origin.x) + 1, 0, max_x));
    let y0 = u32(clamp(i32(origin.y), 0, max_y)) * blit.width;
    let y1 = u32(clamp(i32(origin.y) + 1, 0, max_y)) * blit.width;
    let o00 = y0 + x0;
    let o10 = y0 + x1;
    let o01 = y1 + x0;
    let o11 = y1 + x1;
    var c = sample_at(blit.current, o00, o10, o01, o11, f);
    if (blit.blend != 0u) {
        c = (c + sample_at(blit.previous, o00, o10, o01, o11, f)) * 0.5;
    }
    return vec4<f32>(c.rgb, 1.0);
}

@fragment
fn fs_tex(in: VertexOut) -> @location(0) vec4<f32> {
    let size = vec2<f32>(f32(blit.width), f32(blit.height));
    let scale = max(floor(vec2<f32>(f32(blit.out_width), f32(blit.out_height)) / size), vec2<f32>(1.0));
    let t = in.uv * size;
    let d = fract(t) - 0.5;
    let region = 0.5 - 0.5 / scale;
    let p = floor(t) + (d - clamp(d, -region, region)) * scale;
    let uv = (p + 0.5) / size;
    var c = textureSampleLevel(tex_cur, tex_samp, uv, 0.0);
    if (blit.blend != 0u) {
        c = (c + textureSampleLevel(tex_prev, tex_samp, uv, 0.0)) * 0.5;
    }
    return vec4<f32>(c.rgb, 1.0);
}
