#include "vdp1_compute.h"

#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "vdp1.h"
#include "yui.h"

//#define VDP1CDEBUG
#ifdef VDP1CDEBUG
#define VDP1CPRINT printf
#else
#define VDP1CPRINT
#endif

typedef struct {
	u32 CMDPMOD;
	u32 CMDSRCA;
	u32 CMDSIZE;
	s32 CMDXA;
	s32 CMDYA;
	s32 CMDXB;
	s32 CMDYB;
	u32 CMDCOLR;
	float G[6];
	u32 misc;
	u32 idx;
} cmd_poly;
#define MIX(A, B, C) (((float)(1.0-C) * (float)(A)+(float)(C) * (float)(B)))

#define NB_COARSE_RAST (NB_COARSE_RAST_X * NB_COARSE_RAST_Y)

extern vdp2rotationparameter_struct  Vdp1ParaA;

static int local_size_x = 8;
static int local_size_y = 8;

#define WORKSIZE_L 8
#define WORKSIZE_P 8

static int tex_width;
static int tex_height;
static int tex_ratio;
static int struct_size;
static int struct_line_size;
static void drawPolygonLine(cmd_poly* cmd_pol, int nbMaxLines, int nbLines, u32 type, int overlap, point A, point B);
static int getProgramLine(cmd_poly* cmd_pol, int type);
static void apply_wireframe_type(vdp1cmd_struct* cmd);

/* ---------------------------------------------------------------------
 * Wireframe debug mode (VDP_SETTING_WIREFRAME, VDP1 commands only)
 *
 *   0 = off
 *   1 = outlines, each primitive drawn in its own colour
 *   2 = outlines, every primitive drawn in the same colour (white)
 *
 * Every drawable primitive (normal / scaled / distorted sprites, polygons)
 * is turned into a POLYLINE, with no size heuristic, so the whole picture
 * is consistently shown as outlines. LINE / POLYLINE commands are already
 * outlines and are kept.
 *
 * A sprite carries a colour *bank* or a colour *LUT address* in CMDCOLR,
 * not a displayable colour. Used as the line colour as is, the outline came
 * out with a wrong colour or as 0 (transparent, so invisible). The colour of
 * the outline is therefore the one the sprite itself would write in the frame
 * buffer: the first opaque texel found around the centre of the sprite,
 * combined with CMDCOLR according to the colour mode (VDP1 manual, CMDPMOD
 * bits 5-3). Polygons already hold a real colour in CMDCOLR.
 *
 * The draw mode (CMDPMOD bits 2-0 shadow / half-luminance / half-transparent /
 * gouraud, mesh, MON...) of a sprite makes no sense for an outline and could
 * hide it, so it is reset to a plain replace. Only the user clipping bits
 * (9-10) are kept.
 * Shared by vdp1_add() and vdp1_add_upscale() to avoid drift.
 * --------------------------------------------------------------------- */
#define WIREFRAME_MODE_COLOR 1
#define WIREFRAME_MODE_WHITE 2
#define WIREFRAME_DEFAULT_COLOR 0xFFFFu

/* Each VDP1 command is one dispatch. The driver can keep them queued until the
 * end of the frame: the GPU then starts late and the CPU waits for it in the
 * swap. Submitting them in batches lets the GPU work while the emulation runs
 * (3D Baseball, about 1000 commands per frame, RX 5500 XT: 24 -> 17 ms per
 * frame at 1x, 29 -> 17.5 ms at 2x). */
#define VDP1_FLUSH_EVERY 64
static void vdp1_batch_flush(void) {
	static int pending = 0;
	if (++pending >= VDP1_FLUSH_EVERY) {
		glFlush();
		pending = 0;
	}
}

/* Frame buffer colour the sprite would draw for texel (x, y).
 * Returns 0 when the texel is transparent (or the colour is 0). */
static u32 wireframe_read_texel(const vdp1cmd_struct* cmd, u32 x, u32 y) {
    const u32 mode = (cmd->CMDPMOD >> 3) & 0x7u;
    const u32 base = (cmd->CMDSRCA * 8u) & 0x7FFFFu;
    u32 texel;
    u32 color;

    switch (mode) {
        case 0: /* 4 bpp, color bank */
        case 1: { /* 4 bpp, color LUT */
            u32 b = T1ReadByte(Vdp1Ram, (base + y * (cmd->w / 2u) + x / 2u) & 0x7FFFFu);
            texel = (x & 1u) ? (b & 0xFu) : ((b >> 4) & 0xFu);
            break;
        }
        case 2: case 3: case 4: /* 8 bpp, 64 / 128 / 256 colours */
            texel = T1ReadByte(Vdp1Ram, (base + y * cmd->w + x) & 0x7FFFFu);
            break;
        case 5: /* 16 bpp RGB */
            texel = T1ReadWord(Vdp1Ram, (base + (y * cmd->w + x) * 2u) & 0x7FFFFu);
            break;
        default:
            return 0;
    }

    /* SPD (CMDPMOD bit 6) = 0: texel 0 is transparent (bit 7 is ECD) */
    if (((cmd->CMDPMOD & 0x40u) == 0) && (texel == 0)) return 0;

    switch (mode) {
        case 0:  color = (cmd->CMDCOLR & 0xFFF0u) | texel; break;
        case 1:  color = T1ReadWord(Vdp1Ram, ((cmd->CMDCOLR & 0xFFFCu) * 8u + texel * 2u) & 0x7FFFFu); break;
        case 2:  color = (cmd->CMDCOLR & 0xFFC0u) | (texel & 0x3Fu); break;
        case 3:  color = (cmd->CMDCOLR & 0xFF80u) | (texel & 0x7Fu); break;
        case 4:  color = (cmd->CMDCOLR & 0xFF00u) | (texel & 0xFFu); break;
        default: color = texel; break;
    }
    return color & 0xFFFFu;
}

/* Colour of a sprite outline: first opaque texel, centre first. */
static u32 wireframe_sprite_color(const vdp1cmd_struct* cmd) {
    /* sample positions in 12ths of the sprite size */
    static const u8 grid[][2] = {
        {6, 6},
        {3, 3}, {9, 3}, {3, 9}, {9, 9},
        {6, 3}, {6, 9}, {3, 6}, {9, 6},
        {2, 2}, {10, 2}, {2, 10}, {10, 10}
    };
    u32 i;
    if ((cmd->w == 0) || (cmd->h == 0)) return WIREFRAME_DEFAULT_COLOR;
    for (i = 0; i < (sizeof(grid) / sizeof(grid[0])); i++) {
        u32 x = (cmd->w * grid[i][0]) / 12u;
        u32 y = (cmd->h * grid[i][1]) / 12u;
        u32 color;
        if (x >= cmd->w) x = cmd->w - 1u;
        if (y >= cmd->h) y = cmd->h - 1u;
        color = wireframe_read_texel(cmd, x, y);
        if (color != 0) return color;
    }
    return WIREFRAME_DEFAULT_COLOR;
}

/* Many games clear the frame buffer by drawing a flat polygon over the whole
 * system clip area instead of using the hardware erase. As an outline, such a
 * polygon would no longer clear anything and the outlines of the previous
 * frames would pile up ("trails"). It is therefore left untouched: a plain
 * (no gouraud, no mesh, replace) POLYGON covering at least 90% of the system
 * clip area in both directions is a clear / backdrop, not geometry. */
static int wireframe_is_clear_polygon(const vdp1cmd_struct* cmd) {
    s32 minx, maxx, miny, maxy;
    s32 clipw = (s32)Vdp1Regs->systemclipX2 - (s32)Vdp1Regs->systemclipX1 + 1;
    s32 cliph = (s32)Vdp1Regs->systemclipY2 - (s32)Vdp1Regs->systemclipY1 + 1;

    if (cmd->type != POLYGON) return 0;
    if ((cmd->CMDPMOD & 0x0107u) != 0) return 0; /* replace only: no CC / gouraud / mesh */
    if ((clipw <= 0) || (cliph <= 0)) return 0;

    minx = MIN(cmd->CMDXA, MIN(cmd->CMDXB, MIN(cmd->CMDXC, cmd->CMDXD)));
    maxx = MAX(cmd->CMDXA, MAX(cmd->CMDXB, MAX(cmd->CMDXC, cmd->CMDXD)));
    miny = MIN(cmd->CMDYA, MIN(cmd->CMDYB, MIN(cmd->CMDYC, cmd->CMDYD)));
    maxy = MAX(cmd->CMDYA, MAX(cmd->CMDYB, MAX(cmd->CMDYC, cmd->CMDYD)));

    return (((maxx - minx + 1) * 10) >= (clipw * 9))
        && (((maxy - miny + 1) * 10) >= (cliph * 9));
}

static void apply_wireframe_type(vdp1cmd_struct* cmd) {
    const int mode = _Ygl->wireframe_mode;
    int isSprite = 0;
    u32 color;

    if (wireframe_is_clear_polygon(cmd)) return;

    switch (cmd->type) {
        case DISTORTED:
        case QUAD:
        case QUAD_POLY:
            isSprite = 1;
            break;
        case POLYGON:
        case POLYLINE:
        case LINE:
            break;
        default: /* clipping commands... */
            return;
    }

    if (mode == WIREFRAME_MODE_WHITE) color = WIREFRAME_DEFAULT_COLOR;
    else if (isSprite) color = wireframe_sprite_color(cmd);
    else color = cmd->CMDCOLR;

    /* A colour of 0 would be invisible (8 bpp frame buffer: only the low byte counts) */
    if (((Vdp1Regs->TVMR & 0x1) ? (color & 0xFFu) : color) == 0) color = WIREFRAME_DEFAULT_COLOR;

    if (isSprite || (mode == WIREFRAME_MODE_WHITE)) {
        cmd->CMDCOLR = color;
        cmd->CMDPMOD = (cmd->CMDPMOD & 0x0600u) | 0x00C0u; /* replace, SPD, ECD, keep clip bits */
    } else {
        cmd->CMDCOLR = color;
    }

    if (cmd->type != LINE) cmd->type = POLYLINE;
}


static int work_groups_x;
static int work_groups_y;

static int oldProg = -1;

static int generateComputeBuffer(int w, int h);

static GLuint compute_tex[2] = {0};
static GLuint mesh_tex[2] = {0};
static GLuint ssbo_cmd_list_ = 0;
static GLuint ssbo_vdp1ram_ = 0;
static GLuint ssbo_vdp1access_ = 0;
static GLuint prg_vdp1[NB_PRG] = {0};
/* Shader object of a program whose compilation and link were started by
   vdp1_compute_warmup() but whose status has not been checked yet (0 once
   the program is ready, see vdp1_get_program). */
static GLuint prg_vdp1_pending_shader[NB_PRG] = {0};

static GLuint ssbo_cmd_line_list_ = 0;

/* BUG CORRIGE : figé à 512*256, la moitié du vrai framebuffer VDP1
 * Hi-Res (1024x256). Voir vdp1_read() plus bas et le commentaire sur
 * ssbo_vdp1access_ ci-dessus. */
static u32 write_fb[2][1024*256];


