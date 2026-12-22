/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2016-2017 Daniel Gibson
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * OpenGL3 refresher: Handling shaders
 *
 * =======================================================================
 *
 * OpenMerc: lightmapped world surfaces are alpha-tested (texel alpha < 0.5
 * is discarded) for .m32 textures with alpha (SPEC-100 flag 0x800);
 * si3DlmTrans draws translucent surfaces with their lightmap (SPEC-101).
 * Package I4c: s and t scroll of flowing surfaces, gl_fogmode 1 linear fog
 * and the gl_monolightmap texel modes in the lightmapped shaders, the
 * SoF liquid rules in the water shaders (SPEC-410).
 * Implements: SPEC-100, SPEC-101, SPEC-410
 */

#include "header/local.h"

void GL3_DynLamps_BindProgram(GLuint prog);

// TODO: remove eprintf() usage
#define eprintf(...)  R_Printf(PRINT_ALL, __VA_ARGS__)


static GLuint
CompileShader(GLenum shaderType, const char* shaderSrc, const char* shaderSrc2)
{
	GLuint shader = glCreateShader(shaderType);

#ifdef YQ2_GL3_GLES3
	const char* version = GL3_GLES_HEADER;
#else // Desktop GL
	const char* version = "#version 150\n";
#endif
	char* mp = NULL;
	char* rf = NULL;

	/* E19 r_om_fogpix: every 3D fragment shader gets the per-pixel fog of the regions (omRegionFog) ahead of its body */
	if ((shaderType == GL_FRAGMENT_SHADER) && shaderSrc2)
	{
		size_t l = strlen(OM_REGIONFOG_GLSL) + strlen(shaderSrc2) + 1;

		rf = malloc(l);
		if (rf)
		{
			snprintf(rf, l, "%s%s", OM_REGIONFOG_GLSL, shaderSrc2);
			shaderSrc2 = rf;
		}
	}
#ifdef YQ2_GL3_GLES3
	/* r_om_fs_mediump bit 1 (measurement): the fragment body after the shared uniform blocks in half precision */
	if ((shaderType == GL_FRAGMENT_SHADER) && shaderSrc2 &&
		((int)ri.Cvar_Get("r_om_fs_mediump", "0", 0)->value & 1))
	{
		size_t l = strlen(shaderSrc2) + 32;

		mp = malloc(l);
		if (mp)
		{
			snprintf(mp, l, "precision mediump float;\n%s", shaderSrc2);
			shaderSrc2 = mp;
		}
	}
#endif
	const char* sources[3] = { version, shaderSrc, shaderSrc2 };
	int numSources = shaderSrc2 != NULL ? 3 : 2;
	/* OpenMerc GFX-modern: every fragment shader also writes the emissive target of the post path */
	char* wrapped = (shaderType == GL_FRAGMENT_SHADER) ? GL3_Post_WrapFragment(shaderSrc, shaderSrc2) : NULL;

	if(wrapped != NULL)
	{
		sources[1] = wrapped;
		numSources = 2;
	}

	glShaderSource(shader, numSources, sources, NULL);
	glCompileShader(shader);
	free(wrapped);
	free(mp);
	free(rf);
	GLint status;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
	if(status != GL_TRUE)
	{
		char buf[2048];
		char* bufPtr = buf;
		int bufLen = sizeof(buf);
		GLint infoLogLength;
		glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &infoLogLength);
		if(infoLogLength >= bufLen)
		{
			bufPtr = malloc(infoLogLength+1);
			bufLen = infoLogLength+1;
			if(bufPtr == NULL)
			{
				bufPtr = buf;
				bufLen = sizeof(buf);
				eprintf("WARN: In CompileShader(), malloc(%d) failed!\n", infoLogLength+1);
			}
		}

		glGetShaderInfoLog(shader, bufLen, NULL, bufPtr);

		const char* shaderTypeStr = "";
		switch(shaderType)
		{
			case GL_VERTEX_SHADER:   shaderTypeStr = "Vertex"; break;
			case GL_FRAGMENT_SHADER: shaderTypeStr = "Fragment"; break;
			// we don't use geometry shaders and GLES3.0 doesn't support them
			// case GL_GEOMETRY_SHADER: shaderTypeStr = "Geometry"; break;
			/* not supported in OpenGL3.2 and we're unlikely to need/use them anyway
			case GL_COMPUTE_SHADER:  shaderTypeStr = "Compute"; break;
			case GL_TESS_CONTROL_SHADER:    shaderTypeStr = "TessControl"; break;
			case GL_TESS_EVALUATION_SHADER: shaderTypeStr = "TessEvaluation"; break;
			*/
		}
		eprintf("ERROR: Compiling %s Shader failed: %s\n", shaderTypeStr, bufPtr);
		glDeleteShader(shader);

		if(bufPtr != buf)  free(bufPtr);

		return 0;
	}

	return shader;
}

static GLuint
CreateShaderProgram(int numShaders, const GLuint* shaders)
{
	int i=0;
	GLuint shaderProgram = glCreateProgram();
	if(shaderProgram == 0)
	{
		eprintf("ERROR: Couldn't create a new Shader Program!\n");
		return 0;
	}

	for(i=0; i<numShaders; ++i)
	{
		glAttachShader(shaderProgram, shaders[i]);
	}

	// make sure all shaders use the same attribute locations for common attributes
	// (so the same VAO can easily be used with different shaders)
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_POSITION, "position");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_TEXCOORD, "texCoord");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_LMTEXCOORD, "lmTexCoord");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_COLOR, "vertColor");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_NORMAL, "normal");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_LIGHTFLAGS, "lightFlags");
	glBindAttribLocation(shaderProgram, GL3_ATTRIB_BEVEL, "bevel");

	// OpenMerc GFX-modern: two fragment outputs (scene, emissive)
	GL3_Post_BindOutputs(shaderProgram);

	glLinkProgram(shaderProgram);

	GLint status;
	glGetProgramiv(shaderProgram, GL_LINK_STATUS, &status);
	if(status != GL_TRUE)
	{
		char buf[2048];
		char* bufPtr = buf;
		int bufLen = sizeof(buf);
		GLint infoLogLength;
		glGetProgramiv(shaderProgram, GL_INFO_LOG_LENGTH, &infoLogLength);
		if(infoLogLength >= bufLen)
		{
			bufPtr = malloc(infoLogLength+1);
			bufLen = infoLogLength+1;
			if(bufPtr == NULL)
			{
				bufPtr = buf;
				bufLen = sizeof(buf);
				eprintf("WARN: In CreateShaderProgram(), malloc(%d) failed!\n", infoLogLength+1);
			}
		}

		glGetProgramInfoLog(shaderProgram, bufLen, NULL, bufPtr);

		eprintf("ERROR: Linking shader program failed: %s\n", bufPtr);

		glDeleteProgram(shaderProgram);

		if(bufPtr != buf)  free(bufPtr);

		return 0;
	}

	for(i=0; i<numShaders; ++i)
	{
		// after linking, they don't need to be attached anymore.
		// no idea  why they even are, if they don't have to..
		glDetachShader(shaderProgram, shaders[i]);
	}

	return shaderProgram;
}

#define MULTILINE_STRING(...) #__VA_ARGS__

// ############## shaders for 2D rendering (HUD, menus, console, videos, ..) #####################

static const char* vertexSrc2D = MULTILINE_STRING(

		in vec2 position; // GL3_ATTRIB_POSITION
		in vec2 texCoord; // GL3_ATTRIB_TEXCOORD

		// for UBO shared between 2D shaders
		layout (std140) uniform uni2D
		{
			mat4 trans;
		};

		out vec2 passTexCoord;

		void main()
		{
			gl_Position = trans * vec4(position, 0.0, 1.0);
			passTexCoord = texCoord;
		}
);

static const char* fragmentSrc2D = MULTILINE_STRING(

		in vec2 passTexCoord;

		// for UBO shared between all shaders (incl. 2D)
		layout (std140) uniform uniCommon
		{
			float gamma;
			float intensity;
			float intensity2D; // for HUD, menu etc

			vec4 color;
		};

		uniform sampler2D tex;

		out vec4 outColor;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);
			// the gl1 renderer used glAlphaFunc(GL_GREATER, 0.666);
			// and glEnable(GL_ALPHA_TEST); for 2D rendering
			// this should do the same
			if(texel.a <= 0.666)
				discard;

			// apply gamma correction and intensity
			texel.rgb *= intensity2D;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a; // I think alpha shouldn't be modified by gamma and intensity
		}
);

// like fragmentSrc2D, but also multiplies by color uniform for tinting (e.g. crosshair color)
static const char* fragmentSrc2Dtinted = MULTILINE_STRING(

		in vec2 passTexCoord;

		// for UBO shared between all shaders (incl. 2D)
		layout (std140) uniform uniCommon
		{
			float gamma;
			float intensity;
			float intensity2D; // for HUD, menu etc

			vec4 color;
		};

		uniform sampler2D tex;

		out vec4 outColor;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			if(texel.a <= 0.666)
				discard;

			// apply color tint
			texel.rgb *= color.rgb;

			// apply gamma correction and intensity
			texel.rgb *= intensity2D;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a;
		}
);

static const char* fragmentSrc2Dpostprocess = MULTILINE_STRING(
		in vec2 passTexCoord;

		uniform sampler2D tex;
		uniform vec4 v_blend;

		out vec4 outColor;

		void main()
		{
			// no gamma or intensity here, it has been applied before
			// (this is just for postprocessing)
			vec4 res = texture(tex, passTexCoord);
			// apply the v_blend, usually blended as a colored quad with:
			// glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			res.rgb = v_blend.a * v_blend.rgb + (1.0 - v_blend.a)*res.rgb;
			outColor =  res;
		}
);

static const char* fragmentSrc2DpostprocessWater = MULTILINE_STRING(
		in vec2 passTexCoord;

		const float PI = 3.14159265358979323846;

		uniform sampler2D tex;

		uniform float time;
		uniform vec4 v_blend;

		out vec4 outColor;

		void main()
		{
			vec2 uv = passTexCoord;

			// warping based on vkquake2
			// here uv is always between 0 and 1 so ignore all that scrWidth and gl_FragCoord stuff
			//float sx = pc.scale - abs(pc.scrWidth  / 2.0 - gl_FragCoord.x) * 2.0 / pc.scrWidth;
			//float sy = pc.scale - abs(pc.scrHeight / 2.0 - gl_FragCoord.y) * 2.0 / pc.scrHeight;
			float sx = 1.0 - abs(0.5-uv.x)*2.0;
			float sy = 1.0 - abs(0.5-uv.y)*2.0;
			float xShift = 2.0 * time + uv.y * PI * 10.0;
			float yShift = 2.0 * time + uv.x * PI * 10.0;
			vec2 distortion = vec2(sin(xShift) * sx, sin(yShift) * sy) * 0.00666;

			uv += distortion;
			uv = clamp(uv, vec2(0.0, 0.0), vec2(1.0, 1.0));

			// no gamma or intensity here, it has been applied before
			// (this is just for postprocessing)
			vec4 res = texture(tex, uv);
			// apply the v_blend, usually blended as a colored quad with:
			// glBlendEquation(GL_FUNC_ADD); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			res.rgb = v_blend.a * v_blend.rgb + (1.0 - v_blend.a)*res.rgb;
			outColor =  res;
		}
);

// 2D color only rendering, GL3_Draw_Fill(), GL3_Draw_FadeScreen()
static const char* vertexSrc2Dcolor = MULTILINE_STRING(

		in vec2 position; // GL3_ATTRIB_POSITION

		// for UBO shared between 2D shaders
		layout (std140) uniform uni2D
		{
			mat4 trans;
		};

		void main()
		{
			gl_Position = trans * vec4(position, 0.0, 1.0);
		}
);

static const char* fragmentSrc2Dcolor = MULTILINE_STRING(

		// for UBO shared between all shaders (incl. 2D)
		layout (std140) uniform uniCommon
		{
			float gamma;
			float intensity;
			float intensity2D; // for HUD, menus etc

			vec4 color;
		};

		out vec4 outColor;

		void main()
		{
			vec3 col = color.rgb * intensity2D;
			outColor.rgb = pow(col, vec3(gamma));
			outColor.a = color.a;
		}
);

// ############## shaders for 3D rendering #####################

static const char* vertexCommon3D = MULTILINE_STRING(

		in vec3 position;   // GL3_ATTRIB_POSITION
		in vec2 texCoord;   // GL3_ATTRIB_TEXCOORD
		in vec2 lmTexCoord; // GL3_ATTRIB_LMTEXCOORD
		in vec4 vertColor;  // GL3_ATTRIB_COLOR
		in vec3 normal;     // GL3_ATTRIB_NORMAL
		in uint lightFlags; // GL3_ATTRIB_LIGHTFLAGS
		in vec4 bevel;      // GL3_ATTRIB_BEVEL

		out vec2 passTexCoord;

		// for UBO shared between all 3D shaders
		layout (std140) uniform uni3D
		{
			mat4 transProjView;
			mat4 transModel;

			float scroll; // for SURF_FLOWING
			float time;
			float alpha;
			float overbrightbits;
			float particleFadeFactor;
			float lightScaleForTurb; // surfaces with SURF_DRAWTURB (water, lava) don't have lightmaps, use this instead
			float scrollT; // OpenMerc (I4c): flowing surfaces scroll along t too (SPEC-410)
			float omEmissive; // OpenMerc GFX-modern: bloom weight of SURF_LIGHT faces (keeps the size of the old padding)
			vec4 omFogColor;  // OpenMerc (I4c): linear fog of gl_fogmode 1
			vec4 omFogPlane;  // view forward, -forward . eye
			vec4 omFogParams; // start, end, enabled
			vec4 omTexDim;    // OpenMerc GFX-modern: texture size of the face (r_om_pdlight)
			vec4 omPdl;       // OpenMerc GFX-modern: per-pixel SoF dlights: enabled, scale, normal term
		};
);

static const char* fragmentCommon3D = MULTILINE_STRING(

		in vec2 passTexCoord;

		out vec4 outColor;

		// for UBO shared between all shaders (incl. 2D)
		layout (std140) uniform uniCommon
		{
			float gamma; // this is 1.0/vid_gamma
			float intensity;
			float intensity2D; // for HUD, menus etc

			vec4 color; // really?
		};
		// for UBO shared between all 3D shaders
		layout (std140) uniform uni3D
		{
			mat4 transProjView;
			mat4 transModel;

			float scroll; // for SURF_FLOWING
			float time;
			float alpha;
			float overbrightbits;
			float particleFadeFactor;
			float lightScaleForTurb; // surfaces with SURF_DRAWTURB (water, lava) don't have lightmaps, use this instead
			float scrollT; // OpenMerc (I4c): flowing surfaces scroll along t too (SPEC-410)
			float omEmissive; // OpenMerc GFX-modern: bloom weight of SURF_LIGHT faces (keeps the size of the old padding)
			vec4 omFogColor;  // OpenMerc (I4c): linear fog of gl_fogmode 1
			vec4 omFogPlane;  // view forward, -forward . eye
			vec4 omFogParams; // start, end, enabled
			vec4 omTexDim;    // OpenMerc GFX-modern: texture size of the face (r_om_pdlight)
			vec4 omPdl;       // OpenMerc GFX-modern: per-pixel SoF dlights: enabled, scale, normal term
		};
);

static const char* vertexSrc3D = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		void main()
		{
			passTexCoord = texCoord;
			gl_Position = transProjView * transModel * vec4(position, 1.0);
		}
);

// OpenMerc GFX-modern r_om_skyflow: the sky box with the direction of each vertex (the sky's own rotation included)
static const char* vertexSrc3Dsky = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D
		out vec3 passSkyDir;

		void main()
		{
			passTexCoord = texCoord;
			passSkyDir = mat3(transModel) * position;
			gl_Position = transProjView * transModel * vec4(position, 1.0);
		}
);

static const char* vertexSrc3Dflow = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		void main()
		{
			passTexCoord = texCoord + vec2(scroll, scrollT); // OpenMerc (I4c): SoF scrolls s and t
			gl_Position = transProjView * transModel * vec4(position, 1.0);
		}
);

static const char* vertexSrc3Dlm = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		out vec4 passBevel;
		out vec2 passLMcoord;
		out vec3 passWorldCoord;
		out vec3 passNormal;
		flat out uint passLightFlags;

		void main()
		{
			passTexCoord = texCoord;
			passLMcoord = lmTexCoord;
			passBevel = (vec4(255.0) - bevel) * 0.25;
			passBevel *= passBevel;
			vec4 worldCoord = transModel * vec4(position, 1.0);
			passWorldCoord = worldCoord.xyz;
			vec4 worldNormal = transModel * vec4(normal, 0.0f);
			passNormal = normalize(worldNormal.xyz);
			passLightFlags = lightFlags;

			gl_Position = transProjView * worldCoord;
		}
);

static const char* vertexSrc3DlmFlow = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		out vec4 passBevel;
		out vec2 passLMcoord;
		out vec3 passWorldCoord;
		out vec3 passNormal;
		flat out uint passLightFlags;

		void main()
		{
			passTexCoord = texCoord + vec2(scroll, scrollT); // OpenMerc (I4c): SoF scrolls s and t
			passLMcoord = lmTexCoord;
			passBevel = vec4(4096.0);
			vec4 worldCoord = transModel * vec4(position, 1.0);
			passWorldCoord = worldCoord.xyz;
			vec4 worldNormal = transModel * vec4(normal, 0.0f);
			passNormal = normalize(worldNormal.xyz);
			passLightFlags = lightFlags;

			gl_Position = transProjView * worldCoord;
		}
);

static const char* fragmentSrc3D = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			// apply intensity and gamma
			texel.rgb *= intensity;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrc3Dwater = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;

		void main()
		{
			vec2 tc = passTexCoord;
			tc.s += sin( passTexCoord.t*0.125 + time ) * 4.0;
			tc.s += scroll;
			tc.t += sin( passTexCoord.s*0.125 + time ) * 4.0;
			tc *= 1.0/64.0; // do this last

			vec4 texel = texture(tex, tc);

			// apply intensity and gamma
			texel.rgb *= intensity * lightScaleForTurb;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrc3Dlm = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		struct DynLight { // gl3UniDynLight in C
			vec3 lightOrigin;
			float _pad;
			//vec3 lightColor;
			//float lightIntensity;
			vec4 lightColor; // .a is intensity; this way it also works on OSX...
			// (otherwise lightIntensity always contained 1 there)
		};

		layout (std140) uniform uniLights
		{
			DynLight dynLights[32];
			uint numDynLights;
			uint _pad1; uint _pad2; uint _pad3; // FFS, AMD!
		};

		uniform sampler2D tex;

		uniform sampler2D lightmap0;
		uniform sampler2D lightmap1;
		uniform sampler2D lightmap2;
		uniform sampler2D lightmap3;

		uniform vec4 lmScales[4];

		// OpenMerc: 1 for translucent surfaces with lightmap (si3DlmTrans)
		uniform int omTranslucent;

		// OpenMerc: SPEC-410 lightmap colour correction (256 x 1, GL_TEXTURE5;
		// all 255 for r_fullbright and night vision)
		uniform sampler2D omColorTable;

		// OpenMerc (I4c): dynamic light of SoF maps per lightmap sample (gl3_dynlight.c), 0 elsewhere
		uniform sampler2D omDynLight;
		// OpenMerc: the detail texture in the program (gl3_detail.c GL3_Detail_InShader), GL_TEXTURE6 while the
		// per-pixel lights leave the CPU light layer unused; scale st, scroll st (0 = no detail)
		uniform sampler2D omDetail;
		uniform vec4 omDetailP;

		// OpenMerc (I4c): gl_monolightmap latched at map load: 0 '0', 1 L, 2 I, 3 C, 4 A, 5 other
		uniform int omMono;

		in vec2 passLMcoord;
		in vec3 passWorldCoord;
		in vec3 passNormal;
		flat in uint passLightFlags;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			// OpenMerc: alpha-tested world textures (SoF .m32 flag 0x800,
			// grates, fences; also Quake II palette index 255); GFX-modern r_om_a2c: sample coverage under MSAA
			float omCov = omCoverage(texel.a);
			if(omTranslucent == 0 && omCov <= 0.0)
				discard;

			// apply intensity
			texel.rgb *= intensity;

			// apply lightmap
			vec4 lmTex = texture(lightmap0, passLMcoord) * lmScales[0];
			// OpenMerc: the other light styles only where the face has them (most faces: style 0 alone; uniform branch, no fetch)
			vec3 omBulb = vec3(0.0);
			if(lmScales[1] != vec4(0.0))
			{
				vec4 omLm1 = texture(lightmap1, passLMcoord) * lmScales[1];
				omBulb = omLm1.rgb;
				lmTex += omLm1;
			}
			if(lmScales[2] != vec4(0.0)) lmTex += texture(lightmap2, passLMcoord) * lmScales[2];
			if(lmScales[3] != vec4(0.0)) lmTex += texture(lightmap3, passLMcoord) * lmScales[3];
			vec3 omLm0 = lmTex.rgb; // the lightmap before the shadows of moving casters (their common floor)
			omCsmApply(lmTex.rgb, passWorldCoord, passNormal); // GFX-modern: sun shadows of moving casters (gl3_csm.c)
			omLsApply(lmTex.rgb, omLm0, passWorldCoord, passNormal); // GFX-modern: lamp shadows of moving casters (gl3_lshadow.c)
			omDynLamps(lmTex.rgb, passWorldCoord, passNormal, omBulb, lmScales[0].r); // r_om_dynlamps: bulbs, this frame
			lmTex.rgb += omLightningLight(passWorldCoord, passNormal); // GFX-modern r_om_rain: lightning
			if(omPdl.x < 0.5) // r_om_pdlight replaces the CPU dlight layer (it stays black then)
				lmTex.rgb += texture(omDynLight, passLMcoord).rgb; // OpenMerc (I4c): not multiplied by gl_modulate

			if(passLightFlags != 0u && omPdl.x > 0.5 && OM_DLNEW == 0)
			{
				lmTex.rgb += omSoFDlights(passLightFlags); // GFX-modern r_om_pdlight
			}
			else if(passLightFlags != 0u && OM_DLNEW == 0)
			{
				// TODO: or is hardcoding 32 better?
				for(uint i=0u; i<numDynLights; ++i)
				{
					// I made the following up, it's probably not too cool..
					// it basically checks if the light is on the right side of the surface
					// and, if it is, sets intensity according to distance between light and pixel on surface

					// dyn light number i does not affect this plane, just skip it
					if((passLightFlags & (1u << i)) == 0u)  continue;

					float intens = dynLights[i].lightColor.a;
					if(intens < 0.0) continue;

					vec3 lightToPos = dynLights[i].lightOrigin - passWorldCoord;
					float distLightToPos = length(lightToPos);
					float fact = max(0.0, intens - distLightToPos - 52.0);

					// move the light source a bit further above the surface
					// => helps if the lightsource is so close to the surface (e.g. grenades, rockets)
					//    that the dot product below would return 0
					// (light sources that are below the surface are filtered out by lightFlags)
					lightToPos += passNormal*32.0;

					// also factor in angle between light and point on surface
					fact *= max(0.0, dot(passNormal, normalize(lightToPos)));


					lmTex.rgb += dynLights[i].lightColor.rgb * fact * (1.0/256.0);
				}
			}

			// OpenMerc, SPEC-410 lightmap building: the summed light is rounded and
			// clamped at 0, scaled down when its brightest channel exceeds 255, and
			// stored through the image colour table
			vec3 omL = max(floor(lmTex.rgb * 255.0 + 0.5), vec3(0.0));
			float omA = max(omL.r, max(omL.g, omL.b));
			if(omA > 255.0)
			{
				omL = floor(omL * (255.0 / omA));
				omA = floor(omA * (255.0 / omA));
			}
			// OpenMerc (I4c): the texel by gl_monolightmap (SPEC-410 Lightmaps): 0 colour table (RGB),
			// L luminance A, I intensity A, C colour-weighted alpha (RGBA), A (0,0,0,255-A) RGBA, others RGB black;
			// the lightmap alpha reaches the alpha test (texture x lightmap, multitexture modulate)
			float omLmAlpha = 1.0;
			if(omMono == 0)
			{
				lmTex.r = texture(omColorTable, vec2((omL.r + 0.5) / 256.0, 0.5)).r;
				lmTex.g = texture(omColorTable, vec2((omL.g + 0.5) / 256.0, 0.5)).r;
				lmTex.b = texture(omColorTable, vec2((omL.b + 0.5) / 256.0, 0.5)).r;
			}
			else if(omMono == 1)
			{
				lmTex.rgb = vec3(omA / 255.0);
			}
			else if(omMono == 2)
			{
				lmTex.rgb = vec3(omA / 255.0);
				omLmAlpha = omA / 255.0;
			}
			else if(omMono == 3)
			{
				float omC = 255.0 - floor((omL.r + omL.g + omL.b) / 3.0);
				lmTex.rgb = floor(omL * (omC / 255.0)) / 255.0;
				omLmAlpha = omC / 255.0;
			}
			else
			{
				lmTex.rgb = vec3(0.0);
				omLmAlpha = (omMono == 4) ? (255.0 - omA) / 255.0 : 1.0;
			}
			if(omTranslucent == 0 && omLmAlpha < 1.0 && texel.a * omLmAlpha <= 0.05) // (omLmAlpha 1: tested above)
				discard;

			lmTex.rgb *= overbrightbits;
			// OpenMerc GFX-modern r_om_ssr: material of opaque faces (translucent ones keep the default and fade
			// what is behind them); the reflection pass smooths it across texture seams and adds the wet darkening
			// and the lamp glints (gl3_post.c)
			float omWetK = 0.0;
			vec4 omMat = (omTranslucent == 0) ? omMaterial(passWorldCoord, passNormal, omWetK) : vec4(0.0);
			float omDr, omFade;
			vec3 omN = omMicroSurface(texel.rgb, omMat, omWetK, omDr, omFade);
			// GFX-modern r_om_capsule: the soft contact shadows of the models in the baked (ambient) light
			if(omCapN > 0)
				lmTex.rgb *= omCapsuleAO(passWorldCoord, passNormal);
			// GFX-modern r_om_deluxe: the highlight of the baked light (before the dynamic lights join the lightmap)
			vec3 omDxS = vec3(0.0);
			if(omDlx.x > 0.5 && omMat.x > 0.001)
			{
				float omLvl = (omDlx.z > 0.5 && normalize(passNormal).z > 0.5) ? 0.4 : 1.0;
				omDxS = omDeluxeSpec(lmTex.rgb, omN, passLMcoord, omMat.x, omMat.y / omMat.x) * (omDlx.y * omLvl);
			}
			omDxS += lmTex.rgb * omBevelFill;
			// GFX-modern r_om_dlight_model 1: the dynamic lights in linear light, their highlight by the material
			vec3 omDlS = vec3(0.0);
			if(OM_DLNEW != 0 && passLightFlags != 0u)
			{
				float omRf = (omMat.x > 0.001) ? omMat.y / omMat.x : 0.7 + omDr;
				lmTex.rgb += omDlightsNew(passLightFlags, omN, clamp(omRf, 0.22, 1.0), 0.04 + 0.4 * omMat.x, omDlS) * overbrightbits;
			}
			lmTex.rgb += omBeamLight(passWorldCoord, passNormal) * overbrightbits;
			outColor = lmTex*texel;
			outColor.rgb += omDlS + omDxS;
			if(omDlx.y < -1.5) // r_om_deluxe -2: the baked highlight alone (x 10, material or not)
				outColor.rgb = omDeluxeSpec(lmTex.rgb, omN, passLMcoord, max(omMat.x, 0.1), (omMat.x > 0.001) ? omMat.y / omMat.x : 0.3) * 10.0;
			else if(omDlx.y < 0.0) // r_om_deluxe -1: the light directions (grey 0.5 = none)
				outColor.rgb = texture(omDeluxe, passLMcoord).rgb;
			if(OM_DLNEW != 0 && omPdl.z < 0.0) // r_om_dlight_spec -1: the normal (rgb) where a dlight is flagged
				outColor.rgb = (passLightFlags != 0u) ? normalize(omN) * 0.5 + 0.5 : vec3(0.0);
			float omFogK = 1.0;
			// OpenMerc (I4c): gl_fogmode 1, linear fog of the face's fog region (SPEC-410)
			if(omFogParams.z != 0.0)
			{
				float omFd = abs(dot(omFogPlane.xyz, passWorldCoord) + omFogPlane.w);
				float omDen = omFogParams.y - omFogParams.x;
				if(abs(omDen) < 0.0001) omDen = 0.0001;
				omFogK = clamp((omFogParams.y - omFd) / omDen, 0.0, 1.0);
				outColor.rgb = mix(omFogColor.rgb, outColor.rgb, omFogK);
			}
			outColor.rgb = pow(outColor.rgb, vec3(gamma)); // apply gamma correction to result

			outColor.a = (omTranslucent != 0) ? texel.a*alpha : omCov; // OpenMerc: SoF translucent surfaces have lightmaps (opaque: 1, or the r_om_a2c coverage)
			// OpenMerc GFX-modern: SURF_LIGHT faces are bloom sources, hidden by the fog in front of them
			if(omEmissive > 50.0) // a little lamp by its name (100 + weight): lit by itself, not by the room
			{
				// only its lit pixels (bright and coloured, or near white), not the casing around them
				float hi = max(texel.r, max(texel.g, texel.b)), lo = min(texel.r, min(texel.g, texel.b));
				float lit = smoothstep(0.2, 0.6, hi) * max((hi - lo) / max(hi, 0.001), smoothstep(0.82, 0.95, lo));
				outEmissive = vec4(pow(texel.rgb, vec3(gamma)) * (omFogK * (omEmissive - 100.0) * lit), outColor.a);
			}
			else if(omEmissive > 0.0)
				outEmissive = vec4(pow(lmTex.rgb * texel.rgb, vec3(gamma)) * (omFogK * omEmissive), outColor.a);
			if(omTranslucent == 0)
				outMaterial = vec4(omMat.rg * omFogK, omWetK * omFogK, clamp(dot(lmTex.rgb, vec3(0.3, 0.5, 0.2)), 0.0, 1.0)); // OpenMerc GFX-modern r_om_ssr: reflectivity, x roughness, wetness, light
			// OpenMerc GFX-modern r_om_mirror: a face on the mirrored plane shows the mirror image (no screen-space reflection)
			if(abs(omEmissive + 11.0) < 0.5 && (omMirror.x > 0.5 || omMirror.y > 0.5))
			{
				vec3 omMc = omMirrorColor(outColor.rgb, passWorldCoord);
				if(omMc != outColor.rgb)
				{
					outColor.rgb = omMc;
					outMaterial = vec4(0.0, 0.0, 0.0, 1.0);
				}
			}
			// OpenMerc: the detail pass's 2 x dst x src (FX blend 5) on the finished colour; the emissive output
			// keeps its value as under the pass (its neutral 0.5)
			if(omDetailP.x != 0.0)
				outColor.rgb *= mix(2.0 * texture(omDetail, omDetailUV * omDetailP.xy + omDetailP.zw).rgb, vec3(1.0), 0.42 * omFade);
		}
);

