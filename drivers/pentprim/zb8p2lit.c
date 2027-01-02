#include "brender.h"
#include "fpsetup.h"
#include "fpwork.h"
#include <stdarg.h>
#include "work.h"
#include "x86emu.h"
#include "common.h"

void DRAW_ZTI_I8_D16_POW2(uint32_t *minorX, uint32_t *d_minorX, char direction, int32_t *halfCount, int pow2) {
    // Local x86 register emulation (instead of the globals), so the compiler can keep them in registers
    x86_reg eax, ebx, ecx, edx, ebp, edi, esi;
    x86emu_state_t x86_state;

    // local drawPixel,drawLine,done,lineDrawn,noPlot,mask
    uint32_t mask=0;
// ; height test
	MAKE_N_LOW_BIT_MASK(&mask,pow2);

    // mov edx,workspace.&half&Count
    edx.v = *halfCount;
    // mov ebx,workspace.s_z
    ebx.v = workspace.s_z;
    // cmp edx,0
    // jl done
    if (edx.int_val < 0) {
        return;
    }
    // mov edx,workspace.minorX
    edx.v = *minorX;
    // mov esi,workspace.s_i
    esi.v = workspace.s_i;
    // mov ecx,workspace.xm
    ecx.v = workspace.xm;
    // mov eax,workspace.s_u
    eax.v = workspace.s_u;
    // mov workspace.c_i,esi
    workspace.c_i = esi.v;
    // mov edi,workspace.s_v
    edi.v = workspace.s_v;
    // mov workspace.c_u,eax
    workspace.c_u = eax.v;
    // mov workspace.c_v,edi
    workspace.c_v = edi.v;
    // mov ebp,workspace.depthAddress
    ebp.v = workspace.depthAddress;
drawLine:
    // shr edx,16
    edx.v >>= 16;
    // mov esi,workspace.scanAddress
    esi.v = workspace.scanAddress;
    // shr ecx,16
    ecx.v >>= 16;
    // add esi,edx
    esi.v += edx.v;
    // lea ebp,[ebp+2*edx]
    ebp.v += edx.v * 2;
    // mov workspace.scratch0,esi
    workspace.scratch0 = esi.v;
    // sub ecx,edx
    ecx.v -= edx.v;
    // jg_d lineDrawn,direction
    JG_D(ecx.int_val, lineDrawn, direction);
    // ror ebx,16
    ROR16(ebx);
    // mov workspace.scratch1,ebp
    workspace.scratch1 = ebp.v;
    // mov edi,workspace.s_v
    edi.v = workspace.s_v;

    {
        // Pixel loop with local variables (bit-identical to the original x86-derived loop)
        uint8_t* const cbase = (uint8_t*)work.colour.base + workspace.scratch0;
        uint8_t* const dbase = (uint8_t*)work.depth.base + ebp.v;
        const uint8_t* const tex = work.texture.base;
        const uint32_t dzx = workspace.d_z_x, dvx = workspace.d_v_x, dux = workspace.d_u_x;
        const uint32_t vmask = mask << pow2;
        const int vsh = 16 - pow2;
        uint32_t cu = eax.v, cv = edi.v, z = ebx.v;
        const uint8_t* const shade = work.shade_table;
        const uint32_t dix = workspace.d_i_x;
        uint32_t ci = workspace.c_i;
        int32_t k = ecx.int_val;
        for (;;) {
            const uint32_t idx = ((cu >> 16) & mask) | ((cv >> vsh) & vmask);
            uint16_t* const zp = (uint16_t*)(dbase + 2 * k);
            const uint32_t t = tex[idx];
            if ((z & 0xffffu) <= *zp && t != 0) {
                *zp = (uint16_t)z;
                cbase[k] = shade[(((ci >> 16) & 0xffu) << 8) | t];
            }
            if (direction == DRAW_LR) {
                uint32_t s = z + dzx;
                z = s + (s < dzx);
                ci += dix;
                cv += dvx;
                cu += dux;
                if (++k > 0) break;
            } else {
                uint32_t c = z < dzx;
                z = z - dzx - c;
                ci -= dix;
                cv -= dvx;
                cu -= dux;
                if (--k < 0) break;
            }
        }
        workspace.c_i = ci;
        workspace.c_v = cv;
        workspace.c_u = cu;
        eax.v = cu;
        edi.v = cv;
        ebx.v = z;
        ecx.v = k;
    }


lineDrawn:
    // ;perform per line updates

    // mov ebp,workspace.xm_f
    ebp.v = workspace.xm_f;
    // mov edi,workspace.d_xm_f
    edi.v = workspace.d_xm_f;
    // add ebp,edi
    ADD_AND_SET_CF(ebp.v, edi.v);
    // mov edi,workspace.s_i
    edi.v = workspace.s_i;
    // sbb edx,edx
    SBB(edx.v, edx.v);
    // mov workspace.xm_f,ebp
    workspace.xm_f = ebp.v;
    // mov ebx,workspace.s_z
    ebx.v = workspace.s_z;
    // mov ebp,workspace.depthAddress
    ebp.v = workspace.depthAddress;
    // mov esi,[workspace.d_i_y_0+edx*8]
    esi.v = ((uint32_t *)&workspace.d_i_y_0)[2 * edx.int_val];
    // mov eax,workspace.s_u
    eax.v = workspace.s_u;
    // add edi,esi
    edi.v += esi.v;
    // mov ecx,[workspace.d_z_y_0+edx*8]
    ecx.v = ((uint32_t *)&workspace.d_z_y_0)[2 * edx.int_val];
    // mov workspace.c_i,edi
    workspace.c_i = edi.v;
    // add ebx,ecx
    ebx.v += ecx.v;
    // mov workspace.s_i,edi
    workspace.s_i = edi.v;
    // mov workspace.s_z,ebx
    workspace.s_z = ebx.v;
    // mov ecx,[workspace.d_u_y_0+edx*8]
    ecx.v = ((uint32_t *)&workspace.d_u_y_0)[2 * edx.int_val];
    // mov edi,workspace.s_v
    edi.v = workspace.s_v;
    // add eax,ecx
    eax.v += ecx.v;
    // mov esi,[workspace.d_v_y_0+edx*8]
    esi.v = ((uint32_t *)&workspace.d_v_y_0)[2 * edx.int_val];
    // mov workspace.s_u,eax
    workspace.s_u = eax.v;
    // add edi,esi
    edi.v += esi.v;
    // mov workspace.c_u,eax
    workspace.c_u = eax.v;
    // mov workspace.c_v,edi
    workspace.c_v = edi.v;
    // mov workspace.s_v,edi
    workspace.s_v = edi.v;
    // mov ecx,work.depth.stride_b
    ecx.v = work.depth.stride_b;
    // add ebp,ecx
    ebp.v += ecx.v;
    // mov edi,workspace.scanAddress
    edi.v = workspace.scanAddress;
    // mov workspace.depthAddress,ebp
    workspace.depthAddress = ebp.v;
    // mov esi,work.colour.stride_b
    esi.v = work.colour.stride_b;
    // add edi,esi
    edi.v += esi.v;
    // mov edx,workspace.minorX
    edx.v = *minorX;
    // mov workspace.scanAddress,edi
    workspace.scanAddress = edi.v;
    // mov ecx,workspace.d_&minorX
    ecx.v = *d_minorX;
    // add edx,ecx
    edx.v += ecx.v;
    // mov ecx,workspace.xm
    ecx.v = workspace.xm;
    // mov esi,workspace.d_xm
    esi.v = workspace.d_xm;
    // mov workspace.minorX,edx
    *minorX = edx.v;
    // add ecx,esi
    ecx.v += esi.v;
    // mov esi,workspace.&half&Count
    esi.v = *halfCount;
    // dec esi
    esi.v--;
    // mov workspace.xm,ecx
    workspace.xm = ecx.v;
    // mov workspace.&half&Count,esi
    *halfCount = esi.v;
    // jge drawLine
    if (esi.int_val >= 0) {
        goto drawLine;
    }
}

