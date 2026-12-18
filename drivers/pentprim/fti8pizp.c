#include "brender.h"
#include "priminfo.h"
#include "pfpsetup.h"
#include "work.h"
#include "x86emu.h"
#include "common.h"
#include "fpwork.h"
#include <stdio.h>

#define work_main_i				workspace.xm
#define work_main_d_i			workspace.d_xm
#define work_main_y				workspace.t_y

#define work_top_count			workspace.topCount
#define work_top_i				workspace.x1
#define work_top_d_i			workspace.d_x1

#define work_bot_count			workspace.bottomCount
#define work_bot_i				workspace.x2
#define work_bot_d_i			workspace.d_x2

#define work_pz_current			workspace.s_z
#define work_pz_grad_x			workspace.d_z_x
#define work_pz_d_nocarry		workspace.d_z_y_0
#define work_pz_d_carry			workspace.d_z_y_1

#define work_pi_current			workspace.s_i
#define work_pi_grad_x			workspace.d_i_x
#define work_pi_d_nocarry		workspace.d_i_y_0
#define work_pi_d_carry			workspace.d_i_y_1

// The version of BRender shipped with Carmageddon disabled perspective cheating for blended triangles
// BRender v1.3.2 has perspective cheating enabled except for fogged triangles
#define ENABLE_PERSPECTIVE_CHEAT_FOR_BLEND 0

// non-perspective if following cheat mode
void BR_ASM_CALL TriangleRender_ZT_I8_D16_POW2(brp_block *block, int pow2, int skip_setup, brp_vertex* v0, brp_vertex* v1, brp_vertex* v2);
void BR_ASM_CALL TriangleRender_ZTB_I8_D16_POW2(brp_block *block, int pow2, int skip_setup, brp_vertex* v0, brp_vertex* v1, brp_vertex* v2);
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_POW2(brp_block *block, int pow2, int skip_setup, brp_vertex* v0, brp_vertex* v1, brp_vertex* v2);

typedef struct tSize_specific_params {
    int pre;
    int incu;
    int decu;
    int incv;
    int decv;
    int post1;
    int post2;
} tSize_specific_params;

enum tScan_direction {
    eScan_direction_i,
    eScan_direction_d,
    eScan_direction_b,
};

enum tTrapezium_size {
    eTrapezium_size_32x32,
    eTrapezium_size_64x64,
    eTrapezium_size_128x128,
    eTrapezium_size_256x256,
};

// 	<>,\
// 	<inc al>,<dec al>,<inc ah>,<dec ah>,\
// 	<>,<>
// TrapeziumRender_ZPT_I8_D16 256,b,\
// 	<>,\
// 	<inc al>,<dec al>,<inc ah>,<dec ah>,\
// 	<>,<>

static const tSize_specific_params size_specific_params[] = {
    // 32x32
    { .pre = 3, .incu = 8, .decu = 8, .incv = 1, .decv = 1, .post1 = 3, .post2 = 0x03ff },
    // 64x64
    { .pre = 2, .incu = 4, .decu = 4, .incv = 1, .decv = 1, .post1 = 2, .post2 = 0x0fff },
    // 128x128
    { .pre = 1, .incu = 2, .decu = 2, .incv = 1, .decv = 1, .post1 = 2, .post2 = 0x3fff },
    // 256x256
    { .pre = 0, .incu = 1, .decu = 1, .incv = 1, .decv = 1, .post1 = 0, .post2 = 0xffffffff },
};

static inline void ScanlineRender_ZPT_I8_D16(int dirn, const tSize_specific_params *sized_params, int udirn, int vdirn, tFog_enabled fogging, tBlend_enabled blend) {
    // Local copies of the work state, so the compiler can keep them in registers
    struct perspective_scan tsl = work.tsl;
    const tSize_specific_params sp = *sized_params;
    void* const tex_base = work.texture.base;
    uint8_t* const shade_tab = work.shade_table;
    uint8_t* const blend_tab = work.blend_table;
    // Local x86 register emulation (instead of the globals), so the compiler can keep them in registers
    x86_reg eax, ebx, ecx, edx, ebp, edi, esi;
    x86emu_state_t x86_state;

    // ; Make temporary copies of parameters that change
	// ;

    // mov		edx,work.pu.current
    edx.v = work.pu.current;
    // mov		esi,work.pu.grad_x
    esi.v = work.pu.grad_x;

    if (udirn == eScan_direction_i) {
        // mov		ebx,work.pq.current
        ebx.v = work.pq.current;
        // mov		ecx,work.pq.grad_x
        ecx.v = work.pq.grad_x;
        // sub		edx,ebx				; Move error into the range -1..0
        edx.v -= ebx.v;
        // sub		esi,ecx
        esi.v -= ecx.v;
    }

     // mov		ebp,work.pv.current
    ebp.v = work.pv.current;
    // mov		edi,work.pv.grad_x
    edi.v = work.pv.grad_x;

    // ifidni <vdirn>,<i>
    if (vdirn == eScan_direction_i) {
        // ifdifi <udirn>,<i>
        if (udirn != eScan_direction_i) {
            // mov		ebx,work.pq.current
            ebx.v = work.pq.current;
            // mov		ecx,work.pq.grad_x
            ecx.v = work.pq.grad_x;
        }

        // sub		ebp,ebx				; Move error into the range -1..0
        ebp.v -= ebx.v;
        // sub		edi,ecx
        edi.v -= ecx.v;

    }

    // mov		work.tsl.u_numerator, edx
    tsl.u_numerator = edx.v;
    // mov		work.tsl.du_numerator, esi
    tsl.du_numerator = esi.v;
    // mov		work.tsl.v_numerator, ebp
    tsl.v_numerator = ebp.v;
    // mov		work.tsl.dv_numerator, edi
    tsl.dv_numerator = edi.v;
    // mov		esi,work.texture.base
    esi.ptr_v = tex_base;
    // mov		eax,work.tsl.source
    eax.v = tsl.source;
    // mov		edi,work.tsl.start
    edi.ptr_v = tsl.start;
    // mov		ebp,work.tsl.zstart
    ebp.ptr_v = tsl.zstart;
    // mov		ebx,work_pz_current
    ebx.v = work_pz_current;
    // mov		edx,work.pq.current
    edx.v = work.pq.current;
    // ror		ebx,16					; Swap z words
    ROR16(ebx);
    // mov		work.tsl.denominator,edx
    tsl.denominator = edx.v;
    // mov		work.tsl.z,ebx
    tsl.z = ebx.v;
    // mov		work.tsl.dest,edi
    tsl.dest = edi.ptr_v;

next_pixel:
	// ; Texel fetch and store section
	// ;
	// ; eax = source offset
	// ; ebx = new z value
	// ; ecx = texel
	// ; edx = old z value, shade table
	// ; esi = texture base
	// ; edi = dest
	// ; ebp = zdest

	// ; Perform z buffer test and get texel
	// ;

    // mov		dl,[ebp]
    edx.short_low = *ebp.ptr_16;
    // mov		cl,[eax+esi]
    ecx.l = esi.ptr_8[eax.v];

    // mov		dh,[ebp+1]
    // no-op - already read both depth bytes
    // mov		edi,work.tsl.dest
    edi.ptr_8 = (uint8_t*)tsl.dest;

    // cmp		bx,dx
    // ja		nodraw
    if (ebx.short_low > edx.short_low) {
        goto nodraw;
    }

	// ; Test for transparency
	// ;
    // test	cl,cl
    // jz		nodraw
    if (ecx.l == 0) {
        goto nodraw;
    }

    // ifidni <fogging>,<F>
    if (fogging == eFog_yes) {
        // ifidni <blend>,<B>
        if (blend == eBlend_yes) {
            // ; Look texel up in fog table + blend table, store texel
            // not implemented
            BrAbort();
        } else {
            // ; Look texel up in fog table, store texel and z
            // not implemented
            BrAbort();
        }
    } else if (blend == eBlend_yes) {
        // ; Look texel up in blend table, store texel
        // ;
        // and     ecx,0ffh
        ecx.v &= 0xff;
        // mov     edx,work.blend_table
        edx.ptr_8 = blend_tab;
        // mov     ch,[edi]
        ecx.h = *edi.ptr_8;
        // ;AGI stall
        // mov     cl,[edx+ecx]
        ecx.l = edx.ptr_8[ecx.v];
        // mov     [edi],cl
        *edi.ptr_8 = ecx.l;

    } else {
        // ; Store texel and z
	    // ;
        // mov     [ebp],bx
        *ebp.ptr_16 = ebx.short_low;
        // mov     [edi],cl
        *edi.ptr_8 = ecx.l;
    }

nodraw:

	// ; Linear interpolation section
	// ;
	// ; eax =
	// ; ebx = z
	// ; ecx = dz
	// ; edx =
	// ; esi =
	// ; edi = dest
	// ; ebp = zdest

	// ; Prepare source offset for modification
	// ;

    // pre
    eax.v <<= sp.pre;
    // mov		ecx,work.tsl._end
    ecx.ptr_v = tsl.end;
    // ; Update destinations and check for end of scan
    // ;
    // inc_&dirn	edi
    INC_D(edi.ptr_8, dirn);
    // add_&dirn	ebp,2
    ADD_D(ebp.ptr_8, 2, dirn);

    // cmp		edi,ecx
    // jg_&dirn    ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_done
    if (dirn == DIR_F && edi.v > ecx.v || dirn == DIR_B && edi.v < ecx.v) {
        { work.tsl = tsl; return; }
    }

    // ; Interpolate z
    // ;
    // mov		ecx,work.tsl.dz
    ecx.v = tsl.dz;
    // mov		work.tsl.dest,edi
    tsl.dest = edi.ptr_v;
    // add_&dirn	ebx,ecx
    ADD_SET_CF_D(ebx.v, ecx.v, dirn);
    // mov		work.tsl.zdest,ebp
    tsl.zdest = ebp.ptr_v;
    // adc_&dirn	ebx,0		; carry into integer part of z
    ADC_D(ebx.v, 0, dirn);

    // ; Perspective interpolation section
	// ;
	// ; eax = source offset
	// ; ebx = u
	// ; ecx = v
	// ; edx = q
	// ; esi =
	// ; edi = du,dv
	// ; ebp = dq
	// ;

    // mov		edx,work.tsl.denominator
    edx.v = tsl.denominator;
    // mov		work.tsl.z,ebx
    tsl.z = ebx.v;
    // mov		ebp,work.tsl.ddenominator
    ebp.v = tsl.ddenominator;
    // mov		ebx,work.tsl.u_numerator
    ebx.v = tsl.u_numerator;
    // mov		edi,work.tsl.du_numerator
    edi.v = tsl.du_numerator;
    // ; Interpolate u numerator and denominator
    // ;
    // add_&dirn	edx,ebp
    ADD_D(edx.v, ebp.v, dirn);
    // add_&dirn	ebx,edi
    ADD_D(ebx.v, edi.v, dirn);
    // mov		ecx,work.tsl.v_numerator
    ecx.v = tsl.v_numerator;

    // ifidni <udirn>,<b>
    if (udirn == eScan_direction_b) {

        // ; Check for u error going outside range 0..1
        // ;
        // jge		nodecu
        if (ebx.int_val >= 0) {
            goto nodecu;
        }
        // ; Adjust u downward
        // ;
deculoop:
        // decu
        eax.l -= sp.decu;
        // add		edi,ebp
        edi.v += ebp.v;
        // add		ebx,edx
        ebx.v += edx.v;
        // jl		deculoop
        if (ebx.int_val < 0) {
            goto deculoop;
        }
        // mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
        // jmp		doneu
        goto doneu;
nodecu:
        // cmp		ebx,edx
        // jl		doneu
        if (ebx.int_val < edx.int_val) {
            goto doneu;
        }
        // ; Adjust u upward
        // ;
inculoop:
        // incu
        eax.l += sp.incu;
        // sub		edi,ebp
        edi.v -= ebp.v;
        // sub		ebx,edx
        ebx.v -= edx.v;
        // cmp		ebx,edx
        // jge		inculoop
        if (ebx.int_val >= edx.int_val) {
            goto inculoop;
        }
        // mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
        // vslot
        // no op

    } else {

        // ; Check for u error going outside range 0..1
	    // ;
        // jl_&udirn	doneu
        if (udirn == eScan_direction_i && ebx.int_val < 0) {
            goto doneu;
        } else if (udirn == eScan_direction_b && ebx.int_val > 0) {
            goto doneu;
        } else if (udirn == eScan_direction_d && ebx.int_val >= 0) {
            goto doneu;
        }

        // ; Adjust u
	    // ;
stepuloop:
        // ifidni <udirn>,<i>
        // incu
        if (udirn == eScan_direction_i) {
            eax.l += sp.incu;
        }
        // else
		// decu
        else {
            eax.l -= sp.decu;
        }
        // endif

        // sub_&udirn	edi,ebp
        // sub_&udirn	ebx,edx
        if (udirn == eScan_direction_i) {
            edi.v -= ebp.v;
            SUB_AND_SET_CF(ebx.v, edx.v);
        } else if (udirn == eScan_direction_b) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ebx.v, edx.v);
        } else if (udirn == eScan_direction_d) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ebx.v, edx.v);
        }

        // jge_&udirn	stepuloop
        if (udirn == eScan_direction_i && ebx.int_val >= 0) {
            goto stepuloop;
        } else if (udirn == eScan_direction_b && ebx.int_val <= 0) {
            goto stepuloop;
        } else if (udirn == eScan_direction_d && x86_state.cf == 0) {
            goto stepuloop;
        }

		// mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
		// vslot

    }


