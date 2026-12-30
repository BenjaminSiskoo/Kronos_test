/*  Copyright 2005-2006 Guillaume Duhamel
    Copyright 2005-2006 Theo Berkau
    Copyright 2011-2015 Shinya Miyamoto(devmiyax)

    This file is part of Yabause.

    Yabause is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    Yabause is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Yabause; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/


//#ifdef __ANDROID__
#include <stdlib.h>
#include <math.h>
#include "ygl.h"
#include "yui.h"
#include "vidshared.h"
#include "bicubic_shader.h"
#include "scanline_shader.h"
#include "embellish_shader.h"
#include "crt_cgwg_shader.h"
#include "crt_geom_shader.h"
#include "crt_lottes_shader.h"
#include "cellshading_shader.h"
#include "common_glshader.h"
#ifndef __LIBRETRO__
#include "ogl_userfx.h"
#endif

#undef YGLLOG
#define YGLLOG //YuiMsg

#define ALIGN(A,B) (((A)%(B))? A + (B - ((A)%(B))) : A)

static int saveFB;
static void Ygl_useTmpBuffer();
static void Ygl_releaseTmpBuffer(void);
int YglBlitMosaic(u32 srcTexture, float w, float h, float * matrix, int * mosaic);
int YglBlitPerLineAlpha(u32 srcTexture, float w, float h, float * matrix, u32 perline);

extern int GlHeight;
extern int GlWidth;

static YglVdp1CommonParam _ids[PG_MAX] = { 0 };
extern void vdp1_compute_reset(void);

static void Ygl_printShaderError( GLuint shader )
{
  GLsizei bufSize;

  glGetShaderiv(shader, GL_INFO_LOG_LENGTH , &bufSize);

  if (bufSize > 1) {
    GLchar *infoLog;

    infoLog = (GLchar *)malloc(bufSize);
    if (infoLog != NULL) {
      GLsizei length;
      glGetShaderInfoLog(shader, bufSize, &length, infoLog);
      YuiMsg("Shaderlog:\n%s\n", infoLog);
      free(infoLog);
    }
  }
}
/*------------------------------------------------------------------------------------
 *  Normal Draw
 * ----------------------------------------------------------------------------------*/
const GLchar Yglprg_normal_v[] =
      SHADER_VERSION
      "uniform mat4 u_mvpMatrix;    \n"
      "layout (location = 0) in vec4 a_position;   \n"
      "layout (location = 1) in vec4 a_texcoord;   \n"
      "out  highp vec4 v_texcoord;     \n"
      "void main()       \n"
      "{ \n"
      "   gl_Position = a_position*u_mvpMatrix; \n"
      "   v_texcoord  = a_texcoord; \n"
      "} ";
const GLchar * pYglprg_vdp2_normal_v[] = {Yglprg_normal_v, NULL};

const GLchar Yglprg_normal_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float;\n"
"precision highp int;\n"
"#endif\n"
"in vec4 v_texcoord;\n"
"uniform highp sampler2D s_texture;\n"
"out vec4 fragColor;\n"
"void main()   \n"
"{  \n"
"  fragColor = texelFetch( s_texture, ivec2(v_texcoord.xy),0 );\n"
"}  \n";

const GLchar * pYglprg_vdp2_normal_f[] = {Yglprg_normal_f, NULL};
static int id_normal_s_texture = -1;
static int id_normal_matrix = -1;


int Ygl_uniformNormal(void * p, YglTextureManager *tm, Vdp2 *varVdp2Regs, int id)
{

  YglProgram * prg;
  prg = (YglProgram*)p;
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glUniform1i(id_normal_s_texture, 0);
  return 0;
}

int Ygl_cleanupNormal(void * p, YglTextureManager *tm)
{
  YglProgram * prg;
  prg = (YglProgram*)p;
  return 0;
}


//---------------------------------------------------------
// Draw pxels refering color ram
//---------------------------------------------------------

const GLchar Yglprg_normal_cram_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float;\n"
"precision highp int;\n"
"#endif\n"
"in vec4 v_texcoord;\n"
"uniform float u_emu_height;\n"
"uniform float u_vheight; \n"
"uniform float u_vwidth; \n"
"uniform float u_hratio; \n"
"uniform int u_interlace;\n"
"uniform int u_frame;\n"
"uniform highp sampler2D s_texture;\n"
"uniform sampler2D s_color;\n"
"uniform sampler2D s_color_map;\n"
"out vec4 fragColor;\n"
"int getColorLine(int line){\n"
"  vec4 val = texelFetch(s_color_map, ivec2(line, 0), 0);\n"
"  return (int(val.g*255.0)<<8)|int(val.r*255.0);\n"
"}\n"
"void main()\n"
"{\n"
"  ivec2 linepos; \n "
"  linepos.y = 0; \n "
"  linepos.x = int( (u_vheight-gl_FragCoord.y) * u_emu_height);\n"
"  ivec2 pos = ivec2(v_texcoord.xy);\n"
// "  if (u_interlace != 0) {\n"
// // "    pos.x = int(v_texcoord.x);\n"
// // "    pos.y = int(floor((v_texcoord.y*2.0+u_frame)/u_scale.y));\n"
// "    pos.y = (int(v_texcoord.y)&(~0x1))+u_frame;\n"
// "  }\n"
"  vec4 txindex = texelFetch( s_texture, pos ,0 );\n"
"  if(txindex.a == 0.0) { discard; }\n"
"  int msb = int(txindex.b * 255.0)&0x1; \n"
"  int tx = int(txindex.g*255.0)<<8 | int(txindex.r*255.0);\n"
"  int ty = getColorLine(int(float(linepos.x)/u_hratio));\n"
"  fragColor = texelFetch( s_color,  ivec2( tx , ty )  , 0 );\n"
"  int blue = int(fragColor.b * 255.0) & 0xFE;\n"
"  fragColor.b = float(blue|msb)/255.0;\n" //Blue LSB bit is used for special color calculation
"  fragColor.a = txindex.a; \n"
// "  if (u_interlace != 0) fragColor.g = (float(pos.y))/255.0;\n"
// "  if (u_interlace != 0) fragColor.b = (float(v_texcoord.y))/255.0;\n"
"}\n";


const GLchar * pYglprg_normal_cram_f[] = { Yglprg_normal_cram_f, NULL };
static int id_normal_cram_s_texture = -1;
static int id_normal_cram_emu_height = -1;
static int id_normal_cram_vdp2_hratio = -1;
static int id_normal_cram_vdp2_interlace = -1;
static int id_normal_cram_vdp2_frame = -1;
static int id_normal_cram_emu_width = -1;
static int id_normal_cram_vheight = -1;
static int id_normal_cram_vwidth = -1;
static int id_normal_cram_s_color = -1;
static int id_normal_cram_s_color_map = -1;
static int id_normal_cram_matrix = -1;


int Ygl_uniformNormalCram(void * p, YglTextureManager *tm, Vdp2 *varVdp2Regs, int id)
{

  YglProgram * prg;
  prg = (YglProgram*)p;
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glUniform1i(id_normal_cram_s_texture, 0);
  glUniform1i(id_normal_cram_s_color, 1);
  glUniform1i(id_normal_cram_s_color_map, 2);
  glUniform1f(id_normal_cram_vdp2_hratio, (float)_Ygl->vdp2hdensity);
  glUniform1i(id_normal_cram_vdp2_interlace, (_Ygl->interlace==DOUBLE_INTERLACE)?1:0);
  glUniform1i(id_normal_cram_vdp2_frame, ((varVdp2Regs->TVSTAT>>1)&0x1)==1);
  if ((id == RBG0)||(id == RBG1)){
    glUniform1f(id_normal_cram_emu_height, (float)_Ygl->rheight / (float)_Ygl->height);
    glUniform1f(id_normal_cram_emu_width, (float)_Ygl->rwidth /(float)_Ygl->width);
    glUniform1f(id_normal_cram_vheight, (float)_Ygl->height);
    glUniform1f(id_normal_cram_vwidth, (float)_Ygl->width);
  } else {
    glUniform1f(id_normal_cram_emu_height, 1.0f);
    glUniform1f(id_normal_cram_emu_width, 1.0f);
    glUniform1f(id_normal_cram_vheight, (float)_Ygl->rheight);
    glUniform1f(id_normal_cram_vwidth, (float)_Ygl->rwidth);
  }
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_tex);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_map_tex);
  return 0;
}

int Ygl_cleanupNormalCram(void * p, YglTextureManager *tm)
{
  YglProgram * prg;
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, 0);
  prg = (YglProgram*)p;
  return 0;
}

const GLchar Yglprg_normal_cram_addcol_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float;\n"
"precision highp int;\n"
"#endif\n"
"in vec4 v_texcoord;\n"
"uniform highp sampler2D s_texture;\n"
"uniform sampler2D s_color;\n"
"uniform sampler2D s_color_map;\n"
"out vec4 fragColor;\n"
"int getColorLine(int line){\n"
"  vec4 val = texelFetch(s_color_map, ivec2(line, 0), 0);\n"
"  return (int(val.g*255.0)<<8)|int(val.r*255.0);\n"
"}\n"
"void main()\n"
"{\n"
"  vec4 txindex = texelFetch( s_texture, ivec2(int(v_texcoord.x),int(v_texcoord.y)) ,0 );\n"
"  if(txindex.a == 0.0) { discard; }\n"
"  vec4 fragColor = texelFetch( s_color,  ivec2( ( int(txindex.g*255.0)<<8 | int(txindex.r*255.0)) , getColorLine(0) )  , 0 );\n"
"  fragColor.a = txindex.a;\n"
"}\n";

const GLchar * pYglprg_normal_cram_addcol_f[] = { Yglprg_normal_cram_addcol_f, NULL };
static int id_normal_cram_s_texture_addcol = -1;
static int id_normal_cram_s_color_addcol = -1;
static int id_normal_cram_s_color_map_addcol = -1;
static int id_normal_cram_matrix_addcol = -1;


int Ygl_uniformAddColCram(void * p, YglTextureManager *tm, Vdp2 *varVdp2Regs, int id)
{

  YglProgram * prg;
  prg = (YglProgram*)p;
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glUniform1i(id_normal_cram_s_texture_addcol, 0);
  glUniform1i(id_normal_cram_s_color_addcol, 1);
  glUniform1i(id_normal_cram_s_color_map_addcol, 2);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_tex);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_map_tex);
  return 0;
}

static void Ygl_useTmpBuffer(){
  float col[4] = {0.0f,0.0f,0.0f,0.0f};
  // Create Screen size frame buffer
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &saveFB);
  if (_Ygl->tmpfbo == 0) {

    GLuint error;
    glGenTextures(1, &_Ygl->tmpfbotex);
    glBindTexture(GL_TEXTURE_2D, _Ygl->tmpfbotex);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, _Ygl->rwidth, _Ygl->rheight, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &_Ygl->tmpfbo);
    glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->tmpfbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _Ygl->tmpfbotex, 0);
  }
  // bind Screen size frame buffer
  else{
    glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->tmpfbo);
    glClearBufferfv(GL_COLOR, 0, col);
  }
}

static void Ygl_releaseTmpBuffer(void) {
  glBindFramebuffer(GL_FRAMEBUFFER, saveFB);
}

/* Allocate (or resize) the upscale target to outw x outh.
 * The upscale output size now depends on the filter: an integer factor of
 * the Saturn resolution (HQ4x, xBRZ, Scale3x/4x), the composed texture size
 * (Sharpen) or the output viewport size (FSR), see YglUpscaleGetOutputSize().
 * Returns 0 on success. */
static int upfbo_w = 0;
static int upfbo_h = 0;
int Ygl_useUpscaleBuffer(int outw, int outh){
  if ((outw <= 0) || (outh <= 0)) return -1;
  if (_Ygl->upfbo == 0) {
    glGenTextures(1, &_Ygl->upfbotex);
    glBindTexture(GL_TEXTURE_2D, _Ygl->upfbotex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, outw, outh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &_Ygl->upfbo);
    glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->upfbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _Ygl->upfbotex, 0);
    upfbo_w = outw;
    upfbo_h = outh;
  }
  else if ((upfbo_w != outw) || (upfbo_h != outh)) {
    /* Window resized (FSR) or Saturn resolution changed: redefine the
     * storage of the attached texture, the FBO keeps its attachment. */
    glBindTexture(GL_TEXTURE_2D, _Ygl->upfbotex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, outw, outh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    upfbo_w = outw;
    upfbo_h = outh;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->upfbo);
  return 0;
}

/*------------------------------------------------------------------------------------
*  Mosaic Draw
* ----------------------------------------------------------------------------------*/
int Ygl_uniformMosaic(void * p, YglTextureManager *tm, Vdp2 *varVdp2Regs, int id)
{
  YglProgram * prg;
  prg = (YglProgram*)p;

  Ygl_useTmpBuffer();
  glViewport(0, 0, _Ygl->rwidth, _Ygl->rheight);
  glScissor(0, 0, _Ygl->rwidth, _Ygl->rheight);

  if (prg->prgid == PG_VDP2_MOSAIC_CRAM ) {
    glEnableVertexAttribArray(prg->vertexp);
    glEnableVertexAttribArray(prg->texcoordp);
    glUniform1i(id_normal_cram_s_texture, 0);
    glUniform1i(id_normal_cram_s_color, 1);
    glUniform1i(id_normal_cram_s_color_map, 2);

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, _Ygl->cram_map_tex);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, _Ygl->cram_tex);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tm->textureID);

  }
  else {
    glEnableVertexAttribArray(prg->vertexp);
    glEnableVertexAttribArray(prg->texcoordp);
    glUniform1i(id_normal_s_texture, 0);
    glBindTexture(GL_TEXTURE_2D, YglTM_vdp2->textureID);
  }

  return 0;
}

