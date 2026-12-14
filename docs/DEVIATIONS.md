# Intentional deviations from the original

OpenMerc reproduces the original's observable behaviour unless there is a security, privacy or platform
reason not to. Every deliberate difference is listed here with its reason and how to restore the original
behaviour where that makes sense.

| Area | Original (spec) | OpenMerc | Reason | Switch |
|---|---|---|---|---|
| Fixed tables (network, Ghoul, demos) | the engine uses the original's 250-entry direction table, a 1927-string configstring dictionary, a 3713-string Ghoul string dictionary and its Huffman weights (SPEC-201 App. A/C/D, SPEC-203 App. A); SPEC-145 would extract them from SoF.exe | directions are generated (frequency-5 geodesic icosahedron, same order, within 1e-6 of the original, not bit-identical); no dictionaries, every string is sent as text; own Huffman weights; SoF.exe is never read (SPEC-145 SUPERSEDED by user decision 2026-10-26) | owner decision 2026-10-26: no data copied from the original in the open tree | none: **no network or demo compatibility with original 1.07f servers, clients and demos**; OpenMerc to OpenMerc and the original game modules (mode A) are unaffected |
| GameSpy quit heartbeat | every process sends a heartbeat to the master when it quits, even private ones (SPEC-204) | only public servers send it | players should not announce their address to third-party masters | — |
| GameSpy masters | one GameSpy master (dead) | queries and announces to several community masters (default: sof1master.sofvault.org, master.333networks.com, master.openspy.net), merged and de-duplicated (the original queries every duplicate record of a list, SPEC-AMEND-005 GS.11: same servers listed, fewer `\status\` queries, the shown ping may come from another duplicate) | the original master is gone | `cl_masters`, `sv_masters` |
| GameSpy lobby chat server | `gsc_server` default `peerchat.gamespy.com` (SPEC-204 §5; the host no longer exists) | default `peerchat.openspy.net` (OpenSpy's Peerchat, an IRC-compatible server on port 6667, https://github.com/openspy/openspy-core; verified 2026-10-22/25 with the original and OpenMerc clients); a stored `peerchat.gamespy.com` (e.g. from an original `config.cfg`) is replaced at start | the original chat host is gone | `gsc_server`, `gsc_port` (set after start to use any host) |
| GameSpy lobby chat connect | the TCP connect blocks the frame (SPEC-204 §5) | non-blocking connect, given up after 30 s with the original's failure message | a dead chat host would freeze the game | — |
| `gsc_nick` after a NICK change | set to the new nick of **any** user who changes nick in view (SPEC-204 §5.5, seen black-box) | set only when the own nick changes | the original renames the player after a stranger (and saves it in `config.cfg`) | — |
| Query responder | no rate limit (SPEC-204) | per-address rate limit (planned) | the original can be abused for UDP traffic amplification | cvar to be defined |
| Upper-case key names in configs | — | accepted | SoF configs bind `W`, `A`, `S`, `D` in upper case | — |
| `winstart <cmd>` | runs `cmd.exe /c start <cmd>` after the program exits (SPEC-301 B11) | prints that it is disabled (usage text kept) | a server can send console commands to clients; running programs would be remote code execution | — |
| Developer Mode warning | message box at start when `developer` is non-zero (SPEC-301 B1 step 7) | console line instead | a modal box blocks unattended and scripted starts | — |
| No parental locks | six parental violence locks (`lock_*`) with a password, a registry store, forced locks on German systems and a lock page/password dialogs in the menu (SPEC-313 §2, Appendix A) | none: the lock cvars that the game and renderer modules read are registered read-only at 0, so the game always runs with full violence (deaths, blood, gore zones, dismemberment, textures); the registry store, the password and the German-system rule are not read; the lock and password pages are not opened, the rail has no lock row; `cl_violence` is 0, `sv_violence` 0 plus the pure-server bit; old configs cannot switch a lock on (owner t102u, 2026-10-27) | the locks are a 1999 retail feature; the owner wants the full game always | - |
| Pure server bit (`sv_violence` 0x20) | set only when the loaded gamex86.dll/player.dll have the shipped 1.07f checksums (SPEC-AMEND-005 GS.15) | also set when both loaded modules are OpenMerc's own (they export the marker `OpenMerc_Module`) | with a missing or invalid parental-lock store the client forces every lock (`cl_violence` 63) and a listen server of OpenMerc modules refused its own client ("Server violence settings are incompatible"); OpenMerc's modules are its stock modules | — |
| Sound module fallback | `defsnd.dll` missing is fatal (SPEC-004) | then `OMsnd.dll` is tried before the fatal error | OpenMerc must run without the original modules | `snd_dll` |
| A3D detection | creates the A3D COM object and rewrites its class registration (SPEC-313 §12) | A3D 2.0 is reported absent; no COM object, no registry writes | the hardware does not exist on current systems; no registry writes | `snd_dll a3dsnd.dll` still loads it when asked |
| `filter_add <player name>` | the found address goes to the entry numbered like the player slot, the reserved entry may stay all-zero and ban everybody (SPEC-313 §3 quirk, UNVERIFIED) | the found player's address is added as a normal entry | the quirk can lock everybody out | — |
| OpenMerc diagnostics | — | console commands `om_strings`, `om_savecheck`, `om_delay`, `sv_setpos <x> <y> <z> [yaw] [pitch]` (cheats only; moves single-player client 0) (test helpers) | black-box tests of the engine core | — |
| Tank and snowcat hull | the spawn box stays in the model's own axes at any yaw (SPEC-731 Part B §1: tank (−152, −85, −44)…(152, 85, 80)); a SOLID_BBOX is not rotated by the clip | the same box is turned with the entity yaw when it is linked, and again each think while it can still drive. Yaw 0 is the spec box. irq1b `tankby` is parked at yaw 90: the unturned box is 304 units across the street and closes the gap between the hull and the building. The map's clip of the mesh leaves that gap open | a parked tank must not fill a passage the mesh does not fill | none |
| Glass seal clips (collision map load) | the map's brushes are used as compiled: tsr1 has non-solid PLAYERCLIP / trigger-WINDOW brushes inside breakable panes, which keep blocking after the glass breaks ("ghost stand" at the TV booth) | at map load a world non-solid PLAYERCLIP brush, or a trigger-textured WINDOW brush, is ignored only when at least half of its volume lies inside a `func_breakable` pane and there is open floor 24 units out on both sides of the pane. Of all 32 SP maps only tsr1 matches (5 brushes: 215-219); every other clip next to glass (window-into-drop seals on jpn2, door-glass posts on ger3, sib3, tut1) is kept. The `developer 1` log names every brush stripped or kept | a broken pane must not leave an invisible wall; the strict rule keeps the map author's seals (`tests/X1/xglassfix.py --rule new`, `xclip_scan.py --fix`) | — |
| Unknown console words in single player | both game modules turn a word they do not know (e.g. `notarget`, which the original does not have) into `say <word>`: a chat line to nobody | single player only (one slot, not dedicated): if a command other than `say`/`say_team` ends up as chat, nothing is sent and the console prints Quake II's `Unknown command "<word>"`. Multiplayer is unchanged | the chat line was useless and, with the old high-bit chat colouring, drew as garbage | — |
| Keyboard text (console, chat line) | a key types the character of SoF's own layout table (US, or the German/French/Spanish table of `sp_language`); other layouts (Russian) type the US character of the key | the operating system's character for the same key press replaces the table's character (Windows `WM_CHAR`, SDL text input elsewhere), converted to the font's byte: Cyrillic -> CP1251, U+00A0-U+00FF -> Latin-1, anything else dropped; Yo/yo become Ye/ye (no glyph in the SoF fonts). With a German/French/Spanish table only non-ASCII characters replace the table's. Bindings, the console key and line lengths are unchanged (the OS text never adds a key press); a Windows `VK_PACKET` press (input methods, on-screen keyboard) inserts its characters; a UTF-8 clipboard pastes as font bytes | Russian players could not type Russian in the console or chat | — |
| Console and chat text bytes 128-255 | Quake II draws chat and the version line with the "alternate" high-bit charset (byte \| 128) and treats bytes 128-255 as whitespace when parsing commands (signed `char`) | SoF fonts have no alternate charset: bytes 128-255 are Latin-1 / CP1251 letters (the Russian `conchars`), so text is drawn as is, chat is not OR-ed with 128, and the command parser, `COM_Parse` and the console word wrap read bytes as unsigned (`say` with Cyrillic text now reaches the game) | with the Russian font chat and `notarget` rendered as random Cyrillic | — |
| Running-effect pool (client FX) | at most 256 running effects; a start that finds all slots in use is ignored (SPEC-201, SPEC-400); entity effect slots re-start every rand(repeat delay) even while the previous instance of the same slot still runs | (1) a start attached to the local player's own entity (view-weapon notes, own muzzle) never fails for a full pool: the farthest non-own running effect is freed and the slot reused; a world start replaces that farthest effect only when it is at least 1024 units nearer, otherwise it is dropped; (2) by default an entity effect slot starts its next instance only once the previous one of that slot has emitted its last burst and fired every primitive (`om_fxslotstack 0`; particles still alive do not hold the slot - waiting for them, 2026-11-08 fix, thinned `environ/firelarge2` and barrel fires to one puff a second), so long looping effects with a short repeat delay (e.g. `environ/onfireburst`, repeat 0.05 s, emitters live 6-13 s) do not pile hundreds of copies into the pool | tsr1: four burning entities ~3000 units away restarted `onfireburst` ~22 times/s and kept the pool full (~4800 starts dropped in 96 s), so the first-person muzzle flash never started and own fire sound was silent; the fov==95 path was already correct | `om_fxslotstack 1` = the 1.07f re-start rule; pool admission has no switch |
| Sound index table | 355 sound slots (configstrings 292..646); one more ends the level with "*Index: sound overflow" (SPEC-001 name indexes, SPEC-203) | 511 slots: indexes 1..355 as before, 356..511 in configstrings appended after the 1.07f layout (3555..3710; their precache pointers follow the 1.07f client block of the sound struct, OMsnd reads them there). The wire index stays 9 bits (svc_sound flag 0x20, entity U_SOUND256). Single player sends the extension after skipping the Ghoul names; a save carries it in an optional `CFSX` chunk after `CFST` | a single-player map run in deathmatch (tsr1, jpn3) indexes the six player death-voice sets (168 sounds) on top of its own and overflowed with both game modules | none (no 1.07f configstring index moves; 1.07f network compatibility is already given up) |
| Deathmatch on a single-player map | no `info_player_deathmatch`: both game modules stop with "Couldn't find deathmatch spawn point"; the level's string package is not registered in deathmatch and its first text ends the level ("String package not registered for ID 7100", jpn3) | the engine hands the game a copy of each `info_player_start` as an `info_player_deathmatch` when the map has no deathmatch spot (console: `deathmatch: no deathmatch spawn points, N single-player start(s) used`); with `deathmatch` set an unregistered package gives empty text (developer line) instead of dropping the level. Single player is unchanged | any map can be played in deathmatch, in mode A too | none |
| Yamagi main-loop cvars | — | `busywait`, `cl_async`, `vid_maxfps` (and other Yamagi cvars of the base engine) stay | the Yamagi frame loop needs them | — |
| Script text print (G6b) | a script PRINT of a text uses the text as a printf format string without arguments (SPEC-751 §4) | the text is printed literally | a `%s` in level data would read stray memory; no stock script prints text | — |
| Bot item requests (G5) | the bot writes the player module's pending item request field directly (SPEC-AMEND-005 G5.4) | the request goes through the module's command method (`itemnext` / `itemuse`), which stores the same pending request but swallows it while a hand pseudo-weapon is finishing (SPEC-601 §6) | the inventory interface has no method that writes the field, and OpenMerc's own player module need not keep the original's object layout | — |
| `bot_wp_pathinfo <n>` with an invalid number (G5) | prints an unrelated large number in `... is not a valid path.` (black box, F5) | prints the number given | the original prints a stray value | — |
| Video page (V1) | `menus/m_video.rmf` of pak0: video driver (opengl32/3dfxvgl), 4:3 modes 640x480..1600x1200 as `gl_mode` 3..9, colour depth, alternate textures, texture formats / S3TC (SPEC-800-803 pages, `video.cfg`/`applyvid.cfg`/`default_video.cfg`) | OpenMerc's own pages in `base\zz_openmerc.pak` (sources `data/base/`): resolution list = Desktop (`r_mode -2`) plus every fullscreen size the display reports through SDL (MENU2, see "Resolution list"), display mode windowed / fullscreen / borderless (`vid_fullscreen` 0/1/2), vertical sync (`r_vsync`), frame-rate limit (`vid_maxfps`), field of view (`fov`), widescreen 2D (`scr_aspect`), Hor+ field of view (`horplus`), menu/text size (`ui_scale`), HUD size up to 4x (`scr_hudscale`), anisotropic filtering (`r_anisotropic`), MSAA (`r_msaa_samples`); rows without an effect in the GL3 renderer removed; same staging pattern (`menu_*`, Apply, Defaults). New labels are English and Russian (`strip/menu_omvideo.sp`, ID 199); reused stock labels keep the install's language | the 1999 page offers dead choices and no modern mode; owner's decision 2026-10-25 (docs/impl/V1.md) | delete `base\zz_openmerc.pak` to get the stock page |
| UI scale (MENU2) | menus, HUD and console are scaled from the window width (SPEC-412) | one uniform whole 2D factor for menus, HUD and console: `ui_scale 0` (auto) = the largest whole factor that fits a 640x480 canvas into the window when it is at least 2 (1080p 2, 1440p 3, 2160p 4), else the exact fit; the menus are laid out in a virtual window W/f x H/f; the 640x480 canvas is centred, together with the side panel when it is shown (menu-scratch: `menu_rail`, 3:2 and wider; the factor then fits 852x480); fractional factors draw pics and fonts with linear filtering | crisp text and consistent size at 1080p/1440p | `ui_scale`; `scr_aspect 0` or `om_menusoft 1` give the original layout |
| Menu side panel (menu-scratch) | menus are a 4:3 page; navigation between the sections goes through the tab pictures and the main page | on 3:2 and wider windows a panel left of the page lists the sections (campaign, multiplayer, settings, other) with stock fonts and icons and marks the open page; mouse, TAB and gamepad shoulders reach it; full-screen stretched backdrops (mission failed, end screen) keep 4:3 and are pillarboxed black | the widened window had empty sides and the stretched art was distorted | `menu_rail 0` (video page "Menu Side Panel") |
| Wide menu layout (menu-scratch) | the tab pages are a 640x480 composition around the web_folders Ghoul model; the 1.07f GameSpy patch adds a GameSpy logo to the join screen | `menu_layout 1` (default, archived): tab pages fill the window - nav panel, tab strip, framed panel with title, content and footer (ticker and buttons), drawn by code (flat panels, own colours, no retail menu art); the folder model is not shown; stock widgets are re-slotted and their columns widen with the panel; the GameSpy logo frame is dropped | the 4:3 composition left most of a wide window empty and the logo covered the server list | `menu_layout 0` |
| Studio logos | every start opens the disclaimer, then the studio reel, and a new campaign plays `tsr1/nycintro` (Activision, Raven and the New York cameras) | First block of the Gameplay page and the first row of the video settings page, archived `om_showintro` (default 1). 0 skips the disclaimer and the studio reel only. Mission cinematics, including `tsr1/nycintro`, still play and still end on the use key | the startup splash could not be turned off from the menus | `om_showintro` |
| Version string (menu-scratch) | console corner "Yamagi Quake II v8.71pre" (base engine), menu without a version | "openMERC V<git describe>" (owner decision t90u; one define, `OM_VERSION_STRING` in engine/src/common/header/om_version.h) in the console corner, the start-up line, --help, the window title and under the main menu (`om_version`); renderer names and error texts say openMERC; console corner text in plain font characters; the `version` serverinfo cvar stays "1.07fx86F" (protocol) | the base engine's name and version were misleading and printed as Cyrillic in the Russian font | - |
| Menu lists (menu-scratch) | a list steps through its values with the mouse buttons | the arrow keys and the gamepad d-pad left/right step it too | menus usable with keyboard or gamepad alone | none |
| Jump sound gate (engine-services) | the game module plays `jump.wav` on CHAN_VOICE every frame a jump starts, so holding jump while sliding up stairs repeats it (~30-88 sounds in 2.5 s, black box) | mode B: the game plays it only on a rising edge of JUMP_HELD; mode A: the server drops a client's CHAN_VOICE `jump.wav` that has no JUMP_HELD rising edge (`sv_om_jumpgate 1`, default); ordinary jumps 10 of 10 | owner report 2026-10-26: one jump gave many jump sounds | `sv_om_jumpgate 0` (mode A) |
| Gore chunk size (MEAT2) | flesh TE 18 debris picks a rock mesh by its size class (class 4 clamped to 3 = `ROCK_LG`); gibbody/mpgsplatter emitters spawn `chunks_meat` at full model size | all flesh TE 18 debris uses `ROCK_TINY` with the flesh skin; emitter `chunks_meat` debris is scaled by 0.08 | the pieces were the size of half a person; the owner confirmed the new size on 2026-10-27 | none (rebuild) |
| Player movement: Quake II rebase (Q2PM) | SPEC-314 (1.07f): ground friction 6 on every axis; sliding along planes scales the speed by a rub factor 1 + 0.5 (u . n) (Behaviour 12); the ground probe zeroes vz on any hit (row 13, landing velocity); the snap tries the 1/8 grid value truncated toward zero first (Behaviour 15) | the yquake2 `pmove.c` rules with only the SoF deltas (speeds and speed byte, duck/lean heights, stagger, step-slide decision, ladders/slick, timers): Quake II's multi-plane clip with crease and no rub; vz is zeroed by the probe only on real ground, so too-steep slopes are slid down; on ground with a negative z the snap tries the floor-side grid value first; the OpenMerc `LateralFriction` (MENU2/ICE2) is removed - a 90 deg wish change again skids ~0.37 s / ~45 u and chained diagonal changes reach ~330 u/s, as in 1.07f and Quake II (`sofpm_ice`) | the 1.07f landing rule and truncating snap trapped the player 0.125-0.375 u above floors with a negative z (6-8 ms moves at 125-165 fps fall < 1/8 u, the snap lifts back, the probe zeroes vz): ground only at the end of every 4th move, no friction, no jump, a constant slide (owner report 2026-10-27; kos3 -863 16 -28, xprobe SLIDE_STILL); this hover was the "ice" | rebuild from the SPEC-314 sources (`sofpm_test` H1-H5 then fail) |
| Page clipping (MENU2) | page contents are clipped to the page frame | unchanged for contents; only the backdrop of a page on the canvas edge is widened to the window edges, models and items stay clipped to the frame | widened rectangles made panels and models slide outside the canvas | `scr_aspect 0` |
| Static tab poses (MENU2) | a Ghoul menu model in a static pose shows that pose | the same; the engine starts no events for static poses (SPEC-AMEND-005 I6m.7), which would overwrite the stored pose fraction with the clock | every page showed the end pose of the tab folders (button tops missing) | - |
| Russian strings (MENU2) | the language is a fixed text slot of the string packages | `om_language auto` (default) detects installs that keep Russian in the TEXT_ENGLISH slot (CP1251 letters in `strip/menu_generic.sp`); then a TEXT_RUSSIAN text of an entry wins, so OpenMerc's own packages follow the install's language | the Russian 1.07f install showed OpenMerc's pages in English | `om_language auto/ru/en` |
| Menu text fallback (MENU2) | a missing string reference shows the raw reference | looked up once more as `OMFILL_<reference>` in OpenMerc's own `strip/menu_omfill.sp` (texts written from scratch) | several stock pages reference texts no 1.07f package defines (bot menu, unshipped modes, dossiers) | delete `base\zz_openmerc.pak` |
| Own menu wording (MENU2) | stock references show the stock text | a reference is looked up first as `OMOVR_<reference>` in OpenMerc's own `strip/menu_omovr.sp` (ID 196, texts written from scratch): settings tab tips, the titles of the gameplay ("scale") and mouse/movement ("misc") pages, the audio/video/scale/misc tickers | the stock texts describe the 1999 pages (e.g. "press Apply" on the audio page, "scaling options" for view/world/violence) | delete `base\zz_openmerc.pak` |
| Quotes in menu texts (MENU2) | a double quote inserted into a quoted menu string ends the string | it becomes an apostrophe | localised packages quote names and broke page parsing | - |
| Resolution list (MENU2) | fixed `gl_mode` list | list keyword `vidmodes` appends the display's fullscreen sizes as `WxH`; `om_vidstage` stages `desktop` or the current `WxH`; `om_vidapply` sets `r_mode -2`, or `r_mode -1` with `r_customwidth/height` | every size the monitor supports, no dead entries | - |
| Console always available | `console` 0 (CVAR_NOSET): the console key works only after `+set console 1` on the command line; it is ignored over the menus, and at the start-up menu it starts the attract demo (SPEC-312 5.1) | `console` defaults to 1; the `` ` ``/`~` key toggles the console in the game, over the menus and at the start-up menu (closing it there brings the main menu back); closing it hands the keyboard back to the game. Cheats are untouched | owner requirement: the console must work out of the box | `+set console 0` |
| Default controls (MENU2) | stock `configs/default_keys.cfg` (1999 layout) | own `configs/DEFAULT_KEYS.cfg`: WASD, mouse fire/alt-fire, wheel weapon cycle, Q last weapon, 1-0/-/= weapon slots 1-12, E use, F/G lean, R reload, Tab scores, T/Y chat, ` console; applied by the stock start-up only where `config.cfg` has no binds (the user's `config.cfg` is executed afterwards and wins); key page "Defaults" executes it | modern layout without touching existing configs | the key page's preset list |
| Last weapon command (MENU2) | no such command | client command `weaplast` selects the previously selected weapon slot (tracked from `weaponselect` sent to the server; wheel switches are not tracked) | common modern binding | - |
| Audio output device (MENU2) | the sound driver always uses the system default output | OMsnd `s_om_device` (archived, `default`): a named OpenAL output, falls back to the default when it is missing; the audio page lists the outputs (list keyword `snddevices`, names converted to CP1251, "OpenAL Soft on " prefix dropped, labels cut to the page width); ignored while `s_om_wavefile` captures | choose speakers/headphones/HDMI without changing the Windows default | `set s_om_device default` |
| Speech volume (MENU2) | one effects volume `s_volume` for every sound | OMsnd `s_om_voicevolume` (archived, initial value = `s_volume`) scales ADPCM speech under `sound/cin/`, `sound/speech/`, `sound/enemy/`; `s_volume` keeps the rest; `s_om_gain` is the master over everything | separate dialogue level | set it equal to `s_volume` |
| Live output settings (MENU2) | output changes need `snd_restart` | OMsnd applies `s_om_hrtf`, `s_om_limiter`, the mixing rate/refresh (ALC_SOFT_device_reset) and `s_om_device` (ALC_SOFT_reopen_device) on the next sound frame without reloading sounds; `s_om_reverb` takes effect per voice on its next update | settings page rows act at once | `snd_restart` |
| Bordered menu texts (MENU2) | text in a bordered `<text ... border>` sits on the bottom border | the text is lifted by 2/9 of the font height so it is centred inside the border (all pages and stock dialogs) | the title font's glyphs sit low in their cell | - |
| Dialog backdrop (MENU2) | a dialog (`resize` screen) is drawn over the full-brightness screen below, whose texts run on beside the dialog box | the screen below is darkened with a black fill of alpha `menu_dialogdim` (archived, 0.6) before the dialog is drawn | the question stands out; page texts no longer look like stray glyphs next to it | `set menu_dialogdim 0` |
| Gamepad menu navigation (MENU2) | gamepad buttons reach the menus only as JOY/AUX keys (nothing uses them); the pointer can only be moved with the mouse or ALT+arrows | with `menu_gamepad 1` (archived): d-pad up/down go to the previous/next interactive widget of the page content in TAB order, scrolling a scrolling page so that widget shows; the shoulder buttons go through the fixed tabs and buttons; d-pad left/right act as LEFTARROW/RIGHTARROW (sliders, lists); A acts as ENTER; B and BACK as ESCAPE. Key-binding rows waiting for a key still get the button itself. Keyboard TAB keeps the stock order (SPEC-801 7.5) | menus usable from a controller | `set menu_gamepad 0` |
| Menu pointer | the pointer moves by the raw mouse movement in screen pixels, with no sensitivity (SPEC-801 7.2). The grab stays on while a menu is open, so that movement is the unscaled raw device | while a menu is open the raw grab is released and the drawn pointer tracks the desktop cursor, including its speed and acceleration. Play keeps the raw grab. A touch screen is unchanged (the finger places the pointer) | at 4K the raw pointer takes a long physical move to cross the menu and ignores the speed the desktop cursor already has | - |
| Savegame date labels (MENU2) | the load/save grid shows the savegame time as stored ("Mon Oct 26 22:55:57 2026"), wider than its 128-pixel cell, so labels of neighbouring saves run into each other | shown as "2026-10-26 22:55"; a time in another format is shown unchanged; the file is not changed | labels stay inside their cell | - |
| Desktop defaults (V1) | first start: `vid_fullscreen 1`, `gl_mode 3` = 640x480 (`default_video.cfg`, SPEC-301/302) | first start without a config: `r_mode -2` (desktop resolution), `vid_fullscreen 2` (borderless), `r_vsync 1`, `vid_maxfps 0` (= display refresh rate), `fov 95`, `horplus 1`, GL3 renderer; `vid_fullscreen`, `r_mode`, `snd_dll` stay archived | a modern PC should start at its native resolution | `default_video.cfg` of the stock pak, or the video page |
| Max quality defaults ([pt69u]) | stock SoF / earlier OpenMerc: `r_msaa_samples 0`, `r_anisotropic 2`, `gl_texturemode GL_LINEAR_MIPMAP_NEAREST`, `r_farsee 0`; modern FX masters off | fresh config: `r_msaa_samples 8`, `r_anisotropic 16`, `gl_texturemode GL_LINEAR_MIPMAP_LINEAR`, `r_farsee 1`; modern FX masters ON at high (`r_om_*`, see docs/impl/GFX-modern.md §14) | owner asked for maximum graphics by default; archived configs keep saved values | lower the video-menu rows / cvars |
| `vid_maxfps 0` (V1) | Yamagi: values below 1 are clamped to 999 | 0 (the default) = the display refresh rate reported by SDL (165 when none is reported); 1..999 as in Yamagi | a config-free default that follows the display; the video page has "Frame Rate Limit: By Display / Manual" (`menu_maxfps_auto`, staged by `om_vidstage`, applied by `om_vidapply`) and "Manual Limit" 30..300 or unlimited (`menu_maxfps`) | `vid_maxfps <n>` |
| `r_anisotropic` (V1) | SoF: `gl_ext_anisotropic` 1 = 2x anisotropy (SPEC-413 §8); Yamagi `r_anisotropic` registered but unused in this fork | `r_anisotropic` 0 = the SoF rule, 1 = off, N = N x (clamped to the GL maximum); default 16; re-applied at once when changed | a selectable degree for today's GPUs | `r_anisotropic 0` |
| Graphics defaults (menu-scratch) | SoF / V1 defaults: bilinear (`GL_LINEAR_MIPMAP_NEAREST`), 2x anisotropy, no MSAA, `gl_detailtexturingdistance 250`, `ghl_light_method 2` | maximum quality on a PC without a config and with the Defaults button: trilinear, `r_anisotropic 16`, `r_msaa_samples 8` (the window code halves it until the driver accepts), `gl_detailtexturingdistance 1000`, `ghl_light_method 3`, `ghl_shadows 2` (what the original client's driver cfgs set) | owner rule: graphics defaults at maximum | set the old values on the video page or in the console |
| Aspect-correct 2D (V1) | menus: screen scale s = W/640 (SPEC-800 "Coordinates and scale"); HUD x offsets scale by W/640, y by H/480 (SPEC-310); console glyphs by Yamagi's integer scale | `scr_aspect 1` (default, archived): s = H/480, the 640x480 design canvas is centred in the window, with the menu side panel at its left on 3:2 and wider screens (menu-scratch; frames, bolted models, pointer and layout inside it; backdrops, backfills and borders of frames touching a canvas edge are extended to the window edge); HUD sizes and centre-relative offsets scale by s, left-/right-anchored elements (rank, CTF/control flags) keep their distance to the real screen edge; console/notify glyphs 8 s. `scr_aspect 0` restores the width-based scale. At 4:3 both are identical (640x480 pairs: 24/28 pixel-identical, the rest animated content) | at 16:9 the original's 4:3 layout overflows the window by 33 % (bottom of every page cut off) | `scr_aspect 0` |
| Menu screens after a mode change (V1) | `vid_restart` is synchronous: the pages built by the Apply key list see the new mode | `vid_restart` is deferred to the next frame (Yamagi); the menu stack is therefore rebuilt (same screen names) when the window size or `scr_aspect` changes while menus are open | without it the pages keep the old window's layout after Apply | — |
| HUD scale (V1) | HUD pictures, SoF fonts, centre prints and the scoreboard layout are drawn 1:1 at any resolution; elements are placed by percent (SPEC-310 §2) | `scr_hudscale` (archive): 0 (default) = one uniform factor f = the canvas scale s = H/480 (1 with `scr_aspect 0`), 1 = 1:1 as the original, any other value = that factor; the HUD lays out in a virtual window of W/f x H/f and the renderer scales every 2D primitive (`OM_Set2DScale`), so corners stay corners; world labels and the debug graphs stay in window pixels; test helper `om_centerprint <text>`; video page row "HUD Size" | the 1:1 HUD is postage-stamp size at 1440p (owner, 2026-10-25) | `scr_hudscale 1` |
| Text size (#1) | console, notify and chat lines, centre prints, subtitles and the typewriter text have one fixed size | `scr_textscale` (archive, 0.5..3, default 1) multiplies their automatic size: the console (`r_consolescale -1`) by UI scale x `scr_textscale` (TrueType face, sharp at any value), the centre prints, subtitles and typewriter text by HUD factor x `scr_textscale`, rounded to a whole factor from a HUD factor of 2 so the SoF bitmap fonts stay sharp; the typewriter wraps earlier when its 104 columns no longer fit; video page row "Text Size" (100%..300%). A HUD weapon name wider than the tray (long localized names) is moved left to stay on screen | readability at high resolutions (GitHub issue #1) | `scr_textscale 1` |
| Undefined string id | a string-package print or format of an id that the package does not define drops the level with `String ID xxxx not defined` (SPEC-001 #48-#50) | a console warning once per id; the text is empty and the game goes on | localized installs (Russian GOG strip files) lack ids the game prints; the campaign dropped to the console on an item pickup | — |
| Picture lookup order / console background | Yamagi probes `pics/<n>.pcx`, then Heretic 2's `pics/misc/<n>.m32/.m8`, then SoF's `pics/console/<n>.m32` | SoF's `pics/console/` before the Heretic 2 paths; the console background is looked up once (missing -> a black fill) | the failed `pics/misc/conback` probe logged `Can't load` every frame the console was shown (1600+ lines per session) | — |
| Command buffer size | 8192 bytes (SPEC-302 "Command buffer"); an `exec` of a larger file is dropped whole with `Cbuf_AddText: overflow` | 32768 bytes | the engine's own `config.cfg` passes 8 KB, so every saved setting was lost at start | — |
| `//` comments in command text | a `;` inside a comment still splits the line (Quake II) | a `//` outside quotes at the start of a word comments out the rest of the line, `;` included | a comment "...; the same values" ran the command `the` | — |
| Timed autosave | a save is written only by the player and at the level start (`auto`, SPEC-303) | every `om_autosave_interval` minutes of game time (default 3) the next quiet moment in the single-player campaign is saved to `autotime1` / `autotime2` (rotating, shown as "Autosave" in the load menu, a localized console notice); it does not spend the limited saves of the harder skills | owner request t95u: lose at most a few minutes of play | `om_autosave_interval 0` |

## Mode B game module, 2026-11-01

- **World spawner (SPEC-761 8):** the world spawn step was missing (the alert meter rose but no character was ever
  created). Implemented as specified; `level.sight_client` is now kept up to date by the AI manager (it was never
  set, so `Nav_HiddenSpawnSpot` always failed). Deviation: when the rule-10 search finds nothing (it only takes nodes
  nearer than 600 outside the PVS, rare in open areas), `Nav_HiddenSpawnSpotWide` takes one of the six nearest nodes
  256-1200 units away that the player cannot see (line of sight blocked, or behind him beyond 400) and that have room.
- **Level spawner spot (SPEC-761 6.2), irq3a:** a spot is still hidden-only on the first try. A limited spawner
  (health quota, not an unlimited one) that has been on for 4 seconds and still has no hidden spot in range may use
  a spot the player can see, never one inside the lip radius. At irq3a's cargo door every spot inside 769 units is in
  front of the player, so a hidden-only search never fills the quota, `killtarget` never runs and Hawk types for the
  script's 30000 seconds. The floor trace is world-solid only and a miss is rejected: a miss used to place the soldier
  256 units under the spot, and a trace that starts inside the body already on the point comes back as a miss, so the
  rest of the line was never tried. When the designed point's box is taken, the next try is 48, 96 or 144 units along
  the spot's facing, still on a floor and outside the lip radius. `killtarget` is unchanged: the quota must be met and
  nobody from the team still alive. An early `killtarget` (the moment the last soldier was created) is not restored.
- **Character boxes (SPEC-700 rule 15):** the top is raised to the view height only for living standing characters.
  Corpses and cowering or lying civilians kept a ~60-unit invisible column above them that stopped shots.
  After a cinematic, corpses get SOLID_CORPSE back instead of SOLID_BBOX.
- **Death animations:** a falling death (`_2bk`, `_2frnt`, `blown`) is chosen only when the floor it needs is free
  of walls (64 units, 112 for the blown-back throw); otherwise the chain falls through to an in-place death. The
  blown-back throw is scaled down by the room behind the body. The original had no check and bodies fell into walls.
| Light probe (GL3 renderer) | the first lightmapped face along the probe, either side; a direction probe that hits nothing in 256 units gives 0.1 | only faces turned towards the probe count; a direction probe that hits nothing falls back to the probe straight down | the view weapon and characters went black under beams and in the open (ger1 dock, irq1b, sib1) | — |

## Scripted shots and deaths in cinematics (2026-11-02)

Owner: cinematics broken - jpn2 hostage "just moves and everything stops", the tsr1 intro policeman falls apart from a
pistol, Sabre "shoots the hostage and hits nothing".

- **Aim of a scripted shot with a target-bolt selector** (SPEC-AMEND-006 G2.11, ai_fire.cpp ScriptedShot): aimed a
  fifth of the way from the bolt towards the target's origin instead of exactly at the bolt. The bolts sit on the skin
  (sbolt_mouth on the face); a ray at one grazed the mesh and passed through - Sabre's lethal shot at the kneeling
  hostage (tsr1 nycintro, ai 182) missed, and a lethal action ends only with the target's death.
- **A corpse bolt that is not in the death sequence** (g3_ghoul.cpp G3G_BoltMatrix, g3_shot.cpp, g3_human.cpp RecordZone): GetBoltMatrix writes the identity at the local origin when the bolt is absent, so the old 1e30 marker never survived and the volume sat on the model origin. A bolt that is not in the current sequence is skipped. A standing volume with no gore owner still selects the head zone or a leg zone, so the wound path runs.
- **Scripted kill setting only on a living body** (SPEC-720 11.1, g3_human.cpp): a corpse keeps the hit's own damage.
  The tsr1 executioner's second lethal action (ai 101) shot the dead officer; that hit resolved no zone, so the corpse
  zone rule (11.6) did not cut the 9999 and health - damage < -750 gibbed him.
- **Death room check off in cinematics** (DeathFits, our own addition for falls into walls): a scripted scene keeps
  the original's death choice. jpn2's kneeling hostage (bench behind her) got the blown-back death and flew across the
  room instead of sinking back from her knees.
  Verified against the original game module on the same engine (jpn2 intro) and on screenshots (tsr1 intro).
  77 lethal scripted shots in 37 scripts use these paths.

## Bodies, limbs, limits, storm (2026-11-02)

Owner: "a quality corpse falling algorithm, never into walls"; "severed limbs should not vanish quickly, settable";
"raise all engine caches and draw distances, it is not 2000"; "mirrors at 70 % of the scene"; "rain with a
thunderstorm on jpn2".

- **Corpse settling** (g3_human.cpp SettleCorpse): while a body falls, each frame a horizontal ray runs from the body's
  column to every gore-zone bolt; the deepest point inside a wall (plus 2 units) is pushed out, at most 6 units per
  frame, by a box trace. At rest it is settled three more times (up to 40 units) before the blood pool. Death choice
  (DeathFits) sweeps a 24-wide box at two heights along the fall: a sideways death needs room on both sides (56).
  Original: none of this; bodies fell and stayed half inside walls. Off in cinematics.
- **Directional corpse wall shove** (ai_actions.cpp DyingAction): the old facing-based fallback could move a supported
  corpse along a nearby wall for several frames. It is now off by default; `om_corpse_wallpush 1` restores that path for
  A/B comparison. The measured settle/placement path remains active.
- **Death waiting in the air** (ai_actions.cpp DyingAction, g3_human.cpp CorpseState, g_phys.cpp OM_SettleDeadBody):
  a death animation that reaches its "in air" note pauses until the body lands, or for 2 s, and the corpse freeze
  (7 s) waits for a real death pose. A prop box with an upward face is a floor, including the subway train the sabre
  chase runs on. A character or a steep face does not end the probe. A corpse that has not landed keeps the velocity
  physics gave it. The blown-back death does not add the upward 100 or lift the origin: that arc left the body at the
  kill height. A body whose box touched a wall or a window sill never got a ground entity: it stood frozen on the
  death's first frames (owner's jpn2 screenshot 2026-11-02, "NPCs often freeze in a pose and do not fall").
