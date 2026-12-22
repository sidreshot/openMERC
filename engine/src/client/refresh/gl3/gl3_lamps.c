/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GFX-modern: the map's lamps (lump 20 of the re-baked world) for
 * the lamp glints of the screen-space reflections (r_om_ssr_glint, gl3_post.c).
 *
 * r_om_dynlamps: those bulbs again, on the fly. The baked pool stays until the
 * switch is on; then a fragment a lamp faces takes that lamp's own colour and
 * an HL2 windowed falloff, and keeps the baked brightness.
 */

#include "header/local.h"

#define LAMPS_MAX_VIEW 8

typedef struct
{
	vec3_t origin;
	vec3_t color;
	float radius;
	float fade;   /* 0..1: the lamp's glints coming (picked) or going (dropped) - never at once */
} lamp_t;

#define LAMPS_FADE 0.4f /* seconds */

static lamp_t *lamps;
static int numlamps;

/* the static lights of the new world: origin, colour, intensity, type (0 surface patch, 1 point, 2 spot, 3 sky) */
void
GL3_Lamps_Set(const byte *lights, int len)
{
	int i, n = len / 36;

	free(lamps);
	lamps = NULL;
	numlamps = 0;

	if (n <= 0)
	{
		return;
	}

	lamps = malloc(sizeof(lamp_t) * n);

	if (!lamps)
	{
		return;
	}

	for (i = 0; i < n; i++)
	{
		const byte *r = lights + 36 * i;
		float intensity = LittleFloat(*(const float *)(r + 24));
		int type = LittleLong(*(const int *)(r + 28));
		lamp_t *l = &lamps[numlamps];
		float m;

		if ((intensity <= 0) || (type == 3))
		{
			continue;
		}

		l->origin[0] = LittleFloat(*(const float *)(r + 0));
		l->origin[1] = LittleFloat(*(const float *)(r + 4));
		l->origin[2] = LittleFloat(*(const float *)(r + 8));
		l->color[0] = LittleFloat(*(const float *)(r + 12));
		l->color[1] = LittleFloat(*(const float *)(r + 16));
		l->color[2] = LittleFloat(*(const float *)(r + 20));
		m = fmaxf(l->color[0], fmaxf(l->color[1], l->color[2]));

		if (m > 0)
		{
			VectorScale(l->color, 1.0f / m, l->color);
		}

		/* reach: points their intensity, surface patches more (their light falls off as 1/d) */
		l->radius = (type == 0) ? fminf(sqrtf(intensity) * 8.0f, 600.0f) : fminf(intensity, 800.0f);
		l->fade = 0;
		numlamps++;
	}
}

/* true when the segment a-b passes through solid world (the BSP of the world model) */
static qboolean
SolidBetween(mnode_t *node, const vec3_t a, const vec3_t b)
{
	float fa, fb, frac;
	vec3_t mid;
	int side;

	if (node->contents != CONTENTS_NODE)
	{
		return (node->contents & CONTENTS_SOLID) != 0;
	}

	fa = DotProduct(a, node->plane->normal) - node->plane->dist;
	fb = DotProduct(b, node->plane->normal) - node->plane->dist;

	if ((fa >= 0) && (fb >= 0))
	{
		return SolidBetween(node->children[0], a, b);
	}

	if ((fa < 0) && (fb < 0))
	{
		return SolidBetween(node->children[1], a, b);
	}

	side = (fa < 0);
	frac = fa / (fa - fb);
	mid[0] = a[0] + (b[0] - a[0]) * frac;
	mid[1] = a[1] + (b[1] - a[1]) * frac;
	mid[2] = a[2] + (b[2] - a[2]) * frac;

	return SolidBetween(node->children[side], a, mid) || SolidBetween(node->children[!side], mid, b);
}

/* Test the receiver, not the eye: walking past a doorway must not switch
   off the whole pool. BSP faces are convex. Probe just above the centre
   and inset corners so a shared edge doesn't count as a hole in a wall. */
