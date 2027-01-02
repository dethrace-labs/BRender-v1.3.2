/*
 * Support routines for rendering models
 */
#include "brassert.h"
#include "drv.h"
#include <math.h>
#include <string.h>

static void apply_blend_mode(state_stack* self) {
    /* C_result = (C_source * F_Source) + (C_dest * F_dest) */

    /* NB: srcAlpha and dstAlpha are all GL_ONE and GL_ZERO respectively. */
    switch (self->prim.blend_mode) {
    default:
        /* fallthrough */
    case BRT_BLEND_STANDARD:
        /* fallthrough */
    case BRT_BLEND_DIMMED:
        /*
         * 3dfx blending mode = 1
         * Colour = (alpha * src) + ((1 - alpha) * dest)
         * Alpha  = (1     * src) + (0           * dest)
         */
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        break;

    case BRT_BLEND_SUMMED:
        /*
         * 3fdx blending mode = 4
         * Colour = (alpha * src) + (1 * dest)
         * Alpha  = (1     * src) + (0 * dest)
         */
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
        break;

    case BRT_BLEND_PREMULTIPLIED:
        /*
         * 3dfx qblending mode = 2
         * Colour = (1 * src) + ((1 - alpha) * dest)
         * Alpha  = (1 * src) + (0           * dest)
         */
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
        break;
    }
    GL_CHECK_ERROR();
}

static void apply_depth_properties(state_stack* state, uint32_t states) {
    br_boolean depth_valid = BR_TRUE; /* Defaulting to BR_TRUE to keep existing behaviour. */
    GLenum depth_test = GL_NONE;

    /* Only use the states we want (if valid). */
    states = state->valid & states;

    if (states & MASK_STATE_OUTPUT) {
        depth_valid = state->output.depth != NULL;
    }

    if (states & MASK_STATE_SURFACE) {
        if (state->surface.force_front || state->surface.force_back)
            depth_test = GL_FALSE;
        else
            depth_test = GL_TRUE;
    }

    if (depth_valid == BR_TRUE) {
        if (depth_test == GL_TRUE)
            glEnable(GL_DEPTH_TEST);
        else if (depth_test == GL_FALSE)
            glDisable(GL_DEPTH_TEST);
    }

    if (states & MASK_STATE_PRIMITIVE) {
        if (state->prim.flags & PRIMF_DEPTH_WRITE)
            glDepthMask(GL_TRUE);
        else
            glDepthMask(GL_FALSE);

        GLenum depthFunc;
        switch (state->prim.depth_test) {
        case BRT_LESS:
            depthFunc = GL_LESS;
            break;
        case BRT_GREATER:
            depthFunc = GL_GREATER;
            break;
        case BRT_LESS_OR_EQUAL:
            depthFunc = GL_LEQUAL;
            break;
        case BRT_GREATER_OR_EQUAL:
            depthFunc = GL_GEQUAL;
            break;
        case BRT_EQUAL:
            depthFunc = GL_EQUAL;
            break;
        case BRT_NOT_EQUAL:
            depthFunc = GL_NOTEQUAL;
            break;
        case BRT_NEVER:
            depthFunc = GL_NEVER;
            break;
        case BRT_ALWAYS:
            depthFunc = GL_ALWAYS;
            break;
        default:
            depthFunc = GL_LESS;
        }
        glDepthFunc(depthFunc);
    }
    GL_CHECK_ERROR();
}

// take a pixelmap and palette and convert 8 bit to 32 bit just in time
static void update_paletted_texture(br_pixelmap *src, br_uint_32 *palette) {
    uint32_t* buffer = BrScratchAllocate(sizeof(uint32_t) * src->width * src->height);
    uint32_t* buffer_ptr = buffer;
    br_uint_8* src_px = src->pixels;

    for (int y = 0; y < src->height; y++) {
        for (int x = 0; x < src->width; x++) {
            int index = src_px[y * src->row_bytes + x];
            *buffer_ptr = (0xff000000 | BR_BLU(palette[index]) << 16 | BR_GRN(palette[index]) << 8 | BR_RED(palette[index]));
            buffer_ptr++;
        }
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, src->width, src->height, GL_RGBA, GL_UNSIGNED_BYTE, buffer);
    glGenerateMipmap(GL_TEXTURE_2D);
    BrScratchFree(buffer);
    GL_CHECK_ERROR();
}

