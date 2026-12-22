# GFX-modern: bloom, volumetric fog, cascaded shadows, per-pixel dlights, soft particles, overbright (OpenGL 3)

Status: implemented in ref_omgl on branch gfx-modern (not pushed, not in the main build); results and deviations in section 15. Updated 27 Oct 2026 (Asia/Yekaterinburg, UTC+5).
Branch: `gfx-modern` worktree `<worktree>` from main `900a960`.
Author: C team (clean room: specs and black-box observation only). Data hooks from
`docs/specs` (SPEC-100, 101, 410, 411, 413) and black-box BSP/entity scans of stock maps
under `openmerc-data\extract` (75 maps). Owner asks: [pt54u] (bloom / volfog / CSM),
[pt55u] (per-pixel dlights, soft particles, per-pixel region fog, SoF Buddy-style overbright),
[pt69u] (graphics defaults MAXIMUM; all effect settings in the video menu; menu redesign
from scratch later).
R-team behaviour answers folded in from **SPEC-AMEND-016** (approved on main as `d148439`,
gatekeeper notes for C in that amend), see §7.

**Shipping defaults are MAXIMUM** (owner [pt69u], 2026-10-27). Already-exposed quality
cvars (`r_msaa_samples`, `r_anisotropic`, `gl_texturemode`, `r_farsee`, and SoF ones that
were already at max such as `gl_picmip 0`, `gl_detailtexturing 1`, `ghl_shadows 2`) default
to their highest useful values. Bloom, volumetric fog and cascaded sun shadows
**default ON at high quality**; per-pixel dynamic lights, soft particles, per-pixel fog regions and
SoF Buddy-style overbright are **options and default OFF** (owner [pt55u]; f870b5e had wrongly set
them ON). Each has its own toggle (and quality) in the video menu. Existing `CVAR_ARCHIVE` configs keep whatever the user already saved.

**Where this lives.** Everything in this document, including the MAXIMUM defaults (`f870b5e`), is on branch
`gfx-modern` only and is **not merged into `main`** (state 2026-10-27). Builds from `main`, and the owner's
`D:\Games\OpenMerc`, still have the previous defaults. A user's existing `config.cfg` is not rewritten by the new
defaults; "Defaults" in the video menu (or a fresh config) applies them.

**Not implemented yet (shaders).** Cvars are registered; no visual change until post/FBO
work lands. Full features wait until movement / FX-pool / mode-B crash work settles.
Target ship path: `ref_gl3` / `ref_omgl` (OpenGL 3 core). Vulkan is later. Owner GPU:
RX 9070 (plenty of headroom); quality levels keep low-end viable via the same toggles.

## 0. What we already have (injection points)

Frame path today (`gl3_main.c` `GL3_RenderView` / `GL3_RenderFrame`):

1. Optional post FBO (`gl3_usefbo`, default **0**): colour `GL_RGB` 8-bit + depth/stencil
   **renderbuffer** (`GL_DEPTH24_STENCIL8`). Depth is **not** sampleable.
2. World: lightmapped shaders (`fragmentSrc3Dlm`) + SoF colour table + dyn-light layer on
   TMU6 (`gl3_dynlight.c`, SPEC-410) + Yamagi `uniLights` (mostly Q2 path).
3. Fog region overlay pass 1 (`gl3_fog.c`, BSP lumps 19/21, SPEC-410).
4. Entities / FX sorted pass (`gl3_fx.c`, Ghoul via emu or module).
5. Fog overlay pass 2.
6. Unbind FBO → `GL3_DrawFrameBufferObject` (`si2DpostProcess`: only `v_blend`).
7. Screen overlays (night vision tint) → SoF 2D / HUD.

SoF fog volumes are **already** implemented as translucent overlays + optional hardware
linear fog (`gl_fogmode`). Ghoul has blob / projected silhouette shadows (`ghl_shadows`),
not real depth maps. World lights from BSP lump 20 are fed to Ghoul; **type 3 (sun/sky
patches) are skipped** in `GL3_SoF_WorldLights` today.

`horplus` widens horizontal FOV in the client before `refdef` reaches the renderer. All
screen-space FX must use the **actual** viewport / projection the renderer got (already
`r_newrefdef.width/height` and the matrix from `GL3_SetPerspective`). Cascade split
planes must be rebuilt from that same frustum, not from a 4:3 assumption.

## 1. Shared infrastructure (do this once, reuse for all three)

Modern FX need a richer G-buffer-ish post path. Plan one upgrade behind
`r_om_postfx` (auto 1 when any of bloom / volfog / csm / soft particles / per-pixel fog
needs it; per-pixel dlights and overbright do **not** need it):

| piece | today | needed |
|---|---|---|
| colour target | RGB8 FBO | **RGBA16F** (or RGB10_A2 + separate emissive) when bloom or volfog on |
| depth | renderbuffer | **depth texture** (`GL_DEPTH24_STENCIL8` or D32F + S8) so shaders can sample |
| MRT | single colour | colour + **emissive** (RGB16F) when bloom on |
| blit | LDR `si2DpostProcess` | chain: resolve → optional bloom → optional volfog composite → LDR tonemap → HUD |
| `gl3_usefbo` | manual | force on when any `r_om_*` effect is on; keep old path when all off |

New files (suggested, not created yet):

- `gl3_post.c` — FBO / MRT alloc, resolve, tonemap blit
- `gl3_bloom.c` — bright extract + blur + add
- `gl3_volfog.c` — froxel or half-res raymarch
- `gl3_csm.c` — cascade matrices, shadow atlas, PCF sample helpers
- `gl3_pdlight.c` — per-pixel dlight list / UBO upload for SoF maps (§8)
- soft particles and overbright need no new file: shader variants + uniforms (§9, §11)
- shaders living next to existing strings in `gl3_shaders.c` (or split later)

Quality ladder (all effects):

| level | meaning | default |
|---|---|---|
| 0 | off | user can still pick Off in the video menu |
| 1 | low (half-res bloom, 2 cascades 1024, cheap PCF, volfog every 2nd frame or 32 steps) | weaker GPUs |
| 2 | high (full-res / 3–4 cascades 2048, 5×5 PCF, denser volfog) | **ship default** (RX 9070 class) |

Budget (1080p, RX 9070, rough, to be measured): bloom ≤ 0.3 ms, volfog ≤ 0.8 ms,
CSM fill ≤ 1.5 ms, CSM receive ≤ 0.5 ms. On weaker GPUs the same cvars at level 1 or 0.

## 2. Bloom — only what actually glows

### 2.1 Goal

Owner: light what **really** emits light, not a whole-screen wash. So **emissive mask**,
not a naive luminance threshold on the final LDR image (that blooms every bright wall
under a lightmap).

### 2.2 Sources of emissive (SPEC-AMEND-016 approved)

1.07f has **no** bloom / glow / HDR pass (R16.1). Seeds are a C design choice. Gatekeeper
notes for C (AMEND-016): bloom only from what really glows **and is drawn**. Default seeds:

| source | evidence | how to feed bloom |
|---|---|---|
| **SURF_LIGHT** (`flags & 0x1`) + `value` | SPEC-100; runtime has no self-lit world surfaces (R16.1), but gatekeeper default seed | during lightmapped draw: `texel.rgb * emissiveScale(value)` into emissive RT (not × lightmap). `r_om_bloom_surfscale` |
| **Ghoul material self-illumination** (P4 high, ≥ ~`r_om_bloom_ghoulmin`) **as drawn** | R16.7: 175/1030 materials have P4>0; "off" lamp variants still carry GLOW materials in the file | write `texel.rgb * P4` only for pieces that are actually visible this frame |
| **Ghoul additive materials** | R16.7: 70 additive | same as FX additive |
| **additive FX / sprites / muzzle / flares** | SPEC-412 0x0200; R16.1 | FX ADD blend → emissive (`r_om_bloom_fx`) |
| **RF_FULLBRIGHT / RF_GLOW** entities | SPEC-411; R16.1 | models drawn fullbright / pulsing → contribute to emissive |
| flag **0x1000** | texture animation only (R16.1) | **not** a bloom seed by default. Screen glow, if ever wanted, is a separate opt-in later |
| SURF_LIGHT + SURF_SKY (`0x5`) | sky faces | skip |
| HDR threshold on final colour | wrong for SoF | debug only (`r_om_bloom_fromscene`) |

BSP scan: 56/75 maps have `_sun_*` keys; those are for CSM direction (§4), not bloom.

### 2.3 Pipeline

```
world/entity/FX → MRT0 colour (lit) + MRT1 emissive
                 → downsample emissive (¼ → ⅛ → …)
                 → separable Gaussian / dual-kawase
                 → upsample + additive composite into colour
                 → tonemap / gamma (existing pow(gamma) moves here for FBO path)
                 → HUD (never bloomed)
```

Cvars (all `CVAR_ARCHIVE`, defaults safe):

| cvar | default | meaning |
|---|---|---|
| `r_om_bloom` | `1` | 0 off, 1 on (implies post FBO + emissive RT); ship ON |
| `r_om_bloom_threshold` | `0.0` | soft knee on emissive before blur (0 = use raw emissive) |
| `r_om_bloom_intensity` | `0.45` | composite strength |
| `r_om_bloom_radius` | `1` | blur width scale (quality) |
| `r_om_bloom_surfscale` | `1` | SURF_LIGHT contribution from `value` (gatekeeper default seed; 0 disables) |
| `r_om_bloom_ghoulmin` | `0.5` | Ghoul P4 self-illumination threshold for emissive (R16.7) |
| `r_om_bloom_fx` | `1` | include additive FX / additive Ghoul materials in emissive |
| `r_om_bloom_fullbright` | `1` | include RF_FULLBRIGHT / RF_GLOW entities in emissive |
| `r_om_bloom_fromscene` | `0` | debug: also threshold scene luminance (owner does **not** want this as default) |

### 2.4 Interaction / risks

- **Lightmaps:** SURF_LIGHT faces already store emission colour in the lightmap
  (SPEC-101). Bloom must use the **diffuse texel × emission weight**, not the lightmap
  sample, or lamps double-count as lit room and glow.
- **Overbright (§11):** bloom extract reads the emissive RT, not the overbrighted colour,
  so `r_om_overbright` does not change what blooms.
- **Night vision / `r_fullbright`:** disable or hard-clamp bloom (fullbright would wash).
- **`gl_modulate` / colour table:** apply bloom in linear-ish space after colour table on
  the lit buffer; emissive bypasses colour table or uses a fixed curve — pick one and
  document in the first visual spike.
- **Risk — wash:** if `value` buckets (0…10000+) are fed linearly, high-value lights
  blow out. Need a curve (`log` or clamp) tuned on `tokyo/*light*`, `iraq/*light*`.
- **Risk — missing glow / false glow:** 0x1000 screens stay unbloomed by default (R16.1).
  Ghoul lamps: follow **drawn** pieces only (R16.7 item 4), or "off" variants still bloom.

## 3. Volumetric fog

`r_om_radialfog 1` (default) uses the per-pixel region pass **instead of**
the march when both `r_om_volfog` and `r_om_fogpix` are active. No additional pass or textures.
`gl3_fog.c` converts the authored squared thresholds to distances once per region. The first
fifth of the interval stays clear, then opacity grows linearly with ray length inside each
clipped pocket, without shimmer. The shared `omRegionFog` keeps the map colour and height
falloff, fades premultiplied colour together with alpha and softens the far wall over 256 units.
No authored regions means no added fog. `tests/ENG2/radial_fog.py` checks the sib1 snow path
for white tiles on llvmpipe; the original volume shader remains available and unchanged.

`r_om_fogshelter 1` (default; set to 0 for the previous look) excludes enclosed portal areas from radial weather fog.
On `sib1` the garage and yard share a region. For a non-height region with a far wall
covering over 90% of non-solid leaves, the renderer stores up to four skyless area
bounds in the existing region table. It subtracts the union of sheltered ray segments
from both haze and far-wall distance, so the yard stays foggy through an open door.
The bounds approximate the rooms; they cannot separate a room that shares its BSP
area with the sky. See `tests/ENG2/fog_shelter.py` for indoor and canyon controls.

`r_om_tunnelfog 1` (default `-1`: GL3 High only) keeps the fog between the eye and a tunnel
wall even when the wall lies exactly on a region face. For radial, non-weather
pockets without height falloff, at most 256 units tall with a positive fog interval
ending within 512 units, `PixFrame` stores `-1/end` in the unused shimmer field.
`omRegionFog` uses `maxAlpha * (1 - exp2(-L/end))` per clipped segment instead of
restarting a linear ramp and fading by the final surface's inset. The foreground
fade still applies once to the whole ray. These pockets no longer have a hard
opacity cutoff for fog culling. `tests/ENG2/tunnel_fog.py` checks both directions
on `tsr1` against the old look and a fog-free control, then switches back.

With tunnel fog active, `r_om_tunneltint 1` (default `-1`: GL3 High only) mixes only these
regions' RGB values 75% toward their Rec. 709 luma before uploading the table.
Opacity, light colours and explicit `gl_fogcolor` values are unchanged. Compare
the same `tunnel_fog.py --cfg` route with tint off and on using
`tests/ENG2/tunnel_tint.py`: the original red-channel test assumes untinted fog.

With radial fog active, `r_om_radialsky 1` (default) reduces the brightness of dense
mist towards the zenith on maps with a far fog wall. It uses the world-space ray elevation
and accumulated opacity, not screen height or the set of visible faces. Only scattered RGB
changes, not opacity, visibility limits or terrain geometry. `tests/ENG2/radial_ridge.py`
compares the sib1 ridge at two pitches and checks the near wall and switch-off recovery.

All quality tiers, including auto-selected Minimal, enable both radial switches and
their `r_om_volfog` and `r_om_fogpix` prerequisites. On preset entry, `gl_fogmode 2`
(off) becomes 0 and nonpositive volume intensity becomes 0.4. `r_om_radial_defaults`
migrates older profiles once (Custom only if both radial switches were 0).
`r_om_radial_preset` tracks preset changes so later manual overrides survive restarts
and switching to Custom. Check startup without preset or fog overrides using
`radial_fog.py RUN --angles --default`; use `--high` instead for forced High.

**Cliff contour (independent of fog).** `r_om_terrain_smooth 1` (default)
rounds horizontal joints on steep `siberia/snow_wall_smooth` world faces in `sib1` only.
`gl3_smooth.c` estimates the change in slope at shared vertices and pins open edges,
other materials and folds. Affected faces use the existing streamed batch on GL3/GLES.
The BSP, collision and shadow casters stay original: the visible profile may differ
by up to 12 map units. Toggle live; `tests/ENG2/terrain_smooth.py` checks the right
outline above the bridge, the bridge itself and recovery after switching off.
Use `--default` to check the unforced first view. All named presets enable both
terrain switches. `r_om_terrain_defaults` upgrades an archived pair of zeroes
once, not on each restart; switching to Custom keeps the current values.

**Snow overhangs.** In `sib1`, `r_om_snow_rim 1` (default, live) also rounds
the skyline where a snow cap meets an overhang. It requires `r_om_terrain_smooth`;
set only `r_om_snow_rim 0` to keep the steep wall treatment without changing
the rim. Only unbranched pairs of shared snow edges move. The fan fold test
reduces the displacement before pinning unsafe corners. `tests/ENG2/snow_rim.py`
checks the notch in motion, sky leaks, and the return to the original outline.

**Other slopes.** `r_om_natural_slopes 1` (default, live) rounds
shared world corners on selected sand, cave rock, canyon, ice and snow images
outside `sib1`. The displacement follows the mean normal, limited to 3 units
on upward slopes (normal Z > 0.6), 8 elsewhere. Mixed materials and open
edges stay fixed. Collision and shadow casters still use the original mesh.
A curved fan can face the eye even when the original plane faces away: after
the back child marks visible leaves, submit only the affected back faces
through the same opaque chain. See `tests/ENG2/natural_slopes.py` for A/B/A
controls and `tests/ENG2/slope_seam.py` for the moving `sib2` canyon seam.

### 3.1 Goal

Own toggle. Must **not** replace SoF region fog (lump 21 overlay). Region fog stays the
gameplay/visibility match; volumetric is an optional look layer (god rays / soft depth
fog / denser air in those same volumes).

### 3.2 Approaches (pick for first ship)

| option | fit | cost | note |
|---|---|---|---|
| **A. Region-aware half-res raymarch** | best legal/visual fit | medium | march view rays; density from fogregion_t (opacity, start, range, AABB, planes) already in `gl3_fog.c` |
| B. Global exponential height fog + sun shafts | pretty outdoors | low–med | ignores indoor regions; fights maps with no `_sun_*` |
| C. Full froxel volume updated each frame | flexible | high | overkill for SoF scale; keep for Vulkan era |

**Recommendation:** A for v1, with optional cheap sun-shaft term when CSM (or a
analytical sun dir) is available. When `r_om_volfog` is on, slightly lower overlay alpha
(`r_om_volfog_overlaydim`, default 0.85) so the two layers do not stack to mud.

### 3.3 Pipeline

Needs sampleable depth (shared infra). After opaque+translucent world/FX (depth final):

```
bind half-res RT
for each pixel: raymarch N steps along view ray
  density = FogThickness(p) from existing region maths (SPEC-410)
  optional: shadow from CSM cascade → shaft term
composite over colour with premul / over
```

Cvars:

| cvar | default | meaning |
|---|---|---|
| `r_om_volfog` | `1` | master; ship ON |
| `r_om_volfog_quality` | `2` | 0=off alias, 1=half-res 24 steps, 2=full/48; ship high |
| `r_om_volfog_intensity` | `0.4` | scales region opacity for the volume term |
| `r_om_volfog_overlaydim` | `0.85` | multiply classic overlay alpha when volfog on |
| `r_om_volfog_shafts` | `1` | use CSM/sun visibility for shafts (no-op if no sun/CSM) |

### 3.4 Interaction / risks

- **Fighting SoF fog:** double fog if overlay undimmed; indoor maps with dense regions
  (e.g. irq3b) go opaque. Always dim overlay when volfog on; provide `gl_fogmode 2` escape.
- **Transparent FX / glass:** raymarch should stop or fade using depth; particles in fog
  already get point fog — do not fog them twice in the composite.
- **Terrain (`trn1`):** has its own fog header (SPEC-410). Decide: include in volfog or
  leave to terrain path (open question).
- **No fog entities in stock maps:** BSP entity scan found **no** `fog*` classnames;
  volumes are **only** lump 21. AMEND-016 confirms: fog **kind** (offset 0) is unused in
  1.07f; volfog density comes from fog regions only.
- **Per-pixel region fog (§10)** is the cheap sibling of volfog and uses the same region
  maths. Only one of them owns the region term in a frame (see §10.3).

## 4. Cascaded shadow maps (smoothed)

### 4.1 Goal

Careful, smoothed directional shadows. Own toggle. AMEND-016: 1.07f has **no realtime sun
shadows** (lightmaps + Ghoul blob/silhouette only), so CSM is a pure addition. When
`r_om_csm` is on, the Ghoul blob / projected model shadows are **disabled** for casters in
the atlas to avoid a double shadow (`r_om_csm_replace_ghl`, default 1). With CSM off,
`ghl_shadows` stays exactly as today.

### 4.2 Light direction (data hooks)

AMEND-016 R16.2: `_sun*` keys are **map-compiler only** in 1.07f (no binary reads them).
Gatekeeper: CSM reads those keys from the map entity text **at load** (user pak data, not a
hard-coded table) and recovers direction by the R16.2 convention. Ship default is **ON**; maps with weak / missing sun (nycdm4 UNVERIFIED mismatch, ger3 missing target, sibctf1):
CSM must look acceptable or be skipped until checked in game.

Worldspawn keys on 56/75 maps (scan): `_sun_light`, `_sun_color`, `_sun_ambient`,
often `_sun_diffuse`, and a direction via `_sun_angle` / `_sun_vector` / `_sun_target` /
`_sun` (target name). 53 maps have at least one direction-like key.

Lump 20 type **3** records are sky/sun patches on a grid (SPEC-101). R16.3: always skipped
by the only runtime consumer (Ghoul world-light set). **Must not** become Ghoul point lights.
Using them as an optional sun-colour hint for CSM is allowed.

**No full dynamic map lighting** in this feature (owner already accepted that earlier).
CSM is **sun / key directional** only. Dynamic point lights stay on lightmaps
(`gl3_dynlight`) and Ghoul local lights; optional shadowed points = later phase.

### 4.3 Pipeline

```
CPU: build 3–4 cascade frusta from camera (post-horplus) + sun dir
     render casters into atlas (2D array or packed 2×2) with depth-only shader
GPU receive: in lightmapped + Ghoul + alias shaders
     sample cascade by view depth, 3×3 or 5×5 PCF (v1); VSM/EVSM optional later
     shadow factor multiplies **sun term only** if we can isolate it; else a gentle
     multiply toward ambient floor (see risks)
```

Casters: opaque world brushes (not sky, not 0x10000 fog boundary, not NODRAW), Ghoul
opaque, alias opaque. Skip first-person weapon (`SOF_RF_WEAPONMODEL`) and
`RF_VIEWERMODEL` body for player self-shadow unless `r_om_csm_player` 1.

Receivers: same plus alpha-tested (alpha clip before depth write in caster pass).

Cvars:

| cvar | default | meaning |
|---|---|---|
| `r_om_csm` | `1` | master; ship ON |
| `r_om_csm_cascades` | `4` | 2–4; ship high |
| `r_om_csm_size` | `2048` | per-cascade resolution; ship high |
| `r_om_csm_soft` | `2` | 0 hard, 1 3×3 PCF, 2 5×5, 3 blocker-search PCSS later |
| `r_om_csm_bias` | `0.0015` | constant depth bias (tune vs acne / peter-pan) |
| `r_om_csm_normalbias` | `0.02` | world-unit slope bias |
| `r_om_csm_split` | `0.75` | practical-split blend (log ↔ uniform) |
| `r_om_csm_maxdist` | `2048` | beyond last cascade → no CSM (keep lightmaps) |
| `r_om_csm_replace_ghl` | `1` | suppress Ghoul silhouette when CSM covers entity |
| `r_om_csm_strength` | `0.65` | how hard shadows darken (keep >0 ambient) |

### 4.4 Interaction / risks

| risk | mitigation |
|---|---|
| **Peter-panning** | normal bias + polygon offset on caster; never huge constant bias |
| **Shadow acne** | depth bias + cascade-local bias scale by texel size |
| **Light bleeding (VSM)** | ship **PCF first**; VSM only behind `r_om_csm_filter vsm` after comparison |
| **Cascade seams** | overlap blends; stable splits from camera forward, not jittered every frame without temporal |
| **Indoor wrongness** | lightmaps already bake occlusion. Multiplying whole lighting by CSM double-darkens corridors. Prefer: apply CSM only to a reconstructed sun contribution, or only when the eye leaf / surface can see sky (cluster skybit), or keep `r_om_csm_strength` modest and floor at ambient from `_sun_ambient` |
| **horplus** | rebuild cascades from real `fov_x`/`fov_y` each frame |
| **Weapon depthhack** | exclude view weapon from caster and receiver |
| **Perf** | atlas updates every frame is fine on RX 9070; on weak GPUs drop to 2 cascades @ 512 and `r_om_csm_soft 1`, or update odd cascades alternate frames |

Existing `ghl_shadows` stays the low-end path when `r_om_csm 0`.

## 5. Implementation order (after stability)

1. Shared post FBO upgrade (RGBA16F + depth texture + force when needed). No visible change if effects off.
2. Bloom emissive MRT from SURF_LIGHT + Ghoul self-illum/additive (as drawn) +
   RF_FULLBRIGHT/RF_GLOW + FX. Not 0x1000. Tune on nyc/tokyo lights and Ghoul lamps.
3. CSM PCF directional from worldspawn sun. Compare screenshots day outdoor (`irq*`, `sud*`) vs indoor (`tsr1`, `kos1`).
4. Volumetric fog region raymarch + overlay dim; shafts if CSM present.
5. Overbright option (S, §11) — independent, can land any time after step 0 since it needs
   no FBO.
6. Per-pixel dlights (M, §8) — only after the A/B brightness gate vs `gl_dlightintensity 2.0`.
7. Soft particles (M, §9) — after step 1 (depth texture).
8. Per-pixel region fog (§10) — together with volfog (step 4), shared region shader code.
9. **Video menu: ALL effect settings** (menu stream — see §14). Each effect gets a
   master toggle **and** a quality control where one exists (bloom, volfog, CSM, pdlight,
   soft particles, ppfog, overbright). Do not hide any behind console-only.
