// SPDX-License-Identifier: GPL-2.0-or-later
// OpenMerc game module - the server half of the player weapons: attack table, aiming, hitscan
// bullets, shotgun, knife, projectiles (slug, rockets, grenades, fireball, thrown knife), beams (MPG,
// flame stream) and equipment (grenade, C4, claymore, flash pack, medkit, goggles), explosion helpers.
// Character-only attacks (20-30) exist in the table for precaching; their AI callers belong to G2.
// Implements: SPEC-782

#include "g_local.h"
#include "modes/g_modes.h"
#include "bots/bot_api.h" /* G5 */
#include "ai/ai_hooks.h" /* G2 */
#include "damage/damage_api.h" /* G3: thrown-knife marker and deflection */
#include "effects/fx.h" /* G7: fx::g_fire_attack (turrets, environ_invisible_attack) */

int SP_Id(const char *package, const char *entry);

struct attack_t {
	const char *P, *D, *S;
	int dmg, imp, flags;
	float alertP, alertC;
	int mod;
	float gA, gB;
	int range;
	const char *tracer;
	int T;
};

// SPEC-782 table 3 (muzzle effects relative to weapons/)
static const attack_t attacks[31] = {
	{NULL, NULL, NULL, 0, 3, 0, 0, 0, 0, 0, 0, 0, NULL, 0},
	{NULL, "othermz/knife", "othermz/knife", 22, 3, 0x1000000, 0, 0, 0, 0, 0.25f, 30, NULL, 0},
	{NULL, NULL, NULL, 30, 2, 0x1000000, 0, 0, 0, 0, 0, 0, NULL, 0},
	{"playermz/pistol1", "othermz/pistol1_p", "othermz/pistol1", 45, 2, 0, 0.03f, 0.03f, 3, 0, 0, 512, "world/tracer_s", 0},
	{"playermz/pistol2", "othermz/pistol2_p", "othermz/pistol2", 120, 5, 0x20000, 0.08f, 0.08f, 4, 0.5f, 0, 800, "world/tracer_l", 1},
	{"playermz/machinepistol", "othermz/machinepistol", "othermz/machinepistol", 40, 2, 0x1010000, 0, 0, 5, 0, 0.5f, 512, "world/tracer_s", 0},
	{"playermz/assaultrifle", "othermz/assaultrifle_p", "othermz/assaultrifle", 45, 4, 0x10000, 0.03f, 0.03f, 6, 0, 0, 512, "world/tracer", 0},
	{"playermz/sniper", "othermz/sniper", "othermz/sniperenemy", 80, 6, 0x1080000, 0, 0, 7, 0.5f, 0, 1600, "world/tracer_n", 0},
	{NULL, NULL, NULL, 30, 3, 0, 0, 0, 0, 0, 0, 512, "world/tracer_n", 0},
	{"playermz/autoshot", "othermz/autoshot_p", "othermz/autoshot", 80, 3, 0x28000, 0.04f, 0.04f, 8, 0, 0, 512, NULL, 0},
	{"playermz/autoalt", "othermz/autoalt_p", "othermz/autoalt", 200, 3, 0x80, 0.02f, 0.02f, 37, 0, 0, 256, NULL, 0},
	{"playermz/shotgun", "othermz/shotgun_p", "othermz/shotgun", 40, 1, 0x20000, 0.2f, 0.2f, 9, 0, 0.5f, 128, NULL, 0},
	{"playermz/machinegun", "othermz/machinegun_p", "othermz/machinegun", 100, 7, 0x20000, 0.08f, 0.04f, 10, 0.25f, 0, 1024, "world/tracer_l", 1},
	{"playermz/phos", "othermz/phos_p", "othermz/phos", 30, 3, 0, 0.01f, 0.01f, 0, 0, 0, 512, NULL, 0},
	{"playermz/rocket", "othermz/rocket_p", "othermz/rocket", 30, 5, 0, 0.2f, 0.2f, 0, 0, 0, 512, NULL, 0},
	{"playermz/rocket_alt", "othermz/rocket_alt_p", "othermz/rocket_alt", 15, 5, 0, 0.1f, 0.1f, 0, 0, 0, 512, NULL, 0},
	{"playermz/mpgbeam1", NULL, NULL, 10, 3, 0, 0, 0, 14, 1, 0, 512, NULL, 0},
	{"playermz/mpg", "othermz/mpg", "othermz/mpgenemy", 200, 3, 0, 0, 0, 14, 1, 0, 512, NULL, 0},
	{"playermz/flamegun", NULL, NULL, 15, 3, 0, 0, 0, 0, 0, 0, 512, NULL, 0},
	{"playermz/flamerelease", "othermz/flamerelease", "othermz/flamerelease", 30, 3, 0, 0.3f, 0.3f, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0.03f, 0.03f, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 10, 3, 0, 0.1f, 0.1f, 0, 0, 0, 512, "world/tracer_l", 0},
	{NULL, NULL, NULL, 30, 3, 0, 0.05f, 0.05f, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0.1f, 0.1f, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0, 0, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0, 0, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0, 0, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 30, 3, 0, 0, 0, 0, 0, 0, 512, NULL, 0},
	{NULL, NULL, NULL, 180, 15, 0x20000, 0.1f, 0.1f, 0, 0, 0, 512, "world/tracer_l", 0},
	{NULL, "othermz/gb_dekmz", "othermz/gb_dekmz", 300, 3, 0, 0.02f, 0.02f, 0, 0, 0, 512, "world/tracer_l", 1},
	{NULL, NULL, NULL, 30, 2, 0, 0, 0, 0, 0, 0, 0, NULL, 0},
};

#define SHOT_MASK 0x06000081
#define PROJ_MASK 0x06000083

static int fxi(const char *name) { return name ? gi.effectindex(va("weapons/%s", name)) : 0; }

/* Machine pistol, assault rifle, machine gun. Each shot gets its own tracer.
   Pistol, sniper and the other beams stay on the stretched effect. */
static bool FullAutoTracer(int a) { return a == 5 || a == 6 || a == 12; }

static void SendAutoTracer(const vec3_t start, const vec3_t impact)
{
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(65);
	gi.WritePosition(start);
	gi.WritePosition(impact);
	gi.multicast(start, MULTICAST_PVS);
}
static int fxn(const char *name) { return gi.effectindex(name); }
static bool DM() { return deathmatch->value != 0; }
static bool RealisticDamage() { return ((int)dmflags->value & 16) || deathmatch->value == 5; }

static int AttackDamage(int a)
{
	/* out-of-range ids used to read past the table (the fire path's own
	 * bound allowed 33 while the table has 31) */
	if (a < 0 || a > 30) {
		static int warned;
		if (!warned) {
			warned = 1;
			gi.dprintf("attacks: id %d out of range\n", a);
		}
		a = 0;
	}
	if ((a == 7 || a == 8) && RealisticDamage())
		return 110;
	return attacks[a].dmg;
}
static int AttackFlags(int a)
{
	if (a < 0 || a > 30) {
		static int warned;
		if (!warned) {
			warned = 1;
			gi.dprintf("attacks: id %d out of range\n", a);
		}
		a = 0;
	}
	int f = attacks[a].flags;
	if ((a == 4 || a == 7 || a == 8) && RealisticDamage())
		f |= 0x2;
	return f;
}
static int AttackRange(int a)
{
	if (a < 0 || a > 30) {
		static int warned;
		if (!warned) {
			warned = 1;
			gi.dprintf("attacks: id %d out of range\n", a);
		}
		a = 0;
	}
	if ((a == 7 || a == 8) && DM())
		return 4800;
	return attacks[a].range;
}

//======================================================================
// precache (SPEC-782 12)

void WeaponsLevelPrecache(void)
{
	// per item type: flash pack, C4, goggles, claymore, grenade
	gi.soundindex("Weapons/gren/bounce.wav");
	gi.soundindex("Weapons/C4/c4attch.wav");
	gi.soundindex("Weapons/C4/Beep.wav");
	gi.soundindex("Weapons/Goggles/on.wav");
	gi.soundindex("Weapons/Goggles/off.wav");
	gi.effectindex("weapons/world/claymore");
	gi.soundindex("Weapons/Claymore/Beep.wav");
	gi.effectindex("weapons/world/grenadeexplode");

	static const char *models[] = {"flashpak", "C4", "claymore", "grenade", "shell"};
	for (const char *m : models)
		GhoulModelObject("Items/Projectiles", m, NULL, false);
	GhoulModelObject("Items/Pick-ups/Armor", "armor", NULL, false);

	static const char *fx[] = {"environ/onfireburst",       "environ/quickfireburst",       "spark",
	                           "environ/wallspark",         "land",                         "gotshot",
	                           "exphit",                    "lighthit",                     "weapons/world/airexplode",
	                           "weapons/world/grenadeexplode", "weapons/world/c4explode"};
	for (const char *f : fx)
		gi.effectindex(f);
	static const char *snd[] = {"weapons/fx/tink/gen1.wav",    "weapons/fx/tink/gen2.wav",   "weapons/fx/tink/metal1.wav",
	                            "weapons/fx/tink/metal2.wav",  "weapons/fx/tink/metal3.wav", "weapons/fx/tink/shot1.wav",
	                            "weapons/fx/tink/shot2.wav",   "weapons/fx/tink/shot3.wav",  "weapons/fx/tink/hvy1.wav",
	                            "weapons/fx/tink/hvy2.wav",    "weapons/fx/tink/hvy3.wav",   "weapons/fx/crack/crack1.wav",
	                            "weapons/fx/crack/crack2.wav", "weapons/fx/crack/crack3.wav", "Weapons/gren/throw.wav",
	                            "Weapons/FX/FlyBy/FlyBy1.wav", "Weapons/FX/FlyBy/FlyBy2.wav", "Weapons/FX/FlyBy/FlyBy3.wav",
	                            "Weapons/FX/FlyBy/FlyBy4.wav", "Weapons/FX/Rics/ric1.wav",   "Weapons/FX/Rics/ric2.wav",
	                            "Weapons/FX/Rics/ric3.wav",    "Weapons/FX/Rics/ric4.wav",   "Weapons/FX/Rics/ric5.wav",
	                            "Weapons/FX/Rics/ric6.wav",    "dm/armorpu.wav",             "dm/healthpu.wav",
	                            "weapons/gpistol/cock.wav",    "misc/talk.wav",              "misc/type.wav",
	                            "weapons/FlshGren/FlshExp.wav", "impact/gore/impact1.wav",   "impact/gore/impact2.wav",
	                            "impact/gore/impact3.wav",     "impact/player/hit1.wav",     "impact/player/hit2.wav",
	                            "impact/player/hit3.wav",      "impact/player/hit4.wav",     "impact/player/armor.wav",
	                            "player/jump.wav",             "misc/padd/warning.wav",      "misc/padd/warning2.wav",
	                            "misc/padd/max.wav",           "weapons/knife/throwloop.wav"};
	for (const char *s : snd)
		gi.soundindex(s);
}

void WeaponPrecacheAttack(int a)
{
	if (a <= 0 || a > 30)
		return;
	const attack_t &at = attacks[a];
	fxi(at.P);
	fxi(DM() ? at.D : at.S);
	fxi(at.tracer);
	switch (a) {
	case 1:
		gi.soundindex("weapons/knife/swing2.wav");
		gi.soundindex("weapons/knife/swing3.wav");
		break;
	case 2:
	case 30:
		gi.soundindex("weapons/knife/throwloop.wav");
		gi.soundindex("weapons/knife/impact.wav");
		GhoulModelObject("Enemy/Bolt", a == 2 ? "w_knife" : "w_throw_star", NULL, false);
		if (a == 30)
			fxn("weapons/world/startrail");
		break;
	case 7:
		gi.soundindex("weapons/sniper/zoom.wav");
		fxn("weapons/playermz/sniper_alt");
		break;
	case 9:
		fxn("weapons/world/slugthrow");
		fxn("weapons/world/enemyslug");
		fxn("weapons/world/slughit");
		fxn("weapons/world/slugexplode");
		break;
	case 10:
		GhoulModelObject("Items/Projectiles", "grenade", NULL, false);
		fxn("weapons/world/sluggren");
		fxn("weapons/world/conctrail");
		gi.soundindex("Ambient/Gen/Electric/spark2.wav");
		break;
	case 11:
		gi.soundindex("weapons/shotgun/fire.wav");
		fxn("gore/shotgun");
		break;
	case 13:
		GhoulModelObject("Items/Projectiles", "grenade", NULL, false);
		fxn("weapons/world/phostrail");
		gi.soundindex("weapons/mgun/explode.wav");
		gi.soundindex("Weapons/gren/bounce.wav");
		fxn("weapons/world/phosexplode");
		fxn("weapons/world/phosburn");
		break;
	case 15:
		fxn("weapons/world/rocketexplode_alt");
		fxn("weapons/world/rocketsplit");
		fxn("weapons/world/rockettrail_alt1");
		fxn("weapons/world/rockettrail_alt2");
		// fall through
	case 14:
		GhoulModelObject("Weapon/Projectiles/Rocket", "Rocket", NULL, false);
		fxn("weapons/world/rocketexplode");
		fxn("weapons/world/rockettrail2");
		fxn("weapons/world/rockettrail_p");
		gi.soundindex("Weapons/Rocket/FlyLP.wav");
		break;
	case 16:
		fxn("weapons/world/mpgzap");
		fxn("weapons/othermz/mpgbeam1");
		fxn("weapons/othermz/mpgbeam2");
		fxn("environ/onfireburst");
		fxn("environ/quickfireburst");
		break;
	case 17:
	case 29:
		if (a == 29) {
			fxn("weapons/world/gb_dek2");
			fxn("weapons/othermz/gb_dekmz");
			gi.soundindex("Enemy/Dekker/Fire.wav");
		} else {
			fxn("weapons/world/mpgburst");
			fxn("weapons/othermz/mpgcharge");
			fxn("weapons/othermz/mpgcharge2");
		}
		fxn("environ/pulsecook");
		fxn("gore/mpgsplatter");
		gi.soundindex("Weapons/MPG/Expand.wav");
		gi.soundindex("Weapons/MPG/Burst.wav");
		for (int i = 1; i <= 4; i++)
			gi.soundindex(va("Weapons/MPG/alt%d.wav", i));
		gi.soundindex("Weapons/MPG/charge.wav");
		break;
	case 18:
		fxn("weapons/world/fthrower");
		fxn("weapons/world/flamehit");
		fxn("weapons/world/flamehitwall");
		fxn("environ/onfireburst");
		fxn("environ/quickfireburst");
		fxn("weapons/othermz/flamecharge");
		break;
	case 19:
		fxn("weapons/world/fballtrail");
		fxn("weapons/playermz/flamebuildup");
		fxn("weapons/playermz/fthrowidle");
		fxn("weapons/world/fballimpact");
		break;
	case 22:
		GhoulModelObject("Items/Projectiles", "grenade", NULL, false);
		break;
	}
}

//======================================================================
// shared explosion rules (SPEC-782 10)

void WhiteOut(const vec3_t point, float R, float cap, float fade)
{
	om_ai::FlashMute(point, R); /* G2: flash blinding of characters (SPEC-701 4) */
	for (int i = 1; i <= game.maxclients; i++) {
		edict_t *p = &g_edicts[i];
		if (!p->inuse || !p->client) // dead players too: a rocket that kills its shooter still blinds him (oracle)
			continue;
		vec3_t eye, d, fwd;
		VectorCopy(p->s.origin, eye);
		eye[2] += p->viewheight;
		VectorSubtract(point, eye, d);
		float dist = VectorNormalize(d);
		if (dist > R)
			continue;
		trace_t tr = gi.trace(point, NULL, NULL, eye, NULL, SHOT_MASK);
		if (tr.fraction < 0.99f)
			continue;
		AngleVectors(p->client->v_angle, fwd, NULL, NULL);
		float q = DotProduct(fwd, d);
		if (q <= 0)
			continue;
		float amount = R * 0.03f / (dist < 1 ? 1 : dist) * q;
		float C = cap, Fd = fade;
		if (p->client->goggles) {
			amount = amount < 0.4f ? amount + 0.4f : amount * 2;
			Fd *= 0.5f;
			C = C + (1 - C) * 0.5f;
		}
		gclient_t *c = p->client;
		c->flash_alpha += amount;
		if (c->flash_alpha > C)
			c->flash_alpha = C;
		if (c->flash_fade == 0 || c->flash_fade > Fd)
			c->flash_fade = Fd;
	}
}

static void Recoil(edict_t *ent, const vec3_t dir, float k, float pitchScale = 1.f)
{
	gclient_t *c = ent->client;
	if (!c)
		return;
	// Handheld rockets: scale only the view angle, not the duration or physical push.
	c->kick_pitch -= k * pitchScale;
	if (c->kick_pitch < -20 * pitchScale)
		c->kick_pitch = -20 * pitchScale;
	float e = c->kick_endtime + k / 30;
	if (e < level.time + k / 30)
		e = level.time + k / 30;
	c->kick_endtime = e;
	if (ent->movetype == MOVETYPE_NONE || ent->movetype == MOVETYPE_PUSH || ent->movetype == MOVETYPE_STOP ||
	    ent->movetype == MOVETYPE_NOCLIP || (ent->flags & FL_NO_KNOCKBACK))
		return;
	vec3_t v;
	VectorSet(v, -dir[0], -dir[1], -dir[2] * 0.25f);
	VectorNormalize(v);
	float m = ent->mass < 50 ? 50.0f : (float)ent->mass;
	VectorMA(ent->velocity, 12 * k * 250 / m, v, ent->velocity);
}

void SetOnFire(edict_t *targ, edict_t *attacker)
{
	if (game.lock_deaths || !targ->takedamage || (targ->flags & FL_GODMODE))
		return;
	if (targ->classname && (!strcmp(targ->classname, "m_x_mskinboss") || !strcmp(targ->classname, "m_x_mraiderboss1") ||
	                        !strcmp(targ->classname, "m_x_mraiderboss2")) &&
	    targ->count != 100)
		return;
	targ->burn_attacker = attacker;
	if (targ->health < 1 && targ->burn_time <= level.time + 2) {
		FX_EffectEnt(fxn("environ/onfireburst"), targ, MULTICAST_PVS);
		targ->burn_time = level.time + 4;
	} else
		FX_EffectEnt(fxn("environ/quickfireburst"), targ, MULTICAST_PVS);
}

static bool CinematicRemove(edict_t *ent)
{
	if (game.cinematic) {
		G_FreeEdict(ent);
		return true;
	}
	return false;
}

static bool SkyHit(edict_t *ent, csurface_t *surf)
{
	if (surf && (surf->flags & 4)) {
		G_FreeEdict(ent);
		return true;
	}
	return false;
}

static void GlassHit(edict_t *ent, edict_t *other, csurface_t *surf)
{
	int mat = surf ? ((unsigned)surf->flags >> 24) : 0;
	if ((mat == 37 || mat == 38 || (other && (other->material == 7))) && other && other->takedamage)
		T_Damage(other, ent, ent->owner, ent->velocity, ent->s.origin, vec3_origin, 1000, 1, 0x8200, MOD_ROCKET);
}

//======================================================================
// bullets (SPEC-782 3)

static edict_t *g_shotowner;
static vec3_t g_shotstart, g_shotdir;
static int g_shotmesh; /* 1 when the accepted body hit the posed mesh */
static int g_locatedEnt = -1; /* body whose mesh this bullet filled, else -1 */
void G3_ResetHint(void);
void G3FX_BloodSplat(const vec3_t point, const vec3_t dir, edict_t *ignore);

/* A spread hit reuses the last zone of any body. After one arm is off that chain
   stays on the severed limb and a shotgun on the corpse never reaches a leg.
   A corpse the centre bullet did not just locate starts from the lying estimate. */
static void CorpseFreshSpread(edict_t *targ)
{
	if (!targ || targ->solid != SOLID_CORPSE)
		return;
	if (g_locatedEnt >= 0 && targ == &g_edicts[g_locatedEnt])
		return;
	G3_ResetHint();
}

static int ShotFilter(trace_t *tr)
{
	edict_t *e = tr->ent;
	if (!e || e == world)
		return 1;
	/* the gun and lean volumes sit in front of the body. A bullet that stops on one
	   never reaches the player, so the shot vanishes. */
	if (e->svflags & SVF_PLAYERPROXY)
		return 0;
	if (e->ghoulInst) {
		float dist;
		vec3_t pt;
		if (!GhoulRayHit(e, g_shotstart, g_shotdir, 1e9f, &dist, pt)) {
			/* the mesh ray misses a shot that already hit the body box. A player still counts
			   at any range: the aim pose has a gap on the crosshair. A monster only counts up close. */
			bool close = false;
			if (e->client || (e->svflags & SVF_MONSTER)) {
				bool inside = true;
				for (int i = 0; i < 3; i++)
					if (g_shotstart[i] < e->absmin[i] - 8 || g_shotstart[i] > e->absmax[i] + 8)
						inside = false;
				vec3_t gap;
				VectorSubtract(tr->endpos, g_shotstart, gap);
				/* 48 was inside the body. Two bots stand and shoot at about 100, and the posed
				   mesh still has a gap the crosshair is on. */
				close = inside || VectorLength(gap) < 128.0f;
			}
			if (gi.cvar("om_shotdebug", "0", 0)->value)
				gi.dprintf("OMGHOUL miss %s start %s dir %s close %d\n", e->classname ? e->classname : "?",
				           vtos(g_shotstart), vtos(g_shotdir), close ? 1 : 0);
			g_shotmesh = 0;
			/* a player box hit stands. A monster still drops a far gap beside a limb. */
			if (!e->client && !close)
				return 0;
		} else {
			g_shotmesh = 1;
			VectorCopy(pt, tr->endpos);
		}
		return 1;
	}
	if (tr->contents & CONTENTS_WINDOW)
		return 0;
	return 1;
}

static bool g_attack_nodamage; // environ_invisible_attack spawnflag 2: effects only (SPEC-782 11)

namespace om_ai { /* G2 (ai_api.h): the single-player sight client and the team rule */
edict_t *SightClient(void);
bool SameTeam(edict_t *a, edict_t *b);
}

static float DistToSegment(const vec3_t p, const vec3_t a, const vec3_t b)
{
	vec3_t ab, ap, c;
	VectorSubtract(b, a, ab);
	VectorSubtract(p, a, ap);
	float l2 = DotProduct(ab, ab), t = l2 > 0 ? DotProduct(ap, ab) / l2 : 0;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	VectorMA(a, t, ab, c);
	VectorSubtract(p, c, c);
	return VectorLength(c);
}

// the target of the character attack being run (G3's fireAttack passes it)
static edict_t *g_attack_target;

// SPEC-782 3 step 6, single player: what the player hears of a character's shot. The fly-by is temp entity 9 to the
// player (distance and direction from the eye to the nearest point of the shot), the crack one of
// `weapons/fx/crack/crack1..3.wav` on the player, the ricochet temp entity 54 at the impact point. G18's reading of
// the distance/direction values (the spec gives the rule, not the encoding).
static void CharacterShotFeedback(const vec3_t start, const vec3_t end)
{
	edict_t *sc = om_ai::SightClient();
	if (!sc || !sc->client || !sc->inuse)
		return;
	vec3_t eye, ab, c, d;
	VectorCopy(sc->s.origin, eye);
	eye[2] += sc->viewheight;
	VectorSubtract(end, start, ab);
	float l2 = DotProduct(ab, ab);
	vec3_t ae;
	VectorSubtract(eye, start, ae);
	float t = l2 > 0 ? DotProduct(ae, ab) / l2 : 0;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	VectorMA(start, t, ab, c);
	VectorSubtract(c, eye, d);
	float dist = VectorNormalize(d);
	int what; // 0 fly-by, 1 crack, 2 ricochet, -1 nothing
	if (g_attack_target == sc)
		what = gix.irand(0, 1);
	else if (dist < 128)
		what = gix.irand(0, 2);
	else
		what = gix.flrand(0, 1) < 0.3f ? 2 : -1;
	if (what == 0) {
		gi.WriteByte(svc_temp_entity);
		gi.WriteByte(9);
		gi.WriteByte(dist > 255 ? 255 : (int)dist);
		WriteUnit1000(d);
		WriteUnit1000(d);
		gi.WriteByte(0);
		gi.WriteByte(0);
		gi.unicast(sc, false);
	} else if (what == 1) {
		gi.sound(sc, CHAN_AUTO, gi.soundindex(va("weapons/fx/crack/crack%d.wav", gix.irand(1, 3))), 1, ATTN_NORM, 0);
	} else if (what == 2) {
		gi.WriteByte(svc_temp_entity);
		gi.WriteByte(54);
		gi.WritePosition(end);
		gi.multicast(end, MULTICAST_PVS);
	}
}

