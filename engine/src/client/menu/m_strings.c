/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc: string packages used by menu pages - <strings name> loads a
 * package with the "menus" owner bit, ^REF^ references and localised key
 * names are looked up by name, and every menu-owned package is released when
 * the menu system closes. The string-package runtime itself is the engine's
 * (package I1a, common/sof_strings.c).
 *
 * Implements: SPEC-800 (section 5.2 <strings>), SPEC-313 (section 1, menu owner)
 */

#include "header/menu.h"
#include "../../common/header/sof/strings.h"

void
MSP_Register(const char *name)
{
	SP_Register(name, SP_OWNER_MENUS);
}

/*
 * OpenMerc MENU2 (docs/DEVIATIONS.md "Menu text fallback", "Own menu wording"):
 * OpenMerc's own strip/menu_omovr.sp and strip/menu_omfill.sp (texts written
 * from scratch) are
 * registered on first need with the menu owner. A reference is looked up
 * first as OMOVR_<reference> (own wording that replaces a stock text, e.g.
 * the settings tab tips) and, when it is missing in the packages of the
 * install, once more as OMFILL_<reference> (bot menu, the unshipped
 * Control/Conquer/CTB modes, player dossiers). developer 2 prints every
 * looked-up reference.
 */
static qboolean msp_fill_tried; /* own packages registered */

static void
MSP_LoadOwn(void)
{
	if (msp_fill_tried)
	{
		return;
	}

	msp_fill_tried = true;

	/* SP_Register drops when the file is missing */
	if (FS_FileExists("strip/menu_omovr.sp"))
	{
		SP_Register("menu_omovr", SP_OWNER_MENUS);
	}

	if (FS_FileExists("strip/menu_omfill.sp"))
	{
		SP_Register("menu_omfill", SP_OWNER_MENUS);
	}

	/* MENU-SCRATCH: labels of the wide layout (m_wide.c), also on screens
	   without the navigation rail (whose page loads it as well) */
	if (FS_FileExists("strip/menu_omset.sp"))
	{
		SP_Register("menu_omset", SP_OWNER_MENUS);
	}

	/* MENU-SCRATCH: the own folder pages, dialogs and key actions
	   (MENU_OMSET_PG_*; a package holds 256 entries) */
	if (FS_FileExists("strip/menu_ompg.sp"))
	{
		SP_Register("menu_ompg", SP_OWNER_MENUS);
	}

	/* MENU-SCRATCH: the server list's Pure column (m_data.c) reads
	   MENU_DM_GENERIC_PURE_YES/NO, and the 1.07f join page loads no package
	   with them: the column stayed empty */
	if (FS_FileExists("strip/menu_dm_generic.sp"))
	{
		SP_Register("menu_dm_generic", SP_OWNER_MENUS);
	}
}

const char *
MSP_Find(const char *ref)
{
	/* callers pass va() results: keep the reference before va() is used again */
	char name[256], key[272];
	const char *s;

	if (!ref || !ref[0])
	{
		return "";
	}

	Q_strlcpy(name, ref, sizeof(name));
	MSP_LoadOwn();

	Com_sprintf(key, sizeof(key), "OMOVR_%s", name);
	s = SP_GetStringByName(key);

	if (!s || !s[0])
	{
		s = SP_GetStringByName(name);
	}

	if (!s || !s[0])
	{
		Com_sprintf(key, sizeof(key), "OMFILL_%s", name);
		s = SP_GetStringByName(key);
	}

	if (developer && developer->value >= 2)
	{
		Com_Printf("MSP %s = %s\n", name, s ? s : "");
	}

	return s ? s : "";
}
void
MSP_ReleaseMenu(void)
{
	SP_Unregister(SP_OWNER_MENUS);
	msp_fill_tried = false;
}

/* Host page. The listen server has 34 seats: the player, up to 32 bots, and one
   seat left open beside the host so another player can join.
   The cvars are archived: the page opens on the last choice. */
