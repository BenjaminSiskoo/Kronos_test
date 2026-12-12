#ifndef VDP1_PROG_COMPUTE_H
#define VDP1_PROG_COMPUTE_H

#include "ygl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QuoteIdent(ident) #ident
#define Stringify(macro) QuoteIdent(macro)

static const char vdp1_draw_line_start_f[] =
"struct cmdparameter_struct{ \n"
"  uint CMDPMOD;\n" //OK ->Tjrs la meme
"  uint CMDSRCA;\n" //OK
"  uint CMDSIZE;\n" //OK => Tjrs la meme
"  int CMDXA;\n" //OK
"  int CMDYA;\n" //OK
"  int CMDXB;\n" //OK
"  int CMDYB;\n" //OK
"  uint CMDCOLR;\n" //Ok=>Tjrs la meme
"  float G[6];\n"
"  int misc;\n" //Ok - 2 bits
"  int idx;\n"
"};\n"
"layout(rgba8, binding = 0) writeonly uniform image2D outSurface;\n"
"layout(rgba8, binding = 1) writeonly uniform image2D outMeshSurface;\n"
"layout(std430, binding = 2) readonly buffer CMD_LIST {\n"
"  cmdparameter_struct cmd[];\n"
"};\n"
"layout(std430, binding = 3) readonly buffer VDP1RAM { uint Vdp1Ram[]; };\n"
"layout(location = 4) uniform bool is8bit;\n"
"layout(location = 8) uniform ivec2 sysClip;\n"
"layout(location = 9) uniform ivec4 usrClip;\n"
"layout(location = 11) uniform bool antialiased;\n"
"layout(location = 12) uniform int nbLines;\n"
"layout(location = 13) uniform int nbLineDraw;\n"
"layout(location = 14) uniform ivec2 bound;\n"

"shared uint endIndex[256];\n"

"bool clip(ivec2 P, ivec4 usrClip, ivec2 sysClip, uint CMDPMOD) {\n"
" if (((CMDPMOD >> 9) & 0x3u) == 2u) {\n"
"  //Draw inside\n"
"  if (any(lessThan(P,usrClip.xy)) || any(greaterThan(P,usrClip.zw))) return false;\n"
" }\n"
" if (((CMDPMOD >> 9) & 0x3u) == 3u) {\n"
"  //Draw outside\n"
"  if (all(greaterThanEqual(P,usrClip.xy)) && all(lessThanEqual(P,usrClip.zw))) return false;\n"
" }\n"
" if (any(greaterThan(P, sysClip.xy))) return false;\n"
" return true;\n"
"}\n"
"vec4 VDP1COLOR(uint color) {\n"
"  return vec4(float((color>>0)&0xFFu)/255.0,float((color>>8)&0xFFu)/255.0,0.0,0.0);\n"
"}\n";

static const char vdp1_start_end_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"
"layout(local_size_x = %d, local_size_y = %d) in;\n";
static char vdp1_start_end[ sizeof(vdp1_start_end_base) + 64 ];

static const char vdp1_draw_line_start_f_rw[] =
"struct cmdparameter_struct{ \n"
"  uint CMDPMOD;\n"
"  uint CMDSRCA;\n"
"  uint CMDSIZE;\n"
"  int CMDXA;\n"
"  int CMDYA;\n"
"  int CMDXB;\n"
"  int CMDYB;\n"
"  uint CMDCOLR;\n"
"  float G[6];\n"
"  int misc;\n"
"  int idx;\n"
"};\n"
"layout(rgba8, binding = 0) uniform image2D outSurface;\n"
"layout(rgba8, binding = 1) writeonly uniform image2D outMeshSurface;\n"
"layout(std430, binding = 2) readonly buffer CMD_LIST {\n"
"  cmdparameter_struct cmd[];\n"
"};\n"
"layout(std430, binding = 3) readonly buffer VDP1RAM { uint Vdp1Ram[]; };\n"
"layout(location = 4) uniform bool is8bit;\n"
"layout(location = 8) uniform ivec2 sysClip;\n"
"layout(location = 9) uniform ivec4 usrClip;\n"
"layout(location = 11) uniform bool antialiased;\n"
"layout(location = 12) uniform int nbLines;\n"
"layout(location = 13) uniform int nbLineDraw;\n"
"layout(location = 14) uniform ivec2 bound;\n"

"shared uint endIndex[256];\n"

"bool clip(ivec2 P, ivec4 usrClip, ivec2 sysClip, uint CMDPMOD) {\n"
" if (((CMDPMOD >> 9) & 0x3u) == 2u) {\n"
"  //Draw inside\n"
"  if (any(lessThan(P,usrClip.xy)) || any(greaterThan(P,usrClip.zw))) return false;\n"
" }\n"
" if (((CMDPMOD >> 9) & 0x3u) == 3u) {\n"
"  //Draw outside\n"
"  if (all(greaterThanEqual(P,usrClip.xy)) && all(lessThanEqual(P,usrClip.zw))) return false;\n"
" }\n"
" if (any(greaterThan(P, sysClip.xy))) return false;\n"
" return true;\n"
"}\n"
"vec4 VDP1COLOR(uint color) {\n"
"  return vec4(float((color>>0)&0xFFu)/255.0,float((color>>8)&0xFFu)/255.0,0.0,0.0);\n"
"}\n";