/* GFX-modern r_om_pdlight: spliced into the lightmapped fragment shaders before main() */
static const char* fragmentSrcOmPdl =
	"// OpenMerc GFX-modern (r_om_pdlight): the SoF dynamic-light rule of SPEC-410 evaluated at the\n"
	"// fragment instead of at the lightmap samples: d = distance of the light from the plane,\n"
	"// r = intensity - |d| (nothing below 64), ds/dt = distances from the light's projection along\n"
	"// the texture axes in texture units, dist = max + min/2, light (r - dist) inside r - 64. The\n"
	"// hard 64 step at the edge, which the sample grid smooths bilinearly over one sample, gets a\n"
	"// linear ramp of 16 texture units around it.\n"
	"vec3 omSoFDlights(uint flags)\n"
	"{\n"
	"	vec3 P = passWorldCoord;\n"
	"	vec3 N = normalize(passNormal);\n"
	"	vec3 px = dFdx(P);\n"
	"	vec3 py = dFdy(P);\n"
	"	vec2 st = passTexCoord * omTexDim.xy;\n"
	"	vec2 sx = dFdx(st);\n"
	"	vec2 sy = dFdy(st);\n"
	"	float a = dot(px, px);\n"
	"	float b = dot(px, py);\n"
	"	float c = dot(py, py);\n"
	"	float det = a * c - b * b;\n"
	"	bool axes = (omTexDim.x > 0.0) && (det > 1.0e-6 * a * c);\n"
	"	vec3 gS = vec3(0.0);\n"
	"	vec3 gT = vec3(0.0);\n"
	"	if(axes)\n"
	"	{\n"
	"		gS = ((c * sx.x - b * sy.x) * px + (a * sy.x - b * sx.x) * py) / det;\n"
	"		gT = ((c * sx.y - b * sy.y) * px + (a * sy.y - b * sx.y) * py) / det;\n"
	"	}\n"
	"	vec3 sum = vec3(0.0);\n"
	"	for(uint i = 0u; i < numDynLights; ++i)\n"
	"	{\n"
	"		if((flags & (1u << i)) == 0u) continue;\n"
	"		vec3 L = dynLights[i].lightOrigin;\n"
	"		if(dynLights[i].lightColor.a < 0.0) continue;\n"
	"		float d = dot(L - P, N);\n"
	"		float r = dynLights[i].lightColor.a - abs(d);\n"
	"		if(r < 64.0) continue;\n"
	"		vec3 v = (L - d * N) - P;\n"
	"		float ds = axes ? abs(dot(v, gS)) : length(v);\n"
	"		float dt = axes ? abs(dot(v, gT)) : 0.0;\n"
	"		float x = r - (max(ds, dt) + 0.5 * min(ds, dt));\n"
	"		// omPdl.w > 0 (r_om_pdlight_soft): the edge eases in over w units from the same start\n"
	"		float add = (omPdl.w > 0.0) ? x * smoothstep(56.0, 56.0 + omPdl.w, x)\n"
	"			: ((x >= 72.0) ? x : 72.0 * clamp((x - 56.0) / 16.0, 0.0, 1.0));\n"
	"		if(omPdl.z > 0.0)\n"
	"			add *= mix(1.0, abs(dot(N, normalize(L - P))), omPdl.z);\n"
	"		sum += dynLights[i].lightColor.rgb * add;\n"
	"	}\n"
	"	return sum * (omPdl.y / 255.0);\n"
	"}\n"
	/* GFX-modern r_om_dlight_model 1 (folded in by LmVariant): the dynamic lights of muzzle flashes, fire and
	   explosions as lights - a smooth window to nothing at the SoF radius, the angle to the (smoothed) normal, a GGX
	   highlight by the face's material - added in linear light after the lightmap's colour table, so they neither
	   clip at 255 (the flamethrower flooded a ceiling flat in its own colour) nor lose their falloff there */
	"#define OM_DLNEW 0\n"
	"vec3 omDlightsNew(uint flags, vec3 normal, float rough, float f0, out vec3 spec)\n"
	"{\n"
	"	vec3 P = passWorldCoord;\n"
	"	vec3 N = normalize(normal);\n"
	"	vec3 V = normalize(vec3(omTexDim.zw, omPdl.w) - P);\n"
	"	float a = rough * rough;\n"
	"	float a2 = a * a;\n"
	"	vec3 sum = vec3(0.0);\n"
	"	spec = vec3(0.0);\n"
	"	for(uint i = 0u; i < numDynLights; ++i)\n"
	"	{\n"
	"		if((flags & (1u << i)) == 0u) continue;\n"
	"		float R = dynLights[i].lightColor.a;\n"
	"		if(R < 0.0) continue;\n"
	"		vec3 Lp = dynLights[i].lightOrigin - P;\n"
	/* a soft core of 8 units: a light touching the face lights a spot, not a burnt dot */
	"		float d2 = dot(Lp, Lp) + 64.0;\n"
	"		float x = d2 / (R * R);\n"
	"		if(x >= 1.0) continue;\n"
	"		vec3 L = Lp * inversesqrt(d2);\n"
	/* in the squared distance: flat near the light, no slope at the radius (no ring); half the light at 0.7 of the
	   radius, as SoF's linear rule had there */
	"		float win = 1.0 - x * x * (3.0 - 2.0 * x);\n"
	"		vec3 E = dynLights[i].lightColor.rgb * (R / 255.0) * win;\n"
	"		float nl = dot(N, L);\n"
	/* a little wrap: the terminator of a flash on a rounded pillar is soft, not a line */
	"		sum += E * clamp((nl + 0.25) / 1.25, 0.0, 1.0);\n"
	"		if(nl > 0.0)\n"
	"		{\n"
	"			vec3 H = normalize(L + V);\n"
	"			float nh = max(dot(N, H), 0.0);\n"
	"			float dd = nh * nh * (a2 - 1.0) + 1.0;\n"
	"			float vh = max(dot(V, H), 0.0);\n"
	"			float fr = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);\n"
	/* E is in lightmap units (E/pi, see omDeluxeSpec): no 1/pi in D; Kelemen visibility like the baked highlight */
	"			spec += E * (nl * min(a2 / (dd * dd) * fr * 0.25 / max(vh * vh, 0.1), 4.0));\n"
	"		}\n"
	"	}\n"
	/* by the class's reflectivity (f0 = 0.04 + 0.4 refl): polished floors in full, matte concrete and brick keep only
	   a broad 15% sheen (owner: walls must not shine) */
	"	spec *= omPdl.y * omPdl.z * mix(0.15, 1.0, smoothstep(0.0, 0.2, (f0 - 0.04) * 2.5));\n"
	"	return sum * omPdl.y;\n"
	"}\n"
	/* A negative intensity is not a point. Two records in a row are one beam: the light at a
	   fragment is its distance to that segment. The hit end is a little wider. */
	"vec3 omBeamLight(vec3 P, vec3 N)\n"
	"{\n"
	"	vec3 sum = vec3(0.0);\n"
	"	for(uint i = 0u; i + 1u < numDynLights; )\n"
	"	{\n"
	"		float ra = dynLights[i].lightColor.a;\n"
	"		float rb = dynLights[i + 1u].lightColor.a;\n"
	"		if((ra >= 0.0) || (rb >= 0.0))\n"
	"		{\n"
	"			i += 1u;\n"
	"			continue;\n"
	"		}\n"
	"		vec3 A = dynLights[i].lightOrigin;\n"
	"		vec3 B = dynLights[i + 1u].lightOrigin;\n"
	"		vec3 AB = B - A;\n"
	"		float ab2 = dot(AB, AB);\n"
	"		float t = (ab2 > 1.0) ? clamp(dot(P - A, AB) / ab2, 0.0, 1.0) : 0.0;\n"
	"		vec3 Q = A + AB * t;\n"
	"		vec3 Lp = Q - P;\n"
	"		float dist = length(Lp);\n"
	"		float R = -ra * (1.0 + 0.7 * smoothstep(0.88, 1.0, t));\n"
	"		if(dist < R)\n"
	"		{\n"
	"			float x = dist / R;\n"
	"			float win = 1.0 - x * x * (3.0 - 2.0 * x);\n"
	"			float ndl = 1.0;\n"
	"			if(dist > 1.0)\n"
	"				ndl = clamp((dot(normalize(N), normalize(Lp)) + 0.45) / 1.45, 0.0, 1.0);\n"
	"			sum += dynLights[i].lightColor.rgb * ((-rb) / 255.0) * win * ndl * (1.0 + smoothstep(0.9, 1.0, t));\n"
	"		}\n"
	"		i += 2u;\n"
	"	}\n"
	"	return sum;\n"
	"}\n"
	;