doneu:
    // mov		edi,work.tsl.dv_numerator
    edi.v = tsl.dv_numerator;
    // mov		work.tsl.u_numerator,ebx
    tsl.u_numerator = ebx.v;
    // ; Interpolate v numerator
    // ;
    // add_&dirn	ecx,edi
    ADD_D(ecx.v, edi.v, dirn);
    // mov		work.tsl.denominator,edx
    tsl.denominator = edx.v;


    // ifidni <vdirn>,<b>
    if (vdirn == eScan_direction_b) {
        // ; Check for v error going outside range 0..1
        // ;
        // uslot
        // no-op
        // jge		nodecv
        if (ecx.int_val >= 0) {
            goto nodecv;
        }
        // ; Adjust v downward
        // ;
decvloop:
        // decv
        eax.h -= sp.decv;
        // add		edi,ebp
        edi.v += ebp.v;
        // add		ecx,edx
        ecx.v += edx.v;
        // jl		decvloop
        if (ecx.int_val < 0) {
            goto decvloop;
        }
        // mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
        // jmp		donev
        goto donev;
nodecv:
        // cmp		ecx,edx
        // jl		donev
        if (ecx.int_val < edx.int_val) {
            goto donev;
        }
        // ; Adjust v upward
        // ;
incvloop:
        // incv
        eax.h += sp.incv;
        // sub		edi,ebp
        edi.v -= ebp.v;
        // sub		ecx,edx
        ecx.v -= edx.v;
        // cmp		ecx,edx
        // jge		incvloop
        if (ecx.int_val >= edx.int_val) {
            goto incvloop;
        }
        // mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
        // vslot
        // no-op
    } else {
        // ; Check for v error going outside range 0..1
	    // ;
        // uslot
		// jl_&vdirn	donev
        if (vdirn == eScan_direction_i && ecx.int_val < 0) {
            goto donev;
        } else if (vdirn == eScan_direction_b && ecx.int_val > 0) {
            goto donev;
        } else if (vdirn == eScan_direction_d && ecx.int_val >= 0) {
            goto donev;
        }

        // ; Adjust v
        // ;
stepvloop:

        // ifidni <vdirn>,<i>
        //         incv
        // else
        //         decv
        // endif
        if (vdirn == eScan_direction_i) {
            eax.h += sp.incv;
        } else {
            eax.h -= sp.decv;
        }

        // sub_&vdirn	edi,ebp
        // sub_&vdirn	ecx,edx
        // jge_&vdirn	stepvloop
        if (vdirn == eScan_direction_i) {
            edi.v -= ebp.v;
            SUB_AND_SET_CF(ecx.v, edx.v);
            if (ecx.int_val >= 0) {
                goto stepvloop;
            }
        } else if (vdirn == eScan_direction_b) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ecx.v, edx.v);
            if (ecx.int_val <= 0) {
                goto stepvloop;
            }
        } else if (vdirn == eScan_direction_d) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ecx.v, edx.v);
            if (x86_state.cf == 0) {
                goto stepvloop;
            }
        }

		// mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
		// vslot
        // no-op
    }

donev:

	// ; Fix wrapping of source offset after modification
	// ;
    // post1
    eax.v >>= sp.post1;
    // mov	work.tsl.v_numerator,ecx
    tsl.v_numerator = ecx.v;

    // post2
    eax.v &= sp.post2;
    // mov		ebp,work.tsl.zdest
    ebp.ptr_v = tsl.zdest;

    // mov		ebx,work.tsl.z
    ebx.v = tsl.z;
    // jmp		next_pixel
    goto next_pixel;
}


// Plain C version of ScanlineRender_ZPT_I8_D16 (non-fogged case).
// Produces bit-identical output to the x86-derived version above, but keeps all state in
// local variables, and the size / direction / blend parameters are compile-time constants
// after inlining. On ARM this is much faster than the register-emulating version.
#if defined(_MSC_VER)
#define PP_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define PP_FORCE_INLINE inline __attribute__((always_inline))
#else
#define PP_FORCE_INLINE inline
#endif

#define ZPT_AL_ADD(s, k) (((s) & ~0xffu) | (((s) + (uint32_t)(k)) & 0xffu))
#define ZPT_AL_SUB(s, k) (((s) & ~0xffu) | (((s) - (uint32_t)(k)) & 0xffu))
#define ZPT_AH_ADD(s) (((s) & ~0xff00u) | (((s) + 0x100u) & 0xff00u))
#define ZPT_AH_SUB(s) (((s) & ~0xff00u) | (((s) - 0x100u) & 0xff00u))

