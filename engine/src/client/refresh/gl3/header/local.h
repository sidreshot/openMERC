/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2016-2017 Daniel Gibson
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Local header for the OpenGL3 refresher.
 *
 * =======================================================================
 *
 * OpenMerc: MAX_LIGHTMAPS raised to 8 for Soldier of Fortune maps;
 * si3DlmTrans shader for lightmapped translucent surfaces; SoF image fields
 * (SPEC-002 image type, .m32 kind/flags, detail and damage images), the SoF
 * 2D and effect shaders, declarations of header/sof.h. Package I4c: t scroll
 * of flowing surfaces and gl_fogmode 1 fog in the 3D uniform block and draw
 * commands.
 * Implements: SPEC-002, SPEC-410, SPEC-412, SPEC-413
 */


#ifndef SRC_CLIENT_REFRESH_GL3_HEADER_LOCAL_H_
#define SRC_CLIENT_REFRESH_GL3_HEADER_LOCAL_H_

#include <stddef.h> // NULL in the inline state helpers below (gcc and clang do not get it through the GL headers)

#ifdef IN_IDE_PARSER
  // this is just a hack to get proper auto-completion in IDEs:
  // using system headers for their parsers/indexers but glad for real build
  // (in glad glFoo is just a #define to glad_glFoo or sth, which screws up autocompletion)
  // (you may have to configure your IDE to #define IN_IDE_PARSER, but not for building!)
#ifdef YQ2_GL3_GLES3
  #include <GLES3/gl32.h>
#else // desktop GL3
  #define GL_GLEXT_PROTOTYPES 1
  #include <GL/gl.h>
  #include <GL/glext.h>
#endif

#else

#ifdef YQ2_GL3_GLES3
  #include "../glad-gles3/include/glad/glad.h"
  // yes, this is a bit hacky, but it works :-P
  #define glDepthRange glDepthRangef
#else // desktop GL3
  #include "../glad/include/glad/glad.h"
#endif

#endif

/* the GLSL header of GLES builds: GLSL ES gives sampler arrays, shadow samplers and 3D samplers no default
   precision (compile error) and int only mediump (flag bits above 15 lost) */
#define GL3_GLES_HEADER "#version 300 es\nprecision highp float;\nprecision highp int;\n" \
	"precision highp sampler2DArray;\nprecision highp sampler2DArrayShadow;\nprecision highp sampler2DShadow;\n" \
	"precision highp sampler3D;\n"

#ifdef YQ2_GL3_GLES3
/* GLES 3.0 has no per-buffer colour mask (its user - the SSR material writes - is a desktop path) */
#define glColorMaski(i, r, g, b, a) ((void)0)
#endif

/* gl3_sdl.c / gl3_win32.c: counts the GL contexts made - GL objects of an older one are gone (a glIsProgram
   to find that out waits for the driver to finish all queued work) */
extern int gl3_contextgen;

/*
 * OpenMerc: a shadow of the GL state that the Ghoul emulator and the shadow / beam passes used to ask the driver
 * for once per model and per pass (glIsEnabled, glGetIntegerv(GL_BLEND_SRC_RGB / GL_CULL_FACE_MODE),
 * glGetBooleanv(GL_DEPTH_WRITEMASK)): with a threaded driver each query waits for the driver thread. Every
 * renderer source includes this header, so the setters below go through the shadow and the queries of the
 * tracked state read it. GL3_StateReset() when a context is made (the GL defaults).
 */
typedef struct
{
	GLboolean blend, cull, depthtest, depthmask, polyoffset;
	GLenum bsrc, bdst, cullmode, depthfunc;
	GLfloat dnear, dfar;
} gl3glstate_t;

extern gl3glstate_t gl3gls;

static inline void
GL3_StateReset(void)
{
	gl3gls.blend = gl3gls.cull = gl3gls.depthtest = GL_FALSE;
	gl3gls.depthmask = GL_TRUE;
	gl3gls.bsrc = GL_ONE;
	gl3gls.bdst = GL_ZERO;
	gl3gls.cullmode = GL_BACK;
	gl3gls.polyoffset = GL_FALSE;
	gl3gls.depthfunc = GL_LESS;
	gl3gls.dnear = 0;
	gl3gls.dfar = 1;
}

static inline GLboolean *
GL3_StateCap(GLenum cap)
{
	switch (cap)
	{
		case GL_BLEND: return &gl3gls.blend;
		case GL_CULL_FACE: return &gl3gls.cull;
		case GL_DEPTH_TEST: return &gl3gls.depthtest;
		case GL_POLYGON_OFFSET_FILL: return &gl3gls.polyoffset;
		default: return NULL;
	}
}

static inline void
GL3_StEnable(GLenum cap)
{
	GLboolean *s = GL3_StateCap(cap);

	if (s)
	{
		*s = GL_TRUE;
	}

	glad_glEnable(cap);
}

static inline void
GL3_StDisable(GLenum cap)
{
	GLboolean *s = GL3_StateCap(cap);

	if (s)
	{
		*s = GL_FALSE;
	}

	glad_glDisable(cap);
}

static inline GLboolean
GL3_StIsEnabled(GLenum cap)
{
	GLboolean *s = GL3_StateCap(cap);

	return s ? *s : glad_glIsEnabled(cap);
}

static inline void
GL3_StBlendFunc(GLenum s, GLenum d)
{
	gl3gls.bsrc = s;
	gl3gls.bdst = d;
	glad_glBlendFunc(s, d);
}

static inline void
GL3_StDepthMask(GLboolean m)
{
	gl3gls.depthmask = m ? GL_TRUE : GL_FALSE;
	glad_glDepthMask(m);
}

static inline void
GL3_StCullFace(GLenum m)
{
	gl3gls.cullmode = m;
	glad_glCullFace(m);
}

static inline void
GL3_StDepthFunc(GLenum f)
{
	gl3gls.depthfunc = f;
	glad_glDepthFunc(f);
}

static inline void
GL3_StDepthRange(GLfloat n, GLfloat f)
{
	gl3gls.dnear = n;
	gl3gls.dfar = f;
#ifdef YQ2_GL3_GLES3
	glad_glDepthRangef(n, f);
#else
	glad_glDepthRange(n, f);
#endif
}

static inline void
GL3_StGetFloatv(GLenum p, GLfloat *v)
{
	if (p == GL_DEPTH_RANGE)
	{
		v[0] = gl3gls.dnear;
		v[1] = gl3gls.dfar;
		return;
	}

	glad_glGetFloatv(p, v);
}

