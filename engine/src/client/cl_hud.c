/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Soldier of Fortune 1.07f HUD: the interface layer (sniper scope, item and
 * weapon panels, health/armor/meter, countdown, mission messages, deathmatch
 * rank, CTF and control flags), the crosshair, overhead player labels, the
 * scoreboard layout language, remote-view overlays, and the client commands
 * ignore / unignore / listignore / addfave / remfave / terrain / cloud /
 * cl_touch.
 *
 * Drawing goes through the SPEC-002 2D slots of the renderer
 * (OM_GetSoFRefExports of the OpenMerc GL3 renderer, refapi.h). Without
 * them a reduced fallback through the Quake II renderer interface is used.
 *
 * Implements: SPEC-310 (sections 2, 3, 4, 5, 8, 15), SPEC-201 section 33; SPEC-AMEND-005 I6h.2
 */

#include "header/client.h"
#include "header/sofclient.h"
#include "../common/header/sof/refapi.h"
#include "../common/header/sof/engine.h"
#include <limits.h>

extern void *reflib_handle;
extern unsigned reflib_gen; /* vid.c */

/* ---------------------------------------------------------------------
 * 2D layer (SPEC-002 slots)
 * --------------------------------------------------------------------- */

typedef unsigned char rgba_t[4];

static const sofrefexport_t *sre;
static OM_Set2DScale_t sre_setscale; /* OpenMerc V1: HUD scaling export of the renderer */
static unsigned sre_gen; /* reflib_gen of the cached exports */
static qboolean sre_tried;

static om_fontref_t font_small = {0, {0}, "small", 5, 15};
static om_fontref_t font_medium = {0, {0}, "medium", 6, 15};
static om_fontref_t font_title = {0, {0}, "title", 5, 15};

static const rgba_t c_hudgreen = {0, 220, 0, 255};
static const rgba_t c_white = {255, 255, 255, 255};
static const rgba_t c_grey = {175, 175, 175, 255};
static const rgba_t c_red = {255, 0, 0, 255};
static const rgba_t c_green = {0, 255, 0, 255};
static const rgba_t c_blue = {0, 0, 255, 255};
static const rgba_t c_black = {0, 0, 0, 255};

static unsigned
RGBA32(const unsigned char *c)
{
	/* RGBA by value: bytes R, G, B, A in memory order */
	return (unsigned)c[0] | ((unsigned)c[1] << 8) | ((unsigned)c[2] << 16) | ((unsigned)c[3] << 24);
}

const sofrefexport_t *
HUD_Ref(void)
{
	if (reflib_gen != sre_gen)
	{
		sre_gen = reflib_gen;
		sre = NULL;
		sre_setscale = NULL;
		sre_tried = false;
	}

	if (!sre_tried && reflib_handle)
	{
		OM_GetSoFRefExports_t f;

		sre_tried = true;
		f = (OM_GetSoFRefExports_t)Sys_GetProcAddress(reflib_handle, OM_SOFREF_EXPORTS_NAME);
		sre = f ? f() : NULL;
		sre_setscale = sre ? (OM_Set2DScale_t)Sys_GetProcAddress(reflib_handle, OM_SOFREF_SETSCALE_NAME) : NULL;

		if (!sre)
		{
			Com_DPrintf("HUD: renderer without the SoF 2D slots, using the reduced fallback\n");
		}
	}

	return sre;
}

/* SPEC-002 slot 0xa8: a world texinfo switches to its damaged image (svc_damagetexture, SPEC-201 s25) */
void
HUD_DamageTexture(int surface)
{
	if (HUD_Ref() && sre->DamageTexture)
	{
		sre->DamageTexture(surface, 0);
	}
}

/* SPEC-002 slot 0xb4(0): the engine switches to 2D right after RenderFrame */
void
HUD_Set2D(void)
{
	if (HUD_Ref() && sre->Set2D)
	{
		sre->Set2D(0);
	}
}

static void
D_PicPart(int x, int y, int l, int t, int r, int b, const unsigned char *c, const char *name)
{
	if (HUD_Ref() && sre->DrawPicPart)
	{
		sre->DrawPicPart(x, y, l, t, r, b, c, (char *)name);
		return;
	}

	Draw_StretchPic(x, y, abs(r - l), abs(b - t), name);
}

static void
D_Stretch(int x, int y, int w, int h, const unsigned char *c, const char *name, int rot)
{
	if (HUD_Ref() && sre->DrawStretchPic)
	{
		sre->DrawStretchPic(x, y, w, h, c, (char *)name, rot);
		return;
	}

	if ((w > 0) && (h > 0))
	{
		Draw_StretchPic(x, y, w, h, name);
	}
	else
	{
		Draw_StretchPic((w < 0) ? x + w : x, (h < 0) ? y + h : y, abs(w), abs(h), name);
	}
}

static void
D_ScaledPic(int x, int y, const unsigned char *c, const char *name)
{
	if (HUD_Ref() && sre->DrawPicScaled)
	{
		sre->DrawPicScaled(x, y, 1.0f, 1.0f, c, (char *)name);
		return;
	}

	Draw_PicScaled(x, y, name, 1.0f);
}

static void
D_Fill(int x, int y, int w, int h, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawFill)
	{
		sre->DrawFill(x, y, w, h, c);
		return;
	}

	Draw_Fill(x, y, w, h, (c[0] + c[1] + c[2] == 0) ? 0 : 15);
}

static void
D_GetPicSize(int *w, int *h, const char *name)
{
	if (HUD_Ref() && sre->DrawGetPicSize)
	{
		sre->DrawGetPicSize(w, h, (char *)name);
		return;
	}

	Draw_GetPicSize(w, h, name);

	if ((*w <= 0) || (*h <= 0))
	{
		*w = *h = -1;
	}
}

static int
D_FontHeight(const om_fontref_t *f)
{
	if (HUD_Ref() && sre->FontLineHeight)
	{
		return sre->FontLineHeight(f);
	}

	return (f == &font_title) ? 18 : (f == &font_medium) ? 12 : 10;
}

static int
D_TextWidth(const char *s, const om_fontref_t *f)
{
	if (HUD_Ref() && sre->FontStringWidth)
	{
		return sre->FontStringWidth((char *)s, f);
	}

	return 8 * (int)strlen(s);
}

void
HUD_DrawFontText(int x, int y, const char *s, const unsigned char *c, int font, int keep)
{
	const om_fontref_t *f = (font == 2) ? &font_title : (font == 1) ? &font_medium : &font_small;

	if (HUD_Ref() && sre->DrawFontString)
	{
		sre->DrawFontString(x, y, (char *)s, RGBA32(c), f, keep);
		return;
	}

	for ( ; *s; s++, x += 8)
	{
		Draw_CharScaled(x, y, (byte)*s, 1.0f);
	}
}

int
HUD_FontHeight(int font)
{
	return D_FontHeight((font == 2) ? &font_title : (font == 1) ? &font_medium : &font_small);
}

int
HUD_TextWidth(const char *s, int font)
{
	return D_TextWidth(s, (font == 2) ? &font_title : (font == 1) ? &font_medium : &font_small);
}

static void
D_Text(int x, int y, const char *s, const unsigned char *c, const om_fontref_t *f)
{
	HUD_DrawFontText(x, y, s, c, (f == &font_title) ? 2 : (f == &font_medium) ? 1 : 0, 0);
}

void
HUD_DrawColouredString(int x, int y, const char *s, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawConsoleStringColor)
	{
		sre->DrawConsoleStringColor(x, y, (char *)s, 1024, c);
		return;
	}

	for ( ; *s; s++)
	{
		if ((byte)*s >= 32)
		{
			Draw_CharScaled(x, y, (byte)*s, 1.0f);
			x += 8;
		}
	}
}

static void
D_Char(int x, int y, int ch, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawChar)
	{
		sre->DrawChar(x, y, ch, c);
		return;
	}

	Draw_CharScaled(x, y, ch, 1.0f);
}

void
HUD_DrawCharFloat(float x, float y, int ch, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawCharFloat)
	{
		sre->DrawCharFloat(x, y, 1.0f, c, ch);
		return;
	}

	Draw_CharScaled((int)x, (int)y, ch, 1.0f);
}

void
HUD_DrawFade(const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawFadeScreen)
	{
		sre->DrawFadeScreen(c);
		return;
	}

	Draw_FadeScreen();
}

void
HUD_DrawFill(int x, int y, int w, int h, const unsigned char *c)
{
	D_Fill(x, y, w, h, c);
}

void
HUD_DrawLine(float x1, float y1, float x2, float y2, float width, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawLine)
	{
		sre->DrawLine(x1, y1, x2, y2, width, c);
		return;
	}

	Draw_Fill((int)x1, (int)(y1 < y2 ? y1 : y2), (int)width, (int)fabsf(y2 - y1) + 1, 15);
}

void
HUD_DrawPic(int x, int y, const char *name, const unsigned char *c)
{
	if (HUD_Ref() && sre->DrawPic)
	{
		sre->DrawPic(x, y, (char *)name, RGBA32(c));
		return;
	}

	Draw_PicScaled(x, y, name, 1.0f);
}

void
HUD_GetPicSize(int *w, int *h, const char *name)
{
	D_GetPicSize(w, h, name);
}

static void
D_RegisterPic(const char *name)
{
	if (HUD_Ref() && sre->RegisterPic)
	{
		sre->RegisterPic((char *)name);
		return;
	}

	Draw_FindPic(name);
}

/* OpenMerc V1 HUD scaling (docs/DEVIATIONS.md "HUD scale"): every HUD element
   is drawn with one uniform factor f - scr_hudscale 0 (default) = the UI
   scale (SCR_UIScale, MENU2; was s = H/480) (1 with scr_aspect 0), 1 = 1:1 as the original, any other
   value = that factor. The HUD code lays out in a virtual window of
   HUD_W() x HUD_H() = W/f x H/f pixels and the renderer's SoF 2D slots multiply
   every coordinate and size by f (OM_Set2DScale), so pics, pic parts, fonts,
   fills, lines, positions and anchors scale together. */
static cvar_t *scr_hudscale;

float
HUD_Scale(void)
{
	float f;

	if (!scr_hudscale)
	{
		scr_hudscale = Cvar_Get("scr_hudscale", "0", CVAR_ARCHIVE);
	}

	f = scr_hudscale->value;

	if (f <= 0.0f)
	{
		f = SCR_AspectCorrect() ? SCR_UIScale() : 1.0f; /* MENU2: same factor as the menus */
	}

	return (f < 0.25f) ? 0.25f : f;
}

int
HUD_W(void)
{
	return (int)((float)viddef.width / HUD_Scale());
}

int
HUD_H(void)
{
	return (int)((float)viddef.height / HUD_Scale());
}

/* OpenMerc (text size): the centre prints and subtitles are drawn with the
   HUD factor times scr_textscale (SCR_TextScale). From a HUD factor of 2 the
   result is rounded to a whole factor, so the bitmap fonts stay sharp
   (nearest sampled) instead of being filtered; below 2 it is exact. Between
   HUD_BeginText and HUD_EndText (inside HUD_BeginScaled) the text lays out in
   a virtual window of HUD_TextW() x HUD_TextH(). */
float
HUD_TextFactor(void)
{
	float f = HUD_Scale(), t = f * SCR_TextScale();

	if (SCR_TextScale() == 1.0f)
	{
		return f; /* exactly the HUD factor, as before */
	}

	if (f >= 2.0f)
	{
		t = floorf(t + 0.5f);
	}

	return (t < 0.25f) ? 0.25f : t;
}

int
HUD_TextW(void)
{
	return (int)((float)viddef.width / HUD_TextFactor());
}

int
HUD_TextH(void)
{
	return (int)((float)viddef.height / HUD_TextFactor());
}

void
HUD_BeginText(void)
{
	if (HUD_Ref() && sre_setscale)
	{
		sre_setscale(HUD_TextFactor());
	}
}

void
HUD_EndText(void)
{
	if (HUD_Ref() && sre_setscale)
	{
		sre_setscale(HUD_Scale());
	}
}

void
HUD_BeginScaled(void)
{
	if (HUD_Ref() && sre_setscale)
	{
		sre_setscale(HUD_Scale());
	}
}

void
HUD_EndScaled(void)
{
	if (HUD_Ref() && sre_setscale)
	{
		sre_setscale(1.0f);
	}
}

/* SPEC-310's 640-based positions in the virtual window */
static int
ScaleX(int v)
{
	return (int)((float)v * viddef.width / 640.0f / HUD_Scale());
}

static int
ScaleY(int v)
{
	return (int)((float)v * viddef.height / 480.0f / HUD_Scale());
}

/* OpenMerc V1 (scr_aspect 1, docs/DEVIATIONS.md): the 640-based x values of
   SPEC-310 are anchored instead of stretched - a size or an offset from the
   screen centre scales by s = height / 480 (SX), a left-anchored x by s (XL),
   a right-anchored x keeps its distance to the right edge (XR). With
   scr_aspect 0 all three are the original's width / 640 scale. */
static int
SX(int v)
{
	return SCR_AspectCorrect() ? (int)((float)v * SCR_CanvasScale() / HUD_Scale()) : ScaleX(v);
}

static int
XL(int v)
{
	return SX(v);
}

static int
XR(int v)
{
	return SCR_AspectCorrect() ? HUD_W() - (int)((float)(640 - v) * SCR_CanvasScale() / HUD_Scale()) : ScaleX(v);
}

/* ---------------------------------------------------------------------
 * state shared by the elements
 * --------------------------------------------------------------------- */

static cvar_t *scr_interface;
static cvar_t *shop_ui;
static cvar_t *shop_tab;
typedef struct {
	char key[16];
	int units, price;
} shop_entry_t;

static struct {
	qboolean open;
	int tab, row, counts[4], base[3];
	shop_entry_t entries[4][16];
	char panel[11]; /* optional decimal id for a server waiting on this panel */
	char receipt[64];
	qboolean fighter_link;
	unsigned fighter, role, slot, ids[3], squad[3]; /* fighter serial replaces the shop panel */
} shop;
static cvar_t *crosshair_cvar;
static cvar_t *shownames;
static cvar_t *spectator_cvar;

static int hud_countdown;
static char hud_layout[1024];
static int name_cols[34]; /* svc_playernamecols values per slot */

typedef struct
{
	int w, h, px, py;
	int mask;
	int x, y; /* computed at registration */
} hudelem_t;

enum
{
	E_SCOPE, E_ITEM, E_WEAPON, E_HEALTH, E_COUNTDOWN, E_TARGET, E_MISSION, E_RANK, E_CTF,
	E_CONTROL, E_COUNT
};

static hudelem_t elems[E_COUNT] = {
	{32, 32, 0, 0, 16},
	{130, 95, 0, 100, 0},
	{130, 95, 100, 100, 0},
	{160, 52, 50, 100, 0},
	{32, 32, 0, 0, 2},
	{320, 32, 100, 100, 0},
	{0, 0, 0, 0, 0},
	{48, 32, 0, 0, 2},
	{48, 48, 0, 0, 0},
	{48, 48, 0, 0, 0},
};

typedef struct
{
	qboolean seen;
	int last;
	float phase, speed, target, hold;
} tray_t;

static tray_t trays[2];
static char crosshair_pic[MAX_QPATH];

static const sofps_t *
PS(void)
{
	return CL_SoF_CurrentPS();
}

