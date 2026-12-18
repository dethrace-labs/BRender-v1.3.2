/*
 * OpenGL ES 2.0 path, e.g. for the Raspberry Pi 3 (VideoCore IV / VC4).
 *
 * The regular glrend path needs GL 3.1 / GLES 3.0 (uniform buffers, VAOs, GLSL 1.40).
 * GLES 2.0 has none of these, so when the context turns out to be GLES 2.x:
 *  - the VAO functions come from GL_OES_vertex_array_object,
 *  - the GL 3.0 functions glad did not load (FBO, mipmap) are loaded by hand,
 *  - the two uniform blocks are replaced by plain uniforms (only changed values are uploaded),
 *  - GLSL ES 1.00 shaders are used. Lighting is disabled in the GL 3 shader too
 *    (DEBUG_DISABLE_LIGHTS), so these shaders produce the same result without the light loop.
 */
#include "brassert.h"
#include "drv.h"

#include <stdlib.h>
#include <string.h>

int gGLRendGLES2 = 0;

typedef void (*discardfb_fn)(GLenum target, GLsizei n, const GLenum* attachments);
static discardfb_fn glad_glDiscardFramebufferEXT_ptr = NULL;

typedef void* (*gles2_loadproc)(const char* name);

int GLES2_LoadProcs(void* (*load)(const char* name)) {
    if (GLVersion.major >= 3)
        return 1;

    glad_glGenVertexArrays = (PFNGLGENVERTEXARRAYSPROC)load("glGenVertexArraysOES");
    glad_glBindVertexArray = (PFNGLBINDVERTEXARRAYPROC)load("glBindVertexArrayOES");
    glad_glDeleteVertexArrays = (PFNGLDELETEVERTEXARRAYSPROC)load("glDeleteVertexArraysOES");
    glad_glGenerateMipmap = (PFNGLGENERATEMIPMAPPROC)load("glGenerateMipmap");
    glad_glGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)load("glGenFramebuffers");
    glad_glBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)load("glBindFramebuffer");
    glad_glDeleteFramebuffers = (PFNGLDELETEFRAMEBUFFERSPROC)load("glDeleteFramebuffers");

    if (glad_glGenVertexArrays == NULL || glad_glBindVertexArray == NULL || glad_glDeleteVertexArrays == NULL) {
        BR_ERROR("GLREND: GLES 2.0 context without GL_OES_vertex_array_object.");
        return 0;
    }
    if (glad_glGenerateMipmap == NULL || glad_glBindFramebuffer == NULL) {
        BR_ERROR("GLREND: GLES 2.0 core functions missing.");
        return 0;
    }
    glad_glGenRenderbuffers = (PFNGLGENRENDERBUFFERSPROC)load("glGenRenderbuffers");
    glad_glBindRenderbuffer = (PFNGLBINDRENDERBUFFERPROC)load("glBindRenderbuffer");
    glad_glDeleteRenderbuffers = (PFNGLDELETERENDERBUFFERSPROC)load("glDeleteRenderbuffers");
    glad_glRenderbufferStorage = (PFNGLRENDERBUFFERSTORAGEPROC)load("glRenderbufferStorage");
    glad_glFramebufferTexture2D = (PFNGLFRAMEBUFFERTEXTURE2DPROC)load("glFramebufferTexture2D");
    glad_glFramebufferRenderbuffer = (PFNGLFRAMEBUFFERRENDERBUFFERPROC)load("glFramebufferRenderbuffer");
    glad_glCheckFramebufferStatus = (PFNGLCHECKFRAMEBUFFERSTATUSPROC)load("glCheckFramebufferStatus");
    {
        const char* ext = (const char*)glGetString(GL_EXTENSIONS);
        if (ext && strstr(ext, "GL_EXT_discard_framebuffer"))
            glad_glDiscardFramebufferEXT_ptr = (discardfb_fn)load("glDiscardFramebufferEXT");
    }
    gGLRendGLES2 = 1;
    return 1;
}

/* ------------------------------------------------------------------------- */

static const char es2_default_vert[] =
    "attribute vec3 aPosition;\n"
    "attribute vec3 aColour;\n"
    "attribute vec2 aUV;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "    gl_Position = vec4(aPosition, 1.0);\n"
    "    uv = aUV;\n"
    "}\n";

