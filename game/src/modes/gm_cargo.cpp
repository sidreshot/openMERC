// SPDX-License-Identifier: GPL-2.0-or-later
// Lost cargo: one non-blocking objective, independent attempts, one team payout.
#include "gm_internal.h"

namespace {
struct Attempt {
	int start, health, armor;
	float damageTime;
};
Attempt attempts[MAX_CLIENTS + 1];
edict_t *crate;
bool enabled, active, woodenCase, animateLid;
constexpr int lidTicks = 18; // unlatch, open, settle, fade; only after a successful claim
constexpr int cargoCaseFx = 0x20000000; // GL3 DrawGhoulEntity; retain the pickup as fallback
constexpr int holdTicks = 20; // 2 seconds at FRAMETIME 0.1

bool Eligible(edict_t *p)
{
	return GM_InGame(p) && !GM_IsBot(p) && !p->client->pers.spectator && p->health > 0 && p->client->inv;
}

// A short, level approach behind the red flag. Do not extrapolate to other
// maps, mirrored bases or custom layouts with a blocked walk or spawn pad.
bool ClearPad()
{
	vec3_t from = {128, 1892, 157}, to = {128, 2036, 157};
	vec3_t mins = {-16, -16, -24}, maxs = {16, 16, 32};
	trace_t walk = gi.trace(from, mins, maxs, to, crate, MASK_SOLID);
	if (walk.startsolid || walk.allsolid || walk.fraction < 1) {
		if (gix.cvar_value("om_botdebug") >= 4) gi.dprintf("CARGO obstructed walk %.2f\n", walk.fraction);
		return false;
	}
	for (; from[1] <= to[1]; from[1] += 16) {
		vec3_t down = {from[0], from[1], from[2] - 4};
		trace_t floor = gi.trace(from, mins, maxs, down, crate, MASK_SOLID);
		if (floor.startsolid || floor.fraction == 1 || floor.plane.normal[2] < 0.99f) return false;
	}
	for (int i = 1; i < globals.num_edicts; ++i) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || !e->classname || strncmp(e->classname, "info_player_", 12)) continue;
		vec3_t d;
		VectorSubtract(e->s.origin, crate->s.origin, d);
		if (fabsf(d[0]) < 52 && fabsf(d[1]) < 40 && fabsf(d[2]) < 48) return false;
	}
	trace_t fit = gi.trace(crate->s.origin, crate->mins, crate->maxs, crate->s.origin, crate, MASK_PLAYERSOLID);
	return !fit.startsolid && !fit.allsolid;
}

void Publish()
{
	char info[64];
	Com_sprintf(info, sizeof info, "cargo %d %d %d", active ? 2 : 1, (int)crate->s.origin[0], (int)crate->s.origin[1]);
	gix.configstring(CS_SURVIVAL_CARGO, info);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CARGO %s t %.2f ent %d origin %.1f %.1f %.1f height %.1f\n", active ? "active" : "forecast",
		           level.time, G_EdictNum(crate), crate->s.origin[0], crate->s.origin[1], crate->s.origin[2],
		           crate->maxs[2] - crate->mins[2]);
}

const char *Blocked(edict_t *p)
{
	if (!Eligible(p)) return "inactive";
	vec3_t eye, delta, forward, end;
	VectorSubtract(crate->s.origin, p->s.origin, delta);
	if (VectorLength(delta) > 96) return "distance";
	VectorCopy(p->s.origin, eye);
	eye[2] += p->viewheight;
	AngleVectors(p->client->v_angle, forward, NULL, NULL);
	VectorMA(eye, 96, forward, end);
	trace_t hit = gi.trace(eye, NULL, NULL, end, p, MASK_SHOT);
	return hit.startsolid || hit.allsolid || !G_SegmentHitsBox(eye, hit.endpos, crate) ? "aim" : NULL;
}

void Cancel(int i, const char *reason)
{
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CARGO cancel slot %d %s ticks %d\n", i, reason, level.framenum - attempts[i].start);
	attempts[i] = {};
}
} // namespace

void CargoSetup()
{
	enabled = gi.cvar("om_survival_cargo", "0", 0)->value != 0;
	woodenCase = gi.cvar("om_survival_cargo_case", "0", 0)->value != 0;
	animateLid = woodenCase && gi.cvar("om_survival_cargo_lid", "0", 0)->value != 0;
	crate = NULL;
	active = false;
	memset(attempts, 0, sizeof attempts);
}

