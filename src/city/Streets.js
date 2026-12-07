// Street geometry (asphalt road strips with road-space UVs, intersections, granite curbs, sidewalks,
// lawns, park paths) plus lamps and cars. Road markings, tyre tracks and puddles are painted in the
// city shader from the strip UVs (see CityMaterials), so they stay crisp at any distance.
import * as THREE from 'three';
import { mergeGeometries } from 'three/addons/utils/BufferGeometryUtils.js';
import { GeoBuilder } from './GeoBuilder.js';
import { L } from '../materials/layers.js';
import { CURB_H } from './CityLayout.js';
import { mulberry32 } from '../core/rng.js';
import { terrain, sstep } from './Terrain.js';
import { addDeckStructure, addHighway } from './Deck.js';
import { addInterchanges, interchangePaths } from './Interchange.js';
import * as G2 from '../core/geom2d.js';

const NOFAC = [0, 0, 0, 0];
const world = (x, z) => [x, -z];

export function buildGround(layout) {
  const G = new GeoBuilder(1 << 17), h = CURB_H, T = terrain, by = (x, z) => T.base(x, z);
  G.baseFn = by;
  // fallback asphalt under the whole network (only visible through tiny gaps)
  G.set(L.ASPHALT, [0.8, 0.8, 0.82], NOFAC);
  if (!T.on) G.capXZ(G2.inset(layout.hull, -layout.maxW / 2 - 0.5), -0.06, world);

  // road strips: u = across (m, + = right of travel direction), v = along (m from the strip start)
  for (const ch of layout.chains) {
    if (ch.stub) { // street cut by an interchange ramp: paved plaza instead of asphalt
      const P = [], Q = [], st = ch.stub, n = Math.max(1, Math.ceil((st[1] - st[0]) / 3));
      for (let k = 0; k <= n; k++) { const s = st[0] + ((st[1] - st[0]) * k) / n, q = ch.pl.at(s), nr = G2.inward(ch.pl.tangent(Math.min(s, ch.pl.length - 1e-3))); P.push(G2.add(q, G2.mul(nr, ch.w / 2 + 0.05))); Q.push(G2.sub(q, G2.mul(nr, ch.w / 2 + 0.05))); }
      const poly = P.concat(Q.reverse()); G.set(L.PAVERS, [0.95, 0.95, 0.95], NOFAC);
      if (T.on) G.capField(G2.area(poly) < 0 ? poly.reverse() : poly, (x, z) => by(x, z) + 0.02, 2.5, world); else G.capXZ(poly, 0.02, world);
    }
    if (ch.removed) continue;
    const len = ch.s1 - ch.s0; if (len < 1) continue;
    const pl = ch.pl, hw = ch.w / 2;
    let pts = [{ p: pl.at(ch.s0), s: ch.s0 }, ...pl.between(ch.s0, ch.s1).map((v) => ({ p: v.p, s: v.s })), { p: pl.at(ch.s1), s: ch.s1 }];
    if (T.on) { const dense = []; for (let i = 0; i < pts.length - 1; i++) { const n = Math.max(1, Math.ceil((pts[i + 1].s - pts[i].s) / 3)); for (let k = 0; k < n; k++) { const s = pts[i].s + ((pts[i + 1].s - pts[i].s) * k) / n; dense.push(k ? { p: pl.at(s), s } : pts[i]); } } dense.push(pts[pts.length - 1]); pts = dense; }
    const R = [], Lf = [];
    pts.forEach((q, i) => {
      let nr;
      if (i === 0 || i === pts.length - 1) nr = G2.inward(pl.tangent(Math.min(q.s, pl.length - 1e-3)));
      else {
        const t1 = G2.norm(G2.sub(q.p, pts[i - 1].p)), t2 = G2.norm(G2.sub(pts[i + 1].p, q.p)), n1 = G2.inward(t1);
        nr = G2.norm(G2.add(n1, G2.inward(t2))); nr = G2.mul(nr, 1 / Math.max(0.5, G2.dot(nr, n1))); // mitre
      }
      R.push(G2.add(q.p, G2.mul(nr, hw))); Lf.push(G2.sub(q.p, G2.mul(nr, hw)));
    });
    const flags = (ch.avenue ? 1 : 0) + (ch.cross.a ? 2 : 0) + (ch.cross.b ? 4 : 0) + (ch.cobble ? 8 : 0);
    G.set(ch.cobble ? L.COBBLE : L.ASPHALT, [1, 1, 1], [len, ch.w, ch.lanes, -1 - flags], (ch.id * 0.618) % 1);
    for (let i = 0; i < pts.length - 1; i++) {
      const v0 = pts[i].s - ch.s0, v1 = pts[i + 1].s - ch.s0, nc = T.on ? Math.max(1, Math.ceil(ch.w / 3)) : 1;
      const at = (E0, E1, j) => { const t = j / nc, x = E0[0] + (E1[0] - E0[0]) * t, z = E0[1] + (E1[1] - E0[1]) * t; return [x, by(x, z), z]; };
      for (let j = 0; j < nc; j++) {
        const u0 = hw - (2 * hw * j) / nc, u1 = hw - (2 * hw * (j + 1)) / nc;
        G.quad(at(R[i], Lf[i], j), at(R[i + 1], Lf[i + 1], j), at(R[i + 1], Lf[i + 1], j + 1), at(R[i], Lf[i], j + 1), [u0, v0, u0, v1, u1, v1, u1, v0]);
      }
    }
    if (T.on) { // bridges / embankments where the road runs above the terrain (river valleys)
      const S = pts.map((q, i) => {
        const a = pts[Math.max(0, i - 1)].p, b = pts[Math.min(pts.length - 1, i + 1)].p, t = G2.norm(G2.sub(b, a)), c = q.p;
        // fascia and barriers sit on the mitred strip edges at the edge heights, so they meet the deck surface exactly
        const flip = (R[i][0] - c[0]) * -t[1] + (R[i][1] - c[1]) * t[0] < 0, er = flip ? Lf[i] : R[i], el = flip ? R[i] : Lf[i];
        return { x: c[0], z: c[1], y: by(c[0], c[1]), nx: -t[1], nz: t[0], gnd: T.ground(c[0], c[1]), s: q.s, er, el, yr: by(er[0], er[1]), yl: by(el[0], el[1]) };
      });
      if (S.some((q) => q.y - q.gnd > 0.3)) addDeckStructure(G, L, S, hw, { thick: 1.0, barrier: 0.85, pierEvery: 4, pierCols: [0], pierW: Math.min(hw * 0.9, 6), pierDepth: 1.8, minClear: 2.5 });
    }
  }
  G.set(L.ASPHALT, [0.86, 0.86, 0.88], NOFAC);
  // One height field H = by for everything: road = H, sidewalk = H + h, lawn = H + h + 0.1. Every surface is
  // tessellated at <= 2.5 m so the piecewise-linear meshes agree with H (and with each other) to millimetres.
  const cap = (poly, Y) => (T.on ? G.capField(poly, Y, 2.5, world) : G.capXZ(poly, Y, world));
  const walls = (poly, y0, y1) => (T.on ? G.wallsField(poly, y0, y1, 2.5) : G.wallsXZ(poly, y0, y1));
  for (const it of layout.intersections) if (it.poly.length >= 3) cap(it.poly, by);
  if (T.river) { // intersections over the valley: edges that are not road mouths get a fascia + barrier, plus a pier
    for (const it of layout.intersections) {
      const P = it.poly, n = P.length; if (n < 3) continue;
      const cx = P.reduce((s, q) => s + q[0], 0) / n, cz = P.reduce((s, q) => s + q[1], 0) / n;
      if (by(cx, cz) - T.ground(cx, cz) < 0.3) continue;
      for (let i = 0; i < n; i++) {
        const a = P[i], b = P[(i + 1) % n], m = [(a[0] + b[0]) / 2, (a[1] + b[1]) / 2], d = G2.norm(G2.sub(m, [cx, cz]));
        if (layout.roadAt(m[0] + d[0] * 1.5, m[1] + d[1] * 1.5)) continue;
        addEdgeBarrier(G, L, densifyLine(a, b, 3), [cx, cz]);
      }
      const clear = by(cx, cz) - T.ground(cx, cz);
      if (clear > 2.5) { G.set(L.PRECAST, [0.72, 0.72, 0.7], NOFAC); const g = T.ground(cx, cz) - 0.8, t = by(cx, cz) - 1.0; G.box(cx, (g + t) / 2, cz, 4.5, t - g, 4.5); }
    }
  }

  for (const b of layout.blocks) {
    const lf = layout.curbLift || (() => 1), top = (x, z, off) => by(x, z) + off * lf(x, z); // lowered at ramp mouths
    G.set(L.CURB, [1, 1, 1], NOFAC);
    walls(b.curb, (x, z) => by(x, z) - 0.08, (x, z) => top(x, z, h));
    // granite curb top band (curb and inner outlines share vertex indices)
    let acc = 0;
    for (let i = 0; i < b.curb.length; i++) {
      const a = b.curb[i], c = b.curb[(i + 1) % b.curb.length], ia = b.inner[i], ic = b.inner[(i + 1) % b.inner.length], len = G2.dist(a, c);
      const k = T.on ? Math.max(1, Math.ceil(len / 2.5)) : 1, lp = (p, q, t) => [p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t];
      for (let j = 0; j < k; j++) {
        const A = lp(a, c, j / k), C = lp(a, c, (j + 1) / k), IA = lp(ia, ic, j / k), IC = lp(ia, ic, (j + 1) / k), s0 = acc + (len * j) / k, s1 = acc + (len * (j + 1)) / k;
        G.quad([C[0], top(C[0], C[1], h), C[1]], [A[0], top(A[0], A[1], h), A[1]], [IA[0], top(IA[0], IA[1], h), IA[1]], [IC[0], top(IC[0], IC[1], h), IC[1]], [s1, 0, s0, 0, s0, 0.3, s1, 0.3]);
      }
      acc += len;
    }
    G.set(b.walk ?? L.PAVERS, [1, 1, 1], NOFAC);
    cap(b.inner, (x, z) => top(x, z, h));
    if (b.lawn) {
      const lh = h + 0.1;
      G.set(L.CURB, [0.88, 0.88, 0.88], NOFAC); walls(b.lot, (x, z) => top(x, z, h), (x, z) => top(x, z, lh));
      G.set(L.GRASS, [1, 1, 1], NOFAC); cap(b.lot, (x, z) => top(x, z, lh));
      for (const pa of b.paths) {
        G.set(b.plaza ? L.PAVERS : L.GRAVEL, b.plaza ? [1.05, 1.02, 0.98] : [1.15, 1.08, 0.95], NOFAC);
        if (pa.ring) {
          const ring = [], inr = [];
          for (let k = 0; k < 48; k++) { const a = (k / 48) * Math.PI * 2; ring.push([pa.c[0] + Math.cos(a) * (pa.r + 3), pa.c[1] + Math.sin(a) * (pa.r + 3)]); inr.push([pa.c[0] + Math.cos(a) * pa.r, pa.c[1] + Math.sin(a) * pa.r]); }
          const Y = (q) => top(q[0], q[1], lh + 0.02);
          for (let k = 0; k < 48; k++) { const a = ring[k], c = ring[(k + 1) % 48], ia = inr[k], ic = inr[(k + 1) % 48]; G.quad([c[0], Y(c), c[1]], [a[0], Y(a), a[1]], [ia[0], Y(ia), ia[1]], [ic[0], Y(ic), ic[1]], [c[0], -c[1], a[0], -a[1], ia[0], -ia[1], ic[0], -ic[1]]); }
          continue;
        }
        const d = G2.norm(G2.sub(pa.b, pa.a)), n = G2.mul(G2.inward(d), pa.w / 2);
        const q = [G2.add(pa.a, n), G2.sub(pa.a, n), G2.sub(pa.b, n), G2.add(pa.b, n)];
        cap(q, (x, z) => top(x, z, lh + 0.015));
      }
    }
  }
  if (layout.highway) addHighway(G, L, layout.highway);
  addInterchanges(G, L, layout, cap, walls, addDeckStructure);
  return G.build();
}