static const char es2_default_frag[] =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D uSampler;\n"
    "uniform float uFlipVertically;\n"
    "uniform int uDiscardPurplePixels;\n"
    "void main() {\n"
    "    vec4 c = texture2D(uSampler, vec2(uv.x, abs(uFlipVertically - uv.y)));\n"
    "    if (uDiscardPurplePixels == 1 && c.rgb == vec3(1.0, 0.0, 1.0))\n"
    "        discard;\n"
    "    gl_FragColor = c;\n"
    "}\n";

/*
 * BRender shader, GLSL ES 1.00, compiled in variants. The VC4 executes both sides of an if,
 * so instead of uniform branches every combination gets its own program with only what it needs:
 *   ENV  (1, 2) environment mapping (local / infinite eye), per fragment as in the GL3 shader
 *   FOG         distance fog (GL3 formula)
 *   CLIP        user clip planes (car shadows)
 *   TEX, KEY    texture, colour key (black = transparent)
 * The lighting combinations (lighting / prelit / ka / surface colour / clear colour, lights are
 * disabled in the GL3 shader too) are folded on the CPU into colour = mix(1, vertex colour) * cmul + cadd.
 */
static const char es2_brender_vert[] =
    "attribute vec3 aPosition;\n"
    "attribute vec2 aUV;\n"
    "attribute vec3 aNormal;\n"
    "attribute vec4 aColour;\n"
    "uniform mat4 model_view;\n"
    "uniform mat4 projection;\n"
    "uniform vec3 cmul;\n"
    "uniform vec3 cadd;\n"
    "uniform float use_vcol;\n"
    "uniform float alpha;\n"
    "varying vec4 colour;\n"
    "#if ENV\n"
    "varying vec3 rawPosition;\n"
    "varying vec3 rawNormal;\n"
    "#else\n"
    "uniform mat4 map_transform;\n"
    "varying vec2 uv;\n"
    "#endif\n"
    "#if CLIP\n"
    "uniform mat4 projection_brender;\n"
    "uniform vec4 clip_planes[6];\n"
    "varying vec4 clipd0;\n"
    "varying vec2 clipd1;\n"
    "#endif\n"
    "void main() {\n"
    "    vec4 pos = vec4(aPosition, 1.0);\n"
    "    vec4 mv = model_view * pos;\n"
    "    colour = vec4(mix(vec3(1.0), aColour.rgb, use_vcol) * cmul + cadd, alpha);\n"
    "#if ENV\n"
    "    rawPosition = aPosition;\n"
    "    rawNormal = aNormal;\n"
    "#else\n"
    /* the map transform is affine in uv, so per vertex is exact */
    "    uv = (map_transform * vec4(aUV, 1.0, 0.0)).xy;\n"
    "#endif\n"
    "#if CLIP\n"
    /* the plane distance is linear in the model-space position, so interpolating it is exact */
    "    vec4 cp = projection_brender * mv;\n"
    "    clipd0 = vec4(dot(clip_planes[0], cp), dot(clip_planes[1], cp), dot(clip_planes[2], cp), dot(clip_planes[3], cp));\n"
    "    clipd1 = vec2(dot(clip_planes[4], cp), dot(clip_planes[5], cp));\n"
    "#endif\n"
    "    gl_Position = projection * mv;\n"
    "}\n";

