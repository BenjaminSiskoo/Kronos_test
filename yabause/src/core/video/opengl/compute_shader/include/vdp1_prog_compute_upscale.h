#ifndef VDP1_PROG_COMPUTE_UPSCALE_H
#define VDP1_PROG_COMPUTE_UPSCALE_H

#include "ygl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QuoteIdent(ident) #ident
#define Stringify(macro) QuoteIdent(macro)


// To do: In order to know if a pixel has to be considered for a command,
// each command has o be expressed a set of lines (dx,dy) on AD segment, (dx2,dy2) on BC Segment
// if a pixel is on a line, it has to be considered as part of command => it shall simulate the per line rasterizer of the real VDP1

#define POLYGON 0
#define QUAD_POLY 1
#define POLYLINE 2
#define LINE 3
#define DISTORTED 4
#define QUAD 5
#define SYSTEM_CLIPPING 6
#define USER_CLIPPING 7

#define NB_COARSE_RAST_X 16
#define NB_COARSE_RAST_Y 16

#define QUEUE_SIZE 512

//#define SHOW_QUAD

static const char vdp1_write_f_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"
"layout(local_size_x = %d, local_size_y = %d) in;\n"
"layout(rgba8, binding = 0) writeonly uniform image2D outSurface;\n"
"layout(rgba8, binding = 1) readonly uniform image2D fbSurface;\n"
"layout(location = 2) uniform vec2 upscale;\n"
"void main()\n"
"{\n"
"  ivec2 size = imageSize(outSurface);\n"
"  ivec2 texel = ivec2(gl_GlobalInvocationID.x, gl_GlobalInvocationID.y);\n"
"  ivec2 coord = ivec2(int(texel.x * upscale.x),int(texel.y * upscale.y));\n"
"  texel.y = texel.y;\n"
/* BUG CORRIGE : la limite etait figee a (512,256), la moitie de la
 * vraie capacite du framebuffer VDP1 Hi-Res (1024x256). Tout pixel
 * source au-dela de X=512 etait silencieusement rejete ici, avant
 * meme d'etre copie vers la texture affichee -- exactement le
 * rognage observe a l'ecran, independamment de la region (NTSC/PAL)
 * et independamment des tailles de buffer cote C (deja corrigees).
 * On utilise desormais imageSize(fbSurface), qui reflete la taille
 * reelle de la texture source liee, quel que soit le mode VDP1. */
"  if (any(greaterThanEqual(coord, imageSize(fbSurface)))) return;"
"  vec4 pix = imageLoad(fbSurface, coord);\n"
"  if (pix.a != 0.0) imageStore(outSurface,texel,vec4(pix.r, pix.g, 0.0, 0.0));\n"
"}\n";

static char vdp1_write_f[ sizeof(vdp1_write_f_base) + 64 ];

static const char vdp1_read_f_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"
"layout(local_size_x = %d, local_size_y = %d) in;\n"
"layout(rgba8, binding = 0) readonly uniform image2D s_texture;  \n"
"layout(std430, binding = 1) writeonly buffer VDP1FB { uint Vdp1FB[]; };\n"
"layout(location = 2) uniform vec2 upscale;\n"
"void main()\n"
"{\n"
"  ivec2 size = imageSize(s_texture);\n"
"  ivec2 texel = ivec2(gl_GlobalInvocationID.x, gl_GlobalInvocationID.y);\n"
"  int x = int(texel.x * upscale.x);\n"
"  int y = int(texel.y * upscale.y);\n"
/* BUG CORRIGE : meme limite figee a 512x256 que vdp1_write_f
 * ci-dessus, avec en plus un stride (idx = x + y*512) egalement figé
 * -- doublement faux en Hi-Res (1024 de large). On utilise desormais
 * la taille reelle de s_texture pour la limite ET pour le stride,
 * afin que Vdp1FB[] garde une disposition ligne-major coherente avec
 * la texture source quelle que soit sa largeur. */
/* One frame buffer pixel covers s x s texels and all their invocations
 * stored to the same word: the value read back depended on which one ran
 * last. Only one texel per pixel stores now: the first one, moved one texel
 * to the right when needed so that its parity is that of X + Y. The mesh
 * pattern of the upscaled frame buffer is per texel: this way the CPU reads
 * a meshed part as the same checkerboard as at 1x. */
"  int s = int(1.0 / upscale.x + 0.5);\n"
"  int px = 0;\n"
"  if (s > 1) px = (int(texel.x) / s + int(texel.y) / s + (int(texel.x) / s + int(texel.y) / s) * s) & 1;\n"
"  if ((int(texel.x) %% s) != px || (int(texel.y) %% s) != 0) return;\n"
"  x = int(texel.x) / s;\n"
"  y = int(texel.y) / s;\n"
/* Pas de ligne = largeur du frame buffer VDP1 en pixels VDP1, et non
 * largeur de la texture : celle-ci vaut 512*scale (1024*scale en Hi-Res)
 * alors que x/y sont deja ramenes en coordonnees VDP1 par upscale
 * (= 1/scale). Le C relit ce tampon avec un pas de 512 (16 bpp,
 * pixIdx = addr >> 1) ou 1024 (8 bpp Hi-Res, pixIdx = addr) : avec
 * size.x comme pas, toute resolution interne > 1x faisait lire au CPU la
 * ligne y/2 (ou rien pour les lignes impaires), et a 4x le shader ecrivait
 * au-dela du SSBO (1024*256 mots). size.x*upscale.x redonne 512/1024. */
"  int fbw = int(float(size.x) * upscale.x + 0.5);\n"
"  if (x >= fbw || y >= size.y ) return;\n"
"  int idx = int(x) + int(y)*fbw;\n"
"  if (idx >= 1024*256) return;\n"
"  vec4 pix = imageLoad(s_texture, ivec2(vec2(texel.x,texel.y)));\n"
"  uint val = (uint(pix.r*255.0)<<24) | (uint(pix.g*255.0)<<16);\n"
"  Vdp1FB[idx] = val;\n"
"}\n";

static char vdp1_read_f[ sizeof(vdp1_read_f_base) + 64 ];

static const char vdp1_clear_f_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"
"layout(local_size_x = %d, local_size_y = %d) in;\n"
"layout(rgba8, binding = 0) writeonly uniform image2D outSurface;\n"
"layout(rgba8, binding = 1) writeonly uniform image2D outMesh;\n"
"layout(location = 2) uniform vec4 col;\n"
"layout(location = 3) uniform ivec4 limits;\n"
/* ST-013-R3 p.46 : en frame buffer 8 bits/pixel, EWDR bits 15~8
 * est la donnee des X PAIRS et bits 7~0 celle des X IMPAIRS.
 * colOdd porte la seconde valeur, xdiv le nombre de texels par
 * pixel de frame buffer VDP1 (la parite se juge en coordonnees
 * frame buffer, pas en texels). En 16 bits/pixel colOdd == col
 * et le test est neutre. */