10. Vulkan port of the same graph (later).

Do **not** fight `om-wt-engine` / `om-wt-modeb` / menu worktrees. This branch only
touches `engine/src/client/refresh/gl3/**` and `docs/impl/GFX-modern.md`.

All toggles, defaults (ON at high — owner [pt69u]):

| feature | master cvar | ship default | owner | effort |
|---|---|---|---|---|
| bloom (glowing only) | `r_om_bloom` | ON | pt54u | M |
| volumetric fog | `r_om_volfog` (+ quality 2) | ON / high | pt54u | M–L |
| cascaded soft shadows | `r_om_csm` (4×2048) | ON / high | pt54u | L |
| per-pixel dlights | `r_om_pdlight` | OFF (until A/B match) | pt55u | M, gated by A/B |
| soft particles | `r_om_softparticles` | OFF | pt55u | M |
| per-pixel region fog | `r_om_ppfog` | OFF | pt55u | with volfog |
| SoF Buddy-style overbright | `r_om_overbright` | OFF (option, label non-original) | pt55u | S |

## 6. Map / data hooks summary

| hook | where | used by | status |
|---|---|---|---|
| SURF_LIGHT + `value` | `.m32` / texinfo | bloom emissive (default seed) | no runtime self-lit in 1.07f; gatekeeper seed (AMEND-016) |
| flag 0x1000 | `.m32` | not a bloom seed | texture animation only (R16.1) |
| RF_FULLBRIGHT / RF_GLOW | entity flags | bloom emissive | SPEC-411; R16.1 |
| fog regions lump 21 + facepolys 19 | BSP | volfog density + existing overlay | solid (SPEC-410) |
| worldspawn `_sun_*` | entities | CSM direction/colour/ambient | compiler-only in 1.07f; we read them for CSM (AMEND-016). Angle convention still to pin down |
| lump 20 type 3 | BSP lights | optional CSM sun-colour hint only | never Ghoul lights (R16.3) |
| lump 20 types 0/1/2 | BSP lights | Ghoul point/spot (existing); not CSM v1 | solid enough for Ghoul |
| `ghl_shadows` path | Ghoul | fallback when CSM off | solid (SPEC-411) |
| additive FX | client effects | bloom | behaviour OK; exact material list open |
| terrain fog header | `.trn` | volfog include? | open |
| no `fog*` entities | — | — | confirmed absent in stock |
| fog kind (offset 0) | lump 21 | — | unused in 1.07f (AMEND-016) |
| Ghoul self-illumination / additive | Ghoul materials (as drawn) | bloom emissive | R16.7 |
| SoF dlights (`sofdlight_t`, Ghoul lights) | refdef / `GhoulLightExchange` | per-pixel dlights | solid (SPEC-410/411) |
| effect alpha quads (smoke/dust/blood) | `gl3_fx.c` | soft particles | solid (SPEC-412) |

## 7. Questions for R-team (behaviour only — no code from them)

**SPEC-AMEND-016 approved** on main as `d148439` (G, 2026-10-26). Answers:

- **Q1 / R16.1:** 0x1000 = texture animation only, not glow. No self-lit world surfaces in
  1.07f. Bloom seeds (C design, gatekeeper): SURF_LIGHT + Ghoul high self-illum **as drawn**
  + additive materials/FX + RF_FULLBRIGHT/RF_GLOW. Not 0x1000.
- **Q2 / R16.2:** `_sun*` never read at runtime in 1.07f. Convention recovered from lightmaps
  (yaw/pitch travel direction; `_sun`/`_sun_target` → light→info_null; `_sun_vector`). CSM
  reads keys at load. nycdm4 vector mismatch UNVERIFIED; open items remain in OPEN_QUESTIONS.
- **Q2b / R16.3:** lump 20 type 3 never becomes Ghoul lights; optional sun-colour hint OK.
- **Q3 / R16.4:** no realtime sun shadows. CSM ships ON; when on, disable Ghoul blob/mask
  for CSM casters; avoid double-darkening baked lightmap shadows.
- **Q4 / R16.5:** fog kind unused. Volfog from lump 21 fog regions only.
- **Q5 / R16.6:** terrain fog vs region fog never combined in stock; pick one layer.
- **Q6 / R16.7:** Ghoul P4 self-illumination + additive; follow what is drawn.

Original question list (kept for history):

1. **0x1000 textures:** are screens/monitors meant to be self-lit beyond their lightmap
   (i.e. should they bloom)? Any other non-SURF_LIGHT glow rule in 1.07f?
2. **Sun direction:** exact runtime rule for `_sun_angle` (degrees, pitch/yaw order),
   `_sun_vector`, `_sun` / `_sun_target` → entity origin. Does the renderer ever read
   lump 20 type 3 for lighting, or only the compiler?
3. **CSM vs baked:** any evidence the original had realtime world shadows from the sun,
   or only Ghoul silhouettes + lightmaps? (We assume lightmaps only — confirm.)
4. **Fog volumes:** is kind (offset 0: 0/1/2) ever selected in a code path we missed, or
   truly unused (SPEC-410 says unused in 1.07f)?
5. **Terrain fog vs region fog:** when both exist (`trn1`), which wins for objects and
   for a volumetric layer?
6. **Ghoul self-illuminated materials:** any material flag / IFL that draws fullbright
   pieces that should feed bloom?

C proceeds on the gatekeeper bloom seeds + lump-21 volfog + load-time `_sun*` CSM.
Open R items (nycdm4 sun vector, compiler defaults, key precedence) do not block stubs.

## 8. Per-pixel dynamic lights (owner [pt55u], effort M)

### 8.1 Goal

Replace the "square" dlight spots (dlight sampled at **lightmap resolution**, one value per
16-unit luxel, so a muzzle flash lights a blocky patch) with a smooth per-pixel falloff.
Ship default **ON** after the A/B gate (§8.4). User can still pick Off.

### 8.2 Today

`gl3_dynlight.c` (SPEC-410): per lit face, CPU computes Q2-rule light per **lightmap
sample** with SoF constants into an RGBA16F layer on TMU6 (`omDynLight`); the lightmapped
shaders add it to the static sum before rounding / colour table. Ghoul gets the same
lights through `GhoulLightExchange` with `intensity = radius * gl_dlightintensity` (default
**2.0**, clamped to 4). Yamagi's `uniLights` / `passLightFlags` per-pixel loop already
exists in the shaders but is used only for Quake II maps.

### 8.3 Plan

- `r_om_pdlight 1`: skip `GL3_DynLight_Face` CPU fill for SoF world faces (layer stays 0)
  and instead upload the frame's SoF dlights (≤ 32 nearest/brightest, `r_om_pdlight_max`)
  into the existing `uniLights` UBO and set `passLightFlags` from the faces' dlight bits.
- Shader: reuse the Yamagi per-pixel loop, but with the **SoF falloff** of SPEC-410
  (same radius/intensity maths the CPU layer uses), evaluated at the fragment's world
  position instead of the luxel centre. Light is added **before** colour table and **not**
  multiplied by `gl_modulate`, exactly where `omDynLight` is added now, so the rest of the
  lighting pipeline is unchanged.
- Optional `r_om_pdlight_normal 1`: N·L term using the face normal (Q2 rule has a plane
  distance term only). Default 0 to keep brightness comparable.
- Ghoul models keep their own light path (already per-vertex/per-piece); no change.

### 8.4 Gate: A/B brightness vs `gl_dlightintensity 2.0`

Owner condition: ship only after an A/B against the default lightmap layer at
`gl_dlightintensity 2.0`.

- Harness: fixed demo / `timedemo`-style freeze frames on `dm/nycdm4`, tsr1, kos1 with
  muzzle flash, rocket/explosion and flare dlights; capture `r_om_pdlight 0` vs `1`.
- Metric: mean and peak luminance inside the lit area, and total "energy" (sum over the lit
  region) must match within ±5 % (`r_om_pdlight_scale`, default 1.0, is the tuning knob;
  the tuned value goes into the default before shipping).
- Visual: no blocky edges, no hot spot brighter than the old peak, falloff radius equal.
- Until that table is signed off, the cvar default stays 0 (Off); the menu toggle is an option.

### 8.5 Cvars

| cvar | default | meaning |
|---|---|---|
| `r_om_pdlight` | `1` | 0 = SoF lightmap-grid layer, 1 = per-pixel (default ON since fb1; the A/B gate passed) |
| `r_om_pdlight_max` | `32` | max dlights per frame in the UBO |
| `r_om_pdlight_scale` | `1` | brightness match vs the grid layer (A/B tuning) |
| `r_om_pdlight_normal` | `0` | add N·L term (changes brightness; off for A/B) |

### 8.6 Risks

- Light leaking through thin walls (the grid version had the same issue but blurrier):
  keep the face-mark test (only faces the BSP light walk marked receive it).
- Many lights in MP firefights: cap + sort by contribution; fall back to the CPU layer
  above the cap if needed.

## 9. Soft particles (owner [pt55u], effort M)

### 9.1 Goal

Smoke, dust and blood sprites stop showing hard lines where they cut into walls/floor.
Depth-fade near opaque geometry. Ship default **ON**.

### 9.2 Plug-in point

- SoF smoke/dust/blood are **effect alpha quads / quad chains** drawn through the FX batch
  in `gl3_fx.c` (`DrawAlphaQuad`, `DrawQuadChain`, `GL3_FX_Flush`), not the Yamagi
  `GL3_DrawParticles` points (those are Q2-only). The soft path is a variant of the FX
  shader (the one with `texmode / alphatest / fogmode` uniforms).
- Needs the **sampleable depth texture** from §1 (opaque world + Ghoul depth is final
  before `GL3_FX_SortedPass`).
- Fragment: `fade = clamp((sceneLinearDepth - fragLinearDepth) / r_om_softparticles_dist,
  0, 1)`; multiply alpha (for ALPHA blend) or colour (for ADD blend) by `fade`.
- Which quads get it: blend mode ALPHA or ADD and not alpha-tested (`alphatest` off). That
  covers smoke, dust, blood puffs, sparks; decals and alpha-tested grates/foliage are
  excluded (they must stay hard). `r_om_softparticles_add 0` can exclude additive.
- First-person weapon effects (depth-hacked) skip the fade.

### 9.3 Cvars

| cvar | default | meaning |
|---|---|---|
| `r_om_softparticles` | `0` | master; default OFF |
| `r_om_softparticles_dist` | `12` | fade distance in world units |
| `r_om_softparticles_add` | `1` | also soften additive quads |

### 9.4 Risks

- Thin particles on floors become invisible if `dist` too large; tune per SoF scale.
- Fog interaction: point fog on FX (SPEC-410) stays as is; fade only touches alpha.

## 10. Per-pixel region fog (owner [pt55u], effort: together with volfog)

### 10.1 Goal

SoF fog regions today are an overlay of the region's **boundary faces** (per-vertex
thickness, SPEC-410) or `gl_fogmode 1` linear GL fog on interior faces. Per-pixel fog
computes the same region thickness **per fragment** from the depth buffer, so there are no
per-vertex gradients or seams on big faces. Ship default **ON**.

### 10.2 Plan

- Full-screen pass after the opaque world, before the sorted FX pass, using the depth
  texture from §1. For each pixel: reconstruct world position, intersect the view ray with
  the active fog regions (AABB + planes already in `gl3_fog.c`), compute the **same**
  thickness / opacity function as the overlay (start, range, opacity, colour), blend
  "over".
- When on, the classic overlay passes 1/2 and `gl_fogmode 1` interior fog are **skipped**
  for regions handled per-pixel (no double fog). Translucent FX keep point fog.

### 10.3 Relation to volumetric fog — no double application

Per-pixel region fog and volfog (§3) share one shader module (region intersection +
thickness). Exactly **one** owner of the region term per frame:

| `r_om_volfog` | `r_om_ppfog` | region term comes from | classic overlay |
|---|---|---|---|
| 0 | 0 | classic overlay (authentic) | on |
| 0 | 1 | per-pixel pass | off |
| 1 | 0 | volfog raymarch + classic overlay dimmed (`r_om_volfog_overlaydim`) | dimmed |
| 1 | 1 | volfog raymarch only; ppfog is its depth-exact base term (quality 0 of volfog = ppfog) | off |

So `r_om_ppfog` is effectively "volfog quality 0, analytic, no raymarch". Implement as one
code path with two cvars, not two separate fog systems.

### 10.4 Cvars

| cvar | default | meaning |
|---|---|---|
| `r_om_ppfog` | `0` | master; default OFF (volfog owns region term when both on) |

## 11. SoF Buddy-style overbright (owner [pt55u], effort S)

### 11.1 Goal

An **option** for a brighter "overbright" lightmap look like the SoF Buddy community
patch. **Not authentic** (1.07f has no overbright factor; SPEC-410, and today the GL3
code forces `overbrightbits = 1.0` in `gl3_shaders.c`). Ship default **ON** (max graphics);
menu label must say it is non-original.

### 11.2 Plug-in point

- The lightmapped fragment shaders already have `lmTex.rgb *= overbrightbits;` after the
  dlight add. With `r_om_overbright 1` the uniform becomes `r_om_overbright_scale`
  (default 2.0) instead of the forced 1.0; with 0 it stays 1.0 (no change).
- Clamp before colour table so the SoF colour table still maps the result; optional
  `r_om_overbright_models 1` also scales Ghoul/alias light (`passColor` path) so models
  do not look darker than the world.
- No FBO needed. Works with bloom (bloom reads emissive, §2.4) and with per-pixel dlights.
- Not used for the A/B in §8.4 (must be off during the comparison).

### 11.3 Cvars

| cvar | default | meaning |
|---|---|---|
| `r_om_overbright` | `0` | 0 authentic, 1 SoF Buddy-style; option only, default OFF, menu labels non-original |
| `r_om_overbright_scale` | `2` | lightmap multiplier when on |
| `r_om_overbright_models` | `1` | also brighten model lighting when on |


## 12. Stub vs full

So far: **docs + cvar registration (no shaders, no FBO change)**. Commit `bd8c0c2`
registered bloom / volfog / CSM cvars; `9b82ef8` added pdlight / soft particles / ppfog /
overbright; this follow-up ([pt69u]) flips ship defaults to **ON at high** and raises
already-exposed quality cvars (MSAA 8×, anisotropic 16×, trilinear, `r_farsee 1`).
Visual spikes only after coordinator says stability gate is clear enough, and only on
`gfx-modern` with local commits. **Do not deploy a broken menu redesign** with this work.

## 13. Open questions (C)

- Tonemap operator when leaving RGBA16F (Reinhard vs filmic vs keep SoF gamma only).
- Whether bloom emissive should include warp liquids with SURF_LIGHT (rare).
- Mobile/Android later: these effects default off; GLES3 path shares shaders carefully
  (no geometry shaders; PCF via textureGather if available).
- Menu: strings RU/EN for the toggles (bloom, volfog, CSM, per-pixel dlights, soft
  particles, per-pixel fog, overbright marked "non-original") — hand to menu stream (§14).

## 14. Video menu + redesign (owner [pt69u])

**All modern effect settings must appear in the video menu**, not only as console cvars:

| effect | menu controls |
|---|---|
| bloom | toggle (`r_om_bloom`) + intensity/radius (quality) |
| volumetric fog | toggle (`r_om_volfog`) + quality (`r_om_volfog_quality`) |
| cascaded shadows | toggle (`r_om_csm`) + quality (cascades/size/soft) |
| per-pixel dlights | toggle (`r_om_pdlight`) — expose only after A/B gate |
| soft particles | toggle (`r_om_softparticles`) + fade distance |
| per-pixel region fog | toggle (`r_om_ppfog`) |
| SoF Buddy overbright | toggle (`r_om_overbright`) — label **non-original** |

Also keep/expose the stock quality knobs already in the video page (MSAA, anisotropic,
texture filter / trilinear, detail textures, Ghoul shadows, etc.) at their max defaults.

**Menu redesign:** the current left-edge / stretched 640×480 layout is temporary. Owner
wants the menu **redesigned from scratch**, properly, in the original SoF visual style for
widescreen — not another half-patch. That work belongs to the menu stream (`menu-modern`);
**do not ship a broken redesign** to `D:\Games\OpenMerc` or `OpenMerc-menu-test` until
screenshots at 1080p and 1440p have been checked by whoever reports readiness.

## 15. Implementation status and results (27 Oct 2026)

Branch gfx-modern, worktree om-wt-gfx, tested only in `D:\Games\OpenMerc-gfx-test` (ref_omgl/ref_gl3/ref_gles3 replaced, mode A retail game DLLs).

| effect | cvar | default | state |
|---|---|---|---|
| bloom (emissive only) | `r_om_bloom` | 1 | done |
| volumetric fog in fog regions | `r_om_volfog` | 1 | done, intensity 0.4 |
| cascaded smoothed shadows | `r_om_csm` | 1 | done, active only on maps with a sun |
| per-pixel dlights | `r_om_pdlight` | 1 | done, gate passed; ON since fb1 (cheaper on the GPU, energy within 2.6 %) |
| soft particles | `r_om_softparticles` | 0 | done |
| per-pixel fog regions | `r_om_ppfog` | 0 | done (per-fragment, see 15.2) |
| SoF Buddy-style overbright | `r_om_overbright` | 0 | done |

### 15.1 Measurements

1920x1080 windowed, vsync off, vid_maxfps 999, one instance at normal priority on XEONST (PC shared with other work, so the min-fps column is noisy). fps sits at the 999 cap in every config, so GPU ms (timer query around the 3D view + post) is the number that matters. Log: `openmerc-data/shots/gfx/ft.log`, `fd.log`; `python fps.py <log>`.

| GPU ms | tsr1 | kos1a | irq3ba | ger1a | sud3b |
|---|---|---|---|---|---|
| off | 0.18 | 0.10 | 0.13 | 0.15 | 0.20 |
| bloom | 0.27 | 0.19 | 0.22 | 0.30 | 0.27 |
| volfog | 0.21 | 0.51 | 0.50 | 0.51 | 0.51 |
| csm | 0.50 | 0.31 | 0.44 | 0.49 | 0.20 |
| pdlight | 0.19 | 0.11 | 0.14 | 0.19 | 0.19 |
| soft | 0.22 | 0.14 | 0.18 | 0.22 | 0.24 |
| ppfog | 0.17 | 0.10 | 0.11 | 0.18 | 0.19 |
| overbright | 0.18 | 0.10 | 0.11 | 0.19 | 0.16 |
| def (bloom+volfog+csm) | 0.48 | 0.61 | 0.61 | 0.65 | 0.55 |
| all | 0.49 | 0.63 | 0.63 | 0.66 | 0.53 |

Dlight scene (`r_om_pdlight_test 300`): tsr1 off 0.51 / pdlight 0.17 / def 0.57 / all 0.46 ms; kos1a off 0.30 / pdlight 0.12 / def 0.84 / all 0.92 ms. The luxel-grid path pays for lightmap re-uploads every frame, the per-pixel path does not. kos1a fps dropped to 400-700 (min ~70-170) in all four configs of that run: CPU-side and/or the shared PC, not attributable to one effect.

pdlight energy gate (section 8.4): tsr1 test light 400 +0.2 %, 200 +2.6 %, kos1 400 -1.7 % vs the luxel grid at gl_dlightintensity 2.0 (gate +-5 %). Peak is lower at 200 (110 vs 222): the falloff is smoother, the hot spot is gone.

### 15.2 Deviations from the plan

- ppfog is per-fragment inside the existing overlay pass (same polygons, alpha from the fragment world position against the region planes), not a full-screen pass. No double application with volfog by construction; no half-res mode, so `r_om_ppfog_halfres` was dropped.
- volfog: full-screen pass after the opaque world, position rebuilt from the depth copy; up to N nearest regions (each: AABB slab + up to 5 half-spaces from the region planes), 6/10/16/28 steps by `r_om_volfog_quality`, value noise (`r_om_volfog_noise`), sun shafts from the CSM static cascade (`r_om_volfog_shafts`). The per-vertex overlay is dimmed by `r_om_volfog_overlaydim` (0.85) while volfog is on so the region is not fogged twice. Disabled for gl_fogmode 2/3 and night vision.
- volfog intensity default 0.4 instead of 0.6: in fixed-view A/B (irq3b, kos1, sud3) 0.6 and 0.9 lift the dark corners and flatten contrast; 0.4 keeps the mood. Mean luminance change vs off at 0.4: irq3ba +3.2, kos1a +0.9, sud3b +2.2 (0-255).
- pdlight evaluates the SoF dlight rule (SPEC-410: r = intensity - |d|, dist = max + min/2 along the texture axes, cut at r - 64) per fragment instead of a new falloff; the hard 64 edge that the luxel grid smooths bilinearly gets a 16-texture-unit linear ramp. Not inverse-square on purpose: it must match the retail look.

### 15.3 Test aids (not for players)

- `r_om_fog_regions` - prints the fog regions of the map (AABB, opacity, start/range, flags, colour, planes).
- `r_om_viewtest` - free fixed camera for A/B screenshots: `x_y_z_pitch_yaw` or `r_<region>_<back>` (camera inside region <region>); `_` = blank. Only with deathmatch 0 and coop 0 (SoF single player runs with maxclients 16).
- `r_om_pdlight_test <intensity>` - debug dlight in front of the view.
- harness `test/gfx/gen_gfx.py` + `run_gfx.ps1`: `pre;cmds!map#alias@post;cmds`, configs `name=cvar:value`; every config restores the archived tuning cvars.

### 15.4 Known drawbacks