static PP_FORCE_INLINE void ScanlineFast_ZPT_I8_D16(const int dirn, const int PRE, const int INCU, const int POST1, const uint32_t POST2,
    const int udirn, const int vdirn, const int blend) {
    uint32_t un = work.pu.current, dun = work.pu.grad_x;
    uint32_t vn = work.pv.current, dvn = work.pv.grad_x;
    const uint32_t pq = work.pq.current, dpq = work.pq.grad_x;
    if (udirn == eScan_direction_i) { un -= pq; dun -= dpq; }
    if (vdirn == eScan_direction_i) { vn -= pq; dvn -= dpq; }
    uint32_t den = pq;
    const uint32_t dden = work.tsl.ddenominator;
    const uint32_t dz = work.tsl.dz;
    uint32_t z = ((uint32_t)work_pz_current >> 16) | ((uint32_t)work_pz_current << 16);
    uint32_t src = work.tsl.source;
    const uint8_t* const tex = work.texture.base;
    const uint8_t* const btab = work.blend_table;
    uint8_t* const start = (uint8_t*)work.tsl.start;
    uint8_t* dst = start;
    uint16_t* zp = (uint16_t*)work.tsl.zstart;
    const uintptr_t end = (uintptr_t)work.tsl.end;

    for (;;) {
        const uint32_t t = tex[src];
        const uint32_t zo = *zp;
        if ((z & 0xffffu) <= zo && t != 0) {
            if (blend) {
                *dst = btab[((uint32_t)*dst << 8) | t];
            } else {
                *zp = (uint16_t)z;
                *dst = (uint8_t)t;
            }
        }
        if (dirn == DIR_F) {
            if ((uintptr_t)(dst + 1) > end) break;
            dst++; zp++;
            { uint32_t s = z + dz; z = s + (s < dz); }
            den += dden; un += dun; vn += dvn;
        } else {
            if ((uintptr_t)(dst - 1) < end) break;
            dst--; zp--;
            { uint32_t c = z < dz; z = z - dz - c; }
            den -= dden; un -= dun; vn -= dvn;
        }

        uint32_t s = src << PRE;
        if (udirn == eScan_direction_b) {
            if ((int32_t)un >= 0) {
                if ((int32_t)un >= (int32_t)den) {
                    do { s = ZPT_AL_ADD(s, INCU); dun -= dden; un -= den; } while ((int32_t)un >= (int32_t)den);
                }
            } else {
                do { s = ZPT_AL_SUB(s, INCU); dun += dden; un += den; } while ((int32_t)un < 0);
            }
        } else if (udirn == eScan_direction_i) {
            if ((int32_t)un >= 0) {
                do { s = ZPT_AL_ADD(s, INCU); dun -= dden; un -= den; } while ((int32_t)un >= 0);
            }
        } else {
            if ((int32_t)un < 0) {
                uint32_t c;
                do { s = ZPT_AL_SUB(s, INCU); dun += dden; un += den; c = un < den; } while (!c);
            }
        }
        if (vdirn == eScan_direction_b) {
            if ((int32_t)vn >= 0) {
                if ((int32_t)vn >= (int32_t)den) {
                    do { s = ZPT_AH_ADD(s); dvn -= dden; vn -= den; } while ((int32_t)vn >= (int32_t)den);
                }
            } else {
                do { s = ZPT_AH_SUB(s); dvn += dden; vn += den; } while ((int32_t)vn < 0);
            }
        } else if (vdirn == eScan_direction_i) {
            if ((int32_t)vn >= 0) {
                do { s = ZPT_AH_ADD(s); dvn -= dden; vn -= den; } while ((int32_t)vn >= 0);
            }
        } else {
            if ((int32_t)vn < 0) {
                uint32_t c;
                do { s = ZPT_AH_SUB(s); dvn += dden; vn += den; c = vn < den; } while (!c);
            }
        }
        src = (s >> POST1) & POST2;
    }
    work.tsl.u_numerator = un;
    work.tsl.du_numerator = dun;
    work.tsl.v_numerator = vn;
    work.tsl.dv_numerator = dvn;
    work.tsl.denominator = den;
    work.tsl.z = z;
    if (dst != start) work.tsl.zdest = (char*)zp;
    work.tsl.dest = (char*)dst;
}


static PP_FORCE_INLINE void ScanlineDispatch_ZPT_I8_D16(int dirn, const tSize_specific_params* sp, int udirn, int vdirn, tFog_enabled fogging, tBlend_enabled blend) {
    if (fogging == eFog_yes) {
        ScanlineRender_ZPT_I8_D16(dirn, sp, udirn, vdirn, fogging, blend);
        return;
    }
    ScanlineFast_ZPT_I8_D16(dirn, sp->pre, sp->incu, sp->post1, sp->post2, udirn, vdirn, blend);
}

static inline void ScanlineRender_ZPTI_I8_D16(int dirn, const tSize_specific_params *sized_params, int udirn, int vdirn, tFog_enabled fogging, tBlend_enabled blend) {
    // Local copies of the work state, so the compiler can keep them in registers
    struct perspective_scan tsl = work.tsl;
    const tSize_specific_params sp = *sized_params;
    void* const tex_base = work.texture.base;
    uint8_t* const shade_tab = work.shade_table;
    uint8_t* const blend_tab = work.blend_table;
    // Local x86 register emulation (instead of the globals), so the compiler can keep them in registers
    x86_reg eax, ebx, ecx, edx, ebp, edi, esi;
    x86emu_state_t x86_state;

    // mov		edx,work.pu.current
    edx.v = work.pu.current;
    // mov		esi,work.pu.grad_x
    esi.v = work.pu.grad_x;

    if (udirn == eScan_direction_i) {
        // mov		ebx,work.pq.current
        ebx.v = work.pq.current;
        // mov		ecx,work.pq.grad_x
        ecx.v = work.pq.grad_x;
        // sub		edx,ebx				; Move error into the range -1..0
        edx.v -= ebx.v;
        // sub		esi,ecx
        esi.v -= ecx.v;
    }

     // mov		ebp,work.pv.current
    ebp.v = work.pv.current;
    // mov		edi,work.pv.grad_x
    edi.v = work.pv.grad_x;

    // ifidni <vdirn>,<i>
    if (vdirn == eScan_direction_i) {
        // ifdifi <udirn>,<i>
        if (udirn != eScan_direction_i) {
            // mov		ebx,work.pq.current
            ebx.v = work.pq.current;
            // mov		ecx,work.pq.grad_x
            ecx.v = work.pq.grad_x;
        }

        // sub		ebp,ebx				; Move error into the range -1..0
        ebp.v -= ebx.v;
        // sub		edi,ecx
        edi.v -= ecx.v;

    }

    // mov		work.tsl.u_numerator, edx
    tsl.u_numerator = edx.v;
    // mov		work.tsl.du_numerator, esi
    tsl.du_numerator = esi.v;
    // mov		work.tsl.v_numerator, ebp
    tsl.v_numerator = ebp.v;
    // mov		work.tsl.dv_numerator, edi
    tsl.dv_numerator = edi.v;
    // mov		esi,work.texture.base
    esi.ptr_v = tex_base;
    // mov		eax,work.tsl.source
    eax.v = tsl.source;
    // mov		edi,work.tsl.start
    edi.ptr_v = tsl.start;
    // mov		ebp,work.tsl.zstart
    ebp.ptr_v = tsl.zstart;
    // mov		ebx,work_pz_current
    ebx.v = work_pz_current;

    // mov		edx,work_pi_current
    edx.v = work_pi_current;
    // ror		ebx,16					; Swap z words
    ROR16(ebx);
    // mov		work.tsl.i,edx
    tsl.i = edx.v;
    // mov		work.tsl.z,ebx
    tsl.z = ebx.v;
    // mov		edx,work.pq.current
    edx.v = work.pq.current;
    // mov		work.tsl.denominator,edx
    tsl.denominator = edx.v;

next_pixel:
	// ; Texel fetch and store section
	// ;
	// ; eax = source offset
	// ; ebx = new z value
	// ; ecx = texel
	// ; edx = old z value, shade table
	// ; esi = texture base
	// ; edi = dest
	// ; ebp = zdest

	// ; Perform z buffer test and get texel
	// ;

    // mov		dx,[ebp]
    edx.short_low = *ebp.ptr_16;
    // xor		ecx,ecx
    ecx.v = 0;
    // mov		ebx,work.tsl.z
    ebx.v = tsl.z;
    // mov		cl,[eax+esi]
    ecx.l = esi.ptr_8[eax.v];

    // cmp		bx,dx
    // ja		nodraw
    if (ebx.short_low > edx.short_low) {
        goto nodraw;
    }

    // ; Get intensity
	// ;
    // mov		edx,work.shade_table
    edx.ptr_8 = shade_tab;
    // mov		ch,byte ptr (work.tsl.i+2)
    ecx.h = BYTE2(tsl.i);

	// ; Test for transparency
	// ;
    // test	cl,cl
    // jz		nodraw
    if (ecx.l == 0) {
        goto nodraw;
    }

    // ifidni <fogging>,<F>
    if (fogging == 1) {
        // ifidni <blend>,<B>
        if (blend == 1) {
            // ; Look texel up in shade table, fog table, blend table, store texel
            // not implemented
            BrFailure("Not implemented");
        } else {
            // ; Look texel up in shade table + fog table, store texel and z
            // not implemented
            BrAbort();
        }
    } else if (blend == 1) {
        // ; Look texel up in shade table + blend table, store texel
        // not implemented
        BrAbort();
    } else {
        // ; Look texel up in shade table, store texel and z
	    // ;
        // mov     [ebp],bx
        *ebp.ptr_16 = ebx.short_low;
        // mov     cl,[ecx+edx]
        ecx.l = edx.ptr_8[ecx.v];
        // mov     [edi],cl
        *edi.ptr_8 = ecx.l;
    }

nodraw:

	// ; Linear interpolation section
	// ;
	// ; eax =
	// ; ebx = z
	// ; ecx = dz, i
	// ; edx = di
	// ; esi =
	// ; edi = dest
	// ; ebp = zdest

	// ; Prepare source offset for modification
	// ;

    // pre
    eax.v <<= sp.pre;
    // mov		ecx,work.tsl._end
    ecx.ptr_8 = (uint8_t*)tsl.end;
    // ; Update destinations and check for end of scan
    // ;
    // inc_&dirn	edi
    INC_D(edi.ptr_8, dirn);
    // add_&dirn	ebp,2
    ADD_D(ebp.ptr_8, 2, dirn);
    // cmp		edi,ecx
    // jg_&dirn    ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_done
    if (dirn == DIR_F && edi.v > ecx.v || dirn == DIR_B && edi.v < ecx.v) {
        { work.tsl = tsl; return; }
    }


    // ; Interpolate z and i
    // ;
    // mov		ecx,work.tsl.dz
    ecx.v = tsl.dz;
    // mov		edx,work.tsl._di
    edx.v = tsl.di;
    // add_&dirn	ebx,ecx
    ADD_SET_CF_D(ebx.v, ecx.v, dirn);
    // mov		ecx,work.tsl.i
    ecx.v = tsl.i;
    // adc_&dirn	ebx,0		; carry into integer part of z
    ADC_D(ebx.v, 0, dirn);
    // add_&dirn	ecx,edx
    ADD_D(ecx.v, edx.v, dirn);
    // mov		work.tsl.dest,edi
    tsl.dest = edi.ptr_v;
    // mov		work.tsl.zdest,ebp
    tsl.zdest = ebp.ptr_v;
    // mov		work.tsl.z,ebx
    tsl.z = ebx.v;
    // mov		work.tsl.i,ecx
    tsl.i = ecx.v;

    // ; Perspective interpolation section
	// ;
	// ; eax = source offset
	// ; ebx = u
	// ; ecx = v
	// ; edx = q
	// ; esi =
	// ; edi = du,dv
	// ; ebp = dq
	// ;

    // mov		edx,work.tsl.denominator
    edx.v = tsl.denominator;
    // mov		ebp,work.tsl.ddenominator
    ebp.v = tsl.ddenominator;
    // mov		ebx,work.tsl.u_numerator
    ebx.v = tsl.u_numerator;
    // mov		edi,work.tsl.du_numerator
    edi.v = tsl.du_numerator;
    // ; Interpolate u numerator and denominator
    // ;
    // add_&dirn	edx,ebp
    ADD_D(edx.v, ebp.v, dirn);
    // add_&dirn	ebx,edi
    ADD_D(ebx.v, edi.v, dirn);
    // mov		ecx,work.tsl.v_numerator
    ecx.v = tsl.v_numerator;

    // ifidni <udirn>,<b>
    if (udirn == eScan_direction_b) {

        // ; Check for u error going outside range 0..1
        // ;
        // jge		nodecu
        if (ebx.int_val >= 0) {
            goto nodecu;
        }
        // ; Adjust u downward
        // ;
deculoop:
        // decu
        eax.l -= sp.decu;
        // add		edi,ebp
        edi.v += ebp.v;
        // add		ebx,edx
        ebx.v += edx.v;
        // jl		deculoop
        if (ebx.int_val < 0) {
            goto deculoop;
        }
        // mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
        // jmp		doneu
        goto doneu;
nodecu:
        // cmp		ebx,edx
        // jl		doneu
        if (ebx.int_val < edx.int_val) {
            goto doneu;
        }
        // ; Adjust u upward
        // ;
inculoop:
        // incu
        eax.l += sp.incu;
        // sub		edi,ebp
        edi.v -= ebp.v;
        // sub		ebx,edx
        ebx.v -= edx.v;
        // cmp		ebx,edx
        // jge		inculoop
        if (ebx.int_val >= edx.int_val) {
            goto inculoop;
        }
        // mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
        // vslot
        // no op

    } else {

        // ; Check for u error going outside range 0..1
	    // ;
        // jl_&udirn	doneu
        if (udirn == eScan_direction_i && ebx.int_val < 0) {
            goto doneu;
        } else if (udirn == eScan_direction_b && ebx.int_val > 0) {
            goto doneu;
        } else if (udirn == eScan_direction_d && ebx.int_val >= 0) {
            goto doneu;
        }

        // ; Adjust u
	    // ;
stepuloop:
        // ifidni <udirn>,<i>
        // incu
        if (udirn == eScan_direction_i) {
            eax.l += sp.incu;
        }
        // else
		// decu
        else {
            eax.l -= sp.decu;
        }
        // endif

        // sub_&udirn	edi,ebp
        // sub_&udirn	ebx,edx
        if (udirn == eScan_direction_i) {
            edi.v -= ebp.v;
            SUB_AND_SET_CF(ebx.v, edx.v);
        } else if (udirn == eScan_direction_b) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ebx.v, edx.v);
        } else if (udirn == eScan_direction_d) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ebx.v, edx.v);
        }

        // jge_&udirn	stepuloop
        if (udirn == eScan_direction_i && ebx.int_val >= 0) {
            goto stepuloop;
        } else if (udirn == eScan_direction_b && ebx.int_val <= 0) {
            goto stepuloop;
        } else if (udirn == eScan_direction_d && x86_state.cf == 0) {
            goto stepuloop;
        }

		// mov		work.tsl.du_numerator,edi
        tsl.du_numerator = edi.v;
		// vslot

    }