static const char vdp1_get_non_textured_f[] =
"uint getEndIndex(cmdparameter_struct pixcmd, uint y)\n"
"{\n"
" return 1024u;\n"
"}\n"
"uint getColor(cmdparameter_struct pixcmd, vec2 uv, out bool valid){\n"
"  valid = true;\n"
" if (is8bit)"
"  return (pixcmd.CMDCOLR&0xFFu);\n"
" else"
"  return pixcmd.CMDCOLR;\n"
"}\n";

static const char vdp1_get_textured_f[] =
"uint Vdp1RamReadByte(uint addr) {\n"
"  addr &= 0x7FFFFu;\n"
"  uint read = Vdp1Ram[addr>>2];\n"
"  return (read>>(8u*(addr&0x3u)))&0xFFu;\n"
"}\n"
"uint Vdp1RamReadWord(uint addr) {\n"
"  addr &= 0x7FFFFu;\n"
"  uint read = Vdp1Ram[addr>>2];\n"
"  if( (addr & 0x02u) != 0u ) { read >>= 16; } \n"
"  return (((read) >> 8 & 0xFFu) | ((read) & 0xFFu) << 8);\n"
"}\n"
"uint getEndIndex(cmdparameter_struct pixcmd, uint y)\n"
"{\n"
"  uint color = 0u;\n"
"  uint nbEnd = 0u;\n"
"  bool hss = ((pixcmd.misc & 0x800) == 0x800);\n"
"  ivec2 texSize = ivec2(((pixcmd.CMDSIZE >> 8) & 0x3Fu)<<3,pixcmd.CMDSIZE & 0xFFu );\n"
/* ST-013-R3 6.3 p.87 : "Since drawing is not allowed toward the outside
 * from the end code when read from the left or right" et "The drawing
 * direction may be inverted by pre-clipping". Les deux end codes qui
 * encadrent le motif doivent donc etre comptes dans le sens de TRACE,
 * pas dans le sens de stockage du caractere. Avec CMDCTRL.HF=1 le
 * balayage part de la droite. */
"  bool hflip = ((pixcmd.misc & 0x1) == 0x1);\n"
"  for (uint i=0u; i<uint(texSize.x); i++) {\n"
"   uint x = hflip ? (uint(texSize.x)-1u) - i : i;\n"
"   uint pos = y*uint(texSize.x)+x;\n"
"   uint charAddr = ((pixcmd.CMDSRCA * 8u)& 0x7FFFFu) + pos;\n"
"   uint dot;\n"
"   switch ((pixcmd.CMDPMOD >> 3) & 0x7u)\n"
"   {\n"
"    case 0u:\n"
"    {\n"
"      // 4 bpp Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFF0u;\n"
"      charAddr = pixcmd.CMDSRCA * 8u + pos/2u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"      else dot = (dot)&0xFu;\n"
"      if ((dot == 0x0Fu) && !hss) {\n"
"       nbEnd += 1u;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 1u:\n"
"    {\n"
"      // 4 bpp LUT mode\n"
"       charAddr = pixcmd.CMDSRCA * 8u + pos/2u;\n"
"       dot = Vdp1RamReadByte(charAddr);\n"
"       if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"       else dot = (dot)&0xFu;\n"
"       if ((dot == 0x0Fu) && !hss) {\n"
"        nbEnd += 1u;\n"
"       }\n"
"       break;\n"
"    }\n"
"    case 2u:\n"
"    {\n"
"      // 8 bpp(64 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFC0u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1u;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 3u:\n"
"    {\n"
"      // 8 bpp(128 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF80u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1u;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 4u:\n"
"    {\n"
"      // 8 bpp(256 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF00u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1u;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 5u:\n"
"    {\n"
"      // 16 bpp Bank mode\n"
"      uint temp;\n"
"      charAddr += pos;\n"
"      temp = Vdp1RamReadWord(charAddr);\n"
"      if ((temp == 0x7FFFu) && !hss) {\n"
"       nbEnd += 1u;\n"
"      }\n"
"      break;\n"
"    }\n"
"    default:\n"
"      break;\n"
"   }\n"
"   // ST-013-R3 6.3 : \"Drawing in the horizontal direction is\n"
"   // terminated when an end code is read twice.\" Le test etait\n"
"   // \"nbEnd > 2\", donc terminaison au 3e end-code : tout ce qui\n"
"   // separe le 2e du 3e etait dessine a tort.\n"
"   if (nbEnd >= 2u) return x;"
"  }\n"
/* Sentinelle "pas de coupure" : en balayage normal la comparaison est
 * x <= endIndex, il faut donc une borne haute ; en balayage inverse
 * (H-flip) elle devient x >= endIndex, il faut une borne basse. */
