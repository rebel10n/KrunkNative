#version 450 core
layout (location = 0) in vec3 v_pos;
layout (location = 1) in vec2 v_tex_coord;
// three.js vertexColors (ladders, prefab.c): only read when the material sets use_vertex_color
layout (location = 2) in vec3 v_color;
// glTF vertex normals (gltf.c): only read when the material sets use_vertex_normal
layout (location = 3) in vec3 v_normal;
// Per-instance column-major model matrix and material attributes (scene.c instanced static cubes):
// only read when use_instancing is true.
layout (location = 4) in vec4 v_inst_col0;
layout (location = 5) in vec4 v_inst_col1;
layout (location = 6) in vec4 v_inst_col2;
layout (location = 7) in vec4 v_inst_col3;
// xyz = uv_size, w = float((rt_bevel_faces & 63) | (use_color_gradient ? 64 : 0))
layout (location = 8) in vec4 v_inst_uv_bevel;
layout (location = 9) in vec4 v_inst_color;
layout (location = 10) in vec4 v_inst_color_bottom;

out vec2 tex_coord;
out vec3 world_pos;
out vec3 world_normal;
out vec3 local_pos;
out float view_depth;
out vec4 shadow_coord;
out float vertex_shade;
out vec3 vertex_color;
out vec4 clip_pos; // WP-F skin projection (render.js vTexCoords): the clip-space position
flat out int face_idx;
flat out vec3 obj_scale;
flat out vec4 inst_uv_bevel;
flat out vec4 inst_color;
flat out vec4 inst_color_bottom;
// First 3 rows of the affine model matrix for instanced RT bevel/detail/crease in basic.frag
flat out vec4 inst_r0;
flat out vec4 inst_r1;
flat out vec4 inst_r2;

uniform mat4 transform;
uniform mat4 camera_world_inverse;
uniform mat4 camera_projection;
uniform mat4 shadow_matrix; // sun shadow: world -> [0,1] shadow-map coords (shadow.c)

// Krunker liquids (55.js render, objectAnim): vertex z = wHeight * sin(index / 5 + liquidVal * wSpeed / 4)
uniform float wave_height;   // 0: no waves
uniform float wave_speed;
uniform float liquid_value;  // liquidVal at the last 50 ms liquid update
// THREE.Sprite (map-G: SPRITE, "msp" sprites): the XY unit quad is laid out in view space around
// the transformed origin, scaled by the transform's x / y axis lengths (sizeAttenuation true)
uniform bool sprite;
uniform bool use_vertex_normal;
uniform bool use_instancing;

void main() {
    tex_coord = v_tex_coord;
    vertex_color = v_color;
    local_pos = v_pos; // unit cube/plane position, for the Krunker UV modes in basic.frag
    face_idx = gl_VertexID / 4; // cube face (4 vertices per face, see loaders.c cube_vertices)
    // noise-plane bumps (31.js generatePlane noise): raised vertices (z >= 1) carry the darker colour
    vertex_shade = v_pos.z >= 1.0 ? 1.0 : 0.0;

    vec3 position = v_pos;
    if (wave_height != 0.0) position.z += wave_height * sin(float(gl_VertexID) / 5.0 + liquid_value * wave_speed / 4.0);

    mat4 model = use_instancing ? mat4(v_inst_col0, v_inst_col1, v_inst_col2, v_inst_col3) : transform;
    inst_uv_bevel = v_inst_uv_bevel;
    inst_color = v_inst_color;
    inst_color_bottom = v_inst_color_bottom;
    inst_r0 = vec4(model[0].x, model[1].x, model[2].x, model[3].x);
    inst_r1 = vec4(model[0].y, model[1].y, model[2].y, model[3].y);
    inst_r2 = vec4(model[0].z, model[1].z, model[2].z, model[3].z);
    vec4 transformed_pos = model * vec4(position, 1.0);
    vec4 view_pos = camera_world_inverse * transformed_pos;
    obj_scale = vec3(length(model[0].xyz), length(model[1].xyz), length(model[2].xyz));
    if (sprite) {
        vec2 scale = obj_scale.xy;
        view_pos = camera_world_inverse * model * vec4(0.0, 0.0, 0.0, 1.0);
        view_pos.xy += position.xy * scale;
        transformed_pos = inverse(camera_world_inverse) * view_pos;
    }
    world_pos = transformed_pos.xyz;
    // Cofactor matrix preserves normal direction under non-uniform scale without calling inverse();
    // flip sign when determinant is negative so mirrored meshes keep outward normals.
    world_normal = vec3(0.0);
    if (use_vertex_normal) {
        mat3 m = mat3(model);
        vec3 c0 = cross(m[1], m[2]);
        vec3 c1 = cross(m[2], m[0]);
        vec3 c2 = cross(m[0], m[1]);
        float det = dot(m[0], c0);
        vec3 wn = mat3(c0, c1, c2) * v_normal;
        float len2 = dot(wn, wn);
        if (det != 0.0 && len2 > 1e-20) world_normal = (det < 0.0 ? -wn : wn) * inversesqrt(len2);
    }
    shadow_coord = shadow_matrix * transformed_pos;
    view_depth = -view_pos.z; // three.js fogDepth = -mvPosition.z (view-space depth, not distance)
    gl_Position = camera_projection * view_pos;
    clip_pos = gl_Position;
}