doneu:
    // mov		edi,work.tsl.dv_numerator
    edi.v = tsl.dv_numerator;
    // mov		work.tsl.u_numerator,ebx
    tsl.u_numerator = ebx.v;
    // ; Interpolate v numerator
    // ;
    // add_&dirn	ecx,edi
    ADD_D(ecx.v, edi.v, dirn);
    // mov		work.tsl.denominator,edx
    tsl.denominator = edx.v;


    // ifidni <vdirn>,<b>
    if (vdirn == eScan_direction_b) {
        // ; Check for v error going outside range 0..1
        // ;
        // uslot
        // no-op
        // jge		nodecv
        if (ecx.int_val >= 0) {
            goto nodecv;
        }
        // ; Adjust v downward
        // ;
decvloop:
        // decv
        eax.h -= sp.decv;
        // add		edi,ebp
        edi.v += ebp.v;
        // add		ecx,edx
        ecx.v += edx.v;
        // jl		decvloop
        if (ecx.int_val < 0) {
            goto decvloop;
        }
        // mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
        // jmp		donev
        goto donev;
nodecv:
        // cmp		ecx,edx
        // jl		donev
        if (ecx.int_val < edx.int_val) {
            goto donev;
        }
        // ; Adjust v upward
        // ;
incvloop:
        // incv
        eax.h += sp.incv;
        // sub		edi,ebp
        edi.v -= ebp.v;
        // sub		ecx,edx
        ecx.v -= edx.v;
        // cmp		ecx,edx
        // jge		incvloop
        if (ecx.int_val >= edx.int_val) {
            goto incvloop;
        }
        // mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
        // vslot
        // no-op
    } else {
        // ; Check for v error going outside range 0..1
	    // ;
        // uslot
		// jl_&vdirn	donev
        if (vdirn == eScan_direction_i && ecx.int_val < 0) {
            goto donev;
        } else if (vdirn == eScan_direction_b && ecx.int_val > 0) {
            goto donev;
        } else if (vdirn == eScan_direction_d && ecx.int_val >= 0) {
            goto donev;
        }

        // ; Adjust v
        // ;
stepvloop:

        // ifidni <vdirn>,<i>
        //         incv
        // else
        //         decv
        // endif
        if (vdirn == eScan_direction_i) {
            eax.h += sp.incv;
        } else {
            eax.h -= sp.decv;
        }

        // sub_&vdirn	edi,ebp
        // sub_&vdirn	ecx,edx
        // jge_&vdirn	stepvloop
        if (vdirn == eScan_direction_i) {
            edi.v -= ebp.v;
            SUB_AND_SET_CF(ecx.v, edx.v);
            if (ecx.int_val >= 0) {
                goto stepvloop;
            }
        } else if (vdirn == eScan_direction_b) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ecx.v, edx.v);
            if (ecx.int_val <= 0) {
                goto stepvloop;
            }
        } else if (vdirn == eScan_direction_d) {
            edi.v += ebp.v;
            ADD_AND_SET_CF(ecx.v, edx.v);
            if (x86_state.cf == 0) {
                goto stepvloop;
            }
        }

		// mov		work.tsl.dv_numerator,edi
        tsl.dv_numerator = edi.v;
		// vslot
        // no-op
    }

donev:

	// ; Fix wrapping of source offset after modification
	// ;
    // post1
    eax.v >>= sp.post1;
    // mov	work.tsl.v_numerator,ecx
    tsl.v_numerator = ecx.v;

    // post2
    eax.v &= sp.post2;
    // mov		ebp,work.tsl.zdest
    ebp.ptr_v = tsl.zdest;

    // mov		edi,work.tsl.dest
    edi.ptr_v = tsl.dest;
    // jmp		next_pixel
    goto next_pixel;
}

// TrapeziumRender_ZPT_I8_D16 64,f,\
//pre 	<shl eax,2>,\
//incu 	<add al,100b>,
// decu <sub al,100b>,
// incv <inc ah>,
// decv <dec ah>,\
// post1 <shr eax,2>,
// post2 <and eax,0fffh>
// TrapeziumRender_ZPT_I8_D16 64,b,\
// 	<shl eax,2>,\
// 	<add al,100b>,<sub al,100b>,<inc ah>,<dec ah>,\
// 	<shr eax,2>,<and eax,0fffh>

// TrapeziumRender_ZPT_I8_D16 256,f,\
// 	<>,\
// 	<inc al>,<dec al>,<inc ah>,<dec ah>,\
// 	<>,<>
// TrapeziumRender_ZPT_I8_D16 256,b,\
// 	<>,\
// 	<inc al>,<dec al>,<inc ah>,<dec ah>,\
// 	<>,<>