void
GL3_FilterWorldLights(msurface_t *surf)
{
	static cvar_t *occlusion;
	const glpoly_t *p = surf->polys;
	vec3_t centre = {0}, offset, target;
	int i, j;

	if (!occlusion)
	{
		occlusion = ri.Cvar_Get("r_om_dlight_occlusion", "1", CVAR_ARCHIVE);
	}
	if (!occlusion->value || !p || p->numverts < 3 || !surf->samples ||
		(surf->texinfo->flags & (SOFSURF_SKY | SURF_WARP | SOFSURF_ALPHA)))
	{
		return;
	}

	for (j = 0; j < p->numverts; j++)
	{
		VectorAdd(centre, p->vertices[j].pos, centre);
	}
	VectorScale(centre, 1.0f / p->numverts, centre);
	VectorScale(surf->plane->normal, (surf->flags & SURF_PLANEBACK) ? -0.5f : 0.5f, offset);

	for (i = 0; i < r_newrefdef.num_dlights; i++)
	{
		const dlight_t *dl = &r_newrefdef.dlights[i];
		if (!(surf->dlightbits & (1u << i)))
		{
			continue;
		}
		VectorAdd(centre, offset, target);
		if (!SolidBetween(gl3_worldmodel->nodes, dl->origin, target))
		{
			continue;
		}
		/* Impacts can start inside solid. They have no usable ray. */
		if (Mod_PointInLeaf(dl->origin, gl3_worldmodel->nodes)->contents & CONTENTS_SOLID)
		{
			continue;
		}
		for (j = 0; j < p->numverts; j++)
		{
			VectorLerp(p->vertices[j].pos, centre, 0.02f, target);
			VectorAdd(target, offset, target);
			if (!SolidBetween(gl3_worldmodel->nodes, dl->origin, target))
			{
				break;
			}
		}
		if (j == p->numverts)
		{
			surf->dlightbits &= ~(1u << i);
		}
	}
}

/* can the lamp's light reach what the eye sees of the glossy faces around it: a clear line from the lamp (16 units
   out of its fixture, toward the eye) to the eye, or to the point 40 units under the eye (a floor's glint is seen
   from a little above it). A lamp behind a wall gave glints on the near side of the wall. */
static qboolean
LampSeen(const lamp_t *l, const float *eye)
{
	vec3_t d, a, low;
	float len;

	if (!gl3_worldmodel || !gl3_worldmodel->nodes)
	{
		return true;
	}

	VectorSubtract(eye, l->origin, d);
	len = VectorLength(d);

	if (len < 24.0f)
	{
		return true;
	}

	VectorMA(l->origin, 16.0f / len, d, a);

	if (!SolidBetween(gl3_worldmodel->nodes, a, eye))
	{
		return true;
	}

	VectorCopy(eye, low);
	low[2] -= 40.0f;

	return !SolidBetween(gl3_worldmodel->nodes, a, low);
}