// SPEC-782 3 step 4: a character's shot hurts a target of its own team only while a cinematic runs, or with
// probability 6/11 when the hit point lies within 12 units of the line from the muzzle to the single-player player
static bool CharacterShotHurts(edict_t *shooter, edict_t *targ, const vec3_t muzzle, const vec3_t point)
{
	if (shooter->client || !(targ->client || targ->ai) || !om_ai::SameTeam(shooter, targ))
		return true;
	if (game.cinematic)
		return true;
	edict_t *sc = om_ai::SightClient();
	return sc && DistToSegment(point, muzzle, sc->s.origin) <= 12 && gix.irand(0, 10) < 6;
}

static void ImpactTempEnt(int type, const trace_t &tr, const vec3_t dir, int power, int style)
{
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(type);
	WriteImpactWorld(tr.endpos, tr.plane.normal);
	WriteUnit1000(dir);
	gi.WriteByte(power);
	gi.WriteByte(style);
	gi.WriteByte(rand() & 1);
	gi.multicast(tr.endpos, MULTICAST_PVS);
}


// SPEC-782 section 3 step 7: re-trace the shot segment with mask window|water so glass
// (CONTENTS_WINDOW / material 37-38 / entity material 7) takes base damage and water
// shows bulletsplash. The main SHOT_MASK omits WINDOW, so without this pass token-booth
// glass on tsr1 never breaks and leaves an invisible player clip.
static void BulletGlassWaterPass(edict_t *ent, int a, const vec3_t start, const vec3_t dir, const vec3_t impact)
{
	if (a < 0 || a > 30) {
		gi.dprintf("GlassWaterPass: attack id %d out of range\n", a);
		return;
	}
	trace_t tw = gi.trace(start, NULL, NULL, impact, ent, 0x22);
	if (tw.fraction >= 1.0f)
		return;
	/* OpenMerc: in deathmatch too (the original showed none there: shots into water looked lost) */
	if (tw.contents & CONTENTS_WATER) {
		FX_Effect(fxn("environ/bulletsplash"), tw.endpos, MULTICAST_PVS);
		return;
	}
	int mat = tw.surface ? (int)(((unsigned)tw.surface->flags >> 24) & 0xff) : 0;
	bool glassSurf = (mat == 37 || mat == 38);
	bool glassEnt = tw.ent && tw.ent != world && tw.ent->material == 7;
	bool glassWin = (tw.contents & CONTENTS_WINDOW) != 0;
	if (!(glassSurf || glassEnt || glassWin))
		return;
	if (!tw.ent || tw.ent == world || !tw.ent->takedamage || g_attack_nodamage) {
		gi.dprintf("glasspass miss: ent=%s take=%d nodmg=%d mat=%d win=%d\n",
			tw.ent ? (tw.ent->classname ? tw.ent->classname : "?") : "null",
			tw.ent && tw.ent != world ? tw.ent->takedamage : -1,
			g_attack_nodamage ? 1 : 0, mat, glassWin ? 1 : 0);
		return;
	}
	{
		int enumber = (int)(tw.ent - g_edicts);
		int hp0 = tw.ent->health;
		gi.dprintf("glasspass HIT %s#%d model=%s hp=%d take=%d dmg=%d mat=%d solid=%d die=%s\n",
			tw.ent->classname ? tw.ent->classname : "?", enumber,
			tw.ent->model ? tw.ent->model : "?", hp0, tw.ent->takedamage,
			AttackDamage(a), mat, (int)tw.ent->solid, tw.ent->die ? "yes" : "no");
		int basedmg = AttackDamage(a);
		int flags = AttackFlags(a);
		if (basedmg < 1000 && (tw.ent->material == 7 || mat == 37 || mat == 38))
			basedmg = 1000;
		T_Damage(tw.ent, ent, ent, dir, tw.endpos, start, basedmg, 1, flags | 0x200, attacks[a].mod);
		edict_t *e2 = &g_edicts[enumber];
		gi.dprintf("glasspass AFTER #%d inuse=%d hp=%d take=%d\n",
			enumber, e2->inuse ? 1 : 0, e2->health, (int)e2->takedamage);
		if (e2->inuse && !DM() && !(e2->client || (e2->svflags & SVF_MONSTER)))
			ImpactTempEnt(6, tw, dir, attacks[a].imp, 1);
	}
	G_AlertNoise(0.2f);
}

/* The queue has no health. Use the normal posed wound path, not T_Damage:
 * the latter can alert AI, push the body and dispatch Die a second time. */
static bool WoundCommonCorpse(edict_t *body, edict_t *shooter, const vec3_t start, const vec3_t dir,
                              float range, int damage, int flags, int mod)
{
	G3Hit hit = {};
	VectorCopy(dir, hit.dir);
	if (g_attack_nodamage || damage <= 0 || !VectorNormalize(hit.dir))
		return false;
	if (!Dmg_ShotFill(body, start, hit.dir, range) || dmg_shot.rec[0].distance > range) {
		Dmg_ShotClear();
		return false;
	}
	hit.targ = body;
	hit.inflictor = hit.attacker = shooter;
	VectorCopy(start, hit.origin);
	VectorMA(start, dmg_shot.rec[0].distance, hit.dir, hit.point);
	hit.damage = damage;
	hit.dflags = flags | DMGF_PROJECTILE;
	hit.mod = mod;
	body->g3body->Damage(hit);
	Dmg_ShotClear();
	G3_ResetHint();
	return true;
}

static void FireBullet(edict_t *ent, int a, const vec3_t start_in, const vec3_t dir, float rangefactor = 3)
{
	/* ids past the table used to read out of bounds (crash in combat) */
	if (a < 0 || a > 30) {
		gi.dprintf("FireBullet: attack id %d out of range\n", a);
		a = 1;
	}
	vec3_t start, end;
	g_locatedEnt = -1;
	VectorCopy(start_in, start);
	int range = AttackRange(a);
	float len = range == 128 ? 256.0f : range * rangefactor;
	trace_t tr = gi.trace(ent->s.origin, NULL, NULL, start, ent, SHOT_MASK);
	if (tr.fraction <= 0.99f) {
		// blocked between the owner and the muzzle
	} else {
		VectorMA(start, len, dir, end);
		g_shotowner = ent;
		g_shotmesh = 1;
		VectorCopy(start, g_shotstart);
		VectorCopy(dir, g_shotdir);
		memset(&tr, 0, sizeof(tr));
		gix.tracefilter(start, NULL, NULL, end, ent, SHOT_MASK, &tr, ShotFilter);
	}
	int dmg = AttackDamage(a);
	int flags = AttackFlags(a);
	if (!(flags & (0x1000000 | 0x80000)) && tr.fraction > 0.5f)
		dmg = (int)(dmg / (2 * tr.fraction));
	if ((flags & (0x1000000 | 0x80000)) && !ent->client)
		dmg *= 2;

	// deathmatch: the multiplayer hit temp entity goes out before the damage and its effects (oracle order, G7
	// capture g7shot), then the damage (SPEC-782 3 steps 4, 5)
	if (tr.fraction < 1.0f && DM()) {
		if (tr.surface)
			gix.damagetexture(tr.surface, 25);
		bool worldhit = !tr.ent || tr.ent == world || tr.ent->solid == SOLID_BSP;
		gi.WriteByte(svc_temp_entity);
		gi.WriteByte(worldhit ? (attacks[a].T ? 62 : 61) : 60);
		gi.WriteByte(fxi(attacks[a].tracer));
		gi.WriteByte(fxi(attacks[a].D));
		gi.WriteByte(G_EdictNum(ent) & 0xFF);
		gi.WritePosition(start);
		if (worldhit)
			WriteUnit2048(dir);
		else
			gi.WritePosition(tr.endpos);
		// the shooter receives it too (the impact mark is drawn for the local player as well, SPEC-401
		// types 61/62; observed: 6 world hits -> 6 temp entities 61 to the shooting client, orig_walk)
		gi.multicast(start, MULTICAST_PVS);
	}

	int hp0 = (tr.ent && tr.ent != world) ? tr.ent->health : 0;
	int meshflag = 0;
	if (G_CommonCorpseHits(tr.ent)) {
		if (WoundCommonCorpse(tr.ent, ent, start, dir, len, dmg, flags, attacks[a].mod)) {
			g_locatedEnt = G_EdictNum(tr.ent);
			meshflag = 1;
		}
	} else if (tr.ent && tr.ent != world && tr.ent->takedamage && !g_attack_nodamage &&
	    CharacterShotHurts(ent, tr.ent, start, tr.endpos)) {
		/* A projectile flag forces the mesh-hit list. Keep it when that list is real, at any
		   range: the zone is the part under the crosshair, including a limb on a body on
		   the floor. A miss still drops the flag. The old close-range drop did that even
		   after a hit, so every shotgun inside 128 became the previous limb's spread and
		   the chain never left the arm that was already off. */
		int use = flags | 0x200;
		int located = 0;
		if (tr.ent->client || (tr.ent->svflags & SVF_MONSTER)) {
			vec3_t nd;
			VectorCopy(dir, nd);
			if (VectorNormalize(nd) > 0)
				located = Dmg_ShotFill(tr.ent, start, nd, 8192);
			if (located <= 0)
				use = flags & ~0x200;
		}
		g_locatedEnt = located > 0 ? (int)(tr.ent - g_edicts) : -1;
		if (!(use & 0x200))
			CorpseFreshSpread(tr.ent);
		meshflag = (use & 0x200) ? 1 : 0;
		T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, dmg, dmg, use, attacks[a].mod);
		/* a mesh miss has no wound. The box hit still has to show blood, or the shot looks lost. */
		if (tr.ent->client && !g_shotmesh && tr.ent->health < hp0)
			G3FX_BloodSplat(tr.endpos, dir, ent);
	}
	{
		/* om_shotdebug 1: the trace, then whether the body actually lost health.
		   mesh 1 means the far shot still required a Ghoul hit. A mesh miss in the
		   filter never reaches this line; that one is OMGHOUL miss. */
		static cvar_t *dbg;
		if (!dbg)
			dbg = gi.cvar("om_shotdebug", "0", 0);
		if (dbg->value) {
			int hp1 = (tr.ent && tr.ent != world) ? tr.ent->health : hp0;
			gi.dprintf("OMBULLET %s frac %.3f end %s take %d hp %d->%d mesh %d\n",
			           tr.ent ? (tr.ent->classname ? tr.ent->classname : "?") : "-", (double)tr.fraction,
			           vtos(tr.endpos), tr.ent ? (int)tr.ent->takedamage : -1, hp0, hp1, meshflag);
		}
	}

	/* SPEC-701 6 alert sounds of a bullet: a body hit alerts the characters within 300 units of the body (emitter
	   the body: a guard next to a player under fire hears the player), a world hit those within 60 of the impact
	   (emitter the shooter; needs sight when the damage is silent). openMERC had neither: kos1's grunt beside the
	   player shot at by `newleanguy1` stood 5 s with its back to him, the original turns and fires at once */
	if (tr.fraction < 1.0f && !DM()) {
		if (tr.ent && tr.ent->inuse && (tr.ent->client || (tr.ent->svflags & SVF_MONSTER)))
			om_ai::ImpactNoise(tr.ent, tr.ent->s.origin, 300, false);
		else
			om_ai::ImpactNoise(ent, tr.endpos, 60, (flags & 0x1000000) != 0);
	}

	if (tr.fraction < 1.0f && !DM()) {
		if (!tr.ent || !(tr.ent->client || (tr.ent->svflags & SVF_MONSTER))) {
			bool door = tr.ent && tr.ent->classname && strstr(tr.ent->classname, "door");
			// the hit surface takes 25 damage-texture points; TE 7 when it changed its damage stage (SPEC-771 C.2,
			// vending machines, computer screens: issue #9)
			bool stage = tr.surface && gix.damagetexture(tr.surface, 25) != 0;
			ImpactTempEnt(stage ? 7 : 6, tr, dir, attacks[a].imp, door ? 0 : 1);
			if (ent->client)
				om_ai::ShotAtNotice(ent, start, tr.endpos); /* G2: "shot at me" notices (SPEC-710 E1) */
		}
		if (!ent->client)
			CharacterShotFeedback(start, tr.endpos);
		// characters' world hits show the tracer from the muzzle with probability 1/4 (SPEC-782 3 step 6).
		// Full-auto shots do not: each of them sends its own short tracer below, for the player and for
		// other shooters, and that one stops on a body as well as on a wall.
		if (!FullAutoTracer(a) && !ent->client && attacks[a].tracer && (!tr.ent || tr.ent == world) &&
		    gix.irand(0, 3) == 0)
			FX_EffectBeam(fxi(attacks[a].tracer), start, tr.endpos, MULTICAST_PVS);
	}
	// the attack's alert was raised once by RunAttack (SPEC-782 2); a second raise here doubled it (G9: nyc1 meter
	// 4 per pistol shot, the oracle 2)
	G_ReportNoise(ent, start, 800, 1);

	{
		vec3_t impact;
		if (tr.fraction < 1.0f)
			VectorCopy(tr.endpos, impact);
		else
			VectorMA(start, len, dir, impact);
		if (FullAutoTracer(a))
			SendAutoTracer(start, impact);
		BulletGlassWaterPass(ent, a, start, dir, impact);
	}
}

// SPEC-782 4
static void FireShotgun(edict_t *ent, const vec3_t start_in, const vec3_t dir)
{
	vec3_t start, right, up;
	VectorCopy(start_in, start);
	trace_t tr = gi.trace(ent->s.origin, NULL, NULL, start, ent, SHOT_MASK);
	if (tr.fraction <= 0.99f)
		VectorCopy(ent->s.origin, start);
	FireBullet(ent, 11, start, dir);

	vec3_t ang;
	vectoangles(dir, ang);
	AngleVectors(ang, NULL, right, up);
	edict_t *hits[12];
	int counts[12], nh = 0;
	for (int i = 0; i < 12; i++) {
		vec3_t d, end;
		for (int j = 0; j < 3; j++)
			d[j] = dir[j] + right[j] * gix.flrand(-0.1f, 0.1f) + up[j] * gix.flrand(-0.05f, 0.05f);
		VectorNormalize(d);
		float range = (float)gix.irand(256, 512);
		VectorMA(start, range, d, end);
		tr = gi.trace(start, NULL, NULL, end, ent, SHOT_MASK);
		if (!tr.ent || tr.fraction == 1.0f)
			continue;
		if (tr.ent->client || tr.ent->ai || (tr.ent->svflags & SVF_MONSTER)) {
			if (gi.cvar("g3_shotdebug", "0", 0)->value != 0) // OpenMerc diagnostic
				gi.dprintf("pellet %d: shooter %d hits %d at (%.0f %.0f %.0f) frac %.2f box z %.0f..%.0f org z %.0f same %d dir (%.2f %.2f %.2f) start (%.0f %.0f %.0f)\n", i,
				           (int)(ent - g_edicts), (int)(tr.ent - g_edicts), tr.endpos[0], tr.endpos[1], tr.endpos[2], tr.fraction,
				           tr.ent->absmin[2], tr.ent->absmax[2], tr.ent->s.origin[2], (int)om_ai::SameTeam(ent, tr.ent), d[0], d[1], d[2],
				           start[0], start[1], start[2]);
			int k;
			for (k = 0; k < nh; k++)
				if (hits[k] == tr.ent)
					break;
			if (k == nh) {
				hits[nh] = tr.ent;
				counts[nh++] = 0;
			}
			/* One wound per body per blast, including a possible centre hit.
			 * A pellet touching only the broad box does not count. */
			if (G_CommonCorpseHits(tr.ent)) {
				if (!counts[k] && (g_locatedEnt == G_EdictNum(tr.ent) ||
				    WoundCommonCorpse(tr.ent, ent, start, d, range, 14, attacks[11].flags, MOD_SHOTGUN)))
					counts[k] = 1;
			} else
				counts[k]++;
		} else if (tr.ent->takedamage)
			T_Damage(tr.ent, ent, ent, d, tr.endpos, start, 12, 100, attacks[11].flags, MOD_SHOTGUN);
		{
			vec3_t impact;
			if (tr.fraction < 1.0f)
				VectorCopy(tr.endpos, impact);
			else
				VectorCopy(end, impact);
			BulletGlassWaterPass(ent, 11, start, d, impact);
		}
	}
	for (int k = 0; k < nh; k++) {
		if (G_CommonCorpseHits(hits[k]))
			continue;
		CorpseFreshSpread(hits[k]);
		if (ent->client) {
			T_Damage(hits[k], ent, ent, dir, hits[k]->s.origin, start, 14 * counts[k], 100, attacks[11].flags,
			         MOD_SHOTGUN);
			continue;
		}
		// character shooter (SPEC-782 4 step 4): 10 per pellet, flags | 0x8 against non-teammates; a teammate is hurt
		// only with probability 2/10 and only when it is not within 16 units of the line muzzle → player
		if ((hits[k]->client || hits[k]->ai) && om_ai::SameTeam(ent, hits[k])) {
			edict_t *sc = om_ai::SightClient();
			if (gix.irand(0, 9) >= 2 || (sc && DistToSegment(hits[k]->s.origin, start, sc->s.origin) <= 16))
				continue;
			T_Damage(hits[k], ent, ent, dir, hits[k]->s.origin, start, 10 * counts[k], 100, attacks[11].flags,
			         MOD_SHOTGUN);
		} else
			T_Damage(hits[k], ent, ent, dir, hits[k]->s.origin, start, 10 * counts[k], 100, attacks[11].flags | 0x8,
			         MOD_SHOTGUN);
	}
	vec3_t d32;
	VectorScale(dir, 1.0f / 32.0f * 32.0f, d32);
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(34);
	gi.WritePosition(start);
	vec3_t s32;
	VectorScale(dir, 32, s32);
	gi.WritePosition(s32);
	gi.multicast(start, MULTICAST_PHS);
}

// SPEC-782 5
static void KnifeSlash(edict_t *ent, const vec3_t start, const vec3_t dir, int damage)
{
	/* a wave zombie's slash is visible: one-hand or two-hand by its gait */
	if (ent->client && (ent->spawnflags & SF_SURVIVAL_ZOMBIE))
		PModel_CommonInfectedAttack(ent, (rand() & 1) != 0);
	vec3_t end, back;
	VectorMA(start, 48, dir, end);
	VectorMA(start, -16, dir, back);
	trace_t tr = gi.trace(back, NULL, NULL, end, ent, 0x60000b9);
	if (tr.fraction == 1.0f || !tr.ent)
		return;
	if (!DM() && !(tr.ent->client || (tr.ent->svflags & SVF_MONSTER))) {
		bool stage = tr.surface && gix.damagetexture(tr.surface, 25) != 0;
		ImpactTempEnt(stage ? 7 : 6, tr, dir, 6, 2);
	}
	if (tr.ent->takedamage) {
		T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, damage, 1, 0x400100, MOD_KNIFE_SLASH);
		if (ent->client && !ent->client->pers.isbot && ent->client->inv &&
		    (tr.ent->client || (tr.ent->svflags & SVF_MONSTER)) &&
		    !gix.cvar_value("lock_blood"))
			ent->client->inv->WeaponEvent(1);
	}
}

//======================================================================
// projectiles (SPEC-782 5-7)

static edict_t *NewProjectile(edict_t *owner, const vec3_t start, const vec3_t vel, const char *cls, int mt,
                              float G, float E, float Fg, float Fa, const float *mins, const float *maxs, int mask)
{
	edict_t *p = G_Spawn();
	p->classname = (char *)cls;
	VectorCopy(start, p->s.origin);
	VectorCopy(vel, p->velocity);
	vectoangles(vel, p->s.angles);
	p->movetype = mt;
	p->solid = SOLID_NOT;
	p->clipmask = mask;
	p->owner = owner;
	p->gravity = G;
	p->elasticity = E;
	p->friction = Fg;
	p->airfriction = Fa;
	VectorCopy(mins, p->mins);
	VectorCopy(maxs, p->maxs);
	return p;
}

static void ProjectileExplodeRadius(edict_t *ent, float M, float m, float R, int mod, int flags, edict_t *ignore,
                                    const char *effect, float wR, float wC, float wF, float alert)
{
	vec3_t c;
	VectorCopy(ent->s.origin, c);
	T_RadiusDamageMinMax(ent, ent->owner, c, M, m, R, ignore, mod, flags);
	if (effect)
		FX_Effect(fxn(effect), c, MULTICAST_PHS);
	if (wR > 0)
		WhiteOut(c, wR, wC, wF);
	G_AlertNoise(alert);
	G_ReportNoise(ent->owner, c, 1000, 2);
}

// SPEC-AMEND-006 G18.31: the weapon impact of a projectile touch (rocket 20, split-rocket piece 10, slug 10; mark
// style 0, no debris), once per explosion, before the explosion damage: the touch's own trace (impact descriptor of
// the touched surface or character), direction = the reversed plane normal, with the SPEC-771 C.2 rules (sky,
// lock_blood on characters, the 0.2 s limit). Oracle self-rocket captures: (0, 0, -1) on a floor, power 20.
static void ProjectileImpact(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf, int power)
{
	if (!plane)
		return; // exploding on its own (timeout, stopped): no touch trace
	trace_t tr;
	memset(&tr, 0, sizeof(tr));
	VectorCopy(self->s.origin, tr.endpos);
	tr.plane = *plane;
	tr.surface = surf;
	tr.ent = other;
	vec3_t dir;
	VectorNegate(plane->normal, dir);
	fx::WeaponImpact(tr, dir, power, 0, 0, false);
}

// rocket (14) and split halves
static void rocket_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (CinematicRemove(self) || SkyHit(self, surf))
		return;
	GlassHit(self, other, surf);
	bool half = self->count == 2;
	ProjectileImpact(self, other, plane, surf, half ? 10 : 20);
	if (self->owner && self->owner->client) {
		if (other && other->takedamage)
			T_Damage(other, self, self->owner, self->velocity, self->s.origin, plane ? plane->normal : vec3_origin,
			         half ? 150 : 250, half ? 175 : 300, 0x8000, MOD_ROCKET);
		ProjectileExplodeRadius(self, half ? 200.0f : 225.0f, 32, half ? 150.0f : 175.0f, MOD_ROCKET_SPLASH, 0x108000,
		                        other, half ? "weapons/world/rocketexplode_alt" : "weapons/world/rocketexplode",
		                        half ? 1000.0f : 1500.0f, 0.7f, 0.5f, 0.4f);
	} else
		ProjectileExplodeRadius(self, 225, 32, 175, MOD_ROCKET_SPLASH, 0x908000, NULL, "weapons/world/rocketexplode", 0,
		                        0, 0, 0.2f);
	G_FreeEdict(self);
}

static void rocket_think(edict_t *self)
{
	if (--self->health <= 0 || VectorCompare(self->velocity, vec3_origin)) {
		rocket_touch(self, world, NULL, NULL);
		return;
	}
	self->nextthink = level.time + FRAMETIME;
}

static edict_t *SpawnRocket(edict_t *owner, const vec3_t start, const vec3_t dir, float speed, const char *trail,
                            float scale, int half)
{
	vec3_t vel;
	VectorScale(dir, speed, vel);
	vec3_t mins = {-1, -1, -1}, maxs = {1, 1, 1};
	edict_t *r = NewProjectile(owner, start, vel, "rocket", MOVETYPE_DANTOUCH, 0, 0, 0, 0, mins, maxs, PROJ_MASK);
	GhoulSetModel(r, "Weapon/Projectiles/Rocket", "Rocket", NULL, scale);
	FX_SetSlot(r, 0, trail);
	r->s.sound = gi.soundindex("Weapons/Rocket/FlyLP.wav");
	r->s.sounddata = 0xF8;
	r->health = 100;
	r->count = half;
	r->touch = rocket_touch;
	r->think = rocket_think;
	r->nextthink = level.time + FRAMETIME;
	gi.linkentity(r);
	return r;
}

