// Highway interchanges: a roundabout on a city intersection directly under the elevated highway, with four
// one-lane ramps (on + off, both carriageways) climbing alongside the deck and merging into its outer edge.
//
// Ramp in highway-relative coordinates (u = |s - sC| along the deck, lateral offset from the centre line):
//   inner edge  hw + gap(u),  outer edge  hw + gap(u) + width(u)
//   climb  u in [U0, U0+LC]        : y = lerp(H(x,z), deckY(s), g(v/LC)),  g(t) = t + t^2 - t^3
//          (g(0)=0, g'(0)=1, g(1)=1, g'(1)=0: leaves the ring at road level with grade dh/LC and
//           arrives tangent to the deck; v is measured from each lateral column's own start on the ring)
//   join   u in [U0+LC, +LJ]       : gap 1.2 -> 0 (deck height)
//   taper  u in [.., +LT]          : width RW -> 0.4, highway barrier opened on that side
import * as G2 from '../core/geom2d.js';
import { terrain, sstep } from './Terrain.js';
import { highwayNearest, hwAt } from './Deck.js';

export const RB_OUT = 24, RB_IN = 11, RAMP_W = 7.5;
const GAP = 1.2, U0 = 20, LC = 145, LJ = 30, LT = 60, STEP = 3;
const g3 = (t) => (t <= 0 ? 0 : t >= 1 ? 1 : t + t * t - t * t * t);

/** ramp profile at u (see header) */
function prof(u) {
  const gap = u < U0 + LC ? GAP : GAP * (1 - sstep(U0 + LC, U0 + LC + LJ, u));
  const width = RAMP_W - (RAMP_W - 0.4) * sstep(U0 + LC + LJ, U0 + LC + LJ + LT, u);
  return { gap, width };
}
const U_END = U0 + LC + LJ + LT;

/**
 * Ramp surface as a grid: rows along u, NC+1 columns across (inner -> outer). Points inside the roundabout disk are
 * clamped onto its outer circle so the ramp mouth follows the ring edge exactly.
 */
function buildRamp(H, C, sC, side, dirS, dC = 0) {
  const hw = H.w / 2, NC = 3, rows = [];
  const startU = (lat) => { const l = lat - side * dC; return Math.sqrt(Math.max(0, RB_OUT * RB_OUT - l * l)) - 0.4; }; // dC: ring centre lateral offset
  const first = startU(hw + GAP + RAMP_W);
  for (let u = first; u <= U_END + 1e-6; u += STEP) {
    const { gap, width } = prof(u), row = [];
    for (let j = 0; j <= NC; j++) {
      const lat = hw + gap + (width * j) / NC, uj = startU(hw + GAP + (RAMP_W * j) / NC), uu = Math.max(u, uj);
      const c = hwAt(H, sC + dirS * uu), x = c.x + c.nx * lat * side, z = c.z + c.nz * lat * side;
      const v = uu - uj, f = g3(v / LC), y = terrain.base(x, z) * (1 - f) + c.y * f;
      row.push({ x, z, y });
    }
    rows.push({ u, gap, width, pts: row, s: sC + dirS * u });
  }
  // deck samples along the centre (for fascia, barriers, piers, walking and cars)
  let acc = 0;
  const S = rows.map((r, i) => {
    const a = r.pts[0], b = r.pts[NC], x = (a.x + b.x) / 2, z = (a.z + b.z) / 2;
    const p = rows[Math.max(0, i - 1)].pts, n = rows[Math.min(rows.length - 1, i + 1)].pts;
    let tx = (n[0].x + n[NC].x - p[0].x - p[NC].x) / 2, tz = (n[0].z + n[NC].z - p[0].z - p[NC].z) / 2; const tl = Math.hypot(tx, tz) || 1; tx /= tl; tz /= tl;
    const nx = -tz, nz = tx, outerRight = (b.x - x) * nx + (b.z - z) * nz > 0;
    const er = outerRight ? b : a, el = outerRight ? a : b;
    if (i) acc += Math.hypot(x - S0(i - 1).x, z - S0(i - 1).z);
    return { x, z, y: (a.y + b.y) / 2, nx, nz, gnd: terrain.ground(x, z), s: acc, er: [er.x, er.z], el: [el.x, el.z], yr: er.y, yl: el.y, w: r.width, gap: r.gap, outerSg: outerRight ? 1 : -1 };
  });
  function S0(i) { const r = rows[i], a = r.pts[0], b = r.pts[NC]; return { x: (a.x + b.x) / 2, z: (a.z + b.z) / 2 }; }
  // traffic: on-ramps leave the ring (outbound), off-ramps arrive; right-hand traffic: +n side drives +s
  const outbound = side * dirS > 0;
  return { rows, S, side, dirS, sC, C, outbound, len: acc, w: RAMP_W, NC };
}

