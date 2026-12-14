#include <gl.h>
#include <client.h>
#include <stdlib.h>

static unsigned int shader_program = 0;

void text_material_update_uniforms(Material *base) {
    TextMaterial *material = (TextMaterial *) base;
    static unsigned int cached_program = 0;
    static int color = -1, texture = -1;
    if (cached_program != material->base.program) {
        cached_program = material->base.program;
        color = glGetUniformLocation(cached_program, "color");
        texture = glGetUniformLocation(cached_program, "tex");
    }

    glUniform4f(color, material->color.x, material->color.y, material->color.z, material->color.w);

    if (material->texture && g_active_texture == material->texture || !material->texture && g_blank_texture && g_active_texture == g_blank_texture) return;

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

static MaterialVTable text_material_vtable = { text_material_update_uniforms };

TextMaterial *text_material_init() {
    TextMaterial *material = calloc(1, sizeof(TextMaterial));
    material->base.vtable = &text_material_vtable;

    if (!shader_program) {
        char *vert_shader = concat(assets_path(), "shaders/quad.vert");
        char *frag_shader = concat(assets_path(), "shaders/text.frag");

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
