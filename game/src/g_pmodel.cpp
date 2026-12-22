// SPDX-License-Identifier: GPL-2.0-or-later
// OpenMerc game module - deathmatch player models: the level-start model list (.gpl / .gpm), the per-player
// model set-up (Ghoul instance, skins, parts, bolt-ons, body) and the third-person animation choice.
// Models, instances and bolt-ons go through the Ghoul glue (SPEC-791, G9); bodies are G3's (SPEC-722).
// Implements: SPEC-780 16, SPEC-010 D (player-model description use), SPEC-121 (.gpl list)

#include "g_local.h"
#include "ghoulglue/gg_ghoul.h" /* G9: model records, instances, bolt-ons */
#include "damage/damage_api.h"  /* G3: player bodies */
#include "modes/g_modes.h"       /* G9: carried CTF flag */
#include "bots/bot_api.h"        /* G5: a bot must not play a pose that points the gun off the shot */
#include "bots/bot_local.h"      /* BotFor: the survival limp state */

using namespace ghoul;

#define MAX_PMODELS 128
#define MAX_PBOLTONS 128

struct PBolton {
	char file[100];             // relative to ghoul/pmodels/
	IGhoulPlayerModel *desc;
	GGModel *rec;               // game model record (NULL: menu-only bolt-on)
	char skin[100];             // first skin of the .gbm ("" = none)
};

struct PModel {
	char name[64];
	IGhoulPlayerModel *desc;
	GGModel *rec;
	char dir[100], base[64], list[64], face[64], team[64], sounddir[100];
	bool female;
};

static PModel pmodels[MAX_PMODELS];
static int npmodels;
static int publicModels;
static constexpr int infectedSkins = 6;
static int pmodel_default = -1;
static PBolton pboltons[MAX_PBOLTONS];
static int npboltons;

static void PM_Touch(const char *path)
{
	IGhoulSystem *gs = GhoulSys();
	if (gs)
		gs->TouchFile(path);
}

static void PM_FreeDescs(void)
{
	for (int i = 0; i < npmodels; i++)
		if (pmodels[i].desc)
			pmodels[i].desc->Destroy(1);
	for (int i = 0; i < npboltons; i++)
		if (pboltons[i].desc)
			pboltons[i].desc->Destroy(1);
	memset(pmodels, 0, sizeof(pmodels));
	memset(pboltons, 0, sizeof(pboltons));
	publicModels = npmodels = npboltons = 0;
	pmodel_default = -1;
}

struct PModel;
static void PM_BuildRecord(PModel *pm);
static void PM_PrecacheBody(PModel *pm);

// a skin of a bolt-on record: on the named material, else on the material(s) the object has (captures
// suite1/rec jpndm2: `gina_guns.gbm` names material `acc_gina_guns`, the object's only material is
// `ACC_HOLSTER_RED`, and the original's record carries skin ACC_HOLSTER_RED; likewise box_rick, brian_beret,
// joe_head, knife_jim)
static void PM_BoltonSkin(GGModel *rec, const char *material, const char *skin)
{
	IGhoulObject *o = GG_Object(rec);
	if (o && material && material[0] && o->FindMaterial(material))
		GG_RegisterSkin(rec, material, skin);
	else
		GG_RegisterSkinAnyMaterial(rec, skin);
}

// a bolt-on description (`boltons/<name>.gbm`): file recorded as used, its game model registered.
// `modelskin` = the last skin entry of the player model being loaded: a .gbm without skins gets a record with
// that skin (observed, OPEN_QUESTIONS G18 36: antenna.gbm on iceman → ACC_ANTENNA record with F_SIBTROOP2, sword.gbm
// on ninja → ACC_SWORD with H_NINJA)
static PBolton *PM_Bolton(const char *file, const char *modelskin = NULL)
{
	for (int i = 0; i < npboltons; i++)
		if (!Q_stricmp(pboltons[i].file, file))
			return &pboltons[i];
	if (npboltons >= MAX_PBOLTONS || !gix.NewPlayerModelInfo)
		return NULL;
	PBolton *b = &pboltons[npboltons];
	memset(b, 0, sizeof(*b));
	Com_sprintf(b->file, sizeof(b->file), "%s", file);
	PM_Touch(va("ghoul/pmodels/%s", file));
	b->desc = gix.NewPlayerModelInfo(file);
	if (!b->desc || !b->desc->IsLoaded()) {
		if (b->desc)
			b->desc->Destroy(1);
		b->desc = NULL;
		npboltons++;
		return b;
	}
	PlayerSkinEntry se;
	int ns = b->desc->NumSkins();
	if (ns > 0 && b->desc->GetSkinEntry(1, &se))
		Com_sprintf(b->skin, sizeof(b->skin), "%s", se.skin);
	else if (modelskin && modelskin[0])
		Com_sprintf(b->skin, sizeof(b->skin), "%s", modelskin);
	const char *dir = b->desc->GetModelDir();
	const char *list = b->desc->GetSequenceList();
	const char *game = b->desc->GetBaseModel();
	// the game model (token 3) is the record's base sequence and its list: the original does not load the
	// sequence list of token 4 for a bolt-on (nightvision.gbm: `acc_nightvision.gsq` with acc_nightvision and
	// fade_nightvision is never registered, only ACC_NIGHTVISION2; captures suite1, 43 DM maps). A .gbm with skins
	// gets a record for its first skin with exactly those skins registered; one without skins a record with the
	// player model's last skin (above); only without either a record with all skins (SPEC-791 1)
	(void)list;
	if (dir && dir[0] && game && game[0]) {
		if (b->skin[0]) {
			b->rec = GG_FindModel(dir, game, false, b->skin, NULL);
			if (b->rec && !GG_Prepared(b->rec)) {
				if (ns > 0) {
					for (int k = 1; k <= ns; k++)
						if (b->desc->GetSkinEntry(k, &se))
							PM_BoltonSkin(b->rec, se.material, se.skin);
				} else
					PM_BoltonSkin(b->rec, NULL, b->skin);
				GG_Prepare(b->rec);
			}
		} else
			b->rec = GG_FindModel(dir, game, true, NULL, NULL);
	}
	npboltons++;
	return b;
}

// death and pain voice files of a model's sound directory (the list of SPEC-722 voices)
static void PM_PrecacheVoices(const char *dir)
{
	static const struct { const char *e; int n; } gv[] = {{"Burn", 1}, {"Choke", 2}, {"Crotch", 2}, {"Hit", 3},
		{"Scream", 8}, {"Writhe", 7}, {"Limp", 3}, {"Getup", 1}, {"Disarm", 1}};
	if (!dir || !dir[0])
		return;
	for (auto &g : gv)
		for (int k = 1; k <= g.n; k++)
			gi.soundindex(va("%s/%s%d.wav", dir, g.e, k));
}

static void PM_LoadModel(const char *name, bool skinOnly = false)
{
	if (npmodels >= MAX_PMODELS)
		return;
	for (int i = 0; i < npmodels; i++)
		if (!Q_stricmp(pmodels[i].name, name))
			return;
	IGhoulPlayerModel *d = gix.NewPlayerModelInfo ? gix.NewPlayerModelInfo(va("%s.gpm", name)) : NULL;
	if (!d)
		return;
	if (!d->IsLoaded()) {
		d->Destroy(1);
		return;
	}
	PModel *pm = &pmodels[npmodels];
	memset(pm, 0, sizeof(*pm));
	Com_sprintf(pm->name, sizeof(pm->name), "%s", name);
	pm->desc = d;
	Com_sprintf(pm->dir, sizeof(pm->dir), "%s", d->GetModelDir());
	Com_sprintf(pm->base, sizeof(pm->base), "%s", d->GetBaseModel());
	Com_sprintf(pm->list, sizeof(pm->list), "%s", d->GetSequenceList());
	Com_sprintf(pm->face, sizeof(pm->face), "%s", d->GetFacePrefix());
	d->GetTeam(pm->team);
	d->GetSoundDir(pm->sounddir);
	pm->female = !Q_stricmp(pm->base, "fem_play");

	PM_Touch(va("ghoul/pmodels/%s.gpm", name));
	PM_Touch(va("ghoul/pmodels/portraits/%s.m32", name));
	if (pm->team[0]) {
		PM_Touch(va("ghoul/pmodels/teamicons/%s.m32", pm->team));
		PM_Touch(va("pics/menus/teamicons/%s.m32", pm->team));
	}
	PM_Touch(va("menus/players/%s.rmf", name));
	PM_PrecacheVoices(pm->sounddir);
	// Each model in list order: its record, then its bolt-on records in reverse file order, then the body precache
	// temporary (SPEC-780 16, AMEND-005 G18.25 rule 1). Observed record order (captures suite1/rec jpndm2,
	// OPEN_QUESTIONS G18 36): dekker's record 20, G_GUTS_LRG 21 (the first body precache), gimp 22, shadow 23,
	// then shadow's ACC_NIGHTVISION2 24 and ACC_BACKPACK_LRG 25 (.gpm order: lrgbackpackblk, nightvision).
	PM_BuildRecord(pm);
	PlayerSkinEntry last;
	int ns = d->NumSkins();
	const char *lastskin = ns > 0 && d->GetSkinEntry(ns, &last) ? last.skin : NULL;
	for (int i = d->NumBoltons(); i >= 1; i--) {
		PlayerBoltonEntry be;
		if (d->GetBoltonEntry(i, &be))
			PM_Bolton(be.file, lastskin);
	}
	// The infected reuse meso_player. Another temporary body would roll a
	// head cap in G3Gore and shift the first AI decisions of the wave.
	if (!skinOnly)
		PM_PrecacheBody(pm);
	if (pmodel_default < 0)
		pmodel_default = npmodels;
	npmodels++;
}

