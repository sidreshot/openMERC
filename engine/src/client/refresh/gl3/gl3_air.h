/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private to gl3_post.c. Discover static local media once per SoF world.
 * Keep only values, not pointers into the registration hunk. */
static int SKCSkyTrace(mnode_t *node, const vec3_t start, const vec3_t end);

static float airBoxes[1024][17]; /* fourth vec4: pane or lamp geometry; [16]: lamp mote fraction */
static int airBuilt = -1;
static qboolean airNatural, airEnv;

static qboolean
AutoAirWanted(void)
{
	qboolean natural = r_om_air_natural->value < 0 ? giPreset->value == 3 :
		r_om_air_natural->value > 0;
	qboolean env = r_om_air_env->value < 0 ? giPreset->value == 3 : r_om_air_env->value > 0;
	if (natural != airNatural || env != airEnv)
	{
		airNatural = natural;
		airEnv = env;
		airBuilt = -1;
	}
	/* Follow High even on saved presets, without overwriting a manual off. */
	qboolean enabled = r_om_air_auto->value < 0 ? giPreset->value == 3 :
		r_om_air_auto->value > 0 && (giPreset->value == 0 || giPreset->value == 3);
	return enabled &&
		gl3_worldmodel && gl3_worldmodel->bspversion == BSPVERSION_SOF && airBuilt != 0;
}

/* Stop short of the first fixed obstruction. A sky hit isn't a floor. */
static float
AirReach(const vec3_t start, const vec3_t dir, float limit)
{
	vec3_t end;
	float lo = 0, hi = limit;
	VectorMA(start, limit, dir, end);
	if (!SKCSkyTrace(gl3_worldmodel->nodes, start, end))
		return limit;
	while (hi - lo > 4)
	{
		float mid = (hi + lo) * 0.5f;
		VectorMA(start, mid, dir, end);
		if (SKCSkyTrace(gl3_worldmodel->nodes, start, end))
			hi = mid;
		else
			lo = mid;
	}
	return lo;
}

/* Low, dark roof or open sky with nearby walls across (not along) a lane.
 * Reject open yards, bright rooms, crawlspaces and floors with no lightmap. */
static int
AirFloor(const msurface_t *s, const vec3_t c)
{
	vec3_t p = {c[0], c[1], c[2]+36}, end = {c[0], c[1], c[2]+224};
	const vec3_t up = {0,0,1};
	if (!s->samples || s->styles[0] == 255 || AirReach(p, up, 44) < 44)
		return 0;
	if (SKCSkyTrace(gl3_worldmodel->nodes, p, end) == 2)
	{
		int count = s->lmsize[0]*s->lmsize[1]*3, sum = 0;
		for (int i = 0; i < count; ++i)
			sum += s->samples[i];
		return sum < count*85 ? 1 : 0;
	}
	if (airEnv) return 0; /* An open lane alone is not a source of mist. */
	end[2] = p[2]+4096;
	if (SKCSkyTrace(gl3_worldmodel->nodes, p, end) != 1)
		return 0;
	int walls[2] = {0,0};
	for (int i = 0; i < 4; ++i)
	{
		VectorCopy(p, end);
		end[i/2] += (i & 1) ? 256 : -256;
		walls[i/2] += SKCSkyTrace(gl3_worldmodel->nodes, p, end) == 2;
	}
	return (walls[0] == 2) != (walls[1] == 2) ? 2 : 0;
}

