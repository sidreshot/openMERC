/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GL3 renderer: the GL 1.1 entry-point table of the Ghoul system
 * (SPEC-010 G, 52 entries) emulated on the GL 3 core profile (and GLES 3),
 * for renderers without a compatibility context: the OpenMerc-hosted
 * ref_gl3/ref_gles3 and, for comparison, the SoF module with r_om_ghlemu 1.
 *
 * The fixed-function vertex stage is done on the CPU when a vertex is
 * issued (modelview / projection / texture matrix stacks, OpenGL lighting
 * with up to 8 lights, sphere-map and linear texture coordinate generation,
 * the fog coordinate), primitives are turned into triangles (flat shading
 * by the provoking vertex) and every Begin/End pair is drawn with one small
 * shader that does the fragment stage: texture environment (MODULATE,
 * REPLACE, DECAL, BLEND, ADD) for the GL 1.1 base formats, fog, alpha test.
 * Blending, depth, face culling, polygon offset and polygon mode are real
 * GL 3 state and go straight to OpenGL. Texture names, images and
 * parameters are real GL 3 textures (GL_CLAMP becomes GL_CLAMP_TO_EDGE,
 * filters follow gl_texturemode as SPEC-411 requires of the table).
 *
 * Implements: SPEC-010 G (GL entry-point table), SPEC-411 (GL entry-point
 *             table supplied to the Ghoul system), SPEC-012 §8 (the drawing
 *             state the Ghoul system uses)
 */

#include "header/local.h"
#include "../../../common/header/om_tess.h"
#include "header/gl3_ghoul.h"

/* ------------------------------------------------------------------
 * state
 * ------------------------------------------------------------------ */

#define MV_DEPTH 32
#define OTHER_DEPTH 8
#define NUM_LIGHTS 8

typedef struct
{
	float pos[4];   /* clip space */
	float rgba[4];
	float st[2];
	float fog;      /* 1 = no fog */
	/* GFX-modern tessellation (r_om_tess_weapon): eye-space position and unit normal, not uploaded */
	float eye[3];
	float en[3];
} emuvtx_t;

typedef struct
{
	float ambient[4], diffuse[4], specular[4];
	float position[4];   /* eye space */
	float spotdir[3];    /* eye space */
	float spotexp, spotcut;
	float k[3];          /* constant, linear, quadratic attenuation */
	qboolean on;
} emulight_t;

/* what the vertex lighting needs of one enabled light, worked out once per glBegin (lights cannot change inside a
   primitive; materials and colours can): the per-vertex loop no longer takes square roots, a cosine and the spot
   axis length of every light at every vertex */
typedef struct
{
	const emulight_t *l;
	float pos[3];        /* positional: the eye-space position; directional: the unit direction */
	float spotdir[3];    /* unit spot axis */
	float spotcos;       /* cosine of the cut-off */
	qboolean positional, spot, specular;
} emulightc_t;

typedef struct
{
	float ambient[4], diffuse[4], specular[4], emission[4];
	float shininess;
} emumaterial_t;

/* texel swizzles of the GL 1.1 base formats (shader uniform "texswz") */
enum
{
	SWZ_RGBA, SWZ_RGB, SWZ_A_FROM_R, SWZ_A_FROM_A, SWZ_L, SWZ_LA, SWZ_I, SWZ_A_FROM_G, SWZ_L_A_FROM_A
};

static struct
{
	qboolean ready;

	float mv[MV_DEPTH][16];
	float proj[OTHER_DEPTH][16];
	float tex[OTHER_DEPTH][16];
	int mvdepth, projdepth, texdepth;
	GLenum matrixmode;
	float normalmat[9];
	qboolean normaldirty;

	float color[4], normal[3], st[2];

	qboolean alphatest, fog, lighting, texture2d, gens, gent, normalize, rescale, colormaterial;
	GLenum alphafunc;
	float alpharef;
	GLenum shademodel, texenv, genmode_s, genmode_t;

	GLenum fogmode;
	float fogdensity, fogstart, fogend, fogcolor[4];

	float lmambient[4];
	qboolean localviewer, twoside;
	qboolean lcdirty;   /* E.lc is worked out again before the next lit vertex */
	emulight_t light[NUM_LIGHTS];
	emulightc_t lc[NUM_LIGHTS];
	int numlc;
	emumaterial_t mat;

	GLuint boundtex;
	byte *texswz;     /* per texture name */
	int numtexswz;

	/* the primitive being built */
	qboolean inbegin;
	qboolean texident; /* the texture matrix is the identity for this primitive (set at Begin) */
	GLenum prim;
	emuvtx_t *verts;
	int numverts, maxverts;
	emuvtx_t *tris;
	int maxtris;

	/* GL objects */
	GLuint prog, vao, vbo;
	GLint u_tex, u_texenv, u_texswz, u_alphafunc, u_alpharef, u_fog, u_fogcolor, u_a2c;
	GLint u_rf;        /* E19: omRFOn */
	int rfon;          /* E19: the regions' fog per pixel for this entity */

	/* GFX-modern bloom (gl3_post.c): blending as set, the Ghoul system's source weight of the next
	   primitive and the glow of the entity being drawn */
	qboolean blendon;
	GLenum bsrc, bdst;
	float bloomsource, entityglow;
	GLint u_emis;
	GLint u_fxlight; /* B2 r_om_fxradiance */

	/* GFX-modern sun shadows (gl3_csm.c): the depth mask as set, whether the entity casts and whether its
	   ground shadow gives way to the sun shadow */
	qboolean depthmask, csmcapture, csmrepl;
	float drn, drf; /* last glDepthRange; a short span is the view-weapon depth hack */
	/* ground blob: Ghoul's Shadow() is the only caller of PolygonOffset(-3, -3) */
	qboolean blob;
	/* bindings from before the shadow section, put back when it ends */
	qboolean shadowing;
	GLuint sh_prog, sh_vao, sh_vbo, sh_tex;
	GLenum sh_tmu;
	GLint sh_arr8; /* sun shadow array on texture unit 8, across the shadow section */
	/* the ground decal. Its draw must not write the lit mesh program's uniforms */
	GLuint blobprog;
	GLint b_tex, b_invpv, b_repl, b_beamn, b_beam;
	GLint u_finish;
	GLint u_clothSoft;
	GLint u_invpv, u_csmrepl, u_beamn, u_beam, u_ppl, u_pplL, u_pplM, u_pbrk, u_weap, u_sunk, u_lsk, u_sssk;
	GLint u_shard; /* E6: omShard, a flying glass shard */
	int shard;

	/* GFX-modern light beams (gl3_post.c): whether the entity being drawn casts a shadow into beams */
	qboolean casts;

	/* GFX-modern tessellation: subdivision level of the entity being drawn (curved PN triangles), < 2 off;
	   the depth function as set, to recognise a second pass over the same triangles */
	int tess;
	float tessk;    /* how far toward the PN surface (r_om_tess / 10) */
	int weapscale;  /* 1..10: cap the PN offset. 0: a character or a prop */
	float pncap;    /* OM_WEAPON_PN_EDGE for a weapon, a character and a round prop, else 0 */
	int proplevel;  /* model subdivision a round prop may rise to, 0 off */
	float propk;
	float curve;
	qboolean ppl;   /* per-pixel lighting of the entity being drawn (r_om_ppl_models) */
	qboolean softadd; /* GFX-modern r_om_fxsoft: the additive passes of effect models get soft edges */
	/* GFX-modern r_om_ambcube: the ambient factors of the entity along +x -x +y -y +z -z (world), on; the eye to
	   world rotation of the view (column-major 3x3) */
	float amb[18];
	qboolean ambon;
	float e2w[9];
	GLint u_ambon, u_amb, u_e2w;
	GLenum depthfunc;
	emuvtx_t *tessbuf;
	int maxtess;
	/* the same on the GPU: the corners in a texture buffer, a vertex array without attributes */
	GLuint tessvao, tbo, tbotex;
	GLint u_tessL, u_tessK, u_tessCap, u_tessProj, u_tessTab;
	/* round prop: origin xyz + height min, axis xyz + height max, 16 radii along that axis.
	   height max <= height min means off */
	float cyl0[4], cyl1[4], cylr[16];
	GLint u_cyl0, u_cyl1, u_cylr;
	int tesstabL;
	int context; /* gl3_contextgen the GL objects were made in */
} E;

/* r_om_probes: the level the models read, one coarser where the probes are 256 (desktop, gl3_post.c PROBE_SIZE) so
   they keep the blur of the 128 probes */
#ifdef YQ2_GL3_GLES3
#define EMU_PROBE_LOD "2.5"
#else
#define EMU_PROBE_LOD "3.5"
#endif
#define EMU_TBO_UNIT 20 /* GL_TEXTURE20: the texture buffer of the tessellated triangles */

static ghlff_t emuff;
static cvar_t *r_om_tessdebug; /* print what the weapon tessellation does (test aid) */
static void *emutable[52];

/* ------------------------------------------------------------------
 * matrices (column-major, as OpenGL)
 * ------------------------------------------------------------------ */

static void
MatIdentity(float *m)
{
	int i;

	for (i = 0; i < 16; i++)
	{
		m[i] = (i % 5) ? 0.0f : 1.0f;
	}
}

/* out = a * b */
static void
MatMul(float *out, const float *a, const float *b)
{
	float r[16];
	int c, k;

	for (c = 0; c < 4; c++)
	{
		for (k = 0; k < 4; k++)
		{
			r[c * 4 + k] = a[0 * 4 + k] * b[c * 4 + 0] + a[1 * 4 + k] * b[c * 4 + 1] + a[2 * 4 + k] * b[c * 4 + 2] +
				a[3 * 4 + k] * b[c * 4 + 3];
		}
	}

	memcpy(out, r, sizeof(r));
}

static void
MatVec(const float *m, const float *v, float *out)
{
	int k;

	for (k = 0; k < 4; k++)
	{
		out[k] = m[k] * v[0] + m[4 + k] * v[1] + m[8 + k] * v[2] + m[12 + k] * v[3];
	}
}

static float *
CurrentMatrix(void)
{
	switch (E.matrixmode)
	{
		case GHL_GL_PROJECTION:
			return E.proj[E.projdepth];
		case GHL_GL_TEXTURE:
			return E.tex[E.texdepth];
		default:
			return E.mv[E.mvdepth];
	}
}

static void
MatrixChanged(void)
{
	if ((E.matrixmode != GHL_GL_PROJECTION) && (E.matrixmode != GHL_GL_TEXTURE))
	{
		E.normaldirty = true;
	}
}

/* inverse transpose of the modelview's upper 3x3 (row-major 3x3 result) */
static void
UpdateNormalMatrix(void)
{
	const float *m = E.mv[E.mvdepth];
	float a = m[0], b = m[4], c = m[8];
	float d = m[1], e = m[5], f = m[9];
	float g = m[2], h = m[6], i = m[10];
	float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
	float det = a * A + b * B + c * C;
	float s;

	E.normaldirty = false;

	if (fabsf(det) < 1e-12f)
	{
		memset(E.normalmat, 0, sizeof(E.normalmat));
		E.normalmat[0] = E.normalmat[4] = E.normalmat[8] = 1;
		return;
	}

	s = 1.0f / det;
	/* inverse transpose = cofactor matrix / det */
	E.normalmat[0] = A * s;
	E.normalmat[1] = B * s;
	E.normalmat[2] = C * s;
	E.normalmat[3] = -(b * i - c * h) * s;
	E.normalmat[4] = (a * i - c * g) * s;
	E.normalmat[5] = -(a * h - b * g) * s;
	E.normalmat[6] = (b * f - c * e) * s;
	E.normalmat[7] = -(a * f - c * d) * s;
	E.normalmat[8] = (a * e - b * d) * s;
}

/* n_eye = (M^-1)^T n: row r of the result uses row r of normalmat */
static void
EyeNormal(const float *n, float *out)
{
	const float *q = E.normalmat;

	if (E.normaldirty)
	{
		UpdateNormalMatrix();
	}

	out[0] = q[0] * n[0] + q[1] * n[1] + q[2] * n[2];
	out[1] = q[3] * n[0] + q[4] * n[1] + q[5] * n[2];
	out[2] = q[6] * n[0] + q[7] * n[1] + q[8] * n[2];

	if (E.normalize || E.rescale)
	{
		float l = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);

		if (l > 0)
		{
			out[0] /= l;
			out[1] /= l;
			out[2] /= l;
		}
	}
}

/* ------------------------------------------------------------------
 * the vertex stage
 * ------------------------------------------------------------------ */

static float
Clamp01(float v)
{
	return (v < 0) ? 0 : ((v > 1) ? 1 : v);
}

/* GFX-modern r_om_ambcube: the ambient factor for an eye-space normal (squared world components weigh the axes) */
static void
AmbFactor(const float *n, float *af)
{
	float w[3];
	int i, k;

	for (i = 0; i < 3; i++)
	{
		w[i] = E.e2w[i] * n[0] + E.e2w[3 + i] * n[1] + E.e2w[6 + i] * n[2];
	}

	for (k = 0; k < 3; k++)
	{
		af[k] = 0;

		for (i = 0; i < 3; i++)
		{
			af[k] += w[i] * w[i] * E.amb[(i * 2 + (w[i] < 0)) * 3 + k];
		}
	}
}

static void
LightCache(void)
{
	int i, k;

	E.numlc = 0;
	E.lcdirty = false;

	for (i = 0; i < NUM_LIGHTS; i++)
	{
		const emulight_t *l = &E.light[i];
		emulightc_t *lc;

		if (!l->on)
		{
			continue;
		}

		lc = &E.lc[E.numlc++];
		lc->l = l;
		lc->positional = (l->position[3] != 0);

		if (lc->positional)
		{
			for (k = 0; k < 3; k++)
			{
				lc->pos[k] = l->position[k] / l->position[3];
			}
		}
		else
		{
			float len = sqrtf(l->position[0] * l->position[0] + l->position[1] * l->position[1] +
				l->position[2] * l->position[2]);

			for (k = 0; k < 3; k++)
			{
				lc->pos[k] = (len > 0) ? l->position[k] / len : 0;
			}
		}

		lc->spot = (l->spotcut != 180);

		if (lc->spot)
		{
			float sl = sqrtf(l->spotdir[0] * l->spotdir[0] + l->spotdir[1] * l->spotdir[1] +
				l->spotdir[2] * l->spotdir[2]);

			for (k = 0; k < 3; k++)
			{
				lc->spotdir[k] = (sl > 0) ? l->spotdir[k] / sl : 0;
			}

			lc->spotcos = cosf(l->spotcut * (float)M_PI / 180.0f);
		}

		lc->specular = (l->specular[0] != 0) || (l->specular[1] != 0) || (l->specular[2] != 0);
	}
}

static void
Lighting(const float *eye, float *rgba)
{
	float n[3], c[3], ma[4], md[4];
	int i, k;

	EyeNormal(E.normal, n);

	if (E.colormaterial)
	{
		memcpy(ma, E.color, sizeof(ma));
		memcpy(md, E.color, sizeof(md));
	}
	else
	{
		memcpy(ma, E.mat.ambient, sizeof(ma));
		memcpy(md, E.mat.diffuse, sizeof(md));
	}

	{
		float af[3] = {1, 1, 1};

		if (E.ambon)
		{
			AmbFactor(n, af);
		}

		for (k = 0; k < 3; k++)
		{
			c[k] = E.mat.emission[k] + ma[k] * E.lmambient[k] * af[k];
		}
	}

	if (E.lcdirty)
	{
		LightCache();
	}

	for (i = 0; i < E.numlc; i++)
	{
		const emulightc_t *lc = &E.lc[i];
		const emulight_t *l = lc->l;
		float L[3], d = 0, att = 1, spot = 1, ndotl, h[3], hl, spec = 0;

		if (lc->positional)
		{
			for (k = 0; k < 3; k++)
			{
				L[k] = lc->pos[k] - eye[k];
			}

			d = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);

			if (d > 0)
			{
				float id = 1.0f / d;

				L[0] *= id;
				L[1] *= id;
				L[2] *= id;
			}

			att = l->k[0] + l->k[1] * d + l->k[2] * d * d;
			att = (att > 0) ? 1.0f / att : 1.0f;
		}
		else
		{
			L[0] = lc->pos[0];
			L[1] = lc->pos[1];
			L[2] = lc->pos[2];
		}

		if (lc->spot)
		{
			float cs = -(L[0] * lc->spotdir[0] + L[1] * lc->spotdir[1] + L[2] * lc->spotdir[2]);

			spot = (cs < lc->spotcos) ? 0 : powf(cs > 0 ? cs : 0, l->spotexp);

			if (spot == 0)
			{
				continue; /* every term of this light is scaled by spot */
			}
		}

		ndotl = n[0] * L[0] + n[1] * L[1] + n[2] * L[2];

		if (ndotl < 0)
		{
			ndotl = 0;
		}

		/* the half vector and its power only where they can add something */
		if ((ndotl > 0) && lc->specular && (E.mat.specular[0] != 0 || E.mat.specular[1] != 0 || E.mat.specular[2] != 0))
		{
			if (E.localviewer)
			{
				float el = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);

				for (k = 0; k < 3; k++)
				{
					h[k] = L[k] - ((el > 0) ? eye[k] / el : 0);
				}
			}
			else
			{
				h[0] = L[0];
				h[1] = L[1];
				h[2] = L[2] + 1;
			}

			hl = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);

			if (hl > 0)
			{
				float nh = (n[0] * h[0] + n[1] * h[1] + n[2] * h[2]) / hl;

				spec = (nh > 0) ? ((E.mat.shininess > 0) ? powf(nh, E.mat.shininess) : 1) : 0;
			}
		}

		for (k = 0; k < 3; k++)
		{
			c[k] += att * spot * (l->ambient[k] * ma[k] + ndotl * l->diffuse[k] * md[k] +
				spec * l->specular[k] * E.mat.specular[k]);
		}
	}

	rgba[0] = Clamp01(c[0]);
	rgba[1] = Clamp01(c[1]);
	rgba[2] = Clamp01(c[2]);
	rgba[3] = Clamp01(md[3]);
}

static float
GenCoord(GLenum mode, int axis, const float *obj, const float *eye, const float *sphere)
{
	/* default planes: S = (1, 0, 0, 0), T = (0, 1, 0, 0) (object and eye) */
	switch (mode)
	{
		case GHL_GL_SPHERE_MAP:
			return sphere[axis];
		case GHL_GL_OBJECT_LINEAR:
			return obj[axis];
		default:
			return eye[axis];
	}
}

static void
Emit(float x, float y, float z)
{
	float obj[4] = {x, y, z, 1}, eye[4], st[4] = {0, 0, 0, 1}, out[4];
	emuvtx_t *v;

	if (!E.inbegin)
	{
		return;
	}

	if (E.numverts == E.maxverts)
	{
		int n = E.maxverts ? E.maxverts * 2 : 1024;
		emuvtx_t *nv = realloc(E.verts, n * sizeof(*nv));

		if (!nv)
		{
			return;
		}

		E.verts = nv;
		E.maxverts = n;
	}

	v = &E.verts[E.numverts++];
	MatVec(E.mv[E.mvdepth], obj, eye);
	MatVec(E.proj[E.projdepth], eye, v->pos);

	if (E.lighting && E.ppl)
	{
		/* lit per fragment: the vertex carries the colour-material colour only */
		int k;

		for (k = 0; k < 4; k++)
		{
			v->rgba[k] = Clamp01(E.color[k]);
		}
	}
	else if (E.lighting)
	{
		Lighting(eye, v->rgba);
	}
	else
	{
		/* GL clamps the vertex colour to 0..1 before it is interpolated */
		int k;

		for (k = 0; k < 4; k++)
		{
			v->rgba[k] = Clamp01(E.color[k]);
		}
	}

	st[0] = E.st[0];
	st[1] = E.st[1];

	if (E.gens || E.gent)
	{
		float sphere[2] = {0, 0};

		if ((E.gens && (E.genmode_s == GHL_GL_SPHERE_MAP)) || (E.gent && (E.genmode_t == GHL_GL_SPHERE_MAP)))
		{
			float u[3], n[3], r[3], l, nu, m;
			int k;

			l = sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);

			for (k = 0; k < 3; k++)
			{
				u[k] = (l > 0) ? eye[k] / l : 0;
			}

			EyeNormal(E.normal, n);
			nu = n[0] * u[0] + n[1] * u[1] + n[2] * u[2];

			for (k = 0; k < 3; k++)
			{
				r[k] = u[k] - 2 * n[k] * nu;
			}

			m = 2 * sqrtf(r[0] * r[0] + r[1] * r[1] + (r[2] + 1) * (r[2] + 1));
			sphere[0] = (m > 0) ? r[0] / m + 0.5f : 0.5f;
			sphere[1] = (m > 0) ? r[1] / m + 0.5f : 0.5f;
		}

		if (E.gens)
		{
			st[0] = GenCoord(E.genmode_s, 0, obj, eye, sphere);
		}

		if (E.gent)
		{
			st[1] = GenCoord(E.genmode_t, 1, obj, eye, sphere);
		}
	}

	if (E.texident)
	{
		/* the identity gives the same coordinates (w = 1) without the matrix */
		v->st[0] = st[0];
		v->st[1] = st[1];
	}
	else
	{
		MatVec(E.tex[E.texdepth], st, out);
		v->st[0] = (out[3] != 0) ? out[0] / out[3] : out[0];
		v->st[1] = (out[3] != 0) ? out[1] / out[3] : out[1];
	}

	if (E.fog)
	{
		float c = fabsf(eye[2] / ((eye[3] != 0) ? eye[3] : 1)), f;

		switch (E.fogmode)
		{
			case GL_LINEAR:
				f = (E.fogend != E.fogstart) ? (E.fogend - c) / (E.fogend - E.fogstart) : 1;
				break;
			case 0x0801: /* GL_EXP2 */
				f = expf(-(E.fogdensity * c) * (E.fogdensity * c));
				break;
			default:     /* GL_EXP */
				f = expf(-E.fogdensity * c);
				break;
		}

		v->fog = Clamp01(f);
	}
	else
	{
		v->fog = 1;
	}

	/* proplevel is applied in Flush, after these vertices are stored. A round prop (the jpn1
	   trash cans) otherwise tessellates whatever eye position the slot still holds. */
	if ((E.tess > 1) || (E.proplevel > 1) || (E.lighting && E.ppl) || (E.softadd && E.blendon && (E.bdst == GL_ONE)))
	{
		float n[3], l, w = (eye[3] != 0) ? eye[3] : 1;

		v->eye[0] = eye[0] / w;
		v->eye[1] = eye[1] / w;
		v->eye[2] = eye[2] / w;

		if (!E.lighting && (E.tess <= 1) && E.softadd && E.blendon && (E.bdst == GL_ONE))
		{
			/* r_om_fxsoft: an unlit additive effect model (an explosion ball) gives no normals of its own - the
			   direction from the model's origin (the modelview's translation) to the vertex, its shape as a ball */
			const float *m = E.mv[E.mvdepth];

			n[0] = v->eye[0] - m[12];
			n[1] = v->eye[1] - m[13];
			n[2] = v->eye[2] - m[14];
		}
		else
		{
			EyeNormal(E.normal, n);
		}

		l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		v->en[0] = (l > 0) ? n[0] / l : 0;
		v->en[1] = (l > 0) ? n[1] / l : 0;
		v->en[2] = (l > 0) ? n[2] / l : 0;
	}
}

