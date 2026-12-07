// City invariants: one place that states what a correct layout is, checks any generated layout against it,
// and repairs what can be repaired by removal. Pure geometry (no rendering), so it runs in the browser and in node.
import { terrain } from './Terrain.js';

export const RULES = {
  'crash': 'E', 'nan': 'E', 'empty': 'E',
  'road-degenerate': 'E', 'road-cross': 'E', 'road-disconnected': 'E', 'road-merged': 'E', 'road-kink': 'W', 'road-steep': 'W',
  'road-into-block': 'E', 'junction-bad': 'E', 'block-bad': 'E', 'block-over-valley': 'E',
  'bld-overlap': 'E', 'bld-on-road': 'E', 'bld-in-junction': 'E', 'bld-in-river': 'E', 'bld-under-deck': 'E', 'bld-off-block': 'E', 'bld-floating': 'E', 'bld-buried': 'W',
  'deck-low-over-road': 'E', 'ramp-steep': 'E', 'ramp-hits-ramp': 'E', 'pier-on-road': 'E', 'pier-in-building': 'E',
  'tree-on-road': 'E', 'tree-in-building': 'E', 'tree-in-water': 'E', 'tree-under-deck': 'E',
  'lamp-on-road': 'E', 'lamp-in-building': 'E', 'car-off-road': 'E', 'car-in-junction': 'E', 'car-overlap': 'E', 'car-under-ramp': 'E',
  'prop-on-road': 'E', 'prop-in-building': 'E', 'prop-height': 'E',
};