static void
AutoAirBuild(void)
{
	const gl3model_t *world = gl3_worldmodel->submodels;
	int counts[5] = {0};
	airBuilt = 0;
	if (!world || !gl3_worldmodel->nodes || world->firstmodelsurface < 0 ||
		world->nummodelsurfaces > gl3_worldmodel->numsurfaces-world->firstmodelsurface)
		return;
	for (int i = 0; i < world->nummodelsurfaces && airBuilt < (int)(sizeof(airBoxes)/sizeof(*airBoxes)); ++i)
	{
		const msurface_t *s = &world->surfaces[world->firstmodelsurface+i];
		const glpoly_t *poly = s->polys;
		if (!poly || poly->numverts < 4 || !s->texinfo->image ||
			(s->texinfo->flags & (SOFSURF_SKY | SOFSURF_WARP | SOFSURF_ALPHA | SOFSURF_FLOWING | SOFSURF_FOGBOUNDARY)))
			continue;
		const char *name = s->texinfo->image->name, *slash = strrchr(name, '/');
		if (slash) name = slash+1;
		vec3_t n, lo, hi, c, span;
		VectorScale(s->plane->normal, (s->flags & SURF_PLANEBACK) ? -1 : 1, n);
		qboolean lamp = n[2] == -1 && (s->texinfo->flags & SURF_LIGHT) &&
			(strstr(name,"light") || strstr(name,"lamp"));
		qboolean pane = (fabsf(n[0]) == 1 || fabsf(n[1]) == 1) &&
			(strstr(name,"_win") || !strncmp(name,"win",3)) && !strstr(name,"broken") && !strstr(name,"dark");
		if (!lamp && !pane && !(n[2] == 1 && (strstr(name,"floor") || strstr(name,"asphalt") ||
			strstr(name,"cement") || strstr(name,"cobble") || strstr(name,"sewer") || strstr(name,"dirt"))))
			continue;
		ClearBounds(lo, hi);
		for (int j = 0; j < poly->numverts; ++j)
			AddPointToBounds(poly->vertices[j].pos, lo, hi);
		VectorSubtract(hi, lo, span);
		VectorMA(lo, 0.5f, span, c);
		float *b = airBoxes[airBuilt];
		memset(b, 0, sizeof(*airBoxes));
		int kind;
		if (lamp)
		{
			if (Q_min(span[0],span[1]) < 6 || Q_max(span[0],span[1]) > 128)
				continue;
			vec3_t start = {c[0],c[1],c[2]-2};
			float len = AirReach(start, n, 192);
			if (len < 64) continue;
			/* Wall-mounted fixture: shift the foot away from the wall,
			 * keeping the apex on the actual emitter. */
			float radius = len*0.32f, room[4];
			for (int j = 0; j < 4; ++j)
			{
				vec3_t dir = {0,0,0}, p = {c[0],c[1],c[2]-len*0.55f};
				dir[j/2] = (j&1) ? 1 : -1;
				room[j] = AirReach(p, dir, radius*2);
			}
			for (int j = 0; j < 4; j += 2)
				radius = Q_min(radius, (room[j]+room[j+1])*0.5f);
			if (radius < 12) continue;
			for (int j = 0; j < 2; ++j)
			{
				float shift = Q_clamp(0.0f, radius-room[2*j], room[2*j+1]-radius);
				lo[j] = c[j]+shift-radius;
				hi[j] = c[j]+shift+radius;
				b[12+j] = c[j];
			}
			vec3_t foot = {(lo[0]+hi[0])*.5f, (lo[1]+hi[1])*.5f, start[2]-len};
			if (SKCSkyTrace(gl3_worldmodel->nodes, start, foot)) continue;
			lo[2] = start[2]-len;
			kind = 3;
			/* Sample the medium below the fixture, not the ceiling leaf.
			 * Thin out specks without dimming the light itself. */
			b[16] = 1;
			if (airEnv)
			{
				vec3_t p = {c[0],c[1],start[2]-len*.5f};
				b[16] = GL3_Fog_RegionOfPoint(p) >= 0 ? .60f : .15f;
			}
			b[3] = .012f; b[7] = -5; b[8] = 1; b[9] = .81f; b[10] = .54f; b[11] = .40f;
			if (strstr(name,"blue") || strstr(name,"white") || strstr(name,"tube"))
			{ b[8] = .68f; b[9] = .82f; b[10] = 1; }
			if (airNatural && !strstr(name,"spot") && !strstr(name,"flood"))
			{
				/* A cut square bulb can look elongated. Only spread the source
				 * across strips and large panels; keep bulbs round and soft. */
				qboolean tube = strstr(name,"tube") || strstr(name,"fluor");
				qboolean panel = tube || Q_max(span[0],span[1]) >= 24;
				float power = Q_clamp(s->texinfo->value / 9000.0f, .20f, 1.4f);
				b[7] = -7;
				b[11] = (panel ? .10f : .22f) * sqrtf(power);
				if (panel)
				{
					b[14] = Q_min(span[0]*.45f, radius*.85f);
					b[15] = Q_min(span[1]*.45f, radius*.85f);
				}
				if (tube) { b[8] = .84f; b[9] = .96f; b[10] = 1; }
			}
		}
		else if (pane)
		{
			int axis = n[0] ? 0 : 1, side = 1-axis;
			if (span[2] < 32 || span[2] > 144 || span[side] < 48 || span[side] > 320) continue;
			if (airNatural)
			{
				/* The BSP sun also lights night maps. Reuse the sky pass's
				 * per-map measurement, even if screen rays are switched off. */
				vec3_t dir, color;
				if (airSkyLuma < 0) SkyPaintedSun(dir, color);
				if (airSkyLuma < 60) continue;
			}
			vec3_t dir = {n[0],n[1],-.70f};
			float len = 224;
			for (int j = -1; j <= 1; ++j)
			{
				vec3_t start;
				VectorMA(c, 2, n, start);
				start[side] += j*span[side]*.43f;
				start[2] = lo[2]+4;
				len = AirReach(start, dir, len);
			}
			if (len < 64) continue;
			if (n[axis] > 0) hi[axis] += len; else lo[axis] -= len;
			lo[2] -= len*.70f;
			kind = 4;
			b[3] = .008f; b[7] = -6; b[8] = 1; b[9] = .83f; b[10] = .57f; b[11] = .31f;
			if (airNatural) b[11] *= Q_min(1.0f, (airSkyLuma-60)/60);
			b[12] = n[0]; b[13] = n[1]; b[14] = span[2];
		}
		else
		{
			if (airEnv && !strstr(name,"tunnel") && !strstr(name,"sewer")) continue;
			if (Q_min(span[0],span[1]) < 80 || !(kind = AirFloor(s, c))) continue;
			for (int j = 0; j < 4; ++j)
			{
				vec3_t dir = {0,0,0}, p = {c[0],c[1],c[2]+20};
				dir[j/2] = (j&1) ? 1 : -1;
				float len = AirReach(p, dir, Q_min(224.0f, span[j/2]*.5f));
				if (j&1) hi[j/2] = c[j/2]+len; else lo[j/2] = c[j/2]-len;
			}
			if (hi[0]-lo[0] < 64 || hi[1]-lo[1] < 64) continue;
			hi[2] += kind == 1 ? 58 : 42;
			b[3] = .006f; b[7] = -1; b[8] = .48f; b[9] = .52f; b[10] = .58f; b[11] = kind == 1 ? .35f : .27f;
			if (airEnv) { b[3] = .002f; b[7] = -8; b[11] = .12f; }
		}
		VectorCopy(lo,b);
		VectorCopy(hi,(b+4));
		++airBuilt;
		if (++counts[kind] <= 6 && r_om_air_auto->value >= 2)
			R_Printf(PRINT_ALL,"OMAIR %d %s %.0f %.0f %.0f -> %.0f %.0f %.0f\n",kind,name,
				lo[0],lo[1],lo[2],hi[0],hi[1],hi[2]);
	}
	if (r_om_air_auto->value >= 2 && airNatural)
		R_Printf(PRINT_ALL,"OMAIR sky luma %.1f\n", airSkyLuma);
	if (r_om_air_auto->value >= 2)
		R_Printf(PRINT_ALL,"OMAIR %s cellar %d alley %d lamp %d pane %d\n",gl3_worldmodel->name,
			counts[1],counts[2],counts[3],counts[4]);
}