/* ------------------------------------------------------------------
 * shader and drawing
 * ------------------------------------------------------------------ */

static const char *emu_vs =
#ifndef YQ2_GL3_GLES3
	"#define OM_TESS 1\n"
#endif
	"in vec4 position;\n"
	"in vec2 texCoord;\n"
	"in vec4 vertColor;\n"
	"in float fogFactor;\n"
	"in vec3 eyeNormal;\n"   /* GFX-modern per-pixel lighting: eye-space normal and position */
	"in vec3 eyePos;\n"
	"out vec4 vColor;\n"
	"out vec2 vTex;\n"
	"out float vFog;\n"
	"out vec4 vPos;\n"
	"out vec3 vEN;\n"
	"out vec3 vEP;\n"
	/* GFX-modern tessellation on the GPU: with omTessL > 1 the draw has no attributes; vertex k of the
	   triangle list is corner omTessTab[k % (3 L^2)] of a sub-triangle of original triangle k / (3 L^2), whose
	   three corners (emuvtx_t, 17 floats each) are read from omTessBuf; the point on the curved PN triangle
	   (Vlachos et al.) of their eye-space positions and normals, omTessK of the way from the flat one */
	"#ifdef OM_TESS\n"
	"uniform int omTessL;\n"
	"uniform float omTessK;\n"
	"uniform float omTessCap;\n"   /* 0: no cap. A weapon: fraction of the edge the surface may leave the triangle */
	"uniform vec4 omCyl0;\n"       /* round prop: origin xyz, height min. Off when omCyl1.w <= omCyl0.w */
	"uniform vec4 omCyl1;\n"       /* axis xyz, height max */
	"uniform float omCylR[16];\n"  /* circumradius of the authored corners along the axis */
	"uniform mat4 omTessProj;\n"
	"uniform ivec2 omTessTab[48];\n"
	"uniform samplerBuffer omTessBuf;\n"
	"float omTF(int i) { return texelFetch(omTessBuf, i).r; }\n"
	"vec3 omT3(int i) { return vec3(omTF(i), omTF(i + 1), omTF(i + 2)); }\n"
	"vec3 omPNc(vec3 Pi, vec3 Pj, vec3 Ni) { return (2.0 * Pi + Pj - dot(Pj - Pi, Ni) * Ni) / 3.0; }\n"
	"#endif\n"
	"void main()\n"
	"{\n"
	"#ifdef OM_TESS\n"
	"	if (omTessL > 1)\n"
	"	{\n"
	"		int per = omTessL * omTessL * 3, t = gl_VertexID / per;\n"
	"		ivec2 ij = omTessTab[gl_VertexID - t * per];\n"
	"		float u = float(ij.x) / float(omTessL), v = float(ij.y) / float(omTessL), w = 1.0 - u - v;\n"
	"		int a = t * 51, b = a + 17, c = b + 17;\n"
	"		vec3 P1 = omT3(a + 11), P2 = omT3(b + 11), P3 = omT3(c + 11);\n"
	"		vec3 N1 = omT3(a + 14), N2 = omT3(b + 14), N3 = omT3(c + 14);\n"
	"		vec3 b210 = omPNc(P1, P2, N1), b120 = omPNc(P2, P1, N2), b021 = omPNc(P2, P3, N2);\n"
	"		vec3 b012 = omPNc(P3, P2, N3), b102 = omPNc(P3, P1, N3), b201 = omPNc(P1, P3, N1);\n"
	"		vec3 Ev = (b210 + b120 + b021 + b012 + b102 + b201) / 6.0, V = (P1 + P2 + P3) / 3.0;\n"
	"		vec3 b111 = Ev + (Ev - V) / 2.0;\n"
	"		vec3 lin = P1 * u + P2 * v + P3 * w;\n"
	"		vec3 pn = P1 * u * u * u + P2 * v * v * v + P3 * w * w * w + 3.0 * (b210 * u * u * v + b120 * u * v * v +\n"
	"			b201 * u * u * w + b021 * v * v * w + b102 * u * w * w + b012 * v * w * w) + 6.0 * b111 * u * v * w;\n"
	"		vec3 p = lin + omTessK * (pn - lin);\n"
	"		if (omTessCap > 0.0)\n"
	"		{\n"
	"			float e01 = length(P2 - P1), e12 = length(P3 - P2), e20 = length(P1 - P3);\n"
	"			float el = min(e01, min(e12, e20));\n"
	"			vec3 d = p - lin;\n"
	"			float dl = length(d), lim;\n"
	"			/* Same rule as OM_TessLimit: a point on one edge uses that edge, so the face across it agrees. */\n"
	"			if (w <= 1e-5 && u > 1e-5 && v > 1e-5) el = e01;\n"
	"			else if (u <= 1e-5 && v > 1e-5 && w > 1e-5) el = e12;\n"
	"			else if (v <= 1e-5 && u > 1e-5 && w > 1e-5) el = e20;\n"
	"			lim = omTessCap * el;\n"
	"			if (lim > 1.0) lim = 1.0;\n"
	"			if (dl > lim) p = lin + d * (lim / dl);\n"
	"		}\n"
	"		if (omCyl1.w > omCyl0.w + 0.5)\n"
	"		{\n"
	"			vec3 rel = lin - omCyl0.xyz;\n"
	"			float h = dot(rel, omCyl1.xyz);\n"
	"			vec3 radial = rel - omCyl1.xyz * h;\n"
	"			float rl = length(radial);\n"
	"			float hu = clamp((h - omCyl0.w) / (omCyl1.w - omCyl0.w), 0.0, 0.999);\n"
	"			float f = hu * 16.0;\n"
	"			int i0 = int(f);\n"
	"			float R = mix(omCylR[i0], omCylR[min(i0 + 1, 15)], fract(f));\n"
	"			if (R > 0.5 && rl > R * 0.72 && rl < R * 1.08)\n"
	"				p = omCyl0.xyz + omCyl1.xyz * h + radial * (R / rl);\n"
	"		}\n"
	"		vColor = vec4(omTF(a + 4), omTF(a + 5), omTF(a + 6), omTF(a + 7)) * u +\n"
	"			vec4(omTF(b + 4), omTF(b + 5), omTF(b + 6), omTF(b + 7)) * v +\n"
	"			vec4(omTF(c + 4), omTF(c + 5), omTF(c + 6), omTF(c + 7)) * w;\n"
	"		vTex = vec2(omTF(a + 8), omTF(a + 9)) * u + vec2(omTF(b + 8), omTF(b + 9)) * v + vec2(omTF(c + 8), omTF(c + 9)) * w;\n"
	"		vFog = omTF(a + 10) * u + omTF(b + 10) * v + omTF(c + 10) * w;\n"
	"		vec3 n = N1 * u + N2 * v + N3 * w;\n"
	"		vEN = dot(n, n) > 0.0 ? normalize(n) : n;\n"
	"		vEP = p;\n"
	"		gl_Position = omTessProj * vec4(p, 1.0);\n"
	"		vPos = gl_Position;\n"
	"		return;\n"
	"	}\n"
	"#endif\n"
	"	vPos = position;\n"
	"	vColor = vertColor;\n"
	"	vTex = texCoord;\n"
	"	vFog = fogFactor;\n"
	"	vEN = eyeNormal;\n"
	"	vEP = eyePos;\n"
	"	gl_Position = position;\n"
	"}\n";

static const char *emu_fs =
	"uniform sampler2D tex;\n"
	"uniform int texenv;\n"   /* 0 none, 1 modulate, 2 replace, 3 decal, 4 blend, 5 add */
	"uniform int texswz;\n"
	"uniform int alphafunc;\n" /* 0 never ... 7 always */
	"uniform float alpharef;\n"
	"uniform int omA2C;\n"
	"uniform int fogon;\n"
	"uniform vec4 fogcolor;\n"
	"uniform int omRFOn;\n"   /* E19 r_om_fogpix: 1 the regions' fog per pixel, 2 the same for an additive pass (fades) */
	"uniform vec4 omEmis;\n"   /* GFX-modern: (x, y, z, mode) as in the effect shader */
	"uniform vec4 omFxLight;\n" /* B2: y gamma, z capture this draw, w copy colour into the light target */
	"in vec4 vColor;\n"
	"in vec2 vTex;\n"
	"in float vFog;\n"
	"in vec4 vPos;\n"
	"uniform mat4 omInvPV;\n"
	"uniform int omCsmRepl;\n"
	/* GFX-modern per-pixel lighting (r_om_ppl_models): the GL 1.1 lighting of Lighting() in gl3_ghoulemu.c
	   per fragment, on the interpolated, renormalised normal. Per light 6 vec4: eye position; ambient + on;
	   diffuse; specular; spot direction + cos(cutoff) (-2 = no spot); attenuation k0 k1 k2 + spot exponent.
	   Material: ambient, diffuse, specular, emission, (shininess, colour material, local viewer), model ambient */
	"in vec3 vEN;\n"
	"in vec3 vEP;\n"
	/* GFX-modern r_om_fxsoft: an additive pass of an effect model (explosion balls, flame and muzzle shells) fades out
	   toward its outline (the glow of a ball is thin where one looks along its surface: the low-poly silhouette no
	   longer shows) and where it cuts into the world (scene depth). x on, y depth fade on, z fade distance */
	"uniform vec4 omSoftAdd;\n"
	"uniform vec4 omSoftAddP;\n"   /* projection C, D; depth range min, max */
	"uniform vec4 omSoftAddV;\n"   /* 1 / scene target size */
	"uniform sampler2D omSoftAddDepth;\n"
	"uniform int omPPL;\n"
	"uniform float omShard;\n" /* E6: a glass shard, dielectric reflection, not a window pane */
	"uniform float omPbrK;\n"
	"uniform int omFinish;\n"
	"uniform int omClothSoft;\n"
	"uniform int omWeap;\n"   /* 1: a weapon's gleam, 2: the colour laid over its spec map */
	/* r_om_sss: light scattered through skin (strength) */
	"uniform float omSssK;\n"   /* r_om_pbr_models: strength of the specular */
	"uniform float omSunK;\n"
	"uniform float omLsK;\n"    /* r_om_pbr_shadows: the lamp shadows on models, 0 off */   /* r_om_pbr_sun x the sun shadows are on (gl3_csm.c), else 0 */
	"uniform vec4 omL[48];\n"
	"uniform vec4 omM[6];\n"
	/* r_om_ambcube: the ambient factors along +x -x +y -y +z -z of the world and the eye to world rotation */
	"uniform int omAmbOn;\n"
	"uniform vec3 omAmb[6];\n"
	"uniform mat3 omE2W;\n"
	"vec3 omAmbK(vec3 n)\n"
	"{\n"
	"	if (omAmbOn == 0) return vec3(1.0);\n"
	"	vec3 w = omE2W * n;\n"
	"	vec3 q = w * w;\n"
	"	return q.x * (w.x >= 0.0 ? omAmb[0] : omAmb[1]) + q.y * (w.y >= 0.0 ? omAmb[2] : omAmb[3]) +\n"
	"		q.z * (w.z >= 0.0 ? omAmb[4] : omAmb[5]);\n"
	"}\n"
	"vec4 omLit(vec4 vc)\n"
	"{\n"
	"	vec3 n = dot(vEN, vEN) > 1e-12 ? normalize(vEN) : vec3(0.0, 0.0, 1.0);\n"
	"	bool cm = omM[4].y > 0.5;\n"
	"	vec4 ma = cm ? vc : omM[0];\n"
	"	vec4 md = cm ? vc : omM[1];\n"
	"	vec3 c = omM[3].rgb + ma.rgb * omM[5].rgb * omAmbK(n);\n"
	"	for (int i = 0; i < 8; i++)\n"
	"	{\n"
	"		if (omL[i * 6 + 1].w < 0.5) continue;\n"
	"		vec4 P = omL[i * 6];\n"
	"		vec3 L;\n"
	"		float att = 1.0, spot = 1.0, spec = 0.0;\n"
	"		if (P.w != 0.0)\n"
	"		{\n"
	"			L = P.xyz / P.w - vEP;\n"
	"			float d = length(L);\n"
	"			if (d > 0.0) L /= d;\n"
	"			vec3 k = omL[i * 6 + 5].xyz;\n"
	"			float a = k.x + k.y * d + k.z * d * d;\n"
	"			att = (a > 0.0) ? 1.0 / a : 1.0;\n"
	"		}\n"
	"		else L = normalize(P.xyz);\n"
	"		vec4 sd = omL[i * 6 + 4];\n"
	"		if (sd.w > -1.5)\n"
	"		{\n"
	"			float sl = length(sd.xyz);\n"
	"			float cs = (sl > 0.0) ? -dot(L, sd.xyz) / sl : 0.0;\n"
	"			spot = (cs < sd.w) ? 0.0 : pow(max(cs, 0.0), omL[i * 6 + 5].w);\n"
	"		}\n"
	"		float ndl = max(dot(n, L), 0.0);\n"
	"		if (ndl > 0.0)\n"
	"		{\n"
	"			vec3 h = (omM[4].z > 0.5) ? L - normalize(vEP) : L + vec3(0.0, 0.0, 1.0);\n"
	"			float hl = length(h);\n"
	"			if (hl > 0.0)\n"
	"			{\n"
	"				float nh = dot(n, h) / hl;\n"
	"				spec = (nh > 0.0) ? ((omM[4].x > 0.0) ? pow(nh, omM[4].x) : 1.0) : 0.0;\n"
	"			}\n"
	"		}\n"
	"		c += att * spot * (omL[i * 6 + 1].rgb * ma.rgb + ndl * omL[i * 6 + 2].rgb * md.rgb + spec * omL[i * 6 + 3].rgb * omM[2].rgb);\n"
	"	}\n"
	"	return vec4(clamp(c, 0.0, 1.0), clamp(md.a, 0.0, 1.0));\n"
	"}\n"
	/* GFX-modern r_om_pbr_models (omPPL 2): the same lights, physically based - Lambert diffuse, GGX specular
	   (Smith visibility, Schlick Fresnel) added after the texture instead of multiplied by it, no clamp to 1 (the
	   HDR scene and bloom take the highlights), the ambient cube along the reflection as the gloss of the
	   surroundings, and lamps that fade to nothing at their radius (GL's 1/(1+d/r) was still half bright there,
	   so a light leaving the set jumped). Roughness from the GL shininess (Blinn exponent n: sqrt(2/(n+2)));
	   materials without specular get a soft dielectric sheen */
#ifndef YQ2_GL3_GLES3
	/* r_om_probes: the reflection probes of the SSR pass (gl3_post.c) as the surroundings in the gloss */
	"uniform samplerCube pc0;\n"
	"uniform samplerCube pc1;\n"
	"uniform samplerCube pc2;\n"
	"uniform samplerCube pc3;\n"
	"uniform vec4 ppos[4];\n"
	"uniform vec4 pmin[4];\n"
	"uniform vec4 pmax[4];\n"
	"uniform float pcount;\n"
	"vec3 PDir(vec4 o, vec4 bmin, vec4 bmax, vec3 wp, vec3 wr)\n"
	"{\n"
	"	vec3 r = wr + vec3(equal(wr, vec3(0.0))) * 1e-5;\n"
	"	vec3 tf = max((bmax.xyz - wp) / r, (bmin.xyz - wp) / r);\n"
	"	float t = max(min(min(tf.x, tf.y), tf.z), 0.0);\n"
	"	return wp + wr * t - o.xyz;\n"
	"}\n"
	"float PW(vec4 o, vec4 bmin, vec4 bmax, vec3 wp)\n"
	"{\n"
	"	if (o.w <= 0.0) return 0.0;\n"
	"	vec3 q = max(max(bmin.xyz - wp, wp - bmax.xyz), vec3(0.0));\n"
	"	vec3 e = wp - o.xyz;\n"
	"	return o.w * (1.0 - smoothstep(0.0, 96.0, length(q)) + 1e-3 / (1.0 + dot(e, e) * 1e-5));\n"
	"}\n"
	"vec3 Probe(vec3 wp, vec3 wr, float lod)\n"
	"{\n"
	"	float w0 = PW(ppos[0], pmin[0], pmax[0], wp), w1 = PW(ppos[1], pmin[1], pmax[1], wp);\n"
	"	float w2 = PW(ppos[2], pmin[2], pmax[2], wp), w3 = PW(ppos[3], pmin[3], pmax[3], wp);\n"
	"	vec3 c = vec3(0.0);\n"
	"	if (w0 > 0.0) c += w0 * textureLod(pc0, PDir(ppos[0], pmin[0], pmax[0], wp, wr), lod).rgb;\n"
	"	if (w1 > 0.0) c += w1 * textureLod(pc1, PDir(ppos[1], pmin[1], pmax[1], wp, wr), lod).rgb;\n"
	"	if (w2 > 0.0) c += w2 * textureLod(pc2, PDir(ppos[2], pmin[2], pmax[2], wp, wr), lod).rgb;\n"
	"	if (w3 > 0.0) c += w3 * textureLod(pc3, PDir(ppos[3], pmin[3], pmax[3], wp, wr), lod).rgb;\n"
	"	return c / max(w0 + w1 + w2 + w3, 1e-6);\n"
	"}\n"
#endif
	"vec3 omSpec;\n"
	"vec3 omScatter;\n"
	"float omNap;\n"
	/* Average the coarse diffuse cosine over a finite lobe. The fold normal still
	   carries the local detail, and the specular path keeps its own terminator. */
	"float omFabricLight(float nl, float coarse, float amount)\n"
	"{\n"
	"    float edge = max(0.62-abs(coarse),0.0);\n"
	"    float broad = (max(coarse,0.0) + edge*edge/2.48) / 1.12813;\n"
	"    return mix(nl,broad,amount);\n"
	"}\n"
	"float omMetal;\n"   /* 1: a glossy SoF material - its highlight takes the texture colour (metal) */
	"float omGGX(float nh, float a)\n"
	"{\n"
	"	float a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0;\n"
	"	return a2 / (3.14159 * d * d);\n"
	"}\n"
	"float omVis(float nl, float nv, float a)\n"
	"{\n"
	"	float k = a * 0.5;\n"
	"	return 0.25 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k));\n"
	"}\n"
	"vec4 omLitPBR(vec4 vc)\n"
	"{\n"
	"	vec3 n = dot(vEN, vEN) > 1e-12 ? normalize(vEN) : vec3(0.0, 0.0, 1.0);\n"
	"	vec3 v = -normalize(vEP);\n"
	"	bool cm = omM[4].y > 0.5;\n"
	"	vec4 ma = cm ? vc : omM[0];\n"
	"	vec4 md = cm ? vc : omM[1];\n"
	"	bool hasSpec = dot(omM[2].rgb, vec3(1.0)) > 0.003;\n"
	"	float rough = hasSpec ? clamp(sqrt(2.0 / (max(omM[4].x, 1.0) + 2.0)), 0.3, 1.0) : 0.65;\n"
	/* the view weapon and the hands (drawn in a squeezed depth range, SOF_RF_DEPTHHACK): a big, low-poly model right
	   at the eye - a broad, dim gloss, else the highlight outlines its triangles (the glove's knuckles) */
	"	bool vm = abs(gl_DepthRange.diff) < 0.5;\n"
	"	if (vm) rough = max(rough, 0.55);\n"
	"	float a = rough * rough;\n"
	"	vec3 F0 = hasSpec ? clamp(omM[2].rgb * 0.5, vec3(0.04), vec3(0.5)) : vec3(0.035);\n"
	"	omMetal = hasSpec ? 1.0 : 0.0;\n"
	"	vec3 coarseN = n;\n"
