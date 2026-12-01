/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Full-auto bullet trails. One camera-facing ribbon per shot, drawn by
 * om_tracer_fs: a white-hot core, a yellow falloff (the F.E.A.R. streak),
 * a refraction of the resolved scene along the trail, and a slight
 * per-channel fringe that fades with the tracer's age. The ribbon is a
 * hairline. Not a stretched beam sprite. Sky flak stays in gl3_post.c.
 */

#include "header/local.h"
#include "../../../common/header/om_tracer.h"

extern vec3_t vright; /* gl3_main.c, the view of this frame */
extern vec3_t vup;

static const char *om_tracer_vs =
	"in vec3 position;\n"
	"in vec2 texCoord;\n"
	"in vec2 omAge;\n"
	"uniform mat4 vp;\n"
	"out vec2 vUV;\n"
	"out float vAge;\n"
	"out float vFade;\n"
	"void main()\n"
	"{\n"
	"	vUV = texCoord;\n"
	"	vAge = omAge.x;\n"
	"	vFade = omAge.y;\n"
	"	gl_Position = vp * vec4(position, 1.0);\n"
	"}\n";

/* Compiled as the full-auto tracer program. `scene` is the resolved copy of
   the view (GL3_Post_GlassCopy, bound on texture unit 11). */
static const char *om_tracer_fs =
	"uniform sampler2D scene;\n"
	"uniform vec2 invRes;\n"
	"in vec2 vUV;\n"
	"in float vAge;\n"
	"in float vFade;\n"
	"out vec4 outColor;\n"
	"void main()\n"
	"{\n"
	"	float across = abs(vUV.x * 2.0 - 1.0);\n"
	"	float along = vUV.y;\n"
	"	float ends = smoothstep(0.0, 0.08, along) * (1.0 - smoothstep(0.92, 1.0, along));\n"
	"	float core = exp(-across * across * 90.0);\n"
	"	float glow = exp(-across * across * 22.0);\n"
	"	vec3 hot = vec3(1.0, 0.98, 0.86);\n"
	"	vec3 fear = vec3(1.0, 0.78, 0.12);\n"
	"	vec3 falloff = mix(fear, hot, core);\n"
	"	float age = clamp(vAge, 0.0, 1.0);\n"
	"	float fade = clamp(vFade, 0.0, 1.0) * ends;\n"
	"	vec2 uv = gl_FragCoord.xy * invRes;\n"
	"	vec2 axis = vec2(dFdx(along), dFdy(along));\n"
	"	float alen = length(axis);\n"
	"	vec2 dir = (alen > 1e-5) ? (axis / alen) : vec2(1.0, 0.0);\n"
	"	float wake = (1.0 - across) * fade;\n"
	"	float bend = wake * 1.2;\n"
	"	float fringe = wake * 0.35 * (1.0 - age);\n"
	"	vec2 off = dir * bend * invRes;\n"
	"	vec2 fr = dir * fringe * invRes;\n"
	"	vec3 refr;\n"
	"	refr.r = texture(scene, uv + off + fr).r;\n"
	"	refr.g = texture(scene, uv + off).g;\n"
	"	refr.b = texture(scene, uv + off - fr).b;\n"
	"	vec3 glowCol = falloff * (core * 3.6 + glow * 0.70) * fade;\n"
	"	float a = clamp((glow * 0.65 + core) * fade, 0.0, 1.0);\n"
	"	if (a < 0.03)\n"
	"		discard;\n"
	"	outColor = vec4(refr + glowCol, a);\n"
	"}\n";

static GLuint prog, vao, vbo;
static int context = -1;
static GLint u_vp, u_scene, u_inv;
static om_tracer_seg_t segs[OM_TRACER_DRAW_MAX];
static int nsegs;

static GLuint
CompileOne(GLenum type, const char *src)
{
#ifdef YQ2_GL3_GLES3
	const char *version = GL3_GLES_HEADER;
#else
	const char *version = "#version 150\n";
#endif
	const char *srcs[2] = {version, src};
	GLuint s = glCreateShader(type);
	GLint ok = 0;

	glShaderSource(s, 2, srcs, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "GL3 auto tracer: shader compile failed: %s\n", log);
		glDeleteShader(s);
		return 0;
	}

	return s;
}

