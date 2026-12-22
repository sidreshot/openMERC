/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Implements: SPEC-741 14 (waypoint records, .wrs load and write, automatic links, paths and junctures, ladders,
 *             spawn table, item tagging, hot spots, routes, editing and drawing), 1.2 (initialisation),
 *             waypoint editor commands; SPEC-143 (.wrs grammar) with the SPEC-741 amendments;
 *             SPEC-AMEND-005 G5.7 (one-waypoint paths, juncture lists and order, route start, signed path numbers);
 *             SPEC-AMEND-006 F5.1-F5.4 (juncture duplicates, verification, editor prints, spawn-table trace)
 * Owner: package G5 (game/src/bots).
 */
#include "bot_local.h"
#include "bot_modes.h"

#include "../modes/g_modes.h"

#include <stdio.h>

BotWaypointSystem g_wps;

/* Optional physical route recorder.  It is deliberately separate from the
 * loaded waypoint graph so recording cannot alter the route bots are using. */
static BotWaypoint g_record_wp[129];
static int g_record_count;
static int g_record_bot;
static bool g_record_written;

static float Dist2(const vec3_t a, const vec3_t b);

static void BotWp_RecordWrite(void)
{
	if (g_record_count < 2)
		return;
	char base[MAX_QPATH], path[MAX_OSPATH];
	BotMapBase(base, sizeof(base));
	Com_sprintf(path, sizeof(path), "%s/bot/wpfiles/%s_recorded.wrs", gix.FS_Gamedir(), base);
	gix.FS_CreatePath(path);
	FILE *f = fopen(path, "wt");
	if (!f)
		return;
	fprintf(f, "Version 5\n");
	fprintf(f, "begin dm\nend dm\nbegin team1\nend team1\nbegin team2\nend team2\n");
	for (int i = 1; i <= g_record_count; i++) {
		const BotWaypoint &w = g_record_wp[i];
		char links[256];
		links[0] = 0;
		for (int l = 0; l < w.nlinks && l < BOT_LINKS; l++) {
			char one[32];
			Com_sprintf(one, sizeof(one), " %d %9.1f", w.link[l], w.cost[l]);
			BotStrCat(links, one, sizeof(links));
		}
		float nd = i < g_record_count ? Dist2(w.origin, g_record_wp[i + 1].origin) : 0.0f;
		fprintf(f, "%d %d (%d %d %d) %9.1f%s\n", i, w.kind,
		        (int)w.origin[0], (int)w.origin[1], (int)w.origin[2], nd, links);
	}
	fclose(f);
	if (gix.cvar_value("developer"))
		gi.dprintf("SURVIVAL_RECORD wrote %d nodes %s\n", g_record_count, path);
}

int BotWp_LinkTarget(int link) { return link & 0x7FFF; }

static float Dist2(const vec3_t a, const vec3_t b)
{
	vec3_t d;
	VectorSubtract(a, b, d);
	return DotProduct(d, d);
}

bool BotWp_Links(int a, int b)
{
	if (a < 1 || a > g_wps.count || b < 1 || b > g_wps.count)
		return false;
	const BotWaypoint &w = g_wps.wp[a];
	for (int i = 0; i < w.nlinks; i++)
		if (BotWp_LinkTarget(w.link[i]) == b)
			return true;
	return false;
}

bool BotWp_Visible(const vec3_t a, const vec3_t b, edict_t *ignore)
{
	trace_t tr = gi.trace(a, vec3_origin, vec3_origin, b, ignore, BOT_TRACE_MASK);
	return tr.fraction == 1.0f && !tr.startsolid;
}

void BotWp_RecordFrame(void)
{
	const float mode = om_survival_record_route ? om_survival_record_route->value : 0.0f;
	if (mode <= 0.0f) {
		if (g_record_count || g_record_bot) {
			memset(g_record_wp, 0, sizeof(g_record_wp));
			g_record_count = 0;
			g_record_bot = 0;
			g_record_written = false;
		}
		return;
	}
	Bot *chosen = NULL;
	int chosen_number = 0;
	for (int n = 1; n <= game.maxclients; n++) {
		Bot *b = &g_bots[n];
		edict_t *ent = g_edicts + n;
		if (!b->inuse || !b->common_infected || !b->survival_zombie || !ent->inuse || !ent->client ||
		    ent->health <= 0 || ent->deadflag)
			continue;
		chosen = b;
		chosen_number = n;
		break;
	}
	if (!chosen)
		return;

	if (g_record_bot && g_record_bot != chosen_number) {
		memset(g_record_wp, 0, sizeof(g_record_wp));
		g_record_count = 0;
		g_record_written = false;
	}
	g_record_bot = chosen_number;
	edict_t *ent = g_edicts + chosen_number;
	if (g_record_count > 0 && Dist2(g_record_wp[g_record_count].origin, ent->s.origin) < 48.0f * 48.0f)
		return;
	if (g_record_count >= 128)
		return;

	const int node = ++g_record_count;
	BotWaypoint &w = g_record_wp[node];
	memset(&w, 0, sizeof(w));
	VectorCopy(ent->s.origin, w.origin);
	w.kind = WPK_STANDARD;
	w.path = -1;
	if (node > 1) {
		BotWaypoint &prev = g_record_wp[node - 1];
		const float cost = Dist2(prev.origin, w.origin);
		prev.link[prev.nlinks] = node;
		prev.cost[prev.nlinks++] = cost;
		w.link[w.nlinks] = node - 1;
		w.cost[w.nlinks++] = cost;
		Bot_WaypointDebugLine(prev.origin, w.origin, 0xff00ffffu, 2);
		if (gix.cvar_value("developer"))
			gi.dprintf("SURVIVAL_RECORD edge %d->%d dist %.1f dz %.1f\n", node - 1, node,
			           sqrtf(cost), w.origin[2] - prev.origin[2]);
	}
	if (gix.cvar_value("developer"))
		gi.dprintf("SURVIVAL_RECORD node %d org %d %d %d\n", node,
		           (int)w.origin[0], (int)w.origin[1], (int)w.origin[2]);
	if (mode >= 2.0f && !g_record_written && g_record_count >= 2) {
		BotWp_RecordWrite();
		g_record_written = true;
	}
}

void BotWp_Reset(void)
{
	g_wps.initialised = g_wps.ready = g_wps.roam = g_wps.editmode = g_wps.written = false;
	g_wps.version = 0;
	g_wps.count = 0;
	g_wps.npaths = 0;
	for (auto &v : g_wps.pj)
		v.clear();
	g_wps.spawns.clear();
	g_wps.blue_base = g_wps.red_base = 0;
	g_wps.control_points.clear();
	g_wps.control_flags.clear();
	g_wps.conquer_goal = 0;
	g_wps.edit_cursor = 0;
	g_wps.draw_from = g_wps.draw_to = 0;
	g_wps.draw_rr = 0;
	memset(g_wps.wp, 0, sizeof(g_wps.wp));
	memset(g_record_wp, 0, sizeof(g_record_wp));
	g_record_count = 0;
	g_record_bot = 0;
	g_record_written = false;
}

//==========================================================================================
// loading (14.2)

namespace {
struct Cursor {
	const char *p;
	const char *end;
	void skip_space()
	{
		while (p < end && (*p == ' ' || *p == '\t'))
			p++;
	}
	bool eol() const { return p >= end || *p == '\r' || *p == '\n'; }
	void next_line()
	{
		while (p < end && *p != '\n')
			p++;
		if (p < end)
			p++;
	}
	bool token(char *out, int cap)
	{
		skip_space();
		int n = 0;
		while (p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
			if (n < cap - 1)
				out[n++] = *p;
			p++;
		}
		out[n] = 0;
		return n > 0;
	}
};
} // namespace

bool BotWp_Load(const char *mapbase)
{
	char path[MAX_QPATH * 2];
	Com_sprintf(path, sizeof(path), "bot/wpfiles/%s.wrs", mapbase);
	void *buf = NULL;
	int len = gix.FS_LoadFile(path, &buf, 0);
	if (len <= 0 || !buf) {
		if (buf)
			gix.FS_FreeFile(buf);
		return false;
	}
	Cursor c{(const char *)buf, (const char *)buf + len};
	char tok[128];
	int version = 0;
	if (c.p >= c.end || *c.p != 'V')
		BotConsoleId(BOTMSG(BM_HEADER), path);
	else {
		c.token(tok, sizeof(tok));
		if (strcmp(tok, "Version"))
			BotConsoleId(BOTMSG(BM_VERSION), path, 0, 5);
		else {
			c.token(tok, sizeof(tok));
			version = atoi(tok);
			if (version != 5)
				BotConsoleId(BOTMSG(BM_VERSION), path, version, 5);
		}
	}
	c.next_line();
	g_wps.version = version;
	/* dm/team1/team2 sections: read and discarded (the spawn table is rebuilt from the map) */
	if (version >= 4) {
		for (;;) {
			const char *save = c.p;
			c.skip_space();
			if (c.p + 5 <= c.end && !strncmp(c.p, "begin", 5)) {
				c.next_line();
				for (;;) {
					c.skip_space();
					if (c.p >= c.end || (c.p + 3 <= c.end && !strncmp(c.p, "end", 3))) {
						c.next_line();
						break;
					}
					c.next_line();
				}
				continue;
			}
			c.p = save;
			break;
		}
	}
	g_wps.count = 0;
	while (c.p < c.end) {
		c.skip_space();
		if (c.p < c.end && *c.p == '$')
			break;
		if (c.eol()) {
			c.next_line();
			continue;
		}
		const char *line_start = c.p;
		(void)line_start;
		BotWaypoint w;
		memset(&w, 0, sizeof(w));
		w.path = -1;
		bool ok = c.token(tok, sizeof(tok)); /* id (positional, not checked) */
		ok = ok && c.token(tok, sizeof(tok));
		w.kind = atoi(tok);
		/* (x y z) */
		float v[3] = {0, 0, 0};
		for (int k = 0; k < 3 && ok; k++) {
			ok = c.token(tok, sizeof(tok));
			const char *s = tok;
			if (*s == '(')
				s++;
			v[k] = (float)atof(s);
		}
		if (!ok) {
			c.next_line();
			continue;
		}
		VectorCopy(v, w.origin);
		bool add = true;
		if (version > 4) {
			c.skip_space();
			if (c.p < c.end && *c.p == 'c') {
				c.token(tok, sizeof(tok));
				w.tag = atoi(tok + 1);
			}
		}
		if (version >= 2) {
			c.skip_space();
			if (c.eol())
				add = false; /* a line that ends before next_d2 is not added */
			else {
				c.token(tok, sizeof(tok));
				w.next_d2 = (float)atof(tok);
			}
		}
		if (version >= 3 && add) {
			while (!c.eol()) {
				char t2[64];
				if (!c.token(tok, sizeof(tok)) || !c.token(t2, sizeof(t2)))
					break;
				if (w.nlinks < BOT_LINKS) {
					w.link[w.nlinks] = atoi(tok);
					w.cost[w.nlinks] = (float)atof(t2);
					w.nlinks++;
				}
			}
		}
		c.next_line();
		if (add && g_wps.count < BOT_WP_MAX)
			g_wps.wp[++g_wps.count] = w;
	}
	gix.FS_FreeFile(buf);
	BotWp_BuildSpawnTable();
	BotWp_BuildPaths();
	BotWp_MarkLadders();
	return true;
}