static qboolean
HUD_Active(void)
{
	return (cls.state == ca_active) && cl.refresh_prepped && CL_SoF_Active();
}

/* the local player's info fields: name\team\model\N */
static void
HUD_PlayerField(int slot, int field, char *out, size_t size)
{
	const char *s;
	int f = 0;
	size_t n = 0;

	out[0] = 0;

	if ((slot < 0) || (slot >= 34))
	{
		return;
	}

	s = CL_SoF_ConfigString(CL_SoF_PlayerSkin(slot));

	for ( ; *s; s++)
	{
		if (*s == '\\')
		{
			f++;
			continue;
		}

		if ((f == field) && (n + 1 < size))
		{
			out[n++] = *s;
		}
	}

	out[n] = 0;
}

/* last field of the player info (team number - 1) */
static void
HUD_TeamDigit(int slot, char *out, size_t size)
{
	char buf[64];
	const char *s, *p;

	out[0] = 0;

	if ((slot < 0) || (slot >= 34))
	{
		return;
	}

	Q_strlcpy(buf, CL_SoF_ConfigString(CL_SoF_PlayerSkin(slot)), sizeof(buf));
	p = strrchr(buf, '\\');
	s = p ? p + 1 : "";
	Q_strlcpy(out, s, size);
}

static const unsigned char *
HUD_TeamColour(int slot)
{
	char d[16];

	HUD_TeamDigit(slot, d, sizeof(d));
	return !strcmp(d, "0") ? c_blue : c_red;
}

static qboolean
HUD_TeamMode(void)
{
	int dm = CL_SoF_ServerDeathmatch();

	return (dm == 4) || (dm == 6) || ((dm == 7) && atoi(CL_SoF_ConfigString(10)));
}

/* team icon picture of a slot, "" when none */
static void
HUD_TeamIcon(int slot, char *out, size_t size)
{
	char team[64], model[64];
	int w, h;

	HUD_PlayerField(slot, 1, team, sizeof(team));
	HUD_PlayerField(slot, 2, model, sizeof(model));
	out[0] = 0;

	if (!team[0])
	{
		return;
	}

	if (!Q_stricmp(team, model))
	{
		Com_sprintf(out, size, "ghoul/pmodels/teamicons/noteam");
	}
	else
	{
		Com_sprintf(out, size, "ghoul/pmodels/teamicons/%s", team);
	}

	D_GetPicSize(&w, &h, out);

	if ((w <= 0) || (h <= 0))
	{
		out[0] = 0;
	}
}

/* ---------------------------------------------------------------------
 * registration
 * --------------------------------------------------------------------- */

static const char *hud_pics[] = {
	"pics/interface2/frame_top", "pics/interface2/frame_top2", "pics/interface2/frame_lip",
	"pics/interface2/frame_bottom", "pics/interface2/frame_health", "pics/interface2/health",
	"pics/interface2/armor", "pics/interface2/frame_stealth", "pics/interface2/item_flash",
	"pics/interface2/item_c4", "pics/interface2/item_nightvision", "pics/interface2/item_claymore",
	"pics/interface2/item_medkit", "pics/interface2/item_h_grenade", "pics/interface2/item_flag",
	"pics/interface2/item_neuro", "pics/interface2/eye", "pics/interface2/ctfb_hudflag",
	"pics/interface2/ctfr_hudflag", "pics/interface2/ctfb_hudflag_d", "pics/interface2/ctfb_hudflag_r",
	"pics/interface2/ctfr_hudflag_d", "pics/interface2/ctfr_hudflag_r", "pics/interface2/control_flag",
	"pics/interface2/no_blank", "pics/scope/reticle", "pics/scope/vinette", "pics/scope/bullet",
	"pics/scope/arrows128_1", "pics/scope/arrows128_2", "pics/scope/arrows128_3",
	"pics/scope/arrows128_4", "pics/scope/big_arrow", "pics/scope/gauge", "pics/monitor/monitor",
	"pics/menus/status/ch1", "pics/menus/status/ch2", "pics/menus/status/ch3", "pics/menus/status/ch4",
	"pics/console/net", NULL
};

static struct {
	int wave, start;
	qboolean pressed, sent, pending;
} vote;

static void
HUD_ShopClose(void)
{
	if (shop.open && (shop.panel[0] || shop.fighter) && cls.state == ca_active && !CL_Demo_Playing())
	{
		char cmd[40];
		if (shop.fighter)
			Com_sprintf(cmd, sizeof(cmd), "cmd omfighter close %u\n", shop.fighter);
		else
			Com_sprintf(cmd, sizeof(cmd), "cmd ombuy close:%s\n", shop.panel);
		Cbuf_AddText(cmd);
	}
	shop.open = false;
}

void
HUD_RegisterMedia(void)
{
	int i;
	char name[MAX_QPATH];

	HUD_ShopClose();
	memset(&vote, 0, sizeof(vote));
	CL_Strings_RegisterMedia();

	for (i = 0; hud_pics[i]; i++)
	{
		D_RegisterPic(hud_pics[i]);
	}

	for (i = 0; i < 10; i++)
	{
		Com_sprintf(name, sizeof(name), "pics/interface2/no_%d", i);
		D_RegisterPic(name);
	}

	/* positions with the video size of this moment (SPEC-310 2) */
	for (i = 0; i < E_COUNT; i++)
	{
		elems[i].x = (int)((HUD_W() - elems[i].w) * elems[i].px / 100);
		elems[i].y = (int)((HUD_H() - elems[i].h) * elems[i].py / 100);
	}

	/* OpenMerc touch controls (cl_touch.c): the thumbs hold the bottom corners - the trays and the health bar go
	   to the top edge (the trays' 27 units of headroom for the opening lip are taken off) */
	if (Touch_HudTop())
	{
		elems[E_ITEM].y = elems[E_WEAPON].y = -27;
		elems[E_HEALTH].y = -8;
	}

	memset(trays, 0, sizeof(trays));
}

/* ---------------------------------------------------------------------
 * section 2.1: big digits
 * --------------------------------------------------------------------- */

static void
HUD_BigNumberRight(int x, int y, int value, int width)
{
	char buf[32], name[MAX_QPATH];
	int i;

	Com_sprintf(buf, sizeof(buf), "%*d", width, value);

	for (i = (int)strlen(buf) - 1; i >= 0; i--)
	{
		if ((buf[i] >= '0') && (buf[i] <= '9'))
		{
			x -= 18;
			Com_sprintf(name, sizeof(name), "pics/interface2/no_%c", buf[i]);
			D_ScaledPic(x, y, c_hudgreen, name);
		}
		else if (buf[i] == ' ')
		{
			x -= 18;
			D_ScaledPic(x, y, c_hudgreen, "pics/interface2/no_blank");
		}
		else
		{
			x -= 16;
		}
	}
}

/* ---------------------------------------------------------------------
 * section 2.3: sniper scope
 * --------------------------------------------------------------------- */

static void
HUD_DrawScope(int bullets, float fov)
{
	int W = HUD_W(), H = HUD_H();
	int cx = W / 2, cy = H / 2;
	int A = (int)(0.625f * W), B = (int)(0.6667f * H), C = (int)(0.2f * W), D = (int)(0.2667f * H);
	int E = (int)(0.1953f * W), F = (int)(0.2604f * H), G = (int)(0.003125f * W);
	int J = (int)(0.004167f * H), K = (int)(0.008333f * H);
	float z = (fov - 5) / 55.0f;
	char name[MAX_QPATH], txt[32];
	int k, m;

	if (SCR_AspectCorrect())
	{
		/* the same fractions of a 640x480 screen, with one scale (the vignette quadrants stay full-screen) */
		A = cx + SX(80);
		C = SX(128);
		E = SX(125);
		G = SX(2);
	}

	D_Stretch(cx - C, cy - 8, C, 16, c_hudgreen, "pics/scope/reticle", 0);
	D_Stretch(cx + C, cy - 8, -C, 16, c_hudgreen, "pics/scope/reticle", 0);
	D_Stretch(cx - 8, cy, 16, -D, c_hudgreen, "pics/scope/reticle", 1);
	D_Stretch(cx - 8, cy, 16, D, c_hudgreen, "pics/scope/reticle", 1);
	D_Fill(cx, cy, 1, 1, c_hudgreen);

	D_Stretch(0, 0, cx, cy, c_hudgreen, "pics/scope/vinette", 0);
	D_Stretch(W, 0, -cx, cy, c_hudgreen, "pics/scope/vinette", 0);
	D_Stretch(0, H, cx, -cy, c_hudgreen, "pics/scope/vinette", 0);
	D_Stretch(W, H, -cx, -cy, c_hudgreen, "pics/scope/vinette", 0);

	for (k = 0; k < bullets; k++)
	{
		D_Stretch(A + SX(160), B + ScaleY((2 - bullets) * 20 + 20 * k), SX(64), ScaleY(16),
				c_hudgreen, "pics/scope/bullet", 0);
	}

	m = 1 + (((int)(z * 100)) % 4 + 4) % 4;
	Com_sprintf(name, sizeof(name), "pics/scope/arrows128_%d", m);
	D_Stretch(cx - E, cy - F, C, D, c_hudgreen, name, 0);
	D_Stretch(cx - E, cy - K, C, D, c_hudgreen, name, 1);
	D_Stretch(cx, cy - J, E, F, c_hudgreen, name, 2);
	D_Stretch(cx - G, cy - F, C, D, c_hudgreen, name, 3);

	D_Stretch(cx - SX(7), cy - ScaleY(135), SX(16), ScaleY(32), c_hudgreen, "pics/scope/big_arrow", 0);
	D_Stretch(cx - SX(8), cy + ScaleY(102), SX(16), ScaleY(32), c_hudgreen, "pics/scope/big_arrow", 2);
	D_Stretch(cx - SX(134), cy - ScaleY(8), SX(32), ScaleY(16), c_hudgreen, "pics/scope/big_arrow", 1);
	D_Stretch(cx + SX(103), cy - ScaleY(7), SX(32), ScaleY(16), c_hudgreen, "pics/scope/big_arrow", 3);

	Com_sprintf(txt, sizeof(txt), "x %0.2d", (int)((1 - z) * 15 + 6));
	D_Text(cx - SX(300), cy - ScaleY(70) - 8, txt, c_hudgreen, &font_small);

	D_Stretch(cx - SX(290), cy + (int)((110 * z - 62) * H / 480), SX(26), ScaleY(12),
			c_hudgreen, "pics/scope/big_arrow", 3);
	D_Stretch(cx - SX(300), cy - ScaleY(64), SX(16), ScaleY(128), c_hudgreen, "pics/scope/gauge", 0);
}

/* ---------------------------------------------------------------------
 * section 2.4: item and weapon panels
 * --------------------------------------------------------------------- */

static void
HUD_UpdateTray(tray_t *t, int selection)
{
	float ft = cls.rframetime;

	if (!t->seen || (selection != t->last))
	{
		if (t->phase <= 0 || (t == &trays[0] && (selection == 10 || selection == 11)))
		{
			t->speed = 3;
			t->target = (float)M_PI / 2;
			t->hold = 2.5f;
		}

		t->seen = true;
		t->last = selection;
	}

	t->phase += ft * t->speed;

	if ((t->speed > 0) && (t->phase >= t->target))
	{
		t->phase = t->target;
		t->speed = 0;
	}
	else if ((t->speed < 0) && (t->phase <= t->target))
	{
		t->phase = t->target;
		t->speed = 0;
	}

	t->hold -= ft;

	if ((t->hold <= 0) && (t->speed >= 0) && (t->phase > 0))
	{
		t->speed = -3;
		t->target = 0;
	}
}

static void
HUD_DrawPanel(int which, int x, int y)
{
	static const int item_labels[8] = {5, 1, 0, 3, 4, 53, 54, 57};
	static const char *item_icons[9] = {NULL, "flash", "c4", "nightvision", "claymore", "medkit",
		"h_grenade", "flag", "c4"};
	static const int weapon_labels[13] = {12, 0, 2, 1, 7, 5, 4, 8, 3, 6, 10, 11, 9};
	const sofps_t *ps = PS();
	tray_t *t = &trays[which];
	int sel, count, l0, r0, labelx, iconx, countx, o;
	rgba_t closed = {255, 255, 255, 175};
	const unsigned char *countcol = c_hudgreen;
	const char *label;
	char buf[32], name[MAX_QPATH];

	if (which == 0)
	{
		sel = ps->stats[0];
		count = ps->stats[7];
		l0 = 128;
		r0 = 0;
		labelx = 17;
		iconx = 28;
		countx = 76;
		/* 8 is the tripmine. It keeps the plastid icon and is named LM, not a string-table entry. */
		if (sel == 8)
			label = "LM";
		else if (sel == 9)
			label = "SENTRY";
		else if (sel == 10)
			label = "WIRE";
		else if (sel == 11)
			label = "SANDBAGS";
		else
			label = CL_StringById((3 << 8) | item_labels[((sel >= 1) && (sel <= 7)) ? sel : 0]);
		if (sel >= 9 && sel <= 11)
		{
			static int lastCount;
			if (!t->seen || t->last != sel || lastCount != count)
				Com_DPrintf("KIT_TRAY %d x%d at %d\n", sel, count, cl.time);
			lastCount = count;
		}
	}
	else
	{
		sel = ps->stats[6];
		count = ps->stats[3];
		l0 = 0;
		r0 = 128;
		labelx = 49;
		iconx = 62;
		countx = 31;
		label = CL_StringById((2 << 8) | weapon_labels[((sel >= 1) && (sel <= 12)) ? sel : 0]);

		if ((count < 2) && ((cls.realtime % 1024) <= 512))
		{
			countcol = c_red;
		}
	}

	HUD_UpdateTray(t, sel);

	if ((t->phase == 0) && (t->speed == 0))
	{
		D_PicPart(x, y + 27, l0, 0, r0, 32, closed, "pics/interface2/frame_top2");
		D_PicPart(x, y + 28, l0, 0, r0, 64, closed, "pics/interface2/frame_bottom");
	}
	else
	{
		o = (int)(cosf(t->phase) * 27);
		D_PicPart(x, y + 27, l0, 0, r0, 32, c_white, "pics/interface2/frame_lip");
		D_PicPart(x, y + o, l0, 0, r0, 64, c_white, "pics/interface2/frame_top");

		{
			/* OpenMerc: a name longer than the tray's window (localized names, e.g. Russian) is moved
			   left so that it ends 2 units inside the screen instead of running off the right edge */
			int lx = x + labelx, w = HUD_TextWidth(label, 0), ly = y + o + 21;

			if ((which == 1) && (lx + w > HUD_W() - 2))
			{
				lx = HUD_W() - 2 - w;
			}

			/* OpenMerc: inside the left edge too, and where the trays stand at the top of the screen (the touch layout)
			   the opening tray's name would be above it: it is written under the tray instead (owner 15) */
			if (lx < 2)
			{
				lx = 2;
			}

			if (ly < 2)
			{
				ly = y + 94;
			}

			D_Text(lx, ly, label, c_hudgreen, &font_small);
		}
		D_PicPart(x, y + 28, l0, 0, r0, 64, c_white, "pics/interface2/frame_bottom");
	}

	if (which == 0)
	{
		if (sel == 9)
		{
			int u = x + iconx, v = y + 44;
			D_Fill(u + 4, v + 5, 21, 10, c_hudgreen);
			D_Fill(u + 25, v + 8, 12, 4, c_hudgreen);
			D_Fill(u + 13, v + 15, 4, 6, c_hudgreen);
			HUD_DrawLine(u + 4, v + 29, u + 15, v + 20, 3, c_hudgreen);
			HUD_DrawLine(u + 26, v + 29, u + 15, v + 20, 3, c_hudgreen);
		}
		else if (sel == 10)
		{
			int u = x + iconx, v = y + 44;
			D_Fill(u + 2, v + 3, 4, 27, c_hudgreen);
			D_Fill(u + 33, v + 3, 4, 27, c_hudgreen);
			for (int row = 0; row < 2; ++row)
			{
				int h = v + 9 + row * 12;
				D_Fill(u, h, 39, 2, c_hudgreen);
				for (int k = u + 11 + row * 4; k < u + 30; k += 9)
				{
					HUD_DrawLine(k - 3, h - 3, k + 3, h + 4, 2, c_hudgreen);
					HUD_DrawLine(k - 3, h + 4, k + 3, h - 3, 2, c_hudgreen);
				}
			}
		}
		else if (sel == 11)
		{
			int u = x + iconx, v = y + 48;
			for (int row = 0; row < 3; ++row)
			{
				int h = v + row * 9, n = row == 1 ? 3 : 2;
				for (int i = 0; i < n; ++i)
				{
					int a = u + (n == 2 ? 6 : 0) + i * 13;
					D_Fill(a + 2, h, 8, 7, c_hudgreen);
					D_Fill(a, h + 2, 12, 4, c_hudgreen);
				}
			}
		}
		else if ((sel >= 1) && (sel <= 8))
		{
			Com_sprintf(name, sizeof(name), "pics/interface2/item_%s", item_icons[sel]);
			D_PicPart(x + iconx + 1, y + 44, 0, 0, 39, 32, c_hudgreen, name);
		}
	}
	else
	{
		HUD_BigNumberRight(x + iconx + 39, y + 42, ps->stats[2], 2);
	}

	Com_sprintf(buf, sizeof(buf), "%d", count);
	D_Text(x + countx, y + 63, buf, countcol, &font_small);
}