#include "room_fabric.h"
	"	float soft = omClothSoft != 0 ? omNap * (omFinish == 4 ? 0.76 : 0.44) : 0.0;\n"
	/* a weapon texture, view gun and world gun alike. Hands share the depth hack and are not this texture.
	   The spec map is drawn first (omWeap 1). The colour is added on top (omWeap 2) and must not gleam again,
	   or every facet of the low-poly gun lights up. Roughness stays broad: a soft sheen, not a mirror spike. */
	"	if (omWeap == 1)\n"
	"	{\n"
	"		rough = 0.64;\n"
	"		a = rough * rough;\n"
	"		F0 = vec3(0.56);\n"
	"		omMetal = 1.0;\n"
	"	}\n"
	"	else if (omWeap == 2)\n"
	"	{\n"
	"		rough = 1.0;\n"
	"		a = 1.0;\n"
	"		F0 = vec3(0.04);\n"
	"		omMetal = 0.0;\n"
	"	}\n"
	/* a shard is a dielectric chip: the same 4% head-on Fresnel as the window glass, sharp enough to catch the room */
	"	if (omShard > 0.5)\n"
	"	{\n"
	"		rough = 0.2;\n"
	"		a = rough * rough;\n"
	"		F0 = vec3(0.04);\n"
	"		omMetal = 0.0;\n"
	"	}\n"
	"	vec3 omCap = (omWeap == 1) ? vec3(1.15) : vec3(3.0);\n"
	"	float nv = max(dot(n, v), 1e-3);\n"
	"	vec3 amb = ma.rgb * omM[5].rgb;\n"
	"	vec3 c = omM[3].rgb + amb * omAmbK(n);\n"
	"	if (soft > 0.0 && omAmbOn != 0) {\n"
	"		vec3 fill = (omAmb[0]+omAmb[1]+omAmb[2]+omAmb[3]+omAmb[4]+omAmb[5])/6.0;\n"
	"		c += amb*(fill-omAmbK(coarseN))*(0.48*soft);\n"
	"	}\n"
	"	vec3 sp = vec3(0.0);\n"
	/* r_om_pbr_shadows: one weighted lamp visibility on every Ghoul light, direct colour only.
	   A per-lamp cube painted one coat face gold or black (sib1, looking down at the body). */
	"	float lsv = 1.0;\n"
	"	if (omLsK > 0.0)\n"
	"	{\n"
	"		vec4 wq = omInvPV * vPos;\n"
	"		lsv = mix(1.0, omLsModelVis(wq.xyz / wq.w, omE2W * n), omLsK);\n"
	"	}\n"
	"	for (int i = 0; i < 8; i++)\n"
	"	{\n"
	"		if (omL[i * 6 + 1].w < 0.5) continue;\n"
	"		vec4 P = omL[i * 6];\n"
	"		vec3 L;\n"
	"		float att = 1.0, spot = 1.0;\n"
	"		if (P.w != 0.0)\n"
	"		{\n"
	"			L = P.xyz / P.w - vEP;\n"
	"			float d = length(L);\n"
	"			if (d > 0.0) L /= d;\n"
	"			vec3 k = omL[i * 6 + 5].xyz;\n"
	"			float q = k.x + k.y * d + k.z * d * d;\n"
	"			att = (q > 0.0) ? 1.0 / q : 1.0;\n"
	"			if (k.y > 0.0)\n"
	"			{\n"
	"				att *= 1.0 - smoothstep(0.75, 1.0, d * k.y);\n"
	"			}\n"
	"		}\n"
	"		else L = normalize(P.xyz);\n"
	"		vec4 sd = omL[i * 6 + 4];\n"
	"		if (sd.w > -1.5)\n"
	"		{\n"
	"			float sl = length(sd.xyz);\n"
	"			float cs = (sl > 0.0) ? -dot(L, sd.xyz) / sl : 0.0;\n"
	"			spot = (cs < sd.w) ? 0.0 : pow(max(cs, 0.0), omL[i * 6 + 5].w);\n"
	"		}\n"
	"		float nl = max(dot(n, L), 0.0);\n"
	"		vec3 Lc = att * spot * lsv * omL[i * 6 + 2].rgb;\n"
	"		float diffuse = soft > 0.0 ? omFabricLight(nl,dot(coarseN,L),soft) : nl;\n"
	/* Diffuse fibre lobe: only lit fibres facing across the view catch light. */
	"		if (omNap > 0.0) {\n"
	"			float grazing = 1.0 - clamp(nv,0.0,1.0);\n"
	"			float crossLight = clamp(0.5-0.5*dot(v,L),0.0,1.0);\n"
	"			c += omNap*md.rgb*Lc*diffuse*(0.48*grazing*grazing + 0.29*crossLight);\n"
	"		}\n"
	"		c += att * spot * omL[i * 6 + 1].rgb * ma.rgb + diffuse * Lc * md.rgb;\n"
	/* r_om_sss: the light that wraps past the terminator through skin, minus the diffuse already applied */
	"		omScatter += Lc * md.rgb * max((dot(n, L) + 0.5) / 1.5 - nl, 0.0);\n"
	"		if (nl > 0.0)\n"
	"		{\n"
	"			vec3 h = normalize(L + v);\n"
	"			float nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);\n"
	"			vec3 F = F0 + (vec3(1.0) - F0) * pow(1.0 - vh, 5.0);\n"
	"			sp += min(Lc * nl * F * (3.14159 * omGGX(nh, a) * omVis(nl, nv, a)), omCap);\n"
	"		}\n"
	"	}\n"
	/* the sun (Ghoul never lit models by it): a directional light where the static world lets it through (the sun
	   shadow map, gl3_csm.c - not the dynamic layer: a model would shadow itself), the ambient a little lower there
	   (the lightmap under the model already holds part of the sun) */
	"	if (omSunK > 0.0 && omCsmSun.w > 0.5 && omCsmAmb.w > 0.0)\n"
	"	{\n"
	"		vec4 wq = omInvPV * vPos;\n"
	"		vec3 wp = wq.xyz / wq.w, nw = omE2W * n;\n"
	"		float fade;\n"
	"		float vis = omCsmSunVis(wp, nw, fade);\n"
	"		if (vis > 0.0)\n"
	"		{\n"
	"			float sk = omCsmAmb.w * omSunK * vis;\n"
	"			vec3 Ls = transpose(omE2W) * omCsmSun.xyz;\n"
	"			float nl = max(dot(n, Ls), 0.0);\n"
	"			c *= 1.0 - 0.3 * sk;\n"
	"			c += (soft > 0.0 ? omFabricLight(nl,dot(coarseN,Ls),soft) : nl) * sk * md.rgb;\n"
	"			if (nl > 0.0)\n"
	"			{\n"
	"				vec3 h = normalize(Ls + v);\n"
	"				float nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);\n"
	"				vec3 F = F0 + (vec3(1.0) - F0) * pow(1.0 - vh, 5.0);\n"
	"				sp += min(vec3(sk) * nl * F * (3.14159 * omGGX(nh, a) * omVis(nl, nv, a)), omCap);\n"
	"			}\n"
	"		}\n"
	"	}\n"
	"	vec3 R = reflect(-v, n);\n"
	"	vec3 Fe = F0 + (max(vec3(1.0 - rough), F0) - F0) * pow(1.0 - nv, 5.0);\n"
	/* the surroundings: the probe cube maps where there are any (mip by roughness, the gloss of the room the model
	   stands in), else the ambient cube along the reflection. Always blurred (mip 2.5 and up) and at most 0.6: the
	   low-poly models' interpolated normals showed every triangle in a sharp reflection (the hands, the weapon) */
	"	vec3 env = amb * omAmbK(R);\n"
#ifndef YQ2_GL3_GLES3
	"	if (pcount > 0.5)\n"
	"	{\n"
	"		vec4 wq = omInvPV * vPos;\n"
	"		env = Probe(wq.xyz / wq.w, omE2W * R, " EMU_PROBE_LOD " + rough * 4.0);\n"
	"	}\n"
#endif
	"	float envk = 0.6 - 0.4 * rough;\n"
	"	float speck = vm ? 0.6 : 1.0;\n"
	"	if (omFinish != 0) speck = mix(speck,omFinish == 1 ? 0.38 : 0.15,omFinish == 4 ? omNap : 1.0);\n"
	"	if (omWeap == 1)\n"
	"	{\n"
	"		envk = 0.15;\n"
	"		speck = 0.70;\n"
	"	}\n"
	"	else if (omWeap == 2)\n"
	"	{\n"
	"		envk = 0.0;\n"
	"		speck = 0.0;\n"
	"	}\n"
	"	if (omShard > 0.5)\n"
	"		envk = 0.9;\n"
	"	sp += env * Fe * envk;\n"
	"	omSpec = sp * omPbrK * speck;\n"
	"	if (omWeap != 0)\n"
	"		c.rgb *= 0.88;\n"
	"	return vec4(min(c, vec3(2.0)), clamp(md.a, 0.0, 1.0));\n"
	"}\n"
	/* GFX-modern light beams (gl3_post.c): the lamp pools of the last view; a ground shadow in one gives
	   way to the lamp's own shadow of the character */
	"uniform int omBeamN;\n"
	"uniform vec4 omBeam[16];\n"
	"float omBeamKeep(vec3 wp)\n"
	"{\n"
	"	float pool = 0.0;\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		if (i >= omBeamN) break;\n"
	"		vec3 q = wp - omBeam[i * 4].xyz;\n"
	"		vec3 ax = omBeam[i * 4 + 1].xyz;\n"
	"		float h = dot(q, ax), hn = h / omBeam[i * 4].w;\n"
	"		if (hn < omBeam[i * 4 + 3].x || hn > 1.3) continue;\n"
	"		float R = max(mix(omBeam[i * 4 + 1].w, omBeam[i * 4 + 2].w, hn), 0.5);\n"
	"		pool = max(pool, (1.0 - smoothstep(0.6, 1.0, length(q - h * ax) / R)) * smoothstep(omBeam[i * 4 + 3].x, omBeam[i * 4 + 3].x + 0.1, hn));\n"
	"	}\n"
	"	return 1.0 - 0.85 * pool;\n"
	"}\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	omSpec = vec3(0.0);\n"
	"	omScatter = vec3(0.0);\n"
	"	omMetal = 0.0;\n"
	"	vec4 c = (omPPL == 2) ? omLitPBR(vColor) : (omPPL != 0) ? omLit(vColor) : vColor;\n"
	"	if (texenv != 0)\n"
	"	{\n"
	"		vec4 r = texture(tex, vTex);\n"
	"		vec4 t;\n"
	"		bool hasColor = true, hasAlpha = true;\n"
	"		if (texswz == 0) t = r;\n"
	"		else if (texswz == 1) { t = vec4(r.rgb, 1.0); hasAlpha = false; }\n"
	"		else if (texswz == 2) { t = vec4(1.0, 1.0, 1.0, r.r); hasColor = false; }\n"
	"		else if (texswz == 3) { t = vec4(1.0, 1.0, 1.0, r.a); hasColor = false; }\n"
	"		else if (texswz == 4) { t = vec4(r.rrr, 1.0); hasAlpha = false; }\n"
	"		else if (texswz == 5) t = vec4(r.rrr, r.g);\n"
	"		else if (texswz == 6) t = r.rrrr;\n"
	"		else if (texswz == 7) { t = vec4(1.0, 1.0, 1.0, r.g); hasColor = false; }\n"
	"		else t = vec4(r.rrr, r.a);\n"
	"		if (texenv == 2)\n"
	"		{\n"
	"			c = vec4(hasColor ? t.rgb : c.rgb, hasAlpha ? t.a : c.a);\n"
	"		}\n"
	"		else if (texenv == 3)\n"
	"		{\n"
	"			if (!hasAlpha) c.rgb = t.rgb;\n"
	"			else if (hasColor) c.rgb = mix(c.rgb, t.rgb, t.a);\n"
	"			else c *= t;\n"
	"		}\n"
	"		else if (texenv == 4)\n"
	"		{\n"
	"			c.rgb = c.rgb * (vec3(1.0) - t.rgb);\n"
	"			c.a = c.a * t.a;\n"
	"		}\n"
	"		else if (texenv == 5)\n"
	"		{\n"
	"			c.rgb = min(c.rgb + t.rgb, vec3(1.0));\n"
	"			c.a = c.a * t.a;\n"
	"		}\n"
	"		else c *= t;\n"
	"	}\n"
	/* the gloss of a glossy SoF material (weapons, buckles, helmets) is coloured by the texture as a metal's; the sheen of
	   the others is white like a dielectric's */
	"	if (omPPL == 2 && (texenv == 0 || texenv == 1))\n"
	"		c.rgb += omSpec * ((texenv == 1 && omMetal > 0.5) ? texture(tex, vTex).rgb * ((omWeap == 1) ? 1.0 : 1.6) : vec3(1.0));\n"
	/* without the PBR path the shard still catches a pale Fresnel, the same curve as the glass panes */
	"	if (omShard > 0.5 && omPPL != 2)\n"
	"	{\n"
	"		vec3 sn = dot(vEN, vEN) > 1e-12 ? normalize(vEN) : vec3(0.0, 0.0, 1.0);\n"
	"		float snv = max(dot(sn, -normalize(vEP)), 0.0);\n"
	"		c.rgb += vec3(0.85, 0.92, 1.0) * (0.04 + 0.96 * pow(1.0 - snv, 5.0));\n"
	"	}\n"
	/* GFX-modern r_om_sss: skin - a warm texel (red over green over blue, not grey, not white) - takes the wrapped
	   light with the red of blood under it: the terminator on a face turns soft and warm instead of a hard grey line
	   (the cheap pre-integrated look of console-era skin) */
	"	if (omPPL == 2 && (omFinish == 0 || omFinish == 4) && omSssK > 0.0 && (texenv == 0 || texenv == 1))\n"
	"	{\n"
	"		vec3 tx = texture(tex, vTex).rgb;\n"
	"		float sk = smoothstep(0.03, 0.12, tx.r - tx.g) * smoothstep(0.015, 0.07, tx.g - tx.b) * smoothstep(0.12, 0.25, tx.r) * (1.0 - smoothstep(0.75, 0.95, tx.g));\n"
	"		c.rgb += omScatter * tx * vec3(1.0, 0.42, 0.28) * (1.6 * sk * omSssK) * (1.0-omNap);\n"
	"	}\n"
	"	vec3 omPre = (fogon != 0) ? c.rgb * vFog : c.rgb;\n"
	"	if (fogon != 0) c.rgb = mix(fogcolor.rgb, c.rgb, vFog);\n"
	"	if (omRFOn != 0)\n"
	"	{\n"
	"		vec4 wf = omInvPV * vPos;\n"
	"		vec4 F = omRegionFog(wf.xyz / wf.w);\n"
	"		omPre *= 1.0 - F.a;\n"
	"		c.rgb = (omRFOn == 2) ? c.rgb * (1.0 - F.a) : c.rgb * (1.0 - F.a) + F.rgb;\n"
	"	}\n"
	"	if (omCsmRepl != 0 || omBeamN > 0)\n"
	"	{\n"
	"		vec4 w = omInvPV * vPos;\n"
	"		if (omCsmRepl != 0) c.a *= omCsmGhoulShadowKeep(w.xyz / w.w);\n"
	"		if (omBeamN > 0) c.a *= omBeamKeep(w.xyz / w.w);\n"
	"	}\n"
	"	bool pass = true;\n"
	"	if (alphafunc == 0) pass = false;\n"
	"	else if (alphafunc == 1) pass = c.a < alpharef;\n"
	"	else if (alphafunc == 2) pass = c.a == alpharef;\n"
	"	else if (alphafunc == 3) pass = c.a <= alpharef;\n"
	"	else if (alphafunc == 4) pass = c.a > alpharef;\n"
	"	else if (alphafunc == 5) pass = c.a != alpharef;\n"
	"	else if (alphafunc == 6) pass = c.a >= alpharef;\n"
	"	float omW = fwidth(c.a);\n"
	"	if (omA2C != 0)\n" /* r_om_a2c: greater / greater-or-equal widened to about a pixel, as coverage */
	"	{\n"
	"		pass = true;\n"
	"		c.a = clamp((c.a - alpharef) / max(omW, 0.0001) + 0.5, 0.0, 1.0);\n"
	"		if (c.a <= 0.0) discard;\n"
	"	}\n"
	"	if (!pass) discard;\n"
	"	if (omSoftAdd.x > 0.5 && gl_DepthRange.diff > 0.5)\n"   /* not the view weapon (its own depth range) */
	"	{\n"
	"		float rim = abs(dot(normalize(vEN), normalize(-vEP)));\n"
	"		float k = smoothstep(0.0, 0.55, rim);\n"
	"		if (omSoftAdd.y > 0.5)\n"
	"		{\n"
	"			float zs = texture(omSoftAddDepth, gl_FragCoord.xy * omSoftAddV.xy).r;\n"
	"			float ds = omSoftAddP.y / ((zs - omSoftAddP.z) / (omSoftAddP.w - omSoftAddP.z) * 2.0 - 1.0 + omSoftAddP.x);\n"
	"			float df = omSoftAddP.y / ((gl_FragCoord.z - omSoftAddP.z) / (omSoftAddP.w - omSoftAddP.z) * 2.0 - 1.0 + omSoftAddP.x);\n"
	"			k *= clamp((ds - df) / omSoftAdd.z, 0.0, 1.0);\n"
	"		}\n"
	"		c *= k;\n"
	"	}\n"
	/* B2: a captured light is the visible colour (fog and the soft edge included), linear, and the scene
	   gets black so the composite is the only add. The bloom stays on omPre either way, as in 0.2.5. */
	"	if (omFxLight.z > 0.5)\n"
	"	{\n"
	"		vec3 omLin = pow(max(c.rgb, vec3(0.0)), vec3(max(omFxLight.y, 0.001)));\n"
	"		outFxLight = vec4(omLin, 1.0);\n"
	"		if (omEmis.w > 1.5) outEmissive = vec4(omEmis.xyz, c.a);\n"
	"		else if (omEmis.w > 0.5) outEmissive = vec4(omPre * omEmis.x, c.a);\n"
	"		else outEmissive = vec4(0.0, 0.0, 0.0, c.a);\n"
	"		outColor = vec4(0.0, 0.0, 0.0, c.a);\n"
	"	}\n"
	"	else\n"
	"	{\n"
	"		outColor = c;\n"
	"		if (omEmis.w > 1.5) outEmissive = vec4(omEmis.xyz, c.a);\n"
	"		else if (omEmis.w > 0.5) outEmissive = vec4(omPre * omEmis.x, c.a);\n"
	"		if (omFxLight.w > 0.5) outFxLight = vec4(c.rgb, c.a);\n"
	"	}\n"
	"}\n";

/* the per-primitive uniforms of E.prog are sent only when they change: every glBegin/glEnd primitive of a Ghoul
   model is a draw of its own and set ~20 uniforms, among them the 8 lights x 6 vec4 of the per-pixel lighting,
   mostly the same values as for the previous primitive of the same model */
typedef struct
{
	unsigned gen;
	int bytes, bigcap;
	byte small[64];
	byte *big;
} emuucache_t;

static emuucache_t ucache[256];
static unsigned ucgen = 1;
static int uccontext = -1;

static qboolean
USame(GLint loc, const void *p, int bytes)
{
	emuucache_t *e;
	byte *buf;

	if (loc < 0)
	{
		return true; /* not in the program: glUniform would do nothing */
	}

	if (uccontext != gl3_contextgen)
	{
		uccontext = gl3_contextgen;
		ucgen++;
	}

	if (loc >= (GLint)(sizeof(ucache) / sizeof(ucache[0])))
	{
		return false;
	}

	e = &ucache[loc];

	if (bytes <= (int)sizeof(e->small))
	{
		buf = e->small;
	}
	else
	{
		if (e->bigcap < bytes)
		{
			byte *b = realloc(e->big, bytes);

			if (!b)
			{
				e->gen = 0;
				return false;
			}

			e->big = b;
			e->bigcap = bytes;
		}

		buf = e->big;
	}

	if ((e->gen == ucgen) && (e->bytes == bytes) && !memcmp(buf, p, bytes))
	{
		return true;
	}

	memcpy(buf, p, bytes);
	e->gen = ucgen;
	e->bytes = bytes;
	return false;
}

static void U1i(GLint l, int v) { if (!USame(l, &v, sizeof(v))) glUniform1i(l, v); }
static void U1f(GLint l, float v) { if (!USame(l, &v, sizeof(v))) glUniform1f(l, v); }
static void U1fv(GLint l, int n, const float *v) { if (!USame(l, v, n * (int)sizeof(float))) glUniform1fv(l, n, v); }
static void U4f(GLint l, float a, float b, float c, float d)
{
	float v[4] = {a, b, c, d};

	if (!USame(l, v, sizeof(v)))
	{
		glUniform4fv(l, 1, v);
	}
}
static void U3fv(GLint l, int n, const float *v) { if (!USame(l, v, n * 3 * (int)sizeof(float))) glUniform3fv(l, n, v); }
static void U4fv(GLint l, int n, const float *v) { if (!USame(l, v, n * 4 * (int)sizeof(float))) glUniform4fv(l, n, v); }
static void UM3(GLint l, const float *v) { if (!USame(l, v, 9 * (int)sizeof(float))) glUniformMatrix3fv(l, 1, GL_FALSE, v); }
static void UM4(GLint l, const float *v) { if (!USame(l, v, 16 * (int)sizeof(float))) glUniformMatrix4fv(l, 1, GL_FALSE, v); }

static GLuint
Compile(GLenum type, const char *src)
{
#ifdef YQ2_GL3_GLES3
	const char *version = GL3_GLES_HEADER;
#else
	const char *version = "#version 150\n";
#endif
	const char *srcs[2] = {version, src};
	GLuint s = glCreateShader(type);
	GLint ok = 0;
	char *rf = NULL;
	char *wrapped;

	/* E19 r_om_fogpix: the per-pixel fog of the regions (omRegionFog) */
	if (type == GL_FRAGMENT_SHADER)
	{
		size_t l = strlen(OM_REGIONFOG_GLSL) + strlen(src) + 1;

		rf = malloc(l);
		if (rf)
		{
			snprintf(rf, l, "%s%s", OM_REGIONFOG_GLSL, src);
			src = rf;
			srcs[1] = src;
		}
	}

	/* GFX-modern: the emissive output of the post path */
	wrapped = (type == GL_FRAGMENT_SHADER) ? GL3_Post_WrapFragment(src, NULL) : NULL;

	if (wrapped)
	{
		srcs[1] = wrapped;
	}

	glShaderSource(s, 2, srcs, NULL);
	glCompileShader(s);
	free(wrapped);
	free(rf);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		Com_Printf("Ghoul GL emulation: shader compile failed: %s\n", log);
		glDeleteShader(s);
		return 0;
	}

	return s;
}

static qboolean
CreateObjects(void)
{
	GLuint vs, fs;
	GLint ok = 0;

	if (E.prog)
	{
		return true;
	}

	vs = Compile(GL_VERTEX_SHADER, emu_vs);
	{
		/* GFX-modern: the sun shadow functions in front (gl3_csm.c) */
		char *f = GL3_CSM_Prepend(emu_fs);

		fs = Compile(GL_FRAGMENT_SHADER, f ? f : emu_fs);
		free(f);
	}

	if (!vs || !fs)
	{
		return false;
	}

	E.prog = glCreateProgram();
	ucgen++; /* a new program: no uniform value is known */
	glAttachShader(E.prog, vs);
	glAttachShader(E.prog, fs);
	glBindAttribLocation(E.prog, GL3_ATTRIB_POSITION, "position");
	glBindAttribLocation(E.prog, GL3_ATTRIB_TEXCOORD, "texCoord");
	glBindAttribLocation(E.prog, GL3_ATTRIB_LMTEXCOORD, "fogFactor");
	glBindAttribLocation(E.prog, GL3_ATTRIB_COLOR, "vertColor");
	glBindAttribLocation(E.prog, GL3_ATTRIB_NORMAL, "eyeNormal");
	glBindAttribLocation(E.prog, GL3_ATTRIB_LIGHTFLAGS, "eyePos");
	GL3_Post_BindOutputs(E.prog);
	glLinkProgram(E.prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glGetProgramiv(E.prog, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(E.prog, sizeof(log), NULL, log);
		Com_Printf("Ghoul GL emulation: link failed: %s\n", log);
		glDeleteProgram(E.prog);
		E.prog = 0;
		return false;
	}

	E.u_tex = glGetUniformLocation(E.prog, "tex");
	E.u_texenv = glGetUniformLocation(E.prog, "texenv");
	E.u_texswz = glGetUniformLocation(E.prog, "texswz");
	E.u_alphafunc = glGetUniformLocation(E.prog, "alphafunc");
	E.u_alpharef = glGetUniformLocation(E.prog, "alpharef");
	E.u_a2c = glGetUniformLocation(E.prog, "omA2C");
	E.u_fog = glGetUniformLocation(E.prog, "fogon");
	E.u_fogcolor = glGetUniformLocation(E.prog, "fogcolor");
	E.u_emis = glGetUniformLocation(E.prog, "omEmis");
	E.u_fxlight = glGetUniformLocation(E.prog, "omFxLight");
	E.u_invpv = glGetUniformLocation(E.prog, "omInvPV");
	E.u_rf = glGetUniformLocation(E.prog, "omRFOn");
	{
		GLint rt = glGetUniformLocation(E.prog, "omRFTab");

		if (rt != -1)
		{
			GL3_UseProgram(E.prog);
			glUniform1i(rt, 17); /* gl3_fog.c PixFrame */
		}
	}
	E.u_csmrepl = glGetUniformLocation(E.prog, "omCsmRepl");
	E.u_ppl = glGetUniformLocation(E.prog, "omPPL");
	E.u_shard = glGetUniformLocation(E.prog, "omShard");
	E.u_pbrk = glGetUniformLocation(E.prog, "omPbrK");
	E.u_weap = glGetUniformLocation(E.prog, "omWeap");
	E.u_finish = glGetUniformLocation(E.prog, "omFinish");
	E.u_clothSoft = glGetUniformLocation(E.prog, "omClothSoft");
	E.u_sssk = glGetUniformLocation(E.prog, "omSssK");
	E.u_sunk = glGetUniformLocation(E.prog, "omSunK");
	E.u_lsk = glGetUniformLocation(E.prog, "omLsK");
	E.u_pplL = glGetUniformLocation(E.prog, "omL");
	E.u_pplM = glGetUniformLocation(E.prog, "omM");
	E.u_ambon = glGetUniformLocation(E.prog, "omAmbOn");
	E.u_amb = glGetUniformLocation(E.prog, "omAmb");
	E.u_e2w = glGetUniformLocation(E.prog, "omE2W");
	E.u_beamn = glGetUniformLocation(E.prog, "omBeamN");
	E.u_beam = glGetUniformLocation(E.prog, "omBeam");
	E.u_tessL = glGetUniformLocation(E.prog, "omTessL");
	E.u_tessK = glGetUniformLocation(E.prog, "omTessK");
	E.u_tessCap = glGetUniformLocation(E.prog, "omTessCap");
	E.u_tessProj = glGetUniformLocation(E.prog, "omTessProj");
	E.u_tessTab = glGetUniformLocation(E.prog, "omTessTab");
	E.u_cyl0 = glGetUniformLocation(E.prog, "omCyl0");
	E.u_cyl1 = glGetUniformLocation(E.prog, "omCyl1");
	E.u_cylr = glGetUniformLocation(E.prog, "omCylR");
	E.tesstabL = 0;
	E.context = gl3_contextgen;
	GL3_UseProgram(E.prog);
	GL3_CSM_BindProgram(E.prog);
#ifndef YQ2_GL3_GLES3
	/* the probe cube maps on their own units from the start, not only once a PBR-lit draw sets the probes:
	   unset they share unit 0 with "tex" and Mesa drops every Ghoul draw (no models on Linux) */
	GL3_Probes_BindSamplers(E.prog);
#endif
#ifndef YQ2_GL3_GLES3
	if (E.u_tessL != -1)
	{
		glUniform1i(glGetUniformLocation(E.prog, "omTessBuf"), EMU_TBO_UNIT);
		glGenVertexArrays(1, &E.tessvao);
		glGenBuffers(1, &E.tbo);
		glBindBuffer(GL_TEXTURE_BUFFER, E.tbo);
		glBufferData(GL_TEXTURE_BUFFER, 4096, NULL, GL_STREAM_DRAW);
		glGenTextures(1, &E.tbotex);
		GL3_SelectTMU(GL_TEXTURE0 + EMU_TBO_UNIT);
		glBindTexture(GL_TEXTURE_BUFFER, E.tbotex);
		glTexBuffer(GL_TEXTURE_BUFFER, GL_R32F, E.tbo);
		glBindBuffer(GL_TEXTURE_BUFFER, 0);
		GL3_SelectTMU(GL_TEXTURE0);
	}
#endif

	glGenVertexArrays(1, &E.vao);
	GL3_BindVAO(E.vao);
	glGenBuffers(1, &E.vbo);
	GL3_BindVBO(E.vbo);
	glEnableVertexAttribArray(GL3_ATTRIB_POSITION);
	qglVertexAttribPointer(GL3_ATTRIB_POSITION, 4, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, pos));
	glEnableVertexAttribArray(GL3_ATTRIB_COLOR);
	qglVertexAttribPointer(GL3_ATTRIB_COLOR, 4, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, rgba));
	glEnableVertexAttribArray(GL3_ATTRIB_TEXCOORD);
	qglVertexAttribPointer(GL3_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, st));
	glEnableVertexAttribArray(GL3_ATTRIB_LMTEXCOORD);
	qglVertexAttribPointer(GL3_ATTRIB_LMTEXCOORD, 1, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, fog));
	glEnableVertexAttribArray(GL3_ATTRIB_NORMAL);
	qglVertexAttribPointer(GL3_ATTRIB_NORMAL, 3, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, en));
	glEnableVertexAttribArray(GL3_ATTRIB_LIGHTFLAGS);
	qglVertexAttribPointer(GL3_ATTRIB_LIGHTFLAGS, 3, GL_FLOAT, GL_FALSE, sizeof(emuvtx_t), offsetof(emuvtx_t, eye));
	GL3_BindVAO(0);
	return true;
}

