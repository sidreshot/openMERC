// SPDX-License-Identifier: GPL-2.0-or-later
// Private to gm_ctf.cpp. A batch never outlives the current server tick.
#pragma once
#include <algorithm>
#include <chrono>
#include <vector>
#include "gm_internal.h"
#include "../bots/bot_api.h"

namespace autospawn {
static bool Viewer(edict_t *p)
{
	return p->inuse && p->client && !p->client->pers.isbot && !p->client->pers.spectator && p->health > 0;
}

static float Distance2(const vec3_t a, const vec3_t b)
{
	vec3_t d;
	VectorSubtract(a, b, d);
	return DotProduct(d, d);
}

// Ignore facing, glass, bodies and movable cover. Ordinary spawns also stay
// out of the potential visibility set. The surveyed radio entries can share
// a cluster with the flag behind a wall: check their silhouette more densely.
static bool Exposed(const vec3_t at, bool outsidePVS = false)
{
	bool haveViewer = false;
	for (int i = 1; i <= game.maxclients; ++i) {
		edict_t *p = &g_edicts[i];
		if (!Viewer(p)) continue;
		haveViewer = true;
		vec3_t eye;
		VectorAdd(p->s.origin, p->client->ps.viewoffset, eye);
		if (VectorCompare(p->client->ps.viewoffset, vec3_origin)) eye[2] += p->viewheight;
		bool reject = Distance2(at, p->s.origin) < 220*220;
		int step = outsidePVS ? 24 : 8;
		for (int z = -24; !reject && z <= 48; z += step)
			for (int x = -24; !reject && x <= 24; x += step)
				for (int y = -24; !reject && y <= 24; y += step) {
					vec3_t point = {at[0]+x, at[1]+y, at[2]+z};
					trace_t tr = gi.trace(eye, NULL, NULL, point, p, CONTENTS_SOLID);
					reject = tr.startsolid || tr.allsolid || tr.fraction >= 1 || tr.ent != g_edicts ||
					         (tr.contents & CONTENTS_TRANSLUCENT) || (outsidePVS && gi.inPVS(eye, point));
				}
		if (reject) {
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_AUTO_DENY viewer %d at %s eye %s\n", i, vtos(at), vtos(eye));
			return true;
		}
	}
	return !haveViewer;
}

struct Site {
	vec3_t pos;
	float nearest;
};

static bool Overlap(const vec3_t a, const vec3_t b)
{
	float x = a[0] - b[0], y = a[1] - b[1];
	return fabsf(a[2] - b[2]) < 64 && x*x + y*y < 56*56;
}

static int Select(edict_t **spots, int nspots, int wanted, Site *out)
{
	const bool debug = gix.cvar_value("om_botdebug") >= 4;
	auto begin = std::chrono::steady_clock::now();
	vec3_t base;
	if (!GM_SurvivalBaseAnchor(base)) return 0;
	std::vector<edict_t *> viewers;
	for (int i = 1; i <= game.maxclients; ++i) {
		if (!Viewer(&g_edicts[i])) continue;
		viewers.push_back(&g_edicts[i]);
		if (debug) gi.dprintf("CI_AUTO_VIEW slot %d at %s\n", i, vtos(g_edicts[i].s.origin));
	}
	if (viewers.empty()) return 0;

	// Resolve actual standing positions before ranking. A WRS node can be
	// on the floor, while an authored team spawn is already above it.
	const vec3_t mins = {-16,-16,-24}, maxs = {16,16,40};
	std::vector<Site> sites;
	int nodes = 0;
	Bot_WaypointStatus(&nodes, NULL, NULL);
	for (int i = 0; i < nspots + nodes; ++i) {
		vec3_t top, bottom;
		if (i < nspots) {
			VectorCopy(spots[i]->s.origin, top);
			top[2] += 24;
		} else {
			if (!Bot_WaypointNodeOrigin(i - nspots + 1, top)) continue;
			top[2] += 48;
		}
		VectorCopy(top, bottom);
		bottom[2] -= 88;
		trace_t floor = gi.trace(top, mins, maxs, bottom, NULL, MASK_PLAYERSOLID);
		if (floor.startsolid || floor.allsolid || floor.fraction >= 1 || floor.plane.normal[2] < 0.7f ||
		    floor.ent != g_edicts || Distance2(floor.endpos, base) < 256*256) continue;
		Site s;
		VectorCopy(floor.endpos, s.pos);
		s.pos[2] += 1;
		if (gi.pointcontents(s.pos) & MASK_WATER) continue;
		s.nearest = Distance2(s.pos, viewers.front()->s.origin);
		for (edict_t *p : viewers) s.nearest = std::min(s.nearest, Distance2(s.pos, p->s.origin));
		sites.push_back(s);
	}
	std::stable_sort(sites.begin(), sites.end(), [](const Site &a, const Site &b) { return a.nearest > b.nearest; });
	int picked = 0;
	for (const Site &s : sites) {
		bool occupied = false;
		for (int i = 0; i < picked; ++i)
			if (Overlap(out[i].pos, s.pos)) occupied = true;
		for (int i = 1; i <= game.maxclients; ++i)
			if (g_edicts[i].inuse && Overlap(g_edicts[i].s.origin, s.pos)) occupied = true;
		if (occupied || Exposed(s.pos, true)) continue;
		// Require a walkable way out towards a neighbouring navigation site.
		bool exit = false;
		for (const Site &other : sites) {
			float d = Distance2(s.pos, other.pos);
			if (d < 32*32 || d > 192*192 || fabsf(s.pos[2]-other.pos[2]) > 18) continue;
			if (Bot_WaypointHullClear(s.pos, other.pos, mins, maxs, NULL, 18)) {
				exit = true;
				break;
			}
		}
		if (!exit) continue;
		if (debug) gi.dprintf("CI_AUTO_PICK at %s nearest %.1f\n", vtos(s.pos), sqrtf(s.nearest));
		out[picked++] = s;
		if (picked == wanted) break;
	}
	if (debug) {
		double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
		gi.dprintf("CI_AUTO_BATCH t %.2f sites %d picked %d/%d ms %.3f\n", level.time, (int)sites.size(), picked, wanted, ms);
	}
	return picked;
}
} // namespace autospawn