bool CargoForecast()
{
	vec3_t base;
	if (!enabled || crate || Q_stricmp(level.mapname, "dm/nycctf1") || !GM_SurvivalBaseAnchor(base) ||
	    fabsf(base[0] - 128) > 1 || fabsf(base[1] - 1892) > 1 || fabsf(base[2] - 138) > 8) return false;
	gitem_t *box = FindItemByClassname("item_ammo_auto");
	if (!box) return false;
	crate = G_Spawn();
	crate->classname = (char *)"om_lost_cargo";
	crate->solid = SOLID_NOT;
	crate->movetype = MOVETYPE_NONE;
	crate->svflags |= SVF_NOCLIENT;
	if (!GhoulSetModelSkinned(crate, box->dir, box->model, box->skin, 2.5f, NULL, 0)) {
		if (gix.cvar_value("om_botdebug") >= 4) gi.dprintf("CARGO missing model\n");
		CargoEnd();
		return false;
	}
	crate->s.renderfx |= 0x00000008; // RF_FULLBRIGHT
	GhoulSetTint(crate, 1, 0.75f, 0.3f, 1);
	crate->ghoulInst->GetBounds(level.time, NULL, crate->mins, crate->maxs, 0, false);
	if (woodenCase) {
		crate->s.renderfx |= cargoCaseFx;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CARGO case bounds %.2f %.2f %.2f / %.2f %.2f %.2f\n",
			           crate->mins[0], crate->mins[1], crate->mins[2], crate->maxs[0], crate->maxs[1], crate->maxs[2]);
	}
	vec3_t start = {128, 2112, 154}, end = {128, 2112, 108};
	trace_t floor = gi.trace(start, crate->mins, crate->maxs, end, crate, MASK_PLAYERSOLID);
	VectorCopy(floor.endpos, crate->s.origin);
	if (crate->maxs[2] <= crate->mins[2] || floor.startsolid || floor.allsolid || floor.fraction == 1 ||
	    floor.plane.normal[2] < 0.99f || fabsf(floor.endpos[2] + crate->mins[2] - 132) > 2 || !ClearPad()) {
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CARGO blocked start %d all %d fraction %.3f normal %.3f floor %.2f bounds %.1f %.1f %.1f / %.1f %.1f %.1f\n",
			           floor.startsolid, floor.allsolid, floor.fraction, floor.plane.normal[2], floor.endpos[2] + crate->mins[2],
			           crate->mins[0], crate->mins[1], crate->mins[2], crate->maxs[0], crate->maxs[1], crate->maxs[2]);
		CargoEnd();
		return false;
	}
	gi.linkentity(crate);
	Publish();
	return true;
}

void CargoStart()
{
	if (!crate || active) return;
	if (!ClearPad()) {
		CargoEnd();
		return;
	}
	active = true;
	crate->svflags &= ~SVF_NOCLIENT;
	Publish();
}

void CargoEnd()
{
	if (!crate) return;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CARGO remove t %.2f ent %d active %d\n", level.time, G_EdictNum(crate), active);
	G_FreeEdict(crate);
	crate = NULL;
	active = false;
	memset(attempts, 0, sizeof attempts);
	gix.configstring(CS_SURVIVAL_CARGO, "");
}

bool CargoUse(edict_t *p)
{
	if (!active || Blocked(p)) return false;
	attempts[G_EdictNum(p)] = {level.framenum, p->health, p->client->inv->Armor(), p->client->v_dmg_time};
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CARGO begin slot %d t %.2f\n", G_EdictNum(p), level.time);
	return true;
}

void CargoRelease(edict_t *p)
{
	if (active && attempts[G_EdictNum(p)].start) Cancel(G_EdictNum(p), "release");
}

int CargoProgress(edict_t *p)
{
	if (!active) return 0;
	int start = attempts[G_EdictNum(p)].start;
	return start ? level.framenum - start : 0;
}

void CargoFrame()
{
	// The spent case is only a visual marker. The wave-end path can remove it early.
	if (crate && crate->s.renderfx == cargoCaseFx) {
		if (++crate->s.frame > lidTicks) CargoEnd();
		return;
	}
	if (!active) return;
	for (int i = 1; i <= game.maxclients; ++i) {
		const Attempt &a = attempts[i];
		if (!a.start) continue;
		edict_t *p = &g_edicts[i];
		const char *reason = Blocked(p);
		if (!reason && (a.damageTime != p->client->v_dmg_time || p->health < a.health ||
		                p->client->inv->Armor() < a.armor)) reason = "damage";
		if (!reason && !(p->client->buttons & BUTTON_USE)) reason = "release";
		if (reason) {
			Cancel(i, reason);
			continue;
		}
		if (level.framenum - a.start < holdTicks) continue;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CARGO open slot %d ticks %d t %.2f\n", i, level.framenum - a.start, level.time);
		// Close before rewarding: a second holder can never claim again.
		if (animateLid) {
			active = false;
			memset(attempts, 0, sizeof attempts);
			gix.configstring(CS_SURVIVAL_CARGO, "");
			GhoulRemove(crate); // frame now carries elapsed ticks, not a Ghoul handle
			crate->s.modelindex = 1;
			crate->s.renderfx = cargoCaseFx;
			crate->s.frame = 1;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CARGO lid start t %.2f ent %d\n", level.time, G_EdictNum(crate));
		} else CargoEnd();
		for (int j = 1; j <= game.maxclients; ++j)
			if (Eligible(&g_edicts[j])) CargoReward(&g_edicts[j], p->client->pers.netname);
		return;
	}
}
