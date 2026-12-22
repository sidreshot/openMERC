/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GL3 renderer: effect primitives and the depth-sorted translucent
 * pass of Soldier of Fortune. Alpha quads (billboards, oriented quads, beams),
 * quad chains with their level-of-detail reduction, translucent world
 * surfaces, entities, the full-screen overlays of the 3D view (night vision,
 * screen tint, warning tint) and the light sampling used by them and by
 * export slot 0xa4.
 *
 * Effects are drawn through one batch of textured, coloured vertices; the
 * batch state (blending, alpha test, depth test and writes, polygon offset,
 * texture mode, linear fog) mirrors the fixed-function state of SPEC-412.
 *
 * Implements: SPEC-412 §8-§11, SPEC-410 (light sampling, point fog),
 *             SPEC-411 §4, §8, §9 (entity order, brush entities, placeholder),
 *             SPEC-002 (alpha-quad and quad-chain records), SPEC-AMEND-002
 */

#include "header/local.h"

/* ------------------------------------------------------------------
 * effect batch
 * ------------------------------------------------------------------ */

#define MAX_FX_VERTS 16384

static GLuint vaofx, vbofx;
static gl3fxvtx_t fxverts[MAX_FX_VERTS];

/* the vertex ring of GL3_FX_Flush: room for several full batches */
#define FX_RING ((GLsizeiptr)sizeof(gl3fxvtx_t) * MAX_FX_VERTS * 8)
static GLuint fxringvbo;
static int fxringgen;
static GLsizeiptr fxringoff;
static GLint fxfirst;
static int numfxverts;
static gl3fxstate_t fxstate;      /* state of the pending vertices */
static qboolean fxstate_valid;

static GLint u_texmode, u_alphatest, u_fogmode, u_fogstart, u_fogend, u_fogcolor, u_fogplane;
static GLint u_emis, u_fxlight, u_softp, u_softv, u_depth, u_fxmat; /* GFX-modern (gl3_post.c); u_fxlight is B2 */
static GLint u_fxheat = -1; /* B3 r_om_fxheat */
static GLint u_fxeye; /* E2 view jet */
enum { VIEWJET_TAG = 10, VIEWJET_SMOKE_TAG = 11, VIEWJET_SHADE = 16, VIEWJET_SMOKE_SHADE = 17 };
static GLint u_relief; /* GFX-modern r_om_holes */
static GLint u_liq, u_liqeye, u_liqrefl, u_liqrip; /* GFX-modern r_om_water (gl3_liquid.c) */
static GLint u_pf0, u_pf1, u_pf2, u_pfpl; /* GFX-modern r_om_ppfog (gl3_fog.c) */
static GLint u_fogtab; /* r_om_ppfog region table (GL_TEXTURE4) */

static GLuint u_program; /* program the uniform locations belong to */
static cvar_t *r_om_fx_visiblequota; /* opt-in SPEC-412 visible-chain accounting */

static void
QueryUniforms(void)
{
	GLuint prog = gl3state.siSoFfx.shaderProgram;

	u_program = prog;
	u_texmode = glGetUniformLocation(prog, "texmode");
	u_alphatest = glGetUniformLocation(prog, "alphatest");
	u_fogmode = glGetUniformLocation(prog, "fogmode");
	u_fogstart = glGetUniformLocation(prog, "fogstart");
	u_fogend = glGetUniformLocation(prog, "fogend");
	u_fogcolor = glGetUniformLocation(prog, "fogcolor");
	u_fogplane = glGetUniformLocation(prog, "fogplane");
	u_emis = glGetUniformLocation(prog, "omEmis");
	u_fxlight = glGetUniformLocation(prog, "omFxLight"); /* B2 r_om_fxradiance */
	u_fxmat = glGetUniformLocation(prog, "omFxMat");
	u_relief = glGetUniformLocation(prog, "omRelief");
	u_liq = glGetUniformLocation(prog, "omLiq");
	u_liqeye = glGetUniformLocation(prog, "omLiqEye");
	u_liqrefl = glGetUniformLocation(prog, "omLiqRefl");
	u_liqrip = glGetUniformLocation(prog, "omLiqRip");
	u_softp = glGetUniformLocation(prog, "omSoftP");
	u_softv = glGetUniformLocation(prog, "omSoftV");
	u_fxheat = glGetUniformLocation(prog, "omFxHeat"); /* B3 */
	u_fxeye = glGetUniformLocation(prog, "omFxEye");
	u_depth = glGetUniformLocation(prog, "omDepth");
	u_pf0 = glGetUniformLocation(prog, "omPF0");
	u_pf1 = glGetUniformLocation(prog, "omPF1");
	u_pf2 = glGetUniformLocation(prog, "omPF2");
	u_pfpl = glGetUniformLocation(prog, "omPFPl");
	u_fogtab = glGetUniformLocation(prog, "omFogTab");
	glUniform1i(u_depth, 7); /* depth copy of the post path on GL_TEXTURE7 */
	glUniform1i(u_fogtab, 4);
	glUniform1i(glGetUniformLocation(prog, "omSceneCol"), 11); /* r_om_water 2 (GL3_Post_WaterCopy) */
	glUniform1i(glGetUniformLocation(prog, "omLiqTile"), 2);    /* r_om_water: the ripple tile (gl3_liquid.c) */
	glUniform1i(glGetUniformLocation(prog, "omLiqReflTex"), 3); /* r_om_water_quality 3: the planar reflection */
}

void
GL3_FX_Init(void)
{
	r_om_fx_visiblequota = ri.Cvar_Get("r_om_fx_visiblequota", "0", CVAR_ARCHIVE);
	glGenVertexArrays(1, &vaofx);
	GL3_BindVAO(vaofx);
	glGenBuffers(1, &vbofx);
	GL3_BindVBO(vbofx);

	glEnableVertexAttribArray(GL3_ATTRIB_POSITION);
	qglVertexAttribPointer(GL3_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, sizeof(gl3fxvtx_t), 0);
	glEnableVertexAttribArray(GL3_ATTRIB_TEXCOORD);
	qglVertexAttribPointer(GL3_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, sizeof(gl3fxvtx_t), offsetof(gl3fxvtx_t, st));
	glEnableVertexAttribArray(GL3_ATTRIB_COLOR);
	qglVertexAttribPointer(GL3_ATTRIB_COLOR, 4, GL_FLOAT, GL_FALSE, sizeof(gl3fxvtx_t), offsetof(gl3fxvtx_t, rgba));
	/* r_om_water: the sky openness per vertex in the lightmap coordinate slot */
	glEnableVertexAttribArray(GL3_ATTRIB_LMTEXCOORD);
	qglVertexAttribPointer(GL3_ATTRIB_LMTEXCOORD, 2, GL_FLOAT, GL_FALSE, sizeof(gl3fxvtx_t), offsetof(gl3fxvtx_t, aux));
	GL3_BindVAO(0);

	u_program = 0;
	numfxverts = 0;
	fxstate_valid = false;
}

void GL3_FX_NightVisionShutdown(void);

void
GL3_FX_Shutdown(void)
{
	if (vbofx)
	{
		glDeleteBuffers(1, &vbofx);
	}

	if (vaofx)
	{
		glDeleteVertexArrays(1, &vaofx);
	}

	vbofx = vaofx = 0;
	GL3_FX_NightVisionShutdown();
	numfxverts = 0;
}

/* r_om_water: the splash rings (gl3_liquid.c) into the effect program, bound by GL3_FX_SetState */
void
GL3_FX_LiqRipples(const float *r, int n)
{
	/* GL3_FX_SetState binds the effect program only when the batch is drawn: the rings went into whatever program
	   was bound (a Ghoul model's, the world's - GL_INVALID_OPERATION at every water face after a model) */
	if ((u_liqrip != -1) && u_program)
	{
		GL3_UseProgram(u_program);
		glUniform4fv(u_liqrip, n, r);
	}
}

void
GL3_FX_DefaultState(gl3fxstate_t *st)
{
	memset(st, 0, sizeof(*st));
	st->blend = 1;
	st->alphatest = true;
	st->depthtest = true;
	st->depthwrite = false;
	st->texmode = 0;
}

static void
ApplyBlend(int blend)
{
	/* GFX-modern r_om_ssr: modulating passes (detail, marks) keep the reflectivity of the faces below */
	GL3_Post_MaterialWrites((blend != 4) && (blend != 5));

	switch (blend)
	{
		case 0:
			glDisable(GL_BLEND);
			return;
		case 2:
			glBlendFunc(GL_ONE, GL_ONE);
			break;
		case 3:
			glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
			break;
		case 4:
			glBlendFunc(GL_DST_COLOR, GL_ZERO);
			break;
		case 5:
			glBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
			break;
		default:
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
	}

	glEnable(GL_BLEND);
}

void
GL3_FX_Flush(void)
{
	const gl3fxstate_t *st = &fxstate;
	vec3_t forward, right, up;

	if (numfxverts == 0)
	{
		return;
	}

	GL3_UseProgram(gl3state.siSoFfx.shaderProgram);

	if (u_program != gl3state.siSoFfx.shaderProgram)
	{
		QueryUniforms();
	}

	GL3_BindVAO(vaofx);
	GL3_BindVBO(vbofx);
	/* a vertex ring: each batch is appended unsynchronised, the store orphaned once per lap (before: glBufferData
	   per flush, several hundred a frame in effect-heavy views) */
	{
		GLsizeiptr bytes = (GLsizeiptr)numfxverts * (GLsizeiptr)sizeof(gl3fxvtx_t);
		void *p;

		if (!GL3_RingsOn())
		{
			glBufferData(GL_ARRAY_BUFFER, bytes, fxverts, GL_STREAM_DRAW);
			fxringvbo = 0;
			fxfirst = 0;
			goto uploaded;
		}

		if ((fxringvbo != vbofx) || (fxringgen != gl3_contextgen) || (fxringoff + bytes > FX_RING))
		{
			glBufferData(GL_ARRAY_BUFFER, FX_RING, NULL, GL_STREAM_DRAW);
			fxringvbo = vbofx;
			fxringgen = gl3_contextgen;
			fxringoff = 0;
		}

		p = glMapBufferRange(GL_ARRAY_BUFFER, fxringoff, bytes, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT |
			GL_MAP_INVALIDATE_RANGE_BIT);

		if (p)
		{
			memcpy(p, fxverts, bytes);
			glUnmapBuffer(GL_ARRAY_BUFFER);
		}
		else
		{
			glBufferSubData(GL_ARRAY_BUFFER, fxringoff, bytes, fxverts);
		}

		fxfirst = (GLint)(fxringoff / (GLsizeiptr)sizeof(gl3fxvtx_t));
		fxringoff += bytes;
	}
uploaded:

	if (st->texnum)
	{
		GL3_Bind(st->texnum);
	}

	glUniform1i(u_texmode, st->texnum ? st->texmode : 2);
	if (st->texmode == 3 && st->texnum)
		glUniform3fv(u_fxeye, 1, r_newrefdef.vieworg);
	glUniform1i(u_alphatest, st->alphatest ? 1 : 0);
	glUniform1i(u_fogmode, st->fogmode);

	if (st->fogmode == 1)
	{
		AngleVectors(r_newrefdef.viewangles, forward, right, up);
		glUniform1f(u_fogstart, st->fogstart);
		glUniform1f(u_fogend, st->fogend);
		glUniform4fv(u_fogcolor, 1, st->fogcolor);
		glUniform4f(u_fogplane, forward[0], forward[1], forward[2], -DotProduct(forward, r_newrefdef.vieworg));
	}

	/* GFX-modern: what this batch writes to the emissive target, and the soft particle fade */
	{
		float emis[4], fxlight[4];
		int soft = (st->soft && GL3_Post_DepthReady()) ? st->soft : 0;

		GL3_Post_FxEmis(st->blend, emis);

		if ((st->heatmode == 5) || (st->heatmode == 7) || (st->heatmode == 8))
		{
			emis[0] = emis[1] = emis[2] = emis[3] = 0.0f;
		}
		glUniform4fv(u_emis, 1, emis);
		/* B2: blend 2 is a light; 3, 4 and 5 multiply or darken the light already stored. Sent every batch. */
		GL3_FxLight_Feed(fxlight, st->blend == 2, (st->blend == 3) || (st->blend == 4) || (st->blend == 5));
		glUniform4fv(u_fxlight, 1, fxlight);
		glUniform4f(u_fxmat, st->matrefl, st->matrough, 0, 0);
		glUniform4fv(u_relief, 1, st->relief);
		glUniform4fv(u_liq, 1, st->liq);

		if (st->liq[0] > 0)
		{
			glUniform4f(u_liqeye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2],
				(soft == 4) ? 2.0f : (soft == 3) ? 1.0f : 0.0f);
			glUniform4fv(u_liqrefl, 1, st->liqrefl);
		}

		if (soft)
		{
			GL3_Post_SoftUniforms(u_softp, u_softv, soft);
		}
		else
		{
			glUniform4f(u_softv, 1, 1, 1, 0);
		}

		/* B3: 0 keeps the original sample. Sent every batch so a flame does not boil the next surface. */
		{
			float heat[4];

			if ((st->heatmode == VIEWJET_SHADE) || (st->heatmode == VIEWJET_SMOKE_SHADE))
			{
				heat[0] = (float)st->heatmode;
				heat[2] = heat[3] = 0.0f;
				glUniform3fv(u_fxeye, 1, r_newrefdef.vieworg);
			}
			else if ((st->heatmode == 15) || (st->heatmode == 18) || (st->heatmode == 19))
			{
				/* Cheap level-fire cards do not require B3's scene copy (Low/GLES). */
				heat[0] = (float)st->heatmode;
				heat[2] = heat[3] = 0.0f;
			}
			else
			{
				GL3_FxHeat_Feed(heat, st->heatmode);
			}
			heat[1] = r_newrefdef.time;

			if (u_fxheat != -1)
			{
				glUniform4fv(u_fxheat, 1, heat);
			}
		}
	}

	if (st->ppfog == 2)
	{
		/* the region table of gl3_fog.c */
		GL3_SelectTMU(GL_TEXTURE4);
		glBindTexture(GL_TEXTURE_2D, GL3_Fog_TableTexture());
		GL3_SelectTMU(GL_TEXTURE0);
	}

	if (st->ppfog)
	{
		glUniform4fv(u_pf0, 1, st->pf0);
		glUniform4fv(u_pf1, 1, st->pf1);
		glUniform4fv(u_pf2, 1, st->pf2);
		glUniform4fv(u_pfpl, 5, &st->pfpl[0][0]);
	}
	else
	{
		glUniform4f(u_pf0, 0, 0, 0, 0);
	}

	ApplyBlend(st->blend);

	if (st->depthtest)
	{
		glEnable(GL_DEPTH_TEST);
	}
	else
	{
		glDisable(GL_DEPTH_TEST);
	}

	glDepthMask(st->depthwrite ? GL_TRUE : GL_FALSE);

	if (st->polyoffset)
	{
		glEnable(GL_POLYGON_OFFSET_FILL);
		glPolygonOffset(gl_offsetfactor->value, gl_offsetunits->value);
	}

	if (st->culling)
	{
		glEnable(GL_CULL_FACE);
	}
	else
	{
		glDisable(GL_CULL_FACE);
	}

	if (st->heatmode == 3)
	{
		GL3_FxHeat_Bind(); /* scene colour on the unit the effect shader already samples */
	}

	glDrawArrays(GL_TRIANGLES, fxfirst, numfxverts);
	++gl3_num3Ddraws;
	++gl3_numBufferVtxData;
	numfxverts = 0;

	if (st->polyoffset)
	{
		glDisable(GL_POLYGON_OFFSET_FILL);
	}

	/* back to the state of the translucent pass */
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
}

void
GL3_FX_SetState(const gl3fxstate_t *st)
{
	if (fxstate_valid && !memcmp(st, &fxstate, sizeof(*st)))
	{
		return;
	}

	GL3_FX_Flush();
	fxstate = *st;
	fxstate_valid = true;
}