int Ygl_cleanupMosaic(void * p, YglTextureManager *tm)
{
  YglProgram * prg;
  prg = (YglProgram*)p;

  // Bind Default frame buffer
  Ygl_releaseTmpBuffer();

  // Restore Default Matrix
  glViewport(_Ygl->m_viewport[0], _Ygl->m_viewport[1], _Ygl->m_viewport[2], _Ygl->m_viewport[3]);
  glScissor(_Ygl->m_viewport[0], _Ygl->m_viewport[1], _Ygl->m_viewport[2], _Ygl->m_viewport[3]);

  // call blit method
  YglBlitMosaic(_Ygl->tmpfbotex, _Ygl->rwidth, _Ygl->rheight, prg->matrix, prg->mosaic);

  glBindTexture(GL_TEXTURE_2D, tm->textureID);

  return 0;
}

/*------------------------------------------------------------------------------------
 *  VDP2 Draw Frame buffer Operation
 * ----------------------------------------------------------------------------------*/

typedef struct  {
  int idvdp1FrameBuffer;
  int idvdp1Mesh;
  int idvdp2regs;
  int idcram;
  int idcram_map;
} DrawFrameBufferUniform;

#define MAX_FRAME_BUFFER_UNIFORM (BLIT_TEXTURE_NB_PROG)

DrawFrameBufferUniform g_draw_framebuffer_uniforms[MAX_FRAME_BUFFER_UNIFORM];

const GLchar Yglprg_vdp1_drawfb_v[] =
      SHADER_VERSION
      "layout (location = 0) in vec2 a_position;   \n"
      "layout (location = 1) in vec2 a_texcoord;   \n"
      "out vec2 v_texcoord;     \n"
      "void main()       \n"
      "{ \n"
      " gl_Position = vec4(a_position.x, a_position.y, 0.0, 1.0); \n"
      " v_texcoord  = a_texcoord; \n"
      "} ";
const GLchar * pYglprg_vdp2_blit_v[] = {Yglprg_vdp1_drawfb_v, NULL};