static const char es2_brender_frag[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "varying vec4 colour;\n"
    "#if TEX\n"
    "uniform sampler2D main_texture;\n"
    "#endif\n"
    "#if ENV\n"
    "uniform vec4 eye_m;\n"
    "uniform mat4 environment;\n"
    "uniform mat4 map_transform;\n"
    "varying vec3 rawPosition;\n"
    "varying vec3 rawNormal;\n"
    "vec2 SurfaceMapEnvironment(vec3 eye, vec3 normal) {\n"
    "    vec3 r = reflect(eye, normalize(normal));\n"
    "    vec3 wr2 = normalize((environment * vec4(r, 0.0)).xyz);\n"
    "    return vec2(0.5 + atan(wr2.x, -wr2.z) * 0.159154943091895, 0.5 - wr2.y * 0.5);\n"
    "}\n"
    "#else\n"
    "varying vec2 uv;\n"
    "#endif\n"
    "#if FOG\n"
    "uniform vec3 fog_colour;\n"
    "uniform float fog_density;\n"
    "uniform float hither_z;\n"
    "uniform float yon_z;\n"
    "#endif\n"
    "#if CLIP\n"
    "varying vec4 clipd0;\n"
    "varying vec2 clipd1;\n"
    "#endif\n"
    "void main() {\n"
    "#if CLIP\n"
    "    if (any(lessThan(clipd0, vec4(0.0))) || any(lessThan(clipd1, vec2(0.0))))\n"
    "        discard;\n"
    "#endif\n"
    "    vec4 o = colour;\n"
    "#if TEX\n"
    "#if ENV == 1\n"
    "    vec2 muv = (map_transform * vec4(SurfaceMapEnvironment(normalize(eye_m.xyz - rawPosition), rawNormal), 1.0, 0.0)).xy;\n"
    "#elif ENV == 2\n"
    "    vec2 muv = (map_transform * vec4(SurfaceMapEnvironment(normalize(eye_m.xyz), rawNormal), 1.0, 0.0)).xy;\n"
    "#else\n"
    "    vec2 muv = uv;\n"
    "#endif\n"
    "    vec4 tc = texture2D(main_texture, muv);\n"
    "#if KEY\n"
    "    if (tc.rgb == vec3(0.0))\n"
    "        discard;\n"
    "#endif\n"
    "    o.rgb *= tc.rgb;\n"
    "#endif\n"
    "#if FOG\n"
    "    float ld = hither_z * yon_z / (yon_z - gl_FragCoord.z * (yon_z - hither_z));\n"
    "    float ldn = ld / yon_z;\n"
    "    float f = 1.0 - exp(-fog_density * ldn * ldn);\n"
    "    o.rgb = mix(o.rgb, fog_colour, clamp(f, 0.0, 1.0));\n"
    "#endif\n"
    "    gl_FragColor = o;\n"
    "}\n";

static GLuint compile(const char* name, GLenum type, const char* src) {
    return VIDEOI_CreateAndCompileShader(name, type, src, strlen(src) + 1);
}

br_boolean GLES2_CompileDefaultShader(HVIDEO hVideo) {
    GLuint vert, frag, prog;

    vert = compile("default.vert(es2)", GL_VERTEX_SHADER, es2_default_vert);
    if (!vert)
        return BR_FALSE;
    frag = compile("default.frag(es2)", GL_FRAGMENT_SHADER, es2_default_frag);
    if (!frag) {
        glDeleteShader(vert);
        return BR_FALSE;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    /* The fullscreen VAO uses fixed locations (0, 1, 2). */
    glBindAttribLocation(prog, 0, "aPosition");
    glBindAttribLocation(prog, 1, "aColour");
    glBindAttribLocation(prog, 2, "aUV");
    glLinkProgram(prog);
    glDeleteShader(vert);
    glDeleteShader(frag);
    {
        GLint status = GL_FALSE;
        glGetProgramiv(prog, GL_LINK_STATUS, &status);
        if (status != GL_TRUE) {
            char buf[1024];
            GLsizei len = 0;
            glGetProgramInfoLog(prog, sizeof(buf) - 1, &len, buf);
            buf[len] = '\0';
            BR_FATAL1("VIDEO: Error linking default program (es2):\n%s", buf);
            return BR_FALSE;
        }
    }
    hVideo->defaultProgram.program = prog;
    /* aColour is unused (optimised out), keep the bound locations so enabling the arrays stays valid. */
    hVideo->defaultProgram.aPosition = 0;
    hVideo->defaultProgram.aColour = 1;
    hVideo->defaultProgram.aUV = 2;
    hVideo->defaultProgram.uSampler = glGetUniformLocation(prog, "uSampler");
    hVideo->defaultProgram.uMVP = -1;
    hVideo->defaultProgram.uFlipVertically = glGetUniformLocation(prog, "uFlipVertically");
    hVideo->defaultProgram.uDiscardPurplePixels = glGetUniformLocation(prog, "uDiscardPurplePixels");
    glUseProgram(prog);
    glUniform1i(hVideo->defaultProgram.uSampler, 0);
    GL_CHECK_ERROR();
    return BR_TRUE;
}

/* Fixed attribute locations, the same in every variant (the VAOs are shared). */
#define ES2_ATTR_POSITION 0
#define ES2_ATTR_UV 1
#define ES2_ATTR_NORMAL 2
#define ES2_ATTR_COLOUR 3

static es2_program* es2_get_program(HVIDEO hVideo, int key) {
    es2_program* p = &hVideo->es2.prog[key];
    char hdr[160];
    char *vs, *fs;
    size_t lv, lf;
    GLuint vert, frag, prog;
    GLint status = GL_FALSE;

    if (p->program)
        return p;
    if (p->failed)
        return NULL;

    BrSprintfN(hdr, sizeof(hdr) - 1, "#define ENV %d\n#define FOG %d\n#define CLIP %d\n#define TEX %d\n#define KEY %d\n",
        key & ES2_KEY_ENV_MASK, (key & ES2_KEY_FOG) != 0, (key & ES2_KEY_CLIP) != 0, (key & ES2_KEY_TEX) != 0,
        (key & ES2_KEY_KEY) != 0);
    lv = strlen(hdr) + strlen(es2_brender_vert) + 1;
    lf = strlen(hdr) + strlen(es2_brender_frag) + 1;
    vs = malloc(lv);
    strcpy(vs, hdr);
    strcat(vs, es2_brender_vert);
    vert = compile("brender.vert(es2)", GL_VERTEX_SHADER, vs);
    free(vs);
    if (!vert) {
        p->failed = 1;
        return NULL;
    }
    fs = malloc(lf);
    strcpy(fs, hdr);
    strcat(fs, es2_brender_frag);
    frag = compile("brender.frag(es2)", GL_FRAGMENT_SHADER, fs);
    free(fs);
    if (!frag) {
        glDeleteShader(vert);
        p->failed = 1;
        return NULL;
    }
    prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    glBindAttribLocation(prog, ES2_ATTR_POSITION, "aPosition");
    glBindAttribLocation(prog, ES2_ATTR_UV, "aUV");
    glBindAttribLocation(prog, ES2_ATTR_NORMAL, "aNormal");
    glBindAttribLocation(prog, ES2_ATTR_COLOUR, "aColour");
    glLinkProgram(prog);
    glDeleteShader(vert);
    glDeleteShader(frag);
    glGetProgramiv(prog, GL_LINK_STATUS, &status);
    if (status != GL_TRUE) {
        char buf[1024];
        GLsizei len = 0;
        glGetProgramInfoLog(prog, sizeof(buf) - 1, &len, buf);
        buf[len] = '\0';
        BR_FATAL2("VIDEO: Error linking brender program (es2, key %d):\n%s", key, buf);
        glDeleteProgram(prog);
        p->failed = 1;
        return NULL;
    }
    p->program = prog;
#define U(n) p->loc.n = glGetUniformLocation(prog, #n)
    U(model_view);
    U(projection);
    U(projection_brender);
    U(clip_planes);
    U(cmul);
    U(cadd);
    U(use_vcol);
    U(alpha);
    U(eye_m);
    U(environment);
    U(map_transform);
    U(fog_colour);
    U(fog_density);
    U(hither_z);
    U(yon_z);
#undef U
    {
        GLint tex = glGetUniformLocation(prog, "main_texture");
        glUseProgram(prog);
        if (tex >= 0)
            glUniform1i(tex, 0);
    }
    p->valid = 0;
    p->scene_version = 0;
    GL_CHECK_ERROR();
    return p;
}

br_boolean GLES2_CompileBRenderShader(HVIDEO hVideo) {
    es2_program* base;

    memset(&hVideo->es2, 0, sizeof(hVideo->es2));
    hVideo->es2.scene_version = 1;

    /* the plain textured variant; the others are built when first needed */
    base = es2_get_program(hVideo, ES2_KEY_TEX);
    if (base == NULL)
        return BR_FALSE;

    hVideo->brenderProgram.program = base->program;
    hVideo->brenderProgram.mainTextureBinding = 0;
    hVideo->brenderProgram.blockIndexScene = GL_INVALID_INDEX;
    hVideo->brenderProgram.blockIndexModel = GL_INVALID_INDEX;
    hVideo->brenderProgram.uboScene = 0;
    hVideo->brenderProgram.uboModel = 0;
    hVideo->brenderProgram.attributes.aPosition = ES2_ATTR_POSITION;
    hVideo->brenderProgram.attributes.aUV = ES2_ATTR_UV;
    hVideo->brenderProgram.attributes.aNormal = ES2_ATTR_NORMAL;
    hVideo->brenderProgram.attributes.aColour = ES2_ATTR_COLOUR;
    /* main_texture is set once per program (unit 0); keep glUniform1i in sceneBegin harmless */
    hVideo->brenderProgram.uniforms.main_texture = -1;
    hVideo->es2.current = base;
    GL_CHECK_ERROR();
    return BR_TRUE;
}

void GLES2_FreePrograms(HVIDEO hVideo) {
    for (int i = 0; i < ES2_NUM_PROGRAMS; i++) {
        if (hVideo->es2.prog[i].program)
            glDeleteProgram(hVideo->es2.prog[i].program);
        hVideo->es2.prog[i].program = 0;
    }
}

/* Per scene: clip planes, hither/yon, whether there are lights. Sent to each program when it is next used. */
void GLES2_UploadScene(HVIDEO hVideo, const shader_data_scene* s) {
    int n = (int)s->num_clip_planes;

    if (n > 6)
        n = 6;
    memset(hVideo->es2.clip_planes, 0, sizeof(hVideo->es2.clip_planes)); /* unused: distance 0, never discarded */
    memcpy(hVideo->es2.clip_planes, s->clip_planes, sizeof(float) * 4 * n);
    hVideo->es2.num_clip_planes = n;
    hVideo->es2.hither_z = s->hither_z;
    hVideo->es2.yon_z = s->yon_z;
    hVideo->es2.scene_has_lights = s->num_lights > 0;
    hVideo->es2.scene_version++;
    /* sceneBegin just bound the base program */
    hVideo->es2.current = &hVideo->es2.prog[ES2_KEY_TEX];
}

#define SEND_IF_CHANGED(field, call)                                              \
    if (!p->valid || memcmp(&p->last.field, &v.field, sizeof(v.field)) != 0) { \
        call;                                                                     \
    }

/* Per model group: replaces the br_model_state uniform block. Only changed values are sent. */
void GLES2_UploadModel(HVIDEO hVideo, const shader_data_model* m) {
    es2_values v;
    es2_program* p;
    int key = 0;
    int lit = m->lighting == 1, prelit = m->prelit == 1;
    float add[3] = { 0.0f, 0.0f, 0.0f };
    const float* sc = m->surface_colour.v;

    /* GL3 vertex shader with lights disabled: no direct light, so the clear colour is added when lit and the scene has lights */
    if (lit && hVideo->es2.scene_has_lights) {
        add[0] = m->clear_colour.v[0];
        add[1] = m->clear_colour.v[1];
        add[2] = m->clear_colour.v[2];
    }

    memset(&v, 0, sizeof(v));
    for (int i = 0; i < 3; i++) {
        float mul, cadd;
        if (!m->disable_texture) {
            /* o = tc * (unlit: 1 | prelit: vcol + add | lit: (surface + add) * ka) */
            if (!lit) {
                mul = 1.0f;
                cadd = 0.0f;
            } else if (prelit) {
                mul = 1.0f;
                cadd = add[i];
            } else {
                mul = (sc[i] + add[i]) * m->ka;
                cadd = 0.0f;
            }
        } else {
            /* o = unlit: surface | prelit: (vcol + add) * surface | lit: (surface + add) * ka */
            if (!lit) {
                mul = sc[i];
                cadd = 0.0f;
            } else if (prelit) {
                mul = sc[i];
                cadd = add[i] * sc[i];
            } else {
                mul = (sc[i] + add[i]) * m->ka;
                cadd = 0.0f;
            }
        }
        v.cmul[i] = mul;
        v.cadd[i] = cadd;
    }
    v.use_vcol = (lit && prelit) ? 1.0f : 0.0f;
    v.alpha = m->alpha;
    memcpy(v.model_view, &m->model_view, sizeof(v.model_view));
    memcpy(v.projection, &m->projection, sizeof(v.projection));

    if (!m->disable_texture) {
        key |= ES2_KEY_TEX;
        if (!m->disable_colour_key)
            key |= ES2_KEY_KEY;
        if (m->uv_source == 1 || m->uv_source == 2)
            key |= (int)m->uv_source;
    }
    if (m->fog_enabled)
        key |= ES2_KEY_FOG;
    if (hVideo->es2.num_clip_planes > 0)
        key |= ES2_KEY_CLIP;

    p = es2_get_program(hVideo, key);
    if (p == NULL)
        return;
    if (hVideo->es2.current != p) {
        glUseProgram(p->program);
        hVideo->es2.current = p;
    }

    /* scene uniforms */
    if (p->scene_version != hVideo->es2.scene_version) {
        if (key & ES2_KEY_CLIP) {
            glUniform4fv(p->loc.clip_planes, 6, hVideo->es2.clip_planes);
        }
        if (key & ES2_KEY_FOG) {
            glUniform1f(p->loc.hither_z, hVideo->es2.hither_z);
            glUniform1f(p->loc.yon_z, hVideo->es2.yon_z);
        }
        p->scene_version = hVideo->es2.scene_version;
    }

    SEND_IF_CHANGED(model_view, glUniformMatrix4fv(p->loc.model_view, 1, GL_FALSE, v.model_view));
    SEND_IF_CHANGED(projection, glUniformMatrix4fv(p->loc.projection, 1, GL_FALSE, v.projection));
    SEND_IF_CHANGED(cmul, glUniform3fv(p->loc.cmul, 1, v.cmul));
    SEND_IF_CHANGED(cadd, glUniform3fv(p->loc.cadd, 1, v.cadd));
    SEND_IF_CHANGED(use_vcol, glUniform1f(p->loc.use_vcol, v.use_vcol));
    SEND_IF_CHANGED(alpha, glUniform1f(p->loc.alpha, v.alpha));

    if (p->loc.map_transform >= 0) {
        memcpy(v.map_transform, &m->map_transform, sizeof(v.map_transform));
        SEND_IF_CHANGED(map_transform, glUniformMatrix4fv(p->loc.map_transform, 1, GL_FALSE, v.map_transform));
    }
    if (key & ES2_KEY_ENV_MASK) {
        memcpy(v.environment, &m->environment_matrix, sizeof(v.environment));
        memcpy(v.eye_m, m->eye_m.v, sizeof(v.eye_m));
        SEND_IF_CHANGED(environment, glUniformMatrix4fv(p->loc.environment, 1, GL_FALSE, v.environment));
        SEND_IF_CHANGED(eye_m, glUniform4fv(p->loc.eye_m, 1, v.eye_m));
    }
    if (key & ES2_KEY_FOG) {
        memcpy(v.fog_colour, m->fog_colour.v, sizeof(v.fog_colour));
        /* GL3 shader: density = 1/fog_max * FOGGING_EMULATE_3DFX_DENSITY_MULTIPLIER (80) */
        v.fog_density = m->fog_max != 0.0f ? 80.0f / m->fog_max : 1e30f;
        SEND_IF_CHANGED(fog_colour, glUniform3fv(p->loc.fog_colour, 1, v.fog_colour));
        SEND_IF_CHANGED(fog_density, glUniform1f(p->loc.fog_density, v.fog_density));
    }
    if (key & ES2_KEY_CLIP) {
        memcpy(v.projection_brender, &m->projection_brender, sizeof(v.projection_brender));
        SEND_IF_CHANGED(projection_brender, glUniformMatrix4fv(p->loc.projection_brender, 1, GL_FALSE, v.projection_brender));
    }

    /* keep the fields of this variant only; the others stay "changed" until sent */
    {
        es2_values keep = p->last;
        memcpy(keep.model_view, v.model_view, sizeof(v.model_view));
        memcpy(keep.projection, v.projection, sizeof(v.projection));
        memcpy(keep.cmul, v.cmul, sizeof(v.cmul));
        memcpy(keep.cadd, v.cadd, sizeof(v.cadd));
        keep.use_vcol = v.use_vcol;
        keep.alpha = v.alpha;
        if (p->loc.map_transform >= 0)
            memcpy(keep.map_transform, v.map_transform, sizeof(v.map_transform));
        if (key & ES2_KEY_ENV_MASK) {
            memcpy(keep.environment, v.environment, sizeof(v.environment));
            memcpy(keep.eye_m, v.eye_m, sizeof(v.eye_m));
        }
        if (key & ES2_KEY_CLIP)
            memcpy(keep.projection_brender, v.projection_brender, sizeof(v.projection_brender));
        if (key & ES2_KEY_FOG) {
            memcpy(keep.fog_colour, v.fog_colour, sizeof(v.fog_colour));
            keep.fog_density = v.fog_density;
        }
        p->last = keep;
    }
    p->valid = 1;
    GL_CHECK_ERROR();
}

/* ------------------------------------------------------------------------- */
/*
 * Offscreen frame. On the Pi 3 the TV runs at 1920x1080 and the VC4 cannot fill 1440x1080 fast enough
 * (10-12 fps in a race). So the game is rendered at its own resolution (640x480, like the Voodoo did)
 * into a texture, which is scaled up to the screen in one pass at swap (like the software mode does).
 * On by default on GLES 2.0; DETHRACE_GL_NATIVE=1 renders directly at the screen resolution.
 */
static void off_destroy(br_device_pixelmap* self) {
    if (self->asFront.off_fbo)
        glDeleteFramebuffers(1, &self->asFront.off_fbo);
    if (self->asFront.off_tex)
        glDeleteTextures(1, &self->asFront.off_tex);
    if (self->asFront.off_depth)
        glDeleteRenderbuffers(1, &self->asFront.off_depth);
    self->asFront.off_fbo = self->asFront.off_tex = self->asFront.off_depth = 0;
    self->asFront.off_w = self->asFront.off_h = 0;
}

static int off_create(br_device_pixelmap* self, int w, int h) {
    GLenum st;
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    GLenum depth_fmt = (ext && strstr(ext, "GL_OES_depth24")) ? 0x81A6 /* GL_DEPTH_COMPONENT24_OES */ : GL_DEPTH_COMPONENT16;

    off_destroy(self);
    glGenTextures(1, &self->asFront.off_tex);
    glBindTexture(GL_TEXTURE_2D, self->asFront.off_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderbuffers(1, &self->asFront.off_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, self->asFront.off_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, depth_fmt, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &self->asFront.off_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, self->asFront.off_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self->asFront.off_tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, self->asFront.off_depth);
    st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        BrLogPrintf("GLREND: offscreen frame %dx%d incomplete (0x%x), rendering directly\n", w, h, st);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        off_destroy(self);
        return 0;
    }
    self->asFront.off_w = w;
    self->asFront.off_h = h;
    BrLogPrintf("GLREND: offscreen frame %dx%d\n", w, h);
    GL_CHECK_ERROR();
    return 1;
}

void GLScreen_Init(br_device_pixelmap* self) {
    const char* native = getenv("DETHRACE_GL_NATIVE");

    self->asFront.off_on = 0;
    self->asFront.off_fbo = self->asFront.off_tex = self->asFront.off_depth = 0;
    self->asFront.off_w = self->asFront.off_h = 0;
    if (!gGLRendGLES2 || (native != NULL && native[0] == '1'))
        return;
    self->asFront.off_on = 1;
    GLScreen_Bind(self);
}

void GLScreen_Bind(br_device_pixelmap* screen) {
    if (screen->asFront.off_on) {
        if (screen->asFront.off_w != screen->pm_width || screen->asFront.off_h != screen->pm_height) {
            if (!off_create(screen, screen->pm_width, screen->pm_height)) {
                screen->asFront.off_on = 0;
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                return;
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, screen->asFront.off_fbo);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

void GLScreen_Present(br_device_pixelmap* screen) {
    if (!screen->asFront.off_on || screen->asFront.off_fbo == 0)
        return;

    /* the depth buffer is not needed any more this frame (saves the VC4 a tile store) */
    if (glad_glDiscardFramebufferEXT_ptr) {
        static const GLenum att[1] = { GL_DEPTH_ATTACHMENT };
        glad_glDiscardFramebufferEXT_ptr(GL_FRAMEBUFFER, 1, att);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT); /* the window has no depth buffer */

    /* scale up with the real (letterboxed) viewport; the FBO texture is bottom-up -> flip */
    screen->asFront.off_on = 0;
    RenderFullScreenTextureToFrameBuffer(screen, screen->asFront.off_tex, 0, 1, 0);
    screen->asFront.off_on = 1;
    glBindTexture(GL_TEXTURE_2D, 0);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    GL_CHECK_ERROR();
}
