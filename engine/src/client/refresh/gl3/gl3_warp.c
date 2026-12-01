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
 * Warps. Used on water surfaces and for skybox rotation.
 *
 * =======================================================================
 *
 * OpenMerc: warp texture coordinates follow the texture size instead of
 * assuming 64x64; Soldier of Fortune sky boxes (pics/sky/<name>.txt, faces
 * "none" not drawn, box half-size 37 800, rotation by the game clock,
 * texture-coordinate clamps of SPEC-410).
 * Implements: SPEC-100, SPEC-410
 */

#include "header/local.h"

static void
R_BoundPoly(int numverts, float *verts, vec3_t mins, vec3_t maxs)
{
	int i, j;
	float *v;

	mins[0] = mins[1] = mins[2] = 9999;
	maxs[0] = maxs[1] = maxs[2] = -9999;
	v = verts;

	for (i = 0; i < numverts; i++)
	{
		for (j = 0; j < 3; j++, v++)
		{
			if (*v < mins[j])
			{
				mins[j] = *v;
			}

			if (*v > maxs[j])
			{
				maxs[j] = *v;
			}
		}
	}
}

static const float SUBDIVIDE_SIZE = 64.0f;

static void
R_SubdividePolygon(int numverts, float *verts, msurface_t *warpface)
{
	int i, j, k;
	vec3_t mins, maxs;
	float m;
	float *v;
	vec3_t front[64], back[64];
	int f, b;
	float dist[64];
	float frac;
	glpoly_t *poly;
	float s, t;
	vec3_t total;
	float total_s, total_t;
	vec3_t normal;

	VectorCopy(warpface->plane->normal, normal);

	if (numverts > 60)
	{
		Com_Error(ERR_DROP, "numverts = %i", numverts);
	}

	R_BoundPoly(numverts, verts, mins, maxs);

	for (i = 0; i < 3; i++)
	{
		m = (mins[i] + maxs[i]) * 0.5;
		m = SUBDIVIDE_SIZE * floor(m / SUBDIVIDE_SIZE + 0.5);

		if (maxs[i] - m < 8)
		{
			continue;
		}

		if (m - mins[i] < 8)
		{
			continue;
		}

		/* cut it */
		v = verts + i;

		for (j = 0; j < numverts; j++, v += 3)
		{
			dist[j] = *v - m;
		}

		/* wrap cases */
		dist[j] = dist[0];
		v -= i;
		VectorCopy(verts, v);

		f = b = 0;
		v = verts;

		for (j = 0; j < numverts; j++, v += 3)
		{
			if (dist[j] >= 0)
			{
				VectorCopy(v, front[f]);
				f++;
			}

			if (dist[j] <= 0)
			{
				VectorCopy(v, back[b]);
				b++;
			}

			if ((dist[j] == 0) || (dist[j + 1] == 0))
			{
				continue;
			}

			if ((dist[j] > 0) != (dist[j + 1] > 0))
			{
				/* clip point */
				frac = dist[j] / (dist[j] - dist[j + 1]);

				for (k = 0; k < 3; k++)
				{
					front[f][k] = back[b][k] = v[k] + frac * (v[3 + k] - v[k]);
				}

				f++;
				b++;
			}
		}

		R_SubdividePolygon(f, front[0], warpface);
		R_SubdividePolygon(b, back[0], warpface);
		return;
	}

	/* add a point in the center to help keep warp valid */
	poly = Hunk_Alloc(sizeof(glpoly_t) + ((numverts - 4) + 2) * sizeof(gl3_3D_vtx_t));
	poly->next = warpface->polys;
	warpface->polys = poly;
	poly->numverts = numverts + 2;
	VectorClear(total);
	total_s = 0;
	total_t = 0;

	for (i = 0; i < numverts; i++, verts += 3)
	{
		VectorCopy(verts, poly->vertices[i + 1].pos);
		s = DotProduct(verts, warpface->texinfo->vecs[0]);
		t = DotProduct(verts, warpface->texinfo->vecs[1]);

		/* OpenMerc: the water shader divides by 64 (Quake II warps are
		   64x64); SoF warps are 128x128, texture coordinates use the
		   real pixel size (SPEC-100) */
		if (warpface->texinfo->image && (warpface->texinfo->image->width > 0) &&
			(warpface->texinfo->image->height > 0))
		{
			s *= 64.0f / warpface->texinfo->image->width;
			t *= 64.0f / warpface->texinfo->image->height;
		}

		total_s += s;
		total_t += t;
		VectorAdd(total, verts, total);

		poly->vertices[i + 1].texCoord[0] = s;
		poly->vertices[i + 1].texCoord[1] = t;
		VectorCopy(normal, poly->vertices[i + 1].normal);
		poly->vertices[i + 1].lightFlags = 0;
	}

	VectorScale(total, (1.0 / numverts), poly->vertices[0].pos);
	poly->vertices[0].texCoord[0] = total_s / numverts;
	poly->vertices[0].texCoord[1] = total_t / numverts;
	VectorCopy(normal, poly->vertices[0].normal);

	/* copy first vertex to last */
	//memcpy(poly->vertices[i + 1], poly->vertices[1], sizeof(poly->vertices[0]));
	poly->vertices[i + 1] = poly->vertices[1];
}