/*
+-+-+-+-+-+-+-+-+
|S|C|A|A|A|P|P|P|
+-+-+-+-+-+-+-+-+
S show flag
C index or direct color
A alpha index
P priority

refrence:
  hard/vdp2/hon/p09_10.htm
  hard/vdp2/hon/p12_14.htm#CCCTL_

*/
#define COMMON_START "\
in vec2 v_texcoord; \n \
out vec4 finalColor; \n \
uniform sampler2D s_back;  \n \
uniform sampler2D s_lncl;  \n \
uniform sampler2D s_lncl_off_rgb0;  \n \
uniform sampler2D s_lncl_off_rgb1;  \n \
uniform sampler2D s_vdp1FrameBuffer;\n \
uniform sampler2D s_vdp1Mesh;\n \
uniform sampler2D s_win0;  \n \
uniform sampler2D s_win1;  \n \
uniform sampler2D s_color; \n \
uniform sampler2D s_color_map; \n \
uniform sampler2D s_vdp2reg; \n \
uniform sampler2D s_perline; \n \
uniform float u_emu_height;\n \
uniform float u_vdp2_h_density;\n \
uniform vec2 u_emu_vdp1_ratio;\n \
uniform float u_emu_vdp2_width;\n \
uniform float u_vheight; \n \
uniform vec2 vdp1Ratio; \n \
uniform int ram_mode; \n \
uniform int extended_cc; \n \
uniform int u_lncl;  \n \
uniform int isRGB; \n \
uniform int special_monitor; \n \
uniform int isBlur; \n \
uniform int isShadow; \n \
uniform int is_perline[8];\n \
uniform int mode[7];  \n \
uniform int is_lncl_off[6]; \n \
uniform int use_sp_win; \n \
uniform int sp_win_bit; \n \
uniform int use_trans_shadow; \n \
uniform ivec2 tvSize;\n \
uniform int win_s; \n \
uniform int win_s_mode; \n \
uniform int win0; \n \
uniform int win0_mode; \n \
uniform int win1; \n \
uniform int win1_mode; \n \
uniform int win_op; \n \
uniform int win_all; \n \
uniform int nbFrame; \n \
uniform int u_field_weave; \n \
uniform int u_vdp1_rot; \n \
uniform mat4 rotVdp1Odd; \n \
uniform mat4 rotVdp1Even; \n \
uniform vec2 vdp1ShiftOdd; \n \
uniform vec2 vdp1ShiftEven; \n \
uniform vec2 vdp1Shift; \n \
uniform mat4 rotVdp1; \n \
int PosY = int(gl_FragCoord.y);\n \
int PosX = int(gl_FragCoord.x);\n \
ivec2 getFBCoord() {\n \
 vec4 scaledPos = gl_FragCoord;\n \
 scaledPos.xy *= u_emu_vdp1_ratio;\n \
 if (u_vdp1_rot != 0) {\n \
  vec2 pix = floor(scaledPos.xy);\n \
  vec4 emuPos = vec4(floor(pix / vdp1Ratio), 0.0, 1.0);\n \
  mat4 R = rotVdp1;\n \
  vec2 S = vdp1Shift;\n \
  if (u_field_weave != 0) {\n \
   if ((int(floor(pix.y * 2.0 / vdp1Ratio.y)) & 1) == 0) { R = rotVdp1Odd; S = vdp1ShiftOdd; }\n \
   else { R = rotVdp1Even; S = vdp1ShiftEven; }\n \
  }\n \
  vec2 fbEmu = floor((R*emuPos).xy + S);\n \
  return ivec2(fbEmu*vdp1Ratio + floor(vdp1Ratio*0.5));\n \
 }\n \
 return ivec2((rotVdp1*scaledPos).xy+vdp1Shift*vdp1Ratio) ;\n \
"

#define SAMPLER_TEX(ID) "\
uniform sampler2D s_texture"Stringify(ID)";\n \
"
//--------------------------------------------------------------------------------------------------------------
static const char vdp2blit_gl_start_f_6[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
SAMPLER_TEX(1)
SAMPLER_TEX(2)
SAMPLER_TEX(3)
SAMPLER_TEX(4)
SAMPLER_TEX(5)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_5[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
SAMPLER_TEX(1)
SAMPLER_TEX(2)
SAMPLER_TEX(3)
SAMPLER_TEX(4)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_4[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
SAMPLER_TEX(1)
SAMPLER_TEX(2)
SAMPLER_TEX(3)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_3[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
SAMPLER_TEX(1)
SAMPLER_TEX(2)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_2[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
SAMPLER_TEX(1)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_1[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
SAMPLER_TEX(0)
COMMON_START
"}\n";

static const char vdp2blit_gl_start_f_0[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
#ifdef DEBUG_BLIT
"out vec4 topColor; \n"
"out vec4 secondColor; \n"
"out vec4 thirdColor; \n"
"out vec4 fourthColor; \n"
#endif
"layout(origin_upper_left) in vec4 gl_FragCoord; \n"
COMMON_START
"}\n";

const GLchar * vdp2blit_gl_start_f[7]= {
  vdp2blit_gl_start_f_0,
  vdp2blit_gl_start_f_1,
  vdp2blit_gl_start_f_2,
  vdp2blit_gl_start_f_3,
  vdp2blit_gl_start_f_4,
  vdp2blit_gl_start_f_5,
  vdp2blit_gl_start_f_6
};

const GLchar Yglprg_vdp2_drawfb_gl_cram_f[] =
"int getVDP2Reg(int id, int line) {\n"
"  return int(texelFetch(s_vdp2reg, ivec2(id, line), 0).r*255.0);\n"
"}\n"
"FBCol getFB(int x, ivec2 addr){ \n"
"  vec4 lineCoord = vec4(gl_FragCoord.x, gl_FragCoord.y, 0.0, 0.0);\n"
"  int line = int(lineCoord.y * u_emu_height);\n";

static const GLchar vdp2blit_gl_end_f[] =
"";

static const GLchar vdp2blit_gl_final_f[] =
#ifdef DEBUG_BLIT
"  topColor = colortop;\n"
"  secondColor = colorsecond;\n"
"  thirdColor = FBTest;\n"
"  fourthColor = FBShadow;\n"
#endif
"} \n";

const GLchar * prg_input_f[PG_MAX][9];
const GLchar * prg_input_v[PG_MAX][3];

void initDrawShaderCode() {
  int nbMode = 2;
#if defined(_OGL3_)
  int maj, min;
  glGetIntegerv(GL_MAJOR_VERSION, &maj);
  glGetIntegerv(GL_MINOR_VERSION, &min);
  if ((maj <=3) && (min <=3)) {
    nbMode = 1;
  }
#endif
  initVDP2DrawCode(vdp2blit_gl_start_f, Yglprg_vdp2_drawfb_gl_cram_f, vdp2blit_gl_end_f, vdp2blit_gl_final_f);
  //VDP1 Programs
  for (int m = 0; m<nbMode; m++) {
    //Normal or tesselation mode
    for (int i = 0; i<2; i++) {
       // MSB or not MSB
      for (int j = 0; j<3; j++) {
       // Mesh, Mesh improve or None
        for (int k = 0; k<2; k++) {
          //SPD or not
          for (int k1 = 0; k1<2; k1++) {
            //END code or not
            for (int l = 0; l<14; l++) {
              //7 color calculation mode
              int index = l+14*(k1+2*(k+2*(j+3*(i+2*m))));
            }
          }
        }
      }
    }
  }
}

int YglInitDrawFrameBufferShaders(int id, int CS) {
 //printf ("Use prog %d\n", id); //16
 int arrayid = id-PG_VDP2_DRAWFRAMEBUFF_NONE;
 //printf ("getArray %d\n", arrayid); //16
  compileVDP2Prog(id, pYglprg_vdp2_blit_v, CS);
  if ( arrayid < 0 || arrayid >= MAX_FRAME_BUFFER_UNIFORM) {
    abort();
  }
  g_draw_framebuffer_uniforms[arrayid].idvdp1FrameBuffer = glGetUniformLocation(_prgid[id], (const GLchar *)"s_vdp1FrameBuffer");
  g_draw_framebuffer_uniforms[arrayid].idvdp1Mesh = glGetUniformLocation(_prgid[id], (const GLchar *)"s_vdp1Mesh");
  g_draw_framebuffer_uniforms[arrayid].idvdp2regs = glGetUniformLocation(_prgid[id], (const GLchar *)"s_vdp2reg");
  g_draw_framebuffer_uniforms[arrayid].idcram = glGetUniformLocation(_prgid[id], (const GLchar *)"s_color");
  g_draw_framebuffer_uniforms[arrayid].idcram_map = glGetUniformLocation(_prgid[id], (const GLchar *)"s_color_map");
  return 0;
}


/*------------------------------------------------------------------------------------
*  VDP2 Draw Frame buffer Operation( Shadow drawing for ADD color mode )
* ----------------------------------------------------------------------------------*/

int Ygl_uniformVDP2DrawFramebuffer(float * offsetcol, int nb_screen, Vdp2* varVdp2Regs)
{
   int arrayid;

   int pgid = setupVDP2Prog(varVdp2Regs, nb_screen, 0);

  arrayid = pgid - PG_VDP2_DRAWFRAMEBUFF_NONE;

  if (_prgid[pgid] == 0) {
    if (YglInitDrawFrameBufferShaders(pgid, 0) != 0) {
      return -1;
    }
  }
  GLUSEPROG(_prgid[pgid]);

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glDisableVertexAttribArray(2);
  glDisableVertexAttribArray(3);

  glUniform1i(g_draw_framebuffer_uniforms[arrayid].idcram, 11);
  glActiveTexture(GL_TEXTURE11);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_tex);

  glUniform1i(g_draw_framebuffer_uniforms[arrayid].idcram_map, 20);
  glActiveTexture(GL_TEXTURE20);
  glBindTexture(GL_TEXTURE_2D, _Ygl->cram_map_tex);

  glUniform1i(g_draw_framebuffer_uniforms[arrayid].idvdp2regs, 12);
  glActiveTexture(GL_TEXTURE12);
  glBindTexture(GL_TEXTURE_2D, _Ygl->vdp2reg_tex);

  glUniform1i(g_draw_framebuffer_uniforms[arrayid].idvdp1FrameBuffer, 9);
  glUniform1i(g_draw_framebuffer_uniforms[arrayid].idvdp1Mesh, 19);
  return _prgid[pgid];
}

/*------------------------------------------------------------------------------------
 *  VDP2 Add Blend operaiotn
 * ----------------------------------------------------------------------------------*/
int Ygl_uniformAddBlend(void * p, YglTextureManager *tm, Vdp2 *varVdp2Regs, int id )
{
   glBlendFunc(GL_ONE,GL_ONE);
   return 0;
}

int Ygl_cleanupAddBlend(void * p, YglTextureManager *tm)
{
   glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
   return 0;
}

int YglProgramInit()
{
   YGLLOG("PG_VDP2_NORMAL\n");

   initDrawShaderCode();
   //
   if (YglInitShader(PG_VDP2_NORMAL, pYglprg_vdp2_normal_v, 1, pYglprg_vdp2_normal_f, 1) != 0)
      return -1;
//vdp2 normal looks not to be setup as it should
  id_normal_s_texture = glGetUniformLocation(_prgid[PG_VDP2_NORMAL], (const GLchar *)"s_texture");
  id_normal_matrix = glGetUniformLocation(_prgid[PG_VDP2_NORMAL], (const GLchar *)"u_mvpMatrix");

   YGLLOG("PG_VDP2_NORMAL_CRAM\n");

  if (YglInitShader(PG_VDP2_NORMAL_CRAM, pYglprg_vdp2_normal_v, 1, pYglprg_normal_cram_f, 1) != 0)
    return -1;

  id_normal_cram_s_texture = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"s_texture");
  id_normal_cram_s_color = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"s_color");
  id_normal_cram_s_color_map = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"s_color_map");
  id_normal_cram_matrix = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_mvpMatrix");
  id_normal_cram_emu_height = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_emu_height");
  id_normal_cram_vdp2_hratio = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_hratio");
  id_normal_cram_vdp2_interlace = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_interlace");
  id_normal_cram_vdp2_frame = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_frame");
  id_normal_cram_vheight = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_vheight");
  id_normal_cram_vwidth = glGetUniformLocation(_prgid[PG_VDP2_NORMAL_CRAM], (const GLchar *)"u_vwidth");


#if 0
  YGLLOG("PG_VDP2_MOSAIC\n");
  if (YglInitShader(PG_VDP2_MOSAIC, pYglprg_vdp1_replace_v, 1, pYglprg_mosaic_f) != 0)
    return -1;
  id_mosaic_s_texture = glGetUniformLocation(_prgid[PG_VDP2_MOSAIC], (const GLchar *)"s_texture");
  id_mosaic = glGetUniformLocation(_prgid[PG_VDP2_MOSAIC], (const GLchar *)"u_mosaic");
#endif

   _prgid[PG_VDP2_MOSAIC] = _prgid[PG_VDP2_NORMAL];

   _prgid[PG_VDP2_MOSAIC_CRAM] = _prgid[PG_VDP2_NORMAL_CRAM];

   return 0;
}

void initVDPProg(YglProgram* prog, int id) {
  int ret = -1;
  int init = 0;
  prog->vaid = 0;
  prog->id = 0;

  if (_prgid[id] == 0) {
    YuiMsg("Compile program %d\n",id);
    init = 1;
    YglInitShader(id, prg_input_v[id], 2, prg_input_f[id], 8);
  }
  if (_prgid[id] == 0) {
    YuiMsg("Prog %d is not able to compile\n", id);
    abort();
  }
  if (init == 1) {
    _ids[id].sprite = glGetUniformLocation(_prgid[id], (const GLchar *)"u_sprite");
    _ids[id].fbo = glGetUniformLocation(_prgid[id], (const GLchar *)"u_fbo");
    _ids[id].texsize = glGetUniformLocation(_prgid[id], (const GLchar *)"u_texsize");
    _ids[id].mtxModelView = glGetUniformLocation(_prgid[id], (const GLchar *)"u_mvpMatrix");
    _ids[id].tex0 = glGetUniformLocation(_prgid[id], (const GLchar *)"s_texture");
    _ids[id].vaid = glGetAttribLocation(_prgid[id], (const GLchar *)"a_grcolor");
    _ids[id].vertexp = glGetAttribLocation(_prgid[id], (const GLchar *)"a_position");
    _ids[id].texcoordp = glGetAttribLocation(_prgid[id], (const GLchar *)"a_texcoord");
    _ids[id].sysclip = glGetUniformLocation(_prgid[id], (const GLchar *)"sysClip");
  }
  prog->prgid=id;
  prog->prg=_prgid[id];
  prog->vaid = _ids[id].vaid;
  prog->mtxModelView = _ids[id].mtxModelView;
  switch(id) {
    default:
      prog->vertexp = _ids[id].vertexp;
      prog->texcoordp = _ids[id].texcoordp;
  }
  prog->ids = &_ids[id];
  // YGLLOG("Compile program %d success\n",id);
}

int YglProgramChange( YglLevel * level, int prgid )
{
   YglProgram* tmp;
   YglProgram* current;

   if( level->prgcurrent >= level->prgcount)
   {
      level->prgcount++;
      tmp = (YglProgram*)malloc(sizeof(YglProgram)*level->prgcount);
      if( tmp == NULL ) return -1;
      memset(tmp,0,sizeof(YglProgram)*level->prgcount);
      memcpy(tmp,level->prg,sizeof(YglProgram)*(level->prgcount-1));
      free(level->prg);
      level->prg = tmp;

      level->prg[level->prgcurrent].currentQuad = 0;

      level->prg[level->prgcurrent].maxQuad = 12*64;
      if ((level->prg[level->prgcurrent].quads = (float *) malloc(level->prg[level->prgcurrent].maxQuad * sizeof(float))) == NULL)
         return -1;

      if ((level->prg[level->prgcurrent].textcoords = (float *) malloc(level->prg[level->prgcurrent].maxQuad * sizeof(float) * 2)) == NULL)
         return -1;

       if ((level->prg[level->prgcurrent].vertexAttribute = (float *) malloc(level->prg[level->prgcurrent].maxQuad * sizeof(float)*2)) == NULL)
         return -1;
   }
   current = &level->prg[level->prgcurrent];
   current->systemClipX2 = Vdp1Regs->systemclipX2;
   current->systemClipY2 = Vdp1Regs->systemclipY2;
   initVDPProg(current, prgid);

   if (prgid == PG_VDP2_NORMAL)
   {
     current->setupUniform = Ygl_uniformNormal;
     current->cleanupUniform = Ygl_cleanupNormal;
     current->vertexp = 0;
     current->texcoordp = 1;
     current->mtxModelView = id_normal_matrix;
   }
   else if (prgid == PG_VDP2_NORMAL_CRAM)
   {
     current->setupUniform = Ygl_uniformNormalCram;
     current->cleanupUniform = Ygl_cleanupNormalCram;
     current->vertexp = 0;
     current->texcoordp = 1;
     current->mtxModelView = id_normal_cram_matrix;

   }
   else if (prgid == PG_VDP2_MOSAIC)
   {
     current->setupUniform = Ygl_uniformMosaic;
     current->cleanupUniform = Ygl_cleanupMosaic;
     current->vertexp = 0;
     current->texcoordp = 1;
     current->mtxModelView = id_normal_matrix;

   }
   else if (prgid == PG_VDP2_MOSAIC_CRAM)
   {
     current->setupUniform = Ygl_uniformMosaic;
     current->cleanupUniform = Ygl_cleanupMosaic;
     current->vertexp = 0;
     current->texcoordp = 1;
     current->mtxModelView = id_normal_cram_matrix;
   }
   return 0;

}

//----------------------------------------------------------------------------------------
static int clear_prg = -1;

static const char vclear_img[] =
  SHADER_VERSION
  "layout (location = 0) in vec2 aPosition;   \n"
  "  \n"
  " void main(void) \n"
  " { \n"
  " gl_Position = vec4(aPosition.x, aPosition.y, 0.0, 1.0); \n"
  " } \n";


static const char fclear_img[] =
  SHADER_VERSION
  "#ifdef GL_ES\n"
  "precision highp float;       \n"
  "#endif\n"
  "layout(origin_upper_left) in vec4 gl_FragCoord; \n"
  "uniform sampler2D u_Clear;     \n"
  "out vec4 fragColor; \n"
  "void main()   \n"
  "{  \n"
  "    ivec2 linepos; \n"
  "    linepos.y = 0; \n"
  "    linepos.x = int(gl_FragCoord.y);\n"
  "    vec4 texColor = texelFetch( u_Clear, linepos, 0 );\n"
  "    // On s'assure que l'alpha est bien transmis\n"
  "    fragColor = texColor;\n"
  "} \n";;

int YglDrawBackScreen() {

  float const vertexPosition[] = {
    1.0f, -1.0f,
    -1.0f, -1.0f,
    1.0f, 1.0f,
    -1.0f, 1.0f };

  if (clear_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;

    const GLchar * vclear_img_v[] = { vclear_img, NULL };
    const GLchar * fclear_img_v[] = { fclear_img, NULL };

    clear_prg = glCreateProgram();
    if (clear_prg == 0){
      clear_prg = -1;
      return -1;
    }

    YGLLOG("DRAW_BACK_SCREEN\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, vclear_img_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      clear_prg = -1;
      return -1;
    }
    glShaderSource(fshader, 1, fclear_img_v, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      clear_prg = -1;
      return -1;
    }

    glAttachShader(clear_prg, vshader);
    glAttachShader(clear_prg, fshader);
    glLinkProgram(clear_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(clear_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(clear_prg);
      clear_prg = -1;
      return -1;
    }

    GLUSEPROG(clear_prg);
    glUniform1i(glGetUniformLocation(clear_prg, "u_Clear"), 0);
  }
  else{
    GLUSEPROG(clear_prg);
  }
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, _Ygl->back_tex);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  glDisableVertexAttribArray(0);

  return 0;
}

//----------------------------------------------------------------------------------------
static int fill_prg = -1;

static const char vfill_img[] =
  SHADER_VERSION
  "layout (location = 0) in vec2 a_position;   \n"
  "layout (location = 1) in vec2 a_texcoord;   \n"
  "out vec2 v_texcoord;     \n"
  "void main()       \n"
  "{ \n"
  " gl_Position = vec4(a_position.x, a_position.y, 0.0, 1.0); \n"
  " v_texcoord  = a_texcoord; \n"
  "} \n";


static const char ffill_img[] =
  SHADER_VERSION
  "#ifdef GL_ES\n"
  "precision highp float;       \n"
  "#endif\n"
  "layout(origin_upper_left) in vec4 gl_FragCoord; \n"
  "uniform sampler2D u_Fill;     \n"
  "in vec2 v_texcoord;     \n"
  "out vec4 fragColor; \n"
  "void main()   \n"
  "{  \n"
  "  fragColor = texture(u_Fill, v_texcoord);\n"
  "} \n";


int YglFillWithBackScreen() {

  float const vertexPosition[] = {
    1.0f, -1.0f,
    -1.0f, -1.0f,
    1.0f, 1.0f,
    -1.0f, 1.0f };
  float const textureCoord[] = {
    1.0f, 0.0f,
    0.0f, 0.0f,
    1.0f, 1.0f,
    0.0f, 1.0f
  };

  if (fill_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;

    const GLchar * vfill_img_v[] = { vfill_img, NULL };
    const GLchar * ffill_img_v[] = { ffill_img, NULL };

    fill_prg = glCreateProgram();
    if (fill_prg == 0){
      fill_prg = -1;
      return -1;
    }

    YGLLOG("DRAW_BACK_SCREEN\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, vfill_img_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      clear_prg = -1;
      return -1;
    }
    glShaderSource(fshader, 1, ffill_img_v, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      clear_prg = -1;
      return -1;
    }

    glAttachShader(fill_prg, vshader);
    glAttachShader(fill_prg, fshader);
    glLinkProgram(fill_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(fill_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(fill_prg);
      fill_prg = -1;
      return -1;
    }

    GLUSEPROG(fill_prg);
    glUniform1i(glGetUniformLocation(fill_prg, "u_Fill"), 0);
  }
  else{
    GLUSEPROG(fill_prg);
  }
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->textureCoord_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(textureCoord), textureCoord, GL_STREAM_DRAW);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(1);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, _Ygl->back_fbotex);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  glDisableVertexAttribArray(0);

  return 0;
}

u32 lineColOffBuf[2][704*256] = {{0},{0}};
static int lineColOffBufdirty[2] = {0};

u32 * YglGetLineColorOffsetPointer(int id, int start, int size){
  return &lineColOffBuf[id][start*_Ygl->rwidth];
}

void YglSetLineColorOffset(u32 * pbuf, int start, int size, int id){
  lineColOffBufdirty[id] = 1;
  return;
}

void YglUpdateLineColorOffset(int id){
  if (lineColOffBufdirty[id] !=0) {
    u32* buf;
    lineColOffBufdirty[id] = 0;
    glBindTexture(GL_TEXTURE_2D, _Ygl->linecolorcoef_tex[id]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, _Ygl->rwidth, _Ygl->rheight, GL_RGBA, GL_UNSIGNED_BYTE, &lineColOffBuf[id][0]);
    glBindTexture(GL_TEXTURE_2D, 0 );
  }
  return;
}

extern vdp2rotationparameter_struct  Vdp1ParaA;

int YglBlitTexture(int* prioscreens, int* modescreens, int* isRGB, int * isBlur, int* isPerline, int* isShadow, int* lncl, GetFBFunc vdp1fb, int Win_s, int Win_s_mode, int Win0, int Win0_mode, int Win1, int Win1_mode, int Win_op, int* use_lncl_off, Vdp2 *varVdp2Regs) {
  int perLine = 0;
  int nbScreen = 6;
  int vdp2blit_prg;
  int lncl_val = 0;
  int isRGB_val = 0;
  int isBlur_val = 0;
  int isShadow_val = 0;

  float const vertexPosition[] = {
    1.0, -1.0f,
    -1.0, -1.0f,
    1.0, 1.0f,
    -1.0, 1.0f };

  float const textureCoord[] = {
    1.0f, 0.0f,
    0.0f, 0.0f,
    1.0f, 1.0f,
    0.0f, 1.0f
  };
    float offsetcol[4];
    YglMatrix vdp1Mat;

    YglLoadIdentity(&vdp1Mat);
    YglUpdateLineColorOffset(0);
    YglUpdateLineColorOffset(1);

    glBindVertexArray(_Ygl->vao);

    int id = 0;
    for (int i=0; i<nbScreen; i++) {
      if (prioscreens[i] != 0) {
        id++;
      }
    }

    vdp2blit_prg = Ygl_uniformVDP2DrawFramebuffer(offsetcol, id, varVdp2Regs );


  int gltext[21] = {GL_TEXTURE0, GL_TEXTURE1, GL_TEXTURE2, GL_TEXTURE3, GL_TEXTURE4, GL_TEXTURE5, GL_TEXTURE6, GL_TEXTURE7, GL_TEXTURE8, GL_TEXTURE9, GL_TEXTURE10, GL_TEXTURE11, GL_TEXTURE12, GL_TEXTURE13, GL_TEXTURE14, GL_TEXTURE15, GL_TEXTURE16, GL_TEXTURE17, GL_TEXTURE18, GL_TEXTURE19, GL_TEXTURE20};
  int useLnclRBG0 = 0;
  int useLnclRBG1 = 0;
  for (int i = 0; i< 6; i++) {
    if (use_lncl_off[i] != 0) {
      if (use_lncl_off[i] == _Ygl->linecolorcoef_tex[0]) useLnclRBG0 |= 1;
      if (use_lncl_off[i] == _Ygl->linecolorcoef_tex[1]) useLnclRBG1 |= 1;
      use_lncl_off[i] = (use_lncl_off[i]==_Ygl->linecolorcoef_tex[0])?1:2;
    }
  }

  for(int i=0; i<7; i++) {
    if (lncl[i] != 0) lncl_val |= 1<<i;
    if (isBlur[i] != 0) isBlur_val |= 1<<i;
  }

  for(int i=0; i<7; i++) {
    if (isRGB[i] != 0) isRGB_val |= 1<<i;
    if (isShadow[i] != 0) isShadow_val |= 1<<i;
  }

#ifdef _OGL3_
#ifdef DEBUG_BLIT
    glBindFragDataLocation(vdp2blit_prg, 1, "topColor");
    glBindFragDataLocation(vdp2blit_prg, 2, "secondColor");
    glBindFragDataLocation(vdp2blit_prg, 3, "thirdColor");
    glBindFragDataLocation(vdp2blit_prg, 4, "fourthColor");
#endif
    glBindFragDataLocation(vdp2blit_prg, 0, "finalColor");
#endif
  switch(id){
    case 6:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture5"), 5);
    case 5:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture4"), 4);
    case 4:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture3"), 3);
    case 3:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture2"), 2);
    case 2:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture1"), 1);
    case 1:
      glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_texture0"), 0);
    default:
      break;
  }
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_back"), 7);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_lncl"), 8);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_win0"), 14);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_win1"), 15);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_perline"), 16);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_lncl_off_rgb0"), 17);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "s_lncl_off_rgb1"), 18);
  glUniform1f(glGetUniformLocation(vdp2blit_prg, "u_emu_height"),(float)_Ygl->rheight / (float)_Ygl->height);
  glUniform1f(glGetUniformLocation(vdp2blit_prg, "u_vdp2_h_density"), _Ygl->vdp2hdensity);
  YGLLOG("All: \n\
    rheight %d\n\
    height %d\n\
    vdp1 height %d\n \
    vdp1 Ratio %f\n\
    vdp1hdensity %f\n\
    vdp2hdensity %f\n\
    ",
    _Ygl->rheight,
    _Ygl->height,
    _Ygl->vdp1height,
    _Ygl->vdp1ratio,
    _Ygl->vdp1hdensity,
    _Ygl->vdp2hdensity
    );
  YGLLOG("result => %f\n", _Ygl->vdp1ratio*_Ygl->vdp1hdensity/_Ygl->vdp2hdensity * (float)_Ygl->rheight/(float)_Ygl->height);

  glUniform2f(glGetUniformLocation(vdp2blit_prg, "u_emu_vdp1_ratio"),
    _Ygl->vdp1ratio*_Ygl->vdp1wdensity/_Ygl->vdp2wdensity * (float)_Ygl->rwidth/(float)_Ygl->width,
    _Ygl->vdp1ratio*_Ygl->vdp1hdensity/_Ygl->vdp2hdensity * (float)_Ygl->rheight/(float)_Ygl->height
  );
  glUniform1f(glGetUniformLocation(vdp2blit_prg, "u_emu_vdp2_width"),(float)(_Ygl->width) / (float)(_Ygl->rwidth));
  glUniform1f(glGetUniformLocation(vdp2blit_prg, "u_vheight"), (float)_Ygl->height);
  glUniform2f(glGetUniformLocation(vdp2blit_prg, "vdp1Ratio"), _Ygl->vdp1ratio, _Ygl->vdp1ratio);//((float)_Ygl->rwidth*(float)_Ygl->vdp1ratio * (float)_Ygl->vdp1wdensity)/((float)_Ygl->vdp1width*(float)_Ygl->vdp2wdensity), ((float)_Ygl->rheight*(float)_Ygl->vdp1ratio * (float)_Ygl->vdp1hdensity)/((float)_Ygl->vdp1height * (float)_Ygl->vdp2hdensity));
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "ram_mode"), Vdp2Internal.ColorMode);
  /* VDP2 Manual ST-058-R2 §12.1 Table 12.1 (p.236): color calculation is only
   * unrestricted in Normal TV mode. TVMD HRESO (bits 2-0): 000/001 = Normal
   * (320/352); bit1 => Hi-Res (640/704), bit2 => Exclusive monitor. So the
   * non-Normal (restricted) modes are exactly (TVMD & 0x6) != 0. */
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "special_monitor"), ((varVdp2Regs->TVMD & 0x6) != 0) );
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "extended_cc"), ((varVdp2Regs->CCCTL & 0x8400) == 0x400) );
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "u_lncl"),lncl_val); //_Ygl->prioVa
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "isRGB"), isRGB_val);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "isBlur"), isBlur_val);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "isShadow"), isShadow_val);
  glUniform1iv(glGetUniformLocation(vdp2blit_prg, "is_perline"), 8, isPerline);
  glUniform1iv(glGetUniformLocation(vdp2blit_prg, "mode"), 7, modescreens);
  glUniform1iv(glGetUniformLocation(vdp2blit_prg, "is_lncl_off"), 6, use_lncl_off);
  /* ST-058-R2 : la sprite window n'agit qu'en mode couleur sprite 0
   * (SPCTL : SPWINEN bit 4, SPCLMD bit 5). */
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "use_sp_win"), ((varVdp2Regs->SPCTL & 0x30) == 0x10));
  /* Bit SPWINEN seul : en mode RGB + palette (SPCLMD = 1) la fenetre reste
   * inactive, mais le point 8000h des types 2-7 demeure transparent. */
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "sp_win_bit"), (varVdp2Regs->SPCTL >> 4) & 0x1);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "use_trans_shadow"), ((varVdp2Regs->SDCTL>>8)&0x1));
  glUniform2i(glGetUniformLocation(vdp2blit_prg, "tvSize"), (int)(_Ygl->rwidth*_Ygl->vdp1wdensity/_Ygl->vdp2wdensity), (int)(_Ygl->rheight*_Ygl->vdp1hdensity/_Ygl->vdp2hdensity));

  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win_s"), Win_s);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win_s_mode"), Win_s_mode);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win0"), Win0);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win0_mode"), Win0_mode);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win1"), Win1);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win1_mode"), Win1_mode);
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win_op"), Win_op);
  /* ST-058-R2 p.193: layers whose whole screen is window area (LOG=1, no
   * window enabled). Bit layout identical to win_op. */
  glUniform1i(glGetUniformLocation(vdp2blit_prg, "win_all"), _Ygl->win_all_draw);

  /* Entrelace simple densite (TVMD.LSMD = 2), resolution interne >= 2x :
   * les deux champs sont affiches ensemble, comme sur un televiseur, avec
   * deux demi-lignes par ligne emulee. Le champ IMPAIR occupe la
   * demi-ligne du haut (ST-058-R2 tableau 2.4 : en double densite VCT0 = 0
   * designe le champ impair, soit les lignes paires 0, 2, 4... ; Mednafen,
   * vdp2.c : ligne de sortie = (ligne << 1) | SurfInterlaceField avec
   * SurfInterlaceField = !Odd).
   *
   * Shienryu (frame buffer VDP1 en rotation) ecrit Xst = 319.0 au champ
   * pair et 319.5 au champ impair, dXst < 0 : chaque champ lit l'autre
   * moitie des 320 colonnes ; les couches VDP2 qui dependent de cette
   * table different aussi d'un champ a l'autre. Chaque demi-ligne doit
   * donc montrer le contenu de SON champ.
   *
   * - La table est choisie par la demi-ligne elle-meme (getFBCoord() :
   *   haut -> table du champ impair, bas -> table du champ pair ; les deux
   *   tables sont memorisees plus bas).
   * - Chaque image composee n'ecrit qu'UNE des deux demi-lignes, celle de
   *   SON champ (TVSTAT.ODD = 1 : demi-ligne du haut), l'autre restant
   *   celle de l'image precedente (nbFrame dans le shader). Les couches
   *   VDP2 (RBG0 lit la meme table de rotation) sont calculees pour le
   *   champ courant et doivent aller a sa place ; le frame buffer VDP1,
   *   lui, ne change pas d'un champ a l'autre dans Shienryu (liste de
   *   commandes identique, pas de HSS), et la table choisie par demi-ligne
   *   suffit a le lire correctement. Ecrire les deux demi-lignes a chaque
   *   image faisait trembler les textes VDP2 ; ecrire la demi-ligne de
   *   l'autre champ les rayait (PRESS START).
   * En 1x, et hors simple densite, rien ne change. */
  {
    const int weave = (_Ygl->interlace == SINGLE_INTERLACE) && (_Ygl->vdp1ratio >= 2.0f);
    glUniform1i(glGetUniformLocation(vdp2blit_prg, "u_field_weave"), weave);
  }

  /* Interlaced display, image composed after one or more dropped images
   * (adaptive skip, frame skip): each composition only writes the half-lines
   * of ITS field (nbFrame below) and the other field is kept from the
   * previous composition. When emulated frames were skipped in between, that
   * previous composition is 2 or more frames old (and has the same field
   * parity when exactly one frame was skipped), so the picture mixed lines of
   * two different moments (ghost image, 6xBRZ in Shienryu). The frame count
   * tells how many frames separate two compositions, whatever the order in
   * which the skip and the composition happen inside the frame. */
  int staleOtherField = 0;
  {
    static u32 lastComposeFrame = 0;
    static int lastComposeValid = 0;
    const u32 nowFrame = (u32)yabsys.frame_count;
    staleOtherField = (lastComposeValid == 0) || ((u32)(nowFrame - lastComposeFrame) != 1);
    lastComposeFrame = nowFrame;
    lastComposeValid = 1;
  }

  if ((_Ygl->interlace == NORMAL_INTERLACE) || _Ygl->original_fbo_fresh || staleOtherField) {
    //double density interlaced or progressive _ Do not mix fields. Maybe required by double density. To check
    /* Also when original_fbo has just been recreated (ygl.h): the rows of
     * the other field would come from an empty texture and show black
     * lines for one image. Sonic Jam: VDP1 TVMR/FBCR change on the first
     * two images of the white transition (vdp1 density 1x1 -> 1x2 -> 2x2),
     * each one rebuilding the frame buffers. */
    glUniform1i(glGetUniformLocation(vdp2blit_prg, "nbFrame"),2);
    _Ygl->original_fbo_fresh = 0;
  } else {
    //Single density
    if (((varVdp2Regs->TVSTAT>>1)&0x1)==0)
    glUniform1i(glGetUniformLocation(vdp2blit_prg, "nbFrame"),1);
    else
    glUniform1i(glGetUniformLocation(vdp2blit_prg, "nbFrame"),0);
  }

  YglMatrix m;

  float mX = 0.0f, mY = 0.0f;
  YglLoadIdentity(&m);
  if (Vdp1Regs->TVMR & 0x02) {
    /* ST-058-R2 p. 159, lecture en rotation du frame buffer : debut de
     * ligne calcule sur 20 bits (signe + 10 bits entiers + 9 bits
     * decimaux), increment horizontal sur 12 bits (signe + 2 bits entiers
     * + 9 bits decimaux) : les decimales plus fines que 1/512 sont
     * ignorees (Shienryu : dXst -1.42871 -> -1.4296875). */
#define VDP1_ROT_Q9(v) ((float)(floor((double)(v) * 512.0) / 512.0))
    float Xsp = VDP1_ROT_Q9(Vdp1ParaA.deltaXst);
    float Xp = VDP1_ROT_Q9(Vdp1ParaA.Xst);
    float Ysp = VDP1_ROT_Q9(Vdp1ParaA.deltaYst);
    float Yp = VDP1_ROT_Q9(Vdp1ParaA.Yst);

    float dX = VDP1_ROT_Q9(Vdp1ParaA.deltaX);
    float dY = VDP1_ROT_Q9(Vdp1ParaA.deltaY);
#undef VDP1_ROT_Q9

    m.m[0][0] = dX;
    m.m[0][1] = dY;
    m.m[1][0] = Xsp;
    m.m[1][1] = Ysp;

    // showMatrix(&m, "Rotation");
    mX = Xp;
    mY = Yp;
  }
  glUniform2f(glGetUniformLocation(vdp2blit_prg, "vdp1Shift"), mX, mY);
  glUniformMatrix4fv(glGetUniformLocation(vdp2blit_prg, "rotVdp1"), 1, 0, (GLfloat*)m.m);

  /* Tables de rotation des deux champs pour l'affichage simultane (voir
   * plus haut). Elles ne sont PAS rangees selon la parite du champ lue a la
   * composition : selon l'instant ou la composition s'execute et les images
   * sautees, cette parite ne correspond pas toujours a la table lue, et les
   * deux champs s'echangeaient d'une image a l'autre (texte qui tremble).
   *
   * On garde la derniere table (A) et la derniere table differente (B) ;
   * un jeu qui alterne deux tables (Shienryu) a toujours les deux. La
   * demi-ligne du bas d'une ligne est a y + 0.5, donc plus loin dans la
   * direction de balayage vertical d = (dXst, dYst) : sa table est celle
   * dont le point de depart est le plus avance selon d, soit
   * (S_bas - S_haut) . d > 0. Shienryu : S_impair = (319.5, -56),
   * S_pair = (319.0, -56), d = (-1.43, 0) -> pair en bas, impair en haut,
   * comme le ST-058-R2 (tableau 2.4) et Mednafen. Si le jeu n'alterne pas,
   * B est oublie apres 8 images composees sans changement. */
  {
    static YglMatrix rotA, rotB;
    static float shA[2], shB[2];
    static int validA = 0, validB = 0;
    static int sameCount = 0;
    const int rot = (Vdp1Regs->TVMR & 0x02) ? 1 : 0;
    YglMatrix *mTop = &m, *mBot = &m;
    float topX = mX, topY = mY, botX = mX, botY = mY;
    if (rot) {
      const int sameA = validA && (shA[0] == mX) && (shA[1] == mY) &&
                        (memcmp(rotA.m, m.m, sizeof(m.m)) == 0);
      if (!sameA) {
        if (validA) {
          rotB = rotA; shB[0] = shA[0]; shB[1] = shA[1]; validB = 1;
        }
        rotA = m; shA[0] = mX; shA[1] = mY; validA = 1;
        sameCount = 0;
      } else if (++sameCount >= 8) {
        /* table stable depuis 8 images composees : le jeu n'alterne plus,
         * B ne doit pas garder une ancienne table */
        validB = 0;
        sameCount = 8;
      }
      if (validB) {
        const float dxs = rotA.m[1][0], dys = rotA.m[1][1];
        const float dot = (shB[0] - shA[0]) * dxs + (shB[1] - shA[1]) * dys;
        if (dot > 0.0f) {
          mTop = &rotA; topX = shA[0]; topY = shA[1];
          mBot = &rotB; botX = shB[0]; botY = shB[1];
        } else {
          mTop = &rotB; topX = shB[0]; topY = shB[1];
          mBot = &rotA; botX = shA[0]; botY = shA[1];
        }
      } else {
        mTop = mBot = &rotA;
        topX = botX = shA[0]; topY = botY = shA[1];
      }
    } else {
      validA = validB = 0;
    }
    glUniform1i(glGetUniformLocation(vdp2blit_prg, "u_vdp1_rot"), rot);
    glUniformMatrix4fv(glGetUniformLocation(vdp2blit_prg, "rotVdp1Odd"), 1, 0, (GLfloat*)mTop->m);
    glUniformMatrix4fv(glGetUniformLocation(vdp2blit_prg, "rotVdp1Even"), 1, 0, (GLfloat*)mBot->m);
    glUniform2f(glGetUniformLocation(vdp2blit_prg, "vdp1ShiftOdd"), topX, topY);
    glUniform2f(glGetUniformLocation(vdp2blit_prg, "vdp1ShiftEven"), botX, botY);
  }

  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->textureCoord_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(textureCoord), textureCoord, GL_STREAM_DRAW);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(1);

  glActiveTexture(GL_TEXTURE14);
  glBindTexture(GL_TEXTURE_2D, _Ygl->window_tex[0]);
  glActiveTexture(GL_TEXTURE15);
  glBindTexture(GL_TEXTURE_2D, _Ygl->window_tex[1]);
  glActiveTexture(GL_TEXTURE16);
  glBindTexture(GL_TEXTURE_2D, _Ygl->coloroffset_tex);

  for (int i=0; i<nbScreen; i++) {
    if (prioscreens[i] != 0) {
      glActiveTexture(gltext[i]);
      glBindTexture(GL_TEXTURE_2D, prioscreens[i]);
    }
  }

  glActiveTexture(gltext[7]);
  glBindTexture(GL_TEXTURE_2D, _Ygl->back_fbotex);

  if (_Ygl->linecolorscreen_tex != 0){
    glActiveTexture(gltext[8]);
    glBindTexture(GL_TEXTURE_2D, _Ygl->linecolorscreen_tex);
  }

  if(useLnclRBG0 != 0) {
    glActiveTexture(gltext[17]);
    glBindTexture(GL_TEXTURE_2D, RBGGenerator_getLnclTexture(0));
  }

  if(useLnclRBG1 != 0) {
    glActiveTexture(gltext[18]);
    glBindTexture(GL_TEXTURE_2D, RBGGenerator_getLnclTexture(1));
  }

  if (vdp1fb != NULL) {
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, vdp1fb(0));
    glActiveTexture(GL_TEXTURE19);
    glBindTexture(GL_TEXTURE_2D, vdp1fb(1));
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  for (int i = 0; i<21; i++) {
    glActiveTexture(gltext[i]);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  glDisable(GL_BLEND);

  return 0;
}

