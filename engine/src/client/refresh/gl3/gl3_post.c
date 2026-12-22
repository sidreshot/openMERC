/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * OpenMerc GL3 renderer: the modern post path (docs/impl/GFX-modern.md,
 * SPEC-AMEND-016). When bloom (r_om_bloom) or soft particles
 * (r_om_softparticles) are on, the 3D view of a world frame is drawn into a
 * window-sized framebuffer with two colour targets: the scene and an
 * "emissive" target that only real light sources write (SURF_LIGHT faces,
 * additive effects, self-illuminated Ghoul pieces as drawn, RF_FULLBRIGHT and
 * RF_GLOW entities; never a brightness threshold of the scene). Every 3D
 * fragment shader is wrapped at compile time so that it writes (0, 0, 0, a)
 * to the emissive target unless it sets its own value; blending then lets
 * translucent and opaque surfaces in front of a light hide its glow.
 *
 * At the end of the view the targets are resolved (MSAA), the emissive target
 * is blurred by a down/up-sample chain and the result is added to the scene
 * while it is copied into the view rectangle of the default framebuffer. The
 * HUD, menus and screen tints are drawn afterwards and are not affected.
 *
 * Soft particles: after the opaque world the depth buffer is copied into a
 * texture that the effect shader reads to fade billboards near geometry.
 *
 * B2 (gl3_fxlight.c, r_om_fxradiance): additive lights also fill a linear
 * target that is composited into the scene after SSAO. The switch off leaves
 * the display-space add in this file as it was.
 */

#include "header/local.h"
#include "../../../common/header/om_fxcfg.h"
#include "gl3_dofpick.h"

#define POST_MAXLEVELS 7

/* float colour targets that GLES 3.0 cannot render to without EXT_color_buffer_half_float (the half-size fog,
   the mirrors): RGBA8 there, the effects work instead of switching themselves off */
#ifdef YQ2_GL3_GLES3
#define OM_RT_FMT GL_RGBA8
#define OM_RT_TYPE GL_UNSIGNED_BYTE
#else
#define OM_RT_FMT GL_RGBA16F
#define OM_RT_TYPE GL_HALF_FLOAT
#endif


gl3post_t gl3post;

static cvar_t *r_om_ssgi, *r_om_ssgi_fog, *giPreset;
static cvar_t *r_om_softtone, *r_om_shadow_chroma;
#ifndef YQ2_GL3_GLES3
static cvar_t *r_om_air_auto, *r_om_air_natural, *r_om_air_env;
static float airSkyLuma = -1;
static qboolean SkyPaintedSun(vec3_t dir, vec3_t color);
#endif
static cvar_t *r_om_bloom, *r_om_bloom_threshold, *r_om_bloom_intensity, *r_om_bloom_radius;
static cvar_t *r_om_bloom_surfscale, *r_om_bloom_ghoulmin, *r_om_bloom_fullbright, *r_om_bloom_fx;
static cvar_t *r_om_bloom_fromscene, *r_om_softparticles, *r_om_softparticles_dist;
static cvar_t *r_om_softparticles_add, *r_om_post_debug, *r_om_gputime;
static cvar_t *r_om_overbright, *r_om_overbright_scale, *r_om_overbright_models;
static cvar_t *r_om_hdr, *r_om_hdr_key, *r_om_hdr_adapt, *r_om_hdr_min, *r_om_hdr_max, *r_om_hdr_saturation;
static cvar_t *r_om_hdr_overbright, *r_om_hdr_debug, *r_om_hdr_adapt_strength;
static cvar_t *r_om_hdr_shadows, *r_om_hdr_brightness;

static qboolean VolFogWanted(void);
static void VolFogShutdown(void);
static qboolean BeamsWanted(void);
static void BeamsBeginView(void);
static void BeamShutdown(void);
static qboolean SSAOWanted(void);
static void SSAOShutdown(void);
static qboolean ssaomark; /* r_om_ssao runs this view: the weapon is marked in the stencil */
static qboolean ssaodone; /* applied once, before smoke; the later call is a no-op */
static qboolean SSRWanted(void);
static void SSRShutdown(void);
static void FxaaShutdown(void);
static void SmaaShutdown(void);
static void UpShutdown(void);
static cvar_t *r_om_renderscale, *r_om_upscale_sharp, *r_om_upscale, *r_om_fxaa, *r_om_postaa;
static void WXShutdown(void);
static void SSAODeleteTargets(void);
static void SSRDeleteTargets(void);
static void MirrorShutdown(void);
static void TimersShutdown(void);
static void SSRKeepColour(void);
static void DofShutdown(void);
static void TaaShutdown(void);
static void ProbesUniforms(GLuint prog);
void GL3_Probes_Uniforms(GLuint prog);
void GL3_Probes_BindSamplers(GLuint prog);
static void ProbesShutdown(void);
static cvar_t *r_om_ssr, *r_om_ssr_wet, *r_om_ssr_debug, *r_om_ssr_dist, *r_om_ssr_quality;
static cvar_t *r_om_ssr_glint, *r_om_ssr_damp, *r_om_ssr_smooth, *r_om_ssr_temporal, *r_om_ssr_ripple, *r_om_ssr_checker;

static struct
{
	qboolean failed;
	int w, h, samples;
	GLuint fbo, resolvefbo[3], depthfbo;
	GLuint rbcolor, rbemis, rbmat, rbdepth;
	GLuint texcolor, texemis, texmat, texdepthcopy;
	qboolean mat;           /* r_om_ssr: the targets have the material attachment (2) */

	int nlevels, lw[POST_MAXLEVELS], lh[POST_MAXLEVELS];
	int chainw, chainh;
	GLuint levelfbo[POST_MAXLEVELS], leveltex[POST_MAXLEVELS];

	GLuint vao;
	GLuint progdown, progup, progcomp;
	GLint down_tex, down_rect, down_half, down_mode, down_knee, down_clamp;
	GLint up_tex, up_rect, up_half;
	GLint comp_scene, comp_bloom, comp_emis, comp_rect, comp_intensity, comp_mode;
	GLint comp_hdr, comp_exp, comp_sat, comp_grade, comp_tune;

	/* r_om_hdr: float scene, log luminance with mipmaps, exposure adapted over time (1x1 ping-pong) */
	qboolean hdr;           /* the targets were made with a float scene */
	GLuint lumtex, lumfbo, exptex[2], expfbo[2];
	int expcur;
	float exptime;
	GLuint proglum, progexp;
	GLint lum_tex, lum_rect, exp_lum, exp_prev, exp_params, exp_rect, exp_neutral;

	qboolean bound, bloomthis, depthcopied;
	qboolean radialComposited; /* only subtract fog that was actually drawn */
	qboolean tinthandled; /* r_om_hitfx: the composite drew the game's screen tint this frame */
	qboolean nvhandled;   /* r_om_nightvision: the composite drew the night vision this frame */
	float nvon;           /* the time night vision came on (0 = off) */
	/* r_om_water 2: half-size copy of the scene under translucent water (refraction), made at the first such
	   surface of the view (GL_TEXTURE11) */
	qboolean watercopied;
	qboolean waterbound; /* GL_TEXTURE11 holds the water copy (the glass copy takes the unit too) */
	GLuint texwater, waterfbo;
	/* r_om_glass: the scene drawn so far under a pane of glass (full size; half on phones), made again for a pane
	   over another one (gl3_glass.c) */
	GLuint texglass, glassfbo;
	int glassw, glassh;
	qboolean glasshdr;
	int waterw, waterh;
	qboolean waterhdr;
	qboolean depthfinal;    /* the depth copy holds the finished view (r_om_ssao made it) */
	int vx, vy, vw, vh;
	int wx, wy, ww, wh;      /* the view in the window (vx.. are in the scene targets, smaller with r_om_renderscale) */
	qboolean scaled;
} P;

/* ------------------------------------------------------------------
 * measurement: r_om_gputime 1 prints the mean GPU time of the frames
 * (BeginFrame to the buffer swap) every 100 frames, "OMGPU <ms>", as the
 * frame rate is capped (vid_maxfps 999). Timer queries (GL 3.3 /
 * ARB_timer_query; GLES: EXT_disjoint_timer_query, e.g. Adreno / Mali)
 * are looked up at first use.
 * ------------------------------------------------------------------ */

#ifndef GL_TIME_ELAPSED
#define GL_TIME_ELAPSED 0x88BF
#endif
#ifndef GL_GPU_DISJOINT_EXT
#define GL_GPU_DISJOINT_EXT 0x8FBB
#endif

#ifndef APIENTRY
#define APIENTRY
#endif

typedef void (APIENTRY *pfnGetQueryObjectui64v)(GLuint, GLenum, GLuint64 *);

/* the timer query entry points: core / ARB names on desktop GL, the EXT names on GLES */
static void *
TimerProc(const char *name)
{
#ifdef YQ2_GL3_GLES3
	char ext[64];
	GLint i, n = 0;

	glGetIntegerv(GL_NUM_EXTENSIONS, &n);

	for (i = 0; i < n; i++)
	{
		if (!strcmp((const char *)glGetStringi(GL_EXTENSIONS, i), "GL_EXT_disjoint_timer_query"))
		{
			snprintf(ext, sizeof(ext), "%sEXT", name);
			return GL3_GetProcAddress(ext);
		}
	}

	return NULL;
#else
	return GL3_GetProcAddress(name);
#endif
}

/* GLES: a disjoint event (clock change, power state) makes the results in flight meaningless */
static qboolean
TimerDisjoint(void)
{
#ifdef YQ2_GL3_GLES3
	GLint d = 0;

	glGetIntegerv(GL_GPU_DISJOINT_EXT, &d);
	return d != 0;
#else
	return false;
#endif
}

#define GPUQ 4

static struct
{
	qboolean tried, inquery;
	pfnGetQueryObjectui64v getui64;
	GLuint q[GPUQ];
	qboolean issued[GPUQ];
	int qi, count;
	double sum;
} T;

void
GL3_Post_GpuTimer(qboolean begin)
{
	if (!r_om_gputime || !r_om_gputime->value)
	{
		if (T.inquery)
		{
			glEndQuery(GL_TIME_ELAPSED);
			T.inquery = false;
		}

		return;
	}

	if (!T.tried)
	{
		T.tried = true;
		T.getui64 = (pfnGetQueryObjectui64v)TimerProc("glGetQueryObjectui64v");

		if (T.getui64)
		{
			glGenQueries(GPUQ, T.q);
		}
		else
		{
			R_Printf(PRINT_ALL, "r_om_gputime: no timer queries\n");
		}
	}

	if (!T.getui64)
	{
		return;
	}

	if (begin && !T.inquery)
	{
		/* the oldest query's result (GPUQ frames ago) */
		if (T.issued[T.qi] && TimerDisjoint())
		{
			memset(T.issued, 0, sizeof(T.issued));
		}

		if (T.issued[T.qi])
		{
			GLuint64 ns = 0;

			T.getui64(T.q[T.qi], GL_QUERY_RESULT, &ns);
			T.sum += (double)ns / 1.0e6;
			T.issued[T.qi] = false;

			if (++T.count >= 100)
			{
				R_Printf(PRINT_ALL, "OMGPU %.3f\n", T.sum / T.count);
				T.sum = 0;
				T.count = 0;
			}
		}

		glBeginQuery(GL_TIME_ELAPSED, T.q[T.qi]);
		T.inquery = true;
	}
	else if (!begin && T.inquery)
	{
		glEndQuery(GL_TIME_ELAPSED);
		T.inquery = false;
		T.issued[T.qi] = true;
		T.qi = (T.qi + 1) % GPUQ;
	}
}

/* r_om_gputime 2: GPU and CPU time of each part of the frame (timestamps at GL3_Post_ProfMark), mean and worst over
   200 frames ("OMPROF"), and every frame whose GPU or CPU time is more than twice the running mean ("OMSPIKE") with
   its parts: where the drops come from */
#ifndef GL_TIMESTAMP
#define GL_TIMESTAMP 0x8E28
#endif

#define PROFMARKS 40

typedef void (APIENTRY *pfnQueryCounter)(GLuint, GLenum);

static struct
{
	qboolean tried;
	pfnQueryCounter counter;
	GLuint q[GPUQ][PROFMARKS];
	const char *name[GPUQ][PROFMARKS];
	double cpu[GPUQ][PROFMARKS];
	int n[GPUQ];
	int cur, frames;
	double sum[PROFMARKS], worst[PROFMARKS], csum[PROFMARKS], cworst[PROFMARKS];
	const char *sname[PROFMARKS];
	int sn;
	double mean, cmean;
} PR;

/* perf tour: every change of r_om_prof_tag prints "OMSPOT <old tag>" with the frames timed since the last change -
   whole frame (wall) and GPU mean/worst and each part's GPU mean(worst) summed by name, so parts that come and go
   (mirrors, lightning) do not restart the sums */
static cvar_t *r_om_prof_tag;

static struct
{
	const char *name[PROFMARKS * 2];
	double sum[PROFMARKS * 2], worst[PROFMARKS * 2];
	int nn, frames, walls, age;
	double gsum, gworst, wsum, wworst, settle;
	char tag[64];
} SP;

static void
SpotFlush(void)
{
	char line[2400];
	size_t len = 0;
	int i;

	if (SP.frames > 0 && SP.walls > 0)
	{
		len += snprintf(line + len, sizeof(line) - len, "OMSPOT %s frames %d wall %.2f(%.1f) settle %.1f gpu %.2f(%.1f) |", SP.tag,
			SP.frames, SP.wsum / SP.walls, SP.wworst, SP.settle, SP.gsum / SP.frames, SP.gworst);

		for (i = 0; i < SP.nn && len < sizeof(line) - 40; i++)
		{
			len += snprintf(line + len, sizeof(line) - len, " %s %.2f(%.1f)", SP.name[i], SP.sum[i] / SP.frames,
				SP.worst[i]);
		}

		R_Printf(PRINT_ALL, "%s\n", line);
	}

	memset(&SP, 0, sizeof(SP));
	Q_strlcpy(SP.tag, r_om_prof_tag->string, sizeof(SP.tag));
}

static void
ProfCollect(int f)
{
	GLuint64 t[PROFMARKS];
	double gpu = 0, cpu = 0;
	int i, n = PR.n[f];

	if (n < 2)
	{
		return;
	}

	for (i = 0; i < n; i++)
	{
		T.getui64(PR.q[f][i], GL_QUERY_RESULT, &t[i]);
	}

	gpu = (double)(t[n - 1] - t[0]) / 1.0e6;
	cpu = PR.cpu[f][n - 1] - PR.cpu[f][0];

	/* a frame with other parts than the ones being summed starts the sums again */
	if (PR.sn != n - 1)
	{
		memset(PR.sum, 0, sizeof(PR.sum));
		memset(PR.worst, 0, sizeof(PR.worst));
		memset(PR.csum, 0, sizeof(PR.csum));
		memset(PR.cworst, 0, sizeof(PR.cworst));
		PR.frames = 0;
		PR.sn = n - 1;
	}

	for (i = 1; i < n; i++)
	{
		double g = (double)(t[i] - t[i - 1]) / 1.0e6, c = PR.cpu[f][i] - PR.cpu[f][i - 1];

		PR.sname[i - 1] = PR.name[f][i];
		PR.sum[i - 1] += g;
		PR.csum[i - 1] += c;
		PR.worst[i - 1] = fmax(PR.worst[i - 1], g);
		PR.cworst[i - 1] = fmax(PR.cworst[i - 1], c);

		if (SP.tag[0])
		{
			int k;

			for (k = 0; k < SP.nn && strcmp(SP.name[k], PR.name[f][i]); k++)
			{
			}

			if (k == SP.nn && SP.nn < PROFMARKS * 2)
			{
				SP.name[SP.nn++] = PR.name[f][i];
			}

			if (k < SP.nn)
			{
				SP.sum[k] += g;
				SP.worst[k] = fmax(SP.worst[k], g);
			}
		}
	}

	if (SP.tag[0])
	{
		SP.frames++;
		SP.gsum += gpu;
		SP.gworst = fmax(SP.gworst, gpu);
	}

	if (PR.mean > 0 && (gpu > PR.mean * 2.0 + 1.0 || cpu > PR.cmean * 2.0 + 1.0))
	{
		char line[2400];
		size_t len = 0;

		len += snprintf(line + len, sizeof(line) - len, "OMSPIKE gpu %.2f (mean %.2f) cpu %.2f (mean %.2f):", gpu, PR.mean,
			cpu, PR.cmean);

		for (i = 1; i < n && len < sizeof(line) - 40; i++)
		{
			len += snprintf(line + len, sizeof(line) - len, " %s %.2f/%.2f", PR.name[f][i],
				(double)(t[i] - t[i - 1]) / 1.0e6, PR.cpu[f][i] - PR.cpu[f][i - 1]);
		}

		R_Printf(PRINT_ALL, "%s\n", line);
	}

	PR.mean = PR.mean > 0 ? PR.mean * 0.95 + gpu * 0.05 : gpu;
	PR.cmean = PR.cmean > 0 ? PR.cmean * 0.95 + cpu * 0.05 : cpu;

	if (++PR.frames >= 200)
	{
		char line[2400];
		size_t len = 0;

		len += snprintf(line + len, sizeof(line) - len, "OMPROF gpu/cpu mean(worst):");

		for (i = 0; i < PR.sn && len < sizeof(line) - 48; i++)
		{
			len += snprintf(line + len, sizeof(line) - len, " %s %.2f(%.1f)/%.2f(%.1f)", PR.sname[i], PR.sum[i] / PR.frames,
				PR.worst[i], PR.csum[i] / PR.frames, PR.cworst[i]);
		}

		R_Printf(PRINT_ALL, "%s\n", line);
		PR.sn = 0;
	}
}

void
GL3_Post_ProfMark(const char *name)
{
	double now;
	int f;

	if (!r_om_gputime || r_om_gputime->value < 2 || !T.getui64)
	{
		return;
	}

	if (!PR.tried)
	{
		PR.tried = true;
		PR.counter = (pfnQueryCounter)TimerProc("glQueryCounter");

		if (PR.counter)
		{
			glGenQueries(GPUQ * PROFMARKS, &PR.q[0][0]);
		}
	}

	if (!PR.counter)
	{
		return;
	}

	now = GL3_LoadClockMs();

	/* "frame" starts the next frame: the oldest one's results are read first (GPUQ frames ago); the whole frame
	   (game, sound and the rest of the client too) is timed from one start to the next */
	if (!strcmp(name, "frame"))
	{
		static double last, fmean;
		double t = now;

		if (last > 0)
		{
			double dt = t - last;

			if (fmean > 0 && dt > fmean * 2.0 + 2.0)
			{
				R_Printf(PRINT_ALL, "OMHITCH frame %.1f ms (mean %.1f)\n", dt, fmean);
			}

			fmean = fmean > 0 ? fmean * 0.95 + dt * 0.05 : dt;

			if (SP.tag[0] && ++SP.age <= 30)
			{
				SP.settle = fmax(SP.settle, dt); /* the first frames at a new place (uploads, first sight) */
			}
			else if (SP.tag[0])
			{
				SP.walls++;
				SP.wsum += dt;
				SP.wworst = fmax(SP.wworst, dt);
			}
		}

		last = t;

		if (r_om_prof_tag->modified)
		{
			r_om_prof_tag->modified = false;
			SpotFlush();
		}
		PR.cur = (PR.cur + 1) % GPUQ;

		if (TimerDisjoint())
		{
			memset(PR.n, 0, sizeof(PR.n)); /* timestamps in flight span a clock change */
		}

		if (PR.n[PR.cur])
		{
			ProfCollect(PR.cur);
		}

		PR.n[PR.cur] = 0;
	}

	f = PR.cur;

	if (PR.n[f] >= PROFMARKS)
	{
		return;
	}

	PR.counter(PR.q[f][PR.n[f]], GL_TIMESTAMP);
	PR.name[f][PR.n[f]] = name;
	PR.cpu[f][PR.n[f]] = now;
	PR.n[f]++;
}

/* ------------------------------------------------------------------
 * fragment shader wrapper (used by gl3_shaders.c and gl3_ghoulemu.c)
 * ------------------------------------------------------------------ */

static void
Append(char **buf, size_t *len, size_t *cap, const char *s)
{
	size_t n = strlen(s);

	if (*len + n + 1 > *cap)
	{
		size_t c = (*cap ? *cap : 4096);
		char *p;

		while (*len + n + 1 > c)
		{
			c *= 2;
		}

		p = realloc(*buf, c);

		if (!p)
		{
			return;
		}

		*buf = p;
		*cap = c;
	}

	memcpy(*buf + *len, s, n + 1);
	*len += n;
}

/*
 * Returns a malloc'd fragment source (without the version line): the
 * emissive output declaration, the shader with "void main()" renamed and a new
 * main that gives the emissive output its default. NULL when the shader has
 * not exactly one main (then the caller compiles it unchanged).
 */
char *
GL3_Post_WrapFragment(const char *src, const char *src2)
{
	char *joined = NULL, *out = NULL, *m;
	size_t jl = 0, jc = 0, ol = 0, oc = 0;
	const char *decl;

	Append(&joined, &jl, &jc, src ? src : "");
	Append(&joined, &jl, &jc, src2 ? src2 : "");

	if (!joined)
	{
		return NULL;
	}

	m = strstr(joined, "void main()");

	if (!m || strstr(m + 1, "void main()") || !strstr(joined, "outColor"))
	{
		free(joined);
		return NULL;
	}

	memcpy(m, "void omMn()", 11); /* same length: "void main()" */

#ifdef YQ2_GL3_GLES3
	{
		/* two outputs need explicit locations in GLSL ES */
		char *oc0 = strstr(joined, "out vec4 outColor;");

		if (!oc0)
		{
			free(joined);
			return NULL;
		}

		*oc0 = '\0';
		Append(&out, &ol, &oc, "layout(location = 1) out vec4 outEmissive;\n");
		Append(&out, &ol, &oc, "layout(location = 2) out vec4 outMaterial;\n");
		Append(&out, &ol, &oc, "layout(location = 3) out vec4 outFxLight;\n");
		Append(&out, &ol, &oc, joined);
		Append(&out, &ol, &oc, "layout(location = 0) out vec4 outColor;");
		Append(&out, &ol, &oc, oc0 + strlen("out vec4 outColor;"));
	}
	(void)decl;
#else
	decl = "out vec4 outEmissive;\nout vec4 outMaterial;\nout vec4 outFxLight;\n";
	Append(&out, &ol, &oc, decl);
	Append(&out, &ol, &oc, joined);
#endif

	Append(&out, &ol, &oc,
		"\nvoid main()\n{\n"
		"\toutEmissive = vec4(0.0, 0.0, 0.0, -1.0);\n"
		/* r_om_ssr: reflectivity, roughness x reflectivity (world shaders); nothing reflects by default */
		"\toutMaterial = vec4(0.0, 0.0, 0.0, -1.0);\n"
		/* B2: not written means "no light of my own". Before omMn, so a shader write of the light survives. */
		"\toutFxLight = vec4(0.0, 0.0, 0.0, -1.0);\n"
		"\tomMn();\n"
		/* r_om_hdr: a float scene target does not clamp what the shader writes; alpha out of 0..1 or negative
		   colour would break blending (an 8-bit target clamped them); colour above 1 is the HDR headroom */
		"\toutColor = vec4(clamp(outColor.rgb, 0.0, 64.0), clamp(outColor.a, 0.0, 1.0));\n"
		"\tif (outEmissive.a < 0.0) outEmissive = vec4(0.0, 0.0, 0.0, outColor.a);\n"
		"\tif (outMaterial.a < 0.0) outMaterial = vec4(0.0, 0.0, 0.0, outColor.a);\n"
		/* Alpha blend then dims a light behind this surface. A shader that wrote the light keeps its write. */
		"\tif (outFxLight.a < 0.0) outFxLight = vec4(0.0, 0.0, 0.0, outColor.a);\n"
		"}\n");

	free(joined);
	return out;
}

/* desktop GL: output locations before linking (GLSL ES uses layout qualifiers) */
void
GL3_Post_BindOutputs(GLuint prog)
{
#ifndef YQ2_GL3_GLES3
	glBindFragDataLocation(prog, 0, "outColor");
	glBindFragDataLocation(prog, 1, "outEmissive");
	glBindFragDataLocation(prog, 2, "outMaterial");
	glBindFragDataLocation(prog, 3, "outFxLight"); /* B2: missing name is harmless */
#else
	(void)prog;
#endif
}

/* ------------------------------------------------------------------
 * emissive sources
 * ------------------------------------------------------------------ */

/* SURF_LIGHT world faces: the emissive weight of the face (0 = none) */
float
GL3_Post_SurfEmissive(const msurface_t *surf)
{
	float v;
	gl3image_t *img;

	if (!gl3post.bloom || !surf->texinfo)
	{
		return 0.0f;
	}

	/* the little lamps (red / green indicators, lit buttons and switches), by the texture's name: many are not
	   marked as light or only faintly (castle red lights: value 2), and they sit in dark corners - they glow by
	   their own lit pixels and get their glints (r_om_glints); an "off" frame is dark and stays dark */
	img = surf->texinfo->image;

	if (img)
	{
		if (!img->omlamp)
		{
			char n[MAX_QPATH];
			const char *b;
			int i;

			for (i = 0; img->name[i] && (i < MAX_QPATH - 1); i++)
			{
				n[i] = (char)tolower((unsigned char)img->name[i]);
			}

			n[i] = 0;
			b = strrchr(n, '/');
			b = b ? b + 1 : n;
			img->omlamp = (strstr(b, "redlight") || strstr(b, "greenlight") || strstr(b, "bluelight") ||
				strstr(b, "light_tiny") || strstr(b, "blink") ||
				((strstr(b, "button") || strstr(b, "switch")) && (strstr(b, "_on") || strstr(b, "_off") ||
				strstr(b, "green") || strstr(b, "red")))) ? 2 : 1;
		}

		/* 100 + the weight: the world shader takes the texture's own colour */
		if (img->omlamp == 2)
		{
			return 100.0f + 2.5f * r_om_bloom_surfscale->value;
		}
	}

	if (!(surf->texinfo->flags & SURF_LIGHT))
	{
		return 0.0f;
	}

	/* the light value of the face, 1000 being a strong source */
	v = surf->texinfo->value / 1000.0f;
	v = Q_max(0.35f, Q_min(v, 1.0f));

	return v * r_om_bloom_surfscale->value;
}

/*
 * omEmis of the effect shader and the Ghoul emulation shader:
 * (x, y, z, mode); mode 0 = (0, 0, 0, a), 1 = colour * x, 2 = constant xyz.
 * Multiplying blends get the neutral constant of their blend function.
 */
void
GL3_Post_EmisForBlend(GLenum src, GLenum dst, qboolean blend, float glow, float out[4])
{
	out[0] = out[1] = out[2] = out[3] = 0.0f;

	if (!gl3post.bloom || !blend)
	{
		if (gl3post.bloom && (glow > 0.0f))
		{
			out[0] = glow;
			out[3] = 1.0f;
		}

		return;
	}

	if ((dst == GL_ONE) && ((src == GL_ONE) || (src == GL_SRC_ALPHA)))
	{
		/* additive: a light by its nature */
		out[0] = (glow > 0.0f) ? glow : r_om_bloom_fx->value;
		out[3] = 1.0f;
	}
	else if (src == GL_DST_COLOR)
	{
		/* dst * src (ZERO) or 2 dst * src (SRC_COLOR) */
		out[0] = out[1] = out[2] = (dst == GL_SRC_COLOR) ? 0.5f : 1.0f;
		out[3] = 2.0f;
	}
	else if ((src == GL_ZERO) && (dst == GL_SRC_COLOR))
	{
		out[0] = out[1] = out[2] = 1.0f;
		out[3] = 2.0f;
	}
	else if (src == GL_ZERO)
	{
		/* dst * (1 - src): 0 keeps the glow */
		out[3] = 2.0f;
	}
	else if (glow > 0.0f)
	{
		out[0] = glow;
		out[3] = 1.0f;
	}
}

void
GL3_Post_FxEmis(int blend, float out[4])
{
	switch (blend)
	{
		case 0:
			GL3_Post_EmisForBlend(GL_ONE, GL_ZERO, false, 0, out);
			break;
		case 2:
			GL3_Post_EmisForBlend(GL_ONE, GL_ONE, true, 0, out);
			break;
		case 3:
			GL3_Post_EmisForBlend(GL_ZERO, GL_ONE_MINUS_SRC_COLOR, true, 0, out);
			break;
		case 4:
			GL3_Post_EmisForBlend(GL_DST_COLOR, GL_ZERO, true, 0, out);
			break;
		case 5:
			GL3_Post_EmisForBlend(GL_DST_COLOR, GL_SRC_COLOR, true, 0, out);
			break;
		default:
			GL3_Post_EmisForBlend(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, true, 0, out);
			break;
	}
}

/*
 * SoF Buddy-style overbright (GFX-modern.md section 11, non-original option): the lightmap light is
 * multiplied after the colour table (1.0 = authentic, SPEC-410); the frame clamps the result
 */
/* r_om_hdr: float scene target, exposure and filmic curve (not in GLES3 builds) */
static qboolean
HDRWanted(void)
{
#ifdef YQ2_GL3_GLES3
	return false;
#else
	return r_om_hdr && (r_om_hdr->value != 0);
#endif
}

float
GL3_Post_Overbright(void)
{
	float s;

	if (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES)
	{
		return 1.0f;
	}

	/* r_om_hdr: the lightmaps get headroom above white, the filmic curve compresses it instead of clipping */
	if (HDRWanted() && !P.failed && (r_fullbright->value == 0))
	{
		s = r_om_hdr_overbright->value;
		return (s < 1.0f) ? 1.0f : ((s > 4.0f) ? 4.0f : s);
	}

	if (!r_om_overbright || !r_om_overbright->value)
	{
		return 1.0f;
	}

	s = r_om_overbright_scale->value;
	return (s < 1.0f) ? 1.0f : ((s > 4.0f) ? 4.0f : s);
}

float
GL3_Post_OverbrightModels(void)
{
	return (r_om_overbright_models && r_om_overbright_models->value) ? GL3_Post_Overbright() : 1.0f;
}

float
GL3_Post_GhoulMin(void)
{
	return r_om_bloom_ghoulmin ? r_om_bloom_ghoulmin->value : 0.5f;
}

float
GL3_Post_FullbrightScale(void)
{
	return r_om_bloom_fullbright ? r_om_bloom_fullbright->value : 0.0f;
}

/* soft particle fade for an effect batch: 0 none, 1 alpha, 2 colour (additive / darkening blends) */
int
GL3_Post_SoftMode(int blend, qboolean billboard, qboolean depthtest)
{
	if (!gl3post.soft || !billboard || !depthtest)
	{
		return 0;
	}

	if (blend == 1)
	{
		return 1;
	}

	if (((blend == 2) || (blend == 3)) && r_om_softparticles_add->value)
	{
		return 2;
	}

	return 0;
}

void
GL3_Post_SoftUniforms(GLint uparams, GLint uview, int mode)
{
	float d = Q_max(r_om_softparticles_dist->value, 1.0f);

	/* depth of the window coordinate z -> eye distance D / (ndc + C) */
	glUniform4f(uparams, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2],
		gl3depthmin, gl3depthmax);
	glUniform4f(uview, 1.0f / (float)P.w, 1.0f / (float)P.h, d, (float)mode);
}

/* ------------------------------------------------------------------
 * GL objects
 * ------------------------------------------------------------------ */

static const char *post_vs =
	"uniform vec4 rect;\n"
	"out vec2 uv;\n"
	"out vec2 vuv;\n"
	"void main()\n"
	"{\n"
	"	vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
	"	vuv = p * 0.5 + 0.5;\n"
	"	uv = rect.xy + vuv * rect.zw;\n"
	"	gl_Position = vec4(p, 0.0, 1.0);\n"
	"}\n";

static const char *post_down_fs =
	"uniform sampler2D tex;\n"
	"uniform vec2 halfpx;\n"
	"uniform int mode;\n"   /* 0 plain, 1 emissive knee, 2 scene threshold (debug) */
	"uniform float knee;\n"
	"uniform vec4 clampuv;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"vec3 S(vec2 p) { return texture(tex, clamp(p, clampuv.xy, clampuv.zw)).rgb; }\n"
	"void main()\n"
	"{\n"
	"	vec3 c = S(uv) * 4.0 + S(uv - halfpx) + S(uv + halfpx) + S(uv + vec2(halfpx.x, -halfpx.y)) +\n"
	"		S(uv - vec2(halfpx.x, -halfpx.y));\n"
	"	c *= 0.125;\n"
	"	if (mode == 1) c = max(c - vec3(knee), vec3(0.0)) / max(1.0 - knee, 0.05);\n"
	"	else if (mode == 2) { float l = max(c.r, max(c.g, c.b)); c *= clamp((l - 0.8) * 5.0, 0.0, 1.0); }\n"
	"	outColor = vec4(c, 1.0);\n"
	"}\n";

static const char *post_up_fs =
	"uniform sampler2D tex;\n"
	"uniform vec2 halfpx;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec3 c = texture(tex, uv + vec2(-halfpx.x * 2.0, 0.0)).rgb;\n"
	"	c += texture(tex, uv + vec2(-halfpx.x, halfpx.y)).rgb * 2.0;\n"
	"	c += texture(tex, uv + vec2(0.0, halfpx.y * 2.0)).rgb;\n"
	"	c += texture(tex, uv + vec2(halfpx.x, halfpx.y)).rgb * 2.0;\n"
	"	c += texture(tex, uv + vec2(halfpx.x * 2.0, 0.0)).rgb;\n"
	"	c += texture(tex, uv + vec2(halfpx.x, -halfpx.y)).rgb * 2.0;\n"
	"	c += texture(tex, uv + vec2(0.0, -halfpx.y * 2.0)).rgb;\n"
	"	c += texture(tex, uv + vec2(-halfpx.x, -halfpx.y)).rgb * 2.0;\n"
	"	outColor = vec4(c / 12.0, 1.0);\n"
	"}\n";

static const char *post_comp_fs =
	"uniform sampler2D scene;\n"
	"uniform sampler2D bloom;\n"
	"uniform sampler2D emis;\n"
	"uniform sampler2D exptex;\n"
	"uniform float intensity;\n"
	"uniform int mode;\n"    /* 0 scene, 1 scene + bloom, 2 emissive target, 3 bloom only */
	"uniform int hdr;\n"     /* r_om_hdr: exposure and the filmic curve */
	"uniform float saturation;\n"
	"uniform vec4 grade;\n"  /* -, shadow gamma, brightness, r_om_overbright (linear) */
	"uniform vec4 omTune;\n" /* x gamma, y film shoulder, z soft tone strength, w shadow desaturation */
	/* r_om_look (gl3_look.c): the picture graded in float instead of SoF's 8-bit colour table */
	"uniform int look;\n"
	"uniform vec4 look0;\n"  /* exposure (EV), contrast, camera saturation, camera share (r_om_camera) */
	"uniform vec4 look1;\n"  /* white balance rgb, menu contrast power */
	"uniform vec4 look2;\n"  /* plain saturation, -, -, menu gamma power (1 - vid_gamma) */
	"uniform vec4 look3;\n"  /* vignette, grain, time, LUT strength */
	"uniform vec4 look4;\n"  /* aspect, LUT size, -, menu brightness offset */
	"uniform sampler2D lut;\n"
	/* r_om_motionblur: camera motion blur (the film shutter). The depth of the finished view (weapon included) gives
	   each pixel its view-space point (mbP: P00 P11 P22 P32 of the projection); mbM takes it to the previous frame's
	   clip space. mb0: on, exposure / frame time, longest blur (view uv), depth of the near mask (the weapon and hands
	   move with the camera); mb1: view size in pixels */
	"uniform sampler2D mbdepth;\n"
	"uniform vec4 mb0;\n"
	"uniform vec4 mb1;\n"
	"uniform vec4 mbP;\n"
	"uniform mat4 mbM;\n"
	"uniform vec4 rect;\n"
	/* r_om_lens: x chromatic aberration, y ghosts and halo, z lens dirt, w aspect of the view */
	"uniform vec4 lens;\n"
	/* r_om_lens_ghosts, r_om_lens_halo: x the chain of ghosts, y the halo ring, each a factor on lens.y */
	"uniform vec2 lensgh;\n"
	/* r_om_hitfx: the game's screen tint (rgb, alpha); x 1 = a hit */
	"uniform vec4 tint;\n"
	"uniform vec4 nvis;\n"
	/* r_om_dof: x 1 scope centre-nearest, 2 cutscene subject focus; y focus distance; z aperture in pixels
	   where the point is twice as far as the focus; w largest circle. dofb is GL3_DOF_CINE_BAND, used only when x > 1.5 */
	"uniform vec4 dof;\n"
	"uniform float dofb;\n"
	"uniform vec4 tintk;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float Luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }\n"
	/* the scene seen through an open shutter: up to 8 taps along the pixel's motion, centred, jittered per pixel (no
	   steps), in linear light (the target holds display-encoded colour); taps on the weapon are left out. A still
	   camera costs one depth fetch */
	/* the lens: red and blue focus a little apart towards the frame's edges (radius squared, none in the middle) */
	"vec3 LensScene(vec2 tuv)\n"
	"{\n"
	"	vec3 c = texture(scene, tuv).rgb;\n"
	/* Keep fine relief under the softer curve. Limit the gain at silhouettes;
	   sample before bloom, never sharpen the blurred frame or an adjacent view. */
	"	if (look != 0 && omTune.z > 0.0) {\n"
	"		vec2 px = 1.0 / vec2(textureSize(scene, 0));\n"
	"		vec2 lo = max(rect.xy + 0.5*px, tuv - px);\n"
	"		vec2 hi = min(rect.xy + rect.zw - 0.5*px, tuv + px);\n"
	"		vec3 sum = texture(scene, vec2(lo.x, tuv.y)).rgb + texture(scene, vec2(hi.x, tuv.y)).rgb\n"
	"		         + texture(scene, vec2(tuv.x, lo.y)).rgb + texture(scene, vec2(tuv.x, hi.y)).rgb;\n"
	"		float y = Luma(c), detail = y - 0.25*Luma(sum);\n"
	"		c *= 1.0 + 0.22*omTune.z * detail / (0.10 + abs(y) + 4.0*abs(detail));\n"
	"	}\n"
	"	if (lens.x <= 0.0) return c;\n"
	"	vec2 dv = (vuv - 0.5) * vec2(lens.w, 1.0);\n"
	"	vec2 o = (vuv - 0.5) * dot(dv, dv) * lens.x * 0.012 * rect.zw;\n"
	"	if (dot(o, o) * 1e6 < 0.25) return c;\n"
	"	c.r = texture(scene, clamp(tuv + o, rect.xy, rect.xy + rect.zw)).r;\n"
	"	c.b = texture(scene, clamp(tuv - o, rect.xy, rect.xy + rect.zw)).b;\n"
	"	return c;\n"
	"}\n"
	/* ghosts and a halo of what glows (the bloom image holds only emissive light: lamps, flashes, fire), mirrored
	   through the centre as the elements of a lens reflect it, each element its own tint and size; fades towards the
	   edge of the image */
	/* only what stands out: a lamp's core, not the general glow of a lit room (a subway car's row of windows or a lit
	   corridor mirrored whole through the centre washed the frame) */
	"vec3 GhostSrc(vec2 p)\n"
	"{\n"
	"	vec3 b = texture(bloom, p).rgb * intensity;\n"
	"	float l = max(max(b.r, b.g), b.b);\n"
	"	return b * smoothstep(0.25, 0.9, l);\n"
	"}\n"
	/* how much of the frame glows (nine fixed taps, the same texels for every pixel): the more lights in view, the
	   less each one flares - a lens flares from one strong light, many lights would only veil the picture */
	"float GlowField()\n"
	"{\n"
	"	float s = 0.0;\n"
	"	for (int i = 0; i < 9; i++)\n"
	"	{\n"
	"		vec3 b = texture(bloom, vec2(0.2 + 0.3 * float(i % 3), 0.2 + 0.3 * float(i / 3))).rgb * intensity;\n"
	"		s += max(max(b.r, b.g), b.b);\n"
	"	}\n"
	"	return s / 9.0;\n"
	"}\n"
	"vec3 LensGhosts(vec2 v)\n"
	"{\n"
	"	vec2 g = vec2(1.0) - v;\n"
	"	vec2 dir = g - 0.5;\n"
	"	vec3 acc = vec3(0.0);\n"
	"	if (lensgh.x > 0.0)\n"
	"	{\n"
	"		vec3 gh = GhostSrc(0.5 + dir * 0.55) * vec3(0.9, 0.55, 0.3) * (1.0 - smoothstep(0.0, 0.5, length(dir * 0.55)));\n"
	"		gh += GhostSrc(0.5 - dir * 0.3) * vec3(0.35, 0.65, 0.9) * (1.0 - smoothstep(0.0, 0.5, length(dir * 0.3)));\n"
	"		gh += GhostSrc(0.5 + dir * 1.45) * vec3(0.5, 0.8, 0.45) * 0.6 * (1.0 - smoothstep(0.1, 0.55, length(dir * 1.45)));\n"
	"		acc += gh * lensgh.x;\n"
	"	}\n"
	/* the halo: a thin ring a set distance from the centre, from the light on the far side */
	"	if (lensgh.y > 0.0)\n"
	"	{\n"
	"		float dl = length(dir * vec2(lens.w, 1.0));\n"
	"		vec2 hd = dl > 1e-4 ? dir / dl : vec2(0.0);\n"
	"		vec2 hp = g - hd * vec2(1.0 / lens.w, 1.0) * 0.42;\n"
	"		float hw = pow(1.0 - min(abs(length((hp - 0.5) * vec2(lens.w, 1.0)) - 0.42) * 5.0, 1.0), 4.0);\n"
	"		acc += GhostSrc(hp) * vec3(0.7, 0.75, 1.0) * hw * 0.5 * lensgh.y;\n"
	"	}\n"
	"	return acc * 0.6;\n"
	"}\n"
	/* dust and smudges on the front element: seen only where bright light falls on it (a mask on the bloom) */
	"float LHash(vec2 p) { vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }\n"
	"float LNoise(vec2 p)\n"
	"{\n"
	"	vec2 i = floor(p), f = fract(p);\n"
	"	f = f * f * (3.0 - 2.0 * f);\n"
	"	return mix(mix(LHash(i), LHash(i + vec2(1.0, 0.0)), f.x), mix(LHash(i + vec2(0.0, 1.0)), LHash(i + vec2(1.0)), f.x), f.y);\n"
	"}\n"
	/* smudges: two octaves of value noise, thresholded into soft blobs (8 hashes; only where something glows) */
	"float LensDirt(vec2 v)\n"
	"{\n"
	"	vec2 p = v * vec2(lens.w, 1.0);\n"
	"	float n = LNoise(p * 4.0 + 17.0) * 0.65 + LNoise(p * 13.0 + 3.0) * 0.35;\n"
	"	return 0.15 + smoothstep(0.5, 0.78, n);\n"
	"}\n"
	/* depth of field (cut scenes, the scope): each pixel's circle of confusion from its distance to the focus (thin
	   lens: |d - f| / d), gathered over a 16-tap golden-angle spiral in linear light; a nearer tap counts only where its
	   own circle reaches this pixel (an object in focus does not smear over the blurred background) */
	"float DofDist(vec2 s) { return mbP.w / ((texture(mbdepth, s).r * 2.0 - 1.0) + mbP.z); }\n"
	"float DofCoc(float dd)\n"
	"{\n"
	"	float dev;\n"
	"	if (dd < 24.0) return 0.0;\n" /* GL3_DOF_NEAR_REJECT: the view weapon */
	"	dev = abs(dd - dof.y) / dd;\n"
	"	if (dof.x > 1.5) dev = max(0.0, dev - dofb);\n" /* GL3_DofCoc cinematic band */
	"	return min(dof.w, dof.z * dev);\n"
	"}\n"
	"vec3 DofScene(vec2 tuv)\n"
	"{\n"
	"	vec3 c0 = texture(scene, tuv).rgb;\n"
	"	float dd = DofDist(tuv);\n"
	"	float coc = DofCoc(dd);\n"
	"	if (coc < 0.75) return c0;\n"
	"	vec3 c1 = max(c0, vec3(0.0));\n"
	"	vec3 acc = c1 * c1;\n"
	"	float ws = 1.0;\n"
	"	float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853;\n"
	"	vec2 px = rect.zw / mb1.xy;\n"
	/* 8 taps on the mip chain of the frame (made only while the depth of field is on): each tap already the mean of
	   a cell about as wide as the gap between taps - smooth, few taps, few cache misses */
	"	float lod = max(0.0, log2(coc * 0.45));\n"
	"	for (int i = 0; i < 8; i++)\n"
	"	{\n"
	"		float r = sqrt((float(i) + 0.5) / 8.0) * coc;\n"
	"		float a = float(i) * 2.3999632 + j;\n"
	"		vec2 s = clamp(tuv + vec2(cos(a), sin(a)) * r * px, rect.xy, rect.xy + rect.zw);\n"
	"		float sd = DofDist(s);\n"
	"		float w = sd >= dd - 2.0 ? 1.0 : clamp(DofCoc(sd) - r + 1.0, 0.0, 1.0);\n"
	"		if (sd < 24.0) w = 0.0;\n"
	"		vec3 c = max(textureLod(scene, s, lod).rgb, vec3(0.0));\n"
	"		acc += c * c * w;\n"
	"		ws += w;\n"
	"	}\n"
	"	return sqrt(acc / ws);\n"
	"}\n"
	"vec3 MotionScene(vec2 tuv)\n"
	"{\n"
	"	vec3 c0 = LensScene(tuv);\n"
	"	if (mb0.x <= 0.0) return c0;\n"
	"	float z = texture(mbdepth, tuv).r;\n"
	"	if (z < mb0.w) return c0;\n"
	"	vec2 ndc = vuv * 2.0 - 1.0;\n"
	"	float vz = -mbP.w / ((z * 2.0 - 1.0) + mbP.z);\n"
	"	vec4 pc = mbM * vec4(-ndc.x * vz / mbP.x, -ndc.y * vz / mbP.y, vz, 1.0);\n"
	"	if (pc.w <= 0.01) return c0;\n"
	"	vec2 mv = (vuv - (pc.xy / pc.w * 0.5 + 0.5)) * mb0.y;\n"
	"	float ml = length(mv);\n"
	"	if (ml > mb0.z) mv *= mb0.z / ml;\n"
	"	if (length(mv * mb1.xy) < 0.75) return c0;\n"
	"	vec2 tv = mv * rect.zw;\n"
	/* taps by the blur's length: one per ~5 pixels, 3..8 (most motion is short); squares for linear light (close to
	   the 2.2 curve, a highlight still smears bright) */
	"	float n = clamp(floor(length(mv * mb1.xy) * 0.2), 3.0, 8.0);\n"
	"	float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;\n"
	"	vec3 c1 = max(c0, vec3(0.0));\n"
	"	vec3 acc = c1 * c1;\n"
	"	float wsum = 1.0;\n"
	"	for (int i = 0; i < 8; i++)\n"
	"	{\n"
	"		if (float(i) >= n) break;\n"
	"		float t = (float(i) + 0.5 + j) / n - 0.5;\n"
	"		vec2 s = clamp(tuv + tv * t, rect.xy, rect.xy + rect.zw);\n"
	"		if (texture(mbdepth, s).r < mb0.w) continue;\n"
	"		vec3 c = max(texture(scene, s).rgb, vec3(0.0));\n"
	"		acc += c * c;\n"
	"		wsum += 1.0;\n"
	"	}\n"
	"	return sqrt(acc / wsum);\n"
	"}\n"
	/* shoulder only: unchanged up to 0.6 (linear), above it rolls off smoothly towards white (the plain picture: the
	   original mid tones and shadows) */
	"vec3 Shoulder(vec3 x)\n"
	"{\n"
	"	float T = omTune.y;\n"
	"	float span = max(1.0 - T, 0.001);\n"
	"	vec3 s = T + span * (1.0 - exp(-(x - T) / span));\n"
	"	return mix(x, s, step(T, x));\n"
	"}\n"
	/* the film camera: ACES RRT+ODT (Stephen Hill's fit, sRGB -> AP1 -> sRGB), pre-scaled so mid grey 0.18 stays 0.18;
	   bright colours desaturate towards white the way film does */
	"vec3 Camera(vec3 x)\n"
	"{\n"
	"	const mat3 I = mat3(0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777);\n"
	"	const mat3 O = mat3(1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602);\n"
	"	vec3 v = I * (x * 1.4619);\n"
	"	v = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);\n"
	"	return clamp(O * v, 0.0, 1.0);\n"
	"}\n"
	/* a tint that keeps the luminance */
	/* the LUT strip: N slices of N x N, blue across the slices */
	"vec3 Lut(vec3 c, float n)\n"
	"{\n"
	"	float b = clamp(c.b, 0.0, 1.0) * (n - 1.0), b0 = floor(b), b1 = min(b0 + 1.0, n - 1.0);\n"
	"	vec2 p = vec2(clamp(c.r, 0.0, 1.0) * (n - 1.0) + 0.5, clamp(c.g, 0.0, 1.0) * (n - 1.0) + 0.5) / vec2(n * n, n);\n"
	"	vec3 a = texture(lut, p + vec2(b0 / n, 0.0)).rgb, d = texture(lut, p + vec2(b1 / n, 0.0)).rgb;\n"
	"	return mix(a, d, b - b0);\n"
	"}\n"
	"float Hash(vec2 p) { vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }\n"
	"vec3 Grade(vec3 c, float autoexp)\n"
	"{\n"
	/* the scene is display-encoded: to linear, exposure (auto, grade, menu brightness) */
	"	float gam = max(omTune.x, 0.001);\n"
	"	vec3 l = pow(max(c, vec3(0.0)), vec3(gam)) * autoexp * exp2(look0.x) * grade.w;\n"
	/* Compress strong lights before the camera clips them. Scale all channels
	   together, preserving their ratios and unit slope at the knee. */
	"	if (omTune.z > 0.0) {\n"
	"		float peak = max(max(l.r, l.g), l.b);\n"
	"		float excess = max(peak - 0.32, 0.0);\n"
	"		l *= (0.32 + excess / (1.0 + 0.42*omTune.z*excess)) / max(peak, 0.32);\n"
	"	}\n"
	/* the plain picture: the shoulder curve */
	"	vec3 p = Shoulder(max(mix(vec3(Luma(l)), l, look2.x), vec3(0.0)));\n"
	/* the camera: white balance, saturation, contrast around mid grey, the filmic curve */
	"	vec3 w = l * look1.rgb;\n"
	"	w = max(mix(vec3(Luma(w)), w, look0.z), vec3(0.0));\n"
	"	w = 0.18 * pow(w / 0.18, vec3(look0.y));\n"
	/* the film curve presses the dark tones (0.02 -> 0.006): SoF's dark rooms went black. Below mid grey the
	   camera follows the plain curve (the original shadows), the film shoulder and colour from there up */
	"	vec3 cw = Camera(w);\n"
	"	cw = mix(Shoulder(w), cw, smoothstep(0.008, 0.12, Luma(w)));\n"
	"	l = (look0.w > 0.0) ? mix(p, cw, look0.w) : p;\n"
	"	vec3 d = pow(l, vec3(1.0 / gam));\n"
	/* Lift low tones, not black. Leave headroom for saturated colours. */
	"	if (omTune.z > 0.0)\n"
	"		d *= 1.0 + 0.30*omTune.z * (1.0 - smoothstep(0.05, 0.55, Luma(d))) * (1.0 - max(max(d.r,d.g),d.b));\n"
	/* the menu's gamma, contrast and brightness as SoF's colour table had them (SPEC-413 В§9), in float: v^(1-g), an S
	   curve of power k around the middle, an offset */
	"	d = pow(max(d, vec3(0.0)), vec3(look2.a));\n"
	"	vec3 e = pow(abs(2.0 * d - 1.0), vec3(look1.a));\n"
	/* the offset lifts what is already lit, not black (on the finished picture a plain offset turned every black
	   into grey; SoF's table added it to the texture and the light separately) */
	"	d = 0.5 + 0.5 * sign(d - 0.5) * e;\n"
	"	d = clamp(d + look4.w * (1.0 - d) * smoothstep(0.0, 0.2, d) * 2.0, 0.0, 1.0);\n"
#ifndef YQ2_GL3_GLES3
	/* A bright single-channel signal can have low luma. Protect it by peak instead. */
	"	if (omTune.w > 0.0) {\n"
	"		float peak = max(max(d.r, d.g), d.b);\n"
	"		float shade = 1.0 - smoothstep(0.12, 0.62, peak);\n"
	"		d = mix(d, vec3(Luma(d)), 0.45 * omTune.w * look0.w * shade);\n"
	"	}\n"
#endif
	"	if (look3.w > 0.0) d = mix(d, Lut(d, look4.y), look3.w);\n"
	"	vec2 v = (vuv - 0.5) * vec2(look4.x, 1.0);\n"
	"	d *= 1.0 - look3.x * smoothstep(0.25, 0.95, length(v));\n"
	/* film grain, stronger in the dark, and a dither against banding in the deep shadows */
	"	float g = Hash(gl_FragCoord.xy + fract(look3.z * 7.13) * 512.0) - 0.5;\n"
	"	if (omTune.z > 0.0) {\n"
	/* Spatial, one-level dither instead of reinforcing the animated grain. */
	"		float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;\n"
	"		d += g * look3.y * (1.0 - 0.6 * Luma(d)) + noise / 255.0;\n"
	"	} else d += g * (look3.y * (1.0 - 0.6 * Luma(d)) + 1.0 / 255.0);\n"
	"	return clamp(d, 0.0, 1.0);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	vec3 c;\n"
	"	if (mode == 2) c = texture(emis, uv).rgb;\n"
	"	else if (mode == 3) c = texture(bloom, vuv).rgb * intensity;\n"
	"	else\n"
	"	{\n"
	"		c = dof.x > 0.5 ? DofScene(uv) : MotionScene(uv);\n"
	"		if (mode == 1)\n"
	"		{\n"
	"			vec3 bl = texture(bloom, vuv).rgb * intensity;\n"
	"			float calm = (lens.y > 0.0 || lens.z > 0.0) ? 1.0 / (1.0 + 10.0 * GlowField()) : 1.0;\n"
	/* the dirt lights up only under a strong light, not over every glowing wall */
	"			float bm = max(max(bl.r, bl.g), bl.b);\n"
	"			c += bl * ((lens.z > 0.0 && bm > 0.1) ? 1.0 + lens.z * LensDirt(vuv) * smoothstep(0.1, 0.8, bm) * calm : 1.0);\n"
	"			if (lens.y > 0.0) c += LensGhosts(vuv) * lens.y * calm;\n"
	"		}\n"
	"		if (look != 0)\n"
	"			c = Grade(c, hdr == 1 ? texture(exptex, vec2(0.5)).r : 1.0);\n"
	"		else if (hdr == 1)\n"
	"		{\n"
	/* the scene is display-encoded (the shaders applied vid_gamma): to linear, expose, curve, back */
	"			float gam = max(omTune.x, 0.001);\n"
	"			vec3 l = pow(max(c, vec3(0.0)), vec3(gam)) * texture(exptex, vec2(0.5)).r * grade.z * grade.w;\n"
	"			l = Shoulder(l);\n"
	"			float y = dot(l, vec3(0.2126, 0.7152, 0.0722));\n"
	"			l = clamp(mix(vec3(y), l, saturation), 0.0, 1.0);\n"
	/* shadow gamma in display space: below 1 opens the dark tones, white stays white */
	"			c = pow(pow(l, vec3(1.0 / gam)), vec3(grade.y));\n"
	"		}\n"
	/* r_om_vivid without HDR (phones): brightness, saturation and the shadow gamma on the finished picture - the bright,
	   saturated look of the PlayStation ports at the cost of a few ALU per pixel */
	"		else if (hdr == 2)\n"
	"		{\n"
	"			vec3 l = c * grade.z;\n"
	"			float y = dot(l, vec3(0.2126, 0.7152, 0.0722));\n"
	"			l = clamp(mix(vec3(y), l, saturation), 0.0, 1.0);\n"
	"			c = pow(l, vec3(grade.y));\n"
	"		}\n"
	"	}\n"
	/* r_om_nightvision: an image intensifier tube instead of the green noise multiply - the luminance amplified and
	   rolled off, a P43 phosphor (yellow-green), scintillation noise per pixel and frame (stronger in the dark), the round
	   field of the tube; nvis: x on, y gain (with the power-up surge), z time, w flicker */
	"	if (nvis.x > 0.5)\n"
	"	{\n"
	"		vec2 tv = (vuv - 0.5) * vec2(lens.w, 1.0);\n"
	"		float l = Luma(c) * nvis.y;\n"
	"		l = l / (1.0 + 0.35 * l);\n"
	"		float ns = Hash(gl_FragCoord.xy + fract(nvis.z * 13.7) * 977.0) - 0.5;\n"
	"		l = max(l + ns * (0.16 - 0.08 * l), 0.0) * nvis.w;\n"
	"		float tube = 1.0 - smoothstep(0.42, 0.62, length(tv));\n"
	"		c = vec3(0.55, 1.0, 0.42) * l * (0.25 + 0.75 * tube);\n"
	"	}\n"
	/* r_om_hitfx: the screen tint of the game (r_newrefdef.blend) here instead of a flat fill over the frame. tintk.x 1:
	   a hit (red) - the picture loses its colour, the edges sink into a dark red, the middle stays readable (the MGS5
	   way); else the plain fill the game asked for (pickups, water) */
	"	if (tint.a > 0.0)\n"
	"	{\n"
	"		if (tintk.x > 0.5)\n"
	"		{\n"
	"			vec2 tv = (vuv - 0.5) * vec2(lens.w, 1.0);\n"
	"			float edge = smoothstep(0.18, 0.95, length(tv));\n"
	"			float t = clamp(tint.a * 1.6, 0.0, 1.0);\n"
	"			c = mix(c, vec3(Luma(c)), t * 0.7);\n"
	"			c = mix(c, c * vec3(1.0, 0.82, 0.8), t * 0.6);\n"
	"			c = mix(c, c * vec3(0.5, 0.05, 0.04) + vec3(0.09, 0.0, 0.0), edge * t);\n"
	"		}\n"
	"		else\n"
	"			c = mix(c, tint.rgb, tint.a);\n"
	"	}\n"
	"	outColor = vec4(c, 1.0);\n"
	"}\n";

/* r_om_hdr: log luminance of the view (linear), averaged by the mipmaps */
static const char *post_lum_fs =
	"uniform sampler2D tex;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec3 l = pow(max(texture(tex, uv).rgb, vec3(0.0)), vec3(2.2));\n"
	"	if (any(isnan(l)) || any(isinf(l))) l = vec3(0.0);\n"   /* one bad pixel must not blacken the whole exposure */
	/* the centre counts more (what one looks at), the edges less */
	"	vec2 d = vuv - 0.5;\n"
	"	float w = 1.0 - dot(d, d) * 1.6;\n"
	"	outColor = vec4(log(max(dot(l, vec3(0.2126, 0.7152, 0.0722)), 1e-4)) * w, w, 0.0, 1.0);\n"
	"}\n";

/* r_om_hdr: the exposure this frame from the mean log luminance, eased towards over time */
static const char *post_exp_fs =
	"uniform sampler2D lum;\n"
	"uniform sampler2D prev;\n"
	"uniform vec4 params;\n"   /* key, ease factor (0..1), min, max of the adaptation */
	"uniform vec2 neutral;\n"  /* exposure that keeps the original mid tones, adaptation strength */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec2 m = textureLod(lum, vec2(0.5), 16.0).rg;\n"
	"	float avg = exp(m.x / max(m.y, 1e-4)) * neutral.x;\n"
	/* gentle: dark places are lifted a little, bright ones brought down a little, the map's mood stays */
	"	float target = neutral.x * clamp(pow(params.x / max(avg, 1e-5), neutral.y), params.z, params.w);\n"
	"	float p = texture(prev, vec2(0.5)).r;\n"
	"	outColor = vec4(p <= 0.0 ? target : mix(p, target, params.y), 0.0, 0.0, 1.0);\n"
	"}\n";

static GLuint
CompilePost(GLenum type, const char *src)
{
#ifdef YQ2_GL3_GLES3
	const char *version = GL3_GLES_HEADER;
#else
	const char *version = "#version 150\n";
#endif
	const char *srcs[3] = {version, src, NULL};
	int nsrc = 2;
	GLuint s = glCreateShader(type);
	GLint ok = 0;
#ifdef YQ2_GL3_GLES3
	/* GLSL ES needs a location on every output of a shader with several (desktop: glBindFragDataLocation) */
	static const char *const outs[4][2] = {{"out vec4 outColor;", "layout(location = 0) out vec4 outColor;"},
		{"out vec4 outEmissive;", "layout(location = 1) out vec4 outEmissive;"},
		{"out vec4 outEmis;", "layout(location = 1) out vec4 outEmis;"},
		{"out vec4 outMaterial;", "layout(location = 2) out vec4 outMaterial;"}};
	char *fix = NULL;

	if ((type == GL_FRAGMENT_SHADER) && !strstr(src, "layout(location"))
	{
		size_t len = strlen(src) + 128;
		int k;

		fix = malloc(len);

		if (fix)
		{
			Q_strlcpy(fix, src, len);

			for (k = 0; k < 4; k++)
			{
				char *at = strstr(fix, outs[k][0]);
				size_t ol = strlen(outs[k][0]), nlen = strlen(outs[k][1]);

				if (at && (strlen(fix) + nlen - ol < len))
				{
					memmove(at + nlen, at + ol, strlen(at + ol) + 1);
					memcpy(at, outs[k][1], nlen);
				}
			}

			srcs[1] = fix;
		}
	}
#endif

#ifdef YQ2_GL3_GLES3
	/* r_om_fs_mediump bit 2 (measurement aid): post fragment shaders in half precision, r_om_fs_mpmask picks them by
	   their compile order (printed as OMPOSTFS). Phone (Adreno 610, tsr1 standard view 26.4 ms): the volfog march
	   -1.9 ms but its world positions need highp, EASU -1.2 ms, the volfog upsample +5.6 ms, composite 0 */
	if ((type == GL_FRAGMENT_SHADER) && ((int)ri.Cvar_Get("r_om_fs_mediump", "0", 0)->value & 2))
	{
		static int fsn;
		int idx = fsn++;
		const char *u = strstr(src, "uniform sampler");
		unsigned mask = (unsigned)ri.Cvar_Get("r_om_fs_mpmask", "16777215", 0)->value;
		qboolean on = idx < 24 && ((mask >> idx) & 1);

		R_Printf(PRINT_ALL, "OMPOSTFS %d %s len %d %.48s\n", idx, on ? "mediump" : "highp", (int)strlen(src),
			u ? u : src);
		if (on)
		{
			srcs[2] = srcs[1];
			srcs[1] = "precision mediump float;\n";
			nsrc = 3;
		}
	}
#endif
	glShaderSource(s, nsrc, srcs, NULL);
	glCompileShader(s);
#ifdef YQ2_GL3_GLES3
	free(fix);
#endif
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "GL3 post: shader compile failed: %s\n", log);
		glDeleteShader(s);
		return 0;
	}

	return s;
}

static GLuint
LinkPost(const char *fs)
{
	GLuint v = CompilePost(GL_VERTEX_SHADER, post_vs), f = CompilePost(GL_FRAGMENT_SHADER, fs), p;
	GLint ok = 0;

	if (!v || !f)
	{
		return 0;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
#ifndef YQ2_GL3_GLES3
	glBindFragDataLocation(p, 0, "outColor");
#endif
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "GL3 post: link failed: %s\n", log);
		glDeleteProgram(p);
		return 0;
	}

	return p;
}

static qboolean
CreatePrograms(void)
{
	if (P.progcomp)
	{
		return true;
	}

	P.progdown = LinkPost(post_down_fs);
	P.progup = LinkPost(post_up_fs);
	P.progcomp = LinkPost(post_comp_fs);
	P.proglum = LinkPost(post_lum_fs);
	P.progexp = LinkPost(post_exp_fs);

	if (!P.progdown || !P.progup || !P.progcomp || !P.proglum || !P.progexp)
	{
		return false;
	}

	P.comp_hdr = glGetUniformLocation(P.progcomp, "hdr");
	P.comp_exp = glGetUniformLocation(P.progcomp, "exptex");
	P.comp_sat = glGetUniformLocation(P.progcomp, "saturation");
	P.comp_grade = glGetUniformLocation(P.progcomp, "grade");
	P.comp_tune = glGetUniformLocation(P.progcomp, "omTune");
	P.lum_tex = glGetUniformLocation(P.proglum, "tex");
	P.lum_rect = glGetUniformLocation(P.proglum, "rect");
	P.exp_lum = glGetUniformLocation(P.progexp, "lum");
	P.exp_prev = glGetUniformLocation(P.progexp, "prev");
	P.exp_params = glGetUniformLocation(P.progexp, "params");
	P.exp_rect = glGetUniformLocation(P.progexp, "rect");
	P.exp_neutral = glGetUniformLocation(P.progexp, "neutral");

	P.down_tex = glGetUniformLocation(P.progdown, "tex");
	P.down_rect = glGetUniformLocation(P.progdown, "rect");
	P.down_half = glGetUniformLocation(P.progdown, "halfpx");
	P.down_mode = glGetUniformLocation(P.progdown, "mode");
	P.down_knee = glGetUniformLocation(P.progdown, "knee");
	P.down_clamp = glGetUniformLocation(P.progdown, "clampuv");
	P.up_tex = glGetUniformLocation(P.progup, "tex");
	P.up_rect = glGetUniformLocation(P.progup, "rect");
	P.up_half = glGetUniformLocation(P.progup, "halfpx");
	P.comp_scene = glGetUniformLocation(P.progcomp, "scene");
	P.comp_bloom = glGetUniformLocation(P.progcomp, "bloom");
	P.comp_emis = glGetUniformLocation(P.progcomp, "emis");
	P.comp_rect = glGetUniformLocation(P.progcomp, "rect");
	P.comp_intensity = glGetUniformLocation(P.progcomp, "intensity");
	P.comp_mode = glGetUniformLocation(P.progcomp, "mode");

	glGenVertexArrays(1, &P.vao);
	return true;
}

static void
DeleteTargets(void)
{
	int i;

	/* B2: unbind the light target before this framebuffer name is deleted */
	GL3_FxLight_Detach();

	/* the SSAO / SSR framebuffers attach the scene colour and depth: with new scene targets (r_om_hdr toggled) the
	   driver hands out the same names again, their keys matched and they kept drawing into the deleted ones */
	SSAODeleteTargets();
	SSRDeleteTargets();

	if (P.fbo) glDeleteFramebuffers(1, &P.fbo);
	for (i = 0; i < 3; i++)
	{
		if (P.resolvefbo[i]) glDeleteFramebuffers(1, &P.resolvefbo[i]);
		P.resolvefbo[i] = 0;
	}
	if (P.depthfbo) glDeleteFramebuffers(1, &P.depthfbo);
	if (P.rbcolor) glDeleteRenderbuffers(1, &P.rbcolor);
	if (P.rbemis) glDeleteRenderbuffers(1, &P.rbemis);
	if (P.rbmat) glDeleteRenderbuffers(1, &P.rbmat);
	if (P.rbdepth) glDeleteRenderbuffers(1, &P.rbdepth);
	if (P.texcolor) glDeleteTextures(1, &P.texcolor);
	if (P.texemis) glDeleteTextures(1, &P.texemis);
	if (P.texmat) glDeleteTextures(1, &P.texmat);
	P.rbmat = P.texmat = 0;
	P.mat = false;
	if (P.texdepthcopy) glDeleteTextures(1, &P.texdepthcopy);
	if (P.waterfbo) glDeleteFramebuffers(1, &P.waterfbo);
	if (P.texwater) glDeleteTextures(1, &P.texwater);
	P.waterfbo = P.texwater = 0;
	if (P.glassfbo) glDeleteFramebuffers(1, &P.glassfbo);
	if (P.texglass) glDeleteTextures(1, &P.texglass);
	P.glassfbo = P.texglass = 0;
	P.waterw = P.waterh = 0;
	if (P.lumfbo) glDeleteFramebuffers(1, &P.lumfbo);
	if (P.lumtex) glDeleteTextures(1, &P.lumtex);
	if (P.expfbo[0]) glDeleteFramebuffers(2, P.expfbo);
	if (P.exptex[0]) glDeleteTextures(2, P.exptex);
	P.lumfbo = P.lumtex = P.expfbo[0] = P.expfbo[1] = P.exptex[0] = P.exptex[1] = 0;

	for (i = 0; i < POST_MAXLEVELS; i++)
	{
		if (P.levelfbo[i]) glDeleteFramebuffers(1, &P.levelfbo[i]);
		if (P.leveltex[i]) glDeleteTextures(1, &P.leveltex[i]);
		P.levelfbo[i] = P.leveltex[i] = 0;
	}

	P.fbo = P.depthfbo = 0;
	P.rbcolor = P.rbemis = P.rbdepth = 0;
	P.texcolor = P.texemis = P.texdepthcopy = 0;
	P.w = P.h = 0;
	P.nlevels = 0;
	P.chainw = P.chainh = 0;
}

static GLuint
NewTexture(GLenum ifmt, GLenum fmt, GLenum type, int w, int h, GLenum filter)
{
	GLuint t;

	glGenTextures(1, &t);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = t;
	return t;
}

static GLuint
NewRenderbuffer(GLenum fmt, int w, int h, int samples)
{
	GLuint r;

	glGenRenderbuffers(1, &r);
	glBindRenderbuffer(GL_RENDERBUFFER, r);

	if (samples > 0)
	{
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, fmt, w, h);
	}
	else
	{
		glRenderbufferStorage(GL_RENDERBUFFER, fmt, w, h);
	}

	glBindRenderbuffer(GL_RENDERBUFFER, 0);
	return r;
}

static qboolean
Complete(const char *what)
{
	GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);

	if (st != GL_FRAMEBUFFER_COMPLETE)
	{
		R_Printf(PRINT_ALL, "GL3 post: %s framebuffer incomplete (0x%x), post effects off\n", what, st);
		return false;
	}

	return true;
}

/* the draw buffers of the scene framebuffer (bound): scene, emissive and, for r_om_ssr, the material target.
   B2 adds the light target at location 3. Location N writes draw buffer N, so a shorter list would pour the
   material output into the light. Index 2 stays GL_NONE while the material target is off. */
static void
SceneBuffers(void)
{
	if (GL3_FxLight_Attached())
	{
		GLenum bufs[4];

		bufs[0] = GL_COLOR_ATTACHMENT0;
		bufs[1] = GL_COLOR_ATTACHMENT1;
		bufs[2] = P.mat ? GL_COLOR_ATTACHMENT2 : GL_NONE;
		bufs[3] = GL_COLOR_ATTACHMENT3;
		glDrawBuffers(4, bufs);
	}
	else
	{
		static const GLenum bufs[3] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};

		glDrawBuffers(P.mat ? 3 : 2, bufs);
	}
}

void
GL3_Post_SceneDrawBuffers(void)
{
	SceneBuffers();
}

/* r_om_ssr: this view writes the material target */
/* r_om_hitfx: the screen tint of this frame was drawn by the composite */
qboolean
GL3_Post_TintHandled(void)
{
	return P.tinthandled;
}

/* r_om_nightvision: the night vision of this frame was drawn by the composite */
qboolean
GL3_Post_NVHandled(void)
{
	return P.nvhandled;
}

qboolean
GL3_Post_SSRActive(void)
{
	return P.bound && P.mat;
}

/* r_om_ssao runs this view: it darkens the floor at a character's feet, the Ghoul ground blob's contact part goes */
qboolean
GL3_Post_SSAOActive(void)
{
	return P.bound && ssaomark;
}

/* r_om_ssr: off while a pass modulates faces already drawn (their reflectivity stays) */
void
GL3_Post_MaterialWrites(qboolean on)
{
	if (P.bound && P.mat)
	{
		glColorMaski(2, on, on, on, on);
	}
}

static qboolean
CreateTargets(int w, int h)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	static const GLenum none[1] = {GL_NONE};
	GLint samples = 0;

	DeleteTargets();

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glGetIntegerv(GL_SAMPLES, &samples);
	P.samples = (samples > 1) ? samples : 0;
	P.w = w;
	P.h = h;

	P.hdr = HDRWanted();
	P.mat = SSRWanted();

	if (P.mat)
	{
		P.texmat = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_NEAREST);
	}

	if (P.hdr)
	{
		P.texcolor = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
	}
	else
	{
		P.texcolor = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
	}

	P.texemis = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
	P.rbdepth = NewRenderbuffer(GL_DEPTH24_STENCIL8, w, h, P.samples);

	glGenFramebuffers(1, &P.fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);

	if (P.samples)
	{
		P.rbcolor = NewRenderbuffer(P.hdr ? GL_RGBA16F : GL_RGBA8, w, h, P.samples);
		P.rbemis = NewRenderbuffer(GL_RGBA8, w, h, P.samples);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, P.rbcolor);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, P.rbemis);

		if (P.mat)
		{
			P.rbmat = NewRenderbuffer(GL_RGBA8, w, h, P.samples);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_RENDERBUFFER, P.rbmat);
		}
	}
	else
	{
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.texcolor, 0);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, P.texemis, 0);

		if (P.mat)
		{
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, P.texmat, 0);
		}
	}

	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, P.rbdepth);
	SceneBuffers();

	if (!Complete("scene"))
	{
		return false;
	}

	/* B2: optional. A failure detaches and leaves this framebuffer as it just completed. */
	if (GL3_FxLight_Attach(P.fbo, w, h, P.samples, P.hdr))
	{
		SceneBuffers();
	}

	glClearColor(0, 0, 0, 0);
	glDepthMask(GL_TRUE);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
	glClearColor(1, 0, 0.5, 0.5); /* SPEC-413 default clear colour */

	if (P.samples)
	{
		int i;

		for (i = 0; i < (P.mat ? 3 : 2); i++)
		{
			glGenFramebuffers(1, &P.resolvefbo[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, P.resolvefbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
				(i == 2) ? P.texmat : i ? P.texemis : P.texcolor, 0);
			glDrawBuffers(1, one);

			if (!Complete("resolve"))
			{
				return false;
			}
		}
	}

	/* r_om_hdr: 64x64 log luminance with mipmaps, two 1x1 exposures */
	if (P.hdr)
	{
		static const float zero[4] = {0, 0, 0, 0};
		int i;

		P.lumtex = NewTexture(GL_RG16F, GL_RG, GL_HALF_FLOAT, 64, 64, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glGenerateMipmap(GL_TEXTURE_2D);
		glGenFramebuffers(1, &P.lumfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, P.lumfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.lumtex, 0);
		glDrawBuffers(1, one);

		if (!Complete("hdr luminance"))
		{
			return false;
		}

		for (i = 0; i < 2; i++)
		{
			P.exptex[i] = NewTexture(GL_R32F, GL_RED, GL_FLOAT, 1, 1, GL_NEAREST);
			glGenFramebuffers(1, &P.expfbo[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, P.expfbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.exptex[i], 0);
			glDrawBuffers(1, one);

			if (!Complete("hdr exposure"))
			{
				return false;
			}

			glClearBufferfv(GL_COLOR, 0, zero); /* 0 = take the first measurement as it is */
		}

		P.expcur = 0;
	}

	/* soft particles: depth copy */
	glGenTextures(1, &P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, w, h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = P.texdepthcopy;

	glGenFramebuffers(1, &P.depthfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, P.depthfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, P.texdepthcopy, 0);
	glDrawBuffers(1, none);
	glReadBuffer(GL_NONE);

	if (!Complete("depth copy"))
	{
		return false;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	return true;
}

static qboolean
CreateChain(int vw, int vh)
{
	int i, w = vw / 2, h = vh / 2;
	int want = (int)(4.0f + (r_om_bloom_radius->value > 0 ? r_om_bloom_radius->value : 0.0f) + 0.5f);
#ifdef YQ2_GL3_GLES3
	GLenum ifmt = GL_RGBA8, type = GL_UNSIGNED_BYTE;
#else
	GLenum ifmt = GL_RGBA16F, type = GL_HALF_FLOAT;
#endif

	for (i = 0; i < POST_MAXLEVELS; i++)
	{
		if (P.levelfbo[i]) glDeleteFramebuffers(1, &P.levelfbo[i]);
		if (P.leveltex[i]) glDeleteTextures(1, &P.leveltex[i]);
		P.levelfbo[i] = P.leveltex[i] = 0;
	}

	want = Q_max(2, Q_min(want, POST_MAXLEVELS));
	P.nlevels = 0;

	for (i = 0; i < want; i++)
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		if ((w < 4) || (h < 4))
		{
			break;
		}

		P.lw[i] = w;
		P.lh[i] = h;
		P.leveltex[i] = NewTexture(ifmt, GL_RGBA, type, w, h, GL_LINEAR);
		glGenFramebuffers(1, &P.levelfbo[i]);
		glBindFramebuffer(GL_FRAMEBUFFER, P.levelfbo[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.leveltex[i], 0);
		glDrawBuffers(1, one);

		if (!Complete("bloom"))
		{
			return false;
		}

		P.nlevels++;
		w /= 2;
		h /= 2;
	}

	P.chainw = vw;
	P.chainh = vh;
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	return P.nlevels > 0;
}

/* ------------------------------------------------------------------
 * frame
 * ------------------------------------------------------------------ */

/* samples of the framebuffer the 3D draws go to (alpha-to-coverage needs a multisampled target): set where the
   view's framebuffer is bound, so the draw paths need not ask the driver (glGetIntegerv(GL_SAMPLE_BUFFERS) waited
   for the driver thread once per alpha-tested Ghoul primitive and per world batch) */
int gl3_drawsamples;
static int windowsamples = -1;

/* registered at start so the video menu sees them (the effects also register them on first use) */
static void GlintsCvars(void);
static void SkyraysCvars(void);

void
GL3_Post_Init(void)
{
	GlintsCvars();
	SkyraysCvars();
	r_om_bloom = ri.Cvar_Get("r_om_bloom", "1", CVAR_ARCHIVE);
	r_om_bloom_threshold = ri.Cvar_Get("r_om_bloom_threshold", "0", CVAR_ARCHIVE);
	r_om_bloom_intensity = ri.Cvar_Get("r_om_bloom_intensity", "0.55", CVAR_ARCHIVE);
	r_om_bloom_radius = ri.Cvar_Get("r_om_bloom_radius", "1.5", CVAR_ARCHIVE);
	r_om_bloom_surfscale = ri.Cvar_Get("r_om_bloom_surfscale", "1", CVAR_ARCHIVE);
	r_om_bloom_ghoulmin = ri.Cvar_Get("r_om_bloom_ghoulmin", "0.5", CVAR_ARCHIVE);
	r_om_bloom_fullbright = ri.Cvar_Get("r_om_bloom_fullbright", "1", CVAR_ARCHIVE);
	r_om_bloom_fx = ri.Cvar_Get("r_om_bloom_fx", "1", CVAR_ARCHIVE);
	r_om_bloom_fromscene = ri.Cvar_Get("r_om_bloom_fromscene", "0", CVAR_ARCHIVE);
	r_om_softparticles = ri.Cvar_Get("r_om_softparticles", "0", CVAR_ARCHIVE);
	r_om_softparticles_dist = ri.Cvar_Get("r_om_softparticles_dist", "12", CVAR_ARCHIVE);
	r_om_softparticles_add = ri.Cvar_Get("r_om_softparticles_add", "1", CVAR_ARCHIVE);
	r_om_post_debug = ri.Cvar_Get("r_om_post_debug", "0", 0);
	/* registered here so the console knows them before the first view */
	r_om_renderscale = ri.Cvar_Get("r_om_renderscale", "1", CVAR_ARCHIVE);
	r_om_upscale_sharp = ri.Cvar_Get("r_om_upscale_sharp", "0.25", CVAR_ARCHIVE);
	r_om_upscale = ri.Cvar_Get("r_om_upscale", "2", CVAR_ARCHIVE);
	r_om_fxaa = ri.Cvar_Get("r_om_fxaa", "-1", CVAR_ARCHIVE);
	/* the menu row of the quality preset needs it before the first 3D frame (gl3_main.c ApplyPreset reads it) */
#ifdef YQ2_GL3_GLES3
	ri.Cvar_Get("r_om_preset", "1", CVAR_ARCHIVE);
#else
	giPreset = ri.Cvar_Get("r_om_preset", "0", CVAR_ARCHIVE);
	r_om_air_auto = ri.Cvar_Get("r_om_air_auto", "-1", CVAR_ARCHIVE);
	r_om_air_natural = ri.Cvar_Get("r_om_air_natural", "-1", CVAR_ARCHIVE);
	r_om_air_env = ri.Cvar_Get("r_om_air_env", "-1", CVAR_ARCHIVE);
	r_om_softtone = ri.Cvar_Get("r_om_softtone", "-1", CVAR_ARCHIVE);
	r_om_shadow_chroma = ri.Cvar_Get("r_om_shadow_chroma", "-1", CVAR_ARCHIVE);
	r_om_ssgi = ri.Cvar_Get("r_om_ssgi", "0", CVAR_ARCHIVE);
	r_om_ssgi_fog = ri.Cvar_Get("r_om_ssgi_fog", "1", CVAR_ARCHIVE);
#endif
	r_om_postaa = ri.Cvar_Get("r_om_postaa", "2", CVAR_ARCHIVE); /* the post antialiasing r_om_fxaa runs: 1 FXAA, 2 SMAA 1x (r_om_aa is the anti-aircraft weather) */
	r_om_gputime = ri.Cvar_Get("r_om_gputime", "0", 0);
	r_om_prof_tag = ri.Cvar_Get("r_om_prof_tag", "", 0);
	r_om_overbright = ri.Cvar_Get("r_om_overbright", "0", CVAR_ARCHIVE);
	r_om_overbright_scale = ri.Cvar_Get("r_om_overbright_scale", "2", CVAR_ARCHIVE);
	r_om_overbright_models = ri.Cvar_Get("r_om_overbright_models", "1", CVAR_ARCHIVE);
	r_om_hdr = ri.Cvar_Get("r_om_hdr", "1", CVAR_ARCHIVE);
	r_om_hdr_key = ri.Cvar_Get("r_om_hdr_key", "0.1", CVAR_ARCHIVE);
	r_om_hdr_adapt = ri.Cvar_Get("r_om_hdr_adapt", "1.5", CVAR_ARCHIVE);
	r_om_hdr_adapt_strength = ri.Cvar_Get("r_om_hdr_adapt_strength", "0.35", CVAR_ARCHIVE);
	r_om_hdr_min = ri.Cvar_Get("r_om_hdr_min", "0.7", CVAR_ARCHIVE);
	r_om_hdr_max = ri.Cvar_Get("r_om_hdr_max", "1.6", CVAR_ARCHIVE);
	r_om_hdr_saturation = ri.Cvar_Get("r_om_hdr_saturation", "1.1", CVAR_ARCHIVE);
	r_om_hdr_shadows = ri.Cvar_Get("r_om_hdr_shadows", "0.9", CVAR_ARCHIVE);
	r_om_hdr_brightness = ri.Cvar_Get("r_om_hdr_brightness", "1.1", CVAR_ARCHIVE);
	r_om_hdr_overbright = ri.Cvar_Get("r_om_hdr_overbright", "1", CVAR_ARCHIVE);
	r_om_hdr_debug = ri.Cvar_Get("r_om_hdr_debug", "0", 0);
	GL3_FxLight_Init(); /* B2 r_om_fxradiance */

	memset(&P, 0, sizeof(P));
	memset(&gl3post, 0, sizeof(gl3post));
}

/* vid_restart: the timer queries are names of the old context (r_om_gputime gave GL errors and garbage after it) */
static void
TimersShutdown(void)
{
	int i;

	if (T.tried && T.getui64)
	{
		glDeleteQueries(GPUQ, T.q);
	}

	if (PR.tried && PR.counter)
	{
		for (i = 0; i < GPUQ; i++)
		{
			glDeleteQueries(PROFMARKS, PR.q[i]);
		}
	}

	memset(&T, 0, sizeof(T));
	memset(&PR, 0, sizeof(PR));
}

void
GL3_Post_Shutdown(void)
{
	DeleteTargets();
	GL3_FxLight_Shutdown(); /* B2: after DeleteTargets, which already detached the light target */
	DofShutdown(); /* r_om_dof */
	TaaShutdown(); /* r_om_taa */

	if (P.progdown) glDeleteProgram(P.progdown);
	if (P.progup) glDeleteProgram(P.progup);
	if (P.progcomp) glDeleteProgram(P.progcomp);
	if (P.proglum) glDeleteProgram(P.proglum);
	if (P.progexp) glDeleteProgram(P.progexp);
	if (P.vao) glDeleteVertexArrays(1, &P.vao);
	windowsamples = -1;
	FxaaShutdown();
	SmaaShutdown();
	UpShutdown();
	WXShutdown();
	MirrorShutdown();
	TimersShutdown();
	VolFogShutdown();
	BeamShutdown();
	SSAOShutdown();
	SSRShutdown();
	ProbesShutdown();

	if ((gl3state.currentShaderProgram == P.progdown) || (gl3state.currentShaderProgram == P.progup) ||
		(gl3state.currentShaderProgram == P.progcomp))
	{
		gl3state.currentShaderProgram = 0;
	}

	if (gl3state.currentVAO == P.vao)
	{
		gl3state.currentVAO = 0;
	}

	memset(&P, 0, sizeof(P));
	memset(&gl3post, 0, sizeof(gl3post));
}

/* the view rectangle (window coordinates, GL origin bottom left); true when the post path draws this view */
qboolean
GL3_Post_BeginView(int x, int y, int w, int h)
{
	static const float zero[4] = {0, 0, 0, 0};
	qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);
	qboolean bloom, soft, volfog, beams, ssao;
	int sw = vid.width, sh = vid.height;

	gl3post.active = gl3post.bloom = gl3post.soft = gl3post.volfog = false;
	P.bound = P.depthcopied = P.depthfinal = P.watercopied = false;
	P.radialComposited = false;
	P.tinthandled = false;
	P.nvhandled = false;

	if (windowsamples < 0)
	{
		GLint sb = 0;

		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glGetIntegerv(GL_SAMPLE_BUFFERS, &sb);
		windowsamples = sb;
	}

	gl3_drawsamples = windowsamples; /* the window, unless the post path binds its own framebuffer below */
	ssaomark = false;
	ssaodone = false;
	BeamsBeginView();

	if (P.failed || !r_om_bloom || (r_newrefdef.rdflags & RDF_NOWORLDMODEL) || !gl3_worldmodel)
	{
		return false;
	}

	bloom = (r_om_bloom->value != 0) && !nv;
	soft = (r_om_softparticles->value != 0);
	volfog = VolFogWanted() && !nv;
	beams = BeamsWanted() && !nv;
	ssao = SSAOWanted() && !nv;

	if (!bloom && !soft && !volfog && !beams && !ssao && !HDRWanted() && !(SSRWanted() && !nv) &&
		!(r_newrefdef.rdflags & RDF_MIST_MASK) && !r_om_post_debug->value)
	{
		return false;
	}

	if ((w <= 0) || (h <= 0))
	{
		return false;
	}

	if (!CreatePrograms())
	{
		P.failed = true;
		return false;
	}

	/* r_om_renderscale: the 3D view at a share of the window, brought up by the composite (UpscaleEnd) */
	{
		float rs;

		if (!r_om_renderscale)
		{
			r_om_renderscale = ri.Cvar_Get("r_om_renderscale", "1", CVAR_ARCHIVE);
			r_om_upscale_sharp = ri.Cvar_Get("r_om_upscale_sharp", "0.25", CVAR_ARCHIVE);
			r_om_upscale = ri.Cvar_Get("r_om_upscale", "2", CVAR_ARCHIVE);
		}

		rs = Q_clamp(r_om_renderscale->value, 0.25f, 1.0f);
		sw = (rs >= 0.999f) ? vid.width : Q_max((int)(vid.width * rs + 0.5f), 16);
		sh = (rs >= 0.999f) ? vid.height : Q_max((int)(vid.height * rs + 0.5f), 16);
	}

	P.wx = x;
	P.wy = y;
	P.ww = w;
	P.wh = h;
	P.scaled = (sw != vid.width) || (sh != vid.height);

	if (P.scaled)
	{
		int x1 = (int)((float)(x + w) * sw / vid.width + 0.5f), y1 = (int)((float)(y + h) * sh / vid.height + 0.5f);

		x = (int)((float)x * sw / vid.width + 0.5f);
		y = (int)((float)y * sh / vid.height + 0.5f);
		w = Q_max(x1 - x, 1);
		h = Q_max(y1 - y, 1);
	}

	if ((P.w != sw) || (P.h != sh) || !P.fbo || (P.hdr != HDRWanted()) || (P.mat != SSRWanted()) ||
		GL3_FxLight_Pending(sw, sh, HDRWanted()))
	{
		if (!CreateTargets(sw, sh))
		{
			DeleteTargets();
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			P.failed = true;
			return false;
		}
	}

	if (bloom && ((P.chainw != w) || (P.chainh != h) || !P.nlevels))
	{
		if (!CreateChain(w, h))
		{
			bloom = false;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	glViewport(x, y, w, h);
	glDepthMask(GL_TRUE);

	if (gl_clear->value)
	{
		float c[4] = {0, 0, 0, 0};

		if (gl_ztrick->value)
		{
			c[0] = 1;
			c[2] = c[3] = 0.5f;
		}

		glClearBufferfv(GL_COLOR, 0, c);
	}

	/* gl_ztrick does not clear the default framebuffer; frames without this path would leave
	   stale depth here, so it is cleared to the far value of this frame's depth range */
	{
		float zfar = (gl3depthmin > gl3depthmax) ? 0.0f : 1.0f;

		/* stencil too: r_om_ssao marks the view weapon there */
		glStencilMask(0xff);
		glClearBufferfi(GL_DEPTH_STENCIL, 0, zfar, 0);
	}

	glClearBufferfv(GL_COLOR, 1, zero);

	if (P.mat)
	{
		glColorMaski(2, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glClearBufferfv(GL_COLOR, 2, zero);
	}

	P.bound = true;
	gl3_drawsamples = P.samples;
	P.bloomthis = bloom;
	P.vx = x;
	P.vy = y;
	P.vw = w;
	P.vh = h;
	gl3post.active = true;
	gl3post.bloom = bloom || (r_om_post_debug->value != 0);
	gl3post.soft = soft;
	gl3post.volfog = volfog;
	ssaomark = ssao;
	GL3_FxLight_Begin(P.vx, P.vy, P.vw, P.vh); /* B2: clear the light target for this view */
	return true;
}

/* after the opaque world and the solid models drawn ahead of the fog: the depth
   buffer for soft particles, the volume march and the screen fog (texture unit 7) */
void
GL3_Post_DepthCopy(void)
{
	if (!P.bound || !(gl3post.soft || gl3post.volfog) || P.depthcopied)
	{
		return;
	}

	GL3_Draw3DBatchesNow();
	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
		GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);

	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	P.depthcopied = true;
}

/* Something drew depth after the copy. The next pass that needs it copies again,
   so it fogs the new surface and not the wall behind it. */
void
GL3_Post_DepthStale(void)
{
	P.depthcopied = false;
}

qboolean
GL3_Post_DepthReady(void)
{
	return P.bound && P.depthcopied;
}

/* r_om_water 2: before the first translucent water surface of the view, the scene drawn so far (the world and
   everything farther in the sorted pass: a swimmer under the surface is in it) at half size on GL_TEXTURE11, and
   the depth copy (again: with those models; or the first time - soft particles and the fog may be off, as on the
   phones). False when the post path does not draw this view. */
/* r_om_water_clear: will GL3_Post_WaterCopy work in this view (the solid water goes to the sorted pass then) */
qboolean
GL3_Post_DepthCopyPossible(void)
{
	return P.bound && P.texdepthcopy;
}

/* B3: 1 / framebuffer size, so a card can sample the glass copy at gl_FragCoord. 0 when the view has no target. */
void
GL3_Post_ViewInv(float *invw, float *invh)
{
	if (P.w > 0 && P.h > 0)
	{
		*invw = 1.0f / (float)P.w;
		*invh = 1.0f / (float)P.h;
	}
	else
	{
		*invw = *invh = 0;
	}
}

qboolean
GL3_Post_WaterCopy(void)
{
	int w, h;

	if (!P.bound || !P.texdepthcopy)
	{
		return false;
	}

	if (P.watercopied)
	{
		/* the copy of this view stands: a pane of glass drawn since only took its unit (re-copying the whole view
		   for every water face after a pane cost the jpn1 club aquarium ~3 ms) */
		if (!P.waterbound)
		{
			GL3_SelectTMU(GL_TEXTURE11);
			glBindTexture(GL_TEXTURE_2D, P.texwater);
			GL3_SelectTMU(GL_TEXTURE7);
			glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
			GL3_SelectTMU(GL_TEXTURE0);
			P.waterbound = true;
		}

		return true;
	}

	w = Q_max(P.w / 2, 1);
	h = Q_max(P.h / 2, 1);

	if (!P.texwater || (P.waterw != w) || (P.waterh != h) || (P.waterhdr != P.hdr))
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		if (P.waterfbo) glDeleteFramebuffers(1, &P.waterfbo);
		if (P.texwater) glDeleteTextures(1, &P.texwater);

		P.texwater = P.hdr ? NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR) :
			NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
		glGenFramebuffers(1, &P.waterfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, P.waterfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.texwater, 0);
		glDrawBuffers(1, one);
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		P.waterw = w;
		P.waterh = h;
		P.waterhdr = P.hdr;
	}

	GL3_Draw3DBatchesNow();

	/* multisampled: resolved first (a scaled blit cannot resolve), into the scene colour texture the end of the
	   view resolves into again */
	if (P.samples)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[0]);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.resolvefbo[0]);
	}
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	}

	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.waterfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx / 2, P.vy / 2, (P.vx + P.vw) / 2,
		(P.vy + P.vh) / 2, GL_COLOR_BUFFER_BIT, GL_LINEAR);

	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
		GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);

	GL3_SelectTMU(GL_TEXTURE11);
	glBindTexture(GL_TEXTURE_2D, P.texwater);
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	P.watercopied = P.depthcopied = P.waterbound = true;
	return true;
}

/* r_om_glass: the scene drawn so far (the world, everything farther in the sorted pass) into the glass copy, and the
   depth copy again (with the models); false when the post path does not draw this view */
qboolean
GL3_Post_GlassCopy(const float *box)
{
	int w, h, div, x0, y0, x1, y1;

	if (!P.bound || !P.texdepthcopy)
	{
		return false;
	}

#ifdef YQ2_GL3_GLES3
	div = 2;
#else
	div = 1;
#endif
	w = Q_max(P.w / div, 1);
	h = Q_max(P.h / div, 1);

	if (!P.texglass || (P.glassw != w) || (P.glassh != h) || (P.glasshdr != P.hdr))
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		if (P.glassfbo) glDeleteFramebuffers(1, &P.glassfbo);
		if (P.texglass) glDeleteTextures(1, &P.texglass);

		P.texglass = P.hdr ? NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR) :
			NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
		glGenFramebuffers(1, &P.glassfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, P.glassfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.texglass, 0);
		glDrawBuffers(1, one);
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		P.glassw = w;
		P.glassh = h;
		P.glasshdr = P.hdr;
	}

	GL3_Draw3DBatchesNow();

	/* only the pane's screen box (NDC, the caller adds the refraction's reach): an aquarium of eight panes made three
	   whole-screen colour + depth copies a frame (jpn1 club, ~2 ms). Kept even for the half size copy */
	x0 = P.vx;
	y0 = P.vy;
	x1 = P.vx + P.vw;
	y1 = P.vy + P.vh;

	if (box)
	{
		x0 = Q_max(P.vx + (int)floorf((Q_clamp(box[0], -1.0f, 1.0f) * 0.5f + 0.5f) * P.vw), P.vx) & ~1;
		y0 = Q_max(P.vy + (int)floorf((Q_clamp(box[1], -1.0f, 1.0f) * 0.5f + 0.5f) * P.vh), P.vy) & ~1;
		x1 = Q_min((P.vx + (int)ceilf((Q_clamp(box[2], -1.0f, 1.0f) * 0.5f + 0.5f) * P.vw) + 1) & ~1, P.vx + P.vw);
		y1 = Q_min((P.vy + (int)ceilf((Q_clamp(box[3], -1.0f, 1.0f) * 0.5f + 0.5f) * P.vh) + 1) & ~1, P.vy + P.vh);

		if ((x1 <= x0) || (y1 <= y0))
		{
			GL3_Post_GlassBind();
			return true;
		}
	}

	/* multisampled at half size: resolved first (a scaled blit cannot resolve); at full size the resolve is the copy
	   (same format) */
	if (P.samples && (div != 1))
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[0]);
		glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.resolvefbo[0]);
	}
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	}

	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.glassfbo);
	glBlitFramebuffer(x0, y0, x1, y1, x0 / div, y0 / div, x1 / div, y1 / div, GL_COLOR_BUFFER_BIT,
		(div == 1) ? GL_NEAREST : GL_LINEAR);

	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
	glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	P.depthcopied = true;
	GL3_Post_GlassBind();
	return true;
}

/* the glass copy on GL_TEXTURE11 (the water copy's unit: water drawn later binds its own again) and the depth copy
   on GL_TEXTURE7 */
void
GL3_Post_GlassBind(void)
{
	GL3_SelectTMU(GL_TEXTURE11);
	glBindTexture(GL_TEXTURE_2D, P.texglass);
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	P.waterbound = false; /* unit 11 no longer holds the water copy */
}

static void
DrawQuad(void)
{
	GL3_BindVAO(P.vao);
	glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void
BindTex(GLenum unit, GLuint tex)
{
	GL3_SelectTMU(unit);
	glBindTexture(GL_TEXTURE_2D, tex);

	if (unit == GL_TEXTURE0)
	{
		gl3state.currenttexture = tex;
	}
}

/* tiled GPUs (GLES: Adreno, Mali, PowerVR): the contents of the bound framebuffer's attachment(s) are not needed -
   a pass that overwrites the whole target does not load the old tile contents from memory, and an attachment no
   later pass reads (the scene depth after the view) is not written back. Desktop drivers ignore it; the desktop
   core profile 3.2 has no entry point, so only the GLES build calls it. */
static void
PostDiscard(GLenum attachment)
{
#ifdef YQ2_GL3_GLES3
	glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &attachment);
#else
	(void)attachment;
#endif
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_glints: lens glints of small lights (MGS5)
 *
 * Lamps, indicator lights, blinking switches, coronas: the small bright spots of the emissive target (the bloom
 * levels before they are blurred up: half size minus its wide surround, so lit panels and big light faces stay out)
 * get a thin horizontal streak and a short vertical one in their own colour, added to the bloom. They follow the
 * source, so a blinking lamp blinks its glint. r_om_glints_intensity; r_om_glints_tune "threshold length
 * height surround".
 * ------------------------------------------------------------------ */

static const char *glint_src_fs =
	"uniform sampler2D l0;\n"
	"uniform sampler2D l2;\n"
	"uniform sampler2D l3;\n"
	"uniform vec4 prm;\n"   /* threshold, surround weight */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec3 c = texture(l0, uv).rgb;\n"
	"	vec3 s = 0.5 * (texture(l2, uv).rgb + texture(l3, uv).rgb);\n"
	"	vec3 p = max(c - s * prm.y, 0.0);\n"
	"	float L = max(max(p.r, p.g), p.b);\n"
	"	p *= smoothstep(prm.x, prm.x * 3.0, L);\n"
	/* the lamp's own hue, a little richer */
	"	float m = dot(p, vec3(0.333));\n"
	"	p = max(mix(vec3(m), p, 1.25), 0.0);\n"
	"	outColor = vec4(min(p, vec3(4.0)), 1.0);\n"
	"}\n";

/* the taps of the streaks: every texel on desktops; phones (Adreno 610: 4.5 ms for the 100 taps) every third / every
   second and a half texel, weighted by the step - the same length, a little less smooth */
#ifdef YQ2_GL3_GLES3
#define GLINT_HN "13"
#define GLINT_HS "3.0"
#define GLINT_VN "4"
#define GLINT_VS "2.5"
#else
#define GLINT_HN "40"
#define GLINT_HS "1.0"
#define GLINT_VN "10"
#define GLINT_VS "1.0"
#endif

static const char *glint_streak_fs =
	"uniform sampler2D src;\n"
	"uniform vec4 texel;\n" /* one source texel (x, y); horizontal and vertical falloff (in texels) */
	"uniform vec4 gain;\n"  /* rgb tint * strength */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec3 h = vec3(0.0), v = vec3(0.0);\n"
	"	for (int i = 1; i <= " GLINT_HN "; i++)\n"
	"	{\n"
	"		float fi = float(i) * " GLINT_HS ";\n"
	"		vec2 o = vec2(texel.x * fi, 0.0);\n"
	"		h += (texture(src, uv + o).rgb + texture(src, uv - o).rgb) * exp(-fi / texel.z) * " GLINT_HS ";\n"
	"	}\n"
	"	for (int i = 1; i <= " GLINT_VN "; i++)\n"
	"	{\n"
	"		float fi = float(i) * " GLINT_VS ";\n"
	"		vec2 o = vec2(0.0, texel.y * fi);\n"
	"		v += (texture(src, uv + o).rgb + texture(src, uv - o).rgb) * exp(-fi / texel.w) * " GLINT_VS ";\n"
	"	}\n"
	"	vec3 c = texture(src, uv).rgb;\n"
	/* the long streak cools a little toward its ends, as an anamorphic flare does */
	/* softer than before: the lamp itself is already in the bloom, and a row of lit windows streaked across the frame
	   (tsr1 - "glares in the eyes") */
	"	vec3 r = c * 0.25 + h * mix(vec3(1.0), vec3(0.75, 0.9, 1.2), 0.35) * 0.12 + v * 0.1;\n"
	"	outColor = vec4(r * gain.rgb, 1.0);\n"
	"}\n";

static struct
{
	qboolean failed, have;
	GLuint psrc, pstreak;
	GLuint tex, fbo;
	int w, h;
} GLT;

static cvar_t *r_om_glints, *r_om_glints_intensity, *r_om_glints_tune;

static void
GlintsCvars(void)
{
#ifdef YQ2_GL3_GLES3
	r_om_glints = ri.Cvar_Get("r_om_glints", "1", CVAR_ARCHIVE); /* phones too (2026-11-10) */
#else
	r_om_glints = ri.Cvar_Get("r_om_glints", "1", CVAR_ARCHIVE);
#endif
	r_om_glints_intensity = ri.Cvar_Get("r_om_glints_intensity", "1", CVAR_ARCHIVE);
	r_om_glints_tune = ri.Cvar_Get("r_om_glints_tune", "", 0);
}

static void
GlintsTune(float t[4])
{
	t[0] = 0.08f; /* threshold */
	t[1] = 14.0f; /* horizontal falloff, quarter texels */
	t[2] = 3.0f;  /* vertical falloff */
	t[3] = 1.1f;  /* surround weight */

	if (r_om_glints_tune && r_om_glints_tune->string[0])
	{
		sscanf(r_om_glints_tune->string, "%f %f %f %f", &t[0], &t[1], &t[2], &t[3]);
	}
}

/* in the bloom, after the down chain: the small bright spots into the glint source (quarter size) */
static void
GlintsSource(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	float t[4];
	int w, h;

	GLT.have = false;

	if (!r_om_glints)
		GlintsCvars();

	if (GLT.failed || (r_om_glints->value <= 0) || (r_om_glints_intensity->value <= 0) || (P.nlevels < 4) ||
		(r_newrefdef.rdflags & SOF_RDF_IRGOGGLES))
	{
		return;
	}

	if (!GLT.psrc)
	{
		GLT.psrc = LinkPost(glint_src_fs);
		GLT.pstreak = LinkPost(glint_streak_fs);

		if (!GLT.psrc || !GLT.pstreak)
		{
			R_Printf(PRINT_ALL, "r_om_glints: shader failed, no glints\n");
			GLT.failed = true;
			return;
		}

		GL3_UseProgram(GLT.psrc);
		glUniform1i(glGetUniformLocation(GLT.psrc, "l0"), 0);
		glUniform1i(glGetUniformLocation(GLT.psrc, "l2"), 1);
		glUniform1i(glGetUniformLocation(GLT.psrc, "l3"), 2);
		GL3_UseProgram(GLT.pstreak);
		glUniform1i(glGetUniformLocation(GLT.pstreak, "src"), 0);
	}

	w = P.lw[1];
	h = P.lh[1];

	if (!GLT.tex || (GLT.w != w) || (GLT.h != h))
	{
		if (GLT.fbo) glDeleteFramebuffers(1, &GLT.fbo);
		if (GLT.tex) glDeleteTextures(1, &GLT.tex);
#ifdef YQ2_GL3_GLES3
		GLT.tex = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
#else
		GLT.tex = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
#endif
		glGenFramebuffers(1, &GLT.fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, GLT.fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GLT.tex, 0);
		glDrawBuffers(1, one);

		if (!Complete("glints"))
		{
			GLT.failed = true;
			return;
		}

		GLT.w = w;
		GLT.h = h;
	}

	GlintsTune(t);
	glBindFramebuffer(GL_FRAMEBUFFER, GLT.fbo);
	PostDiscard(GL_COLOR_ATTACHMENT0);
	glViewport(0, 0, w, h);
	glDisable(GL_BLEND);
	GL3_UseProgram(GLT.psrc);
	glUniform4f(glGetUniformLocation(GLT.psrc, "rect"), 0, 0, 1, 1);
	glUniform4f(glGetUniformLocation(GLT.psrc, "prm"), Q_max(t[0], 0.001f), Q_max(t[3], 0.0f), 0, 0);
	BindTex(GL_TEXTURE2, P.leveltex[3]);
	BindTex(GL_TEXTURE1, P.leveltex[2]);
	BindTex(GL_TEXTURE0, P.leveltex[0]);
	DrawQuad();
	GLT.have = true;
}

/* after the up chain: the streaks added into the finished bloom (half size), in the composite's own scale */
static void
GlintsApply(void)
{
	float t[4], k, comp;

	if (!GLT.have)
	{
		return;
	}

	GlintsTune(t);
	comp = r_om_bloom_intensity->value * 2.0f / (float)Q_max(P.nlevels, 1);

	if (comp <= 0.0f)
	{
		return;
	}

	/* the glint's strength on the screen, whatever the bloom's intensity */
	k = Q_clamp(r_om_glints_intensity->value, 0.0f, 4.0f) * 0.5f / comp;

	glBindFramebuffer(GL_FRAMEBUFFER, P.levelfbo[0]);
	glViewport(0, 0, P.lw[0], P.lh[0]);
	GL3_UseProgram(GLT.pstreak);
	glUniform4f(glGetUniformLocation(GLT.pstreak, "rect"), 0, 0, 1, 1);
	glUniform4f(glGetUniformLocation(GLT.pstreak, "texel"), 1.0f / GLT.w, 1.0f / GLT.h, Q_max(t[1], 0.5f),
		Q_max(t[2], 0.5f));
	glUniform4f(glGetUniformLocation(GLT.pstreak, "gain"), k, k, k, 0);
	BindTex(GL_TEXTURE0, GLT.tex);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE);
	DrawQuad();
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
}

static void
Bloom(void)
{
	int i;
	float fw = (float)P.w, fh = (float)P.h;

	/* first level: the emissive target (or the scene for the debug threshold) inside the view */
	GL3_UseProgram(P.progdown);
	glUniform1i(P.down_tex, 0);
	glDisable(GL_BLEND);

	for (i = 0; i < P.nlevels; i++)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, P.levelfbo[i]);
		PostDiscard(GL_COLOR_ATTACHMENT0); /* the down pass writes every texel */
		glViewport(0, 0, P.lw[i], P.lh[i]);

		if (i == 0)
		{
			qboolean scene = (r_om_bloom_fromscene->value != 0);

			BindTex(GL_TEXTURE0, scene ? P.texcolor : P.texemis);
			glUniform4f(P.down_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
			glUniform2f(P.down_half, 1.0f / fw, 1.0f / fh);
			glUniform1i(P.down_mode, scene ? 2 : 1);
			glUniform1f(P.down_knee, Q_max(0.0f, Q_min(r_om_bloom_threshold->value, 0.95f)));
			glUniform4f(P.down_clamp, (P.vx + 0.5f) / fw, (P.vy + 0.5f) / fh, (P.vx + P.vw - 0.5f) / fw,
				(P.vy + P.vh - 0.5f) / fh);
		}
		else
		{
			BindTex(GL_TEXTURE0, P.leveltex[i - 1]);
			glUniform4f(P.down_rect, 0, 0, 1, 1);
			glUniform2f(P.down_half, 1.0f / P.lw[i - 1], 1.0f / P.lh[i - 1]);
			glUniform1i(P.down_mode, 0);
			glUniform4f(P.down_clamp, 0.5f / P.lw[i - 1], 0.5f / P.lh[i - 1], 1.0f - 0.5f / P.lw[i - 1],
				1.0f - 0.5f / P.lh[i - 1]);
		}

		DrawQuad();
	}

	GlintsSource();

	/* up the chain, each level adds the blurred smaller one */
	GL3_UseProgram(P.progup);
	glUniform1i(P.up_tex, 0);
	glUniform4f(P.up_rect, 0, 0, 1, 1);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE);

	for (i = P.nlevels - 2; i >= 0; i--)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, P.levelfbo[i]);
		glViewport(0, 0, P.lw[i], P.lh[i]);
		BindTex(GL_TEXTURE0, P.leveltex[i + 1]);
		glUniform2f(P.up_half, 0.5f / P.lw[i + 1], 0.5f / P.lh[i + 1]);
		DrawQuad();
	}

	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);

	GlintsApply();
}

/* r_om_hdr: mean log luminance of the view, then the exposure eased towards key / mean */
static void
HDRExposure(void)
{
	float fw = (float)P.w, fh = (float)P.h, now = r_newrefdef.time, dt, ease;
	int next = P.expcur ^ 1;

	dt = now - P.exptime;
	if ((dt < 0) || (dt > 0.5f))
	{
		dt = 0.5f;
	}
	P.exptime = now;
	ease = 1.0f - expf(-dt * Q_max(r_om_hdr_adapt->value, 0.01f));

	glDisable(GL_BLEND);
	glBindFramebuffer(GL_FRAMEBUFFER, P.lumfbo);
	glViewport(0, 0, 64, 64);
	GL3_UseProgram(P.proglum);
	glUniform1i(P.lum_tex, 0);
	glUniform4f(P.lum_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	BindTex(GL_TEXTURE0, P.texcolor);
	DrawQuad();
	BindTex(GL_TEXTURE0, P.lumtex);
	glGenerateMipmap(GL_TEXTURE_2D);

	glBindFramebuffer(GL_FRAMEBUFFER, P.expfbo[next]);
	glViewport(0, 0, 1, 1);
	GL3_UseProgram(P.progexp);
	glUniform1i(P.exp_lum, 0);
	glUniform1i(P.exp_prev, 1);
	glUniform4f(P.exp_rect, 0, 0, 1, 1);
	glUniform4f(P.exp_params, Q_max(r_om_hdr_key->value, 0.01f), ease, Q_max(r_om_hdr_min->value, 0.05f),
		Q_max(r_om_hdr_max->value, r_om_hdr_min->value));
	/* neutral keeps the original mid tones (both curves keep mid grey); the lightmap headroom (overbright,
	   display-encoded) is taken back */
	/* r_om_overbright (the brighter light of the menu) is not in the lightmaps while r_om_hdr gives them headroom:
	   it comes back as part of the neutral exposure, so the adaptation measures the brighter scene and the curve
	   rolls off what it pushes past white */
	glUniform2f(P.exp_neutral, 1.0f / powf(GL3_Post_Overbright(), 2.2f) *
		((r_om_overbright && r_om_overbright->value) ? powf(Q_clamp(r_om_overbright_scale->value, 1.0f, 4.0f), 2.2f) : 1.0f),
		Q_max(r_om_hdr_adapt_strength->value, 0.0f));
	BindTex(GL_TEXTURE1, P.exptex[P.expcur]);
	BindTex(GL_TEXTURE0, P.lumtex);
	DrawQuad();
	P.expcur = next;

	if (r_om_hdr_debug->value)
	{
		static int frames;

		if ((++frames % 30) == 0)
		{
			float e = 0;

			glReadPixels(0, 0, 1, 1, GL_RED, GL_FLOAT, &e);
			R_Printf(PRINT_ALL, "OMHDR exposure %.3f\n", e);
		}
	}
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_fxaa: FXAA (after Lottes, FXAA 3.11 quality: local
 * contrast test, edge direction from the 3x3 luma, a search along the edge
 * in growing steps, the blend offset from the nearer end, a sub-pixel term
 * for thin lines). The composite then draws into a view-size LDR texture and
 * this pass brings it to the window. -1 (default) = on when the window has no
 * MSAA (ports, r_msaa_samples 0), 0 off, 1 always. Only the 3D view; the HUD
 * comes later.
 * ------------------------------------------------------------------ */


static struct
{
	qboolean tried;
	GLuint prog, tex, fbo;
	GLint u_tex, u_rcp, u_rect;
	int w, h;
} FA;

static const char *fxaa_fs =
	"uniform sampler2D tex;\n"
	"uniform vec4 rcp;\n"     /* 1 / texture width, 1 / height, subpixel amount, edge threshold */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float L(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
	"float LT(vec2 p) { return L(texture(tex, p).rgb); }\n"
	"void main()\n"
	"{\n"
	"	vec2 p = uv;\n"
	"	vec3 cM = texture(tex, p).rgb;\n"
	"	float lM = L(cM);\n"
	"	float lN = L(textureOffset(tex, p, ivec2(0, 1)).rgb), lS = L(textureOffset(tex, p, ivec2(0, -1)).rgb);\n"
	"	float lE = L(textureOffset(tex, p, ivec2(1, 0)).rgb), lW = L(textureOffset(tex, p, ivec2(-1, 0)).rgb);\n"
	"	float mx = max(lM, max(max(lN, lS), max(lE, lW))), mn = min(lM, min(min(lN, lS), min(lE, lW)));\n"
	"	float range = mx - mn;\n"
	"	if (range < max(0.0312, mx * rcp.w)) { outColor = vec4(cM, 1.0); return; }\n"
	"	float lNW = L(textureOffset(tex, p, ivec2(-1, 1)).rgb), lNE = L(textureOffset(tex, p, ivec2(1, 1)).rgb);\n"
	"	float lSW = L(textureOffset(tex, p, ivec2(-1, -1)).rgb), lSE = L(textureOffset(tex, p, ivec2(1, -1)).rgb);\n"
	"	float lNS = lN + lS, lWE = lW + lE;\n"
	"	float eH = abs(-2.0 * lW + lNW + lSW) + 2.0 * abs(-2.0 * lM + lNS) + abs(-2.0 * lE + lNE + lSE);\n"
	"	float eV = abs(-2.0 * lS + lSW + lSE) + 2.0 * abs(-2.0 * lM + lWE) + abs(-2.0 * lN + lNW + lNE);\n"
	"	bool horz = eH >= eV;\n"
	"	float stepLen = horz ? rcp.y : rcp.x;\n"
	"	float l1 = horz ? lS : lW, l2 = horz ? lN : lE;\n"
	"	float g1 = abs(l1 - lM), g2 = abs(l2 - lM);\n"
	"	bool is1 = g1 >= g2;\n"
	"	float grad = 0.25 * max(g1, g2);\n"
	"	if (is1) stepLen = -stepLen;\n"
	"	float lLocal = 0.5 * ((is1 ? l1 : l2) + lM);\n"
	"	vec2 cur = p;\n"
	"	if (horz) cur.y += 0.5 * stepLen; else cur.x += 0.5 * stepLen;\n"
	"	vec2 off = horz ? vec2(rcp.x, 0.0) : vec2(0.0, rcp.y);\n"
	"	vec2 u1 = cur - off, u2 = cur + off;\n"
	"	float e1 = LT(u1) - lLocal, e2 = LT(u2) - lLocal;\n"
	"	bool r1 = abs(e1) >= grad, r2 = abs(e2) >= grad;\n"
	"	const float Q[10] = float[10](1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0);\n"
	"	for (int i = 1; i < 10; i++)\n"
	"	{\n"
	"		if (r1 && r2) break;\n"
	"		if (!r1) { u1 -= off * Q[i]; e1 = LT(u1) - lLocal; r1 = abs(e1) >= grad; }\n"
	"		if (!r2) { u2 += off * Q[i]; e2 = LT(u2) - lLocal; r2 = abs(e2) >= grad; }\n"
	"	}\n"
	"	float d1 = horz ? p.x - u1.x : p.y - u1.y, d2 = horz ? u2.x - p.x : u2.y - p.y;\n"
	"	bool near1 = d1 < d2;\n"
	"	float edgeOff = 0.5 - min(d1, d2) / max(d1 + d2, 1e-6);\n"
	"	bool correct = ((near1 ? e1 : e2) < 0.0) != (lM < lLocal);\n"
	"	float f = correct ? edgeOff : 0.0;\n"
	"	float lAvg = (2.0 * (lNS + lWE) + (lNW + lNE + lSW + lSE)) / 12.0;\n"
	"	float s1 = clamp(abs(lAvg - lM) / range, 0.0, 1.0);\n"
	"	float s2 = (-2.0 * s1 + 3.0) * s1 * s1;\n"
	"	f = max(f, s2 * s2 * rcp.z);\n"
	"	if (horz) p.y += f * stepLen; else p.x += f * stepLen;\n"
	"	outColor = vec4(texture(tex, p).rgb, 1.0);\n"
	"}\n";

static void
FxaaShutdown(void)
{
	if (FA.prog) glDeleteProgram(FA.prog);
	if (FA.tex) glDeleteTextures(1, &FA.tex);
	if (FA.fbo) glDeleteFramebuffers(1, &FA.fbo);
	memset(&FA, 0, sizeof(FA));
}

/* true when this view goes through FXAA (its framebuffer is then bound) */
/* ------------------------------------------------------------------
 * GFX-modern r_om_taa: temporal antialiasing (the Fox Engine / Decima way of
 * a calm film frame: no crawling texels, glints or wires). The projection is
 * jittered by a Halton(2,3) sub-pixel pattern of 8; the composite goes to the
 * FXAA texture and this pass blends it with the history reprojected through
 * the depth (camera motion; the weapon, nearer than 24 units, keeps its place),
 * the history clipped to the variance box of the current 3x3 neighbourhood
 * (no ghosts of what moved), more of the current frame while things move.
 * ------------------------------------------------------------------ */

static const char *taa_fs =
	"uniform sampler2D cur;\n"
	"uniform sampler2D hist;\n"
	"uniform sampler2D depth;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 pz;\n"     /* P00 P11 P22 P32 of the (unjittered) projection */
	"uniform mat4 reproj;\n" /* this view space -> last frame's clip space */
	"uniform vec4 prm;\n"    /* one texel (x, y), window depth of the near mask, 1 = a history exists */
	"uniform vec2 vsize;\n"  /* view size in pixels */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec3 c = texture(cur, uv).rgb;\n"
	"	vec3 m1 = vec3(0.0), m2 = vec3(0.0), mn = c, mx = c;\n"
	"	for (int y = -1; y <= 1; y++)\n"
	"		for (int x = -1; x <= 1; x++)\n"
	"		{\n"
	"			vec3 s = texture(cur, uv + vec2(float(x), float(y)) * prm.xy).rgb;\n"
	"			m1 += s;\n"
	"			m2 += s * s;\n"
	"			mn = min(mn, s);\n"
	"			mx = max(mx, s);\n"
	"		}\n"
	"	vec3 mu = m1 / 9.0, sg = sqrt(max(m2 / 9.0 - mu * mu, vec3(0.0)));\n"
	"	mn = max(mn, mu - 1.25 * sg);\n"
	"	mx = min(mx, mu + 1.25 * sg);\n"
	"	if (prm.w < 0.5)\n"
	"	{\n"
	"		outColor = vec4(c, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	vec2 puv = vuv;\n"
	"	float z = texture(depth, uv).r;\n"
	"	if (z >= prm.z)\n"
	"	{\n"
	"		vec2 ndc = vuv * 2.0 - 1.0;\n"
	"		float vz = -pz.w / ((z * 2.0 - 1.0) + pz.z);\n"
	"		vec4 pc = reproj * vec4(-ndc.x * vz / pz.x, -ndc.y * vz / pz.y, vz, 1.0);\n"
	"		if (pc.w <= 0.01)\n"
	"		{\n"
	"			outColor = vec4(c, 1.0);\n"
	"			return;\n"
	"		}\n"
	"		puv = pc.xy / pc.w * 0.5 + 0.5;\n"
	"	}\n"
	"	if (any(lessThan(puv, vec2(0.0))) || any(greaterThan(puv, vec2(1.0))))\n"
	"	{\n"
	"		outColor = vec4(c, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	vec3 h = clamp(texture(hist, rect.xy + puv * rect.zw).rgb, mn, mx);\n"
	"	float vel = length((puv - vuv) * vsize);\n"
	"	float a = mix(0.1, 0.3, clamp(vel / 12.0, 0.0, 1.0));\n"
	"	vec3 o = mix(h, c, a);\n"
	/* the history is a little soft: sharpened against the neighbourhood mean, kept inside its range (no halo) */
	"	o = clamp(o + (o - mu) * 0.35, mn, mx);\n"
	"	outColor = vec4(o, 1.0);\n"
	"}\n";

static struct
{
	GLuint prog, tex[2], fbo[2];
	int w, h, cur, phase;
	qboolean tried, valid, active;
	hmm_mat4 proj, prevvp; /* this view's projection before the jitter; last frame's (unjittered) projection x view */
	vec3_t preveye;
} TA;

static cvar_t *r_om_taa;
static hmm_mat4 ViewInverse(void);

static qboolean
TaaWanted(void)
{
	if (!r_om_taa)
	{
#ifdef YQ2_GL3_GLES3
		r_om_taa = ri.Cvar_Get("r_om_taa", "0", CVAR_ARCHIVE);
#else
		/* -1: when the window has no MSAA (over 8x MSAA it mostly softens), 1 always, 0 off */
		r_om_taa = ri.Cvar_Get("r_om_taa", "-1", CVAR_ARCHIVE);
#endif
	}

	return ((r_om_taa->value > 0) || ((r_om_taa->value < 0) && !P.samples)) && !(TA.tried && !TA.prog) && (r_om_post_debug->value == 0) &&
		!(r_newrefdef.rdflags & RDF_NOWORLDMODEL) && (gl3depthmin == 0) && (gl3depthmax == 1);
}

/* SetupGL: the sub-pixel jitter of this frame on the 3D projection (keeps the plain one for the reprojection) */
void
GL3_Post_TAAJitter(hmm_mat4 *proj)
{
	static const float hx[8] = {0.5f, 0.25f, 0.75f, 0.125f, 0.625f, 0.375f, 0.875f, 0.0625f};
	static const float hy[8] = {0.3333f, 0.6667f, 0.1111f, 0.4444f, 0.7778f, 0.2222f, 0.5556f, 0.8889f};
	float w, h;

	TA.proj = *proj;
	TA.active = false;

	if (!P.bound || !TaaWanted())
	{
		return;
	}

	w = (float)Q_max(P.vw, 1); /* the scene's own size (r_om_renderscale draws it smaller) */
	h = (float)Q_max(P.vh, 1);

	TA.phase = (TA.phase + 1) & 7;
	proj->Elements[2][0] += (hx[TA.phase] - 0.5f) * 2.0f / w;
	proj->Elements[2][1] += (hy[TA.phase] - 0.5f) * 2.0f / h;
	TA.active = true;
}

static void
TaaShutdown(void)
{
	if (TA.prog) glDeleteProgram(TA.prog);
	if (TA.tex[0]) glDeleteTextures(2, TA.tex);
	if (TA.fbo[0]) glDeleteFramebuffers(2, TA.fbo);
	TA.prog = TA.tex[0] = TA.tex[1] = TA.fbo[0] = TA.fbo[1] = 0;
	TA.w = TA.h = 0;
	TA.valid = TA.tried = false;
}

/* the composite in FA.tex -> the antialiased view into dst (and the next history) */
static qboolean
TaaEnd(GLuint dst, int vx, int vy, int vw, int vh)
{
	float fw = (float)P.w, fh = (float)P.h;
	int next = TA.cur ^ 1, i;
	hmm_mat4 cur = HMM_MultiplyMat4(TA.proj, gl3state.viewMat3D), inv = ViewInverse(), rp;
	vec3_t dv;

	if (!TA.prog)
	{
		if (TA.tried)
		{
			return false;
		}

		TA.tried = true;
		TA.prog = LinkPost(taa_fs);

		if (!TA.prog)
		{
			R_Printf(PRINT_ALL, "r_om_taa: the shader did not link, TAA is off\n");
			return false;
		}
	}

	if (!TA.fbo[0] || (TA.w != P.w) || (TA.h != P.h))
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		if (TA.tex[0]) glDeleteTextures(2, TA.tex);
		if (TA.fbo[0]) glDeleteFramebuffers(2, TA.fbo);
		glGenFramebuffers(2, TA.fbo);

		for (i = 0; i < 2; i++)
		{
			TA.tex[i] = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, P.w, P.h, GL_LINEAR);
			glBindFramebuffer(GL_FRAMEBUFFER, TA.fbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, TA.tex[i], 0);
			glDrawBuffers(1, one);
		}

		TA.w = P.w;
		TA.h = P.h;
		TA.valid = false;

		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			TaaShutdown();
			TA.tried = true;
			R_Printf(PRINT_ALL, "r_om_taa: no framebuffer, TAA is off\n");
			return false;
		}
	}

	/* a cut (a teleport, a level start): no history */
	VectorSubtract(r_newrefdef.vieworg, TA.preveye, dv);
	if (DotProduct(dv, dv) > 96.0f * 96.0f)
	{
		TA.valid = false;
	}

	rp = HMM_MultiplyMat4(TA.prevvp, inv);
	glBindFramebuffer(GL_FRAMEBUFFER, TA.fbo[next]);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	GL3_UseProgram(TA.prog);
	glUniform1i(GL3_UniformLoc(TA.prog, "cur"), 0);
	glUniform1i(GL3_UniformLoc(TA.prog, "hist"), 1);
	glUniform1i(GL3_UniformLoc(TA.prog, "depth"), 2);
	glUniform4f(GL3_UniformLoc(TA.prog, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(GL3_UniformLoc(TA.prog, "pz"), TA.proj.Elements[0][0], TA.proj.Elements[1][1], TA.proj.Elements[2][2],
		TA.proj.Elements[3][2]);
	glUniformMatrix4fv(GL3_UniformLoc(TA.prog, "reproj"), 1, GL_FALSE, (const float *)rp.Elements);
	{
		float d = 24.0f, nz = (TA.proj.Elements[2][2] * -d + TA.proj.Elements[3][2]) / d;

		glUniform4f(GL3_UniformLoc(TA.prog, "prm"), 1.0f / fw, 1.0f / fh, nz * 0.5f + 0.5f,
			(TA.valid && P.depthfinal) ? 1.0f : 0.0f);
	}
	glUniform2f(GL3_UniformLoc(TA.prog, "vsize"), (float)P.vw, (float)P.vh);
	BindTex(GL_TEXTURE2, P.texdepthcopy);
	BindTex(GL_TEXTURE1, TA.tex[TA.cur]);
	BindTex(GL_TEXTURE0, FA.tex);
	DrawQuad();

	/* to the destination: the view rectangle as it is (the upscale or the window takes it from there) */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, TA.fbo[next]);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, vx, vy, vx + vw, vy + vh, GL_COLOR_BUFFER_BIT,
		(vw == P.vw && vh == P.vh) ? GL_NEAREST : GL_LINEAR);
	glBindFramebuffer(GL_FRAMEBUFFER, dst);

	TA.cur = next;
	TA.valid = true;
	TA.prevvp = cur;
	VectorCopy(r_newrefdef.vieworg, TA.preveye);
	return true;
}

static qboolean
FxaaBegin(void)
{
	if (!r_om_fxaa)
	{
		r_om_fxaa = ri.Cvar_Get("r_om_fxaa", "-1", CVAR_ARCHIVE);
	}

	if ((!r_om_fxaa->value || ((r_om_fxaa->value < 0) && P.samples) || (r_om_post_debug->value != 0)) &&
		!(TA.active && TaaWanted()))
	{
		return false;
	}

	if (!FA.prog)
	{
		if (FA.tried)
		{
			return false;
		}

		FA.tried = true;
		FA.prog = LinkPost(fxaa_fs);

		if (!FA.prog)
		{
			R_Printf(PRINT_ALL, "r_om_fxaa: the shader did not link, FXAA is off\n");
			return false;
		}

		FA.u_tex = glGetUniformLocation(FA.prog, "tex");
		FA.u_rcp = glGetUniformLocation(FA.prog, "rcp");
		FA.u_rect = glGetUniformLocation(FA.prog, "rect");
	}

	if (!FA.fbo || (FA.w != P.w) || (FA.h != P.h))
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		if (FA.tex) glDeleteTextures(1, &FA.tex);
		if (FA.fbo) glDeleteFramebuffers(1, &FA.fbo);
		glGenTextures(1, &FA.tex);
		GL3_SelectTMU(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, FA.tex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, P.w, P.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		gl3state.currenttexture = -1;
		glGenFramebuffers(1, &FA.fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, FA.fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, FA.tex, 0);
		glDrawBuffers(1, one);
		FA.w = P.w;
		FA.h = P.h;

		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			FxaaShutdown();
			FA.tried = true;
			R_Printf(PRINT_ALL, "r_om_fxaa: no framebuffer, FXAA is off\n");
			return false;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, FA.fbo);
	return true;
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_postaa 2: SMAA 1x (Jimenez et al., "SMAA: Enhanced Subpixel
 * Morphological Antialiasing", 2012), the orthogonal patterns only - the
 * reference's MEDIUM preset (no diagonal or corner detection). Three passes
 * after the composite: luma edges with local contrast adaptation, blending
 * weights from the area table, neighbourhood blending. The area table is
 * computed here at start (the reference's AreaTex.py, orthogonal part, offset 0:
 * 5 x 5 blocks of 16 x 16 = 80 x 80 RG8), the searches walk the edge texture
 * texel by texel instead of the search table. Runs in the FXAA slot
 * (r_om_fxaa decides when, r_om_postaa which: 1 FXAA, 2 SMAA).
 * ------------------------------------------------------------------ */

#define SMAA_SIZE 16
#define SMAA_SMOOTH 32.0f

static struct
{
	qboolean tried;
	GLuint pedge, pweight, pblend;
	GLuint area, etex, wtex, efbo, wfbo;
	GLint e_tex, e_rect, w_edges, w_area, w_rect, b_tex, b_weights, b_rect, b_rcp;
	int w, h;
} SM;

static void
SmaaAreaSeg(const float p1[2], const float p2[2], float x, float out[2])
{
	float d0 = p2[0] - p1[0], d1 = p2[1] - p1[1];
	float x1 = x, x2 = x + 1.0f;

	out[0] = out[1] = 0.0f;

	if (((x1 >= p1[0]) && (x1 < p2[0])) || ((x2 > p1[0]) && (x2 <= p2[0])))
	{
		float y1 = p1[1] + (x1 - p1[0]) * d1 / d0;
		float y2 = p1[1] + (x2 - p1[0]) * d1 / d0;
		qboolean trapezoid = ((y1 < 0.0f) == (y2 < 0.0f)) || (fabsf(y1) < 1e-4f) || (fabsf(y2) < 1e-4f);

		if (trapezoid)
		{
			float a = (y1 + y2) * 0.5f;

			if (a < 0.0f)
			{
				out[0] = fabsf(a);
			}
			else
			{
				out[1] = fabsf(a);
			}
		}
		else
		{
			float xc = -p1[1] * d0 / d1 + p1[0];
			float fr = xc - floorf(xc);
			float a1 = (xc > p1[0]) ? y1 * fr * 0.5f : 0.0f;
			float a2 = (xc < p2[0]) ? y2 * (1.0f - fr) * 0.5f : 0.0f;
			float a = (fabsf(a1) > fabsf(a2)) ? a1 : -a2;

			if (a < 0.0f)
			{
				out[0] = fabsf(a1);
				out[1] = fabsf(a2);
			}
			else
			{
				out[0] = fabsf(a2);
				out[1] = fabsf(a1);
			}
		}
	}
}

/* area between the segment p1 - p2 and pixel x, both sides */
static void
SmaaArea2(float ax, float ay, float bx, float by, float x, float out[2])
{
	float p1[2] = {ax, ay}, p2[2] = {bx, by};

	SmaaAreaSeg(p1, p2, x, out);
}

static void
SmaaAreaOrtho(int pattern, float left, float right, float out[2])
{
	float o1 = 0.5f, o2 = -0.5f, d = left + right + 1.0f, a[2], b[2], p;

	out[0] = out[1] = 0.0f;

	switch (pattern)
	{
	case 1: if (left <= right) SmaaArea2(0, o2, d * 0.5f, 0, left, out); break;
	case 2: if (left >= right) SmaaArea2(d * 0.5f, 0, d, o2, left, out); break;
	case 3:
	case 12:
		if (pattern == 3)
		{
			SmaaArea2(0, o2, d * 0.5f, 0, left, a);
			SmaaArea2(d * 0.5f, 0, d, o2, left, b);
		}
		else
		{
			SmaaArea2(0, o1, d * 0.5f, 0, left, a);
			SmaaArea2(d * 0.5f, 0, d, o1, left, b);
		}

		/* the reference's smootharea: long U shapes keep their area, short ones are rounded */
		p = Q_clamp(d / SMAA_SMOOTH, 0.0f, 1.0f);
		out[0] = (sqrtf(a[0] * 2.0f) * 0.5f) * (1.0f - p) + a[0] * p + (sqrtf(b[0] * 2.0f) * 0.5f) * (1.0f - p) + b[0] * p;
		out[1] = (sqrtf(a[1] * 2.0f) * 0.5f) * (1.0f - p) + a[1] * p + (sqrtf(b[1] * 2.0f) * 0.5f) * (1.0f - p) + b[1] * p;
		break;
	case 4: if (left <= right) SmaaArea2(0, o1, d * 0.5f, 0, left, out); break;
	case 6:
	case 7:
	case 14: SmaaArea2(0, o1, d, o2, left, out); break;
	case 8: if (left >= right) SmaaArea2(d * 0.5f, 0, d, o1, left, out); break;
	case 9:
	case 11:
	case 13: SmaaArea2(0, o2, d, o1, left, out); break;
	default: break; /* 0, 5, 10, 15: no area */
	}
}

static GLuint
SmaaAreaTexture(void)
{
	/* the crossing-edge pair of each pattern, as the shader rounds them (0, 0.25, 0.75, 1 -> 0, 1, 3, 4) */
	static const int ortho[16][2] = {{0, 0}, {3, 0}, {0, 3}, {3, 3}, {1, 0}, {4, 0}, {1, 3}, {4, 3},
		{0, 1}, {3, 1}, {0, 4}, {3, 4}, {1, 1}, {4, 1}, {1, 4}, {4, 4}};
	static byte px[5 * SMAA_SIZE * 5 * SMAA_SIZE * 2];
	GLuint t;
	int pat, l, r;

	memset(px, 0, sizeof(px));

	for (pat = 0; pat < 16; pat++)
	{
		for (l = 0; l < SMAA_SIZE; l++)
		{
			for (r = 0; r < SMAA_SIZE; r++)
			{
				float a[2];
				int x = ortho[pat][0] * SMAA_SIZE + l, y = ortho[pat][1] * SMAA_SIZE + r;
				byte *o = px + (y * 5 * SMAA_SIZE + x) * 2;

				/* the distances are stored squared: the shader looks up with sqrt(distance) */
				SmaaAreaOrtho(pat, (float)(l * l), (float)(r * r), a);
				o[0] = (byte)Q_clamp(a[0] * 255.0f + 0.5f, 0.0f, 255.0f);
				o[1] = (byte)Q_clamp(a[1] * 255.0f + 0.5f, 0.0f, 255.0f);
			}
		}
	}

	glGenTextures(1, &t);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, t);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, 5 * SMAA_SIZE, 5 * SMAA_SIZE, 0, GL_RG, GL_UNSIGNED_BYTE, px);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = -1;
	return t;
}

/* pass 1: luma edges, r = edge to the left neighbour, g = edge to the one above (GL +y) */
static const char *smaa_edge_fs =
	"uniform sampler2D tex;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float L(ivec2 p) { return dot(texelFetch(tex, clamp(p, ivec2(0), textureSize(tex, 0) - 1), 0).rgb, vec3(0.2126, 0.7152, 0.0722)); }\n"
	"void main()\n"
	"{\n"
	"	ivec2 p = ivec2(gl_FragCoord.xy);\n"
	"	float l = L(p), ll = L(p + ivec2(-1, 0)), lt = L(p + ivec2(0, 1));\n"
	"	vec2 d = abs(l - vec2(ll, lt));\n"
	"	vec2 e = step(vec2(0.1), d);\n"
	"	if (e.x + e.y == 0.0) discard;\n"
	"	vec2 d2 = abs(l - vec2(L(p + ivec2(1, 0)), L(p + ivec2(0, -1))));\n"
	"	vec2 m = max(d, d2);\n"
	"	vec2 d3 = abs(vec2(ll, lt) - vec2(L(p + ivec2(-2, 0)), L(p + ivec2(0, 2))));\n"
	"	m = max(m, d3);\n"
	/* local contrast adaptation: an edge much weaker than the strongest one around is not one */
	"	e *= step(max(m.x, m.y), 2.0 * d);\n"
	"	outColor = vec4(e, 0.0, 1.0);\n"
	"}\n";

/* pass 2: blending weights, rg for the edge above the pixel, ba for the edge to its left */
static const char *smaa_weight_fs =
	"uniform sampler2D edges;\n"
	"uniform sampler2D area;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"ivec2 sz;\n"
	"vec2 E(ivec2 p) { return (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, sz))) ? vec2(0.0) : texelFetch(edges, p, 0).rg; }\n"
	"vec2 Area(vec2 d, float e1, float e2)\n"
	"{\n"
	"	vec2 t = 16.0 * floor(4.0 * vec2(e1, e2) + 0.5) + sqrt(d);\n"
	"	return texture(area, (t + 0.5) / 80.0).rg;\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	ivec2 p = ivec2(gl_FragCoord.xy);\n"
	"	sz = textureSize(edges, 0);\n"
	"	vec2 e = E(p);\n"
	"	vec4 w = vec4(0.0);\n"
	"	if (e.g > 0.0)\n"
	"	{\n"
	/* a horizontal line along the top of this row: its ends, stopping at crossing edges */
	"		int l = 0, r = 0;\n"
	"		for (; l < 32; l++)\n"
	"		{\n"
	"			ivec2 q = p + ivec2(-l, 0);\n"
	"			if (E(q + ivec2(-1, 0)).g == 0.0 || E(q).r > 0.0 || E(q + ivec2(0, 1)).r > 0.0) break;\n"
	"		}\n"
	"		for (; r < 32; r++)\n"
	"		{\n"
	"			ivec2 q = p + ivec2(r + 1, 0);\n"
	"			if (E(q).g == 0.0 || E(q).r > 0.0 || E(q + ivec2(0, 1)).r > 0.0) break;\n"
	"		}\n"
	"		ivec2 a = p + ivec2(-l, 0), b = p + ivec2(r + 1, 0);\n"
	"		float e1 = 0.75 * E(a).r + 0.25 * E(a + ivec2(0, 1)).r;\n"
	"		float e2 = 0.75 * E(b).r + 0.25 * E(b + ivec2(0, 1)).r;\n"
	"		w.rg = Area(min(vec2(float(l), float(r)), vec2(225.0)), e1, e2);\n"
	"	}\n"
	"	if (e.r > 0.0)\n"
	"	{\n"
	/* a vertical line along the left of this column: up (GL +y) and down */
	"		int u = 0, d = 0;\n"
	"		for (; u < 32; u++)\n"
	"		{\n"
	"			ivec2 q = p + ivec2(0, u);\n"
	"			if (E(q + ivec2(0, 1)).r == 0.0 || E(q).g > 0.0 || E(q + ivec2(-1, 0)).g > 0.0) break;\n"
	"		}\n"
	"		for (; d < 32; d++)\n"
	"		{\n"
	"			ivec2 q = p + ivec2(0, -d - 1);\n"
	"			if (E(q).r == 0.0 || E(q).g > 0.0 || E(q + ivec2(-1, 0)).g > 0.0) break;\n"
	"		}\n"
	"		ivec2 a = p + ivec2(0, u), b = p + ivec2(0, -d - 1);\n"
	"		float e1 = 0.75 * E(a).g + 0.25 * E(a + ivec2(-1, 0)).g;\n"
	"		float e2 = 0.75 * E(b).g + 0.25 * E(b + ivec2(-1, 0)).g;\n"
	"		w.ba = Area(min(vec2(float(u), float(d)), vec2(225.0)), e1, e2);\n"
	"	}\n"
	"	outColor = w;\n"
	"}\n";

/* pass 3: each pixel takes from the neighbour across its strongest edge */
static const char *smaa_blend_fs =
	"uniform sampler2D tex;\n"
	"uniform sampler2D weights;\n"
	"uniform vec4 rcp;\n"     /* 1 / width, 1 / height of tex */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	ivec2 sz = textureSize(weights, 0);\n"
	"	ivec2 p = clamp(ivec2(uv * vec2(sz)), ivec2(0), sz - 1);\n"
	"	vec4 c = texelFetch(weights, p, 0);\n"
	"	float aR = texelFetch(weights, min(p + ivec2(1, 0), sz - 1), 0).a;\n"   /* right neighbour's left edge */
	"	float aB = texelFetch(weights, max(p + ivec2(0, -1), ivec2(0)), 0).g;\n" /* the one below: its top edge */
	"	vec4 a = vec4(aR, aB, c.b, c.r);\n"
	"	if (dot(a, vec4(1.0)) < 1e-5) { outColor = vec4(texture(tex, uv).rgb, 1.0); return; }\n"
	"	bool h = max(a.x, a.z) > max(a.y, a.w);\n"
	"	vec2 w = h ? a.xz : a.yw;\n"
	"	vec2 o1 = h ? vec2(a.x * rcp.x, 0.0) : vec2(0.0, -a.y * rcp.y);\n"
	"	vec2 o2 = h ? vec2(-a.z * rcp.x, 0.0) : vec2(0.0, a.w * rcp.y);\n"
	"	w /= w.x + w.y;\n"
	"	vec3 r = w.x * texture(tex, uv + o1).rgb + w.y * texture(tex, uv + o2).rgb;\n"
	"	outColor = vec4(r, 1.0);\n"
	"}\n";

static void
SmaaShutdown(void)
{
	if (SM.pedge) glDeleteProgram(SM.pedge);
	if (SM.pweight) glDeleteProgram(SM.pweight);
	if (SM.pblend) glDeleteProgram(SM.pblend);
	if (SM.area) glDeleteTextures(1, &SM.area);
	if (SM.etex) glDeleteTextures(1, &SM.etex);
	if (SM.wtex) glDeleteTextures(1, &SM.wtex);
	if (SM.efbo) glDeleteFramebuffers(1, &SM.efbo);
	if (SM.wfbo) glDeleteFramebuffers(1, &SM.wfbo);
	memset(&SM, 0, sizeof(SM));
}

static GLuint
SmaaTarget(GLuint *tex, GLenum ifmt, GLenum fmt)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	GLuint fbo;

	glGenTextures(1, tex);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, *tex);
	glTexImage2D(GL_TEXTURE_2D, 0, ifmt, SM.w, SM.h, 0, fmt, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = -1;
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
	glDrawBuffers(1, one);
	return fbo;
}

/* the three passes from FA.tex to dst; false: not available, the caller does FXAA */
static qboolean
SmaaEnd(GLuint dst, int vx, int vy, int vw, int vh)
{
	float fw = (float)FA.w, fh = (float)FA.h;

	if (!SM.pblend)
	{
		if (SM.tried)
		{
			return false;
		}

		SM.tried = true;
		SM.pedge = LinkPost(smaa_edge_fs);
		SM.pweight = LinkPost(smaa_weight_fs);
		SM.pblend = LinkPost(smaa_blend_fs);

		if (!SM.pedge || !SM.pweight || !SM.pblend)
		{
			R_Printf(PRINT_ALL, "r_om_postaa 2: the SMAA shaders did not link, FXAA instead\n");
			SmaaShutdown();
			SM.tried = true;
			return false;
		}

		SM.e_tex = glGetUniformLocation(SM.pedge, "tex");
		SM.e_rect = glGetUniformLocation(SM.pedge, "rect");
		SM.w_edges = glGetUniformLocation(SM.pweight, "edges");
		SM.w_area = glGetUniformLocation(SM.pweight, "area");
		SM.w_rect = glGetUniformLocation(SM.pweight, "rect");
		SM.b_tex = glGetUniformLocation(SM.pblend, "tex");
		SM.b_weights = glGetUniformLocation(SM.pblend, "weights");
		SM.b_rect = glGetUniformLocation(SM.pblend, "rect");
		SM.b_rcp = glGetUniformLocation(SM.pblend, "rcp");
		SM.area = SmaaAreaTexture();
	}

	if (!SM.efbo || (SM.w != FA.w) || (SM.h != FA.h))
	{
		if (SM.etex) glDeleteTextures(1, &SM.etex);
		if (SM.wtex) glDeleteTextures(1, &SM.wtex);
		if (SM.efbo) glDeleteFramebuffers(1, &SM.efbo);
		if (SM.wfbo) glDeleteFramebuffers(1, &SM.wfbo);
		SM.w = FA.w;
		SM.h = FA.h;
		SM.efbo = SmaaTarget(&SM.etex, GL_RG8, GL_RG);
		SM.wfbo = SmaaTarget(&SM.wtex, GL_RGBA8, GL_RGBA);

		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			SmaaShutdown();
			SM.tried = true;
			R_Printf(PRINT_ALL, "r_om_postaa 2: no SMAA framebuffer, FXAA instead\n");
			return false;
		}
	}

	/* the passes read and write the same pixel positions the view has in FA.tex */
	glBindFramebuffer(GL_FRAMEBUFFER, SM.efbo);
	glViewport(0, 0, SM.w, SM.h);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	GL3_UseProgram(SM.pedge);
	glUniform1i(SM.e_tex, 0);
	glUniform4f(SM.e_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	BindTex(GL_TEXTURE0, FA.tex);
	DrawQuad();

	glBindFramebuffer(GL_FRAMEBUFFER, SM.wfbo);
	glViewport(0, 0, SM.w, SM.h);
	glClear(GL_COLOR_BUFFER_BIT);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	GL3_UseProgram(SM.pweight);
	glUniform1i(SM.w_edges, 0);
	glUniform1i(SM.w_area, 1);
	glUniform4f(SM.w_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	BindTex(GL_TEXTURE0, SM.etex);
	BindTex(GL_TEXTURE1, SM.area);
	DrawQuad();

	glBindFramebuffer(GL_FRAMEBUFFER, dst);
	glViewport(vx, vy, vw, vh);
	GL3_UseProgram(SM.pblend);
	glUniform1i(SM.b_tex, 0);
	glUniform1i(SM.b_weights, 1);
	glUniform4f(SM.b_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(SM.b_rcp, 1.0f / fw, 1.0f / fh, 0.0f, 0.0f);
	BindTex(GL_TEXTURE0, FA.tex);
	BindTex(GL_TEXTURE1, SM.wtex);
	DrawQuad();
	BindTex(GL_TEXTURE1, 0);
	GL3_SelectTMU(GL_TEXTURE0);
	return true;
}

/* the composited view from the FXAA texture to the window */
static void
FxaaEnd(GLuint dst, int vx, int vy, int vw, int vh)
{
	float fw = (float)FA.w, fh = (float)FA.h;

	/* r_om_taa: the temporal pass takes the composite (FXAA / SMAA are not needed under it) */
	if (TA.active && TaaWanted() && TaaEnd(dst, vx, vy, vw, vh))
	{
		return;
	}

	if (r_om_postaa && (r_om_postaa->value >= 2.0f) && SmaaEnd(dst, vx, vy, vw, vh))
	{
		return;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, dst);
	glViewport(vx, vy, vw, vh);
	GL3_UseProgram(FA.prog);
	glUniform1i(FA.u_tex, 0);
	glUniform4f(FA.u_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(FA.u_rcp, 1.0f / fw, 1.0f / fh, 0.75f, 0.125f);
	BindTex(GL_TEXTURE0, FA.tex);
	DrawQuad();
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_renderscale (0.25..1): the 3D view is drawn into smaller
 * scene targets and brought up to the window here - Catmull-Rom (9 bilinear
 * taps) with a contrast-adaptive sharpening against the four neighbours,
 * clamped to their range (no ringing; r_om_upscale_sharp 0..1, after AMD
 * CAS / FSR RCAS). The HUD stays at the window's resolution.
 * ------------------------------------------------------------------ */

static struct
{
	int tried; /* bit 1 << mode: that mode's program was tried */
	GLuint progs[3], prog, tex, fbo; /* one program per mode (1 Catmull-Rom, 2 EASU): no dead branch holds registers */
	GLint u_tex, u_rect, u_size, u_sharp;
	int w, h;
} UP;

static const char *upscale_fs =
	"uniform sampler2D tex;\n"
	"uniform vec4 size;\n"    /* texture width, height, 1 / width, 1 / height */
	"uniform float sharp;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"vec3 CatmullRom(vec2 p)\n"
	"{\n"
	"	vec2 sp = p * size.xy;\n"
	"	vec2 t1 = floor(sp - 0.5) + 0.5;\n"
	"	vec2 f = sp - t1;\n"
	"	vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));\n"
	"	vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);\n"
	"	vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));\n"
	"	vec2 w3 = f * f * (-0.5 + 0.5 * f);\n"
	"	vec2 w12 = w1 + w2;\n"
	"	vec2 t0 = (t1 - 1.0) * size.zw, t3 = (t1 + 2.0) * size.zw, t12 = (t1 + w2 / w12) * size.zw;\n"
	"	vec3 c = texture(tex, vec2(t0.x, t0.y)).rgb * w0.x * w0.y + texture(tex, vec2(t12.x, t0.y)).rgb * w12.x * w0.y +\n"
	"		texture(tex, vec2(t3.x, t0.y)).rgb * w3.x * w0.y;\n"
	"	c += texture(tex, vec2(t0.x, t12.y)).rgb * w0.x * w12.y + texture(tex, vec2(t12.x, t12.y)).rgb * w12.x * w12.y +\n"
	"		texture(tex, vec2(t3.x, t12.y)).rgb * w3.x * w12.y;\n"
	"	c += texture(tex, vec2(t0.x, t3.y)).rgb * w0.x * w3.y + texture(tex, vec2(t12.x, t3.y)).rgb * w12.x * w3.y +\n"
	"		texture(tex, vec2(t3.x, t3.y)).rgb * w3.x * w3.y;\n"
	"	return c;\n"
	"}\n"
	/* FSR 1.0 EASU: 12 texels, a lanczos-like kernel stretched along the local edge direction. Half precision like
	   FSR's FP16 path (FSR_EASU_H): the texels are fetched by integer position, only the position itself needs
	   full precision (GLES: twice the ALU rate on Adreno / Mali; desktop GLSL ignores the qualifiers) */
	"mediump vec3 T(ivec2 p) { return texelFetch(tex, clamp(p, ivec2(0), ivec2(size.xy) - 1), 0).rgb; }\n"
	"mediump float Lu(mediump vec3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }\n"
	"void Set(inout mediump vec2 dir, inout mediump float len, mediump float w, mediump float la, mediump float lb, mediump float lc, mediump float ld, mediump float le)\n"
	"{\n"
	"	mediump float lx = max(abs(ld - lc), abs(lc - lb)), dx = ld - lb;\n"
	"	lx = clamp(abs(dx) / max(lx, 1e-5), 0.0, 1.0);\n"
	"	mediump float ly = max(abs(le - lc), abs(lc - la)), dy = le - la;\n"
	"	ly = clamp(abs(dy) / max(ly, 1e-5), 0.0, 1.0);\n"
	"	dir += vec2(dx, dy) * w;\n"
	"	len += (lx * lx + ly * ly) * w;\n"
	"}\n"
	"void Tap(inout mediump vec3 ac, inout mediump float aw, mediump vec2 off, mediump vec2 dir, mediump vec2 len2, mediump float lob, mediump float clp, mediump vec3 c)\n"
	"{\n"
	"	mediump vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len2;\n"
	"	mediump float d2 = min(dot(v, v), clp);\n"
	"	mediump float wb = 0.4 * d2 - 1.0, wa = lob * d2 - 1.0;\n"
	"	wb = 1.5625 * wb * wb - 0.5625;\n"
	"	mediump float w = wb * wa * wa;\n"
	"	ac += c * w;\n"
	"	aw += w;\n"
	"}\n"
	"mediump vec3 gMn, gMx, gBl;\n"
	"vec3 Easu(vec2 p)\n"
	"{\n"
	"	highp vec2 hp = p * size.xy - 0.5, fp = floor(hp);\n"
	"	ivec2 i0 = ivec2(fp);\n"
	"	mediump vec2 pp = hp - fp;\n"
	"	mediump vec3 b = T(i0 + ivec2(0, -1)), c = T(i0 + ivec2(1, -1));\n"
	"	mediump vec3 e = T(i0 + ivec2(-1, 0)), f = T(i0), g = T(i0 + ivec2(1, 0)), h = T(i0 + ivec2(2, 0));\n"
	"	mediump vec3 i = T(i0 + ivec2(-1, 1)), j = T(i0 + ivec2(0, 1)), k = T(i0 + ivec2(1, 1)), l = T(i0 + ivec2(2, 1));\n"
	"	mediump vec3 n = T(i0 + ivec2(0, 2)), o = T(i0 + ivec2(1, 2));\n"
	"	mediump float lb = Lu(b), lc = Lu(c), le = Lu(e), lf = Lu(f), lg = Lu(g), lh = Lu(h);\n"
	"	mediump float li = Lu(i), lj = Lu(j), lk = Lu(k), ll = Lu(l), ln = Lu(n), lo = Lu(o);\n"
	"	mediump vec2 dir = vec2(0.0);\n"
	"	mediump float len = 0.0;\n"
	"	Set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), lb, le, lf, lg, lj);\n"
	"	Set(dir, len, pp.x * (1.0 - pp.y), lc, lf, lg, lh, lk);\n"
	"	Set(dir, len, (1.0 - pp.x) * pp.y, lf, li, lj, lk, ln);\n"
	"	Set(dir, len, pp.x * pp.y, lg, lj, lk, ll, lo);\n"
	"	mediump float dr = dot(dir, dir);\n"
	"	dir = (dr < 1.0 / 32768.0) ? vec2(1.0, 0.0) : dir * inversesqrt(dr);\n"
	"	len *= 0.5;\n"
	"	len *= len;\n"
	"	mediump float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));\n"
	"	mediump vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);\n"
	"	mediump float lob = 0.5 + (0.21 - 0.5) * len, clp = 1.0 / lob;\n"
	"	mediump vec3 ac = vec3(0.0);\n"
	"	mediump float aw = 0.0;\n"
	"	Tap(ac, aw, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, b);\n"
	"	Tap(ac, aw, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, c);\n"
	"	Tap(ac, aw, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, i);\n"
	"	Tap(ac, aw, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, j);\n"
	"	Tap(ac, aw, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, f);\n"
	"	Tap(ac, aw, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, e);\n"
	"	Tap(ac, aw, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, k);\n"
	"	Tap(ac, aw, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, l);\n"
	"	Tap(ac, aw, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, h);\n"
	"	Tap(ac, aw, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, g);\n"
	"	Tap(ac, aw, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, o);\n"
	"	Tap(ac, aw, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, n);\n"
	/* deringing: inside the range of the four nearest texels */
	"	gMn = min(min(f, g), min(j, k));\n"
	"	gMx = max(max(f, g), max(j, k));\n"
	"	gBl = mix(mix(f, g, pp.x), mix(j, k, pp.x), pp.y);\n"
	"	return clamp(ac / aw, gMn, gMx);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"#if OM_UP_MODE == 2\n"
	/* EASU: the sharpening from its own texels (no extra taps on a texture-bound phone GPU) - the detail EASU adds
	   over the bilinear of the four nearest texels, scaled up where the neighbourhood is flat (CAS), clamped */
	"	vec3 c = Easu(uv);\n"
	"	mediump vec3 amp = sqrt(clamp(min(gMn, 1.0 - gMx) / max(gMx, 1e-4), 0.0, 1.0));\n"
	"	outColor = vec4(clamp(c + (c - gBl) * (amp * mix(1.0, 1.6, sharp) * sharp), gMn, gMx), 1.0);\n"
	"#else\n"
	"	vec3 c = CatmullRom(uv);\n"
	"	vec3 n = texture(tex, uv + vec2(0.0, size.w)).rgb, s = texture(tex, uv - vec2(0.0, size.w)).rgb;\n"
	"	vec3 e = texture(tex, uv + vec2(size.z, 0.0)).rgb, w = texture(tex, uv - vec2(size.z, 0.0)).rgb;\n"
	"	vec3 mn = min(min(n, s), min(e, w)), mx = max(max(n, s), max(e, w));\n"
	/* CAS: the sharpening weight shrinks where the neighbourhood already has contrast */
	"	vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, 1e-4), 0.0, 1.0));\n"
	"	vec3 k = -amp * mix(0.125, 0.2, sharp) * sharp;\n"
	"	vec3 r = (c + (n + s + e + w) * k) / (1.0 + 4.0 * k);\n"
	"	outColor = vec4(clamp(r, min(mn, c), max(mx, c)), 1.0);\n"
	"#endif\n"
	"}\n";

static void
UpShutdown(void)
{
	int i;

	for (i = 1; i < 3; i++)
	{
		if (UP.progs[i]) glDeleteProgram(UP.progs[i]);
	}

	if (UP.tex) glDeleteTextures(1, &UP.tex);
	if (UP.fbo) glDeleteFramebuffers(1, &UP.fbo);
	memset(&UP, 0, sizeof(UP));
}

#ifdef YQ2_GL3_GLES3
/* a shader source with a prefix and the first occurrence of each pair's text replaced (precision qualifiers of a
   half precision variant); NULL when a text is missing or out of memory */
static char *
PostSubst(const char *src, const char *prefix, const char *const (*pairs)[2], int npairs)
{
	size_t n = strlen(prefix) + strlen(src) + 1;
	char *out, *at;
	int k;

	for (k = 0; k < npairs; k++)
	{
		n += strlen(pairs[k][1]);
	}

	if ((out = malloc(n)) == NULL)
	{
		return NULL;
	}

	snprintf(out, n, "%s%s", prefix, src);

	for (k = 0; k < npairs; k++)
	{
		size_t ol = strlen(pairs[k][0]), nl = strlen(pairs[k][1]);

		if ((at = strstr(out, pairs[k][0])) == NULL)
		{
			free(out);
			return NULL;
		}

		memmove(at + nl, at + ol, strlen(at + ol) + 1);
		memcpy(at, pairs[k][1], nl);
	}

	return out;
}
#endif

/* the scene-size LDR target the composite (and FXAA) draw into when the view is scaled; false: draw straight */
static qboolean
UpTarget(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

	/* r_om_upscale 0: no upscale pass, the scaled view is stretched to the window as it is (issue #13) */
	if (r_om_upscale->value < 1.0f)
	{
		return false;
	}

	{
		int mode = (r_om_upscale->value >= 2.0f) ? 2 : 1;

		if (!UP.progs[mode])
		{
			char *src;
			size_t n = strlen(upscale_fs) + 32;

			if (UP.tried & (1 << mode))
			{
				return false;
			}

			UP.tried |= 1 << mode;

			if ((src = malloc(n)) == NULL)
			{
				return false;
			}

			snprintf(src, n, "#define OM_UP_MODE %d\n%s", mode, upscale_fs);
#ifdef YQ2_GL3_GLES3
			/* EASU in half precision except the positions (FSR's FP16 path): the texel coordinate, the texture size
			   and Easu's position stay highp - a mediump uv shifted the whole picture by up to half a pixel. Phone
			   (Adreno 610, tsr1 standard view): -1.2 ms of 26.4 */
			if ((mode == 2) && ri.Cvar_Get("r_om_up_mediump", "1", 0)->value)
			{
				static const char *const subst[][2] = {{"uniform vec4 size;", "uniform highp vec4 size;"},
					{"in vec2 uv;", "in highp vec2 uv;"}, {"in vec2 vuv;", "in highp vec2 vuv;"},
					{"vec3 Easu(vec2 p)", "vec3 Easu(highp vec2 p)"}};
				char *mp = PostSubst(src, "precision mediump float;\n", subst, sizeof(subst) / sizeof(subst[0]));

				if (mp)
				{
					free(src);
					src = mp;
				}
			}
#endif
			UP.progs[mode] = LinkPost(src);
			free(src);

			if (!UP.progs[mode])
			{
				R_Printf(PRINT_ALL, "r_om_renderscale: the upscale shader did not link, plain stretch\n");
				return false;
			}
		}

		if (UP.prog != UP.progs[mode])
		{
			UP.prog = UP.progs[mode];
			UP.u_tex = glGetUniformLocation(UP.prog, "tex");
			UP.u_rect = glGetUniformLocation(UP.prog, "rect");
			UP.u_size = glGetUniformLocation(UP.prog, "size");
			UP.u_sharp = glGetUniformLocation(UP.prog, "sharp");
		}
	}

	if (!UP.fbo || (UP.w != P.w) || (UP.h != P.h))
	{
		if (UP.tex) glDeleteTextures(1, &UP.tex);
		if (UP.fbo) glDeleteFramebuffers(1, &UP.fbo);
		glGenTextures(1, &UP.tex);
		GL3_SelectTMU(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, UP.tex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, P.w, P.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		gl3state.currenttexture = -1;
		glGenFramebuffers(1, &UP.fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, UP.fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, UP.tex, 0);
		glDrawBuffers(1, one);
		UP.w = P.w;
		UP.h = P.h;

		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			UpShutdown();
			UP.tried = 6; /* no target: neither mode */
			return false;
		}
	}

	return true;
}

/* the scaled view from UP.tex to the window */
static void
UpscaleEnd(void)
{
	float fw = (float)UP.w, fh = (float)UP.h;

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(P.wx, P.wy, P.ww, P.wh);
	GL3_UseProgram(UP.prog);
	glUniform1i(UP.u_tex, 0);
	glUniform4f(UP.u_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(UP.u_size, fw, fh, 1.0f / fw, 1.0f / fh);
	glUniform1f(UP.u_sharp, Q_clamp(r_om_upscale_sharp->value, 0.0f, 1.0f));
	BindTex(GL_TEXTURE0, UP.tex);
	DrawQuad();
}

/* end of the 3D view: resolve, bloom and composite into the default framebuffer */
/* ------------------------------------------------------------------
 * GFX-modern r_om_motionblur: camera motion blur as a film camera's shutter
 * (MGS5 / Death Stranding). r_om_motionblur is the shutter as a share of a
 * 60 Hz frame (0.5 = 180 degrees, 1/120 s): the blur length follows the
 * exposure time, not the frame rate. Camera only (the world's own motion is
 * the camera's here; characters move little within 1/120 s). A cut (a
 * teleport, a level start, a turn of more than ~45 degrees in a frame) shows
 * no blur.
 * ------------------------------------------------------------------ */

static struct
{
	hmm_mat4 view, proj, prevvp;
	vec3_t eye, preveye, fwd, prevfwd;
	float time, prevtime;
	qboolean captured, prevvalid;
} MB;

static cvar_t *r_om_motionblur, *r_om_motionblur_max, *r_om_motionblur_test;
static qboolean mbbind; /* the composite of this view reads the depth copy on unit 5 */
static hmm_mat4 ViewInverse(void);

/* the 3D view of this frame, right after SetupGL (before a weapon's own projection) */
void
GL3_Post_CaptureView(void)
{
	MB.captured = false;

	if (r_newrefdef.rdflags & RDF_NOWORLDMODEL)
	{
		return;
	}

	MB.view = gl3state.viewMat3D;
	MB.proj = gl3state.projMat3D;
	VectorCopy(r_newrefdef.vieworg, MB.eye);
	AngleVectors(r_newrefdef.viewangles, MB.fwd, NULL, NULL);
	MB.time = r_newrefdef.time;
	MB.captured = true;
}

/* the blur uniforms of the composite; true when the depth copy is wanted (the camera moved) */
static qboolean
MotionBlurUniforms(GLuint prog)
{
	float on = 0, scale = 0, dt, maxlen;
	qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);
	hmm_mat4 cur;

	if (!r_om_motionblur)
	{
		r_om_motionblur = ri.Cvar_Get("r_om_motionblur", "0.5", CVAR_ARCHIVE);
		r_om_motionblur_max = ri.Cvar_Get("r_om_motionblur_max", "0.035", CVAR_ARCHIVE);
		/* test aid: N > 0 as if the camera had turned N degrees right since the last frame, N < 0 moved -N units
		   forward (a still frame shows a repeatable blur) */
		r_om_motionblur_test = ri.Cvar_Get("r_om_motionblur_test", "0", 0);
	}

	if (!MB.captured)
	{
		glUniform4f(GL3_UniformLoc(prog, "mb0"), 0, 0, 0, 0);
		return false;
	}

	cur = HMM_MultiplyMat4(MB.proj, MB.view);
	dt = MB.time - MB.prevtime;
	maxlen = Q_clamp(r_om_motionblur_max->value, 0.0f, 0.1f);

	if ((r_om_motionblur->value > 0) && MB.prevvalid && !nv && (gl3depthmin == 0) && (gl3depthmax == 1) &&
		(dt > 0.001f) && (dt < 0.2f) && (DotProduct(MB.eye, MB.eye) + DotProduct(MB.preveye, MB.preveye) - 2.0f * DotProduct(MB.eye, MB.preveye) < 96.0f * 96.0f) &&
		(DotProduct(MB.fwd, MB.prevfwd) > 0.7f) && P.texdepthcopy && (maxlen > 0))
	{
		on = 1;
		scale = Q_min(Q_clamp(r_om_motionblur->value, 0.0f, 2.0f) / 60.0f / dt, 2.0f);
	}

	if (MB.captured && (r_om_motionblur_test->value != 0) && (r_om_motionblur->value > 0) && P.texdepthcopy)
	{
		float t = r_om_motionblur_test->value;

		MB.prevvp = HMM_MultiplyMat4(MB.proj, HMM_MultiplyMat4((t > 0) ? HMM_Rotate(t, HMM_Vec3(0, 1, 0)) :
			HMM_Translate(HMM_Vec3(0, 0, -t)), MB.view));
		on = 1;
		scale = Q_clamp(r_om_motionblur->value, 0.0f, 2.0f);
	}

	if (on)
	{
		hmm_mat4 inv = ViewInverse();
		hmm_mat4 m = HMM_MultiplyMat4(MB.prevvp, inv);
		/* the window depth of the near mask: 24 units from the eye */
		float d = 24.0f, nz = (MB.proj.Elements[2][2] * -d + MB.proj.Elements[3][2]) / d;

		glUniformMatrix4fv(GL3_UniformLoc(prog, "mbM"), 1, GL_FALSE, (const float *)m.Elements);
		glUniform4f(GL3_UniformLoc(prog, "mbP"), MB.proj.Elements[0][0], MB.proj.Elements[1][1],
			MB.proj.Elements[2][2], MB.proj.Elements[3][2]);
		glUniform4f(GL3_UniformLoc(prog, "mb1"), (float)P.vw, (float)P.vh, 0, 0);
		glUniform4f(GL3_UniformLoc(prog, "mb0"), 1, scale, maxlen, nz * 0.5f + 0.5f);
		glUniform1i(GL3_UniformLoc(prog, "mbdepth"), 5);
	}
	else
	{
		glUniform4f(GL3_UniformLoc(prog, "mb0"), 0, 0, 0, 0);
	}

	MB.prevvp = cur;
	VectorCopy(MB.eye, MB.preveye);
	VectorCopy(MB.fwd, MB.prevfwd);
	MB.prevtime = MB.time;
	MB.prevvalid = true;
	MB.captured = false;
	return on != 0;
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_dof: depth of field where a film camera would use it -
 * the game's cut scenes (cl_cinematicfreeze, vertical fov at least 50) and a
 * zoomed view (the scope, vertical fov under 50). One pass writes a depth per
 * tap (nine at the optical centre, then an 8x6 subject band). The CPU eases
 * the picked distance (~0.25 s) from the previous frame's readback.
 * A cutscene uses GL3_DofCineFocus (the near subject cluster). The scope keeps
 * the nearest centre tap. Geometry at 24 units or nearer stays rejected.
 * ------------------------------------------------------------------ */

static const char *dof_focus_fs =
	"uniform sampler2D depth;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 pz;\n" /* P22, P32 of the projection */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	int i = int(gl_FragCoord.x);\n" /* 0..8 scope, 9..56 subject band: GL3_DOF_TAP_N */
	"	vec2 v;\n"
	"	float z, d;\n"
	"	if (i < 9)\n"
	"	{\n"
	"		int x = i - (i / 3) * 3;\n"
	"		int y = i / 3;\n"
	"		v = vec2(0.5) + vec2(float(x - 1) * 0.025, float(y - 1) * 0.04);\n"
	"	}\n"
	"	else\n"
	"	{\n"
	"		int k = i - 9;\n"
	"		int x = k - (k / 8) * 8;\n"
	"		int y = k / 8;\n"
	"		v = vec2(0.05 + float(x) * (0.92 / 7.0), 0.36 + float(y) * (0.50 / 5.0));\n"
	"	}\n"
	"	z = texture(depth, rect.xy + v * rect.zw).r;\n"
	"	d = pz.y / ((z * 2.0 - 1.0) + pz.x);\n"
	"	outColor = vec4(d, 0.0, 0.0, 1.0);\n"
	"}\n";

static struct
{
	GLuint prog, tex, fbo, pbo[2];
	int cur, filled, cinematic;
	float focus, time;
	qboolean failed;
} DF;

static cvar_t *r_om_dof, *r_om_dof_aperture;

static qboolean
DofWanted(void)
{
	static cvar_t *cinfreeze;

	if (!r_om_dof)
	{
		r_om_dof = ri.Cvar_Get("r_om_dof", "1", CVAR_ARCHIVE);
		r_om_dof_aperture = ri.Cvar_Get("r_om_dof_aperture", "1", CVAR_ARCHIVE);
		cinfreeze = ri.Cvar_Get("cl_cinematicfreeze", "0", 0);
	}

	if (DF.failed || !P.texdepthcopy || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES) || (gl3depthmin != 0) ||
		(gl3depthmax != 1))
	{
		return false;
	}

	if (r_om_dof->value >= 2)
	{
		return true; /* test: always */
	}

	return (r_om_dof->value > 0) && ((cinfreeze->value != 0) || (r_newrefdef.fov_y < 50.0f));
}

/* focus taps from the finished depth; the eased distance of this view (previous frame) */
static float
DofFocus(void)
{
	float now = r_newrefdef.time, dt;
	cvar_t *cin;

	DF.cinematic = 0;

	if (!DF.prog)
	{
		DF.prog = LinkPost(dof_focus_fs);
		DF.tex = NewTexture(GL_R32F, GL_RED, GL_FLOAT, GL3_DOF_TAP_N, 1, GL_NEAREST);
		glGenFramebuffers(1, &DF.fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, DF.fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, DF.tex, 0);
		glGenBuffers(2, DF.pbo);

		for (DF.cur = 0; DF.cur < 2; DF.cur++)
		{
			glBindBuffer(GL_PIXEL_PACK_BUFFER, DF.pbo[DF.cur]);
			glBufferData(GL_PIXEL_PACK_BUFFER, GL3_DOF_TAP_N * sizeof(float), NULL, GL_STREAM_READ);
		}

		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		DF.cur = DF.filled = 0;
		DF.focus = 0;

		if (!DF.prog || (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE))
		{
			DF.failed = true;
			return 0;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, DF.fbo);
	glViewport(0, 0, GL3_DOF_TAP_N, 1);
	GL3_UseProgram(DF.prog);
	glUniform1i(GL3_UniformLoc(DF.prog, "depth"), 0);
	glUniform4f(GL3_UniformLoc(DF.prog, "rect"), P.vx / (float)P.w, P.vy / (float)P.h, P.vw / (float)P.w,
		P.vh / (float)P.h);
	glUniform4f(GL3_UniformLoc(DF.prog, "pz"), gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], 0, 0);
	BindTex(GL_TEXTURE0, P.texdepthcopy);
	DrawQuad();

	glBindFramebuffer(GL_READ_FRAMEBUFFER, DF.fbo);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, DF.pbo[DF.cur]);
	glReadPixels(0, 0, GL3_DOF_TAP_N, 1, GL_RED, GL_FLOAT, NULL);

	if (DF.filled & (1 << (DF.cur ^ 1)))
	{
		const float *v;

		glBindBuffer(GL_PIXEL_PACK_BUFFER, DF.pbo[DF.cur ^ 1]);
		v = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GL3_DOF_TAP_N * sizeof(float), GL_MAP_READ_BIT);

		if (v)
		{
			float scope = GL3_DofScopeNear(v, GL3_DOF_SCOPE_N);
			float target = scope;

			cin = ri.Cvar_Get("cl_cinematicfreeze", "0", 0);

			if ((cin->value != 0) && (r_newrefdef.fov_y >= 50.0f))
			{
				float subject = GL3_DofCineFocus(v + GL3_DOF_SCOPE_N, GL3_DOF_CINE_N);

				if ((subject > GL3_DOF_NEAR_REJECT) && (subject < GL3_DOF_SKY_REJECT))
				{
					target = subject;
					DF.cinematic = 1;
				}
			}

			target = Q_clamp(target, GL3_DOF_NEAR_REJECT, 8192.0f);
			dt = now - DF.time;

			if ((DF.focus <= 0) || (dt < 0) || (dt > 0.5f))
			{
				DF.focus = target; /* a new shot: in focus at once */
			}
			else
			{
				/* eased in 1/distance (a focus ring turns in diopters): near subjects are pulled quickly */
				float k = 1.0f - expf(-dt * 8.0f);

				DF.focus = 1.0f / (1.0f / DF.focus + (1.0f / target - 1.0f / DF.focus) * k);
			}

			glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
		}
	}

	glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	DF.filled |= 1 << DF.cur;
	DF.cur ^= 1;
	DF.time = now;
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	return DF.focus;
}

static void
DofShutdown(void)
{
	if (DF.prog) glDeleteProgram(DF.prog);
	if (DF.tex) glDeleteTextures(1, &DF.tex);
	if (DF.fbo) glDeleteFramebuffers(1, &DF.fbo);
	if (DF.pbo[0]) glDeleteBuffers(2, DF.pbo);
	memset(&DF, 0, sizeof(DF));
}

void
GL3_Post_EndView(void)
{
	qboolean dofon, dofmips = false;
	float fw, fh;
	int mode, dbg;
	qboolean hdr, fxaa, scaled;

	if (!P.bound)
	{
		return;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();
	P.bound = false;

	/* the scene's depth and stencil are done (later passes read the depth copies, the next view clears them):
	   not written back to memory on a tiled GPU */
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);

	/* r_om_motionblur: the composite reads the finished depth, view weapon included */
	GL3_UseProgram(P.progcomp);
	dofon = DofWanted();
	if (MotionBlurUniforms(P.progcomp) || dofon || (TA.active && TaaWanted()))
	{
		/* SSAO, SSR or the rain already copied the finished depth (after the sorted pass: the weapon is in it) */
		if (!P.depthfinal)
		{
			glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
			glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
				GL_DEPTH_BUFFER_BIT, GL_NEAREST);
			P.depthfinal = true;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		mbbind = true;
	}
	else
	{
		mbbind = false;
	}

	/* r_om_dof: the focus, then the lens of this view (the composite program again: the focus pass used its own) */
	{
		float focus = dofon ? DofFocus() : 0;
		float sc = (float)P.vh / 1080.0f;

		GL3_UseProgram(P.progcomp);
		dofmips = dofon && (focus > 0) && !DF.failed;
		if (dofmips)
		{
			glUniform4f(GL3_UniformLoc(P.progcomp, "mbP"), gl3state.projMat3D.Elements[0][0],
				gl3state.projMat3D.Elements[1][1], gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2]);
			glUniform4f(GL3_UniformLoc(P.progcomp, "mb1"), (float)P.vw, (float)P.vh, 0, 0);
			glUniform1i(GL3_UniformLoc(P.progcomp, "mbdepth"), 5);
			/* the circle of confusion grows with the square of the focal length (1 / tan^2 of half the view angle): a
			   wide shot keeps nearly everything sharp (a strong blur there made a street look like a tilt-shift model,
			   tsr1 intro), a long lens - close-ups, the scope - blurs the background. 3 px at 90 degrees */
			float t = tanf(Q_clamp(r_newrefdef.fov_x, 5.0f, 150.0f) * (float)M_PI / 360.0f);

			glUniform1f(GL3_UniformLoc(P.progcomp, "dofb"), GL3_DOF_CINE_BAND);
			glUniform4f(GL3_UniformLoc(P.progcomp, "dof"), DF.cinematic ? 2.0f : 1.0f, focus,
				Q_clamp(r_om_dof_aperture->value, 0.0f, 4.0f) * 3.0f / (t * t) * sc, 14.0f * sc);
		}
		else
		{
			glUniform4f(GL3_UniformLoc(P.progcomp, "dof"), 0, 0, 0, 0);
		}
	}

	PostDiscard(GL_DEPTH_STENCIL_ATTACHMENT);

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDepthMask(GL_FALSE);

	dbg = (int)r_om_post_debug->value;

	if (P.samples)
	{
		int i;

		for (i = 0; i < ((P.bloomthis || dbg) ? 2 : 1); i++)
		{
			glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
			glReadBuffer(i ? GL_COLOR_ATTACHMENT1 : GL_COLOR_ATTACHMENT0);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[i]);
			glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
				GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}

		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
	}

	GL3_Post_ProfMark("post_resolve");

	/* r_om_ssr: this view for the reflections of the next frame */
	if (P.mat)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.samples ? P.resolvefbo[0] : P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		SSRKeepColour();
	}

	GL3_Post_ProfMark("post_ssrkeep");

	if (P.bloomthis)
	{
		Bloom();
	}

	GL3_Post_ProfMark("post_bloom");

	hdr = P.hdr && P.lumfbo && !(r_newrefdef.rdflags & SOF_RDF_IRGOGGLES) && (r_fullbright->value == 0);

	if (hdr)
	{
		HDRExposure();
	}

	GL3_Post_ProfMark("post_hdr");

	/* r_om_fxaa: the composite goes to the FXAA texture first */
	fxaa = FxaaBegin();
	/* r_om_renderscale: composite (and FXAA) at the scene size into UP.tex, then up to the window */
	scaled = P.scaled && UpTarget();

	if (!fxaa)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, scaled ? UP.fbo : 0);

		if (scaled)
		{
			PostDiscard(GL_COLOR_ATTACHMENT0); /* the composite writes the view, the upscale reads only the view */
		}
	}

	if (fxaa || scaled || !P.scaled)
	{
		glViewport(P.vx, P.vy, P.vw, P.vh);
	}
	else
	{
		glViewport(P.wx, P.wy, P.ww, P.wh); /* scaled without the upscale pass: a plain stretch to the window */
	}

	fw = (float)P.w;
	fh = (float)P.h;
	mode = P.bloomthis ? 1 : 0;

	if (dbg == 1)
	{
		mode = 2;
	}
	else if ((dbg == 2) && P.bloomthis)
	{
		mode = 3;
	}

	GL3_UseProgram(P.progcomp);
	glUniform1i(P.comp_scene, 0);
	glUniform1i(P.comp_bloom, 1);
	glUniform1i(P.comp_emis, 2);
	glUniform4f(P.comp_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform1f(P.comp_intensity, r_om_bloom_intensity->value * 2.0f / (float)Q_max(P.nlevels, 1));
	glUniform1i(P.comp_mode, mode);
	/* r_om_lens: chromatic aberration, ghosts and halo of what glows, lens dirt (not over debug views or night vision) */
	{
		static cvar_t *ca, *fl, *dirt, *ghosts, *halo;
		qboolean nv = (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES) != 0;
		float cabump = 0;

		if (!ca)
		{
			ca = ri.Cvar_Get("r_om_lens_ca", "0.5", CVAR_ARCHIVE);
			fl = ri.Cvar_Get("r_om_lens_flare", "0.35", CVAR_ARCHIVE);
			dirt = ri.Cvar_Get("r_om_lens_dirt", "0.3", CVAR_ARCHIVE);
			/* the two parts of the flare on their own: the chain of ghosts across the frame and the halo ring */
			ghosts = ri.Cvar_Get("r_om_lens_ghosts", "1", CVAR_ARCHIVE);
			halo = ri.Cvar_Get("r_om_lens_halo", "1", CVAR_ARCHIVE);
		}

		/* r_om_hitfx: the game's screen tint in the composite (gl3_fx.c then draws no flat fill); a red one is a hit:
		   a short pulse of chromatic aberration with it */
		{
			static cvar_t *hitfx;
			const float *b = r_newrefdef.blend;
			float dmg = 0;

			if (!hitfx)
			{
				hitfx = ri.Cvar_Get("r_om_hitfx", "1", CVAR_ARCHIVE);
			}

			P.tinthandled = (hitfx->value != 0) && !nv && !dbg;

			if (P.tinthandled && (b[3] > 0) && (b[0] > 1.5f * b[1]) && (b[0] > 1.5f * b[2]))
			{
				dmg = 1;
			}

			glUniform4f(GL3_UniformLoc(P.progcomp, "tint"), b[0], b[1], b[2], P.tinthandled ? Q_clamp(b[3], 0.0f, 1.0f) : 0.0f);
			glUniform4f(GL3_UniformLoc(P.progcomp, "tintk"), dmg, 0, 0, 0);
			cabump = dmg * Q_clamp(b[3], 0.0f, 1.0f) * 4.0f;
		}

		/* r_om_nightvision: the tube's power-up (a surge to 1.8 over 0.35 s, settling by 1 s), a faint flicker */
		{
			static cvar_t *nvcv;
			float g = 0, t = r_newrefdef.time;

			if (!nvcv)
			{
				nvcv = ri.Cvar_Get("r_om_nightvision", "1", CVAR_ARCHIVE);
			}

			P.nvhandled = nv && !dbg && (nvcv->value != 0);

			if (!nv)
			{
				P.nvon = 0;
			}
			else if (P.nvon <= 0)
			{
				P.nvon = Q_max(t, 0.001f);
			}

			if (P.nvhandled)
			{
				float age = t - P.nvon;

				g = 2.6f * ((age < 0.35f) ? (age / 0.35f) * 1.8f : 1.0f + 0.8f * expf(-(age - 0.35f) * 4.0f));
			}

			glUniform4f(GL3_UniformLoc(P.progcomp, "nvis"), P.nvhandled ? 1.0f : 0.0f, g, t,
				0.96f + 0.04f * sinf(t * 37.0f) * sinf(t * 11.3f));
		}

		glUniform4f(GL3_UniformLoc(P.progcomp, "lens"), (dbg || nv) ? 0.0f : Q_clamp(ca->value + cabump, 0.0f, 6.0f),
			(dbg || nv || !P.bloomthis) ? 0.0f : Q_clamp(fl->value, 0.0f, 2.0f),
			(dbg || nv || !P.bloomthis) ? 0.0f : Q_clamp(dirt->value, 0.0f, 2.0f), (float)P.vw / (float)Q_max(P.vh, 1));
		glUniform2f(GL3_UniformLoc(P.progcomp, "lensgh"), Q_clamp(ghosts->value, 0.0f, 3.0f), Q_clamp(halo->value, 0.0f, 3.0f));
	}
	{
		static cvar_t *vivid;

		if (!vivid)
		{
			vivid = ri.Cvar_Get("r_om_vivid", "0", CVAR_ARCHIVE);
		}

		glUniform1i(P.comp_hdr, hdr ? 1 : ((vivid->value != 0.0f) ? 2 : 0));
	}
	glUniform1i(P.comp_exp, 3);
	glUniform1f(P.comp_sat, r_om_hdr_saturation->value);
	{
		float ob = 1.0f; /* (r_om_overbright is in the exposure, HDRExposure) */

		glUniform4f(P.comp_grade, 0.0f, Q_max(0.3f, Q_min(r_om_hdr_shadows->value, 2.0f)),
			Q_max(0.1f, r_om_hdr_brightness->value), ob);
		GL3_FxCfg_Ensure();
		float tone = 0.0f, chroma = 0.0f;
		if (giPreset && (giPreset->value == 0 || giPreset->value == 3))
		{
			if (r_om_softtone->value >= 1 || (r_om_softtone->value < 0 && giPreset->value == 3))
				tone = r_om_softtone->value >= 2 ? 1.65f : 1.0f;
			chroma = r_om_shadow_chroma->value < 0 ? (giPreset->value == 3 ? 1.0f : 0.0f) :
				Q_clamp(r_om_shadow_chroma->value, 0.0f, 1.0f);
		}
		glUniform4f(P.comp_tune, OM_FxCfg_Live("hdr_gamma"), OM_FxCfg_Live("hdr_shoulder"), tone, chroma);
	}
	if (hdr)
	{
		BindTex(GL_TEXTURE3, P.exptex[P.expcur]);
	}
	/* r_om_look: the grade of this view (not over the debug views nor night vision) */
	if (GL3_Look_Active() && !dbg && !(r_newrefdef.rdflags & SOF_RDF_IRGOGGLES))
	{
		GL3_Look_Uniforms(P.progcomp, r_newrefdef.time, (float)P.vw / (float)Q_max(P.vh, 1));
	}
	else
	{
		glUniform1i(GL3_UniformLoc(P.progcomp, "look"), 0);
	}
	BindTex(GL_TEXTURE2, P.texemis);
	BindTex(GL_TEXTURE1, P.nlevels ? P.leveltex[0] : P.texemis);
	if (mbbind)
	{
		BindTex(GL_TEXTURE5, P.texdepthcopy); /* r_om_motionblur */
	}
	BindTex(GL_TEXTURE0, P.texcolor);
	if (dofmips)
	{
		glGenerateMipmap(GL_TEXTURE_2D); /* r_om_dof: the frame's mip chain for the blur taps */
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	}
	DrawQuad();
	if (dofmips)
	{
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	}
	GL3_Post_ProfMark("post_composite");

	if (fxaa)
	{
		if (scaled)
		{
			FxaaEnd(UP.fbo, P.vx, P.vy, P.vw, P.vh);
		}
		else
		{
			FxaaEnd(0, P.wx, P.wy, P.ww, P.wh);
		}
	}

	if (scaled)
	{
		UpscaleEnd();
	}

	/* lightmap units were used: let the next lightmapped draw bind its pages again */
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE0);

	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	gl3post.active = gl3post.bloom = gl3post.soft = gl3post.volfog = false;
}
/* ------------------------------------------------------------------
 * GFX-modern r_om_volfog (docs/impl/GFX-modern.md 3): volumetric fog in
 * the SoF fog regions. After the opaque world and its overlay pass, a
 * full-view pass reconstructs each pixel's world position from the depth
 * copy, clips the eye ray against the boxes and boundary half-spaces of the
 * regions seen this frame and marches a few jittered steps through each:
 * height falloff as the overlay, a slow value noise (r_om_volfog_noise) and,
 * with a sun, light shafts from the static cascade map (lit steps brighten
 * the fog colour when looking towards the sun). On a frame this march owns,
 * the region pass is not painted again: the same colour twice was one flat
 * grey. A short range inside a long box reaches its opacity along the box,
 * and a height-falloff box feathers 80 units above its top. The overlay dim
 * still applies to the weapon and to effects.
 * Solid models are in the depth the march reads, so a door stops the ray.
 * The view weapon and translucent effects come later and are not in the volume
 * (they keep their SoF fog).
 * ------------------------------------------------------------------ */

/* the value-noise lattice of the fog and beam shaders: their former hash h3 at every integer point of a 64^3
   cell, repeated (every 64 noise cells: about 5800 units at the fog's noise scale), on unit 11 */
#define POST_NOISEUNIT 11
#define POST_NOISESIZE 64

static GLuint post_noisetex;

static void
PostNoiseBind(void)
{
	GL3_SelectTMU(GL_TEXTURE0 + POST_NOISEUNIT);

	if (!post_noisetex)
	{
		static byte lat[POST_NOISESIZE * POST_NOISESIZE * POST_NOISESIZE];
		int x, y, z;

		for (z = 0; z < POST_NOISESIZE; z++)
		{
			for (y = 0; y < POST_NOISESIZE; y++)
			{
				for (x = 0; x < POST_NOISESIZE; x++)
				{
					float px = x * 0.3183099f + 0.1f, py = y * 0.3183099f + 0.1f, pz = z * 0.3183099f + 0.1f, h;

					px = (px - floorf(px)) * 17.0f;
					py = (py - floorf(py)) * 17.0f;
					pz = (pz - floorf(pz)) * 17.0f;
					h = px * py * pz * (px + py + pz);
					h -= floorf(h);
					lat[(z * POST_NOISESIZE + y) * POST_NOISESIZE + x] = (byte)Q_min(255.0f, h * 256.0f);
				}
			}
		}

		glGenTextures(1, &post_noisetex);
		glBindTexture(GL_TEXTURE_3D, post_noisetex);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, POST_NOISESIZE, POST_NOISESIZE, POST_NOISESIZE, 0, GL_RED,
			GL_UNSIGNED_BYTE, lat);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
		glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
	}
	else
	{
		glBindTexture(GL_TEXTURE_3D, post_noisetex);
	}

	GL3_SelectTMU(GL_TEXTURE0);
}

static void
PostNoiseShutdown(void)
{
	if (post_noisetex)
	{
		glDeleteTextures(1, &post_noisetex);
		post_noisetex = 0;
	}
}

#define VOLFOG_MAXREGIONS 16

static cvar_t *r_om_volfog, *r_om_volfog_quality, *r_om_volfog_intensity, *r_om_volfog_overlaydim;
static cvar_t *r_om_volfog_shafts, *r_om_volfog_noise, *r_om_volfog_half;
#ifndef YQ2_GL3_GLES3
static cvar_t *r_om_local_air;
#endif

static struct
{
	qboolean tried;
	GLuint prog, progup;
	GLint u_depth, u_invpv, u_eye, u_prm, u_prm2, u_vr, u_rect;
	GLint up_fog, up_depth, up_rect, up_proj, up_size;
	GLuint halftex, halffbo;   /* the fog at half size (r_om_volfog_half) */
	int hw, hh;
	qboolean marched; /* GL3_Post_VolFogMarch filled halftex this view */
#ifndef YQ2_GL3_GLES3
	int airFirst, airCount;
#endif
	float vr[VOLFOG_MAXREGIONS * 32];
} V;

/* r_om_volfog_half: the fog marched at half size and brought up to the view where the depth agrees (the fog is
   smooth; the march at every pixel of a 1080p view took 2-9 ms in the fog of ger1, nyc1 and kos2) */
static const char *volfog_up_fs =
	"uniform sampler2D fogtex;\n"    /* half size: premultiplied fog colour, transmittance */
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"           /* projection C, D; depth range min, max */
	"uniform vec4 size;\n"           /* half size: width, height, 1/width, 1/height */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	"out vec4 outMaterial;\n"
	"float Dist(vec2 v)\n"
	"{\n"
	"	float z = texture(depthtex, rect.xy + v * rect.zw).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	float d = Dist(vuv);\n"
	"	vec2 p = vuv * size.xy - 0.5;\n"
	"	vec2 f = fract(p), b = (floor(p) + 0.5) * size.zw;\n"
	"	vec2 t[4] = vec2[4](b, b + vec2(size.z, 0.0), b + vec2(0.0, size.w), b + size.zw);\n"
	"	vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n"
	"	float k = 3.0 / (0.03 * d + 1.0), best = 1e9;\n"
	"	vec4 near = vec4(0.0, 0.0, 0.0, 1.0), sum = vec4(0.0);\n"
	"	float ws = 0.0;\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		vec2 tc = clamp(t[i], size.zw * 0.5, 1.0 - size.zw * 0.5);\n"
	"		float e = abs(Dist(tc) - d);\n"
	"		vec4 s = texture(fogtex, tc);\n"
	"		float wi = w[i] * exp(-e * k);\n"
	"		sum += s * wi;\n"
	"		ws += wi;\n"
	"		if (e < best) { best = e; near = s; }\n"
	"	}\n"
	/* no tap at this depth (a thin edge): the nearest in depth, the fog never drops out */
	"	vec4 fog = ws > 0.02 ? sum / ws : near;\n"
	"	outColor = fog;\n"
	"	outEmissive = vec4(0.0, 0.0, 0.0, fog.a);\n"
	"	outMaterial = vec4(0.0, 0.0, 0.0, fog.a);\n"
	"}\n";

static const char *volfog_fs =
	"uniform sampler2D depthtex;\n"
	"uniform mat4 invpv;\n"
	"uniform vec4 eye;\n"    /* xyz, time */
	"uniform vec4 prm;\n"    /* depth range min, max; intensity; shafts */
	"uniform vec4 prm2;\n"   /* regions, steps, noise, sun */
	"uniform vec4 vr[128];\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	/* value noise with smoothstep weights: the lattice hashes come from a 64^3 texture (PostNoiseBind) and the
	   trilinear filter does the 7 mixes at the smoothstepped coordinate - one fetch instead of 8 hashes */
	"uniform sampler3D noisetex;\n"
	"float vnoise(vec3 x)\n"
	"{\n"
	"	vec3 i = floor(x); vec3 f = fract(x); f = f * f * (3.0 - 2.0 * f);\n"
	"	return texture(noisetex, (i + f + 0.5) * (1.0 / 64.0)).r;\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float nz = (z - prm.x) / (prm.y - prm.x) * 2.0 - 1.0;\n"
	"	vec4 w = invpv * vec4(vuv * 2.0 - 1.0, nz, 1.0);\n"
	"	vec3 ro = eye.xyz;\n"
	"	vec3 dv = w.xyz / w.w - ro;\n"
	"	float tfull = length(dv);\n"
	"	if (w.w <= 0.0) tfull = 1e6;\n"
	"	float tmax = tfull;\n"
	"	float skyray = (tfull > 30000.0 && tfull < 64000.0) ? 1.0 : 0.0;\n"
	/* the sky box is about 37800 out and a cleared hole is the far plane. sib1's snow volume is split into
	   pockets that overlap, and each one of a long ray goes opaque, so the mountains become a flat lid.
	   Stop the sky-box ray early, and never let the stacked pockets erase it. A cleared hole stays past
	   64000. A world surface is inside 30000, so the distant map stays hidden. */
	"	if (skyray > 0.5) tmax = 320.0;\n"
	"	vec3 rd = dv / max(tfull, 0.001);\n"
	"	vec3 inv = 1.0 / (rd + sign(rd + 1e-9) * 1e-6);\n"
	"	float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
	"	int n = int(prm2.x + 0.5);\n"
	"	int steps = int(prm2.y + 0.5);\n"
	"	float ph = (prm2.w > 0.5) ? pow(max(dot(rd, omCsmSun.xyz), 0.0), 4.0) : 0.0;\n"
	"	vec3 acc = vec3(0.0);\n"
	"	float T = 1.0;\n"
	"	for (int i = 0; i < 16; i++)\n"
	"	{\n"
	"		if (i >= n) break;\n"
	"		vec4 a0 = vr[i * 8];\n"
	"		vec4 a1 = vr[i * 8 + 1];\n"
	"		vec4 a2 = vr[i * 8 + 2];\n"
	"		vec3 bmax = a1.xyz;\n"
	"		if (a1.w > 0.5) bmax.z += 80.0;\n" /* feather above a height-falloff box, the hard top stays in a1.z */
	"		vec3 ta = (a0.xyz - ro) * inv;\n"
	"		vec3 tb = (bmax - ro) * inv;\n"
	"		vec3 tn = min(ta, tb);\n"
	"		vec3 tf = max(ta, tb);\n"
	"		float t0 = max(max(tn.x, tn.y), max(tn.z, 0.0));\n"
	"		float t1 = min(min(tf.x, tf.y), min(tf.z, tmax));\n"
#ifndef YQ2_GL3_GLES3
	/* Negative height flags belong to the local air boxes, never BSP fog. */
	"		if (a1.w < 0.0) {\n"
	"			if (t1 <= t0) continue;\n"
	"			float ds = (t1-t0)/float(steps), sum = 0.0;\n"
	"			for (int s=0; s<steps; ++s) {\n"
	"				vec3 p = ro + rd*(t0+(float(s)+jit)*ds);\n"
	"				vec3 q = (p-a0.xyz)/(a1.xyz-a0.xyz);\n"
	"				vec3 drift = vec3(-4.0,2.0,0.7)*eye.w;\n"
	"				float d;\n"
	"				if (a1.w == -1.0) {\n"
	"					vec2 edge = smoothstep(vec2(0.0),vec2(0.19),min(q.xy,1.0-q.xy));\n"
	"					float n = vnoise((p+drift)*vec3(0.017,0.012,0.035));\n"
	"					d = edge.x*edge.y*(1.0-q.z)*(1.0-q.z)*smoothstep(0.18,0.78,n);\n"
	/* Sheltered tunnel: clear foreground, no moving banks at the feet. */
	"				} else if (a1.w == -8.0) {\n"
	"					vec2 edge = smoothstep(vec2(0.0),vec2(0.24),min(q.xy,1.0-q.xy));\n"
	"					d = edge.x*edge.y*(1.0-q.z)*smoothstep(96.0,320.0,t0+(float(s)+jit)*ds);\n"
	"				} else if (a1.w == -2.0) {\n"
	"					float h = 1.0-q.z;\n"
	"					vec2 axis = vec2(a1.x-8.0-48.0*h,(a0.y+a1.y)*0.5);\n"
	"					d = (1.0-smoothstep(0.1,1.0,length(p.xy-axis)/(10.0+56.0*h)))*q.z;\n"
	"					d *= 0.5+vnoise((p+drift)*0.052);\n"
	"				} else if (a1.w == -5.0) {\n"
	"					float radius = mix(1.0,0.16,q.z);\n"
	"					vec2 apex = (vr[i*8+3].xy-a0.xy)/(a1.xy-a0.xy);\n"
	"					vec2 axis = mix(vec2(0.5),apex,q.z);\n"
	"					d = (1.0-smoothstep(0.1,1.0,length(q.xy-axis)*2.0/radius))*q.z;\n"
	"					d *= 0.5+vnoise((p+drift)*0.052);\n"
	/* Distance to the whole diffuser, not a spot at its centre. Expand the
	   soft edge with distance and lose brightness before reaching the floor. */
	"				} else if (a1.w == -7.0) {\n"
	"					vec4 lamp = vr[i*8+3];\n"
	"					vec2 centre = mix((a0.xy+a1.xy)*0.5,lamp.xy,q.z);\n"
	"					vec2 gap = max(abs(p.xy-centre)-lamp.zw,vec2(0.0));\n"
	"					float blur = 7.0+(1.0-q.z)*(a1.x-a0.x)*0.42;\n"
	"					vec2 edge = smoothstep(vec2(0.0),vec2(0.23),min(q.xy,1.0-q.xy));\n"
	"					d = edge.x*edge.y*(1.0-smoothstep(0.0,blur,length(gap)))*q.z*q.z*q.z;\n"
	"					d *= 0.80+0.4*vnoise((p+drift)*0.052);\n"
	"				} else if (a1.w == -6.0) {\n"
	"					vec3 face = vr[i*8+3].xyz;\n"
	"					vec2 seed = mix(a1.xy,a0.xy,step(vec2(0.0),face.xy));\n"
	"					float run = dot(p.xy-seed,face.xy);\n"
	"					float span = dot(a1.xy-a0.xy,abs(face.xy));\n"
	"					vec2 pane = vec2(face.x==0.0?p.x-a0.x:p.y-a0.y,p.z-a1.z+face.z+0.70*run);\n"
	"					vec2 border = min(pane,vec2(face.x==0.0?a1.x-a0.x:a1.y-a0.y,face.z)-pane);\n"
	"					vec2 bar = abs(fract(pane/32.0)-0.5);\n"
	"					d = smoothstep(0.0,12.0,min(border.x,border.y))*smoothstep(0.0,0.70,1.0-run/span);\n"
	"					d *= (1.0-0.65*smoothstep(0.26,0.5,max(bar.x,bar.y)))*(0.55+vnoise((p+drift)*0.029));\n"
	"				} else {\n"
	/* Back-project to the panes. Fade the mullions and the shaft before the trailers. */
	"					bool side = a1.w == -4.0;\n"
	"					float run = side ? p.y-a0.y : a1.x-p.x;\n"
	"					vec2 pane = vec2(side ? p.x-a0.x : p.y-a0.y,p.z-a1.z+64.0+0.70*run);\n"
	"					vec2 border = min(pane,vec2(256.0,64.0)-pane);\n"
	"					vec2 bar = abs(fract(pane/32.0)-0.5);\n"
	"					d = smoothstep(0.0,12.0,min(border.x,border.y))*smoothstep(0.0,0.70,side ? 1.0-q.y : q.x);\n"
	"					d *= 1.0-0.65*smoothstep(0.26,0.5,max(bar.x,bar.y));\n"
	"					d *= 0.55+vnoise((p+drift)*0.029);\n"
	"				}\n"
	"				sum += d;\n"
	"			}\n"
	"			float phase = a1.w <= -3.0 ? max(0.0,(a1.w == -4.0 ? -rd.y : rd.x)*0.82+rd.z*0.57) : 0.0;\n"
	"			if (a1.w == -5.0 || a1.w == -7.0 || a1.w == -8.0) phase = 0.0;\n"
	"			if (a1.w == -6.0) phase = max(0.0,-dot(rd.xy,vr[i*8+3].xy)*0.82+rd.z*0.57);\n"
	"			float al = a2.w*(1.0+0.63*phase*phase)*(1.0-exp(-a0.w*ds*sum));\n"
	"			acc += T*al*a2.rgb; T *= 1.0-al;\n"
	"			continue;\n"
	"		}\n"
#endif
	"		for (int k = 0; k < 5; k++)\n"
	"		{\n"
	"			vec4 pl = vr[i * 8 + 3 + k];\n"
	"			float a = dot(pl.xyz, ro) - pl.w;\n"
	"			float b = dot(pl.xyz, rd);\n"
	"			if (abs(b) < 1e-5) { if (a < 0.0) t1 = -1.0; }\n"
	"			else if (b > 0.0) t0 = max(t0, -a / b);\n"
	"			else t1 = min(t1, -a / b);\n"
	"		}\n"
	"		if (t1 <= t0 || a2.w <= 0.0) continue;\n"
	"		float len = t1 - t0;\n"
	"		float ds = len / float(steps);\n"
	"		float dens = 0.0, lit = 0.0;\n"
	"		for (int s = 0; s < 64; s++)\n"
	"		{\n"
	"			if (s >= steps) break;\n"
	"			vec3 p = ro + rd * (t0 + (float(s) + jit) * ds);\n"
	"			float d = 1.0;\n"
	"			if (a1.w > 0.5)\n"
	"			{\n"
	"				float span = max(a1.z - a0.z, 1.0);\n"
	"				float u = clamp((a1.z + 80.0 - p.z) / (span + 80.0), 0.0, 1.0);\n"
	"				d = u * u;\n"
	"			}\n"
	"			if (prm2.z > 0.0) d *= 1.0 + prm2.z * (vnoise(p * 0.011 + vec3(0.0, eye.w * 0.07, eye.w * 0.11)) * 2.0 - 1.0);\n"
	"			dens += d;\n"
	"			if (ph > 0.001)\n"
	"			{\n"
	"				float fade;\n"
	"				int c = omCsmCascade(p, fade);\n"
	"				float l = (c < 0) ? 0.5 : mix(0.5, omCsmStatic(c, p, vec3(0.0)), fade);\n"
	"				lit += l * d;\n"
	"			}\n"
	"		}\n"
	"		dens /= float(steps);\n"
	"		float al = clamp(a2.w * prm.z, 0.0, 1.0) * (1.0 - exp(-a0.w * dens * len));\n"
	"		vec3 col = a2.rgb;\n"
	"		if (ph > 0.001) col *= 1.0 + prm.w * 0.5 * ph * (lit / float(steps)) / max(dens, 0.001);\n"
	"		acc += T * al * col;\n"
	"		T *= 1.0 - al;\n"
	"	}\n"
	"	if (skyray > 0.5 && T < 0.45)\n"
	"	{\n"
	"		float keep = (1.0 - 0.45) / max(1.0 - T, 0.001);\n"
	"		acc *= keep;\n"
	"		T = 0.45;\n"
	"	}\n"
	"	outColor = vec4(acc, T);\n"
	"	outEmissive = vec4(0.0, 0.0, 0.0, T);\n"
	"}\n";

static void
VolFogCvars(void)
{
	if (!r_om_volfog)
	{
		r_om_volfog = ri.Cvar_Get("r_om_volfog", "1", CVAR_ARCHIVE);
		r_om_volfog_quality = ri.Cvar_Get("r_om_volfog_quality", "1", CVAR_ARCHIVE); /* 2 looked the same on the tour views */
		r_om_volfog_intensity = ri.Cvar_Get("r_om_volfog_intensity", "0.4", CVAR_ARCHIVE);
		r_om_volfog_overlaydim = ri.Cvar_Get("r_om_volfog_overlaydim", "0.85", CVAR_ARCHIVE);
		r_om_volfog_shafts = ri.Cvar_Get("r_om_volfog_shafts", "1", CVAR_ARCHIVE);
		r_om_volfog_noise = ri.Cvar_Get("r_om_volfog_noise", "0.25", CVAR_ARCHIVE);
		r_om_volfog_half = ri.Cvar_Get("r_om_volfog_half", "1", CVAR_ARCHIVE);
#ifndef YQ2_GL3_GLES3
		r_om_local_air = ri.Cvar_Get("r_om_local_air", "0", CVAR_ARCHIVE);
#endif
	}
}

#ifndef YQ2_GL3_GLES3
#include "gl3_air.h"

/* This map has no region fog. Use the existing depth-limited march, not
   a second atmosphere over the radial or authored region passes. */
static qboolean
LocalAirWanted(void)
{
	return r_om_local_air->value > 0 && (giPreset->value == 0 || giPreset->value == 3) &&
		gl3_worldmodel && !Q_stricmp(gl3_worldmodel->name, "maps/dm/nycctf1.bsp");
}

static int
LocalAirBoxes(void)
{
	/* min, extinction; max, shape; tint, maximum opacity. The two h_light5
	   downlights at the shutters and three banks of w_win2 warehouse panes. */
	static const float boxes[][12] = {
		{ 512, 1536, 0, .006f, 896, 2032, 64, -1, .48f, .52f, .58f, .35f },
		{ 752, 1528, 0, .011f, 896, 1672, 192, -2, 1, .76f, .42f, .42f },
		{ 752, 1784, 0, .011f, 896, 1928, 192, -2, 1, .76f, .42f, .42f },
		{ 864, -576, 80, .008f, 1072, -320, 296, -3, 1, .83f, .57f, .33f },
		{ 864, -192, 80, .008f, 1072, 64, 296, -3, 1, .83f, .57f, .33f },
		{ 640, -768, 64, .007f, 896, -528, 296, -4, 1, .83f, .57f, .30f }
	};
	int n = 0;
	for (int i = 0; i < (int)(sizeof(boxes) / sizeof(boxes[0])); ++i)
	{
		const float *b = boxes[i];
		vec3_t mins = { b[0], b[1], b[2] }, maxs = { b[4], b[5], b[6] };
		vec3_t mid, delta;
		VectorAdd(mins, maxs, mid);
		VectorMA(r_newrefdef.vieworg, -0.5f, mid, delta);
		float fade = Q_clamp((1100.0f - VectorLength(delta)) / 300.0f, 0.0f, 1.0f);
		if (fade <= 0 || R_CullBox(mins, maxs, frustum))
			continue;
		float *dst = V.vr + n++ * 32;
		memcpy(dst, b, sizeof(boxes[0]));
		dst[11] *= fade * Q_min(1.0f, r_om_local_air->value) * Q_min(1.0f, r_om_volfog_intensity->value / 0.4f);
	}
	return n;
}
#endif

static qboolean
VolFogWanted(void)
{
	VolFogCvars();
	if (!r_om_volfog->value || r_om_volfog_intensity->value <= 0 ||
		(int)gl_fogmode->value == 2 || (int)gl_fogmode->value == 3)
		return false;
#ifndef YQ2_GL3_GLES3
	if (LocalAirWanted() || AutoAirWanted())
		return true;
#endif
	return GL3_Fog_NumRegions() > 0;
}

float
GL3_VolFog_OverlayDim(void)
{
	if (!gl3post.volfog)
	{
		return 1.0f;
	}

	return Q_max(0.0f, Q_min(r_om_volfog_overlaydim->value, 1.0f));
}

static qboolean
VolFogProgram(void)
{
	char *fs;
	GLuint v, f, p;
	GLint ok = 0;

	if (V.tried)
	{
		return V.prog != 0;
	}

	V.tried = true;
	fs = GL3_CSM_Prepend(volfog_fs);

	if (!fs)
	{
		return false;
	}

	v = CompilePost(GL_VERTEX_SHADER, post_vs);
	f = CompilePost(GL_FRAGMENT_SHADER, fs);
	free(fs);

	if (!v || !f)
	{
		if (v) glDeleteShader(v);
		if (f) glDeleteShader(f);
		R_Printf(PRINT_ALL, "r_om_volfog: shader failed, volumetric fog off\n");
		return false;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	GL3_Post_BindOutputs(p);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_volfog: link failed: %s\n", log);
		glDeleteProgram(p);
		return false;
	}

	V.prog = p;
	V.u_depth = glGetUniformLocation(p, "depthtex");
	V.u_invpv = glGetUniformLocation(p, "invpv");
	V.u_eye = glGetUniformLocation(p, "eye");
	V.u_prm = glGetUniformLocation(p, "prm");
	V.u_prm2 = glGetUniformLocation(p, "prm2");
	V.u_vr = glGetUniformLocation(p, "vr");
	V.u_rect = glGetUniformLocation(p, "rect");
	GL3_UseProgram(p);
	GL3_CSM_BindProgram(p);
	glUniform1i(V.u_depth, 3); /* the depth copy on unit 3: unit 7 may hold the lamp shadows' raw cubes (gl3_lshadow.c) */
	glUniform1i(glGetUniformLocation(p, "noisetex"), POST_NOISEUNIT);

	/* the upsampling pass of r_om_volfog_half (without it the fog is marched at full size) */
	v = CompilePost(GL_VERTEX_SHADER, post_vs);
	f = CompilePost(GL_FRAGMENT_SHADER, volfog_up_fs);

	if (v && f)
	{
		p = glCreateProgram();
		glAttachShader(p, v);
		glAttachShader(p, f);
		GL3_Post_BindOutputs(p);
		glLinkProgram(p);
		glGetProgramiv(p, GL_LINK_STATUS, &ok);

		if (ok)
		{
			V.progup = p;
			V.up_fog = glGetUniformLocation(p, "fogtex");
			V.up_depth = glGetUniformLocation(p, "depthtex");
			V.up_rect = glGetUniformLocation(p, "rect");
			V.up_proj = glGetUniformLocation(p, "proj");
			V.up_size = glGetUniformLocation(p, "size");
			GL3_UseProgram(p);
			glUniform1i(V.up_fog, 0);
			glUniform1i(V.up_depth, 7);
		}
		else
		{
			glDeleteProgram(p);
		}
	}

	if (v) glDeleteShader(v);
	if (f) glDeleteShader(f);

	return true;
}

/* the half-size fog target for this view size; false: march at full size */
static qboolean
VolFogHalfTarget(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int w = Q_max(P.vw / 2, 1), h = Q_max(P.vh / 2, 1);
	GLint fbo = 0;

	if (!V.progup || !r_om_volfog_half->value)
	{
		return false;
	}

	if (V.halftex && V.hw == w && V.hh == h)
	{
		return true;
	}

	if (V.halffbo) glDeleteFramebuffers(1, &V.halffbo);
	if (V.halftex) glDeleteTextures(1, &V.halftex);
	V.halffbo = V.halftex = 0;

	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
	V.halftex = NewTexture(OM_RT_FMT, GL_RGBA, OM_RT_TYPE, w, h, GL_NEAREST);
	glGenFramebuffers(1, &V.halffbo);
	glBindFramebuffer(GL_FRAMEBUFFER, V.halffbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, V.halftex, 0);
	glDrawBuffers(1, one);

	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glDeleteFramebuffers(1, &V.halffbo);
		glDeleteTextures(1, &V.halftex);
		V.halffbo = V.halftex = 0;
		glDeleteProgram(V.progup);
		V.progup = 0;
		return false;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	V.hw = w;
	V.hh = h;
	return true;
}

/* the march's uniforms and state; false: no fog this view */
static qboolean
VolFogBegin(void)
{
	static const int stepsof[4] = {6, 10, 16, 28};
	int n, q;
	float fw, fh;

	if (!P.bound || !gl3post.volfog || !P.depthcopied)
		return false;
	if (GL3_Fog_Radial())
	{
#ifndef YQ2_GL3_GLES3
		if (!AutoAirWanted())
			return false;
		n = 0; /* Only local air marches; keep the radial screen pass. */
#else
		return false;
#endif
	}
	else
		n = GL3_Fog_VolumeRegions(V.vr, VOLFOG_MAXREGIONS);
#ifndef YQ2_GL3_GLES3
	V.airFirst = n;
	if (!GL3_Fog_NumRegions() && LocalAirWanted() && !GL3_Fog_Radial())
		V.airCount = LocalAirBoxes();
	else if (AutoAirWanted())
		V.airCount = AutoAirBoxes(n);
	n += V.airCount;
#endif

	if ((n <= 0) || !VolFogProgram())
	{
		return false;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();

	q = (int)r_om_volfog_quality->value;
	q = (q < 0) ? 0 : ((q > 3) ? 3 : q);
	fw = (float)P.w;
	fh = (float)P.h;

	GL3_UseProgram(V.prog);
	BindTex(GL_TEXTURE3, P.texdepthcopy);
	glUniform4f(V.u_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniformMatrix4fv(V.u_invpv, 1, GL_FALSE, GL3_CSM_InvPV());
	glUniform4f(V.u_eye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2], r_newrefdef.time);
	glUniform4f(V.u_prm, gl3depthmin, gl3depthmax, r_om_volfog_intensity->value, Q_max(0.0f, r_om_volfog_shafts->value));
	glUniform4f(V.u_prm2, (float)n, (float)stepsof[q], Q_max(0.0f, Q_min(r_om_volfog_noise->value, 0.9f)),
		(GL3_CSM_Active() && (r_om_volfog_shafts->value > 0)) ? 1.0f : 0.0f);
	glUniform4fv(V.u_vr, n * 8, V.vr);

	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	PostNoiseBind();

	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);
	return true;
}

static void
VolFogEnd(void)
{
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
}

/* right after the depth copy: the half-size march. It needs only that copy, which already holds the solid
   models, so a door stops the ray instead of wearing the fog of the wall behind it. On a tiled GPU (Adreno)
   the copy and the march break the scene pass once; the upsample follows the screen fog (GL3_Post_VolFog).
   Adreno 610, tsr1 standard view of the earlier split: 25.5 -> 25.0 ms. */
void
GL3_Post_VolFogMarch(void)
{
	qboolean cull;

	V.marched = false;
#ifndef YQ2_GL3_GLES3
	V.airCount = 0;
#endif
	cull = glIsEnabled(GL_CULL_FACE);

	if (!VolFogBegin())
	{
		return;
	}

	if (VolFogHalfTarget())
	{
		glDisable(GL_BLEND);
		glBindFramebuffer(GL_FRAMEBUFFER, V.halffbo);
		PostDiscard(GL_COLOR_ATTACHMENT0); /* the march writes every texel */
		glViewport(0, 0, V.hw, V.hh);
		DrawQuad();
		GL3_Post_ProfMark("vf_march");
		/* the scene framebuffer and the view are known: no driver query every frame */
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glViewport(P.vx, P.vy, P.vw, P.vh);
		V.marched = true;
	}

	VolFogEnd();

	if (cull)
	{
		glEnable(GL_CULL_FACE);
	}
}

/* after the overlay pass of the opaque world: the fog over the view where the depth agrees (or, without the
   half-size target, marched here at full size) */
void
GL3_Post_VolFog(void)
{
	float fw = (float)P.w, fh = (float)P.h;

	if (V.marched)
	{
		V.marched = false;

		if (!P.bound || !gl3post.volfog)
		{
			return;
		}

		GL3_Draw3DBatchesNow();
		GL3_FX_Flush();
		glDisable(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);
		glDisable(GL_CULL_FACE);
		GL3_UseProgram(V.progup);
		glUniform4f(V.up_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(V.up_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin,
			gl3depthmax);
		glUniform4f(V.up_size, (float)V.hw, (float)V.hh, 1.0f / V.hw, 1.0f / V.hh);
		GL3_SelectTMU(GL_TEXTURE7);
		glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
		BindTex(GL_TEXTURE0, V.halftex);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_SRC_ALPHA);
		DrawQuad();
		VolFogEnd();
		return;
	}

	if (!VolFogBegin())
	{
		return;
	}

	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_SRC_ALPHA);
	DrawQuad();
	VolFogEnd();
}

static void
VolFogShutdown(void)
{
#ifndef YQ2_GL3_GLES3
	airBuilt = -1;
#endif
	if (V.prog)
	{
		if (gl3state.currentShaderProgram == V.prog)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(V.prog);
	}

	if (V.progup)
	{
		if (gl3state.currentShaderProgram == V.progup)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(V.progup);
	}

	if (V.halffbo) glDeleteFramebuffers(1, &V.halffbo);
	if (V.halftex) glDeleteTextures(1, &V.halftex);
	PostNoiseShutdown();
	memset(&V, 0, sizeof(V));
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_beams: volumetric light beams. Some Ghoul light models
 * carry a painted, additive light cone (street lamps, search lights: a part
 * textured ".../BEAM"). The Ghoul system marks such textures
 * (OM_GHL_BEAM_HINT); the emulation hands their triangles here instead of
 * drawing them. At the end of the view each captured cone is fitted (axis,
 * narrow and wide radius), gets a perspective shadow map from its narrow end
 * (static world and this frame's Ghoul casters) and is ray-marched over the
 * full depth of the view: soft edges, slow dust and the shadows of the
 * characters inside the beam. A shot lamp loses its beam part (its _OFF
 * model) and the beam is gone; a moving search light moves its beam.
 * ------------------------------------------------------------------ */

#define BEAM_MAXTEX 64
#define BEAM_MAXCAP 16
#define BEAM_DRAW 4
#define BEAM_SHADOW 512
#define BEAM_UNIT 9         /* GL_TEXTURE9 */
#define BEAM_MAXDYN (3 * 1024 * 1024)
#define BEAM_PROF 32        /* brightness of the painted cone texture along t */

#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#endif

static cvar_t *r_om_beams, *r_om_beams_intensity, *r_om_beams_shadows, *r_om_beams_noise, *r_om_beams_debug;
static cvar_t *r_om_beams_motes, *r_om_beams_groundshadow, *r_om_beams_half;

#define BEAM_MOTES 220      /* dust motes per beam at r_om_beams_motes 1 */

typedef struct
{
	GLuint tex;
	float *v;       /* world-space vertices, 3 floats each */
	int nv, cap;    /* floats */
	float *t;       /* texture coordinate t of each vertex */
	int tcap;
	vec3_t mins, maxs;
} beamcap_t;

typedef struct
{
	vec3_t apex, axis, color;
	float len, r0, r1, dist;
	float hs, he;   /* where the painted light starts and ends, as fractions of len */
	float score, fade; /* BeamSelect: the rank (distance, kept beams favoured) and the fade-in */
	int hist;          /* its beamhist entry, -1 = a lamp not seen in the last second */
} beam_t;

/* the beams drawn in the last frames, by their lamp (a rotating light keeps its apex): a beam that was drawn keeps its
   slot until another is clearly nearer (hysteresis), a new one fades in - with more painted cones in view than
   BEAM_DRAW, nearly equally distant lamps took the slots in turns frame by frame and blinked (tsr1 police car) */
#define BEAM_HIST 16
static struct
{
	vec3_t apex;
	float fade, time;
	qboolean drawn;
} beamhist[BEAM_HIST];

static struct
{
	GLuint marked[BEAM_MAXTEX];
	float markcol[BEAM_MAXTEX][3];
	float markprof[BEAM_MAXTEX][BEAM_PROF];
	int nmarked;

	beamcap_t cap[BEAM_MAXCAP];
	int ncap;

	float *dyn, *flt;      /* this view's Ghoul casters (world space); per-beam filtered copy */
	int numdyn, maxdyn, maxflt;
	float *tmp;
	int maxtmp;

	qboolean tried;
	GLuint prog, shadowtex, shadowfbo;
	GLuint readfbo;            /* the cached world-only layer as a blit source */
	float worldvp[BEAM_DRAW][16]; /* the lamp projection each world-only layer was drawn with */
	int worldgen[BEAM_DRAW];   /* and the static build / texture generation, 0 = none */
	int texgen;
	GLint u_depth, u_shadow, u_invpv, u_eye, u_prm, u_prm2, u_b0, u_b1, u_b2, u_b3, u_bvp, u_rect;

	/* r_om_beams_half: the march at half size and its depth-aware upsample */
	qboolean uptried;
	GLuint progup, halftex, halffbo;
	GLint up_rect, up_proj, up_size;
	int hw, hh;

	/* dust motes */
	qboolean mtried;
	GLuint mprog;
	GLint m_pv, m_eye, m_prm, m_b0, m_b1, m_b2, m_b3, m_bvp, m_layer, m_shadow;

	/* character shadows on lit surfaces */
	qboolean stried;
	GLuint sprog;
	GLint s_depth, s_shadow, s_invpv, s_eye, s_prm, s_b0, s_b1, s_b2, s_b3, s_bvp, s_rect;

	/* the beams of the last view, for the Ghoul ground shadows drawn before this view's beams are known */
	float pools[BEAM_DRAW * 16];
	int npools;
} B;

/* character shadows in a lamp's pool: a surface point inside a beam that the static world leaves lit (the
   lightmap holds the lamp there) but a Ghoul caster blocks loses part of its light; multiplied into the
   scene before the beams are added. Layers 0..3 hold world + casters, layers 4..7 the world alone. */
static const char *beamshade_fs =
	"uniform sampler2D depthtex;\n"
	"uniform sampler2DArrayShadow beamshadow;\n"
	"uniform mat4 invpv;\n"
	"uniform vec4 eye;\n"     /* xyz; mode: 0 darken (the lamp's character shadows), 1 lighten (the lamp fills
	                             the sun's character shadow inside its pool; output = extra factor - 1) */
	"uniform vec4 prm;\n"     /* depth range min, max; strength; beams */
	"uniform vec4 b0[4];\n"
	"uniform vec4 b1[4];\n"
	"uniform vec4 b2[4];\n"
	"uniform vec4 b3[4];\n"
	"uniform mat4 bvp[4];\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float nz = (z - prm.x) / (prm.y - prm.x) * 2.0 - 1.0;\n"
	"	vec4 w = invpv * vec4(vuv * 2.0 - 1.0, nz, 1.0);\n"
	"	vec3 p = w.xyz / w.w;\n"
	"	float f = 1.0, fill = 0.0;\n"
	"	int n = int(prm.w + 0.5);\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		if (i >= n) break;\n"
	"		vec3 q = p - b0[i].xyz;\n"
	"		float h = dot(q, b1[i].xyz);\n"
	"		float hn = h / b0[i].w;\n"
	/* the pool lies on the ground at and a little beyond the painted cone's wide end */
	"		if (hn < b3[i].x || hn > 1.3) continue;\n"
	"		float R = max(mix(b1[i].w, b2[i].w, hn), 0.5);\n"
	"		float rad = 1.0 - smoothstep(0.6, 1.0, length(q - h * b1[i].xyz) / R);\n"
	"		if (rad <= 0.0) continue;\n"
	"		vec4 sp = bvp[i] * vec4(p, 1.0);\n"
	"		vec3 sc = sp.xyz / sp.w * 0.5 + 0.5;\n"
	"		if (any(lessThan(sc, vec3(0.0))) || any(greaterThan(sc, vec3(1.0)))) continue;\n"
	"		float lall = texture(beamshadow, vec4(sc.xy, float(i), sc.z - 0.004));\n"
	"		float lworld = texture(beamshadow, vec4(sc.xy, float(i + 4), sc.z - 0.004));\n"
	/* only points on the static surface the lamp sees (the lightmap holds the pool there); a model in
	   front of it (the character itself, the lamp housing) lies nearer than that surface and is left */
	"		float onworld = 1.0 - texture(beamshadow, vec4(sc.xy, float(i + 4), sc.z + 0.008));\n"
	"		float pool = lworld * onworld * rad * smoothstep(b3[i].x, b3[i].x + 0.1, hn);\n"
	"		f *= 1.0 - prm.z * pool * (1.0 - lall);\n"
	"		fill = max(fill, pool * lall);\n"
	"	}\n"
	"	if (eye.w < 0.5)\n"
	"	{\n"
	"		outColor = vec4(f, f, f, 1.0);\n"
	"		outEmissive = vec4(1.0);\n"
	"		return;\n"
	"	}\n"
	/* (the sun's character shadow in a lamp's pool is faint by itself now: the world shaders take away only the
	   sun's part of the light, gl3_csm.c omCsmApply) */
	"	outColor = vec4(0.0);\n"
	"	outEmissive = vec4(0.0);\n"
	"}\n";

/* dust motes: points placed and moved from their index and the clock alone, lit by the beam profile and
   its shadow map, depth-tested against the scene */
static const char *mote_vs =
	"uniform mat4 pv;\n"
	"uniform vec4 eye;\n"     /* xyz, time */
	"uniform vec4 prm;\n"     /* brightness, pixels per unit at distance 1, shadows */
	"uniform vec4 b0, b1, b2, b3;\n"
	"uniform mat4 bvp;\n"
	"uniform float layer;\n"
	"uniform sampler2DArrayShadow beamshadow;\n"
	"out vec3 vcol;\n"
	"float hash(float n) { return fract(sin(n) * 43758.5453); }\n"
	"void main()\n"
	"{\n"
	"	float s = float(gl_VertexID) + layer * 1013.0;\n"
	"	float h1 = hash(s * 1.13 + 0.1), h2 = hash(s * 2.71 + 0.3), h3 = hash(s * 3.37 + 0.7), h4 = hash(s * 5.19 + 0.9);\n"
	/* slow settling along the beam, wrapping from its end back to its start (faded at both) */
	"	float fall = fract(h1 + eye.w * (0.004 + 0.006 * h4));\n"
	"	float hn = mix(b3.x, b3.y, fall);\n"
	"	float R = mix(b1.w, b2.w, hn);\n"
	"	vec3 ax = b1.xyz;\n"
	"	vec3 up = abs(ax.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
	"	vec3 sx = normalize(cross(ax, up)), sy = cross(ax, sx);\n"
	"	float ang = 6.2831853 * h2 + eye.w * 0.05 * (h3 - 0.5);\n"
	"	float rr = sqrt(h3) * R * 0.85;\n"
	"	vec3 p = b0.xyz + ax * (hn * b0.w) + (sx * cos(ang) + sy * sin(ang)) * rr;\n"
#ifndef YQ2_GL3_GLES3
	"	if (b3.z > 0.0) p.xy += (vec2(hash(s+7.3),hash(s+23.7))*2.0-1.0)*b3.zw;\n"
#endif
	"	p += vec3(sin(eye.w * 0.37 + h4 * 40.0), sin(eye.w * 0.29 + h2 * 40.0), sin(eye.w * 0.33 + h1 * 40.0)) * 1.5;\n"
	"	float a = (1.0 - smoothstep(0.45, 1.0, rr / max(R, 0.5))) * smoothstep(0.0, 0.12, fall) * pow(1.0 - fall, 1.3);\n"
	"	a *= 0.55 + 0.45 * sin(eye.w * (1.5 + 2.0 * h4) + h1 * 60.0);\n"   /* a glint as it turns */
	"	if (prm.z > 0.5)\n"
	"	{\n"
	"		vec4 sp = bvp * vec4(p, 1.0);\n"
	"		vec3 sc = sp.xyz / sp.w * 0.5 + 0.5;\n"
	"		a *= texture(beamshadow, vec4(sc.xy, layer, sc.z - 0.0015));\n"
	"	}\n"
	"	vec4 cp = pv * vec4(p, 1.0);\n"
	"	gl_Position = cp;\n"
	"	gl_PointSize = clamp(prm.y * (0.5 + 0.5 * h2) / max(cp.w, 1.0), 1.0, 5.0);\n"
	"	vcol = b2.rgb * prm.x * max(a, 0.0);\n"
	"}\n";

static const char *mote_fs =
	"in vec3 vcol;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	"void main()\n"
	"{\n"
	"	float f = 1.0 - smoothstep(0.15, 0.5, length(gl_PointCoord - vec2(0.5)));\n"
	"	outColor = vec4(vcol * f, 0.0);\n"
	"	outEmissive = vec4(0.0);\n"
	"}\n";

static const char *beam_fs =
	"uniform sampler2D depthtex;\n"
	"uniform sampler2DArrayShadow beamshadow;\n"
	"uniform mat4 invpv;\n"
	"uniform vec4 eye;\n"     /* xyz, time */
	"uniform vec4 prm;\n"     /* depth range min, max; intensity; noise */
	"uniform vec4 prm2;\n"    /* beams, steps, shadows */
	"uniform vec4 b0[4];\n"   /* narrow end, length */
	"uniform vec4 b1[4];\n"   /* axis (narrow to wide), narrow radius */
	"uniform vec4 b2[4];\n"   /* colour, wide radius */
	"uniform vec4 b3[4];\n"   /* light start, end (fractions of the length, from the painted texture) */
	"uniform mat4 bvp[4];\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	/* value noise with smoothstep weights: the lattice hashes come from a 64^3 texture (PostNoiseBind) and the
	   trilinear filter does the 7 mixes at the smoothstepped coordinate - one fetch instead of 8 hashes */
	"uniform sampler3D noisetex;\n"
	"float vnoise(vec3 x)\n"
	"{\n"
	"	vec3 i = floor(x); vec3 f = fract(x); f = f * f * (3.0 - 2.0 * f);\n"
	"	return texture(noisetex, (i + f + 0.5) * (1.0 / 64.0)).r;\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float nz = (z - prm.x) / (prm.y - prm.x) * 2.0 - 1.0;\n"
	"	vec4 w = invpv * vec4(vuv * 2.0 - 1.0, nz, 1.0);\n"
	"	vec3 ro = eye.xyz;\n"
	"	vec3 dv = w.xyz / w.w - ro;\n"
	"	float tmax = length(dv);\n"
	"	if (w.w <= 0.0) tmax = 1e6;\n"
	"	vec3 rd = dv / max(tmax, 0.001);\n"
	"	float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
	"	int n = int(prm2.x + 0.5);\n"
	"	int steps = int(prm2.y + 0.5);\n"
	"	vec3 acc = vec3(0.0);\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		if (i >= n) break;\n"
	"		vec3 A = b0[i].xyz; float L = b0[i].w;\n"
	"		vec3 ax = b1[i].xyz; float r0 = b1[i].w; float r1 = b2[i].w;\n"
	/* the eye ray against the enclosing cylinder (radius r1, 0 <= h <= L) */
	"		vec3 oc = ro - A;\n"
	"		float ho = dot(oc, ax), hd = dot(rd, ax);\n"
	"		vec3 o2 = oc - ho * ax, d2 = rd - hd * ax;\n"
	"		float qa = dot(d2, d2), qb = 2.0 * dot(o2, d2), qc = dot(o2, o2) - r1 * r1;\n"
	"		float t0 = 0.0, t1 = tmax;\n"
	"		if (qa < 1e-6) { if (qc > 0.0) continue; }\n"
	"		else\n"
	"		{\n"
	"			float disc = qb * qb - 4.0 * qa * qc;\n"
	"			if (disc <= 0.0) continue;\n"
	"			float sq = sqrt(disc);\n"
	"			t0 = max(t0, (-qb - sq) / (2.0 * qa));\n"
	"			t1 = min(t1, (-qb + sq) / (2.0 * qa));\n"
	"		}\n"
	"		if (abs(hd) < 1e-6) { if (ho < 0.0 || ho > L) continue; }\n"
	"		else\n"
	"		{\n"
	"			float ta = -ho / hd, tb = (L - ho) / hd;\n"
	"			t0 = max(t0, min(ta, tb));\n"
	"			t1 = min(t1, max(ta, tb));\n"
	"		}\n"
	"		if (t1 <= t0) continue;\n"
	"		float iL = 1.0 / L, fx = b3[i].x, iw = 1.0 / max(b3[i].y - b3[i].x, 0.05);\n"
	"		float ds = (t1 - t0) / float(steps);\n"
	"		int ns = steps;\n"
	/* only the part of the ray that can carry light is marched, at the same spacing as the whole cylinder
	   chord before (the same sample density where the light is, fewer steps): the lit heights
	   (fall in 0..1) and the cone (radius r0..r1 plus the 0.5 floor of R) */
	"		{\n"
	"			float u0 = t0, u1 = t1;\n"
	"			float hlo = max(fx, 0.0) * L, hhi = min(fx + 1.0 / iw, 1.0) * L;\n"
	"			if (abs(hd) >= 1e-6)\n"
	"			{\n"
	"				float ta = (hlo - ho) / hd, tb = (hhi - ho) / hd;\n"
	"				u0 = max(u0, min(ta, tb));\n"
	"				u1 = min(u1, max(ta, tb));\n"
	"			}\n"
	"			float kc = (r1 - r0) * iL, m = r0 + 0.5 + kc * ho, nn = kc * hd;\n"
	"			float ca = qa - nn * nn, cb = dot(o2, d2) - m * nn, cc = dot(o2, o2) - m * m;\n"
	"			if (abs(ca) > 1e-4)\n"
	"			{\n"
	"				float disc = cb * cb - ca * cc;\n"
	"				if (ca > 0.0)\n"
	"				{\n"
	"					if (disc <= 0.0) continue;\n"
	"					float sq = sqrt(disc);\n"
	"					u0 = max(u0, (-cb - sq) / ca);\n"
	"					u1 = min(u1, (-cb + sq) / ca);\n"
	"				}\n"
	"				else if (disc > 0.0)\n"
	"				{\n"
	/* steeper than the cone: inside beyond the roots; the half on the lamp's side of the apex (the other
	   nappe lies below h = 0, outside the slab) */
	"					float sq = sqrt(disc);\n"
	"					float ra = (-cb - sq) / ca, rb = (-cb + sq) / ca;\n"
	"					if (nn > 0.0) u0 = max(u0, max(ra, rb));\n"
	"					else u1 = min(u1, min(ra, rb));\n"
	"				}\n"
	"			}\n"
	"			if (u1 <= u0) continue;\n"
	"			ns = max(int(ceil((u1 - u0) / ds)), 1);\n"
	"			ds = (u1 - u0) / float(ns);\n"
	"			t0 = u0;\n"
	"		}\n"
	/* every per-step quantity is affine in the step's ray parameter, so it is a start value plus fs times a
	   delta (fs = s, not accumulated, so there is no drift): the height on the axis, the offset from the axis,
	   the noise coordinate and the shadow map's homogeneous position (no mat4 per step) */
	"		float tq = t0 + jit * ds;\n"
	"		float h0 = ho + hd * tq, dh = hd * ds;\n"
	"		vec3 v0 = o2 + d2 * tq, dv = d2 * ds;\n"
	"		vec3 pb = ro + rd * tq, dp = rd * ds;\n"
	"		vec3 n0 = pb * 0.045 + vec3(eye.w * 0.11, eye.w * 0.07, -eye.w * 0.15), dn = dp * 0.045;\n"
	"		vec4 S0 = bvp[i] * vec4(pb, 1.0), dS = bvp[i] * vec4(dp, 0.0);\n"
	"		float sum = 0.0;\n"
	"		for (int s = 0; s < 48; s++)\n"
	"		{\n"
	"			if (s >= ns) break;\n"
	"			float fs = float(s);\n"
	"			float hn = clamp((h0 + fs * dh) * iL, 0.0, 1.0);\n"
	"			float fall = (hn - fx) * iw;\n"
	"			if (fall <= 0.0 || fall >= 1.0) continue;\n"
	"			float R = max(mix(r0, r1, hn), 0.5);\n"
	"			float d = 1.0 - smoothstep(0.45, 1.0, length(v0 + fs * dv) / R);\n"
	"			if (d <= 0.0) continue;\n"
	"			d *= smoothstep(0.0, 0.12, fall) * pow(1.0 - fall, 1.3);\n"
	"			if (prm.w > 0.0) d *= 1.0 + prm.w * (vnoise(n0 + fs * dn) * 2.0 - 1.0);\n"
	"			if (prm2.z > 0.5)\n"
	"			{\n"
	"				vec4 sp = S0 + fs * dS;\n"
	"				vec3 sc = sp.xyz / sp.w * 0.5 + 0.5;\n"
	"				d *= texture(beamshadow, vec4(sc.xy, float(i), sc.z - 0.0015));\n"
	"			}\n"
	"			sum += d / max(R, 1.0);\n"
	"		}\n"
	"		acc += b2[i].rgb * (sum * ds * 0.5);\n"
	"	}\n"
	"	outColor = vec4(acc * prm.z, 0.0);\n"
	"	outEmissive = vec4(0.0);\n"
	"}\n";

static void
BeamCvars(void)
{
	if (!r_om_beams)
	{
		r_om_beams = ri.Cvar_Get("r_om_beams", "1", CVAR_ARCHIVE);
		r_om_beams_intensity = ri.Cvar_Get("r_om_beams_intensity", "1.5", CVAR_ARCHIVE);
		r_om_beams_shadows = ri.Cvar_Get("r_om_beams_shadows", "1", CVAR_ARCHIVE);
		r_om_beams_noise = ri.Cvar_Get("r_om_beams_noise", "0.35", CVAR_ARCHIVE);
		r_om_beams_debug = ri.Cvar_Get("r_om_beams_debug", "0", 0); /* 1: also draw the painted cone, 2: only it */
		r_om_beams_motes = ri.Cvar_Get("r_om_beams_motes", "1", CVAR_ARCHIVE); /* dust motes, 0 off */
		/* how much a character's shadow takes from the lamp's pool on the ground, 0 off */
		r_om_beams_groundshadow = ri.Cvar_Get("r_om_beams_groundshadow", "0.55", CVAR_ARCHIVE);
		/* the beams marched at half size and brought up where the depth agrees (the light is smooth; the full-size
		   march of four near beams took 20 of 48 ms of a frame on an Adreno 610 in the tsr1 subway car) */
		r_om_beams_half = ri.Cvar_Get("r_om_beams_half", "1", CVAR_ARCHIVE);
	}
}

static qboolean
BeamsWanted(void)
{
	BeamCvars();
	return (r_om_beams->value != 0) && (B.nmarked > 0);
}

static void
BeamsBeginView(void)
{
	int i;

	for (i = 0; i < B.ncap; i++)
	{
		B.cap[i].nv = 0;
	}

	B.ncap = 0;
	B.numdyn = 0;
}

static int
BeamTexIndex(GLuint tex)
{
	int i;

	for (i = 0; i < B.nmarked; i++)
	{
		if (B.marked[i] == tex)
		{
			return i;
		}
	}

	return -1;
}

/* the lamp pools of the last view (per beam 16 floats: narrow end + length, axis + narrow radius,
   colour + wide radius, light start/end): a Ghoul ground shadow inside one gives way to the lamp's shadow */
int
GL3_Beam_Pools(const float **data)
{
	*data = B.pools;
	return B.npools;
}

qboolean
GL3_Beam_IsBeam(GLuint tex)
{
	return tex && (B.nmarked > 0) && (BeamTexIndex(tex) >= 0);
}

/* the texture bound now is a painted light cone: remember it and its colour (alpha-weighted mean) */
void
GL3_Beam_MarkTexture(GLuint tex)
{
	float col[3] = {1.0f, 0.92f, 0.75f}, prof[BEAM_PROF];
	int idx, r;

	if (!tex)
	{
		return;
	}

	for (r = 0; r < BEAM_PROF; r++)
	{
		prof[r] = 1.0f; /* unknown: lit along the whole length */
	}

	idx = BeamTexIndex(tex);

	if (idx < 0)
	{
		if (B.nmarked >= BEAM_MAXTEX)
		{
			return;
		}

		idx = B.nmarked++;
		B.marked[idx] = tex;
	}

	{
		GLint w = 0, h = 0;

#ifndef YQ2_GL3_GLES3
		GL3_SelectTMU(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, tex);
		gl3state.currenttexture = tex;
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
		glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
#else
		/* GLES has neither glGetTexLevelParameteriv (3.0) nor glGetTexImage: the size from the Ghoul emulator's
		   record, the texels read back through a framebuffer - without them the colour and the light profile stayed
		   at their defaults on the phone and a street lamp's beam started at the pyramid tip above the lamp */
		if (!GL3_Ghoul_TexSize(tex, &w, &h))
		{
			w = h = 0;
		}
#endif

		if ((w > 0) && (h > 0) && (w * h <= (1 << 20)))
		{
			byte *px = malloc((size_t)w * h * 4);

#ifdef YQ2_GL3_GLES3
			if (px)
			{
				GLuint fb = 0;
				GLint oldread = 0;
				qboolean ok;

				glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldread);
				glGenFramebuffers(1, &fb);
				glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
				glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
				ok = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

				if (ok)
				{
					glPixelStorei(GL_PACK_ALIGNMENT, 1);
					glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
					glPixelStorei(GL_PACK_ALIGNMENT, 4);
				}

				glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)oldread);
				glDeleteFramebuffers(1, &fb);

				if (!ok)
				{
					free(px);
					px = NULL;
				}
			}
#endif

			if (px)
			{
				double s[3] = {0, 0, 0}, ws = 0;
				int i;

#ifndef YQ2_GL3_GLES3
				glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
#endif

				for (i = 0; i < w * h; i++)
				{
					double wt = (px[i * 4 + 3] / 255.0) * ((px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2]) / 765.0);

					s[0] += px[i * 4] * wt;
					s[1] += px[i * 4 + 1] * wt;
					s[2] += px[i * 4 + 2] * wt;
					ws += wt;
				}

				if (ws > 0)
				{
					double m;

					s[0] /= ws; s[1] /= ws; s[2] /= ws;
					m = Q_max(s[0], Q_max(s[1], s[2]));

					if (m > 0)
					{
						col[0] = (float)(s[0] / m);
						col[1] = (float)(s[1] / m);
						col[2] = (float)(s[2] / m);
					}
				}

				/* brightness by row (texture t from 0 at the first row): where the painted light is */
				{
					float pmax = 0;

					for (r = 0; r < BEAM_PROF; r++)
					{
						int y0 = r * h / BEAM_PROF, y1 = Q_max((r + 1) * h / BEAM_PROF, y0 + 1), x, y;
						double acc = 0;

						for (y = y0; y < y1 && y < h; y++)
						{
							for (x = 0; x < w; x++)
							{
								const byte *q = px + ((size_t)y * w + x) * 4;

								acc += (q[3] / 255.0) * ((q[0] + q[1] + q[2]) / 765.0);
							}
						}

						prof[r] = (float)(acc / ((double)(y1 - y0) * w));
						pmax = Q_max(pmax, prof[r]);
					}

					for (r = 0; r < BEAM_PROF; r++)
					{
						prof[r] = (pmax > 0) ? prof[r] / pmax : 1.0f;
					}
				}

				free(px);
			}
		}
	}

	VectorCopy(col, B.markcol[idx]);
	memcpy(B.markprof[idx], prof, sizeof(prof));
	R_Printf(PRINT_DEVELOPER, "r_om_beams: texture %u is a light cone (colour %.2f %.2f %.2f, rows %.2f %.2f %.2f %.2f ... %.2f)\n",
		tex, col[0], col[1], col[2], prof[0], prof[4], prof[8], prof[16], prof[BEAM_PROF - 1]);
}

void
GL3_Beam_ForgetTexture(GLuint tex)
{
	int idx = BeamTexIndex(tex);

	if (idx >= 0)
	{
		B.nmarked--;
		B.marked[idx] = B.marked[B.nmarked];
		VectorCopy(B.markcol[B.nmarked], B.markcol[idx]);
		memcpy(B.markprof[idx], B.markprof[B.nmarked], sizeof(B.markprof[0]));
	}
}

/* clip-space vertices of this view -> world space into *dst (grown as needed); false when out of memory */
static qboolean
ClipToWorld(const float *clip, int numverts, int stride, float **dst, int *have, int *cap, int limit)
{
	const float *m = GL3_CSM_InvPV();
	int i;

	if (*have + numverts * 3 > *cap)
	{
		int want = *have + numverts * 3, c = *cap ? *cap : 4096;
		float *d;

		while (c < want)
		{
			c *= 2;
		}

		if (c > limit)
		{
			return false;
		}

		d = realloc(*dst, c * sizeof(float));

		if (!d)
		{
			return false;
		}

		*dst = d;
		*cap = c;
	}

	for (i = 0; i < numverts; i++, clip += stride)
	{
		float x = clip[0], y = clip[1], z = clip[2], w = clip[3];
		float ow = m[3] * x + m[7] * y + m[11] * z + m[15] * w;
		float *o = *dst + *have;

		if (fabsf(ow) < 1e-8f)
		{
			ow = 1e-8f;
		}

		o[0] = (m[0] * x + m[4] * y + m[8] * z + m[12] * w) / ow;
		o[1] = (m[1] * x + m[5] * y + m[9] * z + m[13] * w) / ow;
		o[2] = (m[2] * x + m[6] * y + m[10] * z + m[14] * w) / ow;
		*have += 3;
	}

	return true;
}

/* triangles of a painted cone (clip space): kept for the beam pass; true when they must not be drawn */
qboolean
GL3_Beam_Capture(const float *clip, const float *st, int numverts, int stride, GLuint tex)
{
	beamcap_t *c = NULL;
	vec3_t mn = {1e30f, 1e30f, 1e30f}, mx = {-1e30f, -1e30f, -1e30f};
	int i, k, have = 0;

	BeamCvars();

	if (!P.bound || !r_om_beams->value || (r_om_beams_debug->value == 2) || (numverts < 3))
	{
		return false;
	}

	if (!ClipToWorld(clip, numverts, stride, &B.tmp, &have, &B.maxtmp, 1 << 20))
	{
		return false;
	}

	for (i = 0; i < have; i += 3)
	{
		for (k = 0; k < 3; k++)
		{
			mn[k] = Q_min(mn[k], B.tmp[i + k]);
			mx[k] = Q_max(mx[k], B.tmp[i + k]);
		}
	}

	/* parts of one cone drawn in several batches join the cone they touch */
	for (i = 0; i < B.ncap; i++)
	{
		beamcap_t *o = &B.cap[i];

		if ((o->tex == tex) && (mn[0] <= o->maxs[0] + 16) && (mx[0] >= o->mins[0] - 16) && (mn[1] <= o->maxs[1] + 16) &&
			(mx[1] >= o->mins[1] - 16) && (mn[2] <= o->maxs[2] + 16) && (mx[2] >= o->mins[2] - 16))
		{
			c = o;
			break;
		}
	}

	if (!c)
	{
		if (B.ncap >= BEAM_MAXCAP)
		{
			return r_om_beams_debug->value != 1;
		}

		c = &B.cap[B.ncap++];
		c->tex = tex;
		c->nv = 0;
		VectorCopy(mn, c->mins);
		VectorCopy(mx, c->maxs);
	}

	if (c->nv + have > c->cap)
	{
		int nc = c->cap ? c->cap : 1024;
		float *d;

		while (nc < c->nv + have)
		{
			nc *= 2;
		}

		d = realloc(c->v, nc * sizeof(float));

		if (!d)
		{
			return false;
		}

		c->v = d;
		c->cap = nc;
	}

	if ((c->nv + have) / 3 > c->tcap)
	{
		int nt = c->cap / 3;
		float *d = realloc(c->t, nt * sizeof(float));

		if (!d)
		{
			return false;
		}

		c->t = d;
		c->tcap = nt;
	}

	for (i = 0; i < have / 3; i++)
	{
		c->t[c->nv / 3 + i] = st[i * stride + 1];
	}

	memcpy(c->v + c->nv, B.tmp, have * sizeof(float));
	c->nv += have;

	for (k = 0; k < 3; k++)
	{
		c->mins[k] = Q_min(c->mins[k], mn[k]);
		c->maxs[k] = Q_max(c->maxs[k], mx[k]);
	}

	return r_om_beams_debug->value != 1;
}

/* opaque Ghoul triangles of this view (clip space): the casters of the beam shadows */
void
GL3_Beam_AddCasterTris(const float *clip, int numverts, int stride)
{
	if (!P.bound || !r_om_beams || !r_om_beams->value || !r_om_beams_shadows->value || !B.nmarked || (numverts < 3))
	{
		return;
	}

	ClipToWorld(clip, numverts - numverts % 3, stride, &B.dyn, &B.numdyn, &B.maxdyn, BEAM_MAXDYN);
}

/* colour and distance of a beam whose apex, axis and length are already set */
static void
BeamColorDist(const beamcap_t *c, beam_t *b)
{
	int t = BeamTexIndex(c->tex);
	const float *col = (t >= 0) ? B.markcol[t] : vec3_origin;
	vec3_t d;
	float h;

	VectorCopy(col, b->color);
	VectorSubtract(r_newrefdef.vieworg, b->apex, d);
	h = Q_clamp(DotProduct(d, b->axis), 0.0f, b->len);
	VectorMA(b->apex, h, b->axis, d);
	VectorSubtract(r_newrefdef.vieworg, d, d);
	b->dist = VectorLength(d);
}

/* a capture that is wide at both ends and narrow in the middle is two cones
   meeting at the lamp (the spinning emergency light). One fit of that cloud is
   a cylinder and draws as a solid bar. Each cone starts at the middle. */
static int
BeamPair(const beamcap_t *c, beam_t *b, beam_t *b2, const double cen[3], const double v[3],
	double hmin, double hmax, double rlo, double rhi, double rw)
{
	const double lens[2] = {hmax, -hmin};
	const double rads[2] = {rhi, rlo};
	const double sign[2] = {1.0, -1.0};
	int nout = 0, s;

	for (s = 0; s < 2; s++)
	{
		beam_t *o = nout ? b2 : b;
		int k;

		if ((lens[s] < 8.0) || (rads[s] < 1.0))
		{
			continue;
		}

		if (!o)
		{
			break;
		}

		for (k = 0; k < 3; k++)
		{
			o->axis[k] = (float)(sign[s] * v[k]);
			o->apex[k] = (float)cen[k];
		}

		o->len = (float)lens[s];
		o->r0 = (float)Q_max(rw, 0.5);
		o->r1 = (float)rads[s];
		/* the texture fit runs the whole bar and would light the cylinder this split rejects */
		o->hs = 0.02f;
		o->he = 0.92f;
		BeamColorDist(c, o);
		nout++;
	}

	return nout;
}

/* axis, length and radii of a captured cone. 0, 1, or 2 beams (the second at b2). */
static int
FitBeam(const beamcap_t *c, beam_t *b, beam_t *b2)
{
	double cen[3] = {0, 0, 0}, cov[3][3] = {{0}}, v[3], ext[3];
	double hmin = 1e30, hmax = -1e30, rlo = 0, rhi = 0, band;
	int n = c->nv / 3, i, j, k, nlo = 0, nhi = 0, it;

	if (n < 3)
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		for (k = 0; k < 3; k++)
		{
			cen[k] += c->v[i * 3 + k];
		}
	}

	for (k = 0; k < 3; k++)
	{
		cen[k] /= n;
	}

	for (i = 0; i < n; i++)
	{
		double d[3];

		for (k = 0; k < 3; k++)
		{
			d[k] = c->v[i * 3 + k] - cen[k];
		}

		for (j = 0; j < 3; j++)
		{
			for (k = 0; k < 3; k++)
			{
				cov[j][k] += d[j] * d[k];
			}
		}
	}

	/* principal axis by power iteration, started along the longest box side */
	for (k = 0; k < 3; k++)
	{
		ext[k] = c->maxs[k] - c->mins[k];
	}

	v[0] = (ext[0] >= ext[1] && ext[0] >= ext[2]) ? 1 : 0.1;
	v[1] = (ext[1] > ext[0] && ext[1] >= ext[2]) ? 1 : 0.1;
	v[2] = (ext[2] > ext[0] && ext[2] > ext[1]) ? 1 : 0.1;

	for (it = 0; it < 32; it++)
	{
		double nv[3], l;

		for (j = 0; j < 3; j++)
		{
			nv[j] = cov[j][0] * v[0] + cov[j][1] * v[1] + cov[j][2] * v[2];
		}

		l = sqrt(nv[0] * nv[0] + nv[1] * nv[1] + nv[2] * nv[2]);

		if (l < 1e-12)
		{
			return 0;
		}

		for (j = 0; j < 3; j++)
		{
			v[j] = nv[j] / l;
		}
	}

	for (i = 0; i < n; i++)
	{
		double h = 0;

		for (k = 0; k < 3; k++)
		{
			h += (c->v[i * 3 + k] - cen[k]) * v[k];
		}

		hmin = Q_min(hmin, h);
		hmax = Q_max(hmax, h);
	}

	band = 0.2 * (hmax - hmin);

	for (i = 0; i < n; i++)
	{
		double h = 0, q[3], r;

		for (k = 0; k < 3; k++)
		{
			h += (c->v[i * 3 + k] - cen[k]) * v[k];
		}

		for (k = 0; k < 3; k++)
		{
			q[k] = c->v[i * 3 + k] - cen[k] - h * v[k];
		}

		r = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);

		if (h <= hmin + band)
		{
			rlo += r;
			nlo++;
		}

		if (h >= hmax - band)
		{
			rhi += r;
			nhi++;
		}
	}

	rlo = nlo ? rlo / nlo : 0;
	rhi = nhi ? rhi / nhi : 0;

	/* both ends wide, and the middle much narrower: two cones, not a tube and not one pyramid */
	{
		double mid = 0.5 * (hmin + hmax), span = hmax - hmin, rmax = Q_max(rlo, rhi), rw = 0;
		double wband = 0.15 * span;
		int nw = 0;

		if ((span > 8.0) && (rmax > 1.0) && (Q_min(rlo, rhi) > 0.55 * rmax))
		{
			for (i = 0; i < n; i++)
			{
				double h = 0, q[3], r;

				for (k = 0; k < 3; k++)
				{
					h += (c->v[i * 3 + k] - cen[k]) * v[k];
				}

				if (fabs(h - mid) > wband)
				{
					continue;
				}

				for (k = 0; k < 3; k++)
				{
					q[k] = c->v[i * 3 + k] - cen[k] - h * v[k];
				}

				r = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
				rw += r;
				nw++;
			}

			if (nw && (rw / nw < 0.45 * rmax))
			{
				return BeamPair(c, b, b2, cen, v, hmin, hmax, rlo, rhi, rw / nw);
			}
		}
	}

	/* the axis runs from the narrow end (at the lamp) to the wide end */
	if (rlo > rhi)
	{
		double t;

		for (k = 0; k < 3; k++)
		{
			v[k] = -v[k];
		}

		t = hmin;
		hmin = -hmax;
		hmax = -t;
		t = rlo;
		rlo = rhi;
		rhi = t;
	}

	b->len = (float)(hmax - hmin);

	if ((b->len < 8) || (rhi < 1))
	{
		return 0;
	}

	/* where along the cone the painted texture actually shows light: t(h) by least squares over the
	   vertices, then the texture's row brightness; the dark tip above the lamp is no light */
	b->hs = 0.0f;
	b->he = 1.0f;
	{
		int ti = BeamTexIndex(c->tex);
		double sh = 0, st = 0, shh = 0, sht = 0, den, slope, icpt;

		for (i = 0; i < n && c->t; i++)
		{
			double h = -hmin, t = c->t[i];

			for (k = 0; k < 3; k++)
			{
				h += (c->v[i * 3 + k] - cen[k]) * v[k];
			}

			sh += h; st += t; shh += h * h; sht += h * t;
		}

		den = n * shh - sh * sh;

		if ((ti >= 0) && c->t && (fabs(den) > 1e-9))
		{
			float best = 0, prof[65];
			int s, first = -1, last = -1;

			slope = (n * sht - sh * st) / den;
			icpt = (st - slope * sh) / n;

			for (s = 0; s <= 64; s++)
			{
				double t = icpt + slope * b->len * s / 64.0, f, x;
				int r0i, r1i;

				t -= floor(t);
				x = t * BEAM_PROF - 0.5;
				r0i = (int)floor(x);
				f = x - r0i;
				r1i = (r0i + 1 + BEAM_PROF) % BEAM_PROF;
				r0i = (r0i + BEAM_PROF) % BEAM_PROF;
				prof[s] = (float)(B.markprof[ti][r0i] * (1 - f) + B.markprof[ti][r1i] * f);
				best = Q_max(best, prof[s]);
			}

			for (s = 0; s <= 64; s++)
			{
				if (prof[s] >= 0.2f * best)
				{
					if (first < 0)
					{
						first = s;
					}

					last = s;
				}
			}

			if ((first >= 0) && (last > first))
			{
				b->hs = Q_min(first / 64.0f, 0.6f);
				b->he = Q_max(last / 64.0f, b->hs + 0.2f);
			}
		}
	}

	for (k = 0; k < 3; k++)
	{
		b->axis[k] = (float)v[k];
		b->apex[k] = (float)(cen[k] + v[k] * hmin);
	}

	b->r0 = (float)Q_max(rlo, 0.5);
	b->r1 = (float)rhi;
	BeamColorDist(c, b);
	return 1;
}

/* column-major view-projection of a beam's shadow map: from the narrow end along the axis */
static void
BeamViewProj(const beam_t *b, float *vp)
{
	/* the near plane lies where the light starts, below the lamp housing, which so casts nothing */
	float view[16], proj[16], fov, t, n = Q_max(2.0f, b->len * Q_max(b->hs, 0.1f) + 4.0f), f = b->len * 1.3f + 16.0f;
	vec3_t fw, up = {0, 0, 1}, s, u;
	int i, j;

	VectorCopy(b->axis, fw);

	if (fabsf(fw[2]) > 0.95f)
	{
		VectorSet(up, 1, 0, 0);
	}

	CrossProduct(fw, up, s);
	VectorNormalize(s);
	CrossProduct(s, fw, u);

	view[0] = s[0]; view[1] = u[0]; view[2] = -fw[0]; view[3] = 0;
	view[4] = s[1]; view[5] = u[1]; view[6] = -fw[1]; view[7] = 0;
	view[8] = s[2]; view[9] = u[2]; view[10] = -fw[2]; view[11] = 0;
	view[12] = -DotProduct(s, b->apex);
	view[13] = -DotProduct(u, b->apex);
	view[14] = DotProduct(fw, b->apex);
	view[15] = 1;

	fov = 2.0f * atanf(b->r1 / b->len) + 0.17f;
	fov = Q_min(fov, 2.9f);
	t = 1.0f / tanf(fov * 0.5f);
	memset(proj, 0, sizeof(proj));
	proj[0] = t;
	proj[5] = t;
	proj[10] = (f + n) / (n - f);
	proj[11] = -1;
	proj[14] = 2 * f * n / (n - f);

	for (i = 0; i < 4; i++)
	{
		for (j = 0; j < 4; j++)
		{
			vp[i * 4 + j] = proj[j] * view[i * 4] + proj[4 + j] * view[i * 4 + 1] + proj[8 + j] * view[i * 4 + 2] +
				proj[12 + j] * view[i * 4 + 3];
		}
	}
}

/* this view's casters without the lamp itself (triangles behind or around the narrow end) */
static int
FilterCasters(const beam_t *b)
{
	float keep = b->r0 * 1.5f + 12.0f;
	/* the face the lamp is set into (a subway train's front lies 5-20 units ahead of the cone's apex) shadowed the
	   whole beam; it showed only when the model was partly off screen and not captured as a caster */
	float front = Q_min(24.0f, Q_max(4.0f, b->len * 0.15f));
	int i, n = 0;

	if (B.maxflt < B.numdyn)
	{
		float *d = realloc(B.flt, B.numdyn * sizeof(float));

		if (!d)
		{
			return 0;
		}

		B.flt = d;
		B.maxflt = B.numdyn;
	}

	for (i = 0; i + 9 <= B.numdyn; i += 9)
	{
		int k, behind = 0, close = 0;

		for (k = 0; k < 3; k++)
		{
			const float *p = B.dyn + i + k * 3;
			vec3_t d;
			float h;

			VectorSubtract(p, b->apex, d);
			h = DotProduct(d, b->axis);
			behind += (h < front);
			close += (VectorLength(d) < keep);
		}

		if ((behind == 3) || (close == 3))
		{
			continue;
		}

		memcpy(B.flt + n, B.dyn + i, 9 * sizeof(float));
		n += 9;
	}

	return n;
}

static qboolean
BeamProgram(void)
{
	GLuint v, f, p;
	GLint ok = 0;

	if (B.tried)
	{
		return B.prog != 0;
	}

	B.tried = true;
	v = CompilePost(GL_VERTEX_SHADER, post_vs);
	f = CompilePost(GL_FRAGMENT_SHADER, beam_fs);

	if (!v || !f)
	{
		if (v) glDeleteShader(v);
		if (f) glDeleteShader(f);
		R_Printf(PRINT_ALL, "r_om_beams: shader failed, light beams stay painted\n");
		return false;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	GL3_Post_BindOutputs(p);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_beams: link failed: %s\n", log);
		glDeleteProgram(p);
		return false;
	}

	B.prog = p;
	B.u_depth = glGetUniformLocation(p, "depthtex");
	B.u_shadow = glGetUniformLocation(p, "beamshadow");
	B.u_invpv = glGetUniformLocation(p, "invpv");
	B.u_eye = glGetUniformLocation(p, "eye");
	B.u_prm = glGetUniformLocation(p, "prm");
	B.u_prm2 = glGetUniformLocation(p, "prm2");
	B.u_b0 = glGetUniformLocation(p, "b0");
	B.u_b1 = glGetUniformLocation(p, "b1");
	B.u_b2 = glGetUniformLocation(p, "b2");
	B.u_b3 = glGetUniformLocation(p, "b3");
	B.u_bvp = glGetUniformLocation(p, "bvp");
	B.u_rect = glGetUniformLocation(p, "rect");
	GL3_UseProgram(p);
	glUniform1i(B.u_depth, 7);
	glUniform1i(B.u_shadow, BEAM_UNIT);
	glUniform1i(glGetUniformLocation(p, "noisetex"), POST_NOISEUNIT);
	return true;
}

/* the part of the view the beams can touch: the boxes around their cylinders (radius of the wide end and of the
   ground pool, from the lamp to 1.3 lengths: the pool shader's reach) projected into the view, in view pixels.
   false: a box reaches behind the eye, the whole view. The passes outside it computed nothing (the rays miss
   every cylinder, the pool test fails) - only the cost of rejecting each pixel. */
static qboolean
BeamsScreenRect(const beam_t *bl, int nb, int rect[4])
{
	const float *m = &gl3state.uni3DData.transProjViewMat4.Elements[0][0];
	float x0 = 1, y0 = 1, x1 = -1, y1 = -1;
	int i, c;

	for (i = 0; i < nb; i++)
	{
		const beam_t *b = &bl[i];
		float r = Q_max(b->r1, b->r0 + (b->r1 - b->r0) * 1.3f) + 2.0f;
		vec3_t u, v, tmp = {0, 0, 1};

		if (fabsf(b->axis[2]) > 0.9f)
		{
			VectorSet(tmp, 1, 0, 0);
		}

		CrossProduct(b->axis, tmp, u);
		VectorNormalize(u);
		CrossProduct(b->axis, u, v);

		for (c = 0; c < 8; c++)
		{
			float h = (c & 1) ? b->len * 1.3f + 2.0f : -2.0f, su = (c & 2) ? r : -r, sv = (c & 4) ? r : -r;
			float p[3], cx, cy, cw;
			int k;

			for (k = 0; k < 3; k++)
			{
				p[k] = b->apex[k] + b->axis[k] * h + u[k] * su + v[k] * sv;
			}

			cx = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
			cy = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
			cw = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];

			if (cw < 1.0f)
			{
				return false;
			}

			x0 = Q_min(x0, cx / cw);
			x1 = Q_max(x1, cx / cw);
			y0 = Q_min(y0, cy / cw);
			y1 = Q_max(y1, cy / cw);
		}
	}

	x0 = Q_clamp(x0, -1.0f, 1.0f);
	x1 = Q_clamp(x1, -1.0f, 1.0f);
	y0 = Q_clamp(y0, -1.0f, 1.0f);
	y1 = Q_clamp(y1, -1.0f, 1.0f);
	rect[0] = Q_max(0, (int)floorf((x0 * 0.5f + 0.5f) * P.vw) - 2);
	rect[1] = Q_max(0, (int)floorf((y0 * 0.5f + 0.5f) * P.vh) - 2);
	rect[2] = Q_min(P.vw, (int)ceilf((x1 * 0.5f + 0.5f) * P.vw) + 2) - rect[0];
	rect[3] = Q_min(P.vh, (int)ceilf((y1 * 0.5f + 0.5f) * P.vh) + 2) - rect[1];
	return true;
}

/* the half-size beam target and the upsample (volfog_up_fs: the march writes alpha 0, so added with GL_ONE, GL_ONE
   it adds the light alone); false: march at full size */
static qboolean
BeamHalfTarget(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int w = Q_max(P.vw / 2, 1), h = Q_max(P.vh / 2, 1);

	if (!r_om_beams_half->value)
	{
		return false;
	}

	if (!B.uptried)
	{
		GLuint v = CompilePost(GL_VERTEX_SHADER, post_vs), f = CompilePost(GL_FRAGMENT_SHADER, volfog_up_fs);
		GLint ok = 0;

		B.uptried = true;

		if (v && f)
		{
			GLuint p = glCreateProgram();

			glAttachShader(p, v);
			glAttachShader(p, f);
			GL3_Post_BindOutputs(p);
			glLinkProgram(p);
			glGetProgramiv(p, GL_LINK_STATUS, &ok);

			if (ok)
			{
				B.progup = p;
				B.up_rect = glGetUniformLocation(p, "rect");
				B.up_proj = glGetUniformLocation(p, "proj");
				B.up_size = glGetUniformLocation(p, "size");
				GL3_UseProgram(p);
				glUniform1i(glGetUniformLocation(p, "fogtex"), 0);
				glUniform1i(glGetUniformLocation(p, "depthtex"), 7);
			}
			else
			{
				glDeleteProgram(p);
			}
		}

		if (v) glDeleteShader(v);
		if (f) glDeleteShader(f);
	}

	if (!B.progup)
	{
		return false;
	}

	if (B.halftex && B.hw == w && B.hh == h)
	{
		return true;
	}

	if (B.halffbo) glDeleteFramebuffers(1, &B.halffbo);
	if (B.halftex) glDeleteTextures(1, &B.halftex);
	B.halffbo = B.halftex = 0;

	B.halftex = NewTexture(OM_RT_FMT, GL_RGBA, OM_RT_TYPE, w, h, GL_NEAREST);
	glGenFramebuffers(1, &B.halffbo);
	glBindFramebuffer(GL_FRAMEBUFFER, B.halffbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, B.halftex, 0);
	glDrawBuffers(1, one);

	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glDeleteFramebuffers(1, &B.halffbo);
		glDeleteTextures(1, &B.halftex);
		B.halffbo = B.halftex = 0;
		glDeleteProgram(B.progup);
		B.progup = 0;
		return false;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	B.hw = w;
	B.hh = h;
	return true;
}

static qboolean
MoteProgram(void)
{
	GLuint v, f, p;
	GLint ok = 0;

	if (B.mtried)
	{
		return B.mprog != 0;
	}

	B.mtried = true;
	v = CompilePost(GL_VERTEX_SHADER, mote_vs);
	f = CompilePost(GL_FRAGMENT_SHADER, mote_fs);

	if (!v || !f)
	{
		if (v) glDeleteShader(v);
		if (f) glDeleteShader(f);
		R_Printf(PRINT_ALL, "r_om_beams: dust mote shader failed, beams without motes\n");
		return false;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	GL3_Post_BindOutputs(p);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_beams: dust mote link failed: %s\n", log);
		glDeleteProgram(p);
		return false;
	}

	B.mprog = p;
	B.m_pv = glGetUniformLocation(p, "pv");
	B.m_eye = glGetUniformLocation(p, "eye");
	B.m_prm = glGetUniformLocation(p, "prm");
	B.m_b0 = glGetUniformLocation(p, "b0");
	B.m_b1 = glGetUniformLocation(p, "b1");
	B.m_b2 = glGetUniformLocation(p, "b2");
	B.m_b3 = glGetUniformLocation(p, "b3");
	B.m_bvp = glGetUniformLocation(p, "bvp");
	B.m_layer = glGetUniformLocation(p, "layer");
	B.m_shadow = glGetUniformLocation(p, "beamshadow");
	GL3_UseProgram(p);
	glUniform1i(B.m_shadow, BEAM_UNIT);
	return true;
}

static qboolean
ShadeProgram(void)
{
	GLuint v, f, p;
	GLint ok = 0;

	if (B.stried)
	{
		return B.sprog != 0;
	}

	B.stried = true;
	{
		char *src = GL3_CSM_Prepend(beamshade_fs);

		if (!src)
		{
			return false;
		}

		v = CompilePost(GL_VERTEX_SHADER, post_vs);
		f = CompilePost(GL_FRAGMENT_SHADER, src);
		free(src);
	}

	if (!v || !f)
	{
		if (v) glDeleteShader(v);
		if (f) glDeleteShader(f);
		R_Printf(PRINT_ALL, "r_om_beams: ground shadow shader failed\n");
		return false;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	GL3_Post_BindOutputs(p);
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_beams: ground shadow link failed: %s\n", log);
		glDeleteProgram(p);
		return false;
	}

	B.sprog = p;
	B.s_depth = glGetUniformLocation(p, "depthtex");
	B.s_shadow = glGetUniformLocation(p, "beamshadow");
	B.s_invpv = glGetUniformLocation(p, "invpv");
	B.s_eye = glGetUniformLocation(p, "eye");
	B.s_prm = glGetUniformLocation(p, "prm");
	B.s_b0 = glGetUniformLocation(p, "b0");
	B.s_b1 = glGetUniformLocation(p, "b1");
	B.s_b2 = glGetUniformLocation(p, "b2");
	B.s_b3 = glGetUniformLocation(p, "b3");
	B.s_bvp = glGetUniformLocation(p, "bvp");
	B.s_rect = glGetUniformLocation(p, "rect");
	GL3_UseProgram(p);
	GL3_CSM_BindProgram(p);
	glUniform1i(B.s_depth, 3); /* see the volumetric fog */
	glUniform1i(B.s_shadow, BEAM_UNIT);
	return true;
}

static qboolean
BeamShadowTargets(void)
{
	GLenum st, none = GL_NONE;

	if (B.shadowfbo)
	{
		return true;
	}

	glGenTextures(1, &B.shadowtex);
	GL3_SelectTMU(GL_TEXTURE0 + BEAM_UNIT);
	glBindTexture(GL_TEXTURE_2D_ARRAY, B.shadowtex);
	/* layers 0..3: world + Ghoul casters, 4..7: the world alone (character shadows on the ground) */
	glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, BEAM_SHADOW, BEAM_SHADOW, 2 * BEAM_DRAW, 0,
		GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
	glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	GL3_SelectTMU(GL_TEXTURE0);

	B.texgen++; /* new layers: nothing cached in them */
	glGenFramebuffers(1, &B.shadowfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, B.shadowfbo);
	glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, 0);
	glDrawBuffers(1, &none);
	glReadBuffer(GL_NONE);
	st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);

	if (st != GL_FRAMEBUFFER_COMPLETE)
	{
		R_Printf(PRINT_ALL, "r_om_beams: shadow framebuffer incomplete (0x%x), beams without shadows\n", st);
		glDeleteFramebuffers(1, &B.shadowfbo);
		glDeleteTextures(1, &B.shadowtex);
		B.shadowfbo = B.shadowtex = 0;
		return false;
	}

	return true;
}

/* the BEAM_DRAW beams drawn of the nb fitted (bl sorted, *nb clamped): the nearest, a beam drawn last frame counting
   as a quarter nearer (and 32 units) so that a near tie cannot swap the slots every frame; a beam that wins a slot back
   from another fades in over 0.25 s, a lamp just come into view is there at once */
static void
BeamSelect(beam_t *bl, int *nb)
{
	static float last = -1;
	float now = r_newrefdef.time, dt = Q_clamp(now - last, 0.0f, 0.1f);
	int n = *nb, i, j;
	qboolean claimed[BEAM_HIST];

	if ((last < 0) || (now < last))
	{
		memset(beamhist, 0, sizeof(beamhist)); /* a new level or a loaded game */

		for (j = 0; j < BEAM_HIST; j++)
		{
			beamhist[j].time = -1000;
		}
	}

	last = now;

	for (j = 0; j < BEAM_HIST; j++)
	{
		if (now - beamhist[j].time > 1.0f)
		{
			beamhist[j].time = -1000; /* not seen for a second: forgotten */
			beamhist[j].drawn = false;
		}
	}

	for (i = 0; i < n; i++)
	{
		bl[i].hist = -1;
		bl[i].score = bl[i].dist;

		for (j = 0; j < BEAM_HIST; j++)
		{
			vec3_t d;

			VectorSubtract(bl[i].apex, beamhist[j].apex, d);

			if ((beamhist[j].time > -1000) && (DotProduct(d, d) < 24 * 24))
			{
				bl[i].hist = j;
				break;
			}
		}

		if ((bl[i].hist >= 0) && beamhist[bl[i].hist].drawn)
		{
			bl[i].score = bl[i].dist * 0.75f - 32;
		}
	}

	for (i = 1; i < n; i++)
	{
		for (j = i; (j > 0) && (bl[j].score < bl[j - 1].score); j--)
		{
			beam_t t = bl[j];

			bl[j] = bl[j - 1];
			bl[j - 1] = t;
		}
	}

	if (r_om_beams_debug->value >= 3)
	{
		R_Printf(PRINT_ALL, "OMBEAMN fitted %d of %d cones\n", n, B.ncap);
	}

	memset(claimed, 0, sizeof(claimed));

	for (i = 0; i < n; i++)
	{
		int h = bl[i].hist;
		qboolean drawn = i < BEAM_DRAW;

		/* two cones of one lamp share the apex, so they share one history slot */
		if ((h >= 0) && claimed[h])
		{
			if (drawn)
			{
				beamhist[h].drawn = true;
			}

			bl[i].fade = beamhist[h].fade;
			continue;
		}

		if (h < 0)
		{
			/* a free entry (or the oldest one) */
			for (j = 0, h = 0; j < BEAM_HIST; j++)
			{
				if (beamhist[j].time < beamhist[h].time)
				{
					h = j;
				}
			}

			beamhist[h].fade = 1.0f; /* new in view: at once */
		}
		else if (drawn && !beamhist[h].drawn)
		{
			beamhist[h].fade = 0.0f; /* the slot won back from another lamp */
		}

		if (drawn)
		{
			beamhist[h].fade = Q_min(1.0f, beamhist[h].fade + dt * 4.0f);
		}

		VectorCopy(bl[i].apex, beamhist[h].apex);
		beamhist[h].time = now;
		beamhist[h].drawn = drawn;
		bl[i].fade = beamhist[h].fade;
		claimed[h] = true;
	}

	*nb = Q_min(n, BEAM_DRAW);
}

#ifndef YQ2_GL3_GLES3
/* The shutter lights are BSP fixtures, not Ghoul cones. Use the same
   depth-tested mote shader, seeded by the fixture, not its draw order. */
static void
LocalAirDust(void)
{
	BeamCvars();
	if (r_om_beams_motes->value <= 0)
		return;
	for (int i = 0; i < V.airCount; ++i)
	{
		const float *b = V.vr + 32 * (V.airFirst+i);
		qboolean diffuse = b[7] == -7;
		if ((b[7] != -2 && b[7] != -5 && !diffuse) || !MoteProgram())
			continue;
		float y = (b[1] + b[5]) * 0.5f;
		float pxu = P.vh / (2.0f * tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f));
		GL3_UseProgram(B.mprog);
		glUniformMatrix4fv(B.m_pv, 1, GL_FALSE, &gl3state.uni3DData.transProjViewMat4.Elements[0][0]);
		glUniform4f(B.m_eye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2], r_newrefdef.time);
		glUniform4f(B.m_prm, 1.6f * b[11], pxu, 0, 0);
		if (b[7] == -5 || diffuse)
		{
			float radius = (b[4]-b[0])*0.5f;
			vec3_t axis = {(b[0]+b[4])*0.5f-b[12], y-b[13], b[2]-b[6]};
			float len = VectorNormalize(axis);
			glUniform4f(B.m_b0, b[12], b[13], b[6], len);
			glUniform4f(B.m_b1, axis[0], axis[1], axis[2], diffuse ? 5 : radius*.16f);
			glUniform4f(B.m_b2, b[8], b[9], b[10], radius*(diffuse ? .68f : .9f));
		}
		else
		{
			glUniform4f(B.m_b0, b[4]-10, y, b[6], 190);
			glUniform4f(B.m_b1, -0.243f, 0, -0.970f, 8);
			glUniform4f(B.m_b2, b[8], b[9], b[10], 57);
		}
		glUniform4f(B.m_b3, 0, 1, diffuse ? b[14] : 0, diffuse ? b[15] : 0);
		glUniform1f(B.m_layer, y / 256.0f);
		glEnable(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		glEnable(GL_PROGRAM_POINT_SIZE);
		GL3_BindVAO(P.vao);
		float fraction = b[7] == -2 ? 1.0f : b[16];
		glDrawArrays(GL_POINTS, 0, (int)(BEAM_MOTES * Q_min(4.0f, r_om_beams_motes->value) * fraction));
		glDisable(GL_PROGRAM_POINT_SIZE);
		VolFogEnd();
	}
}
#endif

/* before the end of the view: the volumetric beams of the cones captured this view */
void
GL3_Post_Beams(void)
{
	beam_t bl[BEAM_MAXCAP * 2];
	float b0[BEAM_DRAW * 4], b1[BEAM_DRAW * 4], b2[BEAM_DRAW * 4], b3[BEAM_DRAW * 4], vps[BEAM_DRAW * 16];
	int nb = 0, i, j;
	qboolean shadows = false, half;
	int sr[4];
	float fw, fh, gshadow;

	B.npools = 0;

#ifndef YQ2_GL3_GLES3
	if (P.bound && V.airCount && V.prog)
		LocalAirDust();
#endif
	if (!P.bound || !B.ncap)
	{
		return;
	}

	BeamCvars();

	for (i = 0; i < B.ncap; i++)
	{
		int room = (int)(sizeof(bl) / sizeof(bl[0])) - nb;
		int nfit;

		if (room <= 0)
		{
			break;
		}

		nfit = FitBeam(&B.cap[i], &bl[nb], (room >= 2) ? &bl[nb + 1] : NULL);

		if (nfit > 0)
		{
			nb += nfit;
		}
	}

	if (!nb || !r_om_beams->value || !BeamProgram())
	{
		return;
	}

	BeamSelect(bl, &nb);

	if (r_om_beams_debug->value >= 4)
	{
		/* the raw cone vertices relative to the fitted narrow end: h along the axis, r off it */
		for (i = 0; i < B.ncap; i++)
		{
			for (j = 0; j + 2 < B.cap[i].nv; j += 3)
			{
				const float *p = B.cap[i].v + j;
				vec3_t d, q;
				float h;

				VectorSubtract(p, bl[0].apex, d);
				h = DotProduct(d, bl[0].axis);
				VectorMA(d, -h, bl[0].axis, q);
				R_Printf(PRINT_ALL, "OMBEAMV %d: %.1f %.1f %.1f  h %.1f r %.1f t %.3f\n", i, p[0], p[1], p[2], h,
					VectorLength(q), B.cap[i].t ? B.cap[i].t[j / 3] : -1.0f);
			}
		}
	}

	if (r_om_beams_debug->value >= 3)
	{
		for (i = 0; i < nb; i++)
		{
			R_Printf(PRINT_ALL, "OMBEAM %d/%d: lamp %.0f %.0f %.0f axis %.2f %.2f %.2f len %.0f r %.1f..%.1f light %.2f..%.2f dist %.0f (%d verts, %d casters)\n",
				i, nb, bl[i].apex[0], bl[i].apex[1], bl[i].apex[2], bl[i].axis[0], bl[i].axis[1], bl[i].axis[2],
				bl[i].len, bl[i].r0, bl[i].r1, bl[i].hs, bl[i].he, bl[i].dist, B.cap[i].nv / 3, B.numdyn / 9);
		}
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();

	/* the full depth of the view (models and effects included) for the march - unless SSAO / SSR copied the
	   finished view already (nothing between them writes depth) */
	if (!P.depthfinal)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		P.depthfinal = true;
	}

	P.depthcopied = true;

	for (i = 0; i < nb; i++)
	{
		float *p0 = &b0[i * 4], *p1 = &b1[i * 4], *p2 = &b2[i * 4];

		BeamViewProj(&bl[i], vps + i * 16);
		VectorCopy(bl[i].apex, p0);
		p0[3] = bl[i].len;
		VectorCopy(bl[i].axis, p1);
		p1[3] = bl[i].r0;
		VectorScale(bl[i].color, bl[i].fade, p2);
		p2[3] = bl[i].r1;
		b3[i * 4] = bl[i].hs;
		b3[i * 4 + 1] = bl[i].he;
		b3[i * 4 + 2] = b3[i * 4 + 3] = 0;

		/* kept for the next view's Ghoul ground shadows */
		memcpy(B.pools + i * 16, p0, 4 * sizeof(float));
		memcpy(B.pools + i * 16 + 4, p1, 4 * sizeof(float));
		memcpy(B.pools + i * 16 + 8, p2, 4 * sizeof(float));
		memcpy(B.pools + i * 16 + 12, b3 + i * 4, 4 * sizeof(float));
	}

	/* the characters' shadows in the pools: replaced by r_om_lshadow (the lamps' real shadows) when that is on */
	gshadow = GL3_LShadow_On() ? 0.0f : Q_clamp(r_om_beams_groundshadow->value, 0.0f, 1.0f);
	B.npools = (gshadow > 0) ? nb : 0;

	/* shadow maps: static world + this view's Ghoul casters, seen from each beam's lamp. The array exists
	   even without shadows: the shader's shadow sampler must always have a depth texture behind it. */
	if (!BeamShadowTargets())
	{
		return;
	}

	if (r_om_beams_shadows->value)
	{
		GLint oldfunc;
		GLfloat oldrange[2];
		GLboolean wasblend = glIsEnabled(GL_BLEND), wascull = glIsEnabled(GL_CULL_FACE);
		GLboolean wasoffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);

		glGetIntegerv(GL_DEPTH_FUNC, &oldfunc);
		glGetFloatv(GL_DEPTH_RANGE, oldrange);
		glBindFramebuffer(GL_FRAMEBUFFER, B.shadowfbo);
		glViewport(0, 0, BEAM_SHADOW, BEAM_SHADOW);
		glDisable(GL_BLEND);
		glDisable(GL_CULL_FACE);
		glEnable(GL_DEPTH_TEST);
		glDepthFunc(GL_LESS);
		glDepthRange(0, 1);
		glDepthMask(GL_TRUE);
		glEnable(GL_POLYGON_OFFSET_FILL);
		glPolygonOffset(1.5f, 2.0f);
		shadows = true;

		for (i = 0; i < nb; i++)
		{
			static const float one = 1.0f;
			int mode = (int)r_om_beams_shadows->value; /* 1 all, 2 world only, 3 models only (tests) */
			int nf = (mode == 2) ? 0 : FilterCasters(&bl[i]);

			if (mode != 3)
			{
				/* the world alone (layer BEAM_DRAW + i) is drawn only when the lamp's projection, the static build
				   or the texture changed - lamps stand still; then it is copied into layer i and only the
				   characters are drawn over it (before: the whole static world twice per beam every frame) */
				int gen = GL3_CSM_StaticGen() * 64 + (B.texgen & 63);

				if ((B.worldgen[i] != gen) || memcmp(B.worldvp[i], vps + i * 16, sizeof(B.worldvp[i])))
				{
					glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, BEAM_DRAW + i);
					glClearBufferfv(GL_DEPTH, 0, &one);

					if (GL3_CSM_DrawDepth(vps + i * 16, NULL, 0, true))
					{
						memcpy(B.worldvp[i], vps + i * 16, sizeof(B.worldvp[i]));
						B.worldgen[i] = gen;
					}
					else
					{
						B.worldgen[i] = 0;
						shadows = false;
					}
				}

#ifdef YQ2_GL3_GLES3
				/* GLES (Adreno 610): the depth blit of the cached layer did not arrive - with shadows of the world
				   (r_om_beams_shadows 1 or 2) only the beam in slot 0 was lit, the others were shadowed by stale
				   layers and a lamp blinked whenever the slots changed (tsr1 intro street lamp; characters only,
				   drawn straight into the layer, was fine). The world is drawn into layer i itself; the cached
				   world-only layer stays for the characters' shadows in the pools. */
				glBindFramebuffer(GL_FRAMEBUFFER, B.shadowfbo);
				glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, i);
				glClearBufferfv(GL_DEPTH, 0, &one);

				if (!GL3_CSM_DrawDepth(vps + i * 16, NULL, 0, true))
				{
					shadows = false;
				}
#else
				if (!B.readfbo)
				{
					glGenFramebuffers(1, &B.readfbo);
				}

				glBindFramebuffer(GL_READ_FRAMEBUFFER, B.readfbo);
				glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, BEAM_DRAW + i);
				glReadBuffer(GL_NONE);
				glBindFramebuffer(GL_DRAW_FRAMEBUFFER, B.shadowfbo);
				glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, i);
				glBlitFramebuffer(0, 0, BEAM_SHADOW, BEAM_SHADOW, 0, 0, BEAM_SHADOW, BEAM_SHADOW, GL_DEPTH_BUFFER_BIT,
					GL_NEAREST);
				glBindFramebuffer(GL_FRAMEBUFFER, B.shadowfbo);
#endif

				if ((nf >= 9) && !GL3_CSM_DrawDepth(vps + i * 16, B.flt, nf, false))
				{
					shadows = false;
				}
			}
			else
			{
				glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, B.shadowtex, 0, i);
				glClearBufferfv(GL_DEPTH, 0, &one);

				if (!GL3_CSM_DrawDepth(vps + i * 16, B.flt, nf, false))
				{
					shadows = false;
				}
			}
		}

		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glViewport(P.vx, P.vy, P.vw, P.vh);
		glDepthFunc(oldfunc);
		glDepthRange(oldrange[0], oldrange[1]);
		glPolygonOffset(0, 0);

		if (!wasoffset) glDisable(GL_POLYGON_OFFSET_FILL);
		if (wasblend) glEnable(GL_BLEND);
		if (wascull) glEnable(GL_CULL_FACE);
	}

	fw = (float)P.w;
	fh = (float)P.h;

	PostNoiseBind();
	GL3_UseProgram(B.prog);
	glUniform4f(B.u_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniformMatrix4fv(B.u_invpv, 1, GL_FALSE, GL3_CSM_InvPV());
	glUniform4f(B.u_eye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2], r_newrefdef.time);
	glUniform4f(B.u_prm, gl3depthmin, gl3depthmax, Q_clamp(r_om_beams_intensity->value, 0.0f, 4.0f),
		Q_clamp(r_om_beams_noise->value, 0.0f, 0.9f));
	glUniform4f(B.u_prm2, (float)nb, 24.0f, shadows ? 1.0f : 0.0f, 0.0f);
	glUniform4fv(B.u_b0, nb, b0);
	glUniform4fv(B.u_b1, nb, b1);
	glUniform4fv(B.u_b2, nb, b2);
	glUniform4fv(B.u_b3, nb, b3);
	glUniformMatrix4fv(B.u_bvp, nb, GL_FALSE, vps);

	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);

	if (B.shadowtex)
	{
		GL3_SelectTMU(GL_TEXTURE0 + BEAM_UNIT);
		glBindTexture(GL_TEXTURE_2D_ARRAY, B.shadowtex);
	}

	GL3_SelectTMU(GL_TEXTURE0);

	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);

	/* every pass below only where the beams can reach */
	if (!BeamsScreenRect(bl, nb, sr))
	{
		sr[0] = sr[1] = 0;
		sr[2] = P.vw;
		sr[3] = P.vh;
	}

	if (r_om_beams_debug->value >= 3)
	{
		R_Printf(PRINT_ALL, "OMBEAMR %d %d %d %d of %d %d\n", sr[0], sr[1], sr[2], sr[3], P.vw, P.vh);
	}

	if ((sr[2] <= 0) || (sr[3] <= 0))
	{
		glEnable(GL_DEPTH_TEST);
		glDepthMask(GL_TRUE);
		return;
	}

	glEnable(GL_SCISSOR_TEST);

	/* the march at half size first: the scene framebuffer is left once, before the pool shadows and the light
	   are drawn into it */
	half = BeamHalfTarget();

	if (half)
	{
		int hx = Q_max(sr[0] / 2 - 2, 0), hy = Q_max(sr[1] / 2 - 2, 0);

		glDisable(GL_BLEND);
		glBindFramebuffer(GL_FRAMEBUFFER, B.halffbo);
		PostDiscard(GL_COLOR_ATTACHMENT0); /* the march writes every texel the upsample reads */
		glViewport(0, 0, B.hw, B.hh);
		/* the upsample's taps reach one texel out of the rect */
		glScissor(hx, hy, Q_min(B.hw - hx, sr[2] / 2 + 5), Q_min(B.hh - hy, sr[3] / 2 + 5));
		DrawQuad();
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glViewport(P.vx, P.vy, P.vw, P.vh);
	}

	glScissor(P.vx + sr[0], P.vy + sr[1], sr[2], sr[3]);
	glEnable(GL_BLEND);

	/* the characters' shadows in the lamps' pools first (multiplied), then the light of the beams */
	if (shadows && (gshadow > 0) && ShadeProgram())
	{
		GL3_UseProgram(B.sprog);
		BindTex(GL_TEXTURE3, P.texdepthcopy);
		glUniform4f(B.s_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniformMatrix4fv(B.s_invpv, 1, GL_FALSE, GL3_CSM_InvPV());
		glUniform4f(B.s_prm, gl3depthmin, gl3depthmax, gshadow, (float)nb);
		glUniform4fv(B.s_b0, nb, b0);
		glUniform4fv(B.s_b1, nb, b1);
		glUniform4fv(B.s_b2, nb, b2);
		glUniform4fv(B.s_b3, nb, b3);
		glUniformMatrix4fv(B.s_bvp, nb, GL_FALSE, vps);
		glUniform4f(B.s_eye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2], 0.0f);
		glBlendFunc(GL_ZERO, GL_SRC_COLOR);
		DrawQuad();
		/* (the second pass that lit the sun's character shadow inside the pools, dst * (1 + src), is gone: the
		   world shaders take away only the sun's part of the light now and the pass added 0 at every pixel) */

		GL3_UseProgram(B.prog);
	}

	glBlendFunc(GL_ONE, GL_ONE);

	if (half)
	{
		GL3_UseProgram(B.progup);
		glUniform4f(B.up_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(B.up_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin,
			gl3depthmax);
		glUniform4f(B.up_size, (float)B.hw, (float)B.hh, 1.0f / B.hw, 1.0f / B.hh);
		BindTex(GL_TEXTURE0, B.halftex);
	}

	DrawQuad();
	glDisable(GL_SCISSOR_TEST);

	/* dust motes in the beams, depth-tested against the scene (the view's depth function and range stay) */
	if ((r_om_beams_motes->value > 0) && MoteProgram())
	{
		int count = (int)(BEAM_MOTES * Q_min(r_om_beams_motes->value, 4.0f));
		float pxu = P.vh / (2.0f * tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f));

		GL3_UseProgram(B.mprog);
		glUniformMatrix4fv(B.m_pv, 1, GL_FALSE, &gl3state.uni3DData.transProjViewMat4.Elements[0][0]);
		glUniform4f(B.m_eye, r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2], r_newrefdef.time);
		glUniform4f(B.m_prm, 0.5f * Q_clamp(r_om_beams_intensity->value, 0.0f, 4.0f), pxu, shadows ? 1.0f : 0.0f, 0.0f);
		glEnable(GL_DEPTH_TEST);
#ifndef YQ2_GL3_GLES3
		glEnable(GL_PROGRAM_POINT_SIZE);
#endif
		GL3_BindVAO(P.vao);

		for (i = 0; i < nb; i++)
		{
			glUniform4fv(B.m_b0, 1, b0 + i * 4);
			glUniform4fv(B.m_b1, 1, b1 + i * 4);
			glUniform4fv(B.m_b2, 1, b2 + i * 4);
			glUniform4fv(B.m_b3, 1, b3 + i * 4);
			glUniformMatrix4fv(B.m_bvp, 1, GL_FALSE, vps + i * 16);
			glUniform1f(B.m_layer, (float)i);
			glDrawArrays(GL_POINTS, 0, count);
		}

#ifndef YQ2_GL3_GLES3
		glDisable(GL_PROGRAM_POINT_SIZE);
#endif
		glDisable(GL_DEPTH_TEST);
	}

	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
}

static void
BeamShutdown(void)
{
	int i;

	if (B.prog)
	{
		if (gl3state.currentShaderProgram == B.prog)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(B.prog);
	}

	if (B.mprog)
	{
		if (gl3state.currentShaderProgram == B.mprog)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(B.mprog);
	}

	if (B.sprog)
	{
		if (gl3state.currentShaderProgram == B.sprog)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(B.sprog);
	}

	if (B.progup)
	{
		if (gl3state.currentShaderProgram == B.progup)
		{
			gl3state.currentShaderProgram = 0;
		}

		glDeleteProgram(B.progup);
	}

	if (B.halffbo) glDeleteFramebuffers(1, &B.halffbo);
	if (B.halftex) glDeleteTextures(1, &B.halftex);
	if (B.shadowfbo) glDeleteFramebuffers(1, &B.shadowfbo);
	if (B.readfbo) glDeleteFramebuffers(1, &B.readfbo);
	if (B.shadowtex) glDeleteTextures(1, &B.shadowtex);

	for (i = 0; i < BEAM_MAXCAP; i++)
	{
		free(B.cap[i].v);
		free(B.cap[i].t);
	}

	free(B.dyn);
	free(B.flt);
	free(B.tmp);
	memset(&B, 0, sizeof(B));
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_ssao: ambient occlusion of the view (GTAO). After the
 * whole view is drawn (before the light beams and the composite), the
 * final depth is copied and, at half resolution, each pixel's view-space
 * position and normal are rebuilt from it. Four screen directions (rotated
 * per pixel) are marched six steps each way within r_om_ssao_radius world
 * units; the highest horizon on both sides of each slice gives the
 * cosine-weighted visible arc around the normal (ground-truth AO, Jimenez
 * et al. 2016 / XeGTAO). Two depth-aware blur passes remove the noise and
 * a depth-aware upsample multiplies the scene by the result. The view
 * weapon (marked in the stencil while it is drawn), the sky, far pixels and
 * light sources (the emissive target) are left alone. r_om_ssao is the
 * strength (exponent of the visibility, 0 = off), r_om_ssao_debug 1 shows
 * the occlusion alone. Not in GLES3 builds (needs a float render target).
 * ------------------------------------------------------------------ */

static cvar_t *r_om_ssao, *r_om_ssao_radius, *r_om_ssao_debug, *r_om_ssao_full, *r_om_ssao_quality;
static cvar_t *r_om_ssao_temporal, *r_om_ssao_bounce;
static cvar_t *r_om_ssao_skip_sky;

static struct
{
	qboolean failed;
	int w, h, vw, vh;
	GLuint colortex;  /* scene texture the apply framebuffer was made for */
	GLuint aotex[2], aofbo[2], applyfbo, lintex, linfbo;
	GLuint histtex[2], histfbo[2], coltex, colfbo;  /* temporal history (ping-pong), scene colour copy */
	int histcur;
	qboolean havehist;
	hmm_mat4 prevpv;   /* projection * view of the last frame */
	float frame;
	GLuint proglin, progao, progblur, progapply, progtemp;
	GLint ln_depth, ln_rect, ln_proj;
	GLint ao_lin, ao_rect, ao_proj2, ao_params, ao_quality, ao_frame;
	GLint tm_cur, tm_hist, tm_rect, tm_reproj, tm_proj2, tm_keep;
	GLint ap_col, ap_bounce;
	GLint bl_tex, bl_rect, bl_step;
	GLint ap_ao, ap_depth, ap_emis, ap_rect, ap_proj, ap_size, ap_params;
	GLuint gisource, giprog, gitex[3], gifbo[3], gistencil;
	qboolean gifailed, givalid, gifog;
	int giframe;
	float gitime;
} S;

static const char *ssao_common =
	"uniform sampler2D depthtex;\n"
	"uniform vec4 proj;\n"     /* projection C, D; depth range min, max */
	"float Dist(vec2 t)\n"
	"{\n"
	"	float z = texture(depthtex, t).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n";

/* the SoF fog overlay alpha (gl3_fog.c GL3_Fog_ViewFog) of the eye's region at a view pixel: passes that run
   after the overlay (SSAO, SSR) fade by it, so they do not draw over the fog. omVF0 start, range, max alpha,
   height falloff; omVF1 maxs z, size z, dim, on; omVF2 eye, 1 / P00; omVF3 forward, 1 / P11; omVF4 / omVF5
   right, up. z = view depth of the pixel, v = its position in the view (0..1) */
static const char *om_viewfog_glsl =
	"uniform vec4 omVF0;\n"
	"uniform vec4 omVF1;\n"
	"uniform vec4 omVF2;\n"
	"uniform vec4 omVF3;\n"
	"uniform vec3 omVF4;\n"
	"uniform vec3 omVF5;\n"
	"float omViewFog(vec2 v, float z)\n"
	"{\n"
	"	if (omVF1.w < 0.5) return 0.0;\n"
	"	vec2 n = v * 2.0 - 1.0;\n"
	"	vec3 d = omVF3.xyz * z + omVF4 * (n.x * z * omVF2.w) + omVF5 * (n.y * z * omVF3.w);\n"
	"	float a = min(max((dot(d, d) - omVF0.x) / omVF0.y, 0.0) / 255.0, omVF0.z);\n"
	"	if (omVF0.w > 0.5 && omVF1.y > 0.0)\n"
	"	{\n"
	"		float h = (omVF1.x - (omVF2.z + d.z)) / omVF1.y;\n"
	"		a *= h * h;\n"
	"	}\n"
	"	return clamp(a * mix(omVF1.z, 1.0, a), 0.0, 1.0);\n"
	"}\n";

/* the uniform locations of om_viewfog_glsl, cached per program (ViewFogForget when a program is deleted) */
static struct
{
	GLuint prog;
	GLint loc[6];
} viewfogloc[4];

static void
ViewFogForget(GLuint prog)
{
	int i;

	for (i = 0; i < 4; i++)
	{
		if (viewfogloc[i].prog == prog)
		{
			viewfogloc[i].prog = 0;
		}
	}
}

static void
ViewFogUniforms(GLuint prog)
{
	static const char *const names[6] = {"omVF0", "omVF1", "omVF2", "omVF3", "omVF4", "omVF5"};
	float f[7];
	vec3_t fwd, right, up;
	GLint *loc = NULL;
	int i, k;

	for (i = 0; (i < 4) && !loc; i++)
	{
		if (viewfogloc[i].prog == prog)
		{
			loc = viewfogloc[i].loc;
		}
	}

	for (i = 0; (i < 4) && !loc; i++)
	{
		if (!viewfogloc[i].prog)
		{
			viewfogloc[i].prog = prog;

			for (k = 0; k < 6; k++)
			{
				viewfogloc[i].loc[k] = glGetUniformLocation(prog, names[k]);
			}

			loc = viewfogloc[i].loc;
		}
	}

	if (!loc)
	{
		return;
	}

	if (!GL3_Fog_ViewFog(f))
	{
		glUniform4f(loc[1], 0, 0, 0, 0);
		return;
	}

	AngleVectors(r_newrefdef.viewangles, fwd, right, up);
	glUniform4f(loc[0], f[0], f[1], f[2], f[3]);
	glUniform4f(loc[1], f[4], f[5], f[6], 1);
	glUniform4f(loc[2], r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2],
		1.0f / gl3state.projMat3D.Elements[0][0]);
	glUniform4f(loc[3], fwd[0], fwd[1], fwd[2], 1.0f / gl3state.projMat3D.Elements[1][1]);
	glUniform3f(loc[4], right[0], right[1], right[2]);
	glUniform3f(loc[5], up[0], up[1], up[2]);
}

/* view distance at the occlusion resolution (one full-resolution sample per texel) */
static const char *ssao_lin_fs =
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	outColor = vec4(Dist(uv), 0.0, 0.0, 1.0);\n"
	"}\n";

static const char *ssao_ao_fs =
	"uniform sampler2D lintex;\n"
	"uniform vec4 proj2;\n"    /* 1/P00, 1/P11, texel of lintex */
	"uniform vec4 params;\n"   /* radius (units), texels per unit at distance 1, fade distance, max radius (texels) */
	"uniform ivec2 quality;\n" /* directions, steps each way */
	"uniform float frame;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"const float PI = 3.14159265;\n"
	"vec3 Pos(vec2 t)\n"
	"{\n"
	"	vec2 v = t * 2.0 - 1.0;\n"
	"	float d = texture(lintex, t).r;\n"
	"	return vec3(v.x * d * proj2.x, v.y * d * proj2.y, -d);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	vec2 px = proj2.zw;\n"
	"	vec2 uv = vuv;\n"
	"	vec2 lo = px * 0.5, hi = vec2(1.0) - px * 0.5;\n"
	"	vec3 P = Pos(uv);\n"
	"	float d = -P.z;\n"
	"	if (d > params.z || d <= 0.0)\n"
	"	{\n"
	"		outColor = vec4(1.0, d, 0.0, 1.0);\n"
	"		return;\n"
	"	}\n"
	/* normal from the neighbours with the smaller depth step (no smearing across edges) */
	"	vec3 Pr = Pos(uv + vec2(px.x, 0.0)), Pl = Pos(uv - vec2(px.x, 0.0));\n"
	"	vec3 Pu = Pos(uv + vec2(0.0, px.y)), Pd = Pos(uv - vec2(0.0, px.y));\n"
	"	vec3 dx = abs(Pr.z - P.z) < abs(P.z - Pl.z) ? Pr - P : P - Pl;\n"
	"	vec3 dy = abs(Pu.z - P.z) < abs(P.z - Pd.z) ? Pu - P : P - Pd;\n"
	"	vec3 N = normalize(cross(dx, dy));\n"
	"	vec3 V = normalize(-P);\n"
	"	if (dot(N, V) < 0.0) N = -N;\n"
	/* off the surface a little: depth steps of flat faces seen at a grazing angle are no occluders */
	"	P += N * (d * 0.004 + 0.25);\n"
	"	float rpx = min(params.x * params.y / d, params.w);\n"
	"	if (rpx < 2.0)\n"
	"	{\n"
	"		outColor = vec4(1.0, d, 0.0, 1.0);\n"
	"		return;\n"
	"	}\n"
	/* per-pixel rotation and step jitter (interleaved gradient noise) */
	/* the pattern moves every frame: the temporal pass averages the rotations */
	"	float n1 = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + frame * 0.618034);\n"
	"	float n2 = fract(n1 * 7.13 + 0.371);\n"
	"	float vis = 0.0;\n"
	"	int DIRS = quality.x;\n"
	"	int STEPS = quality.y;\n"
	"	for (int i = 0; i < DIRS; i++)\n"
	"	{\n"
	"		float phi = (float(i) + n1) * PI / float(DIRS);\n"
	"		vec2 dir = vec2(cos(phi), sin(phi));\n"
	"		vec3 dv = vec3(dir, 0.0);\n"
	"		vec3 ortho = dv - dot(dv, V) * V;\n"
	"		vec3 axis = normalize(cross(ortho, V));\n"
	"		vec3 pn = N - axis * dot(N, axis);\n"
	"		float pl = length(pn);\n"
	"		float cn = clamp(dot(pn, V) / max(pl, 1e-4), 0.0, 1.0);\n"
	"		float n = sign(dot(ortho, pn)) * acos(cn);\n"
	"		float low0 = cos(n + PI * 0.5), low1 = cos(n - PI * 0.5);\n"
	"		float hc0 = low0, hc1 = low1;\n"
	"		for (int s = 0; s < STEPS; s++)\n"
	"		{\n"
	"			float t = (float(s) + n2) / float(STEPS);\n"
	"			vec2 o = dir * (t * t * rpx + 1.0) * px;\n"
	"			vec2 ta = uv + o, tb = uv - o;\n"
	"			vec3 a = Pos(clamp(ta, lo, hi)) - P;\n"
	"			vec3 b = Pos(clamp(tb, lo, hi)) - P;\n"
	"			float la = length(a), lb = length(b);\n"
	/* full strength only up close, then the square of the remaining radius. The old curve stayed at 1 out to
	   about 40% of the radius, so a jamb 20 units away painted a shadow across the gate plate */
	"			float wa = clamp(1.0 - la / params.x, 0.0, 1.0);\n"
	"			float wb = clamp(1.0 - lb / params.x, 0.0, 1.0);\n"
	"			wa *= wa;\n"
	"			wb *= wb;\n"
	"			hc0 = max(hc0, mix(low0, dot(a, V) / max(la, 1e-4), wa));\n"
	"			hc1 = max(hc1, mix(low1, dot(b, V) / max(lb, 1e-4), wb));\n"
	"		}\n"
	"		float h0 = -acos(clamp(hc1, -1.0, 1.0)), h1 = acos(clamp(hc0, -1.0, 1.0));\n"
	"		h0 = n + clamp(h0 - n, -PI * 0.5, PI * 0.5);\n"
	"		h1 = n + clamp(h1 - n, -PI * 0.5, PI * 0.5);\n"
	"		float sn = sin(n);\n"
	"		vis += pl * ((cn + 2.0 * h0 * sn - cos(2.0 * h0 - n)) + (cn + 2.0 * h1 * sn - cos(2.0 * h1 - n))) * 0.25;\n"
	"	}\n"
	"	vis = clamp(vis / float(DIRS), 0.0, 1.0);\n"
	"	outColor = vec4(vis, d, 0.0, 1.0);\n"
	"}\n";

static const char *ssao_blur_fs =
	"uniform sampler2D tex;\n"
	"uniform vec2 step;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec2 c = texture(tex, vuv).rg;\n"
	"	float sum = c.r, ws = 1.0;\n"
	"	for (int i = -4; i <= 4; i++)\n"
	"	{\n"
	"		if (i == 0) continue;\n"
	"		vec2 s = texture(tex, vuv + step * float(i)).rg;\n"
	"		float w = exp(-float(i * i) / 12.0) * exp(-abs(s.g - c.g) * 80.0 / max(c.g, 1.0));\n"
	"		sum += s.r * w;\n"
	"		ws += w;\n"
	"	}\n"
	"	outColor = vec4(sum / ws, c.g, 0.0, 1.0);\n"
	"}\n";

static const char *ssgi_source_fs =
	OM_REGIONFOG_GLSL
	"uniform bool removeFog;\n"
	"uniform mat3 rays;\n"
	"uniform sampler2D col;\n"
	"uniform sampler2D lintex;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float d = texture(lintex, vuv).r;\n"
	"	vec3 c = texture(col, vuv).rgb;\n"
	/* RegionFog has already composited surface * transmission + fog.rgb.
	   Bounce only the visible surface term, never the air between it and the eye. */
	"	if (removeFog) {\n"
	"		vec3 eye = texelFetch(omRFTab, ivec2(1, 0), 0).xyz;\n"
	"		vec4 fog = omRegionFog(eye + (rays * vec3(vuv * 2.0 - 1.0, 1.0)) * d);\n"
	"		if (fog.a >= 0.002) c = max(c - fog.rgb, vec3(0.0));\n"
	"	}\n"
	"	outColor = vec4(c, d);\n"
	"}\n";

/* One diffuse bounce, sampled before AO or GI is applied. Check the segment in
   screen space: a nearer surface blocks the ray; a gap at the sender is a
   silhouette, not a patch facing the receiver. History stores view depth. */
static const char *ssgi_fs =
	"uniform sampler2D scene, hist;\n"
	"uniform sampler2D col;\n"
	"uniform bool removeFog;\n"
	"uniform vec4 proj2;\n"
	"uniform mat4 reproj;\n"
	"uniform vec3 params;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"vec3 pos(vec2 t, float d)\n"
	"{\n"
	"	return vec3((t * 2.0 - 1.0) * proj2.xy, -1.0) * d;\n"
	"}\n"
	"vec3 tangent(vec3 P, vec2 stepUV)\n"
	"{\n"
	"	vec2 a = vuv + stepUV, b = vuv - stepUV;\n"
	"	vec3 u = pos(a, texture(scene, a).a) - P;\n"
	"	vec3 v = P - pos(b, texture(scene, b).a);\n"
	"	return abs(u.z) < abs(v.z) ? u : v;\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	vec4 receiver = texture(scene, vuv);\n"
	"	float d = receiver.a;\n"
	"	outColor = vec4(0.0);\n"
	"	if (d < 1.0 || d >= params.z) return;\n"
	"	vec3 P = pos(vuv, d);\n"
	"	vec2 px = proj2.zw;\n"
	"	vec3 n = cross(tangent(P, vec2(px.x, 0.0)), tangent(P, vec2(0.0, px.y)));\n"
	"	n *= inversesqrt(max(dot(n, n), 1e-10));\n"
	"	float radius = min(0.4 / px.y, 60.0 / (d * proj2.x * px.x));\n"
	"	float angle = params.x + 6.283185 * fract(dot(gl_FragCoord.xy, vec2(0.25, 0.5)));\n"
	"	vec2 dir = vec2(cos(angle), sin(angle));\n"
	"	vec3 light = vec3(0.0);\n"
	"	for (int i = 0; i < 16; i++)\n"
	"	{\n"
	"		dir = mat2(-0.73737, 0.67549, -0.67549, -0.73737) * dir;\n"
	"		vec2 delta = round(dir * (2.0 + radius * (float(i) + 0.5) / 16.0)) * px;\n"
	"		vec2 q = vuv + delta;\n"
	"		if (any(lessThan(q, px)) || any(greaterThan(q, 1.0 - px))) continue;\n"
	"		vec4 s = texture(scene, q);\n"
	"		if (s.a < 1.0 || s.a >= params.z) continue;\n"
	"		vec3 L = pos(q, s.a) - P;\n"
	"		float len = max(length(L), 0.01);\n"
	"		float cosine = (dot(n, L) - 0.25 - d * 0.002) / len;\n"
	"		if (cosine <= 0.0 || len > 128.0) continue;\n"
	"		float mid = texture(scene, vuv + 0.5 * delta).a;\n"
	"		float nearQ = texture(scene, vuv + 0.8 * delta).a;\n"
	"		float bias = 0.65 + 0.006 * d;\n"
	"		if (mid + bias < 2.0 * d * s.a / (d + s.a) ||\n"
	"		    nearQ + bias < d * s.a / (0.2 * s.a + 0.8 * d) || abs(nearQ - s.a) > 0.48 * len + bias) continue;\n"
	"		float falloff = 1.0 - smoothstep(0.0, 128.0, len);\n"
	"		light += s.rgb * (cosine * falloff);\n"
	"	}\n"
	"	light *= 0.25;\n"
	/* The apply pass multiplies the already fogged scene. Limit the gain
	   to the fraction of each channel that still comes from the receiver. */
	"	if (removeFog) {\n"
	"		vec3 total = texture(col, vuv).rgb;\n"
	"		light *= min(vec3(1.0), receiver.rgb / max(total, vec3(1e-5)));\n"
	"	}\n"
	"	vec4 pc = reproj * vec4(P, 1.0);\n"
	"	if (params.y > 0.0 && pc.w > 0.0)\n"
	"	{\n"
	"		vec2 t = pc.xy / pc.w * 0.5 + 0.5;\n"
	"		if (all(greaterThan(t, px)) && all(lessThan(t, 1.0 - px)))\n"
	"		{\n"
	"			vec4 h = texture(hist, t);\n"
	"			if (abs(h.a - pc.w) < 0.015 * pc.w + 0.5)\n"
	"				light = mix(light, clamp(h.rgb, light - 0.09, light + 0.09), params.y);\n"
	"		}\n"
	"	}\n"
	"	outColor = vec4(light, d);\n"
	"}\n";

static const char *ssao_apply_fs =
	"uniform sampler2D gi;\n"
	"vec3 indirect(vec2 t, float d)\n"
	"{\n"
	"	vec2 sz = vec2(textureSize(gi, 0));\n"
	"	vec3 sum = vec3(0.0);\n"
	"	float weight = 0.0;\n"
	"	for (int i = 0; i < 4; i++)\n"
	"	{\n"
	"		vec2 offset = vec2(i & 1, i >> 1) - 0.5;\n"
	"		vec4 s = texture(gi, t + offset * 1.6 / sz);\n"
	"		float w = max(0.0, 1.0 - abs(s.a - d) / (0.035 * d + 0.5));\n"
	"		sum += s.rgb * w;\n"
	"		weight += w;\n"
	"	}\n"
	"	return sum / max(weight, 0.8);\n"
	"}\n"
	"uniform sampler2D aotex;\n"
	"uniform sampler2D emis;\n"
	"uniform sampler2D col;\n"  /* the scene colour (a smaller copy) */
	"uniform float bounce;\n"   /* multi-bounce amount (0 = plain occlusion) */
	"uniform vec4 size;\n"     /* occlusion target width, height and texel */
	"uniform vec4 params;\n"   /* strength, debug */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float d = Dist(uv);\n"
	"	vec2 p = vuv * size.xy - 0.5;\n"
	"	vec2 f = fract(p), b = (floor(p) + 0.5) * size.zw;\n"
	"	vec2 s00 = texture(aotex, b).rg, s10 = texture(aotex, b + vec2(size.z, 0.0)).rg;\n"
	"	vec2 s01 = texture(aotex, b + vec2(0.0, size.w)).rg, s11 = texture(aotex, b + size.zw).rg;\n"
	"	vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n"
	"	float k = 80.0 / max(d, 1.0);\n"
	"	w *= vec4(exp(-abs(s00.g - d) * k), exp(-abs(s10.g - d) * k), exp(-abs(s01.g - d) * k), exp(-abs(s11.g - d) * k));\n"
	"	w += 1e-4;\n"
	"	float ao = dot(w, vec4(s00.r, s10.r, s01.r, s11.r)) / dot(w, vec4(1.0));\n"
	"	vec3 e = texture(emis, uv).rgb;\n"
	"	ao = mix(ao, 1.0, clamp(max(e.r, max(e.g, e.b)) * 4.0, 0.0, 1.0));\n"
	"	ao = pow(ao, params.x);\n"
	/* multi-bounce (Jimenez 2016): light bounced inside the occluded corner lifts it by the surface colour;
	   the albedo is guessed from the scene colour (its hue at a moderate brightness) */
	"	vec3 c = texture(col, vuv).rgb;\n"
	"	vec3 al = clamp(c / max(max(c.r, max(c.g, c.b)), 0.2) * 0.65, 0.0, 0.9) * bounce;\n"
	"	vec3 a = 2.0404 * al - 0.3324, bb = -4.7951 * al + 0.6417, cc = 2.7552 * al + 0.6903;\n"
	"	vec3 mb = max(vec3(ao), ((ao * a + bb) * ao + cc) * ao);\n"
	"	if (params.z > 0.0) {\n"
	/* Limit the lift of already lit surfaces; leave emitters alone. */
	"		vec3 giLight = indirect(vuv, d);\n"
	"		float room = 1.0 - smoothstep(0.32, 0.85, max(c.r, max(c.g, c.b)));\n"
	"		room *= 1.0 - clamp(max(e.r, max(e.g, e.b)) * 4.0, 0.0, 1.0);\n"
	"		mb += room * params.z * (giLight / (giLight + 0.13));\n"
	"	}\n"
	/* the fog overlay lies over what the occlusion darkens: fade it by the fog of the pixel */
	"	mb = mix(mb, vec3(1.0), omViewFog(vuv, d));\n"
	"	outColor = vec4(mb, 1.0);\n"
	"}\n";

/* temporal accumulation: last frame's occlusion reprojected into this frame where the depth agrees */
static const char *ssao_temp_fs =
	"uniform sampler2D cur;\n"   /* this frame: visibility, distance */
	"uniform sampler2D hist;\n"  /* the accumulated result of the last frame */
	"uniform mat4 reproj;\n"     /* this frame's view space -> last frame's clip space */
	"uniform vec4 proj2;\n"      /* 1/P00, 1/P11 */
	"uniform float keep;\n"      /* weight of the history (0 = off) */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec2 c = texture(cur, vuv).rg;\n"
	"	float d = c.g;\n"
	"	vec2 v = vuv * 2.0 - 1.0;\n"
	"	vec4 pc = reproj * vec4(v.x * d * proj2.x, v.y * d * proj2.y, -d, 1.0);\n"
	"	float r = c.r;\n"
	"	if (keep > 0.0 && pc.w > 0.0)\n"
	"	{\n"
	"		vec2 pu = pc.xy / pc.w * 0.5 + 0.5;\n"
	"		if (all(greaterThan(pu, vec2(0.0))) && all(lessThan(pu, vec2(1.0))))\n"
	"		{\n"
	"			vec2 h = texture(hist, pu).rg;\n"
	"			if (abs(h.g - pc.w) < 0.04 * pc.w + 1.0)\n"
	"				r = mix(c.r, h.r, keep);\n"
	"		}\n"
	"	}\n"
	"	outColor = vec4(r, d, 0.0, 1.0);\n"
	"}\n";

static qboolean
SSAOWanted(void)
{
#ifdef YQ2_GL3_GLES3
	return false;
#else
	if (!r_om_ssao)
	{
		r_om_ssao = ri.Cvar_Get("r_om_ssao", "1.5", CVAR_ARCHIVE);
		r_om_ssao_radius = ri.Cvar_Get("r_om_ssao_radius", "48", CVAR_ARCHIVE);
		r_om_ssao_debug = ri.Cvar_Get("r_om_ssao_debug", "0", 0);
		r_om_ssao_full = ri.Cvar_Get("r_om_ssao_full", "0", CVAR_ARCHIVE);
		r_om_ssao_quality = ri.Cvar_Get("r_om_ssao_quality", "1", CVAR_ARCHIVE); /* the temporal pass evens 2x4 out: 3 looked the same, 0.5 ms more */
		r_om_ssao_temporal = ri.Cvar_Get("r_om_ssao_temporal", "0.85", CVAR_ARCHIVE);
		r_om_ssao_bounce = ri.Cvar_Get("r_om_ssao_bounce", "0.6", CVAR_ARCHIVE);
		r_om_ssao_skip_sky = ri.Cvar_Get("r_om_ssao_skip_sky", "1", CVAR_ARCHIVE);
	}

	return !S.failed && (r_om_ssao->value > 0);
#endif
}

static GLuint
SSAOLink(const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b);
	char *src = malloc(la + lb + 1);
	GLuint p;

	if (!src)
	{
		return 0;
	}

	memcpy(src, a, la);
	memcpy(src + la, b, lb + 1);
	p = LinkPost(src);
	free(src);
	return p;
}

static qboolean
SSAOPrograms(void)
{
	if (S.progapply)
	{
		return true;
	}

	S.proglin = SSAOLink(ssao_common, ssao_lin_fs);
	S.progao = SSAOLink("", ssao_ao_fs);
	S.progblur = SSAOLink("", ssao_blur_fs);
	{
		/* the apply pass also needs the fog of the view (om_viewfog_glsl) */
		size_t la = strlen(ssao_common), lb = strlen(om_viewfog_glsl);
		char *ab = malloc(la + lb + 1);

		if (ab)
		{
			memcpy(ab, ssao_common, la);
			memcpy(ab + la, om_viewfog_glsl, lb + 1);
			S.progapply = SSAOLink(ab, ssao_apply_fs);
			free(ab);
		}
	}
	S.progtemp = SSAOLink("", ssao_temp_fs);

	if (!S.proglin || !S.progao || !S.progblur || !S.progapply || !S.progtemp)
	{
		return false;
	}

	S.ln_depth = glGetUniformLocation(S.proglin, "depthtex");
	S.ln_rect = glGetUniformLocation(S.proglin, "rect");
	S.ln_proj = glGetUniformLocation(S.proglin, "proj");
	S.ao_lin = glGetUniformLocation(S.progao, "lintex");
	S.ao_rect = glGetUniformLocation(S.progao, "rect");
	S.ao_quality = glGetUniformLocation(S.progao, "quality");
	S.ao_proj2 = glGetUniformLocation(S.progao, "proj2");
	S.ao_params = glGetUniformLocation(S.progao, "params");
	S.bl_tex = glGetUniformLocation(S.progblur, "tex");
	S.bl_rect = glGetUniformLocation(S.progblur, "rect");
	S.bl_step = glGetUniformLocation(S.progblur, "step");
	S.ap_ao = glGetUniformLocation(S.progapply, "aotex");
	S.ap_depth = glGetUniformLocation(S.progapply, "depthtex");
	S.ap_emis = glGetUniformLocation(S.progapply, "emis");
	S.ap_rect = glGetUniformLocation(S.progapply, "rect");
	S.ap_proj = glGetUniformLocation(S.progapply, "proj");
	S.ap_size = glGetUniformLocation(S.progapply, "size");
	S.ap_params = glGetUniformLocation(S.progapply, "params");
	S.ap_col = glGetUniformLocation(S.progapply, "col");
	S.ap_bounce = glGetUniformLocation(S.progapply, "bounce");
	S.ao_frame = glGetUniformLocation(S.progao, "frame");
	S.tm_cur = glGetUniformLocation(S.progtemp, "cur");
	S.tm_hist = glGetUniformLocation(S.progtemp, "hist");
	S.tm_rect = glGetUniformLocation(S.progtemp, "rect");
	S.tm_reproj = glGetUniformLocation(S.progtemp, "reproj");
	S.tm_proj2 = glGetUniformLocation(S.progtemp, "proj2");
	S.tm_keep = glGetUniformLocation(S.progtemp, "keep");
	return true;
}

static void
SSAODeleteTargets(void)
{
	if (S.gifbo[0]) glDeleteFramebuffers(3, S.gifbo);
	if (S.gitex[0]) glDeleteTextures(3, S.gitex);
	if (S.gistencil) glDeleteRenderbuffers(1, &S.gistencil);
	memset(S.gifbo, 0, sizeof(S.gifbo));
	memset(S.gitex, 0, sizeof(S.gitex));
	S.gistencil = 0;
	S.givalid = false;
	if (S.aofbo[0]) glDeleteFramebuffers(2, S.aofbo);
	if (S.aotex[0]) glDeleteTextures(2, S.aotex);
	if (S.applyfbo) glDeleteFramebuffers(1, &S.applyfbo);
	if (S.linfbo) glDeleteFramebuffers(1, &S.linfbo);
	if (S.lintex) glDeleteTextures(1, &S.lintex);
	if (S.histfbo[0]) glDeleteFramebuffers(2, S.histfbo);
	if (S.histtex[0]) glDeleteTextures(2, S.histtex);
	if (S.colfbo) glDeleteFramebuffers(1, &S.colfbo);
	if (S.coltex) glDeleteTextures(1, &S.coltex);
	S.aofbo[0] = S.aofbo[1] = S.aotex[0] = S.aotex[1] = S.applyfbo = S.linfbo = S.lintex = 0;
	S.histfbo[0] = S.histfbo[1] = S.histtex[0] = S.histtex[1] = S.colfbo = S.coltex = 0;
	S.havehist = false;
	S.w = S.h = S.vw = S.vh = 0;
	S.colortex = 0;
}

static qboolean
SSAOTargets(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int div = (r_om_ssao_full->value != 0) ? 1 : 2;
	int w = Q_max(P.vw / div, 1), h = Q_max(P.vh / div, 1), i;

	if (S.aotex[0] && (S.vw == P.vw) && (S.vh == P.vh) && (S.w == w) && (S.colortex == P.texcolor))
	{
		return true;
	}

	SSAODeleteTargets();

	for (i = 0; i < 2; i++)
	{
		S.aotex[i] = NewTexture(GL_RG16F, GL_RG, GL_HALF_FLOAT, w, h, GL_NEAREST);
		glGenFramebuffers(1, &S.aofbo[i]);
		glBindFramebuffer(GL_FRAMEBUFFER, S.aofbo[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.aotex[i], 0);
		glDrawBuffers(1, one);

		if (!Complete("ssao"))
		{
			return false;
		}
	}

	for (i = 0; i < 2; i++)
	{
		S.histtex[i] = NewTexture(GL_RG16F, GL_RG, GL_HALF_FLOAT, w, h, GL_LINEAR);
		glGenFramebuffers(1, &S.histfbo[i]);
		glBindFramebuffer(GL_FRAMEBUFFER, S.histfbo[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.histtex[i], 0);
		glDrawBuffers(1, one);

		if (!Complete("ssao history"))
		{
			return false;
		}
	}

	S.coltex = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
	glGenFramebuffers(1, &S.colfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, S.colfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.coltex, 0);
	glDrawBuffers(1, one);

	if (!Complete("ssao colour"))
	{
		return false;
	}

	S.lintex = NewTexture(GL_R32F, GL_RED, GL_FLOAT, w, h, GL_NEAREST);
	glGenFramebuffers(1, &S.linfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, S.linfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.lintex, 0);
	glDrawBuffers(1, one);

	if (!Complete("ssao depth"))
	{
		return false;
	}

	/* without MSAA the scene texture is drawn through a framebuffer of its own (the emissive
	   texture of the scene framebuffer is read meanwhile); the stencil comes along for the weapon */
	if (!P.samples)
	{
		glGenFramebuffers(1, &S.applyfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, S.applyfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.texcolor, 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, P.rbdepth);
		glDrawBuffers(1, one);

		if (!Complete("ssao apply"))
		{
			return false;
		}
	}

	S.w = w;
	S.h = h;
	S.vw = P.vw;
	S.vh = P.vh;
	S.colortex = P.texcolor;
	return true;
}

/* view space -> world: the view matrix is a rotation and a translation, inverse = transposed rotation, -R^T t */
static hmm_mat4
ViewInverse(void)
{
	const hmm_mat4 *v = &gl3state.viewMat3D;
	hmm_mat4 inv;
	int r, c;

	memset(&inv, 0, sizeof(inv));
	for (c = 0; c < 3; c++)
	{
		for (r = 0; r < 3; r++)
		{
			inv.Elements[c][r] = v->Elements[r][c];
		}
	}
	for (r = 0; r < 3; r++)
	{
		inv.Elements[3][r] = -(inv.Elements[0][r] * v->Elements[3][0] + inv.Elements[1][r] * v->Elements[3][1] +
			inv.Elements[2][r] * v->Elements[3][2]);
	}
	inv.Elements[3][3] = 1.0f;
	return inv;
}

/* while the view weapon is drawn: stencil bit 0x80 marks its pixels */
void
GL3_Post_MarkWeapon(qboolean begin)
{
	if (!ssaomark || !P.bound)
	{
		return;
	}

	if (begin)
	{
		glEnable(GL_STENCIL_TEST);
		glStencilFunc(GL_ALWAYS, 0x80, 0x80);
		glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
		glStencilMask(0x80);
	}
	else
	{
		glDisable(GL_STENCIL_TEST);
		glStencilMask(0xff);
	}
}

/* Independent of the GTAO resolution. Target 0 is the masked scene, 1 and
   2 alternate so a draw never reads its own output. */
static qboolean
SSGIPrepare(void)
{
	int w = Q_max(1, P.vw / 2), h = Q_max(1, P.vh / 2);

	if (!r_om_ssgi || S.gifailed || r_om_ssgi->value <= 0 || r_om_ssao_debug->value || !r_om_ssao_skip_sky->value ||
		(giPreset->value != 0 && giPreset->value != 3))
	{
		S.givalid = false;
		return false;
	}
	if (S.gitex[0]) return true;

	if (!S.gisource) S.gisource = LinkPost(ssgi_source_fs);
	if (!S.giprog) S.giprog = LinkPost(ssgi_fs);
	if (S.gisource && S.giprog)
	{
		S.gistencil = NewRenderbuffer(GL_DEPTH24_STENCIL8, w, h, 0);
		glGenFramebuffers(3, S.gifbo);
		for (int i = 0; i < 3; i++)
		{
			S.gitex[i] = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, i ? GL_LINEAR : GL_NEAREST);
			glBindFramebuffer(GL_FRAMEBUFFER, S.gifbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.gitex[i], 0);
			if (!i) glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, S.gistencil);
			if (!Complete("ssgi")) break;
			if (i == 2) return true;
		}
	}
	S.gifailed = true;
	R_Printf(PRINT_ALL, "r_om_ssgi: unavailable, keeping GTAO only\n");
	return false;
}

static void
SSGIDraw(const hmm_mat4 *reproj)
{
	static const float zero[4] = {0, 0, 0, 0};
	int w = Q_max(1, P.vw / 2), h = Q_max(1, P.vh / 2);
	GLuint p = S.gisource;
	float dt = r_newrefdef.time - S.gitime;
	qboolean fog = r_om_ssgi_fog->value > 0 && P.radialComposited;
	qboolean valid = S.givalid && S.gifog == fog && gl3_framecount == S.giframe + 1 && dt >= 0 && dt < 0.15f;

	/* Resolve stencil before scaling it: sky portals can have real depth.
	   A zero depth in the source excludes both senders and receivers. */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.depthfbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, S.gifbo[0]);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, 0, 0, w, h, GL_STENCIL_BUFFER_BIT, GL_NEAREST);
	glViewport(0, 0, w, h);
	glClearBufferfv(GL_COLOR, 0, zero);
	glEnable(GL_STENCIL_TEST);
	glStencilFunc(GL_EQUAL, 0, 0x81);
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	GL3_UseProgram(p);
	glUniform1i(GL3_UniformLoc(p, "col"), 0);
	glUniform1i(GL3_UniformLoc(p, "lintex"), 1);
	glUniform1i(GL3_UniformLoc(p, "removeFog"), fog);
	glUniform1i(GL3_UniformLoc(p, "omRFTab"), fog ? 17 : 0);
	if (fog)
	{
		vec3_t rays[3];
		AngleVectors(r_newrefdef.viewangles, rays[2], rays[0], rays[1]);
		VectorScale(rays[0], 1.0f / gl3state.projMat3D.Elements[0][0], rays[0]);
		VectorScale(rays[1], 1.0f / gl3state.projMat3D.Elements[1][1], rays[1]);
		glUniformMatrix3fv(GL3_UniformLoc(p, "rays"), 1, GL_FALSE, rays[0]);
	}
	BindTex(GL_TEXTURE1, S.lintex);
	BindTex(GL_TEXTURE0, S.coltex);
	DrawQuad();
	glDisable(GL_STENCIL_TEST);

	p = S.giprog;
	glBindFramebuffer(GL_FRAMEBUFFER, S.gifbo[1 + S.histcur]);
	GL3_UseProgram(p);
	glUniform1i(GL3_UniformLoc(p, "scene"), 0);
	glUniform1i(GL3_UniformLoc(p, "hist"), 1);
	glUniform1i(GL3_UniformLoc(p, "removeFog"), fog);
	glUniform1i(GL3_UniformLoc(p, "col"), fog ? 2 : 0);
	if (fog) BindTex(GL_TEXTURE2, S.coltex);
	glUniformMatrix4fv(GL3_UniformLoc(p, "reproj"), 1, GL_FALSE, &reproj->Elements[0][0]);
	glUniform4f(GL3_UniformLoc(p, "proj2"), 1.0f / gl3state.projMat3D.Elements[0][0],
			1.0f / gl3state.projMat3D.Elements[1][1], 1.0f / w, 1.0f / h);
	glUniform3f(GL3_UniformLoc(p, "params"), S.frame * 2.39996f,
			valid ? Q_min(0.88f, expf(-dt * 13.0f)) : 0.0f, r_farclipdist->value * 0.98f);
	BindTex(GL_TEXTURE1, S.gitex[2 - S.histcur]);
	BindTex(GL_TEXTURE0, S.gitex[0]);
	DrawQuad();
	S.giframe = gl3_framecount;
	S.gifog = fog;
	S.gitime = r_newrefdef.time;
	S.givalid = true;
	GL3_Post_ProfMark("ssgi");
}

void
GL3_Post_SSAO(void)
{
	qboolean gi;
	hmm_mat4 reproj;
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	float fw = (float)P.w, fh = (float)P.h, C, D, rect[4];
	qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);
	int dbg;

	/* the sorted pass applies this before smoke. gl3_main.c calls it again afterwards and must not
	   multiply a second time (that file is not writable here) */
	if (ssaodone || !P.bound || nv || !ssaomark || !SSAOWanted())
	{
		return;
	}

	if (!SSAOPrograms())
	{
		S.failed = true;
		return;
	}

	if (!SSAOTargets())
	{
		SSAODeleteTargets();
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		S.failed = true;
		return;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();
	dbg = (int)r_om_ssao_debug->value;
	gi = SSGIPrepare();

	/* the finished depth (and, with MSAA, the emissive target) as textures */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
		GL_DEPTH_BUFFER_BIT | (gi ? GL_STENCIL_BUFFER_BIT : 0), GL_NEAREST);
	P.depthfinal = true;
	GL3_Post_ProfMark("ao_depth");

	if (P.samples)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT1);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[1]);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
	}

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDepthMask(GL_FALSE);

	C = gl3state.projMat3D.Elements[2][2];
	D = gl3state.projMat3D.Elements[3][2];
	rect[0] = P.vx / fw;
	rect[1] = P.vy / fh;
	rect[2] = P.vw / fw;
	rect[3] = P.vh / fh;

	/* view distance at the occlusion resolution */
	glBindFramebuffer(GL_FRAMEBUFFER, S.linfbo);
	glViewport(0, 0, S.w, S.h);
	GL3_UseProgram(S.proglin);
	glUniform1i(S.ln_depth, 0);
	glUniform4fv(S.ln_rect, 1, rect);
	glUniform4f(S.ln_proj, C, D, gl3depthmin, gl3depthmax);
	BindTex(GL_TEXTURE0, P.texdepthcopy);
	DrawQuad();
	GL3_Post_ProfMark("ao_lin");

	/* occlusion */
	glBindFramebuffer(GL_FRAMEBUFFER, S.aofbo[0]);
	GL3_UseProgram(S.progao);
	glUniform1i(S.ao_lin, 0);
	glUniform4f(S.ao_rect, 0, 0, 1, 1);
	glUniform4f(S.ao_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1],
		1.0f / S.w, 1.0f / S.h);
	glUniform4f(S.ao_params, Q_max(r_om_ssao_radius->value, 4.0f),
		0.5f * S.w * gl3state.projMat3D.Elements[0][0], r_farclipdist->value * 0.98f, 0.1f * S.h);
	{
		/* 1: 2 directions x 4 steps, 2: 3 x 5, 3: 4 x 6 */
		int q = Q_max(1, Q_min((int)r_om_ssao_quality->value, 3));

		glUniform2i(S.ao_quality, q + 1, q + 3);
	}
	S.frame = (S.frame >= 1000.0f) ? 0.0f : S.frame + 1.0f;
	glUniform1f(S.ao_frame, S.frame);
	BindTex(GL_TEXTURE0, S.lintex);
	DrawQuad();
	GL3_Post_ProfMark("ao_occ");

	/* temporal accumulation into the next history texture: this view space -> last frame's clip space */
	{
		int next = S.histcur ^ 1;

		reproj = HMM_MultiplyMat4(S.prevpv, ViewInverse());

		glBindFramebuffer(GL_FRAMEBUFFER, S.histfbo[next]);
		GL3_UseProgram(S.progtemp);
		glUniform1i(S.tm_cur, 0);
		glUniform1i(S.tm_hist, 1);
		glUniform4f(S.tm_rect, 0, 0, 1, 1);
		glUniformMatrix4fv(S.tm_reproj, 1, GL_FALSE, &reproj.Elements[0][0]);
		glUniform4f(S.tm_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1], 0, 0);
		glUniform1f(S.tm_keep, S.havehist ? Q_max(0.0f, Q_min(r_om_ssao_temporal->value, 0.95f)) : 0.0f);
		BindTex(GL_TEXTURE1, S.histtex[S.histcur]);
		BindTex(GL_TEXTURE0, S.aotex[0]);
		DrawQuad();
		S.histcur = next;
		S.havehist = true;
		S.prevpv = HMM_MultiplyMat4(gl3state.projMat3D, gl3state.viewMat3D);
	}
	GL3_Post_ProfMark("ao_temporal");

	/* depth-aware blur, horizontal then vertical */
	GL3_UseProgram(S.progblur);
	glUniform1i(S.bl_tex, 0);
	glUniform4f(S.bl_rect, 0, 0, 1, 1);
	glBindFramebuffer(GL_FRAMEBUFFER, S.aofbo[1]);
	BindTex(GL_TEXTURE0, S.histtex[S.histcur]);
	glUniform2f(S.bl_step, 1.0f / S.w, 0.0f);
	DrawQuad();
	glBindFramebuffer(GL_FRAMEBUFFER, S.aofbo[0]);
	BindTex(GL_TEXTURE0, S.aotex[1]);
	glUniform2f(S.bl_step, 0.0f, 1.0f / S.h);
	DrawQuad();
	GL3_Post_ProfMark("ao_blur");

	/* a small copy of the scene colour for the multi-bounce tint (with MSAA resolved first) */
	if (P.samples)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[0]);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.resolvefbo[0]);
	}
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
	}
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, S.colfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, 0, 0, S.w, S.h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
	GL3_Post_ProfMark("ao_colour");
	if (gi) SSGIDraw(&reproj);

	/* multiply the scene (not the weapon) */
	if (P.samples)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glDrawBuffers(1, one);
	}
	else
	{
		glBindFramebuffer(GL_FRAMEBUFFER, S.applyfbo);
	}

	glViewport(P.vx, P.vy, P.vw, P.vh);
	GL3_UseProgram(S.progapply);
	ViewFogUniforms(S.progapply);
	glUniform1i(S.ap_ao, 0);
	glUniform1i(S.ap_depth, 1);
	glUniform1i(S.ap_emis, 2);
	glUniform4fv(S.ap_rect, 1, rect);
	glUniform4f(S.ap_proj, C, D, gl3depthmin, gl3depthmax);
	glUniform4f(S.ap_size, (float)S.w, (float)S.h, 1.0f / S.w, 1.0f / S.h);
	glUniform4f(S.ap_params, Q_min(r_om_ssao->value, 4.0f), (float)dbg,
			gi ? Q_min(r_om_ssgi->value, 1.5f) : 0.0f, 0);
	if (gi)
	{
		glUniform1i(GL3_UniformLoc(S.progapply, "gi"), 4);
		BindTex(GL_TEXTURE4, S.gitex[1 + S.histcur]);
	}
	else glUniform1i(GL3_UniformLoc(S.progapply, "gi"), 0);
	glUniform1i(S.ap_col, 3);
	glUniform1f(S.ap_bounce, Q_max(0.0f, Q_min(r_om_ssao_bounce->value, 1.5f)));
	BindTex(GL_TEXTURE3, S.coltex);
	BindTex(GL_TEXTURE2, P.texemis);
	BindTex(GL_TEXTURE1, P.texdepthcopy);
	BindTex(GL_TEXTURE0, S.aotex[0]);

	glEnable(GL_STENCIL_TEST);
	/* GL3_SkyOcclude leaves the portal depth in place, not the far plane.
	   Exclude its visible samples (bit 0) as well as the weapon (bit 7). */
	glStencilFunc(GL_EQUAL, 0, r_om_ssao_skip_sky->value ? 0x81 : 0x80);
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	glStencilMask(0);

	if (!dbg)
	{
		glEnable(GL_BLEND);
		glBlendFunc(GL_ZERO, GL_SRC_COLOR);
	}

	DrawQuad();

	glDisable(GL_STENCIL_TEST);
	glStencilMask(0xff);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);

	/* back to the scene framebuffer for the rest of the view */
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	/* copied before smoke and the weapon. SSR, beams and the composite copy the finished depth themselves */
	ssaodone = true;
	P.depthfinal = false;
}

static void
SSAOShutdown(void)
{
	SSAODeleteTargets();
	if (S.gisource) glDeleteProgram(S.gisource);
	if (S.giprog) glDeleteProgram(S.giprog);

	if (S.proglin) glDeleteProgram(S.proglin);
	if (S.progtemp) glDeleteProgram(S.progtemp);
	if (S.progao) glDeleteProgram(S.progao);
	if (S.progblur) glDeleteProgram(S.progblur);
	if (S.progapply) { ViewFogForget(S.progapply); glDeleteProgram(S.progapply); }

	if ((gl3state.currentShaderProgram == S.proglin) || (gl3state.currentShaderProgram == S.progao) ||
		(gl3state.currentShaderProgram == S.progblur) ||
		(gl3state.currentShaderProgram == S.progapply))
	{
		gl3state.currentShaderProgram = 0;
	}

	memset(&S, 0, sizeof(S));
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_rain: rain, splashes, a darker sky and lightning.
 * On by itself (r_om_rain 1) on maps whose entities speak of rain (a rain
 * effect or a rainy ambient set: arm1), always with 2, never with 0.
 * A depth map of the static world seen from straight above the camera
 * (1024^2 over 3072 units, re-made when the camera moves 256 units) tells
 * where the sky is open: drops and splashes exist only above the first
 * surface met from the top. Drops are camera-facing streaks made in the
 * vertex shader from gl_VertexID (world-fixed cells wrapped around the eye,
 * falling 700 u/s with a little wind); splashes are short rings on the top
 * surfaces. The sky is multiplied by r_om_rain_sky. Lightning
 * (r_om_lightning): every 8..20 s (r_om_lightning_rate scales) two or three
 * flickers within 0.5 s light the open surfaces (full-view pass over the
 * depth, tested against the top-down map), brighten the sky and draw a
 * branched midpoint-displaced bolt 1500..3000 units away into the scene and
 * the emissive target (bloom). No thunder: the renderer has no sound.
 * ------------------------------------------------------------------ */

#define RAIN_OCC 1024
#define RAIN_HALF 1536.0f
#define BOLT_MAXPTS 512

static cvar_t *r_om_rain, *r_om_rain_density, *r_om_rain_sky, *r_om_lightning, *r_om_lightning_rate;
static cvar_t *r_om_storm_maps, *r_om_aa, *r_om_aa_maps, *r_om_snow, *r_om_snow_maps, *r_om_war, *r_om_rain_maps;
static cvar_t *r_om_lightning_zones;
/* E18: the flash of the clouds around the channel (scale, 0 = the sky stays as it is) and the glare of the channel in
   the eyes (its brightness above white in the scene and the bloom) */
static cvar_t *r_om_lightning_sky, *r_om_lightning_glare;

static float *wxextra;
static int wxnextra, wxcapextra;
static const void *wxextramodel;

#define SKC_MAX 1024

static struct
{
	GLuint tex;
	const void *model;
	float org[2], cell;
	int w, h;
	qboolean failed, built;
	float *pts; /* per grid point (corners then centres): low, high */
} SKC;

#define SKYM_W 256
#define SKYM_H 64

/* the loaded map's name ("trn1") is a word of the list */
static qboolean
MapListed(const char *list)
{
	char name[MAX_QPATH], *dot;
	const char *base, *p;
	size_t n;

	if (!gl3_worldmodel || !list || !list[0])
	{
		return false;
	}

	base = strrchr(gl3_worldmodel->name, '/');
	Q_strlcpy(name, base ? base + 1 : gl3_worldmodel->name, sizeof(name));
	dot = strrchr(name, '.');
	if (dot)
	{
		*dot = 0;
	}
	n = strlen(name);

	for (p = list; (p = Q_strcasestr(p, name)) != NULL; p += n)
	{
		if (((p == list) || (p[-1] == ' ') || (p[-1] == ',')) && ((p[n] == 0) || (p[n] == ' ') || (p[n] == ',')))
		{
			return true;
		}
	}

	return false;
}

static float
frand(void)
{
	return (float)(rand() & 0x7fff) / 32768.0f;
}

/* r_om_lightning_zones "jpn2:200-250,290-330 trn1:...": the stretches of sky (world yaw, degrees) where the
   lightning of a map strikes, chosen by eye where the sky is open; one of them at random into *yaw. false: the
   map has none (the strikes follow the view) */
static qboolean
LightningZone(const char *list, float *yaw)
{
	char name[MAX_QPATH], *dot;
	const char *base, *p;
	float zones[8][2];
	int nz = 0;
	size_t n;

	if (!gl3_worldmodel || !list || !list[0])
	{
		return false;
	}

	base = strrchr(gl3_worldmodel->name, '/');
	Q_strlcpy(name, base ? base + 1 : gl3_worldmodel->name, sizeof(name));
	dot = strrchr(name, '.');
	if (dot)
	{
		*dot = 0;
	}
	n = strlen(name);

	for (p = list; (p = Q_strcasestr(p, name)) != NULL; p += n)
	{
		if (((p == list) || (p[-1] == ' ')) && (p[n] == ':'))
		{
			break;
		}
	}

	if (!p)
	{
		return false;
	}

	for (p += n + 1; nz < 8;)
	{
		float a, b;
		int used = 0;

		if (sscanf(p, "%f-%f%n", &a, &b, &used) != 2)
		{
			break;
		}

		zones[nz][0] = a;
		zones[nz][1] = (b < a) ? b + 360 : b;
		nz++;
		p += used;

		if (*p != ',')
		{
			break;
		}
		p++;
	}

	if (!nz)
	{
		return false;
	}

	{
		int z = rand() % nz;

		*yaw = zones[z][0] + frand() * (zones[z][1] - zones[z][0]);
	}

	return true;
}

static struct
{
	qboolean maprain, failed, active;
	qboolean rain, storm, aa;   /* this map: rain (and lightning), distant lightning only, anti-aircraft fire */
	qboolean snow;              /* this map: snowfall */
	GLuint progaa, progsnow;
	GLint n_vp, n_eye, n_time, n_params, n_occ, n_occvp, n_color, n_wind, n_px, n_layer;
	float windx, windy, windt;  /* snow: the wind drift integrated over time (world units) */
	/* war on the aa maps: distant explosions (position, start), fires with smoke (position, seed) */
	GLuint progwar, progsmoke;
	GLint w_vp, w_eye, w_time, w_exps, w_fires, s2_vp, s2_eye, s2_time, s2_fires, s2_wind;
	float exps[6][4], fires[4][4], nextexp;
	int expcur;
	GLint a_vp, a_eye, a_time, a_guns, a_params;
	float guns[8][4];           /* anti-aircraft guns: position, seed */
	vec3_t gunanchor;
	const void *gunmodel;
	GLuint occtex, occfbo;
	float occvp[16], occc[3];
	const void *occmodel;
	GLuint prograin, progsplash, progbolt, progflash, vao, bolt_vbo;
	GLint r_vp, r_eye, r_time, r_params, r_occ, r_occvp, r_color;
	GLint s_vp, s_eye, s_time, s_params, s_occ, s_occvp, s_color;
	GLint b_vp, b_color;
	/* lightning */
	float next, start, flashk[3];
	int nflicker;
	float bolt[BOLT_MAXPTS * 3];
	int nbolt;  /* segment end points, pairs */
	vec3_t boltpos;  /* where the light of the world shaders comes from */
	vec3_t ldir;     /* unit direction from the eye at the strike towards the channel */
	GLuint shtex, shfbo;  /* the strike's shadow map of the static world along ldir */
	float shvp[16];
	qboolean shneed, shvalid;
	qboolean forced; /* rain asked for by r_om_rain_maps: the map's sky stays as it is */
	/* the open sky by direction (WXSkyMask): yaw across (-180..180), elevation up (0..90) */
	unsigned char skym[SKYM_H][SKYM_W];
	GLuint skytex;
	const void *skymodel;
	float skyref[4];      /* E18: the colour of the open sky (mean of the up face, 0..1), w: known */
	qboolean occvalid;
	const void *warm;     /* the map the lightning warm-up was done for */
} WX;

/* vid_restart: the weather's GL objects belong to the old context (WXCreate returned early on the old names and
   drew with them); the per-map flags stay, the map is loaded again after the restart */
static void RFShutdown(void);

static void
WXShutdown(void)
{
	RFShutdown();
	GLuint progs[8] = {WX.progaa, WX.progsnow, WX.progwar, WX.progsmoke, WX.prograin, WX.progsplash, WX.progbolt,
		WX.progflash};
	int i;

	for (i = 0; i < 8; i++)
	{
		if (progs[i]) glDeleteProgram(progs[i]);
	}

	if (WX.vao) glDeleteVertexArrays(1, &WX.vao);
	if (WX.bolt_vbo) glDeleteBuffers(1, &WX.bolt_vbo);
	if (WX.occtex) glDeleteTextures(1, &WX.occtex);
	if (WX.occfbo) glDeleteFramebuffers(1, &WX.occfbo);
	if (WX.shtex) glDeleteTextures(1, &WX.shtex);
	if (WX.shfbo) glDeleteFramebuffers(1, &WX.shfbo);
	if (WX.skytex) glDeleteTextures(1, &WX.skytex);
	if (SKC.tex) glDeleteTextures(1, &SKC.tex);
	SKC.tex = 0;
	SKC.built = false;
	WX.progaa = WX.progsnow = WX.progwar = WX.progsmoke = WX.prograin = WX.progsplash = WX.progbolt = WX.progflash = 0;
	WX.vao = WX.bolt_vbo = WX.occtex = WX.occfbo = WX.shtex = WX.shfbo = WX.skytex = 0;
	WX.failed = false;
	WX.occmodel = WX.skymodel = WX.gunmodel = WX.warm = NULL;
	WX.occvalid = WX.shvalid = false;
}

/* map load (gl3_model.c): does the map ask for rain? */
void
GL3_Weather_MapLoad(const char *ents, int len)
{
	char buf[64];
	int i;

	WX.maprain = false;
	WX.occmodel = NULL;
	WX.occvalid = false;
	WX.next = 0;
	/* gl3_worldmodel is always mod_known[0]: the per-map caches keyed on it must be reset here (the sky mask,
	   the anti-aircraft guns and the lightning warm-up of the previous map were kept) */
	WX.skymodel = WX.gunmodel = NULL;
	WX.warm = NULL;
	SKC.built = false;   /* the sky columns of the new map */
	wxextramodel = NULL; /* the extra occluders too (the model pointer stays the same from map to map) */

	if (!ents || len <= 0)
	{
		return;
	}

	/* "rain" starting a word in a value (environ/gb_rain, CityTrafficRainy ...): after a non-letter or as a
	   capitalised part; "train", "drain", "terrain" are no rain (tsr1, kos1 and others got rain from them) */
	for (i = 0; i + 4 <= len && ents[i]; i++)
	{
		int k;

		for (k = 0; k < 4; k++)
		{
			buf[k] = (char)tolower((unsigned char)ents[i + k]);
		}

		if (!memcmp(buf, "rain", 4) && ((i == 0) || !isalpha((unsigned char)ents[i - 1]) || (ents[i] == 'R')))
		{
			WX.maprain = true;
			return;
		}
	}
}

static qboolean
WeatherWanted(void)
{
	if (!r_om_rain)
	{
		r_om_rain = ri.Cvar_Get("r_om_rain", "1", CVAR_ARCHIVE);
		r_om_rain_density = ri.Cvar_Get("r_om_rain_density", "1", CVAR_ARCHIVE);
		r_om_rain_sky = ri.Cvar_Get("r_om_rain_sky", "0.45", CVAR_ARCHIVE);
		r_om_lightning = ri.Cvar_Get("r_om_lightning", "1", CVAR_ARCHIVE);
		r_om_lightning_rate = ri.Cvar_Get("r_om_lightning_rate", "1", CVAR_ARCHIVE);
		/* distant thunderstorm without rain (the train in the night); anti-aircraft fire in the sky of the war maps */
		r_om_storm_maps = ri.Cvar_Get("r_om_storm_maps", "trn1", CVAR_ARCHIVE);
		/* rain and thunderstorm on maps whose data has none (the night of the Tokyo towers) */
		r_om_rain_maps = ri.Cvar_Get("r_om_rain_maps", "jpn2", CVAR_ARCHIVE);
		r_om_lightning_zones = ri.Cvar_Get("r_om_lightning_zones", "", CVAR_ARCHIVE);
		r_om_lightning_sky = ri.Cvar_Get("r_om_lightning_sky", "1", CVAR_ARCHIVE);
		r_om_lightning_glare = ri.Cvar_Get("r_om_lightning_glare", "1", CVAR_ARCHIVE);
		r_om_aa = ri.Cvar_Get("r_om_aa", "1", CVAR_ARCHIVE);
		r_om_aa_maps = ri.Cvar_Get("r_om_aa_maps", "kos1 kos2 kos3", CVAR_ARCHIVE);
		r_om_snow = ri.Cvar_Get("r_om_snow", "1", CVAR_ARCHIVE);
		/* the war around the aa maps: explosions, fires and smoke on the horizon, ash */
		r_om_war = ri.Cvar_Get("r_om_war", "1", CVAR_ARCHIVE);
		r_om_snow_maps = ri.Cvar_Get("r_om_snow_maps", "sib1 sib2 sib3", CVAR_ARCHIVE);
	}

	WX.rain = WX.storm = WX.aa = WX.snow = false;

	/* GLES too (phones): the sky read-back (lightning zones) is skipped there, the rest is plain GLSL */
	if (WX.failed || !gl3_worldmodel || (r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		return false;
	}

	WX.forced = (r_om_rain->value >= 1) && !WX.maprain && MapListed(r_om_rain_maps->string);
	WX.rain = (r_om_rain->value >= 2) || ((r_om_rain->value >= 1) && WX.maprain) || WX.forced;
	WX.storm = !WX.rain && (r_om_rain->value >= 1) && MapListed(r_om_storm_maps->string);
	WX.aa = (r_om_aa->value > 0) && MapListed(r_om_aa_maps->string);
	WX.snow = !WX.rain && (r_om_snow->value > 0) && MapListed(r_om_snow_maps->string);

	/* the client plays the downpour (cl_view.c) while it rains */
	{
		static int heard = -1;

		if (heard != (int)WX.rain)
		{
			heard = (int)WX.rain;
			ri.Cvar_Set("r_om_rain_audible", heard ? "1" : "0");
		}
	}

	return WX.rain || WX.storm || WX.aa || WX.snow;
}

static qboolean
LightningHeld(void)
{
	static cvar_t *test;

	if (!test)
	{
		test = ri.Cvar_Get("r_om_lightning_test", "0", 0);
	}

	return test->value != 0;
}

/* 0..1 brightness of the lightning now */
static float
LightningFlash(void)
{
	float t = r_newrefdef.time - WX.start, f = 0;
	int i;

	/* r_om_lightning_test (a test aid): the last strike stays at full strength, its sky and channel too */
	if (WX.start > 0 && LightningHeld())
	{
		return 1.0f;
	}

	if (WX.start <= 0 || t < 0 || t > 1.5f)
	{
		return 0;
	}

	for (i = 0; i < WX.nflicker; i++)
	{
		float d = t - WX.flashk[i];

		if (d >= 0)
		{
			f = Q_max(f, expf(-d * 9.0f) * (i == 0 ? 1.0f : 0.8f));
		}
	}

	return f;
}

static void
BoltSegment(const vec3_t a, const vec3_t b, float disp, int depth, int branch)
{
	vec3_t m, d;

	if (depth == 0 || WX.nbolt + 2 > BOLT_MAXPTS)
	{
		if (WX.nbolt + 2 <= BOLT_MAXPTS)
		{
			{ float *o = WX.bolt + WX.nbolt * 3; VectorCopy(a, o); }
			{ float *o = WX.bolt + (WX.nbolt + 1) * 3; VectorCopy(b, o); }
			WX.nbolt += 2;
		}

		return;
	}

	VectorAdd(a, b, m);
	VectorScale(m, 0.5f, m);
	m[0] += (frand() * 2 - 1) * disp;
	m[1] += (frand() * 2 - 1) * disp;
	m[2] += (frand() * 2 - 1) * disp * 0.3f;
	BoltSegment(a, m, disp * 0.55f, depth - 1, branch);
	BoltSegment(m, b, disp * 0.55f, depth - 1, branch);

	/* a side branch now and then, thinner (shorter recursion) */
	if (branch > 0 && depth >= 4 && frand() < 0.3f)
	{
		VectorSubtract(b, a, d);
		VectorMA(m, 0.6f, d, d);
		d[0] += (frand() * 2 - 1) * disp * 1.5f;
		d[1] += (frand() * 2 - 1) * disp * 1.5f;
		BoltSegment(m, d, disp * 0.5f, depth - 2, branch - 1);
	}
}

/* the open sky by direction, once per map, from the sky box images themselves: a texel is clear where its colour is
   that of the sky (the mean of the up face) and nothing painted lies above it up to the zenith (jpn2 paints the
   whole street beyond the map on its sky box, towers up to 40 degrees). Eroded a little: the bolt keeps clear of
   the painted edges */
static void
WXSkyMask(void)
{
	static unsigned char col[SKYM_H][SKYM_W];
	gl3image_t *imgs[6];
	unsigned char *pix[6];
	int iw[6], ih[6], nimg = 0, x, y, k;
	float ref[3] = {0, 0, 0};
	vec3_t up = {0, 0, 1};
	qboolean haveref = false;

	if ((WX.skymodel == gl3_worldmodel) && WX.skytex)
	{
		return;
	}

	WX.skymodel = gl3_worldmodel;

	for (y = -1; y < SKYM_H; y++)
	{
		for (x = 0; x < SKYM_W; x++)
		{
			float az = ((x + 0.5f) / SKYM_W * 2 - 1) * (float)M_PI, el = (y + 0.5f) / SKYM_H * (float)M_PI * 0.5f, s, t;
			vec3_t d;
			gl3image_t *im;
			unsigned char clear = 255;

			if (y < 0)
			{
				VectorCopy(up, d);
			}
			else
			{
				VectorSet(d, cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
			}

			im = GL3_SkyAt(d, &s, &t);

			if (im)
			{
				for (k = 0; (k < nimg) && (imgs[k] != im); k++)
				{
				}

				if ((k == nimg) && (nimg < 6))
				{
					imgs[k] = im;
					pix[k] = NULL;
					GL3_SelectTMU(GL_TEXTURE0);
					GL3_Bind(im->texnum);
					iw[k] = ih[k] = 0;
#ifndef YQ2_GL3_GLES3 /* no texture read-back in GLES (weather is desktop only) */
					glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &iw[k]);
					glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &ih[k]);
#endif
					if ((iw[k] > 0) && (ih[k] > 0) && (iw[k] <= 4096) && (ih[k] <= 4096))
					{
						pix[k] = malloc((size_t)iw[k] * ih[k] * 4);
						if (pix[k])
						{
#ifndef YQ2_GL3_GLES3
							glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix[k]);
#endif
						}
					}
					nimg++;
				}

				if ((k < nimg) && pix[k])
				{
					if ((y < 0) && !haveref)
					{
						/* the sky colour: the mean of the up face */
						size_t i, n = (size_t)iw[k] * ih[k];
						double sum[3] = {0, 0, 0};

						for (i = 0; i < n; i++)
						{
							sum[0] += pix[k][i * 4];
							sum[1] += pix[k][i * 4 + 1];
							sum[2] += pix[k][i * 4 + 2];
						}
						for (i = 0; i < 3; i++)
						{
							ref[i] = (float)(sum[i] / n);
						}
						haveref = true;
					}
					else if ((y >= 0) && haveref)
					{
						const unsigned char *p = pix[k] + 4 * (Q_min((int)(t * ih[k]), ih[k] - 1) * iw[k] +
							Q_min((int)(s * iw[k]), iw[k] - 1));
						int c;

						for (c = 0; c < 3; c++)
						{
							if (fabsf(p[c] - ref[c]) > 4.0f + 0.6f * ref[c])
							{
								clear = 0;
							}
						}
					}
				}
			}

			if (y >= 0)
			{
				col[y][x] = clear;
			}
		}

		if ((y < 0) && !haveref)
		{
			break; /* no up face to judge the sky by: all of it counts as open */
		}
	}

	for (k = 0; k < nimg; k++)
	{
		free(pix[k]);
	}

	if (!haveref)
	{
		memset(col, 255, sizeof(col));
	}

	/* E18: the sky shader tells the open sky from what is painted on it by the same colour test, per texel */
	WX.skyref[0] = ref[0] / 255.0f;
	WX.skyref[1] = ref[1] / 255.0f;
	WX.skyref[2] = ref[2] / 255.0f;
	WX.skyref[3] = haveref ? 1.0f : 0.0f;

	/* open only below open sky: from the zenith down to the first painted thing */
	for (x = 0; x < SKYM_W; x++)
	{
		qboolean open = true;

		for (y = SKYM_H - 1; y >= 0; y--)
		{
			open = open && col[y][x];
			col[y][x] = open ? 255 : 0;
		}
	}

	/* eroded: two columns (about 3 degrees) aside, one row (1.4 degrees) up and down */
	for (y = 0; y < SKYM_H; y++)
	{
		for (x = 0; x < SKYM_W; x++)
		{
			unsigned char m = 255;
			int dx, dy;

			for (dy = -1; dy <= 1; dy++)
			{
				for (dx = -2; dx <= 2; dx++)
				{
					int yy = Q_clamp(y + dy, 0, SKYM_H - 1), xx = (x + dx + SKYM_W) % SKYM_W;

					m = Q_min(m, col[yy][xx]);
				}
			}

			WX.skym[y][x] = m;
		}
	}

	if (!WX.skytex)
	{
		glGenTextures(1, &WX.skytex);
	}

	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, WX.skytex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, SKYM_W, SKYM_H, 0, GL_RED, GL_UNSIGNED_BYTE, WX.skym);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = WX.skytex;
}

/* is the sky open at world yaw / elevation (degrees)? */
static qboolean
SkyClear(float yaw, float el)
{
	float u = (yaw + 180.0f) / 360.0f;
	int x, y;

	u -= floorf(u);
	x = Q_min((int)(u * SKYM_W), SKYM_W - 1);
	y = Q_clamp((int)(el / 90.0f * SKYM_H), 0, SKYM_H - 1);
	return WX.skym[y][x] > 127;
}

static void
LightningThink(void)
{
	float now = r_newrefdef.time, rate = Q_max(r_om_lightning_rate->value, 0.05f);

	if (!r_om_lightning->value)
	{
		WX.start = 0;
		return;
	}

	if (WX.next <= 0 || WX.next - now > 60)
	{
		WX.next = now + (4.0f + frand() * 8.0f) / rate;
	}

	if ((now >= WX.next) && !(WX.start > 0 && LightningHeld()))
	{
		/* far out in the sky, high above the horizon, roughly where the player looks (seen through the gaps
		   between the buildings; the world in front hides it by depth) */
		float az = (r_newrefdef.viewangles[YAW] + (frand() * 2 - 1) * 55.0f) * (float)M_PI / 180.0f;
		float dist = WX.storm ? 6500 + frand() * 1500 : 5500 + frand() * 1500, zyaw;
		qboolean zoned = false;
		float te = 0, be = 0, drift = 0;
		vec3_t top, bottom;
		int i;

		/* where the rain was added (jpn2): a column of open sky whose upper end is clear and at least a third of it
		   seen; lower down the channel passes behind the towers painted on the sky. A stretch of r_om_lightning_zones
		   if the map has one, else near the view (then anywhere) */
		if (WX.forced)
		{
			static float cand[2][SKYM_W];
			int nc[2] = {0, 0}, x, side;

			WXSkyMask();
			te = 32.0f + frand() * 20.0f;
			be = 12.0f + frand() * 10.0f;
			drift = (frand() * 2 - 1) * 4.0f;

			if (LightningZone(r_om_lightning_zones->string, &zyaw))
			{
				zoned = true;
			}
			else
			{
				/* every yaw whose column fits; those within 60 degrees of the view first */
				for (x = 0; x < SKYM_W; x++)
				{
					float yaw = (x + 0.5f) / SKYM_W * 360.0f - 180.0f, off;
					int k, seen = 0;

					if (!SkyClear(yaw, te))
					{
						continue;
					}
					for (k = 0; k <= 12; k++)
					{
						float f = k / 12.0f;

						seen += SkyClear(yaw + drift * f, te + (be - te) * f);
					}
					if (seen < 5)
					{
						continue;
					}
					off = (yaw - r_newrefdef.viewangles[YAW]) / 360.0f;
					off = fabsf(off - floorf(off + 0.5f)) * 360.0f;
					side = (off <= 60.0f) ? 0 : 1;
					cand[side][nc[side]++] = yaw;
				}

				side = nc[0] ? 0 : 1;
				if (nc[side])
				{
					zyaw = cand[side][rand() % nc[side]];
					zoned = true;
				}
			}
		}

		WX.start = now;
		WX.nflicker = 2 + (frand() < 0.5f ? 1 : 0);
		WX.flashk[0] = 0;
		for (i = 1; i < WX.nflicker; i++)
		{
			WX.flashk[i] = WX.flashk[i - 1] + 0.08f + frand() * 0.15f;
		}
		WX.next = now + (8.0f + frand() * 12.0f) / rate;

		top[0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
		top[1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
		top[2] = r_newrefdef.vieworg[2] + (WX.storm ? 2600 + frand() * 900 : 4200 + frand() * 1500); /* a distant storm: low over the horizon */
		VectorCopy(top, bottom);
		bottom[0] += (frand() * 2 - 1) * 900;
		bottom[1] += (frand() * 2 - 1) * 900;
		/* down to the horizon on a map's own rain; high in the clouds where the rain was added (jpn2: the towers
		   painted on the sky stay clear) */
		bottom[2] = r_newrefdef.vieworg[2] + 300 + frand() * 400;

		if (zoned)
		{
			/* far out, from high in the clouds down behind the skyline (the bolt shader keeps it on the open sky) */
			te *= (float)M_PI / 180.0f;
			be *= (float)M_PI / 180.0f;
			dist = 9000 + frand() * 2000;
			az = zyaw * (float)M_PI / 180.0f;
			top[0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
			top[1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
			top[2] = r_newrefdef.vieworg[2] + tanf(te) * dist;
			az += drift * (float)M_PI / 180.0f;
			bottom[0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
			bottom[1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
			bottom[2] = r_newrefdef.vieworg[2] + tanf(be) * dist;
		}

		WX.nbolt = 0;
		/* (no open column found: the strike stays in the clouds, only its light and thunder come) */
		if (zoned || !WX.forced)
		{
			BoltSegment(top, bottom, zoned ? 700.0f * dist / 6000.0f : 700.0f, 8, 3);
		}
		/* the light of the world shaders comes from the upper part of the bolt; kilometres away it arrives in
		   parallel: one direction and one shadow map for the whole strike */
		for (i = 0; i < 3; i++)
		{
			WX.boltpos[i] = top[i] * 0.6f + bottom[i] * 0.4f;
		}
		VectorSubtract(WX.boltpos, r_newrefdef.vieworg, WX.ldir);
		VectorNormalize(WX.ldir);
		WX.shneed = true;
		R_Printf(PRINT_DEVELOPER, "lightning: strike towards (%.2f %.2f %.2f) from (%.0f %.0f %.0f)\n", WX.ldir[0], WX.ldir[1],
			WX.ldir[2], r_newrefdef.vieworg[0], r_newrefdef.vieworg[1], r_newrefdef.vieworg[2]);

		/* the client plays the thunder (cl_view.c): strike number and distance */
		{
			static int seq;
			char buf[64];

			Com_sprintf(buf, sizeof(buf), "%d %.0f", ++seq, dist);
			ri.Cvar_Set("r_om_lightning_strike", buf);
		}
	}
}

static void WXExtraGeometry(void);
static float *wxextra; /* (defined with WXExtraGeometry below) */
static int wxnextra;

/* the strike's shadow map: the static world (and the brush entities, glass) seen along the direction towards the
   channel, orthographic over 4096 units around the eye; made once per strike (about a millisecond) */
static void
WXLightningShadow(void)
{
	static const GLenum none[1] = {GL_NONE};
	const float half = 2048.0f;
	float *m = WX.shvp, k, zmin, zmax, cx, cy, oldrange[2];
	vec3_t X, Y, Z, ref = {0, 0, 1};
	GLint fbo = 0, vp[4], oldfunc;

	WX.shneed = false;

	if (!WX.shtex)
	{
		glGenTextures(1, &WX.shtex);
		GL3_SelectTMU(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, WX.shtex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 2048, 2048, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		gl3state.currenttexture = WX.shtex;
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
		glGenFramebuffers(1, &WX.shfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, WX.shfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, WX.shtex, 0);
		glDrawBuffers(1, none);
		glReadBuffer(GL_NONE);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, fbo);
			glDeleteFramebuffers(1, &WX.shfbo);
			glDeleteTextures(1, &WX.shtex);
			WX.shfbo = WX.shtex = 0;
			return;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	}

	/* light space: Z towards the channel */
	VectorCopy(WX.ldir, Z);
	if (fabsf(Z[2]) > 0.99f)
	{
		VectorSet(ref, 1, 0, 0);
	}
	CrossProduct(ref, Z, X);
	VectorNormalize(X);
	CrossProduct(Z, X, Y);
	cx = DotProduct(r_newrefdef.vieworg, X);
	cy = DotProduct(r_newrefdef.vieworg, Y);
	zmax = DotProduct(r_newrefdef.vieworg, Z) + 6000.0f;
	zmin = DotProduct(r_newrefdef.vieworg, Z) - 3000.0f;
	k = -2.0f / (zmax - zmin);
	memset(m, 0, 16 * sizeof(float));
	m[0] = X[0] / half;
	m[4] = X[1] / half;
	m[8] = X[2] / half;
	m[12] = -cx / half;
	m[1] = Y[0] / half;
	m[5] = Y[1] / half;
	m[9] = Y[2] / half;
	m[13] = -cy / half;
	m[2] = Z[0] * k;
	m[6] = Z[1] * k;
	m[10] = Z[2] * k;
	m[14] = 2.0f * zmax / (zmax - zmin) - 1.0f;
	m[15] = 1;

	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
	glGetIntegerv(GL_VIEWPORT, vp);
	glGetIntegerv(GL_DEPTH_FUNC, &oldfunc);
	glGetFloatv(GL_DEPTH_RANGE, oldrange);
	glBindFramebuffer(GL_FRAMEBUFFER, WX.shfbo);
	glViewport(0, 0, 2048, 2048);
	glDepthRange(0, 1);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	{
		float one = 1.0f;

		glClearBufferfv(GL_DEPTH, 0, &one);
	}
	WXExtraGeometry();
	GL3_CSM_DrawDepth(m, wxextra, wxnextra, true);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(vp[0], vp[1], vp[2], vp[3]);
	glDepthFunc(oldfunc);
	glDepthRange(oldrange[0], oldrange[1]);
	WX.shvalid = true;
}

/* every frame before the world: lightning timeline, the sky tint */

void
GL3_Post_WeatherFrame(void)
{
	GLuint p = gl3state.si3Dsky.shaderProgram;
	GLint loc;
	float tint = 1, add = 0;

	WX.active = WeatherWanted();

	if (WX.active && (WX.rain || WX.storm))
	{
		float bolt[4], col[4] = {0.72f, 0.8f, 1.0f, 0};

		LightningThink();
		/* the sky of a rainy map is darker; a distant storm and rain added to a map (r_om_rain_maps) leave it as it
		   is. The lightning no longer flashes the whole sky (it washed out the painted towers of jpn2's sky): its
		   light falls only where the channel is seen (the strike's shadow map, world shaders) */
		tint = (WX.rain && !WX.forced) ? Q_max(0.05f, Q_min(r_om_rain_sky->value, 1.0f)) : 1.0f;
		add = 0;

		/* at the first frame of a stormy map: the sky mask (sky images read back), the extra caster geometry and
		   the strike's shadow target are made now, not at the first strike (a 30-40 ms hitch on arm1 and jpn2) */
		{
			if (WX.warm != gl3_worldmodel)
			{
				vec3_t keep;

				WX.warm = gl3_worldmodel;
				WXSkyMask();
				VectorCopy(WX.ldir, keep);
				VectorSet(WX.ldir, 0, 0, 1);
				WXLightningShadow();
				VectorCopy(keep, WX.ldir);
				WX.shvalid = false;
			}
		}

		if (WX.shneed)
		{
			WXLightningShadow();
		}

		VectorCopy(WX.ldir, bolt);
		bolt[3] = (WX.occvalid && WX.shvalid) ? LightningFlash() * (WX.rain ? 2.2f : 0.8f) : 0;
		/* r_om_lightning_test 1 (a test aid): the last strike's light stays on at full strength */
		{
			static cvar_t *test;

			if (!test)
			{
				test = ri.Cvar_Get("r_om_lightning_test", "0", 0);
			}
			if (test->value && WX.occvalid && WX.shvalid)
			{
				bolt[3] = WX.rain ? 2.2f : 0.8f;
				col[3] = test->value; /* 2: the direct light only (red), 3: the light from above only (green) */
			}
		}
		GL3_SoF_LightningUniforms(bolt, col, WX.occvalid ? WX.occvp : NULL, WX.occvalid ? WX.occtex : 0);
		GL3_SoF_LightningShadow(WX.shvp, WX.shvalid ? WX.shtex : 0);
	}
	else
	{
		static const float none[4] = {0, 0, 0, 0};

		GL3_SoF_LightningUniforms(none, none, NULL, 0);
	}

	/* the war (r_om_war on the aa maps): a distant explosion every 3..9 s; the client plays its boom
	   (r_om_war_boom "number distance", cl_view.c); the sky glows orange for a moment */
	{
		float warr = 0, warg = 0;

		if (WX.active && WX.aa && r_om_war && r_om_war->value)
		{
			float now = r_newrefdef.time;
			int i;

			if (WX.nextexp <= 0 || WX.nextexp - now > 60)
			{
				WX.nextexp = now + 1.0f + frand() * 3.0f;
			}

			if (now >= WX.nextexp)
			{
				float az = frand() * 2 * (float)M_PI, dist = 4500 + frand() * 4000;
				float *e = WX.exps[WX.expcur];
				static int seq;
				char buf[64];

				e[0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
				e[1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
				e[2] = r_newrefdef.vieworg[2] - 250 + frand() * 150;
				e[3] = now;
				WX.expcur = (WX.expcur + 1) % 6;
				WX.nextexp = now + (3.0f + frand() * 6.0f) / Q_max(r_om_war->value, 0.1f);
				Com_sprintf(buf, sizeof(buf), "%d %.0f", ++seq, dist);
				ri.Cvar_Set("r_om_war_boom", buf);
			}

			for (i = 0; i < 6; i++)
			{
				float age = now - WX.exps[i][3];

				if (WX.exps[i][3] > 0 && age >= 0 && age < 2)
				{
					float k = expf(-age * 2.5f) * 0.25f;

					warr += k;
					warg += k * 0.45f;
				}
			}
		}

		if (p && (loc = GL3_UniformLoc(p, "omSkyTint")) != -1)
		{
			GL3_UseProgram(p);
			glUniform4f(loc, tint * (0.95f + add) + warr, tint * (0.97f + add) + warg, tint + add, 0);
		}

		/* E18: the clouds lit by the strike, in the sky shader itself (only the sky's own pixels, the open sky told
		   from the towers painted on it by its colour) */
		if (p && (loc = GL3_UniformLoc(p, "omSkyBolt")) != -1)
		{
			float f = 0;

			if (WX.active && (WX.rain || WX.storm) && r_om_lightning_sky && (r_om_lightning_sky->value > 0))
			{
				f = LightningFlash() * Q_min(r_om_lightning_sky->value, 4.0f);

				if (f > 0)
				{
					WXSkyMask();

					/* GLES reads no sky back: without the sky's colour the towers painted on jpn2's sky would light up
					   with it, so such a sky keeps its old look there */
					if (WX.forced && !WX.skyref[3])
					{
						f = 0;
					}
				}
			}

			GL3_UseProgram(p);
			glUniform4f(loc, WX.ldir[0], WX.ldir[1], WX.ldir[2], f);
			glUniform4fv(GL3_UniformLoc(p, "omSkyRef"), 1, WX.skyref);
		}
	}

	/* r_om_ssr: the world shaders write the material target; wet ground needs the top-down map */
	{
		qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);
		float ssr[4] = {0, 0, 0, 0};

		if (SSRWanted() && !nv)
		{
			ssr[0] = 1;
			ssr[1] = (WX.active && WX.rain && WX.occvalid) ? Q_max(0.0f, Q_min(r_om_ssr_wet->value, 1.0f)) : 0;
			ssr[2] = Q_max(0.0f, r_om_ssr_glint->value);
			ssr[3] = Q_max(0.0f, Q_min(r_om_ssr_damp->value, 1.0f));
		}

		GL3_SoF_SSRUniforms(ssr);
	}
}

/* r_om_rain drops: streaks that fall through two layers around the eye (near and dense, far and thin, ending well
   before the distant towers). Each refracts what lies behind it (the last frame's colour, shifted across the streak),
   takes the light of its surroundings (a blurred level of that colour: bright drops by the lamps, nearly invisible in
   the dark) and fades softly where it meets the world (depth) */
static const char *wx_rain_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform float time;\n"
	"uniform vec4 params;\n"   /* box size, box height, fall speed, streak length (s) */
	"uniform vec4 layer;\n"    /* near fade from, to; far fade from, to (units) */
	"uniform sampler2D occ;\n"
	"uniform sampler2D skyc;\n"
	"uniform vec4 skycb;\n"
	"bool SkyOpen(vec3 p) { if (skycb.z <= 0.0) return true; vec2 u = (p.xy - skycb.xy) * skycb.zw; if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return false; vec2 r = texture(skyc, u).rg; return p.z >= r.x && p.z <= r.y; }\n"
	"uniform mat4 occvp;\n"
	"out float vA;\n"
	"out float vT;\n"
	"out float vS;\n"
	"out float vD;\n"
	"float H(float n) { return fract(sin(n) * 43758.5453); }\n"
	"void main()\n"
	"{\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	float f = float(id);\n"
	"	float B = params.x, Hh = params.y, v = params.z * (0.85 + 0.3 * H(f * 3.7));\n"
	"	vec3 p;\n"
	"	p.x = eye.x + (fract((H(f * 1.13) * B - eye.x) / B) - 0.5) * B;\n"
	"	p.y = eye.y + (fract((H(f * 2.71) * B - eye.y) / B) - 0.5) * B;\n"
	"	p.z = eye.z - Hh * 0.45 + fract((H(f * 5.3) * Hh - time * v - eye.z) / Hh) * Hh;\n"
	"	vec3 vel = vec3(25.0, 12.0, -v);\n"
	"	vec3 q = p - vel * params.w;\n"   /* tail above the head */
	/* open sky above the drop? (above the first surface seen from the top) */
	"	vec4 oc = occvp * vec4(p, 1.0);\n"
	"	vec2 ou = oc.xy * 0.5 + 0.5;\n"
	"	float od = texture(occ, ou).r;\n"
	"	bool open = any(lessThan(ou, vec2(0.0))) || any(greaterThan(ou, vec2(1.0))) || (oc.z * 0.5 + 0.5 <= od + 0.0002);\n"
	"	open = open && SkyOpen(p);\n"
	"	float dist = length(p - eye);\n"
	"	vA = open ? smoothstep(layer.x, layer.y, dist) * (1.0 - smoothstep(layer.z, layer.w, dist)) : 0.0;\n"
	"	vec3 a = (c == 0 || c == 1 || c == 4) ? q : p;\n"
	"	vec3 side = normalize(cross(p - q, a - eye)) * (0.18 + dist * 0.0011);\n"
	"	bool right = (c == 1 || c == 2 || c == 5);\n"
	"	a += right ? side : -side;\n"
	"	vT = (c == 0 || c == 1 || c == 4) ? 0.0 : 1.0;\n"
	"	vS = right ? 1.0 : -1.0;\n"
	"	gl_Position = vA > 0.0 ? vp * vec4(a, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);\n"
	"	vD = gl_Position.w;\n"
	"}\n";

static const char *wx_rain_fs =
	"uniform vec4 color;\n"      /* tint (+ the lightning), opacity */
	"uniform sampler2D scenecol;\n" /* the last frame, half size, mipmapped (r_om_ssr keeps it) */
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"       /* the view in the depth texture */
	"uniform vec4 proj;\n"       /* projection C, D; depth range min, max */
	"uniform vec4 view;\n"       /* viewport x, y, w, h (pixels) */
	"uniform float refr;\n"      /* 1: the last frame's colour is there (refraction and the light around) */
	"in float vA;\n"
	"in float vT;\n"
	"in float vS;\n"
	"in float vD;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec2 vuv = (gl_FragCoord.xy - view.xy) / view.zw;\n"
	"	float z = texture(depthtex, rect.xy + vuv * rect.zw).r;\n"
	"	float sd = proj.y / ((z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0 + proj.x);\n"
	"	float soft = clamp((sd - vD) / 24.0, 0.0, 1.0);\n"
	/* a round streak: thick in the middle, a bright head, a long thinning tail */
	"	float edge = 1.0 - vS * vS;\n"
	"	float body = smoothstep(0.0, 0.45, vT) * (1.0 - smoothstep(0.9, 1.0, vT));\n"
	"	float a = vA * edge * body * soft * color.a;\n"
	"	if (a <= 0.003) discard;\n"
	"	vec3 c = color.rgb;\n"
	"	if (refr > 0.5)\n"
	"	{\n"
	"		vec3 behind = textureLod(scenecol, clamp(vuv + vec2(vS * 0.0045, -0.002), 0.0, 1.0), 0.5).rgb;\n"
	"		vec3 amb = textureLod(scenecol, vuv, 4.5).rgb;\n"
	/* the last frame already holds the drops: its gain must stay under 1 or the loop runs away - where the far drops
	   cover a dark sky almost whole the old 1.3 + 1.1 raised it frame by frame to a white wall (arm1, also mirrored in
	   the wet street). A drop passes the light behind it bent (0.7) and gathers the light around (0.25); its own sheen (the
	   rain colour, not fed back) keeps it visible */
	"		c = behind * 0.7 + amb * 0.25 + c * 0.25;\n"
	"	}\n"
	"	outColor = vec4(c, a);\n"
	"}\n";


static const char *wx_splash_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform float time;\n"
	"uniform vec4 params;\n"   /* area size, life (s), size, - */
	"uniform sampler2D occ;\n"
	"uniform mat4 occvp;\n"
	"uniform mat4 occinv;\n"
	"uniform sampler2D skyc;\n"
	"uniform vec4 skycb;\n"
	"bool SkyOpen(vec3 p) { if (skycb.z <= 0.0) return true; vec2 u = (p.xy - skycb.xy) * skycb.zw; if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return false; vec2 r = texture(skyc, u).rg; return p.z >= r.x && p.z <= r.y; }\n"
	"out vec2 vUV;\n"
	"out float vPh;\n"
	"float H(float n) { return fract(sin(n) * 43758.5453); }\n"
	"void main()\n"
	"{\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	float f = float(id);\n"
	"	float ph = fract(H(f * 7.1) + time / params.y);\n"
	"	float cyc = floor(H(f * 7.1) + time / params.y);\n"
	"	float B = params.x;\n"
	"	vec2 xy = eye.xy + (vec2(H(f * 1.3 + cyc * 17.0), H(f * 2.9 + cyc * 31.0)) - 0.5) * B;\n"
	"	vec4 oc = occvp * vec4(xy, eye.z, 1.0);\n"
	"	vec2 ou = oc.xy * 0.5 + 0.5;\n"
	/* the highest surface under the whole ring, and only on even ground: a ring at the height of one texel lay
	   below a recessed ceiling panel next to it and showed inside a room (arm1) */
	"	float t = 2.0 / 1024.0;\n"
	"	float d0 = texture(occ, ou).r;\n"
	"	float d1 = texture(occ, ou + vec2(t, 0.0)).r, d2 = texture(occ, ou - vec2(t, 0.0)).r;\n"
	"	float d3 = texture(occ, ou + vec2(0.0, t)).r, d4 = texture(occ, ou - vec2(0.0, t)).r;\n"
	"	float od = min(d0, min(min(d1, d2), min(d3, d4)));\n"
	"	float spread = max(d0, max(max(d1, d2), max(d3, d4))) - od;\n"
	"	vec4 w = occinv * vec4(oc.xy, od * 2.0 - 1.0, 1.0);\n"
	"	float z = w.z / w.w + 0.6;\n"
	"	vec2 cr = vec2((c == 1 || c == 2 || c == 5) ? 1.0 : -1.0, (c == 2 || c == 4 || c == 5) ? 1.0 : -1.0);\n"
	"	float s = params.z * (0.4 + ph);\n"
	"	vUV = cr;\n"
	"	vPh = ph;\n"
	"	bool ok = od < 0.999 && abs(z - eye.z) < 400.0 && spread < 0.0003;\n"
	"	ok = ok && SkyOpen(vec3(xy, z + 1.0));\n"
	"	gl_Position = ok ? vp * vec4(xy + cr * s, z, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);\n"
	"}\n";

static const char *wx_splash_fs =
	"uniform vec4 color;\n"
	"in vec2 vUV;\n"
	"in float vPh;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float r = length(vUV);\n"
	"	float ring = smoothstep(0.7, 0.88, r) * (1.0 - smoothstep(0.88, 1.0, r));\n"
	"	float a = ring * (1.0 - vPh) * color.a;\n"
	"	if (a <= 0.003) discard;\n"
	"	outColor = vec4(color.rgb, a);\n"
	"}\n";

static const char *wx_bolt_vs =
	"uniform mat4 vp;\n"
	"in vec3 position;\n"
	"in vec2 texCoord;\n"
	"out float vE;\n"
	"out vec3 vW;\n"
	"void main()\n"
	"{\n"
	"	vE = texCoord.x;\n"
	"	vW = position;\n"
	"	gl_Position = vp * vec4(position, 1.0);\n"
	"}\n";

/* the channel only over the open sky: wherever the view shows anything of the world (a tower, a sign, the edge of a
   roof) it stays behind it, however far the world reaches; and the towers painted on the sky box (jpn2: the whole
   street beyond the map) hide it as well (WXSkyMask) */
static const char *wx_bolt_fs =
	"uniform vec4 color;\n"
	"uniform sampler2D depthtex;\n"
	"uniform sampler2D skymask;\n" /* clear sky by direction: yaw across, elevation 0..90 up */
	"uniform vec3 eye;\n"
	"uniform vec4 rect;\n"     /* the view in the depth texture */
	"uniform vec4 view;\n"     /* viewport x, y, w, h (pixels) */
	"uniform vec4 proj;\n"     /* projection C, D; depth range min, max */
	"in float vE;\n"
	"in vec3 vW;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmis;\n"
	"void main()\n"
	"{\n"
	"	vec2 vuv = (gl_FragCoord.xy - view.xy) / view.zw;\n"
	"	float z = texture(depthtex, rect.xy + vuv * rect.zw).r;\n"
	/* the sky box lies 37800 units out (gl3_warp.c), the world well inside it */
	"	float d = proj.y / ((z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0 + proj.x);\n"
	"	if (d < 30000.0)\n"
	"		discard;\n"
	"	vec3 dir = normalize(vW - eye);\n"
	"	if (dir.z <= 0.0)\n"
	"		discard;\n"
	"	float clear = texture(skymask, vec2(atan(dir.y, dir.x) * 0.15915494 + 0.5, asin(dir.z) * 0.63661977)).r;\n"
	"	if (clear < 0.5)\n"
	"		discard;\n"
	"	float core = 1.0 - abs(vE);\n"
	"	float a = pow(core, 2.0) * color.a;\n"
	"	outColor = vec4(color.rgb * a, 1.0);\n"
	"	outEmis = vec4(color.rgb * a, 1.0);\n"
	"}\n";

/* E18: the glare of the lit clouds. A full-view pass over the pixels of the sky box (as the bolt), into the emissive
   target only: a soft lobe around the channel whose bloom (and lens ghosts) is the glow in the eyes. The direction of
   the pixel from the view's axes; the towers painted on the sky (WXSkyMask) take less of it. The clouds themselves
   light up in the sky shader (omSkyBolt): a pass over the sky's depth also lit the alpha-blended signs, which write
   no depth */
static const char *wx_flash_fs =
	"uniform sampler2D depthtex;\n"
	"uniform sampler2D skymask;\n"
	"uniform vec4 proj;\n"      /* projection C, D; depth range min, max */
	"uniform vec3 fwd;\n"
	"uniform vec3 rgt;\n"
	"uniform vec3 upv;\n"
	"uniform vec2 tanxy;\n"     /* tangents of the half angles of the view */
	"uniform vec3 bdir;\n"      /* towards the channel */
	"uniform vec4 params;\n"    /* x flash 0..1 x strength, z glare */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmis;\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float d = proj.y / ((z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0 + proj.x);\n"
	"	if (d < 30000.0)\n"
	"		discard;\n"
	"	vec2 n = vuv * 2.0 - 1.0;\n"
	"	vec3 dir = normalize(fwd + n.x * tanxy.x * rgt + n.y * tanxy.y * upv);\n"
	"	float clear = (dir.z > 0.0) ? texture(skymask, vec2(atan(dir.y, dir.x) * 0.15915494 + 0.5,\n"
	"		asin(dir.z) * 0.63661977)).r : 0.0;\n"
	"	float c = dot(dir, bdir);\n"
	"	float lobe = exp((c - 1.0) * 5.0);\n"           /* half at about 34 degrees */
	"	float core = exp((c - 1.0) * 60.0);\n"          /* the cloud right around the channel */
	"	float f = params.x;\n"
	/* the mask of the open sky is coarse (1.4 degrees a texel, eroded): only a soft weight, the multiply follows the
	   sky's own picture, so the dark towers painted on it stay dark and their edges sharp */
	"	float open = mix(0.3, 1.0, clear);\n"
	"	vec3 cool = vec3(0.72, 0.8, 1.0);\n"
	"	outColor = vec4(0.0);\n"
	"	outEmis = vec4(cool * f * (0.12 * lobe + 0.8 * core + 0.015) * open * params.z, 1.0);\n"
	"}\n";

/* anti-aircraft fire in the sky: up to eight guns far beyond the map fire bursts of tracers that climb, slow and
   bend down; some end in a flak burst. All from gl_VertexID, 6 vertices per tracer, 40 tracers per gun; the
   world in front hides them by depth (like the lightning bolt) */
static const char *wx_aa_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform float time;\n"
	"uniform vec4 guns[8];\n"   /* position, seed (0 = no gun) */
	"uniform vec4 params;\n"    /* tracer interval (s), muzzle speed, brightness, - */
	"out vec2 vUV;\n"
	"out vec3 vCol;\n"
	"out float vA;\n"
	"out float vK;\n"
	"float H(float n) { return fract(sin(n) * 43758.5453); }\n"
	"void main()\n"
	"{\n"
	"	const int PER = 40;\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	int g = id / PER, k = id - g * PER;\n"
	"	vec4 gun = guns[min(g, 7)];\n"
	"	vec2 cr = vec2((c == 1 || c == 2 || c == 5) ? 1.0 : -1.0, (c == 2 || c == 4 || c == 5) ? 1.0 : -1.0);\n"
	"	vUV = cr;\n"
	"	gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
	"	vA = 0.0; vK = 0.0; vCol = vec3(0.0);\n"
	"	if (gun.w <= 0.0) return;\n"
	"	float s = gun.w, dt = params.x * (0.8 + 0.4 * H(s * 3.1));\n"
	"	float slot = floor(time / dt) - float(k);\n"
	"	float ts = slot * dt, age = time - ts;\n"
	/* bursts: each gun fires in its own rhythm (on 45..70 % of a 3..8 s period) */
	"	float per = 3.0 + 5.0 * H(s * 7.7);\n"
	"	if (fract(ts / per + H(s * 1.9)) > 0.45 + 0.25 * H(s * 5.3)) return;\n"
	/* the barrel sweeps slowly; every round leaves with a little scatter */
	"	float yaw = H(s * 2.3) * 6.2832 + 0.7 * sin(ts * (0.2 + 0.3 * H(s * 4.1)) + s * 9.0);\n"
	"	float pitch = radians(48.0 + 22.0 * sin(ts * (0.3 + 0.2 * H(s * 8.3)) + s * 3.0));\n"
	"	yaw += (H(slot * 13.17 + s) - 0.5) * 0.04;\n"
	"	pitch += (H(slot * 7.31 + s) - 0.5) * 0.04;\n"
	"	vec3 dir = vec3(cos(pitch) * cos(yaw), cos(pitch) * sin(yaw), sin(pitch));\n"
	"	float life = 2.4 + 0.8 * H(slot * 3.7 + s);\n"
	"	bool flak = H(slot * 5.9 + s * 1.3) < 0.18;\n"
	"	float v = params.y;\n"
	"	vec3 grav = vec3(0.0, 0.0, -260.0);\n"
	"	if (age > life + (flak ? 0.7 : 0.0)) return;\n"
	"	vec3 col = H(s * 6.1) < 0.3 ? vec3(0.45, 1.0, 0.35) : (H(s * 6.1) < 0.6 ? vec3(1.0, 0.3, 0.12) : vec3(1.0, 0.62, 0.2));\n"
	"	if (age > life)\n"
	"	{\n"
	/* the flak burst where the round ends: a ball of light that grows and fades */
	"		float ta = age - life;\n"
	"		vec3 p = gun.xyz + dir * v * life + 0.5 * grav * life * life;\n"
	"		vec3 to = normalize(p - eye);\n"
	"		vec3 r = normalize(cross(to, vec3(0.0, 0.0, 1.0)));\n"
	"		vec3 u = cross(r, to);\n"
	"		float sz = (60.0 + 260.0 * sqrt(ta / 0.7)) * (1.0 + length(p - eye) * 0.0002);\n"
	"		vA = (1.0 - ta / 0.7) * (ta < 0.06 ? 1.6 : 1.0);\n"
	"		vK = 1.0;\n"
	"		vCol = mix(vec3(1.0, 0.95, 0.8), vec3(1.0, 0.5, 0.15), clamp(ta * 3.0, 0.0, 1.0));\n"
	"		gl_Position = vp * vec4(p + (r * cr.x + u * cr.y) * sz, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	vec3 vel = dir * v + grav * age;\n"
	"	vec3 head = gun.xyz + dir * v * age + 0.5 * grav * age * age;\n"
	"	vec3 tail = head - normalize(vel) * (90.0 + 0.06 * length(vel));\n"
	"	vec3 a = (c == 0 || c == 1 || c == 4) ? tail : head;\n"
	"	float dist = length(a - eye);\n"
	"	vec3 side = normalize(cross(head - tail, a - eye)) * (4.0 + dist * 0.0028);\n"
	"	a += (c == 1 || c == 2 || c == 5) ? side : -side;\n"
	"	vA = smoothstep(0.0, 0.08, age) * (1.0 - smoothstep(life - 0.7, life, age)) * (0.75 + 0.25 * sin(age * 40.0 + s));\n"
	"	vCol = col;\n"
	"	gl_Position = vp * vec4(a, 1.0);\n"
	"}\n";

static const char *wx_aa_fs =
	"uniform vec4 params;\n"
	"in vec2 vUV;\n"
	"in vec3 vCol;\n"
	"in float vA;\n"
	"in float vK;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmis;\n"
	"void main()\n"
	"{\n"
	"	float a;\n"
	"	vec3 c = vCol;\n"
	"	if (vK > 0.5)\n"
	"	{\n"
	"		float r = length(vUV);\n"
	"		a = pow(max(1.0 - r, 0.0), 2.0) * vA * 0.9;\n"
	"	}\n"
	"	else\n"
	"	{\n"
	/* a hot white core along the streak, the colour around it, brighter at the head */
	"		float w = 1.0 - abs(vUV.x);\n"
	"		a = pow(w, 1.5) * vA * mix(0.35, 1.0, vUV.y * 0.5 + 0.5);\n"
	"		c = mix(vCol, vec3(1.0, 0.95, 0.85), pow(w, 6.0));\n"
	"	}\n"
	"	if (a <= 0.003) discard;\n"
	"	outColor = vec4(c * a * params.z, 1.0);\n"
	"	outEmis = vec4(c * a * params.z * 0.8, 1.0);\n"
	"}\n";

/* snowfall: flakes in world-fixed cells wrapped around the eye, falling slowly, each swaying on its own and all
   carried by the wind (its drift integrated on the CPU, so gusts push the whole fall sideways); only above the
   first surface of the top-down map, like the rain */
static const char *wx_snow_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform float time;\n"
	"uniform vec4 params;\n"   /* box size, box height, fall speed, flake size */
	"uniform vec4 wind;\n"     /* drift x, y (units), wind x, y (units/s) */
	"uniform float pxsize;\n"  /* one pixel in world units at distance 1 */
	"uniform vec4 layer;\n"    /* fade in from x to y (where the nearer layer ends), seed, - */
	"uniform sampler2D occ;\n"
	"uniform sampler2D skyc;\n"
	"uniform vec4 skycb;\n"
	"bool SkyOpen(vec3 p) { if (skycb.z <= 0.0) return true; vec2 u = (p.xy - skycb.xy) * skycb.zw; if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return false; vec2 r = texture(skyc, u).rg; return p.z >= r.x && p.z <= r.y; }\n"
	"uniform mat4 occvp;\n"
	"out vec2 vUV;\n"
	"out float vA;\n"
	"uint Hu(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }\n"
	"float H(float n) { return float(Hu(uint(gl_VertexID / 6) * 977u + uint(n * 16.0) + uint(layer.z) * 7919u)) / 4294967295.0; }\n"
	"void main()\n"
	"{\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	float f = float(id);\n"
	"	float B = params.x, Hh = params.y, v = params.z * (0.7 + 0.6 * H(f * 3.7));\n"
	/* lighter flakes drift more */
	"	float drift = 0.7 + 0.6 * H(f * 9.1);\n"
	"	vec3 p;\n"
	"	p.x = eye.x + (fract((H(f * 1.13) * B + wind.x * drift - eye.x) / B) - 0.5) * B;\n"
	"	p.y = eye.y + (fract((H(f * 2.71) * B + wind.y * drift - eye.y) / B) - 0.5) * B;\n"
	"	p.z = eye.z - Hh * 0.45 + fract((H(f * 5.3) * Hh - time * v - eye.z) / Hh) * Hh;\n"
	"	float ph = H(f * 4.3) * 6.2832, fr = 0.6 + 0.9 * H(f * 6.7);\n"
	"	p.x += sin(time * fr + ph) * 9.0;\n"
	"	p.y += cos(time * fr * 0.8 + ph * 1.3) * 9.0;\n"
	"	vec4 oc = occvp * vec4(p, 1.0);\n"
	"	vec2 ou = oc.xy * 0.5 + 0.5;\n"
	"	float od = texture(occ, ou).r;\n"
	"	bool open = any(lessThan(ou, vec2(0.0))) || any(greaterThan(ou, vec2(1.0))) || (oc.z * 0.5 + 0.5 <= od + 0.0002);\n"
	"	open = open && SkyOpen(p);\n"
	"	float dist = length(p - eye);\n"
	/* nothing right in front of the eye (flakes there were blots flying into the face) */
	"	vA = open ? (1.0 - smoothstep(B * 0.35, B * 0.5, dist)) * smoothstep(layer.x, layer.y, dist) : 0.0;\n"
	"	vec2 cr = vec2((c == 1 || c == 2 || c == 5) ? 1.0 : -1.0, (c == 2 || c == 4 || c == 5) ? 1.0 : -1.0);\n"
	"	vUV = cr;\n"
	"	vec3 to = normalize(p - eye);\n"
	"	vec3 r = normalize(cross(to, vec3(0.0, 0.0, 1.0)));\n"
	"	vec3 u = cross(r, to);\n"
	/* a real flake is small: its world size, kept between 1 and 2.5 pixels on the screen */
	"	float s = clamp(params.w * (0.6 + 0.8 * H(f * 8.3)), dist * pxsize * 0.8, dist * pxsize * 1.6);\n"
	"	gl_Position = vA > 0.0 ? vp * vec4(p + (r * cr.x + u * cr.y) * s, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);\n"
	"}\n";

static const char *wx_snow_fs =
	"uniform vec4 color;\n"
	"in vec2 vUV;\n"
	"in float vA;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float r = length(vUV);\n"
	"	float a = (1.0 - smoothstep(0.35, 1.0, r)) * vA * color.a;\n"
	"	if (a <= 0.003) discard;\n"
	"	outColor = vec4(color.rgb * mix(1.0, 0.82, smoothstep(0.2, 0.9, r)), a);\n"
	"}\n";

/* war glows, additive: six distant explosions (a fireball that swells and cools) and four fires on the ground
   (a flickering glow); camera-facing quads from gl_VertexID */
static const char *wx_war_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform float time;\n"
	"uniform vec4 exps[6];\n"    /* position, start time (0 = none) */
	"uniform vec4 fires[4];\n"   /* position, seed (0 = none) */
	"out vec2 vUV;\n"
	"out vec3 vCol;\n"
	"out float vA;\n"
	"void main()\n"
	"{\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	vec2 cr = vec2((c == 1 || c == 2 || c == 5) ? 1.0 : -1.0, (c == 2 || c == 4 || c == 5) ? 1.0 : -1.0);\n"
	"	vUV = cr;\n"
	"	vA = 0.0; vCol = vec3(0.0);\n"
	"	gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
	"	vec3 p; float sz;\n"
	"	if (id < 6)\n"
	"	{\n"
	"		vec4 e = exps[id];\n"
	"		float age = time - e.w;\n"
	"		if (e.w <= 0.0 || age < 0.0 || age > 3.0) return;\n"
	"		sz = 520.0 * (0.35 + 0.65 * smoothstep(0.0, 0.35, age));\n"
	"		vA = (age < 0.1 ? 1.8 : 1.0) * exp(-age * 1.6);\n"
	"		vCol = mix(vec3(1.0, 0.92, 0.7), vec3(1.0, 0.35, 0.08), smoothstep(0.05, 0.9, age));\n"
	"		p = e.xyz + vec3(0.0, 0.0, sz * 0.5);\n"
	"	}\n"
	"	else\n"
	"	{\n"
	"		vec4 fi = fires[id - 6];\n"
	"		if (fi.w <= 0.0) return;\n"
	"		float fl = 0.75 + 0.15 * sin(time * 7.3 + fi.w) + 0.1 * sin(time * 13.1 + fi.w * 2.0);\n"
	"		sz = 380.0 * fl;\n"
	"		vA = 0.55 * fl;\n"
	"		vCol = vec3(1.0, 0.45, 0.12);\n"
	"		p = fi.xyz + vec3(0.0, 0.0, 120.0);\n"
	"	}\n"
	"	vec3 to = normalize(p - eye);\n"
	"	vec3 r = normalize(cross(to, vec3(0.0, 0.0, 1.0)));\n"
	"	vec3 u = cross(r, to);\n"
	"	gl_Position = vp * vec4(p + (r * cr.x + u * cr.y) * sz, 1.0);\n"
	"}\n";

static const char *wx_war_fs =
	"in vec2 vUV;\n"
	"in vec3 vCol;\n"
	"in float vA;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmis;\n"
	"void main()\n"
	"{\n"
	"	float a = pow(max(1.0 - length(vUV), 0.0), 2.2) * vA;\n"
	"	if (a <= 0.003) discard;\n"
	"	outColor = vec4(vCol * a, 1.0);\n"
	"	outEmis = vec4(vCol * a * 0.9, 1.0);\n"
	"}\n";

/* smoke columns over the fires: an upright quad turned to the eye, widening upwards and bent by the wind; the
   fragment shader rolls fractal noise upwards (the smoke climbs), the foot lit orange by the fire */
static const char *wx_smoke_vs =
	"uniform mat4 vp;\n"
	"uniform vec3 eye;\n"
	"uniform vec4 fires[4];\n"
	"uniform vec2 wind;\n"       /* direction of the bend (units at the top) */
	"out vec2 vUV;\n"
	"out float vSeed;\n"
	"void main()\n"
	"{\n"
	"	int id = gl_VertexID / 6, c = gl_VertexID - id * 6;\n"
	"	vec4 fi = fires[id];\n"
	"	vec2 cr = vec2((c == 1 || c == 2 || c == 5) ? 1.0 : -1.0, (c == 2 || c == 4 || c == 5) ? 1.0 : 0.0);\n"
	"	vUV = cr;\n"
	"	vSeed = fi.w;\n"
	"	if (fi.w <= 0.0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }\n"
	"	float hgt = 2600.0 + 600.0 * fract(fi.w * 0.37);\n"
	"	vec3 base = fi.xyz + vec3(wind * cr.y * cr.y, hgt * cr.y);\n"
	"	vec3 to = base - eye; to.z = 0.0;\n"
	"	vec3 r = normalize(cross(normalize(to), vec3(0.0, 0.0, 1.0)));\n"
	"	gl_Position = vp * vec4(base + r * cr.x * mix(260.0, 1300.0, cr.y), 1.0);\n"
	"}\n";

static const char *wx_smoke_fs =
	"uniform float time;\n"
	"in vec2 vUV;\n"
	"in float vSeed;\n"
	"out vec4 outColor;\n"
	"float h2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
	"float vn(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
	"	return mix(mix(h2(i), h2(i + vec2(1.0, 0.0)), f.x), mix(h2(i + vec2(0.0, 1.0)), h2(i + vec2(1.0)), f.x), f.y); }\n"
	"float fbm(vec2 p) { float s = 0.0, a = 0.5; for (int i = 0; i < 5; i++) { s += a * vn(p); p = p * 2.03 + 1.7; a *= 0.5; } return s; }\n"
	"void main()\n"
	"{\n"
	"	float y = vUV.y, x = vUV.x;\n"
	"	vec2 q = vec2(x * 1.6, y * 4.0 - time * 0.06) + vSeed;\n"
	"	vec2 w = vec2(fbm(q + vec2(0.0, time * 0.02)), fbm(q + 5.2));\n"
	"	float n = fbm(q + w * 1.6);\n"
	"	float edge = 1.0 - smoothstep(0.25, 1.0, abs(x + (w.x - 0.5) * 0.5));\n"
	"	float d = smoothstep(0.26, 0.62, n) * edge * smoothstep(0.0, 0.06, y) * (1.0 - smoothstep(0.6, 1.0, y));\n"
	"	if (d <= 0.004) discard;\n"
	"	vec3 col = mix(vec3(0.7, 0.32, 0.1), vec3(0.2, 0.18, 0.17), smoothstep(0.02, 0.3, y));\n"
	"	col *= 0.6 + 0.7 * n;\n"
	"	outColor = vec4(col, d * 0.92);\n"
	"}\n";

static GLuint
WXLink(const char *vs, const char *fs, qboolean twoout)
{
	GLuint v = vs ? CompilePost(GL_VERTEX_SHADER, vs) : CompilePost(GL_VERTEX_SHADER, post_vs);
	GLuint f = CompilePost(GL_FRAGMENT_SHADER, fs), p;
	GLint ok = 0;

	if (!v || !f)
	{
		return 0;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
#ifndef YQ2_GL3_GLES3
	glBindFragDataLocation(p, 0, "outColor");
	if (twoout)
	{
		glBindFragDataLocation(p, 1, "outEmis");
	}
#endif
	glBindAttribLocation(p, GL3_ATTRIB_POSITION, "position");
	glBindAttribLocation(p, GL3_ATTRIB_TEXCOORD, "texCoord");
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "GL3 rain: link failed: %s\n", log);
		glDeleteProgram(p);
		return 0;
	}

	return p;
}

static qboolean
WXCreate(void)
{
	static const GLenum none[1] = {GL_NONE};

	if (WX.prograin)
	{
		return true;
	}

	WX.prograin = WXLink(wx_rain_vs, wx_rain_fs, false);
	WX.progsplash = WXLink(wx_splash_vs, wx_splash_fs, false);
	WX.progbolt = WXLink(wx_bolt_vs, wx_bolt_fs, true);
	WX.progflash = WXLink(NULL, wx_flash_fs, true);
	WX.progaa = WXLink(wx_aa_vs, wx_aa_fs, true);
	WX.progsnow = WXLink(wx_snow_vs, wx_snow_fs, false);
	WX.progwar = WXLink(wx_war_vs, wx_war_fs, true);
	WX.progsmoke = WXLink(wx_smoke_vs, wx_smoke_fs, false);

	if (!WX.prograin || !WX.progsplash || !WX.progbolt || !WX.progaa || !WX.progsnow ||
		!WX.progwar || !WX.progsmoke || !WX.progflash)
	{
		return false;
	}

	WX.w_vp = glGetUniformLocation(WX.progwar, "vp");
	WX.w_eye = glGetUniformLocation(WX.progwar, "eye");
	WX.w_time = glGetUniformLocation(WX.progwar, "time");
	WX.w_exps = glGetUniformLocation(WX.progwar, "exps");
	WX.w_fires = glGetUniformLocation(WX.progwar, "fires");
	WX.s2_vp = glGetUniformLocation(WX.progsmoke, "vp");
	WX.s2_eye = glGetUniformLocation(WX.progsmoke, "eye");
	WX.s2_time = glGetUniformLocation(WX.progsmoke, "time");
	WX.s2_fires = glGetUniformLocation(WX.progsmoke, "fires");
	WX.s2_wind = glGetUniformLocation(WX.progsmoke, "wind");

	WX.n_vp = glGetUniformLocation(WX.progsnow, "vp");
	WX.n_eye = glGetUniformLocation(WX.progsnow, "eye");
	WX.n_time = glGetUniformLocation(WX.progsnow, "time");
	WX.n_params = glGetUniformLocation(WX.progsnow, "params");
	WX.n_occ = glGetUniformLocation(WX.progsnow, "occ");
	WX.n_occvp = glGetUniformLocation(WX.progsnow, "occvp");
	WX.n_color = glGetUniformLocation(WX.progsnow, "color");
	WX.n_wind = glGetUniformLocation(WX.progsnow, "wind");
	WX.n_px = glGetUniformLocation(WX.progsnow, "pxsize");
	WX.n_layer = glGetUniformLocation(WX.progsnow, "layer");

	WX.a_vp = glGetUniformLocation(WX.progaa, "vp");
	WX.a_eye = glGetUniformLocation(WX.progaa, "eye");
	WX.a_time = glGetUniformLocation(WX.progaa, "time");
	WX.a_guns = glGetUniformLocation(WX.progaa, "guns");
	WX.a_params = glGetUniformLocation(WX.progaa, "params");

	WX.r_vp = glGetUniformLocation(WX.prograin, "vp");
	WX.r_eye = glGetUniformLocation(WX.prograin, "eye");
	WX.r_time = glGetUniformLocation(WX.prograin, "time");
	WX.r_params = glGetUniformLocation(WX.prograin, "params");
	WX.r_occ = glGetUniformLocation(WX.prograin, "occ");
	WX.r_occvp = glGetUniformLocation(WX.prograin, "occvp");
	WX.r_color = glGetUniformLocation(WX.prograin, "color");
	WX.s_vp = glGetUniformLocation(WX.progsplash, "vp");
	WX.s_eye = glGetUniformLocation(WX.progsplash, "eye");
	WX.s_time = glGetUniformLocation(WX.progsplash, "time");
	WX.s_params = glGetUniformLocation(WX.progsplash, "params");
	WX.s_occ = glGetUniformLocation(WX.progsplash, "occ");
	WX.s_occvp = glGetUniformLocation(WX.progsplash, "occvp");
	WX.s_color = glGetUniformLocation(WX.progsplash, "color");
	WX.b_vp = glGetUniformLocation(WX.progbolt, "vp");
	WX.b_color = glGetUniformLocation(WX.progbolt, "color");

	glGenVertexArrays(1, &WX.vao);
	glGenBuffers(1, &WX.bolt_vbo);

	glGenTextures(1, &WX.occtex);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, WX.occtex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, RAIN_OCC, RAIN_OCC, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = WX.occtex;
	glGenFramebuffers(1, &WX.occfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, WX.occfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, WX.occtex, 0);
	glDrawBuffers(1, none);
	glReadBuffer(GL_NONE);

	if (!Complete("rain occlusion"))
	{
		return false;
	}

	return true;
}

/* the top-down depth of the static world around the eye (orthographic, looking down) */
/* what the static caster set leaves out but still keeps rain and lightning off: glass and other translucent world
   faces, and the brush entities (awnings, func_walls, doors as placed) - once per map, world-space triangles */

static void
WXExtraGeometry(void)
{
	const gl3model_t *w = gl3_worldmodel;
	const gl3model_t *sub = (w->numsubmodels > 0) ? &w->submodels[0] : w;
	int first = sub->firstmodelsurface, count = sub->nummodelsurfaces, i;

	if (wxextramodel == w)
	{
		return;
	}

	wxextramodel = w;
	wxnextra = 0;

	for (i = 0; i < w->numsurfaces; i++)
	{
		const msurface_t *s = &w->surfaces[i];
		const glpoly_t *p;
		int tf = s->texinfo ? s->texinfo->flags : 0;
		qboolean inworld = (i >= first) && (i < first + count);

		if ((tf & (SURF_SKY | SURF_WARP | SURF_NODRAW)) || (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)))
		{
			continue;
		}

		/* E18: glass lets the flash through (the window of the jpn2 elevator: the light on its floor) */
		if ((((tf >> 24) & 0xff) == 37) || ((int)(-GL3_Mat_SurfClass(s) + 0.5f) == 4))
		{
			continue;
		}

		/* world faces the static set already has */
		if (inworld && !(tf & (SURF_TRANS33 | SURF_TRANS66 | SOFSURF_ALPHA)))
		{
			continue;
		}

		for (p = s->polys; p; p = p->next)
		{
			int k;

			for (k = 2; k < p->numverts; k++)
			{
				const float *v[3] = {p->vertices[0].pos, p->vertices[k - 1].pos, p->vertices[k].pos};
				int j;

				if (wxnextra + 9 > wxcapextra)
				{
					int c = wxcapextra ? wxcapextra * 2 : 65536;
					float *n = realloc(wxextra, c * sizeof(float));

					if (!n)
					{
						return;
					}

					wxextra = n;
					wxcapextra = c;
				}

				for (j = 0; j < 3; j++)
				{
					{ float *o = wxextra + wxnextra; VectorCopy(v[j], o); }
					wxnextra += 3;
				}
			}
		}
	}
}

/*
 * The sky columns: snow and rain only where the sky is straight above (the owner's rule: no sky above, no snow and
 * no rain). The top-down depth above stops at the first face met from the top of a 3072-unit square around the eye
 * and let everything outside that square through - flakes of the far layers (up to 1800 units out) fell inside the
 * dark halls of sib2. Once per map, every 16 units (coarser on huge maps) a vertical line through the BSP from the
 * top of the world down: the highest stretch of open air whose top is a sky face is where weather may be; a cell
 * keeps the part common to its centre and its four corners (nothing leaks in beside a wall). RG32F: the lowest and
 * the highest height of the open stretch (empty cell: low above high). Outside the world: no weather.
 */

/* 1 sky, 2 another face or solid, 0 out of the world (the same walk as gl3_liquid.c's) */
static int
SKCSkyTrace(mnode_t *node, const vec3_t start, const vec3_t end)
{
	float front, back, frac;
	int side, i, r;
	vec3_t mid;
	msurface_t *surf;

	if (node->contents != CONTENTS_NODE)
	{
		return (node->contents & (CONTENTS_SOLID | CONTENTS_WINDOW)) ? 2 : 0;
	}

	front = DotProduct(start, node->plane->normal) - node->plane->dist;
	back = DotProduct(end, node->plane->normal) - node->plane->dist;
	side = front < 0;

	if ((back < 0) == side)
	{
		return SKCSkyTrace(node->children[side], start, end);
	}

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	r = SKCSkyTrace(node->children[side], start, mid);

	if (r)
	{
		return r;
	}

	surf = gl3_worldmodel->surfaces + node->firstsurface;

	for (i = 0; i < node->numsurfaces; i++, surf++)
	{
		const mtexinfo_t *tex = surf->texinfo;
		float s, t;

		if (surf->flags & SURF_DRAWTURB)
		{
			continue;
		}

		s = DotProduct(mid, tex->vecs[0]) + tex->vecs[0][3];
		t = DotProduct(mid, tex->vecs[1]) + tex->vecs[1][3];

		if ((s < surf->texturemins[0]) || (t < surf->texturemins[1]) ||
			(s - surf->texturemins[0] > surf->extents[0]) || (t - surf->texturemins[1] > surf->extents[1]))
		{
			continue;
		}

		return (tex->flags & SURF_SKY) ? 1 : 2;
	}

	return SKCSkyTrace(node->children[!side], mid, end);
}

typedef struct
{
	float x, y;
	qboolean insolid, done;
	float runtop, lo, hi;
} skccol_t;

/* the leaves of a vertical line from the top down, in order */
static void
SKCWalk(mnode_t *node, float z0, float z1, skccol_t *c)
{
	if (c->done)
	{
		return;
	}

	if (node->contents != CONTENTS_NODE)
	{
		qboolean solid = (node->contents & (CONTENTS_SOLID | CONTENTS_WINDOW)) != 0;

		if (solid == c->insolid)
		{
			return;
		}

		if (!solid)
		{
			c->runtop = z0; /* open air begins under a solid */
		}
		else
		{
			/* the stretch [z0, runtop] ends here: is its top the sky? */
			vec3_t a = {c->x, c->y, c->runtop - 2.0f}, b = {c->x, c->y, c->runtop + 8.0f};

			if (SKCSkyTrace(gl3_worldmodel->nodes, a, b) == 1)
			{
				c->lo = z0;
				c->hi = c->runtop;
				c->done = true;
			}
		}

		c->insolid = solid;
		return;
	}

	{
		const cplane_t *p = node->plane;
		float f0 = p->normal[0] * c->x + p->normal[1] * c->y + p->normal[2] * z0 - p->dist;
		float f1 = p->normal[0] * c->x + p->normal[1] * c->y + p->normal[2] * z1 - p->dist;
		int side = f0 < 0;

		if ((f1 < 0) == side)
		{
			SKCWalk(node->children[side], z0, z1, c);
		}
		else
		{
			float zm = z0 + (z1 - z0) * (f0 / (f0 - f1));

			SKCWalk(node->children[side], z0, zm, c);
			SKCWalk(node->children[!side], zm, z1, c);
		}
	}
}

static void
SKCPoint(float x, float y, float *out)
{
	const float *mm = gl3_worldmodel->nodes[0].minmaxs;
	skccol_t c;

	memset(&c, 0, sizeof(c));
	c.x = x;
	c.y = y;
	c.insolid = true; /* above the world: the void */
	SKCWalk(gl3_worldmodel->nodes, mm[5] + 64.0f, mm[2] - 64.0f, &c);

	if (!c.done && !c.insolid)
	{
		/* open air down to the bottom of the world (a hole): its top decides */
		vec3_t a = {x, y, c.runtop - 2.0f}, b = {x, y, c.runtop + 8.0f};

		if (SKCSkyTrace(gl3_worldmodel->nodes, a, b) == 1)
		{
			c.lo = mm[2] - 64.0f;
			c.hi = c.runtop;
			c.done = true;
		}
	}

	out[0] = c.done ? c.lo : 1e9f;
	out[1] = c.done ? c.hi : -1e9f;
}

/* E20: how much rain a pane of glass gets (0 none): while it rains, if the air on one side of it lies under the
   open sky (a column of the world straight up to the sky, as the drops of the rain itself), 12 or 32 units off */
float
GL3_Post_GlassRain(const float *centre, const float *normal)
{
	static const float dist[2] = {12.0f, 32.0f};
	int i, s;

	if (!WX.active || !WX.rain || !gl3_worldmodel || !r_om_rain_density)
	{
		return 0;
	}

	for (s = -1; s <= 1; s += 2)
	{
		for (i = 0; i < 2; i++)
		{
			float lohi[2], p[3];
			int j;

			for (j = 0; j < 3; j++)
			{
				p[j] = centre[j] + normal[j] * dist[i] * s;
			}

			SKCPoint(p[0], p[1], lohi);

			if ((p[2] >= lohi[0]) && (p[2] <= lohi[1]))
			{
				return Q_clamp(r_om_rain_density->value, 0.0f, 1.5f);
			}
		}
	}

	return 0;
}

/* one row of grid points: corners (w + 1 per row, h + 1 rows) then centres (w per row, h rows) */
static void
SKCRow(int j, void *ctx)
{
	int i, nc = (SKC.w + 1) * (SKC.h + 1);

	(void)ctx;

	if (j <= SKC.h)
	{
		for (i = 0; i <= SKC.w; i++)
		{
			/* half a unit off the 16-unit grid of the brushes */
			SKCPoint(SKC.org[0] + i * SKC.cell + 0.5f, SKC.org[1] + j * SKC.cell + 0.5f,
				SKC.pts + 2 * (j * (SKC.w + 1) + i));
		}
	}

	if (j < SKC.h)
	{
		for (i = 0; i < SKC.w; i++)
		{
			SKCPoint(SKC.org[0] + (i + 0.5f) * SKC.cell, SKC.org[1] + (j + 0.5f) * SKC.cell,
				SKC.pts + 2 * (nc + j * SKC.w + i));
		}
	}
}

static void
SKCBuild(void)
{
	const float *mm;
	float *tex;
	double ms;
	int i, j, nc;

	if (SKC.built && (SKC.model == gl3_worldmodel))
	{
		return;
	}

	SKC.built = true;
	SKC.model = gl3_worldmodel;
	SKC.failed = true;

	if (!gl3_worldmodel || !gl3_worldmodel->nodes)
	{
		return;
	}

	ms = GL3_LoadClockMs();
	mm = gl3_worldmodel->nodes[0].minmaxs;
	SKC.cell = Q_max(16.0f, Q_max(mm[3] - mm[0], mm[4] - mm[1]) / SKC_MAX);
	SKC.cell = ceilf(SKC.cell / 16.0f) * 16.0f;
	SKC.org[0] = floorf(mm[0] / 16.0f) * 16.0f;
	SKC.org[1] = floorf(mm[1] / 16.0f) * 16.0f;
	SKC.w = Q_min(SKC_MAX, (int)ceilf((mm[3] - SKC.org[0]) / SKC.cell));
	SKC.h = Q_min(SKC_MAX, (int)ceilf((mm[4] - SKC.org[1]) / SKC.cell));

	if ((SKC.w <= 0) || (SKC.h <= 0))
	{
		return;
	}

	nc = (SKC.w + 1) * (SKC.h + 1);
	free(SKC.pts);
	SKC.pts = malloc(sizeof(float) * 2 * (nc + SKC.w * SKC.h));
	tex = malloc(sizeof(float) * 2 * SKC.w * SKC.h);

	if (!SKC.pts || !tex)
	{
		free(tex);
		return;
	}

	GL3_ParallelFor(SKC.h + 1, SKCRow, NULL);

	for (j = 0; j < SKC.h; j++)
	{
		for (i = 0; i < SKC.w; i++)
		{
			const float *p[5] = {
				SKC.pts + 2 * (j * (SKC.w + 1) + i), SKC.pts + 2 * (j * (SKC.w + 1) + i + 1),
				SKC.pts + 2 * ((j + 1) * (SKC.w + 1) + i), SKC.pts + 2 * ((j + 1) * (SKC.w + 1) + i + 1),
				SKC.pts + 2 * (nc + j * SKC.w + i)};
			float lo = -1e9f, hi = 1e9f;
			int k;

			for (k = 0; k < 5; k++)
			{
				lo = Q_max(lo, p[k][0]);
				hi = Q_min(hi, p[k][1]);
			}

			tex[2 * (j * SKC.w + i)] = lo;
			tex[2 * (j * SKC.w + i) + 1] = hi;
		}
	}

	if (!SKC.tex)
	{
		glGenTextures(1, &SKC.tex);
	}

	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, SKC.tex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, SKC.w, SKC.h, 0, GL_RG, GL_FLOAT, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	gl3state.currenttexture = SKC.tex;
	free(tex);
	SKC.failed = false;

	R_Printf(PRINT_DEVELOPER, "sky columns: %dx%d cells of %.0f units in %.0f ms\n", SKC.w, SKC.h, SKC.cell,
		GL3_LoadClockMs() - ms);
}

/* the sky columns to a weather program: sampler on unit 4, "skycb" = origin, 1 / size (z 0: no map, all open) */
static void
SKCBind(GLuint prog)
{
	GLint loc = GL3_UniformLoc(prog, "skycb");

	glUniform1i(GL3_UniformLoc(prog, "skyc"), 4);

	if (SKC.failed || !SKC.tex)
	{
		glUniform4f(loc, 0, 0, 0, 0);
		return;
	}

	glUniform4f(loc, SKC.org[0], SKC.org[1], 1.0f / (SKC.w * SKC.cell), 1.0f / (SKC.h * SKC.cell));
	BindTex(GL_TEXTURE4, SKC.tex);
}

static void
WXOcclusion(void)
{
	float zt, zb, cx, cy, half = RAIN_HALF, oldrange[2];
	float *m = WX.occvp;
	vec3_t d;
	GLint oldfunc;

	VectorSubtract(r_newrefdef.vieworg, WX.occc, d);

	if (WX.occmodel == gl3_worldmodel && fabsf(d[0]) < 256 && fabsf(d[1]) < 256 && fabsf(d[2]) < 256)
	{
		return;
	}

	cx = floorf(r_newrefdef.vieworg[0] / 64) * 64;
	cy = floorf(r_newrefdef.vieworg[1] / 64) * 64;
	zt = r_newrefdef.vieworg[2] + 3000;
	zb = r_newrefdef.vieworg[2] - 2000;
	VectorCopy(r_newrefdef.vieworg, WX.occc);
	WX.occmodel = gl3_worldmodel;

	memset(m, 0, 16 * sizeof(float));
	m[0] = 1.0f / half;
	m[5] = 1.0f / half;
	m[10] = -2.0f / (zt - zb);
	m[12] = -cx / half;
	m[13] = -cy / half;
	m[14] = (zt + zb) / (zt - zb);
	m[15] = 1;

	glGetIntegerv(GL_DEPTH_FUNC, &oldfunc);
	glGetFloatv(GL_DEPTH_RANGE, oldrange);
	glBindFramebuffer(GL_FRAMEBUFFER, WX.occfbo);
	glViewport(0, 0, RAIN_OCC, RAIN_OCC);
	glDepthRange(0, 1);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LESS);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	{
		float one = 1.0f;

		glClearBufferfv(GL_DEPTH, 0, &one);
	}
	WXExtraGeometry();
	GL3_CSM_DrawDepth(m, wxextra, wxnextra, true);
	WX.occvalid = true;
	glDepthFunc(oldfunc);
	glDepthRange(oldrange[0], oldrange[1]);
}

static void
WXInverse4(const float *m, float *o)
{
	/* general 4x4 inverse (column-major) */
	float inv[16], det;
	int i;

	inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
	inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
	inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
	inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
	inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
	inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
	inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
	inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
	inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
	inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
	inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
	inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
	inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
	inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
	inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
	inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
	det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
	det = (fabsf(det) > 1e-12f) ? 1.0f / det : 0.0f;

	for (i = 0; i < 16; i++)
	{
		o[i] = inv[i] * det;
	}
}

static GLuint SSRSceneColour(void);

/* after the opaque view (and its occlusion): rain, splashes, lightning */
void
GL3_Post_Weather(void)
{
	static const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	hmm_mat4 pv;
	float flash, dens, fw = (float)P.w, fh = (float)P.h;
	qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);

	if (!P.bound || !WX.active || nv)
	{
		return;
	}

	if (!WXCreate())
	{
		WX.failed = true;
		return;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();
	WXOcclusion();
	SKCBuild(); /* once per map: where the sky is straight above */
	flash = LightningFlash();
	dens = Q_max(0.0f, Q_min(r_om_rain_density->value, 4.0f));
	pv = HMM_MultiplyMat4(gl3state.projMat3D, gl3state.viewMat3D);

	/* the drops fade where they meet the world (the depth copy): without soft particles, volumetric fog, SSAO or
	   SSR nothing had made that copy - the phone preset on jpn2 - and every drop read the empty copy as a wall at
	   the near plane and was discarded (no rain at all). The finished view's depth, models included */
	if (!P.depthfinal)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		P.depthfinal = P.depthcopied = true;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	glDrawBuffers(1, one);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	GL3_BindVAO(WX.vao);

	/* anti-aircraft fire (r_om_aa) */
	if (WX.aa)
	{
		static const GLenum two[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
		vec3_t d;

		/* the guns stay where they were placed for this map until the player has gone far from them */
		VectorSubtract(r_newrefdef.vieworg, WX.gunanchor, d);
		if (WX.gunmodel != gl3_worldmodel || VectorLength(d) > 5000)
		{
			int i, n = 5 + (rand() % 3);

			WX.gunmodel = gl3_worldmodel;
			VectorCopy(r_newrefdef.vieworg, WX.gunanchor);
			memset(WX.guns, 0, sizeof(WX.guns));

			for (i = 0; i < n; i++)
			{
				float az = (i + 0.5f * frand()) * 2 * (float)M_PI / n, dist = 4500 + frand() * 3500;

				WX.guns[i][0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
				WX.guns[i][1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
				WX.guns[i][2] = r_newrefdef.vieworg[2] - 300 + frand() * 200;
				WX.guns[i][3] = 1 + frand() * 100;
			}

			/* three or four burning places on the horizon */
			memset(WX.fires, 0, sizeof(WX.fires));
			n = 3 + (rand() & 1);
			for (i = 0; i < n; i++)
			{
				float az = (i + 0.3f + 0.4f * frand()) * 2 * (float)M_PI / n + 0.7f, dist = 3800 + frand() * 3500;

				WX.fires[i][0] = r_newrefdef.vieworg[0] + cosf(az) * dist;
				WX.fires[i][1] = r_newrefdef.vieworg[1] + sinf(az) * dist;
				WX.fires[i][2] = r_newrefdef.vieworg[2] - 300 + frand() * 100;
				WX.fires[i][3] = 1 + frand() * 50;
			}
		}

		/* the war: smoke columns (blended), then the glows of fires and explosions (additive) */
		if (r_om_war->value)
		{
			glDrawBuffers(1, one);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			GL3_UseProgram(WX.progsmoke);
			glUniformMatrix4fv(WX.s2_vp, 1, GL_FALSE, &pv.Elements[0][0]);
			glUniform3fv(WX.s2_eye, 1, r_newrefdef.vieworg);
			glUniform1f(WX.s2_time, fmodf(r_newrefdef.time, 3600.0f));
			glUniform4fv(WX.s2_fires, 4, &WX.fires[0][0]);
			glUniform2f(WX.s2_wind, 700.0f, 250.0f);
			glDrawArrays(GL_TRIANGLES, 0, 6 * 4);

			glDrawBuffers(2, two);
			glBlendFunc(GL_ONE, GL_ONE);
			GL3_UseProgram(WX.progwar);
			glUniformMatrix4fv(WX.w_vp, 1, GL_FALSE, &pv.Elements[0][0]);
			glUniform3fv(WX.w_eye, 1, r_newrefdef.vieworg);
			glUniform1f(WX.w_time, r_newrefdef.time);
			glUniform4fv(WX.w_exps, 6, &WX.exps[0][0]);
			glUniform4fv(WX.w_fires, 4, &WX.fires[0][0]);
			glDrawArrays(GL_TRIANGLES, 0, 6 * 10);
		}

		glDrawBuffers(2, two);
		glBlendFunc(GL_ONE, GL_ONE);
		GL3_UseProgram(WX.progaa);
		glUniformMatrix4fv(WX.a_vp, 1, GL_FALSE, &pv.Elements[0][0]);
		glUniform3fv(WX.a_eye, 1, r_newrefdef.vieworg);
		glUniform1f(WX.a_time, fmodf(r_newrefdef.time, 3600.0f));
		glUniform4fv(WX.a_guns, 8, &WX.guns[0][0]);
		glUniform4f(WX.a_params, 0.075f, 2300.0f, 1.6f * Q_max(0.0f, r_om_aa->value), 0);
		glDrawArrays(GL_TRIANGLES, 0, 6 * 40 * 8);
		glDrawBuffers(1, one);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	/* snowfall (r_om_snow); on the war maps the same pass lets ash drift down */
	if (WX.snow || (WX.aa && r_om_war->value))
	{
		qboolean ash = !WX.snow;
		float now = r_newrefdef.time, dt = now - WX.windt, wx, wy, gust, light;
		vec3_t lc;

		if ((dt < 0) || (dt > 0.25f))
		{
			dt = 0;
		}
		WX.windt = now;

		/* a steady breeze turning slowly, now and then a gust that sweeps the fall sideways */
		gust = Q_max(0.0f, sinf(now * 0.37f) + sinf(now * 0.83f + 1.7f) - 0.7f) * 140.0f;
		wx = cosf(now * 0.05f) * (35.0f + gust);
		wy = sinf(now * 0.05f) * (35.0f + gust) * 0.6f + 10.0f;
		WX.windx = fmodf(WX.windx + wx * dt, 100000.0f);
		WX.windy = fmodf(WX.windy + wy * dt, 100000.0f);

		/* the flakes take the light of the place (the probe at the eye), never fully dark */
		GL3_SoF_LightPoint(r_newrefdef.vieworg, lc, 255);
		light = Q_max(0.65f, Q_min(1.1f, 0.6f + Q_max(lc[0], Q_max(lc[1], lc[2]))));

		GL3_UseProgram(WX.progsnow);
		SKCBind(WX.progsnow);
		glUniformMatrix4fv(WX.n_vp, 1, GL_FALSE, &pv.Elements[0][0]);
		glUniform3fv(WX.n_eye, 1, r_newrefdef.vieworg);
		glUniform1f(WX.n_time, fmodf(r_newrefdef.time, 3600.0f));
		glUniform1f(WX.n_px, 2.0f / (gl3state.projMat3D.Elements[1][1] * Q_max(P.vh, 1)));
		glUniform4f(WX.n_wind, WX.windx, WX.windy, wx, wy);
		glUniform1i(WX.n_occ, 0);
		glUniformMatrix4fv(WX.n_occvp, 1, GL_FALSE, WX.occvp);
		if (ash)
		{
			glUniform4f(WX.n_color, 0.2f * light, 0.19f * light, 0.18f * light, 0.8f);
		}
		else
		{
			glUniform4f(WX.n_color, 0.95f * light, 0.97f * light, 1.0f * light, 1.0f);
		}
		BindTex(GL_TEXTURE0, WX.occtex);

		if (ash)
		{
			glUniform4f(WX.n_params, 900.0f, 700.0f, 38.0f, 0.8f);
			glUniform4f(WX.n_layer, 40.0f, 120.0f, 0, 0);
			glDrawArrays(GL_TRIANGLES, 0, 6 * 1800);
		}
		else
		{
			/* three layers in depth, each starting where the nearer one ends: clear flakes near, a dense fall in
			   the middle, a veil of falling snow far into the fog */
			static const float lay[3][6] = {
				/* box, height, fade from, fade to, flakes, size */
				{700.0f, 600.0f, 45.0f, 110.0f, 12000.0f, 0.5f},
				{1800.0f, 1300.0f, 250.0f, 340.0f, 16000.0f, 0.7f},
				{3600.0f, 2200.0f, 650.0f, 880.0f, 14000.0f, 1.0f},
			};
			float cap;
			float mul;
			float dens;
			const char *mapn = "";
			int l;

			GL3_FxCfg_Ensure();

			if (gl3_worldmodel && gl3_worldmodel->name[0])
			{
				mapn = gl3_worldmodel->name;
			}

			cap = OM_FxCfg_Live("snow_cap");

			if (cap < 0.0f)
			{
				cap = 0.0f;
			}

			/* Default snow_sib1 divides back to 1, so sib1 snow stays as drawn today. */
			mul = OM_FxCfg_SnowMul(mapn);
			dens = Q_min(r_om_snow->value * mul, cap);

			for (l = 0; l < 3; l++)
			{
				glUniform4f(WX.n_params, lay[l][0], lay[l][1], 70.0f, lay[l][5]);
				glUniform4f(WX.n_layer, lay[l][2], lay[l][3], (float)l, 0);
				glDrawArrays(GL_TRIANGLES, 0, 6 * (int)(lay[l][4] * dens));
			}
		}
	}

	if (!WX.rain)
	{
		goto nodrops;
	}

	/* drops: a near dense layer and a far thin one (ending at 1200 units: the distant towers stay clear) */
	{
		GLuint col = SSRSceneColour();
		static const float lay[2][8] = {
			/* box, height, near fade from, to, far fade from, to, drops, opacity */
			{1000.0f, 900.0f, 40.0f, 140.0f, 380.0f, 500.0f, 9000.0f, 0.55f},
			{2600.0f, 1700.0f, 380.0f, 500.0f, 1000.0f, 1200.0f, 9000.0f, 0.38f},
		};
		int l;

		GL3_UseProgram(WX.prograin);
		SKCBind(WX.prograin);
		glUniformMatrix4fv(WX.r_vp, 1, GL_FALSE, &pv.Elements[0][0]);
		glUniform3fv(WX.r_eye, 1, r_newrefdef.vieworg);
		glUniform1f(WX.r_time, r_newrefdef.time);
		glUniform1i(WX.r_occ, 0);
		glUniformMatrix4fv(WX.r_occvp, 1, GL_FALSE, WX.occvp);
		glUniform1i(GL3_UniformLoc(WX.prograin, "scenecol"), 1);
		glUniform1i(GL3_UniformLoc(WX.prograin, "depthtex"), 2);
		glUniform4f(GL3_UniformLoc(WX.prograin, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(GL3_UniformLoc(WX.prograin, "proj"), gl3state.projMat3D.Elements[2][2],
			gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
		glUniform4f(GL3_UniformLoc(WX.prograin, "view"), (float)P.vx, (float)P.vy, (float)P.vw, (float)P.vh);
		glUniform1f(GL3_UniformLoc(WX.prograin, "refr"), col ? 1.0f : 0.0f);
		BindTex(GL_TEXTURE2, P.texdepthcopy);
		BindTex(GL_TEXTURE1, col ? col : WX.occtex);
		BindTex(GL_TEXTURE0, WX.occtex);

		for (l = 0; l < 2; l++)
		{
			glUniform4f(WX.r_params, lay[l][0], lay[l][1], 750.0f, 0.032f);
			glUniform4f(GL3_UniformLoc(WX.prograin, "layer"), lay[l][2], lay[l][3], lay[l][4], lay[l][5]);
			glUniform4f(WX.r_color, 0.55f + flash * 0.9f, 0.6f + flash * 0.9f, 0.68f + flash * 1.0f,
				lay[l][7] + flash * 0.25f);
			glDrawArrays(GL_TRIANGLES, 0, 6 * (int)(lay[l][6] * dens));
		}
	}

	/* splashes */
	{
		float inv[16];

		WXInverse4(WX.occvp, inv);
		GL3_UseProgram(WX.progsplash);
		SKCBind(WX.progsplash);
		glUniformMatrix4fv(WX.s_vp, 1, GL_FALSE, &pv.Elements[0][0]);
		glUniform3fv(WX.s_eye, 1, r_newrefdef.vieworg);
		glUniform1f(WX.s_time, r_newrefdef.time);
		glUniform4f(WX.s_params, 900.0f, 0.3f, 3.5f, 0);
		glUniform1i(WX.s_occ, 0);
		glUniformMatrix4fv(WX.s_occvp, 1, GL_FALSE, WX.occvp);
		glUniformMatrix4fv(GL3_UniformLoc(WX.progsplash, "occinv"), 1, GL_FALSE, inv);
		glUniform4f(WX.s_color, 0.7f + flash * 0.5f, 0.72f + flash * 0.5f, 0.78f + flash * 0.5f, 0.16f);
		glDrawArrays(GL_TRIANGLES, 0, 6 * (int)(1500 * dens));
	}

nodrops:

	/* E18: the glare of the clouds lit by the strike (also one that stays in the clouds) */
	if (flash > 0.01f && r_om_lightning_sky->value > 0)
	{
		float sk = Q_min(r_om_lightning_sky->value, 4.0f);
		vec3_t vf, vr, vu;

		AngleVectors(r_newrefdef.viewangles, vf, vr, vu);

		WXSkyMask();
		glDisable(GL_DEPTH_TEST);
		GL3_UseProgram(WX.progflash);
		glUniform1i(GL3_UniformLoc(WX.progflash, "depthtex"), 2);
		glUniform1i(GL3_UniformLoc(WX.progflash, "skymask"), 3);
		BindTex(GL_TEXTURE2, P.texdepthcopy);
		BindTex(GL_TEXTURE3, WX.skytex);
		glUniform4f(GL3_UniformLoc(WX.progflash, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(GL3_UniformLoc(WX.progflash, "proj"), gl3state.projMat3D.Elements[2][2],
			gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
		glUniform3fv(GL3_UniformLoc(WX.progflash, "fwd"), 1, vf);
		glUniform3fv(GL3_UniformLoc(WX.progflash, "rgt"), 1, vr);
		glUniform3fv(GL3_UniformLoc(WX.progflash, "upv"), 1, vu);
		glUniform2f(GL3_UniformLoc(WX.progflash, "tanxy"), 1.0f / gl3state.projMat3D.Elements[0][0],
			1.0f / gl3state.projMat3D.Elements[1][1]);
		glUniform3fv(GL3_UniformLoc(WX.progflash, "bdir"), 1, WX.ldir);
		GL3_BindVAO(WX.vao);

		glDrawBuffers(2, bufs);
		glBlendFunc(GL_ONE, GL_ONE);
		glUniform4f(GL3_UniformLoc(WX.progflash, "params"), flash * sk, 0.0f,
			Q_clamp(r_om_lightning_glare->value, 0.0f, 4.0f), 0);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	/* lightning: the bolt far in the sky (a soft glow and a bright core), into the scene and the emissive target;
	   its light on the world comes from the world shaders (omLightningLight, GL3_SoF_LightningUniforms) */
	if (flash > 0.01f && WX.nbolt >= 2)
	{
		static float quads[BOLT_MAXPTS * 3 * 5 * 2];
		int pass;

		WXSkyMask();
		glDrawBuffers(2, bufs);
		glDisable(GL_DEPTH_TEST);
		glBlendFunc(GL_ONE, GL_ONE);
		GL3_UseProgram(WX.progbolt);
		glUniform1i(GL3_UniformLoc(WX.progbolt, "skymask"), 3);
		glUniform3fv(GL3_UniformLoc(WX.progbolt, "eye"), 1, r_newrefdef.vieworg);
		BindTex(GL_TEXTURE3, WX.skytex);
		glUniformMatrix4fv(WX.b_vp, 1, GL_FALSE, &pv.Elements[0][0]);
		glUniform1i(GL3_UniformLoc(WX.progbolt, "depthtex"), 2);
		glUniform4f(GL3_UniformLoc(WX.progbolt, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(GL3_UniformLoc(WX.progbolt, "view"), (float)P.vx, (float)P.vy, (float)P.vw, (float)P.vh);
		glUniform4f(GL3_UniformLoc(WX.progbolt, "proj"), gl3state.projMat3D.Elements[2][2],
			gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
		BindTex(GL_TEXTURE2, P.texdepthcopy);

		GL3_BindVAO(WX.vao);
		GL3_BindVBO(WX.bolt_vbo);
		glEnableVertexAttribArray(GL3_ATTRIB_POSITION);
		glEnableVertexAttribArray(GL3_ATTRIB_TEXCOORD);

		for (pass = 0; pass < 2; pass++)
		{
			float w = pass ? 28.0f : 150.0f;
			int i, n = 0;

			for (i = 0; i + 1 < WX.nbolt; i += 2)
			{
				const float *a = &WX.bolt[i * 3], *b = &WX.bolt[(i + 1) * 3];
				vec3_t dir, to, s;
				int k, j;
				float pts[6][5];

				VectorSubtract(b, a, dir);
				VectorSubtract(a, r_newrefdef.vieworg, to);
				CrossProduct(dir, to, s);
				if (VectorNormalize(s) == 0)
				{
					continue;
				}
				/* the same apparent width however far the strike (sized for 6500 units) */
				VectorScale(s, w * Q_max(VectorLength(to) / 6500.0f, 1.0f), s);

				for (k = 0; k < 6; k++)
				{
					const float *e = (k == 0 || k == 1 || k == 4) ? a : b;
					float side = (k == 1 || k == 2 || k == 5) ? 1.0f : -1.0f;

					for (j = 0; j < 3; j++)
					{
						pts[k][j] = e[j] + s[j] * side;
					}
					pts[k][3] = side;
					pts[k][4] = 0;
				}

				if (n + 30 > (int)(sizeof(quads) / sizeof(quads[0])))
				{
					break;
				}

				memcpy(quads + n, pts, sizeof(pts));
				n += 30;
			}

			/* E18: the channel is far brighter than white: above 1 in the float scene, so the bloom and the lens
			   ghosts carry it into the eyes (r_om_lightning_glare 0: the old clamped core) */
			{
				/* the menu's Lightning Flash Off (r_om_lightning_sky 0) takes the glare away too */
				float g = Q_clamp(r_om_lightning_glare->value, 0.0f, 4.0f) * ((r_om_lightning_sky->value > 0) ? 1.0f : 0.0f);

				glUniform4f(WX.b_color, 0.75f, 0.82f, 1.0f, pass ? Q_max(Q_min(1.0f, flash * 1.8f), flash * 4.0f * g) :
					flash * (0.22f + 0.2f * g));
			}
			glBufferData(GL_ARRAY_BUFFER, n * sizeof(float), quads, GL_STREAM_DRAW);
			qglVertexAttribPointer(GL3_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), 0);
			qglVertexAttribPointer(GL3_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (GLintptr)(3 * sizeof(float)));
			glDrawArrays(GL_TRIANGLES, 0, n / 5);
		}

		glDisableVertexAttribArray(GL3_ATTRIB_POSITION);
		glDisableVertexAttribArray(GL3_ATTRIB_TEXCOORD);
	}

	GL3_BindVAO(0);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_ssr: screen-space reflections. The lightmapped world
 * shaders write a material target (attachment 2): reflectivity by the SoF
 * surface material, floors more than walls, polished (little fine texture
 * detail) more than rough, and wet ground with puddles under the rain
 * (r_om_rain's top-down map); everything else writes 0, translucent
 * surfaces and fog fade what is behind them. After the view (and its
 * occlusion) each reflective pixel rebuilds its position and normal from
 * the depth copy, marches the mirrored eye ray across the screen in
 * perspective-correct steps (more of them near the start), refines the
 * hit by bisection and takes its colour from the last finished frame
 * (half size, mipmapped, reprojected; no copy of the unfinished view):
 * rough surfaces read a higher level, the farther the hit the blurrier.
 * Fresnel raises the reflection towards grazing angles; it fades at the
 * screen edges, with the distance and for rays coming back at the eye.
 * Tracing runs at half size; the result goes over the reflective pixels of
 * the full-size target. Mirrors (puddles, glass, liquids) replace the scene
 * by the reflection, dry floors and metal mostly add it (lamps shine on
 * them). The modulating passes (detail textures, marks) keep the material
 * target as it is (per-buffer colour mask).
 * r_om_ssr strength (0 = off, also removes the material target),
 * r_om_ssr_wet rain wetness, r_om_ssr_dist ray length in units,
 * r_om_ssr_quality 1..3 (16 / 24 / 40 steps), r_om_ssr_debug 1 shows the
 * reflection weight, 2 the material target. Not in GLES3 builds.
 * ------------------------------------------------------------------ */

static struct
{
	qboolean failed;
	int cw, ch, vw, vh;
	GLuint colortex;   /* scene texture the apply framebuffer was made for */
	GLuint coltex, colfbo, applyfbo, reftex, reffbo, smtex[2], smfbo[2], histtex[2], histfbo[2];
	GLuint blurtex[2], blurfbo[2], progblur; /* r_om_ssr_blur */
	vec3_t lastorg, lastang;                 /* the eye of the last frame (r_om_ssr_checker only while it stands) */
	int histcur;
	qboolean havehist, blurred;
	qboolean havecol;  /* coltex holds the last frame (seen through prevpv) */
	hmm_mat4 prevpv;
	float frame;
	GLuint prog, progapply, progsmooth, progtemp;
	GLint t_cur, t_hist, t_depth, t_rect, t_proj, t_proj2, t_size, t_reproj, t_keep;
	GLint u_depth, u_mat, u_col, u_rect, u_proj, u_proj2, u_params, u_texel, u_frame, u_strength, u_reproj;
	GLint u_inv, u_ripple, u_liqp;
	GLint a_ref, a_sm, a_depth, a_rect, a_proj, a_proj2, a_size, a_texel, a_inv, a_glint;
	GLint m_depth, m_src, m_rect, m_proj, m_proj2, m_params, m_texel;
} SR;

/* r_om_probes: the size of a probe's cube face; the SSR pass reads one level coarser on desktop so its floors keep the
   blur they had with 128 (gl3_glass.c reads level 0: the panes' reflections are as sharp as the probe allows) */
#ifdef YQ2_GL3_GLES3
#define PROBE_SIZE 128
#define PROBE_LOD0 "1.0"
#else
#define PROBE_SIZE 256
#define PROBE_LOD0 "2.0"
#endif

static const char *ssr_fs =
	"uniform sampler2D depthtex;\n"
	"uniform sampler2D mattex;\n"
	"uniform sampler2D coltex;\n"   /* the last frame's view, half size, with mipmaps (0..1 = the view) */
	"uniform mat4 reproj;\n"        /* this view space -> the last frame's clip space */
	"uniform mat4 invview;\n"       /* this view space -> world */
	"uniform vec2 ripple;\n"        /* time, strength */
	"uniform sampler2D liqtile;\n"  /* r_om_water: the ripple tile (gl3_liquid.c) */
	"uniform vec4 liqp;\n"          /* the water's time, 1 = the tile, 1 = its finest layer, strength */
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"          /* projection C, D; depth range min, max */
	"uniform vec4 proj2;\n"         /* 1/P00, 1/P11, P00, P11 */
	"uniform vec4 params;\n"        /* ray length, steps, far distance, debug */
	"uniform vec4 texel;\n"         /* one pixel in view coordinates (x, y), colour copy height */
	"uniform float frame;\n"
	"uniform float strength;\n"
	/* r_om_probes: the four nearest reflection probes (cube maps of the world), their places and boxes */
	"uniform samplerCube pc0;\n"
	"uniform samplerCube pc1;\n"
	"uniform samplerCube pc2;\n"
	"uniform samplerCube pc3;\n"
	"uniform vec4 ppos[4];\n"       /* place, 1 = in use */
	"uniform vec4 pmin[4];\n"
	"uniform vec4 pmax[4];\n"
	"uniform float pcount;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float Dist(vec2 v)\n"
	"{\n"
	"	float z = texture(depthtex, rect.xy + v * rect.zw).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n"
	"vec3 Pos(vec2 v)\n"
	"{\n"
	"	float d = Dist(v);\n"
	"	vec2 n = v * 2.0 - 1.0;\n"
	"	return vec3(n.x * d * proj2.x, n.y * d * proj2.y, -d);\n"
	"}\n"	/* a degenerate depth neighbourhood gives no normal (a NaN here spread through the frame and its mipmaps) */
	"vec3 SafeN(vec3 c) { float l = length(c); return l > 1e-12 ? c / l : vec3(0.0, 0.0, 1.0); }\n"
	"vec2 Proj(vec3 p) { return vec2(p.x * proj2.z, p.y * proj2.w) / -p.z * 0.5 + 0.5; }\n"
	/* parallax: the direction from the reflecting point turned into the place on the probe's box it reaches, seen
	   from the probe */
	"vec3 PDir(vec4 o, vec4 bmin, vec4 bmax, vec3 wp, vec3 wr)\n"
	"{\n"
	"	vec3 r = wr + vec3(equal(wr, vec3(0.0))) * 1e-5;\n"
	"	vec3 tf = max((bmax.xyz - wp) / r, (bmin.xyz - wp) / r);\n"
	"	float t = max(min(min(tf.x, tf.y), tf.z), 0.0);\n"
	"	return wp + wr * t - o.xyz;\n"
	"}\n"
	/* how much a probe speaks for a point: fully inside its box, fading out over 96 units outside it; a trace of
	   the nearest one everywhere */
	"float PW(vec4 o, vec4 bmin, vec4 bmax, vec3 wp)\n"
	"{\n"
	"	if (o.w <= 0.0) return 0.0;\n"
	"	vec3 q = max(max(bmin.xyz - wp, wp - bmax.xyz), vec3(0.0));\n"
	"	vec3 e = wp - o.xyz;\n"
	"	return o.w * (1.0 - smoothstep(0.0, 96.0, length(q)) + 1e-3 / (1.0 + dot(e, e) * 1e-5));\n"
	"}\n"
	"vec3 Probe(vec3 wp, vec3 wr, float lod)\n"
	"{\n"
	"	float w0 = PW(ppos[0], pmin[0], pmax[0], wp), w1 = PW(ppos[1], pmin[1], pmax[1], wp);\n"
	"	float w2 = PW(ppos[2], pmin[2], pmax[2], wp), w3 = PW(ppos[3], pmin[3], pmax[3], wp);\n"
	"	vec3 c = vec3(0.0);\n"
	"	if (w0 > 0.0) c += w0 * textureLod(pc0, PDir(ppos[0], pmin[0], pmax[0], wp, wr), lod).rgb;\n"
	"	if (w1 > 0.0) c += w1 * textureLod(pc1, PDir(ppos[1], pmin[1], pmax[1], wp, wr), lod).rgb;\n"
	"	if (w2 > 0.0) c += w2 * textureLod(pc2, PDir(ppos[2], pmin[2], pmax[2], wp, wr), lod).rgb;\n"
	"	if (w3 > 0.0) c += w3 * textureLod(pc3, PDir(ppos[3], pmin[3], pmax[3], wp, wr), lod).rgb;\n"
	"	return c / max(w0 + w1 + w2 + w3, 1e-6);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	vec4 m = texture(mattex, vuv);\n"
	"	float refl = m.r;\n"
	"	int dbg = int(params.w + 0.5);\n"
	"	if (dbg == 2)\n"
	"	{\n"
	"		outColor = vec4(refl * 3.0, m.r > 0.003 ? m.g / m.r : 0.0, 0.0, 1.0);\n"
	"		return;\n"
	"	}\n"
	/* below this a reflection is not seen (walls of faintly glossy classes); the lamp glints of the apply pass still
	   come from the material */
	"	if (refl < 0.015)\n"
	"		discard;\n"
	/* r_om_ssr_checker: half the pixels are traced each frame, in a checkerboard that alternates; the others are
	   filled from their neighbours and the history by the temporal pass (marked with alpha -1) */
	"	if (texel.w > 0.5 && ((int(gl_FragCoord.x) + int(gl_FragCoord.y) + int(frame)) & 1) != 0)\n"
	"	{\n"
	"		outColor = vec4(0.0, 0.0, 0.0, -1.0);\n"
	"		return;\n"
	"	}\n"
	"	float rough = clamp(m.g / refl, 0.0, 1.0);\n"
	"	vec3 P = Pos(vuv);\n"
	"	float d = -P.z;\n"
	"	if (d > params.z || d < 1.0)\n"
	"		discard;\n"
	/* normal from the neighbours with the smaller depth step (no smearing across edges) */
	"	vec2 px = texel.xy;\n"
	"	vec3 Pr = Pos(vuv + vec2(px.x, 0.0)), Pl = Pos(vuv - vec2(px.x, 0.0));\n"
	"	vec3 Pu = Pos(vuv + vec2(0.0, px.y)), Pd = Pos(vuv - vec2(0.0, px.y));\n"
	"	vec3 dx = abs(Pr.z - P.z) < abs(P.z - Pl.z) ? Pr - P : P - Pl;\n"
	"	vec3 dy = abs(Pu.z - P.z) < abs(P.z - Pd.z) ? Pu - P : P - Pd;\n"
	"	vec3 N = SafeN(cross(dx, dy));\n"
	"	vec3 V = normalize(-P);\n"
	"	if (dot(N, V) < 0.0) N = -N;\n"
	/* the faces of a map are nearly all level or upright: a normal within ~10 degrees of a world axis is that axis.
	   Rebuilt from the half-size depth it wobbles at grazing angles, and every wobble moved the reflection: stripes,
	   torn rows, sparkle at the edges */
	"	{\n"
	"		vec3 Nw = mat3(invview) * N;\n"
	"		vec3 an = abs(Nw);\n"
	"		float mc = max(an.x, max(an.y, an.z));\n"
	"		if (mc > 0.985)\n"
	"		{\n"
	"			Nw = an.z == mc ? vec3(0.0, 0.0, sign(Nw.z)) : an.x == mc ? vec3(sign(Nw.x), 0.0, 0.0) : vec3(0.0, sign(Nw.y), 0.0);\n"
	"			N = transpose(mat3(invview)) * Nw;\n"
	"		}\n"
	"	}\n"
	/* smooth level faces (water, puddles, polished floors) ripple a little: the reflection wobbles softly instead
	   of showing the exact pattern of what it hits (arch ribs over the kos1 channel gave stripes) */
	/* the rippled water (wetness 1 from the water shader): the same normal it is lit by - the ripple tile at the
	   same scales, angles, drift and time - so the reflection breaks up with the ripples instead of a flat mirror */
	"	if (rough < 0.12 && m.b > 0.3 && liqp.y > 0.5)\n"
	"	{\n"
	"		vec3 Nw = mat3(invview) * N;\n"
	"		if (Nw.z > 0.7)\n"
	"		{\n"
	"			vec2 p = (invview * vec4(P, 1.0)).xy;\n"
	"			float t = liqp.x;\n"
	"			vec2 h = (texture(liqtile, mat2(0.80, 0.60, -0.60, 0.80) * p * 0.00195 + t * vec2(0.0090, 0.0047)).xy * 2.0 - 1.0) * 0.45\n"
	"				+ (texture(liqtile, mat2(-0.28, 0.96, -0.96, -0.28) * p * 0.0047 + t * vec2(-0.0123, 0.0101)).xy * 2.0 - 1.0) * 0.35\n"
	"				+ (texture(liqtile, mat2(0.47, -0.88, 0.88, 0.47) * p * 0.0121 + t * vec2(0.0207, -0.0168)).xy * 2.0 - 1.0) * 0.12 * liqp.z;\n"
	"			Nw = normalize(vec3(-h * liqp.w, 1.0));\n"
	"			N = normalize(transpose(mat3(invview)) * Nw);\n"
	"		}\n"
	"	}\n"
	"	else if (rough < 0.12 && ripple.y > 0.0)\n"
	"	{\n"
	"		vec3 Nw = mat3(invview) * N;\n"
	"		if (Nw.z > 0.7)\n"
	"		{\n"
	"			vec3 wp = (invview * vec4(P, 1.0)).xyz;\n"
	"			float tt = ripple.x;\n"
	"			vec2 q = vec2(sin(wp.x * 0.09 + tt * 1.7) + sin(wp.y * 0.13 - tt * 1.3) + sin((wp.x + wp.y) * 0.21 + tt * 2.3),\n"
	"				cos(wp.y * 0.08 - tt * 1.1) + cos(wp.x * 0.15 + tt * 1.9) + cos((wp.x - wp.y) * 0.19 - tt * 2.6));\n"
	"			Nw = normalize(Nw + vec3(q * 0.012 * ripple.y * (1.0 - rough / 0.12), 0.0));\n"
	"			N = normalize(transpose(mat3(invview)) * Nw);\n"
	"		}\n"
	"	}\n"
	"	vec3 R = normalize(reflect(-V, N));\n"
	"	float ndv = clamp(dot(N, V), 0.0, 1.0);\n"
	/* Schlick towards grazing angles, at most three times the head-on value, less on rough faces */
	"	float k = refl + (min(0.85, refl * 3.0) - refl) * pow(1.0 - ndv, 5.0) * (1.0 - rough);\n"
	/* r_om_probes: what the ray cannot find on the screen comes from the cube maps (PROBE_LOD0 sharp, 5 levels more
	   matte) */
	"	bool pr = pcount > 0.5 && dbg == 0;\n"
	/* walls, trims and ceilings: the cube maps only. A screen-space ray from an upright face mostly leaves the view or
	   comes back at the eye: thin trims under a ceiling (jpn3) reflected in pieces that came and went while walking */
	"	bool upright = (mat3(invview) * N).z < 0.7;\n"
	"	if (upright && !pr) discard;\n"
	"	bool probeonly = pr && (rough > 0.6 || upright);\n"
	"	vec3 WP = (invview * vec4(P, 1.0)).xyz, WR = mat3(invview) * R;\n"
	"	float plod = " PROBE_LOD0 " + rough * 5.0;\n"
	"	float pw = clamp(k * strength, 0.0, 0.85);\n"
	"	vec4 pout = vec4(0.0);\n"
	"	if (pr)\n"
	"		pout = vec4(Probe(WP, WR, plod) * pw, pw * smoothstep(0.15, 0.45, refl));\n"
	"	vec3 P0 = P + N * (0.5 + d * 0.002);\n"
	"	float len = params.x;\n"
	"	if (R.z > 0.0) len = min(len, (-P0.z - 2.0) / R.z);\n"   /* stay in front of the eye */
	"	if (len < 2.0 || probeonly)\n"
	"	{\n"
	"		if (!pr) discard;\n"
	"		outColor = pout;\n"
	"		return;\n"
	"	}\n"
	"	vec3 E = P0 + R * len;\n"
	"	vec2 s0 = Proj(P0), s1 = Proj(E), ds = s1 - s0;\n"
	/* the part of the ray on the screen */
	"	float tmax = 1.0;\n"
	"	if (ds.x > 0.0) tmax = min(tmax, (1.0 - s0.x) / ds.x); else if (ds.x < 0.0) tmax = min(tmax, -s0.x / ds.x);\n"
	"	if (ds.y > 0.0) tmax = min(tmax, (1.0 - s0.y) / ds.y); else if (ds.y < 0.0) tmax = min(tmax, -s0.y / ds.y);\n"
	"	float lpx = length(ds / px) * tmax;\n"
	"	if (lpx < 2.0)\n"
	"	{\n"
	"		if (!pr) discard;\n"
	"		outColor = pout;\n"
	"		return;\n"
	"	}\n"
	"	float tmin = 1.5 / length(ds / px);\n"
	"	float iz0 = 1.0 / P0.z, iz1 = 1.0 / E.z;\n"
	/* rough faces read a blurred level of the colour: half the steps find the same */
	"	int steps = rough > 0.35 ? int(params.y) / 2 : int(params.y);\n"
	"	float j = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + frame * 0.618034);\n"
	"	float tp = 0.0, hit = -1.0, rdp = -P0.z;\n"
	"	for (int i = 0; i < steps; i++)\n"
	"	{\n"
	"		float f = (float(i) + j) / float(steps);\n"
	"		float t = max(tmax * f * f, tmin);\n"
	"		float rd = -1.0 / mix(iz0, iz1, t);\n"
	"		float sd = Dist(s0 + ds * t);\n"
	/* behind the depth: the crossing is refined first, then judged by the thickness there (a coarse far step that
	   jumped from in front of a wall to deep behind it was taken for a miss: bands of hit and missed rows) */
	"		if (rd > sd)\n"
	"		{\n"
	"			float ra = tp, rb = t;\n"
	"			for (int r = 0; r < 6; r++)\n"
	"			{\n"
	"				float mid = (ra + rb) * 0.5;\n"
	"				if (-1.0 / mix(iz0, iz1, mid) > Dist(s0 + ds * mid)) rb = mid; else ra = mid;\n"
	"			}\n"
	"			float zb = -1.0 / mix(iz0, iz1, rb), sb = Dist(s0 + ds * rb);\n"
	"			if (zb - sb < max(4.0, sb * 0.02) + abs(zb + 1.0 / mix(iz0, iz1, ra)))\n"
	"			{\n"
	"				hit = rb;\n"
	"				tp = ra;\n"
	"				break;\n"
	"			}\n"
	"		}\n"
	"		tp = t;\n"
	"		rdp = rd;\n"
	"	}\n"
	"	if (hit < 0.0 && pr)\n"
	"	{\n"
	"		outColor = pout;\n"
	"		return;\n"
	"	}\n"
	"	if (hit < 0.0)\n"
	"	{\n"
	/* no hit (the ray left the view or went into the sky): mirrors take the blurred colour where it left, else a
	   puddle would show as a dark stain; the rest keeps the scene */
	"		if (refl < 0.2 || dbg != 0)\n"
	"			discard;\n"
	"		vec3 c = textureLod(coltex, clamp(s0 + ds * tmax, 0.0, 1.0), 4.0).rgb;\n"
	"		float w = clamp(k * strength * 0.7 * (1.0 - smoothstep(0.35, 0.9, R.z)), 0.0, 0.85);\n"
	"		outColor = vec4(c * w, w * smoothstep(0.15, 0.45, refl));\n"
	"		return;\n"
	"	}\n"
	"	float a = tp, b = hit;\n"
	"	for (int i = 0; i < 5; i++)\n"
	"	{\n"
	"		float mid = (a + b) * 0.5;\n"
	"		if (-1.0 / mix(iz0, iz1, mid) > Dist(s0 + ds * mid)) b = mid; else a = mid;\n"
	"	}\n"
	"	vec2 sh = s0 + ds * b;\n"
	"	vec3 H = Pos(sh);\n"
	/* the sky: mirrors (water, puddles) show it where the ray reaches it, other faces keep the scene */
	"	if (-H.z > params.z && pr)\n"
	"	{\n"
	"		outColor = pout;\n"
	"		return;\n"
	"	}\n"
	"	if (-H.z > params.z)\n"
	"	{\n"
	"		if (refl < 0.2)\n"
	"			discard;\n"
	"		H = P + R * params.x;\n"
	"	}\n"
	"	float dist = length(H - P);\n"
	/* the colour of the hit in the last frame */
	"	vec4 pc = reproj * vec4(H, 1.0);\n"
	"	vec2 su = pc.w > 0.0 ? pc.xy / pc.w * 0.5 + 0.5 : vec2(-1.0);\n"
	"	vec2 e = min(min(sh, 1.0 - sh), min(su, 1.0 - su));\n"
	"	float conf = smoothstep(0.0, 0.07, min(e.x, e.y));\n"
	"	conf *= 1.0 - smoothstep(params.x * 0.6, params.x, dist);\n"
	"	conf *= 1.0 - smoothstep(0.35, 0.9, R.z);\n"
	/* glossy: the blur grows with the roughness and the way to the hit, seen at this pixel's distance */
	"	float blur = rough * dist * proj2.w * texel.z / max(d, 1.0);\n"
	"	vec3 c = textureLod(coltex, su, clamp(log2(1.0 + blur), rough * 3.0, 6.0)).rgb;\n"
	"	float w = clamp(k * conf * strength, 0.0, 0.85);\n"
	/* mirrors: towards the edges the hit fades into the colour a miss would take, not to nothing (a hard border
	   between hit and miss rows showed as stripes on the water) */
	/* with probes the hit fades into the probe's colour towards the screen edges (a lamp leaving the view stays
	   in the reflection) */
	"	if (pr)\n"
	"	{\n"
	"		c = mix(pout.rgb / max(pw, 1e-4), c, conf);\n"
	"		w = pw;\n"
	"	}\n"
	"	else if (refl >= 0.2)\n"
	"	{\n"
	"		vec3 fc = textureLod(coltex, clamp(s0 + ds * tmax, 0.0, 1.0), 4.0).rgb;\n"
	"		float fw = 0.7 * (1.0 - smoothstep(0.35, 0.9, R.z));\n"
	"		c = mix(fc, c, conf / max(mix(fw, 1.0, conf), 1e-3));\n"
	"		w = clamp(k * strength * mix(fw, 1.0, conf) * (1.0 - smoothstep(0.35, 0.9, R.z)), 0.0, 0.85);\n"
	"	}\n"
	"	if (dbg == 4)\n"
	"		outColor = vec4(c, 1.0);\n"
	"	else if (dbg == 5)\n"
	"		outColor = vec4(su, textureLod(coltex, su, 0.0).g * 4.0, 1.0);\n"
	"	else if (dbg == 1)\n"
	"		outColor = vec4(vec3(w), 1.0);\n"
	/* premultiplied (filtered up without dark fringes). Mirrors (puddles, glass) replace the scene by the reflection;
	   dry floors and metal mostly add it, so bright lamps shine on them and dark walls don't darken them (their
	   lightmap already holds what they receive) */
	"	else\n"
	"		outColor = vec4(c * w, w * smoothstep(0.15, 0.45, refl));\n"
	"	if (any(isnan(outColor)) || any(isinf(outColor)))\n"
	"		discard;\n"
	"}\n";

/* the material smoothed across texture seams, at half size: 9 taps over about r_om_ssr_smooth world units, one axis
   per pass, only between samples on the plane of the centre pixel (floor with floor, never floor with the wall or
   a character standing on it). Values stay premultiplied: reflectivity, reflectivity x roughness, wetness, light */
static const char *ssr_smooth_fs =
	"uniform sampler2D depthtex;\n"
	"uniform sampler2D srctex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"     /* projection C, D; depth range min, max */
	"uniform vec4 proj2;\n"    /* 1/P00, 1/P11, P00, P11 */
	"uniform vec4 params;\n"   /* 1 = source is the full-size target (through rect), axis x, axis y, radius (units) */
	"uniform vec2 texel;\n"    /* one full-size pixel in view coordinates */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float Dist(vec2 v)\n"
	"{\n"
	"	float z = texture(depthtex, rect.xy + v * rect.zw).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n"
	"vec3 Pos(vec2 v)\n"
	"{\n"
	"	float d = Dist(v);\n"
	"	vec2 n = v * 2.0 - 1.0;\n"
	"	return vec3(n.x * d * proj2.x, n.y * d * proj2.y, -d);\n"
	"}\n"	/* a degenerate depth neighbourhood gives no normal (a NaN here spread through the frame and its mipmaps) */
	"vec3 SafeN(vec3 c) { float l = length(c); return l > 1e-12 ? c / l : vec3(0.0, 0.0, 1.0); }\n"
	"vec4 Src(vec2 v) { return params.x > 0.5 ? texture(srctex, rect.xy + v * rect.zw) : texture(srctex, v); }\n"
	"void main()\n"
	"{\n"
	"	vec4 c = Src(vuv);\n"
	/* matte and dry (most of a view since the material classes): nothing to smooth */
	"	if (c.r < 0.002 && c.b < 0.002)\n"
	"	{\n"
	"		outColor = c;\n"
	"		return;\n"
	"	}\n"
	"	vec3 P = Pos(vuv);\n"
	"	float d = -P.z;\n"
	"	vec3 Pr = Pos(vuv + vec2(texel.x, 0.0)), Pl = Pos(vuv - vec2(texel.x, 0.0));\n"
	"	vec3 Pu = Pos(vuv + vec2(0.0, texel.y)), Pd = Pos(vuv - vec2(0.0, texel.y));\n"
	"	vec3 dx = abs(Pr.z - P.z) < abs(P.z - Pl.z) ? Pr - P : P - Pl;\n"
	"	vec3 dy = abs(Pu.z - P.z) < abs(P.z - Pd.z) ? Pu - P : P - Pd;\n"
	"	vec3 N = SafeN(cross(dx, dy));\n"
	/* the radius on the screen at this distance, at most 8 % of the view near the eye */
	"	vec2 rad = params.yz * min(0.5 * vec2(proj2.z, proj2.w) * params.w / max(d, 1.0), vec2(0.08));\n"
	"	float tol = 1.5 + d * 0.01;\n"
	"	vec4 sum = c;\n"
	"	float ws = 1.0;\n"
	/* five taps half the radius apart (nine cost 0.6 ms on the tiled subway of tsr1 for no visible difference) */
	"	for (int i = -2; i <= 2; i++)\n"
	"	{\n"
	"		if (i == 0) continue;\n"
	"		vec2 v = vuv + rad * (float(i) * 0.5);\n"
	"		if (any(lessThan(v, vec2(0.0))) || any(greaterThan(v, vec2(1.0)))) continue;\n"
	"		float w = exp(-float(i * i) / 2.0) * (1.0 - smoothstep(tol * 0.5, tol, abs(dot(Pos(v) - P, N))));\n"
	"		vec4 sv = Src(v);\n"
	"		if (any(isnan(sv)) || isnan(w)) continue;\n"
	"		sum += sv * w;\n"
	"		ws += w;\n"
	"	}\n"
	"	outColor = sum / ws;\n"
	"	if (any(isnan(outColor)) || any(isinf(outColor))) outColor = vec4(0.0);\n"
	"}\n";

/* the reflections accumulated over frames (half size): last frame's result at this surface point (reprojected),
   clamped to the range of this frame's 3x3 neighbourhood (no ghosts of what moved), mixed with this frame's
   jittered trace: the noise and the stepped edges between hit and missed rows average out */
static const char *ssr_temporal_fs =
	"uniform sampler2D cur;\n"
	"uniform sampler2D hist;\n"
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"
	"uniform vec4 proj2;\n"
	"uniform vec4 size;\n"     /* half size: width, height, 1/width, 1/height */
	"uniform mat4 reproj;\n"   /* this view space -> last frame's clip space */
	"uniform float keep;\n"
	"uniform float hold;\n"    /* pixels of screen motion over which the history is let go */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	vec4 c = texture(cur, vuv);\n"
	/* a pixel not traced this frame (r_om_ssr_checker, alpha -1): the mean of its traced neighbours for now, the
	   history carries it; the neighbourhood range only from traced pixels */
	"	bool skip = c.a < -0.5;\n"
	"	vec4 mn = vec4(1e9), mx = vec4(-1e9), nsum = vec4(0.0);\n"
	"	float nn = 0.0;\n"
	"	for (int y = -1; y <= 1; y++)\n"
	"		for (int x = -1; x <= 1; x++)\n"
	"		{\n"
	"			vec4 s = texture(cur, vuv + vec2(float(x), float(y)) * size.zw);\n"
	"			if (s.a < -0.5) continue;\n"
	"			mn = min(mn, s);\n"
	"			mx = max(mx, s);\n"
	"			if (x == 0 || y == 0) { nsum += s; nn += 1.0; }\n"
	"		}\n"
	"	if (skip) c = nn > 0.0 ? nsum / nn : vec4(0.0);\n"
	"	if (mn.a > 1e8) { mn = c; mx = c; }\n"
	"	float z = texture(depthtex, rect.xy + vuv * rect.zw).r;\n"
	"	float d = proj.y / ((z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0 + proj.x);\n"
	"	vec2 n = vuv * 2.0 - 1.0;\n"
	"	vec4 pc = reproj * vec4(n.x * d * proj2.x, n.y * d * proj2.y, -d, 1.0);\n"
	"	outColor = c;\n"
	"	if (keep > 0.0 && pc.w > 0.0)\n"
	"	{\n"
	"		vec2 pu = pc.xy / pc.w * 0.5 + 0.5;\n"
	"		if (all(greaterThan(pu, vec2(0.0))) && all(lessThan(pu, vec2(1.0))))\n"
	"		{\n"
	"			vec4 h = clamp(texture(hist, pu), mn, mx);\n"
	/* a reflection moves on the screen otherwise than the surface it lies on: the farther the surface moved, the
	   less of the old reflection is kept (it trailed behind the eye when walking) */
	"			float mv = length((pu - vuv) * size.xy);\n"
	"			float k = keep * (1.0 - smoothstep(0.5, hold, mv));\n"
	"			outColor = mix(c, h, skip ? max(k, 0.6) : k);\n"
	"		}\n"
	"	}\n"
	"	if (any(isnan(outColor)) || any(isinf(outColor))) outColor = vec4(0.0);\n"
	"}\n";

/* r_om_ssr_blur: the reflections blurred by a Gaussian whose width grows with the roughness of the surface (a dull
   floor gets a soft reflection, a polished one stays nearly sharp), one axis per pass, 9 taps, only between samples
   at about the same depth and on reflective pixels (no halo from the wall or a character in front) */
static const char *ssr_blur_fs =
	"uniform sampler2D src;\n"
	"uniform sampler2D smtex;\n"
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"
	"uniform vec4 size;\n"     /* half size: width, height, 1/width, 1/height */
	"uniform vec4 params;\n"   /* direction x, y; sigma per roughness, least sigma (half-size pixels) */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float Dist(vec2 v)\n"
	"{\n"
	"	float z = texture(depthtex, rect.xy + v * rect.zw).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n"
	"void main()\n"
	"{\n"
	"	vec4 c0 = texture(src, vuv);\n"
	"	vec4 m = texture(smtex, vuv);\n"
	"	float rough = m.r > 0.003 ? clamp(m.g / m.r, 0.0, 1.0) : 0.0;\n"
	"	float sigma = params.w + rough * params.z;\n"
	"	if (sigma < 0.35 || m.r < 0.015)\n"
	"	{\n"
	"		outColor = c0;\n"
	"		return;\n"
	"	}\n"
	"	float d0 = Dist(vuv);\n"
	"	float st = max(sigma * 0.5, 1.0);\n"
	"	vec4 acc = c0;\n"
	"	float ws = 1.0;\n"
	"	for (int i = 1; i <= 4; i++)\n"
	"		for (int sg = -1; sg <= 1; sg += 2)\n"
	"		{\n"
	"			float o = float(i * sg) * st;\n"
	"			vec2 t = vuv + params.xy * o * size.zw;\n"
	"			float w = exp(-0.5 * o * o / (sigma * sigma));\n"
	"			w *= exp(-abs(Dist(t) - d0) / (d0 * 0.02 + 2.0));\n"
	"			w *= step(0.015, texture(smtex, t).r);\n"
	"			acc += texture(src, t) * w;\n"
	"			ws += w;\n"
	"		}\n"
	"	outColor = acc / ws;\n"
	"}\n";

/* over the scene at full size: the half-size reflections and smoothed material, upsampled where the depth agrees
   (no halo on a character in front of a shiny floor); the wet darkening; the glints of the eight nearest map lamps
   (lump 20, gl3_lamps.c), gated by the light the face receives (no shadows here) */
static const char *ssr_apply_fs =
	"uniform sampler2D reftex;\n"
	"uniform sampler2D smtex;\n"
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"
	"uniform vec4 proj2;\n"
	"uniform vec4 size;\n"     /* half size: width, height, 1/width, 1/height */
	"uniform vec2 texel;\n"    /* one full-size pixel in view coordinates */
	"uniform mat4 invview;\n"  /* view space -> world */
	"uniform vec4 glint;\n"    /* glint strength, wet darkening, debug, 1 = r_om_ssr_blur ran */
	"uniform vec4 omBL[8];\n"
	"uniform vec4 omBC[8];\n"
	"uniform int omBN;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float Dist(vec2 v)\n"
	"{\n"
	"	float z = texture(depthtex, rect.xy + v * rect.zw).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	return proj.y / (ndc + proj.x);\n"
	"}\n"
	"vec3 Pos(vec2 v)\n"
	"{\n"
	"	float d = Dist(v);\n"
	"	vec2 n = v * 2.0 - 1.0;\n"
	"	return vec3(n.x * d * proj2.x, n.y * d * proj2.y, -d);\n"
	"}\n"	/* a degenerate depth neighbourhood gives no normal (a NaN here spread through the frame and its mipmaps) */
	"vec3 SafeN(vec3 c) { float l = length(c); return l > 1e-12 ? c / l : vec3(0.0, 0.0, 1.0); }\n"
	"vec2 Proj(vec3 q) { return vec2(q.x * proj2.z, q.y * proj2.w) / -q.z * 0.5 + 0.5; }\n"
	/* the lamp hidden from this point by what is on the screen: six steps from the point toward it through the depth
	   (a face in front of a step, but not far in front - not the room behind - stops the light) */
	"float LampVis(vec3 P, vec3 Lw)\n"
	"{\n"
	"	vec3 Lv = transpose(mat3(invview)) * Lw;\n"
	"	for (int s = 1; s <= 6; s++)\n"
	"	{\n"
	"		vec3 q = P + Lv * (float(s) / 7.0);\n"
	"		if (q.z > -2.0) return 1.0;\n"
	"		vec2 sq = Proj(q);\n"
	"		if (any(lessThan(sq, vec2(0.0))) || any(greaterThan(sq, vec2(1.0)))) return 1.0;\n"
	"		float sd = Dist(sq);\n"
	"		if (-q.z > sd + 3.0 && -q.z < sd + 160.0) return 0.0;\n"
	"	}\n"
	"	return 1.0;\n"
	"}\n"
	"void main()\n"
	"{\n"
	/* nothing reflected, matte and dry around here (one filtered tap covers the four the upsampling reads) */
	"	vec4 r0 = texture(reftex, vuv), m0 = texture(smtex, vuv);\n"
	"	if (r0.r + r0.g + r0.b + r0.a + m0.r + m0.b <= 0.0)\n"
	"		discard;\n"
	"	vec3 P = Pos(vuv);\n"
	"	float d = -P.z;\n"
	"	vec2 p = vuv * size.xy - 0.5;\n"
	"	vec2 f = fract(p), b = (floor(p) + 0.5) * size.zw;\n"
	"	vec2 t0 = b, t1 = b + vec2(size.z, 0.0), t2 = b + vec2(0.0, size.w), t3 = b + size.zw;\n"
	"	vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n"
	"	float k = 3.0 / (0.03 * d + 1.0);\n"
	"	w *= vec4(exp(-abs(Dist(t0) - d) * k), exp(-abs(Dist(t1) - d) * k), exp(-abs(Dist(t2) - d) * k), exp(-abs(Dist(t3) - d) * k));\n"
	"	float wsum = dot(w, vec4(1.0));\n"
	"	if (wsum < 0.02)\n"
	"		discard;\n"
	"	w /= wsum;\n"
	"	vec4 r = texture(reftex, t0) * w.x + texture(reftex, t1) * w.y + texture(reftex, t2) * w.z + texture(reftex, t3) * w.w;\n"
	/* blurred by as much as the trace resolution is reduced (half size: one trace pixel, the stair of the upsampling;
	   full size: none), depth-aware like the taps above */
	"	float br = max(size.z / texel.x - 1.0, 0.0);\n"
	/* not after r_om_ssr_blur (glint.w 1): its Gaussian already softened the trace pixels */
	"	if (br > 0.01 && glint.w < 0.5)\n"
	"	{\n"
	"		vec4 acc = vec4(0.0);\n"
	"		float ws = 0.0;\n"
	"		for (int y = -1; y <= 1; y++)\n"
	"			for (int x = -1; x <= 1; x++)\n"
	"			{\n"
	"				vec2 tv = clamp(vuv + vec2(float(x), float(y)) * size.zw * br, vec2(0.0), vec2(1.0));\n"
	"				float wd = (x == 0 ? 1.0 : 0.6) * (y == 0 ? 1.0 : 0.6) * exp(-abs(Dist(tv) - d) * k);\n"
	"				acc += texture(reftex, tv) * wd;\n"
	"				ws += wd;\n"
	"			}\n"
	"		if (ws > 0.05)\n"
	"			r = acc / ws;\n"
	"	}\n"
	"	if (glint.z > 0.5)\n"
	"	{\n"
	"		outColor = vec4(r.rgb, 1.0);\n"
	"		return;\n"
	"	}\n"
	"	vec4 m = texture(smtex, t0) * w.x + texture(smtex, t1) * w.y + texture(smtex, t2) * w.z + texture(smtex, t3) * w.w;\n"
	"	float refl = m.r, wet = m.b;\n"
	"	vec3 add = r.rgb;\n"
	/* the glints where the face is really glossy (the faint sheen of tiled walls cost 1 ms at full size for nothing) */
	"	if (glint.x > 0.0 && refl > 0.06 && omBN > 0)\n"
	"	{\n"
	"		float rough = clamp(m.g / refl, 0.02, 1.0);\n"
	"		vec3 Pr = Pos(vuv + vec2(texel.x, 0.0)), Pl = Pos(vuv - vec2(texel.x, 0.0));\n"
	"		vec3 Pu = Pos(vuv + vec2(0.0, texel.y)), Pd = Pos(vuv - vec2(0.0, texel.y));\n"
	"		vec3 dx = abs(Pr.z - P.z) < abs(P.z - Pl.z) ? Pr - P : P - Pl;\n"
	"		vec3 dy = abs(Pu.z - P.z) < abs(P.z - Pd.z) ? Pu - P : P - Pd;\n"
	"		vec3 Nv = SafeN(cross(dx, dy));\n"
	"		if (dot(Nv, P) > 0.0) Nv = -Nv;\n"
	"		vec3 N = normalize(mat3(invview) * Nv);\n"
	/* the rippled water (wetness 1) and wet level ground: level - the depth of the water cut into small lifted
	   triangles (r_om_water_3d) gave every facet its own glint */
	"		if (wet > 0.3 && N.z > 0.5) N = vec3(0.0, 0.0, 1.0);\n"
	"		vec3 wp = (invview * vec4(P, 1.0)).xyz;\n"
	"		vec3 V = normalize(invview[3].xyz - wp);\n"
	"		float ndv = max(dot(N, V), 0.0);\n"
	"		float n = exp2(mix(11.0, 3.0, sqrt(rough)));\n"
	"		float fr = refl + (min(1.0, refl * 3.0) - refl) * pow(1.0 - ndv, 5.0);\n"
	"		vec3 acc = vec3(0.0);\n"
	/* level faces only: on walls and trims the screen-space test of the lamp (LampVis) came and went with every step,
	   the glints flickered in pieces along a trim under the ceiling (jpn3) */
	"		for (int i = 0; i < (N.z > 0.5 ? omBN : 0); i++)\n"
	"		{\n"
	"			vec3 Lp = omBL[i].xyz - wp;\n"
	"			float dl = length(Lp);\n"
	"			float att = 1.0 - dl / omBL[i].w;\n"
	"			if (att <= 0.0) continue;\n"
	"			vec3 L = Lp / dl;\n"
	"			float ndl = dot(N, L);\n"
	"			if (ndl <= 0.0) continue;\n"
	"			vec3 gc = omBC[i].rgb * (att * att * ndl * pow(max(dot(N, normalize(L + V)), 0.0), n) * (n + 8.0) / 64.0);\n"
	"			if (dot(gc, vec3(1.0)) > 0.003) acc += gc * LampVis(P, Lp);\n"
	"		}\n"
	"		add += min(acc, vec3(1.5)) * fr * clamp(m.a * 1.6 - 0.05, 0.0, 1.0) * glint.x;\n"
	"	}\n"
	"	float a = 1.0 - (1.0 - r.a) * (1.0 - glint.y * wet);\n"
	/* reflections, glints and the wet darkening lie under the fog overlay: fade them by its alpha */
	"	float fogk = 1.0 - omViewFog(vuv, Dist(vuv));\n"
	"	add *= fogk;\n"
	"	a *= fogk;\n"
	"	if (dot(add, vec3(1.0)) + a <= 0.002 || any(isnan(add)) || isnan(a) || any(isinf(add)))\n"
	"		discard;\n"
	"	outColor = vec4(add, a);\n"
	"}\n";
static qboolean
SSRWanted(void)
{
#ifdef YQ2_GL3_GLES3
	return false;
#else
	if (!r_om_ssr)
	{
		r_om_ssr = ri.Cvar_Get("r_om_ssr", "1", CVAR_ARCHIVE);
		r_om_ssr_wet = ri.Cvar_Get("r_om_ssr_wet", "1", CVAR_ARCHIVE);
		r_om_ssr_dist = ri.Cvar_Get("r_om_ssr_dist", "1500", CVAR_ARCHIVE);
		r_om_ssr_quality = ri.Cvar_Get("r_om_ssr_quality", "1", CVAR_ARCHIVE); /* 2 looked the same on the tour views */
		r_om_ssr_debug = ri.Cvar_Get("r_om_ssr_debug", "0", 0);
		r_om_ssr_glint = ri.Cvar_Get("r_om_ssr_glint", "1", CVAR_ARCHIVE);
		r_om_ssr_damp = ri.Cvar_Get("r_om_ssr_damp", "1", CVAR_ARCHIVE);
		r_om_ssr_smooth = ri.Cvar_Get("r_om_ssr_smooth", "32", CVAR_ARCHIVE);
		r_om_ssr_temporal = ri.Cvar_Get("r_om_ssr_temporal", "0.85", CVAR_ARCHIVE);
		r_om_ssr_ripple = ri.Cvar_Get("r_om_ssr_ripple", "1", CVAR_ARCHIVE);
		/* 0: the filled half of the checkerboard zipped along reflection edges in motion */
		r_om_ssr_checker = ri.Cvar_Get("r_om_ssr_checker", "0", CVAR_ARCHIVE);
	}

	return !SR.failed && (r_om_ssr->value > 0);
#endif
}

static void
SSRDeleteTargets(void)
{
	if (SR.colfbo) glDeleteFramebuffers(1, &SR.colfbo);
	if (SR.coltex) glDeleteTextures(1, &SR.coltex);
	if (SR.applyfbo) glDeleteFramebuffers(1, &SR.applyfbo);
	if (SR.reffbo) glDeleteFramebuffers(1, &SR.reffbo);
	if (SR.reftex) glDeleteTextures(1, &SR.reftex);
	if (SR.smfbo[0]) glDeleteFramebuffers(2, SR.smfbo);
	if (SR.smtex[0]) glDeleteTextures(2, SR.smtex);
	if (SR.histfbo[0]) glDeleteFramebuffers(2, SR.histfbo);
	if (SR.histtex[0]) glDeleteTextures(2, SR.histtex);
	if (SR.blurfbo[0]) glDeleteFramebuffers(2, SR.blurfbo);
	if (SR.blurtex[0]) glDeleteTextures(2, SR.blurtex);
	SR.blurfbo[0] = SR.blurfbo[1] = SR.blurtex[0] = SR.blurtex[1] = 0;
	SR.histfbo[0] = SR.histfbo[1] = SR.histtex[0] = SR.histtex[1] = 0;
	SR.havehist = false;
	SR.colfbo = SR.coltex = SR.applyfbo = SR.reffbo = SR.reftex = 0;
	SR.smfbo[0] = SR.smfbo[1] = SR.smtex[0] = SR.smtex[1] = 0;
	SR.havecol = false;
	SR.cw = SR.ch = SR.vw = SR.vh = 0;
	SR.colortex = 0;
}

static qboolean
SSRTargets(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int w = Q_max(P.vw / 2, 1), h = Q_max(P.vh / 2, 1);

	if (SR.coltex && (SR.vw == P.vw) && (SR.vh == P.vh) && (SR.colortex == P.texcolor))
	{
		return true;
	}

	SSRDeleteTargets();

	SR.coltex = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glGenerateMipmap(GL_TEXTURE_2D);
	glGenFramebuffers(1, &SR.colfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, SR.colfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SR.coltex, 0);
	glDrawBuffers(1, one);

	if (!Complete("ssr colour"))
	{
		return false;
	}

	SR.reftex = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
	glGenFramebuffers(1, &SR.reffbo);
	glBindFramebuffer(GL_FRAMEBUFFER, SR.reffbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SR.reftex, 0);
	glDrawBuffers(1, one);

	if (!Complete("ssr reflections"))
	{
		return false;
	}

	{
		int i;

		for (i = 0; i < 2; i++)
		{
			SR.smtex[i] = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
			glGenFramebuffers(1, &SR.smfbo[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, SR.smfbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SR.smtex[i], 0);
			glDrawBuffers(1, one);

			if (!Complete("ssr material"))
			{
				return false;
			}

			SR.histtex[i] = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
			glGenFramebuffers(1, &SR.histfbo[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, SR.histfbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SR.histtex[i], 0);
			glDrawBuffers(1, one);

			if (!Complete("ssr history"))
			{
				return false;
			}

			SR.blurtex[i] = NewTexture(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, w, h, GL_LINEAR);
			glGenFramebuffers(1, &SR.blurfbo[i]);
			glBindFramebuffer(GL_FRAMEBUFFER, SR.blurfbo[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SR.blurtex[i], 0);
			glDrawBuffers(1, one);

			if (!Complete("ssr blur"))
			{
				return false;
			}
		}
	}

	/* without MSAA the scene texture is drawn through a framebuffer of its own (the material
	   texture of the scene framebuffer is read meanwhile) */
	if (!P.samples)
	{
		glGenFramebuffers(1, &SR.applyfbo);
		glBindFramebuffer(GL_FRAMEBUFFER, SR.applyfbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, P.texcolor, 0);
		glDrawBuffers(1, one);

		if (!Complete("ssr apply"))
		{
			return false;
		}
	}

	SR.cw = w;
	SR.ch = h;
	SR.vw = P.vw;
	SR.vh = P.vh;
	SR.colortex = P.texcolor;
	return true;
}

void
GL3_Post_SSR(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	float fw = (float)P.w, fh = (float)P.h;
	qboolean nv = (r_fullbright->value != 0) || (r_newrefdef.rdflags & SOF_RDF_IRGOGGLES);
	int dbg, q;

	if (!P.bound || nv || !P.mat || !SSRWanted())
	{
		return;
	}

	if (!SR.prog)
	{
		SR.prog = LinkPost(ssr_fs);
		{
			/* the apply pass also needs the fog of the view (om_viewfog_glsl) */
			size_t la = strlen(om_viewfog_glsl), lb = strlen(ssr_apply_fs);
			char *ab = malloc(la + lb + 1);

			SR.progapply = 0;

			if (ab)
			{
				memcpy(ab, om_viewfog_glsl, la);
				memcpy(ab + la, ssr_apply_fs, lb + 1);
				SR.progapply = LinkPost(ab);
				free(ab);
			}
		}
		SR.progsmooth = LinkPost(ssr_smooth_fs);
		SR.progtemp = LinkPost(ssr_temporal_fs);
		SR.progblur = LinkPost(ssr_blur_fs);

		if (!SR.prog || !SR.progapply || !SR.progsmooth || !SR.progtemp || !SR.progblur)
		{
			SR.failed = true;
			return;
		}

		SR.t_cur = glGetUniformLocation(SR.progtemp, "cur");
		SR.t_hist = glGetUniformLocation(SR.progtemp, "hist");
		SR.t_depth = glGetUniformLocation(SR.progtemp, "depthtex");
		SR.t_rect = glGetUniformLocation(SR.progtemp, "rect");
		SR.t_proj = glGetUniformLocation(SR.progtemp, "proj");
		SR.t_proj2 = glGetUniformLocation(SR.progtemp, "proj2");
		SR.t_size = glGetUniformLocation(SR.progtemp, "size");
		SR.t_reproj = glGetUniformLocation(SR.progtemp, "reproj");
		SR.t_keep = glGetUniformLocation(SR.progtemp, "keep");

		SR.a_ref = glGetUniformLocation(SR.progapply, "reftex");
		SR.a_sm = glGetUniformLocation(SR.progapply, "smtex");
		SR.a_depth = glGetUniformLocation(SR.progapply, "depthtex");
		SR.a_rect = glGetUniformLocation(SR.progapply, "rect");
		SR.a_proj = glGetUniformLocation(SR.progapply, "proj");
		SR.a_proj2 = glGetUniformLocation(SR.progapply, "proj2");
		SR.a_size = glGetUniformLocation(SR.progapply, "size");
		SR.a_texel = glGetUniformLocation(SR.progapply, "texel");
		SR.a_inv = glGetUniformLocation(SR.progapply, "invview");
		SR.a_glint = glGetUniformLocation(SR.progapply, "glint");
		SR.m_depth = glGetUniformLocation(SR.progsmooth, "depthtex");
		SR.m_src = glGetUniformLocation(SR.progsmooth, "srctex");
		SR.m_rect = glGetUniformLocation(SR.progsmooth, "rect");
		SR.m_proj = glGetUniformLocation(SR.progsmooth, "proj");
		SR.m_proj2 = glGetUniformLocation(SR.progsmooth, "proj2");
		SR.m_params = glGetUniformLocation(SR.progsmooth, "params");
		SR.m_texel = glGetUniformLocation(SR.progsmooth, "texel");

		SR.u_depth = glGetUniformLocation(SR.prog, "depthtex");
		SR.u_mat = glGetUniformLocation(SR.prog, "mattex");
		SR.u_col = glGetUniformLocation(SR.prog, "coltex");
		SR.u_rect = glGetUniformLocation(SR.prog, "rect");
		SR.u_proj = glGetUniformLocation(SR.prog, "proj");
		SR.u_proj2 = glGetUniformLocation(SR.prog, "proj2");
		SR.u_params = glGetUniformLocation(SR.prog, "params");
		SR.u_texel = glGetUniformLocation(SR.prog, "texel");
		SR.u_frame = glGetUniformLocation(SR.prog, "frame");
		SR.u_strength = glGetUniformLocation(SR.prog, "strength");
		SR.u_reproj = glGetUniformLocation(SR.prog, "reproj");
		SR.u_inv = glGetUniformLocation(SR.prog, "invview");
		SR.u_ripple = glGetUniformLocation(SR.prog, "ripple");
		SR.u_liqp = glGetUniformLocation(SR.prog, "liqp");
		GL3_UseProgram(SR.prog);
		glUniform1i(glGetUniformLocation(SR.prog, "liqtile"), 3);
	}

	if (!SSRTargets())
	{
		SSRDeleteTargets();
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		SR.failed = true;
		return;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();
	dbg = (int)r_om_ssr_debug->value;

	if (!SR.havecol)
	{
		return; /* the colour of the last frame comes at the end of this one */
	}

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);
	glDepthMask(GL_FALSE);

	/* the finished depth (unless r_om_ssao copied it) and the material target as textures; the scene colour is
	   the last frame's (SSRKeepColour), reprojected: no copy of the unfinished view */
	if (!P.depthfinal)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		P.depthfinal = true;
	}

	if (P.samples)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT2);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[2]);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
	}

	GL3_Post_ProfMark("ssr_blit");

	/* the material smoothed across texture seams (half size, two passes) */
	{
		float rad = Q_max(r_om_ssr_smooth->value, 0.0f);
		int i;

		GL3_UseProgram(SR.progsmooth);
		glUniform1i(SR.m_depth, 0);
		glUniform1i(SR.m_src, 1);
		glUniform4f(SR.m_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(SR.m_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
		glUniform4f(SR.m_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1],
			gl3state.projMat3D.Elements[0][0], gl3state.projMat3D.Elements[1][1]);
		glUniform2f(SR.m_texel, 1.0f / P.vw, 1.0f / P.vh);
		BindTex(GL_TEXTURE0, P.texdepthcopy);
		glViewport(0, 0, SR.cw, SR.ch);

		for (i = 0; i < 2; i++)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, SR.smfbo[i]);
			glUniform4f(SR.m_params, i ? 0.0f : 1.0f, i ? 0.0f : 1.0f, i ? 1.0f : 0.0f, rad);
			BindTex(GL_TEXTURE1, i ? SR.smtex[0] : P.texmat);
			DrawQuad();
		}
	}

	GL3_Post_ProfMark("ssr_smooth");

	/* the reflections at half size (premultiplied colour, weight) */
	{
		static const float zero[4] = {0, 0, 0, 0};

		glBindFramebuffer(GL_FRAMEBUFFER, SR.reffbo);
		glViewport(0, 0, SR.cw, SR.ch);
		glClearBufferfv(GL_COLOR, 0, zero);
	}

	GL3_UseProgram(SR.prog);
	glUniform1i(SR.u_depth, 0);
	glUniform1i(SR.u_mat, 1);
	glUniform1i(SR.u_col, 2);
	glUniform4f(SR.u_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(SR.u_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
	glUniform4f(SR.u_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1],
		gl3state.projMat3D.Elements[0][0], gl3state.projMat3D.Elements[1][1]);
	/* 1: 16 steps, 2: 24, 3: 40 */
	q = Q_max(1, Q_min((int)r_om_ssr_quality->value, 3));
	glUniform4f(SR.u_params, Q_max(r_om_ssr_dist->value, 64.0f), (float)(q == 1 ? 16 : q == 2 ? 24 : 40),
		r_farclipdist->value * 0.98f, (float)dbg);
	/* w: r_om_ssr_checker (only with a history to fill the gaps from) */
	{
		/* r_om_ssr_checker halves the rays only while the eye stands: moving, every pixel is traced each frame */
		vec3_t dv, da;
		qboolean still;

		VectorSubtract(r_newrefdef.vieworg, SR.lastorg, dv);
		VectorSubtract(r_newrefdef.viewangles, SR.lastang, da);
		still = (DotProduct(dv, dv) < 0.25f) && (fabsf(da[0]) + fabsf(da[1]) < 0.2f);
		VectorCopy(r_newrefdef.vieworg, SR.lastorg);
		VectorCopy(r_newrefdef.viewangles, SR.lastang);
		glUniform4f(SR.u_texel, 1.0f / P.vw, 1.0f / P.vh, (float)SR.ch,
			(r_om_ssr_checker->value && still && SR.havehist && !dbg && r_om_ssr_temporal->value > 0) ? 1.0f : 0.0f);
	}
	SR.frame = (SR.frame >= 1000.0f) ? 0.0f : SR.frame + 1.0f;
	glUniform1f(SR.u_frame, SR.frame);
	glUniform1f(SR.u_strength, Q_min(r_om_ssr->value, 4.0f));
	{
		hmm_mat4 inv = ViewInverse();
		hmm_mat4 reproj = HMM_MultiplyMat4(SR.prevpv, inv);

		glUniformMatrix4fv(SR.u_reproj, 1, GL_FALSE, &reproj.Elements[0][0]);
		glUniformMatrix4fv(SR.u_inv, 1, GL_FALSE, &inv.Elements[0][0]);
		glUniform2f(SR.u_ripple, fmodf(r_newrefdef.time, 1000.0f), Q_max(0.0f, r_om_ssr_ripple->value));
	}
	{
		float lt, fine;
		GLuint tile = GL3_Liquid_Tile(&lt, &fine);

		/* 0.45 of the water shader's slopes: with the full ones the reflection broke into blotches */
		glUniform4f(SR.u_liqp, lt, tile ? 1.0f : 0.0f, fine, 0.45f * Q_max(0.0f, r_om_ssr_ripple->value));

		if (tile)
		{
			BindTex(GL_TEXTURE3, tile);
		}
	}
	ProbesUniforms(SR.prog);
	BindTex(GL_TEXTURE2, SR.coltex);
	BindTex(GL_TEXTURE1, SR.smtex[1]);
	BindTex(GL_TEXTURE0, P.texdepthcopy);
	DrawQuad();

	GL3_Post_ProfMark("ssr_trace");

	/* accumulated over frames into the next history texture (its reprojection uses last frame's projection x view,
	   the same one the colour of the last frame was made with) */
	{
		hmm_mat4 reproj = HMM_MultiplyMat4(SR.prevpv, ViewInverse());
		int next = SR.histcur ^ 1;

		glBindFramebuffer(GL_FRAMEBUFFER, SR.histfbo[next]);
		GL3_UseProgram(SR.progtemp);
		glUniform1i(SR.t_cur, 0);
		glUniform1i(SR.t_hist, 1);
		glUniform1i(SR.t_depth, 2);
		glUniform4f(SR.t_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
		glUniform4f(SR.t_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
		glUniform4f(SR.t_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1],
			gl3state.projMat3D.Elements[0][0], gl3state.projMat3D.Elements[1][1]);
		glUniform4f(SR.t_size, (float)SR.cw, (float)SR.ch, 1.0f / SR.cw, 1.0f / SR.ch);
		glUniformMatrix4fv(SR.t_reproj, 1, GL_FALSE, &reproj.Elements[0][0]);
		glUniform1f(SR.t_keep, (SR.havehist && !dbg) ? Q_max(0.0f, Q_min(r_om_ssr_temporal->value, 0.95f)) : 0.0f);
		glUniform1f(GL3_UniformLoc(SR.progtemp, "hold"), 6.0f);
		BindTex(GL_TEXTURE2, P.texdepthcopy);
		BindTex(GL_TEXTURE1, SR.histtex[SR.histcur]);
		BindTex(GL_TEXTURE0, SR.reftex);
		DrawQuad();
		SR.histcur = next;
		SR.havehist = true;
	}

	GL3_Post_ProfMark("ssr_temporal");

	/* r_om_ssr_blur: horizontal, then vertical, into blurtex[1] (the history keeps the sharp result) */
	{
		static cvar_t *r_om_ssr_blur;
		float bs;
		int i;

		if (!r_om_ssr_blur)
		{
			r_om_ssr_blur = ri.Cvar_Get("r_om_ssr_blur", "1", CVAR_ARCHIVE);
		}

		bs = Q_clamp(r_om_ssr_blur->value, 0.0f, 4.0f);
		SR.blurred = (bs > 0.0f) && !dbg;

		if (SR.blurred)
		{
			GL3_UseProgram(SR.progblur);
			glUniform1i(GL3_UniformLoc(SR.progblur, "src"), 0);
			glUniform1i(GL3_UniformLoc(SR.progblur, "smtex"), 1);
			glUniform1i(GL3_UniformLoc(SR.progblur, "depthtex"), 2);
			glUniform4f(GL3_UniformLoc(SR.progblur, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
			glUniform4f(GL3_UniformLoc(SR.progblur, "proj"), gl3state.projMat3D.Elements[2][2],
				gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
			glUniform4f(GL3_UniformLoc(SR.progblur, "size"), (float)SR.cw, (float)SR.ch, 1.0f / SR.cw, 1.0f / SR.ch);
			BindTex(GL_TEXTURE2, P.texdepthcopy);
			BindTex(GL_TEXTURE1, SR.smtex[1]);
			glViewport(0, 0, SR.cw, SR.ch);

			for (i = 0; i < 2; i++)
			{
				/* sigma in half-size pixels: 1.5 everywhere (soft, no stair steps), up to +10 on fully rough faces */
				glBindFramebuffer(GL_FRAMEBUFFER, SR.blurfbo[i]);
				glUniform4f(GL3_UniformLoc(SR.progblur, "params"), i ? 0.0f : 1.0f, i ? 1.0f : 0.0f, 10.0f * bs, 1.5f * bs);
				BindTex(GL_TEXTURE0, i ? SR.blurtex[0] : SR.histtex[SR.histcur]);
				DrawQuad();
			}
		}
	}

	GL3_Post_ProfMark("ssr_blur");

	/* over the scene */
	if (P.samples)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		glDrawBuffers(1, one);
	}
	else
	{
		glBindFramebuffer(GL_FRAMEBUFFER, SR.applyfbo);
	}

	glViewport(P.vx, P.vy, P.vw, P.vh);
	GL3_UseProgram(SR.progapply);
	ViewFogUniforms(SR.progapply);
	glUniform1i(SR.a_ref, 0);
	glUniform1i(SR.a_sm, 1);
	glUniform1i(SR.a_depth, 2);
	glUniform4f(SR.a_rect, P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(SR.a_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
	glUniform4f(SR.a_proj2, 1.0f / gl3state.projMat3D.Elements[0][0], 1.0f / gl3state.projMat3D.Elements[1][1],
		gl3state.projMat3D.Elements[0][0], gl3state.projMat3D.Elements[1][1]);
	glUniform4f(SR.a_size, (float)SR.cw, (float)SR.ch, 1.0f / SR.cw, 1.0f / SR.ch);
	glUniform2f(SR.a_texel, 1.0f / P.vw, 1.0f / P.vh);
	{
		hmm_mat4 inv = ViewInverse();

		glUniformMatrix4fv(SR.a_inv, 1, GL_FALSE, &inv.Elements[0][0]);
	}
	glUniform4f(SR.a_glint, Q_max(0.0f, r_om_ssr_glint->value), 0.3f,
		(float)dbg, SR.blurred ? 1.0f : 0.0f);
	GL3_Lamps_View(SR.progapply, r_newrefdef.vieworg);
	BindTex(GL_TEXTURE2, P.texdepthcopy);
	BindTex(GL_TEXTURE1, SR.smtex[1]);
	BindTex(GL_TEXTURE0, SR.blurred ? SR.blurtex[1] : SR.histtex[SR.histcur]);

	if (!dbg)
	{
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	}

	DrawQuad();

	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);

	/* back to the scene framebuffer for the rest of the view */
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
}

/* GL3_Post_EndView, the scene resolved (read framebuffer bound, attachment 0): the finished view, half size and
   mipmapped, for the reflections of the next frame */
static void
SSRKeepColour(void)
{
	if (!SR.coltex || !P.mat || (SR.vw != P.vw) || (SR.vh != P.vh) || !SSRWanted())
	{
		SR.havecol = false;
		return;
	}

	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, SR.colfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, 0, 0, SR.cw, SR.ch, GL_COLOR_BUFFER_BIT, GL_LINEAR);
	BindTex(GL_TEXTURE0, SR.coltex);
	glGenerateMipmap(GL_TEXTURE_2D);
	SR.prevpv = HMM_MultiplyMat4(gl3state.projMat3D, gl3state.viewMat3D);
	SR.havecol = true;
}

/* the last finished frame (half size, mipmapped) for the refraction of the rain drops; 0 without r_om_ssr */
static GLuint
SSRSceneColour(void)
{
	return (SR.havecol && SR.coltex && (SR.vw == P.vw) && (SR.vh == P.vh)) ? SR.coltex : 0;
}

/* r_om_glass: the last finished frame and its projection x view (world -> clip), for the reflections the panes trace
   themselves (gl3_glass.c); 0 without r_om_ssr */
GLuint
GL3_Post_LastFrame(float *prevpv)
{
	GLuint t = SSRSceneColour();

	if (t && prevpv)
	{
		memcpy(prevpv, &SR.prevpv.Elements[0][0], 16 * sizeof(float));
	}

	return t;
}

static void
SSRShutdown(void)

{
	SSRDeleteTargets();

	if ((gl3state.currentShaderProgram == SR.prog) || (gl3state.currentShaderProgram == SR.progapply) ||
		(gl3state.currentShaderProgram == SR.progsmooth) || (gl3state.currentShaderProgram == SR.progtemp) ||
		(gl3state.currentShaderProgram == SR.progblur))
	{
		gl3state.currentShaderProgram = 0;
	}

	if (SR.prog) glDeleteProgram(SR.prog);
	if (SR.progapply) { ViewFogForget(SR.progapply); glDeleteProgram(SR.progapply); }
	if (SR.progsmooth) glDeleteProgram(SR.progsmooth);
	if (SR.progtemp) glDeleteProgram(SR.progtemp);
	if (SR.progblur) glDeleteProgram(SR.progblur);

	memset(&SR, 0, sizeof(SR));
}
/* ------------------------------------------------------------------
 * GFX-modern r_om_mirror: planar mirrors. The world faces of class 11
 * (texture name "mirror" with the glass material, gl3_material.c) note
 * themselves while drawn; of those facing the eye the nearest gives the
 * plane of the next frame. Before the world of a view is drawn, it is
 * drawn once more from the eye mirrored in that plane (view matrix x
 * reflection, face culling flipped, an oblique near plane on the mirror
 * so nothing behind it shows; the PVS of the real eye) into a window-
 * sized texture. The world shaders replace the colour of the faces on
 * that plane by the texture at their screen position. World only: no
 * models or effects in the mirror. Mirrors on other planes keep the
 * screen-space reflection. r_om_mirror 0 turns it off.
 * ------------------------------------------------------------------ */

static cvar_t *r_om_mirror, *r_om_mirror_scale;

#define MIRROR_PLANES 2     /* planes drawn per frame (the tsr1 restroom: the wall over the sinks and a side wall) */
#define MIRROR_CANDS 8

typedef struct
{
	float plane[4];         /* normal towards the eye, dist */
	float score;            /* how much of the view the mirror faces on this plane take: area x facing / distance^2 */
	float box[6];           /* mins, maxs of the mirror faces on the plane */
} mirrorcand_t;

static struct
{
	qboolean failed, inpass;
	int w, h;
	GLuint tex[MIRROR_PLANES], fbo[MIRROR_PLANES], rbdepth;
	/* noted this frame (by the world walk) / drawn this frame */
	mirrorcand_t cand[MIRROR_CANDS];
	int numcand, candframe;
	float plane[MIRROR_PLANES][4];
	float box[MIRROR_PLANES][6];
	int numplanes;
	/* the uniforms set last (with the images: lset) */
	float lon[4], lplanes[MIRROR_PLANES][4], lrect[4];
	qboolean lset;
} MR;

/* GFX-modern r_om_water_quality 3: the planar reflection of the water plane that took the most of the last frame's
   view (the mirror pass with the eye mirrored in the water) */
#define WATER_CANDS 8
static struct
{
	qboolean failed, on, inpass;
	int w, h;
	GLuint tex, fbo, rbdepth;
	mirrorcand_t cand[WATER_CANDS];
	int numcand, candframe;
	float plane[4], box[6];
} WR;
static cvar_t *r_om_water_reflscale;
static void WaterDeleteTargets(void);

extern vec3_t gl3_origin;

static qboolean
SamePlane(const float *a, const float *b)
{
	return (DotProduct(a, b) > 0.999f) && (fabsf(a[3] - b[3]) < 1.0f);
}

static void
MirrorBoxAdd(float *box, const glpoly_t *p)
{
	int i, a;

	for (i = 0; i < p->numverts; i++)
	{
		for (a = 0; a < 3; a++)
		{
			box[a] = Q_min(box[a], p->vertices[i].pos[a]);
			box[3 + a] = Q_max(box[3 + a], p->vertices[i].pos[a]);
		}
	}
}

/* a world face of a mirror is drawn (gl3_surf.c): its share of the view goes to the score of its plane */
void
GL3_Mirror_Note(const msurface_t *surf)
{
	float pl[4], side, dist2, area = 0, score;
	vec3_t c = {0, 0, 0}, e1, e2, x;
	const glpoly_t *p = surf->polys;
	int i;

	if (MR.inpass || !p || !surf->plane || !r_om_mirror || !r_om_mirror->value || p->numverts < 3)
	{
		return;
	}

	VectorCopy(surf->plane->normal, pl);
	pl[3] = surf->plane->dist;

	if (surf->flags & SURF_PLANEBACK)
	{
		VectorNegate(pl, pl);
		pl[3] = -pl[3];
	}

	side = DotProduct(pl, r_newrefdef.vieworg) - pl[3];

	if (side < 2)
	{
		return;
	}

	for (i = 0; i < p->numverts; i++)
	{
		VectorAdd(c, p->vertices[i].pos, c);
	}

	VectorScale(c, 1.0f / p->numverts, c);

	for (i = 1; i + 1 < p->numverts; i++)
	{
		VectorSubtract(p->vertices[i].pos, p->vertices[0].pos, e1);
		VectorSubtract(p->vertices[i + 1].pos, p->vertices[0].pos, e2);
		CrossProduct(e1, e2, x);
		area += 0.5f * VectorLength(x);
	}

	VectorSubtract(c, r_newrefdef.vieworg, c);
	dist2 = Q_max(DotProduct(c, c), 1.0f);
	/* solid angle of the face, roughly: area x cos(view angle) / distance^2 */
	score = area * (side / sqrtf(dist2)) / dist2;

	for (i = 0; i < MR.numcand; i++)
	{
		if (SamePlane(MR.cand[i].plane, pl))
		{
			MR.cand[i].score += score;
			MirrorBoxAdd(MR.cand[i].box, p);
			return;
		}
	}

	if (MR.numcand < MIRROR_CANDS)
	{
		memcpy(MR.cand[MR.numcand].plane, pl, sizeof(pl));
		MR.cand[MR.numcand].score = score;
		MR.cand[MR.numcand].box[0] = MR.cand[MR.numcand].box[1] = MR.cand[MR.numcand].box[2] = 1e30f;
		MR.cand[MR.numcand].box[3] = MR.cand[MR.numcand].box[4] = MR.cand[MR.numcand].box[5] = -1e30f;
		MirrorBoxAdd(MR.cand[MR.numcand].box, p);
		MR.numcand++;
	}
}

static void
MirrorDeleteTargets(void)
{
	int k;

	for (k = 0; k < MIRROR_PLANES; k++)
	{
		if (MR.fbo[k]) glDeleteFramebuffers(1, &MR.fbo[k]);
		if (MR.tex[k]) glDeleteTextures(1, &MR.tex[k]);
		MR.fbo[k] = MR.tex[k] = 0;
	}

	if (MR.rbdepth) glDeleteRenderbuffers(1, &MR.rbdepth);
	MR.rbdepth = 0;
}

/* vid_restart: the mirror targets are names of the old context (with the same window size they were used
   again; with another size the deletes hit new objects of the new context) */
static void
MirrorShutdown(void)
{
	MirrorDeleteTargets();
	MR.w = MR.h = 0;
	MR.failed = false;
	WaterDeleteTargets();
	WR.failed = WR.on = false;
}

static qboolean
MirrorTargets(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int k;
	/* r_om_mirror_scale: the mirror images at a share of the window size (0.7: about half the pixels) */
	float s = Q_clamp(r_om_mirror_scale->value, 0.25f, 1.0f);
	int w = Q_max((int)(P.w * s), 16), h = Q_max((int)(P.h * s), 16); /* of the scene targets (r_om_renderscale) */

	if (MR.fbo[0] && (MR.w == w) && (MR.h == h))
	{
		return true;
	}

	MirrorDeleteTargets();
	MR.w = w;
	MR.h = h;
	/* one depth buffer: the passes run one after the other */
	MR.rbdepth = NewRenderbuffer(GL_DEPTH24_STENCIL8, MR.w, MR.h, 0);

	for (k = 0; k < MIRROR_PLANES; k++)
	{
		MR.tex[k] = NewTexture(OM_RT_FMT, GL_RGBA, OM_RT_TYPE, MR.w, MR.h, GL_LINEAR);
		glGenFramebuffers(1, &MR.fbo[k]);
		glBindFramebuffer(GL_FRAMEBUFFER, MR.fbo[k]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, MR.tex[k], 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, MR.rbdepth);
		glDrawBuffers(1, one);

		if (!Complete("mirror"))
		{
			return false;
		}
	}

	return true;
}

/* the inverse of a rigid (possibly mirrored) view matrix: transposed 3x3, -R^T t */
static hmm_mat4
RigidInverse(const hmm_mat4 *v)
{
	hmm_mat4 inv;
	int r, c;

	memset(&inv, 0, sizeof(inv));
	for (c = 0; c < 3; c++)
	{
		for (r = 0; r < 3; r++)
		{
			inv.Elements[c][r] = v->Elements[r][c];
		}
	}
	for (r = 0; r < 3; r++)
	{
		inv.Elements[3][r] = -(inv.Elements[0][r] * v->Elements[3][0] + inv.Elements[1][r] * v->Elements[3][1] +
			inv.Elements[2][r] * v->Elements[3][2]);
	}
	inv.Elements[3][3] = 1.0f;
	return inv;
}

/* the world (and the opaque brush entities) seen in the plane n.x = d, into framebuffer fbo; false when the view
   cannot be built */
static qboolean
MirrorPass(const float *n, float d, GLuint fbo, const float *box, int tw, int th, float clipoff)
{
	qboolean scissor = false;
	int sc[4] = {0, 0, 0, 0};
	hmm_mat4 refl, saveview = gl3state.viewMat3D, saveproj = gl3state.projMat3D;
	hmm_mat4 savepv = gl3state.uni3DData.transProjViewMat4, view, inv, proj;
	cplane_t savefrustum[4];
	vec3_t saveorg, saveglorg, savevpn, savevright, savevup, e;
	float cw[4], cv[4], q[4], k, dot;
	float zfar = (gl3depthmin > gl3depthmax) ? 0.0f : 1.0f;
	int i, j;
	extern vec3_t vup, vpn, vright;

	/* reflection in the plane n.x = d */
	memset(&refl, 0, sizeof(refl));
	for (i = 0; i < 3; i++)
	{
		for (j = 0; j < 3; j++)
		{
			refl.Elements[j][i] = (i == j ? 1.0f : 0.0f) - 2 * n[i] * n[j];
		}
		refl.Elements[3][i] = 2 * d * n[i];
	}
	refl.Elements[3][3] = 1;
	view = HMM_MultiplyMat4(gl3state.viewMat3D, refl);

	/* oblique near plane on the mirror (Lengyel): keep what is on the eye's side */
	cw[0] = n[0]; cw[1] = n[1]; cw[2] = n[2]; cw[3] = -d;
	inv = RigidInverse(&view);
	for (i = 0; i < 4; i++)
	{
		cv[i] = inv.Elements[i][0] * cw[0] + inv.Elements[i][1] * cw[1] + inv.Elements[i][2] * cw[2] +
			inv.Elements[i][3] * cw[3];
	}
	cv[3] -= clipoff; /* a little in front of the glass: the mirror face itself is not drawn into its image */
	proj = gl3state.projMat3D;
	q[0] = ((cv[0] > 0 ? 1.0f : cv[0] < 0 ? -1.0f : 0.0f) + proj.Elements[2][0]) / proj.Elements[0][0];
	q[1] = ((cv[1] > 0 ? 1.0f : cv[1] < 0 ? -1.0f : 0.0f) + proj.Elements[2][1]) / proj.Elements[1][1];
	q[2] = -1.0f;
	q[3] = (1.0f + proj.Elements[2][2]) / proj.Elements[3][2];
	dot = cv[0] * q[0] + cv[1] * q[1] + cv[2] * q[2] + cv[3] * q[3];
	if (fabsf(dot) < 1e-8f)
	{
		return false;
	}
	k = 2.0f / dot;
	proj.Elements[0][2] = cv[0] * k;
	proj.Elements[1][2] = cv[1] * k;
	proj.Elements[2][2] = cv[2] * k + 1.0f;
	proj.Elements[3][2] = cv[3] * k;

	/* the mirrored eye for the world walk (face sides, culling) */
	VectorCopy(r_newrefdef.vieworg, saveorg);
	VectorCopy(gl3_origin, saveglorg);
	VectorCopy(vpn, savevpn);
	VectorCopy(vright, savevright);
	VectorCopy(vup, savevup);
	memcpy(savefrustum, frustum, sizeof(savefrustum));

	VectorMA(r_newrefdef.vieworg, -2 * (DotProduct(n, r_newrefdef.vieworg) - d), n, e);
	VectorCopy(e, r_newrefdef.vieworg);
	VectorCopy(e, gl3_origin);
	VectorMA(vpn, -2 * DotProduct(n, vpn), n, vpn);
	VectorMA(vright, -2 * DotProduct(n, vright), n, vright);
	VectorMA(vup, -2 * DotProduct(n, vup), n, vup);
	R_SetFrustum(vup, vpn, vright, gl3_origin, r_newrefdef.fov_x, r_newrefdef.fov_y, frustum);

	gl3state.viewMat3D = view;
	gl3state.projMat3D = proj;
	gl3state.uni3DData.transProjViewMat4 = HMM_MultiplyMat4(proj, view);
	GL3_UpdateUBO3D();

	/* only what is seen through the mirror: the screen rectangle of its faces (8 box corners through the mirrored
	   camera) narrows the frustum of the world walk and scissors the drawing (before: the whole mirrored view) */
	{
		const hmm_mat4 *m = &gl3state.uni3DData.transProjViewMat4;
		float x0 = 1, x1 = -1, y0 = 1, y1 = -1;
		qboolean ok = (box[0] <= box[3]);
		int c;

		for (c = 0; ok && (c < 8); c++)
		{
			float v[3] = {box[(c & 1) ? 3 : 0], box[(c & 2) ? 4 : 1], box[(c & 4) ? 5 : 2]}, cl[4];
			int r;

			for (r = 0; r < 4; r++)
			{
				cl[r] = m->Elements[0][r] * v[0] + m->Elements[1][r] * v[1] + m->Elements[2][r] * v[2] + m->Elements[3][r];
			}

			if (cl[3] <= 1.0f)
			{
				ok = false; /* a corner at or behind the mirrored eye: no narrowing */
				break;
			}

			x0 = Q_min(x0, cl[0] / cl[3]);
			x1 = Q_max(x1, cl[0] / cl[3]);
			y0 = Q_min(y0, cl[1] / cl[3]);
			y1 = Q_max(y1, cl[1] / cl[3]);
		}

		if (ok)
		{
			x0 = Q_max(x0 - 0.02f, -1.0f);
			x1 = Q_min(x1 + 0.02f, 1.0f);
			y0 = Q_max(y0 - 0.02f, -1.0f);
			y1 = Q_min(y1 + 0.02f, 1.0f);
		}

		if (ok && (x0 < x1) && (y0 < y1))
		{
			float tx = 1.0f / gl3state.projMat3D.Elements[0][0], ty = 1.0f / gl3state.projMat3D.Elements[1][1];
			float ex[4][2] = {{x0, 0}, {x1, 0}, {0, y1}, {0, y0}};
			int f;

			for (f = 0; f < 4; f++)
			{
				vec3_t a, b, nn, ctr;
				float ua, va, ub, vb;
				int q;

				/* the two rays at the ends of this edge of the rectangle, the plane through them and the eye */
				if (f < 2)
				{
					ua = ub = ex[f][0];
					va = y0;
					vb = y1;
				}
				else
				{
					va = vb = ex[f][1];
					ua = x0;
					ub = x1;
				}

				for (q = 0; q < 3; q++)
				{
					a[q] = vpn[q] + ua * tx * vright[q] + va * ty * vup[q];
					b[q] = vpn[q] + ub * tx * vright[q] + vb * ty * vup[q];
					ctr[q] = vpn[q] + 0.5f * (x0 + x1) * tx * vright[q] + 0.5f * (y0 + y1) * ty * vup[q];
				}

				CrossProduct(a, b, nn);
				VectorNormalize(nn);

				if (DotProduct(nn, ctr) < 0)
				{
					VectorNegate(nn, nn);
				}

				VectorCopy(nn, frustum[f].normal);
				frustum[f].type = PLANE_ANYZ;
				frustum[f].dist = DotProduct(gl3_origin, nn);
				frustum[f].signbits = (nn[0] < 0 ? 1 : 0) | (nn[1] < 0 ? 2 : 0) | (nn[2] < 0 ? 4 : 0);
			}

			scissor = true;
			sc[0] = (int)((x0 + 1) * 0.5f * 65536);
			sc[1] = (int)((y0 + 1) * 0.5f * 65536);
			sc[2] = (int)((x1 + 1) * 0.5f * 65536);
			sc[3] = (int)((y1 + 1) * 0.5f * 65536);
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	gl3_drawsamples = 0; /* the mirror textures are single-sampled */
	/* the view's rectangle at the mirror texture's scale */
	{
		float sx = (float)tw / P.w, sy = (float)th / P.h;

		glViewport((int)(P.vx * sx), (int)(P.vy * sy), (int)(P.vw * sx), (int)(P.vh * sy));

		if (scissor)
		{
			int vx = (int)(P.vx * sx), vy = (int)(P.vy * sy), vw = (int)(P.vw * sx), vh = (int)(P.vh * sy);
			int a = vx + (int)((long long)sc[0] * vw / 65536) - 1, b = vy + (int)((long long)sc[1] * vh / 65536) - 1;
			int c2 = vx + (int)((long long)sc[2] * vw / 65536) + 1, d2 = vy + (int)((long long)sc[3] * vh / 65536) + 1;

			glEnable(GL_SCISSOR_TEST);
			glScissor(a, b, Q_max(c2 - a, 1), Q_max(d2 - b, 1));
		}
	}
	{
		float black[4] = {0, 0, 0, 1};

		glClearBufferfv(GL_COLOR, 0, black);
		glDepthMask(GL_TRUE);
		glClearBufferfi(GL_DEPTH_STENCIL, 0, zfar, 0);
	}
	glCullFace(GL_BACK);

	MR.inpass = true;
	GL3_FX_BeginFrame3D();
	GL3_Fog_BeginFrame();
	{
		extern const hmm_mat4 *gl3_skypv_override;
		static hmm_mat4 skypv;

		skypv = HMM_MultiplyMat4(saveproj, view);
		gl3_skypv_override = &skypv;
		GL3_DrawWorld();
		gl3_skypv_override = NULL;
	}

	/* the brush entities too (doors, func_walls, lifts): without them the mirror shows a black hole where the door
	   stands */
	if (r_drawentities->value)
	{
		int en;

		glDepthMask(GL_TRUE);

		for (en = 0; en < r_newrefdef.num_entities; en++)
		{
			entity_t *ent = &r_newrefdef.entities[en];

			if (ent->model && !(ent->flags & (SOF_RF_GHOUL | SOF_RF_WEAPONMODEL | RF_TRANSLUCENT)) &&
				(((gl3model_t *)ent->model)->type == mod_brush))
			{
				GL3_DrawBrushModel(ent, (gl3model_t *)ent->model);
			}
		}

		GL3_FX_Flush();

		/* the models too: characters, the player's own body and props (the mirrored view turns the winding round) */
		{
			extern qboolean gl3_ghoul_mirror;

			gl3_ghoul_mirror = true;
			glFrontFace(GL_CW);
			GL3_FX_DrawGhoulMirrored();
			glFrontFace(GL_CCW);
			gl3_ghoul_mirror = false;
			glDisable(GL_BLEND);
			glDepthMask(GL_TRUE);
			glEnable(GL_DEPTH_TEST);
		}
	}

	GL3_Draw3DBatchesNow();
	MR.inpass = false;

	if (scissor)
	{
		glDisable(GL_SCISSOR_TEST);
	}

	/* back to the real eye; what the walk queued for the sorted and fog passes is dropped */
	glCullFace(GL_FRONT);
	VectorCopy(saveorg, r_newrefdef.vieworg);
	VectorCopy(saveglorg, gl3_origin);
	VectorCopy(savevpn, vpn);
	VectorCopy(savevright, vright);
	VectorCopy(savevup, vup);
	memcpy(frustum, savefrustum, sizeof(savefrustum));
	gl3state.viewMat3D = saveview;
	gl3state.projMat3D = saveproj;
	gl3state.uni3DData.transProjViewMat4 = savepv;
	GL3_UpdateUBO3D();
	/* Ghoul in this pass is the first reader of the inverse projection. Drop that cache:
	   it holds the oblique mirror matrix, and the beam pass would rebuild the main view with it. */
	GL3_CSM_InvalidateInvPV();
	GL3_FX_BeginFrame3D();
	GL3_Fog_BeginFrame();
	return true;
}

/* before the world of the view (gl3_main.c): the mirror images of the world in the planes that took the most of
   the last frame's view. Choosing the plane of the nearest mirror face made the mirrors over the tsr1 sinks go
   blank as soon as the player stepped closer to a mirror on a side wall. */
void
GL3_Mirror_Render(void)
{
	float on[4] = {0, 0, 0, 0}, planes[MIRROR_PLANES][4], rect[4] = {0, 0, 0, 0};
	float prev[MIRROR_PLANES][4];
	int numprev = MR.numplanes, i, k, n = 0;
	mirrorcand_t cand[MIRROR_CANDS];
	int numcand = (MR.candframe == 1) ? MR.numcand : 0;

	if (!r_om_mirror)
	{
		r_om_mirror = ri.Cvar_Get("r_om_mirror", "1", CVAR_ARCHIVE);
		r_om_mirror_scale = ri.Cvar_Get("r_om_mirror_scale", "0.7", CVAR_ARCHIVE);
	}

	memset(planes, 0, sizeof(planes));
	memcpy(prev, MR.plane, sizeof(prev));
	memcpy(cand, MR.cand, sizeof(cand));
	MR.numcand = 0;
	MR.candframe = 1;
	MR.numplanes = 0;

	/* a plane drawn last frame keeps its place unless another takes clearly more of the view (no flicker between
	   two mirrors of about the same size) */
	for (i = 0; i < numcand; i++)
	{
		for (k = 0; k < numprev; k++)
		{
			if (SamePlane(cand[i].plane, prev[k]))
			{
				cand[i].score *= 1.5f;
			}
		}
	}

	/* the best planes the eye is in front of */
	while (n < MIRROR_PLANES)
	{
		int best = -1;

		for (i = 0; i < numcand; i++)
		{
			if (cand[i].score > 0 && DotProduct(cand[i].plane, r_newrefdef.vieworg) - cand[i].plane[3] >= 2 &&
				(best < 0 || cand[i].score > cand[best].score))
			{
				best = i;
			}
		}

		if (best < 0)
		{
			break;
		}

		memcpy(MR.plane[n], cand[best].plane, sizeof(MR.plane[n]));
		memcpy(MR.box[n], cand[best].box, sizeof(MR.box[n]));
		cand[best].score = 0;
		n++;
	}

	MR.lset = false;

	if (MR.failed || !n || !r_om_mirror->value || !P.bound || (r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		GL3_SoF_MirrorUniforms(on, planes[0], planes[1], rect, 0, 0);
		return;
	}

	if (!MirrorTargets())
	{
		MR.failed = true;
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		gl3_drawsamples = P.samples;
		GL3_SoF_MirrorUniforms(on, planes[0], planes[1], rect, 0, 0);
		return;
	}

	GL3_Draw3DBatchesNow();
	MR.numplanes = n;
	/* no mirror replacement inside the mirror passes */
	GL3_SoF_MirrorUniforms(on, planes[0], planes[1], rect, 0, 0);

	for (k = 0; k < n; k++)
	{
		memcpy(planes[k], MR.plane[k], sizeof(planes[0]));
		on[k] = MirrorPass(MR.plane[k], MR.plane[k][3], MR.fbo[k], MR.box[k], MR.w, MR.h, 0.5f) ? 1.0f : 0.0f;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	gl3_drawsamples = P.samples;
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	gl3state.currenttexture = -1;

	/* sampled by window position: 1/window size covers the whole (smaller) texture */
	rect[0] = 1.0f / P.w; /* gl_FragCoord of the scene targets */
	rect[1] = 1.0f / P.h;
	rect[2] = Q_max(0.0f, Q_min(r_om_mirror->value, 1.0f));
	GL3_SoF_MirrorUniforms(on, planes[0], planes[1], rect, MR.tex[0], MR.tex[1]);
	memcpy(MR.lon, on, sizeof(MR.lon));
	memcpy(MR.lplanes, planes, sizeof(MR.lplanes));
	memcpy(MR.lrect, rect, sizeof(MR.lrect));
	MR.lset = true;
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_probes: reflection probes (the local cube maps of the
 * Fox Engine). Where screen-space reflections cannot see (the ray leaves
 * the view, turns towards the eye, or ends in the sky) they read a cube
 * map of the room instead, so a lamp mirrored in the floor no longer
 * vanishes when it leaves the screen.
 *
 * The probes are made around the player, lazily: the eye's cell of a
 * PROBE_CELL grid (PROBE_CELLZ high) without a probe gets one at the
 * cell's centre (the eye's height; the eye itself when that is in solid),
 * one cube face per frame (no hitch), world and brush entities only, from
 * the probe's own PVS, not while dynamic lights burn (a muzzle flash would
 * stay in the room's reflection). Its box - the walls found by stepping
 * from the probe along the six axes through the BSP - corrects the
 * parallax: a direction from the reflecting point is turned into the
 * place on the box it hits, seen from the probe. PROBE_MAX probes, the
 * one farthest from the eye is reused. The SSR pass blends the four
 * nearest by how far the point lies inside each box; the roughness picks
 * the mip level (rough floors get a soft reflection).
 * ------------------------------------------------------------------ */

#define PROBE_MAX 16
#define PROBE_CELL 256.0f
#define PROBE_CELLZ 128.0f
#define PROBE_UNIT 24 /* 24..27: the four probes of the SSR pass */

typedef struct
{
	GLuint tex;
	vec3_t org;
	float bmin[3], bmax[3];
	int cell[3];
	int cluster;
	int faces;      /* faces drawn so far, 6 = ready */
	float fade;     /* 0..1 after it is ready: a new probe comes into the reflections over half a second */
	qboolean used;
} probe_t;

static struct
{
	qboolean failed;
	GLuint fbo, rbdepth;
	GLenum fmt;
	probe_t p[PROBE_MAX];
	int capturing;  /* the probe being drawn, -1 none */
	int waited;     /* frames held back by dynamic lights */
	const void *world;
	int bind[4], nbind;
} RP = {false, 0, 0, 0, {{0}}, -1};

static cvar_t *r_om_probes;

static void
ProbesCvars(void)
{
#ifdef YQ2_GL3_GLES3
	r_om_probes = ri.Cvar_Get("r_om_probes", "0", CVAR_ARCHIVE); /* not yet seen on a phone */
#else
	r_om_probes = ri.Cvar_Get("r_om_probes", "1", CVAR_ARCHIVE);
#endif
}

static void
ProbesShutdown(void)
{
	int i;

	for (i = 0; i < PROBE_MAX; i++)
	{
		if (RP.p[i].tex)
		{
			glDeleteTextures(1, &RP.p[i].tex);
		}
	}

	if (RP.fbo) glDeleteFramebuffers(1, &RP.fbo);
	if (RP.rbdepth) glDeleteRenderbuffers(1, &RP.rbdepth);
	memset(&RP, 0, sizeof(RP));
	RP.capturing = -1;
}

static float
ProbeDist(const vec3_t a, const vec3_t b)
{
	vec3_t d;

	VectorSubtract(a, b, d);
	return sqrtf(DotProduct(d, d));
}

static qboolean
ProbeSolid(const vec3_t p)
{
	mleaf_t *leaf = Mod_PointInLeaf((vec_t *)p, gl3_worldmodel->nodes);

	return !leaf || (leaf->contents & CONTENTS_SOLID) || (leaf->cluster < 0);
}

/* the walls around the probe: 8-unit steps along each axis up to 4096 */
static void
ProbeBox(probe_t *pr)
{
	int a, s;

	for (a = 0; a < 3; a++)
	{
		for (s = 0; s < 2; s++)
		{
			vec3_t q;
			float d;

			VectorCopy(pr->org, q);

			for (d = 8.0f; d < 4096.0f; d += 8.0f)
			{
				q[a] = pr->org[a] + (s ? d : -d);

				if (ProbeSolid(q))
				{
					break;
				}
			}

			if (s)
			{
				pr->bmax[a] = pr->org[a] + d;
			}
			else
			{
				pr->bmin[a] = pr->org[a] - d;
			}
		}
	}
}

static qboolean
ProbeTargets(void)
{
	if (RP.fbo)
	{
		return true;
	}

	glGenFramebuffers(1, &RP.fbo);
	RP.rbdepth = NewRenderbuffer(GL_DEPTH24_STENCIL8, PROBE_SIZE, PROBE_SIZE, 0);
	RP.fmt = GL_R11F_G11F_B10F;
#ifndef YQ2_GL3_GLES3 /* GLES 3 filters across cube faces always */
	glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
#endif
	return true;
}

static GLuint
ProbeTexture(GLenum fmt)
{
	GLuint t;
	int f;

	glGenTextures(1, &t);
	GL3_SelectTMU(GL_TEXTURE0 + PROBE_UNIT);
	glBindTexture(GL_TEXTURE_CUBE_MAP, t);

	for (f = 0; f < 6; f++)
	{
		glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, 0, fmt, PROBE_SIZE, PROBE_SIZE, 0, GL_RGB, GL_FLOAT, NULL);
	}

	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glGenerateMipmap(GL_TEXTURE_CUBE_MAP); /* complete from the start: a probe in the making is never read */
	GL3_SelectTMU(GL_TEXTURE0);
	return t;
}

/* one face of a probe: the world and the brush entities from its centre, 90 degrees, into the cube face */
static void
ProbeFace(probe_t *pr, int f)
{
	/* the GL cube map faces: direction and up (the usual capture set, sampled by world direction) */
	static const float dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	static const float ups[6][3] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
	extern vec3_t vup, vpn, vright;
	hmm_mat4 saveview = gl3state.viewMat3D, saveproj = gl3state.projMat3D;
	hmm_mat4 savepv = gl3state.uni3DData.transProjViewMat4, view, proj;
	cplane_t savefrustum[4];
	vec3_t saveorg, saveglorg, savevpn, savevright, savevup, s, u, fw;
	float zfar = (gl3depthmin > gl3depthmax) ? 0.0f : 1.0f, zn = 2.0f, zf = Q_max(r_farclipdist->value, 64.0f);
	int savec1 = gl3_viewcluster, savec2 = gl3_viewcluster2;
	float off[4] = {0, 0, 0, 0}, zero4[4] = {0, 0, 0, 0};

	VectorCopy(dirs[f], fw);
	CrossProduct(fw, ups[f], s);
	VectorNormalize(s);
	CrossProduct(s, fw, u);

	memset(&view, 0, sizeof(view));
	view.Elements[0][0] = s[0]; view.Elements[1][0] = s[1]; view.Elements[2][0] = s[2];
	view.Elements[0][1] = u[0]; view.Elements[1][1] = u[1]; view.Elements[2][1] = u[2];
	view.Elements[0][2] = -fw[0]; view.Elements[1][2] = -fw[1]; view.Elements[2][2] = -fw[2];
	view.Elements[3][0] = -DotProduct(s, pr->org);
	view.Elements[3][1] = -DotProduct(u, pr->org);
	view.Elements[3][2] = DotProduct(fw, pr->org);
	view.Elements[3][3] = 1.0f;

	memset(&proj, 0, sizeof(proj));
	proj.Elements[0][0] = 1.0f;
	proj.Elements[1][1] = 1.0f;
	proj.Elements[2][2] = -(zf + zn) / (zf - zn);
	proj.Elements[2][3] = -1.0f;
	proj.Elements[3][2] = -(2.0f * zf * zn) / (zf - zn);

	VectorCopy(r_newrefdef.vieworg, saveorg);
	VectorCopy(gl3_origin, saveglorg);
	VectorCopy(vpn, savevpn);
	VectorCopy(vright, savevright);
	VectorCopy(vup, savevup);
	memcpy(savefrustum, frustum, sizeof(savefrustum));

	VectorCopy(pr->org, r_newrefdef.vieworg);
	VectorCopy(pr->org, gl3_origin);
	VectorCopy(fw, vpn);
	VectorCopy(s, vright);
	VectorCopy(u, vup);
	R_SetFrustum(vup, vpn, vright, gl3_origin, 90.0f, 90.0f, frustum);

	/* the probe's PVS */
	gl3_viewcluster = gl3_viewcluster2 = pr->cluster;
	GL3_MarkLeaves();

	gl3state.viewMat3D = view;
	gl3state.projMat3D = proj;
	gl3state.uni3DData.transProjViewMat4 = HMM_MultiplyMat4(proj, view);
	GL3_UpdateUBO3D();

	glBindFramebuffer(GL_FRAMEBUFFER, RP.fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, pr->tex, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, RP.rbdepth);
	{
		static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};

		glDrawBuffers(1, one);
	}
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
	{
		R_Printf(PRINT_ALL, "r_om_probes: the cube face cannot be drawn into, no probes\n");
		RP.failed = true; /* the face is drawn nowhere; the view goes on as before */
	}

	gl3_drawsamples = 0;
	glViewport(0, 0, PROBE_SIZE, PROBE_SIZE);
	glDisable(GL_SCISSOR_TEST);
	{
		float black[4] = {0, 0, 0, 1};

		glClearBufferfv(GL_COLOR, 0, black);
		glDepthMask(GL_TRUE);
		glClearBufferfi(GL_DEPTH_STENCIL, 0, zfar, 0);
	}
	glCullFace(GL_FRONT);
	/* no mirror images in the probe (the mirror pass sets them again for the view) */
	GL3_SoF_MirrorUniforms(off, zero4, zero4, zero4, 0, 0);

	MR.inpass = true;
	GL3_FX_BeginFrame3D();
	GL3_Fog_BeginFrame();
	{
		extern const hmm_mat4 *gl3_skypv_override;
		static hmm_mat4 skypv;

		skypv = HMM_MultiplyMat4(proj, view);
		gl3_skypv_override = &skypv;
		GL3_DrawWorld();
		gl3_skypv_override = NULL;
	}

	if (r_drawentities->value)
	{
		int en;

		glDepthMask(GL_TRUE);

		for (en = 0; en < r_newrefdef.num_entities; en++)
		{
			entity_t *ent = &r_newrefdef.entities[en];

			if (ent->model && !(ent->flags & (SOF_RF_GHOUL | SOF_RF_WEAPONMODEL | RF_TRANSLUCENT)) &&
				(((gl3model_t *)ent->model)->type == mod_brush))
			{
				GL3_DrawBrushModel(ent, (gl3model_t *)ent->model);
			}
		}

		GL3_FX_Flush();
	}

	GL3_Draw3DBatchesNow();
	MR.inpass = false;

	/* back to the eye */
	VectorCopy(saveorg, r_newrefdef.vieworg);
	VectorCopy(saveglorg, gl3_origin);
	VectorCopy(savevpn, vpn);
	VectorCopy(savevright, vright);
	VectorCopy(savevup, vup);
	memcpy(frustum, savefrustum, sizeof(savefrustum));
	gl3_viewcluster = savec1;
	gl3_viewcluster2 = savec2;
	gl3_oldviewcluster = -2; /* the view's PVS is marked again */
	GL3_MarkLeaves();
	gl3state.viewMat3D = saveview;
	gl3state.projMat3D = saveproj;
	gl3state.uni3DData.transProjViewMat4 = savepv;
	GL3_UpdateUBO3D();
	GL3_CSM_InvalidateInvPV();
	GL3_FX_BeginFrame3D();
	GL3_Fog_BeginFrame();

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	gl3_drawsamples = P.samples;
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	gl3state.currenttexture = -1;
}

/* before the world of the view: a face of the probe in the making, or a new probe for the eye's cell */
void
GL3_Probes_Frame(void)
{
	int i, cell[3];
	float best;

	RP.nbind = 0;

	if (!r_om_probes)
	{
		ProbesCvars();
	}

	if (RP.failed || !r_om_probes->value || !P.bound || !P.mat || !SSRWanted() || !gl3_worldmodel ||
		(r_newrefdef.rdflags & (RDF_NOWORLDMODEL | SOF_RDF_IRGOGGLES)) || (r_fullbright->value != 0) ||
		(gl3_viewcluster < 0))
	{
		return;
	}

	/* a new map: every probe is free (GL3_Post_MapLoad clears RP.world, the pointer is the same for every map) */
	if (RP.world != (const void *)gl3_worldmodel)
	{
		RP.world = gl3_worldmodel;
		RP.capturing = -1;

		for (i = 0; i < PROBE_MAX; i++)
		{
			RP.p[i].used = false;
			RP.p[i].faces = 0;
		}
	}

	if (!ProbeTargets())
	{
		RP.failed = true;
		return;
	}

	cell[0] = (int)floorf(r_newrefdef.vieworg[0] / PROBE_CELL);
	cell[1] = (int)floorf(r_newrefdef.vieworg[1] / PROBE_CELL);
	cell[2] = (int)floorf(r_newrefdef.vieworg[2] / PROBE_CELLZ);

	if (RP.capturing < 0)
	{
		int slot = -1;

		for (i = 0; i < PROBE_MAX; i++)
		{
			if (RP.p[i].used && (RP.p[i].cell[0] == cell[0]) && (RP.p[i].cell[1] == cell[1]) &&
				(RP.p[i].cell[2] == cell[2]))
			{
				break;
			}
		}

		if (i == PROBE_MAX)
		{
			/* a free slot, else the probe farthest from the eye */
			best = -1;

			for (i = 0; i < PROBE_MAX; i++)
			{
				float d;

				if (!RP.p[i].used)
				{
					slot = i;
					break;
				}

				d = ProbeDist(RP.p[i].org, r_newrefdef.vieworg);

				if (d > best)
				{
					best = d;
					slot = i;
				}
			}
		}

		if (slot >= 0)
		{
			probe_t *pr = &RP.p[slot];
			mleaf_t *leaf;

			pr->org[0] = (cell[0] + 0.5f) * PROBE_CELL;
			pr->org[1] = (cell[1] + 0.5f) * PROBE_CELL;
			pr->org[2] = r_newrefdef.vieworg[2];

			if (ProbeSolid(pr->org))
			{
				VectorCopy(r_newrefdef.vieworg, pr->org);
			}

			leaf = Mod_PointInLeaf(pr->org, gl3_worldmodel->nodes);
			pr->cluster = leaf ? leaf->cluster : -1;
			memcpy(pr->cell, cell, sizeof(pr->cell));
			pr->used = true;
			pr->faces = 0;
			pr->fade = 0;
			ProbeBox(pr);

			if (!pr->tex)
			{
				pr->tex = ProbeTexture(RP.fmt);
			}

			RP.capturing = slot;
			RP.waited = 0;
		}
	}

	/* a face of the probe in the making; held back while dynamic lights burn, at most 30 frames */
	if (RP.capturing >= 0)
	{
		probe_t *pr = &RP.p[RP.capturing];

		if ((r_newrefdef.num_dlights > 0) && (RP.waited < 30))
		{
			RP.waited++;
		}
		else
		{
			GL3_Draw3DBatchesNow();
			ProbeFace(pr, pr->faces);

			if (++pr->faces == 6)
			{
				GL3_SelectTMU(GL_TEXTURE0 + PROBE_UNIT);
				glBindTexture(GL_TEXTURE_CUBE_MAP, pr->tex);
				glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
				GL3_SelectTMU(GL_TEXTURE0);
				RP.capturing = -1;
			}
		}
	}

	/* the fade-in of the ready probes */
	{
		static float last = -1;
		float dt = ((last < 0) || (r_newrefdef.time < last)) ? 0.0f : Q_min(r_newrefdef.time - last, 0.1f);

		last = r_newrefdef.time;

		for (i = 0; i < PROBE_MAX; i++)
		{
			if (RP.p[i].used && (RP.p[i].faces == 6))
			{
				RP.p[i].fade = Q_min(RP.p[i].fade + dt / 0.5f, 1.0f);
			}
		}
	}

	/* the four ready probes nearest to the eye */
	for (RP.nbind = 0; RP.nbind < 4; RP.nbind++)
	{
		int k = -1;

		best = 1e30f;

		for (i = 0; i < PROBE_MAX; i++)
		{
			int j;
			float d;

			if (!RP.p[i].used || (RP.p[i].faces < 6) || (RP.p[i].fade <= 0))
			{
				continue;
			}

			for (j = 0; j < RP.nbind; j++)
			{
				if (RP.bind[j] == i)
				{
					break;
				}
			}

			if (j < RP.nbind)
			{
				continue;
			}

			d = ProbeDist(RP.p[i].org, r_newrefdef.vieworg);

			if (d < best)
			{
				best = d;
				k = i;
			}
		}

		if (k < 0)
		{
			break;
		}

		RP.bind[RP.nbind] = k;
	}
}

/* the probes for another program in use (the Ghoul models' gloss): the same samplers and uniforms */
void
GL3_Probes_Uniforms(GLuint prog)
{
	ProbesUniforms(prog);
}

/* the probe samplers pc0..pc3 of a program on PROBE_UNIT.. (cube maps). Set once after the link: a sampler left
   unset stays on unit 0 beside a program's 2D "tex", and Mesa refuses every draw of such a program
   (GL_INVALID_OPERATION, "active samplers with a different type refer to the same texture image unit") */
void
GL3_Probes_BindSamplers(GLuint prog)
{
	static const char *const names[4] = {"pc0", "pc1", "pc2", "pc3"};
	int i;

	for (i = 0; i < 4; i++)
	{
		GLint loc = glGetUniformLocation(prog, names[i]);

		if (loc != -1)
		{
			glUniform1i(loc, PROBE_UNIT + i);
		}
	}
}

/* the probes for the SSR trace program: samplers pc0..pc3 on PROBE_UNIT.., their places and boxes */
static void
ProbesUniforms(GLuint prog)
{
	static const char *const names[4] = {"pc0", "pc1", "pc2", "pc3"};
	float pos[16], mn[16], mx[16];
	int i;

	memset(pos, 0, sizeof(pos));
	memset(mn, 0, sizeof(mn));
	memset(mx, 0, sizeof(mx));

	for (i = 0; i < 4; i++)
	{
		/* every sampler gets a cube map (an unused one repeats the nearest probe with weight 0) */
		const probe_t *pr = &RP.p[RP.bind[i < RP.nbind ? i : 0]];

		glUniform1i(GL3_UniformLoc(prog, names[i]), PROBE_UNIT + i);

		if (RP.nbind)
		{
			GL3_SelectTMU(GL_TEXTURE0 + PROBE_UNIT + i);
			glBindTexture(GL_TEXTURE_CUBE_MAP, pr->tex);
		}

		if (i < RP.nbind)
		{
			memcpy(&pos[i * 4], pr->org, sizeof(vec3_t));
			pos[i * 4 + 3] = pr->fade * pr->fade * (3.0f - 2.0f * pr->fade);
			memcpy(&mn[i * 4], pr->bmin, sizeof(vec3_t));
			memcpy(&mx[i * 4], pr->bmax, sizeof(vec3_t));
		}
	}

	GL3_SelectTMU(GL_TEXTURE0);
	glUniform4fv(GL3_UniformLoc(prog, "ppos"), 4, pos);
	glUniform4fv(GL3_UniformLoc(prog, "pmin"), 4, mn);
	glUniform4fv(GL3_UniformLoc(prog, "pmax"), 4, mx);
	glUniform1f(GL3_UniformLoc(prog, "pcount"), (float)RP.nbind);
}

qboolean
GL3_Mirror_InPass(void)
{
	return MR.inpass;
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_water_fog: under water the view sinks into the
 * water's colour with distance (the water fog of the Source engine): the
 * depth of the finished opaque view (with the models) turned into
 * 1 - exp(-distance / (92 units / r_om_water_fog)), at most 97 %, over
 * the scene but the weapon (stencil 0x80). The colour is a dark earthy
 * brown lit by the light at the eye.
 * ------------------------------------------------------------------ */

static struct
{
	GLuint prog;
	GLint u_rect, u_proj, u_fogc;
	qboolean failed;
} UW;
static cvar_t *r_om_water_fog;

static const char *uw_fs =
	"uniform sampler2D depthtex;\n"
	"uniform vec4 rect;\n"
	"uniform vec4 proj;\n"   /* projection C, D; depth range min, max */
	"uniform vec4 fogc;\n"   /* colour, 1 / distance scale */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float ndc = (z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0;\n"
	"	float d = proj.y / (ndc + proj.x);\n"
	"	outColor = vec4(fogc.rgb, clamp(1.0 - exp(-d * fogc.w), 0.0, 0.97));\n"
	"}\n";

/* ------------------------------------------------------------------
 * GFX-modern r_om_skyrays: light shafts from the moon or the sun
 *
 * The light painted on the sky box ("light" in pics/sky/<name>.txt) or else the map's sun (_sun_angle ...):
 * a quarter-size mask of the open sky around the light's place on the screen, blurred radially toward it, added
 * to the view in the light's colour - rays where hills, roofs, trees, characters and dark clouds cut the sky, and a
 * slow fan of streaks around the light even in the open sky (MGS5 at night; r_om_skyrays_intensity, the knobs in
 * r_om_skyrays_tune). Kept off what is already bright. Nothing when the light is behind the view, hidden, or unknown.
 * ------------------------------------------------------------------ */

static const char *skyrays_mask_fs =
	"uniform sampler2D depthtex;\n"
	"uniform vec4 proj;\n"   /* P22, P32, depth min, depth max */
	"uniform vec4 sun;\n"    /* light on the view (0..1), aspect, radius */
	"uniform vec4 texel;\n"  /* one full-size texel in uv */
	"uniform sampler2D scenetex;\n"
	"uniform vec4 lum;\n"   /* threshold, gain, 1 = the view's colour is there, the lit sky around it */
	"uniform vec4 streak;\n" /* amount, -, time */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"float sky(vec2 t)\n"
	"{\n"
	"	float z = texture(depthtex, t).r;\n"
	"	float ndc = (z - proj.z) / max(proj.w - proj.z, 1e-6) * 2.0 - 1.0;\n"
	"	return (proj.y / (ndc + proj.x)) > 20000.0 ? 1.0 : 0.0;\n" /* the sky box is 37 800 out */
	"}\n"
	"void main()\n"
	"{\n"
	"	float s = 0.25 * (sky(uv + texel.xy * vec2(-1.0, -1.0)) + sky(uv + texel.xy * vec2(1.0, -1.0)) +\n"
	"		sky(uv + texel.xy * vec2(-1.0, 1.0)) + sky(uv + texel.xy * vec2(1.0, 1.0)));\n"
	"	vec2 d = (vuv - sun.xy) * vec2(sun.z, 1.0);\n"
	"	float r2 = dot(d, d) / (sun.w * sun.w);\n"
	/* the source: the sky's own bright part (the moon and its halo; painted clouds in front of it break it up), or
	   a soft disc where the view's colour cannot be read */
	"	float m;\n"
	"	if (lum.z > 0.5)\n"
	"	{\n"
	"		vec3 c = texture(scenetex, uv).rgb;\n"
	"		float L = dot(c, vec3(0.299, 0.587, 0.114));\n"
	/* the core (moon, halo) plus the lit sky further out, weighted by its own brightness: dark clouds and
	   silhouettes in front of it leave the gaps that make the shafts (MGS5) */
	"		m = s * (max(L - lum.x, 0.0) * lum.y * exp(-r2) + pow(L, 1.5) * lum.w * exp(-r2 * 0.5));\n"
	"	}\n"
	"	else\n"
	"		m = s * (exp(-r2 * 4.0) * 0.5 + exp(-r2 * 30.0) * 0.6);\n"
	/* streaks: the light broken up by the angle around it, as haze and far cloud do (MGS5's rays fanning out even in
	   the open sky); drifts slowly */
	"	float a = atan(d.y, d.x);\n"
	"	float n = 0.5 + 0.5 * (0.45 * sin(a * 11.0 + streak.z * 0.07) + 0.35 * sin(a * 23.0 - streak.z * 0.05 + 1.7) +\n"
	"		0.20 * sin(a * 41.0 + streak.z * 0.03 + 4.1));\n"
	"	m *= mix(1.0, n * n * n * 3.2, streak.x);\n"
	"	outColor = vec4(m, m, m, 1.0);\n"
	"}\n";

static const char *skyrays_blur_fs =
	"uniform sampler2D masktex;\n"
	"uniform vec4 sun;\n"
	"uniform vec4 prm;\n"    /* decay, length, weight, jitter */
	"uniform sampler2D scenetex;\n"
	"uniform vec4 srect;\n"  /* the view in the scene texture (z = 0: none) */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	const int N = 64;\n"
	"	vec2 delta = (vuv - sun.xy) * prm.y / float(N);\n"
	/* a per-pixel offset along the ray instead of banding from the 64 steps */
	"	float j = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);\n"
	"	vec2 c = vuv - delta * j * prm.w;\n"
	"	float w = 1.0, sum = 0.0, norm = 0.0;\n"
	"	for (int i = 0; i < N; i++)\n"
	"	{\n"
	"		sum += texture(masktex, c).r * w;\n"
	"		norm += w;\n"
	"		w *= prm.x;\n"
	"		c -= delta;\n"
	"	}\n"
	"	float v = sum / norm * prm.z;\n"
	/* like a screen blend (the scene may be HDR, so done here): the light adds to the dark sky and silhouettes but
	   never burns out what is already bright (the moon, its halo) */
	"	if (srect.z > 0.0)\n"
	"	{\n"
	"		vec3 c = texture(scenetex, srect.xy + vuv * srect.zw).rgb;\n"
	"		v *= 1.0 - clamp(dot(c, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);\n"
	"	}\n"
	"	outColor = vec4(v, v, v, 1.0);\n"
	"}\n";

static const char *skyrays_add_fs =
	"uniform sampler2D raytex;\n"
	"uniform vec4 color;\n"
	"uniform vec4 sun;\n"   /* light on the view, aspect, the radius of its disc (no rays over the disc itself) */
	"uniform sampler2D depthtex;\n"
	"uniform vec4 drect;\n"  /* the view in the depth copy */
	"uniform vec4 proj;\n"   /* P22, P32, depth min, depth max */
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmissive;\n"
	"void main()\n"
	"{\n"
	"	float v = texture(raytex, vuv).r;\n"
	"	v = mix(v, v * v * (3.0 - 2.0 * min(v, 1.0)), color.a);\n" /* soft knee: faint edges fall away, the cores stay */
	"	vec2 d = (vuv - sun.xy) * vec2(sun.z, 1.0);\n"
	"	v *= smoothstep(sun.w * 0.6, sun.w * 1.6, length(d));\n"
	/* over buildings and hills only the air in front of them scatters: the rays at 40 % there (they ran down walls
	   in bright stripes, sudctf1) */
	"	float z = texture(depthtex, drect.xy + vuv * drect.zw).r;\n"
	"	float ndc = (z - proj.z) / max(proj.w - proj.z, 1e-6) * 2.0 - 1.0;\n"
	"	if ((proj.y / (ndc + proj.x)) < 20000.0) v *= 0.4;\n"
	"	float n = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;\n"
	"	outColor = vec4(max(color.rgb * v + n / 255.0, 0.0), 1.0);\n"
	"	outEmissive = vec4(0.0);\n"
	"}\n";

static struct
{
	qboolean failed;
	GLuint pmask, pblur, padd;
	GLuint tex[2], fbo[2];
	int w, h;
} SKR;

static cvar_t *r_om_skyrays, *r_om_skyrays_intensity, *r_om_skyrays_tune;

static void
SkyraysCvars(void)
{
#ifdef YQ2_GL3_GLES3
	r_om_skyrays = ri.Cvar_Get("r_om_skyrays", "1", CVAR_ARCHIVE); /* phones too: the pass copies the depth itself */
#else
	r_om_skyrays = ri.Cvar_Get("r_om_skyrays", "1", CVAR_ARCHIVE);
#endif
	r_om_skyrays_intensity = ri.Cvar_Get("r_om_skyrays_intensity", "1", CVAR_ARCHIVE);
	/* threshold, length, decay, strength (tuning; empty = the defaults) */
	r_om_skyrays_tune = ri.Cvar_Get("r_om_skyrays_tune", "", 0);
}

extern vec3_t vpn; /* gl3_main.c, the view of this frame */

static qboolean
SkyRaysTargets(int w, int h)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	int i;

	if (SKR.tex[0] && (SKR.w == w) && (SKR.h == h))
	{
		return true;
	}

	for (i = 0; i < 2; i++)
	{
		if (SKR.fbo[i]) glDeleteFramebuffers(1, &SKR.fbo[i]);
		if (SKR.tex[i]) glDeleteTextures(1, &SKR.tex[i]);
		SKR.tex[i] = NewTexture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, w, h, GL_LINEAR);
		glGenFramebuffers(1, &SKR.fbo[i]);
		glBindFramebuffer(GL_FRAMEBUFFER, SKR.fbo[i]);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, SKR.tex[i], 0);
		glDrawBuffers(1, one);

		if (!Complete("sky rays"))
		{
			glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
			SKR.failed = true;
			return false;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	SKR.w = w;
	SKR.h = h;
	return true;
}

static GLuint
SkyRaysAddProgram(void)
{
	GLuint v = CompilePost(GL_VERTEX_SHADER, post_vs), f = CompilePost(GL_FRAGMENT_SHADER, skyrays_add_fs), p = 0;
	GLint ok = 0;

	if (v && f)
	{
		p = glCreateProgram();
		glAttachShader(p, v);
		glAttachShader(p, f);
		GL3_Post_BindOutputs(p);
		glLinkProgram(p);
		glGetProgramiv(p, GL_LINK_STATUS, &ok);

		if (!ok)
		{
			glDeleteProgram(p);
			p = 0;
		}
	}

	if (v) glDeleteShader(v);
	if (f) glDeleteShader(f);
	return p;
}

/* r_om_skyrays without a "light" line for the sky: the sun or moon as the sky box paints it - the brightest spot of the
   faces, found once per map over a grid of directions above -10 degrees. The map's _sun_angle (the CSM sun) need not
   be where the artist painted it (sudctf1: the rays fanned out beside the sun disc). False where nothing stands out
   (overcast, a night without a moon): then the map's sun */
static qboolean
SkyPaintedSun(vec3_t dir, vec3_t color)
{
	enum { AZ = 192, EL = 64 };
	static const void *model;
	static qboolean found;
	static vec3_t fdir, fcol;
	gl3image_t *imgs[6];
	unsigned char *pix[6];
	int iw[6], ih[6], nimg = 0, x, y, k;
	float best = -1, lum[EL][AZ];
	int bx = 0, by = 0;
	double hist = 0;
	int nh = 0;

#ifndef YQ2_GL3_GLES3
	/* The world pointer can be reused across maps. Only rescan for the
	 * new air mode if the current map has no measurement yet. */
	if (airNatural && airSkyLuma < 0) model = NULL;
#endif
	if (model == (const void *)gl3_worldmodel)
	{
		if (found)
		{
			VectorCopy(fdir, dir);
			VectorCopy(fcol, color);
		}

		return found;
	}

	model = gl3_worldmodel;
	found = false;

#ifdef YQ2_GL3_GLES3
	return false; /* no texture read-back */
#else
	for (y = 0; y < EL; y++)
	{
		for (x = 0; x < AZ; x++)
		{
			float az = (x + 0.5f) / AZ * 2.0f * (float)M_PI, el = ((y + 0.5f) / EL * 100.0f - 10.0f) * (float)M_PI / 180.0f;
			float s, t;
			vec3_t d;
			gl3image_t *im;

			lum[y][x] = -1;
			VectorSet(d, cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
			im = GL3_SkyAt(d, &s, &t);

			if (!im)
			{
				continue;
			}

			for (k = 0; (k < nimg) && (imgs[k] != im); k++)
			{
			}

			if ((k == nimg) && (nimg < 6))
			{
				imgs[k] = im;
				pix[k] = NULL;
				GL3_SelectTMU(GL_TEXTURE0);
				GL3_Bind(im->texnum);
				iw[k] = ih[k] = 0;
				glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &iw[k]);
				glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &ih[k]);

				if ((iw[k] > 0) && (ih[k] > 0) && (iw[k] <= 4096) && (ih[k] <= 4096) &&
					(pix[k] = malloc((size_t)iw[k] * ih[k] * 4)))
				{
					glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix[k]);
				}

				nimg++;
			}

			if ((k < nimg) && pix[k])
			{
				const unsigned char *q = pix[k] + 4 * (Q_min((int)(t * ih[k]), ih[k] - 1) * iw[k] +
					Q_min((int)(s * iw[k]), iw[k] - 1));
				/* in whole numbers: a grey of 215 is 215 here (in floats 214.99998, under the threshold below - the
				   sudctf1 sun, painted 215 215 215, was missed and the rays came from the map's sun beside it) */
				float l = (float)(299 * q[0] + 587 * q[1] + 114 * q[2]) / 1000.0f;

				lum[y][x] = l;
				hist += l;
				nh++;

				if (l > best)
				{
					best = l;
					bx = x;
					by = y;
				}
			}
		}
	}

	/* A bright moon or a lit skyline alone doesn't turn night into day. */
	airSkyLuma = nh ? (float)(hist / nh) * gl3_skyscale : 0;
	/* a sun: near white and well above the sky around it */
	if ((nh > 0) && (best >= 215.0f) && (best >= hist / nh + 70.0f))
	{
		vec3_t acc = {0, 0, 0};
		float wsum = 0;
		int dx, dy;

		/* the centre of the bright spot around the brightest sample (within about 12 degrees) */
		for (dy = -8; dy <= 8; dy++)
		{
			for (dx = -6; dx <= 6; dx++)
			{
				int yy = by + dy, xx = (bx + dx + AZ) % AZ;
				float az, el, w;
				vec3_t d;

				if ((yy < 0) || (yy >= EL) || (lum[yy][xx] < best - 25.0f))
				{
					continue;
				}

				az = (xx + 0.5f) / AZ * 2.0f * (float)M_PI;
				el = ((yy + 0.5f) / EL * 100.0f - 10.0f) * (float)M_PI / 180.0f;
				VectorSet(d, cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el));
				w = lum[yy][xx] - (best - 25.0f) + 1.0f;
				VectorMA(acc, w, d, acc);
				wsum += w;
			}
		}

		if ((wsum > 0) && (VectorNormalize(acc) > 0))
		{
			float s, t;
			gl3image_t *im = GL3_SkyAt(acc, &s, &t);

			VectorCopy(acc, fdir);
			VectorSet(fcol, 1, 1, 1);

			for (k = 0; im && (k < nimg); k++)
			{
				if ((imgs[k] == im) && pix[k])
				{
					const unsigned char *q = pix[k] + 4 * (Q_min((int)(t * ih[k]), ih[k] - 1) * iw[k] +
						Q_min((int)(s * iw[k]), iw[k] - 1));
					float m = (float)Q_max(q[0], Q_max(q[1], q[2]));

					if (m > 0)
					{
						VectorSet(fcol, q[0] / m, q[1] / m, q[2] / m);
					}
				}
			}

			found = true;
			R_Printf(PRINT_DEVELOPER, "r_om_skyrays: the sky paints its light at (%.2f %.2f %.2f)\n", fdir[0], fdir[1], fdir[2]);
		}
	}

	for (k = 0; k < nimg; k++)
	{
		free(pix[k]);
	}

	gl3state.currenttexture = -1;

	if (found)
	{
		VectorCopy(fdir, dir);
		VectorCopy(fcol, color);
	}

	return found;
#endif
}

void
GL3_Post_SkyRays(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	vec3_t dir, color;
	float clip[4], sx, sy, facing, fade, aspect, rect[4], inten, edge;
	float tune_thr, tune_len, tune_decay, tune_str, tune_broad, tune_knee, tune_streak;
	const float *m;
	int k, w, h;
	qboolean painted;

	if (!r_om_skyrays)
		SkyraysCvars();

	if (!P.bound || SKR.failed || (r_om_skyrays->value <= 0) || !gl3_worldmodel || !P.depthfbo || !P.texdepthcopy ||
		(r_newrefdef.rdflags & (RDF_NOWORLDMODEL | RDF_UNDERWATER | SOF_RDF_IRGOGGLES)))
	{
		return;
	}

	/* the light: given for the sky, else found painted on it, else the map's sun */
	painted = GL3_SkyLight(dir, color) || SkyPaintedSun(dir, color);

	if (!painted && !GL3_CSM_SunDir(dir, color))
	{
		return;
	}

	facing = DotProduct(dir, vpn);

	if (facing <= 0.05f)
	{
		return;
	}

	/* where it is on the view: the direction through the view-projection (w = 0, a point at infinity) */
	m = &gl3state.uni3DData.transProjViewMat4.Elements[0][0];

	for (k = 0; k < 4; k++)
	{
		clip[k] = m[k] * dir[0] + m[4 + k] * dir[1] + m[8 + k] * dir[2];
	}

	if (clip[3] <= 1e-4f)
	{
		return;
	}

	sx = clip[0] / clip[3] * 0.5f + 0.5f;
	sy = clip[1] / clip[3] * 0.5f + 0.5f;

	/* fades out as it leaves the view (rays from a light just off the edge still show) */
	edge = Q_max(Q_max(-sx, sx - 1.0f), Q_max(-sy, sy - 1.0f));
	fade = Q_clamp(1.0f - edge / 0.35f, 0.0f, 1.0f) * Q_clamp((facing - 0.05f) / 0.3f, 0.0f, 1.0f);

	if (fade <= 0.0f)
	{
		return;
	}

	if (!SKR.pmask)
	{
		SKR.pmask = LinkPost(skyrays_mask_fs);
		SKR.pblur = LinkPost(skyrays_blur_fs);
		SKR.padd = SkyRaysAddProgram();

		if (!SKR.pmask || !SKR.pblur || !SKR.padd)
		{
			R_Printf(PRINT_ALL, "r_om_skyrays: shader failed, no light shafts\n");
			SKR.failed = true;
			return;
		}

		GL3_UseProgram(SKR.pmask);
		glUniform1i(glGetUniformLocation(SKR.pmask, "depthtex"), 0);
		glUniform1i(glGetUniformLocation(SKR.pmask, "scenetex"), 1);
		GL3_UseProgram(SKR.pblur);
		glUniform1i(glGetUniformLocation(SKR.pblur, "masktex"), 0);
		glUniform1i(glGetUniformLocation(SKR.pblur, "scenetex"), 1);
		GL3_UseProgram(SKR.padd);
		glUniform1i(glGetUniformLocation(SKR.padd, "raytex"), 0);
	}

	w = Q_max(P.vw / 4, 1);
	h = Q_max(P.vh / 4, 1);

	if (!SkyRaysTargets(w, h))
	{
		return;
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();

	/* the full depth of the view (models and effects included) */
	if (!P.depthfinal)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		P.depthfinal = true;
	}

	rect[0] = (float)P.vx / P.w;
	rect[1] = (float)P.vy / P.h;
	rect[2] = (float)P.vw / P.w;
	rect[3] = (float)P.vh / P.h;
	aspect = (float)P.vw / (float)Q_max(P.vh, 1);

	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_BLEND);
	glDisable(GL_SCISSOR_TEST);

	/* the view's colour so far (multisampled: resolved into the scene texture, as the water copy does; the end of
	   the view resolves again) */
	if (P.samples)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.resolvefbo[0]);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}

	{
		/* threshold, length, decay, strength, the lit sky around it, the knee, streaks */
		float t[7] = {0.30f, 1.0f, 0.975f, 1.2f, 0.3f, 0.4f, 0.7f};

		if (r_om_skyrays_tune->string[0])
		{
			sscanf(r_om_skyrays_tune->string, "%f %f %f %f %f %f %f", &t[0], &t[1], &t[2], &t[3], &t[4], &t[5],
				&t[6]);
		}

		tune_streak = t[6];

		tune_thr = t[0];
		tune_len = t[1];
		tune_decay = t[2];
		tune_str = t[3];
		tune_broad = t[4];
		tune_knee = t[5];
	}

	/* 1: the open sky around the light, a quarter of the size */
	glBindFramebuffer(GL_FRAMEBUFFER, SKR.fbo[0]);
	glViewport(0, 0, w, h);
	GL3_UseProgram(SKR.pmask);
	glUniform4fv(glGetUniformLocation(SKR.pmask, "rect"), 1, rect);
	glUniform4f(glGetUniformLocation(SKR.pmask, "proj"), gl3state.projMat3D.Elements[2][2],
		gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
	glUniform4f(glGetUniformLocation(SKR.pmask, "sun"), sx, sy, aspect, 0.55f);
	glUniform4f(glGetUniformLocation(SKR.pmask, "texel"), 1.5f / P.w, 1.5f / P.h, 0, 0);
	glUniform4f(glGetUniformLocation(SKR.pmask, "lum"), tune_thr, 1.0f / Q_max(1.0f - tune_thr, 0.05f),
		P.texcolor ? 1.0f : 0.0f, tune_broad);
	glUniform4f(glGetUniformLocation(SKR.pmask, "streak"), Q_clamp(tune_streak, 0.0f, 1.0f), 0,
		r_newrefdef.time, 0);
	BindTex(GL_TEXTURE1, P.texcolor);
	BindTex(GL_TEXTURE0, P.texdepthcopy);
	DrawQuad();

	/* 2: blurred toward the light */
	glBindFramebuffer(GL_FRAMEBUFFER, SKR.fbo[1]);
	GL3_UseProgram(SKR.pblur);
	glUniform4f(glGetUniformLocation(SKR.pblur, "rect"), 0, 0, 1, 1);
	glUniform4f(glGetUniformLocation(SKR.pblur, "sun"), sx, sy, aspect, 0);
	glUniform4f(glGetUniformLocation(SKR.pblur, "prm"), tune_decay, tune_len, 1.6f, 1.0f);
	if (P.texcolor)
	{
		glUniform4fv(glGetUniformLocation(SKR.pblur, "srect"), 1, rect);
	}
	else
	{
		glUniform4f(glGetUniformLocation(SKR.pblur, "srect"), 0, 0, 0, 0);
	}
	BindTex(GL_TEXTURE1, P.texcolor);
	BindTex(GL_TEXTURE0, SKR.tex[0]);
	DrawQuad();

	/* 3: added to the view in the light's colour */
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	glDrawBuffers(1, one);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	/* half of the first tuning: the irq1a sun "washed everything out" even at the menu's 0.7 (the slider keeps its
	   scale: 2 is the old strength) */
	inten = Q_clamp(r_om_skyrays_intensity->value, 0.0f, 4.0f) * fade * tune_str * (painted ? 0.25f : 0.3f);
	GL3_UseProgram(SKR.padd);
	glUniform4f(glGetUniformLocation(SKR.padd, "rect"), 0, 0, 1, 1);
	/* the disc: the painted moon is about 4 degrees across in radius (train); half a degree for a sun */
	glUniform4f(glGetUniformLocation(SKR.padd, "sun"), sx, sy, aspect,
		0.5f * tanf((painted ? 4.5f : 1.0f) * (float)M_PI / 180.0f) / tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f));
	glUniform4f(glGetUniformLocation(SKR.padd, "color"), color[0] * inten, color[1] * inten, color[2] * inten,
		Q_clamp(tune_knee, 0.0f, 1.0f));
	glUniform1i(glGetUniformLocation(SKR.padd, "depthtex"), 1);
	glUniform4fv(glGetUniformLocation(SKR.padd, "drect"), 1, rect);
	glUniform4f(glGetUniformLocation(SKR.padd, "proj"), gl3state.projMat3D.Elements[2][2],
		gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
	BindTex(GL_TEXTURE1, P.texdepthcopy);
	BindTex(GL_TEXTURE0, SKR.tex[1]);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE);
	DrawQuad();
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);

	SceneBuffers();
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	P.depthcopied = true;
}

void
GL3_Post_Underwater(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	qboolean under;
	float col[3], light[3], rect[4], scale;
	int k;

	if (!r_om_water_fog)
	{
		r_om_water_fog = ri.Cvar_Get("r_om_water_fog", "1", CVAR_ARCHIVE);
	}

	if (!P.bound || UW.failed || (r_om_water_fog->value <= 0) || !gl3_worldmodel || !P.depthfbo ||
		!P.texdepthcopy || (r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		return;
	}

	under = (r_newrefdef.rdflags & RDF_UNDERWATER) != 0;

	if (!under)
	{
		mleaf_t *leaf = Mod_PointInLeaf(r_newrefdef.vieworg, gl3_worldmodel->nodes);

		under = leaf && (leaf->contents & (CONTENTS_WATER | CONTENTS_SLIME));
	}

	if (!under)
	{
		return;
	}

	if (!UW.prog)
	{
		UW.prog = LinkPost(uw_fs);

		if (!UW.prog)
		{
			UW.failed = true;
			return;
		}

		UW.u_rect = glGetUniformLocation(UW.prog, "rect");
		UW.u_proj = glGetUniformLocation(UW.prog, "proj");
		UW.u_fogc = glGetUniformLocation(UW.prog, "fogc");
		GL3_UseProgram(UW.prog);
		glUniform1i(glGetUniformLocation(UW.prog, "depthtex"), 0);
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();

	/* the depth again, with the models and the sorted pass */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
	glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
		GL_DEPTH_BUFFER_BIT, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	glDrawBuffers(1, one);
	glViewport(P.vx, P.vy, P.vw, P.vh);

	GL3_SoF_LightPoint(r_newrefdef.vieworg, light, 255);

	{
		/* dark brown, the colour of earth and silt (the owner's choice: more real than the water textures'
		   blues and greens), in the light at the eye */
		static const float brown[3] = {0.20f, 0.13f, 0.07f};
		float l = Q_clamp((light[0] + light[1] + light[2]) / 3.0f, 0.35f, 1.5f);

		for (k = 0; k < 3; k++)
		{
			col[k] = brown[k] * l * 0.8f;
		}
	}

	/* 5 m (175 units: 64 units = 1.8 m) leave 15 % of the view: exp(-175 / 92) */
	scale = 92.0f / Q_clamp(r_om_water_fog->value, 0.1f, 8.0f);
	rect[0] = (float)P.vx / P.w;
	rect[1] = (float)P.vy / P.h;
	rect[2] = (float)P.vw / P.w;
	rect[3] = (float)P.vh / P.h;

	GL3_UseProgram(UW.prog);
	glUniform4fv(UW.u_rect, 1, rect);
	glUniform4f(UW.u_proj, gl3state.projMat3D.Elements[2][2], gl3state.projMat3D.Elements[3][2], gl3depthmin,
		gl3depthmax);
	glUniform4f(UW.u_fogc, col[0], col[1], col[2], 1.0f / scale);
	BindTex(GL_TEXTURE0, P.texdepthcopy);

	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_STENCIL_TEST);
	glStencilFunc(GL_EQUAL, 0, 0x80);
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	glStencilMask(0);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	DrawQuad();

	glDisable(GL_STENCIL_TEST);
	glStencilMask(0xff);
	glDisable(GL_BLEND);
	SceneBuffers();
	gl3state.currentlightmap = -1;
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	glDepthMask(GL_TRUE);
	glEnable(GL_DEPTH_TEST);
	P.depthcopied = true;
}

/* a new map: no plane from the old one */
void
GL3_Mirror_MapLoad(void)
{
	MR.numcand = MR.numplanes = 0;
	MR.candframe = 0;
	WR.numcand = 0;
	WR.candframe = 0;
	WR.on = false;
}

/* ------------------------------------------------------------------
 * GFX-modern r_om_water_quality 3: the planar reflection of water, as in
 * the Source engine. The level water faces note their plane while drawn
 * (gl3_liquid.c); of the planes the eye is above, the one that took the
 * most of the view gives the plane of the next frame. Before the world of
 * a view is drawn, the mirror pass draws the world, the brush entities and
 * the models from the eye mirrored in that plane (oblique near plane on
 * the water, PVS of the real eye, scissored to the water's box) into a
 * texture at r_om_water_reflscale of the scene size. The water shader
 * reads it at its window position moved by the ripples.
 * ------------------------------------------------------------------ */

static void
WaterDeleteTargets(void)
{
	if (WR.fbo) glDeleteFramebuffers(1, &WR.fbo);
	if (WR.tex) glDeleteTextures(1, &WR.tex);
	if (WR.rbdepth) glDeleteRenderbuffers(1, &WR.rbdepth);
	WR.fbo = WR.tex = WR.rbdepth = 0;
	WR.w = WR.h = 0;
}

static qboolean
WaterTargets(void)
{
	static const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
	float s = Q_clamp(r_om_water_reflscale->value, 0.25f, 1.0f);
	int w = Q_max((int)(P.w * s), 16), h = Q_max((int)(P.h * s), 16);

	if (WR.fbo && (WR.w == w) && (WR.h == h))
	{
		return true;
	}

	WaterDeleteTargets();
	WR.w = w;
	WR.h = h;
	WR.rbdepth = NewRenderbuffer(GL_DEPTH24_STENCIL8, w, h, 0);
	WR.tex = NewTexture(OM_RT_FMT, GL_RGBA, OM_RT_TYPE, w, h, GL_LINEAR);
	glGenFramebuffers(1, &WR.fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, WR.fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, WR.tex, 0);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, WR.rbdepth);
	glDrawBuffers(1, one);
	return Complete("water reflection");
}

/* a level water face facing up is drawn: its share of the view goes to the score of its height */
void
GL3_WaterRefl_Note(const float *plane, const float *mins, const float *maxs, const float *center, float area)
{
	float side, dist2, score;
	vec3_t c;
	int i;

	if (MR.inpass || (plane[2] < 0.99f))
	{
		return;
	}

	side = DotProduct(plane, r_newrefdef.vieworg) - plane[3];

	if (side < 2)
	{
		return;
	}

	VectorSubtract(center, r_newrefdef.vieworg, c);
	dist2 = Q_max(DotProduct(c, c), 1.0f);
	score = area * (side / sqrtf(dist2)) / dist2;

	for (i = 0; i < WR.numcand; i++)
	{
		if (fabsf(WR.cand[i].plane[3] - plane[3]) < 2.0f)
		{
			int a;

			WR.cand[i].score += score;

			for (a = 0; a < 3; a++)
			{
				WR.cand[i].box[a] = Q_min(WR.cand[i].box[a], mins[a]);
				WR.cand[i].box[3 + a] = Q_max(WR.cand[i].box[3 + a], maxs[a]);
			}

			return;
		}
	}

	if (WR.numcand < WATER_CANDS)
	{
		mirrorcand_t *m = &WR.cand[WR.numcand++];

		m->plane[0] = 0;
		m->plane[1] = 0;
		m->plane[2] = 1;
		m->plane[3] = plane[3];
		m->score = score;
		VectorCopy(mins, m->box);
		m->box[3] = maxs[0];
		m->box[4] = maxs[1];
		m->box[5] = maxs[2];
	}
}

/* before the world of the view, after the mirrors (gl3_main.c) */
void
GL3_WaterRefl_Render(void)
{
	static cvar_t *water, *quality;
	mirrorcand_t cand[WATER_CANDS];
	int numcand = (WR.candframe == 1) ? WR.numcand : 0, best = -1, i;
	qboolean was = WR.on;
	float off[4] = {0, 0, 0, 0}, zero[4] = {0, 0, 0, 0};

	if (!water)
	{
		water = ri.Cvar_Get("r_om_water", "1", CVAR_ARCHIVE);
		quality = ri.Cvar_Get("r_om_water_quality", "2", CVAR_ARCHIVE);
		r_om_water_reflscale = ri.Cvar_Get("r_om_water_reflscale", "0.5", CVAR_ARCHIVE);
	}

	memcpy(cand, WR.cand, sizeof(cand));
	WR.numcand = 0;
	WR.candframe = 1;
	WR.on = false;

	if (WR.failed || !water->value || (quality->value < 3) || !P.bound || (r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		return;
	}

	for (i = 0; i < numcand; i++)
	{
		/* the plane of the last frame keeps its place unless another takes clearly more of the view */
		if (was && (fabsf(cand[i].plane[3] - WR.plane[3]) < 2.0f))
		{
			cand[i].score *= 1.5f;
		}

		if ((r_newrefdef.vieworg[2] - cand[i].plane[3] >= 2) && ((best < 0) || (cand[i].score > cand[best].score)))
		{
			best = i;
		}
	}

	if (best < 0)
	{
		return;
	}

	if (!WaterTargets())
	{
		WR.failed = true;
		glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
		return;
	}

	memcpy(WR.plane, cand[best].plane, sizeof(WR.plane));
	memcpy(WR.box, cand[best].box, sizeof(WR.box));
	/* the swell lifts the surface by up to about 2 units: the box a little higher */
	WR.box[5] += 10;

	GL3_Draw3DBatchesNow();
	/* no mirror images inside the pass (their window positions are the real eye's) */
	GL3_SoF_MirrorUniforms(off, zero, zero, zero, 0, 0);
	WR.inpass = true;
	WR.on = MirrorPass(WR.plane, WR.plane[3], WR.fbo, WR.box, WR.w, WR.h, 1.0f);
	WR.inpass = false;

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	gl3_drawsamples = P.samples;
	SceneBuffers();
	glViewport(P.vx, P.vy, P.vw, P.vh);
	gl3state.currentlightmap = -1;
	gl3state.currenttexture = -1;

	if (MR.lset)
	{
		GL3_SoF_MirrorUniforms(MR.lon, MR.lplanes[0], MR.lplanes[1], MR.lrect, MR.tex[0], MR.tex[1]);
	}
}

/* the reflection for a water face on plane (normal up, dist): its texture and 1 / the scene target size; false
   when this plane has none this frame (or inside a mirror pass) */
qboolean
GL3_WaterRefl_For(const float *plane, GLuint *tex, float *rect)
{
	if (!WR.on || MR.inpass || (plane[2] < 0.99f) || (fabsf(plane[3] - WR.plane[3]) > 2.0f))
	{
		return false;
	}

	*tex = WR.tex;
	rect[0] = 1.0f / P.w;
	rect[1] = 1.0f / P.h;
	return true;
}

/* inside the water's own reflection pass: its faces on that plane are not drawn (they would read the texture being
   drawn, and the near plane cuts them anyway) */
qboolean
GL3_WaterRefl_Skip(float dist)
{
	return WR.inpass && (fabsf(dist - WR.plane[3]) < 2.0f);
}

/* a new map is loading: the volumetric fog program is compiled now, not when the first fog comes into view (a
   50 ms stall in the middle of kos1) */
void
GL3_Post_MapLoad(void)
{
#ifndef YQ2_GL3_GLES3
	airBuilt = -1;
	airSkyLuma = -1;
#endif
	S.givalid = false;
	/* the reflection probes belong to the old map. gl3_worldmodel is always mod_known[0], so GL3_Probes_Frame never
	   saw a new map by its pointer: a probe still being captured kept the old map's PVS cluster, and
	   GL3_MarkLeaves read the new map's vis table with it (a crash in the first frames of the next map) */
	RP.world = NULL;

	VolFogCvars();

	if (r_om_volfog->value)
	{
		VolFogProgram();
	}
}

/* ------------------------------------------------------------------
 * E19 r_om_fogpix: the regions' fog over the world and the sky, per pixel from the depth of the world (the models,
 * effects, glass and water drawn later fog themselves with the same omRegionFog). Replaces the overlay drawn on the
 * faces of a region, the far wall and the linear fog of gl_fogmode 1.
 * ------------------------------------------------------------------ */
static const char *rf_fs =
	OM_REGIONFOG_GLSL
	"uniform vec2 mist;\n"      /* survival density; include region table */
	"uniform sampler2D depthtex;\n"
	"uniform vec4 proj;\n"      /* projection C, D; depth range min, max */
	"uniform vec3 fwd;\n"
	"uniform vec3 rgt;\n"
	"uniform vec3 upv;\n"
	"uniform vec2 tanxy;\n"
	"uniform vec3 eyep;\n"
	"in vec2 uv;\n"
	"in vec2 vuv;\n"
	"out vec4 outColor;\n"
	"out vec4 outEmis;\n"
	"void main()\n"
	"{\n"
	"	float z = texture(depthtex, uv).r;\n"
	"	float ez = proj.y / ((z - proj.z) / (proj.w - proj.z) * 2.0 - 1.0 + proj.x);\n"
	"	vec2 n = vuv * 2.0 - 1.0;\n"
	"	vec3 p = eyep + (fwd + n.x * tanxy.x * rgt + n.y * tanxy.y * upv) * ez;\n"
	"	vec4 F = mist.y > 0.5 ? omRegionFog(p) : vec4(0.0);\n"
	"	if (mist.x > 0.0) {\n"
	"		vec3 ray = p - eyep;\n"
	"		float dist = length(ray);\n"
	"		float h = ray.z / max(dist, 1.0);\n"
	"		float edge = mix(1600.0, 512.0, mist.x);\n"
	"		float a = mist.x * smoothstep(110.0, edge, dist);\n"
	"		vec3 air = mix(vec3(0.20,0.26,0.31), vec3(0.49,0.59,0.67), smoothstep(-0.38,0.55,h));\n"
	"		F = mix(F, vec4(air, 1.0), a);\n"
	"	}\n"
	"	if (F.a < 0.002)\n"
	"		discard;\n"
	"	outColor = F;\n"             /* premultiplied: scene x (1 - a) + colour x a */
	"	outEmis = vec4(0.0, 0.0, 0.0, F.a);\n" /* what glows behind the fog glows less */
	"}\n";

static GLuint rfprog;
static qboolean rffailed;

qboolean
GL3_Post_VolFogOwns(void)
{
#ifndef YQ2_GL3_GLES3
	if (V.marched && V.airCount && GL3_Fog_Radial())
		return false;
#endif
	return V.marched;
}

void
GL3_Post_RegionFog(void)
{
	static const GLenum two[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
	float fw = (float)P.w, fh = (float)P.h;
	vec3_t vf, vr, vu;

	/* The march may already own map fog. The event still needs world depth. */
	const float mist = ((r_newrefdef.rdflags & RDF_MIST_MASK) >> RDF_MIST_SHIFT) / 255.0f;
	const qboolean region = !GL3_Post_VolFogOwns() && GL3_Fog_PixOn();
	if (!P.bound || (!region && mist <= 0) || rffailed)
	{
		return;
	}

	if (!rfprog)
	{
		rfprog = WXLink(NULL, rf_fs, true);

		if (!rfprog)
		{
			rffailed = true;
			R_Printf(PRINT_ALL, "r_om_fogpix: the fog pass did not link, the old fog stays\n");
			return;
		}

		GL3_UseProgram(rfprog);
		glUniform1i(GL3_UniformLoc(rfprog, "omRFTab"), 17);
		glUniform1i(GL3_UniformLoc(rfprog, "depthtex"), 2);
	}

	GL3_Draw3DBatchesNow();
	GL3_FX_Flush();

	/* the world's depth (made for soft particles or the volumetric fog; else here) */
	if (!P.depthcopied)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, P.fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, P.depthfbo);
		glBlitFramebuffer(P.vx, P.vy, P.vx + P.vw, P.vy + P.vh, P.vx, P.vy, P.vx + P.vw, P.vy + P.vh,
			GL_DEPTH_BUFFER_BIT, GL_NEAREST);
		P.depthcopied = true;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, P.fbo);
	glViewport(P.vx, P.vy, P.vw, P.vh);
	glDrawBuffers(2, two);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

	GL3_UseProgram(rfprog);
	BindTex(GL_TEXTURE2, P.texdepthcopy);
	AngleVectors(r_newrefdef.viewangles, vf, vr, vu);
	glUniform4f(GL3_UniformLoc(rfprog, "rect"), P.vx / fw, P.vy / fh, P.vw / fw, P.vh / fh);
	glUniform4f(GL3_UniformLoc(rfprog, "proj"), gl3state.projMat3D.Elements[2][2],
		gl3state.projMat3D.Elements[3][2], gl3depthmin, gl3depthmax);
	glUniform3fv(GL3_UniformLoc(rfprog, "fwd"), 1, vf);
	glUniform3fv(GL3_UniformLoc(rfprog, "rgt"), 1, vr);
	glUniform3fv(GL3_UniformLoc(rfprog, "upv"), 1, vu);
	glUniform2f(GL3_UniformLoc(rfprog, "tanxy"), 1.0f / gl3state.projMat3D.Elements[0][0],
		1.0f / gl3state.projMat3D.Elements[1][1]);
	glUniform3fv(GL3_UniformLoc(rfprog, "eyep"), 1, r_newrefdef.vieworg);
	glUniform2f(GL3_UniformLoc(rfprog, "mist"), mist, region ? 1.0f : 0.0f);
	GL3_BindVAO(P.vao);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	P.radialComposited = region && GL3_Fog_Radial();

	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	SceneBuffers();
	GL3_SelectTMU(GL_TEXTURE7);
	glBindTexture(GL_TEXTURE_2D, P.texdepthcopy);
	GL3_SelectTMU(GL_TEXTURE0);
	gl3state.currenttexture = -1;
}

/* vid_restart: the program belongs to the old context */
static void
RFShutdown(void)
{
	if (rfprog)
	{
		glDeleteProgram(rfprog);
	}

	rfprog = 0;
	rffailed = false;
}