/* the lamps nearest in influence to the eye go to the shader: omBL[i] = origin, radius; omBC[i] = colour */
void
GL3_Lamps_View(GLuint prog, const float *eye)
{
	/* the best LAMPS_MAX_VIEW lamps (light over distance, seen from the eye) are the target; every lamp fades toward
	   being in it or not over LAMPS_FADE - picked at once, a lamp turning a corner made its glints on the floor
	   appear and vanish in the middle of the room. A fading lamp keeps its place until it is out */
	static float lasttime = -1;
	float pos[LAMPS_MAX_VIEW * 4], col[LAMPS_MAX_VIEW * 4], score[LAMPS_MAX_VIEW], dt;
	int pick[LAMPS_MAX_VIEW], out[LAMPS_MAX_VIEW];
	int i, j, n = 0, no = 0;
	GLint loc;

	dt = ((lasttime < 0) || (r_newrefdef.time < lasttime)) ? 1.0f : Q_min(r_newrefdef.time - lasttime, 0.1f);
	lasttime = r_newrefdef.time;

	for (i = 0; i < numlamps; i++)
	{
		const lamp_t *l = &lamps[i];
		vec3_t d;
		float dist, s;

		VectorSubtract(l->origin, eye, d);
		dist = VectorLength(d);

		if (dist > l->radius + 700.0f)
		{
			continue;
		}

		s = l->radius / (dist + 64.0f);

		/* the score first: the line test only for lamps that would get a place */
		if ((n >= LAMPS_MAX_VIEW) && (s <= score[LAMPS_MAX_VIEW - 1]))
		{
			continue;
		}

		if (!LampSeen(l, eye))
		{
			continue;
		}

		for (j = n; j > 0 && score[j - 1] < s; j--)
		{
			if (j < LAMPS_MAX_VIEW)
			{
				score[j] = score[j - 1];
				pick[j] = pick[j - 1];
			}
		}

		if (j >= LAMPS_MAX_VIEW)
		{
			continue;
		}

		score[j] = s;
		pick[j] = i;

		if (n < LAMPS_MAX_VIEW)
		{
			n++;
		}
	}

	/* the fades; what is lit: the faded-in lamps, the strongest first */
	for (i = 0; i < numlamps; i++)
	{
		lamp_t *l = &lamps[i];
		qboolean want = false;
		vec3_t d;
		float s;

		for (j = 0; j < n; j++)
		{
			want |= (pick[j] == i);
		}

		l->fade = Q_clamp(l->fade + (want ? dt : -dt) / LAMPS_FADE, 0.0f, 1.0f);

		if (l->fade <= 0)
		{
			continue;
		}

		VectorSubtract(l->origin, eye, d);
		s = l->fade * l->radius / (VectorLength(d) + 64.0f);

		for (j = no; j > 0 && score[j - 1] < s; j--)
		{
			if (j < LAMPS_MAX_VIEW)
			{
				score[j] = score[j - 1];
				out[j] = out[j - 1];
			}
		}

		if (j >= LAMPS_MAX_VIEW)
		{
			continue;
		}

		score[j] = s;
		out[j] = i;

		if (no < LAMPS_MAX_VIEW)
		{
			no++;
		}
	}

	for (j = 0; j < no; j++)
	{
		const lamp_t *l = &lamps[out[j]];
		float k = l->fade * l->fade * (3.0f - 2.0f * l->fade);

		pos[j * 4 + 0] = l->origin[0];
		pos[j * 4 + 1] = l->origin[1];
		pos[j * 4 + 2] = l->origin[2];
		pos[j * 4 + 3] = l->radius;
		col[j * 4 + 0] = l->color[0] * k;
		col[j * 4 + 1] = l->color[1] * k;
		col[j * 4 + 2] = l->color[2] * k;
		col[j * 4 + 3] = 1.0f;
	}

	loc = GL3_UniformLoc(prog, "omBL");
	if (loc != -1 && no > 0)
	{
		glUniform4fv(loc, no, pos);
	}

	loc = GL3_UniformLoc(prog, "omBC");
	if (loc != -1 && no > 0)
	{
		glUniform4fv(loc, no, col);
	}

	loc = GL3_UniformLoc(prog, "omBN");
	if (loc != -1)
	{
		glUniform1i(loc, no);
	}
}

/* ------------------------------------------------------------------
 * r_om_dynlamps: replace the baked bulb with a light evaluated this frame
 * ------------------------------------------------------------------ */

#define DYN_MAX 64
#define DYN_BINDING 6

typedef struct
{
	vec3_t o, color, dir;
	float peak, radius, focus, stopdot; /* peak: intensity x weight, lightmap units before /255 */
	float intensity, fade;               /* the baker's falloff inputs, so one bulb can be taken back out */
	int falloff;                          /* 0 linear, 1 /d, 2 /d^2 */
	int kind, style;                      /* 0 point, 1 spot */
	float bias;                           /* a panel loses to a real bulb for the 32 slots */
} dynlamp_t;

typedef struct
{
	float pos[DYN_MAX][4];
	float col[DYN_MAX][4];
	float a[DYN_MAX][4];
	float dir[DYN_MAX][4];
	float params[4]; /* count, on, baked fraction kept, - */
} dynubo_t;

static dynlamp_t *dynlamps;
static int ndynlamps;
static dynubo_t dynu;
static GLuint dynubo;
static cvar_t *r_om_dynlamps;

typedef struct
{
	vec3_t origin, mangle;
	float fade, cone, focus, angle;
	int falloff, style, hasorigin, hasmangle, hasangle;
	char classname[32], target[40], targetname[40];
} dynent_t;

