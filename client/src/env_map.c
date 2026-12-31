// Krunker v10.0.3 getEnvMap and its PMREM for GLB environment reflections (client/include/env_map.h).
#include <gl.h>
#include <client.h>
#include <env_map.h>
#include <sky.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define ENV_ROWS 128   // the canvas height (deob-10.0.3.js:231135): one table row per canvas row
#define ENV_LEVELS 9   // PMREMGenerator._lodMeshes for a 64 px cube: lodMax 6 - LOD_MIN 4 + 1 + 6 (deob:70799)
#define ENV_GGX_SAMPLES 256 // the GGX filter's GGX_SAMPLES (deob:70877)

#define PROBE_FACE_SIZE 512
#define PROBE_EQ_W 1024
#define PROBE_EQ_H 512
#define PROBE_MIP_LEVELS 9

static unsigned int g_env_texture;   // ENV_LEVELS x ENV_ROWS RGBA16F, linear radiance (unit BASIC_SCENE_ENV_TEXTURE_UNIT)
static unsigned int g_probe_texture; // 1024 x 512 mipmapped RGBA16F equirect probe captured from the 3D scene
static unsigned int g_dfg_texture;   // 16 x 16 RG16F DFG_LUT (unit BASIC_SCENE_ENV_DFG_TEXTURE_UNIT)
static int g_env_is_equirect;        // 1 when g_probe_texture is active and bound as scene_env_map
static char g_env_key[128];           // getEnvMap's cache key: top + mid + fog hex (deob:231126); rtSky: sky_physical_key()
static char g_dome_colors[3][8];     // skyDomeCols as "#rrggbb"
static int g_dome_count;

// three r18x's DFG_LUT (deob-10.0.3.js:69405): 16 x 16 RG half floats, u = roughness, v = dotNV
static const uint16_t env_dfg_lut[512] = {
    12469, 15057, 12620, 14925, 13266, 14620, 13807, 14376, 14323, 13990, 14545, 13625, 14713, 13328, 14840, 12882,
    14931, 12528, 14996, 12233, 15039, 11829, 15066, 11525, 15080, 11295, 15085, 10976, 15082, 10705, 15073, 10495,
    13880, 14564, 13898, 14542, 13977, 14430, 14158, 14124, 14393, 13732, 14556, 13410, 14702, 12996, 14814, 12596,
    14891, 12291, 14937, 11834, 14957, 11489, 14958, 11194, 14943, 10803, 14921, 10506, 14893, 10278, 14858, 9960,
    14484, 14039, 14487, 14025, 14499, 13941, 14524, 13740, 14574, 13468, 14654, 13106, 14743, 12678, 14818, 12344,
    14867, 11893, 14889, 11509, 14893, 11180, 14881, 10751, 14852, 10428, 14812, 10128, 14765, 9754, 14712, 9466,
    14764, 13480, 14764, 13475, 14766, 13440, 14766, 13347, 14769, 13070, 14786, 12713, 14816, 12387, 14844, 11957,
    14860, 11549, 14868, 11215, 14855, 10751, 14825, 10403, 14782, 10044, 14729, 9651, 14666, 9352, 14599, 9029,
    14967, 12835, 14966, 12831, 14963, 12804, 14954, 12723, 14936, 12564, 14917, 12347, 14900, 11958, 14886, 11569,
    14878, 11247, 14859, 10765, 14828, 10401, 14784, 10011, 14727, 9600, 14660, 9289, 14586, 8893, 14508, 8533,
    15111, 12234, 15110, 12234, 15104, 12216, 15092, 12156, 15067, 12010, 15028, 11776, 14981, 11500, 14942, 11205,
    14902, 10752, 14861, 10393, 14812, 9991, 14752, 9570, 14682, 9252, 14603, 8808, 14519, 8445, 14431, 8145,
    15209, 11449, 15208, 11451, 15202, 11451, 15190, 11438, 15163, 11384, 15117, 11274, 15055, 10979, 14994, 10648,
    14932, 10343, 14871, 9936, 14803, 9532, 14729, 9218, 14645, 8742, 14556, 8381, 14461, 8020, 14365, 7603,
    15273, 10603, 15272, 10607, 15267, 10619, 15256, 10631, 15231, 10614, 15182, 10535, 15118, 10389, 15042, 10167,
    14963, 9787, 14883, 9447, 14800, 9115, 14710, 8665, 14615, 8318, 14514, 7911, 14411, 7507, 14279, 7198,
    15314, 9675, 15313, 9683, 15309, 9712, 15298, 9759, 15277, 9797, 15229, 9773, 15166, 9668, 15084, 9487,
    14995, 9274, 14898, 8910, 14800, 8539, 14697, 8234, 14590, 7790, 14479, 7409, 14367, 7067, 14178, 6621,
    15337, 8619, 15337, 8631, 15333, 8677, 15325, 8769, 15305, 8871, 15264, 8940, 15202, 8909, 15119, 8775,
    15022, 8565, 14916, 8328, 14804, 8009, 14688, 7614, 14569, 7287, 14448, 6888, 14321, 6483, 14088, 6171,
    15350, 7402, 15350, 7419, 15347, 7480, 15340, 7613, 15322, 7804, 15287, 7973, 15229, 8057, 15148, 8012,
    15046, 7846, 14933, 7611, 14810, 7357, 14682, 7069, 14552, 6656, 14421, 6316, 14251, 5948, 14007, 5528,
    15356, 5942, 15356, 5977, 15353, 6119, 15348, 6294, 15332, 6551, 15302, 6824, 15249, 7044, 15171, 7122,
    15070, 7050, 14949, 6861, 14818, 6611, 14679, 6349, 14538, 6067, 14398, 5651, 14189, 5311, 13935, 4958,
    15359, 4123, 15359, 4153, 15356, 4296, 15353, 4646, 15338, 5160, 15311, 5508, 15263, 5829, 15188, 6042,
    15088, 6094, 14966, 6001, 14826, 5796, 14678, 5543, 14527, 5287, 14377, 4985, 14133, 4586, 13869, 4257,
    15360, 1563, 15360, 1642, 15358, 2076, 15354, 2636, 15341, 3350, 15317, 4019, 15273, 4429, 15203, 4732,
    15105, 4911, 14981, 4932, 14836, 4818, 14679, 4621, 14517, 4386, 14359, 4156, 14083, 3795, 13808, 3437,
    15360, 122, 15360, 137, 15358, 285, 15355, 636, 15344, 1274, 15322, 2177, 15281, 2765, 15215, 3223,
    15120, 3451, 14995, 3569, 14846, 3567, 14681, 3466, 14511, 3305, 14344, 3121, 14037, 2800, 13753, 2467,
    15360, 0, 15360, 1, 15359, 21, 15355, 89, 15346, 253, 15325, 479, 15287, 796, 15225, 1148,
    15133, 1492, 15008, 1749, 14856, 1882, 14685, 1886, 14506, 1783, 14324, 1608, 13996, 1398, 13702, 1183,
};

