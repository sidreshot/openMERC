/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GL3 renderer: fog regions of Soldier of Fortune maps. Regions are
 * BSP lump 21 records; faces that belong to a region carry region polygons
 * (lump 19) on which a translucent overlay is drawn whose alpha grows with the
 * squared distance from the eye, shortened by the region's boundary planes,
 * with optional shimmer, height falloff and a far fog wall; point fog for
 * effects uses the same thickness. Package I4c: gl_fogmode 1 (linear fog on
 * interior faces while they are drawn, overlay on boundary faces only).
 *
 * Implements: SPEC-410 (Fog regions, region record, region polygons),
 *             SPEC-413 (gl_fogmode and the fog override cvars)
 */

#include "header/local.h"
#include "../../../common/header/om_fxcfg.h"
#include <stdlib.h>
#include <string.h>

#define MAX_FOG_REGIONS 256
#define MAX_FOG_PLANES 5
#define MAX_FOG_QUEUE 1024
/* pockets of one volume farther apart than this stay separate boxes */
#define FOG_BOXES 4
#define FOG_BOX_GAP 64.0f

typedef struct
{
	int numverts;
	vec3_t *verts;
} fogpoly_t;

typedef struct
{
	int kind;
	float opacity;       /* 4: maximum opacity 0..1 */
	float amplitude;     /* 8: shimmer amplitude */
	float start;         /* 12: fog start (squared units) */
	float range;         /* 16: squared units per alpha step */
	byte color[4];       /* 24 */
	int flags;           /* 28: 1 shimmer, 2 height falloff */
	float speed;         /* 32: shimmer speed */
	float farwall;       /* 36: non-zero = far fog wall */

	vec3_t mins, maxs, size;
	/* separate pockets of this volume (one box around all of them fogs the
	   clear rooms between: tsr1 volume 8). The per-pixel fog tests each. */
	vec3_t bmin[FOG_BOXES], bmax[FOG_BOXES];
	int nboxes;
	cplane_t *planes[MAX_FOG_PLANES];
	int numplanes;
	qboolean planemarked[MAX_FOG_PLANES];

	float phase[10], phasespeed[10], w[10];
} fogregion_t;

typedef struct
{
	short region;        /* -1 none */
	short numpolys;
	fogpoly_t *polys;
	/* r_om_fogcull: the face's box, and whether its region polygons cover all of it */
	float mins[3], maxs[3];
	qboolean covered;
} fogsurf_t;

static fogregion_t regions[MAX_FOG_REGIONS];
static int numregions;

/* E19 r_om_fogpix: one per-pixel fog for everything (the region table, GL3_Fog_PixFrame) */
static cvar_t *r_om_fogpix, *r_om_radialfog, *r_om_radialsky;
static cvar_t *r_om_fogshelter, *r_om_tunnelfog, *r_om_tunneltint;
static int weatherregion, numshelters;
static vec3_t sheltermins[FOG_BOXES], sheltermaxs[FOG_BOXES];
static qboolean pixon;           /* this frame */
static void PixFrame(void);
static void PixFree(void);
static void PixWall(int n);
static void Shimmer(void);
static fogsurf_t *fogsurfs;      /* per world surface */
static short *leafregion;        /* per world leaf */
static int numfogsurfs, numleafregions;
static gl3model_t *fogworld;

typedef struct
{
	msurface_t *surf;
	int region;
	qboolean model;        /* inline model: vertices in model space */
	vec3_t origin, fwd, right, up;
} fogqueued_t;

/* OpenMerc (DEVIATIONS): the queue grows. With the fixed 1024 entries an open
   map overflowed - sib1 queued up to 5400 fogged faces a frame and up to 80 %
   of them were drawn without fog, a different set every frame (the owner's
   "the level draws through the fog, sections pop in") */
static fogqueued_t *queue;
static int numqueued, capqueue;

static qboolean
FogQueueRoom(void)
{
	if (numqueued < capqueue)
	{
		return true;
	}

	{
		int cap = capqueue ? capqueue * 2 : MAX_FOG_QUEUE;
		fogqueued_t *q = realloc(queue, sizeof(*q) * cap);

		if (!q)
		{
			return false;
		}

		queue = q;
		capqueue = cap;
	}

	return true;
}

static int viewregion = -1;
static float cutdist2 = -1; /* r_om_fogcull: squared distance beyond which the eye's region is opaque, -1 off */
static void FogCullFrame(void);
static void FogTableFree(void);
static void Params(const fogregion_t *r, float *start, float *range, float *maxalpha, float color[4]);
static int cullseen, cullfaces, cullents; /* r_om_fogcull 2: faces walked / skipped, entities skipped */
static float lastcut = -1; /* cutdist2 of the frame the statistics count */
static byte regionseen[MAX_FOG_REGIONS]; /* GFX-modern volumetric fog: regions with faces walked this frame */
static int lastregion = -1;      /* region most recently processed by an overlay pass */

/* I4c: fog-region polygons drawn this frame (r_speeds 1 "fp", SPEC-413 §7) */
int gl3_c_fogpolys;

/* far wall candidates of the current pass */
static int wallregion;
static float wallbestD;

static float
FRand(float lo, float hi)
{
	return lo + (hi - lo) * ((float)rand() / (float)RAND_MAX);
}

void
GL3_Fog_FreeRegions(void)
{
	int i, j;

	if (fogsurfs)
	{
		for (i = 0; i < numfogsurfs; i++)
		{
			for (j = 0; j < fogsurfs[i].numpolys; j++)
			{
				free(fogsurfs[i].polys[j].verts);
			}

			free(fogsurfs[i].polys);
		}

		free(fogsurfs);
	}

	FogTableFree(); /* r_om_ppfog region table */
	PixFree();      /* E19 r_om_fogpix region table */
	pixon = false;
	free(leafregion);
	fogsurfs = NULL;
	leafregion = NULL;
	numfogsurfs = numleafregions = numregions = 0;
	fogworld = NULL;
	numqueued = 0;
	viewregion = lastregion = -1;
}

static void
EdgeVertex(gl3model_t *mod, int surfedge, vec3_t out)
{
	int e;

	if ((surfedge < 0) || (surfedge >= mod->numsurfedges))
	{
		VectorClear(out);
		return;
	}

	e = mod->surfedges[surfedge];

	if (e >= 0)
	{
		VectorCopy(mod->vertexes[mod->edges[e].v[0]].position, out);
	}
	else
	{
		VectorCopy(mod->vertexes[mod->edges[-e].v[1]].position, out);
	}
}

static int
FindRoot(int *parent, int x)
{
	while (parent[x] != x)
	{
		parent[x] = parent[parent[x]];
		x = parent[x];
	}

	return x;
}

/* one box around every polygon of a volume fogs the clear space between
   pockets (tsr1 volume 8: a yard and a patch, the corridor between them
   went solid orange). Keep up to FOG_BOXES boxes. */
static void
ClusterRegion(int region)
{
	enum { BUCKETS = 4096 };
	int i, n = 0, fi, a, b, k, nbox, nlinks = 0, caplinks;
	int *face, *parent, *head;
	typedef struct
	{
		short x, y, z;
		int face, next;
	} link_t;
	link_t *links;
	float (*cmn)[3], (*cmx)[3];

	for (i = 0; i < numfogsurfs; i++)
	{
		if ((fogsurfs[i].region == region) && (fogsurfs[i].numpolys > 0))
		{
			n++;
		}
	}

	regions[region].nboxes = 0;

	if (n <= 0)
	{
		return;
	}

	face = malloc(sizeof(int) * n);
	parent = malloc(sizeof(int) * n);
	head = malloc(sizeof(int) * BUCKETS);
	caplinks = n * 8;
	links = malloc(sizeof(link_t) * caplinks);

	if (!face || !parent || !head || !links)
	{
		free(face);
		free(parent);
		free(head);
		free(links);
		VectorCopy(regions[region].mins, regions[region].bmin[0]);
		VectorCopy(regions[region].maxs, regions[region].bmax[0]);
		regions[region].nboxes = (regions[region].mins[0] <= regions[region].maxs[0]) ? 1 : 0;
		return;
	}

	n = 0;

	for (i = 0; i < numfogsurfs; i++)
	{
		if ((fogsurfs[i].region == region) && (fogsurfs[i].numpolys > 0))
		{
			face[n] = i;
			parent[n] = n;
			n++;
		}
	}

	for (i = 0; i < BUCKETS; i++)
	{
		head[i] = -1;
	}

	for (fi = 0; fi < n; fi++)
	{
		const fogsurf_t *s = &fogsurfs[face[fi]];
		int c0[3], c1[3], step = 1, nx, ny, nz, x, y, z;

		for (k = 0; k < 3; k++)
		{
			c0[k] = (int)floorf((s->mins[k] - FOG_BOX_GAP * 0.5f) / FOG_BOX_GAP);
			c1[k] = (int)floorf((s->maxs[k] + FOG_BOX_GAP * 0.5f) / FOG_BOX_GAP);
		}

		nx = c1[0] - c0[0] + 1;
		ny = c1[1] - c0[1] + 1;
		nz = c1[2] - c0[2] + 1;

		if (nx < 1)
		{
			nx = 1;
		}

		if (ny < 1)
		{
			ny = 1;
		}

		if (nz < 1)
		{
			nz = 1;
		}

		while ((nx / step) * (ny / step) * (nz / step) > 512)
		{
			step++;
		}

		for (z = c0[2]; z <= c1[2]; z += step)
		{
			for (y = c0[1]; y <= c1[1]; y += step)
			{
				for (x = c0[0]; x <= c1[0]; x += step)
				{
					unsigned h = (unsigned)x * 73856093u ^ (unsigned)y * 19349663u ^ (unsigned)z * 83492791u;
					int bucket = (int)(h & (BUCKETS - 1));
					int L;

					for (L = head[bucket]; L >= 0; L = links[L].next)
					{
						int ra, rb;

						if ((links[L].x != x) || (links[L].y != y) || (links[L].z != z))
						{
							continue;
						}

						ra = FindRoot(parent, fi);
						rb = FindRoot(parent, links[L].face);

						if (ra != rb)
						{
							parent[rb] = ra;
						}
					}

					if (nlinks >= caplinks)
					{
						link_t *grown = realloc(links, sizeof(link_t) * (size_t)caplinks * 2);

						if (!grown)
						{
							continue;
						}

						links = grown;
						caplinks *= 2;
					}

					links[nlinks].x = (short)x;
					links[nlinks].y = (short)y;
					links[nlinks].z = (short)z;
					links[nlinks].face = fi;
					links[nlinks].next = head[bucket];
					head[bucket] = nlinks++;
				}
			}
		}
	}

	cmn = malloc(sizeof(float[3]) * n);
	cmx = malloc(sizeof(float[3]) * n);
	nbox = 0;

	if (cmn && cmx)
	{
		int *rootface = malloc(sizeof(int) * n);

		if (rootface)
		{
			for (fi = 0; fi < n; fi++)
			{
				int root = FindRoot(parent, fi);
				const fogsurf_t *s = &fogsurfs[face[fi]];
				int slot = -1;

				for (a = 0; a < nbox; a++)
				{
					if (rootface[a] == root)
					{
						slot = a;
						break;
					}
				}

				if (slot < 0)
				{
					slot = nbox++;
					rootface[slot] = root;

					for (k = 0; k < 3; k++)
					{
						cmn[slot][k] = s->mins[k];
						cmx[slot][k] = s->maxs[k];
					}
				}
				else
				{
					for (k = 0; k < 3; k++)
					{
						cmn[slot][k] = Q_min(cmn[slot][k], s->mins[k]);
						cmx[slot][k] = Q_max(cmx[slot][k], s->maxs[k]);
					}
				}
			}

			free(rootface);
		}
	}

	free(face);
	free(parent);
	free(head);
	free(links);

	if (!cmn || !cmx || (nbox <= 0))
	{
		free(cmn);
		free(cmx);
		VectorCopy(regions[region].mins, regions[region].bmin[0]);
		VectorCopy(regions[region].maxs, regions[region].bmax[0]);
		regions[region].nboxes = (regions[region].mins[0] <= regions[region].maxs[0]) ? 1 : 0;
		return;
	}

	/* more pockets than the table holds: join the closest pair */
	while (nbox > FOG_BOXES)
	{
		int ba = 0, bb = 1;
		float bestd = 1e30f;

		for (a = 0; a < nbox; a++)
		{
			for (b = a + 1; b < nbox; b++)
			{
				float sep = 0;

				for (k = 0; k < 3; k++)
				{
					float g = 0;

					if (cmx[a][k] < cmn[b][k])
					{
						g = cmn[b][k] - cmx[a][k];
					}
					else if (cmx[b][k] < cmn[a][k])
					{
						g = cmn[a][k] - cmx[b][k];
					}

					if (g > sep)
					{
						sep = g;
					}
				}

				if (sep < bestd)
				{
					bestd = sep;
					ba = a;
					bb = b;
				}
			}
		}

		for (k = 0; k < 3; k++)
		{
			cmn[ba][k] = Q_min(cmn[ba][k], cmn[bb][k]);
			cmx[ba][k] = Q_max(cmx[ba][k], cmx[bb][k]);
			cmn[bb][k] = cmn[nbox - 1][k];
			cmx[bb][k] = cmx[nbox - 1][k];
		}

		nbox--;
	}

	for (a = 0; a < nbox; a++)
	{
		VectorCopy(cmn[a], regions[region].bmin[a]);
		VectorCopy(cmx[a], regions[region].bmax[a]);
	}

	regions[region].nboxes = nbox;
	free(cmn);
	free(cmx);
}