- **Corpse on a slope** (g_phys.cpp SV_CheckGround, SV_FlyMove, OM_SettleDeadBody, om_corpse.c OM_CorpseSlope):
  a movement box on a ramp starts inside the face, so the ground check cleared the floor and the stuck-move
  unstick added an upward hop. The body landed and hopped again. A supporting face (normal_z at least 0.7) now
  keeps the corpse where it already stands and clears that hop. A steeper face is still not a floor. The corpse
  slides down it and does not jump. A kill in the air still drops onto the first real floor.
- **MPG and flamethrower aim** (g_weapon.cpp WeaponFire): the stream goes from the muzzle to the point under the
  crosshair, as the converging bullet weapons do. From the muzzle parallel to the view it passed 9 units beside the
  centre, outside a character's +-8 box: neither weapon hurt anyone (owner 2026-11-02). The server's othermz beam and
  world/fthrower stream no longer go to the shooting player, who draws its own playermz effect (the original's
  behaviour, docs/impl/I5.md beams1).
- **Map fixes** (g_spawn.cpp G_MapFixes): a trigger that a player can walk around gets a larger touch box (its target
  and once-only rule stay). jpn2: the office lights (`officelt`, style 33, start off) came on from a line across the
  west corridor only; entered from the lift lobby the office stayed dark (owner 2026-11-02). The box now covers the
  office's lamps (x -1040..-240, y 840..1600). Only a new start of the map has it (a save keeps the old box).