static inline void
GL3_StGetIntegerv(GLenum p, GLint *v)
{
	switch (p)
	{
		case GL_DEPTH_FUNC: *v = (GLint)gl3gls.depthfunc; return;
		case GL_BLEND_SRC_RGB: case GL_BLEND_SRC_ALPHA: *v = (GLint)gl3gls.bsrc; return;
		case GL_BLEND_DST_RGB: case GL_BLEND_DST_ALPHA: *v = (GLint)gl3gls.bdst; return;
		case GL_CULL_FACE_MODE: *v = (GLint)gl3gls.cullmode; return;
		case GL_BLEND: *v = gl3gls.blend; return;
		case GL_CULL_FACE: *v = gl3gls.cull; return;
		case GL_DEPTH_TEST: *v = gl3gls.depthtest; return;
		case GL_DEPTH_WRITEMASK: *v = gl3gls.depthmask; return;
		default: glad_glGetIntegerv(p, v); return;
	}
}

static inline void
GL3_StGetBooleanv(GLenum p, GLboolean *v)
{
	switch (p)
	{
		case GL_DEPTH_WRITEMASK: *v = gl3gls.depthmask; return;
		case GL_BLEND: *v = gl3gls.blend; return;
		case GL_CULL_FACE: *v = gl3gls.cull; return;
		case GL_DEPTH_TEST: *v = gl3gls.depthtest; return;
		default: glad_glGetBooleanv(p, v); return;
	}
}

#undef glEnable
#undef glDisable
#undef glIsEnabled
#undef glBlendFunc
#undef glDepthMask
#undef glCullFace
#undef glGetIntegerv
#undef glGetBooleanv
#undef glDepthFunc
#undef glDepthRange
#undef glGetFloatv
#define glEnable GL3_StEnable
#define glDisable GL3_StDisable
#define glIsEnabled GL3_StIsEnabled
#define glBlendFunc GL3_StBlendFunc
#define glDepthMask GL3_StDepthMask
#define glCullFace GL3_StCullFace
#define glGetIntegerv GL3_StGetIntegerv
#define glGetBooleanv GL3_StGetBooleanv
#define glDepthFunc GL3_StDepthFunc
#define glDepthRange GL3_StDepthRange
#define glGetFloatv GL3_StGetFloatv

/* gl3_shaders.c: uniform locations looked up in per-frame code, cached by (program, name literal); a deleted
   program or a new context clears the cache */
GLint GL3_UniformLoc(GLuint prog, const char *name);
void GL3_UniformCacheClear(void);

/* gl3_sdl.c / gl3_win32.c: a GL entry point of the current context */
void *GL3_GetProcAddress(const char *name);

static inline void
GL3_StDeleteProgram(GLuint p)
{
	GL3_UniformCacheClear();
	glad_glDeleteProgram(p);
}

#undef glDeleteProgram
#define glDeleteProgram GL3_StDeleteProgram

#include "../../ref_shared.h"

#include <stddef.h> // offsetof()
#include <ctype.h> // tolower(), isalpha() - MSVC brings it with stdlib, the NDK does not

#include "HandmadeMath.h"

#define DG_DYNARR_ASSERT(cond, msg) \
	((cond) ? (void)0 : Com_Error(ERR_FATAL, "DG_dynarr.h error: %s\n", msg))

#if 0 // only use this for development ..
#define STUB_ONCE(msg) do { \
		static int show=1; \
		if(show) { \
			show = 0; \
			Com_Printf("STUB: %s() %s\n", __FUNCTION__, msg); \
		} \
	} while(0);
#else // .. so make this a no-op in released code
#define STUB_ONCE(msg)
#endif

// a wrapper around glVertexAttribPointer() to stay sane
// (caller doesn't have to cast to GLintptr and then void*)
static inline void
qglVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, GLintptr offset)
{
	glVertexAttribPointer(index, size, type, normalized, stride, (const void*)offset);
}

static inline void
qglVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, GLintptr offset)
{
	glVertexAttribIPointer(index, size, type, stride, (void*)offset);
}

// attribute locations for vertex shaders
enum {
	GL3_ATTRIB_POSITION   = 0,
	GL3_ATTRIB_TEXCOORD   = 1, // for normal texture
	GL3_ATTRIB_LMTEXCOORD = 2, // for lightmap
	GL3_ATTRIB_COLOR      = 3, // per-vertex color
	GL3_ATTRIB_NORMAL     = 4, // vertex normal
	GL3_ATTRIB_LIGHTFLAGS = 5, // uint, each set bit means "dyn light i affects this surface"
	GL3_ATTRIB_BEVEL      = 6
};

// always using RGBA now, GLES3 on RPi4 doesn't work otherwise
// and I think all modern GPUs prefer 4byte pixels over 3bytes
static const int gl3_solid_format = GL_RGBA;
static const int gl3_alpha_format = GL_RGBA;
static const int gl3_tex_solid_format = GL_RGBA;
static const int gl3_tex_alpha_format = GL_RGBA;

extern unsigned gl3_rawpalette[256];
extern unsigned d_8to24table[256];

// for stats
extern int gl3_num3Ddraws, gl3_num2Ddraws, gl3_numBufferVtxData, gl3_numBufferUniforms;

typedef struct
{
	const char *renderer_string;
	const char *vendor_string;
	const char *version_string;
	const char *glsl_version_string;

	int major_version;
	int minor_version;

	// ----

	qboolean anisotropic; // is GL_EXT_texture_filter_anisotropic supported?
	qboolean s3tc; // OpenMerc: GL_EXT_texture_compression_s3tc
	qboolean debug_output; // is GL_ARB_debug_output supported?
	qboolean stencil; // Do we have a stencil buffer?

	// ----

	float max_anisotropy;
} gl3config_t;

typedef struct
{
	GLuint shaderProgram;
	GLint uniVblend;
	GLint uniLmScalesOrTime; // for 3D it's lmScales, for 2D underwater PP it's time
	hmm_vec4 lmScales[4];
} gl3ShaderInfo_t;

typedef struct
{
	GLfloat gamma;
	GLfloat intensity;
	GLfloat intensity2D; // for HUD, menus etc

		// entries of std140 UBOs are aligned to multiples of their own size
		// so we'll need to pad accordingly for following vec4
		GLfloat _padding;

	hmm_vec4 color;
} gl3UniCommon_t;

typedef struct
{
	hmm_mat4 transMat4;
} gl3Uni2D_t;

