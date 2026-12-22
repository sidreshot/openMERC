/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Implements: SPEC-741 5 (per-frame think), 6 (perception and enemy choice), 7 (aim, fire, combat movement),
 *             8 (retreat, last-sighting chase), 9 (items), 10 (explosives), 11 (command construction),
 *             13 (waypoint following), 14.7-14.9 (hot spots, routes, roaming), 15 (game-mode objectives);
 *             SPEC-AMEND-005 G5.3 (fire-time values), G5.4 (item requests), G5.5, G5.6 (stuck rule),
 *             G5.7 (route start, last-waypoint refresh, no route), G5.8 (roaming)
 * Owner: package G5 (game/src/bots).
 */
#include <chrono>
#include <map>
#include <queue>
#include <random>
#include <tuple>
#include "bot_local.h"

#include "bot_modes.h"

#include "../modes/g_modes.h"
#include "../damage/damage_api.h"

#define THINK_MASK MASK_PLAYERSOLID

static float AngleNorm180(float a)
{
	while (a > 180)
		a -= 360;
	while (a <= -180)
		a += 360;
	return a;
}

static float YawTo(const vec3_t from, const vec3_t to)
{
	vec3_t d;
	VectorSubtract(to, from, d);
	return vectoyaw(d);
}

static float HDist(const vec3_t a, const vec3_t b)
{
	float dx = a[0] - b[0], dy = a[1] - b[1];
	return sqrtf(dx * dx + dy * dy);
}

static float Dist(const vec3_t a, const vec3_t b)
{
	vec3_t d;
	VectorSubtract(a, b, d);
	return VectorLength(d);
}

static void Eye(edict_t *e, vec3_t out)
{
	VectorCopy(e->s.origin, out);
	out[2] += e->viewheight;
}

bool BotVisible(edict_t *self, edict_t *other)
{
	vec3_t a, b;
	Eye(self, a);
	Eye(other, b);
	trace_t tr = gi.trace(a, vec3_origin, vec3_origin, b, self, MASK_OPAQUE);
	return tr.fraction == 1.0f;
}

static bool Spectating(edict_t *e) { return e->client && (e->client->resp.spectator || e->client->pers.spectator); }
static bool Alive(edict_t *e) { return e->inuse && e->health > 0 && e->deadflag == DEAD_NO; }

/* turning: towards the goal along the shorter way by at most the turning speed (1/65536-turn grid) */
static void TurnTowards(Bot *b, float goal)
{
	float ts = (float)BotP(b).turning_speed;
	/* 35 degrees a frame whips the whole body. 8 was so slow that he coasted past the point
	   still looking the other way. A wide error turns briskly; the last bit stays smooth. */
	float d = AngleNorm180(goal - b->view_yaw);
	if (fabsf(d) > 40.0f) {
		if (ts > 18.0f)
			ts = 18.0f;
	} else if (ts > 10.0f)
		ts = 10.0f;
	if (d > ts)
		d = ts;
	if (d < -ts)
		d = -ts;
	b->view_yaw = (float)SHORT2ANGLE(ANGLE2SHORT(anglemod(b->view_yaw + d)));
}

/* movement windows (11). w >= 90: already looking at an enemy, the point is where to go.
   Otherwise the caller is turning to face the point. A side window at full speed crab-walks for
   that whole turn and flips sign on the edge, which is the in-place strafe. */
static void MoveWindows(Bot *b, const vec3_t from, const vec3_t target, float w)
{
	float rel = AngleNorm180(YawTo(from, target) - b->view_yaw);
	float ad = fabsf(rel);
	float mx = BotMax();
	if (w < 90.0f) {
		/* side steps while the point is still off to the side are the crab. A right angle
		   is walked through; only a node behind him stops him, or he stutters at every corner. */
		b->side = 0;
		if (ad < 110.0f)
			b->fwd = mx;
		return;
	}
	if (ad < 50.0f)
		b->fwd = mx;
	else if (ad > 130.0f)
		b->fwd = -mx;
	else if (rel > 20.0f)
		b->side = -mx; /* point is to the left of the view */
	else if (rel < -20.0f)
		b->side = mx;
}

/* point probes */
static bool BlockedLine(edict_t *ent, const vec3_t a, const vec3_t b)
{
	trace_t tr = gi.trace(a, vec3_origin, vec3_origin, b, ent, THINK_MASK);
	return tr.fraction < 1.0f || tr.startsolid;
}

/* the floor below p is more than ~124 units down (d^2 > 15376) or is slime/lava */
static bool BadFloor(edict_t *ent, const vec3_t p, float down = 256)
{
	vec3_t e = {p[0], p[1], p[2] - down};
	trace_t tr = gi.trace(p, vec3_origin, vec3_origin, e, ent, THINK_MASK | CONTENTS_SLIME | CONTENTS_LAVA);
	if (tr.fraction == 1.0f)
		return true;
	float dz = p[2] - tr.endpos[2];
	if (dz * dz > 15376.0f)
		return true;
	return (tr.contents & (CONTENTS_SLIME | CONTENTS_LAVA)) != 0;
}

static void DirPoint(edict_t *ent, float yaw, float dist, float dz, vec3_t out)
{
	vec3_t ang = {0, yaw, 0}, f;
	AngleVectors(ang, f, NULL, NULL);
	VectorMA(ent->s.origin, dist, f, out);
	out[2] += dz;
}

/* the body box, not a point. A point down the middle walks through a step the shoulders hit, and
   hits a stair riser the body can step onto. startsolid means we are already in the geometry. */
static bool HullBlocked(edict_t *ent, const vec3_t a, const vec3_t b)
{
	trace_t tr = gi.trace(a, ent->mins, ent->maxs, b, ent, MASK_PLAYERSOLID);
	if (tr.startsolid)
		return false;
	if (tr.fraction >= 1.0f)
		return false;
	return !(tr.ent && tr.ent->client);
}

static bool RaisedClear(edict_t *ent, float yaw, float dist, float raise)
{
	vec3_t up, upend;
	VectorCopy(ent->s.origin, up);
	up[2] += raise;
	trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, up, ent, MASK_PLAYERSOLID);
	if (tr.startsolid || tr.fraction < 1.0f)
		return false;
	DirPoint(ent, yaw, dist, raise, upend);
	tr = gi.trace(up, ent->mins, ent->maxs, upend, ent, MASK_PLAYERSOLID);
	return !tr.startsolid && tr.fraction >= 1.0f;
}

/* a riser the step-slide can walk: the body is blocked, and the same move 18 units up is clear */
static bool WalkableStep(edict_t *ent, float yaw)
{
	vec3_t end;
	DirPoint(ent, yaw, 32, 0, end);
	if (!HullBlocked(ent, ent->s.origin, end))
		return false;
	return RaisedClear(ent, yaw, 32, 18);
}

/* taller than a step, clear at jump height, and there is floor to land on */
static bool JumpableObstacle(edict_t *ent, float yaw)
{
	vec3_t end, land;
	DirPoint(ent, yaw, 32, 0, end);
	if (!HullBlocked(ent, ent->s.origin, end) || WalkableStep(ent, yaw))
		return false;
	if (!RaisedClear(ent, yaw, 48, 40))
		return false;
	DirPoint(ent, yaw, 48, 40, land);
	return !BadFloor(ent, land, 96);
}

/* L4D climb: a wall too high to jump (40-128u) whose lip and top are walkable.
 * Returns the lip height, 0 when not climbable. */
static int ClimbableWall(edict_t *ent, float yaw)
{
	vec3_t end, land;
	DirPoint(ent, yaw, 32, 0, end);
	if (!HullBlocked(ent, ent->s.origin, end) || WalkableStep(ent, yaw))
		return 0;
	for (int raise = 48; raise <= 128; raise += 16) {
		if (!RaisedClear(ent, yaw, 48, (float)raise))
			continue;
		DirPoint(ent, yaw, 48, (float)raise, land);
		if (!BadFloor(ent, land, 96))
			return raise;
	}
	return 0;
}

static bool CommonNavEnabled();

static bool CommonMantleEnabled(const Bot *b)
{
	static cvar_t *mantle = gi.cvar("om_survival_common_mantle", "0", 0);
	return mantle->value && b->common_infected && b->common_state == CI_CHASE && CommonNavEnabled() &&
	       gi.cvar("om_survival_climb", "1", 0)->value;
}

static bool Ducked(edict_t *e) { return e->client && (e->client->ps.pmove.pm_flags & PMF_DUCKED); }

//==========================================================================================
// weapons

static int WeaponRank(int w)
{
	switch (w) {
	case WP_PISTOL1: return 1;
	case WP_PISTOL2: return 2;
	case WP_SNIPER: return 3;
	case WP_MPISTOL: return 4;
	case WP_SHOTGUN: return 5;
	case WP_ASSAULT: return 6;
	case WP_SLUGGER: return 7;
	case WP_ROCKET: return 8;
	case WP_FLAMEGUN: return 9;
	case WP_MPG: return 10;
	case WP_MACHINEGUN: return 11;
	}
	return 0;
}

static bool FreeAmmo(void) { return ((int)dmflags->value & 0x800) || deathmatch->value == 3; }

static bool RetreatsFrom(Bot *b, edict_t *ent, edict_t *enemy)
{
	if (g_wps.roam)
		return false;
	if (BotCarriesFlag(ent))
		return true;
	if (BotP(b).intelligence < 3)
		return false;
	if (ent->health <= 45)
		return true;
	if (enemy) {
		int own = WeaponRank(BotCurWeapon(ent)), their = WeaponRank(BotCurWeapon(enemy));
		/* a pistol is rank 1, so `own < 2` made every starting bot flee forever and never stand
		   and shoot. Retreat only when the other gun is two ranks better. */
		if (own < their - 2)
			return true;
		if (BotCurWeapon(ent) == WP_FLAMEGUN && Dist(ent->s.origin, enemy->s.origin) > 350)
			return true;
	}
	return !g_danger.empty(); /* the 1.07f "danger near" test ignores the distance */
}

bool BotRetreats(Bot *b, edict_t *ent) { return RetreatsFrom(b, ent, b->enemy); }

//==========================================================================================
// perception (6)

bool BotAudible(Bot *b, edict_t *ent, edict_t *other)
{
	int n = (int)(other - g_edicts);
	if (n < 1 || n > MAX_CLIENTS)
		return false;
	const BotNoise &r = g_noise[n];
	if (r.time <= 0 || level.time >= r.expiry)
		return false;
	int intel = BotP(b).intelligence;
	if (r.kind > intel)
		return false;
	float range = r.loudness * (intel > 2 ? 2.0f : 1.0f);
	return Dist(ent->s.origin, other->s.origin) <= range;
}

static bool InFov(Bot *b, edict_t *ent, edict_t *other)
{
	int half = BotP(b).fov ? BotP(b).fov / 2 : 45;
	vec3_t d, ang;
	VectorSubtract(other->s.origin, ent->s.origin, d);
	vectoangles(d, ang);
	int dy = (int)AngleNorm180(ang[YAW] - b->view_yaw);
	int dp = (int)AngleNorm180(ang[PITCH]);
	return dy >= -half && dy <= half && dp >= -half && dp <= half;
}

static bool CandidateClient(Bot *b, edict_t *ent, edict_t *o)
{
	if (o == ent || !o->inuse || !o->client || !Alive(o) || Spectating(o))
		return false;
	/* wave zombies hunt survivors, never each other */
	if (b->survival_zombie && o->client->pers.isbot)
		return false;
	if (!BotMode_AssassinAllows(ent, o))
		return false;
	if (OnSameTeam(ent, o))
		return false;
	return true;
}

static void Acquire(Bot *b, edict_t *ent)
{
	if ((bot_notarget && bot_notarget->value) || Spectating(ent))
		return;
	const BotPersonality &P = BotP(b);
	edict_t *best = NULL;
	float bd = 0;
	for (int i = 1; i <= game.maxclients; i++) {
		edict_t *o = g_edicts + i;
		if (!CandidateClient(b, ent, o))
			continue;
		float d = Dist(ent->s.origin, o->s.origin);
		/* wave zombies sense prey around them: no facing cone, a wide nose */
		float see = b->survival_zombie ? GM_SurvivalSight(1600) : P.view_distance;
		if (d > see && d > 160.0f)
			continue;
		/* arm's length is a target even when the last turn left him looking past them */
		if (!b->survival_zombie && d > 160.0f && !BotAudible(b, ent, o) && !InFov(b, ent, o))
			continue;
		if (d > 64.0f && (!gi.inPVS(ent->s.origin, o->s.origin) || !BotVisible(ent, o)))
			continue;
		if (!best || d < bd) {
			best = o;
			bd = d;
		}
	}
	if (best)
		b->enemy = best;
}

static void StartChase(Bot *b)
{
	b->chase_stage = 1;
	b->chase_until = level.time + 10.0f;
}

static bool DestRefused(Bot *b, int w);

static void EnemyUpdate(Bot *b, edict_t *ent)
{
	const BotPersonality &P = BotP(b);
	if (b->enemy) {
		edict_t *e = b->enemy;
		bool valid = e->inuse && e->client;
		float ed = valid ? Dist(ent->s.origin, e->s.origin) : 1e9f;
		float hdx = valid ? e->s.origin[0] - ent->s.origin[0] : 0;
		float hdy = valid ? e->s.origin[1] - ent->s.origin[1] : 0;
		float hdist = sqrtf(hdx * hdx + hdy * hdy);
		/* standing on him: the eye trace hits the ceiling, and a height test of 15 then forgot the target */
		bool overhead = valid && hdist < 128.0f && (e->s.origin[2] - ent->s.origin[2]) > 24.0f;
		bool vis = valid && (ed < 96.0f || overhead || (gi.inPVS(ent->s.origin, e->s.origin) && BotVisible(ent, e)));
		if (valid && vis) {
			if (!Alive(e) || Spectating(e) || OnSameTeam(ent, e) || e == ent || !BotMode_AssassinAllows(ent, e) ||
			    (bot_notarget && bot_notarget->value))
				b->enemy = NULL;
			else
				VectorCopy(e->s.origin, b->enemy_last_pos);
		} else {
			if (valid) {
				bool retreat = BotRetreats(b, ent);
				if (!retreat && !b->item) {
					if (e->s.origin[2] - ent->s.origin[2] < 160 && P.intelligence > 2) {
						int w = BotWp_Nearest(e->s.origin, 128, true, e, false);
						if (w && !DestRefused(b, w)) {
							b->dest_wp = w;
							VectorCopy(g_wps.wp[w].origin, b->dest_origin);
						} else
							StartChase(b);
					}
				} else if (P.intelligence > 3 && Dist(ent->s.origin, e->s.origin) < 512 &&
				           fabsf(e->s.origin[2] - ent->s.origin[2]) <= 5 && bot_runtact && bot_runtact->value)
					b->run_tactic = true;
			}
			b->enemy = NULL;
		}
	}
	if (!b->enemy)
		Acquire(b, ent);
	/* hunting */
	if (!b->enemy && bot_hunt && bot_hunt->value && !b->dest_wp) {
		edict_t *best = NULL;
		float bd = 0;
		for (int i = 1; i <= game.maxclients; i++) {
			edict_t *o = g_edicts + i;
			if (o == ent || !o->inuse || !o->client || !Alive(o) || Spectating(o))
				continue;
			if (OnSameTeam(ent, o) || RetreatsFrom(b, ent, o))
				continue;
			/* single player still needs a noise. In deathmatch two quiet bots otherwise
			   roam opposite ends of the map and never meet. */
			if (!deathmatch->value && !BotAudible(b, ent, o))
				continue;
			float d = Dist(ent->s.origin, o->s.origin);
			if (!best || d < bd) {
				best = o;
				bd = d;
			}
		}
		if (best) {
			int w = BotWp_Nearest(best->s.origin, deathmatch->value ? 256.0f : 64.0f, true, best, false);
			/* prey on a platform: the closest node by 3D parks the zombie under
			 * the ledge.  Hunt to a node on the prey's floor instead and let
			 * the route walk the stairs up. */
			if (b->survival_zombie && best->s.origin[2] - ent->s.origin[2] > 40.0f) {
				int wz = 0;
				float bz = 0;
				for (int i = 1; i <= g_wps.count; i++) {
					if (g_wps.wp[i].spawn || fabsf(g_wps.wp[i].origin[2] - best->s.origin[2]) > 40.0f)
						continue;
					float d = Dist(g_wps.wp[i].origin, best->s.origin);
					if (d > 640.0f)
						continue;
					if (!wz || d < bz) {
						wz = i;
						bz = d;
					}
				}
				if (wz)
					w = wz;
			}
			if (w && !DestRefused(b, w)) {
				b->dest_wp = w;
				VectorCopy(g_wps.wp[w].origin, b->dest_origin);
			}
		}
	}
}

//==========================================================================================
// items in the inventory

/* "Request item type T" (SPEC-AMEND-005 G5.4): the bot sets the player module's pending item request (1 = itemnext
 * while the selected type differs, 4 = itemuse of the selected slot when it matches); the module carries it out in its
 * next think and a later request in the same frame replaces an earlier one. The request is set through the module's
 * command method, which stores exactly that pending request (SPEC-601 6); unlike the original's direct write it is
 * swallowed while a hand pseudo-weapon is finishing (no interface method writes the request field). */
enum { ITEMREQ_LOCKED, ITEMREQ_MISSING, ITEMREQ_SWITCHING, ITEMREQ_USED };

static int RequestItem(Bot *b, edict_t *ent, int type)
{
	if (level.time < b->switch_lock_until)
		return ITEMREQ_LOCKED;
	PlayerInventory *inv = BotInv(ent);
	if (!inv || !inv->HasItem(type))
		return ITEMREQ_MISSING;
	if (inv->SelectedItemType() != type) {
		inv->HandleCommand("itemnext", 0);
		return ITEMREQ_SWITCHING;
	}
	inv->HandleCommand("itemuse", 0);
	return ITEMREQ_USED;
}

//==========================================================================================
// fighting (7)

struct FireRow {
	float pri, alt;
};
static const FireRow g_fire[16] = {{0, 0},     {0, 2.0f},  {0.5f, 0},  {0.3f, 0},    {0.16f, 0}, {0.08f, 0},
                                   {2.0f, 0},  {0.3f, 2.0f}, {1.5f, 0}, {0.08f, 1.5f}, {3.0f, 3.0f}, {0.08f, 2.0f},
                                   {0, 1.3f},  {1.0f, 0},  {1.0f, 0},  {1.0f, 0}};

static int AmmoA(edict_t *ent)
{
	PlayerInventory *inv = BotInv(ent);
	return inv ? inv->ClipRounds() : 0;
}
static int AmmoB(edict_t *ent)
{
	PlayerInventory *inv = BotInv(ent);
	return inv ? inv->ReserveAmmo() : 0;
}

static bool ChooseAlt(Bot *b, edict_t *ent, float d)
{
	int w = BotCurWeapon(ent);
	int ammo = AmmoA(ent); /* UNVERIFIED which of the two counts (SPEC-741 7) */
	bool fr = FreeAmmo();
	switch (w) {
	case WP_KNIFE: return AmmoB(ent) >= 2 && 300 < d * d && d * d < 500; /* squared as coded: practically never */
	case WP_SLUGGER: return (ammo >= 3 || fr) && 350 < d && d < 500;
	case WP_MACHINEGUN: return (ammo >= 10 || fr) && 350 < d && d < 500;
	case WP_ROCKET: return (ammo >= 4 || fr) && d > 600;
	case WP_MPG: return (ammo > 10 || fr) && d < 300 && BotP(b).accuracy < 20;
	case WP_FLAMEGUN: return (ammo >= 6 || fr) && 350 < d && d < 500;
	}
	return false;
}

/* SPEC-741 7 with SPEC-AMEND-005 G5.3: the request is the constant 1.0 in the chosen mode (0 in the other) for this
 * frame only; Finalize writes it into the client's stored pending fire times and the user command */
static void Fire(Bot *b, edict_t *ent, edict_t *enemy)
{
	const BotPersonality &P = BotP(b);
	int w = BotCurWeapon(ent);
	float d = Dist(ent->s.origin, enemy->s.origin);
	float to = YawTo(ent->s.origin, enemy->s.origin);
	float off = fabsf(AngleNorm180(to - b->view_yaw));
	/* he shoots the point he is actually looking at. That point sits a few degrees off
	   the chest, so the tracer can pass the shoulder. Past nine degrees he is still
	   turning, and a shot there goes into the wall beside the body. */
	vec3_t eye, aim, ad, aang;
	Eye(ent, eye);
	VectorCopy(enemy->s.origin, aim);
	aim[2] += 16;
	VectorSubtract(aim, eye, ad);
	vectoangles(ad, aang);
	float poff = fabsf(AngleNorm180(aang[PITCH] - b->view_pitch));
	float settled = fabsf(AngleNorm180(b->yaw_goal - b->view_yaw));
	bool cone = settled <= 2.5f && off <= 9.0f && poff <= 5.0f;
	if (P.intelligence > 3 && P.accuracy < 20 && (w == WP_SLUGGER || w == WP_ROCKET) && off > 8)
		cone = false;
	b->fire_pri = b->fire_alt = 0;
	if (!cone || level.time < b->weapon_hold_until || level.time < b->no_ammo_until ||
	    level.time < b->shoot_after)
		return;
	if (!FreeAmmo() && AmmoA(ent) == 0 && AmmoB(ent) == 0 && w != WP_KNIFE) {
		b->no_ammo_until = level.time + 2.0f;
		return;
	}
	/* "when the next-fire time has passed": strictly later (black box, SPEC-AMEND-005 G5.3 verify: the original's
	 * pistol1 bots fire 0.4 s apart in about 4 of 5 shots and 0.3 s in the rest, shotgun bots 1.6 s; the float sums of
	 * now + delay fall on or just above a later frame time) */
	if (level.time <= b->next_fire)
		return;
	/* a knife is swung at flesh, not at air: beyond melee reach the shot is
	 * only noise (zombies used to slash from half a map away) */
	if (w == WP_KNIFE && d > 96.0f)
		return;
	bool alt = ChooseAlt(b, ent, d);
	int wi = w >= 0 && w < 16 ? w : 0;
	if (alt)
		b->fire_alt = 1.0f;
	else
		b->fire_pri = 1.0f;
	b->next_fire = level.time + (alt ? g_fire[wi].alt : g_fire[wi].pri);
}

static void Aim(Bot *b, edict_t *ent, edict_t *enemy)
{
	const BotPersonality &P = BotP(b);
	vec3_t aim, eye, d, ang;
	VectorCopy(enemy->s.origin, aim);
	/* the origin is the hips. Ten under that, from a head a hundred units away, aims through
	   the floor at his feet: the box is clipped and the mesh ray misses. */
	aim[2] += 16;
	if (Ducked(enemy))
		aim[2] -= 28;
	if (BotCurWeapon(ent) == WP_ROCKET)
		aim[2] = enemy->s.origin[2] - 16;
	Eye(ent, eye);
	VectorSubtract(aim, eye, d);
	vectoangles(d, ang);
	/* accuracy in the personality is 1..180, higher is the better shot. It is a held
	   offset of a few degrees, not a snap onto the chest: up close that still meets the
	   body, and at range the tracer goes past the shoulder. */
	if (b->aim_who != enemy) {
		b->aim_who = enemy;
		int acc = P.accuracy < 1 ? 1 : P.accuracy > 180 ? 180 : P.accuracy;
		float skill = (float)acc / 180.0f;
		b->shoot_after = level.time + 0.18f + (1.0f - skill) * 0.45f;
	}
	if (level.time >= b->aim_err_timer) {
		int acc = P.accuracy < 1 ? 1 : P.accuracy > 180 ? 180 : P.accuracy;
		float miss = 0.4f + (1.0f - (float)acc / 180.0f) * 5.5f;
		float mag = gix.flrand(miss * 0.55f, miss);
		if (gix.irand(0, 1))
			mag = -mag;
		b->aim_err = (int)(mag * 10.0f);
		b->aim_pitch_err = (int)(gix.flrand(-miss * 0.35f, miss * 0.35f) * 10.0f);
		b->aim_err_timer = level.time + gix.flrand(0.45f, 0.95f);
	}
	{
		float want = b->aim_err * 0.1f;
		float step = want - b->aim_smooth;
		if (step > 1.2f)
			step = 1.2f;
		if (step < -1.2f)
			step = -1.2f;
		b->aim_smooth += step;
		want = b->aim_pitch_err * 0.1f;
		step = want - b->aim_pitch;
		if (step > 1.2f)
			step = 1.2f;
		if (step < -1.2f)
			step = -1.2f;
		b->aim_pitch += step;
	}
	b->view_pitch = ang[PITCH] + b->aim_pitch;
	b->bear_swing = fabsf(AngleNorm180(ang[YAW] - b->last_bear));
	b->last_bear = ang[YAW];
	b->yaw_goal = ang[YAW] + b->aim_smooth;
	/* turning_speed is up to 35 degrees a frame. That acquires a target behind him, but once he is
	   already looking their way a full step glues the barrel to the chest. Take half the
	   remaining error, so a strafe stays ahead of the gun. */
	{
		float err = AngleNorm180(b->yaw_goal - b->view_yaw);
		float cap = (float)P.turning_speed;
		if (cap < 1)
			cap = 1;
		if (fabsf(err) > 40.0f) {
			if (cap > 18.0f)
				cap = 18.0f;
		} else if (fabsf(err) > 12.0f) {
			if (cap > 10.0f)
				cap = 10.0f;
		} else if (cap > 6.0f)
			cap = 6.0f;
		if (err > cap)
			err = cap;
		if (err < -cap)
			err = -cap;
		b->view_yaw = (float)SHORT2ANGLE(ANGLE2SHORT(anglemod(b->view_yaw + err)));
	}
}

static bool LedgeReverse(Bot *b, edict_t *ent, float yaw)
{
	if (BotP(b).intelligence <= 2)
		return false;
	vec3_t p;
	DirPoint(ent, yaw, 50, 0, p);
	if (BlockedLine(ent, ent->s.origin, p))
		return false;
	return BadFloor(ent, p);
}

static bool SideUnsafe(Bot *b, edict_t *ent, int dir)
{
	const BotPersonality &P = BotP(b);
	float yaw = b->view_yaw - 90.0f * dir; /* dir 1 = right */
	if (P.intelligence >= 2) {
		for (int k = -1; k <= 1; k++) {
			vec3_t p, f, ang = {0, b->view_yaw, 0};
			DirPoint(ent, yaw, 100, 0, p);
			AngleVectors(ang, f, NULL, NULL);
			VectorMA(p, 8.0f * k, f, p);
			vec3_t e = {p[0], p[1], p[2] - 50};
			trace_t tr = gi.trace(p, vec3_origin, vec3_origin, e, ent, THINK_MASK | CONTENTS_SLIME | CONTENTS_LAVA);
			if (tr.fraction == 1.0f || (tr.contents & (CONTENTS_SLIME | CONTENTS_LAVA)))
				return true;
		}
	}
	if (P.intelligence > 2) {
		vec3_t p;
		DirPoint(ent, yaw, 50, 0, p);
		if (BlockedLine(ent, ent->s.origin, p))
			return true;
		if (b->enemy) {
			vec3_t q, ee;
			DirPoint(ent, yaw, 30, ent->viewheight, q);
			Eye(b->enemy, ee);
			if (BlockedLine(ent, q, ee))
				return true;
		}
	}
	return false;
}

static void Strafe(Bot *b, edict_t *ent)
{
	if (level.time < b->strafe_pause_until) {
		b->strafe = 0;
		return;
	}
	/* sliding while the gun is still coming around is a sideways look */
	if (b->enemy) {
		float off = fabsf(AngleNorm180(YawTo(ent->s.origin, b->enemy->s.origin) - b->view_yaw));
		if (off > 18.0f) {
			b->strafe = 0;
			return;
		}
	}
	/* a blocked side stops the slide. Reversing on the same frame shudders in a doorway. */
	if (b->strafe && SideUnsafe(b, ent, b->strafe)) {
		b->strafe = 0;
		b->strafe_pause_until = level.time + 0.7f;
		b->strafe_switch = b->strafe_pause_until;
		return;
	}
	if (level.time >= b->strafe_switch) {
		int nd = b->strafe ? -b->strafe : (gix.irand(0, 1) ? 1 : -1);
		if (SideUnsafe(b, ent, nd)) {
			b->strafe = 0;
			b->strafe_pause_until = level.time + 0.7f;
			b->strafe_switch = b->strafe_pause_until;
		} else {
			b->strafe = nd;
			b->strafe_switch = level.time + 1.6f + gix.flrand(0.0f, 1.2f);
		}
	}
	if (b->strafe > 0)
		b->side = BotMax();
	else if (b->strafe < 0)
		b->side = -BotMax();
}

static void Fight(Bot *b, edict_t *ent)
{
	edict_t *e = b->enemy;
	VectorCopy(ent->s.origin, b->last_fight_pos);
	Aim(b, ent, e);
	Fire(b, ent, e);
	int w = BotCurWeapon(ent);
	float r = (w == WP_SLUGGER || w == WP_ROCKET) ? 350.0f : w == WP_KNIFE ? 30.0f : 100.0f;
	float nearr = sqrtf(r * r + 40 * (10 - r)), farr = sqrtf(r * r + 8 * (5 * r + 50));
	float d = Dist(ent->s.origin, e->s.origin);
	float mx = BotMax();
	bool slide = false;
	if (d < nearr) {
		/* the standing box starts in the floor, so HullBlocked never sees the corner,
		   and it ignores the other bot. A raised box catches both. */
		vec3_t a, back;
		VectorCopy(ent->s.origin, a);
		a[2] += 18;
		DirPoint(ent, b->view_yaw + 180, 40, 18, back);
		trace_t tr = gi.trace(a, ent->mins, ent->maxs, back, ent, MASK_PLAYERSOLID);
		if (!tr.startsolid && tr.fraction >= 1.0f) {
			b->fwd = -mx;
			if (LedgeReverse(b, ent, b->view_yaw + 180))
				b->fwd = -b->fwd;
		} else {
			b->fwd = 0;
			slide = true;
		}
	} else if (d > farr) {
		b->fwd = mx;
		if (LedgeReverse(b, ent, b->view_yaw))
			b->fwd = -b->fwd;
	}
	/* A hard stop inside 200 cancelled the weapon's own close (a pistol still wants
	   to walk in until about 120). Two bots planted there, just out of a sure hit, and the
	   run/stand pose flipped every time the distance crossed the line. Strafe stays off:
	   the mesh faces the gun, so a side step is a crab. */
	float off = fabsf(AngleNorm180(YawTo(ent->s.origin, e->s.origin) - b->view_yaw));
	/* a full stop at 22 degrees froze him every time the turn lagged the run. He only
	   plants when he is facing away. A smaller error keeps walking, slower. */
	if (off > 70.0f) {
		b->fwd = 0;
		b->side = 0;
		b->strafe = 0;
	} else if (off > 22.0f) {
		b->fwd *= 0.45f;
		b->side = 0;
		b->strafe = 0;
	} else if (d >= nearr && d <= farr) {
		/* the stand band. Step across the shot instead of planting. The body faces the
		   view, so this is a strafe. A wall on that side holds him. */
		float phase = fmodf(level.time + (float)(ent - g_edicts) * 0.37f, 1.6f);
		float dir = phase < 0.8f ? 1.0f : -1.0f;
		vec3_t ang = {0, b->view_yaw, 0}, right, end;
		AngleVectors(ang, NULL, right, NULL);
		VectorMA(ent->s.origin, dir * 48.0f, right, end);
		if (BlockedLine(ent, ent->s.origin, end))
			dir = -dir;
		VectorMA(ent->s.origin, dir * 48.0f, right, end);
		if (!BlockedLine(ent, ent->s.origin, end))
			b->side = dir * 160.0f;
	} else if (slide) {
		int dir = ((int)(ent - g_edicts) & 1) ? 1 : -1;
		vec3_t a, sidep;
		VectorCopy(ent->s.origin, a);
		a[2] += 18;
		DirPoint(ent, b->view_yaw + 90.0f * (float)dir, 36, 18, sidep);
		trace_t tr = gi.trace(a, ent->mins, ent->maxs, sidep, ent, MASK_PLAYERSOLID);
		if (tr.startsolid || tr.fraction < 1.0f)
			dir = -dir;
		DirPoint(ent, b->view_yaw + 90.0f * (float)dir, 36, 18, sidep);
		tr = gi.trace(a, ent->mins, ent->maxs, sidep, ent, MASK_PLAYERSOLID);
		b->side = (!tr.startsolid && tr.fraction >= 1.0f) ? (dir > 0 ? mx : -mx) : 0;
	} else
		b->side = 0;
	b->strafe = 0;
	if (d < 120 && fabsf(b->fwd) >= mx) {
		float s = d / 120.0f;
		if (s < 0.35f)
			s = 0.35f;
		b->fwd = (b->fwd > 0 ? 1.0f : -1.0f) * mx * 0.2f * s;
	}
	/* a crate in the way is jumped while chasing; a stair is left to the step-slide */
	if (b->fwd > 0 && JumpableObstacle(ent, b->view_yaw))
		b->jump_until = level.time + 0.1f;
}

//==========================================================================================
// obstacles (13.5): knee-high block

static bool NeedsJump(edict_t *ent, const vec3_t target)
{
	/* the point probe called every stair a jump (clear at the chest, blocked at the feet) and then
	   the hop took them off the step-slide. Jump only what the body cannot walk up. */
	return JumpableObstacle(ent, YawTo(ent->s.origin, target));
}

static void SideStepWalls(Bot *b, edict_t *ent)
{
	vec3_t base, f, r, ang = {0, b->view_yaw, 0};
	AngleVectors(ang, f, r, NULL);
	bool blocked[3];
	for (int k = -1; k <= 1; k++) {
		VectorMA(ent->s.origin, 18.0f * k, r, base);
		vec3_t end;
		VectorMA(base, 50, f, end);
		blocked[k + 1] = BlockedLine(ent, base, end);
	}
	if (WalkableStep(ent, b->view_yaw))
		return; /* the wall probe hit a stair; strafing walks them off it */
	if (!blocked[1])
		return; /* the way ahead is open; a side ray on a door frame is not a strafe */
	if (blocked[2] && !blocked[0])
		b->side = -BotMax(); /* right blocked, left open */
	else if (blocked[0] && !blocked[2])
		b->side = BotMax();
}

//==========================================================================================
// items (9)

static bool WantedItem(Bot *b, edict_t *ent, edict_t *it)
{
	if (!it->inuse || !it->item || it->solid == SOLID_NOT || (it->svflags & SVF_NOCLIENT))
		return false;
	int idx = ITEM_INDEX(it->item);
	if (idx == 36)
		return BotMode_FlagWanted(ent, it);
	if (idx == 37 || idx == 38)
		return ent->health < 100;
	switch (it->item->kind) {
	case IK_AMMO:
	case IK_WEAPON: return true;
	case IK_ARMOR:
	case IK_EQUIP: return BotP(b).intelligence >= 3;
	}
	return false;
}

static bool HalfwayFloor(edict_t *ent, edict_t *it)
{
	vec3_t mid;
	for (int i = 0; i < 3; i++)
		mid[i] = (ent->s.origin[i] + it->s.origin[i]) * 0.5f;
	mid[2] -= 41;
	trace_t tr = gi.trace(ent->s.origin, vec3_origin, vec3_origin, mid, ent, THINK_MASK);
	return tr.fraction < 1.0f;
}

static bool ItemReachable(edict_t *ent, edict_t *it, bool enemyflag)
{
	if (enemyflag)
		return true;
	if (it->s.origin[2] > ent->s.origin[2] + 5)
		return false;
	return HalfwayFloor(ent, it);
}

static bool DoorAhead(edict_t *ent, float yaw);

static bool ItemGoal(Bot *b, edict_t *ent)
{
	if (!b->item && level.time >= b->item_retry) {
		edict_t *best = NULL;
		float bd = 0;
		for (int i = game.maxclients + 1; i < globals.num_edicts; i++) {
			edict_t *it = g_edicts + i;
			if (!it->inuse || !it->item || !WantedItem(b, ent, it))
				continue;
			bool ef = ITEM_INDEX(it->item) == 36 && BotMode_IsEnemyFlag(ent, it);
			float d = Dist(ent->s.origin, it->s.origin);
			if (!ef && d > 512)
				continue;
			if (!ItemReachable(ent, it, ef))
				continue;
			if (!best || d < bd) {
				best = it;
				bd = d;
			}
		}
		if (best) {
			b->item = best;
			b->item_giveup = level.time + 10;
		}
	}
	if (!b->item)
		return false;
	edict_t *it = b->item;
	bool ef = it->inuse && it->item && ITEM_INDEX(it->item) == 36 && BotMode_IsEnemyFlag(ent, it);
	if (!WantedItem(b, ent, it) || !gi.inPVS(ent->s.origin, it->s.origin) || !ItemReachable(ent, it, ef)) {
		b->item = NULL;
		b->item_retry = level.time + 15;
		return false;
	}
	if (Dist(ent->s.origin, it->s.origin) < 10) {
		b->item = NULL;
		b->item_retry = level.time + 5;
		return false;
	}
	if (level.time >= b->item_giveup) {
		b->item = NULL;
		b->item_retry = level.time + 10;
		return false;
	}
	/* a point fits through a gap the body does not. The box at the origin starts in the
	   floor, so raise it the same 18 the fight uses, and let the route walk around. */
	{
		vec3_t raised, at;
		VectorCopy(ent->s.origin, raised);
		raised[2] += 18;
		VectorCopy(it->s.origin, at);
		at[2] = raised[2];
		trace_t hull = gi.trace(raised, ent->mins, ent->maxs, at, ent, MASK_SOLID);
		trace_t wall = gi.trace(ent->s.origin, vec3_origin, vec3_origin, it->s.origin, ent, MASK_SOLID);
		bool body = hull.startsolid || (hull.fraction < 1.0f && hull.ent != it);
		bool point = wall.fraction < 1.0f && wall.ent != it;
		if ((body || point) && g_wps.count >= 1 && !g_wps.roam) {
			int n = BotWp_Nearest(it->s.origin, 256, false, NULL, false);
			if (n && !DestRefused(b, n)) {
				b->dest_wp = n;
				VectorCopy(g_wps.wp[n].origin, b->dest_origin);
			}
			return false;
		}
	}
	if (!b->enemy) {
		b->view_pitch = 0;
		TurnTowards(b, YawTo(ent->s.origin, it->s.origin));
		MoveWindows(b, ent->s.origin, it->s.origin, 45);
	} else {
		Aim(b, ent, b->enemy);
		Fire(b, ent, b->enemy);
		MoveWindows(b, ent->s.origin, it->s.origin, 90);
	}
	if (NeedsJump(ent, it->s.origin))
		b->jump_until = level.time + 0.1f;
	/* best distance to the item. A slide or a change of speed does not refresh it.
	   A ladder or a door is a wait and does not count. */
	{
		int slot = (int)(ent - g_edicts);
		float yaw = YawTo(ent->s.origin, it->s.origin);
		vec3_t end;
		DirPoint(ent, yaw, 24, 0, end);
		trace_t lad = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
		bool wait = (lad.contents & CONTENTS_LADDER) || DoorAhead(ent, yaw);
		static edict_t *held_item[64];
		static int waiting[64];
		static float held_best[64], held_since[64], frozen[64];
		if (slot >= 0 && slot < 64) {
			float d = Dist(ent->s.origin, it->s.origin);
			if (held_item[slot] != it) {
				held_item[slot] = it;
				held_best[slot] = d;
				held_since[slot] = level.time;
				waiting[slot] = 0;
			} else if (d <= held_best[slot] - 16.0f) {
				held_best[slot] = d;
				held_since[slot] = level.time;
				waiting[slot] = 0;
			} else if (wait) {
				if (!waiting[slot]) {
					frozen[slot] = level.time - held_since[slot];
					waiting[slot] = 1;
				}
				held_since[slot] = level.time - frozen[slot];
			} else {
				waiting[slot] = 0;
				if (level.time - held_since[slot] >= 1.5f) {
					b->item = NULL;
					b->item_retry = level.time + 10;
					b->fwd = b->side = 0;
					held_item[slot] = NULL;
					return false;
				}
			}
		}
	}
	return true;
}

//==========================================================================================
// explosives (10)

/* SPEC-741 10 with SPEC-AMEND-005 G5.4: the 1/2 decides whether to throw (always while a previous request is still
 * switching); the type is the grenade when carried, else the flash pack; no fire press is involved */
static void GrenadeRule(Bot *b, edict_t *ent)
{
	PlayerInventory *inv = BotInv(ent);
	if (!inv || level.time < b->next_grenade)
		return;
	bool g = inv->HasItem(IT_GRENADE), f = inv->HasItem(IT_FLASHPACK);
	if (!g && !f)
		return;
	if (gix.irand(0, 1) || b->switch_in_progress) {
		int r = RequestItem(b, ent, g ? IT_GRENADE : IT_FLASHPACK);
		b->switch_in_progress = r == ITEMREQ_SWITCHING;
		if (r == ITEMREQ_USED)
			b->next_grenade = level.time + gix.flrand(15, 30);
		/* switching: keep trying next frame; locked or missing: try again next frame */
	} else
		b->next_grenade = level.time + gix.flrand(15, 30);
}

/* run tactic: C4, or a grenade when no C4 is carried; anything but "switching" ends the tactic and sets the 2 s item
 * lock (SPEC-AMEND-005 G5.4) */
static void RunTactic(Bot *b, edict_t *ent)
{
	if (!b->run_tactic || b->enemy)
		return;
	PlayerInventory *inv = BotInv(ent);
	int r = RequestItem(b, ent, inv && inv->HasItem(IT_C4) ? IT_C4 : IT_GRENADE);
	if (r != ITEMREQ_SWITCHING) {
		b->run_tactic = false;
		b->switch_lock_until = level.time + 2.0f;
	}
}

//==========================================================================================
// waypoints (13, 14.7-14.9)

static int HotSpot(Bot *b, edict_t *ent)
{
	int w = BotCurWeapon(ent);
	int minp;
	switch (w) {
	case WP_PISTOL2: minp = 2; break;
	case WP_MPISTOL: minp = 3; break;
	case WP_ASSAULT: minp = 7; break;
	case WP_SNIPER: minp = 4; break;
	case WP_SLUGGER: minp = 6; break;
	case WP_SHOTGUN: minp = 5; break;
	case WP_MACHINEGUN: minp = 11; break;
	case WP_ROCKET: minp = 8; break;
	case WP_MPG: minp = 10; break;
	case WP_FLAMEGUN: minp = 9; break;
	case WP_NONE: minp = 4; break;
	default: minp = 1; break;
	}
	(void)b;
	int best = 0, bp = 0;
	float bd = 0;
	for (int i = 1; i <= g_wps.count; i++) {
		int p = g_wps.wp[i].pref;
		if (p < minp)
			continue;
		float d = Dist(ent->s.origin, g_wps.wp[i].origin);
		if (d <= 1024)
			continue;
		if (!best || p > bp + 3 || (p > bp - 3 && d < bd)) {
			best = i;
			bp = p;
			bd = d;
		}
	}
	return best;
}

static bool WpUsable(Bot *b, edict_t *ent, int w)
{
	if (w < 1 || w > g_wps.count)
		return false;
	(void)b;
	const BotWaypoint &wp = g_wps.wp[w];
	if (VectorCompare(wp.origin, vec3_origin))
		return false;
	if (wp.origin[2] - ent->s.origin[2] >= 5)
		return false;
	return BotWp_Visible(ent->s.origin, wp.origin, ent);
}

static void PickCurrentWaypoint(Bot *b, edict_t *ent)
{
	int best = 0;
	float bd = 0;
	if (b->common_infected && b->common_following_route && b->dest_wp) {
		int nearest = BotWp_Nearest(ent->s.origin, 1e9f, false, NULL, true);
		if (nearest > 0) {
			b->cur_wp = nearest;
			b->wp_deadline = level.time + 30.0f;
			b->wp_hold_until = level.time + 0.25f;
			return;
		}
	}
	if (b->last_wp >= 1 && b->last_wp <= g_wps.count && g_wps.version >= 4) {
		const BotWaypoint &lw = g_wps.wp[b->last_wp];
		for (int l = 0; l < lw.nlinks; l++) {
				int t = BotWp_LinkTarget(lw.link[l]);
			if (t == b->avoid_wp && level.time < b->avoid_until)
				continue;
			if (!WpUsable(b, ent, t))
				continue;
			float d = Dist(ent->s.origin, g_wps.wp[t].origin);
			if (!best || d < bd) {
				best = t;
				bd = d;
			}
		}
	} else {
		for (int t = 1; t <= g_wps.count; t++) {
			if (t == b->avoid_wp && level.time < b->avoid_until)
				continue;
			if (!WpUsable(b, ent, t))
				continue;
			float d = Dist(ent->s.origin, g_wps.wp[t].origin);
			if (!best || d < bd) {
				best = t;
				bd = d;
			}
		}
	}
	if (!best)
		best = BotWp_Nearest(ent->s.origin, 1e9f, true, ent, false);
	if (best == b->avoid_wp && level.time < b->avoid_until)
		best = 0;
	if (!best) {
		for (int t = 1; t <= g_wps.count; t++) {
			if (t == b->avoid_wp && level.time < b->avoid_until)
				continue;
			float d = Dist(ent->s.origin, g_wps.wp[t].origin);
			if (!best || d < bd) {
				best = t;
				bd = d;
			}
		}
	}
	if (best) {
		b->cur_wp = best;
		b->wp_deadline = level.time + 30;
		b->wp_hold_until = level.time + 0.25f;
	}
}

static bool DoorAhead(edict_t *ent, float yaw)
{
	vec3_t p;
	DirPoint(ent, yaw, 150, 0, p);
	trace_t tr = gi.trace(ent->s.origin, vec3_origin, vec3_origin, p, ent, THINK_MASK);
	return tr.ent && tr.ent->classname && strstr(tr.ent->classname, "door");
}

static void DropCurrentIfLost(Bot *b, edict_t *ent)
{
	if (!b->cur_wp)
		return;
	if (b->common_infected && b->common_following_route)
		return;
	/* a neighbor 40 units away sits inside the arrival radius of this one. Dropping the
	   goal on a flickered trace, then picking that neighbor, is the in-place spin. */
	if (level.time < b->wp_hold_until)
		return;
	const BotWaypoint &w = g_wps.wp[b->cur_wp];
	if (w.kind == WPK_VISIBLE)
		return;
	/* the shaft between a ladder's two waypoints is not a clear line, and the top can be out of the
	   bottom's PVS. Dropping it made them step off the ladder and walk away. */
	if (w.kind == WPK_LADDER_TOP || w.kind == WPK_LADDER_BOTTOM)
		return;
	if (!gi.inPVS(ent->s.origin, w.origin)) {
		b->cur_wp = 0;
		return;
	}
	trace_t tr = gi.trace(ent->s.origin, vec3_origin, vec3_origin, w.origin, ent, THINK_MASK);
	float face = YawTo(ent->s.origin, w.origin);
	if (tr.fraction < 1.0f && !(tr.ent && tr.ent->client) && !DoorAhead(ent, face)) {
		/* a stair blocks the line at foot height and the goal was dropped, so the next pick
		   (nothing 5 units above) never went upstairs. A line that clears once it is raised is a step. */
		bool step = false;
		for (float raise = 18; raise <= 48 && !step; raise += 30) {
			vec3_t up, dest;
			VectorCopy(ent->s.origin, up);
			VectorCopy(w.origin, dest);
			up[2] += raise;
			dest[2] += raise;
			trace_t uptr = gi.trace(up, vec3_origin, vec3_origin, dest, ent, THINK_MASK);
			step = uptr.fraction >= 1.0f;
		}
		if (!step)
			b->cur_wp = 0;
	}
}

/* roaming (no destination) on reaching waypoint c, SPEC-741 14.9 with SPEC-AMEND-005 G5.8; returns the next waypoint, or
 * c to stay (the rule runs again at the next think with the new direction) */
static int RoamNext(Bot *b, int c)
{
	int d = b->walk_dir >= 0 ? 1 : -1;
	int n = c + d;
	/* 1: continue along the consecutive chain */
	if (n >= 1 && n <= g_wps.count && BotWp_Links(c, n))
		return n;
	const BotWaypoint &w = g_wps.wp[c];
	/* 2: jump to the tagged waypoint */
	if (w.tag >= 1 && w.tag <= g_wps.count) {
		int t = w.tag;
		if (t >= 2)
			b->walk_dir = BotWp_Links(t, t - 1) ? -1 : 1;
		else
			b->walk_dir = BotWp_Links(t, 2) ? 1 : -1;
		return t;
	}
	/* 3: path end without a tag: the cheapest link leaving the consecutive chain */
	int best = 0;
	float bc = 0;
	for (int l = 0; l < w.nlinks; l++) {
		int t = BotWp_LinkTarget(w.link[l]);
		if (t < 1 || t > g_wps.count || t == c - 1 || t == c + 1)
			continue;
		if (!best || w.cost[l] < bc) {
			best = t;
			bc = w.cost[l];
		}
	}
	if (best) {
		b->roam_s = c;
		b->roam_ds = d;
		if (BotWp_Links(best, best - 1)) {
			b->walk_dir = -1;
			return best;
		}
		if (BotWp_Links(best, best + 1)) {
			b->walk_dir = 1;
			return best;
		}
		b->walk_dir = -1; /* stays at c */
		return c;
	}
	/* no such link: the waypoint after the remembered branch point in the remembered direction, when c links to it */
	int k = b->roam_s + (b->roam_ds >= 0 ? 1 : -1);
	if (k >= 1 && k <= g_wps.count && BotWp_Links(c, k)) {
		b->walk_dir = b->roam_ds >= 0 ? 1 : -1;
		b->roam_s = c;
		b->roam_ds = d;
		return k;
	}
	b->walk_dir = -d; /* stays at c and reverses */
	return c;
}

/* first link on a path to dest. Index order on irqdm1 is not the walk: 272's neighbor
   toward the far side is not 271, and stepping by number walked him in circles. */
static int LinkStep(int from, int dest, int avoid)
{
	if (from < 1 || dest < 1 || from > g_wps.count || dest > g_wps.count || from == dest)
		return from;
	const int N = g_wps.count;
	std::vector<int> parent(N + 1, 0), q;
	q.push_back(from);
	parent[from] = -1;
	bool found = false;
	for (size_t qi = 0; qi < q.size(); qi++) {
		int c = q[qi];
		if (c == dest) {
			found = true;
			break;
		}
		const BotWaypoint &w = g_wps.wp[c];
		for (int i = 0; i < w.nlinks; i++) {
			int t = BotWp_LinkTarget(w.link[i]);
			if (t < 1 || t > N || parent[t])
				continue;
			if (c == from && t == avoid)
				continue;
			parent[t] = c;
			q.push_back(t);
		}
	}
	if (!found)
		return avoid ? LinkStep(from, dest, 0) : from;
	int n = dest;
	while (n != from && parent[n] != from && parent[n] > 0)
		n = parent[n];
	return n > 0 ? n : from;
}

/* a neighbour of `from` that sits on the bot's floor. `deny` is the node he just failed to walk. */
static int SameFloorLink(int from, edict_t *ent, int deny)
{
	if (from < 1 || from > g_wps.count)
		return 0;
	const BotWaypoint &w = g_wps.wp[from];
	int best = 0;
	float bd = 0;
	for (int l = 0; l < w.nlinks; l++) {
		int t = BotWp_LinkTarget(w.link[l]);
		if (t < 1 || t > g_wps.count || t == deny)
			continue;
		float dz = g_wps.wp[t].origin[2] - ent->s.origin[2];
		if (fabsf(dz) > 32.0f)
			continue;
		float d = Dist(ent->s.origin, g_wps.wp[t].origin);
		if (!best || d < bd) {
			best = t;
			bd = d;
		}
	}
	return best;
}

static bool BodyBlocked(edict_t *ent, float yaw);

/* pushing into a wall used to run out a 30 second waypoint deadline. A node on another
   floor (the balcony on nycdm1, waypoint 141, the bot on the deck under it) is dropped
   at once. A same-floor corner gets one sidestep, then the node is dropped. */
static void LeaveAWall(Bot *b, edict_t *ent)
{
	if (b->common_infected && b->common_following_route)
		return;
	if (!b->cur_wp || b->cur_wp > g_wps.count)
		return;
	const BotWaypoint &cw = g_wps.wp[b->cur_wp];
	if (cw.kind == WPK_LADDER_TOP || cw.kind == WPK_LADDER_BOTTOM)
		return;
	float face = YawTo(ent->s.origin, cw.origin);
	if (!BodyBlocked(ent, face) || WalkableStep(ent, face))
		return;
	float dz = cw.origin[2] - ent->s.origin[2];
	float hx = ent->s.origin[0] - cw.origin[0];
	float hy = ent->s.origin[1] - cw.origin[1];
	float hxy = sqrtf(hx * hx + hy * hy);
	float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
	int slot = (int)(ent - g_edicts);
	static float wedged[64];
	if (slot < 0 || slot >= 64)
		return;
	if (spd >= 40.0f) {
		wedged[slot] = 0;
		return;
	}
	if (wedged[slot] <= 0 || wedged[slot] > level.time)
		wedged[slot] = level.time;
	bool otherfloor = fabsf(dz) > 48.0f && hxy < 200.0f && !JumpableObstacle(ent, face);
	/* a wave zombie never side-shuffles at something it can jump: the
	 * sidestep loop reads as running circles at the curb */
	if (b->survival_zombie && JumpableObstacle(ent, face))
		return;
	if (!(otherfloor || level.time - wedged[slot] > (b->survival_zombie ? 0.6f : 1.2f))) {
		SideStepWalls(b, ent);
		return;
	}
	int bad = b->cur_wp;
	int alt = SameFloorLink(bad, ent, bad);
	b->avoid_wp = bad;
	b->avoid_until = level.time + 8.0f;
	wedged[slot] = 0;
	b->fwd = 0;
	if (alt > 0) {
		b->cur_wp = alt;
		b->wp_deadline = level.time + 30.0f;
		b->wp_hold_until = level.time + 0.25f;
	} else
		b->cur_wp = 0;
}

/* route following (SPEC-741 14.8 with SPEC-AMEND-005 G5.7): start = the bot's last waypoint (or the nearest non-spawn
 * waypoint); with no route the link graph is still walked */
static int RouteNext(Bot *b, edict_t *ent, int c)
{
	if (b->common_infected && b->common_following_route && b->dest_wp) {
		/* common infected use the hull-safe route below; do not fall back to the
		 * point route when a vertical edge is being evaluated. */
		vec3_t next_origin;
		int next = 0;
		int avoid_prev = b->prev_wp;
		if (avoid_prev == c || avoid_prev == b->dest_wp)
			avoid_prev = 0;
		int hull_route = Bot_WaypointNextRouteNodeHullAvoid(c, b->dest_wp, avoid_prev,
		                                                        ent->s.origin, ent->mins, ent->maxs,
		                                                        ent, next_origin, &next);
		if (hull_route && next > 0) {
			return next;
		}
		if (b->common_infected) {
			/* The legacy route list follows path order, while authored branch
			 * links are the actual exits at a junction. Prefer a linked,
			 * hull-clear neighbour with graph continuation before considering
			 * that linear list; otherwise a valid branch is reported as a
			 * dead end and the infected plants at the junction. */
			int linked = 0;
			float linked_distance = 0.0f;
			const BotWaypoint &current_wp = g_wps.wp[c];
			for (int li = 0; li < current_wp.nlinks; li++) {
				int neighbour = BotWp_LinkTarget(current_wp.link[li]);
				if (neighbour < 1 || neighbour > g_wps.count || neighbour == avoid_prev ||
				    neighbour == b->dest_wp || Bot_WaypointIsSpawn(neighbour))
					continue;
				std::vector<BotRouteStep> continuation;
				if (!BotWp_Route(neighbour, b->dest_wp, continuation) || continuation.empty() ||
				    continuation.back().node != b->dest_wp)
					continue;
				if (!Bot_WaypointHullClear(ent->s.origin, g_wps.wp[neighbour].origin,
				                          ent->mins, ent->maxs, ent, 32.0f))
					continue;
				float distance = Dist(g_wps.wp[neighbour].origin, g_wps.wp[b->dest_wp].origin);
				if (!linked || distance < linked_distance) {
					linked = neighbour;
					linked_distance = distance;
				}
			}
			if (linked > 0) {
				VectorCopy(g_wps.wp[linked].origin, next_origin);
				return linked;
			}
			std::vector<BotRouteStep> plain;
			if (BotWp_Route(c, b->dest_wp, plain)) {
				for (const BotRouteStep &step : plain) {
					if (step.node <= 0 || step.node == c || step.node == avoid_prev ||
					    step.node > g_wps.count || Bot_WaypointIsSpawn(step.node))
						continue;
					if (!Bot_WaypointHullClear(ent->s.origin, g_wps.wp[step.node].origin,
					                          ent->mins, ent->maxs, ent, 32.0f))
						continue;
					VectorCopy(g_wps.wp[step.node].origin, next_origin);
					return step.node;
				}
			}
		}
		return 0;
	}
	BotRouteCache &r = b->route;
	if (r.dest != b->dest_wp || level.time - r.time > 20.0f) {
		r.dest = b->dest_wp;
		r.time = level.time;
		r.pos = 0;
		int start = b->last_wp >= 1 && b->last_wp <= g_wps.count ? b->last_wp
		                                                          : BotWp_Nearest(ent->s.origin, 1e9f, false, NULL, true);
		if (!BotWp_Route(start, b->dest_wp, r.steps))
			r.steps.clear();
	}
	while (r.pos < (int)r.steps.size() && r.steps[r.pos].node == c) {
		r.pos++;
		if (r.pos < (int)r.steps.size() && r.steps[r.pos].path != r.steps[r.pos - 1].path)
			return r.steps[r.pos].node; /* cross to the other path */
	}
	int target = r.pos < (int)r.steps.size() ? r.steps[r.pos].node : b->dest_wp;
	if (target == c)
		return c;
	int n = LinkStep(c, target, b->prev_wp);
	b->walk_dir = n >= c ? 1 : -1;
	return n;
}

static bool MoverPresent(int w)
{
	const float *o = g_wps.wp[w].origin;
	vec3_t e = {o[0], o[1], o[2] - 40};
	trace_t tr = gi.trace(o, vec3_origin, vec3_origin, e, NULL, MASK_SOLID);
	if (!tr.ent || tr.fraction == 1.0f || !tr.ent->classname)
		return false;
	return !strcmp(tr.ent->classname, "func_door") || !strcmp(tr.ent->classname, "func_train") ||
	       !strcmp(tr.ent->classname, "func_plat");
}

/* eyes can see past a rail the body cannot walk through. Pushing forward there is a
   stand-and-shoot into the rail. */
static bool BodyBlocked(edict_t *ent, float yaw)
{
	/* raised off the floor. The box at the origin starts in the ground and every
	   open hallway looked like a wall, so the fight never resumed. */
	vec3_t a, b;
	VectorCopy(ent->s.origin, a);
	a[2] += 18;
	DirPoint(ent, yaw, 48, 18, b);
	return HullBlocked(ent, a, b);
}

/* first step of the shortest path to the closest node within 6 hops that is at least
   48 nearer the destination. Not the first node the scan happens to see. */
static int FirstHopCloser(int from, int dest, int deny, int back)
{
	if (from < 1 || dest < 1 || from > g_wps.count || dest > g_wps.count)
		return 0;
	float here = Dist(g_wps.wp[from].origin, g_wps.wp[dest].origin);
	int parent[BOT_WP_MAX + 1], depth[BOT_WP_MAX + 1], q[BOT_WP_MAX + 1];
	memset(parent, 0, sizeof(parent));
	memset(depth, 0, sizeof(depth));
	parent[from] = -1;
	int qt = 0;
	q[qt++] = from;
	for (int qi = 0; qi < qt; qi++) {
		int n = q[qi];
		if (depth[n] >= 6)
			continue;
		const BotWaypoint &w = g_wps.wp[n];
		for (int l = 0; l < w.nlinks; l++) {
			int t = BotWp_LinkTarget(w.link[l]);
			if (t < 1 || t > g_wps.count || parent[t])
				continue;
			parent[t] = n;
			depth[t] = depth[n] + 1;
			q[qt++] = t;
		}
	}
	char used[BOT_WP_MAX + 1];
	memset(used, 0, sizeof(used));
	for (;;) {
		int best = 0, bdepth = 99;
		float bd = 0;
		for (int i = 1; i <= g_wps.count; i++) {
			if (!parent[i] || i == from || used[i] || depth[i] < 1 || depth[i] > 6)
				continue;
			float d = Dist(g_wps.wp[i].origin, g_wps.wp[dest].origin);
			if (d > here - 48.0f)
				continue;
			if (!best || d < bd - 0.5f || (d <= bd + 0.5f && depth[i] < bdepth)) {
				best = i;
				bd = d;
				bdepth = depth[i];
			}
		}
		if (!best)
			return 0;
		int hop = best, guard = 0;
		while (parent[hop] != from && parent[hop] > 0 && guard++ < 8)
			hop = parent[hop];
		float hd = Dist(g_wps.wp[hop].origin, g_wps.wp[dest].origin);
		/* do not step back onto a node farther from the destination than the one just left. */
		if (hop < 1 || hop == from || hop == deny || (hop == back && hd > here))
			used[best] = 1;
		else
			return hop;
	}
}

static bool DestRefused(Bot *b, int w)
{
	return w == b->refuse_dest && level.time < b->refuse_until;
}

/* Butcher on 74, Silencer on 156, Defender on 2: the node stays, the body shuttles, and the
   distance to dest_wp never improves. Step onto a link that does. */
static void LeaveStaleLink(Bot *b, edict_t *ent, bool now)
{
	if (b->common_infected && b->common_following_route)
		return;
	if ((b->enemy && !(b->common_infected && b->common_following_route)) ||
	    b->cur_wp < 1 || b->cur_wp > g_wps.count || b->dest_wp < 1 || b->cur_wp == b->dest_wp)
		return;
	int kind = g_wps.wp[b->cur_wp].kind;
	if (kind == WPK_LADDER_TOP || kind == WPK_LADDER_BOTTOM || kind == WPK_ELEVATOR)
		return;
	int slot = (int)(ent - g_edicts);
	if (slot < 0 || slot >= 64)
		return;
	static int held_dest[64];
	static float held_best[64], held_since[64];
	/* standing on the destination while the goal node is still the previous one. */
	if (Dist(ent->s.origin, g_wps.wp[b->dest_wp].origin) <= 64.0f) {
		b->cur_wp = b->dest_wp;
		b->wp_deadline = level.time + 30.0f;
		b->wp_hold_until = level.time;
		held_dest[slot] = b->dest_wp;
		held_best[slot] = 0;
		held_since[slot] = level.time;
		return;
	}
	float node = Dist(g_wps.wp[b->cur_wp].origin, g_wps.wp[b->dest_wp].origin);
	if (held_dest[slot] != b->dest_wp) {
		held_dest[slot] = b->dest_wp;
		held_best[slot] = node;
		held_since[slot] = level.time;
		return;
	}
	/* the clock is the waypoint's distance, not the body's. A new node refreshes it
	   only when that node is at least 48 closer. A shuttle does not. */
	if (node <= held_best[slot] - 48.0f) {
		held_best[slot] = node;
		held_since[slot] = level.time;
		return;
	}
	if (!now && level.time - held_since[slot] < 3.0f)
		return;
	int deny = level.time < b->avoid_until ? b->avoid_wp : 0;
	int alt = FirstHopCloser(b->cur_wp, b->dest_wp, deny, b->prev_wp);
	if (alt < 1) {
		b->refuse_dest = b->dest_wp;
		b->refuse_until = level.time + 8.0f;
		b->dest_wp = 0;
		held_dest[slot] = 0;
		return;
	}
	b->avoid_wp = b->cur_wp;
	b->avoid_until = level.time + 8.0f;
	b->prev_wp = b->cur_wp;
	b->last_wp = alt;
	b->cur_wp = alt;
	b->wp_deadline = level.time + 30.0f;
	b->wp_hold_until = level.time + 0.25f;
	b->route.dest = 0;
	held_dest[slot] = b->dest_wp;
	float stepped = Dist(g_wps.wp[alt].origin, g_wps.wp[b->dest_wp].origin);
	if (stepped <= held_best[slot] - 48.0f)
		held_best[slot] = stepped;
	held_since[slot] = level.time;
}

static bool FollowWaypoints(Bot *b, edict_t *ent)
{
	if (g_wps.roam || g_wps.count < 1)
		return false;
	const BotPersonality &P = BotP(b);
	DropCurrentIfLost(b, ent);
	if (!b->cur_wp)
		PickCurrentWaypoint(b, ent);
	if (!b->cur_wp)
		return false;
	BotMode_Objectives(b, ent);
	if (P.intelligence >= 3 && !g_danger.empty()) {
		/* walk away from the danger: towards the neighbouring waypoint farther from it (UNVERIFIED sense) */
		edict_t *dz = g_danger.front().ent;
		if (dz && dz->inuse) {
			int c = b->cur_wp;
			float dp = c < g_wps.count ? Dist(g_wps.wp[c + 1].origin, dz->s.origin) : -1;
			float dm = c > 1 ? Dist(g_wps.wp[c - 1].origin, dz->s.origin) : -1;
			b->walk_dir = dp >= dm ? 1 : -1;
		}
	} else if (bot_wppref && bot_wppref->value && P.intelligence >= 4 && !b->dest_wp) {
		int h = HotSpot(b, ent);
		if (h && !DestRefused(b, h)) {
			b->dest_wp = h;
			VectorCopy(g_wps.wp[h].origin, b->dest_origin);
		}
	}
	const BotWaypoint &w = g_wps.wp[b->cur_wp];
	/* 30 left him circling a node he could not stand on: the closest he got was about 40.
	   A pass within 64 counts, and the hold keeps the neighbour from flipping the same think. */
	float reach = w.kind == WPK_LADDER_BOTTOM ? 48.0f :
	              (b->common_infected && b->common_following_route ? 48.0f : 64.0f);
	float dx = ent->s.origin[0] - w.origin[0], dy = ent->s.origin[1] - w.origin[1];
	/* a ladder bottom is arrived by its footprint. The 5-unit 3D test never fired: they jitter a few
	   units off the point, and the moment they rise the 3D distance leaves the test for good. */
	float here = w.kind == WPK_LADDER_BOTTOM ? sqrtf(dx * dx + dy * dy) : Dist(ent->s.origin, w.origin);
	/* A failed next edge is not a new move order. Keep looking at the
	 * survivor between retries instead of sprinting back over the node. */
	if (b->common_wait_wp) {
		if (level.time < b->wp_hold_until && b->common_wait_wp == b->cur_wp && here < reach &&
		    b->common_infected && b->common_following_route && b->common_state == CI_CHASE &&
		    ent->groundentity && b->enemy && b->enemy->s.origin[2] > ent->s.origin[2] + 40)
			return true;
		b->common_wait_wp = 0;
	}
	float faced = fabsf(AngleNorm180(YawTo(ent->s.origin, w.origin) - b->view_yaw));
	/* coasting through the radius while looking elsewhere hands him a node behind his
	   slide, and he spins. Advance when he is actually heading there, or once he has stopped. */
	/* a fast pass used to miss this test, so he slid past the node, stopped, and turned
	   around. Consume it while he is still looking at it. The hold stops the neighbour flip. */
	/* on the node the direction to its centre is noise, so a facing test held him there. */
	/* A sprint can cross the node before the anti-flip hold expires. At the
	 * centre the bearing is noise; beyond it steering back reverses the run.
	 * Only release ordinary transit nodes. RouteNext still checks the hull. */
	bool passed = false;
	if (level.time < b->wp_hold_until && here < 16.0f && b->common_infected &&
	    b->common_following_route && b->common_state == CI_CHASE && ent->groundentity &&
	    b->dest_wp && b->cur_wp != b->dest_wp && w.kind == WPK_STANDARD) {
		static cvar_t *overrun = gi.cvar("om_survival_common_overrun", "0", 0);
		const float *v = ent->velocity;
		passed = overrun->value && v[0] * v[0] + v[1] * v[1] > 100.0f * 100.0f &&
		         (here < 4.0f || dx * v[0] + dy * v[1] > 0.0f);
	}
	if (here < reach && (level.time >= b->wp_hold_until || passed) &&
	    (b->common_infected && b->common_following_route ? true : (here < 40.0f || faced < 100.0f))) {
		if (w.kind == WPK_JUMP)
			b->jump_until = level.time + 1.0f;
		b->left_jump_wp = w.kind == WPK_JUMP; /* SPEC-AMEND-005 G5.6 */
		int c = b->cur_wp;
		if (b->dest_wp == c)
			b->dest_wp = 0;
		int next = b->dest_wp ? RouteNext(b, ent, c) : RoamNext(b, c);
		if (next == b->avoid_wp && level.time < b->avoid_until)
			next = SameFloorLink(c, ent, next);
		/* already on the node and the route's next step is that same node: refreshing the
		   deadline here is the orbit. Leave the link now. */
		if (next == c) {
			LeaveStaleLink(b, ent, true);
			if (b->cur_wp == c)
				return true;
		} else if (next <= 0) {
			/* A hull-safe route can have no admissible next edge at the
			 * current node. Keep the node and its destination: clearing cur_wp
			 * makes the next think re-pick the same node and creates a visible
			 * stop/restart loop at stairs and ledges. */
			b->wp_hold_until = level.time + 0.25f;
			static cvar_t *perch = gi.cvar("om_survival_common_perch", "0", 0);
			if (perch->value && b->common_infected && b->common_following_route && b->dest_wp &&
			    w.kind == WPK_STANDARD && b->enemy && b->enemy->s.origin[2] > ent->s.origin[2] + 40)
				b->common_wait_wp = c;
			return true;
		} else {
		/* a bot that stays at the reached waypoint (no route, or roaming turned back) keeps its last-waypoint record,
		 * which the per-think refresh moves among the neighbours (black box, F5: the original's bot_wp_botroute shows
		 * a hovering bot "near" 95, 96, 97 alternately while it stays at 96) */
		if (next != c) {
			b->prev_wp = c;
			b->last_wp = c;
		}
		b->cur_wp = next;
		b->wp_deadline = level.time + 30;
		/* the next node is often still inside this arrival radius. A long pause let a
		   full run pass the node and turn around. One think is enough to stop the flip. */
		b->wp_hold_until = level.time + 0.25f;
		}
	}
	if (!b->cur_wp)
		return false;
	LeaveStaleLink(b, ent, false);
	if (!b->cur_wp)
		return false;
	const BotWaypoint &cw = g_wps.wp[b->cur_wp];
	float remaining = b->wp_deadline - level.time;
	/* SPEC-741 13.5 with SPEC-AMEND-005 G5.6: 10 < remaining < 29 (both strict); "the waypoint is a jump waypoint" =
	 * the waypoint just reached (the one the bot is leaving) was kind 2 */
	if (remaining > 10 && remaining < 29) {
		/* remaining < 15 used to jump for five seconds on a plain waypoint: a hop in place. Jump a
		   jump pad, the pad just left, or a real obstacle. */
		bool jump = NeedsJump(ent, cw.origin) || b->left_jump_wp || (cw.kind == WPK_JUMP && remaining < 26);
		if (jump)
			b->jump_until = level.time + 1.0f;
		else if (level.time >= b->jump_until)
			SideStepWalls(b, ent);
	} else if (remaining < 0 && !b->enemy) {
		b->cur_wp = 0;
		return true; /* stands */
	}
	/* elevators */
	if (cw.kind == WPK_ELEVATOR && !MoverPresent(b->cur_wp)) {
		if (!b->enemy) {
			b->view_pitch = 0;
			TurnTowards(b, YawTo(ent->s.origin, cw.origin));
		}
		bool other = false;
		for (int i = 1; i <= game.maxclients; i++)
			if (g_bots[i].inuse && &g_bots[i] != b && g_bots[i].cur_wp == b->cur_wp &&
			    Dist(g_edicts[i].s.origin, cw.origin) < 256)
				other = true;
		if (other || Dist(ent->s.origin, cw.origin) < 128)
			b->fwd = -BotMax();
		return true;
	}
	if (cw.kind == WPK_LADDER_TOP && b->prev_wp >= 1 && g_wps.wp[b->prev_wp].kind == WPK_LADDER_BOTTOM) {
		TurnTowards(b, YawTo(ent->s.origin, cw.origin));
		/* a ladder climbs only when the view looks up, or jump is held. Pitch stayed level and up
		   was forced off, so they walked into the ladder and stood. */
		b->view_pitch = -25;
		b->fwd = BotMax();
		b->up = 0;
		return true;
	}
	if (cw.kind == WPK_LADDER_BOTTOM && b->prev_wp >= 1 && g_wps.wp[b->prev_wp].kind == WPK_LADDER_TOP) {
		TurnTowards(b, YawTo(ent->s.origin, cw.origin));
		b->view_pitch = 25;
		b->fwd = BotMax();
		b->up = 0;
		return true;
	}
	if (!b->enemy || (b->common_infected && b->common_following_route)) {
		b->view_pitch = 0;
		float route_yaw = YawTo(ent->s.origin, cw.origin);
		if (b->common_infected && b->common_following_route)
			b->view_yaw = route_yaw;
		else
			TurnTowards(b, route_yaw);
		MoveWindows(b, ent->s.origin, cw.origin,
		            (b->common_infected && b->common_following_route) ? 90.0f : 45.0f);
		if (b->common_infected && b->common_following_route) {
			/* Never reverse away from a validated route edge. Turn in place
			 * until the next forward step is visible to the hull. */
			if (b->fwd < 0)
				b->fwd = 0;
		}
		RunTactic(b, ent);
	} else if (BodyBlocked(ent, YawTo(ent->s.origin, b->enemy->s.origin))) {
		/* the shot line may be open and the walk is not. Face the route until it is. */
		b->view_pitch = 0;
		TurnTowards(b, YawTo(ent->s.origin, cw.origin));
		MoveWindows(b, ent->s.origin, cw.origin, 45);
	} else {
		Aim(b, ent, b->enemy);
		GrenadeRule(b, ent);
		Fire(b, ent, b->enemy);
		MoveWindows(b, ent->s.origin, cw.origin, 90);
	}
	if (b->fwd > 0 && JumpableObstacle(ent, b->view_yaw))
		b->jump_until = level.time + 0.1f;
	/* wave zombies do not shuffle at a curb: hop it as soon as it is
	 * jumpable, at full run — a slow shamble cannot clear the top */
	if (b->survival_zombie && level.time >= b->jump_until &&
	    JumpableObstacle(ent, YawTo(ent->s.origin, cw.origin))) {
		b->jump_until = level.time + 0.6f;
		b->fwd = BotMax();
	}
	/* L4D climb: a wall too high to hop gets scaled. The zombie plays the
	 * ladder-up sequence at the wall, then pops onto the checked lip in one
	 * step (per-frame nudges destabilized the pmove trace) */
	if (b->survival_zombie && !b->survival_climb_top && !CommonMantleEnabled(b)) {
		if (b->survival_climb_until > level.time) {
			if (b->survival_climb_until - level.time <= 0.15f) {
				/* final tick: land on the lip if it is still free */
				if (!HullBlocked(ent, ent->s.origin, b->survival_climb_land)) {
					VectorCopy(b->survival_climb_land, ent->s.origin);
					VectorClear(ent->velocity);
					for (int i = 0; i < 3; i++) {
						ent->client->ps.pmove.origin[i] = (short)(ent->s.origin[i] * 8);
						ent->client->ps.pmove.velocity[i] = 0;
					}
					gi.linkentity(ent);
				}
				b->survival_climb_until = 0;
			}
			b->fwd = 0;
			b->side = 0;
			b->buttons = 0;
			return true;
		}
		if (b->fwd > 0 && level.time >= b->survival_climb_cool &&
		    gi.cvar("om_survival_climb", "1", 0)->value &&
		    !JumpableObstacle(ent, YawTo(ent->s.origin, cw.origin))) {
			int top = ClimbableWall(ent, YawTo(ent->s.origin, cw.origin));
			if (top > 0) {
				DirPoint(ent, YawTo(ent->s.origin, cw.origin), 48, (float)top, b->survival_climb_land);
				b->survival_climb_until = level.time + 0.6f + top / 90.0f;
				b->survival_climb_cool = level.time + 8.0f;
				PModel_SurvivalClimb(ent, b->survival_climb_until - level.time);
				if (gix.cvar_value("om_botdebug"))
					gi.dprintf("CLIMB %s top %d org %.0f %.0f %.0f\n",
					           ent->client->pers.netname, top,
					           ent->s.origin[0], ent->s.origin[1], ent->s.origin[2]);
			}
		}
	}
	if (cw.kind == WPK_CROUCH)
		b->crouch_wp = 1;
	LeaveAWall(b, ent);
	return true;
}

//==========================================================================================
// last-sighting chase (8)

static bool Chase(Bot *b, edict_t *ent)
{
	if (!b->chase_stage)
		return false;
	if (level.time > b->chase_until) {
		b->chase_stage = 0;
		return false;
	}
	const float *t = b->chase_stage == 1 ? b->last_fight_pos : b->enemy_last_pos;
	if (Dist(ent->s.origin, t) < 30) {
		if (b->chase_stage == 1)
			b->chase_stage = 2;
		else {
			b->chase_stage = 0;
			return false;
		}
		t = b->enemy_last_pos;
	}
	vec3_t p;
	DirPoint(ent, b->view_yaw, 150, 0, p);
	if (!BlockedLine(ent, ent->s.origin, p) && BadFloor(ent, p)) {
		b->chase_stage = 0;
		return true; /* the way drops off: stand */
	}
	b->view_pitch = 0;
	TurnTowards(b, YawTo(ent->s.origin, t));
	MoveWindows(b, ent->s.origin, t, 45);
	if (b->fwd > 0 && JumpableObstacle(ent, b->view_yaw))
		b->jump_until = level.time + 0.1f;
	return false;
}

//==========================================================================================
// roam mode (11)

static void Roam(Bot *b, edict_t *ent)
{
	b->view_pitch = 0;
	vec3_t p;
	DirPoint(ent, b->view_yaw, 36, 0, p);
	/* side rays in a corridor are always blocked, so every heading counted as a wall and he spun. */
	bool unsafe = BlockedLine(ent, ent->s.origin, p) || BadFloor(ent, p);
	bool step = WalkableStep(ent, b->view_yaw);
	bool hop = !step && JumpableObstacle(ent, b->view_yaw);
	if (unsafe && !step && !hop) {
		/* a new heading every frame is a spin. Turn to one and hold it before trying another. */
		b->fwd = 0;
		b->side = 0;
		if (level.time >= b->strafe_switch) {
			b->yaw_goal = anglemod(b->view_yaw + (gix.irand(0, 1) ? 90.0f : -90.0f));
			b->strafe_switch = level.time + 0.7f;
		}
		TurnTowards(b, b->yaw_goal);
	} else {
		b->strafe_switch = 0;
		b->yaw_goal = b->view_yaw;
		b->fwd = BotMax();
		if (hop)
			b->jump_until = level.time + 0.1f;
	}
}

//==========================================================================================
// the use probe (SPEC-760 B3.8 selection without using)

static edict_t *UseProbe(edict_t *ent)
{
	vec3_t eye, mins, maxs, fwd, flat;
	edict_t *list[1024];
	Eye(ent, eye);
	for (int i = 0; i < 3; i++) {
		mins[i] = eye[i] - 16;
		maxs[i] = eye[i] + 16;
	}
	int n = gi.BoxEdicts(mins, maxs, list, 1024, 2);
	for (int i = 0; i < n; i++)
		if (list[i]->inuse && list[i]->plUse && list[i]->classname && strstr(list[i]->classname, "trigger"))
			return list[i];
	vec3_t ang = {0, ent->client ? ent->client->v_angle[YAW] : ent->s.angles[YAW], 0};
	AngleVectors(ang, fwd, NULL, NULL);
	VectorCopy(fwd, flat);
	for (int i = 0; i < 3; i++) {
		mins[i] = eye[i] - 80;
		maxs[i] = eye[i] + 80;
	}
	n = gi.BoxEdicts(mins, maxs, list, 1024, 1);
	edict_t *best = NULL;
	float bestdot = 0.2f;
	for (int i = 0; i < n; i++) {
		edict_t *e = list[i];
		if (!e->inuse || !e->plUse || e == ent)
			continue;
		vec3_t c, d;
		for (int j = 0; j < 3; j++)
			c[j] = (e->absmin[j] + e->absmax[j]) * 0.5f;
		VectorSubtract(c, eye, d);
		if (VectorLength(d) > 80)
			continue;
		d[2] = 0;
		VectorNormalize(d);
		float dot = DotProduct(d, flat);
		if (dot < bestdot)
			continue;
		trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, c, ent, MASK_PLAYERSOLID);
		if (tr.fraction < 1.0f && tr.ent != e)
			continue;
		best = e;
		bestdot = dot;
	}
	if (best)
		return best;
	vec3_t end;
	AngleVectors(ent->client ? ent->client->v_angle : ent->s.angles, fwd, NULL, NULL);
	VectorMA(eye, 75, fwd, end);
	trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, ent, MASK_PLAYERSOLID);
	if (tr.ent && tr.ent != g_edicts && tr.ent->plUse)
		return tr.ent;
	return NULL;
}

//==========================================================================================
// command finalization (11)

/* Fist in the corner with cur_wp 0: forward is asked, speed stays under 40, and the
   same origin comes back. A ladder or a door is a wait, not this. Turn and take a real node. */
static void RecoverCorner(Bot *b, edict_t *ent)
{
	if (b->enemy || b->cur_wp || b->fwd <= 0)
		return;
	int slot = (int)(ent - g_edicts);
	if (slot < 0 || slot >= 64)
		return;
	float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
	static int have[64];
	static float sx[64], sy[64], since[64];
	if (have[slot]) {
		float dx = ent->s.origin[0] - sx[slot], dy = ent->s.origin[1] - sy[slot];
		if (dx * dx + dy * dy > 128.0f * 128.0f)
			have[slot] = 0;
	}
	if (spd >= 40.0f)
		return;
	vec3_t end;
	DirPoint(ent, b->view_yaw, 24, 0, end);
	trace_t wall = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
	if (wall.contents & CONTENTS_LADDER)
		return;
	if (level.time < b->door_pause_until || DoorAhead(ent, b->view_yaw))
		return;
	if (!have[slot]) {
		have[slot] = 1;
		sx[slot] = ent->s.origin[0];
		sy[slot] = ent->s.origin[1];
		since[slot] = level.time;
		return;
	}
	float dx = ent->s.origin[0] - sx[slot], dy = ent->s.origin[1] - sy[slot];
	if (dx * dx + dy * dy > 32.0f * 32.0f) {
		sx[slot] = ent->s.origin[0];
		sy[slot] = ent->s.origin[1];
		since[slot] = level.time;
		return;
	}
	if (level.time - since[slot] < 0.3f)
		return;
	float yaw = b->view_yaw + 180.0f;
	vec3_t from, to;
	VectorCopy(ent->s.origin, from);
	from[2] += 18;
	DirPoint(ent, yaw, 40, 18, to);
	trace_t tr = gi.trace(from, ent->mins, ent->maxs, to, ent, MASK_PLAYERSOLID);
	if (tr.startsolid || tr.fraction < 1.0f) {
		yaw = b->view_yaw + 90.0f;
		DirPoint(ent, yaw, 40, 18, to);
		tr = gi.trace(from, ent->mins, ent->maxs, to, ent, MASK_PLAYERSOLID);
		if (tr.startsolid || tr.fraction < 1.0f)
			yaw = b->view_yaw - 90.0f;
	}
	int node = 0;
	float bd = 0;
	for (int i = 1; i <= g_wps.count; i++) {
		float ad = fabsf(AngleNorm180(YawTo(ent->s.origin, g_wps.wp[i].origin) - yaw));
		if (ad > 70.0f)
			continue;
		float dist = Dist(ent->s.origin, g_wps.wp[i].origin);
		if (dist < 24.0f || dist > 400.0f)
			continue;
		if (!node || dist < bd) {
			node = i;
			bd = dist;
		}
	}
	if (!node)
		node = BotWp_Nearest(ent->s.origin, 400.0f, false, ent, false);
	if (node < 1)
		return;
	b->view_yaw = yaw;
	b->cur_wp = node;
	b->wp_deadline = level.time + 30.0f;
	b->wp_hold_until = level.time + 0.5f;
	b->fwd = BotMax();
	have[slot] = 0;
}

static bool CommonNavEnabled()
{
	static cvar_t *nav = gi.cvar("om_survival_common_nav", "0", 0);
	return nav->value != 0;
}

static bool CommonPackEnabled()
{
	static cvar_t *pack = gi.cvar("om_survival_common_pack", "0", 0);
	return pack->value && CommonNavEnabled() && game.maxclients > MAX_NET_CLIENTS;
}

/* The aligned landing and rear-rank detours can put small groups on
 * the same stair approach. Count live bodies, not reserved slots. */
static bool CommonCrowdSize()
{
	static cvar_t *minimum = gi.cvar("om_survival_common_crowd_min", "0", 0);
	if (minimum->value <= 1)
		return true;
	int living = 0;
	for (int n = game.maxclients; n > 0; --n) {
		const Bot &peer = g_bots[n];
		if (peer.inuse && peer.common_infected && Alive(g_edicts + n) && ++living >= minimum->value)
			return true;
	}
	return false;
}

static bool CommonRallyEnabled()
{
	static cvar_t *rally = gi.cvar("om_survival_common_rally", "0", 0);
	return rally->value && CommonPackEnabled();
}

/* Sharing the approach after the first shriek need not enable melee calls. */
static bool CommonShareApproach()
{
	static cvar_t *share = gi.cvar("om_survival_common_share", "0", 0);
	return CommonRallyEnabled() || (share->value && CommonPackEnabled());
}

static bool CommonReach(edict_t *ent, const vec3_t from, const vec3_t to);
static bool CommonMantleSupport(edict_t *ent, const vec3_t pos);
static bool CommonOutsideContact(float distance);

/* Between strings the fighter pursues immediately but still occupies
 * the same shoulder until the strike line or range is lost. */
static int CommonPackState(const Bot *b)
{
	return b->common_state == CI_CHASE && b->common_front ? CI_ATTACK : b->common_state;
}

/* Find the end of a stalled file along a wall. The second attacker
 * cannot round the victim until the first one moves beyond centre.
 * Centre rays identify neighbours, never clearance for movement. */
static bool CommonWallFile(Bot *b, edict_t *ent, const vec3_t normal, const vec3_t right, int dir)
{
	edict_t *line[3] = {ent};
	vec3_t end;
	float width = ent->maxs[0] - ent->mins[0];
	for (int i = 1; i <= 2; ++i) {
		edict_t *from = line[i - 1];
		VectorMA(from->s.origin, -dir * (i == 1 ? width : ent->maxs[0] + 4), right, end);
		trace_t tr = gi.trace(from->s.origin, NULL, NULL, end, from, MASK_PLAYERSOLID);
		const Bot *peer = !tr.startsolid && tr.fraction < 1 ? BotFor(tr.ent) : NULL;
		if (!peer || !peer->common_infected || peer->common_target != b->common_target || !Alive(tr.ent) ||
		    peer->common_left || peer->pack_left || !tr.ent->groundentity || HDist(tr.ent->velocity, vec3_origin) >= 10 ||
		    fabsf(tr.ent->s.origin[2] - ent->s.origin[2]) > 1 ||
		    (i == 1 && CommonPackState(peer) != CI_ATTACK) ||
		    CommonOutsideContact(Dist(tr.ent->s.origin, b->common_target->s.origin)) != (i == 2))
			return false;
		line[i] = tr.ent;
	}
	VectorMA(ent->s.origin, width, normal, end);
	trace_t wall = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
	if (wall.startsolid || wall.fraction == 1 || wall.ent != g_edicts)
		return false;
	VectorMA(ent->s.origin, 36 * dir, right, end);
	trace_t step = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
	if (step.startsolid || step.fraction < 1 || !CommonReach(ent, ent->s.origin, end))
		return false;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CI_ENCIRCLE ent %d t %.2f mid %d rear %d\n", G_EdictNum(ent), level.time,
		           G_EdictNum(line[1]), G_EdictNum(line[2]));
	return true;
}

/* A stationary front rank can seal a doorway. When another infected is
 * pressing from behind, free the wall-side shoulder of the victim, once.
 * Keep facing the victim and never move either actor outside PMove. */
static int CommonShoulder(Bot *b, edict_t *ent, const vec3_t normal)
{
	static cvar_t *pressure = gi.cvar("om_survival_common_pressure", "0", 0);
	static cvar_t *fan = gi.cvar("om_survival_common_fan", "0", 0);
	static cvar_t *lane = gi.cvar("om_survival_common_lane", "0", 0);
	/* Keep the direction in the sign. A wall-side fighter can end up
	 * in the centre, screening a second pursuer. Allow one split there. */
	enum { WALL_STEP = 1, FINISH_SPLIT, SHIFT_DONE, SEATED, OUTER, FILE_TURN, FILE_DONE };
	static cvar_t *room = gi.cvar("om_survival_common_make_room", "0", 0);
	static cvar_t *encircle = gi.cvar("om_survival_common_encircle", "0", 0);
	bool circle = room->value && encircle->value;
	bool seated = circle && (b->pack_shift == SEATED || b->pack_shift == FILE_TURN);
	bool turned = room->value && b->pack_shift == SHIFT_DONE;
	bool finish = fan->value && abs(b->pack_shift) == FINISH_SPLIT;
	bool fromWall = fan->value && abs(b->pack_shift) == WALL_STEP;
	if (!pressure->value || (b->pack_shift && !finish && !fromWall && !turned && !seated) || CommonPackState(b) != CI_ATTACK || !ent->groundentity ||
	    fabsf(normal[2]) > 0.1f || fabsf(ent->s.origin[2] - b->common_target->s.origin[2]) > 18)
		return 0;
	static cvar_t *split = gi.cvar("om_survival_common_split", "0", 0);
	static cvar_t *wall = gi.cvar("om_survival_common_wall_shoulder", "0", 0);
	static cvar_t *wedge = gi.cvar("om_survival_common_wedge", "0", 0);
	vec3_t right = {-normal[1], normal[0], 0}, offset;
	VectorSubtract(ent->s.origin, b->common_target->s.origin, offset);
	float lateral = DotProduct(offset, right);
	bool canYield = room->value && !b->common_strike_frame && !b->up && b->common_target->groundentity &&
	                fabsf(offset[2]) <= 1 && HDist(b->common_target->velocity, vec3_origin) < 10 &&
	                HDist(ent->velocity, vec3_origin) < 10 && level.time >= b->survival_limp_until &&
	                !(ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG)));
	/* Finish the turn once, only up to the leader's hull. Stopping on
	 * the near half of the face can still screen the last runner. */
	if (seated && b->pack_shift == FILE_TURN) {
		if (!canYield || fabsf(lateral) > ent->maxs[0])
			return 0;
		b->pack_shift = FILE_DONE;
		int dir = lateral < 0 ? 1 : -1;
		vec3_t centre;
		VectorMA(ent->s.origin, -lateral, right, centre);
		trace_t step = gi.trace(ent->s.origin, ent->mins, ent->maxs, centre, ent, MASK_PLAYERSOLID);
		const Bot *lead = !step.startsolid && step.fraction < 1 ? BotFor(step.ent) : NULL;
		if (lead && lead->pack_shift == OUTER && lead->common_target == b->common_target &&
		    HDist(step.endpos, ent->s.origin) > 1 && CommonReach(ent, ent->s.origin, step.endpos))
			return dir;
		return 0;
	}
	if (canYield && circle && (!b->pack_shift || seated) && fabsf(lateral) >= 1 && fabsf(lateral) <= ent->maxs[0]) {
		int dir = lateral < 0 ? -1 : 1;
		if (CommonWallFile(b, ent, normal, right, dir)) {
			b->pack_shift = OUTER;
			return dir;
		}
	}
	if (seated)
		return 0;
	/* After rounding a corner, slide across the next face once. A prior
	 * split may also leave us at a corner behind a file leader. */
	bool fileTurn = turned && circle && fabsf(lateral) > ent->maxs[0];
	if (turned && !fileTurn) {
		if (!canYield || fabsf(lateral) < 1 || fabsf(lateral) > ent->maxs[0])
			return 0;
		int dir = lateral < 0 ? 1 : -1;
		vec3_t edge;
		/* Identify the runner in our file, not an attacker touching the
		 * inside corner at the same distance. Movement still uses full hulls. */
		VectorMA(ent->s.origin, -(ent->maxs[0] + 4) * dir, right, edge);
		trace_t next = gi.trace(ent->s.origin, NULL, NULL, edge, ent, MASK_PLAYERSOLID);
		const Bot *peer = next.fraction < 1 && !next.startsolid ? BotFor(next.ent) : NULL;
		if (!peer || !peer->common_infected || peer->common_target != b->common_target ||
		    peer->common_left || peer->pack_left || !next.ent->groundentity || HDist(next.ent->velocity, vec3_origin) >= 10 ||
		    fabsf(next.ent->s.origin[2] - ent->s.origin[2]) > 1 ||
		    !CommonOutsideContact(Dist(next.ent->s.origin, b->common_target->s.origin)))
			return 0;
		VectorMA(ent->s.origin, ent->maxs[0] - ent->mins[0], normal, edge);
		trace_t back = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
		if (back.startsolid || back.fraction == 1 || back.ent != g_edicts)
			return 0;
		VectorMA(ent->s.origin, 36 * dir, right, edge);
		trace_t clear = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
		if (clear.startsolid || clear.fraction < 1 || !CommonReach(ent, ent->s.origin, edge))
			return 0;
		b->pack_shift = SEATED;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_ROOM ent %d t %.2f rear %d across %.2f\n", G_EdictNum(ent), level.time, G_EdictNum(next.ent), lateral);
		return dir;
	}
	/* A single sidestep can stop just short of a hull width. Finish
	 * the split once, still facing the victim, on supported floor. */
	if (finish) {
		if (lane->value && b->common_strike_frame)
			return 0;
		int dir = b->pack_shift / FINISH_SPLIT;
		b->pack_shift = SHIFT_DONE;
		float width = ent->maxs[0] - ent->mins[0];
		float moved = lateral * dir;
		if (moved < width * 0.5f || moved >= width || HDist(b->common_target->velocity, vec3_origin) >= 10)
			return 0;
		vec3_t to;
		VectorMA(ent->s.origin, dir * width, right, to);
		trace_t side = gi.trace(ent->s.origin, ent->mins, ent->maxs, to, ent, MASK_PLAYERSOLID);
		if (side.startsolid || side.fraction < 0.5f || (side.fraction < 1 && side.ent != g_edicts))
			return 0;
		return CommonReach(ent, ent->s.origin, side.endpos) ? dir : 0;
	}
	bool centred = fabsf(lateral) < ent->maxs[0] * 0.5f;
	if (fromWall && !centred)
		return 0;
	if (centred && ((!split->value && !wall->value && !wedge->value) || HDist(b->common_target->velocity, vec3_origin) >= 10))
		return 0;
	int sign = lateral < 0 ? 1 : -1;
	vec3_t rear, start, edge;
	VectorCopy(ent->s.origin, start);
	/* A rider can stand directly on the front rank. Raising the hull
	 * would start the contact probe inside that client. */
	if (!centred)
		start[2] += 1;
	VectorMA(start, 48, normal, rear);
	trace_t tr = gi.trace(start, ent->mins, ent->maxs, rear, ent, MASK_PLAYERSOLID);
	Bot *follower = tr.fraction < 1 && !tr.startsolid ? BotFor(tr.ent) : NULL;
	/* A clear swipe ray can put the rear runner into ATTACK even when
	 * its hull is still pinned. A wall may rule out a full shoulder step
	 * but leave enough space to round the victim onto the adjacent face. */
	if (canYield && (!b->pack_shift || fileTurn) && fabsf(lateral) >= ent->maxs[0] &&
	    follower && follower->common_infected && follower->common_target == b->common_target &&
	    !follower->pack_left && !follower->common_left && tr.fraction * 48 <= 4 &&
	    tr.ent->groundentity && HDist(tr.ent->velocity, vec3_origin) < 10 &&
	    fabsf(tr.ent->s.origin[2] - ent->s.origin[2]) <= 1 &&
	    CommonOutsideContact(Dist(tr.ent->s.origin, b->common_target->s.origin))) {
		VectorMA(ent->s.origin, -36 * sign, right, edge);
		trace_t side = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
		float clearance = ent->maxs[0] - b->common_target->mins[0] + 0.5f;
		if (!side.startsolid && side.fraction < 1 && side.ent == g_edicts &&
		    fabsf(lateral) + side.fraction * 36 >= clearance && CommonReach(ent, ent->s.origin, side.endpos)) {
			vec3_t corner;
			VectorMA(ent->s.origin, -sign * (clearance - fabsf(lateral)), right, corner);
			VectorMA(corner, -DotProduct(offset, normal), normal, edge);
			trace_t turn = gi.trace(corner, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
			/* The leader may still cover the centre by a few units. The
			 * whole hull only needs to reach the inner half of this face. */
			const Bot *lead = circle && !turn.startsolid && turn.fraction < 1 ? BotFor(turn.ent) : NULL;
			bool follow = lead && lead->pack_shift == OUTER && lead->common_target == b->common_target &&
			              Alive(turn.ent) && turn.ent->groundentity && HDist(turn.endpos, edge) <= ent->maxs[0];
			if (!turn.startsolid && (follow || (!fileTurn && turn.fraction == 1)) && CommonReach(ent, corner, follow ? turn.endpos : edge)) {
				b->pack_shift = follow ? FILE_TURN : SHIFT_DONE;
				if (gix.cvar_value("om_botdebug") >= 4)
					gi.dprintf("CI_ROOM ent %d t %.2f rear %d lateral %.2f free %.2f\n", G_EdictNum(ent),
					           level.time, G_EdictNum(tr.ent), lateral, side.fraction * 36);
				return -sign;
			}
		}
	}
	if (fileTurn || (fromWall && !follower))
		return 0;
	/* A pursuer wedged between two attackers touches the side of one
	 * and the back of the other. Slide along the victim's face away from
	 * the pursuer; at the centre either side can have a neighbour. */
	bool pinned = false;
	bool rounding = false;
	/* Once one shoulder rounds the corner the follower can see the
	 * target but be wedged against the other fighter's inside elbow.
	 * Check that side, then verify the second blocker straight ahead. */
	bool inside = lane->value && wall->value && !centred && !b->common_strike_frame &&
	              (!follower || tr.fraction * 48 > 4) && HDist(ent->velocity, vec3_origin) < 10;
	if ((inside || (wedge->value && !follower)) && HDist(b->common_target->velocity, vec3_origin) < 10) {
		if (inside)
			sign = -sign;
		VectorMA(start, -4 * sign, right, edge);
		tr = gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
		if (centred && tr.fraction == 1 && !tr.startsolid) {
			sign = -sign;
			VectorMA(start, -4 * sign, right, edge);
			tr = gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
		}
		follower = tr.fraction < 1 && !tr.startsolid ? BotFor(tr.ent) : NULL;
		if (!follower || !follower->common_infected || follower->common_target != b->common_target ||
		    follower->common_left || follower->pack_left ||
		    !tr.ent->groundentity || HDist(tr.ent->velocity, vec3_origin) >= 10)
			return 0;
		if (inside) {
			if (CommonPackState(follower) != CI_ATTACK || follower->common_strike_frame ||
			    !CommonOutsideContact(Dist(tr.ent->s.origin, b->common_target->s.origin)))
				return 0;
		} else if (CommonPackState(follower) != CI_CHASE)
			return 0;
		VectorMA(tr.ent->s.origin, -4, normal, edge);
		trace_t front = gi.trace(tr.ent->s.origin, tr.ent->mins, tr.ent->maxs, edge, tr.ent, MASK_PLAYERSOLID);
		const Bot *other = front.fraction < 1 && !front.startsolid ? BotFor(front.ent) : NULL;
		if (!other || other == b || other->common_target != b->common_target || CommonPackState(other) != CI_ATTACK)
			return 0;
		pinned = true;
	}
	if (!follower || !follower->common_infected || follower->common_target != b->common_target)
		return 0;
	if (!pinned && wall->value && CommonPackState(follower) == CI_CHASE && !follower->pack_left && !follower->common_left &&
	    tr.fraction * 48 <= 4 && tr.ent->groundentity && HDist(tr.ent->velocity, vec3_origin) < 10 &&
	    HDist(b->common_target->velocity, vec3_origin) < 10) {
		/* A wall can leave less than one body width on the follower's
		 * side. Yield the open shoulder instead of pushing into the wall. */
		for (int dir = -1; dir <= 1; dir += 2) {
			VectorMA(start, 32 * dir, right, edge);
			if (gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_DEADSOLID).fraction < 1) {
				sign = -dir;
				pinned = true;
				break;
			}
		}
		/* Two fighters touching the same face can screen the entire rear
		 * rank. Let the outside fighter round the free corner once. */
		static cvar_t *wrap = gi.cvar("om_survival_common_wrap", "0", 0);
		bool outside = lane->value ? !centred : wrap->value && fabsf(lateral) >= ent->maxs[0];
		if (outside && !pinned && HDist(ent->velocity, vec3_origin) < 10) {
			/* Shoulders need not touch to seal a file. Only look across a
			 * gap narrower than the blocked follower; keep the outward
			 * sweep and floor checks below unchanged. */
			float gap = lane->value ? tr.ent->maxs[0] - tr.ent->mins[0] : 4;
			VectorMA(start, gap * sign, right, edge);
			trace_t inner = gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
			const Bot *peer = inner.fraction < 1 && !inner.startsolid ? BotFor(inner.ent) : NULL;
			if (peer && CommonPackState(peer) == CI_ATTACK && peer->common_target == b->common_target) {
				/* Do not sidestep out of range during a committed swing. */
				if (lane->value && b->common_strike_frame)
					return 0;
				rounding = lane->value != 0;
				sign = -sign;
				pinned = true;
			}
		}
	}
	if (!pinned && centred) {
		/* Split the contact face only with a stalled pursuer. Cutting
		 * across a moving flanker would close the route behind us.
		 * After a wall step PMove can report residual sideways speed
		 * even with the follower pressed against our back. */
		if (!split->value || CommonPackState(follower) != CI_CHASE || follower->pack_left || follower->common_left ||
		    tr.fraction * 48 > 4 || !tr.ent->groundentity || HDist(tr.ent->velocity, vec3_origin) >= (fromWall ? 20 : 10))
			return 0;
		VectorSubtract(tr.ent->s.origin, b->common_target->s.origin, offset);
		sign = DotProduct(offset, right) < 0 ? 1 : -1;
		VectorMA(start, -36 * sign, right, edge);
		if (!CommonReach(ent, ent->s.origin, edge))
			return 0;
	} else if (!pinned) {
		VectorMA(start, -36 * sign, right, edge);
		if (gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_DEADSOLID).fraction == 1)
			return 0;
	}
	VectorMA(start, 36 * sign, right, edge);
	trace_t side = gi.trace(start, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
	if (side.startsolid)
		return 0;
	if (side.fraction < 1) {
		/* Half a hull of supported space at a wall can open the
		 * diagonal. Never shorten the sweep against another client. */
		if (!fan->value || !pinned || !centred || side.ent != g_edicts || side.fraction * 36 < ent->maxs[0])
			return 0;
		VectorCopy(side.endpos, edge);
	}
	if (!CommonReach(ent, ent->s.origin, edge))
		return 0;
	b->pack_shift = fan->value && centred ? (pinned ? SHIFT_DONE : FINISH_SPLIT * sign) : sign;
	if (fan->value && rounding)
		b->pack_shift = FINISH_SPLIT * sign;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CI_SHOULDER ent %d t %.2f at %s dir %d split %d follower %d\n", G_EdictNum(ent), level.time,
		           vtos(ent->s.origin), sign, (int)centred, G_EdictNum(tr.ent));
	return sign;
}

/* Follow the first landed swipe along the victim's box, not through it. */
static int CommonRake(Bot *b, edict_t *ent, const vec3_t normal)
{
	static cvar_t *rake = gi.cvar("om_survival_common_rake", "0", 0);
	static cvar_t *slip = gi.cvar("om_survival_common_slip", "0", 0);
	if (!rake->value || b->common_raked || b->pack_shift || !b->common_front ||
	    b->common_state != CI_ATTACK || b->common_attack_count != 1 || b->common_strike_frame ||
	    HDist(ent->velocity, vec3_origin) >= 10)
		return 0;
	b->common_raked = true;
	edict_t *target = b->common_target;
	if (!ent->groundentity || !target->groundentity || b->up || fabsf(normal[2]) > 0.1f ||
	    HDist(target->velocity, vec3_origin) >= 10 || fabsf(ent->s.origin[2] - target->s.origin[2]) > 4 ||
	    level.time < b->survival_climb_until || level.time < b->survival_limp_until ||
	    (ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG))))
		return 0;
	vec3_t right = {-normal[1], normal[0], 0}, offset;
	VectorSubtract(ent->s.origin, target->s.origin, offset);
	float lateral = DotProduct(offset, right);
	if (fabsf(lateral) > ent->maxs[0] || DotProduct(offset, normal) < ent->maxs[0])
		return 0;
	/* Reserve the shoulder for a runner two sprint ticks from the rear
	 * probe (32 contact + 48 probe + 2 x 30 travel, rounded up). */
	bool crowded = false, queued = false, peer = false;
	for (int i = 1; i <= game.maxclients; ++i) {
		const Bot *other = &g_bots[i];
		if (other == b || !other->inuse || !other->common_infected || !Alive(&g_edicts[i]))
			continue;
		float gap = Dist(g_edicts[i].s.origin, target->s.origin);
		if (gap >= 144)
			continue;
		if (!slip->value || other->common_target != target)
			return 0;
		crowded = true;
		if (gap <= 48 && CommonPackState(other) == CI_ATTACK)
			peer = true;
		if (gap <= 76 && CommonPackState(other) == CI_CHASE && !other->pack_left && !other->common_left)
			queued = true;
	}
	if (crowded && (!queued || !peer)) {
		/* The second rank may still be closing. Keep the one step in reserve. */
		b->common_raked = false;
		return 0;
	}
	int dir = fabsf(lateral) < 1 ? (G_EdictNum(ent) & 1 ? 1 : -1) : (lateral < 0 ? -1 : 1);
	vec3_t edge, down;
	if (crowded) {
		/* Against a wall the narrow strip behind the victim cannot fit
		 * a runner. Slide into it instead of sealing the open corner. */
		if (fabsf(lateral) < 1)
			return 0;
		dir = -dir;
		VectorMA(target->s.origin, dir * 24, right, edge);
		trace_t wall = gi.trace(target->s.origin, target->mins, target->maxs, edge, target, MASK_DEADSOLID);
		if (wall.startsolid || wall.fraction == 1 || wall.ent != g_edicts || fabsf(wall.plane.normal[2]) > 0.1f)
			return 0;
	}
	VectorMA(ent->s.origin, dir * 18, right, edge);
	trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
	if (tr.startsolid)
		return 0;
	if (tr.fraction < 1) {
		/* The wall may clip the follow-through. Require clearance past
		 * the victim's centre line and test support at the actual stop. */
		if (!crowded || tr.ent != g_edicts || tr.fraction * 18 < fabsf(lateral) + 1)
			return 0;
		VectorCopy(tr.endpos, edge);
	}
	VectorCopy(edge, down);
	down[2] += ent->mins[2] - 4;
	tr = gi.trace(edge, NULL, NULL, down, ent, MASK_DEADSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
	if (tr.startsolid || tr.fraction == 1 || tr.plane.normal[2] < 0.7f || (tr.contents & (CONTENTS_LAVA | CONTENTS_SLIME)))
		return 0;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("%s ent %d t %.2f at %s dir %d\n", crowded ? "CI_SLIP" : "CI_RAKE", G_EdictNum(ent), level.time,
		           vtos(ent->s.origin), dir);
	return dir;
}

/* A runner can see the victim between two attackers but be wedged
 * against both hulls. Back off the victim's face just enough to admit
 * the runner, without stepping out of striking distance or sight. */
static void CommonNotch(Bot *b, edict_t *ent, const vec3_t normal, float &fwd, float &side)
{
	static cvar_t *notch = gi.cvar("om_survival_common_notch", "0", 0);
	edict_t *target = b->common_target;
	if (!notch->value || !b->common_front || !target || !ent->groundentity || !target->groundentity ||
	    b->up || b->pack_left || b->common_left || b->common_strike_frame || b->common_raked ||
	    HDist(ent->velocity, vec3_origin) >= 10 || fabsf(normal[2]) > 0.1f ||
	    fabsf(ent->s.origin[2] - target->s.origin[2]) > 1 ||
	    HDist(target->velocity, vec3_origin) >= 10 || level.time < b->survival_limp_until ||
	    (ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG))))
		return;
	const int axis = fabsf(normal[0]) > 0.9f ? 0 : 1;
	const float width = ent->maxs[axis] - ent->mins[axis];
	const float offset = ent->s.origin[1 - axis] - target->s.origin[1 - axis];
	if (fabsf(offset) < width * 0.5f || fabsf(offset) >= width)
		return;
	auto planted = [&](edict_t *actor) {
		const Bot *peer = actor && actor->client ? BotFor(actor) : NULL;
		return peer && peer->common_infected && peer->common_target == target && peer->common_front &&
		       Alive(actor) && actor->groundentity && fabsf(actor->s.origin[2] - target->s.origin[2]) <= 1 &&
		       HDist(actor->velocity, vec3_origin) < 10;
	};
	vec3_t edge;
	VectorCopy(ent->s.origin, edge);
	edge[1 - axis] += offset > 0 ? 4 : -4;
	trace_t inside = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
	edict_t *rear = inside.ent;
	if (inside.startsolid || inside.fraction == 1 || !planted(rear) ||
	    !CommonOutsideContact(Dist(rear->s.origin, target->s.origin)))
		return;
	float gap = (rear->s.origin[axis] - target->s.origin[axis]) * normal[axis];
	if (gap <= 0 || gap > width * 0.25f)
		return;
	VectorMA(rear->s.origin, -4, normal, edge);
	trace_t other = gi.trace(rear->s.origin, rear->mins, rear->maxs, edge, rear, MASK_PLAYERSOLID);
	if (other.startsolid || other.fraction == 1 || !planted(other.ent) ||
	    CommonOutsideContact(Dist(other.ent->s.origin, target->s.origin)))
		return;
	VectorCopy(ent->s.origin, edge);
	edge[axis] = rear->s.origin[axis] + normal[axis] * (width + 2);
	trace_t step = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
	if (step.startsolid || step.fraction < 1 || CommonOutsideContact(Dist(edge, target->s.origin)) ||
	    !CommonReach(ent, ent->s.origin, edge))
		return;
	vec3_t eye;
	VectorCopy(edge, eye);
	eye[2] += ent->viewheight;
	if (gi.trace(eye, NULL, NULL, target->s.origin, ent, MASK_PLAYERSOLID).ent != target)
		return;
	/* Share the one follow-through per contact with CommonRake. */
	b->common_raked = true;
	vec3_t ang = {0, b->view_yaw, 0}, forward, right;
	AngleVectors(ang, forward, right, NULL);
	float speed = (edge[axis] - ent->s.origin[axis]) / FRAMETIME;
	fwd = speed * forward[axis];
	side = speed * right[axis];
	if (gix.cvar_value("om_botdebug") >= 5)
		gi.dprintf("CI_NOTCH ent %d t %.2f rear %d other %d step %.2f\n", G_EdictNum(ent), level.time,
		           G_EdictNum(rear), G_EdictNum(other.ent), speed * FRAMETIME);
}

/* A full flank can be closed on both sides while a short step clears
 * the corner of a stationary attacker's hull. Keep facing the victim. */
static int CommonElbow(const Bot *b, edict_t *ent, const trace_t &block, bool downhill)
{
	static cvar_t *elbow = gi.cvar("om_survival_common_elbow", "0", 0);
	edict_t *target = b->common_target;
	if (!elbow->value || !CommonNavEnabled() || !CommonPackEnabled() || !target || !b->common_front ||
	    b->common_state != CI_ATTACK || b->common_strike_frame || b->common_left || b->pack_left || b->up ||
	    block.startsolid || block.fraction >= 0.1f || fabsf(block.plane.normal[2]) > 0.1f ||
	    !ent->groundentity || !target->groundentity || (!downhill && fabsf(ent->s.origin[2] - target->s.origin[2]) > 4) ||
	    HDist(ent->velocity, vec3_origin) >= 10 || HDist(target->velocity, vec3_origin) >= 10 ||
	    level.time < b->survival_climb_until || level.time < b->survival_limp_until ||
	    (ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG))))
		return 0;
	const Bot *peer = BotFor(block.ent);
	float gap = Dist(ent->s.origin, target->s.origin);
	if (!peer || !peer->common_infected || peer->common_target != target || CommonPackState(peer) != CI_ATTACK ||
	    HDist(block.ent->velocity, vec3_origin) >= 10 || gap > (downhill ? 72 : 64) || !CommonOutsideContact(gap))
		return 0;
	vec3_t right = {-block.plane.normal[1], block.plane.normal[0], 0}, offset, edge;
	VectorSubtract(ent->s.origin, block.ent->s.origin, offset);
	int dir = DotProduct(offset, right) < 0 ? -1 : 1;
	VectorMA(ent->s.origin, dir * (downhill ? 24 : 12), right, edge);
	trace_t side = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
	if (side.startsolid || side.fraction < 1 || !CommonReach(ent, ent->s.origin, edge))
		return 0;
	vec3_t aim;
	VectorCopy(target->s.origin, aim);
	if (downhill) {
		/* Sweep horizontally towards the near shoulder: a diagonal hull
		 * would clip the lip. Check the actual descent separately. */
		VectorMA(target->s.origin, dir * 12, right, aim);
		if (!CommonReach(ent, edge, aim))
			return 0;
		aim[2] = edge[2];
	}
	trace_t lane = gi.trace(edge, ent->mins, ent->maxs, aim, ent, MASK_PLAYERSOLID);
	if (lane.startsolid || lane.ent != target)
		return 0;
	if (gix.cvar_value("om_botdebug") >= 5)
		gi.dprintf("CI_ELBOW ent %d t %.2f peer %d gap %.1f dir %d\n", G_EdictNum(ent), level.time,
		           G_EdictNum(block.ent), gap, dir);
	return dir;
}

static bool CommonWandering(const Bot *b)
{
	static cvar_t *wander = gi.cvar("om_survival_common_wander", "0", 0);
	return wander->value && b->common_infected && b->common_state == CI_IDLE && GM_Mode() == GM_SURVIVAL;
}

/* At a step edge the downward sweep can miss the lip, yet the snapped
 * hull below touches it and the next eighth forward hits a teammate.
 * PMove then retains the old origin but accumulates falling speed. Let
 * the runner settle back on the lip before driving into that gap again. */
static bool CommonSettle(const Bot *b, edict_t *ent, const trace_t &block)
{
	static cvar_t *settle = gi.cvar("om_survival_common_settle", "0", 0);
	if (!settle->value || b->common_state != CI_CHASE || !b->common_target || b->up ||
	    block.startsolid || block.fraction * 40 >= 1 || fabsf(block.plane.normal[2]) > 0.1f ||
	    HDist(ent->velocity, vec3_origin) >= 10 || ent->velocity[2] > 0 ||
	    (!b->common_settling && (ent->groundentity || ent->velocity[2] == 0)))
		return false;
	const Bot *peer = BotFor(block.ent);
	if (!peer || !peer->common_infected || peer->common_target != b->common_target ||
	    !block.ent->groundentity || block.ent->s.origin[2] >= ent->s.origin[2] - 2)
		return false;
	vec3_t below;
	VectorCopy(ent->s.origin, below);
	below[2] -= 2;
	trace_t lip = gi.trace(below, ent->mins, ent->maxs, below, ent, MASK_PLAYERSOLID);
	return lip.allsolid && lip.ent == g_edicts;
}

/* The route checks the centreline, not the shambler's sideways sway.
 * Look three commands ahead while there is still traction to turn. */
static bool CommonWeaveUnsafe(const Bot *b, edict_t *ent, float sway)
{
	static cvar_t *guard = gi.cvar("om_survival_common_weave_guard", "0", 0);
	if (!guard->value || !b->common_infected || b->common_state != CI_IDLE || !b->common_following_route ||
	    !b->common_left || !ent->groundentity || !CommonNavEnabled())
		return false;
	vec3_t angles = {0, b->view_yaw, 0}, forward, right, centre, drift, below;
	AngleVectors(angles, forward, right, NULL);
	VectorMA(ent->s.origin, 3 * FRAMETIME * b->fwd, forward, centre);
	VectorMA(centre, 3 * FRAMETIME * sway, right, drift);
	/* The centre can hang over a gap while the hull still has support.
	 * Ignore moving actors and allow the same drop as CommonWalk. */
	VectorCopy(drift, below);
	below[2] -= 144;
	trace_t floor = gi.trace(drift, ent->mins, ent->maxs, below, ent, MASK_DEADSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
	if (floor.startsolid || (floor.fraction < 1 && !(floor.contents & (CONTENTS_LAVA | CONTENTS_SLIME))) ||
	    !CommonReach(ent, ent->s.origin, centre))
		return false;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_WEAVE_GUARD ent %d t %.2f at %s avoid %s keep %s\n", G_EdictNum(ent), level.time,
		           vtos(ent->s.origin), vtos(drift), vtos(centre));
	return true;
}

/* The 40-unit probe can still see a runner already pulling away. Do
 * not replace the limp command with a sprint to pass a receding peer. */
static bool CommonOpeningGap(const Bot *b, edict_t *ent, edict_t *ahead)
{
	static cvar_t *follow = gi.cvar("om_survival_common_limp_follow", "0", 0);
	if (!follow->value || level.time >= b->survival_limp_until || b->common_state != CI_CHASE ||
	    !b->common_target || b->common_target != b->enemy || b->common_left || b->up ||
	    !ent->groundentity || !ahead->groundentity || fabsf(ahead->s.origin[2] - ent->s.origin[2]) > 1)
		return false;
	const Bot *peer = BotFor(ahead);
	if (!peer || !peer->common_infected || peer->common_target != b->common_target ||
	    HDist(ent->s.origin, b->common_target->s.origin) <= 120)
		return false;
	vec3_t angles = {0, b->view_yaw, 0}, forward, relative;
	AngleVectors(angles, forward, NULL, NULL);
	VectorSubtract(ahead->velocity, ent->velocity, relative);
	float opening = DotProduct(relative, forward);
	if (opening <= 0 || DotProduct(ahead->velocity, forward) <= b->fwd)
		return false;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_GAP ent %d t %.2f peer %d opening %.1f fwd %.1f\n", G_EdictNum(ent),
		           level.time, G_EdictNum(ahead), opening, b->fwd);
	return true;
}

/* The runner just passed us. A slot-based strafe here can replace the
 * limp command with a sprint straight into its back. Keep the open lane
 * on our side without turning the view away from the survivor. */
static bool CommonInsideLane(Bot *b, edict_t *ent, const trace_t &block, float &fwd, float &side)
{
	static cvar_t *inside = gi.cvar("om_survival_common_inside", "0", 0);
	edict_t *ahead = block.ent;
	edict_t *target = b->common_target;
	if (!inside->value || block.startsolid || level.time >= b->survival_limp_until || !target || target != b->enemy ||
	    (b->common_state != CI_CHASE && b->common_state != CI_ATTACK) || b->common_left ||
	    b->common_strike_frame || b->up || !ent->groundentity || !ahead->groundentity ||
	    fabsf(target->s.origin[2] - ent->s.origin[2]) > 1 || fabsf(ahead->s.origin[2] - ent->s.origin[2]) > 1)
		return false;
	const Bot *peer = BotFor(ahead);
	vec3_t delta, end;
	VectorSubtract(target->s.origin, ent->s.origin, delta);
	float distance = VectorLength(delta);
	if (!peer || !peer->common_infected || peer->common_target != target || distance > 120 ||
	    !CommonOutsideContact(distance))
		return false;
	/* While our hulls still overlap along the chase axis, let PMove
	 * slide along the runner's side. Only protect against rear contact. */
	int across = fabsf(delta[0]) > fabsf(delta[1]) ? 1 : 0;
	float offset = ent->s.origin[across] - ahead->s.origin[across];
	int along = 1 - across;
	float lead = ahead->s.origin[along] - ent->s.origin[along];
	if (lead * delta[along] <= 0 || fabsf(lead) < ent->maxs[along] - ahead->mins[along] ||
	    offset * delta[across] >= 0 || fabsf(offset) < ent->maxs[across] - ahead->mins[across] - 1)
		return false;
	VectorCopy(ent->s.origin, end);
	end[along] = target->s.origin[along];
	end[across] += offset > 0 ? 8 : -8;
	trace_t lane = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
	if (lane.startsolid || Dist(lane.endpos, target->s.origin) > 48 || !CommonReach(ent, ent->s.origin, lane.endpos))
		return false;
	vec3_t angles = {0, b->view_yaw, 0}, forward, right;
	AngleVectors(angles, forward, right, NULL);
	VectorSubtract(end, ent->s.origin, delta);
	VectorNormalize(delta);
	side = fwd * DotProduct(delta, right);
	fwd *= DotProduct(delta, forward);
	/* Otherwise Finalize rotates the incoming velocity back toward the
	 * victim before PMove can apply this lane's lateral command. */
	b->common_following_route = 1;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_INSIDE ent %d t %.2f peer %d at %s lane %s gap %.2f cmd %.1f %.1f\n", G_EdictNum(ent),
		           level.time, G_EdictNum(ahead), vtos(ent->s.origin), vtos(lane.endpos), offset, fwd, side);
	return true;
}

/* CommonWalk checks support along the route, not the ballistic range of
 * a runner leaving the edge. Take a deep step down at walking speed
 * while there is still traction, before the turn towards the ladder. */
static bool CommonLadderApproach(const Bot *b)
{
	static cvar_t *approach = gi.cvar("om_survival_common_ladder_approach", "0", 0);
	return approach->value && b->common_state == CI_IDLE && b->common_ladder &&
	       b->common_following_route && b->common_left && CommonNavEnabled();
}

static bool CommonContourSweep()
{
	static cvar_t *sweep = gi.cvar("om_survival_common_contour_sweep", "0", 0);
	return sweep->value && gix.cvar_value("om_survival_common_contour");
}

/* Free air to the side isn't a passing lane if we can't get back up.
 * Only yield on contact to a peer closer to the uphill waypoint. */
static bool CommonBankWait(const Bot *b, edict_t *ent, const trace_t &block, const vec3_t side)
{
	edict_t *ahead = block.ent;
	const float *step = b->common_path[b->common_left - 1];
	const float reach = HDist(ent->s.origin, step);
	/* A glancing contact already slides mostly along the route. */
	vec3_t path = {step[0] - ent->s.origin[0], step[1] - ent->s.origin[1], 0};
	if (step[2] <= ent->s.origin[2] || reach > 144 || HDist(ahead->s.origin, step) >= reach ||
	    -DotProduct(path, block.plane.normal) <= 0.707107f * reach)
		return false;
	vec3_t low = {side[0], side[1], ent->s.origin[2] - 18};
	trace_t floor = gi.trace(side, ent->mins, ent->maxs, low, ent, MASK_DEADSOLID);
	if (floor.fraction < 1 && floor.plane.normal[2] >= 0.7f &&
	    (step[2] - floor.endpos[2] <= 18 || CommonReach(ent, floor.endpos, step)))
		return false;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_BANK_WAIT ent %d t %.2f peer %d reject %s step %s\n", G_EdictNum(ent), level.time,
		           G_EdictNum(ahead), vtos(side), vtos(step));
	return true;
}

/* A shout can switch the rear of the column to chase while it's still on
 * a narrow approach. Keep pace with a runner on our line; still pass a
 * slow walker and fan out on the last two legs. */
static bool CommonBendFile(const Bot *b, edict_t *ent, edict_t *ahead)
{
	static cvar_t *guard = gi.cvar("om_survival_common_bend_file", "0", 0);
	if (!guard->value || b->common_state != CI_CHASE || !b->common_target || !b->common_following_route ||
	    b->common_left < 3 || b->up || !ent->groundentity || !CommonNavEnabled())
		return false;
	const Bot *peer = BotFor(ahead);
	if (!peer || !peer->common_infected || peer->common_target != b->common_target)
		return false;
	vec3_t angles = {0, b->view_yaw, 0}, forward;
	AngleVectors(angles, forward, NULL, NULL);
	const float pace = DotProduct(ahead->velocity, forward);
	if (pace <= 40 || pace < 0.8f * HDist(ent->velocity, vec3_origin))
		return false;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_BEND_FILE ent %d t %.2f peer %d at %s left %d\n", G_EdictNum(ent),
		           level.time, G_EdictNum(ahead), vtos(ent->s.origin), b->common_left);
	return true;
}

static bool CommonLadderDrop(const Bot *b, edict_t *ent)
{
	if (!ent->groundentity || b->up || !CommonLadderApproach(b))
		return false;
	for (int i = b->common_left - 1; i >= 0 && i >= b->common_left - 2; --i) {
		const float *step = b->common_path[i];
		if (ent->s.origin[2] - step[2] > 64 && HDist(ent->s.origin, step) < 144) {
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_LADDER_DROP ent %d t %.2f at %s step %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(step));
			return true;
		}
	}
	return false;
}

static void Finalize(Bot *b, edict_t *ent, usercmd_t *cmd)
{
	const bool wandering = CommonWandering(b);
	if (!wandering)
		RecoverCorner(b, ent);
	/* a wave zombie shambles when there has been no prey for a while and
	 * sprints at fresh meat (the 10 s memory keeps a lost scent hot);
	 * runners never walk */
	if (b->survival_zombie && !b->survival_runner && !b->enemy &&
	    level.time - b->survival_prey_time > 10.0f && b->fwd > 170)
		b->fwd = 170;
	/* the drunkard weave: shamblers sway across their march, each with its
	 * own phase (the charge stays straight and fast) */
	if (!wandering && b->survival_zombie && !b->enemy && b->fwd > 0 && b->fwd <= 170) {
		/* Do not steer a routed shambler off a checked approach before
		 * it can see the survivor. Free wandering keeps the weave. */
		static cvar_t *course = gi.cvar("om_survival_common_course", "0", 0);
		if (!((course->value || b->common_ladder) && b->common_infected && b->common_state == CI_IDLE &&
		      b->common_following_route && CommonNavEnabled())) {
			float t = level.time * 1.2f + (float)(ent - g_edicts) * 1.9f;
			float sway = sinf(t) * 95.0f;
			if (!CommonWeaveUnsafe(b, ent, sway))
				b->side = sway;
		}
	}
	/* leg shots slow even the charge (L4D: legs matter) */
	if (b->survival_zombie && level.time < b->survival_limp_until && b->fwd > 80)
		b->fwd = 80;
	/* A common swipe can outlast CI_ATTACK. Keep the pursuit command through
	 * recovery, but not for the climb (which also uses ANIM_ATTACK). */
	if (b->survival_zombie && ent->client && ent->client->anim_priority >= ANIM_PAIN &&
	    level.time < ent->client->anim_until) {
		static cvar_t *mobile = gi.cvar("om_survival_common_mobile", "0", 0);
		static cvar_t *stride = gi.cvar("om_survival_common_stagger_stride", "0", 0);
		bool movingSwing = mobile->value && b->common_infected && ent->client->anim_priority == ANIM_ATTACK &&
		                   level.time >= b->survival_climb_until &&
		                   (b->common_state == CI_ATTACK || b->common_state == CI_CHASE ||
		                    (stride->value && b->common_state == CI_STAGGER));
		if (!movingSwing) {
			b->fwd = 0;
			b->side = 0;
		}
	}
	float mx = BotMax();
	/* up: crouch at a crouch waypoint or under a low ceiling; jump while requested */
	vec3_t a, c;
	DirPoint(ent, b->view_yaw, 50, 0, a);
	DirPoint(ent, b->view_yaw, 50, -23, c);
	vec3_t lo = {ent->s.origin[0], ent->s.origin[1], ent->s.origin[2] - 23};
	bool low_ceiling = BlockedLine(ent, ent->s.origin, a) && !BlockedLine(ent, lo, c);
	/* A packmate dropping off another's shoulders can briefly block only
	 * the upper ray. Keep the real lintel test and PMove collisions. */
	static cvar_t *clearHead = gi.cvar("om_survival_common_clear_head", "0", 0);
	if (low_ceiling && b->common_infected && b->common_state == CI_CHASE && ent->groundentity &&
	    b->pack_near_file && b->pack_left && !b->crouch_wp && b->common_target &&
	    (clearHead->value || gix.cvar_value("om_botdebug") >= 7)) {
		trace_t upper = gi.trace(ent->s.origin, vec3_origin, vec3_origin, a, ent, THINK_MASK);
		const Bot *peer = !upper.startsolid && upper.ent && upper.ent->client ? BotFor(upper.ent) : NULL;
		if (peer && peer->common_infected && peer->common_target == b->common_target && Alive(upper.ent) &&
		    !upper.ent->groundentity && upper.ent->velocity[2] < 0) {
			trace_t roof = gi.trace(ent->s.origin, vec3_origin, vec3_origin, a, ent, MASK_DEADSOLID);
			if (clearHead->value && !roof.startsolid && roof.fraction == 1)
				low_ceiling = false;
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_HEADROOM ent %d t %.2f peer %d vz %.1f roof %.2f duck %d\n",
				           G_EdictNum(ent), level.time, G_EdictNum(upper.ent), upper.ent->velocity[2],
				           roof.fraction, (int)low_ceiling);
		}
	}

	if (b->crouch_wp || low_ceiling)
		b->up = -mx;
	else if (level.time < b->jump_until)
		b->up = mx;
	if (b->up != 0) {
		if (level.time < b->up_suppress_until)
			b->up = 0;
		else
			b->up_suppress_until = level.time + 0.2f;
	}
	/* The server weapon starts a shot from the attack button. The fire-time value alone never
	   reaches it (that path is the predicting client). A bot has no predicting client, so the
	   button has to be held on the frame he wants the shot. Alt fire is the other button. */
	if (b->fire_pri != 0)
		b->buttons |= BUTTON_ATTACK;
	if (b->fire_alt != 0)
		b->buttons |= BUTTON_ALTATTACK;
	/* both sides use the same reduced command. The old left strafe stayed at sv_maxvelocity
	   (2000) while forward and right were cut to a fifth, so a fighting bot slid hard to his left
	   with the gun still along the view. */
	float fwd = b->fwd, side = b->side;
	/* a tunnel stacks them nose to tail and the clip stops the whole line. The one
	   behind stops pushing. Head-on, the higher slot backs up so the other can pass. */
	bool common = b->common_infected && GM_Mode() == GM_SURVIVAL;
	bool settling = false;
	if (fwd > 0) {
		vec3_t end;
		DirPoint(ent, b->view_yaw, 40, 0, end);
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
		edict_t *ahead = (tr.fraction < 1.0f && tr.ent && tr.ent->client && tr.ent != ent && Alive(tr.ent) &&
		                  !Spectating(tr.ent))
		                     ? tr.ent
		                     : NULL;
		/* Two coplanar boxes can tie on the full sweep. Identify the
		 * victim under the centre of the chest, but still require the
		 * ordinary full-width shoulder and floor checks for a step. */
		static cvar_t *tie = gi.cvar("om_survival_common_shoulder_tie", "0", 0);
		if (common && tie->value && ahead && ahead != b->common_target && b->common_front && b->common_target &&
		    !tr.startsolid && tr.fraction < 0.1f && !b->common_strike_frame && ent->groundentity &&
		    CommonNavEnabled() && CommonPackEnabled()) {
			const Bot *peer = BotFor(ahead);
			if (peer && peer->common_infected && peer->common_target == b->common_target &&
			    HDist(ahead->velocity, vec3_origin) < 10 && HDist(ent->velocity, vec3_origin) < 10 &&
			    HDist(b->common_target->velocity, vec3_origin) < 10 && fabsf(tr.plane.normal[2]) < 0.1f) {
				vec3_t lo, hi;
				VectorCopy(ent->mins, lo);
				VectorCopy(ent->maxs, hi);
				int axis = fabsf(tr.plane.normal[0]) > 0.9f ? 1 : 0;
				lo[axis] = -1;
				hi[axis] = 1;
				trace_t face = gi.trace(ent->s.origin, lo, hi, end, ent, MASK_PLAYERSOLID);
				if (!face.startsolid && face.ent == b->common_target && face.fraction == tr.fraction &&
				    DotProduct(face.plane.normal, tr.plane.normal) > 0.99f) {
					int shift = CommonShoulder(b, ent, face.plane.normal);
					if (shift) {
						if (gix.cvar_value("om_botdebug") >= 5)
							gi.dprintf("CI_SHOULDER_TIE ent %d t %.2f peer %d\n", G_EdictNum(ent), level.time, G_EdictNum(ahead));
						fwd = 0.05f * mx;
						side = shift * 0.2f * mx;
						ahead = NULL;
					}
				}
			}
		}
		if (common && CommonNavEnabled() && ahead && ahead == b->common_target) {
			/* No orbit or constant pushing against a stationary victim. */
			if (tr.fraction < 0.1f) {
				bool pack = CommonPackEnabled();
				int shift = pack ? CommonShoulder(b, ent, tr.plane.normal) : 0;
				int rake = pack && !shift && !tr.startsolid ? CommonRake(b, ent, tr.plane.normal) : 0;
				fwd = shift ? 0.05f * mx : 0;
				if (shift)
					side = shift * 0.2f * mx;
				else if (rake) {
					fwd = 0.04f * mx;
					side = rake * 0.08f * mx;
				} else if (pack && !tr.startsolid)
					CommonNotch(b, ent, tr.plane.normal, fwd, side);
			}
			ahead = NULL;
		}
		/* An open side on a stair landing may be a drop. Follow the
		 * checked ascent in single file; fan out on the target floor. */
		if (common && ahead && CommonPackEnabled()) {
			/* Don't replace the duck with a full sprint into the landing.
			 * Shorten the stride while our next step crosses a falling peer. */
			if (clearHead->value && b->pack_near_file && b->pack_left && b->common_state == CI_CHASE &&
			    ent->groundentity && !b->up && !tr.startsolid && !ahead->groundentity && ahead->velocity[2] < 0 &&
			    fabsf(tr.plane.normal[2]) < 0.1f && b->common_target) {
				const Bot *peer = BotFor(ahead);
				if (peer && peer->common_infected && peer->common_target == b->common_target)
					fwd = fminf(fwd, ent->maxs[0] / FRAMETIME);
			}
			if (CommonSettle(b, ent, tr)) {
				settling = true;
				fwd = side = 0;
				ahead = NULL;
				if (!b->common_settling && gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_SETTLE ent %d t %.2f peer %d at %s vz %.2f\n", G_EdictNum(ent),
					           level.time, G_EdictNum(tr.ent), vtos(ent->s.origin), ent->velocity[2]);
			} else if (b->pack_left || b->common_trailing || CommonInsideLane(b, ent, tr, fwd, side) ||
			           CommonOpeningGap(b, ent, ahead))
				ahead = NULL;
			else if (b->common_edge && !b->common_following_route && b->common_state == CI_CHASE &&
			         ent->groundentity && !tr.startsolid && tr.fraction * 40 < 1 &&
			         Dist(ent->s.origin, b->survival_climb_land) <= ent->maxs[0] - ent->mins[0] &&
			         gix.cvar_value("om_survival_common_mantle_crest") && gix.cvar_value("om_survival_common_mantle_edge") &&
			         !CommonMantleSupport(ent, ent->s.origin)) {
				/* The raised sidestep probe below sees air as a free lane.
				 * Let the pack planner find a supported step instead. */
				fwd = side = 0;
				ahead = NULL;
			} else if ((b->common_left && b->common_target && b->common_target->s.origin[2] > ent->s.origin[2] + 40) ||
			         (CommonLadderApproach(b) && HDist(ahead->velocity, vec3_origin) > 40) ||
			         CommonBendFile(b, ent, ahead)) {
				/* PMove slides along a client's box. Leave one tick of space
				 * behind a moving leader instead of sliding off its corner. */
				if (tr.fraction * 40 < HDist(ent->velocity, vec3_origin) * FRAMETIME &&
				    HDist(ahead->velocity, vec3_origin) > 40)
					fwd = 0;
				ahead = NULL;
			}
			else if (tr.fraction < 0.1f && b->common_target && b->common_left &&
			         HDist(ent->velocity, vec3_origin) < 10 && HDist(ahead->velocity, vec3_origin) < 10) {
				/* Reciprocal contacts on one tick distinguish a jam from a slow queue. */
				const Bot *peer = BotFor(ahead);
				if (peer && peer->common_target == b->common_target && peer->common_left && !peer->pack_left) {
					const float *step = b->common_path[b->common_left - 1];
					const float *next = peer->common_path[peer->common_left - 1];
					if (gix.cvar_value("om_botdebug") >= 5)
						gi.dprintf("CI_BLOCK ent %d t %.2f ahead %d at %s step %s peerstep %s\n", G_EdictNum(ent),
						           level.time, G_EdictNum(ahead), vtos(ent->s.origin), vtos(step), vtos(next));
					/* Pressing against the leader slides us sideways until
					 * the shortcut reverses the slide. Wait behind the closer
					 * hull while both want the same cell; pack routes win above. */
					static cvar_t *shared = gi.cvar("om_survival_common_shared_step", "0", 0);
					if (shared->value && b->common_left == 2 && b->common_state == CI_CHASE &&
					    b->common_following_route && !b->up && !tr.startsolid && ent->groundentity &&
					    ahead->groundentity && HDist(b->common_target->velocity, vec3_origin) < 10 &&
					    fabsf(ent->s.origin[2] - b->common_target->s.origin[2]) <= 4 &&
					    Dist(ent->s.origin, b->common_target->s.origin) <= 192 && Dist(step, next) < 1 &&
					    Dist(ahead->s.origin, step) + 16 < Dist(ent->s.origin, step)) {
						fwd = side = 0;
						ahead = NULL;
					}
				}
			}
		}
		if (ahead && ahead->client) {
			if (common) {
				/* A common infected never yields at the prey or at another
				 * infected.  Pick a stable side from the slot so a crowd
				 * fans out instead of forming a stopped column. */
				int dir = ((int)(ent - g_edicts) & 1) ? 1 : -1;
				const int preferred = dir;
				vec3_t side_from, sidep;
				VectorCopy(ent->s.origin, side_from);
				side_from[2] += 18;
				DirPoint(ent, b->view_yaw + 90.0f * (float)dir, 48, 18, sidep);
				trace_t side_trace = gi.trace(side_from, ent->mins, ent->maxs, sidep, ent, MASK_PLAYERSOLID);
				if (side_trace.startsolid || side_trace.fraction < 1.0f) {
					dir = -dir;
					DirPoint(ent, b->view_yaw + 90.0f * (float)dir, 48, 18, sidep);
					side_trace = gi.trace(side_from, ent->mins, ent->maxs, sidep, ent, MASK_PLAYERSOLID);
				}
				/* A long flat queue can spill into a side pocket from which
				 * the next corner is no longer reachable. Keep both lanes
				 * free once inside the turn or stepping onto a stair. */
				static cvar_t *queue = gi.cvar("om_survival_common_queue", "0", 0);
				bool flank = !side_trace.startsolid && side_trace.fraction >= 1.0f;
				if (flank && tr.fraction < 0.1f && ent->groundentity && CommonLadderApproach(b) &&
				    CommonContourSweep() && CommonBankWait(b, ent, tr, sidep)) {
					flank = false;
					fwd = side = 0;
				}
				/* A free sideways step behind an attacker need not open a
				 * lane. Check the turn back in before leaving the queue. */
				static cvar_t *tailLane = gi.cvar("om_survival_common_tail_lane", "0", 0);
				if (flank && tailLane->value && !tr.startsolid && tr.fraction * 40 < 1 &&
				    !b->up && !b->common_left && !b->common_following_route && b->common_target &&
				    CommonPackEnabled() && CommonPackState(b) == CI_CHASE && ent->groundentity &&
				    HDist(ent->velocity, vec3_origin) < 10 && HDist(ahead->velocity, vec3_origin) < 10 &&
				    HDist(b->common_target->velocity, vec3_origin) < 10 &&
				    fabsf(ent->s.origin[2] - b->common_target->s.origin[2]) <= 4 &&
				    Dist(ent->s.origin, b->common_target->s.origin) <= 120) {
					const Bot *peer = BotFor(ahead);
					if (peer && peer->common_target == b->common_target && CommonPackState(peer) == CI_ATTACK) {
						sidep[2] = ent->s.origin[2];
						trace_t turn = gi.trace(sidep, ent->mins, ent->maxs, b->common_target->s.origin, ent, MASK_PLAYERSOLID);
						const Bot *other = !turn.startsolid && turn.fraction < 1 && turn.ent && turn.ent->client ? BotFor(turn.ent) : NULL;
						if (other && other != peer && other->common_target == b->common_target && CommonPackState(other) == CI_ATTACK &&
						    HDist(turn.ent->velocity, vec3_origin) < 10 && HDist(sidep, turn.endpos) < 32) {
							flank = false;
							if (gix.cvar_value("om_botdebug") >= 7)
								gi.dprintf("CI_TAIL_LANE ent %d t %.2f front %d side %d gap %.2f\n", G_EdictNum(ent),
								           level.time, G_EdictNum(ahead), G_EdictNum(turn.ent), HDist(sidep, turn.endpos));
						}
					}
				}
				/* Above a packed queue the raised probe sees empty air, not
				 * a landing. Keep direct pressure without a blind sidestep;
				 * checked dismounts already set common_following_route.
				 * On confirmed shoulders keep the preferred side but don't
				 * reverse when the moving gap briefly closes. */
				static cvar_t *rider = gi.cvar("om_survival_common_rider", "0", 0);
				static cvar_t *riderGap = gi.cvar("om_survival_common_rider_gap", "0", 0);
				if (flank && rider->value && !tr.startsolid && tr.fraction * 40 < 1 &&
				    (!ent->groundentity || (riderGap->value && ent->groundentity->client && dir != preferred)) &&
				    !b->up && ent->velocity[2] == 0 && !b->common_following_route &&
				    b->common_state == CI_CHASE && b->common_target && CommonPackEnabled() &&
				    ent->s.origin[2] > b->common_target->s.origin[2] + 40) {
					const Bot *peer = BotFor(ahead);
					vec3_t below;
					VectorCopy(ent->s.origin, below);
					below[2] -= 1;
					trace_t support = gi.trace(ent->s.origin, ent->mins, ent->maxs, below, ent, MASK_PLAYERSOLID);
					if (peer && peer->common_infected && peer->common_target == b->common_target &&
					    !support.startsolid && support.fraction < 1 && support.ent && support.ent->client) {
						flank = false;
						if (gix.cvar_value("om_botdebug") >= 7)
							gi.dprintf("CI_RIDER ent %d t %.2f front %d under %d skip %d\n", G_EdictNum(ent),
							           level.time, G_EdictNum(ahead), G_EdictNum(support.ent), dir);
					}
				}
				if (flank && queue->value && b->common_left && b->common_state == CI_CHASE &&
				    b->common_target && ent->groundentity && CommonPackEnabled() &&
				    fabsf(ent->s.origin[2] - b->common_goal[2]) <= 18 && Dist(ent->s.origin, b->common_goal) > 384) {
					const float *step = b->common_path[b->common_left - 1];
					float gap = HDist(ent->s.origin, step);
					sidep[2] = ent->s.origin[2];
					if (gap > 96 && gap <= 192 && fabsf(step[2] - sidep[2]) <= 1 && CommonCrowdSize() &&
					    !CommonReach(ent, sidep, step) && CommonReach(ent, ent->s.origin, step)) {
						flank = false;
						if (gix.cvar_value("om_botdebug") >= 5)
							gi.dprintf("CI_LANE ent %d t %.2f skip %s step %s\n", G_EdictNum(ent), level.time, vtos(sidep), vtos(step));
					}
				}
				/* A clear swipe ray over a peer on a slope does not clear
				 * the shoulders. Prefer a checked lane to a blind flank. */
				static cvar_t *slope = gi.cvar("om_survival_common_slope_elbow", "0", 0);
				bool downhill = slope->value && b->common_target && ent->s.origin[2] > b->common_target->s.origin[2] + 4 &&
				                ent->s.origin[2] <= b->common_target->s.origin[2] + 18;
				int step = (!flank || downhill) ? CommonElbow(b, ent, tr, downhill) : 0;
				if (step) {
					fwd = 0.04f * mx;
					side = step * (downhill ? 0.12f : 0.06f) * mx;
				} else if (flank) {
					/* Positive yaw tests left, positive sidemove moves right. */
					side = CommonNavEnabled() ? -dir * 0.1f * mx : (dir > 0 ? mx : -mx);
					fwd = 0.2f * mx;
				} else if (ahead == b->common_target) {
					/* Keep pressing into the attack range if both flanks
					 * are occupied; the melee pulse still lands. */
					fwd = 0.2f * mx;
				}
			} else {
			float rel = fabsf(AngleNorm180(ahead->client->v_angle[YAW] - b->view_yaw));
			if (rel > 110.0f && (ent - g_edicts) > (ahead - g_edicts))
				fwd = -mx;
			else if (rel > 110.0f)
				fwd = 0.15f * mx;
			else {
				fwd = 0;
				float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
				if (spd < 40.0f && level.time >= b->yield_until) {
					int dir = ((int)(ent - g_edicts) & 1) ? 1 : -1;
					vec3_t sidep;
					DirPoint(ent, b->view_yaw + 90.0f * (float)dir, 36, 0, sidep);
					if (!HullBlocked(ent, ent->s.origin, sidep))
						side = dir > 0 ? mx : -mx;
					else
						fwd = -mx;
					b->yield_until = level.time + 0.5f;
				}
			}
			}
		}
	}
	b->common_settling = settling;
	if (fwd >= mx)
		fwd = 0.2f * mx;
	else if (fwd <= -mx)
		fwd = -0.2f * mx;
	if (side >= mx)
		side = 0.2f * mx;
	else if (side <= -mx)
		side = -0.2f * mx;
	if (BotMode_Tired(b)) {
		if (fwd)
			fwd = fwd > 0 ? 0.1f * mx : -0.1f * mx;
		if (side)
			side = side > 0 ? 0.1f * mx : -0.1f * mx;
	}
	/* the run cycle, at the same speed: the player code doubles the move while the button is held */
	if (fwd != 0 || side != 0) {
		/* a calm wave zombie walks: run lists only while hunting (the run
		 * button, not the speed, picks the cycle — without this the shamble
		 * played the run cycle at 145 u/s) */
		bool shamble = b->survival_zombie && !b->survival_runner && !b->enemy &&
		               level.time - b->survival_prey_time > 10.0f;
		if (common && b->common_state == CI_IDLE) {
			static cvar_t *walk = gi.cvar("om_survival_common_shamble", "0", 0);
			/* Avoidance can push even a shambler past the landing. */
			bool dropping = CommonLadderDrop(b, ent);
			if (walk->value || wandering || dropping) {
				/* Even runner slots walk until alerted. Limit the combined
				 * command after avoidance so a sidestep cannot start a sprint. */
				shamble = true;
				const float speed = sqrtf(fwd * fwd + side * side);
				const float limit = (wandering || dropping) ? 110.0f : 170.0f;
				if (speed > limit) {
					fwd *= limit / speed;
					side *= limit / speed;
				}
			}
		}
		if (!shamble)
			b->buttons |= BUTTON_RUN;
		else
			b->buttons &= ~BUTTON_RUN;
		if (!shamble) {
			fwd *= 0.5f;
			side *= 0.5f;
			/* ClientThink doubles RUN before applying the network scale. Cap
			 * the vector, not each axis: even 90% of a stock 400 command
			 * would still saturate PMove's 300-unit standing limit. */
			if (common && b->common_pace > 0 && b->common_pace < 100 &&
			    (b->common_state == CI_CHASE || b->common_state == CI_ATTACK) &&
			    ent->groundentity && !b->up && level.time >= b->survival_climb_until &&
			    level.time >= b->survival_limp_until &&
			    !(ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG)))) {
				float limit = 1.5f * b->common_pace;
				float speed = sqrtf(fwd * fwd + side * side);
				if (speed > limit) {
					fwd *= limit / speed;
					side *= limit / speed;
				}
			}
		}
	}
	/* the facing can be twenty degrees off while the old run is still at full speed, so the
	   gap grows around a corner. Stop and turn. A smaller slip keeps only the speed along the facing. */
	if (common && level.framenum < b->common_shove_end) {
		/* Let PMove resolve the impulse against walls, stairs and the rear rank.
		 * Projecting it onto the chase heading would cancel it immediately. */
		fwd = side = b->up = 0;
	} else if (b->enemy && !(b->common_infected && b->common_following_route)) {
		float off = fabsf(AngleNorm180(YawTo(ent->s.origin, b->enemy->s.origin) - b->view_yaw));
		float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
		if (off > 70.0f) {
			ent->velocity[0] = 0;
			ent->velocity[1] = 0;
		} else if (spd > 40.0f && b->side == 0.0f) {
			float vy = vectoyaw(ent->velocity);
			if (fabsf(AngleNorm180(vy - b->view_yaw)) > 12.0f) {
				vec3_t ang = {0, b->view_yaw, 0}, f;
				AngleVectors(ang, f, NULL, NULL);
				float along = ent->velocity[0] * f[0] + ent->velocity[1] * f[1];
				if (along < 0)
					along = 0;
				ent->velocity[0] = f[0] * along;
				ent->velocity[1] = f[1] * along;
			}
		}
	}
	cmd->msec = 100;
	cmd->buttons = (uint8_t)b->buttons;
	/* touching a ladder and looking level does not climb, and backing up walks them off it */
	{
		vec3_t end;
		DirPoint(ent, b->view_yaw, 16, 0, end);
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
		if (tr.contents & CONTENTS_LADDER) {
			if (b->view_pitch > -15 && b->view_pitch < 15)
				b->view_pitch = -25;
			if (fwd < 0)
				fwd = -fwd;
		}
	}
	cmd->forwardmove = (short)fwd;
	cmd->sidemove = (short)side;
	cmd->upmove = (short)(b->up > 32767 ? 32767 : b->up < -32768 ? -32768 : b->up);

	/* the movement code uses view = command + delta_angles. Commanding the absolute yaw stacked the
	   spawn angle on every frame, and the turn rate then yanked it back: a 30 degree whip, ten times a second. */
	if (ent->client) {
		cmd->angles[PITCH] = (short)(ANGLE2SHORT(b->view_pitch) - ent->client->ps.pmove.delta_angles[PITCH]);
		cmd->angles[YAW] = (short)(ANGLE2SHORT(b->view_yaw) - ent->client->ps.pmove.delta_angles[YAW]);
	} else {
		cmd->angles[PITCH] = (short)ANGLE2SHORT(b->view_pitch);
		cmd->angles[YAW] = (short)ANGLE2SHORT(b->view_yaw);
	}
	cmd->angles[ROLL] = 0;
	/* the request goes straight into the client's stored pending fire times and into the command's fire-time fields:
	 * 1.0 in the requested mode, 0 otherwise (the fire sequences then start at level time 1.0, SPEC-AMEND-005 G5.3) */
	cmd->firetime = b->fire_pri;
	cmd->altfiretime = b->fire_alt;
	if (ent->client) {
		ent->client->firetime = b->fire_pri;
		ent->client->altfiretime = b->fire_alt;
	}
	/* om_botdebug 1: where he wants to look, where the view is, and whether he is actually moving */
	{
		static cvar_t *dbg;
		if (!dbg)
			dbg = gi.cvar("om_botdebug", "0", 0);
		if (dbg->value && ent->client && !(b->enemy && b->enemy->inuse)) {
			static float roamNext[64];
			int slot = (int)(ent - g_edicts);
			if (slot >= 0 && slot < 64 && level.time >= roamNext[slot]) {
				roamNext[slot] = level.time + 1.0f;
				float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
				gi.dprintf("OMROAM %s wp %d dest %d spd %.0f fwd %d side %d org %.0f %.0f %.0f anim %s\n",
				           ent->client->pers.netname, b->cur_wp, b->dest_wp, spd, (int)cmd->forwardmove,
				           (int)cmd->sidemove,
				           ent->s.origin[0], ent->s.origin[1], ent->s.origin[2],
				           ent->client->pm_anim[0] ? ent->client->pm_anim : "-");
			}
		} else if (dbg->value && ent->client && b->enemy && b->enemy->inuse) {
			static float next[64];
			int slot = (int)(ent - g_edicts);
			if (slot >= 0 && slot < 64 && level.time >= next[slot]) {
				next[slot] = level.time + 0.25f;
				vec3_t eye, aim, d, ang;

				Eye(ent, eye);
				VectorCopy(b->enemy->s.origin, aim);
				aim[2] += 16;
				VectorSubtract(aim, eye, d);
				vectoangles(d, ang);
				float spd = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);

				gi.dprintf("OMMOVE %s dist %.0f dz %.0f wantp %.0f viewp %.0f yerr %.0f spd %.0f fwd %d side %d fire %d anim %s\n",
				           ent->client->pers.netname, VectorLength(d), b->enemy->s.origin[2] - ent->s.origin[2],
				           ang[PITCH], b->view_pitch, AngleNorm180(ang[YAW] - b->view_yaw), spd, (int)cmd->forwardmove,
				           (int)cmd->sidemove, (b->fire_pri != 0 || b->fire_alt != 0) ? 1 : 0,
				           ent->client->pm_anim[0] ? ent->client->pm_anim : "-");
			}
		}
	}
}

//==========================================================================================
// think (5)

/* the last-waypoint record (SPEC-741 5 step 1 with SPEC-AMEND-005 G5.7): every think it moves to the link target of
 * the previous last waypoint that is nearest to the bot, or becomes none when that waypoint has no links */
static void RefreshLastWaypoint(Bot *b, edict_t *ent)
{
	if (b->last_wp < 1 || b->last_wp > g_wps.count)
		return;
	const BotWaypoint &w = g_wps.wp[b->last_wp];
	int best = 0;
	float bd = 0;
	for (int l = 0; l < w.nlinks; l++) {
		int t = BotWp_LinkTarget(w.link[l]);
		if (t < 1 || t > g_wps.count)
			continue;
		float d = Dist(ent->s.origin, g_wps.wp[t].origin);
		if (!best || d < bd) {
			best = t;
			bd = d;
		}
	}
	b->last_wp = best;
}

const char *CommonStateName(int state)
{
	switch (state) {
	case CI_ALERT: return "alert";
	case CI_CHASE: return "chase";
	case CI_ATTACK: return "attack";
	case CI_STAGGER: return "stagger";
	case CI_DEAD: return "dead";
	default: return "idle";
	}
}

bool CommonTargetValid(edict_t *ent, edict_t *target)
{
	return target && target != ent && target->inuse && target->client && Alive(target) &&
	       !BotFor(target) && !Spectating(target) && !OnSameTeam(ent, target);
}

static void CommonStateSet(Bot *b, edict_t *ent, int state)
{
	if (b->common_state != state) {
		b->common_state = state;
		if (gix.cvar_value("om_botdebug"))
			gi.dprintf("CI_STATE ent %d %s t %.2f\n", G_EdictNum(ent), CommonStateName(state), level.time);
	}
}

bool CommonShove(edict_t *player)
{
	vec3_t eye, dir, end;
	Eye(player, eye);
	AngleVectors(player->client->v_angle, dir, NULL, NULL);
	VectorMA(eye, 56, dir, end);
	trace_t tr = gi.trace(eye, NULL, NULL, end, player, MASK_PLAYERSOLID);
	edict_t *ent = tr.ent;
	Bot *b = !tr.startsolid && tr.fraction < 1 ? BotFor(ent) : NULL;
	if (!b || !b->survival_zombie || !b->common_infected || !Alive(ent) || !ent->groundentity ||
	    (b->common_state != CI_ATTACK && b->common_state != CI_CHASE) ||
	    !CommonTargetValid(ent, player) || level.time < b->survival_climb_until ||
	    Dist(player->s.origin, ent->s.origin) > 64)
		return false;
	VectorSubtract(ent->s.origin, player->s.origin, dir);
	dir[2] = 0;
	if (VectorNormalize(dir) < 1)
		return false;
	int interrupted = b->common_strike_frame != 0;
	b->common_strike_frame = b->common_attack_count = 0;
	b->common_shove_end = level.framenum + 5;
	b->common_stagger_until = b->common_shove_end * FRAMETIME;
	CommonStateSet(b, ent, CI_STAGGER);
	ent->velocity[0] = dir[0] * 480;
	ent->velocity[1] = dir[1] * 480;
	/* Like Bot_CommonPlantFeet, keep this horizontal change from triggering
	 * InitialSnap. Its extra 1/8 up can put a grounded hull beyond the
	 * 1/4 ground probe and skip friction for the entire first bot tick. */
	static cvar_t *grip = gi.cvar("om_survival_common_shove_grip", "0", 0);
	if (grip->value) {
		for (int i = 0; i < 2; ++i) {
			short v = (short)(ent->velocity[i] * 8);
			ent->client->ps.pmove.velocity[i] = ent->client->old_pmove.velocity[i] = v;
		}
	}
	ent->client->anim_until = level.time;
	const G3Anim *flinch = Anim_Human("std_sarmunhurt_lt_a_n");
	if (ent->g3body && flinch && ent->g3body->HasAnim(flinch) && ent->g3body->SetAnim(flinch, true))
		Com_sprintf(ent->client->pm_anim, sizeof(ent->client->pm_anim), "%s", flinch->name);
	gi.sound(ent, CHAN_BODY, gi.soundindex("impact/gore/hitflesh.wav"), 0.8f, ATTN_NORM, 0);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CI_SHOVE ent %d by %d t %.2f interrupt %d anim %s\n", G_EdictNum(ent),
		           G_EdictNum(player), level.time, interrupted, ent->client->pm_anim);
	return true;
}

static edict_t *CommonSightTarget(Bot *b, edict_t *ent)
{
	static cvar_t *nearSight = gi.cvar("om_survival_common_near_sight", "0", 0);
	const float sight = GM_SurvivalSight(1600);
	edict_t *best = NULL;
	float bestd = 0;
	for (int i = 1; i <= game.maxclients; i++) {
		edict_t *o = g_edicts + i;
		if (!CommonTargetValid(ent, o))
			continue;
		vec3_t delta;
		VectorSubtract(o->s.origin, ent->s.origin, delta);
		float d = VectorLength(delta);
		if (d > sight)
			continue; /* 20 m at the project's 80 units/m gameplay scale */
		float yaw = AngleNorm180(YawTo(ent->s.origin, o->s.origin) - b->view_yaw);
		bool cone = fabsf(yaw) <= 60.0f;
		/* lightlevel is the only client-visible flashlight signal in this
		 * codebase; treat a bright visible player as the flashlight reaction. */
		bool flashlight = o->client->lightlevel >= 200;
		if (!cone && !flashlight)
			continue;
		if (d > 64.0f && !gi.inPVS(ent->s.origin, o->s.origin))
			continue;
		/* At a corner even adjacent players can be out of sight. */
		if (d > 64.0f || nearSight->value) {
			bool visible = BotVisible(ent, o);
			if (d <= 64.0f && gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_NEAR ent %d target %d t %.2f dist %.2f visible %d\n",
				           G_EdictNum(ent), i, level.time, d, visible);
			if (!visible)
				continue;
		}
		if (!best || d < bestd) {
			best = o;
			bestd = d;
		}
	}
	return best;
}

/* A vertical waypoint pair can also be an elevator. Verify the ladder
 * brush; for a local chase require walkable legs on both floors. */
static int CommonLadderNear(Bot *b, edict_t *ent, const vec3_t anchor, bool chase,
                            std::vector<int> *links = nullptr)
{
	int ladder = 0;
	float best = 384;
	for (int i = 1; i + 2 <= g_wps.count; ++i) {
		const auto &foot = g_wps.wp[i], &top = g_wps.wp[i + 1], &exit = g_wps.wp[i + 2];
		if (foot.kind != WPK_LADDER_BOTTOM || top.kind != WPK_LADDER_TOP || foot.path < 0 ||
		    top.path != foot.path || exit.path != foot.path || HDist(foot.origin, exit.origin) > 96 ||
		    fabsf(exit.origin[2] - anchor[2]) > 40 || DestRefused(b, i + 2))
			continue;
		float distance = Dist(exit.origin, anchor);
		if (distance >= best)
			continue;
		vec3_t end;
		VectorCopy(exit.origin, end);
		end[2] = foot.origin[2];
		trace_t wall = gi.trace(foot.origin, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
		if (wall.startsolid || wall.fraction == 1 || !(wall.contents & CONTENTS_LADDER))
			continue;
		if (chase && (Dist(ent->s.origin, foot.origin) > 384 || fabsf(ent->s.origin[2] - foot.origin[2]) > 40))
			continue;
		/* A graph query proves both walking legs in the search, not by a
		 * straight sweep from the landing to a target behind a corner. */
		if (links) {
			links->push_back(i);
			continue;
		}
		if (chase && !CommonReach(ent, exit.origin, anchor))
			continue;
		ladder = i;
		best = distance;
	}
	return ladder;
}

void Bot_SurvivalApproach(edict_t *ent, const vec3_t *points, int count)
{
	Bot &b = g_bots[G_EdictNum(ent)];
	if (!b.inuse || !b.common_infected || !CommonNavEnabled() || count <= 0 ||
	    count > (int)(sizeof(b.common_path) / sizeof(vec3_t)))
		return;
	int base = Bot_WaypointSurvivalBaseNode(ent->s.origin);
	if (!base) return;
	/* Seed only the private stack. Keep the normal base goal, wake delay,
	 * sight and hearing. A changed goal or a stalled turn still replans.
	 * Never publish this partial leg as a complete route to other bots. */
	VectorCopy(g_wps.wp[base].origin, b.common_goal);
	for (int i = 0; i < count; ++i)
		VectorCopy(points[i], b.common_path[count - i - 1]);
	b.common_left = count;
	b.common_length = 0;
	b.common_progress_until = level.time + 4.0f; // up to 3s idle, then the usual 1s stall check
}

static void CommonIdleDestination(Bot *b, edict_t *ent)
{
	/* An unalerted infected still has an assault route.  Never replace it
	 * with a random local wander: the base node is the only idle objective. */
	if (b->dest_wp || g_wps.count < 1)
		return;
	int base = Bot_WaypointSurvivalBaseNode(ent->s.origin);
	/* A disconnected base can have a walkable approach below a ladder.
	 * Verify the authored rise against the brush; a vertical pair alone
	 * could be an elevator. Never consult a live player for this route. */
	static cvar_t *fallback = gi.cvar("om_survival_common_base_fallback", "0", 0);
	b->common_ladder = 0;
	b->common_chase_ladder = false;
	vec3_t anchor;
	if (!base && fallback->value && CommonNavEnabled() && GM_SurvivalBaseAnchor(anchor)) {
		b->common_ladder = CommonLadderNear(b, ent, anchor, false);
		if (b->common_ladder)
			base = b->common_ladder + 2;
		if (base && gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_BASE_FALLBACK ent %d t %.2f anchor %s wp %d\n",
			           G_EdictNum(ent), level.time, vtos(anchor), base);
	}
	if (base > 0 && !DestRefused(b, base)) {
		b->dest_wp = base;
		VectorCopy(g_wps.wp[base].origin, b->dest_origin);
	}
}

static bool CommonGalleryFloor(edict_t *ent, const vec3_t p)
{
	vec3_t down = {p[0], p[1], p[2] - 18};
	trace_t floor = gi.trace(p, ent->mins, ent->maxs, down, ent, MASK_DEADSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
	return !floor.startsolid && floor.fraction < 1 && floor.plane.normal[2] >= 0.7f &&
	       !(floor.contents & (CONTENTS_LAVA | CONTENTS_SLIME));
}

/* A floating team spawn can be below a gallery with no WRS ladder pair.
 * Locate the brush by sweeping a strip from both sides of each axis. Only
 * accept a real ladder face with a clear shaft and a supported exit. */
static int CommonGallery(Bot *b, edict_t *ent, const vec3_t anchor)
{
	vec3_t centre;
	VectorCopy(b->dest_origin, centre);
	centre[2] += 80;
	for (int axis = 0; axis < 2; ++axis) {
		vec3_t mins = {}, maxs = {}, start, end;
		mins[1 - axis] = -192;
		maxs[1 - axis] = 192;
		VectorCopy(centre, start);
		VectorCopy(centre, end);
		start[axis] -= 192;
		end[axis] += 192;
		trace_t lo = gi.trace(start, mins, maxs, end, ent, CONTENTS_LADDER);
		trace_t hi = gi.trace(end, mins, maxs, start, ent, CONTENTS_LADDER);
		if (lo.startsolid || hi.startsolid || lo.fraction == 1 || hi.fraction == 1 ||
		    hi.endpos[axis] - lo.endpos[axis] > 64)
			return 0;
		centre[axis] = (lo.endpos[axis] + hi.endpos[axis]) * 0.5f;
	}
	for (int side = 0; side < 4; ++side) {
		vec3_t from;
		VectorCopy(centre, from);
		from[side / 2] += side % 2 ? -48 : 48;
		trace_t wall = gi.trace(from, ent->mins, ent->maxs, centre, ent, MASK_DEADSOLID);
		if (wall.startsolid || wall.fraction == 1 || !(wall.contents & CONTENTS_LADDER))
			continue;
		vec3_t down, up;
		VectorCopy(wall.endpos, down);
		down[2] -= 112;
		trace_t foot = gi.trace(wall.endpos, ent->mins, ent->maxs, down, ent, MASK_DEADSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
		if (foot.startsolid || foot.fraction == 1 || foot.plane.normal[2] < 0.7f ||
		    (foot.contents & (CONTENTS_LAVA | CONTENTS_SLIME)))
			continue;
		VectorCopy(centre, up);
		up[2] += 160;
		trace_t top = gi.trace(up, ent->mins, ent->maxs, centre, ent, CONTENTS_LADDER);
		if (top.startsolid || top.fraction == 1)
			continue;
		VectorCopy(wall.endpos, up);
		up[2] = top.endpos[2] + 4;
		trace_t shaft = gi.trace(foot.endpos, ent->mins, ent->maxs, up, ent, MASK_DEADSOLID);
		if (shaft.startsolid || shaft.fraction < 1)
			continue;
		VectorMA(up, -48, wall.plane.normal, down);
		trace_t over = gi.trace(up, ent->mins, ent->maxs, down, ent, MASK_DEADSOLID);
		if (over.startsolid || over.fraction < 1 || !CommonGalleryFloor(ent, down))
			continue;
		int room = 0;
		float best = 384;
		for (const BotSpawnRef &spot : g_wps.spawns) {
			if (spot.cls != 2 || !spot.wp || DestRefused(b, spot.wp))
				continue;
			const float *p = g_wps.wp[spot.wp].origin;
			if (fabsf(p[2] - top.endpos[2]) <= 32 && Dist(p, anchor) < best) {
				room = spot.wp;
				best = Dist(p, anchor);
			}
		}
		if (room) {
			VectorCopy(foot.endpos, b->common_hatch_foot);
			VectorCopy(down, b->common_hatch_exit);
			b->common_ladder = -1;
			return room;
		}
	}
	return 0;
}

/* The last connected WRS node can be in the courtyard below the defended
 * rooms. Continue to an authored team landing, not a hidden player's origin.
 * Spawn waypoints need not have incoming WRS links; CommonFollow validates
 * the walk independently. Never change floors by moving the entity. */
static void CommonBaseLanding(Bot *b, edict_t *ent)
{
	static cvar_t *rooms = gi.cvar("om_survival_common_rooms", "0", 0);
	if (!rooms->value || Dist(ent->s.origin, b->dest_origin) > 144)
		return;
	/* A team landing can be a side room, not the defended room. Finish
	 * the ascent first, then seek an inner spawn on the same floor. */
	static cvar_t *inner = gi.cvar("om_survival_common_inner_room", "0", 0);
	const bool upstairs = g_wps.wp[b->dest_wp].spawn != 0;
	vec3_t anchor;
	if (upstairs && (!inner->value || fabsf(ent->s.origin[2] - b->dest_origin[2]) > 18 ||
	                 !GM_SurvivalBaseAnchor(anchor) || Dist(b->dest_origin, anchor) <= 384))
		return;
	int landing = 0;
	float best = upstairs ? 384 : 640;
	for (const BotSpawnRef &spot : g_wps.spawns) {
		if (spot.cls != 2 || !spot.wp || spot.wp == b->dest_wp || DestRefused(b, spot.wp))
			continue;
		const float *p = g_wps.wp[spot.wp].origin;
		float distance = Dist(upstairs ? anchor : b->dest_origin, p);
		bool floor = upstairs ? fabsf(p[2] - b->dest_origin[2]) <= 18 : p[2] > b->dest_origin[2] + 40;
		if (floor && distance < best) {
			landing = spot.wp;
			best = distance;
		}
	}
	/* The last route node can also overlook a lower defender entrance.
	 * Only descend towards the flag if no existing ascent was found. */
	static cvar_t *lower = gi.cvar("om_survival_common_lower_room", "0", 0);
	if (lower->value && !landing && !upstairs && !b->common_ladder && GM_SurvivalBaseAnchor(anchor)) {
		for (const BotSpawnRef &spot : g_wps.spawns) {
			if (spot.cls != 2 || !spot.wp || DestRefused(b, spot.wp))
				continue;
			const float *p = g_wps.wp[spot.wp].origin;
			float drop = b->dest_origin[2] - p[2];
			float distance = Dist(b->dest_origin, p);
			if (drop > 18 && drop <= 144 && distance < best && Dist(p, anchor) < Dist(b->dest_origin, anchor)) {
				landing = spot.wp;
				best = distance;
			}
		}
	}
	if (!landing)
		return;
	static cvar_t *gallery = gi.cvar("om_survival_common_gallery", "0", 0);
	if (gallery->value && !upstairs && !b->common_ladder && inner->value &&
	    !CommonGalleryFloor(ent, g_wps.wp[landing].origin) && GM_SurvivalBaseAnchor(anchor)) {
		int room = CommonGallery(b, ent, anchor);
		if (room)
			landing = room;
	}
	b->dest_wp = landing;
	VectorCopy(g_wps.wp[landing].origin, b->dest_origin);
	b->cur_wp = b->common_left = b->common_length = 0;
	b->common_retry = 0;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CI_ROOM ent %d t %.2f from %s to %s wp %d\n", G_EdictNum(ent), level.time,
		           vtos(ent->s.origin), vtos(b->dest_origin), landing);
}

/* Sample a supported walk, not a diagonal ray between endpoints. Moving
 * clients are handled by Finalize, never baked into the floor graph. */
static bool CommonWalk(edict_t *ent, const vec3_t from, const vec3_t to, vec3_t land)
{
	int steps = (int)ceilf(HDist(from, to) / 16.0f);
	VectorCopy(from, land);
	for (int i = 1; i <= steps; ++i) {
		vec3_t start, end;
		VectorCopy(land, start);
		start[2] += 0.125f;
		float t = (float)i / steps;
		VectorSet(end, from[0] + t * (to[0] - from[0]), from[1] + t * (to[1] - from[1]), start[2]);
		/* Raising the hull unconditionally rejects low door lintels. */
		trace_t across = gi.trace(start, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
		if (across.startsolid || across.fraction < 1.0f) {
			/* A narrow staircase can have two risers in one sample. */
			if (HDist(start, end) > 8.01f) {
				vec3_t mid;
				VectorCopy(land, mid);
				mid[0] = (mid[0] + end[0]) * 0.5f;
				mid[1] = (mid[1] + end[1]) * 0.5f;
				vec3_t half;
				if (!CommonWalk(ent, land, mid, half) || !CommonWalk(ent, half, end, land))
					return false;
				continue;
			}
			VectorCopy(land, start);
			start[2] += 18;
			trace_t up = gi.trace(land, ent->mins, ent->maxs, start, ent, MASK_DEADSOLID);
			if (up.startsolid || up.allsolid)
				return false;
			end[2] = up.endpos[2];
			across = gi.trace(up.endpos, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
			if (across.startsolid || across.fraction < 1.0f)
				return false;
		}
		end[2] = land[2] - 144.0f;
		trace_t down = gi.trace(across.endpos, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
		if (down.startsolid || down.fraction == 1.0f || down.plane.normal[2] < 0.7f ||
		    (down.contents & (CONTENTS_LAVA | CONTENTS_SLIME)))
			return false;
		VectorCopy(down.endpos, land);
	}
	return true;
}

static bool CommonReach(edict_t *ent, const vec3_t from, const vec3_t to)
{
	vec3_t floor;
	return CommonWalk(ent, from, to, floor) && fabsf(floor[2] - to[2]) <= 18;
}

/* Local idle only. Never consult the survivor, consume combat RNG or
 * borrow the pursuit path. A blocked walker rests instead of pushing. */
static void CommonWander(Bot *b, edict_t *ent)
{
	if (!ent->groundentity || (!b->common_walking && level.time < b->common_wander_until))
		return;
	std::minstd_rand roll(level.framenum * 257u + G_EdictNum(ent));
	roll.discard(2); /* adjacent spawn slots have almost identical first draws */
	if (!b->common_walking && b->common_wander_until > 0) {
		for (int i = 0; i < 4; ++i) {
			float yaw = std::uniform_real_distribution<float>(0, 360)(roll);
			float distance = std::uniform_real_distribution<float>(72, 144)(roll);
			DirPoint(ent, yaw, distance, 0, b->common_wander_goal);
			if (!CommonReach(ent, ent->s.origin, b->common_wander_goal))
				continue;
			b->common_walking = true;
			b->common_wander_until = level.time + 2.0f;
			break;
		}
	}
	if (level.time < b->common_wander_until && HDist(ent->s.origin, b->common_wander_goal) > 14) {
		float yaw = YawTo(ent->s.origin, b->common_wander_goal);
		vec3_t ahead;
		DirPoint(ent, yaw, 16, 0, ahead);
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, ahead, ent, MASK_PLAYERSOLID);
		if (!(tr.ent && tr.ent->client) && CommonReach(ent, ent->s.origin, ahead)) {
			b->view_yaw = yaw;
			b->fwd = 110;
			return;
		}
	}
	b->common_walking = false;
	b->common_wander_until = level.time + std::uniform_real_distribution<float>(1, 3)(roll);
}

static bool CommonRejoin(Bot *b, edict_t *ent, const vec3_t goal);
static bool CommonMantle(Bot *b, edict_t *ent, edict_t *target, const float *sample = nullptr,
                         float *takeoff = nullptr, bool *clipped = nullptr);

/* Bounded weighted A*. Cells on overlapping floors are distinct. Only
 * commit a complete path; unsupported moves still use authored WRS links. */
static void CommonPlan(Bot *b, edict_t *ent, const vec3_t goal, bool &waitAtLink)
{
	auto begin = std::chrono::steady_clock::now();
	struct Cell { vec3_t p; int x, y, parent; float cost; bool via = false; int ladder = 0; };
	using Key = std::tuple<int, int, int>;
	auto key = [](const Cell &c) { return Key(c.x, c.y, (int)floorf(c.p[2] / 32)); };
	std::map<Key, int> best;
	std::vector<Cell> cells(1);
	std::priority_queue<std::pair<float, int>> open;
	VectorCopy(ent->s.origin, cells[0].p);
	best[key(cells[0])] = 0;
	open.emplace(0, 0);
	static cvar_t *mantleLink = gi.cvar("om_survival_common_mantle_link", "0", 0);
	/* Leave a moving file alone. On an empty route the root below is
	 * the position of the last miss; retry only within one hull radius. */
	bool stalled = mantleLink->value && b->common_retry > 0 && !b->common_left && !b->common_length &&
	               Dist(goal, b->common_goal) <= 32 && Dist(b->common_path[0], ent->s.origin) <= ent->maxs[0];
	b->common_retry = level.time + 1.0f;
	b->common_progress_until = level.time + 1.0f;
	const Bot *column = nullptr;
	/* Nearby starts sample different grids. Join a packmate's complete
	 * route only through a walkable approach to the same destination.
	 * Paths run backwards, so the first reachable cell skips the most. */
	if (game.maxclients > MAX_NET_CLIENTS) {
		/* Side spawns can be more than one corridor away from the main
		 * column. Only extend the supported walk to an idle assault route,
		 * never a shortcut in pursuit of a moving survivor. */
		static cvar_t *join = gi.cvar("om_survival_common_join", "0", 0);
		/* A shouted target does not change the physical approach to the
		 * same building. The last leg to the survivor remains private. */
		bool approach = goal == b->dest_origin && CommonShareApproach();
		float join_range = join->value && (!b->common_target || approach) ? 384.0f : 192.0f;
		static cvar_t *fork = gi.cvar("om_survival_common_fork", "0", 0);
		bool split = fork->value && b->common_state == CI_IDLE && !b->common_target &&
		             goal == b->dest_origin && HDist(ent->s.origin, goal) > 768 && CommonCrowdSize();
		/* Stable preference between leaders, not a new roll at each join. */
		int first = (int)maxclients->value + 1;
		for (int slot = game.maxclients; slot >= first; --slot) {
			int n = split && (G_EdictNum(ent) & 1) ? first + (game.maxclients - slot) : slot;
			const Bot &peer = g_bots[n];
			if (&peer == b || !peer.inuse || !peer.common_length ||
			    (peer.common_target != b->common_target && !(approach && !peer.common_target)) ||
			    Dist(peer.common_goal, goal) > 32)
				continue;
			if (split && !column && !b->common_left && peer.common_length >= 24 &&
			    Dist(peer.common_path[peer.common_length - 1], ent->s.origin) <= 512)
				column = &peer;
			/* Include already traversed cells: a later spawn needs the
			 * entrance to a corridor even after the leader has left it. */
			for (int i = 0; i < peer.common_length; ++i) {
				if (Dist(ent->s.origin, peer.common_path[i]) > join_range || !CommonReach(ent, ent->s.origin, peer.common_path[i]))
					continue;
				if (gix.cvar_value("om_botdebug") >= 4 && Dist(ent->s.origin, peer.common_path[i]) > 192)
					gi.dprintf("CI_JOIN ent %d t %.2f peer %d from %s to %s\n", G_EdictNum(ent), level.time,
					           n, vtos(ent->s.origin), vtos(peer.common_path[i]));
				b->common_left = i + 1;
				b->common_length = 0;
				b->common_edge = false;
				memcpy(b->common_path, peer.common_path, b->common_left * sizeof(vec3_t));
				VectorCopy(peer.common_goal, b->common_goal);
				return;
			}
		}
	}
	/* Prefer an available pack route over repairing a private approach. */
	if (b->common_left && CommonRejoin(b, ent, goal)) {
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_REJOIN ent %d t %.2f from %s step %s left %d\n", G_EdictNum(ent), level.time,
			           vtos(ent->s.origin), vtos(b->common_path[b->common_left - 1]), b->common_left);
		return;
	}
	/* At a crowded bend the coarse grid can keep missing the same exit.
	 * Retry the grid that actually found it, never a borrowed path. */
	static cvar_t *retryGrid = gi.cvar("om_survival_common_retry_grid", "0", 0);
	bool retryFine = retryGrid->value && b->common_length && b->common_left && b->common_fine &&
	                 b->common_state == CI_CHASE && b->common_target && goal != b->dest_origin &&
	                 Dist(goal, b->common_goal) <= 32 && fabsf(ent->s.origin[2] - goal[2]) <= 18;
	VectorCopy(goal, b->common_goal);
	b->common_left = b->common_length = 0;
	b->common_edge = false;
	static cvar_t *navLinks = gi.cvar("om_survival_common_nav_links", "0", 0);
	bool seekLink = navLinks->value && !b->common_ladder && b->common_state == CI_CHASE &&
	                b->common_target && goal == b->common_target->s.origin && ent->groundentity &&
	                goal[2] > ent->s.origin[2] + 40 && HDist(ent->s.origin, goal) < 768 &&
	                gix.cvar_value("om_survival_common_rooms") && gix.cvar_value("om_survival_common_ladder_chase");
	std::vector<int> links;
	if (seekLink)
		CommonLadderNear(b, ent, goal, true, &links);
	/* A runner on the lip can block the local rise even at close range.
	 * Remember failed roots, but don't reroute the file behind it or a
	 * moving approach that hasn't reached the wall yet. */
	static cvar_t *nearMantle = gi.cvar("om_survival_common_mantle_near", "0", 0);
	bool seekMantle = mantleLink->value && seekLink && links.empty() && CommonMantleEnabled(b) &&
	                  !b->survival_climb_top && level.time >= b->survival_limp_until &&
	                  !(ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG))) &&
	                  b->common_target->groundentity;
	if (seekMantle && HDist(ent->s.origin, goal) <= 192) {
		seekMantle = false;
		if (nearMantle->value && goal[2] - ent->s.origin[2] <= 104) {
			vec3_t up;
			VectorCopy(ent->s.origin, up);
			up[2] = goal[2] + 20;
			trace_t rise = gi.trace(ent->s.origin, ent->mins, ent->maxs, up, ent, MASK_PLAYERSOLID);
			edict_t *above = rise.ent;
			const Bot *peer = above && above->client ? BotFor(above) : nullptr;
			/* A fresh landing is still clearing the edge. Start counting
			 * misses only after that runner's climb has finished. */
			seekMantle = peer && peer->common_infected && peer->common_target == b->common_target &&
			             Alive(above) && above->groundentity && fabsf(above->s.origin[2] - goal[2]) <= 2 &&
			             level.time >= peer->survival_climb_cool;
		}
	}
	bool viaMantle = false;
	if (game.maxclients > MAX_NET_CLIENTS) {
		/* Avoid synchronizing a whole batch of expensive misses on one
		 * server tick. The authored route stays available between tries. */
		static int frame = -1, searches;
		if (frame != level.framenum) {
			frame = level.framenum;
			searches = 0;
		}
		if (++searches > 2) {
			b->common_retry = level.time + 0.05f;
			/* Deferred is not unreachable. Do not start a competing
			 * waypoint jump in the shaft while waiting for a search. */
			for (int link : links) {
				if (HDist(ent->s.origin, g_wps.wp[link].origin) < 64) {
					waitAtLink = true;
					break;
				}
			}
			return;
		}
	}
	/* An actor-relative grid can miss the stair entrance from either side,
	 * including the level landing. Keep the first sweep at the real origin. */
	static cvar_t *landing = gi.cvar("om_survival_common_landing", "0", 0);
	/* A fallback waypoint on the survivor's floor can still require the
	 * narrow stair grid when returning from a distant side room. */
	static cvar_t *farStairs = gi.cvar("om_survival_common_far_stairs", "0", 0);
	bool returning = farStairs->value && b->common_state == CI_CHASE && b->common_target &&
	                 goal == b->dest_origin && goal[2] > ent->s.origin[2] + 40 &&
	                 Dist(goal, b->common_target->s.origin) <= 32;
	bool aligned = HDist(ent->s.origin, goal) < (returning ? 1024 : 768) && gix.cvar_value("om_survival_common_rooms") != 0 &&
	               (goal[2] > ent->s.origin[2] + 40 ||
	                (landing->value && b->common_target && goal != b->dest_origin && CommonCrowdSize()));
	static cvar_t *refine = gi.cvar("om_survival_common_refine", "0", 0);
	retryFine = retryFine && !aligned;
	aligned = aligned || retryFine;
	int finish = 0;
	int merge = 0, tail = 0;
	vec3_t flank = {};
	const float *origin = column ? column->common_path[column->common_length - 1] : nullptr;
	const int capacity = (int)(sizeof(b->common_path) / sizeof(vec3_t));
	while (cells.size() < 2048) {
		/* Try the other grid at most once, within the same cell budget. */
		if (open.empty()) {
			static cvar_t *resample = gi.cvar("om_survival_common_resample", "0", 0);
			if (aligned != retryFine || (!retryFine && !resample->value) || !b->common_target ||
			    b->common_state != CI_CHASE || goal == b->dest_origin || fabsf(ent->s.origin[2] - goal[2]) > 18)
				break;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_RESAMPLE ent %d t %.2f cells %d\n", G_EdictNum(ent), level.time, (int)cells.size());
			aligned = !aligned;
			best.clear();
			best[key(cells[0])] = 0;
			open.emplace(0, 0);
		}
		int index = open.top().second;
		open.pop();
		Cell c = cells[index];
		if (!c.ladder && best[key(c)] != index)
			continue;
		vec3_t endPoint;
		VectorCopy((merge ? cells[merge].p : goal), endPoint);
		if ((!merge || c.via) && HDist(c.p, endPoint) <= 64 && CommonReach(ent, c.p, endPoint)) {
			int steps = 0;
			for (int i = index; i && steps <= capacity; i = cells[i].parent)
				++steps;
			if (merge) {
				float extra = c.cost + Dist(c.p, endPoint) - cells[merge].cost;
				if (steps + tail <= capacity && extra <= 0.4f * cells[finish].cost) {
					cells[merge].parent = index;
					if (gix.cvar_value("om_botdebug") >= 4)
						gi.dprintf("CI_FORK ent %d t %.2f via %s merge %s extra %.0f\n", G_EdictNum(ent),
						           level.time, vtos(flank), vtos(endPoint), extra);
				}
				break;
			}
			/* Only the final idle march can compact its private search tree:
			 * pursuit may still refine it. Keep turns and the first step. */
			static cvar_t *march = gi.cvar("om_survival_common_long_march", "0", 0);
			if (steps > capacity && march->value && !b->common_target &&
			    b->common_state == CI_IDLE && goal == b->dest_origin) {
				steps = 0;
				for (int i = index; i && steps <= capacity; i = cells[i].parent) {
					Cell &end = cells[i];
					const Cell &mid = cells[end.parent];
					const Cell &start = cells[mid.parent];
					if (mid.parent && end.x - mid.x == mid.x - start.x && end.y - mid.y == mid.y - start.y &&
					    CommonReach(ent, start.p, end.p))
						end.parent = mid.parent;
					++steps;
				}
			}
			float cost = c.cost + Dist(c.p, goal);
			if (steps <= capacity && (!finish || cost < cells[finish].cost + Dist(cells[finish].p, goal))) {
				finish = index;
				b->common_fine = aligned;
			}
			/* A second independent column keeps its own exit from spawn and
			 * the final approach. Search only the middle of the march within
			 * the original budget. Until a complete splice the old chain wins. */
			if (column && finish && cells.size() < 512 && steps <= 64 && HDist(origin, goal) > 1280) {
				vec3_t axis, offset;
				VectorSubtract(goal, origin, axis);
				VectorSubtract(cells[0].p, origin, offset);
				float side = offset[0] * axis[1] > offset[1] * axis[0] ? 0.25f : -0.25f;
				/* Spawn order changes with wave size. Prefer the side opposite
				 * the leader's middle third, not its position at spawn. */
				static cvar_t *forkSide = gi.cvar("om_survival_common_fork_side", "0", 0);
				if (forkSide->value) {
					float bias = 0;
					for (int i = column->common_length / 3; i < column->common_length * 2 / 3; ++i) {
						VectorSubtract(column->common_path[i], origin, offset);
						bias += offset[0] * axis[1] - offset[1] * axis[0];
					}
					if (bias != 0)
						side = bias < 0 ? 0.25f : -0.25f;
				}
				VectorMA(origin, 0.5f, axis, flank);
				flank[0] += side * axis[1];
				flank[1] -= side * axis[0];
				int root = finish;
				while (cells[root].cost > 0.25f * cells[finish].cost) {
					if (cells[root].cost >= 0.75f * cells[finish].cost) {
						merge = root;
						++tail;
					}
					root = cells[root].parent;
				}
				best.clear();
				best[key(cells[root])] = root;
				open = {};
				open.emplace(0, root);
				continue;
			}
			/* A coarse grid can miss a doorway and send the entire pack
			 * across the map. Spend only the remaining cell budget on the
			 * stair grid; keep the first chain if refinement fails. */
			if (refine->value && !aligned && !retryFine && b->common_target && goal != b->dest_origin &&
			    cost > 1536 && cost > 4 * Dist(ent->s.origin, goal)) {
				if (gix.cvar_value("om_botdebug") >= 4)
					gi.dprintf("CI_REFINE ent %d t %.2f coarse %.0f cells %d\n", G_EdictNum(ent), level.time, cost, (int)cells.size());
				aligned = true;
				best.clear();
				best[key(cells[0])] = 0;
				open = {};
				open.emplace(0, 0);
				continue;
			}
			break;
		}
		/* The probe validates the whole suffix, including the walk from
		 * the landing to the survivor. Only store the approach: recheck
		 * clearance against the live crowd before taking off. */
		vec3_t foot;
		bool clipped = false;
		if (seekMantle && stalled && index && HDist(c.p, goal) <= 192 &&
		    CommonMantle(b, ent, b->common_target, c.p, foot, &clipped)) {
			int steps = 1;
			for (int i = index; i && steps <= capacity; i = cells[i].parent)
				++steps;
			if (steps <= capacity) {
				VectorCopy(foot, b->common_path[0]);
				b->common_left = 1;
				finish = index;
				b->common_edge = clipped;
				viaMantle = true;
				if (gix.cvar_value("om_botdebug") >= 4)
					gi.dprintf("CI_NAV_MANTLE ent %d t %.2f via %s foot %s\n", G_EdictNum(ent),
					           level.time, vtos(c.p), vtos(foot));
				break;
			}
		}
		/* One exact, off-grid landing per directed link. Its walking
		 * neighbours rejoin the same world grid as ordinary steps. */
		for (int &link : links) {
			if (!link || cells.size() >= 2048)
				continue;
			const float *foot = g_wps.wp[link].origin;
			if (HDist(c.p, foot) > 64 || !CommonReach(ent, c.p, foot))
				continue;
			Cell exit = {};
			VectorCopy(g_wps.wp[link + 2].origin, exit.p);
			exit.x = (int)(roundf(exit.p[0] / 32) - roundf(cells[0].p[0] / 32));
			exit.y = (int)(roundf(exit.p[1] / 32) - roundf(cells[0].p[1] / 32));
			exit.parent = index;
			exit.ladder = link;
			exit.cost = c.cost + Dist(c.p, foot) + Dist(foot, exit.p);
			open.emplace(-exit.cost - 1.4f * Dist(exit.p, goal), (int)cells.size());
			cells.push_back(exit);
			link = 0;
		}
		for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
			if (!dx && !dy)
				continue;
			vec3_t end = {c.p[0] + dx * 48.0f, c.p[1] + dy * 48.0f, c.p[2]};
			if (merge) {
				end[0] = origin[0] + (roundf((c.p[0] - origin[0]) / 32) + dx) * 32;
				end[1] = origin[1] + (roundf((c.p[1] - origin[1]) / 32) + dy) * 32;
			} else if (aligned) {
				end[0] = (roundf(c.p[0] / 32) + dx) * 32;
				end[1] = (roundf(c.p[1] / 32) + dy) * 32;
			}
			Cell next = {{}, c.x + dx, c.y + dy, index, 0};
			if (!CommonWalk(ent, c.p, end, next.p))
				continue;
			next.cost = c.cost + Dist(c.p, next.p);
			auto old = best.find(key(next));
			if (old != best.end() && cells[old->second].cost <= next.cost + 0.01f)
				continue;
			int id = (int)cells.size();
			best[key(next)] = id;
			float priority = -next.cost - 1.4f * Dist(next.p, endPoint);
			if (merge) {
				next.via = c.via || HDist(next.p, flank) <= 160;
				if (!next.via)
					priority = -next.cost - 3.0f * HDist(next.p, flank) - 1.4f * HDist(flank, endPoint);
			}
			cells.push_back(next);
			open.emplace(priority, id);
		}
	}
	for (int i = finish; i; i = cells[i].parent) {
		/* Commit only after reaching the target. Publish the approach to
		 * walkers, never a shortcut across the shaft. PMove owns the lift;
		 * on landing the chase resumes against the live target. */
		if (cells[i].ladder) {
			b->common_ladder = cells[i].ladder;
			b->common_chase_ladder = true;
			b->cur_wp = b->dest_wp = b->common_left = 0;
			VectorCopy(g_wps.wp[b->common_ladder].origin, b->common_goal);
			VectorCopy(b->common_goal, b->common_path[0]);
			b->common_left = 1;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_NAV_LINK ent %d t %.2f foot %s exit %s goal %s\n", G_EdictNum(ent),
				           level.time, vtos(b->common_goal), vtos(cells[i].p), vtos(goal));
			continue;
		}
		VectorCopy(cells[i].p, b->common_path[b->common_left]);
		++b->common_left;
	}
	/* A takeoff slot is not a shared walk to the upper floor. */
	b->common_length = viaMantle ? 0 : b->common_left;
	if (seekMantle && !b->common_left)
		VectorCopy(cells[0].p, b->common_path[0]);
	if (b->common_length && b->common_length < capacity) {
		VectorCopy(cells[0].p, b->common_path[b->common_length]);
		++b->common_length;
	}
	if (gix.cvar_value("om_botdebug") >= 4) {
		trace_t fit = gi.trace(goal, ent->mins, ent->maxs, goal, ent, MASK_DEADSOLID);
		double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
		gi.dprintf("CI_NAV ent %d t %.2f from %s goal %s solid %d cells %d path %d ms %.2f\n", G_EdictNum(ent),
		           level.time, vtos(ent->s.origin), vtos(goal), (int)fit.startsolid, (int)cells.size(), b->common_left, ms);
	}
}

/* The next cell is in shortcut range but the hull cannot cut the bend.
 * Yield one tick only to a leader moving into the corner. A stopped
 * leader or a waiting follower must not reserve it indefinitely. */
static bool CommonTurnReserved(const Bot *b, edict_t *ent, int i)
{
	static cvar_t *reserve = gi.cvar("om_survival_common_reserve", "0", 0);
	if (!reserve->value || !i || b->common_state != CI_CHASE || !b->common_target || !ent->groundentity ||
	    !CommonPackEnabled() || fabsf(b->common_goal[2] - ent->s.origin[2]) > 40 ||
	    Dist(ent->s.origin, b->common_goal) <= 384 || HDist(ent->s.origin, b->common_path[i - 1]) >= 144)
		return false;
	const float *turn = b->common_path[i];
	float distance = Dist(ent->s.origin, turn);
	if (distance < 48 || distance > 96)
		return false;
	for (int n = game.maxclients; n > (int)maxclients->value; --n) {
		const Bot &peer = g_bots[n];
		if (&peer == b || !peer.inuse || peer.common_target != b->common_target || peer.common_state != CI_CHASE ||
		    peer.pack_left || peer.common_left < 2 || !Alive(g_edicts + n) ||
		    Dist(peer.common_path[peer.common_left - 1], turn) > 1 ||
		    Dist(peer.common_path[peer.common_left - 2], b->common_path[i - 1]) > 1)
			continue;
		vec3_t toward;
		VectorSubtract(turn, g_edicts[n].s.origin, toward);
		toward[2] = 0;
		float ahead = VectorLength(toward);
		if (ahead < 48 && DotProduct(toward, g_edicts[n].velocity) > 40 * ahead) {
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_RESERVE ent %d t %.2f leader %d turn %s dist %.1f ahead %.1f\n",
				           G_EdictNum(ent), level.time, n, vtos(turn), distance, ahead);
			return true;
		}
	}
	return false;
}

static bool CommonDropEnabled()
{
	static cvar_t *drop = gi.cvar("om_survival_common_drop", "0", 0);
	return drop->value != 0;
}

static void CommonDropStart(Bot *b, const vec3_t floor, bool stepped = false, bool sill = false)
{
	b->common_drop_step = stepped;
	b->common_drop_sill = sill;
	VectorCopy(floor, b->common_drop);
	VectorCopy(b->common_target->s.origin, b->common_drop_goal);
	b->common_drop_until = level.time + 0.9f;
}

/* A neighbouring shoulder can be a fraction higher than the current one.
 * Test PMove's step clearance, including the descent from the raised sweep.
 * Only steer: never move the hull or step through a wall. */
static bool CommonStepExitEnabled()
{
	static cvar_t *stepExit = gi.cvar("om_survival_common_step_exit", "0", 0);
	return stepExit->value != 0;
}

static bool CommonDropAcross(edict_t *ent, vec3_t over, bool allowStep, bool continuing = false)
{
	trace_t across = gi.trace(ent->s.origin, ent->mins, ent->maxs, over, ent, MASK_PLAYERSOLID);
	if (!allowStep || !CommonStepExitEnabled() || across.fraction == 1)
		return across.fraction == 1 && (continuing || !across.startsolid);
	if (across.startsolid || !across.ent || !across.ent->client ||
	    across.ent->s.origin[2] + across.ent->maxs[2] > ent->s.origin[2] + ent->mins[2] + 18)
		return false;
	vec3_t up;
	VectorCopy(ent->s.origin, up);
	up[2] += 18;
	trace_t rise = gi.trace(ent->s.origin, ent->mins, ent->maxs, up, ent, MASK_PLAYERSOLID);
	if (rise.startsolid || rise.fraction < 1)
		return false;
	over[2] = up[2];
	across = gi.trace(up, ent->mins, ent->maxs, over, ent, MASK_PLAYERSOLID);
	return !across.startsolid && across.fraction == 1;
}

/* A gap directly below can be narrower than one tick of momentum. */
static bool CommonDropFloor(edict_t *ent, const vec3_t from, float height)
{
	vec3_t down;
	VectorCopy(from, down);
	down[2] = height - 18;
	trace_t floor = gi.trace(from, ent->mins, ent->maxs, down, ent, MASK_PLAYERSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
	return !floor.startsolid && floor.fraction < 1 && floor.plane.normal[2] >= 0.7f &&
	       !(floor.ent && floor.ent->client) && !(floor.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) &&
	       fabsf(floor.endpos[2] - height) <= 18;
}

/* Don't reverse onto the same shoulders on the first airborne tick.
 * Recheck the landing column: a runner may have filled it since takeoff. */
static bool CommonDropContinue(Bot *b, edict_t *ent)
{
	if (level.time >= b->common_drop_until || !CommonDropEnabled())
		return false;
	static cvar_t *descent = gi.cvar("om_survival_common_descent", "0", 0);
	vec3_t over;
	VectorCopy(b->common_drop, over);
	over[2] = ent->s.origin[2];
	/* Coasting off a shoulder is not touchdown. Don't sprint back on
	 * the unsupported tick before gravity starts the fall. Once falling,
	 * let the normal steering respond to runners crossing underneath. */
	if (descent->value && !ent->groundentity && ent->velocity[2] == 0 &&
	    HDist(ent->s.origin, over) <= 16 && over[2] > b->common_drop[2] + 18 &&
	    Dist(b->common_target->s.origin, b->common_drop_goal) <= 32 &&
	    HDist(b->common_drop_goal, over) <= 208 + 1) {
		/* If a short turn back toward the victim is clear, keep chasing
		 * instead of carrying the runner farther out of the fight. */
		vec3_t next, back, below;
		DirPoint(ent, YawTo(ent->s.origin, b->common_target->s.origin), 8, 0, back);
		VectorCopy(back, below);
		below[2] -= 18;
		trace_t support = gi.trace(back, ent->mins, ent->maxs, below, ent, MASK_PLAYERSOLID);
		VectorMA(ent->s.origin, FRAMETIME, ent->velocity, next);
		if (!support.startsolid && support.fraction < 1 && support.ent && support.ent->client &&
		    CommonDropFloor(ent, ent->s.origin, b->common_drop[2]) &&
		    CommonDropAcross(ent, next, false) && CommonDropFloor(ent, next, b->common_drop[2])) {
			b->common_following_route = 1;
			b->fwd = b->side = 0;
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_DESCENT ent %d t %.2f from %s next %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(next));
			return true;
		}
	}
	if (over[2] > b->common_drop[2] + 18 && HDist(ent->s.origin, over) > 12 &&
	    Dist(b->common_target->s.origin, b->common_drop_goal) <= 32 &&
	    CommonDropAcross(ent, over, b->common_drop_step, true) &&
	    gi.trace(over, ent->mins, ent->maxs, b->common_drop, ent, MASK_PLAYERSOLID).fraction == 1) {
		b->view_yaw = YawTo(ent->s.origin, over);
		b->view_pitch = 0;
		b->common_following_route = 1;
		b->fwd = BotMax();
		/* Brake on the last shoulder, before air acceleration is too
		 * weak to prevent overshooting the checked landing column. */
		static cvar_t *brake = gi.cvar("om_survival_common_sill_brake", "0", 0);
		if (brake->value && b->common_drop_sill && ent->groundentity && ent->groundentity->client) {
			vec3_t delta;
			VectorSubtract(over, ent->s.origin, delta);
			if (DotProduct(delta, ent->velocity) * FRAMETIME > DotProduct(delta, delta)) {
				b->fwd = HDist(ent->s.origin, over) / FRAMETIME;
				if (gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_SILL_BRAKE ent %d t %.2f from %s to %s\n", G_EdictNum(ent), level.time,
					           vtos(ent->s.origin), vtos(b->common_drop));
			}
		}
		return true;
	}
	b->common_drop_until = 0;
	return false;
}

/* A one-body step needs a clear approach even when both individual
 * shortcuts pass. Admit the closest hull first, not both shoulders.
 * Re-evaluate occupancy each tick, without owning or changing the path. */
static void CommonGate(Bot *b, edict_t *ent, int i)
{
	static cvar_t *gate = gi.cvar("om_survival_common_gate", "0", 0);
	static cvar_t *clear = gi.cvar("om_survival_common_gate_clear", "0", 0);
	static cvar_t *release = gi.cvar("om_survival_common_gate_release", "0", 0);
	const float *here = ent->s.origin;
	if (!gate->value || b->common_state != CI_CHASE || !b->common_target || !ent->groundentity ||
	    !CommonPackEnabled() || Dist(here, b->common_goal) <= 384)
		return;
	const float *step = b->common_path[i];
	/* A runner carried on another's shoulders can catch the lintel and
	 * prevent the body below from stepping up. Drop beside the queue,
	 * only onto a clear floor at the height of the supporting runner. */
	edict_t *base = ent->groundentity;
	if (release->value && base->client && step[2] < here[2] - 40 &&
	    fabsf(base->s.origin[2] - b->common_goal[2]) <= 18) {
		const Bot *peer = BotFor(base);
		vec3_t ahead;
		DirPoint(ent, b->view_yaw, 32, 0, ahead);
		trace_t wall = gi.trace(here, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
		if (!peer || peer->common_target != b->common_target || wall.startsolid || wall.fraction == 1 ||
		    fabsf(wall.plane.normal[2]) > 0.01f)
			return;
		for (int angle : {60, -60, 90, -90}) {
			vec3_t out, down;
			float yaw = vectoyaw(wall.plane.normal) + angle;
			DirPoint(ent, yaw, 64, 0, out);
			trace_t across = gi.trace(here, ent->mins, ent->maxs, out, ent, MASK_PLAYERSOLID);
			if (across.startsolid || across.fraction < 1)
				continue;
			VectorCopy(out, down);
			down[2] = base->s.origin[2] - 18;
			trace_t floor = gi.trace(out, ent->mins, ent->maxs, down, ent, MASK_PLAYERSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
			if (floor.startsolid || floor.fraction == 1 || floor.plane.normal[2] < 0.7f ||
			    (floor.ent && floor.ent->client) || (floor.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
			    fabsf(floor.endpos[2] - base->s.origin[2]) > 1)
				continue;
			/* Do not replace the shared path from a mid-air grid origin. */
			b->common_progress_until = level.time + 1.0f;
			if (CommonDropEnabled())
				CommonDropStart(b, floor.endpos);
			b->view_yaw = anglemod(yaw);
			b->fwd = BotMax();
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_LINTEL ent %d t %.2f on %d to %s\n", G_EdictNum(ent), level.time, G_EdictNum(base), vtos(floor.endpos));
			return;
		}
	}
	if (fabsf(b->common_goal[2] - here[2]) > 18)
		return;
	if (i && step[2] <= here[2] + 1)
		step = b->common_path[i - 1];
	if (step[2] <= here[2] + 1 || step[2] > here[2] + 18 || HDist(here, step) > 144)
		return;
	vec3_t start, end;
	VectorCopy(here, start);
	VectorCopy(step, end);
	start[2] = end[2] = here[2] + 0.125f;
	trace_t hit = gi.trace(start, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
	if (hit.startsolid || hit.fraction == 1 || fabsf(hit.plane.normal[2]) > 0.01f)
		return;
	const float *normal = hit.plane.normal;
	vec3_t side = {-normal[1], normal[0], 0}, lip, delta;
	VectorSubtract(step, hit.endpos, delta);
	VectorMA(hit.endpos, DotProduct(delta, side), side, lip);
	lip[2] = step[2] + 0.125f;
	float width = ent->maxs[0] - ent->mins[0];
	if (HDist(here, lip) > 2 * width)
		return;
	/* Probe inside: at the contact plane one jamb may not yet overlap. */
	VectorMA(lip, -width * 0.25f, normal, start);
	float edge[2];
	for (int j = 0; j < 2; ++j) {
		VectorMA(start, j ? width : -width, side, end);
		trace_t wall = gi.trace(start, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
		if (wall.startsolid || wall.fraction == 1)
			return;
		edge[j] = wall.fraction * width;
	}
	if (edge[0] + edge[1] >= width)
		return;
	vec3_t centre, entry;
	VectorMA(lip, (edge[1] - edge[0]) * 0.5f, side, centre);
	VectorMA(centre, width * 0.25f, normal, entry);
	entry[2] = here[2];
	float distance = HDist(here, entry);
	bool stopped = clear->value && HDist(ent->velocity, vec3_origin) < 10;
	float nearest = distance;
	int waitFor = 0;
	for (int n = game.maxclients; n > (int)maxclients->value; --n) {
		const Bot &peer = g_bots[n];
		const float *p = g_edicts[n].s.origin;
		if (&peer == b || !peer.inuse || peer.common_target != b->common_target || peer.common_state != CI_CHASE ||
		    !peer.common_left || !Alive(g_edicts + n) || fabsf(p[2] - here[2]) > 1)
			continue;
		float ahead = HDist(p, entry);
		if (ahead > width || ahead > distance || (ahead == distance && n > G_EdictNum(ent)))
			continue;
		/* A blocked peer farther back must not override a runner
		 * already entering from the other side. */
		if (ahead <= nearest) {
			nearest = ahead;
			waitFor = n;
		}
		if (!stopped)
			break;
	}
	if (stopped && waitFor) {
		/* The closest peer may itself be stuck behind our shoulder.
		 * Clear its approach rather than waiting for it to pass. */
		edict_t *leader = g_edicts + waitFor;
		if (HDist(leader->velocity, vec3_origin) < 10 && DotProduct(leader->s.origin, normal) > DotProduct(here, normal) &&
		    gi.trace(leader->s.origin, leader->mins, leader->maxs, entry, leader, MASK_PLAYERSOLID).ent == ent)
			waitFor = 0;
	}
	/* A side approach may be close to the lip but still two bodies
	 * from the actual opening. Close the empty gap, not the doorway. */
	static cvar_t *close = gi.cvar("om_survival_common_gate_close", "0", 0);
	VectorSubtract(entry, here, delta);
	float lateral = DotProduct(side, delta);
	if (close->value && stopped && waitFor && fabsf(lateral) > 2 * width) {
		vec3_t advance;
		/* Stay parallel to the sill: aiming at the centre would push
		 * against the shoulder of the runner using the other lane. */
		VectorMA(here, lateral < 0 ? -width : width, side, advance);
		trace_t room = gi.trace(here, ent->mins, ent->maxs, advance, ent, MASK_PLAYERSOLID);
		if (!room.startsolid && room.fraction == 1 && CommonReach(ent, here, advance)) {
			b->view_yaw = YawTo(here, advance);
			b->fwd = BotMax();
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_CLOSE ent %d t %.2f from %s to %s leader %d\n", G_EdictNum(ent),
				           level.time, vtos(here), vtos(advance), waitFor);
			return;
		}
	}
	if (waitFor) {
		b->fwd = 0;
		if (gix.cvar_value("om_botdebug") >= 5)
			gi.dprintf("CI_GATE ent %d t %.2f at %s entry %s leader %d\n", G_EdictNum(ent), level.time, vtos(here), vtos(entry), waitFor);
		return;
	}
	if (distance > 8 && !CommonReach(ent, here, step) && CommonReach(ent, here, entry) && CommonReach(ent, entry, step)) {
		b->view_yaw = YawTo(here, entry);
		b->fwd = BotMax();
	}
}

/* A pack can push its leader against a corner just short of the exit.
 * Keep the shared flat route only while closing on its next cell. */
static bool CommonRejoin(Bot *b, edict_t *ent, const vec3_t goal)
{
	static cvar_t *rejoin = gi.cvar("om_survival_common_rejoin", "0", 0);
	if (!rejoin->value || !b->common_length || b->common_state != CI_CHASE || !ent->groundentity || !CommonPackEnabled() ||
	    !b->common_target || goal == b->dest_origin || Dist(goal, b->common_goal) > 32 ||
	    !gix.cvar_value("om_survival_common_progress"))
		return false;
	const float *here = ent->s.origin;
	const float *step = b->common_path[b->common_left - 1];
	float distance = Dist(here, step);
	if (distance > 144 || distance + 4 > b->common_step_distance ||
	    fabsf(here[2] - goal[2]) > 18 || Dist(here, goal) <= 384)
		return false;
	for (int i = 0; i < b->common_left; ++i)
		if (fabsf(b->common_path[i][2] - here[2]) > 18)
			return false;
	/* Re-enter our own route within the same range as a packmate's,
	 * skipping a congested turn only after a full hull walk. */
	if (b->common_left > 1 && Dist(here, b->common_path[b->common_left - 2]) <= 192 &&
	    CommonReach(ent, here, b->common_path[b->common_left - 2])) {
		--b->common_left;
		return true;
	}
	if (CommonReach(ent, here, step))
		return true;
	/* A leader can recover the turn it cut without losing the entrance
	 * used by followers. Validate both legs from the new position. */
	if (distance + 16 > b->common_step_distance || b->common_left >= b->common_length)
		return false;
	const float *turn = b->common_path[b->common_left];
	float back = Dist(here, turn);
	if (back < 28 || back >= distance || fabsf(here[2] - turn[2]) > 18 ||
	    !CommonReach(ent, here, turn) || !CommonReach(ent, turn, step))
		return false;
	++b->common_left;
	return true;
}

/* A diagonal shortcut can run downhill alongside a raised landing until
 * even a full step cannot clear it. Recover uphill along the actual face
 * instead of sliding further down. Never modify the shared route. */
static bool CommonContour(Bot *b, edict_t *ent, const vec3_t step, vec3_t landing)
{
	const float *here = ent->s.origin;
	if (!ent->groundentity || ent->groundentity->client || step[2] <= here[2] + 18 || HDist(here, step) > 144)
		return false;
	vec3_t below = {here[0], here[1], here[2] - 1};
	trace_t floor = gi.trace(here, ent->mins, ent->maxs, below, ent, MASK_DEADSOLID);
	if (floor.startsolid || floor.fraction == 1 || floor.plane.normal[2] < 0.7f)
		return false;
	vec3_t start = {here[0], here[1], here[2] + 18};
	vec3_t end = {step[0], step[1], start[2]};
	trace_t face = gi.trace(start, ent->mins, ent->maxs, end, ent, MASK_DEADSOLID);
	/* Measure the gap perpendicular to the face, not along a grazing ray. */
	vec3_t gap;
	VectorSubtract(start, face.endpos, gap);
	if (face.startsolid || face.fraction == 1 || fabsf(face.plane.normal[2]) > 0.01f ||
	    DotProduct(gap, face.plane.normal) > ent->maxs[0])
		return false;
	vec3_t along = {-face.plane.normal[1], face.plane.normal[0], 0}, delta, turn;
	VectorSubtract(step, here, delta);
	const float grade = DotProduct(along, floor.plane.normal);
	const float slide = DotProduct(along, delta);
	if (grade * slide <= 0)
		return false;
	if (CommonReach(ent, here, step)) {
		/* The route ignores actors, but PMove needs a free raised hull
		 * before it can step. Duck under a rider without leaving the file. */
		if (!CommonContourSweep() || Ducked(ent) || level.time < b->up_suppress_until || level.time < b->jump_until)
			return false;
		trace_t roof = gi.trace(here, ent->mins, ent->maxs, start, ent, MASK_PLAYERSOLID);
		const Bot *peer = roof.ent && roof.ent->client ? BotFor(roof.ent) : NULL;
		if (roof.startsolid || roof.fraction == 1 || !peer || !peer->common_infected || !Alive(roof.ent))
			return false;
		/* Cross the first riser squarely so the next body can step up
		 * behind us. Don't aim through a second riser in the same tick. */
		VectorMA(here, -DotProduct(gap, face.plane.normal), face.plane.normal, turn);
		if (!CommonWalk(ent, here, turn, landing) || landing[2] <= here[2] || !CommonReach(ent, landing, step))
			return false;
		b->up = -BotMax();
		if (gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_BANK_DUCK ent %d t %.2f at %s peer %d clearance %.2f\n", G_EdictNum(ent), level.time,
			           vtos(here), G_EdictNum(roof.ent), roof.fraction * 18);
		return true;
	}
	/* Leave ordinary slides alone if there is still footing at the
	 * projected end of the leg, allowing half a hull for overrun. */
	const float radius = grade > 0 ? ent->maxs[0] : ent->mins[0];
	VectorMA(here, slide + radius, along, end);
	VectorCopy(end, below);
	below[2] -= 18;
	trace_t support = gi.trace(end, ent->mins, ent->maxs, below, ent, MASK_DEADSOLID);
	if (support.startsolid || (support.fraction < 1 && support.plane.normal[2] >= 0.7f))
		return false;
	VectorMA(here, -radius, along, turn);
	return CommonWalk(ent, here, turn, landing) && landing[2] > here[2] && CommonReach(ent, landing, step);
}

/* A side waiter and a runner facing the rungs can block one another.
 * Only move the waiter, and only enough to clear the runner's hull. */
static void CommonLadderClearance(Bot *b, edict_t *ent, edict_t *runner, const vec3_t foot, int axis, float sign)
{
	static cvar_t *clearance = gi.cvar("om_survival_common_ladder_clearance", "0", 0);
	if (!clearance->value || b->up || !runner->groundentity || HDist(ent->velocity, vec3_origin) >= 10 ||
	    HDist(runner->velocity, vec3_origin) >= 10)
		return;
	const int across = 1 - axis;
	const float *from = runner->s.origin;
	float offset = ent->s.origin[across] - from[across];
	float width = ent->maxs[across] + runner->maxs[across];
	if (fabsf(offset) < width * 0.5f || offset * (ent->s.origin[across] - foot[across]) <= 0)
		return;
	vec3_t face;
	VectorCopy(from, face);
	face[axis] += sign * width;
	trace_t rung = gi.trace(from, runner->mins, runner->maxs, face, runner, MASK_DEADSOLID);
	if (rung.startsolid || rung.fraction == 1 || !(rung.contents & CONTENTS_LADDER) ||
	    rung.plane.normal[axis] * sign > -0.9f)
		return;
	trace_t block = gi.trace(from, runner->mins, runner->maxs, rung.endpos, runner, MASK_PLAYERSOLID);
	if (block.startsolid || block.ent != ent)
		return;
	vec3_t open;
	VectorCopy(ent->s.origin, open);
	open[across] = from[across] + (offset > 0 ? width + 2 : -width - 2);
	trace_t step = gi.trace(ent->s.origin, ent->mins, ent->maxs, open, ent, MASK_PLAYERSOLID);
	if (step.startsolid || step.fraction < 1 || HDist(open, foot) >= 64 || !CommonReach(ent, ent->s.origin, open))
		return;
	vec3_t ang = {0, b->view_yaw, 0}, right;
	AngleVectors(ang, NULL, right, NULL);
	b->side = (open[across] - ent->s.origin[across]) * right[across] / FRAMETIME;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_RUNG_CLEAR ent %d t %.2f peer %d from %s to %s\n", G_EdictNum(ent), level.time,
		           G_EdictNum(runner), vtos(ent->s.origin), vtos(open));
}

static bool CommonFollow(Bot *b, edict_t *ent, const vec3_t goal)
{
	const float *here = ent->s.origin;
	/* Direct pursuit downstairs forgets the assault ladder. Reacquire it
	 * when the target changes floors, not on every movement tick. */
	static cvar_t *chaseLadder = gi.cvar("om_survival_common_ladder_chase", "0", 0);
	if (chaseLadder->value && !b->common_ladder && b->common_target && b->common_state == CI_CHASE &&
	    ent->groundentity && goal[2] > here[2] + 40 && HDist(here, goal) <= 768 &&
	    ((!b->common_left && level.time >= b->common_retry) || fabsf(goal[2] - b->common_goal[2]) > 40)) {
		b->common_ladder = CommonLadderNear(b, ent, goal, true);
		if (b->common_ladder) {
			b->common_chase_ladder = true;
			b->common_left = b->dest_wp = b->cur_wp = 0;
			b->common_retry = 0;
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_LADDER_CHASE ent %d t %.2f foot %s exit %s\n", G_EdictNum(ent), level.time,
				           vtos(g_wps.wp[b->common_ladder].origin), vtos(g_wps.wp[b->common_ladder + 2].origin));
		}
	}
	static cvar_t *grip = gi.cvar("om_survival_common_ladder_grip", "0", 0);
	static cvar_t *handoff = gi.cvar("om_survival_common_ladder_handoff", "0", 0);
	const float *pendingFoot = nullptr;
	bool align = grip->value && chaseLadder->value && b->common_chase_ladder && b->common_ladder > 0;
	/* A sighting or shout on the way must not discard the only ascent.
	 * Walk to the foot, then let PMove climb and step onto the landing. */
	if (b->common_ladder) {
		bool hatch = b->common_ladder < 0;
		const float *foot = hatch ? b->common_hatch_foot : g_wps.wp[b->common_ladder].origin;
		const float *exit = hatch ? b->common_hatch_exit : g_wps.wp[b->common_ladder + 2].origin;
		int axis = fabsf(exit[0] - foot[0]) > fabsf(exit[1] - foot[1]) ? 0 : 1;
		/* Carry the jump over the lip instead of planning back down the shaft. */
		bool centred = HDist(here, foot) < 16 || (hatch && here[2] >= exit[2] - 18);
		/* Leaving the shaft necessarily takes us outside the foot radius.
		 * Carry over the lip even when standing on the next climber. */
		if (!hatch && b->common_chase_ladder && here[2] >= exit[2] &&
		    gix.cvar_value("om_survival_common_nav_links"))
			centred = true;
		/* Two shoulders can lock either side of the centre point. Keep
		 * facing the ladder after lift-off too: aiming back at the foot
		 * loses PMove's one-unit forward contact on the next rung. */
		static cvar_t *lane = gi.cvar("om_survival_common_ladder_lane", "0", 0);
		/* The assault route can already own this ladder when the pack
		 * alerts. Don't turn back towards the foot between rungs. */
		static cvar_t *carryLane = gi.cvar("om_survival_common_ladder_carry", "0", 0);
		/* Keep the normal queue until lift-off: reaching the outer edge
		 * of the brush on foot does not give this runner the lane. */
		bool inherited = carryLane->value && lane->value && !ent->groundentity &&
		                 b->common_state == CI_CHASE && b->common_target;
		if (!centred && chaseLadder->value && (b->common_chase_ladder || inherited) && !hatch && HDist(here, foot) < 32 &&
		    ((ent->groundentity && fabsf(here[2] - foot[2]) <= 18) ||
		     (lane->value && !ent->groundentity && here[2] > foot[2] && here[2] < exit[2]))) {
			vec3_t ahead;
			DirPoint(ent, YawTo(here, exit), 4, 0, ahead);
			trace_t face = gi.trace(here, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
			centred = !face.startsolid && face.fraction < 1 && (face.contents & CONTENTS_LADDER);
			if (centred && !b->common_chase_ladder) {
				/* A contact on the side of the brush is not a climb. */
				centred = face.plane.normal[axis] * (exit[axis] > foot[axis] ? 1 : -1) < -0.9f;
				if (centred && gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_RUNG_CARRY ent %d t %.2f at %s foot %s\n", G_EdictNum(ent), level.time,
					           vtos(here), vtos(foot));
			}
		}
		static cvar_t *contact = gi.cvar("om_survival_common_ladder_contact", "0", 0);
		/* A planned link ends exactly at the foot. Don't take over a
		 * direct chase whose final walking cell is still around the back. */
		bool checkSide = contact->value && chaseLadder->value && b->common_chase_ladder && !hatch &&
		                 b->common_left && Dist(b->common_path[0], foot) < 1;
		if (Dist(hatch ? b->dest_origin : exit, goal) > 512 || fabsf(goal[2] - exit[2]) > 40 ||
		    (ent->groundentity && fabsf(here[2] - exit[2]) <= 18 && HDist(here, exit) < 96))
			b->common_ladder = 0;
		else if ((align || checkSide) && ent->groundentity && fabsf(here[2] - foot[2]) <= 18 && HDist(here, foot) < 64) {
			/* Past the foot plane, steering at the rung catches the narrow
			 * side of the brush. Round it on the floor first, but never
			 * drive back into the climber occupying the front lane. */
			float sign = exit[axis] > foot[axis] ? 1 : -1;
			vec3_t corner;
			VectorCopy(here, corner);
			corner[axis] = foot[axis] - sign * 12;
			if ((here[axis] - foot[axis]) * sign > 1 && CommonReach(ent, here, corner) && CommonReach(ent, corner, foot)) {
				trace_t walk = gi.trace(here, ent->mins, ent->maxs, corner, ent, MASK_PLAYERSOLID);
				/* A ladder's narrow side can run into the underside of the
				 * landing. Don't climb there to pass the front rank. */
				bool side = false;
				const Bot *peer = walk.ent && walk.ent->client ? BotFor(walk.ent) : nullptr;
				if (checkSide && (walk.fraction == 1 || (peer && peer->common_infected && Alive(walk.ent) &&
				    peer->common_target == b->common_target && (here[axis] - walk.ent->s.origin[axis]) * sign > 0))) {
					trace_t face = gi.trace(here, ent->mins, ent->maxs, foot, ent, MASK_DEADSOLID);
					side = !face.startsolid && face.fraction < 1 && (face.contents & CONTENTS_LADDER) &&
					       fabsf(face.plane.normal[1 - axis]) > 0.7f;
				}
				if (side || (align && walk.fraction == 1)) {
					if (side && gix.cvar_value("om_botdebug") >= 7)
						gi.dprintf("CI_LADDER_SIDE ent %d t %.2f at %s corner %s free %.2f\n",
						           G_EdictNum(ent), level.time, vtos(here), vtos(corner), walk.fraction);
					b->view_yaw = YawTo(here, corner);
					b->view_pitch = 0;
					b->fwd = walk.fraction == 1 ? BotMax() : 0;
					if (side && peer && peer->common_ladder == b->common_ladder && !walk.startsolid && walk.fraction < 1)
						CommonLadderClearance(b, ent, walk.ent, foot, axis, sign);
					b->common_following_route = 1;
					return true;
				}
			}
		}
		if (b->common_ladder && HDist(here, foot) < 64 && here[2] >= foot[2] - 18 &&
		    (centred || CommonReach(ent, here, foot))) {
			/* Hold the ladder centreline instead of drifting towards an
			 * offset exit while the hull is still below the lip. */
			vec3_t aim;
			VectorCopy(exit, aim);
			aim[1 - axis] = foot[1 - axis];
			b->view_yaw = YawTo(here, centred ? aim : foot);
			b->view_pitch = -25;
			b->fwd = BotMax();
			b->common_following_route = 1;
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_LADDER ent %d t %.2f at %s exit %s\n", G_EdictNum(ent), level.time, vtos(here), vtos(exit));
			return true;
		} else if (b->common_ladder) {
			goal = foot;
			if (handoff->value && chaseLadder->value && b->common_chase_ladder && !hatch)
				pendingFoot = foot;
		}
	}
	/* After a shout the rear ranks may still be beyond the local stair
	 * search. Keep the validated approach while it leads to the prey's
	 * building. A moving target outside it invalidates the leg immediately. */
	static cvar_t *approach = gi.cvar("om_survival_common_approach", "0", 0);
	/* A sleeper woken by a distant shot has no previous assault path.
	 * Split the trip at the same entrance; don't search two floors from
	 * the other end of the map. Drop it as soon as the prey moves away. */
	if (b->common_wander_entry && b->common_target) {
		const float *entry = g_wps.wp[b->common_wander_entry].origin;
		if (HDist(here, goal) >= 768 && Dist(entry, goal) < 512)
			goal = entry;
		else
			b->common_wander_entry = 0;
	}
	if (approach->value && b->common_target && b->dest_wp && (b->common_left || CommonShareApproach()) &&
	    goal[2] > here[2] + 40 && HDist(here, goal) >= 768 &&
	    Dist(b->common_goal, b->dest_origin) < 32 && Dist(b->dest_origin, goal) < 512)
		goal = b->dest_origin;
	if (Dist(goal, b->common_goal) > 96 || fabsf(goal[2] - b->common_goal[2]) > 40) {
		b->common_left = 0;
		b->common_retry = 0;
		if (b->common_target)
			b->dest_wp = b->cur_wp = 0;
	}
	int previous = b->common_left;
	bool march = b->common_state == CI_IDLE && !b->common_target && goal == b->dest_origin &&
	             b->common_left && HDist(here, goal) > 768 && gix.cvar_value("om_survival_common_fork");
	bool wideTurn = march && gix.cvar_value("om_survival_common_fork_side");
	auto clearTurn = [&](int j) {
		const float *next = b->common_path[j - 1];
		if (!CommonReach(ent, here, next))
			return false;
		/* On the fine grid (32 units, 46 diagonally), leave room for
		 * sideways drift. Don't require extra width to walk the turn. */
		if (!wideTurn || fabsf(here[2] - next[2]) > 1 || HDist(b->common_path[j], next) > 46 ||
		    HDist(here, b->common_path[j]) < 12)
			return true;
		vec3_t mins = {ent->mins[0] - 8, ent->mins[1] - 8, ent->mins[2] + 1};
		vec3_t maxs = {ent->maxs[0] + 8, ent->maxs[1] + 8, ent->maxs[2]};
		trace_t sweep = gi.trace(here, mins, maxs, next, ent, MASK_DEADSOLID);
		return !sweep.startsolid && sweep.fraction == 1;
	};
	static cvar_t *riser = gi.cvar("om_survival_common_riser", "0", 0);
	static cvar_t *dropTurn = gi.cvar("om_survival_common_drop_turn", "0", 0);
	while (b->common_left && Dist(here, b->common_path[b->common_left - 1]) < 28) {
		/* The last A* cell is an approach, not the foot. Keep steering
		 * until the ladder takes over above or the stall replan fails. */
		if (b->common_left == 1 && (goal == pendingFoot ||
		    (align && b->common_ladder && !CommonReach(ent, here, goal))))
			break;
		/* A private approach ends at lift-off, not one grid radius short.
		 * Joined walks end on the goal floor, not at a lower takeoff. */
		if (b->common_left == 1 && !b->common_length && !b->common_ladder && b->common_target &&
		    goal == b->common_target->s.origin && goal[2] > b->common_path[0][2] + 40 &&
		    level.time < b->common_progress_until && CommonMantleEnabled(b)) {
			/* The arrival radius can be wider than the opening. Keep the
			 * foot even if a shoulder briefly closes the crossing above.
			 * Only the live local probe can authorize a lift. */
			const float *foot = b->common_path[0];
			if (b->common_edge && gix.cvar_value("om_survival_common_mantle_edge") &&
			    ent->groundentity == g_edicts && Dist(goal, b->common_goal) <= 32 && CommonReach(ent, here, foot)) {
				b->view_yaw = YawTo(here, foot);
				b->view_pitch = 0;
				b->fwd = fminf(BotMax(), HDist(here, foot) / FRAMETIME);
				/* A smaller wish speed doesn't brake incoming momentum.
				 * Don't coast past the slot and pin the next runner. */
				float speed = HDist(ent->velocity, vec3_origin);
				if (speed > b->fwd) {
					ent->velocity[0] *= b->fwd / speed;
					ent->velocity[1] *= b->fwd / speed;
				}
				b->common_following_route = 1;
				return true;
			}
			if (level.time >= b->common_retry && HDist(here, foot) > 8 && gix.cvar_value("om_survival_common_mantle_entry"))
				break;
		}
		/* The arrival radius almost spans a fine cell. Don't cut the
		 * inside of a bend until the outgoing leg clears the hull. */
		if (march && b->common_left > 1 && !clearTurn(b->common_left - 1))
			break;
		/* A shout switches the column to chase before the descent. Don't
		 * consume a safe takeoff from outside the hull if the diagonal
		 * drops into a different floor. Never steer back after launch. */
		if (dropTurn->value && b->common_state == CI_CHASE && b->common_target &&
		    b->common_left > 1 && ent->groundentity == g_edicts) {
			const float *turn = b->common_path[b->common_left - 1];
			const float *next = b->common_path[b->common_left - 2];
			if (next[2] < here[2] - 18 && fabsf(turn[2] - here[2]) <= 18 &&
			    HDist(here, turn) > ent->maxs[0] && HDist(here, next) > HDist(turn, next) &&
			    !CommonReach(ent, here, next) && CommonReach(ent, here, turn)) {
				if (gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_DROP_TURN ent %d t %.2f at %s keep %s next %s\n", G_EdictNum(ent),
					           level.time, vtos(here), vtos(turn), vtos(next));
				break;
			}
		}
		/* A sharp turn can put the arrival sphere beside the stairs. Keep
		 * the entrance until we can turn up, not on a straight ascent. */
		if (riser->value && b->common_target && b->common_left > 1 && ent->groundentity) {
			const float *turn = b->common_path[b->common_left - 1];
			const float *next = b->common_path[b->common_left - 2];
			vec3_t incoming;
			if (b->common_left < b->common_length)
				VectorSubtract(turn, b->common_path[b->common_left], incoming);
			else
				VectorCopy(ent->velocity, incoming); /* joined paths omit the previous cell */
			if (next[2] > here[2] + 18 &&
			    incoming[0] * (next[0] - turn[0]) + incoming[1] * (next[1] - turn[1]) < 0 &&
			    !CommonReach(ent, here, next) && CommonReach(ent, here, turn)) {
				if (gix.cvar_value("om_botdebug") >= 5)
					gi.dprintf("CI_RISER ent %d t %.2f at %s keep %s next %s\n", G_EdictNum(ent),
					           level.time, vtos(here), vtos(turn), vtos(next));
				break;
			}
		}
		--b->common_left;
		b->common_progress_until = level.time + 1.0f;
	}
	/* A crowded turn can take longer than the stall timeout. Replanning
	 * from a different grid origin can replace a short, still walkable
	 * route for the entire pack. Count only progress towards this step. */
	static cvar_t *progress = gi.cvar("om_survival_common_progress", "0", 0);
	if (progress->value && b->common_left && level.time >= b->common_progress_until &&
	    (march || (b->common_target && goal != b->dest_origin)) && Dist(goal, b->common_goal) <= 32) {
		const float *step = b->common_path[b->common_left - 1];
		float d = Dist(here, step);
		if (d + 16 <= b->common_step_distance && CommonReach(ent, here, step)) {
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_PROGRESS ent %d t %.2f left %d dist %.1f -> %.1f\n",
				           G_EdictNum(ent), level.time, b->common_left, b->common_step_distance, d);
			b->common_step_distance = d;
			b->common_progress_until = level.time + 1.0f;
		}
	}
	if (level.time >= b->common_retry && (!b->common_left || level.time >= b->common_progress_until)) {
		bool waitAtLink = false;
		CommonPlan(b, ent, goal, waitAtLink);
		if (waitAtLink) {
			b->common_following_route = 1;
			b->fwd = b->side = 0;
			return true;
		}
		/* The foot may be around a corner. If the walk search cannot
		 * get there, release it and let the normal fallback run. */
		if (chaseLadder->value && b->common_chase_ladder && b->common_ladder > 0 && b->common_target && !b->common_left &&
		    goal == g_wps.wp[b->common_ladder].origin && b->common_retry > level.time + 0.1f) {
			b->common_ladder = 0;
			VectorCopy(b->common_target->s.origin, b->common_goal);
		}
		previous = 0;
	}
	if (!b->common_left)
		return false;
	/* Round corners only if the full body can walk the shortcut. */
	int i = b->common_left - 1;
	while (i > 0 && HDist(here, b->common_path[i - 1]) < 144 && clearTurn(i))
		--i;
	if (i + 1 < b->common_left) {
		b->common_left = i + 1;
		b->common_progress_until = level.time + 1.0f;
	}
	if (progress->value && previous != b->common_left)
		b->common_step_distance = Dist(here, b->common_path[i]);
	static cvar_t *contour = gi.cvar("om_survival_common_contour", "0", 0);
	vec3_t landing;
	const float *aim = b->common_path[i];
	if (contour->value && b->common_state == CI_IDLE && b->common_ladder && CommonContour(b, ent, aim, landing)) {
		if (gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_CONTOUR ent %d t %.2f at %s via %s step %s\n", G_EdictNum(ent), level.time,
			           vtos(here), vtos(landing), vtos(aim));
		aim = landing;
	}
	b->view_yaw = YawTo(here, aim);
	b->view_pitch = 0;
	b->fwd = goal != b->dest_origin && CommonTurnReserved(b, ent, i) ? 0 : BotMax();
	if (goal != b->dest_origin)
		CommonGate(b, ent, i);
	b->common_following_route = 1;
	return true;
}

/* A runner dropping onto the front rank keeps turning back above the
 * victim before its hull clears the occupants below. Carry the sprint
 * through to an open side of the victim, then let PMove handle the fall. */
static bool CommonDismount(Bot *b, edict_t *ent, edict_t *target, bool sill)
{
	static cvar_t *enabled = gi.cvar("om_survival_common_dismount", "0", 0);
	if (!enabled->value || !target->groundentity)
		return false;
	bool drop = CommonDropEnabled() && CommonCrowdSize();
	edict_t *support = ent->groundentity;
	if (drop && !support) {
		vec3_t below;
		VectorCopy(ent->s.origin, below);
		below[2] -= 24;
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, below, ent, MASK_PLAYERSOLID);
		if (!tr.startsolid && tr.fraction < 1)
			support = tr.ent;
	}
	if (!support || !support->client)
		return false;
	float yaw = HDist(ent->velocity, vec3_origin) > 40 ? vectoyaw(ent->velocity) : b->view_yaw;
	/* Keep a direct landing behind the victim if the attacking side is
	 * still open. Otherwise leave on the near side of the pile. */
	float range = HDist(ent->s.origin, target->s.origin);
	bool outside = drop && range > 104;
	bool rear = false;
	bool corner = false;
	/* A carrier cannot step up while pinned under a rider at a low
	 * entrance. The victim's landing ring is beyond the lintel: look
	 * for a local exit along the wall instead. */
	if (sill) {
		const Bot *peer = BotFor(support);
		if (!peer || peer->common_target != target || fabsf(support->s.origin[2] - target->s.origin[2]) > 18)
			return false;
		/* At the lower threshold distinguish actual shoulder contact
		 * from simply passing above a crouched runner on the way down. */
		if (ent->s.origin[2] - target->s.origin[2] <= 40 &&
		    (!support->groundentity || !Ducked(support) ||
		     fabsf(ent->s.origin[2] + ent->mins[2] - support->s.origin[2] - support->maxs[2]) > 1))
			return false;
		vec3_t ahead;
		float approach = YawTo(ent->s.origin, target->s.origin);
		DirPoint(ent, approach, 32, 0, ahead);
		trace_t wall = gi.trace(ent->s.origin, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
		/* A second rider can box in the one at the lintel. Look one
		 * hull farther only when that rider blocks our own approach. */
		static cvar_t *second = gi.cvar("om_survival_common_sill_rear", "0", 0);
		if (second->value && !wall.startsolid && wall.fraction == 1) {
			trace_t front = gi.trace(ent->s.origin, ent->mins, ent->maxs, ahead, ent, MASK_PLAYERSOLID);
			const Bot *other = !front.startsolid && front.fraction < 1 ? BotFor(front.ent) : NULL;
			if (!other || other->common_target != target || fabsf(front.ent->s.origin[2] - ent->s.origin[2]) > 18)
				return false;
			DirPoint(ent, approach, 32 + ent->maxs[0] - ent->mins[0], 0, ahead);
			wall = gi.trace(ent->s.origin, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
			rear = true;
		}
		if (wall.startsolid || wall.fraction == 1 || fabsf(wall.plane.normal[2]) > 0.01f)
			return false;
		ahead[2] = support->s.origin[2];
		yaw = vectoyaw(wall.plane.normal);
		if (!CommonReach(ent, support->s.origin, ahead)) {
			/* The carrier can be against the jamb, one body width off
			 * the opening. Require a walk along the wall and through it. */
			if (!second->value)
				return false;
			for (int side : {-90, 90}) {
				vec3_t edge, land, through, delta;
				DirPoint(support, yaw + side, ent->maxs[0] - ent->mins[0], 0, edge);
				if (!CommonWalk(ent, support->s.origin, edge, land) || fabsf(land[2] - edge[2]) > 18)
					continue;
				VectorSubtract(wall.endpos, land, delta);
				VectorMA(land, DotProduct(delta, wall.plane.normal) - 32, wall.plane.normal, through);
				if (CommonReach(ent, land, through)) {
					corner = true;
					break;
				}
			}
			if (!corner)
				return false;
		}
	}
	/* Once moving out across the last shoulder, don't turn back for a
	 * short landing that is already within one step of the runner. */
	bool outward = false;
	if (drop && !outside && range >= 48 && CommonStepExitEnabled()) {
		vec3_t away;
		VectorSubtract(ent->s.origin, target->s.origin, away);
		away[2] = 0;
		outward = DotProduct(away, ent->velocity) > 40 * range;
	}
	/* A second rider can block the long exits directly above the victim.
	 * Probe a tighter circle only when pinned over the attack slots, not
	 * on approach where this would turn across the incoming column. */
	bool pinned = drop && range <= 48 && (HDist(ent->velocity, vec3_origin) < 40 ||
	                                     (range <= 32 && CommonStepExitEnabled()));
	/* A second row can be stranded just outside the inner ring. Retry
	 * the tight exits once a second, staggered across stationary riders. */
	static cvar_t *rowExit = gi.cvar("om_survival_common_row_exit", "0", 0);
	static cvar_t *outerExit = gi.cvar("om_survival_common_outer_exit", "0", 0);
	bool row = (outside ? outerExit : rowExit)->value && drop && !sill && range > 48 &&
	           (level.framenum + G_EdictNum(ent)) % 10 == 0 && ent->velocity[2] == 0 &&
	           HDist(ent->velocity, vec3_origin) < 10 && HDist(support->velocity, vec3_origin) < 10 &&
	           fabsf(ent->s.origin[2] + ent->mins[2] - support->s.origin[2] - support->maxs[2]) <= 1;
	if (row && !outside) {
		/* Let the tail clear first. Otherwise the next rider immediately
		 * fills our slot and pins the carrier again. */
		vec3_t behind, waist;
		VectorCopy(ent->mins, waist);
		waist[2] = 0; /* ignore the heads of the carriers below */
		DirPoint(ent, YawTo(target->s.origin, ent->s.origin), 48, 0, behind);
		trace_t back = gi.trace(ent->s.origin, waist, ent->maxs, behind, ent, MASK_PLAYERSOLID);
		row = !back.startsolid && !(back.fraction < 1 && back.ent && back.ent->client);
	}
	/* If the first row is full, try the far side of that row before
	 * giving up. Keep both sweeps local and check the way back. */
	static const int turns[] = {90, -90, 60, -60, 30, -30, 0};
	const int directions = sizeof(turns) / sizeof(turns[0]);
	int probes = sill ? 3 + 2 * directions : (pinned ? 27 : (drop ? 11 : 3));
	if (row)
		probes += 4;
	/* Two riders nose to tail: the rear one blocks every outward sweep
	 * of the front one. Only after both side exits fail, try one more
	 * hull width diagonally back, away from the incoming file. */
	static cvar_t *pairExit = gi.cvar("om_survival_common_pair_exit", "0", 0);
	if (pairExit->value && row && !outside) {
		vec3_t ahead, waist;
		VectorCopy(ent->mins, waist);
		waist[2] = 0;
		DirPoint(ent, YawTo(ent->s.origin, target->s.origin), 8, 0, ahead);
		trace_t front = gi.trace(ent->s.origin, waist, ent->maxs, ahead, ent, MASK_PLAYERSOLID);
		const Bot *peer = !front.startsolid && front.fraction < 1 && front.ent && front.ent->client ? BotFor(front.ent) : NULL;
		if (peer && peer->common_infected && peer->common_target == target &&
		    fabsf(front.ent->s.origin[2] - ent->s.origin[2]) <= 1 && HDist(front.ent->velocity, vec3_origin) < 10)
			probes += 2;
	}
	for (int probe = outside ? 3 : 0; probe < probes; ++probe) {
		bool outer = probe >= 3;
		bool tight = !sill && probe >= 11;
		int i = tight ? probe - 11 : (outer ? probe - 3 : probe);
		if (probe == 3 && range > 32 && !sill)
			yaw = YawTo(target->s.origin, ent->s.origin);
		vec3_t over, down;
		float angle = ((i + 1) / 2) * (i % 2 ? 1 : -1) * (tight ? 22.5f : 45.0f);
		if (sill) {
			DirPoint(ent, yaw + turns[i % directions], i >= directions ? 128 : 64, 0, down);
			down[2] = support->s.origin[2] - 18;
		} else if (row && tight) {
			/* Probe sideways from the rider, not from the victim: the
			 * latter diagonal cuts through the row directly ahead.
			 * Deep in a packed file both adjacent hulls may touch ours.
			 * Sweep parallel to their faces, without cutting either corner. */
			float side = outside ? roundf(yaw / 90) * 90 + (i % 2 ? -90 : 90)
			                     : yaw + (i % 2 ? -1 : 1) * (i < 4 ? 75 : 45);
			DirPoint(ent, side, i < 2 ? 96 : (i < 4 ? 128 : 160), 0, down);
			down[2] = target->s.origin[2] - 18;
		} else if (outward && !outer) {
			DirPoint(ent, yaw + angle, 72, 0, down);
			down[2] = target->s.origin[2] - 18;
		} else
			DirPoint(target, yaw + angle, tight ? 128 : (outer ? 208 : 72), -18, down);
		VectorCopy(down, over);
		over[2] = ent->s.origin[2];
		if (!CommonDropAcross(ent, over, tight))
			continue;
		trace_t floor = gi.trace(over, ent->mins, ent->maxs, down, ent, MASK_PLAYERSOLID | CONTENTS_LAVA | CONTENTS_SLIME);
		if (floor.startsolid || floor.fraction == 1 || floor.plane.normal[2] < 0.7f ||
		    (floor.ent && floor.ent->client) || (floor.contents & (CONTENTS_LAVA | CONTENTS_SLIME)) ||
		    fabsf(floor.endpos[2] - target->s.origin[2]) > 18 ||
		    !CommonReach(ent, floor.endpos, sill ? support->s.origin : target->s.origin))
			continue;
		if ((rear || corner) && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_REAR ent %d t %.2f from %s to %s rear %d corner %d\n", G_EdictNum(ent), level.time,
			           vtos(ent->s.origin), vtos(floor.endpos), (int)rear, (int)corner);
		if (sill && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_SILL ent %d t %.2f on %d to %s\n", G_EdictNum(ent), level.time,
			           G_EdictNum(support), vtos(floor.endpos));
		if (outer || outward)
			CommonDropStart(b, floor.endpos, over[2] > ent->s.origin[2], sill);
		if (row && tight && i >= 4 && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_PAIR_EXIT ent %d t %.2f from %s to %s\n", G_EdictNum(ent), level.time,
			           vtos(ent->s.origin), vtos(floor.endpos));
		if (row && tight && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("%s ent %d t %.2f on %d to %s\n", outside ? "CI_OUTER_EXIT" : "CI_ROW_EXIT",
			           G_EdictNum(ent), level.time, G_EdictNum(support), vtos(floor.endpos));
		if (over[2] > ent->s.origin[2] && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_STEP_EXIT ent %d t %.2f to %s\n", G_EdictNum(ent), level.time, vtos(floor.endpos));
		b->view_yaw = YawTo(ent->s.origin, over);
		b->view_pitch = 0;
		b->common_following_route = 1;
		b->fwd = BotMax();
		if (gix.cvar_value("om_botdebug") >= 5)
			gi.dprintf("CI_DISMOUNT ent %d t %.2f on %d to %s\n", G_EdictNum(ent), level.time,
			           G_EdictNum(support), vtos(floor.endpos));
		return true;
	}
	return false;
}

/* Match a limping leader's pace until the local pack search can supply
 * a checked lane. A blind sidestep here can spill off the approach. */
static bool CommonTrail(Bot *b, edict_t *ent, edict_t *target)
{
	static cvar_t *pass = gi.cvar("om_survival_common_pass", "0", 0);
	if (!pass->value || b->common_state != CI_CHASE || b->common_ladder ||
	    level.time < b->survival_limp_until || level.time < b->survival_climb_until)
		return false;
	vec3_t eye, end, mins = {-3, -3, -4}, maxs = {3, 3, 16};
	Eye(ent, eye);
	DirPoint(ent, b->view_yaw, 88, eye[2] - ent->s.origin[2], end);
	trace_t tr = gi.trace(eye, mins, maxs, end, ent, MASK_PLAYERSOLID);
	const Bot *peer = tr.ent && tr.ent->client ? BotFor(tr.ent) : NULL;
	if (!peer || !peer->common_infected || peer->common_target != target ||
	    level.time >= peer->survival_limp_until || !Alive(tr.ent))
		return false;
	if (HDist(target->s.origin, tr.ent->s.origin) < 80)
		return false;
	float gap = HDist(ent->s.origin, tr.ent->s.origin);
	b->common_trailing = true;
	b->common_following_route = 1;
	b->view_yaw = YawTo(ent->s.origin, tr.ent->s.origin);
	b->view_pitch = 0;
	b->fwd = fminf(260, fmaxf(0, 80 + (gap - 54) * 8));
	return true;
}

/* Grid depth counts a diagonal as one step. A free shoulder on the
 * chosen side can be much nearer than that first line-of-sight cell. */
static void CommonShortFlank(Bot *b, edict_t *ent, edict_t *target)
{
	static cvar_t *shortFlank = gi.cvar("om_survival_common_short_flank", "0", 0);
	if (!shortFlank->value || b->common_left || b->common_state != CI_CHASE ||
	    !target->groundentity || HDist(target->velocity, vec3_origin) >= 10 ||
	    fabsf(ent->s.origin[2] - target->s.origin[2]) > 1)
		return;
	vec3_t delta, slot, eye;
	VectorSubtract(ent->s.origin, target->s.origin, delta);
	int along = fabsf(delta[0]) > fabsf(delta[1]) ? 0 : 1, side = 1 - along;
	float offset = b->pack_path[0][side] - target->s.origin[side];
	if (fabsf(offset) <= 48)
		return;
	Eye(ent, eye);
	trace_t ray = gi.trace(eye, NULL, NULL, target->s.origin, ent, MASK_PLAYERSOLID);
	const Bot *peer = ray.ent && ray.ent->client ? BotFor(ray.ent) : NULL;
	if (!peer || !peer->common_infected || peer->common_target != target ||
	    HDist(ray.ent->velocity, vec3_origin) >= 10 || Dist(ray.ent->s.origin, target->s.origin) > 48)
		return;
	VectorCopy(target->s.origin, slot);
	/* Stay a half hull toward the approach so a second fighter on
	 * the far side need not vacate its slot. Keep within claw reach. */
	slot[side] += offset > 0 ? 44 : -44;
	slot[along] += delta[along] > 0 ? ent->maxs[along] : ent->mins[along];
	if (Dist(slot, target->s.origin) > 48)
		return;
	trace_t lane = gi.trace(ent->s.origin, ent->mins, ent->maxs, slot, ent, MASK_PLAYERSOLID);
	if (lane.startsolid || lane.fraction < 1 || !CommonReach(ent, ent->s.origin, slot))
		return;
	VectorCopy(slot, eye);
	eye[2] += ent->viewheight;
	vec3_t mins = {-4, -4, -4}, maxs = {4, 4, 4};
	trace_t hand = gi.trace(eye, mins, maxs, target->s.origin, ent, MASK_PLAYERSOLID);
	if (hand.startsolid || hand.ent != target)
		return;
	if (gix.cvar_value("om_botdebug") >= 7)
		gi.dprintf("CI_FLANK ent %d t %.2f from %s old %s slot %s\n", G_EdictNum(ent), level.time,
		           vtos(ent->s.origin), vtos(b->pack_path[0]), vtos(slot));
	VectorCopy(slot, b->pack_path[0]);
	b->pack_left = 1;
}

static bool CommonMantleSupport(edict_t *ent, const vec3_t pos)
{
	vec3_t sole;
	VectorCopy(pos, sole);
	sole[2] += ent->mins[2] - 2;
	trace_t support = gi.trace(pos, NULL, NULL, sole, ent, MASK_DEADSOLID);
	return !support.startsolid && support.fraction < 1 && support.plane.normal[2] >= 0.7f;
}

/* A single neighbour can also be the lead runner at a ladder. Don't
 * brake the file until fighters cover all four faces of the prey. */
static bool CommonRingOccupied(const edict_t *target)
{
	unsigned faces = 0;
	for (int n = 1; n <= game.maxclients; ++n) {
		const Bot &peer = g_bots[n];
		if (!peer.inuse || !peer.common_infected || peer.common_target != target ||
		    CommonPackState(&peer) != CI_ATTACK || !Alive(g_edicts + n))
			continue;
		vec3_t offset;
		VectorSubtract(g_edicts[n].s.origin, target->s.origin, offset);
		if (fabsf(offset[2]) > 1 || VectorLength(offset) > 48)
			continue;
		int axis = fabsf(offset[0]) > fabsf(offset[1]) ? 0 : 1;
		faces |= 1u << (2 * axis + (offset[axis] > 0));
		if (faces == 0xf)
			return true;
	}
	return false;
}

/* The shared route ends at the survivor. Its final few metres can be
 * occupied by the first attackers. Find an open approach, not an orbit.
 * Keep the world route intact when there is no room on either flank. */
static bool CommonPackApproach(Bot *b, edict_t *ent, edict_t *target, float distance)
{
	if (distance > 360 || fabsf(ent->s.origin[2] - target->s.origin[2]) > 40 || !ent->groundentity) {
		b->pack_left = 0;
		return false;
	}
	if (level.time >= b->pack_until || Dist(target->s.origin, b->pack_goal) > 36)
		b->pack_left = 0;
	/* A normal waypoint can be cut short. At a wall those last few
	 * units can still block the next hull. Allow one more move. */
	static cvar_t *exitLane = gi.cvar("om_survival_common_pass_exit", "0", 0);
	float arrival = exitLane->value && b->pack_exit && b->pack_left == 1 ? 1 : 15;
	if (b->pack_finish && b->pack_left == 1 && b->pack_yielded && b->common_state == CI_CHASE &&
	    fabsf(ent->s.origin[2] - b->pack_path[0][2]) <= 1) {
		float gap = HDist(ent->s.origin, b->pack_path[0]);
		if (gap > 1 && gap < 15) {
			arrival = 1;
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_FINISH ent %d t %.2f gap %.2f\n", G_EdictNum(ent), level.time, gap);
		}
	}
	b->pack_finish = false;
	while (b->pack_left && Dist(ent->s.origin, b->pack_path[b->pack_left - 1]) < arrival)
		--b->pack_left;
	/* Momentum can put the runner on a curb beside a flat flank. Apply
	 * the normal horizontal tolerance if the next leg is clear ahead. */
	static cvar_t *curb = gi.cvar("om_survival_common_curb_turn", "0", 0);
	if (curb->value && b->pack_left > 1 && b->common_state == CI_CHASE && !ent->groundentity->client) {
		const float *via = b->pack_path[b->pack_left - 1], *next = b->pack_path[b->pack_left - 2];
		float rise = ent->s.origin[2] - via[2];
		if (rise > 1 && rise <= 18 && fabsf(next[2] - via[2]) <= 1 && HDist(ent->s.origin, via) < arrival) {
			vec3_t ahead, end;
			VectorSubtract(next, ent->s.origin, ahead);
			ahead[2] = 0;
			VectorAdd(ent->s.origin, ahead, end);
			if (DotProduct(ahead, ent->velocity) > 0) {
				trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
				if (!tr.startsolid && tr.fraction == 1 && CommonReach(ent, ent->s.origin, next)) {
					--b->pack_left;
					b->pack_curb = true;
					if (gix.cvar_value("om_botdebug") >= 7)
						gi.dprintf("CI_CURB ent %d t %.2f at %s via %s next %s\n", G_EdictNum(ent),
						           level.time, vtos(ent->s.origin), vtos(via), vtos(next));
				}
			}
		}
	}
	/* A chaser can fill the last slot while we round the file. Don't
	 * turn back into its hull if we already made the planned gain. */
	static cvar_t *releaseSlot = gi.cvar("om_survival_common_release_slot", "0", 0);
	if (releaseSlot->value && b->pack_left == 1 && b->pack_near_file && b->common_state == CI_CHASE &&
	    !b->common_left && target->groundentity && HDist(target->velocity, vec3_origin) < 10 &&
	    fabsf(ent->s.origin[2] - b->pack_path[0][2]) <= 1 && HDist(ent->s.origin, b->pack_path[0]) <= 32 &&
	    HDist(b->pack_path[0], target->s.origin) >= HDist(ent->s.origin, target->s.origin)) {
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, b->pack_path[0], ent, MASK_PLAYERSOLID);
		const Bot *peer = !tr.startsolid && tr.fraction < 1 && tr.ent && tr.ent->client ? BotFor(tr.ent) : NULL;
		if (peer && peer->common_infected && peer->common_target == target && Alive(tr.ent) &&
		    fabsf(tr.plane.normal[2]) < 0.1f && HDist(tr.ent->velocity, vec3_origin) < 10) {
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_LAST_SLOT ent %d t %.2f peer %d at %s slot %s\n", G_EdictNum(ent),
				           level.time, G_EdictNum(tr.ent), vtos(ent->s.origin), vtos(b->pack_path[0]));
			/* Don't sprint across a neighbour's landing. Recheck the
			 * obstruction each tick without extending pack_until. */
			b->common_following_route = 1;
			b->fwd = b->side = 0;
			return true;
		}
	}
	/* A limping leader can walk into the cached last step during a pass.
	 * Keep the outside shoulder if a walkable lane leads into reach.
	 * Coast for this command so the walker can clear the inside corner. */
	if (exitLane->value && b->pack_left == 1 && !b->pack_exit && level.time >= b->survival_limp_until &&
	    b->common_state == CI_CHASE && !b->pack_yielded && distance <= 120 &&
	    fabsf(ent->s.origin[2] - b->pack_path[0][2]) <= 1 && HDist(ent->s.origin, b->pack_path[0]) <= 32 &&
	    HDist(b->pack_path[0], target->s.origin) >= HDist(ent->s.origin, target->s.origin) &&
	    gix.cvar_value("om_survival_common_pass")) {
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, b->pack_path[0], ent, MASK_PLAYERSOLID);
		const Bot *peer = !tr.startsolid && tr.fraction < 1 && tr.ent && tr.ent->client ? BotFor(tr.ent) : NULL;
		if (peer && peer->common_infected && peer->common_target == target &&
		    level.time < peer->survival_limp_until && Alive(tr.ent) && fabsf(tr.plane.normal[2]) < 0.1f) {
			vec3_t end;
			VectorCopy(ent->s.origin, end);
			int axis = fabsf(tr.plane.normal[0]) > 0.9f ? 1 : 0;
			end[axis] = target->s.origin[axis];
			trace_t lane = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
			if (!lane.startsolid && HDist(ent->s.origin, lane.endpos) > arrival &&
			    Dist(lane.endpos, target->s.origin) <= 48 && CommonReach(ent, ent->s.origin, lane.endpos)) {
				VectorCopy(lane.endpos, b->pack_path[0]);
				b->pack_exit = true;
				b->common_following_route = 1;
				b->fwd = b->side = 0;
				return true;
			}
		}
	}
	/* Sliding along a stationary peer is not forward progress. Confirm
	 * actual contact, not a full search queue or a blocked sight ray.
	 * Recheck each command so a moving file opens immediately. */
	static cvar_t *rearRank = gi.cvar("om_survival_common_rear_rank", "0", 0);
	bool pinned = false;
	if (rearRank->value && !b->pack_left && !b->common_left && CommonPackState(b) == CI_CHASE &&
	    distance > 48 && distance <= 240 && !ent->groundentity->client && target->groundentity &&
	    fabsf(ent->s.origin[2] - target->s.origin[2]) <= 1 && HDist(target->velocity, vec3_origin) < 10) {
		vec3_t end;
		DirPoint(ent, YawTo(ent->s.origin, target->s.origin), 1, 0, end);
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
		const Bot *peer = !tr.startsolid && tr.fraction < 1 && tr.ent && tr.ent->client ? BotFor(tr.ent) : NULL;
		pinned = peer && peer->common_infected && peer->common_target == target && Alive(tr.ent) &&
		         tr.ent->groundentity && !peer->pack_left && HDist(tr.ent->velocity, vec3_origin) < 10 &&
		         fabsf(tr.ent->s.origin[2] - ent->s.origin[2]) <= 1 && CommonRingOccupied(target);
	}
	if (!b->pack_left && level.time >= b->pack_retry) {
		auto begin = std::chrono::steady_clock::now();
		/* A blocked fighter needs the far shoulder, not another sweep
		 * down the approach corridor. Keep the same search budget. */
		static cvar_t *tight = gi.cvar("om_survival_common_tight", "0", 0);
		bool stuck = tight->value && distance <= 120 && HDist(ent->velocity, vec3_origin) < 10;
		static cvar_t *bypass = gi.cvar("om_survival_common_bypass", "0", 0);
		bool queued = false;
		if (bypass->value && stuck && !b->common_left && CommonPackState(b) == CI_CHASE) {
			vec3_t end;
			DirPoint(ent, YawTo(ent->s.origin, target->s.origin), 36, 0, end);
			trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
			const Bot *peer = tr.fraction < 1 && !tr.startsolid ? BotFor(tr.ent) : NULL;
			queued = peer && peer->common_target == target && CommonPackState(peer) == CI_ATTACK &&
			         !peer->pack_left && HDist(tr.ent->velocity, vec3_origin) < 10;
		}
		/* A survivor backed into a corner can fill the attack ring with
		 * just two bodies. Fit the remaining files to the actual hulls,
		 * not the looser grid used for an open pursuit. */
		static cvar_t *edge = gi.cvar("om_survival_common_file_edge", "0", 0);
		static cvar_t *followGap = gi.cvar("om_survival_common_follow_gap", "0", 0);
		static cvar_t *relay = gi.cvar("om_survival_common_relay", "0", 0);
		bool passing = relay->value && followGap->value && b->pack_filled && !b->pack_yielded &&
		               !b->common_left && distance > 48 && distance <= 120 && CommonPackState(b) == CI_CHASE &&
		               Dist(ent->s.origin, b->pack_gap) <= 8 && HDist(ent->velocity, vec3_origin) < 10 &&
		               target->groundentity && HDist(target->velocity, vec3_origin) < 10;
		/* The pocket probe already found a wall beside this follower. */
		bool gap = followGap->value && level.time < b->pack_gap_until && !b->common_left &&
		           distance > 48 && distance <= 120 && CommonPackState(b) == CI_CHASE &&
		           target->groundentity && fabsf(ent->s.origin[2] - target->s.origin[2]) <= 4 &&
		           HDist(ent->velocity, vec3_origin) < 10 && HDist(target->velocity, vec3_origin) < 10;
		bool confined = gap;
		if (edge->value && !b->common_left && distance > 120 && CommonPackState(b) == CI_CHASE &&
		    fabsf(ent->s.origin[2] - target->s.origin[2]) <= 4 && target->groundentity &&
		    HDist(target->velocity, vec3_origin) < 10 && CommonCrowdSize()) {
			vec3_t end;
			DirPoint(target, YawTo(ent->s.origin, target->s.origin), 24, 0, end);
			trace_t wall = gi.trace(target->s.origin, target->mins, target->maxs, end, target, MASK_DEADSOLID);
			confined = !wall.startsolid && wall.fraction < 1 && fabsf(wall.plane.normal[2]) < 0.1f;
		}
		const float spacing = queued || confined ? ent->maxs[0] - ent->mins[0] + 0.125f : 36;
		static cvar_t *seam = gi.cvar("om_survival_common_seam", "0", 0);
		bool align = confined && seam->value && HDist(ent->velocity, vec3_origin) < 10;
		static cvar_t *rim = gi.cvar("om_survival_common_rim", "0", 0);
		const bool screened = rim->value && !b->common_left && distance > 48 && distance <= 120 &&
		                      CommonPackState(b) == CI_CHASE && !ent->groundentity->client && target->groundentity &&
		                      fabsf(ent->s.origin[2] - target->s.origin[2]) <= 1 &&
		                      HDist(ent->velocity, vec3_origin) < 10 && HDist(target->velocity, vec3_origin) < 10;
		const float retry = 0.4f;
		b->pack_retry = level.time + retry;
		/* A hull corner touching the deck isn't a walkable flank. Keep
		 * the landing's centre support on the way around the blocker. */
		bool onLip = b->common_edge && !b->common_left && gix.cvar_value("om_survival_common_mantle_edge") &&
		             Dist(ent->s.origin, b->survival_climb_land) <= ent->maxs[0] - ent->mins[0];
		struct Step { vec3_t pos; int x, y, parent, depth; bool wall; };
		Step queue[128] = {};
		bool seen[25][25] = {};
		VectorCopy(ent->s.origin, queue[0].pos);
		seen[12][12] = true;
		int count = 1;
		int goal = 0;
		for (int i = 0; i < count; ++i) {
			const Step &s = queue[i];
			if (i && Dist(s.pos, target->s.origin) <= 110 && CommonReach(ent, s.pos, target->s.origin)) {
				vec3_t eye;
				VectorCopy(s.pos, eye);
				eye[2] += ent->viewheight;
				trace_t ray = gi.trace(eye, NULL, NULL, target->s.origin, ent, MASK_PLAYERSOLID);
				if (ray.ent == target) {
					goal = i;
					break;
				}
			}
			if (s.depth == 12)
				continue;
			for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
				int x = s.x + dx, y = s.y + dy;
				if (count == 128 || seen[x + 12][y + 12])
					continue;
				/* A follower may need more than one grid pitch to clear the
				 * front rank, but less than two before the door jamb. */
				const float pitch = queued && !i && !(dx && dy) ? 48 : spacing;
				vec3_t end = {s.pos[0] + dx * pitch, s.pos[1] + dy * pitch, s.pos[2] + 1};
				if (stuck && HDist(end, target->s.origin) > 180)
					continue;
				vec3_t start = {s.pos[0], s.pos[1], s.pos[2] + 1};
				trace_t tr = gi.trace(start, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
				if (tr.startsolid)
					continue;
				/* At a wall the last strip of usable floor can be narrower
				 * than one grid step. Stop at the hull contact, never beyond. */
				if (tr.fraction < 1) {
					/* A stopped runner may only need a few units to line up
					 * beside a blocker. Only the first step is steered before
					 * the waypoint tolerance can consume such a short turn. */
					bool shortWall = align && !i && tr.ent == g_edicts && fabsf(tr.plane.normal[2]) < 0.1f &&
					                 tr.fraction * pitch >= 1;
					if ((dx && dy) || (tr.fraction < 0.5f && !shortWall))
						continue;
					/* A stopped rear runner can clear the front rank in less than
					 * one pitch. Clip only the first axial step to a world wall. */
					const bool rimStep = screened && !i && tr.ent == g_edicts && fabsf(tr.plane.normal[2]) < 0.1f;
					if ((!stuck && !confined && !rimStep) || (!queued && !confined && tr.ent && tr.ent->client)) {
						/* The first runner may leave less than a full grid pitch
						 * after the turn. Stop the second leg at its actual hull. */
						if (!passing || s.depth != 1 || abs(x) != 1 || abs(y) != 1)
							continue;
						const Bot *front = BotFor(tr.ent);
						if (!front || !front->pack_yielded || front->common_target != target ||
						    front->pack_left || HDist(tr.ent->velocity, vec3_origin) >= 10)
							continue;
					}
					VectorCopy(tr.endpos, end);
				}
				Step &next = queue[count];
				if (!CommonWalk(ent, s.pos, end, next.pos) || fabsf(next.pos[2] - s.pos[2]) > 18)
					continue;
				if (onLip && !CommonMantleSupport(ent, next.pos))
					continue;
				seen[x + 12][y + 12] = true;
				next.x = x;
				next.y = y;
				next.parent = i;
				next.depth = s.depth + 1;
				next.wall = tr.fraction < 1 && tr.ent == g_edicts && fabsf(tr.plane.normal[2]) < 0.1f;
				++count;
			}
		}
		const bool openFlank = goal && !confined && distance > 120 && queue[goal].depth >= 3;
		b->pack_near_file = false;
		/* A full melee ring need not close the approach behind it. Use
		 * the same swept cells to clear the lane, never the stair route. */
		static cvar_t *partial = gi.cvar("om_survival_common_partial", "0", 0);
		static cvar_t *anticipate = gi.cvar("om_survival_common_anticipate", "0", 0);
		const float speed = HDist(ent->velocity, vec3_origin);
		/* At a full doorway the ring has no free attack slot. Advance in
		 * the adjacent file only if it buys a hull width along the route.
		 * Reuse swept cells and never leave the landing for a lower tread.
		 * A truncated search in open space is not evidence of a queue. */
		static cvar_t *secondFile = gi.cvar("om_survival_common_second_file", "0", 0);
		static cvar_t *release = gi.cvar("om_survival_common_side_release", "0", 0);
		if (!goal && secondFile->value && count < 128 && b->common_left && speed < 10 && CommonPackState(b) == CI_CHASE &&
		    fabsf(ent->s.origin[2] - target->s.origin[2]) <= 18) {
			const float *step = b->common_path[b->common_left - 1];
			/* Distance to a nearby cell penalizes the lateral part of the
			 * pass. Measure progress parallel to the current leg instead. */
			vec3_t forward;
			VectorSubtract(step, ent->s.origin, forward);
			forward[2] = 0;
			VectorNormalize(forward);
			float best = ent->maxs[0] - ent->mins[0];
			for (int i = 1; i < count; ++i) {
				const Step &s = queue[i];
				vec3_t offset;
				VectorSubtract(s.pos, ent->s.origin, offset);
				float gain = DotProduct(offset, forward);
				if (s.depth > 3 || gain < best || Dist(s.pos, target->s.origin) >= distance)
					continue;
				int j = i;
				while (j && fabsf(queue[j].pos[2] - ent->s.origin[2]) <= 1)
					j = queue[j].parent;
				if (!j && CommonReach(ent, s.pos, step)) {
					goal = i;
					best = gain;
				}
			}
			/* A staggered queue can leave exactly one lateral cell, still
			 * overlapping the next runner's shoulder. Try a wider corner
			 * before giving up, without widening the whole search grid. */
			static cvar_t *wide = gi.cvar("om_survival_common_wide_file", "0", 0);
			/* Replanning can reset the deadline before the next pack sweep.
			 * Only take that earlier turn into a known gap behind a peer. */
			bool due = level.time + 2 * FRAMETIME >= b->common_progress_until;
			if (!goal && wide->value && count == 2 && !queue[1].wall &&
			    (due || (release->value && b->pack_retry >= b->common_progress_until)) &&
			    HDist(ent->s.origin, step) >= 3 * best &&
			    target->groundentity && HDist(target->velocity, vec3_origin) < 10 && CommonCrowdSize()) {
				int axis = fabsf(forward[0]) > fabsf(forward[1]) ? 0 : 1;
				int side = 1 - axis;
				if (queue[1].pos[axis] == ent->s.origin[axis] && fabsf(forward[axis]) > 0.98f) {
					vec3_t turn, end, offset, corner, landing;
					VectorCopy(ent->s.origin, turn);
					turn[side] += (queue[1].pos[side] > turn[side] ? 1 : -1) * 1.5f * best;
					trace_t across = gi.trace(ent->s.origin, ent->mins, ent->maxs, turn, ent, MASK_PLAYERSOLID);
					/* At a wall the original lateral step may be all that fits.
					 * A follower can still tuck in behind a stopped peer. */
					if (across.startsolid || across.fraction < 1)
						VectorCopy(queue[1].pos, turn);
					VectorCopy(turn, end);
					end[axis] += forward[axis] > 0 ? spacing : -spacing;
					trace_t along = gi.trace(turn, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
					const Bot *peer = along.fraction < 1 ? BotFor(along.ent) : NULL;
					bool tuck = peer && peer->common_target == target && !peer->pack_left &&
					            HDist(along.ent->velocity, vec3_origin) < 10;
					VectorSubtract(along.endpos, ent->s.origin, offset);
					if (!along.startsolid && ((due && along.fraction == 1) || tuck) &&
					    DotProduct(offset, forward) >= (tuck ? 0.75f : 1.0f) * best &&
					    Dist(along.endpos, target->s.origin) < distance &&
					    CommonWalk(ent, ent->s.origin, turn, corner) && fabsf(corner[2] - ent->s.origin[2]) <= 1 &&
					    CommonWalk(ent, corner, along.endpos, landing) && fabsf(landing[2] - ent->s.origin[2]) <= 1 &&
					    CommonReach(ent, landing, step)) {
						goal = count++;
						VectorCopy(corner, queue[1].pos);
						VectorCopy(landing, queue[goal].pos);
						queue[goal].parent = 1;
						queue[goal].depth = 2;
						if (gix.cvar_value("om_botdebug") >= 7)
							gi.dprintf("CI_WIDE ent %d t %.2f via %s\n", G_EdictNum(ent), level.time, vtos(turn));
					}
				}
			}
			if (goal && gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_FILE ent %d t %.2f from %s to %s step %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(queue[goal].pos), vtos(step));
		}
		if (!goal && partial->value && CommonPackState(b) == CI_CHASE && distance > 120 &&
		    !b->common_left && (speed < 10 || anticipate->value) && fabsf(ent->s.origin[2] - target->s.origin[2]) <= 18 &&
		    CommonCrowdSize()) {
			/* The rear rank of a stopped pack may have only one free
			 * shoulder. Accept a shorter gain outside two swipe ranges,
			 * still larger than the pack waypoint arrival radius. */
			static cvar_t *tail = gi.cvar("om_survival_common_tail", "0", 0);
			float best = distance - (tail->value && speed < 10 && (distance > 240 || confined) ? 16 : 64);
			for (int i = 1; i < count; ++i) {
				float d = Dist(queue[i].pos, target->s.origin);
				if (d < best && fabsf(queue[i].pos[2] - target->s.origin[2]) <= 18) {
					best = d;
					goal = i;
				}
			}
			/* A short side file can end behind the fighters, less than two
			 * hulls closer. Don't discard it when the approach has stopped. */
			static cvar_t *spread = gi.cvar("om_survival_common_spread", "0", 0);
			if (!goal && spread->value && speed < 10 && distance <= 240 && (count < 128 || pinned) &&
			    target->groundentity && HDist(target->velocity, vec3_origin) < 10) {
				/* As for the second file, a lateral pass can advance a full
				 * hull along the approach without gaining that much radially.
				 * Only use it behind a confirmed stationary ring. */
				static cvar_t *shoulder = gi.cvar("om_survival_common_shoulder", "0", 0);
				const float width = ent->maxs[0] - ent->mins[0];
				const bool project = pinned && shoulder->value;
				vec3_t forward;
				if (project) {
					VectorSubtract(target->s.origin, ent->s.origin, forward);
					forward[2] = 0;
					VectorNormalize(forward);
				}
				best = distance - (project ? 15 : width);
				for (int i = 1; i < count && queue[i].depth <= 3; ++i) {
					float d = Dist(queue[i].pos, target->s.origin);
					if (d > 110 || d > best)
						continue;
					if (project) {
						vec3_t offset;
						VectorSubtract(queue[i].pos, ent->s.origin, offset);
						if (DotProduct(offset, forward) < width)
							continue;
					}
					int j = i;
					while (j && fabsf(queue[j].pos[2] - ent->s.origin[2]) <= 1)
						j = queue[j].parent;
					if (!j && CommonReach(ent, queue[i].pos, target->s.origin)) {
						best = d;
						goal = i;
					}
				}
				if (goal)
					b->pack_spread_until = level.time + 1.5f;
				if (goal && gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_SPREAD ent %d t %.2f from %s to %s\n", G_EdictNum(ent), level.time,
					           vtos(ent->s.origin), vtos(queue[goal].pos));
			}
			/* A running follower can lose both flanks before the next search.
			 * Only commit early if another pursuer blocks that much travel. */
			if (goal && speed >= 10) {
				vec3_t end;
				DirPoint(ent, YawTo(ent->s.origin, target->s.origin), speed * retry, 0, end);
				trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, end, ent, MASK_PLAYERSOLID);
				const Bot *peer = tr.fraction < 1 && !tr.startsolid ? BotFor(tr.ent) : NULL;
				if (!peer || peer->common_target != target || CommonPackState(peer) != CI_CHASE || peer->pack_left)
					goal = 0;
			}
			/* Keep a flank that actually reaches the fighting ring. Outside
			 * it, don't circle the pack for less than one diagonal step if
			 * half the path still closes by more than two hull widths. */
			static cvar_t *nearFile = gi.cvar("om_survival_common_near_file", "0", 0);
			if (nearFile->value && goal && queue[goal].depth == 12 && best > 180 && speed >= 10 &&
			    !confined && target->groundentity && HDist(target->velocity, vec3_origin) < 10) {
				int far = goal;
				float limit = best + spacing * sqrtf(2.0f);
				for (int i = 1; i < count && 2 * queue[i].depth <= queue[far].depth; ++i) {
					float d = Dist(queue[i].pos, target->s.origin);
					if (d < limit && d < distance - 64 && fabsf(queue[i].pos[2] - target->s.origin[2]) <= 18) {
						goal = i;
						limit = d;
					}
				}
				if (goal != far) {
					b->pack_near_file = true;
					best = limit;
					if (gix.cvar_value("om_botdebug") >= 7)
						gi.dprintf("CI_NEAR_FILE ent %d t %.2f from %s far %s near %s steps %d\n",
						           G_EdictNum(ent), level.time, vtos(ent->s.origin), vtos(queue[far].pos),
						           vtos(queue[goal].pos), queue[goal].depth);
				}
			}
			if (goal && gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_PARTIAL ent %d t %.2f dist %.1f to %.1f early %d\n",
				           G_EdictNum(ent), level.time, distance, best, (int)(speed >= 10));
		}
		/* Two stopped files can seal a third. Only spend a lateral step
		 * if a pursuer is waiting immediately behind the vacated strip. */
		static cvar_t *yieldLane = gi.cvar("om_survival_common_yield_lane", "0", 0);
		bool yielding = false;
		/* Only take the vacated spot via a short wall adjustment. The
		 * follower's own sweep must clear both steps after the turn. */
		if (!goal && gap && align) {
			for (int i = 1; i < count && queue[i].depth <= 2; ++i) {
				const Step &s = queue[i], &via = queue[s.parent];
				if (s.depth == 2 && via.wall && HDist(via.pos, ent->s.origin) < spacing * 0.5f &&
				    fabsf(via.pos[2] - ent->s.origin[2]) <= 1 && fabsf(s.pos[2] - ent->s.origin[2]) <= 1 &&
				    Dist(s.pos, b->pack_gap) <= 8 && Dist(s.pos, target->s.origin) < distance) {
					goal = i;
					b->pack_filled = true;
					break;
				}
			}
		}
		if (!goal && align && !gap && yieldLane->value && !b->pack_yielded) {
			for (int i = 1; i < count && queue[i].depth == 1; ++i) {
				const Step &s = queue[i];
				int side = s.x ? 0 : 1, along = 1 - side;
				float shift = fabsf(s.pos[side] - ent->s.origin[side]);
				float ahead = target->s.origin[along] - ent->s.origin[along];
				if (!s.wall || (s.x && s.y) || shift < 6 || fabsf(ahead) < distance * 0.8f ||
				    fabsf(s.pos[2] - ent->s.origin[2]) > 1)
					continue;
				vec3_t slot, rear;
				VectorCopy(s.pos, slot);
				slot[side] -= (s.x + s.y) * spacing;
				VectorCopy(slot, rear);
				rear[along] += ahead > 0 ? -12 : 12;
				trace_t tr = gi.trace(slot, ent->mins, ent->maxs, rear, ent, MASK_PLAYERSOLID);
				const Bot *peer = !tr.startsolid && tr.fraction < 1 ? BotFor(tr.ent) : NULL;
				if (!peer || !peer->common_infected || peer->common_target != target || CommonPackState(peer) != CI_CHASE ||
				    peer->pack_left || peer->common_left || !tr.ent->groundentity || HDist(tr.ent->velocity, vec3_origin) >= 10 ||
				    fabsf(tr.ent->s.origin[2] - slot[2]) > 1 || fabsf(tr.ent->s.origin[side] - slot[side]) > 12 ||
				    fabsf(tr.ent->s.origin[side] - ent->s.origin[side]) >= ent->maxs[side] - ent->mins[side] ||
				    !CommonReach(tr.ent, tr.ent->s.origin, slot))
					continue;
				goal = i;
				b->pack_yielded = yielding = true;
				if (gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_YIELD ent %d t %.2f peer %d from %s via %s slot %s\n", G_EdictNum(ent), level.time,
					           G_EdictNum(tr.ent), vtos(ent->s.origin), vtos(s.pos), vtos(slot));
				break;
			}
		}
		/* Where a narrow file opens into a room, wrap the screened
		 * runner around the last corner. Use two existing swept cells,
		 * only if the runner behind cannot make the same turn. */
		static cvar_t *pocket = gi.cvar("om_survival_common_pocket", "0", 0);
		if (!goal && pocket->value && !b->pack_yielded && !b->common_left && speed < 10 &&
		    distance > 48 && distance <= 120 && CommonPackState(b) == CI_CHASE &&
		    target->groundentity && HDist(target->velocity, vec3_origin) < 10 &&
		    fabsf(target->s.origin[2] - ent->s.origin[2]) <= 4 && CommonCrowdSize()) {
			for (int i = 1; i < count && queue[i].depth <= 2; ++i) {
				const Step &s = queue[i], &via = queue[s.parent];
				if (s.depth != 2 || !s.x || !s.y || (via.x && via.y) || abs(s.x) != 1 || abs(s.y) != 1 ||
				    fabsf(via.pos[2] - ent->s.origin[2]) > 1 || fabsf(s.pos[2] - ent->s.origin[2]) > 1 ||
				    Dist(s.pos, target->s.origin) > 120)
					continue;
				int side = via.x ? 0 : 1, along = 1 - side;
				int dir = via.x ? s.y : s.x;
				if ((target->s.origin[along] - ent->s.origin[along]) * dir < spacing)
					continue;
				vec3_t rear, turn;
				VectorCopy(ent->s.origin, rear);
				rear[along] -= dir * 8;
				trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, rear, ent, MASK_PLAYERSOLID);
				Bot *peer = !tr.startsolid && tr.fraction < 1 ? BotFor(tr.ent) : NULL;
				/* A row across the chase direction has a neighbour beside
				 * us rather than behind us. Move out only for a closer slot. */
				bool lateral = release->value && !peer && !tr.startsolid && count < 128 &&
				               Dist(s.pos, target->s.origin) < distance &&
				               fabsf(target->s.origin[side] - ent->s.origin[side]) <= spacing * 0.5f;
				if (lateral) {
					VectorCopy(ent->s.origin, rear);
					rear[side] -= (via.x + via.y) * 4;
					tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, rear, ent, MASK_PLAYERSOLID);
					peer = !tr.startsolid && tr.fraction < 1 ? BotFor(tr.ent) : NULL;
				}
				int cross = lateral ? along : side;
				float tolerance = lateral ? spacing * 0.5f : (passing ? 12 : 8);
				if (!peer || !peer->common_infected || peer->common_target != target || CommonPackState(peer) != CI_CHASE ||
				    peer->pack_left || !tr.ent->groundentity || HDist(tr.ent->velocity, vec3_origin) >= 10 ||
				    fabsf(tr.ent->s.origin[2] - ent->s.origin[2]) > 1 ||
				    fabsf(tr.ent->s.origin[cross] - ent->s.origin[cross]) > tolerance)
					continue;
				if (!lateral) {
					VectorCopy(tr.ent->s.origin, turn);
					turn[side] = via.pos[side];
					trace_t wall = gi.trace(tr.ent->s.origin, tr.ent->mins, tr.ent->maxs, turn, tr.ent, MASK_DEADSOLID);
					if (wall.startsolid || wall.fraction >= 1 || fabsf(wall.plane.normal[2]) > 0.1f)
						continue;
				}
				if (!CommonReach(ent, s.pos, target->s.origin))
					continue;
				goal = i;
				b->pack_yielded = true;
				if (!lateral && followGap->value) {
					VectorCopy(ent->s.origin, peer->pack_gap);
					peer->pack_filled = false;
					peer->pack_gap_until = level.time + 0.7f;
				}
				if (gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("%s ent %d t %.2f peer %d from %s via %s to %s\n",
					           lateral ? "CI_RELEASE" : "CI_POCKET", G_EdictNum(ent), level.time,
					           G_EdictNum(tr.ent), vtos(ent->s.origin), vtos(via.pos), vtos(s.pos));
				break;
			}
		}
		if (goal) {
			static cvar_t *finish = gi.cvar("om_survival_common_yield_finish", "0", 0);
			b->pack_gap_until = 0;
			b->pack_finish = yielding && finish->value;
			b->pack_exit = false;
			if (confined && gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_EDGE ent %d t %.2f from %s to %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(queue[goal].pos));
			for (int j = goal; j; j = queue[j].parent) {
				VectorCopy(queue[j].pos, b->pack_path[b->pack_left]);
				++b->pack_left;
			}
			if (openFlank)
				CommonShortFlank(b, ent, target);
			if (align && !yielding && gix.cvar_value("om_botdebug") >= 7 &&
			    HDist(ent->s.origin, b->pack_path[b->pack_left - 1]) < spacing * 0.5f)
				gi.dprintf("CI_SEAM ent %d t %.2f from %s via %s to %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(b->pack_path[b->pack_left - 1]), vtos(queue[goal].pos));
			VectorCopy(target->s.origin, b->pack_goal);
			b->pack_until = level.time + 0.35f + queue[goal].depth * 0.20f;
		} else if (b->pack_curb && curb->value && level.time < b->pack_until &&
		           b->common_state == CI_CHASE && !b->common_left && !ent->groundentity->client &&
		           Dist(target->s.origin, b->pack_goal) <= 36 && HDist(target->velocity, vec3_origin) < 10) {
			/* The first grid after a drop can miss the lane beside the
			 * front row. Sample it again before the runner passes it. */
			static cvar_t *retryCurb = gi.cvar("om_survival_common_curb_retry", "0", 0);
			if (retryCurb->value) {
				b->pack_retry = level.time + 2 * FRAMETIME - 0.001f;
				if (gix.cvar_value("om_botdebug") >= 7)
					gi.dprintf("CI_CURB_RETRY ent %d t %.2f at %s retry %.2f\n", G_EdictNum(ent),
					           level.time, vtos(ent->s.origin), b->pack_retry);
			}
		}
		b->pack_curb = false;
		if (gix.cvar_value("om_botdebug") >= 4) {
			double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			gi.dprintf("CI_PACK ent %d t %.2f cells %d path %d ms %.3f tight %d\n",
			           G_EdictNum(ent), level.time, count, b->pack_left, ms, (int)stuck);
		}
	}
	/* Do not let the blind sidestep in Finalize undo the failed sweep.
	 * Keep the normal retry deadline and prefer any checked route. */
	if (!b->pack_left && pinned) {
		b->common_following_route = 1;
		b->fwd = b->side = 0;
		return true;
	}
	if (!b->pack_left)
		return false;
	/* A closing row can turn the final command into a slide away from
	 * the target. Stay planted until the normal retry on the next tick. */
	static cvar_t *rowBrake = gi.cvar("om_survival_common_row_brake", "0", 0);
	if (rowBrake->value && b->pack_left == 1 && level.time + FRAMETIME >= b->pack_until &&
	    !b->common_left && b->common_state == CI_CHASE && distance > 120 && !ent->groundentity->client &&
	    HDist(ent->velocity, vec3_origin) < 10 && HDist(target->velocity, vec3_origin) < 10 &&
	    fabsf(ent->s.origin[2] - b->pack_path[0][2]) <= 1 && HDist(ent->s.origin, b->pack_path[0]) <= 32) {
		trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, b->pack_path[0], ent, MASK_PLAYERSOLID);
		const Bot *peer = !tr.startsolid && tr.fraction < 1 && tr.ent && tr.ent->client ? BotFor(tr.ent) : NULL;
		int side = peer && fabsf(tr.plane.normal[0]) > 0.9f ? 1 : 0;
		if (peer && peer->common_infected && peer->common_target == target && Alive(tr.ent) &&
		    fabsf(tr.plane.normal[2]) < 0.1f && HDist(ent->s.origin, tr.endpos) < 1 &&
		    HDist(tr.ent->velocity, vec3_origin) < 10 &&
		    (b->pack_path[0][side] - ent->s.origin[side]) * (target->s.origin[side] - ent->s.origin[side]) < 0) {
			b->common_following_route = 1;
			b->fwd = b->side = 0;
			if (gix.cvar_value("om_botdebug") >= 7)
				gi.dprintf("CI_ROW_BRAKE ent %d t %.2f peer %d at %s slot %s\n", G_EdictNum(ent), level.time,
				           G_EdictNum(tr.ent), vtos(ent->s.origin), vtos(b->pack_path[0]));
			return true;
		}
	}
	b->view_yaw = YawTo(ent->s.origin, b->pack_path[b->pack_left - 1]);
	b->view_pitch = 0;
	b->common_following_route = 1;
	b->fwd = BotMax();
	return true;
}

static void CommonShriek(Bot *b, edict_t *ent)
{
	/* A heard step gets a lower warning than a gunshot. A sighting or a
	 * rally in combat always gets the full call, on the original tick. */
	int noise = CommonReactions(b) && b->common_state == CI_ALERT && !b->common_alert_phase ? b->common_alert_noise : 0;
	const char *cry = CommonVocalClip(b, noise ? CIVOX_ALARM : CIVOX_CRY);
	gi.sound(ent, CHAN_VOICE, gi.soundindex(cry ? cry : "Enemy/Dth/Arab/Scream1.wav"), noise == 2 ? 0.72f : 1.0f, ATTN_NORM, 0);
}

/* Late arrivals can miss the first shriek. Only a fighter in contact
 * calls again; listeners must not relay it or interrupt another fight. */
static void CommonRally(Bot *b, edict_t *ent)
{
	if (!CommonRallyEnabled() || level.time < b->common_call_until)
		return;
	int listeners[MAX_CLIENTS], count = 0;
	for (int n = 1; n <= game.maxclients; ++n) {
		Bot &peer = g_bots[n];
		edict_t *other = g_edicts + n;
		if (!peer.inuse || !peer.common_infected || !other->client || !Alive(other))
			continue;
		if (peer.common_target == b->common_target && level.time < peer.common_call_until)
			return;
		if (peer.common_state == CI_IDLE && !peer.common_target && Dist(ent->s.origin, other->s.origin) <= 1200.0f)
			listeners[count++] = n;
	}
	if (!count)
		return;
	b->common_call_until = level.time + 6.0f;
	CommonShriek(b, ent);
	int answers[2] = {};
	for (int i = 0; i < count; ++i) {
		int n = listeners[i];
		Bot &peer = g_bots[n];
		CommonQueueAnswer(&peer, b, answers);
		peer.enemy = peer.common_target = b->common_target;
		peer.common_alert_phase = 0;
		CommonStateSet(&peer, g_edicts + n, CI_CHASE);
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_RALLY ent %d target %d t %.2f listener %d dist %.2f\n", G_EdictNum(ent),
			           G_EdictNum(b->common_target), level.time, n, Dist(ent->s.origin, g_edicts[n].s.origin));
	}
}

/* Keep the 1.5 m approach and pack slots. Only the hand must close
 * to striking distance (player hull plus an extended arm). */
static bool CommonOutsideContact(float distance)
{
	static cvar_t *contact = gi.cvar("om_survival_common_contact", "0", 0);
	return contact->value && distance > 48.0f;
}

/* Begin the motion without consuming the movement command. At contact the
 * player can be gone, behind cover or screened by the front rank. */
static void CommonAttack(Bot *b, edict_t *ent, bool melee, float distance, bool series)
{
	static cvar_t *windup = gi.cvar("om_survival_common_windup", "0", 0);
	const bool delayed = series || windup->value;
	const bool outside = CommonOutsideContact(distance);
	edict_t *target = b->common_target;
	if (delayed && b->common_strike_frame) {
		bool due = level.framenum == b->common_strike_frame && b->common_strike_target == G_EdictNum(target);
		b->common_strike_frame = 0;
		vec3_t eye;
		Eye(ent, eye);
		if (!due || !melee || outside || b->common_state != CI_ATTACK ||
		    gi.trace(eye, NULL, NULL, target->s.origin, ent, MASK_PLAYERSOLID).ent != target) {
			if (series) {
				b->common_attack_count = 0;
				if (b->common_state == CI_ATTACK)
					CommonStateSet(b, ent, CI_CHASE);
			}
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_MISS ent %d target %d t %.2f dist %.1f\n", G_EdictNum(ent), b->common_strike_target, level.time, distance);
			return;
		}
	} else {
		b->common_strike_frame = 0;
		if (b->common_state != CI_ATTACK || level.time < b->common_next_attack)
			return;
		if (delayed && !melee)
			return;
		if (outside) {
			if (!delayed)
				return;
			/* Lead by one windup tick. Never award damage on prediction. */
			vec3_t next;
			VectorMA(ent->s.origin, FRAMETIME, ent->velocity, next);
			if (CommonOutsideContact(Dist(next, target->s.origin)))
				return;
		}
		/* The shout belongs to the start of the swing, not its impact. */
		CommonRally(b, ent);
		if (delayed) {
			PModel_CommonInfectedAttack(ent, b->common_attack_side != 0);
			b->common_attack_side ^= 1;
			b->common_strike_target = G_EdictNum(target);
			b->common_strike_frame = level.framenum + 1;
			b->common_next_attack = (level.framenum + 8) * FRAMETIME;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_WIND ent %d target %d t %.2f anim %s dist %.1f speed %.1f fwd %.0f\n",
				           G_EdictNum(ent), b->common_strike_target, level.time, ent->client->pm_anim,
				           distance, HDist(ent->velocity, vec3_origin), b->fwd);
			return;
		}
	}
	int before = target->health;
	Weapon_CommonInfectedAttack(ent, target);
	if (target->health < before && CommonReactions(b)) {
		/* A short wet transient under the impact, never on a miss or the
		 * victim's voice channel. Bypass the AI hearing wrapper. */
		const char *hit = CommonVocalClip(b, CIVOX_FLESH);
		gix.sound(ent, CHAN_BODY, gi.soundindex(hit), 0.43f, ATTN_NORM, 0, 0);
	}
	if (!delayed) {
		PModel_CommonInfectedAttack(ent, false);
		b->common_next_attack = level.time + 0.80f;
		b->common_attack_side ^= 1;
	}
	if (gix.cvar_value("om_botdebug"))
		gi.dprintf("CI_HIT ent %d target %d t %.2f damage %d\n", G_EdictNum(ent), G_EdictNum(target), level.time, before - target->health);
	/* Eight ticks keep parity inside a string. One extra tick between
	 * strings varies the length without consuming the shared game RNG. */
	if (series && ++b->common_attack_count >= 2 + ((level.framenum + G_EdictNum(ent)) & 1)) {
		b->common_attack_count = 0;
		b->common_next_attack = (level.framenum + 8) * FRAMETIME;
		CommonStateSet(b, ent, CI_CHASE);
	}
}

bool CommonVoiceEnabled()
{
	static cvar_t *voice = gi.cvar("om_survival_common_voice", "0", 0);
	return voice->value != 0;
}

/* Keep the old mood clock and random draws: voices must not reshuffle the wave. */
static void SurvivalVocalize(Bot *b, edict_t *ent, float volume)
{
	int variant = 1 + rand() % 3;
	if (!b->common_infected || !CommonVoiceEnabled()) {
		gi.sound(ent, CHAN_VOICE, gi.soundindex(va("enemy/dog/Bark%d.wav", variant)), volume, ATTN_NORM, 0);
		return;
	}
	/* Spread adjacent slots out. Leave the initial shriek alone before the pack answers. */
	int delay = b->enemy && !b->survival_had_enemy ? 20 : 1;
	b->common_voice_frame = level.framenum + delay + (b->clientnum * 4) % 17;
	b->common_voice_variant = variant;
}

static void CommonVoice(Bot *b, edict_t *ent)
{
	/* Bot_Damaged precedes armour and health. Coalesce pellets and ignore
	 * protected hits, shoves and fatal shots (the reaper owns death). */
	const bool reactions = CommonReactions(b);
	const int loss = b->common_voice_hp - ent->health;
	b->common_voice_hp = ent->health;
	if (reactions && loss > 0 && !CommonCallActive(b) &&
	    (!b->common_pain_frame || level.framenum - b->common_pain_frame >= 8)) {
		for (int n = 1; n <= game.maxclients; ++n) {
			const Bot &peer = g_bots[n];
			if (peer.inuse && peer.common_pain_frame && level.framenum - peer.common_pain_frame < 2 &&
			    Dist(ent->s.origin, g_edicts[n].s.origin) < 512)
				return;
		}
		b->common_pain_frame = b->common_voice_last = level.framenum;
		const char *pain = CommonVocalClip(b, CIVOX_PAIN);
		gix.sound(ent, CHAN_VOICE, gi.soundindex(pain), loss >= 30 ? 0.78f : 0.53f, ATTN_NORM, 0, 0);
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_PAIN ent %d t %.2f loss %d hp %d\n", G_EdictNum(ent), level.time, loss, ent->health);
		return;
	}
	if (reactions && b->common_pain_frame && level.framenum - b->common_pain_frame < 8)
		return;

	/* Only a recruited runner can answer under the lead cry. Never relay it. */
	const bool answer = b->common_answer_frame && b->common_answer_frame == level.framenum &&
	                    b->common_state == CI_CHASE;

	/* Effort belongs to the windup, not each tick in melee range. */
	const bool strike = b->common_state == CI_ATTACK && b->common_strike_frame == level.framenum + 1 &&
	                    (!b->common_voice_last || level.framenum - b->common_voice_last >= 12) &&
	                    CommonHasVocals(b);
	if (!strike && !answer && b->common_voice_frame != level.framenum)
		return;
	if (!CommonVoiceEnabled())
		return;
	bool idle = b->common_state == CI_IDLE;
	if ((!idle && b->common_state != CI_CHASE && b->common_state != CI_ATTACK) ||
	    CommonCallActive(b))
		return;
	/* A scheduled growl must not cut this runner's effort or reply. */
	if (reactions && !answer && b->common_voice_last && level.framenum - b->common_voice_last < 10)
		return;
	const bool bank = CommonHasVocals(b);
	/* Limit the local chorus, not distant groups or gameplay calls. */
	for (int n = 1; n <= game.maxclients; ++n) {
		const Bot &peer = g_bots[n];
		if (!peer.inuse || !peer.common_infected)
			continue;
		/* Reserve the first 1.5 s of the six-second call cooldown for the shriek. */
		if (!answer && bank && (peer.common_state == CI_ALERT || peer.common_call_until > level.time + 4.5f) &&
		    Dist(ent->s.origin, g_edicts[n].s.origin) <= 1200.0f)
			return;
		if (peer.common_voice_last && level.framenum - peer.common_voice_last < 4 &&
		    Dist(ent->s.origin, g_edicts[n].s.origin) < 512)
			return;
	}
	b->common_voice_last = level.framenum;
	CommonVocal kind = strike ? CIVOX_STRIKE : idle ? CIVOX_IDLE : CIVOX_RUSH;
	const char *clip = CommonVocalClip(b, answer && reactions ? CIVOX_ANSWER : kind);
	if (strike && b->common_timbre)
		b->common_alt_effort = !b->common_alt_effort;
	if (!clip)
		clip = idle ? va("Enemy/Dth/Arab/Choke%d.wav", 1 + (b->clientnum & 1))
		            : va("Enemy/Dth/Arab/Hit%d.wav", b->common_voice_variant);
	if (answer) {
		/* Replace the pending first rush, not the mood clock or its random draws. */
		b->common_voice_frame = 0;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_ANSWER ent %d t %.2f voice %d\n", G_EdictNum(ent), level.time, b->common_timbre);
	}
	gi.sound(ent, CHAN_VOICE, gi.soundindex(clip), idle ? 0.36f : 0.58f, ATTN_NORM, 0);
}

static bool CommonMantleLanding(edict_t *ent, edict_t *target, const vec3_t over, const vec3_t down, vec3_t landing,
                                int mask = MASK_PLAYERSOLID)
{
	trace_t land = gi.trace(over, ent->mins, ent->maxs, down, ent, mask | CONTENTS_LAVA | CONTENTS_SLIME);
	if (land.startsolid || land.fraction == 1 || land.ent != g_edicts || land.plane.normal[2] < 0.7f ||
	    (land.contents & (CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_LADDER)) ||
	    fabsf(land.endpos[2] - target->s.origin[2]) > 2 || !CommonReach(ent, land.endpos, target->s.origin))
		return false;
	if (!CommonMantleSupport(ent, land.endpos))
		return false;
	VectorCopy(land.endpos, landing);
	return true;
}

/* A front rank already fighting above the lip can close the straight
 * crossing. Aim just outside its hull, not at another point on its back.
 * Stay on the lower floor; the ordinary probe still owns lift-off. */
static bool CommonMantleLane(Bot *b, edict_t *ent, edict_t *target, const trace_t &face,
                             const vec3_t over, edict_t *blocker)
{
	static cvar_t *lane = gi.cvar("om_survival_common_mantle_lane", "0", 0);
	static cvar_t *queue = gi.cvar("om_survival_common_mantle_queue", "0", 0);
	if (!lane->value || !CommonPackEnabled() || !blocker || !blocker->client ||
	    HDist(ent->s.origin, face.endpos) > 8 || HDist(target->velocity, vec3_origin) > 10)
		return false;
	int axis = fabsf(face.plane.normal[0]) > 0.999f ? 1 : 0;
	if (fabsf(face.plane.normal[1 - axis]) < 0.999f)
		return false;
	const float *here = ent->s.origin;
	int first = blocker->s.origin[axis] >= target->s.origin[axis] ? 1 : -1;
	if (fabsf(ent->velocity[axis]) > 40)
		first = ent->velocity[axis] > 0 ? 1 : -1;
	for (int dir = first; dir; dir = dir == first ? -first : 0) {
		edict_t *peer = blocker;
		for (int rank = 0; rank < 2; ++rank) {
			const Bot *front = peer && peer->client ? BotFor(peer) : NULL;
			if (!front || !front->common_infected || front->common_target != target || !Alive(peer) ||
			    !peer->groundentity || fabsf(peer->s.origin[2] - target->s.origin[2]) > 2 ||
			    HDist(peer->velocity, vec3_origin) > 10)
				break;
			/* The next shoulder may be waiting just behind the attack ring.
			 * Once we slide, that same runner becomes the first blocker. */
			float distance = Dist(peer->s.origin, target->s.origin);
			bool waiting = CommonOutsideContact(distance);
			if (waiting && (!queue->value || (!rank && ent->velocity[axis] * dir <= 40) ||
			                CommonOutsideContact(distance - peer->maxs[axis] + peer->mins[axis])))
				break;
			vec3_t foot, high, crest, down, landing;
			VectorCopy(here, foot);
			/* Don't just graze the shoulder. PMove can stop short of the
			 * requested step, then round back into the peer on descent. */
			foot[axis] = peer->s.origin[axis] + dir * (ent->maxs[axis] + peer->maxs[axis] + 4);
			float shift = (foot[axis] - here[axis]) * dir;
			/* The starting centre can be off the middle of the file. */
			if (shift <= 0 || shift > 72 + (waiting ? ent->maxs[axis] : 0))
				break;
			trace_t side = gi.trace(here, ent->mins, ent->maxs, foot, ent, MASK_PLAYERSOLID);
			if (side.startsolid || side.fraction < 1 || !CommonReach(ent, here, foot))
				break;
			VectorCopy(foot, high);
			high[2] = over[2];
			trace_t rise = gi.trace(foot, ent->mins, ent->maxs, high, ent, MASK_PLAYERSOLID);
			if (rise.startsolid || rise.fraction < 1)
				break;
			VectorCopy(over, crest);
			crest[axis] = foot[axis];
			trace_t across = gi.trace(high, ent->mins, ent->maxs, crest, ent, MASK_PLAYERSOLID);
			if (across.startsolid || across.fraction < 1) {
				peer = across.ent;
				continue;
			}
			VectorCopy(crest, down);
			down[2] = here[2];
			if (!CommonMantleLanding(ent, target, crest, down, landing))
				break;
			b->common_following_route = 1;
			b->view_pitch = 0;
			b->view_yaw = YawTo(here, foot);
			b->fwd = fminf(260, shift / FRAMETIME);
			if (waiting && gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_MANTLE_QUEUE ent %d t %.2f peer %d foot %s\n", G_EdictNum(ent),
				           level.time, G_EdictNum(peer), vtos(foot));
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_MANTLE_LANE ent %d t %.2f peer %d foot %s exit %s\n", G_EdictNum(ent),
				           level.time, G_EdictNum(blocker), vtos(foot), vtos(landing));
			return true;
		}
	}
	return false;
}

/* A short local link, not a replacement for a route between floors. Probe
 * the face, standing clearance and landing separately: a diagonal sweep
 * from the floor to the landing necessarily intersects a vertical wall. */
static bool CommonMantle(Bot *b, edict_t *ent, edict_t *target, const float *sample, float *takeoff, bool *clipped)
{
	const float *here = sample ? sample : ent->s.origin;
	if (!b->survival_climb_top) {
		float dz = target->s.origin[2] - here[2];
		static cvar_t *approach = gi.cvar("om_survival_common_mantle_approach", "0", 0);
		bool probe = approach->value && !b->common_left;
		if (dz <= 40 || dz > 104 || ent->groundentity != g_edicts ||
		    b->common_ladder || Ducked(ent) || ent->waterlevel > 1 ||
		    level.time < b->survival_climb_cool || HDist(here, target->s.origin) > (probe ? 224 : 192))
			return false;
		vec3_t ahead, up, over, down;
		/* The survivor may still be settling onto the deck this tick.
		 * Confirm the floor within landing tolerance before approaching;
		 * never start a climb until the target is grounded. */
		if (!target->groundentity) {
			if (!probe || target->velocity[2] >= 0)
				return false;
			VectorCopy(target->s.origin, down);
			down[2] -= 2;
			trace_t floor = gi.trace(target->s.origin, target->mins, target->maxs, down, target, MASK_DEADSOLID);
			if (floor.startsolid || floor.fraction == 1 || floor.ent != g_edicts || floor.plane.normal[2] < 0.7f)
				return false;
		}
		VectorCopy(target->s.origin, ahead);
		ahead[2] = here[2];
		trace_t face = gi.trace(here, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
		/* A level sweep uphill sees the floor before the wall. Look one
		 * step higher, then walk the real hull to the base of that face.
		 * A local uphill approach may follow another runner. A remote
		 * route must not commit to an already occupied landing. */
		bool uphill = probe && !face.startsolid && face.fraction < 1 && face.plane.normal[2] >= 0.7f;
		if (uphill) {
			VectorCopy(here, up);
			up[2] = ahead[2] = here[2] + 18;
			face = gi.trace(up, ent->mins, ent->maxs, ahead, ent, MASK_DEADSOLID);
		} else if (HDist(here, ahead) > 192)
			return false;
		if (face.startsolid || face.fraction == 1 || face.ent != g_edicts ||
		    (face.contents & CONTENTS_LADDER) || fabsf(face.plane.normal[2]) > 0.1f)
			return false;
		float gap = HDist(here, face.endpos);
		if (gap <= 8 && !target->groundentity)
			return false;
		if (uphill) {
			vec3_t base;
			if (gap <= 8 || gap > 128 || !CommonWalk(ent, here, face.endpos, base) ||
			    base[2] <= here[2] || base[2] > here[2] + 18 || target->s.origin[2] - base[2] <= 40)
				return false;
			VectorCopy(base, face.endpos);
		} else if (gap > 96 || (gap > 8 && !CommonReach(ent, here, face.endpos)))
			return false;
		int mask = uphill && !sample ? MASK_DEADSOLID : MASK_PLAYERSOLID;
		const float *foot = gap > 8 ? face.endpos : here;
		VectorCopy(foot, up);
		up[2] = target->s.origin[2] + 20;
		trace_t rise = gi.trace(foot, ent->mins, ent->maxs, up, ent, mask);
		/* The previous climber's heels can still overlap the rise after
		 * landing. Only recover a stalled approach: a completed path also
		 * has no cells left, but its progress deadline hasn't expired. */
		static cvar_t *entry = gi.cvar("om_survival_common_mantle_entry", "0", 0);
		if (entry->value && !sample && gap > 8 && b->common_retry > 0 && level.time >= b->common_retry &&
		    level.time >= b->common_progress_until && !b->common_left && !b->common_length &&
		    Dist(target->s.origin, b->common_goal) <= 32 &&
		    (rise.startsolid || rise.fraction < 1) && rise.ent && rise.ent->client) {
			const Bot *lead = BotFor(rise.ent);
			vec3_t across;
			VectorSubtract(foot, rise.ent->s.origin, across);
			if (lead && lead->common_infected && lead->common_target == target && Alive(rise.ent) &&
			    rise.ent->groundentity && level.time < lead->survival_climb_cool &&
			    DotProduct(across, face.plane.normal) > ent->maxs[0] &&
			    fabsf(rise.ent->s.origin[2] - target->s.origin[2]) <= 2) {
				trace_t walk = gi.trace(here, ent->mins, ent->maxs, foot, ent, MASK_PLAYERSOLID);
				if (!walk.startsolid && (walk.fraction == 1 || (walk.ent == rise.ent &&
				    walk.fraction * gap > ent->maxs[0] - ent->mins[0]))) {
					mask = MASK_DEADSOLID;
					rise = gi.trace(foot, ent->mins, ent->maxs, up, ent, mask);
				}
			}
		}
		if (rise.startsolid || rise.fraction < 1)
			return false;
		/* The face hit is the hull centre, one radius short of the edge.
		 * Go straight over its normal so neighbours keep parallel lanes. */
		/* The last fraction of a step toward the survivor can put the
		 * face trace on the other side of a shoulder. Keep the planned
		 * line, but still sweep from the actual, quantized position. */
		static cvar_t *edge = gi.cvar("om_survival_common_mantle_edge", "0", 0);
		bool aligned = edge->value && !sample && gap <= 8 && b->common_edge && b->common_left == 1 &&
		               Dist(here, b->common_path[0]) <= 8 && Dist(target->s.origin, b->common_goal) <= 32;
		const float *line = aligned ? b->common_path[0] : face.endpos;
		VectorMA(line, -24, face.plane.normal, down);
		/* At an outside corner the shoulder can touch the deck while the
		 * centre hangs over empty space. Step one radius inward along the
		 * edge, then validate that diagonal crossing with the whole hull. */
		vec3_t sole;
		VectorCopy(down, sole);
		sole[2] = target->s.origin[2] + ent->mins[2] - 2;
		if (!(gi.pointcontents(sole) & CONTENTS_SOLID)) {
			vec3_t along;
			VectorSubtract(target->s.origin, down, along);
			along[2] = 0;
			float normal = DotProduct(along, face.plane.normal);
			VectorMA(along, -normal, face.plane.normal, along);
			if (VectorNormalize(along) < ent->maxs[0])
				return false;
			VectorMA(down, ent->maxs[0], along, down);
		}
		VectorCopy(down, over);
		over[2] = up[2];
		trace_t clear = gi.trace(up, ent->mins, ent->maxs, over, ent, mask);
		if (aligned && gix.cvar_value("om_botdebug") >= 7)
			gi.dprintf("CI_EDGE_ALIGN ent %d t %.2f at %.3f %.3f planned %.3f %.3f clear %.3f %.3f hit %d\n",
			           G_EdictNum(ent), level.time, here[0], here[1], line[0], line[1], clear.endpos[0],
			           clear.endpos[1], clear.ent ? G_EdictNum(clear.ent) : -1);
		vec3_t landing;
		if (clear.startsolid || clear.fraction < 1) {
			/* A grounded neighbour can occupy the back of the landing
			 * without covering the lip. Clip the crossing to the swept
			 * segment and require support under its centre, as usual. */
			const Bot *peer = edge->value && !clear.startsolid && clear.ent && clear.ent->client ? BotFor(clear.ent) : nullptr;
			if (!peer || !peer->common_infected || peer->common_target != target || !Alive(clear.ent) ||
			    !clear.ent->groundentity || fabsf(clear.ent->s.origin[2] - target->s.origin[2]) > 2 ||
			    level.time < peer->survival_climb_cool || HDist(up, clear.endpos) <= 16)
				return !sample && CommonMantleLane(b, ent, target, face, over, clear.ent);
			vec3_t bottom;
			VectorCopy(clear.endpos, bottom);
			bottom[2] = down[2];
			if (!CommonMantleLanding(ent, target, clear.endpos, bottom, landing, mask))
				return !sample && CommonMantleLane(b, ent, target, face, over, clear.ent);
			/* Two live approaches cannot share this one-body pocket. */
			if (clipped) {
				for (int n = (int)maxclients->value + 1; n <= game.maxclients; ++n) {
					const Bot &other = g_bots[n];
					if (&other != b && other.inuse && other.common_target == target && other.common_left &&
					    !other.common_length && level.time < other.common_progress_until && Alive(g_edicts + n) &&
					    Dist(other.common_path[0], foot) < ent->maxs[0] - ent->mins[0])
						return false;
				}
				*clipped = true;
			}
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_MANTLE_EDGE ent %d t %.2f probe %d foot %s exit %s peer %d\n", G_EdictNum(ent),
				           level.time, sample != nullptr, vtos(foot), vtos(landing), G_EdictNum(clear.ent));
		} else if (!CommonMantleLanding(ent, target, over, down, landing, mask))
			return false;
		if (sample) {
			VectorCopy(foot, takeoff);
			return true;
		}
		if (gap > 8) {
			if (!uphill && mask == MASK_DEADSOLID) {
				/* Keep only the walk, never a permission to jump through
				 * a peer. Takeoff still requires a fresh live sweep. */
				VectorCopy(foot, b->common_path[0]);
				b->common_left = 1;
				b->common_edge = false;
				b->common_step_distance = gap;
				b->common_progress_until = level.time + 1.0f;
				if (gix.cvar_value("om_botdebug") >= 5)
					gi.dprintf("CI_MANTLE_ENTRY ent %d t %.2f foot %s exit %s\n", G_EdictNum(ent),
					           level.time, vtos(foot), vtos(landing));
			}
			if (uphill && gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_MANTLE_APPROACH ent %d t %.2f foot %s exit %s settling %d\n", G_EdictNum(ent),
				           level.time, vtos(foot), vtos(landing), !target->groundentity);
			b->common_following_route = 1;
			b->view_pitch = 0;
			b->view_yaw = YawTo(here, face.endpos);
			b->fwd = BotMax();
			return true;
		}
		b->common_edge = clear.fraction < 1;
		VectorCopy(landing, b->survival_climb_land);
		b->survival_climb_top = landing[2] - here[2];
		b->survival_climb_until = level.time + 1.0f;
		b->survival_climb_cool = level.time + 1.5f;
		b->common_left = b->pack_left = b->cur_wp = b->dest_wp = 0;
		b->common_retry = b->jump_until = 0;
		PModel_SurvivalClimb(ent, b->survival_climb_top / 180.0f);
	}
	/* PMove owns every position and resolves collisions even if a second
	 * climber reaches the landing after the original clearance check. */
	vec3_t delta;
	VectorSubtract(b->survival_climb_land, here, delta);
	float remaining = delta[2];
	delta[2] = 0;
	float distance = VectorNormalize(delta);
	b->common_following_route = 1;
	b->view_pitch = -20;
	b->fwd = b->side = 0;
	if (distance > 1)
		b->view_yaw = vectoyaw(delta);
	if (remaining > 0 && distance > 16) {
		VectorSet(ent->velocity, 0, 0, 225);
	} else {
		float speed = distance > 16 ? 160 : (distance > 1 ? distance / FRAMETIME : 0);
		ent->velocity[0] = speed * delta[0];
		ent->velocity[1] = speed * delta[1];
		if (ent->velocity[2] > 40)
			ent->velocity[2] = 40;
	}
	if (gix.cvar_value("om_botdebug") >= 5)
		gi.dprintf("CI_MANTLE ent %d t %.2f at %s land %s remaining %.2f\n", G_EdictNum(ent), level.time,
		           vtos(here), vtos(b->survival_climb_land), remaining);
	return true;
}

static void CommonInfectedThink(Bot *b, edict_t *ent, usercmd_t *cmd)
{
	static cvar_t *strings = gi.cvar("om_survival_common_series", "0", 0);
	const bool series = strings->value != 0;
	const bool nav = CommonNavEnabled();
	if (nav && level.intermissiontime)
		return;
	edict_t *target = b->common_target;
	bool valid = CommonTargetValid(ent, target);
	if (target) b->common_search_until = 0;
	if (valid && level.framenum >= b->common_heard_until) {
		const float sight = GM_SurvivalSight(1600);
		if (sight < 1600 && Dist(ent->s.origin, target->s.origin) > sight) {
			valid = false;
			// A stair detour can leave the sight radius. Keep the validated
			// route to its old goal, not a reference to the moving survivor.
			if (nav && b->common_state == CI_CHASE && b->common_left)
				b->common_search_until = level.framenum + 100;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("MIST lost ent %d tick %d dist %.1f\n", G_EdictNum(ent), level.framenum,
				           Dist(ent->s.origin, target->s.origin));
		}
	}
	bool mantle = valid && CommonMantleEnabled(b) && level.time >= b->survival_limp_until &&
	              !(ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG)));
	if (b->survival_climb_top && (ent->groundentity || !mantle || level.time >= b->survival_climb_until ||
	    level.framenum < b->common_shove_end)) {
		/* A neighbour can clip a clear crossing in flight. PMove may
		 * report another climber as ground. Require centre support on
		 * flanks just as for a crossing clipped at takeoff. */
		static cvar_t *crest = gi.cvar("om_survival_common_mantle_crest", "0", 0);
		if (crest->value && mantle && !b->common_edge && ent->groundentity &&
		    fabsf(ent->s.origin[2] - b->survival_climb_land[2]) <= 2 &&
		    gix.cvar_value("om_survival_common_mantle_edge") && !CommonMantleSupport(ent, ent->s.origin)) {
			b->common_edge = true;
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_CREST ent %d t %.2f at %s land %s\n", G_EdictNum(ent), level.time,
				           vtos(ent->s.origin), vtos(b->survival_climb_land));
		}
		b->survival_climb_top = b->survival_climb_until = 0;
	}
	if ((b->pack_yielded || b->pack_filled || b->pack_gap_until > level.time || b->pack_spread_until > level.time) &&
	    (!valid || HDist(target->velocity, vec3_origin) >= 10)) {
		b->pack_spread_until = 0;
		b->pack_yielded = false;
		b->pack_filled = false;
		b->pack_gap_until = 0;
	}
	if (!series || !valid)
		b->common_front = false;
	if (!series || !valid || b->common_state != CI_ATTACK || b->common_strike_target != G_EdictNum(target))
		b->common_attack_count = 0;
	if (b->common_state != CI_ATTACK || !valid)
		b->common_strike_frame = 0;
	if (!valid) {
		b->common_heard_until = 0;
		b->common_answer_frame = 0;
		b->common_wander_entry = 0;
		b->pack_shift = 0;
		b->common_raked = false;
		if (nav && target && !b->common_search_until) {
			b->pack_left = 0;
			b->common_left = b->dest_wp = b->cur_wp = 0;
			b->common_retry = 0;
		}
		b->common_target = NULL;
		b->enemy = NULL;
		target = NULL;
		if (b->common_state != CI_ALERT)
			CommonStateSet(b, ent, CI_IDLE);
	}
	if (b->common_state == CI_IDLE) {
		if (!target)
			target = CommonSightTarget(b, ent);
		if (!target && gix.cvar_value("om_survival_test_common_target") != 0.0f) {
			/* Test-only route probe: force the living human target without
			 * changing production perception or the idle no-search rule. */
			for (int i = 1; i <= game.maxclients; i++) {
				edict_t *o = g_edicts + i;
				if (CommonTargetValid(ent, o)) {
					target = o;
					break;
				}
			}
		}
		if (target) {
			b->common_search_until = 0;
			b->common_target = target;
			b->enemy = target;
			b->common_alert_phase = 1;
			b->common_state_until = Bot_CommonAlertDeadline();
			Bot_CommonPlantFeet(ent);
			b->view_yaw = YawTo(ent->s.origin, target->s.origin);
			b->view_pitch = 0;
			b->dest_wp = 0;
			CommonStateSet(b, ent, CI_ALERT);
		} else {
			b->enemy = NULL;
			b->view_pitch = 15.0f;
			bool searching = false;
			if (b->common_search_until) {
				vec3_t last;
				VectorCopy(b->common_goal, last);
				searching = nav && level.framenum < b->common_search_until &&
				            Dist(ent->s.origin, last) > 40 && CommonFollow(b, ent, last);
				if (!searching) {
					b->common_search_until = b->common_left = b->cur_wp = b->dest_wp = 0;
					b->common_retry = 0;
				}
			}
			const bool wandering = !searching && CommonWandering(b);
			if (!searching && !wandering && !b->dest_wp && level.time >= b->common_idle_stop_until) {
				CommonIdleDestination(b, ent);
				b->common_idle_stop_until = level.time + 1.0f + gix.flrand(0.0f, 2.0f);
			}
			if (searching)
				b->buttons |= BUTTON_RUN;
			else if (wandering)
				CommonWander(b, ent);
			else if (level.time < b->common_idle_stop_until)
				b->fwd = 0;
			else if (b->dest_wp) {
				/* Idle assault still uses the common-infected hull-aware route
				 * branch; the destination remains the survival base. */
				b->common_following_route = 1;
				if (nav)
					CommonBaseLanding(b, ent);
				if (nav && Dist(ent->s.origin, b->dest_origin) < 40)
					b->fwd = 0;
				else if (!nav || !CommonFollow(b, ent, b->dest_origin))
					FollowWaypoints(b, ent);
			}
			else
				b->fwd = 0;
			if (level.time >= b->survival_voice_until && !CommonVoiceEnabled()) {
				gi.sound(ent, CHAN_VOICE, gi.soundindex("enemy/ra1/ger1/Wake1.wav"), 0.45f, ATTN_NORM, 0);
				b->survival_voice_until = level.time + 7.0f + gix.flrand(0.0f, 5.0f);
			}
		}
	}
	if (b->common_state == CI_ALERT) {
		b->enemy = b->common_target;
		if (!CommonTargetValid(ent, b->enemy)) {
			CommonStateSet(b, ent, CI_IDLE);
		} else {
			b->view_yaw = YawTo(ent->s.origin, b->enemy->s.origin);
			b->view_pitch = 0;
			b->fwd = 0; /* mandatory 300 ms freeze before the shriek */
			if (gix.cvar_value("om_botdebug") >= 5)
				gi.dprintf("CI_HOLD ent %d t %.2f at (%.3f %.3f %.3f) speed %.2f\n", G_EdictNum(ent), level.time,
				           ent->s.origin[0], ent->s.origin[1], ent->s.origin[2], HDist(ent->velocity, vec3_origin));
			if (level.time >= b->common_state_until) {
				CommonShriek(b, ent);
				Bot_CommonInfectedNoise(ent, ent->s.origin, 1200.0f, 3); /* 15 m horde call */
				b->common_call_until = level.time + 6.0f;
				CommonStateSet(b, ent, CI_CHASE);
				b->common_target = b->enemy;
				b->view_yaw = YawTo(ent->s.origin, b->enemy->s.origin);
			}
		}
	}
	/* Braking PMove does not stop a FINISH_CYCLE run. Freeze its current
	 * sample once (a repeated Ghoul Pause would advance the frozen pose). */
	static cvar_t *hold = gi.cvar("om_survival_common_hold_pose", "0", 0);
	G3Body *body = ent->g3body;
	if (body && body->cur) {
		bool planted = hold->value && b->common_state == CI_ALERT && ent->groundentity &&
		               !ent->velocity[0] && !ent->velocity[1] && level.time >= b->survival_climb_until &&
		               (body->cur->cls == ANIMCLS_STATIONARY || body->cur->cls == ANIMCLS_MOVE);
		if (planted && !body->pauseKind)
			body->Pause(CI_ALERT_PAUSE, level.time);
		else if (!planted && body->pauseKind == CI_ALERT_PAUSE)
			body->Resume();
	}
	if (level.framenum >= b->common_shove_end &&
	    (b->common_state == CI_CHASE || b->common_state == CI_ATTACK || b->common_state == CI_STAGGER)) {
		b->enemy = b->common_target;
		if (!CommonTargetValid(ent, b->enemy)) {
			b->common_target = NULL;
			b->enemy = NULL;
			CommonStateSet(b, ent, CI_IDLE);
		} else if (mantle && CommonMantle(b, ent, b->enemy)) {
			b->common_front = false;
		} else {
			vec3_t aim, eye, delta, ang;
			Eye(ent, eye);
			VectorCopy(b->enemy->s.origin, aim);
			aim[2] += 16;
			VectorSubtract(aim, eye, delta);
			vectoangles(delta, ang);
			b->view_yaw = ang[YAW]; /* head and body snap toward prey, no human turn easing */
			b->view_pitch = ang[PITCH];
			float d = Dist(ent->s.origin, b->enemy->s.origin);
			if (b->common_wander_until) {
				b->common_walking = false;
				b->common_wander_until = 0;
				if (nav && d >= 768 && g_wps.count && gix.cvar_value("om_survival_common_approach"))
					b->common_wander_entry = Bot_WaypointSurvivalBaseNode(ent->s.origin);
			}
			if (d > 120) {
				b->pack_shift = 0;
				b->common_raked = false;
			}
			float dz = b->enemy->s.origin[2] - ent->s.origin[2];
			bool route_to_target = nav ? d > 384 || !CommonReach(ent, ent->s.origin, b->enemy->s.origin)
			                           : fabsf(dz) > 40.0f || (d > 100.0f && BodyBlocked(ent, YawTo(ent->s.origin, b->enemy->s.origin)));
			bool crawling = ent->g3body && (ent->g3body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG));
			if (nav && !route_to_target) {
				b->common_ladder = 0;
				b->common_left = b->dest_wp = b->cur_wp = 0;
				b->common_retry = 0;
			}
			bool melee = d <= 120.0f && fabsf(dz) <= 40.0f && (!nav || (!route_to_target && BotVisible(ent, b->enemy)));
			/* BotVisible ignores clients. Check the actual swipe line so a
			 * blocked attacker goes around the front rank instead. */
			bool followed_route = false;
			bool hold_opening = false;
			if (CommonPackEnabled()) {
				bool blocked = d <= 360 && fabsf(dz) <= 40 &&
				               gi.trace(eye, NULL, NULL, b->enemy->s.origin, ent, MASK_PLAYERSOLID).ent != b->enemy;
				if (blocked)
					melee = false;
				/* A clear swipe ray to the centre can still steer our shoulder
				 * into the front rank. Finish along the open side of the hull. */
				if (b->pack_spread_until > level.time && melee && !crawling && ent->groundentity &&
				    fabsf(dz) <= 1 && CommonOutsideContact(d) && !b->common_strike_frame &&
				    gix.cvar_value("om_survival_common_spread")) {
					int axis = fabsf(delta[0]) > fabsf(delta[1]) ? 0 : 1;
					float gap = ent->maxs[axis] - b->enemy->mins[axis] + 0.25f;
					if (fabsf(delta[1 - axis]) <= gap && fabsf(delta[axis]) > gap) {
						vec3_t edge;
						VectorCopy(ent->s.origin, edge);
						edge[axis] = b->enemy->s.origin[axis] + (delta[axis] > 0 ? -gap : gap);
						trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, edge, ent, MASK_PLAYERSOLID);
						if (!tr.startsolid && tr.fraction == 1 && CommonReach(ent, ent->s.origin, edge))
							b->view_yaw = YawTo(ent->s.origin, edge);
					}
				}
				/* A jamb can stop the shoulders without blocking a swipe. Sliding
				 * sideways along it is still contact, not a reason to turn back. */
				static cvar_t *jamb = gi.cvar("om_survival_common_jamb", "0", 0);
				static cvar_t *drive = gi.cvar("om_survival_common_jamb_drive", "0", 0);
				/* A leg injury can outlast the limp. A standing, pinned survivor
				 * of a leg shot still has the same reach through a doorway. */
				static cvar_t *woundedJamb = gi.cvar("om_survival_common_wounded_jamb", "0", 0);
				if (jamb->value && series && route_to_target && !blocked && ent->groundentity &&
				    d <= 64 && fabsf(dz) <= 18 &&
				    (!crawling || (woundedJamb->value && !Ducked(ent) && d <= 48))) {
					bool pinned = HDist(ent->velocity, vec3_origin) < 10;
					if (!pinned && drive->value) {
						vec3_t ahead;
						DirPoint(ent, b->view_yaw, 4, 0, ahead);
						trace_t wall = gi.trace(ent->s.origin, ent->mins, ent->maxs, ahead, ent, MASK_PLAYERSOLID);
						pinned = !wall.startsolid && wall.fraction < 1 && wall.ent == g_edicts && fabsf(wall.plane.normal[2]) < 0.1f;
					}
					if (pinned && BotVisible(ent, b->enemy)) {
						vec3_t mins = {-4, -4, -4}, maxs = {4, 4, 4};
						trace_t hand = gi.trace(eye, mins, maxs, b->enemy->s.origin, ent, MASK_PLAYERSOLID);
						melee = !hand.startsolid && hand.ent == b->enemy;
						hold_opening = melee;
						if (gix.cvar_value("om_botdebug") >= 6)
							gi.dprintf("CI_JAMB ent %d t %.2f dist %.1f clear %d\n", G_EdictNum(ent), level.time, d, (int)melee);
					}
				}
				if (!crawling && (blocked || (b->pack_left && !melee)))
					followed_route = CommonPackApproach(b, ent, b->enemy, d);
				else
					b->pack_left = 0;
				if (!followed_route && !crawling && d > 120 && d <= 360 && fabsf(dz) <= 40)
					followed_route = CommonTrail(b, ent, b->enemy);
				if (!crawling && !melee && !followed_route && dz < -18 && b->common_state == CI_CHASE) {
					if (CommonDropContinue(b, ent))
						followed_route = true;
					else {
						float range = HDist(ent->s.origin, b->enemy->s.origin);
						bool stacked = CommonDropEnabled() && dz >= -160 && range <= 192 &&
						               (dz < -96 || range <= 96 || HDist(ent->velocity, vec3_origin) < 40) &&
						               CommonCrowdSize();
						static cvar_t *sill = gi.cvar("om_survival_common_sill", "0", 0);
						static cvar_t *low = gi.cvar("om_survival_common_sill_low", "0", 0);
						bool riding = dz < -40 || (low->value && dz <= -32 && ent->velocity[2] == 0);
						bool pinned = sill->value && range > 192 && range <= 512 && riding && dz >= -82 &&
						              HDist(ent->velocity, vec3_origin) < 80 && CommonDropEnabled() && CommonCrowdSize();
						if (stacked || pinned || (!route_to_target && d <= 120 && dz < -40))
							followed_route = CommonDismount(b, ent, b->enemy, pinned);
					}
				}
			}
			b->common_front = series && melee;
			const bool canStart = melee && (!series || level.time >= b->common_next_attack);
			if (b->common_state == CI_STAGGER && level.time >= b->common_stagger_until)
				CommonStateSet(b, ent, canStart ? CI_ATTACK : CI_CHASE);
			if (b->common_state == CI_CHASE && canStart)
				CommonStateSet(b, ent, CI_ATTACK);
			if (b->common_state == CI_ATTACK && ((nav || series) ? !melee : (d > 140.0f || fabsf(dz) > 40.0f)))
				CommonStateSet(b, ent, CI_CHASE);
			/* Neither route follower should steer a pinned attacker past a clear swipe. */
			if (!followed_route && !hold_opening)
				followed_route = nav && route_to_target && CommonFollow(b, ent, b->enemy->s.origin);
			if (followed_route && crawling)
				b->fwd = BotMax() * 0.45f;
			if (!followed_route && route_to_target && !crawling && !hold_opening) {
				/* A direct chase parks under a ledge.  Select a waypoint on the
				 * target's floor and let the stock hull-aware follower handle
				 * stairs, ladders and jump links. */
				if (!b->dest_wp) {
					int node = 0;
					float best = 0;
					for (int i = 1; i <= g_wps.count; i++) {
						if (g_wps.wp[i].spawn || fabsf(g_wps.wp[i].origin[2] - b->enemy->s.origin[2]) > 40.0f)
							continue;
						float nd = Dist(g_wps.wp[i].origin, b->enemy->s.origin);
						if (nd > 640.0f || (node && nd >= best) || DestRefused(b, i))
							continue;
						node = i;
						best = nd;
					}
					if (node) {
						b->dest_wp = node;
						VectorCopy(g_wps.wp[node].origin, b->dest_origin);
					}
				}
				b->fwd = b->side = 0;
				b->common_following_route = b->dest_wp ? 1 : 0;
				followed_route = b->dest_wp && FollowWaypoints(b, ent);
				b->common_following_route = followed_route ? 1 : 0;
			}
			if (!followed_route) {
				/* A vertical pursuit must not fall through to a direct sprint when
				 * the current route edge is temporarily unavailable. That pushes the
				 * hull into the ledge and makes the next route selection oscillate. */
				if (route_to_target && (!crawling || hold_opening)) {
					b->common_following_route = 1;
					b->fwd = 0;
					b->side = 0;
				} else {
					b->common_following_route = 0;
					b->fwd = crawling ? BotMax() * 0.45f : BotMax();
				}
			}
			if (!crawling)
				b->buttons |= BUTTON_RUN;
			if (!nav && b->common_state == CI_ATTACK && !crawling && !followed_route) {
				/* Do not drive into the victim's solid hull.  At melee range
				 * common infected orbit on a fixed side while the slash keeps
				 * firing; farther attackers still sprint straight in. */
				if (d <= 120.0f && !CommonOutsideContact(d)) {
					b->fwd = 0;
					b->side = (G_EdictNum(ent) & 1) ? BotMax() : -BotMax();
				}
			}
			CommonAttack(b, ent, melee, d, series);
			if (b->fwd > 0 && JumpableObstacle(ent, b->view_yaw)) {
				/* A 32-unit probe can hit several steps or the side of a ramp.
				 * Don't launch off a walkable ascent while turning past a peer. */
				static cvar_t *walk = gi.cvar("om_survival_common_walk_ramp", "0", 0);
				const float *step = b->common_left ? b->common_path[b->common_left - 1] : NULL;
				if (!walk->value || !followed_route || !step || b->pack_left || b->common_state != CI_CHASE ||
				    step[2] <= ent->s.origin[2] || HDist(ent->s.origin, step) > 144 ||
				    !CommonReach(ent, ent->s.origin, step))
					b->jump_until = level.time + 0.35f;
			}
		}
	}
	CommonVoice(b, ent);
	/* At sprint speed a runner can cross a narrow sill between CI_FRAMEs. */
	if (nav && gix.cvar_value("om_botdebug") >= 4 &&
	    (level.time >= b->common_log_until || gix.cvar_value("om_botdebug") >= 7))
		gi.dprintf("CI_POS ent %d t %.2f at %s left %d\n", G_EdictNum(ent), level.time, vtos(ent->s.origin), b->common_left);
	if (gix.cvar_value("om_botdebug") && level.time >= b->common_log_until) {
		float d = b->common_target ? Dist(ent->s.origin, b->common_target->s.origin) : -1.0f;
		float speed = sqrtf(ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1]);
		gi.dprintf("CI_FRAME ent %d state %s t %.2f dist %.1f speed %.1f fwd %.0f target %d\n",
		           G_EdictNum(ent), CommonStateName(b->common_state), level.time, d, speed, b->fwd,
		           b->common_target ? G_EdictNum(b->common_target) : 0);
		b->common_log_until = level.time + 0.25f;
	}
	Finalize(b, ent, cmd);
}

/* horde voice + idle scan; runs for both pipelines (the common-infected
 * controller returns before the main survival block) */
static void SurvivalHordeMood(Bot *b, edict_t *ent)
{
	/* voice: the pack sounds feral — dog barks and growls, not soldiers */
	if (b->enemy && !b->survival_had_enemy) {
		SurvivalVocalize(b, ent, 1.0f);
		b->survival_voice_until = level.time + 4.0f;
		b->survival_fidget = level.time + 4.0f; /* no idle break during the first rage */
	}
	b->survival_had_enemy = b->enemy != NULL;
	if (b->enemy)
		b->survival_prey_time = level.time;
	/* the rage: a charging pack barks and snarls non-stop */
	if (b->enemy && level.time >= b->survival_voice_until) {
		SurvivalVocalize(b, ent, 1.0f);
		b->survival_voice_until = level.time + 2.0f + (float)(rand() % 2);
	}
	if (!b->enemy && level.time >= b->survival_voice_until) {
		SurvivalVocalize(b, ent, 0.55f);
		b->survival_voice_until = level.time + 4.0f + (float)(rand() % 4);
	}
	if (b->common_infected)
		return; /* the CI controller owns the view */
	/* calm and standing: scan the area with a slow look (idle break) */
	if (!b->enemy && level.time - b->survival_prey_time > 10.0f &&
	    level.time >= b->survival_fidget) {
		float spd2 = ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1];
		if (spd2 < 400.0f) {
			PModel_SurvivalIdleBreak(ent);
			b->survival_fidget_yaw = AngleNorm180(b->view_yaw + gix.flrand(-70.0f, 70.0f));
			b->survival_fidget = level.time + 8.0f + gix.flrand(0.0f, 6.0f);
		}
	}
	/* during the 2 s after the pick, drift the view to the look target */
	if (!b->enemy && level.time < b->survival_fidget - 6.0f &&
	    fabsf(AngleNorm180(b->survival_fidget_yaw - b->view_yaw)) > 2.0f)
		b->view_yaw = AngleNorm180(b->view_yaw +
		    AngleNorm180(b->survival_fidget_yaw - b->view_yaw) * 0.08f);
}

void Bot_Think(Bot *b, edict_t *ent, usercmd_t *cmd)
{
	memset(cmd, 0, sizeof(*cmd));
	b->fwd = b->side = b->up = 0;
	b->buttons = 0;
	b->crouch_wp = 0;
	b->fire_pri = b->fire_alt = 0;
	if (ent->client)
		b->view_yaw = ent->client->v_angle[YAW];

	/* test aid: hold the pose so a screenshot can see the body, the gun and the feet */
	{
		static cvar_t *still;
		if (!still)
			still = gi.cvar("om_botstill", "0", 0);
		if (still->value) {
			/* the shot log needs more than one bullet. A pistol puts him down on the first hit,
			   and the corpse then lets the rest through. */
			static cvar_t *dbg;
			if (!dbg)
				dbg = gi.cvar("om_botdebug", "0", 0);
			if (dbg->value && ent->health < 80) {
				ent->health = 100;
				ent->deadflag = DEAD_NO;
				if (ent->client)
					ent->client->ps.pmove.pm_type = PM_NORMAL;
			}
			if (ent->client)
				b->view_pitch = ent->client->v_angle[PITCH];
			Finalize(b, ent, cmd);
			return;
		}
	}

	if (ent->health <= 0 || ent->deadflag) {
		b->enemy = NULL;
		b->cur_wp = 0;
		b->dest_wp = 0;
		b->item = NULL;
		b->chase_stage = 0;
		if (gix.irand(0, 1))
			b->buttons |= BUTTON_ATTACK;
		Finalize(b, ent, cmd);
		return;
	}
	if (GM_Mode() == GM_SURVIVAL && b->survival_zombie) {
		/* mapcfgs/default.cfg is executed after the test wave's bot clients are
		 * created.  Keep the opt-in live, while preserving the stock pipeline at
		 * cvar 0 and allowing the cvar to be changed between waves. */
		b->common_infected = gix.cvar_value("om_survival_common_infected") != 0.0f;
		SurvivalHordeMood(b, ent); /* voice + idle scan for both pipelines */
	}
	if (b->common_infected && GM_Mode() == GM_SURVIVAL) {
		b->common_following_route = 0;
		b->common_trailing = false;
		/* ClientThink stores the bot's commanded view separately from the
		 * entity yaw.  On spawn the latter is the authored facing and is the
		 * only stable idle heading until the first command is applied. */
		if (b->common_state == CI_IDLE && !b->common_target)
			b->view_yaw = ent->s.angles[YAW];
		edict_t *use = UseProbe(ent);
		if (use && use->classname && strstr(use->classname, "door") &&
		    level.time - b->door_pause_until > 2.0f) {
			b->door_pause_until = level.time + 1.5f;
			b->buttons |= BUTTON_USE;
			if (gix.cvar_value("om_botdebug"))
				gi.dprintf("CI_USE ent %d %s t %.2f\n", G_EdictNum(ent), use->classname, level.time);
		}
		CommonInfectedThink(b, ent, cmd);
		return;
	}
	/* 1 prepare */
	int w = BotCurWeapon(ent);
	if (w != b->last_weapon) {
		b->last_weapon = w;
		b->weapon_hold_until = level.time + 2.0f;
	}
	edict_t *u = UseProbe(ent);
	if (u && u->classname && strstr(u->classname, "door") && level.time - b->door_pause_until > 2.0f) {
		b->door_pause_until = level.time + 1.5f;
		b->buttons |= BUTTON_USE;
	}
	if (ent->health >= 1 && ent->health <= 49)
		RequestItem(b, ent, IT_MEDKIT); /* selected, then used (SPEC-AMEND-005 G5.4) */
	RefreshLastWaypoint(b, ent);
	/* Zombie Survive: knife-only wave bots run the stock pipeline below
	 * (acquire a visible survivor, knife fight, last-sighting chase, waypoint
	 * march with doors, jumps and ladders).  Only the objective differs:
	 * with no enemy the march destination is the survivor base node. */
	if (b->survival_zombie && GM_Mode() == GM_SURVIVAL) {
		if (!b->enemy && !b->dest_wp) {
			/* a machine that hurt the horde gets clawed down before the
			 * march resumes (turrets on ledges: the climb handles the way up) */
			if (b->survival_prop && level.time < b->survival_prop_until &&
			    (!b->survival_prop->inuse || b->survival_prop->health <= 0))
				b->survival_prop = NULL;
			if (b->survival_prop && level.time >= b->survival_prop_until)
				b->survival_prop = NULL;
			if (b->survival_prop) {
				edict_t *prop = b->survival_prop;
				float d = Dist(ent->s.origin, prop->s.origin);
				TurnTowards(b, YawTo(ent->s.origin, prop->s.origin));
				if (d > 96.0f) {
					b->fwd = BotMax();
					MoveWindows(b, ent->s.origin, prop->s.origin, 45);
				} else {
					b->fwd = 0;
					Fire(b, ent, prop);
				}
			} else {
			vec3_t anchor;
			bool at_base = GM_SurvivalPlayerBase(anchor) &&
			               Dist(ent->s.origin, anchor) < 600.0f;
			bool calm = level.time - b->survival_prey_time > 10.0f;
			if (at_base && calm && level.time >= b->survival_wander_until) {
				/* arrived at an empty base: mill around the area in short
				 * hops instead of orbiting the anchor node or roaming back
				 * across the map */
				int cand[16], picks = 0;
				for (int i = 1; i <= g_wps.count && picks < 16; i++) {
					if (g_wps.wp[i].spawn || Dist(g_wps.wp[i].origin, anchor) > 600.0f ||
					    Dist(g_wps.wp[i].origin, ent->s.origin) < 64.0f)
						continue;
					cand[picks++] = i;
				}
				if (picks > 0) {
					int w = cand[gix.irand(0, picks - 1)];
					if (!DestRefused(b, w)) {
						b->dest_wp = w;
						VectorCopy(g_wps.wp[w].origin, b->dest_origin);
					}
				}
				b->survival_wander_until = level.time + 6.0f + gix.flrand(0.0f, 4.0f);
			} else if (!at_base) {
				int base = Bot_WaypointSurvivalBaseNode(ent->s.origin);
				if (base > 0 && !DestRefused(b, base)) {
					b->dest_wp = base;
					VectorCopy(g_wps.wp[base].origin, b->dest_origin);
				}
			}
			} /* prop handled, else march/wander */
		}
		/* a wave zombie with no prey and no progress for 15 s is lost (a
		 * jammed pocket, a dead route): lift it onto the assault route near
		 * the base so one straggler never stalls the wave */
		if (!b->enemy) {
			float spd2 = ent->velocity[0] * ent->velocity[0] + ent->velocity[1] * ent->velocity[1];
			if (spd2 < 900.0f) {
				if (b->survival_stuck_since <= 0.0f)
					b->survival_stuck_since = level.time;
				else if (level.time - b->survival_stuck_since > 15.0f) {
					vec3_t anchor;
					if (GM_SurvivalPlayerBase(anchor) && Dist(ent->s.origin, anchor) > 700.0f) {
						int w = Bot_WaypointSurvivalBaseNode(anchor);
						if (w > 0) {
							VectorCopy(g_wps.wp[w].origin, ent->s.origin);
							ent->s.origin[2] += 4.0f;
							VectorClear(ent->velocity);
							if (ent->client)
								for (int k = 0; k < 3; k++)
									ent->client->ps.pmove.origin[k] = (short)(ent->s.origin[k] * 8);
							gi.linkentity(ent);
							b->dest_wp = 0;
							b->cur_wp = 0;
							gi.dprintf("Zombie Survive: unstuck lift %d to wp %d\n", G_EdictNum(ent), w);
						}
					}
					b->survival_stuck_since = level.time; /* next rescue window */
				}
			} else
				b->survival_stuck_since = 0.0f;
		}
		if (BotCurWeapon(ent) != WP_KNIFE && ent->client && ent->client->inv) {
			/* a wave zombie owns exactly a knife: picked-up map weapons are
			 * stripped again ("itemnext" cycles items, not weapons). */
			static cvar_t *dbg;
			if (!dbg)
				dbg = gi.cvar("om_botdebug", "0", 0);
			if (dbg->value)
				gi.dprintf("ZBOT %d curweapon %d, stripping to knife\n", G_EdictNum(ent), BotCurWeapon(ent));
			ent->client->inv->RemoveAll(true);
			ent->client->inv->SetVarI(1 << WP_KNIFE);
			ent->client->inv->GiveWeapon(WP_KNIFE, 0);
			/* CurrentWeapon is a cached selection: Clear() does not reset
			 * it, so without an explicit switch the body keeps the pistol
			 * pose forever. */
			ent->client->inv->SwitchToWeapon(WP_KNIFE);
		}
	}
	/* 2 enemy */
	EnemyUpdate(b, ent);
	b->retreating = BotRetreats(b, ent);
	/* 3 chat */
	if (b->chat.pending) {
		if (BotP(b).intelligence > 2 && b->enemy)
			b->chat.pending = false;
		else {
			Finalize(b, ent, cmd); /* typing: stands, view kept */
			return;
		}
	}
	if (!b->enemy)
		BotChat_Idle(b, ent);
	/* 4 fight. A weapon lying within 512 units used to win this test, so he ran the pickup
	   and shot across that route instead of at the player. The item is still there afterwards. */
	bool fought = false;
	if (b->enemy && !b->retreating) {
		float ed = Dist(ent->s.origin, b->enemy->s.origin);
		bool prey_above = b->survival_zombie &&
		                  b->enemy->s.origin[2] - ent->s.origin[2] > 40.0f;
		/* meat below: charge straight at it and drop off the ledge */
		bool prey_below = b->survival_zombie &&
		                  ent->s.origin[2] - b->enemy->s.origin[2] > 40.0f;
		/* prey on a ledge: always take the stairs route.  Gating on
		 * BodyBlocked flip-flopped at the wall (blocked -> route, one step
		 * free -> direct chase -> back to the wall). */
		if (prey_below) {
			Fight(b, ent);
			fought = true;
		} else if (prey_above ||
		    (ed > 100.0f && BodyBlocked(ent, YawTo(ent->s.origin, b->enemy->s.origin)))) {
			int n = BotWp_Nearest(b->enemy->s.origin, 512, false, NULL, false);
			/* prey on a platform: the 3D-nearest node parks the zombie under
			 * the ledge; route to a node on the prey's floor instead */
			if (b->survival_zombie && b->enemy->s.origin[2] - ent->s.origin[2] > 40.0f) {
				int wz = 0;
				float bz = 0;
				for (int i = 1; i <= g_wps.count; i++) {
					if (g_wps.wp[i].spawn || fabsf(g_wps.wp[i].origin[2] - b->enemy->s.origin[2]) > 40.0f)
						continue;
					float d = Dist(g_wps.wp[i].origin, b->enemy->s.origin);
					if (d > 640.0f)
						continue;
					if (!wz || d < bz) {
						wz = i;
						bz = d;
					}
				}
				if (wz)
					n = wz;
			}
			if (n && !DestRefused(b, n)) {
				b->dest_wp = n;
				VectorCopy(g_wps.wp[n].origin, b->dest_origin);
			}
		} else {
			Fight(b, ent);
			fought = true;
		}
	}
	/* 5 chase */
	if (!fought && !b->enemy && Chase(b, ent)) {
		Finalize(b, ent, cmd);
		return;
	}
	if (!fought && !b->enemy && b->chase_stage) {
		Finalize(b, ent, cmd);
		return;
	}
	/* 6 item goal (never for wave zombies: the knife is the whole kit) */
	if (!fought && !b->survival_zombie && ItemGoal(b, ent)) {
		Finalize(b, ent, cmd);
		return;
	}
	/* 7 waypoints */
	if (!fought && level.time >= b->door_pause_until) {
		if (FollowWaypoints(b, ent)) {
			Finalize(b, ent, cmd);
			return;
		}
	}
	if (!fought && (!b->enemy || b->retreating) && !b->item && !b->cur_wp && g_wps.roam)
		Roam(b, ent);
	/* 8 */
	Finalize(b, ent, cmd);
}