void BotWp_MarkLadders(void)
{
	for (int i = 1; i < g_wps.count; i++) {
		const float *a = g_wps.wp[i].origin, *b = g_wps.wp[i + 1].origin;
		float h = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]));
		if (b[2] - a[2] > 64 && h < 64) {
			g_wps.wp[i].kind = WPK_LADDER_BOTTOM;
			g_wps.wp[i + 1].kind = WPK_LADDER_TOP;
		}
	}
}

//==========================================================================================
// spawn table (14.5)

static const char *g_spawn_classes[3] = {"info_player_deathmatch", "info_player_team1", "info_player_team2"};

void BotWp_BuildSpawnTable(void)
{
	g_wps.spawns.clear();
	for (int i = 1; i <= g_wps.count; i++)
		g_wps.wp[i].spawn = 0;
	for (int cls = 0; cls < 3; cls++) {
		int ordinal = 0;
		for (int e = 1; e < globals.num_edicts; e++) {
			edict_t *ent = g_edicts + e;
			if (!ent->inuse || !ent->classname || strcmp(ent->classname, g_spawn_classes[cls]))
				continue;
			BotSpawnRef r;
			r.cls = cls;
			r.ordinal = ordinal++;
			r.ent = ent;
			/* SPEC-AMEND-006 F5.3: point trace from each waypoint to the spawn point, ignoring entity 1, mask
			 * 0x02010003, accepted only with fraction exactly 1; the smallest squared distance wins (first on ties) */
			r.wp = 0;
			float bd = 0;
			for (int i = 1; i <= g_wps.count; i++) {
				trace_t tr = gi.trace(g_wps.wp[i].origin, vec3_origin, vec3_origin, ent->s.origin, g_edicts + 1,
				                      BOT_TRACE_MASK);
				if (tr.fraction != 1.0f)
					continue;
				float d = Dist2(ent->s.origin, g_wps.wp[i].origin);
				if (!r.wp || d < bd) {
					r.wp = i;
					bd = d;
				}
			}
			if (!r.wp && GM_Mode() == GM_SURVIVAL) {
				/* Survival validates the actual monster hull and floor in
				 * GM_SurvivalFindTeamSpawn.  A strict point trace can still reject
				 * the exact flag waypoint because the authored spawn origin touches
				 * the flag/platform.  Keep that physical spawn anchored to its
				 * nearest waypoint instead of silently selecting another route start. */
				for (int i = 1; i <= g_wps.count; i++) {
					float d = Dist2(ent->s.origin, g_wps.wp[i].origin);
					if (d <= 128.0f * 128.0f && (!r.wp || d < bd)) {
						r.wp = i;
						bd = d;
					}
				}
			}
			if (r.wp)
				g_wps.wp[r.wp].spawn = 1;
			g_wps.spawns.push_back(r);
		}
	}
}

int BotWp_SpawnWaypoint(edict_t *spot)
{
	for (auto &r : g_wps.spawns)
		if (r.ent == spot)
			return r.wp;
	return 0;
}

int BotWp_Nearest(const vec3_t p, float maxdist, bool needvisible, edict_t *ignore, bool skip_spawn)
{
	int best = 0;
	float bd = maxdist * maxdist;
	for (int i = 1; i <= g_wps.count; i++) {
		if (skip_spawn && g_wps.wp[i].spawn)
			continue;
		float d = Dist2(p, g_wps.wp[i].origin);
		if (d > bd || (best && d >= bd))
			continue;
		if (needvisible && !BotWp_Visible(p, g_wps.wp[i].origin, ignore))
			continue;
		best = i;
		bd = d;
	}
	return best;
}

//==========================================================================================
// paths and junctures (14.4)

void BotWp_VerifyPaths(void);

static int ConsecutiveNeighbour(int e, int t) { return (t == e - 1 && BotWp_Links(e, t)) || (t == e + 1 && BotWp_Links(e, t)); }

/* juncture list of path p: ordered by the juncture's waypoint id, entries at the same waypoint in creation order */
static void InsertJuncture(int p, const BotJuncture &j)
{
	std::vector<BotJuncture> &v = g_wps.pj[p];
	size_t at = v.size();
	while (at > 0 && v[at - 1].node > j.node)
		at--;
	v.insert(v.begin() + at, j);
}

/* a real juncture entry: adding is refused when the path already holds a record with the same own-side and other-side
 * waypoints (SPEC-AMEND-006 F5.1; the other path number plays no part); it removes a dead end at the same waypoint of
 * that path */
static void AddJuncture(int p, int node, int opath, int onode)
{
	std::vector<BotJuncture> &v = g_wps.pj[p];
	for (auto &o : v)
		if (o.node == node && o.onode == onode)
			return;
	for (size_t k = 0; k < v.size();)
		if (v[k].node == node && v[k].opath < 0)
			v.erase(v.begin() + k);
		else
			k++;
	InsertJuncture(p, BotJuncture{node, opath, onode});
}

/* a dead end is not added where the path already has a juncture at that waypoint */
static void AddDeadEnd(int p, int node, int onode)
{
	for (auto &o : g_wps.pj[p])
		if (o.node == node)
			return;
	InsertJuncture(p, BotJuncture{node, -1, onode});
}

/* SPEC-741 14.4 with SPEC-AMEND-005 G5.7: every waypoint that is not a spawn waypoint belongs to exactly one path; a
 * path starts at the first waypoint not yet in a path and extends while the current waypoint links to id + 1 and
 * id + 1 is not a spawn waypoint (one-waypoint paths included); waypoints left after the 255th path are in no path.
 * Junctures are created path by path, first end before last end, each added to its own path and then to the other. */
void BotWp_BuildPaths(void)
{
	g_wps.npaths = 0;
	for (auto &v : g_wps.pj)
		v.clear();
	for (int i = 1; i <= g_wps.count; i++)
		g_wps.wp[i].path = -1;
	bool warned = false;
	int i = 1;
	while (i <= g_wps.count) {
		if (g_wps.wp[i].spawn) {
			i++;
			continue;
		}
		int k = i;
		while (k + 1 <= g_wps.count && !g_wps.wp[k + 1].spawn && BotWp_Links(k, k + 1))
			k++;
		if (g_wps.npaths >= BOT_PATH_MAX) {
			if (!warned)
				gi.dprintf("Too many paths...some paths will not used for route-finding.\n");
			warned = true;
		} else {
			int p = g_wps.npaths++;
			g_wps.paths[p].start = i;
			g_wps.paths[p].end = k;
			for (int j = i; j <= k; j++)
				g_wps.wp[j].path = p;
		}
		i = k + 1;
	}
	for (int p = 0; p < g_wps.npaths; p++) {
		int ends[2] = {g_wps.paths[p].start, g_wps.paths[p].end};
		for (int k = 0; k < 2; k++) {
			int e = ends[k];
			const BotWaypoint &w = g_wps.wp[e];
			int best = -1;
			float bc = 0;
			for (int l = 0; l < w.nlinks; l++) {
				int t = BotWp_LinkTarget(w.link[l]);
				if (t < 1 || t > g_wps.count || w.cost[l] >= 16384.0f)
					continue;
				if (ConsecutiveNeighbour(e, t) || g_wps.wp[t].spawn)
					continue;
				if (best < 0 || w.cost[l] < bc) {
					best = t;
					bc = w.cost[l];
				}
			}
			if (best < 0) {
				/* no candidate: a dead-end record with other node 0 (black box, F5: the original's bot_wp_pathinfo
				 * lists "...with path 0 between nodes 53 and 0" for such an end, jpndm2 path 2) */
				AddDeadEnd(p, e, 0);
				continue;
			}
			int q = g_wps.wp[best].path;
			if (q < 0)
				AddDeadEnd(p, e, best);
			else {
				AddJuncture(p, e, q, best);
				/* a loop juncture (q = p) is seen from the same side both times: the second addition is refused,
				 * so it appears once, at the end that created it (SPEC-AMEND-006 F5.1) */
				if (q != p)
					AddJuncture(q, best, p, e);
			}
		}
	}
	/* verified after every path build while bot_wp_edit != 0 (SPEC-AMEND-006 F5.1) */
	if (bot_wp_edit && bot_wp_edit->value != 0)
		BotWp_VerifyPaths();
}

/* 1.07f handles path numbers as signed bytes in the route search (SPEC-AMEND-005 G5.7): routes only start in and cross
 * into paths numbered 1-127 (index 0-126 here) */
static bool RoutablePath(int p) { return p >= 0 && p < g_wps.npaths && (signed char)(p + 1) > 0; }

/* juncture sides: (path, index in that path's juncture list) */
struct Side {
	int p, i;
};
static const BotJuncture &SideJ(Side s) { return g_wps.pj[s.p][s.i]; }
static bool SideEq(Side a, Side b) { return a.p == b.p && a.i == b.i; }

/* the first entry in list order with the smallest |waypoint id - node| */
static Side NearestSide(int path, int node)
{
	Side best{-1, -1};
	int bd = 0;
	const std::vector<BotJuncture> &v = g_wps.pj[path];
	for (int i = 0; i < (int)v.size(); i++) {
		int d = abs(v[i].node - node);
		if (best.p < 0 || d < bd) {
			best = Side{path, i};
			bd = d;
		}
	}
	return best;
}

/* the matching entry on the other path (none for a dead end or a path the route search cannot enter) */
static Side CrossSide(Side s)
{
	const BotJuncture &j = SideJ(s);
	if (!RoutablePath(j.opath))
		return Side{-1, -1};
	const std::vector<BotJuncture> &v = g_wps.pj[j.opath];
	for (int i = 0; i < (int)v.size(); i++)
		if (v[i].node == j.onode && v[i].opath == s.p)
			return Side{j.opath, i};
	return Side{-1, -1};
}