typedef struct
{
	hmm_mat4 transProjViewMat4; // gl3state.projMat3D * gl3state.viewMat3D - so we don't have to do this in the shader
	hmm_mat4 transModelMat4;

	GLfloat scroll; // for SURF_FLOWING
	GLfloat time; // for warping surfaces like water & possibly other things
	GLfloat alpha; // for translucent surfaces (water, glass, ..)
	GLfloat overbrightbits; // gl3_overbrightbits, applied to lightmaps (and elsewhere to models)
	GLfloat particleFadeFactor; // gl3_particle_fade_factor, higher => less fading out towards edges

	GLfloat lightScaleForTurb; // surfaces with SURF_DRAWTURB (water, lava) don't have lightmaps, use this instead
	GLfloat scrollT; // OpenMerc (I4c): SoF flowing surfaces scroll along t too (SPEC-410)
	GLfloat emissive; // OpenMerc GFX-modern: emissive weight of SURF_LIGHT faces for bloom (gl3_post.c), 0 otherwise

	/* OpenMerc (I4c): OpenGL-style linear fog of gl_fogmode 1 (SPEC-410 Fog regions) */
	hmm_vec4 fogColor;  // rgb, a unused
	hmm_vec4 fogPlane;  // view forward xyz, -forward . eye: fog distance = |plane . p|
	hmm_vec4 fogParams; // start, end, enabled (0/1), unused
	hmm_vec4 omTexDim;  // OpenMerc GFX-modern: texture size of the face (texCoord * size = texture units), r_om_pdlight
	hmm_vec4 omPdl;     // OpenMerc GFX-modern: per-pixel SoF dlights: enabled, scale, normal term, unused
} gl3Uni3D_t;

extern const hmm_mat4 gl3_identityMat4;

typedef struct
{
	vec3_t origin;
	GLfloat _padding;
	vec3_t color;
	GLfloat intensity;
} gl3UniDynLight;

typedef struct
{
	gl3UniDynLight dynLights[MAX_DLIGHTS];
	GLuint numDynLights;
	GLfloat _padding[3];
} gl3UniLights_t;

enum {
	// width and height used to be 128, so now we should be able to get the same lightmap data
	// that used 32 lightmaps before into one, so 4 lightmaps should be enough
	BLOCK_WIDTH = 1024,
	BLOCK_HEIGHT = 512,
	LIGHTMAP_BYTES = 4,
	MAX_LIGHTMAPS = 8, // OpenMerc: SoF lightmaps reach 119x119 samples (SPEC-101); 2 pages in stock maps

	MAX_LIGHTMAPS_PER_SURFACE = MAXLIGHTMAPS // 4
};

typedef struct
{
	// TODO: what of this do we need?
	qboolean fullscreen;

	int prev_mode;

	// each lightmap consists of 4 sub-lightmaps allowing changing shadows on the same surface
	// used for switching on/off light and stuff like that.
	// most surfaces only have one really and the remaining for are filled with dummy data
	GLuint lightmap_textureIDs[MAX_LIGHTMAPS][MAX_LIGHTMAPS_PER_SURFACE]; // instead of lightmap_textures+i use lightmap_textureIDs[i]

	GLuint currenttexture; // bound to GL_TEXTURE0
	int currentlightmap; // lightmap_textureIDs[currentlightmap] bound to GL_TEXTURE1
	GLuint currenttmu; // GL_TEXTURE0 or GL_TEXTURE1

	// FBO for postprocess effects (like under-water-warping)
	GLuint ppFBO;
	GLuint ppFBtex; // ppFBO's texture for color buffer
	int ppFBtexWidth, ppFBtexHeight;
	GLuint ppFBrbo; // ppFBO's renderbuffer object for depth and stencil buffer
	qboolean ppFBObound; // is it currently bound (rendered to)?

	//float camera_separation;
	//enum stereo_modes stereo_mode;

	GLuint currentVAO;
	GLuint currentVBO;
	GLuint currentEBO;
	GLuint currentShaderProgram;
	GLuint currentUBO;

	// NOTE: make sure si2D is always the first shaderInfo (or adapt GL3_ShutdownShaders() and GL3_SetDrawCmdShader())
	gl3ShaderInfo_t si2D;      // shader for rendering 2D with textures
	gl3ShaderInfo_t si2Dtinted; // shader for rendering 2D with textures and color tinting
	gl3ShaderInfo_t si2Dcolor; // shader for rendering 2D with flat colors
	gl3ShaderInfo_t si2DpostProcess; // shader to render postprocess FBO, when *not* underwater
	gl3ShaderInfo_t si2DpostProcessWater; // shader to apply water-warp postprocess effect

	gl3ShaderInfo_t si3Dlm;        // a regular opaque face (e.g. from brush) with lightmap (alpha tested: grates, fences)
	gl3ShaderInfo_t si3DlmNoDl;    // OpenMerc: si3Dlm without the dynamic light code (faces no light reaches)
	gl3ShaderInfo_t si3DlmOpaque;  // OpenMerc: the same without discard - a texture without alpha keeps early depth / LRZ
	// TODO: lm-only variants for gl_lightmap 1
	gl3ShaderInfo_t si3Dtrans;     // transparent is always w/o lightmap
	gl3ShaderInfo_t si3DcolorOnly; // used for beams - no lightmaps
	gl3ShaderInfo_t si3Dturb;      // for water etc - always without lightmap
	gl3ShaderInfo_t si3DlmFlow;    // for flowing/scrolling things with lightmap (conveyor, ..?)
	gl3ShaderInfo_t si3DlmTrans;   // OpenMerc: translucent surface with lightmap (SoF stores lightmaps for them)
	gl3ShaderInfo_t si3DtransFlow; // for transparent flowing/scrolling things (=> no lightmap)
	gl3ShaderInfo_t si3Dsky;       // guess what..
	gl3ShaderInfo_t si3Dsprite;    // for sprites
	gl3ShaderInfo_t si3DspriteAlpha; // for sprites with alpha-testing

	gl3ShaderInfo_t si3Dalias;      // for models
	gl3ShaderInfo_t si3DaliasColor; // for models w/ flat colors

	// OpenMerc: SoF 2D drawing (fixed-function state emulated per vertex) and 3D effects
	gl3ShaderInfo_t siSoF2D;
	gl3ShaderInfo_t siSoFfx;
	gl3ShaderInfo_t siSoFglass; /* GFX-modern r_om_glass (gl3_glass.c) */

	// NOTE: make sure siParticle is always the last shaderInfo (or adapt GL3_ShutdownShaders())
	gl3ShaderInfo_t siParticle; // for particles. surprising, right?

	GLuint vao3D, vbo3D, ebo3D; // gl3_3D_vtx_t: position, UVs, normal, light flags and packed bevel distances
	GLuint vaoAlias, vboAlias, eboAlias; // for models, using 9 floats as (x,y,z, s,t, r,g,b,a)
	GLuint vaoParticle, vboParticle; // for particles, using 9 floats (x,y,z, size,distance, r,g,b,a)

	// UBOs and their data
	gl3UniCommon_t uniCommonData;
	gl3Uni2D_t uni2DData;
	gl3Uni3D_t uni3DData;
	gl3UniLights_t uniLightsData;
	GLuint uniCommonUBO;
	GLuint uni2DUBO;
	GLuint uni3DUBO;
	GLuint uniLightsUBO;

	hmm_mat4 projMat3D;
	hmm_mat4 viewMat3D;
} gl3state_t;


