// SPDX-License-Identifier: GPL-2.0-or-later
// Zombie Survive: one server-owned preview per buyer. No player/save ABI changes.
#include "gm_internal.h"
#include "../effects/fx.h"

namespace {
// Wire contract with cl_sof: frame is the counter or a placement status;
// skinnum is the laser length + firing flag, or the preview owner's slot.
constexpr int SENTRY_FX = 0x02000000, VALID = 201, BLOCKED = 202, FIRING = 2048;
constexpr int FIRE_KEYS = BUTTON_ATTACK | BUTTON_ALTATTACK;
struct Placement {
	edict_t *ghost;
	int held;
};
Placement placement[257];
bool enabled;
cvar_t *debug;
int lockSound, emptySound, fireSound, loadSound, deploySound;
// Patrol packets carry the stationary mounting yaw in ROLL.
constexpr int PATROL = 4096, BLAST = 8192, BRASS = 16384;
bool patrol, fast, blast, sustained, brass;
int servoSound;
struct Traverse {
	float heading, pitch, yawStep, pitchStep;
	int dwell, ready, nextServo, nextLock, leg, lastShot;
};
Traverse traverse[MAX_EDICTS];

Placement *Controls(edict_t *p)
{
	if (!enabled || GM_Mode() != GM_SURVIVAL || !p || !p->client || p->client->pers.isbot)
		return NULL;
	int n = G_EdictNum(p);
	return n > 0 && n <= game.maxclients && n < 257 ? &placement[n] : NULL;
}

bool Carries(edict_t *p)
{
	return p->inuse && p->health > 0 && !p->client->pers.spectator && !p->client->resp.spectator &&
	       p->client->inv && p->client->inv->ItemCount(IT_TURRET) > 0;
}

void Cue(edict_t *e, int sound, int channel = CHAN_ITEM)
{
	gi.sound(e, channel, sound, 0.85f, ATTN_NORM, 0);
}

void Destroy(edict_t *gun, edict_t *, edict_t *, int, vec3_t)
{
	if (debug->value)
		gi.dprintf("SENTRY destroyed %d\n", G_EdictNum(gun));
	G_FreeEdict(gun);
}

// Degrees per server tick. Ease into a stop; never snap back to the mount.
float Slew(float angle, float goal, float &step, float limit, bool tracking)
{
	float delta = goal - angle;
	// Scale acceleration with speed squared to keep the same braking distance.
	const float accel = fast ? 5.4f : 2.4f;
	if (fast)
		limit *= 1.5f;
	// Leave room to brake on a handoff instead of whipping past the new contact.
	if (sustained && tracking)
		limit = fminf(limit, sqrtf(2 * accel * fabsf(delta) + .25f * accel * accel) - .5f * accel);
	float want = fmaxf(-limit, fminf(limit, delta * (fast ? .9f : .6f)));
	step += fmaxf(-accel, fminf(accel, want - step));
	if (fabsf(delta) < .15f && fabsf(step) < .2f) {
		step = 0;
		return goal;
	}
	return angle + step;
}

bool PatrolAim(edict_t *gun, const vec3_t pivot, edict_t *target, vec3_t aim, trace_t &hit)
{
	const int tick = level.framenum, id = G_EdictNum(gun);
	Traverse &t = traverse[id];
	float *angles = gun->s.angles;
	if (gun->enemy != target) {
		gun->count = 0;
		gun->enemy = target;
		if (target) {
			const bool handoff = sustained && t.lastShot && tick - t.lastShot <= 8;
			t.ready = tick + (handoff ? (fast ? 2 : 3) : (fast ? 4 : 6));
			// Don't restart the two-tone cue on each flicker of visibility in a crowd.
			if (tick >= t.nextLock) {
				Cue(gun, lockSound, CHAN_VOICE);
				t.nextLock = tick + 8;
			}
			if (debug->value)
				gi.dprintf("SENTRY lock %d target %d\n", id, G_EdictNum(target));
		} else {
			// Hold the last visible point briefly, not the hidden target.
			t.dwell = tick + (fast ? 3 : 5);
		}
	}
	if (target) {
		vec3_t goal;
		vectoangles(aim, goal);
		t.heading = gun->ideal_yaw + remainderf(goal[YAW] - gun->ideal_yaw, 360);
		t.pitch = remainderf(goal[PITCH], 360);
	} else if (tick >= t.dwell && fabsf(t.heading - angles[YAW]) < .3f) {
		// Unequal sweeps, a double-take and a glance at the near floor.
		// Offset each mount without consuming the game's random stream.
		static const struct { float yaw, pitch; int pause; } scan[] = {
			{43, -3, 4}, {11, 3, 2}, {23, 1, 3}, {-46, -2, 5},
			{-19, 5, 2}, {36, 0, 3}, {-8, -4, 2}, {-38, 2, 4}
		};
		const auto &look = scan[t.leg++ % 8];
		// Vary the stopping point on later passes, not the aim during a shot.
		t.heading = gun->ideal_yaw + look.yaw + 4 * sinf(t.leg * 1.7f);
		t.pitch = look.pitch + sinf(t.leg * 2.3f);
		int legTicks = (int)(fabsf(t.heading - angles[YAW]) / 3.8f) + 4 + look.pause;
		t.dwell = tick + (fast ? (2 * legTicks + 1) / 3 : legTicks);
		if (tick >= t.nextServo) {
			gi.sound(gun, CHAN_BODY, servoSound, .38f, ATTN_NORM, 0);
			t.nextServo = tick + 10;
		}
	}
	angles[YAW] = Slew(angles[YAW], t.heading, t.yawStep, target ? 8 : 3.8f, target != NULL);
	angles[PITCH] = Slew(angles[PITCH], t.pitch, t.pitchStep, target ? 4 : 1.2f, target != NULL);
	vec3_t ray, end;
	AngleVectors(angles, ray, NULL, NULL);
	const float range = GM_SurvivalSight(768);
	VectorMA(pivot, range, ray, end);
	hit = gi.trace(pivot, NULL, NULL, end, gun, MASK_SHOT);
	gun->s.skinnum = PATROL | (int)(range * hit.fraction);
	bool aligned = target && !hit.startsolid && hit.ent == target && DotProduct(aim, ray) > .999f;
	if (debug->value)
		gi.dprintf("SENTRY aim %d gun %d yaw %.2f pitch %.2f range %d target %d lined %d ready %d\n",
		           tick, id, angles[YAW], angles[PITCH], gun->s.skinnum & 2047,
		           target ? G_EdictNum(target) : 0, (int)aligned, t.ready);
	if (!aligned || tick < t.ready)
		return false;
	VectorCopy(ray, aim);
	if (!sustained && ++gun->count == 4) {
		gun->count = 0;
		t.ready = tick + 5;
	}
	return true;
}

void Track(edict_t *gun)
{
	// SPEC-600 Ingram: one note per 100 ms within a burst.
	gun->nextthink = (level.framenum + 1) * FRAMETIME;
	vec3_t pivot, forward, aim;
	VectorCopy(gun->s.origin, pivot);
	pivot[2] += 32;
	vec3_t home = {0, gun->ideal_yaw, 0};
	if (!patrol)
		VectorCopy(home, gun->s.angles);
	AngleVectors(home, forward, NULL, NULL);
	gun->s.skinnum = patrol ? PATROL : 0;
	if (!gun->s.frame) {
		gun->count = 0;
		gun->enemy = NULL;
		return;
	}
	float nearest = GM_SurvivalSight(patrol ? 768 : 1024);
	edict_t *target = NULL;
	trace_t hit = {};
	vec3_t sight;
	if (patrol)
		AngleVectors(gun->s.angles, sight, NULL, NULL);
	// Keep the current contact while visible. Newcomers must cross the scanner.
	for (int i = patrol && gun->enemy ? 0 : 1; i < globals.num_edicts; ++i) {
		edict_t *z = i ? &g_edicts[i] : gun->enemy;
		if (!z->inuse || !(z->spawnflags & SF_SURVIVAL_ZOMBIE) || z->health <= 0 || !z->takedamage)
			continue;
		vec3_t point, dir;
		VectorCopy(z->s.origin, point);
		point[2] += 6;
		VectorSubtract(point, pivot, dir);
		float dist = VectorNormalize(dir);
		if (dist >= nearest || DotProduct(dir, forward) < 0.5f)
			continue;
		if (patrol && i && (gun->enemy == z || DotProduct(dir, sight) < (sustained ? .76f : .82f)))
			continue;
		// Trace from inside the mount: no shooting through cover or teammates.
		trace_t tr = gi.trace(pivot, NULL, NULL, point, gun, MASK_SHOT);
		if (tr.startsolid || tr.ent != z)
			continue;
		nearest = dist;
		target = z;
		hit = tr;
		VectorCopy(dir, aim);
		if (!i)
			break;
	}
	if (patrol) {
		if (!PatrolAim(gun, pivot, target, aim, hit))
			return;
	} else if (!target) {
		gun->count = 0;
		vec3_t end;
		VectorMA(pivot, nearest, forward, end);
		gun->s.skinnum = (int)(nearest * gi.trace(pivot, NULL, NULL, end, gun, MASK_SHOT).fraction);
		gun->enemy = NULL;
		return;
	} else {
		if (target != gun->enemy) {
			Cue(gun, lockSound, CHAN_VOICE);
			if (debug->value)
				gi.dprintf("SENTRY lock %d target %d\n", G_EdictNum(gun), G_EdictNum(target));
		}
		gun->enemy = target;
		vectoangles(aim, gun->s.angles);
		gun->s.skinnum = (int)(nearest * hit.fraction);
	}
	if (!patrol || sustained) {
		// Held WP_MPISTOL: skip fire notes at ticks 8, 16, 24, ...
		if (gun->count == 8) {
			gun->count = 1;
			return;
		}
		++gun->count;
	}
	if (sustained)
		traverse[G_EdictNum(gun)].lastShot = level.framenum;
	gun->s.skinnum |= FIRING | (blast ? BLAST : 0) | (brass ? BRASS : 0);
	--gun->s.frame;
	// Let the short reflection of the previous shot decay across the next note.
	Cue(gun, fireSound, blast ? CHAN_AUTO : CHAN_WEAPON);
	if (!gun->s.frame)
		Cue(gun, emptySound);
	int before = target->health;
	T_Damage(target, gun, gun, aim, hit.endpos, pivot, patrol ? 20 : 40, 2, DAMAGE_BULLET, MOD_MPISTOL);
	if (patrol && target->health < before) {
		fx::Debris(hit.endpos, aim, 1, 4, 32, 0, 0, 0, 35);
		fx::BloodSplat(hit.endpos, aim, target);
	}
	if (debug->value)
		gi.dprintf("SENTRY shot tick %d ent %d target %d ammo %d hp %d->%d\n", level.framenum,
		           G_EdictNum(gun), G_EdictNum(target), gun->s.frame, before, target->health);
}

bool Site(edict_t *p, edict_t *g)
{
	vec3_t start, end, forward, yaw = {0, p->client->v_angle[YAW], 0};
	AngleVectors(yaw, forward, NULL, NULL);
	VectorCopy(p->s.origin, start);
	start[2] += 4;
	VectorMA(start, 64, forward, end);
	g->s.angles[YAW] = yaw[YAW] + g->ideal_yaw;
	trace_t reach = gi.trace(start, NULL, NULL, end, p, MASK_PLAYERSOLID);
	VectorCopy(reach.endpos, g->s.origin);
	g->s.origin[2] -= 28;
	if (reach.fraction < 1 || reach.startsolid)
		return false;
	VectorCopy(end, start);
	end[2] -= 56;
	trace_t floor = gi.trace(start, g->mins, g->maxs, end, p, MASK_PLAYERSOLID);
	if (floor.startsolid || floor.allsolid || floor.fraction >= 1 || floor.ent != world || floor.plane.normal[2] < 0.98f)
		return false;
	VectorCopy(floor.endpos, g->s.origin);
	// A single corner on a sill is not a foundation.
	for (int i = 0; i < 4; ++i) {
		VectorCopy(g->s.origin, start);
		start[0] += (i & 1) ? 12 : -12;
		start[1] += (i & 2) ? 12 : -12;
		start[2] += 2;
		VectorCopy(start, end);
		end[2] -= 5;
		trace_t foot = gi.trace(start, NULL, NULL, end, p, MASK_SOLID);
		if (foot.startsolid || foot.fraction >= 1 || foot.ent != world)
			return false;
	}
	return true;
}

void Preview(edict_t *g)
{
	if (g->style) {
		FortPreview(g, false);
		return;
	}
	if (!Carries(g->activator)) {
		SentryCancel(g->activator);
		return;
	}
	g->s.frame = Site(g->activator, g) ? VALID : BLOCKED;
	g->nextthink = (level.framenum + 1) * FRAMETIME;
	gi.linkentity(g);
}
} // namespace