/* GFX-modern: functions of the world shaders - lightning light, reflection material, mirrors */
static const char* fragmentSrcOmWorld =
	/* GFX-modern r_om_a2c: the alpha test of opaque faces (grates, fences, wires). omA2C 1 (MSAA target, the draw has
	   GL_SAMPLE_ALPHA_TO_COVERAGE on, gl3_main.c): the 0.05 threshold is widened to about one pixel by the alpha's
	   screen derivative and the result becomes the share of covered samples, so the edge is antialiased like a
	   geometry edge; 0: the plain test */
	"uniform int omA2C;\n"
	"float omCoverage(float a)\n"
	"{\n"
	"	float w = fwidth(a);\n"
	"	if (omA2C == 0)\n"
	"		return (a <= 0.05) ? 0.0 : 1.0;\n"
	"	return clamp((a - 0.05) / max(w, 0.0001) + 0.5, 0.0, 1.0);\n"
	"}\n"
	/* GFX-modern r_om_rain: the light of a lightning strike (gl3_post.c). The channel is kilometres away: its light
	   comes in parallel along omLt.xyz and reaches only what sees it - a shadow map of the static world made along
	   that direction once per strike decides, so nothing behind a wall or under a roof is lit. The lit cloud deck adds
	   a little light from straight above where the sky is directly overhead (the top-down map, no sideways walk). */
	"uniform vec4 omLt;\n"        /* unit direction towards the channel, strength (0 = none) */
	"uniform vec4 omLtCol;\n"
	"uniform mat4 omLtOccVP;\n"   /* top-down depth map of the static world (rain, wet ground, the cloud light) */
	"uniform sampler2D omLtOcc;\n"
	"uniform mat4 omLtShVP;\n"    /* the strike's shadow map */
	"uniform sampler2D omLtSh;\n"
	"vec3 omLightningLight(vec3 wp, vec3 nrm)\n"
	"{\n"
	"	if (omLt.w <= 0.0)\n"
	"		return vec3(0.0);\n"
	"	vec3 N = normalize(nrm);\n"
	"	float ndl = dot(N, omLt.xyz);\n"
	"	float direct = 0.0, sky = 0.0;\n"
	"	if (ndl > 0.0)\n"
	"	{\n"
	/* moved off the face along the normal and biased in depth, both about a unit and more only where the light
	   grazes the face (acne): 3 units of offset and 3.6 of bias lit every face within ~7 units under a ceiling - the
	   ceiling slab has no upper face in the BSP, the moved point went through it (lit cornices and room corners).
	   3x3 taps one texel (2 units) apart */
	"		float tg = sqrt(max(1.0 - ndl * ndl, 0.0)) / max(ndl, 0.05);\n"
	"		vec4 sc = omLtShVP * vec4(wp + N * (0.5 + 1.5 * (1.0 - ndl)), 1.0);\n"
	"		vec3 su = sc.xyz * 0.5 + 0.5;\n"
	"		if (all(greaterThan(su.xy, vec2(0.0))) && all(lessThan(su.xy, vec2(1.0))))\n"
	"		{\n"
	/* lit only where all nine taps see the channel: behind the outer walls of a map there is no face at all, a tap that
	   fell past the wall saw open sky and lit the joint of wall and ceiling */
	"			float vis = 1.0, t = 1.0 / 2048.0, bias = 0.000111 * min(0.75 + tg, 1.5);\n"
	"			for (int j = -1; j <= 1; j++)\n"
	"				for (int i = -1; i <= 1; i++)\n"
	"					vis = min(vis, step(su.z - bias, texture(omLtSh, su.xy + vec2(float(i), float(j)) * t).r));\n"
	"			direct = ndl * vis;\n"
	"		}\n"
	"	}\n"
	"	{\n"
	/* the top-down map (3 units a texel, 1 unit = 0.0002 of its depth). The texel a wall runs through holds what is on
	   its other side (an open street: lit): a wall point is moved a texel and a half into its own room, a unit up or
	   down; the nearest occluder of the 3x3 texels around (a cornice by the wall sees the ceiling over it), a tolerance
	   of 1.5 units, up to 4 on slopes. (It was 4 units along the normal and 7.5 of tolerance: every face within ~8
	   units under a ceiling was lit - cornices, room corners) */
	"		float ts = sqrt(max(1.0 - N.z * N.z, 0.0)) / max(abs(N.z), 0.05);\n"
	"		vec4 oc = omLtOccVP * vec4(wp + vec3(N.xy * 4.5, N.z), 1.0);\n"
	"		vec2 ou = oc.xy * 0.5 + 0.5;\n"
	"		if (all(greaterThan(ou, vec2(0.0))) && all(lessThan(ou, vec2(1.0))))\n"
	"		{\n"
	"			float od = 1.0, t = 1.0 / 1024.0;\n"
	"			for (int j = -1; j <= 1; j++)\n"
	"				for (int i = -1; i <= 1; i++)\n"
	"					od = min(od, texture(omLtOcc, ou + vec2(float(i), float(j)) * t).r);\n"
	/* the slope tolerance only for ground and roofs; a wall is lit from above only where nothing is over it at all
	   (with the slope rule the top 4 units of every wall under a ceiling were lit) */
	"			float e0 = N.z > 0.3 ? 0.0 : -1.0, e1 = N.z > 0.3 ? clamp(1.5 + 3.0 * ts, 1.5, 4.0) : -0.25;\n"
	"			sky = (1.0 - smoothstep(0.0002 * e0, 0.0002 * e1, oc.z * 0.5 + 0.5 - od)) * (0.5 + 0.5 * N.z);\n"
	"		}\n"
	"	}\n"
	"	if (omLtCol.a > 1.5) return omLtCol.a > 2.5 ? vec3(0.0, sky * 4.0, 0.0) : vec3(direct * 4.0, 0.0, 0.0);\n" /* r_om_lightning_test 2 / 3 */
	"	return omLtCol.rgb * omLt.w * (direct + 0.22 * sky);\n"
	"}\n"
	/* GFX-modern r_om_ssr: what the reflection pass (gl3_post.c) gets from a face: reflectivity and roughness by the
	   SoF material class and how smooth the texture is (little fine detail = polished), floors more than walls;
	   under the rain (the same top-down map as the lightning) open ground is wet, with puddles from a noise */
	/* GFX-modern r_om_deluxe: the highlight of the baked light. The re-bake (omlight) keeps per lightmap sample the
	   mean direction the light comes from and how directional it is (the length); the lightmap is the light that
	   reached the face, so its reflection toward the eye is lightmap x directional share x GGX (D F V, Kelemen
	   visibility) along that direction - on the smoothed normal, roughness at least 0.15 so the 16-unit sample grid
	   never draws its squares into a highlight. x on (the map has directions), y strength, z 1 = the traced lamp
	   glints (r_om_ssr) light level faces already (less here); omEyeW the eye of the view; GL_TEXTURE10.
   No 1/pi in D: SoF draws the diffuse light as lightmap x texture, so the lightmap holds E/pi and the highlight
   D F V x E is D F V x pi x lightmap (with the 1/pi it stayed under the frame noise on brick and plaster) */
	/* GFX-modern r_om_capsule: soft contact shadows of characters and props in the ambient light - each model a capsule
	   (omCapA: segment start, radius; omCapB: segment end, strength), the occlusion of a sphere at the capsule's
	   nearest point: cos x r^2 / l^2 (the share of the sky it hides), faded out between 2 and 3.5 radii - a contact shadow
	   close under the body (cut at 5 radii and 1.4 r wide it spread a dark pool twice the body's width: "too big") */
	"uniform int omCapN;\n"
	"uniform vec4 omCapA[8];\n"
	"uniform vec4 omCapB[8];\n"
	"uniform vec4 omCapS[8];\n"
	"float omCapsuleAO(vec3 P, vec3 Nn)\n"
	"{\n"
	"	vec3 N = normalize(Nn);\n"
	"	float vis = 1.0;\n"
	"	for (int i = 0; i < omCapN; i++)\n"
	"	{\n"
	"		vec3 sc = P - omCapS[i].xyz;\n"
	"		if (dot(sc, sc) > omCapS[i].w) continue;\n"
	"		vec3 a = omCapA[i].xyz, ab = omCapB[i].xyz - a;\n"
	"		float r = omCapA[i].w;\n"
	"		vec3 c = a + ab * clamp(dot(P - a, ab) / max(dot(ab, ab), 1e-3), 0.0, 1.0);\n"
	"		vec3 dv = c - P;\n"
	"		float l2 = dot(dv, dv);\n"
	"		if (l2 > 12.25 * r * r) continue;\n"
	"		float l = sqrt(l2);\n"
	"		float occ = clamp(dot(N, dv) / max(l, 1e-3), 0.0, 1.0) * min(r * r / max(l2, 1e-3), 1.0);\n"
	"		occ *= 1.0 - smoothstep(2.0 * r, 3.5 * r, l);\n"
	"		vis *= 1.0 - occ * omCapB[i].w;\n"
	"	}\n"
	"	return vis;\n"
	"}\n"
	"uniform vec4 omDlx;\n"
	"uniform vec4 omEyeW;\n"
	"uniform sampler2D omDeluxe;\n"
	"vec3 omDeluxeSpec(vec3 lm, vec3 nrm, vec2 lmc, float refl, float rough)\n"
	"{\n"
	"	vec3 d = texture(omDeluxe, lmc).rgb * (255.0 / 127.0) - (128.0 / 127.0);\n"
	"	float k = min(length(d), 1.0);\n"
	"	if (k < 0.05) return vec3(0.0);\n"
	"	vec3 L = normalize(d);\n"
	"	vec3 N = normalize(nrm);\n"
	"	vec3 V = normalize(omEyeW.xyz - passWorldCoord);\n"
	"	if (dot(N, L) <= 0.0 || dot(N, V) <= 0.0) return vec3(0.0);\n"
	"	vec3 H = normalize(L + V);\n"
	"	float a = max(rough, 0.15);\n"
	"	float a2 = a * a * a * a;\n"
	"	float nh = max(dot(N, H), 0.0);\n"
	"	float dd = nh * nh * (a2 - 1.0) + 1.0;\n"
	"	float vh = max(dot(V, H), 0.0);\n"
	"	float f0 = 0.04 + 0.5 * refl;\n"
	"	float F = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);\n"
	/* by the class's reflectivity: a full dielectric highlight on every face with any material made damp sewer walls
	   (refl ~0.03) shine (owner, kos1); polished floors (0.28) keep it all, tiled walls (0.05) a quarter */
	"	return lm * (k * min(a2 / (dd * dd) * F * 0.25 / max(vh * vh, 0.1), 6.0) * smoothstep(0.0, 0.2, refl));\n"
	"}\n"
	"uniform vec4 omSsr;\n"   /* x reflections on (0 = off), y rain wetness (0 = dry) */
	/* GFX-modern r_om_mirror: the world seen in the mirror plane (gl3_post.c), replaces the faces on that plane */
	"uniform vec4 omMirror;\n"       /* x first plane on, y second plane on */
	"uniform vec4 omMirrorPlane;\n"  /* normal, dist */
	"uniform vec4 omMirrorPlane2;\n"
	"uniform vec4 omMirrorRect;\n"   /* 1/width, 1/height of the textures, strength */
	"uniform sampler2D omMirrorTex;\n"
	"uniform sampler2D omMirrorTex2;\n"
	"vec3 omMirrorColor(vec3 c, vec3 wp)\n"
	"{\n"
	"	vec2 su = gl_FragCoord.xy * omMirrorRect.xy;\n"
	"	vec3 n = normalize(passNormal);\n"
	/* the 1.5-unit slab around the plane also crosses the ceiling, the floor and a door.
	   Only a face that lies on the pane takes the reflection, or that slab paints the
	   mirror picture onto them and the picture moves when the camera turns. */
	"	if (omMirror.x > 0.5 && abs(dot(n, omMirrorPlane.xyz)) > 0.65 && abs(dot(omMirrorPlane.xyz, wp) - omMirrorPlane.w) <= 1.5)\n"
	"		return mix(c, texture(omMirrorTex, su).rgb, omMirrorRect.z * 0.92);\n"
	"	if (omMirror.y > 0.5 && abs(dot(n, omMirrorPlane2.xyz)) > 0.65 && abs(dot(omMirrorPlane2.xyz, wp) - omMirrorPlane2.w) <= 1.5)\n"
	"		return mix(c, texture(omMirrorTex2, su).rgb, omMirrorRect.z * 0.92);\n"
	"	return c;\n"
	"}\n"
	"float omH2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
	"float omVN(vec2 p)\n"
	"{\n"
	"	vec2 i = floor(p), f = fract(p);\n"
	"	f = f * f * (3.0 - 2.0 * f);\n"
	"	return mix(mix(omH2(i), omH2(i + vec2(1.0, 0.0)), f.x), mix(omH2(i + vec2(0.0, 1.0)), omH2(i + vec2(1.0)), f.x), f.y);\n"
	"}\n"
	"float omWet(vec3 wp, vec3 N)\n"
	"{\n"
	"	if (omSsr.y <= 0.0 || N.z < -0.3)\n"
	"		return 0.0;\n"
	"	vec4 oc = omLtOccVP * vec4(wp + N * 4.0, 1.0);\n"
	"	vec2 ou = oc.xy * 0.5 + 0.5;\n"
	"	if (any(lessThan(ou, vec2(0.0))) || any(greaterThan(ou, vec2(1.0))))\n"
	"		return 0.0;\n"
	"	float z = oc.z * 0.5 + 0.5, t = 2.0 / 1024.0, s = 0.0;\n"
	"	for (int j = 0; j < 4; j++)\n"
	"	{\n"
	"		vec2 o = vec2((j & 1) == 0 ? -t : t, (j & 2) == 0 ? -t : t);\n"
	"		s += 1.0 - smoothstep(0.0, 0.002, z - texture(omLtOcc, ou + o).r);\n"
	"	}\n"
	"	return s * 0.25 * omSsr.y;\n"
	"}\n"
	/* the material classes (gl3_material.c, materials/om_materials.txt) and the material map of the texture */
	"uniform vec4 omMatA[24];\n"    /* floor reflectivity, roughness, wall factor, ceiling factor */
	"uniform vec4 omMatB[24];\n"    /* gloss map weight, stain weight, natural dampness, rain water held */
	"uniform sampler2D omMatMap;\n" /* R gloss (dark grout, cracks, grime and grit are dull), G height, B rust/dirt, A window panes */
	"vec4 omMaterial(vec3 wp, vec3 nrm, out float wet)\n"
	"{\n"
	"	wet = 0.0;\n"
	"	if (omSsr.x <= 0.0 || omEmissive > 0.0)\n"
	"		return vec4(0.0, 0.0, 0.0, 1.0);\n"
	"	vec3 N = normalize(nrm);\n"
	"	int mc = clamp(omEmissive < 0.0 ? int(-omEmissive + 0.5) : 0, 0, 23);\n"
	"	vec4 A = omMatA[mc], B = omMatB[mc];\n"
	"	float fl = smoothstep(0.6, 0.85, N.z);\n"
	"	vec4 mm = texture(omMatMap, passTexCoord);\n"
	/* the texels decide where the class shines: dull spots do not reflect at all, they only get rougher */
	/* glass: only the panes of a painted window shine (A), not its frame, sill or the wall around it */
	"	float g = mix(1.0, mc == 4 ? mm.a : mm.r, B.x) * (1.0 - mm.b * B.y);\n"
	"	float r = A.x * smoothstep(0.08, 0.55, g);\n"
	"	float rough = min(1.0, A.y + 0.45 * (1.0 - g));\n"
	/* walls and ceilings by their own factor of the class (corridor walls seen at grazing angles looked as glossy as
	   the floor); mirrors and glass keep theirs */
	"	r *= mix(N.z < -0.7 ? A.w : A.z, 1.0, fl);\n"
	/* wet: open to the rain, or damp by nature (sewers, catacombs). What holds water (soak) gets puddles from a noise
	   and water in the low parts of the texture first (grout, cracks); porous ground only darkens and sheens a little,
	   carpets only darken */
	"	wet = max(omWet(wp, N), B.z * omSsr.w);\n"
	"	if (wet > 0.0)\n"
	"	{\n"
	"		float low = smoothstep(0.42, 0.22, mm.g) * fl;\n"
	"		float pud = max(smoothstep(0.56, 0.6, omVN(wp.xy / 96.0) * 0.7 + omVN(wp.xy / 23.0) * 0.3) * fl, low * 0.7)\n"
	"			* step(0.5, B.w);\n"
	"		float wr = (mix(0.16, 0.5, pud) * fl + 0.04 * B.z * (1.0 - fl)) * B.w;\n"
	"		r = mix(r, max(r, wr), wet);\n"
	"		rough = mix(rough, mix(0.3, 0.06, pud) - 0.1 * B.z * (1.0 - fl), wet * B.w);\n"
	"		wet *= 0.6 + 0.4 * pud;\n"
	"	}\n"
	"	return vec4(r, r * clamp(rough, 0.0, 1.0), 0.0, 1.0);\n"
	"}\n"
	"\n"
	"float omBevelFill = 0.0;\n"
	"vec2 omDetailUV;\n"
	"#define OM_MICRO 0\n"
	"#if OM_MICRO\n"
	"uniform sampler2DArray omMicroMap;\n"
	"uniform int omMicro;\n"
	"vec2 omTileGrid(int kind)\n"
	"{\n"
	"	vec2 size = omTexDim.x > 0.0 ? omTexDim.xy : vec2(textureSize(tex, 0));\n"
	"	return size / (kind == 37 ? 16.0 : 8.0);\n"
	"}\n"
	/* Derive slopes from local contrast, not absolute brightness: dark brick
	   and pale sand must not turn into a pit and a plateau respectively. */
	"vec4 omSurfaceHeight(inout vec3 albedo, vec2 dx, vec2 dy, vec2 view, float parallax, int kind)\n"
	"{\n"
	"	vec2 px = 1.0 / vec2(textureSize(tex, 0));\n"
	"	vec3 luma = vec3(0.299, 0.587, 0.114);\n"
	/* Regular subway grout: bevel only the rim, never the paint or graffiti. */
	"	if (kind == 36 || kind == 37) {\n"
	"		vec2 cell = 1.0 / omTileGrid(kind);\n"
	"		vec2 d = fract(passTexCoord / cell + 0.5) - 0.5;\n"
	"		vec2 u = smoothstep(vec2(0.0), vec2(0.15), abs(d));\n"
	"		if (parallax > 0.0) {\n"
	"			omDetailUV -= view * cell * (0.036 * parallax * (1.0 - u.x*u.y));\n"
	"			albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"			d = fract(omDetailUV / cell + 0.5) - 0.5;\n"
	"			u = smoothstep(vec2(0.0), vec2(0.15), abs(d));\n"
	"		}\n"
	"		vec2 n = -sign(d) * 1.35*u*(1.0-u)*u.yx;\n"
	"		return vec4((128.0 + 127.0*n)/255.0, u.x*u.y, 0.7);\n"
	"	}\n"
	/* Filter the height field, not the colour. One-texel stains shouldn't
	   turn into pits or displace the mortar as the camera moves. */
	"	if ((omMicro & 128) != 0 || kind >= 38) {\n"
	"		bool mortar = kind == 33 && (omMicro & 15) == 13;\n"
	"		vec2 sx = dx/px, sy = dy/px;\n"
	"		float lod = 0.5 * log2(max(4.0, max(dot(sx,sx), dot(sy,sy))));\n"
	"		if (mortar) lod = max(1.45, lod);\n"
	"		if (kind >= 38) lod = max(kind == 40 ? 1.35 : 2.0, lod);\n"
	"		float y = dot(textureLod(tex, passTexCoord, lod).rgb, luma);\n"
	/* Smooth along each course before differentiating across it. Opposing
	   rows share their corner taps; isolated stains lose their steep slopes. */
	"		if (mortar) {\n"
	"			vec2 u = vec2(px.x, 0.0)*2.5, v = vec2(0.0, px.y)*2.5;\n"
	"			vec4 edge = vec4(dot(textureLod(tex, passTexCoord-u, lod).rgb, luma),\n"
	"			                 dot(textureLod(tex, passTexCoord+u, lod).rgb, luma),\n"
	"			                 dot(textureLod(tex, passTexCoord-v, lod).rgb, luma),\n"
	"			                 dot(textureLod(tex, passTexCoord+v, lod).rgb, luma));\n"
	"			vec4 corner = vec4(dot(textureLod(tex, passTexCoord-u-v, lod).rgb, luma),\n"
	"			                   dot(textureLod(tex, passTexCoord+u-v, lod).rgb, luma),\n"
	"			                   dot(textureLod(tex, passTexCoord-u+v, lod).rgb, luma),\n"
	"			                   dot(textureLod(tex, passTexCoord+u+v, lod).rgb, luma));\n"
	"			vec4 row = (edge*2.0 + corner.xyxz + corner.zwyw) * 0.25;\n"
	"			vec2 avg = (row.xz + row.yw)*0.5;\n"
	"			vec2 center = (edge.zx + edge.wy + 2.0*y)*0.25;\n"
	"			vec2 groove = (avg-center)/(0.09+avg);\n"
	"			float gap = clamp(2.6*max(groove.x, groove.y), 0.0, 1.0);\n"
	"			if (parallax > 0.0) {\n"
	"				omDetailUV -= view * px * (1.12 * gap * parallax);\n"
	"				albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"			}\n"
	"			vec2 slope = (row.xz-row.yw)/(0.09+avg) * vec2(0.40, 0.90);\n"
	"			vec2 n = slope * inversesqrt(1.0 + 4.0*dot(slope,slope));\n"
	"			return vec4((128.0 + 127.0*n)/255.0, 0.68*(1.0-gap), 0.78);\n"
	"		}\n"
	/* Poured concrete has a shallower relief than rough tunnel stone. */
	"		float scale = kind == 38 ? 0.65 : (kind == 39 ? 0.90 : 1.0);\n"
	"		if (kind == 33 && parallax > 0.0) {\n"
	"			float avg = dot(textureLod(tex, passTexCoord, max(3.0,lod)).rgb, luma);\n"
	"			float h = clamp((y-avg)/(0.12+avg), -0.40, 0.40);\n"
	"			omDetailUV += view * px * (2.2 * h * parallax);\n"
	"			albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"		}\n"
	"		vec2 u = vec2(px.x, 0.0)*2.0, v = vec2(0.0, px.y)*2.0;\n"
	"		vec4 h = vec4(dot(textureLod(tex, omDetailUV-u, lod).rgb, luma),\n"
	"		              dot(textureLod(tex, omDetailUV+u, lod).rgb, luma),\n"
	"		              dot(textureLod(tex, omDetailUV-v, lod).rgb, luma),\n"
	"		              dot(textureLod(tex, omDetailUV+v, lod).rgb, luma));\n"
	"		float avg = dot(h, vec4(0.25));\n"
	/* Sheet metal: favour seams and stamped edges over low-contrast paint. */
	"		if (kind == 40) {\n"
	"			vec2 edge = abs(h.xz-h.yw) / (0.12 + avg);\n"
	"			scale = 0.84 * smoothstep(0.025, 0.14, max(edge.x, edge.y));\n"
	"		}\n"
	/* Reuse the unshifted taps for shallow relief: no dependent normal reads. */
	"		if (kind >= 38 && parallax > 0.0) {\n"
	"			float height = clamp((y-avg)/(0.12+avg), -0.40, 0.40);\n"
	"			omDetailUV += view * px * (2.2 * height * parallax * scale);\n"
	"			albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"		}\n"
	"		vec2 slope = (h.xz - h.yw) / (0.12 + avg) * scale;\n"
	"		vec2 n = slope * inversesqrt(1.0 + 3.0 * dot(slope, slope));\n"
	"		return vec4((128.0 + 127.0*n)/255.0, clamp(0.46 + (y-avg)/(0.22+avg), 0.0, 1.0), 0.78);\n"
	"	}\n"
	"	float strength = kind == 33 ? 1.25 : (kind == 34 ? 1.0 : 0.72);\n"
	"	if (parallax > 0.0) {\n"
	"		float y = dot(albedo, luma) / max(intensity, 0.001);\n"
	"		float avg = dot(textureLod(tex, passTexCoord, 3.0).rgb, luma);\n"
	"		float h = clamp((y-avg)/(0.10+avg), -0.55, 0.55);\n"
	"		omDetailUV += view * px * (2.4 * strength * h * parallax);\n"
	"		albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"	}\n"
	"	vec2 u = vec2(px.x, 0.0) * 1.35, v = vec2(0.0, px.y) * 1.35;\n"
	"	vec4 h = vec4(dot(textureGrad(tex, omDetailUV-u, dx, dy).rgb, luma),\n"
	"	              dot(textureGrad(tex, omDetailUV+u, dx, dy).rgb, luma),\n"
	"	              dot(textureGrad(tex, omDetailUV-v, dx, dy).rgb, luma),\n"
	"	              dot(textureGrad(tex, omDetailUV+v, dx, dy).rgb, luma));\n"
	"	float avg = dot(h, vec4(0.25));\n"
	"	float local = (dot(albedo, luma)/max(intensity, 0.001) - avg) / (0.10 + avg);\n"
	"	vec2 slope = (h.xz - h.yw) * (strength / (0.10 + avg));\n"
	"	vec2 n = slope * inversesqrt(1.0 + dot(slope, slope));\n"
	"	return vec4((128.0 + 127.0*n)/255.0, clamp(0.46 + local, 0.0, 1.0), 0.78);\n"
	"}\n"
	/* UV tangents include mirrored brushes. Reuse unshifted gradients across depth
	   discontinuities; neither the lightmap nor the BSP position is displaced. */
	"vec3 omMasonry(inout vec3 albedo, inout vec4 mat, float wet, out float dr, inout float fade)\n"
	"{\n"
	"	dr = 0.0;\n"
	"	vec2 dx = dFdx(passTexCoord), dy = dFdy(passTexCoord);\n"
	"	vec3 px = dFdx(passWorldCoord), py = dFdy(passWorldCoord);\n"
	"	vec3 V = vec3(omTexDim.zw, omPdl.w) - passWorldCoord;\n"
	"	float dist = max(length(V), 0.01);\n"
	"	V /= dist;\n"
	"	float facing = abs(dot(V, normalize(passNormal)));\n"
	"	float det = dx.x*dy.y - dy.x*dx.y;\n"
	"	bool wide = (omMicro & 16384) != 0;\n"
	"	float farEdge = wide ? 480.0 : 164.0;\n"
	"	if (abs(det) < 1e-12 || facing < 0.08 || dist >= farEdge) return vec3(0.0);\n"
	"	vec3 T = normalize((px*dy.y - py*dx.y)*sign(det));\n"
	"	vec3 B = normalize((py*dx.x - px*dy.x)*sign(det));\n"
	"	int kind = (omMicro >> 8) & 63;\n"
	"	float layer = float(kind) + 3.0;\n"
	"	float k = (1.0 - smoothstep(wide ? 160.0 : 80.0, farEdge, dist))*smoothstep(0.08, 0.30, facing);\n"
	"	bool joined = (omMicro & 15) == 13;\n"
	"	if (kind == 36 || kind == 37) {\n"
	"		vec2 grid = omTileGrid(kind);\n"
	"		k *= 1.0 - smoothstep(0.10, 0.26, max(length(dx*grid), length(dy*grid)));\n"
	"	}\n"
	/* omDetail mixes at 0.42 * fade. Suppress the noisy overlay up close. */
	"	if (joined) fade = k * (kind <= 32 ? 0.80 : (kind == 33 ? 0.36 : 0.52)) / 0.42;\n"
	"	float shift = (omMicro & 32768) != 0 ? k * (1.0 - smoothstep(wide ? 96.0 : 64.0, wide ? 216.0 : 128.0, dist)) : 0.0;\n"
	"	vec2 view = vec2(dot(T,V), dot(B,V)) / max(0.32, facing);\n"
#include "room_world.h"
	/* The two NYC brick strips have unrelated UV origins. Anchor both the
	   colour and the light mortar to the wall, not the individual face. */
	"	if (kind == 42) {\n"
	"		vec3 across = abs(passNormal.x) > 0.5 ? vec3(0,1,0) : vec3(1,0,0);\n"
	"		vec2 uv = vec2(dot(passWorldCoord,across), -passWorldCoord.z)/96.0 + vec2(0.0,0.18);\n"
	"		vec2 du = vec2(dot(px,across), -px.z)/96.0, dv = vec2(dot(py,across), -py.z)/96.0;\n"
	"		vec2 cell = uv*vec2(3,6) - vec2(0.65,0.025);\n"
	"		cell.x += 0.5*floor(cell.y);\n"
	"		vec2 d = (fract(cell+0.5)-0.5)*vec2(32,16);\n"
	"		vec2 edge = smoothstep(vec2(0.32), vec2(2.35), abs(d));\n"
	"		float gap = 1.0 - edge.x*edge.y;\n"
	"		vec2 eye = vec2(dot(V,across), -V.z)/max(0.32,facing);\n"
	"		uv -= eye*(0.0035*shift*gap);\n"
	"		vec3 colour = textureGrad(tex,uv,du,dv).rgb * intensity;\n"
	"		vec2 n = -sign(d)*edge.yx*edge*(1.0-edge)*1.15;\n"
	"		float rim = dot(n,vec2(-0.45,-0.85));\n"
	"		albedo = mix(albedo,colour*(1.0 + rim - 0.26*gap),k);\n"
	/* Never interpolate unrelated UVs as the camera moves. Switch while
	   the detail overlay is fully suppressed. */
	"		omDetailUV = k > 0.5 ? uv*1.5 : passTexCoord;\n"
	"		fade = (smoothstep(0.0,0.45,k) - 0.48*smoothstep(0.55,1.0,k))/0.42;\n"
	"		return 0.48*k*(across*n.x - vec3(0,0,n.y));\n"
	"	}\n"
	"	vec4 m = kind > 32 ? omSurfaceHeight(albedo, dx, dy, view, shift, kind)\n"
	"	                   : textureGrad(omMicroMap, vec3(passTexCoord, layer), dx, dy);\n"
	"	if (kind <= 32 && shift > 0.0) {\n"
	"		vec2 ray = view * (((omMicro & 128) != 0 ? 0.009 : 0.014) * shift);\n"
	"		float gap = 1.0 - m.b;\n"
	"		for (int i = 1; i <= 8; ++i) {\n"
	"			float t = float(i)*0.125;\n"
	"			vec4 nextMap = textureGrad(omMicroMap, vec3(passTexCoord - t*ray, layer), dx, dy);\n"
	"			float nextGap = 1.0 - nextMap.b - t;\n"
	"			if (nextGap <= 0.0) {\n"
	"				omDetailUV -= ray*(t + 0.125*nextGap/max(gap-nextGap, 1e-5));\n"
	"				m = textureGrad(omMicroMap, vec3(omDetailUV, layer), dx, dy);\n"
	"				break;\n"
	"			}\n"
	"			gap = nextGap;\n"
	"		}\n"
	"		albedo = textureGrad(tex, omDetailUV, dx, dy).rgb * intensity;\n"
	"	}\n"
	"	if (kind <= 32 && (omMicro & 128) != 0) {\n"
	"		float lod = 0.5 * log2(max(4.0, max(dot(dx,dx), dot(dy,dy))*65536.0));\n"
	"		m = textureLod(omMicroMap, vec3(omDetailUV, layer), joined ? max(1.8,lod) : lod);\n"
	"		if (!joined) k *= 0.78;\n"
	"	}\n"
	"	vec2 n = (m.rg * 255.0 - 128.0) / 127.0;\n"
	"	vec3 slope = T*n.x + B*n.y;\n"
	/* Matte stone still needs soft fill on maps without directional lightmaps. */
	"	vec3 light = vec3(-0.48, 0.32, 0.78);\n"
	"	if (omDlx.x > 0.5) {\n"
	"		vec3 dir = (textureLod(omDeluxe, passLMcoord, 0.0).rgb * 255.0 - 128.0) / 127.0;\n"
	"		light = light * (1.0 - min(length(dir), 1.0)) + dir;\n"
	"	}\n"
	"	float cavity = 1.0 - smoothstep(0.0, 0.62, m.b);\n"
	/* Bend the specular normal gently. Do not give metal mortar shadows. */
	"	if (kind == 40) {\n"
	"		float rim = mix(dot(slope,light), dot(n,vec2(-0.50,-0.86)), 0.65);\n"
	"		albedo *= 1.0 + k * clamp(0.92*rim, -0.32, 0.32);\n"
	"		return 0.30 * k * slope;\n"
	"	}\n"
	"	if (joined) {\n"
	"		float rim = mix(dot(slope,light), dot(n,vec2(-0.50,-0.86)), 0.65);\n"
	"		float depth = kind <= 32 ? 0.24 : 0.15;\n"
	"		albedo *= 1.0 + k * clamp(1.14*rim - depth*cavity + 0.025, -0.42, 0.42);\n"
	/* The water film smooths point-light highlights, not the stone beneath. */
	"		if (kind >= 38) k *= 1.0 - 0.94*smoothstep(0.0, 0.60, wet);\n"
	"		return (kind == 33 ? 0.33 : 0.52) * k * slope;\n"
	"	}\n"
	"	k *= 1.0 - 0.6 * clamp(wet, 0.0, 1.0);\n"
	"	albedo *= 1.0 + k * clamp(0.95 * dot(slope, light) - 0.25 * cavity + 0.04, -0.56, 0.56);\n"
	"	dr = k * (m.a - 0.7);\n"
	"	mat.y = clamp(mat.y + mat.x*dr, 0.0, mat.x);\n"
	/* Keep the fill on mortar, but limit broken highlights under a point light. */
	"	return ((omMicro & 128) != 0 ? 0.55 : 1.0) * k*slope;\n"
	"}\n"
	/* A soft sky fill before the lightmap; real lights use the bent normal. */
	"in vec4 passBevel;\n"
	"uniform float omBevel;\n"
	"vec3 omBevelNormal(inout vec3 albedo, inout vec4 mat, vec3 N)\n"
	"{\n"
	"	bool wide = omBevel > 1.5;\n"
	"	float width = wide ? 3.0 : 1.4;\n"
	"	if (omBevel <= 0.0 || omEmissive > 0.0 || abs(omEmissive + 11.0) < 0.5 ||\n"
	"	    all(greaterThanEqual(passBevel, vec4(width)))) return N;\n"
	"	vec3 eye = vec3(omTexDim.zw, omPdl.w) - passWorldCoord;\n"
	"	float dist = max(length(eye), 0.01);\n"
	"	float farEdge = wide ? 680.0 : 500.0;\n"
	"	if (dist >= farEdge) return N;\n"
	"	float fade = 1.0 - smoothstep(wide ? 260.0 : 160.0, farEdge, dist);\n"
	"	vec4 w = 1.0 - smoothstep(vec4(0.0), vec4(width), passBevel);\n"
	"	if (wide) w *= 1.8 - 0.8 * w;\n"
	"	vec2 t = (w.yw - w.xz) * fade;\n"
	"	vec3 across = abs(N.x) > 0.7 ? vec3(0.0, t) : (abs(N.y) > 0.7 ? vec3(t.y, 0.0, t.x) : vec3(t, 0.0));\n"
	"	vec3 bent = normalize(N + across);\n"
	"	float lobe = pow(max(dot(eye / dist, bent), 0.0), wide ? 5.0 : 12.0);\n"
	"	float edge = max(abs(t.x), abs(t.y));\n"
	/* Spread point highlights across the curve instead of a hot single pixel. */
	"	mat.y = mix(mat.y, max(mat.y, (wide ? 0.82 : 0.68) * mat.x), edge);\n"
	/* Lightmap-only views need a shoulder as well as a highlight. */
	"	if (wide) {\n"
	"		float roll = 4.0 * edge * (1.0 - edge);\n"
	"		float sheen = mix(0.13, 0.245, smoothstep(0.0, 0.08, mat.x));\n"
	"		float up = bent.z - N.z;\n"
	"		albedo *= 1.0 + 0.36 * min(up, 0.0) - 0.11 * roll;\n"
	/* Only the baked light drives the fill. A flash already lights the bent normal. */
	"		omBevelFill = sheen * edge * (0.18 + 0.82 * lobe) * (1.0 - 0.85 * abs(bent.z))\n"
	"		            + 0.09 * max(up, 0.0);\n"
	"		return bent;\n"
	"	}\n"
	"	float strength = mix(0.05, 0.115, smoothstep(0.0, 0.08, mat.x));\n"
	/* On horizontal lips the sky fill already gives a highlight. */
	"	strength *= 1.0 - 0.72 * abs(bent.z);\n"
	"	albedo *= 1.0 + 0.18 * (bent.z - N.z);\n"
	"	albedo += strength * edge * lobe;\n"
	"	return bent;\n"
	"}\n"
