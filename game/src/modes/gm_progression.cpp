// SPDX-License-Identifier: GPL-2.0-or-later
// Zombie Survive: match-only choices. Never stored in player/save state.
#include <random>
#include "gm_internal.h"

namespace {
enum { ENGINEER = 1, SAPPER, MEDIC };
enum { SCAVENGER = 2, SURVIVOR = 8 };
struct Fighter {
	int role, skills, picks;
	int offers[3];
	unsigned panel, seed;
	int supplied, grenades, mines;
	int wire, bags;
	bool tool;
	int held, press, contact, charge; // half-units: one per server tick
	edict_t *target;
	int healStart, healAmount, healed;
	char ticket[33]; // private to one connection, rotated after a return
	int connectedAt;
};
Fighter fighters[MAX_CLIENTS + 1];
// Never restore a vote with the wallet on reconnect.
struct Vote {
	int start;
	bool confirmed, ready;
};
Vote votes[MAX_CLIENTS + 1];
bool waveVote;
struct Departure {
	Fighter fighter;
	int wallet, kits;
};
Departure departed[MAX_CLIENTS];
unsigned nextDeparture;
bool enabled;
bool toolHud;
bool backlog;
unsigned serial, match;
int cleared;

bool Alive(edict_t *p)
{
	return GM_InGame(p) && !GM_IsBot(p) && !p->client->pers.spectator && p->health > 0 && p->client->inv;
}

int Choice(const Fighter &f)
{
	if (!cleared) return -1;
	if (!f.role) return 0;
	return f.picks < 3 && cleared >= 3 + f.picks * 2 ? f.picks + 1 : -1;
}

// Draw without replacement. Never advance the AI or weapon random stream.
void Offer(Fighter &f)
{
	if (f.offers[0]) return;
	if (!f.role) {
		for (int i = 0; i < 3; ++i) f.offers[i] = i + 1;
		return;
	}
	int pool[5], n = 0;
	for (int id = 1; id <= 5; ++id)
		if (!(f.skills & (1 << (id - 1))))
			pool[n++] = id;
	for (int &offer : f.offers) {
		f.seed = 1664525u * f.seed + 1013904223u;
		int i = (int)((f.seed >> 8) % n);
		offer = pool[i];
		pool[i] = pool[--n];
	}
}

void Refill(PlayerInventory *inv, int type, int &pending)
{
	if (!pending) return;
	int before = inv->ItemCount(type);
	// Bound the replicated pocket separately from the server-only pouch.
	if (inv->AddItems(type, pending, 99))
		pending -= inv->ItemCount(type) - before;
}

void Supply(edict_t *p, Fighter &f)
{
	if (f.role != SAPPER || f.supplied >= cleared) return;
	f.supplied = cleared;
	f.grenades += 10;
	f.mines += 25;
	PlayerInventory *inv = p->client->inv;
	Refill(inv, IT_GRENADE, f.grenades);
	Refill(inv, IT_LM, f.mines);
	int grenades = inv->ItemCount(IT_GRENADE), mines = inv->ItemCount(IT_LM);
	gi.cprintf(p, PRINT_HIGH, "SAPPER +10 grenades +25 LM | %d + %d stored / %d + %d stored\n",
	           grenades, f.grenades, mines, f.mines);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("FIGHTER supply slot %d wave %d grenades %d LM %d pouch %d %d\n",
		           G_EdictNum(p), cleared, grenades, mines, f.grenades, f.mines);
}
}

bool GM_Progression()
{
	return enabled && GM_Mode() == GM_SURVIVAL;
}

