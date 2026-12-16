#include <gl.h>
#include <client.h>
#include <GLFW/glfw3.h> // glfwGetProcAddress: glMaxShaderCompilerThreads*
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(KN_GLES) || defined(__APPLE__)
// The shader sources on disk are written for `#version 450 core`, restricted to
// the subset that is also valid GLSL ES 3.00 and GLSL 4.10. OpenGL ES contexts
// (KN_GLES: WebGL2 and ANGLE, gl.h) only accept GLSL ES (the mandatory default
// precisions are injected after the version line); macOS's desktop GL fallback
// (KRUNKNATIVE_GL_BACKEND=desktop) caps core profiles at OpenGL 4.1, so there the
// version line becomes `410 core`. The returned buffer replaces the original source.
#ifdef KN_GLES
static const char es_header[] = "#version 300 es\nprecision highp float; precision highp int; precision highp sampler2D;\n";
#else
static const char es_header[] = "#version 410 core\n";
#endif

static unsigned char *shader_source_for_webgl(unsigned char *source) {
    static const char version_prefix[] = "#version";

    if (strncmp((const char *) source, version_prefix, sizeof(version_prefix) - 1)) return source;

    const char *line_end = strchr((const char *) source, '\n');
    if (!line_end) return source;

    const char *rest = line_end + 1;
    const size_t rest_length = strlen(rest);

    unsigned char *rewritten = malloc(sizeof(es_header) - 1 + rest_length + 1);
    if (!rewritten) return source;

    memcpy(rewritten, es_header, sizeof(es_header) - 1);
    memcpy(rewritten + sizeof(es_header) - 1, rest, rest_length + 1);

    free(source);
    return rewritten;
}
#endif

#ifdef KN_SDK_EMBED
extern const char *kn_embed_shader_lookup(const char *path, size_t *out_len);
#endif

static int shader_read_source(const char *path, unsigned char **buf, size_t *length) {
#ifdef KN_SDK_EMBED
    size_t embed_len = 0;
    const char *embed = kn_embed_shader_lookup(path, &embed_len);
    if (embed) {
        unsigned char *copy = malloc(embed_len + 1);
        if (!copy) return -1;
        memcpy(copy, embed, embed_len);
        copy[embed_len] = 0;
        *buf = copy;
        *length = embed_len;
        return 0;
    }
#endif
    return read_file(path, buf, length);
}

// `#include "name.glsl"` at the start of a line pulls in assets/shaders/name.glsl (the shader's own
// directory, one level, no nesting: an included file's includes are left as they are and fail to
// compile, which is the signal). The ray tracer's rt_*.frag share their traversal through
// rt_common.glsl this way. Returns a new buffer (the source is freed) or the source unchanged.
static unsigned char *shader_resolve_includes(unsigned char *source, const char *shader_path) {
    static const char directive[] = "#include \"";
    const char *at = strstr((const char *) source, directive);
    if (!at) return source;

    const char *slash = strrchr(shader_path, '/');
    const size_t dir_length = slash ? (size_t) (slash - shader_path + 1) : 0;

    size_t out_cap = strlen((const char *) source) + 1, out_length = 0;
    unsigned char *out = malloc(out_cap);
    if (!out) return source;
    const char *cursor = (const char *) source;
    while (at) {
        if (at != (const char *) source && at[-1] != '\n') { // only at the start of a line
            at = strstr(at + 1, directive);
            continue;
        }
        const char *name = at + sizeof(directive) - 1;
        const char *name_end = strchr(name, '"');
        const char *line_end = strchr(at, '\n');
        if (!name_end || !line_end || name_end > line_end) break;

        char *path = malloc(dir_length + (size_t) (name_end - name) + 1);
        if (!path) break;
        memcpy(path, shader_path, dir_length);
        memcpy(path + dir_length, name, (size_t) (name_end - name));
        path[dir_length + (size_t) (name_end - name)] = 0;
        unsigned char *included = NULL;
        size_t included_length = 0;
        if (shader_read_source(path, &included, &included_length)) printf("shader include not found: %s (in %s)\n", path, shader_path);
        free(path);

        const size_t before = (size_t) (at - cursor);
        const size_t need = out_length + before + included_length + 2;
        if (need > out_cap) {
            unsigned char *grown = realloc(out, need);
            if (!grown) { free(included); break; }
            out = grown;
            out_cap = need;
        }
        memcpy(out + out_length, cursor, before);
        out_length += before;
        if (included) {
            memcpy(out + out_length, included, included_length);
            out_length += included_length;
            free(included);
        }
        out[out_length++] = '\n';
        cursor = line_end + 1;
        at = strstr(cursor, directive);
    }
    const size_t rest = strlen(cursor);
    unsigned char *grown = realloc(out, out_length + rest + 1);
    if (!grown) { free(out); return source; }
    out = grown;
    memcpy(out + out_length, cursor, rest + 1);
    free(source);
    return out;
}

