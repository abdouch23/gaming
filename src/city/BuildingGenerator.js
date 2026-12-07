// Procedural buildings: split-grammar facades (floors -> bays -> openings) ported from Building_Generator_AAA,
// extended with five city styles, a cheap LOD1 (shader windows) and convex volumes for Voronoi fracture.
import * as THREE from 'three';
import { L } from '../materials/layers.js';
import { mulberry32 } from '../core/rng.js';

// window fractions (of bay width / floor height). Must match facadeWindow() in CityMaterials.js
export const WIN = {
  ground: { ww: 0.8, wh: 0.72, sill: 0.06 },
  1: { ww: 0.46, wh: 0.56, sill: 0.28 },
  2: { ww: 0.88, wh: 0.46, sill: 0.3 },
  3: { ww: 0.96, wh: 0.8, sill: 0.1 },
};

export const STYLES = {
  haussmann: { wall: L.LIMESTONE, base: L.RUSTIC, roof: L.ZINC, roofType: 'mansard', fh: [3.0, 3.3], gh: [4.0, 4.6], bay: [2.7, 3.1], floors: [5, 7], win: 1, depth: [14, 18], lot: [14, 24], contiguous: true },
  brick: { wall: L.BRICK, base: L.PRECAST, roof: L.GRAVEL, roofType: 'flat', fh: [2.9, 3.2], gh: [3.8, 4.4], bay: [2.8, 3.4], floors: [4, 9], win: 1, depth: [14, 20], lot: [12, 22], contiguous: true },
  office: { wall: L.PRECAST, base: L.PRECAST, roof: L.GRAVEL, roofType: 'flat', fh: [3.5, 3.9], gh: [4.8, 5.6], bay: [3.0, 3.6], floors: [7, 16], win: 2, depth: [18, 26], lot: [22, 36], contiguous: false },
  tower: { wall: L.METAL, base: L.PRECAST, roof: L.GRAVEL, roofType: 'flat', fh: [3.7, 4.0], gh: [5.5, 6.5], bay: [2.6, 3.0], floors: [16, 46], win: 3, depth: [24, 32], lot: [26, 38], contiguous: false },
  townhouse: { wall: L.PLASTER, base: L.PLASTER, roof: L.CLAY, roofType: 'hip', fh: [2.9, 3.1], gh: [3.1, 3.4], bay: [2.8, 3.2], floors: [2, 4], win: 1, depth: [10, 13], lot: [8, 13], contiguous: true },
};

const PLASTER_TINTS = [[1.02, 0.97, 0.86], [1.05, 0.88, 0.7], [1.0, 0.8, 0.74], [0.86, 0.93, 1.0], [0.88, 0.98, 0.88], [1.04, 1.02, 0.98], [0.98, 0.86, 0.62]];
const GLASS_TINTS = [[0.35, 0.55, 0.75], [0.35, 0.6, 0.55], [0.6, 0.48, 0.35], [0.62, 0.66, 0.7], [0.3, 0.42, 0.62]];
const SHUTTER_TINTS = [[0.55, 1.2, 0.7], [0.6, 0.8, 1.4], [1.3, 0.75, 0.55], [1.6, 1.6, 1.55], [0.9, 0.7, 0.5]];
const AWNING_TINTS = [[1.1, 0.25, 0.2], [0.25, 0.45, 0.3], [0.2, 0.3, 0.6], [1.0, 0.85, 0.5], [0.25, 0.25, 0.25]];

const NOFAC = [0, 0, 0, 0];

/* ---------- per-building variants: material, window type, roof, details ---------- */
const BRICK_TINTS = [[1, 1, 1], [0.82, 0.82, 0.84], [1.12, 1.04, 0.92], [0.9, 0.72, 0.66], [1.2, 1.15, 1.05], [0.7, 0.66, 0.66]];
const STONE_TINTS = [[1, 0.99, 0.95], [1.03, 1.0, 0.92], [0.95, 0.95, 0.97], [1.05, 0.97, 0.86]];
const CONCRETE_TINTS = [[1, 1, 1], [1.08, 1.06, 1.0], [0.9, 0.92, 0.96], [1.12, 1.1, 1.05]];
export const FLOWER_SETS = [
  [[1, 0.12, 0.15], [1, 0.45, 0.55], [1, 1, 1]], [[1, 0.8, 0.1], [1, 0.55, 0.1], [0.95, 0.95, 0.9]],
  [[0.7, 0.3, 0.9], [0.5, 0.4, 1], [1, 0.8, 1]], [[1, 0.3, 0.5], [1, 1, 1], [0.9, 0.2, 0.2]],
];
const EX_DEFAULT = { pilasters: false, bands: false, cornice: false, fireEscape: false, fins: false, windowBoxes: false, acUnits: false, roofGarden: false, solar: false, flowerPalette: FLOWER_SETS[0], pilLayer: L.PRECAST, bandLayer: L.PRECAST, corniceLayer: L.LIMESTONE, feBay: 0 };

function pickVariant(style, r) {
  const ex = (f) => (rr, nb) => ({ ...EX_DEFAULT, flowerPalette: rr.pick(FLOWER_SETS), ...f(rr, nb) });
  switch (style) {
    case 'haussmann': {
      const paint = r() < 0.28, flat = r() < 0.14;
      return {
        wall: paint ? L.PLASTER : L.LIMESTONE, base: r.pick([L.RUSTIC, L.RUSTIC, L.LIMESTONE, L.SLAB]), roofLayer: r() < 0.18 ? L.CLAY : L.ZINC, win: 1,
        tint: paint ? r.pick([[1.02, 0.93, 0.78], [1.04, 0.97, 0.86], [0.98, 0.88, 0.78], [0.92, 0.95, 0.98]]) : r.pick(STONE_TINTS), roof: flat ? 'flat' : 'mansard',
        extras: ex((rr) => ({ windowBoxes: rr() < 0.45, roofGarden: flat && rr() < 0.4 })),
      };
    }
    case 'brick': {
      const painted = r() < 0.15;
      return {
        wall: painted ? L.PLASTER : L.BRICK, base: r.pick([L.PRECAST, L.CONCRETE, L.RUSTIC, L.BRICK, L.SLAB]), roofLayer: L.GRAVEL, win: r.pick([1, 1, 1, 2]), roof: 'flat',
        tint: painted ? r.pick(PLASTER_TINTS) : r.pick(BRICK_TINTS),
        extras: ex((rr, nb) => ({ pilasters: rr() < 0.3, pilLayer: rr.pick([L.LIMESTONE, L.PRECAST]), bands: rr() < 0.35, bandLayer: rr.pick([L.LIMESTONE, L.PRECAST]), cornice: rr() < 0.6,
          corniceLayer: rr.pick([L.BRICK, L.LIMESTONE]), fireEscape: rr() < 0.5, feBay: rr.int(0, Math.max(0, nb - 2)), windowBoxes: rr() < 0.18, acUnits: rr() < 0.5, roofGarden: rr() < 0.2, solar: rr() < 0.2 })),
      };
    }
    case 'office': {
      const wall = r.pick([L.PRECAST, L.PRECAST, L.CONCRETE, L.CONCRETE, L.CONCRETE, L.LIMESTONE, L.METAL]);
      return {
        wall, base: r.pick([L.PRECAST, L.CONCRETE, L.SLAB, L.LIMESTONE]), roofLayer: L.GRAVEL, win: r.pick([2, 2, 3]), roof: 'flat',
        tint: wall === L.METAL ? [2.3, 2.3, 2.4] : wall === L.LIMESTONE ? r.pick(STONE_TINTS) : r.pick(CONCRETE_TINTS),
        extras: ex((rr) => ({ fins: rr() < 0.5, bands: rr() < 0.3, bandLayer: L.PRECAST, acUnits: rr() < 0.4, roofGarden: rr() < 0.35, solar: rr() < 0.4 })),
      };
    }
    case 'tower': {
      const wall = r.pick([L.METAL, L.METAL, L.METAL, L.CONCRETE, L.LIMESTONE]);
      return {
        wall, base: r.pick([L.PRECAST, L.CONCRETE, L.SLAB]), roofLayer: L.GRAVEL, win: wall === L.METAL ? 3 : 2, roof: 'flat',
        tint: wall === L.METAL ? [1, 1, 1] : wall === L.LIMESTONE ? r.pick(STONE_TINTS) : r.pick(CONCRETE_TINTS),
        extras: ex((rr) => ({ roofGarden: rr() < 0.2, solar: rr() < 0.3 })),
      };
    }
    default: { // townhouse
      const brick = r() < 0.3;
      return {
        wall: brick ? L.BRICK : L.PLASTER, base: r.pick([brick ? L.BRICK : L.PLASTER, L.RUSTIC]), roofLayer: r() < 0.2 ? L.ZINC : L.CLAY, win: 1,
        tint: brick ? r.pick(BRICK_TINTS) : r.pick(PLASTER_TINTS), roof: r() < 0.45 ? 'gable' : 'hip',
        extras: ex((rr) => ({ windowBoxes: rr() < 0.6 })),
      };
    }
  }
}

