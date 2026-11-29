/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * B2 (docs/impl/GFX-modern.md): additive fire, sparks and flashes sum as linear
 * light in their own target and are written into the scene once, after SSAO.
 * r_om_fxradiance 0 leaves the display-space add exactly as it was. The cvar
 * is not r_om_fxlight (lit smoke) and not r_om_fxhdr (the core boost that was
 * measured and removed).
 *
 * GLES and a non-HDR scene never attach the target. The wrapper still declares
 * the extra output; with the uniform at 0 the shaders take the old writes and
 * the output is discarded.
 */

#include "header/local.h"
#include "../../../common/header/om_fxcfg.h"

static cvar_t *r_om_fxradiance;

static struct
{
	qboolean attached;
	qboolean gaveup;
	int w, h, samples;
	int gw, gh;
	float seencv;
	GLuint scenefbo, fxtex, copytex, copyfbo;
	GLuint prog, progms, vao;
	GLint u_gam, u_gamms;
	int vx, vy, vw, vh;
	int noted;
	int capture; /* 1 from Begin until Composite; beams and weather after that stay a display add */
} F;

#ifndef GL_SAMPLE_SHADING
#define GL_SAMPLE_SHADING 0x8C36
#endif

#ifndef APIENTRY
#define APIENTRY
#endif

qboolean
GL3_FxLight_Wanted(qboolean hdr)
{
#ifdef YQ2_GL3_GLES3
	(void)hdr;
	return false;
#else
	if (!hdr)
	{
		return false;
	}

	if (!r_om_fxradiance)
	{
		r_om_fxradiance = ri.Cvar_Get("r_om_fxradiance", "1", CVAR_ARCHIVE);
	}

	return r_om_fxradiance->value != 0.0f;
#endif
}

qboolean
GL3_FxLight_Attached(void)
{
	return F.attached;
}

void
GL3_FxLight_Init(void)
{
	r_om_fxradiance = ri.Cvar_Get("r_om_fxradiance", "1", CVAR_ARCHIVE);
}

qboolean
GL3_FxLight_Pending(int w, int h, qboolean hdr)
{
	qboolean want = GL3_FxLight_Wanted(hdr);
	float cv = r_om_fxradiance ? r_om_fxradiance->value : 0.0f;

	if (cv != F.seencv)
	{
		/* a flip of the switch retries an allocation that failed before */
		F.gaveup = false;
		F.seencv = cv;
	}

	if (want == F.attached)
	{
		return false;
	}

	if (want && F.gaveup && (F.gw == w) && (F.gh == h))
	{
		return false;
	}

	return true;
}

#ifndef YQ2_GL3_GLES3

typedef void (APIENTRY *PFN_glMinSampleShading)(GLfloat);
static PFN_glMinSampleShading pMinSampleShading;

static const char *fx_vs =
	"#version 150\n"
	"void main()\n"
	"{\n"
	"	vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
	"	gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
	"}\n";

/* A zero light copies the scene sample. pow(pow(s, g), 1/g) is not exact, and
   a drift there would move every pixel of the TAA and reflection history. */
static const char *fx_fs =
	"#version 150\n"
	"uniform sampler2D scene;\n"
	"uniform sampler2D fx;\n"
	"uniform float gam;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	ivec2 p = ivec2(gl_FragCoord.xy);\n"
	"	vec4 s = texelFetch(scene, p, 0);\n"
	"	vec3 f = texelFetch(fx, p, 0).rgb;\n"
	"	float g = max(gam, 0.001);\n"
	"	if (!(f.r >= 0.0 && f.g >= 0.0 && f.b >= 0.0) ||\n"
	"		(f.r == 0.0 && f.g == 0.0 && f.b == 0.0))\n"
	"		outColor = s;\n"
	"	else\n"
	"	{\n"
	"		vec3 l = pow(max(s.rgb, vec3(0.0)), vec3(g)) + min(f, vec3(64.0));\n"
	"		outColor = vec4(clamp(pow(max(l, vec3(0.0)), vec3(1.0 / g)), 0.0, 64.0), s.a);\n"
	"	}\n"
	"}\n";