/* ---------------------------------------------------------------------
 * section 2.5: health, armor, meter
 * --------------------------------------------------------------------- */

static int
HUD_BlinkAlpha(void)
{
	float f = (cls.realtime % 800) * 0.00375f;

	if (f < 1)
	{
		return 255;
	}

	if (f < 2)
	{
		return (int)(sinf((2 - f) * (float)M_PI / 2) * 255);
	}

	return -1;
}

static void
HUD_DrawHealth(int x, int y)
{
	const sofps_t *ps = PS();
	float h = ps->stats[1] / 100.0f, a = ps->stats[5] / 100.0f, m;
	rgba_t blink = {255, 255, 255, 150};
	int al;

	h = (h < 0) ? 0 : (h > 1) ? 1 : h;
	a = (a < 0) ? 0 : (a > 1) ? 1 : a;

	D_PicPart(x, y + 10, 3, 1, 158, 28, c_white, "pics/interface2/frame_health");
	D_PicPart(x + 26, y + 21, 2, 3, (int)(124 * h + 2), 12, c_white, "pics/interface2/health");

	if (a > 0)
	{
		D_PicPart(x + 16, y + 10, 57, 1, (int)(141 * a + 57), 13, c_white, "pics/interface2/armor");
	}

	if (h < 0.25f)
	{
		al = HUD_BlinkAlpha();

		if (al >= 0)
		{
			blink[3] = (byte)al;
			D_PicPart(x + 12, y + 19, 181, 10, 188, 17, blink, "pics/interface2/frame_health");
		}
	}

	if (ps->stats[8] & 0x200)
	{
		D_PicPart(x, y + 37, 3, 0, 155, 10, c_white, "pics/interface2/frame_stealth");
		m = ps->stats[11] / 100.0f;
		m = (m < 0) ? 0 : (m > 1) ? 1 : m;
		D_PicPart(x + 21, y + 40, 24, 19, (int)(115 * m + 24), 23, c_white, "pics/interface2/frame_stealth");

		if (ps->stats[11] > 99)
		{
			al = HUD_BlinkAlpha();

			if (al >= 0)
			{
				blink[3] = (byte)al;
				D_PicPart(x + 137, y + 40, 140, 19, 152, 24, blink, "pics/interface2/frame_stealth");
			}
		}
	}
}

/* ---------------------------------------------------------------------
 * sections 2.6 - 2.11
 * --------------------------------------------------------------------- */

void
HUD_SetCountdown(int seconds)
{
	hud_countdown = seconds;
}

static void
HUD_DrawCountdown(void)
{
	char buf[64];

	if (!hud_countdown)
	{
		return;
	}

	if (hud_countdown < 60)
	{
		Com_sprintf(buf, sizeof(buf), "Countdown : %d", hud_countdown);
	}
	else
	{
		Com_sprintf(buf, sizeof(buf), "Countdown : %d:%02d", hud_countdown / 60, hud_countdown % 60);
	}

	D_Text(HUD_W() / 2 - 300, HUD_H() / 2 - 78, buf, c_hudgreen, &font_title);
}

/* OpenMerc Survival: the server publishes the zone geometry once per level in
   configstring 3550. Keep this HUD-only for now: the server remains the sole
   authority for zone membership and penalties. */
static void
HUD_DrawSurvivalZone(void)
{
	const char *s = CL_SoF_ConfigString(3550);
	float x, y, z, radius, rx, ry, dx, dy, distance, boundary;
	int is_box;
	char text[96];
	rgba_t col;

	is_box = s && s[0] && sscanf(s, "box %f %f %f %f %f", &x, &y, &z, &rx, &ry) == 5;
	if (is_box) {
		if (rx <= 0 || ry <= 0)
			return;
		dx = fabsf(cl.refdef.vieworg[0] - x);
		dy = fabsf(cl.refdef.vieworg[1] - y);
		boundary = fminf(rx - dx, ry - dy);
		if (dx <= rx && dy <= ry) {
			memcpy(col, c_green, sizeof(col));
			Com_sprintf(text, sizeof(text), "DEFENSE ZONE: IN  boundary %.0f u", boundary);
		} else {
			memcpy(col, c_red, sizeof(col));
			Com_sprintf(text, sizeof(text), "DEFENSE ZONE: OUTSIDE  return %.0f u", -boundary);
		}
		D_Text((HUD_W() - D_TextWidth(text, &font_medium)) / 2, ScaleY(88), text, col, &font_medium);
		return;
	}
	if (!s || !s[0] || sscanf(s, "circle %f %f %f %f", &x, &y, &z, &radius) != 4 || radius <= 0)
		return;

	dx = cl.refdef.vieworg[0] - x;
	dy = cl.refdef.vieworg[1] - y;
	distance = sqrtf(dx * dx + dy * dy);
	boundary = fabsf(radius - distance);
	if (distance <= radius) {
		memcpy(col, c_green, sizeof(col));
		Com_sprintf(text, sizeof(text), "DEFENSE ZONE: IN  boundary %.0f u", boundary);
	} else {
		memcpy(col, c_red, sizeof(col));
		Com_sprintf(text, sizeof(text), "DEFENSE ZONE: OUTSIDE  return %.0f u", boundary);
	}
	D_Text((HUD_W() - D_TextWidth(text, &font_medium)) / 2, ScaleY(88), text, col, &font_medium);
}

static qboolean
HUD_FighterAttack(int key)
{
	const char *bind = keybindings[key];
	return bind && (!Q_stricmp(bind, "+attack") || !Q_stricmp(bind, "+altattack"));
}

/* Serial, role, skill slot (zero for role choice), three offers and squad counts.
 * Validate the entire private message before replacing an open panel. */
static void
HUD_FighterOpen(const char *s)
{
	unsigned data[9] = {0};
	int i;
	for (i = 0; i < 9; ++i)
	{
		if (*s++ != ' ' || *s < '0' || *s > '9')
			return;
		while (*s >= '0' && *s <= '9')
		{
			unsigned digit = *s++ - '0';
			if (data[i] > (UINT_MAX - digit) / 10)
				return;
			data[i] = data[i] * 10 + digit;
		}
	}
	if (strcmp(s, "\n") || !data[0] || data[1] > 3 || data[2] > 3 ||
	    data[3] == data[4] || data[3] == data[5] || data[4] == data[5] || CL_Demo_Playing())
		return;
	for (i = 3; i < 6; ++i)
		if (!data[i] || data[i] > (data[2] ? 5 : 3))
			return;

	if (!shop.fighter)
		HUD_ShopClose();
	memset(&shop, 0, sizeof(shop));
	shop.open = true;
	shop.fighter = data[0];
	shop.role = data[1];
	shop.slot = data[2];
	memcpy(shop.ids, data + 3, sizeof(shop.ids));
	memcpy(shop.squad, data + 6, sizeof(shop.squad));
	/* Stop fire held before the response. Key_EventEx suppresses repeats until release. */
	for (i = 1; i < K_LAST; ++i)
		if (keydown[i] && HUD_FighterAttack(i))
		{
			Cbuf_AddText("-attack\n-altattack\n");
			break;
		}
	Com_DPrintf("FIGHTER_UI open %u role %u slot %u ids %u %u %u\n", shop.fighter,
	            shop.role, shop.slot, shop.ids[0], shop.ids[1], shop.ids[2]);
}

/* A private response to Use, never a global configstring. Only accept
 * short, plain offer identifiers; no server text is executed as a command. */
qboolean
HUD_ShopPrint(const char *s)
{
	int tab, used, n = 0;
	shop_entry_t entry;
	if (!strncmp(s, "@fighter1 ", 10))
	{
		HUD_FighterOpen(s + 9);
		return true;
	}
	if (!strncmp(s, "@fighterend ", 12))
	{
		/* A console confirmation need not have visited HUD_ShopKey. */
		char expected[16];
		Com_sprintf(expected, sizeof(expected), "%u\n", shop.fighter);
		if (shop.open && shop.fighter && !strcmp(s + 12, expected))
		{
			Com_DPrintf("FIGHTER_UI acknowledged %u\n", shop.fighter);
			shop.open = false;
		}
		return true;
	}
	if (shop.open && !strncmp(s, "SHOP: ", 6))
	{
		Q_strlcpy(shop.receipt, s + 6, sizeof(shop.receipt));
		shop.receipt[strcspn(shop.receipt, "\r\n")] = 0;
	}
	if (!shop_ui || !shop_ui->value || strncmp(s, "@shop1 ", 7))
		return false;
	if (shop.fighter)
		HUD_ShopClose();
	memset(&shop, 0, sizeof(shop));
	if (sscanf(s + 7, "%6d %6d %6d%n", &shop.base[0], &shop.base[1], &shop.base[2], &used) != 3)
		return true;
	s += 7 + used;
	if (sscanf(s, " wait:%10[0-9]%n", shop.panel, &used) == 1)
	{
		s += used;
		if (!strncmp(s, " fighter:1 ", 11))
		{
			shop.fighter_link = true;
			s += 10;
		}
	}
	while (*s == ' ')
	{
		if (sscanf(s, " %1d:%15[a-z0-9]:%4d:%5d%n", &tab, entry.key, &entry.units, &entry.price, &used) != 4 ||
		    tab < 0 || tab >= 4 || shop.counts[tab] >= 16 || entry.units <= 0 || entry.price <= 0)
			return true;
		shop.entries[tab][shop.counts[tab]++] = entry;
		n++;
		s += used;
	}
	if (strcmp(s, "\n") || !shop.counts[0] || !shop.counts[1] || !shop.counts[2] || !shop.counts[3])
		return true;
	shop.open = true;
	Com_DPrintf("SHOP_UI open %d offers\n", n);
	return true;
}

static qboolean
HUD_ShopActive(void)
{
	int i, seconds;
	float distance = 0;
	const char *wave;
	if (!shop.open)
		return false;
	wave = CL_SoF_ConfigString(3551);
	for (i = 0; !shop.fighter && i < 3; ++i)
	{
		float d = cl.frame.playerstate.pmove.origin[i] * 0.125f - shop.base[i];
		distance += d * d;
	}
	if (!HUD_Active() || !scr_interface->value || (!shop.fighter && !shop_ui->value) || CL_Demo_Playing() ||
	    PS()->stats[1] <= 0 || !wave || sscanf(wave, "%*d %*d %d", &seconds) != 1 || seconds <= 0 ||
	    distance > 98 * 98) /* allow for quantized anchor; server enforces exact range */
	{
		HUD_ShopClose();
		Com_DPrintf("%s close inactive\n", shop.fighter ? "FIGHTER_UI" : "SHOP_UI");
	}
	return shop.open;
}

qboolean
HUD_ShopKey(int key)
{
	int count;
	char cmd[40];
	qboolean fighter = shop.open && shop.fighter;
	if (!HUD_ShopActive())
		return fighter && (key == K_MOUSE1 || key == K_ENTER || key == K_KP_ENTER || HUD_FighterAttack(key));
	if (shop.fighter_link && key == 'F')
	{
		HUD_ShopClose();
		Cbuf_AddText("cmd omfighter\n");
		Com_DPrintf("SHOP_UI fighter\n");
		return true;
	}
	if (fighter && key == K_MOUSE1)
		key = K_ENTER;
	if (!fighter && key == K_TAB && shop_tab->value)
		key = K_RIGHTARROW;
	count = fighter ? 3 : shop.counts[shop.tab];
	if (!fighter && key == 'B' && shop.tab == 3 && count == 3 && shop.row > 0)
	{
		const char *kit = shop.entries[3][shop.row].key;
		if (!strcmp(kit, "wire") || !strcmp(kit, "bags"))
		{
			Com_sprintf(cmd, sizeof(cmd), "cmd ombuild %s\n", kit);
			HUD_ShopClose();
			Cbuf_AddText(cmd);
			return true;
		}
	}
	switch (key)
	{
		case K_ESCAPE:
			HUD_ShopClose();
			Com_DPrintf("%s close escape\n", fighter ? "FIGHTER_UI" : "SHOP_UI");
			return true;
		case K_LEFTARROW: case K_RIGHTARROW:
			if (fighter)
				return true;
			shop.tab = (shop.tab + (key == K_LEFTARROW ? 3 : 1)) % 4;
			shop.row = 0;
			break;
		case K_UPARROW: case K_MWHEELUP:
			shop.row = (shop.row + count - 1) % count;
			break;
		case K_DOWNARROW: case K_MWHEELDOWN:
			shop.row = (shop.row + 1) % count;
			break;
		case K_ENTER: case K_KP_ENTER:
			if (fighter)
			{
				Com_sprintf(cmd, sizeof(cmd), "cmd omfighter %u %u\n", shop.fighter, shop.ids[shop.row]);
				Com_DPrintf("FIGHTER_UI confirm %u id %u\n", shop.fighter, shop.ids[shop.row]);
				shop.open = false; /* confirmation releases the server wait itself */
				Cbuf_AddText(cmd);
				return true;
			}
			Com_sprintf(cmd, sizeof(cmd), "cmd ombuy %s\n", shop.entries[shop.tab][shop.row].key);
			Cbuf_AddText(cmd);
			return true;
		default:
			return fighter && HUD_FighterAttack(key);
	}
	if (fighter)
	{
		Com_DPrintf("FIGHTER_UI select %u id %u\n", shop.fighter, shop.ids[shop.row]);
		return true;
	}
	shop.receipt[0] = 0;
	Com_DPrintf("SHOP_UI select %d %s\n", shop.tab, shop.entries[shop.tab][shop.row].key);
	return true;
}