/* ---------- shopfront planning ---------- */
export const SHOP_TYPES = {
  cafe: { w: 22, sign: [[0.78, 0.16, 0.12], [0.12, 0.36, 0.22], [0.1, 0.18, 0.38], [0.12, 0.12, 0.13]], awning: 0.85, seats: 1, flowers: 0.5 },
  restaurant: { w: 12, wide: true, sign: [[0.6, 0.1, 0.1], [0.1, 0.1, 0.1], [0.55, 0.35, 0.1], [0.1, 0.25, 0.15]], awning: 0.6, seats: 1, flowers: 0.3 },
  boutique: { w: 20, sign: [[0.9, 0.85, 0.8], [0.1, 0.1, 0.1], [0.55, 0.2, 0.4], [0.2, 0.3, 0.5]], awning: 0.3, seats: 0, flowers: 0.2 },
  bakery: { w: 9, sign: [[0.9, 0.65, 0.2], [0.7, 0.45, 0.25], [0.85, 0.25, 0.2]], awning: 0.85, seats: 0.4, flowers: 0.2 },
  bookshop: { w: 8, sign: [[0.12, 0.25, 0.15], [0.35, 0.15, 0.1], [0.1, 0.15, 0.3]], awning: 0.25, seats: 0, flowers: 0.1 },
  florist: { w: 8, sign: [[0.15, 0.45, 0.2], [0.8, 0.3, 0.5], [0.9, 0.8, 0.2]], awning: 0.9, seats: 0, flowers: 1 },
  pharmacy: { w: 7, sign: [[0.05, 0.5, 0.25], [0.05, 0.35, 0.6]], awning: 0, seats: 0, flowers: 0 },
  bank: { w: 5, wide: true, sign: [[0.1, 0.15, 0.35], [0.15, 0.15, 0.15], [0.4, 0.1, 0.1]], awning: 0, seats: 0, flowers: 0 },
  barber: { w: 8, sign: [[0.1, 0.2, 0.4], [0.7, 0.1, 0.1], [0.12, 0.12, 0.12]], awning: 0.3, seats: 0, flowers: 0 },
  lobby: { w: 0, sign: [[0.1, 0.1, 0.12], [0.15, 0.2, 0.3], [0.3, 0.3, 0.32]], awning: 0, seats: 0, flowers: 0 },
};
const TILE_TINTS = [[1, 1, 0.97], [0.2, 0.24, 0.24], [0.3, 0.55, 0.45], [0.2, 0.3, 0.55], [0.7, 0.3, 0.22], [0.12, 0.12, 0.13]];
const FRAME_TINTS = [[0.35, 0.6, 0.42], [0.2, 0.28, 0.5], [0.55, 0.18, 0.15], [0.12, 0.12, 0.12], [0.85, 0.82, 0.75], [0.55, 0.4, 0.2]];

function makeUnit(k0, k1, type, r) {
  const T = SHOP_TYPES[type];
  const awn = r() < T.awning, c = r.pick(AWNING_TINTS);
  return {
    k0, k1, type, sign: r.pick(T.sign), awning: awn, awningCols: [c, r() < 0.7 ? [1.0, 0.98, 0.92] : c], seats: type !== 'lobby' && r() < T.seats, flowers: r() < T.flowers ? 1 + Math.floor(r() * 2) : 0,
    door: r() < 0.5 ? 'L' : 'R', neon: type !== 'lobby' && type !== 'bank' && r() < 0.5, neonCol: r.pick([[1, 0.12, 0.08], [0.1, 0.8, 1], [1, 0.6, 0.1]]),
    tile: r.pick(TILE_TINTS), frame: r.pick(FRAME_TINTS),
  };
}
function pickType(r, wide) {
  const names = Object.keys(SHOP_TYPES).filter((n) => n !== 'lobby' && (wide || !SHOP_TYPES[n].wide));
  let sum = 0; for (const n of names) sum += SHOP_TYPES[n].w;
  let x = r() * sum; for (const n of names) { x -= SHOP_TYPES[n].w; if (x <= 0) return n; }
  return names[0];
}
function planShops(b, nb, r) {
  const st = b.style, units = [];
  const runsOf = (skip) => { const runs = []; let cur = []; for (let k = 0; k < nb; k++) { if (skip(k)) { if (cur.length) runs.push(cur); cur = []; } else cur.push(k); } if (cur.length) runs.push(cur); return runs; };
  const fill = (runs) => {
    for (const run of runs) {
      let i = 0;
      while (i < run.length) {
        const rem = run.length - i; let take = Math.min(rem, r.pick([1, 2, 2, 3])); if (rem - take === 1) take = rem;
        units.push(makeUnit(run[i], run[i + take - 1] + 1, pickType(r, take >= 2), r)); i += take;
      }
    }
  };
  if (nb >= 2 && (st === 'brick' || st === 'haussmann' || (st === 'townhouse' && nb >= 3 && r() < 0.3))) fill(runsOf((k) => k === b.doorBay));
  else if ((st === 'office' || st === 'tower') && nb >= 3) {
    const len = nb >= 6 ? 3 : 2, k0 = Math.floor((nb - len) / 2);
    units.push(makeUnit(k0, k0 + len, 'lobby', r));
    if (st === 'office' && r() < 0.4) fill(runsOf((k) => k >= k0 && k < k0 + len));
  }
  return units;
}

/* ---------- building record ---------- */
export function makeBuilding(o) {
  const S = STYLES[o.style], r = mulberry32(o.seed);
  const fh = r.range(...S.fh), gh = r.range(...S.gh), bay = r.range(...S.bay);
  let floors = Math.round(r.range(S.floors[0], S.floors[1]) * (o.heightScale || 1));
  floors = Math.max(Math.max(1, S.floors[0] - 1), Math.min(floors, Math.round(S.floors[1] * 1.6) + 4));
  if (o.floors) floors = Math.max(1, Math.round(o.floors));
  const yAt = (f) => (f <= 0 ? 0 : gh + (f - 1) * fh);
  const H = yAt(floors);
  const w = o.w, d = o.d;
  const tiers = [{ w, d, ox: 0, oz: 0, y0: 0, y1: H }];
  if (o.style === 'tower' && floors > 20 && Math.min(w, d) > 22) { // setbacks
    const f1 = Math.round(floors * r.range(0.35, 0.5)), f2 = Math.round(floors * r.range(0.72, 0.85));
    const i1 = r.range(1.8, 3.5), i2 = i1 + r.range(1.8, 3.5);
    tiers.length = 0;
    tiers.push({ w, d, ox: 0, oz: 0, y0: 0, y1: yAt(f1) });
    tiers.push({ w: w - 2 * i1, d: d - 2 * i1, ox: 0, oz: 0, y0: yAt(f1), y1: yAt(f2) });
    if (w - 2 * i2 > 10 && d - 2 * i2 > 10) tiers.push({ w: w - 2 * i2, d: d - 2 * i2, ox: 0, oz: 0, y0: yAt(f2), y1: H });
    else tiers[1].y1 = H;
  }
  const V = pickVariant(o.style, r);
  const roofType = V.roof, roofH = roofType === 'mansard' ? fh * 1.25 : roofType === 'hip' ? Math.min(w, d) * 0.32 : roofType === 'gable' ? Math.min(w, d) * 0.3 : 0;
  const nbFront = Math.max(1, Math.round(w / bay));
  const b = {
    id: o.id, seed: o.seed, style: o.style, cx: o.cx, cz: o.cz, angle: o.angle || 0, w, d, opts: { ...o },
    floors, fh, gh, bay, tiers, H, roofType, roofH,
    wall: V.wall, base: V.base, roofLayer: V.roofLayer, win: V.win, tint: V.tint,
    glassTint: o.style === 'tower' || o.style === 'office' ? r.pick(GLASS_TINTS) : [0.55, 0.62, 0.66],
    mirror: o.style === 'tower' ? r.range(0.28, 0.5) : o.style === 'office' ? r.range(0.1, 0.28) : 0,
    shutter: r.pick(SHUTTER_TINTS), awning: r.chance(0.6) ? r.pick(AWNING_TINTS) : null,
    blank: { left: !!o.blankLeft, right: !!o.blankRight },
    antenna: o.style === 'tower' && r.chance(0.55),
    seedF: ((o.id * 7.31) % 50),
    demolished: false,
    ...V.extras(r, nbFront),
  };
  b.doorBay = (o.style === 'brick' ? nbFront - 1 : Math.floor(nbFront / 2));
  b.shops = planShops(b, nbFront, mulberry32(o.seed ^ 0x77aa55));
  b.baseY = o.y || 0; b.skirt = o.skirt || 0;
  b.matrix = new THREE.Matrix4().makeRotationY(b.angle).setPosition(o.cx, b.baseY, o.cz);
  b.inverse = b.matrix.clone().invert();
  const box = new THREE.Box3();
  for (const t of tiers) for (const sx of [-1, 1]) for (const sz of [-1, 1]) box.expandByPoint(new THREE.Vector3(t.ox + sx * t.w / 2, t.y1, t.oz + sz * t.d / 2).applyMatrix4(b.matrix));
  box.min.y = b.baseY - b.skirt; box.max.y = b.baseY + H + roofH;
  b.box = box;
  b.top = b.baseY + H + roofH + (b.antenna ? 30 : 0);
  return b;
}

