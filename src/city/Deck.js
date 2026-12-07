// Elevated decks: the city highway and road bridges share the same fascia / underside / barrier / pier builder.
import * as THREE from 'three';
import { terrain, sstep } from './Terrain.js';
import { mulberry32 } from '../core/rng.js';

export const HW_W = 24;
const NOFAC = [0, 0, 0, 0];
const CONC = [0.72, 0.72, 0.7];

/** wall along p -> q (travel direction), bottom yp0/yq0, top yp1/yq1; sign +1 faces the right-hand side (+n) */
function wall(G, p, q, yp0, yq0, yp1, yq1, sign, sp, sq) {
  if (sign > 0) G.quad([p[0], yp0, p[1]], [q[0], yq0, q[1]], [q[0], yq1, q[1]], [p[0], yp1, p[1]], [sp, yp0, sq, yq0, sq, yq1, sp, yp1]);
  else G.quad([q[0], yq0, q[1]], [p[0], yp0, p[1]], [p[0], yp1, p[1]], [q[0], yq1, q[1]], [sq, yq0, sp, yp0, sp, yp1, sq, yq1]);
}

/**
 * samples: [{x, z, y, nx, nz, gnd, s}] along the deck centre line (nx,nz = right-hand unit normal).
 * Adds fascia, underside, optional barriers and piers.
 */
export function addDeckStructure(G, L, S, hw, o = {}) {
  const { thick = 1.3, barrier = 0, pierEvery = 0, pierCols = [0], pierW = 2.2, pierDepth = 1.8, minClear = 3, beam = 0.8, skipLow = 0.25 } = o;
  const M = new THREE.Matrix4(), R = new THREE.Matrix4();
  const bot = S.map((a) => Math.max(a.y - thick, a.gnd - 0.3));
  // k in [-hw, hw]: point |k| from the centre towards that side's edge; with mitred edges (er/el) the offset is
  // measured inward from the actual edge, so decks of varying width (ramp tapers) keep true barrier thickness
  const side = (a, k) => {
    const e = k >= 0 ? a.er : a.el;
    if (!e) return [a.x + a.nx * k, a.z + a.nz * k];
    const he = Math.hypot(e[0] - a.x, e[1] - a.z) || 1, f = Math.max(0, 1 - (hw - Math.abs(k)) / he);
    return [a.x + (e[0] - a.x) * f, a.z + (e[1] - a.z) * f];
  };
  const barrierOn = o.barrierOn || (() => true);
  const ey = (a, sg) => (sg > 0 ? a.yr : a.yl) ?? a.y;
  G.set(L.PRECAST, CONC, NOFAC);
  for (let i = 0; i < S.length - 1; i++) {
    const a = S[i], b = S[i + 1], clear = (a.y - a.gnd + b.y - b.gnd) / 2;
    const low = clear < skipLow;
    if (!low) {
      const Ra = side(a, hw), Rb = side(b, hw), La = side(a, -hw), Lb = side(b, -hw);
      wall(G, Ra, Rb, bot[i], bot[i + 1], ey(a, 1), ey(b, 1), 1, a.s, b.s);
      wall(G, La, Lb, bot[i], bot[i + 1], ey(a, -1), ey(b, -1), -1, a.s, b.s);
      G.quad([Ra[0], bot[i], Ra[1]], [La[0], bot[i], La[1]], [Lb[0], bot[i + 1], Lb[1]], [Rb[0], bot[i + 1], Rb[1]], [Ra[0], Ra[1], La[0], La[1], Lb[0], Lb[1], Rb[0], Rb[1]]);
    }
    if (barrier > 0 && (!low || o.barrierAlways)) {
      const t = 0.45;
      for (const sg of [1, -1]) {
        if (!barrierOn(i, sg)) continue;
        const o0 = side(a, sg * hw), o1 = side(b, sg * hw), i0 = side(a, sg * (hw - t)), i1 = side(b, sg * (hw - t));
        const ya = ey(a, sg), yb = ey(b, sg);
        wall(G, o0, o1, ya, yb, ya + barrier, yb + barrier, sg, a.s, b.s);
        wall(G, i0, i1, ya, yb, ya + barrier, yb + barrier, -sg, a.s, b.s);
        const top = sg > 0 ? [o0, o1, i1, i0] : [i0, i1, o1, o0], ty = [ya, yb, yb, ya];
        G.quad([top[0][0], ty[0] + barrier, top[0][1]], [top[1][0], ty[1] + barrier, top[1][1]], [top[2][0], ty[2] + barrier, top[2][1]], [top[3][0], ty[3] + barrier, top[3][1]], [0, 0, 1, 0, 1, 0.45, 0, 0.45]);
      }
    }
  }
  if (pierEvery > 0) {
    // Piers never stand in a carriageway: each station first tries its default columns, then slides along the deck,
    // and finally straddles the street below with a portal bent whose columns stand on the pavements either side.
    const rad = Math.hypot(pierW, pierDepth) / 2 + 0.6;
    const free = (a, t) => {
      const x = a.x - a.nx * t, z = a.z - a.nz * t;
      return !(o.skipPier && o.skipPier(x, z)) && !(o.blocked && o.blocked(x, z, rad));
    };
    const maxL = Math.max(hw * 2.2, hw + 14), minL = Math.max(pierW / 2 + 0.5, hw * 0.3);
    const plan = (j) => {
      const a = S[j];
      if (a.y - a.gnd < minClear) return null;
      const cols = pierCols.map((c) => c * hw);
      if (cols.every((t) => free(a, t))) return cols;
      let l = null, r = null;
      for (let t = minL; t <= maxL && (l === null || r === null); t += 0.5) {
        if (r === null && free(a, t)) r = t;
        if (l === null && free(a, -t)) l = -t;
      }
      return l !== null && r !== null ? [l, r] : null;
    };
    const half = Math.floor(pierEvery / 2);
    let last = -1e9;
    for (let i = 1; i < S.length - 1; i += pierEvery) {
      let j = -1, cols = null;
      for (let k = 0; k <= half && !cols; k++) {
        for (const jj of k ? [i + k, i - k] : [i]) {
          if (jj < 1 || jj > S.length - 2 || jj - last < Math.ceil(pierEvery / 2)) continue;
          const c = plan(jj); if (c) { j = jj; cols = c; break; }
        }
      }
      if (!cols) continue;
      last = j;
      const a = S[j], tx = a.nz, tz = -a.nx, ang = Math.atan2(tx, tz);
      M.makeTranslation(a.x, 0, a.z).multiply(R.makeRotationY(ang)); G.setTransform(M);
      G.set(L.PRECAST, CONC, NOFAC);
      const top = bot[j] - beam, lo = Math.min(...cols.map((c) => c - pierW / 2), -hw * 0.85), hi = Math.max(...cols.map((c) => c + pierW / 2), hw * 0.85);
      G.box((lo + hi) / 2, bot[j] - beam / 2, 0, hi - lo, beam, pierDepth + 0.5);
      for (const c of cols) {
        // column local +x maps to world -n (see free()), so its foot is at a - n*c
        const g = terrain.ground(a.x - a.nx * c, a.z - a.nz * c) - 0.8;
        G.box(c, (g + top) / 2, 0, pierW, top - g, pierDepth);
      }
      G.identity();
    }
  }
}