/* Limit shader work. Fade out before the first dropped distance; the
 * budget must not cause a hard swap when the camera passes two lights. */
static int
AutoAirBoxes(int first)
{
	int index[9], count = 0, limit = Q_min(8, VOLFOG_MAXREGIONS-first);
	float dist[9];
	if (airBuilt < 0) AutoAirBuild();
	for (int i = 0; i < airBuilt; ++i)
	{
		float *b = airBoxes[i];
		vec3_t mid, delta;
		VectorAdd(b, (b+4), mid);
		VectorMA(r_newrefdef.vieworg, -0.5f, mid, delta);
		float d = VectorLength(delta);
		if (d >= 1100) continue;
		/* Penalise offscreen centres continuously before culling. A box just
		 * outside the frustum must not pop another light on across the room. */
		for (int k = 0; k < 4; ++k)
		{
			float outside = frustum[k].dist - 0.5f*DotProduct(mid, frustum[k].normal);
			d += 3.0f*Q_max(0.0f, outside);
		}
		if (d >= 1100) continue;
		int j = count;
		while (j && dist[j-1] > d)
		{
			if (j <= limit) { dist[j] = dist[j-1]; index[j] = index[j-1]; }
			--j;
		}
		if (j > limit) continue;
		dist[j] = d; index[j] = i;
		if (count <= limit) ++count;
	}
	int used = 0;
	for (int i = 0; i < count && i < limit; ++i)
	{
		float fade = Q_min(1.0f, (1100-dist[i])/300);
		if (count > limit) fade *= Q_min(1.0f, (dist[limit]-dist[i])/96);
		if (fade <= 0 || R_CullBox(airBoxes[index[i]], airBoxes[index[i]]+4, frustum)) continue;
		float *dst = V.vr + 32*(first+used++);
		memcpy(dst, airBoxes[index[i]], sizeof(*airBoxes));
		dst[11] *= fade * Q_min(1.0f, r_om_volfog_intensity->value/.4f);
	}
	return used;
}