static void apply_stored_properties(HVIDEO hVideo, state_stack* state, uint32_t states, shader_data_model* model, GLuint tex_default) {
    br_boolean blending_on;

    /* Only use the states we want (if valid). */
    states = state->valid & states;

    if (states & MASK_STATE_CULL) {
        /*
         * Apply culling states. These are a bit confusing:
         * BRT_ONE_SIDED - Simple, cull back faces. From BRT_ONE_SIDED.
         *
         * BRT_TWO_SIDED - This means the face is two-sided, not to cull
         *                 both sides. From BR_MATF_TWO_SIDED. In the .3ds file
         *                 format, the "two sided" flag means the material is
         *                 visible from the back, or "not culled". fmt/load3ds.c
         *                 sets BR_MATF_TWO_SIDED if this is set, so assume this is
         *                 the correct behaviour.
         *
         * BRT_NONE      - Confusing, this is set if the material has
         *                 BR_MATF_ALWAYS_VISIBLE, but is overridden if
         *                 BR_MATF_TWO_SIDED is set. Assume it means the same
         *                 as BR_MATF_TWO_SIDED.
         */
        switch (state->cull.type) {
        case BRT_ONE_SIDED:
        default: /* Default BRender policy, so default. */
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            break;

        case BRT_TWO_SIDED:
        case BRT_NONE:
            glDisable(GL_CULL_FACE);
            break;
        }
    }

    if (states & MASK_STATE_SURFACE) {
        glActiveTexture(GL_TEXTURE0);

        if (state->surface.colour_source == BRT_SURFACE) {
            br_uint_32 colour = state->surface.colour;
            float r = BR_RED(colour) / 255.0f;
            float g = BR_GRN(colour) / 255.0f;
            float b = BR_BLU(colour) / 255.0f;
            //
            BrVector4Set(&model->surface_colour, r, g, b, state->surface.opacity);
        } else {
            BrVector4Set(&model->surface_colour, 0.0f, 1.0f, 1.0f, state->surface.opacity);
        }

        model->ka = state->surface.ka;
        model->ks = state->surface.ks;
        model->kd = state->surface.kd;
        model->power = state->surface.power;

        switch (state->surface.mapping_source) {
        case BRT_GEOMETRY_MAP:
        default:
            model->uv_source = 0;
            break;

        case BRT_ENVIRONMENT_LOCAL:
            model->uv_source = 1;
            break;

        case BRT_ENVIRONMENT_INFINITE:
            model->uv_source = 2;
            break;
        }

        BrMatrix4Copy23(&model->map_transform, &state->surface.map_transform);

        model->prelit = state->surface.prelighting;
        model->lighting = state->surface.lighting;
    }

    if (states & MASK_STATE_PRIMITIVE) {

        if (state->prim.flags & PRIMF_COLOUR_WRITE)
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        else
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);

        if (state->prim.colour_map) {
            model->disable_colour_key = !(state->prim.flags & PRIMF_COLOUR_KEY);

            glBindTexture(GL_TEXTURE_2D, BufferStoredGLGetTexture(state->prim.colour_map));

            // has the 8 bit color source changed?
            if (state->prim.colour_map->paletted_source_dirty == BR_TRUE) {
                update_paletted_texture(state->prim.colour_map->source, state->prim.colour_map->palette_pointer->entries);
                state->prim.colour_map->paletted_source_dirty = BR_FALSE;
                state->prim.colour_map->palette_revision = state->prim.colour_map->palette_pointer->revision;
            }
            // or has the palette changed?
            else if (state->prim.colour_map->palette_pointer != NULL && state->prim.colour_map->palette_revision != state->prim.colour_map->palette_pointer->revision) {
                update_paletted_texture(state->prim.colour_map->source, state->prim.colour_map->palette_pointer->entries);
                state->prim.colour_map->palette_revision = state->prim.colour_map->palette_pointer->revision;
            }

            // glUniform1i(hVideo->brenderProgram.uniforms.main_texture, hVideo->brenderProgram.mainTextureBinding);
            model->disable_texture = 0;

        } else {

            // todo?
            model->disable_colour_key = 0;
            glBindTexture(GL_TEXTURE_2D, tex_default);
            model->disable_texture = 1;
            // BrVector4Set(&model->surface_colour, 0, 1, 0, 1);
            // glBindTexture(GL_TEXTURE_2D, 27);
            // glUniform1i(hVideo->brenderProgram.uniforms.main_texture, hVideo->brenderProgram.mainTextureBinding);
        }

        GLenum minFilter, magFilter;
        GLfloat maxAnisotropy;
        if (state->prim.filter == BRT_LINEAR && state->prim.mip_filter == BRT_LINEAR) {
            minFilter = GL_LINEAR_MIPMAP_LINEAR;
            magFilter = GL_LINEAR;
            maxAnisotropy = hVideo->maxAnisotropy;
        } else if (state->prim.filter == BRT_LINEAR && state->prim.mip_filter == BRT_NONE) {
            minFilter = GL_LINEAR;
            magFilter = GL_LINEAR;
            maxAnisotropy = 1.0f;
        } else if (state->prim.filter == BRT_NONE && state->prim.mip_filter == BRT_LINEAR) {
            minFilter = GL_NEAREST_MIPMAP_NEAREST;
            magFilter = GL_NEAREST;
            maxAnisotropy = hVideo->maxAnisotropy;
        } else if (state->prim.filter == BRT_NONE && state->prim.mip_filter == BRT_NONE) {
            minFilter = GL_NEAREST;
            magFilter = GL_NEAREST;
            maxAnisotropy = 1.0f;
        } else {
            assert(0);
        }

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)minFilter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)magFilter);

        if (GLAD_GL_EXT_texture_filter_anisotropic)
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, maxAnisotropy);

        blending_on = (state->prim.flags & PRIMF_BLEND) || (state->prim.colour_map != NULL && state->prim.colour_map->blended);
        if (blending_on) {
            glEnable(GL_BLEND);
            model->alpha = state->prim.alpha_val / 255.0f;
            apply_blend_mode(state);
        } else {
            glDisable(GL_BLEND);
        }

        model->fog_enabled = state->prim.fog_enabled;
        BrVector3Set(&model->fog_colour, BR_RED(state->prim.fog_colour) / 255.0f, BR_GRN(state->prim.fog_colour) / 255.0f, BR_BLU(state->prim.fog_colour) / 255.0f);
        model->fog_min = state->prim.fog_min;
        model->fog_max = state->prim.fog_max;
    }
    apply_depth_properties(state, states);
    GL_CHECK_ERROR();
}