#include "room_coat.h"
	"#endif\n"
	"vec3 omMicroSurface(inout vec3 albedo, inout vec4 mat, float wet, out float dr, out float fade)\n"
	"{\n"
	"	dr = 0.0;\n"
	"	fade = 0.0;\n"
	"	vec3 baseNormal = passNormal;\n"
	"	omDetailUV = passTexCoord;\n"
	"#if OM_MICRO\n"
	"	vec3 stoneSlope = vec3(0.0);\n"
	"	if (omMicro >= 256) stoneSlope = omMasonry(albedo, mat, wet, dr, fade);\n"
	"	baseNormal = omBevelNormal(albedo, mat, passNormal);\n"
	"	if (omMicro >= 256) baseNormal = normalize(baseNormal + stoneSlope);\n"
	"	if ((omMicro & 96) == 96 || ((omMicro & 15) == 13 && (omMicro & 32) != 0))\n"
	"		baseNormal = omFinish(baseNormal, mat, albedo, wet);\n"
	"	if ((omMicro & 15) == 13) return baseNormal;\n"
	"	if ((omMicro & 15) != 0 && omEmissive < 0.0)\n"
	"	{\n"
	"		bool wide = (omMicro & 16) != 0;\n"
	"		int tag = (omMicro & 15) - 1, axis = tag / 4, layer = tag % 4;\n"
	"		vec3 P = passWorldCoord, N = normalize(baseNormal);\n"
	"		vec3 V = vec3(omTexDim.zw, omPdl.w) - P;\n"
	"		float dist = max(length(V), 0.01);\n"
	"		float falloff = wide ? smoothstep(192.0, 640.0, dist) : smoothstep(60.0, 164.0, dist);\n"
	"		float k = (1.0 - falloff) * smoothstep(0.1, 0.38, abs(dot(N, V / dist)));\n"
	"		k *= 1.0 - clamp(wet, 0.0, 1.0);\n"
	"		if (layer != 3 && omMicro >= 256 && (omMicro & 128) != 0) k *= 0.35;\n"
	"		bool stone = wide && layer != 3;\n"
	"		float period = stone ? (layer == 2 ? 80.0 : 96.0) : 64.0;\n"
	"		vec2 uv = (axis == 0 ? P.yz : (axis == 1 ? P.xz : P.xy)) / period;\n"
	"		vec2 dx = dFdx(uv), dy = dFdy(uv);\n"
	"		if (k <= 0.0) return baseNormal;\n"
	"		fade = wide ? k * (1.0 - smoothstep(96.0, 320.0, dist)) : k;\n"
	"		vec4 m = textureGrad(omMicroMap, vec3(uv, float(layer)), dx, dy) * 2.0 - 1.0;\n"
	/* Keep the same scratches at arm's length. Compensate for their loss of
	   contrast across mip levels, without sharpening the texture filter. */
	"		if (wide && layer == 3)\n"
	"			m *= 1.0 + 0.8 * smoothstep(0.003, 0.012, max(length(dx), length(dy)));\n"
	"		vec3 slope = axis == 0 ? vec3(0.0, m.xy) : (axis == 1 ? vec3(m.x, 0.0, m.y) : vec3(m.xy, 0.0));\n"
	"		vec3 relief = normalize(N + (slope - N * dot(N, slope)) * (0.62 * k));\n"
	/* Broad environment lobe broken up by the filtered tool marks. Add
	   before lighting so occlusion and light colour apply even without SSR. */
	"		float sheen = 0.0;\n"
	"		if ((omMicro & 96) != 0) {\n"
	"			vec3 R = reflect(-V / dist, relief);\n"
	"			vec2 q = (axis == 0 ? R.yz : (axis == 1 ? R.xz : R.xy)) - vec2(0.28, 0.24);\n"
	"			float lobe = 1.0 / (1.0 + dot(q, q * vec2(6.0, 12.0)));\n"
	"			float grain = clamp(1.0 - m.b * 1.9, 0.12, 1.8);\n"
	"			float mask = smoothstep(0.02, 0.36, max(albedo.r, max(albedo.g, albedo.b)));\n"
	"			float strength = (omMicro & 96) == 64 ? 0.085 : 0.20;\n"
	"			if ((omMicro & 96) == 96) strength *= 0.58 + 0.42*smoothstep(70.0,164.0,dist);\n"
	"			sheen = strength * mask * k * grain * (0.053 + lobe * lobe) * (1.0 - smoothstep(170.0, 465.0, dist));\n"
	"			if ((omMicro & 128) != 0) { albedo += sheen; fade = 0.0; return baseNormal; }\n"
	"		}\n"
	/* Matte surfaces have no baked specular. Give the slopes a diffuse light
	   and shade the pores even on maps without directional lightmaps. */
	"		if (stone) {\n"
	"			vec3 tangent = relief - N * dot(N, relief);\n"
	"			float fill = dot(tangent, vec3(-0.90, 0.76, 1.50));\n"
	"			float cavity = layer == 0 ? 0.98 : (layer == 1 ? 0.83 : 0.56);\n"
	"			albedo *= clamp(1.0 + cavity * m.a * k + fill, 0.38, 1.72);\n"
	"		} else\n"
	"			albedo = albedo * clamp(1.0 + 0.48 * m.a * k + dot(relief - N, vec3(-0.38, 0.34, 0.64)), 0.52, 1.48) + sheen;\n"
	"		float grainRough = (0.18 * m.b + (layer == 3 ? 0.0 : 0.08)) * k;\n"
	"		dr += grainRough;\n"
	"		mat.y = clamp(mat.y + mat.x * grainRough, 0.0, mat.x);\n"
	"		return relief;\n"
	"	}\n"
	"#endif\n"
	"	return baseNormal;\n"
	"}\n"
	/* r_om_dynlamps: the map's bulbs, this frame. HL2 window (1-(d/r)^2)^2, the baked
	   brightness kept, the colour and the round falloff from the bulb. Off: omDlP.y is 0. */
	"layout (std140) uniform uniOMdl {\n"
	"\tvec4 omDlPos[64];\n"
	"\tvec4 omDlCol[64];\n"
	"\tvec4 omDlA[64];\n"
	"\tvec4 omDlDir[64];\n"
	"\tvec4 omDlP;\n"
	"};\n"
	"void omDynLamps(inout vec3 lm, vec3 wp, vec3 nrm, vec3 bulb, float sc)\n"
	"{\n"
	"\tint n = int(omDlP.x + 0.5);\n"
	"\tif (omDlP.y < 0.5 || n <= 0) return;\n"
	"\tvec3 N = normalize(nrm);\n"
	"\tif (omDlP.z > 0.5)\n"
	"\t{\n"
	"\t\t/* no split cache: the bake already has the bulbs. A disk on top was the coins. */\n"
	"\t\tif (omDlP.w > 0.5) return;\n"
	"\t\tvec3 gone = vec3(0.0);\n"
	"\t\tvec3 live = vec3(0.0);\n"
	"\t\tvec3 panel = vec3(0.0);\n"
	"\t\tfloat panelBest = 0.0;\n"
	"\t\tfor (int i = 0; i < 64; i++)\n"
	"\t\t{\n"
	"\t\t\tif (i >= n) break;\n"
	"\t\t\tvec3 L = omDlPos[i].xyz - wp;\n"
	"\t\t\tfloat d = length(L);\n"
	"\t\t\tif (d < 1.0) continue;\n"
	"\t\t\tvec3 l = L / d;\n"
	"\t\t\tfloat ndl = dot(N, l);\n"
	"\t\t\tfloat falloff = omDlDir[i].w;\n"
	"\t\t\tif (falloff > 2.5)\n"
	"\t\t\t{\n"
	"\t\t\t\t/* panel: sit it just in front of the face so the ceiling around it is lit */\n"
	"\t\t\t\tvec3 Lp = (omDlPos[i].xyz + N * 18.0) - wp;\n"
	"\t\t\t\tfloat dp = length(Lp);\n"
	"\t\t\t\tif (dp < 1.0) continue;\n"
	"\t\t\t\tfloat ndp = dot(N, Lp / dp);\n"
	"\t\t\t\tif (ndp <= 0.0) continue;\n"
	"\t\t\t\tfloat rad = clamp(omDlPos[i].w, 48.0, 72.0);\n"
	"\t\t\t\tfloat hn = clamp(dp / rad, 0.0, 1.0);\n"
	"\t\t\t\tfloat win = (1.0 - hn * hn);\n"
	"\t\t\t\twin = win * win * ndp;\n"
	"\t\t\t\tif (win > panelBest)\n"
	"\t\t\t\t{\n"
	"\t\t\t\t\tpanelBest = win;\n"
	"\t\t\t\t\tpanel = omDlCol[i].rgb * win;\n"
	"\t\t\t\t}\n"
	"\t\t\t\tcontinue;\n"
	"\t\t\t}\n"
	"\t\t\tif (ndl <= 0.0) continue;\n"
	"\t\t\tfloat inten = omDlA[i].x;\n"
	"\t\t\tfloat fade = max(omDlA[i].y, 0.001);\n"
	"\t\t\tfloat fall;\n"
	"\t\t\tif (falloff >= 1.5) fall = inten / max(d * d, 1.0);\n"
	"\t\t\telse if (falloff >= 0.5) fall = inten / max(d, 1.0);\n"
	"\t\t\telse fall = inten - d * fade;\n"
	"\t\t\tfloat axis = 1.0;\n"
	"\t\t\tif (omDlCol[i].w > 0.5)\n"
	"\t\t\t{\n"
	"\t\t\t\tfloat ca = -dot(l, omDlDir[i].xyz);\n"
	"\t\t\t\tif (ca < omDlA[i].w || ca <= 0.0) continue;\n"
	"\t\t\t\taxis = pow(max(ca, 0.001), max(omDlA[i].z, 0.001));\n"
	"\t\t\t}\n"
	"\t\t\tvec3 est = omDlCol[i].rgb * (max(fall, 0.0) * ndl * axis / 255.0) * sc;\n"
	"\t\t\tif (omDlPos[i].w > 0.5)\n"
	"\t\t\t{\n"
	"\t\t\t\t/* put the bake back unchanged, then a soft add only where that layer is dim */\n"
	"\t\t\t\tvec3 back = min(est, max(bulb, vec3(0.0)));\n"
	"\t\t\t\tgone += back;\n"
	"\t\t\t\tlive += back;\n"
	"\t\t\t\t/* the 420-unit tail of these bulbs sums into a flat floor. Keep only the near pool. */\n"
	"\t\t\t\tif (falloff >= 1.5)\n"
	"\t\t\t\t{\n"
	"\t\t\t\t\tfloat hn = clamp(d / 90.0, 0.0, 1.0);\n"
	"\t\t\t\t\tfloat win = (1.0 - hn * hn);\n"
	"\t\t\t\t\twin = win * win * ndl;\n"
	"\t\t\t\t\tlive += omDlCol[i].rgb * (win * 0.35) * sc;\n"
	"\t\t\t\t}\n"
	"\t\t\t}\n"
	"\t\t}\n"
	"\t\tgone = min(gone, max(bulb, vec3(0.0)));\n"
	"\t\tlive += panel * 0.10 * sc;\n"
	"\t\tlm = max(lm - gone, vec3(0.0)) + live;\n"
	"\t\treturn;\n"
	"\t}\n"
	"\tvec3 bestc = vec3(0.0);\n"
	"\tfloat best = 0.0;\n"
	"\tfor (int i = 0; i < 64; i++)\n"
	"\t{\n"
	"\t\tif (i >= n) break;\n"
	"\t\tvec3 L = omDlPos[i].xyz - wp;\n"
	"\t\tfloat d = length(L);\n"
	"\t\tif (d < 1.0 || d > 320.0) continue;\n"
	"\t\tvec3 l = L / d;\n"
	"\t\tfloat ndl = dot(N, l);\n"
	"\t\tif (ndl <= 0.0) continue;\n"
	"\t\tvec3 axis = vec3(0.0, 0.0, -1.0);\n"
	"\t\tif (omDlCol[i].w > 0.5) axis = normalize(omDlDir[i].xyz);\n"
	"\t\tfloat facing = -dot(L, axis); /* in front of the bulb, not on the panel behind it */\n"
	"\t\tif (facing < 24.0 || facing > 200.0) continue; /* a short map radius was skipping the floor */\n"
	"\t\tfloat hd = length(L + axis * facing);\n"
	"\t\tfloat prad = omDlA[i].y;\n"
	"\t\tif (prad < 64.0) prad = 64.0;\n"
	"\t\tif (prad > 80.0) prad = 80.0;\n"
	"\t\tif (hd >= prad) continue;\n"
	"\t\tfloat hn = hd / prad;\n"
	"\t\tfloat win = (1.0 - hn * hn);\n"
	"\t\twin = win * win * ndl;\n"
	"\t\tif (omDlCol[i].w > 0.5)\n"
	"\t\t{\n"
	"\t\t\tfloat ca = dot(-l, omDlDir[i].xyz);\n"
	"\t\t\tif (ca < omDlA[i].w || ca <= 0.0) continue;\n"
	"\t\t\twin *= pow(max(ca, 0.001), max(omDlA[i].z, 0.001));\n"
	"\t\t}\n"
	"\t\tif (win > best)\n"
	"\t\t{\n"
	"\t\t\tbest = win;\n"
	"\t\t\tbestc = omDlCol[i].rgb;\n"
	"\t\t}\n"
	"\t}\n"
	"\tif (best < 0.02) return;\n"
	"\tfloat k = best;\n"
	"\tif (k > 1.0) k = 1.0;\n"
	"\tif (omDlP.z > 0.5)\n"
	"\t{\n"
	"\t\t/* fade the lamp layer out under the live bulb and put that amount back */\n"
	"\t\tfloat mag = max(bulb.r, max(bulb.g, bulb.b));\n"
	"\t\tlm = max(lm - bulb * k, vec3(0.0));\n"
	"\t\tlm += bestc * (k * mag);\n"
	"\t}\n"
	"\telse\n"
	"\t{\n"
	"\t\tlm *= mix(1.0, 0.18, k);\n"
	"\t\tlm += bestc * (k * 0.45);\n"
	"\t}\n"
	"}\n"
	;
static const char* fragmentSrc3DlmNoColor = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		struct DynLight { // gl3UniDynLight in C
			vec3 lightOrigin;
			float _pad;
			//vec3 lightColor;
			//float lightIntensity;
			vec4 lightColor; // .a is intensity; this way it also works on OSX...
			// (otherwise lightIntensity always contained 1 there)
		};

		layout (std140) uniform uniLights
		{
			DynLight dynLights[32];
			uint numDynLights;
			uint _pad1; uint _pad2; uint _pad3; // FFS, AMD!
		};

		uniform sampler2D tex;

		uniform sampler2D lightmap0;
		uniform sampler2D lightmap1;
		uniform sampler2D lightmap2;
		uniform sampler2D lightmap3;

		uniform vec4 lmScales[4];

		// OpenMerc: 1 for translucent surfaces with lightmap (si3DlmTrans)
		uniform int omTranslucent;

		// OpenMerc: SPEC-410 lightmap colour correction (256 x 1, GL_TEXTURE5;
		// all 255 for r_fullbright and night vision)
		uniform sampler2D omColorTable;

		// OpenMerc (I4c): dynamic light of SoF maps per lightmap sample (gl3_dynlight.c), 0 elsewhere
		uniform sampler2D omDynLight;
		// OpenMerc: the detail texture in the program (gl3_detail.c GL3_Detail_InShader), GL_TEXTURE6 while the
		// per-pixel lights leave the CPU light layer unused; scale st, scroll st (0 = no detail)
		uniform sampler2D omDetail;
		uniform vec4 omDetailP;

		// OpenMerc (I4c): gl_monolightmap latched at map load: 0 '0', 1 L, 2 I, 3 C, 4 A, 5 other
		uniform int omMono;

		in vec2 passLMcoord;
		in vec3 passWorldCoord;
		in vec3 passNormal;
		flat in uint passLightFlags;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			// OpenMerc: alpha-tested world textures (SoF .m32 flag 0x800,
			// grates, fences; also Quake II palette index 255); GFX-modern r_om_a2c: sample coverage under MSAA
			float omCov = omCoverage(texel.a);
			if(omTranslucent == 0 && omCov <= 0.0)
				discard;

			// apply intensity
			texel.rgb *= intensity;

			// apply lightmap
			vec4 lmTex = texture(lightmap0, passLMcoord) * lmScales[0];
			// OpenMerc: the other light styles only where the face has them (most faces: style 0 alone; uniform branch, no fetch)
			vec3 omBulb = vec3(0.0);
			if(lmScales[1] != vec4(0.0))
			{
				vec4 omLm1 = texture(lightmap1, passLMcoord) * lmScales[1];
				omBulb = omLm1.rgb;
				lmTex += omLm1;
			}
			if(lmScales[2] != vec4(0.0)) lmTex += texture(lightmap2, passLMcoord) * lmScales[2];
			if(lmScales[3] != vec4(0.0)) lmTex += texture(lightmap3, passLMcoord) * lmScales[3];
			vec3 omLm0 = lmTex.rgb; // the lightmap before the shadows of moving casters (their common floor)
			omCsmApply(lmTex.rgb, passWorldCoord, passNormal); // GFX-modern: sun shadows of moving casters (gl3_csm.c)
			omLsApply(lmTex.rgb, omLm0, passWorldCoord, passNormal); // GFX-modern: lamp shadows of moving casters (gl3_lshadow.c)
			omDynLamps(lmTex.rgb, passWorldCoord, passNormal, omBulb, lmScales[0].r); // r_om_dynlamps: bulbs, this frame
			lmTex.rgb += omLightningLight(passWorldCoord, passNormal); // GFX-modern r_om_rain: lightning
			if(omPdl.x < 0.5) // r_om_pdlight replaces the CPU dlight layer (it stays black then)
				lmTex.rgb += texture(omDynLight, passLMcoord).rgb; // OpenMerc (I4c): not multiplied by gl_modulate

			if(passLightFlags != 0u && omPdl.x > 0.5 && OM_DLNEW == 0)
			{
				lmTex.rgb += omSoFDlights(passLightFlags); // GFX-modern r_om_pdlight
			}
			else if(passLightFlags != 0u && OM_DLNEW == 0)
			{
				// TODO: or is hardcoding 32 better?
				for(uint i=0u; i<numDynLights; ++i)
				{
					// I made the following up, it's probably not too cool..
					// it basically checks if the light is on the right side of the surface
					// and, if it is, sets intensity according to distance between light and pixel on surface

					// dyn light number i does not affect this plane, just skip it
					if((passLightFlags & (1u << i)) == 0u)  continue;

					float intens = dynLights[i].lightColor.a;
					if(intens < 0.0) continue;

					vec3 lightToPos = dynLights[i].lightOrigin - passWorldCoord;
					float distLightToPos = length(lightToPos);
					float fact = max(0.0, intens - distLightToPos - 52.0);

					// move the light source a bit further above the surface
					// => helps if the lightsource is so close to the surface (e.g. grenades, rockets)
					//    that the dot product below would return 0
					// (light sources that are below the surface are filtered out by lightFlags)
					lightToPos += passNormal*32.0;

					// also factor in angle between light and point on surface
					fact *= max(0.0, dot(passNormal, normalize(lightToPos)));


					lmTex.rgb += dynLights[i].lightColor.rgb * fact * (1.0/256.0);
				}
			}

			// turn lightcolor into grey for gl3_colorlight 0
			lmTex.rgb = vec3(0.333 * (lmTex.r+lmTex.g+lmTex.b));

			// OpenMerc, SPEC-410 lightmap building: the summed light is rounded and
			// clamped at 0, scaled down when its brightest channel exceeds 255, and
			// stored through the image colour table
			vec3 omL = max(floor(lmTex.rgb * 255.0 + 0.5), vec3(0.0));
			float omA = max(omL.r, max(omL.g, omL.b));
			if(omA > 255.0)
			{
				omL = floor(omL * (255.0 / omA));
				omA = floor(omA * (255.0 / omA));
			}
			// OpenMerc (I4c): the texel by gl_monolightmap (SPEC-410 Lightmaps): 0 colour table (RGB),
			// L luminance A, I intensity A, C colour-weighted alpha (RGBA), A (0,0,0,255-A) RGBA, others RGB black;
			// the lightmap alpha reaches the alpha test (texture x lightmap, multitexture modulate)
			float omLmAlpha = 1.0;
			if(omMono == 0)
			{
				lmTex.r = texture(omColorTable, vec2((omL.r + 0.5) / 256.0, 0.5)).r;
				lmTex.g = texture(omColorTable, vec2((omL.g + 0.5) / 256.0, 0.5)).r;
				lmTex.b = texture(omColorTable, vec2((omL.b + 0.5) / 256.0, 0.5)).r;
			}
			else if(omMono == 1)
			{
				lmTex.rgb = vec3(omA / 255.0);
			}
			else if(omMono == 2)
			{
				lmTex.rgb = vec3(omA / 255.0);
				omLmAlpha = omA / 255.0;
			}
			else if(omMono == 3)
			{
				float omC = 255.0 - floor((omL.r + omL.g + omL.b) / 3.0);
				lmTex.rgb = floor(omL * (omC / 255.0)) / 255.0;
				omLmAlpha = omC / 255.0;
			}
			else
			{
				lmTex.rgb = vec3(0.0);
				omLmAlpha = (omMono == 4) ? (255.0 - omA) / 255.0 : 1.0;
			}
			if(omTranslucent == 0 && omLmAlpha < 1.0 && texel.a * omLmAlpha <= 0.05) // (omLmAlpha 1: tested above)
				discard;

			lmTex.rgb *= overbrightbits;
			// OpenMerc GFX-modern r_om_ssr: material of opaque faces (translucent ones keep the default and fade
			// what is behind them); the reflection pass smooths it across texture seams and adds the wet darkening
			// and the lamp glints (gl3_post.c)
			float omWetK = 0.0;
			vec4 omMat = (omTranslucent == 0) ? omMaterial(passWorldCoord, passNormal, omWetK) : vec4(0.0);
			float omDr, omFade;
			vec3 omN = omMicroSurface(texel.rgb, omMat, omWetK, omDr, omFade);
			// GFX-modern r_om_capsule: the soft contact shadows of the models in the baked (ambient) light
			if(omCapN > 0)
				lmTex.rgb *= omCapsuleAO(passWorldCoord, passNormal);
			// GFX-modern r_om_deluxe: the highlight of the baked light (before the dynamic lights join the lightmap)
			vec3 omDxS = vec3(0.0);
			if(omDlx.x > 0.5 && omMat.x > 0.001)
			{
				float omLvl = (omDlx.z > 0.5 && normalize(passNormal).z > 0.5) ? 0.4 : 1.0;
				omDxS = omDeluxeSpec(lmTex.rgb, omN, passLMcoord, omMat.x, omMat.y / omMat.x) * (omDlx.y * omLvl);
			}
			omDxS += lmTex.rgb * omBevelFill;
			// GFX-modern r_om_dlight_model 1: the dynamic lights in linear light, their highlight by the material
			vec3 omDlS = vec3(0.0);
			if(OM_DLNEW != 0 && passLightFlags != 0u)
			{
				float omRf = (omMat.x > 0.001) ? omMat.y / omMat.x : 0.7 + omDr;
				lmTex.rgb += omDlightsNew(passLightFlags, omN, clamp(omRf, 0.22, 1.0), 0.04 + 0.4 * omMat.x, omDlS) * overbrightbits;
			}
			lmTex.rgb += omBeamLight(passWorldCoord, passNormal) * overbrightbits;
			outColor = lmTex*texel;
			outColor.rgb += omDlS + omDxS;
			if(omDlx.y < -1.5) // r_om_deluxe -2: the baked highlight alone (x 10, material or not)
				outColor.rgb = omDeluxeSpec(lmTex.rgb, omN, passLMcoord, max(omMat.x, 0.1), (omMat.x > 0.001) ? omMat.y / omMat.x : 0.3) * 10.0;
			else if(omDlx.y < 0.0) // r_om_deluxe -1: the light directions (grey 0.5 = none)
				outColor.rgb = texture(omDeluxe, passLMcoord).rgb;
			if(OM_DLNEW != 0 && omPdl.z < 0.0) // r_om_dlight_spec -1: the normal (rgb) where a dlight is flagged
				outColor.rgb = (passLightFlags != 0u) ? normalize(omN) * 0.5 + 0.5 : vec3(0.0);
			float omFogK = 1.0;
			// OpenMerc (I4c): gl_fogmode 1, linear fog of the face's fog region (SPEC-410)
			if(omFogParams.z != 0.0)
			{
				float omFd = abs(dot(omFogPlane.xyz, passWorldCoord) + omFogPlane.w);
				float omDen = omFogParams.y - omFogParams.x;
				if(abs(omDen) < 0.0001) omDen = 0.0001;
				omFogK = clamp((omFogParams.y - omFd) / omDen, 0.0, 1.0);
				outColor.rgb = mix(omFogColor.rgb, outColor.rgb, omFogK);
			}
			outColor.rgb = pow(outColor.rgb, vec3(gamma)); // apply gamma correction to result

			outColor.a = (omTranslucent != 0) ? texel.a*alpha : omCov; // OpenMerc: SoF translucent surfaces have lightmaps (opaque: 1, or the r_om_a2c coverage)
			// OpenMerc GFX-modern: SURF_LIGHT faces are bloom sources, hidden by the fog in front of them
			if(omEmissive > 50.0) // a little lamp by its name (100 + weight): lit by itself, not by the room
			{
				// only its lit pixels (bright and coloured, or near white), not the casing around them
				float hi = max(texel.r, max(texel.g, texel.b)), lo = min(texel.r, min(texel.g, texel.b));
				float lit = smoothstep(0.2, 0.6, hi) * max((hi - lo) / max(hi, 0.001), smoothstep(0.82, 0.95, lo));
				outEmissive = vec4(pow(texel.rgb, vec3(gamma)) * (omFogK * (omEmissive - 100.0) * lit), outColor.a);
			}
			else if(omEmissive > 0.0)
				outEmissive = vec4(pow(lmTex.rgb * texel.rgb, vec3(gamma)) * (omFogK * omEmissive), outColor.a);
			if(omTranslucent == 0)
				outMaterial = vec4(omMat.rg * omFogK, omWetK * omFogK, clamp(dot(lmTex.rgb, vec3(0.3, 0.5, 0.2)), 0.0, 1.0)); // OpenMerc GFX-modern r_om_ssr: reflectivity, x roughness, wetness, light
			// OpenMerc GFX-modern r_om_mirror: a face on the mirrored plane shows the mirror image (no screen-space reflection)
			if(abs(omEmissive + 11.0) < 0.5 && (omMirror.x > 0.5 || omMirror.y > 0.5))
			{
				vec3 omMc = omMirrorColor(outColor.rgb, passWorldCoord);
				if(omMc != outColor.rgb)
				{
					outColor.rgb = omMc;
					outMaterial = vec4(0.0, 0.0, 0.0, 1.0);
				}
			}
			// OpenMerc: the detail pass's 2 x dst x src (FX blend 5) on the finished colour; the emissive output
			// keeps its value as under the pass (its neutral 0.5)
			if(omDetailP.x != 0.0)
				outColor.rgb *= mix(2.0 * texture(omDetail, omDetailUV * omDetailP.xy + omDetailP.zw).rgb, vec3(1.0), 0.42 * omFade);
		}
);

