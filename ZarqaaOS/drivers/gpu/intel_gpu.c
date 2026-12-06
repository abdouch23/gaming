#include "intel_gpu.h"

#define GPU(id, gen, tenth, fam, family_text, model_text) \
    { (uint16_t)(id), (uint8_t)(gen), (uint8_t)(tenth), (fam), (family_text), (model_text) }

/* PCI IDs are kept explicit. Broad prefix guesses are unsafe because Intel
 * reuses device-ID ranges across different GT/platform generations. The
 * catalog includes common integrated GPU IDs published in Intel's legacy
 * GPU matrix plus later CPU-integrated Xe-LP/Xe-LPG/Xe2/Xe3 families. */
static const intel_gpu_identity_t intel_gpu_catalog[] = {
    /* Sandy Bridge — Gen6 */
    GPU(0x0102, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 2000"),
    GPU(0x0106, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 2000"),
    GPU(0x010A, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics P3000"),
    GPU(0x0112, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 3000"),
    GPU(0x0116, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 3000"),
    GPU(0x0122, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 3000"),
    GPU(0x0126, 6, 0, INTEL_GPU_FAMILY_SANDY_BRIDGE, "Sandy Bridge", "HD Graphics 3000"),

    /* Ivy Bridge — Gen7. The first native-3D target is 0162/0166. */
    GPU(0x0152, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics 2500"),
    GPU(0x0156, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics 2500"),
    GPU(0x015A, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics"),
    GPU(0x0162, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics 4000"),
    GPU(0x0166, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics 4000"),
    GPU(0x016A, 7, 0, INTEL_GPU_FAMILY_IVY_BRIDGE, "Ivy Bridge", "HD Graphics P4000"),

    /* Bay Trail — Gen7 */
    GPU(0x0F30, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),
    GPU(0x0F31, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),
    GPU(0x0F32, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),
    GPU(0x0F33, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),
    GPU(0x0155, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),
    GPU(0x0157, 7, 0, INTEL_GPU_FAMILY_BAY_TRAIL, "Bay Trail", "HD Graphics"),

    /* Haswell — Gen7 */
    GPU(0x0402, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0406, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x040A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x040B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x040E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0412, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4600"),
    GPU(0x0416, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4600"),
    GPU(0x041A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics P4600/P4700"),
    GPU(0x041B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x041E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4400"),
    GPU(0x0422, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0426, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x042A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x042B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x042E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A02, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A06, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A0A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A0B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A0E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A12, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A16, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4400"),
    GPU(0x0A1A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A1B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A1E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4200"),
    GPU(0x0A22, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A26, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 5000"),
    GPU(0x0A2A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A2B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0A2E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "Iris Graphics 5100"),
    GPU(0x0C02, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C06, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C0A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C0B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C0E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C12, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C16, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C1A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C1B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0C1E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D02, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D06, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D0A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D0B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D0E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D12, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics 4600"),
    GPU(0x0D16, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D1A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D1B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D1E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D22, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "Iris Pro Graphics 5200"),
    GPU(0x0D26, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "Iris Pro Graphics P5200"),
    GPU(0x0D2A, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D2B, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),
    GPU(0x0D2E, 7, 0, INTEL_GPU_FAMILY_HASWELL, "Haswell", "HD Graphics"),

    /* Broadwell / Cherryview — Gen8 */
    GPU(0x1602, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x1606, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x160A, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x160B, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x160D, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x160E, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x1612, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics 5600"),
    GPU(0x1616, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics 5500"),
    GPU(0x161A, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics P5700"),
    GPU(0x161B, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x161D, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x161E, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics 5300"),
    GPU(0x1622, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "Iris Pro Graphics 6200"),
    GPU(0x1626, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics 6000"),
    GPU(0x162A, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "Iris Pro Graphics P6300"),
    GPU(0x162B, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "Iris Graphics 6100"),
    GPU(0x162D, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x162E, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x1632, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x1636, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x163A, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x163B, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x163D, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x163E, 8, 0, INTEL_GPU_FAMILY_BROADWELL, "Broadwell", "HD Graphics"),
    GPU(0x22B0, 8, 0, INTEL_GPU_FAMILY_CHERRY_VIEW, "Cherryview", "HD Graphics"),
    GPU(0x22B1, 8, 0, INTEL_GPU_FAMILY_CHERRY_VIEW, "Cherryview", "HD Graphics"),
    GPU(0x22B2, 8, 0, INTEL_GPU_FAMILY_CHERRY_VIEW, "Cherryview", "HD Graphics"),
    GPU(0x22B3, 8, 0, INTEL_GPU_FAMILY_CHERRY_VIEW, "Cherryview", "HD Graphics"),

    /* Skylake and later Gen9 derivatives */
    GPU(0x1902, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 510"),
    GPU(0x1906, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 510"),
    GPU(0x190A, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x190B, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 510"),
    GPU(0x190E, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x1912, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 530"),
    GPU(0x1913, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x1915, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x1916, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 520"),
    GPU(0x1917, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x191A, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x191B, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 530"),
    GPU(0x191D, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics P530"),
    GPU(0x191E, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 515"),
    GPU(0x1921, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 520"),
    GPU(0x1923, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics 535"),
    GPU(0x1926, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Graphics 540"),
    GPU(0x1927, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Graphics 550"),
    GPU(0x192A, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "HD Graphics"),
    GPU(0x192B, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Graphics 555"),
    GPU(0x192D, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Pro Graphics P555"),
    GPU(0x1932, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Pro Graphics 580"),
    GPU(0x193A, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Pro Graphics P580"),
    GPU(0x193B, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Pro Graphics 580"),
    GPU(0x193D, 9, 0, INTEL_GPU_FAMILY_SKYLAKE, "Skylake", "Iris Pro Graphics P580"),
    GPU(0x5902, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 610"),
    GPU(0x5906, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 610"),
    GPU(0x5908, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x590A, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x590B, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 610"),
    GPU(0x590E, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x5912, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 630"),
    GPU(0x5913, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x5915, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x5916, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 620"),
    GPU(0x5917, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "UHD Graphics 620"),
    GPU(0x591A, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics P630"),
    GPU(0x591B, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 630"),
    GPU(0x591C, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "UHD Graphics 615"),
    GPU(0x591D, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics P630"),
    GPU(0x591E, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 615"),
    GPU(0x5921, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 620"),
    GPU(0x5923, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics 635"),
    GPU(0x5926, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "Iris Plus Graphics 640"),
    GPU(0x5927, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "Iris Plus Graphics 650"),
    GPU(0x593B, 9, 0, INTEL_GPU_FAMILY_KABY_LAKE, "Kaby Lake", "HD Graphics"),
    GPU(0x3184, 9, 0, INTEL_GPU_FAMILY_GEMINI_LAKE, "Gemini Lake", "UHD Graphics 605"),
    GPU(0x3185, 9, 0, INTEL_GPU_FAMILY_GEMINI_LAKE, "Gemini Lake", "UHD Graphics 600"),
    GPU(0x1A84, 9, 0, INTEL_GPU_FAMILY_APOLLO_LAKE, "Apollo Lake", "HD Graphics"),
    GPU(0x1A85, 9, 0, INTEL_GPU_FAMILY_APOLLO_LAKE, "Apollo Lake", "HD Graphics"),
    GPU(0x5A84, 9, 0, INTEL_GPU_FAMILY_APOLLO_LAKE, "Apollo Lake", "HD Graphics 505"),
    GPU(0x5A85, 9, 0, INTEL_GPU_FAMILY_APOLLO_LAKE, "Apollo Lake", "HD Graphics 500"),
    GPU(0x3E90, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x3E91, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x3E92, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x3E93, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x3E94, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),
    GPU(0x3E96, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),
    GPU(0x3E98, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x3E99, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x3E9A, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),
    GPU(0x3E9B, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x3E9C, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x3EA0, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 620"),
    GPU(0x3EA1, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x3EA2, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x3EA3, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x3EA4, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x3EA5, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "Iris Plus Graphics 655"),
    GPU(0x3EA6, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "Iris Plus Graphics 645"),
    GPU(0x3EA7, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "HD Graphics"),
    GPU(0x3EA8, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "Iris Plus Graphics 655"),
    GPU(0x3EA9, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 620"),
    GPU(0x9B21, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BA0, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BA2, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BA4, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BA5, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x9BA8, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 610"),
    GPU(0x9BC0, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BC2, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BC4, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics"),
    GPU(0x9BC5, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x9BC6, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),
    GPU(0x9BC8, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics 630"),
    GPU(0x9BE6, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),
    GPU(0x9BF6, 9, 0, INTEL_GPU_FAMILY_COFFEE_LAKE, "Coffee Lake", "UHD Graphics P630"),

    /* Ice Lake — Gen11 */
    GPU(0x8A50, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "UHD Graphics"),
    GPU(0x8A51, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A52, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A53, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A54, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A56, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "UHD Graphics"),
    GPU(0x8A57, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),
    GPU(0x8A58, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "UHD Graphics"),
    GPU(0x8A59, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),
    GPU(0x8A5A, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A5B, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),
    GPU(0x8A5C, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "Iris Plus Graphics"),
    GPU(0x8A5D, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),
    GPU(0x8A70, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),
    GPU(0x8A71, 11, 0, INTEL_GPU_FAMILY_ICE_LAKE, "Ice Lake", "HD Graphics"),

    /* Xe-LP CPU graphics: Tiger/Rocket/Alder/Raptor Lake — Gen12 */
    GPU(0x9A40, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A49, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A59, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A60, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A68, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A70, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x9A78, 12, 0, INTEL_GPU_FAMILY_TIGER_LAKE, "Tiger Lake", "Iris Xe / UHD Graphics"),
    GPU(0x4C8A, 12, 0, INTEL_GPU_FAMILY_ROCKET_LAKE, "Rocket Lake", "UHD Graphics"),
    GPU(0x4C8B, 12, 0, INTEL_GPU_FAMILY_ROCKET_LAKE, "Rocket Lake", "UHD Graphics"),
    GPU(0x4C90, 12, 0, INTEL_GPU_FAMILY_ROCKET_LAKE, "Rocket Lake", "UHD Graphics"),
    GPU(0x4680, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x4682, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x4688, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x468A, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x468B, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x4690, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x4693, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "UHD Graphics"),
    GPU(0x46A0, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46A1, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46A2, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46A3, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46A6, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46A8, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46AA, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x4626, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x4628, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x462A, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46B3, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46C3, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake", "Iris Xe / UHD Graphics"),
    GPU(0x46D0, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake-N", "UHD Graphics"),
    GPU(0x46D1, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake-N", "UHD Graphics"),
    GPU(0x46D2, 12, 0, INTEL_GPU_FAMILY_ALDER_LAKE, "Alder Lake-N", "UHD Graphics"),
    GPU(0xA780, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA782, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA788, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA78A, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA78B, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA7A0, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "Iris Xe / UHD Graphics"),
    GPU(0xA7A1, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "Iris Xe / UHD Graphics"),
    GPU(0xA7A8, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "Iris Xe / UHD Graphics"),
    GPU(0xA7A9, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "Iris Xe / UHD Graphics"),
    GPU(0xA720, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),
    GPU(0xA721, 12, 0, INTEL_GPU_FAMILY_RAPTOR_LAKE, "Raptor Lake", "UHD Graphics"),

    /* Xe-LPG — Gen12.7 */
    GPU(0x7D40, 12, 7, INTEL_GPU_FAMILY_METEOR_LAKE, "Meteor Lake", "Intel Arc Integrated Graphics"),
    GPU(0x7D45, 12, 7, INTEL_GPU_FAMILY_METEOR_LAKE, "Meteor Lake", "Intel Arc Integrated Graphics"),
    GPU(0x7D55, 12, 7, INTEL_GPU_FAMILY_METEOR_LAKE, "Meteor Lake", "Intel Arc Integrated Graphics"),
    GPU(0x7DD5, 12, 7, INTEL_GPU_FAMILY_METEOR_LAKE, "Meteor Lake", "Intel Arc Integrated Graphics"),
    GPU(0x7D41, 12, 7, INTEL_GPU_FAMILY_ARROW_LAKE, "Arrow Lake", "Intel Graphics"),
    GPU(0x7D51, 12, 7, INTEL_GPU_FAMILY_ARROW_LAKE, "Arrow Lake", "Intel Graphics"),
    GPU(0x7D67, 12, 7, INTEL_GPU_FAMILY_ARROW_LAKE, "Arrow Lake", "Intel Graphics"),
    GPU(0x7DD1, 12, 7, INTEL_GPU_FAMILY_ARROW_LAKE, "Arrow Lake", "Intel Graphics"),

    /* Xe2 / Xe3 CPU graphics — identification only until a matching kernel
     * backend, firmware loader and memory-management path are implemented. */
    GPU(0x64A0, 20, 0, INTEL_GPU_FAMILY_LUNAR_LAKE, "Lunar Lake", "Intel Arc Xe2 Graphics"),
    GPU(0x6420, 20, 0, INTEL_GPU_FAMILY_LUNAR_LAKE, "Lunar Lake", "Intel Arc Xe2 Graphics"),
    GPU(0x64B0, 20, 0, INTEL_GPU_FAMILY_LUNAR_LAKE, "Lunar Lake", "Intel Arc Xe2 Graphics"),
    GPU(0xB080, 30, 0, INTEL_GPU_FAMILY_PANTHER_LAKE, "Panther Lake", "Intel Arc Xe3 Graphics"),
    GPU(0xB081, 30, 0, INTEL_GPU_FAMILY_PANTHER_LAKE, "Panther Lake", "Intel Arc Xe3 Graphics"),
    GPU(0xB082, 30, 0, INTEL_GPU_FAMILY_PANTHER_LAKE, "Panther Lake", "Intel Arc Xe3 Graphics"),
    GPU(0xB083, 30, 0, INTEL_GPU_FAMILY_PANTHER_LAKE, "Panther Lake", "Intel Arc Xe3 Graphics"),

    /* Earlier Intel integrated graphics — inventory only. */
    GPU(0x0042, 5, 0, INTEL_GPU_FAMILY_IRON_LAKE, "Iron Lake", "Intel HD Graphics"),
    GPU(0x0046, 5, 0, INTEL_GPU_FAMILY_IRON_LAKE, "Iron Lake", "Intel HD Graphics"),
    GPU(0x2A42, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Cantiga", "Mobile Intel GM45 Graphics"),
    GPU(0x2E02, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel Integrated Graphics"),
    GPU(0x2E12, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel Q45/Q43 Graphics"),
    GPU(0x2E22, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel G45/G43 Graphics"),
    GPU(0x2E32, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel G41 Graphics"),
    GPU(0x2E42, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel B43 Graphics"),
    GPU(0x2E92, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Eagle Lake", "Intel B43 Graphics"),
    GPU(0x29A2, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Broadwater", "Intel 965G Graphics"),
    GPU(0x2982, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Bear Lake", "Intel 965G Graphics"),
    GPU(0x2992, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Broadwater", "Intel 965Q Graphics"),
    GPU(0x2972, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Lake Port", "Intel 946GZ Graphics"),
    GPU(0x2A02, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Crestline", "Intel 965GM Graphics"),
    GPU(0x2A12, 4, 0, INTEL_GPU_FAMILY_LEGACY_GEN4, "Crestline", "Intel 965GME/GLE Graphics"),
    GPU(0xA001, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Pineview", "Intel Atom D4xx/D5xx Graphics"),
    GPU(0xA011, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Pineview", "Intel Atom N4xx/N5xx Graphics"),
    GPU(0x29D2, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Bearlake", "Intel Q33 Graphics"),
    GPU(0x29C2, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Bearlake", "Intel G33 Graphics"),
    GPU(0x29B2, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Bearlake", "Intel Q35 Graphics"),
    GPU(0x27AE, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Calistoga", "Intel 945GME Graphics"),
    GPU(0x27A2, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Calistoga", "Intel 945GM Graphics"),
    GPU(0x2772, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Lake Port", "Intel 945G Graphics"),
    GPU(0x2592, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Alviso", "Intel 915GM Graphics"),
    GPU(0x258A, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Grantsdale", "Intel E7221G Graphics"),
    GPU(0x2582, 3, 0, INTEL_GPU_FAMILY_LEGACY_GEN3, "Grantsdale", "Intel 915G Graphics"),
    GPU(0x2572, 2, 0, INTEL_GPU_FAMILY_LEGACY_GEN2, "Springdale", "Intel 865G Graphics"),
    GPU(0x3582, 2, 0, INTEL_GPU_FAMILY_LEGACY_GEN2, "Montara", "Intel 852GM/855GM Graphics"),
    GPU(0x358E, 2, 0, INTEL_GPU_FAMILY_LEGACY_GEN2, "Montara", "Intel 852GM/855GM Graphics"),
    GPU(0x2562, 2, 0, INTEL_GPU_FAMILY_LEGACY_GEN2, "Brookdale", "Intel 845G Graphics"),
    GPU(0x3577, 2, 0, INTEL_GPU_FAMILY_LEGACY_GEN2, "Almador", "Intel 830M Graphics")
};

const intel_gpu_identity_t *intel_gpu_lookup(uint16_t device_id) {
    for (unsigned i = 0; i < sizeof(intel_gpu_catalog) / sizeof(intel_gpu_catalog[0]); ++i) {
        if (intel_gpu_catalog[i].device_id == device_id)
            return &intel_gpu_catalog[i];
    }
    return 0;
}

bool intel_gpu_legacy_blt_candidate(const intel_gpu_identity_t *identity) {
    return identity && identity->generation >= 6 && identity->generation <= 9;
}

const char *intel_gpu_family_name(intel_gpu_family_t family) {
    switch (family) {
        case INTEL_GPU_FAMILY_SANDY_BRIDGE: return "Sandy Bridge";
        case INTEL_GPU_FAMILY_IVY_BRIDGE: return "Ivy Bridge";
        case INTEL_GPU_FAMILY_BAY_TRAIL: return "Bay Trail";
        case INTEL_GPU_FAMILY_HASWELL: return "Haswell";
        case INTEL_GPU_FAMILY_BROADWELL: return "Broadwell";
        case INTEL_GPU_FAMILY_CHERRY_VIEW: return "Cherryview";
        case INTEL_GPU_FAMILY_SKYLAKE: return "Skylake";
        case INTEL_GPU_FAMILY_KABY_LAKE: return "Kaby Lake";
        case INTEL_GPU_FAMILY_APOLLO_LAKE: return "Apollo Lake";
        case INTEL_GPU_FAMILY_GEMINI_LAKE: return "Gemini Lake";
        case INTEL_GPU_FAMILY_COFFEE_LAKE: return "Coffee Lake";
        case INTEL_GPU_FAMILY_ICE_LAKE: return "Ice Lake";
        case INTEL_GPU_FAMILY_TIGER_LAKE: return "Tiger Lake";
        case INTEL_GPU_FAMILY_ROCKET_LAKE: return "Rocket Lake";
        case INTEL_GPU_FAMILY_ALDER_LAKE: return "Alder Lake";
        case INTEL_GPU_FAMILY_RAPTOR_LAKE: return "Raptor Lake";
        case INTEL_GPU_FAMILY_METEOR_LAKE: return "Meteor Lake";
        case INTEL_GPU_FAMILY_ARROW_LAKE: return "Arrow Lake";
        case INTEL_GPU_FAMILY_LUNAR_LAKE: return "Lunar Lake";
        case INTEL_GPU_FAMILY_PANTHER_LAKE: return "Panther Lake";
        case INTEL_GPU_FAMILY_IRON_LAKE: return "Iron Lake";
        default: return "Unknown / legacy Intel graphics";
    }
}
