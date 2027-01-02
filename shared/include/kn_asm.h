#ifndef KN_ASM_H
#define KN_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Runtime backend capability bitmask returned by kn_asm_cpu_caps(). */
#define KN_ASM_CAP_SSE42        (1u << 0)
#define KN_ASM_CAP_AVX2         (1u << 1)
#define KN_ASM_CAP_FMA          (1u << 2)
#define KN_ASM_CAP_WASM_SIMD128 (1u << 3)

uint32_t kn_asm_cpu_caps(void);
const char *kn_asm_backend_name(void);

/*
 * Row-major 4x4 matrix multiply: out = a * b (matches shared.h mat4x4).
 * Safe when out aliases a and/or b.
 */
void kn_mat4_mul_scalar(float out[16], const float a[16], const float b[16]);
void kn_asm_mat4_mul(float out[16], const float a[16], const float b[16]);

/*
 * Intersect 1 ray against 4 AABBs in SoA layout.
 * inv_dir[k] = 1.0f / dir[k] (IEEE +/-inf allowed for axis-aligned rays).
 * Returns a 4-bit hit mask where bit i is 1 if box i hits within [0, t_max].
 * If out_tmin is non-NULL, writes clamped entry t (>= 0.0f) for each lane.
 */
uint32_t kn_ray_aabb4_scalar(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

uint32_t kn_asm_ray_aabb4(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

/*
 * SoA layout for 4 oriented bounding boxes matching MapShootableBox
 * (shared/include/map_spatial.h): rotated about Y around (center_x, center_z)
 * with local X in [-half_x, half_x], local Z in [-half_z, half_z], and
 * world Y in [min_y, max_y].
 */
typedef struct KnObb4Soa {
    float center_x[4];
    float center_z[4];
    float cos_y[4];
    float sin_y[4];
    float half_x[4];
    float half_z[4];
    float min_y[4];
    float max_y[4];
} KnObb4Soa;

/*
 * Intersect 1 world-space ray (origin, dir) against 4 Y-rotated OBBs in SoA
 * layout over t in [0, t_max]. Transforms origin and dir into each box's
 * local frame matching map_spatial_ray_box() inverse rotateY:
 *   dx = origin.x - center_x; dz = origin.z - center_z;
 *   ox = dx * cos_y - dz * sin_y; oz = dx * sin_y + dz * cos_y;
 *   rdx = dir.x * cos_y - dir.z * sin_y; rdz = dir.x * sin_y + dir.z * cos_y;
 * Returns a 4-bit hit mask where bit i is 1 if box i hits within [0, t_max].
 * If out_tmin is non-NULL, writes clamped entry t (>= 0.0f) for each lane.
 */
uint32_t kn_ray_obb4_scalar(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]);

uint32_t kn_asm_ray_obb4(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]);

/*
 * Swept moving-AABB broadphase filter over count static SoA AABBs.
 * Query box (qmin, qmax) translates by delta over t in [0, 1].
 * Tests per-axis swept AABB slab intersection (Minkowski difference).
 * If out_hits is non-NULL, writes 1 for each hitting box and 0 otherwise.
 * Returns the total number of hitting boxes.
 */
size_t kn_aabb_sweep_batch_scalar(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits);

size_t kn_asm_aabb_sweep_batch(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits);

/*
 * 4-wide SoA normalized quaternion slerp (x/y/z/w layout) with shortest-path
 * dot sign flip, linear fallback when dot > 0.9995f, and identity fallback
 * for zero-length or non-finite inputs.
 * Safe when output pointers alias a and/or b.
 */
void kn_quat_slerp4_scalar(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t);

void kn_asm_quat_slerp4(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t);

/*
 * Castagnoli CRC32C (polynomial 0x1EDC6F41, reflected 0x82F63B78).
 * Inverted on entry and exit so kn_asm_crc32c(0, "123456789", 9) == 0xe3069283u
 * and sequential chunks chain via seed = prev_crc.
 */
uint32_t kn_crc32c_scalar(uint32_t seed, const uint8_t *data, size_t len);
uint32_t kn_asm_crc32c(uint32_t seed, const uint8_t *data, size_t len);

/*
 * RFC 6455 WebSocket payload masking/unmasking in place.
 * Applies buf[i] ^= ((const uint8_t *)&mask)[i & 3].
 */
void kn_ws_unmask_scalar(uint8_t *buf, size_t len, uint32_t mask);
void kn_asm_ws_unmask(uint8_t *buf, size_t len, uint32_t mask);

/*
 * RFC 6455 fused copy + 4-byte rotating XOR WebSocket frame masking.
 * Writes dst[i] = src[i] ^ ((const uint8_t *)&mask)[i & 3].
 * Safe when dst == src (in-place). Other partial overlaps where
 * src < dst < src + len are not supported (use kn_asm_ws_unmask).
 */
void kn_ws_mask_copy_scalar(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask);
void kn_asm_ws_mask_copy(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask);

/*
 * Test 1 query AABB (qmin[3], qmax[3]) against 4 AABBs in SoA layout.
 * Inclusive overlap: qmin <= bmax && qmax >= bmin on all 3 axes.
 * Returns a 4-bit overlap mask where bit i is 1 if box i overlaps the query box.
 */
uint32_t kn_aabb_overlap4_scalar(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]);

uint32_t kn_asm_aabb_overlap4(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]);

/*
 * Compute squared 3D distance from point p[3] to 4 points in SoA layout:
 *   d2[i] = (px[i]-p[0])^2 + (py[i]-p[1])^2 + (pz[i]-p[2])^2
 * If out_dist_sq is non-NULL, writes all 4 squared distances.
 * Returns a 4-bit mask where bit i is 1 if d2[i] <= max_dist_sq.
 */
uint32_t kn_vec3_dist_sq4_scalar(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]);

uint32_t kn_asm_vec3_dist_sq4(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]);

/*
 * Batched SoA Euler integration with gravity and damping:
 *   vy[i] += gravity * dt;
 *   vx[i] *= damping; vy[i] *= damping; vz[i] *= damping;
 *   px[i] += vx[i] * dt; py[i] += vy[i] * dt; pz[i] += vz[i] * dt;
 */
void kn_vel_integrate_batch_scalar(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping);

void kn_asm_vel_integrate_batch(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping);

/*
 * 4-wide SoA quaternion multiply (Hamilton product, x/y/z/w layout):
 *   out = a * b
 * Safe when output pointers alias a and/or b.
 */
void kn_quat_mul4_scalar(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]);