/* adds a primitive (GL_TRIANGLES, GL_TRIANGLE_FAN or quads as fans) with the current state */
void
GL3_FX_Add(const gl3fxvtx_t *v, int n, GLenum mode)
{
	int i, count;

	if (n < 3)
	{
		return;
	}

	GL3_Draw3DBatchesNow();
	count = (mode == GL_TRIANGLES) ? n : 3 * (n - 2);

	if (numfxverts + count > MAX_FX_VERTS)
	{
		GL3_FX_Flush();
	}

	if (mode == GL_TRIANGLES)
	{
		memcpy(&fxverts[numfxverts], v, n * sizeof(*v));
		numfxverts += n;
		return;
	}

	for (i = 1; i < n - 1; i++)
	{
		fxverts[numfxverts++] = v[0];
		fxverts[numfxverts++] = v[i];
		fxverts[numfxverts++] = v[i + 1];
	}
}

/* ------------------------------------------------------------------
 * light sampling (SPEC-410 Light sampling, export slot 0xa4)
 * ------------------------------------------------------------------ */

static const float (*dirtable)[3];
static int dirtablecount;

void
GL3_SoF_SetDirTable(const float (*table)[3], int count)
{
	dirtable = table;
	dirtablecount = count;
}

#define LIGHTCACHE_MAX 4096 /* corners of the light grid (8 per query) */

typedef struct
{
	int x, y, z, dir;
	vec3_t rgb;
	int lastuse;
} lightcache_t;

static lightcache_t lightcache[LIGHTCACHE_MAX];
static int numlightcache;
static int lightqueries;
static gl3model_t *lightcacheworld;

static void AmbCacheClear(void);

void
GL3_SoF_ClearLightCache(void)
{
	numlightcache = 0;
	lightqueries = 0;
	AmbCacheClear(); /* r_om_ambcube probes: gl3_worldmodel is always mod_known[0], its pointer never told maps apart */
}

/* First surface index hit by the ray (-1 on miss); static light into color. */
static int
LightTrace(mnode_t *node, const vec3_t start, const vec3_t end, vec3_t color)
{
	float front, back, frac;
	int side, i, r;
	cplane_t *plane;
	vec3_t mid;
	msurface_t *surf;

	if (node->contents != CONTENTS_NODE)
	{
		return -1;
	}

	plane = node->plane;
	front = DotProduct(start, plane->normal) - plane->dist;
	back = DotProduct(end, plane->normal) - plane->dist;
	side = front < 0;

	if ((back < 0) == side)
	{
		return LightTrace(node->children[side], start, end, color);
	}

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	r = LightTrace(node->children[side], start, mid, color);

	if (r >= 0)
	{
		return r;
	}

	surf = gl3_worldmodel->surfaces + node->firstsurface;

	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		mtexinfo_t *tex = surf->texinfo;
		int s, t, ds, dt, maps;
		const byte *lightmap;

		if (tex->flags & (SOFSURF_SKY | SOFSURF_WARP | SOFSURF_ALPHA))
		{
			continue;
		}

		/* openMERC: only a face turned towards the probe counts; the underside of a beam just below the eye
		   (ger1 dock) gave its own shadowed lightmap and the view weapon went black */
		if (((surf->flags & SURF_PLANEBACK) != 0) != (side != 0))
		{
			continue;
		}

		s = (int)(DotProduct(mid, tex->vecs[0]) + tex->vecs[0][3]);
		t = (int)(DotProduct(mid, tex->vecs[1]) + tex->vecs[1][3]);

		if ((s < surf->texturemins[0]) || (t < surf->texturemins[1]))
		{
			continue;
		}

		ds = s - surf->texturemins[0];
		dt = t - surf->texturemins[1];

		if ((ds > surf->extents[0]) || (dt > surf->extents[1]))
		{
			continue;
		}

		if (!surf->samples)
		{
			color[0] = color[1] = color[2] = 0;
			return (int)(surf - gl3_worldmodel->surfaces);
		}

		/* step is 16 or 32 on the map, 8 where the re-bake halved the grid */
		ds /= surf->lmstep[0];
		dt /= surf->lmstep[1];

		if ((ds >= surf->lmsize[0]) || (dt >= surf->lmsize[1]))
		{
			continue;
		}

		VectorClear(color);
		lightmap = surf->samples + 3 * (dt * surf->lmsize[0] + ds);

		for (maps = 0; maps < MAX_LIGHTMAPS_PER_SURFACE && surf->styles[maps] != 255; maps++)
		{
			const float *rgb = r_newrefdef.lightstyles ?
				r_newrefdef.lightstyles[surf->styles[maps]].rgb : vec3_origin;
			float keep[3];
			int j;

			VectorCopy(rgb, keep);

			/* the view weapon is sampled at the eye. A lamp layer that is off for the
			   world must stay on here, or the probes 16 units apart stripe the gun */
			{
				extern int GL3_Relight_LampStyle(void);
				int st = GL3_Relight_LampStyle();
				vec3_t eye;

				VectorSubtract(mid, r_newrefdef.vieworg, eye);

				if ((st >= 0) && (surf->styles[maps] == st) && (DotProduct(eye, eye) < (32.0f * 32.0f)))
				{
					VectorSet(keep, 1, 1, 1);
				}
			}

			for (j = 0; j < 3; j++)
			{
				color[j] += lightmap[j] / 255.0f * keep[j] * gl3_modulate_latched;
			}

			lightmap += 3 * surf->lmsize[0] * surf->lmsize[1];
		}

		for (i = 0; i < 3; i++)
		{
			if (color[i] > 1)
			{
				color[i] = 1;
			}
		}

		return (int)(surf - gl3_worldmodel->surfaces);
	}

	return LightTrace(node->children[!side], mid, end, color);
}

static void
StaticLight(const vec3_t p, int dir, vec3_t color)
{
	vec3_t end;

	if ((dir == 255) || !dirtable || (dir >= dirtablecount))
	{
		VectorSet(end, p[0], p[1], p[2] - 2048);
	}
	else
	{
		VectorMA(p, 256, dirtable[dir], end);
	}

	if (LightTrace(gl3_worldmodel->nodes, p, end, color) < 0)
	{
		/* openMERC: a probe along a direction that reaches nothing within 256 units (the open sky outdoors, a wide
		   lift shaft) takes the light of the ground below instead of near black: the view weapon and characters
		   went black in sunny places while they were lit indoors */
		if (dir != 255)
		{
			VectorSet(end, p[0], p[1], p[2] - 2048);

			if (LightTrace(gl3_worldmodel->nodes, p, end, color) >= 0)
			{
				return;
			}
		}

		VectorSet(color, 0.1f, 0.1f, 0.1f);
	}
}

/* the static light at a corner of the 32-unit light grid, cached; false where the corner lies in solid */
static qboolean
CornerLight(int cx, int cy, int cz, int dir, vec3_t color)
{
	int i, free;
	vec3_t q;
	mleaf_t *leaf;

	lightqueries++;

	for (i = 0; i < numlightcache; i++)
	{
		lightcache_t *c = &lightcache[i];

		if ((c->x == cx) && (c->y == cy) && (c->z == cz) && (c->dir == dir))
		{
			c->lastuse = lightqueries;
			VectorCopy(c->rgb, color);
			return c->rgb[0] >= 0;
		}
	}

	VectorSet(q, cx * 32.0f - 4096, cy * 32.0f - 4096, cz * 32.0f - 4096);
	leaf = Mod_PointInLeaf(q, gl3_worldmodel->nodes);

	if (!leaf || (leaf->contents & CONTENTS_SOLID))
	{
		VectorSet(color, -1, -1, -1); /* remembered as solid */
	}
	else
	{
		StaticLight(q, dir, color);
	}

	if (numlightcache > LIGHTCACHE_MAX - 64)
	{
		int j = 0;

		for (i = 0; i < numlightcache; i++)
		{
			if (lightqueries - lightcache[i].lastuse <= 4000)
			{
				lightcache[j++] = lightcache[i];
			}
		}

		numlightcache = j;
	}

	if (numlightcache < LIGHTCACHE_MAX)
	{
		free = numlightcache++;
		lightcache[free].x = cx;
		lightcache[free].y = cy;
		lightcache[free].z = cz;
		lightcache[free].dir = dir;
		lightcache[free].lastuse = lightqueries;
		VectorCopy(color, lightcache[free].rgb);
	}

	return color[0] >= 0;
}