/* sib1 gives the garage, stairwell and yard the same weather. Portal areas
   without sky faces separate the enclosed rooms from the snowy canyon. */
static void
FogShelters(void)
{
	vec3_t mins[MAX_MAP_AREAS], maxs[MAX_MAP_AREAS];
	qboolean sky[MAX_MAP_AREAS] = {false}, outdoor = false;
	int i, a;

	for (a = 1; a < MAX_MAP_AREAS; a++) ClearBounds(mins[a], maxs[a]);
	for (i = 0; i < numleafregions; i++)
	{
		const mleaf_t *leaf = fogworld->leafs + i;
		unsigned int j;

		a = leaf->area;
		if (a <= 0 || a >= MAX_MAP_AREAS || sky[a]) continue;
		for (j = 0; j < leaf->nummarksurfaces; j++)
		{
			if (leaf->firstmarksurface[j]->texinfo->flags & SURF_SKY)
			{
				sky[a] = outdoor = true;
				break;
			}
		}
		if (leafregion[i] != weatherregion) continue;
		AddPointToBounds(leaf->minmaxs, mins[a], maxs[a]);
		AddPointToBounds(leaf->minmaxs + 3, mins[a], maxs[a]);
	}
	if (!outdoor) return;
	for (a = 1; a < MAX_MAP_AREAS && numshelters < FOG_BOXES; a++)
	{
		if (sky[a] || mins[a][0] > maxs[a][0]) continue;
		VectorCopy(mins[a], sheltermins[numshelters]);
		VectorCopy(maxs[a], sheltermaxs[numshelters]);
		numshelters++;
	}
}

/*
 * Called by the BSP loader for IBSP v46 worlds after faces, leafs, edges and
 * surfedges are loaded.
 */
void
GL3_Fog_LoadRegions(gl3model_t *mod, const byte *mod_base, const lump_t *lfaces,
	const lump_t *lpolys, const lump_t *lregions, const lump_t *lleafs)
{
	const dface46_t *faces = (const dface46_t *)(mod_base + lfaces->fileofs);
	const int *polys = (const int *)(mod_base + lpolys->fileofs);
	const byte *rec = mod_base + lregions->fileofs;
	const dleaf46_t *leafs = (const dleaf46_t *)(mod_base + lleafs->fileofs);
	int numpolys = lpolys->filelen / 8;
	int air = 0, counts[MAX_FOG_REGIONS] = {0};
	int i, j, k;

	/* E19: the menu row exists once a map is loaded */
	if (!r_om_fogpix)
	{
		r_om_fogpix = ri.Cvar_Get("r_om_fogpix", "1", CVAR_ARCHIVE);
	}

	GL3_Fog_FreeRegions();

	numregions = lregions->filelen / 76;

	if (numregions > MAX_FOG_REGIONS)
	{
		numregions = MAX_FOG_REGIONS;
	}

	for (i = 0; i < numregions; i++, rec += 76)
	{
		fogregion_t *r = &regions[i];

		memset(r, 0, sizeof(*r));
		r->kind = LittleLong(*(const int *)(rec + 0));
		r->opacity = LittleFloat(*(const float *)(rec + 4));
		r->amplitude = LittleFloat(*(const float *)(rec + 8));
		r->start = LittleFloat(*(const float *)(rec + 12));
		r->range = LittleFloat(*(const float *)(rec + 16));
		memcpy(r->color, rec + 24, 4);
		r->flags = LittleLong(*(const int *)(rec + 28));
		r->speed = LittleFloat(*(const float *)(rec + 32));
		r->farwall = LittleFloat(*(const float *)(rec + 36));
		r->mins[0] = r->mins[1] = r->mins[2] = 999999;
		r->maxs[0] = r->maxs[1] = r->maxs[2] = -999999;

		if (r->flags & 1)
		{
			for (j = 0; j < 10; j++)
			{
				r->phase[j] = FRand(0, 20);
				r->phasespeed[j] = FRand(0.05f, 0.3f);
			}
		}
	}

	fogworld = mod;
	numfogsurfs = mod->numsurfaces;
	fogsurfs = calloc(numfogsurfs, sizeof(*fogsurfs));

	for (i = 0; i < numfogsurfs; i++)
	{
		const dface46_t *f = &faces[i];
		int region = LittleShort(f->volume);
		int first = LittleLong(f->firstpoly);
		int n = LittleShort(f->numpolys) & 0xFFFF;
		msurface_t *surf = &mod->surfaces[i];

		fogsurfs[i].region = -1;

		if ((region < 0) || (region >= numregions))
		{
			continue;
		}

		fogsurfs[i].region = region;

		/* boundary planes: faces with texinfo 0x10000, no duplicates, first 5 */
		if (surf->texinfo->flags & SOFSURF_FOGBOUNDARY)
		{
			fogregion_t *r = &regions[region];

			for (k = 0; k < r->numplanes; k++)
			{
				if (r->planes[k] == surf->plane)
				{
					break;
				}
			}

			if ((k == r->numplanes) && (r->numplanes < MAX_FOG_PLANES))
			{
				r->planes[r->numplanes++] = surf->plane;
			}
		}

		if ((first < 0) || (n <= 0) || (first + n > numpolys))
		{
			continue;
		}

		fogsurfs[i].polys = calloc(n, sizeof(fogpoly_t));
		fogsurfs[i].numpolys = n;

		for (j = 0; j < n; j++)
		{
			int fe = LittleLong(polys[(first + j) * 2]);
			int ne = LittleLong(polys[(first + j) * 2 + 1]);
			fogpoly_t *p = &fogsurfs[i].polys[j];

			if ((ne < 3) || (ne > 64))
			{
				continue;
			}

			p->verts = malloc(ne * sizeof(vec3_t));
			p->numverts = ne;

			for (k = 0; k < ne; k++)
			{
				int a;

				EdgeVertex(mod, fe + k, p->verts[k]);

				for (a = 0; a < 3; a++)
				{
					fogregion_t *r = &regions[region];

					if (p->verts[k][a] < r->mins[a])
					{
						r->mins[a] = p->verts[k][a];
					}

					if (p->verts[k][a] > r->maxs[a])
					{
						r->maxs[a] = p->verts[k][a];
					}
				}
			}
		}

		/* r_om_fogcull: box of the face, and its region polygons covering it (area within 1%) */
		{
			float facearea = 0, polyarea = 0;
			vec3_t v0, va, vb, e1, e2, c;

			fogsurfs[i].mins[0] = fogsurfs[i].mins[1] = fogsurfs[i].mins[2] = 1e30f;
			fogsurfs[i].maxs[0] = fogsurfs[i].maxs[1] = fogsurfs[i].maxs[2] = -1e30f;

			for (k = 0; k < surf->numedges; k++)
			{
				int a;

				EdgeVertex(mod, surf->firstedge + k, va);

				for (a = 0; a < 3; a++)
				{
					fogsurfs[i].mins[a] = Q_min(fogsurfs[i].mins[a], va[a]);
					fogsurfs[i].maxs[a] = Q_max(fogsurfs[i].maxs[a], va[a]);
				}

				if (k == 0)
				{
					VectorCopy(va, v0);
				}
				else if (k >= 2)
				{
					VectorSubtract(vb, v0, e1);
					VectorSubtract(va, v0, e2);
					CrossProduct(e1, e2, c);
					facearea += 0.5f * VectorLength(c);
				}

				VectorCopy(va, vb);
			}

			for (j = 0; j < n; j++)
			{
				const fogpoly_t *p = &fogsurfs[i].polys[j];

				for (k = 2; k < p->numverts; k++)
				{
					VectorSubtract(p->verts[k - 1], p->verts[0], e1);
					VectorSubtract(p->verts[k], p->verts[0], e2);
					CrossProduct(e1, e2, c);
					polyarea += 0.5f * VectorLength(c);
				}
			}

			fogsurfs[i].covered = (surf->numedges >= 3) && (polyarea >= 0.99f * facearea);
		}
	}

	for (i = 0; i < numregions; i++)
	{
		VectorSubtract(regions[i].maxs, regions[i].mins, regions[i].size);
		ClusterRegion(i);
	}

	numleafregions = lleafs->filelen / (int)sizeof(dleaf46_t);
	leafregion = malloc(numleafregions * sizeof(short));

	for (i = 0; i < numleafregions; i++)
	{
		int v = LittleShort(leafs[i].volume);

		leafregion[i] = ((v >= 0) && (v < numregions)) ? v : -1;
		if (!(LittleLong(leafs[i].contents) & CONTENTS_SOLID))
		{
			air++;
			if (leafregion[i] >= 0) counts[v]++;
		}
	}

	/* Only map-wide weather (sib1), never a local fog pocket or height fog. */
	weatherregion = -1;
	numshelters = 0;
	for (i = 0; i < numregions; i++)
	{
		if (regions[i].farwall && !(regions[i].flags & 2) && counts[i] * 10 > air * 9)
		{
			weatherregion = i;
			FogShelters();
			break;
		}
	}
}