/**
 * Picks up to two intersections under the fully elevated highway and turns them into interchanges.
 * Mutates the layout pieces (chain trims, intersections, blocks, buildings, trees, lamps, parked cars, highway gaps).
 */
export function planInterchanges(L, dry = false) {
  const H = L.highway, out = { roundabouts: [], ramps: [], cuts: [] };
  if (!H) return out;
  const hw = H.w / 2, cands = [];
  for (const [n, refs] of L.nodeChains) {
    if (refs.length < 3) continue;
    const N = L.nodes[n], hn = highwayNearest(H, N[0], N[1]);
    if (hn.d > 8 || hn.s < 240 + U_END || hn.s > H.len - 240 - U_END) continue;
    if (terrain.river && terrain.riverDist(N[0], N[1]) < terrain.river.W + terrain.river.bank + 40) continue;
    cands.push({ n, N, s: hn.s, d: hn.d });
  }
  cands.sort((a, b) => a.d - b.d);
  for (const cd of cands) {
    if (out.roundabouts.length >= 2) break;
    if (out.roundabouts.some((r) => Math.abs(r.s - cd.s) < 2 * U_END + 120)) continue;
    const { n, N } = cd, refs = L.nodeChains.get(n);
    if (refs.some((ref) => ref.ch.pl.length < RB_OUT * 2 + 12)) continue;
    // deck must be fully elevated over the whole interchange
    let ok = true;
    for (let u = -U_END - 10; u <= U_END + 10 && ok; u += 10) { const c = hwAt(H, cd.s + u); if (c.y - terrain.base(c.x, c.z) < 8) ok = false; }
    if (!ok) continue;
    const ramps = [];
    const c0 = hwAt(H, cd.s), dC = (N[0] - c0.x) * c0.nx + (N[1] - c0.z) * c0.nz;
    for (const side of [1, -1]) for (const dirS of [1, -1]) ramps.push(buildRamp(H, N, cd.s, side, dirS, dC));
    // Streets under a ramp need 4.6 m to the deck surface (3.6 m headroom). An arm of this intersection that runs
    // under a ramp too low is cut back to a dead end in front of the ramp wall; any other street rejects the site.
    // ramp grade (deck climb + terrain) must stay drivable
    if (ramps.some((R) => R.S.some((q, i) => i && Math.abs(q.y - R.S[i - 1].y) > 0.11 * Math.max(0.5, Math.hypot(q.x - R.S[i - 1].x, q.z - R.S[i - 1].z))))) continue;
    const cut = new Map(), mine = new Set(refs.map((r) => r.ch));
    const nearChain = (ch, x, z) => { const P = ch.pl.pts; for (let j = 0; j < P.length - 1; j++) if (segDist([x, z], P[j], P[j + 1]) < ch.w / 2 + 0.5) return true; return false; };
    for (const R of ramps) for (const r of R.rows) {
      if (!ok) break;
      for (const q of [r.pts[0], r.pts[R.NC >> 1], r.pts[R.NC]]) {
        const dN = Math.hypot(q.x - N[0], q.z - N[1]); if (dN < RB_OUT + 1) continue;
        const low = q.y - terrain.base(q.x, q.z) < 4.6;
        if (!low) continue;
        for (const ch of mine) if (nearChain(ch, q.x, q.z)) cut.set(ch, Math.max(cut.get(ch) || 0, dN));
        const ch = L.roadAt(q.x, q.z);
        if (ch && !mine.has(ch)) { ok = false; break; }
      }
    }
    if (!ok) continue;
    const kept = refs.filter((r) => !cut.has(r.ch));
    if (kept.length < 2) continue;
    cd.cut = cut;
    if (dry) { out.roundabouts.push({ s: cd.s }); continue; }
    commit(L, out, cd, ramps, refs);
  }
  return out;
}