bool BotWp_Route(int start, int dest, std::vector<BotRouteStep> &out)
{
	out.clear();
	if (start < 1 || start > g_wps.count || dest < 1 || dest > g_wps.count)
		return false;
	int ps = g_wps.wp[start].path, pd = g_wps.wp[dest].path;
	if (!RoutablePath(ps))
		return false; /* a start in no path (or in path 128+) gives no route */
	if (ps == pd)
		return true; /* walk along the path */
	Side from = NearestSide(ps, start);
	/* a destination in no path has no target juncture: only the 100-step cap gives a (truncated) route */
	Side to = pd >= 0 ? NearestSide(pd, dest) : Side{-1, -1};
	if (from.p < 0)
		return false;
	std::vector<std::vector<char>> visited(g_wps.npaths);
	for (int p = 0; p < g_wps.npaths; p++)
		visited[p].assign(g_wps.pj[p].size(), 0);
	struct Frame {
		Side s;
		int move; /* next move to try: 0 next, 1 cross, 2 previous, 3 done */
	};
	std::vector<Frame> st;
	st.push_back(Frame{from, 0});
	visited[from.p][from.i] = 1;
	int steps = 1;
	bool found = to.p >= 0 && SideEq(from, to);
	while (!found && !st.empty() && steps < 100) {
		Frame &f = st.back();
		if (f.move > 2) {
			st.pop_back();
			continue;
		}
		int mv = f.move++;
		Side nb{-1, -1};
		if (mv == 1)
			nb = CrossSide(f.s);
		else if (mv == 0 && f.s.i + 1 < (int)g_wps.pj[f.s.p].size())
			nb = Side{f.s.p, f.s.i + 1};
		else if (mv == 2 && f.s.i > 0)
			nb = Side{f.s.p, f.s.i - 1};
		if (nb.p < 0 || visited[nb.p][nb.i])
			continue;
		visited[nb.p][nb.i] = 1;
		steps++;
		st.push_back(Frame{nb, 0});
		if (to.p >= 0 && SideEq(nb, to))
			found = true;
	}
	/* the partial route is used when the search stops at its cap; an exhausted search has no route */
	for (auto &f : st)
		out.push_back(BotRouteStep{SideJ(f.s).node, f.s.p});
	return !out.empty();
}

static int BotWp_SurvivalTarget(const vec3_t from)
{
	if (g_wps.red_base)
		return g_wps.red_base;
	vec3_t base;
	if (!GM_SurvivalPlayerBase(base))
		return 0;
	int target = 0;
	float target_distance = 512.0f * 512.0f;
	for (int candidate = 1; candidate <= g_wps.count; candidate++) {
		float distance = Dist2(base, g_wps.wp[candidate].origin);
		if (distance >= target_distance)
			continue;
		bool reachable = false;
		for (int source = 1; source <= g_wps.count; source++) {
			if (g_wps.wp[source].spawn || Dist2(from, g_wps.wp[source].origin) > 768.0f * 768.0f)
				continue;
			std::vector<BotRouteStep> route;
			if (BotWp_Route(source, candidate, route) && !route.empty() && route.back().node == candidate) {
				reachable = true;
				break;
			}
		}
		if (reachable) {
			target = candidate;
			target_distance = distance;
		}
	}
	return target;
}

//==========================================================================================
// automatic links (14.3)

static void AddSpawnWaypoints(void)
{
	for (int cls = 0; cls < 3; cls++)
		for (int e = 1; e < globals.num_edicts; e++) {
			edict_t *ent = g_edicts + e;
			if (!ent->inuse || !ent->classname || strcmp(ent->classname, g_spawn_classes[cls]))
				continue;
			bool have = false;
			for (int i = 1; i <= g_wps.count && !have; i++)
				if (Dist2(ent->s.origin, g_wps.wp[i].origin) <= 100.0f &&
				    BotWp_Visible(ent->s.origin, g_wps.wp[i].origin, NULL))
					have = true;
			if (have || g_wps.count >= BOT_WP_MAX)
				continue;
			BotWaypoint &w = g_wps.wp[++g_wps.count];
			memset(&w, 0, sizeof(w));
			VectorCopy(ent->s.origin, w.origin);
			w.path = -1;
		}
}

void BotWp_AutoLinks(void)
{
	AddSpawnWaypoints();
	BotWp_BuildSpawnTable();
	edict_t *client1 = g_edicts + 1;
	for (int i = 1; i <= g_wps.count; i++) {
		BotWaypoint &w = g_wps.wp[i];
		int cand[BOT_LINKS];
		float cd[BOT_LINKS];
		int nc = 0;
		for (int j = 1; j <= g_wps.count; j++) {
			if (j == i || g_wps.wp[j].spawn)
				continue;
			float d = Dist2(w.origin, g_wps.wp[j].origin);
			if (VectorCompare(w.origin, g_wps.wp[j].origin))
				continue; /* duplicate position */
			trace_t tr = gi.trace(w.origin, vec3_origin, vec3_origin, g_wps.wp[j].origin, client1, BOT_TRACE_MASK);
			bool ok = tr.fraction == 1.0f;
			if (!ok && tr.ent && tr.ent->classname && strstr(tr.ent->classname, "door"))
				ok = true;
			if (!ok)
				continue;
			/* keep the 8 nearest */
			int pos = nc;
			while (pos > 0 && cd[pos - 1] > d)
				pos--;
			if (pos >= BOT_LINKS)
				continue;
			int last = nc < BOT_LINKS ? nc : BOT_LINKS - 1;
			for (int k = last; k > pos; k--) {
				cand[k] = cand[k - 1];
				cd[k] = cd[k - 1];
			}
			cand[pos] = j;
			cd[pos] = d;
			if (nc < BOT_LINKS)
				nc++;
		}
		/* stored most expensive first */
		w.nlinks = nc;
		for (int k = 0; k < nc; k++) {
			int src = nc - 1 - k;
			w.link[k] = cand[src] | (sqrtf(cd[src]) < 150.0f ? WP_LINKFLAG : 0);
			w.cost[k] = cd[src];
		}
		if (!nc)
			BotConsoleId(BOTMSG(BM_PLACEMENT), i);
	}
	BotWp_BuildPaths();
}

//==========================================================================================
// item tagging (14.6)

static const int g_weapon_pref[16] = {0, 0, 1, 0, 2, 6, 3, 5, 4, 10, 7, 9, 8, 0, 0, 0};

void BotWp_TagItems(void)
{
	g_wps.control_points.clear();
	g_wps.control_flags.clear();
	g_wps.conquer_goal = 0;
	for (int i = 1; i <= g_wps.count; i++)
		g_wps.wp[i].pref = 0;
	for (int e = 1; e < globals.num_edicts; e++) {
		edict_t *ent = g_edicts + e;
		if (!ent->inuse || !ent->item)
			continue;
		int idx = ITEM_INDEX(ent->item);
		bool weapon = ent->item->kind == IK_WEAPON;
		if (!weapon && idx != 36 && idx != 39)
			continue;
		int best = 0;
		float bd = 64.0f * 64.0f;
		for (int i = 1; i <= g_wps.count; i++) {
			const float *w = g_wps.wp[i].origin;
			if (w[2] > ent->s.origin[2] + 41 || w[2] < ent->s.origin[2] - 45)
				continue;
			float d = Dist2(w, ent->s.origin);
			if (d > bd || (best && d >= bd))
				continue;
			if (!BotWp_Visible(ent->s.origin, w, ent))
				continue;
			best = i;
			bd = d;
		}
		if (!best)
			continue;
		if (idx == 36) {
			/* CTF flags: blue (team 1) and red (team 2) bases; the flag's team comes from the game-mode code */
			int team = BotMode_FlagTeam(ent);
			if (team == 2)
				g_wps.red_base = best;
			else if (team == 1)
				g_wps.blue_base = best;
		} else if (idx == 39) {
			g_wps.wp[best].kind = WPK_CONTROL;
			g_wps.control_points.push_back(best);
			g_wps.control_flags.push_back(ent);
		} else {
			int wid = ent->item->value;
			if (wid >= 0 && wid < 16)
				g_wps.wp[best].pref = g_weapon_pref[wid];
		}
	}
	if (deathmatch->value == 7) {
		for (int i = 1; i <= g_wps.count; i++)
			if (GM_InConquerZone(g_wps.wp[i].origin)) {
				g_wps.conquer_goal = i;
				break;
			}
	}
}

//==========================================================================================
// initialisation (1.2)

void BotWp_Init(void)
{
	BotWp_Reset();
	g_wps.initialised = true;
	if (bot_waypoints->value == 0) {
		g_wps.roam = true;
		g_wps.ready = true;
		return;
	}
	char base[MAX_QPATH];
	BotMapBase(base, sizeof(base));
	if (!BotWp_Load(base)) {
		char path[MAX_QPATH * 2];
		Com_sprintf(path, sizeof(path), "bot/wpfiles/%s.wrs", base);
		BotConsoleId(BOTMSG(BM_NOFILE), path, level.mapname);
		g_wps.ready = false;
		g_wps.editmode = bot_wp_edit->value != 0;
		return;
	}
	if (bot_wp_edit->value != 0) {
		g_wps.editmode = true;
		g_wps.ready = false;
		BotDevMsg("In waypoint edit mode. Use writewpfile to save any changes..\n"); /* two dots as 1.07f */
	} else {
		g_wps.ready = true;
		BotDevMsg("Waypoints loaded and placed from file.\n");
	}
	BotWp_TagItems();
}

void Bot_WaypointStatus(int *count, int *paths, int *ready)
{
	if (count)
		*count = g_wps.count;
	if (paths)
		*paths = g_wps.npaths;
	if (ready)
		*ready = g_wps.ready ? 1 : 0;
}

void Bot_WaypointBases(int *blue_base, int *red_base)
{
	if (blue_base)
		*blue_base = g_wps.blue_base;
	if (red_base)
		*red_base = g_wps.red_base;
}

int Bot_WaypointTeamSpawn(int team, int ordinal)
{
	if (team < 1 || team > 2 || ordinal < 0)
		return 0;
	for (const BotSpawnRef &r : g_wps.spawns)
		if (r.cls == team && r.ordinal == ordinal)
			return r.wp;
	return 0;
}

int Bot_WaypointIsSpawn(int node)
{
	if (node < 1 || node > g_wps.count)
		return 0;
	if (g_wps.wp[node].spawn)
		return 1;
	for (const BotSpawnRef &r : g_wps.spawns)
		if (r.wp == node || (r.ent && Dist2(g_wps.wp[node].origin, r.ent->s.origin) <= 96.0f * 96.0f))
			return 1;
	return 0;
}

int Bot_WaypointNodeOrigin(int node, vec3_t out)
{
	if (node < 1 || node > g_wps.count || !out)
		return 0;
	VectorCopy(g_wps.wp[node].origin, out);
	return 1;
}