static const GLchar * a_prg_vdp1[NB_PRG][6] = {
  //VDP1_MESH_STANDARD - BANDING
	{
		vdp1_start_f,
		vdp1_standard_mesh_f,
		vdp1_banding_f,
		vdp1_continue_no_mesh_f,
		vdp1_end_f,
		NULL
	},
	//VDP1_MESH_IMPROVED - BANDING
	{
		vdp1_start_f,
		vdp1_banding_f,
		vdp1_improved_mesh_f,
		vdp1_continue_mesh_f,
		vdp1_end_mesh_f,
		NULL
	},
	//VDP1_MESH_STANDARD - NO BANDING
	{
		vdp1_start_f,
		vdp1_standard_mesh_f,
		vdp1_no_banding_f,
		vdp1_continue_no_mesh_f,
		vdp1_end_f,
		NULL
	},
	//VDP1_MESH_IMPROVED- NO BANDING
	{
		vdp1_start_f,
		vdp1_no_banding_f,
		vdp1_improved_mesh_f,
		vdp1_continue_mesh_f,
		vdp1_end_mesh_f,
		NULL
	},
	//WRITE
	{
		vdp1_write_f,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
	//READ
	{
		vdp1_read_f,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
	//CLEAR
	{
		vdp1_clear_f,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
  },
	//CLEAR_MESH
	{
		vdp1_clear_mesh_f,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
	// DRAW_POLY_MSB_SHADOW_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_msb_shadow_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_REPLACE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_replace_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_SHADOW_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_shadow_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_HALF_LUMINANCE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_half_luminance_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_HALF_TRANSPARENT_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_half_transparent_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_POLY_GOURAUD_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_POLY_UNSUPPORTED_NO_MESH
	{
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
  // DRAW_POLY_GOURAUD_HALF_LUMINANCE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_half_luminance_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_GOURAUD_HALF_TRANSPARENT_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_half_transparent_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_MSB_SHADOW_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_msb_shadow_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_REPLACE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_textured_f,
		vdp1_get_pixel_replace_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_SHADOW_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_shadow_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_HALF_LUMINANCE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_half_luminance_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_HALF_TRANSPARENT_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_half_transparent_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_QUAD_GOURAUD_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_QUAD_UNSUPPORTED_NO_MESH
	{
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
  // DRAW_QUAD_GOURAUD_HALF_LUMINANCE_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_half_luminance_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_NO_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_half_transparent_f,
		vdp1_draw_no_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_POLY_MSB_SHADOW_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_msb_shadow_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_REPLACE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_replace_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_SHADOW_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_shadow_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_HALF_LUMINANCE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_half_luminance_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_HALF_TRANSPARENT_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_half_transparent_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_POLY_GOURAUD_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_POLY_UNSUPPORTED_NO_MESH
	{
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
  // DRAW_POLY_GOURAUD_HALF_LUMINANCE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_half_luminance_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_POLY_GOURAUD_HALF_TRANSPARENT_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_non_textured_f,
		vdp1_get_pixel_gouraud_half_transparent_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_MSB_SHADOW_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_msb_shadow_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_REPLACE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_textured_f,
		vdp1_get_pixel_replace_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_SHADOW_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_shadow_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_HALF_LUMINANCE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_half_luminance_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_HALF_TRANSPARENT_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_half_transparent_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_QUAD_GOURAUD_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
	// DRAW_QUAD_UNSUPPORTED_MESH
	{
		NULL,
		NULL,
		NULL,
		NULL,
		NULL,
		NULL
	},
  // DRAW_QUAD_GOURAUD_HALF_LUMINANCE_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_half_luminance_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	},
  // DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_MESH
	{
		vdp1_start_end,
		vdp1_draw_line_start_f_rw,
		vdp1_get_textured_f,
		vdp1_get_pixel_gouraud_half_transparent_f,
		vdp1_draw_mesh_f,
		vdp1_draw_poly_test
	}
};


static int getProgramId() {
	if (_Ygl->meshmode == ORIGINAL_MESH){
	  if (_Ygl->bandingmode == ORIGINAL_BANDING)
    	return VDP1_MESH_STANDARD_BANDING;
		else
			return VDP1_MESH_STANDARD_NO_BANDING;
	}else{
		if (_Ygl->bandingmode == ORIGINAL_BANDING)
	  	return VDP1_MESH_IMPROVED_BANDING;
		else
			return VDP1_MESH_IMPROVED_NO_BANDING;
	}
}

int ErrorHandle(const char* name)
{
#ifdef VDP1CDEBUG
  GLenum   error_code = glGetError();
  if (error_code == GL_NO_ERROR) {
    return  1;
  }
  do {
    const char* msg = "";
    switch (error_code) {
    case GL_INVALID_ENUM:      msg = "INVALID_ENUM";      break;
    case GL_INVALID_VALUE:     msg = "INVALID_VALUE";     break;
    case GL_INVALID_OPERATION: msg = "INVALID_OPERATION"; break;
    case GL_OUT_OF_MEMORY:     msg = "OUT_OF_MEMORY";     break;
    case GL_INVALID_FRAMEBUFFER_OPERATION:  msg = "INVALID_FRAMEBUFFER_OPERATION"; break;
    default:  msg = "Unknown"; break;
    }
    YuiMsg("GLErrorLayer:ERROR:%04x'%s' %s\n", error_code, msg, name);
    error_code = glGetError();
  } while (error_code != GL_NO_ERROR);
  abort();
  return 0;
#else
  return 1;
#endif
}

/* Compute programs used to be compiled the first time a command needed them,
   on the emulation thread and in the middle of a frame. A compute shader
   takes tens of milliseconds to compile and link with the usual Windows
   drivers, so the first command of each new kind (a gouraud half-transparent
   mesh polygon, say) froze the emulation for that long and the sound output
   ran dry: Taisen Tanto-R Sashissu (ST-V), 53 to 94 ms on single frames of
   its intro, heard as a gap in the music when the explosion is drawn.

   Building a program is now split in two:
   - vdp1_start_program() hands the sources to the driver and asks for the
     compilation and the link, without reading any status back. With
     GL_KHR_parallel_shader_compile (enabled in vdp1_compute_warmup) the
     driver does this work on its own threads; without it, it is done here.
   - vdp1_finish_program() reads the compile and link status the first time
     the program is actually used, which only waits if the driver has not
     finished yet.
   vdp1_compute_warmup() starts every program when the renderer is set up and
   whenever the sources change (mesh / banding mode), so no compilation is
   left for the middle of a frame. Failures still abort, as before. */
static GLuint vdp1_start_program(int count, const GLchar** prg_strs, GLuint *shader_out) {
  int exactCount = 0;
  GLuint shader = glCreateShader(GL_COMPUTE_SHADER);
  GLuint program;

  for (int id = 0; id < count; id++) {
    if (prg_strs[id] != NULL) exactCount++;
    else break;
  }
  glShaderSource(shader, exactCount, prg_strs, NULL);
  glCompileShader(shader);
  program = glCreateProgram();
  glAttachShader(program, shader);
  glLinkProgram(program);
  *shader_out = shader;
  return program;
}

static void vdp1_finish_program(GLuint program, GLuint shader) {
  GLint status;

  glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
  if (status == GL_FALSE) {
    GLint length;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    GLchar *info = (GLchar*)malloc(sizeof(GLchar) *length);
    glGetShaderInfoLog(shader, length, NULL, info);
    YuiMsg("[COMPILE] %s\n", info);
    free(info);
    abort();
  }
  glGetProgramiv(program, GL_LINK_STATUS, &status);
  if (status == GL_FALSE) {
    GLint length;
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    GLchar *info = (GLchar*)malloc(sizeof(GLchar) *length);
    glGetProgramInfoLog(program, length, NULL, info);
    YuiMsg("[LINK] %s\n", info);
    free(info);
    abort();
  }
  /* The shader object is no longer needed once the program is linked. It
     used to be detached but never deleted: one shader object leaked per
     program, and again after every vdp1_compute_reset(). */
  glDetachShader(program, shader);
  glDeleteShader(shader);
}

/* Program progId, started if needed and checked on first use. */
static GLuint vdp1_get_program(int progId) {
  if (prg_vdp1[progId] == 0) {
    prg_vdp1[progId] = vdp1_start_program(sizeof(a_prg_vdp1[progId]) / sizeof(char*),
                                          (const GLchar**)a_prg_vdp1[progId],
                                          &prg_vdp1_pending_shader[progId]);
  }
  if (prg_vdp1_pending_shader[progId] != 0) {
    vdp1_finish_program(prg_vdp1[progId], prg_vdp1_pending_shader[progId]);
    prg_vdp1_pending_shader[progId] = 0;
  }
  return prg_vdp1[progId];
}

static int vdp1_program_is_unsupported(int progId) {
  return (progId == DRAW_POLY_UNSUPPORTED_NO_MESH) || (progId == DRAW_QUAD_UNSUPPORTED_NO_MESH)
      || (progId == DRAW_POLY_UNSUPPORTED_MESH) || (progId == DRAW_QUAD_UNSUPPORTED_MESH);
}

/* Starts the compilation of every program not built yet (see above). Needs
   the GL context of the renderer to be current, and the WRITE / READ /
   CLEAR / start sources to have been formatted (vdp1_compute_init). */
static void vdp1_compute_warmup(void) {
#if defined(GLEW_KHR_parallel_shader_compile)
  static int parallelSet = 0;
  if (!parallelSet) {
    parallelSet = 1;
    /* 0xFFFFFFFF: let the implementation choose the number of threads */
    if (GLEW_KHR_parallel_shader_compile && (glMaxShaderCompilerThreadsKHR != NULL))
      glMaxShaderCompilerThreadsKHR(0xFFFFFFFFu);
  }
#endif
  for (int i = 0; i < NB_PRG; i++) {
    if (prg_vdp1[i] != 0) continue;
    if (vdp1_program_is_unsupported(i)) continue; /* never drawn */
    if (a_prg_vdp1[i][0] == NULL) continue;
    prg_vdp1[i] = vdp1_start_program(sizeof(a_prg_vdp1[i]) / sizeof(char*),
                                     (const GLchar**)a_prg_vdp1[i],
                                     &prg_vdp1_pending_shader[i]);
  }
}


static void regenerateMeshTex(int w, int h) {
	if (mesh_tex[0] != 0) {
		glDeleteTextures(2,&mesh_tex[0]);
	}
	glGenTextures(2, &mesh_tex[0]);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, mesh_tex[0]);
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, mesh_tex[1]);
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void vdp1_clear_mesh() {
	int progId = CLEAR_MESH;
	vdp1_get_program(progId);
  glUseProgram(prg_vdp1[progId]);
	glBindImageTexture(0, mesh_tex[0], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, mesh_tex[1], 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glDispatchCompute(work_groups_x, work_groups_y, 1); //might be better to launch only the right number of workgroup
	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
}

static int generateComputeBuffer(int w, int h) {
  if (compute_tex[0] != 0) {
    glDeleteTextures(2,&compute_tex[0]);
  }
	if (ssbo_vdp1ram_ != 0) {
    glDeleteBuffers(1, &ssbo_vdp1ram_);
	}
	regenerateMeshTex(w, h);

	glGenBuffers(1, &ssbo_vdp1ram_);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_vdp1ram_);
	glBufferData(GL_SHADER_STORAGE_BUFFER, 0x80000, NULL, GL_DYNAMIC_DRAW);
	vdp1Ram_update_start = 0x0;
	vdp1Ram_update_end = 0x80000;
	Vdp1External.updateVdp1Ram = 1;

	if (ssbo_cmd_list_ != 0) {
    glDeleteBuffers(1, &ssbo_cmd_list_);
  }

	glGenBuffers(1, &ssbo_cmd_list_);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_cmd_list_);
	glBufferData(GL_SHADER_STORAGE_BUFFER, struct_size, NULL, GL_DYNAMIC_DRAW);

	if (ssbo_cmd_line_list_ != 0) {
		glDeleteBuffers(1, &ssbo_cmd_line_list_);
	}
	glGenBuffers(1, &ssbo_cmd_line_list_);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_cmd_line_list_);
	glBufferData(GL_SHADER_STORAGE_BUFFER, struct_line_size*NB_LINE_MAX_PER_DRAW, NULL, GL_DYNAMIC_DRAW);

	if (ssbo_vdp1access_ != 0) {
    glDeleteBuffers(1, &ssbo_vdp1access_);
	}

	glGenBuffers(1, &ssbo_vdp1access_);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_vdp1access_);
	/* BUG CORRIGE : ce buffer recevait le résultat du compute shader
	 * vdp1_read (dispatché sur toute la largeur _Ygl->vdp1width, qui
	 * vaut 1024 en Hi-Res), mais n'était alloué que pour 512x256 --
	 * la moitié de la capacité réellement nécessaire en Hi-Res. Le
	 * compute shader écrivait donc au-delà de la fin du buffer pour
	 * les pixels Hi-Res au-delà de l'index 131072 (comportement GPU
	 * indéfini), et de toute façon la relecture CPU plus bas
	 * (glGetBufferSubData) ne récupérait que la première moitié.
	 * Alloué maintenant à la taille maximale (1024x256) pour couvrir
	 * tous les modes VDP1 sans réallocation dynamique. */
	glBufferData(GL_SHADER_STORAGE_BUFFER, 1024*256*4, NULL, GL_DYNAMIC_DRAW);


	float col[4] = {0.0};
	/* {X1, Y1, X2, Y2} with Y1 <= Y2. Swapped Y triggers the
	 * "1-dot erase" rule (§4.3) and leaves the texture uninitialised
	 * on drivers that don't zero texture storage on alloc. */
	int limits[4] = {0, 0, w, h};
  glGenTextures(2, &compute_tex[0]);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, compute_tex[0]);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	vdp1_clear(0, col, col, 1, limits);
  glBindTexture(GL_TEXTURE_2D, compute_tex[1]);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	vdp1_clear(1, col, col, 1, limits);
  return 0;
}

/* Tampons de travail reutilises d'une commande a l'autre.
 *
 * drawQuad() faisait trois allocations par commande (deux bords en
 * Bresenham et le tableau des lignes, en calloc) et drawLine() une, soit des
 * milliers de malloc/free par image dans une scene 3D. Les tampons ne font
 * que grandir ; leur contenu est entierement reecrit avant chaque usage
 * (memes valeurs qu'avant : cmd_poly est rempli champ par champ par un
 * litteral compose, qui met a zero les champs non cites comme le faisait
 * calloc). */
static point *bresenhamBuf[2] = { NULL, NULL };
static int bresenhamCap[2] = { 0, 0 };
static cmd_poly *cmdPolyBuf = NULL;
static int cmdPolyCap = 0;

static point *bresenhamReserve(int which, int n) {
	if (n > bresenhamCap[which]) {
		int cap = (n < 1024) ? 1024 : n;
		point *p = (point*)realloc(bresenhamBuf[which], (size_t)cap * sizeof(point));
		if (p == NULL) return NULL;
		bresenhamBuf[which] = p;
		bresenhamCap[which] = cap;
	}
	return bresenhamBuf[which];
}

static cmd_poly *cmdPolyReserve(int n) {
	if (n > cmdPolyCap) {
		int cap = (n < 1024) ? 1024 : n;
		cmd_poly *p = (cmd_poly*)realloc(cmdPolyBuf, (size_t)cap * sizeof(cmd_poly));
		if (p == NULL) return NULL;
		cmdPolyBuf = p;
		cmdPolyCap = cap;
	}
	return cmdPolyBuf;
}

static int computeBresenhamLinePoints(int x1, int y1, int x2, int y2, point **data, int which) {
	//Need to handle upscale smoothing
	int dx =  abs (x2 - x1), sx = x1 < x2 ? 1 : -1;
  int dy = -abs (y2 - y1), sy = y1 < y2 ? 1 : -1;
	int val = 0;
  int err = dx + dy, e2; /* error value e_xy */
	int nbMaxPoint = MAX(abs(dx), abs(dy))+ 1;
	*data = bresenhamReserve(which, nbMaxPoint);
	if (*data == NULL) return 0;
	int i = 0;
  for (;;){  /* loop */
		(*data)[i++] = (point){.x=x1, .y=y1};
    if (x1 == x2 && y1 == y2) break;
    e2 = 2 * err;
    if (e2 >= dy) { err += dy; x1 += sx;} /* e_xy+e_x > 0 */
    if (e2 <= dx) { err += dx; y1 += sy;} /* e_xy+e_y < 0 */
  }
    /* The formula MAX(|dx|,|dy|)+1 can overestimate by 1 for certain
     * degenerate cases.  Log in debug mode; clamp instead of aborting. */
    if (i != nbMaxPoint) {
        VDP1CPRINT("Bresenham count mismatch: expected %d got %d "
                   "(%d,%d)→(%d,%d)\n", nbMaxPoint, i, x1, x2, y1, y2);
        nbMaxPoint = i;  /* use actual count; data[] is valid up to i */
    }
	return i;
}

/* Gouraud value of point i of a len-point edge, from vertex value G0 to vertex
 * value G1, both stored as (g - 16) / 31. Same integer stepping as along the
 * lines (gouraudStep() in vdp1_prog_compute.h, after Mednafen's
 * GourauderTheTerrible). */
static float vdp1GouraudEdge(float G0, float G1, int i, int len) {
	int g0 = (int)floorf(G0 * 31.0f + 16.5f);
	int g1 = (int)floorf(G1 * 31.0f + 16.5f);
	int d = g1 - g0;
	int a = abs(d);
	int n = (d < 0) ? 1 : 0;
	int k = 0;
	if (len <= a) {
		k = ((2 * i + 1) * (a + 1) - n) / (2 * len);
		if (k < 0) k = 0;
	} else if (len > 1) {
		k = (2 * a * i + len - 2 + n) / (2 * len - 2);
	}
	return (float)(((d < 0) ? g0 - k : g0 + k) - 16) / 31.0f;
}

static void drawQuad(vdp1cmd_struct* cmd) {
	point *dataL, *dataR;
	// printf("Quad\n");
	int li = computeBresenhamLinePoints(cmd->CMDXA, cmd->CMDYA, cmd->CMDXD, cmd->CMDYD, &dataL, 0);
	int ri = computeBresenhamLinePoints(cmd->CMDXB, cmd->CMDYB, cmd->CMDXC, cmd->CMDYC, &dataR, 1);
	int nbCmd = MAX(li,ri);
	cmd_poly *cmd_pol = cmdPolyReserve(nbCmd);
	if ((li == 0) || (ri == 0) || (cmd_pol == NULL)) return;
	int idl = 0;
	int idr = 0;
	int a = 0;
	int i = 0;
	int add = 0;
	if(li>ri) {
		for (i = 0; i != li; i++) {
			a += ri;
			idl = i;
            /* VDP1 §7.1: include scan-line when at least one endpoint is
             * within the system clipping rectangle [0..clipX2, 0..clipY2].
             * Use the same logic as the ri>=li branch for consistency. */
            if (((dataL[idl].y < (Vdp1Regs->systemclipY2 + 1))
              || (dataR[idr].y < (Vdp1Regs->systemclipY2 + 1)))
             && ((dataL[idl].x < (Vdp1Regs->systemclipX2 + 1))
              || (dataR[idr].x < (Vdp1Regs->systemclipX2 + 1)))
             && ((dataL[idl].x >= 0) || (dataR[idr].x >= 0))
             && ((dataL[idl].y >= 0) || (dataR[idr].y >= 0)))
			{
            /* VDP1 §4.2 FBCR bit 4 = EOS. Placed at bit 10 in misc (consistent
             * with drawLine) so the shader reads it from the same position. */
            u32 eos_bit = ((Vdp1Regs->FBCR >> 4) & 0x1) << 10;
            /* VDP1 §6.3 CMDPMOD bit 12 = HSS. Real hardware ignores end
             * codes when HSS=1; cmd->hss was already parsed but never
             * reached the shader. Bit 11, right after eos. */
            u32 hss_bit = (cmd->hss & 0x1) << 11;

				cmd_pol[add] = (cmd_poly){
					.CMDPMOD = cmd->CMDPMOD,
					.CMDSRCA = cmd->CMDSRCA,
					.CMDSIZE = cmd->CMDSIZE,
					.CMDXA = dataL[idl].x,
					.CMDYA = dataL[idl].y,
					.CMDXB = dataR[idr].x,
					.CMDYB = dataR[idr].y,
					.CMDCOLR = cmd->CMDCOLR,
					.misc = (cmd->flip & 0x3) | eos_bit | hss_bit,
					.idx = i
				};
				// printf("(%d) %d,%d => %d,%d\n",i,
				// 	cmd_pol[i].CMDXA,cmd_pol[i].CMDYA,
				// 	cmd_pol[i].CMDXB,cmd_pol[i].CMDYB
				// );
				cmd_pol[add].G[0] = vdp1GouraudEdge(cmd->G[0], cmd->G[9], idl, li);
				cmd_pol[add].G[1] = vdp1GouraudEdge(cmd->G[1], cmd->G[10], idl, li);
				cmd_pol[add].G[2] = vdp1GouraudEdge(cmd->G[2], cmd->G[11], idl, li);
				cmd_pol[add].G[3] = vdp1GouraudEdge(cmd->G[3], cmd->G[6], idr, ri);
				cmd_pol[add].G[4] = vdp1GouraudEdge(cmd->G[4], cmd->G[7], idr, ri);
				cmd_pol[add].G[5] = vdp1GouraudEdge(cmd->G[5], cmd->G[8], idr, ri);
				add++;
			}
			if (abs(a) >= abs(li)) {
				a -= li;
				idr++;
			}
		}
	} else {
		for (i = 0; i != ri; i++) {
			a += li;
			idr = i;
			if (((dataL[idl].y < (Vdp1Regs->systemclipY2+1))
			 || (dataR[idr].y < (Vdp1Regs->systemclipY2+1)))
			 &&((dataL[idl].x < (Vdp1Regs->systemclipX2+1))
			 || (dataR[idr].x < (Vdp1Regs->systemclipX2+1)))
			 &&
			   ((dataL[idl].x >= 0)
			 || (dataR[idr].x >= 0))
			 &&((dataL[idl].y >= 0)
			 || (dataR[idr].y >= 0)))
			{
				/* VDP1 §4.2 FBCR bit 4 = EOS. Must match shift used in
				 * drawLine() and the li>ri branch above: bit 10. */
				u32 eos_bit = ((Vdp1Regs->FBCR >> 4) & 0x1) << 10;
				/* See li>ri branch above for the full HSS note. */
				u32 hss_bit = (cmd->hss & 0x1) << 11;

				cmd_pol[add] = (cmd_poly){
					.CMDPMOD = cmd->CMDPMOD,
					.CMDSRCA = cmd->CMDSRCA,
					.CMDSIZE = cmd->CMDSIZE,
					.CMDXA = dataL[idl].x,
					.CMDYA = dataL[idl].y,
					.CMDXB = dataR[idr].x,
					.CMDYB = dataR[idr].y,
					.CMDCOLR = cmd->CMDCOLR,
					.misc = (cmd->flip & 0x3) | eos_bit | hss_bit,
					.idx = i
				};
				// printf("(%d) %d,%d => %d,%d\n",i,
				// 	cmd_pol[i].CMDXA,cmd_pol[i].CMDYA,
				// 	cmd_pol[i].CMDXB,cmd_pol[i].CMDYB
				// );
				cmd_pol[add].G[0] = vdp1GouraudEdge(cmd->G[0], cmd->G[9], idl, li);
				cmd_pol[add].G[1] = vdp1GouraudEdge(cmd->G[1], cmd->G[10], idl, li);
				cmd_pol[add].G[2] = vdp1GouraudEdge(cmd->G[2], cmd->G[11], idl, li);
				cmd_pol[add].G[3] = vdp1GouraudEdge(cmd->G[3], cmd->G[6], idr, ri);
				cmd_pol[add].G[4] = vdp1GouraudEdge(cmd->G[4], cmd->G[7], idr, ri);
				cmd_pol[add].G[5] = vdp1GouraudEdge(cmd->G[5], cmd->G[8], idr, ri);
				add++;
			}
			if (abs(a) >= abs(ri)) {
				a -= ri;
				idl++;
			}
		}
	}
	point A = (point){
		.x= MIN(cmd->CMDXA, MIN(cmd->CMDXB, MIN(cmd->CMDXC, cmd->CMDXD))),
		.y= MIN(cmd->CMDYA, MIN(cmd->CMDYB, MIN(cmd->CMDYC, cmd->CMDYD)))
	};
	point B = (point){
		.x= MAX(cmd->CMDXA, MAX(cmd->CMDXB, MAX(cmd->CMDXC, cmd->CMDXD))),
		.y= MAX(cmd->CMDYA, MAX(cmd->CMDYB, MAX(cmd->CMDYC, cmd->CMDYD)))
	};
	drawPolygonLine(cmd_pol, i, add,cmd->type, li!=ri, A, B);
}

/* ga, gb: index of the vertex (0 = A ... 3 = D) whose Gouraud value starts and
 * ends the line. A LINE or one side of a POLYLINE is shaded from the value of
 * its first vertex to the one of its last (VDP1 manual, Gouraud shading of
 * lines); it used to mix A with D and B with C, which are the left and right
 * sides of a quad. */
void drawLine(vdp1cmd_struct* cmd, point A, point B, int ga, int gb) {
	int dx = abs(B.x - A.x);
	int dy = abs(B.y - A.y);
	cmd_poly *cmd_pol = cmdPolyReserve(1);
	if (cmd_pol == NULL) return;
	int rx = (dx < dy)?0:(((B.x<A.x)?1:-1) + 2)&0x3;
	int ry = (dx < dy)?0:(((B.y<A.y)?1:-1) + 2)&0x3;
	int s = (ry<<2)|rx;
    /* VDP1 §4.2 FBCR bit 4 = EOS. Place at bit 10 to avoid collision with
     * the s-orientation field which occupies bits 9:6 via (s<<6). */
    u32 eos_bit_line = ((Vdp1Regs->FBCR >> 4) & 0x1) << 10;
    /* Same bit 11 packing as drawQuad(), for consistency (LINE commands
     * don't hit getColor()'s textured path, so this is inert here). */
    u32 hss_bit_line = (cmd->hss & 0x1) << 11;
        

	cmd_pol[0] = (cmd_poly){
		.CMDPMOD = cmd->CMDPMOD,
		.CMDSRCA = cmd->CMDSRCA,
		.CMDSIZE = cmd->CMDSIZE,
		.CMDXA = A.x,
		.CMDYA = A.y,
		.CMDXB = B.x,
		.CMDYB = B.y,
		.CMDCOLR = cmd->CMDCOLR,
		/* VDP1 Manual §6.4 Line Drawing: line orientation is encoded
		 * ONCE. Bits 1:0 = flip; bits 9:6 = s orientation descriptor;
		 * bit 10 = EOS. The previous (s<<2) term duplicated the
		 * orientation at bits 5:2 and collided with reserved bits.
		 * Remove the duplicate to match drawQuad() misc layout. */
		.misc = (cmd->flip & 0x3) | ((s & 0xF) << 6) | eos_bit_line | hss_bit_line,
 		.idx = 0

	};
	for (int c = 0; c < 3; c++) {
		cmd_pol[0].G[c]     = cmd->G[ga * 3 + c];
		cmd_pol[0].G[c + 3] = cmd->G[gb * 3 + c];
	}
	drawPolygonLine(cmd_pol, 1, 1,cmd->type,0,A,B);
}

int vdp1_add_upscale(vdp1cmd_struct* cmd, int clipcmd) {
	int minx = 1024;
	int miny = 1024;
	int maxx = 0;
	int maxy = 0;
	point A,B;

	/* TVMR bit 0 = 1: 8 bits/pixel frame buffer. Color calculation only works
	 * on a 16-bit frame buffer, replace must be used (commit 7df83a8f2, fixes
	 * the True Pinball menu).
	 * getProgramLine() applies this rule for the SD pipeline (vdp1_add) only:
	 * the upscale pipeline does not use it, its shader switches on
	 * CMDPMOD & 7 directly, so the CC bits (and the Gouraud bit 2) have to be
	 * cleared here. MON (bit 15) and Mesh (bit 8) remain valid.
	 * cmd is the local copy filled by Vdp1Draw() for each command read in
	 * VDP1 RAM (vdp1cmd_struct cmd = {0} in the command loop), so changing it
	 * does not affect a later execution of the same command. */
	if ((clipcmd == 0) && ((Vdp1Regs->TVMR & 0x1) != 0)) {
		cmd->CMDPMOD &= ~0x7U;
	}

	if (_Ygl->vdp1IsNotEmpty[_Ygl->drawframe] != -1) {
		if (VIDCore->endVdp1Render) VIDCore->endVdp1Render();
		vdp1_write();
		if (VIDCore->startVdp1Render) VIDCore->startVdp1Render();
		_Ygl->vdp1IsNotEmpty[_Ygl->drawframe] = -1;
	}
	if ((clipcmd != 0) && (VIDCore->startVdp1Render)) VIDCore->startVdp1Render();

	/* Une commande de trace va modifier le frame buffer de trace : la copie
	 * CPU de ce frame buffer (vdp1fb_read_buf, remplie par vdp1_read() a la
	 * premiere lecture CPU/DMA) devient perimee. Elle n'etait jusqu'ici
	 * invalidee qu'au changement de frame ou a l'effacement, si bien qu'un
	 * jeu qui trace, relit le FB, trace encore puis le relit dans la meme
	 * frame recevait a la seconde lecture l'image de la premiere.
	 * Pebble Beach Golf Links fait exactement cela (deux passes VDP1 relues
	 * par DMA SCU avant d'etre combinees par le CPU puis recopiees dans le
	 * FB) : la seconde passe etait perdue et le sol restait a l'etat de
	 * codes de luminosite rouges. */
	if (clipcmd == 0) _Ygl->vdp1fb_read_buf[_Ygl->drawframe] = NULL;

	if (_Ygl->wireframe_mode != 0) apply_wireframe_type(cmd);

	/* A flat polygon that is an upright rectangle with AB horizontal (screen
	 * clears, backgrounds) is drawn with the rectangle test instead of being
	 * walked line by line: several times cheaper above 1x, and it stays inside
	 * the rectangle, where the line walk spilled outside it. Gouraud (CMDPMOD
	 * bit 2) keeps the line walk, whose interpolation coordinates differ. */
	if ((clipcmd == 0) && (cmd->type == POLYGON) && ((cmd->CMDPMOD & 0x4) == 0) &&
	    (cmd->CMDYA == cmd->CMDYB) && (cmd->CMDYC == cmd->CMDYD) &&
	    (cmd->CMDXA == cmd->CMDXD) && (cmd->CMDXB == cmd->CMDXC)) {
		cmd->type = QUAD_POLY;
	}

		if (clipcmd == 0) {
			/* IMPROVED_MESH only: MON (CMDPMOD bit 15) with the VDP2 sprite data in
			 * mixed palette/RGB format (SPCTL bit 5 SPCLMD = 1).
			 * MON sets bit 15 of every frame buffer pixel covered by the sprite and
			 * leaves bits 14-0 unchanged (STTECHSOA2). The VDP2 can only use that
			 * bit as MSB shadow when SPCLMD = 0 (STTECHSOA2); with SPCLMD = 1 it
			 * reads such a pixel as RGB: an empty pixel (0x0000) becomes 0x8000,
			 * opaque black, and an RGB pixel is left as is. J.League Go Go Goal and
			 * Sailor Moon SS use it this way, giving a black (meshed) shadow on the
			 * backgrounds. To render it as a transparent shadow in improved mesh
			 * mode, the command is drawn meshed so that the MSB result goes to the
			 * mesh surface and is blended over the frame buffer instead of
			 * replacing it.
			 * MON and the CC bits are kept. The previous version replaced MON with
			 * the shadow color calculation (CMDPMOD = (CMDPMOD & ~0x8007) | 0x101):
			 * a shadow does not draw on palette pixels (MSB = 0), so these shadows
			 * disappeared from the VDP2 backgrounds and darkened the RGB sprites
			 * instead. With MON the CC bits are not used by the shader (MSB_SHADOW
			 * path), as the VDP1 manual forbids specifying both.
			 * ORIGINAL_MESH: the command is drawn as is (MSB_SHADOW path). */
			if ((_Ygl->meshmode != ORIGINAL_MESH) &&
			    ((cmd->CMDPMOD & 0x8000) != 0) && ((Vdp2Regs->SPCTL & 0x20) != 0)) {
				cmd->CMDPMOD |= 0x0100U;   /* Mesh */
			}

			point A = (point){
			.x= MIN(cmd->CMDXA, MIN(cmd->CMDXB, MIN(cmd->CMDXC, cmd->CMDXD))),
			.y= MIN(cmd->CMDYA, MIN(cmd->CMDYB, MIN(cmd->CMDYC, cmd->CMDYD)))
		};
		point B = (point){
			.x= MAX(cmd->CMDXA, MAX(cmd->CMDXB, MAX(cmd->CMDXC, cmd->CMDXD))),
			.y= MAX(cmd->CMDYA, MAX(cmd->CMDYB, MAX(cmd->CMDYC, cmd->CMDYD)))
		};
		/* Inclusive system clip, decided on the unclamped extent (see
		 * drawPolygonLine): a quad starting exactly on XC or YC is drawn. */
		if ((A.x > Vdp1Regs->systemclipX2) || (A.y > Vdp1Regs->systemclipY2) ||
		    (B.x < 0) || (B.y < 0))
			return 0;
		A.x = MIN(A.x, Vdp1Regs->systemclipX2);
		A.y = MIN(A.y, Vdp1Regs->systemclipY2);
		B.x = MIN(B.x, Vdp1Regs->systemclipX2);
		B.y = MIN(B.y, Vdp1Regs->systemclipY2);
		A.x = MAX(A.x, 0);
		A.y = MAX(A.y, 0);
		B.x = MAX(B.x, 0);
		B.y = MAX(B.y, 0);

		/* A and B are inclusive Saturn pixels: Saturn pixel X covers the
		 * internal pixels X*tex_ratio .. (X+1)*tex_ratio-1, so the last
		 * one of B is (B+1)*tex_ratio-1. With B*tex_ratio the dispatch
		 * only reached the first internal pixel of the last Saturn
		 * column/row; the rest was drawn only when the work group
		 * rounding happened to cover it. */
		A.x *= tex_ratio;
		A.y *= tex_ratio;
		B.x = (B.x + 1) * tex_ratio - 1;
		B.y = (B.y + 1) * tex_ratio - 1;

		/* A and B are built as corner-wise MIN/MAX of the four vertices
		 * (see above), and clipping preserves the ordering — so
		 * tl == A and br == B. No MIN/MAX needed here. */
		point tl = A;

		point br = B;

		vdp1_compute(cmd, tl, br);
	}

  return 0;
}

void vdp1_update_performance() {
	vdp1_compute_reset();
	vdp1_compute_warmup();
}

void vdp1_update_banding(void) {
	//Change char * reference et incvalide les progIds
	a_prg_vdp1[DRAW_POLY_GOURAUD_NO_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_f:vdp1_get_pixel_gouraud_extended_f;
	a_prg_vdp1[DRAW_QUAD_GOURAUD_NO_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_f:vdp1_get_pixel_gouraud_extended_f;
	a_prg_vdp1[DRAW_POLY_GOURAUD_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_f:vdp1_get_pixel_gouraud_extended_f;
	a_prg_vdp1[DRAW_QUAD_GOURAUD_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_f:vdp1_get_pixel_gouraud_extended_f;
	a_prg_vdp1[DRAW_POLY_GOURAUD_HALF_LUMINANCE_NO_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_half_luminance_f:vdp1_get_pixel_gouraud_extended_half_luminance_f;
    a_prg_vdp1[DRAW_POLY_GOURAUD_HALF_TRANSPARENT_NO_MESH][3] =
        (_Ygl->bandingmode == ORIGINAL_BANDING)
        ? vdp1_get_pixel_gouraud_half_transparent_f
        : vdp1_get_pixel_gouraud_extended_half_transparent_f;
	a_prg_vdp1[DRAW_QUAD_GOURAUD_HALF_LUMINANCE_NO_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_half_luminance_f:vdp1_get_pixel_gouraud_extended_half_luminance_f;
    a_prg_vdp1[DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_NO_MESH][3] =
        (_Ygl->bandingmode == ORIGINAL_BANDING)
        ? vdp1_get_pixel_gouraud_half_transparent_f
        : vdp1_get_pixel_gouraud_extended_half_transparent_f;
	a_prg_vdp1[DRAW_POLY_GOURAUD_HALF_LUMINANCE_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_half_luminance_f:vdp1_get_pixel_gouraud_extended_half_luminance_f;
    a_prg_vdp1[DRAW_POLY_GOURAUD_HALF_TRANSPARENT_MESH][3] =
        (_Ygl->bandingmode == ORIGINAL_BANDING)
        ? vdp1_get_pixel_gouraud_half_transparent_f
        : vdp1_get_pixel_gouraud_extended_half_transparent_f;	
	a_prg_vdp1[DRAW_QUAD_GOURAUD_HALF_LUMINANCE_MESH][3] = (_Ygl->bandingmode==ORIGINAL_BANDING)?vdp1_get_pixel_gouraud_half_luminance_f:vdp1_get_pixel_gouraud_extended_half_luminance_f;
    a_prg_vdp1[DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_MESH][3] =
        (_Ygl->bandingmode == ORIGINAL_BANDING)
        ? vdp1_get_pixel_gouraud_half_transparent_f
        : vdp1_get_pixel_gouraud_extended_half_transparent_f;

	vdp1_compute_reset();
	vdp1_compute_warmup();
}

void vdp1_update_mesh(void) {
	for (int i=DRAW_POLY_MSB_SHADOW_NO_MESH; i<=DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_NO_MESH; i++) {
		a_prg_vdp1[i][4] = (_Ygl->meshmode == IMPROVED_MESH)?vdp1_draw_no_mesh_improved_f:vdp1_draw_no_mesh_f;
	}
	for (int i=DRAW_POLY_MSB_SHADOW_MESH; i<=DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_MESH; i++) {
		a_prg_vdp1[i][4] = (_Ygl->meshmode == IMPROVED_MESH)?vdp1_draw_improved_mesh_f:vdp1_draw_mesh_f;
	}
	vdp1_compute_reset();
	vdp1_compute_warmup();
}

void startVdp1Render(void) {
    if (oldProg == -1) return;
    glUseProgram(prg_vdp1[oldProg]);
    if (a_prg_vdp1[oldProg][1] == vdp1_draw_line_start_f_rw)
        glBindImageTexture(0, get_vdp1_tex(_Ygl->drawframe), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA8);
    else
        glBindImageTexture(0, get_vdp1_tex(_Ygl->drawframe), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    /* IMPROVED_MESH: every program uses the mesh layer. Mesh programs write
     * the meshed pixels into it; the others write 0 (vdp1_draw_no_mesh_improved_f)
     * so that an opaque part drawn later removes the mesh under it. The layer
     * used to be bound for mesh programs only: that clear was lost and an old
     * mesh stayed visible over sprites drawn after it. */
    if (_Ygl->meshmode == IMPROVED_MESH)
        glBindImageTexture(1, get_vdp1_mesh(_Ygl->drawframe), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA8);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, ssbo_cmd_line_list_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, ssbo_vdp1ram_);
    glUniform1i(4, (Vdp1Regs->TVMR & 0x1));
    glUniform2i(8, Vdp1Regs->systemclipX2, Vdp1Regs->systemclipY2);
    glUniform4i(9, Vdp1Regs->userclipX1, Vdp1Regs->userclipY1,
                   Vdp1Regs->userclipX2, Vdp1Regs->userclipY2);
    glUniform1i(11, 0);
    glUniform1i(12, 0);
}

static void flushVdp1Render(int nbWork, int nbPoints) {
		glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
		glDispatchCompute(nbWork, nbPoints, 1); //might be better to launch only the right number of workgroup
		vdp1_batch_flush();
}

void endVdp1Render() {
	oldProg = -1;
	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(2, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
	glBindBuffer(GL_UNIFORM_BUFFER, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
}

static void drawPolygonLine(cmd_poly* cmd_pol, int nbTotalLines, int nbLines, u32 type, int overlap, point A, point B) {
	if (nbLines == 0) return;
	// nbLines = nbTotalLines = 1;
	int progId = getProgramLine(&cmd_pol[0], type);
	// trace_prog(progId);
	if (progId == DRAW_POLY_UNSUPPORTED_MESH) return;
	if (progId == DRAW_POLY_UNSUPPORTED_NO_MESH) return;
	if (progId == DRAW_QUAD_UNSUPPORTED_MESH) return;
	if (progId == DRAW_QUAD_UNSUPPORTED_NO_MESH) return;


	vdp1_get_program(progId);
	if (oldProg != progId) {
    /* End the previous render pass before starting a new one.
     * Failing to unbind causes READ_WRITE/WRITE_ONLY access conflicts
     * when switching between shadow/half-transp (RW) and replace/gouraud (WO). */
    if (VIDCore->endVdp1Render) VIDCore->endVdp1Render();
    oldProg = progId;
    if (VIDCore->startVdp1Render) VIDCore->startVdp1Render();
	}

	if (Vdp1External.updateVdp1Ram != 0) {
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_vdp1ram_);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, vdp1Ram_update_start, vdp1Ram_update_end-vdp1Ram_update_start, (void*)&Vdp1Ram[vdp1Ram_update_start]);
		vdp1Ram_update_start = 0x80000;
		vdp1Ram_update_end = 0x0;
		Vdp1External.updateVdp1Ram = 0;
	}
	glUniform1i(11, (type==DISTORTED)||(type==POLYGON));
	// glUniform1i(11, greed);
	/* System clipping is inclusive (VDP1 manual: drawing is done for
	 * 0 <= X <= XC, 0 <= Y <= YC; the shader's clip() tests P > sysClip).
	 * Decide "entirely outside" from the UNCLAMPED extent: the old test,
	 * done after clamping, took a primitive whose leftmost / topmost point
	 * lies exactly on XC / YC for one entirely outside and dropped it.
	 * A vertical line at X = XC or a horizontal one at Y = YC was never
	 * drawn (Mass Destruction: right and bottom sides of the frame drawn
	 * at 319 / 223 with system clip (319,223) missing). */
	if ((MIN(A.x, B.x) > Vdp1Regs->systemclipX2) || (MIN(A.y, B.y) > Vdp1Regs->systemclipY2) ||
	    (MAX(A.x, B.x) < 0) || (MAX(A.y, B.y) < 0))
		return;
	A.x = MIN(A.x, Vdp1Regs->systemclipX2);
	A.y = MIN(A.y, Vdp1Regs->systemclipY2);
	B.x = MIN(B.x, Vdp1Regs->systemclipX2);
	B.y = MIN(B.y, Vdp1Regs->systemclipY2);
	A.x = MAX(A.x, 0);
	A.y = MAX(A.y, 0);
	B.x = MAX(B.x, 0);
	B.y = MAX(B.y, 0);

	int dx = abs(B.x-A.x)+1;
	int dy = abs(B.y-A.y)+1;
	point Bound = (point){
		.x = MIN(A.x, B.x),
		.y = MIN(A.y, B.y)
	};
	glUniform2i(14, Bound.x, Bound.y);
	glUniform1i(12, nbTotalLines);
	for (int i = 0; i<nbLines; i+=NB_LINE_MAX_PER_DRAW) {
		int drawNbLines = MIN(NB_LINE_MAX_PER_DRAW,(nbLines - i));
		/* OpenGL 4.3 §2.2.2: the previous dispatch may still be reading
		 * ssbo_cmd_line_list_. Wait for it to complete before the CPU
		 * overwrites the buffer with the next batch. Skip on the first
		 * iteration when the buffer has no pending readers. */
		if (i > 0) glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_cmd_line_list_);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, drawNbLines*sizeof(cmd_poly), (void*)&cmd_pol[i]);
		glUniform1i(13, drawNbLines);
		flushVdp1Render((dx+WORKSIZE_L-1)/WORKSIZE_L, (dy+WORKSIZE_P-1)/WORKSIZE_P); //might be better to launch only the right number of workgroup
	}
}

int vdp1_add(vdp1cmd_struct* cmd, int clipcmd) {

	if (_Ygl->vdp1IsNotEmpty[_Ygl->drawframe] != -1) {
		if (VIDCore->endVdp1Render) VIDCore->endVdp1Render();
		vdp1_write();
		if (VIDCore->startVdp1Render) VIDCore->startVdp1Render();
		_Ygl->vdp1IsNotEmpty[_Ygl->drawframe] = -1;
	}

	if ((clipcmd != 0) && (VIDCore->startVdp1Render)) VIDCore->startVdp1Render();

	/* Une commande de trace va modifier le frame buffer de trace : la copie
	 * CPU de ce frame buffer (vdp1fb_read_buf, remplie par vdp1_read() a la
	 * premiere lecture CPU/DMA) devient perimee. Elle n'etait jusqu'ici
	 * invalidee qu'au changement de frame ou a l'effacement, si bien qu'un
	 * jeu qui trace, relit le FB, trace encore puis le relit dans la meme
	 * frame recevait a la seconde lecture l'image de la premiere.
	 * Pebble Beach Golf Links fait exactement cela (deux passes VDP1 relues
	 * par DMA SCU avant d'etre combinees par le CPU puis recopiees dans le
	 * FB) : la seconde passe etait perdue et le sol restait a l'etat de
	 * codes de luminosite rouges. */
	if (clipcmd == 0) _Ygl->vdp1fb_read_buf[_Ygl->drawframe] = NULL;

    /* VDP1 Manual §6.3 p.84 + §7.2 p.113 — User clipping is gated
     * PER-DRAW via the Clip bit (CMDPMOD bit 10).  When Clip=0 the
     * user-clip rectangle is ignored (system clip only). When Clip=1
     * the Cmod bit (CMDPMOD bit 9) selects inside (0) or outside (1)
     * drawing mode — see §7.2 inside/outside diagrams. */
    if (clipcmd == 0) {
        int clip_enable = (cmd->CMDPMOD >> 10) & 0x1;
        Vdp1Regs->userclipMode = clip_enable ? ((cmd->CMDPMOD >> 9) & 0x1) : 2; /* 2 = no user clip */
    }

	if (_Ygl->wireframe_mode != 0) apply_wireframe_type(cmd);
	/* IMPROVED_MESH: MON with mixed palette/RGB sprite data (SPCLMD = 1) is
	 * drawn meshed, as in vdp1_add_upscale() (J.League Go Go Goal, Sailor
	 * Moon SS: see the comment there). */
	if ((clipcmd == 0) && (_Ygl->meshmode != ORIGINAL_MESH) &&
	    ((cmd->CMDPMOD & 0x8000) != 0) && ((Vdp2Regs->SPCTL & 0x20) != 0)) {
		cmd->CMDPMOD |= 0x0100U;   /* Mesh */
	}
	//POLYLINE
	// if (clipcmd == 0) {
	// 	cmd->type = POLYLINE;
	// 	cmd->CMDXA = 10;
	// 	cmd->CMDXB = 90;
	// 	cmd->CMDXC = 90;
	// 	cmd->CMDXD = 10;
	// 	cmd->CMDYA = 29;
	// 	cmd->CMDYB = 29;
	// 	cmd->CMDYC = 9;
	// 	cmd->CMDYD = 9;
	// }
	//POLYLINE AS A POINT
	// if (clipcmd == 0) {
	// 	cmd->type = POLYLINE;
	// 	cmd->CMDXA = 90;
	// 	cmd->CMDXB = 90;
	// 	cmd->CMDXC = 90;
	// 	cmd->CMDXD = 90;
	// 	cmd->CMDYA = 29;
	// 	cmd->CMDYB = 29;
	// 	cmd->CMDYC = 29;
	// 	cmd->CMDYD = 29;
	// }
	//LINE
	// if (clipcmd == 0) {
	// 	cmd->type = LINE;
	// 	cmd->CMDXA = 10;
	// 	cmd->CMDXB = 14;
	// 	cmd->CMDYA = 9;
	// 	cmd->CMDYB = 10;
	// }
	//LINE
	// if (clipcmd == 0) {
	// 	cmd->type = LINE;
	// 	cmd->CMDXA = 10;
	// 	cmd->CMDXB = 14;
	// 	cmd->CMDYA = 9;
	// 	cmd->CMDYB = 10;
	// }
	// LINE - Test Bresenham
	// if (clipcmd == 0) {
	// 	cmd->type = LINE;
	// 	cmd->CMDXA = 10;
	// 	cmd->CMDXB = 40;
	// 	cmd->CMDYA = 10;
	// 	cmd->CMDYB = 20;
	// }
	// LINE AS A POINT
	// if (clipcmd == 0) {
	// 	cmd->type = LINE;
	// 	cmd->CMDXA = 90;
	// 	cmd->CMDXB = 90;
	// 	cmd->CMDYA = 29;
	// 	cmd->CMDYB = 29;
	// }

	if ((cmd->type == POLYGON)||(cmd->type == DISTORTED)||(cmd->type == QUAD)) {
		//POINT
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 120;
		// cmd->CMDXC = 120;
		// cmd->CMDXD = 120;
		// cmd->CMDYA = 130;
		// cmd->CMDYB = 130;
		// cmd->CMDYC = 130;
		// cmd->CMDYD = 130;
		//QUAD
		// cmd->CMDCOLR = 0x7FFF;
		// cmd->CMDXA = 98;
		// cmd->CMDXB = 103;
		// cmd->CMDXC = 130;
		// cmd->CMDXD = 122;
		// cmd->CMDYA = 32;
		// cmd->CMDYB = 9;
		// cmd->CMDYC = 22;
		// cmd->CMDYD = 47;
		//QUAD
		// cmd->CMDCOLR = 0x7FFF;
		// //sx=1, sy=1 , a.x=1, a.y=1
		// cmd->CMDXA = 100;
		// cmd->CMDXB = 150;
		// cmd->CMDXC = 160;
		// cmd->CMDXD = 110;
		// cmd->CMDYA = 100;
		// cmd->CMDYB = 100;
		// cmd->CMDYC = 150;
		// cmd->CMDYD = 150;
		// //sx=1, sy=1 , a.x=-1, a.y=1
		// cmd->CMDXA = 150;
		// cmd->CMDXB = 100;
		// cmd->CMDXC = 110;
		// cmd->CMDXD = 160;
		// cmd->CMDYA = 100;
		// cmd->CMDYB = 100;
		// cmd->CMDYC = 150;
		// cmd->CMDYD = 150;
		// //sx=1, sy=1 , a.x=1, a.y=-1
		// cmd->CMDXA = 100;
		// cmd->CMDXB = 150;
		// cmd->CMDXC = 160;
		// cmd->CMDXD = 110;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=1, sy=1 , a.x=-1, a.y = -1
		// cmd->CMDXA = 150;
		// cmd->CMDXB = 100;
		// cmd->CMDXC = 110;
		// cmd->CMDXD = 160;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=-1, sy=1, a.x = 1, a.y=1
		// cmd->CMDXA = 110;
		// cmd->CMDXB = 160;
		// cmd->CMDXC = 150;
		// cmd->CMDXD = 100;
		// cmd->CMDYA = 100;
		// cmd->CMDYB = 100;
		// cmd->CMDYC = 150;
		// cmd->CMDYD = 150;
		// //sx=-1, sy=1, a.x = -1, a.y = 1
		// cmd->CMDXA = 160;
		// cmd->CMDXB = 110;
		// cmd->CMDXC = 100;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 100;
		// cmd->CMDYB = 100;
		// cmd->CMDYC = 150;
		// cmd->CMDYD = 150;
		// //sx=-1, sy=1, a.x = 1, a.y=-1
		// cmd->CMDXA = 110;
		// cmd->CMDXB = 160;
		// cmd->CMDXC = 150;
		// cmd->CMDXD = 100;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=-1, sy=1, a.x = -1, a.y = -1
		// cmd->CMDXA = 160;
		// cmd->CMDXB = 110;
		// cmd->CMDXC = 100;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 140;
		// cmd->CMDYC = 90;
		// cmd->CMDYD = 100;
		// //sx=-1, sy=-1, a.x = 1, a.y=1
		// cmd->CMDXA = 110;
		// cmd->CMDXB = 160;
		// cmd->CMDXC = 150;
		// cmd->CMDXD = 100;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=-1, sy=-1, a.x = -1, a.y=1
		// cmd->CMDXA = 160;
		// cmd->CMDXB = 110;
		// cmd->CMDXC = 100;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=-1, sy=-1, a.x = 1, a.y=-1
		// cmd->CMDXA = 110;
		// cmd->CMDXB = 160;
		// cmd->CMDXC = 150;
		// cmd->CMDXD = 100;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 140;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 90;
		// //sx=-1, sy=-1, a.x = -1, a.y=-1
		// cmd->CMDXA = 160;
		// cmd->CMDXB = 110;
		// cmd->CMDXC = 100;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;
		// //sx=1, sy=-1
		// cmd->CMDXA = 100;
		// cmd->CMDXB = 150;
		// cmd->CMDXC = 160;
		// cmd->CMDXD = 110;
		// cmd->CMDYA = 150;
		// cmd->CMDYB = 150;
		// cmd->CMDYC = 100;
		// cmd->CMDYD = 100;

		//LINE
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 130;
		// cmd->CMDXC = 140;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 130;
		// cmd->CMDYB = 140;
		// cmd->CMDYC = 150;
		// cmd->CMDYD = 160;
		//QUAD
		// cmd->CMDXA = 10;
		// cmd->CMDXB = 12;
		// cmd->CMDXC = 11;
		// cmd->CMDXD = 9;
		// cmd->CMDYA = 10;
		// cmd->CMDYB = 10;
		// cmd->CMDYC = 14;
		// cmd->CMDYD = 14;
		//QUAD TOMB RAIDER BOOK
		// cmd->CMDXA = 181;
		// cmd->CMDXB = 183;
		// cmd->CMDXC = 158;
		// cmd->CMDXD = 156;
		// cmd->CMDYA = 155;
		// cmd->CMDYB = 156;
		// cmd->CMDYC = 195;
		// cmd->CMDYD = 193;
		//QUAD AS A LINE - A revoir
		// cmd->CMDXA = 50;
		// cmd->CMDXB = 50;
		// cmd->CMDXC = 100;
		// cmd->CMDXD = 100;
		// cmd->CMDYA = 100;
		// cmd->CMDYB = 100;
		// cmd->CMDYC = 50;
		// cmd->CMDYD = 50;
		//QUAD AS A LINE
		// cmd->CMDXA = 181;
		// cmd->CMDXB = 182;
		// cmd->CMDXC = 182;
		// cmd->CMDXD = 181;
		// cmd->CMDYA = 156;
		// cmd->CMDYB = 159;
		// cmd->CMDYC = 159;
		// cmd->CMDYD = 156;
		//QUAD AS A LINE
		// greed = 1;
		// cmd->CMDXA = 9;
		// cmd->CMDXB = 10;
		// cmd->CMDXC = 10;
		// cmd->CMDXD = 9;
		// cmd->CMDYA = 10;
		// cmd->CMDYB = 14;
		// cmd->CMDYC = 14;
		// cmd->CMDYD = 10;
		//TRIANGLE
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 120;
		// cmd->CMDXC = 90;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 130;
		// cmd->CMDYB = 130;
		// cmd->CMDYC = 160;
		// cmd->CMDYD = 160;
		// CONCAVE
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 90;
		// cmd->CMDXC = 120;
		// cmd->CMDXD = 150;
		// cmd->CMDYA = 130;
		// cmd->CMDYB = 160;
		// cmd->CMDYC = 130;
		// cmd->CMDYD = 160;
		// SEGA RALLY
		// cmd->CMDXA = 12;
		// cmd->CMDXB = 17;
		// cmd->CMDXC = 19;
		// cmd->CMDXD = 14;
		// cmd->CMDYA = 45;
		// cmd->CMDYB = 45;
		// cmd->CMDYC = 44;
		// cmd->CMDYD = 45;
		// SEGA RALLY
		// cmd->CMDXA = 79 + 176;
		// cmd->CMDXB = -21 + 176;
		// cmd->CMDXC = 512 + 176;
		// cmd->CMDXD = 391 + 176;
		// cmd->CMDYA = 44 + 128;
		// cmd->CMDYB = 304 + 128;
		// cmd->CMDYC = 310 + 128;
		// cmd->CMDYD = 86 + 128;
		//AIGUILLE SEGA RALLY // Triangle
		// cmd->CMDXA = 176-125;
		// cmd->CMDXB = 176-112;
		// cmd->CMDXC = 176-127;
		// cmd->CMDXD = 176-127;
		// cmd->CMDYA = 116+75;
		// cmd->CMDYB = 116+46;
		// cmd->CMDYC = 116+74;
		// cmd->CMDYD = 116+74;
		//AIGUILLE SEGA RALLY // Triangle
		// cmd->CMDXA = 176-126;
		// cmd->CMDXB = 176-105;
		// cmd->CMDXC = 176-127;
		// cmd->CMDXD = 176-127;
		// cmd->CMDYA = 128+90;
		// cmd->CMDYB = 128+68;
		// cmd->CMDYC = 128+89;
		// cmd->CMDYD = 128+89;
		//DOOM Line
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 176;
		// cmd->CMDXC = 176;
		// cmd->CMDXD = 120;
		// cmd->CMDYA = 129;
		// cmd->CMDYB = 129;
		// cmd->CMDYC = 129;
		// cmd->CMDYD = 129;
		//DOOM Line
		// cmd->CMDXA = 120;
		// cmd->CMDXB = 176;
		// cmd->CMDXC = 120;
		// cmd->CMDXD = 176;
		// cmd->CMDYA = 129;
		// cmd->CMDYB = 129;
		// cmd->CMDYC = 129;
		// cmd->CMDYD = 129;
		// DOOM patch
		// cmd->CMDXA = 69;
		// cmd->CMDXB = 69;
		// cmd->CMDXC = 69;
		// cmd->CMDXD = 69;
		// cmd->CMDYA = 63;
		// cmd->CMDYB = 121;
		// cmd->CMDYC = 121;
		// cmd->CMDYD = 63;
		// SONIC 3D RED polygon
		// cmd->CMDXA = 320;
		// cmd->CMDXB = 320;
		// cmd->CMDXC = 9;
		// cmd->CMDXD = 16;
		// cmd->CMDYA = 192;
		// cmd->CMDYB = 199;
		// cmd->CMDYC = 199;
		// cmd->CMDYD = 192;
		//ROBOTICA US
		// cmd->CMDXA = 368+160;
		// cmd->CMDXB = 215+160;
		// cmd->CMDXC = 268+160;
		// cmd->CMDXD = 396+160;
		// cmd->CMDYA = 86+96;
		// cmd->CMDYB = 86+96;
		// cmd->CMDYC = 316+96;
		// cmd->CMDYD = 316+96;
		//TOMB RAIDER LAMP
		// cmd->type = POLYGON;
		// cmd->CMDXA = 208;
		// cmd->CMDYA = 190;
		// cmd->CMDXB = 207;
		// cmd->CMDYB = 192;
		// cmd->CMDXC = 201;
		// cmd->CMDYC = 191;
		// cmd->CMDXD = 202;
		// cmd->CMDYD = 188;
		// cmd->type = POLYGON;
		// cmd->CMDXA = 201;
		// cmd->CMDYA = 190;
		// cmd->CMDXB = 200;
		// cmd->CMDYB = 192;
		// cmd->CMDXC = 193;
		// cmd->CMDYC = 188;
		// cmd->CMDXD = 194;
		// cmd->CMDYD = 187;

			drawQuad(cmd);
	}

	if (cmd->type == POLYLINE) {
		drawLine(cmd, (point){.x=cmd->CMDXA, .y=cmd->CMDYA}, (point){.x=cmd->CMDXB, .y=cmd->CMDYB}, 0, 1);
		drawLine(cmd, (point){.x=cmd->CMDXB, .y=cmd->CMDYB}, (point){.x=cmd->CMDXC, .y=cmd->CMDYC}, 1, 2);
		drawLine(cmd, (point){.x=cmd->CMDXC, .y=cmd->CMDYC}, (point){.x=cmd->CMDXD, .y=cmd->CMDYD}, 2, 3);
		drawLine(cmd, (point){.x=cmd->CMDXD, .y=cmd->CMDYD}, (point){.x=cmd->CMDXA, .y=cmd->CMDYA}, 3, 0);
	}

	if (cmd->type == LINE) {
	  drawLine(cmd, (point){.x=cmd->CMDXA, .y=cmd->CMDYA}, (point){.x=cmd->CMDXB, .y=cmd->CMDYB}, 0, 1);
	}

  return 0;
}

static void trace_prog(int progId) {
	switch(progId) {
		case DRAW_POLY_MSB_SHADOW_NO_MESH:
			printf("DRAW_POLY_MSB_SHADOW_NO_MESH\n");
		break;
	  case DRAW_POLY_REPLACE_NO_MESH:
			printf("DRAW_POLY_REPLACE_NO_MESH\n");
		break;
	  case DRAW_POLY_SHADOW_NO_MESH:
			printf("DRAW_POLY_SHADOW_NO_MESH\n");
		break;
	  case DRAW_POLY_HALF_LUMINANCE_NO_MESH:
			printf("DRAW_POLY_HALF_LUMINANCE_NO_MESH\n");
		break;
	  case DRAW_POLY_HALF_TRANSPARENT_NO_MESH:
			printf("DRAW_POLY_HALF_TRANSPARENT_NO_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_NO_MESH:
			printf("DRAW_POLY_GOURAUD_NO_MESH\n");
		break;
	  case DRAW_POLY_UNSUPPORTED_NO_MESH:
			printf("DRAW_POLY_UNSUPPORTED_NO_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_HALF_LUMINANCE_NO_MESH:
			printf("DRAW_POLY_GOURAUD_HALF_LUMINANCE_NO_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_HALF_TRANSPARENT_NO_MESH:
			printf("DRAW_POLY_GOURAUD_HALF_TRANSPARENT_NO_MESH\n");
		break;
	  case DRAW_QUAD_MSB_SHADOW_NO_MESH:
			printf("DRAW_QUAD_MSB_SHADOW_NO_MESH\n");
		break;
	  case DRAW_QUAD_REPLACE_NO_MESH:
			printf("DRAW_QUAD_REPLACE_NO_MESH\n");
		break;
	  case DRAW_QUAD_SHADOW_NO_MESH:
			printf("DRAW_QUAD_SHADOW_NO_MESH\n");
		break;
	  case DRAW_QUAD_HALF_LUMINANCE_NO_MESH:
			printf("DRAW_QUAD_HALF_LUMINANCE_NO_MESH\n");
		break;
	  case DRAW_QUAD_HALF_TRANSPARENT_NO_MESH:
			printf("DRAW_QUAD_HALF_TRANSPARENT_NO_MESH\n");
		break;
	  case DRAW_QUAD_GOURAUD_NO_MESH:
			printf("DRAW_QUAD_GOURAUD_NO_MESH\n");
		break;
	  case DRAW_QUAD_UNSUPPORTED_NO_MESH:
			printf("DRAW_QUAD_UNSUPPORTED_NO_MESH\n");
		break;
		case DRAW_QUAD_GOURAUD_HALF_LUMINANCE_NO_MESH:
			printf("DRAW_QUAD_GOURAUD_HALF_LUMINANCE_NO_MESH\n");
		break;
	  case DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_NO_MESH:
			printf("DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_NO_MESH\n");
		break;
		case DRAW_POLY_MSB_SHADOW_MESH:
			printf("DRAW_POLY_MSB_SHADOW_MESH\n");
		break;
	  case DRAW_POLY_REPLACE_MESH:
			printf("DRAW_POLY_REPLACE_MESH\n");
		break;
	  case DRAW_POLY_SHADOW_MESH:
			printf("DRAW_POLY_SHADOW_MESH\n");
		break;
	  case DRAW_POLY_HALF_LUMINANCE_MESH:
			printf("DRAW_POLY_HALF_LUMINANCE_MESH\n");
		break;
	  case DRAW_POLY_HALF_TRANSPARENT_MESH:
			printf("DRAW_POLY_HALF_TRANSPARENT_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_MESH:
			printf("DRAW_POLY_GOURAUD_MESH\n");
		break;
	  case DRAW_POLY_UNSUPPORTED_MESH:
			printf("DRAW_POLY_UNSUPPORTED_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_HALF_LUMINANCE_MESH:
			printf("DRAW_POLY_GOURAUD_HALF_LUMINANCE_MESH\n");
		break;
	  case DRAW_POLY_GOURAUD_HALF_TRANSPARENT_MESH:
			printf("DRAW_POLY_GOURAUD_HALF_TRANSPARENT_MESH\n");
		break;
	  case DRAW_QUAD_MSB_SHADOW_MESH:
			printf("DRAW_QUAD_MSB_SHADOW_MESH\n");
		break;
	  case DRAW_QUAD_REPLACE_MESH:
			printf("DRAW_QUAD_REPLACE_MESH\n");
		break;
	  case DRAW_QUAD_SHADOW_MESH:
			printf("DRAW_QUAD_SHADOW_MESH\n");
		break;
	  case DRAW_QUAD_HALF_LUMINANCE_MESH:
			printf("DRAW_QUAD_HALF_LUMINANCE_MESH\n");
		break;
	  case DRAW_QUAD_HALF_TRANSPARENT_MESH:
			printf("DRAW_QUAD_HALF_TRANSPARENT_MESH\n");
		break;
	  case DRAW_QUAD_GOURAUD_MESH:
			printf("DRAW_QUAD_GOURAUD_MESH\n");
		break;
	  case DRAW_QUAD_UNSUPPORTED_MESH:
			printf("DRAW_QUAD_UNSUPPORTED_MESH\n");
		break;
		case DRAW_QUAD_GOURAUD_HALF_LUMINANCE_MESH:
			printf("DRAW_QUAD_GOURAUD_HALF_LUMINANCE_MESH\n");
		break;
	  case DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_MESH:
			printf("DRAW_QUAD_GOURAUD_HALF_TRANSPARENT_MESH\n");
		break;
		default: printf("Not a vdp1 prog %d\n", progId);
	}
}

static int getProgramLine(cmd_poly* cmd_pol, int type) {
    /* VDP1 Manual §6.3 CMDPMOD layout:
     *   bit 15     = MON  (MSB ON — force bit15=1 on every drawn FB pixel)
     *   bit  8     = Mesh (draw only (X+Y)-even pixels per §6.3 Fig.6.8)
     *   bits 2-0   = Color Calculation mode:
     *     0 = Replace              → REPLACE shader   (no FB read)
     *     1 = Shadow               → SHADOW shader    (FB read, MSB-gate)
     *     2 = Half-luminance       → HALF_LUM         (no FB read, src>>1)
     *     3 = Half-transparent     → HALF_TRANSP      (FB read, MSB-gate)
     *     4 = Gouraud              → GOURAUD          (no FB read)
     *     5 = Prohibited           → UNSUPPORTED      (NULL shaders, skipped)
     *     6 = Gouraud+Half-lum    → G_HALF_LUM        (no FB read)
     *     7 = Gouraud+Half-transp → G_HALF_TRANSP     (FB read, MSB-gate)
     *
     * Program table block layout (per type: POLY vs QUAD, NO_MESH vs MESH):
     *   base+0  MSB_SHADOW   (MON=1 path)
     *   base+1  REPLACE      (cc=0)
     *   base+2  SHADOW       (cc=1)
     *   base+3  HALF_LUM     (cc=2)
     *   base+4  HALF_TRANSP  (cc=3)
     *   base+5  GOURAUD      (cc=4)
     *   base+6  UNSUPPORTED  (cc=5, NULL shaders)
     *   base+7  G_HALF_LUM   (cc=6)
     *   base+8  G_HALF_TRANSP(cc=7)
     */
    int base = ((type == DISTORTED) || (type == QUAD))
               ? DRAW_QUAD_MSB_SHADOW_NO_MESH
               : DRAW_POLY_MSB_SHADOW_NO_MESH;

    int delta = 0;

    if ((cmd_pol->CMDPMOD & 0x8000) == 0) {
        /* MON=0: select CC mode. Base is +1 (REPLACE). */
        delta = 1;
        if ((Vdp1Regs->TVMR & 0x1) == 0) {
            /* 16bpp: full CC table available. cc maps 0→+0 .. 7→+7 within block. */
            delta += (cmd_pol->CMDPMOD & 0x7);
        }
        /* 8bpp (TVMR bit0=1): VDP1 §6.3 — CC not available in 8bpp mode.
         * delta stays at 1 → REPLACE. Correct per spec. */
    }
    /* MON=1: delta=0 → MSB_SHADOW. Correct per spec. */

    /* Mesh bit (CMDPMOD bit 8): offset to MESH block.
     * VDP1 §6.3: mesh draws (X+Y)-even pixels only; applies independently of CC. */
    if (cmd_pol->CMDPMOD & 0x0100) {
        /* The MESH block starts at DRAW_POLY_MSB_SHADOW_MESH (or QUAD variant).
         * The distance between NO_MESH and MESH blocks is constant for POLY and QUAD. */
        delta += DRAW_POLY_MSB_SHADOW_MESH - DRAW_POLY_MSB_SHADOW_NO_MESH;
    }

    return base + delta;
}


void startVdp1RenderUpscale() {
    if (oldProg == -1) return;
    glUseProgram(prg_vdp1[oldProg]);
    glBindImageTexture(0, get_vdp1_tex(_Ygl->drawframe), 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA8);
    glBindImageTexture(1, get_vdp1_mesh(_Ygl->drawframe), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, ssbo_vdp1ram_);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, ssbo_cmd_list_);
    glUniform1i(4, (Vdp1Regs->TVMR & 0x1));
    glUniform2f(7, tex_ratio, tex_ratio);
    glUniform2i(8, Vdp1Regs->systemclipX2, Vdp1Regs->systemclipY2);
    glUniform4i(9, Vdp1Regs->userclipX1, Vdp1Regs->userclipY1,
                   Vdp1Regs->userclipX2, Vdp1Regs->userclipY2);
    glUniform2i(10, 0, 0);
}

void endVdp1RenderUpscale() {
	oldProg = -1;
	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(2, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
	glBindBuffer(GL_UNIFORM_BUFFER, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
}

void vdp1_clear(int id, float *col, float *colOdd, int xdiv, int* lim) {
	int progId = CLEAR;
	int limits[4];
	memcpy(limits, lim, 4*sizeof(int));
	vdp1_get_program(progId);
    /* VDP1 §4.4: scale erase area from VDP1 FB coordinates to texture pixels.
     * Use ceiling division for the right/bottom edges to avoid missing pixels.
     * limits[0]/[1] = top-left (floor OK), limits[2]/[3] = bottom-right (ceil). */
    limits[0] = (limits[0] * _Ygl->vdp1width)  / 512;
    limits[1] = (limits[1] * _Ygl->vdp1height) / 256;
    limits[2] = (limits[2] * _Ygl->vdp1width  + 511) / 512 + tex_ratio - 1;
    limits[3] = (limits[3] * _Ygl->vdp1height + 255) / 256 + tex_ratio - 1;
  glUseProgram(prg_vdp1[progId]);
	glBindImageTexture(0, get_vdp1_tex(id), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, get_vdp1_mesh(id), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glUniform4fv(2, 1, col);
	glUniform4iv(3, 1, limits);
	/* ST-013-R3 p.46 : seconde donnee d'erase (X impairs) et
	 * rapport texels / pixel de frame buffer VDP1. */
	glUniform4fv(4, 1, colOdd);
	glUniform1i(5, xdiv);
	glDispatchCompute(work_groups_x, work_groups_y, 1); //might be better to launch only the right number of workgroup
	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	/* This function changed the current program and the image bindings:
	 * the next draw command has to bind its program again. A command list
	 * suspended for lack of cycles resumes without startVdp1Render(), and
	 * its remaining commands were dispatched on this program (lost). */
	oldProg = -1;
}

/* Reporte dans le frame buffer VDP1 `frame` (texture du compute shader) les
 * pixels ecrits par le CPU/DMA et deja televerses dans vdp1AccessTex[frame].
 * vdp1_write() ne le fait que pour le frame buffer de trace ; la
 * regeneration des ressources GL (VIDCSGenFrameBuffer) doit pouvoir le faire
 * pour les deux frame buffers, afin de leur rendre le contenu qu'elle a
 * sauvegarde avant de les recreer. */
void vdp1_write_frame(int frame) {
	int progId = WRITE;
	float ratio = 1.0f/_Ygl->vdp1ratio;

	vdp1_get_program(progId);
  glUseProgram(prg_vdp1[progId]);

	glBindImageTexture(0, get_vdp1_tex(frame), 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, _Ygl->vdp1AccessTex[frame], 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
	glUniform2f(2, ratio, ratio);

	glDispatchCompute(work_groups_x, work_groups_y, 1); //might be better to launch only the right number of workgroup
	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);
	glBindImageTexture(1, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
	oldProg = -1; /* see vdp1_clear() */
}

void vdp1_write() {
	vdp1_write_frame(_Ygl->drawframe);
}

u32* vdp1_read(int frame) {
	int progId = READ;
	float ratio = 1.0f/_Ygl->vdp1ratio;
	vdp1_get_program(progId);
  glUseProgram(prg_vdp1[progId]);

	glBindImageTexture(0, get_vdp1_tex(frame), 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, ssbo_vdp1access_);
	glUniform2f(2, ratio, ratio);

	glDispatchCompute(work_groups_x, work_groups_y, 1); //might be better to launch only the right number of workgroup

  glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);

	glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);

#ifdef _OGL3_
	/* BUG CORRIGE : ne relisait que 512*256*4 octets (la moitié du
	 * buffer en Hi-Res, cf. ssbo_vdp1access_ ci-dessus), tronquant la
	 * moitié droite du contenu VDP1 avant même que VDP2 ne le
	 * compose -- exactement le rognage observé à l'écran. */
	glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0x0, 1024*256*4, (void*)(&write_fb[frame][0]));
#endif

	glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
	oldProg = -1; /* see vdp1_clear() */
	return &write_fb[frame][0];
}


void vdp1_compute_init(int width, int height, float ratio)
{
	int length = sizeof(vdp1_write_f_base) + 64;
	snprintf(vdp1_write_f,length,vdp1_write_f_base,local_size_x,local_size_y);

	length = sizeof(vdp1_read_f_base) + 64;
	snprintf(vdp1_read_f,length,vdp1_read_f_base,local_size_x,local_size_y);

	length = sizeof(vdp1_clear_f_base) + 64;
	snprintf(vdp1_clear_f,length,vdp1_clear_f_base,local_size_x,local_size_y);

	length = sizeof(vdp1_clear_mesh_f_base) + 64;
	snprintf(vdp1_clear_mesh_f,length,vdp1_clear_mesh_f_base,local_size_x,local_size_y);

	length = sizeof(vdp1_start_f_base) + 64;
	snprintf(vdp1_start_f,length,vdp1_start_f_base,local_size_x,local_size_y);

	length = sizeof(vdp1_start_end_base) + 64;
	snprintf(vdp1_start_end,length,vdp1_start_end_base,WORKSIZE_L,WORKSIZE_P);

  int am = sizeof(vdp1cmd_struct) % 16;
  tex_width = width;
  tex_height = height;
	tex_ratio = (int)ratio;
  {
    /* std430 SSBO rule: each struct stride is rounded up to 16.
     * Compute separately for each struct so one change to
     * vdp1cmd_struct does not silently corrupt cmd_poly layout. */
    int am_cmd  = sizeof(vdp1cmd_struct) % 16;
    int am_poly = sizeof(cmd_poly)       % 16;
    struct_size      = sizeof(vdp1cmd_struct) + (am_cmd  ? 16 - am_cmd  : 0);
    struct_line_size = sizeof(cmd_poly)       + (am_poly ? 16 - am_poly : 0);
  }

  work_groups_x = _Ygl->vdp1width / local_size_x;
  work_groups_y = _Ygl->vdp1height / local_size_y;
  generateComputeBuffer(_Ygl->vdp1width, _Ygl->vdp1height);
  /* the sources above are ready: build the programs now rather than in the
     middle of a frame (see vdp1_start_program) */
  vdp1_compute_warmup();
	return;
}

int get_vdp1_tex(int id) {
	glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
	return compute_tex[id];
}

int get_vdp1_mesh(int id) {
	return mesh_tex[id];
}
void vdp1_compute(vdp1cmd_struct* cmd, point tl, point br) {
  GLuint error;
	int progId = getProgramId();

	vdp1_get_program(progId);

	VDP1CPRINT("Draw VDP1 on %d\n", _Ygl->drawframe);
	if (oldProg != progId) {
		// 	Might be some stuff to clean
		oldProg = progId;
		if (VIDCore->startVdp1Render) VIDCore->startVdp1Render();
	}

	glUniform2i(10, tl.x, tl.y);
	if (Vdp1External.updateVdp1Ram != 0) {
     /* Ensure the previous dispatch has finished reading ssbo_cmd_list_
      * before we overwrite it.  GL 4.3 §2.2.2: SSBO writes require an
      * explicit barrier. */
		glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);		
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_vdp1ram_);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, vdp1Ram_update_start, vdp1Ram_update_end-vdp1Ram_update_start, (void*)&Vdp1Ram[vdp1Ram_update_start]);
		vdp1Ram_update_start = 0x80000;
		vdp1Ram_update_end = 0x0;
		Vdp1External.updateVdp1Ram = 0;
	}

	glBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo_cmd_list_);
	glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(vdp1cmd_struct), (void*)cmd);

	int wx = ((br.x-tl.x+1)+local_size_x-1)/local_size_x;
	int wy = ((br.y-tl.y+1)+local_size_y-1)/local_size_y;

  glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
  glDispatchCompute(wx, wy, 1); //might be better to launch only the right number of workgroup
  ErrorHandle("glDispatchCompute");
  vdp1_batch_flush();

  return;
}

/* Full release, called from YglDeInit while the GL context is current. The
   names must be forgotten: they belong to this context, and generateComputeBuffer
   would otherwise delete whatever reuses them in the next one. */
void vdp1_compute_reset(void);
void vdp1_compute_deinit(void) {
	GLuint *buffers[] = { &ssbo_cmd_list_, &ssbo_vdp1ram_, &ssbo_vdp1access_, &ssbo_cmd_line_list_ };

	vdp1_compute_reset();
	glDeleteTextures(2, compute_tex);
	glDeleteTextures(2, mesh_tex);
	compute_tex[0] = compute_tex[1] = 0;
	mesh_tex[0] = mesh_tex[1] = 0;
	for (int i = 0; i < (int)(sizeof(buffers)/sizeof(buffers[0])); i++) {
		glDeleteBuffers(1, buffers[i]);
		*buffers[i] = 0;
	}
}

void vdp1_compute_reset(void) {
	for(int i = 0; i<NB_PRG; i++) {
		if(prg_vdp1[i] != 0) {
			if (prg_vdp1_pending_shader[i] != 0) {
				/* started by vdp1_compute_warmup and never used */
				glDetachShader(prg_vdp1[i], prg_vdp1_pending_shader[i]);
				glDeleteShader(prg_vdp1_pending_shader[i]);
				prg_vdp1_pending_shader[i] = 0;
			}
			glDeleteProgram(prg_vdp1[i]);
			prg_vdp1[i] = 0;
		}
	}
	oldProg = -1;
}
