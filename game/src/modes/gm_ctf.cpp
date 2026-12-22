// SPDX-License-Identifier: GPL-2.0-or-later
// OpenMerc game module - game modes (G9): capture the flag (deathmatch 4), Control (6) and Conquer (7).
// Implements: SPEC-790 Behaviour 1 (CTF/Control/Conquer setup), 2 (Control accrual, CTF end, level exit),
//             8 (bases, capture, kill bonuses), 9 (Control), 10 (Conquer zones, scoring, configstrings)
#include "gm_event_deck.h"
#include "gm_internal.h"
#include "../ai/ai_api.h"
#include "../ai/ai_local.h"
#include "../bots/bot_api.h"
#include "../roster/roster_api.h"
#include "gm_autospawn.h"


//===========================================================================================================
// CTF

int GM_CTFCaptures(int team) { return (team >= 1 && team <= 2) ? gm.captures[team] : 0; }

void GM_CTFLevelSetup(void)
{
	// the carried-flag model and its two sequences are registered for precaching (SPEC-790 B1.3)
	GG_FindModel("items/ctf_flag", "flag_hold_idle", true);
	GG_FindModel("items/ctf_flag", "flag_run", true);
	static const char *const snd[] = {"dm/ctf/flaggrab.wav", "dm/ctf/flagret.wav", "dm/ctf/flagbase.wav",
	                                  "dm/ctf/triumphant.wav", "player/flaglp.wav"};
	for (const char *s : snd)
		gi.soundindex(s);
	ctf_flag_respawn_time = gi.cvar("ctf_flag_respawn_time", "90", CVAR_ARCHIVE);
	gm.captures[0] = gm.captures[1] = gm.captures[2] = 0;
}

void GM_CTFLevelExit(void)
{
	gm.captures[0] = gm.captures[1] = gm.captures[2] = 0;
	gix.configstring(CS_CTF_BLUE, "d");
	gix.configstring(CS_CTF_RED, "d");
	gix.cvar_set("ctf_loops_count", "0");
	gix.cvar_set("ctf_flag_captured", "0");
}

static void gm_ctfbase_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	(void)plane;
	(void)surf;
	if (gm.mode != GM_CTF || !GM_IsClient(other))
		return;
	gm_client_t *c = GM_Cl(other);
	int baseteam = self->count == 1 ? 1 : 2;
	if (!c->flagteam || c->flagteam == baseteam || gix.cvar_value("ctf_flag_captured") != 0)
		return;
	if (GM_CTFBaseFlag(baseteam) && !GM_CTFFlagAtBase(baseteam))
		return;
	int carried = c->flagteam;
	gix.sound(other, CHAN_AUTO, gix.soundindex("dm/ctf/flagbase.wav"), 1, ATTN_NONE, 0, 0);
	int team = other->client->resp.team;
	if (team >= 1 && team <= 2)
		gm.captures[team]++;
	GM_Print(NULL, SP_DM_CTF, carried == 1 ? CTF_END_GAME_BONUS_BLUE : CTF_END_GAME_BONUS_RED, GM_EntNum(other), 15);
	GM_AddScore(other, 15);
	int loops = (int)gix.cvar_value("ctf_loops");
	if (loops != 0 && (gm.captures[1] >= loops || gm.captures[2] >= loops)) {
		gix.cvar_set("ctf_flag_captured", "1");
		if (gix.forceconnotify)
			gix.forceconnotify();
		return;
	}
	char v[16];
	Com_sprintf(v, sizeof(v), "%d", (int)gix.cvar_value("ctf_loops_count") + 1);
	gix.cvar_set("ctf_loops_count", v);
	GM_CTFReturnFlag(1);
	GM_CTFReturnFlag(2);
}

void SP_misc_ctf_base(edict_t *ent)
{
	if (!deathmatch || (GM_Mode() != GM_CTF && GM_Mode() != GM_SURVIVAL)) {
		G_FreeEdict(ent);
		return;
	}
	ent->solid = SOLID_TRIGGER;
	ent->movetype = MOVETYPE_NONE;
	ent->svflags |= SVF_NOCLIENT;
	VectorSet(ent->mins, -32, -32, -24);
	VectorSet(ent->maxs, 32, 32, -16);
	ent->touch = GM_Mode() == GM_CTF ? gm_ctfbase_touch : NULL;
	gi.linkentity(ent);
}

static cvar_t *om_survival_zone_visual;
static cvar_t *om_survival_wave_pause;  /* intermission length, seconds (owner: 1 minute) */
static float om_survival_ready_since;    /* all living survivors in the shop zone since */
static float om_survival_zone_pulse;     /* next shop-ring pulse */
static cvar_t *om_survival_ground_ring;
static cvar_t *om_survival_wave_hud;
static char om_survival_hud_last[64];
static bool om_survival_ring_active;
static float om_survival_ready_note;     /* last ready countdown print */
/* economy: bounties for the horde, spent at the shop ring (MvM-style) */
static int om_survival_money[257];       /* per client slot */
static bool om_survival_personal_wallet;
static bool om_survival_shop;
static bool om_survival_shop_lm;
static bool om_survival_shop_wait;
static unsigned om_survival_panel[MAX_CLIENTS + 1]; /* current private catalogue per slot, zero = closed */
static bool om_survival_shop_sound;
static edict_t *om_survival_crate;
static bool om_survival_armory_aim;
static constexpr int ARMORY_FX = 0x04000000; // SOF_RF_ARMORY
static bool om_survival_wallet_open[257];
#define OM_SURVIVAL_PRICE_AMMO 150       /* +100 rounds of 9mm */
#define OM_SURVIVAL_PRICE_TURRET 400     /* the sentry gun */
static int om_survival_bounty;           /* per zombie */
#define OM_SURVIVAL_WAVE_BONUS 100       /* per living survivor on a clear */
#define OM_SURVIVAL_START 200
static cvar_t *om_survival_zone_radius;
static cvar_t *om_survival_zone_shape;
static cvar_t *om_survival_test_zombies;
static cvar_t *om_survival_test_zombies_near_player;
static cvar_t *om_survival_test_ignore_spawnprotect;
static cvar_t *om_survival_test_zombie_class;
static cvar_t *om_survival_spawn_interval;
static cvar_t *om_survival_spawn_limit;
static cvar_t *om_survival_hidden_spawn;
static cvar_t *om_survival_auto_spawn;
static cvar_t *om_survival_zombie_team_spawns;
static cvar_t *om_survival_test_clear_zombies;
static cvar_t *om_survival_test_clear_after;
static cvar_t *om_survival_test_player_spot;
static cvar_t *om_survival_test_turret;   /* "x y z": spawn a test auto-gun, ping the nearest zombie from it */
static edict_t *om_survival_test_turret_ent;
static bool om_survival_test_turret_pinged;
static cvar_t *om_survival_test_money;    /* set the local survivor's wallet (test) */
static cvar_t *om_survival_test_buy;      /* "ammo"/"turret"/"deploy": simulate the use-key chain (test) */
static cvar_t *om_survival_test_corpse;   /* "x y z": kill the nearest zombie there (corpse visibility test) */
static cvar_t *om_survival_test_common_target;
static cvar_t *om_survival_zombie_bots;
static cvar_t *om_survival_common_infected;
static edict_t *om_survival_base;
static vec3_t om_survival_base_origin;
static vec3_t om_survival_base_angles;
static bool om_survival_test_zombies_spawned;
static float om_survival_next_spawn;
static int om_survival_spawned_total;
static int om_survival_wave;
static int om_survival_wave_spawned;
static float om_survival_next_wave;
static bool om_survival_finished;
static float om_survival_test_clear_time;
static vec3_t om_survival_spawn_history[16];
static int om_survival_spawn_history_count;

/* Keep the first two fields readable by the original preview HUD. */
static void GM_SurvivalWaveHUD(int left, int seconds = 0, bool ready = false)
{
	char now[64];
	if (om_survival_wave_hud->value) {
		if (om_survival_finished)
			return;
		Com_sprintf(now, sizeof now, "%d %d %d %d", om_survival_wave, left, seconds, (int)ready);
		if (GM_Progression()) {
			char roster[35];
			bool voting = seconds && FighterVoting();
			FighterRoster(roster, sizeof roster, voting);
			Com_sprintf(now + strlen(now), sizeof now - strlen(now), " %c:%s", voting ? 'r' : 'f', roster);
		}
	} else
		Com_sprintf(now, sizeof now, "%d %d", om_survival_wave, left);
	if (!strcmp(now, om_survival_hud_last))
		return;
	strcpy(om_survival_hud_last, now);
	gix.configstring(CS_SURVIVAL_WAVE, now);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CI_WAVE_HUD t %.2f %s\n", level.time, now);
}

static void GM_SurvivalWaveMessage(const char *text)
{
	if (om_survival_wave_hud->value)
		return;
	for (int i = 0; i < game.maxclients; i++) {
		edict_t *player = &g_edicts[i + 1];
		if (player->inuse && player->client && !player->client->pers.spectator)
			gi.centerprintf(player, "%s", text);
	}
}

/* Shop zone: use-key at the base flag buys 9mm (+100). Turret reload and the
 * turret purchase hook in here as well (one action key, context by place). */
namespace props {
int PropTurretAmmo(edict_t *t);
void PropTurretAddAmmo(edict_t *t, int rounds);
}

static int SurvivalMoney(edict_t *ent)
{
	int n = (int)(ent - g_edicts);
	return (n >= 1 && n <= game.maxclients) ? om_survival_money[n] : 0;
}

int GM_SurvivalMoneyStat(edict_t *ent)
{
	if (GM_Mode() != GM_SURVIVAL || !ent)
		return 0;
	return SurvivalMoney(ent);
}

/* horde bounties: a survivor (or his sentry) is paid per zombie */
void GM_SurvivalKillCredit(edict_t *attacker, edict_t *victim)
{
	if (GM_Mode() != GM_SURVIVAL || !victim || !(victim->spawnflags & SF_SURVIVAL_ZOMBIE))
		return;
	edict_t *who = attacker;
	if (who && who->classname && !strcmp(who->classname, "om_sentry"))
		who = who->activator; /* the buyer must not be ignored by collision traces */
	if (who && !who->client && who->owner && who->owner->client)
		who = who->owner; /* a sentry's kills pay its owner */
	if (!who || !who->client || who->client->pers.isbot || who->client->pers.spectator)
		return;
	int n = (int)(who - g_edicts);
	if (n < 1 || n > game.maxclients)
		return;
	om_survival_money[n] += who == attacker ? FighterBounty(who, om_survival_bounty) : om_survival_bounty;
}

enum shop_kind_t { SHOP_WEAPON, SHOP_AMMO, SHOP_GEAR, SHOP_ARMOR };
struct shop_offer_t {
	const char *key;
	shop_kind_t kind;
	int type, count, price;
	bool available() const {
		if (kind == SHOP_ARMOR && type) return FortEnabled();
		return kind != SHOP_GEAR || type != IT_LM || om_survival_shop_lm;
	}
	int cost(edict_t *buyer) const {
		return kind == SHOP_GEAR && type == IT_TURRET && FighterEngineer(buyer) ? price * 3 / 4 : price;
	}
};

static const shop_offer_t shop_offers[] = {
	{"knife",   SHOP_WEAPON, WP_KNIFE,       1,  50},
	{"pistol",  SHOP_WEAPON, WP_PISTOL1,     1, 100},
	{"magnum",  SHOP_WEAPON, WP_PISTOL2,     1, 200},
	{"smg",     SHOP_WEAPON, WP_MPISTOL,     1, 300},
	{"rifle",   SHOP_WEAPON, WP_ASSAULT,     1, 450},
	{"sniper",  SHOP_WEAPON, WP_SNIPER,      1, 500},
	{"slugger", SHOP_WEAPON, WP_SLUGGER,     1, 550},
	{"shotgun", SHOP_WEAPON, WP_SHOTGUN,     1, 300},
	{"mg",      SHOP_WEAPON, WP_MACHINEGUN,  1, 650},
	{"rocket",  SHOP_WEAPON, WP_ROCKET,      1, 800},
	{"pulse",   SHOP_WEAPON, WP_MPG,         1, 900},
	{"flame",   SHOP_WEAPON, WP_FLAMEGUN,    1, 700},
	{"knives",  SHOP_AMMO,   AM_KNIFE,       3,  30},
	{"9mm",     SHOP_AMMO,   AM_9MM,       100, OM_SURVIVAL_PRICE_AMMO},
	{"44",      SHOP_AMMO,   AM_44,         20,  60},
	{"shells",  SHOP_AMMO,   AM_SHELLS,     10,  70},
	{"556",     SHOP_AMMO,   AM_556,        60, 120},
	{"rockets", SHOP_AMMO,   AM_ROCKETS,     3, 120},
	{"battery", SHOP_AMMO,   AM_BATTERY,    30, 120},
	{"fuel",    SHOP_AMMO,   AM_FUEL,       30, 120},
	{"slugs",   SHOP_AMMO,   AM_SLUG,       10,  90},
	{"flash",   SHOP_GEAR,   IT_FLASHPACK,   1,  50},
	{"c4",      SHOP_GEAR,   IT_C4,          1, 150},
	{"lm",      SHOP_GEAR,   IT_LM,          1, 150},
	{"goggles", SHOP_GEAR,   IT_GOGGLES,   100, 100},
	{"claymore",SHOP_GEAR,   IT_CLAYMORE,    1, 150},
	{"medkit",  SHOP_GEAR,   IT_MEDKIT,      1,  75},
	{"grenade", SHOP_GEAR,   IT_GRENADE,     1,  50},
	{"sentry",  SHOP_GEAR,   IT_TURRET,      1, OM_SURVIVAL_PRICE_TURRET},
	{"armor",   SHOP_ARMOR,  0,             50, 100},
	{"wire",    SHOP_ARMOR,  FORT_WIRE,      1, 150},
	{"bags",    SHOP_ARMOR,  FORT_BAGS,      1, 100}
};