/*
 * Binds the vertex array object vao and applies the state of a group, ready for a draw call
 */
static void apply_group_state(br_renderer* renderer, br_renderer_state_stored* stored,
    br_renderer_state_stored* default_state, GLuint vao) {
    state_cache* cache = &renderer->state.cache;
    br_device_pixelmap* screen = renderer->pixelmap->screen;
    br_device_pixelmap* colour_target = renderer->state.current->output.colour;
    HVIDEO hVideo = &screen->asFront.video;
    shader_data_model model;

    ASSERT(screen->use_type == BRT_NONE);
    ASSERT(colour_target != NULL);
    ASSERT(colour_target->use_type == BRT_OFFSCREEN);

    /* Update the per-model cache (matrices and lights) */
    StateGLUpdateModel(cache, &renderer->state.current->matrix);

#if DEBUG
    { /* Check that sceneBegin() actually did it's shit. */

        /* Program */
        GLint p;
        glGetIntegerv(GL_CURRENT_PROGRAM, &p);
        ASSERT(p == hVideo->brenderProgram.program);

        /* FBO */
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &p);
        ASSERT(p == renderer->state.current->output.colour->asBack.glFbo);

        /* Model UBO */
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &p);
        ASSERT(p == hVideo->brenderProgram.uboModel);
    }
#endif

    model.projection_brender = cache->model.p_br;
    model.projection = cache->model.p;
    model.model_view = cache->model.mv;
    model.mvp = cache->model.mvp;
    model.normal_matrix = cache->model.normal;
    model.environment_matrix = cache->model.environment;
    model.eye_m = cache->model.eye_m;

    glBindVertexArray(vao);

    if (stored) {
        // jeff: disable culling to match behavior of existing hardware drivers
        apply_stored_properties(hVideo, &stored->state, MASK_STATE_PRIMITIVE | MASK_STATE_SURFACE /*| MASK_STATE_CULL */,
            &model, screen->asFront.tex_white);
    } else {
        /* If there's no stored state, apply all states from global. */
        GLuint default_tex;
        if (default_state->state.prim.colour_map) {
            default_tex = default_state->state.prim.colour_map->gl_tex;
        } else {
            default_tex = screen->asFront.tex_white;
        }

        renderer->state.current->surface = default_state->state.surface;
        renderer->state.current->prim = default_state->state.prim;
        renderer->state.current->cull = default_state->state.cull;
        // Jeff: disable culling to match behavior of existing hardware drivers
        apply_stored_properties(hVideo, renderer->state.current, MASK_STATE_PRIMITIVE | MASK_STATE_SURFACE /*| MASK_STATE_CULL */, &model, default_tex);
    }

    BrVector4Set(&model.clear_colour, colour_target->asBack.clearColour[0], colour_target->asBack.clearColour[1],
        colour_target->asBack.clearColour[2], colour_target->asBack.clearColour[3]);

    glBufferData(GL_UNIFORM_BUFFER, sizeof(model), &model, GL_STATIC_DRAW);
}