function densifyLine(a, b, step) {
  const k = Math.max(1, Math.ceil(G2.dist(a, b) / step)), o = [];
  for (let j = 0; j <= k; j++) o.push([a[0] + ((b[0] - a[0]) * j) / k, a[1] + ((b[1] - a[1]) * j) / k]);
  return o;
}
/** open deck edge along pts (polyline), inside towards c: fascia down to the valley floor + 0.85 m barrier */
function addEdgeBarrier(G, L, pts, c) {
  const T = terrain, NOFAC = [0, 0, 0, 0];
  G.set(L.PRECAST, [0.72, 0.72, 0.7], NOFAC);
  for (let i = 0; i < pts.length - 1; i++) {
    const a = pts[i], b = pts[i + 1], t = G2.norm(G2.sub(b, a)); let n = G2.inward(t);
    if (G2.dot(n, G2.sub(c, a)) > 0) n = G2.mul(n, -1); // n points outward
    const ya = T.base(a[0], a[1]), yb = T.base(b[0], b[1]), ga = T.ground(a[0], a[1]) - 0.3, gb = T.ground(b[0], b[1]) - 0.3;
    const ia = G2.sub(a, G2.mul(n, 0.45)), ib = G2.sub(b, G2.mul(n, 0.45)), H = 0.85;
    const face = (p, q, y0p, y0q, y1p, y1q, nn) => { // wall facing nn
      const out = G2.dot(nn, G2.inward(G2.norm(G2.sub(q, p)))) > 0;
      const A = [p[0], y0p, p[1]], B = [q[0], y0q, q[1]], C = [q[0], y1q, q[1]], D = [p[0], y1p, p[1]], L0 = G2.dist(p, q);
      if (out) G.quad(A, B, C, D, [0, y0p, L0, y0q, L0, y1q, 0, y1p]); else G.quad(B, A, D, C, [L0, y0q, 0, y0p, 0, y1p, L0, y1q]);
    };
    face(a, b, ga, gb, ya + H, yb + H, n);
    face(ia, ib, ya, yb, ya + H, yb + H, G2.mul(n, -1));
    const A = [a[0], ya + H, a[1]], B = [b[0], yb + H, b[1]], C = [ib[0], yb + H, ib[1]], D = [ia[0], ya + H, ia[1]];
    if (G2.dot(n, G2.inward(t)) > 0) G.quad(A, B, C, D, [0, 0, 1, 0, 1, 0.45, 0, 0.45]); else G.quad(D, C, B, A, [0, 0.45, 1, 0.45, 1, 0, 0, 0]);
  }
}