// the skins a player model needs on its record (SPEC-780 16)
static void PM_RegisterSkins(GGModel *rec, PModel *pm)
{
	IGhoulPlayerModel *d = pm->desc;
	int ns = d->NumSkins();
	for (int k = 1; k <= ns; k++) {
		PlayerSkinEntry se;
		if (d->GetSkinEntry(k, &se))
			GG_RegisterSkin(rec, se.material, se.skin);
	}
	// gore-zone skins on material `gz`, cap skins on material `c` (the materials the gore code uses, SPEC-721)
	static const char *const gz[] = {"gz_sing1", "gz_sing2", "gz_sing3", "gz_sing_k", "gz_multi1", "gz_multi2",
		"gz_multi3", "gz_multi_k", "gz_mass1", "gz_mass2", "gz_mass3", "gz_mass_k", NULL};
	for (int i = 0; gz[i]; i++)
		GG_RegisterSkin(rec, "gz", gz[i]);
	GG_RegisterSkin(rec, "c", "c_blood");
	GG_RegisterSkin(rec, "c", "c_black");
	// face skins: prefix + expression suffix; with the default mskins_expression_limit the original registers
	// n, b, d and p (capture orig_walk)
	if (pm->face[0]) {
		static const char *const fs[] = {"n", "b", "d", "p", NULL};
		for (int i = 0; fs[i]; i++)
			GG_RegisterSkin(rec, "f", va("%s%s", pm->face, fs[i]));
	}
	GG_RegisterSkin(rec, "b", "b_dm_armor");
}

// Records: one per model, registered without the all-skins option (the original registers only the skins the
// player models use: capture orig_walk has no unused character skins and faces with 4 suffixes) and prepared at
// once (preparing a record later than right after its registration breaks the Ghoul signon of this engine: the
// client then receives empty ghoul-string batches forever). Models with the same skins still get records of their
// own: the original has 56 player-model records for the 56 models of everybody.gpl, ghost (F_SIBTROOP) and iceman
// (F_SIBTROOP2) separately (captures suite1/rec jpndm2).
static void PM_BuildRecord(PModel *pm)
{
	GGModel *rec = GG_FindModel(pm->dir, pm->list, false, pm->name, pm->base);
	if (!rec)
		return;
	if (!GG_Prepared(rec)) {
		PM_RegisterSkins(rec, pm);
		GG_Prepare(rec);
	}
	pm->rec = rec;
}

// AMEND-005 G18.25 rule 1: a temporary entity gets a body of the model (precaching the body's resources) and is
// freed again. Records <= maxclients + 8 are not released by a free (SPEC-760 B2), so the first eight stay in use
// (`noclass`, never linked) and later serve as the corpse records (SPEC-780 10). A human body precache sets
// material-flag position 10 (AMEND-005 G18.27). The temporary carries the model's Ghoul instance so that the body
// precache also registers the `sound` notes of the model's sequences (SPEC-722 Precache "then the model events";
// the original registers e.g. `weapons/sniper/cock.wav`, `reload.wav` on every DM map — notes of the rifle
// sequences of meso_player).
static void PM_PrecacheBody(PModel *pm)
{
	edict_t *e = G_Spawn();
	GGInst *oi = pm->rec ? GG_NewInst(pm->rec, e) : NULL;
	if (oi)
		e->ghoulInst = GG_EngineInst(oi);
	Body_CreateForPlayer(e, pm->base);
	Body_Destroy(e);
	G_FreeEdict(e); // removes the instance; records <= maxclients + 8 stay in use
	G_SetMaterialFlag(10, 'y');
}

static bool PM_ReadList(const char *file, bool required)
{
	void *buf = NULL;
	int len = gix.FS_LoadFile(va("%s.gpl", file), &buf, 0);
	if (len <= 0 || !buf) {
		if (required)
			gi.error("Could not open %s.gpl", file);
		return false;
	}
	char *text = (char *)gi.TagMalloc(len + 1, TAG_LEVEL);
	memcpy(text, buf, len);
	text[len] = 0;
	gix.FS_FreeFile(buf);
	char *p = text;
	for (;;) {
		const char *tok = COM_Parse(&p);
		if (!p || !tok[0])
			break;
		PM_LoadModel(tok);
	}
	gi.TagFree(text);
	return true;
}

static void PM_SkinRefresh(edict_t *player)
{
	if (player && player->client && player->client->inv)
		PModel_ArmourChanged(player, player->client->inv->Armor() > 0);
}

// SPEC-780 16: level start in deathmatch
void PModel_LevelStart(void)
{
	g3hooks.playerSkinRefresh = PM_SkinRefresh; // G3: armour changed between none and some (SPEC-720 13)
	PM_FreeDescs();
	if (!deathmatch->value)
		return;
	cvar_t *list = gi.cvar("sv_pmodlistfile", "ghoul/pmodels/everybody", 0);
	cvar_t *alt = gi.cvar("sv_altpmodlistfile", "custom", 0);
	if (!list->string || !list->string[0])
		gi.error("No pmodel file specified!");
	PM_ReadList(list->string, true);
	if (alt->string && alt->string[0])
		PM_ReadList(alt->string, false);
	if (pmodel_default < 0)
		PM_LoadModel("mullins");
	// Keep the optional records out of userinfo resolution. Prepare them before
	// Ghoul signon, or use the normal roster for the entire map on a partial pack.
	publicModels = npmodels;
	if (GM_Mode() != GM_SURVIVAL || !gi.cvar("om_survival_common_skins", "0", 0)->value ||
	    !gi.cvar("om_survival_common_infected", "0", 0)->value || !gix.FS_FileExists ||
	    npmodels + infectedSkins > MAX_PMODELS)
		return;
	for (int k = 1; k <= infectedSkins; ++k) {
		if (!gix.FS_FileExists(va("ghoul/pmodels/omzi%d.gpm", k)))
			return;
		for (const char *suffix : {"a", "b", "h", "f_n", "f_b", "f_p", "f_d"})
			if (!gix.FS_FileExists(va("ghoul/custom/omzi%d%s.tga", k, suffix)))
				return;
	}
	for (int k = 1; k <= infectedSkins; ++k) {
		char name[16];
		Com_sprintf(name, sizeof(name), "omzi%d", k);
		PM_LoadModel(name, true);
	}
}

void PModel_Shutdown(void) { PM_FreeDescs(); }

static int PM_Find(const char *name)
{
	for (int i = 0; i < publicModels; i++)
		if (!Q_stricmp(pmodels[i].name, name))
			return i;
	return -1;
}

// SPEC-780 1, 5, 16: the model a requested `skin` stands for. Usable when it names a model of the level's list
// (case-insensitive; `model` = the requested text as given), else the default model (`model` = its list name).
// `team` = the team the model declares, or its list name when it declares `Noteam`.
// Measured (captures ui_orig2..6, original module): `skin` Slick → model field `Slick`, team `slick`; an unknown or
// empty `skin` → the first model of the list (`dekker`, team `The Order`).
bool PModel_Resolve(const char *skin, char *model, int mlen, char *team, int tlen)
{
	int i = skin && skin[0] ? PM_Find(skin) : -1;
	bool ok = i >= 0;
	if (!ok)
		i = pmodel_default;
	if (i < 0) { // no model list (outside deathmatch or nothing loadable)
		Com_sprintf(model, mlen, "mullins");
		Com_sprintf(team, tlen, "mullins");
		return skin && !Q_stricmp(skin, "mullins");
	}
	PModel *pm = &pmodels[i];
	Com_sprintf(model, mlen, "%s", ok ? skin : pm->name);
	Com_sprintf(team, tlen, "%s", pm->team[0] && Q_stricmp(pm->team, "Noteam") ? pm->team : pm->name);
	return ok;
}

static void PM_AttachBoltons(GGInst *oi, PModel *pm)
{
	IGhoulObject *obj = GG_Object(pm->rec);
	int nb = pm->desc->NumBoltons();
	for (int i = 1; i <= nb; i++) {
		PlayerBoltonEntry be;
		if (!pm->desc->GetBoltonEntry(i, &be))
			continue;
		PBolton *b = PM_Bolton(be.file);
		if (!b || !b->rec)
			continue;
		GhoulID pb = obj->FindPart(be.bolt);
		GhoulID cb = GG_Object(b->rec) ? GG_Object(b->rec)->FindPart(be.boltonBolt) : 0;
		if (pb && cb)
			GG_AddBolt(oi, pb, b->rec, cb, b->skin[0] ? b->skin : NULL, be.scale);
	}
}

/* pitch 0 is the verified -90 yaw (chest on the entity yaw). The aim pose points the gun along
   model -Y, about 20 degrees up. Positive pitch mixes that -Y toward -Z, which drops the barrel.
   The extra yaw is a trim on that -90: a run cycle swings the gun off the facing, and the shot
   then leaves the muzzle going sideways to the barrel. Positive yaw turns the barrel to the left. */
static float pm_gunpitch[64];
static float pm_gunyaw[64];

static int PMSlot(const edict_t *ent)
{
	int n = (int)(ent - g_edicts);
	if (n < 0 || n >= 64)
		return 0;
	return n;
}

static void PM_Root(edict_t *ent, float lift, float pitch, float yaw)
{
	if (!ent->ghoulInst)
		return;
	float c = cosf(pitch), s = sinf(pitch);
	float yc = cosf(yaw), ys = sinf(yaw);
	Matrix4 m;
	memset(&m, 0, sizeof(m));
	/* row vectors: the -90 (model -Y to entity forward) then a yaw about entity up */
	m.m[0][0] = -ys;
	m.m[0][1] = yc;
	m.m[1][0] = -c * yc;
	m.m[1][1] = -c * ys;
	m.m[1][2] = s;
	m.m[2][0] = -s * yc;
	m.m[2][1] = -s * ys;
	m.m[2][2] = c;
	m.m[3][3] = 1;
	m.m[3][2] = lift;
	ent->ghoulInst->SetTransform(&m);
}