//--------------------------------------------------------------------------------------------------------------
static int winprio_prg = -1;

static const char winprio_v[] =
      SHADER_VERSION
      "layout (location = 0) in vec2 a_position;   \n"
      "layout (location = 1) in vec2 a_texcoord;   \n"
      "out vec2 v_texcoord;     \n"
      "void main()       \n"
      "{ \n"
      " gl_Position = vec4(a_position.x, a_position.y, 0.0, 1.0); \n"
      " v_texcoord  = a_texcoord; \n"
      "} ";

static const char winprio_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
"in vec2 v_texcoord; \n"
"uniform sampler2D s_texture;  \n"
"out vec4 fragColor; \n"
"void main()   \n"
"{  \n"
"  ivec2 addr = ivec2(textureSize(s_texture, 0) * v_texcoord.st); \n"
"  fragColor = texelFetch( s_texture, addr,0 );         \n"
"  if (all(equal(fragColor.rg,vec2(0.0)))) discard;  \n"
//"  fragColor.a = 1.0;  \n"
"}  \n";

int YglBlitSimple(int texture, int blend) {
  const GLchar * fblit_winprio_v[] = { winprio_v, NULL };
  const GLchar * fblit_winprio_f[] = { winprio_f, NULL };

  float const vertexPosition[] = {
    1.0, -1.0f,
    -1.0, -1.0f,
    1.0, 1.0f,
    -1.0, 1.0f };

  float const textureCoord[] = {
    1.0f, 0.0f,
    0.0f, 0.0f,
    1.0f, 1.0f,
    0.0f, 1.0f
  };

  if (winprio_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;
    if (winprio_prg != -1) glDeleteProgram(winprio_prg);
    winprio_prg = glCreateProgram();
    if (winprio_prg == 0){
      winprio_prg = -1;
      return -1;
    }

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, fblit_winprio_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      winprio_prg = -1;
      return -1;
    }

    glShaderSource(fshader, 1, fblit_winprio_f, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      winprio_prg = -1;
      abort();
    }

    glAttachShader(winprio_prg, vshader);
    glAttachShader(winprio_prg, fshader);
    glLinkProgram(winprio_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(winprio_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(winprio_prg);
      winprio_prg = -1;
      abort();
    }

    GLUSEPROG(winprio_prg);
    glUniform1i(glGetUniformLocation(winprio_prg, "s_texture"), 0);
  }
  else{
    GLUSEPROG(winprio_prg);
  }


  if (blend) {
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glDisable(GL_BLEND);
  }
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->textureCoord_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(textureCoord), textureCoord, GL_STREAM_DRAW);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(1);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  glActiveTexture(GL_TEXTURE0);
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  glDisable(GL_BLEND);

  return 0;
}