static int
LeafRegion(const mleaf_t *leaf)
{
	int idx;

	if (!fogworld || !leafregion || !leaf)
	{
		return -1;
	}

	idx = (int)(leaf - fogworld->leafs);
	return ((idx >= 0) && (idx < numleafregions)) ? leafregion[idx] : -1;
}

int
GL3_Fog_RegionOfPoint(const vec3_t p)
{
	if (!fogworld || (fogworld != gl3_worldmodel) || !numregions)
	{
		return -1;
	}

	return LeafRegion(Mod_PointInLeaf(p, fogworld->nodes));
}

int
GL3_Fog_SurfaceRegion(msurface_t *surf)
{
	int idx;

	if (!fogworld || (fogworld != gl3_worldmodel) || !fogsurfs)
	{
		return -1;
	}

	idx = (int)(surf - fogworld->surfaces);
	return ((idx >= 0) && (idx < numfogsurfs)) ? fogsurfs[idx].region : -1;
}

/* the view leaf of SPEC-410 frame set-up step 3 decides "eye inside a region" */
void
GL3_Fog_BeginFrame(void)
{
	int i, j;
	mleaf_t *leaf, *probe;
	vec3_t p;

	numqueued = 0;
	viewregion = -1;
	cutdist2 = -1;
	pixon = false;
	memset(regionseen, 0, sizeof(regionseen));

	if (!fogworld || (fogworld != gl3_worldmodel) || !numregions)
	{
		return;
	}

	for (i = 0; i < numregions; i++)
	{
		for (j = 0; j < MAX_FOG_PLANES; j++)
		{
			regions[i].planemarked[j] = false;
		}
	}

	leaf = Mod_PointInLeaf(r_newrefdef.vieworg, fogworld->nodes);
	VectorCopy(r_newrefdef.vieworg, p);
	p[2] += leaf->contents ? 16 : -16;
	probe = Mod_PointInLeaf(p, fogworld->nodes);

	if (!(probe->contents & CONTENTS_SOLID) && (probe->cluster != leaf->cluster))
	{
		leaf = probe;
	}

	viewregion = LeafRegion(leaf);
	FogCullFrame();
	PixFrame();
}

/*
 * GFX-modern r_om_fogcull (roadmap phase 1.2): a face of the eye's region whose
 * region polygons cover it gets an overlay alpha from its squared distance to
 * the eye alone (no plane shortening with the eye inside). Where the region
 * reaches full opacity (opacity 1, no height falloff, gl_fogmode 0) a face lying
 * entirely beyond that distance - plus the largest shimmer offset - is drawn as
 * plain fog colour: it is skipped together with its overlay. Entities of that
 * region beyond it likewise. Sky faces and fog boundary faces are never skipped
 * (the sky box and the curtains in front of other regions need them).
 */
static void
FogCullFrame(void)
{
	static cvar_t *fogcull;
	const fogregion_t *r;
	float start, range, maxalpha, color[4], amp;

	cutdist2 = -1;

	if (!fogcull)
	{
		fogcull = ri.Cvar_Get("r_om_fogcull", "0", CVAR_ARCHIVE); /* off: see GFX-modern.md, no gain on the shipped maps */
	}

	if ((fogcull->value == 2) && ((gl3_framecount % 60) == 0))
	{
		R_Printf(PRINT_ALL, "OMFOGCULL region %d cut %.0f faces %d skipped %d ents %d\n", viewregion,
			(lastcut > 0) ? sqrtf(lastcut) : 0.0f, cullseen, cullfaces, cullents);
	}

	cullseen = cullfaces = cullents = 0;
	lastcut = -1;

	/* not with the night-vision goggles (their own look of the scene) */
	if (!fogcull->value || (viewregion < 0) || (viewregion >= numregions) || (int)gl_fogmode->value != 0 ||
		(r_newrefdef.rdflags & SOF_RDF_IRGOGGLES))
	{
		return;
	}

	r = &regions[viewregion];
	Params(r, &start, &range, &maxalpha, color);

	if ((maxalpha < 255.0f) || (range <= 0) || ((r->flags & 2) && (r->size[2] > 0)))
	{
		return;
	}

	amp = (gl_fogdensityrange->value >= 0) ? gl_fogdensityrange->value : r->amplitude;
	/* full alpha at D = start + range * 255 (the overlay floors a, so 256 steps); shimmer lowers D by up to amp^2 */
	cutdist2 = (start + range * 256.0f + ((r->flags & 1) ? amp * amp : 0)) * 1.02f + 16.0f;
	lastcut = cutdist2;
}

static float
BoxDist2(const float *mins, const float *maxs, const float *p)
{
	float d2 = 0;
	int a;

	for (a = 0; a < 3; a++)
	{
		float o = (p[a] < mins[a]) ? mins[a] - p[a] : ((p[a] > maxs[a]) ? p[a] - maxs[a] : 0);

		d2 += o * o;
	}

	return d2;
}

/* true: the world face is hidden in opaque fog of the eye's region (skip it and its overlay) */
qboolean
GL3_Fog_CullSurface(msurface_t *surf)
{
	int idx;
	const fogsurf_t *fs;

	if ((cutdist2 < 0) || !fogsurfs || (fogworld != gl3_worldmodel))
	{
		return false;
	}

	idx = (int)(surf - fogworld->surfaces);

	if ((idx < 0) || (idx >= numfogsurfs))
	{
		return false;
	}

	fs = &fogsurfs[idx];

	if ((fs->region != viewregion) || !fs->covered || (surf->texinfo->flags & (SOFSURF_SKY | SOFSURF_FOGBOUNDARY)))
	{
		return false;
	}

	cullseen++;

	if (BoxDist2(fs->mins, fs->maxs, r_newrefdef.vieworg) > cutdist2)
	{
		cullfaces++;
		return true;
	}

	return false;
}

/* true: an entity at p (radius rad) in the eye's region lies wholly in its opaque fog */
qboolean
GL3_Fog_CullPoint(const vec3_t p, float rad)
{
	vec3_t d;
	float dist;

	if ((cutdist2 < 0) || (GL3_Fog_RegionOfPoint(p) != viewregion))
	{
		return false;
	}

	VectorSubtract(p, r_newrefdef.vieworg, d);
	dist = VectorLength(d) - rad;
	if ((dist > 0) && (dist * dist > cutdist2))
	{
		cullents++;
		return true;
	}

	return false;
}

/* true: an inline model (box mins/maxs in world space) lies in the opaque fog and every face of it carries the
   overlay (faces without region polygons are drawn unfogged, so such a model is kept) */
qboolean
GL3_Fog_CullModel(const gl3model_t *model, const vec3_t mins, const vec3_t maxs)
{
	vec3_t c, s;
	int i;

	if ((cutdist2 < 0) || !fogsurfs || (fogworld != gl3_worldmodel))
	{
		return false;
	}

	for (i = 0; i < model->nummodelsurfaces; i++)
	{
		int idx = model->firstmodelsurface + i;

		if ((idx < 0) || (idx >= numfogsurfs) || !fogsurfs[idx].covered)
		{
			return false;
		}
	}

	VectorAdd(mins, maxs, c);
	VectorScale(c, 0.5f, c);
	VectorSubtract(maxs, mins, s);
	return GL3_Fog_CullPoint(c, 0.5f * VectorLength(s));
}

/* the distance at which the eye's fog is opaque, 0 = none (r_om_fogcull statistics) */
float
GL3_Fog_CullDistance(void)
{
	return (cutdist2 > 0) ? sqrtf(cutdist2) : 0;
}

/* a boundary face walked this frame marks its plane */
void
GL3_Fog_MarkBoundaryPlane(msurface_t *surf)
{
	int region = GL3_Fog_SurfaceRegion(surf), k;

	if (region < 0)
	{
		return;
	}

	for (k = 0; k < regions[region].numplanes; k++)
	{
		if (regions[region].planes[k] == surf->plane)
		{
			regions[region].planemarked[k] = true;
		}
	}
}

void
GL3_Fog_QueueSurface(msurface_t *surf, entity_t *ent)
{
	(void)ent;

	int region = GL3_Fog_SurfaceRegion(surf);

	/* I4c: with gl_fogmode 1 only boundary faces get the overlay (interior faces are fogged while drawn) */
	if ((int)gl_fogmode->value == 1 && !(surf->texinfo->flags & SOFSURF_FOGBOUNDARY))
	{
		return;
	}

	if ((region >= 0) && (region < MAX_FOG_REGIONS))
	{
		regionseen[region] = 1;
	}

	if ((region >= 0) && FogQueueRoom())
	{
		queue[numqueued].surf = surf;
		queue[numqueued].region = region;
		queue[numqueued].model = false;
		numqueued++;
	}
}

/*
 * A face of an inline brush model: the model's region is the region of the
 * world leaf containing its bounding-box centre plus origin; the eye is
 * taken relative to the model origin (SPEC-410 Fog regions, Inline brush models).
 */
void
GL3_Fog_QueueModelSurface(msurface_t *surf, int region, const vec3_t origin, const vec3_t angles)
{
	int idx;
	vec3_t a;

	if (!fogworld || (fogworld != gl3_worldmodel) || (region < 0) || !FogQueueRoom())
	{
		return;
	}

	/* I4c: gl_fogmode 1, see GL3_Fog_QueueSurface */
	if ((int)gl_fogmode->value == 1 && !(surf->texinfo->flags & SOFSURF_FOGBOUNDARY))
	{
		return;
	}

	idx = (int)(surf - fogworld->surfaces);

	if ((idx < 0) || (idx >= numfogsurfs) || !fogsurfs[idx].numpolys)
	{
		return;
	}

	if (region < MAX_FOG_REGIONS)
	{
		regionseen[region] = 1;
	}

	queue[numqueued].surf = surf;
	queue[numqueued].region = region;
	queue[numqueued].model = true;
	VectorCopy(origin, queue[numqueued].origin);
	a[0] = -angles[0];
	a[1] = angles[1];
	a[2] = -angles[2];
	AngleVectors(a, queue[numqueued].fwd, queue[numqueued].right, queue[numqueued].up);
	numqueued++;
}