void kn_asm_quat_mul4(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]);

/*
 * 4-wide SoA 3D dot product (a . b) and normalization of a with zero-length
 * and non-finite guard.
 * If out_dot is non-NULL, writes ax[i]*bx[i] + ay[i]*by[i] + az[i]*bz[i].
 * If nx, ny, nz are all non-NULL, writes unit a[i] (or 0,0,0 when invalid).
 * Safe when nx/ny/nz alias ax/ay/az.
 * Returns a 4-bit mask where bit i is 1 if 0.0f < len(a[i]) < +Inf.
 */
uint32_t kn_vec3_dot_norm4_scalar(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]);

uint32_t kn_asm_vec3_dot_norm4(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]);

/*
 * Batched float PCM gain + mix + clamp [-1.0f, 1.0f] in place on dst.
 * NaN-preserving matching scalar comparisons.
 */
void kn_pcm_mix_clamp_scalar(float *dst, const float *src, size_t count, float gain);
void kn_asm_pcm_mix_clamp(float *dst, const float *src, size_t count, float gain);

/*
 * Batched bytewise state delta XOR: dst[i] = cur[i] ^ prev[i].
 */
void kn_delta_xor_scalar(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len);
void kn_asm_delta_xor(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len);

/*
 * Convert float PCM samples to signed 16-bit PCM with exact clamp and truncation:
 *   dst[i] = (int16_t)(fmaxf(-1.0f, fminf(1.0f, src[i])) * 32767.0f)
 * NaN maps to 32767 (matching fminf(1.0f, NAN) == 1.0f).
 */
void kn_pcm_f32_to_s16_scalar(int16_t *dst, const float *src, size_t count);
void kn_asm_pcm_f32_to_s16(int16_t *dst, const float *src, size_t count);

/*
 * 4x4 matrix inverse (Cramer/cofactor).
 * Returns 1 if invertible, 0 if singular (|det| < 1e-12f or non-finite).
 * Safe when out aliases m; leaves out untouched when singular.
 */
int kn_mat4_invert_scalar(float out[16], const float m[16]);
int kn_asm_mat4_invert(float out[16], const float m[16]);

/*
 * Batched 3D vector linear interpolation on packed AoS xyz arrays:
 *   out_xyz[i] = a_xyz[i] + (b_xyz[i] - a_xyz[i]) * t   for i in [0, 3*count).
 * Safe when out_xyz aliases a_xyz and/or b_xyz.
 */
void kn_vec3_lerp_batch_scalar(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count);

void kn_asm_vec3_lerp_batch(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count);

/*
 * Exact RFC 3629 UTF-8 validation.
 * Returns 1 if the len bytes at s form valid UTF-8, 0 otherwise.
 * Rejects overlong encodings, UTF-16 surrogates (U+D800..U+DFFF), code points
 * above U+10FFFF, stray continuation bytes, and truncated multi-byte sequences.
 * Returns 1 when len == 0 (even if s == NULL).
 */
int kn_utf8_valid_scalar(const uint8_t *s, size_t len);
int kn_asm_utf8_valid(const uint8_t *s, size_t len);

/*
 * Lowercase hexadecimal encoding: writes 2 * len ASCII chars from
 * "0123456789abcdef" into out. Does not write a trailing NUL byte; callers
 * needing a C string must set out[2 * len] = '\0'. No-op when len == 0 or
 * when out or in is NULL. out must hold at least 2 * len bytes and must not
 * overlap in.
 */
void kn_hex_encode_scalar(char *out, const uint8_t *in, size_t len);
void kn_asm_hex_encode(char *out, const uint8_t *in, size_t len);

/*
 * Case-insensitive hexadecimal decoding (ASCII '0'-'9', 'a'-'f', 'A'-'F').
 * Writes len / 2 bytes to out and returns (int)(len / 2) on success.
 * Returns 0 when len == 0 (even if out or in is NULL).
 * Returns -1 if len is odd, if out or in is NULL (with len > 0), or if any
 * input byte is not a valid ASCII hex digit. out must hold at least len / 2
 * bytes and must not overlap in.
 */
int kn_hex_decode_scalar(uint8_t *out, const char *in, size_t len);
int kn_asm_hex_decode(uint8_t *out, const char *in, size_t len);

/*
 * Standard RFC 4648 base64 encoding with '=' padding (alphabet A-Z, a-z, 0-9,
 * '+', '/'). Writes ((len + 2) / 3) * 4 ASCII bytes into out. Does not write
 * a trailing NUL byte; callers needing a C string must set out[out_len] = '\0'.
 * No-op when len == 0 or when out or in is NULL. out must hold at least
 * ((len + 2) / 3) * 4 bytes and must not overlap in.
 */
void kn_base64_encode_scalar(char *out, const uint8_t *in, size_t len);
void kn_asm_base64_encode(char *out, const uint8_t *in, size_t len);

/*
 * Standard RFC 4648 base64 decoding (alphabet A-Z, a-z, 0-9, '+', '/').
 * Accepts properly padded input (length % 4 == 0 with 1 or 2 trailing '='
 * chars) and unpadded input (length % 4 != 1 with no '=' chars).
 * Rejects URL-safe '-'/'_', whitespace, any other non-alphabet byte, bad '='
 * padding (misplaced, >2 '=', or padded length not divisible by 4), length
 * % 4 == 1, non-canonical nonzero trailing padding bits, NULL with len > 0,
 * and outputs larger than INT_MAX.
 * Writes exact decoded byte count to out (never past out + ret) and returns
 * it on success; returns 0 when len == 0 (even if out or in is NULL), -1 on
 * error. out must not overlap in.
 */
int kn_base64_decode_scalar(uint8_t *out, const char *in, size_t len);
int kn_asm_base64_decode(uint8_t *out, const char *in, size_t len);

/*
 * RFC 4648 URL-safe base64 decoding (alphabet A-Z, a-z, 0-9, '-', '_').
 * Accepts properly padded input (length % 4 == 0 with 1 or 2 trailing '='
 * chars) and unpadded input (length % 4 != 1 with no '=' chars).
 * Rejects standard '+'/'/', whitespace, any other non-alphabet byte, bad '='
 * padding (misplaced, >2 '=', or padded length not divisible by 4), length
 * % 4 == 1, non-canonical nonzero trailing padding bits, NULL with len > 0,
 * and outputs larger than INT_MAX.
 * Writes exact decoded byte count to out (never past out + ret) and returns
 * it on success; returns 0 when len == 0 (even if out or in is NULL), -1 on
 * error. out must not overlap in.
 */