static void
DynCopy(char *dst, int n, const char *s, int len)
{
	if (len >= n)
	{
		len = n - 1;
	}

	if (len > 0)
	{
		memcpy(dst, s, len);
	}

	dst[len] = 0;
}

static int
DynKey(const char *k, int kl, const char *name)
{
	int n = (int)strlen(name);

	return (kl == n) && !Q_strncasecmp(k, name, n);
}

/* light* entities, and anything a spot can aim at */
static int
DynParseEnts(const char *ents, int len, dynent_t **out)
{
	dynent_t *e;
	int cap = 8192, n = 0, i = 0;

	*out = NULL;

	if (!ents || (len <= 0))
	{
		return 0;
	}

	e = calloc(cap, sizeof(*e));

	if (!e)
	{
		return 0;
	}

	while ((i < len) && (n < cap))
	{
		dynent_t *cur;

		if (ents[i] != '{')
		{
			i++;
			continue;
		}

		i++;
		cur = &e[n];
		memset(cur, 0, sizeof(*cur));
		cur->fade = 1;
		cur->cone = 10;
		cur->focus = 1;

		while ((i < len) && (ents[i] != '}'))
		{
			char key[64], val[128];
			int ks, kl, vs, vl;

			while ((i < len) && (ents[i] <= ' '))
			{
				i++;
			}

			if ((i >= len) || (ents[i] == '}'))
			{
				break;
			}

			if (ents[i] != '"')
			{
				i++;
				continue;
			}

			i++;
			ks = i;

			while ((i < len) && (ents[i] != '"'))
			{
				i++;
			}

			kl = i - ks;

			if (i < len)
			{
				i++;
			}

			while ((i < len) && (ents[i] <= ' '))
			{
				i++;
			}

			if ((i >= len) || (ents[i] != '"'))
			{
				continue;
			}

			i++;
			vs = i;

			while ((i < len) && (ents[i] != '"'))
			{
				i++;
			}

			vl = i - vs;

			if (i < len)
			{
				i++;
			}

			DynCopy(key, sizeof(key), ents + ks, kl);
			DynCopy(val, sizeof(val), ents + vs, vl);

			if (DynKey(key, kl, "classname"))
			{
				DynCopy(cur->classname, sizeof(cur->classname), val, (int)strlen(val));
			}
			else if (DynKey(key, kl, "target"))
			{
				DynCopy(cur->target, sizeof(cur->target), val, (int)strlen(val));
			}
			else if (DynKey(key, kl, "targetname"))
			{
				DynCopy(cur->targetname, sizeof(cur->targetname), val, (int)strlen(val));
			}
			else if (DynKey(key, kl, "origin"))
			{
				cur->hasorigin = (sscanf(val, "%f %f %f", &cur->origin[0], &cur->origin[1], &cur->origin[2]) == 3);
			}
			else if (DynKey(key, kl, "_mangle"))
			{
				cur->hasmangle = (sscanf(val, "%f %f", &cur->mangle[0], &cur->mangle[1]) >= 2);
			}
			else if (DynKey(key, kl, "_fade"))
			{
				cur->fade = (float)atof(val);
			}
			else if (DynKey(key, kl, "_cone"))
			{
				cur->cone = (float)atof(val);
			}
			else if (DynKey(key, kl, "cone"))
			{
				cur->cone = (float)atof(val);
			}
			else if (DynKey(key, kl, "_focus") || DynKey(key, kl, "focus"))
			{
				cur->focus = (float)atof(val);
			}
			else if (DynKey(key, kl, "angle"))
			{
				cur->hasangle = 1;
				cur->angle = (float)atof(val);
			}
			else if (DynKey(key, kl, "_falloff"))
			{
				cur->falloff = atoi(val);
			}
			else if (DynKey(key, kl, "style"))
			{
				cur->style = atoi(val);
			}
		}

		if (i < len && ents[i] == '}')
		{
			i++;
		}

		if (cur->hasorigin && (cur->targetname[0] || !Q_strncasecmp(cur->classname, "light", 5)))
		{
			n++;
		}
	}

	*out = e;
	return n;
}

