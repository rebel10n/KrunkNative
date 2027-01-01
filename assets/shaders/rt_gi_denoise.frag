#version 450 core
// Ray tracing GI denoiser (client/src/rt/rt_pass.c, RT_EFFECT_GI), rt_denoise.frag's scheme for the
// rgb radiance of rt_gi.frag (one cosine-weighted sample per pixel and frame is far too noisy alone):
//   pass 0  temporal: reproject this pixel into the previous frame (the prepass motion vector when it
//           was written, else the previous camera), blend the GI history where the main denoiser's
//           history (rt_depth_history.b: the stored view depth) says it is the same surface; 32 frames
//           on the static world, 16 on a moving mesh with a motion vector, 4 without. Writes (rgb,
//           a history length).
//   pass 1  spatial: one 5x5 a-trous step (uniform `step_size`) with depth / normal edge stops only:
//           bounce light is low frequency, so the driver runs three widening steps (1, 2, 4).
uniform sampler2D rt_input;         // pass 0: rt_gi's output; pass 1: the previous level
uniform sampler2D rt_history;       // pass 0: the GI history
uniform sampler2D rt_depth_history; // pass 0: the main denoiser's previous history (b = view depth, a = length)
uniform sampler2D rt_depth;
uniform sampler2D rt_normal;        // xyz normal, w = dynamic flag
uniform sampler2D rt_velocity;      // prepass motion vector (rt_denoise.frag's layout)
uniform int rt_velocity_valid;
uniform mat4 inverse_view_projection;
uniform mat4 previous_view_projection;
uniform vec3 camera_position;
uniform int pass;
uniform int step_size;
uniform int history_valid;
uniform int rt_gi_gradient;         // pass 0: 1 = clip the history to this frame's 3x3 band (KRUNKNATIVE_RT_NO_GRADIENT=1 off)
uniform vec2 rt_texel;

in vec2 uv;
out vec4 frag_out;