void SentryLevelSetup()
{
	memset(placement, 0, sizeof placement);
	enabled = gi.cvar("om_survival_sentry", "0", 0)->value != 0;
	if (!enabled)
		return;
	debug = gi.cvar("om_sentry_debug", "0", 0);
	patrol = gi.cvar("om_sentry_patrol", "0", 0)->value != 0;
	fast = patrol && gi.cvar("om_sentry_fast", "0", 0)->value != 0;
	blast = patrol && gi.cvar("om_sentry_blast", "0", 0)->value != 0;
	sustained = patrol && gi.cvar("om_sentry_auto", "0", 0)->value != 0;
	brass = patrol && gi.cvar("om_sentry_brass", "0", 0)->value != 0;
	lockSound = gi.soundindex(patrol ? "sentry/mk2_lock.wav" : "sentry/lock.wav");
	emptySound = gi.soundindex(patrol ? "sentry/mk2_empty.wav" : "sentry/empty.wav");
	loadSound = gi.soundindex(patrol ? "sentry/mk2_load.wav" : "sentry/load.wav");
	deploySound = gi.soundindex(patrol ? "sentry/mk2_deploy.wav" : "sentry/deploy.wav");
	fireSound = gi.soundindex(blast ? "sentry/heavy.wav" : patrol ? "sentry/mk2_fire.wav" : "sentry/fire.wav");
	if (patrol)
		servoSound = gi.soundindex("sentry/mk2_servo.wav");
}