void
GL3_SoF_LightPoint(const vec3_t p, vec3_t color, int dir)
{
	int i, cx, cy, cz;
	dlight_t *dl;

	if (!gl3_worldmodel || !gl3_worldmodel->lightdata)
	{
		VectorSet(color, 1, 1, 1);
		return;
	}

	if (lightcacheworld != gl3_worldmodel)
	{
		lightcacheworld = gl3_worldmodel;
		GL3_SoF_ClearLightCache();
	}

	/* static light: sampled at the corners of the 32-unit grid (cached per corner and direction) and blended
	   trilinearly - one value per cell made a walking character's light step at every cell and lightmap texel edge.
	   Corners inside solid have no light of their own and are left out of the blend */
	{
		float gx = (p[0] + 4096) / 32.0f, gy = (p[1] + 4096) / 32.0f, gz = (p[2] + 4096) / 32.0f;
		float fx, fy, fz, wsum = 0;
		vec3_t acc = {0, 0, 0}, c;
		int k;

		cx = (int)floorf(gx);
		cy = (int)floorf(gy);
		cz = (int)floorf(gz);
		fx = gx - cx;
		fy = gy - cy;
		fz = gz - cz;

		for (k = 0; k < 8; k++)
		{
			int x = cx + (k & 1), y = cy + ((k >> 1) & 1), z = cz + ((k >> 2) & 1);
			float w = ((k & 1) ? fx : 1 - fx) * ((k & 2) ? fy : 1 - fy) * ((k & 4) ? fz : 1 - fz);

			if ((w > 0.0001f) && CornerLight(x, y, z, dir, c))
			{
				VectorMA(acc, w, c, acc);
				wsum += w;
			}
		}

		if (wsum > 0.0001f)
		{
			VectorScale(acc, 1.0f / wsum, color);
		}
		else
		{
			StaticLight(p, dir, color); /* every corner in solid: the point itself */
		}
	}

	/* dynamic lights, then the modulate factor again, clamped */
	for (i = 0, dl = r_newrefdef.dlights; i < r_newrefdef.num_dlights; i++, dl++)
	{
		vec3_t d;
		float add;

		VectorSubtract(p, dl->origin, d);
		add = (dl->intensity - VectorLength(d)) / 256.0f;

		if (add > 0)
		{
			VectorMA(color, add, dl->color, color);
		}
	}

	/* r_om_dynlamps: the bulb the world is using, on this sample too */
	{
		extern void GL3_DynLamps_OnSample(const vec3_t p, vec3_t color);

		GL3_DynLamps_OnSample(p, color);
	}

	for (i = 0; i < 3; i++)
	{
		color[i] *= gl3_modulate_latched;

		if (color[i] > 1)
		{
			color[i] = 1;
		}
	}
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_ambcube: directional ambient light of models
 *
 * The ambient part of a model's light is one colour, the lightmap under its feet. Here the surroundings
 * are seen along the six axes (+x -x +y -y +z -z): the lightmap of the first face hit up to 1024 units away,
 * the light those faces send back. Probes stand on a 32-unit grid (cached), a point blends the eight around
 * it (a probe in solid weighs nothing). Only the shape is kept: the six values divided by the mean
 * brightness of the four horizontal ones, pulled toward 1 by r_om_ambcube (0 off .. 1 full), so the model's
 * sides are as bright as before on average and lighter on the side its surroundings are lit from.
 * ------------------------------------------------------------------ */

#define AMBCACHE_SIZE 4096

typedef struct
{
	int x, y, z;
	int state; /* 0 empty, 1 probed, 2 in solid */
	float rgb[6][3];
#ifndef YQ2_GL3_GLES3
	vec3_t bounce[6];
#endif
} ambprobe_t;

static ambprobe_t ambcache[AMBCACHE_SIZE];
static gl3model_t *ambcacheworld;

static void
AmbCacheClear(void)
{
	memset(ambcache, 0, sizeof(ambcache));
	ambcacheworld = NULL;
}
static cvar_t *r_om_ambcube, *r_om_ambcube_debug;
#ifndef YQ2_GL3_GLES3
static cvar_t *r_om_model_bounce, *ambPreset;
#endif

static const float ambdirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

static const ambprobe_t *
AmbProbe(int x, int y, int z)
{
	unsigned int h = ((unsigned int)x * 73856093u) ^ ((unsigned int)y * 19349663u) ^ ((unsigned int)z * 83492791u);
	ambprobe_t *a = &ambcache[h & (AMBCACHE_SIZE - 1)];
	vec3_t p, end, c;
	float sum[3] = {0, 0, 0};
	int hit[6], nhit = 0, d, k;
	mleaf_t *leaf;

	if (a->state && (a->x == x) && (a->y == y) && (a->z == z))
	{
		return a;
	}

	a->x = x;
	a->y = y;
	a->z = z;
	VectorSet(p, x * 32.0f - 4096, y * 32.0f - 4096, z * 32.0f - 4096);
	leaf = Mod_PointInLeaf(p, gl3_worldmodel->nodes);

	if (!leaf || (leaf->contents & CONTENTS_SOLID))
	{
		a->state = 2;
		return a;
	}

	for (d = 0; d < 6; d++)
	{
		int face;
		VectorMA(p, 1024, ambdirs[d], end);
		face = LightTrace(gl3_worldmodel->nodes, p, end, c);
		hit[d] = face >= 0;
#ifndef YQ2_GL3_GLES3
		/* Cache the local return separately: a sky miss must not inherit it,
		   and changing strength must not invalidate the light probes. */
		VectorClear(a->bounce[d]);
		if (hit[d])
		{
			const msurface_t *surf = gl3_worldmodel->surfaces + face;
			const gl3image_t *image = surf->texinfo->image;
			const cplane_t *plane = surf->plane;
			float cosine = fabsf(plane->normal[d / 2]);
			if (image && image != gl3_notexture && cosine > 0.001f)
			{
				float dist = (DotProduct(p, plane->normal) - plane->dist) / cosine;
				float weight = cosine / (1.0f + dist * dist / (96.0f * 96.0f));
				for (k = 0; k < 3; k++)
					a->bounce[d][k] = weight * c[k] * image->omreflectance[k];
			}
		}
#endif

		if (hit[d])
		{
			VectorCopy(c, a->rgb[d]);

			for (k = 0; k < 3; k++)
			{
				sum[k] += c[k];
			}

			nhit++;
		}
	}

	/* the sky, or nothing within reach: neutral, the mean of what was hit */
	for (d = 0; d < 6; d++)
	{
		if (!hit[d])
		{
			for (k = 0; k < 3; k++)
			{
				a->rgb[d][k] = nhit ? sum[k] / nhit : 1.0f;
			}
		}
	}

	a->state = 1;
	return a;
}

/* the factors for the six axes at p (18 floats, mean brightness 1); false when off or nothing usable */
static qboolean
AmbientCube(const vec3_t p, float *out, qboolean model)
{
	float s, w, wsum = 0, lum = 0, f[3];
	int cx, cy, cz, i, d, k;
#ifndef YQ2_GL3_GLES3
	float strength = 0, bounce[6][3] = {{0}};
#endif

	if (!r_om_ambcube)
	{
		r_om_ambcube = ri.Cvar_Get("r_om_ambcube", "0.7", CVAR_ARCHIVE);
		r_om_ambcube_debug = ri.Cvar_Get("r_om_ambcube_debug", "0", 0);
#ifndef YQ2_GL3_GLES3
		r_om_model_bounce = ri.Cvar_Get("r_om_model_bounce", "-1", CVAR_ARCHIVE);
		ambPreset = ri.Cvar_Get("r_om_preset", "0", 0);
#endif
	}

	/* test aid: +x red, +y green, +z blue, the negative axes dark (2: print the factors of every model instead) */
	if (r_om_ambcube_debug->value == 1)
	{
		static const float dbg[18] = {2, 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, 2, 0.2f, 0.2f, 0.2f, 0.2f,
			0.2f, 0.2f, 2, 0.2f, 0.2f, 0.2f};

		memcpy(out, dbg, sizeof(dbg));
		return true;
	}

	s = Q_clamp(r_om_ambcube->value, 0.0f, 1.0f);

	if ((s <= 0) || !gl3_worldmodel || !gl3_worldmodel->lightdata || !gl3_worldmodel->nodes)
	{
		return false;
	}

#ifndef YQ2_GL3_GLES3
	if (model && (ambPreset->value == 0 || ambPreset->value == 3))
		strength = r_om_model_bounce->value < 0 ? (ambPreset->value == 3 ? 1.0f : 0.0f) :
			Q_clamp(r_om_model_bounce->value, 0.0f, 1.0f);
#endif
	if (ambcacheworld != gl3_worldmodel)
	{
		ambcacheworld = gl3_worldmodel;
		memset(ambcache, 0, sizeof(ambcache));
	}

	f[0] = (p[0] + 4096) / 32;
	f[1] = (p[1] + 4096) / 32;
	f[2] = (p[2] + 4096) / 32;
	cx = (int)floorf(f[0]);
	cy = (int)floorf(f[1]);
	cz = (int)floorf(f[2]);
	f[0] -= cx;
	f[1] -= cy;
	f[2] -= cz;
	memset(out, 0, 18 * sizeof(float));

	for (i = 0; i < 8; i++)
	{
		const ambprobe_t *a = AmbProbe(cx + (i & 1), cy + ((i >> 1) & 1), cz + (i >> 2));

		if (a->state != 1)
		{
			continue;
		}

		w = ((i & 1) ? f[0] : 1 - f[0]) * ((i & 2) ? f[1] : 1 - f[1]) * ((i & 4) ? f[2] : 1 - f[2]);
		w = Q_max(w, 0.0001f);
		wsum += w;

		for (d = 0; d < 6; d++)
		{
			for (k = 0; k < 3; k++)
			{
				out[d * 3 + k] += w * a->rgb[d][k];
			}
#ifndef YQ2_GL3_GLES3
			if (strength > 0)
				VectorMA(bounce[d], w, a->bounce[d], bounce[d]);
#endif
		}
	}

	if (wsum <= 0)
	{
		return false;
	}

	/* the mean of the four horizontal axes: a model is mostly seen from the side, its sides keep their brightness
	   on average (with all six, a bright floor and lamp-lit ceiling darkened the sides one sees) */
	for (d = 0; d < 4; d++)
	{
		lum += (0.3f * out[d * 3] + 0.59f * out[d * 3 + 1] + 0.11f * out[d * 3 + 2]) / wsum;
	}

	lum /= 4;

	if (lum < 0.004f)
	{
		return false;
	}

	for (i = 0; i < 18; i++)
	{
		out[i] = 1 + s * (out[i] / wsum / lum - 1);
		out[i] = Q_clamp(out[i], 0.25f, 2.0f);
	}

#ifndef YQ2_GL3_GLES3
	if (strength > 0)
	{
		/* Broad diffuse lobe: the facing patch and four grazing patches,
		   never the opposite wall. Limit the gain in very dark rooms. */
		vec3_t sum = {0};
		float scale = 1.65f * strength * s / (wsum * (lum + 0.12f));
		for (d = 0; d < 6; d++)
			VectorAdd(sum, bounce[d], sum);
		for (d = 0; d < 6; d++)
		{
			for (k = 0; k < 3; k++)
			{
				float fill = 0.5f * bounce[d][k] + 0.1f * (sum[k] - bounce[d ^ 1][k]);
				out[3*d+k] = Q_min(2.0f, out[3*d+k] + scale * fill);
			}
		}
	}
#endif
	if (r_om_ambcube_debug->value == 2)
	{
		R_Printf(PRINT_ALL, "OMAMB %.0f %.0f %.0f lum %.3f wsum %.3f  +x %.2f -x %.2f +y %.2f -y %.2f +z %.2f -z %.2f\n",
			p[0], p[1], p[2], lum, wsum, out[1], out[4], out[7], out[10], out[13], out[16]);
	}

	return true;
}

qboolean
GL3_SoF_AmbientCube(const vec3_t p, float *out)
{
	return AmbientCube(p, out, true);
}

/* ------------------------------------------------------------------
 * alpha quads (SPEC-412 §8) and quad chains (§9)
 * ------------------------------------------------------------------ */

static vec3_t vforward, vright, vup;
static float effecttotal; /* T: sum of the chain weights of this frame */

/* blend mode of a quad: 1 normal, 2 additive, 3 darkening */
static int
QuadBlend(int flags)
{
	if (flags & SOF_AQ_DARKEN)
	{
		return 3;
	}

	if (flags & SOF_AQ_ADDITIVE)
	{
		return 2;
	}

	return 1;
}

static gl3image_t *
QuadImage(sofalphaquad_t *q)
{
	if (!q->image)
	{
		gl3image_t *image = NULL;

		if (q->texname)
		{
			image = GL3_SoF_FindImage(q->texname, SOFIMG_SPRITE, true);
		}

		q->image = image ? image : GL3_SoF_NoTexture();
	}

	return (gl3image_t *)q->image;
}

/* fog region of a quad (+0x3c: < 0 not computed, 0 none, else region + 1) */
static int
QuadFog(sofalphaquad_t *q)
{
	if (q->fogcache < 0)
	{
		int r = GL3_Fog_RegionOfPoint(q->origin);

		q->fogcache = (r >= 0) ? r + 1 : 0;
	}

	return q->fogcache - 1;
}

/* the colour of a quad as floats (SPEC-412 §8 blend table and lit rule) */
static void
QuadColor(const sofalphaquad_t *q, int blend, const vec3_t light, qboolean lit, float out[4])
{
	float r = q->color[0], g = q->color[1], b = q->color[2], a = q->color[3];

	if (blend != 1)
	{
		float k = a / (255.0f * 255.0f);

		if (lit)
		{
			out[0] = r * light[0] * a / (255.0f * 255.0f);
			out[1] = g * light[1] * a / (255.0f * 255.0f);
			out[2] = b * light[2] * a / (255.0f * 255.0f);
		}
		else
		{
			out[0] = r * k;
			out[1] = g * k;
			out[2] = b * k;
		}

		out[3] = 1;
	}
	else
	{
		if (lit)
		{
			/* bytes trunc(r L) without clamping: values above 255 wrap */
			out[0] = (float)(((int)(r * light[0])) & 255) / 255.0f;
			out[1] = (float)(((int)(g * light[1])) & 255) / 255.0f;
			out[2] = (float)(((int)(b * light[2])) & 255) / 255.0f;
		}
		else
		{
			out[0] = r / 255.0f;
			out[1] = g / 255.0f;
			out[2] = b / 255.0f;
		}

		out[3] = a / 255.0f;
	}
}

/* GFX-modern r_om_fxlight: smoke, dust and other alpha-blended quads the effect left unlit (SPEC-412 lit flag clear)
   take the light at their own position - the lightmap below and the dynamic lights (muzzle flashes, fire) - turned
   into brightness like the world's lightmaps (colour table, overbright), so they are as bright as a white wall
   beside them; they glowed light
   grey in dark rooms. Additive (fire, sparks) and darkening quads emit or absorb, they stay as they are; quads the
   effect lights keep the original rule. r_om_fxlight 0..1 blends from unlit to lit (2: test aid, see below). */
static void
FxLight(const sofalphaquad_t *q, int blend, qboolean lit, float *rgba)
{
	static cvar_t *r_om_fxlight;
	vec3_t light;
	float s, ob;
	int k;

	if (!r_om_fxlight)
	{
		r_om_fxlight = ri.Cvar_Get("r_om_fxlight", "1", CVAR_ARCHIVE);
	}

	s = Q_clamp(r_om_fxlight->value, 0.0f, 1.0f);

	if ((blend != 1) || lit || (s <= 0) || (q->flags & SOF_AQ_DECAL) || (r_newrefdef.rdflags & RDF_IRGOGGLES) ||
		(r_fullbright->value != 0))
	{
		return;
	}

	/* test aid: r_om_fxlight 2 paints the quads this lights red */
	if (r_om_fxlight->value == 2)
	{
		rgba[0] = 1;
		rgba[1] = rgba[2] = 0;
		return;
	}

	GL3_SoF_LightPoint(q->origin, light, 255);
	ob = gl3state.uni3DData.overbrightbits;

	/* as the world shader: the lightmap value through the SoF colour table, then the overbright scale */
	for (k = 0; k < 3; k++)
	{
		int idx = (int)Q_clamp(light[k] * 255.0f + 0.5f, 0.0f, 255.0f);
		float l = Q_clamp(gl3_colortable[idx] / 255.0f * ob, 0.06f, 1.0f);

		rgba[k] *= 1 + s * (l - 1);
	}
}

/*
 * GFX-modern r_om_fxvolume: a camera-facing puff of smoke or dust lit as a ball, not as a flat card. The quad is
 * drawn as a fan around its centre (no diagonal crease where two triangles of a card meet with different corner
 * colours); each of the five points takes the normal of a sphere seen from the eye there (the centre facing the
 * eye, the corners tilted out), and its light is r_om_fxlight's light at the puff turned by that normal: the
 * directional ambient of r_om_ambcube (the side toward a lit wall or the sky lighter) and, signed so the puff's
 * mean light stays the same, the side toward a muzzle flash or a fire brighter, the far side darker. CPU work per
 * puff (one light sample, one ambient cube, the frame's dynamic lights); r_om_fxvolume 0: the flat card.
 */
static cvar_t *r_om_fxvolume;
static void BillboardVerts(const sofalphaquad_t *q, const float rgba[4], gl3fxvtx_t v[4]);

/* the r_om_fxlight conditions: an unlit, alpha-blended effect quad (smoke, dust) that is not a decal */
static qboolean
FxLightApplies(const sofalphaquad_t *q, int blend, qboolean lit)
{
	static cvar_t *r_om_fxlight;

	if (!r_om_fxlight)
	{
		r_om_fxlight = ri.Cvar_Get("r_om_fxlight", "1", CVAR_ARCHIVE);
	}

	return (blend == 1) && !lit && (r_om_fxlight->value == 1) && !(q->flags & SOF_AQ_DECAL) &&
		!(r_newrefdef.rdflags & RDF_IRGOGGLES) && (r_fullbright->value == 0);
}

/* the ambient cube's value along unit normal n (the factors of the six axes weighted by n squared) */
static float
CubeAlong(const float *cube, const vec3_t n, int k)
{
	return n[0] * n[0] * cube[(n[0] >= 0 ? 0 : 1) * 3 + k] + n[1] * n[1] * cube[(n[1] >= 0 ? 2 : 3) * 3 + k] +
		n[2] * n[2] * cube[(n[2] >= 0 ? 4 : 5) * 3 + k];
}

/* the volume fan of billboard q: v[0] the centre, v[1..4] the corners, v[5] the first corner again; false: drawn as
   before (r_om_fxvolume 0 or not such a quad) */
static qboolean
FxVolumeVerts(const sofalphaquad_t *q, int blend, qboolean lit, const float unlit[4], gl3fxvtx_t v[18])
{
	vec3_t light, toeye, dldir[8], dlcol[8], A, B;
	float cube[18], ob;
	float radA, radB, cardC, cardS;
	qboolean hascube;
	qboolean hot;
	qboolean step;
	int i, k, ndl = 0;

	if (!r_om_fxvolume)
	{
		r_om_fxvolume = ri.Cvar_Get("r_om_fxvolume", "1", CVAR_ARCHIVE);
	}

	/* SOF_AQ_VOLUME: a material puff or the armour smoke, a ball even when the global
	   volume switch is off. An additive volume is the flamethrower stream: the same
	   circle, in the card's own colour, not the smoke light. SOF_AQ_NOVOLUME: that
	   same armour smoke stays the original flat card when the look is off. */
	hot = (q->flags & SOF_AQ_VOLUME) && (blend == 2);
	/* Level fire is not additive, so the blend test above misses it and the
	   smoke disk draws instead. Any hot card keeps its tongue. */
	if ((q->flags & SOF_AQ_VOLUME) && (q->engine[0] == OM_FXHEAT_MAGIC) &&
		(q->engine[1] == OM_FXHEAT_HOT) && (q->engine[3] != 7) && (q->engine[3] != 9))
	{
		return false;
	}

	/* A step reuses the flat chip helper, so the dust carries NOVOLUME and
	   draws as a square. smkwht is that step, and only that step. */
	step = (q->flags & SOF_AQ_VOLUME) && q->texname && Q_strcasestr(q->texname, "smkwht");

	if (((q->flags & SOF_AQ_NOVOLUME) && !step) || !(q->flags & SOF_AQ_BILLBOARD) || (q->flags & SOF_AQ_ORIENTED) ||
		((blend != 1) && !hot))
	{
		return false;
	}

	if (!(q->flags & SOF_AQ_VOLUME) && (!r_om_fxvolume->value || !FxLightApplies(q, blend, lit)))
	{
		return false;
	}

	/* Same plane as a card: camera axes, the card's angle, the two radii.
	   A circle, not the four corners, so the sprite is not cut into wedges. */
	VectorCopy(vup, A);
	VectorCopy(vright, B);
	radA = q->v0c[0];
	radB = q->v0c[1];
	/* A flame card is a tall tongue. The fan used that whole box, so the
	   fire became a sun. The ball is the hot core, not the card. */
	if (hot && (q->engine[3] != 7) && (q->engine[3] != 9))
	{
		radA *= 0.38f;
		radB *= 0.38f;
	}
	cardC = q->f18;
	cardS = q->f1c;

	GL3_SoF_LightPoint(q->origin, light, 255);
	hascube = AmbientCube(q->origin, cube, false);
	ob = gl3state.uni3DData.overbrightbits;
	VectorSubtract(r_newrefdef.vieworg, q->origin, toeye);
	VectorNormalize(toeye);

	/* the dynamic lights reaching the puff: their direction and the light GL3_SoF_LightPoint added for them */
	for (i = 0; (i < r_newrefdef.num_dlights) && (ndl < 8); i++)
	{
		const dlight_t *dl = &r_newrefdef.dlights[i];
		vec3_t d;
		float len, add;

		VectorSubtract(dl->origin, q->origin, d);
		len = VectorNormalize(d);
		add = (dl->intensity - len) / 256.0f;

		if (add > 0)
		{
			VectorCopy(d, dldir[ndl]);
			VectorScale(dl->color, add, dlcol[ndl]);
			ndl++;
		}
	}

	/* centre, 16 rim points. The first rim point is repeated afterwards. */
	for (i = 0; i < 17; i++)
	{
		gl3fxvtx_t *o = &v[i];
		vec3_t n;

		o->aux[0] = o->aux[1] = 0;

		if (i == 0)
		{
			VectorCopy(q->origin, o->pos);
			o->st[0] = o->st[1] = 0.5f;
			VectorCopy(toeye, n);
		}
		else
		{
			float ang = (float)(i - 1) * (6.2831853f / 16.0f);
			float u = cosf(ang) * radA;
			float w = sinf(ang) * radB;
			float ka = u * cardC + w * cardS;
			float kb = w * cardC - u * cardS;
			vec3_t out;
			int j;

			for (j = 0; j < 3; j++)
			{
				out[j] = ka * A[j] + kb * B[j];
				o->pos[j] = q->origin[j] + out[j];
			}

			/* Smoke stays one texel. A flame fan needs a real shape, and its
			   shader does not read the sprite, so the white centre cannot spread. */
			if (q->engine[3] == 9)
			{
				o->st[0] = 0.5f + 0.5f * cosf(ang);
				o->st[1] = 0.5f + 0.5f * sinf(ang);
			}
			else
			{
				o->st[0] = o->st[1] = 0.5f;
			}
			VectorNormalize(out);
			/* a sphere's normal at its rim seen from the eye, a little short of edge-on (smoke is soft) */
			for (k = 0; k < 3; k++)
			{
				n[k] = 0.8f * out[k] + 0.6f * toeye[k];
			}

			VectorNormalize(n);
		}

		if (hot)
		{
			/* Yellow core, dark red rim. The rim alpha is 0, so the edge fades
			   instead of cutting a coin of the card's own white. The stream's
			   copy of that was too dim and the jet vanished, so its core stays bright. */
			if ((q->engine[3] == 7) || (q->engine[3] == 9))
			{
				if (i == 0)
				{
					o->rgba[0] = 1.0f;
					o->rgba[1] = 0.55f;
					o->rgba[2] = 0.08f;
					o->rgba[3] = 0.95f;
				}
				else
				{
					o->rgba[0] = 0.25f;
					o->rgba[1] = 0.04f;
					o->rgba[2] = 0.0f;
					o->rgba[3] = 0.15f;
				}
				continue;
			}

			if (i == 0)
			{
				o->rgba[0] = unlit[0] * 0.55f;
				o->rgba[1] = unlit[1] * 0.28f;
				o->rgba[2] = unlit[2] * 0.05f;
				o->rgba[3] = unlit[3] * 0.45f;
			}
			else
			{
				o->rgba[0] = unlit[0] * 0.28f;
				o->rgba[1] = unlit[1] * 0.04f;
				o->rgba[2] = 0.0f;
				o->rgba[3] = 0.0f;
			}
			continue;
		}

		for (k = 0; k < 3; k++)
		{
			float l = light[k] * (hascube ? CubeAlong(cube, n, k) : 1.0f);
			int j, idx;

			for (j = 0; j < ndl; j++)
			{
				l += 0.6f * dlcol[j][k] * DotProduct(n, dldir[j]);
			}

			l = Q_max(l, 0.25f * light[k]);
			idx = (int)Q_clamp(l * 255.0f + 0.5f, 0.0f, 255.0f);
			/* as r_om_fxlight: through the colour table, then the overbright scale */
			o->rgba[k] = unlit[k] * Q_clamp(gl3_colortable[idx] / 255.0f * ob, 0.06f, 1.6f);
		}

		o->rgba[3] = (i == 0) ? unlit[3] : 0.0f;
	}

	v[17] = v[1];
	return true;
}

/* fog settings for drawing a point p of region r with a given blend mode */
static void
SetPointFog(gl3fxstate_t *st, int region, const vec3_t p, int blend)
{
	float color[4];
	float f;

	st->fogmode = 0;

	/* E19 r_om_fogpix: per pixel in the effect shader, any region the view crosses; additive effects only fade */
	if (GL3_Fog_PixOn())
	{
		st->fogmode = ((blend == 2) || (blend == 3)) ? 3 : 2;
		return;
	}

	if (region < 0)
	{
		return;
	}

	f = GL3_Fog_PointFactor(region, p, color);

	if (f <= 0.01f)
	{
		return;
	}

	{
		vec3_t d;

		VectorSubtract(p, r_newrefdef.vieworg, d);
		st->fogmode = 1;
		st->fogstart = 0;
		st->fogend = fabsf(DotProduct(vforward, d)) / f;
	}

	if ((blend == 2) || (blend == 3))
	{
		st->fogcolor[0] = st->fogcolor[1] = st->fogcolor[2] = 0;
		st->fogcolor[3] = 1;
	}
	else
	{
		st->fogcolor[0] = color[0];
		st->fogcolor[1] = color[1];
		st->fogcolor[2] = color[2];
		st->fogcolor[3] = 1;
	}
}

/* billboard corners (SPEC-412 §8): image top row at the -A edge */
static void
BillboardVerts(const sofalphaquad_t *q, const float rgba[4], gl3fxvtx_t v[4])
{
	static const float uv[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
	static const float st[4][2] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
	vec3_t A, B;
	float a = q->v0c[0], b = q->v0c[1], c = q->f18, s = q->f1c;
	int i;

	if (q->flags & SOF_AQ_ORIENTED)
	{
		/* B: the coordinate axis along which |N| is smallest, made perpendicular to N */
		vec3_t n, axis = {0, 0, 0};
		int k = 0;
		float d;

		VectorCopy(q->normal, n);

		if (fabsf(n[1]) < fabsf(n[k]))
		{
			k = 1;
		}

		if (fabsf(n[2]) < fabsf(n[k]))
		{
			k = 2;
		}

		axis[k] = 1;
		d = DotProduct(axis, n);
		VectorMA(axis, -d, n, B);
		VectorNormalize(B);
		CrossProduct(n, B, A);
	}
	else
	{
		VectorCopy(vup, A);
		VectorCopy(vright, B);
	}

	for (i = 0; i < 4; i++)
	{
		float u = uv[i][0] * a, w = uv[i][1] * b;
		float ka = u * c + w * s, kb = w * c - u * s;
		int j;

		for (j = 0; j < 3; j++)
		{
			v[i].pos[j] = q->origin[j] + ka * A[j] + kb * B[j];
		}

		v[i].st[0] = st[i][0];
		v[i].st[1] = st[i][1];
		v[i].aux[0] = v[i].aux[1] = 0;
		memcpy(v[i].rgba, rgba, sizeof(v[i].rgba));
	}
}

/* beam corners (SPEC-412 §8) */
static qboolean
BeamVerts(const sofalphaquad_t *q, const float rgba[4], gl3fxvtx_t v[4])
{
	vec3_t e, d, side;
	float w = q->f18;
	int i;

	VectorSubtract(q->origin, r_newrefdef.vieworg, e);
	VectorSubtract(q->v0c, q->origin, d);
	CrossProduct(e, d, side);

	if (VectorNormalize(side) == 0)
	{
		return false;
	}

	for (i = 0; i < 3; i++)
	{
		v[0].pos[i] = q->origin[i] + w * side[i];
		v[1].pos[i] = q->origin[i] - w * side[i];
		v[2].pos[i] = q->v0c[i] - w * side[i];
		v[3].pos[i] = q->v0c[i] + w * side[i];
	}

	v[0].st[0] = 0; v[0].st[1] = 0;
	v[1].st[0] = 0; v[1].st[1] = 1;
	v[2].st[0] = 1; v[2].st[1] = 1;
	v[3].st[0] = 1; v[3].st[1] = 0;

	for (i = 0; i < 4; i++)
	{
		v[i].aux[0] = v[i].aux[1] = 0;
		memcpy(v[i].rgba, rgba, sizeof(v[i].rgba));
	}

	return true;
}

/* GFX-modern r_om_wetblood: a blood mark (bldglob*, blood_pool*, any sprite named blood or bld) is wet - it writes
   a glossy material to the reflection target (gl3_post.c), so the traced reflection and the lamp glints run over
   it. Before, an alpha-blended mark wrote "no material" and erased the reflectivity of the wall under it. Only for
   normal-blended marks: a modulating pass keeps the material below anyway */
static cvar_t *r_om_wetblood;

static void
DecalMaterial(const sofalphaquad_t *q, const gl3image_t *image, int blend, gl3fxstate_t *st)
{
	const char *n;

	if (!(q->flags & SOF_AQ_DECAL) || (blend != 1) || !image)
	{
		return;
	}

	if (!r_om_wetblood)
	{
		r_om_wetblood = ri.Cvar_Get("r_om_wetblood", "1", CVAR_ARCHIVE);
	}

	if (r_om_wetblood->value <= 0)
	{
		return;
	}

	n = strrchr(image->name, '/');
	n = n ? n + 1 : image->name;

	if (!Q_strncasecmp(n, "bld", 3) || Q_strcasestr(n, "blood"))
	{
		st->matrefl = Q_min(0.45f * r_om_wetblood->value, 1.0f);
		st->matrough = 0.18f;
	}
}

/* GFX-modern r_om_holes: a bullet hole (sprite bhole*, not the glass crack) gets the world's up in its texture axes,
   as BillboardVerts lays the quad: s along sA + cB, t along cA - sB (A, B the plane's axes, c s the rotation) */
static void
DecalRelief(const sofalphaquad_t *q, const gl3image_t *image, gl3fxstate_t *st)
{
	static cvar_t *r_om_holes;
	const char *n;
	vec3_t nn, axis = {0, 0, 0}, A, B, S, T, up;
	float c = q->f18, s = q->f1c, d;
	int k = 0;

	if (!(q->flags & SOF_AQ_DECAL) || !(q->flags & SOF_AQ_ORIENTED) || !image)
	{
		return;
	}

	if (!r_om_holes)
	{
		r_om_holes = ri.Cvar_Get("r_om_holes", "1", CVAR_ARCHIVE);
	}

	n = strrchr(image->name, '/');
	n = n ? n + 1 : image->name;

	if ((r_om_holes->value <= 0) || Q_strncasecmp(n, "bhole", 5) || Q_strcasestr(n, "glass"))
	{
		return;
	}

	VectorCopy(q->normal, nn);
	if (fabsf(nn[1]) < fabsf(nn[k])) k = 1;
	if (fabsf(nn[2]) < fabsf(nn[k])) k = 2;
	axis[k] = 1;
	d = DotProduct(axis, nn);
	VectorMA(axis, -d, nn, B);
	VectorNormalize(B);
	CrossProduct(nn, B, A);

	VectorScale(A, s, S);
	VectorMA(S, c, B, S);
	VectorScale(A, c, T);
	VectorMA(T, -s, B, T);
	VectorNormalize(S);
	VectorNormalize(T);
	/* the light from above, in the mark's plane: full on a wall, none on a floor or a ceiling */
	VectorSet(up, 0, 0, 1);
	VectorMA(up, -nn[2], nn, up);

	st->relief[0] = DotProduct(up, S);
	st->relief[1] = DotProduct(up, T);
	st->relief[2] = Q_clamp(r_om_holes->value, 0.0f, 2.0f);
	st->relief[3] = 0;
}

/* Soft fade is for a puff that sinks into a wall. The signal-flare sprite is a
   few units across and sits on the stick, so that fade wiped the flame out
   and left the smoke, which rises clear of the ground. */
static int
FlareSoft(int blend, qboolean billboard, qboolean depthtest, const gl3image_t *image)
{
	int soft = GL3_Post_SoftMode(blend, billboard, depthtest);

	if (soft && image && Q_strcasestr(image->name, "flare4"))
	{
		return 0;
	}

	return soft;
}

/* B3: the card's axes, the same ones BillboardVerts builds, so the flow is along the card. */
static void
HeatAxes(const sofalphaquad_t *q, vec3_t A, vec3_t B)
{
	if (q->flags & SOF_AQ_ORIENTED)
	{
		vec3_t n, axis = {0, 0, 0};
		int k = 0;
		float d;

		VectorCopy(q->normal, n);

		if (fabsf(n[1]) < fabsf(n[k]))
		{
			k = 1;
		}

		if (fabsf(n[2]) < fabsf(n[k]))
		{
			k = 2;
		}

		axis[k] = 1;
		d = DotProduct(axis, n);
		VectorMA(axis, -d, n, B);
		VectorNormalize(B);
		CrossProduct(n, B, A);
	}
	else
	{
		VectorCopy(vup, A);
		VectorCopy(vright, B);
	}
}

static const char *
HeatName(const sofalphaquad_t *q, const gl3image_t *image)
{
	if (q->texname && q->texname[0])
	{
		return q->texname;
	}

	if (image && image->name[0])
	{
		return image->name;
	}

	return NULL;
}

/* Decals stay the mark that was painted. The client packs the effect's own kind
   (sparkpart is a campfire and a spark; the effect name decides). A packed cold
   cannot become hot from the sprite. An unnamed quad falls back to the sprite. */
static int
HeatKindOf(const sofalphaquad_t *q, const gl3image_t *image)
{
	if (q->flags & SOF_AQ_DECAL)
	{
		return 0;
	}

	if (q->engine[0] == OM_FXHEAT_MAGIC)
	{
		if (q->engine[1] == OM_FXHEAT_SMOKE)
		{
			return 1;
		}

		if (q->engine[1] == OM_FXHEAT_HOT)
		{
			/* A smoke card on a fire effect stays smoke. The effect name is hot,
			   and shading that grey sprite as flame paints a second fire. */
			if (image && image->name[0] && (Q_strcasestr(image->name, "smoke") ||
				Q_strcasestr(image->name, "fume") || Q_strcasestr(image->name, "steam")))
			{
				return 1;
			}

			return 2;
		}

		if (q->engine[1] == OM_FXHEAT_COLD)
		{
			return 0;
		}
	}

	return GL3_FxHeat_Kind(HeatName(q, image));
}

/* Edges of a living card meet the wall. Flare4 stays hard: the soft fade used to wipe that flame. */
static void
HeatSoften(gl3fxstate_t *st, int kind, const gl3image_t *image)
{
	if (!GL3_FxHeat_Active() || (kind < 1) || !st->depthtest)
	{
		return;
	}

	if (image && image->name[0] && Q_strcasestr(image->name, "flare4"))
	{
		return;
	}

	if (!st->soft)
	{
		st->soft = (st->blend == 1) ? 1 : 2;
	}
}

/* UV velocity of this card. A still flame still rises: zero velocity is not "no boil". */
static void
HeatFlow(const sofalphaquad_t *q, float flow[2])
{
	vec3_t vel;

	flow[0] = flow[1] = 0;

	if (q->flags & SOF_AQ_BEAM)
	{
		vec3_t d;
		float len, along = 0;

		VectorSubtract(q->v0c, q->origin, d);
		len = VectorNormalize(d);

		if ((len > 1.0f) && GL3_FxHeat_Velocity(q, vel))
		{
			along = DotProduct(vel, d);
		}

		flow[0] = (fabsf(along) < 12.0f) ? 0.85f : Q_clamp(along / Q_max(len, 1.0f), -2.0f, 2.0f);
		return;
	}

	{
		vec3_t A, B;
		float a, b, va, vb, speed;

		HeatAxes(q, A, B);
		a = Q_max(fabsf(q->v0c[0]), 1.0f);
		b = Q_max(fabsf(q->v0c[1]), 1.0f);

		if (!GL3_FxHeat_Velocity(q, vel) || (VectorLength(vel) < 12.0f))
		{
			va = A[2] * 48.0f;
			vb = B[2] * 48.0f;
		}
		else
		{
			va = DotProduct(vel, A);
			vb = DotProduct(vel, B);
			speed = sqrtf(va * va + vb * vb);

			if (speed < 12.0f)
			{
				va += A[2] * 48.0f;
				vb += B[2] * 48.0f;
			}
		}

		flow[1] = Q_clamp(va / (2.0f * a), -2.0f, 2.0f);
		flow[0] = Q_clamp(vb / (2.0f * b), -2.0f, 2.0f);

		if ((flow[0] == 0.0f) && (flow[1] == 0.0f))
		{
			flow[1] = 0.85f;
		}
	}
}

static void
HeatStamp(const sofalphaquad_t *q, gl3fxvtx_t *v, int n)
{
	float flow[2];
	int i;

	HeatFlow(q, flow);

	for (i = 0; i < n; i++)
	{
		v[i].aux[0] = flow[0];
		v[i].aux[1] = flow[1];
	}
}

/* A column of air over a hot card. It rises in world up, faces the camera, and
   refracts the scene already drawn. The sprite itself is not stretched: stock
   size stays on the card. A dying ember (low alpha) does not heat the air. */
static void
DrawHeatHaze(const sofalphaquad_t *q, const gl3fxstate_t *base)
{
	gl3fxvtx_t v[4];
	gl3fxstate_t st;
	float half, plume, width, a;
	int i;

	if (q->color[3] < 48)
	{
		return;
	}

	if (!GL3_FxHeat_EnsureCopy())
	{
		return;
	}

	half = Q_max(fabsf(q->v0c[0]), fabsf(q->v0c[1]));
	half = Q_max(half, 6.0f);
	/* Tall enough to cross the wall above a floor fire, short of a screen-filling box. */
	plume = Q_clamp(half * 2.6f, 42.0f, 84.0f);
	width = Q_clamp(half * 0.55f, 7.0f, 22.0f);
	a = q->color[3] / 255.0f;

	for (i = 0; i < 4; i++)
	{
		float side = (i == 0 || i == 3) ? -1.0f : 1.0f;
		float up = (i >= 2) ? plume : -half * 0.15f;

		v[i].pos[0] = q->origin[0] + side * width * vright[0];
		v[i].pos[1] = q->origin[1] + side * width * vright[1];
		v[i].pos[2] = q->origin[2] + up;
		v[i].st[0] = (side < 0.0f) ? 0.0f : 1.0f;
		v[i].st[1] = (i >= 2) ? 1.0f : 0.0f;
		v[i].aux[0] = q->origin[2];
		v[i].aux[1] = plume;
		v[i].rgba[0] = v[i].rgba[1] = v[i].rgba[2] = 1.0f;
		v[i].rgba[3] = a;
	}

	st = *base;
	st.heatmode = 3;
	st.blend = 1;
	st.alphatest = false;
	st.depthwrite = false;
	st.depthtest = true;
	st.soft = 1;
	st.texmode = 0;
	st.culling = false;
	GL3_FX_SetState(&st);
	GL3_FX_Add(v, 4, GL_TRIANGLE_FAN);
}

/* om_fxtrace4: actual draw pass, paired with OMFIRESOURCE by quad address.
   No draw/state change; the final add is the original call. */
static void
FireTraceDraw(const sofalphaquad_t *q, const gl3fxstate_t *st, const gl3fxvtx_t *v, int n, GLenum mode)
{
	static cvar_t *trace;
	if (!trace)
		trace = ri.Cvar_Get("om_fxtrace", "0", 0);
	if (trace->value >= 4)
	{
		static int frame = -1;
		static float next;
		static qboolean sample;
		if (frame != gl3_framecount)
		{
			frame = gl3_framecount;
			sample = (trace->value >= 5) || (r_newrefdef.time >= next);
			if (sample)
				next = r_newrefdef.time + 0.1f;
		}
		if (sample)
			Com_Printf("OMFIREPASS frame %d t %.6f q %p tex %s tag %d heat %.1f blend %d n %d mode %u org %.4f %.4f %.4f a %.4f qa %d detail %d auxY %.4f\n",
				gl3_framecount, r_newrefdef.time, (const void *)q, q->texname ? q->texname : "-",
				q->engine[3], (double)st->heatmode, st->blend, n, (unsigned int)mode,
                q->origin[0], q->origin[1], q->origin[2], n > 0 ? v[0].rgba[3] : 0.0, q->color[3],
				(n > 0 && (st->heatmode == 18 || st->heatmode == 19) && v[0].aux[1] > 1.5f),
				(n > 0 && (st->heatmode == 18 || st->heatmode == 19)) ? v[0].aux[1] : 0.0);
	}
	GL3_FX_Add(v, n, mode);
}

static void
HeatDraw(const sofalphaquad_t *q, gl3fxstate_t *st, gl3fxvtx_t *v, int n, int kind, GLenum mode)
{
	int i;
	qboolean detail = false;

	if ((q->engine[0] == OM_FXHEAT_MAGIC) && ((q->engine[3] == 12) || (q->engine[3] == 13)))
	{
		/* Dev-only layer isolation, no simulation changes: bit1 hides tongues,
		   bit2 hides this profile's authored sparks. Off renders both. */
		/* Independent preview switch. The existing passes/geometry stay;
		   aux.y carries only an optional density-detail bit. */
		static cvar_t *layers, *leveldetail;
		if (!leveldetail)
			leveldetail = ri.Cvar_Get("r_om_leveldetail", "0", 0);
#ifndef YQ2_GL3_GLES3
		if (leveldetail->value > 0)
		{
			static cvar_t *preset;
			int quality;
			if (!preset)
				preset = ri.Cvar_Get("r_om_preset", "0", 0);
			quality = (int)preset->value;
			detail = quality == 0 || quality == 2 || quality == 3;
		}
#endif
		if (!layers)
			layers = ri.Cvar_Get("r_om_firelayers", "0", 0);
		if ((int)layers->value & ((q->engine[3] == 12) ? 1 : 2))
			return;
	}

	if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 13) && (n == 4))
	{
		gl3fxstate_t fire = *st;
		vec3_t side = { vright[0], vright[1], 0.0f };
		float size = Q_max(q->v0c[0], q->v0c[1]);
		float overhead = Q_clamp((fabsf(vforward[2]) - 0.65f) / 0.25f, 0.0f, 1.0f);
		overhead = overhead * overhead * (3.0f - 2.0f * overhead);
		VectorNormalize(side);
		for (i = 0; i < 4; i++)
		{
			vec3_t d;
			VectorSubtract(v[i].pos, q->origin, d);
			/* Reorient the density, not the authored card/trajectory. Small
			   sparks retain their sprite footprint; large cards carry folds. */
			v[i].st[0] = 0.5f + DotProduct(d, side) / (2.0f * Q_max(q->v0c[1], 0.1f));
			v[i].st[1] = 0.5f + d[2] / (2.0f * Q_max(q->v0c[0], 0.1f));
			/* World Z collapses across an eye-facing card seen from above.
			   Tilt only the density basis toward camera up, keeping its full
			   soft footprint at the pole and the front/side look unchanged. */
			v[i].st[1] += overhead * (DotProduct(d, vup) - d[2]) /
				(2.0f * Q_max(q->v0c[0], 0.1f));
			v[i].aux[0] = q->engine[2] * 0.618034f;
			v[i].aux[1] = Q_clamp((size - 2.5f) / 5.5f, 0.0f, 1.0f) + (detail ? 2.0f : 0.0f);
			v[i].rgba[3] = q->color[3] / 255.0f;
		}
		/* Additive spark disks fed the same pile into radiance and bloom,
		   hiding all tongues in white. Bounded alpha keeps a yellow core.
		   This local state cannot change another chain or the cvar-off path. */
		fire.blend = 1;
		fire.alphatest = false;
		fire.heatmode = 19;
		fire.soft = st->soft ? 1 : 0;
		SetPointFog(&fire, QuadFog(q), q->origin, 1);
		if (GL3_FxHeat_Active() && (kind == 2) && !(q->flags & SOF_AQ_BATCHED))
			DrawHeatHaze(q, &fire);
		GL3_FX_SetState(&fire);
		FireTraceDraw(q, &fire, v, n, mode);
		return;
	}

	if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 12) && (n == 4))
	{
		vec3_t side = { vright[0], vright[1], 0.0f };
		VectorNormalize(side);
		for (i = 0; i < 4; i++)
		{
			float x = (i == 1 || i == 2) ? 1.0f : -1.0f;
			float y = (i >= 2) ? 1.0f : -1.0f;
			VectorMA(q->origin, x * q->v0c[1], side, v[i].pos);
			v[i].pos[2] += y * q->v0c[0];
			v[i].st[0] = 0.5f + 0.5f * x;
			v[i].st[1] = 0.5f + 0.5f * y;
			v[i].aux[0] = q->normal[0];
			v[i].aux[1] = detail ? 2.0f : 0.0f;
		}
		st->heatmode = 18;
		st->alphatest = false;
		GL3_FX_SetState(st);
		FireTraceDraw(q, st, v, n, mode);
		return;
	}

	/* A volume is a soft ball. Boiling its UVs draws stripes across a puff
	   this large. Fire has no volume flag, so it still boils. */
	if ((q->flags & SOF_AQ_VOLUME) && (kind != 2))
	{
		for (i = 0; i < n; i++)
		{
			v[i].aux[0] = v[i].aux[1] = 0;
		}

		/* The sprite texel is a small pale mark. A flagged flame is the vertex colour. */
		float along = 1.0f;
		int sideon = 0;

		if ((q->engine[2] == 1) || (q->engine[2] == 2))
		{
			along = fabsf(DotProduct(q->normal, vforward));
			sideon = along < 0.50f;
		}

		/* Living cards, not a fixed spindle. The shader is the bright core and dark edge. */


		if ((q->engine[3] == 9) && (q->engine[2] == 0) && (n >= 3) && !sideon)
		{
			static const float zoff[2] = { 0.0f, 8.0f };
			static const float zrad[2] = { 36.0f, 22.0f };
			int d;

			st->heatmode = 15;

			for (d = 0; d < 2; d++)
			{
				gl3fxvtx_t qv[4];
				int i;

				for (i = 0; i < 4; i++)
				{
					float su = (i == 1 || i == 2) ? 1.0f : -1.0f;
					float sv = (i >= 2) ? 1.0f : -1.0f;
					int a;

					for (a = 0; a < 3; a++)
					{
						qv[i].pos[a] = v[0].pos[a] + vright[a] * su * zrad[d] * 0.62f + vup[a] * sv * zrad[d] * 1.25f - vforward[a] * 12.0f + vright[a] * sinf(r_newrefdef.time * 5.0f) * 3.0f;
					}

					qv[i].pos[2] += zoff[d] + 6.0f * sinf(r_newrefdef.time * 6.0f);
					qv[i].st[0] = (su + 1.0f) * 0.5f;
					qv[i].st[1] = (sv + 1.0f) * 0.5f;
					qv[i].rgba[0] = 1.0f;
					qv[i].rgba[1] = (d == 0) ? 0.28f : (d == 1) ? 0.55f : 0.82f;
					qv[i].rgba[2] = 0.05f;
					qv[i].rgba[3] = 1.0f;
				}

				GL3_FX_SetState(st);
				FireTraceDraw(q, st, qv, 4, GL_TRIANGLE_FAN);
			}

			return;
			gl3fxvtx_t rim[18];
			gl3fxstate_t rst = *st;
			int k;

			memcpy(rim, v, sizeof(rim));
			rim[0].rgba[0] = rim[0].rgba[1] = rim[0].rgba[2] = 0.0f;
			rim[0].rgba[3] = 0.0f;

			for (k = 1; k < n && k < 18; k++)
			{
				int a;

				for (a = 0; a < 3; a++)
				{
					rim[k].pos[a] = v[0].pos[a] + (v[k].pos[a] - v[0].pos[a]) * 1.30f;
				}

				rim[k].rgba[0] = 0.10f;
				rim[k].rgba[1] = 0.015f;
				rim[k].rgba[2] = 0.0f;
				rim[k].rgba[3] = 0.40f;
			}

			st->heatmode = 12;

			/* Standing flame. Closed at both ends so it is not a flat card. */
			{
				gl3fxvtx_t tri[6];
				vec3_t up = { 0.0f, 0.0f, 1.0f };
				vec3_t side;
				static const float along[6] = { -11.0f, -5.0f, 1.0f, 7.0f, 12.0f, 16.0f };
				static const float rads[6] = { 4.2f, 7.0f, 7.6f, 5.2f, 2.4f, 0.05f };
				static const float alongv[6] = { 0.02f, 0.22f, 0.42f, 0.62f, 0.82f, 0.98f };
				int ring, a;

				CrossProduct(vforward, up, side);
				VectorNormalize(side);

				for (ring = 0; ring < 5; ring++)
				{
					for (a = 0; a < 16; a++)
					{
						float ang0 = (float)a * ((float)M_PI / 8.0f);
						float ang1 = (float)(a + 1) * ((float)M_PI / 8.0f);
						int t;

						for (t = 0; t < 6; t++)
						{
							int ringi = (t == 2 || t == 3 || t == 5) ? ring + 1 : ring;
							float ang = (t == 1 || t == 4 || t == 5) ? ang1 : ang0;
							float cc = cosf(ang);
							float ss = sinf(ang);
							float ww = along[ringi];
							float rr = rads[ringi] * (1.0f + 0.16f * sinf(ang * 2.0f + (float)ringi));

							rr *= 0.70f + 0.30f * sinf(r_newrefdef.time * 9.0f + ang * 3.0f + ww * 0.3f);
							tri[t] = v[0];
							tri[t].pos[0] = v[0].pos[0] + up[0] * ww + (side[0] * cc + vforward[0] * ss) * rr;
							tri[t].pos[1] = v[0].pos[1] + up[1] * ww + (side[1] * cc + vforward[1] * ss) * rr;
							tri[t].pos[2] = v[0].pos[2] + up[2] * ww + (side[2] * cc + vforward[2] * ss) * rr;
							tri[t].st[0] = 0.5f + 0.62f * cc;
							tri[t].st[1] = alongv[ringi];
							tri[t].rgba[3] = fmaxf(0.55f, 1.0f - rr * 0.035f);
						}

						GL3_FX_SetState(st);
						FireTraceDraw(q, st, tri, 6, GL_TRIANGLES);
					}
				}
			}
			return;
		}
		else
		{
			st->heatmode = 0;
		}

		/* Front is near 0.2 and stays the upright tongue.
		   Side and three-quarter views are above 0.4. */
		if ((q->engine[2] == 1) && (n >= 4))
		{
			vec3_t jet, side;
			float across;
			float cx, cy, cz;
			int k;

			VectorMA(q->normal, -DotProduct(q->normal, vforward), vforward, jet);
			across = VectorNormalize(jet);

			/* Front sits near 0.2. A three-quarter view is near 0.5. */
			if (across > 0.40f)
			{
				static const float offs[5] = { -2.0f, 3.0f, 8.0f, 12.0f, 15.0f };
				static const float rad[5] = { 11.0f, 10.0f, 8.5f, 7.0f, 5.0f };
				int d;

				st->heatmode = 14;
				{
					vec3_t aim;
					VectorCopy(q->normal, aim);
					if (VectorNormalize(aim) < 0.1f)
						VectorCopy(jet, aim);
					if (DotProduct(aim, vforward) < -0.35f)
						VectorScale(aim, -1.0f, aim);
					VectorCopy(aim, jet);
				}

				for (d = 0; d < 5; d++)
				{
					gl3fxvtx_t qv[4];
					vec3_t c;
					int i;

					VectorMA(v[0].pos, offs[d], jet, c);

					for (i = 0; i < 4; i++)
					{
						float su = (i == 1 || i == 2) ? 1.0f : -1.0f;
						float sv = (i >= 2) ? 1.0f : -1.0f;
						int a;

						for (a = 0; a < 3; a++)
						{
							qv[i].pos[a] = c[a] + jet[a] * su * rad[d] * 1.8f + vup[a] * (sv * 0.55f + 0.55f) * rad[d];
						}

						qv[i].st[0] = (su + 1.0f) * 0.5f;
						qv[i].st[1] = (sv + 1.0f) * 0.5f;
						qv[i].rgba[0] = qv[i].rgba[1] = qv[i].rgba[2] = qv[i].rgba[3] = 1.0f;
					}

					GL3_FX_SetState(st);
					FireTraceDraw(q, st, qv, 4, GL_TRIANGLE_FAN);
				}

				return;
				CrossProduct(vforward, jet, side);
				VectorNormalize(side);
				cx = v[0].pos[0];
				cy = v[0].pos[1];
				cz = v[0].pos[2];

				for (k = 1; k < n && k < 18; k++)
				{
					float u = (v[k].st[0] - 0.5f) * 9.0f;
					float w = (v[k].st[1] - 0.5f) * 36.0f;
					int a;

					for (a = 0; a < 3; a++)
					{
						float c = (a == 0) ? cx : (a == 1) ? cy : cz;

						v[k].pos[a] = c + jet[a] * w + side[a] * u;
					}
				}

					/* Tube. The side toward the camera is the bright core. */
					{
						gl3fxvtx_t tri[6];
						static const float along[6] = { -16.0f, -10.0f, -2.0f, 6.0f, 14.0f, 20.0f };
						static const float rads[6] = { 0.4f, 6.0f, 9.0f, 7.0f, 3.2f, 0.4f };
						static const float alongv[6] = { 0.02f, 0.22f, 0.42f, 0.62f, 0.82f, 0.98f };
						int ring, a;

						for (ring = 0; ring < 5; ring++)
						{
							for (a = 0; a < 16; a++)
							{
								float ang0 = (float)a * ((float)M_PI / 8.0f);
								float ang1 = (float)(a + 1) * ((float)M_PI / 8.0f);
								int t;

								for (t = 0; t < 6; t++)
								{
									int ringi = (t == 2 || t == 3 || t == 5) ? ring + 1 : ring;
									float ang = (t == 1 || t == 4 || t == 5) ? ang1 : ang0;
									float cc = cosf(ang);
									float ss = sinf(ang);
									float ww = along[ringi];
									float rr = rads[ringi] * (1.0f + 0.16f * sinf(ang * 2.0f + (float)ringi));

									rr *= 0.70f + 0.30f * sinf(r_newrefdef.time * 9.0f + ang * 3.0f + ww * 0.3f);
									tri[t] = v[0];
									tri[t].pos[0] = v[0].pos[0] + jet[0] * ww + (side[0] * cc + vforward[0] * ss) * rr;
									tri[t].pos[1] = v[0].pos[1] + jet[1] * ww + (side[1] * cc + vforward[1] * ss) * rr;
									tri[t].pos[2] = v[0].pos[2] + jet[2] * ww + (side[2] * cc + vforward[2] * ss) * rr;
									tri[t].st[0] = 0.5f + 0.62f * cc;
									tri[t].st[1] = alongv[ringi];
									tri[t].rgba[3] = fmaxf(0.55f, 1.0f - rr * 0.035f);
								}

								GL3_FX_SetState(st);
								FireTraceDraw(q, st, tri, 6, GL_TRIANGLES);
							}
						}
					}
					return;
				}
				else
				{
					gl3fxvtx_t tri[6];
					vec3_t up = { 0.0f, 0.0f, 1.0f };
					vec3_t face;
					static const float along[6] = { -8.0f, -3.0f, 2.0f, 6.0f, 10.0f, 13.0f };
					static const float rads[6] = { 1.6f, 3.2f, 3.8f, 2.6f, 1.2f, 0.05f };
					static const float alongv[6] = { 0.02f, 0.22f, 0.42f, 0.62f, 0.82f, 0.98f };
					int ring, a;

					st->heatmode = 12;
					CrossProduct(vforward, up, face);
					VectorNormalize(face);

					for (ring = 0; ring < 5; ring++)
					{
						for (a = 0; a < 16; a++)
						{
							float ang0 = (float)a * ((float)M_PI / 8.0f);
							float ang1 = (float)(a + 1) * ((float)M_PI / 8.0f);
							int t;

							for (t = 0; t < 6; t++)
							{
								int ringi = (t == 2 || t == 3 || t == 5) ? ring + 1 : ring;
								float ang = (t == 1 || t == 4 || t == 5) ? ang1 : ang0;
								float cc = cosf(ang);
								float ss = sinf(ang);
								float ww = along[ringi];
								float rr = rads[ringi] * (1.0f + 0.16f * sinf(ang * 2.0f + (float)ringi));

								rr *= 0.70f + 0.30f * sinf(r_newrefdef.time * 9.0f + ang * 3.0f + ww * 0.3f);
								tri[t] = v[0];
								tri[t].pos[0] = v[0].pos[0] + up[0] * ww + (face[0] * cc + vforward[0] * ss) * rr;
								tri[t].pos[1] = v[0].pos[1] + up[1] * ww + (face[1] * cc + vforward[1] * ss) * rr;
								tri[t].pos[2] = v[0].pos[2] + up[2] * ww + (face[2] * cc + vforward[2] * ss) * rr;
								tri[t].st[0] = 0.5f + 0.62f * cc;
								tri[t].st[1] = alongv[ringi];
								tri[t].rgba[3] = fmaxf(0.55f, 1.0f - rr * 0.035f);
							}

							GL3_FX_SetState(st);
							FireTraceDraw(q, st, tri, 6, GL_TRIANGLES);
						}
					}
					return;
				}
			}

		GL3_FX_SetState(st);
		FireTraceDraw(q, st, v, n, mode);
		return;
	}

	if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == VIEWJET_SMOKE_TAG) &&
		(q->flags & SOF_AQ_BILLBOARD))
	{
		st->heatmode = VIEWJET_SMOKE_SHADE; /* independent of B3, including on GLES */
	}
	else if (GL3_FxHeat_Active() && (kind >= 1))
	{
		HeatStamp(q, v, n);

		if ((kind == 2) && (q->flags & SOF_AQ_BILLBOARD) && !(q->flags & SOF_AQ_BATCHED) &&
			(q->engine[3] != 1) && (q->engine[3] != 2))
		{
			DrawHeatHaze(q, st);
		}

		/* Hot billboards keep the stock sprite and are shaded per pixel.
		   Smoke and everything else only boil. A flagged dark flame is
		   painted from its own brightness, so the black square drops out.
		   A stream card darkens toward its own edge. */
		/* The batch kind is the first card. A flame behind a spark would
		   otherwise stay the dark sprite. The flag is on this card. */
		if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[1] == OM_FXHEAT_HOT) &&
			(q->engine[3] == 1) && (q->flags & SOF_AQ_BILLBOARD))
		{
			st->heatmode = 4;
		}
		else if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 2) &&
			(q->flags & SOF_AQ_BILLBOARD))
		{
			st->heatmode = 5;
		}
		else if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 3) &&
			(q->flags & SOF_AQ_BILLBOARD))
		{
			st->heatmode = 6;
		}
		else if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 4) &&
			(q->flags & SOF_AQ_BILLBOARD))
		{
			st->heatmode = 13;
		}
		else if ((q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == 7) &&
			(q->flags & SOF_AQ_BILLBOARD))
		{
			/* Stream cards. A bright core and a dark edge, and not fed to the bloom.
			   The fan is 18 verts: its own colour, not the dark sprite. */
			st->heatmode = (n >= 18) ? 9 : 5;
		}
		else
		{
			st->heatmode = ((kind == 2) && (q->flags & SOF_AQ_BILLBOARD)) ? 2 : 1;
		}
	}
	else
	{
		for (i = 0; i < n; i++)
		{
			v[i].aux[0] = v[i].aux[1] = 0;
		}

		st->heatmode = 0;
	}

	/* Stream only: a dark rim behind the additive core. The core stays the bright jet. */
	if ((st->heatmode == 5) && (q->engine[3] == 7) && (n == 4))
	{
		gl3fxvtx_t rim[4];
		gl3fxstate_t rst = *st;
		vec3_t c = {0, 0, 0};
		int k;

		memcpy(rim, v, sizeof(rim));

		for (k = 0; k < 4; k++)
		{
			VectorAdd(c, rim[k].pos, c);
		}

		VectorScale(c, 0.25f, c);

		for (k = 0; k < 4; k++)
		{
			int a;

			for (a = 0; a < 3; a++)
			{
				rim[k].pos[a] = c[a] + (rim[k].pos[a] - c[a]) * 1.28f;
			}
		}

		rst.heatmode = 8;
		rst.blend = 1;
		rst.alphatest = false;
		GL3_FX_SetState(&rst);
		FireTraceDraw(q, &rst, rim, 4, mode);
	}

	GL3_FX_SetState(st);
	FireTraceDraw(q, st, v, n, mode);
}