void FighterSetup()
{
	enabled = gi.cvar("om_survival_progression", "0", 0)->value != 0;
	waveVote = gi.cvar("om_survival_wave_vote", "0", 0)->value != 0;
	memset(votes, 0, sizeof votes);
	toolHud = gi.cvar("om_survival_tool_hud", "0", 0)->value != 0;
	backlog = gi.cvar("om_survival_backlog", "0", 0)->value != 0;
	if (enabled && (!gix.cvar_value("om_survival_shop") || !gix.cvar_value("om_survival_wave_hud") ||
	                !gix.cvar_value("om_survival_sentry"))) {
		gi.dprintf("Zombie Survive: progression requires shop, wave HUD and sentry\n");
		enabled = false;
	}
	memset(fighters, 0, sizeof fighters);
	memset(departed, 0, sizeof departed);
	nextDeparture = 0;
	cleared = 0;
	++match;
}

void FighterConnect(edict_t *p)
{
	int slot = G_EdictNum(p);
	votes[slot] = {};
	Fighter &f = fighters[slot];
	f = {};
	f.seed = match * 2654435761u + slot * 7919u;
	if (!GM_IsBot(p)) {
		std::random_device source;
		for (int i = 0; i < 32; i += 8)
			Com_sprintf(f.ticket + i, 9, "%08x", (unsigned)source());
		f.connectedAt = level.framenum;
		gi.cprintf(p, PRINT_HIGH, "@return1 %s\n", f.ticket);
	}
}

int &FortKits(edict_t *p, int kind)
{
	Fighter &f = fighters[G_EdictNum(p)];
	return kind == FORT_WIRE ? f.wire : f.bags;
}

bool FighterEngineer(edict_t *p)
{
	return GM_Progression() && GM_IsClient(p) && fighters[G_EdictNum(p)].role == ENGINEER;
}

int FighterBounty(edict_t *p, int bounty)
{
	int mod = meansOfDeath & ~MOD_FRIENDLY_FIRE;
	if (GM_Progression() && (fighters[G_EdictNum(p)].skills & SCAVENGER) && mod != MOD_C4 && mod != MOD_CLAYMORE)
		return bounty + bounty / 5;
	return bounty;
}

void FighterSpawn(edict_t *p)
{
	Fighter &f = fighters[G_EdictNum(p)];
	f.panel = 0;
	// Rebuild the tray from the match balance on respawn or a verified return.
	if (FortInventory() && p->client->inv) {
		PlayerInventory *inv = p->client->inv;
		for (int kind : {FORT_WIRE, FORT_BAGS}) {
			int type = FortItem(kind), delta = FortKits(p, kind) - inv->ItemCount(type);
			if (delta) inv->AddItems(type, delta, 16);
		}
	}
	if (f.skills) PlayerApplySurvivalSkills(p, f.skills);
	if (f.skills & SURVIVOR) p->max_health = 120;
}

// A name, address or reused slot is not a player identity. Restore only
// detached choices; no active treatments, panel serials or repeat grants.
bool FighterReturn(edict_t *p, int &wallet)
{
	if (gi.argc() != 3 || strcmp(gi.argv(1), "return")) return false;
	Fighter &f = fighters[G_EdictNum(p)];
	if (!Alive(p) || f.role || f.panel || !f.ticket[0] || level.framenum - f.connectedAt > 100) return true;
	for (Departure &d : departed) {
		if (!d.fighter.ticket[0] || strcmp(d.fighter.ticket, gi.argv(2))) continue;
		memcpy(d.fighter.ticket, f.ticket, sizeof f.ticket);
		f = d.fighter;
		f.connectedAt = -101; // consume the return window even for an unclaimed role
		wallet = d.wallet;
		if (d.kits > 0) p->client->inv->AddItems(IT_TURRET, d.kits, 6);
		Refill(p->client->inv, IT_GRENADE, f.grenades);
		Refill(p->client->inv, IT_LM, f.mines);
		d = {};
		FighterSpawn(p);
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("FIGHTER return slot %d role %d skills %d supplied %d\n", G_EdictNum(p), f.role, f.skills, f.supplied);
		break;
	}
	return true;
}