//--------------------------------------------------------------------------------------------------------------
static int vdp1_write_prg = -1;
static int vdp1_read_prg = -1;
static GLint vdp1MtxModelView = 0;

static const char vdp1_v[] =
      SHADER_VERSION
      "layout (location = 0) in vec2 a_position;   \n"
      "layout (location = 1) in vec2 a_texcoord;   \n"
      "out  highp vec2 v_texcoord;     \n"
      "void main()       \n"
      "{ \n"
      " gl_Position = vec4(a_position.x, a_position.y, 0.0, 1.0); \n"
      "   v_texcoord  = a_texcoord; \n"
      "} ";

static const char vdp1_write_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
"in highp vec2 v_texcoord; \n"
"uniform sampler2D s_texture;  \n"
"out vec4 fragColor; \n"
"void main()   \n"
"{  \n"
"  ivec2 addr; \n"
"  addr.x = int( v_texcoord.x);          \n"
"  addr.y = int(v_texcoord.y);          \n"
"  vec4 tex = texelFetch( s_texture, addr,0 );         \n"
"  if (tex.a == 0.0) discard;   \n"
"  fragColor.r = tex.r;         \n"
"  fragColor.g = tex.g;         \n"
"  fragColor.b = 0.0;         \n"
"  fragColor.a = 0.0;         \n"
"}  \n";

static const char vdp1_read_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
"in highp vec2 v_texcoord; \n"
"uniform sampler2D s_texture;  \n"
"out vec4 fragColor; \n"
"void main()   \n"
"{  \n"
"  ivec2 addr; \n"
"  addr.x = int( v_texcoord.x);          \n"
"  addr.y = int(v_texcoord.y);          \n"
"  vec4 tex = texelFetch( s_texture, addr,0 );         \n"
//"  if (tex.agb == vec3(0.0)) tex.ragb = vec4(0.5, 0.0, 0.0, 0.0);   \n"
"  fragColor.r = 0.0;         \n"
"  fragColor.g = 0.0;         \n"
"  fragColor.b = tex.g;         \n"
"  fragColor.a = tex.r;         \n"
"}  \n";

int YglBlitVDP1(u32 srcTexture, float w, float h, int write) {
  const GLchar * fblit_vdp1_v[] = { vdp1_v, NULL };
  const GLchar * fblit_vdp1_write_f[] = { vdp1_write_f, NULL };
  const GLchar * fblit_vdp1_read_f[] = { vdp1_read_f, NULL };
  const int flip = 0;

  float const vertexPosition[] = {
    1.0, -1.0f,
    -1.0, -1.0f,
    1.0, 1.0f,
    -1.0, 1.0f };

  float const textureCoord[] = {
    w, h,
    0.0f, h,
    w, 0.0f,
    0.0f, 0.0f
  };
  float const textureCoordFlip[] = {
    w, 0.0f,
    0.0f, 0.0f,
    w, h,
    0.0f, h
  };

  if (vdp1_write_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;
    vdp1_write_prg = glCreateProgram();
    if (vdp1_write_prg == 0){
      vdp1_write_prg = -1;
      return -1;
    }

    YGLLOG("BLIT_VDP1_WRITE\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, fblit_vdp1_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      vdp1_write_prg = -1;
      return -1;
    }

    glShaderSource(fshader, 1, fblit_vdp1_write_f, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      vdp1_write_prg = -1;
      abort();
    }

    glAttachShader(vdp1_write_prg, vshader);
    glAttachShader(vdp1_write_prg, fshader);
    glLinkProgram(vdp1_write_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(vdp1_write_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(vdp1_write_prg);
      vdp1_write_prg = -1;
      abort();
    }
    glUniform1i(glGetUniformLocation(vdp1_write_prg, "s_texture"), 0);
  }

  if (vdp1_read_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;
    vdp1_read_prg = glCreateProgram();
    if (vdp1_read_prg == 0){
      vdp1_read_prg = -1;
      return -1;
    }

    YGLLOG("BLIT_VDP1_WRITE\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, fblit_vdp1_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      vdp1_read_prg = -1;
      return -1;
    }

    glShaderSource(fshader, 1, fblit_vdp1_read_f, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      vdp1_read_prg = -1;
      abort();
    }

    glAttachShader(vdp1_read_prg, vshader);
    glAttachShader(vdp1_read_prg, fshader);
    glLinkProgram(vdp1_read_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(vdp1_read_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(vdp1_read_prg);
      vdp1_read_prg = -1;
      abort();
    }
    glUniform1i(glGetUniformLocation(vdp1_read_prg, "s_texture"), 0);
  }

  if (write == 0){
    GLUSEPROG(vdp1_read_prg);
  } else {
    GLUSEPROG(vdp1_write_prg);
  }

  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  if (flip == 1){
     glBindBuffer(GL_ARRAY_BUFFER, _Ygl->textureCoordFlip_buf);
     glBufferData(GL_ARRAY_BUFFER, sizeof(textureCoordFlip), textureCoordFlip, GL_STREAM_DRAW);
     glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
     glEnableVertexAttribArray(1);
  }
  else{
     glBindBuffer(GL_ARRAY_BUFFER, _Ygl->textureCoord_buf);
     glBufferData(GL_ARRAY_BUFFER, sizeof(textureCoord), textureCoord, GL_STREAM_DRAW);
     glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
     glEnableVertexAttribArray(1);
  }

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, srcTexture);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  glActiveTexture(GL_TEXTURE0);
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);

  return 0;
}
static u32 write_fb[2][512*256];
void vdp1_write_gl() {
  GLenum DrawBuffers[2]= {GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT2};
  VIDCore->setupFrame();
  glBindTexture(GL_TEXTURE_2D, _Ygl->vdp1AccessTex[_Ygl->drawframe]);
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->vdp1fbo);
  glDrawBuffers(1, (const GLenum*)&DrawBuffers[_Ygl->drawframe]);
  glViewport(0,0, _Ygl->vdp1width, _Ygl->vdp1height);
  YglBlitVDP1(_Ygl->vdp1AccessTex[_Ygl->drawframe], 512, 256, 1);
  // clean up
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->default_fbo);
}