void BR_ASM_CALL TriangleRender_ZTI_I8_D16_POW2(brp_block *block, int pow2, int skip_setup, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    /*
	brp_vertex *v0; // [esp+18h] [ebp+Ch]
    brp_vertex *v1; // [esp+1Ch] [ebp+10h]
    brp_vertex *v2; // [esp+20h] [ebp+14h]
    */

	if (!skip_setup) {
		workspace.v0 = v0;
		workspace.v1 = v1;
		workspace.v2 = v2;

		TriangleSetup_ZTI(v0, v1, v2);
	}

	intptr_t cb = 0;
    intptr_t db = 0;

// ;										st(0)		st(1)		st(2)		st(3)		st(4)		st(5)		st(6)		st(7)
// 	fild work.colour.base			;	cb
	FILD(cb);
// 	fild workspace.t_y				;	ty			cb
	FILD(workspace.t_y);
// 	fild work.depth.base			;	db			ty			cb
	FILD(db);
// 	fild work.colour.stride_b		;	cs			db			ty			cb
	FILD(work.colour.stride_b);
// 	fild work.depth.stride_b		;	ds			cs			db			ty			cb
	FILD(work.depth.stride_b);
// 	fxch st(4)						;	cb			cs			db			ty			ds
	FXCH(4);
// 	fsub fp_one						;	cb-1		cs			db			ty			ds
	FSUB(fp_one);
// 	 fxch st(3)						;	ty			cs			db			cb-1		ds
	FXCH(3);
// 	fsub fp_one						;	ty-1		cs			db			cb-1		ds
	FSUB(fp_one);
// 	fxch st(2)						;	db			cs			ty-1		cb-1		ds
	FXCH(2);
// 	fsub fp_two						;	db-2		cs			ty-1		cb-1		ds
	FSUB(fp_two);
// 	 fxch st(3)						;	cb-1		cs			ty-1		db-2		ds
	FXCH(3);
// 	fadd fp_conv_d					;	cb-1I		cs			ty-1		db-2		ds
	FADD(fp_conv_d);
// 	 fxch st(1)						;	cs			cb-1I		ty-1		db-2		ds
	FXCH(1);
// 	fmul st,st(2)					;	csy			cb-1I		ty-1		db-2		ds
	FMUL_ST(0, 2);
// 	 fxch st(3)						;	db-2		cb-1I		ty-1		csy			ds
	FXCH(3);
// 	fadd fp_conv_d					;	db-2I		cb-1I		ty-1		csy			ds
	FADD(fp_conv_d);
// 	 fxch st(2)						;	ty-1		cb-1I		db-2I		csy			ds
	FXCH(2);
// 	fmulp st(4),st					;	cb-1I		db-2I		csy			dsy
	FMULP_ST(4, 0);
// 	faddp st(2),st					;	db-2I		ca			dsy
	FADDP_ST(2, 0);
// 	;x-stall
// 	mov eax,workspace.xm
    eax.v = workspace.xm;
// 	mov ebx,workspace.d_xm
	ebx.v = workspace.d_xm;

// 	faddp st(2),st					;	ca			da
	FADDP_ST(2, 0);
// 	;x-stall
// 	;x-stall

// 	shl eax,16
	eax.v <<= 16;
// 	mov edx,workspace.d_z_x
	edx.v = workspace.d_z_x;

// 	shl ebx,16
	ebx.v <<= 16;
// 	mov workspace.xm_f,eax
	workspace.xm_f = eax.v;

// 	fstp qword ptr workspace.scanAddress
	FSTP64(&workspace.scanAddress_double);
// 	fstp qword ptr workspace.depthAddress
	FSTP64(&workspace.depthAddress_double);

// 	mov workspace.d_xm_f,ebx
	workspace.d_xm_f = ebx.v;
// 	cmp edx,80000000
	CMP(edx.v, 0x80000000);

// 	adc edx,-1
	ADC(edx.v, -1);

// 	mov	eax,workspace.flip
	eax.v = workspace.flip;

// 	ror edx,16
    ROR16(edx);

// 	test eax,eax

// 	mov workspace.d_z_x,edx
	workspace.d_z_x = edx.v;
// 	jnz	drawRL

// 	DRAW_ZT_I8_D16_POW2 x1,DRAW_LR,top,pow2
// 	DRAW_ZT_I8_D16_POW2 x2,DRAW_LR,bottom,pow2
// 	ret

// drawRL:
// 	DRAW_ZT_I8_D16_POW2 x1,DRAW_RL,top,pow2
// 	DRAW_ZT_I8_D16_POW2 x2,DRAW_RL,bottom,pow2
// 	ret
// eax is 0, ZF=1
	if (eax.v == 0) {
		DRAW_ZTI_I8_D16_POW2 (&workspace.x1, &workspace.d_x1, DRAW_LR,&workspace.topCount,pow2);
		DRAW_ZTI_I8_D16_POW2 (&workspace.x2, &workspace.d_x2, DRAW_LR,&workspace.bottomCount,pow2);
	} else {
		DRAW_ZTI_I8_D16_POW2 (&workspace.x1, &workspace.d_x1, DRAW_RL,&workspace.topCount,pow2);
		DRAW_ZTI_I8_D16_POW2 (&workspace.x2, &workspace.d_x2, DRAW_RL,&workspace.bottomCount,pow2);
	}
}

void BR_ASM_CALL TriangleRender_ZTI_I8_D16_8(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 3, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_16(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 4, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_32(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 5, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_64(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
	TriangleRender_ZTI_I8_D16_POW2(block, 6, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_128(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 7, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_256(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 8, 0, v0, v1, v2);
}
void BR_ASM_CALL TriangleRender_ZTI_I8_D16_1024(brp_block *block, brp_vertex *v0, brp_vertex *v1,brp_vertex *v2) {
    TriangleRender_ZTI_I8_D16_POW2(block, 10, 0, v0, v1, v2);
}