/* E2: a screen bound for one finite volume, not a strip drawn end on.
   Project the near/far corners of both ends, then let the fragment ray
   find the actual shape inside. The vertex payload is constant per quad. */
static void
DrawViewJet(sofalphaquad_t *q)
{
	gl3fxvtx_t v[4] = {0};
	gl3fxstate_t st;
	float radius = q->f18, near_clip = r_nearclipdist->value + 0.1f, depth = 1.0e9f;
	float left = 1.0e9f, right = -1.0e9f, bottom = 1.0e9f, top = -1.0e9f;
	int end, corner;

	for (end = 0; end < 2; end++)
	{
		const float *point = end ? q->v0c : q->origin;
		vec3_t rel;
		float x, y, z;
		VectorSubtract(point, r_newrefdef.vieworg, rel);
		x = DotProduct(rel, vright);
		y = DotProduct(rel, vup);
		z = DotProduct(rel, vforward);
		if (z <= near_clip + radius)
		{
			return;
		}
		depth = fminf(depth, z - radius);
		for (corner = -1; corner <= 1; corner += 2)
		{
			float invz = 1.0f / (z + corner * radius);
			left = fminf(left, (x - radius) * invz);
			right = fmaxf(right, (x + radius) * invz);
			bottom = fminf(bottom, (y - radius) * invz);
			top = fmaxf(top, (y + radius) * invz);
		}
	}

	for (corner = 0; corner < 4; corner++)
	{
		float x = (corner == 1 || corner == 2) ? right : left;
		float y = (corner >= 2) ? top : bottom;
		VectorMA(r_newrefdef.vieworg, depth, vforward, v[corner].pos);
		VectorMA(v[corner].pos, depth * x, vright, v[corner].pos);
		VectorMA(v[corner].pos, depth * y, vup, v[corner].pos);
		VectorCopy(q->origin, v[corner].rgba);
		v[corner].rgba[3] = q->color[3] / 255.0f;
		v[corner].st[0] = q->v0c[0];
		v[corner].st[1] = q->v0c[1];
		v[corner].aux[0] = q->v0c[2];
		v[corner].aux[1] = radius;
	}

	GL3_FX_DefaultState(&st);
	SetPointFog(&st, QuadFog(q), q->origin, st.blend);
	st.alphatest = false;
	st.soft = 1;
	st.heatmode = VIEWJET_SHADE;
	GL3_FX_SetState(&st);
	GL3_FX_Add(v, 4, GL_TRIANGLE_FAN);
}

