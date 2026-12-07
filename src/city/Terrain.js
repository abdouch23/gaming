// Smooth heightfield shared by the whole city (roads, pads, buildings, props, player, physics).
// base(x,z)   : road-level surface, hills only (roads follow it, so they bridge any river for free)
// ground(x,z) : actual terrain = base minus the river valley
// With amount = 0 and no river everything is flat (base = ground = 0) and the old behaviour is unchanged.
import { mulberry32 } from '../core/rng.js';

export const sstep = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };

function hash(ix, iz, s) {
  let h = Math.imul(ix, 374761393) ^ Math.imul(iz, 668265263) ^ Math.imul(s, 1103515245);
  h = Math.imul(h ^ (h >>> 13), 1274126177); h ^= h >>> 16;
  return (h >>> 0) / 4294967296;
}
function vnoise(x, z, s) {
  const ix = Math.floor(x), iz = Math.floor(z), fx = x - ix, fz = z - iz, u = fx * fx * (3 - 2 * fx), v = fz * fz * (3 - 2 * fz);
  const a = hash(ix, iz, s), b = hash(ix + 1, iz, s), c = hash(ix, iz + 1, s), d = hash(ix + 1, iz + 1, s);
  const ab = a + (b - a) * u, cd = c + (d - c) * u;
  return ab + (cd - ab) * v;
}
const LAMBDA = [900, 450, 225], WGT = [1, 0.5, 0.22];

export const terrain = {
  on: false, k: 0, ext: 1600, radius: 300, seed: 0, ox: 0, oz: 0, raw0: 0, river: null, hills: [],
  raw(x, z) {
    let h = 0;
    for (let i = 0; i < 3; i++) h += WGT[i] * (vnoise(x / LAMBDA[i] + this.ox, z / LAMBDA[i] + this.oz, this.seed + i) - 0.5);
    return h;
  },
  fade(x, z) { return 1 - sstep(this.ext * 0.7, this.ext, Math.hypot(x, z)); },
  base(x, z) {
    let h = this.k ? this.k * (this.raw(x, z) - this.raw0) : 0;
    for (const H of this.hills) h += H.h * (1 - sstep(0, H.r, Math.hypot(x - H.x, z - H.z))); // smoothstep dome: max grade 1.5 h/r
    return h && h * this.fade(x, z);
  },
  /** distance to the river centre line (analytic, O(1)); Infinity without a river */
  riverDist(x, z) {
    const R = this.river; if (!R) return Infinity;
    const t = x * R.dir[0] + z * R.dir[1], ph = (2 * Math.PI * t) / R.lam + R.ph;
    const u = x * R.perp[0] + z * R.perp[1] - R.d0 - R.A * Math.sin(ph), dm = R.A * (2 * Math.PI / R.lam) * Math.cos(ph);
    return Math.abs(u) / Math.sqrt(1 + dm * dm);
  },
  carve(x, z) {
    const R = this.river; if (!R) return 0;
    return R.D * (1 - sstep(R.W * 0.55, R.W + R.bank, this.riverDist(x, z))) * this.fade(x, z);
  },
  ground(x, z) { return this.base(x, z) - this.carve(x, z); },
  /** world point on the river centre line at axis coordinate t */
  riverPoint(t) {
    const R = this.river, m = R.A * Math.sin((2 * Math.PI * t) / R.lam + R.ph), s = R.d0 + m;
    return [R.dir[0] * t + R.perp[0] * s, R.dir[1] * t + R.perp[1] * s];
  },
  waterY(t) { const [x, z] = this.riverPoint(t); return this.base(x, z) - this.river.D * 0.38 * this.fade(x, z); },
  waterAt(x, z) { return this.base(x, z) - this.river.D * 0.38 * this.fade(x, z); },
  /** true when the point is inside the valley corridor (no blocks are built there) */
  inValley(x, z, margin = 10) { const R = this.river; return !!R && this.riverDist(x, z) < R.W + margin; },
};