function commit(L, out, cd, ramps, refs) {
  const { n, N } = cd, H = L.highway, rb = { node: n, c: N, s: cd.s, ro: RB_OUT, ri: RB_IN };
  out.roundabouts.push(rb); out.ramps.push(...ramps);
  // streets stop at the ring; arms under a ramp stop in front of it (dead end) and the stub becomes a paved plaza
  for (const ref of refs) {
    const ch = ref.ch, Lp = ch.pl.length, d = cd.cut.get(ch);
    if (d && d + 18 > Lp - (ref.end === 'a' ? ch.trimB : ch.trimA)) { // nothing useful left: the whole street becomes a plaza
      ch.removed = true; ch.stub = ref.end === 'a' ? [RB_OUT - 0.6, Lp - ch.trimB] : [ch.trimA, Lp - RB_OUT + 0.6];
      for (let i = L.parked.length - 1; i >= 0; i--) { const c = L.parked[i]; if (nearPl(ch, c.x, c.z)) L.parked.splice(i, 1); }
      continue;
    }
    const trim = d ? d + 4 : RB_OUT - 0.6;
    if (ref.end === 'a') { ch.trimA = trim; ch.s0 = trim; } else { ch.trimB = trim; ch.s1 = Lp - trim; }
    if (d) {
      ch.dead = ch.dead || {}; ch.dead[ref.end] = true; ch.cross[ref.end] = false;
      ch.stub = ref.end === 'a' ? [RB_OUT - 0.6, trim] : [Lp - trim, Lp - RB_OUT + 0.6];
      for (let i = L.parked.length - 1; i >= 0; i--) { const c = L.parked[i]; if (G2.dist([c.x, c.z], N) < trim + 3 && G2.dist([c.x, c.z], N) > 1 && nearPl(ch, c.x, c.z)) L.parked.splice(i, 1); }
    }
  }
  const k = L.intersections.findIndex((it) => it.node === n); if (k >= 0) L.intersections.splice(k, 1);
  // block corners are cut back to the ring's outer circle; park paths crossing it are dropped
  for (const b of L.blocks) {
    if (!b.curb.some((q) => G2.dist(q, N) < RB_OUT + 0.01)) continue;
    b.curb = cutCircle(b.curb, N, RB_OUT);
    b.inner = G2.inset(b.curb, 0.3); b.lot = G2.insetClean(b.curb, L.p.sidewalk);
    b.paths = b.paths.filter((pa) => (pa.ring ? G2.dist(pa.c, N) > RB_OUT + pa.r + 4 : G2.dist(pa.a, N) > RB_OUT + 4 && G2.dist(pa.b, N) > RB_OUT + 4));
  }
  // clear the interchange footprint
  const rampPolys = ramps.map((R) => R.S.map((q) => [q.x, q.z]));
  const nearRamp = (x, z) => { let d = Infinity; for (const P of rampPolys) for (let i = 0; i < P.length - 1; i++) d = Math.min(d, segDist([x, z], P[i], P[i + 1])); return d; };
  const blocked = (x, z, r) => G2.dist([x, z], N) < RB_OUT + r || nearRamp(x, z) < RAMP_W / 2 + GAP + r;
  for (let i = L.buildings.length - 1; i >= 0; i--) {
    const b = L.buildings[i];
    if (!blocked(b.cx, b.cz, Math.hypot(b.w, b.d) / 2 + 2)) continue;
    L.buildings.splice(i, 1); const j = b.block.buildings.indexOf(b); if (j >= 0) b.block.buildings.splice(j, 1);
  }
  for (const arr of [L.trees, L.lamps, L.parked]) for (let i = arr.length - 1; i >= 0; i--) if (blocked(arr[i].x, arr[i].z, 2.5)) arr.splice(i, 1);
  // highway: no barrier where a ramp merges, no piers in the ring carriageway
  H.gaps = H.gaps || []; H.noPier = H.noPier || [];
  for (const R of ramps) {
    const us = R.rows.filter((r) => r.gap < 0.3 && r.width > 0.45).map((r) => r.s);
    if (us.length) H.gaps.push({ side: R.side, s0: Math.min(...us) - 1, s1: Math.max(...us) + 1 });
    // lowered curb where the ramp mouth crosses the sidewalk
    const a = R.S[0], b = R.S[Math.min(R.S.length - 1, 4)];
    out.cuts.push({ a: [a.x, a.z], b: [b.x, b.z], r: RAMP_W / 2 + 1.5 });
  }
  H.noPier.push({ x: N[0], z: N[1], r0: RB_IN - 1.6, r1: RB_OUT + 1.5 });
}