static PP_FORCE_INLINE void TrapeziumRender_ZPT_I8_D16(int dirn, const tSize_specific_params *sized_params, tFog_enabled fogging, tBlend_enabled blend) {
    // Local x86 register emulation (instead of the globals), so the compiler can keep them in registers
    x86_reg eax, ebx, ecx, edx, ebp, edi, esi;
    x86emu_state_t x86_state;


    // mov		ebx,work_top_count	; check for empty trapezium
    ebx.v = work_top_count;
    // test	ebx,ebx
    // jl		done_trapezium
    if (ebx.int_val < 0) {
        return;
    }
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		ebp,work_main_i
    ebp.v = work_main_i;
    // shr		edi,16				; get integer part of end of first scanline
    edi.v >>= 16;
    // and		ebp,0ffffh			; get integer part of start of first scanline
    ebp.v &= 0xffff;

scan_loop:

	// ; Calculate start and end addresses for next scanline
	// ;
    // cmp		ebp,edi				; calculate pixel count
    // jg_&dirn	no_pixels
    if (dirn == DIR_F && ebp.int_val > edi.int_val || dirn == DIR_B && ebp.int_val < edi.int_val){
        goto no_pixels;
    }
    // mov		eax,workspace.scanAddress
    eax.v = workspace.scanAddress;
    // mov		ebx,workspace.depthAddress
    ebx.v = workspace.depthAddress;
    // add		edi,eax				; calculate end colour buffer pointer
    edi.v += eax.v;
    // add		eax,ebp				; calculate start colour buffer pointer
    eax.v += ebp.v;
    // mov		work.tsl._end,edi
    work.tsl.end =  ((char*)work.colour.base) + edi.v;
    // lea		ebx,[ebx+ebp*2]		; calculate start depth buffer pointer
    ebx.v += ebp.v * 2;
    // mov		work.tsl.start,eax
    work.tsl.start = ((char*)work.colour.base) + eax.v;
    // mov		work.tsl.zstart,ebx
    work.tsl.zstart = ((char*)work.depth.base) + ebx.v;

    // ; Fix up the error values
	// ;
     // mov		eax,work.tsl.source
    eax.v = work.tsl.source;
    // mov		ebx,work.pq.current
    ebx.v = work.pq.current;
    // mov		ecx,work.pq.grad_x
    ecx.v = work.pq.grad_x;
    // mov		edx,work.pq.d_nocarry
    edx.v = work.pq.d_nocarry;
    // pre
    eax.v <<= sized_params->pre;
    // mov		ebp,work.pu.current
    ebp.v = work.pu.current;
    // mov		edi,work.pu.grad_x
    edi.v = work.pu.grad_x;
    // mov		esi,work.pu.d_nocarry
    esi.v = work.pu.d_nocarry;
    // cmp		ebp,ebx
    // jl		uidone
    if (ebp.int_val < ebx.int_val) {
        goto uidone;
    }

uiloop:
    // incu							; work.tsl.source = incu(work.tsl.source)
    eax.l += sized_params->incu;
    // sub		edi,ecx					; work.pu.grad_x -= work.pq.grad_x
    edi.v -= ecx.v;
    // sub		esi,edx					; work.pu.d_nocarry -= work.pq.d_nocarry
    esi.v -= edx.v;
    // sub		ebp,ebx					; work.pu.current -= work.pq.current
    ebp.v -= ebx.v;
    // cmp		ebp,ebx
    // jge		uiloop
    if (ebp.int_val >= ebx.int_val) {
        goto uiloop;
    }
    // jmp		uddone
    goto uddone;

uidone:
    // cmp		ebp, 0
    // jge		uddone
    if (ebp.int_val >= 0) {
        goto uddone;
    }
udloop:
    // decu							; work.tsl.source = decu(work.tsl.source)
    eax.l -= sized_params->decu;
    // add		edi,ecx					; work.pu.grad_x += work.pq.grad_x
    edi.v += ecx.v;
    // add		esi,edx					; work.pu.d_nocarry += work.pq.d_nocarry
    esi.v += edx.v;
    // add		ebp,ebx					; work.pu.current += work.pq.current
    ADD_AND_SET_CF(ebp.v, ebx.v);
    // uslot
    // no-op
    // jl		udloop
    if (ebp.int_val < 0) {
        goto udloop;
    }
uddone:
    // mov		work.pu.current,ebp
    work.pu.current = ebp.v;
    // mov		work.pu.grad_x,edi
    work.pu.grad_x = edi.v;
    // mov		work.pu.d_nocarry,esi
    work.pu.d_nocarry = esi.v;
    // mov		ebp,work.pv.current
    ebp.v = work.pv.current;
    // mov		edi,work.pv.grad_x
    edi.v = work.pv.grad_x;
    // mov		esi,work.pv.d_nocarry
    esi.v = work.pv.d_nocarry;
    // cmp		ebp,ebx
    // jl		vidone
    if (ebp.int_val < ebx.int_val) {
        goto vidone;
    }
viloop:
    // incv							; work.tsl.source = incv(work.tsl.source)
    eax.h += sized_params->incv;
    // sub		edi,ecx					; work.pv.grad_x -= work.pq.grad_x
    edi.v -= ecx.v;
    // sub		esi,edx					; work.pv.d_nocarry -= work.pq.d_nocarry
    esi.v -= edx.v;
    // sub		ebp,ebx					; work.pv.current -= work.pq.current
    ebp.v -= ebx.v;
    // cmp		ebp,ebx
    // jge		viloop
    if (ebp.int_val >= ebx.int_val) {
        goto viloop;
    }
    // jmp		vddone
    goto vddone;
vidone:
    // test	ebp,ebp
    // jge		vddone
    if (ebp.int_val >= 0) {
        goto vddone;
    }
vdloop:
    // decv							; work.tsl.source = decv(work.tsl.source)
    eax.h -= sized_params->decv;
    // add		edi,ecx					; work.pv.grad_x += work.pq.grad_x
    edi.v += ecx.v;
    // add		esi,edx					; work.pv.d_nocarry += work.pq.d_nocarry
    esi.v += edx.v;
    // add		ebp,ebx					; work.pv.current += work.pq.current
    ADD_AND_SET_CF(ebp.v, ebx.v);
    // uslot
    // no op
    // jl		vdloop
    if (ebp.int_val < 0) {
        goto vdloop;
    }
vddone:
    // ; Select scanline loop and jump to it
	// ;
    // post1
    eax.v >>= sized_params->post1;
    // mov		work.pv.current,ebp
    work.pv.current = ebp.v;
    // post2
    eax.v &= sized_params->post2;
    // mov		work.pv.grad_x,edi
    work.pv.grad_x = edi.v;
    // mov		work.pv.d_nocarry,esi
    work.pv.d_nocarry = esi.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		esi,work.pu.grad_x
    esi.v = work.pu.grad_x;
    // mov		ebp,work.pq.grad_x
    ebp.v = work.pq.grad_x;
    // test	ebp,ebp
    // jl_&dirn	qd
    JL_D(ebp.int_val, qd, dirn);
    // test	esi,esi
    // jle_&dirn	qi_ud
    JLE_D(esi.int_val, qi_ud, dirn);
    // test	edi,edi
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vd
    if (dirn == DIR_F && edi.int_val <= 0 || dirn == DIR_B && edi.int_val >= 0) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_d, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vi
    ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_i, fogging, blend);
    goto ScanlineRender_ZPT_done;
qi_ud:
    // test	edi,edi
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vd
    if (dirn == DIR_F && edi.int_val <= 0 || dirn == DIR_B && edi.int_val >= 0) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_d, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vi
    ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_i, fogging, blend);
    goto ScanlineRender_ZPT_done;
qd:
    // test	esi,esi
    // jle_&dirn	qd_ud
    JLE_D(esi.int_val, qd_ud, dirn);
qd_ui:
    // test	edi,edi
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vi
    if (dirn == DIR_F && edi.int_val > 0 || dirn == DIR_B && edi.int_val < 0) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_i, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // cmp		edi,ebp
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vd
    if (dirn == DIR_F && edi.int_val <= ebp.int_val || dirn == DIR_B && edi.int_val >= ebp.int_val) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_d, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fogging, blend);
    goto ScanlineRender_ZPT_done;
qd_ud:
    // cmp		esi,ebp
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    if (dirn == DIR_F && esi.int_val > ebp.int_val || dirn == DIR_B && esi.int_val < ebp.int_val) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // test	edi,edi
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vi
    if (dirn == DIR_F && edi.int_val > 0 || dirn == DIR_B && edi.int_val < 0) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_i, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // cmp		edi,ebp
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vd
    if (dirn == DIR_F && edi.int_val <= ebp.int_val || dirn == DIR_B && edi.int_val >= ebp.int_val) {
        ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_d, fogging, blend);
        goto ScanlineRender_ZPT_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    ScanlineDispatch_ZPT_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fogging, blend);

    // ; Scanline loops return here when finished
	// ;
ScanlineRender_ZPT_done:
no_pixels:
    // ; Updates for next scanline:
	// ;
    // mov		eax,workspace.scanAddress
    eax.v = workspace.scanAddress;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,workspace.depthAddress
    ecx.v = workspace.depthAddress;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // add		eax,ebx				; move down one line in colour buffer
    eax.v += ebx.v;
    // add		ecx,edx				; move down one line in depth buffer
    ecx.v += edx.v;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;
    // mov		ebp,work_main_i
    ebp.v = work_main_i;
    // mov		eax,work_main_d_i
    eax.v = work_main_d_i;
    // add		ebp,eax				; step major edge
    ADD_AND_SET_CF(ebp.v, eax.v);
    // jc		carry
    if (x86_state.cf) {
        goto carry;
    }
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		work_main_i,ebp
    work_main_i = ebp.v;
    // mov		eax,work_top_d_i
    eax.v = work_top_d_i;
    // add		edi,eax				; step minor edge
    edi.v += eax.v;
    // mov		eax,work.pq.current
    eax.v = work.pq.current;
    // mov		work_top_i,edi
    work_top_i = edi.v;
    // mov		ebx,work.pq.d_nocarry
    ebx.v = work.pq.d_nocarry;
    // shr		edi,16				; get integer part of end of next scanline
    edi.v >>= 16;
    // add		eax,ebx				; step q according to carry from major edge
    eax.v += ebx.v;
    // and		ebp,0ffffh			; get integer part of start of next scanline
    ebp.v &= 0xffff;
    // mov		work.pq.current,eax
    work.pq.current = eax.v;
    // mov		eax,work_pz_current
    eax.v = work_pz_current;
    // mov		ebx,work_pz_d_nocarry
    ebx.v = work_pz_d_nocarry;
    // add		eax,ebx				; step z according to carry from major edge
    eax.v += ebx.v;
    // mov		ebx,work.pv.current
    ebx.v = work.pv.current;
    // mov		work_pz_current,eax
    work_pz_current = eax.v;
    // mov		eax,work.pu.current
    eax.v = work.pu.current;
    // add		eax,work.pu.d_nocarry	; step u according to carry from major edge
    eax.v += work.pu.d_nocarry;
    // add		ebx,work.pv.d_nocarry	; step v according to carry from major edge
    ebx.v += work.pv.d_nocarry;
    // mov		work.pu.current,eax
    work.pu.current = eax.v;
    // mov		ecx,work_top_count
    ecx.v = work_top_count;
    // mov		work.pv.current,ebx
    work.pv.current = ebx.v;
    // dec		ecx					; decrement line counter
    ecx.v--;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // jge		scan_loop
    if (ecx.int_val >= 0) {
        goto scan_loop;
    }
    // ret
    return;