void FighterClear(int wave)
{
	if (wave <= cleared) return;
	cleared = wave;
	memset(votes, 0, sizeof votes);
	for (int i = 1; i <= game.maxclients; ++i) {
		edict_t *p = &g_edicts[i];
		if (!Alive(p)) continue;
		Fighter &f = fighters[i];
		Supply(p, f);
		if (Choice(f) >= 0)
			gi.cprintf(p, PRINT_HIGH, "WAVE %d CLEAR +$100 | Free %s: cmd omfighter\n", wave, f.role ? "skill" : "profession");
	}
}

bool FighterVoting()
{
	return waveVote && GM_Progression();
}

void GM_WaveVote(edict_t *p)
{
	if (!FighterVoting() || !FortBreak() || !Alive(p) || gi.argc() != 3 || atoi(gi.argv(1)) != cleared)
		return;
	int slot = G_EdictNum(p);
	Vote &v = votes[slot];
	if (v.ready || v.confirmed) return;
	const char *action = gi.argv(2);
	if (!strcmp(action, "begin")) v.start = level.framenum;
	else if (v.start && !strcmp(action, "cancel")) v = {};
	else if (v.start && !strcmp(action, "confirm")) v.confirmed = true;
	else return;
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("WAVE_VOTE t %.2f slot %d %s\n", level.time, slot, action);
}

bool FightersReady()
{
	int players = 0, ready = 0;
	for (int i = 1; i <= game.maxclients; ++i) {
		Vote &v = votes[i];
		if (!Alive(&g_edicts[i])) {
			v = {};
			continue;
		}
		++players;
		// Reliable key edges can arrive together. Never advance the server clock on client authority.
		if (!v.ready && v.confirmed && level.framenum - v.start >= 20) {
			v.ready = true;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("WAVE_VOTE t %.2f slot %d ready\n", level.time, i);
		}
		if (v.ready) ++ready;
	}
	return players && ready == players;
}

// One byte per public slot. During a vote the high bits mark waiting/ready;
// the lower three bits still carry role and choice availability.
void FighterRoster(char *out, size_t size, bool voting)
{
	int n = 0;
	for (int i = 1; i <= (int)maxclients->value && i <= game.maxclients && i <= 34; ++i) {
		edict_t *p = &g_edicts[i];
		if (!GM_InGame(p) || GM_IsBot(p) || p->client->pers.spectator) continue;
		while (n < i && n + 1 < (int)size) out[n++] = '-';
		if (n < i) break;
		const Fighter &f = fighters[i];
		out[i - 1] = 'a' + f.role + (Alive(p) && Choice(f) >= 0 ? 4 : 0);
		if (voting && Alive(p)) out[i - 1] += votes[i].ready ? 16 : 8;
	}
	out[n] = 0;
}

bool FighterPanel(edict_t *p, bool close)
{
	Fighter &f = fighters[G_EdictNum(p)];
	if (close || !Alive(p)) f.panel = 0;
	return f.panel != 0;
}

static void OpenChoice(edict_t *p, Fighter &f, int choice)
{
	Offer(f);
	int team[4] = {};
	for (int i = 1; i <= game.maxclients; ++i)
		if (GM_InGame(&g_edicts[i]) && !GM_IsBot(&g_edicts[i]) && !g_edicts[i].client->pers.spectator)
			++team[fighters[i].role];
	if (!++serial) ++serial;
	f.panel = serial;
	gi.centerprintf(p, "%s", "");
	gi.cprintf(p, PRINT_HIGH, "@fighter1 %u %d %d %d %d %d %d %d %d\n", serial, f.role, choice,
	           f.offers[0], f.offers[1], f.offers[2], team[ENGINEER], team[SAPPER], team[MEDIC]);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("FIGHTER offer slot %d serial %u pick %d ids %d %d %d\n", G_EdictNum(p), serial,
		           choice, f.offers[0], f.offers[1], f.offers[2]);
}