function nearPl(ch, x, z) { const P = ch.pl.pts; for (let j = 0; j < P.length - 1; j++) if (segDist([x, z], P[j], P[j + 1]) < ch.w / 2 + 1) return true; return false; }
function segDist(p, a, b) {
  const ab = G2.sub(b, a), t = Math.max(0, Math.min(1, G2.dot(G2.sub(p, a), ab) / (G2.dot(ab, ab) || 1)));
  return G2.dist(p, G2.add(a, G2.mul(ab, t)));
}

/** polygon minus a disk, for the case where the polygon meets the disk in one contiguous run (a block corner) */
export function cutCircle(P, c, R) {
  const n = P.length, inside = P.map((q) => G2.dist(q, c) < R);
  const s0 = inside.findIndex((v) => !v); if (s0 < 0) return P;
  const Q = P.slice(s0).concat(P.slice(0, s0)), In = inside.slice(s0).concat(inside.slice(0, s0));
  const i0 = In.indexOf(true); if (i0 < 0) return P;
  let i1 = i0; while (i1 + 1 < n && In[i1 + 1]) i1++;
  const hit = (a, b) => { // segment a(out) -> b(in) or reverse: point on the circle
    const d = G2.sub(b, a), f = G2.sub(a, c), A = G2.dot(d, d), B = 2 * G2.dot(f, d), Cc = G2.dot(f, f) - R * R;
    const disc = Math.sqrt(Math.max(0, B * B - 4 * A * Cc)), t1 = (-B - disc) / (2 * A), t2 = (-B + disc) / (2 * A);
    const t = t1 >= 0 && t1 <= 1 ? t1 : t2; return G2.add(a, G2.mul(d, Math.max(0, Math.min(1, t))));
  };
  const e = hit(Q[i0 - 1], Q[i0]), x = hit(Q[(i1 + 1) % n], Q[i1]);
  const ae = Math.atan2(e[1] - c[1], e[0] - c[0]);
  let ax = Math.atan2(x[1] - c[1], x[0] - c[0]), da = ax - ae;
  while (da > Math.PI) da -= 2 * Math.PI; while (da < -Math.PI) da += 2 * Math.PI; // block corners subtend < 180 deg
  const m = Math.max(2, Math.ceil(Math.abs(da) * R / 1.5)), arc = [];
  for (let k = 0; k <= m; k++) { const a = ae + (da * k) / m; arc.push([c[0] + Math.cos(a) * R, c[1] + Math.sin(a) * R]); }
  void ax;
  return Q.slice(0, i0).concat(arc, Q.slice(i1 + 1));
}

/** 0 = normal curb height, 1 = fully lowered (ramp mouths) */
export function curbCut(cuts, x, z) {
  let k = 0;
  for (const c of cuts) k = Math.max(k, 1 - sstep(c.r, c.r + 3, segDist([x, z], c.a, c.b)));
  return k;
}