/* enemies move their origin onto the quake_ground bolt. A player's origin belongs to movement, so the
   mesh is lifted until that bolt sits on the bottom of the collision box. */
static void PM_PlantFeet(edict_t *ent)
{
	if (!ent->ghoulInst)
		return;
	int slot = PMSlot(ent);
	float pitch = pm_gunpitch[slot];
	float yaw = pm_gunyaw[slot];
	if (ent->ghoulInst->GetAttachBolt()) {
		PM_Root(ent, ent->mins[2], pitch, yaw);
		return;
	}
	PM_Root(ent, 0, pitch, yaw);
	vec3_t g;
	float floorz = ent->s.origin[2] + ent->mins[2];
	if (!GhoulBoltPos(ent, "quake_ground", g))
		return;
	PM_Root(ent, floorz - g[2], pitch, yaw);
}

/* the standing lift stays on the instance after death, and the knockdown is authored at the
   standing origin, so the mesh hung in the air. Drop that lift until the lowest heel bolt
   meets the floor. A bolt still on the entity origin is not in this sequence. */
static void PM_SeatDead(edict_t *ent)
{
	if (!ent->ghoulInst)
		return;
	/* A wave clear can hand the live instance to bodyque without PModel_Died.
	 * Release its ground pivot before seating the fall by the lowest bolt. */
	GhoulID pivot = ent->ghoulInst->GetAttachBolt();
	if (pivot && pivot == ent->ghoulInst->GetGhoulObject()->FindPart("quake_ground"))
		ent->ghoulInst->SetAttachBolt(0);
	PM_Root(ent, 0, 0, 0);
	static const char *bolts[] = {"sbolt_heel_r", "sbolt_heel_l", "quake_ground"};
	float lowest = 1.0e9f;
	int n = 0;
	for (int i = 0; i < 3; i++) {
		vec3_t b, d;
		if (!GhoulBoltPos(ent, bolts[i], b))
			continue;
		VectorSubtract(b, ent->s.origin, d);
		if (VectorLength(d) < 2.0f)
			continue;
		n++;
		if (b[2] < lowest)
			lowest = b[2];
	}
	if (!n)
		return;
	vec3_t start, end;
	VectorCopy(ent->s.origin, start);
	start[2] = lowest + 16.0f;
	VectorCopy(start, end);
	end[2] = lowest - 96.0f;
	trace_t tr = gi.trace(start, vec3_origin, vec3_origin, end, ent, MASK_SOLID);
	float target = (tr.startsolid || tr.fraction >= 1.0f) ? ent->s.origin[2] + ent->mins[2] : tr.endpos[2];
	PM_Root(ent, target - lowest, 0, 0);
}

void PModel_SeatDead(edict_t *ent)
{
	PM_SeatDead(ent);
}

/* drop or raise the mesh until the hand-to-flash line matches the view pitch. Yaw stays the -90.
   Only a bot who has a target leans. Roaming upright: the same lean on a walk looked hunched, and a
   human's body is not tilted. */
static void PM_MatchBarrel(edict_t *ent)
{
	gclient_t *c = ent->client;
	if (!c || !ent->ghoulInst || ent->health <= 0)
		return;
	int slot = PMSlot(ent);
	if (!Bot_IsBot(ent) || !Bot_Fighting(ent)) {
		if (pm_gunpitch[slot] != 0 || pm_gunyaw[slot] != 0) {
			pm_gunpitch[slot] = 0;
			pm_gunyaw[slot] = 0;
			PM_PlantFeet(ent);
		}
		return;
	}
	vec3_t hand, flash;
	if (!GhoulBoltPos(ent, "wbolt_hand_r", hand))
		return;
	int found = 0;
	int nc = ent->ghoulInst->NumChildren();
	for (int i = 0; i < nc && !found; i++) {
		ghoul::GhoulID bid = 0;
		ghoul::IGhoulInst *ch = ent->ghoulInst->GetChild(i, &bid);
		if (ch && GhoulInstBoltPos(ch, ent->s.origin, ent->s.angles, "flash", flash))
			found = 1;
	}
	if (!found)
		return;
	vec3_t barrel, fwd;
	VectorSubtract(flash, hand, barrel);
	float horiz = sqrtf(barrel[0] * barrel[0] + barrel[1] * barrel[1]);
	if (horiz < 1.0f)
		return;
	AngleVectors(c->v_angle, fwd, NULL, NULL);
	float fh = sqrtf(fwd[0] * fwd[0] + fwd[1] * fwd[1]);
	float delta = atan2f(fwd[2], fh > 0.01f ? fh : 0.01f) - atan2f(barrel[2], horiz);
	float yerr = c->v_angle[YAW] - vectoyaw(barrel);
	while (yerr > 180.0f)
		yerr -= 360.0f;
	while (yerr < -180.0f)
		yerr += 360.0f;
	if (fabsf(delta) < 0.02f && fabsf(yerr) < 1.0f)
		return;
	pm_gunpitch[slot] -= delta;
	/* 0.8 rad is about 46 degrees. A player standing over him needs closer to 70, and the
	   barrel stopped on the cap while the shot went up. */
	if (pm_gunpitch[slot] > 1.35f)
		pm_gunpitch[slot] = 1.35f;
	if (pm_gunpitch[slot] < -1.35f)
		pm_gunpitch[slot] = -1.35f;
	/* a run cycle swings the muzzle off the facing. Pull it back, but not so far that a
	   pose with the gun on the hip spins the whole chest around. */
	pm_gunyaw[slot] += yerr * (float)M_PI / 180.0f;
	/* the strafe aim leaves the barrel about 80 degrees off. 0.6 rad could not pull it
	   back, so the shot left the muzzle going sideways. */
	if (pm_gunyaw[slot] > 1.5f)
		pm_gunyaw[slot] = 1.5f;
	if (pm_gunyaw[slot] < -1.5f)
		pm_gunyaw[slot] = -1.5f;
	PM_PlantFeet(ent);
}

// SPEC-780 16: set up a player's model (userinfo change, spawn); deathmatch only
void PModel_Setup(edict_t *ent)
{
	gclient_t *c = ent->client;
	if (!deathmatch->value || !c)
		return;
	gi.soundindex("impact/player/hit1.wav");
	gi.soundindex("impact/player/hit2.wav");
	gi.soundindex("impact/player/hit3.wav");
	gi.soundindex("impact/player/hit4.wav");
	gi.soundindex("impact/player/armor.wav");

	GhoulRemove(ent);
	Body_Destroy(ent);
	int i = PM_Find(c->modelname);
	if (i < 0)
		i = pmodel_default;
	if (i < 0)
		gi.error("No default player model.");
	PModel *pm = &pmodels[i];
	PModel *original = pm;
	if (npmodels - publicModels == infectedSkins) {
		Bot *bot = BotFor(ent);
		if (bot && bot->survival_zombie && bot->common_infected &&
		    !gi.cvar("om_survival_test_skin", "", 0)->string[0]) {
			// Slot-stable across armour rebuilds. Do not consume the AI random stream.
			pm = &pmodels[publicModels + (game.maxclients - bot->clientnum) % infectedSkins];
		}
	}
	GGInst *oi = pm->rec ? GG_NewInst(pm->rec, ent) : NULL;
	if (!oi && pm != original) {
		pm = original;
		oi = pm->rec ? GG_NewInst(pm->rec, ent) : NULL;
	}
	if (!oi && i != pmodel_default && pmodel_default >= 0) {
		pm = &pmodels[pmodel_default];
		oi = pm->rec ? GG_NewInst(pm->rec, ent) : NULL;
	}
	if (!oi)
		gi.error("Couldn't set up default player model.");
	c->pmodel = (int)(pm - pmodels);
	c->female = pm->female;
	IGhoulInst *inst = GG_EngineInst(oi);
	ent->ghoulInst = inst;
	ent->s.renderfx |= RF_GHOUL;
	pm_gunpitch[PMSlot(ent)] = 0;
	pm_gunyaw[PMSlot(ent)] = 0;
	PM_Root(ent, 0, 0, 0);

	// skins (material, skin [, part]) and part switches of the .gpm
	int ns = pm->desc->NumSkins();
	for (int k = 1; k <= ns; k++) {
		PlayerSkinEntry se;
		if (pm->desc->GetSkinEntry(k, &se))
			GG_SetSkinInst(inst, pm->dir, pm->base, se.material, se.skin);
	}
	int np = pm->desc->NumPartSwitches();
	for (int k = 1; k <= np; k++) {
		PlayerPartEntry pe;
		if (!pm->desc->GetPartEntry(k, &pe))
			continue;
		if (pe.shown)
			GG_ShowPartInst(inst, pe.part);
		else
			GG_HidePartInst(inst, pe.part);
	}
	PM_AttachBoltons(oi, pm);
	// armour: material `b` gets skin `b_dm_armor` (the armoured chest/hip part names are not specified:
	// OPEN_QUESTIONS G18 26)
	c->armor_shown = c->inv && c->inv->Armor() > 0;
	if (c->armor_shown)
		GG_SetSkinInst(inst, pm->dir, pm->base, "b", "b_dm_armor");

	G3Body *body = Body_CreateForPlayer(ent, pm->base);
	if (body) {
		bool infected = c->pmodel >= publicModels;
		body->SetVoice(NULL, 1, 7, infected ? original->sounddir : pm->sounddir);
		// Preserve the original blink schedule (G3 shares the game RNG).
		body->SetFace(infected && !original->face[0] ? "" : pm->face);
		if (infected && gix.cvar_value("om_botdebug") >= 4)
			gi.dprintf("CI_SKIN ent %d model %s\n", G_EdictNum(ent), pm->name);
	}
	c->pm_anim[0] = 0;
	c->pm_crouched = (c->ps.pmove.pm_flags & PMF_DUCKED) != 0;
	c->pm_posture_until = 0;
	c->pm_lean = 0;
	c->pm_lean_out = false;
	c->pm_handweapon = -1;
	c->pm_flagteam = 0;
	c->pm_flagbolt = NULL;
	c->pm_flagseq[0] = 0;
	PModel_Animate(ent);
	PM_PlantFeet(ent);
}