/* om_gfx.cfg, once the filesystem can answer. A missing file keeps the built-in numbers. */
static int fxcfg_loaded;

void
GL3_FxCfg_Load(void)
{
	char *buf = NULL;
	char *text;
	int len;

	if (!ri.FS_LoadFile)
	{
		return;
	}

	len = ri.FS_LoadFile("om_gfx.cfg", (void **)&buf);
	fxcfg_loaded = 1;

	if (len <= 0 || !buf)
	{
		if (buf)
		{
			ri.FS_FreeFile(buf);
		}

		OM_FxCfg_UseText("");
		return;
	}

	text = (char *)malloc((size_t)len + 1);

	if (!text)
	{
		ri.FS_FreeFile(buf);
		OM_FxCfg_UseText("");
		return;
	}

	memcpy(text, buf, (size_t)len);
	text[len] = 0;
	ri.FS_FreeFile(buf);
	OM_FxCfg_UseText(text);
	free(text);
}

void
GL3_FxCfg_Ensure(void)
{
	if (!fxcfg_loaded)
	{
		GL3_FxCfg_Load();
	}
}

/* region parameters with the cvar overrides (SPEC-410 Parameters) */
static void
Params(const fogregion_t *r, float *start, float *range, float *maxalpha, float color[4])
{
	const char *map = "";
	float k;

	*start = (gl_fogstart->value >= 0) ? gl_fogstart->value : r->start;
	*range = (gl_fogend->value >= 0) ? gl_fogend->value : r->range;
	*maxalpha = (gl_fogdensity->value >= 0) ? gl_fogdensity->value * 255.0f : 255.0f * r->opacity;
	GL3_FxCfg_Ensure();

	if (gl3_worldmodel && gl3_worldmodel->name[0])
	{
		map = gl3_worldmodel->name;
	}

	/* Default keys multiply by 1, so the picture stays. A changed file scales it. */
	k = OM_FxCfg_FogMul(map);
	*maxalpha *= k;

	if (*maxalpha > 255.0f)
	{
		*maxalpha = 255.0f;
	}

	if (*maxalpha < 0.0f)
	{
		*maxalpha = 0.0f;
	}

	color[0] = r->color[0];
	color[1] = r->color[1];
	color[2] = r->color[2];
	color[3] = r->color[3];

	if (gl_fogcolor->value >= 0)
	{
		float c[3] = {0, 0, 0};

		sscanf(gl_fogcolor->string, "%f %f %f", &c[0], &c[1], &c[2]);
		color[0] = c[0];
		color[1] = c[1];
		color[2] = c[2];
	}
}

/* fog thickness D of a point (SPEC-410) */
static float
ThicknessEye(int region, const vec3_t p, const float *eye)
{
	fogregion_t *r = &regions[region];
	vec3_t d;
	float D, D0;
	int k;

	VectorSubtract(p, eye, d);
	D = D0 = DotProduct(d, d);

	if (viewregion != region)
	{
		for (k = 0; k < r->numplanes; k++)
		{
			cplane_t *pl = r->planes[k];
			float a, b;

			if (r->planemarked[k])
			{
				continue;
			}

			a = DotProduct(pl->normal, eye) - pl->dist;
			b = pl->dist - DotProduct(pl->normal, p);

			if ((a != 0) && (b != 0) && ((a > 0) != (b > 0)))
			{
				r->planemarked[k] = true;
				continue;
			}

			if (a * a + b * b > 0)
			{
				float t = D0 * b * b / (a * a + b * b);

				if (t < D)
				{
					D = t;
				}
			}
		}
	}

	if (r->flags & 1)
	{
		int idx = ((int)floorf(fabsf(p[0]) + fabsf(p[1]) + fabsf(p[2]))) % 10;

		D += r->w[idx];
	}

	return D;
}

static float
Thickness(int region, const vec3_t p)
{
	return ThicknessEye(region, p, r_newrefdef.vieworg);
}

static float
OverlayAlpha(int region, const vec3_t p, float D)
{
	fogregion_t *r = &regions[region];
	float start, range, maxalpha, color[4], a;

	Params(r, &start, &range, &maxalpha, color);

	a = (range != 0) ? (D - start) / range : 0;

	if (a < 0)
	{
		a = 0;
	}

	if (a > maxalpha)
	{
		a = maxalpha;
	}

	if ((r->flags & 2) && (r->size[2] > 0))
	{
		float h = (r->maxs[2] - p[2]) / r->size[2];

		a *= h * h;
	}

	return floorf(a);
}

/*
 * The fog of the region the eye is in, for screen-space passes that run after
 * the overlay (SSAO, SSR): out[0..3] start, range (squared units), maximum
 * alpha 0..1, height falloff on; out[4..5] maxs z and size z of the region,
 * out[6] the overlay dim of the volumetric fog. The overlay alpha of a pixel at
 * squared distance D is a = min(max((D - start) / range, 0) / 255, max alpha), dimmed to
 * a * mix(dim, 1, a) (GL3_Fog_DimAlpha). False when the eye is
 * in no region (or fog is off or a debug mode).
 */
qboolean
GL3_Fog_ViewFog(float out[7])
{
	float start, range, maxalpha, color[4];
	const fogregion_t *r;
	int mode = gl_fogmode ? (int)gl_fogmode->value : 0;

	if (!fogworld || (fogworld != gl3_worldmodel) || (viewregion < 0) || (viewregion >= numregions) ||
		(mode == 2) || (mode == 3))
	{
		return false;
	}

	r = &regions[viewregion];
	Params(r, &start, &range, &maxalpha, color);

	if (range == 0)
	{
		return false;
	}

	out[0] = start;
	out[1] = range;
	out[2] = Q_min(maxalpha / 255.0f, 1.0f);
	out[3] = ((r->flags & 2) && (r->size[2] > 0)) ? 1 : 0;
	out[4] = r->maxs[2];
	out[5] = r->size[2];
	out[6] = GL3_VolFog_OverlayDim();
	return true;
}

/* the colour (0..1) of the fog the eye is in; false outside one (r_om_skyfill fills the map's holes with it) */
qboolean
GL3_Fog_ViewColor(float c[3])
{
	float start, range, maxalpha, color[4];

	if (!fogworld || (fogworld != gl3_worldmodel) || (viewregion < 0) || (viewregion >= numregions))
	{
		return false;
	}

	Params(&regions[viewregion], &start, &range, &maxalpha, color);
	c[0] = color[0] / 255.0f;
	c[1] = color[1] / 255.0f;
	c[2] = color[2] / 255.0f;
	return true;
}

int
GL3_Fog_NumRegions(void)
{
	return (fogworld && (fogworld == gl3_worldmodel)) ? numregions : 0;
}

/*
 * GFX-modern r_om_volfog (gl3_post.c): the regions seen this frame (faces
 * walked, or the eye inside), nearest first, at most max. Per region 8 vec4:
 * mins + extinction per unit, maxs + height falloff, colour (0..1) + maximum
 * opacity, then 5 half-spaces (inside normal, dist) from the boundary planes;
 * unused ones are always inside. The extinction is 2 / the distance at which
 * the overlay reaches its maximum (start + range * max alpha, squared units).
 * A short distance inside a long box is stretched along that box, so the march
 * is not already opaque one doorway in. A floor or ceiling plane of a
 * height-falloff box is left open: the march feathers 80 units above the top.
 */
int
GL3_Fog_VolumeRegions(float *out, int max)
{
	int i, j, k, n = 0, idx[MAX_FOG_REGIONS];
	float dist[MAX_FOG_REGIONS];

	if (!fogworld || (fogworld != gl3_worldmodel) || ((int)gl_fogmode->value == 2) ||
		((int)gl_fogmode->value == 3))
	{
		return 0;
	}

	for (i = 0; i < numregions; i++)
	{
		fogregion_t *r = &regions[i];
		float d2 = 0;

		if (!regionseen[i] && (i != viewregion))
		{
			continue;
		}

		d2 = 1e30f;

		if (r->nboxes > 0)
		{
			int box;

			for (box = 0; box < r->nboxes; box++)
			{
				float bd = BoxDist2(r->bmin[box], r->bmax[box], r_newrefdef.vieworg);

				if (bd < d2)
				{
					d2 = bd;
				}
			}
		}
		else
		{
			for (k = 0; k < 3; k++)
			{
				float e = r_newrefdef.vieworg[k];
				float o = (e < r->mins[k]) ? r->mins[k] - e : ((e > r->maxs[k]) ? e - r->maxs[k] : 0);

				d2 += o * o;
			}
		}

		/* insertion by distance */
		for (j = n; (j > 0) && (dist[j - 1] > d2); j--)
		{
			dist[j] = dist[j - 1];
			idx[j] = idx[j - 1];
		}

		dist[j] = d2;
		idx[j] = i;
		n++;
	}

	{
		int written = 0;

		for (i = 0; (i < n) && (written < max); i++)
		{
			fogregion_t *r = &regions[idx[i]];
			int nb = (r->nboxes > 0) ? r->nboxes : 1;
			int box;

			for (box = 0; (box < nb) && (written < max); box++)
			{
				const float *bm = (r->nboxes > 0) ? r->bmin[box] : r->mins;
				const float *bx = (r->nboxes > 0) ? r->bmax[box] : r->maxs;
				float *o = out + written * 32;
				float start, range, maxalpha, color[4], full;

				float span, along;

				Params(r, &start, &range, &maxalpha, color);
				full = start + range * maxalpha;
				full = (full > 1.0f) ? sqrtf(full) : 1.0f;
				/* range is squared units, so a range of 10 is full opacity in one doorway.
				   In a long box the march reaches that same opacity along the box. */
				span = bx[0] - bm[0];
				if ((bx[1] - bm[1]) > span)
				{
					span = bx[1] - bm[1];
				}

				if ((full < 96.0f) && (span > full * 4.0f))
				{
					along = span * 0.30f;

					if (along < 160.0f)
					{
						along = 160.0f;
					}

					if (along > 480.0f)
					{
						along = 480.0f;
					}

					if (along > full)
					{
						full = along;
					}
				}

				VectorCopy(bm, o);
				o[3] = 2.0f / full;
				VectorCopy(bx, (o + 4));
				o[7] = ((r->flags & 2) && (bx[2] > bm[2])) ? 1 : 0;
				o[8] = color[0] / 255.0f;
				o[9] = color[1] / 255.0f;
				o[10] = color[2] / 255.0f;
				o[11] = (range > 0) ? maxalpha / 255.0f : 0;

				for (k = 0; k < MAX_FOG_PLANES; k++)
				{
					float *pl = o + 12 + k * 4;

					pl[0] = pl[1] = pl[2] = 0;
					pl[3] = -1;

					if (k < r->numplanes)
					{
						cplane_t *p = r->planes[k];
						float lo = 1e30f, hi = -1e30f;
						int c;

						/* a height-falloff box feathers above its top in the march; a floor or
						   ceiling plane would cut that feather back to the hard edge */
						if ((r->flags & 2) && (fabsf(p->normal[2]) > 0.7f))
						{
							continue;
						}

						/* the inside is the side holding most of this pocket */
						for (c = 0; c < 8; c++)
						{
							vec3_t v;
							float d;

							v[0] = (c & 1) ? bx[0] : bm[0];
							v[1] = (c & 2) ? bx[1] : bm[1];
							v[2] = (c & 4) ? bx[2] : bm[2];
							d = DotProduct(p->normal, v) - p->dist;
							lo = (d < lo) ? d : lo;
							hi = (d > hi) ? d : hi;
						}

						if (hi >= -lo)
						{
							VectorCopy(p->normal, pl);
							pl[3] = p->dist - 1;
						}
						else
						{
							VectorNegate(p->normal, pl);
							pl[3] = -p->dist - 1;
						}
					}
				}

				written++;
			}
		}

		return written;
	}
}