- **sib1 sky** (g_spawn.cpp SP_worldspawn, gl3_surf.c, gl3_warp.c, gl3_post.c): the map's worldspawn says
  `sky none`, so the sky box loaded six blank faces and the 735 `SURF_SKY` openings (`siberia/no_draw`) showed
  the colour buffer. sib2, sib3 and tsr2 already use `pics/sky/sib.txt`. sib1 now asks for that same sky. A sky
  name the map sets itself is left as written. Those openings were also dropped by the node walk (the face is
  drawn only when the node plane's side matches, and sib1's caps sit on the other side), so an opaque fog
  decided nothing was sky and painted its own colour over the hole. A visible leaf now submits its own sky
  faces. Inside that fog, a real opening draws the whole box, which lands only where the world left the depth
  clear; a view with no sky face still fills its holes with the fog colour (tsr1). The volumetric march used
  to follow a sky pixel out to the box (~37800) and through every overlapping pocket of the snow volume, and
  the mountains came out a flat lid. A sky-box ray (between 30000 and 64000, not the cleared far plane and not
  a world surface) stops at 320, and the stacked pockets cannot take it below 45% of the sky. The distant map
  stays hidden.
- **Severed limbs** (rg_special.cpp RgLimbAI, cvar g_limbtime, archived, menu Game > World): a limb fades after
  g_limbtime seconds (default 120) when nobody looks at it, or after twice that anyway; 0 = the original rule (30 s, or
  as soon as it is out of view). Original: a limb went as soon as it was unseen.
