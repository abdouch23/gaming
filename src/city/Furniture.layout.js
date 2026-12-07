// Street-furniture placement derived from the shop plans of the generated buildings:
// cafe tables + chairs + parasols in front of cafes / restaurants / bakeries, flower pots and troughs at shop
// piers and doors, hanging flower baskets on lamps, benches and bins along the kerb.
import { mulberry32 } from '../core/rng.js';

const CURB_H = 0.15;

// `clear(x, z)` (optional): the layout's occupancy test; anything it rejects (carriageway, inside a building) is dropped
export function generateFurniture(buildings, trees, lamps, params, gy = () => CURB_H, clear = null) {
  const F = { chairs: [], tables: [], parasols: [], pots: [], troughs: [], benches: [], bins: [], baskets: [], bollards: [], signs: [] };
  const dens = params.furniture ?? 1;
  if (dens <= 0) return F;
  const rr = mulberry32((params.seed | 0) * 31 + 7);
  const free = (x, z, d) => !trees.some((o) => (o.x - x) ** 2 + (o.z - z) ** 2 < d * d) && !lamps.some((o) => (o.x - x) ** 2 + (o.z - z) ** 2 < 0.8 * 0.8);

  for (const b of buildings) {
    if (!b.shops || !b.shops.length) continue;
    const c = Math.cos(b.angle), s = Math.sin(b.angle), nb = Math.max(1, Math.round(b.w / b.bay)), be = b.w / nb;
    const toW = (lx, lz) => [b.cx + lx * c + lz * s, b.cz - lx * s + lz * c];
    const front = b.d / 2;
    for (const U of b.shops) {
      if (U.type === 'lobby') continue;
      const ua = U.k0 * be + 0.5, ub = U.k1 * be - 0.5, ww = ub - ua;
      if (U.seats && rr() < dens && ww > 1.3) {
        const nT = Math.min(3, Math.max(1, Math.floor(ww / 1.8)));
        for (let i = 0; i < nT; i++) {
          const u = ua + (ww * (i + 0.5)) / nT - b.w / 2, [x, z] = toW(u, front + 1.45);
          if (!free(x, z, 1.1)) continue;
          F.tables.push({ x, z, y: gy(x, z) });
          const spots = rr() < 0.55 ? [[-0.55, 0], [0.55, 0]] : [[-0.55, 0], [0.55, 0], [0, 0.55]];
          for (const [dx, dz] of spots) {
            const [cx, cz] = toW(u + dx, front + 1.45 + dz);
            F.chairs.push({ x: cx, z: cz, y: gy(cx, cz), ry: b.angle + Math.atan2(-dx, -dz) + (rr() - 0.5) * 0.25, v: Math.floor(rr() * 6) });
          }
          if (!U.awning && i % 2 === 0 && rr() < 0.7) F.parasols.push({ x, z, y: gy(x, z), v: Math.floor(rr() * 6) });
        }
      }
      if (U.flowers) {
        for (const u of [U.k0 * be, U.k1 * be]) {
          if (rr() > 0.75) continue;
          const [x, z] = toW(u - b.w / 2, front + 0.42);
          if (free(x, z, 0.5)) F.pots.push({ x, z, y: gy(x, z), v: Math.floor(rr() * 5), s: 0.9 + rr() * 0.3 });
        }
        if (U.flowers === 2 || U.type === 'florist') {
          for (const t of [0.3, 0.7]) { const [x, z] = toW(ua + ww * t - b.w / 2, front + 0.4); if (free(x, z, 0.8)) F.troughs.push({ x, z, y: gy(x, z), ry: b.angle, v: Math.floor(rr() * 5) }); }
        }
        if (U.type === 'florist') for (let i = 0; i < 4; i++) { const [x, z] = toW(ua + rr() * ww - b.w / 2, front + 0.9 + rr() * 0.4); if (free(x, z, 0.5)) F.pots.push({ x, z, y: gy(x, z), v: Math.floor(rr() * 5), s: 0.8 + rr() * 0.3 }); }
      }
    }
    // residential entrance: pots on both sides of the door
    if (b.doorBay >= 0 && nb >= 2 && !b.shops.some((U) => b.doorBay >= U.k0 && b.doorBay < U.k1) && rr() < 0.7) {
      const u = (b.doorBay + 0.5) * be - b.w / 2;
      for (const dx of [-0.85, 0.85]) { const [x, z] = toW(u + dx, front + 0.4); if (free(x, z, 0.5)) F.pots.push({ x, z, y: gy(x, z), v: Math.floor(rr() * 5), s: 1 }); }
    }
  }

  lamps.forEach((l, i) => {
    const out = [Math.sin(l.ry), Math.cos(l.ry)], tan = [Math.cos(l.ry), -Math.sin(l.ry)];
    if (rr() < 0.7 * dens) F.baskets.push({ x: l.x, z: l.z, y: l.y ?? CURB_H, ry: l.ry, v: i % 4 });
    if (i % 3 === 0 && rr() < 0.6 * dens) {
      const x = l.x - out[0] * 1.3 + tan[0] * 2.6, z = l.z - out[1] * 1.3 + tan[1] * 2.6;
      if (free(x, z, 1.6)) F.benches.push({ x, z, y: gy(x, z), ry: l.ry });
    }
    if (i % 3 === 1 && rr() < 0.7 * dens) {
      const x = l.x - out[0] * 0.5 - tan[0] * 1.3, z = l.z - out[1] * 0.5 - tan[1] * 1.3;
      if (free(x, z, 0.9)) F.bins.push({ x, z, y: gy(x, z), ry: l.ry });
    }
  });
  // bollards along the kerb of shopping blocks, chalkboard A-frames beside cafes
  const shopBlocks = new Set(buildings.filter((b) => b.shops && b.shops.length).map((b) => b.block).filter(Boolean));
  for (const bl of shopBlocks) {
    const pts = bl.inner;
    for (let i = 0; i < pts.length; i++) {
      const a = pts[i], c = pts[(i + 1) % pts.length], len = Math.hypot(c[0] - a[0], c[1] - a[1]);
      for (let t = 2.5; t < len - 1; t += 4.2) {
        const px = a[0] + ((c[0] - a[0]) * t) / len, pz = a[1] + ((c[1] - a[1]) * t) / len;
        const dx = bl.cx - px, dz = bl.cz - pz, dl = Math.hypot(dx, dz) || 1;
        const x = px + (dx / dl) * 0.45, z = pz + (dz / dl) * 0.45;
        if (rr() < 0.85 * dens && free(x, z, 0.7)) F.bollards.push({ x, z, y: gy(x, z) });
      }
    }
  }
  for (const b of buildings) {
    if (!b.shops) continue;
    const c = Math.cos(b.angle), s = Math.sin(b.angle), nb = Math.max(1, Math.round(b.w / b.bay)), be = b.w / nb;
    for (const U of b.shops) {
      if (!U.seats || rr() > 0.6 * dens) continue;
      const u = U.k1 * be - 0.9 - b.w / 2, lz = b.d / 2 + 0.75;
      const x = b.cx + u * c + lz * s, z = b.cz - u * s + lz * c;
      if (free(x, z, 0.6)) F.signs.push({ x, z, y: gy(x, z), ry: b.angle });
    }
  }
  if (clear) for (const k in F) F[k] = F[k].filter((t) => clear(t.x, t.z));
  return F;
}