static void splitrocket_think(edict_t *self)
{
	if (level.time - self->timestamp < 0.2f - 0.001f) {
		rocket_think(self);
		return;
	}
	vec3_t up, ang;
	VectorCopy(self->s.angles, ang);
	ang[ROLL] += gix.flrand(0, 180);
	AngleVectors(ang, NULL, NULL, up);
	for (int s = -1; s <= 1; s += 2) {
		vec3_t start, vel;
		VectorMA(self->s.origin, 6.0f * s, up, start);
		VectorMA(self->velocity, 48.0f * s, up, vel);
		float speed = VectorNormalize(vel);
		edict_t *h = SpawnRocket(self->owner, start, vel, speed, "weapons/world/rockettrail_alt2", 0.5f, 2);
		h->health = 100;
	}
	FX_Effect(fxn("weapons/world/rocketsplit"), self->s.origin, MULTICAST_PHS);
	G_FreeEdict(self);
}

// slug (9)
static void slug_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (CinematicRemove(self) || SkyHit(self, surf))
		return;
	GlassHit(self, other, surf);
	ProjectileImpact(self, other, plane, surf, 10);
	if (other && other->takedamage)
		T_Damage(other, self, self->owner, self->velocity, self->s.origin, vec3_origin, 100, 100, 0x20000, MOD_SLUG);
	T_RadiusDamage(self, self->owner, 60, other, 80, MOD_SLUG, 0x108000);
	FX_Effect(fxn("weapons/world/slugexplode"), self->s.origin, MULTICAST_PHS);
	G_FreeEdict(self);
}

// concussion grenade (10)
static void conc_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (CinematicRemove(self) || SkyHit(self, surf))
		return;
	vec3_t c;
	VectorCopy(self->s.origin, c);
	if (plane)
		VectorMA(c, 8, plane->normal, c);
	FX_Effect(fxn("weapons/world/sluggren"), c, MULTICAST_PHS);
	G_AlertNoise(0.1f);
	edict_t *list[1024];
	int n = G_RadiusList(c, 210, list, 1);
	for (int i = 0; i < n; i++) {
		edict_t *e = list[i];
		if (!e->takedamage)
			continue;
		vec3_t d;
		VectorSubtract(e->s.origin, c, d);
		float dist = VectorLength(d);
		trace_t tr = gi.trace(c, NULL, NULL, e->s.origin, self, 3);
		if (tr.fraction < 1 && tr.ent != e)
			continue;
		float f = 1 - 0.004f * dist;
		int K = (int)(400 * f);
		if (e == self->owner)
			K /= 2;
		if (e->client) {
			T_Damage(e, self, self->owner, d, e->s.origin, c, (int)(0.15f * K), K, 0x80, MOD_CONC_GRENADE);
			e->client->flash_alpha += f + 0.2f;
			if (e->client->flash_alpha > 0.95f)
				e->client->flash_alpha = 0.95f;
			e->client->flash_fade = 0.15f;
			G_AddEvent(e, 17 + (int)(3.2f * f), 30);
		} else {
			int k6 = (int)(0.6f * K);
			T_Damage(e, self, self->owner, d, e->s.origin, c, (int)(0.05f * k6), k6, 0x80, MOD_CONC_GRENADE);
		}
	}
	G_FreeEdict(self);
}

// phosphorus grenade (13)
static void phos_explode(edict_t *self)
{
	if (CinematicRemove(self))
		return;
	vec3_t c;
	VectorCopy(self->s.origin, c);
	c[2] += 8;
	FX_Effect(fxn("weapons/world/phosexplode"), c, MULTICAST_PHS);
	G_AlertNoise(0.3f);
	edict_t *list[1024];
	int n = G_RadiusList(c, 120, list, 1);
	for (int i = 0; i < n; i++) {
		edict_t *e = list[i];
		if (!e->takedamage || !(e->client || (e->svflags & SVF_MONSTER)))
			continue;
		vec3_t d;
		VectorSubtract(e->s.origin, c, d);
		float dist = VectorLength(d);
		trace_t tr = gi.trace(c, NULL, NULL, e->s.origin, self, MASK_SOLID);
		if (tr.fraction < 1 && tr.ent != e)
			continue;
		T_Damage(e, self, self->owner, d, e->s.origin, c, (int)((150 - dist) * 0.5f), 1, 0x1000, MOD_PHOS_GRENADE);
		if (e->burn_time > level.time)
			e->burn_time += 0.5f;
		else {
			FX_EffectEnt(fxn("weapons/world/phosburn"), e, MULTICAST_PVS);
			e->burn_time = level.time + 2;
		}
	}
	G_FreeEdict(self);
}

static void phos_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (other && (other->client || (other->svflags & SVF_MONSTER))) {
		phos_explode(self);
		return;
	}
	int mat = surf ? ((unsigned)surf->flags >> 24) : 0;
	static const int soft[] = {2, 3, 4, 5, 9, 10, 11, 12, 13, 25, 26, 27, 33, 34, 36, 40};
	bool issoft = false;
	for (int s : soft)
		issoft |= s == mat;
	if (!issoft)
		G_Sound(self, CHAN_AUTO, "Weapons/gren/bounce.wav", 0.6f, ATTN_IDLE);
}

// fireball (19) and the fire pool
static void firepool_think(edict_t *self)
{
	if (self->count <= 0) {
		G_FreeEdict(self);
		return;
	}
	T_RadiusDamage(self, self->owner, 2.0f * self->count, NULL, 100, MOD_FLAMEGUN_NAPALM, 0x1002);
	self->count--;
	self->nextthink = level.time + 0.2f;
}

static void fireball_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (CinematicRemove(self) || SkyHit(self, surf))
		return;
	if ((!plane || plane->normal[2] <= 0.5f) && self->health > 0) {
		self->health--;
		return;
	}
	G_AlertNoise(0.3f);
	T_RadiusDamage(self, self->owner, 300, NULL, 150, MOD_FLAMEGUN_NAPALM, 0x9000);
	FX_Effect(fxn("weapons/world/fballimpact"), self->s.origin, MULTICAST_PHS);
	self->movetype = MOVETYPE_NONE;
	VectorClear(self->velocity);
	FX_ClearSlots(self);
	self->touch = NULL;
	self->count = 15;
	self->think = firepool_think;
	self->nextthink = level.time + 0.2f;
}

// thrown knife (2)
static void knife_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (SkyHit(self, surf))
		return;
	vec3_t dir;
	VectorCopy(self->velocity, dir);
	VectorNormalize(dir);
	float life = (DM() && ((int)dmflags->value & 0x800)) || deathmatch->value == 3 ? 10.0f : 30.0f;
	if (other && other->takedamage) {
		dmg_knifeDeflected = false;
		T_Damage(other, self, self->owner, dir, self->s.origin, vec3_origin, 30, 0, 0x1000100, MOD_KNIFE_THROWN);
		if (other->client || (other->svflags & SVF_MONSTER)) {
			// a knife the damage system deflected (armour, G3) lies 40 units in front of the target as a pickup
			// (SPEC-782 6); otherwise it is used up
			if (dmg_knifeDeflected) {
				dmg_knifeDeflected = false;
				vec3_t at;
				VectorMA(self->s.origin, -40, dir, at);
				SpawnKnifePickup(at, self->s.angles, life);
			}
			G_FreeEdict(self);
			return;
		}
	}
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(32);
	gi.WritePosition(self->s.origin);
	gi.WriteDir(plane ? plane->normal : vec3_origin);
	gi.WriteByte(3);
	gi.multicast(self->s.origin, MULTICAST_PVS);
	vec3_t ang;
	if (plane)
		vectoangles(plane->normal, ang);
	else
		VectorCopy(self->s.angles, ang);
	SpawnKnifePickup(self->s.origin, ang, life);
	G_FreeEdict(self);
}

static void projectile_expire(edict_t *self) { G_FreeEdict(self); }

//======================================================================
// beams (SPEC-782 8)

static void MPGCook(edict_t *e)
{
	if (e->client) {
		e->client->flash_alpha += 0.3f;
		if (e->client->flash_alpha > 0.9f)
			e->client->flash_alpha = 0.9f;
		e->client->flash_fade = 0.2f;
		G_AddEvent(e, 20, 30);
		e->client->zapped_time = level.time + 0.8f;
	}
	if (e->health > 0) {
		if (level.time - e->mpg_timer >= 1) {
			FX_EffectEnt(fxn("weapons/world/mpgzap"), e, MULTICAST_PVS);
			e->mpg_timer = level.time;
		}
	}
}

static void MPGBeam(edict_t *ent, const vec3_t start, const vec3_t dir)
{
	trace_t tr = gi.trace(ent->s.origin, NULL, NULL, start, ent, SHOT_MASK);	if (tr.startsolid)
		return;
	vec3_t s, end;
	VectorCopy(start, s);
	VectorMA(start, 1024, dir, end);
	for (int i = 0; i < 12; i++) {
		tr = gi.trace(s, NULL, NULL, end, ent, SHOT_MASK);		if (!tr.ent || tr.fraction == 1.0f)
			break;
		edict_t *e = tr.ent;
		if (e == world || !e->takedamage)
			break;
		float T = e->mpg_timer;
		int dmg;
		if (T <= level.time) {
			dmg = DM() ? 4 : 2;
			e->mpg_timer = level.time + (DM() ? 0.4f : 0.2f);
			if (DM())
				G_Sound(e, CHAN_BODY, "Ambient/Gen/Electric/spark2.wav", 1, ATTN_IDLE);
		} else {
			dmg = (int)((T - level.time) * (DM() ? 30 : 15));
			e->mpg_timer += DM() ? 0.4f : 0.2f;
		}
		T_Damage(e, ent, ent, dir, tr.endpos, start, dmg, 0, 0x200000, MOD_MPG);
		MPGCook(e);
		VectorMA(tr.endpos, 8, dir, s);
	}
	/* a player shooter draws its own playermz beam (predicted fire); the original sends this one to the others only
	   (I5 beams1) - the shooter got both, the othermz orbit ball over the target filled half the screen */
	FX_EffectBeam(fxn(level.framenum & 1 ? "weapons/othermz/mpgbeam1" : "weapons/othermz/mpgbeam2"), start,
	              tr.endpos, MULTICAST_PHS, ent->client ? ent : NULL);
}

static void MPGBurst(edict_t *ent, const vec3_t start, const vec3_t dir)
{
	vec3_t b1 = {-3, -3, -3}, b2 = {3, 3, 3}, s, end;
	trace_t tr = gi.trace(ent->s.origin, b1, b2, start, ent, SHOT_MASK);
	if (tr.ent && tr.ent != world && tr.ent->takedamage && tr.fraction < 1)
		T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, 240, 100, 0x800, MOD_MPG);
	VectorCopy(start, s);
	VectorMA(start, 1024, dir, end);
	for (int i = 0; i < 12; i++) {
		tr = gi.trace(s, NULL, NULL, end, ent, SHOT_MASK);
		if (!tr.ent || tr.fraction == 1.0f || tr.ent == world)
			break;
		if (tr.ent->takedamage)
			T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, 240, 100, 0x800, MOD_MPG);
		VectorMA(tr.endpos, 8, dir, s);
	}
	FX_EffectDir(fxn("weapons/world/mpgburst"), start, dir, MULTICAST_PHS);
}

static void FlameStream(edict_t *ent, const vec3_t start, const vec3_t dir)
{
	FX_EffectDir(fxn("weapons/world/fthrower"), start, dir, MULTICAST_PHS, ent->client ? ent : NULL); /* (as the MPG beam) */
	vec3_t b1 = {-1, -1, -1}, b2 = {1, 1, 1}, s, end;
	trace_t tr = gi.trace(ent->s.origin, b1, b2, start, ent, SHOT_MASK);
	if (tr.startsolid || (tr.fraction < 1 && (!tr.ent || tr.ent == world)))
		return;
	float reach = DM() ? 325.0f : 280.0f;
	VectorCopy(start, s);
	VectorMA(start, reach, dir, end);
	for (int i = 0; i < 3; i++) {
		tr = gi.trace(s, NULL, NULL, end, ent, SHOT_MASK);		if (!tr.ent || tr.fraction == 1.0f)
			break;
		if (tr.ent == world || tr.ent->solid == SOLID_BSP) {
			vec3_t d;
			VectorSubtract(tr.endpos, start, d);
			if ((level.framenum & 1) && VectorLength(d) < 175)
				FX_Effect(fxn("weapons/world/flamehitwall"), tr.endpos, MULTICAST_PVS);
			break;
		}
		if (tr.ent != ent && tr.ent->takedamage) {
			T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, DM() ? 16 : 10, 0, 0x1008, MOD_FLAMEGUN);
			if (level.framenum & 1)
				SetOnFire(tr.ent, ent);
		}
		VectorMA(tr.endpos, 8, dir, s);
	}
}

//======================================================================
// aiming and dispatch (SPEC-782 1, 2)

//======================================================================
// attacks shared by players and characters (SPEC-782 2-8, 11); characters reach them through G_FireAttack

static void grenade_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf);
static void grenade_think(edict_t *self);
static void flashpack_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf);
static void flashpack_explode(edict_t *self);
static void ThrowSetup(edict_t *e);

// melee strike (attack 20, characters; SPEC-782 11); the caller's hit callback is not part of this interface
static void MeleeStrike(edict_t *ent, const vec3_t start, const vec3_t dir)
{
	vec3_t a, b;
	VectorMA(start, -16, dir, a);
	VectorMA(start, 48, dir, b);
	if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && g_attack_target && g_attack_target->inuse &&
	    g_attack_target->takedamage) {
		/* The target is already selected by SurvivalPlan. DMGF_TRACED would make G3
		 * expect a populated shot-hit list and silently discard this direct melee hit. */
		/* The pursuer is already inside melee range.  Do not launch the player into
		 * nearby map geometry; this used to produce Bad InitialSnapPosition after
		 * repeated survival hits. */
		T_Damage(g_attack_target, ent, ent, dir, g_attack_target->s.origin, start, 30, 0, 0, MOD_DOGBITE);
		return;
	}
	trace_t tr = gi.trace(a, NULL, NULL, b, ent, 0x60000b9);
	if (tr.fraction != 1.0f && tr.ent && tr.ent->takedamage)
		T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, 30, 100, 0x100, MOD_DOGBITE);
}

// molotov (attack 23, characters; SPEC-782 7)
static void molotov_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (CinematicRemove(self) || SkyHit(self, surf))
		return;
	FX_Effect(fxn("weapons/world/molitovburst"), self->s.origin, MULTICAST_PHS);
	T_RadiusDamage(self, self->owner, 50, NULL, 150, MOD_FIRE, 0x1000);
	edict_t *e = NULL;
	while ((e = findradius(e, self->s.origin, 150)) != NULL) {
		if (!e->inuse || !e->takedamage)
			continue;
		trace_t tr = gi.trace(self->s.origin, NULL, NULL, e->s.origin, self, MASK_SOLID);
		if (tr.fraction == 1.0f || tr.ent == e)
			SetOnFire(e, self->owner);
	}
	G_FreeEdict(self);
}

// throwing star (attack 30; SPEC-782 6)
static void star_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (SkyHit(self, surf))
		return;
	VectorClear(self->avelocity);
	FX_ClearSlots(self);
	self->s.sound = 0;
	vec3_t dir;
	VectorCopy(self->velocity, dir);
	VectorNormalize(dir);
	if (other && other->takedamage) {
		T_Damage(other, self, self->owner, dir, self->s.origin, vec3_origin, 30, 0, 0x1000100, MOD_THROWINGSTAR);
		if (other->client || (other->svflags & SVF_MONSTER)) {
			G_FreeEdict(self);
			return;
		}
	}
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(32);
	gi.WritePosition(self->s.origin);
	gi.WriteDir(plane ? plane->normal : vec3_origin);
	gi.WriteByte(3);
	gi.multicast(self->s.origin, MULTICAST_PVS);
	VectorClear(self->velocity);
	self->movetype = MOVETYPE_NONE;
	self->touch = NULL;
	self->think = G_FreeEdict;
	self->nextthink = level.time + 10;
	gi.linkentity(self);
}

// MPG burst of a character: a marker fires it 0.4 s later from the recorded start and direction if the character
// still lives (SPEC-782 8)
static void MPGBurst(edict_t *ent, const vec3_t start, const vec3_t dir);
static void mpgburst_marker(edict_t *self)
{
	edict_t *o = self->owner;
	if (o && o->inuse && o->health > 0)
		MPGBurst(o, self->pos1, self->movedir);
	G_FreeEdict(self);
}

// Dekker pulse gun (attack 29; SPEC-782 8)
static void DekkerGun(edict_t *ent, const vec3_t start, const vec3_t dir)
{
	vec3_t s, end;
	VectorCopy(start, s);
	VectorMA(start, 1024, dir, end);
	trace_t tr;
	memset(&tr, 0, sizeof(tr));
	for (int i = 0; i < 12; i++) {
		tr = gi.trace(s, NULL, NULL, end, ent, SHOT_MASK);
		if (!tr.ent || tr.fraction == 1.0f)
			break;
		if (!DM() && !(tr.ent->client || (tr.ent->svflags & SVF_MONSTER)))
			ImpactTempEnt(6, tr, dir, attacks[29].imp, 1);
		if (tr.ent == world)
			break;
		if (tr.ent->takedamage)
			T_Damage(tr.ent, ent, ent, dir, tr.endpos, start, 240, 100, 0x2000800, MOD_MPG);
		VectorMA(tr.endpos, 8, dir, s);
	}
	FX_EffectDir(fxn("weapons/world/gb_dek2"), start, dir, MULTICAST_PHS);
	gi.sound(ent, CHAN_WEAPON, gi.soundindex("Enemy/Dekker/Fire.wav"), 1, ATTN_NONE, 0);
}

static void RunAttack(edict_t *ent, int a, const vec3_t start_in, const vec3_t dir_in, float throwspeed,
                      float pitchScale = 1.f)
{
	gclient_t *c = ent->client;
	vec3_t start, dir, up;
	VectorCopy(start_in, start);
	VectorCopy(dir_in, dir);
	{
		vec3_t ang;
		if (c)
			VectorCopy(c->v_angle, ang);
		else
			vectoangles(dir, ang);
		AngleVectors(ang, NULL, NULL, up);
	}
	G_AlertNoise(c ? attacks[a].alertP : attacks[a].alertC);
	// characters firing through a model with a `flash` bolt: the D (deathmatch) or S (single player) muzzle effect
	// (SPEC-782 2; shown at the muzzle point the human body passes as the start). Vehicles and other bodies emit their
	// own on their muzzle bolt (SPEC-731; G4: irq2b tank MG showed two effects per shot)
	int fam = !c && ent->g3body ? ent->g3body->family : 0;
	if (!c && (fam == BODY_HUMAN || fam == BODY_MESO || fam == BODY_ECTO || fam == BODY_FEMALE ||
	           fam == BODY_MESO_ARMOURED)) {
		const char *mz = DM() ? attacks[a].D : attacks[a].S;
		/* the table names are relative to weapons/ (fxi); the body gets the full effect name */
		if (mz && !ent->g3body->MuzzleEffect(va("weapons/%s", mz)))
			FX_EffectDir(fxi(mz), start, dir, MULTICAST_PVS);
	}
	/* a client's own gun is the view-model note, which only that client hears. Everyone else, including a
	   bot shooting at you, needs the third-person muzzle or the shot is silent. Not sent back to the shooter. */
	if (c) {
		const char *mz = DM() ? attacks[a].D : attacks[a].S;
		if (mz)
			FX_EffectDir(fxi(mz), start, dir, MULTICAST_PVS, ent);
	}

	vec3_t mins2 = {-2, -2, -3}, maxs2 = {2, 2, 3}, mins1 = {-1, -1, -1}, maxs1 = {1, 1, 1};
	switch (a) {
	case 1:
	case 27:
		KnifeSlash(ent, start, dir, a == 27 ? 30 : 22);
		break;
	case 2: {
		vec3_t st, vel;
		VectorMA(start, 10, dir, st);
		VectorScale(dir, 800, vel);
		edict_t *k = NewProjectile(ent, st, vel, "thrown_knife", MOVETYPE_DANTOUCH, 0.7f, 0.4f, 1, 0, mins1, maxs1,
		                           PROJ_MASK);
		k->s.angles[YAW] += 90;
		k->avelocity[PITCH] = -2160;
		k->buoyancy = 0.7f;
		k->health = 31337;
		k->g3flags |= G3F_THROWN_KNIFE; // the damage system's thrown-knife rules (SPEC-721 10, G3)
		GhoulSetModel(k, "Enemy/Bolt", "w_knife", NULL, 2.0f);
		k->s.sound = gi.soundindex("weapons/knife/throwloop.wav");
		k->s.sounddata = 0xF8;
		k->touch = knife_touch;
		k->think = projectile_expire;
		k->nextthink = level.time + 30;
		gi.linkentity(k);
		break;
	}
	case 3:
	case 4:
	case 5:
	case 6:
	case 7:
	case 12:
	case 21:
	case 28:
		FireBullet(ent, a, start, dir);
		break;
	case 8:
		break; // zoom only
	case 9: {
		vec3_t vel;
		VectorScale(dir, c ? 1200 : 600, vel);
		edict_t *sl = NewProjectile(ent, start, vel, "slug", MOVETYPE_DANTOUCH, 0, 0, 1, 0, mins1, maxs1, PROJ_MASK);
		sl->buoyancy = 0.7f;
		sl->touch = slug_touch;
		sl->think = projectile_expire;
		sl->nextthink = level.time + 5;
		FX_Effect(fxn(c ? "weapons/world/slugthrow" : "weapons/world/enemyslug"), start, MULTICAST_PHS);
		gi.linkentity(sl);
		Recoil(ent, dir, 0);
		break;
	}
	case 10: {
		vec3_t vel;
		VectorScale(dir, 800, vel);
		vel[2] += 150;
		edict_t *g = NewProjectile(ent, start, vel, "conc_grenade", MOVETYPE_DANTOUCH, 1, 0, 1, 0, mins2, maxs2,
		                           PROJ_MASK);
		GhoulSetModel(g, "Items/Projectiles", "grenade", NULL, 1.0f);
		g->avelocity[PITCH] = 1000;
		g->health = 40;
		FX_SetSlot(g, 0, "weapons/world/conctrail");
		g->touch = conc_touch;
		g->think = projectile_expire;
		g->nextthink = level.time + 6;
		gi.linkentity(g);
		break;
	}
	case 11:
		FireShotgun(ent, start, dir);
		break;
	case 13: {
		vec3_t vel, st;
		VectorCopy(start, st);
		st[2] -= 16;
		VectorScale(dir, 600, vel);
		VectorMA(vel, gix.flrand(100, 300), up, vel);
		edict_t *g = NewProjectile(ent, st, vel, "phos_grenade", MOVETYPE_DANTOUCH, 1, 0.7f, 0.7f, 0, mins2, maxs2,
		                           PROJ_MASK);
		GhoulSetModel(g, "Items/Projectiles", "grenade", NULL, 1.0f);
		FX_SetSlot(g, 0, "weapons/world/phostrail");
		g->touch = phos_touch;
		g->think = phos_explode;
		g->nextthink = level.time + 1.5f;
		gi.linkentity(g);
		break;
	}
	case 14: {
		vec3_t st;
		trace_t tr = gi.trace(ent->s.origin, tv(-2, -2, -2), tv(2, 2, 2), start, ent, PROJ_MASK);
		VectorCopy(tr.endpos, st);
		SpawnRocket(ent, st, dir, c ? 800 : 550, c ? "weapons/world/rockettrail_p" : "weapons/world/rockettrail2", 1.0f,
		            0);
		Recoil(ent, dir, 12, pitchScale);
		break;
	}
	case 15: {
		vec3_t d;
		for (int i = 0; i < 3; i++)
			d[i] = dir[i] + gix.flrand(-0.1f, 0.1f);
		VectorNormalize(d);
		edict_t *r = SpawnRocket(ent, start, d, 700, "weapons/world/rockettrail_alt1", 1.0f, 0);
		r->timestamp = level.time;
		r->think = splitrocket_think;
		Recoil(ent, dir, 6, pitchScale);
		break;
	}
	case 16:
		MPGBeam(ent, start, dir);
		break;
	case 17:
		if (c) {
			MPGBurst(ent, start, dir);
		} else {
			edict_t *m = G_Spawn();
			m->classname = (char *)"mpg_burst";
			m->owner = ent;
			VectorCopy(start, m->pos1);
			VectorCopy(dir, m->movedir);
			m->think = mpgburst_marker;
			m->nextthink = level.time + 0.4f;
		}
		break;
	case 18:
		FlameStream(ent, start, dir);
		break;
	case 19: {
		vec3_t vel;
		VectorScale(dir, 600, vel);
		VectorMA(vel, 100, up, vel);
		vel[2] += 150;
		edict_t *f = NewProjectile(ent, start, vel, "fireball", MOVETYPE_DANTOUCH, 1.625f, 0.3f, 1, 0, mins2, maxs2, 3);
		f->health = 5;
		FX_SetSlot(f, 0, "weapons/world/fballtrail");
		f->touch = fireball_touch;
		f->think = projectile_expire;
		f->nextthink = level.time + 10;
		gi.linkentity(f);
		break;
	}
	case 20:
		MeleeStrike(ent, start, dir);
		break;
	case 22:
	case 24: {
		// characters' hand grenade: the grenade object with elasticity 0.15 from the attack start (SPEC-782 9.1)
		vec3_t vel;
		VectorScale(dir, throwspeed > 0 ? throwspeed : 500, vel);
		edict_t *g = NewProjectile(ent, start, vel, "grenade", MOVETYPE_DANTOUCH, 1, 0.15f, 0.7f, 0, mins2, maxs2,
		                           PROJ_MASK);
		g->health = 21;
		g->touch = grenade_touch;
		g->think = grenade_think;
		g->nextthink = level.time + FRAMETIME;
		ThrowSetup(g);
		Bot_Explosive(g, BOT_EXPLOSIVE_GRENADE, 1); /* G5 */
		break;
	}
	case 23: {
		vec3_t vel;
		VectorScale(dir, throwspeed > 0 ? throwspeed : 500, vel);
		edict_t *m = NewProjectile(ent, start, vel, "molotov", MOVETYPE_DANTOUCH, 1, 0, 1, 0, mins2, maxs2, PROJ_MASK);
		GhoulSetModel(m, "Items/Projectiles", "w_molitov", NULL, 1.0f);
		m->avelocity[ROLL] = 300;
		FX_SetSlot(m, 0, "weapons/world/molitrail2");
		m->touch = molotov_touch;
		m->think = projectile_expire;
		m->nextthink = level.time + 4;
		gi.linkentity(m);
		break;
	}
	case 26: {
		vec3_t vel;
		VectorScale(dir, throwspeed > 0 ? throwspeed : 400, vel);
		edict_t *f = NewProjectile(ent, start, vel, "flashpack", MOVETYPE_DANTOUCH, 1, 0.7f, 0.7f, 0, mins2, maxs2,
		                           PROJ_MASK);
		f->health = 100;
		f->touch = flashpack_touch;
		f->think = flashpack_explode;
		f->nextthink = level.time + 1.5f;
		ThrowSetup(f);
		Bot_Explosive(f, BOT_EXPLOSIVE_FLASHPACK, 1); /* G5 */
		break;
	}
	case 29:
		DekkerGun(ent, start, dir);
		break;
	case 30: {
		vec3_t vel;
		VectorScale(dir, 500, vel);
		edict_t *s = NewProjectile(ent, start, vel, "thrown_star", MOVETYPE_DANTOUCH, 0.7f, 0.4f, 1, 0, mins1, maxs1,
		                           PROJ_MASK);
		s->avelocity[YAW] = 2160;
		s->health = 10000;
		GhoulSetModel(s, "Enemy/Bolt", "w_throw_star", NULL, 1.0f);
		s->s.sound = gi.soundindex("Weapons/Knife/ThrowLoop.wav");
		s->s.sounddata = 0xF8;
		FX_SetSlot(s, 0, "weapons/world/startrail");
		s->touch = star_touch;
		s->think = projectile_expire;
		s->nextthink = level.time + 3;
		gi.linkentity(s);
		break;
	}
	default: // 25 and unknown: nothing
		break;
	}

	// third-person "projectile fired" effect for other players (SPEC-782 2)
	if (DM() && (a == 9 || a == 10 || a == 13 || a == 14 || a == 15 || a == 19 || a == 17)) {
		gi.WriteByte(svc_temp_entity);
		gi.WriteByte(63);
		gi.WriteByte(fxi(attacks[a].D));
		gi.WriteByte(G_EdictNum(ent) & 0xFF);
		gi.WritePosition(start);
		WriteUnit2048(dir);
		gi.multicast(start, MULTICAST_PVS); // the shooter gets it too (oracle self-rocket captures; the client
		                                   // ignores its own, SPEC-401 63)
	}
}