bool FighterChoose(edict_t *p, bool allowed)
{
	if (!GM_Progression() || !Alive(p)) return false;
	Fighter &f = fighters[G_EdictNum(p)];
	int choice = Choice(f);
	if (!allowed || choice < 0) {
		gi.cprintf(p, PRINT_HIGH, "FIGHTER: %s\n", !allowed ? "available between waves" :
		           f.picks == 3 ? "all slots filled" : "choices after waves 1, 3, 5, 7");
		return false;
	}
	if (gi.argc() == 1) {
		GM_FighterTool(p, false);
		SentryCancel(p);
		OpenChoice(p, f, choice);
		return true;
	}
	if (!f.panel || gi.argc() != 3) return false;
	char expected[16];
	Com_sprintf(expected, sizeof expected, "%u", f.panel);
	if (!strcmp(gi.argv(1), "close") && !strcmp(gi.argv(2), expected)) {
		gi.cprintf(p, PRINT_HIGH, "@fighterend %u\n", f.panel);
		f.panel = 0;
		return false;
	}
	if (strcmp(gi.argv(1), expected) || strlen(gi.argv(2)) != 1) return false;
	int id = gi.argv(2)[0] - '0';
	if (id != f.offers[0] && id != f.offers[1] && id != f.offers[2]) return false;
	gi.cprintf(p, PRINT_HIGH, "@fighterend %u\n", f.panel);
	f.panel = 0;
	f.offers[0] = 0;
	if (!choice) {
		f.role = id;
		if (id == MEDIC) f.charge = 200;
		Supply(p, f);
		const char *hint = id == ENGINEER ? "ENGINEER: SENTRY $400 -> $300 / CARRY 6\nCMD OMTOOL: WRENCH" :
		                   id == SAPPER ? "SAPPER: ITEMUSE LM / ITEMUSE GRENADE" : "MEDIC: CMD OMTOOL";
		gi.centerprintf(p, "%s", hint);
	} else {
		f.skills |= 1 << (id - 1);
		++f.picks;
		PlayerApplySurvivalSkills(p, f.skills);
		if (id == 4) p->max_health = 120;
		gi.cprintf(p, PRINT_HIGH, "FIGHTER: skill %d/3 active\n", f.picks);
	}
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("FIGHTER pick slot %d role %d skills %d money %d\n", G_EdictNum(p), f.role, f.skills, GM_SurvivalMoneyStat(p));
	// Only an accepted pick advances the queue. The next card needs its own confirmation.
	if (backlog && (choice = Choice(f)) > 0) {
		OpenChoice(p, f, choice);
		return true;
	}
	return false;
}

void GM_FighterLeave(edict_t *p, bool disconnect)
{
	if (!GM_IsClient(p) || GM_IsBot(p)) return;
	votes[G_EdictNum(p)] = {};
	CargoRelease(p);
	Fighter &f = fighters[G_EdictNum(p)];
	f.panel = 0;
	f.tool = false;
	f.press = f.held = f.healAmount = 0;
	for (Fighter &other : fighters)
		if (&other == &f || other.target == p) other.target = NULL;
	if (disconnect) {
		if (f.ticket[0]) {
			Departure &d = departed[nextDeparture++ % MAX_CLIENTS];
			d.fighter = f;
			d.wallet = GM_SurvivalMoneyStat(p);
			// Survival doesn't drop inventory on disconnect. Return unspent
			// role supplies, not a fresh package for the current wave.
			PlayerInventory *inv = p->client->inv;
			d.kits = inv && f.role == ENGINEER ? inv->ItemCount(IT_TURRET) : 0;
			if (inv && f.role == SAPPER) {
				d.fighter.grenades += inv->ItemCount(IT_GRENADE);
				d.fighter.mines += inv->ItemCount(IT_LM);
			}
			f = {};
		}
		for (int i = game.maxclients + 1; i < globals.num_edicts; ++i) {
			edict_t *e = &g_edicts[i];
			if (e->inuse && e->activator == p && e->classname && !strcmp(e->classname, "tripmine"))
				e->activator = NULL;
		}
	}
}