// armour went from none to some or back (SPEC-780 16, SPEC-781): rebuild the model
void PModel_ArmourChanged(edict_t *ent, bool armoured)
{
	gclient_t *c = ent->client;
	if (!c || c->armor_shown == armoured)
		return;
	// rebuilt at the end of the frame: this can be called from inside the damage code, which still uses the
	// body that a rebuild destroys
	if (deathmatch->value && ent->ghoulInst)
		c->pm_rebuild = true;
}

// SPEC-780 7: on death in deathmatch the weapon models in both hands are taken off the body
void PModel_Died(edict_t *ent)
{
	if (ent->spawnflags & SF_SURVIVAL_ZOMBIE)
		ent->s.skinnum &= 255;
	G3Body *b = Body_Of(ent);
	if (b) {
		b->ClearHand(0);
		b->ClearHand(1);
	}
	if (ent->client)
		ent->client->pm_handweapon = -1;
}

static const char *PM_WaveAnim(int w)
{
	switch (w) {
	case 2: return "std_hsignalstop_n_a_a";
	case 3: return "std_htaunt_n_a_a";
	case 4: return "std_itouchnuts_n_a_n";
	default: return "std_hsignalgo_n_a_a";
	}
}

// AMEND-005 G18.26: weapon class of the player-model locomotion lists (SPEC-722 attack types): P pistols (and no
// weapon: `meso_player` lacks the unarmed lists), MP machine pistol, M assault rifle / machine gun / flame gun,
// R sniper rifle, S slug thrower / shotgun / microwave gun, L rocket launcher, K knife
enum { WC_P, WC_MP, WC_K, WC_R, WC_M, WC_S, WC_L };

static int PM_WeaponClass(int w)
{
	switch (w) {
	case WP_KNIFE: return WC_K;
	case WP_MPISTOL: return WC_MP;
	case WP_ASSAULT: case WP_MACHINEGUN: case WP_FLAMEGUN: return WC_M;
	case WP_SNIPER: return WC_R;
	case WP_SLUGGER: case WP_SHOTGUN: case WP_MPG: return WC_S;
	case WP_ROCKET: return WC_L;
	default: return WC_P;
	}
}

// the first available entries of `meso_player` per situation and class (AMEND-005 G18.26 table; columns P/MP, K,
// R, M/S, L). Strafe entries hold `%s` for `lt`/`rt`.
enum { LS_WALK_FWD, LS_WALK_BACK, LS_WALK_STRAFE, LS_RUN_FWD, LS_RUN_BACK, LS_RUN_STRAFE, LS_CCH_STILL, LS_CCH_MOVE,
	LS_GO_DOWN, LS_STAND_UP, LS_COUNT };
static const char *const pm_loco[LS_COUNT][5] = {
	{"std_waim_fwd_p_2", "std_waim_fwd_p_2", "std_waim_fwd_r_2", "std_waim_fwd_ms_2", "std_waim_fwd_l_2"},
	{"std_wbackaim_n_p_2", "std_wbackaim_n_p_2", "std_wbackaim_n_r_2", "std_wbackaim_n_ms_2", "std_wbackaim_n_l_2"},
	{"std_waimstraf_%s_p_2", "std_waimstraf_%s_p_2", "std_waimstraf_%s_r_2", "std_waimstraf_%s_ms_2",
	 "std_waimstraf_%s_l_2"},
	{"std_raim_n_p_2", "std_raim_n_p_n", "std_raim_n_mrs_2", "std_raim_n_mrs_2", "std_raim_n_l_2"},
	{"std_rbackaim_n_p_2", "std_waim_fwd_p_2", "std_rbackaim_n_mrs_2", "std_rbackaim_n_mrs_2", "std_rbackaim_n_l_2"},
	{"std_raimstraf_%s_p_cbn", "std_raimstraf_%s_p_cbn", "std_raimstraf_%s_mrs_2", "std_raimstraf_%s_mrs_2",
	 "std_raimstraf_%s_l_2"},
	{"cch_a_fwd_p_2", "cch_a_fwd_p_2", "cch_a_fwd_r_2", "cch_a_fwd_ms_2", "cch_a_fwd_l_2"},
	{"cch_raim_fwd_p_2", "cch_r_n_pk_n", "cch_raim_fwd_mrs_2", "cch_raim_fwd_mrs_2", "cch_raim_n_l_2"},
	{"std_xcrouch_dwn_pk_a", "std_xcrouch_dwn_pk_a", "std_xcrouch_dwn_mrs_2", "std_xcrouch_dwn_mrs_2",
	 "std_xcrouch_dwn_l_2"},
	{"cch_xcrouch_up_pk_a", "cch_xcrouch_up_pk_a", "cch_xcrouch_up_mrs_2", "cch_xcrouch_up_mrs_2",
	 "cch_xcrouch_up_l_2"},
};

static const char *PM_LocoName(int situation, int wclass, const char *side, char *buf, int len)
{
	static const int col[] = {0, 0, 1, 2, 3, 3, 4}; // WC_P, WC_MP, WC_K, WC_R, WC_M, WC_S, WC_L
	Com_sprintf(buf, len, pm_loco[situation][col[wclass]], side);
	return buf;
}

static int PM_CommonSprint(edict_t *ent)
{
	if (!(ent->spawnflags & SF_SURVIVAL_ZOMBIE))
		return 0;
	static cvar_t *sprint = gi.cvar("om_survival_common_sprint", "0", 0);
	Bot *b = sprint->value ? BotFor(ent) : NULL;
	return b && b->common_infected ? (int)sprint->value : 0;
}

static int PM_FeralGait(edict_t *ent)
{
	if (PM_CommonSprint(ent) < 2 || ent->health <= 0 || ent->deadflag)
		return 0;
	static cvar_t *feral = gi.cvar("om_survival_common_feral", "0", 0);
	return feral->value ? 1 + BotFor(ent)->survival_gait : 0;
}

static bool PM_VariantStride(edict_t *ent, const char *clip)
{
	return PM_FeralGait(ent) && (!strcmp(clip, "std_raim_n_mrs_2") || !strcmp(clip, "cch_raim_fwd_mrs_2"));
}

static bool PM_UprightCommon(edict_t *ent)
{
	static cvar_t *upright = gi.cvar("om_survival_common_upright", "0", 0);
	return upright->value && !(ent->client->ps.pmove.pm_flags & PMF_DUCKED) && PM_FeralGait(ent);
}

static bool PM_WoundedPose(edict_t *ent)
{
	static cvar_t *pose = gi.cvar("om_survival_common_wounded_pose", "0", 0);
	return pose->value && PM_FeralGait(ent);
}