carry:
    // adc		ebp,0
    ADC(ebp.v, 0);
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		work_main_i,ebp
    work_main_i = ebp.v;
    // mov		eax,work_top_d_i
    eax.v = work_top_d_i;
    // add		edi,eax				; step minor edge
    edi.v += eax.v;
    // mov		eax,work.pq.current
    eax.v = work.pq.current;
    // mov		work_top_i,edi
    work_top_i = edi.v;
    // mov		ebx,work.pq.d_carry
    ebx.v = work.pq.d_carry;
    // shr		edi,16				; get integer part of end of next scanline
    edi.v >>= 16;
    // add		eax,ebx				; step q according to carry from major edge
    eax.v += ebx.v;
    // and		ebp,0ffffh			; get integer part of start of next scanline
    ebp.v &= 0xffff;
    // mov		work.pq.current,eax
    work.pq.current = eax.v;
    // mov		eax,work_pz_current
    eax.v = work_pz_current;
    // mov		ebx,work_pz_d_carry
    ebx.v = work_pz_d_carry;
    // add		eax,ebx				; step z according to carry from major edge
    eax.v += ebx.v;
    // mov		ebx,work.pv.current
    ebx.v = work.pv.current;
    // mov		work_pz_current,eax
    work_pz_current = eax.v;
    // mov		eax,work.pu.current
    eax.v = work.pu.current;
    // add		eax,work.pu.d_nocarry	; step u according to carry from major edge
    eax.v += work.pu.d_nocarry;
    // add		ebx,work.pv.d_nocarry	; step v according to carry from major edge
    ebx.v += work.pv.d_nocarry;
    // add		eax,work.pu.grad_x	; avoids the need to fixup nocarry and carry
    eax.v += work.pu.grad_x;
    // add		ebx,work.pv.grad_x	; versions
    ebx.v += work.pv.grad_x;
    // mov		work.pu.current,eax
    work.pu.current = eax.v;
    // mov		ecx,work_top_count
    ecx.v = work_top_count;
    // mov		work.pv.current,ebx
    work.pv.current = ebx.v;
    // dec		ecx					; decrement line counter
    ecx.v--;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // jge		scan_loop
    if (ecx.int_val >= 0) {
        goto scan_loop;
    }
}

static inline void TrapeziumRender_ZPTI_I8_D16(int dirn, const tSize_specific_params *sized_params, tFog_enabled fog, tBlend_enabled blend) {
    // Local x86 register emulation (instead of the globals), so the compiler can keep them in registers
    x86_reg eax, ebx, ecx, edx, ebp, edi, esi;
    x86emu_state_t x86_state;


    // mov		ebx,work_top_count	; check for empty trapezium
    ebx.v = work_top_count;
    // test	ebx,ebx
    // jl		done_trapezium
    if (ebx.int_val < 0) {
        return;
    }
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		ebp,work_main_i
    ebp.v = work_main_i;
    // shr		edi,16				; get integer part of end of first scanline
    edi.v >>= 16;
    // and		ebp,0ffffh			; get integer part of start of first scanline
    ebp.v &= 0xffff;

scan_loop:

	// ; Calculate start and end addresses for next scanline
	// ;
    // cmp		ebp,edi				; calculate pixel count
    // jg_&dirn	no_pixels
    if (dirn == DIR_F && ebp.int_val > edi.int_val || dirn == DIR_B && ebp.int_val < edi.int_val){
        goto no_pixels;
    }
    // mov		eax,workspace.scanAddress
    eax.v = workspace.scanAddress;
    // mov		ebx,workspace.depthAddress
    ebx.v = workspace.depthAddress;
    // add		edi,eax				; calculate end colour buffer pointer
    edi.v += eax.v;
    // add		eax,ebp				; calculate start colour buffer pointer
    eax.v += ebp.v;
    // mov		work.tsl._end,edi
    work.tsl.end =  ((char*)work.colour.base) + edi.v;
    // lea		ebx,[ebx+ebp*2]		; calculate start depth buffer pointer
    ebx.v += ebp.v * 2;
    // mov		work.tsl.start,eax
    work.tsl.start = ((char*)work.colour.base) + eax.v;
    // mov		work.tsl.zstart,ebx
    work.tsl.zstart = ((char*)work.depth.base) + ebx.v;

    // ; Fix up the error values
	// ;
     // mov		eax,work.tsl.source
    eax.v = work.tsl.source;
    // mov		ebx,work.pq.current
    ebx.v = work.pq.current;
    // mov		ecx,work.pq.grad_x
    ecx.v = work.pq.grad_x;
    // mov		edx,work.pq.d_nocarry
    edx.v = work.pq.d_nocarry;
    // pre
    eax.v <<= sized_params->pre;
    // mov		ebp,work.pu.current
    ebp.v = work.pu.current;
    // mov		edi,work.pu.grad_x
    edi.v = work.pu.grad_x;
    // mov		esi,work.pu.d_nocarry
    esi.v = work.pu.d_nocarry;
    // cmp		ebp,ebx
    // jl		uidone
    if (ebp.int_val < ebx.int_val) {
        goto uidone;
    }

uiloop:
    // incu							; work.tsl.source = incu(work.tsl.source)
    eax.l += sized_params->incu;
    // sub		edi,ecx					; work.pu.grad_x -= work.pq.grad_x
    edi.v -= ecx.v;
    // sub		esi,edx					; work.pu.d_nocarry -= work.pq.d_nocarry
    esi.v -= edx.v;
    // sub		ebp,ebx					; work.pu.current -= work.pq.current
    ebp.v -= ebx.v;
    // cmp		ebp,ebx
    // jge		uiloop
    if (ebp.int_val >= ebx.int_val) {
        goto uiloop;
    }
    // jmp		uddone
    goto uddone;

uidone:
    // cmp		ebp, 0
    // jge		uddone
    if (ebp.int_val >= 0) {
        goto uddone;
    }
udloop:
    // decu							; work.tsl.source = decu(work.tsl.source)
    eax.l -= sized_params->decu;
    // add		edi,ecx					; work.pu.grad_x += work.pq.grad_x
    edi.v += ecx.v;
    // add		esi,edx					; work.pu.d_nocarry += work.pq.d_nocarry
    esi.v += edx.v;
    // add		ebp,ebx					; work.pu.current += work.pq.current
    ADD_AND_SET_CF(ebp.v, ebx.v);
    // uslot
    // no-op
    // jl		udloop
    if (ebp.int_val < 0) {
        goto udloop;
    }
uddone:
    // mov		work.pu.current,ebp
    work.pu.current = ebp.v;
    // mov		work.pu.grad_x,edi
    work.pu.grad_x = edi.v;
    // mov		work.pu.d_nocarry,esi
    work.pu.d_nocarry = esi.v;
    // mov		ebp,work.pv.current
    ebp.v = work.pv.current;
    // mov		edi,work.pv.grad_x
    edi.v = work.pv.grad_x;
    // mov		esi,work.pv.d_nocarry
    esi.v = work.pv.d_nocarry;
    // cmp		ebp,ebx
    // jl		vidone
    if (ebp.int_val < ebx.int_val) {
        goto vidone;
    }
viloop:
    // incv							; work.tsl.source = incv(work.tsl.source)
    eax.h += sized_params->incv;
    // sub		edi,ecx					; work.pv.grad_x -= work.pq.grad_x
    edi.v -= ecx.v;
    // sub		esi,edx					; work.pv.d_nocarry -= work.pq.d_nocarry
    esi.v -= edx.v;
    // sub		ebp,ebx					; work.pv.current -= work.pq.current
    ebp.v -= ebx.v;
    // cmp		ebp,ebx
    // jge		viloop
    if (ebp.int_val >= ebx.int_val) {
        goto viloop;
    }
    // jmp		vddone
    goto vddone;
vidone:
    // test	ebp,ebp
    // jge		vddone
    if (ebp.int_val >= 0) {
        goto vddone;
    }
vdloop:
    // decv							; work.tsl.source = decv(work.tsl.source)
    eax.h -= sized_params->decv;
    // add		edi,ecx					; work.pv.grad_x += work.pq.grad_x
    edi.v += ecx.v;
    // add		esi,edx					; work.pv.d_nocarry += work.pq.d_nocarry
    esi.v += edx.v;
    // add		ebp,ebx					; work.pv.current += work.pq.current
    ADD_AND_SET_CF(ebp.v, ebx.v);
    // uslot
    // no op
    // jl		vdloop
    if (ebp.int_val < 0) {
        goto vdloop;
    }
vddone:
    // ; Select scanline loop and jump to it
	// ;
    // post1
    eax.v >>= sized_params->post1;
    // mov		work.pv.current,ebp
    work.pv.current = ebp.v;
    // post2
    eax.v &= sized_params->post2;
    // mov		work.pv.grad_x,edi
    work.pv.grad_x = edi.v;
    // mov		work.pv.d_nocarry,esi
    work.pv.d_nocarry = esi.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		esi,work.pu.grad_x
    esi.v = work.pu.grad_x;
    // mov		ebp,work.pq.grad_x
    ebp.v = work.pq.grad_x;
    // test	ebp,ebp
    // jl_&dirn	qd
    JL_D(ebp.int_val, qd, dirn);
    // test	esi,esi
    // jle_&dirn	qi_ud
    JLE_D(esi.int_val, qi_ud, dirn);
    // test	edi,edi
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vd
    if (dirn == DIR_F && edi.int_val <= 0 || dirn == DIR_B && edi.int_val >= 0) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_d, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vi
    ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_i, fog, blend);
    goto ScanlineRender_ZPTI_done;