/* ---------- geometry ---------- */
export function addInterchanges(G, L, layout, cap, walls, addDeckStructure) {
  const IX = layout.interchanges; if (!IX) return;
  const by = (x, z) => terrain.base(x, z), NOFAC = [0, 0, 0, 0], world = (x, z) => [x, -z];
  for (const rb of IX.roundabouts) {
    const [cx, cz] = rb.c, segs = 96, RAD = 4, w = rb.ro - rb.ri, rm = (rb.ro + rb.ri) / 2, len = 2 * Math.PI * rm;
    G.set(L.ASPHALT, [0.92, 0.92, 0.94], [len, w, 2, -1 - 16], 0.21); // flag 16: one-way markings
    for (let i = 0; i < segs; i++) {
      const a0 = (i / segs) * Math.PI * 2, a1 = ((i + 1) / segs) * Math.PI * 2;
      for (let j = 0; j < RAD; j++) {
        const r0 = rb.ri + (w * j) / RAD, r1 = rb.ri + (w * (j + 1)) / RAD, P = (r, a) => { const x = cx + Math.cos(a) * r, z = cz + Math.sin(a) * r; return [x, by(x, z), z]; };
        const u0 = r0 - rm, u1 = r1 - rm, v0 = a0 * rm, v1 = a1 * rm;
        G.quad(P(r0, a0), P(r0, a1), P(r1, a1), P(r1, a0), [u0, v0, u0, v1, u1, v1, u1, v0]);
      }
    }
    const circ = (r) => { const o = []; for (let i = 0; i < 64; i++) { const a = (i / 64) * Math.PI * 2; o.push([cx + Math.cos(a) * r, cz + Math.sin(a) * r]); } return o; };
    G.set(L.CURB, [1, 1, 1], NOFAC); walls(circ(rb.ri), (x, z) => by(x, z) - 0.08, (x, z) => by(x, z) + 0.18);
    G.set(L.PAVERS, [1, 1, 1], NOFAC); cap(circ(rb.ri), (x, z) => by(x, z) + 0.18);
    G.set(L.CURB, [0.9, 0.9, 0.9], NOFAC); walls(circ(rb.ri - 1.6), (x, z) => by(x, z) + 0.18, (x, z) => by(x, z) + 0.3);
    G.set(L.GRASS, [1, 1, 1], NOFAC); cap(circ(rb.ri - 1.6), (x, z) => by(x, z) + 0.3);
    void world;
  }
  for (const R of IX.ramps) {
    const NC = R.NC;
    G.set(L.ASPHALT, [0.9, 0.9, 0.92], [R.len, RAMP_W, 1, -1 - 16], 0.53);
    let v = 0;
    for (let i = 0; i < R.rows.length - 1; i++) {
      const A = R.rows[i].pts, B = R.rows[i + 1].pts, dv = Math.hypot(R.S[i + 1].x - R.S[i].x, R.S[i + 1].z - R.S[i].z);
      for (let j = 0; j < NC; j++) {
        const u0 = RAMP_W / 2 - (RAMP_W * j) / NC, u1 = RAMP_W / 2 - (RAMP_W * (j + 1)) / NC;
        const p = (q) => [q.x, q.y, q.z];
        // orientation: rows advance along +u; flip winding so the face points up
        const a = A[j], b = B[j], c = B[j + 1], d = A[j + 1];
        const up = (b.x - a.x) * (d.z - a.z) - (b.z - a.z) * (d.x - a.x) < 0;
        if (up) G.quad(p(a), p(b), p(c), p(d), [u0, v, u0, v + dv, u1, v + dv, u1, v]);
        else G.quad(p(d), p(c), p(b), p(a), [u1, v, u1, v + dv, u0, v + dv, u0, v]);
      }
      v += dv;
    }
    const S = R.S;
    addDeckStructure(G, L, S, RAMP_W / 2, {
      thick: 1.0, barrier: 0.9, barrierAlways: true, pierEvery: 4, pierCols: [0], pierW: 2.6, pierDepth: 1.6, minClear: 2.6, skipLow: 0.12,
      barrierOn: (i, sg) => (sg === S[i].outerSg ? S[i].w > 0.6 : S[i].gap > 0.3),
      halfW: (i) => S[i].w / 2,
      blocked: layout.pierBlocked && ((x, z, r) => layout.pierBlocked(x, z, r, R)),
    });
  }
}

/** world paths (uniform 2 m samples) for interchange traffic */
export function interchangePaths(layout) {
  const IX = layout.interchanges, paths = []; if (!IX) return paths;
  const resample = (P, loop) => {
    const cum = [0]; for (let i = 1; i < P.length; i++) cum.push(cum[i - 1] + Math.hypot(P[i].x - P[i - 1].x, P[i].z - P[i - 1].z));
    const len = cum[cum.length - 1], out = []; let k = 0;
    for (let s = 0; s <= len; s += 2) { while (k < P.length - 2 && cum[k + 1] < s) k++; const t = (s - cum[k]) / ((cum[k + 1] - cum[k]) || 1), a = P[k], b = P[k + 1]; out.push({ x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t, z: a.z + (b.z - a.z) * t }); }
    return { P: out, len: (out.length - 1) * 2, loop };
  };
  for (const R of IX.ramps) {
    const P = R.S.filter((q) => q.w > 2.5).map((q) => ({ x: q.x, y: q.y + 0.02, z: q.z }));
    if (P.length > 2) paths.push(resample(R.outbound ? P : P.reverse(), false));
  }
  for (const rb of IX.roundabouts) {
    const r = rb.ri + 3.6, P = [];
    for (let i = 0; i <= 96; i++) { const a = -(i / 96) * Math.PI * 2, x = rb.c[0] + Math.cos(a) * r, z = rb.c[1] + Math.sin(a) * r; P.push({ x, y: terrain.base(x, z), z }); }
    paths.push(resample(P, true));
  }
  return paths;
}