static const char *fx_fs_ms =
	"#version 150\n"
	"#extension GL_ARB_texture_multisample : enable\n"
	"#extension GL_ARB_sample_shading : enable\n"
	"uniform sampler2DMS scene;\n"
	"uniform sampler2DMS fx;\n"
	"uniform float gam;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	ivec2 p = ivec2(gl_FragCoord.xy);\n"
	"	vec4 s = texelFetch(scene, p, gl_SampleID);\n"
	"	vec3 f = texelFetch(fx, p, gl_SampleID).rgb;\n"
	"	float g = max(gam, 0.001);\n"
	"	if (!(f.r >= 0.0 && f.g >= 0.0 && f.b >= 0.0) ||\n"
	"		(f.r == 0.0 && f.g == 0.0 && f.b == 0.0))\n"
	"		outColor = s;\n"
	"	else\n"
	"	{\n"
	"		vec3 l = pow(max(s.rgb, vec3(0.0)), vec3(g)) + min(f, vec3(64.0));\n"
	"		outColor = vec4(clamp(pow(max(l, vec3(0.0)), vec3(1.0 / g)), 0.0, 64.0), s.a);\n"
	"	}\n"
	"}\n";

static GLuint
FxCompile(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;

	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_fxradiance: shader compile failed: %s\n", log);
		glDeleteShader(s);
		return 0;
	}

	return s;
}

static GLuint
FxLink(const char *frag, GLint *ugam)
{
	GLuint v = FxCompile(GL_VERTEX_SHADER, fx_vs);
	GLuint f = FxCompile(GL_FRAGMENT_SHADER, frag);
	GLuint p;
	GLint ok = 0;

	if (!v || !f)
	{
		if (v)
		{
			glDeleteShader(v);
		}

		if (f)
		{
			glDeleteShader(f);
		}

		return 0;
	}

	p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	glBindFragDataLocation(p, 0, "outColor");
	glLinkProgram(p);
	glDeleteShader(v);
	glDeleteShader(f);
	glGetProgramiv(p, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(p, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "r_om_fxradiance: link failed: %s\n", log);
		glDeleteProgram(p);
		return 0;
	}

	*ugam = glGetUniformLocation(p, "gam");
	GL3_UseProgram(p);
	glUniform1i(glGetUniformLocation(p, "scene"), 0);
	glUniform1i(glGetUniformLocation(p, "fx"), 1);
	return p;
}

static qboolean
FxEnsure(qboolean ms)
{
	if (!F.vao)
	{
		glGenVertexArrays(1, &F.vao);
	}

	if (ms)
	{
		if (!F.progms)
		{
			F.progms = FxLink(fx_fs_ms, &F.u_gamms);
		}

		return F.progms != 0;
	}

	if (!F.prog)
	{
		F.prog = FxLink(fx_fs, &F.u_gam);
	}

	return F.prog != 0;
}

static qboolean
FxShadeReady(void)
{
	if (!pMinSampleShading)
	{
		pMinSampleShading = (PFN_glMinSampleShading)GL3_GetProcAddress("glMinSampleShading");

		if (!pMinSampleShading)
		{
			/* the context is 3.2, so the entry point may only exist under the extension name */
			pMinSampleShading = (PFN_glMinSampleShading)GL3_GetProcAddress("glMinSampleShadingARB");
		}
	}

	return pMinSampleShading != NULL;
}

static void
FxWipe(GLuint scene, int samples)
{
	if (scene)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, scene);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3,
			samples ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D, 0, 0);
	}

	if (F.fxtex)
	{
		glDeleteTextures(1, &F.fxtex);
	}

	if (F.copytex)
	{
		glDeleteTextures(1, &F.copytex);
	}

	if (F.copyfbo)
	{
		glDeleteFramebuffers(1, &F.copyfbo);
	}

	F.fxtex = F.copytex = F.copyfbo = 0;
	F.attached = false;
	F.scenefbo = 0;
	F.noted = 0;
}

static GLuint
FxNewTex(int samples, int w, int h)
{
	GLuint t = 0;

	glGenTextures(1, &t);

	if (samples > 0)
	{
		glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, t);
		glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, GL_RGBA16F, w, h, GL_TRUE);
	}
	else
	{
		glBindTexture(GL_TEXTURE_2D, t);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_HALF_FLOAT, NULL);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}

	return t;
}

static void
FxGiveUp(int w, int h, GLuint scene, int samples, const char *why)
{
	FxWipe(scene, samples);

	if (scene)
	{
		glBindFramebuffer(GL_FRAMEBUFFER, scene);
	}

	F.gaveup = true;
	F.gw = w;
	F.gh = h;
	R_Printf(PRINT_ALL, "r_om_fxradiance: off (%s)\n", why);
}