#if defined(__EMSCRIPTEN__) && !defined(KN_SDK_EMBED)
// The renderer's shaders are compiled one by one at startup; on the web download the whole
// set in one parallel batch first instead of one blocking round trip per file.
static void shader_prefetch_all(void) {
    static int done;
    if (done) return;
    done = 1;

    static const char *const names[] = {
        "basic.vert", "basic.frag", "quad.vert", "quad.frag", "text.frag", "sky.vert", "sky.frag",
        "scene_composite.vert", "scene_composite.frag", "laced.frag", "shadow.vert", "shadow.frag", "vfx.vert", "vfx.frag",
        "line.vert", "line.frag", // LineMaterial (show_navmeshes): compiled later, from the frame loop
        // Box Office ray tracing (rt.h): compiled when rtMode is first turned on
        "rt_common.glsl", "rt_prepass.vert", "rt_prepass.frag", "rt_trace.frag", "rt_denoise.frag", "rt_debug.frag",
        "rt_reflect.frag", "rt_refl_denoise.frag", "rt_atlas.frag", // reflections (phase 4)
        "rt_taa.frag", // temporal anti-aliasing (render_target.c)
        "rt_bloom.frag", // bloom (rtBloom, render_target.c)
        "rt_upscale.frag", "rt_sharpen.frag", // edge-adaptive upscale + sharpening (rtSharpen, render_target.c)
        "rt_gi.frag", "rt_gi_denoise.frag", // one-bounce GI
        "rt_shafts.frag", "rt_shafts_denoise.frag", "rt_shafts_composite.frag", // volumetric sun shafts (rtShafts)
        "rt_sky.glsl", "rt_sky.frag", // physical sky (rtSky; basic.frag includes rt_sky.glsl too)
        "rt_grade.glsl", // Cinematic grade (scene_composite.frag / rt_sharpen.frag include it)
        "rt_mask_classify.frag", "rt_mask_filter.frag", // per-weapon part masks (rt_masks.c)
    };
    char *paths[sizeof(names) / sizeof(names[0])];
    size_t count = 0;

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char relative[64];
        snprintf(relative, sizeof(relative), "shaders/%s", names[i]);
        char *path = concat(assets_path(), relative);
        if (path) paths[count++] = path;
    }

    asset_prefetch_wait((const char *const *) paths, count);
    for (size_t i = 0; i < count; i++) free(paths[i]);
}
#endif

// Inserts `defines` (whole lines, e.g. "#define KN_RT 0\n") right after the version line of `source`, which
// must stay the first line. Returns a new buffer (the source is freed) or the source unchanged.
static unsigned char *shader_inject_defines(unsigned char *source, const char *defines) {
    if (!defines || !*defines) return source;
    const char *line_end = strchr((const char *) source, '\n');
    if (!line_end) return source;
    const size_t head = (size_t) (line_end - (const char *) source) + 1;
    const size_t length = strlen((const char *) source), extra = strlen(defines);
    unsigned char *out = malloc(length + extra + 1);
    if (!out) return source;
    memcpy(out, source, head);
    memcpy(out + head, defines, extra);
    memcpy(out + head + extra, source + head, length - head + 1);
    free(source);
    return out;
}