static int
TexSwizzle(GLuint tex)
{
	return (E.texswz && (tex < (GLuint)E.numtexswz)) ? E.texswz[tex] : SWZ_RGBA;
}

static void
SetTexSwizzle(GLuint tex, int swz)
{
	if (tex >= (GLuint)E.numtexswz)
	{
		int n = E.numtexswz ? E.numtexswz : 1024;
		byte *p;

		while ((GLuint)n <= tex)
		{
			n *= 2;
		}

		if (n > (1 << 20))
		{
			return;
		}

		p = realloc(E.texswz, n);

		if (!p)
		{
			return;
		}

		memset(p + E.numtexswz, SWZ_RGBA, n - E.numtexswz);
		E.texswz = p;
		E.numtexswz = n;
	}

	E.texswz[tex] = (byte)swz;
}

static int
AlphaFuncIndex(GLenum f)
{
	return ((f >= GL_NEVER) && (f <= GL_ALWAYS)) ? (int)(f - GL_NEVER) : 7;
}

static int
TexEnvIndex(void)
{
	if (!E.texture2d || !E.boundtex)
	{
		return 0;
	}

	switch (E.texenv)
	{
		case GHL_GL_REPLACE:
			return 2;
		case GHL_GL_DECAL:
			return 3;
		case 0x0BE2: /* GL_BLEND */
			return 4;
		case 0x0104: /* GL_ADD */
			return 5;
		default:
			return 1;
	}
}

/* the provoking vertex of triangle (a, b, c) in primitive mode prim: the last one, but the first for polygons */
static void
AddTri(emuvtx_t *out, int *n, int a, int b, int c, int provoking)
{
	out[*n] = E.verts[a];
	out[*n + 1] = E.verts[b];
	out[*n + 2] = E.verts[c];

	if (E.shademodel == GHL_GL_FLAT)
	{
		int k;

		for (k = 0; k < 3; k++)
		{
			memcpy(out[*n + k].rgba, E.verts[provoking].rgba, sizeof(out[0].rgba));
		}
	}

	*n += 3;
}

/* A listed round prop is a short prism (the jpn1 cans are five sides). PN keeps those corners, so the
   silhouette stays the prism. The new points on a face move out to the circle the corners already lie on. */

static void
CylClear(void)
{
	E.cyl0[3] = 0.0f;
	E.cyl1[3] = 0.0f;
}

static int
CylAngCmp(const void *pa, const void *pb)
{
	float d = *(const float *)pa - *(const float *)pb;

	if (d < 0.0f)
	{
		return -1;
	}

	return (d > 0.0f) ? 1 : 0;
}

static int
CylPower(const float c[3][3], float v[3], const float *lock, const float *lock2)
{
	int it;

	for (it = 0; it < 24; it++)
	{
		float w[3], L, d;

		w[0] = c[0][0] * v[0] + c[0][1] * v[1] + c[0][2] * v[2];
		w[1] = c[1][0] * v[0] + c[1][1] * v[1] + c[1][2] * v[2];
		w[2] = c[2][0] * v[0] + c[2][1] * v[1] + c[2][2] * v[2];

		if (lock)
		{
			d = w[0] * lock[0] + w[1] * lock[1] + w[2] * lock[2];
			w[0] -= d * lock[0];
			w[1] -= d * lock[1];
			w[2] -= d * lock[2];
		}

		if (lock2)
		{
			d = w[0] * lock2[0] + w[1] * lock2[1] + w[2] * lock2[2];
			w[0] -= d * lock2[0];
			w[1] -= d * lock2[1];
			w[2] -= d * lock2[2];
		}

		L = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);

		if (L < 1.0e-8f)
		{
			return 0;
		}

		v[0] = w[0] / L;
		v[1] = w[1] / L;
		v[2] = w[2] / L;
	}

	return 1;
}

static void
CylBasis(const float axis[3], float u[3], float v[3])
{
	float ax = fabsf(axis[0]), ay = fabsf(axis[1]), az = fabsf(axis[2]);
	float t[3], L;

	if ((ax <= ay) && (ax <= az))
	{
		t[0] = 1.0f;
		t[1] = 0.0f;
		t[2] = 0.0f;
	}
	else if (ay <= az)
	{
		t[0] = 0.0f;
		t[1] = 1.0f;
		t[2] = 0.0f;
	}
	else
	{
		t[0] = 0.0f;
		t[1] = 0.0f;
		t[2] = 1.0f;
	}

	u[0] = t[1] * axis[2] - t[2] * axis[1];
	u[1] = t[2] * axis[0] - t[0] * axis[2];
	u[2] = t[0] * axis[1] - t[1] * axis[0];
	L = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);

	if (L < 1.0e-8f)
	{
		u[0] = 1.0f;
		u[1] = 0.0f;
		u[2] = 0.0f;
		L = 1.0f;
	}

	u[0] /= L;
	u[1] /= L;
	u[2] /= L;
	v[0] = axis[1] * u[2] - axis[2] * u[1];
	v[1] = axis[2] * u[0] - axis[0] * u[2];
	v[2] = axis[0] * u[1] - axis[1] * u[0];
}

/* Largest angular gap of the outer corners around axis. A pentagon is about 1.26. A flat or a box is wider. */
static float
CylGap(const emuvtx_t *in, int n, const float org[3], const float axis[3])
{
	static float ang[768];
	float u[3], v[3], maxr = 0.0f;
	int i, m = 0;

	CylBasis(axis, u, v);

	for (i = 0; i < n; i++)
	{
		float d0 = in[i].eye[0] - org[0], d1 = in[i].eye[1] - org[1], d2 = in[i].eye[2] - org[2];
		float h = d0 * axis[0] + d1 * axis[1] + d2 * axis[2];
		float rx = d0 - axis[0] * h, ry = d1 - axis[1] * h, rz = d2 - axis[2] * h;
		float r = sqrtf(rx * rx + ry * ry + rz * rz);

		if (r > maxr)
		{
			maxr = r;
		}
	}

	if (maxr < 0.5f)
	{
		return 7.0f;
	}

	for (i = 0; i < n; i++)
	{
		float d0 = in[i].eye[0] - org[0], d1 = in[i].eye[1] - org[1], d2 = in[i].eye[2] - org[2];
		float h = d0 * axis[0] + d1 * axis[1] + d2 * axis[2];
		float rx = d0 - axis[0] * h, ry = d1 - axis[1] * h, rz = d2 - axis[2] * h;
		float r = sqrtf(rx * rx + ry * ry + rz * rz);
		float x, y;

		if ((r <= maxr * 0.65f) || (m >= 768))
		{
			continue;
		}

		x = rx * u[0] + ry * u[1] + rz * u[2];
		y = rx * v[0] + ry * v[1] + rz * v[2];
		ang[m++] = atan2f(y, x);
	}

	if (m < 5)
	{
		return 7.0f;
	}

	qsort(ang, (size_t)m, sizeof(ang[0]), CylAngCmp);

	{
		float gap = ang[0] + 6.2831853f - ang[m - 1];
		int k;

		for (k = 0; k < m - 1; k++)
		{
			float d = ang[k + 1] - ang[k];

			if (d > gap)
			{
				gap = d;
			}
		}

		return gap;
	}
}

static void
CylFit(const emuvtx_t *in, int n)
{
	float org[3], cov[3][3], axis[3][3], gap, bestgap, hmin, hmax, rb[16];
	int i, k, best, filled;

	CylClear();

	if ((n < 12) || (n > 768))
	{
		return;
	}

	org[0] = org[1] = org[2] = 0.0f;

	for (i = 0; i < n; i++)
	{
		org[0] += in[i].eye[0];
		org[1] += in[i].eye[1];
		org[2] += in[i].eye[2];
	}

	org[0] /= (float)n;
	org[1] /= (float)n;
	org[2] /= (float)n;
	memset(cov, 0, sizeof(cov));

	for (i = 0; i < n; i++)
	{
		float d[3];

		d[0] = in[i].eye[0] - org[0];
		d[1] = in[i].eye[1] - org[1];
		d[2] = in[i].eye[2] - org[2];

		for (k = 0; k < 3; k++)
		{
			int j;

			for (j = 0; j < 3; j++)
			{
				cov[k][j] += d[k] * d[j];
			}
		}
	}

	axis[0][0] = 0.0f;
	axis[0][1] = 0.0f;
	axis[0][2] = 1.0f;

	if (!CylPower(cov, axis[0], NULL, NULL))
	{
		return;
	}

	axis[1][0] = 1.0f;
	axis[1][1] = 0.0f;
	axis[1][2] = 0.0f;

	if (!CylPower(cov, axis[1], axis[0], NULL))
	{
		return;
	}

	axis[2][0] = axis[0][1] * axis[1][2] - axis[0][2] * axis[1][1];
	axis[2][1] = axis[0][2] * axis[1][0] - axis[0][0] * axis[1][2];
	axis[2][2] = axis[0][0] * axis[1][1] - axis[0][1] * axis[1][0];
	{
		float L = sqrtf(axis[2][0] * axis[2][0] + axis[2][1] * axis[2][1] + axis[2][2] * axis[2][2]);

		if (L < 1.0e-8f)
		{
			return;
		}

		axis[2][0] /= L;
		axis[2][1] /= L;
		axis[2][2] /= L;
	}

	best = -1;
	bestgap = 1.50f;

	for (k = 0; k < 3; k++)
	{
		gap = CylGap(in, n, org, axis[k]);

		if (gap < bestgap)
		{
			bestgap = gap;
			best = k;
		}
	}

	if (best < 0)
	{
		return;
	}

	hmin = 1.0e30f;
	hmax = -1.0e30f;

	for (i = 0; i < n; i++)
	{
		float h = (in[i].eye[0] - org[0]) * axis[best][0] + (in[i].eye[1] - org[1]) * axis[best][1] +
			(in[i].eye[2] - org[2]) * axis[best][2];

		if (h < hmin)
		{
			hmin = h;
		}

		if (h > hmax)
		{
			hmax = h;
		}
	}

	if (hmax < hmin + 1.0f)
	{
		return;
	}

	memset(rb, 0, sizeof(rb));

	for (i = 0; i < n; i++)
	{
		float d0 = in[i].eye[0] - org[0], d1 = in[i].eye[1] - org[1], d2 = in[i].eye[2] - org[2];
		float h = d0 * axis[best][0] + d1 * axis[best][1] + d2 * axis[best][2];
		float rx = d0 - axis[best][0] * h, ry = d1 - axis[best][1] * h, rz = d2 - axis[best][2] * h;
		float r = sqrtf(rx * rx + ry * ry + rz * rz);
		float u = (h - hmin) / (hmax - hmin);
		int b = (int)(u * 16.0f);

		if (b < 0)
		{
			b = 0;
		}

		if (b > 15)
		{
			b = 15;
		}

		if (r > rb[b])
		{
			rb[b] = r;
		}
	}

	filled = -1;

	for (i = 0; i < 16; i++)
	{
		if (rb[i] <= 0.0f)
		{
			continue;
		}

		if ((filled >= 0) && (i > filled + 1))
		{
			int j;

			for (j = filled + 1; j < i; j++)
			{
				float t = (float)(j - filled) / (float)(i - filled);

				rb[j] = rb[filled] * (1.0f - t) + rb[i] * t;
			}
		}

		filled = i;
	}

	if (filled < 0)
	{
		return;
	}

	for (i = 0; (i < 16) && (rb[i] <= 0.0f); i++)
	{
	}

	for (k = 0; k < i; k++)
	{
		rb[k] = rb[i];
	}

	for (k = filled + 1; k < 16; k++)
	{
		rb[k] = rb[filled];
	}

	E.cyl0[0] = org[0];
	E.cyl0[1] = org[1];
	E.cyl0[2] = org[2];
	E.cyl0[3] = hmin;
	E.cyl1[0] = axis[best][0];
	E.cyl1[1] = axis[best][1];
	E.cyl1[2] = axis[best][2];
	E.cyl1[3] = hmax;
	memcpy(E.cylr, rb, sizeof(E.cylr));
}

/* Same rule as the omCyl block in the vertex shader. A point already on a corner stays. */
static void
CylMove(const float lin[3], float p[3])
{
	float rel0, rel1, rel2, h, rx, ry, rz, rl, span, hu, f, fr, R, scale;
	int i0, i1;

	if (!(E.cyl1[3] > E.cyl0[3] + 0.5f))
	{
		return;
	}

	rel0 = lin[0] - E.cyl0[0];
	rel1 = lin[1] - E.cyl0[1];
	rel2 = lin[2] - E.cyl0[2];
	h = rel0 * E.cyl1[0] + rel1 * E.cyl1[1] + rel2 * E.cyl1[2];
	rx = rel0 - E.cyl1[0] * h;
	ry = rel1 - E.cyl1[1] * h;
	rz = rel2 - E.cyl1[2] * h;
	rl = sqrtf(rx * rx + ry * ry + rz * rz);
	span = E.cyl1[3] - E.cyl0[3];
	hu = (h - E.cyl0[3]) / span;

	if (hu < 0.0f)
	{
		hu = 0.0f;
	}

	if (hu > 0.999f)
	{
		hu = 0.999f;
	}

	f = hu * 16.0f;
	i0 = (int)f;

	if (i0 > 15)
	{
		i0 = 15;
	}

	i1 = (i0 < 15) ? i0 + 1 : 15;
	fr = f - (float)i0;
	R = E.cylr[i0] * (1.0f - fr) + E.cylr[i1] * fr;

	if ((R <= 0.5f) || (rl <= R * 0.72f) || (rl >= R * 1.08f) || (rl < 1.0e-4f))
	{
		return;
	}

	scale = R / rl;
	p[0] = E.cyl0[0] + E.cyl1[0] * h + rx * scale;
	p[1] = E.cyl0[1] + E.cyl1[1] * h + ry * scale;
	p[2] = E.cyl0[2] + E.cyl1[2] * h + rz * scale;
}

/*
 * GFX-modern tessellation: each triangle becomes tess^2 triangles on the curved PN triangle (Vlachos et al.)
 * of its eye-space corners and normals; colour, texture coordinates and fog are interpolated linearly
 * (the lighting stays per original vertex). An edge whose end normals stand perpendicular to it - a hard
 * edge with split normals, a flat face - stays straight, so neighbours keep meeting without cracks.
 */