static const char *HUD_KeyName(int k);

static const char *
HUD_BuildKey(const char *cmd)
{
	for (int k = 0; k < K_LAST; ++k)
		if (keybindings[k] && !Q_stricmp(keybindings[k], cmd))
			return HUD_KeyName(k);
	return cmd;
}

static void
HUD_DrawShop(void)
{
	static const char *tabs[] = {"WEAPONS", "AMMO", "EQUIPMENT", "PROTECTION"};
	static const struct { const char *key, *label; } names[] = {
		{"smg", "SUBMACHINE GUN"}, {"rifle", "ASSAULT RIFLE"}, {"sniper", "SNIPER RIFLE"},
		{"mg", "MACHINE GUN"}, {"rocket", "ROCKET LAUNCHER"}, {"flame", "FLAMETHROWER"},
		{"44", ".44 MAGNUM"}, {"556", "5.56 MM"}, {"flash", "FLASH GRENADE"},
		{"goggles", "NIGHT VISION"}, {"sentry", "SENTRY GUN"}, {"armor", "BODY ARMOR"},
		{"wire", "BARBED WIRE"}, {"bags", "SANDBAGS"}, {NULL, NULL}
	};
	static const rgba_t ink = {13, 21, 25, 249}, strip = {29, 43, 49, 255}, mint = {103, 235, 190, 255};
	static const rgba_t gold = {255, 206, 107, 255}, muted = {162, 182, 188, 255};
	char buf[64];
	int i, x, y, w, h, line, first, count, wallet;
	if (!HUD_ShopActive() || cls.key_dest != key_game)
		return;
	w = HUD_W() < 524 ? HUD_W() - 24 : 500;
	line = D_FontHeight(&font_medium) + 9;
	h = line * 10 + 22;
	x = (HUD_W() - w) / 2;
	y = (HUD_H() - h) / 2;
	count = shop.counts[shop.tab];
	wallet = (unsigned short)PS()->stats[11];
	D_Fill(x, y, w, h, ink);
	D_Fill(x, y, w, 3, mint);
	if (shop.fighter)
	{
		static const struct { const char *name, *detail; } choices[] = {
			{"", ""},
			{"ENGINEER", "Repair sentries. Carry 6. Pay $300 instead of $400."},
			{"SAPPER", "+10 grenades and +25 LM after each wave."},
			{"MEDIC", "Use the injector to heal allies or yourself."},
			{"GUNSMITH", "Reload time -20%."},
			{"SCAVENGER", "+20% cash for your own kills."},
			{"ASSAULT", "Weapon kick -20%."},
			{"SURVIVOR", "+20 maximum HP."},
			{"QUARTERMASTER", "+25% reserve ammo capacity."}
		};
		if (shop.slot)
			Com_sprintf(buf, sizeof(buf), "FIGHTER / SKILL %u OF 3", shop.slot);
		else
			Q_strlcpy(buf, "FIGHTER / CHOOSE A ROLE", sizeof(buf));
		D_Text(x + 14, y + 10, buf, mint, &font_medium);
		D_Text(x + w - 14 - D_TextWidth("FREE", &font_medium), y + 10, "FREE", gold, &font_medium);
		y += line + 10;
		if (shop.slot)
			Com_sprintf(buf, sizeof(buf), "ROLE: %s", choices[shop.role].name);
		else
			Q_strlcpy(buf, shop.squad[2] ? "One role for this match. Duplicates allowed." :
			          "No medic in squad. Any role is available.", sizeof(buf));
		D_Text(x + 16, y + 3, buf, muted, &font_small);
		y += line;
		for (i = 0; i < 3; ++i, y += 2 * line)
		{
			unsigned id = shop.ids[i] + (shop.slot ? 3 : 0);
			if (i == shop.row)
			{
				D_Fill(x + 8, y, w - 16, 2 * line - 2, strip);
				D_Fill(x + 8, y, 3, 2 * line - 2, gold);
			}
			D_Text(x + 20, y + 4, choices[id].name, i == shop.row ? gold : c_white, &font_medium);
			if (!shop.slot)
			{
				Com_sprintf(buf, sizeof(buf), "IN SQUAD: %u", shop.squad[id - 1]);
				D_Text(x + w - 20 - D_TextWidth(buf, &font_small), y + 4, buf, muted, &font_small);
			}
			D_Text(x + 20, y + line + 2, choices[id].detail, muted, &font_small);
		}
		D_Fill(x, y, w, 1, strip);
		D_Text(x + 16, y + 5, "UP/DOWN or WHEEL   Select", muted, &font_small);
		D_Text(x + 16, y + line + 5, "ENTER or MOUSE1   Confirm     ESC   Later", mint, &font_small);
		return;
	}
	D_Text(x + 14, y + 10, "SUPPLY STATION", mint, &font_medium);
	Com_sprintf(buf, sizeof(buf), "CREDITS   $%d", wallet);
	D_Text(x + w - 14 - D_TextWidth(buf, &font_medium), y + 10, buf, gold, &font_medium);
	y += line + 10;
	for (i = 0; i < 4; i++)
	{
		int tx = x + i * w / 4;
		D_Fill(tx, y, w / 4 - 1, line, i == shop.tab ? mint : strip);
		D_Text(tx + (w / 4 - D_TextWidth(tabs[i], &font_medium)) / 2, y + 4,
		       tabs[i], i == shop.tab ? ink : muted, &font_medium);
	}
	y += line + 4;
	first = shop.row - 2;
	if (first > count - 6)
		first = count - 6;
	if (first < 0)
		first = 0;
	for (i = first; i < first + 6 && i < count; ++i)
	{
		const shop_entry_t *e = &shop.entries[shop.tab][i];
		int j;
		int top = y + (i - first) * line;
		if (i == shop.row)
		{
			D_Fill(x + 8, top, w - 16, line - 1, strip);
			D_Fill(x + 8, top, 3, line - 1, gold);
		}
		Com_sprintf(buf, sizeof(buf), "%02d", i + 1);
		D_Text(x + 20, top + 4, buf, muted, &font_medium);
		Q_strlcpy(buf, e->key, sizeof(buf));
		Q_strupr(buf);
		for (j = 0; names[j].key; ++j)
			if (!strcmp(names[j].key, e->key) && D_TextWidth(names[j].label, &font_medium) < w - 220)
				Q_strlcpy(buf, names[j].label, sizeof(buf));
		D_Text(x + 56, top + 4, buf, i == shop.row ? gold : c_white, &font_medium);
		Com_sprintf(buf, sizeof(buf), "x%d", e->units);
		D_Text(x + w - 154, top + 4, buf, muted, &font_medium);
		if (e->price == 300 && !strcmp(e->key, "sentry"))
			Q_strlcpy(buf, "$400->$300", sizeof(buf));
		else
			Com_sprintf(buf, sizeof(buf), "$%d", e->price);
		D_Text(x + w - 20 - D_TextWidth(buf, &font_medium), top + 4, buf,
		       e->price <= wallet ? mint : muted, &font_medium);
	}
	if (shop.tab == 3 && count == 3 && shop.row > 0)
	{
		char place[32];
		Q_strlcpy(place, HUD_BuildKey("+attack"), sizeof(place));
		Com_sprintf(buf, sizeof(buf), "B  Preview     %s  Place     %s  Turn", place, HUD_BuildKey("+altattack"));
		D_Text(x + 20, y + 4 * line, buf, mint, &font_small);
		if (PS()->stats[0] == 10 || PS()->stats[0] == 11)
		{
			char prev[32], next[32];
			Q_strlcpy(prev, HUD_BuildKey("itemprev"), sizeof(prev));
			Q_strlcpy(next, HUD_BuildKey("itemnext"), sizeof(next));
			Com_sprintf(buf, sizeof(buf), "After shop:  %s %s  Select    %s  Preview / cancel", prev, next, HUD_BuildKey("itemuse"));
		}
		else
			Com_sprintf(buf, sizeof(buf), "%s   Preview / cancel", HUD_BuildKey(shop.row == 1 ? "cmd ombuild wire" : "cmd ombuild bags"));
		D_Text(x + 20, y + 5 * line, buf, muted, &font_small);
	}
	else if (shop.tab == 3 && (count == 1 || count == 3))
	{
		int armor = PS()->stats[5], step = (w - 40) / 10;
		int top = y + (count + 1) * line;
		Com_sprintf(buf, sizeof(buf), "ARMOR EQUIPPED    %d / 100", armor);
		D_Text(x + 20, top + 5, buf, muted, &font_medium);
		for (i = 0; i < 10; ++i)
		{
			int points = armor - 10 * i;
			D_Fill(x + 20 + i * step, top + line + 6, step - 3, 9, strip);
			if (points > 0)
				D_Fill(x + 20 + i * step, top + line + 6, (step - 3) * (points > 10 ? 10 : points) / 10, 9, mint);
		}
	}
	y += line * 6;
	Com_sprintf(buf, sizeof(buf), "%02d / %02d", shop.row + 1, count);
	D_Text(x + w - 16 - D_TextWidth(buf, &font_small), y + 4, buf, muted, &font_small);
	D_Text(x + 16, y + 4, shop.receipt, gold, &font_small);
	D_Fill(x, y + line, w, 1, strip);
	if (shop.fighter_link)
	{
		D_Text(x + 16, y + line + 5, shop_tab->value ?
		       "TAB / LEFT/RIGHT   UP/DOWN   ENTER Buy   F FIGHTER   ESC" :
		       "LEFT/RIGHT   UP/DOWN   ENTER Buy   F FIGHTER   ESC", mint, &font_small);
		return;
	}
	D_Text(x + 16, y + line + 5, shop_tab->value ?
	       "TAB or LEFT/RIGHT    UP/DOWN  Item    ENTER  Buy    ESC  Close" :
	       "LEFT/RIGHT  Tab    UP/DOWN  Item    ENTER  Buy    ESC  Close", mint, &font_small);
}

static const char *const fighter_roles[] = {"", "ENGINEER", "SAPPER", "MEDIC"};

/* Optional wave suffix: two role bits plus a pending choice bit per slot. */
static int
HUD_FighterState(int slot)
{
	const char *wave = CL_SoF_ConfigString(3551);
	const char *p = wave ? strstr(wave, " f:") : NULL;
	if (!p && wave) p = strstr(wave, " r:");
	if (!p || slot < 0 || slot >= 34 || (size_t)slot >= strlen(p + 3))
		return 0;
	return p[3 + slot] >= 'a' && p[3 + slot] <= 'x' ? (p[3 + slot] - 'a') & 7 : 0;
}

static void
HUD_SendVote(const char *action)
{
	char cmd[48];
	Com_sprintf(cmd, sizeof(cmd), "cmd omready %d %s\n", vote.wave, action);
	Cbuf_AddText(cmd);
	vote.sent = true;
	vote.pending = !strcmp(action, "confirm");
}

/* Capture just this press, including its release if the wave starts under the key. */
qboolean
HUD_WaveKey(qboolean down)
{
	if (!down)
	{
		if (!vote.pressed) return false;
		if (!vote.sent && cls.state == ca_active)
			HUD_SendVote(cls.key_dest == key_game && cl.time - vote.start >= 2000 ? "confirm" : "cancel");
		vote.pressed = false;
		return true;
	}
	if (cls.state != ca_active || cls.key_dest != key_game || CL_Demo_Playing()) return false;
	const char *s = CL_SoF_ConfigString(3551), *r = strstr(s, " r:");
	int wave;
	if (!r || sscanf(s, "%d", &wave) != 1 || cl.playernum < 0 || (size_t)cl.playernum >= strlen(r + 3))
		return false;
	char state = r[3 + cl.playernum];
	if (state < 'i' || state > 'x') return false;
	vote.pressed = true;
	vote.start = cl.time;
	vote.wave = wave;
	if (state < 'q') HUD_SendVote("begin");
	vote.sent = state >= 'q';
	return true;
}

static void
HUD_DrawWaveVote(const char *roster, int wave, int top)
{
	static const rgba_t panel = {13, 21, 25, 225}, mint = {103, 235, 190, 255};
	static const rgba_t amber = {255, 206, 107, 255}, track = {55, 71, 77, 255};
	static int lastWave, lastReady, lastTotal;
	int total = 0, ready = 0, local = 0, held = 0;
	int line = D_FontHeight(&font_small) + 5, width = 186, x = 10;
	char text[64];
	for (int i = 0; i < 34 && roster[i]; ++i)
	{
		if (roster[i] < 'i' || roster[i] > 'x') continue;
		++total;
		if (roster[i] >= 'q') ++ready;
		if (i == cl.playernum) local = roster[i] >= 'q' ? 2 : 1;
	}
	if (vote.pressed && !vote.sent)
	{
		if (vote.wave != wave || !keydown[K_F1] || cls.key_dest != key_game || local != 1)
			HUD_SendVote("cancel");
		else if (cl.time - vote.start >= 2000)
			HUD_SendVote("confirm");
		else held = cl.time - vote.start;
	}
	/* Keep the completed bar until the next authoritative roster arrives. */
	if (vote.wave != wave || local != 1) vote.pending = false;
	if (vote.pending) held = 2000;
	if (!total || shop.open) return;
	if (lastWave != wave || lastReady != ready || lastTotal != total)
	{
		Com_DPrintf("VOTE_UI wave %d ready %d/%d slot %d\n", wave, ready, total, cl.playernum + 1);
		lastWave = wave; lastReady = ready; lastTotal = total;
	}
	int rows = (HUD_H() - top - 110) / line - 2;
	if (rows < 1) rows = 1;
	int cols = (total + rows - 1) / rows;
	if (width * cols > HUD_W() - 20) width = (HUD_W() - 20) / cols;
	if (rows > total) rows = total;
	D_Fill(x, top, width * cols, (rows + 1) * line + 8, panel);
	Com_sprintf(text, sizeof(text), "%s   %d/%d", local == 1 ? "HOLD F1  2s" : "READY", ready, total);
	D_Text(x + 7, top + 3, text, local == 1 ? amber : mint, &font_small);
	D_Fill(x + 5, top + line + 1, width * cols - 10, 3, track);
	if (held > 0 || local == 2)
		D_Fill(x + 5, top + line + 1, (width * cols - 10) * (local == 2 ? 2000 : held) / 2000, 3, mint);
	for (int i = 0, n = 0; i < 34 && roster[i]; ++i)
	{
		if (roster[i] < 'i' || roster[i] > 'x') continue;
		int left = x + n / rows * width, y = top + (n % rows + 1) * line + 6;
		qboolean done = roster[i] >= 'q';
		const char *status = done ? "READY" : "WAIT";
		int w = D_TextWidth(status, &font_small);
		HUD_PlayerField(i, 0, text, sizeof(text));
		if (!text[0]) Com_sprintf(text, sizeof(text), "#%d", i + 1);
		while (*text && D_TextWidth(text, &font_small) > width - w - 22) text[strlen(text)-1] = 0;
		if (i == cl.playernum) D_Fill(left, y, 3, line - 4, c_white);
		D_Text(left + 7, y, text, c_white, &font_small);
		D_Text(left + width - w - 7, y, status, done ? mint : amber, &font_small);
		++n;
	}
}

