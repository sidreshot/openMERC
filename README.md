# openMERC

**English** | [Русский](#русский)

openMERC is an open-source (GPL v2) engine for **Soldier of Fortune** (Raven Software, 2000). It is written
clean-room on top of [Yamagi Quake II](https://github.com/yquake2/yquake2) and runs the original game data on
current systems: any resolution, widescreen HUD and menus, an OpenGL 3.2 renderer with optional modern effects,
and an OpenAL sound module.

> **Work in progress.** The engine, renderer, sound and menus are usable; openMERC's own game and player logic
> (mode B) loads and runs all 32 campaign maps but is not finished. Expect bugs - see [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

## Download

Ready-made packages for Windows (`openMERC-<version>-win32.zip`) and Linux x86_64
(`openMERC-<version>-linux-x86_64.tar.gz`) are on the [Releases](https://github.com/sidreshot/openMERC/releases) page.
Each archive goes straight into your Soldier of Fortune folder; the release notes and `openMERC-README.txt` explain
the rest. Both are built from the tagged commit by the [build workflow](.github/workflows/build.yml).

The Android version is available on [RuStore](https://www.rustore.ru/catalog/app/com.openmerc.game).

## You need your own copy of the game

openMERC contains **no files of the original game**. You need a legally owned copy of Soldier of Fortune (the GOG
release, or a retail CD updated to 1.07f). openMERC reads the game's `.pak` files from your installation and never
writes into it.

## Status

- **Engine**: all 75 stock maps load and render; Ghoul models, fog, terrain, sky, effects; save/load and level
  changes; console always available.
- **Graphics**: defaults at maximum quality; bloom on emissive surfaces, volumetric fog, soft sun shadows,
  per-pixel dynamic lights, soft particles and other effects, each with its own switch in the Video menu (some are
  still being tuned). On desktop GL3, High and the default desktop settings bring out scratches on metal
  and the grain of concrete, brick and asphalt as you approach. A rough highlight moves across metal
  map surfaces as you turn. Use `r_om_metal_sheen 0` to keep the scratches without the highlight,
  `r_om_microdetail_range 0` for the shorter range or `r_om_microdetail 0` for the original detail
  textures alone. On High or Custom GL3, light wraps around convex right angles on static
  map geometry. Use `r_om_bevel_wide 0` for a narrower highlight or `r_om_bevel 0` for sharp edges.
  With ambient occlusion enabled on these presets, `r_om_ssgi 1` adds colour reflected from nearby
  visible surfaces. This experimental option is off by default (`r_om_ssgi 0`).
  Linux builds include `om_materials.pak`. On GL3 High or Custom, `r_om_masonry 1` adds relief to
  brick, subway tiles, paving, ground, concrete, rough stone and metal; `2` adds parallax.
  `r_om_facades 0` disables the extra brick facades. `r_om_metal_relief 0` flattens metal seams
  and rivets without disabling the sheen.
  On `dm/nycctf1`, brick relief now aligns two adjacent strips up close and recesses the mortar.
  `r_om_brick_courses 0` restores the previous brick layout.
  `r_om_mineral 0` disables the concrete and rough stone profiles. `r_om_joints 0` restores the previous
  brick shading and flat subway tiles. `r_om_brick_soft 0` restores the sharper brick surface.
  Set `r_om_masonry_all 0` to limit relief to the four packed profiles. With `r_om_look 1`,
  `r_om_softtone 1` softens highlights and lifts shadow detail; `2` makes the effect stronger.
  Both options default to `0` (original look).
  With Film Camera active on GL3 High or Custom, `r_om_shadow_chroma 1` tones down colour casts
  in shadows while preserving bright signals. Try `0.5` for a lighter touch or `0` (default) to disable it.
  On GL3 High or Custom, `r_om_model_bounce 1` lets nearby walls and floors tint the light on
  characters, weapons and props. Requires `r_om_ambcube`. Use `0.5` for half strength or `0` (default) for the original lighting.
  On `dm/nycctf1`, `r_om_local_air 1` adds ground mist and dust under the garage lights,
  and shafts through the warehouse windows. Experimental, off by default. Requires GL3 High
  or Custom and `r_om_volfog 1`. `r_om_beams_motes 0` disables the dust specks.
  GL3 High automatically adds shafts and mist around detected lights, windows, dark
  low rooms and alleys. `r_om_air_auto -1` follows High (default), `0` disables it,
  `1` also enables it on Custom with volume fog. The manual NYC layout takes precedence.
  High spreads light and dust across fluorescent fixtures and suppresses automatic
  window shafts under dark skies. `r_om_air_natural -1` follows High (default),
  `0` restores the original cones, `1` also uses the new shapes with automatic air on Custom.
  Try `r_om_air_env 1` for less dust under lights and clear floors in rooms and alleys.
  Only sheltered tunnel and sewer floors keep a faint mist in the distance. Default: `0`.
  With radial fog, `r_om_tunnelfog 1` softens abrupt fog boundaries along the subway tracks.
  Add `r_om_tunneltint 1` to soften the red cast of the haze without desaturating the lights.
  Both default to `0`.
- **Menus**: a new widescreen menu with free fonts (Play, JetBrains Mono) that scale to any resolution and cover
  Latin and Cyrillic text. The parental lock is removed; violence is always at full level.
- **Movement**: Quake II player movement with SoF's differences.
- **Campaign on desktop Linux**: ordinary human enemies can fall with joint limits and collisions. `om_ragdoll_campaign 0` restores the original death animations for new kills; `om_ragdoll_arms 0` disables extra arm damping.
- **Zombie Survive (preview)**: a cooperative PvE mode on the CTF maps, playable from the main menu — waves of
  common infected, a shop, buildable defenses and event trials. See its section below.
- **One mode**: Only mode B is built and maintained. That is everything open source (engine, renderer, sound, game and player modules). All 32 campaign maps load and run; AI, some scripted sequences and some weapon details are unfinished. The retail Windows game DLL (mode A) is not a development target.
- **Multiplayer**: openMERC servers and clients play with each other. Original 1.07f servers, clients and demos are
  **not** compatible (see *Clean room*), and no compatibility mode is planned.
- **Platforms**: Windows (32-bit engine on 64-bit Windows 10/11). Linux x86_64
  (64-bit, OpenMerc's own game modules only): unpack `openMERC-<version>-linux-x86_64.tar.gz` into the game
  folder and run `./openMerc`; building: [docs/BUILD-linux.md](docs/BUILD-linux.md).

## Screenshots

The same places at 2560x1440. Left is the original drawing: the map's own textures and lightmaps, flat glass,
the old warp water, no HDR, no bloom, no modern rain, shadows or post. Right is every graphics option at
maximum. Each of those turns off on its own in the Video menu.

| Original | Every option at maximum |
|---|---|
| ![Tokyo. A flat tinted window, the neon behind it.](docs/screenshots/tokyo-window-original.jpg) | ![Tokyo. The same window, clear glass with rain on the pane.](docs/screenshots/tokyo-window-high.jpg) |
| ![Tokyo, the roof. The pool is the original warp surface.](docs/screenshots/tokyo-pool-original.jpg) | ![Tokyo, the roof. The same pool, with reflections.](docs/screenshots/tokyo-pool-high.jpg) |
| ![The subway corridor, flat light, a shotgun.](docs/screenshots/subway-original.jpg) | ![The same corridor. The lamps bloom, the corners fill in.](docs/screenshots/subway-high.jpg) |

Both columns are openMERC, from the same game data. The left one is the original path, as close as the port
gets to the 2000 picture.

## Effects rewrite

Every effect of the game is being redrawn with current techniques. The game's own effect data still decides when,
where and how big; only the drawing changes, and each new effect can be switched back to the original look. Details,
the effects of each group and the rules: [docs/EFFECTS.md](docs/EFFECTS.md).

**Progress: 21 of 41 done.**

Done:

- [x] Dynamic lights of shots, fire and explosions
- [x] Smoke and dust lit by the level and by dynamic lights
- [x] Smoke puffs lit as a volume
- [x] Explosion fire ball without its polygon outline
- [x] Soft particles at walls and floors
- [x] Bullet holes with depth
- [x] Wet blood, blood pools under bodies
- [x] Lamp halos as bloom instead of painted sprites
- [x] Rain and thunderstorm with lightning light
- [x] Water: waves, reflections, refraction, foam, fog above and under it
- [x] Splashes in water: spray and rings on the surface
- [x] Hit tint as a dark red vignette
- [x] Night vision as an image intensifier tube
- [x] Contact shadows of bodies instead of the round blob
- [x] Glass with refraction, reflections and dirt
- [x] Thunderstorm: glowing clouds, glare, light through windows, thunder every time
- [x] Rain drops on windows
- [x] Map fog per pixel instead of the old per-vertex fog
- [x] B1. Effect gallery: before and after shots, frame cost
- [x] B2. Effects as light sources in HDR and bloom (`r_om_fxradiance`)
- [x] B3. Living flame and smoke, heat haze

To do:

- [ ] B4. Fast particles stretched along their motion
- [ ] B5. Cheap path for Low and phones
- [ ] E1. Fire, burning bodies, phosphorus, road flares
- [ ] E2. Flamethrower
- [ ] E3. Explosions
- [ ] E4. Scorch marks
- [ ] E5. Sparks
- [ ] E6. Impacts by material: dust, chunks, glass shards
- [ ] E7. Debris and gibs
- [ ] E8. Tracers
- [ ] E9. Projectiles and trails
- [ ] E10. Muzzle flashes and shell casings
- [ ] E11. MPG, electric arcs, beams
- [ ] E12. Blood and gore
- [ ] E13. Spraying liquids
- [ ] E14. The rest of the water: drips, puddles, debris falling in
- [ ] E15. Smoke and steam of the levels
- [ ] E16. Lava and molten metal
- [ ] E17. Breath in the cold, respawn and teleport
- [ ] C1. Characters really speak: the mouth opens and moves with the voice, no swapped face texture

## Zombie Survive (preview)

A cooperative PvE mode in the making, built on the CTF maps. Waves of common infected rush the old blue flag
base; between waves the survivors buy equipment and dig in. The match ends the moment every survivor is down or
one infected reaches the flag. Rules, waves and equipment are still changing; most additions sit behind their
own switches, and the plans live in [docs/PLAN-zombie-survive.md](docs/PLAN-zombie-survive.md),
[docs/PLAN-zombie-anims.md](docs/PLAN-zombie-anims.md) and
[docs/PLAN-survival-progression.md](docs/PLAN-survival-progression.md).

Start it from the main menu: **ZOMBIE SURVIVE - PREVIEW** (runs `menus/om_survival_preview.cfg`).

In the preview today:

- waves of common infected: knife-only bot clients with hidden spawns, waypoint pursuit, pack pressure and
  varied feral gaits, wound reactions (limps, a guarded arm, staggers) and per-runner voices;
- short preparation breaks with a wave HUD: shop and armory purchases, kill bounties, ready votes and a break
  loop under the map score;
- equipment: the patrol sentry turret, fort buildables (wire, sandbags) and the LM trip mine;
- events and trials: cargo drops, night waves, the fog forecast and the progression vote.

### Fog trial

Set `om_survival_progression 1` and `om_survival_fog 1` before loading
the map. Watch for the forecast on the break before wave 8 (wave 2 if
cargo is off). Cover a short approach with the sentry. Infected lose
distant targets in the fog, but gunfire still gives you away.

### Patrol sentry

With `om_sentry_patrol 1`, set `om_sentry_auto 1` before loading the map for
continuous fire on visible targets and faster handoffs. `om_sentry_brass 1`
adds spinning cases that bounce and ring on landing. Both options default
to off. Aim at the empty sentry and press Use to load it with your 9 mm rounds.

## Footage

Clips recorded during verification runs. Every preview plays right in the page; clicking it opens the full
clip. The files are assets of the [media release](https://github.com/sidreshot/openMERC/releases/tag/media),
not files of this repository.

### Zombie Survive

**The preview profile on `dm/nycctf1`: the mode in motion.**

[![Zombie Survive preview](https://github.com/sidreshot/openMERC/releases/download/media/zs-preview.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-preview.mp4)

**A doorway pile-up with press-in, and a stairs playtest.**

[![Doorway pile-up](https://github.com/sidreshot/openMERC/releases/download/media/zs-horde-doorway.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-horde-doorway.mp4)
[![Stairs playtest](https://github.com/sidreshot/openMERC/releases/download/media/zs-playtest-stairs.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-playtest-stairs.mp4)

**The ZMotion movement set:** raised arms on the sprint, the guarded wounded arm, the limp clock, the outrigger balance.

[![Raised arms on the sprint](https://github.com/sidreshot/openMERC/releases/download/media/zs-rush-arms.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-rush-arms.mp4)
[![Guarded wounded arm](https://github.com/sidreshot/openMERC/releases/download/media/zs-arm-guard.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-arm-guard.mp4)
[![Limp clock](https://github.com/sidreshot/openMERC/releases/download/media/zs-limp-clock.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-limp-clock.mp4)
[![Outrigger balance](https://github.com/sidreshot/openMERC/releases/download/media/zs-outrigger.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-outrigger.mp4)

**Events and equipment:** the fog trial, a night wave, the patrol sentry, the brass cases.

[![Fog trial](https://github.com/sidreshot/openMERC/releases/download/media/zs-fog-wave.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-fog-wave.mp4)
[![Night wave](https://github.com/sidreshot/openMERC/releases/download/media/zs-night-wave.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-night-wave.mp4)
[![Patrol sentry](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-patrol.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-patrol.mp4)
[![Brass cases](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-brass.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-brass.mp4)

### Campaign ragdoll (desktop Linux)

**A prototype run, then campaign deaths with `om_ragdoll_campaign 1`.**

[![Ragdoll prototype](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-prototype.gif)](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-prototype.mp4)
[![Campaign deaths](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-campaign.gif)](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-campaign.mp4)

### Graphics: original against the new look

**A/B clips:** terrain smoothing, film tone, contact shadows, the sof27 set.

[![Terrain smoothing A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-terrain-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-terrain-ab.mp4)
[![Film tone A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-tone-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-tone-ab.mp4)
[![Contact shadows A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-contact-shadows-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-contact-shadows-ab.mp4)
[![sof27 A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-sof27-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-sof27-ab.mp4)

**Single new looks:** SSGI, the metal sheen, bevels, masonry relief, radial fog, natural air.

[![SSGI](https://github.com/sidreshot/openMERC/releases/download/media/gfx-ssgi.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-ssgi.mp4)
[![Metal sheen](https://github.com/sidreshot/openMERC/releases/download/media/gfx-metal-sheen.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-metal-sheen.mp4)
[![Bevels](https://github.com/sidreshot/openMERC/releases/download/media/gfx-bevel.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-bevel.mp4)
[![Masonry relief](https://github.com/sidreshot/openMERC/releases/download/media/gfx-masonry.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-masonry.mp4)
[![Radial fog](https://github.com/sidreshot/openMERC/releases/download/media/gfx-radial-fog.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-radial-fog.mp4)
[![Natural air](https://github.com/sidreshot/openMERC/releases/download/media/gfx-air-natural.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-air-natural.mp4)

## Build (Windows)

Requirements:

- Visual Studio 2022 Build Tools (MSVC **x86**), CMake 3.20+, Ninja;
- vcpkg in classic mode with `sdl3:x86-windows` and `openal-soft:x86-windows`;
- Python 3.10+ (data archive, tools, tests).

Set `VCVARSALL` (default `C:\BuildTools\VC\Auxiliary\Build\vcvarsall.bat`) and `OM_VCPKG` (your vcpkg root).
`OM_BUILD_DIR` selects a build directory. From the repository root in `cmd.exe`:

```
tools\build\build-msvc.cmd x86 Release   engine: openMerc.exe, openMerc-ded.exe, ref_gl3.dll, base data zz_openmerc.pak
modules\sound\build.cmd Release          sound module OMsnd.dll (+ OpenAL32.dll, fmt.dll)
game\build.cmd Release                   game module gamex86.dll
player\build.cmd Release                 player module player.dll
```

Assemble a game folder: the engine files and the sound module side by side, `gamex86.dll`, `player.dll` and
`zz_openmerc.pak` in `base\`, and `dist\openMERC.cmd` on top. Start `openMERC.cmd`; on the first start it asks for
your Soldier of Fortune folder (the one that contains `base\pak0.pak`). Settings, saves, screenshots and logs go to
`user\` next to the launcher. Only mode B is built and maintained. Do not delete the openMERC game modules to load the retail DLL.

Unit tests built with the engine and modules: `sofpm_test` (player movement), `omghoul_test` (Ghoul model
library), `pm_unit` (player module rules). `python tools/legal_scan.py` checks the tree for copied tables and
forbidden markers.

Release archive: `tools\build\package-win.ps1 -Engine <dir> -Sound <dir> -Game <dir> -Player <dir> -Vcpkg <vcpkg root>`
packs the four build directories into `openMERC-<version>-win32.zip` (+ `.sha256`) in the release layout. Linux:
`tools/build/build-linux.sh && tools/build/package-linux.sh` ([docs/BUILD-linux.md](docs/BUILD-linux.md)).

## Continuous integration

[`.github/workflows/build.yml`](.github/workflows/build.yml) builds Windows x86 (MSVC 2022, vcpkg) and Linux
x86_64 (Debian 13) on every push and pull request, runs the unit tests and keeps both packages as workflow
artifacts. A pushed tag `v*` attaches them to the release of that tag.

## Repository layout

| Directory | Content |
|---|---|
| `engine/` | the engine: Yamagi Quake II base + SoF client, server, Ghoul model system, GL3 renderer, menus |
| `modules/sound/` | sound module `OMsnd.dll` (OpenAL Soft) |
| `game/` | game module `gamex86.dll`: world, AI, damage and gore, navigation, bots, scripts, props, game modes, saves |
| `player/` | player module `player.dll`: weapons, inventory, prediction |
| `data/` | openMERC's own data files (menus, strings, fonts), packed into `base\zz_openmerc.pak` |
| `docs/specs/` | behaviour specifications the implementation is written from |
| `docs/` | clean-room record, deviations from the original, known issues, implementation journals (`docs/impl/`) |
| `tools/`, `tests/` | format readers, pak tools, build scripts, black-box test harnesses |

## Clean room

See [CLEANROOM.md](CLEANROOM.md) and [docs/LEGAL_NOTES.md](docs/LEGAL_NOTES.md). The code was written from
behaviour specifications, the GPL Quake II sources and public documentation; no code of the original executables
is included. The tree contains no data tables copied from the original executables, and the engine never reads
`SoF.exe`. Only the game data (`*.pak`) of a legally owned copy is used.

## License

GPL v2 or later, see [LICENSE](LICENSE). Third-party components and their licenses are listed in
[THIRD_PARTY.md](THIRD_PARTY.md) (Yamagi Quake II and id Software's Quake II sources, SDL3, OpenAL Soft, fmt,
stb, FidelityFX FSR 1 / CAS, SMAA, the OFL fonts; licence texts without a folder of their own in [licenses/](licenses/)). Soldier of Fortune is a trademark of its owners; openMERC is not affiliated with Raven Software
or Activision.

---

## Русский

openMERC - открытый (GPL v2) движок для **Soldier of Fortune** (Raven Software, 2000). Он написан по методу
«чистой комнаты» на основе [Yamagi Quake II](https://github.com/yquake2/yquake2) и запускает данные оригинальной
игры на современных системах: любое разрешение, широкоформатные HUD и меню, рендерер OpenGL 3.2 с современными
эффектами и звук на OpenAL.

> **Проект в разработке.** Движок, графика, звук и меню работают; собственная игровая логика openMERC (режим B)
> загружает и запускает все 32 карты кампании, но ещё не доделана. Ошибки будут - см. [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

### Скачать

Готовые сборки для Windows (`openMERC-<версия>-win32.zip`) и Linux x86_64 (`openMERC-<версия>-linux-x86_64.tar.gz`)
лежат на странице [Releases](https://github.com/sidreshot/openMERC/releases). Архив распаковывается прямо в папку
Soldier of Fortune; остальное - в описании релиза и в `openMERC-README.txt`. Обе сборки собираются из коммита с
тегом [сборочным workflow](.github/workflows/build.yml).

Версия для Android опубликована в [RuStore](https://www.rustore.ru/catalog/app/com.openmerc.game).

### Нужна своя копия игры

В openMERC **нет ни одного файла оригинальной игры**. Нужна своя лицензионная копия Soldier of Fortune (версия
GOG или диск с патчем 1.07f). openMERC читает `.pak`-файлы из вашей установки и ничего в неё не пишет.

### Состояние

- **Движок**: загружаются и рисуются все 75 стандартных карт; модели Ghoul, туман, ландшафт, небо, эффекты;
  сохранения и переходы между уровнями; консоль доступна всегда.
- **Графика**: по умолчанию максимальное качество; bloom только на светящихся поверхностях, объёмный туман, мягкие
  тени от солнца, попиксельные динамические источники света, мягкие частицы и другие эффекты, у каждого свой
  переключатель в меню «Видео» (часть ещё дорабатывается). На ПК с GL3 на высоком качестве и при стандартных
  настройках по мере приближения видны царапины на металле и фактура бетона, кирпича и асфальта.
  При смене угла обзора по металлическим поверхностям карты скользит зернистый блик.
  `r_om_metal_sheen 0` убирает только блик, оставляя царапины.
  Команда `r_om_microdetail_range 0` возвращает прежнюю короткую дистанцию, а `r_om_microdetail 0`
  оставляет только исходные детальные текстуры. На высоких или своих настройках GL3 свет плавно
  огибает выпуклые прямые углы неподвижных поверхностей карты. `r_om_bevel_wide 0` возвращает узкий
  блик, а `r_om_bevel 0` — резкие грани.
  При включённом затенении SSAO на этих настройках `r_om_ssgi 1` добавляет отражённый свет от
  соседних видимых поверхностей. Экспериментальная настройка по умолчанию выключена (`r_om_ssgi 0`).
  В сборку Linux входит `om_materials.pak`. На высоких или своих настройках GL3 `r_om_masonry 1`
  добавляет рельеф кирпичу, плитке метро, брусчатке, грунту, бетону, камню и металлу, `2` добавляет параллакс.
  `r_om_facades 0` отключает рельеф дополнительных кирпичных фасадов. `r_om_metal_relief 0`
  убирает рельеф стыков и заклёпок на металле, сохраняя блеск.
  На `dm/nycctf1` рельеф кирпича вблизи совмещает ряды на стыке двух участков стены
  и углубляет швы. `r_om_brick_courses 0` возвращает прежнюю кладку.
  `r_om_mineral 0` отключает профили бетона и грубого камня.
  `r_om_joints 0` возвращает прежнее освещение кирпича и плоскую плитку, `r_om_brick_soft 0` —
  резкую фактуру кирпича. С `r_om_masonry_all 0` рельеф остаётся только у четырёх текстур
  с готовыми профилями. При `r_om_look 1`
  настройка `r_om_softtone 1` смягчает яркий свет и проявляет детали в тенях, `2` усиливает эффект.
  Обе настройки по умолчанию выключены (`0` — исходный вид).
  С включённой плёночной камерой на GL3 High и Custom `r_om_shadow_chroma 1` приглушает цвет
  в тенях, сохраняя яркие сигналы. `0.5` даёт более мягкий эффект, `0` (по умолчанию) отключает его.
  На GL3 High и Custom `r_om_model_bounce 1` добавляет персонажам, оружию и предметам мягкий
  отсвет от ближайших стен и пола. Нужен `r_om_ambcube`. `0.5` уменьшает силу вдвое, `0` (по умолчанию) возвращает прежний свет.
  На `dm/nycctf1` команда `r_om_local_air 1` добавляет дымку над асфальтом, пыль в свете
  фонарей у гаражей и лучи из окон склада. По умолчанию выключено. Нужны высокие или свои
  настройки GL3 и `r_om_volfog 1`. Команда `r_om_beams_motes 0` отключает пылинки.
  На высоких настройках GL3 автоматически добавляет лучи у фонарей и окон, дымку
  в тёмных низких помещениях и переулках. `r_om_air_auto -1` следует профилю High
  (по умолчанию), `0` отключает эффект, `1` разрешает его и на своих настройках
  с объёмным туманом. Ручная разметка NYC имеет приоритет.
  На High свет и пыль распределены по всей длине ламп дневного света, а при тёмном небе
  из окон не идут солнечные лучи. `r_om_air_natural -1` следует профилю High (по умолчанию),
  `0` возвращает прежние конусы, `1` применяет новую форму и на своих настройках с включённым `r_om_air_auto`.
  С `r_om_air_env 1` под лампами меньше пыли, а в комнатах и переулках нет дымки у пола.
  Лёгкая дымка остаётся вдали под сводами тоннелей и канализации. По умолчанию `0`.
  При радиальном тумане `r_om_tunnelfog 1` убирает резкую границу тумана поперёк путей метро.
  Вместе с ним `r_om_tunneltint 1` приглушает рыжий оттенок дымки, сохраняя цвет огней.
  Обе настройки по умолчанию выключены (`0`).
- **Меню**: новое широкоформатное меню со свободными шрифтами (Play, JetBrains Mono), которые масштабируются под
  любое разрешение и поддерживают латиницу и кириллицу. Родительского замка нет, насилие всегда на максимуме.
- **Перемещение**: движение игрока Quake II с отличиями SoF.
- **Кампания в Linux на ПК**: при падении обычных противников учитываются столкновения и ограничения суставов. `om_ragdoll_campaign 0` возвращает исходные анимации для новых смертей, `om_ragdoll_arms 0` отключает дополнительное гашение раскачки рук.
- **Zombie Survive (пробная версия)**: кооперативный PvE-режим на CTF-картах, запускается из главного меню —
  волны заражённых, магазин, строящаяся оборона и события. Подробности в отдельном разделе ниже.
- **Один режим**: Only mode B is built and maintained. Это всё открытое (движок, рендерер, звук, игровой модуль и модуль игрока). Все 32 карты кампании загружаются и работают, но ИИ противников, часть скриптовых сцен и детали оружия ещё не доделаны. Розничная Windows-библиотека игры (режим A) не является целью разработки.
- **Сетевая игра**: серверы и клиенты openMERC играют друг с другом. С оригинальными серверами, клиентами и демо
  1.07f openMERC **не совместим** (см. «Чистая комната»), режима совместимости не будет.
- **Платформы**: Windows (32-битный движок на 64-битной Windows 10/11). Linux x86_64
  (64 бита, только собственные игровые модули OpenMerc): распакуйте `openMERC-<версия>-linux-x86_64.tar.gz`
  в папку игры и запустите `./openMerc`; сборка: [docs/BUILD-linux.md](docs/BUILD-linux.md).

### Снимки

Одни и те же места, 2560x1440. Слева оригинальная отрисовка: свои текстуры и карты освещения, плоское стекло,
старая вода с warp, без HDR, без bloom, без современного дождя, теней и постобработки. Справа все настройки
графики на максимуме. Каждая выключается отдельно в меню «Видео».

| Оригинал | Все настройки на максимуме |
|---|---|
| ![Токио. Плоское тонированное окно, за ним неон.](docs/screenshots/tokyo-window-original.jpg) | ![Токио. То же окно: прозрачное стекло, по нему идёт дождь.](docs/screenshots/tokyo-window-high.jpg) |
| ![Токио, крыша. Бассейн - старая поверхность с warp.](docs/screenshots/tokyo-pool-original.jpg) | ![Токио, крыша. Тот же бассейн, с отражениями.](docs/screenshots/tokyo-pool-high.jpg) |
| ![Коридор метро, плоский свет, дробовик.](docs/screenshots/subway-original.jpg) | ![Тот же коридор. Лампы светятся, углы заполнены.](docs/screenshots/subway-high.jpg) |

Оба столбца рисует openMERC из одних и тех же данных игры. Левый - оригинальный путь, насколько порт
вообще может совпасть с картинкой 2000 года.

### Переписывание эффектов

Все эффекты игры перерисовываются на современных технологиях. Когда, где и какого размера появляется эффект, по-прежнему
решают данные самой игры; меняется только отрисовка, и каждый новый эффект можно вернуть к оригинальному виду.
Подробности, эффекты каждой группы и правила: [docs/EFFECTS.md](docs/EFFECTS.md).

**Прогресс: сделано 21 из 41.**

Сделано:

- [x] Динамический свет выстрелов, огня и взрывов
- [x] Дым и пыль освещаются уровнем и динамическим светом
- [x] Клубы дыма освещаются как объём
- [x] Огненный шар взрыва без граней
- [x] Мягкие частицы у стен и пола
- [x] Пулевые отверстия с глубиной
- [x] Мокрая кровь, лужи крови под телами
- [x] Ореолы ламп через bloom вместо нарисованных спрайтов
- [x] Дождь и гроза со светом молний
- [x] Вода: волны, отражения, преломление, пена, туман над водой и под ней
- [x] Всплески в воде: брызги и круги на поверхности
- [x] Попадание как тёмно-красная виньетка
- [x] Ночное видение как электронно-оптический преобразователь
- [x] Контактные тени тел вместо круглого пятна
- [x] Стекло с преломлением, отражениями и грязью
- [x] Гроза: светящиеся облака, засветка, свет через окна, гром каждый раз
- [x] Капли дождя на окнах
- [x] Туман на картах попиксельный вместо старого повершинного
- [x] B1. Галерея эффектов: снимки до и после, цена кадра
- [x] B2. Эффекты как источники света в HDR и bloom (`r_om_fxradiance`)
- [x] B3. Живое пламя и дым, дрожание горячего воздуха

Будет сделано:

- [ ] B4. Быстрые частицы, вытянутые по движению
- [ ] B5. Дешёвый путь для Low и телефонов
- [ ] E1. Огонь, горящие тела, фосфор, фальшфейеры
- [ ] E2. Огнемёт
- [ ] E3. Взрывы
- [ ] E4. Следы копоти
- [ ] E5. Искры
- [ ] E6. Попадания по материалам: пыль, осколки, стекло
- [ ] E7. Обломки и куски тел
- [ ] E8. Трассеры
- [ ] E9. Снаряды и шлейфы
- [ ] E10. Вспышки выстрелов и гильзы
- [ ] E11. MPG, электрические дуги, лучи
- [ ] E12. Кровь
- [ ] E13. Струи жидкостей
- [ ] E14. Остальное на воде: капли, лужи, падающие в воду обломки
- [ ] E15. Дым и пар на уровнях
- [ ] E16. Лава и расплавленный металл
- [ ] E17. Дыхание на морозе, возрождение и телепорт
- [ ] C1. Персонажи по-настоящему говорят: рот открывается и двигается с голосом, без подмены текстуры лица

### Zombie Survive (пробная версия)

Кооперативный PvE-режим, который строится на CTF-картах. Волны заражённых идут к старой синей базе с флагом;
между волнами выжившие закупаются и укрепляются. Матч кончается, когда все выжившие пали или заражённый
добрался до флага. Правила, волны и снаряжение ещё меняются; большинство нововведений включено своими
переключателями, а планы лежат в [docs/PLAN-zombie-survive.md](docs/PLAN-zombie-survive.md),
[docs/PLAN-zombie-anims.md](docs/PLAN-zombie-anims.md) и
[docs/PLAN-survival-progression.md](docs/PLAN-survival-progression.md).

Запуск из главного меню: **ZOMBIE SURVIVE - PREVIEW** (выполняет `menus/om_survival_preview.cfg`).

Что уже есть в пробной версии:

- волны обычных заражённых: боты с ножом, скрытые точки появления, погоня по вейпоинтам, давление стаи,
  разные звериные походки, реакции на ранения (хромота, оберегание руки, шатание) и голоса у каждого бегуна;
- короткие перерывы с HUD волны: магазин и оружейная, награды за убийства, голосование о готовности и музыка
  перерыва поверх темы карты;
- снаряжение: патрульная турель, укрепления (проволока, мешки) и мины-растяжки LM;
- события и испытания: грузы, ночные волны, прогноз тумана и голосование прогрессии.

#### Туман (испытание)

До загрузки карты включите `om_survival_progression 1` и `om_survival_fog 1`.
Прогноз появится перед восьмой волной, а если груз выключен — перед второй.
Ставьте турель ближе к проходу. В тумане заражённые теряют вас из виду
на расстоянии, но выстрелы по-прежнему выдают позицию.

#### Патрульная турель

При `om_sentry_patrol 1` до загрузки карты включите `om_sentry_auto 1`,
чтобы турель вела непрерывный огонь по видимой цели и быстрее переходила
к следующей. С `om_sentry_brass 1` из корпуса вылетают гильзы и со звоном
отскакивают от пола. Обе настройки по умолчанию выключены. Для зарядки
наведите прицел на пустую турель и нажмите «Использовать». Нужны патроны 9 мм.

### Видео

Ролики, записанные во время проверочных прогонов. Превью играет прямо на странице, щелчок открывает полный
ролик. Файлы лежат в [медиа-релизе](https://github.com/sidreshot/openMERC/releases/tag/media), а не в
репозитории.

#### Zombie Survive

**Пробный профиль на `dm/nycctf1`: режим в движении.**

[![Пробная версия Zombie Survive](https://github.com/sidreshot/openMERC/releases/download/media/zs-preview.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-preview.mp4)

**Давка в дверном проёме и плейтест на лестнице.**

[![Давка в дверном проёме](https://github.com/sidreshot/openMERC/releases/download/media/zs-horde-doorway.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-horde-doorway.mp4)
[![Плейтест на лестнице](https://github.com/sidreshot/openMERC/releases/download/media/zs-playtest-stairs.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-playtest-stairs.mp4)

**Набор движений ZMotion:** поднятые руки на спринте, оберегание раненой руки, часы хромоты, баланс свободной рукой.

[![Поднятые руки на спринте](https://github.com/sidreshot/openMERC/releases/download/media/zs-rush-arms.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-rush-arms.mp4)
[![Оберегание раненой руки](https://github.com/sidreshot/openMERC/releases/download/media/zs-arm-guard.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-arm-guard.mp4)
[![Часы хромоты](https://github.com/sidreshot/openMERC/releases/download/media/zs-limp-clock.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-limp-clock.mp4)
[![Баланс свободной рукой](https://github.com/sidreshot/openMERC/releases/download/media/zs-outrigger.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-outrigger.mp4)

**События и снаряжение:** испытание туманом, ночная волна, патрульная турель, гильзы.

[![Испытание туманом](https://github.com/sidreshot/openMERC/releases/download/media/zs-fog-wave.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-fog-wave.mp4)
[![Ночная волна](https://github.com/sidreshot/openMERC/releases/download/media/zs-night-wave.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-night-wave.mp4)
[![Патрульная турель](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-patrol.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-patrol.mp4)
[![Гильзы турели](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-brass.gif)](https://github.com/sidreshot/openMERC/releases/download/media/zs-sentry-brass.mp4)

#### Ragdoll кампании (Linux на ПК)

**Пробный прогон, затем смерти кампании при `om_ragdoll_campaign 1`.**

[![Пробный ragdoll](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-prototype.gif)](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-prototype.mp4)
[![Смерти кампании](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-campaign.gif)](https://github.com/sidreshot/openMERC/releases/download/media/ragdoll-campaign.mp4)

#### Графика: оригинал против нового вида

**A/B-ролики:** сглаживание склонов, плёночный тон, контактные тени, набор sof27.

[![Сглаживание склонов A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-terrain-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-terrain-ab.mp4)
[![Плёночный тон A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-tone-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-tone-ab.mp4)
[![Контактные тени A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-contact-shadows-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-contact-shadows-ab.mp4)
[![Набор sof27 A/B](https://github.com/sidreshot/openMERC/releases/download/media/gfx-sof27-ab.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-sof27-ab.mp4)

**Отдельные новые виды:** SSGI, блик металла, фаски, рельеф кладки, радиальный туман, естественный воздух.

[![SSGI](https://github.com/sidreshot/openMERC/releases/download/media/gfx-ssgi.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-ssgi.mp4)
[![Блик металла](https://github.com/sidreshot/openMERC/releases/download/media/gfx-metal-sheen.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-metal-sheen.mp4)
[![Фаски](https://github.com/sidreshot/openMERC/releases/download/media/gfx-bevel.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-bevel.mp4)
[![Рельеф кладки](https://github.com/sidreshot/openMERC/releases/download/media/gfx-masonry.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-masonry.mp4)
[![Радиальный туман](https://github.com/sidreshot/openMERC/releases/download/media/gfx-radial-fog.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-radial-fog.mp4)
[![Естественный воздух](https://github.com/sidreshot/openMERC/releases/download/media/gfx-air-natural.gif)](https://github.com/sidreshot/openMERC/releases/download/media/gfx-air-natural.mp4)

### Сборка (Windows)

Нужны Visual Studio 2022 Build Tools (MSVC **x86**), CMake 3.20+, Ninja, vcpkg (classic) с `sdl3:x86-windows` и
`openal-soft:x86-windows`, Python 3.10+. Укажите `VCVARSALL` и `OM_VCPKG` (корень vcpkg), при желании
`OM_BUILD_DIR`. Из корня репозитория в `cmd.exe`:

```
tools\build\build-msvc.cmd x86 Release
modules\sound\build.cmd Release
game\build.cmd Release
player\build.cmd Release
```

Соберите папку игры: файлы движка и звуковой модуль рядом, `gamex86.dll`, `player.dll` и `zz_openmerc.pak` в
`base\`, сверху `dist\openMERC.cmd`. Запустите `openMERC.cmd`; при первом запуске он спросит папку Soldier of
Fortune (ту, где лежит `base\pak0.pak`). Настройки, сохранения, скриншоты и логи - в `user\` рядом с запускалкой.
Для режима A удалите `gamex86.dll` и `player.dll` из `base\` openMERC.

Архив релиза: `tools\build\package-win.ps1 -Engine <папка> -Sound <папка> -Game <папка> -Player <папка> -Vcpkg <корень vcpkg>`
собирает четыре папки сборки в `openMERC-<версия>-win32.zip` (+ `.sha256`) в раскладке релиза. Linux:
`tools/build/build-linux.sh && tools/build/package-linux.sh` ([docs/BUILD-linux.md](docs/BUILD-linux.md)).

### Непрерывная сборка

[`.github/workflows/build.yml`](.github/workflows/build.yml) собирает Windows x86 (MSVC 2022, vcpkg) и Linux x86_64
(Debian 13) на каждый push и pull request, гоняет юнит-тесты и сохраняет оба архива как артефакты. Тег `v*`
прикладывает их к релизу этого тега.

### Чистая комната

См. [CLEANROOM.md](CLEANROOM.md) и [docs/LEGAL_NOTES.md](docs/LEGAL_NOTES.md). Код написан по спецификациям
поведения, исходникам Quake II под GPL и открытой документации; кода оригинальных исполняемых файлов в проекте нет.
Таблиц данных, скопированных из оригинальных исполняемых файлов, тоже нет, и движок никогда не читает `SoF.exe`.
Используются только данные игры (`*.pak`) из вашей лицензионной копии.

### Лицензия

GPL v2 или новее, см. [LICENSE](LICENSE). Сторонние компоненты и их лицензии - в [THIRD_PARTY.md](THIRD_PARTY.md).
Soldier of Fortune - товарный знак его владельцев; openMERC не связан с Raven Software или Activision.