bool SentryCancel(edict_t *p, bool disconnect)
{
	Placement *state = Controls(p);
	if (!state)
		return false;
	if (disconnect) {
		state->held = 0;
		for (int i = game.maxclients + 1; i < globals.num_edicts; ++i) {
			edict_t *g = &g_edicts[i];
			if (g->inuse && g->think == Track && g->activator == p) {
				if (GM_Progression()) g->activator = NULL; // team gun, no credit to a reused slot
				else G_FreeEdict(g);
			}
		}
	}
	if (!state->ghost)
		return false;
	int kind = state->ghost->style;
	if (kind) {
		if (!disconnect) gi.centerprintf(p, "%s", "");
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("FORT cancel %s kits %d\n", kind == FORT_WIRE ? "wire" : "bags", FortKits(p, kind));
	}
	G_FreeEdict(state->ghost);
	state->ghost = NULL;
	if (debug->value)
		gi.dprintf("SENTRY cancel owner %d\n", G_EdictNum(p));
	return true;
}

void GM_FortCycle(edict_t *p)
{
	if (!FortInventory()) return;
	Placement *state = Controls(p);
	if (state && state->ghost && state->ghost->style) SentryCancel(p);
}

bool FortBegin(edict_t *p, int kind)
{
	Placement *state = Controls(p);
	if (!state) return false;
	bool cancel = state->ghost && state->ghost->style == kind;
	SentryCancel(p);
	if (cancel) return true;
	if (!FortKits(p, kind)) {
		gi.centerprintf(p, "BUY A KIT IN PROTECTION");
		return true;
	}
	GM_FighterTool(p, false);
	edict_t *g = state->ghost = G_Spawn();
	g->classname = (char *)"om_fort_preview";
	g->style = kind;
	g->activator = p;
	g->s.skinnum = G_EdictNum(p);
	g->think = Preview;
	state->held = p->client->buttons & FIRE_KEYS;
	Preview(g);
	return true;
}