// ---- parallel compile (client.h shader_compile_async)
// GL_KHR_parallel_shader_compile (ES / WebGL / ANGLE) or GL_ARB_parallel_shader_compile (desktop): glCompileShader and
// glLinkProgram return at once and the driver compiles on its own threads; GL_COMPLETION_STATUS asks without waiting.
// Without the extension a program's first status query or draw compiles it on the calling thread.
#define SHADER_COMPLETION_STATUS 0x91B1        // GL_COMPLETION_STATUS_KHR / _ARB (the same value)
#define SHADER_MAX_COMPILER_THREADS 0xFFFFFFFFu // "as many as the implementation likes" (the KHR spec's default value)

int shader_parallel_compile(void) {
    static int available = -1;
    if (available >= 0) return available;
    available = 0;
    int count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (int i = 0; i < count && !available; i++) {
        const char *name = (const char *) glGetStringi(GL_EXTENSIONS, (unsigned int) i);
        if (!name) continue;
        if (!strcmp(name, "GL_KHR_parallel_shader_compile")) available = 1;
        else if (!strcmp(name, "GL_ARB_parallel_shader_compile")) available = 2;
    }
    if (!available) return 0;
    // the thread count starts implementation-defined (0 on some drivers: compile on the calling thread); ask for
    // the driver's maximum, as Chromium does for WebGL's KHR_parallel_shader_compile
    typedef void (*MaxThreadsFn)(unsigned int);
    MaxThreadsFn max_threads = (MaxThreadsFn) glfwGetProcAddress(available == 1 ? "glMaxShaderCompilerThreadsKHR" : "glMaxShaderCompilerThreadsARB");
    if (max_threads) max_threads(SHADER_MAX_COMPILER_THREADS);
    while (glGetError() != GL_NO_ERROR) {} // nothing of this query is left for a caller's glGetError
    printf("[gl] parallel shader compile: %s\n", available == 1 ? "GL_KHR_parallel_shader_compile" : "GL_ARB_parallel_shader_compile");
    return available;
}

// One program between shader_compile_start and shader_compile_end: its stages stay alive for their info logs.
typedef struct {
    unsigned int program, vert, frag;
    char *vertex_path, *fragment_path, *defines; // defines: "" for none (the adoption key, shader_compile_defines)
} ShaderJob;

#define SHADER_ASYNC_MAX 32 // rt_prewarm_tick's programs (at most ~22) and basic.frag's RT variant
static ShaderJob g_async[SHADER_ASYNC_MAX]; // started by shader_compile_async, not finished yet

// Reads, rewrites and hands both stages and the link to GL, without asking for any status (a parallel-compile
// driver returns at once). 0 when a source cannot be read.
static int shader_compile_start(ShaderJob *job, const char *vertex_shader_path, const char *fragment_shader_path, const char *defines) {
#if defined(__EMSCRIPTEN__) && !defined(KN_SDK_EMBED)
    shader_prefetch_all();
#endif
    memset(job, 0, sizeof(*job));
    size_t vertex_shader_length;
    unsigned char *vertex_shader;

    size_t fragment_shader_length;
    unsigned char *fragment_shader;

    if (shader_read_source(vertex_shader_path, &vertex_shader, &vertex_shader_length)) return 0;
    if (shader_read_source(fragment_shader_path, &fragment_shader, &fragment_shader_length)) {
        free(vertex_shader);
        return 0;
    }

    vertex_shader = shader_resolve_includes(vertex_shader, vertex_shader_path);
    fragment_shader = shader_resolve_includes(fragment_shader, fragment_shader_path);
#if defined(KN_GLES) || defined(__APPLE__)
    vertex_shader = shader_source_for_webgl(vertex_shader);
    fragment_shader = shader_source_for_webgl(fragment_shader);
#endif
    vertex_shader = shader_inject_defines(vertex_shader, defines);
    fragment_shader = shader_inject_defines(fragment_shader, defines);

    job->vert = glCreateShader(GL_VERTEX_SHADER);
    job->frag = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(job->vert, 1, (const char**) &vertex_shader, NULL);
    glShaderSource(job->frag, 1, (const char**) &fragment_shader, NULL);

    glCompileShader(job->vert);
    glCompileShader(job->frag);
    free(vertex_shader);
    free(fragment_shader);

    // linked right away: a stage that failed fails the link too, and shader_compile_end reports the stage's log
    job->program = glCreateProgram();
    glAttachShader(job->program, job->vert);
    glAttachShader(job->program, job->frag);
    glLinkProgram(job->program);

    job->vertex_path = strdup(vertex_shader_path);
    job->fragment_path = strdup(fragment_shader_path);
    job->defines = strdup(defines ? defines : "");
    return 1;
}

