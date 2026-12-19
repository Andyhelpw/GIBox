// Conversion only. The renderer continues to read the same little-endian columns.
use std::slice;

const STRIDE: usize = 112;
const EPS: f32 = 2e-7;
type Vertex = [u8; STRIDE];
type Error = (i32, u32);
fn uint(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}
fn float(b: &[u8], at: usize) -> f32 {
    f32::from_bits(uint(b, at))
}
fn put(b: &mut [u8], at: usize, f: f32) {
    b[at..at + 4].copy_from_slice(&f.to_le_bytes());
}
fn half(b: &[u8], i: usize) -> f32 {
    let h = u16::from_le_bytes([b[i], b[i + 1]]) as u32;
    let e = (h >> 10) & 31;
    let m = h & 1023;
    if e == 0 {
        if m == 0 {
            return 0.0;
        }
        return (if h & 32768 == 0 {
            m as f32
        } else {
            -(m as f32)
        }) / 16777216.;
    }
    f32::from_bits(((h & 32768) << 16) | ((if e == 31 { 255 } else { e + 112 }) << 23) | (m << 13))
}

struct Layout {
    position: usize,
    uv: usize,
    bones: u32,
    review: u32,
    flip: bool,
    exact: bool,
}
#[derive(Default)]
struct Stats {
    links: i32,
    trimmed: i32,
    required: i32,
}

fn weights(out: &mut Vertex, blend: &[u8], layout: &Layout, stats: &mut Stats) -> Result<(), i32> {
    let mut w = [0.; 4];
    let mut ids = [0u32; 4];
    let mut total = 0.;
    for i in 0..4 {
        w[i] = float(blend, i * 4);
        ids[i] = uint(blend, 16 + i * 4);
        if !w[i].is_finite() || w[i] < 0. {
            return Err(4);
        }
        total += w[i];
    }
    if !total.is_finite() {
        return Err(4);
    }
    if layout.review > 0 {
        let mut kept = 0.;
        let mut bad = 0;
        for i in 0..4 {
            if ids[i] < layout.review {
                kept += w[i]
            } else if w[i] > 0. {
                bad += 1
            }
        }
        if bad > 0 {
            if kept <= total * EPS {
                return Err(6);
            }
            for i in 0..4 {
                if ids[i] >= layout.review {
                    w[i] = 0.;
                    ids[i] = 0
                } else {
                    w[i] /= kept
                }
            }
            stats.links += bad;
            total = w.iter().sum();
        }
    }
    if !layout.exact {
        let mut merged = [(0f32, 0u32); 4];
        let mut n = 0;
        let mut trimmed = false;
        for i in 0..4 {
            if total == 0. || w[i] / total <= EPS {
                trimmed |= w[i] > 0.;
                continue;
            }
            if ids[i] >= layout.bones {
                return Err(5);
            }
            if let Some(p) = merged[..n].iter_mut().find(|p| p.1 == ids[i]) {
                p.0 += w[i]
            } else {
                merged[n] = (w[i], ids[i]);
                n += 1
            }
        }
        stats.trimmed += i32::from(trimmed);
        let sum: f32 = merged[..n].iter().map(|p| p.0).sum();
        if n == 0 {
            out[108] = 1
        }
        merged[..n].sort_unstable_by(|a, b| b.0.total_cmp(&a.0).then(a.1.cmp(&b.1)));
        for i in 0..4 {
            w[i] = if i < n { merged[i].0 / sum } else { 0. };
            ids[i] = merged[i].1;
        }
    }
    for i in 0..4 {
        if w[i] > 0. {
            stats.required = stats.required.max(ids[i].min(512) as i32 + 1)
        }
        put(out, 32 + i * 4, w[i]);
        out[48 + i * 4..52 + i * 4].copy_from_slice(&ids[i].to_le_bytes());
    }
    Ok(())
}
fn uv(out: &mut Vertex, i: usize, u: f32, v: f32, flip: bool) -> Result<(), i32> {
    if !u.is_finite() || !v.is_finite() {
        return Err(3);
    }
    let a = if i == 0 { 24 } else { 76 + i * 8 };
    put(out, a, u);
    put(out, a + 4, if flip { 1. - v } else { v });
    Ok(())
}
fn vertex(
    layout: &Layout,
    streams: &[&[u8]; 4],
    i: usize,
    stats: &mut Stats,
) -> Result<Vertex, i32> {
    let p = &streams[0][i * layout.position..];
    let mut out = [0; STRIDE];
    if layout.position == 28 {
        if half(p, 6) != 1. {
            return Err(7);
        }
        let snorm = |a: usize| ((p[a] as i8) as f32 / 127.).max(-1.);
        let mut norm = 0.;
        for k in 0..3 {
            let f = half(p, k * 2);
            if !f.is_finite() {
                return Err(2);
            }
            put(&mut out, k * 4, f);
            let n = snorm(8 + k);
            put(&mut out, 12 + k * 4, n);
            norm += n * n;
        }
        if !(0.85..=1.15).contains(&norm) {
            return Err(8);
        }
        put(&mut out, 32, 1.);
        out[64..68].copy_from_slice(&p[12..16]);
        for k in 0..4 {
            put(&mut out, 68 + k * 4, snorm(24 + k))
        }
        for k in 0..2 {
            uv(&mut out, k, half(p, 16 + 4 * k), half(p, 18 + 4 * k), true)?
        }
    } else {
        for k in 0..10 {
            if !float(p, k * 4).is_finite() {
                return Err(2);
            }
        }
        out[..24].copy_from_slice(&p[..24]);
        out[68..84].copy_from_slice(&p[24..40]);
        let t = &streams[2][i * layout.uv..];
        let start = if layout.uv == 8 {
            out[64..68].fill(255);
            0
        } else {
            out[64..68].copy_from_slice(&t[..4]);
            4
        };
        for k in 0..layout.uv / 8 {
            let at = start + k * 8;
            uv(&mut out, k, float(t, at), float(t, at + 4), layout.flip)?;
        }
        if streams[1].is_empty() {
            put(&mut out, 32, 1.)
        } else {
            weights(&mut out, &streams[1][i * 32..], layout, stats)?
        }
    }
    Ok(out)
}