// facade frames of a tier box: origin corner, tangent (= up x normal), outward normal, length
export function sideFrames(t) {
  const hw = t.w / 2, hd = t.d / 2;
  return [
    { side: 0, o: [t.ox - hw, 0, t.oz + hd], t: [1, 0, 0], n: [0, 0, 1], len: t.w },
    { side: 1, o: [t.ox + hw, 0, t.oz + hd], t: [0, 0, -1], n: [1, 0, 0], len: t.d },
    { side: 2, o: [t.ox + hw, 0, t.oz - hd], t: [-1, 0, 0], n: [0, 0, -1], len: t.w },
    { side: 3, o: [t.ox - hw, 0, t.oz - hd], t: [0, 0, 1], n: [-1, 0, 0], len: t.d },
  ];
}
export const bayGrid = (len, bay) => { const nb = Math.max(1, Math.round(len / bay)); return { nb, be: len / nb, us: bay / (len / nb) }; };
const isBlank = (b, side, ti) => ti === 0 && ((side === 3 && b.blank.left) || (side === 1 && b.blank.right));
export const facadeOf = (b, side, ti) => (isBlank(b, side, ti) ? NOFAC : [b.bay, b.fh, b.gh, b.win]);
const P = (F, u, y, off) => [F.o[0] + F.t[0] * u + F.n[0] * off, y, F.o[2] + F.t[2] * u + F.n[2] * off];

/* ---------- roof shapes (convex) ---------- */
export function roofPolys(b) {
  const t = b.tiers[b.tiers.length - 1], H = t.y1, hw = t.w / 2, hd = t.d / 2, ox = t.ox, oz = t.oz;
  if (b.roofType === 'mansard') {
    const m = Math.min(1.6, Math.min(hw, hd) * 0.3), y1 = H + b.roofH;
    const B = [[ox - hw, H, oz + hd], [ox + hw, H, oz + hd], [ox + hw, H, oz - hd], [ox - hw, H, oz - hd]];
    const T = [[ox - hw + m, y1, oz + hd - m], [ox + hw - m, y1, oz + hd - m], [ox + hw - m, y1, oz - hd + m], [ox - hw + m, y1, oz - hd + m]];
    return { kind: 'mansard', B, T, slopes: [[B[0], B[1], T[1], T[0]], [B[1], B[2], T[2], T[1]], [B[2], B[3], T[3], T[2]], [B[3], B[0], T[0], T[3]]], top: [T[0], T[1], T[2], T[3]], bottom: [B[3], B[2], B[1], B[0]] };
  }
  if (b.roofType === 'hip' || b.roofType === 'gable') {
    const gab = b.roofType === 'gable', o = gab ? 0.3 : 0.45, y1 = H + b.roofH, ew = hw + o, ed = hd + o;
    const B = [[ox - ew, H, oz + ed], [ox + ew, H, oz + ed], [ox + ew, H, oz - ed], [ox - ew, H, oz - ed]];
    const along = ew >= ed, rl = gab ? Math.max(0.01, along ? ew : ed) : Math.max(0.01, along ? ew - ed : ed - ew);
    const R0 = along ? [ox - rl, y1, oz] : [ox, y1, oz + rl], R1 = along ? [ox + rl, y1, oz] : [ox, y1, oz - rl];
    const slopes = along
      ? [[B[0], B[1], R1, R0], [B[1], B[2], R1], [B[2], B[3], R0, R1], [B[3], B[0], R0]]
      : [[B[0], B[1], R0], [B[1], B[2], R1, R0], [B[2], B[3], R1], [B[3], B[0], R0, R1]];
    return { kind: gab ? 'gable' : 'hip', B, slopes, top: null, bottom: [B[3], B[2], B[1], B[0]] };
  }
  return null;
}
const slopeUV = (poly) => { // u along the eave, v up the slope (metres)
  const a = poly[0], b = poly[1], ex = [b[0] - a[0], 0, b[2] - a[2]], el = Math.hypot(ex[0], ex[2]) || 1;
  const t = [ex[0] / el, 0, ex[2] / el];
  return (q) => { const dx = q[0] - a[0], dz = q[2] - a[2]; const u = dx * t[0] + dz * t[2]; const h = Math.hypot(dx - t[0] * u, dz - t[2] * u); return [u, Math.hypot(h, q[1] - a[1])]; };
};

/* ---------- convex volumes for fracture (building-local) ---------- */
export function buildingVolumes(b) {
  const vols = [];
  b.tiers.forEach((t, ti) => {
    const fr = sideFrames(t), faces = [];
    for (const F of fr) faces.push({ verts: [P(F, 0, t.y0, 0), P(F, F.len, t.y0, 0), P(F, F.len, t.y1, 0), P(F, 0, t.y1, 0)], tag: { kind: 'side', side: F.side, tier: ti } });
    const hw = t.w / 2, hd = t.d / 2;
    faces.push({ verts: [[t.ox - hw, t.y1, t.oz + hd], [t.ox + hw, t.y1, t.oz + hd], [t.ox + hw, t.y1, t.oz - hd], [t.ox - hw, t.y1, t.oz - hd]], tag: { kind: 'top' } });
    faces.push({ verts: [[t.ox - hw, t.y0, t.oz - hd], [t.ox + hw, t.y0, t.oz - hd], [t.ox + hw, t.y0, t.oz + hd], [t.ox - hw, t.y0, t.oz + hd]], tag: { kind: 'bottom' } });
    vols.push({ faces, min: [t.ox - hw, t.y0, t.oz - hd], max: [t.ox + hw, t.y1, t.oz + hd] });
  });
  const R = roofPolys(b);
  if (R) {
    const faces = R.slopes.map((s) => ({ verts: s, tag: { kind: 'roof' } }));
    if (R.top) faces.push({ verts: R.top, tag: { kind: 'roof' } });
    faces.push({ verts: R.bottom, tag: { kind: 'bottom' } });
    const t = b.tiers[b.tiers.length - 1];
    const ex = R.kind === 'hip' ? 0.45 : R.kind === 'gable' ? 0.3 : 0;
    vols.push({ faces, min: [t.ox - t.w / 2 - ex, t.y1, t.oz - t.d / 2 - ex], max: [t.ox + t.w / 2 + ex, t.y1 + b.roofH, t.oz + t.d / 2 + ex] });
  }
  return vols;
}