typedef struct { float r, g, b; } EnvRgb; // THREE.Color channels 0..1 (ColorManagement is off: raw sRGB values)
static EnvRgb g_env_rough_up;             // the roughest level towards +y (env_map_sky_up), valid while g_env_texture is
static float g_env_sky_sh[9][3];          // L2 SH for the non-probe sky PMREM table (zonal packed in [0..2]: a + y*(b + y*c))
static int g_env_sky_sh_valid;            // 1 = zonal (sky_ambient_sh[0..2])
static float g_env_sh[9][3];              // L2 SH for the active scene env (sky or equirect probe)
static int g_env_sh_valid;                // 0 = invalid, 1 = zonal [0..2], 2 = full L2 [0..8]
static unsigned int g_env_sh_gen = 1;

static void env_sh_finalize(float sh[9][3], const float sum_w) {
    if (sum_w <= 1e-6f) {
        memset(sh, 0, sizeof(float) * 9 * 3);
        return;
    }
    // K_k^2 * (4*pi / sum_w): integrates f(d) * Y_k(d) dOmega and folds Y_k's constant back in so
    // the shader only evaluates the Y-up polynomial terms (zero constants or trig per pixel).
    static const float K2[9] = {
        0.07957747f, // 1 / (4*pi)
        0.23873241f, // 3 / (4*pi)
        0.23873241f, // 3 / (4*pi)
        0.23873241f, // 3 / (4*pi)
        1.19366207f, // 15 / (4*pi)
        1.19366207f, // 15 / (4*pi)
        0.09947184f, // 5 / (16*pi)
        1.19366207f, // 15 / (4*pi)
        0.29841552f, // 15 / (16*pi)
    };
    const float norm = (float) (4.0 * M_PI) / sum_w;
    for (int k = 0; k < 9; k++) {
        const float s = K2[k] * norm;
        sh[k][0] *= s;
        sh[k][1] *= s;
        sh[k][2] *= s;
    }
}

static void env_sh_project_zonal(const EnvRgb rows[ENV_ROWS], float sh[9][3]) {
    memset(sh, 0, sizeof(float) * 9 * 3);
    float sum_w = 0.0f;
    for (int j = 0; j < ENV_ROWS; j++) {
        const float elev = (((float) j + 0.5f) / (float) ENV_ROWS - 0.5f) * (float) M_PI;
        const float y = sinf(elev);
        const float w = cosf(elev);
        sh[0][0] += rows[j].r * w;
        sh[0][1] += rows[j].g * w;
        sh[0][2] += rows[j].b * w;
        const float wy = w * y;
        sh[1][0] += rows[j].r * wy;
        sh[1][1] += rows[j].g * wy;
        sh[1][2] += rows[j].b * wy;
        const float w2 = w * (3.0f * y * y - 1.0f);
        sh[6][0] += rows[j].r * w2;
        sh[6][1] += rows[j].g * w2;
        sh[6][2] += rows[j].b * w2;
        sum_w += w;
    }
    env_sh_finalize(sh, sum_w);
    // Pack the azimuthally symmetric L2 polynomial into Horner form in sh[0..2]:
    // (sh[0] - sh[6]) + y * (sh[1] + y * (3 * sh[6])) so the shader executes 2 vec3 FMAs.
    for (int c = 0; c < 3; c++) {
        const float c0 = sh[0][c];
        const float c1 = sh[1][c];
        const float c6 = sh[6][c];
        sh[0][c] = c0 - c6;
        sh[1][c] = c1;
        sh[2][c] = 3.0f * c6;
        sh[6][c] = 0.0f;
    }
}

static void env_sh_project_equirect(const float *pixels, const int w, const int h, float sh[9][3]) {
    memset(sh, 0, sizeof(float) * 9 * 3);
    float sum_w = 0.0f;
    for (int y = 0; y < h; y++) {
        const float v = ((float) y + 0.5f) / (float) h;
        const float elev = (v - 0.5f) * (float) M_PI;
        const float ce = cosf(elev), se = sinf(elev);
        for (int x = 0; x < w; x++) {
            const float u = ((float) x + 0.5f) / (float) w;
            const float azim = (u - 0.5f) * 2.0f * (float) M_PI;
            const float dx = ce * cosf(azim);
            const float dy = se;
            const float dz = ce * sinf(azim);
            const float *p = pixels + ((size_t) y * (size_t) w + (size_t) x) * 4;
            const float basis[9] = {
                1.0f, dy, dz, dx,
                dx * dy, dy * dz, 3.0f * dy * dy - 1.0f, dx * dz, dx * dx - dz * dz,
            };
            for (int k = 0; k < 9; k++) {
                const float bw = basis[k] * ce;
                sh[k][0] += p[0] * bw;
                sh[k][1] += p[1] * bw;
                sh[k][2] += p[2] * bw;
            }
            sum_w += ce;
        }
    }
    env_sh_finalize(sh, sum_w);
}