/* A holstered Survival tool replaces clip capacity, not ammo or health.
   The server owns the contact clock; do not extrapolate a successful hit. */
static void
HUD_DrawFighterTool(const sofps_t *ps)
{
	static const rgba_t panel = {12, 15, 18, 228}, track = {62, 73, 77, 255};
	static const rgba_t mint = {113, 232, 186, 255}, gold = {255, 213, 125, 255};
	static int last;
	int data = (unsigned short)ps->stats[4], value = data & 127, state = (data >> 7) & 255;
	int wrench = state >= 131, step = 0, target = 0, x, y, w, h;
	const unsigned char *accent = wrench ? gold : mint;
	char title[64], hint[64];

	if (!(data & 0x8000) || value > 100 || state > 136 || ps->remote_type || ps->spectated ||
	    ps->stats[1] <= 0 || (ps->stats[9] & 1) || shop.open || CL_Demo_Playing() ||
	    (HUD_FighterState(cl.playernum) & 3) != (wrench ? 1 : 3))
	{
		if (last) Com_DPrintf("TOOL_HUD off value 0 target 0 step 0\n");
		last = 0;
		return;
	}
	if (wrench)
	{
		step = state - 131;
		if (value) Com_sprintf(title, sizeof(title), "WRENCH    SENTRY  %d / 100", value);
		else Q_strlcpy(title, "WRENCH", sizeof(title));
		Q_strlcpy(hint, !value ? "AIM AT A SENTRY" : value == 100 ? "FULL DURABILITY" :
		          step ? "REPAIRING" : "HOLD FIRE TO REPAIR", sizeof(hint));
	}
	else
	{
		if (state >= 123) step = 1 + (state - 123) % 4;
		else target = state;
		if (value == 100) Q_strlcpy(title, "INJECTOR    100 / 100", sizeof(title));
		else Com_sprintf(title, sizeof(title), "INJECTOR   %d / 100    SELF IN %ds", value, (104 - value) / 5);
		if (step) Q_strlcpy(hint, state >= 127 ? "INJECTING SELF" : "INJECTING ALLY", sizeof(hint));
		else if (target == 122) Q_strlcpy(hint, "ALLY  /  HEALING", sizeof(hint));
		else if (target == 121) Q_strlcpy(hint, "ALLY  /  FULL HEALTH", sizeof(hint));
		else if (target) Com_sprintf(hint, sizeof(hint), "ALLY  %d HP    %s", target,
		                             value >= 50 ? "FIRE TO HEAL" : "RECHARGING");
		else Q_strlcpy(hint, value >= 50 ? "AIM AT ALLY: 50    ALT: SELF 100" : "RECHARGING", sizeof(hint));
	}
	if (last != data)
		Com_DPrintf("TOOL_HUD %s value %d target %d step %d\n", wrench ? "wrench" : "injector", value, target, step);
	last = data;
	w = 264;
	h = D_FontHeight(&font_small);
	x = (HUD_W() - w) / 2;
	y = HUD_H() - 96 - 2 * h - 22;
	D_Fill(x, y, w, 2 * h + 22, panel);
	D_Text(x + 10, y + 4, title, accent, &font_small);
	D_Text(x + 10, y + h + 14, hint, c_white, &font_small);
	D_Fill(x + 10, y + h + 6, w - 20, 5, track);
	if (value) D_Fill(x + 10, y + h + 6, (w - 20) * value / 100, 5, accent);
	if (!wrench) D_Fill(x + w / 2 - 1, y + h + 5, 2, 7, panel);
	if (step) D_Fill(x, y + 2 * h + 20, w * step / (wrench ? 5 : 4), 2, c_white);
}

/* Configstring 3551: wave, remaining (including queued), optional preparation
   seconds and early-start flag. The wallet is per player, not per server. */
static void
HUD_DrawSurvivalWave(void)
{
	const char *s = CL_SoF_ConfigString(3551);
	int wave, left, seconds, ready, fields;
	char text[96];

	if (!s || !s[0])
		return;
	fields = sscanf(s, "%d %d %d %d", &wave, &left, &seconds, &ready);
	if (fields == 4 && wave > 0 && wave < 1000000 && seconds >= 0)
	{
		static const rgba_t panel = {12, 15, 18, 218}, line = {116, 123, 123, 150};
		static const rgba_t attack = {255, 115, 78, 255}, clear = {113, 232, 186, 255};
		static const rgba_t cash = {255, 213, 125, 255};
		const unsigned char *accent = seconds ? clear : attack;
		char phase[48], wallet[16];
		int a, b, w, x, y = 10, h = D_FontHeight(&font_medium) + 10;

		Com_sprintf(phase, sizeof(phase), "WAVE %d%s", wave, seconds ? " CLEARED" : "");
		if (seconds)
			Com_sprintf(text, sizeof(text), "%s %d   %02d:%02d", ready ? "READY FOR" : "NEXT WAVE",
			            wave + 1, seconds / 60, seconds % 60);
		else
			Com_sprintf(text, sizeof(text), "ZOMBIES LEFT   %d", left);
		Com_sprintf(wallet, sizeof(wallet), "$%u", (unsigned)(unsigned short)PS()->stats[11]);
		a = D_TextWidth(phase, &font_medium) + 24;
		b = D_TextWidth(text, &font_medium) + 24;
		w = a + b + D_TextWidth(wallet, &font_medium) + 24;
		x = (HUD_W() - w) / 2;
		D_Fill(x, y, w, h, panel);
		D_Fill(x, y, 3, h, accent);
		D_Fill(x + a, y + 5, 1, h - 10, line);
		D_Fill(x + a + b, y + 5, 1, h - 10, line);
		D_Text(x + 12, y + 5, phase, accent, &font_medium);
		D_Text(x + a + 12, y + 5, text, c_white, &font_medium);
		D_Text(x + a + b + 12, y + 5, wallet, cash, &font_medium);
		const char *roster = seconds ? strstr(s, " r:") : NULL;
		if (roster) HUD_DrawWaveVote(roster + 3, wave, y + 3 * (h + 2));
		else { vote.pending = false; vote.sent = true; }
		if (seconds && !shop.open && PS()->stats[1] > 0)
		{
			int state = HUD_FighterState(cl.playernum);
			if (state)
			{
				int k;
				const char *cmd = state & 4 ? "cmd omfighter" : "cmd omtool";
				for (k = 0; k < K_LAST; ++k)
					if (keybindings[k] && !Q_stricmp(keybindings[k], cmd))
						break;
				Com_sprintf(text, sizeof(text), "%s   [%s]  %s", fighter_roles[state & 3],
				            k < K_LAST ? HUD_KeyName(k) : cmd, state & 4 ?
				            (state & 3 ? "FREE SKILL" : "CHOOSE ROLE") :
				            (state == 1 ? "WRENCH" : state == 2 ? "POUCH" : "INJECTOR"));
				w = D_TextWidth(text, &font_small) + 24;
				x = (HUD_W() - w) / 2;
				D_Fill(x, y + h + 2, w, h, panel);
				D_Text(x + 12, y + h + 7, text, state & 4 ? cash : clear, &font_small);
			}
		}
		const char *event = CL_SoF_ConfigString(3553);
		int stage, release;
		if (!shop.open && *event && sscanf(event, "mist %d %d", &stage, &release) == 2 && !release)
		{
			static const unsigned char haze[] = {188, 219, 232, 255};
			const char *cue = stage ? "FOG   /   SHORT SIGHT" : "NEXT: FOG   /   MOVE GUNS CLOSER";
			int top = y + h + 2;
			if (seconds && PS()->stats[1] > 0 && HUD_FighterState(cl.playernum)) top += h + 2;
			w = D_TextWidth(cue, &font_small) + 36;
			x = (HUD_W() - w) / 2;
			D_Fill(x, top, w, h, panel);
			D_Fill(x + 7, top + h/2 - 4, 11, 1, haze);
			D_Fill(x + 5, top + h/2, 10, 1, haze);
			D_Fill(x + 8, top + h/2 + 4, 9, 1, haze);
			D_Text(x + 24, top + 5, cue, haze, &font_small);
		}
		if (!shop.open && *event && sscanf(event, "night %d", &stage) == 1 && stage >= 1 && stage <= 5)
		{
			static const char *const cues[] = {"", "NEXT: BLOOD NIGHT   /   TWO ATTACKS",
				"BLOOD NIGHT   /   FIRST PACK", "BLOOD NIGHT   /   FIRST PACK",
				"!   SECOND PACK HEARD", "BLOOD NIGHT   /   SECOND PACK"};
			const unsigned char *color = stage == 4 ? attack : cash;
			int top = y + h + 2;
			if (seconds && PS()->stats[1] > 0 && HUD_FighterState(cl.playernum)) top += h + 2;
			w = D_TextWidth(cues[stage], &font_small) + 24;
			x = (HUD_W() - w) / 2;
			D_Fill(x, top, w, h, panel);
			D_Fill(x, top, 3, h, color);
			D_Text(x + 12, top + 5, cues[stage], color, &font_small);
		}
		event = CL_SoF_ConfigString(3554);
		int side;
		if (!shop.open && *event && sscanf(event, "radio %d %d", &stage, &side) == 2 &&
		    stage >= 1 && stage <= 3 && (side == -1 || side == 1))
		{
			float dx = (side < 0 ? -175 : 370) - cl.refdef.vieworg[0];
			float dy = (side < 0 ? 2075 : 2150) - cl.refdef.vieworg[1];
			float angle = atan2f(dy, dx) - cl.refdef.viewangles[YAW] * ((float)M_PI / 180.0f);
			const char *dir = cosf(angle) > 0.707f ? "AHEAD" : cosf(angle) < -0.707f ? "BEHIND" :
			                  sinf(angle) > 0 ? "LEFT" : "RIGHT";
			const unsigned char *color = stage == 3 ? attack : cash;
			int top = y + h + 2;
			if (seconds && PS()->stats[1] > 0 && HUD_FighterState(cl.playernum)) top += h + 2;
			Com_sprintf(text, sizeof(text), "%s   /   %s   /   %s", stage == 3 ? "UPDATE" : "RADIO",
			            side < 0 ? "WEST STAIRS" : "EAST GALLERY", dx*dx + dy*dy < 80*80 ? "HERE" : dir);
			w = D_TextWidth(text, &font_small) + 40;
			x = (HUD_W() - w) / 2;
			D_Fill(x, top, w, h, panel);
			for (int i = 0; i < 3; ++i)
				D_Fill(x + 9 + 4*i, top + h/2 + 1 - 4*i, 2, 5 + 4*i, color);
			D_Text(x + 28, top + 5, text, color, &font_small);
		}
		return;
	}
	if (fields != 2)
		return;
	Com_sprintf(text, sizeof(text), "WAVE %d    ZOMBIES LEFT %d", wave, left);
	D_Text((HUD_W() - D_TextWidth(text, &font_medium)) / 2, ScaleY(88), text, c_red, &font_medium);
	/* Legacy two-field layout. */
	{
		int money = (unsigned short)PS()->stats[11];
		if (money > 0) {
			Com_sprintf(text, sizeof(text), "$%d", money);
			D_Text((HUD_W() - D_TextWidth(text, &font_medium)) / 2, ScaleY(104), text, c_green,
			       &font_medium);
		}
	}
}

static void
HUD_CentredText(int y, const char *s, const unsigned char *c, const om_fontref_t *f)
{
	D_Text((HUD_W() - D_TextWidth(s, f)) / 2, y, s, c, f);
}

/* OpenMerc: the large pickup line, used when cl_pickupmsg is 1 or 2. Shown 3 s centred under the top of the HUD
   in the medium font with a shadow, fading over the last second; a new one replaces it. The default on a desktop
   is the small line in the top left instead (cl_strings.c): a pickup on every body was in the middle of the view. */
static char hud_pickup[128];
static int hud_pickuptime = -100000;

void
HUD_PickupText(const char *s)
{
	int i, n = 0;

	for (i = 0; s[i] && n < (int)sizeof(hud_pickup) - 1; i++)
	{
		if (s[i] != '\n' && s[i] != '\r')
		{
			hud_pickup[n++] = s[i];
		}
	}

	hud_pickup[n] = 0;
	hud_pickuptime = cls.realtime;
}

/* OpenMerc (owner 11): a light marker of where damage came from - a short red arc around the crosshair towards the
   attacker, relative to the current view (it turns with the player), fading over a second. The game sends the
   attacker's world yaw in the high bits of stats[15] (0x4000, bits 7-13, g_combat.cpp); the low flags are SoF's. */
static void
HUD_DrawDamageDir(void)
{
	static float yaw;
	static int when = -100000;
	int s = (unsigned short)PS()->stats[15], age, i;
	float rel, r = HUD_H() * 0.16f, cx = HUD_W() * 0.5f, cy = HUD_H() * 0.5f;
	rgba_t c = {230, 20, 10, 200};

	if (s & 0x4000)
	{
		yaw = ((s >> 7) & 127) * (360.0f / 128.0f);
		when = cls.realtime;
	}

	/* test aid: cl_om_dmgtest <world yaw> shows the marker for that direction (0 = off; 360 = east) */
	{
		float t = Cvar_VariableValue("cl_om_dmgtest");

		if (t != 0)
		{
			yaw = t;
			when = cls.realtime;
		}
	}

	age = cls.realtime - when;

	if (age < 0 || age > 1000)
	{
		return;
	}

	c[3] = (unsigned char)(200 * (1000 - age) / 1000);
	rel = (yaw - cl.refdef.viewangles[YAW]) * ((float)M_PI / 180.0f); /* 0 ahead, positive to the left */

	for (i = -3; i < 3; i++)
	{
		float a0 = rel + i * 0.07f, a1 = rel + (i + 1) * 0.07f;

		/* screen: ahead is up, a positive (left) angle goes to the left */
		HUD_DrawLine(cx - sinf(a0) * r, cy - cosf(a0) * r, cx - sinf(a1) * r, cy - cosf(a1) * r, HUD_H() * 0.008f, c);
	}
}

static void
HUD_DrawPickup(void)
{
	int age = cls.realtime - hud_pickuptime, y = HUD_H() / 4;
	rgba_t c = {255, 255, 255, 255}, sh = {0, 0, 0, 200};

	if (!hud_pickup[0] || age < 0 || age > 3000)
	{
		return;
	}

	if (age > 2000)
	{
		c[3] = (unsigned char)(255 * (3000 - age) / 1000);
		sh[3] = (unsigned char)(200 * (3000 - age) / 1000);
	}

	D_Text((HUD_W() - D_TextWidth(hud_pickup, &font_medium)) / 2 + 2, y + 2, hud_pickup, sh, &font_medium);
	HUD_CentredText(y, hud_pickup, c, &font_medium);
}

/* OpenMerc: the weapon swap offer (game g_weapswap.cpp, in the Crysis 2 manner): a weapon within reach that the
   player cannot carry, and "hold USE: replace <the weapon in hand>" with a bar that fills while the key is held.
   stats[13] above its grenade count: bits 7-10 the weapon on the ground, 0x800 the swap is possible, 0x1000 the key
   is held, 0x2000 another weapon in hand would make room; the weapon in hand is stats[6]. The game sends the hold in 0.1 s frames; the bar runs on the client's
   clock from the frame the hold was first seen. */