void GM_FighterTool(edict_t *p, bool toggle)
{
	if (!Alive(p)) return;
	Fighter &f = fighters[G_EdictNum(p)];
	if (f.tool) {
		f.tool = false;
		f.press = 0;
		f.target = NULL;
		if (p->client->inv->Holstered()) p->client->inv->ToggleHolster();
		return;
	}
	if (!toggle || f.panel || FighterShopping(p)) return;
	if (f.role == SAPPER) {
		gi.centerprintf(p, "GRENADES %d + %d STORED\nLM %d + %d STORED", p->client->inv->ItemCount(IT_GRENADE),
		                f.grenades, p->client->inv->ItemCount(IT_LM), f.mines);
		return;
	}
	if (!f.role) return;
	SentryCancel(p);
	f.tool = true;
	if (!p->client->inv->Holstered()) p->client->inv->ToggleHolster();
	if (toolHud) return;
	if (f.role == ENGINEER) gi.centerprintf(p, "WRENCH: HOLD FIRE TO REPAIR");
	else gi.centerprintf(p, "INJECTOR %d / 100\nFIRE: ALLY 50 / ALT: SELF 100", f.charge / 2);
}

void GM_FighterInput(edict_t *p, usercmd_t *cmd)
{
	if (!Alive(p)) return;
	if (!(cmd->buttons & BUTTON_USE)) CargoRelease(p);
	Fighter &f = fighters[G_EdictNum(p)];
	bool blocked = f.tool || f.panel || FighterShopping(p);
	if (!blocked && !f.held) return;
	const int fire = BUTTON_ATTACK | BUTTON_ALTATTACK;
	int keys = cmd->buttons & fire;
	if (f.tool) {
		f.press |= keys & ~f.held;
		if (f.role == ENGINEER && !(keys & BUTTON_ATTACK)) f.target = NULL;
	}
	f.held = blocked ? keys : (keys & f.held);
	cmd->buttons &= ~(blocked ? fire : f.held);
	cmd->firetime = cmd->altfiretime = p->client->firetime = p->client->altfiretime = 0;
	p->client->latched_buttons &= ~fire;
}

static edict_t *ToolTrace(edict_t *p)
{
	vec3_t eye, forward, end;
	VectorCopy(p->s.origin, eye);
	eye[2] += p->viewheight;
	AngleVectors(p->client->v_angle, forward, NULL, NULL);
	VectorMA(eye, 96, forward, end);
	trace_t hit = gi.trace(eye, NULL, NULL, end, p, MASK_SHOT);
	return hit.startsolid || hit.allsolid || hit.fraction >= 1 ? NULL : hit.ent;
}

static bool Repairable(edict_t *gun)
{
	return gun && gun->inuse && gun->classname && !strcmp(gun->classname, "om_sentry") &&
	       gun->takedamage && gun->health > 0;
}

// Bit 15 tags a tool, low 7 bits are charge or durability. Bits 7..14
// encode the target or contact phase. No persistent client-side timers.
int GM_FighterToolStat(edict_t *p)
{
	if (int progress = CargoProgress(p)) return 0x8000 | (137 << 7) | progress;
	if (!toolHud || !Alive(p)) return 0;
	const Fighter &f = fighters[G_EdictNum(p)];
	if (!f.tool) return 0;
	int value, state = 0;
	if (f.role == ENGINEER) {
		edict_t *gun = f.target ? f.target : ToolTrace(p);
		value = Repairable(gun) ? gun->health : 0;
		state = 131; // idle wrench
		if (f.target && value && value < 100) state += 6 - (f.contact - level.framenum);
	} else if (f.role == MEDIC) {
		value = f.charge / 2;
		if (f.target) {
			state = (f.target == p ? 127 : 123) + 4 - (f.contact - level.framenum);
		} else {
			edict_t *ally = ToolTrace(p);
			if (Alive(ally)) {
				if (fighters[G_EdictNum(ally)].healAmount) state = 122;
				else if (ally->health >= ally->max_health) state = 121;
				else state = ally->health > 120 ? 120 : ally->health;
			}
		}
	} else return 0;
	return 0x8000 | (state << 7) | (value > 100 ? 100 : value);
}