export function buildFarGround(layout) {
  const G = new GeoBuilder(16), T = terrain;
  G.set(L.GRASS, [0.85, 0.9, 0.8], NOFAC);
  const S = 5000;
  const E = terrain.on && layout ? terrain.ext : 0, Y = -0.09;
  const rect = (x0, z0, x1, z1) => G.quad([x0, Y, z1], [x1, Y, z1], [x1, Y, z0], [x0, Y, z0], [x0, -z1, x1, -z1, x1, -z0, x0, -z0]);
  if (!E) rect(-S, -S, S, S);
  else { rect(-S, E, S, S); rect(-S, -S, S, -E); rect(-S, -E, -E, E); rect(E, -E, S, E); }
  if (T.on && layout) {
    G.baseFn = (x, z) => T.ground(x, z);
    const hull = layout.hull, R = layout.radius * 1.4, ext = T.ext, step = ext > 1800 ? 16 : 12, n = Math.ceil((2 * ext) / step);
    const gy = (x, z) => {
      let dip = 0;
      if (Math.abs(x) < R && Math.abs(z) < R && G2.pointInPoly([x, z], hull)) dip = 0.6 * sstep(0, 30, G2.distToPoly([x, z], hull));
      return T.ground(x, z) - dip;
    };
    const H = new Float32Array((n + 1) * (n + 1));
    for (let i = 0; i <= n; i++) for (let j = 0; j <= n; j++) H[i * (n + 1) + j] = gy(-ext + i * step, -ext + j * step);
    const hv = (i, j) => H[Math.min(n, Math.max(0, i)) * (n + 1) + Math.min(n, Math.max(0, j))];
    const nrmAt = (i, j) => { const gx = (hv(i + 1, j) - hv(i - 1, j)) / (2 * step), gz = (hv(i, j + 1) - hv(i, j - 1)) / (2 * step), l = Math.hypot(gx, 1, gz); return [-gx / l, 1 / l, -gz / l, Math.hypot(gx, gz)]; };
    const rv = T.river;
    for (let i = 0; i < n; i++) for (let j = 0; j < n; j++) {
      const x0 = -ext + i * step, z0 = -ext + j * step, x1 = x0 + step, z1 = z0 + step;
      const c = [nrmAt(i, j), nrmAt(i + 1, j), nrmAt(i + 1, j + 1), nrmAt(i, j + 1)], slope = (c[0][3] + c[1][3] + c[2][3] + c[3][3]) / 4;
      const mx = (x0 + x1) / 2, mz = (z0 + z1) / 2, rd = rv ? T.riverDist(mx, mz) : Infinity;
      const h01 = ((i * 73856093) ^ (j * 19349663)) & 255;
      if (rv && rd < rv.W + 6) G.set(L.GRAVEL, [0.8, 0.78, 0.72], NOFAC);
      else if (slope > 0.3) G.set(L.RUSTIC, [0.62, 0.6, 0.55], NOFAC);
      else G.set(L.GRASS, [0.78 + (h01 / 255) * 0.14, 0.88 + (h01 / 255) * 0.08, 0.72 + (h01 / 255) * 0.1], NOFAC);
      const P = [[x0, z0, i, j], [x1, z0, i + 1, j], [x1, z1, i + 1, j + 1], [x0, z1, i, j + 1]];
      const ids = P.map((q, k) => G.vert(q[0], hv(q[2], q[3]), q[1], c[k][0], c[k][1], c[k][2], q[0], -q[1]));
      G._idx(ids[0], ids[3], ids[2], ids[0], ids[2], ids[1]);
    }
  }
  return G.build();
}