- Ghoul models and translucent FX are not inside the fog volume (no volfog term on them).
- Fog volumes are AABB + planes, so a loose region (irq3b #0/#15 are huge) leaks fog into space the mapper never fogged.
- Region overlap order is ignored; nearest regions win.
- ppfog sets fog state per polygon and breaks overlay batching.
- nyc1 (17 thin ground slabs, rg 10) could not be judged: the tested fixed views landed in solid/void. Needs a playthrough check before volfog stays default-on there.
- shafts/noise had no measurable effect in the tested indoor views (no sun inside the fog regions).
- volfog has no half-res path: ~0.3-0.4 ms at 1080p on this GPU, more on weak iGPUs.

### Local air trial (`r_om_local_air`, default 0)

GL3 High/Custom only, `dm/nycctf1` without BSP fog regions. A value between 0 and 1
scales six hand-placed volumes in the existing depth-limited fog march: one layer over
the garage apron, two fixed `h_light5` fixtures and three banks of `w_win2` windows.
Negative height flags identify these shapes; regular BSP regions use 0 or 1. The pane
pattern is approximate. The scene depth stops each view ray, not the incident light:
moving characters do not project new shadows into the shafts. The dust reuses the
beam mote shader and its clock, without spawning particles. The effect respects
`r_om_volfog`, `r_om_volfog_intensity`, `gl_fogmode` and `r_om_beams_motes`.
`tests/ENG2/local_air.py --cfg` records the two locations, an unrelated wall and
the return to the original view after disabling the effect.

### Automatic local air (`r_om_air_auto`, default -1)

`-1` follows GL3 High, including saved presets. `0` stays off across preset changes.
`1` enables detection on High and Custom, `2` also logs `OMAIR` bounds and counts
on the first scan. The manual NYC layout wins when enabled. `gl3_air.h` scans
only the static world of a v46 map and caches up to 1024 candidates until map
load or renderer shutdown. It looks for downward emissive lamp faces, axial
window materials, dark low ceilings over selected floors and sky-visible
lanes enclosed across one axis. These are heuristics, not room labels. Split
faces can produce multiple candidates; glass, props and angled panes are skipped.
Static BSP probes limit reach but are not per-pixel light occlusion. Up to eight
nearby volumes share the existing march, using only slots left by BSP regions.
The radial screen pass remains separate. No map edits, new entities or assets.
Use `tests/ENG2/local_air.py --cfg --auto` on `dm/nycctf1` with manual placement
off to check the legacy shapes. For a second fixture look down the `tsr1` underpass at `om_fxview
"2240 2650 -282 4 -90 0 0"`, then walk past the warm light toward the tubes.

`r_om_air_natural -1` (GL3 default) follows High, `0` restores legacy shapes,
`1` also works on Custom. This changes automatic fixtures only. Tubes and
large panels use the distance to a rectangular emitter, with motes seeded across
its face; small bulbs use a soft round source. Strength follows the square root of
clamped BSP emission. Spot/flood names and the separate model beams keep their cones.
The sky pass supplies the scaled mean brightness once per map, even with screen
rays off. Automatic pane shafts fade in from 60 to 120 on the 0–255 scale: a sky
with no samples stays dark. This estimates daylight, not the time of day or the
direction of direct sunlight. The manual NYC trial bypasses these rules.
`tests/ENG2/air_fixtures.py` compares the tsr1 intro and the subway ticket hall
against automatic air off; see its `--help` for capture settings.

`r_om_air_env 1` (default `-1`: GL3 High only) limits automatic ground mist
to dark covered floors whose material name also contains `tunnel` or `sewer`.
This deliberately misses unlabelled tunnels. Shape -8 replaces drifting noise
with a smooth height falloff and fades in at 96–320 units along the view ray.
Automatic fixtures draw 15% of the usual motes in clear air, 60% if the point
halfway below the emitter belongs to a BSP fog region. This does not scale the
light itself. Switching live rebuilds the candidate cache. Manual NYC boxes,
radial fog, model beams and event smoke are independent. For the travel and
reset checks run `tests/ENG2/air_environment.py --help`.

## 16. Owner feedback fb1 (integration 3e3efcb)

- Menu EFFECTS rows set the `r_om_*` cvars live; the renderer reads them per frame, no `vid_restart`.
- `r_om_pdlight` is now ON by default (cheaper on the GPU than the luxel grid, energy within 2.6 %). It is
  meant to look like the SoF grid with smooth pool edges, so it is not a visible "new effect".
- Dynamic lights reach the screen with the owner's exe, DLL and config.cfg on the RX 9070 (tsr1, mode A): a
  muzzle flash raises the mean frame brightness 21.7 -> 56.8. SoF dlights live about 0.1-0.6 s, so they are
  easy to miss. `r_om_dlight_stats 1` prints the frame's dlights (OMDL lines).
- Square shadows: the Ghoul blob (`ghl_shadows 1`) used the SPEC-012 1/2048 cubic texture, which is still
  ~12 % at the quad's edge midpoints, so the blob drew its quad as a trapezoid with hard edges. The texture now
  fades to 0 between radius 24 and 31 texels and is clamped (round, soft blob; centre unchanged).
- With `r_om_csm 1`, the ground blob gives way to the real sun shadow where the ground is in the sun. The
  hand-over now samples the static sun map 3 x 3 (two texels apart) instead of one texel, so the border is soft.
  In shade and on maps without a sun (sud3) the blob stays as the fallback.

## 17. Owner feedback fb2 (integration 8b08614): black squares under corpses

- Cause: the Ghoul ground-shadow textures (blob `g_blobTex`, ghl_shadows 1; mask ring `g_shadowTex[16]`,
  ghl_shadows 2) were created once and their GL names were kept across a renderer restart. Changing the
  video-menu shadow softness runs `vid_restart` (owner's demo: vid_restart at 66 s); in the new context the
  old names belong to other (opaque) textures, so the blob quad darkened its whole rectangle by
  ghl_shadow_darkness: a black square/trapezoid under every body. With ghl_shadows 2 the mask upload went into
  a foreign texture name and could overwrite a world/effect texture (jpn1 light shaft turned black).
  r_om_csm_soft itself was not involved: soft 1 and 2 behave the same until vid_restart.
- Fix: `ReleaseShadowTextures()` (ghoul_draw.cpp) deletes and forgets them from `ReleaseAllTextures()`
  (system method 3, called by the client on every renderer restart while the old context is alive).
- Verified 2560x1440 with the owner's config, int-test binaries vs the fix: jpn1 (moon), kos1 (tunnel),
  tsr1 (subway), irq1a (sun 140): black rectangle after vid_restart before, normal soft blob after.
- "No shadows at soft 2" on jpn1: not a soft-2 bug. jpn1's sun is a moon (`_sun_light 50`, CSM strength
  0.65 x 0.5); r_om_csm_debug shows the streets at the start and all interiors (where the owner fought) get no
  moonlight, so CSM has nothing to darken there and only the Ghoul blob remains (partly hidden under the body).

## 18. fb3: visible character / corpse contact shadows

Owner saw almost no ghoul ground shadow (t105u). Cause was not CSM: on tsr1 (no sun/moon in the static map, debug view all blue) `omCsmGhoulShadowKeep` already returned 1. The blob itself was weak:
the SPEC-012 cubic profile has mean alpha ~0.4 and its dark core sits under the body, and the quad is fitted to the silhouette mask, so little shadow shows outside the model.

Changes:
- Blob texture: full core to r 9 of 32, smoothstep to 0 at r 31 (no visible edge).
- Blob quad (mode 1 only) enlarged about its centre: half-extents max(1.5x, 0.9 x larger half-extent), so thin silhouettes still get a round contact patch.
- `omCsmGhoulShadowKeep`: with replace_ghl the blob is no longer removed in sun; it keeps >= 30% in full sun (scaled by the light-adjusted CSM strength, ~65% under the jpn1 moon), as a soft contact shadow under the CSM caster shadow. Indoors (no static sun) keep stays 1.

Measured (shadows on vs ghl_shadows 0, owner config, 2560x1440): darkened area grows 1.2-2x on tsr1/jpn1/irq1a, core ratio ~0.25-0.35 (darkness .75), mean ~0.7: visible, not black.
Shots: box /workspace/gfx_check/fb3/*_zoom_before_after_off.jpg (before | after | shadows off).

Drawbacks: in sun the 30% blob overlaps the CSM shadow at the feet (slight double darkening); the larger flat quad at ground Z can spill onto an adjacent step or wall base; mode 2 (mask) unchanged.

## 20. fb5: HD texture pack (sofhd2024.pak) and the "black doorway"

Report: release 0.2.0 with sofhd2024.pak (4316 replacement files, same names as retail:
textures/*.m32 and ghoul/*.tga, mostly 4x, some 2x, aspect never changed).

* Cause: world/warp/2D texture coordinates divide by image->width/height, which came from the
  HD m32 header, so every HD wall was stretched 4x (sof04 stone, green door slab).
* Fix (engine common + gl3): FS_ReadOriginalHead() reads the header of the lowest-priority copy
  of a file (retail pak); gl3 uses those dimensions for coords and samples the HD pixels
  (yquake2 r_retexturing logic). Only with r_retexturing != 0. refimport API_VERSION 8 -> 9;
  omgl (SoF import) is unchanged and gets no fix.
* Ghoul skins: upload was capped at 256 (SoF rule); new cvar ghl_om_maxtexsize (2048).
  Visible gain is small: most HD character skins are 512 wide.
* "Door opens onto void / passage shorter": not an areaportal bug. Door *17 (areaportal t1)
  opens and the room beyond renders; the flat dark green "void" in sof03/sof04 is the closed
  door texture stretched 4x.
* Drawbacks: a mod that ships a deliberately different-size replacement keeps the retail scale
  (r_retexturing 0 restores old behaviour); one extra small read per texture load; more VRAM.

## r_om_ssao: ambient occlusion (GTAO)

gl3_post.c, section "r_om_ssao"; called from GL3_RenderView after the sorted pass, before the
light beams and the composite (needs the post path, which r_om_ssao turns on by itself).

* The finished depth is copied (texdepthcopy) and turned into view distance at half resolution
  (R32F). GTAO (Jimenez 2016 / XeGTAO): per pixel 2-4 screen directions rotated by interleaved
  gradient noise, 4-6 steps each way within r_om_ssao_radius world units (falloff over the last
  61.5 %), horizon angles clamped to the hemisphere of the normal rebuilt from depth (smaller
  depth step per axis), cosine-weighted visible arc. Origin moved off the surface by
  0.004 * distance + 0.25 (24-bit depth steps at grazing angles were false occluders); samples
  beyond the view edge take the edge pixel (ignoring them faded the occlusion out towards the
  edges while turning); no distance fade (it made the occlusion build up while walking closer),
  only the far plane (sky) is skipped. Occluders that have left the view still cast nothing:
  that is the screen-space limit (baked occlusion in omlight would cover the static world).
* Two depth-aware 9-tap blurs (RG16F: visibility, distance), then a depth-aware bilinear
  upsample multiplies the scene colour (blend ZERO, SRC_COLOR) of the MSAA framebuffer, or of a
  framebuffer holding only the scene texture without MSAA (the emissive texture is read).
* Left alone: the view weapon (stencil bit 0x80 written while SOF_RF_WEAPONMODEL Ghoul entities
  are drawn, the stencil is now cleared with the depth in GL3_Post_BeginView), the sky and far
  pixels, light sources (visibility -> 1 by the emissive target's brightness x 4).
* Cvars: r_om_ssao 1.5 (exponent of the visibility, 0 = off), r_om_ssao_radius 48,
  r_om_ssao_quality 3 (1: 2x4, 2: 3x5, 3: 4x6 directions x steps), r_om_ssao_full 0 (1 = full
  resolution), r_om_ssao_debug 1 (occlusion only). Not in GLES3 builds.
* Cost (tsr1, 1080p, GTX 1050 Ti, timerefresh): about +1.6 ms at quality 3 (365 -> 230 fps).
* Translucent effects in front of occluded places (smoke in a corner) are darkened with them:
  SoF draws Ghoul models and translucent items in one sorted pass, so there is no point where
  only the opaque view is finished.
* Later additions: temporal accumulation (r_om_ssao_temporal 0.85: the noise rotation moves every frame, a
  half-resolution pass reprojects last frame's result with last frame's projection * view and this view's rigid
  inverse, keeps it where the reprojected distance agrees within 4 % + 1 unit) and multi-bounce (r_om_ssao_bounce
  0.6: Jimenez 2016 polynomial per channel, albedo guessed from a half-resolution copy of the scene colour, its hue
  at a moderate brightness). Cost now about +1.8 ms.

## r_om_ssgi: screen-space indirect light (experimental, off by default)

On GL3 High or Custom, enable SSAO and leave sky exclusion on. In Video → Light choose
Indirect Light (0, 0.5, 1, 1.5). This is a local colour transfer, not a replacement for
baked lighting. It uses the opaque scene before GTAO, smoke and the view weapon. Shaders
and three half-resolution RGBA16F targets are created on demand. Stencil bits 0 and 7
exclude sky portals and the weapon from the source; the AO stencil also protects receivers.
The gather samples 16 directions along a spiral, weights by receiver normal and distance,
and checks two intermediate depths. The previous colour is reprojected, depth-tested and
clamped. A map or target change, skipped view or toggle invalidates history. The existing
AO composite upsamples by depth, limits the gain on lit surfaces and fades it in fog.

`r_om_ssgi_fog 1` (default) subtracts the radial fog pass's premultiplied colour
from the bounce source, keeping extinction. The receiver gain is weighted by its
remaining surface colour so it does not brighten the air at concave folds. This
only runs with SSGI and a composited radial fog pass; `0` restores the old response.
`tests/ENG2/ssgi_fog.py` compares both modes on the snow wall above the sib1 bridge.

Off-screen and hidden surfaces cannot contribute. Thin occluders can fall between samples.
`tests/ENG2/ssgi.py` checks paired views, colour response, stability and the sky control;
use `--fallback` for Low, GLES or SSAO off. Also check `tests/ENG2/barrel_wall.py` with
`r_om_ssgi 1` for flicker across the truck wall. Profile on the target GPU before enabling
by default.

## r_om_hdr: float scene, filmic curve, exposure

gl3_post.c. The scene target is RGBA16F (MSAA renderbuffer too); every wrapped 3D fragment shader clamps its alpha to
0..1 and its colour to 0..64 (an 8-bit target clamped them; out-of-range alpha would break blending).

* Composite: scene (+ bloom) -> linear (pow 2.2, the shaders output display-encoded colour) -> x exposure -> ACES
  filmic fit (Narkowicz) -> saturation r_om_hdr_saturation 1.1 -> pow 1/2.2.
* Exposure: log luminance of the view into 64x64 RG16F (centre-weighted, weight in G), mipmapped to the mean;
  a 1x1 R32F ping-pong eases towards neutral * clamp((r_om_hdr_key / mean)^r_om_hdr_adapt_strength, r_om_hdr_min,
  r_om_hdr_max) at r_om_hdr_adapt per second. neutral = 0.72 / overbright^2.2 (ACES(0.13) ~ 0.18 keeps mid grey).
  Defaults key 0.1, strength 0.35, min 0.7, max 1.6: dark places are lifted a little, the mood stays.
* r_om_hdr_overbright (default 1) scales the lightmaps for headroom above white; above 1 the sky and unlit effects
  get darker by the compensation, so it is off by default. r_om_hdr_debug 1 prints the exposure every 30 frames.
* Off with night vision and r_fullbright. About +0.3 ms (1080p, GTX 1050 Ti).

## r_om_ssr: screen-space reflections, wet ground under the rain

gl3_post.c, section "r_om_ssr"; material side in gl3_shaders.c (omMaterial, omWet, spliced into the lightmapped
world shaders). Called from GL3_RenderView after r_om_ssao, before the rain and the light beams.

* Material target: a third colour attachment (RG8; MSAA renderbuffer + resolve framebuffer), made only while
  r_om_ssr > 0. The fragment wrapper gives every 3D shader an outMaterial output defaulting to (0, 0, 0, a): opaque
  models clear it, translucent surfaces and fog fade it with their alpha. The opaque lightmapped faces write
  reflectivity and roughness x reflectivity (premultiplied, so blending keeps the ratio). Passes that modulate faces
  already drawn (FX blends DST_COLOR: detail/environment textures, marks) are masked off with glColorMaski.
* Reflectivity by GL3_Mat_SurfClass, which now has two more classes: 6 loose ground (sand, dirt, gravel, snow,
  grass, hay, mud: none), 7 liquids (water, slime, blood, tar: 0.4 on floors). Stone/unknown floors 0.13, wood floors
  0.1, scaled 0.3..1 by how smooth the texture is (difference of the texel and the texture at LOD bias 3); metal
  0.16 everywhere, glass 0.45; walls and ceilings of stone and wood none.
* Rain (r_om_rain active, top-down map valid): faces open to the sky (4 taps of the rain occlusion map, the point
  moved 4 units off the face) are wet: floors 0.16, puddles 0.5 from two octaves of value noise (sharp edges),
  roughness 0.3 / 0.03; the diffuse colour is darkened by up to 25 %. r_om_ssr_wet scales it.
* Tracing at half size: position and normal rebuilt from the depth copy (shared with r_om_ssao when it ran), Schlick
  towards grazing angles (at most 3x head-on, less on rough faces), perspective-correct march over the on-screen part
  of the ray (16/24/40 steps by r_om_ssr_quality, quadratic spacing, interleaved-gradient jitter, thickness
  max(4, 1.5 % of the distance) + the step), 5 bisection steps. Colour from the last finished frame: GL3_Post_EndView
  blits the resolved scene to a half-size mipmapped RGBA16F texture, the hit is reprojected with last frame's
  projection * view (no copy of the unfinished view: that copy cost about 0.8 ms with MSAA). LOD from roughness x
  the way to the hit. Fades at the screen edges, at r_om_ssr_dist, for rays coming back at the eye.
* Composite at full size over pixels whose full-size material is reflective, premultiplied (ONE,
  ONE_MINUS_SRC_ALPHA): mirrors (reflectivity >= 0.45) replace the scene by the reflection, dry floors and metal
  mostly add it (a dark wall reflected in a floor must not darken the lightmapped floor; a lamp makes it shine).
  Mirror rays that hit nothing take the blurred colour where they leave the view (puddles were dark stains).
* Cvars: r_om_ssr 1 (strength, 0 = off and no material target), r_om_ssr_wet 1, r_om_ssr_dist 1500,
  r_om_ssr_quality 2, r_om_ssr_debug 1 (reflection weight), 2 (material target: red reflectivity x 3, green
  roughness). Not in GLES3 builds (the shaders still declare the output).
* Cost (arm1 street in the rain, 1080p, MSAA 2x, GTX 1050 Ti, r_om_gputime): about +1.8 ms (5.5 -> 7.3 ms):
  0.6 the world shaders and the extra target, 0.6 tracing, the rest resolves, apply and the colour of the frame.
* Screen-space limits: what is not on screen is not reflected; Ghoul models (cars) write no reflectivity.
* Follow-up (owner: "floors differ: wet catacombs in kos1, metal, mirrors"; "sort the textures that can shine on the
  fly"): GL3_Mat_SurfClass first looks at the texture's file name once per image (gl3image_t.omgloss) - SoF names
  are telling - and adds classes 8 polished stone (marbl, bathroom, pooltile, lobby_floor, _tile ...), 9 polished metal
  (brushed, chrome, metal_clean, metal_smooth, _sink), 10 rusty/dirty metal, 11 mirror (with material 37), 12 damp
  stone (sewer, mildew, gutter, wet, drain); "water" overrides the material (kos1 water4b is "mud"). Damp faces are
  wet without rain (r_om_ssr_damp 1): floors with puddles, walls glisten.
* Lamp glints (r_om_ssr_glint 1): the four nearest map lights (lump 20, gl3_lamps.c) give a normalised Blinn-Phong
  highlight on reflective faces, sharpness from the roughness, Fresnel from the reflectivity, gated by the lightmap
  (no shadows). Cost on kos1 (almost everything damp): +0.36 ms; r_om_ssr total there about 2.1 ms.
* Rain detection fix: "rain" must start a word ("gb_rain", "CityTrafficRainy"); "train"/"drain" had switched the rain
  on in tsr1, tsr2, trn1, kos1, nyc2, sud1, ger1 (drops on ceilings). Same rule in fx_system.c (it also dropped the
  gore effect environ/bloodrain). Splash rings take the highest occlusion height under the ring and skip uneven
  ground (a ring under a recessed ceiling panel showed in an arm1 room); drops are open only within 1 unit.
  Lightning: the openness walk goes on to ~520 units along the light through the top-down map as a height field.
* Mirrors are not real yet: screen space cannot show what is behind the eye; they need a planar reflection pass.
* Follow-up 2 (owner: "seams between textures are visible, balance it so it looks natural"): the material target
  is RGBA8 (reflectivity, x roughness, wetness, light = lightmap luminance in alpha; opaque world faces are drawn
  without blending). A half-size pass smooths it over r_om_ssr_smooth (32) world units, horizontal then vertical,
  9 taps, only between samples on the plane of the centre pixel (floor with floor, never the wall or a character),
  radius at most 8 % of the view. The trace and the apply read the smoothed material. Wet darkening and the lamp
  glints moved from the world shaders into the apply pass, so they fade across seams too; the apply upsamples the
  half-size targets depth-aware (no halo on a character in front of a shiny floor). Glints: eight nearest lamps
  (four cut off the wall lights of kos1), scaled by the light the face receives (lightmap luminance x 1.6) instead
  of an on/off gate, capped lower: soft sheens instead of spotlight blobs on tiles. Cost on kos1: about 3.0 ms in all
  (glints 0.5).
* Follow-up 3 (owner: "stripes in the reflection on the floor", kos1 channel): the march refines every crossing
  behind the depth before judging the thickness (coarse far steps that jumped deep behind a wall were misses: rows of
  hit and missed bands); mirrors fade a hit into the colour a miss takes instead of to nothing; the reflections are
  accumulated over frames (r_om_ssr_temporal 0.85: last frame's result at the surface point, reprojected, clamped to
  this frame's 3x3 range); smooth level faces ripple a little (r_om_ssr_ripple 1, animated by world position), and
  liquids/puddles are a bit rougher, so the arch ribs over the water reflect softly instead of as sharp lines.
  NaN guards: normals from a degenerate depth neighbourhood, NaN/Inf dropped in every r_om_ssr pass and in the HDR
  luminance (a NaN fed back through the last frame's colour and spread as black blotches).
* Follow-up 4 (owner: "everything shines the same; less shine on walls, floors as they are"): outside mirrors and glass, walls get 0.3 of their class reflectivity, ceilings 0.15 (blended by the floor factor); damp walls 0.04 instead of 0.12. Floors unchanged.

### Surface relief (`r_om_microdetail`)

Desktop GL3, High or preset 0, `gl_detailtexturing 1`, per-pixel lights with `r_om_dlight_model 1`.
Set `r_om_microdetail 0` to keep the original surface. Low, Medium, Minimal, GLES, worldlite, fullbright,
night vision and hardware with fewer than 20 fragment texture units keep the original look.

* The opaque world shader samples one mipmapped array (unit 19). `gl3_material.c` builds four periodic
  256×256 tiles locally: pores in concrete, chipped brick, asphalt aggregate and fine scratches on metal.
  The material class, SoF surface type and texture name select the finish. World coordinates projected on
  the dominant plane keep the pattern continuous across coplanar BSP cuts. No extra draw pass or game data.
* RG perturbs the normal for dynamic lights and baked highlights, B varies roughness, A adds cavity shading.
  With `r_om_microdetail_range 1`, relief fades between 192 and 640 world units. Original detail contrast
  returns between 96 and 320. Metal keeps its scratch pattern with mip contrast compensation. Matte surfaces
  get larger grains and stronger diffuse shading even without a point light. Set the range switch to 0 for
  the old shading and 60–164 fade. The geometric normal still drives shadows, wetness and reflection eligibility.
* `r_om_metal_sheen 1` adds a broad view-dependent highlight to opaque static map metal, including chrome,
  tanks, pipes and vents. The surface type and finish must both match; rust gets a weaker highlight.
  The world shader reuses the filtered slopes and grain before lighting, without another texture or pass.
  This approximates an environment highlight, not a reflection of the scene. It fades over 170–465 units
  within the relief range. Set it to 0 to keep the previous scratches. Models and moving brushes are unchanged.
* `tests/ENG2/microdetail.py` compares paired captures on `dm/nycctf1` with and without a point light;
  use `--fallback` for the original path. The test checks local contrast separately from mean brightness.
  `tests/ENG2/microdetail_walk.py` compares the approach to the truck and brick wall without a test light.
  `tests/ENG2/metal_sheen.py` checks four metal finishes and two matte controls; `--glide` compares
  the highlight on and off through a lateral camera move.

### Optional masonry maps (`r_om_masonry`)

The default `-1` selects `2` on GL3 High and `0` elsewhere. Explicit saved values take precedence.
`r_om_room_finish` and `r_om_finish_maps` also default to `-1` (enabled on GL3 High only).
The separate `base/materials/finish.omf` supplies normal and roughness detail for wood and metal
(ambientCG Wood049 and Metal038, CC0), not a reflection of the scene. On High, `r_om_upholstery`,
`r_om_cloth`, `r_om_cloth_folds` and `r_om_cloth_soft` default to `1` for tagged model surfaces.

The Linux build generates `base/om_materials.pak` and packages it under `openmerc/`.
To build it separately, run `python3 tools/masonry.py /path/to/openMERC/base/om_materials.pak` before launch.
The generator uses no game files. It builds three repeating profiles for `subway/3_redbrick`,
`armory/3_redbrick`, `armory/3_cobble` and `bosnia/1_3_cobbledark` (the brick profile is shared).
The layout is approximate. Exact matches on stone take priority over the adaptive profiles.

* Requires the microdetail path above. `0` or a missing pack keeps the old look. `1` adds
  UV-space normals, roughness and cavity shading. `2` also offsets colour and detail UVs. No
  displaced geometry, lightmap shift, separate AO map or self-shadow pass.
* `r_om_masonry_all 1` (default) adds brick and blocks, paving and coarse ground, sand and snow
  (tags 33–35, not array layers). `MasonryKind` checks the texture name and material class.
  Upward ground faces can also qualify by footstep material. Check `r_om_material` at the crosshair.
  The shader estimates slopes from four neighbours and a bounded single parallax step from local
  contrast against mip 3. No derived images are stored. Packed maps use up to eight steps instead.
  With `r_om_microdetail_range` enabled, relief fades over 160–480 units and parallax over 96–216.
  `r_om_masonry_all 0` limits relief to packed maps and restores the short fades (80–164 and 64–128).
* `r_om_facades 1` also treats selected building names (e.g. subway grocery and market walls)
  as brick. The cached facade tag resolves to brick or none per draw, without a map reload.
* `r_om_brick_courses 1` (default within masonry) projects a common 96-unit repeat onto vertical 64×64
  `subway/2_oldceiling1ab` and `2_oldceiling1ab2` walls on `dm/nycctf1` only. Profile 42
  estimates staggered mortar from the pattern, not brightness. With the usual facade,
  soft brick and joint settings enabled it fades back to the original UVs at distance
  and grazing angles. `tests/ENG2/nyc_brick.py` measures the cut at z=96 on two walls.
* `r_om_metal_relief 1` uses both impact type and finish to select opaque metal (40). Four
  filtered neighbours give shallow slopes on seams and rivets; low contrast reduces the response.
  This is an estimate from colour, not a mask for painted markings. `r_om_metal_sheen` still
  controls the highlight separately. Set both new relief switches to 0 for the old selection.
  `tests/ENG2/masonry_facades.py` compares walks and a light pulse on five maps.
* `r_om_mineral 1` (within `r_om_masonry_all`) uses filtered four-neighbour slopes on concrete,
  cement and stucco (38), and a deeper profile on tunnel and dungeon stone (39). Wet surfaces
  soften the normal used by point lights without flattening the diffuse shading. `0` restores
  the previous material selection. `tests/ENG2/masonry_mineral.py` covers tsr1, kos1 and ger1.
* `r_om_joints 1` (default within relief) bevels regular subway grout in UV space (tags 36–37,
  8 or 16 texels per tile). The grid fades as the projected tiles shrink. On soft brick it smooths
  across three neighbouring samples along each edge before estimating slopes, or filters the packed
  normal on authored brick. Micro tag 13 replaces triplanar grain and reduces the detail overlay.
  `0` restores flat tiles and the previous four-neighbour brick filter. `tests/ENG2/masonry_joints.py`
  checks the tsr1 walk and light pulse and measures grain on the rendered red brick.
* `r_om_brick_soft 1` filters brick relief, not the base colour. Adaptive brick samples height from
  mip 1 or coarser. Packed brick uses filtered normals and less parallax.
  `0` restores the harder response. Ground and cobbles keep their original profiles.
  `tests/ENG2/masonry_kos.py` checks the bottom, middle and top sewer courses on `kos1` under
  a light pulse and compares added high-frequency contrast on the neighbouring brick.
* `materials/masonry.omr`: `OMR1`, one byte for the layer count (1–32), then all zero-padded
  64-byte keys followed by the 256×256 RGBA8 tiles (normal XY, height, roughness) in key order.
  `tests/ENG2/masonry_pack.py` checks the pack; `tests/ENG2/masonry.py` compares matched walks
  and a point light fading in and out in modes 0, 1 and 2. `tests/ENG2/masonry_all.py` exercises
  the adaptive profiles, wood and metal controls, and the fallback paths.

### Edge lighting (r_om_bevel, GL3 High and Custom)

At map load, `gl3_smooth.c` matches opposite windings of shared edges on opaque, axis-aligned
world faces before normal smoothing. A side qualifies only if all its segments meet outward-facing
perpendicular neighbours. Missing neighbours, flat splits and inside corners do not qualify. Four
bytes per brush vertex encode distances to eligible sides; decode before interpolation. No extra
pass, texture, subdivision or collision change. Moving brushes and models are not bevelled.

The opaque world shader bends the lighting normal within 3 units of the edge and fades the
curve over 260–680 units. Only baked light drives the broad highlight. Dynamic lights use
the bent normal without multiplying that highlight. `r_om_bevel_wide 0` restores the narrow
1.4-unit profile with its 160–500 unit fade. This uses the enhanced world
shader variant (per-pixel lighting model 1), independently of the detail texture switch. Low,
Medium, Minimal and GLES keep the original lighting. Toggle live with `r_om_bevel 0/1`.
`tests/ENG2/bevel.py` checks the truck lip and vertical edge against a coplanar split and an inside
corner on `dm/nycctf1`; `--wide` checks the ambient band width, `--walk` a moving camera
and `--fallback` the unchanged paths.

### Materials (gl3_material.c, materials/om_materials.txt)

Owner: floors that cannot reflect did (unknown stone floors got 0.13 by default), "sort the textures carefully",
dark parts of concrete and brick must not reflect, a flexible per-material setting; FPS drops.

* Inventory of the 3401 world textures of all maps (scratchpad tooling, not shipped): area on floors/walls/ceilings,
  SoF surface material, the artist's detail texture and the share of rust colours. Two artist hints proved telling:
  the detail texture name (d_stonerough, d_stonecracked, d_stucco, d_metalrough, d_metalsmooth, d_woodsmooth, d_tile
  ...) and an environment map as detail (574 textures, mostly metal objects, glass, signs). Sorted offline from name
  words, material, detail and rust share, checked on contact sheets per class (marbfloor was missed by "marbl", metal
  "clean"/"tile" panels were tiles, shelves with goods were furniture, castle/woodfloor1 has a d_metalribbed detail).
* Classes (fixed numbers, the shader indexes two vec4 arrays): 0 unknown, 1 stone (concrete, brick, asphalt, plaster:
  matte), 2 wood (raw), 3 metal (painted/plain, 0.07), 4 glass, 5 picture, 6 ground, 7 liquid, 8 polished (marble,
  0.28), 9 chrome, 10 rusty (matte), 11 mirror, 12 damp (wet without rain), 13 smoothcon (cement slab, garage floors,
  0.04), 14 varnish (0.10), 15 tiles (0.15), 16 ice, 17 fabric (never puddles), 18 plastic, 19 sky; up to 4 more.
  Per class: floor reflectivity, roughness, wall and ceiling factors, gloss map weight, stain weight, natural
  dampness, rain water held (soak: under 0.5 no puddles, 0 only darkens). The default is matte now: of the floor
  area only polished, tiles, varnish, smoothcon, metal, chrome, ice and liquids reflect dry (about 17 %).
* The table: "class" lines, then "tex <texture> <class>" for every texture ('*' patterns allowed, later lines win).
  A loose copy in the game folder overrides the pak; r_om_materials_reload re-reads it in the game; r_om_material
  prints the face under the crosshair (texture, SoF material, detail, rust share, class and its values, table or
  rules). Textures missing from the table (mods) go through the same rules in short (MatFallback).
* Material map per world texture, made when it loads (GL_TEXTURE14, RGBA8, at most 256 wide, mipmapped): R gloss -
  texels darker than their wide (1/16 texture) and narrow (1/48) surroundings by more than their local spread
  (grout, cracks, grime blotches) and gritty patches (fine change above the texture mean) are dull, normalised so
  the cleanest 15 % keep the class value; G height from the relative brightness (rain water gathers in grout and
  cracks first); B rust/dirt colours (red > green > blue, saturated). The shader: reflectivity x smoothstep(0.08,
  0.55, gloss), roughness + 0.45 x (1 - gloss); stains weigh by class (metal fully, rusty and ground not).
* Mirror replacement only for class 11 (classes above 11 would have matched the old "< -10.5" test).

### Frame time (owner: "strong FPS drops")

* r_om_gputime 2: GPU (timestamp queries) and CPU time of each part of the frame (GL3_Post_ProfMark), mean and worst
  over 200 frames ("OMPROF"), frames over twice the running mean ("OMSPIKE") and whole frames over twice the mean
  including the game ("OMHITCH"). Toured 11 maps at 1080p, MSAA 2x, GTX 1050 Ti while turning and walking.
* Volumetric fog was the heaviest: 4.6 ms mean, 9.3 worst on ger1, up to 6-7 ms on nyc1/kos2. r_om_volfog_half 1:
  marched at half size into an RGBA16F target and brought up depth-aware (four taps weighted by depth agreement, the
  nearest in depth when none agrees; it also fades the material target now). ger1 4.6 -> 1.6 ms, nyc1 2.5 -> 1.5,
  kos2 1.2 -> 0.7; mean difference to the full-size march 0.4-0.6 / 255. Its program is compiled at map load
  (GL3_Post_MapLoad): compiling it when the first fog came into view stalled kos1 for 50 ms.
* SSR: the matte default removes most traced pixels; tracing only from reflectivity 0.015 up, half the steps on
  rough faces, a checkerboard of traced pixels alternating per frame filled by the temporal pass (r_om_ssr_checker
  1), five smoothing taps instead of nine (matte, dry pixels skipped), the apply pass leaves untouched pixels at once
  and computes lamp glints from reflectivity 0.06 (tiled walls cost 1 ms of glints at full size). tsr1 3.5 -> 2.2 ms,
  sud1 3.1 -> 0.5, kos2 1.5 -> 0.5, jpn1 2.5 -> 1.1; ger1 rose 1.8 -> 2.5 (its marble floors are polished now).
* SSR stability (2026-11-02, owner: "SSR keeps noising in stripes, edges flicker, tears at grazing angles"): the
  trace's normal, rebuilt from the half-size depth, wobbled at grazing angles and each wobble moved the reflection
  (jagged torn rows on the jpn2 office floor in motion). A normal within ~10 degrees of a world axis is now that axis
  (map faces are level or upright). r_om_ssr_checker defaults to 0: the filled half zipped along reflection edges.
  A/B in motion at omsetpos -930 948 -1205 -336 4 (jpn2, `omfire officelt`): straight, steady reflections.
  The apply pass blurs the reflections by as much as the trace resolution is reduced (owner: "50 % less resolution,
  50 % blur"): 3x3 depth-weighted taps one trace pixel apart at half size, none at full size; the stair edges of the
  upsampling are gone, nothing bleeds onto the objects standing on the floor.
* SSR replaces the old shine (2026-11-02, owner): with r_om_ssr on, the environment-map detail pass is skipped on
  world faces that SSR reflects (>= 0.045, gl3_detail.c via GL3_Mat_SurfReflect), and liquids lose their
  sphere-mapped second pass. Faces with an environment detail texture reflect at least like gloss plastic (enamel
  signs, news stands, jpn2 tech walls); screens and pictures (SoF materials 32/38/39/40) stay flat and keep the old
  shine, and so do Ghoul models (no SSR on them). tsr1 omsetpos 960 832 -195 180 0: the poster's white env sheen gives
  way to a faint reflection of the opposite wall.
* Lightning leaks closed (2026-11-02, owner: "lightning leaks in the corners"). r_om_lightning_test (test aid):
  1 keeps the last strike's light on, 2 shows only the direct term (red), 3 only the light from above (green); with
  r_om_lightning_rate 50 for a strike at once. Found on jpn2 (lobby -740 1678 -1115, conference room 323 968 -1131,
  office -930 948 -1205): (a) direct: 3 units of normal offset + up to 5 units of depth bias lit every face within
  ~7 units under a ceiling, and PCF taps that fell behind a map's outer wall (no face there) saw open sky - now about
  a unit of offset and bias (1.5 at most) and lit only when all nine taps see the channel; (b) from above: the
  top-down texel a wall runs through holds the street on its other side - wall points move 1.5 texels into their room,
  the nearest occluder of 3x3 texels decides, walls only where nothing is over them (the slope tolerance is for ground
  and roofs). Indoors nothing is lit now; arm1 omsetpos -288 -48 200 90 10 keeps the lit courtyard with its shadows.
* Metal reflects visibly: class metal 0.14 on floors, walls x0.6 (was 0.07 and x0.3, about 0.02 on walls: nothing to
  see, and the env shine stayed); rusty metal stays matte.
* Open: CPU hitches of 20-45 ms a few times a minute (sud1, arm1) inside the Ghoul library while it evaluates prop
  instances (SOF_RF_GHOUL without shadows) in Ghl_Bounds / DrawLevel / Shadow - not GL submission (0 ms), not chunk
  decoding (never over 2 ms, a 64 MiB chunk cache changed nothing), not texture uploads, not CSM, tessellation,
  Ghoul shadows, texture stacking or the light method.
* Hitches found and closed (2026-11-03, owner: "there are drops"). The perf tour (turn in place, walk; arm1, sud1,
  jpn2, nyc1, tsr1, ger1) showed 29-42 ms frames of two kinds:
  - the first lightning strike of a map: the sky mask (sky images read back to the CPU, WXSkyMask), the extra caster
    geometry and the strike's 2048 shadow target were all made then (arm1 "weather" 27 ms CPU, jpn2 "setup" 30 ms).
    They are made at the first frame of a stormy map now;
  - a prop's first draw: timing each Ghoul instance draw (a temporary OMGHLSLOW print) named them - the caged lamp
    23-26 ms, the burning barrel 20, the alley lamp 10, all in DrawLevel. Object preparation decoded the textures
    but uploaded them (the mip chain built on the CPU) at their first bind; a client or menu object uploads them in
    Prepare now (map load). The earlier "not texture uploads" was measured with the original textures, not HD ones.
  After both: no frame over twice the mean on nyc1, arm1, tsr1, jpn2 (two strikes).

* Windows (owner: "SSR on houses does not find the window edges, the whole window reflects with sill and frame",
  tsr1 intro): even surface material 37 is mostly a painted facade (brick, frame, sill, curtains around the glass).
  The material map got an A channel, the panes: texels with no strong step to a neighbour within one texel, little
  detail in their 3x3 window and no red-brown (brick, wooden frame) texel next to them, softened by one texel;
  measured at most 128 wide so HD replacements get the same mask. The glass class (detail weight 1) shines only
  there. Frames, bars, sills and walls are matte now; panes behind curtains or heavy cracks mostly stay matte too.
### Mirrors in motion, coronas (owner: "mirrors vanish when moving"; "turn the coronas off, use the new technology")

* Mirrors: one plane per frame, the plane of the nearest mirror face. In the tsr1 restroom a step towards the side wall
  made its mirror the nearest and the three mirrors over the sinks went blank. Now up to two planes per frame
  (textures on units 13 and 15, one shared depth buffer), chosen by the share of last frame's view their faces took
  (area x facing / distance^2, summed per plane); a plane drawn last frame keeps its place unless another scores
  1.5 times more. Verified strafing in the restroom: both walls keep their images in every frame.
* r_om_coronas 0 (default): the painted halos of the Ghoul lamps (textures named glow*: comskin/glow1, glow3,
  lamp_hang/glow_spike, military_door_outside/glow - 22 lamp models, also the police car siren) are marked by the
  Ghoul system (OM_BEAM_HINT param 2, ghoul_texture.cpp) and drawn into the bloom source only (scene colour and
  material masked): the bloom makes the halo. Without bloom (and on GLES) they are not drawn. 1 = the original sprites.

## r_om_look: colour grading (gl3_look.c, looks/om_looks.txt)

Owner: "gamma and colour filter: the atmosphere of The Darkness - gloom"; "do it properly, take the existing colour
correction away and put ours in its place".

* Before: SoF's colour table (vid_gamma, vid_brightness, vid_contrast; SPEC-413 §9) baked into every texture and
  lightmap at load, in 8 bits (banding, restart per change), then r_om_hdr's exposure, shoulder, saturation and
  shadow gamma. Now (r_om_look 1) the table is neutral (0, 0.5, 0.5) and the composite pass grades the linear scene
  in float as a film camera (2026-11-10, the MGS5 / Fox Engine way, replacing the "Gloom" looks): auto exposure ->
  grade exposure + r_om_hdr_brightness + menu brightness (+0.3 EV per 0.1 above 0.5) -> white balance (luminance
  kept) -> saturation (r_om_hdr_saturation x grade) -> contrast around mid grey -> ACES RRT+ODT (Hill's fit, input
  x1.4619 so mid grey 0.18 stays 0.18) -> menu gamma (v^(1-g)) and contrast (SoF's S power k) as the table had them
  -> brightness lift of lit dark tones -> optional LUT (strip N*N x N, looks/neutral_lut.png to grade in an editor)
  -> vignette, film grain stronger in the dark, dither.
* r_om_camera 0..1 (menu Colour: Film Camera) blends from the plain picture (the shoulder curve, original mid tones)
  to the camera. Grades per map from looks/om_looks.txt ("grade <name> <ev> <temperature> <tint> <saturation>
  <contrast> <vignette> <grain> [lut]" and "map" lines, '*' patterns, loose copy overrides the pak,
  r_om_looks_reload), r_om_look_preset forces one. Grades: standard (default), city (tsr, nyc, arm, tut, trn),
  kosovo, desert (sud, irq), siberia, castle (ger), japan (jpn). Removed with it: r_om_look_strength (Gloom), the
  split toning and toe/shoulder looks, the "adapt" share, r_om_hdr_curve and the Narkowicz ACES of the r_om_look 0
  path (that path keeps the shoulder). r_om_look 0 brings the old table and HDR grade back (renderer restart).

### Soft tones (`r_om_softtone`, GL3 High and Custom)

With the modern grade active, `1` lifts dark tones without raising black and rolls off highlights
by scaling linear RGB together. `2` uses a stronger curve. `0` keeps the old composite.
The default `-1` selects `1` on High and `0` elsewhere.
Four neighbouring samples in the same view preserve fine contrast before motion blur. Spatial
dither replaces the animated one-level dither; film grain and the menu gamma controls still apply.
No extra pass or history. `tests/ENG2/softtone.py` compares a light sweep on `arm1` in modes 0/1/2;
use `--fallback` on Low, GLES or Custom with `r_om_look 0` set before launch.

### Shadow colour (`r_om_shadow_chroma`, GL3 High and Custom)

In `Grade`, after the menu controls and before the LUT, mix display RGB toward its Rec. 709
luma. The archived strength (0–1, default `-1`: on for High only) scales with the Film Camera blend. The mix peaks
at 45% below 0.12 and falls smoothly to zero at 0.62, using the **brightest channel** so a
bright red signal is not mistaken for a shadow. No history, additional samples or passes.
`tests/ENG2/shadow_chroma.py` checks shadow colour, luma, lamps and reset on a moving `tsr1`
camera. Compare 0 and 1 with `--fallback` on Low, GLES or with `r_om_camera 0`.

## r_om_probes: reflection probes behind SSR (gl3_post.c)

* Local cube maps (Fox Engine): made lazily around the eye - a 256 x 256 x 128 cell without a probe gets one at its
  centre (the eye's height; the eye when that is solid), 128 px R11G11B10F, one face per frame, world and brush
  entities from the probe's own PVS, held back up to 30 frames while dynamic lights burn. 16 kept, the farthest is
  reused. The box for the parallax correction: 8-unit steps along the six axes until solid (up to 4096).
* The SSR trace binds the four ready probes nearest to the eye (units 24..27) and blends them per pixel by how far
  the point is inside each box (fade over 96 units outside). Rays that leave the view, turn to the eye or reach the
  sky read the probes; hits fade into them at the screen edges instead of to nothing (a mirrored lamp no longer
  vanishes when it leaves the screen). Roughness picks the mip (1 + 5 x roughness). Off in GLES builds for now.

### Characters in mirrors

* The mirror passes draw the Ghoul models too (characters, props and the player's whole body; not the view weapon),
  with the winding turned round (glFrontFace CW); in a mirror image there are no ground shadows, no sun/beam casters
  and no second painted light cone (gl3_ghoul_mirror). Verified in the tsr1 restroom: the player stands in the middle
  mirror.

## Water reflections, anti-aircraft fire, distant storm

* Liquids (gl3_liquid.c, drawn with the FX shader) write the material target through the new FX uniform omFxMat
  (reflectivity 0.5, roughness 0.05); a translucent liquid writes its depth while r_om_ssr is on, so the trace starts
  at its surface. Mirror-like faces (reflectivity >= 0.2) also reflect the sky where the ray reaches it.
  r_om_ssr_debug 4 shows the reflected colour.
* r_om_aa 1 (strength, 0 = off) on the maps of r_om_aa_maps ("kos1 kos2 kos3"): 5..7 guns 4500..8000 units around the
  player (placed again after he has gone 5000 units) fire bursts of tracers into the sky - per gun its own rhythm,
  sweep and colour (orange, red, green), rounds climbing at 2300 u/s and bending down, 18 % ending in a flak burst
  (a growing, fading ball). One draw of 6 x 40 x 8 vertices from gl_VertexID, additive into the scene and the
  emissive target (bloom), the world in front hides them by depth.
* r_om_storm_maps ("trn1"): lightning without rain - bolts 6500..8000 units away, low over the horizon, the sky not
  darkened, the world lit at a third of the rain strength; thunder as with the rain.
* r_om_mirror 1 (gl3_post.c section "r_om_mirror"): planar mirrors. World faces of gloss class 11 note their plane
  while drawn (gl3_surf.c GL3_DrawGLPoly); the nearest one facing the eye is used in the next frame: before the world
  of the view, the world is drawn again from the eye mirrored in that plane (view x reflection matrix, culling
  flipped, Lengyel oblique near plane 0.5 units in front of the glass, the real eye's PVS, the walk's queues for the
  sorted and fog passes dropped afterwards) into a window-sized RGBA16F texture (unit 13). The lightmapped shaders
  replace faces on that plane by the texture at gl_FragCoord (92 %) and write no SSR material there. World only - no
  models or effects in the mirror yet; mirrors on other planes keep SSR. Cost (tsr1 restroom, 1080p): +0.7 ms.

## Snow and the war around kos

* r_om_snow 1 (density) on r_om_snow_maps ("sib1 sib2 sib3"; the maps have only wind sounds, no snow effect):
  14000 flakes in world-fixed cells wrapped around the eye (900 x 700 units), falling 50..90 u/s, each swaying, all
  carried by a wind whose drift is integrated on the CPU (a slow-turning breeze with gusts up to ~175 u/s); only above
  the first surface of the rain's top-down map, so none indoors or under overhangs. Soft round sprites lit by the
  light probe at the eye (never below 0.65). Flake hashing uses an integer hash: the sin() hash of the rain repeats for
  high particle numbers on the GPU and made columns of flakes.
* r_om_war 1 (rate) on the r_om_aa_maps: a distant explosion every 3..9 s 4500..8500 units away (a fireball that
  swells and cools, additive into the scene and bloom; the sky tinted orange for a moment); three or four fires on
  the horizon (flickering glows) with smoke columns (an upright quad turned to the eye, widening and bent by the wind,
  domain-warped fractal noise rolling upwards, the foot lit by the fire); ash drifting down (the snow pass, dark grey,
  sparse). Each explosion is reported in r_om_war_boom ("number distance"); the client (cl_view.c CL_WarBoom_Frame)
  synthesises three booms once (sound/om/boom0..2.wav: a low thump falling in pitch and a short rumble) and plays
  them after distance / 1200 s from a queue (explosions come more often than the sound takes).
* Cost: sib1 snow and kos2 war each under 0.3 ms (1080p, GTX 1050 Ti).
* Snow follow-up (owner: "it hits you in the face, it must be fine particles", "and into the distance"): flakes are 0.5..1 units, kept between 0.8 and 1.6 pixels on the screen, none closer than ~45..110 units; three layers in depth, each fading in where the nearer one ends (box 700 / 1800 / 3600 units, 12000 / 16000 / 14000 flakes), so the fall reaches into the fog.

## jpn2 thunderstorm, rain drops, lightning light (owner: "rain with a thunderstorm on jpn2, not over the skyscrapers, Crysis-3-like drops, no light leaks, strictly physical, remove the old flashes")

* r_om_rain_maps ("jpn2"): rain and lightning on maps whose data has none (WX.forced). The sky is left as it is (no
  darkening, no sky flash: the old whole-sky flash, the fullscreen flash pass and its uniforms are removed).
* Drops: two layers around the eye (near and dense 40..500 units, far and thin 380..1200; nothing reaches the distant
  towers). Each streak is round across (thick in the middle), with a head and a thinning tail, fades over 24 units
  where it meets the world (depth copy), refracts the last frame's colour shifted across the streak and takes the
  light of its surroundings from a blurred level of that colour (bright by the neon, nearly invisible in the dark).
  Without r_om_ssr (no last-frame colour) the drops fall back to their tint.
* Lightning light: the channel is kilometres away, so its light arrives in parallel. Per strike one orthographic
  shadow map (2048², 4096 units around the eye, static world and brush entities, about 1 ms) along the direction to the
  channel; the world shaders add N.L x a 3x3 PCF test of that map, plus 0.22 of a strictly top-down sky term (the
  rain's occlusion map at the point; the old sideways openness walk leaked light under roofs). Unit 9 (shared with the
  beam array, never at the same time).
* Where the bolt is drawn: only over pixels of the sky box (linear depth beyond 30000; the box is at 37800), depth test
  off, so no tower of the map is ever crossed. jpn2 paints the whole street beyond the map on its sky box (tok2, towers
  up to 40..70 degrees), so a sky mask is built once per map from the sky images themselves (WXSkyMask): a direction is
  open where its texel has the colour of the sky (mean of the up face, per channel within 4 + 0.6 x the reference) and
  nothing painted lies above it up to the zenith; eroded by about 3 degrees aside and 1.4 up and down. 256 x 64 (yaw x
  elevation), R8 texture; the bolt shader discards fragments whose direction is not open.
* Where it strikes (rain maps of r_om_rain_maps): every yaw whose column fits is listed - top (32..52 degrees) open and
  at least 5 of 13 samples down to the bottom (12..22 degrees) open; lower down the channel passes behind the painted
  skyline. A column within 60 degrees of the view is preferred. r_om_lightning_zones ("map:yaw-yaw,yaw-yaw ...", world
  yaw in degrees) overrides the search with stretches chosen by hand. No column: the strike stays in the clouds (light
  and thunder only). Bolts 9000..11000 units out, width scaled with distance.
* Sound: thunder as before (r_om_lightning_strike, cl_view.c). The downpour: r_om_rain_audible (set by the renderer
  while it rains) makes the client synthesise sound/om/rain.wav once (band-limited hiss, drop patter, faint roar; 5 s,
  half-second fades) and lay clip over clip every 4.5 s. Loudness s_om_rain_volume (0.8) x (0.12 + 0.88 x openness),
  openness = the share of 9 rays (up and 50 degrees slantwise, 4000 units) that reach the sky or nothing: under a roof
  only a murmur.

## r_om_seams: soft seams between textures (owner: "smooth texture transitions by best practice" - hard seams between different textures on one surface, tiles next to concrete)

* **Removed 2026-11-10** (r_om_seams, r_om_seams_width, si3DlmSeam and the strip code): ~0.1% of the frame, 1.3 ms
  GPU + 1.5 ms CPU at 1080p (while on, detail textures also left the world shader for a full extra pass). History below.

* A seam between two textures on one plane is always an edge two coplanar faces share (one texture per BSP face).
  At the first frame of a map (gl3_surf.c SeamBuild) every shared edge of two coplanar world faces is checked; for
  a seam that passes, a strip is cut on either face: the face clipped to r_om_seams_width (12) units from the edge,
  at most 40 % of the face's depth (thin trims stay themselves), between perpendicular caps at the edge's ends.
  Lightmap coordinates of the new vertices: an affine fit to the face's own vertices; texture coordinates: the
  neighbour's texinfo.
* Drawn after the opaque world, before the detail pass, with the lightmapped shader (si3DlmSeam: the face's own
  lightmaps, styles, dynamic lights, CSM, lightning, fog), the neighbour's texture, alpha-blended, colour target only
  (the face keeps its material for SSR). Alpha: half at the seam (both strips meet, no line left), none at the inner
  end; in between the neighbour's raised texels (brighter than its mean, the lowest mip) reach further and a
  world-space value noise breaks the straight line - a height blend in the manner of vertex-painted terrain blends.
* Which seams: both faces stone, ground, damp, smooth concrete or tiles (material classes, gl3_material.c); no
  pictures, glass, mirrors, metal (steel plates in concrete keep their hard edge), wood, fabric, trims, signs, doors,
  windows, hidden alpha images, animated textures; not between variants of one texture family (1_tile,
  1_tile_graf3, 1_tile_bottom: the artist fitted their edges; same name over 70 % of the shorter one, or the same
  stem before the last '_'); only where the seam shows - the two textures, read back at a mip level of at most 64
  texels, differ along the edge (2 units either side, every 4 units) by more than a quarter of their brightness.
  tsr1: 244 strips, jpn2: about 100.
* r_om_seams 0 off, 2 paints the strips red (where they lie). Menu: Video > Effects. Cost: one small draw per
  visible strip within 2500 units.
* Follow-up (owner: shutter panels got a soft band): also never between two textures of one material class. tsr1: 86
  strips.

### r_om_hdr and r_om_overbright (owner: "dark after the jpn2 elevator")

* The lobby is dark in the map's own data (base light 3..18 of 255; the style-33 office lights come on further on, by a
  trigger_once at y 1020), but r_om_hdr made it darker still: with r_om_hdr the lightmaps get headroom instead of the
  menu's overbright, and r_om_overbright (scale 2 in the owner's config) was silently dropped - the HDR picture was
  0.66 of the non-HDR one everywhere. The overbright now enters the neutral exposure (the adaptation measures the
  brighter scene, the shoulder rolls off what passes white): the lobby 24.8 with HDR, 21.7 without.
* Screenshots (gl3_sof2d.c): beside each sofNN.tga a sofNN.txt with the map and the omsetpos line of the view.

## r_om_tess_round: round props drawn curved (owner: "sort out the objects that must be round and tessellate them, the bin for one")

* PN tessellation was for characters only (props carry flat decals, boxes with smoothed normals swell). The Ghoul
  system now marks the textures of the models listed in Ghoul/om_round.txt (data/base/ghoul, one model folder per
  line: barrels, bins, cans, cones, extinguishers, hydrants, gas tanks, pots, fruit, globe, cannon, lamps, grenade)
  with OM_GHL_BEAM_HINT 3; an instance that drew such a texture is remembered by its handle (gl3_ghoul.c) and from its
  next frame the whole model is tessellated at r_om_tess_models - the whole model, so lid and body meet without a
  crack. The arm1 bin's five-sided lid gets a round silhouette. r_om_tess_round 0 turns it off.
  Keep the rectangular NYC “Pitch In” bin out of this list: the smoothed corner normals bow its
  sides and lettering. `tests/ENG2/bin_round.py` compares both bins over a full turn on tsr1 and arm1.

## r_om_lshadow: lamp shadows of moving casters (owner: "at least dynamic shadows from the lights")

* The lightmaps keep the static world's shadows; this adds those of characters and Ghoul props from the map's own
  lamps (gl3_lshadow.c), on top of the lightmap as the sun's CSM does. A full move to dynamic lighting was weighed and
  left: the lightmaps also hold the bounced light, hundreds of lamps per map, and the Android port.
* Lamps: BSP lump 20 point lights and spotlights matched to their light entities (cone and axis as the compiler:
  target, _mangle, angle; _fade; the style key, so a lamp switched off casts nothing), surface-light patches merged
  into one emitter per panel (same face direction within 64 units, the cube 6 units off the face). jpn2: 821 lamps,
  arm1: 504.
* Each view the lamps with a caster in reach are ranked by their light on the nearest caster over the distance to the
  eye (a lamp that has a slot keeps it at 1.5 x, no flicker). Up to r_om_lshadow_lights (4) get a cube of depth maps
  (r_om_lshadow_size 512 a face, one 2D array on texture unit 16): six faces of the static world, drawn once when the
  lamp gets its slot, and six of the casters - the Ghoul triangles of the previous frame the sun's CSM keeps, now also
  without a sun, uploaded once a view; each face draws only the runs of primitives whose boxes reach into it.
* World fragment: the lamp's light there by the compiler's falloff (linear for lamps, omlight's fitted 1/d for panels,
  the spot cone), only where the static faces let the lamp through (the lightmap has its light there only), loses
  strength x share x blocked. Share = the lamp's light x r_om_lshadow_gain (4) against the lightmap, never more than its
  part of the lamps here - four panels over a floor a quarter each, a lone lamp all (the jpn2 lobby: omlight's fit
  explains its lightmaps poorly, R2 0.2, the honest share of one panel was a tenth). Never below 0.2 of the light.
  Fragments outside the cone from each lamp around its casters (box corners, a few degrees wider) or nearer than the
  nearest caster take no texture reads.
* Cost (arm1 shop, 1080p, 4 lamps): the cubes 0.1 ms GPU, the world shader +1.2 ms; 8 lamps about +3.5 ms. The first
  version drew the casters six times per lamp from a fresh copy (98 000 tessellated vertices a view): 9.5 ms.
* r_om_lshadow_debug 1: red the darkening, green a lamp's share, blue a caster blocks a lamp. r_om_lshadow_info: the
  lamps in the slots, views, static cubes drawn and caster vertices since the last call. Menu: Video > Effects (Lamp
  Shadows, Shadowed Lamps, Lamp Shadow Resolution).
* Not yet: shadows on characters (models do not receive).
* Follow-up (owner: "remove the old blob under the feet when there is a lamp shadow; the arm1 bin's shadow is
  literally black"): a character a slotted lamp lights by more than 4 lightmap units loses its ground blob (gone at
  16, gl3_ghoul.c shadowDarkness). The bin under its wall lamp (a lone panel, share 1) kept 0.2 of the light and a
  hard edge: a shadow now keeps r_om_lshadow_floor (0.4) of the lightmap - the bounced and ambient light are in it
  too - and panels filter over twice the texels (an area light, a wider penumbra). The floor counts from the lightmap
  before the sun's shadow, so sun and lamp shadows on one spot do not stack below it; the CSM stays (it is the sun's
  light, which the lamps do not replace).
* Physically based rework (owner: "between lamps the shadow would hardly show in reality; on the ceiling the shadows
  look like garbage and are very sharp; when a man runs the shadow jumps across objects; the shadow's darkness must
  follow the strength of the source and its neighbours; take a proven algorithm; indoors there can be no sun or moon
  shadow"):
  - Darkness: the subtractive shadow of baked lighting (as Unity's Subtractive mixed mode) - a shadow takes away the
    lamp's own light there and no more. r_om_lshadow_gain (4x) is gone; the lamp's light is reckoned at the weights
    omlight fitted to the map (log "fit 2": point, surface, spot; used when R2 >= 0.5 and each within 0.4..2.5 x the
    usual 1.2 / 0.85 / 0.6, else those). A second cap: the lamp's part of the light of all lamps that reach the
    caster's feet (each lamp traced for the world in between, CPU, measured again when the caster moves 12 units).
    arm1 shop, NPC between two lamps: 0.47 and 0.49 - two faint half shadows; under one lamp about a third darker.
  - Edge: percentage-closer soft shadows (Fernando, NVIDIA 2005). A blocker search (half the taps, a sampler object
    reading the depth on unit 17) gives the casters' distance halfway between their mean and the nearest to the
    receiver (the feet keep a contact), penumbra = lamp size x (receiver - blocker) / blocker; lamps
    r_om_lshadow_lightsize (16), panels the span of their patches + 32. Rotated Poisson taps (r_om_lshadow_taps 8,
    r_om_lshadow_softmax 24 texels); every search tap blocked skips the filter. The receivers are never in the casters'
    maps, so the wide filter brings no acne.
  - Ceiling: a caster within 16 units of its lamp (the fixture, its chain) casts nothing for it; faces the lamp grazes
    fade their shadow out (ndl 0.02..0.25).
  - Motion: a lamp that gets or loses a slot fades over 0.35 s (a dropped lamp keeps its slot till then). The casters
    of the previous frame are moved to their entities' origins of this one before the maps are drawn
    (GL3_CSM_Advance, by Ghoul instance handle; sun and lamps) - the shadow no longer trails a runner by a frame.
  - Blob: half of it stays under a lamp shadow (it stands for the bounced light the body hides around its feet), and
    less goes when the lamp's share is small.
  - Sun / moon (gl3_csm.c): a receiver loses only the sun's part of its light, sun weight x ndl against the lightmap
    (the fit's sun weight, else _sun_light). A window's sun patch in a lamp-lit room or a moon a street lamp outshines
    loses little; a map whose lightmaps hold no sun (omlight: "no directional sun explains the lightmap", arm1) casts
    no sun shadow at all. Indoors the static depth of the roof already blocks it. The beam pools' refill of the sun
    shadow (gl3_post.c) went with it.
  - Cost (arm1 shop, NPC under the lamps, 1080p): frame GPU 13.2 ms without lamp shadows, about 16 with (16 taps 16.5);
    the earlier version about 14.6. Cheaper: r_om_lshadow_taps 4, r_om_lshadow_search 0, r_om_lshadow_lights 2.

## Optimisation pass: old off where the new runs, perf tour (owner: "cascades off where the lamps work; FPS drops in random places - run through the levels; the old must switch off when the new is on, e.g. SSR on - all old reflections off; civil graphics cards")

* Perf tour (test aid): r_om_prof_tag - every change prints "OMSPOT <old tag>" for the frames since: whole frame
  (wall) and GPU mean(worst), the first 30 frames at a place apart ("settle": uploads, first sight), each part's GPU
  summed by name (parts that come and go do not restart it). Scratchpad tooling took 2..12 spots per map from its
  entities (player start, monsters, items, farthest-point sampled) and turned the view in place at each: 28 single
  player maps, 1080p, MSAA 2x, GTX 1050 Ti. Mean frame 8..12 ms everywhere; GPU parts over all spots: world 2.2,
  r_om_ssao 2.05 (steady), composite 1.4, Ghoul models 1.15 (6 at most), volfog 0.5 (3), SSR 1.2 in all, CSM 0.35.
* Found and closed:
  - PN tessellation runs on the CPU (9 triangles each at level 3) and the shadow passes took the tessellated
    triangles: sib2 1120 664 -432 16.4 -> 11.9 ms. The casters (sun, lamps, beams) are the triangles as modelled; the
    level follows the model's size on the screen (man-high model over 240 pixels keeps it, from 100 one less, smaller
    none).
  - CSM (owner: off where the lamps do the work): nothing is drawn when the map's lightmaps hold no sun (fit weight
    under 1) or when no sky face lies in the view's PVS (gl3_pvssky, set when the PVS is marked: deep indoors no place
    the sun reaches can be seen). sib2 indoors 0.97 -> 0 ms.
* Old next to new (code audit), now gated:
  - environment-map shine: off on every face SSR traces (reflectivity >= 0.015; was >= 0.045, ceilings and slopes
    between got both);
  - Ghoul ground blob: with r_om_ssao on it goes wholly under a lamp shadow (lshadow) and in the sun (CSM uniform
    params2.z 2) - SSAO darkens the feet itself; a blob wholly replaced is not built (no second pose walk for its mask);
  - light beam pools: their own character shadows (r_om_beams_groundshadow, and the extra depth layer per beam) give
    way while r_om_lshadow is on - the lamp's real shadow, not a second one;
  - the CPU dynamic light layer is not sampled while r_om_pdlight runs.
  Checked and already right: liquids' sphere pass under SSR, mirror faces, dynamic lights, painted light cones under
  r_om_beams, coronas into bloom, colour table under r_om_look, overbright under HDR, ppfog over the vertex overlay,
  the maps' own rain, the old lightning flashes, Q2 stencil shadows (r_shadows 0).
* Quality against cost (scratchpad study: 11 still views on tsr1, kos1, jpn2, sud2, nyc1, arm1; every setting changed
  alone, timed and shot after the picture settled, compared at quarter size against a repeat of the base shot - noise
  floor 2.5 % of pixels changed by more than 6/255):
  r_om_ssao_quality 3 -> 1 saves 0.54 ms (0.87 at most) at 3.0 % changed, by eye the same (the temporal pass evens
  the 2x4 pattern out); r_om_ssr_quality 2 -> 1 0.14 ms, r_om_volfog_quality 2 -> 1 0.18 ms, both at the noise floor.
  Those are the defaults now. Worth their cost: r_om_ssao (2.2 ms, 16 % of the picture), r_om_ssr (2.4 ms, 18 %;
  most of it the fixed passes, not the trace), bloom (0.3 ms). No visible gain from CSM 1024 / 2 cascades or lamp maps
  256 on these views (casters were frozen NPCs off screen), so they stay.
* Result, same tour on tsr1, kos1, nyc1, sib2, sud2, jpn2: mean frame 11.3 -> 9.4 ms, heaviest spot 18.0 -> 13.7 ms,
  worst frame 282 -> 20 ms, hitches 31 -> 0.

## HD texture packs and the removal of r_om_bump (owner: "a texture pack exists online - make installing it very simple, a folder of its own, switched in the menu"; "the old relief is rubbish, remove it")

* HD packs: `<exe dir>/openmerc/hd/*.pak` (docs/impl/INSTALL-LAYOUT.md), switch `om_hdtextures`, menu row Picture
  Quality / HD Textures (shown only when `om_hdpack` exists). sofhd2024.pak (sof1.org, 4x ESRGAN, 3159 world
  .m32 of 256..1024 and 1157 Ghoul .tga) works as it is: the original size for texture coordinates and the Ghoul
  skin cap were already in place (fb5). GTX 1050 Ti, nyc1, A/B/A in one run: +0.2..0.4 ms, no hitches, ~150 MB
  of video memory. Separate tour runs drift by up to 25% (clocks): compare within one run only.
* r_om_bump removed: normal maps made from the colour of the textures, lit by the omlight light directions. Off
  by default (stains and seams became bumps) and still built for every wall texture at load. Gone with it: the
  light-direction pages (the .oml cache keeps the directions, the renderer no longer reads them), GL_TEXTURE10
  and 11, the omBump* uniforms and the r_om_bump_* cvars. Kept and renamed: the map's lamps for the SSR lamp
  glints (gl3_lamps.c, GL3_Lamps_Set / GL3_Lamps_View), the material class (GL3_Mat_SurfClass).

## r_om_a2c: alpha-to-coverage for grates, fences, wires (owner: "alpha-to-coverage")

* MSAA smooths geometry edges only; the alpha test of world faces (texinfo 0x800, texel alpha <= 0.05 discarded) kept
  stair-stepped wire edges, more visible with the HD pack. With `r_om_a2c 1` (default) and a multisampled target, the
  opaque lightmapped faces (si3Dlm, si3DlmFlow, not blended) draw with GL_SAMPLE_ALPHA_TO_COVERAGE and
  GL_SAMPLE_ALPHA_TO_ONE; the shader (omCoverage) widens the 0.05 threshold to about one pixel by fwidth(alpha) and
  outputs it as coverage, so the edge falls between samples like a geometry edge. The threshold position is the same,
  so the wires keep their thickness. Without MSAA (mirror and other single-sample targets, r_msaa_samples 0) the plain
  test runs: Draw3DBatchesNow checks GL_SAMPLE_BUFFERS when the program or blending changes and sets omA2C.
* Ghoul: the same for opaque alpha-tested primitives with GL_GREATER / GL_GEQUAL (gl3_ghoulemu.c).
* arm1 chainlink (alphaspot.py finds 0x800 faces and a view of them), one run: wire edges at a grazing angle get
  intermediate tones instead of steps; the mesh does not thin out with distance. Cost not measurable.
## r_om_ambcube: directional ambient light of models (owner: "lighting of characters and weapon from the baked light")

* Ghoul models (ghl_light_method 3) are lit by up to 6 map lights (BSP lump 20, GL lights) plus an ambient term,
  0.6 x the lightmap under the feet: one colour for the whole body. Now the ambient term follows the surroundings:
  probes on a 32-unit grid look along +x -x +y -y +z -z (LightTrace, the lightmap of the first face within 1024
  units, the sky / nothing = the mean of the hits), a model blends the eight probes around its origin (the view
  weapon: the eye), probes in solid weigh nothing; cached per map (4096 slots). Only the shape is used: the six
  colours divided by the mean brightness of the four horizontal ones, pulled toward 1 by `r_om_ambcube` (0 off,
  default 0.7), clamped 0.25..2 - the sides keep their brightness on average (normalising by all six darkened the
  sides under a bright floor and a lamp-lit ceiling, jpn2), the side facing the lit part of the room is lighter,
  coloured walls tint. Applied in the emulator's ambient term, vertex (Lighting) and per-pixel (omLit) paths, with
  the view's eye-to-world rotation; all lit Ghoul draws on arm1, jpn2, kos1 go through it.
* `r_om_model_bounce` (0..1, default `-1`: on for desktop GL3 High only) estimates diffuse colour bleed
  on models only. Each existing hit stores the baked RGB times the wall texture's mean RGB,
  attenuated by incidence and distance (half at 96 units). Misses contribute nothing. The
  interpolated return favours the facing axis, with a smaller contribution from the four sides.
  This uses the existing ambient cube, not extra rays or a screen pass. It does not relight smoke.
  `tests/ENG2/model_bounce.py` checks the bin and a control wall on `arm1` during approach,
  retreat and reset, with SSR history off to isolate the model response.
* `r_om_ambcube_debug 1`: +x red, +y green, +z blue (checked: the side facing +x is red); 2 prints the factors
  (OMAMB). arm1 shop: the sides differ by about 15 %, at a doorway or window up to 2 : 0.25.
* Not done: the map lights still reach a model through walls (no occlusion test in GatherWorldLights). Done later:
  r_om_lightocc.
## r_om_fxlight: lit smoke and dust (owner: "lit smoke and particles")

* SoF alpha quads carry a lit flag (SPEC-412); the effects that set it already take the light point below them.
  The others drawn with normal alpha blending (smoke `gb_smoke01`, `smoke2` - the survey while firing on arm1 found
  only smoke there) kept their own colour wherever they were. With `r_om_fxlight 1` (default) such quads, unless
  decals, take the light at their own position (GL3_SoF_LightPoint: the lightmap below plus the dynamic lights -
  muzzle flashes, fire), turned into brightness like the world's lightmaps (SoF colour table, then overbright), so
  smoke is as bright as a white wall beside it. Additive quads (fire, sparks) and darkening ones are left alone;
  r_fullbright and night vision keep the old look. 0..1 blends, `r_om_fxlight 2` paints the quads it lights red.
* Checked: the debug mode paints the flamethrower smoke on arm1. The flamethrower's smoke is nearly black
  (colour 4,0,5, alpha 0.2..0.4), so it changes little; an A/B in one run was dominated by the flicker of the fire
  and gave no clean number. Light-coloured unlit smoke in dark places is where the change shows.

## r_om_lightocc: map lamps no longer light models through walls (owner: "make the lamps not shine on characters through walls")

* 2026-11-10: the switch is gone, the trace is always set (with ghl_shadows on it was set anyway: the paused A/B showed 0 pixels).

* The Ghoul system picks a model's GL lights (BSP lump 20) by distance only (WorldLightGrid::Query). With
  `r_om_lightocc 1` (default) the renderer always hands it the world trace (render parameters 0x44; before only with
  ground shadows on) and GatherWorldLights keeps a light only when the ray from 4 units off the lamp to the model's
  origin + 4 or + 40 units is clear (fraction >= 0.97, or less than 8 units short; a lamp starting inside its fixture
  counts as reaching). The answers are kept per instance until it moves 8 units or half a second passes (doors); the
  next lights in range fill the freed slots, a light that stops reaching fades out with the usual light smoothing.
  The ground shadow still depends on shadowMode only (Shadow is called only for casters). Cost: not measurable (arm1
  fire and three NPCs, A/B in one run).

## FPS drops with characters close by (owner: "I see FPS drops")

* Perf tour A/B in one run (nyc1, kos1, arm1, 28 spots, user's config): r_om_a2c, r_om_ambcube, r_om_fxlight cost
  nothing measurable (+-0.1 ms), no hitches. The drops were characters: three NPCs at arm's length on arm1 took the
  frame from 9 to 16.7 ms.
* Found (QueryPerformanceCounter around the Ghoul draw): GL3_GhoulEmu_Begin asked glIsProgram for every model - a
  query that waits for NVIDIA's threaded driver to finish everything queued - 3..5 ms a frame with characters in
  view. Now a context counter (gl3_contextgen, counted where the context is made) tells a restarted renderer.
* PN tessellation moved to the vertex shader (desktop GL): the original triangles go to a texture buffer (R32F, the
  17 floats of emuvtx_t, GL_TEXTURE20), the draw has no attributes and 3 L^2 vertices per triangle; corner table
  omTessTab (the same sub-triangles and winding as before). CPU: Ghoul drawing 4.2 -> 1.7 ms a frame (= without
  tessellation). GLES keeps the CPU path; `r_om_tess_cpu 1` forces it (test aid).
* The rest is GPU: 19 000 tessellated triangles of three close characters cost 4.8 ms more at level 3, 2.4 at level
  2 (small triangles: MSAA shades the pixels along every edge twice). Level 3 now only above 600 pixels of model
  height (arm's length), from 100 pixels at most 2.
* Measured end state (arm1): firing the flamethrower 9.2 ms a frame, no hitches; three NPCs at arm's length 17 ms
  (GPU, level 3 by choice).

## Texture seams found by position, height blend of both textures (owner: "smoothing of texture transitions is not done - find best practice and implement")

* Removed 2026-11-10 with r_om_seams (see above).
* r_om_seams matched only BSP edges two faces share by index; along a T-junction each face has its own edge. Now
  the sides of the faces are matched by position (collinear, overlapping, on one plane), the strip has caps at the
  overlap. tsr1: 86 -> 96 strips; most borders of different textures there are artist-fitted variants (1_tile,
  1_tile_middle, 1_tile_bottom - 3456 of 3727), correctly left alone.
* Blend as the height-based splatting of terrain shaders (Mishkinis, "Advanced Terrain Texture Splatting";
  Unity "Material by Height"): both textures' heights (texel brightness above the texture's mean; the face's own
  texture now on GL_TEXTURE10 with its texture axes as uniforms omSeamS / omSeamT) plus their shares; only the
  higher shows, mixed within 0.12.

## r_om_lmstitch: lightmap seam stitching (owner's screenshot: hard steps of light across a shop shutter)

* The visible "transitions" on walls are mostly not textures but lightmaps: every BSP face has its own, lit on its
  own grid, and where a plane is cut into several faces they disagree along the border - straight steps of light
  across a wall (jpn1 corridor: rectangles on the wall). As the bakers do it (Unity / Bakery "stitch seams",
  Sylvan's lightmap seam stitching): at map load (Mod_LoadFaces, before the lightmaps are uploaded) every border of
  two coplanar lit faces is read every half sample, bilinearly as drawn, per light style present on both sides; the
  samples of each reading move toward the mean of the two (three rounds), the correction fades into the face over
  `r_om_lmstitch_width` (3) samples. Faces of any texture, not sky, warp, translucent, alpha-tested. jpn1: 11 144
  faces, 75 000 border points; the corridor rectangles are gone. `r_om_lmstitch 0` off (takes effect at the next
  map load of another map).

## "Relief" still visible (owner: "we removed the relief, it is still there")

* r_om_bump is gone from the code (9af6286). SSR on / off at the arm1 shop changes only the floor's sheen. The
  embossed look of bricks with bright joints is in the HD pack's textures themselves (sofhd2024, ESRGAN upscale):
  arm1 shop with om_hdtextures 1 / 0 in one run shows it with the pack only.
## r_om_hdseam: tile seams of the HD pack (owner: "texture transitions are visible")

* Cause: sofhd2024 was upscaled tile by tile without wrapping the borders, so its tiling textures no longer tile.
  Wrap-edge jump against the mean texel step (tilecheck.py over 452 sampled textures): HD median 5.1, retail 2.05;
  2.5x worse in the median, up to 12x (subway/3_sweatwall_top). In game every repeat of a wall texture shows a
  line or a band (jpn1 corridor stucco: hard-edged vertical bands; arm1 bricks: broken mortar on the wrap).
* Fix at load (gl3_image.c HDSeamRepair, only SOFIMG_WALL replacements at least 2x the retail size): the retail
  original is read through FS_ReadOriginalHead. Per axis, only if the original tiles there (wrap jump < 1.6 x the
  90th percentile of column steps, so posters and signs are left alone). Low frequencies (box radius = scale) of
  the HD level 0 are replaced by those of the bilinearly upsampled original, near the edges (1/8 band) for
  r_om_hdseam 1, over the whole texture for 2 (default). Then the wrap jump beyond the retail texels' own jump is
  split and faded over 2*scale texels. The colour of the mip chain is rebuilt from level 0, alpha kept.
* A first version (rebuild the outer texels across the wrap) erased thin features lying on the tile edge (mortar
  lines, trims) and was dropped. Mode 2 also calms the network's exaggerated relief (white mortar, blobs on
  stucco) because the tone comes from the retail art, while the sharpness stays HD.
* A/B/C within one run (vid_restart): jpn1 corridor and arm1 shop, the bands are gone with 2. jpn1 load is about
  the same (20 s, within 1 s). The proper cure is re-upscaling the pack with wrapped borders (hdtex.py already
  does that, it needs Real-ESRGAN to be allowed to run).

## r_om_seams on one texture with a broken placement (owner's F11 shot: arm1 brick pillar, omsetpos 112 -103 37 213 -4)

* Removed 2026-11-10 with r_om_seams (see above).
* The pillar is armory/3_store_white_bottom on several coplanar faces with different texinfo: other offsets and
  mirrored axes (f1948 t -1.33 vs f1954 t +1.33 - the dark foot of the texture turned up to the ceiling on purpose).
  The retail 64x64 image is near noise, so the jumps never showed; the HD pack invented crisp bricks with white
  mortar, and every face split became a hard line through the bricks. Not an HD tile seam (r_om_hdseam can't help).
* SeamBuild now also takes a border between faces with the SAME image when the placement jumps there
  (SeamMapJump: coordinates in retail texels, modulo the tile, more than one texel apart at any of five points).
  The existing strip (the neighbour's mapping blended in, half at the seam, height blend) hides it; the material
  class / family / visibility tests stay for different images only. Strips: arm1 310, jpn1 1167, tsr1 887.
* At the owner's spot: the vertical line through the bricks is gone, the horizontal one is soft (A/B in one run).
* Side finding: ai_freeze 1 set before `map tsr1` from om_after hangs the test (frozen intro) - also with seams off.

## Fog is opaque again in the distance; SSAO and SSR under the fog (owner: "I see the sections being drawn live, the shadows lie over the fog", sib1 and every fogged map)

* Cause of the visible sections: with `r_om_volfog` on, the SoF overlay alpha was multiplied by
  `r_om_volfog_overlaydim` (0.85), so the fog never reached full opacity and the distance stayed 15 % visible.
  Every cluster the view walk added there (PVS, frustum) appeared in plain sight. Now the dim only applies to
  thin fog near the eye and fades out towards full opacity: a' = a * mix(dim, 1, a) (`GL3_Fog_DimAlpha`, the
  per-vertex overlay, the `r_om_ppfog` shader). Fixed view on sib1 (r_om_viewtest 3624_-1888_270_0_195): the far
  mountains and bridges were visible before, now hidden as with volfog off.
* SSAO and SSR run after the overlay and darkened / reflected over it. Both now fade by the overlay alpha of the
  eye's region at the pixel (`GL3_Fog_ViewFog`, shared GLSL `om_viewfog_glsl` in gl3_post.c: squared distance
  from the depth, start / range / opacity / height falloff of the region). Pixels outside that region are
  treated with its fog (eye outside every region: no fade).
* Test aids: `r_om_campath rec:<file>` / `play:<file>` records / replays the eye per rendered frame (user dir);
  `r_om_avims 0` writes one AVI frame per rendered frame (with `r_om_avinodialog 1`), so runs with different
  settings compare frame by frame; `om_testmode 2` (game) is god + notarget with walking collision. A synthetic
  pan path (six 360 degree turns + a walk) on sib1 shows no localized pops after the change; the remaining
  periodic change every 6 frames with a still camera is a 10 Hz light style.

## r_om_fogcull: skip what lies in opaque fog (roadmap phase 1.2) - measured, off by default

* A face of the eye's region whose region polygons cover it gets its overlay alpha from the squared distance
  alone; where the region is opaque (opacity 1, no height falloff, gl_fogmode 0) faces wholly beyond
  start + range * 256 (+ shimmer, + 2 %) are skipped with their overlay; Ghoul models (instance box) and inline
  models (only when every face carries region polygons) in that region likewise. Sky and fog boundary faces are
  kept; nothing with the night-vision goggles. `r_om_fogcull 2` prints OMFOGCULL once a second.
* Measured on sib1 (the pan path, 1628 frames, 1080p, GTX 1050 Ti, on/off/on in one run): world GPU 1.41 -> 1.37 ms
  of a 6.9 ms frame. The PVS already removes nearly everything behind the fog; at the six fixed views at most 82
  of 312 candidate faces were skipped. Of the shipped single-player maps only sib1 has a large opaque region
  (cut 678 units); the others are smoke and steam volumes in rooms (cut 94..320).
* Image: identical except SSR on wet floors, which traced against the depth of the skipped distance and lost
  part of a near reflection (sib1 walkway). Hence default 0; it is meant for the large maps of phase 2, together
  with a depth-only stand-in for skipped faces.

## r_om_ppfog in one batch; r_om_fxaa

* Per-pixel region fog no longer sets an effect state per polygon (the drawback in 15.4): the parameters of every
  region go to a small float texture on GL_TEXTURE4 (8 texels a row: start, range, max alpha, height falloff |
  maxs z, size z, dim, planes | up to 5 shortening planes), the vertex carries its region in s and its shimmer
  offset in t, the colour stays in the vertex colour. All world overlays of a pass share one state. Plane marking
  and the far wall run over every queued face first, so the table is final when drawn (before, a polygon could
  see fewer marked planes than a later one). The texture is re-uploaded only when its content changes. Faces of
  inline models keep the per-vertex path.
* r_om_fxaa (FXAA 3.11 quality after Lottes): the composite draws into a view-size RGBA8 texture and an FXAA pass
  brings it to the window (3D view only, the HUD comes later). -1 (default) = on when the window has no MSAA
  (ports, r_msaa_samples 0), 0 off, 1 always.

## Renderer audit 2026-11-04: streaming, driver syncs, lifecycle, GLES build

Found by a code audit (three read-only passes: per-frame cost, lifecycle / memory safety, portability) and fixed:

* **Streaming rings - measured, vertex rings off by default.** The 3D batches, effect batches and Ghoul primitives can
  write into rings (unsynchronised maps, orphaned once per lap; the 3D VAO's attribute pointers move to the batch's first
  vertex, no BaseVertex draw needed on GLES 3.0): `r_om_ringbuf 1`. A/B/A in one run on a GTX 1050 Ti (tsr1): +0.3 ms GPU
  on the models and 26 ms spikes when the 16 MB ring was orphaned - the driver keeps the mapped stream buffer in system
  memory, its renaming of small glBufferData stores is faster. Default 0; kept for drivers that copy on every
  re-specification (to be measured on mobile). The 3D uniform block ring (`r_om_uboring 1`) measured neutral on the GPU
  and stays on.
* **No driver round trips in draw paths.** A shadow of the tracked GL state (blend, cull, depth test, depth mask,
  blend function, cull mode) in header/local.h: the setters update it and `glIsEnabled`/`glGetIntegerv`/
  `glGetBooleanv` of that state read it (the Ghoul emulator asked 9 times per model, the shadow and beam passes
  per pass). `GL_SAMPLE_BUFFERS` is no longer asked per alpha-tested Ghoul primitive and per world batch: the
  sample count is set where the view's framebuffer is bound (`gl3_drawsamples`). Uniform locations looked up per
  frame (mirror, lightning, material, SSR, mono, seams, look, lamps, weather, sky tint, the view fog) come from a
  cache keyed by (program, name literal, context), cleared by every `glDeleteProgram`.
* **Less redrawn.** The static layers of the sun cascades are kept while the cascade's texel-snapped projection,
  the map and the shadow texture stay the same (before: the whole static world into every cascade every frame).
  The light beams no longer copy the depth again when SSAO / SSR copied the finished view.
* **Lifecycle (vid_restart, map change).** The weather (programs, VAO, occlusion / sky / strike maps), the mirror
  targets, the night-vision noise texture, the GPU timers and the Ghoul glow / round texture lists kept names of
  the old GL context and drew with them or deleted new objects of the new context; they are released at shutdown
  now. Caches keyed on `gl3_worldmodel` never noticed a new map (it is always mod_known[0]): the ambient-cube
  probes, the weather's sky mask, AA guns and lightning warm-up, and the seam strips reset at map load. The
  SSAO / SSR framebuffers that attach the scene colour are deleted with the scene targets (toggling r_om_hdr gave
  the same texture names back and the effects drew into deleted textures). A zero normal in the Ghoul per-pixel
  lighting no longer gives NaN speckles.
* **GLES3 build compiles again** (`ref_gles3`): `GL_SAMPLE_ALPHA_TO_ONE`, texture read-back and `glColorMaski`
  guarded; one GLSL ES header with precision for int and all sampler types; post shaders with several outputs get
  `layout(location)` on GLES; opaque textures upload as RGBA8 on GLES (RGB8 + RGBA data is invalid there); lamp
  shadow sampler objects are looked up on every platform (`GL3_GetProcAddress`), not only on Windows.
* **Mirrors draw only what is seen through them.** The box of the mirror faces on the plane (collected by the world
  walk) is projected through the mirrored camera; its screen rectangle narrows the four frustum planes of the mirror's
  world walk and scissors its drawing (before: the whole mirrored view at 0.7 of the window). ger2 mirror spot:
  1.38 -> 0.26 ms GPU (worst 10.8 -> 5.5 ms); the tsr1 restroom image is unchanged (0.05 % of the pixels differ).

## Map load time (owner: the test windows "stopped responding")

With the HD pack a map load kept the window from pumping messages for 12 s (tsr1; Windows marked it "not responding"
after 5 s and offered to close it). `r_om_loadtime 1` prints each stage ("OMLOAD ..."); tsr1 15.7 s -> 4.9 s,
"not responding" 12.5 s -> 0.5 s:
* Every face texture was first asked for as textures/<name>.wal (yquake2's GetTexImage); each miss searched all
  paths and paks for the .wal and its .png / .tga / .jpg replacements: ~4 s. GL3_FindImage keeps the names it did
  not find in this registration and answers them at once.
* The material maps (r_om_ssr) were computed on one core with a modulo per blur tap: 8 s. The blur's wrap is a
  counter now, its columns run row by row, and the maps are measured on all cores (gl3_jobs.c GL3_ParallelFor,
  64 textures a batch during a registration, uploaded on the main thread) - the same floats in the same order, the
  maps are unchanged (tsr1 tour shots within 0.7 %).
* Left: HD seam repair 1.3 s, uploads 0.6 s, lightmap faces 0.9 s.

## r_om_renderscale: the 3D view below the window resolution (roadmap phase 3.1)

`r_om_renderscale` 0.25..1 (default 1): the scene targets and the 3D viewport are that share of the window; the
composite (and FXAA) draw at the scene size and an upscale pass brings the view to the window - Catmull-Rom from 9
bilinear taps, then a contrast-adaptive sharpening against the four neighbours clamped to their range (after AMD CAS /
FSR RCAS; `r_om_upscale_sharp` 0..1, default 0.25). The HUD stays at the window resolution; mirrors follow the scene
size. tsr1, 1280x720 window, GTX 1050 Ti: GPU 10.25 ms at 1.0, 7.18 at 0.67, 5.07 at 0.5, 6.55 at 0.67 with FXAA; no
GL errors.

`r_om_upscale` 1 Catmull-Rom, 2 FSR 1.0 EASU (default; the presets: low 1, medium / high 2): 12 texels, a
lanczos-like kernel stretched along the local luma edge, clamped to the four nearest texels (no ringing), then the same
CAS. tsr1 at 0.67, PSNR against the native frame on four shots: Catmull-Rom 37.54 / 39.59 / 40.60 / 40.38 dB, EASU
37.89 / 39.69 / 40.71 / 40.55; the post pass 0.66 -> 1.00 ms (GTX 1050 Ti, 720p), so the low / mobile preset keeps
Catmull-Rom. sib1 at 0.5: clean snow edges. The cvars are registered at renderer init (before, the console did not know
them until the first view).

## r_om_preset: one knob for the GFX-modern settings

0 custom (nothing touched, the default on desktop), 1 low (mobile / integrated GPUs: sun cascades 2 x 1024, lamp
shadows 256 / 2 lamps / 4 taps, no SSAO / SSR, half-size volumetric fog, mirrors at 0.5, render scale 0.75 with the
upscale, FXAA without MSAA, no tessellation, no per-pixel model light), 2 medium, 3 high (this build's defaults).
Applied once when it changes, the single settings stay editable; GLES builds start on 1. tsr1 GTX 1050 Ti 1280x720:
high 9.94 ms GPU, medium 9.24, low 3.73.

High enables `r_om_terrain_smooth` and `r_om_natural_slopes` on GL3 and GLES3.
Minimal, Low and Medium disable both; Custom leaves both alone. The separate
`r_om_terrain_preset` tracks the last selection so an existing High profile
gets just these keys once, without reapplying other settings. See
`tests/ENG2/terrain_preset.cfg` and `tests/ENG2/terrain_preset.py`.

## Lamp shadows on 16-unit GPUs

The lamp shadows needed texture units 16 and 17 (18 units); GLES guarantees 16 and mobile GPUs report exactly that,
so they were always off there. With fewer than 18 units they now use 11 (compare) and 7 (raw depth for the blocker
search) - the units the world, Ghoul, volumetric fog and beam shaders leave free; the fog and beam passes read the
depth copy on unit 3 instead of 7. `r_om_lshadow_compact 1` forces that layout on desktop (read at renderer start):
arm1 shop with a character, normal vs compact 0.67 % of the pixels differ, normal vs normal 0.61 % (noise); fog and
beam maps (kos1, ger1, arm2) unchanged; no GL errors. r_om_lshadow_info prints the units.

## r_om_csm_depth16: 16-bit sun cascades

The cascade array (2 x cascades layers: the static cache and the dynamic copy) was DEPTH_COMPONENT24, stored as 32 bit:
2048 x 2048 x 8 = 128 MB. The cascades are orthographic, their depth is linear over the light range, and 1/65536 of
it is far below `r_om_csm_bias`; `r_om_csm_depth16 1` (default) halves the memory. ger1 (sun active in the first spot,
two shots): 82.3 / 84.6 dB against 24 bit, no acne, the same csm time. `r_om_csm_info` prints the size, depth and
memory. The cascades stay off where the lightmaps hold no sun (omlight's fit, e.g. kos1 sun 0) or no sky is in the PVS.

## r_om_worldvbo: the world's vertices in a static buffer (roadmap phase 2.1)

Until now every visible world face copied its vertices (44 bytes each) into the batch arrays and the stream buffer
every frame. With `r_om_worldvbo 1` (default) the polygons of the world model and its inline models go into one
static vertex buffer when the first face is drawn after a map's lightmaps are built (tsr1 73k vertices / 3.1 MB,
kos1 82k / 3.4 MB); a face then adds only its fan as 32-bit indices. Batches keep their order; a batch carries its
source (`gl3drawCmd_t.src`) and the flush switches between the world VAO and the stream VAO where it changes.
Faces that stay on the stream path: dynamic light flags this frame (the static copy has none), liquids (warped
texture coordinates), sky, several polygons. Rebuilt on a new map (GL3_LM_BeginBuildingLightmaps) and with a new
context.

Checked: the same frame with the cvar toggled 3 frames apart at a fixed spot (tsr1 max difference 6 / 255, ger1 11,
sib1 only the falling snow and a flickering flare); 13 maps with the GL debug context: no errors, the shader
recompile warnings as before. CPU world time per spot, A/B on tsr1 + sib1 (GTX 1050 Ti): 0.13 / 0.14 / 0.56 / 2.62 /
3.16 / 0.51 / 0.49 / 0.39 / 2.90 / 4.75 ms -> 0.13 / 0.15 / 0.52 / 2.17 / 2.81 / 0.40 / 0.41 / 0.38 / 1.97 / 3.85;
the GPU time unchanged.

## r_om_postaa 2: SMAA 1x

The post antialiasing slot (`r_om_fxaa`: -1 auto = without MSAA, 0 off, 1 on) now runs SMAA 1x by default
(`r_om_postaa` 2; 1 = the FXAA above). Orthogonal patterns only, as the reference's MEDIUM preset (Jimenez et al.
2012, no diagonal or corner detection): luma edges with local contrast adaptation into an RG8 target, blending
weights from the area table into an RGBA8 target, neighbourhood blending into the window (or the upscale target).
The area table (80 x 80 RG8, offset 0 of the reference's AreaTex) is computed at start from the reference
generator's orthogonal formulas, the line searches walk the edge texture texel by texel (up to 32 pixels) instead of
using the search table - no third-party binary data. Checked against the generator's geometry: a one-pixel step
gives 0.125, the pixel next to the step of a 4-pixel line 0.375, maximum 0.5.

tsr1 / ger1 / sib1, a still camera, no MSAA, one run: FXAA changes 3.8-15.7 % of the pixels, SMAA 4.5-11.4 %; both
remove the staircases, SMAA keeps the textures sharper. GTX 1050 Ti 720p, post pass per 200 frames: off 0.81 /
0.86, FXAA 0.86 / 0.89, SMAA 1.02 / 1.09, off again 0.93 / 0.87 ms (about +0.05 FXAA, +0.15 SMAA).

The cvar was first named `r_om_aa` - that name is the anti-aircraft fire of the weather (r_om_aa_maps, kos1-3), two
file-scope declarations of one variable; renamed before release.

## Video menu: RENDER SCALE AND SMOOTHING

`menus/om_video.tbl` has a section for these: quality preset (`r_om_preset`), render resolution (`r_om_renderscale`:
Performance 50 %, Balanced 59 %, Quality 67 %, Ultra Quality 77 %, Native), upscaler (`r_om_upscale`: FSR 1.0 /
Catmull-Rom), upscale sharpening (`r_om_upscale_sharp`), post antialiasing (`r_om_fxaa`) and its method
(`r_om_postaa`: SMAA / FXAA). The rows are shown while the renderer registers the cvars; `r_om_preset` is now
registered at renderer start (before, only on the first 3D frame, so the row would be hidden in the main menu).

SMAA / FXAA on five more maps (same method): kos1 9.5 / 9.9 % of the pixels changed, nyc1 8.2 / 8.5, irq3b 1.3 /
1.7, sud1 5.3 / 5.7, jpn2 3.9 / 4.6; no GL errors. The video menu section was checked on screen (menu main ->
video, scrolled): all six rows with their labels and values.

## Frustum clip flags in the world walk

RecursiveWorldNode passes a mask of the four frustum planes: a node wholly in front of a plane clears its bit, its
children skip that plane (their bounds lie inside the node's). Same frames on tsr1, kos1, sib1, ger1, irq3b, nyc1;
the CPU gain is within the noise of this machine (the frame CPU time is mostly the wait for the GPU).

## Pass on all 75 maps (2026-11-05, this build)

32 SP + 43 DM maps, hidden test windows, GL debug context: 0 GL errors, 0 undefined-behaviour messages, the static
world buffer built on every map with a world. The anomaly flags (flat / orange shots) are the same spots as in the
first pass (a camera in a wall or in thick fog). Average over the SP maps against the first pass: GPU 5.35 -> 5.30 ms,
CPU 3.96 -> 3.95 ms (noise either way per map). Eleven DM maps have no info_player_start (irqdm1, jpndm2, kosdm1,
nycctf1, nycdm1, raven, sibctf1, sudctf1, suddm1-3): started in single player the game stops with "Couldn't find
spawn point", as the original does; the harness starts them with deathmatch 1.


## r_om_pbr_models: physically based light on Ghoul models (gl3_ghoulemu.c omLitPBR, 2026-11-10)

* The per-pixel path (r_om_ppl_models) with omPPL 2: the same Ghoul lights, Lambert diffuse, GGX specular (Smith,
  Schlick) added after the texture (glossy SoF materials - specular in the material - get a texture-coloured, metal
  highlight at half the material's level; the rest a dielectric sheen, roughness 0.65), no clamp to 1, lamps fading
  to 0 over the last quarter of their radius (GL's 1/(1+d/r) was still half bright at the cut: light jumped).
* Surroundings in the gloss: the r_om_probes cube maps (desktop, units 24..27, GL3_Probes_Uniforms once per frame),
  else the ambient cube along the reflection.
* r_om_pbr_sun (0.8): the sun (or moon) of the CSM as a directional light where the static shadow map lets it
  through (not the dynamic layer: self-shadowing), ambient x (1 - 0.3 x sun) there. Only while the CSM is active.
* GL3_SoF_LightPoint (floor light of models and effects) blends the 8 corners of the 32-unit grid (solid corners
  left out) instead of one value per cell: walking characters no longer step in brightness.
* r_om_pbr_models 0 brings the GL 1.1 emulation back; values above 1 scale the specular.

## r_om_glass: see-through glass with refraction (gl3_glass.c, 2026-11-10; owner: "glass transparent with refraction, replace completely")

SoF glass is a translucent texture of material 37: one flat dark grey alpha over the pane (0.36-0.72), frames and
wire solid, cracks as holes - blended, every window was smoked film. Now (world faces of the sorted pass and the
0x800 faces of inline models: breakable windows are brush entities, DrawInlineAlphaFaces):
- the pane's colour and alpha are measured from the texture when it loads (GL3_Glass_PaneStats: the most common
  alpha between holes and solid); alpha above it is frame/wire/dirt (drawn lit as before), below 0.03 a hole;
- the scene drawn so far is copied (GL3_Post_GlassCopy, full size; half on phones) and refracted: low waves of drawn
  glass plus the texture's gradient, scaled with the distance behind the pane, a little per channel, never from
  what is in front of the pane; tinted by the texture's hue (not its darkness), Fresnel F0 0.04 reflection of the
  probes (phones: the light around the pane), GGX-like lamp highlights, frosted under lighter smudges;
- premultiplied blend: colour replaced, emissive dimmed only by the solid parts; the material target is cleared
  (the old blend did too) - else the SSR pass, which runs after, drew the floor glints behind the pane unrefracted
  over the glass (owner: "strange glints on the floor through the glass").
- Cost: the first version copied the scene again for every pane over the union box of the panes drawn since the
  last copy - a window grid covered its own panes, up to 8 copies a frame, each an MSAA resolve + blit + depth blit
  (~0.7 ms each at 1080p; owner: "glass cuts FPS hard"). Now the boxes are kept per pane (touching panes do not
  count), at most 2 extra copies (none on phones), and at full size the MSAA resolve is the copy. kos2 window view
  1080p: 12.5 vs 12.1 ms GPU with r_om_glass 0.
Cvars: r_om_glass (1; 0 the old blend), r_om_glass_refract (1), r_om_glass_tint (0.35), r_om_glass_reflect (1).

## Effects pass 1 (owner: "Q2-era effects: smoke, fire, explosions - do it properly, mind the FPS; smooth every square and unevenness under anything luminous", 2026-11-10)

Gallery: jpn1 start, every weapon fired (`fxgal.cfg`), and `om_fxplay <effect> [dist] [up]` (new console test aid,
client fx module) to start an effect in front of the eye.

* **r_om_smoothnormals** (gl3_smooth.c, map load): smooth vertex normals for the world and each inline model. A
  corner takes the normals of faces touching that point (on the polygon or an edge: T-junctions count) within 60
  degrees; a neighbour weighs at most its area over the face's own, so a big wall next to a small bevel keeps its
  normal, columns and arches round off. jpn1: 7019 corners. Basis for every light/highlight on the world.
* **r_om_dlight_model 1** (gl3_shaders.c omDlightsNew, folded in as gl3_shader_pdl 2): the dynamic lights of muzzle
  flashes, fire and explosions as lights - window `1 - x^2(3-2x)` in the squared distance over the SoF radius (half
  the light at 0.7 R, as SoF's linear rule), wrapped N.L on the smoothed normal, a GGX highlight by the face's
  material (r_om_dlight_spec), added in linear light after the colour table. SoF's rule added them before the table
  and clipped the sum at 255: the flamethrower flooded the ceiling flat in its colour. Eye in omTexDim.zw / omPdl.w
  (unused by the new model). Cost: flamethrower firing 9.7 vs 9.7 ms GPU. r_om_dlight_spec -1: debug view of the
  normal where a dlight is flagged.
* **r_om_fxvolume 1** (gl3_fx.c FxVolumeVerts): unlit alpha-blended puffs (r_om_fxlight's smoke) drawn as a fan of
  five points around the centre (no diagonal crease between two triangles of a card), lit as a ball: the light
  sample turned by the ambient cube along a sphere normal per point, plus a signed term toward each dynamic light
  (mean unchanged). SoF's gun smoke is nearly transparent, so the change is small; CPU only.
* **r_om_fxsoft 1** (gl3_ghoulemu.c): additive passes of effect models (the explosion ball is a low-poly Ghoul
  sphere, its polygon outline was the worst "Q2" artifact of an explosion) fade toward their outline
  (|N.V|, smoothstep 0..0.55; unlit effect models have no normals: the direction from the model origin) and where
  they cut into the world (scene depth, 16 units). The view weapon (own depth range) is left alone - muzzle flashes
  unchanged. r_om_fxsoft_debug 1 prints the blend of the next 60 blended Ghoul passes.
* Soft particles (r_om_softparticles) stay off: the explosion's hard edge was the model, not the sprites.

## Baked light highlight (r_om_deluxe, owner's point 4, 2026-11-10)

* omlight already stores per lightmap sample the mean light direction and its directional share (cache version 2).
  gl3_relight.c keeps that block for the loaded map (also when the map's own lightmaps are used: loose fit or
  guard), gl3_lightmap.c builds an RGBA8 atlas of the same layout as the lightmap pages, bound on GL_TEXTURE10.
* World shaders (omDeluxeSpec): lightmap x directional share x GGX (D F, Kelemen V) along that direction, on the
  smoothed normal, reflectivity/roughness from omMaterial, roughness >= 0.15 so the 16-unit grid never shows.
  Where the r_om_ssr lamp glints already light floors, 0.4 of it. No 1/pi in D: SoF draws diffuse as lightmap x
  texture, so the lightmap holds E/pi (with the 1/pi the highlight stayed under frame noise).
* r_om_deluxe 1 default (strength; 3 is already too much), 0 off, -1 shows the directions, -2 the highlight alone x10.
  PC only (GLES builds without the atlas). Cost: kos1 1080p, one run on/off/on 8.76/8.76/8.90 ms GPU.
* The dynamic light highlight (omDlightsNew) lost its 1/pi too and uses the same Kelemen visibility (0.25/(v.h)^2).

## Wet blood marks (r_om_wetblood, owner's point 3, 2026-11-10)

* An alpha-blended mark used to write "no material" to the reflection target and erased the reflectivity under it.
  Blood marks (sprite bld*, *blood*) now write a wet material (reflectivity 0.45 x r_om_wetblood, roughness 0.18):
  the traced reflection and the lamp glints run over fresh blood. Other marks unchanged.
* Test aid `om_decal <sprite> [size] [alpha] [r g b]` (client fx): a mark where the view meets the world.

## Walls that must not shine (owner, 2026-11-10: "how can painted brick shine?", kos1 walls)

* Both highlights (baked r_om_deluxe, dynamic lights) now follow the class reflectivity: smoothstep(0, 0.2, refl)
  for the baked one, 15%..100% for the dynamic one. Damp sewer walls (refl ~0.03 from their dampness) had got a
  full dielectric highlight.
* om_materials.txt reviewed by eye for the glossy classes: concrete block (jpn1 kitchen 1_kitchblock*), white
  plaster (2_cleanwall1*), a slab and old planks were sorted as tiles/varnish/polished - now stone/wood/
  smoothcon (22 textures). The metal class (618) is not reviewed yet.

## r_om_motionblur: camera motion blur as a film shutter (goal: "Kojima-level cinematic effects", 2026-11-10)

* Composite pass (gl3_post.c MotionScene): the depth of the finished view (copied at EndView, the view weapon
  included) gives each pixel its view-space point (analytic: P00 P11 P22 P32 of the symmetric frustum); the
  previous frame's view-projection x the inverse view takes it to where it was. Up to 8 taps along that motion,
  centred and jittered per pixel (interleaved gradient noise), averaged in linear light (squares - the target
  holds display-encoded colour). Pixels nearer than 24 units (weapon, hands) are neither blurred nor sampled.
* r_om_motionblur = shutter as a share of a 60 Hz frame (0.5 = 180 degrees, 1/120 s): blur = motion x exposure /
  frame time, so it does not depend on the frame rate. r_om_motionblur_max caps the length (0.035 of the view).
  No blur on a cut (eye moved > 96 units or turned > ~45 degrees in a frame), with night vision, gl_ztrick.
* Captured right after SetupGL (GL3_Post_CaptureView), before a weapon's own projection.
* Test aid r_om_motionblur_test N: as if the camera had turned N degrees (N > 0) or moved -N units forward (N < 0)
  since the last frame - repeatable on a still frame. Real motion checked with a generated r_om_campath turn.
* Cost (1080p, composite pass, one run on/off/on): still camera 0 (one depth fetch, early out), 1 deg/frame
  +0.15 ms, 3 deg/frame +0.29 ms (taps by length: one per ~5 px, 3..8; was +0.75 ms with 8 fixed taps and pow).
* Presets: minimal/low 0 (phones), medium/high 0.5. Menu: Colour -> Motion Blur.

## The white wall over arm1's street: a map hole, rain feedback (r_om_skyfill, 2026-11-11)

* What it was: at omsetpos -408 46 109 -99 6 the map has a hole (no face at all along those rays, BSP face test).
  Nothing redrew those pixels, so they kept old frames (Quake's hall of mirrors: one second after the start the
  "SKY'S USED BOOKS" sign of the spawn view was still there), and the rain drops, which show the last frame
  (r_om_ssr's colour copy) x 1.3 plus its blur x 1.1, raised that stale image frame by frame to white - also
  reflected by SSR in the wet street. Found by: the white grew over seconds after r_om_ssr 1 (facade mean 14 -> 102).
* r_om_skyfill 1 (gl3_warp.c): the whole sky box after the world, depth-tested - it fills only what the world left
  at the clear depth (sky faces, holes); covered pixels fail early. The hole now shows the painted New York skyline.
* Rain drops: behind x 0.7 + blur x 0.25 (gain under 1, the loop through the last frame always converges) + the rain
  colour x 0.25 (not fed back) for their sheen.

## r_om_lens: chromatic aberration, flares, lens dirt (2026-11-11)

* All in the composite pass, no new targets. r_om_lens_ca: red and blue sampled apart along the radius, offset ~ r^2
  (none in the middle, early out under 0.5 px), 2 fetches. r_om_lens_flare: three ghosts of the bloom image mirrored
  through the centre (the bloom holds only emissive light - lamps, flashes, fire - so nothing else flares), each its
  own tint and scale, fading to the image edge, plus a thin halo ring at 0.42 of the height. r_om_lens_dirt: the bloom
  x (1 + dirt x smudge mask), the mask two octaves of value noise thresholded into blobs, evaluated only where the
  bloom is above 0.02.
* Cost (1080p composite, one run): all on +0.14 ms (0.70 -> 0.84), CA alone +0.04 ms. The first dirt mask (3x3 cells
  of random discs, 36 hashes a pixel everywhere) cost +0.6..0.9 ms.
* Defaults 0.5 / 0.35 / 0.3 (medium, high presets); minimal / low (phones) 0. Menu: Colour -> Lens Flares,
  Chromatic Aberration.

## r_om_hitfx: the screen tint in the composite, hits as a dark red vignette (2026-11-11)

* Before: r_newrefdef.blend as a flat 2D fill over the finished frame and the HUD (a hit: the whole screen red).
* Now the composite takes it (gl3_fx.c draws no fill when GL3_Post_TintHandled): a red tint (r > 1.5 g, 1.5 b) is a
  hit - colour drained (x 0.7 of the strength), the middle a little warmer, the edges (radius 0.18..0.95) sink into
  a dark red; a short chromatic aberration pulse (lens CA + 4 x strength). Any other tint (pickups, water) is the same
  mix the fill gave, under the HUD. Night vision and r_warnings keep the fill. Cost: none measurable (ALU only).
* Test aid r_om_hitfx_test r,g,b,a (commas: `set` takes one word) forces the game's tint every frame.

## r_om_dof: depth of field in cut scenes and through the scope (2026-11-11)

* When: cl_cinematicfreeze (the game's cut scenes) or fov_y < 50 (zoom; the sniper scope starts at fov 60 = fov_y ~47, normal 95 = ~78); r_om_dof 2 = always (test). Not in normal
  play - a first-person fight needs a sharp frame.
* Focus: a 1x1 pass takes the nearest of 3x3 depths in the middle of the frame (past 24 units: not the weapon), read
  back through two pixel buffers a frame apart (no stall) and eased on the CPU in 1/distance (a focus ring turns in
  diopters), ~8/s; a jump after a pause (a cut) is in focus at once.
* Blur (composite, DofScene): circle of confusion = aperture x |d - f| / d px (scope 14, cut scenes 9 at 1080p, max
  14), 8 taps on a golden-angle spiral over the frame's mip chain (generated only while on; lod = log2(coc x 0.45)),
  linear light; a nearer tap counts only where its own circle reaches the pixel, so a sharp subject does not smear
  over the blurred background. Motion blur is off while the depth of field is on.
* Cost (1080p, whole frame out of focus, worst case): 16 full-res taps +1.4..2.1 ms; with the mip chain and 8 taps
  +0.6..0.9 ms. Only in cut scenes / zoom.
* Presets: medium/high on, minimal/low off. Menu: Colour -> Depth of Field.
* Follow-up: the circle of confusion now scales with the focal length squared (aperture x 3 px / tan^2(fov_x / 2)):
  at 90 degrees 3 px, under 40 degrees the 14 px cap. The fixed 9 px made the tsr1 intro's high wide shots look like
  a tilt-shift model; now wide shots stay nearly sharp and long lenses (close-ups, the scope) blur the background.
  Checked on the tsr1 intro (cl_cinematicfreeze 1 there).

## Survival: Blood Night sky

* Only while configstring 3553 announces combat, `cl_view` derives a smooth
  1.5 s onset from the wave start and interpolated game clock. The sky alone
  eases out for one second on victory; defeat cancels it. The intensity
  travels in local `RDF_NIGHT_MASK` bits, not playerstate or saved cvars.
  `omBloodNight` in the GL3/GLES sky shader colours the lower sky before the
  opaque fog override, protecting bright windows. No post pass or flashes.

## r_om_skyflow: drifting cloud masses over the painted sky (2026-11-11)

* The sky box shader has its own vertex shader now (vertexSrc3Dsky: the direction of each vertex, the sky's rotation
  included). A layer of value-noise fbm (3 octaves, each drifting at its own speed) on a plane overhead (direction /
  its height: continuous across the faces) lightens and darkens the painted sky (x 0.6..1.4), only above ~5 degrees
  (a painted skyline stays). Wind direction from the sky's name (fixed per sky), 0.03 plane units a second; rotating
  skies (trn1) keep their own motion. Cost: sky pixels only, ALU.
* Tried first and dropped: a flow-map drift of the painted clouds (two phases half a cycle apart) - invisible at a
  small drift, doubled the clouds at a visible one.

## Aggregate cost of the cinematic pass (2026-11-11, 1080p, camera turning 1 deg/frame, one run on/off/on)

* Motion blur + lens + sky fill + sky layer: arm1 +1.0 ms before the change below, +0.5..0.8 ms after; jpn1 within
  noise; kos1 +0.3 ms. Still camera: motion blur costs nothing.
* The motion blur / depth of field depth copy at EndView is skipped when SSAO, SSR or the rain already copied the
  finished depth (P.depthfinal; all run after the sorted pass, the view weapon is in it) - the weapon stays sharp.

## r_om_capsule: soft contact shadows of bodies instead of the Ghoul blob (2026-11-11)

* Each body near the eye is a capsule, the world shaders (both lightmapped ones) darken the baked light by the
  occlusion of a sphere at the capsule's nearest point: cos x (1.4 r)^2 / l^2, cut at 5 r, x 0.85 (omCapsuleAO). It
  lies on what the body stands on (a table, a step), follows the surface normal (a wall beside a body darkens a little,
  the wall behind the camera not) and never spills like the flat blob quad. The blob is not drawn for such bodies.
* Bodies: Ghl_Bounds of a character spans its whole animation (about 200 x 200 x 104 - such a capsule darkened the
  floor around a grunt; the exact box of the pose, exact = 1, returns nothing). A Ghoul model with such a box is a
  body placed by its origin and the floor under it (WorldTrace down 128): upright 64 high, r 11; lying along its yaw
  where the origin is within 14 units of the floor. Props keep the blob (a fish's capsule smudged the jpn1 table).
* The world is drawn before the models: the capsules of the last frame (8 nearest within 1500 units) are used.
* Cost: world pass +0.1..0.3 ms (jpn1 kitchen, 1080p). Presets medium/high on, minimal/low off; GLES default off.
* Debug: r_om_capsule 2 prints the capsules once a second, 3 the boxes, 4 every Ghoul entity and the entity list.
* Corpses (checked on kos1: grunt killed with omkill, origin 11 units over the ledge): the lying capsule is built
  along the body's yaw directly, r 9, half-length 26 - the axis-aligned box of a body turned 45 degrees is square and
  was refused by the size test. The ground under the legs darkens; r_om_capsule 3 prints every model's box.
* The metal class (619 textures) reviewed by eye too: shelves of goods, paintings and coats of arms of the castle
  dining hall and a poster went to picture, a stone wall with arches, a fireback painted as masonry and a concrete
  wall to stone (9). Steel walls, vaults, ship panels, appliances and tables stay metal.

## r_om_nightvision: an image intensifier tube instead of the green noise multiply (2026-11-11)

* Before: the frame multiplied by a 64x64 green noise texture rebuilt now and then (gl3_fx.c), a flat green.
* Now in the composite (gl3_fx.c skips the multiply when GL3_Post_NVHandled): luminance x gain, rolled off
  (l / (1 + 0.35 l)), a P43 phosphor (0.55, 1.0, 0.42), scintillation noise per pixel and frame (stronger in the
  dark), the round field of the tube (radius 0.42..0.62 of the height), a faint flicker, the power-up surge (to 1.8 x
  over 0.35 s, settling by 1 s). Cost: composite +0.01 ms. Test aid r_om_nv_test 1 puts the goggles on.

## Aggregate cost on five more maps, capsule optimisation (2026-11-11)

* All new effects on/off/on (1080p, camera turning 1 deg/frame): jpn2 +0.46 ms, sib1 +0.3, irq1a +0.2, ger1 within
  noise; tsr1 +0.8..1.6 - the world pass +0.65 ms: its intro has eight bodies in view and the world shader looped over
  eight capsules per pixel.
* Capsules now: a bounding sphere per capsule (middle, (half length + 5 r)^2, omCapS) rejects a pixel before the
  segment math; a capsule whose reach is outside the view frustum is not sent; r_om_capsule_max 4 (nearest bodies).
  tsr1, comparable segments: world pass 4.23 ms with capsules, 4.19 without.
* Muzzle-flash shadows (left from the owner's point 2) are not done on purpose: a cube of depth maps per shot is the
  cost of a lamp shadow per frame of fire, and neither MGS5 nor Death Stranding casts them.
* Exact cost with a fixed load (test aid r_om_capsule_test N: N bodies in a row 100 units ahead; arm1 street, still
  camera, 1080p, r_om_capsule_max 8, A/B alternated): world pass 4 capsules 3.63 / 3.35 ms, 8 capsules 3.63 / 3.86,
  none 3.58 / 3.83 / 3.63 - within the run's noise (+-0.25 ms) even at eight after the sphere early-out.

## r_om_holes: bullet holes with depth (owner's point 3, 2026-11-11)

* A bullet hole mark (sprite bhole*, not the glass crack) gets the world's up projected into its plane, in its
  texture axes (gl3_fx.c DecalRelief; BillboardVerts lays s along sA + cB, t along cA - sB): length 1 on a wall, 0 on a
  floor or ceiling. The effect shader takes the hole's depth from the texture (coverage x darkness), its slope from
  two neighbour texels, and lights it from above: the lower inner wall faces up and catches the light of the spot
  (the mark's vertex colour) as a lip, the upper one sinks into shadow. A painted hole now reads as a crater on the
  arm1 brick wall (om_decal bhole_mtl / bhole2 / bhole_wd). Cost: two texture fetches on the holes' own pixels.
* First version only multiplied the colour: a dark hole changed by one grey level - the lit lip is what shows.

## r_om_taa: temporal antialiasing (2026-11-11; the one signature of the Fox Engine / Decima frame we lacked)

* SetupGL jitters the 3D projection by Halton(2,3) x 8 (GL3_Post_TAAJitter; the weapon's own projection is not
  jittered). The composite goes to the FXAA texture; TaaEnd blends it with the history reprojected through the
  finished depth (unjittered matrices; nearer than 24 units = the weapon: no reprojection), the history clipped to the
  current 3x3 variance box (1.25 sigma), current weight 0.1..0.3 by the motion, sharpened against the neighbourhood
  mean inside its range (+0.35); a cut drops the history. FXAA / SMAA do not run under it.
* r_om_taa -1 (default): only without MSAA - over 8x MSAA it mostly softened the frame; 1 always, 0 off. Presets:
  medium/high -1, minimal/low 0. Menu: Render -> Temporal Antialiasing.
* Cost: +0.1 ms (1080p). Laplacian energy of an arm1 crop (bricks, fence, sign): no MSAA + TAA 688, SMAA 401, none 475,
  MSAA 8x 445 - TAA keeps the texture detail that SMAA blurs. Fast drops leave a faint trail (reads as motion blur).

## r_om_sss: light through skin (2026-11-11; the last feature of the Fox Engine / Decima list)

* The PBR model shader (gl3_ghoulemu.c omLitPBR) gathers the light that wraps past the terminator,
  (n.l + 0.5) / 1.5 - n.l per lamp (omScatter); after the texture, a skin texel (red over green over blue, not grey,
  not white) takes it with the red of blood under it (1, 0.42, 0.28) x 1.6. A shaved head under the arm1 shop lamp:
  the rim where the light leaves turns warm instead of grey; 2 is already orange. ALU only on model pixels.

## Owner's bug round (2026-11-11): glare, 30 fps, shadows, tessellation, tunnel sky

* Lens glare (tsr1 car windows "glare into the eyes"): the ghosts and halo mirrored the whole bloom image - a room
  with many lamps got a veil. Ghost sources now pass a soft threshold (only cores that stand out), the ghosts and the
  dirt are scaled by 1 / (1 + 10 x the glow of the frame) (nine fixed bloom taps), the dirt lights only under strong
  light; the glint streak re-adds less of the lamp (0.6 -> 0.25) and is shorter. tsr1 platform mean brightness with
  the lens on was +13 % over lens off, now +1..2 %.
* jpn1 club 30 fps: each aquarium pane (8, r_om_glass) cleared the "water copy" flag, so every water face after it
  copied the whole view again. The water copy now stays valid (only its texture unit is re-bound): club GPU 11.9 ->
  9.2 ms, ents 4.9 -> 2.5 ms. The glass copy covers only the pane's screen box (+0.04 for the refraction), the far side
  of a glass brush is not drawn. r_om_glass_debug 1 prints the panes.
* r_vsync 1 is adaptive (swap interval -1, strict 1 as a fallback): a frame a little over 16.7 ms no longer drops to
  30 fps; r_vsync 3 = strict vsync.
* Round props (om_round.txt) with split normals (jpn1 trash cans, 34 triangles): the corners get the mean normal of
  the faces there before the PN tessellation, and round props keep the full level at any size. r_om_tessdebug 2/3.
* r_om_capsule: a body only loses its ground blob when its capsule is among the ones the world shades with this frame
  (before: past the nearest four it had no shadow at all - the tsr1 intro walkers' shadows came and went), the
  selection keeps last frame's bodies (distance x 0.5). The contact shadow is tighter: r^2 / l^2, fading 2..3.5 r,
  strength 0.7 (was 1.4 r wide to 5 r, 0.85: "the shadows are too big").
* r_om_skyfill inside an opaque fog (tsr1 train tunnel showed the city skyline through its gaps): when no real sky
  face is in view the sky box still fills the holes, but with the colour of the eye's fog (omSkyScale -1 + omSkyFill,
  GL3_Fog_ViewColor) - with or without the volumetric fog the gaps read as fog (left unfilled they kept old frames).
* Test aid: console `cinskip` skips a running cinematic (engine).

## irq1a shadows and sun rays (owner, 2026-11-11: "shadows across half the map, come and go; the sun washes out")

* The long streaks across the courtyard were lamp shadows (r_om_lshadow) from light 691: intensity 5000, reach 1200,
  138 units above the ground, _falloff 1 - the mapper's fill standing in for the sun. A linear or 1/d light of more
  than 1500 is no longer a shadow lamp (the sun's shadows are the cascades'); 1/d^2 lamps stay (jpn2's lobby ceiling,
  15000-45000, _falloff 2: all 821 jpn2 lamps kept, irq1a 876 -> 875). Lamp shadow tails also fade with the distance from the
  caster (full to 48 units, gone at 160): far from the caster the room's fill owns the floor.
* r_om_capsule no longer removes the Ghoul ground shadow (only the nearest bodies have capsules - the others' shadows
  came and went as one walked); the capsule's strength is 0.5 under it.
* r_om_skyrays at half the former gain (the menu slider "Sky Ray Intensity" keeps its scale: 2 = the old strength).

## E18: thunderstorm as in MGS V (owner, 2026-11-13: "glow in the eyes, the lightning flashes, there must always be thunder")

Before: from the jpn2 elevator a strike changed the mean brightness of the frame by 0.5 % (74.4 -> 74.8 of 255): the
sky stayed as it was (the old whole-sky flash had been removed), the world light stopped at the window, and of every
quick second strike the first thunder was lost.

* Thunder (cl_view.c CL_Thunder_Frame): a queue of eight instead of one pending slot (a strike every few seconds, each
  thunder seconds behind it: the next strike overwrote the slot). 1.5..4 s behind the flash (distance / 3000 instead of
  / 1200, which put it 7..9 s behind, long after the eye had let go of the flash), volume 1.3 - d / 20000 clamped to
  0.7..1 (the old 1.4 - d / 3500 gave every strike at 6500..11000 units the floor of 0.4, under the downpour hardly
  heard). Checked at r_om_lightning_rate 8: 23 strikes, 20 thunders, the last three still on their way at the quit.
  `developer 1` prints each one ("thunder: ...").
* The clouds (gl3_shaders.c sky shader, omSkyBolt / omSkyRef): during a flash the sky's own pixels light up around the
  channel (a lobe of about 34 degrees, a bright core of a few degrees, a little everywhere): the painted clouds
  multiplied (more in blue: white light over the city's red glow) plus a cool glow. The open sky is told from what is
  painted on it (jpn2's towers) by the colour test of WXSkyMask (the mean colour of the up face), per pixel on the mean
  of 3x3 texels and on the texel itself: the painted towers stay dark against the flash, with their own edges. A
  fullscreen pass over the sky's depth (the first try) also lit the alpha-blended neon signs (no depth) white; the coarse
  mask of the bolt (1.4 degrees a texel) lit the sky in blocks; a test per texel alone lit the grain of the painted sky in
  speckles and the mean alone ringed the windows of the painted towers. GLES reads no sky back: jpn2's sky keeps its
  old look there (other skies light up as a whole).
* The glare: the channel's core is far above white in the float scene (flash x 4 x r_om_lightning_glare, was clamped
  to 1) and a soft lobe around the channel goes into the emissive target (gl3_post.c wx_flash_fs, sky pixels only), so
  the bloom and the lens ghosts carry the flash into the eyes; the exposure adapts to it as to any bright view.
* Through windows: glass (material 37 or the glass class) is no longer an occluder of the strike's shadow map
  (WXExtraGeometry); the flash lies on the floor of the jpn2 elevator in the shape of its window. The edge shows the
  2 units per texel of that map (3x3 PCF).
* Cvars: r_om_lightning_sky (1; 0 = the sky stays as it is, up to 4), r_om_lightning_glare (1; 0 = the old core).
  Test aid r_om_lightning_test 1 now holds the whole last strike (sky, channel, light) and stops new strikes.
* Cost: jpn2, 1600x900, a strike held: GPU 0.81 ms a frame with the new flash, without it and without lightning (100
  samples each, within 0.01 ms). The sky shader does nine more texture reads per sky pixel only while a flash lasts.
* Seen in shots and a recording (jpn2 elevator and outside it): the strike flickers three times in about 0.4 s, the
  frame's mean brightness rises 28 %. Window panes and wet facades reflect the lit sky (SSR), in a still frame as rings
  around the windows.

## E20: rain on windows (owner, 2026-11-13: "if it rains, there must be drops on the street side")

* gl3_glass.c, the clear glass shader: while it rains, a pane whose one side lies under the open sky gets water on it.
  GL3_Post_GlassRain (gl3_post.c) tests the pane's centre 12 and 32 units off along its normal, both sides, against the
  BSP column up to the sky (SKCPoint, the same test as the rain's own columns); the rain's density scales it. An
  inside window (both sides under a roof) stays dry.
* gRainDrops, in the pane's own frame (level across, down the pane; the same from both sides, so the drops do not move
  when the eye goes round the pane):
  - beads: small ones close together (cells of 0.45 units, radius 0.07..0.19) and a few bigger ones (1.4 units); each
    lands, sits and dries up over 4..9 s;
  - running drops: a column every 2.4 units, about half of them used, a drop every 30..80 units of a column, sliding
    5..14 units a second with a pause and a push (stick and slip), swaying a little; the trail above it is a lane
    the drop has cleared of beads, with a thin wet streak and small beads left in it. A level pane (a skylight) gets
    beads only.
  - Each drop is a small lens: the view through it is the scene around it turned over (the scene copy, offset by the
    drop's slope, up to 3 % of the screen), a little soft, darker at its rim; its slope tilts the pane's normal, so
    the Fresnel reflection and the lamp highlights sit on the drops' edges.
* First version: drops of 0.12..0.36 units looked like bubbles (three times real drops) with sharp turned-over
  pictures; the trails were lines of one or two pixels lost among the beads (the cleared lane makes them read).
* r_om_glass_rain (1; 0 none, up to 2), menu Video -> Effects -> Rain on Glass. Test aid r_om_glass_debug 2: the drops
  as colours (red cover, green slope, blue: rain on the pane).
* Cost: jpn2 elevator, the window about a third of a 1600x900 view: GPU 1.046 ms with the drops, 1.018 without
  (90 samples each). GLES 3: the same drops (Mesa, debug context, no errors).
* Also (E18): menu Video -> Effects -> Lightning Flash sets r_om_lightning_sky; Off takes the glare away too
  (bright flashes are not for everyone).

## E19: map fog per pixel, one fog for everything (owner, 2026-11-13: "redo the old fog of the maps, get rid of the old vertex fog")

Before: the fog of SoF's fog regions (33 of the 75 maps, mostly low dense layers over water, in sewers, on floors) was
an overlay drawn over the world faces that carry region polygons (per pixel with r_om_ppfog, but still only on those
faces), a far wall polygon 2000 units ahead, the linear fog of gl_fogmode 1, and for models and effects one fog value
per model and per effect (the Ghoul emulator's fog per vertex, computed on the CPU from the model's origin). What has
no region polygons stayed clear in the fog (sib1: a piece of a structure bright through it), the overlay left black,
torn holes and lines along the edges of its polygons (ger1 water, both renderers).

* One function, omRegionFog (OM_REGIONFOG_GLSL in local.h), for any point of the world: for each region of the frame
  the stretch of the view ray inside it - its box (the bounds of its region polygons) clipped by its slanted sides,
  turned inside by the box's centre; for the eye's own region the box only, as SoF used no planes there - gives
  D = L x L and SoF's alpha min((D - start) / range / 255, opacity), with its height falloff (from the end of the
  stretch), shimmer (the region's ten animated offsets) and the volumetric fog's dim of thin fog. Regions are laid far
  ones first. A region seen through fogs what lies behind it, as fog does (the overlay did not).
* Where: a full-view pass after the world (gl3_post.c GL3_Post_RegionFog, from the world's depth, sky included,
  scene x (1 - a) + colour x a, the emissive target dimmed); the effect shader (fogmode 2, 3 for additive effects
  that only fade; translucent world faces and water too), the Ghoul shader (the fragment's world position from
  omInvPV), the pane's own light in the glass shader. CompileShader puts the function into every 3D fragment shader.
* The table: GL_TEXTURE17, RGBA32F, 13 texels a row; row 0 the frame (count, dim, far wall region, the eye and its
  region, the regions of the frame), a row per region. gl3_fog.c PixFrame fills it at GL3_Fog_BeginFrame (regions not
  wholly behind the eye, the nearest eight); PixWall picks the far wall after the world walk from the faces seen, as
  the overlay did. Without a 18th texture unit, with gl_fogmode 2 or 3, r_fullbright or r_om_fogpix 0: the old fog.
* Mistakes on the way: a region without faces (box never set, kos1 region 8) taken as fog over the whole map turned
  the sky orange - such a region fogs nothing in SoF; the slanted sides clipped the eye's own region (sib1, a region
  over the whole map) and the distance came out clear; a far wall taken from any region in front instead of from the
  faces seen.
* Found on the way, not from this change: GL3_FX_LiqRipples set the water's rings while another program was bound
  (GL3_FX_SetState binds the effect program only when the batch is drawn): every water face after a model gave
  GL_INVALID_OPERATION (42136 in a 40 s ger1 run with gl3_debugcontext 1) and the rings went nowhere. It binds the
  effect program now; the run has 0 GL errors (GL 4.6 and GLES 3.2 on Mesa).
* Cost: ger1 water fog, 1600x900: GPU 1.498 ms per pixel against 1.491 ms with the old fog.
* r_om_fogpix (1; 0 the old fog), menu Video -> Map Fog (Modern / Original).
* Not checked: the effects in fog (the test smoke was gone by the shot), characters standing in fog, every one of the
  33 maps.
* A volume's polygons are sometimes separate pockets (tsr1 volume 8: a yard at one end of the map and a patch at the
  other). One box around both filled the clear corridor between them with that volume's colour. The per-pixel fog and
  the volumetric fog test each pocket; pockets more than 64 units apart stay separate, at most four boxes.

## B1: the effect gallery (2026-11-14)

The base of the effects list (docs/EFFECTS.md): every group played at fixed spots, the new and the original look shot
on the same frozen frame, the frame's GPU time in each look. Tool: `tools/fxgal/fxgal.py` with `gallery.json` (looks,
spots, groups); how to run it and the format: [tools/fxgal/README.md](../../tools/fxgal/README.md).

* Spots: jpn1 (a street at night under neon), kos1 (a dark sewer with a water channel), sud1 (a wooden tunnel under
  lamps), sib1 (a snow canyon by day); each with a view for effects on the floor or in the air and one at a wall.
* Groups: E1 to E17 but E16 (lava needs spots on its maps), 51 items: effects started by `om_fxplay`, weapons
  fired, marks. The looks: `new` (the High preset) and `orig` (r_om_fxlight, fxvolume, fxsoft, softparticles,
  dlight_model, holes, wetblood 0); each item done from now on adds its switch.
* How: the item is started, the game paused after its age; the pause stops the effects, the dynamic lights and the
  renderer's clock, so each look is set on that frame, shot after a second, and timed (`r_om_gputime 1`, median of
  the OMGPU lines). A look that changes what is simulated cannot be compared this way (the frame holds what the first
  look made); such an item will need a start per look.
* Engine aids (test commands, no effect on play):
  * `om_fxplay <effect> [dist] [up] [air|floor|wall] [loop]`: `floor` puts it on the ground ahead (short of a wall),
    `wall` where the view meets the world facing out of it; `loop` starts it again as a level's effect slot does
    (FX_PlayLoops, after the effect's repeat delay once the instance before fired everything; FX_RunEmitting is the
    test FX_SlotBusy used). The command now registers the effect's sprites, models and sounds: an effect the level
    does not use played with no picture (only its light, sound and mark showed).
  * `om_fxclear`: every running effect, particle, debris and mark gone (CLFX_ClearState), loops ended.
  * `om_after c<seconds>`: the client's time (cl.time, the clock of the effects). The game time of `om_after r`
    steps by 0.1 s server frames and the client lags it; an explosion age in game time missed the explosion.
* Found by the gallery, not changed: the effects age as fast as the frame rate above 60 fps. FX_AdvanceClock runs a
  full 1/60 s step and clamps the effects clock to the client's time, so every frame is one step (SPEC-400 Timebase,
  kept on purpose as 1.07f does: I5 "flame1/flame2"). The grenade's fire dome and shock ring, seen at 0.03 to 0.2 s at
  60 fps, are mostly gone at 0.1 s at 165 fps (the default limit follows the display) and gone at 0.02 s at 1000 fps.
  The gallery plays at 60 fps and reads the GPU time on the paused frame with the frame rate free.
* Also seen: the flame gun (E2) from the player's view is a yellow haze over the whole frame at 1 s, no stream.
* Cost on the owner's PC (RDNA4, 1600x900, High), jpn1: the frame without an effect 1.39 ms; with one, 0.01 to 0.05 ms
  more (explosions 0.01 to 0.03, a machine gun burst with tracers 0.05); the original look within 0.01 ms of the new.
* Run: about 10 minutes a map (695 console steps), about 40 minutes for the four, 416 shots. The script is split
  into files of 20 KB: one 73 KB file overflowed the 32 KB command buffer and nothing ran.

## B2: the effects in HDR today (2026-11-14, looked into; the item stays open for the owner's choice)

What the renderer does with an effect now (gl3_shaders.c effect shader, gl3_ghoulemu.c, gl3_post.c Grade, HDRExposure):

* The scene target is float (RGBA16F with r_om_hdr) but holds display-encoded values, as SoF's framebuffer did; it
  becomes light only at the end, in the grade: l = scene^2.2 x exposure. An additive pass (blend ONE ONE: effect
  quads, chains, additive Ghoul passes such as the explosion dome) adds texel x vertex colour, each layer at most 1.0,
  in that display encoding. So light is added where light does not add: a faint halo of 0.2 over a wall of 0.2 gives
  0.4 (0.13 in linear light) where the two lights together give 0.06 (0.28 shown) - a milky veil over what lies
  behind; and a core is only as bright as one layer, white is its ceiling, and the filmic shoulder (from 0.6) and the
  ACES camera seldom get anything above white to roll off.
* Glow: the same pass writes its colour x r_om_bloom_fx (1) into the emissive target (GL3_Post_EmisForBlend), dimmed by
  translucent faces drawn in front of it later. A fire glows as much as a lit panel of the same colour.
* Exposure: metered from the scene colour, effects included (log luminance, the centre counting more), eased at
  r_om_hdr_adapt 1.5 a second towards key 0.1, strength 0.35, within 0.7 to 1.6: an explosion in view darkens the rest
  a little over about a second. While paused the exposure stands (its clock is the view's time).

Ways to give the effects a brightness of their own:

* A. Bright cores past white (tried as `r_om_fxhdr`, taken out again): an additive pass that is a light gets
  1 + gain x smoothstep(knee, 1, max(r, g, b)) (r_om_fxhdr_gain 2, r_om_fxhdr_knee 0.55); the faint parts stay, the
  cores pass 1.0 in the float scene, the curve turns them white-hot and the glow grows with them. Specular passes of
  models are left out. Cheap (one multiply in two shaders), the draw order and everything that reads the scene stay.
  It does not remove the milky veil. GLES (phones) has no float scene: the uniform stays 0 there.
* B. Adding in linear light against the scene behind: the shader needs what is under the effect. A copy taken before
  the sorted pass lacks the models drawn in that pass (a muzzle flash over a character would be added against the
  wall behind the character); a texture barrier per batch works on desktop GL but not on the multisampled target or on GLES.
* C. The effects into a light target of their own, added in the grade in linear light: the right sum and the right
  exposure for every effect. The effects would drop out of what reads the scene colour (the traced reflections, the
  scene copy of the water, the temporal filter) unless those read the target too; the emissive target, which already
  has the occlusion by translucent faces, could become that target. Biggest change; best done with B4 (the motion
  blur of fast particles), which also decides where effects are composited.

A measured in the gallery (looks new and new + r_om_fxhdr 1, groups E1, E3, E5, E8, E10, E11, E12 at the four spots,
232 shots, gl3_debugcontext 1 without a GL error): hardly a difference. The cores were white already (stacked layers
past 1.0, the shoulder from 0.6), and past white the curve has nothing more to show; only the glow grows a little.
Cost up to +0.004 ms. So A was taken out again: what makes the effects look painted on is the faint part added in
display values, which only B or C change. On 2026-11-26 the owner chose C, and chose not to wait for B4. The
implementation is the next section.

## B2: additive effects as linear light (2026-11-26)

Option B (read the picture under each card) does not fit this renderer. On High the scene colour during the pass is a
multisampled renderbuffer, so there is nothing for the shader to sample and a texture barrier does not apply. Phones
have no float scene. The work lives in `gl3_fxlight.c` behind `r_om_fxradiance`, so one switch removes the attachment
and the shaders go back to today's display add.

What counts as a light:

* An effect quad with blend 2 (additive) always does.
* An additive Ghoul pass (destination `GL_ONE`, source `GL_ONE` or `GL_SRC_ALPHA`) does when it is unlit, or its glow
  is above 0, or the entity glow is above 0. A specular add (lighting on, no glow) stays a display add.
* A darkening or multiplying quad is not a light. It multiplies the light already stored, with the same colour it
  multiplies the scene by, so a stain in front of a flame darkens the flame instead of wiping it or ignoring it.
* The lamp halo is bloom only. Its colour mask includes the light target, so the halo never becomes a sharp sprite.
* Opaque and alpha-blended surfaces keep the wrapper's default write, `(0, 0, 0, alpha)`. An opaque face replaces the
  light behind it. Smoke dims it by `(1 - alpha)`. The blend is the one the draw already set: GL 3.2 has one blend
  function for every colour target.
* Mirrors, reflection probes and the water reflection have no light target (`GL3_Mirror_InPass` is set for all three).
  They keep the display add. Their pictures are then sampled as ordinary scene colour. A view that is not drawn into
  the post framebuffer (a menu model) also keeps the display add. The light target belongs to the scene framebuffer,
  and writing black into the window would hide the effect. Capture closes when the composite runs, so rain, beams
  and lightning, which are drawn after it, stay a display add.

How it is stored. The scene framebuffer gains attachment 3, RGBA16F. The draw-buffer list is four entries, and index 2
is the material target or `GL_NONE`. A fragment output of location N writes draw buffer N, so a three-buffer list
would pour the material output into the light. A captured fragment writes `pow(colour, hdr_gamma)` (`OM_FxCfg_Live`,
the same gamma the grade uses) and writes black into the scene colour, so the light is not added twice. Overlapping
cards sum, because the additive blend is ONE, ONE on every target. The bloom weight is the one already used
(`r_om_bloom_fx`, or the Ghoul glow). For a captured light the emissive target receives the display colour times that
weight, the same feed as 0.2.5. The linear colour stays in the light target only: putting it in the emissive target
dropped the lamp streaks under the glint threshold (owner 2026-12-04). Lamp bloom,
`SURF_LIGHT` and the grade's bloom add stay in display values. `r_om_bloom_fromscene` is not turned on.

Where it is added. Once, after SSAO and before SSR. SSAO has darkened the walls and not the fire, because the fire was
not in the scene yet. The composite is `pow(pow(max(scene, 0), gamma) + light, 1 / gamma)`, the scene alpha is kept,
and the output is clamped to 64, the same ceiling as the shader wrapper. A pixel whose light is 0 copies the scene
sample unchanged: the pow pair is not an exact identity, and a drift there would move TAA and the reflection history
of the whole frame. A NaN or a negative light sample is treated as no light. Rain, beams, sky rays, underwater, motion
blur, depth of field, exposure and the next frame's reflections then see the fire. Beams stay a display add on top of
that. Stretching fast particles along their motion is still B4.

Samples. With MSAA the light target and the copy used by the composite are multisample textures with fixed sample
locations, the scene renderbuffer is blitted into the copy sample by sample (`GL_NEAREST`), and the composite runs
once per sample (`gl_SampleID`, sample shading 1). The copy exists because a shader may not read a texture it is
drawing into; the light target is detached for that one draw and attached again. `glMinSampleShading` is loaded with
`GL3_GetProcAddress` (the context is 3.2, and glad does not export it). If the pointer is missing, the target is not
created: painting one sample across the pixel would wipe MSAA. Without MSAA both images are ordinary RGBA16F textures
and `texelFetch` reads them. A frame that captured nothing skips the pass, so a view with no additive light stays the
old picture. If the allocation or the framebuffer fails, the feature stays off until the size or the switch changes.
It does not try again every frame.

Where it stays off. The cvar is `r_om_fxradiance`, archived, default 1. It is not `r_om_fxlight` (that is lit smoke)
and not `r_om_fxhdr` (that was option A). Minimal and Low set 0. Medium and High set 1. The feature also needs the HDR
scene, so GLES and `r_om_hdr 0` keep the original add even when the cvar is 1. The menu row sits with bloom and is
marked `pc`, so a phone does not show a row that would do nothing. Setting the cvar to 0 rebuilds the scene targets
once, without attachment 3. The shaders see a zero uniform and take the old writes.

Not this item. Living flame and heat haze (B3), particles stretched over the frame (B4), the effect clock above 60
fps (still the 1.07f step), and redrawing the map's lamps.

Cost. One full-size RGBA16F target, plus a second of the same size that exists only so the composite can read the
scene. At 2560×1440 and 4 samples each one is about 118 MB. The pass is one blit and one fullscreen draw, and only on
a frame that captured a light.

Check, 2026-11-26, offscreen on arm1. Camera `600 120 -40`, yaw 90, pitch -18 (the shot file records the eye at
z -27). `om_fxplay environ/firelarge2 100 0 floor loop`. Window 1280×720, x=-1344, no focus, debug context, TAA and
motion blur off. Two runs at the same game time, `r_om_fxradiance` 1 and 0.

MSAA 4. The log says `r_om_fxradiance: linear light target 1280x720, 4 samples`. No shader, framebuffer or GL debug
error. The ceiling and the left wall match (mean difference under 0.01, no pixel moved by more than a few levels),
so a zero light copies the scene. In the fire crop the linear picture is darker by about 17, 23 and 22 in R, G and B.
The door behind the sprites stays readable. With the switch off the same sprites wash out to white. The run with the
switch off never creates the target.

MSAA 0. The log says `linear light target 1280x720, 0 sample`. The ceiling and the wall again match. The fire crop is
darker by about 13, 18 and 16. Same picture, no sample shading.

The box in `docs/EFFECTS.md` is ticked with this commit: the switch is on by default on High and the arm1 check above
is the in-game check. The gallery looks set the switch (`tools/fxgal/gallery.json`: `new` 1, `orig` 0). The menu row
is in `om_video.tbl` and needs a pak rebuild before it shows in the video menu. The console cvar works without that pak.

## B3: living flame and smoke (r_om_fxheat, 2026-11-28)

The stock effect files still decide when a flame or a puff of smoke appears, where, how big, what colour and how
long. The change is how that card is drawn (`gl3_fxheat.c`, the effect shader, `r_om_fxheat`).

* The texture boils along the card's own motion. A still flame still rises. Two nearby times of the same card differ
  inside the sprite, not only because the card grows and fades. Smoke boils the same way.
* The air above a hot card is a camera-facing column, not a stretch of the sprite. It refracts the colour already
  drawn (the scene copy the glass uses). The offset is dropped where the sample would hit nearer geometry, so the
  haze stops at a wall and fades out before the top of the column. Smoke does not heat the air. A cold card (dust,
  sparks, blood, a muzzle flash) is the original sprite: the kind comes from the effect's own name, and a cold token
  wins over the shared sprite (`sparkpart` is both a campfire and a spark).
* Edges of a living card fade where they meet the world. The signal-flare sprite stays hard. Stock size, timing,
  colour and sound are unchanged.
* A hot billboard (fire, flare, burn) is that same sprite shaded per pixel: a yellow core where the paint is
  dense, a darker red fringe, and a streak that scrolls along the card. Smoke on a fire effect stays the boil.
  `r_om_fxheat` 0 is still the original vertex tint.
* `r_om_fxheat` 0 is that original sprite: grow and fade, no boil, no haze. `-1` follows the preset. High, and a
  desktop preset left unset, turn it on. Low, Medium, Minimal and the GLES renderer leave it off. It also stays off
  when the scene copy is not available. The video menu row is Living Flame. The gallery looks set the switch
  (`new` 1, `orig` 0).
* Checked in game on arm1, stock `environ/firelarge2`, `environ/normalsmoke` and `environ/gb_dustcloud01` from
  `om_fxplay`, the same instance with the switch on and then off, twice. The door groove above the floor fire moves
  (mean residual about 14 and about 9, against a ceiling of about 1.4 that does not). The smoke column's interior
  swings both ways past the off-pair. The dust puff does not shift the ceiling. On Low the same fire is the original
  sprite and the wall beside it does not move. GPU time of that fire, same camera: 0.51 ms with the feature on,
  0.42 ms off.

## r_om_skyrays: the sudctf1 sun found again (2026-11-13)

* The painted-sun search (SkyPaintedSun) missed the ugan sky of sudctf1: its sun is painted 215 215 215, and the
  luminance 0.299 r + 0.587 g + 0.114 b in floats came out 214.99998, under the 215 threshold. The map's sun
  (_sun_angle 135 -80: azimuth 315, 80 degrees up) took over and the fan of rays stood about 19 degrees beside the
  disc (azimuth 35, 72 degrees up) - the very thing the search was written for. The luminance is now
  summed in whole numbers (a grey of 215 is 215.0).
* Checked: dm/sudctf1 at 1600x900, views at yaw 0, 10, 20, 35, 60: the fan comes out of the disc; the train sky
  (a "light" line) does not go through the search. Phones (GLES) still have no read-back and keep the map's sun.