static float
DynStyle(int style)
{
	const float *rgb;

	if (!r_newrefdef.lightstyles || (style <= 0) || (style >= MAX_LIGHTSTYLES))
	{
		return 1;
	}

	rgb = r_newrefdef.lightstyles[style].rgb;
	return (rgb[0] + rgb[1] + rgb[2]) / 3.0f;
}

void
GL3_DynLamps_Load(const char *ents, int entlen, const byte *lights, int lightlen)
{
	dynent_t *ent = NULL;
	int nents, n = lightlen / 36, i, kept = 0;

	free(dynlamps);
	dynlamps = NULL;
	ndynlamps = 0;

	if (!r_om_dynlamps)
	{
		r_om_dynlamps = ri.Cvar_Get("r_om_dynlamps", "0", CVAR_ARCHIVE);
	}

	if ((n <= 0) || !lights)
	{
		return;
	}

	nents = DynParseEnts(ents, entlen, &ent);
	dynlamps = calloc(n, sizeof(*dynlamps));

	if (!dynlamps)
	{
		free(ent);
		return;
	}

	for (i = 0; i < n; i++)
	{
		const byte *r = lights + 36 * i;
		float intensity = LittleFloat(*(const float *)(r + 24));
		int type = LittleLong(*(const int *)(r + 28));
		dynlamp_t lt;
		int j, found = 0;
		const dynent_t *le = NULL;

		if ((intensity <= 0) || (type == 3))
		{
			continue;
		}

		memset(&lt, 0, sizeof(lt));

		for (j = 0; j < 3; j++)
		{
			lt.o[j] = LittleFloat(*(const float *)(r + 4 * j));
			lt.color[j] = LittleFloat(*(const float *)(r + 12 + 4 * j));
		}

		lt.style = 0;
		lt.focus = 1;
		lt.bias = 1;

		if (type == 0)
		{
			/* one emitter per panel: patches of one fixture sit within 64 units */
			for (j = 0; j < kept; j++)
			{
				vec3_t d;

				if (dynlamps[j].bias > 0.5f)
				{
					continue;
				}

				VectorSubtract(dynlamps[j].o, lt.o, d);

				if (VectorLength(d) < 64.0f)
				{
					vec3_t acc;
					float w = dynlamps[j].peak + intensity;

					VectorScale(dynlamps[j].o, dynlamps[j].peak, acc);
					VectorMA(acc, intensity, lt.o, acc);
					VectorScale(acc, 1.0f / w, dynlamps[j].o);
					dynlamps[j].peak = w;
					dynlamps[j].radius = fminf(sqrtf(w) * 8.0f, 480.0f);
					found = 1;
					break;
				}
			}

			if (found)
			{
				continue;
			}

			lt.peak = intensity;
			lt.radius = fminf(sqrtf(intensity) * 8.0f, 480.0f);
			lt.bias = 0.35f;
			lt.kind = 0;
		}
		else
		{
			float fade = 1;
			int falloff = 0;

			for (j = 0; j < nents; j++)
			{
				const dynent_t *c = &ent[j];

				if (!c->hasorigin || Q_strncasecmp(c->classname, "light", 5))
				{
					continue;
				}

				if ((fabsf(c->origin[0] - lt.o[0]) < 1) && (fabsf(c->origin[1] - lt.o[1]) < 1) &&
					(fabsf(c->origin[2] - lt.o[2]) < 1))
				{
					le = c;
					break;
				}
			}

			if (le)
			{
				fade = (le->fade > 0) ? le->fade : 1;
				falloff = le->falloff;
				lt.style = le->style;
				lt.focus = (le->focus > 0) ? le->focus : 1;
				lt.stopdot = cosf(((le->cone > 0) ? le->cone : 10) * ((float)M_PI / 180.0f));
			}

			/* a bright linear light is the mapper's fill for a courtyard, not a bulb */
			if ((falloff <= 1) && (intensity / fade > 1500.0f))
			{
				continue;
			}

			if (falloff >= 2)
			{
				lt.radius = fminf(sqrtf(intensity) * 2.5f, 420.0f);
			}
			else
			{
				lt.radius = fminf(intensity / fade, 900.0f);
			}

			if (lt.radius < 32.0f)
			{
				continue;
			}

			lt.intensity = intensity;
			lt.fade = fade;
			lt.falloff = falloff;
			lt.peak = intensity * ((type == 2) ? 0.6f : 1.2f);
			lt.kind = 0;

			if ((type == 2) && le)
			{
				qboolean aimed = false;

				lt.kind = 1;

				if (le->target[0])
				{
					for (j = 0; j < nents; j++)
					{
						if (ent[j].hasorigin && !strcmp(ent[j].targetname, le->target))
						{
							VectorSubtract(ent[j].origin, lt.o, lt.dir);
							aimed = true;
							break;
						}
					}
				}

				if (!aimed && le->hasmangle)
				{
					float y = le->mangle[0] * ((float)M_PI / 180.0f);
					float pt = le->mangle[1] * ((float)M_PI / 180.0f);

					VectorSet(lt.dir, cosf(pt) * cosf(y), cosf(pt) * sinf(y), sinf(pt));
					aimed = true;
				}

				if (!aimed)
				{
					float y = (le->hasangle ? le->angle : 0) * ((float)M_PI / 180.0f);

					if (le->hasangle && (le->angle == -1))
					{
						VectorSet(lt.dir, 0, 0, 1);
					}
					else if (le->hasangle && (le->angle == -2))
					{
						VectorSet(lt.dir, 0, 0, -1);
					}
					else
					{
						VectorSet(lt.dir, cosf(y), sinf(y), 0);
					}
				}

				if (VectorNormalize(lt.dir) == 0)
				{
					VectorSet(lt.dir, 0, 0, -1);
				}
			}
		}

		if ((lt.color[0] == 0) && (lt.color[1] == 0) && (lt.color[2] == 0))
		{
			VectorSet(lt.color, 1, 1, 1);
		}

		dynlamps[kept++] = lt;
	}

	ndynlamps = kept;
	free(ent);
	R_Printf(PRINT_ALL, "dynlamps: %d bulbs\n", ndynlamps);
}