- **Bodies kept** ai_maxcorpses default 24 (original 10), menu choices 2, 5, 10, 24, 40.
- **Limits:** FX_MAX_RUNNING 1024, FX_MAX_PARTICLES 8192, FX_MAX_DECALS 4096, FX_MAX_DEBRIS 2048,
  fx_maxdebrisonscreen 64, cl_max_debris 512, cl_max_quads 1024, the Ghoul chunk cache 64 MiB (original 3 MiB).
- **Mirrors** render at r_om_mirror_scale (0.7) of the window per axis (about half the pixels).
- **jpn2 thunderstorm** (r_om_rain_maps): rain, lightning and the sound of the downpour on a map that has none; the
  bolt only over open sky, never over a tower of the map or of its painted sky box (GFX-modern.md "jpn2
  thunderstorm").
- **Test aids:** om_testmode 1 (single player): god mode, no target, noclip every frame; omkill kills the nearest
  living monster; omaudit (cheats) puts the player in front of every enemy of the level in turn and reports who
  does not react (docs/impl/AIAUDIT.md). Not in the original.

## Scripted scenes (2026-11-08)

- **A push named `playerpush` leaves AI characters alone** (g_trigger.cpp, tsr1 and jpn2): the original pushes everything alive. tsr1's camera
  room uses a push named `playerpush` (speed 900, i.e. 9000 u/s, push once, switched on for 0.5 s as the door is kicked
  in) to throw the player back from the door; a skinhead standing in the doorway was thrown into the room instead and,
  as the first toucher, used the push up. Other pushes (closet, stall, blasts, the sib2 helicopter rule) are unchanged.

## Savegames survive rebuilds (2026-11-08)

- **Pointers saved by name** (game/src/save/save_symtab.cpp, tools/om_symtab.py): callbacks and static tables are
  saved as the names of their symbols (OMSY chunk after FTSZ; "name+hex" inside a table), resolved by the reading
  build's symbol table, which the build writes into the module from the linker map (MSVC /MAP, LLD -Map; Python 3
  needed). FTSZ is 'OMG2' and checks only the record layouts (entity, client, level, entity image, extension count):
  a rebuild with other code reads the save, a change of edict_t / gclient_t / level_locals_t still refuses it. Saves
  of the former format ('OMG1', offsets of one build) are refused. The original module's saves never loaded.