/** river surface: a flat-across ribbon following the valley; the terrain pokes through at the banks */
export function buildWater() {
  const T = terrain, R = T.river;
  if (!R) return null;
  const pos = [], idx = [], uv = [];
  const wh = R.W + R.bank * 0.9;
  let k = 0;
  for (let t = -T.ext; t <= T.ext; t += 20) {
    const [x, z] = T.riverPoint(t), [x2, z2] = T.riverPoint(t + 1);
    if (T.fade(x, z) < 0.55) continue;
    let tx = x2 - x, tz = z2 - z; const l = Math.hypot(tx, tz) || 1; tx /= l; tz /= l;
    const y = T.waterY(t), nx = -tz, nz = tx;
    pos.push(x + nx * wh, y, z + nz * wh, x - nx * wh, y, z - nz * wh);
    uv.push((x + nx * wh) / 12, (z + nz * wh) / 12, (x - nx * wh) / 12, (z - nz * wh) / 12);
    if (k) { const a = (k - 1) * 2; idx.push(a, a + 2, a + 1, a + 1, a + 2, a + 3); }
    k++;
  }
  if (k < 2) return null;
  const g = new THREE.BufferGeometry();
  g.setAttribute('position', new THREE.Float32BufferAttribute(pos, 3));
  g.setAttribute('normal', new THREE.Float32BufferAttribute(new Array(pos.length / 3).fill(0).flatMap(() => [0, 1, 0]), 3));
  g.setAttribute('uv', new THREE.Float32BufferAttribute(uv, 2));
  g.setIndex(idx);
  return g;
}