// drawcommands using gl3_3D_vtx_t, for batching
typedef struct gl3drawCmd_s {
	GLuint		texnum;
	signed char	lmtexnum;
	signed char	shaderIdx;

	// index into gl3_main.c transModelMats; 0 always is identity matrix
	unsigned short transModelMatIdx;

	float		scroll; // for gl3state.uni3DData.scroll
	float		scrollT; // OpenMerc (I4c): for gl3state.uni3DData.scrollT (DCFlag_UseScroll)
	short		fogregion; // OpenMerc (I4c): gl_fogmode 1 region, -1 none (DCFlag_UseFog)
	float		lightScaleForTurb; // for gl3state.uni3DData.lightScaleForTurb
	float		emissive; // OpenMerc GFX-modern: for gl3state.uni3DData.emissive (bloom)
	float		texdim[2]; // OpenMerc GFX-modern: for gl3state.uni3DData.omTexDim (r_om_pdlight), 0 otherwise
	GLuint		detailtex; // OpenMerc: detail texture applied by the world program (0 none, GL3_Detail_InShader)
	float		detail[4]; // its scale s t, scroll s t
	float		alpha; // either part of color or for gl3state.uni3DData.alpha
	byte		color[3]; // for uniCommonData.color; its alpha chan is in .alpha
	byte		flags;    // gl3drawCmd_Flags
	byte		styles[MAXLIGHTMAPS]; // indexes into r_newrefdef.lightstyles[]; 255 means "ignore"
	byte		src; // OpenMerc GFX-modern: 1 the indices are into the static world buffer (GL3_World_AddPoly)
	unsigned short micro; /* low byte: finish + axis; high byte: masonry layer + parallax */

	// the following are set in GL3_BufferAndDraw3D()
	int			idxBufOffset;
	int			numElements; // in index buffer
} gl3drawCmd_t;

// for gl3drawCmd_t::flags
enum gl3drawCmd_Flags {
	DCFlag_DisableDepthMask =  1, // glDepthMask() - GL_FALSE if bit is set
	DCFlag_Blend            =  2, // GL_BLEND (glEnable/glDisable)
	DCFlag_PolyOffsetFill   =  4, // GL_POLYGON_OFFSET_FILL (glEnable/glDisable) - for gl_zfix
	DCFlag_UseColor         =  8,
	DCFlag_UseScroll        = 16,
	DCFlag_UseLmStyles      = 32,
	DCFlag_UseLightScaleForTurb = 64,
	DCFlag_UseFog           = 128, // OpenMerc (I4c): linear fog of gl_fogmode 1 (fogregion)

	// TODO: DCFlag_SameAsPrevious = 255 for "don't check, just merge into previous command"?
};

// create an "empty" gl3drawCmd_t with sane defaults
static inline gl3drawCmd_t
GL3_CreateDrawCmd(void)
{
	gl3drawCmd_t ret = {0};
	ret.alpha = 1.0f;
	ret.styles[0] = 255;
	ret.lmtexnum = -1;
	ret.shaderIdx = -1;
	ret.fogregion = -1;
	// the other values can remain 0/NULL

	return ret;
}

extern gl3config_t gl3config;
extern gl3state_t gl3state;

enum {
	_gl3_numShaders = 1 + ((offsetof(gl3state_t, siParticle) - offsetof(gl3state_t, si2D)) / sizeof(gl3ShaderInfo_t))
};

static inline void
GL3_SetDrawCmdShader(gl3drawCmd_t* drawCmd, const gl3ShaderInfo_t* shader)
{
	if(shader == NULL)
	{
		drawCmd->shaderIdx = -1;
		return;
	}
	ptrdiff_t offset = shader - &gl3state.si2D;
	if( offset >= 0 && offset < _gl3_numShaders)
	{
		drawCmd->shaderIdx = offset;
	}
	else
	{
		assert(0 && "invalid shader!");
		drawCmd->shaderIdx = -1;
	}
}

static inline gl3ShaderInfo_t*
GL3_GetDrawCmdShader(const gl3drawCmd_t* drawCmd)
{
	unsigned shaderIdx = drawCmd->shaderIdx;
	if(shaderIdx >= _gl3_numShaders) // because it's unsigned this also handles shaderIdx -1
		return NULL;
	return &gl3state.si2D + shaderIdx;
}

extern int gl3_visframecount; /* bumped when going to a new PVS */
extern int gl3_framecount; /* used for dlight push checking */

extern int gl3_viewcluster, gl3_viewcluster2, gl3_oldviewcluster, gl3_oldviewcluster2;

extern int c_brush_polys, c_alias_polys;

extern qboolean IsHighDPIaware;

/* NOTE: struct image_s* is what re.RegisterSkin() etc return so no gl3image_s!
 *       (I think the client only passes the pointer around and doesn't know the
 *        definition of this struct, so this being different from struct image_s
 *        in ref_gl should be ok)
 */
typedef struct image_s
{
	char name[MAX_QPATH];               /* game path, including extension */
	imagetype_t type;
	int width, height;                  /* source image */
	//int upload_width, upload_height;    /* after power of two and picmip */
	int registration_sequence;          /* 0 = free */
	struct msurface_s *texturechain;    /* for sort-by-texture world drawing */
	GLuint texnum;                      /* gl texture binding */
	float sl, tl, sh, th;               /* 0,0 - 1,1 unless part of the scrap */
	qboolean scrap;
	qboolean has_alpha;
	qboolean is_lava; // DG: added for lava brightness hack

	/* OpenMerc: Soldier of Fortune image data (SPEC-002, SPEC-100, SPEC-413) */
	int softype;                        /* SOFIMG_*, SOFIMG_INTERNAL for renderer-made images */
	int m32flags;                       /* .m32 flags (0x800 = has alpha) */
	int kind;                           /* .m32 kind bits */
	int animrate;                       /* low byte of .m32 value: frames per second (texinfo 0x1000) */
	struct image_s *detail;             /* second-pass texture (detail or environment map) */
	struct image_s *damage;             /* damaged variant */
	float detail_scale[2];
	float detail_shift[2];
	float detail_scroll[2];
	int omgloss;                        /* GFX-modern r_om_ssr: material class + 1 (0 = not worked out yet) */
	int omglossgen;                     /* ... for this generation of the material table (gl3_material.c) */
	byte ommasonry;                     /* optional UV relief layer, 0 if not mapped */
	int omlamp;                         /* GFX-modern: a little lamp by its name (indicator, switch, button lit):
	                                       0 = not worked out yet, 1 = no, 2 = yes */
	float omglass[4];                   /* GFX-modern r_om_glass: the clear pane of a see-through texture - its mean
	                                       colour (0..1) and alpha; alpha <= 0: no pane band (gl3_glass.c) */
#ifndef YQ2_GL3_GLES3
	vec3_t omreflectance;               /* mean wall colour for diffuse model lighting */
#endif
} gl3image_t;