static const char* fragmentSrc3Dcolor = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		void main()
		{
			vec4 texel = color;

			// apply gamma correction and intensity
			// texel.rgb *= intensity; TODO: use intensity here? (this is used for beams)
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrc3Dsky = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;
		uniform vec4 omSkyTint; // OpenMerc GFX-modern r_om_rain: overcast sky, lightning flash (gl3_post.c)
		uniform float omBloodNight;
		uniform float omSkyScale; // OpenMerc GFX-modern: the sky's brightness (pics/sky/<name>.txt "scale", gl3_warp.c)
		uniform vec3 omSkyFill; // with omSkyScale -1: the colour of the fog the holes of the map are filled with
		// OpenMerc GFX-modern r_om_skyflow: a layer of cloud masses drifting with a wind over the painted sky - value-noise
		// fbm on a plane overhead (the direction over its height: no seams between the faces of the box), lightening and
		// darkening what is painted. xy the wind (world, unit), z strength, w speed. Only above the horizon: a painted
		// city skyline stays as it is. (A flow-map drift of the painted clouds themselves doubled them when made visible)
		uniform vec4 omSkyFlow;
		// OpenMerc E18: the clouds lit by a lightning strike. xyz towards the channel, w the flash (0 none); omSkyRef the
		// colour of the open sky (w 1: known) - a texel far from it is painted (a tower of jpn2's skyline) and stays dark
		uniform vec4 omSkyBolt;
		uniform vec4 omSkyRef;
		in vec3 passSkyDir;

		float SkyHash(vec2 p) { vec3 q = fract(vec3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
		float SkyNoise(vec2 p)
		{
			vec2 i = floor(p), f = fract(p);
			f = f * f * (3.0 - 2.0 * f);
			return mix(mix(SkyHash(i), SkyHash(i + vec2(1.0, 0.0)), f.x), mix(SkyHash(i + vec2(0.0, 1.0)), SkyHash(i + vec2(1.0)), f.x), f.y);
		}

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);
			vec3 D = normalize(passSkyDir);
			float k = smoothstep(0.08, 0.35, D.z) * omSkyFlow.z;
			if (k > 0.0)
			{
				vec2 w = omSkyFlow.xy * (time * omSkyFlow.w);
				vec2 P = D.xy / max(D.z, 0.12) * 1.3;
				// the layers move at their own speeds (higher clouds slower): the sky does not slide as one sheet
				float f = SkyNoise(P + w) * 0.5 + SkyNoise(P * 2.1 + w * 1.35 + 7.3) * 0.3 + SkyNoise(P * 4.7 + w * 1.8 + 3.1) * 0.2;
				texel.rgb *= mix(1.0, 0.6 + 0.8 * smoothstep(0.25, 0.75, f), min(k, 1.0));
			}

			if (omSkyBolt.w > 0.0)
			{
				float c = dot(D, omSkyBolt.xyz);
				float lobe = exp((c - 1.0) * 5.0); // half at about 34 degrees from the channel
				float core = exp((c - 1.0) * 60.0); // the cloud right around it
				float open = smoothstep(-0.05, 0.12, D.z);
				if (omSkyRef.w > 0.0)
				{
					// the colour test on the mean of 3x3 texels 1.5 apart: the painted sky is grainy, a test per texel
					// lit it in speckles
					vec2 px = 1.5 / vec2(textureSize(tex, 0));
					vec3 m = vec3(0.0);
					for (int j = -1; j <= 1; j++)
						for (int i = -1; i <= 1; i++)
							m += texture(tex, passTexCoord + vec2(float(i), float(j)) * px).rgb;
					m /= 9.0;
					vec3 tol = vec3(4.0 / 255.0) + 0.6 * omSkyRef.rgb;
					vec3 q = abs(m - omSkyRef.rgb) / tol;
					// and the texel itself: around a lit window of a painted tower the mean of black and yellow is
					// the sky's colour (the windows were ringed with light)
					vec3 q1 = abs(texel.rgb - omSkyRef.rgb) / tol;
					open *= (1.0 - smoothstep(0.7, 1.5, max(q.r, max(q.g, q.b)))) *
						(1.0 - smoothstep(0.9, 1.45, max(q1.r, max(q1.g, q1.b))));
				}
				float f = omSkyBolt.w * open;
				// the painted clouds light up in their own pattern (more in blue: lightning is white, the city glow red),
				// and a cool glow of the lit cloud deck over them
				texel.rgb = texel.rgb * (1.0 + f * (0.6 * lobe + 1.2 * core + 0.12) * vec3(0.9, 1.3, 1.9))
					+ f * (0.11 * lobe + 0.5 * core + 0.015) * vec3(0.72, 0.8, 1.0);
			}

			// TODO: something about GL_BLEND vs GL_ALPHATEST etc

			// apply gamma correction
			// texel.rgb *= intensity; // TODO: really no intensity for sky?
			vec3 omTint = (omSkyTint.r + omSkyTint.g + omSkyTint.b > 0.0) ? omSkyTint.rgb : vec3(1.0);
			outColor.rgb = pow(texel.rgb * omTint * (omSkyScale > 0.0 ? omSkyScale : 1.0), vec3(gamma));
			if (omBloodNight > 0.0)
			{
				// Confine the glow to the low cloud bank; keep painted windows bright.
				float band = (1.0 - smoothstep(0.08, 0.52, abs(D.z - 0.15))) * smoothstep(-0.07, 0.10, D.z);
				float luma = dot(outColor.rgb, vec3(0.3, 0.6, 0.1));
				vec3 red = outColor.rgb * vec3(0.96, 0.34, 0.39) + vec3(0.18, 0.008, 0.002);
				outColor.rgb = mix(outColor.rgb, red, omBloodNight * band * (1.0 - smoothstep(0.51, 0.82, luma)));
			}
			if (omSkyScale < -0.5) outColor.rgb = omSkyFill; // -1: the holes of the map inside an opaque fog (gl3_warp.c)
			outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrc3Dsprite = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			// apply gamma correction and intensity
			texel.rgb *= intensity;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrc3DspriteAlpha = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			if(texel.a <= 0.666)
				discard;

			// apply gamma correction and intensity
			texel.rgb *= intensity;
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			//outColor.a = texel.a*alpha; // I think alpha shouldn't be modified by gamma and intensity
			outColor.a = texel.a; // I think in this case alpha from uni3d shouldn't be used
		}
);

static const char* vertexSrc3Dwater = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D
		void main()
		{
			passTexCoord = texCoord;

			gl_Position = transProjView * transModel * vec4(position, 1.0);
		}
);

static const char* vertexSrcAlias = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		out vec4 passColor;

		void main()
		{
			passColor = vertColor*overbrightbits;
			passTexCoord = texCoord;
			gl_Position = transProjView* transModel * vec4(position, 1.0);
		}
);

static const char* fragmentSrcAlias = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		uniform sampler2D tex;

		in vec4 passColor;

		void main()
		{
			vec4 texel = texture(tex, passTexCoord);

			// apply gamma correction and intensity
			texel.rgb *= intensity;
			texel.a *= alpha; // is alpha even used here?
			texel *= min(vec4(1.5), passColor);

			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrcAliasColor = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		in vec4 passColor;

		void main()
		{
			vec4 texel = passColor;

			// apply gamma correction and intensity
			// texel.rgb *= intensity; // TODO: color-only rendering probably shouldn't use intensity?
			texel.a *= alpha; // is alpha even used here?
			outColor.rgb = pow(texel.rgb, vec3(gamma));
			outColor.a = texel.a; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* vertexSrcParticles = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		out vec4 passColor;

		void main()
		{
			passColor = vertColor;
			gl_Position = transProjView * transModel * vec4(position, 1.0);

			// abusing texCoord for pointSize, pointDist for particles
			float pointDist = texCoord.y*0.1; // with factor 0.1 it looks good.

			gl_PointSize = texCoord.x/pointDist;
		}
);

static const char* fragmentSrcParticles = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		in vec4 passColor;

		void main()
		{
			vec2 offsetFromCenter = 2.0*(gl_PointCoord - vec2(0.5, 0.5)); // normalize so offset is between 0 and 1 instead 0 and 0.5
			float distSquared = dot(offsetFromCenter, offsetFromCenter);
			if(distSquared > 1.0) // this makes sure the particle is round
				discard;

			vec4 texel = passColor;

			// apply gamma correction and intensity
			//texel.rgb *= intensity; TODO: intensity? Probably not?
			outColor.rgb = pow(texel.rgb, vec3(gamma));

			// I want the particles to fade out towards the edge, the following seems to look nice
			texel.a *= min(1.0, particleFadeFactor*(1.0 - distSquared));

			outColor.a = texel.a; // I think alpha shouldn't be modified by gamma and intensity
		}
);

static const char* fragmentSrcParticlesSquare = MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		in vec4 passColor;

		void main()
		{
			// outColor = passColor;
			// so far we didn't use gamma correction for square particles, but this way
			// uniCommon is referenced so hopefully Intels Ivy Bridge HD4000 GPU driver
			// for Windows stops shitting itself (see https://github.com/yquake2/yquake2/issues/391)
			outColor.rgb = pow(passColor.rgb, vec3(gamma));
			outColor.a = passColor.a;
		}
);


// ############## OpenMerc: Soldier of Fortune 2D and effects (SPEC-412) #####################

// 2D with the fixed-function state of the original per vertex:
// mode.x = texture mode (0 modulate, 1 replace, 2 untextured), mode.y = alpha test (> 0.05)
static const char* vertexSrcSoF2D = MULTILINE_STRING(

		in vec2 position;   // GL3_ATTRIB_POSITION
		in vec2 texCoord;   // GL3_ATTRIB_TEXCOORD
		in vec4 vertColor;  // GL3_ATTRIB_COLOR
		in vec2 lmTexCoord; // GL3_ATTRIB_LMTEXCOORD, used as mode

		layout (std140) uniform uni2D
		{
			mat4 trans;
		};

		out vec2 passTexCoord;
		out vec4 passColor;
		flat out vec2 passMode;

		void main()
		{
			gl_Position = trans * vec4(position, 0.0, 1.0);
			passTexCoord = texCoord;
			passColor = vertColor;
			passMode = lmTexCoord;
		}
);

static const char* fragmentSrcSoF2D = MULTILINE_STRING(

		in vec2 passTexCoord;
		in vec4 passColor;
		flat in vec2 passMode;

		uniform sampler2D tex;

		out vec4 outColor;

		void main()
		{
			vec4 c;

			if(passMode.x > 1.5)
			{
				c = passColor;
			}
			else
			{
				vec4 t = texture(tex, passTexCoord);
				c = (passMode.x > 0.5) ? t : t * passColor;
			}

			if(passMode.y > 0.5 && c.a <= 0.05)
				discard;

			outColor = c;
		}
);

// 3D effects: alpha quads, chains, alpha surfaces, fog overlays, detail pass
static const char* vertexSrcSoFfx = MULTILINE_STRING(

		// it gets attributes and uniforms from vertexCommon3D

		out vec4 passColor;
		out float passFogDist;
		out vec3 passFxWorld;
		out float passLiqSky; // r_om_water: how open the sky is over the vertex (gl3_liquid.c, lightmap slot)
		out vec2 passHeatFlow; // B3: UV flow of this card, or the haze column (origin z, half height)

		uniform vec4 fogplane; // view forward and -forward . eye
		uniform vec4 omLiq;    // r_om_water: x mode (0 off), y time
		uniform vec4 omLiqEye; // r_om_water: eye xyz
		uniform vec4 omLiqRefl; // r_om_water: w 1 = the ripple tile, its heights in b
		uniform sampler2D omLiqTile;

		// GFX-modern r_om_water: the slow swell (three long waves; rough and calm patches drift over it) - its height
		// lifts the water's vertices (the warped faces are cut into 64-unit pieces), its slope tilts the ripples
		float omLiqGroup(vec2 p, float t)
		{
			return 0.6 + 0.4 * sin(dot(p, vec2(0.0041, 0.0029)) + t * 0.31);
		}

		float omLiqSwellH(vec2 p, float t)
		{
			return omLiqGroup(p, t) * (1.6 * sin(dot(p, vec2(0.020, 0.012)) + t * 1.05)
				+ 1.0 * sin(dot(p, vec2(-0.013, 0.027)) + t * 1.42)
				+ 0.6 * sin(dot(p, vec2(0.031, -0.024)) + t * 1.9));
		}

		void main()
		{
			vec4 wp = transModel * vec4(position, 1.0);

			if(omLiq.x > 0.5)
			{
				wp.z += omLiqSwellH(wp.xy, omLiq.y);
				// r_om_water_3d: the ripples' own heights (the two big layers of the tile the normal is made of),
				// fading out by 1100 units where the faces are no longer cut small (gl3_liquid.c)
				if(omLiqRefl.w > 1.01)
				{
					vec2 p = wp.xy;
					float t = omLiq.y;
					float hh = (textureLod(omLiqTile, mat2(0.80, 0.60, -0.60, 0.80) * p * 0.00195 + t * vec2(0.0090, 0.0047), 0.0).b - 0.5) * 2.0
						+ (textureLod(omLiqTile, mat2(-0.28, 0.96, -0.96, -0.28) * p * 0.0047 + t * vec2(-0.0123, 0.0101), 0.0).b - 0.5) * 1.0;
					wp.z += hh * (omLiqRefl.w - 1.0) * (1.0 - smoothstep(700.0, 1100.0, distance(wp.xyz, omLiqEye.xyz)));
				}
			}

			passTexCoord = texCoord;
			passColor = vertColor;
			passFogDist = abs(dot(fogplane.xyz, wp.xyz) + fogplane.w);
			passFxWorld = wp.xyz;
			passLiqSky = lmTexCoord.x;
			passHeatFlow = lmTexCoord;
			gl_Position = transProjView * wp;
		}
);