/* ---------- highway ---------- */
const smoothArr = (v, k = 3, passes = 3) => {
  let a = v;
  for (let p = 0; p < passes; p++) a = a.map((_, i) => { let s = 0, n = 0; for (let j = -k; j <= k; j++) { const q = a[i + j]; if (q !== undefined) { s += q; n++; } } return s / n; });
  return a;
};

export function generateHighway(radius, seed, o = {}) {
  const r = mulberry32((seed | 0) * 13 + 5), TWO = Math.PI * 2;
  const th0 = r() * Math.PI, off0 = (r() - 0.5) * 0.5 * radius, ph0 = r() * TWO;
  const th = o.th ?? th0, dir = [Math.cos(th), Math.sin(th)], perp = [-dir[1], dir[0]];
  const B = radius * 0.1, lam = (radius + 320) * 1.3, ph = o.ph ?? ph0, Lh = radius + 360, step = 14, H0 = 9;
  // o.through = [x, z]: choose the offset so the centre line passes exactly over that point
  let off = off0;
  if (o.through) { const t = o.through[0] * dir[0] + o.through[1] * dir[1], lat = o.through[0] * perp[0] + o.through[1] * perp[1]; off = lat - B * Math.sin((TWO * t) / lam + ph); }
  const P = [];
  for (let t = -Lh; t <= Lh + 1e-6; t += step) { const lat = off + B * Math.sin((TWO * t) / lam + ph); P.push([dir[0] * t + perp[0] * lat, dir[1] * t + perp[1] * lat, t]); }
  const taper = (t) => sstep(0, 1, Math.min(t + Lh, Lh - t) / 220);
  const raw = P.map(([x, z, t]) => terrain.base(x, z) + H0 * taper(t));
  // Smoothing alone lets the deck sink into a hill (the average of a dome is lower than its top), which leaves
  // streets with no headroom or the highway lying on the ground across them. The profile therefore has a hard
  // floor: the highest terrain under the full deck width plus the rise, then a grade limit that only ever raises.
  const need = P.map(([x, z, t], i) => {
    const q = P[Math.max(0, i - 1)], n = P[Math.min(P.length - 1, i + 1)], l = Math.hypot(n[0] - q[0], n[1] - q[1]) || 1, tx = (n[0] - q[0]) / l, tz = (n[1] - q[1]) / l;
    let g = -Infinity;
    for (const a of [-step / 2, 0, step / 2]) for (const b of [-HW_W / 2 - 2, 0, HW_W / 2 + 2]) g = Math.max(g, terrain.base(x + tx * a - tz * b, z + tz * a + tx * b));
    return g + H0 * taper(t);
  });
  const ys = smoothArr(raw).map((v, i) => Math.max(v, need[i])), MAXG = 0.07 * step;
  for (let i = 1; i < ys.length; i++) ys[i] = Math.max(ys[i], ys[i - 1] - MAXG);
  for (let i = ys.length - 2; i >= 0; i--) ys[i] = Math.max(ys[i], ys[i + 1] - MAXG);
  smoothArr(ys, 2, 2).forEach((v, i) => { ys[i] = Math.max(ys[i], v); }); // round the valleys of the envelope, never lower it
  let s = 0;
  const S = P.map((p, i) => {
    const q = P[Math.max(0, i - 1)], n = P[Math.min(P.length - 1, i + 1)];
    let tx = n[0] - q[0], tz = n[1] - q[1]; const l = Math.hypot(tx, tz) || 1; tx /= l; tz /= l;
    if (i) s += Math.hypot(p[0] - P[i - 1][0], p[1] - P[i - 1][1]);
    return { x: p[0], z: p[1], y: Math.max(ys[i], terrain.base(p[0], p[1])), nx: -tz, nz: tx, gnd: terrain.ground(p[0], p[1]), s };
  });
  return { S, w: HW_W, len: s };
}