static void SurvivalSupplySound(edict_t *ent, bool armor = false)
{
	const char *sample = om_survival_shop_sound
		? (armor ? "dm/armorpu.wav" : "weapons/gpistol/cock.wav")
		: "Items/Pick-ups/Ammo.wav";
	gi.sound(ent, CHAN_AUTO, gi.soundindex(sample), 0.8f, ATTN_NORM, 0);
}

void CargoReward(edict_t *p, const char *opener)
{
	PlayerInventory *inv = p->client->inv;
	const shop_offer_t *missing[WP_HURTHAND];
	int count = 0, gun = 0;
	for (const auto &o : shop_offers)
		if (o.kind == SHOP_WEAPON && o.type != WP_KNIFE && o.available() && !inv->OwnsWeapon(o.type))
			missing[count++] = &o;
	const char *name = "ARSENAL COMPLETE";
	if (count) {
		// Every firearm has a dedicated slot. Never replace the held weapon.
		const auto &pick = *missing[(level.framenum + G_EdictNum(p)) % count];
		if (inv->GiveWeapon(pick.type, -1)) {
			gun = pick.type;
			name = pick.key;
		} else name = "AMMO ONLY";
	}
	inv->FillSurvivalCargo();
	SurvivalSupplySound(p);
	gi.centerprintf(p, "CARGO SECURED BY %s\n%s   /   FULL AMMO", opener, name);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("CARGO grant slot %d gun %d armor %d grenades %d LM %d\n", G_EdictNum(p), gun,
		           inv->Armor(), inv->ItemCount(IT_GRENADE), inv->ItemCount(IT_LM));
}

/* Compare only: match the HUD's millisecond tolerance. Float roundoff at
 * e.g. 24.3 + 10 must not leave the shop open for another server tick. */
static float SurvivalShopNow()
{
	return om_survival_shop_wait ? level.time + 0.001f : level.time;
}

bool FortBreak()
{
	return !level.intermissiontime && !om_survival_finished && SurvivalShopNow() < om_survival_next_wave &&
	       (om_survival_ready_since <= 0 || SurvivalShopNow() < om_survival_ready_since + 10);
}

bool FighterShopping(edict_t *p)
{
	return om_survival_panel[G_EdictNum(p)] != 0;
}

void GM_FighterCommand(edict_t *ent)
{
	if (!GM_IsClient(ent) || FighterReturn(ent, om_survival_money[G_EdictNum(ent)])) return;
	bool allowed = !om_survival_finished && SurvivalShopNow() < om_survival_next_wave &&
	               (om_survival_ready_since <= 0 || SurvivalShopNow() < om_survival_ready_since + 10);
	if (FighterChoose(ent, allowed)) {
		om_survival_panel[G_EdictNum(ent)] = 0;
		om_survival_ready_since = 0;
	}
}

/* Recheck the shop on every request. */
void GM_SurvivalBuy(edict_t *ent, const char *key)
{
	if (gm.mode != GM_SURVIVAL || !om_survival_shop || !GM_InGame(ent) || GM_IsBot(ent) ||
	    ent->client->pers.spectator || ent->health <= 0 || !ent->client->inv || !om_survival_base)
		return;
	if (om_survival_shop_wait && key && !strncmp(key, "close:", 6)) {
		/* A delayed close must not dismiss a newer panel or another player's. */
		unsigned &panel = om_survival_panel[G_EdictNum(ent)];
		char expected[16];
		Com_sprintf(expected, sizeof expected, "%u", panel);
		if (!strcmp(key + 6, expected))
			panel = 0;
		return;
	}
	if (om_survival_finished || SurvivalShopNow() >= om_survival_next_wave ||
	    (om_survival_ready_since > 0 && SurvivalShopNow() >= om_survival_ready_since + 10)) {
		gi.cprintf(ent, PRINT_HIGH, "SHOP: closed during waves\n");
		return;
	}
	vec3_t delta, point;
	VectorSubtract(ent->s.origin, om_survival_base_origin, delta);
	VectorCopy(om_survival_base_origin, point);
	point[2] += 16;
	if (VectorLength(delta) > 96 || gi.trace(ent->s.origin, NULL, NULL, point, ent, MASK_SOLID).fraction < 1) {
		gi.cprintf(ent, PRINT_HIGH, "SHOP: move closer to the base\n");
		return;
	}
	if (!key) {
		/* Opted-in clients draw their own panel. Send only this buyer the
		 * validated offers, never commands; receipts use the normal path. */
		if (om_survival_wave_hud->value && !strcmp(Info_ValueForKey(ent->client->pers.userinfo, "om_shop_ui"), "1")) {
			char list[768];
			Com_sprintf(list, sizeof list, "@shop1 %d %d %d", (int)om_survival_base_origin[0],
			            (int)om_survival_base_origin[1], (int)om_survival_base_origin[2]);
			if (om_survival_shop_wait) {
				static unsigned serial;
				if (!++serial)
					++serial;
				om_survival_panel[G_EdictNum(ent)] = serial;
				om_survival_ready_since = 0; /* even if closed again before the next tick */
				Com_sprintf(list + strlen(list), sizeof list - strlen(list), " wait:%u", serial);
				if (GM_Progression()) {
					FighterPanel(ent, true);
					GM_FighterTool(ent, false);
					gi.centerprintf(ent, "%s", "");
					Com_sprintf(list + strlen(list), sizeof list - strlen(list), " fighter:1");
				}
			}
			for (const auto &o : shop_offers) {
				if (!o.available())
					continue;
				Com_sprintf(list + strlen(list), sizeof list - strlen(list), " %d:%s:%d:%d",
				            (int)o.kind, o.key, o.count, o.cost(ent));
			}
			gi.cprintf(ent, PRINT_HIGH, "%s\n", list);
			return;
		}
		static const char *groups[] = {"Weapons", "Ammo", "Equipment", "Protection"};
		gi.cprintf(ent, PRINT_HIGH, "SHOP: $%d | cmd ombuy <name>\n", SurvivalMoney(ent));
		int group = -1;
		for (const auto &o : shop_offers) {
			if (!o.available())
				continue;
			if (group != o.kind) {
				group = o.kind;
				gi.cprintf(ent, PRINT_HIGH, "%s:\n", groups[group]);
			}
			gi.cprintf(ent, PRINT_HIGH, "  %s x%d $%d\n", o.key, o.count, o.cost(ent));
		}
		return;
	}
	int &money = om_survival_money[G_EdictNum(ent)];
	PlayerInventory *inv = ent->client->inv;
	for (const auto &o : shop_offers) {
		if (!o.available() || Q_stricmp(key, o.key))
			continue;
		int price = o.cost(ent);
		int count = money >= price ? o.count : money * o.count / price;
		if (count <= 0) {
			gi.cprintf(ent, PRINT_HIGH, "SHOP: insufficient funds ($%d)\n", money);
			return;
		}
		int given = 0;
		switch (o.kind) {
		case SHOP_WEAPON:
			if (!inv->OwnsWeapon(o.type) && inv->GiveWeapon(o.type, -1))
				given = 1;
			break;
		case SHOP_AMMO:
			/* AddAmmo returns success even on a clipped batch. Count accepted
			 * units, including fuel which goes straight into the gun. */
			if (o.type == AM_FUEL && !inv->OwnsWeapon(WP_FLAMEGUN)) {
				gi.cprintf(ent, PRINT_HIGH, "SHOP: flamethrower required\n");
				return;
			}
			while (given < count && inv->AddAmmo(o.type, 1))
				given++;
			break;
		case SHOP_GEAR: {
			int before = inv->ItemCount(o.type);
			int limit = o.type == IT_TURRET ? (FighterEngineer(ent) ? 6 : 1) : ItemCarryLimit(o.type);
			if (inv->AddItems(o.type, count, limit))
				given = inv->ItemCount(o.type) - before;
			break;
		}
		case SHOP_ARMOR: {
			if (o.type) {
				int &kits = FortKits(ent, o.type);
				if (kits < 16 && (!FortInventory() || inv->AddItems(FortItem(o.type), 1, 16))) {
					++kits;
					given = 1;
				}
				break;
			}
			int before = inv->Armor();
			inv->AddArmor(count);
			given = inv->Armor() - before;
			if (given && !before)
				PModel_ArmourChanged(ent, true);
			break;
		}
		}
		if (!given) {
			gi.cprintf(ent, PRINT_HIGH, "SHOP: %s already owned or full ($%d)\n", o.key, money);
			return;
		}
		int cost = (given * price + o.count - 1) / o.count;
		money -= cost;
		gi.cprintf(ent, PRINT_HIGH, "SHOP: %s +%d -$%d ($%d)\n", o.key, given, cost, money);
		SurvivalSupplySound(ent, o.kind == SHOP_ARMOR);
		return;
	}
	gi.cprintf(ent, PRINT_HIGH, "SHOP: unknown offer\n");
}

bool GM_SurvivalUseKey(edict_t *ent)
{
	if (GM_Mode() != GM_SURVIVAL || !ent || !ent->client || ent->health <= 0 ||
	    ent->client->pers.spectator || ent->client->pers.isbot)
		return false;
	PlayerInventory *inv = ent->client->inv;
	if (!inv)
		return false;
	if (GM_Progression() && CargoUse(ent)) return true;
	/* The rack is non-solid. Test only the visible part of the eye ray,
	 * stopping at the first gun, player or wall. Keep the shop's 96-unit limit. */
	edict_t *target = NULL;
	if (om_survival_armory_aim && om_survival_crate && om_survival_crate->s.renderfx == ARMORY_FX &&
	    !(om_survival_crate->svflags & SVF_NOCLIENT)) {
		vec3_t delta;
		VectorSubtract(ent->s.origin, om_survival_base_origin, delta);
		float distance = VectorLength(delta);
		if (distance <= 128) { // include the rack's half-width just outside buying range
			vec3_t eye, forward, end;
			VectorCopy(ent->s.origin, eye);
			eye[2] += ent->viewheight;
			AngleVectors(ent->client->v_angle, forward, NULL, NULL);
			VectorMA(eye, 128, forward, end);
			trace_t hit = gi.trace(eye, NULL, NULL, end, ent, MASK_SHOT);
			if (hit.startsolid || hit.allsolid)
				return false;
			if (G_SegmentHitsBox(eye, hit.endpos, om_survival_crate)) {
				if (distance > 96)
					return false;
				GM_SurvivalBuy(ent, NULL);
				return true;
			}
			if (!hit.ent || hit.ent == g_edicts)
				return false;
			target = hit.ent;
		}
	}
	/* next to a sentry the use key reloads it: 50 rounds of 9mm from the stock */
	if (SentryReload(ent, target))
		return true;
	{
		edict_t *best = NULL;
		float bd = 96.0f;
		for (int i = game.maxclients + 1; i < globals.num_edicts; i++) {
			edict_t *e = &g_edicts[i];
			if ((target && target != e) || !e->inuse || props::PropTurretAmmo(e) < 0)
				continue;
			vec3_t d;
			VectorSubtract(e->s.origin, ent->s.origin, d);
			float dist = VectorLength(d);
			if (dist < bd) { bd = dist; best = e; }
		}
		if (best) {
			if (inv->TakeAmmo(AM_9MM, 50)) {
				props::PropTurretAddAmmo(best, 50);
				gi.centerprintf(ent, "SENTRY +50 9MM (POOL %d)", props::PropTurretAmmo(best));
				SurvivalSupplySound(ent);
			} else
				gi.centerprintf(ent, "SENTRY: NEED 50 9MM (BUY AT THE %s)",
				                om_survival_base && !om_survival_base->item ? "BASE" : "FLAG");
			return true;
		}
	}
	if (target)
		return false; // no proximity purchase when aiming at something else
	vec3_t anchor;
	bool have_anchor = om_survival_base != NULL;
	if (have_anchor)
		VectorCopy(om_survival_base_origin, anchor);
	else
		have_anchor = GM_SurvivalPlayerBase(anchor);
	if (!have_anchor)
		return false;
	vec3_t d;
	VectorSubtract(ent->s.origin, anchor, d);
	if (VectorLength(d) > 256.0f)
		return false;
	if (om_survival_shop) {
		if (VectorLength(d) > 96 || SurvivalShopNow() >= om_survival_next_wave)
			return false;
		GM_SurvivalBuy(ent, NULL);
		return true;
	}
	bool ducked = (ent->client->ps.pmove.pm_flags & PMF_DUCKED) != 0;
	if (ducked) {
		if (SurvivalMoney(ent) < OM_SURVIVAL_PRICE_TURRET) {
			gi.centerprintf(ent, "SENTRY $%d — YOU HAVE $%d", OM_SURVIVAL_PRICE_TURRET,
			                SurvivalMoney(ent));
			return true;
		}
		if (inv->AddItems(IT_TURRET, 1, 1)) {
			om_survival_money[(int)(ent - g_edicts)] -= OM_SURVIVAL_PRICE_TURRET;
			gi.centerprintf(ent, "SHOP: SENTRY GUN -$%d ($%d)\nSELECT EQUIPMENT AND USE TO DEPLOY",
			                OM_SURVIVAL_PRICE_TURRET, SurvivalMoney(ent));
			SurvivalSupplySound(ent);
		} else
			gi.centerprintf(ent, "SENTRY ALREADY CARRIED");
		return true;
	}
	if (SurvivalMoney(ent) < OM_SURVIVAL_PRICE_AMMO) {
		gi.centerprintf(ent, "9MM $%d — YOU HAVE $%d", OM_SURVIVAL_PRICE_AMMO, SurvivalMoney(ent));
		return true;
	}
	if (inv->AddAmmo(AM_9MM, 100)) {
		om_survival_money[(int)(ent - g_edicts)] -= OM_SURVIVAL_PRICE_AMMO;
		gi.centerprintf(ent, "SHOP: +100 9MM -$%d ($%d)", OM_SURVIVAL_PRICE_AMMO, SurvivalMoney(ent));
		SurvivalSupplySound(ent);
	} else
		gi.centerprintf(ent, "9MM FULL");
	return true;
}