// KRUNKNATIVE_SHADER_TRACE=1: one "[shader]" line per finished program: how long the finish waited, and whether the
// program was started earlier on the driver's threads (prewarm) or compiled here (first use). Load-stall A/B.
static int shader_trace_on(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("KRUNKNATIVE_SHADER_TRACE");
        v = e && *e && *e != '0';
    }
    return v;
}

static unsigned int shader_compile_end_inner(ShaderJob *job);

// The job's statuses (waiting for the compile when it has not finished) and logs; the program, or 0 on an error.
static unsigned int shader_compile_end_timed(ShaderJob *job, const char *how) {
    if (!shader_trace_on()) return shader_compile_end_inner(job);
    char name[160];
    const char *frag = job->fragment_path ? strrchr(job->fragment_path, '/') : NULL;
    snprintf(name, sizeof(name), "%s%s%s", frag ? frag + 1 : "?", job->defines && *job->defines ? " +" : "",
             job->defines && *job->defines ? "defines" : "");
    const double t0 = glfwGetTime();
    const unsigned int program = shader_compile_end_inner(job);
    fprintf(stderr, "[shader] %-28s %8.1f ms %s\n", name, (glfwGetTime() - t0) * 1000.0, how);
    return program;
}

static unsigned int shader_compile_end(ShaderJob *job) {
    return shader_compile_end_timed(job, "prewarmed");
}

static unsigned int shader_compile_end_inner(ShaderJob *job) {
    int status;
    char error[512];
    const char *vertex_path = job->vertex_path ? job->vertex_path : "?";
    const char *fragment_path = job->fragment_path ? job->fragment_path : "?";
    unsigned int program = job->program;

    glGetShaderiv(job->vert, GL_COMPILE_STATUS, &status);
    if (!status) {
        glGetShaderInfoLog(job->vert, sizeof(error), NULL, error);
        printf("vertex shader compile error (%s):\n %s \n", vertex_path, error);
        glDeleteProgram(program);
        program = 0;
    }

    if (program) {
        glGetShaderiv(job->frag, GL_COMPILE_STATUS, &status);
        if (!status) {
            glGetShaderInfoLog(job->frag, sizeof(error), NULL, error);
            printf("fragment shader compile error (%s):\n %s \n", fragment_path, error);
            glDeleteProgram(program);
            program = 0;
        }
    }

    glDeleteShader(job->vert);
    glDeleteShader(job->frag);

    if (program) {
        glGetProgramiv(program, GL_LINK_STATUS, &status);
        if (!status) {
            glGetProgramInfoLog(program, sizeof(error), NULL, error);
            printf("shader link error (%s, %s):\n %s \n", vertex_path, fragment_path, error);
            glDeleteProgram(program);
            program = 0;
        }
    }

    free(job->vertex_path);
    free(job->fragment_path);
    free(job->defines);
    memset(job, 0, sizeof(*job));
    if (program) gl_uniform_forget_program(program); // GL may hand out the id of a deleted program again
    return program;
}

unsigned int shader_compile(const char *vertex_shader_path, const char *fragment_shader_path) {
    return shader_compile_defines(vertex_shader_path, fragment_shader_path, NULL);
}