/* point fog for effects (SPEC-410 Point fog): factor f and colour */
float
GL3_Fog_PointFactor(int region, const vec3_t p, float fogcolor_out[4])
{
	float start, range, maxalpha, color[4], D, a, f;
	int src;

	if ((region < 0) || (region >= numregions) || (gl_fogmode->value == 2))
	{
		return 0;
	}

	D = Thickness(region, p);
	src = (lastregion >= 0) ? lastregion : region;
	Params(&regions[src], &start, &range, &maxalpha, color);

	a = (range != 0) ? (D - start) / range : 0;

	if (a < 0)
	{
		a = 0;
	}

	if (a > maxalpha)
	{
		a = maxalpha;
	}

	f = a / 255.0f;

	if (f > 1)
	{
		f = 1;
	}

	fogcolor_out[0] = color[0] / 255.0f;
	fogcolor_out[1] = color[1] / 255.0f;
	fogcolor_out[2] = color[2] / 255.0f;
	fogcolor_out[3] = color[3] / 255.0f;
	return f;
}

/* I4b: OpenGL linear fog of a region for Ghoul models with ghl_obj_fog 0 (SPEC-411 §5 step 10):
   start = offset 12 + 90, end = offset 16 / offset 4 (offset 16 when offset 4 is 0) */
qboolean
GL3_Fog_RegionLinear(int region, float *start, float *end, float color[4])
{
	const fogregion_t *r;

	if ((region < 0) || (region >= numregions))
	{
		return false;
	}

	r = &regions[region];
	*start = r->start + 90;
	*end = (r->opacity != 0) ? r->range / r->opacity : r->range;
	color[0] = r->color[0] / 255.0f;
	color[1] = r->color[1] / 255.0f;
	color[2] = r->color[2] / 255.0f;
	color[3] = r->color[3] / 255.0f;
	return true;
}

/* ------------------------------------------------------------------
 * I4c: gl_fogmode 1 - interior faces of a region are drawn with OpenGL
 * linear fog (start = offset 12 + 90, end = offset 16 / offset 4, or
 * offset 16 when offset 4 is 0, colour = region colour); boundary faces
 * keep the overlay (SPEC-410 Fog regions). The cvar overrides replace the
 * offsets as for the overlay.
 * ------------------------------------------------------------------ */

static qboolean
HardwareMode(void)
{
	return gl_fogmode && ((int)gl_fogmode->value == 1) && !pixon; /* E19: r_om_fogpix fogs per pixel */
}

/* the region whose linear fog a world face gets while drawn, or -1 (also -1 outside gl_fogmode 1) */
int
GL3_Fog_HardwareRegion(msurface_t *surf)
{
	int region;

	if (!HardwareMode() || (surf->texinfo->flags & SOFSURF_FOGBOUNDARY))
	{
		return -1;
	}

	region = GL3_Fog_SurfaceRegion(surf);
	return ((region >= 0) && (region < numregions)) ? region : -1;
}

/* the same for a face of an inline model in the model's region (faces that carry region polygons) */
int
GL3_Fog_HardwareModelRegion(msurface_t *surf, int modelregion)
{
	int idx;

	if (!HardwareMode() || (modelregion < 0) || (modelregion >= numregions) || !fogworld ||
		(fogworld != gl3_worldmodel) || (surf->texinfo->flags & SOFSURF_FOGBOUNDARY))
	{
		return -1;
	}

	idx = (int)(surf - fogworld->surfaces);

	if ((idx < 0) || (idx >= numfogsurfs) || !fogsurfs[idx].numpolys)
	{
		return -1;
	}

	return modelregion;
}

void
GL3_Fog_HardwareParams(int region, float *start, float *end, float color[3])
{
	const fogregion_t *r = &regions[region];
	float s, range, maxalpha, col[4], opacity;

	Params(r, &s, &range, &maxalpha, col);
	opacity = maxalpha / 255.0f;
	*start = s + 90;
	*end = (opacity != 0) ? range / opacity : range;
	color[0] = col[0] / 255.0f;
	color[1] = col[1] / 255.0f;
	color[2] = col[2] / 255.0f;
}

/* fills the fog fields of the 3D uniform block for a region; returns true if they changed */
qboolean
GL3_Fog_SetHardwareFog(int region, gl3Uni3D_t *u)
{
	hmm_vec4 color, plane, params;
	vec3_t fwd, right, up;
	float start, end, c[3];

	if ((region < 0) || (region >= numregions) || !HardwareMode())
	{
		if (u->fogParams.Z != 0)
		{
			u->fogParams.Z = 0;
			return true;
		}

		return false;
	}

	GL3_Fog_HardwareParams(region, &start, &end, c);
	AngleVectors(r_newrefdef.viewangles, fwd, right, up);
	color = HMM_Vec4(c[0], c[1], c[2], 1);
	plane = HMM_Vec4(fwd[0], fwd[1], fwd[2], -DotProduct(fwd, r_newrefdef.vieworg));
	params = HMM_Vec4(start, end, 1, 0);

	if (!memcmp(&color, &u->fogColor, sizeof(color)) && !memcmp(&plane, &u->fogPlane, sizeof(plane)) &&
		!memcmp(&params, &u->fogParams, sizeof(params)))
	{
		return false;
	}

	u->fogColor = color;
	u->fogPlane = plane;
	u->fogParams = params;
	return true;
}

/* the same for the effect batch (translucent world faces) */
void
GL3_Fog_SetHardwareFxState(int region, gl3fxstate_t *st)
{
	float start, end, c[3];

	/* E19: per pixel in the effect shader, whatever region the face is in (the view may cross another one) */
	if (pixon)
	{
		st->fogmode = ((st->blend == 2) || (st->blend == 3)) ? 3 : 2; /* an additive face only fades */
		return;
	}

	if ((region < 0) || (region >= numregions) || !HardwareMode())
	{
		return;
	}

	GL3_Fog_HardwareParams(region, &start, &end, c);
	st->fogmode = 1;
	st->fogstart = start;
	st->fogend = end;
	st->fogcolor[0] = c[0];
	st->fogcolor[1] = c[1];
	st->fogcolor[2] = c[2];
	st->fogcolor[3] = 1;
}

/* shimmer animation, once per rendered frame */
static void
Shimmer(void)
{
	int i, j;

	for (i = 0; i < numregions; i++)
	{
		fogregion_t *r = &regions[i];
		float speed = (gl_fogtime->value >= 0) ? gl_fogtime->value : r->speed;
		float amp = (gl_fogdensityrange->value >= 0) ? gl_fogdensityrange->value : r->amplitude;

		if (!(r->flags & 1))
		{
			continue;
		}

		for (j = 0; j < 10; j++)
		{
			float c;

			r->phase[j] += r->phasespeed[j] * speed;
			c = cosf(r->phase[j]) * amp;
			r->w[j] = c * fabsf(c);
		}
	}
}

static void
DrawFarWall(int region)
{
	gl3fxstate_t st;
	gl3fxvtx_t v[4];
	vec3_t fwd, right, up, centre;
	float start, range, maxalpha, color[4];
	int i, j;
	static const float corner[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}};

	Params(&regions[region], &start, &range, &maxalpha, color);
	AngleVectors(r_newrefdef.viewangles, fwd, right, up);
	VectorMA(r_newrefdef.vieworg, 2000, fwd, centre);

	for (i = 0; i < 4; i++)
	{
		for (j = 0; j < 3; j++)
		{
			v[i].pos[j] = centre[j] + 2500 * corner[i][0] * right[j] + 2500 * corner[i][1] * up[j];
		}

		v[i].st[0] = v[i].st[1] = 0;
		v[i].rgba[0] = color[0] / 255.0f;
		v[i].rgba[1] = color[1] / 255.0f;
		v[i].rgba[2] = color[2] / 255.0f;
		v[i].rgba[3] = color[3] / 255.0f;
	}

	GL3_FX_DefaultState(&st);
	st.blend = 1;
	st.alphatest = false;
	GL3_FX_SetState(&st);
	GL3_FX_Add(v, 4, GL_TRIANGLE_FAN);
}

/* gl_fogmode 3: a colour derived from the polygon's identity */
static void
DebugColor(int id, float out[4])
{
	unsigned h = (unsigned)id * 2654435761u;

	out[0] = ((h >> 0) & 255) / 255.0f;
	out[1] = ((h >> 8) & 255) / 255.0f;
	out[2] = ((h >> 16) & 255) / 255.0f;
	out[3] = 0.8f;
}

static void DrawQueued(int from, int to, int mode);

/* one overlay pass over the queued faces (SPEC-410 World part of a frame, steps 7 and 9) */
void
GL3_Fog_DrawPass(qboolean first)
{
	int n;
	int mode = (int)gl_fogmode->value;

	n = numqueued;
	numqueued = 0;

	if (first)
	{
		gl3_c_fogpolys = 0; /* SPEC-AMEND-006 I4c.4: "fp" restarts with the first overlay pass of the frame */
	}

	if (pixon && first && fogworld && (fogworld == gl3_worldmodel))
	{
		PixWall(n);
	}

	if (!fogworld || (fogworld != gl3_worldmodel) || (mode == 2) || (n == 0) || pixon)
	{
		return; /* E19: with r_om_fogpix the screen pass and the shaders fog everything (no overlay) */
	}

	if (first)
	{
		Shimmer();
	}

	wallregion = -1;
	wallbestD = 1e30f;

	DrawQueued(0, n, mode);

	if (first && (mode != 3))
	{
		if ((viewregion >= 0) && (regions[viewregion].farwall != 0))
		{
			DrawFarWall(viewregion);
		}
		else if (wallregion >= 0)
		{
			DrawFarWall(wallregion);
		}
	}

	GL3_FX_Flush();
}