const fin = Number.isFinite;
const segDist = (px, pz, a, b) => {
  const dx = b[0] - a[0], dz = b[1] - a[1], l = dx * dx + dz * dz;
  let t = l ? ((px - a[0]) * dx + (pz - a[1]) * dz) / l : 0; t = t < 0 ? 0 : t > 1 ? 1 : t;
  return Math.hypot(px - a[0] - t * dx, pz - a[1] - t * dz);
};
const cross = (a, b, c) => (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
const segHit = (a, b, c, d) => { // proper crossing, returns the point or null
  const d1 = cross(c, d, a), d2 = cross(c, d, b), d3 = cross(a, b, c), d4 = cross(a, b, d);
  if (d1 * d2 >= 0 || d3 * d4 >= 0) return null;
  const t = d1 / (d1 - d2); return [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t];
};
const inPoly = (x, z, P) => {
  let c = false;
  for (let i = 0, j = P.length - 1; i < P.length; j = i++) if ((P[i][1] > z) !== (P[j][1] > z) && x < ((P[j][0] - P[i][0]) * (z - P[i][1])) / (P[j][1] - P[i][1]) + P[i][0]) c = !c;
  return c;
};
const polyArea = (P) => { let a = 0; for (let i = 0, j = P.length - 1; i < P.length; j = i++) a += P[j][0] * P[i][1] - P[i][0] * P[j][1]; return a / 2; };
const polyEdgeDist = (x, z, P) => { let d = Infinity; for (let i = 0, j = P.length - 1; i < P.length; j = i++) d = Math.min(d, segDist(x, z, P[j], P[i])); return d; };

// building footprint helpers (same convention as CityLayout.footing: local +z is the street front)
const toLocal = (b, x, z) => { const dx = x - b.cx, dz = z - b.cz, c = Math.cos(b.angle || 0), s = Math.sin(b.angle || 0); return [dx * c - dz * s, dx * s + dz * c]; };
const toWorld = (b, lx, lz) => { const c = Math.cos(b.angle || 0), s = Math.sin(b.angle || 0); return [b.cx + lx * c + lz * s, b.cz - lx * s + lz * c]; };
export const inBuilding = (b, x, z, m = 0) => { const q = toLocal(b, x, z); return Math.abs(q[0]) < b.w / 2 + m && Math.abs(q[1]) < b.d / 2 + m; };
const corners = (b, m = 0) => [[-1, -1], [1, -1], [1, 1], [-1, 1]].map(([sx, sz]) => toWorld(b, sx * (b.w / 2 + m), sz * (b.d / 2 + m)));
const outline = (b, step = 2) => {
  const o = [], nw = Math.max(1, Math.ceil(b.w / step)), nd = Math.max(1, Math.ceil(b.d / step));
  for (let i = 0; i <= nw; i++) for (const sz of [-1, 1]) o.push(toWorld(b, -b.w / 2 + (b.w * i) / nw, (sz * b.d) / 2));
  for (let i = 1; i < nd; i++) for (const sx of [-1, 1]) o.push(toWorld(b, (sx * b.w) / 2, -b.d / 2 + (b.d * i) / nd));
  return o;
};
const obbOverlap = (a, b, shrink) => { // SAT, both shrunk so shared party walls do not count
  const A = corners(a, -shrink), B = corners(b, -shrink);
  for (const P of [A, B]) for (let i = 0; i < 2; i++) {
    const ax = P[i + 1][0] - P[i][0], az = P[i + 1][1] - P[i][1];
    let a0 = Infinity, a1 = -Infinity, b0 = Infinity, b1 = -Infinity;
    for (const q of A) { const v = q[0] * ax + q[1] * az; a0 = Math.min(a0, v); a1 = Math.max(a1, v); }
    for (const q of B) { const v = q[0] * ax + q[1] * az; b0 = Math.min(b0, v); b1 = Math.max(b1, v); }
    if (a1 <= b0 || b1 <= a0) return false;
  }
  return true;
};
// distance from a segment to a building footprint (0 when they touch)
const segToBuilding = (b, p, q) => {
  const a = toLocal(b, p[0], p[1]), c = toLocal(b, q[0], q[1]), hw = b.w / 2, hd = b.d / 2;
  const R = [[-hw, -hd], [hw, -hd], [hw, hd], [-hw, hd]];
  if ((Math.abs(a[0]) <= hw && Math.abs(a[1]) <= hd) || (Math.abs(c[0]) <= hw && Math.abs(c[1]) <= hd)) return 0;
  let d = Infinity;
  for (let i = 0; i < 4; i++) {
    const e0 = R[i], e1 = R[(i + 1) % 4];
    if (segHit(a, c, e0, e1)) return 0;
    d = Math.min(d, segDist(e0[0], e0[1], a, c), segDist(a[0], a[1], e0, e1), segDist(c[0], c[1], e0, e1));
  }
  return d;
};

// uniform grid over items with a bounding radius, for neighbourhood queries
class Grid {
  constructor(cell = 40) { this.c = cell; this.m = new Map(); }
  key(i, j) { return i * 73856093 ^ j * 19349663; }
  add(x, z, r, v) { const c = this.c; for (let i = Math.floor((x - r) / c); i <= Math.floor((x + r) / c); i++) for (let j = Math.floor((z - r) / c); j <= Math.floor((z + r) / c); j++) { const k = this.key(i, j); let a = this.m.get(k); if (!a) this.m.set(k, (a = [])); a.push(v); } }
  near(x, z) { return this.m.get(this.key(Math.floor(x / this.c), Math.floor(z / this.c))) || []; }
}

// densify a sampled centreline (highway / ramp) to <= step metres
const densify = (S, step = 3) => {
  const o = [];
  for (let i = 0; i < S.length - 1; i++) {
    const a = S[i], b = S[i + 1], n = Math.max(1, Math.ceil(Math.hypot(b.x - a.x, b.z - a.z) / step));
    for (let k = 0; k < n; k++) { const t = k / n, w = (a.w ?? 0) + ((b.w ?? 0) - (a.w ?? 0)) * t; o.push({ x: a.x + (b.x - a.x) * t, z: a.z + (b.z - a.z) * t, y: a.y + (b.y - a.y) * t, w, i }); }
  }
  if (S.length) { const l = S[S.length - 1]; o.push({ x: l.x, z: l.z, y: l.y, w: l.w ?? 0, i: S.length - 1 }); }
  return o;
};

// structural depth of the decks and the headroom a street keeps under them (the interchange planner's own standard)
export const DECK_T = { highway: 1.4, ramp: 1.0 }, ROAD_CLEAR = 3.5;

/**
 * Check a layout against every rule. `piers` (optional) is a list of {x,z,r} column footprints.
 * Returns { ok, errors, warnings, counts, issues, stats }.
 */
export function validateLayout(L, { piers = null, maxPerRule = 40 } = {}) {
  const issues = [], counts = {};
  const add = (rule, x, z, msg, ref) => { counts[rule] = (counts[rule] || 0) + 1; if (counts[rule] <= maxPerRule) issues.push({ rule, sev: RULES[rule] || 'E', x, z, msg, ref }); };
  const { buildings, chains, blocks, intersections, trees, lamps, parked, highway, interchanges: IX } = L;
  const RB = IX ? IX.roundabouts : [], RAMPS = IX ? IX.ramps : [];
  const stats = { buildings: buildings.length, chains: chains.length, blocks: blocks.length, roundabouts: RB.length, ramps: RAMPS.length, maxRoadGrade: 0, maxRampGrade: 0 };
  if (!chains.length || !blocks.length) add('empty', 0, 0, 'no roads or blocks');

  /* ---- numbers ---- */
  for (const b of buildings) if (![b.cx, b.cz, b.w, b.d, b.H, b.opts?.y ?? 0, b.opts?.skirt ?? 0, b.angle || 0].every(fin) || b.w <= 0 || b.d <= 0 || b.H <= 0) add('nan', b.cx, b.cz, 'building numbers', b);
  for (const [n, A] of [['tree', trees], ['lamp', lamps], ['car', parked]]) for (const t of A) if (![t.x, t.z, t.y ?? 0].every(fin)) add('nan', 0, 0, n, t);
  for (const k in L.furniture || {}) for (const t of L.furniture[k]) if (![t.x, t.z, t.y ?? 0].every(fin)) add('nan', 0, 0, k, t);

  /* ---- roads ---- */
  const live = (ch) => !ch.removed && ch.s1 - ch.s0 > 0.5; // removed chains are paved plazas under an interchange, not streets
  for (const ch of chains) {
    const P = ch.pl.pts;
    if (P.length < 2 || !P.every((q) => fin(q[0]) && fin(q[1])) || !fin(ch.w) || ch.w <= 0 || !(ch.pl.length > 0.5) || !fin(ch.s0) || !fin(ch.s1) || ch.s1 < ch.s0 - 1e-6) { add('road-degenerate', P[0]?.[0], P[0]?.[1], 'chain ' + ch.id, ch); continue; }
    for (let j = 0; j < P.length - 1; j++) {
      const a = P[j], b = P[j + 1], d = Math.hypot(b[0] - a[0], b[1] - a[1]);
      if (d < 1e-3) { add('road-degenerate', a[0], a[1], 'zero-length segment in chain ' + ch.id, ch); continue; }
      if (terrain.on && d > 2) { const g = Math.abs(terrain.base(b[0], b[1]) - terrain.base(a[0], a[1])) / d; stats.maxRoadGrade = Math.max(stats.maxRoadGrade, g); if (g > 0.2) add('road-steep', a[0], a[1], 'grade ' + (g * 100).toFixed(0) + '%', ch); }
      if (j > 0) {
        const p = P[j - 1], t0 = [a[0] - p[0], a[1] - p[1]], t1 = [b[0] - a[0], b[1] - a[1]], l0 = Math.hypot(t0[0], t0[1]), l1 = Math.hypot(t1[0], t1[1]);
        const cs = (t0[0] * t1[0] + t0[1] * t1[1]) / (l0 * l1 || 1);
        if (cs < -0.09) add('road-kink', a[0], a[1], 'turn ' + (Math.acos(Math.max(-1, cs)) * 57.3).toFixed(0) + ' deg inside chain ' + ch.id, ch);
      }
    }
  }
  // crossings without a junction, and carriageways that run into each other away from their shared node
  const cb = chains.map((c) => { let a = Infinity, b = Infinity, cc = -Infinity, d = -Infinity; for (const q of c.pl.pts) { a = Math.min(a, q[0]); b = Math.min(b, q[1]); cc = Math.max(cc, q[0]); d = Math.max(d, q[1]); } return [a, b, cc, d]; });
  for (let i = 0; i < chains.length; i++) for (let k = i + 1; k < chains.length; k++) {
    const A = chains[i], B = chains[k], m = (A.w + B.w) / 2;
    if (cb[i][0] > cb[k][2] + m || cb[k][0] > cb[i][2] + m || cb[i][1] > cb[k][3] + m || cb[k][1] > cb[i][3] + m) continue;
    const PA = A.pl.pts, PB = B.pl.pts, shared = [A.a, A.b].filter((n) => n === B.a || n === B.b).map((n) => L.nodes[n]);
    let hit = null;
    for (let a = 0; a < PA.length - 1 && !hit; a++) for (let b = 0; b < PB.length - 1; b++) {
      const h = segHit(PA[a], PA[a + 1], PB[b], PB[b + 1]);
      if (h && !shared.some((n) => Math.hypot(n[0] - h[0], n[1] - h[1]) < 1)) { hit = h; break; }
    }
    if (hit) { add('road-cross', hit[0], hit[1], 'chains ' + A.id + ' and ' + B.id + ' cross with no junction', [A, B]); continue; }
    if (!live(A) || !live(B)) continue;
    // sample A's open carriageway; it must stay clear of B's open carriageway
    let bad = null;
    for (let s = A.s0 + 1; s <= A.s1 - 1 && !bad; s += 4) {
      const q = A.pl.at(s);
      if (shared.some((n) => Math.hypot(n[0] - q[0], n[1] - q[1]) < m + Math.max(A.trimA, A.trimB, B.trimA, B.trimB) + 2)) continue;
      for (let b = 0; b < PB.length - 1; b++) if (segDist(q[0], q[1], PB[b], PB[b + 1]) < m - 0.5) { bad = q; break; }
    }
    if (bad) add('road-merged', bad[0], bad[1], 'chains ' + A.id + ' and ' + B.id + ' overlap', [A, B]);
  }
  // connectivity over nodes
  if (chains.length) {
    const par = new Map(), find = (x) => { while (par.get(x) !== x) { par.set(x, par.get(par.get(x))); x = par.get(x); } return x; };
    const ends = (c) => [c.dead?.a ? 'dead-a-' + c.id : c.a, c.dead?.b ? 'dead-b-' + c.id : c.b]; // a dead end no longer reaches its node
    const open = chains.filter((c) => !c.removed);
    for (const c of open) for (const n of ends(c)) if (!par.has(n)) par.set(n, n);
    for (const c of open) { const [a, b] = ends(c); par.set(find(a), find(b)); }
    const comp = new Map(); for (const c of open) { const r = find(ends(c)[0]); comp.set(r, (comp.get(r) || 0) + c.pl.length); }
    if (comp.size > 1) { const main = Math.max(...comp.values()); for (const c of open) if (comp.get(find(ends(c)[0])) < main) { const q = c.pl.at(c.pl.length / 2); add('road-disconnected', q[0], q[1], 'chain ' + c.id + ' not reachable from the main network', c); } }
    stats.components = comp.size;
  }
  for (const it of intersections) if (it.poly.length < 3 || !it.poly.every((q) => fin(q[0]) && fin(q[1])) || Math.abs(polyArea(it.poly)) < 4) add('junction-bad', it.poly[0]?.[0], it.poly[0]?.[1], 'junction polygon at node ' + it.node, it);
  for (const b of blocks) for (const k of ['curb', 'inner', 'lot']) { const P = b[k]; if (!P || !P.length) continue; if (P.length < 3 || !P.every((q) => fin(q[0]) && fin(q[1])) || Math.abs(polyArea(P)) < 1) { add('block-bad', b.cx, b.cz, 'block ' + b.id + ' ' + k, b); break; } }

  // the open carriageway of every street must be free of block (sidewalk) area: block insets and road widths agree
  for (const ch of chains) {
    if (!live(ch)) continue;
    let bad = null;
    for (let s = ch.s0 + 0.5; s <= ch.s1 - 0.5 && !bad; s += 4) {
      const q = ch.pl.at(s), t = ch.pl.tangent(s);
      for (const o of [0, ch.w / 2 - 0.4, -(ch.w / 2 - 0.4)]) { const x = q[0] - t[1] * o, z = q[1] + t[0] * o, b = L.blockAt(x, z); if (b) { bad = [x, z, b, o]; break; } }
    }
    if (bad) add('road-into-block', bad[0], bad[1], 'chain ' + ch.id + ' (w ' + ch.w.toFixed(1) + ') overlaps block ' + bad[2].id + ' at offset ' + bad[3].toFixed(1), ch);
  }
  if (terrain.river) for (const b of blocks) {
    let worst = 0, at = null; const P = b.curb;
    for (let i = 0, j = P.length - 1; i < P.length; j = i++) {
      const n = Math.max(1, Math.ceil(Math.hypot(P[i][0] - P[j][0], P[i][1] - P[j][1]) / 4));
      for (let k = 0; k < n; k++) { const x = P[j][0] + ((P[i][0] - P[j][0]) * k) / n, z = P[j][1] + ((P[i][1] - P[j][1]) * k) / n, c = terrain.carve(x, z); if (c > worst) { worst = c; at = [x, z]; } }
    }
    if (worst > 0.5) add('block-over-valley', at[0], at[1], 'block ' + b.id + ' hangs ' + worst.toFixed(1) + ' m over the river bank', b);
  }

  /* ---- shared lookups ---- */
  const bg = new Grid(40); for (const b of buildings) bg.add(b.cx, b.cz, Math.hypot(b.w, b.d) / 2 + 1, b);
  const inAnyBuilding = (x, z, m = 0) => { for (const b of bg.near(x, z)) if (inBuilding(b, x, z, m)) return b; return null; };
  const onCarriageway = (x, z, m = 0) => { // inside a road's width and not on any block (sidewalks belong to blocks)
    if (L.blockAt(x, z)) return null;
    for (let i = 0; i < chains.length; i++) { const c = chains[i], k = cb[i], w = c.w / 2 + m; if (x < k[0] - w || x > k[2] + w || z < k[1] - w || z > k[3] + w) continue; const P = c.pl.pts; for (let j = 0; j < P.length - 1; j++) if (segDist(x, z, P[j], P[j + 1]) < w) return c; }
    return null;
  };
  const inJunction = (x, z, m = 0) => {
    for (const rb of RB) if (Math.hypot(x - rb.c[0], z - rb.c[1]) < rb.ro + m) return rb;
    for (const it of intersections) if (inPoly(x, z, it.poly) && !L.blockAt(x, z)) return it; // the hull over-covers rounded block corners
    return null;
  };
  const decks = []; // every elevated carriageway, densified
  if (highway) decks.push({ kind: 'highway', thick: DECK_T.highway, w: highway.w, P: densify(highway.S.map((q) => ({ ...q, w: highway.w }))) });
  for (const R of RAMPS) decks.push({ kind: 'ramp', thick: DECK_T.ramp, R, P: densify(R.S) });
  const dg = new Grid(30); for (const D of decks) for (const q of D.P) { q.D = D; q.gnd = terrain.base(q.x, q.z); dg.add(q.x, q.z, q.w / 2 + 6, q); }
  // lowest deck underside above (x,z) within margin m of the deck edge; Infinity if none
  const deckOver = (x, z, m = 0) => { let lo = Infinity, at = null; for (const q of dg.near(x, z)) if (Math.hypot(x - q.x, z - q.z) < q.w / 2 + m && q.y - q.D.thick < lo) { lo = q.y - q.D.thick; at = q; } return at ? { y: lo, q: at } : null; };

  /* ---- buildings ---- */
  for (const b of buildings) {
    const y = b.opts?.y ?? 0, top = y + b.H, O = outline(b, 2);
    for (const o of bg.near(b.cx, b.cz)) if (o.id > b.id && Math.hypot(o.cx - b.cx, o.cz - b.cz) < (Math.hypot(b.w, b.d) + Math.hypot(o.w, o.d)) / 2 && obbOverlap(b, o, 0.12)) add('bld-overlap', b.cx, b.cz, b.id + ' with ' + o.id, [b, o]);
    // open carriageway only, sampled on the centre line (a capsule test would also claim the area behind a chain's end node)
    let road = null; for (const c of chains) { if (!live(c)) continue; const P = c.pl.pts, R = Math.hypot(b.w, b.d) / 2 + c.w / 2; if (!P.some((q) => Math.hypot(b.cx - q[0], b.cz - q[1]) < R + 40)) continue; for (let s = c.s0; s <= c.s1 && !road; s += 2) { const q = c.pl.at(s), l = toLocal(b, q[0], q[1]); if (Math.hypot(Math.max(0, Math.abs(l[0]) - b.w / 2), Math.max(0, Math.abs(l[1]) - b.d / 2)) < c.w / 2 - 0.05) road = c; } if (road) break; }
    if (road) add('bld-on-road', b.cx, b.cz, 'building ' + b.id + ' on chain ' + road.id, b);
    if (O.some((q) => inJunction(q[0], q[1]))) add('bld-in-junction', b.cx, b.cz, 'building ' + b.id, b);
    if (terrain.river && O.some((q) => terrain.inValley(q[0], q[1], 0))) add('bld-in-river', b.cx, b.cz, 'building ' + b.id, b);
    const blk = L.blockAt(b.cx, b.cz);
    if (!blk || O.some((q) => !inPoly(q[0], q[1], blk.curb) && polyEdgeDist(q[0], q[1], blk.curb) > 0.25)) add('bld-off-block', b.cx, b.cz, 'building ' + b.id + (blk ? ' leaves block ' + blk.id : ' has no block'), b);
    let under = null; for (const q of [...O, [b.cx, b.cz]]) { const d = deckOver(q[0], q[1], 0.6); if (d && top > d.y - 0.3) { under = d; break; } }
    if (under) add('bld-under-deck', b.cx, b.cz, 'building ' + b.id + ' (top ' + top.toFixed(1) + ') hits ' + under.q.D.kind + ' deck at ' + under.y.toFixed(1), b);
    if (terrain.on) {
      let lo = Infinity, hi = -Infinity; for (const q of O) { const g = terrain.base(q[0], q[1]); lo = Math.min(lo, g); hi = Math.max(hi, g); }
      if (lo < y - (b.opts?.skirt ?? 0) - 0.06) add('bld-floating', b.cx, b.cz, 'building ' + b.id + ' gap ' + (y - (b.opts?.skirt ?? 0) - lo).toFixed(2) + ' m', b);
      if (hi - y > Math.max(2.2, (b.gh || 3) * 0.75)) add('bld-buried', b.cx, b.cz, 'building ' + b.id + ' ground rises ' + (hi - y).toFixed(1) + ' m above its floor', b);
    }
  }

  /* ---- highway and ramps ---- */
  for (const D of decks) {
    for (let i = 1; i < D.P.length; i++) {
      const a = D.P[i - 1], q = D.P[i], d = Math.hypot(q.x - a.x, q.z - a.z);
      if (D.kind === 'ramp' && d > 0.5) { const g = Math.abs(q.y - a.y) / d; stats.maxRampGrade = Math.max(stats.maxRampGrade, g); if (g > 0.125) add('ramp-steep', q.x, q.z, 'grade ' + (g * 100).toFixed(1) + '%', D.R); }
    }
    // a deck over an open street must either clear traffic or be at grade with it (ramp mouths)
    for (const q of D.P) {
      const h = q.y - q.gnd; if (h < 0.6 || h - D.thick >= ROAD_CLEAR) continue;
      for (const c of chains) {
        if (!live(c)) continue; const P = c.pl.pts;
        for (let j = 0; j < P.length - 1; j++) {
          if (segDist(q.x, q.z, P[j], P[j + 1]) > c.w / 2 - 0.5) continue;
          // only the open part of the street counts (not the part trimmed away by a junction / dead end)
          let best = Infinity, sAt = 0; for (let s = 0; s <= c.pl.length; s += 2) { const o = c.pl.at(s), dd = Math.hypot(o[0] - q.x, o[1] - q.z); if (dd < best) { best = dd; sAt = s; } }
          if (sAt > c.s0 + 0.5 && sAt < c.s1 - 0.5 && !RB.some((rb) => Math.hypot(q.x - rb.c[0], q.z - rb.c[1]) < rb.ro + 2)) add('deck-low-over-road', q.x, q.z, D.kind + ' only ' + (h - D.thick).toFixed(1) + ' m above chain ' + c.id, c);
          break;
        }
      }
    }
  }
  for (let i = 0; i < RAMPS.length; i++) for (let k = i + 1; k < RAMPS.length; k++) {
    const A = decks.find((d) => d.R === RAMPS[i]).P, B = decks.find((d) => d.R === RAMPS[k]).P; let hit = null;
    for (const a of A) { if (a.w < 2) continue; for (const b of B) if (b.w >= 2 && Math.hypot(a.x - b.x, a.z - b.z) < (a.w + b.w) / 2 - 0.3 && Math.abs(a.y - b.y) < 4) { hit = a; break; } if (hit) break; }
    if (hit) add('ramp-hits-ramp', hit.x, hit.z, 'ramps ' + i + ' and ' + k, [RAMPS[i], RAMPS[k]]);
  }
  for (const c of piers || []) {
    if (onCarriageway(c.x, c.z, c.r) || inJunction(c.x, c.z, c.r)) add('pier-on-road', c.x, c.z, 'column', c);
    if (inAnyBuilding(c.x, c.z, c.r)) add('pier-in-building', c.x, c.z, 'column', c);
  }

  /* ---- vegetation, lamps, cars, street furniture ---- */
  for (const t of trees) {
    if (onCarriageway(t.x, t.z, 0.2) || inJunction(t.x, t.z, 0.3)) add('tree-on-road', t.x, t.z, 'tree', t);
    if (inAnyBuilding(t.x, t.z, 0.3)) add('tree-in-building', t.x, t.z, 'tree', t);
    if (terrain.river && !L.blockAt(t.x, t.z) && terrain.carve(t.x, t.z) > 0.6) add('tree-in-water', t.x, t.z, 'tree in river valley', t);
    const d = deckOver(t.x, t.z, 1.5); if (d && d.y - terrain.base(t.x, t.z) < 9 * (t.s || 1)) add('tree-under-deck', t.x, t.z, 'tree under ' + d.q.D.kind, t);
    if (terrain.on && Math.abs(t.y - terrain.base(t.x, t.z)) > 0.4) add('prop-height', t.x, t.z, 'tree y off by ' + (t.y - terrain.base(t.x, t.z)).toFixed(2), t);
  }
  for (const l of lamps) {
    if (onCarriageway(l.x, l.z, 0) || inJunction(l.x, l.z, 0)) add('lamp-on-road', l.x, l.z, 'lamp', l);
    if (inAnyBuilding(l.x, l.z, 0.1)) add('lamp-in-building', l.x, l.z, 'lamp', l);
    if (terrain.on && Math.abs(l.y - L.groundY(l.x, l.z)) > 0.05) add('prop-height', l.x, l.z, 'lamp y', l);
  }
  const cg = new Grid(12);
  for (const c of parked) {
    if (L.blockAt(c.x, c.z) || !L.roadAt(c.x, c.z)) add('car-off-road', c.x, c.z, 'parked car', c);
    if (inJunction(c.x, c.z, 1.2)) add('car-in-junction', c.x, c.z, 'parked car', c);
    const d = deckOver(c.x, c.z, 1.2); if (d && d.q.D.kind === 'ramp' && d.y - terrain.base(c.x, c.z) < 2.2) add('car-under-ramp', c.x, c.z, 'parked car', c);
    for (const o of cg.near(c.x, c.z)) if (Math.hypot(o.x - c.x, o.z - c.z) < 1.9) { add('car-overlap', c.x, c.z, 'parked cars', [c, o]); break; }
    cg.add(c.x, c.z, 2, c);
    if (terrain.on && Math.abs((c.y ?? 0) - terrain.base(c.x, c.z)) > 0.05) add('prop-height', c.x, c.z, 'car y', c);
  }
  for (const k in L.furniture || {}) for (const t of L.furniture[k]) {
    if (onCarriageway(t.x, t.z, 0) || inJunction(t.x, t.z, 0)) add('prop-on-road', t.x, t.z, k, t);
    if (inAnyBuilding(t.x, t.z, -0.25)) add('prop-in-building', t.x, t.z, k, t);
    if (terrain.on && fin(t.y) && Math.abs(t.y - L.groundY(t.x, t.z)) > 0.25) add('prop-height', t.x, t.z, k + ' y off by ' + (t.y - L.groundY(t.x, t.z)).toFixed(2), t);
  }

  let errors = 0, warnings = 0; for (const k in counts) (RULES[k] === 'W' ? (warnings += counts[k]) : (errors += counts[k]));
  return { ok: errors === 0, errors, warnings, counts, issues, stats };
}

/**
 * Enforce the rules on a finished layout: every building, tree, lamp, parked car or street prop that breaks a
 * hard rule is removed, then the layout is checked again. `regenFurniture()` (optional) rebuilds the furniture
 * that belonged to removed buildings. Structural faults (roads, blocks, decks) cannot be repaired by removal and
 * stay in the report. Returns the final report with `removed` counts.
 */
export function repairLayout(L, regenFurniture = null) {
  const removed = {}, fixes = [], removable = ['bld-', 'tree-', 'lamp-', 'car-', 'prop-'];
  let rep = null;
  for (let pass = 0; pass < 3; pass++) {
    rep = validateLayout(L, { maxPerRule: Infinity });
    const kill = new Set(); let hadBuilding = false;
    for (const it of rep.issues) {
      if (it.sev !== 'E' || !removable.some((k) => it.rule.startsWith(k))) continue;
      let o = it.ref;
      if (Array.isArray(o)) o = it.rule === 'bld-overlap' && o[0].w * o[0].d < o[1].w * o[1].d ? o[0] : o[o.length - 1]; // of two overlapping buildings the smaller goes
      if (!o || kill.has(o)) continue;
      kill.add(o); removed[it.rule] = (removed[it.rule] || 0) + 1; if (it.rule.startsWith('bld-')) hadBuilding = true;
      if (fixes.length < 60) fixes.push({ rule: it.rule, x: it.x, z: it.z, msg: it.msg });
    }
    if (!kill.size) break;
    const keep = (A) => { let n = 0; for (let i = 0; i < A.length; i++) if (!kill.has(A[i])) A[n++] = A[i]; A.length = n; };
    keep(L.buildings); for (const b of L.blocks) keep(b.buildings); keep(L.trees); keep(L.lamps); keep(L.parked);
    if (hadBuilding && regenFurniture) L.furniture = regenFurniture(); else for (const k in L.furniture || {}) keep(L.furniture[k]);
  }
  if (Object.keys(removed).length) rep = validateLayout(L);
  rep.removed = removed; rep.fixes = fixes;
  return rep;
}