u32* vdp1_read_gl(int frame) {
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->vdp1AccessFB[frame]);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _Ygl->vdp1AccessTex[frame], 0);
  glViewport(0,0,512,256);
  YglBlitVDP1(_Ygl->vdp1FrameBuff[_Ygl->drawframe*2], _Ygl->vdp1width, _Ygl->vdp1height, 0);
  glReadPixels(0, 0, 512, 256, GL_RGBA, GL_UNSIGNED_BYTE, &write_fb[frame][0]);
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->default_fbo);
	return &write_fb[frame][0];
}

//----------------------------------------------------------------------------------------
static int blit_prg = -1;
static int blit_mode = -1;
static int u_w = -1;
static int u_h = -1;
static int u_l = -1;
static int u_d = -1;
static int u_f = -1;
static int u_s = -1;
static int u_fm = -1;
static int u_fb = -1;
static int u_o = -1;
static int u_sl = -1;
static int u_sc = -1;
static int u_r = -1;

static const char vblit_img[] =
  SHADER_VERSION
  "layout (location = 0) in vec2 aPosition;   \n"
  "layout (location = 1) in vec2 aTexCoord;   \n"
  "out  highp vec2 vTexCoord;     \n"
  "  \n"
  " void main(void) \n"
  " { \n"
  " vTexCoord = aTexCoord;     \n"
  " gl_Position = vec4(aPosition.x, aPosition.y, 0.0, 1.0); \n"
  " } \n";


static const char fblit_head[] =
  SHADER_VERSION
  "#ifdef GL_ES\n"
  "precision highp float;       \n"
  "#endif\n"
  "uniform float fWidth; \n"
  "uniform float fHeight; \n"
  "uniform vec2 lineNumber; \n"
  "uniform float decim; \n"
  "uniform int field; \n"
  "uniform int scale; \n"
  "uniform int fieldMul; \n"
  "uniform int fieldBase; \n"
  "uniform vec2 outSize; \n"
  "uniform float srcLines; \n"
  "uniform float srcCols; \n"
  "uniform int rotated; \n"
  "in highp vec2 vTexCoord;     \n"
  "uniform sampler2D u_Src;     \n"
  "out vec4 fragColor; \n"
  /* Lines of a field in the composed frame, same numbering as the compositor
   * (fieldRow in common_glshader.c): row y belongs to line
   * y*fieldMul/scale + fieldBase, current field when its parity is `field`.
   * fieldMul=1, fieldBase=0: one line is `scale` rows. Single-density
   * interlace at 2x or more (weave): fieldMul=2, fieldBase=1, the lines of a
   * field are half Saturn lines (1 or 2 rows each at 3x). */
  "int fieldLine(int y) { return (y*fieldMul)/max(scale,1) + fieldBase; } \n"
  "int lineStart(int l) { return ((l - fieldBase)*max(scale,1) + fieldMul - 1)/fieldMul; } \n"
  /* row of the line d lines away from the one of row y, at the same position
   * inside the line; -1 when that line is outside the picture (h rows) */
  "int lineRow(int y, int d, int h) { \n"
  "  int l = fieldLine(y); \n"
  "  int n = l + d; \n"
  "  if (n < fieldBase) return -1; \n"
  "  int first = lineStart(n); \n"
  "  if (first >= h) return -1; \n"
  "  return min(first + (y - lineStart(l)), min(lineStart(n + 1), h) - 1); \n"
  "} \n"
  /* lines above and below; a missing one (picture edge) is replaced by the
   * other, so that nothing is ever read outside the picture */
  "ivec2 lineNeighbours(int y, int h) { \n"
  "  int a = lineRow(y, -1, h); \n"
  "  int b = lineRow(y, 1, h); \n"
  "  if (a < 0) a = (b < 0) ? y : b; \n"
  "  if (b < 0) b = a; \n"
  "  return ivec2(a, b); \n"
  "} \n";

static const char fblit_img[] =
  "void main()   \n"
  "{   \n"
"	fragColor = Filter( u_Src, vTexCoord ); \n";

static const char fblit_img_end[] =
  "} \n";

static const char fblitnear_img[] =
  "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
  "{ \n"
  "     return texture( textureSampler, TexCoord ) ; \n"
  "} \n";
static const char fblitnear_interlace_img[] =
  "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
  "{ \n"
  "     ivec2 texSize = textureSize(textureSampler,0);\n"
  "     ivec2 coord = ivec2(texSize*TexCoord);\n"
  "     return texelFetch( textureSampler, coord, 0);\n"
  "} \n";

  static const char fboadaptative_img[] =
    "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
    "{ \n"
    "    ivec2 coord = ivec2(vec2(textureSize(textureSampler,0))*TexCoord);\n"
    "    vec4 cur = texture( textureSampler, TexCoord ); \n"
    "    if ((fieldLine(coord.y)&0x1) != field) {\n"
    "     ivec2 nb = lineNeighbours(coord.y, textureSize(textureSampler,0).y); \n"
    "     vec4 val1 = texelFetch( textureSampler, ivec2(coord.x,nb.x) , 0 ); \n"
    "     vec4 val2 = texelFetch( textureSampler, ivec2(coord.x,nb.y) , 0 ); \n"
    "     vec4 interpol = mix( val1, val2,vec4(0.5)); \n"
    "     if (distance(val1, val2) > 0.5f) return interpol;\n"
    "     if (distance(cur, interpol) < 0.15f) return cur; else return interpol;\n"
    "    }\n"
    "    else"
    "     return cur; \n"
    "} \n";

    static const char fboadaptative_debug_img[] =
      "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
      "{ \n"
      "    ivec2 coord = ivec2(vec2(textureSize(textureSampler,0))*TexCoord);\n"
      "    vec4 cur = texture( textureSampler, TexCoord ); \n"
      "    if ((fieldLine(coord.y)&0x1) != field) {\n"
      "     ivec2 nb = lineNeighbours(coord.y, textureSize(textureSampler,0).y); \n"
      "     vec4 val1 = texelFetch( textureSampler, ivec2(coord.x,nb.x) , 0 ); \n"
      "     vec4 val2 = texelFetch( textureSampler, ivec2(coord.x,nb.y) , 0 ); \n"
      "     vec4 interpol = mix( val1, val2,vec4(0.5)); \n"
      "     if (distance(val1, val2) > 0.5f) return vec4(0.0,1.0,0.0,1.0);\n"
      "     if (distance(cur, interpol) < 0.15f) return vec4(1.0,0.0,0.0,1.0); else return vec4(0.0,1.0,0.0,1.0);\n"
      "    }\n"
      "    else"
      "     return cur; \n"
      "} \n";

    static const char fbobob_img[] =
      "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
      "{ \n"
      "    ivec2 coord = ivec2(vec2(textureSize(textureSampler,0))*TexCoord);\n"
      "    int h = textureSize(textureSampler,0).y;\n"
      "    int l = fieldLine(coord.y);\n"
      "    int t = (l & ~0x1) + field;\n"
      "    if ((t < fieldBase) || (lineStart(t) >= h)) t += (t < l || t < fieldBase) ? 2 : -2;\n"
      "    int r = lineRow(coord.y, t - l, h);\n"
      "    if (r >= 0) coord.y = r;\n"
      "    return texelFetch( textureSampler, ivec2(coord.x,coord.y) , 0 ); \n"
      "} \n";

    /* Deinterlacers added with ids 13..15 (AA_DEINT_*). Same conventions as
     * the Bob filter above: one Saturn line = `scale` texture rows, and the
     * lines of the field being displayed are the ones whose parity equals
     * `field` (TVSTAT.ODD); the other lines still hold the previous field. */

    /* Blend: vertical [1 2 1]/4 over three consecutive lines (the "linear
     * blend" of ffmpeg). Both fields contribute to every output line: no
     * combing, no bobbing, but a slight vertical blur and ghosting on motion. */
    static const char fdeint_blend_img[] =
      "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
      "{ \n"
      "    ivec2 sz = textureSize(textureSampler,0);\n"
      "    ivec2 coord = min(ivec2(vec2(sz)*TexCoord), sz-ivec2(1));\n"
      "    ivec2 nb = lineNeighbours(coord.y, sz.y);\n"
      "    vec4 a = texelFetch( textureSampler, ivec2(coord.x,nb.x) , 0 ); \n"
      "    vec4 c = texelFetch( textureSampler, ivec2(coord.x,coord.y) , 0 ); \n"
      "    vec4 b = texelFetch( textureSampler, ivec2(coord.x,nb.y) , 0 ); \n"
      "    return 0.25*a + 0.5*c + 0.25*b; \n"
      "} \n";

    /* Smooth Bob: keeps the lines of the current field and rebuilds the
     * others by linear interpolation of the two neighbouring lines of the
     * current field (the plain Bob above only duplicates the line). */
    static const char fdeint_bobsmooth_img[] =
      "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
      "{ \n"
      "    ivec2 sz = textureSize(textureSampler,0);\n"
      "    ivec2 coord = min(ivec2(vec2(sz)*TexCoord), sz-ivec2(1));\n"
      "    if ((fieldLine(coord.y)&0x1) == field)\n"
      "      return texelFetch( textureSampler, coord , 0 ); \n"
      "    ivec2 nb = lineNeighbours(coord.y, sz.y);\n"
      "    vec4 a = texelFetch( textureSampler, ivec2(coord.x,nb.x) , 0 ); \n"
      "    vec4 b = texelFetch( textureSampler, ivec2(coord.x,nb.y) , 0 ); \n"
      "    return mix(a, b, 0.5); \n"
      "} \n";

    /* Adaptive (field-aware): the lines of the current field are always kept.
     * For the other lines (previous field), weave is used where the picture is
     * static and interpolation where the previous line disagrees with the
     * interpolation of its two neighbours (combing = motion). The decision
     * is progressive (smoothstep) instead of the hard thresholds of the
     * Adaptive filter, which also ignores `field` (odd lines only). Same
     * thresholds as Adaptive: 0.15 (combing), 0.5 (vertical edge). */
    static const char fdeint_adaptivefield_img[] =
      "vec4 Filter( sampler2D textureSampler, vec2 TexCoord ) \n"
      "{ \n"
      "    ivec2 sz = textureSize(textureSampler,0);\n"
      "    ivec2 coord = min(ivec2(vec2(sz)*TexCoord), sz-ivec2(1));\n"
      "    vec4 cur = texelFetch( textureSampler, coord , 0 ); \n"
      "    if ((fieldLine(coord.y)&0x1) == field) return cur;\n"
      "    ivec2 nb = lineNeighbours(coord.y, sz.y);\n"
      "    vec4 a = texelFetch( textureSampler, ivec2(coord.x,nb.x) , 0 ); \n"
      "    vec4 b = texelFetch( textureSampler, ivec2(coord.x,nb.y) , 0 ); \n"
      "    vec4 interpol = mix(a, b, 0.5); \n"
      "    float w = smoothstep(0.10, 0.20, distance(cur, interpol)); \n"
      "    w = max(w, smoothstep(0.40, 0.60, distance(a, b))); \n"
      "    return mix(cur, interpol, w); \n"
      "} \n";


/////

GLuint textureCoord_buf[2] = {0,0};

/* Deinterlacing ahead of the upscaler. The upscalers mix neighbouring lines,
 * hence both fields, and change the height of the picture: a deinterlacer run
 * on their output cannot tell the lines of a field apart any more (`scale` is
 * the number of rows of a line in the composed frame only). With an upscaler
 * the deinterlacer is therefore drawn first, at the size of the composed
 * frame, and the upscaler works on its progressive output. */
/* Filters (bit = AAMODE) whose shader failed to build: shown as AA_NONE
 * instead of being rebuilt, and failing, at every frame. */
static u32 blit_failed = 0;

static int Ygl_isWeave(void)
{
  return (_Ygl->interlace == SINGLE_INTERLACE) && (_Ygl->vdp1ratio >= 2.0f);
}

static GLuint deint_prg = 0;
static int deint_mode = -1;
static GLuint deint_fbo = 0;
static GLuint deint_tex = 0;
static int deint_w = 0;
static int deint_h = 0;
static GLuint deint_buf = 0;

static int Ygl_isDeinterlaceMode(int mode)
{
  return ((mode >= AA_ADAPTATIVE_FILTER) && (mode <= AA_BOB_FILTER)) ||
         ((mode >= AA_DEINT_BLEND) && (mode <= AA_DEINT_ADAPTIVE_FIELD));
}

static void Ygl_deintDestroy(void)
{
  if (deint_prg != 0) glDeleteProgram(deint_prg);
  if (deint_fbo != 0) glDeleteFramebuffers(1, &deint_fbo);
  if (deint_tex != 0) glDeleteTextures(1, &deint_tex);
  if (deint_buf != 0) glDeleteBuffers(1, &deint_buf);
  deint_prg = 0;
  deint_fbo = 0;
  deint_tex = 0;
  deint_buf = 0;
  deint_mode = -1;
  deint_w = deint_h = 0;
}