## Pickups (2026-11-08)

- **Items within reach** (p_client.cpp, single player): an item is picked up when it is within 24 units to the side,
  8 below or 24 above the player's box and in sight of the eyes - not only when the boxes overlap (an armour vest on
  a shelf needed a jump onto it).
- **A dropped weapon comes loaded** (g_items.cpp): a weapon a character dropped carries no rounds and was given with an
  empty clip; it is given with a full clip, as a weapon lying in the map.
- **Pickup line** (cl_hud.c, cl_strings.c, `cl_pickupmsg` on the Gameplay page): a plain print during play (a pickup,
  "can't carry more") is the small line in the top left, out of the view. `cl_pickupmsg` 1 is the large line centred
  under the top of the HUD for 3 s (a phone, where the touch trays cover the corner), 2 is both, 3 is neither. The
  text stays in the console log. On Android the default is the centred line.
- **Damage direction marker** (cl_hud.c, g_combat.cpp): a short red arc around the crosshair towards the attacker,
  turning with the view and fading over a second; the attacker's world yaw rides in the unused high bits of
  stats[15] (0x4000, bits 7-13) beside SoF's direction flags. Test aid: cl_om_dmgtest <yaw>.

- Weapon ownership (2026-11-08): `PlayerInventory::OwnsWeapon` returns the flag bit `1 << weapon` (SPEC-AMEND-006 I7.13); the game declared it `bool` and read only the low byte, so weapons 8 and up (shotgun and heavier) were never owned for the game: picking one up that the player already had gave no ammunition and the item was gone, the saved inventory cvars and the view-model precache missed them. Declared `int` now.
- Damage direction marker (2026-11-08): the bullet path (`damage/g3_damage.cpp` HitDirection) also carries the attacker yaw (0x4000 + bits 7-13); before, only `T_Damage` set it and a real hit showed no marker. Test aids `omhurt [dmg]`, `ominv`.