/* ---------- props ---------- */
const flat = (g) => (g.index ? g.toNonIndexed() : g);
function paint(g, rgb, emit = 0) {
  const n = g.attributes.position.count, c = new Float32Array(n * 3), e = new Float32Array(n);
  for (let i = 0; i < n; i++) { c[i * 3] = rgb[0]; c[i * 3 + 1] = rgb[1]; c[i * 3 + 2] = rgb[2]; e[i] = emit; }
  g.setAttribute('color', new THREE.BufferAttribute(c, 3)); g.setAttribute('aEmit', new THREE.BufferAttribute(e, 1));
  return g;
}
export function lampGeometry() {
  const pole = new THREE.CylinderGeometry(0.07, 0.11, 7.6, 10).translate(0, 3.8, 0);
  const base = new THREE.CylinderGeometry(0.18, 0.24, 0.7, 10).translate(0, 0.35, 0);
  const ring = new THREE.TorusGeometry(0.12, 0.03, 6, 12).rotateX(Math.PI / 2).translate(0, 0.9, 0);
  const arm = new THREE.CylinderGeometry(0.04, 0.05, 1.9, 6).rotateX(Math.PI / 2).translate(0, 7.45, 0.9);
  const head = new THREE.BoxGeometry(0.42, 0.14, 0.8).translate(0, 7.4, 1.85);
  return mergeGeometries([pole, base, ring, arm, head].map(flat));
}
export function carGeometry() {
  const body = new THREE.BoxGeometry(1.85, 0.62, 4.4, 1, 1, 4), p = body.attributes.position;
  for (let i = 0; i < p.count; i++) { const z = p.getZ(i), y = p.getY(i); if (Math.abs(z) > 1.9 && y > 0) p.setY(i, y - 0.12); } // sloped bonnet / boot
  body.translate(0, 0.62, 0);
  const cabin = new THREE.BoxGeometry(1.62, 0.6, 2.3), cp = cabin.attributes.position;
  for (let i = 0; i < cp.count; i++) if (cp.getY(i) > 0) { cp.setX(i, cp.getX(i) * 0.9); cp.setZ(i, cp.getZ(i) * 0.82); } // tapered greenhouse
  cabin.translate(0, 1.22, -0.25);
  const parts = [
    paint(body, [1, 1, 1]),
    paint(cabin, [0.05, 0.06, 0.07]),
    paint(new THREE.BoxGeometry(0.4, 0.14, 0.05).translate(-0.62, 0.66, 2.21), [1, 1, 0.9], 1),
    paint(new THREE.BoxGeometry(0.4, 0.14, 0.05).translate(0.62, 0.66, 2.21), [1, 1, 0.9], 1),
    paint(new THREE.BoxGeometry(0.45, 0.12, 0.05).translate(-0.6, 0.74, -2.21), [0.8, 0.05, 0.03], 2),
    paint(new THREE.BoxGeometry(0.45, 0.12, 0.05).translate(0.6, 0.74, -2.21), [0.8, 0.05, 0.03], 2),
  ];
  for (const [x, z] of [[-0.86, 1.4], [0.86, 1.4], [-0.86, -1.35], [0.86, -1.35]]) parts.push(paint(new THREE.CylinderGeometry(0.34, 0.34, 0.24, 12).rotateZ(Math.PI / 2).translate(x, 0.34, z), [0.04, 0.04, 0.04]));
  return mergeGeometries(parts.map(flat));
}

const CAR_COLORS = [0xe8e8e8, 0x1a1a1a, 0x8a1010, 0x16305e, 0x707478, 0xb0b4b8, 0x2c4a30, 0xc9a227, 0x4a2a1a, 0xffffff];