static const char* fragmentSrcSoFfx =
	MULTILINE_STRING(

		// it gets attributes and uniforms from fragmentCommon3D

		in vec4 passColor;
		in float passFogDist;
		in vec3 passFxWorld;

		uniform sampler2D tex;
		uniform int texmode;   // 0 modulate, 1 replace, 2 untextured
		uniform int alphatest; // > 0.05
		uniform int fogmode;   // 0 off, 1 linear, 2 the regions per pixel (E19), 3 the same for an additive effect
		uniform float fogstart;
		uniform float fogend;
		uniform vec4 fogcolor;

		// OpenMerc GFX-modern (gl3_post.c): emissive output (x, y, z, mode) and soft particles
		uniform vec4 omEmis;   // mode 0: (0, 0, 0, a), 1: colour * x, 2: constant xyz
		uniform vec4 omFxLight; // B2 r_om_fxradiance: y gamma, z capture this draw, w copy colour into the light target
		uniform vec4 omSoftP;  // projection C, D; depth range min, max
		uniform vec4 omSoftV;  // 1 / framebuffer size, fade distance, mode (0 off, 1 alpha, 2 colour)
		uniform vec4 omFxHeat; // B3 r_om_fxheat: x mode (0 off, 1 boil, 2 hot sprite shaded per pixel, 3 haze), zw 1/framebuffer size
		uniform vec3 omFxEye; // E2 view jet: ray origin
		uniform sampler2D omDepth;

		// r_om_ppfog: the SoF fog region overlay alpha per fragment (gl3_fog.c OverlayAlpha)
		uniform vec4 omPF0;    // eye xyz, enabled
		uniform vec4 omPF1;    // start, range, max alpha 0..255, height falloff
		uniform vec4 omPF2;    // maxs z, size z, alpha scale, planes
		uniform vec4 omPFPl[5];

		float omPPFog(vec3 p, float shimmer)
		{
			vec3 d = p - omPF0.xyz;
			float D0 = dot(d, d);
			float D = D0;
			int n = int(omPF2.w);
			for(int k = 0; k < 5; k++)
			{
				if(k >= n) break;
				float a = dot(omPFPl[k].xyz, omPF0.xyz) - omPFPl[k].w;
				float b = omPFPl[k].w - dot(omPFPl[k].xyz, p);
				if(a != 0.0 && b != 0.0 && ((a > 0.0) != (b > 0.0))) continue;
				float s = a * a + b * b;
				if(s > 0.0) D = min(D, D0 * b * b / s);
			}
			D += shimmer;
			float al = (omPF1.y != 0.0) ? (D - omPF1.x) / omPF1.y : 0.0;
			al = clamp(al, 0.0, omPF1.z);
			if(omPF1.w > 0.5 && omPF2.y > 0.0)
			{
				float h = (omPF2.x - p.z) / omPF2.y;
				al *= h * h;
			}
			float fa = floor(al) / 255.0;
			return fa * mix(omPF2.z, 1.0, fa); // gl3_fog.c GL3_Fog_DimAlpha
		}

		// the same with the parameters of region r from the region table (gl3_fog.c FogTableUpload, 8 texels a row)
		uniform highp sampler2D omFogTab;

		float omPPFogTab(vec3 p, float shimmer, int r)
		{
			vec4 t0 = texelFetch(omFogTab, ivec2(0, r), 0); // start, range, max alpha, height falloff
			vec4 t1 = texelFetch(omFogTab, ivec2(1, r), 0); // maxs z, size z, dim, planes
			vec3 d = p - omPF0.xyz;
			float D0 = dot(d, d);
			float D = D0;
			int n = int(t1.w);
			for(int k = 0; k < 5; k++)
			{
				if(k >= n) break;
				vec4 pl = texelFetch(omFogTab, ivec2(2 + k, r), 0);
				float a = dot(pl.xyz, omPF0.xyz) - pl.w;
				float b = pl.w - dot(pl.xyz, p);
				if(a != 0.0 && b != 0.0 && ((a > 0.0) != (b > 0.0))) continue;
				float s = a * a + b * b;
				if(s > 0.0) D = min(D, D0 * b * b / s);
			}
			D += shimmer;
			float al = (t0.y != 0.0) ? (D - t0.x) / t0.y : 0.0;
			al = clamp(al, 0.0, t0.z);
			if(t0.w > 0.5 && t1.y > 0.0)
			{
				float h = (t1.x - p.z) / t1.y;
				al *= h * h;
			}
			float fa = floor(al) / 255.0;
			return fa * mix(t1.z, 1.0, fa);
		}

		uniform vec4 omFxMat; // GFX-modern r_om_ssr: reflectivity, roughness of liquids (0 = the default material)
		// GFX-modern r_om_holes: a bullet hole lit as a hole - its depth from the texture (coverage x darkness), the
		// rim facing the light from above lighter, the far rim in shadow (gl3_fx.c: xy the world's up in the
		// texture's axes, z strength)
		uniform vec4 omRelief;

		// GFX-modern r_om_water (gl3_liquid.c): x mode (0 off, 1 water, 2 the full set: r_om_water_quality), y time
		// (s), z highlight strength, w 1 = the traced reflection (r_om_ssr) reflects; eye xyz, w 1 = depth effects
		// (translucent, soft mode 3), 2 = and the scene under it (GL3_Post_WaterCopy, half size)
		uniform vec4 omLiq;
		uniform vec4 omLiqEye;
		uniform sampler2D omSceneCol;
		// x 1 = omLiqReflTex is the planar reflection (r_om_water_quality 3) read at the window position x yz, else the
		// sky panorama (yaw across, elevation 0..90 up); w >= 1 = the ripple tile omLiqTile (slopes rg, height b), above
		// 1 the lift of the vertices (r_om_water_3d)
		uniform vec4 omLiqRefl;
		uniform sampler2D omLiqTile;
		uniform sampler2D omLiqReflTex;
		in float passLiqSky;
		in vec2 passHeatFlow; // B3
		// GFX-modern: the rings of the last splashes: position, age in s (-1 off)
		uniform vec4 omLiqRip[12];

		// the splash rings at world point p: their slope added to g, the foam of their young crests returned
		float omLiqRings(vec3 p, inout vec2 g)
		{
			float foam = 0.0;
			for(int i = 0; i < 12; i++)
			{
				float a = omLiqRip[i].w;
				if(a < 0.0 || abs(omLiqRip[i].z - p.z) > 24.0)
					continue;
				vec2 d = p.xy - omLiqRip[i].xy;
				float r = length(d);
				float front = 6.0 + 70.0 * a;          // the ring runs out at 70 units/s
				if(r > front + 40.0)
					continue;
				float x = r - front;
				float env = exp(-x * x / 260.0) * exp(-a * 1.6) / (1.0 + r * 0.02);
				// a train of three crests behind the front; its slope is radial
				float w = cos(x * 0.45) * env;
				g += (d / max(r, 0.5)) * (-sin(x * 0.45) * 0.9 * env);
				foam += max(w, 0.0) * exp(-a * 3.0);
			}
			return foam;
		}

		// GFX-modern r_om_water: the slow swell (three long waves; rough and calm patches drift over it) - its height
		// lifts the water's vertices (the warped faces are cut into 64-unit pieces), its slope tilts the ripples
		float omLiqGroup(vec2 p, float t)
		{
			return 0.6 + 0.4 * sin(dot(p, vec2(0.0041, 0.0029)) + t * 0.31);
		}

		vec2 omLiqSwellG(vec2 p, float t)
		{
			return omLiqGroup(p, t) * (vec2(0.020, 0.012) * 1.6 * cos(dot(p, vec2(0.020, 0.012)) + t * 1.05)
				+ vec2(-0.013, 0.027) * 1.0 * cos(dot(p, vec2(-0.013, 0.027)) + t * 1.42)
				+ vec2(0.031, -0.024) * 0.6 * cos(dot(p, vec2(0.031, -0.024)) + t * 1.9));
		}

		// a directional wave's slope: direction d, frequency f (rad / unit), speed s (rad / s), height a
		vec2 omLiqWave(vec2 p, vec2 d, float f, float s, float a, float t)
		{
			return d * (f * a * cos(dot(d, p) * f + t * s));
		}

		float omLiqHash(vec2 p)
		{
			p = fract(p * vec2(123.34, 456.21));
			p += dot(p, p + 45.32);
			return fract(p.x * p.y);
		}

		float omLiqNoise(vec2 p)
		{
			vec2 i = floor(p), f = fract(p);
			f = f * f * (3.0 - 2.0 * f);
			return mix(mix(omLiqHash(i), omLiqHash(i + vec2(1.0, 0.0)), f.x),
				mix(omLiqHash(i + vec2(0.0, 1.0)), omLiqHash(i + vec2(1.0, 1.0)), f.x), f.y);
		}

		// the slope of value noise (four hashes): irregular chop, not the rows of summed sines
		vec2 omLiqNoiseG(vec2 p)
		{
			vec2 i = floor(p), f = fract(p);
			vec2 u = f * f * (3.0 - 2.0 * f), du = 6.0 * f * (1.0 - f);
			float a = omLiqHash(i), b = omLiqHash(i + vec2(1.0, 0.0));
			float c = omLiqHash(i + vec2(0.0, 1.0)), d = omLiqHash(i + vec2(1.0, 1.0));
			return du * vec2(b - a + (a - b - c + d) * u.y, c - a + (a - b - c + d) * u.x);
		}

		// the water's normal at world xy p: the swell, three ripple waves, drifting noise chop (mode 2: the ripples
		// over a slowly warped plane, a second finer chop layer)
		vec2 omLiqTileG(vec2 uv)
		{
			return texture(omLiqTile, uv).xy * 2.0 - 1.0;
		}

		vec3 omLiqNormal(vec2 p, float t, float mode)
		{
			if(omLiqRefl.w > 0.5)
			{
				// the ripple tile read three times: other scales (513, 213, 83 units), turned by odd angles,
				// drifting other ways - every direction has the same weight, no row of waves shows; the swell
				// only tilts it a little
				vec2 h = omLiqSwellG(p, t) * 0.3;
				h += omLiqTileG(mat2(0.80, 0.60, -0.60, 0.80) * p * 0.00195 + t * vec2(0.0090, 0.0047)) * 0.45;
				h += omLiqTileG(mat2(-0.28, 0.96, -0.96, -0.28) * p * 0.0047 + t * vec2(-0.0123, 0.0101)) * 0.35;
				if(mode > 1.5)
					h += omLiqTileG(mat2(0.47, -0.88, 0.88, 0.47) * p * 0.0121 + t * vec2(0.0207, -0.0168)) * 0.12;
				return normalize(vec3(-h, 1.0));
			}
			vec2 g = omLiqSwellG(p, t);
			if(mode > 1.5)
				p += 6.0 * vec2(sin(p.y * 0.021 + t * 0.4), cos(p.x * 0.017 - t * 0.33));
			g += omLiqWave(p, vec2(0.866, 0.5), 0.050, 1.10, 1.3, t);
			g += omLiqWave(p, vec2(-0.342, 0.940), 0.083, 1.60, 0.9, t);
			g += omLiqWave(p, vec2(-0.906, -0.423), 0.161, 2.40, 0.5, t);
			g += omLiqNoiseG(p * 0.09 + vec2(t * 0.35, t * 0.12)) * 0.22;
			if(mode > 1.5)
				g += omLiqNoiseG(p * 0.21 - vec2(t * 0.21, -t * 0.47)) * 0.12;
			return normalize(vec3(-g, 1.0));
		}

		// the light focused by the waves: a moving net of bright lines (0 .. ~3)
		float omLiqCaustic(vec2 p, float t)
		{
			vec2 q = p * 0.045;
			float c = 0.0;
			for(int i = 0; i < 3; i++)
			{
				q += vec2(cos(t * 0.7 - q.y * 1.3 + float(i)), sin(t * 0.6 + q.x * 1.1 - float(i))) * 0.55;
				c += abs(sin(q.x + q.y * 0.3) * sin(q.y - q.x * 0.2));
			}
			c = clamp(1.0 - c / 3.0, 0.0, 1.0);
			c *= c;
			return c * c * 3.5;
		}

		float omEyeDist(float z)
		{
			float ndc = (z - omSoftP.z) / (omSoftP.w - omSoftP.z) * 2.0 - 1.0;
			return omSoftP.y / (ndc + omSoftP.x);
		}

		// B3: the texture boils along this card's own motion. The noise field travels with the
		// velocity; the sample stays inside the sprite (clamp), so a clamped or repeating
		// texture does not tile a second copy across the card. t is a few seconds, not the raw clock.
		vec2 omFxBoilUv(vec2 uv, vec2 flow, vec3 wpos, float t)
		{
			float sp = length(flow);
			vec2 nd = (sp > 0.001) ? flow / sp : vec2(0.0, 1.0);
			float phase = fract(wpos.x * 0.013 + wpos.y * 0.017 + wpos.z * 0.011) * 6.28318;
			float adv = t * (0.65 + sp) + phase;
			vec2 p = uv * vec2(3.4, 4.6) + nd * adv;
			vec2 g = omLiqNoiseG(p) * 0.7 + omLiqNoiseG(p * 2.15 + vec2(5.2, 1.7)) * 0.45;
			float roll = omLiqNoise(uv * 5.5 + nd * adv * 1.4 + phase);
			vec2 off = g * 0.28 + nd * (roll - 0.5) * 0.22;
			return clamp(uv + off, vec2(0.02), vec2(0.98));
		}

		// Hot fire cards (mode 2). The stock card stays. A hard edge on each card
		// turns a church fire into little sparks hanging in the air. One tongue
		// is a soft body that rocks: the air moves it, the cards layer it.
		float omFxDens(vec4 s)
		{
			return max(max(s.r, s.g), max(s.b, s.a * 0.65));
		}

		vec4 omFxFirePx(vec4 base, vec4 src, vec2 uv, vec2 flow, vec3 wpos, float tim)
		{
			float sp = length(flow);
			float phase = fract(wpos.x * 0.013 + wpos.y * 0.017 + wpos.z * 0.011);
			float up = clamp(1.0 - uv.y, 0.0, 1.0);
			// the whole tongue rocks. A cut inside the card is what made the clovers.
			float air = tim * 1.35 + phase * 6.28318 + sp * 0.02;
			float sway = sin(air) * (0.02 + 0.09 * up) + sin(air * 0.46 + 1.1) * 0.035 * up;
			float bob = sin(air * 0.72 + phase * 4.0) * 0.03 * up;
			float n1 = omLiqNoise(vec2(phase * 2.2 + 1.0, tim * 0.15));
			vec2 o = vec2(sway + (n1 - 0.5) * 0.035, bob);
			float dens = omFxDens(src);
			dens += omFxDens(texture(tex, clamp(uv + o, vec2(0.02), vec2(0.98))));
			dens += omFxDens(texture(tex, clamp(uv + o + vec2(0.10, 0.04), vec2(0.02), vec2(0.98))));
			dens += omFxDens(texture(tex, clamp(uv + o + vec2(-0.09, 0.03), vec2(0.02), vec2(0.98))));
			dens += omFxDens(texture(tex, clamp(uv + o + vec2(0.02, -0.08), vec2(0.02), vec2(0.98))));
			dens *= 0.2;
			// follow the soft sprite. Only the upper edge thins, and it thins slowly.
			float shape = smoothstep(0.0, 0.85, dens);
			shape *= 1.0 - 0.22 * smoothstep(0.6, 1.0, up);
			shape = clamp(shape, 0.0, 1.0);
			vec3 rgb = mix(vec3(0.70, 0.10, 0.0), vec3(1.0, 0.34, 0.02), smoothstep(0.08, 0.7, shape));
			float hot = (1.0 - smoothstep(0.05, 0.55, up)) * shape;
			rgb = mix(rgb, vec3(1.0, 0.50, 0.05), clamp(hot, 0.0, 0.28));
			float authored = clamp(max(max(base.r, base.g), base.b), 0.0, 1.25);
			rgb *= shape * authored * (0.95 + 0.12 * sin(air));
			return vec4(rgb, base.a);
		}

		// E1: a folded tongue, bounded by the card, with a soft cool tip.
		// Two noise octaves and no texture asset, including on GLES.
		vec2 omFxTongue(vec2 uv, float seed)
		{
			float h = uv.y, x = uv.x * 2.0 - 1.0;
			float roll = omLiqNoise(vec2(x * 1.7 + seed, h * 3.2 - time * 2.4));
			float fine = omLiqNoise(vec2(x * 4.3 - seed, h * 6.8 - time * 3.6));
			float sway = h * (0.18 * sin(seed + h * 6.0 - time * 3.0) + 0.22 * (roll - 0.5));
			float width = 0.38 + 0.20 * sin(h * 4.0) - 0.30 * h * h;
			float r = abs(x - sway) / max(width, 0.10);
			float edge = r + h * (0.65 * (0.5 - roll) + 0.28 * (0.5 - fine));
			float mask = (1.0 - smoothstep(0.28, 1.15, edge)) * smoothstep(0.0, 0.12, h);
			mask *= 1.0 - smoothstep(0.62 + 0.20 * roll, 0.98, h);
			float hot = (1.0 - smoothstep(0.10, 0.82, r)) * (1.0 - smoothstep(0.30, 0.88, h));
			return vec2(mask, hot * (0.80 + 0.20 * fine));
		}

        // Optional standing-fire detail. A world-space field shared by the
        // overlapping cards leaves coherent gaps instead of filling each
        // other's cuts. Long upward-moving cells, no new sprite or geometry.
		float omFxLevelDensity(vec3 p)
		{
			float broad = omLiqNoise(vec2(p.x * 0.20 + p.y * 0.18, p.z * 0.065 - time * 0.85));
			float fine = omLiqNoise(vec2(p.x * -0.31 + p.y * 0.37, p.z * 0.11 - time * 1.20));
			return smoothstep(0.30, 0.61, broad * 0.65 + fine * 0.35);
		}

		// E2: intersect the eye ray with a finite cylinder about the jet axis,
		// then integrate the narrower hot centre and a cooler, translucent shell.
		vec4 omFxJetVolume()
		{
			vec3 a = passColor.xyz;
			vec3 ab = vec3(passTexCoord, passHeatFlow.x) - a;
			float span = length(ab), radius = passHeatFlow.y;
			vec3 axis = ab / max(span, 0.001);
			vec3 eyeToQuad = passFxWorld - omFxEye;
			vec3 ray = normalize(eyeToQuad);
			vec3 ro = omFxEye - a;
			float z0 = dot(ro, axis), dz = dot(ray, axis);
			vec3 p = ro - z0 * axis, d = ray - dz * axis;
			float aa = dot(d, d), bb = dot(p, d), cc = dot(p, p) - radius * radius;
			vec2 range = vec2(0.0, 2048.0);
			if(aa > 0.00001)
			{
				float disc = bb * bb - aa * cc;
				if(disc <= 0.0) return vec4(0.0);
				float root = sqrt(disc);
				range = vec2(max(0.0, (-bb - root) / aa), (-bb + root) / aa);
			}
			else if(cc >= 0.0) return vec4(0.0);

			if(abs(dz) > 0.0001)
			{
				vec2 ends = (vec2(0.0, span) - z0) / dz;
				range = vec2(max(range.x, min(ends.x, ends.y)), min(range.y, max(ends.x, ends.y)));
			}
			else if(z0 < 0.0 || z0 > span) return vec4(0.0);

			if(omSoftV.w > 0.5)
			{
				float scene = omEyeDist(texture(omDepth, gl_FragCoord.xy * omSoftV.xy).r);
				range.y = min(range.y, scene * length(eyeToQuad) / max(omEyeDist(gl_FragCoord.z), 0.001));
			}
			if(range.y <= range.x) return vec4(0.0);

			float slice = (range.y - range.x) / 8.0;
			float clock = time;
			vec3 buoy = vec3(0.0, 0.0, 1.0) - axis * axis.z;
			if(dot(buoy, buoy) < 0.001) buoy = vec3(1.0, 0.0, 0.0) - axis * axis.x;
			buoy = normalize(buoy);
			vec3 side = cross(axis, buoy);
			vec4 sum = vec4(0.0);
			for(int i = 0; i < 8; ++i)
			{
				float at = range.x + (float(i) + 0.5) * slice;
				float u = clamp((z0 + at * dz) / span, 0.0, 1.0);
				vec3 radial = (p + at * d) / radius;
				vec2 crossflow = vec2(dot(radial, side), dot(radial, buoy));
				float wave = sin(18.0 * u - 9.0 * clock);
				float curl = sin(29.0 * u - 13.0 * clock + wave);
				// Advect unequal folds through the volume, not concentric rings on a tube.
				float roll = omLiqNoise(vec2(u * 6.0 - clock * 2.0, crossflow.x * 1.9 + crossflow.y * 1.4 + 3.1));
				float fine = omLiqNoise(vec2(u * 14.0 - clock * 3.8, crossflow.x * 4.8 - crossflow.y * 2.8 + 9.7));
				crossflow -= u * vec2(0.25 * curl, 0.16 + 0.18 * wave);
				crossflow.x += 0.12 * u * sin(9.0 * u - 5.0 * clock + crossflow.y * 4.0);
				float width = (0.32 + 0.20 * sin(3.14159 * u) + 0.24 * (roll - 0.5)) * (1.0 - 0.45 * u * u);
				float r = length(crossflow * vec2(1.0, 1.16)) / width + 0.20 * (fine - 0.5);
				float fade = smoothstep(0.0, 0.06, u) * (1.0 - smoothstep(0.70, 1.0, u));
				float core = 1.0 - smoothstep(0.22, 1.0, r);
				// A cooler fold peels upward from the core, then merges back. Max, not
				// additive density, keeps its brightness and the original cylinder bound.
				vec2 fold = crossflow - vec2(0.18 * wave, 0.32 * sin(3.14159 * u));
				float tongue = 1.0 - smoothstep(0.06, 0.27, length(fold));
				float density = fade * max(core * (0.56 + 0.60 * roll), tongue * 0.65);
				float hot = (1.0 - smoothstep(0.12, 0.81, r)) * (0.85 + 0.15 * fine);
				hot *= 1.0 - 0.40 * smoothstep(0.45, 0.96, u);
				vec3 rgb = mix(vec3(0.45, 0.060, 0.009), vec3(1.0, 0.76, 0.26), hot);
				float w = (1.0 - sum.a) * (1.0 - exp2(-2.2 * density * min(slice / radius, 1.0)));
				sum += vec4(rgb, 1.0) * w;
			}
			return vec4(sum.rgb / max(sum.a, 0.001), sum.a * passColor.a);
		}

		void main()
		{
			vec4 c;
			vec4 fxTex = vec4(0.0); // B3: the card sample, before fog, for the heat mask
			vec3 liqN = vec3(0.0, 0.0, 1.0);
			vec3 liqV = vec3(0.0, 0.0, 1.0);
			vec4 liqT = vec4(1.0); // r_om_water: the texture sample (the water's colour)
			float return_env = 0.0; // r_om_water_glint -1: what the water reflects, nothing else

			float liqFoam = 0.0;
			if(omLiq.x > 0.5)
			{
				liqN = omLiqNormal(passFxWorld.xy, omLiq.y, omLiq.x);
				{
					vec2 rg = vec2(0.0);
					liqFoam = omLiqRings(passFxWorld, rg);
					liqN = normalize(liqN + vec3(-rg, 0.0));
				}
				liqV = normalize(omLiqEye.xyz - passFxWorld);
				if(liqV.z < 0.0) liqN.z = -liqN.z; // seen from below (under water): the side toward the eye
			}
	)
	MULTILINE_STRING(
			if(omFxHeat.x > 15.5 && omFxHeat.x < 16.5)
			{
				c = omFxJetVolume();
			}
			else if(omFxHeat.x > 16.5 && omFxHeat.x < 17.5)
			{
				vec2 q = passTexCoord * 2.0 - 1.0;
				float r = length(q) + 0.10 * sin(q.x * 8.0 - time * 3.0) * sin(q.y * 7.0 + time * 2.0);
				float density = 1.0 - smoothstep(0.12, 0.91, r);
				c = vec4(vec3(0.31 + 0.10 * density), density * passColor.a * 0.55);
			}
			else if(omFxHeat.x > 17.5 && omFxHeat.x < 18.5)
			{
				vec2 tongue = omFxTongue(passTexCoord, passHeatFlow.x);
				vec3 rgb = mix(vec3(0.70, 0.10, 0.008), vec3(1.0, 0.74, 0.18), tongue.y);
				if(passHeatFlow.y > 1.5)
				{
					tongue.x *= omFxLevelDensity(passFxWorld);
					rgb = mix(vec3(0.90, 0.29, 0.035), vec3(1.0, 0.68, 0.19), tongue.y);
				}
				c = vec4(rgb, tongue.x * min(passColor.a * 1.65, 1.0));
			}
			else if(omFxHeat.x > 18.5 && omFxHeat.x < 19.5)
			{
				// Only authored sparkpart from firesmall/firelarge with firevol1.
				// Preserve ember footprints as cards shrink; a large hot card is
				// folded gas, not a luminous disk summed to white by its neighbours.
				vec4 spark = texture(tex, passTexCoord);
				float ember = max(spark.r, max(spark.g, spark.b)) * spark.a;
				vec2 tongue = omFxTongue(passTexCoord, passHeatFlow.x);
				bool detail = passHeatFlow.y > 1.5;
				float body = detail ? passHeatFlow.y - 2.0 : passHeatFlow.y;
				if(detail)
					tongue.x *= omFxLevelDensity(passFxWorld);
				float mask = mix(ember, tongue.x, body);
				float hot = mix(ember * 0.85, tongue.y, body);
				vec3 rgb = mix(vec3(0.78, 0.12, 0.008), vec3(1.0, 0.76, 0.16), hot);
				if(detail)
				{
					// Cut the dominant authored sprite too, not only its small gas
					// contribution. Shared world-space cuts survive card overlap.
					float density = omFxLevelDensity(passFxWorld);
					mask = mix(ember, tongue.x, 0.35) * (0.25 + 0.75 * density);
					mask *= 0.86 + 0.08 * sin(time * 7.0) + 0.06 * sin(time * 11.0);
					// Thicken the existing body, retaining transparent gaps and soft edges.
					mask += 0.45 * mask * (1.0 - mask) * smoothstep(0.10, 0.55, mask);
					hot = clamp(tongue.y * 0.30 + density * 0.70, 0.0, 1.0);
					rgb = mix(vec3(0.92, 0.20, 0.015), vec3(1.0, 0.80, 0.22), hot);
				}
				c = vec4(rgb, mask * passColor.a * mix(0.80, 0.58, body));
			}
			else if(omPF0.w > 1.5)
			{
				c = vec4(passColor.rgb, omPPFogTab(passFxWorld, passTexCoord.y, int(passTexCoord.x + 0.5)));
			}
			else if(omPF0.w > 0.5)
			{
				c = vec4(passColor.rgb, omPPFog(passFxWorld, passColor.a));
			}
			else if(texmode == 3)
			{
				// Patrol sentry: world normal in the unused flow / opacity slots.
				// Neutral exposed steel has a tighter lobe than the olive enamel.
				vec3 n = normalize(vec3(passHeatFlow, passColor.a));
				vec3 v = normalize(omFxEye - passFxWorld);
				vec3 l = normalize(vec3(0.48, -0.36, 0.8));
				vec3 albedo = texture(tex, passTexCoord, -0.45).rgb;
				float steel = 1.0 - smoothstep(0.025, 0.12, abs(albedo.g - albedo.b));
				float key = max(0.0, dot(n, l));
				float rim = pow(1.0 - clamp(dot(n,v), 0.0, 1.0), 3.0);
				float shine = pow(max(0.0,dot(n,normalize(v+l))), mix(18.0, 58.0, steel));
				vec3 sky = vec3(0.65,0.81,1.0) * smoothstep(-0.2,0.7,reflect(-v,n).z);
				vec3 diffuse = albedo * (0.52 + 0.23*n.z + 0.91*key);
				vec3 gloss = sky * (0.04 + 0.12*steel + 0.34*rim) + vec3(1.0,0.92,0.78)*shine*(0.26+0.54*steel);
				c = vec4(passColor.rgb * (diffuse + gloss), 1.0);
			}
			else if(texmode == 2)
			{
				c = passColor;
			}
			else
			{
				// r_om_water: the texture moves with the ripples per pixel (the warp only moves the vertices).
				// B3: a flame or a smoke card boils along its own motion. Mode 0 is the original sample.
				// Mode 2 shades the hot card. The big boil is smoke only.
				vec2 fxUv = passTexCoord;
				if(omFxHeat.x > 0.5 && omFxHeat.x < 1.5)
					fxUv = omFxBoilUv(passTexCoord, passHeatFlow, passFxWorld, mod(time, 48.0));
				vec4 t = texture(tex, fxUv + liqN.xy * 0.03);
				fxTex = t;
				liqT = t;
				c = (texmode == 1) ? t : t * passColor;
				if(omFxHeat.x > 1.5 && omFxHeat.x < 2.5)
					c = omFxFirePx(c, t, passTexCoord, passHeatFlow, passFxWorld, mod(time, 48.0));
				else if(omFxHeat.x > 3.5 && omFxHeat.x < 4.5)
				{
					float lum = max(t.r, max(t.g, t.b));
					float shape = smoothstep(0.04, 0.30, lum);
					vec3 rgb = mix(vec3(0.35, 0.03, 0.0), vec3(0.72, 0.16, 0.0), smoothstep(0.22, 0.80, lum));
					c = vec4(rgb * shape, shape * 0.85);
				}
				else if(omFxHeat.x > 4.5 && omFxHeat.x < 5.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float r = clamp(length(q) * 2.0, 0.0, 1.0);
					float edge = 1.0 - smoothstep(0.15, 0.85, r);
					float lum = max(t.r, max(t.g, t.b));
					float shape = smoothstep(0.20, 0.55, lum) * edge;
					vec3 rgb = mix(vec3(0.12, 0.02, 0.0), vec3(1.0, 0.50, 0.04), smoothstep(0.40, 0.80, lum));
					c = vec4(rgb * shape * passColor.a, shape * passColor.a);
				}
				else if(omFxHeat.x > 5.5 && omFxHeat.x < 6.5)
				{
					float lum = max(t.r, max(t.g, t.b));
					vec2 q = passTexCoord - vec2(0.5);
					float rad = clamp(length(q) * 2.0, 0.0, 1.0);
					float wobble = 0.10 * sin(q.x * 14.0) * sin(q.y * 11.0);
					float disk = 1.0 - smoothstep(0.02, 0.62, rad + wobble);
					float shape = disk;
					c = vec4(vec3(0.22), shape * 0.55);
				}
				else if(omFxHeat.x > 8.5 && omFxHeat.x < 9.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float r = length(q) * 2.0;
					float tip = clamp(q.y * 1.6 + 0.35, 0.0, 1.0);
					float flick = sin(q.x * 17.0) * sin(q.y * 13.0);
					float edge = (0.55 + tip * 0.50 + flick * 0.07) - r;
					float mask = smoothstep(0.0, 0.20, edge);
					float hot = smoothstep(0.50, 0.02, r) * mask;
					vec3 rgb = mix(vec3(0.16, 0.02, 0.0), vec3(1.0, 0.90, 0.30), hot);
					float shade = mix(1.0, clamp(0.28 + q.x * 1.7, 0.15, 1.0), clamp(r, 0.0, 1.0));
					c = vec4(rgb * shade * mask, mask);
				}
				else if(omFxHeat.x > 10.5 && omFxHeat.x < 11.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float r = length(q) * 2.0;
					float tip = clamp(q.y * 1.6 + 0.35, 0.0, 1.0);
					float flick = sin(q.x * 17.0) * sin(q.y * 13.0);
					float edge = (0.55 + tip * 0.50 + flick * 0.07) - r;
					float mask = smoothstep(0.0, 0.20, edge);
					float a = mask * passColor.a;
					c = vec4(vec3(0.55, 0.08, 0.0) * a, a);
				}
				else if(omFxHeat.x > 11.5 && omFxHeat.x < 12.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float along = clamp(passTexCoord.y, 0.0, 1.0);
					float rad = abs(q.x + 0.05 * sin(omFxHeat.y * 6.0 + along * 8.0)) * 2.0;
					float tip = smoothstep(0.0, 0.18, along) * smoothstep(1.0, 0.62, along);
					float flick = 0.12 * sin(along * 18.0 + omFxHeat.y * 8.0);
					float mask = tip * smoothstep(1.45, 0.20, rad + flick);
					float hot = smoothstep(0.95, 0.0, rad) * (0.78 + 0.22 * sin(omFxHeat.y * 7.0));
					vec3 rgb = mix(vec3(0.42, 0.06, 0.0), vec3(1.0, 0.62, 0.10), hot);
					c = vec4(rgb * mask, mask * passColor.a);
				}
				else if(omFxHeat.x > 13.5 && omFxHeat.x < 14.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float t = omFxHeat.y;
					float rad = length(q) * 2.0;
					float wob = 0.06 * sin(t * 8.0 + q.y * 12.0);
					float disk = 1.0 - smoothstep(0.05, 0.95, rad + wob);
					float core = length(q - vec2(0.10 * sin(t * 4.0), 0.0)) * 2.0;
					float hot = 1.0 - smoothstep(0.0, 0.50, core);
					vec3 rgb = mix(vec3(0.55, 0.08, 0.0), vec3(1.0, 0.78, 0.20), hot);
					c = vec4(rgb * disk, disk * passColor.a);
				}
				else if(omFxHeat.x > 14.5 && omFxHeat.x < 15.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float t = omFxHeat.y;
					float rad = length(q) * 2.0;
					float flick = 0.05 * sin(t * 11.0);
					float disk = 1.0 - smoothstep(0.06, 0.68 + flick, rad);
					float core = length(q - vec2(0.0, 0.08 * sin(t * 5.0))) * 2.0;
					float hot = 1.0 - smoothstep(0.0, 0.34, core);
					vec3 rgb = mix(vec3(0.55, 0.08, 0.0), vec3(1.0, 0.75, 0.16), hot);
					c = vec4(rgb * disk, disk * passColor.a);
				}
				else if(omFxHeat.x > 12.5 && omFxHeat.x < 13.5)
				{
					float lum = max(t.r, max(t.g, t.b));
					vec2 q = passTexCoord - vec2(0.5);
					float rad = clamp(length(q) * 2.0, 0.0, 1.0);
					float wobble = 0.16 * sin(q.x * 14.0 + omFxHeat.y * 4.0) * sin(q.y * 11.0 + omFxHeat.y * 3.0);
					float disk = 1.0 - smoothstep(0.02, 0.62, rad + wobble);
					float shape = disk;
					c = vec4(vec3(0.28), shape * 0.72);
				}
				else if(omFxHeat.x > 9.5 && omFxHeat.x < 10.5)
				{
					vec2 q = passTexCoord - vec2(0.5);
					float r = length(q) * 2.0;
					float tip = clamp(q.y * 1.6 + 0.35, 0.0, 1.0);
					float flick = sin(q.x * 17.0) * sin(q.y * 13.0);
					float edge = (0.55 + tip * 0.50 + flick * 0.07) - r;
					float mask = smoothstep(0.0, 0.25, edge);
					c = vec4(0.10, 0.015, 0.0, mask * 0.9);
				}
				else if(omFxHeat.x > 7.5 && omFxHeat.x < 8.5)
				{
					float lum = max(t.r, max(t.g, t.b));
					float shape = smoothstep(0.06, 0.28, lum);
					c = vec4(vec3(0.20, 0.03, 0.0) * shape, shape * 0.72);
				}
				// A round spark still changes inside the card: the sample wobbles in brightness
				// along the same flow, so two nearby times are not a uniform fade.
				else if(omFxHeat.x > 0.5 && omFxHeat.x < 1.5)
				{
					float sp = length(passHeatFlow);
					vec2 nd = (sp > 0.001) ? passHeatFlow / sp : vec2(0.0, 1.0);
					float phase = fract(passFxWorld.x * 0.013 + passFxWorld.y * 0.017 + passFxWorld.z * 0.011);
					float adv = mod(time, 48.0) * (0.65 + sp) + phase * 6.28318;
					float flick = omLiqNoise(passTexCoord * vec2(2.6, 3.4) + nd * adv * 1.15);
					c.rgb *= 0.82 + 0.36 * flick;
					c.a *= 0.86 + 0.28 * flick;
				}
				if(omRelief.z > 0.0)
				{
					vec2 ts = 1.0 / vec2(textureSize(tex, 0));
					vec4 tx = texture(tex, passTexCoord + vec2(ts.x, 0.0)), ty = texture(tex, passTexCoord + vec2(0.0, ts.y));
					// depth: covered and dark is deep
					float h0 = t.a * (1.0 - 0.6 * dot(t.rgb, vec3(0.3, 0.5, 0.2)));
					float hx = tx.a * (1.0 - 0.6 * dot(tx.rgb, vec3(0.3, 0.5, 0.2)));
					float hy = ty.a * (1.0 - 0.6 * dot(ty.rgb, vec3(0.3, 0.5, 0.2)));
					// light from above into a hole on a wall: where the depth grows toward the light (the lower rim) the
					// inner wall faces up and is lit, the upper inner wall faces down and is in shadow
					float e = dot(vec2(hx - h0, hy - h0), omRelief.xy) * omRelief.z;
					// a dark hole hardly changes when multiplied: the lit lip also catches the light of the spot
					// (the vertex colour of a lit mark), the shadowed one sinks
					c.rgb = c.rgb * clamp(1.0 + e * 5.0, 0.25, 2.0) + passColor.rgb * max(e, 0.0) * 1.2;
				}
			}

			if(alphatest != 0 && c.a <= 0.05)
				discard;

			if(omLiq.x > 0.5)
			{
				vec3 lit = passColor.rgb; // the light at the water (vertex samples)
				float ndv = max(dot(liqN, liqV), 0.0);
				float fm = 1.0 - ndv;
				float fres = 0.02 + 0.98 * (fm * fm) * (fm * fm) * fm;
				// the light: above the view and a little ahead (the map's sun is not used - most water is under a
				// roof the sun does not reach); its strength is the light the water really gets (the vertex samples)
				vec3 L = normalize(vec3(-liqV.xy, liqV.z + 0.6));
				float spec = pow(max(dot(reflect(-liqV, liqN), L), 0.0), 220.0);

				float luma = dot(lit, vec3(0.3, 0.5, 0.2));
				vec3 tex0 = c.rgb; // the water's colour (texture x light)

				// the ripples and the swell catch the light: slopes facing the viewer brighter, the others darker
				vec2 toEye = liqV.xy / max(length(liqV.xy), 0.001);
				float slopeLit = max(1.0 + dot(liqN.xy, toEye) * 1.0, 0.35);
				c.rgb *= slopeLit;

				// mode 2: the light under the surface dances (caustics through the texture)
				if(omLiq.x > 1.5)
					c.rgb *= 1.0 + 0.3 * omLiqCaustic(passFxWorld.xy + liqN.xy * 30.0, omLiq.y) * (0.3 + 0.5 * luma);

				// what the surface reflects: the planar reflection moved by the ripples, or (the env_cubemap of the
				// Source engine's water) under open sky the map's sky blurred, under a roof the room blurred - the
				// light around the water with soft blotches of brighter and darker walls
				vec3 R = reflect(-liqV, liqN);
				vec3 env;
				if(omLiqRefl.x > 0.5)
				{
					env = texture(omLiqReflTex, gl_FragCoord.xy * omLiqRefl.yz + liqN.xy * 0.06).rgb;
				}
				else
				{
					vec3 Rs = vec3(R.xy, max(R.z, 0.02));
					vec2 suv = vec2(atan(Rs.y, Rs.x) * 0.15915494 + 0.5, asin(min(Rs.z, 1.0)) * 0.63661977);
					vec3 sky = texture(omLiqReflTex, suv).rgb;
					float blot = (omLiqRefl.w > 0.5) ? texture(omLiqTile, R.xy * 0.35 + passFxWorld.xy * 0.0007).b : 0.5;
					vec3 room = lit * (0.55 + 0.45 * blot) * mix(1.0, 0.65, clamp(R.z, 0.0, 1.0));
					env = mix(room, sky, clamp(passLiqSky, 0.0, 1.0));
				}
				// tinted a little by the water's own colour; weaker where the traced reflection (r_om_ssr) adds its own
				vec3 envT = env * mix(vec3(1.0), normalize(liqT.rgb + 0.05) * 1.6, 0.25);
				float rf = clamp(0.2 + 0.8 * fres, 0.0, 1.0) * ((omLiq.w > 0.5) ? 0.6 : 0.85);
				if(liqV.z < 0.0) rf *= 0.3;
				vec3 body = c.rgb;
				c.rgb = mix(body * 0.8, envT, rf);

				c.rgb += spec * max(omLiq.z, 0.0) * lit * 0.6;
				if(omLiq.z < -0.5) { c = vec4(env, 1.0); return_env = 1.0; }

				if(return_env < 0.5 && omLiqEye.w > 1.5 && liqV.z > 0.0)
				{
					// translucent water over the scene under it (mode 2): the scene refracted by the ripples (less
					// near the shore so the edge does not tear; only from what lies behind the surface), the light
					// focused on the bottom, the water's colour taking over with the path through it, foam where it
					// meets walls and objects; the surface itself opaque but for a soft edge
					vec2 uv = gl_FragCoord.xy * omSoftV.xy;
					float surfD = omEyeDist(gl_FragCoord.z);
					float scene = omEyeDist(texture(omDepth, uv).r);
					float thick = max(scene - surfD, 0.0);
					vec2 ruv = uv + liqN.xy * 0.08 * clamp(thick / 30.0, 0.0, 1.0) / max(surfD * 0.003, 1.0);
					float rD = omEyeDist(texture(omDepth, ruv).r);
					if(rD < surfD)
					{
						ruv = uv;
						rD = scene;
					}
					vec3 behind = texture(omSceneCol, ruv).rgb;
					vec3 floorP = omLiqEye.xyz + (passFxWorld - omLiqEye.xyz) * (rD / max(surfD, 1.0));
					float under = clamp((passFxWorld.z - floorP.z) / 24.0, 0.0, 1.0);
					behind *= 1.0 + omLiqCaustic(floorP.xy + liqN.xy * 20.0, omLiq.y) * under * (0.25 + 0.6 * luma);
					vec3 tint = normalize(liqT.rgb + 0.02) * 0.9;
					vec3 trans = exp(-max(rD - surfD, 0.0) * (1.0 - tint) * 0.012);
					vec3 refr = mix(tex0 * 0.6, behind * mix(vec3(1.0), tint * 1.3, 0.35), trans);
					// the ripples lighten and darken what is seen through them too, the water keeps a colour of its own
					// (its texture, a third) - clear shallow water must not vanish; the reflection over all
					refr *= mix(1.0, slopeLit, 0.7);
					refr = mix(refr, body, 0.3);
					c.rgb = mix(refr, envT, rf) + spec * max(omLiq.z, 0.0) * lit * 0.6;
					float shore = 1.0 - clamp(thick / (10.0 + 6.0 * sin(omLiq.y * 1.3 + passFxWorld.x * 0.05 +
						passFxWorld.y * 0.04)), 0.0, 1.0);
					float fn = omLiqNoise(passFxWorld.xy * 0.12 + liqN.xy * 3.0 + omLiq.y * 0.3) * 0.6 +
						omLiqNoise(passFxWorld.xy * 0.35 - omLiq.y * 0.5) * 0.4;
					c.rgb = mix(c.rgb, lit * 1.1, smoothstep(0.35, 0.75, fn * shore * 1.6) * 0.8);
					c.a = clamp(thick / 3.0, 0.0, 1.0);
				}
				else if(omLiqEye.w > 0.5 && liqV.z > 0.0)
				{
					// translucent water over the scene depth (seen from above: from below it is the air): soft where it meets the ground and walls, more opaque
					// and darker where it is deep
					float scene = omEyeDist(texture(omDepth, gl_FragCoord.xy * omSoftV.xy).r);
					float thick = max(scene - omEyeDist(gl_FragCoord.z), 0.0);
					float deep = clamp(thick / 320.0, 0.0, 1.0);
					c.a = mix(c.a, max(c.a, 0.9), deep);
					c.rgb *= mix(1.0, 0.8, deep);
					c.a *= clamp(thick / 14.0, 0.0, 1.0);
				}

				// the splash rings' young crests: a little white water
				c.rgb = mix(c.rgb, lit * 1.3 + vec3(0.1), clamp(liqFoam * 0.9, 0.0, 0.75));

				// with distance the surface darkens toward the deep water (not much: the Source engine's water fog
				// over the surface)
				if(liqV.z > 0.0)
					c.rgb *= mix(1.0, 0.62, smoothstep(250.0, 2200.0, length(omLiqEye.xyz - passFxWorld)));

				if(omLiqEye.w < 1.5 || liqV.z <= 0.0)
					c.a = mix(c.a, 1.0, fres * 0.6); // less see-through at grazing angles
			}

			if(fogmode == 1)
			{
				float f = clamp((fogend - passFogDist) / max(fogend - fogstart, 0.0001), 0.0, 1.0);
				c.rgb = mix(fogcolor.rgb, c.rgb, f);
			}
			else if(fogmode >= 2)
			{
				// E19 r_om_fogpix: the regions' fog at this fragment; 3: an additive effect only fades
				vec4 F = omRegionFog(passFxWorld);
				c.rgb = (fogmode == 3) ? c.rgb * (1.0 - F.a) : c.rgb * (1.0 - F.a) + F.rgb;
			}

			if(omSoftV.w > 0.5 && omSoftV.w < 2.5 && (omFxHeat.x < 15.5 || omFxHeat.x > 16.5))
			{
				float scene = omEyeDist(texture(omDepth, gl_FragCoord.xy * omSoftV.xy).r);
				float fade = clamp((scene - omEyeDist(gl_FragCoord.z)) / omSoftV.z, 0.0, 1.0);
				if(omSoftV.w < 1.5) c.a *= fade;
				else c.rgb *= fade;
			}

			// B3: the air above a hot card refracts the colour already drawn. The column fades at its
			// sides and at its top, and the offset is dropped where it would sample geometry nearer
			// than this fragment, so the haze does not smear through a wall or sit as a hard card.
			if(omFxHeat.x > 2.5 && omFxHeat.x < 3.5 && omFxHeat.z > 0.0)
			{
				vec2 inv = omFxHeat.zw;
				vec2 suv = gl_FragCoord.xy * inv;
				float surfD = omEyeDist(gl_FragCoord.z);
				float ht = mod(time, 48.0);
				float plumeH = max(passHeatFlow.y, 1.0);
				float above = (passFxWorld.z - passHeatFlow.x) / plumeH;
				float rise = smoothstep(0.08, 0.42, above) * (1.0 - smoothstep(0.72, 1.02, above));
				float side = 1.0 - smoothstep(0.45, 1.0, abs(passTexCoord.x - 0.5) * 2.0);
				float shim = omLiqNoise(passFxWorld.xy * 0.038 + vec2(0.0, ht * 1.35));
				float mask = rise * side * (0.55 + 0.45 * shim) * 0.34 * clamp(passColor.a, 0.0, 1.0);
				if(omSoftV.w > 0.5 && omSoftV.w < 2.5)
				{
					float sceneD = omEyeDist(texture(omDepth, suv).r);
					mask *= clamp((sceneD - surfD) / max(omSoftV.z, 1.0), 0.0, 1.0);
				}
				if(mask >= 0.03)
				{
					vec2 wob = omLiqNoiseG(passFxWorld.xy * 0.032 + vec2(ht * 0.62, ht * 0.21));
					vec3 shift = vec3(wob.x * 9.0, wob.y * 9.0, 2.0 + 2.0 * shim);
					vec4 c0 = transProjView * vec4(passFxWorld, 1.0);
					vec4 c1 = transProjView * vec4(passFxWorld + shift, 1.0);
					vec2 off = clamp((c1.xy / max(c1.w, 0.0001) - c0.xy / max(c0.w, 0.0001)) * 0.5,
						vec2(-0.012), vec2(0.012));
					if(omEyeDist(texture(omDepth, suv + off).r) < surfD + 1.0)
						off = vec2(0.0);
					c = vec4(texture(omSceneCol, suv + off).rgb, clamp(mask, 0.0, 0.38));
				}
				else
					discard;
			}

			// intensity is always 1 here; referenced so the uniCommon block stays active
			outColor = vec4(c.rgb * intensity, c.a);

			// B2 r_om_fxradiance: a captured light leaves the scene black and sums in the linear target.
			// A darkening or multiplying quad copies its colour, so the same blend hits the stored light.
			// The bloom, lens and lamp glints still read the display colour. The linear value is only the light target:
			// writing it into the emissive target dropped those streaks under their threshold (0.2.5, owner 2026-12-04).
			if(omFxLight.z > 0.5)
			{
				vec3 omLin = pow(max(outColor.rgb, vec3(0.0)), vec3(max(omFxLight.y, 0.001)));
				outFxLight = vec4(omLin, 1.0);
				if(omEmis.w > 1.5) outEmissive = vec4(omEmis.xyz, outColor.a);
				else if(omEmis.w > 0.5) outEmissive = vec4(outColor.rgb * omEmis.x, outColor.a);
				else outEmissive = vec4(0.0, 0.0, 0.0, outColor.a);
				outColor.rgb = vec3(0.0);
			}
			else
			{
				if(omEmis.w > 1.5) outEmissive = vec4(omEmis.xyz, outColor.a);
				else if(omEmis.w > 0.5) outEmissive = vec4(outColor.rgb * omEmis.x, outColor.a);
				if(omFxLight.w > 0.5) outFxLight = vec4(outColor.rgb, outColor.a);
			}
			// r_om_water: wetness 1 marks the rippled water for the traced reflection (it rebuilds the same normal)
			if(omFxMat.x > 0.0) outMaterial = vec4(omFxMat.x, omFxMat.x * omFxMat.y, (omLiq.x > 0.5) ? 1.0 : 0.0, outColor.a);
		}
);

