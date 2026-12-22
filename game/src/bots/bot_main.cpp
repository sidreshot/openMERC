/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Implements: SPEC-741 1 (level start and readiness), 2 (adding and removing bots), 3 (a bot client),
 *             6 (noise records, damage), 10 (explosive lists), hooks of bot_api.h; SPEC-313 (bot_name slots);
 *             SPEC-AMEND-005 G5.1 (server flag 0x200), G5.2 (add/fill order, R), G5.5 (noise window),
 *             G5.12 (waypoint edit-mode conditions)
 * Owner: package G5 (game/src/bots).
 */
#include "bot_local.h"

#include "../modes/g_modes.h"

#include <chrono>
#include <random>
#include <stdarg.h>
#include <stdio.h>

Bot g_bots[MAX_CLIENTS + 1];
BotNoise g_noise[MAX_CLIENTS + 1];
std::vector<BotDanger> g_danger;
bool g_bot_active;
float g_bot_wp_init_time;

cvar_t *bot_waypoints, *bot_wp_edit, *bot_wp_info, *bot_listfile, *bot_random, *bot_fillserv, *bot_configexec,
	*bot_chat, *bot_wppref, *bot_hunt, *bot_notarget, *bot_runtact, *om_botquota, *om_survival_record_route;

/* slot table (cvars bot_name0..31, bot_team0..31) */
struct BotSlot {
	cvar_t *name;
	cvar_t *team;
	char lastteam[16];
	bool request;
	float request_time;
	int bot;  /* edict number of the slot's bot, 0 = none */
};
static BotSlot g_slots[MAX_NET_CLIENTS];
static bool g_avail[MAX_CLIENTS + 1]; /* client number available to bots (not taken by a human) */
static int shoveReady[MAX_CLIENTS + 1];
static float g_last_add = -1000;

//==========================================================================================
// helpers

Bot *BotFor(const edict_t *ent)
{
	if (!ent)
		return NULL;
	int n = (int)(ent - g_edicts);
	if (n < 1 || n > MAX_CLIENTS || n > game.maxclients)
		return NULL;
	return g_bots[n].inuse ? &g_bots[n] : NULL;
}

const BotPersonality &BotP(const Bot *b)
{
	static BotPersonality none;
	if (b && b->pers >= 0 && b->pers < (int)g_bot_pers.size())
		return g_bot_pers[b->pers];
	return none;
}

float BotMax(void) { return sv_maxvelocity ? sv_maxvelocity->value : 2000.0f; }

PlayerInventory *BotInv(edict_t *ent) { return ent && ent->client ? ent->client->inv : NULL; }

int BotCurWeapon(edict_t *ent)
{
	PlayerInventory *inv = BotInv(ent);
	return inv ? inv->CurrentWeapon() : 0;
}

bool BotCarriesFlag(edict_t *ent)
{
	return ent && ent->client && GM_CarriedFlag(ent) != 0;
}

void BotDevMsg(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
	va_end(ap);
	buf[sizeof(buf) - 1] = 0;
	if (gix.cvar_value("developer"))
		gi.dprintf("%s", buf);
}

/* message of string package 12 formatted with printf rules (the BOT texts use only %s and %d), to the console */
void BotConsoleId(int id, ...)
{
	const char *fmt = gix.SP_GetStringText ? gix.SP_GetStringText(id) : NULL;
	if (!fmt)
		return;
	char buf[1024];
	va_list ap;
	va_start(ap, id);
	_vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
	va_end(ap);
	buf[sizeof(buf) - 1] = 0;
	gi.dprintf("%s", buf);
}

static bool IsHumanNumber(int n)
{
	if (n < 1 || n > game.maxclients)
		return false;
	if (g_bots[n].inuse)
		return false;
	if (!g_avail[n])
		return true;
	edict_t *e = g_edicts + n;
	return e->inuse && e->client && e->client->pers.connected;
}

//==========================================================================================
// level start (1.1), readiness (1.2), exit (1.4)

static void RegisterCvars(void)
{
	bot_waypoints = gi.cvar("bot_waypoints", "1", 0);
	bot_wp_edit = gi.cvar("bot_wp_edit", "0", 0);
	bot_wp_info = gi.cvar("bot_wp_info", "0", 0);
	bot_listfile = gi.cvar("bot_listfile", "botlist.txt", 0);
	bot_random = gi.cvar("bot_random", "1", 0);
	bot_fillserv = gi.cvar("bot_fillserv", "0", 0);
	/* -1: the old fill-the-server rule. The host page sets 0..32. */
	om_botquota = gi.cvar("om_botquota", "-1", CVAR_ARCHIVE);
	bot_configexec = gi.cvar("bot_configexec", "1", 0);
	bot_chat = gi.cvar("bot_chat", "0", 0);
	bot_wppref = gi.cvar("bot_wppref", "1", 0);
	bot_hunt = gi.cvar("bot_hunt", "1", 0);
	bot_notarget = gi.cvar("bot_notarget", "0", 0);
	bot_runtact = gi.cvar("bot_runtact", "1", 0);
	om_survival_record_route = gi.cvar("om_survival_record_route", "0", 0);
	for (int i = 0; i < MAX_NET_CLIENTS; i++) {
		g_slots[i].name = gi.cvar(va("bot_name%d", i), BOT_UNSET, 0);
		g_slots[i].team = gi.cvar(va("bot_team%d", i), "0", 0);
	}
}

/* Validate once per map, never probe the filesystem during a swing. */
static constexpr int PACK_VOICES = 12;
static bool commonVocalBank, commonPackBank, commonReactionBank;
static char commonVocals[CIVOX_COUNT][PACK_VOICES][MAX_QPATH];

