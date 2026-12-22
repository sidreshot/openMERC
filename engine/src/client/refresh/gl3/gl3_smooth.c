/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GFX-modern r_om_smoothnormals: smooth vertex normals of the world's faces, made once when a map loads.
 *
 * Brush geometry has one normal per face, so a pillar of 8 or 16 faces, an arch or a rounded trim shows its facets
 * in anything that depends on the normal - the highlight of a light, a reflection, the angle term of a muzzle
 * flash. Each corner of a face takes the normals of the faces that touch that point (on their polygon or its edge,
 * T-junctions included) and lie within 60 degrees of its own, so square corners and the floor-to-wall edge stay
 * sharp. A neighbour weighs at most its area over the face's own: a big wall beside a small bevel keeps its own
 * normal (no shading gradient over the whole wall), the bevel and the facets of a column of equal faces round off.
 * Each inline model is smoothed on its own (its faces are in model space). Sky, liquid and nodraw faces are left
 * alone. r_om_smoothnormals 0 (read at map load): the face normals as before.
 */

#include "header/local.h"

#define SM_CELL 128.0f
#define SM_HASH 8192
#define SM_PLANE_EPS 0.25f
#define SM_EDGE_EPS 0.25f
#define SM_COS 0.5f /* 60 degrees */

typedef struct
{
	msurface_t *s;
	vec3_t n;
	float d, area;
	float wsign; /* +1: the polygon wound counter-clockwise about n, -1 the other way */
	vec3_t mins, maxs;
} smface_t;

typedef struct
{
	smface_t *f;
	int nf;
	int *cellstart, *cellitems; /* CSR lists of faces per hash cell */
	vec3_t *out;                /* new normals, in face/vertex order */
	int *vofs;                  /* first vertex of face i in out */
} smctx_t;