#endif /* !YQ2_GL3_GLES3 */

void
GL3_FxLight_Detach(void)
{
#ifndef YQ2_GL3_GLES3
	if (F.scenefbo || F.fxtex || F.copytex || F.copyfbo)
	{
		GLint cur = 0;
		GLuint doomed = F.copyfbo;
		GLuint scene = F.attached ? F.scenefbo : 0;
		int samples = F.samples;

		glGetIntegerv(GL_FRAMEBUFFER_BINDING, &cur);
		FxWipe(scene, samples);

		if (cur && ((GLuint)cur != doomed))
		{
			glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)cur);
		}
		else if (scene)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, scene);
		}
	}
#endif
	F.attached = false;
	F.scenefbo = 0;
	F.noted = 0;
}

qboolean
GL3_FxLight_Attach(GLuint fbo, int w, int h, int samples, qboolean hdr)
{
#ifndef YQ2_GL3_GLES3
	GLenum tgt, st;
	static const GLenum one = GL_COLOR_ATTACHMENT0;

	GL3_FxLight_Detach();

	if (!GL3_FxLight_Wanted(hdr) || !fbo || (w < 1) || (h < 1))
	{
		return false;
	}

	if ((samples > 0) && !FxShadeReady())
	{
		FxGiveUp(w, h, 0, 0, "no sample shading; MSAA would be lost");
		return false;
	}

	if (!FxEnsure(samples > 0))
	{
		FxGiveUp(w, h, 0, 0, "shader did not link");
		return false;
	}

	tgt = samples ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
	F.fxtex = FxNewTex(samples, w, h);
	F.copytex = FxNewTex(samples, w, h);
	glGenFramebuffers(1, &F.copyfbo);
	glBindFramebuffer(GL_FRAMEBUFFER, F.copyfbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tgt, F.copytex, 0);
	glDrawBuffers(1, &one);
	st = glCheckFramebufferStatus(GL_FRAMEBUFFER);

	if (st != GL_FRAMEBUFFER_COMPLETE)
	{
		FxGiveUp(w, h, fbo, samples, "copy target incomplete");
		return false;
	}

	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3, tgt, F.fxtex, 0);
	st = glCheckFramebufferStatus(GL_FRAMEBUFFER);

	if (st != GL_FRAMEBUFFER_COMPLETE)
	{
		FxGiveUp(w, h, fbo, samples, "scene target incomplete with the light attachment");
		return false;
	}

	F.attached = true;
	F.scenefbo = fbo;
	F.w = w;
	F.h = h;
	F.samples = samples;
	F.gaveup = false;
	GL3_UseProgram(0);
	GL3_SelectTMU(GL_TEXTURE0);
	gl3state.currenttexture = -1;
	R_Printf(PRINT_ALL, "r_om_fxradiance: linear light target %dx%d, %d sample%s\n",
		w, h, samples, samples ? "s" : "");
	return true;
#else
	(void)fbo;
	(void)w;
	(void)h;
	(void)samples;
	(void)hdr;
	return false;
#endif
}

void
GL3_FxLight_Shutdown(void)
{
	if ((F.prog && (gl3state.currentShaderProgram == F.prog)) ||
		(F.progms && (gl3state.currentShaderProgram == F.progms)))
	{
		GL3_UseProgram(0);
	}

	if (gl3state.currentVAO == F.vao)
	{
		gl3state.currentVAO = 0;
	}

	GL3_FxLight_Detach();

#ifndef YQ2_GL3_GLES3
	if (F.prog)
	{
		glDeleteProgram(F.prog);
	}

	if (F.progms)
	{
		glDeleteProgram(F.progms);
	}

	if (F.vao)
	{
		glDeleteVertexArrays(1, &F.vao);
	}

	pMinSampleShading = NULL;
#endif
	memset(&F, 0, sizeof(F));
}