/*
 * I4c: the overlay of one translucent world face, drawn right after the face in
 * the sorted pass (SPEC-410 Alpha surfaces: "The fog overlay for the surface is
 * drawn immediately after it"). The world walk also queues such faces for the
 * first overlay pass (classification step 3), so the original draws their
 * overlay twice: black box, r_speeds 1 "fp" in irq3b 659 and the kos1 water
 * pixels match only with both.
 */
void
GL3_Fog_DrawSurfaceNow(msurface_t *surf)
{
	int mode = (int)gl_fogmode->value;
	int region;

	if (pixon)
	{
		return; /* E19: the face fogs itself */
	}

	if (!fogworld || (fogworld != gl3_worldmodel) || (mode == 2) || !FogQueueRoom())
	{
		return;
	}

	/* gl_fogmode 1: interior faces get linear fog while drawn, only boundary faces an overlay */
	if ((mode == 1) && !(surf->texinfo->flags & SOFSURF_FOGBOUNDARY))
	{
		return;
	}

	region = GL3_Fog_SurfaceRegion(surf);

	if ((region < 0) || (region >= numregions))
	{
		return;
	}

	/* the face uses the queue slot after the faces collected so far, which stay queued */
	queue[numqueued].surf = surf;
	queue[numqueued].region = region;
	queue[numqueued].model = false;
	DrawQueued(numqueued, numqueued + 1, mode);
	GL3_FX_Flush();
}

/*
 * GFX-modern r_om_ppfog (docs/impl/GFX-modern.md 10): the overlay alpha of a
 * world face is evaluated per fragment instead of per vertex and interpolated.
 * The CPU pass over the vertices still runs (plane marking, far wall choice);
 * the planes left unmarked after it, the region parameters and the eye go to
 * the effect shader, the shimmer offset of each vertex goes in its alpha.
 * Faces of inline models keep the per-vertex overlay.
 */
static cvar_t *r_om_ppfog;

static qboolean
PerPixel(int mode)
{
	if (!r_om_ppfog)
	{
		r_om_ppfog = ri.Cvar_Get("r_om_ppfog", "1", CVAR_ARCHIVE);
	}

	return (r_om_ppfog->value != 0) && (mode != 3);
}

/* overlay alpha scale: the volumetric fog takes over part of the overlay (gl3_volfog.c) */
/* the dim of the overlay where the volumetric fog adds its own: only the thin fog near the eye is dimmed,
   the dim fades out towards full opacity. A plain a * dim (0.85) never let the fog become opaque, so the
   distance stayed 15% visible and every section the view walk added there showed (owner: "I see the
   sections being drawn live", sib1) */
float
GL3_Fog_DimAlpha(float a, float dim)
{
	return a * (dim + (1.0f - dim) * a);
}

static float
OverlayDim(void)
{
	return GL3_VolFog_OverlayDim();
}

/*
 * r_om_ppfog for world faces in one batch: the parameters of every region go
 * to a small float texture (8 texels per region row: start, range, max alpha,
 * height falloff | maxs z, size z, dim, planes | up to 5 shortening planes),
 * the vertex carries its region (s) and shimmer offset (t), the colour stays
 * in the vertex colour. All world overlays then share one effect state
 * (before: a state change and a draw per polygon). Plane marking and the far
 * wall run over all queued faces first, so the table is final when drawn.
 */
#define FOGTAB_W 8

static GLuint fogtab;
static float *fogtabdata, *fogtablast;
static int fogtabrows;

GLuint
GL3_Fog_TableTexture(void)
{
	return fogtab;
}

static void
FogTableFree(void)
{
	if (fogtab)
	{
		glDeleteTextures(1, &fogtab);
		fogtab = 0;
	}

	free(fogtabdata);
	free(fogtablast);
	fogtabdata = fogtablast = NULL;
	fogtabrows = 0;
}

static qboolean
FogTableUpload(void)
{
	int i, k, n = numregions;
	size_t size = (size_t)n * FOGTAB_W * 4 * sizeof(float);

	if (n <= 0)
	{
		return false;
	}

	if (fogtabrows != n)
	{
		FogTableFree();
		fogtabdata = calloc(1, size);
		fogtablast = calloc(1, size);

		if (!fogtabdata || !fogtablast)
		{
			FogTableFree();
			return false;
		}

		glGenTextures(1, &fogtab);
		GL3_SelectTMU(GL_TEXTURE4);
		glBindTexture(GL_TEXTURE_2D, fogtab);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, FOGTAB_W, n, 0, GL_RGBA, GL_FLOAT, NULL);
		GL3_SelectTMU(GL_TEXTURE0);
		fogtabrows = n;
		memset(fogtablast, 0xff, size); /* forces the first upload */
	}

	for (i = 0; i < n; i++)
	{
		const fogregion_t *r = &regions[i];
		float *t = fogtabdata + i * FOGTAB_W * 4;
		float start, range, maxalpha, color[4];
		int np = 0;

		Params(r, &start, &range, &maxalpha, color);
		memset(t, 0, FOGTAB_W * 4 * sizeof(float));
		t[0] = start;
		t[1] = range;
		t[2] = maxalpha;
		t[3] = ((r->flags & 2) && (r->size[2] > 0)) ? 1 : 0;
		t[4] = r->maxs[2];
		t[5] = r->size[2];
		t[6] = OverlayDim();

		if (viewregion != i)
		{
			for (k = 0; (k < r->numplanes) && (np < 5); k++)
			{
				if (!r->planemarked[k])
				{
					float *pl = t + 8 + np * 4;

					VectorCopy(r->planes[k]->normal, pl);
					pl[3] = r->planes[k]->dist;
					np++;
				}
			}
		}

		t[7] = (float)np;
	}

	if (memcmp(fogtabdata, fogtablast, size))
	{
		GL3_SelectTMU(GL_TEXTURE4);
		glBindTexture(GL_TEXTURE_2D, fogtab);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, FOGTAB_W, n, GL_RGBA, GL_FLOAT, fogtabdata);
		GL3_SelectTMU(GL_TEXTURE0);
		memcpy(fogtablast, fogtabdata, size);
	}

	return true;
}

/* draws the overlay of the queued faces from .. to - 1 */
static void
DrawQueued(int from, int to, int mode)
{
	gl3fxstate_t st, tst;
	int i, j, k;
	qboolean pp = PerPixel(mode);
	float dim = OverlayDim();

	GL3_FX_DefaultState(&st);
	st.blend = 1;
	st.alphatest = false;
	st.polyoffset = (gl_offsetfactor->value != 0) || (gl_offsetunits->value != 0);
	GL3_FX_SetState(&st);

	if (pp)
	{
		/* pass 1: plane marking and the far wall candidate over every queued world face */
		for (i = from; i < to; i++)
		{
			const fogqueued_t *q = &queue[i];
			const fogsurf_t *fs = &fogsurfs[q->surf - fogworld->surfaces];
			const fogregion_t *r = &regions[q->region];

			if (q->model)
			{
				continue;
			}

			for (j = 0; j < fs->numpolys; j++)
			{
				const fogpoly_t *p = &fs->polys[j];

				for (k = 0; p->verts && (k < p->numverts); k++)
				{
					float D = ThicknessEye(q->region, p->verts[k], r_newrefdef.vieworg);

					if ((r->farwall != 0) && (D < wallbestD))
					{
						wallbestD = D;
						wallregion = q->region;
					}
				}
			}
		}

		pp = FogTableUpload();
		tst = st;
		tst.ppfog = 2;
		VectorCopy(r_newrefdef.vieworg, tst.pf0);
		tst.pf0[3] = 2;
	}

	for (i = from; i < to; i++)
	{
		fogqueued_t *q = &queue[i];
		msurface_t *surf = q->surf;
		int idx = (int)(surf - fogworld->surfaces);
		fogsurf_t *fs = &fogsurfs[idx];
		int region = q->region;
		vec3_t eye;
		fogregion_t *r = &regions[region];
		float start, range, maxalpha, color[4];

		Params(r, &start, &range, &maxalpha, color);
		lastregion = region;

		if (q->model)
		{
			VectorSubtract(r_newrefdef.vieworg, q->origin, eye);
		}
		else
		{
			VectorCopy(r_newrefdef.vieworg, eye);
		}

		for (j = 0; j < fs->numpolys; j++)
		{
			fogpoly_t *p = &fs->polys[j];
			gl3fxvtx_t v[64];

			gl3_c_fogpolys++; /* I4c: r_speeds 1 "fp", every region polygon of a processed face (SPEC-AMEND-006 I4c.4) */

			if (!p->verts)
			{
				continue;
			}

			for (k = 0; k < p->numverts; k++)
			{
				if (q->model)
				{
					const float *lp = p->verts[k];
					int a;

					for (a = 0; a < 3; a++)
					{
						v[k].pos[a] = q->origin[a] + lp[0] * q->fwd[a] - lp[1] * q->right[a] + lp[2] * q->up[a];
					}
				}
				else
				{
					VectorCopy(p->verts[k], v[k].pos);
				}
				v[k].st[0] = v[k].st[1] = 0;

				if (mode == 3)
				{
					DebugColor(idx * 64 + j, v[k].rgba);
					continue;
				}

				if (pp && !q->model)
				{
					/* table mode: region in s, shimmer offset of the vertex in t (marking was done in pass 1) */
					const float *pv = p->verts[k];

					v[k].rgba[0] = color[0] / 255.0f;
					v[k].rgba[1] = color[1] / 255.0f;
					v[k].rgba[2] = color[2] / 255.0f;
					v[k].rgba[3] = 1;
					v[k].st[0] = (float)region;
					v[k].st[1] = (r->flags & 1) ? r->w[((int)floorf(fabsf(pv[0]) + fabsf(pv[1]) + fabsf(pv[2]))) % 10] : 0;
					continue;
				}

				{
					float D = ThicknessEye(region, p->verts[k], eye);

					v[k].rgba[0] = color[0] / 255.0f;
					v[k].rgba[1] = color[1] / 255.0f;
					v[k].rgba[2] = color[2] / 255.0f;
					v[k].rgba[3] = GL3_Fog_DimAlpha(OverlayAlpha(region, p->verts[k], D) / 255.0f, dim);

					if (pp && !q->model)
					{
						/* the shader adds the shimmer offset of the vertex to its own thickness */
						v[k].rgba[3] = 0;

						if (r->flags & 1)
						{
							const float *pv = p->verts[k];

							v[k].rgba[3] = r->w[((int)floorf(fabsf(pv[0]) + fabsf(pv[1]) + fabsf(pv[2]))) % 10];
						}
					}

					if ((r->farwall != 0) && (D < wallbestD))
					{
						wallbestD = D;
						wallregion = region;
					}
				}
			}

			if (pp && !q->model && (mode != 3))
			{
				GL3_FX_SetState(&tst);
			}
			else
			{
				GL3_FX_SetState(&st);
			}

			GL3_FX_Add(v, p->numverts, GL_TRIANGLE_FAN);
		}
	}
}

