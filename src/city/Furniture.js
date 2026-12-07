// Street furniture mesh (cafe tables/chairs/parasols, flower pots and troughs, lamp baskets, benches, bins),
// merged into one static geometry that uses the shared city material.
import * as THREE from 'three';
import { GeoBuilder } from './GeoBuilder.js';
import { L } from '../materials/layers.js';

const CHAIR = [[0.62, 0.42, 0.26], [0.14, 0.2, 0.17], [0.7, 0.68, 0.62], [0.55, 0.16, 0.12], [0.18, 0.24, 0.4], [0.82, 0.75, 0.5]];
const PARASOL = [[0.75, 0.15, 0.12], [0.9, 0.85, 0.7], [0.15, 0.35, 0.22], [0.2, 0.3, 0.55], [0.88, 0.6, 0.15], [0.7, 0.7, 0.72]];
const BLOOM = [[0.9, 0.2, 0.25], [0.95, 0.85, 0.25], [0.95, 0.5, 0.75], [0.75, 0.45, 0.9], [0.97, 0.97, 0.95]];
const POT = [[0.72, 0.38, 0.24], [0.5, 0.5, 0.52], [0.25, 0.4, 0.45], [0.8, 0.78, 0.7]];
const LEAF = [0.2, 0.42, 0.16];

export function buildFurniture(layout) {
  const F = layout.furniture, G = new GeoBuilder(1 << 14), M = new THREE.Matrix4(), R = new THREE.Matrix4();
  const at = (x, y, z, ry = 0) => { G.baseConst = y; M.makeTranslation(x, y, z); if (ry) M.multiply(R.makeRotationY(ry)); G.setTransform(M); };
  const bloomCluster = (cx, cy, cz, rad, v, n = 5) => {
    G.set(L.GRASS, LEAF);
    G.blob(cx, cy, cz, rad);
    for (let i = 0; i < n; i++) {
      const a = i * 2.4 + v, d = rad * 0.55 * ((i % 3) / 2 + 0.3);
      G.set(L.PLASTER ?? L.GRASS, BLOOM[(v + i) % BLOOM.length]);
      G.blob(cx + Math.cos(a) * d, cy + rad * 0.55 + (i % 2) * 0.04, cz + Math.sin(a) * d, rad * 0.32);
    }
  };

  for (const t of F.tables) {
    at(t.x, t.y, t.z);
    G.set(L.METAL, [0.12, 0.13, 0.14]); G.cylinder(0, 0, 0, 0.04, 0.68, 6, false); G.cylinder(0, 0, 0, 0.22, 0.03, 8);
    G.set(L.WOOD, [0.78, 0.62, 0.42]); G.cylinder(0, 0.68, 0, 0.36, 0.04, 12);
  }
  for (const c of F.chairs) {
    at(c.x, c.y, c.z, c.ry);
    const col = CHAIR[c.v % CHAIR.length];
    G.set(L.WOOD, col);
    G.box(0, 0.44, 0, 0.4, 0.04, 0.4);
    G.box(0, 0.7, -0.19, 0.4, 0.28, 0.035);
    for (const [x, z] of [[-0.17, -0.17], [0.17, -0.17], [-0.17, 0.17], [0.17, 0.17]]) G.box(x, 0.21, z, 0.035, 0.42, 0.035);
  }
  for (const p of F.parasols) {
    at(p.x, p.y, p.z);
    G.set(L.METAL, [0.2, 0.2, 0.2]); G.cylinder(0, 0, 0, 0.03, 2.3, 6, false);
    const col = PARASOL[p.v % PARASOL.length];
    G.set(L.PLASTER, col);
    const seg = 8, r = 1.35, top = 2.55, rim = 2.2;
    for (let k = 0; k < seg; k++) {
      const a0 = (k / seg) * Math.PI * 2, a1 = ((k + 1) / seg) * Math.PI * 2;
      G.set(L.PLASTER, k % 2 ? col : col.map((x) => Math.min(1, x * 0.6 + 0.35)));
      G.poly([[0, top, 0], [Math.cos(a1) * r, rim, Math.sin(a1) * r], [Math.cos(a0) * r, rim, Math.sin(a0) * r]], (q) => [q[0], q[2]]);
    }
  }
  for (const p of F.pots) {
    const s = p.s ?? 1;
    at(p.x, p.y, p.z);
    G.set(L.CLAY, POT[p.v % POT.length]); G.cylinder(0, 0, 0, 0.2 * s, 0.34 * s, 8);
    bloomCluster(0, 0.4 * s, 0, 0.26 * s, p.v, 5);
  }
  for (const t of F.troughs) {
    at(t.x, t.y, t.z, t.ry);
    G.set(L.WOOD, [0.45, 0.3, 0.18]); G.box(0, 0.16, 0, 1.1, 0.32, 0.3);
    for (let i = -1; i <= 1; i++) bloomCluster(i * 0.36, 0.34, 0, 0.19, t.v + i + 1, 4);
  }
  for (const b of F.baskets) {
    // hung on the lamp arm: offset along the outward direction
    at(b.x, (b.y ?? 0.15) + 5.05, b.z, b.ry);
    G.set(L.METAL, [0.1, 0.1, 0.1]); G.box(0, 0, 0.18, 0.04, 0.04, 0.36);
    G.set(L.CLAY, POT[b.v % POT.length]); G.cylinder(0, -0.2, 0.42, 0.16, 0.16, 8);
    bloomCluster(0, -0.04, 0.42, 0.2, b.v, 5);
  }
  for (const b of F.benches) {
    at(b.x, b.y, b.z, b.ry);
    G.set(L.METAL, [0.1, 0.1, 0.12]);
    for (const x of [-0.75, 0.75]) G.box(x, 0.22, 0, 0.05, 0.44, 0.45);
    G.set(L.WOOD, [0.5, 0.34, 0.2]);
    for (let i = 0; i < 3; i++) G.box(0, 0.46, -0.15 + i * 0.15, 1.7, 0.04, 0.1);
    for (let i = 0; i < 3; i++) G.box(0, 0.62 + i * 0.12, -0.24, 1.7, 0.08, 0.03);
  }
  for (const b of F.bollards) {
    at(b.x, b.y, b.z);
    G.set(L.METAL, [0.1, 0.1, 0.11]); G.cylinder(0, 0, 0, 0.07, 0.8, 8);
    G.set(L.METAL, [0.7, 0.62, 0.3]); G.cylinder(0, 0.8, 0, 0.075, 0.04, 8);
  }
  for (const s of F.signs) {
    at(s.x, s.y, s.z, s.ry);
    G.set(L.WOOD, [0.12, 0.12, 0.12]);
    for (const k of [-1, 1]) {
      const a = k * 0.2, z = 0.05 * k;
      G.box(0, 0.45, z + a * 0.1, 0.55, 0.9, 0.03, ['px', 'nx']);
    }
    G.set(L.PLASTER, [0.93, 0.93, 0.9]); G.box(0, 0.62, 0.075, 0.4, 0.04, 0.01); G.box(0, 0.52, 0.075, 0.3, 0.025, 0.01); G.box(0, 0.44, 0.075, 0.34, 0.025, 0.01);
  }
  for (const b of F.bins) {
    at(b.x, b.y, b.z, b.ry);
    G.set(L.METAL, [0.16, 0.28, 0.2]); G.cylinder(0, 0, 0, 0.22, 0.85, 10);
    G.set(L.METAL, [0.08, 0.08, 0.08]); G.cylinder(0, 0.85, 0, 0.24, 0.05, 10);
  }
  return G.build();
}