int Bot_WaypointHullClear(const vec3_t from, const vec3_t to, const vec3_t mins,
                          const vec3_t maxs, edict_t *ignore, float step_height)
{
	const bool survival = GM_Mode() == GM_SURVIVAL;
	/* A wave route is static world navigation. Other bot clients are moving
	 * bodies, not obstacles in the graph; including CONTENTS_MONSTER makes a
	 * crowd reject its own corridor and oscillate at the first neighbour. */
	const int hull_mask = survival ? MASK_DEADSOLID : 0x2020003;
	vec3_t hull_from;
	VectorCopy(from, hull_from);
	vec3_t hull_to;
	VectorCopy(to, hull_to);
	if (survival) {
		/* A trace can report a clear segment while its endpoint is already
		 * inside a brush.  Never select such a waypoint for a monster hull.
		 * A grounded hull touches the floor at its exact origin, so the
		 * zero-length probe is lifted by one unit to test brush overlap. */
		vec3_t endpoint_origin;
		VectorCopy(to, endpoint_origin);
		endpoint_origin[2] += 1.0f;
		trace_t endpoint = gi.trace(endpoint_origin, mins, maxs, endpoint_origin, ignore, hull_mask);
		if (endpoint.allsolid)
			return 0;
		/* Walkability, modelled on StepMove.  A diagonal aerial sweep must
		 * never count: it clears a tall wall by one unit at the sweep's end
		 * while no real step can reproduce the flight (nycctf1 132 -> 39).
		 * A rise is valid only as lift-cross-land; a drop only as
		 * cross-then-land; level movement as a horizontal sweep lifted by
		 * one unit (the grounded lower face reads fraction 0 on flat floor). */
		float rise = to[2] - from[2];
		vec3_t level_to;
		VectorCopy(to, level_to);
		level_to[2] = from[2];
		if (rise > 1.0f) {
			if (step_height <= 0.0f)
				return 0;
			vec3_t raised_from, raised_to;
			VectorCopy(from, raised_from);
			VectorCopy(level_to, raised_to);
			raised_from[2] += step_height;
			raised_to[2] += step_height;
			trace_t raised = gi.trace(raised_from, mins, maxs, raised_to, ignore, hull_mask);
			if (raised.startsolid || raised.fraction < 1.0f)
				return 0;
			trace_t down = gi.trace(raised_to, mins, maxs, to, ignore, hull_mask);
			if (down.startsolid || down.allsolid)
				return 0;
			/* The landing must support the hull.  A wall-top sliver passes the
			 * overlap probe, but a 32-wide body cannot stand on it and slides
			 * off during the real step (nycctf1 132 -> 39).  Probe the four
			 * bottom corners and the centre for a floor within one step. */
			int supported = 0;
			for (int probe = 0; probe < 5; probe++) {
				vec3_t point;
				VectorCopy(to, point);
				if (probe < 4) {
					point[0] += (probe & 1) ? maxs[0] - 1.0f : mins[0] + 1.0f;
					point[1] += (probe & 2) ? maxs[1] - 1.0f : mins[1] + 1.0f;
				}
				vec3_t point_down;
				VectorCopy(point, point_down);
				point_down[2] -= step_height * 2.0f;
				trace_t floor = gi.trace(point, vec3_origin, vec3_origin, point_down, ignore, hull_mask);
				if (!floor.startsolid && !floor.allsolid && floor.fraction < 1.0f &&
				    point[2] - floor.endpos[2] <= step_height)
					supported++;
			}
			if (supported < 3)
				return 0;
			return 1;
		}
		hull_from[2] += 1.0f;
		level_to[2] += 1.0f;
		trace_t level = gi.trace(hull_from, mins, maxs, level_to, ignore, hull_mask);
		if (level.allsolid || level.fraction < 1.0f)
			return 0;
		if (rise < -1.0f) {
			trace_t down = gi.trace(level_to, mins, maxs, to, ignore, hull_mask);
			return !down.startsolid && !down.allsolid;
		}
		return 1;
	}
	trace_t direct = gi.trace(hull_from, mins, maxs, hull_to, ignore, hull_mask);
	if (!direct.allsolid && direct.fraction >= 0.95f)
		return 1;
	if (step_height <= 0.0f)
		return 0;
	vec3_t raised_from, raised_to;
	VectorCopy(from, raised_from);
	VectorCopy(hull_to, raised_to);
	raised_from[2] += step_height;
	raised_to[2] += step_height;
	trace_t raised = gi.trace(raised_from, mins, maxs, raised_to, ignore, hull_mask);
	if (raised.startsolid || raised.fraction < 0.95f)
		return 0;
	trace_t down = gi.trace(raised_to, mins, maxs, hull_to, ignore, hull_mask);
	return !down.startsolid && !down.allsolid && down.fraction >= 0.0f;
}

int Bot_WaypointSurvivalNodeOrigin(int node, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out)
{
	if (node < 1 || node > g_wps.count || !out)
		return false;
	const int node_mask = GM_Mode() == GM_SURVIVAL ? MASK_DEADSOLID : MASK_MONSTERSOLID;
	vec3_t start, end;
	VectorCopy(g_wps.wp[node].origin, start);
	start[2] += 64.0f;
	VectorCopy(start, end);
	end[2] -= 256.0f;
	/* WRS stores a floor point, not a monster origin.  Find the floor with a
	 * point trace first; sweeping the full hull down from above can reject a
	 * valid corridor when a low ceiling touches the temporary hull before it
	 * reaches the floor.  Validate the actual standing hull separately at the
	 * resolved origin. */
	trace_t floor = gi.trace(start, vec3_origin, vec3_origin, end, ignore, node_mask);
	if (floor.startsolid || floor.allsolid || floor.fraction >= 1.0f || floor.plane.normal[2] < 0.7f)
		return false;
	VectorCopy(floor.endpos, out);
	/* Convert the surface point into the actor origin expected by a hull
	 * trace.  The monster's negative Z mins place its feet on this surface. */
	out[2] -= mins[2];
	vec3_t probe;
	VectorCopy(out, probe);
	probe[2] += 1.0f;
	trace_t occupied = gi.trace(probe, mins, maxs, probe, ignore, node_mask);
	if (occupied.startsolid || occupied.allsolid)
		return false;
	return true;
}