// One call per distinct range. Preserve the stream remap across submeshes.
fn convert(
    streams: [&[u8]; 4],
    a: &mut [i32],
    remap: &mut [u32],
    sink: &mut dyn FnMut(&[Vertex], &[u32]) -> bool,
) -> Result<(), Error> {
    let layout = Layout {
        position: a[0] as usize,
        uv: a[1] as usize,
        bones: a[2] as u32,
        review: a[3] as u32,
        flip: a[4] != 0,
        exact: a[5] != 0,
    };
    let stride = a[6] as usize;
    let count = a[8] as usize;
    if !matches!(stride, 2 | 4)
        || a[7] < 0
        || count > 15_000_000
        || (a[7] as usize + count) > streams[3].len() / stride
    {
        return Err((1, 0));
    }
    if layout.position == 28 {
        if streams[0].len() % 28 != 0 {
            return Err((7, 0));
        }
    } else if layout.position < 40 || !matches!(layout.uv, 8 | 12 | 20 | 28 | 36) {
        return Err((9, 0));
    }
    if remap.len() > streams[0].len() / layout.position
        || (layout.position != 28
            && (remap.len() > streams[2].len() / layout.uv
                || (!streams[1].is_empty() && remap.len() > streams[1].len() / 32)))
    {
        return Err((1, 0));
    }
    let mut stats = Stats::default();
    let mut size = a[10] as u32;
    let mut vertices = Vec::with_capacity(4096);
    let mut indices = Vec::with_capacity(4096);
    for j in 0..count {
        let at = (a[7] as usize + j) * stride;
        let ib = streams[3];
        let ix = if stride == 2 {
            u16::from_le_bytes([ib[at], ib[at + 1]]) as u32
        } else {
            uint(ib, at)
        };
        let i = (ix as i64 + a[9] as i64) as usize;
        let dst = remap.get_mut(i).ok_or((1, ix))?;
        if *dst == 0 {
            if size >= 500000 {
                return Err((10, ix));
            }
            vertices
                .push(vertex(&layout, &streams, i, &mut stats).map_err(|code| (code, i as u32))?);
            size += 1;
            *dst = size;
        }
        indices.push(*dst - 1);
        if indices.len() == 4096 || j + 1 == count {
            if !sink(&vertices, &indices) {
                return Err((11, 0));
            }
            indices.clear();
            vertices.clear();
        }
    }
    a[10] = size as i32;
    a[11] = stats.required;
    a[12] = stats.trimmed;
    a[13] = stats.links;
    Ok(())
}

#[repr(C)]
pub struct View {
    ptr: *const u8,
    len: usize,
}
type Emit = extern "C" fn(*mut u8, *const u8, usize, *const u32, usize) -> bool;
#[no_mangle]
pub unsafe extern "C" fn gi_mesh(
    input: *const View,
    params: *mut i32,
    map: *mut u32,
    len: usize,
    ctx: *mut u8,
    emit: Emit,
) -> i32 {
    let views = slice::from_raw_parts(input, 4);
    let streams = std::array::from_fn(|i| {
        if views[i].len == 0 {
            &[][..]
        } else {
            slice::from_raw_parts(views[i].ptr, views[i].len)
        }
    });
    let a = slice::from_raw_parts_mut(params, 15);
    let remap = slice::from_raw_parts_mut(map, len);
    match convert(streams, a, remap, &mut |v, ix| {
        emit(ctx, v.as_ptr().cast(), v.len(), ix.as_ptr(), ix.len())
    }) {
        Ok(()) => 0,
        Err((code, index)) => {
            a[14] = index as i32;
            code
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn base_vertex_and_shared_submeshes() {
        let mut params = [40, 8, 32, 0, 0, 1, 2, 0, 3, -1, 0, 0, 0, 0, 0];
        let mut map = [0; 3];
        let mut blend = [0; 96];
        put(&mut blend, 0, 0.25);
        let short = [1, 0, 2, 0, 3, 0];
        convert(
            [&[0; 120], &blend, &[0; 24], &short],
            &mut params,
            &mut map,
            &mut |verts, indices| {
                assert_eq!(verts.len(), 3);
                assert_eq!(float(&verts[0], 32), 0.25);
                assert_eq!(indices, [0, 1, 2]);
                true
            },
        )
        .unwrap();
        params[6] = 4;
        let long = [3, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0];
        let streams: [&[u8]; 4] = [&[0; 120], &blend, &[0; 24], &long];
        convert(streams, &mut params, &mut map, &mut |verts, indices| {
            assert!(verts.is_empty());
            assert_eq!(indices, [2, 1, 0]);
            true
        })
        .unwrap();
        assert_eq!(params[10], 3);
        params[9] = 0;
        assert_eq!(
            convert(streams, &mut params, &mut map, &mut |_, _| panic!()),
            Err((1, 3))
        );
    }
}