/*
 * Breaks a polygon up along axial 64 unit
 * boundaries so that turbulent and sky warps
 * can be done reasonably.
 */
void
GL3_SubdivideSurface(msurface_t *fa, gl3model_t* loadmodel)
{
	vec3_t verts[64];
	int numverts;
	int i;
	int lindex;
	float *vec;

	/* convert edges back to a normal polygon */
	numverts = 0;

	for (i = 0; i < fa->numedges; i++)
	{
		lindex = loadmodel->surfedges[fa->firstedge + i];

		if (lindex > 0)
		{
			vec = loadmodel->vertexes[loadmodel->edges[lindex].v[0]].position;
		}
		else
		{
			vec = loadmodel->vertexes[loadmodel->edges[-lindex].v[1]].position;
		}

		VectorCopy(vec, verts[numverts]);
		numverts++;
	}

	R_SubdividePolygon(numverts, verts[0], fa);
}

/*
 * Does a water warp on the pre-fragmented glpoly_t chain
 */
void
GL3_EmitWaterPolys(msurface_t *fa, gl3drawCmd_t drawCmd)
{
	glpoly_t *bp;
	float scroll = 0.0f;

	if (fa->texinfo->flags & SURF_FLOWING)
	{
		scroll = -64.0f * ((r_newrefdef.time * 0.5) - (int)(r_newrefdef.time * 0.5));
		if (scroll == 0.0f) // this is done in GL3_DrawGLFlowingPoly() TODO: keep?
		{
			scroll = -64.0f;
		}
	}
	// set this even if scroll is 0, because the shader uses scroll
	// so the uniform must be set either way
	drawCmd.scroll = scroll;
	drawCmd.flags |= DCFlag_UseScroll;

	// these surfaces (mostly water and lava, I think?) don't have a lightmap.
	// rendering water at full brightness looks bad (esp. for water in dark environments)
	// so default use a factor of 0.5 (ontop of intensity)
	// but lava should be bright and glowing, so use full brightness there
	drawCmd.lightScaleForTurb = fa->texinfo->image->is_lava ? 1.0f : 0.5f;
	drawCmd.flags |= DCFlag_UseLightScaleForTurb;

	GL3_SetDrawCmdShader(&drawCmd, &gl3state.si3Dturb);

	for (bp = fa->polys; bp != NULL; bp = bp->next)
	{
		GL3_Add3DdrawCmdToBatch(bp->vertices, bp->numverts, GL_TRIANGLE_FAN, drawCmd);
	}
}

// ########### below: Sky-specific stuff ##########

#define ON_EPSILON 0.1 /* point on plane side epsilon */
enum { MAX_CLIP_VERTS = 64 };


static const int skytexorder[6] = {0, 2, 1, 3, 4, 5};

static float skymins[2][6], skymaxs[2][6];
static float sky_min, sky_max;

static float skyrotate;
static vec3_t skyaxis;
static gl3image_t* sky_images[6];

/* 3dstudio environment map names */
static const char* suf[6] = {"rt", "bk", "lf", "ft", "up", "dn"};

vec3_t skyclip[6] = {
	{1, 1, 0},
	{1, -1, 0},
	{0, -1, 1},
	{0, 1, 1},
	{1, 0, 1},
	{-1, 0, 1}
};
int c_sky;

int st_to_vec[6][3] = {
	{3, -1, 2},
	{-3, 1, 2},

	{1, 3, 2},
	{-1, -3, 2},

	{-2, -1, 3}, /* 0 degrees yaw, look straight up */
	{2, -1, -3} /* look straight down */
};

