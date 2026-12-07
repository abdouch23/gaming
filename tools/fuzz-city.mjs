// City fuzzer: generates many layouts (presets, random and hostile parameters) and checks every invariant.
//   node tools/fuzz-city.mjs [count=120] [--seed=1] [--verbose] [--only=rule]
import * as THREE from 'three';
import { generateLayout, PRESETS } from '../src/city/CityLayout.js';
import { validateLayout, RULES } from '../src/city/Validator.js';
import { addHighway, addDeckStructure } from '../src/city/Deck.js';
import { addInterchanges } from '../src/city/Interchange.js';
import { buildGround } from '../src/city/Streets.js';
import { L as LAYERS } from '../src/materials/layers.js';

const args = process.argv.slice(2), N = +(args.find((a) => /^\d+$/.test(a)) || 120);
const opt = (k, d) => { const a = args.find((x) => x.startsWith('--' + k + '=')); return a ? a.split('=')[1] : d; };
const verbose = args.includes('--verbose'), only = opt('only', null);
let st = +opt('seed', 1) >>> 0;
const rnd = () => { st = (st + 0x6d2b79f5) >>> 0; let t = st; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
const R = (a, b) => a + (b - a) * rnd(), pick = (A) => A[Math.floor(rnd() * A.length)];

// column footprints, captured from the real deck builders through a recording geometry sink
export function collectPiers(Lay) {
  if (!Lay.highway) return [];
  const cols = []; let m = null;
  const G = { set() {}, quad() {}, tri() {}, setTransform(M) { m = M.clone(); }, identity() { m = null; },
    box(x, y, z, w, h, d) { if (h < 2 || !m) return; const v = new THREE.Vector3(x, 0, z).applyMatrix4(m); cols.push({ x: v.x, z: v.z, r: Math.max(w, d) / 2 }); } };
  addHighway(G, LAYERS, Lay.highway);
  addInterchanges(G, LAYERS, Lay, () => {}, () => {}, addDeckStructure);
  return cols;
}

function randomParams(i) {
  const type = pick(['grid', 'grid', 'radial', 'organic', 'organic']);
  const p = {
    seed: Math.floor(rnd() * 1e6), type, size: Math.round(R(3, 12)), blockSize: R(50, 130), blockAspect: R(0.5, 1.2),
    avenueW: R(12, 28), streetW: R(7, 18), avenueEvery: Math.round(R(1, 5)), sidewalk: R(2.5, 6), cornerR: R(0, 16),
    rotation: pick([0, 0, R(0, 90)]), jitter: pick([0, R(0, 0.4)]), curve: pick([0, R(0, 0.9)]),
    downtown: R(0, 0.7), towerDensity: R(0, 2), heightScale: R(0.6, 1.8), density: R(0.3, 1), parks: R(0, 0.25),
    trees: R(0, 2), cars: R(0, 1.5), lampSpacing: R(18, 40), terrain: pick([0, 1, R(0, 1.6)]), river: pick([0, 1]), highway: pick([0, 1, 1]), hills: pick([0, 0, 1, R(0, 1)]),
  };
  if (i % 9 === 0) Object.assign(p, pick([ // hostile corners of the parameter space
    { size: 1 }, { size: 2 }, { size: 16, blockSize: 60 }, { blockSize: 30 }, { blockSize: 200, blockAspect: 0.4 }, { avenueW: 40, streetW: 30, blockSize: 60 },
    { cornerR: 40 }, { sidewalk: 12 }, { jitter: 0.6, curve: 1.2 }, { terrain: 3, hills: 1 }, { hills: 3, terrain: 2, river: 1 }, { rotation: 37.3, jitter: 0.5 },
    { size: NaN }, { blockSize: -5 }, { avenueW: 'x', streetW: 0 }, { seed: 'abc', type: 'weird' }, { avenueEvery: 0, cornerR: -3, sidewalk: 0 }, { lampSpacing: 0, cars: 99, trees: 99 }, { size: 1e9 }, { jitter: 5, curve: 9 },
    { density: 0 }, { parks: 1 }, { styles: { haussmann: false, brick: false, office: false, tower: false, townhouse: false } }, { lampSpacing: 3 }, { size: 3, highway: 1, hills: 1 },
  ]));
  return p;
}

const cases = [];
cases.push(['default', {}]);
for (const k in PRESETS) for (const seed of [2026, 7, 99]) { const { label, ...pp } = PRESETS[k]; cases.push(['preset:' + k + '#' + seed, { ...pp, seed }]); }
for (let i = 0; cases.length < N; i++) cases.push(['fuzz' + i, randomParams(i)]);

const total = {}, worst = {}, removedAll = {}; let crashed = 0, clean = 0, slow = 0, repaired = 0, fellBack = 0; const t00 = performance.now();
for (const [name, p] of cases) {
  let rep, ms = 0;
  try { const t = performance.now(); const Lay = generateLayout(p); ms = performance.now() - t; rep = validateLayout(Lay, { piers: collectPiers(Lay) }); rep.removed = Lay.report.removed; rep.fallback = Lay.report.fallback; const P = buildGround(Lay).attributes.position.array; let bad = 0; for (let i = 0; i < P.length; i++) if (!Number.isFinite(P[i])) bad++; if (bad) { rep.counts.nan = (rep.counts.nan || 0) + bad; rep.ok = false; rep.issues.push({ rule: 'nan', msg: 'ground mesh has ' + bad + ' non-finite coordinates' }); } }
  catch (e) { crashed++; total.crash = (total.crash || 0) + 1; worst.crash ??= { name, p, n: 1, msg: String(e.stack || e).split('\n').slice(0, 4).join(' | ') }; console.log('CRASH', name, String(e.message).slice(0, 160)); continue; }
  if (ms > 4000) slow++;
  if (rep.fallback) { fellBack++; if (verbose) console.log('FALLBACK', name, rep.fallback); }
  if (Object.keys(rep.removed || {}).length) { repaired++; for (const k in rep.removed) { removedAll[k] = (removedAll[k] || 0) + rep.removed[k]; worst['fix:' + k] ??= { name, p }; } }
  for (const k in rep.counts) { total[k] = (total[k] || 0) + rep.counts[k]; if (!worst[k] || rep.counts[k] > worst[k].n) worst[k] = { name, p, n: rep.counts[k], msg: rep.issues.find((q) => q.rule === k)?.msg, at: rep.issues.find((q) => q.rule === k) }; }
  if (rep.ok) clean++;
  if (verbose || (only && rep.counts[only])) console.log(name, rep.ok ? 'ok' : 'ERR', (ms | 0) + 'ms', JSON.stringify(rep.counts), JSON.stringify(rep.stats));
}
console.log('\ncities', cases.length, '| clean', clean, '| crashed', crashed, '| needed repair', repaired, JSON.stringify(removedAll), '| fell back', fellBack, '| slow(>4s)', slow, '| ' + (((performance.now() - t00) / 1000) | 0) + 's');
const rows = Object.keys(total).sort((a, b) => (RULES[a] === 'W') - (RULES[b] === 'W') || total[b] - total[a]);
for (const k of rows) { const w = worst[k]; console.log((RULES[k] || 'E') + ' ' + k.padEnd(20), String(total[k]).padStart(6), ' worst', w.name, 'x' + w.n, '-', String(w.msg).slice(0, 90), w.at && Number.isFinite(w.at.x) ? '@' + w.at.x.toFixed(0) + ',' + w.at.z.toFixed(0) : ''); }
if (args.includes('--params')) { for (const k of rows) console.log(k, JSON.stringify(worst[k].p)); (await import('node:fs')).writeFileSync('/tmp/fz_worst.json', JSON.stringify(Object.fromEntries(Object.keys(worst).map((k) => [k, worst[k].p])))); }
process.exitCode = rows.some((k) => RULES[k] !== 'W') ? 1 : 0;