void StoredGLRenderGroup(br_geometry_stored* self, br_renderer* renderer, const gl_groupinfo* groupinfo) {
    apply_group_state(renderer, groupinfo->stored, groupinfo->default_state, self->gl_vao);
    glDrawElements(GL_TRIANGLES, groupinfo->count, GL_UNSIGNED_SHORT, groupinfo->offset);

    renderer->scene_stats.face_group_count++;
    renderer->scene_stats.triangles_rendered_count += groupinfo->group->nfaces;
    renderer->scene_stats.triangles_drawn_count += groupinfo->group->nfaces;
    renderer->scene_stats.vertices_rendered_count += groupinfo->group->nfaces * 3;
    GL_CHECK_ERROR();
}

/*
 * Renders the edges of a prepared model as lines (BR_RSTYLE_EDGES), each edge once. Edges marked coplanar
 * (BR_FACEF_COPLANAR_*) are not drawn. Lines are scaled with the viewport, so that a line is one pixel wide
 * at the resolution of the pixelmap being rendered to. Unlike faces, lines are never deferred to the order
 * table: they are drawn straight away.
 */
void V1ModelGLRenderEdges(br_renderer* renderer, const struct v11model* model, br_renderer_state_stored* default_state) {
    HVIDEO hVideo = &renderer->pixelmap->screen->asFront.video;
    int x, y;
    float width_m, height_m, width;

    DevicePixelmapGLGetViewport(renderer->pixelmap->screen, &x, &y, &width_m, &height_m);
    width = roundf(fminf(width_m, height_m));
    width = fminf(width, hVideo->lineWidthRange[1]);
    width = fmaxf(width, hVideo->lineWidthRange[0]);
    glLineWidth(width);

    for (br_uint_16 g = 0; g < model->ngroups; ++g) {
        const struct v11group* gp = model->groups + g;
        br_size_t max_vertices = (br_size_t)gp->nedges * 2;
        br_size_t drawn_size = ((br_size_t)gp->nedges + 15) & ~(br_size_t)15;
        br_uint_8* drawn;
        br_vector3_f* posn;
        gl_vertex_f* vtx;
        GLsizei count = 0;

        drawn = BrScratchAllocate(drawn_size + max_vertices * (sizeof(br_vector3_f) + sizeof(gl_vertex_f)));
        posn = (br_vector3_f*)(drawn + drawn_size);
        vtx = (gl_vertex_f*)(posn + max_vertices);
        BrMemSet(drawn, 0, gp->nedges);

        for (br_uint_16 f = 0; f < gp->nfaces; ++f) {
            for (int e = 0; e < 3; ++e) {
                br_uint_16 edge = gp->edges[f].v[e];

                /* Edge numbers start at 1, 0 marks a coplanar edge */
                if (edge == 0 || drawn[edge]) {
                    continue;
                }
                drawn[edge] = 1;
                for (int k = 0; k < 2; ++k, ++count) {
                    br_uint_16 v = gp->vertex_numbers[f].v[(e + k) % 3];

                    posn[count] = *(br_vector3_f*)(gp->position + v);
                    vtx[count].map = *(br_vector2_f*)(gp->map + v);
                    vtx[count].n = *(br_vector3_f*)(gp->normal + v);
                    vtx[count].c.v[0] = BR_RED(gp->vertex_colours[v]) / 255.0f;
                    vtx[count].c.v[1] = BR_GRN(gp->vertex_colours[v]) / 255.0f;
                    vtx[count].c.v[2] = BR_BLU(gp->vertex_colours[v]) / 255.0f;
                    vtx[count].c.v[3] = BR_ALPHA(gp->vertex_colours[v]) / 255.0f;
                }
            }
        }

        if (count == 0) {
            BrScratchFree(drawn);
            continue;
        }

        glBindBuffer(GL_ARRAY_BUFFER, hVideo->lines.vbo_posn);
        glBufferData(GL_ARRAY_BUFFER, count * sizeof(br_vector3_f), posn, GL_STREAM_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, hVideo->lines.vbo);
        glBufferData(GL_ARRAY_BUFFER, count * sizeof(gl_vertex_f), vtx, GL_STREAM_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        /* Applying the state can take the scratchpad to update a paletted texture */
        BrScratchFree(drawn);

        apply_group_state(renderer, gp->stored, default_state, hVideo->lines.vao);
        glDrawArrays(GL_LINES, 0, count);

        renderer->scene_stats.face_group_count++;
    }
    renderer->frame_stats.model_count++;
    GL_CHECK_ERROR();
}