enum {MAX_GL3TEXTURES = 1024};

// include this down here so it can use gl3image_t
#include "model.h"

typedef struct
{
	int current_lightmap_texture; // index into gl3state.lightmap_textureIDs[]

	//msurface_t *lightmap_surfaces[MAX_LIGHTMAPS]; - no more lightmap chains, lightmaps are rendered multitextured

	int allocated[BLOCK_WIDTH];

	/* the lightmap texture data needs to be kept in
	   main memory so texsubimage can update properly */
	byte lightmap_buffers[MAX_LIGHTMAPS_PER_SURFACE][4 * BLOCK_WIDTH * BLOCK_HEIGHT];
} gl3lightmapstate_t;

extern gl3model_t *gl3_worldmodel;

extern float gl3depthmin, gl3depthmax;

extern cplane_t frustum[4];

extern vec3_t gl3_origin;

extern gl3image_t *gl3_notexture; /* use for bad textures */
extern gl3image_t *gl3_particletexture; /* little dot for particles */

extern int gl_filter_min;
extern int gl_filter_max;

static inline void
GL3_UseProgram(GLuint shaderProgram)
{
	if(shaderProgram != gl3state.currentShaderProgram)
	{
		gl3state.currentShaderProgram = shaderProgram;
		glUseProgram(shaderProgram);
	}
}

static inline void
GL3_BindVAO(GLuint vao)
{
	if(vao != gl3state.currentVAO)
	{
		gl3state.currentVAO = vao;
		glBindVertexArray(vao);
	}
}

static inline void
GL3_BindVBO(GLuint vbo)
{
	if(vbo != gl3state.currentVBO)
	{
		gl3state.currentVBO = vbo;
		glBindBuffer(GL_ARRAY_BUFFER, vbo);
	}
}

static inline void
GL3_BindEBO(GLuint ebo)
{
	if(ebo != gl3state.currentEBO)
	{
		gl3state.currentEBO = ebo;
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
	}
}

extern void GL3_Add3DdrawCmdToBatch(const gl3_3D_vtx_t* verts, int numVerts, GLenum drawMode, gl3drawCmd_t drawCmd);
extern void GL3_Draw3DBatchesNow(void);
extern void GL3_SetDrawCmdTransMatrix(gl3drawCmd_t* drawCmd, hmm_mat4 mat);

extern void GL3_RotateUni3DforEntity(entity_t *e);
extern void GL3_RotateForEntity(entity_t *e, gl3drawCmd_t* drawCmd);

// gl3_sdl.c
extern int GL3_InitContext(void* win);
extern void GL3_GetDrawableSize(int* width, int* height);
extern int GL3_PrepareForWindow(void);
extern qboolean GL3_IsVsyncActive(void);
extern void GL3_SwapWindow(void);
extern void GL3_SetVsync(void);
extern void GL3_ShutdownContext(void);
extern int GL3_GetSDLVersion(void);

// gl3_misc.c
extern void GL3_InitParticleTexture(void);
extern void GL3_ScreenShot(void);
extern void GL3_SetDefaultState(void);

// gl3_model.c
extern int registration_sequence;
extern void GL3_Mod_Init(void);
extern void GL3_Mod_FreeAll(void);
extern void GL3_BeginRegistration(const char *model);
extern struct model_s * GL3_RegisterModel(const char *name);
extern void GL3_EndRegistration(void);
extern void GL3_Mod_Modellist_f(void);
extern const byte* GL3_Mod_ClusterPVS(int cluster, const gl3model_t *model);

// gl3_relight.c: the local lightmap re-bake cache (omlight)
extern void GL3_Relight_Apply(const char *mapname, byte *lightdata, int size, const byte *faces, int faceslen);
extern const byte *GL3_Relight_Deluxe(int ofs, int bytes);
extern void GL3_LM_BindDeluxe(int page);
extern qboolean GL3_Relight_Fit(const char *mapname, float *point, float *surf, float *sun, float *spot, float *r2);
// gl3_lamps.c: the map's lamps for the lamp glints of r_om_ssr
extern void GL3_Lamps_Set(const byte *lights, int len);
extern void GL3_Lamps_View(GLuint prog, const float *eye);
extern void GL3_FilterWorldLights(msurface_t *surf);
/* GFX-modern r_om_glass (gl3_glass.c): see-through glass with refraction */
extern const char *gl3_glass_vs, *gl3_glass_fs;
void GL3_Glass_PaneStats(gl3image_t *image, const byte *rgba, int w, int h);
void GL3_Glass_BeginFrame(void);
void GL3_Glass_Register(void);
GLuint GL3_Post_LastFrame(float *prevpv);
float GL3_Post_GlassRain(const float *centre, const float *normal); /* E20: rain on a pane, 0 none */

/* E19 r_om_fogpix: the fog of the SoF fog regions at a point of the world, per pixel (gl3_fog.c PixFrame fills the
   table on GL_TEXTURE17). Returns (colour x alpha, alpha): the point's colour becomes c * (1 - a) + rgb. For every
   region of the frame the stretch of the view ray inside it (box, slanted sides) gives D = L x L, and SoF's alpha
   min((D - start) / range / 255, max), with its height falloff and shimmer; the dim of the volumetric fog; the far
   wall of the eye's region beyond 2000 units */