static unsigned
CellHash(int x, int y, int z)
{
	return ((unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u) & (SM_HASH - 1);
}

static int
CellOf(float v)
{
	return (int)floorf(v / SM_CELL);
}

static qboolean
Usable(const msurface_t *s)
{
	return s->polys && !s->polys->next && s->texinfo &&
		!(s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) &&
		!(s->texinfo->flags & (SURF_SKY | SURF_WARP | SURF_NODRAW));
}

/* does face g touch point p (on its plane, inside its polygon or on an edge)? */
static qboolean
Touches(const smface_t *g, const float *p)
{
	const glpoly_t *poly = g->s->polys;
	int i, n = poly->numverts;

	if (fabsf(DotProduct(g->n, p) - g->d) > SM_PLANE_EPS)
	{
		return false;
	}

	for (i = 0; i < 3; i++)
	{
		if ((p[i] < g->mins[i] - SM_EDGE_EPS) || (p[i] > g->maxs[i] + SM_EDGE_EPS))
		{
			return false;
		}
	}

	for (i = 0; i < n; i++)
	{
		const float *a = poly->vertices[i].pos, *b = poly->vertices[(i + 1) % n].pos;
		vec3_t e, ap, c;
		float len;

		VectorSubtract(b, a, e);
		VectorSubtract(p, a, ap);
		CrossProduct(e, ap, c);
		len = VectorLength(e);

		/* inside: the edge's cross product points along the normal (times the winding's sign) */
		if ((len > 0) && (g->wsign * DotProduct(c, g->n) < -SM_EDGE_EPS * len))
		{
			return false;
		}
	}

	return true;
}

static void
SmoothFace(int fi, void *vctx)
{
	smctx_t *ctx = vctx;
	const smface_t *f = &ctx->f[fi];
	const glpoly_t *poly = f->s->polys;
	int v;

	for (v = 0; v < poly->numverts; v++)
	{
		const float *p = poly->vertices[v].pos;
		unsigned h = CellHash(CellOf(p[0]), CellOf(p[1]), CellOf(p[2]));
		vec3_t sum;
		int k;

		VectorCopy(f->n, sum);

		for (k = ctx->cellstart[h]; k < ctx->cellstart[h + 1]; k++)
		{
			const smface_t *g = &ctx->f[ctx->cellitems[k]];
			float c = DotProduct(f->n, g->n);

			if ((g == f) || (c < SM_COS) || (c > 0.9999f) || !Touches(g, p))
			{
				continue;
			}

			VectorMA(sum, Q_min(1.0f, g->area / Q_max(f->area, 1.0f)), g->n, sum);
		}

		VectorNormalize(sum);
		VectorCopy(sum, ctx->out[ctx->vofs[fi] + v]);
	}
}

/* the polygons' winding against the normal: Touches needs the inside on the side the normal gives */
static float
WindingSign(const glpoly_t *poly, const vec3_t n)
{
	vec3_t a, b, c, sum = {0, 0, 0};
	int i;

	for (i = 1; i + 1 < poly->numverts; i++)
	{
		VectorSubtract(poly->vertices[i].pos, poly->vertices[0].pos, a);
		VectorSubtract(poly->vertices[i + 1].pos, poly->vertices[0].pos, b);
		CrossProduct(a, b, c);
		VectorAdd(sum, c, sum);
	}

	return (DotProduct(sum, n) >= 0) ? 1.0f : -1.0f;
}

static int
SmoothGroup(gl3model_t *mod, int first, int count)
{
	smctx_t ctx;
	int i, nv = 0, total = 0, changed = 0;
	int *cellcount;

	memset(&ctx, 0, sizeof(ctx));
	ctx.f = calloc(count, sizeof(smface_t));
	ctx.vofs = calloc(count + 1, sizeof(int));
	cellcount = calloc(SM_HASH + 1, sizeof(int));
	ctx.cellstart = calloc(SM_HASH + 1, sizeof(int));

	if (!ctx.f || !ctx.vofs || !cellcount || !ctx.cellstart)
	{
		goto done;
	}

	for (i = 0; i < count; i++)
	{
		msurface_t *s = &mod->surfaces[first + i];
		smface_t *f = &ctx.f[ctx.nf];
		const glpoly_t *poly;
		int j, k;

		if (!Usable(s))
		{
			continue;
		}

		poly = s->polys;
		f->s = s;
		VectorCopy(poly->vertices[0].normal, f->n); /* the face normal as built (plane side applied) */
		f->d = DotProduct(f->n, poly->vertices[0].pos);
		VectorCopy(poly->vertices[0].pos, f->mins);
		VectorCopy(poly->vertices[0].pos, f->maxs);
		f->area = 0;

		for (j = 1; j < poly->numverts; j++)
		{
			for (k = 0; k < 3; k++)
			{
				f->mins[k] = Q_min(f->mins[k], poly->vertices[j].pos[k]);
				f->maxs[k] = Q_max(f->maxs[k], poly->vertices[j].pos[k]);
			}

			if (j + 1 < poly->numverts)
			{
				vec3_t a, b, c;

				VectorSubtract(poly->vertices[j].pos, poly->vertices[0].pos, a);
				VectorSubtract(poly->vertices[j + 1].pos, poly->vertices[0].pos, b);
				CrossProduct(a, b, c);
				f->area += 0.5f * VectorLength(c);
			}
		}

		f->wsign = WindingSign(poly, f->n);

		ctx.vofs[ctx.nf] = nv;
		nv += poly->numverts;
		ctx.nf++;
	}

	if (!ctx.nf)
	{
		goto done;
	}

	/* each face into every cell its box (grown by the tolerance) overlaps: count, then fill */
	for (i = 0; i < 2; i++)
	{
		int fi;

		for (fi = 0; fi < ctx.nf; fi++)
		{
			const smface_t *f = &ctx.f[fi];
			int x, y, z;

			for (x = CellOf(f->mins[0] - SM_EDGE_EPS); x <= CellOf(f->maxs[0] + SM_EDGE_EPS); x++)
			for (y = CellOf(f->mins[1] - SM_EDGE_EPS); y <= CellOf(f->maxs[1] + SM_EDGE_EPS); y++)
			for (z = CellOf(f->mins[2] - SM_EDGE_EPS); z <= CellOf(f->maxs[2] + SM_EDGE_EPS); z++)
			{
				unsigned h = CellHash(x, y, z);

				if (i == 0)
				{
					cellcount[h]++;
					total++;
				}
				else
				{
					ctx.cellitems[ctx.cellstart[h] + cellcount[h]++] = fi;
				}
			}
		}

		if (i == 0)
		{
			int h;

			ctx.cellitems = malloc(sizeof(int) * Q_max(total, 1));
			ctx.out = malloc(sizeof(vec3_t) * Q_max(nv, 1));

			if (!ctx.cellitems || !ctx.out)
			{
				goto done;
			}

			for (h = 0; h < SM_HASH; h++)
			{
				ctx.cellstart[h + 1] = ctx.cellstart[h] + cellcount[h];
				cellcount[h] = 0;
			}
		}
	}

	GL3_ParallelFor(ctx.nf, SmoothFace, &ctx);

	for (i = 0; i < ctx.nf; i++)
	{
		glpoly_t *poly = ctx.f[i].s->polys;
		int v;

		for (v = 0; v < poly->numverts; v++)
		{
			const float *n = ctx.out[ctx.vofs[i] + v];

			if (DotProduct(n, poly->vertices[v].normal) < 0.9999f)
			{
				changed++;
			}

			VectorCopy(n, poly->vertices[v].normal);
		}
	}

done:
	free(ctx.f);
	free(ctx.vofs);
	free(cellcount);
	free(ctx.cellstart);
	free(ctx.cellitems);
	free(ctx.out);
	return changed;
}

/* One signed axis per winding of a shared BSP edge. A neighbour must
   face out of this polygon across the edge, not into it (inside corner). */
static int
BevelAxis(const msurface_t *s, int numSurfEdges)
{
	if (!Usable(s) || (s->texinfo->flags & (SOFSURF_ALPHA | SOFSURF_FLOWING | SURF_LIGHT)) ||
		s->numedges < 3 || s->numedges != s->polys->numverts ||
		s->firstedge < 0 || s->firstedge > numSurfEdges - s->numedges)
		return 0;

	for (int d = 0; d < 3; d++)
	{
		float n = s->polys->vertices[0].normal[d];
		if (fabsf(n) == 1.0f)
			return n < 0 ? -1 - d : 1 + d;
	}
	return 0;
}

static void
BuildBevels(gl3model_t *mod, int first, int count)
{
	int sides = 0;
	signed char (*faces)[2] = calloc(mod->numedges, sizeof(*faces));
	if (!faces)
		return;

	for (int i = first; i < first + count; i++)
	{
		const msurface_t *s = &mod->surfaces[i];
		int axis = BevelAxis(s, mod->numsurfedges);
		if (!axis)
			continue;
		for (int j = 0; j < s->numedges; j++)
		{
			int e = mod->surfedges[s->firstedge + j];
			if (e > -mod->numedges && e < mod->numedges && e != 0)
			{
				signed char *slot = &faces[abs(e)][e < 0];
				*slot = *slot ? 4 : axis; /* ambiguous: never a valid axis */
			}
		}
	}

	for (int i = first; i < first + count; i++)
	{
		const msurface_t *s = &mod->surfaces[i];
		int axis = BevelAxis(s, mod->numsurfedges), n = s->numedges;
		if (!axis)
			continue;
		gl3_3D_vtx_t *v = s->polys->vertices;
		/* X faces use YZ, Y use ZX, Z use XY. Check every segment of
		   a split side: no stripe through an opening or a flat BSP cut. */
		for (int side = 0; side < 4; side++)
		{
			int d = (abs(axis) + side / 2) % 3, sign = (side & 1) ? 1 : -1;
			float lo = v[0].pos[d], hi = lo;
			qboolean found = false;
			for (int j = 1; j < n; j++)
			{
				lo = fminf(lo, v[j].pos[d]);
				hi = fmaxf(hi, v[j].pos[d]);
			}
			if (!(hi - lo >= 3.0f && hi - lo <= 4000.0f))
				continue;
			float bound = sign > 0 ? hi : lo;
			for (int j = 0; j < n; j++)
			{
				if (v[j].pos[d] != bound || v[(j + 1) % n].pos[d] != bound)
					continue;
				int e = mod->surfedges[s->firstedge + j];
				if (e <= -mod->numedges || e >= mod->numedges || !e ||
					faces[abs(e)][e < 0] != axis || faces[abs(e)][e > 0] != sign * (d + 1))
				{
					found = false;
					break;
				}
				found = true;
			}
			if (found)
			{
				/* Decode before interpolation; reserve zero for no edge. */
				for (int j = 0; j < n; j++)
					v[j].bevel[side] = 255 - (int)(4.0f * sqrtf(fabsf(v[j].pos[d] - bound)) + 0.5f);
				sides++;
			}
		}
	}
	free(faces);
	R_Printf(PRINT_DEVELOPER, "r_om_bevel: %d convex sides\n", sides);
}

/* Round horizontal creases in steep snow walls and, separately, the
   exposed rims where snow caps meet overhangs. At a shared wall
   corner the difference of the two wall slopes gives a quadratic fillet
   over +/-64 units. Keep contacts with other materials and open edges fixed. */
#define CLIFF_MAX 32
#define CLIFF_FAN (2 + CLIFF_MAX * 8)
#define RIM_RADIUS 40.0f
static cvar_t *cliffSmooth, *snowRim, *cliffBackfaces;
static qboolean naturalSlopes; /* selected once for the current world, never inline models */
static int CliffFan(const gl3model_t *m, const msurface_t *s, gl3_3D_vtx_t *fan);

/* Exact wall-image keys: e.g. sandbag64 and snow-covered roofs are not terrain. */
static qboolean
NaturalImage(const gl3image_t *image)
{
	static const char *const names[] = {
		"textures/iraq/sand", "textures/iraq/rockwall_brown", "textures/uganda/3_caverock",
		"textures/siberia/1_canyonb", "textures/siberia/snow_wall_smooth", "textures/siberia/icewall_c",
		"textures/siberia/snow5", "textures/siberia/snow7", "textures/siberia/snow9"
	};
	for (size_t i = 0; image && i < sizeof(names) / sizeof(names[0]); i++)
		if (!Q_stricmp(image->name, names[i]))
			return true;
	return false;
}

typedef struct
{
	vec3_t slope[2];
	int n[2];
	qboolean pin;
	const gl3image_t *image;
	vec3_t normal, directions;
	float radius;
	int degree;
	byte kinds;
} corner_t;

/* Unlike the horizontal sib1 ledges, dunes and rock ridges run in any
   direction. Project the mean edge direction onto the local normal so
   irregular triangulation cannot slide a flat patch along its plane. */
static void
NaturalCorner(corner_t *c, const msurface_t *s, const float *edgeStart, const float *edgeEnd)
{
	vec3_t dir;
	const float *n = s->polys->vertices[0].normal;
	VectorSubtract(edgeEnd, edgeStart, dir);
	float length = VectorNormalize(dir);
	if (c->image && c->image != s->texinfo->image)
		c->pin = true;
	c->image = s->texinfo->image;
	c->radius = fminf(c->degree ? c->radius : 32.0f, 0.5f * length);
	VectorAdd(c->directions, dir, c->directions);
	VectorAdd(c->normal, n, c->normal);
	c->degree++;
}

static qboolean
Shifted(const float *shift)
{
	return shift[0] || shift[1] || shift[2];
}

/* Low two bits of uses record winding. A snow lip is a shared edge
   between a cap and an overhang, not an arbitrary cut across the cap. */
enum { CAP = 4, UNDER = 8, LIP = CAP | UNDER, WALL = 16 };

static void
RimDirection(corner_t *c, const float *a, const float *b)
{
	vec3_t dir;
	VectorSubtract(b, a, dir);
	float length = VectorNormalize(dir);
	c->radius = fminf(c->degree ? c->radius : RIM_RADIUS, length);
	VectorAdd(c->directions, dir, c->directions);
	c->degree++;
}

static void
BuildCliffs(gl3model_t *m, int first, int count)
{
	corner_t *corners = calloc(m->numvertexes, sizeof(*corners));
	byte *uses = calloc(m->numedges, sizeof(*uses));
	int moved = 0;
	if (!corners || !uses)
		goto done;

	for (int i = first; i < first + count; i++)
	{
		const msurface_t *s = &m->surfaces[i];
		if (s->firstedge < 0 || s->numedges < 3 || s->firstedge > m->numsurfedges - s->numedges)
			goto done;
		qboolean wall = Usable(s) && s->numedges <= CLIFF_MAX && s->polys->numverts == s->numedges &&
			!(s->texinfo->flags & (SOFSURF_ALPHA | SOFSURF_FLOWING | SURF_LIGHT)) &&
			(!naturalSlopes || !(s->texinfo->flags & SOFSURF_FOGBOUNDARY)) &&
			s->texinfo->image && (naturalSlopes ? NaturalImage(s->texinfo->image) :
			!Q_stricmp(s->texinfo->image->name, "textures/siberia/snow_wall_smooth"));
		byte kind = WALL;
		if (wall && !naturalSlopes && fabsf(s->plane->normal[2]) >= 0.60f)
		{
			float z = s->polys->vertices[0].normal[2];
			kind = z > 0.75f ? CAP : z < -0.60f ? UNDER : 0;
			wall = kind && !(s->texinfo->flags & SOFSURF_FOGBOUNDARY);
		}
		for (int j = 0; j < s->numedges; j++)
		{
			int e = m->surfedges[s->firstedge + j];
			if (!e || e <= -m->numedges || e >= m->numedges)
				goto done;
			const medge_t *edge = &m->edges[abs(e)];
			int a = edge->v[e < 0], b = edge->v[e > 0];
			if (a >= m->numvertexes || b >= m->numvertexes)
				goto done;
			if (!wall || (uses[abs(e)] & (1 << (e < 0))))
				corners[a].pin = corners[b].pin = true;
			uses[abs(e)] |= (1 << (e < 0)) | kind;
			corners[a].kinds |= kind;
			if (naturalSlopes)
			{
				if (wall)
					NaturalCorner(&corners[a], s, m->vertexes[a].position, m->vertexes[b].position);
				continue;
			}
			if (!wall || kind != WALL || m->vertexes[a].position[2] != m->vertexes[b].position[2])
				continue;
			const gl3_3D_vtx_t *v = s->polys->vertices;
			const float *n = v[0].normal;
			float dz = 0;
			for (int k = 0; k < s->numedges; k++)
				dz += v[k].pos[2] - v[j].pos[2];
			int side = dz > 0;
			float slope = -n[2] / (1.0f - n[2] * n[2]);
			for (int k = 0; k < 2; k++)
			{
				corner_t *c = &corners[edge->v[k]];
				VectorMA(c->slope[side], slope, n, c->slope[side]);
				c->n[side]++;
			}
		}
	}
	for (int i = 1; i < m->numedges; i++)
	{
		int a = m->edges[i].v[0], b = m->edges[i].v[1];
		if (uses[i] && (uses[i] & 3) != 3)
			corners[a].pin = corners[b].pin = true;
		else if (uses[i] == (3 | LIP))
		{
			RimDirection(&corners[a], m->vertexes[a].position, m->vertexes[b].position);
			RimDirection(&corners[b], m->vertexes[b].position, m->vertexes[a].position);
		}
	}

	m->cliffShift = calloc(m->numvertexes, sizeof(*m->cliffShift));
	if (!m->cliffShift)
		goto done;
	for (int i = 0; i < m->numvertexes; i++)
	{
		corner_t *c = &corners[i];
		if (c->pin)
			continue;
		float *d = m->cliffShift[i];
		if (naturalSlopes)
		{
			if (c->degree < 3 || VectorNormalize(c->normal) < 0.88f * c->degree)
				continue;
			float amount = c->radius * DotProduct(c->normal, c->directions) / c->degree;
			float limit = c->normal[2] > 0.6f ? 3.0f : 8.0f;
			if (fabsf(amount) >= 0.5f)
				VectorScale(c->normal, fmaxf(-limit, fminf(limit, amount)), d);
			continue;
		}
		if (c->kinds != WALL)
		{
			/* Midpoint of a quadratic arc tangent to both incident edges.
			   Pin branches and contacts with the vertical wall smoother. */
			if (c->kinds == LIP && c->degree == 2 && c->radius >= 32.0f)
			{
				float turn = VectorNormalize(c->directions);
				if (turn > 0.05f && turn < 1.8f)
					VectorScale(c->directions, fminf(12.0f, c->radius * 0.25f * turn), d);
			}
			continue;
		}
		if (!c->n[0] || !c->n[1])
			continue;
		for (int k = 0; k < 2; k++)
			d[k] = 16.0f * (c->slope[1][k] / c->n[1] - c->slope[0][k] / c->n[0]);
		float length = VectorLength(d);
		if (length < 0.5f)
			VectorClear(d);
		else
		{
			if (length > 12.0f)
				VectorScale(d, 12.0f / length, d);
		}
	}

	/* Narrow BSP cuts can fold over. Pin their shared corners, then
	   recheck neighbours. Never drop just one side of an edge. */
	for (int pass = 0; ; pass++)
	{
		gl3_3D_vtx_t fan[CLIFF_FAN];
		qboolean pinned = false;
		for (int i = first; i < first + count; i++)
		{
			msurface_t *s = &m->surfaces[i];
			int size = CliffFan(m, s, fan);
			s->flags &= ~(GL3_SURF_BENT_SLOPE | GL3_SURF_BENT_CLIFF);
			if (!size)
				continue;
			const float *normal = s->plane->normal;
			qboolean rim = !naturalSlopes && fabsf(normal[2]) >= 0.60f;
			s->flags |= (naturalSlopes || rim) ? GL3_SURF_BENT_SLOPE : GL3_SURF_BENT_CLIFF;
			float sign = WindingSign(s->polys, normal);
			for (int j = 1; j + 1 < size; j++)
			{
				vec3_t a, b, cross;
				VectorSubtract(fan[j].pos, fan[0].pos, a);
				VectorSubtract(fan[j+1].pos, fan[0].pos, b);
				CrossProduct(a, b, cross);
				if (sign * DotProduct(cross, normal) > 0.35f * VectorLength(cross))
					continue;
				for (int k = 0; k < s->numedges; k++)
				{
					int e = m->surfedges[s->firstedge + k];
					float *d = m->cliffShift[m->edges[abs(e)].v[e < 0]];
					if (rim && pass < 3)
						VectorScale(d, 0.8f, d);
					else
						VectorClear(d);
				}
				pinned = true;
				break;
			}
		}
		if (!pinned)
			break;
		if (pass >= 7)
		{
			free(m->cliffShift);
			m->cliffShift = NULL;
			goto done;
		}
	}
	for (int i = 0; i < m->numvertexes; i++)
		if (Shifted(m->cliffShift[i]))
			moved++;
done:
	if (!moved)
	{
		free(m->cliffShift);
		m->cliffShift = NULL;
	}
	free(uses);
	free(corners);
	R_Printf(PRINT_DEVELOPER, "%s: %d cliff corners\n", cliffSmooth->name, moved);
}

static float
CliffDistance(const float *a, const float *b, qboolean rim)
{
	vec3_t delta;
	if (!naturalSlopes && !rim)
		return fabsf(a[2] - b[2]);
	VectorSubtract(a, b, delta);
	return VectorLength(delta);
}

/* Same sample positions and weights in either winding. No BSP, lightmap
   or static VBO mutation; dynamic flags still come from this frame. */
static int
CliffFan(const gl3model_t *m, const msurface_t *s, gl3_3D_vtx_t *fan)
{
	int n = s->numedges;
	if (n > CLIFF_MAX)
		return 0;
	const float *shift[CLIFF_MAX];
	qboolean changed = false;
	for (int i = 0; i < n; i++)
	{
		int e = m->surfedges[s->firstedge + i];
		shift[i] = m->cliffShift[m->edges[abs(e)].v[e < 0]];
		if (Shifted(shift[i]))
			changed = true;
	}
	if (!changed)
		return 0;

	const gl3_3D_vtx_t *v = s->polys->vertices;
	qboolean rim = !naturalSlopes && fabsf(s->plane->normal[2]) >= 0.60f;
	float radius = rim ? RIM_RADIUS : 64.0f;
	gl3_3D_vtx_t center = {0};
	int count = 1;
	for (int i = 0; i < n; i++)
	{
		int j = (i + 1) % n;
		const gl3_3D_vtx_t *a = &v[i], *b = &v[j];
		VectorMA(center.pos, 1.0f / n, a->pos, center.pos);
		VectorAdd(center.normal, a->normal, center.normal);
		for (int k = 0; k < 2; k++)
		{
			center.texCoord[k] += a->texCoord[k] / n;
			center.lmTexCoord[k] += a->lmTexCoord[k] / n;
		}
		float span = CliffDistance(a->pos, b->pos, rim);
		int steps = span > (rim ? 32 : 16) && (Shifted(shift[i]) || Shifted(shift[j])) ? 8 : 1;
		for (int h = 0; h < steps; h++)
		{
			float t = (float)h / steps, u = 1 - t;
			float wa = fmaxf(0, 1 - t * span / radius), wb = fmaxf(0, 1 - u * span / radius);
			gl3_3D_vtx_t *out = &fan[count++];
			*out = *a;
			for (int k = 0; k < 3; k++)
			{
				out->pos[k] = (u * a->pos[k] + t * b->pos[k]) +
					(fminf(u, wa * wa) * shift[i][k] + fminf(t, wb * wb) * shift[j][k]);
				out->normal[k] = u * a->normal[k] + t * b->normal[k];
			}
			for (int k = 0; k < 2; k++)
			{
				out->texCoord[k] = u * a->texCoord[k] + t * b->texCoord[k];
				out->lmTexCoord[k] = u * a->lmTexCoord[k] + t * b->lmTexCoord[k];
			}
		}
	}
	vec3_t origin;
	VectorCopy(center.pos, origin);
	for (int i = 0; i < n; i++)
	{
		float w = fmaxf(0, 1 - CliffDistance(origin, v[i].pos, rim) / radius);
		VectorMA(center.pos, fminf(1.0f / n, w*w), shift[i], center.pos);
	}
	VectorNormalize(center.normal);
	center.lightFlags = v[0].lightFlags;
	fan[0] = center;
	fan[count++] = fan[1];
	return count;
}

int
GL3_World_SlopeMask(void)
{
	if (!gl3_worldmodel->cliffShift || !cliffSmooth->value)
		return 0;
	if (naturalSlopes)
		return GL3_SURF_BENT_SLOPE;
	return (snowRim->value ? GL3_SURF_BENT_SLOPE : 0) |
		(cliffBackfaces->value ? GL3_SURF_BENT_CLIFF : 0);
}

qboolean
GL3_World_DrawCliff(const msurface_t *s, gl3drawCmd_t cmd)
{
	const gl3model_t *m = gl3_worldmodel;
	const gl3model_t *world = &m->submodels[0];
	if (!cliffSmooth->value || (naturalSlopes && !(s->flags & GL3_SURF_BENT_SLOPE)) ||
		(!naturalSlopes && (s->flags & GL3_SURF_BENT_SLOPE) && !snowRim->value) ||
		s < m->surfaces + world->firstmodelsurface ||
		s >= m->surfaces + world->firstmodelsurface + world->nummodelsurfaces)
		return false;
	gl3_3D_vtx_t fan[CLIFF_FAN];
	int count = CliffFan(m, s, fan);
	if (!count)
		return false;
	GL3_Add3DdrawCmdToBatch(fan, count, GL_TRIANGLE_FAN, cmd);
	return true;
}

void
GL3_World_SmoothNormals(gl3model_t *mod)
{
	cvar_t *on = ri.Cvar_Get("r_om_smoothnormals", "1", CVAR_ARCHIVE);
	cvar_t *ridge = ri.Cvar_Get("r_om_terrain_smooth", "1", CVAR_ARCHIVE);
	cvar_t *slopes = ri.Cvar_Get("r_om_natural_slopes", "1", CVAR_ARCHIVE);
	int i, changed = 0;

	if (!mod || !mod->surfaces || !mod->submodels)
	{
		return;
	}

	naturalSlopes = Q_stricmp(mod->name, "maps/sib1.bsp") != 0;
	snowRim = ri.Cvar_Get("r_om_snow_rim", "1", CVAR_ARCHIVE);
	cliffBackfaces = ri.Cvar_Get("r_om_cliff_backfaces", "1", CVAR_ARCHIVE);
	cliffSmooth = naturalSlopes ? slopes : ridge;
	/* submodel 0 is the world; the others are the inline models, each on its own */
	for (i = 0; i < mod->numsubmodels; i++)
	{
		const gl3model_t *sm = &mod->submodels[i];

		if ((sm->firstmodelsurface < 0) || (sm->nummodelsurfaces <= 0) ||
			(sm->firstmodelsurface + sm->nummodelsurfaces > mod->numsurfaces))
		{
			continue;
		}

		if (i == 0)
		{
			for (int j = 0; j < mod->numtexinfo; j++)
				if (!naturalSlopes || NaturalImage(mod->texinfo[j].image))
				{
					BuildCliffs(mod, sm->firstmodelsurface, sm->nummodelsurfaces);
					break;
				}
		}
		if (i == 0 && gl3_micro_supported)
			BuildBevels(mod, sm->firstmodelsurface, sm->nummodelsurfaces);
		if (on->value)
			changed += SmoothGroup(mod, sm->firstmodelsurface, sm->nummodelsurfaces);
	}

	R_Printf(PRINT_DEVELOPER, "r_om_smoothnormals: %d corners smoothed\n", changed);
}