/* ---------- shadow proxy: solid, slightly inset volume ---------- */
// LOD0 buildings are hollow shells with real window openings, so they leak sunlight. The proxy closes
// them. It is inset behind the window recesses so sunlit glass and reveals never fall inside it.
export const SHADOW_INSET = 0.4;
export function buildShadowProxy(b, G) {
  G.setTransform(b.matrix); addSkirt(b, G);
  const k = SHADOW_INSET, last = b.tiers.length - 1;
  const tiers = b.tiers.map((t, i) => ({ ...t, w: Math.max(1, t.w - 2 * k), d: Math.max(1, t.d - 2 * k), y1: i === last && b.roofType !== 'flat' ? t.y1 : t.y1 - k }));
  for (const t of tiers) G.box(t.ox, (t.y0 + t.y1) / 2, t.oz, t.w, t.y1 - t.y0, t.d, ['ny']);
  const R = roofPolys({ tiers, roofType: b.roofType, roofH: b.roofH });
  if (R) { for (const s of R.slopes) G.poly(s, () => [0, 0]); if (R.top) G.poly(R.top, () => [0, 0]); }
}

/* ---------- LOD1: boxes + shader windows ---------- */
function addSkirt(b, G) {
  G.baseConst = b.baseY;
  if (!(b.skirt > 0)) return;
  const t = b.tiers[0];
  G.set(L.PRECAST, [0.72, 0.7, 0.68], NOFAC, 0);
  G.box(t.ox, -b.skirt / 2 + 0.02, t.oz, t.w, b.skirt + 0.04, t.d, ['py', 'ny']);
}

export function buildSimple(b, G) {
  G.setTransform(b.matrix); addSkirt(b, G);
  b.tiers.forEach((t, ti) => {
    for (const F of sideFrames(t)) {
      const { us } = bayGrid(F.len, b.bay), fac = facadeOf(b, F.side, ti), seed = b.seedF + F.side * 0.37;
      if (ti === 0) {
        G.set(b.base, b.tint, fac, seed); G.facadeRect(F, 0, F.len, 0, b.gh, 0, us);
        G.set(b.wall, b.tint, fac, seed); G.facadeRect(F, 0, F.len, b.gh, t.y1, 0, us);
      } else { G.set(b.wall, b.tint, fac, seed); G.facadeRect(F, 0, F.len, t.y0, t.y1, 0, us); }
    }
    const hw = t.w / 2, hd = t.d / 2;
    G.set(b.roofLayer, [1, 1, 1], NOFAC);
    if (ti < b.tiers.length - 1 || !b.roofType || b.roofType === 'flat') G.quad([t.ox - hw, t.y1, t.oz + hd], [t.ox + hw, t.y1, t.oz + hd], [t.ox + hw, t.y1, t.oz - hd], [t.ox - hw, t.y1, t.oz - hd], [-hw, -hd, hw, -hd, hw, hd, -hw, hd]);
  });
  addRoofShape(b, G);
}

function addRoofShape(b, G) {
  const R = roofPolys(b); if (!R) return;
  G.set(b.roofLayer, [1, 1, 1], NOFAC);
  for (const s of R.slopes) G.poly(s, slopeUV(s));
  if (R.top) G.poly(R.top, (q) => [q[0], -q[2]]);
  if (R.kind === 'hip' || R.kind === 'gable') G.poly(R.bottom, (q) => [q[0], q[2]]);
}

/* ---------- LOD0: detailed facades ---------- */
export function buildDetailed(b, G, Gg) {
  G.setTransform(b.matrix); Gg.setTransform(b.matrix); Gg.baseConst = b.baseY; addSkirt(b, G);
  const r = mulberry32(b.seed ^ 0x5bd1e995);
  b.tiers.forEach((t, ti) => {
    for (const F of sideFrames(t)) detailedSide(b, G, Gg, t, ti, F, r);
    if (ti < b.tiers.length - 1 || b.roofType === 'flat') flatRoof(b, G, t, ti, r);
  });
  if (b.roofType === 'mansard') mansard(b, G, Gg, r);
  if (b.roofType === 'hip' || b.roofType === 'gable') { addRoofShape(b, G); chimneys(b, G, r, b.H + b.roofH * (b.roofType === 'gable' ? 0.7 : 0.55), 1); }
  // haussmann: main cornice under the mansard
  if (b.style === 'haussmann') band(b, G, b.tiers[0], b.H - 0.55, 0.55, 0.45, L.LIMESTONE);
  if (b.cornice) band(b, G, b.tiers[0], b.H - 0.5, 0.5, 0.25, b.corniceLayer, [1.1, 1.08, 1.05]);
}

function band(b, G, t, y, h, prot, layer, tint = b.tint) { // horizontal ring moulding around a tier
  G.set(layer, tint, NOFAC);
  const hw = t.w / 2, hd = t.d / 2;
  G.box(t.ox, y + h / 2, t.oz + hd + prot / 2, t.w + 2 * prot, h, prot, ['nz']);
  G.box(t.ox, y + h / 2, t.oz - hd - prot / 2, t.w + 2 * prot, h, prot, ['pz']);
  G.box(t.ox + hw + prot / 2, y + h / 2, t.oz, prot, h, t.d, ['nx', 'pz', 'nz']);
  G.box(t.ox - hw - prot / 2, y + h / 2, t.oz, prot, h, t.d, ['px', 'pz', 'nz']);
}

const BAR_SKIP = ['py', 'ny'];
function frameBox(G, F, u, y, off, w, h, dep, bar) { // box aligned to a facade frame, centre (u, y), protruding 'dep' from offset 'off'
  const c = P(F, u, y, off + dep / 2), sk = bar ? BAR_SKIP : undefined;
  if (F.n[2] !== 0) G.box(c[0], c[1], c[2], w, h, dep, sk); else G.box(c[0], c[1], c[2], dep, h, w, sk);
}