static emuvtx_t *
Tessellate(emuvtx_t *in, int *n)
{
	int L = E.tess, per = L * L * 3, t, nt = *n / 3, o = 0;

	if (E.maxtess < nt * per)
	{
		emuvtx_t *p = realloc(E.tessbuf, nt * per * sizeof(*p));

		if (!p)
		{
			return in;
		}

		E.tessbuf = p;
		E.maxtess = nt * per;
	}

	for (t = 0; t < nt; t++)
	{
		const emuvtx_t *a = &in[t * 3], *b = &in[t * 3 + 1], *c = &in[t * 3 + 2];
		const float *P1 = a->eye, *P2 = b->eye, *P3 = c->eye;
		const float *N1 = a->en, *N2 = b->en, *N3 = c->en;
		float cp[10][3], Ev[3], V[3];
		float e01, e12, e20;
		int i, j, k;

		e01 = (P2[0] - P1[0]) * (P2[0] - P1[0]) + (P2[1] - P1[1]) * (P2[1] - P1[1]) + (P2[2] - P1[2]) * (P2[2] - P1[2]);
		e12 = (P3[0] - P2[0]) * (P3[0] - P2[0]) + (P3[1] - P2[1]) * (P3[1] - P2[1]) + (P3[2] - P2[2]) * (P3[2] - P2[2]);
		e20 = (P1[0] - P3[0]) * (P1[0] - P3[0]) + (P1[1] - P3[1]) * (P1[1] - P3[1]) + (P1[2] - P3[2]) * (P1[2] - P3[2]);
		e01 = sqrtf(e01);
		e12 = sqrtf(e12);
		e20 = sqrtf(e20);

#define PN_W(Pi, Pj, Ni) (((Pj)[0] - (Pi)[0]) * (Ni)[0] + ((Pj)[1] - (Pi)[1]) * (Ni)[1] + ((Pj)[2] - (Pi)[2]) * (Ni)[2])
		/* control points: 0 b210, 1 b120, 2 b021, 3 b012, 4 b102, 5 b201, 6 b111 */
		for (k = 0; k < 3; k++)
		{
			cp[0][k] = (2 * P1[k] + P2[k] - PN_W(P1, P2, N1) * N1[k]) / 3;
			cp[1][k] = (2 * P2[k] + P1[k] - PN_W(P2, P1, N2) * N2[k]) / 3;
			cp[2][k] = (2 * P2[k] + P3[k] - PN_W(P2, P3, N2) * N2[k]) / 3;
			cp[3][k] = (2 * P3[k] + P2[k] - PN_W(P3, P2, N3) * N3[k]) / 3;
			cp[4][k] = (2 * P3[k] + P1[k] - PN_W(P3, P1, N3) * N3[k]) / 3;
			cp[5][k] = (2 * P1[k] + P3[k] - PN_W(P1, P3, N1) * N1[k]) / 3;
			Ev[k] = (cp[0][k] + cp[1][k] + cp[2][k] + cp[3][k] + cp[4][k] + cp[5][k]) / 6;
			V[k] = (P1[k] + P2[k] + P3[k]) / 3;
			cp[6][k] = Ev[k] + (Ev[k] - V[k]) / 2;
		}
#undef PN_W

		for (i = 0; i < L; i++)
		{
			for (j = 0; i + j < L; j++)
			{
				/* (i, j): u = i / L weights corner 1, v = j / L corner 2; same winding as the original */
				int tri[2][3][2] = {{{i, j}, {i + 1, j}, {i, j + 1}}, {{i + 1, j}, {i + 1, j + 1}, {i, j + 1}}};
				int q, nq = (i + j < L - 1) ? 2 : 1;

				for (q = 0; q < nq; q++)
				{
					int m;

					for (m = 0; m < 3; m++)
					{
						emuvtx_t *v = &E.tessbuf[o++];
						float u = (float)tri[q][m][0] / L, w2 = (float)tri[q][m][1] / L, w = 1.0f - u - w2;
						float p[4], lin[3], pn[3], *proj = E.proj[E.projdepth];
						int r;

						for (r = 0; r < 3; r++)
						{
							lin[r] = P1[r] * u + P2[r] * w2 + P3[r] * w;
							pn[r] = P1[r] * u * u * u + P2[r] * w2 * w2 * w2 + P3[r] * w * w * w +
								3 * (cp[0][r] * u * u * w2 + cp[1][r] * u * w2 * w2 + cp[5][r] * u * u * w +
								cp[2][r] * w2 * w2 * w + cp[4][r] * u * w * w + cp[3][r] * w2 * w * w) +
								6 * cp[6][r] * u * w2 * w;
						}

						/* Part of the way from the flat triangle to the PN surface. The cap matches
						   the GPU path (OM_TessLimit): a shared edge uses that edge on both faces. */
						for (r = 0; r < 3; r++)
						{
							p[r] = lin[r] + E.tessk * (pn[r] - lin[r]);
						}

						if (E.pncap > 0.0f)
						{
							float delta[3], len, lim;

							for (r = 0; r < 3; r++)
							{
								delta[r] = p[r] - lin[r];
							}

							len = sqrtf(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
							lim = OM_TessLimit(E.pncap, e01, e12, e20, u, w2, w);

							if ((len > lim) && (len > 0.0f))
							{
								float s = lim / len;

								for (r = 0; r < 3; r++)
								{
									p[r] = lin[r] + delta[r] * s;
								}
							}
						}

						CylMove(lin, p);
						p[3] = 1;
						MatVec(proj, p, v->pos);

						for (r = 0; r < 4; r++)
						{
							v->rgba[r] = a->rgba[r] * u + b->rgba[r] * w2 + c->rgba[r] * w;
						}

						v->st[0] = a->st[0] * u + b->st[0] * w2 + c->st[0] * w;
						v->st[1] = a->st[1] * u + b->st[1] * w2 + c->st[1] * w;
						v->fog = a->fog * u + b->fog * w2 + c->fog * w;
						memcpy(v->eye, p, sizeof(v->eye));

						/* the normal for per-pixel lighting, interpolated across the original triangle */
						{
							float nl;

							for (r = 0; r < 3; r++)
							{
								v->en[r] = N1[r] * u + N2[r] * w2 + N3[r] * w;
							}

							nl = sqrtf(v->en[0] * v->en[0] + v->en[1] * v->en[1] + v->en[2] * v->en[2]);

							if (nl > 0)
							{
								v->en[0] /= nl;
								v->en[1] /= nl;
								v->en[2] /= nl;
							}
						}
					}
				}
			}
		}
	}

	*n = o;

	if (r_om_tessdebug && r_om_tessdebug->value)
	{
		R_Printf(PRINT_ALL, "OMTESS level %d: %d -> %d triangles, first corner eye %.1f %.1f %.1f n %.2f %.2f %.2f\n", L, nt,
			o / 3, in[0].eye[0], in[0].eye[1], in[0].eye[2], in[0].en[0], in[0].en[1], in[0].en[2]);
	}

	return E.tessbuf;
}

/* r_om_coronas: the painted halos of lamps (Ghoul textures "glow*", marked by the Ghoul system). With 0 they are
   drawn into the bloom source only: the bloom makes the halo around the lamp instead of the flat sprite */
#define GLOW_MAX 64
static GLuint glowtex[GLOW_MAX];
static int numglow;
static cvar_t *r_om_coronas;

static void
GlowMark(GLuint tex, qboolean on)
{
	int i;

	for (i = 0; i < numglow; i++)
	{
		if (glowtex[i] == tex)
		{
			if (!on)
			{
				glowtex[i] = glowtex[--numglow];
			}

			return;
		}
	}

	if (on && tex && numglow < GLOW_MAX)
	{
		glowtex[numglow++] = tex;
	}
}

static qboolean
IsGlow(GLuint tex)
{
	int i;

	for (i = 0; i < numglow; i++)
	{
		if (glowtex[i] == tex)
		{
			return true;
		}
	}

	return false;
}

/* r_om_tess: the textures of round models (Ghoul/om_round.txt, marked by the Ghoul system); an entity that draws
   one is remembered (gl3_ghoul.c) and drawn curved as a whole from its next frame */
#define ROUND_MAX 256
static GLuint roundtex[ROUND_MAX];
static int numround;
static qboolean sawround;

/* weapon textures (hint param 4). Hands on the view model are a different texture. */
#define WEAPON_MAX 128
static GLuint weapontex[WEAPON_MAX];
static int numweap;

static void
WeaponMark(GLuint tex)
{
	int i;

	for (i = 0; i < numweap; i++)
	{
		if (weapontex[i] == tex)
		{
			return;
		}
	}

	if (tex && numweap < WEAPON_MAX)
	{
		weapontex[numweap++] = tex;
	}
}

static void
WeaponForget(GLuint tex)
{
	int i;

	for (i = 0; i < numweap; i++)
	{
		if (weapontex[i] == tex)
		{
			weapontex[i--] = weapontex[--numweap];
		}
	}
}

static int SurfaceFinish(GLuint t);

static qboolean
IsWeapon(GLuint tex)
{
	int i;

	if (!tex)
	{
		return false;
	}

	for (i = 0; i < numweap; i++)
	{
		if (weapontex[i] == tex)
		{
			return true;
		}
	}

	return false;
}

static void
RoundMark(GLuint tex)
{
	int i;

	for (i = 0; i < numround; i++)
	{
		if (roundtex[i] == tex)
		{
			return;
		}
	}

	if (tex && numround < ROUND_MAX)
	{
		roundtex[numround++] = tex;
	}
}

static qboolean
IsRound(GLuint tex)
{
	int i;

	for (i = 0; i < numround; i++)
	{
		if (roundtex[i] == tex)
		{
			return true;
		}
	}

	return false;
}

/* whether the entity drawn since the last call drew a round model's texture */
qboolean
GL3_GhoulEmu_TakeRound(void)
{
	qboolean r = sawround;

	sawround = false;
	return r;
}

/* the vertex ring of Flush (whole vertices, so a draw can start at any of them) */
#define EMU_RING ((GLsizeiptr)sizeof(emuvtx_t) * 65536)
static GLuint emuringvbo;
static int emuringgen;
static GLsizeiptr emuringoff;

/* The ground blob is a darkening quad on the floor, drawn after the mesh. Ghoul pulls it
   toward the camera with glPolygonOffset(-3, -3). The factor term grows with the quad's
   screen-space depth slope, so a yaw lets that quad pass the depth test across a body
   lying on the floor and the sun's cut of the quad crawls over the legs. Bit 0x40 marks
   every ghoul fragment that is not the blob. The blob draws only where the bit is clear,
   and with a constant 1-unit bias that still wins a coplanar floor. The scene FBO holds
   the stencil (GL_DEPTH24_STENCIL8); gl3config.stencil is only the window. Write mask
   0x80 alone is the view weapon. Shadow() is the only PolygonOffset(-3, -3). */
static void
GhoulDecalStencil(int around)
{
	static qboolean weaponDraw;
	GLint incoming = 0;
	qboolean ground;

	glGetIntegerv(GL_STENCIL_WRITEMASK, &incoming);

	if (around)
	{
		weaponDraw = (incoming == 0x80);
	}

	ground = E.blob || (E.blendon && (E.bsrc == GL_ZERO) && (E.bdst == GL_ONE_MINUS_SRC_ALPHA));

	if (!around)
	{
		if (weaponDraw)
		{
			glEnable(GL_STENCIL_TEST);
			glStencilMask(0x80);
			glStencilFunc(GL_ALWAYS, 0x80, 0x80);
			glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
		}
		else
		{
			glDisable(GL_STENCIL_TEST);
			glStencilMask(0xff);
			glStencilFunc(GL_ALWAYS, 0, 0xff);
			glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
		}

		return;
	}

	glEnable(GL_STENCIL_TEST);

	if (ground)
	{
		/* The mesh wrote bit 0x40. The ground quad is a decal on the floor: it draws
		   only where that bit is clear, so a yaw cannot slide it up a body that is
		   already in the depth buffer. */
		glEnable(GL_STENCIL_TEST);
		glStencilMask(0x00);
		glStencilFuncSeparate(GL_FRONT_AND_BACK, GL_EQUAL, 0, 0x40);
		glStencilOpSeparate(GL_FRONT_AND_BACK, GL_KEEP, GL_KEEP, GL_KEEP);
	}
	else if (weaponDraw)
	{
		glStencilMask(0xc0);
		glStencilFuncSeparate(GL_FRONT_AND_BACK, GL_ALWAYS, 0xc0, 0xc0);
		glStencilOpSeparate(GL_FRONT_AND_BACK, GL_KEEP, GL_KEEP, GL_REPLACE);
	}
	else
	{
		glStencilMask(0x40);
		glStencilFuncSeparate(GL_FRONT_AND_BACK, GL_ALWAYS, 0x40, 0x40);
		glStencilOpSeparate(GL_FRONT_AND_BACK, GL_KEEP, GL_KEEP, GL_REPLACE);
	}
}

/* The ground quad is a decal on its own program, so it cannot leave lighting-off
   uniforms on the lit mesh (that sun band slid across the next model's legs). A
   slope-scaled polygon offset still lets the quad pass the depth test up a body as
   the camera yaws. GhoulDecalStencil rejects every fragment the mesh marked, and a
   constant clip bias (not the slope term) wins a coplanar floor. Early-Z ignores
   polygon offset once the stencil test is on. */
static const char *blob_vs =
	"in vec4 position;\n"
	"in vec4 vertColor;\n"
	"in vec2 texCoord;\n"
	"out vec4 vColor;\n"
	"out vec2 vTex;\n"
	"out vec4 vPos;\n"
	"void main()\n"
	"{\n"
	"	gl_Position = position;\n"
	"	gl_Position.z -= 0.001 * gl_Position.w;\n"
	"	vColor = vertColor;\n"
	"	vTex = texCoord;\n"
	"	vPos = position;\n"
	"}\n";

static const char *blob_fs =
	"uniform sampler2D tex;\n"
	"uniform mat4 omInvPV;\n"
	"uniform int omCsmRepl;\n"
	"uniform int omBeamN;\n"
	"uniform vec4 omBeam[16];\n"
	"in vec4 vColor;\n"
	"in vec2 vTex;\n"
	"in vec4 vPos;\n"
	"out vec4 outColor;\n"
	"float omBeamKeep(vec3 wp)\n"
	"{\n"
	"	float pool = 0.0;\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		if (i >= omBeamN) break;\n"
	"		vec3 q = wp - omBeam[i * 4].xyz;\n"
	"		vec3 ax = omBeam[i * 4 + 1].xyz;\n"
	"		float h = dot(q, ax), hn = h / omBeam[i * 4].w;\n"
	"		if (hn < omBeam[i * 4 + 3].x || hn > 1.3) continue;\n"
	"		float R = max(mix(omBeam[i * 4 + 1].w, omBeam[i * 4 + 2].w, hn), 0.5);\n"
	"		pool = max(pool, (1.0 - smoothstep(0.6, 1.0, length(q - h * ax) / R)) * smoothstep(omBeam[i * 4 + 3].x, omBeam[i * 4 + 3].x + 0.1, hn));\n"
	"	}\n"
	"	return 1.0 - 0.85 * pool;\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	float a = texture(tex, vTex).r * vColor.a;\n"
	"	if (omCsmRepl != 0 || omBeamN > 0)\n"
	"	{\n"
	"		vec4 w = omInvPV * vPos;\n"
	"		vec3 wp = w.xyz / w.w;\n"
	"		if (omCsmRepl != 0) a *= omCsmGhoulShadowKeep(wp);\n"
	"		if (omBeamN > 0) a *= omBeamKeep(wp);\n"
	"	}\n"
	"	if (a <= 0.0) discard;\n"
	"	/* Multiply blend ignores RGB. Black, so a leaked replace or lerp cannot lighten. */\n"
	"	outColor = vec4(0.0, 0.0, 0.0, a);\n"
	"}\n";

static qboolean
BlobProgram(void)
{
	GLuint vs, fs;
	GLint ok = 0;
	char *src;
	const char *csm;
	size_t n;

	if (E.blobprog)
	{
		return true;
	}

	csm = GL3_CSM_Glsl();
	n = strlen(csm) + strlen(blob_fs) + 1;
	src = malloc(n);

	if (!src)
	{
		return false;
	}

	memcpy(src, csm, strlen(csm));
	memcpy(src + strlen(csm), blob_fs, strlen(blob_fs) + 1);
	vs = Compile(GL_VERTEX_SHADER, blob_vs);
	fs = Compile(GL_FRAGMENT_SHADER, src);
	free(src);

	if (!vs || !fs)
	{
		if (vs)
		{
			glDeleteShader(vs);
		}

		if (fs)
		{
			glDeleteShader(fs);
		}

		return false;
	}

	E.blobprog = glCreateProgram();
	glAttachShader(E.blobprog, vs);
	glAttachShader(E.blobprog, fs);
	glBindAttribLocation(E.blobprog, GL3_ATTRIB_POSITION, "position");
	glBindAttribLocation(E.blobprog, GL3_ATTRIB_TEXCOORD, "texCoord");
	glBindAttribLocation(E.blobprog, GL3_ATTRIB_COLOR, "vertColor");
	GL3_Post_BindOutputs(E.blobprog);
	glLinkProgram(E.blobprog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glGetProgramiv(E.blobprog, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(E.blobprog, sizeof(log), NULL, log);
		Com_Printf("Ghoul ground shadow: link failed: %s\n", log);
		glDeleteProgram(E.blobprog);
		E.blobprog = 0;
		return false;
	}

	E.b_tex = glGetUniformLocation(E.blobprog, "tex");
	E.b_invpv = glGetUniformLocation(E.blobprog, "omInvPV");
	E.b_repl = glGetUniformLocation(E.blobprog, "omCsmRepl");
	E.b_beamn = glGetUniformLocation(E.blobprog, "omBeamN");
	E.b_beam = glGetUniformLocation(E.blobprog, "omBeam");
	GL3_UseProgram(E.blobprog);
	GL3_CSM_BindProgram(E.blobprog);

	if (E.b_tex >= 0)
	{
		glUniform1i(E.b_tex, 0);
	}

	{
		GLint rt = glGetUniformLocation(E.blobprog, "omRFTab");

		if (rt >= 0)
		{
			glUniform1i(rt, 17);
		}
	}

	return true;
}

static void
DrawBlob(GLenum mode, GLint first, int n)
{
	int repl, nbeam = 0;
	const float *pools = NULL;

	if ((n <= 0) || !BlobProgram())
	{
		return;
	}

	/* The view weapon is drawn in a depth range of about 0.3. Its ground quad is then in that
	   same range and the depth test puts the quad on the weapon. The floor shadow uses the full range. */
	{
		float span = E.drf - E.drn;

		if ((span > 0.05f) && (span < 0.45f))
		{
			return;
		}
	}

	repl = E.csmrepl ? 1 : 0;

	if (E.casts)
	{
		nbeam = GL3_Beam_Pools(&pools);

		if (nbeam > 4)
		{
			nbeam = 4;
		}
	}

	/* raw glUniform on this program only: USame is keyed by location and belongs to the lit program */
	GL3_UseProgram(E.blobprog);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, E.boundtex);
	gl3state.currenttexture = E.boundtex;

	if (E.b_repl >= 0)
	{
		glUniform1i(E.b_repl, repl);
	}

	if (E.b_beamn >= 0)
	{
		glUniform1i(E.b_beamn, nbeam);
	}

	if ((nbeam > 0) && pools && (E.b_beam >= 0))
	{
		glUniform4fv(E.b_beam, nbeam * 4, pools);
	}

	if ((repl || nbeam) && (E.b_invpv >= 0))
	{
		glUniformMatrix4fv(E.b_invpv, 1, GL_FALSE, GL3_CSM_InvPV());
	}

	/* Shadow() asked for this blend. Set it again on this program so a white source cannot
	   lerp the scene lighter. Only attachment 0 is the scene colour: the fragment wrapper
	   would also write the shadow alpha into the emissive, material and fx-light targets. */
	glEnable(GL_BLEND);
	glBlendEquation(GL_FUNC_ADD);
	glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
	glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glColorMaski(1, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	glColorMaski(2, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	glColorMaski(3, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
	/* Reject the mesh (bit 0x40). The constant clip bias, not PolygonOffset's slope,
	   is what lands the quad on the floor while this test is enabled. */
	GhoulDecalStencil(1);
	++gl3_num3Ddraws;
	glDrawArrays(mode, first, n);
	GhoulDecalStencil(0);
	glColorMaski(1, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glColorMaski(2, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glColorMaski(3, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

/* PN patches interpolate every corner, including the spikes of the low-poly cage.
   Relax only along the normal, using the shorter edges to set the scale. Require
   a reverse edge for every outgoing edge: never pull a cuff away from a hand or
   move a material boundary. UV twins share a position, not their UVs. */
static void
CurveCorners(emuvtx_t *v, int n, float strength)
{
	enum { MAX_CORNERS = 3072, BUCKETS = 1024 };
	static int head[BUCKETS], next[MAX_CORNERS];
	static vec3_t shift[MAX_CORNERS];
	static byte seen[MAX_CORNERS];
	int i;

	if (n > MAX_CORNERS || n < 12)
	{
		return;
	}

	memset(seen, 0, n);
	memset(shift, 0, n * sizeof(*shift));
	memset(head, -1, sizeof(head));
	for (i = 0; i < n; ++i)
	{
		uint32_t bits[3], h;
		memcpy(bits, v[i].eye, sizeof(bits));
		h = (bits[0] * 31u + bits[1]) * 31u + bits[2];
		h = ((h ^ (h >> 16)) * 2654435761u) >> 22;
		next[i] = head[h];
		head[h] = i;
	}

	for (i = n - 1; i >= 0; --i)
	{
		int j, k, count = 0, ring[24];
		float sum = 0, weight = 0, limit = 0.36f, smooth = 1.0f;
		unsigned matched = 0;
		vec3_t normal = {0};

		if (seen[i]) continue;
		for (j = i; j >= 0; j = next[j])
		{
			if (!memcmp(v[i].eye, v[j].eye, sizeof(vec3_t)))
			{
				if (count == 24) return;
				seen[j] = 1;
				ring[count++] = j;
			}
		}
		if (count < 3) continue;
		for (j = 0; j < count; j++)
		{
			int a = ring[j], b = a % 3 == 2 ? a - 2 : a + 1;
			vec3_t d;
			float len;
			float agreement = DotProduct(v[i].en, v[a].en);
			smooth = Q_min(smooth, (agreement - 0.65f) * 4.0f);
			for (k = 0; k < count; k++)
			{
				int c = ring[k], back = c % 3 == 0 ? c + 2 : c - 1;
				if (!(matched & (1u << k)) && !memcmp(v[b].eye, v[back].eye, sizeof(vec3_t)))
				{
					matched |= 1u << k;
					break;
				}
			}
			if (k == count) break;
			VectorSubtract(v[b].eye, v[a].eye, d);
			len = VectorNormalize(d);
			if (len < 0.01f) break;
			limit = Q_min(limit, len * 0.13f);
			sum += DotProduct(d, v[a].en);
			weight += 1.0f / len;
			VectorAdd(normal, v[a].en, normal);
		}
		if (j == count && smooth > 0 && VectorNormalize(normal) > 0.01f)
		{
			float s = strength * smooth * Q_clamp(0.21f * sum / weight, -limit, limit);
			for (j = 0; j < count; j++) VectorScale(normal, s, shift[ring[j]]);
		}
	}
	for (i = 0; i < n; i++) VectorAdd(v[i].eye, shift[i], v[i].eye);
}

static void
Flush(void)
{
	GLint first = 0; /* first vertex of this primitive in the vertex ring */
	GLenum mode = GL_TRIANGLES;
	emuvtx_t *out, *flat;
	int n = 0, nflat, i, count = E.numverts, gputess = 0;
	qboolean halo;

	if (!count || !CreateObjects())
	{
		return;
	}

	/* every primitive becomes at most 3 * count vertices */
	if (E.maxtris < 3 * count)
	{
		emuvtx_t *p = realloc(E.tris, 3 * count * sizeof(*p));

		if (!p)
		{
			return;
		}

		E.tris = p;
		E.maxtris = 3 * count;
	}

	out = E.tris;
	CylClear();

	switch (E.prim)
	{
		case GL_POINTS:
			mode = GL_POINTS;
			memcpy(out, E.verts, count * sizeof(*out));
			n = count;
			break;
		case GL_LINES:
			mode = GL_LINES;
			n = count & ~1;
			memcpy(out, E.verts, n * sizeof(*out));
			break;
		case GL_LINE_STRIP:
		case GL_LINE_LOOP:
			mode = GL_LINES;

			for (i = 0; i + 1 < count; i++)
			{
				out[n++] = E.verts[i];
				out[n++] = E.verts[i + 1];
			}

			if ((E.prim == GL_LINE_LOOP) && (count > 2))
			{
				out[n++] = E.verts[count - 1];
				out[n++] = E.verts[0];
			}

			break;
		case GL_TRIANGLES:
			for (i = 0; i + 2 < count; i += 3)
			{
				AddTri(out, &n, i, i + 1, i + 2, i + 2);
			}

			break;
		case GL_TRIANGLE_STRIP:
			for (i = 0; i + 2 < count; i++)
			{
				if (i & 1)
				{
					AddTri(out, &n, i + 1, i, i + 2, i + 2);
				}
				else
				{
					AddTri(out, &n, i, i + 1, i + 2, i + 2);
				}
			}

			break;
		case GL_TRIANGLE_FAN:
			for (i = 1; i + 1 < count; i++)
			{
				AddTri(out, &n, 0, i, i + 1, i + 1);
			}

			break;
		case GHL_GL_QUADS:
			for (i = 0; i + 3 < count; i += 4)
			{
				AddTri(out, &n, i, i + 1, i + 2, i + 3);
				AddTri(out, &n, i, i + 2, i + 3, i + 3);
			}

			break;
		case GHL_GL_QUAD_STRIP:
			for (i = 0; i + 3 < count; i += 2)
			{
				AddTri(out, &n, i, i + 1, i + 3, i + 3);
				AddTri(out, &n, i, i + 3, i + 2, i + 3);
			}

			break;
		case GHL_GL_POLYGON:
			for (i = 1; i + 1 < count; i++)
			{
				AddTri(out, &n, 0, i, i + 1, 0);
			}

			break;
		default:
			break;
	}

	if (!n)
	{
		return;
	}

	sawround |= E.texture2d && IsRound(E.boundtex);

	/* Same mesh, same class, this frame. The name mark can miss one copy (the texture id table, or the
	   mark is a frame late). The normal ring does not: two barrels share it, a crate does not. */
	{
		int named = E.texture2d && IsRound(E.boundtex);
		int shaped = 0;

		if ((mode == GL_TRIANGLES) && (E.proplevel > 1) && (n >= 12) && (n <= 768))
		{
			static float tmp[768 * 3];
			int i;

			for (i = 0; i < n; i++)
			{
				tmp[i * 3] = out[i].en[0];
				tmp[i * 3 + 1] = out[i].en[1];
				tmp[i * 3 + 2] = out[i].en[2];
			}

			shaped = OM_TessClass(NULL, NULL, 0, tmp, n);
		}

		/* Name only. The normal ring also matches a coat, and curving that face
		   lifts it off the body. */
		if (named && (E.proplevel > 1))
		{
			E.tess = E.proplevel;
			E.tessk = E.propk;
		}

		/* Split normals give a face nothing to curve. Neighbours within about 75 degrees share a normal
		   (a pentagon's sides meet at 72). The lid stays on its own normal. */
		if ((mode == GL_TRIANGLES) && (E.tess > 1) && (named || shaped) && (n <= 3072))
		{
			static float sm[3072][3], raw[3072][3];
			int a, b;

			for (a = 0; a < n; a++)
			{
				VectorCopy(out[a].en, raw[a]);
				VectorClear(sm[a]);
			}

			for (a = 0; a < n; a++)
			{
				for (b = 0; b < n; b++)
				{
					float d;

					if ((fabsf(out[a].eye[0] - out[b].eye[0]) >= 0.01f) || (fabsf(out[a].eye[1] - out[b].eye[1]) >= 0.01f) ||
						(fabsf(out[a].eye[2] - out[b].eye[2]) >= 0.01f))
					{
						continue;
					}

					d = raw[a][0] * raw[b][0] + raw[a][1] * raw[b][1] + raw[a][2] * raw[b][2];

					if ((a != b) && (d < 0.25f))
					{
						continue;
					}

					VectorAdd(sm[a], raw[b], sm[a]);
				}
			}

			for (a = 0; a < n; a++)
			{
				if (VectorNormalize(sm[a]) > 0.01f)
				{
					VectorCopy(sm[a], out[a].en);
				}
			}

			if (named)
			{
				CylFit(out, n);
			}
		}
	}

	/* the shadow passes take the triangles as modelled: curved silhouettes are lost in a shadow map's texels,
	   the tessellated ones cost the cube and cascade passes many times over */
	flat = out;
	nflat = n;

	/* GFX-modern tessellation of the entity being drawn: every pass over its surfaces gets the same curved
	   triangles (a decal or glass pass drawn over a tessellated body must not z-fight with it), but not the
	   ground shadow quad nor a painted light cone */
	if ((mode == GL_TRIANGLES) && (E.tess > 1) && !E.blob &&
		!(E.blendon && (E.bsrc == GL_ZERO) && (E.bdst == GL_ONE_MINUS_SRC_ALPHA)) && !GL3_Beam_IsBeam(E.boundtex))
	{
		if (E.curve > 0 && !IsWeapon(E.boundtex))
		{
			CurveCorners(out, n, E.curve);
		}
#ifndef YQ2_GL3_GLES3
		/* on the GPU (the vertex shader): only the original triangles are uploaded (r_om_tess_cpu 1: the CPU
		   path, a test aid for comparing) */
		static cvar_t *r_om_tess_cpu;

		if (!r_om_tess_cpu)
		{
			r_om_tess_cpu = ri.Cvar_Get("r_om_tess_cpu", "0", 0);
		}

		if (E.tbotex && (E.u_tessL != -1) && !r_om_tess_cpu->value)
		{
			gputess = E.tess;
		}
		else
#endif
		{
			out = Tessellate(out, &n);
		}
	}

	/* a painted light cone in a mirror image: the beam pass draws the real one only (no second beam) */
	{
		extern qboolean gl3_ghoul_mirror;

		if (gl3_ghoul_mirror && GL3_Beam_IsBeam(E.boundtex))
		{
			return;
		}
	}

	/* GFX-modern light beams: a painted light cone is taken over by the volumetric beam pass */
	if ((mode == GL_TRIANGLES) && GL3_Beam_IsBeam(E.boundtex) &&
		GL3_Beam_Capture(out[0].pos, out[0].st, n, sizeof(emuvtx_t) / sizeof(float), E.boundtex))
	{
		return;
	}

	/* r_om_coronas 0: a lamp's painted halo only feeds the bloom (nothing at all without bloom) */
	if (!r_om_coronas)
	{
		r_om_coronas = ri.Cvar_Get("r_om_coronas", "0", CVAR_ARCHIVE);
	}

	halo = !r_om_coronas->value && IsGlow(E.boundtex);

#ifdef YQ2_GL3_GLES3
	if (halo)
	{
		return;
	}
#else
	if (halo && !gl3post.bloom)
	{
		return;
	}
#endif

	GL3_UseProgram(E.prog);
	first = 0;
#ifndef YQ2_GL3_GLES3
	if (gputess)
	{
		/* the corners into the texture buffer, the draw without attributes: 3 L^2 vertices per triangle */
		glBindBuffer(GL_TEXTURE_BUFFER, E.tbo);
		glBufferData(GL_TEXTURE_BUFFER, n * sizeof(emuvtx_t), out, GL_STREAM_DRAW);
		glBindBuffer(GL_TEXTURE_BUFFER, 0);
		GL3_SelectTMU(GL_TEXTURE0 + EMU_TBO_UNIT);
		glBindTexture(GL_TEXTURE_BUFFER, E.tbotex);
		GL3_BindVAO(E.tessvao);

		if (E.tesstabL != gputess)
		{
			int tab[48 * 2], i, j, k = 0;

			memset(tab, 0, sizeof(tab));
			/* the same sub-triangles and winding as Tessellate */
			for (i = 0; i < gputess; i++)
			{
				for (j = 0; i + j < gputess; j++)
				{
					int tri[2][3][2] = {{{i, j}, {i + 1, j}, {i, j + 1}}, {{i + 1, j}, {i + 1, j + 1}, {i, j + 1}}};
					int q, m, nq = (i + j < gputess - 1) ? 2 : 1;

					for (q = 0; q < nq; q++)
					{
						for (m = 0; m < 3; m++, k++)
						{
							tab[k * 2] = tri[q][m][0];
							tab[k * 2 + 1] = tri[q][m][1];
						}
					}
				}
			}

			glUniform2iv(E.u_tessTab, 48, tab);
			E.tesstabL = gputess;
		}

		U1i(E.u_tessL, gputess);
		U1f(E.u_tessK, E.tessk);
		if (E.u_tessCap >= 0)
		{
			U1f(E.u_tessCap, E.pncap);
		}
		if (E.u_cyl0 >= 0)
		{
			U4f(E.u_cyl0, E.cyl0[0], E.cyl0[1], E.cyl0[2], E.cyl0[3]);
			U4f(E.u_cyl1, E.cyl1[0], E.cyl1[1], E.cyl1[2], E.cyl1[3]);
			U1fv(E.u_cylr, 16, E.cylr);
		}
		UM4(E.u_tessProj, E.proj[E.projdepth]);
		n = (n / 3) * gputess * gputess * 3;
	}
	else
#endif
	{
		if (E.u_tessL != -1)
		{
			U1i(E.u_tessL, 0);
		}

		GL3_BindVAO(E.vao);
		GL3_BindVBO(E.vbo);
		/* a ring of vertices in one big buffer: each primitive is appended unsynchronised and drawn from its first
		   vertex; the store is orphaned once per lap (before: glBufferData per glBegin/glEnd primitive, hundreds
		   to thousands of re-specifications of one buffer a frame) */
		{
			GLsizeiptr bytes = (GLsizeiptr)n * (GLsizeiptr)sizeof(emuvtx_t);
			void *p = NULL;

			if ((emuringvbo != E.vbo) || (emuringgen != gl3_contextgen) || (bytes > EMU_RING / 4))
			{
				emuringvbo = E.vbo;
				emuringgen = gl3_contextgen;
				emuringoff = EMU_RING; /* allocate below */
			}

			if ((bytes > EMU_RING / 4) || !GL3_RingsOn())
			{
				/* a huge primitive: its own store, the ring starts again next time */
				glBufferData(GL_ARRAY_BUFFER, bytes, out, GL_STREAM_DRAW);
				++gl3_numBufferVtxData;
				emuringvbo = 0;
			}
			else
			{
				if (emuringoff + bytes > EMU_RING)
				{
					glBufferData(GL_ARRAY_BUFFER, EMU_RING, NULL, GL_STREAM_DRAW);
					emuringoff = 0;
				}

				p = glMapBufferRange(GL_ARRAY_BUFFER, emuringoff, bytes,
					GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);

				if (p)
				{
					memcpy(p, out, bytes);
					glUnmapBuffer(GL_ARRAY_BUFFER);
				}
				else
				{
					glBufferSubData(GL_ARRAY_BUFFER, emuringoff, bytes, out);
				}

				first = (GLint)(emuringoff / (GLsizeiptr)sizeof(emuvtx_t));
				emuringoff += bytes;
			}
		}
	}

	/* decal program: do not fall through into the lit mesh's uniform uploads */
	if (E.blob)
	{
		DrawBlob(mode, first, n);
		return;
	}

	GL3_SelectTMU(GL_TEXTURE0);

	if (TexEnvIndex())
	{
		glBindTexture(GL_TEXTURE_2D, E.boundtex);
		gl3state.currenttexture = E.boundtex;
	}

	U1i(E.u_tex, 0);
	U1i(E.u_texenv, TexEnvIndex());
	U1i(E.u_texswz, TexSwizzle(E.boundtex));
	U1i(E.u_alphafunc, E.alphatest ? AlphaFuncIndex(E.alphafunc) : 7);
	U1f(E.u_alpharef, Clamp01(E.alpharef));
	U1i(E.u_fog, E.fog ? 1 : 0);
	U4f(E.u_fogcolor, E.fogcolor[0], E.fogcolor[1], E.fogcolor[2], E.fogcolor[3]);
	U1i(E.u_rf, E.rfon ? ((E.blendon && (E.bdst == GL_ONE)) ? 2 : 1) : 0);

	/* GFX-modern bloom: Ghoul self-illumination / additive materials as drawn (SPEC-AMEND-016 R16.7),
	   RF_FULLBRIGHT / RF_GLOW entities; multiplying blends keep what is behind */
	{
		float emis[4], glow = 0.0f;

		if (gl3post.bloom)
		{
			if (E.bloomsource >= GL3_Post_GhoulMin())
			{
				glow = Q_min(E.bloomsource, 1.0f);
			}

			glow = Q_max(glow, E.entityglow);

			if (halo)
			{
				glow = 0.8f;
			}
		}

		GL3_Post_EmisForBlend(E.bsrc, E.bdst, E.blendon, glow, emis);

		/* an additive pass that is no light source (a specular pass) adds nothing to the glow */
		if (E.blendon && (E.bdst == GL_ONE) && (glow <= 0.0f))
		{
			emis[0] = emis[1] = emis[2] = 0.0f;
			emis[3] = 2.0f;
		}

		/* B2: additive lights sum in the linear target. A specular add is not one of them.
		   Multiplying blends copy their colour so the same blend darkens the stored light. Sent every flush. */
		{
			float feed[4];
			qboolean light, modulate;

			light = !halo && E.blendon && (E.bdst == GL_ONE) &&
				((E.bsrc == GL_ONE) || (E.bsrc == GL_SRC_ALPHA)) &&
				(!E.lighting || (glow > 0.0f) || (E.entityglow > 0.0f));
			modulate = E.blendon && !light && !halo &&
				((E.bsrc == GL_DST_COLOR) ||
				 ((E.bsrc == GL_ZERO) &&
				  ((E.bdst == GL_SRC_COLOR) || (E.bdst == GL_ONE_MINUS_SRC_COLOR))));
			GL3_FxLight_Feed(feed, light, modulate);
			U4fv(E.u_fxlight, 1, feed);
		}

		U4fv(E.u_emis, 1, emis);
	}

	/* GFX-modern r_om_fxsoft: soft edges of the additive passes */
	{
		qboolean on = E.softadd && E.blendon && (E.bdst == GL_ONE);
		{
			static cvar_t *dbg;
			static int printed;

			if (!dbg)
			{
				dbg = ri.Cvar_Get("r_om_fxsoft_debug", "0", 0);
			}

			/* test aid: the blend and normal of the first blended passes after it is set */
			if (dbg->value && E.blendon && (printed < 60))
			{
				printed++;
				R_Printf(PRINT_ALL, "FXSOFT blend 0x%x 0x%x normal %.2f %.2f %.2f lighting %d tex %u\n", E.bsrc, E.bdst,
					E.normal[0], E.normal[1], E.normal[2], E.lighting, E.boundtex);
			}
		}
		qboolean depth = on && GL3_Post_DepthReady();
		static GLuint lastprog;
		static int laston = -1;

		if ((lastprog != E.prog) || (laston != (on ? (depth ? 2 : 1) : 0)) || depth)
		{
			lastprog = E.prog;
			laston = on ? (depth ? 2 : 1) : 0;
			glUniform4f(GL3_UniformLoc(E.prog, "omSoftAdd"), on ? 1.0f : 0.0f, depth ? 1.0f : 0.0f, 16.0f, 0.0f);

			if (depth)
			{
				glUniform1i(GL3_UniformLoc(E.prog, "omSoftAddDepth"), 7);
				GL3_Post_SoftUniforms(GL3_UniformLoc(E.prog, "omSoftAddP"), GL3_UniformLoc(E.prog, "omSoftAddV"), 0);
			}
		}
	}

	/* GFX-modern sun shadows: the ground shadow pass (blend 0, 1 - src alpha, ghoul_draw) gives way to the
	   sun shadow where the ground is in the sun; opaque depth-writing triangles are casters */
	{
		qboolean ground = E.blob || (E.blendon && (E.bsrc == GL_ZERO) && (E.bdst == GL_ONE_MINUS_SRC_ALPHA));
		int repl = (E.csmrepl && ground) ? 1 : 0, nbeam = 0;

		/* light beams: inside a lamp's pool the lamp's shadow of the character replaces this one */
		if (E.casts && ground)
		{
			const float *pools;

			nbeam = GL3_Beam_Pools(&pools);

			if (nbeam > 0)
			{
				U4fv(E.u_beam, nbeam * 4, pools);
			}
		}

		U1i(E.u_csmrepl, repl);
		U1i(E.u_beamn, nbeam);

		if (repl || nbeam || E.rfon)
		{
			UM4(E.u_invpv, GL3_CSM_InvPV());
		}

		if (E.csmcapture && (mode == GL_TRIANGLES) && E.depthmask && !E.blendon && !E.alphatest)
		{
			GL3_CSM_AddCasterTris(flat[0].pos, nflat, sizeof(emuvtx_t) / sizeof(float));
		}

		if (E.casts && (mode == GL_TRIANGLES) && E.depthmask && !E.blendon && !E.alphatest)
		{
			GL3_Beam_AddCasterTris(flat[0].pos, nflat, sizeof(emuvtx_t) / sizeof(float));
		}
	}

	/* GFX-modern per-pixel lighting: this primitive's light and material state for omLit() */
	{
		static cvar_t *r_om_pbr_models;
		static cvar_t *upholstery, *cloth, *finishPreset, *folds, *clothSoft;
		int ppl;

		if (!r_om_pbr_models)
		{
			r_om_pbr_models = ri.Cvar_Get("r_om_pbr_models", "1", CVAR_ARCHIVE);
			upholstery = ri.Cvar_Get("r_om_upholstery", "1", CVAR_ARCHIVE);
			cloth = ri.Cvar_Get("r_om_cloth", "1", CVAR_ARCHIVE);
			folds = ri.Cvar_Get("r_om_cloth_folds", "1", CVAR_ARCHIVE);
			clothSoft = ri.Cvar_Get("r_om_cloth_soft", "1", CVAR_ARCHIVE);
			finishPreset = ri.Cvar_Get("r_om_preset", "1", CVAR_ARCHIVE);
		}

		ppl = (E.lighting && E.ppl && !E.blob) ? ((r_om_pbr_models->value > 0) ? 2 : 1) : 0;
		glUniform1f(E.u_pbrk, Q_clamp(r_om_pbr_models->value, 0.0f, 4.0f));
		{
			static cvar_t *r_om_sss;

			if (!r_om_sss)
			{
				r_om_sss = ri.Cvar_Get("r_om_sss", "1", CVAR_ARCHIVE);
			}

			glUniform1f(E.u_sssk, Q_clamp(r_om_sss->value, 0.0f, 3.0f));
		}
		{
			static cvar_t *r_om_pbr_sun;

			if (!r_om_pbr_sun)
			{
				r_om_pbr_sun = ri.Cvar_Get("r_om_pbr_sun", "0.8", CVAR_ARCHIVE);
			}

			glUniform1f(E.u_sunk, GL3_CSM_Active() ? Q_clamp(r_om_pbr_sun->value, 0.0f, 4.0f) : 0.0f);
		}
		{
			static cvar_t *r_om_pbr_shadows;

			if (!r_om_pbr_shadows)
			{
				r_om_pbr_shadows = ri.Cvar_Get("r_om_pbr_shadows", "1", CVAR_ARCHIVE);
			}

			/* not into the shadow cubes themselves (a caster pass) */
			glUniform1f(E.u_lsk, GL3_LShadow_Capturing() ? 0.0f : Q_clamp(r_om_pbr_shadows->value, 0.0f, 1.0f));
		}

		U1i(E.u_ppl, ppl);
		glUniform1f(E.u_shard, E.shard ? 1.0f : 0.0f);
		/* 1: the gleam of a weapon texture. 2: its colour, added on top of the spec map. */
		{
			int weap = 0;

			if (IsWeapon(E.boundtex))
			{
				weap = (E.blendon && (E.bsrc == GL_ONE) && (E.bdst == GL_ONE)) ? 2 : 1;
			}

			U1i(E.u_weap, weap);
			int finish = 0;
#ifndef YQ2_GL3_GLES3
			if (!weap && ppl == 2 && E.texture2d && !E.shard && !E.blendon && finishPreset->value == 3)
			{
				int tag = SurfaceFinish(E.boundtex);
				if ((tag == 1 && upholstery->value > 0) || (tag == 2 && cloth->value > 0))
					finish = tag;
				if ((tag == 2 || tag == 3) && cloth->value > 0 && folds->value > 0)
					finish = tag + 1; /* 3: torso, 4: sleeve plus hands */
			}
#endif
			U1i(E.u_finish, finish);
			U1i(E.u_clothSoft, finish >= 3 && clothSoft->value > 0);
		}

		if (ppl)
		{
			float L[NUM_LIGHTS * 6 * 4], M[6 * 4];
			int i;

			for (i = 0; i < NUM_LIGHTS; i++)
			{
				const emulight_t *l = &E.light[i];
				float *q = L + i * 24;

				memcpy(q, l->position, 4 * sizeof(float));
				memcpy(q + 4, l->ambient, 3 * sizeof(float));
				q[7] = l->on ? 1.0f : 0.0f;
				memcpy(q + 8, l->diffuse, 4 * sizeof(float));
				memcpy(q + 12, l->specular, 4 * sizeof(float));
				memcpy(q + 16, l->spotdir, 3 * sizeof(float));
				q[19] = (l->spotcut == 180) ? -2.0f : cosf(l->spotcut * (float)M_PI / 180.0f);
				memcpy(q + 20, l->k, 3 * sizeof(float));
				q[23] = l->spotexp;
			}

			memcpy(M, E.mat.ambient, 4 * sizeof(float));
			memcpy(M + 4, E.mat.diffuse, 4 * sizeof(float));
			memcpy(M + 8, E.mat.specular, 4 * sizeof(float));
			memcpy(M + 12, E.mat.emission, 4 * sizeof(float));
			M[16] = E.mat.shininess;
			M[17] = E.colormaterial ? 1.0f : 0.0f;
			M[18] = E.localviewer ? 1.0f : 0.0f;
			M[19] = 0;
			memcpy(M + 20, E.lmambient, 4 * sizeof(float));
			U4fv(E.u_pplL, NUM_LIGHTS * 6, L);
			U4fv(E.u_pplM, 6, M);
			U1i(E.u_ambon, E.ambon ? 1 : 0);

			if (E.ambon)
			{
				U3fv(E.u_amb, 6, E.amb);
				UM3(E.u_e2w, E.e2w);
			}
			else if (ppl == 2)
			{
				float e2w[9];
				int i, j;

				for (j = 0; j < 3; j++)
				{
					for (i = 0; i < 3; i++)
					{
						e2w[j * 3 + i] = gl3state.viewMat3D.Elements[i][j];
					}
				}

				UM3(E.u_e2w, e2w);
			}

#ifndef YQ2_GL3_GLES3
			if (ppl == 2)
			{
				static int probeframe = -1;
				static GLuint probeprog;

				if ((probeframe != gl3_framecount) || (probeprog != E.prog))
				{
					probeframe = gl3_framecount;
					probeprog = E.prog;
					GL3_Probes_Uniforms(E.prog);
				}
			}
#endif
		}
	}

#ifndef YQ2_GL3_GLES3
	if (halo)
	{
		/* the bloom source only: not the scene colour, not the material, not the linear light */
		glColorMaski(0, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		glColorMaski(2, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		if (GL3_FxLight_Attached())
		{
			glColorMaski(3, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		}
		++gl3_num3Ddraws;
		glDrawArrays(mode, first, n);
		glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		if (GL3_FxLight_Attached())
		{
			glColorMaski(3, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		}
		GL3_Post_MaterialWrites(true); /* restores mask 2 */
		return;
	}
#endif

	/* GFX-modern r_om_a2c: an opaque alpha-tested primitive (greater / greater-or-equal) in a multisampled target
	   resolves its edge as sample coverage, as the world faces do (gl3_main.c) */
	{
		static cvar_t *r_om_a2c;
		int a2c = 0;

		if (!r_om_a2c)
		{
			r_om_a2c = ri.Cvar_Get("r_om_a2c", "1", CVAR_ARCHIVE);
		}

		if (E.alphatest && !E.blendon && r_om_a2c->value)
		{
			int f = AlphaFuncIndex(E.alphafunc);
			if (f == 4 || f == 6)
			{
				a2c = (gl3_drawsamples > 0); /* gl3_post.c: no driver query per primitive */
			}
		}

		U1i(E.u_a2c, a2c);

		if (a2c)
		{
			glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
#ifndef YQ2_GL3_GLES3
			glEnable(GL_SAMPLE_ALPHA_TO_ONE); /* not in GLES */
#endif
			GhoulDecalStencil(1);
			++gl3_num3Ddraws;
			glDrawArrays(mode, first, n);
			GhoulDecalStencil(0);
			glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
#ifndef YQ2_GL3_GLES3
			glDisable(GL_SAMPLE_ALPHA_TO_ONE);
#endif
			return;
		}
	}

	GhoulDecalStencil(1);
	++gl3_num3Ddraws;
	glDrawArrays(mode, first, n);
	GhoulDecalStencil(0);
}

/* ------------------------------------------------------------------
 * the 52 entries
 * ------------------------------------------------------------------ */

static qboolean
EmulatedCap(GLenum cap, qboolean on, qboolean set, qboolean *result)
{
	qboolean *flag = NULL;

	switch (cap)
	{
		case GHL_GL_ALPHA_TEST:
			flag = &E.alphatest;
			break;
		case GHL_GL_FOG:
			flag = &E.fog;
			break;
		case GHL_GL_LIGHTING:
			flag = &E.lighting;
			break;
		case GL_TEXTURE_2D:
			flag = &E.texture2d;
			break;
		case GHL_GL_TEXTURE_GEN_S:
			flag = &E.gens;
			break;
		case GHL_GL_TEXTURE_GEN_T:
			flag = &E.gent;
			break;
		case GHL_GL_NORMALIZE:
			flag = &E.normalize;
			break;
		case 0x803A: /* GL_RESCALE_NORMAL */
			flag = &E.rescale;
			break;
		case GHL_GL_COLOR_MATERIAL:
			flag = &E.colormaterial;
			break;
		default:
			if ((cap >= GHL_GL_LIGHT0) && (cap < GHL_GL_LIGHT0 + NUM_LIGHTS))
			{
				flag = &E.light[cap - GHL_GL_LIGHT0].on;
				E.lcdirty = true;
				break;
			}

			/* other fixed-function capabilities have no effect here */
			if ((cap == 0x0B10) || (cap == 0x0B20) || (cap == 0x0B41) || (cap == 0x0C62) || (cap == 0x0C63) ||
				(cap == 0x0BF1) || (cap == 0x0BF2) || ((cap >= 0x3000) && (cap < 0x3006)) ||
				(cap == 0x0DE0) || (cap == 0x0B42) || (cap == 0x0B24) || (cap == 0x0B60 + 1))
			{
				if (result)
				{
					*result = false;
				}

				return true;
			}

			return false;
	}

	if (set)
	{
		*flag = on;
	}

	if (result)
	{
		*result = *flag;
	}

	return true;
}

static void GHLAPI
Emu_Enable(GLenum cap)
{
	if (cap == GL_BLEND)
	{
		E.blendon = true;
	}

	if (!EmulatedCap(cap, true, true, NULL))
	{
		glEnable(cap);
	}
}

static void ShadowRestore(void);

static void GHLAPI
Emu_Disable(GLenum cap)
{
	if (cap == GL_BLEND)
	{
		E.blendon = false;
	}

	if (cap == GL_POLYGON_OFFSET_FILL)
	{
		E.blob = false;

		if (E.shadowing)
		{
			ShadowRestore();
		}
	}

	if (!EmulatedCap(cap, false, true, NULL))
	{
		glDisable(cap);
	}
}

static GLboolean GHLAPI
Emu_IsEnabled(GLenum cap)
{
	qboolean r = false;

	if (EmulatedCap(cap, false, false, &r))
	{
		return r ? GL_TRUE : GL_FALSE;
	}

	return glIsEnabled(cap);
}

static void GHLAPI
Emu_AlphaFunc(GLenum func, GLfloat ref)
{
	E.alphafunc = func;
	E.alpharef = ref;
}

static void GHLAPI
Emu_Begin(GLenum mode)
{
	static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

	E.inbegin = true;
	E.texident = !memcmp(E.tex[E.texdepth], ident, sizeof(ident));
	E.prim = mode;
	E.numverts = 0;
	E.lcdirty = true;
}

static void GHLAPI
Emu_End(void)
{
	if (E.inbegin)
	{
		Flush();
	}

	E.inbegin = false;
	E.numverts = 0;
	E.bloomsource = 0.0f; /* it applies to one primitive */
}

static void GHLAPI
Emu_BindTexture(GLenum target, GLuint texture)
{
	extern gl3image_t *draw_chars;

	if (target != GL_TEXTURE_2D)
	{
		glBindTexture(target, texture);
		return;
	}

	/* the renderer's binding cache: gl_nobind applies to models too (SPEC-411) */
	if (gl_nobind->value && draw_chars)
	{
		texture = draw_chars->texnum;
	}

	E.boundtex = texture;
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, texture);
	gl3state.currenttexture = texture;
}

/* Shadow() is the only BlendFunc(ZERO, ONE_MINUS_SRC_ALPHA). Its draws rebind the
   program, the vertex array and texture unit 0 to the 64x64 mask. Put the caller's
   bindings back when the section ends, or the next lit mesh samples that mask. */
static void
ShadowSave(void)
{
	if (E.shadowing)
	{
		return;
	}

	E.sh_prog = gl3state.currentShaderProgram;
	E.sh_vao = gl3state.currentVAO;
	E.sh_vbo = gl3state.currentVBO;
	E.sh_tex = gl3state.currenttexture;
	E.sh_tmu = gl3state.currenttmu ? gl3state.currenttmu : GL_TEXTURE0;
	GL3_SelectTMU(GL_TEXTURE8);
	glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &E.sh_arr8);
	GL3_SelectTMU(E.sh_tmu);
	E.shadowing = true;
}

static void
ShadowRestore(void)
{
	if (!E.shadowing)
	{
		return;
	}

	E.shadowing = false;
	E.blob = false;
	GL3_UseProgram(E.sh_prog);
	GL3_BindVAO(E.sh_vao);
	GL3_BindVBO(E.sh_vbo);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, E.sh_tex);
	gl3state.currenttexture = E.sh_tex;
	GL3_SelectTMU(GL_TEXTURE8);
	glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint)E.sh_arr8);
	GL3_SelectTMU(E.sh_tmu);
	glPolygonOffset(0.0f, 0.0f);
	glDepthMask(GL_TRUE);
	E.depthmask = true;
	glDisable(GL_BLEND);
	E.blendon = false;
	glEnable(GL_CULL_FACE);
	glDisable(GL_POLYGON_OFFSET_FILL);
}

static void GHLAPI
Emu_BlendFunc(GLenum s, GLenum d)
{
	/* Ghoul's ground shadow. Snapshot before the quad rebinds anything. */
	if ((s == GL_ZERO) && (d == GL_ONE_MINUS_SRC_ALPHA))
	{
		ShadowSave();
	}

	E.bsrc = s;
	E.bdst = d;
	glBlendFunc(s, d);
}

static void GHLAPI
Emu_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
	E.color[0] = r;
	E.color[1] = g;
	E.color[2] = b;
	E.color[3] = a;
}

static void GHLAPI
Emu_Color3f(GLfloat r, GLfloat g, GLfloat b)
{
	Emu_Color4f(r, g, b, 1);
}

static void GHLAPI
Emu_Color3fv(const GLfloat *v)
{
	Emu_Color4f(v[0], v[1], v[2], 1);
}

static void GHLAPI
Emu_CullFace(GLenum mode)
{
	glCullFace(mode);
}

static void GHLAPI
Emu_DepthFunc(GLenum f)
{
	E.depthfunc = f;
	glDepthFunc(f);
}

static void GHLAPI
Emu_DepthMask(GLboolean flag)
{
	E.depthmask = (flag != 0);

	if (flag)
	{
		E.blob = false;
	}

	glDepthMask(flag);
}

/* the level-0 image last given to each texture by the Ghoul library (Emu_TexImage2D): the library re-specifies
   some of its textures every frame - on tsr1 ~290 glTexImage2D a second, 33 alpha 64x64 images in rotation -
   so an identical image is skipped and a new image of the same size and format goes through glTexSubImage2D
   instead of reallocating the storage */
typedef struct
{
	unsigned long long hash;
	int w, h, valid;
	GLint ifmt;
	GLenum fmt, type;
	int sw, sh; /* the size of the last level-0 image, whatever its path */
	int finish;
} emutexrec_t;

static emutexrec_t *texrecs;
static unsigned numtexrecs;

static int SurfaceFinish(GLuint t)
{
	return t && t < numtexrecs ? texrecs[t].finish : 0;
}
static unsigned texstat[3]; /* full, sub, skipped (r_om_ghltexlog) */

static emutexrec_t *
TexRec(GLuint t)
{
	if (t >= numtexrecs)
	{
		unsigned n = numtexrecs ? numtexrecs : 1024;
		emutexrec_t *r;

		while (n <= t)
		{
			n *= 2;
		}

		if ((n > (1u << 20)) || !(r = realloc(texrecs, n * sizeof(*r))))
		{
			return NULL;
		}

		memset(r + numtexrecs, 0, (n - numtexrecs) * sizeof(*r));
		texrecs = r;
		numtexrecs = n;
	}

	return &texrecs[t];
}

/* the size of a Ghoul texture's level-0 image (the beam pass reads its painted cones back on GLES) */
qboolean
GL3_Ghoul_TexSize(GLuint t, int *w, int *h)
{
	if ((t >= numtexrecs) || (texrecs[t].sw <= 0) || (texrecs[t].sh <= 0))
	{
		return false;
	}

	*w = texrecs[t].sw;
	*h = texrecs[t].sh;
	return true;
}

static void
TexRecForget(GLuint t)
{
	if (t < numtexrecs)
	{
		texrecs[t].valid = 0;
		texrecs[t].finish = 0;
	}
}

static unsigned long long
HashBytes(const byte *p, size_t n)
{
	unsigned long long h = 1469598103934665603ULL;
	size_t i;

	for (i = 0; i < n; i++)
	{
		h = (h ^ p[i]) * 1099511628211ULL;
	}

	return h;
}

static void GHLAPI
Emu_DeleteTextures(GLsizei n, const GLuint *textures)
{
	GLsizei i;

	for (i = 0; i < n; i++)
	{
		if (textures[i] == gl3state.currenttexture)
		{
			gl3state.currenttexture = 0;
		}

		if (textures[i] == E.boundtex)
		{
			E.boundtex = 0;
		}

		SetTexSwizzle(textures[i], SWZ_RGBA);
		TexRecForget(textures[i]);
		GL3_Beam_ForgetTexture(textures[i]);
		GlowMark(textures[i], false);
		WeaponForget(textures[i]);

		{
			int k;

			for (k = 0; k < numround; k++)
			{
				if (roundtex[k] == textures[i])
				{
					roundtex[k--] = roundtex[--numround];
				}
			}
		}
	}

	glDeleteTextures(n, textures);
}

static void GHLAPI
Emu_FrontFace(GLenum mode)
{
	glFrontFace(mode);
}

static GLenum GHLAPI
Emu_GetError(void)
{
	return glGetError();
}

static void GHLAPI
Emu_GenTextures(GLsizei n, GLuint *textures)
{
	GLsizei i;

	glGenTextures(n, textures);

	for (i = 0; i < n; i++)
	{
		TexRecForget(textures[i]); /* a name freed outside the library (vid_restart) holds no image */
	}
}

static qboolean
GetEmulated(GLenum pname, float *out)
{
	switch (pname)
	{
		case GHL_GL_MODELVIEW_MATRIX:
			memcpy(out, E.mv[E.mvdepth], 16 * sizeof(float));
			return true;
		case GHL_GL_PROJECTION_MATRIX:
			memcpy(out, E.proj[E.projdepth], 16 * sizeof(float));
			return true;
		case GHL_GL_TEXTURE_MATRIX:
			memcpy(out, E.tex[E.texdepth], 16 * sizeof(float));
			return true;
		case GHL_GL_CURRENT_COLOR:
			memcpy(out, E.color, 4 * sizeof(float));
			return true;
		case 0x0BA0: /* GL_MATRIX_MODE */
			out[0] = (float)E.matrixmode;
			return true;
		case 0x0B54: /* GL_SHADE_MODEL */
			out[0] = (float)E.shademodel;
			return true;
		case 0x0BC1: /* GL_ALPHA_TEST_FUNC */
			out[0] = (float)E.alphafunc;
			return true;
		case 0x0BC2: /* GL_ALPHA_TEST_REF */
			out[0] = E.alpharef;
			return true;
		case 0x0D31: /* GL_MAX_LIGHTS */
			out[0] = NUM_LIGHTS;
			return true;
		case 0x0D36: /* GL_MAX_MODELVIEW_STACK_DEPTH */
			out[0] = MV_DEPTH;
			return true;
		case 0x0D38: /* GL_MAX_PROJECTION_STACK_DEPTH */
		case 0x0D39: /* GL_MAX_TEXTURE_STACK_DEPTH */
			out[0] = OTHER_DEPTH;
			return true;
		default:
			return false;
	}
}

static void GHLAPI
Emu_GetFloatv(GLenum pname, GLfloat *params)
{
	if (!GetEmulated(pname, params))
	{
		glGetFloatv(pname, params);
	}
}

static void GHLAPI
Emu_GetIntegerv(GLenum pname, GLint *params)
{
	float f[16];
	int i, n = ((pname == GHL_GL_MODELVIEW_MATRIX) || (pname == GHL_GL_PROJECTION_MATRIX) ||
		(pname == GHL_GL_TEXTURE_MATRIX)) ? 16 : ((pname == GHL_GL_CURRENT_COLOR) ? 4 : 1);

	if (!GetEmulated(pname, f))
	{
		glGetIntegerv(pname, params);
		return;
	}

	for (i = 0; i < n; i++)
	{
		params[i] = (GLint)f[i];
	}
}

static void GHLAPI
Emu_LoadIdentity(void)
{
	MatIdentity(CurrentMatrix());
	MatrixChanged();
}

static void GHLAPI
Emu_LoadMatrixf(const GLfloat *m)
{
	memcpy(CurrentMatrix(), m, 16 * sizeof(float));
	MatrixChanged();
}

static void GHLAPI
Emu_MatrixMode(GLenum mode)
{
	E.matrixmode = mode;
}

static void GHLAPI
Emu_MultMatrixf(const GLfloat *m)
{
	float *c = CurrentMatrix();

	MatMul(c, c, m);
	MatrixChanged();
}

static void GHLAPI
Emu_Normal3f(GLfloat x, GLfloat y, GLfloat z)
{
	E.normal[0] = x;
	E.normal[1] = y;
	E.normal[2] = z;
}

static void GHLAPI
Emu_Normal3fv(const GLfloat *v)
{
	Emu_Normal3f(v[0], v[1], v[2]);
}

static void GHLAPI
Emu_PixelStorei(GLenum pname, GLint param)
{
	glPixelStorei(pname, param);
}

static void GHLAPI
Emu_PolygonOffset(GLfloat factor, GLfloat units)
{
	/* Shadow() in ghoul_draw.cpp. Every other offset in that file is ±0.1. */
	E.blob = (factor == -3.0f) && (units == -3.0f);
	/* Shadow() asks for (-3, -3). A rewrite to (0, -1) lost the depth test against the floor,
	   so the decal never landed. The stencil test keeps that same decal off the body. */
	glPolygonOffset(factor, units);
}

static void GHLAPI
Emu_PushMatrix(void)
{
	switch (E.matrixmode)
	{
		case GHL_GL_PROJECTION:
			if (E.projdepth + 1 < OTHER_DEPTH)
			{
				memcpy(E.proj[E.projdepth + 1], E.proj[E.projdepth], sizeof(E.proj[0]));
				E.projdepth++;
			}

			break;
		case GHL_GL_TEXTURE:
			if (E.texdepth + 1 < OTHER_DEPTH)
			{
				memcpy(E.tex[E.texdepth + 1], E.tex[E.texdepth], sizeof(E.tex[0]));
				E.texdepth++;
			}

			break;
		default:
			if (E.mvdepth + 1 < MV_DEPTH)
			{
				memcpy(E.mv[E.mvdepth + 1], E.mv[E.mvdepth], sizeof(E.mv[0]));
				E.mvdepth++;
			}

			break;
	}
}

static void GHLAPI
Emu_PopMatrix(void)
{
	switch (E.matrixmode)
	{
		case GHL_GL_PROJECTION:
			if (E.projdepth > 0)
			{
				E.projdepth--;
			}

			break;
		case GHL_GL_TEXTURE:
			if (E.texdepth > 0)
			{
				E.texdepth--;
			}

			break;
		default:
			if (E.mvdepth > 0)
			{
				E.mvdepth--;
			}

			E.normaldirty = true;
			break;
	}
}

static void GHLAPI
Emu_Rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
	float r[16], l = sqrtf(x * x + y * y + z * z), c, s, t;

	if (l == 0)
	{
		return;
	}

	x /= l;
	y /= l;
	z /= l;
	c = cosf(angle * (float)M_PI / 180.0f);
	s = sinf(angle * (float)M_PI / 180.0f);
	t = 1 - c;

	/* column-major */
	r[0] = x * x * t + c;
	r[1] = y * x * t + z * s;
	r[2] = x * z * t - y * s;
	r[3] = 0;
	r[4] = x * y * t - z * s;
	r[5] = y * y * t + c;
	r[6] = y * z * t + x * s;
	r[7] = 0;
	r[8] = x * z * t + y * s;
	r[9] = y * z * t - x * s;
	r[10] = z * z * t + c;
	r[11] = 0;
	r[12] = r[13] = r[14] = 0;
	r[15] = 1;
	Emu_MultMatrixf(r);
}

static void GHLAPI
Emu_ShadeModel(GLenum mode)
{
	E.shademodel = mode;
}

static void GHLAPI
Emu_TexCoord2f(GLfloat s, GLfloat t)
{
	E.st[0] = s;
	E.st[1] = t;
}

static void GHLAPI
Emu_TexCoord2fv(const GLfloat *v)
{
	Emu_TexCoord2f(v[0], v[1]);
}

static void GHLAPI
Emu_TexEnvf(GLenum target, GLenum pname, GLfloat param)
{
	if ((target == GHL_GL_TEXTURE_ENV) && (pname == GHL_GL_TEXTURE_ENV_MODE))
	{
		E.texenv = (GLenum)param;
	}
}

/* GL 1.1 formats -> GL 3 storage, and the swizzle the fragment stage applies */
static void GHLAPI
Emu_TexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border,
	GLenum format, GLenum type, const void *pixels)
{
	GLenum fmt;
	GLint ifmt;
	int channels, swz;

	(void)border;

	/* upload to the name Ghoul bound, on unit 0. A stale active unit would resize whatever
	   texture was left there (the sun's map is a 2D array on another unit; a 2D upload still
	   replaces the 2D binding of the active unit). */
	if ((target == GL_TEXTURE_2D) && E.boundtex)
	{
		GL3_SelectTMU(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, E.boundtex);
		gl3state.currenttexture = E.boundtex;
	}

	/* the size of every level-0 image, for GL3_Ghoul_TexSize (GLES cannot ask the texture) */
	if ((target == GL_TEXTURE_2D) && (level == 0))
	{
		emutexrec_t *rec = TexRec(E.boundtex);

		if (rec)
		{
			rec->sw = width;
			rec->sh = height;
			rec->finish = 0;
		}
	}

	{
		/* r_om_ghltexlog 1: every texture the Ghoul library uploads, with the time: uploads during play are hitches */
		static cvar_t *log;

		if (!log)
		{
			log = ri.Cvar_Get("r_om_ghltexlog", "0", 0);
		}

		if (log->value && (level == 0))
		{
			R_Printf(PRINT_ALL, "GHLTEX %.0f ms tex %u %dx%d fmt 0x%x (full %u sub %u skipped %u)\n", GL3_LoadClockMs(),
				E.boundtex, width, height, format, texstat[0], texstat[1], texstat[2]);
		}
	}

	switch (format)
	{
		case GHL_GL_ALPHA:
		case GHL_GL_LUMINANCE:
		case GL_RED:
			channels = 1;
			fmt = GL_RED;
			ifmt = GL_R8;
			break;
		case GHL_GL_LUMINANCE_ALPHA:
		case GL_RG:
			channels = 2;
			fmt = GL_RG;
			ifmt = GL_RG8;
			break;
		case GL_RGB:
		case 0x80E0: /* GL_BGR */
			channels = 3;
			fmt = format;
			ifmt = GL_RGB8;
			break;
		default:
			channels = 4;
			fmt = format;
			ifmt = GL_RGBA8;
			break;
	}

	/* base internal format */
	switch (internalformat)
	{
		case GHL_GL_ALPHA:
		case GHL_GL_ALPHA8:
		case 0x803B: /* GL_ALPHA4 */
		case 0x803D:
		case 0x803E:
			swz = (channels == 1) ? SWZ_A_FROM_R : ((channels == 2) ? SWZ_A_FROM_G : ((channels == 4) ? SWZ_A_FROM_A : SWZ_RGB));
			break;
		case 1:
		case GHL_GL_LUMINANCE:
		case GHL_GL_LUMINANCE8:
		case 0x803F: /* GL_LUMINANCE4 */
			swz = SWZ_L;
			break;
		case 2:
		case GHL_GL_LUMINANCE_ALPHA:
		case 0x8045: /* GL_LUMINANCE8_ALPHA8 */
			swz = (channels == 2) ? SWZ_LA : ((channels == 4) ? SWZ_L_A_FROM_A : SWZ_L);
			break;
		case GHL_GL_INTENSITY:
		case GHL_GL_INTENSITY8:
			swz = SWZ_I;
			break;
		case 3:
		case GL_RGB:
		case GL_RGB8:
		case 0x8050: /* GL_RGB5 */
		case 0x804F: /* GL_RGB4 */
		case 0x2A10: /* GL_R3_G3_B2 */
			swz = (channels == 1) ? ((format == GHL_GL_ALPHA) ? SWZ_RGB : SWZ_L) : SWZ_RGB;
			break;
		default:
			if (channels == 1)
			{
				swz = (format == GHL_GL_ALPHA) ? SWZ_A_FROM_R : SWZ_L;
			}
			else if (channels == 2)
			{
				swz = SWZ_LA;
			}
			else if (channels == 3)
			{
				swz = SWZ_RGB;
			}
			else
			{
				swz = SWZ_RGBA;
			}

			break;
	}

	if ((target == GL_TEXTURE_2D) && (level == 0))
	{
		SetTexSwizzle(E.boundtex, swz);
	}

	/* a repeated image: skipped, or the same storage refilled (TexRec) */
	{
		int c = 0;
		emutexrec_t *rec = NULL;

		switch (fmt)
		{
			case GL_RED: case GHL_GL_ALPHA: case GHL_GL_LUMINANCE: c = 1; break;
			case GL_RG: c = 2; break;
			case GL_RGB: c = 3; break;
			case GL_RGBA: c = 4; break;
			default: c = 0; break; /* BGR(A) and the rest: always the full upload */
		}

		if ((target == GL_TEXTURE_2D) && (level == 0) && pixels && (type == GL_UNSIGNED_BYTE) && c && E.boundtex &&
			(width > 0) && (height > 0) && (rec = TexRec(E.boundtex)))
		{
			GLint align = 4;
			size_t row, bytes;
			unsigned long long hash;

			glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
			row = (((size_t)width * c) + (size_t)align - 1) / (size_t)align * (size_t)align;
			bytes = row * (size_t)(height - 1) + (size_t)width * c;
			hash = HashBytes((const byte *)pixels, bytes);

			if (rec->valid && (rec->w == width) && (rec->h == height) && (rec->ifmt == ifmt) && (rec->fmt == fmt) &&
				(rec->type == type))
			{
				if (rec->hash != hash)
				{
					glTexSubImage2D(target, 0, 0, 0, width, height, fmt, type, pixels);
					rec->hash = hash;
					texstat[1]++;
				}
				else
				{
					texstat[2]++;
				}

				return;
			}

			glTexImage2D(target, level, ifmt, width, height, 0, fmt, type, pixels);
			texstat[0]++;
			rec->valid = 1;
			rec->w = width;
			rec->h = height;
			rec->ifmt = ifmt;
			rec->fmt = fmt;
			rec->type = type;
			rec->hash = hash;
			return;
		}

		if ((target == GL_TEXTURE_2D) && (level == 0))
		{
			TexRecForget(E.boundtex);
		}
	}

#ifdef YQ2_GL3_GLES3
	/* GLES has no BGR / BGRA client formats: swap red and blue on the CPU */
	if (((fmt == 0x80E0) || (fmt == 0x80E1)) && pixels && (type == GL_UNSIGNED_BYTE) && (width > 0) && (height > 0))
	{
		int c = (fmt == 0x80E0) ? 3 : 4;
		size_t i, n = (size_t)width * height;
		byte *sw = malloc(n * c);

		if (sw)
		{
			const byte *src = (const byte *)pixels;

			for (i = 0; i < n; i++)
			{
				sw[i * c] = src[i * c + 2];
				sw[i * c + 1] = src[i * c + 1];
				sw[i * c + 2] = src[i * c];

				if (c == 4)
				{
					sw[i * c + 3] = src[i * c + 3];
				}
			}

			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D(target, level, ifmt, width, height, 0, (c == 3) ? GL_RGB : GL_RGBA, type, sw);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
			free(sw);
		}
	}
	else
#endif
	glTexImage2D(target, level, ifmt, width, height, 0, fmt, type, pixels);
}

static void GHLAPI
Emu_TexParameteri(GLenum target, GLenum pname, GLint param)
{
	if ((pname == GL_TEXTURE_WRAP_S) || (pname == GL_TEXTURE_WRAP_T))
	{
		if (param == GHL_GL_CLAMP)
		{
			param = GL_CLAMP_TO_EDGE;
		}
	}
	else if ((target == GL_TEXTURE_2D) && (pname == GL_TEXTURE_MAG_FILTER))
	{
		param = gl_filter_max;
	}
	else if ((target == GL_TEXTURE_2D) && (pname == GL_TEXTURE_MIN_FILTER))
	{
		if (param == GL_LINEAR_MIPMAP_NEAREST)
		{
			param = gl_filter_min;
		}
		else if (param == GL_LINEAR)
		{
			param = gl_filter_max;
		}
	}
	else if (pname == 0x8191) /* GL_GENERATE_MIPMAP */
	{
		return;
	}
	else if (pname == OM_GHL_BEAM_HINT) /* openMERC: the bound texture is a painted light cone (1) or halo (2) */
	{
		if (!param && target >= OM_GHL_BEAM_HINT + 1 && target <= OM_GHL_BEAM_HINT + 3)
		{
			emutexrec_t *rec = TexRec(E.boundtex);
			if (rec) rec->finish = target - OM_GHL_BEAM_HINT;
		}
		else if (param == 4)
		{
			WeaponMark(E.boundtex);
		}
		else if (param == 3)
		{
			RoundMark(E.boundtex);
		}
		else if (param == 2)
		{
			GlowMark(E.boundtex, true);
		}
		else if (param)
		{
			GL3_Beam_MarkTexture(E.boundtex);
		}

		return;
	}

	glTexParameteri(target, pname, param);
}

static void GHLAPI
Emu_TexGeni(GLenum coord, GLenum pname, GLint param)
{
	if (pname != GHL_GL_TEXTURE_GEN_MODE)
	{
		return;
	}

	if (coord == GHL_GL_S)
	{
		E.genmode_s = param;
	}
	else if (coord == GHL_GL_T)
	{
		E.genmode_t = param;
	}
}

static void GHLAPI
Emu_Vertex3f(GLfloat x, GLfloat y, GLfloat z)
{
	Emit(x, y, z);
}

static void GHLAPI
Emu_Vertex3fv(const GLfloat *v)
{
	Emit(v[0], v[1], v[2]);
}

static void
LightModel(GLenum pname, const GLfloat *v)
{
	switch (pname)
	{
		case GHL_GL_LIGHT_MODEL_AMBIENT:
			memcpy(E.lmambient, v, 4 * sizeof(float));
			break;
		case GHL_GL_LIGHT_MODEL_LOCAL_VIEWER:
			E.localviewer = (v[0] != 0);
			break;
		case GHL_GL_LIGHT_MODEL_TWO_SIDE:
			E.twoside = (v[0] != 0);
			break;
		default:
			break;
	}
}

static void GHLAPI
Emu_LightModelf(GLenum pname, GLfloat param)
{
	float v[4] = {param, param, param, param};

	LightModel(pname, v);
}

static void GHLAPI
Emu_LightModelfv(GLenum pname, const GLfloat *params)
{
	LightModel(pname, params);
}

static void GHLAPI
Emu_LightModeli(GLenum pname, GLint param)
{
	Emu_LightModelf(pname, (float)param);
}

static void GHLAPI
Emu_LightModeliv(GLenum pname, const GLint *params)
{
	/* integer colours map the full integer range to -1..1 */
	float v[4];
	int i;

	for (i = 0; i < 4; i++)
	{
		v[i] = (pname == GHL_GL_LIGHT_MODEL_AMBIENT) ? params[i] / 2147483647.0f : (float)params[i];
	}

	LightModel(pname, v);
}

static void
Light(GLenum light, GLenum pname, const GLfloat *v)
{
	emulight_t *l;

	if ((light < GHL_GL_LIGHT0) || (light >= GHL_GL_LIGHT0 + NUM_LIGHTS))
	{
		return;
	}

	l = &E.light[light - GHL_GL_LIGHT0];
	E.lcdirty = true;

	switch (pname)
	{
		case GHL_GL_AMBIENT:
			memcpy(l->ambient, v, 4 * sizeof(float));
			break;
		case GHL_GL_DIFFUSE:
			memcpy(l->diffuse, v, 4 * sizeof(float));
			break;
		case GHL_GL_SPECULAR:
			memcpy(l->specular, v, 4 * sizeof(float));
			break;
		case GHL_GL_POSITION:
			MatVec(E.mv[E.mvdepth], v, l->position);
			break;
		case GHL_GL_SPOT_DIRECTION:
		{
			const float *m = E.mv[E.mvdepth];
			int k;

			for (k = 0; k < 3; k++)
			{
				l->spotdir[k] = m[k] * v[0] + m[4 + k] * v[1] + m[8 + k] * v[2];
			}

			break;
		}
		case GHL_GL_SPOT_EXPONENT:
			l->spotexp = v[0];
			break;
		case GHL_GL_SPOT_CUTOFF:
			l->spotcut = v[0];
			break;
		case GHL_GL_CONSTANT_ATTENUATION:
			l->k[0] = v[0];
			break;
		case GHL_GL_LINEAR_ATTENUATION:
			l->k[1] = v[0];
			break;
		case GHL_GL_QUADRATIC_ATTENUATION:
			l->k[2] = v[0];
			break;
		default:
			break;
	}
}

static void GHLAPI
Emu_Lightf(GLenum light, GLenum pname, GLfloat param)
{
	float v[4] = {param, param, param, param};

	Light(light, pname, v);
}

static void GHLAPI
Emu_Lightfv(GLenum light, GLenum pname, const GLfloat *params)
{
	Light(light, pname, params);
}

static void GHLAPI
Emu_Lighti(GLenum light, GLenum pname, GLint param)
{
	Emu_Lightf(light, pname, (float)param);
}

static void GHLAPI
Emu_Lightiv(GLenum light, GLenum pname, const GLint *params)
{
	float v[4];
	qboolean colour = (pname == GHL_GL_AMBIENT) || (pname == GHL_GL_DIFFUSE) || (pname == GHL_GL_SPECULAR);
	int i, n = ((pname == GHL_GL_POSITION) || colour) ? 4 : ((pname == GHL_GL_SPOT_DIRECTION) ? 3 : 1);

	for (i = 0; i < 4; i++)
	{
		v[i] = (i < n) ? (colour ? params[i] / 2147483647.0f : (float)params[i]) : 0;
	}

	Light(light, pname, v);
}

static void
Material(GLenum face, GLenum pname, const GLfloat *v)
{
	if (face == GL_BACK)
	{
		return; /* one-sided lighting: only the front material is used */
	}

	switch (pname)
	{
		case GHL_GL_AMBIENT:
			memcpy(E.mat.ambient, v, 4 * sizeof(float));
			break;
		case GHL_GL_DIFFUSE:
			memcpy(E.mat.diffuse, v, 4 * sizeof(float));
			break;
		case GHL_GL_AMBIENT_AND_DIFFUSE:
			memcpy(E.mat.ambient, v, 4 * sizeof(float));
			memcpy(E.mat.diffuse, v, 4 * sizeof(float));
			break;
		case GHL_GL_SPECULAR:
			memcpy(E.mat.specular, v, 4 * sizeof(float));
			break;
		case GHL_GL_EMISSION:
			memcpy(E.mat.emission, v, 4 * sizeof(float));
			break;
		case GHL_OM_BLOOM_SOURCE:
			E.bloomsource = v[0];
			break;
		case GHL_GL_SHININESS:
			E.mat.shininess = v[0];
			break;
		default:
			break;
	}
}

static void GHLAPI
Emu_Materialf(GLenum face, GLenum pname, GLfloat param)
{
	float v[4] = {param, param, param, param};

	Material(face, pname, v);
}

static void GHLAPI
Emu_Materialfv(GLenum face, GLenum pname, const GLfloat *params)
{
	Material(face, pname, params);
}

static void GHLAPI
Emu_Materiali(GLenum face, GLenum pname, GLint param)
{
	Emu_Materialf(face, pname, (float)param);
}

static void GHLAPI
Emu_Materialiv(GLenum face, GLenum pname, const GLint *params)
{
	float v[4];
	int i;

	for (i = 0; i < 4; i++)
	{
		v[i] = (pname == GHL_GL_SHININESS) ? (float)params[i] : params[i] / 2147483647.0f;
	}

	Material(face, pname, v);
}

/* entry 51: state is applied as it is set */
static void GHLAPI
Emu_FlushState(void)
{
}

/* the renderer's own calls (ghlff_t) that the table does not have */
static void GHLAPI
Emu_Fogf(GLenum pname, GLfloat param)
{
	switch (pname)
	{
		case GHL_GL_FOG_MODE:
			E.fogmode = (GLenum)param;
			break;
		case GHL_GL_FOG_DENSITY:
			E.fogdensity = param;
			break;
		case GHL_GL_FOG_START:
			E.fogstart = param;
			break;
		case GHL_GL_FOG_END:
			E.fogend = param;
			break;
		default:
			break;
	}
}

static void GHLAPI
Emu_Fogi(GLenum pname, GLint param)
{
	Emu_Fogf(pname, (float)param);
}

static void GHLAPI
Emu_Fogfv(GLenum pname, const GLfloat *params)
{
	if (pname == GHL_GL_FOG_COLOR)
	{
		memcpy(E.fogcolor, params, 4 * sizeof(float));
	}
	else
	{
		Emu_Fogf(pname, params[0]);
	}
}

static void GHLAPI
Emu_PolygonMode(GLenum face, GLenum mode)
{
#ifdef YQ2_GL3_GLES3
	(void)face;
	(void)mode;
#else
	glPolygonMode(face, mode);
#endif
}

static void GHLAPI
Emu_DepthRange(GLdouble n, GLdouble f)
{
	E.drn = (float)n;
	E.drf = (float)f;
	glDepthRange(n, f);
}

/* ------------------------------------------------------------------
 * set-up
 * ------------------------------------------------------------------ */

static void
ResetState(void)
{
	int i;

	E.mvdepth = E.projdepth = E.texdepth = 0;
	MatIdentity(E.mv[0]);
	MatIdentity(E.proj[0]);
	MatIdentity(E.tex[0]);
	E.matrixmode = GHL_GL_MODELVIEW;
	E.normaldirty = true;

	E.color[0] = E.color[1] = E.color[2] = E.color[3] = 1;
	E.normal[0] = E.normal[1] = 0;
	E.normal[2] = 1;
	E.st[0] = E.st[1] = 0;

	E.alphatest = E.fog = E.lighting = E.texture2d = E.gens = E.gent = false;
	E.normalize = E.rescale = E.colormaterial = false;
	E.alphafunc = GL_ALWAYS;
	E.alpharef = 0;
	E.shademodel = GHL_GL_SMOOTH;
	E.texenv = GHL_GL_MODULATE;
	E.genmode_s = E.genmode_t = GHL_GL_EYE_LINEAR;

	E.fogmode = 0x0800; /* GL_EXP */
	E.fogdensity = 1;
	E.fogstart = 0;
	E.fogend = 1;
	E.fogcolor[0] = E.fogcolor[1] = E.fogcolor[2] = E.fogcolor[3] = 0;

	E.lmambient[0] = E.lmambient[1] = E.lmambient[2] = 0.2f;
	E.lmambient[3] = 1;
	E.localviewer = E.twoside = false;

	for (i = 0; i < NUM_LIGHTS; i++)
	{
		emulight_t *l = &E.light[i];
		float v = (i == 0) ? 1.0f : 0.0f;

		memset(l, 0, sizeof(*l));
		l->ambient[3] = 1;
		l->diffuse[0] = l->diffuse[1] = l->diffuse[2] = v;
		l->diffuse[3] = 1;
		l->specular[0] = l->specular[1] = l->specular[2] = v;
		l->specular[3] = 1;
		l->position[2] = 1;
		l->spotdir[2] = -1;
		l->spotcut = 180;
		l->k[0] = 1;
	}

	E.mat.ambient[0] = E.mat.ambient[1] = E.mat.ambient[2] = 0.2f;
	E.mat.ambient[3] = 1;
	E.mat.diffuse[0] = E.mat.diffuse[1] = E.mat.diffuse[2] = 0.8f;
	E.mat.diffuse[3] = 1;
	memset(E.mat.specular, 0, sizeof(E.mat.specular));
	E.mat.specular[3] = 1;
	memset(E.mat.emission, 0, sizeof(E.mat.emission));
	E.mat.emission[3] = 1;
	E.mat.shininess = 0;

	E.boundtex = 0;
	E.inbegin = false;
	E.numverts = 0;
}

static void
BuildTable(void)
{
	void **t = emutable;

	t[0] = (void *)Emu_AlphaFunc;
	t[1] = (void *)Emu_Begin;
	t[2] = (void *)Emu_BindTexture;
	t[3] = (void *)Emu_BlendFunc;
	t[4] = (void *)Emu_Color3f;
	t[5] = (void *)Emu_Color4f;
	t[6] = (void *)Emu_CullFace;
	t[7] = (void *)Emu_DepthFunc;
	t[8] = (void *)Emu_DepthMask;
	t[9] = (void *)Emu_DeleteTextures;
	t[10] = (void *)Emu_Disable;
	t[11] = (void *)Emu_Enable;
	t[12] = (void *)Emu_End;
	t[13] = (void *)Emu_FrontFace;
	t[14] = (void *)Emu_GetError;
	t[15] = (void *)Emu_GenTextures;
	t[16] = (void *)Emu_GetFloatv;
	t[17] = (void *)Emu_GetIntegerv;
	t[18] = (void *)Emu_LoadIdentity;
	t[19] = (void *)Emu_LoadMatrixf;
	t[20] = (void *)Emu_MatrixMode;
	t[21] = (void *)Emu_MultMatrixf;
	t[22] = (void *)Emu_Normal3f;
	t[23] = (void *)Emu_PixelStorei;
	t[24] = (void *)Emu_PolygonOffset;
	t[25] = (void *)Emu_PopMatrix;
	t[26] = (void *)Emu_PushMatrix;
	t[27] = (void *)Emu_Rotatef;
	t[28] = (void *)Emu_ShadeModel;
	t[29] = (void *)Emu_TexCoord2f;
	t[30] = (void *)Emu_TexEnvf;
	t[31] = (void *)Emu_TexImage2D;
	t[32] = (void *)Emu_TexParameteri;
	t[33] = (void *)Emu_TexGeni;
	t[34] = (void *)Emu_Vertex3f;
	t[35] = (void *)Emu_Color3fv;
	t[36] = (void *)Emu_Normal3fv;
	t[37] = (void *)Emu_TexCoord2fv;
	t[38] = (void *)Emu_Vertex3fv;
	t[39] = (void *)Emu_LightModelf;
	t[40] = (void *)Emu_LightModelfv;
	t[41] = (void *)Emu_LightModeli;
	t[42] = (void *)Emu_LightModeliv;
	t[43] = (void *)Emu_Lightf;
	t[44] = (void *)Emu_Lightfv;
	t[45] = (void *)Emu_Lighti;
	t[46] = (void *)Emu_Lightiv;
	t[47] = (void *)Emu_Materialf;
	t[48] = (void *)Emu_Materialfv;
	t[49] = (void *)Emu_Materiali;
	t[50] = (void *)Emu_Materialiv;
	t[51] = (void *)Emu_FlushState;

	emuff.Enable = Emu_Enable;
	emuff.Disable = Emu_Disable;
	emuff.IsEnabled = Emu_IsEnabled;
	emuff.MatrixMode = Emu_MatrixMode;
	emuff.LoadMatrixf = Emu_LoadMatrixf;
	emuff.LoadIdentity = Emu_LoadIdentity;
	emuff.Color4f = Emu_Color4f;
	emuff.ShadeModel = Emu_ShadeModel;
	emuff.AlphaFunc = Emu_AlphaFunc;
	emuff.TexEnvf = Emu_TexEnvf;
	emuff.LightModeli = Emu_LightModeli;
	emuff.Fogf = Emu_Fogf;
	emuff.Fogfv = Emu_Fogfv;
	emuff.Fogi = Emu_Fogi;
	emuff.PolygonMode = Emu_PolygonMode;
	emuff.DepthRange = Emu_DepthRange;
	emuff.CullFace = Emu_CullFace;
	emuff.BlendFunc = Emu_BlendFunc;
	emuff.DepthMask = Emu_DepthMask;
	emuff.GetIntegerv = Emu_GetIntegerv;
}

static void
Ready(void)
{
	if (!E.ready)
	{
		BuildTable();
		ResetState();
		E.ready = true;
	}
}

qboolean
GL3_GhoulEmu_FF(ghlff_t *out)
{
	Ready();
	*out = emuff;
	return true;
}

void *
GL3_GhoulEmu_Table(void)
{
	Ready();
	return emutable;
}

/* E6: the next Ghoul draw is a glass shard (dielectric reflection) or an ordinary mesh */
void
GL3_GhoulEmu_Shard(int on)
{
	E.shard = on ? 1 : 0;
}

/* around a Ghoul draw: the renderer's pending batches go out first */
void
GL3_GhoulEmu_Begin(void)
{
	Ready();

	/* a renderer restart without GL3_GhoulEmu_Shutdown left names of the old context behind. Known by the context's
	   number (glIsProgram for every model waited for the driver to finish all queued work: milliseconds a frame) */
	if (E.prog && (E.context != gl3_contextgen))
	{
		E.prog = E.vao = E.vbo = 0;
		E.tessvao = E.tbo = E.tbotex = 0;
		E.blobprog = 0;
	}

	GL3_SoF2D_Flush();
	GL3_FX_Flush();
	GL3_Draw3DBatchesNow();
	E.boundtex = 0;

	/* the blending the caller leaves is what OpenGL has now */
	E.blendon = glIsEnabled(GL_BLEND);
	{
		GLint s = GL_SRC_ALPHA, d = GL_ONE_MINUS_SRC_ALPHA;

		glGetIntegerv(GL_BLEND_SRC_RGB, &s);
		glGetIntegerv(GL_BLEND_DST_RGB, &d);
		E.bsrc = (GLenum)s;
		E.bdst = (GLenum)d;
	}
	E.bloomsource = 0.0f;
	{
		GLboolean dm = GL_TRUE;

		glGetBooleanv(GL_DEPTH_WRITEMASK, &dm);
		E.depthmask = (dm != 0);
	}
	E.csmcapture = E.csmrepl = false;
	E.casts = false;
	E.blob = false;

	if (E.shadowing)
	{
		ShadowRestore();
	}
}

/* GFX-modern: whether the entity being drawn casts a sun shadow and lets its ground shadow give way to it */
void
GL3_GhoulEmu_SetCsm(qboolean capture, qboolean replace)
{
	E.csmcapture = capture;
	E.csmrepl = replace;
}

/* GFX-modern: per-pixel lighting of the entity being drawn */
void
GL3_GhoulEmu_SetPPL(qboolean on)
{
	static cvar_t *r_om_fxsoft;

	E.ppl = on;

	/* GFX-modern r_om_fxsoft (with every entity: the cvar is read here) */
	if (!r_om_fxsoft)
	{
		r_om_fxsoft = ri.Cvar_Get("r_om_fxsoft", "1", CVAR_ARCHIVE);
	}

	E.softadd = r_om_fxsoft->value != 0;
}

/* GFX-modern r_om_ambcube: the ambient factors of the entity being drawn (18 floats, +x -x +y -y +z -z), NULL off;
   the eye space is the 3D view's (gl3state.viewMat3D, the modelview the Ghoul call starts from) */
void
GL3_GhoulEmu_SetAmbientCube(const float *cube)
{
	int i, j;

	E.ambon = (cube != NULL);

	if (!cube)
	{
		return;
	}

	memcpy(E.amb, cube, sizeof(E.amb));

	/* eye = R world, so world = R^T eye: the matrix that maps eye to world has R's rows as its columns */
	for (j = 0; j < 3; j++)
	{
		for (i = 0; i < 3; i++)
		{
			E.e2w[j * 3 + i] = gl3state.viewMat3D.Elements[i][j];
		}
	}
}

/* GFX-modern: PN tessellation of the entity being drawn - subdivision level (0 or 1 off) and how far the
   new vertices go from the flat triangle toward the PN surface (0..1) */
void
GL3_GhoulEmu_SetTess(int level, float strength)
{
	if (!r_om_tessdebug)
	{
		r_om_tessdebug = ri.Cvar_Get("r_om_tessdebug", "0", 0);
	}

	E.tess = (level > 4) ? 4 : level;
	E.tessk = Q_clamp(strength, 0.0f, 1.0f);
	E.weapscale = 0;
	E.pncap = 0.0f;
	E.curve = 0.0f;
	E.proplevel = 0;
	E.propk = 0.0f;
}

void
GL3_GhoulEmu_SetTessExtra(int weapscale, float pncap, int proplevel, float propk, float curve)
{
	E.curve = curve;
	E.weapscale = (weapscale > 0) ? weapscale : 0;
	E.pncap = (pncap > 0.0f) ? pncap : 0.0f;
	E.proplevel = (proplevel > 1) ? proplevel : 0;
	E.propk = (propk > 0.0f) ? propk : 0.0f;
}

/* GFX-modern: whether the entity being drawn casts a shadow into light beams (independent of the sun) */
void
GL3_GhoulEmu_SetCaster(qboolean casts)
{
	E.casts = casts;
}

/* E19 r_om_fogpix: the regions' fog per pixel for the entity being drawn (not the view weapon) */
void
GL3_GhoulEmu_SetRegionFog(qboolean on)
{
	E.rfon = on ? 1 : 0;
}

/* GFX-modern: bloom weight of the whole entity being drawn (RF_FULLBRIGHT / RF_GLOW), 0 after it */
void
GL3_GhoulEmu_SetEntityGlow(float glow)
{
	E.entityglow = glow;
}

void
GL3_GhoulEmu_End(void)
{
	E.inbegin = false;
	E.numverts = 0;
}

/* the GL objects die with the context (renderer shutdown); the state is kept like GL's would not be */
void
GL3_GhoulEmu_Shutdown(void)
{
	/* the glow / round texture names belong to the old context: a new skin given an old glow name drew only into
	   the bloom source (invisible), an old round name tessellated an unrelated model */
	numglow = numround = numweap = 0;
	sawround = false;

	if (E.prog)
	{
		glDeleteProgram(E.prog);
	}

	if (E.blobprog)
	{
		glDeleteProgram(E.blobprog);
		E.blobprog = 0;
	}

	if (E.vbo)
	{
		glDeleteBuffers(1, &E.vbo);
	}

	if (E.vao)
	{
		glDeleteVertexArrays(1, &E.vao);
	}

	if (E.tessvao)
	{
		glDeleteVertexArrays(1, &E.tessvao);
		glDeleteBuffers(1, &E.tbo);
		glDeleteTextures(1, &E.tbotex);
	}

	if (gl3state.currentVAO == E.tessvao)
	{
		gl3state.currentVAO = 0;
	}

	if (gl3state.currentShaderProgram == E.prog)
	{
		gl3state.currentShaderProgram = 0;
	}

	if (gl3state.currentVAO == E.vao)
	{
		gl3state.currentVAO = 0;
	}

	if (gl3state.currentVBO == E.vbo)
	{
		gl3state.currentVBO = 0;
	}

	E.prog = E.vao = E.vbo = 0;
	E.tessvao = E.tbo = E.tbotex = 0;
	free(E.texswz);
	E.texswz = NULL;
	E.numtexswz = 0;
	E.ready = false;
}