bool GM_SurvivalBaseAnchor(vec3_t out)
{
	if (GM_Mode() != GM_SURVIVAL || !om_survival_base)
		return false;
	VectorCopy(om_survival_base_origin, out);
	return true;
}

bool GM_SurvivalPlayerBase(vec3_t out)
{
	if (GM_Mode() != GM_SURVIVAL || !om_survival_base)
		return false;
	edict_t *best = NULL;
	float bestdistance = -1.0f;
	edict_t *spot = NULL;
	while ((spot = G_Find(spot, FOFS(classname), "info_player_team2")) != NULL) {
		vec3_t delta;
		VectorSubtract(spot->s.origin, om_survival_base->s.origin, delta);
		float distance = VectorLength(delta);
		if (distance > bestdistance) {
			best = spot;
			bestdistance = distance;
		}
	}
	if (!best)
		return false;
	VectorCopy(best->s.origin, out);
	return true;
}

static edict_t *GM_SurvivalZombieSpawnPoint(edict_t *base)
{
	edict_t *best = NULL;
	float bestdistance = -1.0f;
	const char *classes[] = {"info_player_team1", "info_player_deathmatch"};
	for (const char *classname : classes) {
		edict_t *spot = NULL;
		while ((spot = G_Find(spot, FOFS(classname), classname)) != NULL) {
			vec3_t d;
			VectorSubtract(spot->s.origin, base->s.origin, d);
			float distance = VectorLength(d);
			if (distance > bestdistance) {
				best = spot;
				bestdistance = distance;
			}
		}
		if (best)
			break;
	}
	return best;
}

static bool GM_SurvivalFindBaseSpawn(edict_t *base, edict_t *zombie, int ordinal, vec3_t out)
{
	if (!base || !zombie)
		return false;
	/* Start at the blue flag and move outward only when its trigger/model
	 * occupies the first positions.  The trace still finds the actual floor,
	 * so this remains safe on maps where the flag is on a ledge or platform. */
	static const float distances[] = {48.0f, 64.0f, 80.0f, 96.0f, 128.0f, 160.0f, 224.0f, 320.0f};
	const float phase = (float)(ordinal & 7) * (float)(M_PI / 4.0);
	for (int ring = 0; ring < (int)(sizeof distances / sizeof distances[0]); ring++) {
		for (int n = 0; n < 8; n++) {
			float a = phase + (float)n * (float)(M_PI / 4.0);
			vec3_t candidate, end;
			VectorSet(candidate, base->s.origin[0] + cosf(a) * distances[ring],
			          base->s.origin[1] + sinf(a) * distances[ring], base->s.origin[2] + 64.0f);
			VectorCopy(candidate, end);
			end[2] -= 256.0f;
			trace_t floor = gi.trace(candidate, zombie->mins, zombie->maxs, end, zombie, MASK_MONSTERSOLID);
			if (floor.startsolid || floor.allsolid || floor.fraction >= 1.0f || floor.plane.normal[2] < 0.7f)
				continue;
			VectorCopy(floor.endpos, candidate);
			bool repeated = false;
			for (int h = 0; h < om_survival_spawn_history_count; h++) {
				vec3_t delta;
				VectorSubtract(candidate, om_survival_spawn_history[h], delta);
				delta[2] = 0;
				if (DotProduct(delta, delta) < 72.0f * 72.0f) {
					repeated = true;
					break;
				}
			}
			if (repeated)
				continue;
			bool occupied = false;
			for (int i = 1; i < globals.num_edicts && !occupied; i++) {
				edict_t *other = &g_edicts[i];
				if (!other->inuse || other == zombie ||
				    (!other->client && !other->ai && !(other->spawnflags & SF_SURVIVAL_ZOMBIE)))
					continue;
				vec3_t delta;
				VectorSubtract(candidate, other->s.origin, delta);
				delta[2] = 0;
				if (DotProduct(delta, delta) < 72.0f * 72.0f)
					occupied = true;
			}
			if (occupied)
				continue;
			VectorCopy(candidate, out);
			return true;
		}
	}
	return false;
}

static bool GM_SurvivalFindTeamSpawn(edict_t *zombie, int ordinal, vec3_t out, vec3_t angles)
{
	if (!zombie)
		return false;
	edict_t *spots[64];
	int count = 0;
	edict_t *spot = NULL;
	while ((spot = G_Find(spot, FOFS(classname), "info_player_team1")) != NULL && count < 64)
		spots[count++] = spot;
	if (!count)
		return false;

	for (int n = 0; n < count; n++) {
		spot = spots[(ordinal + n) % count];
		vec3_t candidate, end;
		VectorCopy(spot->s.origin, candidate);
		candidate[2] += 64.0f;
		VectorCopy(candidate, end);
		end[2] -= 256.0f;
		trace_t floor = gi.trace(candidate, zombie->mins, zombie->maxs, end, zombie, MASK_MONSTERSOLID);
		if (floor.startsolid || floor.allsolid || floor.fraction >= 1.0f || floor.plane.normal[2] < 0.7f)
			continue;
		VectorCopy(floor.endpos, candidate);
		trace_t free = gi.trace(candidate, zombie->mins, zombie->maxs, candidate, zombie, MASK_MONSTERSOLID);
		if (free.startsolid || free.allsolid)
			continue;

		bool occupied = false;
		for (int i = 1; i < globals.num_edicts && !occupied; i++) {
			edict_t *other = &g_edicts[i];
			if (!other->inuse || other == zombie ||
			    (!other->client && !other->ai && !(other->spawnflags & SF_SURVIVAL_ZOMBIE)))
				continue;
			vec3_t delta;
			VectorSubtract(candidate, other->s.origin, delta);
			delta[2] = 0;
			if (DotProduct(delta, delta) < 72.0f * 72.0f)
				occupied = true;
		}
		if (occupied)
			continue;
		VectorCopy(candidate, out);
		VectorCopy(spot->s.angles, angles);
		return true;
	}
	return false;
}

static bool GM_SurvivalFindNearSpawn(edict_t *player, edict_t *zombie, int ordinal, vec3_t out)
{
	if (!player || !zombie)
		return false;
	static const float distances[] = {64.0f, 96.0f, 256.0f, 224.0f, 192.0f, 160.0f, 128.0f};
	const int count = (int)(sizeof distances / sizeof distances[0]);
	const float phase = (float)(ordinal & 7) * (float)(M_PI / 4.0);
	for (int ring = 0; ring < count; ring++) {
		for (int n = 0; n < 8; n++) {
			float a = phase + (float)n * (float)(M_PI / 4.0);
			vec3_t start, end, candidate;
			VectorSet(candidate, player->s.origin[0] + cosf(a) * distances[ring],
			          player->s.origin[1] + sinf(a) * distances[ring], player->s.origin[2] + 64.0f);
			VectorCopy(candidate, start);
			VectorCopy(candidate, end);
			end[2] -= 256.0f;
			trace_t floor = gi.trace(start, zombie->mins, zombie->maxs, end, zombie, MASK_MONSTERSOLID);
			if (floor.startsolid || floor.allsolid || floor.fraction >= 1.0f || floor.plane.normal[2] < 0.7f)
				continue;
			VectorCopy(floor.endpos, candidate);
			trace_t free = gi.trace(candidate, zombie->mins, zombie->maxs, candidate, zombie, MASK_MONSTERSOLID);
			if (free.startsolid || free.allsolid)
				continue;
			vec3_t zmin, zmax;
			for (int i = 0; i < 3; i++) {
				zmin[i] = candidate[i] + zombie->mins[i];
				zmax[i] = candidate[i] + zombie->maxs[i];
			}
			bool occupied = false;
			for (int i = 1; i < globals.num_edicts && !occupied; i++) {
				edict_t *other = &g_edicts[i];
				if (!other->inuse || other == zombie ||
				    (!other->client && !other->ai && !(other->spawnflags & SF_SURVIVAL_ZOMBIE)))
					continue;
				vec3_t omin, omax;
				for (int axis = 0; axis < 3; axis++) {
					omin[axis] = other->s.origin[axis] + other->mins[axis];
					omax[axis] = other->s.origin[axis] + other->maxs[axis];
				}
				vec3_t center_delta;
				VectorSubtract(candidate, other->s.origin, center_delta);
				center_delta[2] = 0;
				if (DotProduct(center_delta, center_delta) < 72.0f * 72.0f)
					occupied = true;
				if (zmin[0] < omax[0] && zmax[0] > omin[0] && zmin[1] < omax[1] && zmax[1] > omin[1] &&
				    zmin[2] < omax[2] && zmax[2] > omin[2])
					occupied = true;
			}
			if (occupied)
				continue;
			vec3_t approach, route_end;
			VectorSubtract(player->s.origin, candidate, approach);
			approach[2] = 0;
			if (VectorNormalize(approach) < 0.1f)
				continue;
			/* Keep the spawn test local: the AI's movement code performs the actual
			 * obstacle detour. A long line-of-sight test rejects valid map approaches. */
			VectorMA(candidate, 12.0f, approach, route_end);
			trace_t route = gi.trace(candidate, zombie->mins, zombie->maxs, route_end, zombie, MASK_MONSTERSOLID);
			if (route.startsolid || route.allsolid || route.fraction < 0.99f)
				continue;
			VectorCopy(candidate, out);
			return true;
		}
	}
	return false;
}

/* Check the final position, not the team anchor. Only opaque cover counts:
 * a window, another infected or looking away cannot hide a spawn. */
static bool GM_SurvivalSpawnExposed(const vec3_t origin, bool ranked = false)
{
	if (om_survival_auto_spawn->value && !ranked && autospawn::Exposed(origin))
		return true;
	if (!om_survival_hidden_spawn->value && !om_survival_auto_spawn->value)
		return false;
	for (int i = 1; i <= game.maxclients; i++) {
		edict_t *p = &g_edicts[i];
		if (!p->inuse || !p->client || p->client->pers.isbot ||
		    p->client->pers.spectator || p->health <= 0)
			continue;
		vec3_t eye;
		VectorAdd(p->s.origin, p->client->ps.viewoffset, eye);
		/* ClientBegin can precede the first view update. */
		if (VectorCompare(p->client->ps.viewoffset, vec3_origin))
			eye[2] += p->viewheight;
		/* Test centre and corners at chest, crown and feet. A single
		 * clear ray vetoes this spot even if the centre is behind a post. */
		static const float heights[] = {12, 40, -23};
		for (float height : heights) {
			for (int j = 0; j < 5; j++) {
				vec3_t at;
				VectorCopy(origin, at);
				at[2] += height;
				if (j) {
					at[0] += (j & 1) ? 16 : -16;
					at[1] += (j & 2) ? 16 : -16;
				}
				trace_t tr = gi.trace(eye, NULL, NULL, at, p, CONTENTS_SOLID);
				if (tr.fraction >= 1 || tr.startsolid) {
					if (gix.cvar_value("om_botdebug") >= 4)
						gi.dprintf("CI_SPAWN_DENY t %.2f viewer %d at %s eye %s probe %s\n",
						           level.time, i, vtos(origin), vtos(eye), vtos(at));
					return true;
				}
			}
		}
	}
	return false;
}

/* A batch can revisit a team spot before the previous bot has moved.
 * Probe from the original anchor, not the last displaced position. */
static bool GM_HordeSpawn(vec3_t origin)
{
	vec3_t mins = {-16, -16, -24}, maxs = {16, 16, 40};
	for (int k = 0; k <= 32; k++) {
		int ring = (k + 7) / 8;
		float a = k * (float)(M_PI / 4) + ring * 0.39f;
		vec3_t start, end;
		VectorSet(start, origin[0] + cosf(a) * ring * 64, origin[1] + sinf(a) * ring * 64, origin[2] + 24);
		VectorCopy(start, end);
		end[2] -= 88;
		trace_t floor = gi.trace(start, mins, maxs, end, NULL, MASK_PLAYERSOLID);
		if (floor.startsolid || floor.allsolid || floor.fraction >= 1 || floor.plane.normal[2] < 0.7f ||
		    (floor.ent && floor.ent->client))
			continue;
		floor.endpos[2] += 1;
		if (gi.trace(origin, NULL, NULL, floor.endpos, NULL, MASK_SOLID).fraction < 1)
			continue;
		bool occupied = false;
		for (int i = 1; i <= game.maxclients; i++) {
			if (!g_edicts[i].inuse)
				continue;
			vec3_t delta;
			VectorSubtract(floor.endpos, g_edicts[i].s.origin, delta);
			if (fabsf(delta[2]) < 64 && delta[0]*delta[0] + delta[1]*delta[1] < 56*56) {
				occupied = true;
				break;
			}
		}
		if (!occupied) {
			VectorCopy(floor.endpos, origin);
			return true;
		}
	}
	return false;
}

