// SPDX-License-Identifier: GPL-2.0-or-later
// Match-local Survival defences. A preview is never a solid or an inventory debit.
#include "gm_internal.h"

namespace {
// cl_sof / gl3_fort: wire 210, height 211..213, rattling 214, collapse
// 215..219, sand 220..224, private previews 230..233 (+4 when blocked).
constexpr int FX = 0x06000000, ROW = 16, LIMIT = 32;
struct Defence {
	edict_t *part[3]; // diagonals use three small hulls, not a large invisible square
	int hp[3], rows, wear, shake, fade, visitors;
	unsigned seen[MAX_CLIENTS + 1];
};
struct Contact {
	unsigned life;
	int nextHit, nextSwipe, blocked, delay;
	bool alive, slowed;
	vec3_t last;
};
Defence built[LIMIT];
Contact contact[MAX_CLIENTS + 1];
bool enabled, inventory;
int active, rattle;

bool Debug() { return gix.cvar_value("om_botdebug") >= 4; }
const char *Name(int kind) { return kind == FORT_WIRE ? "wire" : "bags"; }

Defence *Wall(edict_t *e)
{
	if (!e || !e->inuse || !e->classname || strcmp(e->classname, "om_bags")) return NULL;
	return &built[e->count];
}

void Height(Defence &d)
{
	for (edict_t *p : d.part) if (p) {
		p->maxs[2] = ROW * d.rows;
		p->health = d.hp[d.rows - 1];
		gi.linkentity(p);
	}
	d.part[0]->s.frame = 210 + d.rows;
}

void Crumble(Defence &d)
{
	d.fade = level.framenum + 5;
	for (edict_t *p : d.part) if (p) {
		p->solid = SOLID_NOT;
		p->takedamage = DAMAGE_NO;
		gi.linkentity(p);
	}
}

void Hit(edict_t *e, edict_t *, float, int, vec3_t)
{
	Defence &d = built[e->count];
	d.hp[d.rows - 1] = e->health;
	for (edict_t *part : d.part) if (part) part->health = e->health;
}

void LoseRow(edict_t *e, edict_t *, edict_t *, int, vec3_t)
{
	Defence &d = built[e->count];
	if (Debug()) gi.dprintf("FORT break t %.2f wall %d tier %d -> %d\n", level.time, e->count, d.rows, d.rows - 1);
	if (--d.rows) Height(d);
	else Crumble(d);
	d.shake = level.framenum + 5;
}

// Grid of ground samples under both long edges and the centre line.
bool Support(const vec3_t at, const vec3_t right, const vec3_t f, int depth)
{
	for (int y = -30; y <= 30; y += 10) for (int x = -depth; x <= depth; x += depth) {
		vec3_t top, bottom;
		VectorMA(at, y, right, top);
		VectorMA(top, x, f, top);
		top[2] += 2;
		VectorCopy(top, bottom);
		bottom[2] -= 4;
		trace_t foot = gi.trace(top, NULL, NULL, bottom, NULL, MASK_SOLID);
		if (foot.startsolid || foot.fraction >= 1 || foot.ent != world || foot.plane.normal[2] < .98f) return false;
	}
	return true;
}

struct Site {
	Defence *stack;
	int tier, parts;
	vec3_t center[3], extent;
	bool sector;
};

const char *Check(edict_t *p, edict_t *g, Site &s)
{
	bool bags = g->style == FORT_BAGS;
	vec3_t eye, aim, end, forward, right, yaw = {0, p->client->v_angle[YAW], 0};
	VectorCopy(p->s.origin, eye);
	eye[2] += p->viewheight;
	AngleVectors(yaw, forward, NULL, NULL);
	VectorMA(p->s.origin, 72, forward, end);
	end[2] += 8;
	g->s.angles[YAW] = anglemod(45 * floorf(yaw[YAW] / 45 + .5f) + g->ideal_yaw);
	VectorCopy(end, g->s.origin);
	g->s.origin[2] -= 32;
	s.tier = 1;
	if (bags) {
		vec3_t point;
		AngleVectors(p->client->v_angle, aim, NULL, NULL);
		VectorMA(eye, 112, aim, point);
		trace_t look = gi.trace(eye, NULL, NULL, point, p, MASK_SHOT);
		s.stack = Wall(look.ent);
	}
	if (!s.stack) {
		trace_t reach = gi.trace(eye, NULL, NULL, end, p, MASK_PLAYERSOLID);
		if (reach.startsolid || reach.fraction < 1) return "NO CLEAR PATH";
		vec3_t down;
		VectorCopy(end, down);
		down[2] -= 64;
		trace_t floor = gi.trace(end, NULL, NULL, down, p, MASK_PLAYERSOLID);
		if (floor.startsolid || floor.fraction >= 1 || floor.ent != world) return "NEED FLAT GROUND";
		VectorCopy(floor.endpos, g->s.origin);
		if (active >= LIMIT || globals.num_edicts + 4 >= globals.max_edicts) return "TEAM LIMIT";
	} else {
		edict_t *base = s.stack->part[0];
		VectorCopy(base->s.origin, g->s.origin);
		g->s.angles[YAW] = base->s.angles[YAW];
		s.tier = s.stack->rows + 1;
		if (s.tier > 3) return "MAX 3 TIERS";
	}
	AngleVectors(g->s.angles, forward, right, NULL);
	if (!Support(g->s.origin, right, forward, bags ? 10 : 18)) return "UNSUPPORTED EDGE";
	bool diagonal = fabsf(right[0]) > .1f && fabsf(right[1]) > .1f;
	s.parts = diagonal ? 3 : 1;
	int depth = bags ? 10 : 18;
	VectorSet(s.extent, diagonal ? depth : fabsf(right[0]) > .5f ? 30 : depth,
	          diagonal ? depth : fabsf(right[1]) > .5f ? 30 : depth, 0);
	for (int i = 0; i < s.parts; ++i) {
		int side = i == 0 ? 0 : i == 1 ? 20 : -20;
		VectorMA(g->s.origin, side, right, s.center[i]);
		vec3_t mins = {-s.extent[0], -s.extent[1], (float)((s.tier-1)*ROW) + .25f};
		vec3_t maxs = {s.extent[0], s.extent[1], (float)(s.tier*ROW)};
		trace_t fit = gi.trace(s.center[i], mins, maxs, s.center[i], NULL, MASK_PLAYERSOLID);
		if (fit.startsolid || fit.allsolid) return "OCCUPIED";
	}
	vec3_t base;
	if (GM_SurvivalBaseAnchor(base) && fabsf(base[0]-g->s.origin[0]) < 58 &&
	    fabsf(base[1]-g->s.origin[1]) < 58 && fabsf(base[2]-g->s.origin[2]) < 60) return "KEEP BASE CLEAR";
	for (int i = game.maxclients + 1; i < globals.num_edicts; ++i) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || !e->classname) continue;
		vec3_t delta;
		VectorSubtract(g->s.origin, e->s.origin, delta);
		if (!strncmp(e->classname, "info_player_", 12) && fabsf(delta[2]) < 70 &&
		    fabsf(DotProduct(delta, right)) < 54 && fabsf(DotProduct(delta, forward)) < 42) return "SPAWN AREA";
		if (bags && s.tier >= 2 && !strcmp(e->classname, "om_sentry") && e->takedamage &&
		    delta[2] <= 32 && delta[2]+s.tier*ROW >= 32 && VectorLength(delta) < 768) {
			vec3_t home = {0, e->ideal_yaw, 0}, gun;
			AngleVectors(home, gun, NULL, NULL);
			if (DotProduct(gun, delta) > .5f * VectorLength(delta)) s.sector = true;
		}
	}
	for (Defence &d : built) if (d.part[0] && !d.fade && !d.rows) {
		vec3_t delta;
		VectorSubtract(g->s.origin, d.part[0]->s.origin, delta);
		if (fabsf(delta[2]) < 16 && (bags ? VectorLength(delta) < 48 : VectorLength(delta) < 6)) return "OCCUPIED";
	}
	return NULL;
}