/* one alpha quad drawn alone (SPEC-412 §8) */
static void
DrawAlphaQuad(sofalphaquad_t *q)
{
	gl3fxstate_t st;
	gl3fxvtx_t v[4];
	vec3_t light = {1, 1, 1};
	float rgba[4];
	int blend = QuadBlend(q->flags);
	int kind;
	gl3image_t *image = QuadImage(q);
	qboolean lit = (q->flags & SOF_AQ_LIT) != 0;

	if ((q->flags & SOF_AQ_BEAM) && (q->engine[0] == OM_FXHEAT_MAGIC) && (q->engine[3] == VIEWJET_TAG))
	{
		DrawViewJet(q);
		return;
	}

	if (lit)
	{
		GL3_SoF_LightPoint(q->origin, light, q->lightdir);
	}

	QuadColor(q, blend, light, lit, rgba);
	FxLight(q, blend, lit, rgba);

	GL3_FX_DefaultState(&st);
	st.texnum = image ? image->texnum : 0;
	st.blend = blend;
	st.alphatest = (blend == 1);
	st.polyoffset = (q->flags & SOF_AQ_DECAL) &&
		((gl_offsetfactor->value != 0) || (gl_offsetunits->value != 0));
	DecalMaterial(q, image, blend, &st);
	DecalRelief(q, image, &st);
	SetPointFog(&st, QuadFog(q), q->origin, blend);
	/* GFX-modern: camera-facing smoke, dust and blood fade where they cut into the world */
	st.soft = FlareSoft(blend, (q->flags & SOF_AQ_BILLBOARD) &&
		!(q->flags & (SOF_AQ_ORIENTED | SOF_AQ_DECAL)), st.depthtest, image);
	/* A material puff is a few units across and sits on the face. The view's soft
	   distance fades that whole puff to nothing. It is already clear of the face. */
	if (q->flags & SOF_AQ_VOLUME)
	{
		st.soft = 0;
	}

	kind = HeatKindOf(q, image);
	HeatSoften(&st, kind, image);

	/* GFX-modern r_om_fxvolume: a puff lit as a ball, a fan around its centre */
	{
		gl3fxvtx_t fan[18];
		float unlit[4];

		QuadColor(q, blend, light, lit, unlit);

		if (FxVolumeVerts(q, blend, lit, unlit, fan))
		{
			/* alphatest would clip the fade to the rim and leave a hard edge */
			st.alphatest = false;

			/* Additive light cannot darken the wall. A larger ring behind the
			   core can. The centre of that ring stays clear. */
			if (0 && (q->engine[3] == 9))
			{
				gl3fxvtx_t rim[18];
				gl3fxstate_t rst = st;
				int i;

				memcpy(rim, fan, sizeof(rim));
				rim[0].rgba[0] = rim[0].rgba[1] = rim[0].rgba[2] = 0.0f;
				rim[0].rgba[3] = 0.0f;

				for (i = 1; i < 18; i++)
				{
					int a;

					for (a = 0; a < 3; a++)
					{
						rim[i].pos[a] = fan[0].pos[a] + (fan[i].pos[a] - fan[0].pos[a]) * 1.7f;
					}

					rim[i].rgba[0] = 0.12f;
					rim[i].rgba[1] = 0.02f;
					rim[i].rgba[2] = 0.0f;
					rim[i].rgba[3] = 0.90f;
				}

				rst.blend = 1;
				rst.alphatest = false;
				rst.heatmode = 9;
				GL3_FX_SetState(&rst);
				GL3_FX_Add(rim, 18, GL_TRIANGLE_FAN);
			}

			/* Hot: the vertex colour is the flame. The heat shader would paint the
			   white centre texel across the whole ball. */
			HeatDraw(q, &st, fan, 18, (q->engine[3] == 7) ? 9 : ((blend == 2) ? 0 : kind), GL_TRIANGLE_FAN);
			return;
		}
	}

	if (q->flags & SOF_AQ_BILLBOARD)
	{
		BillboardVerts(q, rgba, v);
	}
	else if (q->flags & SOF_AQ_BEAM)
	{
		if (!BeamVerts(q, rgba, v))
		{
			return;
		}
	}
	else
	{
		return;
	}

	HeatDraw(q, &st, v, 4, kind, GL_TRIANGLE_FAN);
	/* no drawn mark: SPEC-412 §9 rule 7 marks chain members only, and the
	   original leaves quads drawn alone unmarked (seen in the call traces) */
}