// Reserve the leading pack, not a compass bearing to a team spawn.
// The east yard routes away from the flag; only its upper gallery qualifies.
namespace intercept {
struct Route {
	const char *name;
	int side, columns, rows;
	vec3_t first, spacing;
	const vec3_t *path;
	int points;
};
static const vec3_t stairs[] = {{-464, 2008, 24}, {-320, 2012, 24}, {-274, 2014, 56},
	{-240, 2038, 88}, {-217, 2077, 120}, {-177, 2080, 152}, {-24, 2080, 152}, {32, 2152, 152}, {128, 2152, 156}};
static const vec3_t gallery[] = {{374, 2160, 152}, {200, 2160, 152}, {128, 2152, 156}};
static const Route west = {"west", -1, 2, 4, {-536, 1888, 24}, {72, 60, 0}, stairs, (int)(sizeof stairs / sizeof *stairs)};
static const Route east = {"east", 1, 3, 2, {258, 2138, 152}, {58, 62, 0}, gallery, (int)(sizeof gallery / sizeof *gallery)};
static const Route *route;
static vec3_t pads[8];
static int voices[2][2];
static bool enabled, released, guide;
static int waveBudget;

static int PackSize(const Route &r)
{
	return std::min(waveBudget, r.columns * r.rows);
}

static void Setup()
{
	route = NULL;
	released = false;
	enabled = gi.cvar("om_survival_intercept", "0", 0)->value && GM_Progression() &&
	          !Q_stricmp(level.mapname, "dm/nycctf1");
	guide = enabled && gi.cvar("om_survival_intercept_route", "0", 0)->value;
	if (!enabled) return;
	for (int update = 0; update < 2; ++update)
		for (int side = 0; side < 2; ++side) {
			char path[MAX_QPATH];
			Com_sprintf(path, sizeof path, "radio/%s_%s.wav", update ? "change" : "call", side ? "east" : "west");
			voices[update][side] = gix.FS_FileExists && gix.FS_FileExists(va("sound/%s", path)) ? gi.soundindex(path) : snd_talk;
		}
}

static void End()
{
	if (!route) return;
	route = NULL;
	released = false;
	gix.configstring(CS_SURVIVAL_INTERCEPT, "");
}

static bool Survivor(edict_t *p)
{
	return p->inuse && p->client && !p->client->pers.isbot && !p->client->pers.spectator && p->health > 0;
}

// Recheck the surveyed floor and headroom up to the common landing. Players
// may defend the corridor, but must never see a spawn or stand on its pad.
static bool Reserve(const Route &r)
{
	vec3_t mins = {-16,-16,-24}, maxs = {16,16,40};
	for (int i = 0; i < PackSize(r); ++i) {
		vec3_t top, bottom;
		VectorSet(top, r.first[0] + (i%r.columns)*r.spacing[0], r.first[1] + (i/r.columns)*r.spacing[1], r.first[2]+8);
		VectorCopy(top, bottom);
		bottom[2] -= 16;
		trace_t tr = gi.trace(top, mins, maxs, bottom, NULL, MASK_PLAYERSOLID);
		if (tr.startsolid || tr.fraction >= 1 || tr.plane.normal[2] < 0.7f || (tr.ent && tr.ent->client)) return false;
		VectorCopy(tr.endpos, pads[i]);
		pads[i][2] += 1;
		for (int j = 1; j <= game.maxclients; ++j) {
			edict_t *p = &g_edicts[j];
			if (!Survivor(p)) continue;
			vec3_t d;
			VectorSubtract(pads[i], p->s.origin, d);
			if (DotProduct(d,d) < 220*220) return false;
		}
		if (GM_SurvivalSpawnExposed(pads[i])) return false;
	}
	float floorZ = r.path[0][2];
	for (int i = 1; i < r.points; ++i) {
		vec3_t delta;
		VectorSubtract(r.path[i], r.path[i-1], delta);
		// At the inside bend the pack hops two 16-unit risers together.
		bool climb = delta[2] > 8;
		int steps = (int)(VectorLength(delta)/(climb ? 4 : 8)) + 1;
		for (int j = 1; j <= steps; ++j) {
			vec3_t top, bottom;
			VectorMA(r.path[i-1], (float)j/steps, delta, top);
			float expected = top[2];
			top[2] = floorZ + (climb ? 34 : 18);
			VectorCopy(top, bottom);
			bottom[2] = floorZ - 18;
			trace_t tr = gi.trace(top, mins, maxs, bottom, NULL, MASK_DEADSOLID);
			if (tr.startsolid || tr.fraction >= 1 || tr.plane.normal[2] < 0.7f || fabsf(tr.endpos[2]-expected) > 32) {
				if (gix.cvar_value("om_botdebug") >= 4) gi.dprintf("INTERCEPT blocked %s at %s\n", r.name, vtos(top));
				return false;
			}
			floorZ = tr.endpos[2];
		}
	}
	route = &r;
	return true;
}

static void Announce(int phase)
{
	gix.configstring(CS_SURVIVAL_INTERCEPT, va("radio %d %d", phase, route->side));
	if (phase != 2) {
		int cue = voices[phase == 3][route == &east];
		if (cue) gi.sound(&g_edicts[0], CHAN_AUTO, cue, 0.85f, ATTN_NONE, 0);
	}
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("INTERCEPT %s %s t %.2f phase %d pack %d\n", released ? "start" : "forecast",
		           route->name, level.time, phase, PackSize(*route));
}

static bool Eligible()
{
	return enabled && om_survival_wave_hud->value && om_survival_hidden_spawn->value &&
	       !om_survival_test_zombies_near_player->value && om_survival_spawn_limit->value <= 0 &&
	       game.maxclients > MAX_NET_CLIENTS && om_survival_zombie_team_spawns->value &&
	       om_survival_zombie_bots->value && om_survival_common_infected->value &&
	       fabsf(om_survival_base_origin[0]-128) < 1 && fabsf(om_survival_base_origin[1]-1892) < 1 &&
	       fabsf(om_survival_base_origin[2]-138) < 8;
}

static bool Forecast(int size)
{
	waveBudget = size;
	if (!Eligible() || (!Reserve(west) && !Reserve(east))) return false;
	Announce(1);
	return true;
}

static int Release(int count)
{
	if (!route || released) return 0;
	const Route *planned = route;
	if (!Eligible() || (!Reserve(*planned) && !Reserve(planned == &west ? east : west)) ||
	    count < PackSize(*route)) {
		End();
		return 0;
	}
	released = true;
	Announce(route == planned ? 2 : 3);
	return PackSize(*route);
}

static void CheckContact(int living)
{
	if (!released) return;
	bool contact = living < om_survival_wave_spawned;
	for (int i = 1; !contact && i <= game.maxclients; ++i) {
		edict_t *z = &g_edicts[i];
		if (!z->inuse || !(z->spawnflags & SF_SURVIVAL_ZOMBIE) || z->health <= 0) continue;
		for (int j = 1; j <= (int)maxclients->value; ++j) {
			edict_t *p = &g_edicts[j];
			if (!Survivor(p)) continue;
			vec3_t d;
			VectorSubtract(z->s.origin, p->s.origin, d);
			if (DotProduct(d,d) <= 160*160 && gi.trace(z->s.origin, NULL, NULL, p->s.origin, z, MASK_SOLID).fraction == 1) {
				contact = true;
				break;
			}
		}
	}
	if (!contact) return;
	if (gix.cvar_value("om_botdebug") >= 4) gi.dprintf("INTERCEPT contact t %.2f\n", level.time);
	End();
}
} // namespace intercept

namespace survival_events {
static bool shuffled;
static Deck deck(1);

static void Setup()
{
	shuffled = gi.cvar("om_survival_shuffle", "0", 0)->value && GM_Progression();
	if (!shuffled) return;
	// Independent of bot, weapon and skill draws. Seed once per map.
	std::random_device source;
	deck = Deck(source());
}

static void Forecast(int wave, int size)
{
	if (!shuffled) {
		MistForecast(wave, false);
		if (wave == 2) CargoForecast();
		if (wave == 4) NightForecast();
		if (wave == 6) intercept::Forecast(size);
		return;
	}
	deck.Draw(wave, [=](Event e) {
		switch (e) {
		case Cargo:     return CargoForecast();
		case Night:     return NightForecast();
		case Intercept: return intercept::Forecast(size);
		case Mist:      return MistForecast(wave, true);
		default:        return false;
		}
	});
}
} // namespace survival_events