qi_ud:
    // test	edi,edi
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vd
    if (dirn == DIR_F && edi.int_val <= 0 || dirn == DIR_B && edi.int_val >= 0) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_d, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vi
    ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_i, fog, blend);
    goto ScanlineRender_ZPTI_done;
qd:
    // test	esi,esi
    // jle_&dirn	qd_ud
    JLE_D(esi.int_val, qd_ud, dirn);
qd_ui:
    // test	edi,edi
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vi
    if (dirn == DIR_F && edi.int_val > 0 || dirn == DIR_B && edi.int_val < 0) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_i, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // cmp		edi,ebp
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ui_vd
    if (dirn == DIR_F && edi.int_val <= ebp.int_val || dirn == DIR_B && edi.int_val >= ebp.int_val) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_i, eScan_direction_d, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fog, blend);
    goto ScanlineRender_ZPTI_done;
qd_ud:
    // cmp		esi,ebp
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    if (dirn == DIR_F && esi.int_val > ebp.int_val || dirn == DIR_B && esi.int_val < ebp.int_val) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // test	edi,edi
    // jg_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vi
    if (dirn == DIR_F && edi.int_val > 0 || dirn == DIR_B && edi.int_val < 0) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_i, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // cmp		edi,ebp
    // jle_&dirn	ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ud_vd
    if (dirn == DIR_F && edi.int_val <= ebp.int_val || dirn == DIR_B && edi.int_val >= ebp.int_val) {
        ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_d, eScan_direction_d, fog, blend);
        goto ScanlineRender_ZPTI_done;
    }
    // jmp		ScanlineRender_ZPT&fogging&&blend&_I8_D16_&size&_&dirn&_ub_vb
    ScanlineRender_ZPTI_I8_D16(dirn, sized_params, eScan_direction_b, eScan_direction_b, fog, blend);

    // ; Scanline loops return here when finished
	// ;
ScanlineRender_ZPTI_done:
no_pixels:
    // ; Updates for next scanline:
	// ;
    // mov		eax,workspace.scanAddress
    eax.v = workspace.scanAddress;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,workspace.depthAddress
    ecx.v = workspace.depthAddress;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // add		eax,ebx				; move down one line in colour buffer
    eax.v += ebx.v;
    // add		ecx,edx				; move down one line in depth buffer
    ecx.v += edx.v;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;
    // mov		ebp,work_main_i
    ebp.v = work_main_i;
    // mov		eax,work_main_d_i
    eax.v = work_main_d_i;
    // add		ebp,eax				; step major edge
    ADD_AND_SET_CF(ebp.v, eax.v);
    // jc		carry
    if (x86_state.cf) {
        goto carry;
    }
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		work_main_i,ebp
    work_main_i = ebp.v;
    // mov		eax,work_top_d_i
    eax.v = work_top_d_i;
    // add		edi,eax				; step minor edge
    edi.v += eax.v;
    // mov		eax,work.pq.current
    eax.v = work.pq.current;
    // mov		work_top_i,edi
    work_top_i = edi.v;
    // mov		ebx,work.pq.d_nocarry
    ebx.v = work.pq.d_nocarry;
    // shr		edi,16				; get integer part of end of next scanline
    edi.v >>= 16;
    // add		eax,ebx				; step q according to carry from major edge
    eax.v += ebx.v;
    // and		ebp,0ffffh			; get integer part of start of next scanline
    ebp.v &= 0xffff;
    // mov		work.pq.current,eax
    work.pq.current = eax.v;
    // mov		eax,work_pz_current
    eax.v = work_pz_current;

    // mov		ebx,work_pi_current
    ebx.v = work_pi_current;
    // add		eax,work_pz_d_nocarry	; step z according to carry from major edge
    eax.v += work_pz_d_nocarry;
    // add		ebx,work_pi_d_nocarry	; step i according to carry from major edge
    ebx.v += work_pi_d_nocarry;
    // mov		work_pz_current,eax
    work_pz_current = eax.v;
    // mov		work_pi_current,ebx
    work_pi_current = ebx.v;     // ZPTI
    // mov		eax,work.pu.current
    eax.v = work.pu.current;
    // mov		ebx,work.pv.current     // ZPTI
    ebx.v = work.pv.current;

    // add		eax,work.pu.d_nocarry	; step u according to carry from major edge
    eax.v += work.pu.d_nocarry;
    // add		ebx,work.pv.d_nocarry	; step v according to carry from major edge
    ebx.v += work.pv.d_nocarry;
    // mov		work.pu.current,eax
    work.pu.current = eax.v;
    // mov		ecx,work_top_count
    ecx.v = work_top_count;
    // mov		work.pv.current,ebx
    work.pv.current = ebx.v;
    // dec		ecx					; decrement line counter
    ecx.v--;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // jge		scan_loop
    if (ecx.int_val >= 0) {
        goto scan_loop;
    }
    // ret
    return;

carry:
    // adc		ebp,0
    ADC(ebp.v, 0);
    // mov		edi,work_top_i
    edi.v = work_top_i;
    // mov		work_main_i,ebp
    work_main_i = ebp.v;
    // mov		eax,work_top_d_i
    eax.v = work_top_d_i;
    // add		edi,eax				; step minor edge
    edi.v += eax.v;
    // mov		eax,work.pq.current
    eax.v = work.pq.current;
    // mov		work_top_i,edi
    work_top_i = edi.v;
    // mov		ebx,work.pq.d_carry
    ebx.v = work.pq.d_carry;
    // shr		edi,16				; get integer part of end of next scanline
    edi.v >>= 16;
    // add		eax,ebx				; step q according to carry from major edge
    eax.v += ebx.v;
    // and		ebp,0ffffh			; get integer part of start of next scanline
    ebp.v &= 0xffff;
    // mov		work.pq.current,eax
    work.pq.current = eax.v;
    // mov		eax,work_pz_current
    eax.v = work_pz_current;
    // mov		ebx,work_pz_d_carry

    // mov		ebx,work_pi_current
    ebx.v = work_pi_current;
    // add		eax,work_pz_d_carry	; step z according to carry from major edge
    eax.v += work_pz_d_carry;
    // add		ebx,work_pi_d_carry	; step i according to carry from major edge
    ebx.v += work_pi_d_carry;


    // mov		work_pz_current,eax
    work_pz_current = eax.v;
    // mov		work_pi_current,ebx
    work_pi_current = ebx.v;
    // mov		eax,work.pu.current
    eax.v = work.pu.current;
    // mov		ebx,work.pv.current
    ebx.v = work.pv.current;
    // add		eax,work.pu.d_nocarry	; step u according to carry from major edge
    eax.v += work.pu.d_nocarry;
    // add		ebx,work.pv.d_nocarry	; step v according to carry from major edge
    ebx.v += work.pv.d_nocarry;
    // add		eax,work.pu.grad_x	; avoids the need to fixup nocarry and carry
    eax.v += work.pu.grad_x;
    // add		ebx,work.pv.grad_x	; versions
    ebx.v += work.pv.grad_x;
    // mov		work.pu.current,eax
    work.pu.current = eax.v;
    // mov		ecx,work_top_count
    ecx.v = work_top_count;
    // mov		work.pv.current,ebx
    work.pv.current = ebx.v;
    // dec		ecx					; decrement line counter
    ecx.v--;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // jge		scan_loop
    if (ecx.int_val >= 0) {
        goto scan_loop;
    }
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_32x32];

    TriangleSetup_ZPTI(v0, v1, v2);
    // jc TriangleRasterise_ZTI_I8_D16_32
    if (x86_state.cf) {
        TriangleRender_ZTI_I8_D16_POW2(block, 5, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);


    // mov		edx,work_pi_grad_x
    edx.v = work_pi_grad_x;
	// 	ror		ecx,16
    ROR16(ecx);
	// 	cmp		edx,80000000h
    CMP(edx.v, 0x80000000);
	// 	adc		edx,-1
    ADC(edx.v, -1);

    // mov		work_main_i,eax
    work_main_i = eax.v;


    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;

    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;

    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;

    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;

    // shl		al,3
    eax.l <<= 3;
    // mov		work.tsl._di,edx
    work.tsl.di = edx.v;

    // shr		eax,3
    eax.v >>= 3;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,31*33
    eax.v &= 31*33;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_32_f
    TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_32_f
   TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_32_b
   TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_32_b
    TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_32_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPT_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_32x32];
    TriangleSetup_ZPT(v0, v1, v2);
    // jc TriangleRasterise_ZT_I8_D16_32
    if (x86_state.cf) {
        TriangleRender_ZT_I8_D16_POW2(block, 5, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // ror		ecx,16
    ROR16(ecx);
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // shl		al,3
    eax.l <<= 3;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // shr		eax,3
    eax.v >>= 3;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,31*33
    eax.v &= 31*33;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_32_f
    TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_32_f
   TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_32_b
   TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_b
    TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_64x64];
    TriangleSetup_ZPTI(v0, v1, v2);
    // jc TriangleRasterise_ZTI_I8_D16_64
    if (x86_state.cf) {
        TriangleRender_ZTI_I8_D16_POW2(block, 6, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);


    // mov		edx,work_pi_grad_x
    edx.v = work_pi_grad_x;
	// 	ror		ecx,16
    ROR16(ecx);
	// 	cmp		edx,80000000h
    CMP(edx.v, 0x80000000);
	// 	adc		edx,-1
    ADC(edx.v, -1);

    // mov		work_main_i,eax
    work_main_i = eax.v;


    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;

    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;

    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;

    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;

    // shl		al,2
    eax.l <<= 2;
    // mov		work.tsl._di,edx
    work.tsl.di = edx.v;

    // shr		eax,2
    eax.v >>= 2;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,63*65
    eax.v &= 63*65;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_64_f
    TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_f
   TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_64_b
   TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_b
    TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_64_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}

void BR_ASM_CALL TriangleRender_ZPT_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_64x64];
    TriangleSetup_ZPT(v0, v1, v2);
    // jc TriangleRasterise_ZT_I8_D16_64
    if (x86_state.cf) {
        TriangleRender_ZT_I8_D16_POW2(block, 6, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // ror		ecx,16
    ROR16(ecx);
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // shl		al,2
    eax.l <<= 2;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // shr		eax,2
    eax.v >>= 2;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,63*65
    eax.v &= 63*65;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_64_f
    TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_f
   TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_64_b
   TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_b
    TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);

}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_128x128];
    TriangleSetup_ZPTI(v0, v1, v2);
    // jc TriangleRasterise_ZTI_I8_D16_64
    if (x86_state.cf) {
        TriangleRender_ZTI_I8_D16_POW2(block, 7, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);


    // mov		edx,work_pi_grad_x
    edx.v = work_pi_grad_x;
	// 	ror		ecx,16
    ROR16(ecx);
	// 	cmp		edx,80000000h
    CMP(edx.v, 0x80000000);
	// 	adc		edx,-1
    ADC(edx.v, -1);

    // mov		work_main_i,eax
    work_main_i = eax.v;


    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;

    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;

    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;

    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;

    // shl		al,2
    eax.l <<= 1;
    // mov		work.tsl._di,edx
    work.tsl.di = edx.v;

    // shr		eax,2
    eax.v >>= 1;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,63*65
    eax.v &= 127*129;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_128_f
    TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_128_f
   TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_128_b
   TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_b
    TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_128_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}