int vec_to_st[6][3] = {
	{-2, 3, 1},
	{2, 3, -1},

	{1, 3, 2},
	{-1, 3, -2},

	{-2, -1, 3},
	{-2, 1, -3}
};


/*
 * OpenMerc: SPEC-410 Sky. pics/sky/<name>.txt names one image per line for
 * the faces rt, bk, lf, ft, up, dn; a face whose line is "none" (any case) or
 * whose image is missing is not drawn. The box is centred on the eye,
 * half-size 37 800, rotated by rotate x game clock degrees about axis.
 */
extern int gl3_sof_extramip;

/* OpenMerc GFX-modern: the brightness of the sky box ("scale <k>" in pics/sky/<name>.txt, 1 without): new skies keep
   their faces in the full 8-bit range and are darkened here - a night sky stored as dark as SoF's (0..45 of 255) had
   too few levels and showed steps and blotches over a whole screen */
float gl3_skyscale = 1.0f;

/* OpenMerc GFX-modern r_om_skyrays: the light painted on the sky box ("light <x y z> [<r g b>]" in
   pics/sky/<name>.txt: the direction toward the moon or sun, in the world's axes, and its colour) */
static qboolean skylight_valid;
static float skywind_angle; /* r_om_skyflow: the wind of the sky, from its name */
static vec3_t skylight_dir, skylight_color;

qboolean
GL3_SkyLight(vec3_t dir, vec3_t color)
{
	if (!skylight_valid)
	{
		return false;
	}

	VectorCopy(skylight_dir, dir);
	VectorCopy(skylight_color, color);
	return true;
}

void
GL3_SoF_SetSky(const char *name, float rotate, vec3_t axis)
{
	char path[MAX_QPATH];
	char *buf = NULL, *s;
	int len, face;

	skyrotate = rotate;
	VectorCopy(axis, skyaxis);
	gl3_skyscale = 1.0f;
	skylight_valid = false;
	{
		unsigned h = 2166136261u;
		const char *c;

		for (c = name; *c; c++)
		{
			h = (h ^ (unsigned char)*c) * 16777619u;
		}

		skywind_angle = (float)(h % 6283u) * 0.001f;
	}

	for (face = 0; face < 6; face++)
	{
		sky_images[face] = NULL;
	}

	/* texture coordinates and an extra mip level for gl_skymip or a rotating sky */
	if ((gl_skymip && gl_skymip->value) || (rotate != 0))
	{
		sky_min = 1.0 / 256;
		sky_max = 255.0 / 256;
		gl3_sof_extramip = 1;
	}
	else
	{
		sky_min = 1.0 / 512;
		sky_max = 511.0 / 512;
		gl3_sof_extramip = 0;
	}

	Com_sprintf(path, sizeof(path), "pics/sky/%s.txt", name);
	len = ri.FS_LoadFile(path, (void **)&buf);

	if (!buf)
	{
		gl3_sof_extramip = 0;
		return;
	}

	s = buf;
	face = 0;

	/* six face lines; OpenMerc reads on after them for "scale" */
	while (s < buf + len)
	{
		char line[MAX_QPATH];
		int n = 0;

		/* one line; CR (13), LF (10) or both end it */
		while ((s < buf + len) && (*s != 13) && (*s != 10))
		{
			if (n < (int)sizeof(line) - 1)
			{
				line[n++] = *s;
			}

			s++;
		}

		line[n] = 0;

		if ((s < buf + len) && (*s == 13))
		{
			s++;
		}

		if ((s < buf + len) && (*s == 10))
		{
			s++;
		}

		/* OpenMerc: "light <x y z> [<r g b>]" is no face (a rotating sky has no fixed light) */
		if (!Q_strncasecmp(line, "light ", 6))
		{
			vec3_t d, c = {1, 1, 1};
			int k = sscanf(line + 6, "%f %f %f %f %f %f", &d[0], &d[1], &d[2], &c[0], &c[1], &c[2]);

			if ((k >= 3) && (VectorNormalize(d) > 0) && (rotate == 0))
			{
				VectorCopy(d, skylight_dir);
				VectorCopy(c, skylight_color);
				skylight_valid = true;
			}

			continue;
		}

		/* OpenMerc: "scale <k>" is no face */
		if (!Q_strncasecmp(line, "scale ", 6))
		{
			gl3_skyscale = Q_clamp((float)atof(line + 6), 0.01f, 4.0f);
			continue;
		}

		if ((face < 6) && line[0] && Q_stricmp(line, "none"))
		{
			const char *ext = strrchr(line, '.');

			/* OpenMerc: a face with an extension is a picture of any size (.jpg / .png / .tga: the new skies of
			   zz_openmerc.pak), the others SoF's .m32 */
			if (ext && (!Q_stricmp(ext, ".jpg") || !Q_stricmp(ext, ".png") || !Q_stricmp(ext, ".tga")))
			{
				sky_images[face] = GL3_FindImage(line, it_sky);
			}
			else
			{
				sky_images[face] = GL3_SoF_FindImage(line, SOFIMG_SKY, true);
			}
		}

		face++;
	}

	ri.FS_FreeFile(buf);
	gl3_sof_extramip = 0;

	/* the half-texel clamp of the face edges for the face size (SoF's are 512) */
	if ((rotate == 0) && !(gl_skymip && gl_skymip->value))
	{
		for (face = 0; face < 6; face++)
		{
			if (sky_images[face] && (sky_images[face]->width > 512))
			{
				sky_min = 0.5f / sky_images[face]->width;
				sky_max = 1.0f - sky_min;
				break;
			}
		}
	}
}