// Locomotion on the ground (AMEND-005 G18.26): facing = entity yaw, movement = horizontal velocity; running while the
// run button counts (held, not exhausted); c = facing . movement: forwards c >= 0.8, backwards c <= -0.8, else
// strafing, `lt` when moving right (right . movement >= 0), `rt` otherwise; crouched: still / moving lists. Standing
// still is §16's idle `std_ialert_n_p_n` (one result of SPEC-722's standing choice).
static const char *PM_Locomotion(edict_t *ent, char *buf, int len)
{
	gclient_t *c = ent->client;
	vec3_t hv = {ent->velocity[0], ent->velocity[1], 0};
	float speed = VectorNormalize(hv);
	bool crouched = (c->ps.pmove.pm_flags & PMF_DUCKED) != 0;
	int wc = PM_WeaponClass(c->inv ? InvCurWeapon(c->inv) : 0);
	if ((!crouched || PM_FeralGait(ent)) && ent->g3body && PM_CommonSprint(ent)) {
		Bot *b = BotFor(ent);
		bool wounded = level.time < b->survival_limp_until;
		if (!wounded || PM_WoundedPose(ent)) {
			// After the hit reaction use the low-arm walk/rest while slowed.
			// The legacy run and shuffle both bypass the infected arm pose.
			static cvar_t *slouch = gi.cvar("om_survival_common_slouch", "0", 0);
			if (!crouched && (wounded || (slouch->value && ent->groundentity && b->common_state == CI_IDLE &&
			                             PM_FeralGait(ent) && (speed == 0 || b->common_wander_until > 0)))) {
				const char *pose = speed ? "std_wnormal_n_pk_a" : "std_istand_n_a_n";
				if (ent->g3body->HasAnim(Anim_Human(pose)))
					return pose;
				pose = speed ? "std_waim_fwd_p_2" : "std_a_dwn_p_2";
				if (ent->g3body->HasAnim(Anim_Human(pose)))
					return pose;
			}
			// A gait is a style, not a duck command. Keep the per-bot phase,
			// knee and shoulder variation on the full-height loop.
			if (PM_UprightCommon(ent)) {
				const char *pose = speed ? "std_raim_n_mrs_2" : "std_a_dwn_p_2";
				if (ent->g3body->HasAnim(Anim_Human(pose)))
					return pose;
			}
			/* trun is a one-shot. A crowd stop also selected ashuffle, a
			 * stationary aiming gesture carried into the next stride. */
			if (speed > 0) {
				int gait = PM_FeralGait(ent);
				// The approach to base is CI_IDLE. Keep the runner's silhouette
				// there, but leave acceleration to PM_StrideSpeed on contact.
				static cvar_t *march = gi.cvar("om_survival_common_march_gaits", "0", 0);
				if (!crouched && gait > 1 && (b->common_state == CI_CHASE || b->common_state == CI_ATTACK ||
				                            (march->value && b->common_state == CI_IDLE))) {
					const char *stride = gait == 2 ? "std_raim_n_mrs_2" : "cch_raim_fwd_mrs_2";
					if (ent->g3body->HasAnim(Anim_Human(stride)))
						return stride;
				}
				if (ent->g3body->HasAnim(Anim_Human("cch_r_n_pk_n")))
					return "cch_r_n_pk_n";
				if (ent->g3body->HasAnim(Anim_Human("std_r_n_pk_n")))
					return "std_r_n_pk_n";
				return PM_LocoName(LS_RUN_FWD, wc, "", buf, len);
			} else if (ent->g3body->HasAnim(Anim_Human("cch_a_fwd_p_2")))
				return "cch_a_fwd_p_2";
		}
	}
	if (speed == 0) {
		if (crouched)
			return PM_LocoName(LS_CCH_STILL, wc, "", buf, len);
		/* The standing aim holds a pistol straight up on dm/irqdm1, so a bot who has stopped
		   to shoot looks like he is aiming at the ceiling. The walk-forward aim points the
		   gun along the facing. A player who is not in a fight keeps the standing aim. */
		if (Bot_IsBot(ent) && Bot_Fighting(ent)) {
			/* a wave zombie fights shuffling, not aiming a pistol one-handed */
			if (ent->spawnflags & SF_SURVIVAL_ZOMBIE) {
				GGInst *oi = GG_ObjInstOfEntity(ent);
				if (oi) {
					GGModel *m = GG_InstModel(oi);
					if (GG_FindSequence(m, "std_wcarry1_n_n_n"))
						return "std_wcarry1_n_n_n";
					if (GG_FindSequence(m, "std_ashuffle_n_p_a"))
						return "std_ashuffle_n_p_a";
				}
			}
			return PM_LocoName(LS_WALK_FWD, wc, "", buf, len);
		}
		static const char *const aim[] = {"std_a_fwd_p_2", "std_a_fwd_p_2", "std_ialert_n_p_n", "std_a_fwd_r_2",
		                                  "std_a_fwd_ms_2", "std_a_fwd_ms_2", "std_a_fwd_l_2"};
		/* a wave zombie idles loose (commoves) or hunched, not in a pistol alert */
		if (ent->spawnflags & SF_SURVIVAL_ZOMBIE) {
			GGInst *oi = GG_ObjInstOfEntity(ent);
			if (oi) {
				GGModel *m = GG_InstModel(oi);
				if (GG_FindSequence(m, "std_i_n_a_a"))
					return "std_i_n_a_a";
				if (GG_FindSequence(m, "cch_a_fwd_p_2"))
					return "cch_a_fwd_p_2";
			}
		}
		return aim[wc];
	}
	if (crouched)
		return PM_LocoName(LS_CCH_MOVE, wc, "", buf, len);
	vec3_t f, r, flat = {0, ent->s.angles[YAW], 0};
	AngleVectors(flat, f, r, NULL);
	float cf = DotProduct(f, hv);
	/* a mostly forward or back run stays that cycle. A real side step plays the strafe
	   cycle: forcing the forward run made the legs run while he slid. */
	if (Bot_IsBot(ent) && (cf > 0.5f || cf < -0.5f))
		cf = cf > 0 ? 1.0f : -1.0f;
	bool run = (c->buttons & BUTTON_RUN) && !(c->ps.pmove.pm_flags & PMF_EXHAUSTED);
	const char *side = DotProduct(r, hv) >= 0 ? "lt" : "rt";
	int sit = cf >= 0.8f ? (run ? LS_RUN_FWD : LS_WALK_FWD)
	        : cf <= -0.8f ? (run ? LS_RUN_BACK : LS_WALK_BACK)
	                      : (run ? LS_RUN_STRAFE : LS_WALK_STRAFE);
	/* wave zombies: the stock lists aim a pistol one-handed — there are no
	 * unarmed run lists.  commoves.gsq carries plain sequences instead:
	 * a weaponless tactical run for the charge and a carry pose (both arms
	 * out front) for the shamble.  Fall back to the table when a model
	 * lacks them. */
	if (ent->spawnflags & SF_SURVIVAL_ZOMBIE) {
		const char *z = NULL, *z2 = NULL;
		Bot *zb = BotFor(ent);
		int gait = zb ? zb->survival_gait : 0;
		if (sit == LS_RUN_FWD || sit == LS_RUN_STRAFE || sit == LS_RUN_BACK) {
			z = "std_trun_n_a_n";
			z2 = "cch_r_n_pk_n";
		} else if (sit == LS_WALK_FWD || sit == LS_WALK_STRAFE || sit == LS_WALK_BACK) {
			/* a leg-shot zombie limps; else the walk by gait: the shuffle,
			 * a left-limp or a right-limp (some of the horde are lame) */
			if (zb && level.time < zb->survival_limp_until) {
				z = ((int)(ent - g_edicts) & 1) ? "std_plimp_lt_n_n" : "std_plimp_rt_n_n";
				z2 = "std_ashuffle_n_p_a";
			} else {
				switch (gait) {
				case 1: z = "std_plimp_lt_n_n"; z2 = "std_ashuffle_n_p_a"; break;
				case 2: z = "std_plimp_rt_n_n"; z2 = "std_ashuffle_n_p_a"; break;
				default: z = "std_ashuffle_n_p_a"; break;
				}
			}
		}
		if (z) {
			/* check the G3 body — it is what actually plays the anim (the
			 * ghoul model and the body do not always agree per skin) */
			G3Body *bd = ent->g3body;
			const G3Anim *ga = bd ? Anim_Human(z) : NULL;
			if ((!ga || !bd->HasAnim(ga)) && z2) {
				ga = bd ? Anim_Human(z2) : NULL;
				z = (ga && bd->HasAnim(ga)) ? z2 : NULL;
			}
			if (z) {
				Com_sprintf(buf, len, "%s", z);
				return buf;
			}
		}
	}
	return PM_LocoName(sit, wc, side, buf, len);
}

// SPEC-780 16: a carried CTF flag is `items/ctf_flag` on `abolt_hip_r` (skin by team), `flag_run` while running
// forward, else `flag_hold_idle`. The flag's own bolt is taken as `to_abolt_hip_r` (the bolt naming of SPEC-121).
static void PM_FlagBolt(edict_t *ent, GGInst *oi)
{
	gclient_t *c = ent->client;
	int ft = ent->health > 0 ? GM_CarriedFlag(ent) : 0;
	IGhoulObject *obj = GG_Object(GG_InstModel(oi));
	if (!obj)
		return;
	GhoulID hip = obj->FindPart("abolt_hip_r");
	GGModel *fm = GG_FindModel("items/ctf_flag", "flag_hold_idle", true, NULL, NULL, ft == 0);
	if (ft != c->pm_flagteam) {
		if (hip && c->pm_flagbolt)
			GG_RemoveBoltsOn(oi, hip);
		c->pm_flagbolt = NULL;
		c->pm_flagseq[0] = 0;
		c->pm_flagteam = ft;
		if (ft && hip && fm) {
			GhoulID cb = GG_Object(fm)->FindPart("to_abolt_hip_r");
			if (cb)
				c->pm_flagbolt = GG_AddBolt(oi, hip, fm, cb, ft == 1 ? "ctf_flag_blue" : "ctf_flag_red");
		}
	}
	if (!c->pm_flagbolt || !fm)
		return;
	vec3_t f, r, u, flat = {0, c->v_angle[YAW], 0};
	AngleVectors(flat, f, r, u);
	vec3_t hv = {ent->velocity[0], ent->velocity[1], 0};
	const char *seq = (VectorLength(hv) > 150 && DotProduct(f, hv) > 0) ? "flag_run" : "flag_hold_idle";
	if (strcmp(seq, c->pm_flagseq)) {
		GhoulID id = GG_FindSequence(fm, seq);
		if (id)
			GG_PlayBolt(c->pm_flagbolt, id, level.time);
		Com_sprintf(c->pm_flagseq, sizeof(c->pm_flagseq), "%s", seq);
	}
}

// SPEC-780 16: a grenade, C4, flash-pack or claymore use while standing plays the throw
void PModel_ThrowUsed(edict_t *ent)
{
	if (deathmatch->value && ent && ent->client && !(ent->client->ps.pmove.pm_flags & PMF_DUCKED))
		ent->client->throw_pending = true;
}

// on a ladder: the Quake II test (SPEC-760 keeps Quake II player movement): a ladder brush 1 unit in front of the
// player in the horizontal view direction
static bool PM_OnLadder(edict_t *ent)
{
	vec3_t f, flat = {0, ent->client->v_angle[YAW], 0}, spot;
	AngleVectors(flat, f, NULL, NULL);
	VectorMA(ent->s.origin, 1, f, spot);
	trace_t tr = gi.trace(ent->s.origin, ent->mins, ent->maxs, spot, ent, MASK_PLAYERSOLID);
	return tr.fraction < 1 && (tr.contents & CONTENTS_LADDER);
}