int kn_base64url_decode_scalar(uint8_t *out, const char *in, size_t len);
int kn_asm_base64url_decode(uint8_t *out, const char *in, size_t len);

/*
 * Scan s[0..len-1] for the first byte requiring RFC 8259 JSON string escaping:
 * '"', '\\', or any control byte < 0x20 (unsigned).
 * Returns the byte index in [0, len) of the first match, or len if clean.
 * Returns 0 when len == 0 or s == NULL.
 */
size_t kn_json_escape_scan_scalar(const char *s, size_t len);
size_t kn_asm_json_escape_scan(const char *s, size_t len);

/*
 * Lowercase ASCII bytes 'A'..'Z' (0x41..0x5A) to 'a'..'z' (0x61..0x7A);
 * all other bytes 0x00..0xFF are copied unchanged.
 * No-op when len == 0 or when dst or src is NULL.
 * Safe when dst == src (in-place). Partial overlaps where
 * src < dst < src + len are not supported.
 */
void kn_ascii_tolower_scalar(char *dst, const char *src, size_t len);
void kn_asm_ascii_tolower(char *dst, const char *src, size_t len);

/*
 * Uppercase ASCII bytes 'a'..'z' (0x61..0x7A) to 'A'..'Z' (0x41..0x5A);
 * all other bytes 0x00..0xFF are copied unchanged.
 * No-op when len == 0 or when dst or src is NULL.
 * Safe when dst == src (in-place). Partial overlaps where
 * src < dst < src + len are not supported.
 */
void kn_ascii_toupper_scalar(char *dst, const char *src, size_t len);
void kn_asm_ascii_toupper(char *dst, const char *src, size_t len);

/*
 * Scan s[0..len-1] for the first occurrence of byte a or byte b.
 * Returns the byte index in [0, len) of the first match, or len if neither
 * byte is present. Returns 0 when len == 0 or s == NULL.
 */
size_t kn_memchr2_scalar(const void *s, size_t len, uint8_t a, uint8_t b);
size_t kn_asm_memchr2(const void *s, size_t len, uint8_t a, uint8_t b);

/*
 * Scan s[0..len-1] for the first occurrence of byte a.
 * Returns the byte index in [0, len) of the first match, or len if byte a is
 * not present. Returns 0 when len == 0 or s == NULL.
 */
size_t kn_memchr1_scalar(const void *s, size_t len, uint8_t a);
size_t kn_asm_memchr1(const void *s, size_t len, uint8_t a);

/*
 * Case-insensitive ASCII byte equality over len bytes using exact
 * ['A'..'Z'] | 0x20 folding (matches strncasecmp on ASCII without stopping at
 * NUL). Returns 1 if equal, 0 otherwise. Returns 1 when len == 0 (even if a or
 * b is NULL), 0 when len > 0 and a or b is NULL.
 */
int kn_ascii_eq_ci_scalar(const char *a, const char *b, size_t len);
int kn_asm_ascii_eq_ci(const char *a, const char *b, size_t len);

/*
 * Exact byte-equality check over len bytes (does not stop at NUL).
 * Returns 1 if equal, 0 otherwise. Returns 1 when len == 0 (even if a or b is
 * NULL), 0 when len > 0 and a or b is NULL.
 */
int kn_memcmp_eq_scalar(const void *a, const void *b, size_t len);
int kn_asm_memcmp_eq(const void *a, const void *b, size_t len);

/*
 * Count occurrences of byte needle in s[0..len-1].
 * Returns 0 when len == 0 or s == NULL.
 */
size_t kn_byte_count_scalar(const void *s, size_t len, uint8_t needle);
size_t kn_asm_byte_count(const void *s, size_t len, uint8_t needle);

/*
 * Scan s[0..len-1] for the first byte != needle.
 * Returns the byte index in [0, len) of the first mismatch, or len if all
 * bytes equal needle. Returns 0 when len == 0 or s == NULL.
 */
size_t kn_memchr_not_scalar(const void *s, size_t len, uint8_t needle);
size_t kn_asm_memchr_not(const void *s, size_t len, uint8_t needle);

/*
 * Arbitrary-length buffer XOR: out[i] = a[i] ^ b[i] for i in [0, len).
 * No-op when len == 0 or when out, a, or b is NULL.
 * Safe when out == a, out == b, a == b, or out == a == b.
 * Partial overlapping ranges are not supported.
 */
void kn_xor_key_stream_scalar(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len);
void kn_asm_xor_key_stream(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len);

/*
 * Compute both the minimum and maximum unsigned byte values across s[0..len-1]
 * in a single pass. If out_min is non-NULL, writes the minimum byte; if
 * out_max is non-NULL, writes the maximum byte.
 * Returns 1 if len > 0 and s != NULL, 0 otherwise (leaving outputs untouched).
 */
int kn_byte_minmax_scalar(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max);
int kn_asm_byte_minmax(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max);

/*
 * Return 1 if every byte in s[0..len-1] is 0x00, or 0 if any byte is non-zero.
 * Returns 1 when len == 0 (even if s == NULL), 0 when len > 0 and s == NULL.
 */
int kn_mem_is_zero_scalar(const void *s, size_t len);
int kn_asm_mem_is_zero(const void *s, size_t len);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * decimal digit ('0'..'9', 0x30..0x39); return 0 otherwise.
 */
int kn_ascii_all_digits_scalar(const char *s, size_t len);
int kn_asm_ascii_all_digits(const char *s, size_t len);

/*
 * Wrapping 32-bit unsigned sum over count uint32_t elements.
 * Returns 0 when count == 0 or data == NULL.
 */
uint32_t kn_u32_sum_scalar(const uint32_t *data, size_t count);
uint32_t kn_asm_u32_sum(const uint32_t *data, size_t count);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * hex digit ('0'..'9', 'a'..'f', 'A'..'F'); return 0 otherwise.
 */
int kn_ascii_all_hex_scalar(const char *s, size_t len);
int kn_asm_ascii_all_hex(const char *s, size_t len);

/*
 * Compute both the minimum and maximum unsigned 32-bit values across
 * data[0..count-1] in a single pass. If out_min is non-NULL, writes the
 * minimum; if out_max is non-NULL, writes the maximum.
 * Returns 1 if count > 0 and data != NULL, 0 otherwise (leaving outputs
 * untouched). Safe when out_min == out_max.
 */