## Lights of models out of view (2026-11-13)

- A Ghoul model's own lamps (a TV monitor's glow, a lantern) reached the frame only through its draw, and a model
  outside the view is not drawn: turning away from the monitor in the tsr1 ticket booth put out its light on the
  floor, the bench and the cabinet that were still in view. The renderer keeps the lights a model gave while drawn
  and gives them again in the frames it is culled, while it stays in the scene (gl3_sofapi.c, MLC). Checked at
  omsetpos 434 -155 -179 with yaw 287 / 332 / 7: the room keeps its cyan light. Not in the original.

## Weapon swap (2026-11-13)

- **Swap the weapon in hand for one on the ground, in the manner of Crysis 2** (game g_weapswap.cpp, HUD cl_hud.c;
  owner request). In SoF a weapon that would pass the carry weight (single player `sk_maxencum`: 10/7/5/5 by
  difficulty; Realistic 4) is refused with "ENCUMBERED" (its ammunition is taken once). Now such a weapon in view
  within 96 units of the eye (or under the feet), not behind a wall, shows its name and "Hold <use key>: replace
  <weapon in hand>"; holding the use key 0.5 s drops the weapon in hand (the player module's own drop: throw hand,
  the weapon falls with its clip) and gives the one on the ground as a pickup (its message and sound; an empty clip
  when its ammunition was already taken), then raises it. One swap per press. When the weapon in hand cannot make
  room the line says "No room: hold a heavier weapon" (another of the player's weapons would) or "Too heavy to
  carry" (none would), and the key does nothing. Weapons that fit are still picked up by touch; deathmatch without a
  weight limit is unchanged. Mode B only (the game module's work); the HUD reads free bits of stats[13] (bits 7-13
  above the grenade count), which the original game module leaves at 0. Test: tests/X1/weapswap.cfg; test aid
  `omswap` (cheats): the limit, the weight and why each weapon item near is offered or not.

## Steering under a low ceiling (2026-11-13)

- **The steering probe fits under a low ceiling** (ai_decisions.cpp Steer): SPEC-710 C8 probes each direction with
  the owner's box, its top raised by 16. Where the owner fits and the raised top does not, the probe starts in the
  world, every direction reads 0 and the owner never takes a step towards its target. Such a probe is now traced
  again with the owner's own box; a probe that starts in another character is unchanged. irq3b: the flamethrower
  brute at -3044 1359 -41 stood idle 205 units from the player, out of the 64..160 range of its weapon; it walks
  towards him now. Not in the original.

## Characters on props (2026-11-12)

- **A character resting on a prop has ground** (ai_object.cpp Think, rule 11): the ground check of a think ran only
  when the ground entity's link count had changed (SPEC-700 rule 11), so a character with no ground entity was never
  asked again; a landing takes only the world or a solid 4 entity as ground (SPEC-760 B4), not a prop. Without a
  ground entity the combat plan only stands (CombatPlan). A character with no ground entity is now ground-checked
  every think; the check itself leaves a rising character alone. tsr1: the three skinheads on the second train
  (rtskinhead1-3), carried by it without a ground entity, planned combat for the whole ride and only played idle
  records; with ground they fight. Not in the original.

## Door clearance (2026-11-13)

- **Sliding doors are not held by people near the world origin** (g_func.cpp door_close_check, SPEC-760 B5.7): the
  clearance check before a door closes looks for players and characters within 96 units of each team member's origin
  point. For a sliding brush door without an origin brush that point is the door's movement offset, near the world
  origin, so the check "practically never blocks" (the spec's note) - except on a level with a living character
  standing near the world origin, where it then held every sliding door of the level for good. sib3: the cleansuit
  man at (-72 0 56) kept the front door (t360) open and held the blast doors shut when checkpt2 toggled them back
  open after the button, so the level could not be continued; arm1 and arm2 also have a character there. The check
  now applies to rotating doors only (their origin is the hinge); the portcullis keeps it. A door that starts open
  (spawnflag 1) and is toggled back to its open place is never held. Test: tests/X1/sib3_blastdoors.cfg; test aids
  `om_doordebug 1` (prints who holds a door), `omusetarget` (what the use key would act on, with every candidate),
  `omuse <entity>` (its use-key reaction as a press would call it).

## A crouched character stands up to move (2026-11-14)

- **A crouched owner with no crouched move record stands up to move** (ai_decisions.cpp `CombatDecision::PlanMove`,
  irq3b): the move choice gives a crouched body the first it has of the crouched run and the crouched aim stances
  (SPEC-722 crouched list). A body with no crouched run for its weapon gets the aim stance, so a move planned while
  it kneels, closing in or backing off, never takes a step: it kneels and aims for good. When the answer to a move
  is not a move record and the body is crouched, the move is asked again standing; the owner stands up and moves
  on its next think. Not for a character that never moves (spawnflag 128), nor for one standing on a train or on
  a prop that moves: every step off it is refused, and the tsr1 train riders, kneeling to shoot, stood up and ran
  against the train's edge. irq3b: the bodyguard with the sniper rifle on the upper floor (entity 455, about
  -2500 1041 256), too close to the player after a crouched shot, only queued `cch_a_fwd_r_2`.

## A move that gets nowhere is given up (2026-11-14)

- **Three failed moves in a row, and the combat plan stops moving for 3 s** (ai_decisions.cpp
  `CombatDecision::NonIdealPlan`, `ActionDone`; sud2): SPEC-710 C5 backs off along the retreat path or closes in
  along the navigation path on every plan, with no limit. Where the step is refused (a wall, a ledge, a prop in the
  way) the owner planned the same move think after think and did nothing else. After three such moves in a row
  that failed, it plans for 3 s as with no retreat point or no path: it attacks in place with a clear shot, else
  it stands; then it tries the move again. Fleeing (code 4) is unchanged. sud2: the worker `cutter2` at
  717 -2128 -93, too close to the player, ran on the spot against its own retreat for good.

## A scripted jump also takes off from the air (2026-11-14)

- **A scripted jump begun above the floor gets its push, and stops over its target** (ai_actions.cpp
  `GroundAction::HandleEvents`, `JumpAction`; kos2): the jump push was given only on the ground. A cut-scene actor
  placed above a ledge (spawnflag 16: not dropped to the floor) got none and fell straight down. kos2's outro: John,
  placed above the ledge in front of the gun, fell into the pit and never ran across the last shot. A scripted jump
  now takes off from the air too; since such a jump falls further than its push allows for, its sideways speed is
  cut once the actor has covered the distance to its target, so it lands clear of the wall beyond.

## Backing off while firing (2026-11-14)

- **Too close, a clear shot, and no record to back off with: attack from the spot** (ai_decisions.cpp
  `CombatDecision::NonIdealPlan`, irq3b): an owner closer than its weapon's range steps away and fires on the way,
  with the record its body gives for that step. A body with no such record for its posture and weapon gives none, or
  a stand, and nothing or an idle stand was queued think after think: the owner faced the player and did nothing.
  When the answer is not a move, an attack or an aim record, the owner attacks from where it stands. irq3b: the
  commander with the pistol at -2600 2491 -68 (entity 134). Owners that back off without firing (PFlags 8) take the
  other path and are unchanged, and so is an owner standing on a train or on a prop that moves: after the shot the
  tsr1 train riders got back-off records and ran against the train's edge.

## Riders move with the train's actual move (2026-11-14)

- **Riders follow where the train went, not its velocity** (props/prop_train.cpp `TrainRiders`, props/prop_core.cpp
  `RidersMove`, tsr1): the train thinks before it moves, so the riders rule (SPEC-770 5.9) moved whoever stands on
  it by velocity * FRAMETIME. A train held by an obstacle keeps its velocity (elasticity -1, SPEC-760 B4.7) without
  moving, and the riders were carried on: the tsr1 ride ends at a metal plate across the rails, and the player on the
  roof slid off the front and dropped to the track. Each think the riders now get last think's error (the train's
  actual move minus what they were moved) and the predicted move scaled by the part of it the train made last think.
  The train, its stop and its end handling are unchanged; other props that carry riders use `Riders` as before.