export class StreetProps {
  constructor(layout, lighting) {
    this.group = new THREE.Group();
    this.night = lighting.uniforms.uNight;
    this.layout = layout;
    const r = mulberry32(layout.seed + 77), m4 = new THREE.Matrix4(), q = new THREE.Quaternion(), up = new THREE.Vector3(0, 1, 0);
    const p = new THREE.Vector3(), s = new THREE.Vector3(1, 1, 1), col = new THREE.Color();
    const nL = Math.max(1, layout.lamps.length);

    // lamps
    const lampMat = new THREE.MeshStandardMaterial({ color: 0x24272a, metalness: 0.75, roughness: 0.4 });
    const lamps = new THREE.InstancedMesh(lampGeometry(), lampMat, nL);
    this.bulbMat = new THREE.MeshStandardMaterial({ color: 0x222222, emissive: 0xffc27a, emissiveIntensity: 0 });
    const bulbs = new THREE.InstancedMesh(new THREE.PlaneGeometry(0.34, 0.7).rotateX(Math.PI / 2).translate(0, 7.32, 1.85), this.bulbMat, nL);
    const poolTex = (() => {
      const c = document.createElement('canvas'); c.width = c.height = 128; const g = c.getContext('2d');
      const gr = g.createRadialGradient(64, 64, 0, 64, 64, 64); gr.addColorStop(0, 'rgba(255,255,255,1)'); gr.addColorStop(0.45, 'rgba(255,255,255,.35)'); gr.addColorStop(1, 'rgba(255,255,255,0)');
      g.fillStyle = gr; g.fillRect(0, 0, 128, 128); const t = new THREE.CanvasTexture(c); t.colorSpace = THREE.SRGBColorSpace; return t;
    })();
    this.poolMat = new THREE.MeshBasicMaterial({ map: poolTex, color: 0xffb060, transparent: true, opacity: 0, blending: THREE.AdditiveBlending, depthWrite: false, polygonOffset: true, polygonOffsetFactor: -4 });
    const pools = new THREE.InstancedMesh(new THREE.PlaneGeometry(15, 15).rotateX(-Math.PI / 2), this.poolMat, nL);
    lamps.count = bulbs.count = pools.count = layout.lamps.length;
    layout.lamps.forEach((l, i) => {
      q.setFromAxisAngle(up, l.ry); p.set(l.x, l.y ?? CURB_H, l.z); m4.compose(p, q, s);
      lamps.setMatrixAt(i, m4); bulbs.setMatrixAt(i, m4);
      const off = new THREE.Vector3(0, 0, 2.2).applyQuaternion(q);
      pools.setMatrixAt(i, new THREE.Matrix4().makeTranslation(l.x + off.x, (l.y ?? CURB_H) + 0.05, l.z + off.z));
    });
    lamps.castShadow = true; lamps.receiveShadow = true; pools.userData.noAO = true; pools.renderOrder = 2;
    this.group.add(lamps, bulbs, pools);

    // cars: parked + traffic following the road graph (right-hand traffic, smooth turns)
    const carMat = new THREE.MeshStandardMaterial({ vertexColors: true, metalness: 0.6, roughness: 0.28 });
    carMat.onBeforeCompile = (sh) => {
      sh.uniforms.uNight = this.night;
      sh.vertexShader = sh.vertexShader.replace('#include <common>', '#include <common>\nattribute float aEmit; varying float vEmit;')
        .replace('#include <begin_vertex>', '#include <begin_vertex>\nvEmit = aEmit;');
      sh.fragmentShader = sh.fragmentShader.replace('#include <common>', '#include <common>\nuniform float uNight; varying float vEmit;')
        .replace('#include <emissivemap_fragment>', `#include <emissivemap_fragment>
          if (vEmit > .5 && vEmit < 1.5) totalEmissiveRadiance += vec3(1., .92, .75) * (.2 + uNight * 6.);
          else if (vEmit > 1.5) totalEmissiveRadiance += vec3(1., .05, .02) * (.3 + uNight * 3.);`);
    };
    carMat.customProgramCacheKey = () => 'car-v1';
    const cars = (layout.params.cars ?? 1);
    const moving = [];
    for (const ch of layout.chains) {
      if (ch.removed) continue;
      const len = ch.s1 - ch.s0; if (len < 8) continue;
      const n = Math.floor((len / 110) * cars + r());
      for (let k = 0; k < n; k++) {
        const dir = r() < 0.5 ? 1 : -1, lane = Math.floor(r() * ch.lanes);
        moving.push({ ch, dir, lane, s: ch.s0 + r() * len, v: r.range(8, 13), turn: null });
      }
    }
    if (layout.highway) {
      const H = layout.highway, nh = Math.floor((H.len / 38) * cars);
      for (let k = 0; k < nh; k++) moving.push({ hw: H, dir: r() < 0.5 ? 1 : -1, lane: Math.floor(r() * 3), s: r() * H.len, v: r.range(17, 25) });
    }
    for (const P of interchangePaths(layout)) { // ramps (one way) and roundabout rings (loop)
      const np = Math.max(1, Math.floor((P.len / (P.loop ? 30 : 60)) * cars));
      for (let k = 0; k < np; k++) moving.push({ path: P, s: (P.len * (k + r() * 0.5)) / np, v: P.loop ? r.range(6, 8) : r.range(11, 15) });
    }
    this.rbAt = new Map((layout.interchanges?.roundabouts || []).map((rb) => [rb.node, rb]));
    this.moving = moving;
    const total = Math.max(1, layout.parked.length + moving.length);
    this.cars = new THREE.InstancedMesh(carGeometry(), carMat, total);
    this.cars.count = layout.parked.length + moving.length;
    layout.parked.forEach((c, i) => {
      q.setFromAxisAngle(up, c.ry); p.set(c.x, c.y ?? 0, c.z); this.cars.setMatrixAt(i, m4.compose(p, q, s));
      this.cars.setColorAt(i, col.set(CAR_COLORS[Math.floor(r() * CAR_COLORS.length)]));
    });
    this.movingOffset = layout.parked.length;
    moving.forEach((c, i) => this.cars.setColorAt(this.movingOffset + i, col.set(CAR_COLORS[Math.floor(r() * CAR_COLORS.length)])));
    this.cars.castShadow = true; this.cars.receiveShadow = true; this.cars.frustumCulled = false;
    this.group.add(this.cars);
    this._m4 = m4; this._q = q; this._p = p; this._s = s; this._up = up; this._r = r; this._qp = new THREE.Quaternion(); this._ax = new THREE.Vector3(1, 0, 0);
    this.update(0);
  }