#define SWAP_HOLD_MS 500

static const char *
HUD_WeaponName(int w, char *buf, size_t size)
{
	static const char *const ref[] = {NULL, NULL, "ITEMS_DROPPED_44PISTOL", "ITEMS_DROPPED_9MMPISTOL",
		"ITEMS_DROPPED_9MMSUPSMG", "ITEMS_DROPPED_556SMG", "ITEMS_DROPPED_SNIPER", "ITEMS_DROPPED_SLUGTHROWER",
		"ITEMS_DROPPED_SHOTGUN", "ITEMS_DROPPED_HVYMACH", "ITEMS_DROPPED_ROCKETLAUNCHER", "ITEMS_DROPPED_MPG",
		"ITEMS_DROPPED_FLAMEGUN"};
	static const char *const en[] = {"", "Knife", ".44 Pistol", "9mm Pistol", "9mm Suppressed SMG", "5.56 SMG",
		"5.56 Sniper Rifle", "Repeating Slug Thrower", "12 Gauge Shotgun", "Heavy Machinegun",
		"M-1943 Rocket Launcher", "Microwave Pulse", "L-32 Flame Gun"};
	const char *s = "";

	if (w < 0 || w > 12)
	{
		w = 0;
	}

	if (ref[w])
	{
		s = CL_StringByName(ref[w]); /* the game's own text, in the language of the installation */
	}

	Q_strlcpy(buf, (s && s[0]) ? s : en[w], (int)size);
	return buf;
}

/* a key's name as the game shows it (KEY_<name> strings exist for the special keys only), else its own name;
   a letter in capitals */
static const char *
HUD_KeyName(int k)
{
	static char buf[32];
	const char *s = Key_LocalisedName(k);

	if (s[0])
	{
		return s;
	}

	Q_strlcpy(buf, Key_KeynumToString(k), sizeof(buf));

	if (buf[0] && !buf[1] && (buf[0] >= 'a') && (buf[0] <= 'z'))
	{
		buf[0] = (char)(buf[0] - 'a' + 'A');
	}

	return buf;
}

/* the key bound to +use; the touch controls' button is "USE" */
static const char *
HUD_UseKeyName(void)
{
	int k, pad = -1;

	if (Touch_Active())
	{
		return "USE";
	}

	for (k = 0; k < K_LAST; k++)
	{
		if (keybindings[k] && !Q_stricmp(keybindings[k], "+use"))
		{
			if (k >= K_JOY1)
			{
				if (pad < 0)
				{
					pad = k; /* a gamepad button: only when no keyboard key or mouse button is bound */
				}

				continue;
			}

			return HUD_KeyName(k);
		}
	}

	return (pad >= 0) ? HUD_KeyName(pad) : "USE";
}

static void
HUD_DrawCargo(const sofps_t *ps)
{
	static const rgba_t amber = {255, 201, 98, 255}, panel = {12, 15, 18, 225};
	static int last;
	const char *info = CL_SoF_ConfigString(3552);
	int phase, px, py, x, y, w, i, step = 0;
	unsigned data = (unsigned short)ps->stats[4];
	float dx, dy, range, bearing, cx = HUD_W() / 2, cy = HUD_H() / 2;
	char text[96];

	if (!info || sscanf(info, "cargo %d %d %d", &phase, &px, &py) != 3 || (phase != 1 && phase != 2) ||
	    shop.open || ps->remote_type || ps->spectated || ps->stats[1] <= 0 || (ps->stats[9] & 1))
	{
		if (last) Com_DPrintf("CARGO_UI off\n");
		last = 0;
		return;
	}
	if (phase == 2 && (data & 0xff80) == (0x8000 | (137 << 7)) && (data & 127) < 20) step = data & 127;
	if (last != phase * 100 + step)
		Com_DPrintf("CARGO_UI phase %d step %d frame %d\n", phase, step, cl.frame.serverframe);
	last = phase * 100 + step;
	dx = px - cl.refdef.vieworg[0];
	dy = py - cl.refdef.vieworg[1];
	range = sqrtf(dx * dx + dy * dy);
	bearing = atan2f(dy, dx) - cl.refdef.viewangles[YAW] * ((float)M_PI / 180.0f);
	if (step)
		Com_sprintf(text, sizeof(text), "CARGO    OPENING    %d%%", step * 5);
	else if (phase == 2 && range <= 96 && cosf(bearing) > 0.7f)
		Com_sprintf(text, sizeof(text), "CARGO    AIM + HOLD [%s]   2s", HUD_UseKeyName());
	else
		Com_sprintf(text, sizeof(text), "%sCARGO    REAR    %.0f u    %s", phase == 1 ? "NEXT: " : "", range,
		            cosf(bearing) > 0.92f ? "AHEAD" : cosf(bearing) < -0.92f ? "BEHIND" :
		            sinf(bearing) > 0 ? "LEFT" : "RIGHT");
	w = D_TextWidth(text, &font_small) + 24;
	x = (HUD_W() - w) / 2;
	y = 14 + (phase == 1 ? 2 : 1) * (D_FontHeight(&font_medium) + 10);
	D_Fill(x, y, w, D_FontHeight(&font_small) + 10, panel);
	D_Fill(x, y, 3, D_FontHeight(&font_small) + 10, amber);
	D_Text(x + 12, y + 5, text, amber, &font_small);
	for (i = 0; i < step; ++i)
	{
		float a = i * (float)M_PI / 10, b = (i + 1) * (float)M_PI / 10;
		HUD_DrawLine(cx + 28 * sinf(a), cy - 28 * cosf(a), cx + 28 * sinf(b), cy - 28 * cosf(b), 3, amber);
	}
}

static void
HUD_DrawSwap(const sofps_t *ps)
{
	static int holdseen = -1;
	int v = ps->stats[13], w = (v >> 7) & 15, held = ps->stats[6], y = HUD_H() * 62 / 100, x, tw, h;
	char name[64], heldname[64], tpl[160], line[256];
	rgba_t c = {255, 255, 255, 255}, dim = {200, 200, 200, 255}, sh = {0, 0, 0, 200};
	rgba_t bar = {255, 196, 64, 255}, barback = {0, 0, 0, 120};
	qboolean ru = SP_RussianActive();

	if (!w)
	{
		holdseen = -1;
		return;
	}

	/* the weapon on the ground */
	HUD_WeaponName(w, name, sizeof(name));
	tw = D_TextWidth(name, &font_medium);
	D_Text((HUD_W() - tw) / 2 + 2, y + 2, name, sh, &font_medium);
	HUD_CentredText(y, name, c, &font_medium);
	y += D_FontHeight(&font_medium) + 4;

	/* what the key does, or why it does nothing */
	if (v & 0x800)
	{
		Q_strlcpy(tpl, ru ? "Удерживайте %s: заменить %s" : "Hold %s to swap your %s", sizeof(tpl));
		Key_Utf8ToFont(tpl); /* the names are font bytes already: only the template is converted */
		Com_sprintf(line, sizeof(line), tpl, HUD_UseKeyName(), HUD_WeaponName(held, heldname, sizeof(heldname)));
	}
	else if (v & 0x2000)
	{
		/* another weapon of the player in hand would make room */
		Q_strlcpy(line, ru ? "Нет места: возьмите в руки оружие тяжелее" :
			"No room: hold a heavier weapon to swap it", sizeof(line));
		Key_Utf8ToFont(line);
	}
	else
	{
		/* no single weapon of the player makes room for it */
		Q_strlcpy(line, ru ? "Слишком тяжело: не унести" : "Too heavy to carry", sizeof(line));
		Key_Utf8ToFont(line);
	}

	tw = D_TextWidth(line, &font_small);
	x = (HUD_W() - tw) / 2;
	D_Text(x + 1, y + 1, line, sh, &font_small);
	D_Text(x, y, line, (v & 0x800) ? c : dim, &font_small);
	y += D_FontHeight(&font_small) + 3;

	/* the hold bar */
	if (!(v & 0x800) || !(v & 0x1000))
	{
		holdseen = -1;
		return;
	}

	if (holdseen < 0 || holdseen > cls.realtime)
	{
		holdseen = cls.realtime;
	}

	h = 3;
	D_Fill(x, y, tw, h, barback);
	D_Fill(x, y, tw * ((cls.realtime - holdseen) < SWAP_HOLD_MS ? (cls.realtime - holdseen) : SWAP_HOLD_MS) /
		SWAP_HOLD_MS, h, bar);
}

static void
HUD_DrawMission(void)
{
	int s8 = PS()->stats[8], L, H = HUD_H();

	if (s8 & 0x0008)
	{
		L = D_FontHeight(&font_title);
		HUD_CentredText((H - L) / 2 - 18, CL_StringById((6 << 8) | 6), c_red, &font_title);
		HUD_CentredText((H - L) / 2 + 22, CL_StringById((6 << 8) | 7), c_red, &font_title);
	}
	else if (s8 & 0x0080)
	{
		L = D_FontHeight(&font_title);
		HUD_CentredText((H - L) / 2 - 8, CL_StringById((6 << 8) | 8), c_red, &font_title);
	}
	else if (s8 & 0x0100)
	{
		L = D_FontHeight(&font_title);
		HUD_CentredText((H - L) / 2 - 8, CL_StringById((6 << 8) | 10), c_red, &font_title);
	}
	else if (s8 & 0x0040)
	{
		L = D_FontHeight(&font_title);
		HUD_CentredText((H - L) / 2 - 18, CL_StringById((6 << 8) | 6), c_red, &font_title);
	}
	else if (s8 & 0x0400)
	{
		rgba_t c = {255, 0, 0, 255};

		if (!((cls.realtime % 1024) / 512 > 1))
		{
			c[3] = 0;
		}

		L = D_FontHeight(&font_medium);
		HUD_CentredText(5 * L - 8, CL_StringById((6 << 8) | 9), c, &font_medium);
	}
}

static void
HUD_DrawRank(void)
{
	const sofps_t *ps = PS();
	int ax = XR(600), y = ScaleY(20), w, h, local = cl.playernum;
	qboolean icons = atoi(CL_SoF_ConfigString(33)) != 0;
	char icon[MAX_QPATH], buf[64];
	rgba_t col;

	if (!(ps->stats[9] & 0x2))
	{
		return;
	}

	memcpy(col, HUD_TeamMode() ? HUD_TeamColour(local) : c_hudgreen, 4);

	if ((ps->pm_type == 2) || (ps->pm_type == 7))
	{
		memcpy(col, c_hudgreen, 4);
		D_GetPicSize(&w, &h, "pics/interface2/eye");

		if (w > 0)
		{
			D_ScaledPic(ax - w / 2, y, c_hudgreen, "pics/interface2/eye");
			y += h + 6;
		}

		if (ps->spectated)
		{
			int slot = ps->spectated - 1;
			char name[64];

			if (icons)
			{
				HUD_TeamIcon(slot, icon, sizeof(icon));

				if (icon[0])
				{
					D_GetPicSize(&w, &h, icon);
					D_ScaledPic(ax - w / 2, y, HUD_TeamMode() ? HUD_TeamColour(local) : c_hudgreen, icon);
					y += h + 6;
				}
			}

			HUD_PlayerField(slot, 0, name, sizeof(name));
			D_Text(ax - D_TextWidth(name, &font_small) / 2, y - 8, name, c_hudgreen, &font_small);
		}

		return;
	}

	if (icons)
	{
		HUD_TeamIcon(local, icon, sizeof(icon));

		if (icon[0])
		{
			D_GetPicSize(&w, &h, icon);
			D_ScaledPic(ax - w / 2, y, col, icon);
			y += h + 6;
		}
	}

	Com_sprintf(buf, sizeof(buf), "%d", ps->stats[10]);
	col[3] = 215;
	D_Text(ax - D_TextWidth(buf, &font_title) / 2, y - 8, buf, col, &font_title);

	Com_sprintf(buf, sizeof(buf), "%d/%d", ps->rank, ps->rankcount);
	col[3] = 255;
	D_Text(ax - D_TextWidth(buf, &font_title) / 2, y - 8 + 18, buf, col, &font_title);
}

static void
HUD_DrawCTF(void)
{
	const char *cs8 = CL_SoF_ConfigString(8), *cs9 = CL_SoF_ConfigString(9);
	int x1 = XL(20), y1 = ScaleY(20), y2 = ScaleY(65);
	char d[16];
	qboolean blue;

	HUD_TeamDigit(cl.playernum, d, sizeof(d));
	blue = !strcmp(d, "0");

	if (blue)
	{
		if ((cs8[0] == 'd') || (cs8[0] == 'D'))
		{
			D_Stretch(x1, y1, 48, 48, c_white, "pics/interface2/ctfb_hudflag_d", 0);
		}
		else if (cs8[0] == 'r')
		{
			D_Stretch(x1, y1, 48, 48, c_white, "pics/interface2/ctfb_hudflag_r", 0);
		}

		if ((cs9[0] == 'r') && ((byte)cs9[1] == cl.playernum + 1))
		{
			D_Stretch(x1, y2, 48, 48, c_white, "pics/interface2/ctfr_hudflag", 0);
		}
	}
	else
	{
		if ((cs9[0] == 'd') || (cs9[0] == 'D'))
		{
			D_Stretch(x1, y1, 48, 48, c_white, "pics/interface2/ctfr_hudflag_d", 0);
		}
		else if (cs9[0] == 'r')
		{
			D_Stretch(x1, y1, 48, 48, c_white, "pics/interface2/ctfr_hudflag_r", 0);
		}

		if ((cs8[0] == 'r') && ((byte)cs8[1] == cl.playernum + 1))
		{
			D_Stretch(x1, y2, 48, 48, c_white, "pics/interface2/ctfb_hudflag", 0);
		}
	}
}

static void
HUD_DrawControl(void)
{
	int bx = XL(10), by = ScaleY(328), rx = XR(590), lx = XL(10), ly = ScaleY(40);
	int i;

	D_Stretch(bx, by, 48, 48, c_white, "pics/interface2/ctfb_hudflag", 0);
	HUD_DrawColouredString(bx + 12, by + 48, CL_SoF_ConfigString(8), c_white);
	D_Stretch(rx, by, 48, 48, c_white, "pics/interface2/ctfr_hudflag", 0);
	HUD_DrawColouredString(rx + 12, by + 48, CL_SoF_ConfigString(9), c_white);

	for (i = 3545; i <= 3549; i++)
	{
		const char *s = CL_SoF_ConfigString(i), *pic = NULL;

		if (!s[0])
		{
			continue;
		}

		switch (s[0])
		{
			case 'G': pic = "pics/interface2/control_flag"; break;
			case 'R': pic = "pics/interface2/ctfr_hudflag"; break;
			case 'B': pic = "pics/interface2/ctfb_hudflag"; break;
		}

		if (pic)
		{
			D_Stretch(lx, ly, 48, 48, c_white, pic, 0);
		}

		if (s[1])
		{
			HUD_DrawColouredString(lx, ly + 48, s + 1, c_white);
		}

		ly += 60;
	}
}

/* ---------------------------------------------------------------------
 * section 2: the interface layer
 * --------------------------------------------------------------------- */

