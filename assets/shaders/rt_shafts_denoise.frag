#version 450 core
// Ray tracing: temporal accumulation of volumetric sun shafts (client/src/rt/rt_pass.c, rtShafts).
// rt_shafts.frag skips 3 of 4 8x8 tiles each frame with sentinel R < 0.0; use texelFetch so linear
// filtering on g_shafts.texture cannot bleed the sentinel across tile borders.
uniform sampler2D rt_input;
uniform sampler2D rt_history;
uniform mat4 inverse_view_projection;
uniform mat4 previous_view_projection;
uniform vec3 camera_position;
uniform int history_valid;
uniform vec2 rt_texel;

in vec2 uv;
out vec4 frag_out;

vec3 world_at(vec2 at, float depth) {
    vec4 clip = vec4(at * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 world = inverse_view_projection * clip;
    return world.xyz / world.w;
}

// Average active 8x8 tile neighbours when a skipped tile has no valid history (startup or disocclusion).
vec3 tile_fill(ivec2 px, ivec2 sz, vec3 fallback) {
    const ivec2 offs[14] = ivec2[14](
        ivec2(-8, 0), ivec2(8, 0), ivec2(0, -8), ivec2(0, 8),
        ivec2(-8, -8), ivec2(8, -8), ivec2(-8, 8), ivec2(8, 8),
        ivec2(-16, 0), ivec2(16, 0), ivec2(-16, -8), ivec2(16, -8),
        ivec2(-16, 8), ivec2(16, 8)
    );
    vec3 sum = vec3(0.0);
    float cnt = 0.0;
    for (int i = 0; i < 14; i++) {
        ivec2 q = clamp(px + offs[i], ivec2(0), sz - ivec2(1));
        vec4 s = texelFetch(rt_input, q, 0);
        if (s.r >= 0.0) {
            sum += s.rgb;
            cnt += 1.0;
        }
    }
    return cnt > 0.0 ? sum / cnt : fallback;
}

void main() {
    ivec2 sz = textureSize(rt_input, 0);
    ivec2 px = clamp(ivec2(gl_FragCoord.xy), ivec2(0), sz - ivec2(1));
    vec4 current = texelFetch(rt_input, px, 0);
    bool skipped = current.r < 0.0;
    if (history_valid != 0) {
        vec3 dir = normalize(world_at(uv, 0.5) - camera_position);
        vec3 end = camera_position + dir * current.a;
        vec4 prev = previous_view_projection * vec4(end, 1.0);
        if (prev.w > 1e-4) {
            vec2 prev_uv = prev.xy / prev.w * 0.5 + 0.5;
            if (all(greaterThanEqual(prev_uv, vec2(0.0))) && all(lessThanEqual(prev_uv, vec2(1.0)))) {
                vec4 previous = texture(rt_history, prev_uv);
                // Reject history from a different surface or sky depth across silhouettes.
                if (abs(previous.a - current.a) <= 0.1 * max(current.a, 1.0)) {
                    if (skipped) {
                        frag_out = vec4(previous.rgb, current.a);
                        return;
                    }
                    vec3 cur_rgb = current.rgb;
                    vec3 lo = cur_rgb, hi = cur_rgb;
                    for (int y = -1; y <= 1; y++) {
                        for (int x = -1; x <= 1; x++) {
                            ivec2 q = clamp(px + ivec2(x, y), ivec2(0), sz - ivec2(1));
                            vec4 s = texelFetch(rt_input, q, 0);
                            if (s.r >= 0.0) {
                                lo = min(lo, s.rgb);
                                hi = max(hi, s.rgb);
                            }
                        }
                    }
                    vec3 history = clamp(previous.rgb, lo, hi);
                    // 1/4 weight per refreshed frame keeps shadow response crisp across the 8-frame tile rotation.
                    frag_out = vec4(mix(history, cur_rgb, 0.25), current.a);
                    return;
                }
            }
        }
    }
    // Only run tile_fill when a skipped tile has no valid history (startup or disocclusion).
    vec3 cur_rgb = skipped ? tile_fill(px, sz, vec3(0.0)) : current.rgb;
    frag_out = vec4(cur_rgb, current.a);
}