  _lanePos(ch, s, dir, lane) { // world position on a lane
    const q = ch.pl.at(s), t = ch.pl.tangent(s), nr = G2.inward(t), u = dir * (lane + 0.5) * ch.laneW;
    return { p: [q[0] + nr[0] * u, q[1] + nr[1] * u], t: dir > 0 ? t : G2.mul(t, -1) };
  }

  _startTurn(c) {
    const node = c.dir > 0 ? c.ch.b : c.ch.a, refs = this.layout.nodeChains.get(node) || [];
    if (c.ch.dead && c.ch.dead[c.dir > 0 ? "b" : "a"]) { c.dir = -c.dir; return; } // dead end in front of a ramp: U-turn
    const usable = (ref) => !ref.ch.removed && !(ref.ch.dead && ref.ch.dead[ref.end]) && ref.ch.s1 - ref.ch.s0 > 8;
    let opts = refs.filter((ref) => ref.ch !== c.ch && usable(ref));
    if (!opts.length) opts = refs.filter(usable); // dead end: U-turn
    if (!opts.length) { c.dir = -c.dir; return; }
    const ref = opts[Math.floor(this._r() * opts.length)];
    const nd = ref.end === 'a' ? 1 : -1, ns = nd > 0 ? ref.ch.s0 : ref.ch.s1, lane = Math.min(c.lane, ref.ch.lanes - 1);
    const A = this._lanePos(c.ch, c.s, c.dir, c.lane), B = this._lanePos(ref.ch, ns, nd, lane);
    // control point: intersection of both lane lines, falling back to the midpoint
    const den = G2.cross(A.t, B.t);
    let C = G2.mul(G2.add(A.p, B.p), 0.5);
    if (Math.abs(den) > 0.2) { const k = G2.cross(G2.sub(B.p, A.p), B.t) / den; if (k > 0 && k < 40) C = G2.add(A.p, G2.mul(A.t, k)); }
    const len = G2.dist(A.p, C) + G2.dist(C, B.p);
    c.turn = { A: A.p, B: B.p, C, t: 0, len: Math.max(1, len), next: { ch: ref.ch, dir: nd, s: ns, lane } };
    const rb = this.rbAt && this.rbAt.get(node);
    if (rb) { // circulate counter-clockwise (seen from above) on the ring lane instead of crossing the island
      const r = rb.ri + 3.6, ang = (q) => Math.atan2(q[1] - rb.c[1], q[0] - rb.c[0]), a0 = ang(A.p), a1 = ang(B.p);
      let da = a0 - a1; while (da <= 0.4) da += Math.PI * 2; while (da > Math.PI * 2 + 0.4) da -= Math.PI * 2;
      const pts = [A.p], m = Math.ceil(da / 0.12);
      for (let k = 1; k < m; k++) { const a = a0 - (da * k) / m; pts.push([rb.c[0] + Math.cos(a) * r, rb.c[1] + Math.sin(a) * r]); }
      pts.push(B.p);
      const pl = new G2.Polyline(pts); c.turn.poly = pl; c.turn.len = Math.max(1, pl.length);
    }
  }