" return hflip ? 0u : 1024u;\n"
"}\n"
"uint getColor(cmdparameter_struct pixcmd, vec2 uv, out bool valid)\n"
"{\n"
"  uint color = 0u;\n"
"  ivec2 texSize = ivec2(((pixcmd.CMDSIZE >> 8) & 0x3Fu)<<3,pixcmd.CMDSIZE & 0xFFu );\n"
/* isOnAQuadLine() (distorted sprites et polygones) pose uv = d.z avec
 * un test d.z <= 1.0 : uv peut donc valoir exactement 1.0 sur le bord
 * oppose du quad. Sans borne, x atteint texSize.x et pos = y*w + w
 * designe le PREMIER pixel de la ligne suivante -- le bord gauche de la
 * texture reapparait a droite de la zone de trace ; a uv.y == 1.0 c'est
 * toute une ligne au-dela de la texture qui est lue. Le VDP1 adresse un
 * caractere de w x h texels, les indices valides s'arretent a w-1 / h-1. */
"  uint y = min(uint(floor(uv.y*float(texSize.y))), uint(texSize.y)-1u);\n"
"  uint x = min(uint(floor(uv.x*float(texSize.x))), uint(texSize.x)-1u);\n"
"  if ((pixcmd.misc & 0x1) == 0x1) x = uint(texSize.x-1) - x;\n"
"  if ((pixcmd.misc & 0x2) == 0x2) y = uint(texSize.y-1) - y;\n"
"  uint pos = y*uint(texSize.x)+x;\n"
"  uint charAddr = ((pixcmd.CMDSRCA * 8u)& 0x7FFFFu) + pos;\n"
"  uint dot;\n"
"  bool SPD = ((pixcmd.CMDPMOD & 0x40u) != 0u);\n"
"  bool END = ((pixcmd.CMDPMOD & 0x80u) == 0u);\n"
"  bool hss = ((pixcmd.misc & 0x800) == 0x800);\n"
"  valid = true;\n"
"  if (!valid) return 0x0u;\n"
"  switch ((pixcmd.CMDPMOD >> 3) & 0x7u)\n"
"  {\n"
"    case 0u:\n"
"    {\n"
"      // 4 bpp Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFF0u;\n"
"      uint i;\n"
"      charAddr = pixcmd.CMDSRCA * 8u + pos/2u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"      else dot = (dot)&0xFu;\n"
"      if ((dot == 0x0Fu) && END && !hss) {\n"
"       valid = false;\n"
"      }\n"
"      if ((dot == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"      else color = dot | colorBank;\n"
"      break;\n"
"    }\n"
"    case 1u:\n"
"    {\n"
"      // 4 bpp LUT mode\n"
"       uint temp;\n"
"       charAddr = pixcmd.CMDSRCA * 8u + pos/2u;\n"
"       /* LUT : adresse = CMDCOLR x 8, bits 1-0 de CMDCOLR ignores\n"
"        * (table de 16 mots alignee sur 32 octets). Mednafen :\n"
"        * VRAM[((color & ~0x3) << 2) | i] (ss/vdp1_sprite.c).\n"
"        * Wizardry VI & VII Complete : CMDCOLR = 0x2E83, table en\n"
"        * 0x17400 ; lue en 0x17418, elle decalait les couleurs de\n"
"        * 12 entrees et le texte des menus sortait noir. */\n"
"       uint colorLut = (pixcmd.CMDCOLR & 0xFFFCu) * 8u;\n"
"       dot = Vdp1RamReadByte(charAddr);\n"
"       if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"       else dot = (dot)&0xFu;\n"
"       if ((dot == 0x0Fu) && END && !hss) {\n"
"        valid = false;\n"
"       }\n"
"      if ((dot == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"       else {\n"
"         temp = Vdp1RamReadWord((dot * 2u + colorLut));\n"
"         color = temp;\n"
"       }\n"
"       break;\n"
"    }\n"
"    case 2u:\n"
"    {\n"
"      // 8 bpp(64 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFC0u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && END && !hss) {\n"
"       valid = false;\n"
"      }\n"
"      if ((dot == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"      else {\n"
"        color = (dot & 0x3Fu) | colorBank;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 3u:\n"
"    {\n"
"      // 8 bpp(128 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF80u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && END && !hss) {\n"
"       valid = false;\n"
"      }\n"
"      if ((dot == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"      else {\n"
"        color = (dot & 0x7Fu) | colorBank;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 4u:\n"
"    {\n"
"      // 8 bpp(256 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF00u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && END && !hss) {\n"
"       valid = false;\n"
"      }\n"
"      if ((dot == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"      else {\n"
"          color = dot | colorBank;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 5u:\n"
"    {\n"
"      // 16 bpp Bank mode\n"
"      uint temp;\n"
"      charAddr += pos;\n"
"      temp = Vdp1RamReadWord(charAddr);\n"
"      if ((temp == 0x7FFFu) && END && !hss) {\n"
"       valid = false;\n"
"      }\n"
"      if (((temp & 0x8000u) == 0u) && (!SPD)) {\n"
"        valid = false;\n"
"      }\n"
"      else {\n"
"        color = temp;\n"
"      }\n"
"      break;\n"
"    }\n"
"    default:\n"
"      break;\n"
"  }\n"
/* ST-013-R3 6.3 p.87 : la coupure suit le sens de trace. endIndex[]
 * contient desormais la colonne (en espace texture) du 2e end code
 * rencontre dans ce sens ; la comparaison doit etre orientee de la
 * meme maniere. */
" bool hflipEC = ((pixcmd.misc & 0x1) == 0x1);\n"
" valid = valid && ((!END) || (END && (hflipEC ? (x >= endIndex[y]) : (x <= endIndex[y]))));\n"
" if (is8bit)"
"  return (color&0xFFu);\n"
" else"
"  return color;\n"
"}\n";

static const char vdp1_get_pixel_msb_shadow_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint testcolor = getColor(pixcmd, uv, valid);\n"
"  vec4 oldcol = imageLoad(outSurface, P);\n"
"  uint color = uint(oldcol.r*255.0) + (uint(oldcol.g*255.0)<<8u);\n"
"  uint MSBht = 0x8000u;\n"
"  color = MSBht | color;\n"
"  return VDP1COLOR(color);\n"
"}\n";

static const char vdp1_get_pixel_replace_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  return VDP1COLOR(color);\n"
"}\n";

/* Shadow (CMDPMOD color calculation = 1).
 * The original graphic is never written: it only selects the pixels whose
 * frame buffer value is altered. If the background pixel is RGB (MSB = 1),
 * its R, G and B are halved. If the background pixel is a palette pixel
 * (MSB = 0, including the 0x0000 left by the erase), nothing is drawn.
 * Unlike half-transparency (which draws the original graphic as is on a
 * palette background), the shadow must not fall back to the original
 * graphic. Since the 2.7.0 SD pipeline it did, so the sprite appeared opaque
 * with its own colours on palette pixels (Powerslave enemy shadows drawn
 * yellow under the status bar, Duke Nukem 3D pause menu items visible over
 * the VDP2 background). The upscale pipeline (SHADOW macro) and Ymir
 * (vdp_renderer_sw.cpp, color calc case 1) leave such pixels untouched.
 * valid = false so that neither outSurface nor outMeshSurface is written. */
static const char vdp1_get_pixel_shadow_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  getColor(pixcmd, uv, valid);\n"
"  vec4 oldcol = imageLoad(outSurface, P);\n"
"  uint oldcolor = uint(oldcol.r*255.0) + (uint(oldcol.g*255.0)<<8u);\n"
"  if ((oldcolor & 0x8000u) == 0u) {\n"
"   valid = false;\n"
"   return oldcol;\n"
"  }\n"
"  uint Rht = ((oldcolor >> 00) & 0x1Fu)>>1;\n"
"  uint Ght = ((oldcolor >> 05) & 0x1Fu)>>1;\n"
"  uint Bht = ((oldcolor >> 10) & 0x1Fu)>>1;\n"
"  uint color = 0x8000u | Rht | (Ght<<05) | (Bht<<10);\n"
"  return VDP1COLOR(color);\n"
"}\n";

static const char vdp1_get_pixel_half_luminance_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  uint Rht = ((color >> 00) & 0x1Fu)>>1;\n"
"  uint Ght = ((color >> 05) & 0x1Fu)>>1;\n"
"  uint Bht = ((color >> 10) & 0x1Fu)>>1;\n"
"  uint MSBht = color & 0x8000u;\n"
"  color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  return VDP1COLOR(color);\n"
"}\n";

static const char vdp1_get_pixel_half_transparent_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n"
"{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  vec4 oldcol = imageLoad(outSurface, P);\n"
"  uint oldcolor = uint(oldcol.r*255.0) + (uint(oldcol.g*255.0)<<8u);\n"
"  if ((oldcolor & 0x8000u) != 0u) {\n"
"   uint Rht = (((color >> 00) & 0x1Fu) + ((oldcolor >> 00) & 0x1Fu))>>1;\n"
"   uint Ght = (((color >> 05) & 0x1Fu) + ((oldcolor >> 05) & 0x1Fu))>>1;\n"
"   uint Bht = (((color >> 10) & 0x1Fu) + ((oldcolor >> 10) & 0x1Fu))>>1;\n"
"   uint MSBht = color & 0x8000u;\n"
"   color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  }\n"
"  return VDP1COLOR(color);\n"
"}\n";

/* Gouraud correction of the pixel at u along the line of pixcmd, in integers.
 * The ST-013 manual does not give the rounding: this is the closed form of the
 * error accumulator of Mednafen (ss/vdp1_common.h, GourauderTheTerrible). The
 * ends of the line already come stepped along the edges of the part (see
 * vdp1GouraudEdge() in vdp1_compute.c). The former float interpolation,
 * truncated to 5 bits, gave values one step low that depended on the GPU. */
#define VDP1_GOURAUD_INT_FUNC \
"int gouraudStep(int g0, int g1, int i, int len) {\n" \
"  int d = g1 - g0;\n" \
"  int a = abs(d);\n" \
"  int n = (d < 0) ? 1 : 0;\n" \
"  int k = 0;\n" \
"  if (len <= a) k = max(((2*i+1)*(a+1) - n) / (2*len), 0);\n" \
"  else if (len > 1) k = (2*a*i + len - 2 + n) / (2*len - 2);\n" \
"  return (d < 0) ? g0 - k : g0 + k;\n" \
"}\n" \
"uint gouraudColor(cmdparameter_struct pixcmd, uint color, float u) {\n" \
"  int len = max(abs(pixcmd.CMDXB - pixcmd.CMDXA), abs(pixcmd.CMDYB - pixcmd.CMDYA)) + 1;\n" \
"  int i = clamp(int(floor(u*float(len))), 0, len - 1);\n" \
"  uint ret = color & 0x8000u;\n" \
"  for (int c = 0; c < 3; c++) {\n" \
"    int g0 = int(floor(pixcmd.G[c]*31.0 + 16.5));\n" \
"    int g1 = int(floor(pixcmd.G[c+3]*31.0 + 16.5));\n" \
"    int v = int((color >> uint(5*c)) & 0x1Fu) + gouraudStep(g0, g1, i, len) - 16;\n" \
"    ret |= uint(clamp(v, 0, 31)) << uint(5*c);\n" \
"  }\n" \
"  return ret;\n" \
"}\n"

static const char vdp1_get_pixel_gouraud_f[] =
VDP1_GOURAUD_INT_FUNC
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud\n"
"  color = gouraudColor(pixcmd, color, uv.x);\n"
"  vec4 ret = VDP1COLOR(color);\n"
"  return ret;\n"
"}\n";

static const char vdp1_get_pixel_gouraud_extended_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud\n"
"  float Rg = float((color >> 00) & 0x1Fu)/31.0;\n"
"  float Gg = float((color >> 05) & 0x1Fu)/31.0;\n"
"  float Bg = float((color >> 10) & 0x1Fu)/31.0;\n"
"  uint MSBg = color & 0x8000u;\n"
"  Rg = clamp(Rg + mix(pixcmd.G[0], pixcmd.G[3], uv.x), 0.0, 1.0);\n"
"  Gg = clamp(Gg + mix(pixcmd.G[1], pixcmd.G[4], uv.x), 0.0, 1.0);\n"
"  Bg = clamp(Bg + mix(pixcmd.G[2], pixcmd.G[5], uv.x), 0.0, 1.0);\n"
"  color = MSBg | (uint(int(Rg*255.0)>>3)&0x1Fu) | ((uint(int(Gg*255.0)>>3)&0x1Fu)<<05) | ((uint(int(Bg*255.0)>>3)&0x1Fu)<<10);\n"
"  vec4 ret = VDP1COLOR(color);\n"
"  ret.b = float((int(Rg*255.0)&0x7) | (int(Gg*255.0)&0x7)<< 4  )/255.0;\n"
"  ret.a = float((int(Bg*255.0)&0x7))/255.0;\n"
"  return ret;\n"
"}\n";

static const char vdp1_get_pixel_gouraud_half_luminance_f[] =
VDP1_GOURAUD_INT_FUNC
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud Half-luminance\n"
"  color = gouraudColor(pixcmd, color, uv.x);\n"
"  uint Rht = ((color >> 00) & 0x1Fu)>>1;\n"
"  uint Ght = ((color >> 05) & 0x1Fu)>>1;\n"
"  uint Bht = ((color >> 10) & 0x1Fu)>>1;\n"
"  uint MSBht = color & 0x8000u;\n"
"  color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  return VDP1COLOR(color);\n"
"}\n";

/* uv was declared float instead of vec2: getColor(pixcmd, uv, valid) and
 * uv.x did not compile, and createProgram() calls abort() on a compile
 * error. Any Gouraud + half-luminance command (CMDPMOD color calculation 6)
 * drawn with the improved banding setting closed the emulator. */
static const char vdp1_get_pixel_gouraud_extended_half_luminance_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n""{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud Half-luminance\n"
"  float Rg = float((color >> 00) & 0x1Fu)/31.0;\n"
"  float Gg = float((color >> 05) & 0x1Fu)/31.0;\n"
"  float Bg = float((color >> 10) & 0x1Fu)/31.0;\n"
"  uint MSBg = color & 0x8000u;\n"
"  Rg = clamp(Rg + mix(pixcmd.G[0], pixcmd.G[3], uv.x), 0.0, 1.0);\n"
"  Gg = clamp(Gg + mix(pixcmd.G[1], pixcmd.G[4], uv.x), 0.0, 1.0);\n"
"  Bg = clamp(Bg + mix(pixcmd.G[2], pixcmd.G[5], uv.x), 0.0, 1.0);\n"
"  color = MSBg | (uint(int(Rg*255.0)>>3)&0x1Fu) | ((uint(int(Gg*255.0)>>3)&0x1Fu)<<05) | ((uint(int(Bg*255.0)>>3)&0x1Fu)<<10);\n"
"  uint Rht = ((color >> 00) & 0x1Fu)>>1;\n"
"  uint Ght = ((color >> 05) & 0x1Fu)>>1;\n"
"  uint Bht = ((color >> 10) & 0x1Fu)>>1;\n"
"  uint MSBht = color & 0x8000u;\n"
"  color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  vec4 ret = VDP1COLOR(color);\n"
"  ret.b = float(((int(Rg*255.0)&0x7)>>1) | ((int(Gg*255.0)&0x7)>>1)<< 4  )/255.0;\n"
"  ret.a = float(((int(Bg*255.0)&0x7)>>1))/255.0;\n"
"  return ret;\n"
"}\n";

static const char vdp1_get_pixel_gouraud_half_transparent_f[] =
VDP1_GOURAUD_INT_FUNC
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n"
"{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud half transparent\n"
"  color = gouraudColor(pixcmd, color, uv.x);\n"
"  vec4 oldcol = imageLoad(outSurface, P);\n"
"  uint oldcolor = uint(oldcol.r*255.0) + (uint(oldcol.g*255.0)<<8u);\n"
"  if ((oldcolor & 0x8000u) != 0u) {\n"
"   uint Rht = (((color >> 00) & 0x1Fu) + ((oldcolor >> 00) & 0x1Fu))>>1;\n"
"   uint Ght = (((color >> 05) & 0x1Fu) + ((oldcolor >> 05) & 0x1Fu))>>1;\n"
"   uint Bht = (((color >> 10) & 0x1Fu) + ((oldcolor >> 10) & 0x1Fu))>>1;\n"
"   uint MSBht = color & 0x8000u;\n"
"   color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  }\n"
"  return VDP1COLOR(color);\n"
"}\n";
static const char vdp1_get_pixel_gouraud_extended_half_transparent_f[] =
"vec4 getColoredPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid)\n"
"{\n"
"  uint color = getColor(pixcmd, uv, valid);\n"
"  //Gouraud half transparent\n"
"  float Rg = float((color >> 00) & 0x1Fu)/31.0;\n"
"  float Gg = float((color >> 05) & 0x1Fu)/31.0;\n"
"  float Bg = float((color >> 10) & 0x1Fu)/31.0;\n"
"  uint MSBg = color & 0x8000u;\n"
"  Rg = clamp(Rg + mix(pixcmd.G[0], pixcmd.G[3], uv.x), 0.0, 1.0);\n"
"  Gg = clamp(Gg + mix(pixcmd.G[1], pixcmd.G[4], uv.x), 0.0, 1.0);\n"
"  Bg = clamp(Bg + mix(pixcmd.G[2], pixcmd.G[5], uv.x), 0.0, 1.0);\n"
"  color = MSBg | (uint(int(Rg*255.0)>>3)&0x1Fu) | ((uint(int(Gg*255.0)>>3)&0x1Fu)<<05) | ((uint(int(Bg*255.0)>>3)&0x1Fu)<<10);\n"
"  vec4 oldcol = imageLoad(outSurface, P);\n"
"  uint oldcolor = uint(oldcol.r*255.0) + (uint(oldcol.g*255.0)<<8u);\n"
"  if ((oldcolor & 0x8000u) != 0u) {\n"
"   uint Rht = (((color >> 00) & 0x1Fu) + ((oldcolor >> 00) & 0x1Fu))>>1;\n"
"   uint Ght = (((color >> 05) & 0x1Fu) + ((oldcolor >> 05) & 0x1Fu))>>1;\n"
"   uint Bht = (((color >> 10) & 0x1Fu) + ((oldcolor >> 10) & 0x1Fu))>>1;\n"
"   uint MSBht = color & 0x8000u;\n"
"   color = MSBht | Rht | (Ght<<05) | (Bht<<10);\n"
"  }\n"
"  vec4 ret = VDP1COLOR(color);\n"
"  ret.b = float(((int(Rg*255.0)&0x7)>>1) | ((int(Gg*255.0)&0x7)>>1)<< 4  )/255.0;\n"
"  ret.a = float(((int(Bg*255.0)&0x7)>>1))/255.0;\n"
"  return ret;\n"
"}\n";

static char vdp1_draw_mesh_f[] =
"vec4 getMeshedPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid, out bool discarded)\n"
"{\n"
" valid = true;\n"
" discarded = false;\n"
/* ST-013-R3, Mesh: only the pixels whose X and Y have the same least
 * significant bit are drawn (X + Y even). The odd ones were drawn. */
" if (((int(P.x) ^ int(P.y)) & 1) != 0) valid = false;\n"
" if (valid) return getColoredPixel(pixcmd, uv, P, valid);\n"
" else return vec4(0.0);\n"
"}\n";

static char vdp1_draw_improved_mesh_f[] =
"vec4 getMeshedPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid, out bool discarded)\n"
"{\n"
" valid = true;\n"
" discarded = false;\n"
" vec4 ret = getColoredPixel(pixcmd, uv, P, valid);\n"
" if (valid) {\n"
"  ret.b = 1.0;\n"
"  imageStore(outMeshSurface,P,ret);\n"
"  discarded = true;\n"
" }\n"
" return vec4(0.0);\n"
"}\n";

static char vdp1_draw_no_mesh_f[] =
"vec4 getMeshedPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid, out bool discarded)\n"
"{\n"
" discarded = false;\n"
" return getColoredPixel(pixcmd, uv, P, valid);\n"
"}\n";

static char vdp1_draw_no_mesh_improved_f[] =
"vec4 getMeshedPixel(cmdparameter_struct pixcmd, vec2 uv, ivec2 P, out bool valid, out bool discarded)\n"
"{\n"
" discarded = false;\n"
" vec4 ret = getColoredPixel(pixcmd, uv, P, valid);\n"
" if (valid) imageStore(outMeshSurface,P,vec4(0.0));\n"
" return ret;\n"
"}\n";

static const char vdp1_draw_poly_test[] =
"bool isOnLine(ivec2 P, ivec2 P0, float slope){\n"
" int testY = int(floor(abs(float(P.x-P0.x)*slope) + 0.5));\n"
" return (testY == abs(P.y-P0.y));\n"
"}\n"
"bool onChangeAliased(ivec2 P, ivec2 P0, float slope, ivec2 a, int orientation) {\n"
"  if ((a.x == a.y)^^(orientation==1)) {\n"
"   if (!isOnLine(P+ivec2( a.x,0), P0, slope)) return false;\n"
"   if (!isOnLine(P+ivec2(0,-a.y), P0, slope)) return false;\n"
"   return true;\n"
"  }\n"
"  else {\n"
"   if (!isOnLine(P+ivec2(-a.x,0), P0, slope)) return false;\n"
"   if (!isOnLine(P+ivec2(0, a.y), P0, slope)) return false;\n"
"   return true;\n"
"  }\n"
"  return false;\n"
"}\n"
/* Recherche des lignes candidates, par groupe de travail.
 *
 * Chaque pixel du rectangle englobant parcourait les nbLineDraw lignes du
 * lot (jusqu'a NB_LINE_MAX_PER_DRAW = 512), en chargeant la structure
 * complete de chaque ligne avant de l'ecarter par son rectangle. Pour un
 * polygone L x H trace en H lignes, le cout etait L x H x H : c'est ce qui
 * dominait le temps GPU des scenes 3D.
 *
 * Le groupe de travail parcourt maintenant une seule fois les lignes du lot
 * (chaque invocation en prend une sur 64) et note, pour chacune de ses
 * rangees de pixels, l'intervalle [rowLo, rowHiP1 - 1] des lignes dont le
 * rectangle touche cette rangee et la bande de colonnes du groupe. Un pixel
 * ne parcourt ensuite que cet intervalle, toujours de la derniere ligne a la
 * premiere. Les lignes sautees sont exactement des lignes que le test de
 * rectangle (inchange, en tete de boucle) ecartait par "continue", sans
 * autre effet : le premier succes, donc la valeur ecrite, est le meme.
 *
 * Table des end codes : elle etait calculee par CHAQUE groupe de travail pour
 * toutes les rangees de la texture (texSize.y + 1 balayages de texSize.x
 * texels). Seules les rangees que ce groupe peut lire sont maintenant
 * calculees : la rangee de texture lue par getColor() ne depend que de
 * l'indice de la ligne touchee (uv.y = (idx + 0.5) / nbLines), de facon
 * monotone ; celles des lignes de l'intervalle du groupe sont donc entre
 * celles de ses deux extremites. Une rangee de marge de chaque cote couvre
 * un eventuel ecart d'arrondi entre ce calcul et celui de getColor(). Les
 * valeurs calculees sont les memes (meme getEndIndex()).
 *
 * Tableaux dimensionnes a 32 : WORKSIZE_P (vdp1_compute.c) vaut 8, et une
 * taille litterale evite de dependre de gl_WorkGroupSize comme taille de
 * tableau sur d'anciens pilotes. */
"shared uint rowLo[32];\n"
"shared uint rowHiP1[32];\n"
"uint lineTexRow(int k, int texH) {\n"
"  uint y = min(uint(floor(((float(cmd[k].idx)+0.5)/float(nbLines))*float(texH))), uint(texH)-1u);\n"
"  if ((cmd[k].misc & 0x2) == 0x2) y = uint(texH-1) - y;\n"
"  return y;\n"
"}\n"
"void main()\n"
"{\n"
" uint lid = gl_LocalInvocationID.y*gl_WorkGroupSize.x+gl_LocalInvocationID.x;\n"
" uint nThreads = gl_WorkGroupSize.x*gl_WorkGroupSize.y;\n"
" ivec2 wgOrigin = ivec2(gl_WorkGroupID.xy*gl_WorkGroupSize.xy) + bound;\n"
" int wgW = int(gl_WorkGroupSize.x);\n"
" int wgH = int(gl_WorkGroupSize.y);\n"
" if (lid < gl_WorkGroupSize.y) { rowLo[lid] = 0xFFFFFFFFu; rowHiP1[lid] = 0u; }\n"
" memoryBarrierShared();\n"
" barrier();\n"
" for (uint k = lid; k < uint(nbLineDraw); k += nThreads) {\n"
"  int lx0 = min(cmd[k].CMDXA, cmd[k].CMDXB);\n"
"  int lx1 = max(cmd[k].CMDXA, cmd[k].CMDXB);\n"
"  if ((lx1 < wgOrigin.x) || (lx0 > wgOrigin.x + wgW - 1)) continue;\n"
"  int r0 = max(min(cmd[k].CMDYA, cmd[k].CMDYB) - wgOrigin.y, 0);\n"
"  int r1 = min(max(cmd[k].CMDYA, cmd[k].CMDYB) - wgOrigin.y, wgH - 1);\n"
"  for (int r = r0; r <= r1; r++) {\n"
"   atomicMin(rowLo[r], k);\n"
"   atomicMax(rowHiP1[r], k + 1u);\n"
"  }\n"
" }\n"
" memoryBarrierShared();\n"
" barrier();\n"
" if ((cmd[0].CMDPMOD & 0x80u) == 0u) {\n"
"  ivec2 texSize = ivec2(((cmd[0].CMDSIZE >> 8) & 0x3Fu)<<3,cmd[0].CMDSIZE & 0xFFu );\n"
"  uint lo = 0xFFFFFFFFu;\n"
"  uint hi = 0u;\n"
"  for (int r = 0; r < wgH; r++) {\n"
"   if (rowHiP1[r] != 0u) { lo = min(lo, rowLo[r]); hi = max(hi, rowHiP1[r] - 1u); }\n"
"  }\n"
"  if (lo <= hi) {\n"
"   uint ya = lineTexRow(int(lo), texSize.y);\n"
"   uint yb = lineTexRow(int(hi), texSize.y);\n"
"   uint first = min(ya, yb);\n"
"   uint last = min(max(ya, yb) + 1u, uint(texSize.y));\n"
"   first = (first > 0u) ? (first - 1u) : 0u;\n"
"   uint index = first + lid;\n"
"   while (index <= last) {\n"
"    endIndex[index] = getEndIndex(cmd[0], index);\n"
"    index += nThreads;\n"
"   }\n"
"  }\n"
"  memoryBarrierShared();\n"
"  barrier();\n"
" }\n"
" ivec2 P = ivec2(gl_GlobalInvocationID.xy)+bound;\n"
" bool valid = clip(P,usrClip, sysClip, cmd[0].CMDPMOD);\n"
" if (!valid) return;\n"
" uint row = gl_LocalInvocationID.y;\n"
" if (rowHiP1[row] == 0u) return;\n"
" int idxLo = int(rowLo[row]);\n"
" for (int idx = int(rowHiP1[row]) - 1; idx >= idxLo; idx--) {\n"
"  if (P.x < min(cmd[idx].CMDXA,cmd[idx].CMDXB)) continue;\n"
"  if (P.x > max(cmd[idx].CMDXA,cmd[idx].CMDXB)) continue;\n"
"  if (P.y < min(cmd[idx].CMDYA,cmd[idx].CMDYB)) continue;\n"
"  if (P.y > max(cmd[idx].CMDYA,cmd[idx].CMDYB)) continue;\n"
"  cmdparameter_struct pixcmd = cmd[idx];\n"
"  ivec2 P0 = ivec2(pixcmd.CMDXA, pixcmd.CMDYA);\n"
"  ivec2 P1 = ivec2(pixcmd.CMDXB, pixcmd.CMDYB);\n"
"  ivec2 a = sign(P1-P0);\n"
"  if (a.x == 0) a.x = 1;\n"
"  if (a.y == 0) a.y = 1;\n"
"  ivec2 line = ivec2(pixcmd.CMDXB, pixcmd.CMDYB) - ivec2(pixcmd.CMDXA, pixcmd.CMDYA);\n"
"  float orientation = (abs(line.x) >= abs(line.y))?1.0:0.0;\n"
"  mat2 trans = mat2(orientation, 1.0-orientation, 1.0-orientation, orientation);\n"
"  P0 = ivec2(trans*vec2(P0));\n"
"  P1 = ivec2(trans*vec2(P1));\n"
"  ivec2 Pn = ivec2(trans*vec2(P));\n"
"  a = sign(P1-P0);\n"
"  if (a.x == 0) a.x = 1;\n"
"  if (a.y == 0) a.y = 1;\n"
"  int veclong = P1.x-P0.x+a.x;\n"
"  bool pixelOnLine = (P1.x == P0.x);\n"
"  float slope = 1.0;\n"
"  if (!pixelOnLine) {\n"
"    slope = float(P1.y-P0.y)/float(P1.x-P0.x);\n"
"    pixelOnLine = isOnLine(Pn, P0, slope);\n"
"  }\n"
"  if (antialiased && !pixelOnLine) pixelOnLine = (onChangeAliased((Pn), P0, slope, a, int(orientation)));\n"
"  if (pixelOnLine) {\n"
"   float dp = 0.5*float(a.x);\n"
"   bool discarded = false;\n"
"   if (veclong != 0) dp = (float(Pn.x-P0.x)+0.5*float(a.x))/float(veclong);\n"
"   vec4 pixout = getMeshedPixel(pixcmd, vec2(dp,(float(pixcmd.idx)+0.5)/float(nbLines)), P, valid, discarded);\n"
"   if(valid) {\n"
"    if (!discarded) imageStore(outSurface,P,pixout);\n"
"    return;\n"
"   }\n"
"  }\n"
" }\n"
"}\n";

static const char vdp1_clear_mesh_f_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"
"layout(local_size_x = %d, local_size_y = %d) in;\n"
"layout(rgba8, binding = 0) writeonly uniform image2D outMesh0;\n"
"layout(rgba8, binding = 1) writeonly uniform image2D outMesh1;\n"
"void main()\n"
"{\n"
"  ivec2 size = imageSize(outMesh0);\n"
"  ivec2 texel = ivec2(gl_GlobalInvocationID.x, gl_GlobalInvocationID.y);\n"
"  if (texel.x >= size.x || texel.y >= size.y ) return;\n"
"  imageStore(outMesh0, texel, vec4(0.0));\n"
"  imageStore(outMesh1, texel, vec4(0.0));\n"
"}\n";

static char vdp1_clear_mesh_f[ sizeof(vdp1_clear_mesh_f_base) + 64 ];

#ifdef __cplusplus
}
#endif

#endif //VDP1_PROG_COMPUTE_H
