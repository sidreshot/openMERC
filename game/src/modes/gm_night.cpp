// SPDX-License-Identifier: GPL-2.0-or-later
// Blood Night changes the release schedule, never the infected or wave budget.
#include "gm_internal.h"

namespace {
enum Phase { OFF, FORECAST, FIRST, BREAK, WARNING, SECOND };
Phase phase;
bool enabled;
int start, resume, split, budget, intervals, warningEnd;
int boom, calls[4];

// Fog and Blood Night never overlap. Reuse the weather configstring so a
// joining client gets the original server clock, not a fresh transition.
struct Mist {
	int wave, radio, start, release;
	bool forecast;
} mist;

void MistPublish(const char *name)
{
	gix.configstring(CS_SURVIVAL_NIGHT, name ? va("mist %d %d", mist.start, mist.release) : "");
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("MIST %s tick %d\n", name ? name : "end", level.framenum);
}

void Publish(Phase next)
{
	static const char *const names[] = {"end", "forecast", "first", "break", "warning", "second"};
	phase = next;
	char info[48] = {};
	if (phase != OFF) Com_sprintf(info, sizeof info, "night %d %d", (int)phase, start);
	gix.configstring(CS_SURVIVAL_NIGHT, info);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("NIGHT tick %d phase %s\n", level.framenum, names[phase]);
}

void Cue(int sound, float gain)
{
	if (sound) gi.sound(&g_edicts[0], CHAN_AUTO, sound, gain, ATTN_NONE, 0);
}

int Voice(int i)
{
	// Reuse the installed voice bank; don't spend the bots' random sequence.
	const char *const banks[] = {"react/", "pack/", ""};
	for (int b = 0; b < 3; ++b) {
		char path[MAX_QPATH];
		Com_sprintf(path, sizeof path, "infected/%s%s%d.wav", banks[b],
		            !b && i == 3 ? "alarm" : "cry", b == 2 ? i % 3 + 1 : 1 + 3 * i);
		if (gix.FS_FileExists && gix.FS_FileExists(va("sound/%s", path))) return gi.soundindex(path);
	}
	return 0;
}

bool ClosingOnBase()
{
	vec3_t base, delta;
	if (!GM_SurvivalBaseAnchor(base)) return false;
	for (int i = 1; i < globals.num_edicts; ++i) {
		edict_t *z = &g_edicts[i];
		if (!z->inuse || !(z->spawnflags & SF_SURVIVAL_ZOMBIE) || z->health <= 0) continue;
		VectorSubtract(z->s.origin, base, delta);
		if (DotProduct(delta, delta) <= 512 * 512) return true;
	}
	return false;
}
} // namespace

void NightSetup()
{
	phase = OFF;
	mist = {};
	if (gi.cvar("om_survival_fog", "0", 0)->value && GM_Progression()) {
		mist.wave = gix.cvar_value("om_survival_cargo") ? 8 : 2;
		mist.radio = gix.FS_FileExists && gix.FS_FileExists("sound/radio/call_fog.wav") ?
		             gi.soundindex("radio/call_fog.wav") : snd_talk;
	}
	enabled = gi.cvar("om_survival_bloodnight", "0", 0)->value != 0 && GM_Progression();
	if (!enabled) return;
	boom = gi.soundindex("Ambient/Gen/Battle/ExpRvb.wav");
	for (int i = 0; i < 4; ++i) calls[i] = Voice(i);
}

bool NightForecast()
{
	if (!enabled) return false;
	start = 0;
	Publish(FORECAST);
	Cue(snd_talk, 0.6f);
	return true;
}

void NightStart(int size)
{
	if (phase != FORECAST) return;
	start = level.framenum;
	budget = size;
	split = size / 3;
	intervals = 0;
	Publish(FIRST);
	Cue(boom, 0.55f);
}

void NightFrame(int spawned, int living)
{
	if (phase < FIRST) return;
	int age = level.framenum - start;
	if (age == 4) Cue(calls[0], 0.16f);
	if (age == 8) Cue(calls[1], 0.25f);
	if (age == 13) Cue(calls[2], 0.36f);
	// Release and arrival are different clocks. Don't announce the second
	// pack while the first is still across town. Never hold up a spawn.
	if (phase == BREAK && level.framenum >= resume - 20 &&
	    (living < spawned || level.framenum >= resume + 100 || ClosingOnBase())) {
		warningEnd = level.framenum + 20;
		Publish(WARNING);
		Cue(calls[3] ? calls[3] : snd_talk, 0.85f);
	}
	if (phase == WARNING && level.framenum >= warningEnd && spawned > split) Publish(SECOND);
}

int NightQuota(int spawned, int normal)
{
	if (phase < FIRST) return normal;
	int left = spawned < split ? split - spawned : normal;
	return left < 4 ? left : 4;
}

float NightNext(int spawned, int added)
{
	if (phase < FIRST || !added) return level.time + 0.5f;
	if (phase == WARNING && level.framenum >= warningEnd) Publish(SECOND);
	if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("NIGHT tick %d spawned %d/%d\n", level.framenum, spawned, budget);
	if (spawned == split) {
		resume = level.framenum + 50;
		Publish(BREAK);
		return resume * FRAMETIME;
	}
	// Four intervals of 0.375s occupy exactly 15 server ticks. Never burst
	// to catch up after a blocked spawn or an exhausted client pool.
	int ticks = (++intervals % 4 == 3) ? 3 : 4;
	return (level.framenum + ticks) * FRAMETIME;
}

void NightEnd()
{
	if (phase != OFF) Publish(OFF);
}

bool MistForecast(int wave, bool shuffled)
{
	if (!mist.wave || (!shuffled && wave != mist.wave)) return false;
	mist.forecast = true;
	MistPublish("forecast");
	Cue(mist.radio, 0.85f);
	return true;
}

void MistStart()
{
	if (!mist.forecast) return;
	mist.forecast = false;
	mist.start = level.framenum;
	MistPublish("start");
}

float GM_SurvivalSight(float normal)
{
	if (!mist.start || mist.release || GM_Mode() != GM_SURVIVAL) return normal;
	float t = (level.framenum - mist.start) / 30.0f;
	if (t > 1) t = 1;
	float range = 1600 - 1088 * t*t*(3 - 2*t);
	return normal < range ? normal : range;
}

void MistEnd(bool fade)
{
	if (!mist.start && !mist.forecast) return;
	if (fade && mist.start && !mist.release) {
		mist.release = level.framenum;
		MistPublish("release");
	} else {
		mist.forecast = false;
		mist.start = mist.release = 0;
		MistPublish(NULL);
	}
}

void MistFrame()
{
	if (!mist.start) return;
	if (mist.release) {
		if (level.framenum >= mist.release + 20) MistEnd(false);
	} else if (gix.cvar_value("om_botdebug") >= 4)
		gi.dprintf("MIST limit tick %d range %.0f\n", level.framenum, GM_SurvivalSight(1600));
}