/* src: 4 strings of the fragment shader. Draws srcTexture (w x h) deinterlaced
 * into deint_tex. Changes the viewport and the bound framebuffer; the caller
 * restores them and has disabled the scissor test. Returns 0 on success. */
static int Ygl_deintPass(int mode, const GLchar ** src, u32 srcTexture, int w, int h)
{
  /* Positions then texture coordinates: 1:1 copy, never rotated */
  static const float quad[16] = {
    1.0f, -1.0f,  -1.0f, -1.0f,  1.0f, 1.0f,  -1.0f, 1.0f,
    1.0f, 0.0f,    0.0f, 0.0f,   1.0f, 1.0f,   0.0f, 1.0f };

  if ((w <= 0) || (h <= 0)) return -1;

  if ((deint_prg == 0) || (deint_mode != mode)) {
    const GLchar * vsrc[] = { vblit_img, NULL };
    GLuint vshader = glCreateShader(GL_VERTEX_SHADER);
    GLuint fshader = glCreateShader(GL_FRAGMENT_SHADER);
    GLint vok = GL_FALSE, fok = GL_FALSE, linked = GL_FALSE;
    if (deint_prg != 0) glDeleteProgram(deint_prg);
    deint_prg = glCreateProgram();
    glShaderSource(vshader, 1, vsrc, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &vok);
    glShaderSource(fshader, 4, src, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &fok);
    if ((vok == GL_TRUE) && (fok == GL_TRUE)) {
      glAttachShader(deint_prg, vshader);
      glAttachShader(deint_prg, fshader);
      glLinkProgram(deint_prg);
      glGetProgramiv(deint_prg, GL_LINK_STATUS, &linked);
    }
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    if (linked != GL_TRUE) {
      YuiMsg("Deinterlacing pass: shader error\n");
      glDeleteProgram(deint_prg);
      deint_prg = 0;
      blit_failed |= 1u << mode;
      return -1;
    }
    deint_mode = mode;
    glUseProgram(deint_prg);
    glUniform1i(glGetUniformLocation(deint_prg, "u_Src"), 0);
  }

  if ((deint_tex == 0) || (deint_w != w) || (deint_h != h)) {
    if (deint_tex == 0) glGenTextures(1, &deint_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, deint_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (deint_fbo == 0) glGenFramebuffers(1, &deint_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, deint_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, deint_tex, 0);
    deint_w = w;
    deint_h = h;
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      YuiMsg("Deinterlacing pass: framebuffer %dx%d incomplete\n", w, h);
      glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->default_fbo);
      Ygl_deintDestroy();
      return -1;
    }
  }

  glUseProgram(deint_prg);
  glUniform1i(glGetUniformLocation(deint_prg, "field"), (Vdp2Regs->TVSTAT>>1)&0x1);
  glUniform1i(glGetUniformLocation(deint_prg, "scale"), _Ygl->vdp1ratio);
  glUniform1i(glGetUniformLocation(deint_prg, "fieldMul"), Ygl_isWeave() ? 2 : 1);
  glUniform1i(glGetUniformLocation(deint_prg, "fieldBase"), Ygl_isWeave() ? 1 : 0);

  glBindFramebuffer(GL_FRAMEBUFFER, deint_fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  if (deint_buf == 0) {
    glGenBuffers(1, &deint_buf);
    glBindBuffer(GL_ARRAY_BUFFER, deint_buf);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
  }
  glBindBuffer(GL_ARRAY_BUFFER, deint_buf);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, (void*)(8*sizeof(float)));

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, srcTexture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  return 0;
}

static int last_upmode = 0;
static InterlaceMode last_interlace = NORMAL_INTERLACE;