static void GM_SurvivalSpawnTestZombies(edict_t *base, edict_t *player, int count_override = -1)
{
	int count = count_override >= 0 ? count_override : (int)om_survival_test_zombies->value;
	if (count <= 0)
		return;
	if (count > 16)
		count = 16;
	if (om_survival_spawn_limit && om_survival_spawn_limit->value > 0 &&
	    count > (int)om_survival_spawn_limit->value - om_survival_spawned_total)
		count = (int)om_survival_spawn_limit->value - om_survival_spawned_total;
	if (count <= 0)
		return;
	bool near_player = om_survival_test_zombies_near_player->value != 0;
	if (near_player && !player) {
		gi.dprintf("Zombie Survive: test zombie spawn failed: no player target\n");
		return;
	}
	if (gix.cvar_value("om_survival_zombie_bots") != 0.0f &&
	    (!near_player || gix.cvar_value("om_survival_common_infected") != 0.0f)) {
		/* Wave zombies are bot clients: the stock bot pipeline walks the CTF
		 * waypoint graph (doors, jumps, ladders, corner recovery), hunts
		 * visible survivors and fights with the knife. */
		bool team_spawn = om_survival_zombie_team_spawns &&
		                  om_survival_zombie_team_spawns->value != 0;
		/* rotate the blue spawns: a wave stacked on one spot locks itself in
		 * place (clients are player-solid to each other) */
		edict_t *spots[32];
		int nspots = 0;
		if (team_spawn) {
			edict_t *spot = NULL;
			while (nspots < 32 && (spot = G_Find(spot, FOFS(classname), "info_player_team1")) != NULL)
				spots[nspots++] = spot;
		}
		static int bot_spawn_cursor = 0;
		/* Keep excess members queued for the next vacancy, not a failed
		 * spawn attempt every half second while the whole pool is alive. */
		if (game.maxclients > MAX_NET_CLIENTS) {
			int available = 0;
			for (int n = (int)maxclients->value + 1; n <= game.maxclients; n++)
				if (!g_edicts[n].inuse)
					available++;
			if (count > available)
				count = available;
		}
		int pack = intercept::Release(count);
		// Never move the radio's lead group to another approach. The rest
		// of the wave competes for hidden sites, with no visible fallback.
		bool ranked = om_survival_auto_spawn->value && !near_player;
		autospawn::Site sites[16];
		for (int i = 0; i < count; i++) {
			vec3_t origin, angles;
			VectorCopy(base ? base->s.origin : vec3_origin, origin);
			VectorClear(angles);
			bool advance = i < pack;
			if (advance) {
				VectorCopy(intercept::pads[i], origin);
				angles[YAW] = intercept::route->side < 0 ? 0 : 180;
			} else if (ranked) {
				if (i == pack) {
					count = pack + autospawn::Select(spots, nspots, count - pack, sites);
					if (count == pack) break;
				}
				VectorCopy(sites[i - pack].pos, origin);
				angles[YAW] = atan2f(om_survival_base_origin[1] - origin[1], om_survival_base_origin[0] - origin[0]) * 180.0f / (float)M_PI;
			} else if (near_player) {
				float a = (float)i * (float)(M_PI / 2.0);
				origin[0] = player->s.origin[0] + cosf(a) * 96.0f;
				origin[1] = player->s.origin[1] + sinf(a) * 96.0f;
				origin[2] = player->s.origin[2];
				angles[YAW] = atan2f(player->s.origin[1] - origin[1], player->s.origin[0] - origin[0]) * 180.0f / (float)M_PI;
			} else if (nspots > 0) {
				edict_t *s = spots[bot_spawn_cursor % nspots];
				bot_spawn_cursor++;
				VectorCopy(s->s.origin, origin);
				VectorCopy(s->s.angles, angles);
				if (game.maxclients <= MAX_NET_CLIENTS && i >= nspots) {
					float a = (float)(i / nspots) * 2.4f;
					/* a wave spawns as a crowd: 72 u between bodies or the
					 * client-solid jam freezes the whole pack on the spot */
					origin[0] += cosf(a) * 72.0f;
					origin[1] += sinf(a) * 72.0f;
				}
			}
			if (!advance && !ranked && game.maxclients > MAX_NET_CLIENTS && !GM_HordeSpawn(origin))
				continue;
			if (GM_SurvivalSpawnExposed(origin, ranked && !advance))
				continue; /* leave quota pending; next batch rotates team spots */
			edict_t *z = Bot_SurvivalZombieSpawn(origin, angles[YAW]);
			if (!z) {
				gi.dprintf("Zombie Survive: bot zombie spawn failed: no free client slot\n");
				break;
			}
			if (advance && intercept::guide)
				Bot_SurvivalApproach(z, intercept::route->path, intercept::route->points);
			om_survival_spawned_total++;
		}
		return;
	}
	for (int i = 0; i < count; i++) {
		edict_t *zombie = G_Spawn();
		const char *zombie_class = om_survival_test_zombie_class && om_survival_test_zombie_class->string ?
			om_survival_test_zombie_class->string : "m_cas_mraider1";
		if (Q_stricmp(zombie_class, "m_cas_mraider1") && Q_stricmp(zombie_class, "m_cas_mraider2a") &&
		    Q_stricmp(zombie_class, "m_cas_mbrute") && Q_stricmp(zombie_class, "m_tok_mninja") &&
		    Q_stricmp(zombie_class, "m_nyc_mskinhead1") && Q_stricmp(zombie_class, "m_kos_mbrute1a") &&
		    Q_stricmp(zombie_class, "m_afr_mbrute") && Q_stricmp(zombie_class, "m_sib_mguard1") &&
		    Q_stricmp(zombie_class, "m_x_husky") && Q_stricmp(zombie_class, "m_x_rottweiler"))
			zombie_class = "m_cas_mraider1";
		zombie->classname = (char *)zombie_class;
		zombie->spawnflags |= ROSTER_SF_UNARMED | SF_SURVIVAL_ZOMBIE;
		if (near_player) {
			VectorCopy(player->s.angles, zombie->s.angles);
			VectorCopy(player->s.origin, zombie->s.origin);
		} else if (om_survival_zombie_team_spawns && om_survival_zombie_team_spawns->value != 0) {
			edict_t *spawn = GM_SurvivalZombieSpawnPoint(base);
			if (spawn) {
				VectorCopy(spawn->s.origin, zombie->s.origin);
				VectorCopy(spawn->s.angles, zombie->s.angles);
			} else {
				VectorCopy(om_survival_base_origin, zombie->s.origin);
				VectorCopy(om_survival_base_angles, zombie->s.angles);
			}
		} else {
			VectorCopy(base->s.origin, zombie->s.origin);
			VectorCopy(base->s.angles, zombie->s.angles);
		}
		zombie->s.origin[2] += 9;
		if (!Roster_CallSpawn(zombie)) {
			gi.dprintf("Zombie Survive: test zombie spawn failed for %d\n", i + 1);
			G_FreeEdict(zombie);
			continue;
		}
		/* Roster setup owns the incoming spawnflags.  Re-apply the mode marker
		 * after it returns; otherwise the entity looks like an ordinary idle
		 * raider to AI and never enters SurvivalPlan. */
		zombie->spawnflags |= ROSTER_SF_UNARMED | SF_SURVIVAL_ZOMBIE;
		vec3_t safe, spawn_angles;
		bool team_spawn = !near_player && om_survival_zombie_team_spawns &&
		                  om_survival_zombie_team_spawns->value != 0;
		int survival_spawn_node = 0;
		bool found = false;
		if (near_player)
			found = GM_SurvivalFindNearSpawn(player, zombie, i, safe);
		else if (team_spawn && gix.cvar_value("om_survival_wrs_route") != 0.0f)
			found = Bot_WaypointSurvivalSpawn(zombie->s.origin, zombie->mins, zombie->maxs,
			                                  zombie, safe, &survival_spawn_node);
		else if (team_spawn)
			found = GM_SurvivalFindTeamSpawn(zombie, om_survival_spawned_total + i, safe, spawn_angles);
		else
			found = GM_SurvivalFindBaseSpawn(base, zombie, om_survival_spawned_total + i, safe);
		if (!found) {
			gi.dprintf("Zombie Survive: test zombie %d/%d spawn failed: no free %s point\n", i + 1, count,
			           near_player ? "near-player" : (team_spawn ? "blue-team" : "base"));
			G_FreeEdict(zombie);
			continue;
		}
		if (GM_SurvivalSpawnExposed(safe)) {
			G_FreeEdict(zombie);
			continue;
		}
		VectorCopy(safe, zombie->s.origin);
		if (survival_spawn_node)
			gi.dprintf("Zombie Survive: WRS spawn node %d at %s\n", survival_spawn_node, vtos(safe));
		if (team_spawn)
			VectorCopy(spawn_angles, zombie->s.angles);
		gi.linkentity(zombie);
		if (!near_player && om_survival_spawn_history_count < 16)
			VectorCopy(safe, om_survival_spawn_history[om_survival_spawn_history_count++]);
		if (zombie->ai)
			zombie->ai->Wake(zombie);
		om_ai::DropToFloor(zombie, zombie->ai);
		if (!near_player && !zombie->groundentity) {
			vec3_t end;
			VectorCopy(zombie->s.origin, end);
			end[2] -= 256.0f;
			trace_t floor = gi.trace(zombie->s.origin, zombie->mins, zombie->maxs, end, zombie, MASK_MONSTERSOLID);
			if (!floor.startsolid && !floor.allsolid && floor.plane.normal[2] >= 0.7f) {
				VectorCopy(floor.endpos, zombie->s.origin);
				/* Some BSP floor traces return a valid plane with a null entity.
				 * The position is still a validated world floor; keep the AI in
				 * MOVETYPE_STEP instead of leaving it permanently airborne. */
				zombie->groundentity = floor.ent ? floor.ent : world;
				zombie->groundentity_linkcount = zombie->groundentity->linkcount;
				if (zombie->ai)
					zombie->ai->ground_linkcount = zombie->groundentity_linkcount;
				gi.linkentity(zombie);
			}
		}
		if (!near_player && !zombie->groundentity) {
			/* GM_SurvivalFindBaseSpawn already accepted a solid, walkable floor.
			 * Keep a world ground reference when the engine trace does not return
			 * an entity pointer; otherwise MOVETYPE_STEP refuses its first move. */
			zombie->groundentity = world;
			zombie->groundentity_linkcount = world->linkcount;
			if (zombie->ai)
				zombie->ai->ground_linkcount = world->linkcount;
		}
		if (player && zombie->ai) {
			zombie->spawnflags |= om_ai::SF_WAKE_AT_ONCE;
			zombie->ai->target = player;
			zombie->ai->Alert(zombie, level.time, player, player->s.origin);
			zombie->ai->had_player_record = true;
			zombie->ai->just_noticed = 0;
			zombie->ai->reaction_time = level.time - 1.0f;
			zombie->ai->profile[0] = 48.0f;
			zombie->ai->profile[1] = 96.0f;
			zombie->ai->low_priority = 0;
			for (om_ai::Decision *d : zombie->ai->decisions)
				if (d->Kind() == om_ai::DK_RETREAT)
					d->base_priority = -100;
			zombie->ai->current = nullptr;
			zombie->ai->queue.clear();
			if (gix.cvar_value("ai_trace") != 0)
				gi.dprintf("Zombie Survive: ai %d awake %d movetype %d ground %d wakeflag %d\n",
				           G_EdictNum(zombie), zombie->ai->awake, zombie->movetype,
				           zombie->groundentity ? G_EdictNum(zombie->groundentity) : 0,
				           (zombie->spawnflags & om_ai::SF_WAKE_AT_ONCE) != 0);
		}
		om_survival_spawned_total++;
		gi.dprintf("Zombie Survive: test zombie %d/%d spawned as %s at %s, unarmed flags 0x%x ai %d%s\n", i + 1, count,
		           zombie->classname, vtos(zombie->s.origin),
		           zombie->spawnflags, zombie->ai ? 1 : 0,
		           near_player ? " near-player" : (team_spawn ? " at-blue-team-spawn" : " at-base"));
	}
}

static int GM_SurvivalLivingZombies(void)
{
	int living = 0;
	/* wave zombies are monster entities or bot clients: scan every slot */
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *ent = &g_edicts[i];
		if (ent->inuse && (ent->spawnflags & SF_SURVIVAL_ZOMBIE) && ent->health > 0)
			living++;
	}
	return living;
}

// A visual marker only: no pickup, gravity, respawn or obstruction in the spawn lane.
static edict_t *GM_SurvivalCreateCrate(void)
{
	edict_t *e = G_Spawn();
	e->classname = (char *)"survival_supply_crate";
	e->solid = SOLID_NOT;
	e->movetype = MOVETYPE_NONE;
	e->svflags |= SVF_NOCLIENT;
	if (gi.cvar("om_survival_armory", "0", 0)->value) {
		// Find the floor first, then test headroom at rest, not above the spawn.
		vec3_t top, bottom, foot = {-32, -13, 0}, rim = {32, 13, 1};
		VectorCopy(om_survival_base_origin, top);
		VectorCopy(top, bottom);
		top[2] += 16;
		bottom[2] -= 128;
		trace_t floor = gi.trace(top, foot, rim, bottom, e, MASK_SOLID);
		rim[2] = 64;
		if (!floor.startsolid && !floor.allsolid && floor.fraction < 1 && floor.plane.normal[2] >= 0.99f &&
		    !gi.trace(floor.endpos, foot, rim, floor.endpos, e, MASK_SOLID).startsolid) {
			VectorCopy(foot, e->mins);
			VectorCopy(rim, e->maxs);
			VectorCopy(floor.endpos, e->s.origin);
			e->s.modelindex = 1;
			e->s.renderfx = ARMORY_FX;
			gi.linkentity(e);
			return e;
		}
	}
	gitem_t *box = FindItemByClassname("item_ammo_auto");
	if (!box || !GhoulSetModelSkinned(e, box->dir, box->model, box->skin, 2.0f, NULL, 0)) {
		G_FreeEdict(e);
		return NULL;
	}
	e->s.renderfx |= 0x00000008; // SPEC-002 RF_FULLBRIGHT: readable even in an unlit base
	GhoulSetTint(e, 0.75f, 0.9f, 0.85f, 1);
	e->ghoulInst->GetBounds(level.time, NULL, e->mins, e->maxs, 0, false);
	vec3_t start, end;
	VectorCopy(om_survival_base_origin, start);
	VectorCopy(start, end);
	start[2] += 16 - e->mins[2];
	end[2] -= 128;
	trace_t floor = gi.trace(start, e->mins, e->maxs, end, e, MASK_SOLID);
	if (e->maxs[2] <= e->mins[2] || floor.startsolid || floor.allsolid || floor.fraction == 1 ||
	    floor.plane.normal[2] < 0.99f) {
		G_FreeEdict(e);
		return NULL;
	}
	VectorCopy(floor.endpos, e->s.origin);
	gi.linkentity(e);
	return e;
}

// Mark the shop centre, not the (larger) use radius. Fit once per break;
// a ledge, a wall or a different storey must not suspend part of the ring.
static void GM_SurvivalShopRing(bool show)
{
	show = show && om_survival_base != NULL;
	edict_t *crate = om_survival_crate;
	if (crate && show != ((crate->svflags & SVF_NOCLIENT) == 0)) {
		if (show)
			crate->svflags &= ~SVF_NOCLIENT;
		else
			crate->svflags |= SVF_NOCLIENT;
		if (gix.cvar_value("om_botdebug"))
			gi.dprintf("SHOP_CRATE t %.2f ent %d show %d bottom %.2f height %.2f\n", level.time,
			           G_EdictNum(crate), show, crate->s.origin[2] + crate->mins[2], crate->maxs[2] - crate->mins[2]);
	}
	show = show && om_survival_ground_ring->value;
	if (show == om_survival_ring_active)
		return;
	om_survival_ring_active = show;
	if (!show) {
		gix.configstring(CS_SURVIVAL_ZONE, "");
		return;
	}
	vec3_t start, end;
	VectorCopy(om_survival_base_origin, start);
	VectorCopy(start, end);
	start[2] += 16;
	end[2] -= 128;
	trace_t floor = gi.trace(start, NULL, NULL, end, NULL, MASK_SOLID);
	if (floor.startsolid || floor.allsolid || floor.fraction == 1 || floor.plane.normal[2] < 0.7f)
		return;
	const vec3_t &normal = floor.plane.normal;
	// A small raised flag plinth can sit inside the circle. Fit the rim
	// to one common surface, not necessarily the top of that plinth.
	float radius, offset = 0;
	for (radius = 80; radius >= 16; radius -= 4) {
		int i;
		for (i = 0; i < 16; i++) {
			float a = i * (6.2831853f / 16);
			vec3_t dir = {cosf(a), sinf(a), 0};
			dir[2] = -DotProduct(dir, normal) / normal[2];
			VectorNormalize(dir);
			VectorMA(floor.endpos, radius, dir, end);
			VectorCopy(end, start);
			start[2] += 4;
			end[2] -= 12;
			trace_t edge = gi.trace(start, NULL, NULL, end, NULL, MASK_SOLID);
			float dz = 4 - edge.fraction * 16;
			if (!i)
				offset = dz;
			if (edge.startsolid || edge.allsolid || edge.fraction == 1 ||
			    DotProduct(edge.plane.normal, normal) < 0.99f || fabsf(dz - offset) > 0.15f)
				break;
		}
		if (i == 16)
			break;
	}
	if (radius < 16)
		return;
	floor.endpos[2] += offset;
	char msg[64];
	Com_sprintf(msg, sizeof msg, "shop %.2f %.2f %.2f %.3f %.3f %.3f %.0f", floor.endpos[0],
	            floor.endpos[1], floor.endpos[2], normal[0], normal[1], normal[2], radius);
	gix.configstring(CS_SURVIVAL_ZONE, msg);
	if (gix.cvar_value("om_botdebug"))
		gi.dprintf("SHOP_FLOOR t %.2f %s\n", level.time, msg);
}

