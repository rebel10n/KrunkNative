#pragma once
// Krunker v3.1.1 directional sun shadow (render.js initScene/updateLightMap, three.js r121
// BasicShadowMap): one static depth map of the map's shadow casters, seen from the
// DirectionalLight at lightD along g_render_lighting.light_direction, sampled by
// basic.frag for receivers. All tunables live at the top of shadow.c.
//
// GL resources (FBO, depth texture, depth program) belong to this module.
// Texture unit SHADOW_TEXTURE_UNIT is reserved for the shadow map in basic.frag.
#include <client.h>

#define SHADOW_TEXTURE_UNIT 1

// Reads shadowR/shadowD/lightD and the map extents, flags each map object's mesh as
// caster/receiver from its prefab and schedules a shadow map render.
// Call after client_apply_map_lighting() set the light direction.
void shadow_load_map(const Map *map);
// Drops the caster list (the meshes are freed with the map).
void shadow_unload_map(void);
// map-G: re-aim the sun camera after an ENVIRONMENT_ZONE swap (-1 = the map's own shadowR /
// shadowD / lightD), with the direction already in g_render_lighting.
void shadow_environment(int shadow_r, int shadow_d, float light_d);
// v10 skyLight.shadow.normalBias (map "shadowNB" 0..5, world units along the surface normal;
// 0 = v7, which has none). shadow_load_map sets the map's; environment zones set theirs (0).
void shadow_set_normal_bias(float normal_bias);
// shadowsDynamic: a caster for this frame's shadow map only (a player's head / body / legs); call before
// shadow_update, which draws them after the map's casters and forgets them.
void shadow_dynamic_caster(Mesh *mesh);
// shadowsDynamic: every active player's head, body and leg meshes as this frame's casters (no-op when off); with
// highResShad also the arms and gun meshes of a full (third-person) model
void shadow_player_casters(const Client *client);
// input_script's `shadows` probe: the last shadow_player_casters' drawable casters of each active player,
// " <uid>:body=N,arms=N,guns=N" (empty when shadowsDynamic is off or the map has no sun shadow)
void shadow_player_casters_describe(char *out, size_t size);
// Renders the shadow map if it is out of date (every frame with shadowsDynamic). Restores framebuffer, viewport,
// program, VAO, cull/depth/blend state.
void shadow_update(void);
void shadow_mark_dirty(void);
// Brackets the world scene draw: only meshes drawn in between receive shadows
// (the first-person scene and the menu class preview do not).
void shadow_begin_world(void);
void shadow_end_world(void);
// Per-draw receiver uniforms for `mesh` (no-op for programs without them).
void shadow_apply_mesh_uniforms(const Mesh *mesh);
void shadow_fini(void);
// rt_scene.c: the sun shadow pass's casting rule for a mesh: 1 = a map-object mesh that casts
// (shadow_prefab_flags), 0 = a map-object mesh that does not, -1 = not a map object (players, pets,
// builds, script objects: the ray tracer makes those casters itself unless transparent). O(log n).
int shadow_mesh_casts(const Mesh *mesh);
// Ray tracing (rt_pass.c): the sun shadow map of the world pass in progress, for a cheap sun visibility at GI and
// reflection hits (rt_gi.frag / rt_reflect.frag): 1 with its depth texture, world -> [0,1] matrix (row-major, as
// shadow_matrix) and depth bias, 0 when no map is active this frame (shadows off, no sun shadow on the map).
int shadow_sun_map(unsigned int *texture, float matrix[16], float *bias);