function detailedSide(b, G, Gg, t, ti, F, r) {
  const { nb, be } = bayGrid(F.len, b.bay), blank = isBlank(b, F.side, ti), seed = b.seedF + F.side * 0.37;
  const rows = [];
  if (ti === 0) rows.push({ y0: 0, y1: b.gh, idx: 0 });
  let f = ti === 0 ? 1 : Math.round((t.y0 - b.gh) / b.fh) + 1;
  for (let y = Math.max(t.y0, b.gh); y < t.y1 - 0.01; y += b.fh, f++) rows.push({ y0: y, y1: Math.min(t.y1, y + b.fh), idx: f });
  const lastIdx = rows[rows.length - 1].idx;
  const tower = b.style === 'tower';
  const shopsOn = ti === 0 && F.side === 0 && !blank && b.shops && b.shops.length > 0;
  const covered = new Set(); if (shopsOn) for (const U of b.shops) for (let k = U.k0; k < U.k1; k++) covered.add(k);

  for (const row of rows) {
    const ground = row.idx === 0, layer = ground ? b.base : b.wall, rh = row.y1 - row.y0;
    if (blank) { G.set(layer, b.tint, NOFAC); G.facadeRect(F, 0, F.len, row.y0, row.y1); continue; }
    if (tower && !ground) { curtainRow(b, G, Gg, F, row, nb, be, seed); continue; }
    const spec = ground ? WIN.ground : WIN[b.win];
    const doorBay = ground ? b.doorBay : -1;
    if (ground && shopsOn) shopfront(b, G, Gg, F, row, be, seed);
    for (let k = 0; k < nb; k++) {
      if (ground && shopsOn && covered.has(k)) continue;
      const u0 = k * be, u1 = u0 + be;
      const isDoor = k === doorBay && F.side === 0;
      let ww = spec.ww * be, wh = spec.wh * rh, sill = spec.sill * rh;
      if (isDoor) { ww = Math.min(be * 0.62, 2.0); wh = Math.min(rh - 0.5, 3.0); sill = 0; }
      const wl = u0 + (be - ww) / 2, wr = wl + ww, wb = row.y0 + sill, wt = wb + wh;
      const dp = ground ? 0.32 : tower ? 0.08 : 0.24;
      G.set(layer, b.tint, NOFAC);
      G.facadeRect(F, u0, wl, row.y0, row.y1); G.facadeRect(F, wr, u1, row.y0, row.y1);
      if (sill > 0.001) G.facadeRect(F, wl, wr, row.y0, wb);
      G.facadeRect(F, wl, wr, wt, row.y1);
      // reveals
      G.quad(P(F, wl, wb, 0), P(F, wl, wb, -dp), P(F, wl, wt, -dp), P(F, wl, wt, 0), [0, wb, dp, wb, dp, wt, 0, wt]);
      G.quad(P(F, wr, wb, -dp), P(F, wr, wb, 0), P(F, wr, wt, 0), P(F, wr, wt, -dp), [0, wb, dp, wb, dp, wt, 0, wt]);
      G.quad(P(F, wl, wb, 0), P(F, wr, wb, 0), P(F, wr, wb, -dp), P(F, wl, wb, -dp), [wl, 0, wr, 0, wr, dp, wl, dp]);
      G.quad(P(F, wl, wt, -dp), P(F, wr, wt, -dp), P(F, wr, wt, 0), P(F, wl, wt, 0), [wl, 0, wr, 0, wr, dp, wl, dp]);
      if (isDoor) {
        G.set(L.WOOD, [0.55, 0.42, 0.35], NOFAC);
        G.quad(P(F, wl, wb, -dp), P(F, wr, wb, -dp), P(F, wr, wt, -dp), P(F, wl, wt, -dp), [wl, wb, wr, wb, wr, wt, wl, wt]);
        continue;
      }
      // glass with interior mapping
      Gg.set(b.mirror, b.glassTint, [k, row.idx, ww, wh], seed);
      Gg.quad(P(F, wl, wb, -dp), P(F, wr, wb, -dp), P(F, wr, wt, -dp), P(F, wl, wt, -dp), [0, 0, 1, 0, 1, 1, 0, 1]);
      // frame ring + mullion
      const fl = b.style === 'haussmann' || b.style === 'townhouse' ? L.WOOD : L.METAL;
      const ft = fl === L.WOOD ? [1.9, 1.85, 1.75] : [1, 1, 1], fw = 0.06, fo = -dp + 0.03;
      G.set(fl, ft, NOFAC);
      G.facadeRect(F, wl, wr, wb, wb + fw, fo); G.facadeRect(F, wl, wr, wt - fw, wt, fo);
      G.facadeRect(F, wl, wl + fw, wb, wt, fo); G.facadeRect(F, wr - fw, wr, wb, wt, fo);
      if (!ground && ww > 0.9) G.facadeRect(F, (wl + wr) / 2 - fw / 2, (wl + wr) / 2 + fw / 2, wb, wt, fo);
      if (!ground && wh > 1.3) G.facadeRect(F, wl, wr, wt - wh * 0.28, wt - wh * 0.28 + fw, fo);
      ornaments(b, G, F, row, ground, { wl, wr, wb, wt, ww, wh, u0, u1 }, r);
      extras(b, G, F, row, ground, { wl, wr, wb, wt, ww, wh, u0, u1 }, r);
    }
    if (b.style === 'haussmann' && !ground && (row.idx === 2 || row.idx === lastIdx) && F.side !== 1 && F.side !== 3) balcony(b, G, F, row.y0, 0, F.len, 0.95);
    if (b.style === 'haussmann' && row.idx >= 2) { G.set(L.LIMESTONE, b.tint, NOFAC); frameBox(G, F, F.len / 2, row.y0 + 0.08, 0, F.len, 0.16, 0.1); }
    if (b.style === 'office' && !ground) { G.set(L.PRECAST, b.tint, NOFAC); frameBox(G, F, F.len / 2, row.y0 + 0.2, 0, F.len, 0.4, 0.12); }
  }
  if (!blank && b.pilasters) pilasters(b, G, F, t, nb, be);
  if (!blank && b.bands) bandCourses(b, G, F, rows);
  if (!blank && F.side === 0 && ti === 0 && b.fireEscape) fireEscape(b, G, F, be, nb, rows);
  // ground floor cornice / sign band
  if (!blank && ti === 0) {
    if (b.style === 'haussmann') { G.set(L.LIMESTONE, b.tint, NOFAC); frameBox(G, F, F.len / 2, b.gh - 0.2, 0, F.len, 0.4, 0.28); }
    if (b.style === 'brick' && F.side === 0 && !shopsOn) { G.set(L.METAL, [1.6, 1.6, 1.6], NOFAC); frameBox(G, F, F.len / 2, b.gh - 0.35, 0, F.len, 0.6, 0.12); }
    if ((b.style === 'office' || b.style === 'tower') && !shopsOn) { G.set(L.METAL, [1, 1, 1], NOFAC); frameBox(G, F, F.len / 2, b.gh - 0.3, 0, F.len, 0.6, 0.25); }
  }
  if (!blank && b.style === 'office' && b.fins) { // vertical fins
    G.set(L.PRECAST, b.tint, NOFAC);
    for (let k = 0; k <= nb; k++) frameBox(G, F, Math.min(Math.max(k * be, 0.15), F.len - 0.15), (Math.max(t.y0, b.gh) + t.y1) / 2, 0, 0.3, t.y1 - Math.max(t.y0, b.gh), 0.35);
  }
}