/** nearest point on the highway centre line: {d, y, s} (d = lateral distance in metres) */
export function highwayNearest(H, x, z) {
  let best = null;
  const S = H.S;
  for (let i = 0; i < S.length - 1; i++) {
    const a = S[i], b = S[i + 1], dx = b.x - a.x, dz = b.z - a.z, l2 = dx * dx + dz * dz || 1;
    const t = Math.max(0, Math.min(1, ((x - a.x) * dx + (z - a.z) * dz) / l2)), px = a.x + dx * t, pz = a.z + dz * t, d = Math.hypot(x - px, z - pz);
    if (!best || d < best.d) best = { d, y: a.y + (b.y - a.y) * t, s: a.s + (b.s - a.s) * t, i, t };
  }
  return best;
}

/** road strip + underside + barriers + piers for the highway */
export function addHighway(G, L, H) {
  const hw = H.w / 2, gaps = H.gaps || [], noPier = H.noPier || [];
  // resampled at 3.5 m so barrier openings for merging ramps line up with the ramp tapers
  const S = [];
  for (let s = 0; ; s += 3.5) { const c = hwAt(H, Math.min(s, H.len)); S.push({ ...c, gnd: terrain.ground(c.x, c.z), s: Math.min(s, H.len) }); if (s >= H.len) break; }
  G.set(L.ASPHALT, [0.9, 0.9, 0.92], [H.len, H.w, 3, -1 - 1], 0.37);
  for (let i = 0; i < S.length - 1; i++) {
    const a = S[i], b = S[i + 1];
    G.quad([a.x + a.nx * hw, a.y, a.z + a.nz * hw], [b.x + b.nx * hw, b.y, b.z + b.nz * hw], [b.x - b.nx * hw, b.y, b.z - b.nz * hw], [a.x - a.nx * hw, a.y, a.z - a.nz * hw], [hw, a.s, hw, b.s, -hw, b.s, -hw, a.s]);
  }
  addDeckStructure(G, L, S, hw, {
    thick: 1.4, barrier: 0.95, barrierAlways: true, pierEvery: 8, pierCols: [-0.5, 0.5], pierW: 2.3, pierDepth: 2, minClear: 3,
    barrierOn: (i, sg) => !gaps.some((g) => g.side === sg && S[i].s < g.s1 && S[i + 1].s > g.s0),
    blocked: H.pierBlocked,
    skipPier: (x, z) => noPier.some((q) => { const d = Math.hypot(x - q.x, z - q.z); return d > q.r0 && d < q.r1; }),
  });
}

/** highway centre line interpolated at arc length s */
export function hwAt(H, s) {
  const S = H.S; s = Math.max(0, Math.min(H.len, s));
  let i = Math.min(S.length - 2, Math.max(0, Math.floor(s / 14)));
  while (i > 0 && S[i].s > s) i--;
  while (i < S.length - 2 && S[i + 1].s < s) i++;
  const a = S[i], b = S[i + 1], t = Math.max(0, Math.min(1, (s - a.s) / ((b.s - a.s) || 1)));
  const nx = a.nx + (b.nx - a.nx) * t, nz = a.nz + (b.nz - a.nz) * t, nl = Math.hypot(nx, nz) || 1;
  return { x: a.x + (b.x - a.x) * t, z: a.z + (b.z - a.z) * t, y: a.y + (b.y - a.y) * t, nx: nx / nl, nz: nz / nl };
}