void
GL3_SetSky(const char *name, float rotate, vec3_t axis)
{
	GL3_SoF_SetSky(name, rotate, axis);
}

/* GFX-modern (gl3_post.c, the lightning): the sky box image seen in direction dir and the texture coordinates
   there (0..1, as MakeSkyVec gives them); NULL where that face is not drawn or the sky turns */
gl3image_t *
GL3_SkyAt(const vec3_t dir, float *s, float *t)
{
	vec3_t av;
	float dv, st[2];
	int axis, j, k;

	if (skyrotate != 0.0f)
	{
		return NULL;
	}

	av[0] = fabs(dir[0]);
	av[1] = fabs(dir[1]);
	av[2] = fabs(dir[2]);

	if ((av[0] > av[1]) && (av[0] > av[2]))
	{
		axis = (dir[0] < 0) ? 1 : 0;
	}
	else if ((av[1] > av[2]) && (av[1] > av[0]))
	{
		axis = (dir[1] < 0) ? 3 : 2;
	}
	else
	{
		axis = (dir[2] < 0) ? 5 : 4;
	}

	j = vec_to_st[axis][2];
	dv = (j > 0) ? dir[j - 1] : -dir[-j - 1];

	if (dv < 0.001f)
	{
		return NULL;
	}

	for (k = 0; k < 2; k++)
	{
		j = vec_to_st[axis][k];
		st[k] = ((j < 0) ? -dir[-j - 1] : dir[j - 1]) / dv;
	}

	*s = Q_clamp((st[0] + 1) * 0.5f, 0.0f, 1.0f);
	*t = 1.0f - Q_clamp((st[1] + 1) * 0.5f, 0.0f, 1.0f);
	return sky_images[skytexorder[axis]];
}

static void
DrawSkyPolygon(int nump, vec3_t vecs)
{
	int i, j;
	vec3_t v, av;
	float s, t, dv;
	int axis;
	float *vp;

	c_sky++;

	/* decide which face it maps to */
	VectorCopy(vec3_origin, v);

	for (i = 0, vp = vecs; i < nump; i++, vp += 3)
	{
		VectorAdd(vp, v, v);
	}

	av[0] = fabs(v[0]);
	av[1] = fabs(v[1]);
	av[2] = fabs(v[2]);

	if ((av[0] > av[1]) && (av[0] > av[2]))
	{
		if (v[0] < 0)
		{
			axis = 1;
		}
		else
		{
			axis = 0;
		}
	}
	else if ((av[1] > av[2]) && (av[1] > av[0]))
	{
		if (v[1] < 0)
		{
			axis = 3;
		}
		else
		{
			axis = 2;
		}
	}
	else
	{
		if (v[2] < 0)
		{
			axis = 5;
		}
		else
		{
			axis = 4;
		}
	}

	/* project new texture coords */
	for (i = 0; i < nump; i++, vecs += 3)
	{
		j = vec_to_st[axis][2];

		if (j > 0)
		{
			dv = vecs[j - 1];
		}
		else
		{
			dv = -vecs[-j - 1];
		}

		if (dv < 0.001)
		{
			continue; /* don't divide by zero */
		}

		j = vec_to_st[axis][0];

		if (j < 0)
		{
			s = -vecs[-j - 1] / dv;
		}
		else
		{
			s = vecs[j - 1] / dv;
		}

		j = vec_to_st[axis][1];

		if (j < 0)
		{
			t = -vecs[-j - 1] / dv;
		}
		else
		{
			t = vecs[j - 1] / dv;
		}

		if (s < skymins[0][axis])
		{
			skymins[0][axis] = s;
		}

		if (t < skymins[1][axis])
		{
			skymins[1][axis] = t;
		}

		if (s > skymaxs[0][axis])
		{
			skymaxs[0][axis] = s;
		}

		if (t > skymaxs[1][axis])
		{
			skymaxs[1][axis] = t;
		}
	}
}