// shader_compile with `defines` injected after the version line of both stages (compile-time variants of one
// source: materials/basic.c's KN_RT programs).
// A program shader_compile_async already started with the same sources and defines is taken over instead of compiled
// again (rt_prewarm_tick starts the tracer's first-use programs this way: TAA, bloom, shafts, sharpen, atlas, masks,
// bump, the physical sky), so the call sites keep calling shader_compile.
static ShaderJob *shader_async_find(const char *vertex_shader_path, const char *fragment_shader_path, const char *defines) {
    if (!defines) defines = "";
    for (int i = 0; i < SHADER_ASYNC_MAX; i++) {
        const ShaderJob *job = &g_async[i];
        if (!job->program || !job->vertex_path || !job->fragment_path || !job->defines) continue;
        if (!strcmp(job->vertex_path, vertex_shader_path) && !strcmp(job->fragment_path, fragment_shader_path) && !strcmp(job->defines, defines))
            return &g_async[i];
    }
    return NULL;
}

unsigned int shader_compile_defines(const char *vertex_shader_path, const char *fragment_shader_path, const char *defines) {
    ShaderJob *started = shader_async_find(vertex_shader_path, fragment_shader_path, defines);
    if (started) return shader_compile_end(started); // waits only for what the driver has not finished
    ShaderJob job;
    if (!shader_compile_start(&job, vertex_shader_path, fragment_shader_path, defines)) return 0;
    return shader_compile_end_timed(&job, "first use");
}

unsigned int shader_compile_async(const char *vertex_shader_path, const char *fragment_shader_path, const char *defines) {
    const ShaderJob *started = shader_async_find(vertex_shader_path, fragment_shader_path, defines);
    if (started) return started->program; // already on the driver's threads
    for (int i = 0; i < SHADER_ASYNC_MAX; i++) {
        if (g_async[i].program) continue;
        return shader_compile_start(&g_async[i], vertex_shader_path, fragment_shader_path, defines) ? g_async[i].program : 0;
    }
    return 0; // no free slot: the caller compiles when it needs the program
}

static ShaderJob *shader_async_job(const unsigned int program) {
    if (!program) return NULL;
    for (int i = 0; i < SHADER_ASYNC_MAX; i++)
        if (g_async[i].program == program) return &g_async[i];
    return NULL;
}

int shader_compile_async_done(const unsigned int program) {
    if (!shader_async_job(program)) return 1;
    if (!shader_parallel_compile()) return 1; // no way to ask without waiting
    int done = 0;
    glGetProgramiv(program, SHADER_COMPLETION_STATUS, &done);
    return done != 0;
}

unsigned int shader_compile_async_finish(const unsigned int program) {
    ShaderJob *job = shader_async_job(program);
    return job ? shader_compile_end(job) : 0;
}

// ---- uniform cache (client.h GlUniform)

struct GlUniformEntry {
    unsigned int program;
    int location;
    unsigned char resolved;  // location looked up for the current link of `program`
    unsigned char has_value; // `value` mirrors what the program holds
    float value[17];         // ints are stored bit-for-bit; matrices carry the transpose flag last
    char name[];
};

static GlUniformEntry **g_uniform_entries;
static size_t g_uniform_entry_count, g_uniform_entry_capacity;

static GlUniformEntry *gl_uniform_entry(const unsigned int program, const char *name) {
    for (size_t i = 0; i < g_uniform_entry_count; i++) {
        GlUniformEntry *entry = g_uniform_entries[i];
        if (entry->program == program && !strcmp(entry->name, name)) return entry;
    }

    if (g_uniform_entry_count == g_uniform_entry_capacity) {
        const size_t capacity = g_uniform_entry_capacity ? g_uniform_entry_capacity * 2 : 64;
        GlUniformEntry **grown = realloc(g_uniform_entries, capacity * sizeof(*grown));
        if (!grown) return NULL;
        g_uniform_entries = grown;
        g_uniform_entry_capacity = capacity;
    }

    const size_t name_length = strlen(name);
    GlUniformEntry *entry = calloc(1, sizeof(GlUniformEntry) + name_length + 1);
    if (!entry) return NULL;

    entry->program = program;
    memcpy(entry->name, name, name_length + 1);
    g_uniform_entries[g_uniform_entry_count++] = entry;
    return entry;
}