int Bot_WaypointNextRouteNodeHullAvoidList(int current, int dest, const int *avoid_list, int avoid_count,
                                   const vec3_t from, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out, int *next)
{
	if (current < 1 || current > g_wps.count || dest < 1 || dest > g_wps.count || !out)
		return 0;
	const bool survival_route = GM_Mode() == GM_SURVIVAL;
	const int avoid = avoid_list && avoid_count > 0 ? avoid_list[0] : 0;
	const int avoid2 = avoid_list && avoid_count > 1 ? avoid_list[1] : 0;
	const int avoid3 = avoid_list && avoid_count > 2 ? avoid_list[2] : 0;
	const int avoid4 = avoid_list && avoid_count > 3 ? avoid_list[3] : 0;
	if (!RoutablePath(g_wps.wp[current].path) && !survival_route) {
		/* A team spawn is a physical anchor, not a path bucket.  Leave it
		 * through one of its authored exits whose continuation reaches the
		 * base; never jump from the spawn directly to an interior waypoint. */
		int exit_node = 0;
		float exit_distance = 0.0f;
		for (int link = 0; link < g_wps.wp[current].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[current].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || neighbour == avoid || neighbour == avoid2 ||
			    g_wps.wp[neighbour].spawn)
				continue;
			std::vector<BotRouteStep> continuation;
			if (!BotWp_Route(neighbour, dest, continuation) || continuation.empty())
				continue;
			if (!Bot_WaypointHullClear(from, g_wps.wp[neighbour].origin, mins, maxs, ignore, 32.0f))
				continue;
			float distance = Dist2(g_wps.wp[neighbour].origin, g_wps.wp[dest].origin);
			if (!exit_node || distance < exit_distance) {
				exit_node = neighbour;
				exit_distance = distance;
			}
		}
		if (exit_node) {
			VectorCopy(g_wps.wp[exit_node].origin, out);
			if (next)
				*next = exit_node;
			return 1;
		}
		return 0;
	}

	/* A flag anchor may be present in the waypoint table but disconnected
	 * from the authored graph.  Re-anchor this hull-aware query to the
	 * closest node with a complete graph route, otherwise the caller can
	 * repeatedly receive its current spawn node as a self-loop. */
	std::vector<BotRouteStep> direct_route;
	if (!survival_route &&
	    (!BotWp_Route(current, dest, direct_route) || direct_route.empty() || direct_route.back().node != dest)) {
		int original_dest = dest;
		int reachable_dest = 0;
		float reachable_distance = 768.0f * 768.0f;
		for (int i = 1; i <= g_wps.count; i++) {
			if (i == current || g_wps.wp[i].spawn || !RoutablePath(g_wps.wp[i].path))
				continue;
			float distance = Dist2(g_wps.wp[i].origin, g_wps.wp[original_dest].origin);
			if (distance > reachable_distance)
				continue;
			std::vector<BotRouteStep> candidate;
			if (!BotWp_Route(current, i, candidate) || candidate.empty() || candidate.back().node != i)
				continue;
			reachable_dest = i;
			reachable_distance = distance;
		}
		if (reachable_dest)
			dest = reachable_dest;
	}
	/* Prefer a node-level graph route.  Path/juncture routing below can report a
	 * route for two nodes on one path without identifying a hull-safe first
	 * edge, which makes a large monster oscillate at the first blocked corner. */
	int local_avoid[10] = {0};
	int local_avoid_count = 0;
	for (int i = 0; avoid_list && i < avoid_count && local_avoid_count < 10; i++) {
		if (avoid_list[i] <= 0)
			continue;
		bool duplicate = false;
		for (int j = 0; j < local_avoid_count; j++)
			if (local_avoid[j] == avoid_list[i])
				duplicate = true;
		if (!duplicate)
			local_avoid[local_avoid_count++] = avoid_list[i];
	}
		int fallback = 0;
	float fallback_fraction = 0.0f;
	for (int attempt = 0; attempt < 8; attempt++) {
		std::vector<int> previous(g_wps.count + 1, -1);
		std::vector<int> queue;
		queue.reserve(g_wps.count);
		previous[current] = current;
		queue.push_back(current);
		for (size_t qi = 0; qi < queue.size() && previous[dest] < 0; qi++) {
			int node = queue[qi];
			int neighbour_count = g_wps.wp[node].nlinks;
			bool survival_blocked_edge = false;
		for (int link = 0; link < neighbour_count; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[node].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || previous[neighbour] >= 0)
				continue;
			if (survival_route) {
					if (neighbour == node)
						continue;
					float dx = g_wps.wp[neighbour].origin[0] - g_wps.wp[node].origin[0];
					float dy = g_wps.wp[neighbour].origin[1] - g_wps.wp[node].origin[1];
					float dz = fabsf(g_wps.wp[neighbour].origin[2] - g_wps.wp[node].origin[2]);
					if (dx * dx + dy * dy > 768.0f * 768.0f ||
					    (dz > 192.0f && !(g_wps.wp[node].kind == WPK_LADDER_BOTTOM &&
					                     g_wps.wp[neighbour].kind == WPK_LADDER_TOP) &&
					     !(g_wps.wp[node].kind == WPK_LADDER_TOP &&
					       g_wps.wp[neighbour].kind == WPK_LADDER_BOTTOM)))
					    {
					    continue;
					    }
				}
				/* AutoLinks is shared with ordinary bots and uses a point trace.
				 * Survival must validate each horizontal graph edge with the actual
				 * monster hull, not only the first edge from the current origin. */
				if (fabsf(g_wps.wp[neighbour].origin[2] - g_wps.wp[node].origin[2]) <= 192.0f) {
					vec3_t edge_from, edge_to;
					VectorCopy(node == current ? from : g_wps.wp[node].origin, edge_from);
					VectorCopy(g_wps.wp[neighbour].origin, edge_to);
					/* WRS stores the floor point while the monster origin is eight
					 * units above it.  Using -mins[2] here put later edges 24 units
					 * too high and made the hull test reject the connected corridor. */
					if (survival_route) {
						bool ladder_edge =
							(g_wps.wp[node].kind == WPK_LADDER_BOTTOM &&
							 g_wps.wp[neighbour].kind == WPK_LADDER_TOP) ||
							(g_wps.wp[node].kind == WPK_LADDER_TOP &&
							 g_wps.wp[neighbour].kind == WPK_LADDER_BOTTOM);
						if (!ladder_edge) {
							if (node != current &&
							    !Bot_WaypointSurvivalNodeOrigin(node, mins, maxs, ignore, edge_from)) {
								continue;
							}
							if (!Bot_WaypointSurvivalNodeOrigin(neighbour, mins, maxs, ignore, edge_to)) {
								continue;
							}
						}
					}
					if (!Bot_WaypointHullClear(edge_from, edge_to, mins, maxs,
					                          ignore, 32.0f)) {
						survival_blocked_edge = true;
						continue;
					}
					}
				bool excluded = false;
				for (int i = 0; i < local_avoid_count; i++)
					if (local_avoid[i] == neighbour)
						excluded = true;
				if (excluded)
					continue;
				previous[neighbour] = node;
				queue.push_back(neighbour);
			}
			if (survival_route && survival_blocked_edge) {
				vec3_t edge_from;
				bool edge_from_valid = node == current;
				if (edge_from_valid)
					VectorCopy(from, edge_from);
				else
					edge_from_valid = Bot_WaypointSurvivalNodeOrigin(node, mins, maxs, ignore, edge_from);
				if (edge_from_valid) {
					for (int rescue = 1; rescue <= g_wps.count; rescue++) {
						if (previous[rescue] >= 0 || rescue == node || rescue == avoid || rescue == avoid2 ||
						    rescue == avoid3 || rescue == avoid4 || g_wps.wp[rescue].spawn)
							continue;
						float dx = g_wps.wp[rescue].origin[0] - g_wps.wp[node].origin[0];
						float dy = g_wps.wp[rescue].origin[1] - g_wps.wp[node].origin[1];
						if (dx * dx + dy * dy > 512.0f * 512.0f)
							continue;
						vec3_t edge_to;
						if (!Bot_WaypointSurvivalNodeOrigin(rescue, mins, maxs, ignore, edge_to) ||
						    !Bot_WaypointHullClear(edge_from, edge_to, mins, maxs, ignore, 32.0f))
							continue;
						previous[rescue] = node;
						queue.push_back(rescue);
						}
				}
			}
		}
		if (previous[dest] < 0)
			break;
		int candidate = dest;
		while (previous[candidate] != current)
			candidate = previous[candidate];
		/* Apply the same step-aware hull test to the selected first edge as to
		 * the BFS edges.  A plain trace here accepted a point-clear corner but
		 * rejected the actual zombie movement at a curb, sending it into the
		 * fallback/detour loop. */
		vec3_t candidate_origin;
		if (survival_route && !Bot_WaypointSurvivalNodeOrigin(candidate, mins, maxs, ignore, candidate_origin))
			return 0;
		if (!survival_route)
			VectorCopy(g_wps.wp[candidate].origin, candidate_origin);
		if (Bot_WaypointHullClear(from, candidate_origin, mins, maxs,
		                         ignore, 32.0f)) {
			VectorCopy(candidate_origin, out);
			if (next)
				*next = candidate;
			return 1;
		}
		trace_t hull = gi.trace(from, mins, maxs, g_wps.wp[candidate].origin, ignore, BOT_TRACE_MASK);
		if (!hull.startsolid && hull.fraction > fallback_fraction) {
			fallback = candidate;
			fallback_fraction = hull.fraction;
		}
		if (local_avoid_count >= (int)(sizeof(local_avoid) / sizeof(local_avoid[0])))
			break;
		local_avoid[local_avoid_count++] = candidate;
	}
	if (!survival_route && fallback && fallback_fraction >= 0.95f) {
		VectorCopy(g_wps.wp[fallback].origin, out);
		if (next)
			*next = fallback;
		return 1;
	}
	/* Survival must never use the legacy point/path recovery below.  Those
	 * helpers can prove a point route while missing a monster-sized corner;
	 * returning their nearest bridge creates a safe-looking but cyclic wall
	 * approach.  A failed hull-aware BFS is a navigation failure, not a
	 * license to invent a direct goal. */
	if (survival_route)
		return 0;
	/* Last-resort Survival bridge: authored links are point-trace data and
	 * can leave a surface gap for a monster hull.  Add only one local
	 * hull-safe hop, rather than rebuilding an all-to-all graph every frame. */
	int bridge = 0;
	float bridge_distance = 0.0f;
	for (int i = 1; i <= g_wps.count; i++) {
		if (i == current || i == avoid || i == avoid2 || g_wps.wp[i].spawn)
			continue;
		if (fabsf(g_wps.wp[i].origin[2] - from[2]) > 96.0f)
			continue;
		float hop = Dist2(from, g_wps.wp[i].origin);
		if (hop > 512.0f * 512.0f || hop < 24.0f * 24.0f)
			continue;
		float distance = Dist2(g_wps.wp[i].origin, g_wps.wp[dest].origin);
		std::vector<BotRouteStep> continuation;
		if (!BotWp_Route(i, dest, continuation) || continuation.empty() || continuation.back().node != dest ||
		    !Bot_WaypointHullClear(from, g_wps.wp[i].origin, mins, maxs, ignore, 32.0f))
			continue;
		if (!bridge || distance < bridge_distance) {
			bridge = i;
			bridge_distance = distance;
		}
	}
	if (bridge) {
		VectorCopy(g_wps.wp[bridge].origin, out);
		if (next)
			*next = bridge;
		return 1;
	}
	/* The graph route may start from a waypoint that is valid for a point
	 * trace but not for this monster hull.  Recover from that corner by
	 * selecting another directly hull-reachable waypoint which still has a
	 * graph route to the destination. */
	int escape_node = 0;
	float escape_distance = 0.0f;
	for (int i = 1; i <= g_wps.count; i++) {
		if (i == current || i == avoid || i == avoid2 || g_wps.wp[i].spawn ||
		    !RoutablePath(g_wps.wp[i].path))
			continue;
		if (!Bot_WaypointHullClear(from, g_wps.wp[i].origin, mins, maxs, ignore, 32.0f))
			continue;
		std::vector<BotRouteStep> probe;
		if (g_wps.wp[i].path != g_wps.wp[dest].path && !BotWp_Route(i, dest, probe))
			continue;
		float distance = Dist2(g_wps.wp[i].origin, g_wps.wp[dest].origin);
		if (!escape_node || distance < escape_distance) {
			escape_node = i;
			escape_distance = distance;
		}
	}
	if (escape_node) {
		VectorCopy(g_wps.wp[escape_node].origin, out);
		if (next)
			*next = escape_node;
		return 1;
	}
	int path = g_wps.wp[current].path;
	if (path >= 0 && path == g_wps.wp[dest].path) {
		int direction = dest > current ? 1 : dest < current ? -1 : 0;
		int candidate = 0;
		for (int probe = current + direction; direction && probe >= 1 && probe <= g_wps.count; probe += direction) {
			if (probe != avoid && probe != avoid2 && g_wps.wp[probe].path == path && BotWp_Links(current, probe)) {
				candidate = probe;
				break;
			}
			if (g_wps.wp[probe].path != path)
				break;
		}
		if (candidate) {
			trace_t hull = gi.trace(from, mins, maxs, g_wps.wp[candidate].origin, ignore, BOT_TRACE_MASK);
			if (!hull.startsolid && hull.fraction >= 0.95f) {
				VectorCopy(g_wps.wp[candidate].origin, out);
				if (next)
					*next = candidate;
				return 1;
			}
		}
		int alternate = 0;
		int escape = 0;
		float best = Dist2(g_wps.wp[current].origin, g_wps.wp[dest].origin);
		float escape_fraction = 0.05f;
		for (int link = 0; link < g_wps.wp[current].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[current].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || neighbour == current || neighbour == avoid || neighbour == avoid2 ||
			    g_wps.wp[neighbour].spawn || g_wps.wp[neighbour].path != path)
				continue;
			trace_t hull = gi.trace(from, mins, maxs, g_wps.wp[neighbour].origin, ignore, BOT_TRACE_MASK);
			if (hull.startsolid || hull.fraction < 0.95f)
				continue;
			float distance = Dist2(g_wps.wp[neighbour].origin, g_wps.wp[dest].origin);
			if (hull.fraction > escape_fraction) {
				escape = neighbour;
				escape_fraction = hull.fraction;
			}
			if (distance < best) {
				alternate = neighbour;
				best = distance;
			}
		}
		if (!alternate)
			alternate = escape;
		if (!alternate)
			return 0;
		VectorCopy(g_wps.wp[alternate].origin, out);
		if (next)
			*next = alternate;
		return 1;
	}
	if (path >= 0 && g_wps.wp[dest].path < 0) {
		int candidate = 0;
		float best = 0.0f;
		for (int link = 0; link < g_wps.wp[current].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[current].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || neighbour == avoid || neighbour == avoid2 || g_wps.wp[neighbour].spawn)
				continue;
			float distance = Dist2(g_wps.wp[neighbour].origin, g_wps.wp[dest].origin);
			if (!candidate || distance < best) {
				candidate = neighbour;
				best = distance;
			}
		}
		if (candidate) {
			VectorCopy(g_wps.wp[candidate].origin, out);
			if (next)
				*next = candidate;
			return 1;
		}
		return 0;
	}
	if (path >= 0 && g_wps.wp[dest].path != path) {
		int candidate = 0;
		int fallback = 0;
		int graph_fallback = 0;
		int escape = 0;
		float current_distance = Dist2(g_wps.wp[current].origin, g_wps.wp[dest].origin);
		float best = current_distance;
		float graph_best = current_distance;
		float fallback_fraction = 0.05f;
		float escape_fraction = 0.05f;
		for (int link = 0; link < g_wps.wp[current].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[current].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || neighbour == avoid || neighbour == avoid2 || g_wps.wp[neighbour].spawn)
				continue;
			float distance = Dist2(g_wps.wp[neighbour].origin, g_wps.wp[dest].origin);
			if (distance < graph_best) {
				graph_fallback = neighbour;
				graph_best = distance;
			}
			trace_t hull = gi.trace(from, mins, maxs, g_wps.wp[neighbour].origin, ignore, BOT_TRACE_MASK);
			if (hull.startsolid || hull.fraction < 0.95f)
				continue;
			if (hull.fraction > escape_fraction) {
				escape = neighbour;
				escape_fraction = hull.fraction;
			}
			if (hull.fraction < 0.95f) {
				if (!fallback || hull.fraction > fallback_fraction) {
					fallback = neighbour;
					fallback_fraction = hull.fraction;
				}
				continue;
			}
			if (distance < best) {
				candidate = neighbour;
				best = distance;
			}
		}
		if (!candidate)
			candidate = fallback;
		if (!candidate)
			candidate = escape;
		if (!candidate)
			candidate = graph_fallback;
		if (candidate) {
			if (g_wps.wp[candidate].path == path) {
				int direction = candidate > current ? 1 : -1;
				for (int probe = current + direction; probe >= 1 && probe <= g_wps.count; probe += direction) {
					if (probe != avoid && probe != avoid2 && g_wps.wp[probe].path == path && BotWp_Links(current, probe)) {
						candidate = probe;
						break;
					}
					if (g_wps.wp[probe].path != path)
						break;
				}
			}
			VectorCopy(g_wps.wp[candidate].origin, out);
			if (next)
				*next = candidate;
			return 1;
		}
	}
	std::vector<BotRouteStep> route;
	if (!BotWp_Route(current, dest, route))
		return 0;
	for (const BotRouteStep &step : route) {
		if (step.node == current)
			continue;
		if (step.node < 1 || step.node > g_wps.count || step.node == avoid || step.node == avoid2 || Bot_WaypointIsSpawn(step.node))
			return 0;
		VectorCopy(g_wps.wp[step.node].origin, out);
		if (next)
			*next = step.node;
		return 1;
	}
	return 0;
}

