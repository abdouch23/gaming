// Material layers of the shared texture arrays (one draw-call friendly material for the whole city).
// meters: real-world size of one texture tile; metal: metalness; anti: anti-tiling (unstructured surfaces only).
export const L = {
  BRICK: 0, LIMESTONE: 1, RUSTIC: 2, PLASTER: 3, PRECAST: 4, RUBBLE: 5, GRAVEL: 6, CLAY: 7,
  ZINC: 8, ASPHALT: 9, PAVERS: 10, CURB: 11, GRASS: 12, METAL: 13, WOOD: 14,
  HERRING: 15, COBBLE: 16, SLAB: 17, CONCRETE: 18, CERAMIC: 19, WALK: 20,
};

export const LAYER_DEFS = [
  { key: 'brick', name: 'طوب أحمر', meters: 2.4, metal: 0, anti: 0, pom: 0.014 },
  { key: 'limestone', name: 'حجر جيري', meters: 2.4, metal: 0, anti: 0, pom: 0.012 },
  { key: 'rustic', name: 'حجر خشن', meters: 2.4, metal: 0, anti: 0, pom: 0.035 },
  { key: 'plaster', name: 'جص', meters: 3.0, metal: 0, anti: 1, pom: 0.003 },
  { key: 'precast', name: 'خرسانة مسبقة', meters: 3.0, metal: 0, anti: 0, pom: 0.01 },
  { key: 'rubble', name: 'خرسانة مكسورة', meters: 2.0, metal: 0, anti: 1, pom: 0.05 },
  { key: 'gravel', name: 'سطح حصى', meters: 4.0, metal: 0, anti: 1, pom: 0.012 },
  { key: 'clay', name: 'قرميد', meters: 2.0, metal: 0, anti: 0, pom: 0.035 },
  { key: 'zinc', name: 'زنك', meters: 2.0, metal: 0.85, anti: 0, pom: 0.02 },
  { key: 'asphalt', name: 'أسفلت', meters: 4.0, metal: 0, anti: 1, pom: 0.005 },
  { key: 'pavers', name: 'بلاط رصيف', meters: 2.0, metal: 0, anti: 1, pom: 0.008 },
  { key: 'curb', name: 'جرانيت', meters: 1.0, metal: 0, anti: 0, pom: 0.004 },
  { key: 'grass', name: 'عشب', meters: 3.0, metal: 0, anti: 1, pom: 0.012 },
  { key: 'metal', name: 'معدن مطلي', meters: 1.0, metal: 0.7, anti: 0, pom: 0 },
  { key: 'wood', name: 'خشب', meters: 1.0, metal: 0, anti: 0, pom: 0.006 },
  { key: 'herringbone', name: 'طوب رصيف سمكة', meters: 2.0, metal: 0, anti: 1, pom: 0.012 },
  { key: 'cobble', name: 'حجارة مرصوفة', meters: 2.0, metal: 0, anti: 1, pom: 0.03 },
  { key: 'slab', name: 'بلاطات حجرية كبيرة', meters: 2.0, metal: 0, anti: 1, pom: 0.004 },
  { key: 'concrete', name: 'خرسانة مصبوبة بالألواح', meters: 3.0, metal: 0, anti: 0, pom: 0.008 },
  { key: 'ceramic', name: 'سيراميك واجهات', meters: 1.0, metal: 0, anti: 0, pom: 0.002 },
  { key: 'walk', name: 'رصيف خرساني', meters: 2.4, metal: 0, anti: 1, pom: 0.004 },
];

export const LAYER_COUNT = LAYER_DEFS.length;