/* ------------------------------------------------------------------
 * GFX-modern measurement aids (test harness, not used by the game):
 * r_om_fog_regions lists the regions; r_om_viewtest "x y z pitch yaw" or
 * "r <region> [back] [pitch]" (blanks or '_') moves the rendered eye (single player only)
 * so that fog effects can be captured from fixed views.
 * ------------------------------------------------------------------ */

/*
 * E19 r_om_fogpix: one per-pixel fog for the world, the models, the effects, glass and water (omRegionFog, the GLSL
 * of OM_REGIONFOG_GLSL in local.h). Instead of the overlay drawn on the faces of a region, the point fog of each
 * model and effect and the linear fog: for any point the shaders take the stretch of the view ray inside every region
 * seen (its box clipped by its slanted planes) and turn its length L into SoF's alpha with D = L x L (start, range,
 * maximum alpha, height falloff, shimmer of the region). A region seen through, with the world behind it, fogs that
 * world too, as fog does. The table (GL_TEXTURE17, RGBA32F, RF_W texels a row): row 0 the frame - count, dim of the
 * volumetric fog, far wall region + 1, its distance; the eye; the regions of this frame (far ones first) - and one
 * row per region.
 */
#define RF_W 19 /* 13 plus three extra pocket boxes (texels 13..18) */
#define RF_MAXVIS 8
#define RF_UNIT 17

static GLuint rftab;
static int rfrows;
static float *rfdata, *rflast;

static void
PixFree(void)
{
	if (rftab)
	{
		glDeleteTextures(1, &rftab);
	}

	rftab = 0;
	rfrows = 0;
	free(rfdata);
	free(rflast);
	rfdata = rflast = NULL;
}

qboolean
GL3_Fog_PixOn(void)
{
	return pixon;
}

/* Only substitute the volume march if this view can use the shared region table. */
qboolean
GL3_Fog_Radial(void)
{
	return pixon && gl3post.volfog && r_om_radialfog->value > 0;
}

/* Set while the solid models are drawn ahead of the screen fog. Their shader must not fog them too:
   the pass that follows fogs the colour they wrote, shadows included. */
static qboolean screencovers;

void
GL3_Fog_ScreenCovers(qboolean on)
{
	screencovers = on;
}

qboolean
GL3_Fog_ScreenCovering(void)
{
	return screencovers;
}

static void
PixFrame(void)
{
	static int maxunits = -1;
	static cvar_t *fogPreset;
	int i, k, n = numregions, rows = numregions + 1, vis[RF_MAXVIS], nvis = 0, wall = -1;
	float dvis[RF_MAXVIS], *h;
	size_t size = (size_t)rows * RF_W * 4 * sizeof(float);
	vec3_t fwd, right, up;

	if (!r_om_fogpix)
	{
		r_om_fogpix = ri.Cvar_Get("r_om_fogpix", "1", CVAR_ARCHIVE);
	}

	if (!r_om_radialfog)
	{
		r_om_radialfog = ri.Cvar_Get("r_om_radialfog", "1", CVAR_ARCHIVE);
		r_om_radialsky = ri.Cvar_Get("r_om_radialsky", "1", CVAR_ARCHIVE);
		r_om_fogshelter = ri.Cvar_Get("r_om_fogshelter", "1", CVAR_ARCHIVE);
		fogPreset = ri.Cvar_Get("r_om_preset", "0", 0);
		r_om_tunnelfog = ri.Cvar_Get("r_om_tunnelfog", "-1", CVAR_ARCHIVE);
		r_om_tunneltint = ri.Cvar_Get("r_om_tunneltint", "-1", CVAR_ARCHIVE);
	}

	pixon = false;

	if (maxunits < 0)
	{
		glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxunits);
	}

	/* the classic modes stay what they were: 2 no fog, 3 the overlay test colours */
	if (!r_om_fogpix->value || (n <= 0) || (maxunits <= RF_UNIT) || (gl_fogmode->value >= 2) ||
		(r_fullbright->value != 0))
	{
		return;
	}

	if (rfrows != rows)
	{
		PixFree();
		rfdata = calloc(1, size);
		rflast = calloc(1, size);

		if (!rfdata || !rflast)
		{
			PixFree();
			return;
		}

		glGenTextures(1, &rftab);
		GL3_SelectTMU(GL_TEXTURE0 + RF_UNIT);
		glBindTexture(GL_TEXTURE_2D, rftab);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, RF_W, rows, 0, GL_RGBA, GL_FLOAT, NULL);
		GL3_SelectTMU(GL_TEXTURE0);
		rfrows = rows;
		memset(rflast, 0xff, size);
	}

	Shimmer();
	AngleVectors(r_newrefdef.viewangles, fwd, right, up);

	/* the regions of this frame: not wholly behind the eye, the nearest RF_MAXVIS (a region around the whole map
	   counts as at the eye) */
	for (i = 0; i < n; i++)
	{
		const fogregion_t *r = &regions[i];
		float d = 0;

		/* a region without faces (its box never set: kos1 8) fogs nothing in SoF (only a far wall of its own) */
		if ((r->nboxes <= 0) || (r->mins[0] > r->maxs[0]))
		{
			continue;
		}

		{
			int c, box, front = 0;

			d = 1e30f;

			for (box = 0; box < r->nboxes; box++)
			{
				float bd = BoxDist2(r->bmin[box], r->bmax[box], r_newrefdef.vieworg);

				if (bd < d)
				{
					d = bd;
				}

				for (c = 0; (c < 8) && !front; c++)
				{
					vec3_t p, e;

					p[0] = (c & 1) ? r->bmax[box][0] : r->bmin[box][0];
					p[1] = (c & 2) ? r->bmax[box][1] : r->bmin[box][1];
					p[2] = (c & 4) ? r->bmax[box][2] : r->bmin[box][2];
					VectorSubtract(p, r_newrefdef.vieworg, e);
					front = (DotProduct(e, fwd) > 0);
				}
			}

			if (!front)
			{
				continue;
			}
		}

		if (nvis < RF_MAXVIS)
		{
			vis[nvis] = i;
			dvis[nvis++] = d;
		}
		else
		{
			int far = 0;

			for (k = 1; k < nvis; k++)
			{
				if (dvis[k] > dvis[far])
				{
					far = k;
				}
			}

			if (d < dvis[far])
			{
				vis[far] = i;
				dvis[far] = d;
			}
		}
	}

	/* far ones first: each is laid over what is behind it */
	for (i = 1; i < nvis; i++)
	{
		for (k = i; (k > 0) && (dvis[k] > dvis[k - 1]); k--)
		{
			float td = dvis[k];
			int ti = vis[k];

			dvis[k] = dvis[k - 1];
			vis[k] = vis[k - 1];
			dvis[k - 1] = td;
			vis[k - 1] = ti;
		}
	}

	/* the far wall (SPEC-410): the eye's region's; else PixWall after the world walk picks it from the faces seen */
	if ((viewregion >= 0) && regions[viewregion].farwall != 0)
	{
		wall = viewregion;
	}

	pixon = true;
	memset(rfdata, 0, size);
	h = rfdata;
	h[0] = (float)nvis;
	h[1] = GL3_Fog_Radial() ? -1.0f : OverlayDim(); /* negative: linear distances, no second layer */
	h[2] = (float)(wall + 1);
	h[3] = 2000.0f;
	{ float *e = h + 4; VectorCopy(r_newrefdef.vieworg, e); }
	h[7] = (float)(viewregion + 1); /* the eye's region: the whole stretch in its box, no slanted sides (SoF) */
	/* Row zero: texels 2..9 visible regions, 10 weather, 11..18 dry boxes. */
	if (h[1] < 0 && numshelters && r_om_fogshelter->value > 0)
	{
		h[40] = (float)(weatherregion + 1);
		h[41] = (float)numshelters;
		for (i = 0; i < numshelters; i++)
		{
			float *box = h + 44 + i * 8;
			VectorCopy(sheltermins[i], box);
			VectorCopy(sheltermaxs[i], (box + 4));
		}
		if (viewregion == weatherregion) cutdist2 = -1; /* sheltered rays need not saturate */
	}

	for (i = 0; i < nvis; i++)
	{
		h[8 + i * 4] = (float)vis[i];
	}

	for (i = 0; i < n; i++)
	{
		const fogregion_t *r = &regions[i];
		float *t = rfdata + (i + 1) * RF_W * 4;
		float start, range, maxalpha, color[4], c[3];
		int np = 0;

		/* Use the map's far wall flag, not PixWall's view-dependent selection. */
		if (r->farwall != 0 && h[1] < 0 && r_om_radialsky->value > 0)
		{
			h[1] = -2.0f;
		}

		Params(r, &start, &range, &maxalpha, color);

		{
			float *mx = t + 4;

			if (r->nboxes > 0)
			{
				VectorCopy(r->bmin[0], t);
				t[3] = 0;
				VectorCopy(r->bmax[0], mx);
				t[7] = ((r->flags & 2) && (r->bmax[0][2] > r->bmin[0][2])) ? 1 : 0;
			}
			else
			{
				VectorCopy(r->mins, t);
				t[3] = 1; /* no pocket: this row fogs nothing */
				VectorCopy(r->maxs, mx);
				t[7] = 0;
			}
		}
		t[8] = start;
		t[9] = range;
		t[10] = maxalpha / 255.0f;
		t[11] = (r->flags & 1) ? 1 : 0;
		if (h[1] < 0)
		{
			/* Keep the authored opacity, colour and saturation distance. Reserve the
			   first fifth of the interval for a clear foreground. No shimmer. */
			float begin = sqrtf(Q_max(start, 0.0f));
			float end = sqrtf(Q_max(start + range * maxalpha, 0.0f));
			t[8] = begin + 0.2f * (end - begin);
			t[9] = end > t[8] ? 1.0f / (end - t[8]) : 0.0f;
			t[11] = 0;
			/* Dense local fog under a low ceiling. Negative shimmer selects
			 * continuous extinction: adjoining pockets share a clear foreground
			 * instead of starting the ramp over at each portal. */
			if ((r_om_tunnelfog->value < 0 ? fogPreset->value == 3 : r_om_tunnelfog->value > 0) &&
				i != weatherregion && !(r->flags & 2) &&
				r->nboxes && r->maxs[2]-r->mins[2] <= 256 && end > begin && end <= 512)
			{
				t[11] = -1.0f / end;
				if (viewregion == i) cutdist2 = -1; /* no hard saturation distance */

				/* Soften the map haze's colour cast at constant luma. Leave
				 * light sources and explicit fog colour overrides alone. */
				if ((r_om_tunneltint->value < 0 ? fogPreset->value == 3 : r_om_tunneltint->value > 0) &&
					gl_fogcolor->value < 0)
				{
					float luma = 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];

					for (k = 0; k < 3; k++)
					{
						color[k] += 0.75f * (luma - color[k]);
					}
				}
			}
		}
		t[12] = color[0] / 255.0f;
		t[13] = color[1] / 255.0f;
		t[14] = color[2] / 255.0f;
		t[15] = color[3] / 255.0f;

		/* the slanted sides, turned so that the inside is dot(n, x) - d <= 0 */
		c[0] = (r->mins[0] + r->maxs[0]) * 0.5f;
		c[1] = (r->mins[1] + r->maxs[1]) * 0.5f;
		c[2] = (r->mins[2] + r->maxs[2]) * 0.5f;

		for (k = 0; (k < r->numplanes) && (np < 5) && !t[3]; k++)
		{
			const cplane_t *pl = r->planes[k];
			float *o = t + 16 + np * 4, sg = (DotProduct(pl->normal, c) - pl->dist > 0) ? -1.0f : 1.0f;

			o[0] = pl->normal[0] * sg;
			o[1] = pl->normal[1] * sg;
			o[2] = pl->normal[2] * sg;
			o[3] = pl->dist * sg;
			np++;
		}

		t[36] = (float)np;
		t[37] = r->farwall;

		for (k = 0; k < 10; k++)
		{
			t[40 + k] = r->w[k];
		}

		/* pockets after the first: texels 13..18, w of the min is 1 when unused */
		for (k = 1; k < FOG_BOXES; k++)
		{
			float *mn = t + (13 + (k - 1) * 2) * 4;
			float *mx = mn + 4;

			mn[3] = 1;

			if (k < r->nboxes)
			{
				VectorCopy(r->bmin[k], mn);
				mn[3] = 0;
				VectorCopy(r->bmax[k], mx);
				mx[3] = ((r->flags & 2) && (r->bmax[k][2] > r->bmin[k][2])) ? 1 : 0;
			}
		}
	}

	if (memcmp(rfdata, rflast, size))
	{
		GL3_SelectTMU(GL_TEXTURE0 + RF_UNIT);
		glBindTexture(GL_TEXTURE_2D, rftab);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, RF_W, rows, GL_RGBA, GL_FLOAT, rfdata);
		GL3_SelectTMU(GL_TEXTURE0);
		memcpy(rflast, rfdata, size);
	}

	/* bound for the whole frame: nothing else uses the unit */
	GL3_SelectTMU(GL_TEXTURE0 + RF_UNIT);
	glBindTexture(GL_TEXTURE_2D, rftab);
	GL3_SelectTMU(GL_TEXTURE0);
}