static void
DropQuad(sofalphaquad_t *q)
{
	q->flags |= SOF_AQ_HIDDEN;
	q->v0c[0] = q->v0c[1] = 0;
	q->f18 = 0;
}

/* Cull-only bounds for the two gbfire proxies actually emitted by HeatDraw.
   Keep the legacy chain box for sorting, quota weight and light sampling: this
   is not a change to the client's general pre-step I5.2 hand-off. */
static void
ChainCullBounds(const sofquadchain_t *chain, vec3_t mins, vec3_t maxs)
{
	const sofalphaquad_t *q = chain->first;
	static const float zoff[2] = { 0.0f, 8.0f };
	static const float zrad[2] = { 36.0f, 22.0f };
	int d, a;
	VectorCopy(chain->mins, mins);
	VectorCopy(chain->maxs, maxs);
	if (!r_om_fx_visiblequota->value || !q || (chain->count != 1) || q->next ||
		(q->engine[0] != OM_FXHEAT_MAGIC) || (q->engine[3] != 9) || (q->engine[2] != 0) ||
		!(q->flags & SOF_AQ_VOLUME) || !(q->flags & SOF_AQ_BILLBOARD) ||
		(q->flags & (SOF_AQ_BATCHED | SOF_AQ_ORIENTED | SOF_AQ_NOVOLUME)) ||
		!q->texname || Q_stricmp(q->texname, "textures/sprites/gb_fire02"))
		return;
	for (d = 0; d < 2; d++)
	{
		for (a = 0; a < 3; a++)
		{
			float center = q->origin[a] - vforward[a] * 12.0f +
				vright[a] * sinf(r_newrefdef.time * 5.0f) * 3.0f;
			float radius = fabsf(vright[a]) * zrad[d] * 0.62f + fabsf(vup[a]) * zrad[d] * 1.25f;
			if (a == 2)
				center += zoff[d] + 6.0f * sinf(r_newrefdef.time * 6.0f);
			mins[a] = d ? Q_min(mins[a], center - radius) : center - radius;
			maxs[a] = d ? Q_max(maxs[a], center + radius) : center + radius;
		}
	}
}