static void
ClipSkyPolygon(int nump, vec3_t vecs, int stage)
{
	float *norm;
	float *v;
	qboolean front, back;
	float d, e;
	float dists[MAX_CLIP_VERTS];
	int sides[MAX_CLIP_VERTS];
	vec3_t newv[2][MAX_CLIP_VERTS];
	int newc[2];
	int i, j;

	if (nump > MAX_CLIP_VERTS - 2)
	{
		Com_Error(ERR_DROP, "R_ClipSkyPolygon: MAX_CLIP_VERTS");
	}

	if (stage == 6)
	{
		/* fully clipped, so draw it */
		DrawSkyPolygon(nump, vecs);
		return;
	}

	front = back = false;
	norm = skyclip[stage];

	for (i = 0, v = vecs; i < nump; i++, v += 3)
	{
		d = DotProduct(v, norm);

		if (d > ON_EPSILON)
		{
			front = true;
			sides[i] = SIDE_FRONT;
		}
		else if (d < -ON_EPSILON)
		{
			back = true;
			sides[i] = SIDE_BACK;
		}
		else
		{
			sides[i] = SIDE_ON;
		}

		dists[i] = d;
	}

	if (!front || !back)
	{
		/* not clipped */
		ClipSkyPolygon(nump, vecs, stage + 1);
		return;
	}

	/* clip it */
	sides[i] = sides[0];
	dists[i] = dists[0];
	VectorCopy(vecs, (vecs + (i * 3)));
	newc[0] = newc[1] = 0;

	for (i = 0, v = vecs; i < nump; i++, v += 3)
	{
		switch (sides[i])
		{
			case SIDE_FRONT:
				VectorCopy(v, newv[0][newc[0]]);
				newc[0]++;
				break;
			case SIDE_BACK:
				VectorCopy(v, newv[1][newc[1]]);
				newc[1]++;
				break;
			case SIDE_ON:
				VectorCopy(v, newv[0][newc[0]]);
				newc[0]++;
				VectorCopy(v, newv[1][newc[1]]);
				newc[1]++;
				break;
		}

		if ((sides[i] == SIDE_ON) ||
			(sides[i + 1] == SIDE_ON) ||
			(sides[i + 1] == sides[i]))
		{
			continue;
		}

		d = dists[i] / (dists[i] - dists[i + 1]);

		for (j = 0; j < 3; j++)
		{
			e = v[j] + d * (v[j + 3] - v[j]);
			newv[0][newc[0]][j] = e;
			newv[1][newc[1]][j] = e;
		}

		newc[0]++;
		newc[1]++;
	}

	/* continue */
	ClipSkyPolygon(newc[0], newv[0][0], stage + 1);
	ClipSkyPolygon(newc[1], newv[1][0], stage + 1);
}

void
GL3_AddSkySurface(msurface_t *fa)
{
	int i;
	vec3_t verts[MAX_CLIP_VERTS];
	glpoly_t *p;

	/* calculate vertex values for sky box */
	for (p = fa->polys; p; p = p->next)
	{
		for (i = 0; i < p->numverts; i++)
		{
			VectorSubtract(p->vertices[i].pos, gl3_origin, verts[i]);
		}

		ClipSkyPolygon(p->numverts, verts[0], 0);
	}
}

void
GL3_ClearSkyBox(void)
{
	int i;

	for (i = 0; i < 6; i++)
	{
		skymins[0][i] = skymins[1][i] = 9999;
		skymaxs[0][i] = skymaxs[1][i] = -9999;
	}
}