bool SentryToggle(edict_t *p)
{
	Placement *state = Controls(p);
	if (!state)
		return false;
	if (!Carries(p) || SentryCancel(p))
		return true;
	edict_t *g = state->ghost = G_Spawn();
	g->classname = (char *)"om_sentry";
	g->activator = p; // not owner: traces must collide with the buyer too
	g->s.modelindex = 1;
	g->s.renderfx = SENTRY_FX;
	g->s.skinnum = G_EdictNum(p);
	VectorSet(g->mins, -14, -14, 0);
	VectorSet(g->maxs, 14, 14, 40);
	g->think = Preview;
	state->held = p->client->buttons & FIRE_KEYS;
	Preview(g);
	gi.centerprintf(p, "SENTRY: FIRE = PLACE / ALT = ROTATE / ITEM = CANCEL");
	if (debug->value)
		gi.dprintf("SENTRY preview %d at %s yaw %.0f status %d\n", G_EdictNum(g), vtos(g->s.origin), g->s.angles[YAW], g->s.frame);
	return true;
}

void SentryInput(edict_t *p, usercmd_t *cmd)
{
	Placement *state = Controls(p);
	if (!state || (!state->ghost && !state->held))
		return;
	int keys = cmd->buttons & FIRE_KEYS;
	int press = keys & ~state->held;
	// Swallow a held click through release, even after commit/cancel.
	state->held = state->ghost ? keys : (state->held & keys);
	cmd->buttons &= ~(state->ghost ? FIRE_KEYS : state->held);
	cmd->firetime = cmd->altfiretime = p->client->firetime = p->client->altfiretime = 0;
	p->client->latched_buttons &= ~FIRE_KEYS;
	edict_t *g = state->ghost;
	if (g && g->style) {
		if (press & BUTTON_ALTATTACK) {
			g->ideal_yaw = anglemod(g->ideal_yaw + 45);
			if (gix.cvar_value("om_botdebug") >= 4) gi.dprintf("FORT rotate %.0f\n", g->ideal_yaw);
			Preview(g);
		} else if ((press & BUTTON_ATTACK) && FortPreview(g, true)) {
			state->ghost = NULL;
			Cue(p, deploySound);
		}
		return;
	}
	if (!g || !press || !Carries(p))
		return;
	if (press & BUTTON_ALTATTACK) {
		g->ideal_yaw = anglemod(g->ideal_yaw + 45);
		Preview(g);
		if (debug->value)
			gi.dprintf("SENTRY rotate yaw %.0f\n", g->s.angles[YAW]);
		return;
	}
	Preview(g);
	if (g->s.frame != VALID) {
		if (debug->value)
			gi.dprintf("SENTRY blocked owner %d\n", G_EdictNum(p));
		gi.centerprintf(p, "NO ROOM FOR THE SENTRY");
		return;
	}
	state->ghost = NULL;
	g->ideal_yaw = g->s.angles[YAW];
	g->s.skinnum = g->s.frame = 0;
	if (patrol) {
		Traverse &t = traverse[G_EdictNum(g)];
		t = {};
		t.leg = G_EdictNum(g) % 8;
		t.heading = g->s.angles[ROLL] = g->ideal_yaw;
		g->s.skinnum = PATROL;
	}
	g->solid = SOLID_BBOX;
	g->takedamage = DAMAGE_YES;
	g->health = 100;
	g->die = Destroy;
	g->think = Track;
	gi.linkentity(g);
	PlayerInventory *inv = p->client->inv;
	int kits = inv->ItemCount(IT_TURRET);
	if (kits > 1 && FighterEngineer(p))
		inv->AddItems(IT_TURRET, -1, -1);
	else
		inv->RemoveItemType(IT_TURRET);
	if (debug->value && GM_Progression())
		gi.dprintf("FIGHTER kits %d -> %d\n", kits, inv->ItemCount(IT_TURRET));
	PModel_ThrowUsed(p);
	Cue(g, deploySound);
	gi.centerprintf(p, "SENTRY EMPTY: USE TO LOAD 9MM");
	if (debug->value)
		gi.dprintf("SENTRY placed %d at %s yaw %.0f ammo 0\n", G_EdictNum(g), vtos(g->s.origin), g->ideal_yaw);
}

