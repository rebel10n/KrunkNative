#version 450 core
// Ray tracing denoiser (client/src/rt/rt_pass.c). Two programs from one source, picked by `pass`:
//   pass 0  temporal: reproject this pixel into the previous frame (the prepass motion vector,
//           rt_velocity, which carries mesh and camera motion; previous_view_projection alone
//           without it), blend the history where its stored view depth agrees (disocclusion
//           test), keep less history on dynamic pixels (prepass normal.w; see max_history).
//           Writes (R vis, G ao, B view depth, A history length) for the next frame.
//   pass 1  spatial: one a-trous step (uniform `step_size`) of a 5x5 edge-aware blur on R and G
//           with depth and normal weights; B and A pass through. `filter_mask` picks the channels
//           a step filters (the others pass through): AO (G) is lower frequency than the shadow
//           edges (R), so it gets a wider depth stop, a softer normal stop and a third, wider
//           step that leaves R alone (rt_pass.c denoise()).
//   pass 2  temporal, local lights (phase 5): rt_input / rt_history hold the packed 8 local light
//           visibilities (rt.h: 2 per channel x 12 bits); each is unpacked, blended with the same
//           reprojection test as pass 0 (rt_history_main is pass 0's previous history: its stored
//           view depth and length) and repacked. No spatial step: the lights are small.
uniform sampler2D rt_input;     // pass 0: the trace output; pass 1: the previous a-trous level; pass 2: the packed local trace
uniform sampler2D rt_history;   // pass 0 and 2 only
uniform sampler2D rt_history_main; // pass 2: pass 0's history of the previous frame (depth / length test)
uniform sampler2D rt_depth;
uniform sampler2D rt_normal;
uniform mat4 inverse_view_projection;
uniform mat4 previous_view_projection;
uniform mat4 view_projection;   // current: its clip w is the view depth stored for the next frame
uniform vec3 camera_position;
uniform int pass;
uniform int step_size;
uniform vec2 filter_mask;       // pass 1: 1 = filter that channel (R, G), 0 = pass it through
uniform int history_valid;      // 0: first frame after a reset, nothing to reproject
uniform int rt_ao_gradient;     // pass 0: 1 = clip the AO history to this frame's 3x3 band (rt_pass.c; KRUNKNATIVE_RT_NO_GRADIENT=1 off)
uniform vec2 rt_texel;

in vec2 uv;
out vec4 frag_out;