qboolean GL3_Fog_PixOn(void);
qboolean GL3_Fog_Radial(void);
void GL3_Fog_ScreenCovers(qboolean on); /* models drawn now are fogged by the screen pass, not their shader */
qboolean GL3_Fog_ScreenCovering(void);
/* om_gfx.cfg named tunables. A missing file keeps the built-in numbers. */
void GL3_FxCfg_Load(void);
void GL3_FxCfg_Ensure(void);
void GL3_Post_RegionFog(void);
#define OM_REGIONFOG_GLSL \
	"uniform highp sampler2D omRFTab;\n" \
	/* Subtract the union of dry intervals. Adjacent area bounds can overlap. */ \
	"float omDryLength(vec3 eye, vec3 idir, float t0, float t1, int count)\n" \
	"{\n" \
	"	vec2 spans[4]; int n = 0;\n" \
	"	for (int j = 0; j < 4; j++)\n" \
	"	{\n" \
	"		if (j >= count) break;\n" \
	"		vec3 a = (texelFetch(omRFTab, ivec2(11 + 2*j, 0), 0).xyz - eye) * idir;\n" \
	"		vec3 b = (texelFetch(omRFTab, ivec2(12 + 2*j, 0), 0).xyz - eye) * idir;\n" \
	"		vec3 lo = min(a, b), hi = max(a, b);\n" \
	"		float start = max(t0, max(max(lo.x, lo.y), lo.z));\n" \
	"		float end = min(t1, min(min(hi.x, hi.y), hi.z));\n" \
	"		if (end <= start) continue;\n" \
	"		int k = n++;\n" \
	"		while (k > 0 && spans[k-1].x > start) { spans[k] = spans[k-1]; k--; }\n" \
	"		spans[k] = vec2(start, end);\n" \
	"	}\n" \
	"	float dry = 0.0;\n" \
	"	for (int j = 0; j < n; j++)\n" \
	"	{\n" \
	"		dry += max(0.0, spans[j].y - max(t0, spans[j].x));\n" \
	"		t0 = max(t0, spans[j].y);\n" \
	"	}\n" \
	"	return dry;\n" \
	"}\n" \
	"vec4 omRegionFog(vec3 p)\n" \
	"{\n" \
	"	vec4 hd = texelFetch(omRFTab, ivec2(0, 0), 0);\n" \
	"	bool radial = hd.y < 0.0;\n" \
	"	int n = int(hd.x);\n" \
	"	if (n <= 0 && hd.z < 0.5) return vec4(0.0);\n" \
	"	vec4 ev = texelFetch(omRFTab, ivec2(1, 0), 0);\n" \
	"	vec3 eye = ev.xyz;\n" \
	"	int vr = int(ev.w + 0.5);\n" \
	"	vec3 dv = p - eye;\n" \
	"	float dist = length(dv);\n" \
	"	ivec2 weather = ivec2(texelFetch(omRFTab, ivec2(10, 0), 0).xy);\n" \
	"	float wallDist = dist;\n" \
	"	vec3 dir = dv / max(dist, 1e-3);\n" \
	"	vec3 idir = 1.0 / (dir + vec3(equal(dir, vec3(0.0))) * 1e-6);\n" \
	"	vec3 C = vec3(0.0);\n" \
	"	float A = 0.0;\n" \
	"	for (int i = 0; i < 8; i++)\n" \
	"	{\n" \
	"		if (i >= n) break;\n" \
	"		int r = int(texelFetch(omRFTab, ivec2(2 + i, 0), 0).x + 0.5) + 1;\n" \
	"		vec4 pr = texelFetch(omRFTab, ivec2(2, r), 0);\n" \
	"		vec4 cl = texelFetch(omRFTab, ivec2(3, r), 0);\n" \
	"		for (int b = 0; b < 4; b++)\n" \
	"		{\n" \
	"			vec4 mn = (b == 0) ? texelFetch(omRFTab, ivec2(0, r), 0)\n" \
	"				: texelFetch(omRFTab, ivec2(13 + (b - 1) * 2, r), 0);\n" \
	"			vec4 mx = (b == 0) ? texelFetch(omRFTab, ivec2(1, r), 0)\n" \
	"				: texelFetch(omRFTab, ivec2(14 + (b - 1) * 2, r), 0);\n" \
	"			float t0 = 0.0, t1 = dist;\n" \
	"			if (mn.w > 0.5) continue;\n" \
	"			{\n" \
	"				vec3 ta = (mn.xyz - eye) * idir, tb = (mx.xyz - eye) * idir;\n" \
	"				vec3 lo = min(ta, tb), hi = max(ta, tb);\n" \
	"				t0 = max(t0, max(max(lo.x, lo.y), lo.z));\n" \
	"				t1 = min(t1, min(min(hi.x, hi.y), hi.z));\n" \
	"				int np = (r == vr) ? 0 : int(texelFetch(omRFTab, ivec2(9, r), 0).x + 0.5);\n" \
	"				for (int k = 0; k < 5; k++)\n" \
	"				{\n" \
	"					if (k >= np) break;\n" \
	"					vec4 pl = texelFetch(omRFTab, ivec2(4 + k, r), 0);\n" \
	"					float de = dot(pl.xyz, dir), se = dot(pl.xyz, eye) - pl.w;\n" \
	"					if (abs(de) < 1e-6) { if (se > 0.0) t1 = -1.0; }\n" \
	"					else if (de > 0.0) t1 = min(t1, -se / de);\n" \
	"					else t0 = max(t0, -se / de);\n" \
	"				}\n" \
	"			}\n" \
	"			if (t1 <= t0) continue;\n" \
	"			float L = t1 - t0;\n" \
	"			if (r == weather.x && L > pr.x)\n" \
	"			{\n" \
	"				float dry = omDryLength(eye, idir, t0, t1, weather.y);\n" \
	"				wallDist -= dry;\n" \
	"				L -= dry;\n" \
	"			}\n" \
	"			float D = L * L;\n" \
	"			vec3 q = eye + dir * t1;\n" \
	"			if (pr.w > 0.5)\n" \
	"			{\n" \
	"				int wi = int(mod(floor(abs(q.x) + abs(q.y) + abs(q.z)), 10.0));\n" \
	"				vec4 w = texelFetch(omRFTab, ivec2(10 + wi / 4, r), 0);\n" \
	"				int wc = wi - (wi / 4) * 4;\n" \
	"				D += (wc == 0) ? w.x : (wc == 1) ? w.y : (wc == 2) ? w.z : w.w;\n" \
	"			}\n" \
	"			float al = radial ? pr.z * clamp((L - pr.x) * pr.y, 0.0, 1.0) :\n" \
	"				(pr.y != 0.0) ? clamp((D - pr.x) / pr.y / 255.0, 0.0, pr.z) : 0.0;\n" \
	"			if (mx.w > 0.5)\n" \
	"			{\n" \
	"				float hh = clamp((mx.z - q.z) / max(mx.z - mn.z, 1.0), 0.0, 1.0);\n" \
	"				al *= hh * hh;\n" \
	"			}\n" \
	/* the box face used to cut a wall in one pixel (kos1, the brick by the water at
	   -1475 -2173). A surface inside the volume fades in over the first 64 units,
	   and only when the eye is near that same face. A far face of a large pocket
	   (sib1, the snow caps in the sky opening) keeps the fog it travelled through. */ \
	/* A tunnel wall lies right on the box face. Do not erase the air
	   between it and the eye based on the last sample's inset. */ \
	"			if (pr.w < 0.0) al = pr.z * (1.0 - exp2(pr.w * L));\n" \
	"			else if (dist - t1 < 2.0)\n" \
	"			{\n" \
	"				vec3 pin = min(p - mn.xyz, mx.xyz - p);\n" \
	"				float inset = min(min(pin.x, pin.y), pin.z);\n" \
	"				float ed = 1e9;\n" \
	"				ed = (p.x - mn.x <= inset + 0.5) ? min(ed, eye.x - mn.x) : ed;\n" \
	"				ed = (mx.x - p.x <= inset + 0.5) ? min(ed, mx.x - eye.x) : ed;\n" \
	"				ed = (p.y - mn.y <= inset + 0.5) ? min(ed, eye.y - mn.y) : ed;\n" \
	"				ed = (mx.y - p.y <= inset + 0.5) ? min(ed, mx.y - eye.y) : ed;\n" \
	"				ed = (p.z - mn.z <= inset + 0.5) ? min(ed, eye.z - mn.z) : ed;\n" \
	"				ed = (mx.z - p.z <= inset + 0.5) ? min(ed, mx.z - eye.z) : ed;\n" \
	"				al *= mix(smoothstep(0.0, 64.0, inset), 1.0, smoothstep(96.0, 256.0, ed));\n" \
	"			}\n" \
	"			if (!radial) al *= mix(hd.y, 1.0, al);\n" \
	"			C = C * (1.0 - al) + cl.rgb * al;\n" \
	"			A = 1.0 - (1.0 - A) * (1.0 - al);\n" \
	"		}\n" \
	"	}\n" \
	"	int wr = int(hd.z + 0.5);\n" \
	"	if (wr != weather.x) wallDist = dist;\n" \
	"	if (wr > 0 && wallDist > hd.w)\n" \
	"	{\n" \
	"		vec4 wc4 = texelFetch(omRFTab, ivec2(3, wr), 0);\n" \
	"		if (radial) wc4.a *= smoothstep(hd.w, hd.w + 256.0, wallDist);\n" \
	"		C = C * (1.0 - wc4.a) + wc4.rgb * wc4.a;\n" \
	"		A = 1.0 - (1.0 - A) * (1.0 - wc4.a);\n" \
	"	}\n" \
	/* A saturated fog wall behind a ridge reads as a bright cutout. Roll off its radiance by world
	   elevation, not screen Y or portal depth. Keep extinction (including the far wall) intact. */ \
	"	if (hd.y < -1.5)\n" \
	"	{\n" \
	"		float sky = smoothstep(-0.32, 0.65, dir.z);\n" \
	"		C /= 1.0 + A * mix(0.05, 0.22, sky);\n" \
	"	}\n" \
	/* a lamp you are standing against was fully fogged: the first couple of metres stay clear, then the
	   region's own curve takes over */ \
	"	if (radial) return vec4(C, A) * smoothstep(18.0, 110.0, dist);\n" \
	"	A *= smoothstep(18.0, 110.0, dist);\n" \
	"	return vec4(C, A);\n" \
	"}\n"