"layout(location = 4) uniform vec4 colOdd;\n"
"layout(location = 5) uniform int xdiv;\n"
"void main()\n"
"{\n"
"  ivec2 size = imageSize(outSurface);\n"
"  ivec2 texel = ivec2(gl_GlobalInvocationID.x, gl_GlobalInvocationID.y);\n"
"  if (texel.x >= size.x || texel.y >= size.y ) return;\n"
"  if (texel.x < limits.x) return;\n"
"  if (texel.y < limits.y) return;\n"
"  if (texel.x > limits.z) return;\n"
"  if (texel.y > limits.w) return;\n"
"  int fbx = (xdiv > 1) ? (texel.x / xdiv) : texel.x;\n"
"  imageStore(outSurface, texel, ((fbx & 1) == 0) ? col : colOdd);\n"
"  imageStore(outMesh, texel, vec4(0.0));\n"
"}\n";

static char vdp1_clear_f[ sizeof(vdp1_clear_f_base) + 64 ];

#define COLINDEX(A) \
"int col"Stringify(A)" = (int("Stringify(A)".r*255.0) | (int("Stringify(A)".g*255.0)<<8));\n"

#define RECOLINDEX(A) \
"col"Stringify(A)" = (int("Stringify(A)".r*255.0) | (int("Stringify(A)".g*255.0)<<8));\n"

#define SHADOW(A) \
"if ((col"Stringify(A)" & 0x8000) != 0) { \n\
  int Rs = ((col"Stringify(A)" >> 00) & 0x1F)>>1;\n \
  int Gs = ((col"Stringify(A)" >> 05) & 0x1F)>>1;\n \
  int Bs = ((col"Stringify(A)" >> 10) & 0x1F)>>1;\n \
  int MSBs = (col"Stringify(A)" & 0x8000) >> 8;\n \
  "Stringify(A)".r = float(Rs | ((Gs & 0x7)<<5))/255.0;\n \
  "Stringify(A)".g = float((Gs>>3) | (Bs<<2) | MSBs)/255.0;\n \
} \n"

#define MSB_SHADOW(A) \
"int Rm = ((col"Stringify(A)" >> 00) & 0x1F);\n \
int Gm = ((col"Stringify(A)" >> 05) & 0x1F);\n \
int Bm = ((col"Stringify(A)" >> 10) & 0x1F);\n \
int MSBm = 0x80;\n \
"Stringify(A)".r = float(Rm | ((Gm & 0x7)<<5))/255.0;\n \
"Stringify(A)".g = float((Gm>>3) | (Bm<<2) | MSBm)/255.0;\n"

#define HALF_LUMINANCE(A) \
"int Rhl = ((col"Stringify(A)" >> 00) & 0x1F)>>1;\n \
int Ghl = ((col"Stringify(A)" >> 05) & 0x1F)>>1;\n \
int Bhl = ((col"Stringify(A)" >> 10) & 0x1F)>>1;\n \
int MSBhl = (col"Stringify(A)" & 0x8000) >> 8;\n \
"Stringify(A)".r = float(Rhl | ((Ghl & 0x7)<<5))/255.0;\n \
"Stringify(A)".g = float((Ghl>>3) | (Bhl<<2) | MSBhl)/255.0;\n"

#define HALF_TRANPARENT_MIX(A, B) \
"if ((col"Stringify(B)" & 0x8000) != 0) { \n\
  int Rht = (((col"Stringify(A)" >> 00) & 0x1F) + ((col"Stringify(B)" >> 00) & 0x1F))>>1;\n \
  int Ght = (((col"Stringify(A)" >> 05) & 0x1F) + ((col"Stringify(B)" >> 05) & 0x1F))>>1;\n \
  int Bht = (((col"Stringify(A)" >> 10) & 0x1F) + ((col"Stringify(B)" >> 10) & 0x1F))>>1;\n \
  int MSBht = (col"Stringify(A)" & 0x8000) >> 8;\n \
  "Stringify(A)".r = float(Rht | ((Ght & 0x7)<<5))/255.0;\n \
  "Stringify(A)".g = float((Ght>>3) | (Bht<<2) | MSBht)/255.0;\n \
}\n"