static qboolean
HUD_StandardTest(const hudelem_t *e)
{
	const sofps_t *ps = PS();

	if ((ps->pm_type == 2) || (ps->pm_type == 7))
	{
		return false;
	}

	if (!ps->stats[6] && !ps->stats[12])
	{
		return false;
	}

	return (ps->remote_type == 0) || (ps->remote_type & e->mask);
}

void
HUD_DrawInterface(void)
{
	const sofps_t *ps;
	qboolean scope;
	int dm, i;

	if (!HUD_Active() || !scr_interface->value)
	{
		if (shop.panel[0] || shop.fighter)
			HUD_ShopActive();
		return;
	}

	ps = PS();
	scope = (ps->stats[8] & 0x1) != 0;
	dm = CL_SoF_ServerDeathmatch();

	/* OpenMerc V1: positions follow the virtual window of the moment (SPEC-310 2 computes
	   them at registration; the HUD scale can change between registrations) */
	for (i = 0; i < E_COUNT; i++)
	{
		elems[i].x = (int)((HUD_W() - elems[i].w) * elems[i].px / 100);
		elems[i].y = (int)((HUD_H() - elems[i].h) * elems[i].py / 100);
	}

	/* OpenMerc touch controls (cl_touch.c): the thumbs hold the bottom corners - the trays and the health bar go
	   to the top edge (the trays' 27 units of headroom for the opening lip are taken off) */
	if (Touch_HudTop())
	{
		elems[E_ITEM].y = elems[E_WEAPON].y = -27;
		elems[E_HEALTH].y = -8;
	}

	/* 1 sniper scope */
	if (HUD_StandardTest(&elems[E_SCOPE]))
	{
		if (ps->remote_type == 16)
		{
			HUD_DrawScope(6, cl.frame.playerstate.fov);
		}
		else if (scope)
		{
			HUD_DrawScope(ps->stats[2], cl.frame.playerstate.fov);
		}
	}

	/* 2, 3 panels; 4 health */
	if (!scope)
	{
		if (HUD_StandardTest(&elems[E_ITEM]))
		{
			HUD_DrawPanel(0, elems[E_ITEM].x, elems[E_ITEM].y);
		}

		if (HUD_StandardTest(&elems[E_WEAPON]))
		{
			HUD_DrawPanel(1, elems[E_WEAPON].x, elems[E_WEAPON].y);
		}

		if (HUD_StandardTest(&elems[E_HEALTH]))
		{
			HUD_DrawHealth(elems[E_HEALTH].x, elems[E_HEALTH].y);
		}
	}

	/* 5 countdown */
	if (HUD_StandardTest(&elems[E_COUNTDOWN]))
	{
		HUD_DrawCountdown();
	}

	/* 6 debug target text */
	if (HUD_StandardTest(&elems[E_TARGET]) && (ps->stats[8] & 0x2) && !scope)
	{
		D_Text(elems[E_TARGET].x, elems[E_TARGET].y - 448, "Current target:", c_white, &font_small);
	}

	/* 7 mission messages (always) */
	HUD_DrawSurvivalZone();
	HUD_DrawSurvivalWave();
	HUD_DrawFighterTool(ps);
	HUD_DrawCargo(ps);
	HUD_DrawMission();
	HUD_DrawPickup();
	HUD_DrawDamageDir();

	if (!scope && (ps->remote_type == 0))
	{
		HUD_DrawSwap(ps);
	}

	/* 8 rank / spectator: remote mask only */
	if ((ps->remote_type == 0) || (ps->remote_type & elems[E_RANK].mask))
	{
		HUD_DrawRank();
	}

	/* 9, 10 flags */
	if ((ps->stats[6] || ps->stats[12]) && ((ps->remote_type == 0) || (ps->remote_type & elems[E_CTF].mask)))
	{
		if (dm == 4)
		{
			HUD_DrawCTF();
		}
		else if ((dm == 6) && (ps->remote_type != 16))
		{
			HUD_DrawControl();
		}
	}
	HUD_DrawShop();
}

/* cl_touch.c: the window pixel rectangle of the item (0) or weapon (1) tray as last drawn; false when hidden */
qboolean
HUD_TrayRect(int which, float *x, float *y, float *w, float *h)
{
	const hudelem_t *e = &elems[which ? E_WEAPON : E_ITEM];
	float s = HUD_Scale();

	if (!HUD_Active() || !scr_interface || !scr_interface->value || !HUD_StandardTest(e))
	{
		return false;
	}

	*x = e->x * s;
	*y = (e->y + 27) * s; /* the tray's frame, not the lip's headroom */
	*w = e->w * s;
	*h = (e->h - 27) * s;
	return true;
}

/* ---------------------------------------------------------------------
 * section 3: crosshair
 * --------------------------------------------------------------------- */

void
HUD_DrawCrosshair(void)
{
	const sofps_t *ps;
	int w, h, n;
	const unsigned char *tint = c_white;

	if (!HUD_Active())
	{
		return;
	}

	/* OpenMerc: the touch controls draw their own crosshair (cl_touch.c, touch_crosshair) */
	if (Touch_DrawCrosshair())
	{
		return;
	}

	/* SPEC-AMEND-005 I6h.2: when the cvar was modified since the last check (also once after its creation) and its
	   value is non-zero, a value above 4 or below 0 becomes 4 - the NUMERIC value only, the string is never
	   changed -, the mark is cleared and pics/menus/status/ch<trunc(value)> is looked up (missing: no
	   crosshair). A value of 0 leaves the mark set until a non-zero value is seen. */
	if (crosshair_cvar->modified && (crosshair_cvar->value != 0))
	{
		if ((crosshair_cvar->value > 4) || (crosshair_cvar->value < 0))
		{
			crosshair_cvar->value = 4;
		}

		crosshair_cvar->modified = false;
		n = (int)crosshair_cvar->value;
		Com_sprintf(crosshair_pic, sizeof(crosshair_pic), "pics/menus/status/ch%d", n);
		D_GetPicSize(&w, &h, crosshair_pic);

		if ((w <= 0) || (h <= 0))
		{
			crosshair_pic[0] = 0;
		}
	}

	ps = PS();

	if (!crosshair_pic[0] || (crosshair_cvar->value == 0) || (ps->stats[8] & 0x800) || !ps->stats[6] ||
		(ps->remote_type == 2) || (ps->remote_type == 4) || (ps->remote_type == 16))
	{
		return;
	}

	if (ps->stats[8] & 0x10)
	{
		tint = (ps->stats[8] & 0x20) ? c_green : c_red;
	}

	D_GetPicSize(&w, &h, crosshair_pic);
	/* OpenMerc V1: the view is the whole window in SoF mode; centred in the virtual window */
	HUD_DrawPic((HUD_W() - w) / 2, (HUD_H() - h) / 2, crosshair_pic, tint);
}

/* ---------------------------------------------------------------------
 * section 4: overhead player labels
 * --------------------------------------------------------------------- */

void
HUD_SetNameCols(int first, int last, int value)
{
	int i;

	for (i = first; (i <= last) && (i < 34); i++)
	{
		if (i >= 0)
		{
			name_cols[i] = value;
		}
	}
}

void
HUD_DrawLabels(void)
{
	int i, maxclients, local = cl.playernum, dm = CL_SoF_ServerDeathmatch();
	int aimedSlot = -2;
	qboolean icons = atoi(CL_SoF_ConfigString(33)) != 0;
	qboolean names = shownames->value || atoi(CL_SoF_ConfigString(32));
	qboolean spect = (PS()->pm_type == 2) || (PS()->pm_type == 7);
	float cosfov = cosf(cl.refdef.fov_x * 0.5f * (float)M_PI / 180.0f);
	unsigned last = RGBA32(c_white);
	char myteam[64], team[64];

	/* World labels are drawn after the scaled HUD, over the shop tabs. */
	if ((shop.open && cls.key_dest == key_game && scr_interface->value) ||
	    !HUD_Active() || (PS()->stats[8] & 0x800) || !HUD_Ref() || !sre->DrawWorldLabel)
	{
		return;
	}

	maxclients = atoi(CL_SoF_ConfigString(31));

	if (maxclients > 34)
	{
		maxclients = 34;
	}

	HUD_PlayerField(local, 1, myteam, sizeof(myteam));

	for (i = 0; i < maxclients; i++)
	{
		centity_t *cent;
		vec3_t p, d, mins, maxs;
		float dist;
		char name[64], icon[MAX_QPATH];
		const char *pic = NULL;
		trace_t tr;

		if ((i == local) || !CL_SoF_ConfigString(CL_SoF_PlayerSkin(i))[0])
		{
			continue;
		}

		if ((i + 1 >= cl_numentities) || !cl_entities)
		{
			continue;
		}

		cent = &cl_entities[i + 1];

		if (cent->serverframe != cl.frame.serverframe)
		{
			continue;
		}

		CL_SoF_SolidBox(cent->current.solid, mins, maxs);
		VectorCopy(cent->current.origin, p);
		p[2] += (maxs[2] + mins[2]) * 0.5f;

		/* 1 range, 2 cone */
		VectorSubtract(p, cl.refdef.vieworg, d);
		dist = VectorNormalize(d);

		if ((dist > 1024) || (DotProduct(d, cl.v_forward) < cosfov))
		{
			continue;
		}

		/* 5 visibility (against the world; entity occlusion not tested) */
		tr = CM_BoxTrace(cl.refdef.vieworg, p, vec3_origin, vec3_origin, 0, MASK_SOLID);

		if (tr.fraction < 1.0f)
		{
			continue;
		}

		HUD_PlayerField(i, 0, name, sizeof(name));
		HUD_PlayerField(i, 1, team, sizeof(team));
		int role = HUD_FighterState(i) & 3;
		qboolean aimed = false;
		if (role && !spect && !Q_stricmp(team, myteam) && aimedSlot == -2)
		{
			vec3_t end;
			VectorMA(cl.refdef.vieworg, 1024, cl.v_forward, end);
			trace_t hit = CL_PMTrace(cl.refdef.vieworg, vec3_origin, vec3_origin, end);
			aimedSlot = hit.ent && hit.ent != (struct edict_s *)1 ? ((entity_state_t *)hit.ent)->number - 1 : -1;
		}
		if (role && aimedSlot == i && !Q_stricmp(team, myteam))
		{
			Com_sprintf(name + strlen(name), sizeof(name) - strlen(name), " [%s]", fighter_roles[role]);
			aimed = true;
		}

		if (!spect)
		{
			if (icons)
			{
				HUD_TeamIcon(i, icon, sizeof(icon));

				if (icon[0])
				{
					pic = icon;

					if (HUD_TeamMode() || (dm == 4) || (dm == 6))
					{
						last = RGBA32(HUD_TeamColour(i));
					}
					else
					{
						last = RGBA32(!Q_stricmp(team, myteam) ? c_green : c_red);
					}
				}
			}

			if (!pic && (name_cols[i] >= 1))
			{
				const char *n = CL_SoF_ConfigString(1447 + name_cols[i]);

				if (n[0])
				{
					Com_sprintf(icon, sizeof(icon), "pics/dmicons/%s", n);
					pic = icon;
				}
			}
		}

		p[2] = cent->current.origin[2] + maxs[2] + 2;
		sre->DrawWorldLabel(p, (names || aimed) ? name : NULL, (char *)pic, last);
	}
}

/* ---------------------------------------------------------------------
 * section 5: scoreboard layout language
 * --------------------------------------------------------------------- */