export function setupTerrain({ seed = 0, radius = 300, amount = 1, river = 1, hills = 0 } = {}) {
  const T = terrain, r = mulberry32((seed | 0) * 7 + 11);
  T.seed = seed | 0; T.radius = radius; T.ext = Math.max(1600, radius * 2.6); T.river = null; T.k = 0; T.hills = [];
  T.ox = r() * 1000; T.oz = r() * 1000; T.raw0 = 0;
  T.on = amount > 0 || hills > 0 || (river > 0 && radius >= 120);
  if (amount > 0) {
    T.raw0 = T.raw(0, 0);
    const sl = [], R = radius * 1.15 + 60;
    for (let x = -R; x <= R; x += 30) for (let z = -R; z <= R; z += 30) {
      sl.push(Math.hypot((T.raw(x + 8, z) - T.raw(x - 8, z)) / 16, (T.raw(x, z + 8) - T.raw(x, z - 8)) / 16));
    }
    sl.sort((a, b) => a - b);
    T.k = (0.045 * amount) / Math.max(1e-4, sl[Math.floor(sl.length * 0.9)] || 1e-3);
  }
  if (river > 0 && radius >= 120) {
    const th = r() * Math.PI, dir = [Math.cos(th), Math.sin(th)];
    T.river = {
      dir, perp: [-dir[1], dir[0]], d0: (r() - 0.5) * 0.7 * radius, A: Math.min(28, Math.max(10, radius * 0.045)),
      lam: Math.max(900, radius * 2.4) + r() * 400, ph: r() * Math.PI * 2, W: 13 + r() * 5, D: 6, bank: 38,
    };
  }
  if (hills > 0 && radius >= 120) { // large hills on the outskirts that the city climbs, kept away from the river
    const n = hills >= 0.5 ? 2 : 1, a0 = r() * Math.PI * 2;
    for (let i = 0; i < n; i++) {
      const R = Math.max(220, radius * (0.55 + r() * 0.2)), Hh = (28 + r() * 14) * hills * (R / 300); // ~40-55 m: grades up to ~1.5 h/r = 15-20 %
      let best = null;
      for (let k = 0; k < 12; k++) {
        const a = a0 + i * Math.PI + (k - 6) * 0.35, d = radius * (0.28 + r() * 0.2), x = Math.cos(a) * d, z = Math.sin(a) * d;
        const clear = T.river ? T.riverDist(x, z) - R * 0.85 : 1e9 - k;
        if (!best || clear > best.clear) best = { x, z, clear };
      }
      T.hills.push({ x: best.x, z: best.z, r: R, h: Hh });
    }
  }
  return T;
}

/** least-squares plane y = y0 + a (x-x0) + b (z-z0) through fn over the points; slope clamped to maxSlope */
export function fitPlane(pts, fn, maxSlope = 0.06) {
  let mx = 0, mz = 0, my = 0; const ys = pts.map((q) => fn(q[0], q[1]));
  pts.forEach((q, i) => { mx += q[0]; mz += q[1]; my += ys[i]; });
  const n = pts.length; mx /= n; mz /= n; my /= n;
  let sxx = 0, szz = 0, sxz = 0, sxy = 0, szy = 0;
  pts.forEach((q, i) => { const dx = q[0] - mx, dz = q[1] - mz, dy = ys[i] - my; sxx += dx * dx; szz += dz * dz; sxz += dx * dz; sxy += dx * dy; szy += dz * dy; });
  const det = sxx * szz - sxz * sxz;
  let a = 0, b = 0;
  if (Math.abs(det) > 1e-6) { a = (sxy * szz - szy * sxz) / det; b = (szy * sxx - sxy * sxz) / det; }
  const g = Math.hypot(a, b); if (g > maxSlope) { a *= maxSlope / g; b *= maxSlope / g; }
  return { x0: mx, z0: mz, y0: my, a, b };
}
export const planeY = (P, x, z) => P.y0 + P.a * (x - P.x0) + P.b * (z - P.z0);
export const FLAT = { x0: 0, z0: 0, y0: 0, a: 0, b: 0 };