/* A climber can lose vertical speed against the next pair of boots.
 * Keep the current cycle only while still pushing up on the ladder. */
static bool PM_KeepLadderAscent(edict_t *ent)
{
	if (!(ent->spawnflags & SF_SURVIVAL_ZOMBIE) || strcmp(ent->client->pm_anim, "std_xladder_up_a_a"))
		return false;
	static cvar_t *hold = gi.cvar("om_survival_common_ladder_hold", "0", 0);
	Bot *b = hold->value ? BotFor(ent) : NULL;
	return b && b->common_infected && b->common_ladder && b->view_pitch < -15 && b->fwd > 0;
}

// SPEC-780 16: third-person animation (deathmatch)
// SPEC-780 §16: playback speed class from the speed factor — the player's movement scale (the value G9 also writes
// into the pmove block, SPEC-790 B3/B5/B11): q = 1 ÷ scale; index 12 for q > 1.875, 11 for q > 1.75, … 1 for
// q > 0.5, else 0 (duration multipliers 0.5 … 2.0, SPEC-011); a leg injury forces class 5. Reading of "speed factor"
// as the movement scale: black box `spd_orig` (jpndm2, forward speeds 25–200 units/s at scale 1) never changes the
// player instance's speed index (state field 2 stays at its base), so the factor is not the movement speed itself
// (OPEN_QUESTIONS G18 39).
static int PM_SpeedClass(edict_t *ent)
{
	G3Body *body = Body_Of(ent);
	if (body && (body->LimbInjury() & (LIMB_RLEG | LIMB_LLEG)))
		return 5;
	float scale = GM_MoveScale(ent);
	if (scale <= 0)
		return 12;
	float q = 1.0f / scale;
	for (int i = 12; i >= 1; i--)
		if (q > 0.5f + 0.125f * (i - 1) + 0.0001f)
			return i;
	return 0;
}

static void PM_AnimateChoose(edict_t *ent);

/* Play samples the speed at entry, while clients also receive it in
 * snapshots. Do not let the short stride clock leak into the next clip. */
static int PM_StrideSpeed(edict_t *ent, const char *clip)
{
	if (PM_CommonSprint(ent) < 2 || (strcmp(clip, "cch_r_n_pk_n") && !PM_VariantStride(ent, clip)) ||
	    ((ent->client->ps.pmove.pm_flags & PMF_DUCKED) && !PM_FeralGait(ent)))
		return -1;
	Bot *b = BotFor(ent);
	if (level.time < b->survival_limp_until)
		return -1;
	if (b->common_state != CI_CHASE && b->common_state != CI_ATTACK)
		return 4;
	// Only the bent loop trails pursuit speed. The duck fallback and
	// low runner share a different loop that skates backwards at index 0.
	static cvar_t *bent = gi.cvar("om_survival_common_bent_cadence", "0", 0);
	return bent->value && !strcmp(clip, "cch_raim_fwd_mrs_2") ? 0 : 1;
}

static void PM_EndStride(edict_t *ent)
{
	if (ent->ghoulInst && PM_CommonSprint(ent) >= 2 &&
	    (!strcmp(ent->client->pm_anim, "cch_r_n_pk_n") || PM_VariantStride(ent, ent->client->pm_anim)))
		ent->ghoulInst->SetSpeed(PM_SpeedClass(ent));
}

void PModel_Animate(edict_t *ent)
{
	if (ent->spawnflags & SF_SURVIVAL_ZOMBIE) {
		static cvar_t *gaze = gi.cvar("om_survival_common_gaze", "0", 0);
		int gait = PM_FeralGait(ent);
		ent->s.renderfx = (ent->s.renderfx & ~RF_SURVIVAL_GAIT) | (gait << 26);
		/* Ghoul players keep their slot in the low byte. Send the actual
		 * prey once on acquisition, not new head angles on every tick. */
		ent->s.skinnum &= 255;
		if (gait && gaze->value) {
			Bot *b = BotFor(ent);
			if ((b->common_state == CI_CHASE || b->common_state == CI_ATTACK || b->common_state == CI_STAGGER) &&
			    CommonTargetValid(ent, b->common_target))
				ent->s.skinnum |= G_EdictNum(b->common_target) << 8;
		}
	}
	PM_AnimateChoose(ent);
	// with a record chosen (also a hit reaction G3 forced with speed index 4, AMEND-006 G3.19) the playback speed is
	// set as for locomotion, at the end of the player's frame
	if (deathmatch->value && ent->client && ent->ghoulInst && ent->health > 0 && !ent->deadflag) {
		int k = PM_StrideSpeed(ent, ent->client->pm_anim);
		if (k < 0)
			k = PM_SpeedClass(ent);
		if (ent->ghoulInst->GetSpeed() != k)
			ent->ghoulInst->SetSpeed(k);
		PM_MatchBarrel(ent);
		/* A sequence change still samples the previous pose at blend start.
		 * Bind to the evaluated pose instead, including on the client between
		 * snapshots (SPEC-AMEND-005 I3.14). The hull stays in PMove. */
		static cvar_t *playerFeet = gi.cvar("om_player_feet", "1", 0);
		bool bind = playerFeet->value != 0;
		if (!bind && (ent->spawnflags & SF_SURVIVAL_ZOMBIE)) {
			static cvar_t *feet = gi.cvar("om_survival_common_feet", "0", 0);
			Bot *b = BotFor(ent);
			bind = feet->value && b && b->common_infected;
		}
		if (bind != (ent->ghoulInst->GetAttachBolt() != 0)) {
			GhoulID bolt = bind ? ent->ghoulInst->GetGhoulObject()->FindPart("quake_ground") : 0;
			ent->ghoulInst->SetAttachBolt(bolt);
			PM_PlantFeet(ent);
		}
		static cvar_t *feetDebug = gi.cvar("om_player_feet_debug", "0", 0);
		if (feetDebug->value || ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && gix.cvar_value("om_botdebug") >= 5)) {
			Matrix4 root;
			ent->ghoulInst->GetTransform(&root);
			vec3_t g = {}, l = {}, r = {};
			GhoulBoltPos(ent, "quake_ground", g);
			GhoulBoltPos(ent, "sbolt_heel_l", l);
			GhoulBoltPos(ent, "sbolt_heel_r", r);
			float floorz = ent->s.origin[2] + ent->mins[2];
			gi.dprintf("%s_FEET ent %d t %.2f anim %s ground %d floor %.2f lift %.2f bolt %.2f heels %.2f %.2f\n",
			           (ent->spawnflags & SF_SURVIVAL_ZOMBIE) ? "CI" : "PM", G_EdictNum(ent), level.time,
			           ent->client->pm_anim, !!ent->groundentity, floorz,
			           root.m[3][2], g[2] - floorz, l[2] - floorz, r[2] - floorz);
			if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && gix.cvar_value("om_botdebug") >= 6)
				gi.dprintf("CI_STRIDE ent %d t %.2f speed %d y %.2f left %.2f %.2f right %.2f %.2f\n",
				           G_EdictNum(ent), level.time, k, ent->s.origin[1], l[1], l[2] - floorz, r[1], r[2] - floorz);
			if (PM_FeralGait(ent) && k <= 1 && gix.cvar_value("om_botdebug") >= 6) {
				vec3_t head;
				if (GhoulBoltPos(ent, "abolt_head_t", head))
					gi.dprintf("CI_HEIGHT gait %d duck %d clip %s head %.2f\n", PM_FeralGait(ent),
					           !!(ent->client->ps.pmove.pm_flags & PMF_DUCKED), ent->client->pm_anim, head[2] - floorz);
			}
		}
	}
}

static bool PM_AltSwipe()
{
	static cvar_t *altSwipe = gi.cvar("om_survival_common_alt_swipe", "0", 0);
	return altSwipe->value != 0;
}

void PModel_CommonInfectedAttack(edict_t *ent, bool swipe)
{
	if (!ent || !ent->client || !ent->g3body || ent->health <= 0)
		return;
	PM_EndStride(ent);
	Bot *zb = BotFor(ent);
	static cvar_t *armWound = gi.cvar("om_survival_common_arm_wound", "0", 0);
	/* Select at windup only. G3 owns recovery; don't reset the series or
	 * restart a committed strike when a wound expires. */
	const G3Anim *attack = NULL;
	if (armWound->value && zb && zb->common_infected) {
		int arms = ent->g3body->LimbInjury() & (LIMB_LARM | LIMB_RARM);
		if (arms == LIMB_LARM || arms == LIMB_RARM) {
			const G3Anim *good = Anim_Human(arms == LIMB_RARM ? "std_tknife_n_k_a" : "std_mslash_n_kp_n");
			if (good && ent->g3body->HasAnim(good))
				attack = good;
		}
	}
	/* some of the horde maul wide (the shove) — gait 2; NO swipe anims at all */
	if (!attack && zb && zb->survival_gait == 2) {
		const G3Anim *shove = Anim_Human("std_epushover_n_pk_a");
		if (shove && ent->g3body->HasAnim(shove)) {
			ent->g3body->SetAnim(shove, true);
			Com_sprintf(ent->client->pm_anim, sizeof(ent->client->pm_anim), "%s", shove->name);
			ent->client->anim_priority = ANIM_ATTACK;
			ent->client->anim_until = level.time + GhoulSeqDuration(ent, shove->name, kPlayOnce);
			gi.dprintf("ZMAUL ent %d anim %s\n", G_EdictNum(ent), shove->name);
			return;
		}
		gi.dprintf("ZMAUL ent %d: shove missing on this body\n", G_EdictNum(ent));
	}
	/* no swipe anims ever (the owner: they read as arm-waving): the slash and
	 * the overarm claw only */
	if (!attack)
		attack = Anim_Human(swipe ? "std_tknife_n_k_a" : "std_mslash_n_kp_n");
	if (!attack || !ent->g3body->HasAnim(attack))
		attack = Anim_Human("std_mslash_n_kp_n");
	if (!attack || !ent->g3body->HasAnim(attack))
		return;
	ent->g3body->SetAnim(attack, true);
	Com_sprintf(ent->client->pm_anim, sizeof(ent->client->pm_anim), "%s", attack->name);
	ent->client->anim_priority = ANIM_ATTACK;
	ent->client->anim_until = level.time + GhoulSeqDuration(ent, attack->name, kPlayOnce);
	gi.dprintf("ZMAUL ent %d anim %s\n", G_EdictNum(ent), attack->name);
}