/* one quad chain (SPEC-412 §9) */
static void
DrawQuadChain(sofquadchain_t *chain)
{
	sofalphaquad_t *first = chain->first, *q;
	gl3fxstate_t st;
	vec3_t light = {1, 1, 1};
	int blend, drop = 0, i, count, kind;
	float F = gl_effectfill->value;
	gl3image_t *image;
	qboolean lit, batched, billboard, prevdrawn;

	if (!first)
	{
		return;
	}

	if (!r_nocull->value)
	{
		vec3_t mins, maxs;
		ChainCullBounds(chain, mins, maxs);
		if (R_CullBox(mins, maxs, frustum))
			return;
	}

	/* level of detail */
	count = chain->count;

	if ((effecttotal > F) && (effecttotal > 0))
	{
		drop = (int)((1.0f - F / effecttotal) * count);

		if (drop < 0)
		{
			drop = 0;
		}

		if (drop > count)
		{
			drop = count;
		}

		if (count == 1)
		{
			if (((float)rand() / ((float)RAND_MAX + 1.0f)) < 1.0f - F / effecttotal)
			{
				first->flags |= SOF_AQ_HIDDEN;
				return;
			}

			drop = 0;
		}
		else
		{
			int pass;

			/* 1st, 3rd, 5th ... then 2nd, 4th ... quad; quads already drawn are kept */
			for (pass = 0; (pass < 2) && (drop > 0); pass++)
			{
				for (q = first, i = 0; q && (drop > 0); q = q->next, i++)
				{
					if (((i & 1) == pass) && !(q->flags & SOF_AQ_DRAWN) && !(q->flags & SOF_AQ_HIDDEN))
					{
						DropQuad(q);
						drop--;
					}
				}
			}
		}
	}

	/* shared settings from the first quad */
	blend = QuadBlend(first->flags);
	image = QuadImage(first);
	lit = (first->flags & SOF_AQ_LIT) != 0;
	batched = (first->flags & SOF_AQ_BATCHED) != 0;
	billboard = (first->flags & SOF_AQ_BILLBOARD) != 0;

	if (lit)
	{
		vec3_t p;

		p[0] = (chain->mins[0] + chain->maxs[0]) * 0.5f;
		p[1] = (chain->mins[1] + chain->maxs[1]) * 0.5f;
		p[2] = chain->maxs[2];
		GL3_SoF_LightPoint(p, light, first->lightdir);
	}

	GL3_FX_DefaultState(&st);
	st.texnum = image ? image->texnum : 0;
	st.blend = blend;
	st.alphatest = (blend == 1);
	st.depthtest = !(first->flags & SOF_AQ_NODEPTH);
	DecalMaterial(first, image, blend, &st);
	DecalRelief(first, image, &st);
	SetPointFog(&st, QuadFog(first), first->origin, blend);
	st.soft = FlareSoft(blend, billboard && !(first->flags & (SOF_AQ_ORIENTED | SOF_AQ_DECAL)),
		st.depthtest, image);

	if (first->flags & SOF_AQ_VOLUME)
	{
		st.soft = 0;
	}

	kind = HeatKindOf(first, image);
	HeatSoften(&st, kind, image);
	st.heatmode = 0;

	GL3_FX_SetState(&st);

	prevdrawn = false;

	for (q = first; q; q = q->next)
	{
		gl3fxvtx_t v[4];
		float rgba[4];

		if ((drop > 0) && prevdrawn && !(q->flags & SOF_AQ_DRAWN))
		{
			DropQuad(q);
			drop--;
			prevdrawn = false;
			continue;
		}

		if (batched)
		{
			QuadColor(first, blend, light, lit, rgba);
		}
		else
		{
			QuadColor(q, QuadBlend(q->flags) == blend ? blend : QuadBlend(q->flags), light,
				(q->flags & SOF_AQ_LIT) != 0, rgba);
		}

		FxLight(q, blend, batched ? lit : ((q->flags & SOF_AQ_LIT) != 0), rgba);

		if (billboard && (q->flags & SOF_AQ_VOLUME))
		{
			gl3fxvtx_t fan[18];
			float unlit[4];
			int qb = QuadBlend(q->flags);
			qboolean ql = (q->flags & SOF_AQ_LIT) != 0;
			qboolean keep = st.alphatest;

			QuadColor(q, qb, light, ql, unlit);

			if (FxVolumeVerts(q, qb, ql, unlit, fan))
			{
				st.alphatest = false;
				HeatDraw(q, &st, fan, 18, (qb == 2) ? 0 : kind, GL_TRIANGLE_FAN);
				st.alphatest = keep;
				prevdrawn = true;
				continue;
			}
		}

		if (billboard)
		{
			if (batched)
			{
				/* one triangle per quad: origin, origin + a U, origin + b R */
				for (i = 0; i < 3; i++)
				{
					v[0].pos[i] = q->origin[i];
					v[1].pos[i] = q->origin[i] + q->v0c[0] * vup[i];
					v[2].pos[i] = q->origin[i] + q->v0c[1] * vright[i];
				}

				v[0].st[0] = 0; v[0].st[1] = 0;
				v[1].st[0] = 0; v[1].st[1] = 1.25f;
				v[2].st[0] = 1.25f; v[2].st[1] = 0;

				for (i = 0; i < 3; i++)
				{
					memcpy(v[i].rgba, rgba, sizeof(rgba));
				}

				HeatDraw(q, &st, v, 3, kind, GL_TRIANGLES);
			}
			else
			{
				gl3fxvtx_t fan[18];
				float unlit[4];
				int qb = (QuadBlend(q->flags) == blend) ? blend : QuadBlend(q->flags);
				qboolean ql = (q->flags & SOF_AQ_LIT) != 0;

				/* GFX-modern r_om_fxvolume: a puff of a smoke trail lit as a ball */
				QuadColor(q, qb, light, ql, unlit);

				if ((qb == blend) && FxVolumeVerts(q, blend, ql, unlit, fan))
				{
					qboolean keep = st.alphatest;

					/* alphatest would clip the fade to the rim and leave a hard edge.
					   The next card in this chain keeps the test it had. */
					st.alphatest = false;
					HeatDraw(q, &st, fan, 18, (q->engine[3] == 7) ? 9 : ((blend == 2) ? 0 : kind), GL_TRIANGLE_FAN);
					st.alphatest = keep;
				}
				else
				{
					BillboardVerts(q, rgba, v);
					HeatDraw(q, &st, v, 4, kind, GL_TRIANGLE_FAN);
				}
			}
		}
		else if (BeamVerts(q, rgba, v))
		{
			HeatDraw(q, &st, v, 4, kind, GL_TRIANGLE_FAN);
		}

		q->flags |= SOF_AQ_DRAWN;
		prevdrawn = true;
	}
}

/* ------------------------------------------------------------------
 * the sorted translucent pass (SPEC-412 §10)
 * ------------------------------------------------------------------ */

enum
{
	ITEM_ENTITY,
	ITEM_QUAD,
	ITEM_CHAIN,
	ITEM_SURFACE
};

typedef struct
{
	float key;
	int kind;
	void *ptr;
	entity_t *ent;
} sortitem_t;

#define MAX_SORT_ITEMS (SOF_MAX_ENTITIES + SOF_MAX_ALPHAQUADS + SOF_MAX_QUADCHAINS + 4096)

static sortitem_t sortitems[MAX_SORT_ITEMS];
static int numsortitems;

/* translucent world surfaces collected while drawing the world */
#define MAX_ALPHA_SURFACES 4096
static msurface_t *alphasurfs[MAX_ALPHA_SURFACES];
static entity_t *alphasurfents[MAX_ALPHA_SURFACES];
static int numalphasurfs;

void
GL3_FX_AddAlphaSurface(msurface_t *surf, entity_t *ent)
{
	if (numalphasurfs < MAX_ALPHA_SURFACES)
	{
		alphasurfs[numalphasurfs] = surf;
		alphasurfents[numalphasurfs] = ent;
		numalphasurfs++;
	}
}

void
GL3_FX_BeginFrame3D(void)
{
	numalphasurfs = 0;
	effecttotal = 0;
	GL3_FxHeat_BeginFrame();
	GL3_Glass_BeginFrame();
	AngleVectors(r_newrefdef.viewangles, vforward, vright, vup);
}

static void
AddItem(float key, int kind, void *ptr, entity_t *ent)
{
	if (numsortitems < MAX_SORT_ITEMS)
	{
		sortitems[numsortitems].key = key;
		sortitems[numsortitems].kind = kind;
		sortitems[numsortitems].ptr = ptr;
		sortitems[numsortitems].ent = ent;
		numsortitems++;
	}
}

static int
CompareItems(const void *a, const void *b)
{
	float ka = ((const sortitem_t *)a)->key, kb = ((const sortitem_t *)b)->key;

	return (ka < kb) ? 1 : (ka > kb) ? -1 : 0; /* largest key first */
}

static float
DistSq(const vec3_t a, const vec3_t b)
{
	vec3_t d;

	VectorSubtract(a, b, d);
	return DotProduct(d, d);
}

/* alpha quads that passed the collection test this frame (r_speeds 1 "qp", SPEC-AMEND-006 I4c.4) */
int gl3_c_alphaquads;

/*
 * A quad whose leaf is set is drawn only if that leaf's first listed surface was
 * marked by this frame's world walk (PVS, frustum, areas); for a leaf without
 * surfaces the first surface listed after it in the shared list decides
 * (SPEC-412 §10 Collection item 1, SPEC-AMEND-006 I4c.4).
 */
static qboolean
QuadLeafVisible(const sofalphaquad_t *q)
{
	mleaf_t *leaf;
	msurface_t **mark;

	if ((q->leaf < 0) || !gl3_worldmodel || (q->leaf >= gl3_worldmodel->numleafs))
	{
		return true;
	}

	leaf = &gl3_worldmodel->leafs[q->leaf];
	mark = leaf->firstmarksurface;

	if (!mark || (mark < gl3_worldmodel->marksurfaces) ||
		(mark >= gl3_worldmodel->marksurfaces + gl3_worldmodel->nummarksurfaces) || !*mark)
	{
		return false;
	}

	return (*mark)->visframe == gl3_framecount;
}

/* vertex-lit translucent world surface (SPEC-410 Alpha surfaces) */
static void
DrawAlphaSurface(msurface_t *surf, entity_t *ent)
{
	extern int c_brush_polys;
	gl3image_t *image;
	gl3fxstate_t st;
	glpoly_t *p;
	float scroll[2] = {0, 0};
	int region;

	c_brush_polys++; /* I4c: r_speeds 1 "wp" counts world alpha surfaces (SPEC-AMEND-006 I4c.4) */

	if ((surf->flags & SURF_DRAWTURB) && gl3_worldmodel && (gl3_worldmodel->bspversion == BSPVERSION_SOF))
	{
		/* I4c: SoF liquids with blending (SPEC-410 Liquids, Alpha surfaces) */
		GL3_FX_Flush();
		GL3_Liquid_Draw(surf, ent, true, GL3_Fog_HardwareRegion(surf));
		GL3_Fog_DrawSurfaceNow(surf); /* I4c: the face's fog overlay right after it */
		return;
	}

	if (surf->flags & SURF_DRAWTURB)
	{
		/* liquids keep the I0 warp shader; alpha blending from the batch */
		gl3drawCmd_t cmd = GL3_CreateDrawCmd();

		GL3_FX_Flush();
		cmd.texnum = GL3_SoF_TextureAnimation(surf->texinfo, ent ? ent->frame : (int)(GL3_GameTime() * 2))->texnum;
		cmd.flags |= DCFlag_Blend | DCFlag_DisableDepthMask;
		cmd.alpha = 1.0f;

		if (ent && (ent->model != (struct model_s *)gl3_worldmodel))
		{
			GL3_RotateForEntity(ent, &cmd);
		}

		GL3_EmitWaterPolys(surf, cmd);
		GL3_Draw3DBatchesNow();
		return;
	}

	image = GL3_SoF_TextureAnimation(surf->texinfo, (ent && ent->frame) ? ent->frame : (int)(GL3_GameTime() * 2));

	/* GFX-modern r_om_glass: a pane of glass as see-through glass */
	if (GL3_Glass_Draw(surf, image, NULL, GL3_Fog_HardwareRegion(surf)))
	{
		GL3_Fog_DrawSurfaceNow(surf);
		return;
	}

	if (surf->texinfo->flags & SOFSURF_FLOWING)
	{
		int value = surf->texinfo->value;
		short vs = (short)((value >> 16) & 0xFFFF), vt = (short)(value & 0xFFFF);

		scroll[0] = vs * GL3_GameTime() * 0.01f;
		scroll[1] = vt * GL3_GameTime() * 0.01f;
	}

	GL3_FX_DefaultState(&st);
	st.texnum = image->texnum;
	st.blend = 1;
	st.alphatest = true;
	/* I4c: gl_fogmode 1 linear fog of the face's region (SPEC-410 Fog regions) */
	GL3_Fog_SetHardwareFxState(GL3_Fog_HardwareRegion(surf), &st);
	GL3_FX_SetState(&st);

	for (p = surf->polys; p; p = p->chain)
	{
		gl3fxvtx_t v[64];
		int i, n = p->numverts > 64 ? 64 : p->numverts;

		for (i = 0; i < n; i++)
		{
			vec3_t light;

			VectorCopy(p->vertices[i].pos, v[i].pos);
			v[i].st[0] = p->vertices[i].texCoord[0] - scroll[0];
			v[i].st[1] = p->vertices[i].texCoord[1] - scroll[1];
			GL3_SoF_LightPoint(p->vertices[i].pos, light, 255);
			v[i].rgba[0] = light[0];
			v[i].rgba[1] = light[1];
			v[i].rgba[2] = light[2];
			v[i].rgba[3] = 1;
		}

		GL3_FX_Add(v, n, GL_TRIANGLE_FAN);
	}

	/* I4c: the face's fog overlay right after it (SPEC-410 Alpha surfaces) */
	GL3_FX_Flush();
	GL3_Fog_DrawSurfaceNow(surf);
	(void)region;
}

/* the placeholder of SPEC-411 §9 */
static void
DrawNullModel(entity_t *e)
{
	gl3fxstate_t st;
	gl3fxvtx_t v[6];
	vec3_t light, fwd, right, up;
	int i, k;

	if (e->flags & SOF_RF_FULLBRIGHT)
	{
		VectorSet(light, 1, 1, 1);
	}
	else
	{
		GL3_SoF_LightPoint(e->origin, light, 255);
	}

	/* yaw about Z, -pitch about Y, -roll about X: the angle vectors of (-pitch, yaw, -roll) */
	{
		vec3_t a = {-e->angles[0], e->angles[1], -e->angles[2]};

		AngleVectors(a, fwd, right, up);
	}

	GL3_FX_DefaultState(&st);
	st.blend = 0;
	st.alphatest = false;
	st.depthwrite = true;
	GL3_FX_SetState(&st);

	for (k = 0; k < 2; k++)
	{
		float z = k ? 16.0f : -16.0f;

		for (i = 0; i < 6; i++)
		{
			float lx, ly, lz;
			int j;

			if (i == 0)
			{
				lx = ly = 0;
				lz = z;
			}
			else
			{
				int idx = k ? (5 - i) : (i - 1);

				lx = 16.0f * cosf(idx * (float)M_PI / 2);
				ly = 16.0f * sinf(idx * (float)M_PI / 2);
				lz = 0;
			}

			for (j = 0; j < 3; j++)
			{
				v[i].pos[j] = e->origin[j] + lx * fwd[j] - ly * right[j] + lz * up[j];
			}

			v[i].st[0] = v[i].st[1] = 0;
			v[i].rgba[0] = light[0];
			v[i].rgba[1] = light[1];
			v[i].rgba[2] = light[2];
			v[i].rgba[3] = 1;
		}

		GL3_FX_Add(v, 6, GL_TRIANGLE_FAN);
	}
}

#include "gl3_armory.h"

/* hook for package I4b: Ghoul model drawing through the Ghoul system (SPEC-411 §5) */
extern void GL3_Ghoul_DrawEntity(entity_t *e, sofentity_t *se); /* I4b: gl3_ghoul.c */

static void
DrawGhoulEntity(entity_t *e, sofentity_t *se)
{
	/* gm_cargo: unmodified Ghoul fallback for clients without the optional asset. */
	if ((e->flags & 0x20000000) && GL3_DrawSurvivalMesh(e, true))
		return;
	GL3_Ghoul_DrawEntity(e, se); /* I4b */
}

/* GFX-modern r_om_mirror: the Ghoul models of the view (characters, the player's own body, props) into the mirror image
   being drawn; not the view weapon */