## Enemies on a train walk the roof (2026-11-15)

- **A rider approaches along the car, and a step can stand on the train** (ai_decisions.cpp `TrainRoofPoint`,
  ai_util.cpp `SlideOnTrain` and `CheckGround`, props/prop_core.cpp `RidersMove`, tsr1): world navigation points at
  nodes on the track. The corner test traces points, and a point does not hit a bbox, so every step on
  `rtskinhead1-3` was refused and they stood where the script woke them. On a train the approach is the point on
  that roof closest to the enemy, inset from the ends. The anim step slides along the roof instead of onto the
  track, the ground check keeps the train while the feet are still on it, and a rider the ceiling makes "solid"
  is still carried. Not in the original. One of the three (the one who starts furthest from that point) still
  drops off the car after a few steps; the other two stay on it and the one already nearest the player holds there.

## A soldier in the open steps into cover (2026-12-06)

- **Too far away, he goes to a corner he can shoot from; already hidden, he leans out** (ai_decisions.cpp
  `CombatDecision::SeekCover`): SPEC-710 C5 closes the distance along the navigation path, so a soldier who can see
  the player and is outside his weapon's range runs straight at him, and one with no line of sight runs the path to
  the player's feet. He now looks for a standable spot within 256 units that the player cannot see and from which a
  short step toward the player would see him, and steps there. With no such corner, and a wall to one side, he
  slides toward that wall instead of across the open; in a field with no wall he still closes in. Already in cover,
  a navigation step that would walk him into the shot is refused: he moves along the wall on the side that gets
  closer to the enemy, or holds if both sides are open. From behind cover he leans 48 units to a side that has a
  shot and fires, then keeps that shot for 2 s instead of diving back. Too close, he steps back to a hidden
  spot within 128 units that is not toward the player; if there is none, the old retreat runs. A sniper (profile flag 2), a stationary
  character, and anyone standing on a train or a moving prop are unchanged. `ai_cover 0` is the straight close-in.

## Deathmatch bots face the person they shoot (2026-12-06)

- **The third-person body faces the view** (`g_pmodel.cpp`): the player mesh was drawn with the identity turn, so the
  barrel sat 90 degrees off the view (barrel-to-view dot about 0 on dm/raven, a bot and the host). It now gets the
  same -90 yaw turn the enemy bodies use. Measured again on dm/raven: the dot is 0.95, barrel yaw within a degree of
  the view, including a bot turned to face the camera.
- **Aim, fire and strafe** (`bot_think.cpp`): SPEC-741 §7 adds the whole accuracy value (up to 120) to the yaw in one
  direction and fires while the enemy is still inside that many degrees plus 10, and §11 leaves a left strafe at
  `sv_maxvelocity` while forward and right are cut to a fifth. A poor bot therefore shot while looking a right angle
  off the target, and any fighting bot slid hard to his left. The miss is now a few degrees either side (accuracy
  divided by 8, clamped to 2..14) and he fires only once the gun is within about 16 degrees of the target. Left and
  right strafes use the same reduced command. The run button is held while moving, and the command is halved first,
  because the player code doubles it: the speed stays, the run cycle plays instead of a walk at run speed.
- **Stairs, crates and ladders** (`bot_think.cpp`): SPEC-741 jumps only after a waypoint has been blocked for a while,
  and the probe calls a stair a jump (clear at the chest, blocked at the feet). The hop then took them off the
  step-slide, and a stair in the point trace dropped the waypoint, so the next pick (nothing five units above) never
  went upstairs. A body-box step of 18 is now walked, not jumped or strafed off. A crate the box cannot step, and
  that is clear at jump height with floor beyond, is jumped while chasing, roaming or following a waypoint, not only
  after being stuck. A waypoint whose line clears once it is raised 18 or 48 units is kept. A ladder waypoint is
  kept even when the shaft blocks the line or the top is out of the PVS, or they step off it and walk away. The
  bottom is reached by its footprint (48 units across), not a 5-unit 3D test that they leave the moment they rise.
  A ladder is climbed by looking up (down on the way down): the movement code only climbs when the pitch is past 15
  degrees or jump is held, and the pitch had been left level with jump forced off. Touching a ladder also looks up and
  stops them backing off it.