#undef MULTILINE_STRING

enum {
	GL3_BINDINGPOINT_UNICOMMON,
	GL3_BINDINGPOINT_UNI2D,
	GL3_BINDINGPOINT_UNI3D,
	GL3_BINDINGPOINT_UNILIGHTS
};

static qboolean
initShader2D(gl3ShaderInfo_t* shaderInfo, const char* vertSrc, const char* fragSrc,
	qboolean uniCommonRequired)
{
	GLuint shaders2D[2] = {0};
	GLuint prog = 0;

	if(shaderInfo->shaderProgram != 0)
	{
		Com_Printf("WARNING: calling %s for gl3ShaderInfo_t that already has a shaderProgram!\n",
			__func__);
		glDeleteProgram(shaderInfo->shaderProgram);
	}

	//shaderInfo->uniColor = shaderInfo->uniProjMatrix = shaderInfo->uniModelViewMatrix = -1;
	shaderInfo->shaderProgram = 0;
	shaderInfo->uniLmScalesOrTime = -1;
	shaderInfo->uniVblend = -1;

	shaders2D[0] = CompileShader(GL_VERTEX_SHADER, vertSrc, NULL);
	if(shaders2D[0] == 0)  return false;

	shaders2D[1] = CompileShader(GL_FRAGMENT_SHADER, fragSrc, NULL);
	if(shaders2D[1] == 0)
	{
		glDeleteShader(shaders2D[0]);
		return false;
	}

	prog = CreateShaderProgram(2, shaders2D);

	// I think the shaders aren't needed anymore once they're linked into the program
	glDeleteShader(shaders2D[0]);
	glDeleteShader(shaders2D[1]);

	if(prog == 0)
	{
		return false;
	}

	shaderInfo->shaderProgram = prog;
	GL3_UseProgram(prog);

	// Bind the buffer object to the uniform blocks
	GLuint blockIndex = GL_INVALID_INDEX;
	if (uniCommonRequired)
	{
		blockIndex = glGetUniformBlockIndex(prog, "uniCommon");
	}

	if (blockIndex != GL_INVALID_INDEX)
	{
		GLint blockSize;
		glGetActiveUniformBlockiv(prog, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
		if(blockSize != sizeof(gl3state.uniCommonData))
		{
			Com_Printf("WARNING: OpenGL driver disagrees with us about UBO size of 'uniCommon': %i vs %i\n",
					blockSize, (int)sizeof(gl3state.uniCommonData));

			goto err_cleanup;
		}

		glUniformBlockBinding(prog, blockIndex, GL3_BINDINGPOINT_UNICOMMON);
	}
	else if (uniCommonRequired)
	{
		Com_Printf("WARNING: Couldn't find uniform block index 'uniCommon'\n");
		// TODO: clean up?
		return false;
	}
	blockIndex = glGetUniformBlockIndex(prog, "uni2D");
	if(blockIndex != GL_INVALID_INDEX)
	{
		GLint blockSize;
		glGetActiveUniformBlockiv(prog, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
		if(blockSize != sizeof(gl3state.uni2DData))
		{
			Com_Printf("WARNING: OpenGL driver disagrees with us about UBO size of 'uni2D'\n");
			goto err_cleanup;
		}

		glUniformBlockBinding(prog, blockIndex, GL3_BINDINGPOINT_UNI2D);
	}
	else
	{
		Com_Printf("WARNING: Couldn't find uniform block index 'uni2D'\n");
		goto err_cleanup;
	}

	shaderInfo->uniLmScalesOrTime = glGetUniformLocation(prog, "time");
	if(shaderInfo->uniLmScalesOrTime != -1)
	{
		glUniform1f(shaderInfo->uniLmScalesOrTime, 0.0f);
	}

	shaderInfo->uniVblend = glGetUniformLocation(prog, "v_blend");
	if(shaderInfo->uniVblend != -1)
	{
		glUniform4f(shaderInfo->uniVblend, 0, 0, 0, 0);
	}

	return true;

err_cleanup:

	glDeleteProgram(prog);

	return false;
}

static qboolean
initShader3D(gl3ShaderInfo_t* shaderInfo, const char* vertSrc, const char* fragSrc)
{
	GLuint shaders3D[2] = {0};
	GLuint prog = 0;
	int i=0;

	if(shaderInfo->shaderProgram != 0)
	{
		Com_Printf("WARNING: calling initShader3D for gl3ShaderInfo_t that already has a shaderProgram!\n");
		glDeleteProgram(shaderInfo->shaderProgram);
	}

	shaderInfo->shaderProgram = 0;
	shaderInfo->uniLmScalesOrTime = -1;
	shaderInfo->uniVblend = -1;

	shaders3D[0] = CompileShader(GL_VERTEX_SHADER, vertexCommon3D, vertSrc);
	if(shaders3D[0] == 0)  return false;

	shaders3D[1] = CompileShader(GL_FRAGMENT_SHADER, fragmentCommon3D, fragSrc);
	if(shaders3D[1] == 0)
	{
		glDeleteShader(shaders3D[0]);
		return false;
	}

	prog = CreateShaderProgram(2, shaders3D);

	if(prog == 0)
	{
		goto err_cleanup;
	}

	GL3_UseProgram(prog);

	// Bind the buffer object to the uniform blocks
	GLuint blockIndex = glGetUniformBlockIndex(prog, "uniCommon");
	if(blockIndex != GL_INVALID_INDEX)
	{
		GLint blockSize;
		glGetActiveUniformBlockiv(prog, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
		if(blockSize != sizeof(gl3state.uniCommonData))
		{
			Com_Printf("WARNING: OpenGL driver disagrees with us about UBO size of 'uniCommon'\n");

			goto err_cleanup;
		}

		glUniformBlockBinding(prog, blockIndex, GL3_BINDINGPOINT_UNICOMMON);
	}
	else
	{
		Com_Printf("WARNING: Couldn't find uniform block index 'uniCommon'\n");

		goto err_cleanup;
	}
	blockIndex = glGetUniformBlockIndex(prog, "uni3D");
	if(blockIndex != GL_INVALID_INDEX)
	{
		GLint blockSize;
		glGetActiveUniformBlockiv(prog, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
		if(blockSize != sizeof(gl3state.uni3DData))
		{
			Com_Printf("WARNING: OpenGL driver disagrees with us about UBO size of 'uni3D'\n");
			Com_Printf("         driver says %d, we expect %d\n", blockSize, (int)sizeof(gl3state.uni3DData));

			goto err_cleanup;
		}

		glUniformBlockBinding(prog, blockIndex, GL3_BINDINGPOINT_UNI3D);
	}
	else
	{
		Com_Printf("WARNING: Couldn't find uniform block index 'uni3D'\n");

		goto err_cleanup;
	}
	blockIndex = glGetUniformBlockIndex(prog, "uniLights");
	if(blockIndex != GL_INVALID_INDEX)
	{
		GLint blockSize;
		glGetActiveUniformBlockiv(prog, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
		if(blockSize != sizeof(gl3state.uniLightsData))
		{
			Com_Printf("WARNING: OpenGL driver disagrees with us about UBO size of 'uniLights'\n");
			Com_Printf("         OpenGL says %d, we say %d\n", blockSize, (int)sizeof(gl3state.uniLightsData));

			goto err_cleanup;
		}

		glUniformBlockBinding(prog, blockIndex, GL3_BINDINGPOINT_UNILIGHTS);
	}
	// else: as uniLights is only used in the LM shaders, it's ok if it's missing

	// make sure texture is GL_TEXTURE0
	GLint texLoc = glGetUniformLocation(prog, "tex");
	if(texLoc != -1)
	{
		glUniform1i(texLoc, 0);
	}

	// ..  and the 4 lightmap texture use GL_TEXTURE1..4
	char lmName[10] = "lightmapX";
	for(i=0; i<4; ++i)
	{
		lmName[8] = '0'+i;
		GLint lmLoc = glGetUniformLocation(prog, lmName);
		if(lmLoc != -1)
		{
			glUniform1i(lmLoc, i+1); // lightmap0 belongs to GL_TEXTURE1, lightmap1 to GL_TEXTURE2 etc
		}
	}

	/* E19: the fog regions' table (gl3_fog.c PixFrame) */
	GLint rfLoc = glGetUniformLocation(prog, "omRFTab");
	if(rfLoc != -1)
	{
		glUniform1i(rfLoc, 17);
	}

	/* OpenMerc: lightmap colour table on GL_TEXTURE5 (GL3_SoF_BindLightTable) */
	GLint ctLoc = glGetUniformLocation(prog, "omColorTable");
	if(ctLoc != -1)
	{
		glUniform1i(ctLoc, 5);
	}

	GLint dxLoc = glGetUniformLocation(prog, "omDeluxe"); /* r_om_deluxe: the light directions (gl3_lightmap.c) */
	if(dxLoc != -1)
	{
		glUniform1i(dxLoc, 10);
	}

	GLint mmLoc = glGetUniformLocation(prog, "omMatMap"); /* r_om_ssr: material map of the texture (gl3_material.c) */
	if(mmLoc != -1)
	{
		glUniform1i(mmLoc, 14);
	}

	/* OpenMerc (I4c): dynamic light layer of the lightmap page on GL_TEXTURE6 (gl3_dynlight.c) */
	GLint dlLoc = glGetUniformLocation(prog, "omDynLight");
	if(dlLoc != -1)
	{
		glUniform1i(dlLoc, 6);
	}
	GLint dtLoc = glGetUniformLocation(prog, "omDetail");
	if(dtLoc != -1)
	{
		glUniform1i(dtLoc, 6);
	}
	GLint microLoc = glGetUniformLocation(prog, "omMicroMap");
	if(microLoc != -1)
		glUniform1i(microLoc, OM_MICRO_UNIT);

	/* GFX-modern: sun shadow maps (uniform block uniOMcsm, GL_TEXTURE8) */
	GL3_CSM_BindProgram(prog);
	GL3_DynLamps_BindProgram(prog); /* r_om_dynlamps */

	GLint lmScalesLoc = glGetUniformLocation(prog, "lmScales");
	shaderInfo->uniLmScalesOrTime = lmScalesLoc;
	if(lmScalesLoc != -1)
	{
		shaderInfo->lmScales[0] = HMM_Vec4(1.0f, 1.0f, 1.0f, 1.0f);

		for(i=1; i<4; ++i)  shaderInfo->lmScales[i] = HMM_Vec4(0.0f, 0.0f, 0.0f, 0.0f);

		glUniform4fv(lmScalesLoc, 4, shaderInfo->lmScales[0].Elements);
	}

	shaderInfo->shaderProgram = prog;

	// I think the shaders aren't needed anymore once they're linked into the program
	glDeleteShader(shaders3D[0]);
	glDeleteShader(shaders3D[1]);

	return true;

err_cleanup:

	glDeleteShader(shaders3D[0]);
	glDeleteShader(shaders3D[1]);

	if(prog != 0)  glDeleteProgram(prog);

	return false;
}

static void initUBOs(void)
{
	/* OpenMerc: SoF applies gamma, brightness and contrast to the images when
	   they are loaded (SPEC-413 В§9), not in the shaders */
	gl3state.uniCommonData.gamma = 1.0f;
	gl3state.uniCommonData.intensity = 1.0f;
	gl3state.uniCommonData.intensity2D = 1.0f;
	gl3state.uniCommonData.color = HMM_Vec4(1, 1, 1, 1);

	glGenBuffers(1, &gl3state.uniCommonUBO);
	glBindBuffer(GL_UNIFORM_BUFFER, gl3state.uniCommonUBO);
	glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNICOMMON, gl3state.uniCommonUBO);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(gl3state.uniCommonData), &gl3state.uniCommonData, GL_DYNAMIC_DRAW);

	// the matrix will be set to something more useful later, before being used
	gl3state.uni2DData.transMat4 = HMM_Mat4();

	glGenBuffers(1, &gl3state.uni2DUBO);
	glBindBuffer(GL_UNIFORM_BUFFER, gl3state.uni2DUBO);
	glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI2D, gl3state.uni2DUBO);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(gl3state.uni2DData), &gl3state.uni2DData, GL_DYNAMIC_DRAW);

	// the matrices will be set to something more useful later, before being used
	gl3state.uni3DData.transProjViewMat4 = HMM_Mat4();
	gl3state.uni3DData.transModelMat4 = gl3_identityMat4;
	gl3state.uni3DData.scroll = 0.0f;
	gl3state.uni3DData.time = 0.0f;
	gl3state.uni3DData.alpha = 1.0f;
	// gl3_overbrightbits 0 means "no scaling" which is equivalent to multiplying with 1
	gl3state.uni3DData.overbrightbits = 1.0f; /* OpenMerc: SPEC-410, no overbright factor */
	gl3state.uni3DData.particleFadeFactor = gl3_particle_fade_factor->value;
	gl3state.uni3DData.lightScaleForTurb = 1.0f;

	glGenBuffers(1, &gl3state.uni3DUBO);
	glBindBuffer(GL_UNIFORM_BUFFER, gl3state.uni3DUBO);
	glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI3D, gl3state.uni3DUBO);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(gl3state.uni3DData), &gl3state.uni3DData, GL_DYNAMIC_DRAW);

	glGenBuffers(1, &gl3state.uniLightsUBO);
	glBindBuffer(GL_UNIFORM_BUFFER, gl3state.uniLightsUBO);
	glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNILIGHTS, gl3state.uniLightsUBO);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(gl3state.uniLightsData), &gl3state.uniLightsData, GL_DYNAMIC_DRAW);

	gl3state.currentUBO = gl3state.uniLightsUBO;
}

/* the world shaders were made with the lamp shadow receiver (r_om_lshadow on; gl3_main.c remakes them on a change) */
qboolean gl3_world_lamps = true;
qboolean gl3_world_lite = false; /* r_om_worldlite: the world shaders without sun shadows, lightning, material, mirrors */


/* OpenMerc: a variant of the lightmapped world shader with its per-program switches as constants. omTranslucent
   (si3DlmTrans) is set once per program and never changes, but as a uniform every world pixel carried the code and
   registers of both paths: the compiler now drops the path a program cannot take. translucent: 0 or 1. */
/* the gl_monolightmap mode folded into the world programs (0: the colour-table path alone), -1 = all modes */
int gl3_shader_mono = -1;
/* the dynamic light path folded into the world programs: 1 per pixel (r_om_pdlight on a SoF world), 0 the CPU
   sample layer and the Quake II per-pixel loop; GL3_DynLight_ShaderWants tells which one the next views use */
int gl3_shader_pdl = -1;
qboolean gl3_micro_supported;

static void
FoldAll(char *out, const char *from, const char *to)
{
	char *at;
	size_t ol = strlen(from), nl = strlen(to);

	while ((at = strstr(out, from)) != NULL)
	{
		memcpy(at, to, nl);
		memset(at + nl, ' ', ol - nl);
	}
}

static char *
LmVariant(const char *src, int translucent)
{
	static const char *const fold[2][2][2] = {
		{{"omTranslucent == 0", "true "}, {"omTranslucent != 0", "false"}},
		{{"omTranslucent == 0", "false"}, {"omTranslucent != 0", "true "}}};
	char *out = strdup(src), *at;
	int i;

	if (!out)
	{
		return NULL;
	}

	/* same length replacements (padded): the source is edited in place */
	for (i = 0; i < 2; i++)
	{
		size_t ol = strlen(fold[translucent][i][0]), nl = strlen(fold[translucent][i][1]);

		while ((at = strstr(out, fold[translucent][i][0])) != NULL)
		{
			memcpy(at, fold[translucent][i][1], nl);
			memset(at + nl, ' ', ol - nl);
		}
	}

	/* gl_monolightmap 0 (latched at map load; the default, and night vision / r_fullbright use mode 0 too): the
	   colour-table path alone - the other modes' code, and the discard by the lightmap alpha they need, go */
	if (gl3_shader_mono == 0)
	{
		static const char *const from = "omMono == 0", *const to = "true";

		while ((at = strstr(out, from)) != NULL)
		{
			memcpy(at, to, strlen(to));
			memset(at + strlen(to), ' ', strlen(from) - strlen(to));
		}
	}

	/* omPdl.x (per view: the per-pixel SoF dlights) as the constant the views will use: the path not taken - the
	   32-light loop of Quake II maps and the CPU layer fetch, or the per-pixel SoF rule - goes */
	if (gl3_shader_pdl >= 0)
	{
		FoldAll(out, "omPdl.x < 0.5", gl3_shader_pdl ? "false" : "true");
		FoldAll(out, "omPdl.x > 0.5", gl3_shader_pdl ? "true" : "false");
	}

	/* r_om_dlight_model 1 (gl3_shader_pdl 2): the dynamic lights as lights (omDlightsNew) */
	if (gl3_shader_pdl == 2)
	{
		FoldAll(out, "#define OM_DLNEW 0", "#define OM_DLNEW 1");
	}
	if (gl3_micro_supported && !translucent)
		FoldAll(out, "#define OM_MICRO 0", "#define OM_MICRO 1");

	return out;
}