int Bot_WaypointNextRouteNodeHullAvoid2(int current, int dest, int avoid, int avoid2,
                                   const vec3_t from, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out, int *next)
{
	const int avoid_list[2] = {avoid, avoid2};
	return Bot_WaypointNextRouteNodeHullAvoidList(current, dest, avoid_list, 2,
	                                            from, mins, maxs, ignore, out, next);
}

int Bot_WaypointNextRouteNodeHullAvoid(int current, int dest, int avoid, const vec3_t from,
	                                   const vec3_t mins, const vec3_t maxs, edict_t *ignore,
	                                   vec3_t out, int *next)
{
	return Bot_WaypointNextRouteNodeHullAvoid2(current, dest, avoid, 0, from, mins, maxs, ignore, out, next);
}

int Bot_WaypointNextRouteNodeHull(int current, int dest, const vec3_t from, const vec3_t mins,
	                              const vec3_t maxs, edict_t *ignore, vec3_t out, int *next)
{
	return Bot_WaypointNextRouteNodeHullAvoid2(current, dest, 0, 0, from, mins, maxs, ignore, out, next);
}

int Bot_WaypointNextRouteNode(int current, int dest, vec3_t out, int *next)
{
	return Bot_WaypointNextRouteNodeHull(current, dest, g_wps.wp[current].origin,
	                                    vec3_origin, vec3_origin, nullptr, out, next);
}

int Bot_WaypointNextTeamRoute(const vec3_t from, int team, vec3_t out, int *start, int *dest, int *next)
{
	if (team < 1 || team > 2)
		return 0;
	if (!g_wps.initialised) {
		if (!g_bot_active)
			Bot_WorldSpawn();
		if (!g_wps.initialised)
			BotWp_Init();
	}

	/* Survival's player base is the red CTF anchor; the blue-side flag is the
	 * zombie spawn/outer staging area and may be behind a permanently closed
	 * gate.  Keep this target aligned with GM_SurvivalPlayerBase(). */
	int target = GM_Mode() == GM_SURVIVAL
	                 ? BotWp_SurvivalTarget(from)
	                 : (team == 2 && g_wps.red_base ? g_wps.red_base : Bot_WaypointTeamSpawn(team, 0));
	if (target > 0 && target <= g_wps.count && !RoutablePath(g_wps.wp[target].path)) {
		const float *target_origin = g_wps.wp[target].origin;
		int nearest = 0;
		float nearest_distance = 512.0f * 512.0f;
		for (int i = 1; i <= g_wps.count; i++) {
			if (!RoutablePath(g_wps.wp[i].path))
				continue;
			float distance = Dist2(target_origin, g_wps.wp[i].origin);
			if (distance < nearest_distance) {
				nearest = i;
				nearest_distance = distance;
			}
		}
		target = nearest;
	}
	int source = 0;
	int spawn_team = team == 2 ? 1 : team;
	float spawn_distance = 512.0f * 512.0f;
	for (const BotSpawnRef &r : g_wps.spawns) {
		if (r.cls != spawn_team || r.wp < 1 || r.wp > g_wps.count)
			continue;
		float distance = Dist2(from, g_wps.wp[r.wp].origin);
		if (distance < spawn_distance) {
			source = r.wp;
			spawn_distance = distance;
		}
	}
	if (GM_Mode() == GM_SURVIVAL) {
		/* The physical team spawn is only the initial staging anchor.  Once
		 * the zombie has been placed on a validated WRS node, re-anchoring to
		 * that spawn would send it back across the first edge (162 -> 17 on
		 * nycctf1) and can drop it from the floor. */
		int graph_source = 0;
		float graph_distance = 128.0f * 128.0f;
		for (int i = 1; i <= g_wps.count; i++) {
			if (g_wps.wp[i].spawn || !RoutablePath(g_wps.wp[i].path))
				continue;
			float distance = Dist2(from, g_wps.wp[i].origin);
			if (distance >= graph_distance)
				continue;
			std::vector<BotRouteStep> continuation;
			if (!BotWp_Route(i, target, continuation) ||
			    (g_wps.wp[i].path != g_wps.wp[target].path &&
			     (continuation.empty() || continuation.back().node != target)))
				continue;
			graph_source = i;
			graph_distance = distance;
		}
		if (graph_source)
			source = graph_source;
	}
	/* A team spawn is a physical anchor, not a movement goal. Its path bucket
	 * may be non-routable, but returning source as next creates a self-loop and
	 * makes the caller drop the route at the same corner forever. Let the
	 * connected-route recovery below choose a real graph node instead. */
	float best_distance = 512.0f * 512.0f;
	for (int i = 1; !source && i <= g_wps.count; i++) {
		bool distant_spawn = false;
		for (const BotSpawnRef &r : g_wps.spawns)
			if (r.wp == i && Dist2(from, g_wps.wp[i].origin) > 96.0f * 96.0f) {
				distant_spawn = true;
				break;
			}
		if (!RoutablePath(g_wps.wp[i].path) || distant_spawn)
			continue;
		float distance = Dist2(from, g_wps.wp[i].origin);
		if (distance < best_distance) {
			source = i;
			best_distance = distance;
		}
	}
	if (!target || !source) {
		return 0;
	}
	if (Dist2(from, g_wps.wp[source].origin) > 96.0f * 96.0f) {
		VectorCopy(g_wps.wp[source].origin, out);
		if (start)
			*start = source;
		if (dest)
			*dest = target;
		if (next)
			*next = source;
		return 1;
	}
	if (GM_Mode() == GM_SURVIVAL && !RoutablePath(g_wps.wp[source].path)) {
		/* A physical spawn is an anchor, not a movement command.  Leave it
		 * through an authored exit whose graph continuation reaches the base;
		 * returning source here creates the permanent spawn self-loop seen in
		 * the survival runtime trace. */
		int exit_node = 0;
		int exit_steps = 0;
		for (int link = 0; link < g_wps.wp[source].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[source].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || neighbour == source ||
			    g_wps.wp[neighbour].spawn)
				continue;
			std::vector<BotRouteStep> continuation;
			if (!BotWp_Route(neighbour, target, continuation) || continuation.empty() ||
			    continuation.back().node != target ||
			    !Bot_WaypointHullClear(from, g_wps.wp[neighbour].origin,
			                           vec3_origin, vec3_origin, nullptr, 32.0f))
				continue;
			int steps = (int)continuation.size();
			if (!exit_node || steps < exit_steps) {
				exit_node = neighbour;
				exit_steps = steps;
			}
		}
		if (!exit_node)
			return 0;
		VectorCopy(g_wps.wp[exit_node].origin, out);
		if (start)
			*start = source;
		if (dest)
			*dest = target;
		if (next)
			*next = exit_node;
		return 1;
	}
	std::vector<BotRouteStep> route;
	if (!BotWp_Route(source, target, route) || route.empty() || route.back().node != target) {
		/* The flag waypoint can be a valid anchor without belonging to the
		 * authored WRS graph.  Find the closest graph node in the base area
		 * that is actually connected from this spawn, then keep routing toward
		 * that node instead of returning the spawn as a self-loop. */
		int original_target = target;
		int reachable_target = 0;
		float reachable_distance = 768.0f * 768.0f;
		for (int i = 1; i <= g_wps.count; i++) {
			if (i == source || g_wps.wp[i].spawn || !RoutablePath(g_wps.wp[i].path))
				continue;
			float distance = Dist2(g_wps.wp[i].origin, g_wps.wp[original_target].origin);
			if (distance > reachable_distance)
				continue;
			std::vector<BotRouteStep> candidate_route;
			if (!BotWp_Route(source, i, candidate_route) || candidate_route.empty())
				continue;
			reachable_target = i;
			reachable_distance = distance;
		}
		if (reachable_target) {
			target = reachable_target;
			route.clear();
			BotWp_Route(source, target, route);
		}
		bool found = false;
		float source_target_distance = Dist2(g_wps.wp[source].origin, g_wps.wp[target].origin);
		for (int i = 1; i <= g_wps.count; i++) {
			bool distant_spawn = false;
			for (const BotSpawnRef &r : g_wps.spawns)
				if (r.wp == i && Dist2(from, g_wps.wp[i].origin) > 96.0f * 96.0f) {
					distant_spawn = true;
					break;
				}
			if (i == source || !RoutablePath(g_wps.wp[i].path) || distant_spawn ||
			    Dist2(g_wps.wp[i].origin, g_wps.wp[target].origin) > source_target_distance ||
			    Dist2(from, g_wps.wp[i].origin) > 512.0f * 512.0f)
				continue;
			if (BotWp_Route(i, target, route)) {
				source = i;
				found = true;
				break;
			}
		}
		if (!found) {
			return 0;
		}
	}
	int step = 0;
	for (const BotRouteStep &s : route)
		if (s.node != source) {
			step = s.node;
			break;
		}
	if (!step)
		return 0;
	int move_node = step;
	int path = g_wps.wp[source].path;
	if (path >= 0 && g_wps.wp[step].path == path) {
		int direction = step > source ? 1 : -1;
		int neighbour = source + direction;
		if (neighbour >= 1 && neighbour <= g_wps.count && g_wps.wp[neighbour].path == path &&
		    BotWp_Links(source, neighbour))
			move_node = neighbour;
	}
	if (move_node == source)
		return 0;
	VectorCopy(g_wps.wp[move_node].origin, out);
	if (start)
		*start = source;
	if (dest)
		*dest = target;
	if (next)
		*next = move_node;
	return 1;
}

int Bot_WaypointSurvivalBaseNode(const vec3_t from)
{
	if (GM_Mode() != GM_SURVIVAL || !g_wps.initialised)
		return 0;
	return BotWp_SurvivalTarget(from);
}