/* ---------- shopfronts ---------- */
// Ground-floor retail units on the street side: piers, ceramic bulkhead, recessed shop glass (always-lit interior),
// framed panes, glass door, fascia sign with glowing pseudo-lettering, striped awning, neon 'open' sign.
function shopfront(b, G, Gg, F, row, be, seed) {
  const gh = row.y1;
  b.shops.forEach((U, ui) => {
    const lobby = U.type === 'lobby', u0 = U.k0 * be, u1 = U.k1 * be, w = u1 - u0;
    const dp = lobby ? 0.12 : 0.22, pier = lobby ? 0.15 : 0.28, bulk = lobby ? 0.02 : 0.55;
    const signH = lobby ? 0.5 : Math.min(0.85, gh * 0.2), yS1 = gh - 0.48, yS0 = yS1 - signH, yTop = yS0 - 0.08;
    const uA = u0 + pier, uB = u1 - pier, doorW = lobby ? Math.min(2.4, (uB - uA) * 0.5) : 1.05;
    // negative seed marks a shop interior (lit all day): integer part = 1 + shop type, fraction = per-shop variation
    const shopFr = Math.abs((Math.sin(seed * 12.9898 + ui * 78.233) * 43758.5453) % 1);
    const sd = -(1 + Math.max(0, Object.keys(SHOP_TYPES).indexOf(U.type)) + 0.8 * shopFr);
    const wood = b.style === 'haussmann' || b.style === 'townhouse' || b.style === 'brick';
    const doorL = U.door === 'L', yL = doorL ? 0 : bulk, yR = doorL ? bulk : 0;
    const gA = doorL ? uA + doorW : uA, gB = gA + (uB - uA) - doorW, wg = gB - gA, ph = yTop - bulk;
    // piers + header wall (flush with the facade)
    G.set(b.base, b.tint, NOFAC);
    G.facadeRect(F, u0, uA, 0, gh); G.facadeRect(F, uB, u1, 0, gh); G.facadeRect(F, uA, uB, yTop, gh);
    // reveals
    G.quad(P(F, uA, yL, 0), P(F, uA, yL, -dp), P(F, uA, yTop, -dp), P(F, uA, yTop, 0), [0, yL, dp, yL, dp, yTop, 0, yTop]);
    G.quad(P(F, uB, yR, -dp), P(F, uB, yR, 0), P(F, uB, yTop, 0), P(F, uB, yTop, -dp), [0, yR, dp, yR, dp, yTop, 0, yTop]);
    G.quad(P(F, uA, yTop, -dp), P(F, uB, yTop, -dp), P(F, uB, yTop, 0), P(F, uA, yTop, 0), [uA, 0, uB, 0, uB, dp, uA, dp]);
    if (!lobby) { // glazed-tile bulkhead under the window
      G.set(L.CERAMIC, U.tile, NOFAC);
      G.facadeRect(F, gA, gB, 0, bulk, -dp + 0.005, 1);
      G.quad(P(F, gA, bulk, 0), P(F, gB, bulk, 0), P(F, gB, bulk, -dp), P(F, gA, bulk, -dp), [gA, 0, gB, 0, gB, dp, gA, dp]);
    }
    // shop glass
    const np = Math.max(1, Math.ceil(wg / 2.3));
    for (let k = 0; k < np; k++) {
      const a = gA + (k * wg) / np, c = gA + ((k + 1) * wg) / np;
      Gg.set(0, [0.62, 0.7, 0.75], [ui * 5 + k, 0, c - a - 0.04, ph], sd - Math.min(k, 4) * 0.02);
      Gg.quad(P(F, a + 0.02, bulk, -dp), P(F, c - 0.02, bulk, -dp), P(F, c - 0.02, yTop, -dp), P(F, a + 0.02, yTop, -dp), [0, 0, 1, 0, 1, 1, 0, 1]);
    }
    // frames
    const fl = wood ? L.WOOD : L.METAL, ft = wood ? U.frame.map((x) => x * 2.6) : [1, 1, 1], fw = 0.06, fo = -dp + 0.03;
    G.set(fl, ft, NOFAC);
    for (let k = 0; k <= np; k++) { const uu = Math.min(gB - fw / 2, Math.max(gA + fw / 2, gA + (k * wg) / np)); G.facadeRect(F, uu - fw / 2, uu + fw / 2, bulk, yTop, fo); }
    G.facadeRect(F, gA, gB, bulk, bulk + fw * 1.5, fo); G.facadeRect(F, gA, gB, yTop - fw * 1.5, yTop, fo);
    if (!lobby && ph > 2.6) G.facadeRect(F, gA, gB, 2.3, 2.3 + fw, fo);
    // door
    const du0 = doorL ? uA : uB - doorW, du1 = du0 + doorW, dh = Math.min(lobby ? yTop - 0.4 : 2.3, yTop - 0.1);
    Gg.set(0, [0.6, 0.68, 0.72], [ui * 5 + 9, 0, doorW - 0.12, dh], sd);
    Gg.quad(P(F, du0 + 0.06, 0, -dp - 0.04), P(F, du1 - 0.06, 0, -dp - 0.04), P(F, du1 - 0.06, dh, -dp - 0.04), P(F, du0 + 0.06, dh, -dp - 0.04), [0, 0, 1, 0, 1, 1, 0, 1]);
    G.set(fl, ft, NOFAC);
    G.facadeRect(F, du0 + 0.02, du0 + 0.08, 0, dh + 0.07, -dp - 0.01); G.facadeRect(F, du1 - 0.08, du1 - 0.02, 0, dh + 0.07, -dp - 0.01);
    G.facadeRect(F, du0 + 0.02, du1 - 0.02, dh, dh + 0.07, -dp - 0.01);
    G.set(L.METAL, [3, 3, 3], NOFAC); frameBox(G, F, doorL ? du1 - 0.22 : du0 + 0.22, 1.0, -dp - 0.02, 0.04, 0.5, 0.06);
    G.set(b.base, b.tint, NOFAC); G.facadeRect(F, du0, du1, dh + 0.07, yTop, -dp + 0.01);
    if (lobby) { G.set(L.METAL, [1.2, 1.2, 1.25], NOFAC); frameBox(G, F, (uA + uB) / 2, yTop - 0.1, 0, uB - uA, 0.12, 1.3); }
    // fascia sign (glowing pseudo-lettering) and neon
    Gg.set(0, U.sign, [-1, 0, uB - uA, signH], sd);
    Gg.quad(P(F, uA, yS0, 0.04), P(F, uB, yS0, 0.04), P(F, uB, yS1, 0.04), P(F, uA, yS1, 0.04), [0, 0, 1, 0, 1, 1, 0, 1]);
    if (U.neon && !lobby && wg > 1.4) {
      const nu = doorL ? gB - 0.8 : gA + 0.3;
      Gg.set(0, U.neonCol, [-2, 0, 0.5, 0.22], sd);
      Gg.quad(P(F, nu, bulk + 1.35, -dp + 0.02), P(F, nu + 0.5, bulk + 1.35, -dp + 0.02), P(F, nu + 0.5, bulk + 1.57, -dp + 0.02), P(F, nu, bulk + 1.57, -dp + 0.02), [0, 0, 1, 0, 1, 1, 0, 1]);
    }
    // striped awning
    if (U.awning && !lobby) {
      const y0 = yTop - 0.02, y1 = yTop - 0.52, ext = 1.1, ua = uA - 0.15, ub = uB + 0.15, n = Math.max(2, Math.round((ub - ua) / 0.42)), st = (ub - ua) / n;
      for (let i = 0; i < n; i++) {
        const s0 = ua + i * st, s1 = s0 + st; G.set(L.PLASTER, U.awningCols[i & 1], NOFAC);
        G.quad(P(F, s0, y1, ext), P(F, s1, y1, ext), P(F, s1, y0, 0.04), P(F, s0, y0, 0.04), [s0, 0, s1, 0, s1, 1.2, s0, 1.2]);
        G.quad(P(F, s0, y1 - 0.22, ext), P(F, s1, y1 - 0.22, ext), P(F, s1, y1, ext), P(F, s0, y1, ext), [s0, 0, s1, 0, s1, 0.22, s0, 0.22]);
      }
      G.set(L.PLASTER, [0.35, 0.33, 0.3], NOFAC);
      G.quad(P(F, ua, y0, 0.04), P(F, ub, y0, 0.04), P(F, ub, y1, ext), P(F, ua, y1, ext), [ua, 0, ub, 0, ub, 1.2, ua, 1.2]);
    }
    void w;
  });
}