vec3 world_at(vec2 at, float depth) {
    vec4 clip = vec4(at * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 world = inverse_view_projection * clip;
    return world.xyz / world.w;
}

// rt_denoise.frag reproject(): where this pixel's surface point was last frame; skips world_at when velocity is valid.
bool reproject_lazy(ivec2 rt_px, float depth, out vec2 prev_uv, out float view_depth, out bool moved) {
    moved = false;
    if (rt_velocity_valid != 0) {
        vec4 v = texelFetch(rt_velocity, rt_px, 0);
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

float max_history(float dynamic_flag, bool moved) {
    if (dynamic_flag <= 0.5) return 32.0;
    return moved ? 16.0 : 4.0;
}

void main() {
    ivec2 gi_size = textureSize(rt_input, 0);
    ivec2 rt_size = textureSize(rt_depth, 0);
    ivec2 gi_max = gi_size - 1;
    ivec2 rt_max = rt_size - 1;
    ivec2 gi_px = clamp(ivec2(gl_FragCoord.xy), ivec2(0), gi_max);
    ivec2 scale = max(rt_size / gi_size, ivec2(1));
    ivec2 c_rt = clamp(gi_px * scale, ivec2(0), rt_max);

    if (pass == 0) {
        vec4 current = texelFetch(rt_input, gi_px, 0);
        float depth = texelFetch(rt_depth, c_rt, 0).r;
        if (depth >= 1.0) {
            frag_out = vec4(0.0);
            return;
        }
        bool current_skipped = current.a < 0.0;
        vec2 prev_uv;
        float view_depth;
        bool moved;
        float history_length = 0.0;
        vec3 value = current.rgb;
        bool used_history = false;
        if (history_valid != 0 && reproject_lazy(c_rt, depth, prev_uv, view_depth, moved)) {
            vec4 hist = texture(rt_history, prev_uv);
            vec4 main_hist = texture(rt_depth_history, prev_uv);
            float tolerance = 0.01 * view_depth + 0.2;
            if (hist.a > 0.0 && main_hist.a > 0.0 && abs(main_hist.b - view_depth) < tolerance) {
                used_history = true;
                float dyn_flag = texelFetch(rt_normal, c_rt, 0).w;
                history_length = min(hist.a, max_history(dyn_flag, moved));
                vec3 h = hist.rgb;
                if (current_skipped) {
                    // Co-phased 8x8 static tile skip: keep reprojected history verbatim.
                    value = h;
                } else {
                    if (rt_gi_gradient != 0) {
                        // temporal gradient (rt_denoise.frag's AO clip, per channel): this frame's 3x3 GI mean and spread;
                        // skip untraced (a < 0.0) neighbors so skipped 8x8 tile borders never pull the mean toward 0.
                        vec3 s = current.rgb, sq = current.rgb * current.rgb;
                        float n_ok = 1.0;
                        for (int y = -1; y <= 1; y++) {
                            for (int x = -1; x <= 1; x++) {
                                if (x == 0 && y == 0) continue;
                                ivec2 spx = clamp(gi_px + ivec2(x, y), ivec2(0), gi_max);
                                ivec2 srt = clamp(spx * scale, ivec2(0), rt_max);
                                if (texelFetch(rt_depth, srt, 0).r >= 1.0) continue;
                                vec4 c = texelFetch(rt_input, spx, 0);
                                if (c.a < 0.0) continue;
                                s += c.rgb;
                                sq += c.rgb * c.rgb;
                                n_ok += 1.0;
                            }
                        }
                        if (n_ok >= 3.0) {
                            vec3 mean = s / n_ok;
                            vec3 sigma = sqrt(max(sq / n_ok - mean * mean, vec3(0.0)));
                            vec3 band = 2.5 * sigma + 0.1 * mean + 0.01;
                            vec3 clipped = clamp(h, mean - band, mean + band);
                            if (any(greaterThan(abs(clipped - h), 0.05 * mean + 0.01))) history_length = min(history_length, 4.0);
                            h = clipped;
                        }
                    }
                    value = mix(h, current.rgb, 1.0 / (history_length + 1.0));
                }
            }
        }
        if (current_skipped && !used_history) {
            // Skipped tile with no valid history (reset or depth disocclusion): fill from valid active 3x3 neighbors,
            // then cardinal +-8 texel neighbors, then diagonal (+-8, +-8) neighbors for the opposite cell of 1-of-4
            // rotating tiles so skipped tile interiors never write black.
            vec3 fill_sum = vec3(0.0);
            float fill_n = 0.0;
            for (int y = -1; y <= 1; y++) {
                for (int x = -1; x <= 1; x++) {
                    if (x == 0 && y == 0) continue;
                    ivec2 spx = clamp(gi_px + ivec2(x, y), ivec2(0), gi_max);
                    ivec2 srt = clamp(spx * scale, ivec2(0), rt_max);
                    if (texelFetch(rt_depth, srt, 0).r >= 1.0) continue;
                    vec4 c = texelFetch(rt_input, spx, 0);
                    if (c.a < 0.0) continue;
                    fill_sum += c.rgb;
                    fill_n += 1.0;
                }
            }
            if (fill_n <= 0.0) {
                for (int k = 0; k < 4; k++) {
                    ivec2 off = k == 0 ? ivec2(-8, 0) : k == 1 ? ivec2(8, 0) : k == 2 ? ivec2(0, -8) : ivec2(0, 8);
                    ivec2 spx = clamp(gi_px + off, ivec2(0), gi_max);
                    ivec2 srt = clamp(spx * scale, ivec2(0), rt_max);
                    if (texelFetch(rt_depth, srt, 0).r >= 1.0) continue;
                    vec4 c = texelFetch(rt_input, spx, 0);
                    if (c.a < 0.0) continue;
                    fill_sum += c.rgb;
                    fill_n += 1.0;
                }
            }
            if (fill_n <= 0.0) {
                for (int k = 0; k < 4; k++) {
                    ivec2 off = k == 0 ? ivec2(-8, -8) : k == 1 ? ivec2(8, -8) : k == 2 ? ivec2(-8, 8) : ivec2(8, 8);
                    ivec2 spx = clamp(gi_px + off, ivec2(0), gi_max);
                    ivec2 srt = clamp(spx * scale, ivec2(0), rt_max);
                    if (texelFetch(rt_depth, srt, 0).r >= 1.0) continue;
                    vec4 c = texelFetch(rt_input, spx, 0);
                    if (c.a < 0.0) continue;
                    fill_sum += c.rgb;
                    fill_n += 1.0;
                }
            }
            if (fill_n <= 0.0) {
                for (int k = 0; k < 6; k++) {
                    ivec2 off = k == 0 ? ivec2(-16, 0) : k == 1 ? ivec2(16, 0)
                              : k == 2 ? ivec2(-16, -8) : k == 3 ? ivec2(16, -8)
                              : k == 4 ? ivec2(-16, 8) : ivec2(16, 8);
                    ivec2 spx = clamp(gi_px + off, ivec2(0), gi_max);
                    ivec2 srt = clamp(spx * scale, ivec2(0), rt_max);
                    if (texelFetch(rt_depth, srt, 0).r >= 1.0) continue;
                    vec4 c = texelFetch(rt_input, spx, 0);
                    if (c.a < 0.0) continue;
                    fill_sum += c.rgb;
                    fill_n += 1.0;
                }
            }
            if (fill_n > 0.0) value = fill_sum / fill_n;
            history_length = 0.0;
        }
        float out_hist = current_skipped && used_history ? min(history_length, 32.0) : min(history_length + 1.0, 32.0);
        frag_out = vec4(value, out_hist);
    } else {
        // Separable 1D 5-tap a-trous (pass 1 = horizontal, pass 2 = vertical): exact 5x5 outer product
        // [1,4,6,4,1]/16 with 4 neighbor taps per pass instead of 8 in 2D 3x3.
        float c_d = texelFetch(rt_depth, c_rt, 0).r;
        if (c_d >= 1.0) {
            frag_out = vec4(0.0);
            return;
        }
        float inv_w_z = inverse_view_projection[2][3];
        float inv_w_w = inverse_view_projection[3][3];
        float center_depth = 1.0 / max((c_d * 2.0 - 1.0) * inv_w_z + inv_w_w, 1e-6);
        vec4 current = texelFetch(rt_input, gi_px, 0);
        vec3 n = texelFetch(rt_normal, c_rt, 0).xyz;
        float depth_k = -0.72134752 / max(center_depth * 0.03, 1e-3);
        vec3 sum = current.rgb * 0.375;
        float weight_sum = 0.375;
        ivec2 gi_dir = pass == 1 ? ivec2(step_size, 0) : ivec2(0, step_size);
        ivec2 rt_dir = gi_dir * scale;
        const int offs[4] = int[4](-2, -1, 1, 2);
        const float kw[4] = float[4](0.0625, 0.25, 0.25, 0.0625);
        for (int i = 0; i < 4; i++) {
            ivec2 s_gi = clamp(gi_px + gi_dir * offs[i], ivec2(0), gi_max);
            ivec2 s_rt = clamp(c_rt + rt_dir * offs[i], ivec2(0), rt_max);
            float d = texelFetch(rt_depth, s_rt, 0).r;
            if (d >= 1.0) continue;
            float sample_depth = 1.0 / max((d * 2.0 - 1.0) * inv_w_z + inv_w_w, 1e-6);
            float depth_diff = abs(sample_depth - center_depth);
            vec3 sn = texelFetch(rt_normal, s_rt, 0).xyz;
            float dot_n = max(dot(n, sn), 0.0);
            float d2 = dot_n * dot_n;
            float d4 = d2 * d2;
            float w = kw[i] * exp2(depth_diff * depth_k) * d4;
            sum += texelFetch(rt_input, s_gi, 0).rgb * w;
            weight_sum += w;
        }
        frag_out = vec4(weight_sum > 0.0 ? sum / weight_sum : current.rgb, current.a);
    }
}
