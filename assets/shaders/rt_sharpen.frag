#version 450 core
// Contrast-adaptive sharpening (Box Office-only rtSharpen, render_target.c), the second pass after rt_upscale.frag
// (or straight on the TAA resolve when the scene is not scaled). Written from the published description of AMD
// FidelityFX FSR 1's RCAS (no FSR source used): a 5-tap cross whose negative lobe is the largest one that keeps
// the result inside the neighbourhood's [min, max] (so it cannot ring or clip), capped at 0.1875 and scaled by
// `sharpness`. Bloom (added after, so the glow is not sharpened) and the saturationn / hue CSS filter step of
// scene_composite.frag follow, then the window gets the result.
out vec4 frag_color;

uniform sampler2D source;      // rt_upscale's output (window size) or the scene / TAA resolve (texture unit 0)
uniform float sharpness;       // 0..1: exp2(-stops) of the chosen level
uniform sampler2D bloom;       // texture unit 1, level 0 of the bloom chain
uniform float bloom_strength;  // 0 = no bloom
uniform vec2 output_size;      // window framebuffer size (bloom is sampled by window uv)
uniform bool filtered;
uniform mat3 saturate_matrix;
uniform mat3 hue_matrix;

#include "rt_grade.glsl"

vec3 fetch(ivec2 p, ivec2 limit) {
    return min(texelFetch(source, clamp(p, ivec2(0), limit), 0).rgb, vec3(1.0));
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 limit = textureSize(source, 0) - 1;
    vec3 e = fetch(p, limit);
    // 2-tap bilinear unsharp mask (replaces 5 texelFetch + per-channel RCAS).
    vec2 inv_s = 1.0 / vec2(limit + 1);
    vec3 bl = min(texture(source, (vec2(p) + vec2(1.0)) * inv_s).rgb, vec3(1.0));
    vec3 color = e + (e - bl) * (sharpness * 0.5);
    color = clamp(color, 0.0, 1.0);

    vec2 out_uv = gl_FragCoord.xy / output_size;
    if (bloom_strength > 0.0) color += texture(bloom, out_uv).rgb * bloom_strength;
    color = rt_grade(color, out_uv); // Cinematic: LUT + vignette
    if (filtered) {
        color = clamp(saturate_matrix * color, 0.0, 1.0);
        color = clamp(hue_matrix * color, 0.0, 1.0);
    }
    frag_color = vec4(color, 1.0);
}