static qboolean
Ensure(void)
{
	GLuint vs, fs;
	GLint ok = 0;

	if (prog && (context == gl3_contextgen))
	{
		return true;
	}

	if (prog)
	{
		glDeleteProgram(prog);
		prog = 0;
	}

	if (vao)
	{
		glDeleteVertexArrays(1, &vao);
		glDeleteBuffers(1, &vbo);
		vao = vbo = 0;

		if (gl3state.currentVAO == vao)
		{
			gl3state.currentVAO = 0;
		}
	}

	context = gl3_contextgen;
	vs = CompileOne(GL_VERTEX_SHADER, om_tracer_vs);
	fs = CompileOne(GL_FRAGMENT_SHADER, om_tracer_fs);

	if (!vs || !fs)
	{
		if (vs)
		{
			glDeleteShader(vs);
		}

		if (fs)
		{
			glDeleteShader(fs);
		}

		return false;
	}

	prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
#ifndef YQ2_GL3_GLES3
	glBindFragDataLocation(prog, 0, "outColor");
#endif
	glBindAttribLocation(prog, GL3_ATTRIB_POSITION, "position");
	glBindAttribLocation(prog, GL3_ATTRIB_TEXCOORD, "texCoord");
	glBindAttribLocation(prog, GL3_ATTRIB_TEXCOORD + 1, "omAge");
	glLinkProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);

	if (!ok)
	{
		char log[2048];

		glGetProgramInfoLog(prog, sizeof(log), NULL, log);
		R_Printf(PRINT_ALL, "GL3 auto tracer: link failed: %s\n", log);
		glDeleteProgram(prog);
		prog = 0;
		return false;
	}

	u_vp = glGetUniformLocation(prog, "vp");
	u_scene = glGetUniformLocation(prog, "scene");
	u_inv = glGetUniformLocation(prog, "invRes");
	glGenVertexArrays(1, &vao);
	glGenBuffers(1, &vbo);
	GL3_BindVAO(vao);
	GL3_BindVBO(vbo);
	glEnableVertexAttribArray(GL3_ATTRIB_POSITION);
	glVertexAttribPointer(GL3_ATTRIB_POSITION, 3, GL_FLOAT, GL_FALSE, 7 * (int)sizeof(float), (void *)0);
	glEnableVertexAttribArray(GL3_ATTRIB_TEXCOORD);
	glVertexAttribPointer(GL3_ATTRIB_TEXCOORD, 2, GL_FLOAT, GL_FALSE, 7 * (int)sizeof(float),
			(void *)(3 * sizeof(float)));
	glEnableVertexAttribArray(GL3_ATTRIB_TEXCOORD + 1);
	glVertexAttribPointer(GL3_ATTRIB_TEXCOORD + 1, 2, GL_FLOAT, GL_FALSE, 7 * (int)sizeof(float),
			(void *)(5 * sizeof(float)));
	R_Printf(PRINT_ALL, "auto tracer shader linked\n");
	return true;
}

/* The client pushes the live streaks for this frame. */
Q2_DLL_EXPORTED void
OM_AutoTracerFrame(const om_tracer_seg_t *in, int n)
{
	if (n < 0)
	{
		n = 0;
	}

	if (n > OM_TRACER_DRAW_MAX)
	{
		n = OM_TRACER_DRAW_MAX;
	}

	nsegs = n;

	if (n && in)
	{
		memcpy(segs, in, (size_t)n * sizeof(segs[0]));
	}
}