// Entry for (program, uniform->name) with a resolved location; NULL when the uniform is
// absent (or out of memory), in which case nothing must be uploaded.
static GlUniformEntry *gl_uniform_resolve(GlUniform *uniform, const unsigned int program) {
    if (!program || !uniform->name) return NULL;
    if (uniform->program != program || !uniform->entry) {
        uniform->entry = gl_uniform_entry(program, uniform->name);
        uniform->program = uniform->entry ? program : 0;
        if (!uniform->entry) return NULL;
    }

    GlUniformEntry *entry = uniform->entry;
    if (!entry->resolved) {
        entry->location = glGetUniformLocation(program, entry->name);
        entry->resolved = 1;
        entry->has_value = 0;
    }

    return entry->location < 0 ? NULL : entry;
}

// 1 when `value` differs from the cached one (and records it); 0 when the upload can be skipped.
static int gl_uniform_changed(GlUniformEntry *entry, const float *value, const size_t count) {
    if (entry->has_value && !memcmp(entry->value, value, count * sizeof(float))) return 0;
    memcpy(entry->value, value, count * sizeof(float));
    entry->has_value = 1;
    return 1;
}

int gl_uniform_location(GlUniform *uniform, const unsigned int program) {
    const GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    return entry ? entry->location : -1;
}

void gl_uniform_1i(GlUniform *uniform, const unsigned int program, const int v) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    if (!entry) return;
    float bits;
    memcpy(&bits, &v, sizeof(bits));
    if (gl_uniform_changed(entry, &bits, 1)) glUniform1i(entry->location, v);
}

void gl_uniform_1f(GlUniform *uniform, const unsigned int program, const float x) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    if (entry && gl_uniform_changed(entry, &x, 1)) glUniform1f(entry->location, x);
}

void gl_uniform_2f(GlUniform *uniform, const unsigned int program, const float x, const float y) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    const float v[2] = {x, y};
    if (entry && gl_uniform_changed(entry, v, 2)) glUniform2f(entry->location, x, y);
}

void gl_uniform_3f(GlUniform *uniform, const unsigned int program, const float x, const float y, const float z) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    const float v[3] = {x, y, z};
    if (entry && gl_uniform_changed(entry, v, 3)) glUniform3f(entry->location, x, y, z);
}

void gl_uniform_4f(GlUniform *uniform, const unsigned int program, const float x, const float y, const float z, const float w) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    const float v[4] = {x, y, z, w};
    if (entry && gl_uniform_changed(entry, v, 4)) glUniform4f(entry->location, x, y, z, w);
}

// The transpose flag is part of the cached value (a plain and a transposed upload differ).
void gl_uniform_mat3(GlUniform *uniform, const unsigned int program, const int transpose, const float *m) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    if (!entry) return;
    float v[10];
    memcpy(v, m, 9 * sizeof(float));
    v[9] = transpose ? 1.0f : 0.0f;
    if (gl_uniform_changed(entry, v, 10)) glUniformMatrix3fv(entry->location, 1, transpose ? GL_TRUE : GL_FALSE, m);
}

void gl_uniform_mat4(GlUniform *uniform, const unsigned int program, const int transpose, const float *m) {
    GlUniformEntry *entry = gl_uniform_resolve(uniform, program);
    if (!entry) return;
    float v[17];
    memcpy(v, m, 16 * sizeof(float));
    v[16] = transpose ? 1.0f : 0.0f;
    if (gl_uniform_changed(entry, v, 17)) glUniformMatrix4fv(entry->location, 1, transpose ? GL_TRUE : GL_FALSE, m);
}

static unsigned int g_uniform_epoch;

unsigned int gl_uniform_epoch(void) {
    return g_uniform_epoch;
}

void gl_uniform_forget_program(const unsigned int program) {
    g_uniform_epoch++; // memos of what a program holds (basic.c, scene.c) start over
    for (size_t i = 0; i < g_uniform_entry_count; i++) {
        GlUniformEntry *entry = g_uniform_entries[i];
        if (entry->program != program) continue;
        entry->resolved = 0;
        entry->has_value = 0;
    }
}

void material_update_uniforms(Material *material) {
    material->vtable->update_uniforms(material);
}

void material_fini(Material *material) {
    free(material);
}