/* L4D climb: the ladder-up sequence held for the climb duration */
void PModel_SurvivalClimb(edict_t *ent, float secs)
{
	if (!ent || !ent->client || !ent->g3body || ent->health <= 0)
		return;
	const G3Anim *climb = Anim_Human("std_xladder_up_a_a");
	if (!climb || !ent->g3body->HasAnim(climb))
		return;
	PM_EndStride(ent);
	ent->g3body->SetAnim(climb, true);
	Com_sprintf(ent->client->pm_anim, sizeof(ent->client->pm_anim), "%s", climb->name);
	ent->client->anim_priority = ANIM_ATTACK;
	ent->client->anim_until = level.time + secs;
}

/* a calm zombie scans: a slow look to a random heading (no sequence needed) */
void PModel_SurvivalIdleBreak(edict_t *ent)
{
	(void)ent; /* the look is driven by the bot's view, not a model sequence */
}

/* A swing owns FINISH_CYCLE even after a miss. Do not carry it into
 * the next sprint. CI_CHASE also covers gaps between combinations;
 * keep the follow-through there, and never interrupt a wound or climb. */
static bool PM_ResumePursuit(edict_t *ent, const G3Body *body)
{
	static cvar_t *resume = gi.cvar("om_survival_common_resume_run", "0", 0);
	if (!resume->value || !body || !body->cur || ent->client->anim_priority != ANIM_ATTACK)
		return false;
	Bot *b = BotFor(ent);
	if (!b || !b->common_infected || b->common_state != CI_CHASE || b->common_front ||
	    !b->common_target || level.time < b->survival_climb_until)
		return false;
	const char *clip = body->cur->name;
	return !strcmp(clip, "std_mslash_n_kp_n") || !strcmp(clip, "std_tknife_n_k_a") ||
	       !strcmp(clip, "std_epushover_n_pk_a");
}

/* PMove has already cleared the low passage. The stationary posture
 * records otherwise own FINISH_CYCLE for part of the next sprint. */
static bool PM_RiseIntoRun(edict_t *ent, const G3Body *body)
{
	static cvar_t *rise = gi.cvar("om_survival_common_rise_run", "0", 0);
	if (!rise->value || !body || !body->cur || !(ent->client->buttons & BUTTON_RUN) ||
	    (ent->client->ps.pmove.pm_flags & PMF_EXHAUSTED))
		return false;
	const char *clip = body->cur->name;
	if (strcmp(clip, "std_xcrouch_dwn_pk_a") && strcmp(clip, "cch_xcrouch_up_pk_a") &&
	    !(ent->client->pm_crouched && body->cur->cls == ANIMCLS_MOVE))
		return false;
	Bot *b = BotFor(ent);
	return b && b->common_infected && b->common_state == CI_CHASE && level.time >= b->survival_climb_until;
}

/* PMove carries the climber over the lip after losing the brush. */
static const char *PM_CommonLadderExit(edict_t *ent, G3Body *body)
{
	if (!(ent->spawnflags & SF_SURVIVAL_ZOMBIE) || !body || !body->cur)
		return NULL;
	static cvar_t *exitPose = gi.cvar("om_survival_common_ladder_exit", "0", 0);
	Bot *b = exitPose->value ? BotFor(ent) : NULL;
	if (!b || !b->common_infected)
		return NULL;
	const char *clip = body->cur->name;
	if (!strcmp(clip, "std_jrun_fwd_a_a"))
		return clip;
	if (strcmp(clip, "std_xladder_up_a_a") && strcmp(clip, "std_xladder_dwn_a_a"))
		return NULL;
	/* A peer can push the climber just off the rungs below the exit.
	 * CommonFollow is still steering back onto the same ladder. */
	if (b->common_ladder && b->common_following_route && b->view_pitch < -15) {
		const float *lip = b->common_ladder < 0 ? b->common_hatch_exit : g_wps.wp[b->common_ladder + 2].origin;
		if (ent->s.origin[2] < lip[2] - 18)
			return ent->velocity[2] < -2 ? "std_xladder_dwn_a_a" : "std_xladder_up_a_a";
	}
	if (ent->velocity[2] <= 0 || strcmp(clip, "std_xladder_up_a_a"))
		return NULL;
	return body->HasAnim(Anim_Human("std_jrun_fwd_a_a")) ? "std_jrun_fwd_a_a" : NULL;
}