void
GL3_FxLight_Begin(int x, int y, int w, int h)
{
	F.vx = x;
	F.vy = y;
	F.vw = w;
	F.vh = h;
	F.noted = 0;
	F.capture = 1;

#ifndef YQ2_GL3_GLES3
	if (F.attached)
	{
		static const GLenum one = GL_COLOR_ATTACHMENT3;
		static const float zero[4] = {0, 0, 0, 0};

		/* draw-buffer index 0, because the list is only attachment 3 */
		glColorMaski(3, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glDrawBuffers(1, &one);
		glClearBufferfv(GL_COLOR, 0, zero);
		GL3_Post_SceneDrawBuffers();
		glReadBuffer(GL_COLOR_ATTACHMENT0);
	}
#endif
}

void
GL3_FxLight_Composite(void)
{
	/* weather, beams and lightning run after this and must keep the display add */
	F.capture = 0;
#ifndef YQ2_GL3_GLES3
	GLuint prevprog, prevvao, prog;
	GLenum tgt;
	GLboolean a2c;
	float g;
	static const GLenum one = GL_COLOR_ATTACHMENT0;

	/* a view that is not in the post framebuffer (a menu model) must not composite into the scene target */
	if (!F.attached || !gl3post.active || !F.noted || (F.vw <= 0) || (F.vh <= 0))
	{
		return;
	}

	prog = F.samples ? F.progms : F.prog;

	if (!prog || !F.vao || !F.copytex || !F.fxtex || !F.scenefbo)
	{
		return;
	}

	F.noted = 0;
	g = OM_FxCfg_Live("hdr_gamma");

	if (g < 0.001f)
	{
		g = 2.2f;
	}

	prevprog = gl3state.currentShaderProgram;
	prevvao = gl3state.currentVAO;
	tgt = F.samples ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;
	a2c = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);

	/* the scene colour is the draw target of this pass, so the shader reads a copy */
	glBindFramebuffer(GL_READ_FRAMEBUFFER, F.scenefbo);
	glReadBuffer(GL_COLOR_ATTACHMENT0);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, F.copyfbo);
	glBlitFramebuffer(F.vx, F.vy, F.vx + F.vw, F.vy + F.vh, F.vx, F.vy, F.vx + F.vw, F.vy + F.vh,
		GL_COLOR_BUFFER_BIT, GL_NEAREST);

	glBindFramebuffer(GL_FRAMEBUFFER, F.scenefbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3, tgt, 0, 0);
	glDrawBuffers(1, &one);
	glViewport(F.vx, F.vy, F.vw, F.vh);
	glDisable(GL_DEPTH_TEST);
	glDepthMask(GL_FALSE);
	glDisable(GL_BLEND);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);

	if (a2c)
	{
		glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
	}

	glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(tgt, F.copytex);
	GL3_SelectTMU(GL_TEXTURE1);
	glBindTexture(tgt, F.fxtex);
	GL3_BindVAO(F.vao);
	GL3_UseProgram(prog);
	glUniform1f(F.samples ? F.u_gamms : F.u_gam, g);

	if (F.samples)
	{
		glEnable(GL_SAMPLE_SHADING);
		pMinSampleShading(1.0f);
	}

	glDrawArrays(GL_TRIANGLES, 0, 3);

	if (F.samples)
	{
		glDisable(GL_SAMPLE_SHADING);
	}

	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT3, tgt, F.fxtex, 0);
	GL3_Post_SceneDrawBuffers();
	glReadBuffer(GL_COLOR_ATTACHMENT0);

	if (a2c)
	{
		glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
	}

	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_DEPTH_TEST);
	glDepthMask(GL_TRUE);
	glViewport(F.vx, F.vy, F.vw, F.vh);
	GL3_SelectTMU(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
	GL3_SelectTMU(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
	gl3state.currenttexture = -1;
	GL3_UseProgram(prevprog);
	GL3_BindVAO(prevvao);
#endif
}

void
GL3_FxLight_Feed(float out[4], qboolean light, qboolean modulate)
{
	out[0] = out[1] = out[2] = out[3] = 0.0f;

	/* mirrors, probes and the water reflection keep the display add. So does a view that is not
	   drawn into the post framebuffer: the light target belongs to the scene, and black in the window would hide the effect. */
	if (!F.attached || !gl3post.active || !F.capture || GL3_Mirror_InPass())
	{
		return;
	}

	if (light)
	{
		out[1] = OM_FxCfg_Live("hdr_gamma");

		if (out[1] < 0.001f)
		{
			out[1] = 2.2f;
		}

		out[2] = 1.0f;
		F.noted = 1;
	}
	else if (modulate)
	{
		out[3] = 1.0f;
	}
}