static void
MakeSkyVec(float s, float t, int axis, gl3_3D_vtx_t* vert)
{
	vec3_t v, b;
	int j, k;

	float dist = 37800.0f; /* OpenMerc: SPEC-410 sky box half-size */

	b[0] = s * dist;
	b[1] = t * dist;
	b[2] = dist;

	for (j = 0; j < 3; j++)
	{
		k = st_to_vec[axis][j];

		if (k < 0)
		{
			v[j] = -b[-k - 1];
		}
		else
		{
			v[j] = b[k - 1];
		}
	}

	/* avoid bilerp seam */
	s = (s + 1) * 0.5;
	t = (t + 1) * 0.5;

	if (s < sky_min)
	{
		s = sky_min;
	}
	else if (s > sky_max)
	{
		s = sky_max;
	}

	if (t < sky_min)
	{
		t = sky_min;
	}
	else if (t > sky_max)
	{
		t = sky_max;
	}

	t = 1.0 - t;

	VectorCopy(v, vert->pos);

	vert->texCoord[0] = s;
	vert->texCoord[1] = t;

	vert->lmTexCoord[0] = vert->lmTexCoord[1] = 0.0f;
}

/* GFX-modern r_om_water_quality 3: the projection x view the sky box uses inside a mirror pass - without the oblique
   near plane, whose skewed far plane cut the distant sky box away (black sky in the water's reflection) */
const hmm_mat4 *gl3_skypv_override;