static void PM_AnimateChoose(edict_t *ent)
{
	gclient_t *c = ent->client;
	if (!deathmatch->value || !c || !ent->ghoulInst)
		return;
	if (c->pm_rebuild) {
		c->pm_rebuild = false;
		if (ent->health > 0) {
			PModel_Setup(ent);
			return;
		}
	}
	GGInst *oi = GG_ObjInstOfEntity(ent);
	if (!oi)
		return;
	G3Body *body = Body_Of(ent);

	/* A fresh locomotion selection would cancel the alert pause. Never
	 * hold a dead player or a listener already released by a peer. */
	if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && body && body->pauseKind == CI_ALERT_PAUSE) {
		Bot *b = BotFor(ent);
		if (b && b->common_state == CI_ALERT && ent->health > 0 && !ent->deadflag)
			return;
		body->Resume();
	}

	// the weapon model in the right hand follows the current weapon (SPEC-722 right-hand rule)
	if (ent->health > 0 && body && c->inv) {
		int w = InvCurWeapon(c->inv);
		if (w != c->pm_handweapon) {
			c->pm_handweapon = w;
			WeaponDesc *d = PlayerWeaponDesc(w);
			int at = d ? *(int *)((uint8_t *)d + WDESC_ATTACK_PRI) : 0;
			body->ClearHand(0);
			/* wave zombies fight bare-handed: the knife is the damage
			 * mechanics, never a model in the hand */
			if (at > 0 && !(ent->spawnflags & SF_SURVIVAL_ZOMBIE))
				body->SetRightHand(at);
		}
	}

	PM_FlagBolt(ent, oi);

	const char *anim;
	char namebuf[48];
	int mode = kPlayLoop;
	float offset = 0;
	vec3_t hv = {ent->velocity[0], ent->velocity[1], 0};
	float hspeed = VectorLength(hv);
	bool crouched = (c->ps.pmove.pm_flags & PMF_DUCKED) != 0;
	if (crouched)
		c->wave_pending = 0; // `wave` is ignored when crouched
	if (ent->health > 0 && !ent->deadflag && (ent->spawnflags & SF_SURVIVAL_ZOMBIE) &&
	    ent->groundentity && !crouched && hspeed > 180 && PM_RiseIntoRun(ent, body)) {
		c->pm_crouched = false;
		c->pm_posture_until = 0;
		anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
	} else if (ent->health > 0 && !ent->deadflag && (ent->spawnflags & SF_SURVIVAL_ZOMBIE) &&
	    hspeed > 0 && PM_ResumePursuit(ent, body)) {
		c->anim_until = level.time;
		anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
	} else if (ent->health > 0 && !ent->deadflag && (ent->spawnflags & SF_SURVIVAL_ZOMBIE) &&
	    c->anim_priority == ANIM_ATTACK && body && body->cur && !strcmp(body->cur->name, "std_tknife_n_k_a") &&
	    PM_AltSwipe() && level.time - body->playStart >= 4 * FRAMETIME - 0.001f) {
		/* Cut the neutral tail of the bare-handed overarm swing after four
		 * ticks. A hit reaction replacing it still owns its full cycle. */
		Bot *b = BotFor(ent);
		if (b && hspeed == 0 && ent->groundentity && !PM_UprightCommon(ent) && body->HasAnim(Anim_Human("cch_a_fwd_p_2"))) {
			/* The same limited moveset lacks the shuffle and would aim a pistol. */
			anim = "cch_a_fwd_p_2";
			c->anim_until = b->common_next_attack;
		} else {
			c->anim_until = level.time;
			anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
		}
	} else if (ent->health > 0 && body && body->cur && (body->cur->flags & ANIMF_FINISH_CYCLE) && !body->AnimDone()) {
		// SPEC-AMEND-006 G3.19 / AMEND-005 G18.26: the current record is kept while it is not done and carries flag
		// 0x00400000 — every hit reaction G3 forces (`std_sarmunhurt_lt_a_n`: play once, 0.2 s); afterwards this
		// frame's movement or standing choice replaces it (below, also when the chosen name is unchanged)
		return;
	} else if (ent->health <= 0 || ent->deadflag) {
		/* the lying autofire end is one short frame, classed as a death, so the corpse
		   froze on it in the air. A knockdown plays instead when the model has it. */
		anim = "lb_sautofire_end_n_n";
		{
			static const char *const fall[] = {"std_shead_2frnt_n_n", "std_sviolent_n_n_n"};
			GGModel *obj = GG_InstModel(oi);
			for (int i = 0; i < 2; i++) {
				if (Anim_Human(fall[i]) && GG_FindSequence(obj, fall[i])) {
					anim = fall[i];
					break;
				}
			}
		}
		mode = kPlayOnce;
	} else if (c->anim_priority == ANIM_ATTACK && level.time < c->anim_until &&
	           !(hspeed > 0 && (ent->spawnflags & SF_SURVIVAL_ZOMBIE) &&
	             !strcmp(c->pm_anim, "cch_a_fwd_p_2") && PM_AltSwipe())) {
		c->throw_pending = false; // the throw plays to its end; a wave asked for meanwhile is ignored
		c->wave_pending = 0;
		return;
	} else if (c->throw_pending && !crouched) {
		// Quake II style priorities: the throw (attack) interrupts a wave
		anim = "std_tgrenade_n_a_n";
		c->throw_pending = false;
		c->wave_pending = 0;
		c->anim_priority = ANIM_ATTACK;
		c->anim_until = level.time + GhoulSeqDuration(ent, anim, kPlayOnce);
		mode = kPlayOnce;
	} else if (c->anim_priority == ANIM_WAVE && level.time < c->anim_until) {
		c->wave_pending = 0; // the wave plays to its end
		c->throw_pending = false;
		return;
	} else if (c->wave_pending && !crouched) {
		anim = PM_WaveAnim(c->wave_pending);
		if (c->wave_pending == 4 && !GG_FindSequence(GG_InstModel(oi), anim))
			anim = "std_xdance_n_n_n"; // SPEC-780 16: wave 4 falls back to the dance (neither is in meso_player)
		c->wave_pending = 0;
		c->anim_priority = ANIM_WAVE;
		c->anim_until = level.time + GhoulSeqDuration(ent, anim, kPlayOnce);
		mode = kPlayOnce;
	} else if (!ent->groundentity && PM_OnLadder(ent) &&
	           (fabsf(ent->velocity[2]) > 2 || PM_KeepLadderAscent(ent))) {
		anim = ent->velocity[2] < -2 ? "std_xladder_dwn_a_a" : "std_xladder_up_a_a";
	} else if (!ent->groundentity && (anim = PM_CommonLadderExit(ent, body)) != NULL) {
		if (!strcmp(body->cur->name, anim))
			return;
		/* Already airborne: skip the ground push-off. */
		if (!strcmp(anim, "std_jrun_fwd_a_a"))
			offset = 0.25f * GhoulSeqDuration(ent, anim, kPlayOnce);
	} else if (c->lean || c->pm_lean) {
		// SPEC-780 16 lean: `std|cch_hlean{lt|rt}sht_{to|mid|frm}_{a_n|l_2}` — into the lean once, hold, out of it
		// once; lean +1 = left, -1 = right (SPEC-780 12); `l_2` with the rocket launcher (the L class token)
		const char *phase;
		int dir = c->lean ? c->lean : c->pm_lean;
		if (c->lean && c->pm_lean != c->lean) {
			c->pm_lean = c->lean;
			phase = "to";
		} else if (c->lean && level.time < c->pm_lean_until) {
			return; // into the lean plays to its end
		} else if (c->lean) {
			phase = "mid";
		} else if (c->pm_lean_out) {
			if (level.time < c->pm_lean_until)
				return; // out of the lean plays to its end
			c->pm_lean = 0;
			c->pm_lean_out = false;
			phase = NULL;
		} else {
			c->pm_lean_out = true;
			phase = "frm";
		}
		if (phase) {
			int wcl = PM_WeaponClass(c->inv ? InvCurWeapon(c->inv) : 0);
			Com_sprintf(namebuf, sizeof(namebuf), "%s_hlean%ssht_%s_%s", crouched ? "cch" : "std", dir > 0 ? "lt" : "rt",
			            phase, wcl == WC_L ? "l_2" : "a_n");
			anim = namebuf;
			if (strcmp(phase, "mid")) {
				mode = kPlayOnce;
				c->pm_lean_until = level.time + GhoulSeqDuration(ent, anim, kPlayOnce);
			}
		} else
			anim = ent->groundentity ? PM_Locomotion(ent, namebuf, sizeof(namebuf)) : "std_ialert_n_p_n";
	} else if (!ent->groundentity && hspeed > 250) {
		/* The jump clip swings the gun sideways. Matching that barrel tips a
		 * firing bot into the floor as he runs off a ledge. Match the slower
		 * airborne bot path from the first tick of combat flight. */
		static cvar_t *airAim = gi.cvar("om_bot_airaim", "0", 0);
		if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) || (airAim->value && Bot_Fighting(ent)))
			anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
		else {
			vec3_t f, r, u;
			AngleVectors(c->v_angle, f, r, u);
			anim = (Bot_IsBot(ent) || DotProduct(f, hv) > 0) ? "std_jrun_fwd_a_a" : "std_ialert_n_p_n";
		}
	} else if (ent->groundentity && PM_FeralGait(ent) &&
	           (level.time >= BotFor(ent)->survival_limp_until || PM_WoundedPose(ent))) {
		// Switch straight to the appropriate stride, without a weapon-ready transition.
		c->pm_crouched = crouched;
		c->pm_posture_until = 0;
		anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
	} else if (ent->groundentity && crouched != c->pm_crouched) {
		// posture change: going down or standing up once, then the crouched / standing lists (AMEND-005 G18.26;
		// the forward roll into the crouch, `std_xrolltocch_fwd_a_a`, has entity conditions that are UNVERIFIED and
		// is not played)
		c->pm_crouched = crouched;
		anim = PM_LocoName(crouched ? LS_GO_DOWN : LS_STAND_UP, PM_WeaponClass(c->inv ? InvCurWeapon(c->inv) : 0),
		                   "", namebuf, sizeof(namebuf));
		PM_EndStride(ent);
		c->pm_posture_until = level.time + GhoulSeqDuration(ent, anim, kPlayOnce);
		mode = kPlayOnce;
	} else if (ent->groundentity && level.time < c->pm_posture_until) {
		return; // the posture change plays to its end
	} else if (ent->groundentity)
		anim = PM_Locomotion(ent, namebuf, sizeof(namebuf));
	else if (Bot_IsBot(ent))
		anim = PM_Locomotion(ent, namebuf, sizeof(namebuf)); // do not keep a pose that left the gun sideways
	else
		anim = c->pm_anim[0] ? c->pm_anim : "std_ialert_n_p_n"; // airborne: keep the current sequence
	if ((c->anim_priority == ANIM_WAVE || c->anim_priority == ANIM_ATTACK) && level.time >= c->anim_until &&
	    anim != c->pm_anim)
		c->anim_priority = ANIM_BASIC;
	const G3Anim *ga = body ? Anim_Human(anim) : NULL;
	/* a standing aim is not a loop. Leaving it on the last frame read as no animation at all.
	   A death plays once and is not started again. */
	bool replay = ga && body && body->cur == ga && body->AnimDone() &&
	              !(ga->flags & ANIMF_LOOP) && ga->cls != ANIMCLS_DEATH;
	/* A listener can launch without changing sequence. SetSpeed alone
	 * would leave the server sampling the previous, slower cycle. */
	int stride = PM_StrideSpeed(ent, anim);
	if (stride >= 0 && ga && body->cur == ga && ent->ghoulInst->GetSpeed() != stride)
		replay = true;
	// the same name is not replayed — unless the body plays another record (a hit reaction G3 forced)
	if (!strcmp(anim, c->pm_anim) && !(ga && body->cur && body->cur != ga) && !replay) {
		if (ent->health <= 0)
			PM_SeatDead(ent);
		return;
	}
	// played through the player's human body when the sequence is a record of the human animation table: the
	// body applies the SPEC-722 playback rules, among them the hand open/closed parts of the record (G3 report:
	// the original shows `_lopen/_ropen` on death and `_lclosed` with two-handed weapons)
	if (ga) {
		/* The run is a one-shot. Stagger only entry, never skip part of
		 * every subsequent stride or change the melee clock. */
		if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && body->cur != ga && !strcmp(anim, "std_trun_n_a_n")) {
			static cvar_t *phase = gi.cvar("om_survival_common_run_phase", "0", 0);
			Bot *b = BotFor(ent);
			if (phase->value && b && b->common_infected && b->common_state == CI_CHASE)
				offset = b->survival_gait * 0.19f * GhoulSeqDuration(ent, anim, kPlayOnce);
		}
		if (stride >= 0) {
			ent->ghoulInst->SetSpeed(stride);
			/* The rally starts several loops on the same tick. Offset the
			 * entry once, using the cycle duration at the selected speed. */
			static cvar_t *phase = gi.cvar("om_survival_common_sprint_phase", "0", 0);
			if (stride <= 1 && phase->value > 0 && phase->value <= 0.5f)
				offset = BotFor(ent)->survival_gait * phase->value * GhoulSeqDuration(ent, anim, kPlayLoop);
		} else
			PM_EndStride(ent);
		if (!body->SetAnim(ga, replay || mode == kPlayOnce, offset))
			return;
		Com_sprintf(c->pm_anim, sizeof(c->pm_anim), "%s", anim);
		if ((ent->spawnflags & SF_SURVIVAL_ZOMBIE) && gix.cvar_value("om_botdebug"))
			gi.dprintf("ZANIM %d %s\n", G_EdictNum(ent), anim);
		if (ent->health > 0)
			PM_PlantFeet(ent);
		else
			PM_SeatDead(ent);
		return;
	}
	GhoulID seq = GG_FindSequence(GG_InstModel(oi), anim);
	if (!seq)
		return;
	Com_sprintf(c->pm_anim, sizeof(c->pm_anim), "%s", anim);
	GG_Play(oi, seq, level.time, 0, true, mode);
}