- **They stop twitching in place** (`bot_think.cpp`): the mesh yaws with the view, so a new aim offset turned the whole body. The gun stays near the person. Accuracy from the personality (1 to 180, higher is better) holds the aim a few degrees off the chest and eases it there, so a poor shot still hits up close and the tracer goes past the shoulder at range. A new target is not shot in the same tenth of a second. A turn is capped at 18 degrees a frame while the error is wide, 10 inside 40, and 6 once he is within 12, so the last step does not glue the barrel to the chest: the personality's 35 snapped the whole body, and a flat cap of 8 let him slide past the point still looking the other way. The command yaw is the view minus the spawn delta, and that delta is left in place so the movement code can add it back. Within 200 units of the person he is shooting he stands and faces them. A pistol is no longer a reason to flee for the whole match. A player within 160 units is a target even if the last turn left him looking past them, and once he is within 96 units he keeps that target. Walking to a point no longer uses the 45 degree side window: that window held a full strafe for the whole turn and flipped on the edge, so he crabbed and shuddered in place. He walks once the point is within 45 degrees and does not moonwalk while turning. He does not run at a person until the gun is within 22 degrees. In the weapon's stand band, once the gun is on the target, he sidesteps if that side is open, so two bots are not statues. The body faces the view, and the step is a short command, not the old full-speed slide. While that step is mostly sideways he plays the strafe aim, and the barrel trim may yaw the mesh up to about 86 degrees to put the gun back on the shot. In deathmatch, with `bot_hunt` on, he walks the waypoint route toward the nearest living opponent even when that opponent has made no noise, so two bots on a large map do not roam apart forever. Single player still hunts only a noise. The route may start from a waypoint within 256 units of the target. The next waypoint is the first link on a path to that target, not the next index: on dm/irqdm1 the indices are not the walk, and stepping by number left him running between the same two nodes. He may take the next node after 0.25 s instead of 0.8 s, so a run at full speed does not pass the node and turn around. He does not fire until the yaw error would still land on a torso at that distance, and the pitch is within 6 degrees. A shot does not stop on the gun or lean volume in front of a player; that volume is passed through and the body behind it is what gets hit. A bot's shot spread is capped at one degree. His aim error is already in the facing, and the player movement spread was throwing the tracer past the body. A forward or back run stays the forward aim. Outside that band he only walks forward or back along the aim. Neighbouring waypoints on dm/irqdm1 sit 40 units apart, inside the 30-unit arrival radius, so reaching one immediately selected the next and he spun in place. The current point is kept for 0.8 s before it may be dropped or advanced. While already looking at someone, a point beside him is one strafe in that direction, not a sign flip. A fighting slide happens only in the range band, only once the gun is within 18 degrees, and a blocked side stops it instead of reversing the same frame. A roam into a wall turns until the way is open instead of picking a new yaw every frame. He jumps a jump pad or a real obstacle, not the clock.
- **Trip mine on the plastid** (`g_weapon.cpp`, `cl_hud.c`, `cl_sof.c`, `gl3_shaders.c`): every second map `item_equip_c4` in spawn order is an LM pickup, the 2nd, 4th and 6th. One plastid on a map stays a plastid. It is not a coin toss, and a map mine is not armed and has no beam. The body is the plastid. On the ground the only difference is a blue blinking lamp. Using LM places the charge on the face the crosshair hits, out to 128, including a spot lower than the last one. The face has to be one plane and the brick's own body has to fit, with no extra gap around it. A failed check removes the charge and gives that LM back. After it sticks it arms. The beam runs to the next surface, however far that is, and that surface is lit by the beam. `om_mine_len` does not cut it. A blast sets off every other thrown mine whose origin is inside `om_mine_radius`. The real C4 throw is unchanged.
- **Capture the flag on a deathmatch map** (`m_strings.c`, `bot_main.cpp`, `p_client.cpp`, `bot_think.cpp`): the host page can start any `dm/` map, and the last start was `dm/nycdm1` in capture the flag. That map has no flag and no base, so the match had nothing to carry. Starting capture the flag, Control or Conquer on a map whose name is not that mode now switches to the same city's map that has the bases (`dm/nycdm1` becomes `dm/nycctf1`), or to `dm/nycctf1`, `dm/irqcon1` or `dm/irqctb1` when the city has none. A bot whose slot team is 0 used to join with no `team_red_blue` key, and a missing key is team 1, so every bot was blue. The slot still wins when it is 1 or 2; otherwise he fills the smaller side. The spawn point is chosen after that assignment, so the first life starts at the team base instead of a deathmatch spot. In a tunnel the bot behind another player stops pushing into him. Head-on, the higher slot backs up. If he is stopped and the side is open he steps around; if it is not, he backs up.
- **Host page** (`m_start.rmf`, `om_start.tbl`, `m_strings.c`, `m_widgets.c`, `bot_main.cpp`, `g_main.cpp`): the start screen keeps map, mode, bot count, whether to fill empty seats, time limit, score limit and respawn delay. Those cvars are archived, and starting the server writes the config before the map, so the next visit opens on the last start even if the match was not quit cleanly. The separate BOTS button is gone; the count and the fill switch are on this page. A slider shows its number at the right of the bar. A listen server has 34 seats, so the bot slider stops at 32: the host, 32 bots, and one seat kept free beside the host so another player can join. The two extra skins are stored after the sound configstrings, and the old 32 stay where they were. Fill off keeps exactly that many bots (`om_botquota`) and leaves the rest open. Fill on packs every empty seat except one (`bot_fillserv`) and ignores the count. Deathmatch respawn was a fixed one second; `om_respawntime` is that delay, and the default of 1 changes nothing until the page sets it. The score limit is the frag limit: these modes do not count rounds.
- **Network movement** (`gm_main.cpp`, `sof_pmove.c`): in every mode except single player, people and bots move 15% slower. The run cap of 300 was above the scaled command, so the cap drops with the scale when a full run would still have cleared it. Single player is unchanged.
- **Bot gun, feet and the shot you can hear** (`g_weapon.cpp`, `g_pmodel.cpp`): a bot measured on dm/irqdm1 had the barrel 80 degrees off the shot (a standing player in the aim pose was within 18). A strafe or a leftover air pose turns the gun; a bot now plays the forward aim instead, on the ground and in the air. The aim pose holds the gun about 20 degrees above a level view, along model -Y. While he has a target, the mesh is pitched around X until the hand-to-flash line lies on the shot. On dm/irqdm1 that measured 1.00, and the yaw stayed on the facing. With nobody to shoot he stays upright, so the walk is not a constant hunch. Standing still was `std_a_fwd_p_cb`, and on dm/irqdm1 that held the pistol straight up. Freezing that aim on its first frame left two bots hung in place while they shot each other, so the record plays. A bot has no view model, so the bullet and the muzzle flash used to start at the eyes and a parallel shot missed a body at arm's length. The pistol does not set the muzzle flag, so that move never ran and a parked bot on dm/irqdm1 still fired from his eyes, through the other body, into the floor. A bot's shot now starts at the gun's flash bolt and goes to the point the eyes hit. The aim point was ten units under the hips, so at about 100 units the line clipped the box and missed the mesh. It now sits on the chest, and a box hit within 128 units counts when the posed mesh has a gap. A weapon within 512 units outranked a visible enemy, so he ran that pickup and shot across the route; he now fights first and takes the item once the fight is over. Stopping all movement inside 200 units overrode the weapon's own range, so on dm/irqdm1 two pistol bots halted around 220 and the run and stand poses swapped every time the gap crossed that line. A pistol now keeps closing until its own far range, about 120, and only stands inside that. On dm/irqdm1 the chase ran straight (the velocity stayed on the target) from about 1100 down to 300. At a corner the facing swung about 25 degrees while the old run kept full speed and the gap grew. He now stops and turns instead of sliding past. On dm/irqdm1 that still left them at about 220: the eyes saw the other bot and the body was against a rail, so they stood and fired into it. A blocked step now takes the waypoint route toward him instead. With the pickup through a wall he used to run the straight line, hit it and stop. That pickup is now a waypoint route, and the straight line is only the last clear stretch. A node he cannot quite stand on used to hold him in a circle, because arrival was 30 units and the closest he got was about 40; a pass within 64 counts. A right-angle corner is walked through instead of a full stop. An earlier pitch around the wrong axis swung the barrel sideways and was not kept. The feet follow the quake_ground bolt, lifted on the mesh because a player's origin belongs to movement. Enemies already do this by moving their origin. Another player's shot never sent the third-person muzzle, so a bot firing at you was silent; that muzzle now goes to everyone except the shooter, who already hears the view model. The server weapon starts a shot from the attack button, and a bot was only setting that button for the flamethrower, so every other gun never fired. He now holds the button on the frame he wants the shot, and the alternate button for the other mode. While he has a target, the same trim that levels the barrel also yaws it back onto the facing, capped at about 35 degrees so a hip pose cannot spin the chest. Stopped with a pistol on dm/irqdm1, the standing aim held the gun straight up at the ceiling. A bot who is shooting now uses the walk-forward aim instead, so the gun stays along the facing.
- **Point-blank shots** (`g_weapon.cpp`): a bullet that hits the body box is still tested against the posed mesh. On a player or a bot a miss of the mesh is still a hit: the walk-aim pose on dm/irqdm1 has a gap on the crosshair, and past 128 units that gap used to let the bullet through with no blood. The projectile flag is left off for that miss, so the shot is the spread hit and it lands, and a blood splat is drawn because the mesh wound never starts. A monster still drops a far gap, so a shot beside a limb stays a miss. Within 128 units of any character, or when the muzzle is already inside the box, the same spread hit is used.
- **A target overhead, and turning while moving** (`bot_think.cpp`, `g_pmodel.cpp`): a target more than 15 units above was forgotten as soon as the eye trace missed, so standing on a bot made him drop the aim and walk away level. He now keeps a target within 128 units horizontally when that target is above him, and he still paths to a last position up to 160 units above. The body lean that puts the barrel on the shot was capped at about 46 degrees, so the gun could not follow a target overhead. The cap is about 77 degrees. A yaw error of 22 degrees used to zero his move and his velocity, so he froze every time the turn lagged. He now only plants when the error is past 70 degrees, and a smaller error keeps him walking, slower, with the leftover run pulled onto his facing.
- **Standing still and the body on the floor** (`g_pmodel.cpp`, `g3_body.cpp`, `p_client.cpp`, `p_view.cpp`): a standing aim is not a loop, and the same name was not started again, so after one pass everyone held the last frame. It now restarts when that pass ends. A death played `lb_sautofire_end_n_n`, one short frame classed as a death, and the in-air note paused it, so the corpse froze in the air. A player or his corpse no longer pauses on that note. The death is a knockdown (`std_shead_2frnt_n_n`, else `std_sviolent_n_n_n`) when the model has it. The dead player is seated every frame, because the body think returns before the floor seat while the edict still has a client. The standing mesh lift stayed on the instance, so the knockdown hung above the floor; the lift is now cleared and set so the lowest heel meets the floor, on the player and on the body queue. The body queue used to drop the corpse when the record was already finished, before that seat; it now stays until the existing delay and is seated while the fall plays.
