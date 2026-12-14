#include <gl.h>
#include <client.h>
#include <stdlib.h>

static unsigned int shader_program = 0;

void quad_material_update_uniforms(Material *base) {
    QuadMaterial *material = (QuadMaterial *) base;
    static unsigned int cached_program = 0;
    static int color = -1, aspect = -1, r_clip = -1;
    static int border_bottom_left_radius = -1, border_bottom_right_radius = -1;
    static int border_top_left_radius = -1, border_top_right_radius = -1;
    static int texture = -1, texture_viewport = -1;
    if (cached_program != material->base.program) {
        cached_program = material->base.program;
        color = glGetUniformLocation(cached_program, "color");
        aspect = glGetUniformLocation(cached_program, "aspect");
        r_clip = glGetUniformLocation(cached_program, "r_clip");
        border_bottom_left_radius = glGetUniformLocation(cached_program, "border_bottom_left_radius");
        border_bottom_right_radius = glGetUniformLocation(cached_program, "border_bottom_right_radius");
        border_top_left_radius = glGetUniformLocation(cached_program, "border_top_left_radius");
        border_top_right_radius = glGetUniformLocation(cached_program, "border_top_right_radius");
        texture = glGetUniformLocation(cached_program, "tex");
        texture_viewport = glGetUniformLocation(cached_program, "tex_viewport");
    }

    glUniform4f(color, material->color.x, material->color.y, material->color.z, material->color.w);
    glUniform1f(aspect, material->aspect);
    glUniform1f(r_clip, material->r_clip);

    glUniform1f(border_bottom_left_radius, material->border_bottom_left_radius);
    glUniform1f(border_bottom_right_radius, material->border_bottom_right_radius);
    glUniform1f(border_top_left_radius, material->border_top_left_radius);
    glUniform1f(border_top_right_radius, material->border_top_right_radius);

    if (material->texture && g_active_texture == material->texture || !material->texture && g_blank_texture && g_active_texture == g_blank_texture) return;

    glUniform1fv(texture_viewport, 4, material->texture_viewport);
    glUniform1i(texture, 0);
    glActiveTexture(GL_TEXTURE0);

    if (material->texture) {
        glBindTexture(GL_TEXTURE_2D, material->texture);
        g_active_texture = material->texture;
    } else {
        if (!g_blank_texture) {
            glGenTextures(1, &g_blank_texture);
            glBindTexture(GL_TEXTURE_2D, g_blank_texture);

            const unsigned char blank[] = {255, 255, 255};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, blank);
        }

        glBindTexture(GL_TEXTURE_2D, g_blank_texture);
        g_active_texture = g_blank_texture;
    }
}

static MaterialVTable quad_material_vtable = { quad_material_update_uniforms };

QuadMaterial *quad_material_init() {
    QuadMaterial *material = calloc(1, sizeof(QuadMaterial));
    material->base.vtable = &quad_material_vtable;

    if (!shader_program) {
        char *vert_shader = concat(assets_path(), "shaders/quad.vert");
        char *frag_shader = concat(assets_path(), "shaders/quad.frag");

        shader_program = shader_compile(vert_shader, frag_shader);

        free(vert_shader);
        free(frag_shader);
    }

    if (!shader_program) {
        free(material);
        return NULL;
    }

    material->base.program = shader_program;
    return material;
}