void BR_ASM_CALL TriangleRender_ZPT_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_256x256];
    TriangleSetup_ZPTI(v0, v1, v2);
    // jc TriangleRasterise_ZTI_I8_D16_256
    if (x86_state.cf) {
        TriangleRender_ZTI_I8_D16_POW2(block, 8, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		edx,work_pi_grad_x
    edx.v = work_pi_grad_x;
    // ror		ecx,16
    ROR16(ecx);
    // cmp		edx,80000000h
    CMP(edx.v, 0x80000000);
    // adc		edx,-1
    ADC(edx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // xor		eax,eax
    eax.v = 0;
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current & 0xff;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current & 0xff;
    // mov		work.tsl._di,edx
    work.tsl.di = edx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPTI_I8_D16_256_f
    TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPTI_I8_D16_256_f
   TrapeziumRender_ZPTI_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPTI_I8_D16_64_b
   TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPTI_I8_D16_64_b
    TrapeziumRender_ZPTI_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_256_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}

void BR_ASM_CALL TriangleRender_ZPT_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_256x256];
    TriangleSetup_ZPT(v0, v1, v2);
    // jc TriangleRasterise_ZT_I8_D16_256
    if (x86_state.cf) {
        TriangleRender_ZT_I8_D16_POW2(block, 8, 1, v0, v1, v2);
        return;
    }

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // ror		ecx,16
    ROR16(ecx);
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // xor eax,eax
    eax.v = 0;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_256_f
    TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_256_f
   TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_no);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_256_b
   TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_256_b
    TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_no);
}

void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTI_I8_D16_1024_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPT_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_32_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTF_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_64_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTF_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_128_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTF_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_256_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTF_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIF_I8_D16_1024_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTF_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_32_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTB_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_64_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTB_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_64x64];
#if ENABLE_PERSPECTIVE_CHEAT_FOR_BLEND==1
    TriangleSetup_ZPT(v0, v1, v2);
    // jc TriangleRasterise_ZTB_I8_D16_64
    if (x86_state.cf) {
        TriangleRender_ZTB_I8_D16_POW2(block, 6, 1, v0, v1, v2);
        return;
    }
#else
    TriangleSetup_ZPT_NOCHEAT(v0, v1, v2);
#endif

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // ror		ecx,16
    ROR16(ecx);
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // shl		al,2
    eax.l <<= 2;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // shr		eax,2
    eax.v >>= 2;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // and		eax,63*65
    eax.v &= 63*65;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPTB_I8_D16_64_f
    TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_yes);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPTB_I8_D16_64_f
   TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_yes);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPTB_I8_D16_64_b
   TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_yes);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPTB_I8_D16_64_b
    TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_yes);

}

void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_128_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTB_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_256_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTB_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    const tSize_specific_params *params = &size_specific_params[eTrapezium_size_256x256];
#if ENABLE_PERSPECTIVE_CHEAT_FOR_BLEND==1
    TriangleSetup_ZPT(v0, v1, v2);
    // jc TriangleRasterise_ZTB_I8_D16_256
    if (x86_state.cf) {
        TriangleRender_ZTB_I8_D16_POW2(block, 8, 1, v0, v1, v2);
        return;
    }
#else
    TriangleSetup_ZPT_NOCHEAT(v0, v1, v2);
#endif

    // ; Calculate address of first scanline in colour and depth buffers
	// ;
    // mov		esi,work_main_y
    esi.v = work_main_y;
    // mov		eax,work.colour.base
    eax.v = WORK_COLOUR_BASE;
    // dec		esi
    esi.v--;
    // mov		ebx,work.colour.stride_b
    ebx.v = work.colour.stride_b;
    // mov		ecx,work.depth.base
    ecx.v = WORK_DEPTH_BASE;
    // mov		edx,work.depth.stride_b
    edx.v = work.depth.stride_b;
    // imul	ebx,esi
    ebx.int_val *= esi.int_val;
    // imul	edx,esi
    edx.int_val *= esi.int_val;
    // add		eax,ebx
    eax.v += ebx.v;
    // add		ecx,edx
    ecx.v += edx.v;
    // dec		eax
    eax.v--;
    // sub		ecx,2
    ecx.v -= 2;
    // mov		workspace.scanAddress,eax
    workspace.scanAddress = eax.v;
    // mov		workspace.depthAddress,ecx
    workspace.depthAddress = ecx.v;

    // ; Swap integer and fractional parts of major edge starting value and delta and z gradient
	// ; Copy some values into perspective texture mappng workspace
	// ; Calculate offset of starting pixel in texture map
	// ;
    // mov		eax,work_main_i
    eax.v = work_main_i;
    // mov		ebx,work_main_d_i
    ebx.v = work_main_d_i;
    // ror		eax,16
    ROR16(eax);
    // cmp		ebx,80000000h
    CMP(ebx.v, 0x80000000);
    // adc		ebx,-1
    ADC(ebx.v, -1);
    // mov		ecx,work_pz_grad_x
    ecx.v = work_pz_grad_x;
    // ror		ebx,16
    ROR16(ebx);
    // cmp		ecx,80000000h
    CMP(ecx.v, 0x80000000);
    // adc		ecx,-1
    ADC(ecx.v, -1);
    // mov		work_main_i,eax
    work_main_i = eax.v;
    // ror		ecx,16
    ROR16(ecx);
    // mov		work_main_d_i,ebx
    work_main_d_i = ebx.v;
    // xor eax,eax
    eax.v = 0;
    // mov		work.tsl.dz,ecx
    work.tsl.dz = ecx.v;
    // mov		al,byte ptr work.awsl.u_current
    eax.l = work.awsl.u_current;
    // mov		ebx,work.pq.grad_x
    ebx.v = work.pq.grad_x;
    // mov		ah,byte ptr work.awsl.v_current
    eax.h = work.awsl.v_current;
    // mov		work.tsl.ddenominator,ebx
    work.tsl.ddenominator = ebx.v;
    // mov		work.tsl.source,eax
    work.tsl.source = eax.v;
    // mov		eax,work.tsl.direction
    eax.v = work.tsl.direction;

    // ; Check scan direction and use appropriate rasteriser
	// ;
    // test	eax,eax
    // jnz		reversed
    if (eax.v != 0) {
        goto reversed;
    }
    // call    TrapeziumRender_ZPT_I8_D16_256_f
    TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_yes);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_256_f
   TrapeziumRender_ZPT_I8_D16(DIR_F, params, eFog_no, eBlend_yes);
    // ret
    return;

reversed:

    // call    TrapeziumRender_ZPT_I8_D16_64_b
   TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_yes);
    // mov		eax,work_bot_i
    eax.v = work_bot_i;
    // mov		ebx,work_bot_d_i
    ebx.v = work_bot_d_i;
    // mov		ecx,work_bot_count
    ecx.v = work_bot_count;
    // mov		work_top_i,eax
    work_top_i = eax.v;
    // mov		work_top_d_i,ebx
    work_top_d_i = ebx.v;
    // mov		work_top_count,ecx
    work_top_count = ecx.v;
    // call    TrapeziumRender_ZPT_I8_D16_64_b
    TrapeziumRender_ZPT_I8_D16(DIR_B, params, eFog_no, eBlend_yes);
}

void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIB_I8_D16_1024_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTB_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_32_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTFB_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_64_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTFB_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_128_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTFB_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_256_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTFB_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTIFB_I8_D16_1024_FLAT(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
void BR_ASM_CALL TriangleRender_ZPTFB_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1, brp_vertex *v2) {
    // Not implemented
    BrAbort();
}