void
GL3_AutoTracer_Draw(void)
{
	float invw = 0, invh = 0;
	float vert[OM_TRACER_DRAW_MAX * 6 * 7];
	int i, nvert = 0;
	GLuint prevvao;
	GLboolean depthOn, blendOn, cullOn, depthMask;
	GLint blendSrc, blendDst, depthFunc;
	static const GLenum color0[1] = {GL_COLOR_ATTACHMENT0};

	if (!nsegs)
	{
		return;
	}

	if (!Ensure())
	{
		return;
	}

	/* The scene drawn so far, resolved, so the wake can bend it. */
	if (!GL3_Post_GlassCopy(NULL))
	{
		return;
	}

	GL3_Post_ViewInv(&invw, &invh);

	if ((invw <= 0.0f) || (invh <= 0.0f))
	{
		return;
	}

	for (i = 0; i < nsegs; i++)
	{
		vec3_t tail, head, axis, mid, to, side, eye;
		float len, span;
		int c;
		static const float corner[6][2] = {
			{0, 0}, {1, 0}, {0, 1},
			{0, 1}, {1, 0}, {1, 1}
		};

		/* The client already ran this streak from the barrel to the impact.
		   A view-space nudge here slid it off the muzzle whenever the look changed. */
		VectorCopy(segs[i].tail, tail);
		VectorCopy(segs[i].head, head);

		VectorSubtract(head, tail, axis);
		len = VectorNormalize(axis);

		if (len < 1.0f)
		{
			continue;
		}

		VectorAdd(tail, head, mid);
		VectorScale(mid, 0.5f, mid);
		VectorCopy(gl3_origin, eye);
		VectorSubtract(eye, mid, to);
		CrossProduct(axis, to, side);
		span = VectorNormalize(side);

		if (span < 0.001f)
		{
			VectorCopy(vright, side);
		}

		/* Hairline. The falloff lives inside this half-width, so the streak
		   stays a thread. Nudged toward the camera so the tip does not clip
		   into the surface it stops on. */
		VectorScale(side, 1.5f, side);
		VectorNormalize(to);
		VectorMA(tail, 1.0f, to, tail);
		VectorMA(head, 1.0f, to, head);

		for (c = 0; c < 6; c++)
		{
			float *v = vert + nvert * 7;
			float sign = (corner[c][0] < 0.5f) ? -1.0f : 1.0f;
			vec3_t p;

			if (corner[c][1] < 0.5f)
			{
				VectorCopy(tail, p);
			}
			else
			{
				VectorCopy(head, p);
			}

			VectorMA(p, sign, side, p);
			v[0] = p[0];
			v[1] = p[1];
			v[2] = p[2];
			v[3] = corner[c][0];
			v[4] = corner[c][1];
			v[5] = segs[i].age;
			v[6] = segs[i].fade;
			nvert++;
		}
	}

	if (!nvert)
	{
		return;
	}

	glGetBooleanv(GL_DEPTH_TEST, &depthOn);
	glGetBooleanv(GL_BLEND, &blendOn);
	glGetBooleanv(GL_CULL_FACE, &cullOn);
	glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
	glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrc);
	glGetIntegerv(GL_BLEND_DST_RGB, &blendDst);
	glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
	prevvao = gl3state.currentVAO;

	glDrawBuffers(1, color0);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE);

	GL3_Post_GlassBind();
	GL3_UseProgram(prog);
	glUniformMatrix4fv(u_vp, 1, GL_FALSE, (const float *)gl3state.uni3DData.transProjViewMat4.Elements);
	glUniform1i(u_scene, 11);
	glUniform2f(u_inv, invw, invh);
	GL3_BindVAO(vao);
	GL3_BindVBO(vbo);
	glBufferData(GL_ARRAY_BUFFER, nvert * 7 * (int)sizeof(float), vert, GL_STREAM_DRAW);
	glDrawArrays(GL_TRIANGLES, 0, nvert);

	GL3_Post_SceneDrawBuffers();
	glDepthMask(depthMask);
	glDepthFunc(depthFunc);

	if (depthOn)
	{
		glEnable(GL_DEPTH_TEST);
	}
	else
	{
		glDisable(GL_DEPTH_TEST);
	}

	if (blendOn)
	{
		glEnable(GL_BLEND);
	}
	else
	{
		glDisable(GL_BLEND);
	}

	glBlendFunc(blendSrc, blendDst);

	if (cullOn)
	{
		glEnable(GL_CULL_FACE);
	}
	else
	{
		glDisable(GL_CULL_FACE);
	}

	GL3_BindVAO(prevvao);
	GL3_UseProgram(0);
	GL3_SelectTMU(GL_TEXTURE0);
}