void
GL3_FX_DrawGhoulMirrored(void)
{
	int i;

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *e = &r_newrefdef.entities[i];

		if (!(e->flags & SOF_RF_GHOUL) || (e->flags & SOF_RF_WEAPONMODEL))
		{
			continue;
		}

		GL3_FX_Flush();
		DrawGhoulEntity(e, (gl3_sofframe.active && (i < gl3_sofframe.num_entities)) ? gl3_sofframe.entities[i] : NULL);
	}

	GL3_FX_Flush();
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

#include "gl3_sentry.h"
#include "gl3_fort.h"

static void
DrawEntity(entity_t *e, int index)
{
	sofentity_t *se = (gl3_sofframe.active && (index < gl3_sofframe.num_entities)) ?
		gl3_sofframe.entities[index] : NULL;

	GL3_FX_Flush();

	if (e->flags & SOF_RF_GHOUL)
	{
		/* GFX-modern r_om_ssao: the view weapon is marked in the stencil and gets no occlusion */
		GL3_Post_MarkWeapon((e->flags & SOF_RF_WEAPONMODEL) != 0);
		DrawGhoulEntity(e, se);
		GL3_Post_MarkWeapon(false);
	}
	else if (e->flags & RF_OM_SENTRY)
	{
		if (e->frame >= 210) GL3_DrawFort(e);
		else GL3_DrawSentry(e);
	}
	else if (e->flags == RF_OM_BRASS)
	{
		GL3_DrawBrass(e);
	}
	else if (e->flags & RF_OM_ARMORY)
	{
		GL3_DrawSurvivalMesh(e, e->frame > 0); /* rack = 0, spent case = 1..18 */
	}
	else if (!e->model)
	{
		DrawNullModel(e);
	}
	else if (((gl3model_t *)e->model)->type == mod_brush)
	{
		glDepthMask(GL_TRUE);
		GL3_DrawBrushModel(e, (gl3model_t *)e->model);
		GL3_Draw3DBatchesNow();
	}

	GL3_FX_Flush();
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_BLEND);
}

/* Solid models before the screen fog (gl3_main.c). The sorted pass still draws the view weapon
   and everything that does not write a surface under the fog: quads, chains, translucent faces. */
static qboolean solidsbeforefog;

qboolean
GL3_FX_DrawCoveredEntities(void)
{
	int i;

	qboolean fog = GL3_Fog_PixOn();

	solidsbeforefog = false;

	/* Without the screen pass these models keep the fog in their own shader. They are still drawn here when
	   occlusion runs, so the multiply hits them and not the smoke that follows. */
	if ((!fog && !GL3_Post_SSAOActive() && !(r_newrefdef.rdflags & RDF_MIST_MASK)) ||
	    !gl3post.active || !gl3_sofframe.active || !r_drawentities->value)
	{
		return false;
	}

	if (fog)
	{
		GL3_Fog_ScreenCovers(true);
	}

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *e = &r_newrefdef.entities[i];

		if (e->flags & SOF_RF_WEAPONMODEL)
		{
			continue;
		}

		DrawEntity(e, i);
	}

	if (fog)
	{
		GL3_Fog_ScreenCovers(false);
	}

	GL3_FX_Flush();
	GL3_Draw3DBatchesNow();
	solidsbeforefog = true;
	return true;
}

void
GL3_FX_SortedPass(void)
{
	int i;
	float nearsq = r_nearclipdist->value * r_nearclipdist->value;
	float farsq = r_farclipdist->value * r_farclipdist->value;

	numsortitems = 0;
	gl3_c_alphaquads = 0;
	GL3_Draw3DBatchesNow();
	/* opaque world and solid models only. Smoke, alpha faces and the weapon are drawn below this. */
	GL3_Post_SSAO();

	/* alpha quads; 0x0040 quads are drawn at once, in submission order */
	if (gl3_sofframe.active)
	{
		for (i = 0; i < gl3_sofframe.num_alphaquads; i++)
		{
			sofalphaquad_t *q = gl3_sofframe.alphaquads[i];

			if (!q || !QuadLeafVisible(q))
			{
				continue;
			}

			gl3_c_alphaquads++;

			if (q->flags & SOF_AQ_IMMEDIATE)
			{
				DrawAlphaQuad(q);
				continue;
			}

			AddItem(DistSq(q->origin, r_newrefdef.vieworg), ITEM_QUAD, q, NULL);
		}

		/* quad chains: key, weight / sqrt(key), total T */
		for (i = 0; i < gl3_sofframe.num_quadchains; i++)
		{
			sofquadchain_t *c = gl3_sofframe.quadchains[i];
			float key;
			vec3_t cullmins, cullmaxs;
			qboolean culled = false;

			if (!c || !c->first)
			{
				continue;
			}

			if (r_om_fx_visiblequota->value || (gl_showeffectfill->value >= 2))
			{
				ChainCullBounds(c, cullmins, cullmaxs);
				culled = R_CullBox(cullmins, cullmaxs, frustum);
			}

			if (c->first->flags & SOF_AQ_NODEPTH)
			{
				key = nearsq;
			}
			else
			{
				vec3_t d;
				int j;

				for (j = 0; j < 3; j++)
				{
					float a = c->mins[j] - r_newrefdef.vieworg[j];
					float b = c->maxs[j] - r_newrefdef.vieworg[j];

					d[j] = (fabsf(a) < fabsf(b)) ? a : b;
				}

				key = DotProduct(d, d);
			}

			if (gl_showeffectfill->value >= 2)
			{
				const sofalphaquad_t *q = c->first;
				int nodes = 0;
				for (; q && (nodes < SOF_MAX_ALPHAQUADS); q = q->next)
					nodes++;
				Com_Printf("OMFXQUOTA frame %d t %.6f i %d tex %s count %d nodes %d trunc %d raw %.9g key %.9g norm %.9g fov %.6f %.6f nocull %.0f cull %d center_cull %d box %.6f %.6f %.6f %.6f %.6f %.6f org %.6f %.6f %.6f size %.6f %.6f flags %04x tag %d drawbox %.6f %.6f %.6f %.6f %.6f %.6f legacy_cull %d policy %.0f\n",
					gl3_framecount, r_newrefdef.time, i, c->first->texname ? c->first->texname : "(null)",
					c->count, nodes, q != NULL, c->weight, key, (key > 0) ? c->weight / sqrtf(key) : c->weight,
					r_newrefdef.fov_x, r_newrefdef.fov_y, r_nocull->value,
					culled, R_CullBox(c->first->origin, c->first->origin, frustum),
					c->mins[0], c->mins[1], c->mins[2], c->maxs[0], c->maxs[1], c->maxs[2],
					c->first->origin[0], c->first->origin[1], c->first->origin[2],
					c->first->v0c[0], c->first->v0c[1], c->first->flags, c->first->engine[3],
					cullmins[0], cullmins[1], cullmins[2], cullmaxs[0], cullmaxs[1], cullmaxs[2],
					R_CullBox(c->mins, c->maxs, frustum), r_om_fx_visiblequota->value);
			}
			/* Do not charge work DrawQuadChain already rejects. Mode0 is SPEC-412. */
			if (r_om_fx_visiblequota->value && !r_nocull->value && culled)
				continue;
			c->weight = (key > 0) ? c->weight / sqrtf(key) : c->weight;
			effecttotal += c->weight;
			AddItem(key, ITEM_CHAIN, c, NULL);
		}

		if (gl_showeffectfill->value)
		{
			Com_Printf("Fill used is %f\n", effecttotal);
		}
	}

	/* translucent world surfaces */
	for (i = 0; i < numalphasurfs; i++)
	{
		msurface_t *s = alphasurfs[i];
		glpoly_t *p;
		float best = farsq;

		for (p = s->polys; p; p = p->chain)
		{
			int j;

			for (j = 0; j < p->numverts; j++)
			{
				float d = DistSq(p->vertices[j].pos, r_newrefdef.vieworg);

				if (d < best)
				{
					best = d;
				}
			}
		}

		AddItem(best, ITEM_SURFACE, s, alphasurfents[i]);
	}

	/* entities of a SoF frame (Quake II frames draw them before this pass) */
	if (gl3_sofframe.active && r_drawentities->value)
	{
		for (i = 0; i < r_newrefdef.num_entities; i++)
		{
			entity_t *e = &r_newrefdef.entities[i];
			float key;

			if (e->flags & SOF_RF_WEAPONMODEL)
			{
				key = 0;
			}
			else if (e->model && !(e->flags & SOF_RF_GHOUL) &&
				(((gl3model_t *)e->model)->type == mod_brush))
			{
				gl3model_t *m = (gl3model_t *)e->model;
				vec3_t c;
				int j;

				for (j = 0; j < 3; j++)
				{
					c[j] = e->origin[j] + (m->mins[j] + m->maxs[j]) * 0.5f;
				}

				key = DistSq(c, r_newrefdef.vieworg);
			}
			else
			{
				key = DistSq(e->origin, r_newrefdef.vieworg);
			}

			AddItem(key, ITEM_ENTITY, (void *)(intptr_t)i, e);
		}
	}

	qsort(sortitems, numsortitems, sizeof(sortitems[0]), CompareItems);

	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask(GL_FALSE);

	for (i = 0; i < numsortitems; i++)
	{
		sortitem_t *it = &sortitems[i];

		switch (it->kind)
		{
			case ITEM_QUAD:
				DrawAlphaQuad((sofalphaquad_t *)it->ptr);
				break;
			case ITEM_CHAIN:
				GL3_FX_Flush();
				DrawQuadChain((sofquadchain_t *)it->ptr);
				GL3_FX_Flush();
				break;
			case ITEM_SURFACE:
				DrawAlphaSurface((msurface_t *)it->ptr, it->ent);
				break;
			case ITEM_ENTITY:
				/* already drawn, under the screen fog; the weapon is not */
				if (solidsbeforefog && !(it->ent->flags & SOF_RF_WEAPONMODEL))
				{
					break;
				}

				DrawEntity(it->ent, (int)(intptr_t)it->ptr);
				break;
		}
	}

	GL3_FX_Flush();
	GL3_Draw3DBatchesNow();

	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);

	if (gl3_sofframe.active && gl3_sofframe.fd)
	{
		gl3_sofframe.fd->scratch = NULL;
	}

	numalphasurfs = 0;
}

/* ------------------------------------------------------------------
 * full-screen overlays of the 3D view (SPEC-412 §11)
 * ------------------------------------------------------------------ */

static GLuint noisetex;
static float nvtime;
static qboolean nvhavetex;

/* vid_restart: the noise texture is a name of the old context (it overwrote and later deleted an unrelated new
   texture) */
void
GL3_FX_NightVisionShutdown(void)
{
	if (noisetex)
	{
		glDeleteTextures(1, &noisetex);
	}

	noisetex = 0;
	nvhavetex = false;
	nvtime = 0;
}
static qboolean nvbright;


static int
IRand(int lo, int hi)
{
	return lo + (int)((hi - lo + 1) * ((float)rand() / ((float)RAND_MAX + 1.0f)));
}

static float
FRand(float lo, float hi)
{
	return lo + (hi - lo) * ((float)rand() / (float)RAND_MAX);
}

static void
NightVisionTexture(void)
{
	static byte data[64 * 64 * 3];
	float m = 1.0f;
	int i;

	nvbright = (IRand(0, 10) == 0);

	if (nvtime < 2)
	{
		m = (nvtime <= 1.5f) ? nvtime : 3.0f - nvtime;
	}

	for (i = 0; i < 64 * 64; i++)
	{
		int r, g, b;

		if (nvbright)
		{
			r = 0;
			g = IRand(220, 255);
			b = 0;
		}
		else
		{
			r = 40;
			g = IRand(160, 210);
			b = 40;
		}

		if (nvtime < 2)
		{
			r = (int)(r * m);
			b = (int)(b * m);
			g = (int)(g * m);

			if (g > 255)
			{
				g = IRand(230, 255);
			}

			if (r > 255)
			{
				r = 255;
			}

			if (b > 255)
			{
				b = 255;
			}
		}

		data[i * 3 + 0] = r;
		data[i * 3 + 1] = g;
		data[i * 3 + 2] = b;
	}

	if (!noisetex)
	{
		glGenTextures(1, &noisetex);
	}

	GL3_Bind(noisetex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 64, 64, 0, GL_RGB, GL_UNSIGNED_BYTE, data);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	nvhavetex = true;
}

/* last frame's statistics for the warning tint (gl3_main.c) */
extern int c_brush_polys;

static void
ViewQuad(float xy[4][2])
{
	float x = r_newrefdef.x, y = r_newrefdef.y, w = r_newrefdef.width, h = r_newrefdef.height;

	xy[0][0] = x;     xy[0][1] = y;
	xy[1][0] = x + w; xy[1][1] = y;
	xy[2][0] = x + w; xy[2][1] = y + h;
	xy[3][0] = x;     xy[3][1] = y + h;
}

/* drawn in 2D over the view rectangle, which is what the original's quad at distance 15.9 covers */
void
GL3_FX_ScreenOverlays(void)
{
	float blend[4];
	float xy[4][2];

	if (r_newrefdef.rdflags & SOF_RDF_NOWORLDMODEL)
	{
		nvtime = 0;
	}

	/* night vision */
	if (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES)
	{
		float st[4][2];
		float u0 = FRand(-16, -8), v0 = FRand(-16, -8), u1 = FRand(8, 16), v1 = FRand(8, 16);
		const byte white[4] = {255, 255, 255, 255};

		if (nvtime < 2)
		{
			nvtime += gl3_sofframe.active ? gl3_sofframe.gametime_delta : 0.1f;
			NightVisionTexture();
		}
		else if (!nvhavetex || (IRand(0, 10) < 2) || nvbright)
		{
			NightVisionTexture();
		}

		ViewQuad(xy);
		st[0][0] = u0; st[0][1] = v0;
		st[1][0] = u1; st[1][1] = v0;
		st[2][0] = u1; st[2][1] = v1;
		st[3][0] = u0; st[3][1] = v1;

		/* r_om_nightvision: the composite drew the intensifier tube; no green noise multiply over it */
		if (GL3_Post_NVHandled())
		{
			goto nvdone;
		}

		GL3_SoF2D_Flush();
		glEnable(GL_BLEND);
		glBlendFunc(GL_DST_COLOR, GL_ZERO);
		{
			/* the 2D batch applies normal blending; draw this one directly */
			extern void GL3_SoF2D_DrawMultiply(GLuint tex, const float xy[4][2], const float st[4][2], const byte rgba[4]);

			GL3_SoF2D_DrawMultiply(noisetex, xy, st, white);
		}
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_BLEND);
nvdone:;
	}
	else
	{
		nvtime = 0;

		if (nvhavetex && noisetex)
		{
			glDeleteTextures(1, &noisetex);
			noisetex = 0;
			nvhavetex = false;
		}
	}

	/* screen tint, replaced by the warning tint when a budget was exceeded */
	memcpy(blend, r_newrefdef.blend, sizeof(blend));

	if (r_warnings->value && gl3_worldmodel && gl3_worldmodel->vis && (gl3_viewcluster >= 0))
	{
		float a = 0;
		qboolean any = false;

		memset(blend, 0, sizeof(blend));

		if (c_brush_polys > 700)
		{
			blend[0] = 1;
			a += (c_brush_polys - 700) / 150.0f + 0.2f;
			any = true;
		}

		if (any)
		{
			blend[3] = (a > 1) ? 1 : a;
		}
		else
		{
			memcpy(blend, r_newrefdef.blend, sizeof(blend));
		}
	}

	/* r_om_hitfx: the composite drew the game's tint (a hit as a dark red vignette); warnings still fill */
	if ((blend[3] != 0) && !(GL3_Post_TintHandled() && !memcmp(blend, r_newrefdef.blend, sizeof(blend))))
	{
		byte c[4];
		int i;

		for (i = 0; i < 4; i++)
		{
			float f = blend[i] * 255.0f;

			c[i] = (byte)(f < 0 ? 0 : f > 255 ? 255 : f);
		}

		ViewQuad(xy);
		SoF_DrawFill((int)xy[0][0], (int)xy[0][1], r_newrefdef.width, r_newrefdef.height, c);
	}
}