  update(dt) {
    const n = this.night.value;
    this.bulbMat.emissiveIntensity = 0.05 + n * 9;
    this.poolMat.opacity = n * 0.55;
    const { _m4: m4, _q: q, _p: p, _s: s, _up: up } = this;
    this.moving.forEach((c, i) => {
      if (c.path) {
        const P = c.path; c.s += c.v * dt; if (c.s >= P.len) c.s = P.loop ? c.s - P.len : 0;
        const k = Math.min(P.P.length - 2, Math.floor(c.s / 2)), f = (c.s - k * 2) / 2, a = P.P[k], b = P.P[k + 1];
        const tx = b.x - a.x, tz = b.z - a.z, tl = Math.hypot(tx, tz) || 1;
        q.setFromAxisAngle(up, Math.atan2(tx, tz)); this._qp.setFromAxisAngle(this._ax, -Math.atan2(b.y - a.y, tl)); q.multiply(this._qp);
        p.set(a.x + tx * f, a.y + (b.y - a.y) * f, a.z + tz * f); this.cars.setMatrixAt(this.movingOffset + i, m4.compose(p, q, s));
        return;
      }
      if (c.hw) {
        const S = c.hw.S;
        c.s += c.v * dt * c.dir; if (c.s < 0) c.s += c.hw.len; if (c.s > c.hw.len) c.s -= c.hw.len;
        const k = Math.min(S.length - 2, Math.max(0, Math.floor(c.s / 14))), a = S[k], b = S[k + 1], f = Math.min(1, Math.max(0, (c.s - a.s) / ((b.s - a.s) || 1)));
        const laneW = (c.hw.w / 2 - 2.5) / 3, u = c.dir * (c.lane + 0.5) * laneW, tx = b.x - a.x, tz = b.z - a.z, tl = Math.hypot(tx, tz) || 1;
        const x = a.x + tx * f + a.nx * u, z = a.z + tz * f + a.nz * u, y = a.y + (b.y - a.y) * f, hd = c.dir > 0 ? 1 : -1;
        q.setFromAxisAngle(up, Math.atan2(tx * hd, tz * hd)); this._qp.setFromAxisAngle(this._ax, -Math.atan2((b.y - a.y) * hd, tl)); q.multiply(this._qp);
        p.set(x, y, z); this.cars.setMatrixAt(this.movingOffset + i, m4.compose(p, q, s));
        return;
      }
      let pos, dir;
      if (c.turn) {
        const T = c.turn; T.t += (c.v * 0.7 * dt) / T.len;
        if (T.t >= 1) { Object.assign(c, T.next); c.turn = null; }
        else if (T.poly) { pos = T.poly.at(T.t * T.poly.length); dir = T.poly.tangent(T.t * T.poly.length); }
        else {
          const t = T.t, u = 1 - t;
          pos = [u * u * T.A[0] + 2 * u * t * T.C[0] + t * t * T.B[0], u * u * T.A[1] + 2 * u * t * T.C[1] + t * t * T.B[1]];
          dir = G2.norm([2 * u * (T.C[0] - T.A[0]) + 2 * t * (T.B[0] - T.C[0]), 2 * u * (T.C[1] - T.A[1]) + 2 * t * (T.B[1] - T.C[1])]);
        }
      }
      if (!c.turn) {
        c.s += c.v * dt * c.dir;
        if ((c.dir > 0 && c.s >= c.ch.s1) || (c.dir < 0 && c.s <= c.ch.s0)) { c.s = Math.max(c.ch.s0, Math.min(c.ch.s1, c.s)); this._startTurn(c); }
        const lp = this._lanePos(c.ch, c.s, c.dir, c.lane); pos = lp.p; dir = lp.t;
      }
      const ty = terrain.base(pos[0], pos[1]);
      q.setFromAxisAngle(up, Math.atan2(dir[0], dir[1]));
      if (terrain.on) { this._qp.setFromAxisAngle(this._ax, -Math.atan2(terrain.base(pos[0] + dir[0] * 2, pos[1] + dir[1] * 2) - terrain.base(pos[0] - dir[0] * 2, pos[1] - dir[1] * 2), 4)); q.multiply(this._qp); }
      p.set(pos[0], ty, pos[1]);
      this.cars.setMatrixAt(this.movingOffset + i, m4.compose(p, q, s));
    });
    this.cars.instanceMatrix.needsUpdate = true;
  }
}