/* gl3_sofapi.c: the lights of Ghoul models kept for the frames they are culled */
int GL3_SoF_ModelLightMark(void);
void GL3_SoF_ModelLightsDrawn(void *inst, int mark);
void GL3_SoF_ModelLightsCulled(void *inst);
void GL3_World_SmoothNormals(gl3model_t *mod); /* gl3_smooth.c */
#define GL3_SURF_BENT_SLOPE 0x100 /* msurface_t.flags, not texinfo */
#define GL3_SURF_BENT_CLIFF 0x200 /* steep sib1 walls, independent of the snow rim */
int GL3_World_SlopeMask(void);
qboolean GL3_World_DrawCliff(const msurface_t *s, gl3drawCmd_t cmd);
qboolean GL3_Glass_Draw(msurface_t *surf, gl3image_t *image, const entity_t *model, int fogregion);
extern float GL3_Mat_SurfClass(const msurface_t *surf); /* gl3_material.c: material class, negative */
#define OM_MICRO_UNIT 19
extern qboolean gl3_micro_supported;
extern unsigned short GL3_Mat_Micro(const msurface_t *surf, const gl3image_t *image);
extern float GL3_Mat_SurfReflect(const msurface_t *surf, const vec3_t n); /* r_om_ssr reflectivity of a face */
// gl3_material.c: material classes and material maps of the world textures (r_om_ssr)
extern void GL3_Mat_Init(void);
extern void GL3_Mat_Shutdown(void);
extern void GL3_Mat_Make(GLuint texnum, const char *name, const byte *rgba, int w, int h);
extern void GL3_Mat_Free(GLuint texnum);
extern qboolean GL3_Mat_Wanted(void);
extern void GL3_Mat_Watch(void);
extern void GL3_Mat_Bind(GLuint texnum);
extern void GL3_Mat_Frame(void);
// gl3_look.c: colour grading of the picture (r_om_look)
extern void GL3_FX_DrawGhoulMirrored(void); /* gl3_fx.c */
extern void GL3_Look_Init(void);
extern void GL3_Look_Shutdown(void);
extern qboolean GL3_Look_Active(void);
extern void GL3_Look_MapLoad(const char *name);
extern void GL3_Look_Uniforms(GLuint prog, float time, float aspect);

// gl3_draw.c
extern void GL3_Draw_InitLocal(void);
extern void GL3_Draw_ShutdownLocal(void);
extern gl3image_t * GL3_Draw_FindPic(const char *name);
extern void GL3_Draw_GetPicSize(int *w, int *h, const char *pic);

extern void GL3_Draw_PicScaled(int x, int y, const char *pic, float factor);
extern void GL3_Draw_PicScaledCol(int x, int y, const char *pic, float factor, const float color[3]);
extern void GL3_Draw_StretchPic(int x, int y, int w, int h, const char *pic);
extern void GL3_Draw_CharScaled(int x, int y, int num, float scale);
extern void GL3_Draw_TileClear(int x, int y, int w, int h, const char *pic);
extern void GL3_DrawFrameBufferObject(int x, int y, int w, int h, GLuint fboTexture, const float v_blend[4]);
extern void GL3_Draw_Fill(int x, int y, int w, int h, int c);
extern void GL3_Draw_FadeScreen(void);
extern void GL3_Draw_Flash(const float color[4], float x, float y, float w, float h);
extern void GL3_Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits);

extern void GL3_DrawCurrent2Dbatch();
extern void GL3_EndFrame(void);

// gl3_image.c