/* E19: the far wall when the eye's region has none: as the overlay did, the region with a far wall nearest the eye
   among the world faces queued by this frame's walk (their region polygons), written into the table's first texel */
static void
PixWall(int n)
{
	int i, j, k, wall = -1;
	float best = 1e30f;

	if (!pixon || !rfdata || ((viewregion >= 0) && (regions[viewregion].farwall != 0)))
	{
		return;
	}

	for (i = 0; i < n; i++)
	{
		const fogqueued_t *q = &queue[i];
		const fogsurf_t *fs;

		if (q->model || (q->region < 0) || (regions[q->region].farwall == 0))
		{
			continue;
		}

		fs = &fogsurfs[q->surf - fogworld->surfaces];

		for (j = 0; j < fs->numpolys; j++)
		{
			const fogpoly_t *p = &fs->polys[j];

			for (k = 0; p->verts && (k < p->numverts); k++)
			{
				float D = ThicknessEye(q->region, p->verts[k], r_newrefdef.vieworg);

				if (D < best)
				{
					best = D;
					wall = q->region;
				}
			}
		}
	}

	if ((float)(wall + 1) != rfdata[2])
	{
		rfdata[2] = (float)(wall + 1);
		rflast[2] = rfdata[2];
		GL3_SelectTMU(GL_TEXTURE0 + RF_UNIT);
		glBindTexture(GL_TEXTURE_2D, rftab);
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_FLOAT, rfdata);
		GL3_SelectTMU(GL_TEXTURE0);
	}
}

void
GL3_Fog_Regions_f(void)
{
	int i;

	R_Printf(PRINT_ALL, "%d fog regions, view region %d\n", GL3_Fog_NumRegions(), viewregion);

	for (i = 0; i < GL3_Fog_NumRegions(); i++)
	{
		const fogregion_t *r = &regions[i];

		R_Printf(PRINT_ALL, "%3d (%.0f %.0f %.0f)-(%.0f %.0f %.0f) op %.2f st %.0f rg %.0f fl %d pl %d wall %.0f col %d %d %d\n",
			i, r->mins[0], r->mins[1], r->mins[2], r->maxs[0], r->maxs[1], r->maxs[2], r->opacity, r->start,
			r->range, r->flags, r->numplanes, r->farwall, r->color[0], r->color[1], r->color[2]);
	}
}

/*
 * Test aid r_om_campath (roadmap phase 1.4, pop test): "rec:<name>" writes the
 * eye of every rendered world view to <user>/<name> (x y z pitch yaw roll per
 * line), "play:<name>" replays one line per rendered world view and prints
 * "OMCAM end" after the last, then resets the cvar. Runs with different
 * settings see the same frames, so an AVI (r_om_avims 0) can be compared
 * frame by frame.
 */
static void
CamPath(refdef_t *rd)
{
	static cvar_t *cp;
	static FILE *rec;
	static float (*path)[6];
	static int numpath, cappath, cur;
	static char active[128];
	char mode[16] = "", name[96] = "", fn[MAX_OSPATH];

	if (!cp)
	{
		cp = ri.Cvar_Get("r_om_campath", "", 0);
	}

	if (strcmp(cp->string, active))
	{
		/* a new command: close what runs */
		if (rec)
		{
			fclose(rec);
			rec = NULL;
		}

		free(path);
		path = NULL;
		numpath = cappath = cur = 0;
		Q_strlcpy(active, cp->string, sizeof(active));

		{
			/* "rec:name" (a console cvar value without quotes keeps no blank) */
			char tmp[128], *c;

			Q_strlcpy(tmp, active, sizeof(tmp));

			for (c = tmp; *c; c++)
			{
				if (*c == ':')
				{
					*c = ' ';
				}
			}

			sscanf(tmp, "%15s %95s", mode, name);
		}

		if (name[0] && !strstr(name, ".."))
		{
			Com_sprintf(fn, sizeof(fn), "%s/%s", GL3_UserDir(), name);

			if (!strcmp(mode, "rec"))
			{
				rec = fopen(fn, "w");
			}
			else if (!strcmp(mode, "play"))
			{
				FILE *f = fopen(fn, "r");
				float v[6];

				while (f && (fscanf(f, "%f %f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 6))
				{
					if (numpath == cappath)
					{
						void *n = realloc(path, sizeof(*path) * (cappath ? cappath * 2 : 1024));

						if (!n)
						{
							break;
						}

						path = n;
						cappath = cappath ? cappath * 2 : 1024;
					}

					memcpy(path[numpath++], v, sizeof(v));
				}

				if (f)
				{
					fclose(f);
				}
			}

			R_Printf(PRINT_ALL, "OMCAM %s %s (%d views)\n", mode, fn, numpath);
		}
	}

	if (rd->rdflags & RDF_NOWORLDMODEL)
	{
		return;
	}

	if (rec)
	{
		fprintf(rec, "%.2f %.2f %.2f %.3f %.3f %.3f\n", rd->vieworg[0], rd->vieworg[1], rd->vieworg[2],
			rd->viewangles[0], rd->viewangles[1], rd->viewangles[2]);
	}
	else if (path)
	{
		if (cur >= numpath)
		{
			R_Printf(PRINT_ALL, "OMCAM end\n");
			free(path);
			path = NULL;
			ri.Cvar_Set("r_om_campath", "");
			active[0] = 0;
			return;
		}

		VectorCopy(path[cur], rd->vieworg);
		VectorCopy((path[cur] + 3), rd->viewangles);
		cur++;
	}
}

void
GL3_Fog_ViewTest(refdef_t *rd)
{
	static cvar_t *vt, *dm, *mc;
	float v[5] = {0, 0, 0, 0, 0};
	char str[128], *c;

	if (!vt)
	{
		vt = ri.Cvar_Get("r_om_viewtest", "0", 0);
		dm = ri.Cvar_Get("deathmatch", "0", 0);
		mc = ri.Cvar_Get("coop", "0", 0); /* maxclients is 16 in SoF single player */
	}

	if (!dm->value && !mc->value)
	{
		CamPath(rd);
	}

	/* single player only - or in an automated test run (vid_testwindow), where the DM loadout menu keeps the
	   test player from spawning and the camera is placed here instead */
	if (!vt->string[0] || (vt->string[0] == '0') || (rd->rdflags & RDF_NOWORLDMODEL) ||
		((dm->value || mc->value) && !ri.Cvar_Get("vid_testwindow", "0", 0)->value))
	{
		return;
	}

	/* '_' separates like a blank (console scripts without quotes) */
	Q_strlcpy(str, vt->string, sizeof(str));

	for (c = str; *c; c++)
	{
		if (*c == '_')
		{
			*c = ' ';
		}
	}

	if (str[0] == 'r')
	{
		int idx = 0;
		float back = 0, pitch = 0;
		const fogregion_t *r;

		sscanf(str + 1, "%d %f %f", &idx, &back, &pitch);

		if ((idx < 0) || (idx >= GL3_Fog_NumRegions()))
		{
			return;
		}

		r = &regions[idx];
		v[0] = (r->mins[0] + r->maxs[0]) * 0.5f;
		v[1] = (r->mins[1] + r->maxs[1]) * 0.5f;
		v[2] = r->mins[2] + Q_min(48.0f, r->size[2] * 0.5f);
		v[3] = pitch;

		/* look along the longer horizontal axis, stepped back by back units */
		if (r->size[0] >= r->size[1])
		{
			v[4] = 0;
			v[0] -= back;
		}
		else
		{
			v[4] = 90;
			v[1] -= back;
		}
	}
	else
	{
		sscanf(str, "%f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4]);
	}

	rd->vieworg[0] = v[0];
	rd->vieworg[1] = v[1];
	rd->vieworg[2] = v[2];
	rd->viewangles[0] = v[3];
	rd->viewangles[1] = v[4];
	rd->viewangles[2] = 0;
}