// SPEC-782 for characters: G3's body fires its hand weapon through g3hooks.fireAttack (start = the weapon's `flash`
// bolt, direction already spread); G7's turrets and environ_invisible_attack through fx::g_fire_attack (throw speed,
// effects-only flag)
static void G_FireAttackG3(edict_t *shooter, int attack, const vec3_t start, const vec3_t dir, edict_t *target)
{
	if (!shooter || attack <= 0 || attack > 30)
		return;
	g_attack_target = target;
	RunAttack(shooter, attack, start, dir, 0);
	g_attack_target = NULL;
}

void Weapon_CommonInfectedAttack(edict_t *ent, edict_t *target)
{
	if (!ent || !target || !ent->client || !target->inuse || !target->takedamage)
		return;
	vec3_t start, dir;
	VectorCopy(ent->s.origin, start);
	start[2] += ent->viewheight;
	VectorSubtract(target->s.origin, start, dir);
	if (VectorNormalize(dir) < 0.01f)
		return;
	G_FireAttackG3(ent, 20, start, dir, target);
}

static void G_FireAttackFx(edict_t *owner, int attack, const vec3_t start, const vec3_t dir, float extra, bool nodamage)
{
	if (!owner || attack <= 0 || attack > 30)
		return;
	g_attack_nodamage = nodamage;
	RunAttack(owner, attack, start, dir, extra);
	g_attack_nodamage = false;
}

void G_InstallAttackHooks(void)
{
	g3hooks.fireAttack = G_FireAttackG3;
	fx::g_fire_attack = G_FireAttackFx;
}

/* om_aimassist (on by default on Android: thumbs aim less finely than a mouse): the shot of a player goes to the chest of
   the hostile character closest to the crosshair when one is near it - within om_aimassist_dist units of the aim line
   (and 10 degrees), in sight, alive. The weapon's own spread still applies afterwards. As the "bullet magnetism" of
   the big mobile shooters: the view itself is not turned. */
static void AimAssist(edict_t *ent, const vec3_t eye, vec3_t ang)
{
	static cvar_t *assist, *dist;
	if (!assist) {
#ifdef __ANDROID__
		assist = gi.cvar("om_aimassist", "1", CVAR_ARCHIVE);
#else
		assist = gi.cvar("om_aimassist", "0", CVAR_ARCHIVE);
#endif
		dist = gi.cvar("om_aimassist_dist", "28", CVAR_ARCHIVE);
	}
	if (!assist->value || !ent->client || DM())
		return;
	vec3_t fwd;
	AngleVectors(ang, fwd, NULL, NULL);
	edict_t *best = NULL;
	float bestoff = 1e9f;
	vec3_t bestpt;
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || e == ent || e->client || !(e->svflags & SVF_MONSTER) || e->health <= 0 || !e->takedamage)
			continue;
		if (om_ai::SameTeam(ent, e))
			continue; /* hostages, allies */
		vec3_t pt, d;
		VectorCopy(e->s.origin, pt);
		pt[2] += (e->mins[2] + e->maxs[2]) * 0.5f + 6; /* the chest */
		VectorSubtract(pt, eye, d);
		float along = DotProduct(d, fwd);
		if (along < 16 || along > 3000)
			continue;
		float len = VectorLength(d);
		float off = sqrtf(fmaxf(len * len - along * along, 0.0f));
		if (off > dist->value + along * 0.01f || along / len < 0.985f) /* ~10 degrees */
			continue;
		if (off >= bestoff)
			continue;
		trace_t tr = gi.trace(eye, NULL, NULL, pt, ent, MASK_SHOT);
		if (tr.fraction < 1.0f && tr.ent != e)
			continue;
		best = e;
		bestoff = off;
		VectorCopy(pt, bestpt);
	}
	if (best) {
		vec3_t d;
		VectorSubtract(bestpt, eye, d);
		vectoangles(d, ang);
	}
}

/* a bot has no view model, so the flash bolt is on the gun in his hand */
static bool BodyMuzzle(edict_t *ent, vec3_t muzzle)
{
	if (!ent->ghoulInst)
		return false;
	int nc = ent->ghoulInst->NumChildren();
	for (int i = 0; i < nc; i++) {
		ghoul::GhoulID bid = 0;
		ghoul::IGhoulInst *ch = ent->ghoulInst->GetChild(i, &bid);
		if (ch && GhoulInstBoltPos(ch, ent->s.origin, ent->s.angles, "flash", muzzle))
			return true;
	}
	return false;
}

void WeaponFire(edict_t *ent, PlayerInventory *inv, int alt)
{
	if (!ent || !ent->client || !inv)
		return;
	int weapon = InvCurWeapon(inv);
	WeaponDesc *wd = PlayerWeaponDesc(weapon);
	if (!wd)
		return;
	uint8_t *wdb = (uint8_t *)wd;
	int a = *(int *)(wdb + (alt ? WDESC_ATTACK_ALT : WDESC_ATTACK_PRI));
	if (a <= 0 || a > 30)
		return;
	gclient_t *c = ent->client;

	vec3_t eye, ang, fwd, dir;
	VectorCopy(ent->s.origin, eye);
	eye[2] += ent->viewheight;
	VectorCopy(c->v_angle, ang);
	if (weapon == WP_SNIPER) {
		ang[PITCH] += c->sniper_offset[0];
		ang[YAW] += c->sniper_offset[1];
		if (ang[PITCH] < -90)
			ang[PITCH] = -90;
	}

	AimAssist(ent, eye, ang);

	float per = *(float *)(wdb + (alt ? WDESC_SPREAD_ALT : WDESC_SPREAD_PRI));
	float mx = *(float *)(wdb + (alt ? WDESC_MAXSPREAD_ALT : WDESC_MAXSPREAD_PRI));
	float s = InvSpread(inv) * per;
	if (s > mx)
		s = mx;
	if (RealisticDamage() || weapon == WP_SNIPER) {
		if (!DM()) {
			if (weapon == WP_SNIPER && c->ps.fov > 60)
				s += 4.5f;
		} else if (weapon == WP_SNIPER) {
			if (c->ps.fov > 60)
				s += 4.5f;
		} else {
			float v2 = DotProduct(ent->velocity, ent->velocity) * 3.75e-5f;
			if (deathmatch->value == 5)
				v2 *= 0.5625f;
			s += v2;
			if (!ent->groundentity)
				s += 3;
		}
	}
	/* the body yaw is already the aim, and the skill offset is the miss. The player
	   movement spread on top of that sent the tracer past the target into a wall. */
	if (Bot_IsBot(ent) && s > 1.0f)
		s = 1.0f;
	if (s > 0)
		for (int i = 0; i < 3; i++)
			ang[i] += gix.flrand(-s, s);
	AngleVectors(ang, fwd, NULL, NULL);
	VectorCopy(fwd, dir);

	vec3_t start, muzzle;
	VectorCopy(eye, start);
	bool fromBody = false;
	/* a pistol does not set the muzzle flag, so a bot's shot stayed on his eyes. The flash
	   bolt is on the gun in his hand either way. */
	if (Bot_IsBot(ent) && BodyMuzzle(ent, muzzle)) {
		fromBody = true;
		VectorCopy(muzzle, start);
	} else if (wd->FiresFromMuzzle()) {
		ghoul::IGhoulInst *vi = InvViewInst(inv);
		if (vi && GhoulInstBoltPos(vi, eye, c->v_angle, "flash", muzzle)) {
			vec3_t d;
			VectorSubtract(muzzle, eye, d);
			float along = DotProduct(d, dir);
			VectorMA(muzzle, -along, dir, start);
		}
	}
	/* OpenMerc (DEVIATIONS): from the muzzle, parallel to the view, a shot passes a character beside the
	   crosshair. Leave the barrel and aim at what the eyes hit. */
	if (fromBody || wd->Converges() || weapon == WP_MPG || weapon == WP_FLAMEGUN) {
		vec3_t end;
		VectorMA(eye, 2048, dir, end);
		trace_t tr = gi.trace(eye, NULL, NULL, end, ent, SHOT_MASK);
		if (tr.fraction > 0.02f) {
			VectorSubtract(tr.endpos, start, dir);
			if (VectorNormalize(dir) < 0.01f)
				AngleVectors(ang, dir, NULL, NULL);
		}
	}

	RunAttack(ent, a, start, dir, 0, weapon == WP_ROCKET && GM_Progression() ? inv->WeaponKickScale() : 1.f);
}

//======================================================================
// equipment (SPEC-782 9)

static bool SoftMaterial(csurface_t *surf)
{
	int mat = surf ? ((unsigned)surf->flags >> 24) : 0;
	static const int soft[] = {2, 3, 4, 5, 9, 10, 11, 12, 13, 25, 26, 27, 33, 34, 36, 40};
	for (int s : soft)
		if (s == mat)
			return true;
	return false;
}

static void grenade_explode(edict_t *self)
{
	if (CinematicRemove(self))
		return;
	vec3_t c;
	VectorCopy(self->s.origin, c);
	c[2] += 10;
	VectorCopy(c, self->s.origin);
	ProjectileExplodeRadius(self, 200, 40, 200, MOD_GRENADE, 0x108000, NULL, "weapons/world/grenadeexplode", 2000, 0.8f,
	                        0.5f, 0.4f);
	Bot_Explosive(self, BOT_EXPLOSIVE_GRENADE, 0); /* G5 */
	G_FreeEdict(self);
}

static void grenade_think(edict_t *self)
{
	if (self->health > 1) {
		self->health--;
		self->nextthink = level.time + FRAMETIME;
		return;
	}
	grenade_explode(self);
}

static void grenade_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (DM() && other && other->client) {
		grenade_explode(self);
		return;
	}
	if (VectorLength(self->velocity) > 10 && !SoftMaterial(surf))
		G_Sound(self, CHAN_AUTO, "Weapons/gren/bounce.wav", 0.6f, ATTN_IDLE);
}

static void ThrowSetup(edict_t *e)
{
	for (int i = 0; i < 3; i++)
		e->avelocity[i] = gix.flrand(-300, 300);
	e->flags |= FL_THROWNEQUIP;
	GhoulSetModel(e, "Items/Projectiles", e->classname[0] == 'g' ? "grenade" : e->classname[0] == 'C' ? "C4" : "flashpak",
	              NULL, 1.0f);
	gi.linkentity(e);
}

int WeaponUseGrenade(edict_t *ent, ItemSlot *slot)
{
	PModel_ThrowUsed(ent); // third-person throw (SPEC-780 16)
	vec3_t fwd, right, up, vel, start;
	AngleVectors(ent->client->v_angle, fwd, right, up);
	VectorScale(fwd, 475, vel);
	/* om_throwprecise (on by default on Android): the middle of the original's random spread, so the throw lands where
	   the touch grenade button's arc shows it (engine cl_touch.c simulates the same flight) */
	static cvar_t *precise;
	if (!precise)
#ifdef __ANDROID__
		precise = gi.cvar("om_throwprecise", "1", CVAR_ARCHIVE);
#else
		precise = gi.cvar("om_throwprecise", "0", CVAR_ARCHIVE);
#endif
	VectorMA(vel, (precise->value && !DM()) ? 0.0f : gix.flrand(-15, 15), right, vel);
	VectorMA(vel, (precise->value && !DM()) ? 325.0f : gix.flrand(300, 350), up, vel);
	VectorAdd(vel, ent->velocity, vel);
	VectorCopy(ent->s.origin, start);
	start[2] += ent->viewheight - 20;
	vec3_t mins = {-2, -2, -3}, maxs = {2, 2, 3};
	edict_t *g = NewProjectile(ent, start, vel, "grenade", MOVETYPE_DANTOUCH, 1, 0.5f, 0.7f, 0, mins, maxs, PROJ_MASK);
	g->health = 21;
	g->touch = grenade_touch;
	g->think = grenade_think;
	g->nextthink = level.time + FRAMETIME;
	ThrowSetup(g);
	Bot_Explosive(g, BOT_EXPLOSIVE_GRENADE, 1); /* G5: announced to bots (SPEC-741 10) */
	G_Sound(ent, CHAN_VOICE, "Weapons/gren/throw.wav", 0.6f, ATTN_NORM);
	return 1;
}

static void c4_explode(edict_t *self)
{
	if (CinematicRemove(self))
		return;
	vec3_t fwd, c;
	AngleVectors(self->s.angles, fwd, NULL, NULL);
	VectorMA(self->s.origin, 10, fwd, c);
	VectorCopy(c, self->s.origin);
	T_RadiusDamageMinMax(self, self->owner, c, 250, 32, 200, NULL, MOD_C4, 0x108000);
	WhiteOut(c, 2500, 0.8f, 0.5f);
	FX_EffectDir(fxn("weapons/world/c4explode"), c, fwd, MULTICAST_PHS);
	G_AlertNoise(0.6f);
	G_ReportNoise(self->owner, c, 1000, 2);
	Bot_Explosive(self, BOT_EXPLOSIVE_C4, 0); /* G5 */
	G_FreeEdict(self);
}

static void c4_think(edict_t *self)
{
	if (++self->count >= 5) {
		c4_explode(self);
		return;
	}
	G_Sound(self, CHAN_AUTO, "Weapons/C4/Beep.wav", 0.6f, ATTN_NORM);
	self->nextthink = level.time + 0.4f;
}

static void c4_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner || self->armed || !plane)
		return;
	if (other != world && other->solid != SOLID_BSP)
		return;
	self->armed = 1;
	G_Sound(self, CHAN_AUTO, "Weapons/C4/c4attch.wav", 0.6f, ATTN_NORM);
	self->gravity = 0;
	VectorClear(self->velocity);
	VectorClear(self->avelocity);
	vectoangles(plane->normal, self->s.angles);
	self->movetype = MOVETYPE_NONE;
}

bool TripMine_Spend(edict_t *ent);
bool TripMine_Throw(edict_t *ent);

int WeaponUseC4(edict_t *ent, ItemSlot *slot)
{
	/* LM is a separate item. The same use callback throws it; a real C4 stays a C4. */
	if (slot && slot->type == IT_LM) {
		if (GM_Progression()) {
			int active = 0;
			for (int i = game.maxclients + 1; i < globals.num_edicts; ++i) {
				edict_t *mine = &g_edicts[i];
				if (mine->inuse && mine->classname && !strcmp(mine->classname, "tripmine") &&
				    ++active >= 32) {
					gi.centerprintf(ent, "LM: TEAM LIMIT 32 ACTIVE MINES");
					return 0;
				}
			}
		}
		PModel_ThrowUsed(ent);
		if (TripMine_Throw(ent)) {
			G_Sound(ent, CHAN_VOICE, "Weapons/gren/throw.wav", 0.6f, ATTN_NORM);
			return 1;
		}
		/* the slot has not been decremented yet; a refund here would add a second LM */
		G_Sound(ent, CHAN_VOICE, "Weapons/C4/Beep.wav", 0.6f, ATTN_NORM);
		return 0;
	}
	PModel_ThrowUsed(ent); // third-person throw (SPEC-780 16)
	vec3_t fwd, right, up, vel, start;
	AngleVectors(ent->client->v_angle, fwd, right, up);
	VectorScale(fwd, 410, vel);
	VectorMA(vel, gix.flrand(-30, 30), right, vel);
	VectorMA(vel, gix.flrand(150, 180), up, vel);
	VectorCopy(ent->s.origin, start);
	start[2] += ent->viewheight;
	vec3_t mins = {-2, -2, -2}, maxs = {2, 2, 2};
	edict_t *c = NewProjectile(ent, start, vel, "C4", MOVETYPE_DANTOUCH, 1, 0, 1, 0, mins, maxs, PROJ_MASK);
	c->health = 100;
	c->touch = c4_touch;
	c->think = c4_think;
	c->nextthink = level.time + 0.5f;
	ThrowSetup(c);
	Bot_Explosive(c, BOT_EXPLOSIVE_C4, 1); /* G5: announced to bots (SPEC-741 10) */
	G_Sound(ent, CHAN_VOICE, "Weapons/gren/throw.wav", 0.6f, ATTN_NORM);
	return 1;
}

static void claymore_fire(edict_t *self)
{
	if (CinematicRemove(self))
		return;
	T_RadiusDamageMinMax(self, self->owner, self->s.origin, 300, 150, 100, NULL, MOD_CLAYMORE, 0x108000);
	FX_Effect(fxn("weapons/world/claymore"), self->s.origin, MULTICAST_PHS);
	G_AlertNoise(0.4f);
	G_FreeEdict(self);
}

static void claymore_think(edict_t *self)
{
	if (!self->armed) {
		self->armed = 1;
		G_Sound(self, CHAN_AUTO, "Weapons/Claymore/Beep.wav", 0.6f, ATTN_NORM);
	}
	self->count++;
	edict_t *list[1024];
	int n = G_RadiusList(self->s.origin, 128, list, 1);
	for (int i = 0; i < n; i++) {
		edict_t *e = list[i];
		if (e == self || e == world)
			continue;
		if (((e->client || (e->svflags & SVF_MONSTER)) && e->health > 0) || (self->count > 200 && e->solid)) {
			claymore_fire(self);
			return;
		}
	}
	self->nextthink = level.time + 0.2f;
}

static void claymore_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (self->bounces)
		return;
	self->bounces = 1;
	G_Sound(self, CHAN_AUTO, "Weapons/C4/c4attch.wav", 0.6f, ATTN_NORM);
}

static void claymore_die(edict_t *self, edict_t *inflictor, edict_t *attacker, int damage, vec3_t point)
{
	self->takedamage = DAMAGE_NO;
	self->think = claymore_fire;
	self->nextthink = level.time + 0.2f;
}

int WeaponUseClaymore(edict_t *ent, ItemSlot *slot)
{
	PModel_ThrowUsed(ent); // third-person throw (SPEC-780 16)
	vec3_t start, vel = {0, 0, 0};
	VectorCopy(ent->s.origin, start);
	start[2] += 24;
	vec3_t mins = {-4, -4, 0}, maxs = {4, 4, 6};
	edict_t *c = NewProjectile(ent, start, vel, "claymore", MOVETYPE_DANTOUCH, 1, 0, 1, 0, mins, maxs, 0x2000081);
	VectorSet(c->s.angles, 270, 90, 90);
	GhoulSetModel(c, "Items/Projectiles", "claymore", NULL, 1.0f);
	c->takedamage = DAMAGE_YES;
	c->health = 1;
	c->die = claymore_die;
	c->touch = claymore_touch;
	c->think = claymore_think;
	c->nextthink = level.time + 3;
	c->flags |= FL_THROWNEQUIP;
	gi.linkentity(c);
	return 1;
}

/* Zombie Survive sentry (TF2-style equipment): place the auto-gun on the
 * floor in front of the player, facing the way they look. */
