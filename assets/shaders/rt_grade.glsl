// Cinematic grade (client/src/rt/rt_grade.c, rt.h "Cinematic colour pipeline"): analytical day/night curve and
// vignette on the final display colour (replaces the 32^3 3D LUT texture fetch). Included by scene_composite.frag
// and rt_sharpen.frag. grade_on false (the Custom preset, rtMode 0) returns the colour untouched.
uniform bool grade_on;
uniform float grade_day;           // sky_physical_day()
uniform float grade_warmth;        // sky_physical_warmth()
uniform float grade_vignette;      // RT_GRADE_VIGNETTE
uniform float grade_aspect;        // output width / height

vec3 rt_grade_sat(vec3 c, float amount) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return l + (c - l) * amount;
}

vec3 rt_grade(vec3 color, vec2 uv) {
    if (!grade_on) return color;
    vec3 c = clamp(color, 0.0, 1.0);
    vec3 d = c;
    if (grade_day > 0.0) {
        vec3 s = c * c * (3.0 - 2.0 * c);
        d = mix(c, s, 0.3);
        float l = dot(d, vec3(0.2126, 0.7152, 0.0722));
        vec3 cool_s = vec3(-0.014, 0.0, 0.021) * (1.0 - grade_warmth) * (1.0 - l);
        vec3 warm_h = vec3(0.056, 0.0, -0.084) * l;
        d *= 1.0 + cool_s + warm_h;
        d = l + (d - l) * 1.15;
        d = 0.025 + d * 0.975;
    }
    vec3 ni = c;
    if (grade_day < 1.0) {
        ni = pow(max(c, vec3(0.0)), vec3(1.12));
        float mx = max(ni.r, max(ni.g, ni.b));
        float mn = min(ni.r, min(ni.g, ni.b));
        ni = rt_grade_sat(ni, 1.0 + 0.3 * smoothstep(0.15, 0.6, mx - mn));
    }
    c = clamp(mix(ni, d, grade_day), 0.0, 1.0);
    vec2 p = (uv - 0.5) * vec2(grade_aspect, 1.0);
    vec2 h = vec2(grade_aspect, 1.0) * 0.5;
    float r2 = dot(p, p) / dot(h, h); // 1 in the corners
    c *= 1.0 - grade_vignette * smoothstep(0.35, 1.0, r2);
    return c;
}