static void
DynUpload(void)
{
	GLuint prev = gl3state.currentUBO;

	if (!dynubo)
	{
		glGenBuffers(1, &dynubo);
	}

	glBindBuffer(GL_UNIFORM_BUFFER, dynubo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(dynu), &dynu, GL_DYNAMIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, DYN_BINDING, dynubo);
	glBindBuffer(GL_UNIFORM_BUFFER, prev);
}

extern int GL3_Relight_LampStyle(void);
extern void GL3_Relight_LampWeights(float *point, float *spot);

void
GL3_DynLamps_Frame(void)
{
	int pick[DYN_MAX], n = 0, i, j;
	vec3_t eye;

	if (!r_om_dynlamps)
	{
		r_om_dynlamps = ri.Cvar_Get("r_om_dynlamps", "0", CVAR_ARCHIVE);
	}

	/* style 253 is the baked bulb direct. On: the live bulbs replace it. Off: it stays, so the sum is the full bake. */
	{
		int st = GL3_Relight_LampStyle();

		if ((st >= 0) && r_newrefdef.lightstyles)
		{
			float w = 1.0f; /* the layer stays in the sum; the shader fades it only under a live bulb */
			lightstyle_t *ls = &r_newrefdef.lightstyles[st];

			ls->rgb[0] = ls->rgb[1] = ls->rgb[2] = w;
			ls->white = w * 3.0f;
		}
	}

	memset(&dynu, 0, sizeof(dynu));
	dynu.params[2] = 0.25f;

	if (!r_om_dynlamps->value || !ndynlamps || (r_newrefdef.rdflags & RDF_NOWORLDMODEL) || r_fullbright->value)
	{
		DynUpload();
		return;
	}

	VectorCopy(r_newrefdef.vieworg, eye);

	/* nearest bulbs. Distance does not change when the player turns. */
	{
		int ci[1024], nc = 0;
		float cs[1024];

		for (i = 0; (i < ndynlamps) && (nc < 1024); i++)
		{
			const dynlamp_t *l = &dynlamps[i];
			vec3_t d;
			float dist, sc;

			sc = DynStyle(l->style);

			if (sc < 0.05f)
			{
				continue;
			}

			/* a switchable style is already in the lightmap. Panels are not, so they stay. */
			if ((GL3_Relight_LampStyle() >= 0) && (l->bias >= 0.5f) && (l->style != 0))
			{
				continue;
			}

			VectorSubtract(l->o, eye, d);
			dist = VectorLength(d);

			if (dist > 720.0f)
			{
				continue;
			}

			ci[nc] = i;
			cs[nc] = dist;
			nc++;
		}

		for (i = 1; i < nc; i++)
		{
			int id = ci[i];
			float s = cs[i];

			j = i;

			while ((j > 0) && (cs[j - 1] > s))
			{
				ci[j] = ci[j - 1];
				cs[j] = cs[j - 1];
				j--;
			}

			ci[j] = id;
			cs[j] = s;
		}

		/* each bulb is its own disk. The old 72-unit merge hid a neighbour the 18-unit disk does not touch. */
		for (i = 0; (i < nc) && (n < DYN_MAX); i++)
		{
			pick[n] = ci[i];
			n++;
		}
	}

	for (j = 0; j < n; j++)
	{
		const dynlamp_t *l = &dynlamps[pick[j]];
		float sc = DynStyle(l->style);

		dynu.pos[j][0] = l->o[0];
		dynu.pos[j][1] = l->o[1];
		dynu.pos[j][2] = l->o[2];
		dynu.pos[j][3] = l->radius;
		dynu.col[j][0] = l->color[0] * sc;
		dynu.col[j][1] = l->color[1] * sc;
		dynu.col[j][2] = l->color[2] * sc;
		dynu.col[j][3] = (float)l->kind;
		{
			float nearest = 1.0e9f, dx, dy, d, prad;
			int k;

			for (k = 0; k < ndynlamps; k++)
			{
				if (&dynlamps[k] == l)
				{
					continue;
				}

				float dz = dynlamps[k].o[2] - l->o[2];

				if ((dz < -96.0f) || (dz > 96.0f))
				{
					continue;
				}

				dx = dynlamps[k].o[0] - l->o[0];
				dy = dynlamps[k].o[1] - l->o[1];
				d = sqrtf(dx * dx + dy * dy);

				if (d < nearest)
				{
					nearest = d;
				}
			}

			/* 80 apart stays a 64 disk; a lone bulb may reach 80 */
			prad = 64.0f;

			if (nearest > 110.0f)
			{
				prad = nearest * 0.40f;
			}

			if (prad < 64.0f)
			{
				prad = 64.0f;
			}

			if (prad > 80.0f)
			{
				prad = 80.0f;
			}

			dynu.a[j][1] = prad;
		}

		dynu.a[j][0] = l->peak;
		dynu.a[j][2] = l->focus;
		dynu.a[j][3] = l->stopdot;
		dynu.dir[j][0] = l->dir[0];
		dynu.dir[j][1] = l->dir[1];
		dynu.dir[j][2] = l->dir[2];

		/* split cache: colour carries the fit weight, and the baker's falloff rides the spare channels */
		if (GL3_Relight_LampStyle() >= 0)
		{
			float pw, sw, w;

			GL3_Relight_LampWeights(&pw, &sw);
			w = (l->kind == 1) ? sw : pw;
			dynu.col[j][0] = l->color[0] * w;
			dynu.col[j][1] = l->color[1] * w;
			dynu.col[j][2] = l->color[2] * w;
			dynu.pos[j][3] = 1.0f;
			dynu.a[j][0] = l->intensity;
			dynu.a[j][1] = (l->fade > 0.0f) ? l->fade : 1.0f;
			dynu.dir[j][3] = (float)l->falloff;
			if (l->bias < 0.5f)
			{
				/* a fluorescent panel. falloff 3: HL2 window from its own radius, not the bulb layer. */
				dynu.col[j][0] = l->color[0];
				dynu.col[j][1] = l->color[1];
				dynu.col[j][2] = l->color[2];
				dynu.pos[j][3] = l->radius;
				dynu.dir[j][3] = 3.0f;

			}
		}
	}

	dynu.params[0] = (float)n;
	dynu.params[1] = 1;
	/* the floor disk runs on the map's own light too. With no lamp layer, bulb is 0, so nothing is subtracted.
	   params[3] raises only that path. A fitted lamp layer keeps the quieter floor. */
	dynu.params[2] = 1.0f;
	dynu.params[3] = 1.0f; /* dynlamps on: do not add the tail back on top of the bake */
	DynUpload();
}