const GREEN = [0.2, 0.42, 0.12];
function windowBox(b, G, F, w, r) { // wooden box with a flowering border of blobs
  const u = (w.wl + w.wr) / 2, bw = w.ww * 0.95, y = w.wb - 0.02;
  G.set(L.WOOD, [1.3, 0.9, 0.7], NOFAC); frameBox(G, F, u, y - 0.1, 0, bw, 0.2, 0.2);
  const n = Math.max(3, Math.round(bw / 0.3));
  for (let i = 0; i < n; i++) {
    const c = P(F, u - bw / 2 + ((i + 0.5) * bw) / n, y + 0.1 + r() * 0.07, 0.1);
    G.set(L.PLASTER, r() < 0.4 ? GREEN : r.pick(b.flowerPalette), NOFAC); G.blob(c[0], c[1], c[2], 0.085 + r() * 0.04);
  }
}
function extras(b, G, F, row, ground, w, r) {
  if (ground) return;
  if (b.windowBoxes && F.side === 0 && row.idx <= 5 && w.ww > 0.8 && r() < 0.75) windowBox(b, G, F, w, r);
  else if (b.acUnits && r() < 0.14) { G.set(L.METAL, [2.6, 2.6, 2.7], NOFAC); frameBox(G, F, (w.wl + w.wr) / 2, w.wb - 0.3, 0, 0.62, 0.4, 0.32); }
}
function pilasters(b, G, F, t, nb, be) {
  const y0 = Math.max(t.y0, b.gh), y1 = t.y1 - (b.cornice ? 0.5 : 0.1);
  G.set(b.pilLayer, [1.08, 1.06, 1.03], NOFAC);
  for (let k = 0; k <= nb; k++) frameBox(G, F, Math.min(Math.max(k * be, 0.2), F.len - 0.2), (y0 + y1) / 2, 0, 0.4, y1 - y0, 0.13);
}
function bandCourses(b, G, F, rows) {
  G.set(b.bandLayer, [1.08, 1.06, 1.03], NOFAC);
  for (const row of rows) if (row.idx >= 2 && row.idx % 3 === 1) frameBox(G, F, F.len / 2, row.y0 + 0.08, 0, F.len, 0.26, 0.1);
}
function fireEscape(b, G, F, be, nb, rows) { // NYC-style zig-zag fire escape over two bays
  if (nb < 3) return;
  const kc = Math.min(b.feBay, nb - 2), u0 = kc * be + be * 0.12, u1 = (kc + 2) * be - be * 0.12, uc = (u0 + u1) / 2, dep = 0.95;
  const ys = rows.filter((rw) => rw.idx >= 2).map((rw) => rw.y0 + 0.82);
  G.set(L.METAL, [0.9, 0.9, 0.95], NOFAC);
  ys.forEach((y, i) => {
    frameBox(G, F, uc, y, 0, u1 - u0, 0.05, dep);
    frameBox(G, F, uc, y + 1.0, dep - 0.04, u1 - u0, 0.04, 0.04);
    const n = Math.max(3, Math.round((u1 - u0) / 0.32));
    for (let k = 0; k <= n; k++) frameBox(G, F, u0 + ((u1 - u0) * k) / n, y + 0.5, dep - 0.04, 0.02, 1.0, 0.02, true);
    for (const uu of [u0, u1]) for (let kk = 1; kk <= 3; kk++) { const c = P(F, uu, y + 0.5, (dep * kk) / 4); G.box(c[0], c[1], c[2], 0.02, 1.0, 0.02, BAR_SKIP); }
    if (i < ys.length - 1) {
      const a = i % 2 ? u1 - 0.3 : u0 + 0.3, c2 = i % 2 ? u0 + 0.3 : u1 - 0.3, y2 = ys[i + 1];
      G.quad(P(F, a, y, 0.25), P(F, a, y, 0.8), P(F, c2, y2, 0.8), P(F, c2, y2, 0.25), [0, 0, 1, 0, 1, 1, 0, 1]);
      G.quad(P(F, a, y, 0.8), P(F, a, y, 0.25), P(F, c2, y2, 0.25), P(F, c2, y2, 0.8), [0, 0, 1, 0, 1, 1, 0, 1]);
    }
  });
}
function roofExtras(b, G, t, y, r) { // green roof patch with shrubs/flowers, tilted solar panels
  const hw = t.w / 2 - 1.2, hd = t.d / 2 - 1.2; if (hw < 2 || hd < 2) return;
  if (b.roofGarden) {
    const z0 = t.oz - hd, z1 = t.oz - hd + hd, gy = y + 0.04;
    G.set(L.GRASS, [1, 1, 1], NOFAC);
    G.quad([t.ox - hw, gy, z1], [t.ox + hw, gy, z1], [t.ox + hw, gy, z0], [t.ox - hw, gy, z0], [-hw, -z1, hw, -z1, hw, -z0, -hw, -z0]);
    for (let i = 0; i < 9; i++) { G.set(L.PLASTER, i < 5 ? GREEN : r.pick(b.flowerPalette), NOFAC); G.blob(t.ox + r.range(-hw, hw), gy + 0.28, r.range(z0 + 0.3, z1 - 0.3), 0.3 + r() * 0.2); }
  }
  if (b.solar) {
    const rows = r.int(2, 3), cols = Math.min(r.int(3, 5), Math.floor((2 * hw) / 1.8)), x0 = t.ox - (cols * 1.8) / 2, zb = t.oz + hd - 0.5;
    G.set(L.METAL, [0.2, 0.45, 1.5], NOFAC);
    for (let i = 0; i < rows; i++) for (let j = 0; j < cols; j++) {
      const x = x0 + j * 1.8, zL = zb - i * 2.2, zH = zL - 1.3;
      G.quad([x, y + 0.35, zL], [x + 1.6, y + 0.35, zL], [x + 1.6, y + 0.9, zH], [x, y + 0.9, zH], [0, 0, 1.6, 0, 1.6, 1.3, 0, 1.3]);
    }
  }
}

function ornaments(b, G, F, row, ground, w, r) {
  if (ground) {
    if (b.style === 'brick' && b.awning && F.side === 0) { // fabric awning
      G.set(L.PLASTER, b.awning, NOFAC);
      const y = w.wt + 0.15, ext = 1.1;
      G.quad(P(F, w.wl - 0.15, y - 0.75, ext), P(F, w.wr + 0.15, y - 0.75, ext), P(F, w.wr + 0.15, y, 0.02), P(F, w.wl - 0.15, y, 0.02), [w.wl, 0, w.wr, 0, w.wr, 1.3, w.wl, 1.3]);
      G.quad(P(F, w.wl - 0.15, y - 1.0, ext), P(F, w.wr + 0.15, y - 1.0, ext), P(F, w.wr + 0.15, y - 0.75, ext), P(F, w.wl - 0.15, y - 0.75, ext), [w.wl, 0, w.wr, 0, w.wr, 0.25, w.wl, 0.25]);
    }
    return;
  }
  if (b.style === 'haussmann') {
    G.set(L.LIMESTONE, b.tint, NOFAC);
    frameBox(G, F, w.wl - 0.08, (w.wb + w.wt) / 2, 0, 0.16, w.wh, 0.06);
    frameBox(G, F, w.wr + 0.08, (w.wb + w.wt) / 2, 0, 0.16, w.wh, 0.06);
    frameBox(G, F, (w.wl + w.wr) / 2, w.wt + 0.12, 0, w.ww + 0.5, 0.24, 0.12);
    frameBox(G, F, (w.wl + w.wr) / 2, w.wb - 0.06, 0, w.ww + 0.3, 0.12, 0.12);
    if (row.idx !== 2 && r() < 0.5) balcony(b, G, F, w.wb, w.wl - 0.2, w.wr + 0.2, 0.0); // french balconette
  } else if (b.style === 'brick') {
    G.set(L.PRECAST, [1.05, 1.03, 1], NOFAC);
    frameBox(G, F, (w.wl + w.wr) / 2, w.wb - 0.05, 0, w.ww + 0.16, 0.1, 0.07);
    frameBox(G, F, (w.wl + w.wr) / 2, w.wt + 0.11, 0, w.ww + 0.2, 0.22, 0.02);
  } else if (b.style === 'townhouse') {
    G.set(L.WOOD, b.shutter, NOFAC);
    frameBox(G, F, w.wl - w.ww * 0.26, (w.wb + w.wt) / 2, 0.02, w.ww * 0.5, w.wh, 0.04);
    frameBox(G, F, w.wr + w.ww * 0.26, (w.wb + w.wt) / 2, 0.02, w.ww * 0.5, w.wh, 0.04);
    G.set(L.PLASTER, [1.05, 1.05, 1.05], NOFAC);
    frameBox(G, F, (w.wl + w.wr) / 2, w.wb - 0.05, 0, w.ww + 0.2, 0.1, 0.08);
  }
}

function balcony(b, G, F, y, u0, u1, depth) { // slab + wrought iron railing
  const len = u1 - u0, cu = (u0 + u1) / 2, dep = Math.max(depth, 0.25);
  G.set(L.LIMESTONE, b.tint, NOFAC); frameBox(G, F, cu, y - 0.09, 0, len, 0.18, dep);
  G.set(L.METAL, [1, 1, 1], NOFAC);
  frameBox(G, F, cu, y + 1.0, dep - 0.05, len, 0.05, 0.05); // top rail
  frameBox(G, F, cu, y + 0.12, dep - 0.05, len, 0.03, 0.03);
  const n = Math.max(2, Math.round(len / 0.22));
  for (let i = 0; i <= n; i++) frameBox(G, F, u0 + (len * i) / n, y + 0.5, dep - 0.04, 0.02, 1.0, 0.02, true);
  if (depth > 0) for (const uu of [u0 + 0.02, u1 - 0.02]) { // returns
    for (let k = 1; k < 4; k++) { const c = P(F, uu, y + 0.5, (dep * k) / 4); G.box(c[0], c[1], c[2], 0.02, 1.0, 0.02, ['py', 'ny']); }
  }
}

function curtainRow(b, G, Gg, F, row, nb, be, seed) {
  const rh = row.y1 - row.y0, spand = rh * (1 - WIN[3].wh);
  if (b.wall === L.METAL) G.set(L.METAL, [1.4, 1.45, 1.5], NOFAC); else G.set(b.wall, b.tint, NOFAC); // spandrel panel
  G.facadeRect(F, 0, F.len, row.y0, row.y0 + spand, -0.05);
  for (let k = 0; k < nb; k++) {
    const u0 = k * be, wl = u0 + be * 0.02, wr = u0 + be * 0.98, wb = row.y0 + spand, wt = row.y1;
    Gg.set(b.mirror, b.glassTint, [k, row.idx, wr - wl, wt - wb], seed);
    Gg.quad(P(F, wl, wb, -0.05), P(F, wr, wb, -0.05), P(F, wr, wt, -0.05), P(F, wl, wt, -0.05), [0, 0, 1, 0, 1, 1, 0, 1]);
  }
  // horizontal transom
  G.set(L.METAL, [1, 1, 1], NOFAC); frameBox(G, F, F.len / 2, row.y0 + spand, -0.05, F.len, 0.1, 0.12);
  for (let k = 0; k <= nb; k++) frameBox(G, F, Math.min(Math.max(k * be, 0.06), F.len - 0.06), (row.y0 + row.y1) / 2, -0.05, 0.12, rh, 0.22); // mullions
}