bool GM_SurvivalEndRule(void)
{
	if (gm.mode != GM_SURVIVAL || om_survival_finished)
		return om_survival_finished;
	bool have_player = false;
	bool player_alive = false;
	for (int i = 0; i < game.maxclients; i++) {
		edict_t *player = &g_edicts[i + 1];
		/* survivors are humans: wave-zombie bots carry a client too */
		if (!player->inuse || !player->client || player->client->pers.isbot ||
		    player->client->pers.spectator)
			continue;
		have_player = true;
		if (player->health > 0)
			player_alive = true;
	}
	if (!have_player)
		return false;
	/* the only defeat: every survivor is dead.  A zombie standing on the
	 * base no longer ends the match (owner call 2026-12-19). */
	const char *message = NULL;
	if (!player_alive)
		message = "ZOMBIE WINS\nALL SURVIVORS ARE DOWN";
	if (!message)
		return false;
	om_survival_finished = true;
	if (GM_Progression()) {
		CargoEnd();
		NightEnd();
		MistEnd(false);
		intercept::End();
	}
	GM_SurvivalShopRing(false);
	if (om_survival_wave_hud->value)
		gix.configstring(CS_SURVIVAL_WAVE, "");
	for (int i = 0; i < game.maxclients; i++) {
		edict_t *player = &g_edicts[i + 1];
		if (player->inuse && player->client)
			gi.centerprintf(player, "%s", message);
	}
	gi.dprintf("Zombie Survive: %s\n", message);
	return true;
}

/* Connection entry, not respawn. Never inherit a previous occupant's balance. */
void GM_SurvivalResetWallet(edict_t *ent)
{
	if (GM_Progression() && GM_IsClient(ent))
		FighterConnect(ent);
	if (!om_survival_personal_wallet || !GM_IsClient(ent))
		return;
	int n = G_EdictNum(ent);
	om_survival_wallet_open[n] = false;
	om_survival_money[n] = 0;
}