/* the same bulb the world shader uses, on a model's one light sample */
void
GL3_DynLamps_OnSample(const vec3_t p, vec3_t color)
{
	int i, n;
	float best, lum, cs, cover, scale;
	vec3_t bestc, eye;

	/* The view weapon is one colour at the eye plus probes 16 units out. A lamp
	   disk that covers one probe and not the next becomes a hard band on the
	   gun as it yaws. Leave that light alone. */
	VectorSubtract(p, r_newrefdef.vieworg, eye);

	if (DotProduct(eye, eye) < (32.0f * 32.0f))
	{
		return;
	}

	n = (int)(dynu.params[0] + 0.5f);

	if ((dynu.params[1] < 0.5f) || (n <= 0))
	{
		return;
	}

	if (n > DYN_MAX)
	{
		n = DYN_MAX;
	}

	best = 0;
	VectorSet(bestc, 0, 0, 0);

	for (i = 0; i < n; i++)
	{
		vec3_t d, l;
		float dist, win, ca;

		VectorSubtract(dynu.pos[i], p, d);
		dist = VectorLength(d);

		if ((dist >= 320.0f) || (dist < 1.0f))
		{
			continue;
		}

		{
			float facing, hd, hn;
			vec3_t axis, horiz;

			VectorSet(axis, 0, 0, -1);

			if (dynu.col[i][3] > 0.5f)
			{
				VectorCopy(dynu.dir[i], axis);
			}

			facing = -(d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]);

			if ((facing < 24.0f) || (facing > 200.0f))
			{
				continue;
			}

			VectorScale(axis, facing, horiz);
			VectorAdd(d, horiz, horiz);
			hd = VectorLength(horiz);

			{
				float prad = dynu.a[i][1];

				if (prad < 64.0f)
				{
					prad = 64.0f;
				}

				if (prad > 80.0f)
				{
					prad = 80.0f;
				}

				if (hd >= prad)
				{
					continue;
				}

				hn = hd / prad;
			}
			win = 1.0f - hn * hn;
			win = win * win;
		}

		if (dynu.col[i][3] > 0.5f)
		{
			VectorScale(d, 1.0f / dist, l);
			ca = -(l[0] * dynu.dir[i][0] + l[1] * dynu.dir[i][1] + l[2] * dynu.dir[i][2]);

			if ((ca < dynu.a[i][3]) || (ca <= 0))
			{
				continue;
			}

			win *= powf(ca > 0.001f ? ca : 0.001f, dynu.a[i][2] > 0.001f ? dynu.a[i][2] : 0.001f);
		}

		if (win > best)
		{
			best = win;
			VectorSet(bestc, dynu.col[i][0], dynu.col[i][1], dynu.col[i][2]);
		}
	}

	if (best < 0.02f)
	{
		return;
	}

	/* the split cache already has this light in the bake. Adding it again washes the model. */
	if (GL3_Relight_LampStyle() >= 0)
	{
		return;
	}

	lum = color[0];

	if (color[1] > lum)
	{
		lum = color[1];
	}

	if (color[2] > lum)
	{
		lum = color[2];
	}

	cs = bestc[0];

	if (bestc[1] > cs)
	{
		cs = bestc[1];
	}

	if (bestc[2] > cs)
	{
		cs = bestc[2];
	}

	if (cs < 0.0001f)
	{
		return;
	}

	cover = best;

	if (cover > 1.0f)
	{
		cover = 1.0f;
	}

	/* the world keeps the bake. A model is one sample, so the lamp can tint it
	   without the floor disks. The view weapon already returned above. */
	scale = 1.0f - 0.82f * cover;
	VectorScale(color, scale, color);
	VectorMA(color, cover * 0.45f, bestc, color);
}

void
GL3_DynLamps_BindProgram(GLuint prog)
{
	GLuint bi = glGetUniformBlockIndex(prog, "uniOMdl");

	if (bi != GL_INVALID_INDEX)
	{
		glUniformBlockBinding(prog, bi, DYN_BINDING);
	}
}