function flatRoof(b, G, t, ti, r) {
  const hw = t.w / 2, hd = t.d / 2, y = t.y1;
  G.set(b.roofLayer, [1, 1, 1], NOFAC);
  G.quad([t.ox - hw, y, t.oz + hd], [t.ox + hw, y, t.oz + hd], [t.ox + hw, y, t.oz - hd], [t.ox - hw, y, t.oz - hd], [-hw, -hd, hw, -hd, hw, hd, -hw, hd]);
  // parapet + coping
  const ph = b.style === 'tower' ? 1.4 : 1.0, th = 0.3, wl = b.style === 'tower' ? L.METAL : b.wall;
  G.set(wl, b.tint, NOFAC);
  G.box(t.ox, y + ph / 2, t.oz + hd - th / 2, t.w, ph, th, ['ny']);
  G.box(t.ox, y + ph / 2, t.oz - hd + th / 2, t.w, ph, th, ['ny']);
  G.box(t.ox + hw - th / 2, y + ph / 2, t.oz, th, ph, t.d - 2 * th, ['ny', 'pz', 'nz']);
  G.box(t.ox - hw + th / 2, y + ph / 2, t.oz, th, ph, t.d - 2 * th, ['ny', 'pz', 'nz']);
  G.set(L.PRECAST, [1.1, 1.1, 1.1], NOFAC);
  G.box(t.ox, y + ph + 0.05, t.oz + hd - th / 2, t.w + 0.1, 0.1, th + 0.1, ['ny']);
  G.box(t.ox, y + ph + 0.05, t.oz - hd + th / 2, t.w + 0.1, 0.1, th + 0.1, ['ny']);
  if (ti < b.tiers.length - 1) return;
  roofExtras(b, G, t, y, r);
  // rooftop equipment
  const ac = r.int(1, 3 + (b.style === 'office' ? 3 : 0));
  G.set(L.METAL, [3.2, 3.2, 3.2], NOFAC);
  for (let i = 0; i < ac; i++) {
    const sx = r.range(1.4, 2.6), sz = r.range(1.2, 2.2), sy = r.range(1.0, 1.8);
    G.box(t.ox + r.range(-hw + 2, hw - 2) * 0.8, y + sy / 2, t.oz + r.range(-hd + 2, hd - 2) * 0.8, sx, sy, sz, ['ny']);
  }
  if (b.style === 'brick') { // timber water tank on steel legs
    const cx = t.ox + r.range(-hw, hw) * 0.4, cz = t.oz + r.range(-hd, hd) * 0.4, rr = r.range(1.3, 1.9);
    G.set(L.METAL, [1, 1, 1], NOFAC);
    for (const [dx, dz] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) G.box(cx + dx * rr * 0.6, y + 1.1, cz + dz * rr * 0.6, 0.15, 2.2, 0.15);
    G.set(L.WOOD, [0.9, 0.85, 0.8], NOFAC); G.cylinder(cx, y + 2.2, cz, rr, 3.0, 12, false);
    G.set(L.ZINC, [0.7, 0.7, 0.7], NOFAC);
    const pts = []; for (let k = 11; k >= 0; k--) { const a = (k / 12) * Math.PI * 2; pts.push([cx + Math.cos(a) * rr * 1.05, y + 5.2, cz + Math.sin(a) * rr * 1.05]); }
    for (let k = 0; k < 12; k++) { const a = pts[k], c = pts[(k + 1) % 12]; G.poly([a, c, [cx, y + 6.0, cz]], (q) => [q[0] + q[2], q[1]]); }
  }
  if (b.style === 'office' || b.style === 'tower') { // mechanical penthouse
    const pw = t.w * r.range(0.3, 0.5), pd = t.d * r.range(0.3, 0.5), ph2 = r.range(3, 5);
    G.set(L.PRECAST, [0.9, 0.9, 0.92], NOFAC); G.box(t.ox, y + ph2 / 2, t.oz, pw, ph2, pd, ['ny']);
    G.set(L.METAL, [1, 1, 1], NOFAC);
    for (let i = 0; i < Math.round(pw / 1.2); i++) G.box(t.ox - pw / 2 + 0.6 + i * 1.2, y + ph2 / 2, t.oz + pd / 2 + 0.03, 0.08, ph2, 0.06);
    if (b.antenna) { G.cylinder(t.ox, y + ph2, t.oz, 0.35, 30, 8); G.cylinder(t.ox, y + ph2, t.oz, 0.9, 6, 8); }
  }
}

function mansard(b, G, Gg, r) {
  addRoofShape(b, G);
  const t = b.tiers[b.tiers.length - 1], H = t.y1, mh = b.roofH;
  // dormers on long sides, one per bay
  for (const F of sideFrames(t)) {
    if (F.side === 1 || F.side === 3) continue;
    const { nb, be } = bayGrid(F.len, b.bay), seed = b.seedF + F.side * 0.37;
    for (let k = 0; k < nb; k++) {
      if (r() < 0.15) continue;
      const cu = (k + 0.5) * be, dw = Math.min(1.3, be * 0.5), dh = mh * 0.72, y0 = H + 0.12;
      G.set(L.LIMESTONE, b.tint, NOFAC);
      frameBox(G, F, cu, y0 + dh / 2, -1.0, dw + 0.3, dh, 1.0);
      G.set(L.ZINC, [1, 1, 1], NOFAC); // small pitched cap
      const a = P(F, cu - dw / 2 - 0.25, y0 + dh, 0.05), c = P(F, cu + dw / 2 + 0.25, y0 + dh, 0.05), top = P(F, cu, y0 + dh + 0.5, 0.05);
      const a2 = P(F, cu - dw / 2 - 0.25, y0 + dh, -1.2), c2 = P(F, cu + dw / 2 + 0.25, y0 + dh, -1.2), top2 = P(F, cu, y0 + dh + 0.5, -1.2);
      G.quad(a, top, top2, a2, [0, 0, 0.8, 0, 0.8, 1.2, 0, 1.2]);
      G.quad(top, c, c2, top2, [0, 0, 0.8, 0, 0.8, 1.2, 0, 1.2]);
      G.poly([a, c, top], (q) => [q[0] + q[2], q[1]]);
      Gg.set(0, b.glassTint, [k, b.floors + 1, dw - 0.3, dh - 0.5], seed);
      Gg.quad(P(F, cu - dw / 2 + 0.15, y0 + 0.25, 0.005), P(F, cu + dw / 2 - 0.15, y0 + 0.25, 0.005), P(F, cu + dw / 2 - 0.15, y0 + dh - 0.25, 0.005), P(F, cu - dw / 2 + 0.15, y0 + dh - 0.25, 0.005), [0, 0, 1, 0, 1, 1, 0, 1]);
    }
  }
  chimneys(b, G, r, H + mh, 0);
}

function chimneys(b, G, r, y, hip) {
  const t = b.tiers[b.tiers.length - 1], n = r.int(2, 3);
  for (let i = 0; i < n; i++) {
    const x = t.ox + (i / (n - 1 || 1) - 0.5) * t.w * 0.6, z = t.oz + (hip ? 0 : r.range(-1, 1) * t.d * 0.15), h = r.range(1.4, 2.2);
    G.set(L.BRICK, [0.95, 0.9, 0.85], NOFAC); G.box(x, y + h / 2 - 0.5, z, 0.9, h + 1, 0.6, ['ny']);
    G.set(L.PRECAST, [1, 1, 1], NOFAC); G.box(x, y + h + 0.55, z, 1.05, 0.12, 0.75);
    G.set(L.CLAY, [1, 1, 1], NOFAC); G.cylinder(x - 0.2, y + h + 0.6, z, 0.11, 0.45, 6); G.cylinder(x + 0.2, y + h + 0.6, z, 0.11, 0.45, 6);
  }
}