void
GL3_DrawSkyBox(void)
{
	int i;

	/* OpenMerc: the whole face when rotating or fov_x < 90 (SPEC-410) */
	/* GFX-modern r_om_skyfill: the whole sky box after the world, depth-tested - it lands only where the world left the
	   depth clear: the sky faces and the holes of a map, which otherwise kept old frames (Quake's hall of mirrors; on
	   arm1 the rain drops then built such a hole up to a white wall). Covered pixels fail the early depth test */
	static cvar_t *r_om_skyfill;
	qboolean wholeface, fogfill = false;

	if (!r_om_skyfill)
	{
		r_om_skyfill = ri.Cvar_Get("r_om_skyfill", "1", CVAR_ARCHIVE);
	}

	wholeface = (skyrotate != 0.0f) || (r_newrefdef.fov_x < 90) || (gl3_skypv_override != NULL);

	/* not from inside an opaque fog: there the holes of a map are the fog's (the tsr1 train tunnel showed the city
	   skyline through its gaps - "the sky box at the screen edges in the subway") */
	if (r_om_skyfill->value != 0)
	{
		float vf[7];

		if (!GL3_Fog_ViewFog(vf) || (vf[2] < 0.9f))
		{
			wholeface = true;
		}
		else
		{
			/* the holes still get filled - with the fog's colour, when no real sky face is in view (left alone
			   they kept old frames: flickering noise without the volumetric fog) */
			for (i = 0; i < 6; i++)
			{
				if ((skymins[0][i] < skymaxs[0][i]) && (skymins[1][i] < skymaxs[1][i]))
				{
					break;
				}
			}

			if (i == 6)
			{
				/* no sky face in this view: the holes are the fog's, not the skyline
				   (tsr1, the gaps in the subway) */
				wholeface = true;
				fogfill = true;
			}
			else
			{
				/* a real opening (sib1's snow caps). The clipped piece of one face is a
				   few texels stretched over the hole. The whole box lands only where the
				   world left the depth clear, and the fog march stops short of wiping it. */
				for (i = 0; i < 6; i++)
				{
					if (sky_images[i])
					{
						wholeface = true;
						break;
					}
				}
			}
		}
	}

	if (skyrotate && !gl3_skypv_override && !fogfill)
	{   /* check for no sky at all */
		for (i = 0; i < 6; i++)
		{
			if ((skymins[0][i] < skymaxs[0][i]) &&
			    (skymins[1][i] < skymaxs[1][i]))
			{
				break;
			}
		}

		if (i == 6)
		{
			return; /* nothing visible */
		}
	}

	gl3drawCmd_t drawCmd = GL3_CreateDrawCmd();

	// glPushMatrix();

	// glTranslatef(gl3_origin[0], gl3_origin[1], gl3_origin[2]);
	hmm_vec3 transl = HMM_Vec3(gl3_origin[0], gl3_origin[1], gl3_origin[2]);
	hmm_mat4 modMVmat = HMM_Translate(transl);
	if(skyrotate != 0.0f)
	{
		// glRotatef(r_newrefdef.time * skyrotate, skyaxis[0], skyaxis[1], skyaxis[2]);
		hmm_vec3 rotAxis = HMM_Vec3(skyaxis[0], skyaxis[1], skyaxis[2]);
		modMVmat = HMM_MultiplyMat4(modMVmat, HMM_Rotate(GL3_GameTime() * skyrotate, rotAxis));
	}

	GL3_SetDrawCmdTransMatrix(&drawCmd, modMVmat);

	GL3_SetDrawCmdShader(&drawCmd, &gl3state.si3Dsky);

	/* the sky's brightness (gl3_skyscale) */
	{
		static GLuint prog;
		static GLint loc = -1;

		if (prog != gl3state.si3Dsky.shaderProgram)
		{
			prog = gl3state.si3Dsky.shaderProgram;
			loc = glGetUniformLocation(prog, "omSkyScale");
		}

		if (loc != -1)
		{
			GL3_UseProgram(prog);
			glUniform1f(loc, fogfill ? -1.0f : gl3_skyscale);

			if (fogfill)
			{
				float fc[3] = {0, 0, 0};

				GL3_Fog_ViewColor(fc);
				glUniform3f(GL3_UniformLoc(prog, "omSkyFill"), fc[0], fc[1], fc[2]);
			}

			/* r_om_skyflow: the wind of this sky (a fixed direction per sky name), drift and cycle */
			{
				static cvar_t *r_om_skyflow;
				GLint fl = GL3_UniformLoc(prog, "omSkyFlow");

				if (!r_om_skyflow)
				{
					r_om_skyflow = ri.Cvar_Get("r_om_skyflow", "1", CVAR_ARCHIVE);
				}

				if (fl != -1)
				{
					float a = skywind_angle;

					/* strength 0.6 of the masses, drift 0.03 plane units a second (slow, low weather) */
					glUniform4f(fl, cosf(a), sinf(a), (skyrotate != 0.0f) ? 0.0f :
						0.6f * Q_clamp(r_om_skyflow->value, 0.0f, 2.0f), 0.03f);
				}
			}
		}
	}

	// TODO: this could all be done in one drawcall.. but.. whatever, it's <= 6 drawcalls/frame
	//       also, they use different textures..

	gl3_3D_vtx_t skyVertices[4];

	for (i = 0; i < 6; i++)
	{
		if (wholeface)
		{
			skymins[0][i] = -1;
			skymins[1][i] = -1;
			skymaxs[0][i] = 1;
			skymaxs[1][i] = 1;
		}

		if ((skymins[0][i] >= skymaxs[0][i]) ||
		    (skymins[1][i] >= skymaxs[1][i]))
		{
			continue;
		}

		/* OpenMerc: faces named "none" or missing are not drawn */
		if (!sky_images[skytexorder[i]])
		{
			continue;
		}

		drawCmd.texnum = sky_images[skytexorder[i]]->texnum;

		MakeSkyVec( skymins [ 0 ] [ i ], skymins [ 1 ] [ i ], i, &skyVertices[0] );
		MakeSkyVec( skymins [ 0 ] [ i ], skymaxs [ 1 ] [ i ], i, &skyVertices[1] );
		MakeSkyVec( skymaxs [ 0 ] [ i ], skymaxs [ 1 ] [ i ], i, &skyVertices[2] );
		MakeSkyVec( skymaxs [ 0 ] [ i ], skymins [ 1 ] [ i ], i, &skyVertices[3] );

		GL3_Add3DdrawCmdToBatch(skyVertices, 4, GL_TRIANGLE_FAN, drawCmd);
	}

	if (gl3_skypv_override)
	{
		hmm_mat4 save = gl3state.uni3DData.transProjViewMat4;

		/* the world before the sky with the mirror's matrix, the sky with the plain one */
		GL3_Draw3DBatchesNow();
		gl3state.uni3DData.transProjViewMat4 = *gl3_skypv_override;
		GL3_UpdateUBO3D();
		GL3_Draw3DBatchesNow();
		gl3state.uni3DData.transProjViewMat4 = save;
		GL3_UpdateUBO3D();
	}

	// glPopMatrix();
}