static void Wrench(edict_t *p, Fighter &f)
{
	edict_t *gun = ToolTrace(p);
	if (!Repairable(gun) || gun->health >= 100) {
		f.target = NULL;
		return;
	}
	if (gun != f.target) {
		f.target = gun;
		f.contact = level.framenum + 5;
	} else if (level.framenum >= f.contact) {
		int before = gun->health;
		gun->health = before > 90 ? 100 : before + 10;
		f.contact += 5;
		if (!toolHud) gi.centerprintf(p, "WRENCH: %d / 100", gun->health);
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("FIGHTER repair t %.2f gun %d hp %d -> %d\n", level.time, G_EdictNum(gun), before, gun->health);
	}
}

static void Injector(edict_t *p, Fighter &f)
{
	if (!f.target && !f.press) return;
	bool start = !f.target;
	if (!start && level.framenum < f.contact) return;
	bool self = start ? !(f.press & BUTTON_ATTACK) : f.target == p;
	edict_t *target = self ? p : ToolTrace(p);
	int cost = self ? 200 : 100;
	if (!Alive(target) || (!start && target != f.target) || target->health >= target->max_health ||
	    fighters[G_EdictNum(target)].healAmount || f.charge < cost) {
		f.target = NULL;
		if (!toolHud) gi.centerprintf(p, "INJECTOR: %s", f.charge < cost ? "RECHARGING" : "NEED WOUNDED TARGET");
		return;
	}
	if (start) {
		f.target = target;
		f.contact = level.framenum + 4;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("FIGHTER wind t %.2f target %d\n", level.time, G_EdictNum(target));
		return;
	}
	f.target = NULL;
	f.charge -= cost;
	Fighter &patient = fighters[G_EdictNum(target)];
	patient.healStart = level.framenum;
	patient.healed = 0;
	int wound = target->max_health - target->health;
	patient.healAmount = wound < 20 ? wound : 20;
	if (!toolHud) gi.centerprintf(p, "INJECTOR: +%d HP / CHARGE %d", patient.healAmount, f.charge / 2);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("FIGHTER inject t %.2f slot %d target %d charge %d hp %d amount %d\n", level.time,
		           G_EdictNum(p), G_EdictNum(target), f.charge / 2, target->health, patient.healAmount);
}

void FighterFrame()
{
	for (int i = 1; i <= game.maxclients; ++i) {
		edict_t *p = &g_edicts[i];
		Fighter &f = fighters[i];
		if (!Alive(p)) { f.panel = 0; continue; }
		if (f.healAmount) {
			int elapsed = level.framenum - f.healStart;
			int due = elapsed >= 40 ? f.healAmount : f.healAmount * elapsed / 40;
			int delta = due - f.healed;
			if (delta > 0 && p->health < p->max_health) {
				p->health += delta < p->max_health - p->health ? delta : p->max_health - p->health;
				if (gix.cvar_value("om_botdebug") >= 4)
					gi.dprintf("FIGHTER heal t %.2f target %d hp %d\n", level.time, i, p->health);
			}
			f.healed = due;
			if (elapsed >= 40) f.healAmount = 0;
		}
		if (f.role == MEDIC && f.charge < 200) ++f.charge;
		if (f.tool) {
			if (f.role == MEDIC) Injector(p, f);
			else if (f.held & BUTTON_ATTACK) Wrench(p, f);
			f.press = 0;
		}
		if (f.role == SAPPER) {
			Refill(p->client->inv, IT_GRENADE, f.grenades);
			Refill(p->client->inv, IT_LM, f.mines);
		}
	}
}