static inline void
GL3_SelectTMU(GLenum tmu)
{
	if(gl3state.currenttmu != tmu)
	{
		glActiveTexture(tmu);
		gl3state.currenttmu = tmu;
	}
}

extern void GL3_TextureMode(char *string);
extern qboolean GL3_Bind(GLuint texnum);
extern void GL3_BindLightmap(int lightmapnum);
extern gl3image_t *GL3_LoadPic(char *name, byte *pic, int width, int realwidth,
                               int height, int realheight, size_t data_size,
                               imagetype_t type, int bits);
extern gl3image_t *GL3_FindImage(const char *name, imagetype_t type);
extern gl3image_t *GL3_RegisterSkin(const char *name);
extern void GL3_ShutdownImages(void);
extern void GL3_FreeUnusedImages(void);
extern qboolean GL3_ImageHasFreeSpace(void);
extern void GL3_ImageList_f(void);

extern void GL3_Scrap_Init(void);
extern void GL3_Scrap_Upload(void);
extern qboolean gl3_scrap_dirty;

// gl3_light.c
extern int r_dlightframecount;
extern void GL3_MarkSurfaceLights(dlight_t *light, int bit, mnode_t *node,
	int r_dlightframecount);
extern void GL3_PushDlights(void);
extern void GL3_LightPoint(entity_t *currententity, vec3_t p, vec3_t color);
extern void GL3_BuildLightMap(msurface_t *surf, int offsetInLMbuf, int stride);

// gl3_lightmap.c
#define GL_LIGHTMAP_FORMAT GL_RGBA

extern void GL3_LM_InitBlock(void);
extern void GL3_LM_UploadBlock(void);
extern qboolean GL3_LM_AllocBlock(int w, int h, int *x, int *y);
extern void GL3_LM_BuildPolygonFromSurface(gl3model_t *currentmodel, msurface_t *fa);
extern void GL3_LM_CreateSurfaceLightmap(msurface_t *surf);
extern void GL3_LM_BeginBuildingLightmaps(gl3model_t *m);
extern void GL3_LM_EndBuildingLightmaps(void);
extern void GL3_LM_StitchSeams(gl3model_t *m); /* GFX-modern r_om_lmstitch */

// gl3_warp.c
extern void GL3_EmitWaterPolys(msurface_t *fa, gl3drawCmd_t drawCmd);
extern void GL3_SubdivideSurface(msurface_t *fa, gl3model_t* loadmodel);

extern void GL3_SetSky(const char *name, float rotate, vec3_t axis);
extern void GL3_DrawSkyBox(void);
extern gl3image_t *GL3_SkyAt(const vec3_t dir, float *s, float *t);
extern float gl3_skyscale;
extern void GL3_ClearSkyBox(void);
extern void GL3_AddSkySurface(msurface_t *fa);


// gl3_surf.c
extern void GL3_SurfInit(void);
extern void GL3_SurfShutdown(void);
extern void GL3_DrawGLPoly(msurface_t *fa, gl3drawCmd_t drawCmd);
extern void GL3_DrawGLFlowingPoly(msurface_t *fa, gl3drawCmd_t drawCmd);
extern void GL3_DrawTriangleOutlines(void);
extern void GL3_DrawAlphaSurfaces(void);
extern void GL3_DrawBrushModel(entity_t *e, gl3model_t *currentmodel);
extern void GL3_DrawWorld(void);
extern void GL3_MarkLeaves(void);

// gl3_mesh.c
extern void GL3_DrawAliasModel(entity_t *e);
extern void GL3_ResetShadowAliasModels(void);
extern void GL3_DrawAliasShadows(void);
extern void GL3_ShutdownMeshes(void);

// gl3_shaders.c

extern qboolean GL3_RecreateShaders(void);
extern qboolean gl3_world_lamps; /* world shaders made with the lamp shadow receiver */
extern qboolean gl3_world_lite;  /* world shaders made without sun shadows, lightning, material, mirrors */
gl3ShaderInfo_t *GL3_WorldShaderFor(const gl3image_t *image); /* si3DlmOpaque or si3Dlm (gl3_shaders.c) */
extern qboolean GL3_InitShaders(void);
extern void GL3_ShutdownShaders(void);
extern void GL3_UpdateUBOCommon(void);
extern void GL3_UpdateUBO2D(void);
extern void GL3_UpdateUBO3D(void);
extern void GL3_UpdateUBOLights(void);

// ############ Cvars ###########

extern cvar_t *gl_msaa_samples;
extern cvar_t *r_vsync;
extern cvar_t *r_retexturing;
extern cvar_t *r_om_hdseam;
extern cvar_t *r_scale8bittextures;
extern cvar_t *vid_fullscreen;
extern cvar_t *r_mode;
extern cvar_t *r_customwidth;
extern cvar_t *r_customheight;

extern cvar_t *r_2D_unfiltered;
extern cvar_t *r_videos_unfiltered;
extern cvar_t *gl_nolerp_list;
extern cvar_t *r_lerp_list;
extern cvar_t *gl_nobind;
extern cvar_t *gl_showtris;
extern cvar_t *r_lockpvs;
extern cvar_t *r_novis;

extern cvar_t *r_cull;
extern cvar_t *gl_zfix;
extern cvar_t *r_fullbright;

extern cvar_t *r_norefresh;
extern cvar_t *gl_lefthand;
extern cvar_t *r_gunfov;
extern cvar_t *r_farsee;
extern cvar_t *r_drawworld;

extern cvar_t *vid_gamma;
extern cvar_t *gl3_intensity;
extern cvar_t *gl3_intensity_2D;
extern cvar_t *gl_anisotropic;
extern cvar_t *gl_texturemode;

extern cvar_t *r_lightlevel;
extern cvar_t *gl3_overbrightbits;
extern cvar_t *gl3_particle_fade_factor;
extern cvar_t *gl3_particle_square;
extern cvar_t *gl3_colorlight;
extern cvar_t *gl_polyblend;

extern cvar_t *r_modulate;
extern cvar_t *gl_lightmap;
extern cvar_t *gl_shadows;
extern cvar_t *r_fixsurfsky;
extern cvar_t *r_palettedtexture;
extern cvar_t *r_validation;

extern cvar_t *gl3_debugcontext;
extern cvar_t *gl3_show_draw_stats;

extern cvar_t *r_drawentities;
extern cvar_t *r_speeds;
extern cvar_t *gl_finish;
extern cvar_t *gl_drawbuffer;
extern cvar_t *r_clear;
extern cvar_t *gl_lockpvs;

/* OpenMerc: Soldier of Fortune parts */
#include "sof.h"

#endif /* SRC_CLIENT_REFRESH_GL3_HEADER_LOCAL_H_ */