int WeaponUseTurret(edict_t *ent, ItemSlot *slot)
{
	(void)slot;
	if (SentryToggle(ent))
		return 0; /* keep the item until the placement is confirmed */
	gi.dprintf("Zombie Survive: UseTurret called by %s\n",
	           ent && ent->client ? ent->client->pers.netname : "?");
	PModel_ThrowUsed(ent); /* place animation */
	vec3_t ang = {0, ent->s.angles[YAW], 0}, fwd, at, down;
	AngleVectors(ang, fwd, NULL, NULL);
	VectorMA(ent->s.origin, 72, fwd, at);
	at[2] += 40;
	VectorCopy(at, down);
	down[2] -= 512; /* a ledge below is a fine sentry spot */
	vec3_t tmins = {-14, -14, 0}, tmaxs = {14, 14, 30};
	trace_t tr = gi.trace(at, tmins, tmaxs, down, ent, MASK_SOLID);
	if (tr.fraction >= 1.0f || tr.startsolid) {
		gi.dprintf("Zombie Survive: sentry deploy refused (frac %.2f startsolid %d at %.0f %.0f %.0f)\n",
		           tr.fraction, (int)tr.startsolid, at[0], at[1], at[2]);
		return 0; /* no floor there: keep the item */
	}
	edict_t *t = G_Spawn();
	t->classname = (char *)"misc_generic_gun_auto";
	t->owner = ent; /* its kills pay the deployer */
	VectorCopy(tr.endpos, t->s.origin);
	VectorCopy(ang, t->s.angles);
	extern void ED_CallSpawn(edict_t *);
	ED_CallSpawn(t);
	if (!t->inuse) {
		gi.centerprintf(ent, "NO ROOM FOR THE SENTRY");
		return 0;
	}
	gi.centerprintf(ent, "SENTRY DEPLOYED");
	gi.dprintf("Zombie Survive: %s deployed a sentry (ent %d)\n",
	           ent->client ? ent->client->pers.netname : "?", G_EdictNum(t));
	return 1;
}

static void flashpack_explode(edict_t *self)
{
	if (CinematicRemove(self))
		return;
	vec3_t c;
	VectorCopy(self->s.origin, c);
	c[2] += 15;
	WhiteOut(c, 10000, 0.99f, 0.15f);
	gi.WriteByte(svc_temp_entity);
	gi.WriteByte(20);
	gi.WritePosition(c);
	gi.multicast(c, MULTICAST_PHS);
	T_RadiusDamage(self, self->owner, 20, self, 100, MOD_FIRE, 0);
	Bot_Explosive(self, BOT_EXPLOSIVE_FLASHPACK, 0); /* G5 */
	G_FreeEdict(self);
}

static void flashpack_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (other == self->owner)
		return;
	if (VectorLength(self->velocity) > 10)
		G_Sound(self, CHAN_AUTO, "Weapons/gren/bounce.wav", 0.6f, ATTN_IDLE);
}

int WeaponUseFlashpack(edict_t *ent, ItemSlot *slot)
{
	PModel_ThrowUsed(ent); // third-person throw (SPEC-780 16)
	vec3_t fwd, up, vel, start;
	AngleVectors(ent->client->v_angle, fwd, NULL, up);
	VectorScale(fwd, 400, vel);
	/* om_throwprecise: the middle of the random lift, where the touch item button's arc shows the flash pack landing */
#ifdef __ANDROID__
	cvar_t *precise = gi.cvar("om_throwprecise", "1", CVAR_ARCHIVE);
#else
	cvar_t *precise = gi.cvar("om_throwprecise", "0", CVAR_ARCHIVE);
#endif
	VectorMA(vel, (precise->value && !DM()) ? 300.0f : gix.flrand(200, 400), up, vel);
	VectorCopy(ent->s.origin, start);
	start[2] += ent->viewheight;
	vec3_t mins = {-2, -2, -3}, maxs = {2, 2, 3};
	edict_t *f = NewProjectile(ent, start, vel, "flashpack", MOVETYPE_DANTOUCH, 1, 0.7f, 0.7f, 0, mins, maxs, PROJ_MASK);
	f->health = 100;
	f->touch = flashpack_touch;
	f->think = flashpack_explode;
	f->nextthink = level.time + 1.5f;
	ThrowSetup(f);
	Bot_Explosive(f, BOT_EXPLOSIVE_FLASHPACK, 1); /* G5: announced to bots (SPEC-741 10) */
	G_Sound(ent, CHAN_VOICE, "Weapons/gren/throw.wav", 0.6f, ATTN_NORM);
	return 1;
}

int WeaponUseMedkit(edict_t *ent, ItemSlot *slot)
{
	if (!RealisticDamage()) {
		if (ent->health >= ent->max_health) {
			int id = SP_Id("items", "FULL_HEALTH");
			if (id >= 0)
				gix.SP_Print(ent, id);
			return 0;
		}
		ent->health += 25;
		if (ent->health > ent->max_health)
			ent->health = ent->max_health;
	}
	ent->client->legslow = 0;
	G_Sound(ent, CHAN_ITEM, "dm/healthpu.wav", 1, ATTN_IDLE);
	return 1;
}

int WeaponGoggles(edict_t *ent, ItemSlot *slot)
{
	if (slot && slot->state == 1) {
		ent->client->goggles = 1;
		G_Sound(ent, CHAN_VOICE, "Weapons/Goggles/on.wav", 0.6f, ATTN_IDLE);
	} else {
		ent->client->goggles = 0;
		if (!game.cinematic)
			G_Sound(ent, CHAN_VOICE, "Weapons/Goggles/off.wav", 0.6f, ATTN_IDLE);
	}
	return 1;
}

//===========================================================================================================
// Trip mine on the plastid model. A thrown charge goes thrown, stuck, arming, armed, tripped, explode, destroyed.
// Arm time, beam length, blast radius and damage come from cvars. The beam starts at the C4_FLASH lens, not the
// entity origin. Map plastids stay pickups. Every second one, in spawn order, is a tripmine instead of a plastid:
// the 2nd, 4th, 6th. One plastid on a map stays a plastid. A mine pickup is the same model. The only difference
// on the ground is the lamp: the bright flare frame is held and the sprite blinks blue. Walking into one takes
// it as its own item, LM, with the plastid icon. It is not a C4 charge. They are not stuck and not armed. The
// laser exists only after that charge is thrown. A thrown mine sticks on any world face, wall, ceiling or
// slope, when that face is one plane under the whole brick and the brick's own body fits there (not into
// the wall). No extra gap is required. If that check fails, the mine is not placed at all:
// the thrown charge is removed and that LM goes back to the player. It does not bounce onto a later face.
// An explosion sets off every other thrown mine whose origin is inside the blast radius.
// The armed beam is drawn by the
// client every frame from this bit (cl_sof.c, same value). skinnum is only the trace limit.
// The beam stops on the next surface, however far that is. Width stays fixed.
// The breathe is there, and the beam stays at least 40% transparent.
static const int MINE_LASER_FX = 0x00800000;
static const float MINE_BEAM_REACH = 32767.0f;

enum {
	MINE_THROWN = 0,
	MINE_STUCK = 1,
	MINE_ARMING = 2,
	MINE_ARMED = 3,
	MINE_TRIPPED = 4,
	MINE_BOOM = 5,
	MINE_WAIT = 6
};

static cvar_t *mine_arm, *mine_len, *mine_radius, *mine_damage, *mine_delay;
static int mine_replaced, mine_kept;
static bool mine_tested;
static edict_t *mine_pickups[64];
static int mine_npick;
static int mine_carry[64];
static bool mine_grabbed;
static ghoul::IGhoulObject *mine_lamp_obj;
static ghoul::GhoulID mine_lamp_skin;
static bool mine_lamp_logged;
static ghoul::IGhoulObject *mine_lamp_partobj;
static ghoul::GhoulID mine_lamp_part;
static float mine_lamp_hold = -1.0f;
static edict_t *mine_lamp_keep;
static edict_t *mine_lamp_who;
static edict_t *mine_lamp_look;
static int mine_lamp_corner;
static edict_t *mine_plant_who;
static edict_t *mine_aim_who;
static int mine_throw_why;
static vec3_t mine_throw_pos;
static vec3_t mine_throw_n;
static edict_t *mine_plant_look;
static edict_t *mine_plant_good;
static edict_t *mine_plant_bad;
static int mine_plant_phase;
static int mine_plant_shot;
static int mine_plant_noted;
static vec3_t mine_plant_point;
static vec3_t mine_plant_normal;
static edict_t *mine_chain_who;
static edict_t *mine_chain_tight;
static edict_t *mine_chain_flat;
static edict_t *mine_chain_a;
static edict_t *mine_chain_b;
static edict_t *mine_chain_c;
static int mine_chain_phase;
static int mine_chain_fit_found;
static float mine_fit_span;
static float mine_fit_margin;

static int MineClientSlot(edict_t *who)
{
	if (!who || !who->client)
		return -1;
	int n = (int)(who - g_edicts);
	if (n < 1 || n >= 64)
		return -1;
	return n;
}

bool TripMine_IsPickup(edict_t *ent)
{
	if (!ent)
		return false;
	for (int i = 0; i < mine_npick; i++)
		if (mine_pickups[i] == ent)
			return true;
	return false;
}

void TripMine_NoteCarry(edict_t *who, int n)
{
	int s = MineClientSlot(who);
	if (s < 0)
		return;
	if (n < 1)
		n = 1;
	mine_carry[s] += n;
	gi.dprintf("OMMINE took slot %d hp %d carry %d\n", s, who->health, mine_carry[s]);
}

bool TripMine_Spend(edict_t *who)
{
	int s = MineClientSlot(who);
	if (s < 0 || mine_carry[s] <= 0)
		return false;
	mine_carry[s]--;
	gi.dprintf("OMMINE spend slot %d left %d hp %d\n", s, mine_carry[s], who->health);
	return true;
}

int TripMine_CarryCount(edict_t *who)
{
	int s = MineClientSlot(who);
	return s < 0 ? 0 : mine_carry[s];
}

static void (*mine_item_touch)(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf);

/* The plastid's own Touch_Item. A taken charge is counted only when the item actually goes away and the
   player is not hurt. A second call on an already taken item must not grant another charge. */
static void tripmine_pickup_touch(edict_t *ent, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	if (!ent || !other || !other->client)
		return;
	if (!ent->inuse || (ent->svflags & SVF_NOCLIENT) || ent->solid == SOLID_NOT || ent->touch != tripmine_pickup_touch)
		return;
	int n = ent->itemcount > 0 ? ent->itemcount : 1;
	int hp0 = other->health;
	/* The map object is still item_equip_c4. For this touch only, the shared def grants LM instead of C4. */
	gitem_t *it = ent->item;
	int saved_value = 0;
	const char *saved_msg = NULL;
	if (it) {
		saved_value = it->value;
		saved_msg = it->msg_pickup;
		it->value = IT_LM;
		it->msg_pickup = NULL;
	}
	if (mine_item_touch)
		mine_item_touch(ent, other, plane, surf);
	if (it) {
		it->value = saved_value;
		it->msg_pickup = saved_msg;
	}
	bool taken = !ent->inuse || (ent->svflags & SVF_NOCLIENT) || ent->solid == SOLID_NOT ||
	             ent->touch != tripmine_pickup_touch;
	if (taken && other->health == hp0)
		TripMine_NoteCarry(other, n);
}

static void MineCvars(void)
{
	if (mine_arm)
		return;
	mine_arm = gi.cvar("om_mine_arm", "1.5", 0);
	mine_len = gi.cvar("om_mine_len", "384", 0); /* kept, no longer cuts the beam */
	(void)mine_len;
	mine_radius = gi.cvar("om_mine_radius", "180", 0);
	mine_damage = gi.cvar("om_mine_damage", "140", 0);
	mine_delay = gi.cvar("om_mine_delay", "0.3", 0);
	gi.soundindex("Weapons/C4/Beep.wav");
	gi.soundindex("Weapons/C4/c4attch.wav");
}

static float MineNum(cvar_t *c, float least)
{
	float v = c ? c->value : least;
	if (v < least)
		v = least;
	return v;
}

static void MineSay(edict_t *self, const char *what)
{
	int n = (self && g_edicts) ? (int)(self - g_edicts) : 0;
	gi.dprintf("OMMINE %d %s\n", n, what);
	gi.bprintf(PRINT_HIGH, "OMMINE %d %s\n", n, what);
}

static void mine_think(edict_t *self);
static void mine_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf);

static void MineFace(edict_t *self, vec3_t out)
{
	/* FLASH mesh face in C4.ghb, scaled with the pickup (1.75). Local +X is the entity forward. */
	vec3_t f, r, u, l;
	AngleVectors(self->s.angles, f, r, u);
	VectorNegate(r, l);
	const float lx = 2.17f * 1.75f, ly = 0.07f * 1.75f, lz = 0.90f * 1.75f;
	for (int i = 0; i < 3; i++)
		out[i] = self->s.origin[i] + lx * f[i] + ly * l[i] + lz * u[i];
}

static void MineLens(edict_t *self, vec3_t out)
{
	/* the beam starts on the mesh face, not on the FLASH bolt */
	MineFace(self, out);
	if (self->style)
		return;
	vec3_t face, bolt;
	MineFace(self, face);
	bool got = GhoulBoltPos(self, "FLASH", bolt);
	if (!got)
		gi.dprintf("OMMINE bolt missing\n");
	gi.dprintf("OMMINE %d start %.1f %.1f %.1f face %.1f %.1f %.1f bolt %.1f %.1f %.1f dface %.1f %.1f %.1f dbolt %.1f %.1f %.1f\n",
	           (int)(self - g_edicts), out[0], out[1], out[2], face[0], face[1], face[2],
	           got ? bolt[0] : 0.f, got ? bolt[1] : 0.f, got ? bolt[2] : 0.f, out[0] - face[0], out[1] - face[1],
	           out[2] - face[2], got ? out[0] - bolt[0] : 0.f, got ? out[1] - bolt[1] : 0.f,
	           got ? out[2] - bolt[2] : 0.f);
}

static void MineArmClock(edict_t *self)
{
	self->count = MINE_ARMING;
	self->timestamp = level.time;
	self->delay = level.time;
	gi.dprintf("OMMINE %d armclock %.3f\n", (int)(self - g_edicts), level.time);
}

/* om_worldseen increments in SCR_EndLoadingPlaque, when OMLOADTIME is printed. */
static int mine_seen_base;
static int mine_phase;
static int mine_phase_frame;
static edict_t *mine_focus;

static int MineWorldSeen(void)
{
	cvar_t *c = gi.cvar("om_worldseen", "0", 0);
	return c ? (int)c->value : 0;
}

static bool MineProof(void)
{
	cvar_t *c = gi.cvar("om_mineproof", "0", 0);
	return c && c->value != 0;
}

static edict_t *MineLivePlayer(void)
{
	for (int i = 1; i <= game.maxclients; i++) {
		edict_t *p = g_edicts + i;
		if (!p->inuse || !p->client || p->health <= 0)
			continue;
		if (p->client->resp.spectator)
			continue;
		return p;
	}
	return NULL;
}

/* local ghoul point to world offset. Model +Y is left, which is -right. */
static void MineLocalToWorld(const vec3_t angles, float lx, float ly, float lz, vec3_t out)
{
	vec3_t f, r, u, l;
	AngleVectors(angles, f, r, u);
	VectorNegate(r, l);
	for (int k = 0; k < 3; k++)
		out[k] = lx * f[k] + ly * l[k] + lz * u[k];
}

/* Plastid bounds at the thrown scale. A wild ghoul box falls back to the mesh we measured. */
static void MineBounds(edict_t *self, float bmin[3], float bmax[3])
{
	VectorSet(bmin, -0.73f * 1.75f, -6.49f * 1.75f, -6.12f * 1.75f);
	VectorSet(bmax, 9.12f * 1.75f, 6.63f * 1.75f, 7.49f * 1.75f);
	if (!self || !self->ghoulInst)
		return;
	ghoul::Matrix4 root;
	float mn[3], mx[3];
	memset(&root, 0, sizeof(root));
	root.m[0][0] = root.m[1][1] = root.m[2][2] = root.m[3][3] = 1;
	root.flags = 1;
	VectorClear(mn);
	VectorClear(mx);
	self->ghoulInst->GetBounds(level.time, &root, mn, mx, 0, false);
	float dx = mx[0] - mn[0], dy = mx[1] - mn[1], dz = mx[2] - mn[2];
	if (dx > 4.0f && dx < 48.0f && dy > 4.0f && dy < 48.0f && dz > 4.0f && dz < 48.0f) {
		VectorCopy(mn, bmin);
		VectorCopy(mx, bmax);
	}
}

/* How far the origin must move along the normal so the mesh sits just outside the face. */
static float MinePush(const vec3_t angles, const vec3_t normal, const float bmin[3], const float bmax[3])
{
	float minAlong = 1e9f;
	for (int ix = 0; ix < 2; ix++) {
		for (int iy = 0; iy < 2; iy++) {
			for (int iz = 0; iz < 2; iz++) {
				vec3_t w;
				MineLocalToWorld(angles, ix ? bmax[0] : bmin[0], iy ? bmax[1] : bmin[1], iz ? bmax[2] : bmin[2],
				                 w);
				float along = DotProduct(w, normal);
				if (along < minAlong)
					minAlong = along;
			}
		}
	}
	vec3_t centre;
	MineLocalToWorld(angles, (bmin[0] + bmax[0]) * 0.5f, (bmin[1] + bmax[1]) * 0.5f, (bmin[2] + bmax[2]) * 0.5f,
	                 centre);
	float push = 1.0f - minAlong;
	float D = push + DotProduct(centre, normal);
	if (D <= 1.0f)
		push += 1.05f - D;
	return push;
}

/* Sit the mesh outside the brush. D is the bounds centre's distance from the surface along the normal. */
static void MineSeat(edict_t *self, const vec3_t normal, const vec3_t point)
{
	float bmin[3], bmax[3];
	MineBounds(self, bmin, bmax);
	VectorCopy(normal, self->movedir);
	vectoangles(normal, self->s.angles);
	float push = MinePush(self->s.angles, normal, bmin, bmax);
	vec3_t centre;
	MineLocalToWorld(self->s.angles, (bmin[0] + bmax[0]) * 0.5f, (bmin[1] + bmax[1]) * 0.5f,
	                 (bmin[2] + bmax[2]) * 0.5f, centre);
	float D = push + DotProduct(centre, normal);
	VectorMA(point, push, normal, self->s.origin);
	VectorCopy(point, self->pos1);
	VectorMA(self->s.origin, 1.0f, centre, self->pos2);
	gi.dprintf("OMMINE %d model inst=1 path=Items/Projectiles/c4 scale=1.75 outside=%.2f\n", (int)(self - g_edicts),
	           D);
}

static void MineLook(edict_t *p, edict_t *mine)
{
	vec3_t spot, dir, ang, side, axis, lens, far, tip, span;
	float vh = (p->viewheight > 0) ? p->viewheight : 22.0f;
	/* In the corridor, just off the beam, looking at the surface it hits.
	   A wider offset left the room and the mine was not in the snapshot, so nothing drew. */
	MineFace(mine, lens);
	VectorMA(lens, MINE_BEAM_REACH, mine->movedir, far);
	trace_t wall = gi.trace(lens, vec3_origin, vec3_origin, far, mine, MASK_SOLID);
	VectorCopy(wall.fraction < 1.0f ? wall.endpos : lens, tip);
	VectorSubtract(tip, lens, span);
	float reach = VectorLength(span);
	if (reach < 48.0f)
		VectorMA(lens, 48.0f, mine->movedir, tip);
	VectorSet(axis, 0, 0, 1);
	if (fabsf(mine->movedir[2]) > 0.7f)
		VectorSet(axis, 1, 0, 0);
	CrossProduct(mine->movedir, axis, side);
	VectorNormalize(side);
	/* A seat in the corridor that can see both the mine and the surface the beam hits.
	   The fixed seat looked into a pillar, so the contact was hidden. */
	{
		static int picked;
		static float pa, ps, pu;
		float alongs[6] = {48.0f, 120.0f, 200.0f, 320.0f, 460.0f, 80.0f};
		float sides[8] = {56.0f, -56.0f, 96.0f, -96.0f, 140.0f, -140.0f, 36.0f, -36.0f};
		float ups[3] = {18.0f, 48.0f, 8.0f};
		if (!picked) {
			float best = -1.0f;
			for (int ia = 0; ia < 6; ia++) {
				if (alongs[ia] > 220.0f)
					continue;
				for (int is = 0; is < 8; is++) {
					if (fabsf(sides[is]) < 48.0f)
						continue;
					for (int iu = 0; iu < 3; iu++) {
						vec3_t eye, gap;
						VectorMA(lens, alongs[ia], mine->movedir, eye);
						VectorMA(eye, sides[is], side, eye);
						eye[2] += ups[iu];
						trace_t to_tip = gi.trace(eye, vec3_origin, vec3_origin, tip, mine, MASK_SOLID);
						VectorSubtract(tip, to_tip.endpos, gap);
						trace_t to_lens = gi.trace(eye, vec3_origin, vec3_origin, lens, mine, MASK_SOLID);
						if (VectorLength(gap) >= 24.0f || to_lens.fraction <= 0.85f)
							continue;
						/* Prefer a side view near the mine, so the mine stays in the snapshot. */
						float score = 1000.0f - fabsf(fabsf(sides[is]) - 96.0f) - alongs[ia] * 0.15f;
						if (score > best) {
							best = score;
							pa = alongs[ia];
							ps = sides[is];
							pu = ups[iu];
						}
					}
				}
			}
			if (best < 0.0f) {
				pa = 80.0f;
				ps = 64.0f;
				pu = 0.0f;
				gi.dprintf("OMMINE cam fallback\n");
			} else
				gi.dprintf("OMMINE cam along %.0f side %.0f up %.0f\n", pa, ps, pu);
			picked = 1;
		}
		VectorMA(lens, pa, mine->movedir, spot);
		VectorMA(spot, ps, side, spot);
		spot[2] += pu;
	}
	spot[2] -= vh;
	p->movetype = MOVETYPE_NOCLIP;
	VectorCopy(spot, p->s.origin);
	VectorClear(p->velocity);
	/* spot is the feet; the eye is one viewheight above it */
	{
		vec3_t eye;
		VectorCopy(spot, eye);
		eye[2] += vh;
		VectorSubtract(tip, eye, dir);
	}
	vectoangles(dir, ang);
	p->s.angles[YAW] = ang[YAW];
	p->s.angles[PITCH] = ang[PITCH];
	p->client->ps.pmove.delta_angles[YAW] = (short)ANGLE2SHORT(ang[YAW] - p->client->resp.cmd_angles[YAW]);
	p->client->ps.pmove.delta_angles[PITCH] = (short)ANGLE2SHORT(ang[PITCH] - p->client->resp.cmd_angles[PITCH]);
	p->client->ps.pmove.delta_angles[ROLL] = (short)ANGLE2SHORT(0.0f - p->client->resp.cmd_angles[ROLL]);
	p->client->ps.viewangles[YAW] = ang[YAW];
	p->client->ps.viewangles[PITCH] = ang[PITCH];
	p->client->ps.viewangles[ROLL] = 0;
	VectorCopy(p->client->ps.viewangles, p->client->v_angle);
	VectorClear(p->client->kick_angles);
	if (p->client->spawnprotect_time > level.time)
		p->client->spawnprotect_time = 0;
	/* the local camera follows the playerstate, which pmove has already written this frame */
	for (int i = 0; i < 3; i++)
		p->client->ps.pmove.origin[i] = (short)(p->s.origin[i] * 8);
	p->client->ps.pmove.pm_type = PM_FREEZE;
	p->client->ps.pmove.pm_flags |= 0x80;
	gi.linkentity(p);
}

/* Feet near a pickup, eye on the brick. corner walks around it so one view is not a wall. */
static void MineLookAt(edict_t *p, const vec3_t target, int corner)
{
	static const float ox[4] = {48.0f, -48.0f, 48.0f, -48.0f};
	static const float oy[4] = {32.0f, 32.0f, -32.0f, -32.0f};
	vec3_t spot, eye, dir, ang;
	float vh = (p->viewheight > 0) ? p->viewheight : 22.0f;
	int c = corner & 3;
	spot[0] = target[0] + ox[c];
	spot[1] = target[1] + oy[c];
	spot[2] = target[2] + 36.0f - vh;
	p->movetype = MOVETYPE_NOCLIP;
	VectorCopy(spot, p->s.origin);
	VectorClear(p->velocity);
	VectorCopy(spot, eye);
	eye[2] += vh;
	VectorSubtract(target, eye, dir);
	dir[2] += 8.0f;
	vectoangles(dir, ang);
	p->s.angles[YAW] = ang[YAW];
	p->s.angles[PITCH] = ang[PITCH];
	p->client->ps.pmove.delta_angles[YAW] = (short)ANGLE2SHORT(ang[YAW] - p->client->resp.cmd_angles[YAW]);
	p->client->ps.pmove.delta_angles[PITCH] = (short)ANGLE2SHORT(ang[PITCH] - p->client->resp.cmd_angles[PITCH]);
	p->client->ps.pmove.delta_angles[ROLL] = (short)ANGLE2SHORT(0.0f - p->client->resp.cmd_angles[ROLL]);
	p->client->ps.viewangles[YAW] = ang[YAW];
	p->client->ps.viewangles[PITCH] = ang[PITCH];
	p->client->ps.viewangles[ROLL] = 0;
	VectorCopy(p->client->ps.viewangles, p->client->v_angle);
	VectorClear(p->client->kick_angles);
	for (int i = 0; i < 3; i++)
		p->client->ps.pmove.origin[i] = (short)(p->s.origin[i] * 8);
	gi.linkentity(p);
}