static void
MSP_Host_f(void)
{
	char buf[512];
	int bots = (int)Cvar_VariableValue("menu_bots");
	float mode = Cvar_VariableValue("menu_deathmatch");
	const char *mapn = Cvar_VariableString("menu_map");

	if (bots < 0)
	{
		bots = 0;
	}

	if (bots > 32)
	{
		bots = 32;
	}

	if (mode < 1)
	{
		mode = 1;
	}

	if (!mapn || !mapn[0])
	{
		Com_Printf("pick a map first\n");
		return;
	}

	/* Capture the flag, Control and Conquer only exist on the maps that ship the
	   bases. A deathmatch map (the last start was dm/nycdm1) has neither flags
	   nor a team colour. Prefer the same city's matching map, then a known one. */
	{
		const char *kind = NULL;
		char mapped[MAX_QPATH];

		if ((int)mode == 4)
		{
			kind = "ctf";
		}
		else if ((int)mode == 6)
		{
			kind = "con";
		}
		else if ((int)mode == 7)
		{
			kind = "ctb";
		}

		if (kind && !strstr(mapn, kind))
		{
			const char *base = strrchr(mapn, '/');
			char prefix[64];
			char *cut;
			int n;
			qboolean found = false;

			base = base ? base + 1 : mapn;
			Q_strlcpy(prefix, base, sizeof(prefix));
			cut = strstr(prefix, "dm");

			if (!cut)
			{
				cut = strstr(prefix, "ctf");
			}

			if (!cut)
			{
				cut = strstr(prefix, "con");
			}

			if (!cut)
			{
				cut = strstr(prefix, "ctb");
			}

			if (cut)
			{
				*cut = 0;
			}

			for (n = 1; n <= 3 && !found; n++)
			{
				char path[MAX_QPATH];

				Com_sprintf(mapped, sizeof(mapped), "dm/%s%s%d", prefix, kind, n);
				Com_sprintf(path, sizeof(path), "maps/%s.bsp", mapped);

				if (FS_FileExists(path))
				{
					found = true;
				}
			}

			if (!found)
			{
				const char *fallback = (int)mode == 6 ? "dm/irqcon1" :
					(int)mode == 7 ? "dm/irqctb1" : "dm/nycctf1";
				char path[MAX_QPATH];

				Com_sprintf(path, sizeof(path), "maps/%s.bsp", fallback);

				if (FS_FileExists(path))
				{
					Q_strlcpy(mapped, fallback, sizeof(mapped));
					found = true;
				}
			}

			if (found)
			{
				Com_Printf("%s has no %s bases, starting %s\n", mapn, kind, mapped);
				Cvar_Set("menu_map", mapped);
				mapn = Cvar_VariableString("menu_map");
			}
		}
	}

	Cvar_SetValue("menu_bots", bots);
	Cvar_SetValue("maxclients", 34);
	Cvar_SetValue("menu_maxclients", 34);
	Cvar_SetValue("deathmatch", mode);
	Cvar_SetValue("public", Cvar_VariableValue("menu_public"));
	Cvar_SetValue("timelimit", Cvar_VariableValue("menu_timelimit"));
	Cvar_SetValue("fraglimit", Cvar_VariableValue("menu_fraglimit"));
	Cvar_SetValue("om_respawntime", Cvar_VariableValue("menu_respawn"));
	/* fill packs every empty seat; otherwise the count is how many bots stay */
	if (Cvar_VariableValue("menu_fill") != 0)
	{
		Cvar_SetValue("om_botquota", -1);
		Cvar_SetValue("bot_fillserv", 1);
	}
	else
	{
		Cvar_SetValue("om_botquota", bots);
		Cvar_SetValue("bot_fillserv", 0);
	}
	/* saveconfig before the map, so the last start is on disk even if the
	   match is killed instead of quit */
	Com_sprintf(buf, sizeof(buf), "saveconfig\nkillserver\nmenuoff\nhackkillbots\nmap %s\n", mapn);
	Cbuf_AddText(buf);
}

void
MSP_Init(void)
{
	Cvar_Get("menu_bots", "8", CVAR_ARCHIVE);
	Cvar_Get("menu_fill", "0", CVAR_ARCHIVE);
	Cvar_Get("menu_timelimit", "0", CVAR_ARCHIVE);
	Cvar_Get("menu_fraglimit", "0", CVAR_ARCHIVE);
	Cvar_Get("menu_respawn", "1", CVAR_ARCHIVE);
	Cvar_Get("menu_deathmatch", "1", CVAR_ARCHIVE);
	Cvar_Get("menu_public", "0", CVAR_ARCHIVE);
	Cvar_Get("menu_map", "dm/raven", CVAR_ARCHIVE);
	Cmd_AddCommand("om_host", MSP_Host_f);
}