vec3 world_at(vec2 at, float depth) {
    vec4 clip = vec4(at * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 world = inverse_view_projection * clip;
    return world.xyz / world.w;
}

// rt.h local light packing: two 12-bit visibilities per channel
vec2 local_unpack(float word) {
    float hi = floor(word * (1.0 / 4096.0));
    return vec2(hi, word - hi * 4096.0) * (1.0 / 4095.0);
}

float local_pack(vec2 v) {
    return floor(clamp(v.x, 0.0, 1.0) * 4095.0 + 0.5) * 4096.0 + floor(clamp(v.y, 0.0, 1.0) * 4095.0 + 0.5);
}

uniform int rt_local_mask; // pass 2: bit i = slot i was traced this frame (else its history is held)
uniform int rt_local_fresh; // pass 2: bit i = slot i is a transient light (muzzle flash): no history, the current value

vec2 local_blend(vec2 hist, vec2 cur, float alpha, int bits) {
    return vec2((bits & 1) != 0 ? mix(hist.x, cur.x, alpha) : hist.x, (bits & 2) != 0 ? mix(hist.y, cur.y, alpha) : hist.y);
}
// local_blend with transient (muzzle-flash) slots: a fresh bit takes the current value whole (a flash lasts a few
// frames; history would smear its shadow over the next flash at another place)
vec2 local_blend_fresh(vec2 hist, vec2 cur, float alpha, int bits, int fresh) {
    vec2 blended = local_blend(hist, cur, alpha, bits);
    return vec2((fresh & 1) != 0 ? cur.x : blended.x, (fresh & 2) != 0 ? cur.y : blended.y);
}

// Motion vectors (phase 6, rt_prepass.frag frag_velocity): .xy = uv now minus uv last frame (mesh and
// camera motion), .z = the point's view depth last frame (-1: behind the previous camera), .w = 1 where
// the prepass wrote it. rt_velocity_valid 0 (no target): the camera-only reprojection of the static world.
uniform sampler2D rt_velocity;
uniform int rt_velocity_valid;

// Where this pixel's surface point was last frame: prev_uv and its view depth then. 0 = nowhere usable.
// With a velocity the moving meshes reproject onto themselves, so their history can stay longer; the
// static world gets the same answer either way (velocity = camera motion).
// Avoids world_at() on pixels with a valid motion vector.
bool reproject_lazy(ivec2 px, float depth, out vec2 prev_uv, out float view_depth, out bool moved) {
    moved = false;
    if (rt_velocity_valid != 0) {
        vec4 v = texelFetch(rt_velocity, px, 0);
        if (v.w > 0.5) {
            if (v.z <= 0.0) return false;
            prev_uv = uv - v.xy;
            view_depth = v.z;
            moved = true;
            return all(greaterThanEqual(prev_uv, vec2(0.0))) && all(lessThanEqual(prev_uv, vec2(1.0)));
        }
    }
    vec3 pos = world_at(uv, depth);
    vec4 prev_clip = previous_view_projection * vec4(pos, 1.0);
    if (prev_clip.w <= 0.0) return false;
    view_depth = prev_clip.w;
    prev_uv = prev_clip.xy / prev_clip.w * 0.5 + 0.5;
    return all(greaterThanEqual(prev_uv, vec2(0.0))) && all(lessThanEqual(prev_uv, vec2(1.0)));
}

float view_depth_from_hw(float depth) {
    vec2 clip_xy = uv * 2.0 - 1.0;
    float clip_z = depth * 2.0 - 1.0;
    float world_w = inverse_view_projection[0][3] * clip_xy.x + inverse_view_projection[1][3] * clip_xy.y
                  + inverse_view_projection[2][3] * clip_z + inverse_view_projection[3][3];
    return 1.0 / max(world_w, 1e-6);
}

// History a pixel may keep: 32 frames on the static world; a dynamic mesh (prepass normal.w) 16 when its
// motion vector carried the history along, 4 when only the camera was reprojected (the old policy).
float max_history(float dynamic_flag, bool moved) {
    if (dynamic_flag <= 0.5) return 32.0;
    return moved ? 16.0 : 4.0;
}

void main() {
    ivec2 rt_size = textureSize(rt_input, 0);
    ivec2 rt_max = rt_size - 1;
    ivec2 px = clamp(ivec2(gl_FragCoord.xy), ivec2(0), rt_max);
    vec4 current = texelFetch(rt_input, px, 0);

    // Spatial pass 1: single 2D 5-tap cross filter (cuts filter_fbo[1] pass and halves spatial taps).
    if (pass == 1) {
        if (current.b <= 0.0) {
            frag_out = current;
            return;
        }
        vec3 n = texelFetch(rt_normal, px, 0).xyz;
        float center_depth = current.b;
        float depth_k = -1.44269504 / max(center_depth * 0.02, 1e-3);
        const ivec2 offs[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
        if (filter_mask.y <= 0.0) {
            float sum = current.r * 0.5;
            float weight_sum = 0.5;
            for (int i = 0; i < 4; i++) {
                ivec2 spx = clamp(px + offs[i] * step_size, ivec2(0), rt_max);
                vec4 s = texelFetch(rt_input, spx, 0);
                if (s.b <= 0.0) continue;
                float depth_diff = abs(s.b - center_depth);
                vec3 sn = texelFetch(rt_normal, spx, 0).xyz;
                float dot_n = max(dot(n, sn), 0.0);
                float d2 = dot_n * dot_n;
                float d4 = d2 * d2;
                float d8 = d4 * d4;
                float d16 = d8 * d8;
                float w = 0.125 * exp2(depth_diff * depth_k) * d16;
                sum += s.r * w;
                weight_sum += w;
            }
            float filtered = weight_sum > 0.0 ? sum / weight_sum : current.r;
            frag_out = vec4(mix(current.r, filtered, filter_mask.x), current.g, current.ba);
        } else if (filter_mask.x <= 0.0) {
            float sum = current.g * 0.5;
            float weight_sum = 0.5;
            for (int i = 0; i < 4; i++) {
                ivec2 spx = clamp(px + offs[i] * step_size, ivec2(0), rt_max);
                vec4 s = texelFetch(rt_input, spx, 0);
                if (s.b <= 0.0) continue;
                float depth_diff = abs(s.b - center_depth);
                vec3 sn = texelFetch(rt_normal, spx, 0).xyz;
                float dot_n = max(dot(n, sn), 0.0);
                float d2 = dot_n * dot_n;
                float d4 = d2 * d2;
                float w = 0.125 * exp2(depth_diff * depth_k * 0.5) * d4;
                sum += s.g * w;
                weight_sum += w;
            }
            float filtered = weight_sum > 0.0 ? sum / weight_sum : current.g;
            frag_out = vec4(current.r, mix(current.g, filtered, filter_mask.y), current.ba);
        } else {
            vec2 sum = current.rg * 0.5;
            vec2 weight_sum = vec2(0.5);
            for (int i = 0; i < 4; i++) {
                ivec2 spx = clamp(px + offs[i] * step_size, ivec2(0), rt_max);
                vec4 s = texelFetch(rt_input, spx, 0);
                if (s.b <= 0.0) continue;
                float depth_diff = abs(s.b - center_depth);
                vec3 sn = texelFetch(rt_normal, spx, 0).xyz;
                float dot_n = max(dot(n, sn), 0.0);
                float d2 = dot_n * dot_n;
                float d4 = d2 * d2;
                float d8 = d4 * d4;
                float d16 = d8 * d8;
                float e_ao = exp2(depth_diff * depth_k * 0.5);
                float e_vis = e_ao * e_ao;
                vec2 w = 0.125 * vec2(e_vis * d16, e_ao * d4);
                sum += s.rg * w;
                weight_sum += w;
            }
            vec2 filtered = vec2(weight_sum.x > 0.0 ? sum.x / weight_sum.x : current.r, weight_sum.y > 0.0 ? sum.y / weight_sum.y : current.g);
            frag_out = vec4(mix(current.rg, filtered, filter_mask), current.ba);
        }
        return;
    }

    float depth = texelFetch(rt_depth, px, 0).r;
    if (depth >= 1.0) {
        frag_out = pass == 0 ? vec4(current.rg, 0.0, 0.0) : current;
        return;
    }

    if (pass == 2) {
        vec2 prev_uv;
        float view_depth;
        bool moved;
        frag_out = current;
        if (history_valid != 0 && reproject_lazy(px, depth, prev_uv, view_depth, moved)) { // motion vectors (phase 6)
            vec4 main_hist = texture(rt_history_main, prev_uv);
            float tolerance = 0.01 * view_depth + 0.2;
            if (main_hist.a > 0.0 && abs(main_hist.b - view_depth) < tolerance) {
                float dyn_flag = texelFetch(rt_normal, px, 0).w;
                float history_length = min(main_hist.a, max_history(dyn_flag, moved));
                float alpha = 1.0 / (history_length + 1.0);
                // the history was written with nearest sampling in mind: fetch the texel the
                // reprojected point falls in, filtering packed values would mix the lights
                vec4 hist = texelFetch(rt_history, clamp(ivec2(prev_uv / rt_texel), ivec2(0), rt_max), 0);
                // a slot not traced this frame (rt_local_mask, round robin) keeps its history as is
                vec4 blended;
                blended.x = local_pack(local_blend_fresh(local_unpack(hist.x), local_unpack(current.x), alpha, rt_local_mask, rt_local_fresh));
                blended.y = local_pack(local_blend_fresh(local_unpack(hist.y), local_unpack(current.y), alpha, rt_local_mask >> 2, rt_local_fresh >> 2));
                blended.z = local_pack(local_blend_fresh(local_unpack(hist.z), local_unpack(current.z), alpha, rt_local_mask >> 4, rt_local_fresh >> 4));
                blended.w = local_pack(local_blend_fresh(local_unpack(hist.w), local_unpack(current.w), alpha, rt_local_mask >> 6, rt_local_fresh >> 6));
                frag_out = blended;
            }
        }
        return;
    }

    vec2 prev_uv;
    float view_depth;
    bool moved;
    float history_length = 0.0;
    vec2 value = current.rg;
    if (history_valid != 0 && reproject_lazy(px, depth, prev_uv, view_depth, moved)) { // motion vectors (phase 6)
        vec4 hist = texture(rt_history, prev_uv);
        // the same surface: the stored view depth matches what this point had last frame
        float tolerance = 0.01 * view_depth + 0.2;
        if (hist.a > 0.0 && abs(hist.b - view_depth) < tolerance) {
            float dyn_flag = texelFetch(rt_normal, px, 0).w;
            history_length = min(hist.a, max_history(dyn_flag, moved)); // dynamic pixels forget faster
            if (current.r < 0.0 && current.g < 0.0) {
                // 6 of 8 static 8x8 tiles skip both sun and AO rays: keep history without the 3x3 loop.
                float view_depth_now = view_depth_from_hw(depth);
                frag_out = vec4(hist.rg, view_depth_now, min(history_length, 32.0));
                return;
            }
            // A shadow sweeping over a static surface (a walking player's) reprojects perfectly and
            // still trails: the surface's history holds the old visibility. Clamp the history's R to
            // the 3x3 neighbourhood of this frame's sun visibility (0 / 1 per pixel): inside a lit or
            // shadowed area the neighbourhood agrees and the history snaps to it, in a penumbra it
            // spans [0, 1] and clamps nothing (the soft edge keeps accumulating). AO (G) is too noisy
            // at a few samples for the same treatment and keeps its full history.
            float vis_min = 1.0, vis_max = 0.0, vis_n = 0.0;
            if (current.r >= 0.0) { vis_min = current.r; vis_max = current.r; vis_n = 1.0; }
            float ao_sum = 0.0, ao_sq = 0.0, ao_n = 0.0;
            if (rt_ao_gradient != 0 && current.g >= 0.0) { ao_sum = current.g; ao_sq = current.g * current.g; ao_n = 1.0; }
            for (int y = -1; y <= 1; y++) {
                for (int x = -1; x <= 1; x++) {
                    if (x == 0 && y == 0) continue;
                    ivec2 spx = clamp(px + ivec2(x, y), ivec2(0), rt_max);
                    if (texelFetch(rt_depth, spx, 0).r >= 1.0) continue;
                    vec2 v = texelFetch(rt_input, spx, 0).rg;
                    if (v.r >= 0.0) {
                        vis_min = min(vis_min, v.r);
                        vis_max = max(vis_max, v.r);
                        vis_n += 1.0;
                    }
                    if (rt_ao_gradient != 0 && v.g >= 0.0) { ao_sum += v.g; ao_sq += v.g * v.g; ao_n += 1.0; }
                }
            }
            float hist_vis = vis_n > 0.0 ? clamp(hist.r, vis_min, vis_max) : hist.r;
            if (hist_vis != hist.r) history_length = min(history_length, 4.0); // a clamped history is a young one
            float hist_ao = hist.g;
            if (ao_n >= 3.0 && rt_ao_gradient != 0) {
                float mean = ao_sum / ao_n;
                float sigma = sqrt(max(ao_sq / ao_n - mean * mean, 0.0));
                float band = 2.0 * sigma + 0.08;
                float clipped = clamp(hist.g, mean - band, mean + band);
                if (abs(clipped - hist.g) > 0.02) history_length = min(history_length, 4.0);
                hist_ao = clipped;
            }
            float alpha = 1.0 / (history_length + 1.0);
            value = mix(vec2(hist_vis, hist_ao), current.rg, alpha);
            if (current.r < 0.0) value.x = hist.r;
            // Box Office specular occlusion at rtMode 1 (rt_trace.frag rt_sky_vis 2): G < 0 = not traced this
            // frame (a quarter of the pixels are, rotating): the history's value stands
            if (current.g < 0.0) value.y = hist.g;
        }
    }
    if (value.x < 0.0) {
        float fill = 0.0, fill_n = 0.0;
        for (int k = 0; k < 8; k++) {
            ivec2 off = k == 0 ? ivec2(-8, 0) : k == 1 ? ivec2(8, 0) : k == 2 ? ivec2(0, -8) : k == 3 ? ivec2(0, 8)
                      : k == 4 ? ivec2(-8, -8) : k == 5 ? ivec2(8, -8) : k == 6 ? ivec2(-8, 8) : ivec2(8, 8);
            ivec2 spx = clamp(px + off, ivec2(0), rt_max);
            if (texelFetch(rt_depth, spx, 0).r >= 1.0) continue;
            float g = texelFetch(rt_input, spx, 0).r;
            if (g < 0.0) continue;
            fill += g;
            fill_n += 1.0;
        }
        if (fill_n <= 0.0) {
            for (int k = 0; k < 6; k++) {
                ivec2 off = k == 0 ? ivec2(-16, 0) : k == 1 ? ivec2(16, 0)
                          : k == 2 ? ivec2(-16, -8) : k == 3 ? ivec2(16, -8)
                          : k == 4 ? ivec2(-16, 8) : ivec2(16, 8);
                ivec2 spx = clamp(px + off, ivec2(0), rt_max);
                if (texelFetch(rt_depth, spx, 0).r >= 1.0) continue;
                float g = texelFetch(rt_input, spx, 0).r;
                if (g < 0.0) continue;
                fill += g;
                fill_n += 1.0;
            }
        }
        value.x = fill_n > 0.0 ? fill / fill_n : 1.0;
    }
    if (value.y < 0.0) {
        // untraced without a history (reset, disocclusion) at rtMode 1's opt-in sky-visibility ray (8 x 8 cells, a
        // quarter traced each frame): the pixels one cell away that were traced stand in, else open until a ray lands
        float fill = 0.0, fill_n = 0.0;
        for (int k = 0; k < 4; k++) {
            ivec2 off = k == 0 ? ivec2(-8, 0) : k == 1 ? ivec2(8, 0) : k == 2 ? ivec2(0, -8) : ivec2(0, 8);
            ivec2 spx = clamp(px + off, ivec2(0), rt_max);
            if (texelFetch(rt_depth, spx, 0).r >= 1.0) continue;
            float g = texelFetch(rt_input, spx, 0).g;
            if (g < 0.0) continue;
            fill += g;
            fill_n += 1.0;
        }
        value.y = fill_n > 0.0 ? fill / fill_n : 1.0;
    }
    float view_depth_now = view_depth_from_hw(depth);
    frag_out = vec4(value, view_depth_now, min(history_length + 1.0, 32.0));
}