/* Called at the end of ClientThink, after pmove, so the listen camera is the mine and not the spawn. */
void TripMine_HoldView(edict_t *ent)
{
	if (mine_plant_look && (!mine_plant_look->inuse || !mine_plant_look->classname ||
	                        strcmp(mine_plant_look->classname, "tripmine")))
		mine_plant_look = NULL;
	if (mine_plant_look && ent == mine_plant_who && ent->client)
		MineLook(ent, mine_plant_look);
	if (mine_lamp_look && ent == mine_lamp_who && ent->client)
		MineLookAt(ent, mine_lamp_look->s.origin, mine_lamp_corner);
	if (!MineProof() || !mine_focus || mine_phase < 1 || mine_phase > 4)
		return;
	if (!ent || !ent->client || ent != MineLivePlayer())
		return;
	MineLook(ent, mine_focus);
}

static void MineStuffShot(edict_t *p, const char *text)
{
	if (!p)
		return;
	gi.WriteByte(svc_stufftext);
	gi.WriteString(text);
	gi.unicast(p, true);
}

static void MineArmWaiting(void)
{
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || !e->classname || strcmp(e->classname, "tripmine"))
			continue;
		if (e->count != MINE_WAIT)
			continue;
		MineArmClock(e);
		MineSay(e, "arming");
	}
}

/* Map mines wait here until the loading plaque is gone. With om_mineproof, one of them is shown first. */
static void MineWaitThink(edict_t *self)
{
	if (MineWorldSeen() == mine_seen_base)
		return;
	if (!MineProof()) {
		if (mine_phase < 3) {
			mine_phase = 3;
			MineArmWaiting();
		}
		return;
	}
	if (mine_phase == 0) {
		edict_t *p = MineLivePlayer();
		if (!p)
			return;
		mine_focus = self;
		MineLook(p, self);
		MineStuffShot(p, "cl_predict 0\n");
		MineStuffShot(p, va("omlook %.2f %.2f\n", p->client->ps.viewangles[YAW], p->client->ps.viewangles[PITCH]));
		gi.dprintf("OMMINE %d seen\n", (int)(self - g_edicts));
		gi.dprintf("OMMINE %d eye %.0f %.0f %.0f mine %.0f %.0f %.0f yaw %.0f pitch %.0f\n", (int)(self - g_edicts),
		           p->s.origin[0], p->s.origin[1], p->s.origin[2] + ((p->viewheight > 0) ? p->viewheight : 22),
		           self->s.origin[0], self->s.origin[1], self->s.origin[2], p->client->ps.viewangles[YAW],
		           p->client->ps.viewangles[PITCH]);
		mine_phase = 1;
		mine_phase_frame = level.framenum;
		return;
	}
	if (mine_focus != self)
		return;
	edict_t *p = MineLivePlayer();
	MineLook(p, self);
	if (mine_phase == 1 && level.framenum > mine_phase_frame + 2) {
		gi.cvar_set("om_shotack", "");
		MineStuffShot(p, "omshot mine_unarmed\n");
		mine_phase = 2;
		return;
	}
	if (mine_phase == 2) {
		cvar_t *ack = gi.cvar("om_shotack", "", 0);
		if (ack && ack->string[0] && !strcmp(ack->string, "mine_unarmed")) {
			MineArmWaiting();
			mine_phase = 3;
		}
	}
}

static void MineStick(edict_t *self, const vec3_t normal, const vec3_t point, bool hold)
{
	VectorClear(self->velocity);
	VectorClear(self->avelocity);
	self->gravity = 0;
	self->movetype = MOVETYPE_NONE;
	self->solid = SOLID_NOT;
	/* the beam trace skips an entity's owner, so the thrower is kept on activator and owner is cleared */
	if (!self->activator)
		self->activator = self->owner;
	self->owner = NULL;
	if (!self->ghoulInst) {
		self->count = MINE_STUCK;
		self->think = NULL;
		self->nextthink = 0;
		gi.linkentity(self);
		return;
	}
	MineSeat(self, normal, point);
	self->count = MINE_STUCK;
	MineSay(self, "stuck");
	if (hold)
		self->count = MINE_WAIT;
	else {
		MineArmClock(self);
		MineSay(self, "arming");
	}
	G_Sound(self, CHAN_AUTO, "Weapons/C4/c4attch.wav", 0.6f, ATTN_NORM);
	self->think = mine_think;
	self->nextthink = level.time + 0.1f;
	gi.linkentity(self);
}

static bool MineSurface(const vec3_t from, edict_t *skip, vec3_t normal, vec3_t point)
{
	static const float dir[6][3] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
	vec3_t start;
	VectorCopy(from, start);
	start[2] += 8;
	for (int i = 0; i < 6; i++) {
		vec3_t end;
		VectorMA(start, 64, dir[i], end);
		trace_t tr = gi.trace(start, vec3_origin, vec3_origin, end, skip, MASK_SOLID);
		if (tr.fraction < 1.0f && tr.ent == g_edicts) {
			VectorCopy(tr.plane.normal, normal);
			VectorCopy(tr.endpos, point);
			return true;
		}
	}
	return false;
}

static void MineFinish(edict_t *self)
{
	vec3_t at;
	VectorCopy(self->s.origin, at);
	float rad = MineNum(mine_radius, 16);
	float dmg = MineNum(mine_damage, 1);
	edict_t *who = self->enemy;
	int hp0 = (who && who->inuse) ? who->health : 0;
	const char *nm = (who && who->client) ? who->client->pers.netname : (who && who->classname ? who->classname : "-");
	edict_t *attacker = self->activator ? self->activator : self;
	self->count = MINE_BOOM;
	MineSay(self, "explode");
	T_RadiusDamageMinMax(self, attacker, at, dmg, dmg * 0.25f, rad, NULL, MOD_C4, 0x108000);
	if (who && who->inuse)
		gi.dprintf("OMMINE %d damage %s %d -> %d\n", (int)(self - g_edicts), nm, hp0, who->health);
	else
		gi.dprintf("OMMINE %d damage none\n", (int)(self - g_edicts));
	gi.bprintf(PRINT_HIGH, "OMMINE %d damage %s %d -> %d\n", (int)(self - g_edicts), nm, hp0,
	           (who && who->inuse) ? who->health : hp0);
	/* Other mines inside this blast go off too. Collected first: finishing one frees it. */
	{
		edict_t *near[32];
		int nn = 0;
		int n = globals.num_edicts;
		for (int i = 1; i < n; i++) {
			edict_t *e = &g_edicts[i];
			if (!e->inuse || e == self || e->count == MINE_BOOM)
				continue;
			if (!e->classname || strcmp(e->classname, "tripmine"))
				continue;
			vec3_t delta;
			VectorSubtract(e->s.origin, at, delta);
			float dist = VectorLength(delta);
			if (dist > rad)
				continue;
			gi.dprintf("OMMINE %d chain %d dist %.0f\n", (int)(self - g_edicts), (int)(e - g_edicts), dist);
			if (nn < 32)
				near[nn++] = e;
		}
		for (int i = 0; i < nn; i++) {
			if (near[i]->inuse && near[i]->count != MINE_BOOM)
				MineFinish(near[i]);
		}
	}
	FX_EffectDir(fxn("weapons/world/c4explode"), at, self->movedir, MULTICAST_PHS);
	fx::GroundFlash(at, self);
	WhiteOut(at, rad, 0.8f, 0.5f);
	fx::ShakeTick(at, dmg, rad, 30);
	MineSay(self, "destroyed");
	G_FreeEdict(self);
}

static bool MineHits(edict_t *self, edict_t *other)
{
	if (!other || other == self || other == world || other == g_edicts)
		return false;
	if (other->client || (other->svflags & SVF_MONSTER) || other->takedamage)
		return true;
	return other->solid == SOLID_BBOX;
}

/* The beam segment against the body's box. A trace that names the player while its
   end sits on the wall does not count: the box has to actually cross the segment. */
bool G_SegmentHitsBox(const vec3_t start, const vec3_t end, const edict_t *e)
{
	float t0 = 0.0f, t1 = 1.0f;
	for (int i = 0; i < 3; i++) {
		float b0 = e->s.origin[i] + e->mins[i];
		float b1 = e->s.origin[i] + e->maxs[i];
		float d = end[i] - start[i];
		if (fabsf(d) < 0.001f) {
			if (start[i] < b0 || start[i] > b1)
				return false;
			continue;
		}
		float inv = 1.0f / d;
		float ta = (b0 - start[i]) * inv;
		float tb = (b1 - start[i]) * inv;
		if (ta > tb) {
			float s = ta;
			ta = tb;
			tb = s;
		}
		if (ta > t0)
			t0 = ta;
		if (tb < t1)
			t1 = tb;
		if (t0 > t1)
			return false;
	}
	return true;
}

static edict_t *MineBeamBody(edict_t *self, const vec3_t lens, const vec3_t tip)
{
	int n = globals.num_edicts;
	for (int i = 1; i < n; i++) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || !MineHits(self, e))
			continue;
		if (G_SegmentHitsBox(lens, tip, e))
			return e;
	}
	return NULL;
}

static void mine_think(edict_t *self)
{
	MineCvars();
	if (self->count == MINE_THROWN || self->count == MINE_WAIT) {
		if (self->count == MINE_WAIT)
			MineWaitThink(self);
		self->nextthink = level.time + 0.1f;
		return;
	}
	if (self->count == MINE_ARMING) {
		bool on = ((int)(level.time * 10)) & 1;
		if (self->ghoulInst)
			self->ghoulInst->SetTintAll(1, on ? 0.15f : 1, on ? 0.15f : 1, 1);
		if (level.time >= self->delay) {
			G_Sound(self, CHAN_AUTO, "Weapons/C4/Beep.wav", 0.6f, ATTN_NORM);
			MineSay(self, "blink");
			self->delay = level.time + 0.25f;
		}
		if (level.time - self->timestamp >= MineNum(mine_arm, 0.05f)) {
			if (self->ghoulInst)
				self->ghoulInst->SetTintAll(1, 1, 1, 1);
			self->count = MINE_ARMED;
			self->style = 0;
			gi.dprintf("OMMINE %d armed %.3f\n", (int)(self - g_edicts), level.time);
			MineSay(self, "armed");
		}
		self->nextthink = level.time + 0.1f;
		return;
	}
	if (self->count == MINE_ARMED) {
		vec3_t lens, end;
		MineLens(self, lens);
		float len = MINE_BEAM_REACH;
		VectorMA(lens, len, self->movedir, end);
		/* The picture stops on the next solid surface. A player clip is not that surface. */
		trace_t tr = gi.trace(lens, vec3_origin, vec3_origin, end, self, MASK_SOLID);
		vec3_t tip;
		VectorCopy(tr.fraction < 1 ? tr.endpos : end, tip);
		/* The client draws this every frame and stops on the same kind of surface. */
		self->s.renderfx |= MINE_LASER_FX;
		self->s.skinnum = (int)len;
		if (!self->style) {
			self->style = 1;
			vec3_t span;
			VectorSubtract(tip, lens, span);
			gi.dprintf("OMMINE %d beam %.0f %.0f %.0f -> %.0f %.0f %.0f hit %.0f frac %.3f\n",
			           (int)(self - g_edicts), lens[0], lens[1], lens[2], tip[0], tip[1], tip[2],
			           VectorLength(span), tr.fraction);
			gi.bprintf(PRINT_HIGH, "OMMINE %d beam\n", (int)(self - g_edicts));
			trace_t body = gi.trace(lens, vec3_origin, vec3_origin, tip, self, MASK_PLAYERSOLID);
			int bn = (body.ent && g_edicts) ? (int)(body.ent - g_edicts) : -1;
			gi.dprintf("OMMINE %d trace ent %d solid %d ss %d frac %.3f end %.0f %.0f %.0f\n",
			           (int)(self - g_edicts), bn, (body.ent ? body.ent->solid : -1), body.startsolid ? 1 : 0,
			           body.fraction, body.endpos[0], body.endpos[1], body.endpos[2]);
			edict_t *who = MineLivePlayer();
			if (who)
				gi.dprintf("OMMINE %d player %.0f %.0f %.0f mins %.0f %.0f %.0f maxs %.0f %.0f %.0f\n",
				           (int)(self - g_edicts), who->s.origin[0], who->s.origin[1], who->s.origin[2],
				           who->mins[0], who->mins[1], who->mins[2], who->maxs[0], who->maxs[1], who->maxs[2]);
			if (MineProof() && self == mine_focus && mine_phase == 3)
				mine_phase_frame = level.framenum;
		}
		if (MineProof() && self == mine_focus && mine_phase == 3 && mine_phase_frame &&
		    level.framenum > mine_phase_frame + 1) {
			MineStuffShot(MineLivePlayer(), "omshot mine_armed\n");
			mine_phase = 4;
		} else if (self->style == 1 && self->activator && self->activator->client &&
		           gi.cvar("om_minetest", "0", 0)->value) {
			/* the test only: put that client's body on the beam so the same test can trip it */
			self->style = 2;
			vec3_t spot;
			VectorAdd(lens, tip, spot);
			VectorScale(spot, 0.5f, spot);
			spot[2] -= 8;
			VectorCopy(spot, self->activator->s.origin);
			VectorClear(self->activator->velocity);
			gi.linkentity(self->activator);
			gi.dprintf("OMMINE %d test cross %.0f %.0f %.0f\n", (int)(self - g_edicts), self->activator->s.origin[0],
			           self->activator->s.origin[1], self->activator->s.origin[2]);
		}
		edict_t *hit = MineBeamBody(self, lens, tip);
		if (hit) {
			self->enemy = hit;
			self->count = MINE_TRIPPED;
			self->timestamp = level.time;
			const char *nm = hit->client ? hit->client->pers.netname : (hit->classname ? hit->classname : "?");
			gi.dprintf("OMMINE %d tripped %s\n", (int)(self - g_edicts), nm);
			gi.bprintf(PRINT_HIGH, "OMMINE %d tripped %s\n", (int)(self - g_edicts), nm);
		}
		self->nextthink = level.time + 0.05f;
		return;
	}
	if (self->count == MINE_TRIPPED) {
		if (level.time - self->timestamp >= MineNum(mine_delay, 0.05f))
			MineFinish(self);
		else
			self->nextthink = level.time + 0.05f;
	}
}

/* 0 the body fits. 2 it does not. extra is air past the body; the plant passes 0. */
static int MineClear(edict_t *self, const vec3_t normal, const vec3_t point, float extra)
{
	float bmin[3], bmax[3];
	MineBounds(self, bmin, bmax);
	float dx = bmax[0] - bmin[0], dy = bmax[1] - bmin[1], dz = bmax[2] - bmin[2];
	float span = dx;
	if (dy > span)
		span = dy;
	if (dz > span)
		span = dz;
	if (span < 8.0f)
		span = 24.0f;
	if (extra < 0.0f)
		extra = 0.0f;
	mine_fit_span = span;
	mine_fit_margin = extra;
	vec3_t angles;
	vectoangles(normal, angles);
	float push = MinePush(angles, normal, bmin, bmax);
	vec3_t origin, centre;
	VectorMA(point, push, normal, origin);
	float mid[3];
	mid[0] = (bmin[0] + bmax[0]) * 0.5f;
	mid[1] = (bmin[1] + bmax[1]) * 0.5f;
	mid[2] = (bmin[2] + bmax[2]) * 0.5f;
	MineLocalToWorld(angles, mid[0], mid[1], mid[2], centre);
	VectorAdd(origin, centre, centre);
	if (gi.pointcontents(centre) & MASK_SOLID)
		return 2;
	float shell[9][3];
	shell[0][0] = bmax[0] + extra;
	shell[0][1] = mid[1];
	shell[0][2] = mid[2];
	shell[1][0] = mid[0];
	shell[1][1] = bmax[1] + extra;
	shell[1][2] = mid[2];
	shell[2][0] = mid[0];
	shell[2][1] = bmin[1] - extra;
	shell[2][2] = mid[2];
	shell[3][0] = mid[0];
	shell[3][1] = mid[1];
	shell[3][2] = bmax[2] + extra;
	shell[4][0] = mid[0];
	shell[4][1] = mid[1];
	shell[4][2] = bmin[2] - extra;
	shell[5][0] = mid[0];
	shell[5][1] = bmax[1] + extra;
	shell[5][2] = bmax[2] + extra;
	shell[6][0] = mid[0];
	shell[6][1] = bmin[1] - extra;
	shell[6][2] = bmax[2] + extra;
	shell[7][0] = mid[0];
	shell[7][1] = bmax[1] + extra;
	shell[7][2] = bmin[2] - extra;
	shell[8][0] = mid[0];
	shell[8][1] = bmin[1] - extra;
	shell[8][2] = bmin[2] - extra;
	for (int s = 0; s < 9; s++) {
		vec3_t w, want;
		MineLocalToWorld(angles, shell[s][0], shell[s][1], shell[s][2], w);
		VectorAdd(origin, w, w);
		trace_t gap = gi.trace(centre, vec3_origin, vec3_origin, w, self, MASK_SOLID);
		if (gap.startsolid)
			return 2;
		VectorSubtract(w, centre, want);
		float reach = VectorLength(want);
		/* One unit of graze still counts as fitting. A brush through the body does not. */
		if (gap.fraction * reach + 1.0f < reach)
			return 2;
	}
	return 0;
}

/* 0 sticks. 1 the face is not one plane. 2 the mine's own body does not fit. */
static int MinePlantOK(edict_t *self, const vec3_t normal, const vec3_t point)
{
	float bmin[3], bmax[3];
	MineBounds(self, bmin, bmax);
	float dx = bmax[0] - bmin[0], dy = bmax[1] - bmin[1], dz = bmax[2] - bmin[2];
	float span = dx;
	if (dy > span)
		span = dy;
	if (dz > span)
		span = dz;
	if (span < 8.0f)
		span = 24.0f;
	mine_fit_span = span;
	mine_fit_margin = 0.0f;
	vec3_t angles;
	vectoangles(normal, angles);
	float y0 = bmin[1] + 1.0f, y1 = bmax[1] - 1.0f;
	float z0 = bmin[2] + 1.0f, z1 = bmax[2] - 1.0f;
	if (y1 < y0)
		y0 = y1 = (bmin[1] + bmax[1]) * 0.5f;
	if (z1 < z0)
		z0 = z1 = (bmin[2] + bmax[2]) * 0.5f;
	for (int iy = 0; iy < 3; iy++) {
		for (int iz = 0; iz < 3; iz++) {
			float ly = y0 + (y1 - y0) * (iy * 0.5f);
			float lz = z0 + (z1 - z0) * (iz * 0.5f);
			vec3_t off, spot, start, end;
			MineLocalToWorld(angles, 0, ly, lz, off);
			VectorAdd(point, off, spot);
			VectorMA(spot, 8.0f, normal, start);
			VectorMA(spot, -16.0f, normal, end);
			trace_t hit = gi.trace(start, vec3_origin, vec3_origin, end, self, MASK_SOLID);
			if (hit.startsolid || hit.fraction >= 1.0f || !hit.ent)
				return 1;
			if (hit.ent != world && hit.ent != g_edicts && hit.ent->solid != SOLID_BSP)
				return 1;
			if (DotProduct(hit.plane.normal, normal) < 0.96f)
				return 1;
			vec3_t delta;
			VectorSubtract(hit.endpos, point, delta);
			if (fabsf(DotProduct(delta, normal)) > 2.5f)
				return 1;
		}
	}
	return MineClear(self, normal, point, 0.0f);
}

/* The face failed the flat or room check. The mine is not placed. A throw that took an LM gives it back. */
static void MineRefuse(edict_t *self)
{
	edict_t *who = self->owner;
	bool spent = self->health == 1;
	self->count = MINE_WAIT;
	self->touch = NULL;
	self->think = NULL;
	self->nextthink = 0;
	self->health = 0;
	int before = -1, after = -1, added = 0;
	if (spent && who && who->inuse && who->client && who->client->inv) {
		PlayerInventory *inv = who->client->inv;
		before = inv->ItemCount(IT_LM);
		added = inv->AddItems(IT_LM, 1, -1) ? 1 : 0;
		after = inv->ItemCount(IT_LM);
	}
	gi.dprintf("OMMINE %d gone added %d lm %d -> %d\n", (int)(self - g_edicts), added, before, after);
	G_Sound(who && who->inuse ? who : self, CHAN_AUTO, "Weapons/C4/Beep.wav", 0.6f, ATTN_NORM);
	G_FreeEdict(self);
}

static void mine_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	(void)surf;
	if (self->count != MINE_THROWN)
		return;
	if (other == self->owner || !plane)
		return;
	if (other != world && other != g_edicts && other->solid != SOLID_BSP)
		return;
	if (plane->normal[0] == 0 && plane->normal[1] == 0 && plane->normal[2] == 0)
		return;
	vec3_t start, end;
	VectorMA(self->s.origin, 16.0f, plane->normal, start);
	VectorMA(start, -48.0f, plane->normal, end);
	trace_t tr = gi.trace(start, vec3_origin, vec3_origin, end, self, MASK_SOLID);
	if (tr.startsolid) {
		VectorCopy(self->s.origin, start);
		VectorMA(start, -32.0f, plane->normal, end);
		tr = gi.trace(start, vec3_origin, vec3_origin, end, self, MASK_SOLID);
	}
	if (tr.startsolid || tr.fraction >= 1.0f || !tr.ent)
		return;
	if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
		return;
	int why = MinePlantOK(self, tr.plane.normal, tr.endpos);
	if (why) {
		gi.dprintf("OMMINE %d reject %s at %.0f %.0f %.0f span %.1f margin %.1f\n", (int)(self - g_edicts),
		           why == 1 ? "flat" : "fit", tr.endpos[0], tr.endpos[1], tr.endpos[2], mine_fit_span,
		           mine_fit_margin);
		MineRefuse(self);
		return;
	}
	gi.dprintf("OMMINE %d plant at %.0f %.0f %.0f span %.1f margin %.1f\n", (int)(self - g_edicts), tr.endpos[0],
	           tr.endpos[1], tr.endpos[2], mine_fit_span, mine_fit_margin);
	MineStick(self, tr.plane.normal, tr.endpos, false);
}

static bool MineBody(edict_t *e)
{
	MineCvars();
	e->classname = (char *)"tripmine";
	e->item = NULL;
	e->clipmask = MASK_SOLID;
	VectorSet(e->mins, -4, -4, -4);
	VectorSet(e->maxs, 4, 4, 4);
	ghoul::IGhoulInst *inst = GhoulSetModel(e, "Items/Projectiles", "c4", NULL, 1.75f, "c4", 0);
	if (!inst) {
		gi.dprintf("OMMINE %d nomodel\n", (int)(e - g_edicts));
		e->think = NULL;
		e->nextthink = 0;
		return false;
	}
	e->svflags &= ~SVF_NOCLIENT;
	e->takedamage = DAMAGE_NO;
	e->touch = mine_touch;
	return true;
}

static void MineThrowBody(edict_t *e, edict_t *owner, const vec3_t start, const vec3_t vel, bool spent)
{
	VectorCopy(start, e->s.origin);
	VectorCopy(vel, e->velocity);
	vectoangles(vel, e->s.angles);
	AngleVectors(e->s.angles, e->movedir, NULL, NULL);
	e->owner = owner;
	e->movetype = MOVETYPE_DANTOUCH;
	e->solid = SOLID_NOT;
	e->gravity = 1;
	/* health 1: this throw already took one LM, so a refused plant gives it back.
	   A glance that never reaches a judged face can still leave the wall. A failed check frees the mine
	   in the touch, before Dan applies this bounce. */
	e->health = spent ? 1 : 0;
	e->elasticity = 0.4f;
	e->friction = 1;
	e->count = MINE_THROWN;
	e->touch = mine_touch;
	e->think = mine_think;
	e->nextthink = level.time + 0.1f;
	if (!MineBody(e)) {
		G_FreeEdict(e);
		return;
	}
	MineSay(e, "thrown");
	gi.linkentity(e);
}