bool SentryReload(edict_t *p, edict_t *target)
{
	if (!Controls(p))
		return false;
	edict_t *best = NULL;
	float nearest = 96;
	for (int i = game.maxclients + 1; i < globals.num_edicts; ++i) {
		edict_t *g = &g_edicts[i];
		if ((target && target != g) || !g->inuse || g->think != Track || g->s.frame >= 200)
			continue;
		vec3_t at, delta;
		VectorCopy(g->s.origin, at);
		at[2] += 24;
		VectorSubtract(at, p->s.origin, delta);
		float d = VectorLength(delta);
		if (d < nearest && (target || gi.trace(p->s.origin, NULL, NULL, at, p, MASK_SHOT).ent == g)) {
			nearest = d;
			best = g;
		}
	}
	if (!best)
		return false;
	int amount = 0;
	while (amount < 50 && best->s.frame < 200 && p->client->inv->TakeAmmo(AM_9MM, 1)) {
		++amount;
		++best->s.frame;
	}
	if (amount) {
		Cue(best, loadSound);
		gi.centerprintf(p, "SENTRY +%d 9MM (%03d/200)", amount, best->s.frame);
	} else
		gi.centerprintf(p, "SENTRY: NEED 9MM");
	if (debug->value)
		gi.dprintf("SENTRY load %d ent %d ammo %d\n", amount, G_EdictNum(best), best->s.frame);
	return true;
}