// new THREE.Color("#hex") with ColorManagement off (no sRGB conversion, deob:34566); an unparsable colour stays white
static EnvRgb env_color(const char *hex) {
    vec4 c = {1.0f, 1.0f, 1.0f, 1.0f};
    if (hex && hex[0]) parse_hex_color(hex, &c);
    return (EnvRgb) {c.x, c.y, c.z};
}

static EnvRgb env_lerp(const EnvRgb a, const EnvRgb b, const float t) { // Color.lerp
    return (EnvRgb) {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static int env_byte(const float v) { // Color.getHex: round(clamp(c * 255, 0, 255))
    const float c = roundf(v * 255.0f);
    return c < 0.0f ? 0 : c > 255.0f ? 255 : (int) c;
}

static void env_hex(const EnvRgb c, char out[8]) {
    snprintf(out, 8, "#%02x%02x%02x", env_byte(c.r), env_byte(c.g), env_byte(c.b));
}

// getEnvMap's tint (deob:231137-231141): Color(c).lerp(#8c9098, 0.55).lerp(#ffffff, w), as 8-bit sRGB
static EnvRgb env_tint(const char *hex, const float w) {
    EnvRgb c = env_lerp(env_color(hex), env_color("#8c9098"), 0.55f);
    c = env_lerp(c, (EnvRgb) {1.0f, 1.0f, 1.0f}, w);
    char rounded[8];
    env_hex(c, rounded);
    return env_color(rounded);
}

static float env_srgb_decode(const float c) { // the SRGBColorSpace texture's hardware decode (SRGB8_ALPHA8, deob:93001)
    return c <= 0.04045f ? c * 0.0773993808f : powf(c * 0.9478672986f + 0.0521327014f, 2.4f);
}

// The 128 canvas rows of the 0..1 vertical gradient, decoded to linear, bottom (nadir) row first: the
// equirect v = asin(y) / PI + 0.5 runs up the image (CanvasTexture flipY), so table row j is canvas row 127 - j.
static void env_paint(const char *top, const char *mid, const char *fog, EnvRgb rows[ENV_ROWS]) {
    const float offsets[5] = {0.0f, 0.42f, 0.5f, 0.56f, 1.0f};
    EnvRgb stops[5];
    stops[0] = env_tint(top, 0.35f);
    stops[1] = env_tint(mid, 0.25f);
    stops[2] = env_tint(fog, 0.55f);
    stops[3] = env_tint(fog, 0.1f);
    const EnvRgb fog_color = env_color(fog);
    char dark[8];
    env_hex((EnvRgb) {fog_color.r * 0.25f, fog_color.g * 0.25f, fog_color.b * 0.25f}, dark); // multiplyScalar(0.25)
    stops[4] = env_color(dark);

    for (int y = 0; y < ENV_ROWS; y++) {
        const float t = ((float) y + 0.5f) / (float) ENV_ROWS; // createLinearGradient(0, 0, 0, 128) at the pixel centre
        int s = 0;
        while (s < 3 && t > offsets[s + 1]) s++;
        const float f = (t - offsets[s]) / (offsets[s + 1] - offsets[s]);
        const EnvRgb c = env_lerp(stops[s], stops[s + 1], f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f);
        // the canvas stores 8-bit sRGB (gradient dithering not modelled), decoded when sampled
        rows[ENV_ROWS - 1 - y] = (EnvRgb) {
            env_srgb_decode((float) env_byte(c.r) / 255.0f),
            env_srgb_decode((float) env_byte(c.g) / 255.0f),
            env_srgb_decode((float) env_byte(c.b) / 255.0f),
        };
    }
}

// A level's radiance towards elevation `y` (the direction's y): the rows linearly interpolated (bilinear filtering)
static EnvRgb env_level_at(const EnvRgb rows[ENV_ROWS], float y) {
    y = y < -1.0f ? -1.0f : y > 1.0f ? 1.0f : y;
    float row = (asinf(y) / (float) M_PI + 0.5f) * (float) ENV_ROWS - 0.5f;
    if (row < 0.0f) row = 0.0f;
    if (row > (float) (ENV_ROWS - 1)) row = (float) (ENV_ROWS - 1);
    const int i = (int) row;
    const int j = i + 1 < ENV_ROWS ? i + 1 : i;
    return env_lerp(rows[i], rows[j], row - (float) i);
}

static float env_radical_inverse(uint32_t bits) { // the Hammersley sequence's van der Corput radical inverse (deob:70532-70547)
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return (float) bits * 2.3283064365386963e-10f;
}

// PMREMGenerator._applyGGXFilter (deob:70984-71011) with the ggx filter node (deob:70565-70601) for one level:
// out = sum(prev(L) * NdotL) / sum(NdotL) over GGX_SAMPLES importance samples of GGX (alpha = roughness^2,
// V = N), roughness = sqrt(r_i^2 - r_{i-1}^2) * (r_i * 1.25), r_i = i / (levels - 1).
static void env_ggx_level(const EnvRgb prev[ENV_ROWS], EnvRgb out[ENV_ROWS], const float roughness) {
    if (roughness < 0.001f) {
        memcpy(out, prev, sizeof(EnvRgb) * ENV_ROWS);
        return;
    }
    const float alpha = roughness * roughness;
    for (int j = 0; j < ENV_ROWS; j++) {
        const float e = (((float) j + 0.5f) / (float) ENV_ROWS - 0.5f) * (float) M_PI; // the row's elevation
        const vec3 n = {cosf(e), sinf(e), 0.0f};
        // up = |N.z| < 0.999 ? (0, 0, 1) : (1, 0, 0); tangent = normalize(cross(up, N)); bitangent = cross(N, tangent)
        const vec3 t = {-n.y, n.x, 0.0f};
        const vec3 b = {n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x};
        EnvRgb sum = {0.0f, 0.0f, 0.0f};
        float weight = 0.0f;
        for (int s = 0; s < ENV_GGX_SAMPLES; s++) {
            const float u = (float) s / (float) ENV_GGX_SAMPLES, v = env_radical_inverse((uint32_t) s);
            // the GGX VNDF sample with V = (0, 0, 1) (deob:70548-70563)
            const float r = sqrtf(u), phi = 2.0f * 3.14159265359f * v;
            const float t1 = r * cosf(phi), t2 = r * sinf(phi);
            const float hz = sqrtf(fmaxf(0.0f, 1.0f - t1 * t1 - t2 * t2));
            float hx = alpha * t1, hy = alpha * t2;
            const float hl = sqrtf(hx * hx + hy * hy + hz * hz);
            hx /= hl;
            hy /= hl;
            const float hzn = hz / hl;
            vec3 h = {t.x * hx + b.x * hy + n.x * hzn, t.y * hx + b.y * hy + n.y * hzn, t.z * hx + b.z * hy + n.z * hzn};
            const float h_len = sqrtf(h.x * h.x + h.y * h.y + h.z * h.z);
            h = (vec3) {h.x / h_len, h.y / h_len, h.z / h_len};
            const float nh = n.x * h.x + n.y * h.y + n.z * h.z;
            vec3 l = {h.x * 2.0f * nh - n.x, h.y * 2.0f * nh - n.y, h.z * 2.0f * nh - n.z};
            const float l_len = sqrtf(l.x * l.x + l.y * l.y + l.z * l.z);
            l = (vec3) {l.x / l_len, l.y / l_len, l.z / l_len};
            const float nl = fmaxf(n.x * l.x + n.y * l.y + n.z * l.z, 0.0f);
            if (nl <= 0.0f) continue;
            const EnvRgb c = env_level_at(prev, l.y);
            sum.r += c.r * nl;
            sum.g += c.g * nl;
            sum.b += c.b * nl;
            weight += nl;
        }
        out[j] = weight > 0.0f ? (EnvRgb) {sum.r / weight, sum.g / weight, sum.b / weight} : prev[j];
    }
}

static void env_ensure_dfg(void) {
    if (g_dfg_texture) return;
    glActiveTexture(GL_TEXTURE0 + BASIC_SCENE_ENV_DFG_TEXTURE_UNIT);
    glGenTextures(1, &g_dfg_texture);
    glBindTexture(GL_TEXTURE_2D, g_dfg_texture);
    // DataTexture(data, 16, 16, RGFormat, HalfFloatType), Linear filters, clamped (deob:69410-69417)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 16, 16, 0, GL_RG, GL_HALF_FLOAT, env_dfg_lut);
    glActiveTexture(GL_TEXTURE0);
}

static void env_upload(const EnvRgb levels[ENV_LEVELS][ENV_ROWS]) {
    static float pixels[ENV_ROWS][ENV_LEVELS][4];
    for (int j = 0; j < ENV_ROWS; j++) {
        for (int i = 0; i < ENV_LEVELS; i++) {
            pixels[j][i][0] = levels[i][j].r;
            pixels[j][i][1] = levels[i][j].g;
            pixels[j][i][2] = levels[i][j].b;
            pixels[j][i][3] = 1.0f;
        }
    }
    // a unit of its own: unit 0's binding is tracked in g_active_texture
    glActiveTexture(GL_TEXTURE0 + BASIC_SCENE_ENV_TEXTURE_UNIT);
    if (!g_env_texture) {
        glGenTextures(1, &g_env_texture);
        glBindTexture(GL_TEXTURE_2D, g_env_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glBindTexture(GL_TEXTURE_2D, g_env_texture);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, ENV_LEVELS, ENV_ROWS, 0, GL_RGBA, GL_FLOAT, pixels);
    glActiveTexture(GL_TEXTURE0);
    env_ensure_dfg();
}

void env_map_note_sky_dome(const char *const *colors, const int count) {
    g_dome_count = 0;
    for (int i = 0; colors && i < count && i < 3; i++) {
        if (!colors[i] || !colors[i][0]) continue;
        snprintf(g_dome_colors[g_dome_count++], sizeof(g_dome_colors[0]), "%s", colors[i]);
    }
}

// Box Office physical sky (rtSky, sky_physical.c): level 0 is getEnvMap's own rows (env_paint: the v10 tints the
// sky ambient and the GLB env reflections are tuned for) modulated per elevation by how the physical sky differs
// from the authored gradient there (rt_sky.glsl psky_base averaged over the azimuth vs psky_authored): its
// luminance ratio (the sun's glow, clamped 0.5..2) and half its hue shift, so the lighting takes the drawn sky's
// tint without changing Krunker's exposure.
static float env_lum(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

static void env_paint_physical(const char *top, const char *mid, const char *fog, EnvRgb rows[ENV_ROWS]) {
    env_paint(top, mid, fog, rows);
    for (int j = 0; j < ENV_ROWS; j++) {
        const float y = sinf((((float) j + 0.5f) / (float) ENV_ROWS - 0.5f) * (float) M_PI), r = sqrtf(fmaxf(0.0f, 1.0f - y * y));
        float p[3] = {0.0f, 0.0f, 0.0f}, a[3];
        for (int k = 0; k < 32; k++) {
            const float t = (float) k * (float) (2.0 * M_PI / 32.0);
            const float d[3] = {r * cosf(t), y, r * sinf(t)};
            float c[3];
            sky_physical_base(d, c);
            for (int i = 0; i < 3; i++) p[i] += c[i] / 32.0f;
        }
        const float d0[3] = {r, y, 0.0f};
        sky_physical_authored(d0, a);
        const float lp = env_lum(p), la = env_lum(a);
        float ratio = la > 1e-4f ? lp / la : 1.0f;
        ratio = ratio < 0.5f ? 0.5f : ratio > 2.0f ? 2.0f : ratio;
        float shift[3];
        for (int i = 0; i < 3; i++) {
            const float cp = lp > 1e-4f ? p[i] / lp : 1.0f, ca = la > 1e-4f ? a[i] / la : 1.0f;
            float h = ca > 1e-3f ? cp / ca : 1.0f;
            h = h < 0.5f ? 0.5f : h > 2.0f ? 2.0f : h;
            shift[i] = ratio * (1.0f + (h - 1.0f) * 0.5f);
        }
        rows[j].r *= shift[0];
        rows[j].g *= shift[1];
        rows[j].b *= shift[2];
    }
}

static int g_env_last_has_fog; // the last env_map_update argument (env_map_refresh rebuilds with it)
static vec4 g_env_last_fog;

void env_map_update(const vec4 *fog_color) {
    g_env_last_has_fog = fog_color != NULL;
    if (fog_color) g_env_last_fog = *fog_color;
    // var fog = scene && scene.fog ? "#" + scene.fog.color.getHexString() : "#8899aa"
    char fog[8] = "#8899aa";
    if (fog_color) env_hex((EnvRgb) {fog_color->x, fog_color->y, fog_color->z}, fog);
    // top = cols[1] || cols[0] || fog, mid = cols[0] || fog (deob:231124-231125)
    const char *top = g_dome_count > 1 ? g_dome_colors[1] : g_dome_count ? g_dome_colors[0] : fog;
    const char *mid = g_dome_count ? g_dome_colors[0] : fog;
    char key[sizeof(g_env_key)];
    const int physical = sky_physical_active();
    if (physical) snprintf(key, sizeof(key), "%s", sky_physical_key());
    else snprintf(key, sizeof(key), "%s%s%s", top, mid, fog);
    if (g_env_texture && !strcmp(key, g_env_key)) return;

    static EnvRgb levels[ENV_LEVELS][ENV_ROWS];
    if (physical) env_paint_physical(top, mid, fog, levels[0]);
    else env_paint(top, mid, fog, levels[0]);
    for (int i = 1; i < ENV_LEVELS; i++) {
        const float r = (float) i / (float) (ENV_LEVELS - 1), r_prev = (float) (i - 1) / (float) (ENV_LEVELS - 1);
        env_ggx_level(levels[i - 1], levels[i], sqrtf(r * r - r_prev * r_prev) * (r * 1.25f));
    }
    env_upload(levels);
    g_env_rough_up = env_level_at(levels[ENV_LEVELS - 1], 1.0f);
    env_sh_project_zonal(levels[ENV_LEVELS - 1], g_env_sky_sh);
    g_env_sky_sh_valid = 1;
    snprintf(g_env_key, sizeof(g_env_key), "%s", key);
    if (!g_env_is_equirect) {
        memcpy(g_env_sh, g_env_sky_sh, sizeof(g_env_sh));
        g_env_sh_valid = 1;
        g_env_sh_gen++;
        basic_material_set_scene_env(g_env_texture, g_dfg_texture);
    }
}

void env_map_refresh(void) {
    if (!g_env_texture) return; // no map loaded yet: map_environment.c builds it
    const int physical = sky_physical_active();
    if (physical ? !strcmp(sky_physical_key(), g_env_key) : g_env_key[0] != 'P') return;
    env_map_update(g_env_last_has_fog ? &g_env_last_fog : NULL);
}

int env_map_sky_up(float rgb[3]) {
    if (!g_env_texture && !g_probe_texture) return 0;
    rgb[0] = g_env_rough_up.r;
    rgb[1] = g_env_rough_up.g;
    rgb[2] = g_env_rough_up.b;
    return 1;
}

int env_map_has_dome(void) {
    return g_dome_count > 0;
}

int env_map_ambient_sh(float sh[9][3]) {
    if (!g_env_sh_valid) return 0;
    memcpy(sh, g_env_sh, sizeof(g_env_sh));
    return g_env_sh_valid;
}

unsigned int env_map_sh_gen(void) {
    return g_env_sh_gen;
}

int env_map_is_equirect(void) {
    return g_env_is_equirect && g_probe_texture != 0;
}

static void probe_sample_bilinear(const unsigned char *face, const int size, float nx, float ny, float out[3]) {
    float fx = (nx * 0.5f + 0.5f) * (float) size - 0.5f;
    float fy = (ny * 0.5f + 0.5f) * (float) size - 0.5f;
    if (fx < 0.0f) fx = 0.0f;
    if (fy < 0.0f) fy = 0.0f;
    if (fx > (float) (size - 1)) fx = (float) (size - 1);
    if (fy > (float) (size - 1)) fy = (float) (size - 1);
    const int x0 = (int) fx, y0 = (int) fy;
    const int x1 = x0 + 1 < size ? x0 + 1 : x0;
    const int y1 = y0 + 1 < size ? y0 + 1 : y0;
    const float tx = fx - (float) x0, ty = fy - (float) y0;
    const unsigned char *p00 = face + (y0 * size + x0) * 4;
    const unsigned char *p10 = face + (y0 * size + x1) * 4;
    const unsigned char *p01 = face + (y1 * size + x0) * 4;
    const unsigned char *p11 = face + (y1 * size + x1) * 4;
    const float inv255 = 1.0f / 255.0f;
    for (int c = 0; c < 3; c++) {
        const float a = (float) p00[c] + ((float) p10[c] - (float) p00[c]) * tx;
        const float b = (float) p01[c] + ((float) p11[c] - (float) p01[c]) * tx;
        out[c] = (a + (b - a) * ty) * inv255;
    }
}

static void probe_sample_bilinear_f(const float *face, const int size, float nx, float ny, float out[3]) {
    float fx = (nx * 0.5f + 0.5f) * (float) size - 0.5f;
    float fy = (ny * 0.5f + 0.5f) * (float) size - 0.5f;
    if (fx < 0.0f) fx = 0.0f;
    if (fy < 0.0f) fy = 0.0f;
    if (fx > (float) (size - 1)) fx = (float) (size - 1);
    if (fy > (float) (size - 1)) fy = (float) (size - 1);
    const int x0 = (int) fx, y0 = (int) fy;
    const int x1 = x0 + 1 < size ? x0 + 1 : x0;
    const int y1 = y0 + 1 < size ? y0 + 1 : y0;
    const float tx = fx - (float) x0, ty = fy - (float) y0;
    const float *p00 = face + (y0 * size + x0) * 4;
    const float *p10 = face + (y0 * size + x1) * 4;
    const float *p01 = face + (y1 * size + x0) * 4;
    const float *p11 = face + (y1 * size + x1) * 4;
    for (int c = 0; c < 3; c++) {
        const float v00 = isfinite(p00[c]) && p00[c] > 0.0f ? (p00[c] > 65504.0f ? 65504.0f : p00[c]) : 0.0f;
        const float v10 = isfinite(p10[c]) && p10[c] > 0.0f ? (p10[c] > 65504.0f ? 65504.0f : p10[c]) : 0.0f;
        const float v01 = isfinite(p01[c]) && p01[c] > 0.0f ? (p01[c] > 65504.0f ? 65504.0f : p01[c]) : 0.0f;
        const float v11 = isfinite(p11[c]) && p11[c] > 0.0f ? (p11[c] > 65504.0f ? 65504.0f : p11[c]) : 0.0f;
        const float a = v00 + (v10 - v00) * tx;
        const float b = v01 + (v11 - v01) * tx;
        out[c] = a + (b - a) * ty;
    }
}

static void probe_sample_cube(const unsigned char *faces, const int size, const float dx, const float dy, const float dz, float out[3]) {
    const float ax = fabsf(dx), ay = fabsf(dy), az = fabsf(dz);
    const size_t stride = (size_t) size * (size_t) size * 4;
    int face = 5;
    float nx = 0.0f, ny = 0.0f;
    // Matches camera.c rotate_x(-rx) * rotate_y(-ry) * rotate_z(-rz) for each face rotation in k_face_rot.
    if (ax >= ay && ax >= az) {
        if (dx >= 0.0f) { face = 0; nx = dz / ax;  ny = dy / ax; }
        else            { face = 1; nx = -dz / ax; ny = dy / ax; }
    } else if (ay >= az) {
        if (dy >= 0.0f) { face = 2; nx = dx / ay;  ny = dz / ay; }
        else            { face = 3; nx = dx / ay;  ny = -dz / ay; }
    } else {
        if (dz >= 0.0f) { face = 4; nx = -dx / az; ny = dy / az; }
        else            { face = 5; nx = dx / az;  ny = dy / az; }
    }
    probe_sample_bilinear(faces + (size_t) face * stride, size, nx, ny, out);
}

static void probe_sample_cube_f(const float *faces, const int size, const float dx, const float dy, const float dz, float out[3]) {
    const float ax = fabsf(dx), ay = fabsf(dy), az = fabsf(dz);
    const size_t stride = (size_t) size * (size_t) size * 4;
    int face = 5;
    float nx = 0.0f, ny = 0.0f;
    // Matches camera.c rotate_x(-rx) * rotate_y(-ry) * rotate_z(-rz) for each face rotation in k_face_rot.
    if (ax >= ay && ax >= az) {
        if (dx >= 0.0f) { face = 0; nx = dz / ax;  ny = dy / ax; }
        else            { face = 1; nx = -dz / ax; ny = dy / ax; }
    } else if (ay >= az) {
        if (dy >= 0.0f) { face = 2; nx = dx / ay;  ny = dz / ay; }
        else            { face = 3; nx = dx / ay;  ny = -dz / ay; }
    } else {
        if (dz >= 0.0f) { face = 4; nx = -dx / az; ny = dy / az; }
        else            { face = 5; nx = dx / az;  ny = dy / az; }
    }
    probe_sample_bilinear_f(faces + (size_t) face * stride, size, nx, ny, out);
}

int env_map_capture_probe(const Scene *scene, const vec3 pos) {
    if (!scene || scene->mesh_count == 0) return 0;

    int prev_vp[4] = {0, 0, 1, 1};
    int prev_draw_fbo = 0, prev_read_fbo = 0;
    glGetIntegerv(GL_VIEWPORT, prev_vp);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_draw_fbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo);
    while (glGetError() != GL_NO_ERROR) {}

    unsigned int fbo = 0, color_tex = 0, depth_rb = 0;
    int use_hdr = 1;
    glGenTextures(1, &color_tex);
    glBindTexture(GL_TEXTURE_2D, color_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Prefer RGBA16F so emissive highlights > 1.0 stay intact in the reflection probe.
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, PROBE_FACE_SIZE, PROBE_FACE_SIZE, 0, GL_RGBA, GL_HALF_FLOAT, NULL);

    glGenRenderbuffers(1, &depth_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, PROBE_FACE_SIZE, PROBE_FACE_SIZE);

    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_rb);

    if (glGetError() != GL_NO_ERROR || glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        while (glGetError() != GL_NO_ERROR) {}
        use_hdr = 0;
        glBindTexture(GL_TEXTURE_2D, color_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PROBE_FACE_SIZE, PROBE_FACE_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex, 0);
    }

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, (unsigned int) prev_draw_fbo);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        g_active_texture = 0;
        glDeleteFramebuffers(1, &fbo);
        glDeleteRenderbuffers(1, &depth_rb);
        glDeleteTextures(1, &color_tex);
        return 0;
    }

    const size_t face_pixels = (size_t) PROBE_FACE_SIZE * (size_t) PROBE_FACE_SIZE * 4;
    const size_t face_bytes = use_hdr ? face_pixels * sizeof(float) : face_pixels;
    float *faces_f = use_hdr ? malloc(face_bytes * 6) : NULL;
    unsigned char *faces_u8 = !use_hdr ? malloc(face_bytes * 6) : NULL;
    float *mip_a = malloc((size_t) PROBE_EQ_W * (size_t) PROBE_EQ_H * 4 * sizeof(float));
    // mip_b only ever holds level 1 (half res) and smaller downsampled mips.
    float *mip_b = malloc((size_t) (PROBE_EQ_W / 2) * (size_t) (PROBE_EQ_H / 2) * 4 * sizeof(float));
    if ((!faces_f && !faces_u8) || !mip_a || !mip_b) {
        free(faces_f);
        free(faces_u8);
        free(mip_a);
        free(mip_b);
        glBindFramebuffer(GL_FRAMEBUFFER, (unsigned int) prev_draw_fbo);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        g_active_texture = 0;
        glDeleteFramebuffers(1, &fbo);
        glDeleteRenderbuffers(1, &depth_rb);
        glDeleteTextures(1, &color_tex);
        return 0;
    }

    const unsigned int prev_env = g_env_is_equirect && g_probe_texture ? g_probe_texture : g_env_texture;
    const int prev_equirect = g_env_is_equirect;
    // Bind the non-probe sky/ambient PMREM (g_env_texture) during capture so metallic/PBR interior
    // surfaces stay properly lit in the captured cubemap without sampling g_probe_texture itself.
    env_ensure_dfg();
    basic_material_set_scene_env(g_env_texture, g_env_texture ? g_dfg_texture : 0);
    g_env_is_equirect = 0;

    static const vec3 k_face_rot[6] = {
        { 0.0f,                -(float) M_PI * 0.5f, 0.0f }, // +X
        { 0.0f,                 (float) M_PI * 0.5f, 0.0f }, // -X
        { (float) M_PI * 0.5f,  0.0f,                0.0f }, // +Y
        { -(float) M_PI * 0.5f, 0.0f,                0.0f }, // -Y
        { 0.0f,                 (float) M_PI,        0.0f }, // +Z
        { 0.0f,                 0.0f,                0.0f }, // -Z
    };

    glBindTexture(GL_TEXTURE_2D, 0);
    g_active_texture = 0;
    glViewport(0, 0, PROBE_FACE_SIZE, PROBE_FACE_SIZE);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    scene_set_frustum_culling(0);

    float prev_jx = 0.0f, prev_jy = 0.0f;
    camera_get_jitter(&prev_jx, &prev_jy);
    camera_set_jitter(0.0f, 0.0f);

    for (int f = 0; f < 6; f++) {
        Camera cam;
        memset(&cam, 0, sizeof(cam));
        cam.position = pos;
        cam.rotation = k_face_rot[f];
        cam.fov = (float) M_PI * 0.5f;
        cam.zoom = 1.0f;
        cam.aspect_override = 1.0f;
        cam.near = 0.5f;
        cam.far = 600.0f;
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        scene_render(scene, &cam);
        if (use_hdr) {
            glReadPixels(0, 0, PROBE_FACE_SIZE, PROBE_FACE_SIZE, GL_RGBA, GL_FLOAT, faces_f + (size_t) f * face_pixels);
            if (f == 0 && glGetError() != GL_NO_ERROR) {
                // Float readback unsupported on this context; re-render into RGBA8 fallback.
                while (glGetError() != GL_NO_ERROR) {}
                use_hdr = 0;
                free(faces_f);
                faces_f = NULL;
                faces_u8 = malloc(face_pixels * 6);
                if (!faces_u8) {
                    camera_set_jitter(prev_jx, prev_jy);
                    scene_set_frustum_culling(1);
                    free(mip_a);
                    free(mip_b);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, (unsigned int) prev_read_fbo);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (unsigned int) prev_draw_fbo);
                    glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
                    glBindRenderbuffer(GL_RENDERBUFFER, 0);
                    glDeleteFramebuffers(1, &fbo);
                    glDeleteRenderbuffers(1, &depth_rb);
                    glDeleteTextures(1, &color_tex);
                    g_env_is_equirect = prev_equirect;
                    basic_material_set_scene_env(prev_env, g_dfg_texture);
                    return 0;
                }
                glBindTexture(GL_TEXTURE_2D, color_tex);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, PROBE_FACE_SIZE, PROBE_FACE_SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex, 0);
                glBindTexture(GL_TEXTURE_2D, 0);
                g_active_texture = 0;
                f = -1;
                continue;
            }
        } else {
            glReadPixels(0, 0, PROBE_FACE_SIZE, PROBE_FACE_SIZE, GL_RGBA, GL_UNSIGNED_BYTE, faces_u8 + (size_t) f * face_pixels);
        }
    }

    camera_set_jitter(prev_jx, prev_jy);

    scene_set_frustum_culling(1);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (unsigned int) prev_read_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (unsigned int) prev_draw_fbo);
    glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &depth_rb);
    glDeleteTextures(1, &color_tex);

    // Project the 6 cube faces into a 1024x512 equirectangular level 0 map.
    float avg_up[3] = {0.0f, 0.0f, 0.0f};
    int avg_up_n = 0;
    for (int y = 0; y < PROBE_EQ_H; y++) {
        const float v = ((float) y + 0.5f) / (float) PROBE_EQ_H;
        const float elev = (v - 0.5f) * (float) M_PI;
        const float ce = cosf(elev), se = sinf(elev);
        for (int x = 0; x < PROBE_EQ_W; x++) {
            const float u = ((float) x + 0.5f) / (float) PROBE_EQ_W;
            const float azim = (u - 0.5f) * 2.0f * (float) M_PI;
            const float dx = ce * cosf(azim);
            const float dy = se;
            const float dz = ce * sinf(azim);
            float rgb[3];
            if (use_hdr) probe_sample_cube_f(faces_f, PROBE_FACE_SIZE, dx, dy, dz, rgb);
            else probe_sample_cube(faces_u8, PROBE_FACE_SIZE, dx, dy, dz, rgb);
            float *dst = mip_a + ((size_t) y * PROBE_EQ_W + (size_t) x) * 4;
            dst[0] = rgb[0];
            dst[1] = rgb[1];
            dst[2] = rgb[2];
            dst[3] = 1.0f;
            if (dy > 0.5f) {
                avg_up[0] += rgb[0];
                avg_up[1] += rgb[1];
                avg_up[2] += rgb[2];
                avg_up_n++;
            }
        }
    }
    free(faces_f);
    free(faces_u8);

    glActiveTexture(GL_TEXTURE0 + BASIC_SCENE_ENV_TEXTURE_UNIT);
    if (!g_probe_texture) glGenTextures(1, &g_probe_texture);
    glBindTexture(GL_TEXTURE_2D, g_probe_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, PROBE_MIP_LEVELS - 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    int mw = PROBE_EQ_W, mh = PROBE_EQ_H;
    float *src_mip = mip_a;
    float *dst_mip = mip_b;
    float probe_sh[9][3];
    int probe_sh_valid = 0;
    for (int level = 0; level < PROBE_MIP_LEVELS; level++) {
        glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA16F, mw, mh, 0, GL_RGBA, GL_FLOAT, src_mip);
        if (level == 6) {
            env_sh_project_equirect(src_mip, mw, mh, probe_sh);
            probe_sh_valid = 1;
        }
        if (level + 1 >= PROBE_MIP_LEVELS) break;
        const int nw = mw > 1 ? mw / 2 : 1;
        const int nh = mh > 1 ? mh / 2 : 1;
        for (int y = 0; y < nh; y++) {
            const int sy0 = y * 2 < mh ? y * 2 : mh - 1;
            const int sy1 = sy0 + 1 < mh ? sy0 + 1 : sy0;
            for (int x = 0; x < nw; x++) {
                const int sx0 = (x * 2) % mw;
                const int sx1 = (sx0 + 1) % mw;
                const float *p00 = src_mip + ((size_t) sy0 * (size_t) mw + (size_t) sx0) * 4;
                const float *p10 = src_mip + ((size_t) sy0 * (size_t) mw + (size_t) sx1) * 4;
                const float *p01 = src_mip + ((size_t) sy1 * (size_t) mw + (size_t) sx0) * 4;
                const float *p11 = src_mip + ((size_t) sy1 * (size_t) mw + (size_t) sx1) * 4;
                float *o = dst_mip + ((size_t) y * (size_t) nw + (size_t) x) * 4;
                o[0] = 0.25f * (p00[0] + p10[0] + p01[0] + p11[0]);
                o[1] = 0.25f * (p00[1] + p10[1] + p01[1] + p11[1]);
                o[2] = 0.25f * (p00[2] + p10[2] + p01[2] + p11[2]);
                o[3] = 1.0f;
            }
        }
        float *tmp = src_mip;
        src_mip = dst_mip;
        dst_mip = tmp;
        mw = nw;
        mh = nh;
    }

    free(mip_a);
    free(mip_b);
    glActiveTexture(GL_TEXTURE0);
    g_active_texture = 0;

    if (glGetError() != GL_NO_ERROR) {
        if (g_probe_texture) {
            glDeleteTextures(1, &g_probe_texture);
            g_probe_texture = 0;
        }
        g_env_is_equirect = prev_equirect;
        basic_material_set_scene_env(prev_env, g_dfg_texture);
        return 0;
    }

    env_ensure_dfg();
    if (avg_up_n > 0) {
        g_env_rough_up = (EnvRgb) {avg_up[0] / (float) avg_up_n, avg_up[1] / (float) avg_up_n, avg_up[2] / (float) avg_up_n};
    }
    if (probe_sh_valid) {
        memcpy(g_env_sh, probe_sh, sizeof(g_env_sh));
        g_env_sh_valid = 2;
        g_env_sh_gen++;
    }
    g_env_is_equirect = 1;
    basic_material_set_scene_env(g_probe_texture, g_dfg_texture);
    return 1;
}

void env_map_clear_probe(void) {
    if (g_probe_texture) {
        gl_release_texture(g_probe_texture);
        glDeleteTextures(1, &g_probe_texture);
        g_probe_texture = 0;
    }
    g_env_is_equirect = 0;
    if (g_env_sky_sh_valid) {
        memcpy(g_env_sh, g_env_sky_sh, sizeof(g_env_sh));
        g_env_sh_valid = 1;
    } else {
        g_env_sh_valid = 0;
    }
    g_env_sh_gen++;
    basic_material_set_scene_env(g_env_texture, g_dfg_texture);
}

void env_map_fini(void) {
    basic_material_set_scene_env(0, 0);
    if (g_probe_texture) glDeleteTextures(1, &g_probe_texture);
    if (g_env_texture) glDeleteTextures(1, &g_env_texture);
    if (g_dfg_texture) glDeleteTextures(1, &g_dfg_texture);
    g_probe_texture = g_env_texture = g_dfg_texture = 0;
    g_env_is_equirect = 0;
    g_env_sky_sh_valid = g_env_sh_valid = 0;
    g_env_sh_gen++;
    g_env_key[0] = 0;
}
