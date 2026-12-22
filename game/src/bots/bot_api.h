/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Implements: SPEC-741 (multiplayer bots: hooks between the game module and the bot system)
 * Owner: package G5 (game/src/bots). Called from G18 (player/client, items, projectiles, game loop), G3 (damage),
 * G9 (game modes). Do not edit outside G5; ask G5 for changes.
 *
 * The bot system only runs under deathmatch-family rules (cvar `deathmatch` != 0); every hook below returns at once
 * otherwise, so callers need no checks of their own. Where a hook must be called (SPEC sections in brackets):
 *
 *   G_RunFrame, once per server frame, before the entity loop     Bot_RunFrame()             [741 2, 5]
 *   SP_worldspawn, deathmatch and sv_globalrankings == 0           Bot_WorldSpawn()           [741 1.1; 760 B1.4]
 *   the waypoint loader entity's think (at + 10 s)                 Bot_WaypointLoaderThink    [741 1.2; AMEND-005 G5.2]
 *   level exit (ExitLevel) and ShutdownGame                        Bot_LevelExit()            [741 1.4]
 *   ClientCommand, before every other command                      Bot_ClientCommand(ent)     [741 editor; 780 dispatch]
 *   ClientPreConnect (deathmatch)                                   Bot_SlotTaken(ent)         [741 2.6; 780 1]
 *   ClientDisconnect (humans)                                       Bot_SlotFreed(ent)         [741 2.6; 780 3]
 *   PutClientInServer: a bot copies Bot_Userinfo(ent) first        Bot_IsBot(ent)             [780 4.2]
 *   spawn-point selection, after the spot is chosen                 Bot_SpawnSpot(ent, spot)   [741 3, 14.5]
 *   the moment a client is killed (obituary)                        Bot_Killed(victim, attacker, mod) [741 12]
 *   damage to a client by an attacker                               Bot_Damaged(targ, attacker) [741 6]
 *   sound import wrapper (#22/#23), non-local sounds                Bot_SoundNoise(ent, volume, lastarg) [741 6; 760 B9.1]
 *   footstep events 3-6                                             Bot_FootstepNoise(ent)     [741 6; 780 11.7]
 *   PlayerNoise                                                     Bot_PlayerNoise(ent, loudness) [741 6]
 *   grenade / C4 / flash pack thrown or placed, and when it goes off Bot_Explosive(ent, kind, add) [741 10; 782]
 *   a client's `say` / `say_team` text (for bot replies)            Bot_HeardChat(speaker, text) [741 12]
 *
 * Sound rule (SPEC-741 6, SPEC-760 B9.1): a sound whose last start argument ("local") is 1 started by a bot is not
 * played at all: the sound wrapper asks Bot_DropSound(ent, local) and skips the engine call when it returns 1.
 *
 * Realistic mode (SPEC-741 11, SPEC-790 5): the "tired" values are maintained outside the bot code; the game-mode
 * code writes them through Bot_State(ent).
 */
#ifndef OM_BOT_API_H
#define OM_BOT_API_H

#include "../g_local.h"

enum { BOT_EXPLOSIVE_GRENADE = 0, BOT_EXPLOSIVE_C4 = 1, BOT_EXPLOSIVE_FLASHPACK = 2 };

/* values other packages maintain for a bot (Realistic mode fatigue, SPEC-741 11 / SPEC-790 5) */
struct BotShared {
	float tired_seen;   /* level time at which the per-bot tired flag was last seen set */
	int fatigue;        /* per-bot counter (walks for 3 s after exceeding 50 while the bot had no enemy) */
	float fatigue_over; /* level time at which the counter last exceeded 50 without an enemy */
	int running;        /* "running" state read by the fatigue rule */
};

/* Game-mode facts the bot objectives need (SPEC-741 15). G9 installs them with Bot_SetModeHooks(); any NULL entry
 * keeps the bot system's fallback (noted per entry). */
struct BotModeHooks {
	int (*client_team)(edict_t *player);           /* 1 blue / 2 red / 0 none; fallback client->resp.team */
	int (*flag_team)(edict_t *flag);               /* team of a CTF flag item (#36); fallback 0 = unknown */
	int (*flag_at_base)(edict_t *flag);            /* fallback: 1 */
	edict_t *(*flag_carrier)(int team);            /* client carrying the flag of `team`; fallback: inventory scan */
	edict_t *(*assassin_target)(edict_t *player);  /* fallback NULL = no restriction */
	int (*assassin_hunts)(edict_t *hunter, edict_t *victim); /* fallback 0 */
	int (*control_owner)(edict_t *controlflag);    /* team owning a control point (#39), 0 none; fallback 0 */
	int (*tired)(edict_t *player);                 /* Realistic "tired" flag; fallback 0 */
};
void Bot_SetModeHooks(const BotModeHooks *hooks);

void Bot_WorldSpawn(void);
/* think of the waypoint loader entity spawned with the bot system's level start: the waypoints are loaded inside an
 * entity think of frame 10.0, after that frame's bot manager ran (SPEC-AMEND-005 G5.2); frees the entity */
void Bot_WaypointLoaderThink(edict_t *self);
void Bot_WaypointStatus(int *count, int *paths, int *ready);
void Bot_WaypointBases(int *blue_base, int *red_base);
int Bot_WaypointHullClear(const vec3_t from, const vec3_t to, const vec3_t mins,
                          const vec3_t maxs, edict_t *ignore, float step_height);
int Bot_WaypointTeamSpawn(int team, int ordinal);
int Bot_WaypointIsSpawn(int node);
int Bot_WaypointNodeOrigin(int node, vec3_t out);
int Bot_WaypointSurvivalNodeOrigin(int node, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out);
int Bot_WaypointNextRouteNode(int current, int dest, vec3_t out, int *next);
int Bot_WaypointNextRouteNodeHull(int current, int dest, const vec3_t from, const vec3_t mins,
	                              const vec3_t maxs, edict_t *ignore, vec3_t out, int *next);
int Bot_WaypointNextRouteNodeHullAvoid(int current, int dest, int avoid, const vec3_t from,
	                                   const vec3_t mins, const vec3_t maxs, edict_t *ignore,
	                                   vec3_t out, int *next);
int Bot_WaypointNextRouteNodeHullAvoid2(int current, int dest, int avoid, int avoid2,
                                   const vec3_t from, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out, int *next);
int Bot_WaypointNextRouteNodeHullAvoidList(int current, int dest, const int *avoid, int avoid_count,
                                   const vec3_t from, const vec3_t mins, const vec3_t maxs,
                                   edict_t *ignore, vec3_t out, int *next);
/* Survival: compute a complete hull-validated node path from `from` to `dest`.
 * Returns the node count written to `nodes` (max `max_nodes`), 0 when no such
 * path exists.  Computed once per zombie at spawn; runtime follows it blindly.
 * `avoid` lists nodes whose edges recently failed physically (closed gates);
 * the BFS routes around them while they are temporarily blacklisted. */
int Bot_WaypointSurvivalPath(const vec3_t from, int dest, const vec3_t mins,
                             const vec3_t maxs, edict_t *ignore, int *nodes, int max_nodes,
                             const int *avoid, int avoid_count);
int Bot_WaypointNextTeamRoute(const vec3_t from, int team, vec3_t out, int *start, int *dest, int *next);
/* Zombie Survive: the waypoint nearest the survivor base (routing target for
 * wave bots; 0 when the graph has no base). */
int Bot_WaypointSurvivalBaseNode(const vec3_t from);
/* Zombie Survive: create one knife-only wave zombie as a bot client at
 * `origin`/`yaw`.  Returns the client edict, NULL when no slot is free. */
edict_t *Bot_SurvivalZombieSpawn(const vec3_t origin, float yaw);
/* Give a just-spawned common a surveyed opening leg, not a target. */
void Bot_SurvivalApproach(edict_t *ent, const vec3_t *points, int count);
int Bot_WaypointSurvivalSpawn(const vec3_t from, const vec3_t mins, const vec3_t maxs,
                              edict_t *ignore, vec3_t out, int *node);
void Bot_WaypointDebugLine(const vec3_t from, const vec3_t to, unsigned rgba, int duration);

void Bot_RunFrame(void);
void Bot_LevelExit(void);
int Bot_ClientCommand(edict_t *ent);
void Bot_SlotTaken(edict_t *ent);
void Bot_SlotFreed(edict_t *ent);
int Bot_IsBot(const edict_t *ent);
int Bot_Fighting(const edict_t *ent);
const char *Bot_Userinfo(const edict_t *ent);
void Bot_SpawnSpot(edict_t *ent, edict_t *spot);
void Bot_Killed(edict_t *victim, edict_t *attacker, int mod);
void Bot_Damaged(edict_t *targ, edict_t *attacker);
int Bot_ProtectCommonCall(const edict_t *ent);
void Bot_SoundNoise(edict_t *ent, float volume, int lastarg);
int Bot_DropSound(edict_t *ent, int lastarg);
void Bot_FootstepNoise(edict_t *ent);
void Bot_CommonInfectedNoise(edict_t *source, const vec3_t where, float radius, int kind);
void Bot_PlayerNoise(edict_t *ent, float loudness);
void Bot_Explosive(edict_t *ent, int kind, int add);
void Bot_HeardChat(edict_t *speaker, const char *text);
BotShared *Bot_State(edict_t *ent); /* NULL for a non-bot */

#endif