void Deploy(edict_t *g, const Site &s)
{
	Defence *d = s.stack;
	if (!d) {
		for (Defence &slot : built) if (!slot.part[0]) { d = &slot; break; }
		++active;
		g->think = NULL;
		g->nextthink = 0;
		g->activator = NULL;
		g->s.skinnum = 0;
		d->part[0] = g;
		if (g->style == FORT_WIRE) {
			g->classname = (char *)"om_wire";
			g->s.frame = 210;
			d->wear = 12;
			gi.linkentity(g);
			return;
		}
		for (int i = 0; i < s.parts; ++i) {
			edict_t *e = d->part[i] = i ? G_Spawn() : g;
			e->classname = (char *)"om_bags";
			e->count = (int)(d - built);
			e->solid = SOLID_BBOX;
			e->s.modelindex = 1;
			e->s.renderfx = FX;
			e->s.frame = 209; // auxiliary collision only
			VectorCopy(s.center[i], e->s.origin);
			VectorSet(e->mins, -s.extent[0], -s.extent[1], 0);
			VectorCopy(s.extent, e->maxs);
			e->takedamage = DAMAGE_YES;
			e->pain = Hit;
			e->die = LoseRow;
		}
	} else G_FreeEdict(g);
	d->hp[d->rows++] = 100;
	Height(*d);
}
} // namespace