static qboolean createShaders(void)
{
	if (!initShader2D(&gl3state.si2D, vertexSrc2D, fragmentSrc2D, true))
	{
		Com_Printf("WARNING: Failed to create shader program for textured 2D rendering!\n");
		return false;
	}

	if (!initShader2D(&gl3state.si2Dtinted, vertexSrc2D, fragmentSrc2Dtinted, true))
	{
		Com_Printf("WARNING: Failed to create shader program for tinted 2D rendering!\n");
		return false;
	}

	if (!initShader2D(&gl3state.si2Dcolor, vertexSrc2Dcolor, fragmentSrc2Dcolor, true))
	{
		Com_Printf("WARNING: Failed to create shader program for color-only 2D rendering!\n");
		return false;
	}

	if (!initShader2D(&gl3state.si2DpostProcess, vertexSrc2D, fragmentSrc2Dpostprocess, false))
	{
		Com_Printf("WARNING: Failed to create shader program to render framebuffer object!\n");
		return false;
	}

	if (!initShader2D(&gl3state.si2DpostProcessWater, vertexSrc2D, fragmentSrc2DpostprocessWater, false))
	{
		Com_Printf("WARNING: Failed to create shader program to render framebuffer object under water!\n");
		return false;
	}

	/* GFX-modern: the lightmapped shaders receive the sun shadows (gl3_csm.c) */
	static char* lmFragCsm = NULL;
	cvar_t *r_om_lshadow_world = ri.Cvar_Get("r_om_lshadow", "1", CVAR_ARCHIVE);
	cvar_t *r_om_worldlite_c = ri.Cvar_Get("r_om_worldlite", "0", CVAR_ARCHIVE);
	gl3_world_lamps = r_om_lshadow_world->value != 0.0f;
	free(lmFragCsm);
	{
		/* GFX-modern r_om_pdlight: the per-pixel SoF dlight function goes before main() */
		const char *lmsrc = (gl3_colorlight->value == 0.0f) ? fragmentSrc3DlmNoColor : fragmentSrc3Dlm;
		const char *m = strstr(lmsrc, "void main()");
		size_t pre = m ? (size_t)(m - lmsrc) : strlen(lmsrc);
		size_t ins = strlen(fragmentSrcOmPdl), insb = strlen(fragmentSrcOmWorld);
		char *joined = malloc(strlen(lmsrc) + ins + insb + 1);
		if(joined == NULL)
		{
			return false;
		}
		memcpy(joined, lmsrc, pre);
		memcpy(joined + pre, fragmentSrcOmPdl, ins);
		memcpy(joined + pre + ins, fragmentSrcOmWorld, insb); /* GFX-modern: lightning, reflection material, mirrors */
		strcpy(joined + pre + ins + insb, lmsrc + pre);
		/* r_om_lshadow 0: the world shaders without the lamp shadow receiver (gl3_main.c recompiles them on a change) */
		lmFragCsm = GL3_CSM_PrependLamps(joined, gl3_world_lamps);
		free(joined);

		/* r_om_worldlite (the mobile preset): the world shaders without the sun shadows, the lightning light, the
		   reflection material and the mirror faces - calls cut out of the source, so the compiler drops those paths and
		   their registers too (gl3_main.c remakes the shaders on a change) */
		gl3_world_lite = r_om_worldlite_c->value != 0.0f;

		if (gl3_world_lite && lmFragCsm)
		{
			static const char *const cut[][2] = {
				{"omCsmApply(lmTex.rgb, passWorldCoord, passNormal);", ""},
				{"lmTex.rgb += omLightningLight(passWorldCoord, passNormal);", ""},
				{"(omTranslucent == 0) ? omMaterial(passWorldCoord, passNormal, omWetK) : vec4(0.0)", "vec4(0.0)"},
				{"if(abs(omEmissive + 11.0) < 0.5 && (omMirror.x > 0.5 || omMirror.y > 0.5))", "if(false)"},
			};
			int c, done = 0;

			for (c = 0; c < (int)(sizeof(cut) / sizeof(cut[0])); c++)
			{
				char *at;
				size_t ol = strlen(cut[c][0]), nl = strlen(cut[c][1]);

				while ((at = strstr(lmFragCsm, cut[c][0])) != NULL)
				{
					memmove(at + nl, at + ol, strlen(at + ol) + 1);
					memcpy(at, cut[c][1], nl);
					done++;
				}
			}

			R_Printf(PRINT_DEVELOPER, "r_om_worldlite: %d cuts in the world shaders\n", done);
		}
	}
	if(lmFragCsm == NULL)
	{
		return false;
	}
	/* the world programs' variants (LmVariant): opaque and flowing faces, translucent faces */
	static char *lmMain = NULL, *lmTrans = NULL;
	free(lmMain);
	free(lmTrans);
	{
		extern int gl3_monolightmap_mode;

		gl3_shader_mono = (gl3_monolightmap_mode == 0) ? 0 : -1;
		gl3_shader_pdl = GL3_DynLight_ShaderWants();
	}
	gl3_micro_supported = false;
#ifndef YQ2_GL3_GLES3
	{
		GLint units;
		glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
		gl3_micro_supported = units > OM_MICRO_UNIT && !gl3_world_lite && gl3_shader_pdl == 2;
	}
#endif
	lmMain = LmVariant(lmFragCsm, 0);
	lmTrans = LmVariant(lmFragCsm, 1);
	if(!lmMain || !lmTrans)
	{
		return false;
	}
	const char* lightmappedFrag = lmMain;

	if(!initShader3D(&gl3state.si3Dlm, vertexSrc3Dlm, lightmappedFrag))
	{
		Com_Printf("WARNING: Failed to create shader program for textured 3D rendering with lightmap!\n");
		return false;
	}
	/* OpenMerc: the opaque variant - every discard of the lightmapped shader becomes an empty statement (GL3_WorldShaderFor) */
	{
		char *opq = strdup(lightmappedFrag), *d;

		if(opq == NULL)
		{
			return false;
		}

		while((d = strstr(opq, "discard;")) != NULL)
		{
			memcpy(d, "        ", 8); /* keeps "if(...) ;" valid */
		}

		if(!initShader3D(&gl3state.si3DlmOpaque, vertexSrc3Dlm, opq))
		{
			Com_Printf("WARNING: Failed to create the opaque lightmapped shader, faces stay on the alpha tested one\n");
			gl3state.si3DlmOpaque.shaderProgram = 0;
		}

		free(opq);
	}
	/* OpenMerc: the variant for faces without dynamic light this frame (the static world VBO, GL3_World_AddPoly:
	   those faces carry no light flags). The per-pixel light code is folded out, its texture-axis derivatives
	   included - compilers hoist derivatives out of the branch, so every world pixel paid for them (Adreno 610). */
	{
		char *nodl = strdup(lightmappedFrag);

		if(nodl == NULL)
		{
			return false;
		}

		FoldAll(nodl, "passLightFlags != 0u", "false");

		if(!initShader3D(&gl3state.si3DlmNoDl, vertexSrc3Dlm, nodl))
		{
			Com_Printf("WARNING: Failed to create the lightmapped shader without dynamic lights\n");
			gl3state.si3DlmNoDl.shaderProgram = 0;
		}

		free(nodl);
	}
	if(!initShader3D(&gl3state.si3Dtrans, vertexSrc3D, fragmentSrc3D))
	{
		Com_Printf("WARNING: Failed to create shader program for rendering translucent 3D things!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3DcolorOnly, vertexSrc3D, fragmentSrc3Dcolor))
	{
		Com_Printf("WARNING: Failed to create shader program for flat-colored 3D rendering!\n");
		return false;
	}
	/*
	if(!initShader3D(&gl3state.si3Dlm, vertexSrc3Dlm, fragmentSrc3D))
	{
		Com_Printf("WARNING: Failed to create shader program for blending 3D lightmaps rendering!\n");
		return false;
	}
	*/
	if(!initShader3D(&gl3state.si3Dturb, vertexSrc3Dwater, fragmentSrc3Dwater))
	{
		Com_Printf("WARNING: Failed to create shader program for water rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3DlmFlow, vertexSrc3DlmFlow, lightmappedFrag))
	{
		Com_Printf("WARNING: Failed to create shader program for scrolling textured 3D rendering with lightmap!\n");
		return false;
	}
	// OpenMerc: same lightmapped shader, but blended with alpha and without alpha test
	if(!initShader3D(&gl3state.si3DlmTrans, vertexSrc3Dlm, lmTrans))
	{
		Com_Printf("WARNING: Failed to create shader program for translucent 3D rendering with lightmap!\n");
		return false;
	}
	else
	{
		GLint transLoc = glGetUniformLocation(gl3state.si3DlmTrans.shaderProgram, "omTranslucent");

		if(transLoc != -1)
		{
			glUseProgram(gl3state.si3DlmTrans.shaderProgram);
			glUniform1i(transLoc, 1);
		}
	}
	if(!initShader3D(&gl3state.si3DtransFlow, vertexSrc3Dflow, fragmentSrc3D))
	{
		Com_Printf("WARNING: Failed to create shader program for scrolling textured translucent 3D rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3Dsky, vertexSrc3Dsky, fragmentSrc3Dsky))
	{
		Com_Printf("WARNING: Failed to create shader program for sky rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3Dsprite, vertexSrc3D, fragmentSrc3Dsprite))
	{
		Com_Printf("WARNING: Failed to create shader program for sprite rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3DspriteAlpha, vertexSrc3D, fragmentSrc3DspriteAlpha))
	{
		Com_Printf("WARNING: Failed to create shader program for alpha-tested sprite rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3Dalias, vertexSrcAlias, fragmentSrcAlias))
	{
		Com_Printf("WARNING: Failed to create shader program for rendering textured models!\n");
		return false;
	}
	if(!initShader3D(&gl3state.si3DaliasColor, vertexSrcAlias, fragmentSrcAliasColor))
	{
		Com_Printf("WARNING: Failed to create shader program for rendering flat-colored models!\n");
		return false;
	}

	// OpenMerc: SoF 2D and effects
	if (!initShader2D(&gl3state.siSoF2D, vertexSrcSoF2D, fragmentSrcSoF2D, false))
	{
		Com_Printf("WARNING: Failed to create shader program for SoF 2D rendering!\n");
		return false;
	}
	if(!initShader3D(&gl3state.siSoFfx, vertexSrcSoFfx, fragmentSrcSoFfx))
	{
		Com_Printf("WARNING: Failed to create shader program for SoF effects!\n");
		return false;
	}
	/* GFX-modern r_om_glass: without it the glass is drawn as before */
	if(!initShader3D(&gl3state.siSoFglass, gl3_glass_vs, gl3_glass_fs))
	{
		Com_Printf("WARNING: Failed to create shader program for glass, it is drawn the old way\n");
		gl3state.siSoFglass.shaderProgram = 0;
	}

	const char* particleFrag = fragmentSrcParticles;
	if(gl3_particle_square->value != 0.0f)
	{
		particleFrag = fragmentSrcParticlesSquare;
	}

	if(!initShader3D(&gl3state.siParticle, vertexSrcParticles, particleFrag))
	{
		Com_Printf("WARNING: Failed to create shader program for rendering particles!\n");
		return false;
	}

	gl3state.currentShaderProgram = 0;

	return true;
}

qboolean GL3_InitShaders(void)
{
	initUBOs();

	return createShaders();
}

static void deleteShaders(void)
{
	const gl3ShaderInfo_t siZero = {0};
	for(gl3ShaderInfo_t* si = &gl3state.si2D; si <= &gl3state.siParticle; ++si)
	{
		if(si->shaderProgram != 0)  glDeleteProgram(si->shaderProgram);
		*si = siZero;
	}
}

void GL3_ShutdownShaders(void)
{
	deleteShaders();

	// let's (ab)use the fact that all 4 UBO handles are consecutive fields
	// of the gl3state struct
	GL3_Ring3DShutdown();
	glDeleteBuffers(4, &gl3state.uniCommonUBO);
	gl3state.uniCommonUBO = gl3state.uni2DUBO = gl3state.uni3DUBO = gl3state.uniLightsUBO = 0;
}

static void UniformLocFlush(void);

qboolean GL3_RecreateShaders(void)
{
	// delete and recreate the existing shaders (but not the UBOs)
	deleteShaders();
	UniformLocFlush(); /* the driver may hand the new programs the old names */
	return createShaders();
}

static inline void
updateUBO(GLuint ubo, GLsizeiptr size, void* data)
{
	if(gl3state.currentUBO != ubo)
	{
		gl3state.currentUBO = ubo;
		glBindBuffer(GL_UNIFORM_BUFFER, ubo);
	}

	++gl3_numBufferUniforms;

	// http://docs.gl/gl3/glBufferSubData says  "When replacing the entire data store,
	// consider using glBufferSubData rather than completely recreating the data store
	// with glBufferData. This avoids the cost of reallocating the data store."
	// no idea why glBufferData() doesn't just do that when size doesn't change, but whatever..
	// however, it also says glBufferSubData() might cause a stall so I DON'T KNOW!
	// on Linux/nvidia, by just looking at the fps, glBufferData() and glBufferSubData() make no difference
	// TODO: STREAM instead DYNAMIC?

#if 1
	// this seems to be reasonably fast everywhere.. glMapBuffer() seems to be a bit faster on OSX though..
	glBufferData(GL_UNIFORM_BUFFER, size, data, GL_DYNAMIC_DRAW);
#elif 0
	// on OSX this is super slow (200fps instead of 470-500), BUT it is as fast as glBufferData() when orphaning first
	// nvidia/linux-blob doesn't care about this vs glBufferData()
	// AMD open source linux (R3 370) is also slower here (not as bad as OSX though)
	// intel linux doesn't seem to care either (maybe 3% faster, but that might be imagination)
	// AMD Windows legacy driver (Radeon HD 6950) doesn't care, all 3 alternatives seem to be equally fast
	//glBufferData(GL_UNIFORM_BUFFER, size, NULL, GL_DYNAMIC_DRAW); // orphan
	glBufferSubData(GL_UNIFORM_BUFFER, 0, size, data);
#else
	// with my current nvidia-driver (GTX 770, 375.39), the following *really* makes it slower. (<140fps instead of ~850)
	// on OSX (Intel Haswell Iris Pro, OSX 10.11) this is fastest (~500fps instead of ~470)
	// on Linux/intel (Ivy Bridge HD-4000, Linux 4.4) this might be a tiny bit faster than the alternatives..
	glBufferData(GL_UNIFORM_BUFFER, size, NULL, GL_DYNAMIC_DRAW); // orphan
	GLvoid* ptr = glMapBuffer(GL_UNIFORM_BUFFER, GL_WRITE_ONLY);
	memcpy(ptr, data, size);
	glUnmapBuffer(GL_UNIFORM_BUFFER);
#endif

	// TODO: another alternative: glMapBufferRange() and each time update a different part
	//       of buffer asynchronously (GL_MAP_UNSYNCHRONIZED_BIT) => ringbuffer style
	//       when starting again from the beginning, synchronization must happen I guess..
	//       also, orphaning might be necessary
	//       and somehow make sure the new range is used by the UBO => glBindBufferRange()
	//  see http://git.quintin.ninja/mjones/Dolphin/blob/4a463f4588e2968c499236458c5712a489622633/Source/Plugins/Plugin_VideoOGL/Src/ProgramShaderCache.cpp#L207
	//   or https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/VideoBackends/OGL/ProgramShaderCache.cpp
}

void GL3_UpdateUBOCommon(void)
{
	updateUBO(gl3state.uniCommonUBO, sizeof(gl3state.uniCommonData), &gl3state.uniCommonData);
}

void GL3_UpdateUBO2D(void)
{
	updateUBO(gl3state.uni2DUBO, sizeof(gl3state.uni2DData), &gl3state.uni2DData);
}

/*
 * OpenMerc: the 3D uniform block changes between draws of one batch (model matrix, emissive weight, texture size,
 * scroll, fog, alpha) - hundreds of times a frame. Each glBufferData re-specified the one buffer that queued draws
 * still read. r_om_uboring 1 (default): a ring of aligned slots in one big buffer; every update maps the next slot
 * unsynchronised (nothing queued reads it: the ring is orphaned once per lap) and binds that range.
 */
static GLuint ring3d;
static GLintptr ringoff, ringlast;
static GLsizeiptr ringstride, ringsize;
static qboolean ringbound;
static cvar_t *r_om_uboring;

#define UBORING_SLOTS 2048

static qboolean
Ring3D(void)
{
	GLint align = 256;

	if (!r_om_uboring)
	{
		r_om_uboring = ri.Cvar_Get("r_om_uboring", "1", CVAR_ARCHIVE);
	}

	if (!r_om_uboring->value)
	{
		return false;
	}

	if (ring3d)
	{
		return true;
	}

	glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
	align = (align > 0) ? align : 256;
	ringstride = ((GLsizeiptr)sizeof(gl3state.uni3DData) + align - 1) / align * align;
	ringsize = ringstride * UBORING_SLOTS;
	glGenBuffers(1, &ring3d);
	glBindBuffer(GL_UNIFORM_BUFFER, ring3d);
	gl3state.currentUBO = ring3d;
	glBufferData(GL_UNIFORM_BUFFER, ringsize, NULL, GL_STREAM_DRAW);
	ringoff = 0;
	ringlast = 0;
	return true;
}

void
GL3_Ring3DShutdown(void)
{
	if (ring3d)
	{
		glDeleteBuffers(1, &ring3d);
	}

	ring3d = 0;
	ringbound = false;
}

void GL3_UpdateUBO3D(void)
{
	void *p;

	if (!Ring3D())
	{
		if (ringbound)
		{
			glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI3D, gl3state.uni3DUBO);
			ringbound = false;
		}

		updateUBO(gl3state.uni3DUBO, sizeof(gl3state.uni3DData), &gl3state.uni3DData);
		return;
	}

	if (gl3state.currentUBO != ring3d)
	{
		gl3state.currentUBO = ring3d;
		glBindBuffer(GL_UNIFORM_BUFFER, ring3d);
	}

	if (ringoff + ringstride > ringsize)
	{
		glBufferData(GL_UNIFORM_BUFFER, ringsize, NULL, GL_STREAM_DRAW); /* orphan: a fresh store for the next lap */
		ringoff = 0;
	}

	++gl3_numBufferUniforms;
	p = glMapBufferRange(GL_UNIFORM_BUFFER, ringoff, ringstride,
		GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);

	if (p)
	{
		memcpy(p, &gl3state.uni3DData, sizeof(gl3state.uni3DData));
		glUnmapBuffer(GL_UNIFORM_BUFFER);
	}
	else
	{
		glBufferSubData(GL_UNIFORM_BUFFER, ringoff, sizeof(gl3state.uni3DData), &gl3state.uni3DData);
	}

	glBindBufferRange(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI3D, ring3d, ringoff, sizeof(gl3state.uni3DData));
	ringbound = true;
	ringlast = ringoff;
	ringoff += ringstride;
}

/* binds the 3D block where its data is now (paths that rebind all binding points) */
void
GL3_BindUBO3D(void)
{
	if (ringbound && ring3d)
	{
		glBindBufferRange(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI3D, ring3d, ringlast, sizeof(gl3state.uni3DData));
	}
	else
	{
		glBindBufferBase(GL_UNIFORM_BUFFER, GL3_BINDINGPOINT_UNI3D, gl3state.uni3DUBO);
	}
}

void GL3_UpdateUBOLights(void)
{
	updateUBO(gl3state.uniLightsUBO, sizeof(gl3state.uniLightsData), &gl3state.uniLightsData);
}

/*
 * OpenMerc (I4c): the gl_monolightmap mode (latched at map load, gl3_lightmap.c) for the lightmapped
 * world shaders; r_fullbright and night vision use the colour-table path (no lightmaps). Called once per
 * 3D view (set every time: recreated programs start at 0).
 */
/* GFX-modern r_om_rain (gl3_post.c): the strike's shadow map (texture unit 9) and its view-projection */
void GL3_SoF_LightningShadow(const float *shvp, GLuint shtex)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omLtShVP")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniformMatrix4fv(loc, 1, GL_FALSE, shvp);
		glUniform1i(GL3_UniformLoc(si[i]->shaderProgram, "omLtSh"), 9);
	}

	if (shtex)
	{
		GL3_SelectTMU(GL_TEXTURE9);
		glBindTexture(GL_TEXTURE_2D, shtex);
		GL3_SelectTMU(GL_TEXTURE0);
	}
}

/* GFX-modern r_om_rain (gl3_post.c): the lightning as a light of the world shaders - direction towards the channel
   and strength (w 0 = none), colour, the top-down depth map (texture unit 12) and its view-projection */
void GL3_SoF_LightningUniforms(const float *bolt, const float *color, const float *occvp, GLuint occtex)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omLt")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform4fv(loc, 1, bolt);
		glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omLtCol"), 1, color);

		if (occvp)
		{
			glUniformMatrix4fv(GL3_UniformLoc(si[i]->shaderProgram, "omLtOccVP"), 1, GL_FALSE, occvp);
		}

		glUniform1i(GL3_UniformLoc(si[i]->shaderProgram, "omLtOcc"), 12);
	}

	if (occtex)
	{
		GL3_SelectTMU(GL_TEXTURE12);
		glBindTexture(GL_TEXTURE_2D, occtex);
		GL3_SelectTMU(GL_TEXTURE0);
	}
}

/* GFX-modern r_om_mirror: the mirror images and their planes (texture units 13 and 15) */
void GL3_SoF_MirrorUniforms(const float *on, const float *plane, const float *plane2, const float *rect, GLuint tex,
	GLuint tex2)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omMirror")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform4fv(loc, 1, on);
		glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omMirrorPlane"), 1, plane);
		glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omMirrorRect"), 1, rect);
		glUniform1i(GL3_UniformLoc(si[i]->shaderProgram, "omMirrorTex"), 13);
		glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omMirrorPlane2"), 1, plane2);
		glUniform1i(GL3_UniformLoc(si[i]->shaderProgram, "omMirrorTex2"), 15);
	}

	if (tex)
	{
		GL3_SelectTMU(GL_TEXTURE13);
		glBindTexture(GL_TEXTURE_2D, tex);
		GL3_SelectTMU(GL_TEXTURE0);
	}

	if (tex2)
	{
		GL3_SelectTMU(GL_TEXTURE15);
		glBindTexture(GL_TEXTURE_2D, tex2);
		GL3_SelectTMU(GL_TEXTURE0);
	}
}

/* GFX-modern r_om_ssr: the parameters of the material classes (gl3_material.c) */
void GL3_SoF_MaterialUniforms(const float *a, const float *b, int n, int bevel)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omMatA[0]")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform4fv(loc, n, a);
		glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omMatB[0]"), n, b);
		glUniform1f(GL3_UniformLoc(si[i]->shaderProgram, "omBevel"), (float)bevel);
	}
}

/* GFX-modern r_om_deluxe: the eye of the view and the baked highlight's switches, per view (gl3_dynlight.c) */
/* GFX-modern r_om_capsule: the capsules of the world shaders (gl3_ghoul.c), per frame */
void GL3_SoF_CapsuleUniforms(int n, const float *a, const float *b)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omCapN")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform1i(loc, n);

		if (n > 0)
		{
			float sp[8][4];
			int k;

			/* the bounding sphere of each capsule's reach (the middle, (half length + 5 r)^2): a cheap first test */
			for (k = 0; k < n && k < 8; k++)
			{
				const float *ka = a + k * 4, *kb = b + k * 4;
				float hx = 0.5f * (kb[0] - ka[0]), hy = 0.5f * (kb[1] - ka[1]), hz = 0.5f * (kb[2] - ka[2]);
				float R = sqrtf(hx * hx + hy * hy + hz * hz) + 3.5f * ka[3];

				sp[k][0] = ka[0] + hx;
				sp[k][1] = ka[1] + hy;
				sp[k][2] = ka[2] + hz;
				sp[k][3] = R * R;
			}

			glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omCapA"), n, a);
			glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omCapB"), n, b);
			glUniform4fv(GL3_UniformLoc(si[i]->shaderProgram, "omCapS"), n, &sp[0][0]);
		}
	}
}

void GL3_SoF_WorldViewUniforms(const float *eye, const float *dlx)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omDlx")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform4fv(loc, 1, dlx);
		glUniform4f(GL3_UniformLoc(si[i]->shaderProgram, "omEyeW"), eye[0], eye[1], eye[2], 1.0f);
	}
}

/* GFX-modern r_om_ssr: reflections on, rain wetness (gl3_post.c) */
void GL3_SoF_SSRUniforms(const float *ssr)
{
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int i;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram || (loc = GL3_UniformLoc(si[i]->shaderProgram, "omSsr")) == -1)
		{
			continue;
		}

		GL3_UseProgram(si[i]->shaderProgram);
		glUniform4fv(loc, 1, ssr);
	}
}

/* the gl_monolightmap mode the world shaders run (its A / C modes cut texels by the lightmap: alpha tested) */
static int worldmono;

/* a face of this texture: without alpha (most walls) the world shader without discard, so the GPU keeps its early
   depth test (Adreno: LRZ, a discard anywhere in the shader turns it off for the draw); grates, fences and the
   gl_monolightmap modes that cut by the lightmap the alpha tested one */
gl3ShaderInfo_t *
GL3_WorldShaderFor(const gl3image_t *image)
{
	static cvar_t *r_om_worldopaque;

	if (!r_om_worldopaque)
	{
		/* 0 by default: on the Adreno 610 the split into two programs cost 10 ms (arm1, lamp shadows off) */
		r_om_worldopaque = ri.Cvar_Get("r_om_worldopaque", "0", 0);
	}

	return (image && !image->has_alpha && (worldmono < 3) && gl3state.si3DlmOpaque.shaderProgram && r_om_worldopaque->value) ?
		&gl3state.si3DlmOpaque : &gl3state.si3Dlm;
}

void GL3_SoF_ApplyMonoLightmap(qboolean fullbright)
{
	extern int gl3_monolightmap_mode;
	gl3ShaderInfo_t *si[5] = {&gl3state.si3Dlm, &gl3state.si3DlmFlow, &gl3state.si3DlmTrans, &gl3state.si3DlmOpaque, &gl3state.si3DlmNoDl};
	int mode = fullbright ? 0 : gl3_monolightmap_mode;
	int i;

	worldmono = mode;

	for (i = 0; i < 5; i++)
	{
		GLint loc;

		if (!si[i]->shaderProgram)
		{
			continue;
		}

		loc = GL3_UniformLoc(si[i]->shaderProgram, "omMono");

		if (loc != -1)
		{
			GL3_UseProgram(si[i]->shaderProgram);
			glUniform1i(loc, mode);
		}
	}
}

/* header/local.h GL3_UniformLoc: (program, name pointer, context) -> location, open addressing */
#define UNICACHE 512

static struct
{
	GLuint prog;
	const char *name;
	int gen;
	GLint loc;
} unicache[UNICACHE];

void
GL3_UniformCacheClear(void)
{
	memset(unicache, 0, sizeof(unicache));
}

static void
UniformLocFlush(void)
{
	memset(unicache, 0, sizeof(unicache));
}

GLint
GL3_UniformLoc(GLuint prog, const char *name)
{
	unsigned h = ((unsigned)prog * 2654435761u) ^ (unsigned)((size_t)name >> 3);
	int i;

	if (!prog)
	{
		return -1;
	}

	for (i = 0; i < 16; i++)
	{
		int k = (int)((h + (unsigned)i) % UNICACHE);

		if ((unicache[k].prog == prog) && (unicache[k].name == name) && (unicache[k].gen == gl3_contextgen))
		{
			return unicache[k].loc;
		}

		if (!unicache[k].prog || (unicache[k].gen != gl3_contextgen))
		{
			unicache[k].prog = prog;
			unicache[k].name = name;
			unicache[k].gen = gl3_contextgen;
			unicache[k].loc = glGetUniformLocation(prog, name);
			return unicache[k].loc;
		}
	}

	return glGetUniformLocation(prog, name); /* a full neighbourhood: ask the driver */
}