void TripMine_Reset(void)
{
	mine_replaced = mine_kept = 0;
	mine_tested = false;
	mine_seen_base = MineWorldSeen();
	mine_phase = 0;
	mine_phase_frame = 0;
	mine_focus = NULL;
	mine_npick = 0;
	mine_grabbed = false;
	mine_lamp_keep = NULL;
	mine_lamp_who = NULL;
	mine_lamp_look = NULL;
	mine_lamp_logged = false;
	mine_plant_who = NULL;
	mine_aim_who = NULL;
	mine_plant_look = NULL;
	mine_plant_good = NULL;
	mine_plant_bad = NULL;
	mine_plant_phase = 0;
	mine_plant_shot = 0;
	mine_plant_noted = 0;
	memset(mine_pickups, 0, sizeof(mine_pickups));
	memset(mine_carry, 0, sizeof(mine_carry));
}

void TripMine_Report(void)
{
	gi.dprintf("OMMINE tally mines %d left %d\n", mine_replaced, mine_kept);
}

/* Blue flare on this one plastid. The brick and the lens mesh stay. The model's own light stays too. */
static void MineBlueLamp(edict_t *ent)
{
	if (!ent || !ent->ghoulInst)
		return;
	ghoul::IGhoulObject *obj = ent->ghoulInst->GetGhoulObject();
	if (!obj)
		return;
	ghoul::GhoulID mat = obj->FindMaterial("SPRITEBALL");
	char skinname[64];
	skinname[0] = 0;
	if (mine_lamp_obj == obj && mine_lamp_skin)
		obj->GetSkinName(mine_lamp_skin, skinname);
	if (mine_lamp_obj != obj || strcmp(skinname, "CUSTOM/C4BLUE") != 0) {
		mine_lamp_obj = obj;
		mine_lamp_skin = mat ? obj->RegisterSkin(mat, "CUSTOM/C4BLUE", 0) : 0;
	}
	if (mat && mine_lamp_skin)
		ent->ghoulInst->SetSkin(mat, mine_lamp_skin, 0);
	if (!mine_lamp_logged) {
		mine_lamp_logged = true;
		gi.dprintf("OMMINE lamp mat %d skin %d\n", (int)mat, (int)mine_lamp_skin);
	}
}

/* The stock blink is one frame of eleven, about 33 ms. Hold that bright frame. A thinker hides the sprite
   for a short gap so the lamp still blinks, and a person walking past can see the blue. */
static void MineHoldBright(edict_t *ent)
{
	if (!ent || !ent->ghoulInst)
		return;
	if (mine_lamp_hold < 0.0f) {
		float dur = GhoulSeqDuration(ent, "c4", 0);
		if (dur <= 0.0f)
			return;
		mine_lamp_hold = dur * 0.5f;
		gi.dprintf("OMMINE hold %.3f\n", mine_lamp_hold);
	}
	GhoulPlay(ent, "c4", ghoul::kPlayStatic, mine_lamp_hold, false);
}

static void MineMakePickup(edict_t *ent)
{
	if (mine_npick < (int)(sizeof(mine_pickups) / sizeof(mine_pickups[0])))
		mine_pickups[mine_npick++] = ent;
	if (!mine_item_touch && ent->touch)
		mine_item_touch = ent->touch;
	ent->touch = tripmine_pickup_touch;
	MineBlueLamp(ent);
	MineHoldBright(ent);
	mine_replaced++;
	gi.dprintf("OMMINE pickup %d at %.0f %.0f %.0f solid %d\n", mine_replaced, ent->s.origin[0], ent->s.origin[1],
	           ent->s.origin[2], ent->solid);
}

/* A dropped LM is the same blinking pickup, not a C4 and not a live mine. */
void TripMine_Drop(edict_t *ent, int count)
{
	if (!ent || count < 1)
		return;
	gitem_t *it = FindItemForItemType(IT_C4);
	if (!it)
		return;
	edict_t *drop = G_Spawn();
	if (!drop)
		return;
	drop->classname = (char *)it->classname;
	drop->item = it;
	drop->spawnflags = DROPPED_ITEM;
	drop->owner = ent;
	drop->timestamp = level.time;
	drop->itemcount = count;
	vec3_t fwd, flat, start;
	AngleVectors(ent->client ? ent->client->v_angle : ent->s.angles, fwd, NULL, NULL);
	VectorSet(flat, fwd[0], fwd[1], 0);
	VectorNormalize(flat);
	VectorCopy(ent->s.origin, start);
	start[2] += ent->viewheight ? ent->viewheight : 24;
	VectorMA(start, 20, flat, drop->s.origin);
	GhoulSetModel(drop, "Items/Projectiles", "c4", NULL, 1.75f, "c4", 0);
	VectorSet(drop->mins, -14, -14, -5);
	VectorSet(drop->maxs, 14, 14, 14);
	drop->solid = SOLID_TRIGGER;
	drop->movetype = MOVETYPE_TOSS;
	drop->clipmask = MASK_SOLID;
	VectorScale(flat, 250, drop->velocity);
	drop->velocity[2] = 150;
	MineMakePickup(drop);
	if (deathmatch && deathmatch->value) {
		drop->think = G_FreeEdict;
		drop->nextthink = level.time + 20;
	}
	gi.linkentity(drop);
}

bool TripMine_ReplacePickup(edict_t *ent)
{
	MineCvars();
	if (!ent || level.precache_all)
		return false;
	MineMakePickup(ent);
	return true;
}

static edict_t *mine_grab_who;
static edict_t *mine_grab_item;
static int mine_grab_hp0;
static int mine_grab_c0;
static bool mine_grab_noted;
static int mine_hud_shots;
static int mine_hud_nexts;
static float mine_hud_ready;
static float mine_hud_quit;

static int MineLiveCount(void)
{
	int live = 0;
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (e->inuse && e->classname && !strcmp(e->classname, "tripmine"))
			live++;
	}
	return live;
}

static bool MinePickupGone(edict_t *it)
{
	if (!it || !it->inuse)
		return true;
	if ((it->svflags & SVF_NOCLIENT) || it->solid == SOLID_NOT || it->touch != tripmine_pickup_touch)
		return true;
	return false;
}

/* om_minegrab only. Stand the player on one replaced plastid and let the engine's trigger pass take it.
   A direct touch is the fallback when the boxes miss. Either way the map must still hold no live mine. */
static void MineGrabWatch(edict_t *self)
{
	edict_t *who = mine_grab_who;
	edict_t *it = mine_grab_item;
	int hp = (who && who->inuse) ? who->health : -1;
	int carry = TripMine_CarryCount(who);
	if (!mine_grab_noted && MinePickupGone(it) && carry > mine_grab_c0) {
		mine_grab_noted = true;
		gi.dprintf("OMMINE grab overlap hp %d -> %d carry %d -> %d solid %d live %d\n", mine_grab_hp0, hp, mine_grab_c0,
		           carry, (it && it->inuse) ? it->solid : -1, MineLiveCount());
		if (who && who->client && who->client->inv) {
			PlayerInventory *inv = who->client->inv;
			gi.dprintf("OMMINE hud sel %d count %d haslm %d\n", inv->SelectedItemType(), inv->SelectedItemCount(),
			           inv->HasItem(IT_LM) ? 1 : 0);
		}
	}
	if (!mine_grab_noted && level.time >= self->fuse && it && it->inuse && it->touch && who && who->inuse) {
		int solid0 = it->solid;
		it->touch(it, who, NULL, NULL);
		mine_grab_noted = true;
		gi.dprintf("OMMINE grab direct hp %d -> %d carry %d -> %d solid %d -> %d live %d\n", mine_grab_hp0,
		           who->health, mine_grab_c0, TripMine_CarryCount(who), solid0, it->inuse ? it->solid : -1,
		           MineLiveCount());
		if (who->client && who->client->inv) {
			PlayerInventory *inv = who->client->inv;
			gi.dprintf("OMMINE hud sel %d count %d haslm %d\n", inv->SelectedItemType(), inv->SelectedItemCount(),
			           inv->HasItem(IT_LM) ? 1 : 0);
		}
	}
	/* One itemnext per think. The player think consumes it. C4, then the flash pack, then LM.
	   The name is drawn only while the tray is open, and only after the loading plaque. */
	if (mine_grab_noted && who && who->inuse && who->client && who->client->inv) {
		PlayerInventory *inv = who->client->inv;
		int sel = inv->SelectedItemType();
		bool plaque = MineWorldSeen() != mine_seen_base;
		if (sel != IT_LM) {
			if (mine_hud_nexts < 8) {
				inv->HandleCommand("itemnext", 1);
				mine_hud_nexts++;
				gi.dprintf("OMMINE hud next %d sel %d\n", mine_hud_nexts, sel);
			}
			mine_hud_ready = 0;
		} else if (!plaque) {
			mine_hud_ready = 0;
		} else if (mine_hud_ready <= 0) {
			mine_hud_ready = level.time + 0.6f;
			gi.dprintf("OMMINE hud onlm count %d haslm %d\n", inv->SelectedItemCount(), inv->HasItem(IT_LM) ? 1 : 0);
		} else if (level.time >= mine_hud_ready && mine_hud_shots < 2) {
			char cmd[32];
			snprintf(cmd, sizeof(cmd), "omshot hud%02d\n", mine_hud_shots);
			MineStuffShot(who, cmd);
			gi.dprintf("OMMINE hud shot %d sel %d count %d\n", mine_hud_shots, sel, inv->SelectedItemCount());
			mine_hud_shots++;
			mine_hud_ready = level.time + 0.3f;
			if (mine_hud_shots >= 2)
				mine_hud_quit = level.time + 0.5f;
		}
	}
	if ((mine_hud_quit <= 0 || level.time < mine_hud_quit) && level.time < self->timestamp) {
		self->nextthink = level.time + 0.1f;
		return;
	}
	int sel = -1, cnt = -1, has = 0;
	if (who && who->inuse && who->client && who->client->inv) {
		sel = who->client->inv->SelectedItemType();
		cnt = who->client->inv->SelectedItemCount();
		has = who->client->inv->HasItem(IT_LM) ? 1 : 0;
	}
	gi.dprintf("OMMINE grab settle live %d hp %d carry %d took %d sel %d count %d haslm %d shots %d\n",
	           MineLiveCount(), hp, TripMine_CarryCount(who), mine_grab_noted ? 1 : 0, sel, cnt, has, mine_hud_shots);
	gi.AddCommandString("quit\n");
	G_FreeEdict(self);
}

/* om_minelamp only. Pin the listen camera on one mine, then on one kept plastid, and shoot often enough
   to see the held blue blink and the plastid's short orange flash. The player's game does not set this. */
static int mine_lamp_shot;

static void MineLampWatch(edict_t *self)
{
	edict_t *who = mine_lamp_who;
	if (!who || !who->inuse || !who->client) {
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	if (!mine_lamp_shot) {
		if (MineWorldSeen() == mine_seen_base && level.time < self->timestamp) {
			self->nextthink = level.time + 0.1f;
			return;
		}
		gi.dprintf("OMMINE lamp begin live %d hp %d mines %d kept %d\n", MineLiveCount(), who->health, mine_replaced,
		           mine_kept);
	}
	int n = mine_lamp_shot;
	edict_t *look = NULL;
	if (n < 24 && mine_npick > 0) {
		look = mine_pickups[0];
		mine_lamp_corner = n / 6;
	} else if (n < 48 && mine_lamp_keep) {
		look = mine_lamp_keep;
		mine_lamp_corner = (n - 24) / 6;
	}
	if (!look) {
		gi.dprintf("OMMINE lamp settle live %d hp %d shots %d\n", MineLiveCount(), who->health, n);
		mine_lamp_look = NULL;
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	mine_lamp_look = look;
	char cmd[64];
	snprintf(cmd, sizeof(cmd), "omshot lamp%02d\n", n);
	MineStuffShot(who, cmd);
	mine_lamp_shot = n + 1;
	self->nextthink = level.time + 0.1f;
}

static edict_t *MineTossAt(edict_t *owner, const vec3_t hit, const vec3_t normal, bool spent)
{
	vec3_t start, vel;
	VectorMA(hit, 18.0f, normal, start);
	VectorScale(normal, -360.0f, vel);
	edict_t *m = G_Spawn();
	if (!m)
		return NULL;
	MineThrowBody(m, owner, start, vel, spent);
	return m;
}

/* Walk along the face until the brick no longer fits, and return that spot. */
static int MineSeekEdge(edict_t *probe, const vec3_t point, const vec3_t normal, const vec3_t tangent, vec3_t edge,
                        vec3_t edge_normal)
{
	vec3_t last;
	VectorCopy(point, last);
	for (int step = 1; step <= 40; step++) {
		vec3_t cand, a, b;
		VectorMA(point, step * 6.0f, tangent, cand);
		VectorMA(cand, 16.0f, normal, a);
		VectorMA(a, -48.0f, normal, b);
		trace_t tr = gi.trace(a, vec3_origin, vec3_origin, b, probe, MASK_SOLID);
		bool miss = tr.startsolid || tr.fraction >= 1.0f || !tr.ent ||
		            (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP);
		if (!miss) {
			int why = MinePlantOK(probe, tr.plane.normal, tr.endpos);
			if (why) {
				VectorCopy(tr.endpos, edge);
				VectorCopy(tr.plane.normal, edge_normal);
				return why;
			}
			VectorCopy(tr.endpos, last);
			continue;
		}
		int why = MinePlantOK(probe, normal, last);
		if (why) {
			VectorCopy(last, edge);
			VectorCopy(normal, edge_normal);
			return why;
		}
		for (int n = 1; n <= 5; n++) {
			VectorMA(last, n * 2.0f, tangent, cand);
			VectorMA(cand, 12.0f, normal, a);
			VectorMA(a, -36.0f, normal, b);
			tr = gi.trace(a, vec3_origin, vec3_origin, b, probe, MASK_SOLID);
			if (tr.startsolid || tr.fraction >= 1.0f || !tr.ent)
				continue;
			if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
				continue;
			why = MinePlantOK(probe, tr.plane.normal, tr.endpos);
			if (why) {
				VectorCopy(tr.endpos, edge);
				VectorCopy(tr.plane.normal, edge_normal);
				return why;
			}
		}
		return 0;
	}
	return 0;
}

static bool MineSeekFace(edict_t *probe, edict_t *ent, vec3_t point, vec3_t normal)
{
	vec3_t eye, ang;
	VectorCopy(ent->s.origin, eye);
	eye[2] += (ent->viewheight > 0) ? ent->viewheight : 24.0f;
	VectorClear(ang);
	for (int k = 0; k < 16; k++) {
		vec3_t fwd, end;
		ang[YAW] = k * 22.5f;
		AngleVectors(ang, fwd, NULL, NULL);
		VectorMA(eye, 768, fwd, end);
		trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, ent, MASK_SOLID);
		if (tr.fraction >= 1.0f || tr.fraction < 0.04f || tr.startsolid || !tr.ent)
			continue;
		if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
			continue;
		if (MinePlantOK(probe, tr.plane.normal, tr.endpos) == 0) {
			VectorCopy(tr.endpos, point);
			VectorCopy(tr.plane.normal, normal);
			return true;
		}
	}
	static const float dir[2][3] = {{0, 0, -1}, {0, 0, 1}};
	for (int i = 0; i < 2; i++) {
		vec3_t end;
		VectorMA(eye, 512, dir[i], end);
		trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, ent, MASK_SOLID);
		if (tr.fraction >= 1.0f || tr.startsolid || !tr.ent)
			continue;
		if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
			continue;
		if (MinePlantOK(probe, tr.plane.normal, tr.endpos) == 0) {
			VectorCopy(tr.endpos, point);
			VectorCopy(tr.plane.normal, normal);
			return true;
		}
	}
	return false;
}

/* om_mineplant only. Throw one charge at an open flat face and one at a face that fails the fit,
   then photograph the armed beam. The player's game does not set this. */