void FortSetup()
{
	enabled = GM_Progression() && gi.cvar("om_survival_fort", "0", 0)->value != 0;
	inventory = enabled && gi.cvar("om_survival_fort_items", "0", 0)->value != 0;
	active = 0;
	memset(built, 0, sizeof built);
	memset(contact, 0, sizeof contact);
	if (enabled) rattle = gi.soundindex("weapons/fx/tink/metal2.wav");
}

bool FortEnabled() { return enabled && GM_Progression(); }
bool FortInventory() { return inventory && FortEnabled(); }

bool GM_FortCommand(edict_t *p, const char *kit)
{
	if (!FortEnabled()) return false;
	int kind = !Q_stricmp(kit, "wire") ? FORT_WIRE : !Q_stricmp(kit, "bags") ? FORT_BAGS : 0;
	if (!kind) return false;
	if (!GM_InGame(p) || GM_IsBot(p) || p->health <= 0 || p->client->pers.spectator || !p->client->inv) return true;
	if (!FortBreak()) gi.cprintf(p, PRINT_HIGH, "FORT: BETWEEN WAVES ONLY\n");
	else if (!FighterPanel(p, false) && !FighterShopping(p)) return FortBegin(p, kind);
	return true;
}

bool FortPreview(edict_t *g, bool place)
{
	edict_t *p = g->activator;
	int kind = g->style, &kits = FortKits(p, kind);
	if (!FortBreak() || !kits || !GM_InGame(p) || p->health <= 0 || p->client->pers.spectator || FighterShopping(p)) {
		SentryCancel(p);
		return false;
	}
	Site s = {};
	const char *reason = Check(p, g, s);
	bool bags = kind == FORT_BAGS;
	int frame = 230 + (bags ? (s.tier > 3 ? 3 : s.tier) : 0) + (reason ? 4 : 0);
	if (place && !reason) {
		if (FortInventory() && (!p->client->inv || !p->client->inv->AddItems(FortItem(kind), -1, -1))) {
			SentryCancel(p);
			return false;
		}
		--kits;
		if (Debug()) gi.dprintf("FORT placed %s tier %d kits %d t %.2f at %s yaw %.0f\n", Name(kind), s.tier,
		                       kits, level.time, vtos(g->s.origin), g->s.angles[YAW]);
		Deploy(g, s);
		gi.centerprintf(p, "%s  /  %d LEFT", bags ? "SANDBAGS" : "WIRE", kits);
		return true;
	}
	if (place && Debug()) gi.dprintf("FORT blocked %s kits %d\n", reason, kits);
	if (place || g->s.frame != frame || g->timestamp <= level.time) {
		char title[64];
		if (bags) Com_sprintf(title, sizeof title, "BAGS  %d  /  TIER %d OF 3", kits, s.tier > 3 ? 3 : s.tier);
		else Com_sprintf(title, sizeof title, "BARBED WIRE  %d", kits);
		gi.centerprintf(p, "%s\n%s", title, reason ? reason : s.sector ? "BLOCKS SENTRY SECTOR" : "FIRE: PLACE   ALT: TURN   ITEM: CANCEL");
		g->timestamp = level.time + 1.5f;
		if (Debug()) gi.dprintf("FORT preview %s %s at %s yaw %.0f\n", Name(kind), reason ? reason : "OK", vtos(g->s.origin), g->s.angles[YAW]);
	}
	g->s.frame = frame;
	g->s.modelindex = 1;
	g->s.renderfx = FX;
	g->nextthink = (level.framenum + 1) * FRAMETIME;
	gi.linkentity(g);
	return false;
}

bool FortSlow(edict_t *ent)
{
	int n = G_EdictNum(ent);
	return enabled && active && n > 0 && n <= MAX_CLIENTS && contact[n].slowed;
}