#define GOURAUD_PROCESS(A) "\
float Rg = float((col"Stringify(A)" >> 00) & 0x1F)/31.0;\n \
float Gg = float((col"Stringify(A)" >> 05) & 0x1F)/31.0;\n \
float Bg = float((col"Stringify(A)" >> 10) & 0x1F)/31.0;\n \
int MSBg = (col"Stringify(A)" & 0x8000) >> 8;\n \
Rg = clamp(Rg + mix(mix(pixcmd.G[0],pixcmd.G[3],gouraudcoord.x), mix(pixcmd.G[9],pixcmd.G[6],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
Gg = clamp(Gg+ mix(mix(pixcmd.G[1],pixcmd.G[4],gouraudcoord.x), mix(pixcmd.G[10],pixcmd.G[7],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
Bg = clamp(Bg + mix(mix(pixcmd.G[2],pixcmd.G[5],gouraudcoord.x), mix(pixcmd.G[11],pixcmd.G[8],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
"Stringify(A)".r = float((int(Rg*255.0)>>3) | (((int(Gg*255.0)>>3) & 0x7)<<5))/255.0;\n \
"Stringify(A)".g = float(((int(Gg*255.0)>>3)>>3) | ((int(Bg*255.0)>>3)<<2) | MSBg)/255.0;\n \
""\n"

#define GOURAUD_PROCESS_EXTENDED(A) "\
float Rg = float((col"Stringify(A)" >> 00) & 0x1F)/31.0;\n \
float Gg = float((col"Stringify(A)" >> 05) & 0x1F)/31.0;\n \
float Bg = float((col"Stringify(A)" >> 10) & 0x1F)/31.0;\n \
int MSBg = (col"Stringify(A)" & 0x8000) >> 8;\n \
Rg = clamp(Rg + mix(mix(pixcmd.G[0],pixcmd.G[3],gouraudcoord.x), mix(pixcmd.G[9],pixcmd.G[6],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
Gg = clamp(Gg+ mix(mix(pixcmd.G[1],pixcmd.G[4],gouraudcoord.x), mix(pixcmd.G[10],pixcmd.G[7],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
Bg = clamp(Bg + mix(mix(pixcmd.G[2],pixcmd.G[5],gouraudcoord.x), mix(pixcmd.G[11],pixcmd.G[8],gouraudcoord.x), gouraudcoord.y), 0.0, 1.0);\n \
"Stringify(A)".r = float((int(Rg*255.0)>>3) | (((int(Gg*255.0)>>3) & 0x7)<<5))/255.0;\n \
"Stringify(A)".g = float(((int(Gg*255.0)>>3)>>3) | ((int(Bg*255.0)>>3)<<2) | MSBg)/255.0;\n \
"Stringify(A)".b = float((int(Rg*255.0)&0x7) | (int(Gg*255.0)&0x7)<< 4  )/255.0;\n \
"Stringify(A)".a = float((int(Bg*255.0)&0x7))/255.0;\n \
""\n"

static const char vdp1_start_f_base[] =
SHADER_VERSION_COMPUTE
"#ifdef GL_ES\n"
"precision highp float;\n"
"#endif\n"

"struct cmdparameter_struct{ \n"
"  uint CMDCTRL;\n"
"  uint CMDLINK;\n"
"  uint CMDPMOD;\n"
"  uint CMDCOLR;\n"
"  uint CMDSRCA;\n"
"  uint CMDSIZE;\n"
"  int CMDXA;\n"
"  int CMDYA;\n"
"  int CMDXB;\n"
"  int CMDYB;\n"
"  int CMDXC;\n"
"  int CMDYC;\n"
"  int CMDXD;\n"
"  int CMDYD;\n"
"  uint CMDGRDA;\n"
"  uint w;\n"
"  uint h;\n"
"  uint flip;\n"
"  uint type;\n"
"  uint nbStep;\n"
"  float uAstepx;\n"
"  float uAstepy;\n"
"  float uBstepx;\n"
"  float uBstepy;\n"
"  float G[12];\n"
"};\n"

"layout(local_size_x = %d, local_size_y = %d) in;\n"
"layout(rgba8, binding = 0) uniform image2D outSurface;\n"
"layout(rgba8, binding = 1) writeonly uniform image2D meshSurface;\n"
"layout(std430, binding = 3) readonly buffer VDP1RAM { uint Vdp1Ram[]; };\n"
"layout(std430, binding = 6) readonly buffer CMD_LIST { \n"
"  cmdparameter_struct cmd[];\n"
"};\n"
"layout(location = 4) uniform bool is8bit;\n"
"layout(location = 7) uniform vec2 upscale;\n"
"layout(location = 8) uniform ivec2 sysClip;\n"
"layout(location = 9) uniform ivec4 usrClip;\n"
"layout(location = 10) uniform ivec2 tl;\n"
"shared uint endIndex[256];\n"
/* Etat partage par groupe de travail (voir main()) :
 *  - ecRow* : rangees de texture que les pixels du groupe peuvent lire
 *    (sprites QUAD), pour ne calculer que ces rangees de endIndex ;
 *  - stAB / stLo / stHiP1 : extremites A et B de chaque pas de
 *    isOnAQuadLine() (sprites deformes, polygones) et, par rangee de pixels
 *    du groupe, l'intervalle des pas qui peuvent la toucher.
 * Tableaux par rangee dimensionnes a 32 (local_size_y = 8, vdp1_compute.c). */
"#define UPS_STEP_MAX 512u\n"
"shared uint ecRowMin;\n"
"shared uint ecRowMax;\n"
"shared vec4 stAB[UPS_STEP_MAX];\n"
"shared uint stLo[32];\n"
"shared uint stHiP1[32];\n"
"bool useStepHull = false;\n"
/* Side of the LINE / POLYLINE hit by pixIsInside(): 0 = AB, 1 = BC,
 * 2 = CD, 3 = DA (Gouraud shading of that side, see main()). */
"int lineSide = 0;\n"

//===================================================================
"vec3 antiAliasedPoint( vec2 P,  vec2 P0, vec2 P1 )\n"
// dist_Point_to_Segment(): get the distance of a point to a segment
//     Input:  a Point P and a Segment S (P0, P1) (in any dimension)
//     Return: the x,y distance from P to S
"{\n"
"  vec2 v = P1 - P0;\n"
"  vec2 w = P - P0;\n"
"  float c1 = dot(w,v);\n"
"  float c2 = dot(v,v);\n"
"  float b = (c1+0.5) / (c2+1);\n"
"  vec2 Pb = P0 + b * v;\n"
"  return vec3(Pb,b);\n"
"}\n"

"vec3 aliasedPoint( vec2 P,  vec2 P0, vec2 P1 )\n"
// dist_Point_to_Segment(): get the distance of a point to a segment
//     Input:  a Point P and a Segment S (P0, P1) (in any dimension)
//     Return: the x,y distance from P to S
"{\n"
"  if (all(equal(P0,P1))) return vec3(P0, 0.0);\n"
"  float r = 0.0;\n"
"  if (abs(P1.y-P0.y) > abs(P1.x-P0.x)) {\n"
"    if(P1.y != P0.y) r = (P.y-P0.y)/(P1.y-P0.y);\n"
"    else r = (P.x-P0.x)/(P1.x-P0.x);\n"
"  } else {\n"
"    if(P1.x != P0.x) r = (P.x-P0.x)/(P1.x-P0.x);\n"
"    else r = (P.y-P0.y)/(P1.y-P0.y);\n"
"  }"
"  if (r >= 1.0) return vec3(P1, 1.0);\n"
"  else if (r <= 0.0) return vec3(P0, 0.0);\n"
"  else return vec3(P0 + ((P1-P0) * r), r);\n"
"}\n"

"uint isOnALine( vec2 P, vec2 V0, vec2 V1, out vec2 uv){\n"
//A pixel shall be considered as part of an aliased line if all coordinates of the pixel center to the line is shorter than 0.5, which is the horizontal or vertical half-size of the pixel
//This represent the behavior of aliasing as displayed in vdp1 spec.
"  vec2 A = V0+vec2(0.5);\n" //Get the center of the first point
"  vec2 B = V1+vec2(0.5);\n" //Get the center of the last point
"  vec3 d = aliasedPoint(P+vec2(0.5), A, B);\n" //Get the projection of the point P to the line segment
"  if (all(lessThanEqual(abs(floor(d.xy)-floor(P+vec2(0.5))), vec2(0.5*upscale)))) {\n" //If the line is passing through the same pixel as the point P
"    float ux= d.z;\n" //u is the relative distance from first point to projected position
"    float uy= 0.5;\n" //v is the ratio between the current line and the total number of lines
"    uv = vec2(ux,uy);\n"
"    return 1u;\n"
"  }\n"
"  return 0u;\n"
"}\n"

/* One step of isOnAQuadLine: the line of Saturn pixels from A to B, each
 * pixel being upscale x upscale internal pixels (A, B: top-left corners).
 * The segment used to go from the centre of A's pixel to the centre of B's,
 * so the projection test (0 <= d.z <= 1) dropped the internal pixels
 * between the centre and the outer edge of the first and last Saturn
 * pixels: half a Saturn pixel minus half an internal pixel at each end
 * (one internal pixel at 2x). Two distorted sprites or polygons side by
 * side (B + 1 = next A, as games build them) then left a gap of one whole
 * Saturn pixel between them (Astal at 2x: vertical line through the hero
 * and his shadow). At 1x the extension is 0 and nothing changes.
 * The segment is now extended along its direction to the outer edges of
 * the end pixels, in the max norm (a 45 degree line reaches the corner
 * pixel). uv.x is d.z on that segment: the Saturn pixel k of a 1:1 line
 * reads texel k on every internal pixel. uv.y keeps the projection on the
 * centre segment (clamped), as before. */
"vec4 lineStepTest(vec2 P, vec2 A, vec2 B){\n"
"  vec2 A2 = A + upscale/2.0;\n"
"  vec2 B2 = B + upscale/2.0;\n"
"  vec2 dv = B2 - A2;\n"
"  float m = max(abs(dv.x), abs(dv.y));\n"
"  vec2 Ae = A2;\n"
"  vec2 Be = B2;\n"
"  if (m > 0.0) {\n"
"    vec2 e = (dv / m) * (upscale/2.0 - vec2(0.5));\n"
"    Ae -= e;\n"
"    Be += e;\n"
"  }\n"
"  vec3 d = antiAliasedPoint(P+vec2(0.5), Ae, Be);\n"
"  if ((distance(d.xy, P+vec2(0.5)) < (length(upscale/2.0)+0.25)) && (d.z>=0.0) && (d.z<=1.0)) {\n"
"    float dz0 = clamp(antiAliasedPoint(P+vec2(0.5), A2, B2).z, 0.0, 1.0);\n"
"    return vec4(1.0, d.z, dz0, 0.0);\n"
"  }\n"
"  return vec4(0.0);\n"
"}\n"

/* Avec useStepHull, les extremites de chaque pas viennent de stAB[] (memes
 * additions successives que A += sA / B += sB ci-dessous, faites une fois
 * par groupe dans main()) et seuls les pas de l'intervalle de la rangee sont
 * parcourus, dans le meme ordre croissant. Un pas hors de l'intervalle ne
 * peut satisfaire le test de la boucle : le premier pas
 * retenu, donc uv, est le meme. */
"uint isOnAQuadLineHull( vec2 P, vec2 V0, vec2 V1, vec2 V2, vec2 V3, uint step, out vec2 uv){\n"
"  uint r = gl_LocalInvocationID.y;\n"
"  uint iEnd = stHiP1[r];\n"
"  for (uint i=stLo[r]; i<iEnd; i++) {\n"
"    vec2 A = stAB[i].xy;\n"
"    vec2 B = stAB[i].zw;\n"
"    vec4 t = lineStepTest(P, A, B);\n"
"    if (t.x != 0.0) {\n"
"      vec2 PTop = V0 + t.z*(V1 - V0);\n"
"      vec2 PDown = V3 + t.z*(V2 - V3);\n"
"      uv.x = t.y;\n"
"      if (any(notEqual(upscale, vec2(1.0)))) uv.y = length(P - PTop)/(length(PDown - PTop) + length(floor(upscale/2.0)*2.0));\n"
"      else uv.y = (float(i)+0.5)/float(step+1);\n"
"      return 1u;\n"
"    }\n"
"  }\n"
"  return 0u;\n"
"}\n"

"uint isOnAQuadLine( vec2 P, vec2 V0, vec2 V1, vec2 V2, vec2 V3, vec2 sA, vec2 sB, uint step, out vec2 uv){\n"
"  if (useStepHull) return isOnAQuadLineHull(P, V0, V1, V2, V3, step, uv);\n"
"  uint ret = 0u;\n"
"  vec2 A = V0;\n"
"  vec2 B = V1;\n"
"  for (uint i=0; i<=step; i++) {\n"
//A pixel shall be considered as part of an anti-aliased line if the distance of the pixel center to the line is shorter than (sqrt(0.5), which is the diagonal of the pixel
//This represent the behavior of antialiasing as displayed in vdp1 spec.
"    vec4 t = lineStepTest(P, A, B);\n" //Projection of P on the step's line, extended to the outer pixel edges
"    if (t.x != 0.0) {\n" //Distance to the line and projection inside the segment
"      vec2 PTop = V0 + t.z*(V1 - V0);\n"
"      vec2 PDown = V3 + t.z*(V2 - V3);\n"
"      uv.x = t.y;\n" //u is the relative distance from first point to projected position
"      if (any(notEqual(upscale, vec2(1.0)))) uv.y = length(P - PTop)/(length(PDown - PTop) + length(floor(upscale/2.0)*2.0));\n" //uy is the ratio between P postion and the length of the line at this ux postion.
"      else uv.y = (float(i)+0.5)/float(step+1);\n"
"      return 1u;\n"
"    }\n"
"    A += sA;\n"
"    B += sB;\n"
"  }\n"
"  return ret;\n"
"}\n"

/* A and C: vertices A and C of a normal or scaled sprite, times upscale.
 * Both are drawn (inclusive, like the 1x path, which draws the sprite as
 * lines from A to B), so each axis covers the Saturn pixels from
 * min(A, C) to max(A, C). V0 is the outer edge of A's pixel, V1 the outer
 * edge of C's pixel: when C < A (sprite mirrored by its coordinates) the
 * outer edge of A is one Saturn pixel (upscale) to the right of / below A.
 * uv is then 0 at A and 1 at C whatever the orientation. */
"uint isOnAQuad(vec2 P, vec2 A, vec2 C, out vec2 uv) {\n"
"  bvec2 rev = lessThan(C, A);\n"
"  vec2 V0 = A + mix(vec2(0.0), upscale, rev);\n"
"  vec2 V1 = C + mix(upscale, vec2(0.0), rev);\n"
"  if (any(lessThan(P, min(V0,V1))) || any(greaterThanEqual(P, max(V0,V1)))) return 0u;\n"
" uv = (P + vec2(0.5) - V0)/(V1 - V0);\n"
" return 1u;\n"
// "  //B--------C\n"
// "  //|\n"
// "  //|---M\n"
// "  //A\n"
// "  vec2 AB = floor(vec2 (0.0, V1.y-V0.y) / upscale);\n"
// "  vec2 CB = floor(vec2 (V1.x - V0.x, 0.0) / upscale);\n"
// "  vec2 MB = floor((P - vec2 (V0.x, V0.y)) /upscale);\n"
// "  vec2 size = vec2(dot(CB, CB), dot(AB, AB));\n"
// "  float ux = dot(CB, MB);\n"
// "  float uy = dot(AB, MB) + 1.0;\n"
// "  if (((ux >= 0.0) && (ux<=size.x)) && ((uy >= 0.0) && (uy<=size.y))) {\n"
// "      uv = vec2(ux, uy)/size;\n"
// "      return 1u;\n"
// "  }\n"
// "  return 0u;\n"
"}\n"

"uint pixIsInside (vec2 Pin, out vec2 uv, out vec4 pixOut){\n"
"  vec2 Quad[4];\n"
"//Bounding box test\n"
"  Quad[0] = vec2(cmd[0].CMDXA,cmd[0].CMDYA)*upscale;\n"
"  Quad[1] = vec2(cmd[0].CMDXB,cmd[0].CMDYB)*upscale;\n"
"  Quad[2] = vec2(cmd[0].CMDXC,cmd[0].CMDYC)*upscale;\n"
"  Quad[3] = vec2(cmd[0].CMDXD,cmd[0].CMDYD)*upscale;\n"
"  if ((cmd[0].type == "Stringify(DISTORTED)") || (cmd[0].type == "Stringify(POLYGON)")) {\n"
"    return isOnAQuadLine(Pin, Quad[0], Quad[1], Quad[2], Quad[3], vec2(cmd[0].uAstepx, cmd[0].uAstepy)*upscale, vec2(cmd[0].uBstepx, cmd[0].uBstepy)*upscale, uint(float(cmd[0].nbStep)), uv);\n"
"  } else {\n"
"    if ((cmd[0].type == "Stringify(QUAD)")  || (cmd[0].type == "Stringify(QUAD_POLY)")) {\n"
"     return isOnAQuad(Pin, Quad[0], Quad[2], uv);\n"
"    } else if (cmd[0].type == "Stringify(POLYLINE)") {\n"
"      if (isOnALine(Pin, Quad[0], Quad[1], uv) != 0u) { lineSide = 0; return 1u; }\n"
"      if (isOnALine(Pin, Quad[1], Quad[2], uv) != 0u) { lineSide = 1; return 1u; }\n"
"      if (isOnALine(Pin, Quad[2], Quad[3], uv) != 0u) { lineSide = 2; return 1u; }\n"
"      if (isOnALine(Pin, Quad[3], Quad[0], uv) != 0u) { lineSide = 3; return 1u; }\n"
"      return 0u;\n"
"    } else if (cmd[0].type == "Stringify(LINE)") {\n"
"      if (isOnALine(Pin, Quad[0], Quad[1], uv) != 0u) return 1u;\n"
"    }\n"
"  }\n"
"  return 0u;\n"
"}\n"

"uint Vdp1RamReadByte(uint addr) {\n"
"  addr &= 0x7FFFFu;\n"
"  uint read = Vdp1Ram[addr>>2];\n"
"  return (read>>(8*(addr&0x3u)))&0xFFu;\n"
"}\n"

"uint Vdp1RamReadWord(uint addr) {\n"
"  addr &= 0x7FFFFu;\n"
"  uint read = Vdp1Ram[addr>>2];\n"
"  if( (addr & 0x02u) != 0u ) { read >>= 16; } \n"
"  return (((read) >> 8 & 0xFFu) | ((read) & 0xFFu) << 8);\n"
"}\n"

"vec4 VDP1COLOR(uint CMDCOLR) {\n"
" if (is8bit)"
"  return vec4(float((CMDCOLR>>0)&0xFFu)/255.0,0.0,0.0,0.0);\n"
" else"
"  return vec4(float((CMDCOLR>>0)&0xFFu)/255.0,float((CMDCOLR>>8)&0xFFu)/255.0,0.0,0.0);\n"
"}\n"

/* ST-013-R3 6.3: HSS = 1 disables the end codes when the sprite is REDUCED
 * horizontally only; the dot holding the code is then drawn with its colour.
 * Displayed width: the larger of AB and DC, as Vdp1DistortedSpriteDraw() and
 * the 1x path (cmd->hss) take it. */
"bool hssReduce(cmdparameter_struct pixcmd){\n"
"  uint dispw = uint(max(abs(pixcmd.CMDXB - pixcmd.CMDXA), abs(pixcmd.CMDXC - pixcmd.CMDXD))) + 1u;\n"
"  return ((pixcmd.CMDPMOD & 0x1000u) != 0u) && (dispw < pixcmd.w);\n"
"}\n"

/* Texture row and column of uv. The flips mirror the integer index: the
 * former 1.0 - uv.y - 1.0/h was negative on the whole last row of a flipped
 * sprite, and the conversion of a negative float to uint is undefined. */
"uint texRow(cmdparameter_struct pixcmd, float v){\n"
"  uint y = min(uint(floor(float(pixcmd.h)*v)), pixcmd.h-1u);\n"
"  return ((pixcmd.flip & 0x2u) != 0u) ? (pixcmd.h-1u - y) : y;\n"
"}\n"
"uint texColumn(cmdparameter_struct pixcmd, float u){\n"
"  uint x = min(uint(u*float(pixcmd.w)), pixcmd.w-1u);\n"
"  return ((pixcmd.flip & 0x1u) != 0u) ? (pixcmd.w-1u - x) : x;\n"
"}\n"

"vec4 ReadSpriteColor(cmdparameter_struct pixcmd, vec2 uv, vec2 texel, out bool discarded){\n"
"  vec4 color = vec4(0.0);\n"
/* Meme borne que dans getColor() du chemin non-upscale : isOnAQuadLine()
 * accepte d.z == 1.0, donc uv peut valoir exactement 1.0 pour les
 * distorted sprites et les polygones. Sans min(), x == w et
 * pos = y*w + w lit le premier texel de la ligne suivante, ce qui fait
 * apparaitre le bord gauche de la texture a droite du quad. */
"  uint y = texRow(pixcmd, uv.y);\n"
"  uint x = texColumn(pixcmd, uv.x);\n"
"  uint pos = y*pixcmd.w+x;\n"

"  uint charAddr = ((pixcmd.CMDSRCA * 8)& 0x7FFFFu) + pos;\n"
"  uint dot;\n"
"  bool SPD = ((pixcmd.CMDPMOD & 0x40u) != 0);\n"
"  bool END = ((pixcmd.CMDPMOD & 0x80u) != 0);\n"
/* ST-013-R3 6.3 p.87 : la coupure suit le sens de trace. Avec H-flip
 * la colonne de coupure est une borne BASSE en espace texture. */
"  bool hflipEC = ((pixcmd.flip & 0x1u) == 0x1u);\n"
"  if ((!END) && (hflipEC ? (x < endIndex[y]) : (x > endIndex[y]))) {discarded = true; return vec4(0.0);}\n"
"  discarded = false;\n"
"  bool endCode = (!END) && !hssReduce(pixcmd);\n"
"  switch ((pixcmd.CMDPMOD >> 3) & 0x7u)\n"
"  {\n"
"    case 0:\n"
"    {\n"
"      // 4 bpp Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFF0u;\n"
"      uint i;\n"
"      charAddr = pixcmd.CMDSRCA * 8 + pos/2;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"       if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"       else dot = (dot)&0xFu;\n"
"      if ((dot == 0x0Fu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if ((dot == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"      else color = VDP1COLOR(dot | colorBank);\n"
"      break;\n"
"    }\n"
"    case 1:\n"
"    {\n"
"      // 4 bpp LUT mode\n"
"       uint temp;\n"
"       charAddr = pixcmd.CMDSRCA * 8 + pos/2;\n"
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
"       if ((dot == 0x0Fu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if ((dot == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"       else {\n"
"         temp = Vdp1RamReadWord((dot * 2 + colorLut));\n"
"         color = VDP1COLOR(temp);\n"
"       }\n"
"       break;\n"
"    }\n"
"    case 2:\n"
"    {\n"
"      // 8 bpp(64 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFC0u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if ((dot == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"      else {\n"
"        color = VDP1COLOR((dot & 0x3Fu) | colorBank);\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 3:\n"
"    {\n"
"      // 8 bpp(128 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF80u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if ((dot == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"      else {\n"
"        color = VDP1COLOR((dot & 0x7Fu) | colorBank);\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 4:\n"
"    {\n"
"      // 8 bpp(256 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF00u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if ((dot == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"      else {\n"
"          color = VDP1COLOR(dot | colorBank);\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 5:\n"
"    {\n"
"      // 16 bpp Bank mode\n"
"      uint temp;\n"
"      charAddr += pos;\n"
"      temp = Vdp1RamReadWord(charAddr);\n"
"      if ((temp == 0x7FFFu) && endCode) {\n"
"        discarded = true;\n"
"      }\n"
"      else if (((temp & 0x8000u) == 0) && (!SPD)) {\n"
"        discarded = true;\n"
"      }\n"
"      else {\n"
"        color = VDP1COLOR(temp);\n"
"      }\n"
"      break;\n"
"    }\n"
"    default:\n"
"      break;\n"
"  }\n"
"  return color;\n"
"}\n"

"vec4 extractPolygonColor(cmdparameter_struct pixcmd){\n"
"  return VDP1COLOR(pixcmd.CMDCOLR);\n"
"};\n"

"uint getEndIndex(cmdparameter_struct pixcmd, uint y)\n"
"{\n"
"  uint color = 0;\n"
"  uint nbEnd = 0;\n"
"  ivec2 texSize = ivec2(((pixcmd.CMDSIZE >> 8) & 0x3F)<<3,pixcmd.CMDSIZE & 0xFF );\n"
/* ST-013-R3 6.3 p.86-87 :
 *  - le comptage des 2 end codes suit le sens de trace (H-flip) ;
 *  - HSS=1 ne neutralise les end codes qu'en REDUCTION horizontale.
 *    En agrandissement (largeur affichee >= largeur du caractere) ils
 *    restent actifs. Ce test manquait completement ici alors qu'il
 *    existait dans vdp1_prog_compute.h. */
"  bool hflip = ((pixcmd.flip & 0x1u) == 0x1u);\n"
"  bool hss = hssReduce(pixcmd);\n"
"  for (uint i=0; i<uint(texSize.x); i++) {\n"
"   uint x = hflip ? (uint(texSize.x)-1u) - i : i;\n"
"   uint pos = y*uint(texSize.x)+x;\n"
"   uint charAddr = ((pixcmd.CMDSRCA * 8)& 0x7FFFFu) + pos;\n"
"   uint dot;\n"
"   switch ((pixcmd.CMDPMOD >> 3) & 0x7u)\n"
"   {\n"
"    case 0:\n"
"    {\n"
"      // 4 bpp Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFF0u;\n"
"      charAddr = pixcmd.CMDSRCA * 8 + pos/2;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"      else dot = (dot)&0xFu;\n"
"      if ((dot == 0x0Fu) && !hss) {\n"
"       nbEnd += 1;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 1:\n"
"    {\n"
"      // 4 bpp LUT mode\n"
"       charAddr = pixcmd.CMDSRCA * 8 + pos/2;\n"
"       dot = Vdp1RamReadByte(charAddr);\n"
"       if ((x & 0x1u) == 0u) dot = (dot>>4)&0xFu;\n"
"       else dot = (dot)&0xFu;\n"
"       if ((dot == 0x0Fu) && !hss) {\n"
"        nbEnd += 1;\n"
"       }\n"
"       break;\n"
"    }\n"
"    case 2:\n"
"    {\n"
"      // 8 bpp(64 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFFC0u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 3:\n"
"    {\n"
"      // 8 bpp(128 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF80u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 4:\n"
"    {\n"
"      // 8 bpp(256 color) Bank mode\n"
"      uint colorBank = pixcmd.CMDCOLR & 0xFF00u;\n"
"      dot = Vdp1RamReadByte(charAddr);\n"
"      if ((dot == 0xFFu) && !hss) {\n"
"       nbEnd += 1;\n"
"      }\n"
"      break;\n"
"    }\n"
"    case 5:\n"
"    {\n"
"      // 16 bpp Bank mode\n"
"      uint temp;\n"
"      charAddr += pos;\n"
"      temp = Vdp1RamReadWord(charAddr);\n"
"      if ((temp == 0x7FFFu) && !hss) {\n"
"       nbEnd += 1;\n"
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
"   if (nbEnd >= 2) return x;"
"  }\n"
/* Sentinelle orientee : voir vdp1_prog_compute.h. */
" return hflip ? 0u : 1024u;\n"
"}\n"

/* Table des end codes (endIndex) : seuls les sprites (DISTORTED, QUAD) la
 * lisent, dans ReadSpriteColor(). Elle etait recalculee en entier
 * (texSize.y + 1 rangees de texSize.x texels) par chaque groupe de travail,
 * et pour toute commande ; en 4x, un sprite de 64 x 64 occupe 1024 groupes.
 *
 * Chaque invocation determine maintenant d'abord si son pixel est trace et
 * sa coordonnee de texture (memes calculs, dans le meme ordre ; les
 * "return" anticipes sont remplaces par l'indicateur alive, rien n'etant
 * ecrit avant), puis note la rangee de texture que ReadSpriteColor() lira,
 * avec la meme expression. Le groupe ne calcule ensuite que les rangees
 * [min - 1, max + 1] (marge contre un ecart d'arrondi), avec le meme
 * getEndIndex() : chaque pixel lit la meme valeur qu'avant. Les autres
 * types de commande ne lisent jamais la table : elle n'est plus calculee. */
"void main()\n"
"{\n"
" uint lid = gl_LocalInvocationID.y*gl_WorkGroupSize.x+gl_LocalInvocationID.x;\n"
" uint nThreads = gl_WorkGroupSize.x*gl_WorkGroupSize.y;\n"
" ivec2 wgOrigin = ivec2(gl_WorkGroupID.xy*gl_WorkGroupSize.xy)+tl;\n"
" int wgW = int(gl_WorkGroupSize.x);\n"
" int wgH = int(gl_WorkGroupSize.y);\n"
" bool needEC = ((cmd[0].CMDPMOD & 0x80u) == 0) && ((cmd[0].type == "Stringify(DISTORTED)") || (cmd[0].type == "Stringify(QUAD)"));\n"
" if (lid == 0u) { ecRowMin = 0xFFFFFFFFu; ecRowMax = 0u; }\n"
/* Pas candidats de isOnAQuadLine() (DISTORTED, POLYGON).
 * Un pas i est retenu par un pixel P si la projection de P + 0.5 sur le segment
 * [A + upscale/2, B + upscale/2] tombe dans le segment (0 <= d.z <= 1) a
 * une distance < length(upscale/2) + 0.25 de P + 0.5 : P + 0.5 est alors
 * dans le rectangle du segment elargi de ce rayon. On garde, par rangee du
 * groupe, l'intervalle des pas dont ce rectangle (elargi d'un pixel de plus
 * par securite) touche la rangee et les colonnes du groupe. Au-dela de UPS_STEP_MAX pas, la boucle d'origine est utilisee.
 * lineStepTest() prolonge le segment de upscale/2 - 0.5 a chaque bout
 * (norme max) : le rayon recoit 0.5 * max(upscale) de plus pour rester un
 * majorant. */
" if (((cmd[0].type == "Stringify(DISTORTED)") || (cmd[0].type == "Stringify(POLYGON)")) && (uint(float(cmd[0].nbStep)) < UPS_STEP_MAX)) {\n"
"  uint step = uint(float(cmd[0].nbStep));\n"
"  if (lid == 0u) {\n"
"   vec2 A = vec2(cmd[0].CMDXA,cmd[0].CMDYA)*upscale;\n"
"   vec2 B = vec2(cmd[0].CMDXB,cmd[0].CMDYB)*upscale;\n"
"   vec2 sA = vec2(cmd[0].uAstepx, cmd[0].uAstepy)*upscale;\n"
"   vec2 sB = vec2(cmd[0].uBstepx, cmd[0].uBstepy)*upscale;\n"
"   for (uint i=0u; i<=step; i++) {\n"
"    stAB[i] = vec4(A, B);\n"
"    A += sA;\n"
"    B += sB;\n"
"   }\n"
"  }\n"
"  if (lid < gl_WorkGroupSize.y) { stLo[lid] = 0xFFFFFFFFu; stHiP1[lid] = 0u; }\n"
"  memoryBarrierShared();\n"
"  barrier();\n"
"  float rad = length(upscale/2.0) + 0.25 + 1.0 + 0.5*max(upscale.x, upscale.y);\n"
"  float gx0 = float(wgOrigin.x) + 0.5;\n"
"  float gx1 = float(wgOrigin.x + wgW - 1) + 0.5;\n"
"  for (uint i = lid; i <= step; i += nThreads) {\n"
"   vec2 A2 = stAB[i].xy + upscale/2.0;\n"
"   vec2 B2 = stAB[i].zw + upscale/2.0;\n"
"   vec2 lo = min(A2, B2) - vec2(rad);\n"
"   vec2 hi = max(A2, B2) + vec2(rad);\n"
"   int r0 = 0;\n"
"   int r1 = -1;\n"
"   if ((hi.x >= gx0) && (lo.x <= gx1)) {\n"
"    r0 = max(int(floor(lo.y - 0.5)) - wgOrigin.y, 0);\n"
"    r1 = min(int(ceil(hi.y - 0.5)) - wgOrigin.y, wgH - 1);\n"
"   }\n"
"   for (int r = r0; r <= r1; r++) {\n"
"    atomicMin(stLo[r], i);\n"
"    atomicMax(stHiP1[r], i + 1u);\n"
"   }\n"
"  }\n"
"  useStepHull = true;\n"
" }\n"
" memoryBarrierShared();\n"
" barrier();\n"
"  vec4 finalColor = vec4(0.0);\n"
"  vec4 meshColor = vec4(0.0);\n"
"  vec4 newColor = vec4(0.0);\n"
"  vec4 outColor = vec4(0.0);\n"
"  vec4 pixFB = vec4(0.0);\n"
"  vec3 tag = vec3(0.0);\n"
"  cmdparameter_struct pixcmd;\n"
"  bool discarded = false;\n"
"  vec2 texcoord = vec2(0);\n"
"  vec2 gouraudcoord = vec2(0.0);\n"
"  ivec2 size = imageSize(outSurface);\n"
"  ivec2 pos = ivec2(gl_GlobalInvocationID.xy)+tl;\n"
"  bool alive = !(pos.x >= size.x || pos.y >= size.y);\n"
"  vec2 texel = vec2(float(pos.x),float(-pos.y));\n"
"  texel.y = -texel.y;\n"

"  uint zone = 0;\n"
"  vec2 OriginTexel = texel;\n"
"  vec2 uv = vec2(0.0);\n"
"  newColor = vec4(0.0);\n"
"  outColor = vec4(0.0);\n"
"  texel = OriginTexel;\n"
"  if (alive) alive = (pixIsInside(texel, uv, pixFB) != 0);\n"
"  pixcmd = cmd[0];\n"
/* Gouraud of a LINE or of a POLYLINE side: from the value of its first
 * vertex to the one of its last (ST-013-R3: a line uses the entries A and B
 * of the table only). GOURAUD_PROCESS interpolates G[0..2] -> G[3..5] on one
 * edge and G[9..11] -> G[6..8] on the other: both get the side's two values. */
"  if ((pixcmd.type == "Stringify(POLYLINE)") || (pixcmd.type == "Stringify(LINE)")) {\n"
"    int va = (pixcmd.type == "Stringify(LINE)") ? 0 : lineSide;\n"
"    int vb = (pixcmd.type == "Stringify(LINE)") ? 1 : ((lineSide + 1) & 3);\n"
"    for (int c = 0; c < 3; c++) {\n"
"      float ga = cmd[0].G[va*3+c];\n"
"      float gb = cmd[0].G[vb*3+c];\n"
"      pixcmd.G[c] = ga; pixcmd.G[9+c] = ga;\n"
"      pixcmd.G[3+c] = gb; pixcmd.G[6+c] = gb;\n"
"    }\n"
"  }\n"
"  if (alive && any(greaterThanEqual(vec2(pos),vec2(sysClip+ivec2(1))*upscale))) { \n"
"    alive = false;\n"
"  }"
"  if (alive && (((pixcmd.CMDPMOD >> 9) & 0x3u) == 2u)) {\n"
"//Draw inside\n"
"    if (any(lessThan(vec2(pos),vec2(usrClip.xy)*upscale)) || any(greaterThanEqual(vec2(pos),vec2(usrClip.zw+ivec2(1))*upscale))) alive = false;\n"
"  }\n"
"  if (alive && (((pixcmd.CMDPMOD >> 9) & 0x3u) == 3u)) {\n"
"//Draw outside\n"
"    if (all(greaterThanEqual(vec2(pos),vec2(usrClip.xy)*upscale)) && all(lessThan(vec2(pos),vec2(usrClip.zw+ivec2(1))*upscale))) alive = false;\n"
"  }\n"
"  texcoord = uv;\n"
"  gouraudcoord = texcoord;\n"
"  if (needEC) {\n"
"   if (alive) {\n"
"    uint ty = texRow(pixcmd, texcoord.y);\n"
"    atomicMin(ecRowMin, ty);\n"
"    atomicMax(ecRowMax, ty);\n"
"   }\n"
"   memoryBarrierShared();\n"
"   barrier();\n"
"   if (ecRowMin <= ecRowMax) {\n"
"    ivec2 texSize = ivec2(((cmd[0].CMDSIZE >> 8) & 0x3F)<<3,cmd[0].CMDSIZE & 0xFF );\n"
"    uint first = (ecRowMin > 0u) ? (ecRowMin - 1u) : 0u;\n"
"    uint last = min(ecRowMax + 1u, uint(texSize.y));\n"
"    uint index = first + lid;\n"
"    while (index <= last) {\n"
"     endIndex[index] = getEndIndex(cmd[0], index);\n"
"     index += nThreads;\n"
"    }\n"
"   }\n"
"   memoryBarrierShared();\n"
"   barrier();\n"
"  }\n"
"  if (!alive) return;\n"
"  if (pixcmd.type <= "Stringify(LINE)") {\n"
"    newColor = extractPolygonColor(pixcmd);\n"
"  } else if (pixcmd.type <= "Stringify(QUAD)") {\n"
"    newColor = ReadSpriteColor(pixcmd, texcoord, texel, discarded);\n"
"  }\n"
"  if (discarded) return;\n"
"  texel = OriginTexel;\n"
     COLINDEX(newColor);

static char vdp1_start_f[ sizeof(vdp1_start_f_base) + 64 ];

static const char vdp1_banding_f[] =
"    if ((pixcmd.CMDPMOD & 0x8000u) == 0x8000u) {\n"
"       //MSB shadow\n"
"      finalColor = imageLoad(outSurface, ivec2(texel));\n"
       COLINDEX(finalColor)
       MSB_SHADOW(finalColor)
"      outColor = finalColor;\n"
"    } else {\n"
"      switch (pixcmd.CMDPMOD & 0x7u){\n"
"        case 0u: {\n"
"           // replace_mode\n"
"          outColor = newColor;\n"
"          }; break;\n"
"        case 1u: {\n"
"           //shadow_mode,\n"
"           finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           SHADOW(finalColor)
"          outColor = finalColor;\n"
"          }; break;\n"
"        case 2u: {\n"
"           //half_luminance_mode,\n"
           HALF_LUMINANCE(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 3u: {\n"
"           //half_trans_mode,\n"
"          finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           HALF_TRANPARENT_MIX(newColor, finalColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 4u: {\n"
"           //gouraud_mode,\n"
           GOURAUD_PROCESS(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 6u: {\n"
"           //gouraud_half_luminance_mode,\n"
           GOURAUD_PROCESS(newColor)
           RECOLINDEX(newColor)
           HALF_LUMINANCE(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 7u: {\n"
"           //gouraud_half_trans_mode,\n"
           GOURAUD_PROCESS(newColor)
           RECOLINDEX(newColor)
"          finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           HALF_TRANPARENT_MIX(newColor, finalColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        default:\n"
"          return;\n"
"          break;\n"
"      }\n"
"    }\n";

static const char vdp1_no_banding_f[] =
"    if ((pixcmd.CMDPMOD & 0x8000u) == 0x8000u) {\n"
"     //MSB shadow\n"
"      finalColor = imageLoad(outSurface, ivec2(texel));\n"
       COLINDEX(finalColor)
       MSB_SHADOW(finalColor)
"      outColor = finalColor;\n"
"    } else {\n"
"      switch (pixcmd.CMDPMOD & 0x7u){\n"
"        case 0u: {\n"
"           // replace_mode\n"
"          outColor = newColor;\n"
"          }; break;\n"
"        case 1u: {\n"
"           //shadow_mode,\n"
"          finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           SHADOW(finalColor)
"          outColor = finalColor;\n"
"          }; break;\n"
"        case 2u: {\n"
"           //half_luminance_mode,\n"
           HALF_LUMINANCE(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 3u: {\n"
"           //half_trans_mode,\n"
"          finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           HALF_TRANPARENT_MIX(newColor, finalColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 4u: {\n"
"           //gouraud_mode,\n"
           GOURAUD_PROCESS_EXTENDED(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 6u: {\n"
"           //gouraud_half_luminance_mode,\n"
           GOURAUD_PROCESS_EXTENDED(newColor)
           RECOLINDEX(newColor)
           //MSB bits in .ba has to be divided by two also...
           HALF_LUMINANCE(newColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        case 7u: {\n"
"           //gouraud_half_trans_mode,\n"
           GOURAUD_PROCESS_EXTENDED(newColor)
           RECOLINDEX(newColor)
           //MSB bits in .ba has to be divided by two also...
"          finalColor = imageLoad(outSurface, ivec2(texel));\n"
           COLINDEX(finalColor)
           HALF_TRANPARENT_MIX(newColor, finalColor)
"          outColor = newColor;\n"
"          }; break;\n"
"        default:\n"
"          discarded = true;\n"
"          break;\n"
"      }\n"
"    }\n";

static const char vdp1_standard_mesh_f[] =
"//Normal mesh\n"
"  tag = vec3(0.0);\n"
"  if ((pixcmd.CMDPMOD & 0x100u)==0x100u){\n"//IS_MESH
/* X + Y even only, as at 1x (vdp1_draw_mesh_f). */
"    if (((int(texel.x) ^ int(texel.y)) & 1) != 0) return;\n"
"  }\n";

static const char vdp1_improved_mesh_f[] =
"//Improved mesh\n"
"  if ((pixcmd.CMDPMOD & 0x100u)==0x100u){\n"//IS_MESH
"    tag.rg = outColor.rg;\n"
"    tag.b = 1.0;\n"
"    outColor = imageLoad(outSurface, ivec2(texel));\n"
"  } else {\n"
"    tag = vec3(0.0);\n"
"  }\n";

static const char vdp1_continue_mesh_f[] =
"      meshColor.rgb = tag;\n"
"      finalColor = outColor;\n";

static const char vdp1_continue_no_mesh_f[] =
"      finalColor = outColor;\n";

static const char vdp1_end_f[] =
"  imageStore(outSurface,ivec2(int(pos.x), int(pos.y)),finalColor);\n"
"}\n";

static const char vdp1_end_mesh_f[] =
"  imageStore(outSurface,ivec2(int(pos.x), int(pos.y)),finalColor);\n"
"  imageStore(meshSurface,ivec2(int(pos.x), int(pos.y)),meshColor);\n"
"}\n";

#ifdef __cplusplus
}
#endif

#endif //VDP1_PROG_COMPUTE_UPSCALE_H