static void MinePlantWatch(edict_t *self)
{
	edict_t *who = mine_plant_who;
	if (!who || !who->inuse || !who->client) {
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	if (mine_plant_phase == 0) {
		if (MineWorldSeen() == mine_seen_base && level.time < self->timestamp) {
			self->nextthink = level.time + 0.1f;
			return;
		}
		edict_t *probe = G_Spawn();
		if (!probe || !MineBody(probe)) {
			if (probe)
				G_FreeEdict(probe);
			gi.dprintf("OMMINE plant noprobe\n");
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		probe->movetype = MOVETYPE_NONE;
		probe->solid = SOLID_NOT;
		probe->count = MINE_STUCK;
		vec3_t point, normal, edge, edge_n;
		VectorClear(edge);
		VectorClear(edge_n);
		bool ok = MineSeekFace(probe, who, point, normal);
		int edge_why = 0;
		if (ok) {
			vec3_t angles, tangent;
			vectoangles(normal, angles);
			static const float axis[3][3] = {{0, 1, 0}, {0, -1, 0}, {0, 0, 1}};
			for (int a = 0; a < 3 && !edge_why; a++) {
				MineLocalToWorld(angles, axis[a][0], axis[a][1], axis[a][2], tangent);
				edge_why = MineSeekEdge(probe, point, normal, tangent, edge, edge_n);
			}
			gi.dprintf("OMMINE plant good %.0f %.0f %.0f n %.2f %.2f %.2f span %.1f margin %.1f\n", point[0],
			           point[1], point[2], normal[0], normal[1], normal[2], mine_fit_span, mine_fit_margin);
			gi.dprintf("OMMINE plant edge %s %.0f %.0f %.0f\n",
			           edge_why == 1 ? "flat" : (edge_why == 2 ? "fit" : "none"), edge[0], edge[1], edge[2]);
		}
		G_FreeEdict(probe);
		if (!ok) {
			gi.dprintf("OMMINE plant noface\n");
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		VectorCopy(point, mine_plant_point);
		VectorCopy(normal, mine_plant_normal);
		/* Same as a last-charge throw: the slot is empty, and a refused plant must put one LM back. */
		if (who->client->inv) {
			who->client->inv->AddItems(IT_LM, 1, -1);
			who->client->inv->RemoveItemType(IT_LM);
		}
		int lm0 = who->client->inv ? who->client->inv->ItemCount(IT_LM) : -1;
		gi.dprintf("OMMINE plant lm0 %d\n", lm0);
		mine_plant_bad = edge_why ? MineTossAt(who, edge, edge_n, true) : NULL;
		gi.dprintf("OMMINE plant toss bad %d\n", mine_plant_bad ? (int)(mine_plant_bad - g_edicts) : 0);
		mine_plant_good = NULL;
		mine_plant_phase = 1;
		mine_plant_noted = 0;
		self->fuse = level.time + 1.5f;
		self->nextthink = level.time + 0.2f;
		return;
	}
	if (mine_plant_phase == 1 && !mine_plant_good) {
		bool alive = mine_plant_bad && mine_plant_bad->inuse && mine_plant_bad->classname &&
		             !strcmp(mine_plant_bad->classname, "tripmine");
		if (alive && level.time < self->fuse) {
			self->nextthink = level.time + 0.1f;
			return;
		}
		int bs = alive ? mine_plant_bad->count : -1;
		int lm1 = who->client->inv ? who->client->inv->ItemCount(IT_LM) : -1;
		gi.dprintf("OMMINE plant refused inuse %d state %d lm %d\n", alive ? 1 : 0, bs, lm1);
		mine_plant_good = MineTossAt(who, mine_plant_point, mine_plant_normal, false);
		gi.dprintf("OMMINE plant toss good %d\n", mine_plant_good ? (int)(mine_plant_good - g_edicts) : 0);
		self->fuse = level.time + 2.5f;
		self->nextthink = level.time + 0.15f;
		return;
	}
	int gs = (mine_plant_good && mine_plant_good->inuse) ? mine_plant_good->count : -1;
	int bs = (mine_plant_bad && mine_plant_bad->inuse) ? mine_plant_bad->count : -1;
	if (mine_plant_phase == 1) {
		/* Move the body off the beam while it is still arming, before the first laser think. */
		if (!mine_plant_look && mine_plant_good && mine_plant_good->inuse && gs >= MINE_STUCK &&
		    gs <= MINE_ARMED)
			mine_plant_look = mine_plant_good;
		if (!mine_plant_noted && level.time >= self->fuse - 2.0f) {
			mine_plant_noted = 1;
			gi.dprintf("OMMINE plant early good %d bad %d\n", gs, bs);
		}
		if (gs == MINE_ARMED || level.time >= self->fuse) {
			gi.dprintf("OMMINE plant state good %d bad %d\n", gs, bs);
			if (mine_plant_good && mine_plant_good->inuse && gs >= MINE_STUCK && gs <= MINE_ARMED)
				mine_plant_look = mine_plant_good;
			mine_plant_phase = 2;
			mine_plant_shot = 0;
		}
		self->nextthink = level.time + 0.1f;
		return;
	}
	if (mine_plant_shot < 16 && mine_plant_look) {
		char cmd[64];
		snprintf(cmd, sizeof(cmd), "omshot beam%02d\n", mine_plant_shot);
		MineStuffShot(who, cmd);
		gi.dprintf("OMMINE plant shot %d\n", mine_plant_shot);
		mine_plant_shot++;
		self->nextthink = level.time + 0.1f;
		return;
	}
	gi.dprintf("OMMINE plant settle shots %d\n", mine_plant_shot);
	mine_plant_look = NULL;
	gi.AddCommandString("quit\n");
	G_FreeEdict(self);
}

/* om_minechain only. A spot the old quarter-gap refused but the body fits, then three mines:
   two inside the blast and one outside. The player's game does not set this. */
static bool MineChainRetrace(edict_t *probe, const vec3_t cand, const vec3_t normal, vec3_t point, vec3_t outn)
{
	vec3_t a, b;
	VectorMA(cand, 24.0f, normal, a);
	VectorMA(a, -72.0f, normal, b);
	trace_t tr = gi.trace(a, vec3_origin, vec3_origin, b, probe, MASK_SOLID);
	if (tr.startsolid || tr.fraction >= 1.0f || !tr.ent)
		return false;
	if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
		return false;
	if (DotProduct(tr.plane.normal, normal) < 0.96f)
		return false;
	if (MinePlantOK(probe, tr.plane.normal, tr.endpos) != 0)
		return false;
	VectorCopy(tr.endpos, point);
	VectorCopy(tr.plane.normal, outn);
	return true;
}

static edict_t *MineChainPlace(edict_t *who, const vec3_t point, const vec3_t normal)
{
	edict_t *m = G_Spawn();
	if (!m || !MineBody(m)) {
		if (m)
			G_FreeEdict(m);
		return NULL;
	}
	m->owner = who;
	m->health = 0;
	MineStick(m, normal, point, false);
	return m;
}

static void MineChainWatch(edict_t *self)
{
	edict_t *who = mine_chain_who;
	if (!who || !who->inuse || !who->client) {
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	if (mine_chain_phase == 0) {
		if (MineWorldSeen() == mine_seen_base && level.time < self->timestamp) {
			self->nextthink = level.time + 0.1f;
			return;
		}
		edict_t *probe = G_Spawn();
		if (!probe || !MineBody(probe)) {
			if (probe)
				G_FreeEdict(probe);
			gi.dprintf("OMMINE chain noprobe\n");
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		probe->movetype = MOVETYPE_NONE;
		probe->solid = SOLID_NOT;
		vec3_t eye, ang, point, normal, edge, edge_n;
		VectorCopy(who->s.origin, eye);
		eye[2] += (who->viewheight > 0) ? who->viewheight : 24.0f;
		VectorClear(ang);
		VectorClear(point);
		VectorClear(normal);
		VectorClear(edge);
		VectorClear(edge_n);
		bool face = false;
		int flat_why = 0;
		mine_chain_fit_found = 0;
		for (int k = 0; k < 16 && !face; k++) {
			vec3_t fwd, end;
			ang[YAW] = k * 22.5f;
			AngleVectors(ang, fwd, NULL, NULL);
			VectorMA(eye, 900.0f, fwd, end);
			trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, who, MASK_SOLID);
			if (tr.fraction >= 1.0f || tr.fraction < 0.04f || tr.startsolid || !tr.ent)
				continue;
			if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
				continue;
			if (MinePlantOK(probe, tr.plane.normal, tr.endpos) != 0)
				continue;
			face = true;
			VectorCopy(tr.endpos, point);
			VectorCopy(tr.plane.normal, normal);
		}
		if (face) {
			vec3_t angles;
			vectoangles(normal, angles);
			static const float axis[4][3] = {{0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
			for (int a = 0; a < 4 && !mine_chain_fit_found; a++) {
				vec3_t tangent;
				MineLocalToWorld(angles, axis[a][0], axis[a][1], axis[a][2], tangent);
				VectorNormalize(tangent);
				for (int step = 1; step <= 90 && !mine_chain_fit_found; step++) {
					vec3_t cand, hitp, hitn;
					VectorMA(point, step * 2.0f, tangent, cand);
					if (!MineChainRetrace(probe, cand, normal, hitp, hitn))
						break;
					float gap = 0.25f * mine_fit_span;
					int old = MineClear(probe, hitn, hitp, gap);
					if (old == 2) {
						VectorCopy(hitp, mine_plant_point);
						VectorCopy(hitn, mine_plant_normal);
						mine_chain_fit_found = 1;
						gi.dprintf("OMMINE fit spot %.0f %.0f %.0f span %.1f oldgap %.1f\n", hitp[0], hitp[1],
						           hitp[2], mine_fit_span, gap);
					}
				}
			}
			if (!mine_chain_fit_found)
				gi.dprintf("OMMINE fit none\n");
			for (int a = 0; a < 4 && !flat_why; a++) {
				vec3_t tangent;
				MineLocalToWorld(angles, axis[a][0], axis[a][1], axis[a][2], tangent);
				flat_why = MineSeekEdge(probe, point, normal, tangent, edge, edge_n);
			}
			if (flat_why == 1)
				gi.dprintf("OMMINE fit flat spot %.0f %.0f %.0f\n", edge[0], edge[1], edge[2]);
			else
				gi.dprintf("OMMINE fit flat none %d\n", flat_why);
			VectorCopy(point, self->pos1);
			VectorCopy(normal, self->pos2);
		} else {
			gi.dprintf("OMMINE fit noface\n");
		}
		G_FreeEdict(probe);
		if (!face) {
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		mine_chain_tight = mine_chain_fit_found ? MineTossAt(who, mine_plant_point, mine_plant_normal, false) : NULL;
		mine_chain_flat = (flat_why == 1) ? MineTossAt(who, edge, edge_n, false) : NULL;
		gi.dprintf("OMMINE fit toss tight %d flat %d\n",
		           mine_chain_tight ? (int)(mine_chain_tight - g_edicts) : 0,
		           mine_chain_flat ? (int)(mine_chain_flat - g_edicts) : 0);
		mine_chain_phase = 1;
		self->fuse = level.time + 1.6f;
		self->nextthink = level.time + 0.15f;
		return;
	}
	if (mine_chain_phase == 1) {
		bool tw = mine_chain_tight && mine_chain_tight->inuse && mine_chain_tight->classname &&
		          !strcmp(mine_chain_tight->classname, "tripmine");
		bool fw = mine_chain_flat && mine_chain_flat->inuse && mine_chain_flat->classname &&
		          !strcmp(mine_chain_flat->classname, "tripmine");
		int ts = tw ? mine_chain_tight->count : -1;
		int fs = fw ? mine_chain_flat->count : -1;
		bool tight_done = !mine_chain_tight || !tw || ts != MINE_THROWN;
		bool flat_done = !mine_chain_flat || !fw || fs != MINE_THROWN;
		if (!(tight_done && flat_done) && level.time < self->fuse) {
			self->nextthink = level.time + 0.1f;
			return;
		}
		gi.dprintf("OMMINE fit result tight inuse %d state %d flat inuse %d state %d\n", tw ? 1 : 0, ts, fw ? 1 : 0,
		           fs);
		edict_t *probe = G_Spawn();
		if (!probe || !MineBody(probe)) {
			if (probe)
				G_FreeEdict(probe);
			gi.dprintf("OMMINE chain noseat\n");
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		probe->solid = SOLID_NOT;
		vec3_t point, normal, angles, tangent;
		VectorCopy(self->pos1, point);
		VectorCopy(self->pos2, normal);
		vectoangles(normal, angles);
		MineLocalToWorld(angles, 0, 1, 0, tangent);
		VectorNormalize(tangent);
		vec3_t ap, an, bp, bn, cp, cn;
		bool gota = MineChainRetrace(probe, point, normal, ap, an);
		bool gotb = false, gotc = false;
		static const float alongb[4] = {90.0f, 70.0f, 120.0f, -90.0f};
		for (int i = 0; i < 4 && gota && !gotb; i++) {
			vec3_t cand;
			VectorMA(point, alongb[i], tangent, cand);
			gotb = MineChainRetrace(probe, cand, normal, bp, bn);
		}
		static const float alongc[6] = {240.0f, 280.0f, 320.0f, 400.0f, 500.0f, -280.0f};
		for (int i = 0; i < 6 && gota && gotb && !gotc; i++) {
			vec3_t cand;
			VectorMA(point, alongc[i], tangent, cand);
			if (!MineChainRetrace(probe, cand, normal, cp, cn))
				continue;
			vec3_t dab, dac;
			VectorSubtract(cp, ap, dab);
			VectorSubtract(cp, bp, dac);
			if (VectorLength(dab) <= 220.0f || VectorLength(dac) <= 220.0f)
				continue;
			gotc = true;
		}
		if (gota && gotb && !gotc) {
			vec3_t eye, ang;
			VectorMA(ap, 64.0f, an, eye);
			VectorClear(ang);
			for (int k = 0; k < 24 && !gotc; k++) {
				vec3_t fwd, end;
				ang[YAW] = k * 15.0f;
				AngleVectors(ang, fwd, NULL, NULL);
				VectorMA(eye, 1500.0f, fwd, end);
				trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, probe, MASK_SOLID);
				if (tr.fraction >= 1.0f || tr.fraction < 0.05f || tr.startsolid || !tr.ent)
					continue;
				if (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)
					continue;
				if (MinePlantOK(probe, tr.plane.normal, tr.endpos) != 0)
					continue;
				vec3_t da, dbv;
				VectorSubtract(tr.endpos, ap, da);
				VectorSubtract(tr.endpos, bp, dbv);
				if (VectorLength(da) <= 220.0f || VectorLength(dbv) <= 220.0f)
					continue;
				VectorCopy(tr.endpos, cp);
				VectorCopy(tr.plane.normal, cn);
				gotc = true;
			}
		}
		G_FreeEdict(probe);
		if (!gota || !gotb) {
			gi.dprintf("OMMINE chain seats a %d b %d c %d\n", gota ? 1 : 0, gotb ? 1 : 0, gotc ? 1 : 0);
			gi.AddCommandString("quit\n");
			G_FreeEdict(self);
			return;
		}
		mine_chain_a = MineChainPlace(who, ap, an);
		mine_chain_b = MineChainPlace(who, bp, bn);
		mine_chain_c = gotc ? MineChainPlace(who, cp, cn) : NULL;
		float ab = 0, ac = 0, bc = 0;
		if (mine_chain_a && mine_chain_b) {
			vec3_t d;
			VectorSubtract(mine_chain_b->s.origin, mine_chain_a->s.origin, d);
			ab = VectorLength(d);
		}
		if (mine_chain_a && mine_chain_c) {
			vec3_t d;
			VectorSubtract(mine_chain_c->s.origin, mine_chain_a->s.origin, d);
			ac = VectorLength(d);
		}
		if (mine_chain_b && mine_chain_c) {
			vec3_t d;
			VectorSubtract(mine_chain_c->s.origin, mine_chain_b->s.origin, d);
			bc = VectorLength(d);
		}
		gi.dprintf("OMMINE chain place A %d B %d C %d ab %.0f ac %.0f bc %.0f rad %.0f\n",
		           mine_chain_a ? (int)(mine_chain_a - g_edicts) : 0,
		           mine_chain_b ? (int)(mine_chain_b - g_edicts) : 0,
		           mine_chain_c ? (int)(mine_chain_c - g_edicts) : 0, ab, ac, bc, MineNum(mine_radius, 16));
		mine_chain_phase = 2;
		self->nextthink = level.time + 0.1f;
		return;
	}
	if (!mine_chain_a || !mine_chain_a->inuse) {
		gi.dprintf("OMMINE chain noa\n");
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	int ida = (int)(mine_chain_a - g_edicts);
	MineFinish(mine_chain_a);
	bool bb = mine_chain_b && mine_chain_b->inuse && mine_chain_b->classname &&
	          !strcmp(mine_chain_b->classname, "tripmine");
	bool cc = mine_chain_c && mine_chain_c->inuse && mine_chain_c->classname &&
	          !strcmp(mine_chain_c->classname, "tripmine");
	gi.dprintf("OMMINE chain after A %d B inuse %d C inuse %d Cstate %d\n", ida, bb ? 1 : 0, cc ? 1 : 0,
	           cc ? mine_chain_c->count : -1);
	gi.AddCommandString("quit\n");
	G_FreeEdict(self);
}

static void TripMine_ChainTest(edict_t *ent)
{
	static cvar_t *chain;
	if (!chain)
		chain = gi.cvar("om_minechain", "0", 0);
	if (!chain->value || mine_chain_who || !ent || !ent->client)
		return;
	mine_chain_who = ent;
	mine_chain_phase = 0;
	mine_chain_tight = NULL;
	mine_chain_flat = NULL;
	mine_chain_a = NULL;
	mine_chain_b = NULL;
	mine_chain_c = NULL;
	edict_t *w = G_Spawn();
	if (!w)
		return;
	w->classname = (char *)"minechain";
	w->think = MineChainWatch;
	w->timestamp = level.time + 12.0f;
	w->nextthink = level.time + 0.1f;
}

static void TripMine_PlantTest(edict_t *ent)
{
	static cvar_t *plant;
	if (!plant)
		plant = gi.cvar("om_mineplant", "0", 0);
	if (!plant->value || mine_plant_who || mine_chain_who || !ent || !ent->client)
		return;
	mine_plant_who = ent;
	mine_plant_look = NULL;
	mine_plant_good = NULL;
	mine_plant_bad = NULL;
	mine_plant_phase = 0;
	mine_plant_shot = 0;
	mine_plant_noted = 0;
	edict_t *w = G_Spawn();
	if (!w)
		return;
	w->classname = (char *)"mineplant";
	w->think = MinePlantWatch;
	w->timestamp = level.time + 12.0f;
	w->nextthink = level.time + 0.1f;
}

static void TripMine_LampTest(edict_t *ent)
{
	static cvar_t *lamp;
	if (!lamp)
		lamp = gi.cvar("om_minelamp", "0", 0);
	if (!lamp->value || mine_lamp_who || !ent || !ent->client)
		return;
	if (mine_npick < 1 && !mine_lamp_keep) {
		gi.dprintf("OMMINE lamp none\n");
		gi.AddCommandString("quit\n");
		return;
	}
	mine_lamp_who = ent;
	mine_lamp_shot = 0;
	mine_lamp_look = mine_npick > 0 ? mine_pickups[0] : mine_lamp_keep;
	edict_t *w = G_Spawn();
	if (!w)
		return;
	w->classname = (char *)"minelamp";
	w->think = MineLampWatch;
	w->timestamp = level.time + 8.0f;
	w->nextthink = level.time + 0.1f;
}

static void MineAimEye(edict_t *who, float ex, float ey, float ez, float yaw, float pitch)
{
	who->viewheight = 24;
	VectorSet(who->s.origin, ex, ey, ez - 24);
	VectorClear(who->velocity);
	who->client->v_angle[PITCH] = pitch;
	who->client->v_angle[YAW] = yaw;
	who->client->v_angle[ROLL] = 0;
	VectorCopy(who->client->v_angle, who->s.angles);
	VectorCopy(who->client->v_angle, who->client->ps.viewangles);
	for (int i = 0; i < 3; i++)
		who->client->ps.pmove.origin[i] = (short)(who->s.origin[i] * 8);
	gi.linkentity(who);
}

static edict_t *MineNewest(void)
{
	edict_t *best = NULL;
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (e->inuse && e->classname && !strcmp(e->classname, "tripmine"))
			best = e;
	}
	return best;
}

/* om_mineaim only. Place where the crosshair points, then one lower, then a miss and a flat reject.
   The player's game does not set this. */
static void MineAimWatch(edict_t *self)
{
	edict_t *who = mine_aim_who;
	if (!who || !who->inuse || !who->client) {
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	if (MineWorldSeen() == mine_seen_base && level.time < self->timestamp) {
		self->nextthink = level.time + 0.1f;
		return;
	}
	MineAimEye(who, -1812, -1920, 56, 0, 0);
	bool planted = TripMine_Throw(who);
	bool wall = mine_throw_pos[0] < -1696.0f && mine_throw_pos[0] > -1730.0f &&
	            fabsf(mine_throw_pos[1] + 1920.0f) < 16.0f && mine_throw_n[0] < -0.7f;
	if (mine_throw_why == 1 || !wall) {
		gi.dprintf("OMMINE aim noface\n");
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	if (!planted || mine_throw_why != 0) {
		gi.dprintf("OMMINE aim result z0 0 z1 0 dz 0 miss 0 flat 0 mines %d\n", MineLiveCount());
		gi.AddCommandString("quit\n");
		G_FreeEdict(self);
		return;
	}
	float z0 = mine_throw_pos[2];
	edict_t *a = MineNewest();
	MineAimEye(who, -1812, -1920, 56, 0, 23);
	planted = TripMine_Throw(who);
	float z1 = (planted && mine_throw_why == 0) ? mine_throw_pos[2] : 0;
	edict_t *b = MineNewest();
	int n = MineLiveCount();
	MineAimEye(who, -1872, -1920, 56, 0, 0);
	bool missed = !TripMine_Throw(who) && mine_throw_why == 1 && MineLiveCount() == n;
	n = MineLiveCount();
	MineAimEye(who, -1760, -1974, 57, 0, 0);
	bool flat = !TripMine_Throw(who) && mine_throw_why == 2 && MineLiveCount() == n;
	int mines = MineLiveCount();
	bool both = a && b && a != b && a->inuse && b->inuse && a->classname && b->classname &&
	            !strcmp(a->classname, "tripmine") && !strcmp(b->classname, "tripmine");
	if (!both)
		mines = MineLiveCount();
	gi.dprintf("OMMINE aim result z0 %.0f z1 %.0f dz %.0f miss %d flat %d mines %d\n", z0, z1, z0 - z1,
	           missed ? 1 : 0, flat ? 1 : 0, mines);
	gi.AddCommandString("quit\n");
	G_FreeEdict(self);
}

static void TripMine_AimTest(edict_t *ent)
{
	static cvar_t *aim;
	if (!aim)
		aim = gi.cvar("om_mineaim", "0", 0);
	if (!aim->value || mine_chain_who || mine_plant_who || mine_aim_who || !ent || !ent->client)
		return;
	mine_aim_who = ent;
	edict_t *w = G_Spawn();
	if (!w)
		return;
	w->classname = (char *)"mineaim";
	w->think = MineAimWatch;
	w->timestamp = level.time + 12.0f;
	w->nextthink = level.time + 0.1f;
}

void TripMine_GrabTest(edict_t *ent)
{
	MineCvars();
	TripMine_ChainTest(ent);
	TripMine_PlantTest(ent);
	TripMine_LampTest(ent);
	TripMine_AimTest(ent);
	static cvar_t *grab;
	if (!grab)
		grab = gi.cvar("om_minegrab", "0", 0);
	if (mine_plant_who || mine_lamp_who || !grab->value || mine_grabbed || !ent || !ent->client)
		return;
	mine_grabbed = true;
	int shown = 0, modeled = 0;
	edict_t *it = NULL;
	for (int i = 0; i < mine_npick; i++) {
		edict_t *e = mine_pickups[i];
		if (!e || !e->inuse)
			continue;
		if (e->ghoulInst)
			modeled++;
		if (e->solid == SOLID_TRIGGER && !(e->svflags & SVF_NOCLIENT)) {
			shown++;
			if (!it && e->touch)
				it = e;
		}
	}
	gi.dprintf("OMMINE grab live %d pickups %d shown %d model %d\n", MineLiveCount(), mine_npick, shown, modeled);
	if (!it) {
		gi.dprintf("OMMINE grab none\n");
		gi.AddCommandString("quit\n");
		return;
	}
	gi.dprintf("OMMINE grab item %s solid %d model %d at %.0f %.0f %.0f\n", it->classname ? it->classname : "-",
	           it->solid, it->ghoulInst ? 1 : 0, it->s.origin[0], it->s.origin[1], it->s.origin[2]);
	mine_grab_who = ent;
	mine_grab_item = it;
	mine_grab_hp0 = ent->health;
	mine_grab_c0 = TripMine_CarryCount(ent);
	mine_grab_noted = false;
	mine_hud_shots = 0;
	mine_hud_nexts = 0;
	mine_hud_ready = 0;
	mine_hud_quit = 0;
	VectorCopy(it->s.origin, ent->s.origin);
	ent->s.origin[2] += 24;
	VectorClear(ent->velocity);
	for (int i = 0; i < 3; i++)
		ent->client->ps.pmove.origin[i] = (short)(ent->s.origin[i] * 8);
	gi.linkentity(ent);
	G_TouchTriggers(ent);
	edict_t *w = G_Spawn();
	if (!w)
		return;
	w->classname = (char *)"minegrab";
	w->think = MineGrabWatch;
	w->fuse = level.time + 0.6f;
	w->timestamp = level.time + 15.0f;
	w->nextthink = level.time + 0.1f;
}

bool TripMine_Throw(edict_t *ent)
{
	mine_throw_why = 1;
	VectorClear(mine_throw_pos);
	VectorClear(mine_throw_n);
	if (!ent)
		return false;
	vec3_t fwd, eye, end;
	AngleVectors(ent->client ? ent->client->v_angle : ent->s.angles, fwd, NULL, NULL);
	VectorCopy(ent->s.origin, eye);
	eye[2] += ent->viewheight ? ent->viewheight : 24;
	VectorMA(eye, 128.0f, fwd, end);
	trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, ent, MASK_SOLID);
	if (tr.startsolid || tr.fraction >= 1.0f || !tr.ent ||
	    (tr.ent != world && tr.ent != g_edicts && tr.ent->solid != SOLID_BSP)) {
		gi.dprintf("OMMINE aim miss\n");
		return false;
	}
	VectorCopy(tr.endpos, mine_throw_pos);
	VectorCopy(tr.plane.normal, mine_throw_n);
	edict_t *mine = G_Spawn();
	if (!mine)
		return false;
	if (!MineBody(mine)) {
		G_FreeEdict(mine);
		return false;
	}
	mine->owner = ent;
	mine->movetype = MOVETYPE_NONE;
	mine->health = 0;
	VectorClear(mine->velocity);
	VectorClear(mine->avelocity);
	int why = MinePlantOK(mine, tr.plane.normal, tr.endpos);
	if (why) {
		mine_throw_why = why == 1 ? 2 : 3;
		gi.dprintf("OMMINE %d reject %s at %.0f %.0f %.0f span %.1f margin %.1f\n", (int)(mine - g_edicts), why == 1 ? "flat" : "fit",
		           tr.endpos[0], tr.endpos[1], tr.endpos[2], mine_fit_span, mine_fit_margin);
		G_FreeEdict(mine);
		return false;
	}
	mine_throw_why = 0;
	gi.dprintf("OMMINE %d plant at %.0f %.0f %.0f span %.1f margin %.1f\n", (int)(mine - g_edicts), tr.endpos[0],
	           tr.endpos[1], tr.endpos[2], mine_fit_span, mine_fit_margin);
	MineStick(mine, tr.plane.normal, tr.endpos, false);
	return true;
}

void TripMine_TestPlayer(edict_t *ent)
{
	MineCvars();
	static cvar_t *test;
	if (!test)
		test = gi.cvar("om_minetest", "0", 0);
	if (!test->value || mine_tested || !ent || !ent->client)
		return;
	mine_tested = true;
	if (ent->client->spawnprotect_time > level.time)
		ent->client->spawnprotect_time = 0;
	vec3_t eye, ang;
	VectorCopy(ent->s.origin, eye);
	eye[2] += ent->viewheight ? ent->viewheight : 24;
	VectorCopy(ent->client->v_angle, ang);
	ang[PITCH] = 0;
	bool found = false;
	vec3_t hit, normal;
	for (int k = 0; k < 8 && !found; k++) {
		vec3_t fwd, end;
		ang[YAW] += 45;
		AngleVectors(ang, fwd, NULL, NULL);
		VectorMA(eye, 256, fwd, end);
		trace_t tr = gi.trace(eye, vec3_origin, vec3_origin, end, ent, MASK_SOLID);
		if (tr.fraction < 1.0f && tr.fraction > 0.25f && tr.ent == g_edicts) {
			VectorCopy(tr.endpos, hit);
			VectorCopy(tr.plane.normal, normal);
			found = true;
		}
	}
	if (!found) {
		gi.dprintf("OMMINE test nowall\n");
		return;
	}
	vec3_t start, vel;
	VectorMA(hit, 36, normal, start);
	VectorScale(normal, -280, vel);
	edict_t *m = G_Spawn();
	if (!m)
		return;
	MineThrowBody(m, ent, start, vel, false);
	gi.dprintf("OMMINE test thrown at %.0f %.0f %.0f\n", hit[0], hit[1], hit[2]);
}

/* 0.6 s of the held blue frame, then 0.2 s with the sprite hidden. Only a plastid that is actually sitting
   there: a respawn fade keeps its own sequence until the item is solid again. */
static void MineBlinkThink(edict_t *self)
{
	bool on = ((int)(level.time * 5.0f) & 3) != 0;
	for (int i = 0; i < mine_npick; i++) {
		edict_t *e = mine_pickups[i];
		if (!e || !e->inuse || !e->ghoulInst || !e->classname || strcmp(e->classname, "item_equip_c4"))
			continue;
		if ((e->svflags & SVF_NOCLIENT) || e->solid != SOLID_TRIGGER)
			continue;
		MineHoldBright(e);
		ghoul::IGhoulObject *obj = e->ghoulInst->GetGhoulObject();
		if (obj && mine_lamp_partobj != obj) {
			mine_lamp_partobj = obj;
			mine_lamp_part = obj->FindPart("SPRITEBALL");
			gi.dprintf("OMMINE lamp part %d\n", (int)mine_lamp_part);
		}
		if (mine_lamp_part)
			e->ghoulInst->SetPartOnOff(mine_lamp_part, on);
	}
	self->nextthink = level.time + 0.05f;
}

void TripMine_ClaimPlastids(void)
{
	TripMine_Reset();
	MineCvars();
	static cvar_t *rep;
	if (!rep)
		rep = gi.cvar("om_mine_replace", "1", 0);
	edict_t *list[256];
	int n = 0;
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || !e->classname || strcmp(e->classname, "item_equip_c4"))
			continue;
		if (level.precache_all)
			continue;
		if (n < (int)(sizeof(list) / sizeof(list[0])))
			list[n++] = e;
	}
	/* Spawn order, no shuffle. Index 1, 3, 5, ... is a mine. Index 0 stays a plastid, so one plastid stays one. */
	int mines = 0;
	bool replace = rep && rep->value;
	for (int i = 0; i < n; i++) {
		if (replace && (i & 1)) {
			MineMakePickup(list[i]);
			mines++;
		} else {
			if (!mine_lamp_keep)
				mine_lamp_keep = list[i];
			mine_kept++;
			gi.dprintf("OMMINE keep %d at %.0f %.0f %.0f\n", mine_kept, list[i]->s.origin[0], list[i]->s.origin[1],
			           list[i]->s.origin[2]);
		}
	}
	if (mines > 0) {
		edict_t *w = G_Spawn();
		if (w) {
			w->classname = (char *)"mineblink";
			w->svflags |= SVF_NOCLIENT;
			w->think = MineBlinkThink;
			w->nextthink = level.time + 0.05f;
		}
	}
	gi.dprintf("OMMINE share plastids %d mines %d kept %d\n", n, mines, n - mines);
	TripMine_Report();
}