int Bot_WaypointSurvivalSpawn(const vec3_t from, const vec3_t mins, const vec3_t maxs,
                              edict_t *ignore, vec3_t out, int *node)
{
	if (!out || GM_Mode() != GM_SURVIVAL || !g_wps.initialised)
		return 0;
	int target = BotWp_SurvivalTarget(from);
	if (!target) {
		if (gix.cvar_value("bot_wp_info") != 0.0f)
			gi.dprintf("Zombie Survive: WRS spawn search has no base route, nodes %d\n", g_wps.count);
		return 0;
	}
	if (gix.cvar_value("bot_wp_info") != 0.0f)
		gi.dprintf("Zombie Survive: WRS spawn input from %s nodes %d target %d\n",
		           vtos(from), g_wps.count, target);
	int best = 0;
	float best_distance = 0.0f;
	int range_rejected = 0, route_rejected = 0, floor_rejected = 0, occupied_rejected = 0;
	int candidate_count = 0;
	for (int i = 1; i <= g_wps.count; i++) {
		if (g_wps.wp[i].spawn || i == g_wps.red_base)
			continue;
		float distance = Dist2(from, g_wps.wp[i].origin);
		if (distance < 128.0f * 128.0f || distance > 768.0f * 768.0f) {
			range_rejected++;
			continue;
		}
		if (best && distance >= best_distance)
			continue;
		std::vector<BotRouteStep> continuation;
		if (!BotWp_Route(i, target, continuation) || continuation.empty() ||
		    continuation.back().node != target) {
			route_rejected++;
			continue;
		}
		vec3_t candidate;
		if (!Bot_WaypointSurvivalNodeOrigin(i, mins, maxs, ignore, candidate)) {
			floor_rejected++;
			continue;
		}
		candidate_count++;
		/* Bot_WaypointSurvivalNodeOrigin already validates the standing hull. */
		/* Do not spawn on a graph node whose first authored edge cannot carry
		 * this hull.  The graph route can be valid for a point while the actual
		 * zombie immediately wedges into a corner; use the same step-aware BFS
		 * as the think path before accepting the spawn. */
		vec3_t first_goal;
		int first_next = 0;
		bool first_ok = Bot_WaypointNextRouteNodeHullAvoid2(i, target, 0, 0,
		                                                   candidate, mins, maxs, ignore,
		                                                   first_goal, &first_next);
		if (gix.cvar_value("bot_wp_info") >= 2.0f)
			gi.dprintf("Zombie Survive: WRS spawn candidate %d at %s first %d next %d\n",
			           i, vtos(candidate), first_ok ? 1 : 0, first_next);
		if (!first_ok ||
		    first_next <= 0 || first_next == i) {
			route_rejected++;
			continue;
		}
		best = i;
		best_distance = distance;
		VectorCopy(candidate, out);
	}
	if (!best) {
		if (gix.cvar_value("bot_wp_info") != 0.0f)
			gi.dprintf("Zombie Survive: WRS spawn search failed from %s nodes %d red %d range %d route %d floor %d occupied %d candidates %d\n",
			           vtos(from), g_wps.count, g_wps.red_base, range_rejected, route_rejected,
			           floor_rejected, occupied_rejected, candidate_count);
		return 0;
	}
	if (node)
		*node = best;
	return 1;
}

int Bot_WaypointSurvivalPath(const vec3_t from, int dest, const vec3_t mins,
                             const vec3_t maxs, edict_t *ignore, int *nodes, int max_nodes,
                             const int *avoid, int avoid_count)
{
	if (!nodes || max_nodes < 2 || !g_wps.initialised || dest < 1 || dest > g_wps.count)
		return 0;
	auto avoided = [avoid, avoid_count, dest](int node) {
		if (node == dest)
			return false;
		for (int i = 0; avoid && i < avoid_count; i++)
			if (avoid[i] == node)
				return true;
		return false;
	};
	/* Anchor: the nearest non-spawn node whose standing hull is valid and that
	 * this hull can reach from the current position. */
	int start = 0;
	float best_distance = 512.0f * 512.0f;
	for (int i = 1; i <= g_wps.count; i++) {
		if (g_wps.wp[i].spawn || avoided(i))
			continue;
		float distance = Dist2(from, g_wps.wp[i].origin);
		if (distance > best_distance)
			continue;
		vec3_t candidate;
		if (!Bot_WaypointSurvivalNodeOrigin(i, mins, maxs, ignore, candidate))
			continue;
		if (!Bot_WaypointHullClear(from, candidate, mins, maxs, ignore, 32.0f))
			continue;
		start = i;
		best_distance = distance;
	}
	if (!start)
		return 0;
	/* BFS over graph links; an edge is usable only when this hull clears it,
	 * so the returned path never runs into a wall this body cannot pass. */
	std::vector<int> previous(g_wps.count + 1, 0), queue;
	queue.reserve(g_wps.count);
	queue.push_back(start);
	previous[start] = start;
	for (size_t head = 0; head < queue.size(); head++) {
		int node = queue[head];
		if (node == dest)
			break;
		for (int link = 0; link < g_wps.wp[node].nlinks; link++) {
			int neighbour = BotWp_LinkTarget(g_wps.wp[node].link[link]);
			if (neighbour < 1 || neighbour > g_wps.count || previous[neighbour] || avoided(neighbour))
				continue;
			vec3_t edge_from, edge_to;
			if (!Bot_WaypointSurvivalNodeOrigin(node, mins, maxs, ignore, edge_from) ||
			    !Bot_WaypointSurvivalNodeOrigin(neighbour, mins, maxs, ignore, edge_to))
				continue;
			if (!Bot_WaypointHullClear(edge_from, edge_to, mins, maxs, ignore, 32.0f))
				continue;
			previous[neighbour] = node;
			queue.push_back(neighbour);
		}
	}
	if (!previous[dest])
		return 0;
	int chain[BOT_WP_MAX];
	int count = 0;
	for (int node = dest; node != start && count < BOT_WP_MAX; node = previous[node])
		chain[count++] = node;
	chain[count++] = start;
	if (count > max_nodes)
		return 0;
	for (int i = 0; i < count; i++)
		nodes[i] = chain[count - 1 - i];
	return count;
}

//==========================================================================================
// writing (14.10)

bool BotWp_Write(const char *name)
{
	if (!name && !g_wps.editmode && g_wps.written)
		return true;
	BotWp_AutoLinks();
	char base[MAX_QPATH];
	if (name && name[0])
		BotStrCpy(base, name, sizeof(base));
	else
		BotMapBase(base, sizeof(base));
	char path[MAX_OSPATH];
	Com_sprintf(path, sizeof(path), "%s/bot/wpfiles/%s.wrs", gix.FS_Gamedir(), base);
	gix.FS_CreatePath(path);
	FILE *f = fopen(path, "wt");
	if (!f) {
		BotConsoleId(BOTMSG(BM_CANTCREATE), path);
		return false;
	}
	fprintf(f, "Version 5\n");
	static const char *sect[3] = {"dm", "team1", "team2"};
	for (int cls = 0; cls < 3; cls++) {
		fprintf(f, "begin %s\n", sect[cls]);
		for (auto &r : g_wps.spawns)
			if (r.cls == cls)
				fprintf(f, "%d %d\n", r.ordinal, r.wp);
		fprintf(f, "end %s\n", sect[cls]);
	}
	for (int i = 1; i <= g_wps.count; i++) {
		const BotWaypoint &w = g_wps.wp[i];
		char org[64], tag[24], links[256];
		Com_sprintf(org, sizeof(org), "(%d %d %d)", (int)w.origin[0], (int)w.origin[1], (int)w.origin[2]);
		if (w.tag)
			Com_sprintf(tag, sizeof(tag), " c%d ", w.tag);
		else
			BotStrCpy(tag, " ", sizeof(tag));
		float nd = i < g_wps.count ? Dist2(w.origin, g_wps.wp[i + 1].origin) : 0.0f;
		links[0] = 0;
		for (int l = 0; l < w.nlinks && l < BOT_LINKS; l++) {
			char one[32];
			Com_sprintf(one, sizeof(one), " %d %9.1f", w.link[l], w.cost[l]);
			BotStrCat(links, one, sizeof(links));
		}
		fprintf(f, "%d %d %s%s%9.1f %s\n", i, w.kind, org, tag, nd, links);
	}
	fclose(f);
	g_wps.written = true;
	BotConsoleId(BOTMSG(BM_WRITTEN), name && name[0] ? "backup file" : path);
	BotWp_TagItems();
	return true;
}

//==========================================================================================
// editing (14.11)

static void RenumberAfterInsert(int at)
{
	for (int i = 1; i <= g_wps.count; i++)
		if (g_wps.wp[i].tag >= at)
			g_wps.wp[i].tag++;
}

static bool PlaceWaypoint(edict_t *ent, int kind, int at)
{
	if (!g_wps.editmode)
		return false;
	if (g_wps.count >= BOT_WP_MAX) {
		BotConsoleId(BOTMSG(BM_LIMIT), BOT_WP_MAX);
		gi.cvar_set("bot_wp_info", "0");
		return false;
	}
	BotWaypoint w;
	memset(&w, 0, sizeof(w));
	VectorCopy(ent->s.origin, w.origin);
	w.kind = kind;
	w.path = -1;
	if (at > 0 && at < g_wps.count) {
		RenumberAfterInsert(at);
		memmove(&g_wps.wp[at + 1], &g_wps.wp[at], sizeof(BotWaypoint) * (g_wps.count - at + 1));
		g_wps.wp[at] = w;
		g_wps.count++;
		g_wps.edit_cursor = at;
		BotWp_AutoLinks();
	} else {
		g_wps.wp[++g_wps.count] = w;
		g_wps.edit_cursor = g_wps.count;
	}
	return true;
}

static void RemoveWaypoint(int at)
{
	if (at < 1 || at > g_wps.count)
		return;
	int partner = g_wps.wp[at].tag;
	if (partner >= 1 && partner <= g_wps.count && g_wps.wp[partner].tag == at)
		g_wps.wp[partner].tag = 0;
	memmove(&g_wps.wp[at], &g_wps.wp[at + 1], sizeof(BotWaypoint) * (g_wps.count - at));
	g_wps.count--;
	for (int i = 1; i <= g_wps.count; i++)
		if (g_wps.wp[i].tag > at)
			g_wps.wp[i].tag--;
	if (g_wps.edit_cursor > g_wps.count)
		g_wps.edit_cursor = g_wps.count;
	BotWp_AutoLinks();
}

static int EditCursor(void)
{
	if (bot_wp_info && bot_wp_info->value != 0 && g_edicts[1].inuse)
		return BotWp_Nearest(g_edicts[1].s.origin, 1e9f, false, NULL, false);
	return g_wps.edit_cursor;
}

static const char *KindName(int k)
{
	switch (k) {
	case WPK_STANDARD: return "standard";
	case WPK_CROUCH: return "crouch";
	case WPK_JUMP: return "jump";
	case WPK_CONTROL: return "control";
	case WPK_ELEVATOR: return "elevator";
	case WPK_VISIBLE: return "force visible"; /* UNVERIFIED names for 9, 10, 11 */
	case WPK_LADDER_BOTTOM: return "bottom of ladder";
	case WPK_LADDER_TOP: return "top of ladder";
	}
	return "standard";
}

/* SPEC-AMEND-006 F5.1: every ordered pair of different records of a path with equal own-side waypoints reports that
 * waypoint, unless its id was reported earlier in this run (the list is shared by all paths) */