void FortFrame()
{
	if (!active) return;
	int tick = level.framenum;
	for (Defence &d : built) {
		edict_t *e = d.part[0];
		if (!e) continue;
		if (d.fade) {
			if (tick >= d.fade) {
				if (Debug()) gi.dprintf("FORT remove %d t %.2f unique %d\n", G_EdictNum(e), level.time, d.visitors);
				for (edict_t *part : d.part) if (part) G_FreeEdict(part);
				d = {};
				--active;
			} else e->s.frame = (e->style == FORT_WIRE ? 220 : 225) - (d.fade - tick);
		} else if (!d.rows) e->s.frame = tick < d.shake ? 214 : 210;
		else e->s.skinnum = tick < d.shake ? d.shake - tick : 0;
	}
	for (int i = 1; i <= game.maxclients && i <= MAX_CLIENTS; ++i) {
		edict_t *z = &g_edicts[i];
		Contact &c = contact[i];
		c.slowed = false;
		if (!z->inuse || !(z->spawnflags & SF_SURVIVAL_ZOMBIE) || z->health <= 0) { c.alive = false; continue; }
		if (!c.alive) {
			unsigned life = c.life + 1;
			c = {};
			c.life = life;
			c.alive = true;
		}
		vec3_t moved;
		VectorSubtract(z->s.origin, c.last, moved);
		VectorCopy(z->s.origin, c.last);
		int wall = 0;
		for (Defence &d : built) {
			edict_t *e = d.part[0];
			if (!e || d.fade) continue;
			vec3_t diff, f, right;
			VectorSubtract(z->s.origin, e->s.origin, diff);
			if (fabsf(diff[0]) > 64 || fabsf(diff[1]) > 64) continue;
			float foot = diff[2] + z->mins[2];
			if (foot < -12 || foot >= (d.rows ? ROW * d.rows : 20)) continue;
			AngleVectors(e->s.angles, f, right, NULL);
			float x = fabsf(DotProduct(f, diff)), y = fabsf(DotProduct(right, diff));
			if (d.rows) {
				// Let normal avoidance work first. Only a stalled, adjacent infected
				// can strike, and a wall or another body intercepts the reach.
				if (wall || x > 39 || y > 44 || DotProduct(moved, moved) > 9) continue;
				// Trace the attempted approach, not a line toward the wall:
				// an infected fighting a player alongside it is also stationary.
				vec3_t from, to, ahead, yaw = {0, z->client->v_angle[YAW], 0};
				AngleVectors(yaw, ahead, NULL, NULL);
				VectorCopy(z->s.origin, from);
				from[2] = e->s.origin[2] + 12;
				VectorMA(from, 32, ahead, to);
				trace_t tr = gi.trace(from, NULL, NULL, to, z, MASK_SHOT);
				if (tr.startsolid || Wall(tr.ent) != &d) continue;
				wall = G_EdictNum(e);
				if (c.blocked == wall && tick >= c.delay && tick >= c.nextSwipe) {
					c.nextSwipe = tick + 8;
					if (Debug()) gi.dprintf("FORT swipe ent %d wall %d t %.2f hp %d\n", i, wall, level.time, e->health);
					T_Damage(e, z, z, diff, tr.endpos, from, 25, 0, DAMAGE_NO_KNOCKBACK, MOD_KNIFE_SLASH);
				}
				continue;
			}
			if (x > 18 || y > 30) continue;
			c.slowed = true;
			if (d.seen[i] != c.life) { d.seen[i] = c.life; ++d.visitors; }
			if (Debug()) gi.dprintf("FORT slow ent %d wire %d tick %d scale %.3f unique %d\n", i, G_EdictNum(e), tick, GM_MoveScale(z), d.visitors);
			if (tick < c.nextHit) continue;
			c.nextHit = tick + 10;
			if (d.shake <= tick) {
				gi.sound(e, CHAN_ITEM, rattle, .45f, ATTN_NORM, 0);
				d.shake = tick + 4;
			}
			int hp = z->health;
			T_Damage(z, e, e, diff, z->s.origin, e->s.origin, 4, 0, DAMAGE_NO_KNOCKBACK, MOD_BARBWIRE);
			if (Debug()) gi.dprintf("FORT cut ent %d tick %d hp %d -> %d wear %d\n", i, tick, hp, z->health, d.wear-1);
			if (!--d.wear) Crumble(d);
			if (!z->inuse || z->health <= 0) break;
		}
		if (wall != c.blocked) { c.blocked = wall; c.delay = tick + 7; }
	}
}