void GM_SurvivalClientBegin(edict_t *ent)
{
	if (gm.mode != GM_SURVIVAL || !ent || !ent->client || ent->client->pers.spectator ||
	    ent->client->pers.isbot || !om_survival_base)
		return;
	/* A late survivor can join an active wave. Zero is a valid spent balance. */
	if (GM_Progression() && GM_IsClient(ent))
		FighterSpawn(ent);
	if (om_survival_personal_wallet && GM_IsClient(ent)) {
		int n = G_EdictNum(ent);
		om_survival_panel[n] = 0; /* new connection or immediate respawn */
		bool first = !om_survival_wallet_open[n];
		if (first) {
			om_survival_money[n] = OM_SURVIVAL_START;
			om_survival_wallet_open[n] = true;
		}
		if ((first || om_survival_test_zombies_spawned) && gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_WALLET t %.2f slot %d balance %d\n", level.time, n, om_survival_money[n]);
	}
	if (om_survival_test_zombies_spawned)
		return;
	if (gix.cvar_value("om_survival_wrs_route") != 0.0f) {
		int waypoint_count = 0, waypoint_paths = 0, waypoint_ready = 0;
		Bot_WaypointStatus(&waypoint_count, &waypoint_paths, &waypoint_ready);
		if (!waypoint_ready)
			return;
	}
	om_survival_test_zombies_spawned = true;
	if (!om_survival_personal_wallet) {
		int n = (int)(ent - g_edicts);
		if (n >= 1 && n <= game.maxclients && om_survival_money[n] == 0)
			om_survival_money[n] = OM_SURVIVAL_START; /* first wallet */
	}
	if (om_survival_test_ignore_spawnprotect->value)
		ent->client->spawnprotect_time = 0;
	if (om_survival_test_player_spot && om_survival_test_player_spot->string &&
	    om_survival_test_player_spot->string[0]) {
		/* Test hook: place the survivor on the assault route instead of the
		 * sealed team spawn, so pursuit and melee can be verified. */
		float x = 0, y = 0, z = 0, yaw = 0;
		if (sscanf(om_survival_test_player_spot->string, "%f %f %f %f", &x, &y, &z, &yaw) >= 3) {
			VectorSet(ent->s.origin, x, y, z);
			ent->s.angles[YAW] = yaw;
			VectorClear(ent->velocity);
			gi.linkentity(ent);
		}
	}
	if (om_survival_base->item && !om_survival_wave_hud->value)
		gi.centerprintf(ent, "ZOMBIE SURVIVE\nBLUE FLAG: ZOMBIE SPAWN\nRED FLAG: PLAYER BASE\nWAVE 1 ACTIVE");
	gi.dprintf("Zombie Survive: player %d team %d spawn %s\n", G_EdictNum(ent), ent->client->resp.team,
	           vtos(ent->s.origin));
	GM_SurvivalSpawnTestZombies(om_survival_base, ent);
	om_survival_test_clear_time = om_survival_test_clear_after && om_survival_test_clear_after->value > 0.0f
		? level.time + om_survival_test_clear_after->value : 0.0f;
	if (om_survival_test_clear_zombies && om_survival_test_clear_zombies->value != 0) {
		for (int i = 1; i < globals.num_edicts; i++) {
			edict_t *zombie = &g_edicts[i];
			if (zombie->inuse && (zombie->spawnflags & SF_SURVIVAL_ZOMBIE) && zombie->health > 0)
				zombie->health = 0;
		}
		gix.cvar_set("om_survival_test_clear_zombies", "0");
		gi.dprintf("Zombie Survive: test cleared wave %d\n", 1);
	}
	om_survival_wave = 1;
	om_survival_wave_spawned = om_survival_spawned_total;
	om_survival_next_wave = 0;
	om_survival_next_spawn = level.time + (om_survival_spawn_interval ? om_survival_spawn_interval->value : 0.0f);
}

void GM_SurvivalFrame(void)
{
	if (gm.mode != GM_SURVIVAL || !om_survival_base || !om_survival_spawn_interval ||
	    om_survival_spawn_interval->value <= 0 || !om_survival_spawn_limit)
		return;
	if (GM_Progression()) {
		if (level.intermissiontime) {
			CargoEnd();
			NightEnd();
			MistEnd(false);
			intercept::End();
			return;
		}
		if (GM_SurvivalEndRule()) return;
		MistFrame();
		FighterFrame();
		if (FortEnabled()) FortFrame();
	}
	/* test hook: kill the nearest zombie to "x y z" (corpse visibility) */
	if (om_survival_test_corpse && om_survival_test_corpse->string[0]) {
		vec3_t at;
		if (sscanf(om_survival_test_corpse->string, "%f %f %f", &at[0], &at[1], &at[2]) == 3) {
			edict_t *best = NULL;
			float bd = 1e9f;
			for (int i = 1; i < globals.num_edicts; i++) {
				edict_t *z = &g_edicts[i];
				if (!z->inuse || !(z->spawnflags & SF_SURVIVAL_ZOMBIE) || z->health <= 0)
					continue;
				vec3_t d;
				VectorSubtract(z->s.origin, at, d);
				float dd = VectorLength(d);
				if (dd < bd) {
					bd = dd;
					best = z;
				}
			}
			if (best && bd < 300.0f) {
				/* attacker = the world: a zombie attacker is rejected as
				 * horde friendly fire and the "kill" silently does nothing */
				T_Damage(best, best, &g_edicts[0], vec3_origin, best->s.origin, vec3_origin, 9999, 0, 0, MOD_KNIFE_SLASH);
				gi.dprintf("Zombie Survive: test corpse kill ent %d at %.0f %.0f %.0f\n",
				           G_EdictNum(best), best->s.origin[0], best->s.origin[1], best->s.origin[2]);
				gix.cvar_set("om_survival_test_corpse", "");
			}
		}
	}
	/* test hooks: set the wallet, then simulate the use-key chain for the
	 * local survivor (ammo buy, turret buy, deploy) — headless verification */
	{
		edict_t *hum = NULL;
		for (int i = 1; i <= game.maxclients; i++) {
			edict_t *p = &g_edicts[i];
			if (p->inuse && p->client && !p->client->pers.isbot &&
			    !p->client->pers.spectator && p->health > 0) {
				hum = p;
				break;
			}
		}
		if (hum) {
			int hn = (int)(hum - g_edicts);
			/* Pair the first survivor with CI_POS on the server clock. */
			if (gix.cvar_value("om_botdebug") >= 8)
				gi.dprintf("CI_PREY ent %d t %.2f at (%.2f %.2f %.2f)\n", hn, level.time,
				           hum->s.origin[0], hum->s.origin[1], hum->s.origin[2]);
			if (om_survival_test_money && om_survival_test_money->value > 0) {
				om_survival_money[hn] = (int)om_survival_test_money->value;
				gi.dprintf("Zombie Survive: test wallet %d\n", om_survival_money[hn]);
				gix.cvar_set("om_survival_test_money", "0");
			}
			if (om_survival_test_buy && om_survival_test_buy->string[0]) {
				const char *what = om_survival_test_buy->string;
				int before = om_survival_money[hn];
				bool duck = !strcmp(what, "turret");
				short saved_flags = hum->client->ps.pmove.pm_flags;
				if (duck)
					hum->client->ps.pmove.pm_flags |= PMF_DUCKED;
				bool used = !strcmp(what, "deploy")
				            ? (WeaponUseTurret(hum, NULL) != 0)
				            : GM_SurvivalUseKey(hum);
				hum->client->ps.pmove.pm_flags = saved_flags;
				gi.dprintf("Zombie Survive: test buy %s -> %s, wallet %d -> %d, turrets carried %d\n", what,
				           used ? "OK" : "REFUSED", before, om_survival_money[hn],
				           hum->client->inv ? hum->client->inv->ItemCount(IT_TURRET) : -1);
				gix.cvar_set("om_survival_test_buy", "");
			}
		}
	}
	if (om_survival_test_turret && om_survival_test_turret->string[0]) {
		float x = 0, y = 0, z = 0;
		if (sscanf(om_survival_test_turret->string, "%f %f %f", &x, &y, &z) >= 3) {
			extern void ED_CallSpawn(edict_t *);
			om_survival_test_turret_ent = G_Spawn();
			om_survival_test_turret_ent->classname = (char *)"misc_generic_gun_auto";
			VectorSet(om_survival_test_turret_ent->s.origin, x, y, z);
			ED_CallSpawn(om_survival_test_turret_ent);
			om_survival_test_turret_pinged = false;
			gi.dprintf("Zombie Survive: test turret ent %d at %.0f %.0f %.0f\n",
			           G_EdictNum(om_survival_test_turret_ent), x, y, z);
		}
		gix.cvar_set("om_survival_test_turret", "");
	}
	/* the ping retries until a wave zombie exists to answer it */
	if (om_survival_test_turret_ent && om_survival_test_turret_ent->inuse &&
	    !om_survival_test_turret_pinged) {
		edict_t *best = NULL;
		float bd = 1e9f;
		for (int i = 1; i <= game.maxclients; i++) {
			edict_t *zc = &g_edicts[i];
			if (zc->inuse && (zc->spawnflags & SF_SURVIVAL_ZOMBIE) && zc->health > 0) {
				vec3_t delta;
				VectorSubtract(zc->s.origin, om_survival_test_turret_ent->s.origin, delta);
				float d = VectorLength(delta);
				if (d < bd) { bd = d; best = zc; }
			}
		}
		if (best) {
			Bot_Damaged(best, om_survival_test_turret_ent);
			om_survival_test_turret_pinged = true;
			gi.dprintf("Zombie Survive: test turret pinged zombie %d\n", G_EdictNum(best));
		}
	}
	if (!om_survival_test_zombies_spawned) {
		for (int i = 0; i < game.maxclients; i++) {
			edict_t *player = &g_edicts[i + 1];
			if (player->inuse && player->client && !player->client->pers.isbot &&
			    !player->client->pers.spectator && player->health > 0) {
				GM_SurvivalClientBegin(player);
				break;
			}
		}
		if (!om_survival_test_zombies_spawned)
			return;
	}
	int initial_size = om_survival_test_zombies->value > 0 ? (int)om_survival_test_zombies->value : 3;
	/* waves double (owner call): 3, 6, 12, 24... capped for sanity */
	int wave_size = initial_size;
	for (int w = 1; w < om_survival_wave && wave_size < 64; w++)
		wave_size *= 2;
	const int next_size = wave_size < 64 ? wave_size * 2 : (GM_Progression() ? wave_size : 64);
	/* HUD: wave number and zombies left in this wave (alive + unspawned) */
	{
		int living = GM_SurvivalLivingZombies();
		if (GM_Progression()) NightFrame(om_survival_wave_spawned, living);
		intercept::CheckContact(living);
		int left = living + (wave_size - om_survival_wave_spawned);
		if (level.framenum % 10 == 0 && gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_LIVE t %.2f living %d wave %d spawned %d\n", level.time, living, om_survival_wave, om_survival_wave_spawned);
		if (!om_survival_wave_hud->value || left > 0)
			GM_SurvivalWaveHUD(left);
	}
	if (om_survival_test_clear_time > 0.0f && level.time >= om_survival_test_clear_time) {
		for (int i = 1; i < globals.num_edicts; i++) {
			edict_t *zombie = &g_edicts[i];
			if (zombie->inuse && (zombie->spawnflags & SF_SURVIVAL_ZOMBIE) && zombie->health > 0)
				zombie->health = 0;
		}
		om_survival_test_clear_time = 0.0f;
		gi.dprintf("Zombie Survive: timed test cleared wave %d\n", om_survival_wave);
	}
	if (om_survival_test_clear_zombies && om_survival_test_clear_zombies->value != 0) {
		for (int i = 1; i < globals.num_edicts; i++) {
			edict_t *zombie = &g_edicts[i];
			if (zombie->inuse && (zombie->spawnflags & SF_SURVIVAL_ZOMBIE) && zombie->health > 0)
				zombie->health = 0;
		}
		gix.cvar_set("om_survival_test_clear_zombies", "0");
		gi.dprintf("Zombie Survive: test cleared wave %d\n", om_survival_wave);
	}
	if (om_survival_wave_spawned >= wave_size) {
		if (GM_SurvivalLivingZombies() != 0) {
			if (GM_Progression()) CargoFrame();
			return;
		}
		if (om_survival_next_wave == 0) {
			float pause = om_survival_wave_pause ? om_survival_wave_pause->value : 60.0f;
			if (pause < 3.0f)
				pause = 3.0f;
			om_survival_next_wave = level.time + pause;
			om_survival_ready_since = 0;
			char shop[160];
			Com_sprintf(shop, sizeof shop, "WAVE CLEARED\nSHOP AT THE %s: USE = +100 9MM $150, DUCK+USE = SENTRY $400\n"
			            "ALL IN THE ZONE 10S = NEXT WAVE NOW", om_survival_base->item ? "FLAG" : "BASE");
			GM_SurvivalWaveMessage(om_survival_shop ? "WAVE CLEARED\nUSE AT THE BASE: SUPPLIES" : shop);
			/* wave bonus to every living survivor */
			for (int i = 1; i <= game.maxclients; i++) {
				edict_t *p = &g_edicts[i];
				if (!p->inuse || !p->client || p->client->pers.isbot ||
				    p->client->pers.spectator || p->health <= 0)
					continue;
				om_survival_money[i] += OM_SURVIVAL_WAVE_BONUS;
				if (!om_survival_wave_hud->value)
					gi.centerprintf(p, "WAVE CLEARED +$%d\nBALANCE $%d", OM_SURVIVAL_WAVE_BONUS,
					                om_survival_money[i]);
			}
			if (GM_Progression()) {
				CargoEnd();
				NightEnd();
				MistEnd(true);
				intercept::End();
				survival_events::Forecast(om_survival_wave + 1, next_size);
				FighterClear(om_survival_wave);
			}
			gi.dprintf("Zombie Survive: wave %d cleared, intermission %.0fs\n", om_survival_wave, pause);
		}
		/* ready check: every living survivor inside the shop zone for 10 s
		 * starts the next wave at once */
		{
			vec3_t anchor;
			bool have = false, allin = true, shopping = false;
			/* the zone is the flag itself, not the nearest spawn point */
			bool have_anchor = om_survival_base != NULL;
			if (have_anchor)
				VectorCopy(om_survival_base_origin, anchor);
			else
				have_anchor = GM_SurvivalPlayerBase(anchor);
			if (have_anchor) {
				for (int i = 1; i <= game.maxclients; i++) {
					edict_t *p = &g_edicts[i];
					if (!p->inuse || !p->client || p->client->pers.isbot ||
					    p->client->pers.spectator || p->health <= 0) {
						om_survival_panel[i] = 0;
						continue;
					}
					have = true;
					vec3_t d;
					VectorSubtract(p->s.origin, anchor, d);
					if (VectorLength(d) > 256.0f)
						allin = false;
					if (GM_Progression() && FighterPanel(p, false)) shopping = true;
					if (om_survival_shop_wait && om_survival_panel[i]) {
						/* Match HUD_ShopActive's quantized anchor and close radius, not the ready zone. */
						for (int k = 0; k < 3; ++k)
							d[k] = p->s.origin[k] - (int)anchor[k];
						if (VectorLength(d) > 98 || !om_survival_wave_hud->value || p->client->resp.spectator ||
						    strcmp(Info_ValueForKey(p->client->pers.userinfo, "om_shop_ui"), "1"))
							om_survival_panel[i] = 0;
						else
							shopping = true;
					}
				}
			}
			if (FighterVoting() && om_survival_wave_hud->value) {
				if (FightersReady()) om_survival_next_wave = level.time;
			} else if (have && allin && !shopping) {
				if (om_survival_ready_since <= 0.0f)
					om_survival_ready_since = level.time;
				float left = 10.0f - (level.time - om_survival_ready_since);
				if (left <= (om_survival_shop_wait ? 0.001f : 0.0f)) {
					om_survival_next_wave = level.time; /* start now */
					GM_SurvivalWaveMessage("READY\nNEXT WAVE NOW");
				} else if (level.time >= om_survival_ready_note) {
					om_survival_ready_note = level.time + 2.0f;
					char msg[64];
					Com_sprintf(msg, sizeof msg, "ALL IN ZONE: WAVE IN %ds", (int)(left + 0.5f));
					GM_SurvivalWaveMessage(msg);
				}
			} else
				om_survival_ready_since = 0.0f;
			if (gix.cvar_value("om_botdebug") && level.time >= om_survival_ready_note - 1.0f) {
				static float dbg_next;
				if (level.time >= dbg_next) {
					dbg_next = level.time + 2.0f;
					gi.dprintf("READYDBG have %d allin %d since %.1f\n", (int)have, (int)allin,
					           om_survival_ready_since);
					for (int i = 1; i <= game.maxclients; i++) {
						edict_t *p = &g_edicts[i];
						if (p->inuse && p->client && !p->client->pers.isbot &&
						    !p->client->pers.spectator && p->health > 0) {
							vec3_t anchor2, dd;
							if (GM_SurvivalPlayerBase(anchor2)) {
								VectorSubtract(p->s.origin, anchor2, dd);
								gi.dprintf("READYDBG player org %.0f %.0f %.0f anchor %.0f %.0f %.0f dist %.0f\n",
								           p->s.origin[0], p->s.origin[1], p->s.origin[2],
								           anchor2[0], anchor2[1], anchor2[2], VectorLength(dd));
							}
							break;
						}
					}
				}
			}
		}
		/* The retained marker and legacy debug boxes are mutually exclusive. */
		GM_SurvivalShopRing(SurvivalShopNow() < om_survival_next_wave && !om_survival_finished);
		if (!om_survival_ground_ring->value && level.time >= om_survival_zone_pulse) {
			om_survival_zone_pulse = level.time + 0.5f;
			vec3_t anchor;
			bool have_anchor = om_survival_base != NULL;
			if (have_anchor)
				VectorCopy(om_survival_base_origin, anchor);
			else
				have_anchor = GM_SurvivalPlayerBase(anchor);
			if (have_anchor) {
				for (int k = 0; k < 16; k++) {
					float a0 = (float)k / 16.0f * 6.2832f, a1 = (float)(k + 1) / 16.0f * 6.2832f;
					vec3_t mn = {anchor[0] + cosf(a0) * 160.0f, anchor[1] + sinf(a0) * 160.0f, anchor[2] + 2.0f};
					vec3_t mx = {anchor[0] + cosf(a1) * 160.0f, anchor[1] + sinf(a1) * 160.0f, anchor[2] + 3.0f};
					gi.WriteByte(svc_temp_entity);
					gi.WriteByte(64);
					gi.WritePosition(mn);
					gi.WritePosition(mx);
					gi.WriteByte(0);
					gi.WriteByte(250);
					gi.WriteByte(0);
					gi.multicast(anchor, MULTICAST_PVS);
				}
			}
		}
		if (SurvivalShopNow() < om_survival_next_wave) {
			if (om_survival_wave_hud->value) {
				float deadline = om_survival_next_wave;
				bool ready = om_survival_ready_since > 0 && om_survival_ready_since + 10 < deadline;
				if (ready)
					deadline = om_survival_ready_since + 10;
				int seconds = (int)ceilf(deadline - level.time - 0.001f);
				GM_SurvivalWaveHUD(0, seconds > 0 ? seconds : 1, ready);
			}
			return;
		}
		gi.dprintf("Zombie Survive: wave %d cleared\n", om_survival_wave);
		om_survival_wave++;
		if (GM_Progression())
			for (int i = 1; i <= game.maxclients; ++i) FighterPanel(&g_edicts[i], true);
		om_survival_wave_spawned = 0;
		om_survival_next_wave = 0;
		if (GM_Progression()) {
			CargoStart();
			MistStart();
		}
		om_survival_ready_since = 0;
		memset(om_survival_panel, 0, sizeof om_survival_panel);
		char wave_message[64];
		Com_sprintf(wave_message, sizeof wave_message, "WAVE %d\nINCOMING", om_survival_wave);
		GM_SurvivalWaveMessage(wave_message);
		if (GM_Progression()) NightStart(next_size);
		// This tick also spawns the first batch, normally paced by the old
		// wave size. Keep a smaller wave's radio group together (3 -> 6).
		if (survival_events::shuffled && intercept::route && wave_size < intercept::PackSize(*intercept::route))
			wave_size = next_size;
		if (om_survival_wave_hud->value)
			GM_SurvivalWaveHUD(next_size);
		gi.dprintf("Zombie Survive: wave %d started, size %d\n", om_survival_wave, next_size);
	} else if (GM_Progression()) CargoFrame();
	if ((om_survival_spawn_limit->value > 0 && om_survival_spawned_total >= (int)om_survival_spawn_limit->value) ||
	    level.time < om_survival_next_spawn)
		return;
	for (int i = 0; i < game.maxclients; i++) {
		edict_t *player = &g_edicts[i + 1];
		if (!player->inuse || !player->client || player->client->pers.isbot ||
		    player->client->pers.spectator || player->health <= 0)
			continue;
		/* fill every free client slot back to back: the horde streams in,
		 * the 0.5 s pacing only keeps the spawn traces readable */
		int before = om_survival_spawned_total;
		int count = NightQuota(om_survival_wave_spawned, wave_size - om_survival_wave_spawned);
		GM_SurvivalSpawnTestZombies(om_survival_base, player, count);
		om_survival_wave_spawned += om_survival_spawned_total - before;
		om_survival_next_spawn = NightNext(om_survival_wave_spawned, om_survival_spawned_total - before);
		return;
	}
}

void GM_SurvivalLevelSetup(void)
{
	if (gm.mode != GM_SURVIVAL)
		return;
	om_survival_base = NULL;
	om_survival_crate = NULL;
	om_survival_test_zombies_spawned = false;
	om_survival_test_turret_ent = NULL;
	om_survival_test_turret_pinged = false;
	SentryLevelSetup();
	FighterSetup();
	FortSetup();
	CargoSetup();
	NightSetup();
	intercept::Setup();
	survival_events::Setup();
	om_survival_zone_visual = gi.cvar("om_survival_zone_visual", "0", 0);
	om_survival_ground_ring = gi.cvar("om_survival_ground_ring", "0", 0);
	om_survival_wave_hud = gi.cvar("om_survival_wave_hud", "0", 0);
	om_survival_shop = gi.cvar("om_survival_shop", "0", 0)->value != 0;
	om_survival_shop_lm = gi.cvar("om_survival_shop_lm", "0", 0)->value != 0;
	om_survival_armory_aim = gi.cvar("om_survival_armory_aim", "0", 0)->value != 0;
	om_survival_shop_wait = gi.cvar("om_survival_shop_wait", "0", 0)->value != 0 && om_survival_shop;
	if (GM_Progression() && om_survival_shop) om_survival_shop_wait = true;
	memset(om_survival_panel, 0, sizeof om_survival_panel);
	om_survival_shop_sound = gi.cvar("om_survival_shop_sound", "0", 0)->value != 0;
	om_survival_personal_wallet = gi.cvar("om_survival_personal_wallet", "0", 0)->value != 0 || om_survival_shop;
	float bounty = gi.cvar("om_survival_bounty", "100", 0)->value;
	om_survival_bounty = bounty >= 100 ? 100 : (bounty > 0 ? (int)bounty : 0);
	om_survival_hud_last[0] = 0;
	om_survival_ring_active = false;
	om_survival_wave_pause = gi.cvar("om_survival_wave_pause", "60", CVAR_ARCHIVE);
	om_survival_zone_radius = gi.cvar("om_survival_zone_radius", "1024", CVAR_ARCHIVE);
	om_survival_zone_shape = gi.cvar("om_survival_zone_shape", "circle", 0);
	om_survival_test_zombies = gi.cvar("om_survival_test_zombies", "3", 0);
	om_survival_test_zombies_near_player = gi.cvar("om_survival_test_zombies_near_player", "0", 0);
	om_survival_test_ignore_spawnprotect = gi.cvar("om_survival_test_ignore_spawnprotect", "0", 0);
	om_survival_test_zombie_class = gi.cvar("om_survival_test_zombie_class", "m_cas_mraider1", 0);
	om_survival_spawn_interval = gi.cvar("om_survival_spawn_interval", "4", 0);
	om_survival_hidden_spawn = gi.cvar("om_survival_hidden_spawn", "0", 0);
	om_survival_auto_spawn = gi.cvar("om_survival_auto_spawn", "0", 0);
	om_survival_spawn_limit = gi.cvar("om_survival_spawn_limit", "0", 0); /* 0 = no match cap (doubling waves) */
	om_survival_zombie_team_spawns = gi.cvar("om_survival_zombie_team_spawns", "1", 0);
	om_survival_test_clear_zombies = gi.cvar("om_survival_test_clear_zombies", "0", 0);
	om_survival_test_clear_after = gi.cvar("om_survival_test_clear_after", "0", 0);
	om_survival_test_player_spot = gi.cvar("om_survival_test_player_spot", "", 0);
	om_survival_test_turret = gi.cvar("om_survival_test_turret", "", 0);
	om_survival_test_money = gi.cvar("om_survival_test_money", "0", 0);
	om_survival_test_buy = gi.cvar("om_survival_test_buy", "", 0);
	om_survival_test_corpse = gi.cvar("om_survival_test_corpse", "", 0);
	om_survival_test_common_target = gi.cvar("om_survival_test_common_target", "0", 0);
	om_survival_zombie_bots = gi.cvar("om_survival_zombie_bots", "1", CVAR_ARCHIVE);
	om_survival_common_infected = gi.cvar("om_survival_common_infected", "0", CVAR_ARCHIVE);
	gi.cvar("om_survival_common_balance", "0", 0);
	/* Old preview configs stored zero values for these experimental cvars.  A
	 * selected Survival match must still start waves without requiring players
	 * to repair a stale config by hand. */
	if (om_survival_test_zombies->value <= 0) {
		gix.cvar_set("om_survival_test_zombies", "3");
		om_survival_test_zombies->value = 3;
	}
	if (om_survival_spawn_interval->value <= 0) {
		gix.cvar_set("om_survival_spawn_interval", "4");
		om_survival_spawn_interval->value = 4;
	}
	if (om_survival_spawn_limit->value < 0) {
		gix.cvar_set("om_survival_spawn_limit", "0");
		om_survival_spawn_limit->value = 0;
	}
	if (om_survival_zombie_team_spawns->value == 0) {
		gix.cvar_set("om_survival_zombie_team_spawns", "1");
		om_survival_zombie_team_spawns->value = 1;
	}
	om_survival_next_spawn = 0;
	om_survival_spawned_total = 0;
	om_survival_wave = 1;
	om_survival_wave_spawned = 0;
	om_survival_next_wave = 0;
	om_survival_finished = false;
	om_survival_test_clear_time = 0.0f;
	om_survival_spawn_history_count = 0;
	VectorClear(om_survival_base_origin);
	VectorClear(om_survival_base_angles);
	float radius = om_survival_zone_radius->value;
	if (radius < 256)
		radius = 256;
	if (radius > 4096)
		radius = 4096;
	edict_t *base = NULL;
	const char *anchorClass = gix.cvar_value("om_survival_clear_map") ? "info_survival_anchor" : "item_ctf_flag";
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (e->inuse && e->classname && !strcmp(e->classname, anchorClass) && e->count == 2) {
			base = e;
			break;
		}
	}
	if (!base) {
		/* Keep old/custom maps playable when only one authored flag exists. */
		for (int i = 1; i < globals.num_edicts; i++) {
			edict_t *e = &g_edicts[i];
			if (e->inuse && e->classname && !strcmp(e->classname, anchorClass) && e->count == 1) {
				base = e;
				break;
			}
		}
	}
	if (!base) {
		gi.dprintf("Zombie Survive: no red CTF base anchor on %s\n", level.mapname);
		return;
	}
	om_survival_base = base;
	VectorCopy(base->s.origin, om_survival_base_origin);
	VectorCopy(base->s.angles, om_survival_base_angles);
	if (om_survival_shop && gi.cvar("om_survival_crate", "0", 0)->value)
		om_survival_crate = GM_SurvivalCreateCrate();
	/* the defense-zone pad was retired: no HUD text and no projection; the
	 * only defeat is every survivor dead (owner call 2026-12-19) */
	gi.dprintf("Zombie Survive: base anchor %s\n", vtos(base->s.origin));
	(void)radius;
}

// the team of the flag an entity carries / is: clients from the mode, flag entities from the item code
static int gm_flagteam_of(edict_t *e)
{
	if (GM_IsClient(e))
		return GM_Cl(e)->flagteam;
	return GM_CTFFlagTeam(e);
}

void GM_CTFScore(edict_t *self, edict_t *attacker)
{
	gm_client_t *v = GM_Cl(self);
	int carried = v->flagteam;
	if (carried)
		GM_CTFDropCarriedFlag(self);
	if (attacker == self) {
		float pen = sv_suicidepenalty ? sv_suicidepenalty->value : 2.0f;
		GM_SetScore(self, (int)((float)GM_GetScore(self) - pen));
		return;
	}
	if (!GM_IsClient(attacker)) {
		GM_AddScore(self, -1);
		return;
	}
	if (meansOfDeath & MOD_FRIENDLY_FIRE) {
		GM_AddScore(attacker, carried ? -6 : -1);
		return;
	}
	GM_AddScore(attacker, 1);
	int ateam = attacker->client->resp.team;
	if (level.time - v->hurtcarrier < 7.0f) {
		GM_Print(NULL, SP_DM_CTF, self->client->resp.team == 2 ? CTF_FRAG_HURT_CARRIER_BLUE : CTF_FRAG_HURT_CARRIER_RED,
		      GM_EntNum(attacker), GM_EntNum(self), 2);
		GM_AddScore(attacker, 2);
	}
	if (carried && carried == ateam) {
		GM_Print(NULL, SP_DM_CTF, carried == 2 ? CTF_FRAG_CARRIER_BLUE : CTF_FRAG_CARRIER_RED, GM_EntNum(attacker), 3);
		GM_AddScore(attacker, 3);
		return;
	}
	for (int i = 1; i < globals.num_edicts; i++) {
		edict_t *e = &g_edicts[i];
		if (!e->inuse || e == self)
			continue;
		if (gm_flagteam_of(e) != ateam || !ateam)
			continue;
		vec3_t d;
		VectorSubtract(self->s.origin, e->s.origin, d);
		if (VectorLength(d) <= 400) {
			GM_Print(NULL, SP_DM_CTF, ateam == 1 ? CTF_PROTECT_FLAG_BLUE : CTF_PROTECT_FLAG_RED, GM_EntNum(attacker), 1);
			GM_AddScore(attacker, 1);
		}
		break;
	}
}

//===========================================================================================================
// Control

void GM_ControlLevelSetup(void)
{
	GG_FindModel("items/ctf_flag", "flag_hold_idle", true);
	gi.soundindex("dm/ctf/flaggrab.wav");
	gi.soundindex("dm/ctf/triumphant.wav");
	gix.configstring(CS_CTF_BLUE, "0");
	gix.configstring(CS_CTF_RED, "0");
	gm.ctrl_score[0] = gm.ctrl_score[1] = gm.ctrl_score[2] = 0;
	gm.ctrl_next = level.time;
}

void GM_ControlRegisterPoint(edict_t *flag)
{
	(void)flag;
	gm.ctrl_points++;
}

void GM_ControlSwitch(edict_t *flag, int oldteam, int newteam)
{
	(void)flag;
	if (oldteam >= 1 && oldteam <= 2 && gm.ctrl_owned[oldteam] > 0)
		gm.ctrl_owned[oldteam]--;
	if (newteam >= 1 && newteam <= 2)
		gm.ctrl_owned[newteam]++;
}

int GM_ControlScore(int team) { return (team >= 1 && team <= 2) ? gm.ctrl_score[team] : 0; }

bool GM_ControlEndRule(void)
{
	if (level.time > gm.ctrl_next) {
		gm.ctrl_next += 3.0f;
		int bonus = (int)gix.cvar_value("control_bonus");
		for (int t = 1; t <= 2; t++) {
			gm.ctrl_score[t] += gm.ctrl_owned[t];
			if (gm.ctrl_points >= 1 && gm.ctrl_owned[t] >= gm.ctrl_points)
				gm.ctrl_score[t] += bonus;
		}
		char v[16];
		Com_sprintf(v, sizeof(v), "%d", gm.ctrl_score[1]);
		gix.configstring(CS_CTF_BLUE, v);
		Com_sprintf(v, sizeof(v), "%d", gm.ctrl_score[2]);
		gix.configstring(CS_CTF_RED, v);
	}
	int limit = (int)gix.cvar_value("control_limit");
	if (limit != 0 && (gm.ctrl_score[1] >= limit || gm.ctrl_score[2] >= limit)) {
		GM_Print(NULL, SP_DM_CONTROL, CTL_END_GAME);
		return true;
	}
	return false;
}

void GM_ControlLevelExit(void)
{
	gm.ctrl_owned[0] = gm.ctrl_owned[1] = gm.ctrl_owned[2] = 0;
	gm.ctrl_score[0] = gm.ctrl_score[1] = gm.ctrl_score[2] = 0;
	gm.ctrl_points = 0;
}

//===========================================================================================================
// Conquer

static bool gm_zonetouched[GM_MAXZONES];

void GM_ConquerLevelInit(void)
{
	gm.nzones = 0;
	memset(gm_zonetouched, 0, sizeof(gm_zonetouched));
}

static int gm_zoneindex(edict_t *ent)
{
	for (int i = 0; i < gm.nzones; i++)
		if (gm.zones[i].ent == ent)
			return i;
	return -1;
}

static void gm_zone_touch(edict_t *self, edict_t *other, cplane_t *plane, csurface_t *surf)
{
	(void)plane;
	(void)surf;
	if (gm.mode != GM_CONQUER || !GM_InGame(other) || !GM_TouchAllowed())
		return;
	gm_client_t *c = GM_Cl(other);
	if (!c->inzone_prev && !c->inzone)
		c->zoneentered = level.time;
	c->inzone = true;
	int z = gm_zoneindex(self);
	if (z >= 0)
		gm_zonetouched[z] = true;
}

// called by G18's SP_trigger_conquer after InitTrigger (brush model set, trigger solid, linked)
void GM_ConquerZone(edict_t *ent)
{
	// Only Conquer registers its zones: on dm/gerctb1 the original's baseline of the trigger keeps origin (0, 0, 0)
	// in deathmatch 1 (G18 capture) and is at the box centre (4, -256, 252) in deathmatch 7 (orig_conquer_numbered).
	if (!ent || gm.mode != GM_CONQUER)
		return;
	// the origin moves to the centre of the box (the zone's loop-sound position); the box stays in place
	vec3_t c;
	for (int k = 0; k < 3; k++)
		c[k] = 0.5f * (ent->mins[k] + ent->maxs[k]);
	VectorAdd(ent->s.origin, c, ent->s.origin);
	VectorSubtract(ent->mins, c, ent->mins);
	VectorSubtract(ent->maxs, c, ent->maxs);
	ent->touch = gm_zone_touch;
	gi.linkentity(ent);
	if (gm.nzones < GM_MAXZONES) {
		gm.zones[gm.nzones].ent = ent;
		gm.zones[gm.nzones].occupied = false;
		gm.zones[gm.nzones].lastsecond = -1;
		gm.nzones++;
	}
}

bool GM_InConquerZone(const vec3_t p)
{
	for (int i = 0; i < gm.nzones; i++) {
		edict_t *z = gm.zones[i].ent;
		if (!z || !z->inuse)
			continue;
		if (p[0] >= z->absmin[0] && p[0] <= z->absmax[0] && p[1] >= z->absmin[1] && p[1] <= z->absmax[1] &&
		    p[2] >= z->absmin[2] && p[2] <= z->absmax[2])
			return true;
	}
	return false;
}

void GM_ConquerFrame(void)
{
	int sec = (int)level.time;
	int idx = gix.soundindex("player/conquerLP.wav");
	for (int i = 0; i < gm.nzones; i++) {
		gm_zone_t *z = &gm.zones[i];
		if (gm_zonetouched[i]) {
			if (!z->occupied || sec != z->lastsecond) {
				gix.positioned_sound(z->ent->s.origin, z->ent, CHAN_AUTO, idx, 1, ATTN_NORM, 0, 0);
				gi.dprintf("%f: %d %d\n", level.time, sec, sec);
			}
			z->occupied = true;
			z->lastsecond = sec;
		} else
			z->occupied = false;
		gm_zonetouched[i] = false;
	}
}

void GM_ConquerEndFrame(edict_t *ent)
{
	gm_client_t *c = GM_Cl(ent);
	if (c->inzone && level.time - c->zoneentered >= 3.0f) {
		GM_AddScore(ent, 3);
		GM_LocalSound(ent, "dm/conquer/beep.wav", 1, ATTN_STATIC, CHAN_VOICE);
		c->zoneentered = level.time;
	}
	c->inzone_prev = c->inzone;
	c->inzone = false;
}

// Configstrings 33 and 10, written by a client's end of frame when they differ from the cached values (cleared at
// level setup, so the first client frame resends them). Observed values (captures orig_conquer and
// orig_conquer_numbered): 33 = "1" with team play else "0"; 10 = "1" with numbered teams (dmflags 0x8000) else
// "0" (SPEC-790 2 says -1/0 and the truncated 3276; the original sends 1/0).
void GM_ConquerConfigstrings(void)
{
	const char *v33 = GM_TeamGame() ? "1" : "0";
	if (strcmp(v33, gm.cs33)) {
		gm_strncpyz(gm.cs33, v33, sizeof(gm.cs33));
		gix.configstring(CS_GM_TEAMGAME, v33);
	}
	const char *v10 = GM_Flag(DF_NUMBERED_TEAMS) ? "1" : "0";
	if (strcmp(v10, gm.cs10)) {
		gm_strncpyz(gm.cs10, v10, sizeof(gm.cs10));
		gix.configstring(CS_GM_CONQUER_DMFLAGS, v10);
	}
}

void GM_ConquerLevelExit(void) { gm.cs33[0] = gm.cs10[0] = 0; }