static const unsigned char layout_colours[16][4] = {
	{0, 0, 0, 255}, {0, 255, 0, 255}, {0, 170, 0, 255}, {0, 102, 0, 255}, {240, 240, 0, 255},
	{255, 0, 0, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
	{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255},
	{255, 255, 255, 255}, {255, 255, 255, 255}, {255, 255, 255, 255}
};

void
HUD_ParseLayout(const char *s)
{
	Q_strlcpy(hud_layout, s, sizeof(hud_layout));
}

void
HUD_LayoutText(const char *s)
{
	if (s[0] == '*')
	{
		Q_strlcpy(hud_layout, s + 1, sizeof(hud_layout));
		return;
	}

	if (hud_layout[0])
	{
		Q_strlcat(hud_layout, " ", sizeof(hud_layout));
	}

	Q_strlcat(hud_layout, s, sizeof(hud_layout));
}

static void
HUD_Portrait(int slot, int x, int y)
{
	char model[64], pic[MAX_QPATH];
	int w, h;

	HUD_PlayerField(slot, 2, model, sizeof(model));
	Com_sprintf(pic, sizeof(pic), "ghoul/pmodels/portraits/%s", model[0] ? model : "mullins");
	D_GetPicSize(&w, &h, pic);

	if ((w <= 0) || (h <= 0))
	{
		Q_strlcpy(pic, "ghoul/pmodels/portraits/mullins", sizeof(pic));
	}

	HUD_DrawPic(x, y, pic, c_white);
}

static int
HUD_LayoutInt(const char **s)
{
	return atoi(COM_Parse((char **)s));
}

static void
HUD_RowName(int slot, int X, int Y, int kind)
{
	char name[64], team[64], myteam[64], d[16], myd[16], icon[MAX_QPATH];
	const unsigned char *col = c_red;
	qboolean icons = atoi(CL_SoF_ConfigString(33)) != 0;

	HUD_PlayerField(slot, 0, name, sizeof(name));
	HUD_PlayerField(slot, 1, team, sizeof(team));
	HUD_PlayerField(cl.playernum, 1, myteam, sizeof(myteam));
	HUD_TeamDigit(slot, d, sizeof(d));
	HUD_TeamDigit(cl.playernum, myd, sizeof(myd));

	if ((slot == cl.playernum) || (spectator_cvar && spectator_cvar->value))
	{
		col = c_green;
	}
	else if (kind == 1) /* client_ctf_sb */
	{
		col = !strcmp(d, myd) ? c_green : c_red;
	}
	else if ((CL_SoF_ServerDeathmatch() == 1) && icons)
	{
		HUD_TeamIcon(slot, icon, sizeof(icon));
		col = (icon[0] && !Q_stricmp(team, myteam)) ? c_green : c_red;
	}
	else if (icons && !strcmp(d, myd))
	{
		col = c_green;
	}

	HUD_DrawColouredString(X + 32, Y, name, col);
}

static void
HUD_TeamFlagPic(int team, int X, int Y)
{
	D_Stretch(X, Y, 32, 32, c_white, team ? "pics/interface2/ctfr_hudflag" : "pics/interface2/ctfb_hudflag", 0);
}

void
HUD_DrawLayout(void)
{
	const char *s = hud_layout;
	char *tok;
	int x = 0, y = 0, W = HUD_W(), H = HUD_H();
	const unsigned char *tc = c_white, *ac = c_grey;
	char buf[128];

	if (!HUD_Active() || !(PS()->stats[9] & 0x1) || !s[0])
	{
		return;
	}

	while (s)
	{
		tok = COM_Parse((char **)&s);

		if (!s || !tok[0])
		{
			break;
		}

		if (!strcmp(tok, "xl"))
		{
			x = HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "xr"))
		{
			x = W + HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "xv"))
		{
			x = W / 2 - 160 + HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "yt"))
		{
			y = HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "yb"))
		{
			y = H + HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "yv"))
		{
			y = H / 2 - 120 + HUD_LayoutInt(&s);
		}
		else if (!strcmp(tok, "picn"))
		{
			HUD_DrawPic(x, y, COM_Parse((char **)&s), c_white);
		}
		else if (!strcmp(tok, "string"))
		{
			HUD_DrawColouredString(x, y, COM_Parse((char **)&s), tc);
		}
		else if (!strcmp(tok, "altstring"))
		{
			const char *t = COM_Parse((char **)&s);
			int i;

			for (i = 0; t[i]; i++)
			{
				D_Char(x + 8 * i, y, (byte)t[i], ac); /* OpenMerc: colour, not the Q2 high-bit charset */
			}
		}
		else if (!strcmp(tok, "tc"))
		{
			tc = layout_colours[HUD_LayoutInt(&s) & 15];
		}
		else if (!strcmp(tok, "ac"))
		{
			ac = layout_colours[HUD_LayoutInt(&s) & 15];
		}
		else if (!strcmp(tok, "client_sb") || !strcmp(tok, "client_ctf_sb"))
		{
			qboolean ctf = !strcmp(tok, "client_ctf_sb");
			int X, Y, cn, score, ping, time, flag = 0;

			x = HUD_LayoutInt(&s);
			y = HUD_LayoutInt(&s);
			X = W / 2 - 160 + x;
			Y = H / 2 - 120 + y;
			x = X;
			y = Y;
			cn = HUD_LayoutInt(&s);
			score = HUD_LayoutInt(&s);
			ping = HUD_LayoutInt(&s);
			time = HUD_LayoutInt(&s);

			if (ctf)
			{
				flag = HUD_LayoutInt(&s);
			}

			if ((cn < 0) || (cn >= 34))
			{
				Com_Error(ERR_DROP, "client >= MAX_CLIENTS");
				return;
			}

			HUD_RowName(cn, X, Y, ctf ? 1 : 0);
			int role = HUD_FighterState(cn) & 3;
			HUD_DrawColouredString(X + 32, Y + 8, CL_StringById(62), c_grey);
			Com_sprintf(buf, sizeof(buf), " %i", score);
			HUD_DrawColouredString(X + 88, Y + 8, buf, c_white);
			Com_sprintf(buf, sizeof(buf), "%s%i", CL_StringById(63), ping);
			HUD_DrawColouredString(X + 32, Y + 16, buf, c_grey);
			if (role)
			{
				Com_sprintf(buf, sizeof(buf), "%s  %im", fighter_roles[role], time);
				HUD_DrawColouredString(X + 32, Y + 24, buf, c_hudgreen);
			}
			else
			{
				Com_sprintf(buf, sizeof(buf), "%s%i", CL_StringById(64), time);
				HUD_DrawColouredString(X + 32, Y + 24, buf, c_grey);
			}
			HUD_Portrait(cn, X, Y);

			if (ctf && (flag == 1))
			{
				D_Stretch(X - 32, Y, 32, 32, c_white, "pics/interface2/ctfb_hudflag", 0);
			}
			else if (ctf && flag)
			{
				D_Stretch(X - 35, Y, 32, 32, c_white, "pics/interface2/ctfr_hudflag", 0);
			}
		}
		else if (!strcmp(tok, "spect_sb"))
		{
			int X, Y, cn, ping, time;
			char name[64];

			x = HUD_LayoutInt(&s);
			y = HUD_LayoutInt(&s);
			X = x = W / 2 - 160 + x;
			Y = y = H / 2 - 120 + y;
			cn = HUD_LayoutInt(&s);
			ping = HUD_LayoutInt(&s);
			time = HUD_LayoutInt(&s);

			if ((cn < 0) || (cn >= 34))
			{
				Com_Error(ERR_DROP, "client >= MAX_CLIENTS");
				return;
			}

			HUD_PlayerField(cn, 0, name, sizeof(name));
			HUD_DrawColouredString(X + 32, Y, name, c_green);
			HUD_DrawColouredString(X + 32, Y + 8, CL_StringById(65), c_white);
			Com_sprintf(buf, sizeof(buf), "%s%i", CL_StringById(63), ping);
			HUD_DrawColouredString(X + 32, Y + 16, buf, c_grey);
			Com_sprintf(buf, sizeof(buf), "%s%i", CL_StringById(64), time);
			HUD_DrawColouredString(X + 32, Y + 24, buf, c_grey);
			HUD_Portrait(cn, X, Y);
		}
		else if (!strcmp(tok, "team_sb"))
		{
			int X, Y, cn, score;
			char icon[MAX_QPATH], team[64], myteam[64];

			x = HUD_LayoutInt(&s);
			y = HUD_LayoutInt(&s);
			X = x = W / 2 - 160 + x;
			Y = y = H / 2 - 120 + y;
			cn = HUD_LayoutInt(&s);
			score = HUD_LayoutInt(&s);

			if ((cn < 0) || (cn >= 34))
			{
				Com_Error(ERR_DROP, "client >= MAX_CLIENTS");
				return;
			}

			HUD_DrawColouredString(X + 32, Y + 12, CL_StringById(62), c_grey);
			Com_sprintf(buf, sizeof(buf), "%i", score);
			HUD_DrawColouredString(X + 88, Y + 12, buf, c_white);
			HUD_TeamIcon(cn, icon, sizeof(icon));
			HUD_PlayerField(cn, 1, team, sizeof(team));
			HUD_PlayerField(cl.playernum, 1, myteam, sizeof(myteam));

			if (icon[0])
			{
				HUD_DrawPic(X, Y, icon, !Q_stricmp(team, myteam) ? c_green : c_red);
			}
			else
			{
				HUD_Portrait(cn, X, Y);
			}
		}
		else if (!strcmp(tok, "client_conq_sb") || !strcmp(tok, "ctf_team_sb") ||
				!strcmp(tok, "control_team_sb"))
		{
			int X, Y, team, score, extra = 0;
			qboolean ctf = !strcmp(tok, "ctf_team_sb"), control = !strcmp(tok, "control_team_sb");

			x = HUD_LayoutInt(&s);
			y = HUD_LayoutInt(&s);
			X = x = W / 2 - 160 + x;
			Y = y = H / 2 - 120 + y;
			team = HUD_LayoutInt(&s);
			score = HUD_LayoutInt(&s);

			if (ctf || control)
			{
				extra = HUD_LayoutInt(&s);
			}

			HUD_TeamFlagPic(team, X, Y);

			if (control)
			{
				HUD_DrawColouredString(X + 32, Y + 22, CL_StringById(62), c_grey);
				Com_sprintf(buf, sizeof(buf), "%i", score);
				HUD_DrawColouredString(X + 88, Y + 22, buf, c_white);
				HUD_DrawColouredString(X + 32, Y + 12, CL_StringById(67), c_grey);
				Com_sprintf(buf, sizeof(buf), "%i", extra);
				HUD_DrawColouredString(X + 150, Y + 12, buf, c_white);
			}
			else
			{
				HUD_DrawColouredString(X + 32, Y + 12, CL_StringById(62), c_grey);
				Com_sprintf(buf, sizeof(buf), "%i", score);
				HUD_DrawColouredString(X + 88, Y + 12, buf, c_white);

				if (ctf)
				{
					HUD_DrawColouredString(X + 32, Y + 22, CL_StringById(66), c_grey);
					Com_sprintf(buf, sizeof(buf), "%i", extra);
					HUD_DrawColouredString(X + 150, Y + 22, buf, c_white);
				}
			}
		}
		/* unknown tokens are skipped */
	}
}

/* ---------------------------------------------------------------------
 * section 8: remote-view overlays
 * --------------------------------------------------------------------- */

void
HUD_DrawRemoteOverlay(void)
{
	const sofps_t *ps;
	int W = HUD_W(), H = HUD_H(), bar;

	if (!HUD_Active())
	{
		return;
	}

	ps = PS();

	if (ps->remote_type == 2)
	{
		bar = (int)(48.0f * H / 480);
		D_Fill(0, 0, W, bar, c_black);
		D_Fill(0, H - bar, W, bar, c_black);
	}
	else if (ps->remote_type == 4)
	{
		D_Stretch(0, 0, W / 2, H / 2, c_white, "pics/monitor/monitor", 0);
		D_Stretch(W, 0, -(W / 2), H / 2, c_white, "pics/monitor/monitor", 0);
		D_Stretch(0, H, W / 2, -(H / 2), c_white, "pics/monitor/monitor", 0);
		D_Stretch(W, H, -(W / 2), -(H / 2), c_white, "pics/monitor/monitor", 0);
	}
}

/* ---------------------------------------------------------------------
 * section 15: client commands
 * --------------------------------------------------------------------- */

static qboolean ignored[34];

qboolean
HUD_IsIgnored(int slot)
{
	return (slot >= 0) && (slot < 34) && ignored[slot];
}

static int
HUD_FindClient(const char *arg)
{
	int i, n;
	char name[64];

	if ((arg[0] >= '0') && (arg[0] <= '9'))
	{
		n = atoi(arg);

		if ((n < 0) || (n >= 34))
		{
			Com_Printf("Bad client slot: %i\n", n);
			return -1;
		}

		if (!CL_SoF_ConfigString(CL_SoF_PlayerSkin(n))[0])
		{
			Com_Printf("Client %i is not active\n", n);
			return -1;
		}

		return n;
	}

	for (i = 0; i < 34; i++)
	{
		HUD_PlayerField(i, 0, name, sizeof(name));

		if (name[0] && !Q_stricmp(name, arg))
		{
			return i;
		}
	}

	return -1;
}

static void
HUD_Ignore(qboolean on)
{
	int n;
	char name[64];

	if (Cmd_Argc() != 2)
	{
		Com_Printf("ignore <client name> or <client id number>\n");
		return;
	}

	n = HUD_FindClient(Cmd_Argv(1));

	if (n < 0)
	{
		return;
	}

	ignored[n] = on;
	HUD_PlayerField(n, 0, name, sizeof(name));
	Com_Printf(on ? "Client %i named %s is now ignored\n" :
			"Client %i named %s is now free to message you\n", n, name);
}

static void
HUD_Ignore_f(void)
{
	HUD_Ignore(true);
}

static void
HUD_Unignore_f(void)
{
	HUD_Ignore(false);
}

static void
HUD_ListIgnore_f(void)
{
	int i, n = 0;
	char name[64];

	for (i = 0; i < 34; i++)
	{
		if (!ignored[i])
		{
			continue;
		}

		if (!CL_SoF_ConfigString(CL_SoF_PlayerSkin(i))[0])
		{
			ignored[i] = false; /* entries of empty slots are dropped */
			continue;
		}

		HUD_PlayerField(i, 0, name, sizeof(name));
		Com_Printf("Client id %i named %s is ignored.\n", i, name);
		n++;
	}

	if (!n)
	{
		Com_Printf("No one is Ignored\n");
	}
}

void
HUD_Ignore_Init(void)
{
	memset(ignored, 0, sizeof(ignored));
	memset(name_cols, 0, sizeof(name_cols));
	hud_countdown = 0;
	hud_layout[0] = 0;
}

static void
HUD_AddFave_f(void)
{
	char name[16];
	int i, freeslot = -1;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: addfave <ip>\n");
		return;
	}

	for (i = 0; i < 20; i++)
	{
		const char *v;

		Com_sprintf(name, sizeof(name), "adr%d", i);
		v = Cvar_Get(name, "", CVAR_ARCHIVE)->string;

		if (!Q_stricmp(v, Cmd_Argv(1)))
		{
			Com_Printf("Favourite already in list.\n");
			return;
		}

		if (!v[0] && (freeslot < 0))
		{
			freeslot = i;
		}
	}

	if (freeslot < 0)
	{
		Com_Printf("No free slots to add favourite %s.\n", Cmd_Argv(1));
		return;
	}

	Com_sprintf(name, sizeof(name), "adr%d", freeslot);
	Cvar_Set(name, Cmd_Argv(1));
	Com_Printf("Server at %s has been added to list.\n", Cmd_Argv(1));
}

static void
HUD_RemFave_f(void)
{
	char name[16];
	int i;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: remfave <ip>\n");
		return;
	}

	for (i = 0; i < 20; i++)
	{
		Com_sprintf(name, sizeof(name), "adr%d", i);

		if (!Q_stricmp(Cvar_Get(name, "", CVAR_ARCHIVE)->string, Cmd_Argv(1)))
		{
			Cvar_Set(name, "");
			Com_Printf("Favourite %s removed from list.\n", Cmd_Argv(1));
			return;
		}
	}

	Com_Printf("Could not find %s to remove.\n", Cmd_Argv(1));
}

static void
HUD_Terrain_f(void)
{
	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: terrain <terrainFileName>\n");
		return;
	}

	if (HUD_Ref() && sre->SetTerrain)
	{
		sre->SetTerrain(Cmd_Argv(1));
	}
}

static void
HUD_Cloud_f(void)
{
	float v[7];
	int i;

	if (Cmd_Argc() < 3)
	{
		Com_Printf("Usage: cloud <type> <density> <angle> <speed> <r> <g> <b>\n");
	}

	for (i = 0; i < 7; i++)
	{
		v[i] = (float)atof(Cmd_Argv(i + 1));
	}

	if (HUD_Ref() && sre->SetCloud)
	{
		sre->SetCloud(v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
	}
}

static void
HUD_Touch_f(void)
{
	if (HUD_Ref() && sre->TouchAllImages)
	{
		sre->TouchAllImages();
	}
}

/* note: the original never changes the string of an out-of-range `crosshair`; HUD_DrawCrosshair forces only
   its numeric value to 4 (SPEC-AMEND-005 I6h.2) */
void
HUD_Init(void)
{
	int i;
	char name[16];

	scr_interface = Cvar_Get("scr_interface", "1", CVAR_ARCHIVE);
	shop_ui = Cvar_Get("om_shop_ui", "", CVAR_USERINFO);
	shop_tab = Cvar_Get("om_shop_tab", "1", 0);
	/* 0 top left, 1 centred, 2 both, 3 off. A phone covers the corner with the touch trays, so the centred line
	   is the default there. Elsewhere the small corner line stays out of the view. */
#ifdef __ANDROID__
	Cvar_Get("cl_pickupmsg", "1", CVAR_ARCHIVE);
#else
	Cvar_Get("cl_pickupmsg", "0", CVAR_ARCHIVE);
#endif
	crosshair_cvar = Cvar_Get("crosshair", "0", CVAR_ARCHIVE);
	shownames = Cvar_Get("shownames", "0", CVAR_ARCHIVE);
	spectator_cvar = Cvar_Get("spectator", "0", CVAR_USERINFO);
	Cvar_Get("cl_subtitles", "1", CVAR_ARCHIVE);

	for (i = 0; i < 20; i++)
	{
		Com_sprintf(name, sizeof(name), "adr%d", i);
		Cvar_Get(name, "", CVAR_ARCHIVE);
	}

	Cmd_AddCommand("ignore", HUD_Ignore_f);
	Cmd_AddCommand("unignore", HUD_Unignore_f);
	Cmd_AddCommand("listignore", HUD_ListIgnore_f);
	Cmd_AddCommand("addfave", HUD_AddFave_f);
	Cmd_AddCommand("remfave", HUD_RemFave_f);
	Cmd_AddCommand("terrain", HUD_Terrain_f);
	Cmd_AddCommand("cloud", HUD_Cloud_f);
	Cmd_AddCommand("cl_touch", HUD_Touch_f);

	HUD_Ignore_Init();
}