int YglBlitFramebuffer(u32 srcTexture, float w, float h, float dispw, float disph) {
  float width = w;
  float height = h;
  int decim;
  u32 tex = srcTexture;
  const GLchar * fblit_img_v[] = { fblit_head, fblitnear_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_img_interlace_v[] = { fblit_head, fblitnear_interlace_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblitbilinear_img_v[] = { fblit_head, fblitnear_img, fblit_img, fblit_img_end, NULL };
  /* Bilinear: GL_LINEAR is set on the source texture in YglBlitFramebuffer(), the
   * filter itself is a plain texture() fetch. The interlaced variant must not
   * use texelFetch() (nearest), otherwise "Bilinear" does nothing in interlace. */
  const GLchar * fblitbilinear_img_interlace_v[] = { fblit_head, fblitnear_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblitbicubic_img_v[] = { fblit_head, fblitbicubic_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_img_scanline_is_v[] = { fblit_head, fblitnear_img, fblit_img, Yglprg_blit_scanline_is_f, fblit_img_end, NULL };
  const GLchar * fblit_img_scanline_is_interlace_v[] = { fblit_head, fblitnear_interlace_img, fblit_img, Yglprg_blit_scanline_interlace_is_f, fblit_img_end, NULL };

  const GLchar * fblit_adaptative_img_v[] = { fblit_head, fboadaptative_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_adaptative_debug_img_v[] = { fblit_head, fboadaptative_debug_img, fblit_img, fblit_img_end, NULL };

  const GLchar * fblit_bob_img_v[] = { fblit_head, fbobob_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_deint_blend_img_v[] = { fblit_head, fdeint_blend_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_deint_bobsmooth_img_v[] = { fblit_head, fdeint_bobsmooth_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_deint_adaptivefield_img_v[] = { fblit_head, fdeint_adaptivefield_img, fblit_img, fblit_img_end, NULL };

  const GLchar * fblit_lanczos3_img_v[] = { fblit_head, fblitlanczos3_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_sharpbilinear_img_v[] = { fblit_head, fblitsharpbilinear_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_fxaa_img_v[] = { fblit_head, fblitfxaa_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_crt_img_v[] = { fblit_head, fblitcrt_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_crtcgwg_img_v[] = { fblit_head, fblitcrtcgwg_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_cellshading_img_v[] = { fblit_head, fblitcellshading_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_pixelaa_img_v[] = { fblit_head, fblitpixelaa_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_crtgeom_img_v[] = { fblit_head, fblitcrtgeom_img, fblit_img, fblit_img_end, NULL };
  const GLchar * fblit_crtlottes_img_v[] = { fblit_head, fblitcrtlottes_img, fblit_img, fblit_img_end, NULL };

  int aamode = _Ygl->aamode;
  /* Unknown value (e.g. config written by a newer build): plain display */
  if ((aamode < AA_NONE) || (aamode > AA_LAST_BUILTIN)) aamode = AA_NONE;

  float const vertexPosition[] = {
    1.0f, -1.0f,
    -1.0f, -1.0f,
    1.0f, 1.0f,
    -1.0f, 1.0f };

  float const textureCoord[16] = {
    1.0f, 0.0f,
    0.0f, 0.0f,
    1.0f, 1.0f,
    0.0f, 1.0f,
    0.0f, 0.0f,
    0.0f, 1.0f,
    1.0f, 0.0f,
    1.0f, 1.0f };

  float nbLines = h;//yabsys.IsPal?625.0f:525.0f;
  if ((_Ygl->stretch == INTEGER_RATIO) || (_Ygl->stretch == INTEGER_RATIO_FULL)) nbLines = height;

#ifndef __LIBRETRO__
  u32 isRotated = (yabsys.isRotated != 0);
#else
  u32 isRotated = 0;
#endif
  /* Output size seen from the texture: x/y swapped when rotated, since the
   * final quad maps the texture width onto the screen height. */
  float outTexW = isRotated ? disph : dispw;
  float outTexH = isRotated ? dispw : disph;

  /* No deinterlacing of a progressive picture */
  if ((_Ygl->interlace == NORMAL_INTERLACE) && Ygl_isDeinterlaceMode(aamode))
    aamode = AA_NONE;
  if ((aamode != AA_USER_SHADER) && (blit_failed & (1u << aamode)))
    aamode = AA_NONE;

  if (_Ygl->upmode != UP_NONE) {
    u32 upsrc = srcTexture;
    int outw = 0;
    int outh = 0;
    GLint saved_viewport[4];
    GLint saved_scissor[4];
    GLboolean scissor_on;
    if (last_upmode != _Ygl->upmode) {
      if (_Ygl->upfbotex != 0) glDeleteTextures(1, &_Ygl->upfbotex);
      if (_Ygl->upfbo != 0) glDeleteFramebuffers(1, &_Ygl->upfbo);
      _Ygl->upfbo = 0;
      _Ygl->upfbotex = 0;
      last_upmode = _Ygl->upmode;
    }
    YglUpscaleGetOutputSize(_Ygl->upmode, _Ygl->rwidth, _Ygl->rheight, _Ygl->width, _Ygl->height,
                            (int)outTexW, (int)outTexH, &outw, &outh);
    /* Save the full viewport/scissor state: the scissor of the caller may
     * be smaller than the viewport (border clip in integer ratio modes),
     * restoring it from the viewport lost that clip. */
    glGetIntegerv(GL_VIEWPORT, saved_viewport);
    glGetIntegerv(GL_SCISSOR_BOX, saved_scissor);
    scissor_on = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    if (Ygl_isDeinterlaceMode(aamode)) {
      const GLchar ** dsrc =
        (aamode == AA_ADAPTATIVE_FILTER)       ? fblit_adaptative_img_v :
        (aamode == AA_ADAPTATIVE_DEBUG_FILTER) ? fblit_adaptative_debug_img_v :
        (aamode == AA_BOB_FILTER)              ? fblit_bob_img_v :
        (aamode == AA_DEINT_BLEND)             ? fblit_deint_blend_img_v :
        (aamode == AA_DEINT_BOB_SMOOTH)        ? fblit_deint_bobsmooth_img_v :
                                                 fblit_deint_adaptivefield_img_v;
      if (Ygl_deintPass(aamode, dsrc, srcTexture, (int)_Ygl->width, (int)_Ygl->height) == 0) {
        upsrc = deint_tex;
        tex = deint_tex;
        aamode = AA_NONE;
      }
      else upsrc = 0; /* no upscaling: deinterlace the composed frame as usual */
    }
    if ((upsrc != 0) &&
        (Ygl_useUpscaleBuffer(outw, outh) == 0) &&
        (YglUpscaleFramebuffer(upsrc, _Ygl->upfbo, _Ygl->rwidth, _Ygl->rheight, _Ygl->width, _Ygl->height, outw, outh) == 0)) {
      tex = _Ygl->upfbotex;
      width = outw;
      height = outh;
    }
    /* else: upscale shader unavailable, display the frame without upscaling */
    glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->default_fbo);
    glViewport(saved_viewport[0], saved_viewport[1], saved_viewport[2], saved_viewport[3]);
    glScissor(saved_scissor[0], saved_scissor[1], saved_scissor[2], saved_scissor[3]);
    if (scissor_on) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
  }
  //if ((aamode == AA_NONE) && ((w != dispw) || (h != disph))) aamode = AA_BILINEAR_FILTER;
#ifndef __LIBRETRO__
  if (aamode == AA_USER_SHADER) {
    /* External preset: draws all its passes itself. When it cannot (no preset
     * chosen, file unreadable, compile error) the plain picture is shown and
     * the reason is in the log. */
    /* `scale` = rows per Saturn line of the picture the preset receives: it
     * is no longer the VDP1 factor after an upscaler */
    int fxScale = _Ygl->vdp1ratio;
    if ((_Ygl->upmode != UP_NONE) && (tex == _Ygl->upfbotex) && (_Ygl->rheight > 0)) {
      fxScale = (int)(height / (float)_Ygl->rheight + 0.5f);
      if (fxScale < 1) fxScale = 1;
    }
    if (YglUserFxBlit(tex, width, height, outTexW, outTexH, nbLines, (int)isRotated,
                      (Vdp2Regs->TVSTAT >> 1) & 0x1, fxScale,
                      (float)_Ygl->rwidth, (float)_Ygl->rheight) == 0) {
      return 0;
    }
    aamode = AA_NONE;
  }
#else
  if (aamode == AA_USER_SHADER) aamode = AA_NONE;
#endif
build_blit:
  if ((blit_prg == -1) || (blit_mode != aamode) || (last_interlace != _Ygl->interlace)){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;
    const GLchar * vblit_img_v[] = { vblit_img, NULL };
    if (blit_prg != -1) glDeleteProgram(blit_prg);
    blit_prg = glCreateProgram();
    if (blit_prg == 0){
      blit_prg = -1;
      return -1;
    }

    blit_mode = aamode;
    last_interlace = _Ygl->interlace;

    YGLLOG("BLIT_FRAMEBUFFER\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, vblit_img_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YuiMsg("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      glDeleteShader(vshader);
      glDeleteShader(fshader);
      glDeleteProgram(blit_prg);
      blit_prg = -1;
      return -1;
    }
    switch(aamode) {
      case AA_NONE:
        if (_Ygl->interlace == NORMAL_INTERLACE)
          glShaderSource(fshader, 4, fblit_img_v, NULL);
        else
          glShaderSource(fshader, 4, fblit_img_interlace_v, NULL);
        break;
      case AA_BILINEAR_FILTER:
        if (_Ygl->interlace == NORMAL_INTERLACE)
          glShaderSource(fshader, 4, fblitbilinear_img_v, NULL);
        else
          glShaderSource(fshader, 4, fblitbilinear_img_interlace_v, NULL);
        break;
      case AA_BICUBIC_FILTER:
        glShaderSource(fshader, 4, fblitbicubic_img_v, NULL);
        break;
      case AA_ADAPTATIVE_FILTER:
        glShaderSource(fshader, 4, fblit_adaptative_img_v, NULL);
        break;
      case AA_ADAPTATIVE_DEBUG_FILTER:
        glShaderSource(fshader, 4, fblit_adaptative_debug_img_v, NULL);
        break;
      case AA_BOB_FILTER:
        glShaderSource(fshader, 4, fblit_bob_img_v, NULL);
        break;
      case AA_SCANLINE:
        if (_Ygl->interlace == NORMAL_INTERLACE)
          glShaderSource(fshader, 5, fblit_img_scanline_is_v, NULL);
        else
          glShaderSource(fshader, 5, fblit_img_scanline_is_interlace_v, NULL);
        break;
      case AA_LANCZOS3_FILTER:
        glShaderSource(fshader, 4, fblit_lanczos3_img_v, NULL);
        break;
      case AA_SHARP_BILINEAR_FILTER:
        glShaderSource(fshader, 4, fblit_sharpbilinear_img_v, NULL);
        break;
      case AA_FXAA_FILTER:
        glShaderSource(fshader, 4, fblit_fxaa_img_v, NULL);
        break;
      case AA_CRT_FILTER:
        glShaderSource(fshader, 4, fblit_crt_img_v, NULL);
        break;
      case AA_CRT_CGWG_FAST:
        glShaderSource(fshader, 4, fblit_crtcgwg_img_v, NULL);
        break;
      case AA_CELL_SHADING:
        glShaderSource(fshader, 4, fblit_cellshading_img_v, NULL);
        break;
      case AA_PIXEL_AA:
        glShaderSource(fshader, 4, fblit_pixelaa_img_v, NULL);
        break;
      case AA_CRT_GEOM:
        glShaderSource(fshader, 4, fblit_crtgeom_img_v, NULL);
        break;
      case AA_CRT_LOTTES:
        glShaderSource(fshader, 4, fblit_crtlottes_img_v, NULL);
        break;
      case AA_DEINT_BLEND:
        glShaderSource(fshader, 4, fblit_deint_blend_img_v, NULL);
        break;
      case AA_DEINT_BOB_SMOOTH:
        glShaderSource(fshader, 4, fblit_deint_bobsmooth_img_v, NULL);
        break;
      case AA_DEINT_ADAPTIVE_FIELD:
        glShaderSource(fshader, 4, fblit_deint_adaptivefield_img_v, NULL);
        break;
    }
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    linked = GL_FALSE;
    if (compiled == GL_FALSE) {
      YuiMsg("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
    }
    else {
      glAttachShader(blit_prg, vshader);
      glAttachShader(blit_prg, fshader);
      glLinkProgram(blit_prg);
      glGetProgramiv(blit_prg, GL_LINK_STATUS, &linked);
      if (linked == GL_FALSE) {
        YuiMsg("Link error..\n");
        Ygl_printShaderError(blit_prg);
      }
      glDetachShader(blit_prg, vshader);
      glDetachShader(blit_prg, fshader);
    }
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    if (linked == GL_FALSE) {
      glDeleteProgram(blit_prg);
      blit_prg = -1;
      if (aamode == AA_NONE) return -1;
      /* show the plain picture, and do not try this filter again */
      blit_failed |= 1u << aamode;
      aamode = AA_NONE;
      goto build_blit;
    }

    GLUSEPROG(blit_prg);
    glUniform1i(glGetUniformLocation(blit_prg, "u_Src"), 0);
    u_w = glGetUniformLocation(blit_prg, "fWidth");
    u_h = glGetUniformLocation(blit_prg, "fHeight");
    u_l = glGetUniformLocation(blit_prg, "lineNumber");
    u_d = glGetUniformLocation(blit_prg, "decim");
    u_f = glGetUniformLocation(blit_prg, "field");
    u_s = glGetUniformLocation(blit_prg, "scale");
    u_fm = glGetUniformLocation(blit_prg, "fieldMul");
    u_fb = glGetUniformLocation(blit_prg, "fieldBase");
    u_o = glGetUniformLocation(blit_prg, "outSize");
    u_sl = glGetUniformLocation(blit_prg, "srcLines");
    u_sc = glGetUniformLocation(blit_prg, "srcCols");
    u_r = glGetUniformLocation(blit_prg, "rotated");
  }
  else{
    GLUSEPROG(blit_prg);
  }

  glDisable(GL_DEPTH_TEST);
  glDisable(GL_BLEND);

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vertexPosition_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertexPosition), vertexPosition, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  if (textureCoord_buf[isRotated] == 0)
     glGenBuffers(1, &textureCoord_buf[isRotated]);
  glBindBuffer(GL_ARRAY_BUFFER, textureCoord_buf[isRotated]);
  glBufferData(GL_ARRAY_BUFFER, 8*sizeof(float), &textureCoord[isRotated * 8], GL_STREAM_DRAW);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(1);
  glUniform1f(u_w, width);
  glUniform1f(u_h, height);
  glUniform2f(u_l, nbLines, disph);
  decim = (disph + nbLines) / nbLines;
  if (decim < 2) decim = 2;
  glUniform1f(u_d, (float)decim);
  glUniform1i(u_f, (Vdp2Regs->TVSTAT>>1)&0x1);
  glUniform1i(u_s, _Ygl->vdp1ratio);
  glUniform1i(u_fm, Ygl_isWeave() ? 2 : 1);
  glUniform1i(u_fb, Ygl_isWeave() ? 1 : 0);
  glUniform2f(u_o, outTexW, outTexH);
  glUniform1f(u_sl, (float)_Ygl->rheight);
  glUniform1f(u_sc, (float)_Ygl->rwidth);
  glUniform1i(u_r, (int)isRotated);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  /* AA_PIXEL_AA needs GL_LINEAR; CRT-Geom and CRT-Lottes snap to the Saturn
   * texels themselves and want GL_NEAREST like AA_CRT_CGWG_FAST */
  if ((aamode == AA_BILINEAR_FILTER) || (aamode == AA_SHARP_BILINEAR_FILTER) ||
      (aamode == AA_PIXEL_AA) ||
      (aamode == AA_FXAA_FILTER) || (aamode == AA_CRT_FILTER) ||
      (aamode == AA_CELL_SHADING)) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  } else {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  // Clean up
  glActiveTexture(GL_TEXTURE0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  glBindFramebuffer(GL_FRAMEBUFFER, _Ygl->default_fbo);

  return 0;
}

/*
hard/vdp2/hon/p12_13.htm
*/

const GLchar mosaic_blit_v[] =
SHADER_VERSION
"uniform mat4 u_mvpMatrix;    \n"
"layout (location = 0) in vec4 a_position;   \n"
"layout (location = 1) in vec2 a_texcoord;   \n"
"out  highp vec2 v_texcoord;     \n"
"void main()       \n"
"{ \n"
"   gl_Position = a_position*u_mvpMatrix; \n"
"   v_texcoord  = a_texcoord; \n"
"} ";

const GLchar mosaic_blit_f[] =
SHADER_VERSION
"#ifdef GL_ES\n"
"precision highp float; \n"
"#endif\n"
"in highp vec2 v_texcoord; \n"
"uniform sampler2D u_Src;  \n"
"uniform float u_tw; \n"
"uniform float u_th; \n"
"uniform ivec2 u_mosaic;			 \n"
"out vec4 fragColor; \n"
"void main()   \n"
"{  \n"
"  ivec2 addr; \n"
"  addr.x = int(u_tw * v_texcoord.x);          \n"
"  addr.y = int(u_th) - int(u_th * v_texcoord.y);          \n"
"  addr.x = addr.x / u_mosaic.x * u_mosaic.x;    \n"
"  addr.y = addr.y / u_mosaic.y * u_mosaic.y;    \n"
"  vec4 txcol = texelFetch( u_Src, addr,0 ) ;      \n"
"  if(txcol.a > 0.0)\n      "
"     fragColor = txcol; \n  "
"  else \n      "
"     discard;\n"
"}  \n";

static int mosaic_prg = -1;
static int u_mosaic_mtxModelView = -1;
static int u_mosaic_tw = -1;
static int u_mosaic_th = -1;
static int u_mosaic = -1;

int YglBlitMosaic(u32 srcTexture, float w, float h, GLfloat* matrix, int * mosaic) {
  float vb[] = { 0, 0,
    2.0, 0.0,
    2.0, 2.0,
    0, 2.0, };

  float tb[] = { 0.0, 0.0,
    1.0, 0.0,
    1.0, 1.0,
    0.0, 1.0 };

  vb[0] = 0;
  vb[1] = 0 - 1.0;
  vb[2] = w;
  vb[3] = 0 - 1.0;
  vb[4] = w;
  vb[5] = h - 1.0;
  vb[6] = 0;
  vb[7] = h - 1.0;

  if (mosaic_prg == -1){
    GLuint vshader;
    GLuint fshader;
    GLint compiled, linked;

    const GLchar * vblit_img_v[] = { mosaic_blit_v, NULL };
    const GLchar * fblit_img_v[] = { mosaic_blit_f, NULL };

    mosaic_prg = glCreateProgram();
    if (mosaic_prg == 0) {
      mosaic_prg = -1;
      return -1;
    }

    YGLLOG("BLIT_MOSAIC\n");

    vshader = glCreateShader(GL_VERTEX_SHADER);
    fshader = glCreateShader(GL_FRAGMENT_SHADER);

    glShaderSource(vshader, 1, vblit_img_v, NULL);
    glCompileShader(vshader);
    glGetShaderiv(vshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in vertex shader.\n");
      Ygl_printShaderError(vshader);
      mosaic_prg = -1;
      return -1;
    }

    glShaderSource(fshader, 1, fblit_img_v, NULL);
    glCompileShader(fshader);
    glGetShaderiv(fshader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_FALSE) {
      YGLLOG("Compile error in fragment shader.\n");
      Ygl_printShaderError(fshader);
      mosaic_prg = -1;
      return -1;
    }

    glAttachShader(mosaic_prg, vshader);
    glAttachShader(mosaic_prg, fshader);
    glLinkProgram(mosaic_prg);
    glDeleteShader(vshader);
    glDeleteShader(fshader);
    glGetProgramiv(mosaic_prg, GL_LINK_STATUS, &linked);
    if (linked == GL_FALSE) {
      YGLLOG("Link error..\n");
      Ygl_printShaderError(mosaic_prg);
      mosaic_prg = -1;
      return -1;
    }

    glUniform1i(glGetUniformLocation(mosaic_prg, "u_Src"), 0);
    u_mosaic_mtxModelView = glGetUniformLocation(mosaic_prg, (const GLchar *)"u_mvpMatrix");
    u_mosaic_tw = glGetUniformLocation(mosaic_prg, "u_tw");
    u_mosaic_th = glGetUniformLocation(mosaic_prg, "u_th");
    u_mosaic = glGetUniformLocation(mosaic_prg, "u_mosaic");

  }
  else{
    GLUSEPROG(mosaic_prg);
  }

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->vb_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vb), vb, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, _Ygl->tb_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof(tb), tb, GL_STREAM_DRAW);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glEnableVertexAttribArray(1);
  glUniformMatrix4fv(u_mosaic_mtxModelView, 1, GL_FALSE, matrix);
  glUniform1f(u_mosaic_tw, w);
  glUniform1f(u_mosaic_th, h);
  glUniform2iv(u_mosaic, 1, mosaic);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, srcTexture);
  glDrawArrays(GL_TRIANGLE_FAN, 0, 4);

  // Clean up
  glActiveTexture(GL_TEXTURE0);
  glDisableVertexAttribArray(0);
  glDisableVertexAttribArray(1);

  return 0;
}

void Ygl_prog_Destroy(void) {
  if (clear_prg != -1)      glDeleteProgram(clear_prg);       clear_prg = -1;
  if (winprio_prg != -1)    glDeleteProgram(winprio_prg);     winprio_prg = -1;
  if (fill_prg != -1)       glDeleteProgram(fill_prg);        fill_prg = -1;
  if (vdp1_write_prg != -1) glDeleteProgram(vdp1_write_prg);  vdp1_write_prg = -1;
  if (vdp1_read_prg != -1)  glDeleteProgram(vdp1_read_prg);   vdp1_read_prg = -1;
  if (blit_prg != -1)       glDeleteProgram(blit_prg);        blit_prg = -1;
  if (mosaic_prg != -1)     glDeleteProgram(mosaic_prg);      mosaic_prg = -1;
  blit_mode = -1;
  blit_failed = 0;
  /* the names belong to this GL context: forget them with it */
  if ((textureCoord_buf[0] != 0) || (textureCoord_buf[1] != 0)) glDeleteBuffers(2, textureCoord_buf);
  textureCoord_buf[0] = textureCoord_buf[1] = 0;
#ifndef __LIBRETRO__
  YglUserFxDestroy();
#endif
  YglUpscaleDestroy();
  Ygl_deintDestroy();
  for(int i = 0; i<PG_MAX; i++) {
    if(_prgid[i] != 0) {
      glDeleteProgram(_prgid[i]);
      for(int j = i+1; j<PG_MAX; j++)
        if (_prgid[i] == _prgid[j]) _prgid[j] = 0;
      _prgid[i] = 0;
    }
  }
  vdp1_compute_reset();
}