static bool LoadCommonVocals(bool pack, bool reactions = false)
{
	static const char *const names[CIVOX_COUNT] = {"idle", "cry", "rush", "strike", "death", "swipe",
	                                              "pain", "answer", "alarm", "flesh"};
	const int rows = reactions ? CIVOX_COUNT : pack ? CIVOX_PAIN : CIVOX_SWIPE;
	for (int i = 0; i < rows; ++i) {
		for (int v = 0; v < (pack ? PACK_VOICES : 3); ++v) {
			char *clip = commonVocals[i][v];
			Com_sprintf(clip, MAX_QPATH, "infected/%s%s%d.wav", reactions ? "react/" : pack ? "pack/" : "", names[i], v + 1);
			if (!gix.FS_FileExists || !gix.FS_FileExists(va("sound/%s", clip))) {
				gi.dprintf("Missing sound/%s; %s\n", clip, reactions ? "trying previous infected bank" :
				           pack ? "trying basic infected bank" : "using stock infected voices this map");
				return false;
			}
		}
	}
	return true;
}

/* Draw among the least represented live voices, without consuming AI randomness. */
static int PickCommonTimbre()
{
	static std::minstd_rand rolls((unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
	int uses[PACK_VOICES] = {}, choices[PACK_VOICES], count = 0, least = MAX_CLIENTS;
	for (int n = 1; n <= game.maxclients; ++n) {
		const Bot &peer = g_bots[n];
		if (peer.inuse && peer.common_timbre)
			++uses[peer.common_timbre - 1];
	}
	for (int i = 0; i < PACK_VOICES; ++i) {
		if (uses[i] < least) {
			least = uses[i];
			count = 0;
		}
		if (uses[i] == least)
			choices[count++] = i + 1;
	}
	return choices[std::uniform_int_distribution<int>(0, count - 1)(rolls)];
}

bool CommonHasVocals(const Bot *b)
{
	return commonVocalBank && (!commonPackBank || b->common_timbre) && CommonVoiceEnabled();
}

bool CommonReactions(const Bot *b)
{
	return commonReactionBank && b->common_timbre && CommonVoiceEnabled() && GM_Mode() == GM_SURVIVAL;
}

const char *CommonVocalClip(Bot *b, CommonVocal kind)
{
	if (!CommonHasVocals(b))
		return NULL;
	if (!commonPackBank)
		return commonVocals[kind][b->clientnum % 3];
	int row = kind == CIVOX_STRIKE && b->common_alt_effort ? CIVOX_SWIPE : kind;
	int voice = b->common_timbre - 1;
	/* Four takes per register. Only advance on playback, not rejected efforts. */
	if (commonReactionBank)
		voice = (voice & ~3) | ((voice + b->common_take[row]++) & 3);
	return commonVocals[row][voice];
}

void Bot_WorldSpawn(void)
{
	commonVocalBank = commonPackBank = commonReactionBank = false;
	cvar_t *survival = gi.cvar("om_survival", "0", 0);
	if ((!deathmatch || !deathmatch->value) && (!survival || !survival->value))
		return;
	RegisterCvars();
	g_bot_active = true;
	if (survival && survival->value && gi.cvar("om_survival_common_vocals", "0", 0)->value && CommonVoiceEnabled()) {
		commonReactionBank = gi.cvar("om_survival_common_reactions", "0", 0)->value && LoadCommonVocals(true, true);
		commonPackBank = commonReactionBank || (gi.cvar("om_survival_common_pack_voices", "0", 0)->value && LoadCommonVocals(true));
		commonVocalBank = commonPackBank || LoadCommonVocals(false);
	}
	memset(g_bots, 0, sizeof(g_bots));
	memset(shoveReady, 0, sizeof(shoveReady));
	memset(g_noise, 0, sizeof(g_noise));
	for (int i = 0; i <= MAX_CLIENTS; i++)
		g_avail[i] = true;
	for (int i = 0; i < MAX_NET_CLIENTS; i++) {
		g_slots[i].request = false;
		g_slots[i].bot = 0;
		BotStrCpy(g_slots[i].lastteam, g_slots[i].team->string, sizeof(g_slots[i].lastteam));
	}
	g_last_add = -1000;
	BotPers_Load();
	BotPers_NewLevel();
	g_danger.clear();
	BotWp_Reset();
	if (bot_configexec->value)
		gi.AddCommandString("exec hidebot.cfg\n");
	char base[MAX_QPATH], path[MAX_QPATH * 2];
	BotMapBase(base, sizeof(base));
	Com_sprintf(path, sizeof(path), "bot/mapcfgs/%s.cfg", base);
	if (gix.FS_FileExists && gix.FS_FileExists(path))
		gi.AddCommandString(va("exec %s\n", path));
	else
		gi.AddCommandString("exec bot/mapcfgs/default.cfg\n");
	g_bot_wp_init_time = level.time + 10.0f;
}

void Bot_WaypointLoaderThink(edict_t *self)
{
	cvar_t *survival = gi.cvar("om_survival", "0", 0);
	if (g_bot_active && ((deathmatch && deathmatch->value) || (survival && survival->value)) &&
	    !g_wps.initialised) {
		BotWp_Init();
		if (bot_wp_info && bot_wp_info->value)
			gi.dprintf("SURVIVAL_NAV bot loader map %s waypoints %d paths %d ready %d blue_base %d red_base %d team1_spawn %d team2_spawn %d\n",
			           level.mapname, g_wps.count, g_wps.npaths, g_wps.ready ? 1 : 0,
			           g_wps.blue_base, g_wps.red_base,
			           Bot_WaypointTeamSpawn(1, 0), Bot_WaypointTeamSpawn(2, 0));
	}
	G_FreeEdict(self);
}

void Bot_LevelExit(void)
{
	if (!g_bot_active)
		return;
	for (int i = 1; i <= MAX_CLIENTS; i++)
		g_bots[i].inuse = false;
	for (int i = 0; i < MAX_NET_CLIENTS; i++) {
		g_slots[i].bot = 0;
		g_slots[i].request = false;
	}
	BotPers_Free();
	BotWp_Reset();
	g_danger.clear();
	g_bot_active = false;
}

//==========================================================================================
// a bot client (3)

static int FreeClientNumber(bool wave = false)
{
	int first = wave && game.maxclients > MAX_NET_CLIENTS ? (int)maxclients->value + 1 : 1;
	for (int n = wave ? game.maxclients : (int)maxclients->value; n >= first; n--)
		if (g_avail[n] && !g_edicts[n].inuse && !g_bots[n].inuse)
			return n;
	return 0;
}

static bool CreateBot(int slot)
{
	int n = FreeClientNumber();
	if (!n || g_bot_pers.empty())
		return false;
	edict_t *ent = g_edicts + n;
	Bot *b = &g_bots[n];
	memset(b, 0, sizeof(*b));
	b->inuse = true;
	b->clientnum = n;
	b->slot = slot;
	BotStrCpy(b->slotvalue, g_slots[slot].name->string, sizeof(b->slotvalue));
	b->pers = BotPers_Find(b->slotvalue);
	g_bot_pers[b->pers].uses++;
	BotStrCpy(b->userinfo, g_bot_pers[b->pers].userinfo, sizeof(b->userinfo));
	b->team = atoi(g_slots[slot].team->string);
	/* a slot team of 0 is "no choice". Capture the flag, Control and Conquer then
	   read a missing key as blue, so a full server is one colour and there is no match.
	   Fill the smaller side. 1 and 2 from the slot are kept. */
	{
		int mode = deathmatch ? (int)deathmatch->value : 0;
		if (b->team != 1 && b->team != 2 && (mode == 4 || mode == 6 || mode == 7)) {
			int blue = 0, red = 0;
			for (int i = 1; i <= game.maxclients; i++) {
				gclient_t *c = g_edicts[i].client;
				if (!c || !c->pers.connected)
					continue;
				if (c->resp.team == 1)
					blue++;
				else if (c->resp.team == 2)
					red++;
			}
			b->team = blue <= red ? 1 : 2;
		}
		if (b->team == 1 || b->team == 2)
			Info_SetValueForKey(b->userinfo, "team_red_blue", b->team == 1 ? "0" : "1");
	}
	b->walk_dir = 1;
	b->roam_ds = 1; /* remembered roaming pair starts as (0, increasing) (SPEC-AMEND-005 G5.8) */

	ent->client = game.clients + (n - 1);
	gclient_t *cl = ent->client;
	memset(&cl->resp, 0, sizeof(cl->resp));
	InitClientResp(cl);
	InitClientPersistant(cl);
	cl->pers.isbot = true;
	/* SPEC-AMEND-005 G5.1: server flag 0x200 only (the engine sends nothing to this slot); no entity flag */
	ent->svflags |= BOT_SVFLAG;
	char ui[MAX_INFO_STRING];
	BotStrCpy(ui, b->userinfo, sizeof(ui));
	ClientUserinfoChanged(ent, ui, false);
	cl->pers.connected = true;
	ClientBegin(ent);
	if (b->team == 1 || b->team == 2)
		gi.dprintf("%s on %s\n", ent->client->pers.netname, b->team == 1 ? "blue" : "red");
	b->idle_chat_time = level.time + gix.flrand(75, 100);
	b->view_yaw = ent->s.angles[YAW];
	b->last_weapon = BotCurWeapon(ent);
	g_slots[slot].bot = n;
	return true;
}

edict_t *Bot_SurvivalZombieSpawn(const vec3_t origin, float yaw)
{
	if (!g_bot_active || g_bot_pers.empty())
		return NULL;
	int n = FreeClientNumber(true);
	if (!n)
		return NULL;
	edict_t *ent = g_edicts + n;
	Bot *b = &g_bots[n];
	memset(b, 0, sizeof(*b));
	b->inuse = true;
	b->clientnum = n;
	b->slot = -1;
	b->survival_zombie = 1;
	b->common_infected = gi.cvar("om_survival_common_infected", "0", 0)->value != 0;
	if (b->common_infected && commonPackBank) {
		b->common_timbre = PickCommonTimbre();
		b->common_alt_effort = (b->common_timbre & 1) != 0;
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_TIMBRE ent %d voice %d\n", n, b->common_timbre);
	}
	b->common_state = CI_IDLE;
	b->pers = BotPers_Choose(false);
	if (b->pers < 0)
		b->pers = 0;
	g_bot_pers[b->pers].uses++;
	BotStrCpy(b->userinfo, g_bot_pers[b->pers].userinfo, sizeof(b->userinfo));
	/* male bodies only: the female player models carry a different anim set
	 * (no shuffle/limp) — the horde keeps a small rotation of full-set skins */
	{
		/* stock male bodies (the grafted omzombie vanim body is REVERTED — the
		 * vertex freeze corrupted the arm; the graft path needs a rewrite) */
		static const char *const skins[4] = {"mullins", "butcher", "cleaver", "dekker"};
		Info_SetValueForKey(b->userinfo, "skin", skins[n % 4]);
		/* test hook: force one skin for the whole wave (grafted bodies) */
		static cvar_t *test_skin = gi.cvar("om_survival_test_skin", "", 0);
		if (test_skin->string[0])
			Info_SetValueForKey(b->userinfo, "skin", test_skin->string);
	}
	/* blue side: survivors are red (team 2).  With team 0 the mode's SameTeam
	 * rule could make the zombie a "teammate" of the people he must eat. */
	b->team = 1;
	b->walk_dir = 1;
	b->roam_ds = 1;

	ent->client = game.clients + (n - 1);
	gclient_t *cl = ent->client;
	memset(&cl->resp, 0, sizeof(cl->resp));
	InitClientResp(cl);
	InitClientPersistant(cl);
	cl->pers.isbot = true;
	ent->svflags |= BOT_SVFLAG;
	/* common infected: for now the stock player bodies — the meso monster
	 * bodies (zcommon1-3 experiment) compile with run sequences only and no
	 * walk cycles at all; the player bodies carry the shuffle walk */
	char ui[MAX_INFO_STRING];
	BotStrCpy(ui, b->userinfo, sizeof(ui));
	ClientUserinfoChanged(ent, ui, false);
	cl->pers.connected = true;
	ClientBegin(ent);
	/* after ClientBegin (which placed him on a match spawn): move to the
	 * survival spawn point, mark him for the mode and leave only the knife. */
	cl->resp.team = 1; /* zombies are the blue side; survivors are red */
	ent->spawnflags |= SF_SURVIVAL_ZOMBIE; /* before the info write: the
	 * scoreboard/overhead-label entry for a wave zombie stays empty */
	Info_SetValueForKey(b->userinfo, "team_red_blue", "0");
	ClientUserinfoChanged(ent, b->userinfo, false);
	/* GM_UserinfoChanged puts every survival client on the red (survivor)
	 * side: force the zombie back to blue or it is a teammate of its prey */
	cl->resp.team = 1;
	/* no spawn protection for a mob: the 4 s ghost tint read as "standing" */
	cl->spawnprotect_time = 0;
	GhoulSetTint(ent, 1, 1, 1, 1);
	VectorCopy(origin, ent->s.origin);
	VectorClear(ent->velocity);
	ent->s.angles[YAW] = yaw;
	/* a client is simulated from pmove state: without this the next PMove
	 * snaps him back to the match spawn ClientBegin chose (teletowp rule) */
	if (ent->client)
		for (int i = 0; i < 3; i++)
			ent->client->ps.pmove.origin[i] = (short)(origin[i] * 8);
	if (cl->inv) {
		cl->inv->RemoveAll(true);
		cl->inv->SetVarI(1 << WP_KNIFE);
		cl->inv->GiveWeapon(WP_KNIFE, 0);
		cl->inv->SwitchToWeapon(WP_KNIFE); /* CurrentWeapon is a cached selection */
	}
	gi.linkentity(ent);
	b->idle_chat_time = level.time + 1.0e9f; /* zombies do not smalltalk */
	b->survival_prey_time = -100.0f; /* born calm: shamble from the first step */
	b->common_voice_hp = ent->health;
	/* L4D mix: about a third of the horde are runners that never walk */
	b->survival_runner = (n % 3) == 0;
	static cvar_t *pace = gi.cvar("om_survival_common_pace", "0", 0);
	if (b->common_infected && pace->value) {
		/* Keep the shared AI random stream intact during the idle approach. */
		static std::minstd_rand rolls(level.framenum + n);
		b->common_pace = 100 - 2 * std::uniform_int_distribution<int>(0, 5)(rolls);
		if (gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_PACE ent %d percent %d\n", n, b->common_pace);
	}
	/* a persistent gait: the horde is not a clone army */
	{
		static int gait_next;
		b->survival_gait = (gait_next++) % 3;
	}
	/* infected look: a sickly pale-green tint with per-body variance */
	{
		float v = 0.9f + (float)(n % 5) * 0.05f;
		GhoulSetTint(ent, 0.62f * v, 0.72f * v, 0.58f * v, 1.0f);
	}
	b->view_yaw = yaw;
	b->last_weapon = WP_KNIFE;
	return ent;
}

static void BotLeaveQuiet(edict_t *ent)
{
	/* the rules' client-leave hooks, body and hit-volume parts: G18/G9 own them (docs/impl/G5.md "Needs") */
	gclient_t *cl = ent->client;
	if (cl) {
		edict_t **parts[3] = {&cl->helper_lean, &cl->helper_crouch, &cl->helper_gun};
		for (auto p : parts)
			if (*p) {
				G_FreeEdict(*p);
				*p = NULL;
			}
	}
	GhoulRemove(ent);
	gi.unlinkentity(ent);
	ent->s.modelindex = 0;
	ent->solid = SOLID_NOT;
	ent->inuse = false;
	ent->classname = (char *)"disconnected";
	if (cl) {
		cl->pers.connected = false;
		cl->pers.isbot = false;
		if (cl->inv) {
			PlayerDeleteInventory(cl->inv);
			cl->inv = NULL;
		}
	}
	ent->svflags = 0; /* SPEC-AMEND-005 G5.1: bot removal clears the whole server-flags field */
}

void Bot_RemoveClient(Bot *b, bool resetslot)
{
	if (!b || !b->inuse)
		return;
	edict_t *ent = g_edicts + b->clientnum;
	const char *name = ent->client ? ent->client->pers.netname : "";
	if (gix.SP_Print)
		gix.SP_Print(NULL, BOTMSG(BM_DISCONNECTED), name);
	BotLeaveQuiet(ent);
	if (b->clientnum <= (int)maxclients->value)
		gi.configstring(OM_CS_PLAYER(b->clientnum - 1), "");
	if (b->slot >= 0 && b->slot < MAX_NET_CLIENTS) {
		if (g_slots[b->slot].bot == b->clientnum)
			g_slots[b->slot].bot = 0;
		if (resetslot)
			gi.cvar_set(g_slots[b->slot].name->name, BOT_UNSET);
	}
	b->inuse = false;
	g_noise[b->clientnum] = BotNoise{};
}

//==========================================================================================
// adding and removing (2)

static void SlotValue(int s, const char *v) { gi.cvar_set(g_slots[s].name->name, v); }

static int OldestRequest(void)
{
	int best = -1;
	for (int s = 0; s < MAX_NET_CLIENTS; s++)
		if (g_slots[s].request && (best < 0 || g_slots[s].request_time < g_slots[best].request_time))
			best = s;
	return best;
}

/* 5: drop; P = number of pending requests */
static void Drop(int P)
{
	int first = 0;
	for (int n = 1; n <= (int)maxclients->value; n++)
		if (g_bots[n].inuse) {
			first = n;
			break;
		}
	int freecount = 0;
	if (first)
		for (int n = first; n <= (int)maxclients->value; n++)
			if (!g_edicts[n].inuse)
				freecount++;
	if (first && P <= freecount)
		Bot_RemoveClient(&g_bots[first], false);
	else {
		int s = OldestRequest();
		if (s >= 0) {
			g_slots[s].request = false;
			SlotValue(s, BOT_UNSET);
		}
	}
}

static int PendingRequests(void)
{
	int P = 0;
	for (int s = 0; s < MAX_NET_CLIENTS; s++)
		if (g_slots[s].request)
			P++;
	return P;
}

/* SPEC-741 2 with SPEC-AMEND-005 G5.2: order shift-up, slot pass (with its removals), add, then fill or drop. R counts
 * every slot whose request time is set (pending requests and bots that joined through a slot), computed once before
 * the slot pass; every request made in this frame is checked against that value. */
static void Manage(void)
{
	int maxc = (int)maxclients->value;
	int H = 0, lastHuman = 0, firstBot = 0;
	for (int n = 1; n <= maxc; n++) {
		if (IsHumanNumber(n)) {
			H++;
			lastHuman = n;
		}
		if (g_bots[n].inuse && !firstBot)
			firstBot = n;
	}

	/* 1: a bot directly above the last human makes room */
	if (firstBot && firstBot == lastHuman + 1) {
		Bot *b = &g_bots[firstBot];
		bool higher = false;
		for (int n = firstBot + 1; n <= maxc; n++)
			if (g_avail[n] && !g_edicts[n].inuse)
				higher = true;
		Bot_RemoveClient(b, !higher);
		firstBot = 0;
		for (int n = 1; n <= maxc; n++)
			if (g_bots[n].inuse) {
				firstBot = n;
				break;
			}
	}

	int R = 0;
	for (int s = 0; s < MAX_NET_CLIENTS; s++)
		if (g_slots[s].request || (g_slots[s].bot && g_bots[g_slots[s].bot].inuse))
			R++;

	/* 2: poll the slots */
	bool perbot_teams = deathmatch->value == 7 && ((int)dmflags->value & 0x8000);
	for (int s = 0; s < MAX_NET_CLIENTS; s++) {
		BotSlot &sl = g_slots[s];
		const char *v = sl.name->string;
		bool unset = !strcmp(v, BOT_UNSET);
		Bot *b = sl.bot ? &g_bots[sl.bot] : NULL;
		if (b && !b->inuse) {
			sl.bot = 0;
			b = NULL;
		}
		if (unset) {
			if (b)
				Bot_RemoveClient(b, false);
			sl.request = false;
			continue;
		}
		if (!b && !sl.request) {
			if (H + R < maxc - 1) {
				sl.request = true;
				sl.request_time = level.time;
			} else {
				BotConsoleId(BOTMSG(BM_NOSLOT), v);
				SlotValue(s, BOT_UNSET);
			}
		} else if (b && strcmp(v, b->slotvalue)) {
			Bot_RemoveClient(b, true); /* renaming a bot just removes it in 1.07f */
		} else if (b && perbot_teams && strcmp(sl.team->string, sl.lastteam)) {
			BotStrCpy(sl.lastteam, sl.team->string, sizeof(sl.lastteam));
			b->team = (int)sl.team->value;
			char ui[MAX_INFO_STRING];
			BotStrCpy(ui, b->userinfo, sizeof(ui));
			ClientUserinfoChanged(g_edicts + b->clientnum, ui, true);
		}
	}

	/* 3: add - the oldest pending request, 1.5 s after the last add (last add + 1.5 <= now; the small tolerance keeps
	 * the observed exact 15-frame spacing despite float level times), with the join gap measured before the add */
	bool gap = !firstBot || firstBot - lastHuman > 2;
	int s = OldestRequest();
	if (s >= 0 && gap && g_last_add + 1.5f <= level.time + 0.001f && CreateBot(s)) {
		g_slots[s].request = false;
		g_last_add = level.time;
	}

	/* 4/5: drop when H + R = maxclients with requests pending (>= guards the slot-table overrun of SPEC-741 OQ 5);
	 * else fill: no 1.5 s spacing, only the join gap and H + R < maxclients - 1 (SPEC-AMEND-005 G5.2) */
	int P = PendingRequests();
	if (H + R >= maxc && P > 0)
		Drop(P);
	else if (gap && ((om_botquota && (int)om_botquota->value >= 0)
				? ((int)om_botquota->value > 0 && R < (int)om_botquota->value && H + R < maxc)
				: (bot_fillserv->value && H + R < maxc - 1))) {
		for (int k = 0; k < MAX_NET_CLIENTS; k++) {
			BotSlot &sl = g_slots[k];
			if (sl.bot || sl.request || strcmp(sl.name->string, BOT_UNSET))
				continue;
			int p = BotPers_Choose(false);
			if (p < 0)
				break;
			SlotValue(k, g_bot_pers[p].name);
			sl.request = true;
			sl.request_time = level.time;
			break;
		}
	}
}

//==========================================================================================
// per frame

/* SPEC-AMEND-005 G5.12: waypoint edit mode needs a listen server with cheats and the local player alone (no human
 * other than client number 1 in the game; bots do not count) */
static bool EditModeAllowed(void)
{
	if (!gix.cvar_value("cheats"))
		return false;
	if (dedicated && dedicated->value)
		return false;
	for (int n = 2; n <= game.maxclients; n++) {
		edict_t *e = g_edicts + n;
		if (e->inuse && e->client && !g_bots[n].inuse && !e->client->pers.isbot)
			return false;
	}
	return true;
}

/* Snapshot before the first slot is freed. Only simultaneous, nearby final
 * breaths share the gain budget; a distant fight keeps its own mix. */
static float CommonBreathGain(edict_t *ent, vec3_t *origins, int &count)
{
	if (!count) {
		for (int n = 1; n <= game.maxclients; ++n) {
			const Bot &b = g_bots[n];
			const edict_t *e = g_edicts + n;
			if (b.inuse && b.common_timbre && e->inuse && e->client && (e->health <= 0 || e->deadflag)) {
				VectorCopy(e->s.origin, origins[count]);
				++count;
			}
		}
	}
	int nearby = 0;
	for (int i = 0; i < count; ++i) {
		vec3_t delta;
		VectorSubtract(origins[i], ent->s.origin, delta);
		if (DotProduct(delta, delta) <= 1200.0f * 1200.0f)
			++nearby;
	}
	return nearby > 2 ? 2.0f / nearby : 1.0f;
}

void Bot_RunFrame(void)
{
	/* start of every server frame, skipped while freezeworld is set: bot_wp_edit is forced back to 0 unless edit mode
	 * is allowed (SPEC-AMEND-005 G5.12) */
	if (bot_wp_edit && bot_wp_edit->value != 0 && !(freezeworld && freezeworld->value) && !EditModeAllowed())
		gi.cvar_set("bot_wp_edit", "0");
	if (!g_bot_active || !deathmatch->value)
		return;
	/* the waypoints are loaded by the loader entity's think at level time 10.0 (Bot_WaypointLoaderThink), after the
	 * bot manager of that frame ran: the manager sees "ready" one frame later (SPEC-AMEND-005 G5.2: first fill
	 * request at 10.1, first fill bot at 10.2) */
	if (!g_wps.initialised)
		return;
	/* an explosive freed without going off (removed by a cinematic, level change) leaves the lists too */
	for (size_t i = 0; i < g_danger.size();)
		if (!g_danger[i].ent || !g_danger[i].ent->inuse || !(g_danger[i].ent->flags & FL_THROWNEQUIP))
			g_danger.erase(g_danger.begin() + i);
		else
			i++;
	if (g_wps.editmode)
		BotWp_EditFrame();
	if (g_wps.ready || g_wps.roam)
		Manage();
	BotChat_Frame();
	vec3_t breaths[MAX_CLIENTS];
	int breathCount = 0;
	for (int n = 1; n <= game.maxclients; n++) {
		Bot *b = &g_bots[n];
		edict_t *ent = g_edicts + n;
		if (!b->inuse || !ent->inuse || !ent->client)
			continue;
		/* Zombie Survive: a dead wave zombie becomes a lasting corpse (the
		 * ghoul moves into the body queue at once), then the slot returns to
		 * the pool for the next wave.  A corpse never thinks: before this the
		 * dead client kept running Bot_Think and the body slid around. */
		if (b->survival_zombie && (ent->health <= 0 || ent->deadflag)) {
			if (b->common_infected)
				b->common_state = CI_DEAD;
			if (b->survival_dead_since <= 0.0f) {
				b->survival_dead_since = level.time;
				/* Keep the legacy draws: changing voices must not reroll the wave. */
				const char *death = "enemy/dog/Die.wav";
				if (rand() & 1) {
					static const char *const fams[3] = {"Arab", "Fem", "Jpn"};
					death = va("Enemy/Dth/%s/Scream%d.wav", fams[rand() % 3], 1 + rand() % 8);
				}
				if (b->common_infected && CommonVoiceEnabled()) {
					/* The client slot goes away immediately. Anchor the last breath here. */
					death = CommonVocalClip(b, CIVOX_DEATH);
					if (!death)
						death = va("Enemy/Dth/Arab/Choke%d.wav", 1 + (b->clientnum & 1));
					float gain = b->common_timbre ? CommonBreathGain(ent, breaths, breathCount) : 1.0f;
					gi.positioned_sound(ent->s.origin, ent, CHAN_VOICE, gi.soundindex(death), gain, ATTN_NORM, 0);
				} else
					gi.sound(ent, CHAN_VOICE, gi.soundindex(death), 1.0f, ATTN_NORM, 0);
				CopyToBodyQue(ent); /* ghoul moves into a bodyque corpse (match-long) */
				/* the dead client must not linger connected: an unlinked dead
				 * client with a stale cmd queue destabilizes the pmove trace.
				 * The corpse lives on in the body queue; the slot frees at once. */
				Bot_RemoveClient(b, false);
			}
			continue;
		} else if (b->survival_zombie)
			b->survival_dead_since = 0.0f;
		usercmd_t cmd;
		memset(&cmd, 0, sizeof(cmd));
		Bot_Think(b, ent, &cmd);
		ClientThink(ent, &cmd);
	}
	BotWp_RecordFrame();
}

//==========================================================================================
// hooks

int Bot_ClientCommand(edict_t *ent)
{
	if (g_bot_active && GM_Mode() == GM_SURVIVAL && !Q_stricmp(gi.argv(0), "omshove")) {
		static cvar_t *shove = gi.cvar("om_survival_common_shove", "0", 0);
		int n = G_EdictNum(ent);
		if (shove->value && !level.intermissiontime && !game.cinematic && n > 0 && n <= game.maxclients &&
		    level.framenum >= shoveReady[n] && !BotFor(ent) && ent->health > 0 && !ent->deadflag &&
		    !ent->client->resp.spectator && !ent->client->pers.spectator)
			shoveReady[n] = level.framenum + (CommonShove(ent) ? 16 : 4);
		return 1;
	}
	/* SPEC-AMEND-005 G5.12: accepted only while bot_wp_edit != 0 and edit mode is allowed; otherwise the command
	 * falls through to the ordinary client commands (chat). Placement itself still needs edit mode (14.11). */
	if (!g_bot_active || !bot_wp_edit || bot_wp_edit->value == 0 || !g_wps.initialised || !EditModeAllowed())
		return 0;
	return BotWp_EditorCommand(ent, gi.argv(0));
}

void Bot_SlotTaken(edict_t *ent)
{
	if (!g_bot_active)
		return;
	int n = (int)(ent - g_edicts);
	if (n < 1 || n > MAX_CLIENTS)
		return;
	if (g_bots[n].inuse)
		Bot_RemoveClient(&g_bots[n], false);
	g_avail[n] = false;
}

void Bot_SlotFreed(edict_t *ent)
{
	if (!g_bot_active)
		return;
	int n = (int)(ent - g_edicts);
	if (n < 1 || n > MAX_CLIENTS || g_bots[n].inuse)
		return;
	shoveReady[n] = 0;
	g_avail[n] = true;
}

int Bot_IsBot(const edict_t *ent) { return BotFor(ent) != NULL; }

int Bot_Fighting(const edict_t *ent)
{
	Bot *b = BotFor(ent);
	return b && b->enemy && b->enemy->inuse && b->enemy->health > 0;
}

const char *Bot_Userinfo(const edict_t *ent)
{
	Bot *b = BotFor(ent);
	return b ? b->userinfo : NULL;
}

BotShared *Bot_State(edict_t *ent)
{
	Bot *b = BotFor(ent);
	return b ? &b->shared : NULL;
}

void Bot_SpawnSpot(edict_t *ent, edict_t *spot)
{
	Bot *b = BotFor(ent);
	if (b && spot)
		b->last_wp = BotWp_SpawnWaypoint(spot);
}

static bool CommonHurtAlertEnabled()
{
	static cvar_t *hurt_alert = gi.cvar("om_survival_common_hurt_alert", "0", 0);
	return hurt_alert->value != 0;
}

/* A different survivor can still stagger us, but cannot steal a live pursuit. */
static bool CommonKeepTarget(const Bot *b, edict_t *ent, edict_t *candidate)
{
	static cvar_t *focus = gi.cvar("om_survival_common_focus", "0", 0);
	return focus->value && b->common_target != candidate && CommonTargetValid(ent, b->common_target);
}

static void CommonStartAlert(Bot *b)
{
	b->common_state = CI_ALERT;
	b->common_alert_noise = 0;
	b->common_alert_phase = 0;
	b->common_state_until = Bot_CommonAlertDeadline();
}

bool CommonCallActive(const Bot *b)
{
	return b->common_state == CI_ALERT || b->common_call_until > level.time + 4.0f;
}

int Bot_ProtectCommonCall(const edict_t *ent)
{
	const Bot *b = BotFor(ent);
	/* G3 can queue a human pain line before HP is settled. The reactive bank
	 * owns this channel through death, not just for the duration of a call. */
	return b && b->common_infected && CommonVoiceEnabled() &&
	       (CommonCallActive(b) || CommonReactions(b));
}

void Bot_Damaged(edict_t *targ, edict_t *attacker)
{
	Bot *b = BotFor(targ);
	if (!b || !attacker || attacker == targ)
		return;
	/* a wave zombie answers a turret/trap that hurt it: the machine becomes
	 * the target until it is down (deployables are not clients) */
	if (b->survival_zombie && !attacker->client && attacker->takedamage &&
	    attacker->health > 0) {
		b->survival_prop = attacker;
		b->survival_prop_until = level.time + 20.0f;
	}
	/* G3 already voices wounds. Keep the old roll, not a second yelp. */
	if (b->survival_zombie && targ->health > 0 && gix.flrand(0.0f, 1.0f) < 0.25f &&
	    (!b->common_infected || !CommonVoiceEnabled()))
		gi.sound(targ, CHAN_VOICE, gi.soundindex("enemy/dog/Pain.wav"), 0.9f, ATTN_NORM, 0);
	if (!attacker->client)
		return;
	if (bot_notarget && bot_notarget->value)
		return;
	if (b->common_infected) {
		Bot *ab = BotFor(attacker);
		if (ab && ab->common_infected)
			return;
		if (!CommonKeepTarget(b, targ, attacker)) {
			b->common_target = attacker;
			b->enemy = attacker;
		}
		const bool hurt_alert = CommonHurtAlertEnabled();
		if (hurt_alert) {
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_HURT ent %d target %d t %.2f from %s\n", G_EdictNum(targ),
				           G_EdictNum(b->common_target), level.time, CommonStateName(b->common_state));
			/* A hit can wake a sleeper, but must not skip or restart its shriek. */
			if (b->common_state == CI_IDLE)
				CommonStartAlert(b);
			if (b->common_state == CI_ALERT)
				return;
		}
		b->common_stagger_until = hurt_alert ? (level.framenum + 2) * FRAMETIME : level.time + 0.20f;
		b->common_state = CI_STAGGER;
		return;
	}
	if (b->enemy)
		return;
	/* a wave zombie never turns on the horde */
	if (b->survival_zombie) {
		Bot *ab = BotFor(attacker);
		if (ab && ab->survival_zombie)
			return;
	}
	b->enemy = attacker;
}

void Bot_Killed(edict_t *victim, edict_t *attacker, int mod)
{
	(void)mod;
	if (!g_bot_active || !deathmatch->value)
		return;
	if (!victim || !attacker || !attacker->client || attacker == victim)
		return;
	Bot *bv = BotFor(victim), *ba = BotFor(attacker);
	if (bv)
		BotChat_Trigger(bv, attacker, 1);
	if (ba)
		BotChat_Trigger(ba, victim, 2);
}

/* SPEC-741 6 with SPEC-AMEND-005 G5.5: each noise sets its own kind (the latest wins), the loudness is the maximum
 * within the window, the window restarts at every noise (expiry = now + 1) and an expired record starts from 0 */
static void RecordNoise(edict_t *who, float loudness, int kind)
{
	int n = (int)(who - g_edicts);
	if (n < 1 || n > MAX_CLIENTS)
		return;
	BotNoise &r = g_noise[n];
	if (r.expiry <= level.time)
		r.loudness = 0;
	if (loudness > r.loudness)
		r.loudness = loudness;
	r.kind = kind;
	r.time = level.time;
	r.expiry = level.time + 1.0f;
}

static edict_t *PlayerOf(edict_t *ent)
{
	if (!ent)
		return NULL;
	if (ent->classname && !strcmp(ent->classname, "player") && ent->client)
		return ent;
	if (ent->owner && ent->owner->client && ent->owner->classname && !strcmp(ent->owner->classname, "player"))
		return ent->owner;
	return NULL;
}

void Bot_SoundNoise(edict_t *ent, float volume, int lastarg)
{
	if (!g_bot_active || lastarg == 1)
		return;
	edict_t *p = PlayerOf(ent);
	if (p)
		RecordNoise(p, volume * 200.0f, 0);
}

int Bot_DropSound(edict_t *ent, int lastarg) { return lastarg == 1 && BotFor(ent) != NULL; }

void Bot_FootstepNoise(edict_t *ent)
{
	if (g_bot_active && ent && ent->client)
		RecordNoise(ent, 250.0f, 2);
	Bot *sender = BotFor(ent);
	if (g_bot_active && ent && ent->client && (!sender || !sender->common_infected)) {
		static cvar_t *steps = gi.cvar("om_survival_common_step_hearing", "0", 0);
		if (gix.cvar_value("om_botdebug") >= 5)
			gi.dprintf("CI_STEP ent %d t %.2f cycle %d speed %.2f at (%.2f %.2f %.2f)\n",
			           G_EdictNum(ent), level.time, ent->client->bobcycle, ent->client->xyspeed,
			           ent->s.origin[0], ent->s.origin[1], ent->s.origin[2]);
		/* SPEC-780 also emits a footstep when stopping resets the bob clock.
		 * Keep that event and ordinary bot hearing, but don't wake the pack. */
		if (steps->value && ent->client->bobcycle == 0)
			return;
		Bot_CommonInfectedNoise(ent, ent->s.origin, 400.0f, 2);
	}
}

float Bot_CommonAlertDeadline()
{
	static cvar_t *ticks = gi.cvar("om_survival_common_alert_ticks", "0", 0);
	/* Match G_RunFrame's clock: adding 0.30f to a rounded timestamp can
	 * overshoot the third tick and hold the infected for a fourth. */
	return ticks->value ? (level.framenum + 3) * FRAMETIME : level.time + 0.30f;
}

/* A zero command still coasts for a tick. Brake once on sight or sound,
 * never on damage or in the air. Later impulses still go through PMove. */
void Bot_CommonPlantFeet(edict_t *ent)
{
	static cvar_t *plant = gi.cvar("om_survival_common_plant", "0", 0);
	if (!plant->value || !ent->groundentity || !ent->client)
		return;
	/* Only cancel the previous walk, not a new external impulse. Keep the
	 * velocity snapshots in sync: a mismatch alone triggers InitialSnap
	 * and moves even a stationary bot one position quantum on each axis. */
	gclient_t *cl = ent->client;
	for (int i = 0; i < 2; ++i)
		if (ent->velocity[i] != cl->old_pmove.velocity[i] * 0.125f)
			return;
	for (int i = 0; i < 2; ++i) {
		ent->velocity[i] = 0;
		cl->ps.pmove.velocity[i] = cl->old_pmove.velocity[i] = 0;
	}
}

/* Prefer voices near the listener's prey. Break close ties by the per-life
 * timbre without touching the AI random stream or the sound attenuation. */
static float CommonAnswerCost(const Bot *runner, const edict_t *target)
{
	vec3_t delta;
	VectorSubtract(g_edicts[runner->clientnum].s.origin, target->s.origin, delta);
	return VectorLength(delta) + 6.0f * runner->common_timbre;
}

/* Both recruitment paths finish their scan before either reply can play. */
void CommonQueueAnswer(Bot *listener, const Bot *caller, int responders[2])
{
	static cvar_t *answers = gi.cvar("om_survival_common_answers", "0", 0);
	static cvar_t *nearby = gi.cvar("om_survival_common_near_answers", "0", 0);
	if (!answers->value || !listener->common_timbre || !caller || !CommonVoiceEnabled() ||
	    listener->common_state != CI_IDLE || listener->common_timbre == caller->common_timbre)
		return;
	for (int slot = 0; slot < 2; ++slot) {
		Bot *prev = responders[slot] ? &g_bots[responders[slot]] : NULL;
		int voice = listener->common_timbre;
		if (prev && (!nearby->value || !caller->common_target ||
		             CommonAnswerCost(prev, caller->common_target) <= CommonAnswerCost(listener, caller->common_target))) {
			if (voice == prev->common_timbre)
				return;
			continue;
		}
		responders[slot] = listener->clientnum;
		listener->common_answer_frame = level.framenum + (slot ? 11 + voice % 2 : 5 + voice % 3);
		if (!prev)
			return;
		prev->common_answer_frame = 0;
		if (voice == prev->common_timbre)
			return;
		listener = prev;
	}
}

void Bot_CommonInfectedNoise(edict_t *source, const vec3_t where, float radius, int kind)
{
	if (!g_bot_active || !source)
		return;
	edict_t *target = source;
	Bot *sender = BotFor(source);
	int answers[2] = {};
	if (sender && sender->common_infected)
		target = sender->common_target;
	if (!target || !target->client || target->health <= 0)
		return;
	for (int n = 1; n <= game.maxclients; n++) {
		Bot *b = &g_bots[n];
		edict_t *infected = g_edicts + n;
		vec3_t delta;
		VectorSubtract(infected->s.origin, where, delta);
		if (!b->inuse || !b->common_infected || !infected->inuse || infected == source ||
		    !infected->client || infected->health <= 0 || VectorLength(delta) > radius)
			continue;
		if (kind != 3 && b->common_state == CI_STAGGER) {
			/* Noise can arrive on the release tick before the bot thinks.
			 * Our own prey's step or shot is not a fresh sighting. */
			static cvar_t *focus = gi.cvar("om_survival_common_shove_focus", "0", 0);
			if (focus->value && b->common_shove_end > 0 && level.framenum <= b->common_shove_end &&
			    b->common_target == target && CommonTargetValid(infected, target))
				continue;
			/* Bullet noise arrives after damage. Keep running through the stumble. */
			if (CommonHurtAlertEnabled())
				continue;
		}
		if (CommonKeepTarget(b, infected, target))
			continue;
		if (kind == 1)
			b->common_heard_until = level.framenum + 20;
		else if (b->common_target != target)
			b->common_heard_until = 0;
		/* A call about our current victim must not cancel a pending swipe. */
		const bool keepAttack = kind == 3 && b->common_state == CI_ATTACK &&
		                        b->common_target == target && gix.cvar_value("om_survival_common_contact");
		b->common_target = target;
		b->enemy = target;
		if (kind == 3) {
			CommonQueueAnswer(b, sender, answers);
			if (!keepAttack)
				b->common_state = CI_CHASE;
			b->common_alert_phase = 0;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_HEARD ent %d caller %d target %d t %.2f dist %.1f\n", n,
				           G_EdictNum(source), G_EdictNum(target), level.time, VectorLength(delta));
		} else if (b->common_state == CI_IDLE || b->common_state == CI_STAGGER) {
			if (b->common_state == CI_IDLE)
				Bot_CommonPlantFeet(infected);
			CommonStartAlert(b);
			b->common_alert_noise = kind;
			if (gix.cvar_value("om_botdebug") >= 4)
				gi.dprintf("CI_NOISE ent %d kind %d target %d t %.2f dist %.1f\n", n,
				           kind, G_EdictNum(target), level.time, VectorLength(delta));
		}
	}
}

void Bot_PlayerNoise(edict_t *ent, float loudness)
{
	if (g_bot_active && ent && ent->client)
		RecordNoise(ent, loudness, 0);
}

void Bot_Explosive(edict_t *ent, int kind, int add)
{
	if (!g_bot_active || !ent)
		return;
	for (size_t i = 0; i < g_danger.size(); i++)
		if (g_danger[i].ent == ent) {
			if (!add)
				g_danger.erase(g_danger.begin() + i);
			return;
		}
	if (add)
		g_danger.push_back(BotDanger{ent, kind});
}