void BotWp_VerifyPaths(void)
{
	std::vector<int> reported;
	for (int p = 0; p < g_wps.npaths; p++) {
		const std::vector<BotJuncture> &v = g_wps.pj[p];
		for (size_t i = 0; i < v.size(); i++)
			for (size_t k = 0; k < v.size(); k++) {
				if (i == k || v[i].node != v[k].node)
					continue;
				bool seen = false;
				for (int r : reported)
					if (r == v[i].node)
						seen = true;
				if (seen)
					continue;
				gi.dprintf("ERROR! Path %d has two junctures coming off of waypoint %d. That's bad.\n", p + 1, v[i].node);
				reported.push_back(v[i].node);
			}
	}
	int n = (int)reported.size();
	gi.dprintf("Paths verified. %d error%sreported.\n", n, n == 1 ? " " : "s ");
}

int BotWp_EditorCommand(edict_t *ent, const char *cmd)
{
	int argc = gi.argc();
	int n = argc > 1 ? atoi(gi.argv(1)) : 0;
	if (!Q_stricmp(cmd, "makewp")) {
		PlaceWaypoint(ent, (ent->client && (ent->client->ps.pmove.pm_flags & PMF_DUCKED)) ? WPK_CROUCH : WPK_STANDARD,
		              n);
	} else if (!Q_stricmp(cmd, "makewpj"))
		PlaceWaypoint(ent, WPK_JUMP, 0);
	else if (!Q_stricmp(cmd, "makewp_nv"))
		PlaceWaypoint(ent, WPK_VISIBLE, 0);
	else if (!Q_stricmp(cmd, "makewp_el"))
		PlaceWaypoint(ent, WPK_ELEVATOR, n);
	else if (!Q_stricmp(cmd, "remwp"))
		RemoveWaypoint(EditCursor());
	else if (!Q_stricmp(cmd, "teletowp")) {
		if (g_wps.count >= 1 && bot_waypoints->value != 0) {
			int w = (n <= 0 || n > g_wps.count) ? g_wps.count : n;
			gi.unlinkentity(ent);
			VectorCopy(g_wps.wp[w].origin, ent->s.origin);
			if (ent->client)
				for (int i = 0; i < 3; i++)
					ent->client->ps.pmove.origin[i] = (short)(ent->s.origin[i] * 8);
			gi.linkentity(ent);
		}
	} else if (!Q_stricmp(cmd, "writewpfile"))
		BotWp_Write(argc > 1 ? gi.argv(1) : NULL);
	else if (!Q_stricmp(cmd, "bot_wp_connect")) {
		int a = n, b = argc > 2 ? atoi(gi.argv(2)) : 0;
		if (a >= 1 && a <= g_wps.count) {
			if (b >= 1 && b <= g_wps.count) {
				if (!g_wps.wp[a].tag && !g_wps.wp[b].tag) {
					g_wps.wp[a].tag = b;
					g_wps.wp[b].tag = a;
				}
			} else {
				int p = g_wps.wp[a].tag;
				if (p >= 1 && p <= g_wps.count)
					g_wps.wp[p].tag = 0;
				g_wps.wp[a].tag = 0;
			}
		}
	} else if (!Q_stricmp(cmd, "bot_wp_drawonly")) {
		const char *s = argc > 1 ? gi.argv(1) : "0";
		g_wps.draw_from = atoi(s);
		const char *dot = strchr(s, '.');
		g_wps.draw_to = dot ? atoi(dot + 1) : 0;
		if (!dot)
			g_wps.draw_from = 0;
	} else if (!Q_stricmp(cmd, "bot_wp_verifypaths"))
		BotWp_VerifyPaths();
	else if (!Q_stricmp(cmd, "bot_wp_whichpath")) {
		/* SPEC-AMEND-006 F5.2: no argument, a non-number or 0: nothing */
		if (n == 0)
			;
		else if (n >= 1 && n <= g_wps.count && g_wps.wp[n].path >= 0)
			gi.dprintf("Node %d is in path %d\n", n, g_wps.wp[n].path + 1);
		else
			gi.dprintf("Node %d is not in a path (probably doesn't exist)\n", n);
	} else if (!Q_stricmp(cmd, "bot_wp_pathinfo")) {
		/* SPEC-AMEND-006 F5.2: nothing for 0 / no argument. Valid numbers: 1 ... number of paths (black box, F5: on
		 * jpndm2, 15 paths, `bot_wp_pathinfo 15` lists path 15; F5.2's "paths - 1" counts an extra slot). An invalid
		 * number prints an unrelated large number in 1.07f; OpenMerc prints the number given. */
		if (n == 0)
			;
		else if (n >= 1 && n <= g_wps.npaths) {
			gi.dprintf("PATH %d: start node = %d, end node = %d\n", n, g_wps.paths[n - 1].start, g_wps.paths[n - 1].end);
			gi.dprintf("---- %d Junctures ----\n", (int)g_wps.pj[n - 1].size());
			for (auto &j : g_wps.pj[n - 1])
				gi.dprintf("...with path %d between nodes %d and %d\n", j.opath + 1, j.node, j.onode);
		} else
			gi.dprintf("%d is not a valid path.\n", n);
	} else if (!Q_stricmp(cmd, "bot_wp_botroute")) {
		Bot *best = NULL;
		float bd = 0;
		for (int i = 1; i <= game.maxclients; i++) {
			Bot *b = &g_bots[i];
			if (!b->inuse || !g_edicts[i].inuse)
				continue;
			float d = Dist2(g_edicts[i].s.origin, g_edicts[1].s.origin);
			if (!best || d < bd) {
				best = b;
				bd = d;
			}
		}
		if (best) {
			/* SPEC-AMEND-006 F5.4: header `BOT: <name> near node <last waypoint>, path <its path>  DESTINATION: <dest>
			 * <origin>` (dest `node <id>` or `NONE`, origin empty without a destination); then the bot's STORED
			 * route: its current step as step 0, then every stored step from the first. OpenMerc stores the route as
			 * juncture sides (one per side, two for a crossing), 1.07f as juncture records (one line per record, the
			 * side on the current path), so a crossing lists both sides here; no route: only the header. The
			 * "Man, I don't know. Try again." line of 1.07f (a stored route whose records do not chain) cannot occur
			 * with side lists. */
			int near = best->last_wp;
			int path = near >= 1 && near <= g_wps.count ? g_wps.wp[near].path + 1 : 0;
			char d1[64] = "", d2[32] = "NONE";
			if (best->dest_wp) {
				BotStrCpy(d1, vtos(g_wps.wp[best->dest_wp].origin), sizeof(d1));
				Com_sprintf(d2, sizeof(d2), "node %d", best->dest_wp);
			}
			gi.dprintf("BOT: %s near node %d, path %d  DESTINATION: %s %s\n", best->userinfo[0] ?
			           Info_ValueForKey(best->userinfo, "name") : "", near, path, d2, d1);
			const BotRouteCache &rc = best->route;
			if (best->dest_wp && rc.dest == best->dest_wp && !rc.steps.empty()) {
				int k = 0;
				if (rc.pos >= 0 && rc.pos < (int)rc.steps.size())
					gi.dprintf("Step %d: node %d on path %d\n", k++, rc.steps[rc.pos].node, rc.steps[rc.pos].path + 1);
				else
					k = 1;
				for (size_t i = 0; i < rc.steps.size(); i++)
					gi.dprintf("Step %d: node %d on path %d\n", k++, rc.steps[i].node, rc.steps[i].path + 1);
			}
		}
	} else
		return 0;
	return 1;
}

//==========================================================================================
// drawing (14.11): SPEC-401 temp entities 64 (box), 27 (line), 47 (ring)

static void TeBox(const vec3_t c, float half, int r, int g, int b)
{
	vec3_t mn = {c[0] - half, c[1] - half, c[2] - half}, mx = {c[0] + half, c[1] + half, c[2] + half};
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(64);
	gi.WritePosition(mn);
	gi.WritePosition(mx);
	gi.WriteByte(r);
	gi.WriteByte(g);
	gi.WriteByte(b);
	gi.multicast(c, MULTICAST_PVS);
}

static void TeLine(const vec3_t a, const vec3_t b, unsigned rgba)
{
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(27);
	gi.WritePosition(a);
	gi.WritePosition(b);
	gi.WriteLong((int)rgba);
	gi.WriteLong(1);
	gi.multicast(a, MULTICAST_PVS);
}

void Bot_WaypointDebugLine(const vec3_t from, const vec3_t to, unsigned rgba, int duration)
{
	if (duration < 1)
		duration = 1;
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(27);
	gi.WritePosition(from);
	gi.WritePosition(to);
	gi.WriteLong((int)rgba);
	gi.WriteLong(duration);
	gi.multicast(from, MULTICAST_PVS);
}

static void TeRing(const vec3_t p)
{
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(47);
	gi.WritePosition(p);
	gi.WriteShort(16);
	gi.multicast(p, MULTICAST_PVS);
}

void BotWp_EditFrame(void)
{
	if (!g_wps.editmode || g_wps.count < 1)
		return;
	edict_t *viewer = g_edicts + 1;
	if (!viewer->inuse)
		return;
	int cursor = EditCursor();
	int drawn = 0, tries = 0;
	while (drawn < 2 && tries < g_wps.count) {
		tries++;
		g_wps.draw_rr = g_wps.draw_rr % g_wps.count + 1;
		int i = g_wps.draw_rr;
		if (g_wps.draw_from && (i < g_wps.draw_from || (g_wps.draw_to && i > g_wps.draw_to)))
			continue;
		const BotWaypoint &w = g_wps.wp[i];
		if (!BotWp_Visible(viewer->s.origin, w.origin, viewer))
			continue;
		drawn++;
		int r = 250, g = 0, b = 0;
		if (i == cursor)
			r = gix.irand(0, 250), g = gix.irand(0, 250), b = gix.irand(0, 250); /* multicoloured */
		else if (w.kind == WPK_CROUCH)
			r = 0, g = 250;
		else if (w.kind == WPK_JUMP)
			r = 0, b = 250;
		TeBox(w.origin, 10, r, g, b);
		if (i < g_wps.count && BotWp_Links(i, i + 1) && BotWp_Visible(w.origin, g_wps.wp[i + 1].origin, viewer)) {
			bool ladder = w.kind == WPK_LADDER_BOTTOM && g_wps.wp[i + 1].kind == WPK_LADDER_TOP;
			TeLine(w.origin, g_wps.wp[i + 1].origin, ladder ? 0xff00fafa : 0xff0000fa);
		}
		if (w.tag >= 1 && w.tag <= g_wps.count)
			TeLine(w.origin, g_wps.wp[w.tag].origin, 0xfffa0000);
		if (w.path >= 0)
			for (auto &j : g_wps.pj[w.path])
				if (j.node == i) {
					TeRing(w.origin);
					break;
				}
	}
	if (bot_wp_info && bot_wp_info->value != 0 && cursor >= 1) {
		const BotWaypoint &w = g_wps.wp[cursor];
		gi.centerprintf(viewer, "%s #%d of %d    type: %s    origin: %s", w.spawn ? "**SPAWNPOINT**\nnode" : "node",
		                cursor, g_wps.count, KindName(w.kind), vtos(w.origin));
	}
}