int kn_u32_minmax_scalar(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max);
int kn_asm_u32_minmax(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is printable
 * ASCII (0x20..0x7E inclusive); return 0 otherwise.
 */
int kn_ascii_all_printable_scalar(const char *s, size_t len);
int kn_asm_ascii_all_printable(const char *s, size_t len);

/*
 * Count exact occurrences of needle in data[0..count-1].
 * Returns 0 when count == 0 or data == NULL.
 */
size_t kn_u32_eq_count_scalar(const uint32_t *data, size_t count, uint32_t needle);
size_t kn_asm_u32_eq_count(const uint32_t *data, size_t count, uint32_t needle);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * letter ('A'..'Z' or 'a'..'z'); return 0 otherwise.
 */
int kn_ascii_all_alpha_scalar(const char *s, size_t len);
int kn_asm_ascii_all_alpha(const char *s, size_t len);

/*
 * Copy src[0..len-1] to dst[0..len-1], replacing every byte equal to from with
 * to. No-op when len == 0 or when dst or src is NULL.
 * Safe when dst == src (in-place). Partial overlaps where
 * src < dst < src + len are not supported.
 */
void kn_byte_replace_scalar(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to);
void kn_asm_byte_replace(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is ASCII
 * alphanumeric ('0'..'9', 'A'..'Z', or 'a'..'z'); return 0 otherwise.
 */
int kn_ascii_all_alnum_scalar(const char *s, size_t len);
int kn_asm_ascii_all_alnum(const char *s, size_t len);

/*
 * Scan s[0..len-1] past leading ASCII whitespace (' ', '\t', '\n', '\r').
 * Returns the byte index in [0, len) of the first non-whitespace byte, or len
 * if all bytes are whitespace. Returns 0 when len == 0 or s == NULL.
 */
size_t kn_ascii_trim_left_scalar(const char *s, size_t len);
size_t kn_asm_ascii_trim_left(const char *s, size_t len);

/*
 * Scan s[0..len-1] backward past trailing ASCII whitespace (' ', '\t', '\n', '\r').
 * Returns the trimmed length in [0, len] (0 if all bytes are whitespace, or
 * when len == 0 or s == NULL).
 */
size_t kn_ascii_trim_right_scalar(const char *s, size_t len);
size_t kn_asm_ascii_trim_right(const char *s, size_t len);

/*
 * Compute both the minimum and maximum unsigned 16-bit values across
 * data[0..count-1] in a single pass. If out_min is non-NULL, writes the
 * minimum; if out_max is non-NULL, writes the maximum.
 * Returns 1 if count > 0 and data != NULL, 0 otherwise (leaving outputs
 * untouched). Safe when out_min == out_max.
 */
int kn_u16_minmax_scalar(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max);
int kn_asm_u16_minmax(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max);

/*
 * Compute both the minimum and maximum signed 16-bit values across
 * data[0..count-1] in a single pass. If out_min is non-NULL, writes the
 * minimum; if out_max is non-NULL, writes the maximum.
 * Returns 1 if count > 0 and data != NULL, 0 otherwise (leaving outputs
 * untouched). Safe when out_min == out_max.
 */
int kn_i16_minmax_scalar(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max);
int kn_asm_i16_minmax(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max);

/*
 * Compute the maximum absolute value across count signed 16-bit elements as
 * uint16_t in [0, 32768]. Correctly handles INT16_MIN (-32768 -> 32768)
 * without signed overflow. Returns 0 when count == 0 or data == NULL.
 */
uint16_t kn_i16_abs_max_scalar(const int16_t *data, size_t count);
uint16_t kn_asm_i16_abs_max(const int16_t *data, size_t count);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * uppercase letter ('A'..'Z', 0x41..0x5A); return 0 otherwise.
 */
int kn_ascii_all_upper_scalar(const char *s, size_t len);
int kn_asm_ascii_all_upper(const char *s, size_t len);

/*
 * Return 1 if len > 0, s != NULL, and every byte in s[0..len-1] is an ASCII
 * lowercase letter ('a'..'z', 0x61..0x7A); return 0 otherwise.
 */
int kn_ascii_all_lower_scalar(const char *s, size_t len);
int kn_asm_ascii_all_lower(const char *s, size_t len);

/*
 * Compute both the minimum and maximum signed 32-bit values across
 * data[0..count-1] in a single pass. If out_min is non-NULL, writes the
 * minimum; if out_max is non-NULL, writes the maximum.
 * Returns 1 if count > 0 and data != NULL, 0 otherwise (leaving outputs
 * untouched). Safe when out_min == out_max.
 */
int kn_i32_minmax_scalar(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max);
int kn_asm_i32_minmax(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max);

/*
 * Compute the maximum absolute value across count signed 32-bit elements as
 * uint32_t in [0, 2147483648]. Correctly handles INT32_MIN (-2147483648 ->
 * 2147483648u) without signed overflow. Returns 0 when count == 0 or
 * data == NULL.
 */
uint32_t kn_i32_abs_max_scalar(const int32_t *data, size_t count);
uint32_t kn_asm_i32_abs_max(const int32_t *data, size_t count);

/*
 * Wrapping 32-bit unsigned sum over count uint16_t elements.
 * Returns 0 when count == 0 or data == NULL.
 */
uint32_t kn_u16_sum_u32_scalar(const uint16_t *data, size_t count);
uint32_t kn_asm_u16_sum_u32(const uint16_t *data, size_t count);

/*
 * Count exact occurrences of needle in data[0..count-1].
 * Returns 0 when count == 0 or data == NULL.
 */
size_t kn_u16_eq_count_scalar(const uint16_t *data, size_t count, uint16_t needle);
size_t kn_asm_u16_eq_count(const uint16_t *data, size_t count, uint16_t needle);

/*
 * Wrapping 32-bit signed sum over count int16_t elements (exact when
 * |sum| <= INT32_MAX). Returns 0 when count == 0 or data == NULL.
 */
int32_t kn_i16_sum_i32_scalar(const int16_t *data, size_t count);
int32_t kn_asm_i16_sum_i32(const int16_t *data, size_t count);

/*
 * Return the index of the first uint8_t in buf[0..n-1] strictly greater than
 * threshold, or n if none is found (including when n == 0 or buf == NULL).
 */
size_t kn_byte_find_gt_scalar(const void *buf, size_t n, uint8_t threshold);
size_t kn_asm_byte_find_gt(const void *buf, size_t n, uint8_t threshold);

/*
 * Return the index of the first uint8_t in buf[0..n-1] strictly less than
 * threshold, or n if none is found (including when n == 0, buf == NULL, or
 * threshold == 0).
 */
size_t kn_byte_find_lt_scalar(const void *buf, size_t n, uint8_t threshold);
size_t kn_asm_byte_find_lt(const void *buf, size_t n, uint8_t threshold);

/*
 * Return the index of the first uint32_t in buf[0..n-1] equal to needle,
 * or n if none is found (including when n == 0 or buf == NULL).
 */
size_t kn_u32_find_eq_scalar(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_asm_u32_find_eq(const uint32_t *buf, size_t n, uint32_t needle);

/*
 * Return the index of the first uint32_t in buf[0..n-1] not equal to needle,
 * or n if all elements equal needle (including when n == 0 or buf == NULL).
 */
size_t kn_u32_find_ne_scalar(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_asm_u32_find_ne(const uint32_t *buf, size_t n, uint32_t needle);

/*
 * Return the index of the first uint16_t in buf[0..n-1] equal to needle,
 * or n if none is found (including when n == 0 or buf == NULL).
 */
size_t kn_u16_find_eq_scalar(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_asm_u16_find_eq(const uint16_t *buf, size_t n, uint16_t needle);

/*
 * Return the index of the first uint16_t in buf[0..n-1] not equal to needle,
 * or n if all elements equal needle (including when n == 0 or buf == NULL).
 */
size_t kn_u16_find_ne_scalar(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_asm_u16_find_ne(const uint16_t *buf, size_t n, uint16_t needle);

/*
 * Count uint8_t bytes in buf[0..n-1] strictly greater than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == 255.
 */
size_t kn_byte_count_gt_scalar(const void *buf, size_t n, uint8_t threshold);
size_t kn_asm_byte_count_gt(const void *buf, size_t n, uint8_t threshold);

/*
 * Count uint8_t bytes in buf[0..n-1] strictly less than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == 0.
 */
size_t kn_byte_count_lt_scalar(const void *buf, size_t n, uint8_t threshold);
size_t kn_asm_byte_count_lt(const void *buf, size_t n, uint8_t threshold);

/*
 * Count uint32_t elements in buf[0..n-1] strictly greater than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == UINT32_MAX.
 */
size_t kn_u32_count_gt_scalar(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_asm_u32_count_gt(const uint32_t *buf, size_t n, uint32_t threshold);

/*
 * Count uint32_t elements in buf[0..n-1] strictly less than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == 0.
 */
size_t kn_u32_count_lt_scalar(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_asm_u32_count_lt(const uint32_t *buf, size_t n, uint32_t threshold);

/*
 * Count uint16_t elements in buf[0..n-1] strictly greater than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == UINT16_MAX.
 */
size_t kn_u16_count_gt_scalar(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_asm_u16_count_gt(const uint16_t *buf, size_t n, uint16_t threshold);

/*
 * Count uint16_t elements in buf[0..n-1] strictly less than threshold.
 * Returns 0 when n == 0, buf == NULL, or threshold == 0.
 */
size_t kn_u16_count_lt_scalar(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_asm_u16_count_lt(const uint16_t *buf, size_t n, uint16_t threshold);

/*
 * Find index of first uint32_t element in buf[0..n-1] strictly greater than
 * threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == UINT32_MAX.
 */
size_t kn_u32_find_gt_scalar(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_asm_u32_find_gt(const uint32_t *buf, size_t n, uint32_t threshold);

/*
 * Find index of first uint32_t element in buf[0..n-1] strictly less than
 * threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == 0.
 */
size_t kn_u32_find_lt_scalar(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_asm_u32_find_lt(const uint32_t *buf, size_t n, uint32_t threshold);

/*
 * Find index of first uint16_t element in buf[0..n-1] strictly greater than
 * threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == UINT16_MAX.
 */
size_t kn_u16_find_gt_scalar(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_asm_u16_find_gt(const uint16_t *buf, size_t n, uint16_t threshold);

/*
 * Find index of first uint16_t element in buf[0..n-1] strictly less than
 * threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == 0.
 */
size_t kn_u16_find_lt_scalar(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_asm_u16_find_lt(const uint16_t *buf, size_t n, uint16_t threshold);

/*
 * Count signed int16_t elements in buf[0..n-1] strictly greater than
 * threshold. Returns 0 when n == 0, buf == NULL, or threshold == INT16_MAX.
 */
size_t kn_i16_count_gt_scalar(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_asm_i16_count_gt(const int16_t *buf, size_t n, int16_t threshold);

/*
 * Count signed int16_t elements in buf[0..n-1] strictly less than
 * threshold. Returns 0 when n == 0, buf == NULL, or threshold == INT16_MIN.
 */
size_t kn_i16_count_lt_scalar(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_asm_i16_count_lt(const int16_t *buf, size_t n, int16_t threshold);

/*
 * Find index of first signed int16_t element in buf[0..n-1] strictly greater
 * than threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == INT16_MAX.
 */
size_t kn_i16_find_gt_scalar(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_asm_i16_find_gt(const int16_t *buf, size_t n, int16_t threshold);

/*
 * Find index of first signed int16_t element in buf[0..n-1] strictly less
 * than threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == INT16_MIN.
 */
size_t kn_i16_find_lt_scalar(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_asm_i16_find_lt(const int16_t *buf, size_t n, int16_t threshold);

/*
 * Count signed int32_t elements in buf[0..n-1] strictly greater than
 * threshold. Returns 0 when n == 0, buf == NULL, or threshold == INT32_MAX.
 */
size_t kn_i32_count_gt_scalar(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_asm_i32_count_gt(const int32_t *buf, size_t n, int32_t threshold);

/*
 * Count signed int32_t elements in buf[0..n-1] strictly less than
 * threshold. Returns 0 when n == 0, buf == NULL, or threshold == INT32_MIN.
 */
size_t kn_i32_count_lt_scalar(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_asm_i32_count_lt(const int32_t *buf, size_t n, int32_t threshold);

/*
 * Find index of first signed int32_t element in buf[0..n-1] strictly greater
 * than threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == INT32_MAX.
 */
size_t kn_i32_find_gt_scalar(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_asm_i32_find_gt(const int32_t *buf, size_t n, int32_t threshold);

/*
 * Find index of first signed int32_t element in buf[0..n-1] strictly less
 * than threshold. Returns n when none match, n == 0, buf == NULL, or
 * threshold == INT32_MIN.
 */
size_t kn_i32_find_lt_scalar(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_asm_i32_find_lt(const int32_t *buf, size_t n, int32_t threshold);

/*
 * Sum signed int32_t elements in buf[0..n-1] into an exact int64_t accumulator.
 * Returns 0 when n == 0 or buf == NULL.
 */
int64_t kn_i32_sum_scalar(const int32_t *buf, size_t n);
int64_t kn_asm_i32_sum(const int32_t *buf, size_t n);

/*
 * Count signed int32_t elements in buf[0..n-1] equal to val.
 * Returns 0 when n == 0 or buf == NULL.
 */
size_t kn_i32_eq_count_scalar(const int32_t *buf, size_t n, int32_t val);
size_t kn_asm_i32_eq_count(const int32_t *buf, size_t n, int32_t val);

/*
 * Find index of first signed int32_t element in buf[0..n-1] equal to val.
 * Returns n when none match, n == 0, or buf == NULL.
 */
size_t kn_i32_find_eq_scalar(const int32_t *buf, size_t n, int32_t val);
size_t kn_asm_i32_find_eq(const int32_t *buf, size_t n, int32_t val);

/*
 * Find index of first signed int32_t element in buf[0..n-1] not equal to val.
 * Returns n when none match, n == 0, or buf == NULL.
 */
size_t kn_i32_find_ne_scalar(const int32_t *buf, size_t n, int32_t val);
size_t kn_asm_i32_find_ne(const int32_t *buf, size_t n, int32_t val);

/*
 * Count signed int16_t elements in buf[0..n-1] equal to val.
 * Returns 0 when n == 0 or buf == NULL.
 */
size_t kn_i16_eq_count_scalar(const int16_t *buf, size_t n, int16_t val);
size_t kn_asm_i16_eq_count(const int16_t *buf, size_t n, int16_t val);

/*
 * Find index of first signed int16_t element in buf[0..n-1] equal to val.
 * Returns n when none match, n == 0, or buf == NULL.
 */
size_t kn_i16_find_eq_scalar(const int16_t *buf, size_t n, int16_t val);
size_t kn_asm_i16_find_eq(const int16_t *buf, size_t n, int16_t val);

/*
 * Find index of first signed int16_t element in buf[0..n-1] not equal to val.
 * Returns n when none match, n == 0, or buf == NULL.
 */
size_t kn_i16_find_ne_scalar(const int16_t *buf, size_t n, int16_t val);
size_t kn_asm_i16_find_ne(const int16_t *buf, size_t n, int16_t val);

/*
 * Find index of first uint8_t element in buf[0..n-1] not equal to val.
 * Returns n when none match, n == 0, or buf == NULL.
 */
size_t kn_byte_find_ne_scalar(const uint8_t *buf, size_t n, uint8_t val);
size_t kn_asm_byte_find_ne(const uint8_t *buf, size_t n, uint8_t val);

/*
 * Sum unsigned uint8_t elements in buf[0..n-1] into an exact uint64_t accumulator.
 * Returns 0 when n == 0 or buf == NULL.
 */
uint64_t kn_byte_sum_u64_scalar(const uint8_t *buf, size_t n);
uint64_t kn_asm_byte_sum_u64(const uint8_t *buf, size_t n);

/*
 * Return the index of the first byte equal to val in buf[0..n),
 * or n when no byte equals val (or buf == NULL / n == 0).
 */
size_t kn_byte_find_eq_scalar(const uint8_t *buf, size_t n, uint8_t val);
size_t kn_asm_byte_find_eq(const uint8_t *buf, size_t n, uint8_t val);

/*
 * Compute the exact unsigned 64-bit sum of buf[0..n) uint16_t values.
 * Returns 0 when n == 0 or buf == NULL.
 */
uint64_t kn_u16_sum_u64_scalar(const uint16_t *buf, size_t n);
uint64_t kn_asm_u16_sum_u64(const uint16_t *buf, size_t n);

#if defined(__x86_64__) || defined(_M_X64)
void kn_mat4_mul_avx2(float out[16], const float a[16], const float b[16]);

uint32_t kn_ray_aabb4_avx2(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

uint32_t kn_ray_obb4_avx2(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]);

size_t kn_aabb_sweep_batch_avx2(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits);

void kn_quat_slerp4_avx2(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t);

uint32_t kn_crc32c_sse42(uint32_t seed, const uint8_t *data, size_t len);
void kn_ws_unmask_avx2(uint8_t *buf, size_t len, uint32_t mask);
void kn_ws_mask_copy_avx2(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask);
int kn_utf8_valid_avx2(const uint8_t *s, size_t len);
void kn_hex_encode_avx2(char *out, const uint8_t *in, size_t len);
int kn_hex_decode_avx2(uint8_t *out, const char *in, size_t len);
void kn_base64_encode_avx2(char *out, const uint8_t *in, size_t len);
int kn_base64_decode_avx2(uint8_t *out, const char *in, size_t len);
int kn_base64url_decode_avx2(uint8_t *out, const char *in, size_t len);
size_t kn_json_escape_scan_avx2(const char *s, size_t len);
void kn_ascii_tolower_avx2(char *dst, const char *src, size_t len);
void kn_ascii_toupper_avx2(char *dst, const char *src, size_t len);
size_t kn_memchr2_avx2(const void *s, size_t len, uint8_t a, uint8_t b);
size_t kn_memchr1_avx2(const void *s, size_t len, uint8_t a);
int kn_ascii_eq_ci_avx2(const char *a, const char *b, size_t len);
int kn_memcmp_eq_avx2(const void *a, const void *b, size_t len);
size_t kn_byte_count_avx2(const void *s, size_t len, uint8_t needle);
size_t kn_memchr_not_avx2(const void *s, size_t len, uint8_t needle);
void kn_xor_key_stream_avx2(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len);
int kn_byte_minmax_avx2(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max);
int kn_mem_is_zero_avx2(const void *s, size_t len);
int kn_ascii_all_digits_avx2(const char *s, size_t len);
uint32_t kn_u32_sum_avx2(const uint32_t *data, size_t count);
int kn_ascii_all_hex_avx2(const char *s, size_t len);
int kn_u32_minmax_avx2(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max);
int kn_ascii_all_printable_avx2(const char *s, size_t len);
size_t kn_u32_eq_count_avx2(const uint32_t *data, size_t count, uint32_t needle);
int kn_ascii_all_alpha_avx2(const char *s, size_t len);
void kn_byte_replace_avx2(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to);
int kn_ascii_all_alnum_avx2(const char *s, size_t len);
size_t kn_ascii_trim_left_avx2(const char *s, size_t len);
size_t kn_ascii_trim_right_avx2(const char *s, size_t len);
int kn_u16_minmax_avx2(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max);
int kn_i16_minmax_avx2(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max);
uint16_t kn_i16_abs_max_avx2(const int16_t *data, size_t count);
int kn_ascii_all_upper_avx2(const char *s, size_t len);
int kn_ascii_all_lower_avx2(const char *s, size_t len);
int kn_i32_minmax_avx2(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max);
uint32_t kn_i32_abs_max_avx2(const int32_t *data, size_t count);
uint32_t kn_u16_sum_u32_avx2(const uint16_t *data, size_t count);
size_t kn_u16_eq_count_avx2(const uint16_t *data, size_t count, uint16_t needle);
int32_t kn_i16_sum_i32_avx2(const int16_t *data, size_t count);
size_t kn_byte_find_gt_avx2(const void *buf, size_t n, uint8_t threshold);
size_t kn_byte_find_lt_avx2(const void *buf, size_t n, uint8_t threshold);
size_t kn_u32_find_eq_avx2(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_u32_find_ne_avx2(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_u16_find_eq_avx2(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_u16_find_ne_avx2(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_byte_count_gt_avx2(const void *buf, size_t n, uint8_t threshold);
size_t kn_byte_count_lt_avx2(const void *buf, size_t n, uint8_t threshold);
size_t kn_u32_count_gt_avx2(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u32_count_lt_avx2(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u16_count_gt_avx2(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u16_count_lt_avx2(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u32_find_gt_avx2(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u32_find_lt_avx2(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u16_find_gt_avx2(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u16_find_lt_avx2(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_i16_count_gt_avx2(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_count_lt_avx2(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_find_gt_avx2(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_find_lt_avx2(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i32_count_gt_avx2(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_count_lt_avx2(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_find_gt_avx2(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_find_lt_avx2(const int32_t *buf, size_t n, int32_t threshold);
int64_t kn_i32_sum_avx2(const int32_t *buf, size_t n);
size_t kn_i32_eq_count_avx2(const int32_t *buf, size_t n, int32_t val);
size_t kn_i32_find_eq_avx2(const int32_t *buf, size_t n, int32_t val);
size_t kn_i32_find_ne_avx2(const int32_t *buf, size_t n, int32_t val);
size_t kn_i16_eq_count_avx2(const int16_t *buf, size_t n, int16_t val);
size_t kn_i16_find_eq_avx2(const int16_t *buf, size_t n, int16_t val);
size_t kn_i16_find_ne_avx2(const int16_t *buf, size_t n, int16_t val);
size_t kn_byte_find_ne_avx2(const uint8_t *buf, size_t n, uint8_t val);
uint64_t kn_byte_sum_u64_avx2(const uint8_t *buf, size_t n);
size_t kn_byte_find_eq_avx2(const uint8_t *buf, size_t n, uint8_t val);
uint64_t kn_u16_sum_u64_avx2(const uint16_t *buf, size_t n);

uint32_t kn_aabb_overlap4_avx2(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]);

uint32_t kn_vec3_dist_sq4_avx2(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]);

void kn_vel_integrate_batch_avx2(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping);

void kn_quat_mul4_avx2(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]);

uint32_t kn_vec3_dot_norm4_avx2(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]);

void kn_pcm_mix_clamp_avx2(float *dst, const float *src, size_t count, float gain);
void kn_delta_xor_avx2(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len);
void kn_pcm_f32_to_s16_avx2(int16_t *dst, const float *src, size_t count);
int kn_mat4_invert_avx2(float out[16], const float m[16]);
void kn_vec3_lerp_batch_avx2(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count);
#endif

#if defined(__wasm_simd128__)
void kn_mat4_mul_wasm_simd128(float out[16], const float a[16], const float b[16]);

uint32_t kn_ray_aabb4_wasm_simd128(
    const float origin[3],
    const float inv_dir[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4],
    float t_max,
    float out_tmin[4]);

uint32_t kn_ray_obb4_wasm_simd128(
    const float origin[3],
    const float dir[3],
    const KnObb4Soa *boxes,
    float t_max,
    float out_tmin[4]);

size_t kn_aabb_sweep_batch_wasm_simd128(
    const float qmin[3],
    const float qmax[3],
    const float delta[3],
    const float *minx,
    const float *miny,
    const float *minz,
    const float *maxx,
    const float *maxy,
    const float *maxz,
    size_t count,
    uint8_t *out_hits);

void kn_quat_slerp4_wasm_simd128(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4],
    float t);

void kn_ws_unmask_wasm_simd128(uint8_t *buf, size_t len, uint32_t mask);
void kn_ws_mask_copy_wasm_simd128(uint8_t *dst, const uint8_t *src, size_t len, uint32_t mask);
int kn_utf8_valid_wasm_simd128(const uint8_t *s, size_t len);
void kn_hex_encode_wasm_simd128(char *out, const uint8_t *in, size_t len);
int kn_hex_decode_wasm_simd128(uint8_t *out, const char *in, size_t len);
void kn_base64_encode_wasm_simd128(char *out, const uint8_t *in, size_t len);
int kn_base64_decode_wasm_simd128(uint8_t *out, const char *in, size_t len);
int kn_base64url_decode_wasm_simd128(uint8_t *out, const char *in, size_t len);
size_t kn_json_escape_scan_wasm_simd128(const char *s, size_t len);
void kn_ascii_tolower_wasm_simd128(char *dst, const char *src, size_t len);
void kn_ascii_toupper_wasm_simd128(char *dst, const char *src, size_t len);
size_t kn_memchr2_wasm_simd128(const void *s, size_t len, uint8_t a, uint8_t b);
size_t kn_memchr1_wasm_simd128(const void *s, size_t len, uint8_t a);
int kn_ascii_eq_ci_wasm_simd128(const char *a, const char *b, size_t len);
int kn_memcmp_eq_wasm_simd128(const void *a, const void *b, size_t len);
size_t kn_byte_count_wasm_simd128(const void *s, size_t len, uint8_t needle);
size_t kn_memchr_not_wasm_simd128(const void *s, size_t len, uint8_t needle);
void kn_xor_key_stream_wasm_simd128(uint8_t *out, const uint8_t *a, const uint8_t *b, size_t len);
int kn_byte_minmax_wasm_simd128(const void *s, size_t len, uint8_t *out_min, uint8_t *out_max);
int kn_mem_is_zero_wasm_simd128(const void *s, size_t len);
int kn_ascii_all_digits_wasm_simd128(const char *s, size_t len);
uint32_t kn_u32_sum_wasm_simd128(const uint32_t *data, size_t count);
int kn_ascii_all_hex_wasm_simd128(const char *s, size_t len);
int kn_u32_minmax_wasm_simd128(const uint32_t *data, size_t count, uint32_t *out_min, uint32_t *out_max);
int kn_ascii_all_printable_wasm_simd128(const char *s, size_t len);
size_t kn_u32_eq_count_wasm_simd128(const uint32_t *data, size_t count, uint32_t needle);
int kn_ascii_all_alpha_wasm_simd128(const char *s, size_t len);
void kn_byte_replace_wasm_simd128(uint8_t *dst, const uint8_t *src, size_t len, uint8_t from, uint8_t to);
int kn_ascii_all_alnum_wasm_simd128(const char *s, size_t len);
size_t kn_ascii_trim_left_wasm_simd128(const char *s, size_t len);
size_t kn_ascii_trim_right_wasm_simd128(const char *s, size_t len);
int kn_u16_minmax_wasm_simd128(const uint16_t *data, size_t count, uint16_t *out_min, uint16_t *out_max);
int kn_i16_minmax_wasm_simd128(const int16_t *data, size_t count, int16_t *out_min, int16_t *out_max);
uint16_t kn_i16_abs_max_wasm_simd128(const int16_t *data, size_t count);
int kn_ascii_all_upper_wasm_simd128(const char *s, size_t len);
int kn_ascii_all_lower_wasm_simd128(const char *s, size_t len);
int kn_i32_minmax_wasm_simd128(const int32_t *data, size_t count, int32_t *out_min, int32_t *out_max);
uint32_t kn_i32_abs_max_wasm_simd128(const int32_t *data, size_t count);
uint32_t kn_u16_sum_u32_wasm_simd128(const uint16_t *data, size_t count);
size_t kn_u16_eq_count_wasm_simd128(const uint16_t *data, size_t count, uint16_t needle);
int32_t kn_i16_sum_i32_wasm_simd128(const int16_t *data, size_t count);
size_t kn_byte_find_gt_wasm_simd128(const void *buf, size_t n, uint8_t threshold);
size_t kn_byte_find_lt_wasm_simd128(const void *buf, size_t n, uint8_t threshold);
size_t kn_u32_find_eq_wasm_simd128(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_u32_find_ne_wasm_simd128(const uint32_t *buf, size_t n, uint32_t needle);
size_t kn_u16_find_eq_wasm_simd128(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_u16_find_ne_wasm_simd128(const uint16_t *buf, size_t n, uint16_t needle);
size_t kn_byte_count_gt_wasm_simd128(const void *buf, size_t n, uint8_t threshold);
size_t kn_byte_count_lt_wasm_simd128(const void *buf, size_t n, uint8_t threshold);
size_t kn_u32_count_gt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u32_count_lt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u16_count_gt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u16_count_lt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u32_find_gt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u32_find_lt_wasm_simd128(const uint32_t *buf, size_t n, uint32_t threshold);
size_t kn_u16_find_gt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_u16_find_lt_wasm_simd128(const uint16_t *buf, size_t n, uint16_t threshold);
size_t kn_i16_count_gt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_count_lt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_find_gt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i16_find_lt_wasm_simd128(const int16_t *buf, size_t n, int16_t threshold);
size_t kn_i32_count_gt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_count_lt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_find_gt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold);
size_t kn_i32_find_lt_wasm_simd128(const int32_t *buf, size_t n, int32_t threshold);
int64_t kn_i32_sum_wasm_simd128(const int32_t *buf, size_t n);
size_t kn_i32_eq_count_wasm_simd128(const int32_t *buf, size_t n, int32_t val);
size_t kn_i32_find_eq_wasm_simd128(const int32_t *buf, size_t n, int32_t val);
size_t kn_i32_find_ne_wasm_simd128(const int32_t *buf, size_t n, int32_t val);
size_t kn_i16_eq_count_wasm_simd128(const int16_t *buf, size_t n, int16_t val);
size_t kn_i16_find_eq_wasm_simd128(const int16_t *buf, size_t n, int16_t val);
size_t kn_i16_find_ne_wasm_simd128(const int16_t *buf, size_t n, int16_t val);
size_t kn_byte_find_ne_wasm_simd128(const uint8_t *buf, size_t n, uint8_t val);
uint64_t kn_byte_sum_u64_wasm_simd128(const uint8_t *buf, size_t n);
size_t kn_byte_find_eq_wasm_simd128(const uint8_t *buf, size_t n, uint8_t val);
uint64_t kn_u16_sum_u64_wasm_simd128(const uint16_t *buf, size_t n);

uint32_t kn_aabb_overlap4_wasm_simd128(
    const float qmin[3],
    const float qmax[3],
    const float minx[4],
    const float miny[4],
    const float minz[4],
    const float maxx[4],
    const float maxy[4],
    const float maxz[4]);

uint32_t kn_vec3_dist_sq4_wasm_simd128(
    const float p[3],
    const float px[4],
    const float py[4],
    const float pz[4],
    float max_dist_sq,
    float out_dist_sq[4]);

void kn_vel_integrate_batch_wasm_simd128(
    float *px, float *py, float *pz,
    float *vx, float *vy, float *vz,
    size_t count,
    float dt,
    float gravity,
    float damping);

void kn_quat_mul4_wasm_simd128(
    float ox[4], float oy[4], float oz[4], float ow[4],
    const float ax[4], const float ay[4], const float az[4], const float aw[4],
    const float bx[4], const float by[4], const float bz[4], const float bw[4]);

uint32_t kn_vec3_dot_norm4_wasm_simd128(
    const float ax[4], const float ay[4], const float az[4],
    const float bx[4], const float by[4], const float bz[4],
    float out_dot[4],
    float nx[4], float ny[4], float nz[4]);

void kn_pcm_mix_clamp_wasm_simd128(float *dst, const float *src, size_t count, float gain);
void kn_delta_xor_wasm_simd128(uint8_t *dst, const uint8_t *cur, const uint8_t *prev, size_t len);
void kn_pcm_f32_to_s16_wasm_simd128(int16_t *dst, const float *src, size_t count);
int kn_mat4_invert_wasm_simd128(float out[16], const float m[16]);
void kn_vec3_lerp_batch_wasm_simd128(
    float *out_xyz,
    const float *a_xyz,
    const float *b_xyz,
    float t,
    size_t count);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KN_ASM_H */
