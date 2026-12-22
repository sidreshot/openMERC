# Intentional deviations from the original

OpenMerc reproduces the original's observable behaviour unless there is a security, privacy or platform
reason not to. Every deliberate difference is listed here with its reason and how to restore the original
behaviour where that makes sense.

| Area | Original (spec) | OpenMerc | Reason | Switch |
|---|---|---|---|---|
| Campaign deaths (desktop Linux) | Authored death animation and final pose | Eligible human enemies switch to jointed physics with collisions and arm damping. The body settles before the blood pool is placed. Saves retain the pose and motion. Scripted deaths keep the original path. | Respond to hits and terrain without excessive arm swing | `om_ragdoll_campaign 0` restores authored deaths; `om_ragdoll_arms 0` disables extra damping for new falls. Both default to 1 on desktop Linux. |
| Zombie Survive pursuit | Bot waypoint hold (SPEC-741) | A grounded common infected sprinting through an ordinary intermediate waypoint may follow the next hull-checked link before the hold ends. | Avoid steering back to a point already underfoot during the chase. | `om_survival_common_overrun 1` on server (default 0) |
| Zombie Survive music | Map music (SPEC-040 §5) | Crossfade a local stereo loop over a loaded map score during preparation only. Wave HUD configstring 3551 selects one of four tracks in order. Build the optional audio outside the repo with `tools/survival_music.py`; missing tracks leave map playback alone. | Distinguish shopping from combat without resetting the map track. | `om_survival_break_music 1` on client (default 0), `om_survival_wave_hud 1` on server |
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
| `r_mipbias` | trilinear picks a soft mip as soon as a surface shrinks, so a crate's mark is gone a short way down the tracks | `r_mipbias` (archived, default -2, clamped to [-2, 2]) is `GL_TEXTURE_LOD_BIAS` on every 2D bind, world and model skins. Negative keeps the sharper mip. 0 is the old look | the ammo crate on sudctf1 kept its lid mark at the middle step only with -2 (`sof00` close, `sof01` middle) | `r_mipbias 0` |
| Rocket and explosion smoke | `rockettrail_p` lays a smoke line 8 units tall and an explosion's `smkwht` grows from 35 to 80 as a white card | with `r_om_fxsmoke` on, the line drops a soft ball of that same 8, growing to about 24, one diameter apart; explosion smoke stays on the 35-to-80 curve, rises about its own radius and is tinted down to soot. `r_om_fxsmoke 0` is the original cards | the 48-to-96 balls were several times the effect | `r_om_fxsmoke 0` |
| Flare glow on item and player spawn | `environ/irespawn` and `environ/prespawn` have no light of their own; a flare sprite was given a light of radius 160 that stayed full until it popped, so the whole nearby floor and wall jumped | `r_om_fxglow` (archived, default 1) lights a pool of 48 that shrinks away over the sprite's life. A radius written in the effect file is unchanged. 0 is the 160 flood | the corner in the item-spawn shots was white across the floor and the back wall | `r_om_fxglow 0` |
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
- **Flamethrower stream above 60 fps** (`fx_particle.c`): particles still age by a full 1/60 s each frame, then the clock is clamped, so at 165 fps a flame card fades and flies about 2.75 times too fast and the jet dies at the muzzle. `r_om_flameclock 1` (the default) steps only the flamethrower stream (`fthrow`, `flamegun`, `flamebuild`, `flamerelease`, `flamehit`) by the slice of the frame the clock keeps. On dm/raven at 165 fps the old step was 0.0167 s and the jet sat on the barrel; the slice was 0.006 s and the same jet reached the door. Other effects are unchanged.
- **Standing still and the body on the floor** (`g_pmodel.cpp`, `g3_body.cpp`, `p_client.cpp`, `p_view.cpp`): a standing aim is not a loop, and the same name was not started again, so after one pass everyone held the last frame. It now restarts when that pass ends. A death played `lb_sautofire_end_n_n`, one short frame classed as a death, and the in-air note paused it, so the corpse froze in the air. A player or his corpse no longer pauses on that note. The death is a knockdown (`std_shead_2frnt_n_n`, else `std_sviolent_n_n_n`) when the model has it. The dead player is seated every frame, because the body think returns before the floor seat while the edict still has a client. The standing mesh lift stayed on the instance, so the knockdown hung above the floor; the lift is now cleared and set so the lowest heel meets the floor, on the player and on the body queue. The body queue used to drop the corpse when the record was already finished, before that seat; it now stays until the existing delay and is seated while the fall plays.

## Visible-chain effect quota (opt-in; SPEC-412 §§9–10)

`r_om_fx_visiblequota` defaults to **0** (archived): legacy chain accounting and culling remain available. At **1**, a chain rejected by the same draw-time frustum test does not consume `gl_effectfill`; `r_nocull` still disables this rejection. The normal100 limit, raw weights, sort keys, counts and singleton LOD/drop policy are unchanged. This deliberately differs from SPEC-412's sum over every submitted chain.

The same opt-in also uses a local **cull-only** envelope for the enhanced single `gb_fire02` body (material tag9/engine2=0): the union of the two existing shader15 proxy quads, including their existing offsets and motion. The old point box can be10units below the quad origin and falsely reject visible geometry. No drawn vertex, size, brightness, lifetime or shader is changed. Original chain boxes remain untouched for sorting, quota normalization and lighting; unrelated chains and the general SPEC-AMEND-005 I5.2 hand-off are not rewritten. Mode0 restores the previous behavior.

`gl_showeffectfill >= 2` logs direct per-chain raw/normalized accounting, bounded linked-node count, actual FOV/cull decisions and legacy/draw boxes before weight overwrite. This is diagnostic output, not a change to the effect clock or gameplay.

## Barrel-local fire-light preview (2026-12-14; opt-in, not acceptance)

`r_om_barrellight 1` with `r_om_firevol 1` on Custom/Medium/High replaces attached
`environ/firesmall1` light primitives and the enhanced path's zero-radius standing glow
with one entity-keyed warm light: radius112, RGB(235,125,35) times
`0.86 + 0.08*sin(7*t) + 0.06*sin(11*t)`, origin16 units above the effect attachment.
It refreshes a250ms lifetime with radius decay448units/s; disable clears its existing
key without allocating a zero light. Source disappearance leaves at most250ms of decay.
Unlike one-shot SPEC-AMEND-005 I5.2 lights, this persistent refresh releases only its own
submission hold (otherwise refreshing every frame postpones it forever). No global
key-zero suppression, baked-lamp replacement, particle-clock, damage or audio change.
Default0 and Low/Minimal retain the prior path; GLES uses the same cheap single dlight.


## Native gbfire rollback preview (2026-12-14; default off)

`r_om_gbfire_native 1` narrowly bypasses the old `r_om_firevol 1` gbfire-only
held flame/smoke overrides. On kos2 at `omsetpos -892 -2468 -299 239 11`,
entity183's gb_fire02 was forced to18x24/alpha>=180, its deadline extended,
its successors hidden, and its draw replaced by two oversized shader15 ovals.
Smoke was fixed at28x28 and lifted40 units. This preview restores the authored
cards' motion, shrink/fade, finite deadlines and simultaneous submissions, without
those proxy tags/offsets or the single-keeper selection. This is intentionally a
smaller, intermittent source, not a new flame design or a global strength change.
The existing firevol0 B3 standing-fire tongues, their original dimensions/color/alpha and glow radius
are also restored for gbfire only; leaving the proxy's suppression active made
the first preview almost invisible. No new flame recipe or strength tuning.
Default0 retains the previous proxy; firevol0 is unchanged. The native path also
works on Low/GLES. Accepted firesmall/firelarge drawing, barrel light, smoke of
other effects, global clocks, depth, bloom, emission schedule, damage/audio remain
unchanged. See tests/I1d/gbfire_native.cfg and gbfire_native_check.py. No installation
or owner acceptance of this rollback is implied.

## Zombie Survive: match progression (opt-in prototype)

Set `om_survival_progression 1` **before** starting a Survival map with
`om_survival_shop`, `om_survival_wave_hud` and `om_survival_sentry` enabled.
Default 0. Use a matching engine, game and player module on both ends. No
profile progression or save changes. The ordinary CTF rules are not involved.

`cmd omfighter` anywhere in a break, or F inside the shop, opens a free
personal choice. Arrows/wheel select, Enter confirms, Escape defers. The first
clear unlocks a profession; clears 3/5/7 unlock skills. No purchase, reroll
on close or automatic choice. An open panel resets the 10 s ready countdown,
not the hard deadline. A temporary same-server reconnect ticket restores the
choice, pending offers, wallet and unspent role supplies within the match;
it is not a persistent identity or a general inventory save.

With `om_survival_backlog 1` before map load (default 0), confirming a
deferred choice immediately opens the next unlocked skill in the same
break. Each card still requires a separate confirmation; Escape defers
the rest without rerolling. This never extends the wave deadline or
awards supplies for past waves. See `game/src/bots/test/common_backlog.cfg`.

With `om_survival_fort 1` before map load (default 0, requires progression),
Protection also sells wire ($150) and sandbags ($100 per tier). Select a kit
and press B or use `cmd ombuild wire` / `cmd ombuild bags` between waves.
Primary places, alternate rotates by 45 degrees, repeating the kit command
cancels. Only placement consumes a kit (16 carried per type, 32 deployed
sections per team). Aim at an existing wall to add up to three 100 HP tiers.
Stalled infected can strike cover in front of them. Wire is passable and
applies one 0.6 movement multiplier and at most 4 damage per second per
infected across overlapping sections. Each section wears out after 12 cuts.
The GL3/GLES3 preview and collision use the same server placement. See
`game/src/bots/test/common_fort*.cfg` and their log checks.

`om_survival_fort_items 1` before map load (default 0, requires fort)
adds wire and sandbags after the six regular equipment slots for this match.
Buying selects the kit. Use `itemprev` / `itemnext` to cycle, `itemuse` to
preview or cancel, alternate fire to turn and primary fire to build. Changing
items cancels a barrier preview without spending the kit. The shop shortcut
and named build commands draw from the same balance.

`cmd omtool` toggles the engineer's wrench (hold primary to repair a sentry
10 HP per 0.5 s) or medic's injector (primary on ally / alternate on self,
96 units, 0.4 s contact, up to 20 HP over 4 s, costs 50/100, regenerates
5/s). These are holstered actions without dedicated hand models. Engineer
sentries cost $300 instead of $400, carry six, deploy one. On disconnect
deployed guns stay with the team. Sapper receives +10 grenades and +25 LM
at selection and once per subsequent living clear. `cmd omtool` shows pocket
and overflow. The prototype caps active team mines at 32, not carried stock.

Optional `om_survival_tool_hud 1` before the map (default 0, requires
progression): replace tool centre prints with a two-dose gauge, ally or
sentry condition and server-timed contact progress. While holding a
tool, bit 15 of the clip capacity (`stats[4]`) tags a
readout: low 7 bits charge or durability, bits 7..14 encode ally HP (1..120),
no target (0), full/healing (121/122), ally/self injection (123..126/127..130)
or wrench idle/stroke (131/132..136). No extra player-state fields. The server
also acknowledges a confirmed or deferred fighter panel by serial so console
commands cannot leave it on screen. See `game/src/bots/test/common_toolhud.py`.

Skills: 20% shorter personal reload (new Ghoul speed 13 scales **both**
duration and notes, unlike stock SPEC-012 indices; magazine feed on insert
or EOS), +20% direct bounty, -20% personal kick, +20 max HP instead of
stamina, +25% reserve capacity without a refill. These are openMERC tuning
values, not retail behavior. See `game/src/bots/test/common_progression.cfg`,
`common_engineer.cfg`, `common_medic.cfg`, `common_fighter_ui.cfg` and
`player/test/unit/pm_reload.cpp`.

### Shuffled Survival events

Set `om_survival_shuffle 1` with progression before loading the map. The
server draws one enabled event for each even wave, before the free choice.
Enable `om_survival_cargo`, `om_survival_bloodnight`, `om_survival_intercept`
and `om_survival_fog` for the full set. Wave 1 and other odd waves are
ordinary. Blood Night cannot open on wave 2. An independent random stream
draws without replacement; the last event cannot open the next cycle.
If cargo or a route cannot be reserved, try the other unplayed events before
restarting the cycle. Leave a slot ordinary rather than repeat the only
available event. Do not reroll at combat start if a reservation is lost.
The default (`0`) keeps the individual trial slots below.

Run `game/src/bots/test/common_shuffle.cfg` with Preview, then check the
log with `common_shuffle.py LOG` (two full cycles), `weather` with cargo
and intercept disabled, or `fixed` with shuffle disabled. The standalone
`common_shuffle.cpp` also checks seeded cycles without a running server.
For the early radio attack use `common_shuffle_open.cfg` and
`common_intercept.py LOG opening`. On wave 2 the opening batch can use
all six slots instead of the previous wave's three so the reserved group
stays together. Other waves keep their usual pacing when the group fits.

### Lost cargo trial

`om_survival_cargo 1` before the map, with progression enabled (default
off), adds one event on wave 2 of `dm/nycctf1` without shuffling.
The server checks the walk behind the red
flag and the box footprint before the forecast and again at wave start.
Configstring 3552 carries the phase and position for late joiners. The HUD
shows horizontal distance, not a navigation route. There is a pickup sound
rather than radio speech.

`om_survival_cargo_case 1` (server, before map load, default 0) shows an
unmarked wooden shipping case. Import [Wooden Crate 01](https://polyhaven.com/a/wooden_crate_01)
by James Ray Cock ([CC0](https://polyhaven.com/license)) from the extracted
1K glTF with `/usr/bin/python3 tools/cargo_case.py SOURCE STAGING/base`.
Ship both `models/cargo` files to clients. The amber Ghoul box remains the
fallback without the asset and defines the same Use bounds in both looks.
This does not replace the shop or any actual ammo pickups.

With the wooden case enabled, `om_survival_cargo_lid 1` (server, before
map load, default 0) releases the latch, swings the lid back and fades out
the empty case. The claim and reward still happen together. The same
non-solid entity stays visible for 1.8 seconds at most, until wave end.
Its `0x20000000` marker without Ghoul now carries ticks 1–18 in `frame`;
the client interpolates them without using the previous Ghoul handle.
Use `common_cargo.py <log> --lid` with both case switches enabled and
rendering on through the hold and removal.

Aim at the box within 96 units and hold Use for 20 server ticks. Losing
line of sight, looking away, taking damage, releasing Use or leaving range
cancels the attempt. During the hold,
state 137 of the tagged readout above carries elapsed ticks. Only the first
completion counts. Each living human gets a missing firearm from the shop
if any remain (one dedicated slot per type in Survival), without switching,
and full magazines and personal reserves. No equipment, armour or sentry
refills. Unclaimed boxes expire without penalty. Test with the matching
engine, game and player modules: `game/src/bots/test/common_cargo.cfg` and
`common_cargo.py <log>`; `pm_unit` also exercises a pending reload.

### Blood Night trial

`om_survival_bloodnight 1` before the map with progression enabled (default
off) reserves wave 4 for a two-part assault without shuffling.
At the previous break, a radio click and a HUD forecast precede skill choice.
The server releases the first third, waits 50 ticks after the last successful
vanguard spawn and releases the rest. Groups of up to four, four short gaps
in 15 ticks instead of 20; blocked spawns keep the usual 0.5 s retry. The
24 enemies in Preview therefore arrive from two releases of 8 and 16. No
change to damage, movement, HP, rewards or the hidden spawn checks. Empty
streets with pending spawns do not end the wave.

The second cry and subtitle follow first losses or an infected within 512
units of the flag, no earlier than two seconds before release and no later
than ten seconds after it. This is a proximity cue, not a predicted arrival
time. Configstring 3553 carries phase and start tick, not sound triggers.
The client draws a static red horizon after a 1.5 s fade-in. The server
clears the event on defeat or wave completion. Only on victory, the sky
returns to normal over one second. No new assets or archived
renderer settings. Use `game/src/bots/test/common_night.py` with logs from
`common_night.cfg` (force a gap with zero living enemies) and optionally
`common_night_approach.cfg` (let the fourth wave close on the player).

### Automatic hidden wave spawns (opt-in)

`om_survival_auto_spawn 1` on the Survival server ranks standing positions
from team starts and WRS nodes by distance to the **nearest** living human
survivor. The default `0` keeps the previous rotation. For ordinary wave
bots, require a nearby walkable exit, clearance from the flag and other
bodies, at least 220 units from each survivor, opaque world cover and
probes outside every survivor's PVS. No safe site means pending quota, not
a visible fallback. The search checks a local exit, not the whole route.

The radio's first pack keeps its surveyed entrance rather than competing
with the ordinary spawns. Its pads can share a visibility cluster with the
flag behind walls; require dense world-occlusion checks at forecast and
release instead. The near-player test and legacy monster path do not use
distance ranking. Automatic checks still apply with `om_survival_hidden_spawn`
off. Use `game/src/bots/test/common_autospawn.py` with `om_botdebug 4`.

### Radio intercept trial

`om_survival_intercept 1` before loading the map with progression enabled
(default off) reserves wave 6 without shuffling. Only the surveyed red
flag on `dm/nycctf1` with the Preview horde, hidden team spawns and wave HUD
qualifies. The radio announces the **first pack**, not the whole wave. Up to
eight from the west stairs or six from the upper east gallery replace that many
ordinary spawns, capped by the wave size. The east yard is not the gallery:
bots from the yard turn away from the flag. No extra enemies or changes to combat.

`om_survival_intercept_route 1` (before map load, default off) gives only
the reserved group the surveyed opening leg as a private navigation path.
Otherwise a delayed start can let the first awake bot share a route through
the lower yard instead of the announced stairs. The normal wake delay,
collision, perception, pursuit and stalled-path recovery still apply. Run
`common_intercept_rack.cfg` and `common_intercept.py LOG rack` to check
the first damage and track the original pack, not unrelated arrivals.

The server checks hidden pads, player clearance, floor and headroom before
skill selection and again at release. If the planned lane is unavailable,
it announces the other lane before spawning, or drops the marker and uses
normal spawns if neither is safe. Configstring 3554 carries phase and side,
not enemy positions. The floor chevrons end at release. The HUD points to
the entrance until the first infected loss or an unobstructed approach
within 160 units of a survivor. No sound replay on late join. Generate
optional English calls with `/usr/bin/python3 tools/survival_radio.py STAGING/base`
(FFmpeg with libflite); absent clips fall back to the talk cue.

Run `game/src/bots/test/common_intercept.cfg` with Preview and pass the log
to `common_intercept.py`. For the `change` check, occupy a west pad before
the t50 move with `om_after t48 "cmd omsetpos -464 2008 24 60 0"`.
For `off`, set the event to 0. The `full` check expects cargo, Blood Night
and a normal 96-member sixth wave, including the queued reinforcements.

### Fog trial

With progression, `om_survival_fog 1` before map load (default off) selects
wave 8, or wave 2 when cargo is disabled, without shuffling.
Configstring 3553 carries `mist start release` in server ticks:
zeroes during the forecast, a three-second buildup in combat, two seconds
of visual recovery after the clear. Defeat cancels it immediately. The
optional `radio/call_fog.wav` uses the radio generator and talk fallback.
GL3/GLES use radial world depth; no archived fog or quality settings change.

The server reduces sight from 1600 to 512 units. Automatic guns use the
smaller of this and their own range. Common infected remember gunfire for
two seconds after the last shot. If a stair detour takes a pursuer beyond
sight, it can follow its existing route to the last known goal for up to
ten seconds without tracking the survivor's new position. No change to
damage, spawn count or pace. In progression the first HUD update for later waves
now uses the same budget as spawning (96 rather than 64 for a start of 3).

Run `game/src/bots/test/common_fog.cfg` with Preview and check its log with
`common_fog.py LOG`; use `off` with fog disabled. Run `common_fog_cycle.cfg`
with `cycle` for all four events over eight scripted waves. For a vulnerable
defender without a turret, use `common_fog_assault.cfg` and `assault` to
check renewed contact, positive damage and cancellation on defeat.

## Zombie Survive: deployable sentry (opt-in)

Set `om_survival_sentry 1` before map start. With `om_survival_shop 1`, buy `sentry`
as gear. `itemuse` previews/cancels, alternate fire rotates 45 degrees and fire
confirms a supported site. Use nearby to transfer up to 50 reserve 9 mm rounds
into the initially empty 200-round box. The server targets visible infected in
the forward arc, following the held Ingram fire-note rhythm. The display, laser
and original synthesized cues require matching clients and data. Default `0`
keeps instant deployment. See `game/src/bots/test/common_sentry.cfg` and `.py`.

`om_sentry_patrol 1` (server, before map load, default 0) changes a loaded
equipment sentry from instant aim to a sweeping head. It checks the forward
sector out to 768 units and follows one visible target. A fresh contact needs
at least 0.6 s. Each shot must actually trace from the pivot along the current
laser to that infected. Bursts are limited to four 20-damage shots at 100 ms
spacing, with at least 500 ms from the last shot to the next burst. A hit can
emit the ordinary flesh spray and blood splat through the shared FX limiters.
The matching client uses skin bit 4096 and the roll field for mount yaw;
the mk2 cues include a motor and a separate acquisition sound before firing.
`common_sentry_patrol.py` checks the sweep, acquisition, damage and ammo.

Two independent patrol options (server, before map load, both default 0):
`om_sentry_fast 1` raises sweep and tracking rates by 50%, shortens dwell
and needs 0.4 s of continuous contact. Range, damage and burst cadence stay
unchanged. `om_sentry_blast 1` marks firing snapshots with skin bit 8192 for
a directional flash and short light, timed from the first displayed frame
of each shot so late snapshots still show the flash. The original `sentry/heavy.wav` shot
uses a free channel so its reflection can finish during the next shot.
Run the patrol test with `--fast --blast --audio` for both options.

Two additional patrol switches (server, before map load, default 0):
`om_sentry_auto 1` replaces the four-shot pause with sustained Ingram fire
while the barrel trace hits the visible target. It widens peripheral pickup
within the existing sector and brakes on approach. A new contact within
0.8 s of firing needs 0.3 s to acquire (0.2 s with fast); cold starts are
unchanged. Empty guns still require manual 9 mm loading.
`om_sentry_brass 1` marks firing snapshots with skin bit 16384, including
the last round. Each received shot ejects a client-side case from the right
port. A separate 48-slot ring steps at 120 Hz against world brushes, plays
a metal tick on hard landing, shrinks after 1.8 s and retires at 2.2 s.
Check `common_sentry_auto.cfg` with `common_sentry_auto.py LOG --brass --empty`.

## Zombie Survive: common routes and private horde (2026-12-20, opt-in)

`om_survival_common_nav 1` enables supported hull sweeps, a bounded floor-aware
path search and direct pursuit only for walkable shortcuts. The idle objective
is the base; an acquired survivor overrides it, including behind corners.
This removes the previous forced orbit at melee range. WRS remains the fallback.

`om_survival_horde 1` before starting a Survival server reserves the game-side
client records above `maxclients` through 64 for wave bots only. The network
limit, public player slots, configstrings and body queue size are unchanged.
Spawn batches validate free floor space; excess enemies wait for vacancies.
In this mode PMove keeps first contact between infected. A pack can reuse
walkable portions of a complete route to the same destination. Both cvars
default to zero. `om_botdebug 4` logs CI_LIVE separately from the HUD backlog.
See game/src/bots/test/common_{route,horde}.{cfg,py}. The horde test counts
active movers and distinct swings, not successful damage or frame rate.

`om_survival_common_pack 1` (default 0, requires both options above) lets
blocked infected search for a short, supported flank around a solid front
rank. The survivor remains the target. A blocked eye-to-victim trace vetoes
a swing, even if the world-only visibility check succeeds. On a checked
ascent the pursuer leaves one tick of space behind a moving leader rather
than strafing off the landing. The local route
expires when the target moves or the approach times out. `om_botdebug 4`
reports local searches as CI_PACK; CI_HIT reports the actual health delta.
For the stationary courtyard check, launch common_horde.cfg with the pack
option enabled and run common_horde.py --min-attackers 4 --min-yard-front 4.
For pursuit across floors, use common_floors.cfg and common_floors.py:
only the survivor is repositioned, never the infected.

`om_survival_common_rim 1` (server, default 0, requires pack) lets a
stopped pursuer behind the front rank use a partial first grid step at
a world wall on the survivor's floor. Keep at least half an axial step,
the normal hull and floor checks, search limit and strike tests. Compare
`common_ladder_chase.py --rim` on sudctf1; `--corner` separately checks
the full wave's climb and six distinct attackers.

`om_survival_common_jamb 1` (default 0, requires pack and series) allows
a grounded, non-crawling attacker pinned at a doorway to strike when its
shoulders cannot pass but a hand can. Only within 64 units, at most 18
units of height difference and below 10 horizontal units/s, require sight,
the normal client-solid swipe line and a clear sweep of an 8-unit box to
the target. Skip both route followers while the opening holds; reconsider
it every tick, including impact. Damage and cooldown are unchanged. Test
with `common_preview.py --vocals --doorway` and wall_shoulder + fan:
without room for a sidestep the front fighter can still screen the others.

`om_survival_common_jamb_drive 1` (server, default 0, requires jamb)
also recognizes a runner sliding against a vertical world face within
four units of its hull. A lateral velocity alone no longer sends it back
around a doorway. Keep the same height, range, visibility and hand sweep
checks, including at impact. For the paired doorway regression run
`common_jamb_drive.py` with wall_shoulder, fan and jamb, then repeat
with `--move` to check reacquisition after the survivor breaks away.

`om_survival_common_pass 1` (server, default 0, requires pack): on the
last approach (120–360 units), a healthy chaser behind a limping infected
after the same survivor matches its pace when the pack has no checked lane.
Skip blind lateral avoidance for that tick. A valid pack approach still
wins, and the normal attack checks apply to both runners. Exercise the
two-shot doorway with `common_pass.py`; the runner may now reach the jamb
instead of the walker. Keep `common_repeat_wound.py` as a pinned-leg control.

`om_survival_common_pass_exit 1` (server, default 0, requires pass):
if the last nearby pack step would lead away from the survivor through
a limping peer chasing that survivor, check for a walkable lane alongside
the peer ending within strike range. If clear, coast for one command and
finish that lane without cutting the last corner. Keep collision, strike
checks and the route retry timer. Run `common_pass.py --door` on the
double-shot approach, then repeat with `--single` and `--delayed`.

`om_survival_common_inside 1` (server, default 0; needs pack and contact):
when a peer pursuing the same survivor has passed a limping infected on
level ground, check the inside lane before using the slot-based strafe.
If the hull can reach strike range on that side, steer the existing limp
command along it instead of accelerating into the peer's back. Keep the
view on the survivor and leave impact checks to the normal attack code.
Regression: `common_pass.py --door --lag` with pass and pass_exit enabled.

`om_survival_common_limp_follow 1` (server, default 0, requires pack):
outside the last 120 horizontal units, keep the existing limp command
instead of flanking a same-floor infected already pulling away along
the chase heading toward the same survivor. No change to the injury
timer, a stopped blocker, or strike range. Check the reversal during
windup with `common_pass.py --door --lag --evade`.

`om_survival_common_short_flank 1` (server, default 0, requires pack):
on a level approach screened by a stationary attacker, try one direct
lane to the same side as the grid's first open flank. Keep the original
route if the hull, floor or swipe check fails. The chase still uses normal
movement, windup and impact checks; a shorter route can advance contact.
Regression: `common_pass.py --door --lag --evade --short`.

`om_survival_common_rider 1` (server, default 0, requires pack): while
pressed against a fellow pursuer above the victim, check for a client
supporting the runner before using the blind sideways sprint. On shoulders
keep direct pursuit; an empty raised probe is not a checked landing.
No forced displacement or change to planned dismounts or melee.
Regression: `common_crowd_turn.py` and `common_rally.py` on the
50-common t55 yard move with `om_botdebug 7`.

`om_survival_common_row_exit 1` (server, default 0): in crowd dismount
mode, a stationary second-row rider with no client pressing from behind
can try four sideways landings from its own position after the usual
exits fail. Stagger attempts once per second per rider. Keep sill logic,
floor and return-path checks, PMove and melee unchanged. Set 0 for the
previous search. Regression: `common_crowd_turn.py --dismount` on the
same yard move, plus `common_rally.py --arrival-radius 256 --min-surround 5`.

`om_survival_common_outer_exit 1` (server, default 0): when the standard
crowd exits fail beyond 104 units, a stationary rider on a stopped client
can check up to four sideways landings once per second. Sweep parallel to
the touching hull faces; keep the existing floor, hazard and return checks.
No new path search, push or change to the sill or melee. Test separately
from stair routing: `common_crowd_turn.py --outer --dismount --quiet --release`
and `common_rally.py --arrival-radius 256 --min-surround 5`. Keep opt-in:
the last approach can take longer even when the stack clears earlier.

`om_survival_common_near_file 1` (experimental, server, default 0): when
another chaser blocks a running follower and the best partial path uses
all 12 steps but ends beyond 180 units, consider the closest already
swept cell within six steps. Require a stationary, grounded target, an
open approach, a gain above 64 units and less than one diagonal cell of
lost progress. No extra search in the decision; arriving sooner may add
later retries. Full attack routes are unchanged. On the t55 outer_exit
fixture use `common_rally.py --arrival-radius 256 --max-travel 9.6
--min-surround 5` and `common_crowd_turn.py --near-file --outer --quiet
--dismount --release`. Alone, this can still cause a backstep.

`om_survival_common_release_slot 1` (experimental, server, default 0):
only on the final step of a shortened `near_file` approach, yield if a
stationary chaser of the same survivor blocks the step and the runner is
already as close to the survivor as that endpoint. Recheck each tick
within 32 units on level ground while the survivor is stationary; do not
extend the path lifetime or force velocity. Sprinting straight across the
lane instead can block another runner's landing. On the t55 profile add
`--slot` to the crowd test above. Keep both options out of the menu:
different arrival orders can still cause backtracking and stacked riders.

`om_survival_common_clear_head 1` (experimental, server, default 0):
on a shortened `near_file` approach, a grounded chaser shortens its stride
when a falling packmate pursuing the same target blocks the forward hull.
If the upper ray hits that sort of peer while the lower ray is clear, check
the world again before requesting a crouch. Keep crouch waypoints, player
collision, route and attack timing intact. `om_botdebug 7` logs `CI_HEADROOM`;
test `common_crowd_turn.py --crossing` with the first yard sample at t56.4.
Not a general fix for stacked riders; leave out of the menu profile.

`om_survival_common_pair_exit 1` (experimental server setting, default 0,
requires `row_exit`): when a stopped rider is directly behind another
infected chasing the same target, try two more diagonal landings after
the normal exits fail. Reuse the hull, floor and return-path checks;
PMove still controls the descent. `om_botdebug 7` logs `CI_PAIR_EXIT`.
Keep disabled: `common_crowd_turn.py --crossing --paired-drop` passes
on the t55.1 yard move, but `--yard-rechase` loses followers after t80.5.

`om_survival_common_curb_turn 1` (experimental server setting, default 0):
on a pack approach, a grounded chaser up to one step above an intermediate
point may use the normal horizontal arrival radius. Require a flat next leg
ahead, clear player-solid hull sweep and walkable route. Never skip the final
slot or use a client as ground. `om_botdebug 7` logs `CI_CURB`.
With `pair_exit` on nycctf1, `common_crowd_turn.py --curb-step` passes;
`--curb-turn` still catches a reversal at the melee line and `--yard-rechase`
counts 28 of 31 required contacts. Leave out of the menu profile.

`om_survival_common_curb_retry 1` (server, default 0, requires `curb_turn`):
if the first local search after a curb turn fails on solid ground, allow one
retry after two server ticks instead of 0.4 s. Only for a chaser with no
main route and a still-valid approach to a nearly stationary target. No
change to speed, collision or melee cadence. `om_botdebug 7` logs
`CI_CURB_RETRY`. On nycctf1 the runner passes without reversing (12 → 0
units) and makes contact at t85.4 instead of t85.8. Keep opt-in: the full
`--yard-rechase` still records 29 contacts against a minimum of 31.

`om_survival_common_row_brake 1` (server, default 0): skip the last
local approach command before retry when a stationary packmate pursuing
the same survivor blocks a flat step and sliding would lead away from the
survivor. `om_botdebug 7` logs `CI_ROW_BRAKE`. In the nycctf1 rear row
at t64.1, #45 holds X=104 instead of slipping to 98; both runs reach 114
at t64.3. No extra path searches. Two other reversals remain at t60–80.

`om_survival_common_rider_gap 1` (server, default 0, requires `rider`):
with confirmed client support, keep the preferred side but do not reverse
blindly against a packmate when the raised clearance probe changes sides.
`om_survival_common_shared_step 1` (server, default 0): near a stationary
survivor, a stopped follower pressed against a closer peer waits while both
aim for the same cell on the follower's penultimate leg. A checked pack
route still takes priority. Set both to 0 for previous steering. Test with
`common_crowd_turn.py --dismount --smooth` and both `common_pass.py`
`--door --lag --evade --short` cases (with and without `--late`).

`om_survival_common_tail_lane 1` (server, default 0): a stopped direct
chaser touching an attacker near a stationary survivor checks the turn
back toward the survivor before stepping sideways. Skip the step if a
second stationary attacker on that target blocks the turn within one
body width. No hold timer; moving prey and planned routes bypass the
check. Set 0 for the old sidestep. Regression: `common_crowd_turn.py
--dismount --quiet --release` with a second move south at t80.5.

`om_survival_common_perch 1` (server, default 0): when the waypoint
fallback has no admissible exit toward an elevated survivor, a grounded
common waits at the reached standard node during the existing 0.25 s
retry hold. Direct pursuit and a successful new route still take priority.
Regression: `common_perch.py` (unreachable) and `common_ascent.py` (stairs).

`om_survival_common_wounded_jamb 1` (server, default 0, requires jamb)
allows a leg-injured infected that is standing on the ground to use the
same doorway check within 48 units. The limb flag alone used to send it
back around the building even with a clear swipe. A ducked attacker is
still excluded. Recheck the hand sweep at impact, and resume pursuit if
the target leaves. No change to limp duration, attack cadence or damage.
Regression: `common_repeat_wound.py` with and without `--move`.

`om_survival_common_tight 1` (default 0, requires common pack) restricts
the local search of a stalled pursuer within 120 units to the 180-unit
area around its prey. A straight grid step cut short by a wall can end at
the swept hull contact if at least half the step is clear. This keeps the
128-cell budget and the normal floor, client collision and swipe checks.
`common_floors.py` also rejects three seconds of stalled close pursuit,
even if the same infected attacked earlier on that floor.

`om_survival_common_wedge 1` (default 0, requires pack and pressure)
extends the one-step shoulder check to a stationary pursuer pinned against
the side of one attacker and the back of another. All three must have the
same prey. The front fighter can make space only on a clear, supported
side. No collision, attack range or damage changes. For the early-move
regression in `common_floors.py` compare wedge off/on with fixedtime
100000 and the first move at t12.5. Enable `om_survival_common_` options
alert_ticks, windup, refine, anticipate, wall_shoulder, riser, split,
pack, partial, reserve, approach, rooms, pressure, progress, tight and
rally. Check CI_POS at both contacts: residual velocity can be nonzero
even when the pursuer is pinned in place.

`om_survival_common_fan 1` (default 0; requires pack and pressure) lets
a wall-side fighter who has moved into the centre split once for a second
blocked pursuer. If the first split stops short of a hull width, allow one
more supported sidestep. A wall can shorten a pinned fighter's step to
half a hull; another client cannot. All movement still uses PMove and
the existing strike line, reach and cooldown. On dm/nycctf1 repeat the
four-bot t20/t38 floor moves with shamble, plant, wedge and split enabled.
Use `common_floors.py --front` to check contact by all four in the last
second on each floor; also repeat with shot detection and the t12.5 move.

`om_survival_common_wrap 1` (default 0; requires pack, pressure and
wall_shoulder) lets the outer attacker move around a stationary survivor
when another attacker is touching its inside shoulder and a stopped
pursuer is pressing from behind. All three must have the same target.
Use the existing supported sidestep, not an orbit, a longer strike or a
change to collision. On dm/nycctf1 check `common_horde.py --min-base 50
--min-upper 13 --min-recent 4 --hold 10 --both-flanks` with the yard-test
profile below and no survivor move. Repeat with the survivor leaving:
more attackers can change the order of the column at the lower doorway.

`om_survival_common_lane 1` (server, default 0) lets the front rank
make room for a stalled pursuer attacking the same stationary survivor.
With pack pressure, wall shoulder, fan and contact enabled, the outer
fighter can round a corner when the remaining gap is narrower than the
pursuer's hull. A second fighter can yield when the pursuer sees the
survivor but is pinned on the inside by both fighters outside swipe
reach. These steps wait for the current swing, use the existing support
checks and run through PMove. No extra reach, damage or faster cooldown.
`common_lane.py` checks the third upstairs wave for sustained hits from
three directions, not just arrivals or attack animations.

`om_survival_common_make_room 1` (server, default 0; requires navigation,
pack pressure and contact) lets a stationary front attacker round a
survivor when a wall limits the usual sidestep but both legs of the turn
fit. A screened runner may already see the survivor yet be out of reach.
After a split, allow one supported step across the next face for a runner
blocked in the same file. No extra strike reach or collision exceptions.
On sudctf1 use `common_ladder_chase.py --room` with g3_debug 1 for
repeated contacts after yielding; `--corner` still requires six attackers.

`om_survival_common_encircle 1` (server, default 0, requires make_room)
lets two grounded attackers in a wall-side file make space for a third
outside melee range. When the leader moves out, the next attacker can
round the survivor into the free part of that face and finish closing
the gap once. Both steps use hull and support checks. PMove still owns
collision and the last runner still uses normal pursuit. Use
`common_ladder_chase.py --encircle` for repeated contacts by all three
within four seconds; `--side` measures ladder exits independently.

`om_survival_common_ladder_clearance 1` (server, default 0; requires
ladder contact on a planned link) lets a grounded side waiter shift
outward when its own hull blocks a stationary peer from the ladder face.
Both must be on the same ladder route. Require a clear supported step
within the foot approach, using normal sidemove. Run `common_ladder_chase.py
--foot` on the real-time sudctf1 corner chase as well as the accelerated
`--side` fixture: the approach order can differ even at the same FPS cap.

`om_survival_common_notch 1` (server, default 0; requires pack, series
and contact) lets an attacker at the survivor's shoulder make one short
backstep to admit a runner pinned between two attackers. Require a clear
hull sweep, walkable ground and a strike line still in reach at the end.
The step shares CommonRake's per-contact allowance and uses normal PMove.
On the sudctf1 High mantle entry fixture use `common_mantle.py --notch`
to verify the runner advances, both neighbours keep striking, and all
seven attackers remain active. This does not test the separate `--entry`
requirement for a particular runner on the other side of the deck.

`om_survival_common_elbow 1` (server, default 0) lets a grounded common
infected slip around a stationary packmate just outside claw reach when
both full flanks are closed. Requires nav, pack, series and contact. A
short supported side probe must open a hull-wide path to the same prey.
Only the PMove command changes, not the hit test or cooldown. Use
`common_elbow.py --corner` to distinguish this recovery from a different
arrival order that never produced the jam.

`om_survival_common_slip 1` (server, default 0) allows the single
`om_survival_common_rake` follow-through in a pack at a wall. Another
fighter must be in reach and a third must be closing on the same prey
without a route. The attacker steps toward the wall after a swipe, not
away into the open corner. Only world geometry may shorten the hull
sweep; check floor support at the stop. No extra damage or reach. In
`common_floors.cfg` with the defense options, enable riser, walk_ramp,
wedge, rake and slip, leave split off. Check `common_floors.py --front
--clean-ascent` and the gunshot return with `common_elbow.py --slip`.

`+exec menus/om_survival_assault.cfg` starts the opt-in playable combination
in a fresh profile: pursuit, the doorway/landing options and shove (including
grip and focus), then defense and its normal preview map. Bind a free key to
`cmd omshove` locally if desired. This preset does not bind keys, change
the main menu, force a target or override the defense wave economy. For the
four-runner test, redirect `game/src/bots/test/common_assault.py --scene`
to a private test.cfg, repeat with `--shot`, then pass the logs to the same
script. The fixture changes the roster and moves a protected player between
floors; also test the actual preset with `common_upper.py` and `common_defense.py`.

`om_survival_common_inner_room 1` (server, default 0, requires common nav
and rooms) continues an unalerted march after climbing to an outer team
landing. If the landing is more than 384 units from the static flag anchor,
look for a team spawn within 384 of that anchor on the same floor (±18).
Use the existing walk planner, never a survivor position. On `dm/jpnctf1`
this takes the first runner from the side landing towards the inner room;
the usual sight and pack response still determine pursuit. Check with
`game/src/bots/test/common_base_room.py` and repeat without protection
using `--damage`. The preview map and normal Assault preset are unchanged.

`om_survival_common_base_fallback 1` (server, default 0, requires common nav)
lets an idle wave with no WRS base destination approach a ladder whose
authored exit is near the flag. Require a ladder brush at the foot, keep
the march on course and retain the approach across an alert if the target
is still near the exit on that floor. Normal player movement handles the
ascent. No warp, forced detection or new attack range. Test `dm/sudctf1`
with `common_base_room.py --fallback` and again with `--damage`.

`om_survival_common_ladder_hold 1` (server, default 0) keeps the existing
ascent cycle when a common infected pushing up against another climber
briefly loses vertical speed. Requires airborne ladder contact, an active
ladder route and the previous upward clip. Does not change PMove, the
descent clip or landing control. Test `common_base_room.py --ladder-pose`
with `--fallback` and `--gallery` at `om_botdebug 7`.

`om_survival_common_ladder_exit 1` (server, default 0) uses the airborne
part of the forward jump instead of running in midair after an upward
ladder release. While steering back to the ladder more than 18 units
below the exit, keep climbing or sliding down instead of starting a jump
when a peer pushes the climber off. Only models with the jump clip use it. Ground
contact restores normal locomotion; damage and attack priorities stay
above the exit. No change to the physical jump or the route. Compare
matched `om_botdebug 7` runs with `common_ladder_exit.py BEFORE AFTER`.

`om_survival_common_ladder_chase 1` (server, default 0) lets a grounded
common infected regain a nearby WRS ladder after direct pursuit cleared
its route downstairs. Require a ladder brush and a walkable upper leg;
route around the base to the foot. A body already against the face can
push up without first displacing a neighbour at the centre. PMove still
owns the ascent. This is not a vault or an unmarked ledge search. Test
`common_ladder_chase.py` on `dm/sudctf1`. At a 30 FPS cap the trio reached
the survivor again. With this switch alone two of twelve fell into the pit
before the survivor returned upstairs, the other ten climbed.

`om_survival_common_bend_file 1` (server, default 0) keeps a grounded
chaser on its checked route behind a common pursuing the same target.
Use the existing one-tick spacing only with at least three legs left and
a leader moving forward above 40 units/s and at least 80% of our speed.
Slower blockers and the final approach retain the old passing behaviour.
`om_survival_common_ladder_lane 1` (server, default 0) keeps the ladder
face check active between lift-off and the lip on a reacquired WRS ladder.
Two climbers can then stay shoulder to shoulder instead of both turning
back to the foot in mid-air. No change to PMove, jumps or attack range.
On `dm/sudctf1` with both switches and the chase fixture at 30 FPS,
all twelve reached the upper room and six made contact in god mode.
At 60, 165 and 999 caps one fell before the alert; eleven climbed.

`om_survival_common_ladder_grip 1` (server, default 0, experimental) changes
the approach to a reacquired chase ladder. When past the foot plane on
the ground, try a walkable turn in front of the ladder if the lane is
clear. Keep the last path cell while the foot is not directly walkable.
No PMove or animation change. The offset spawn in `common_ladder_chase.py`
still shows a short failed lift; arrival does not imply a clean first grab.

`om_survival_common_ladder_handoff 1` (server, default 0) keeps the final
approach cell of a reacquired chase ladder until ladder steering takes over.
Proximity to that cell alone must not send the bot back to the upstairs
waypoint. Existing cancellation and stalled-route replanning still apply.
Test separately from grip with `common_ladder_chase.py --handoff` and the
offset spawn. On sudctf1 at cap 30 all twelve exited; at cap 60 one fell
on the rail approach before the chase in both the control and test runs.

`om_survival_common_nav_links 1` (server, default 0; requires common nav,
rooms and ladder chase) lets local pursuit use a marked uphill ladder as
a directed edge when the exit has no straight walk to the survivor. The
existing search must find both walks before committing to the approach.
At the foot, a deferred search does not trigger a competing waypoint jump.
At exit height the chaser steers over the lip even on another climber's
shoulders, then pursues the live target. No change to PMove, animation
assets, or idle assault routing. Test `common_ladder_chase.py --corner`
and the direct `--handoff` control. This does not discover unmarked ledges.

`om_survival_common_contour 1` (server, default 0) adjusts one steering
tick for an unalerted common approaching a planned ladder on a cross-slope.
If the next walk fails at a raised edge and sliding downhill along it
would lose support, try an uphill step along the face. Both that step
and the walk back to the route must pass hull checks. No changes to
PMove, speed, or the shared path. Check `common_ladder_chase.py --crossing`
separately from `--corner`: the trio crosses on sudctf1, but the full
wave can still lose a runner when the initial walk test passes.

`om_survival_common_contour_sweep 1` (server, default 0, requires
contour) checks headroom on a cross-slope even when the world-only
walk succeeds. If a living infected blocks the raised hull, duck for
the step onto the nearest reachable riser. With ladder approach enabled,
yield behind a closer runner rather than pass downhill onto an unsupported
or unreachable leg. Test `common_ladder_chase.py --sweep` on sudctf1.

`om_survival_common_ladder_contact 1` (server, default 0, requires ladder
chase) handles a grounded approach to a marked ladder when the route ends
at its foot. If the hull would catch the narrow side, round it on the
floor, yielding to a live infected ahead with the same target. Check
both walks before steering. No change to PMove, strike range or clips.
Test `common_ladder_chase.py --side`, `--redirect` and the `--handoff`
control. Successful exits do not imply a pass on the upstairs `--corner`
attack test. Neither switch adds support for unmarked obstacle vaults.

`om_survival_common_mantle 1` (server, default 0, requires common nav and
`om_survival_climb`) replaces the waypoint pop-up during active pursuit
with a local climb to a grounded survivor's deck. For a rise over 40 and
up to 104 units, check the wall, overhead clearance, landing support and
walk to the target before driving the hull with velocity through PMove.
The existing climb pose leads into the running jump with ladder_exit on.
This is not a vault over a fence or a new global route. Use `common_mantle.py`
on sudctf1 and check `common_ladder_chase.py --side` separately.

`om_survival_common_mantle_lane 1` (server, default 0, requires mantle and
pack) lets a pursuer at a straight, axis-aligned lip walk along its foot
when a stationary infected fighting the same survivor blocks the landing.
Check the lower walk, rise, crossing and support before steering. Recheck
the actual climb from the new position. `om_survival_common_shoulder_tie 1`
(server, default 0) permits the usual shoulder step when a neighbour and
the victim tie on the same face of the movement sweep. A narrow probe only
identifies the victim; collision bounds and strike reach are unchanged.
Run `common_mantle.py --lane` and, for a coplanar group, `--tie`.

`om_survival_common_mantle_approach 1` (server, default 0, requires mantle)
lets an uncommitted pursuer on a rising floor look one step above it for
a vertical face before falling back to waypoints. Limit the approach to
128 units and the target to 224. Walk the hull to the foot and check the
crossing and landing against the world. Other runners do not erase this
candidate, but movement and the actual mount still collide with them.
For a descending survivor within 2 units of a confirmed walkable floor,
allow approaching the wall, not lifting off before the survivor lands.
Use `common_mantle.py --bank` on the sudctf1 rear-rank fixture at cap 165.

`om_survival_common_mantle_queue 1` (server, default 0, requires mantle_lane)
lets a pursuer skirt a second stationary infected on the ledge up to one
hull width outside melee range. Keep that option while moving past the same
file, extending the lateral search by one hull radius only for this case.
The lower walk, lift, crossing and supported landing must still be clear.
Use `common_mantle.py --queue` on the same rear-rank fixture.

`om_survival_common_mantle_link 1` (server, default 0) lets a stalled
pursuer route to a climbable ledge outside local mantle range. Requires
mantle, nav_links, rooms and ladder_chase. With no marked ladder candidate,
retry from within one hull radius of a failed search for the same upper
target. During the existing search, test the walk to the wall, rise,
crossing, supported exit and walk to the survivor. Reject occupied exits,
even on slopes. Keep the approach private and recheck locally before lift;
no new PMove or animation rules. Use `common_mantle.py --link` on the
fixed `--queue` formation and check `common_ladder_chase.py --corner`
separately with the same switches.

`om_survival_common_mantle_crest 1` (server, default 0, requires
mantle_edge) rechecks centre support after a crowded touchdown. PMove
may report another climber as ground even though the deck is short of
the centre. Apply the existing edge check to pack routes there and
skip the unplanned chase sidestep against a blocking body until a lane
opens. No change to PMove or hit range. `common_mantle.py --release`
checks the opening and follow-up hits in the real-time sudctf1 wall
scene. Experimental: not a pass on the original --wall-ground or
--short-edge formation; the attack ring and takeoff order change.

`om_survival_common_mantle_edge 1` (server, default 0) lets a common
infected land short of a grounded packmate pursuing the same survivor
when the full crossing is blocked. Require more than one radius of
clear travel, centre support and a walkable exit. Keep the approach
private, brake at the planned foot and sweep again from the actual
position before lifting. While leaving a short landing, the local pack
search also requires centre support so an outside corner cannot become
a flank across the next climber's exit. No change to body collision.
Use `common_mantle.py --short-edge` on the real-time sudctf1 `--wall`
fixture with mantle, mantle_link and mantle_near enabled. It checks
both runners' actual travel, separate takeoffs and retained attackers.
Use `--edge-exit` for the GLES 60 `--link` formation and east approach.

`om_survival_common_mantle_near 1` (server, default 0) extends the
mantle_link retry to close approaches when a grounded packmate pursuing
the same survivor blocks the upward hull sweep on the target floor.
Wait out the previous climber's cooldown. Reuse the existing search
budget, private approach and live clearance checks; a marked ladder
still takes priority. Test real-time sudctf1 with `common_mantle.py
--wall-ground` (physical landings) and `--wall` (centre occupancy).

`om_survival_common_mantle_entry 1` (server, default 0) lets a stalled
common infected approach an unmarked ledge while a packmate who just
landed above it still overlaps the rise. Requires mantle. After both
retry and progress deadlines expire, check the approach against bodies
and the upper route against geometry. Keep only the walk to the foot;
takeoff still requires a fresh sweep against live bodies. No change to
melee reach. On the High cap 30 link fixture `common_mantle.py
--entry-approach` checks the approach and supported landings; `--entry`
also requires the seventh attacker, still missing in this formation.

`om_survival_common_ladder_approach 1` (server, default 0) leaves space
behind a moving leader on an unalerted ladder approach. While grounded,
limit the combined movement command to 110 before a drop over 64 units
within 144 horizontal units on either of the next two route points. This
reduces overshoots without changing PMove or alerted chase speed. Check
`common_base_room.py --column` on `dm/sudctf1`: all 12 reached the room
at a 30 FPS cap, but one still fell before the ladder at a 60 FPS cap.

`om_survival_common_drop_turn 1` (server, default 0) keeps a grounded
chaser on the reachable approach when skipping a turn would cut an
unwalkable diagonal into a descent. `om_survival_common_ladder_carry 1`
(server, default 0, requires ladder_chase and ladder_lane) keeps an
airborne chaser facing the front of a ladder inherited from the assault
route, without giving a grounded arrival priority over the queue.
Both use the existing movement commands. `common_base_room.py --column`
checks the bridge, climb and final distance separately on sudctf1. At the
608 spawn all 12 arrived; at 672 all climbed but one remained outside
the 128-unit radius. Do not count that run as a full pass.

`om_survival_common_rear_rank 1` (server, default 0, requires pack)
checks whether fighters surround a stationary survivor on all four sides.
On level ground, a chaser touching a stopped teammate then waits for a
checked path instead of blindly sidestepping into the same queue. With
partial and spread enabled, a full local search can still supply a short
side route from its existing cells. The retry period, search budget,
collision and attack rules do not change. `common_base_room.py --column`
also measures backtracking from t48 to t55; test both sudctf1 starts and
use `common_ladder_chase.py --redirect` to rule out braking at the foot.

`om_survival_common_shoulder 1` (server, default 0, requires rear_rank,
partial and spread) measures a pinned follower's progress along the
approach to the survivor. A checked side path must advance a hull width,
close the distance by at least the normal waypoint tolerance and end
within 110 units. It uses the existing three-step candidates, not a new
search or a longer swipe. Use `common_base_room.py --column --shoulder`
at the 672 start above, GL3 High, cap 30; compare with the switch off.

Two opt-in additions for the common infected (both default 0):
`om_survival_common_lower_room 1` lets an idle wave without an upper
landing seek a lower defender entrance closer to the static flag, not
the live player. `om_survival_common_slope_elbow 1` extends the existing
elbow step to a stationary attacker blocked by a teammate just downhill.
Check side clearance, floor support and the lane to the target before
steering. The 72-unit check is for steering only; contact stays at 48.
Run `common_base_room.py --lower` on `dm/gerctf1` and repeat with `--damage`.

For the experimental pursuit profile, run `+exec menus/om_survival_pursuit.cfg`
**before** `+exec menus/om_survival_defense.cfg` in a fresh profile. It enables
the melee rally, landing grid, gate queue, route progress/rejoin and partial
rear-rank approaches together with the sprint and swipe options above. It
does not set the wave size or give the bots a target. Neither menu loads it.

`om_survival_common_crowd_min` (server, default 0; profile 5) gates the
optional landing grid and partial pack paths by living infected, not slots.
It does not gate the ordinary uphill grid. `om_survival_common_gate_release`
(server, default 0; profile 1) requires `gate`. A pursuer standing on a peer
chasing the same player can catch a low lintel and prevent the peer stepping
up. Probe a sideways exit with floor support at the peer's level and steer
there through PMove. Keep the current route for another second rather than
searching from the top of the stack. A changed goal still invalidates it.
Use `game/src/bots/test/common_pursuit.py --scene 49` to generate the 50-body
regression and compare `gate_release` off/on. Repeat with 45 and 55; also
run `common_floors.py --front --clean-ascent` on the four-body scene.

`om_survival_common_queue` and `om_survival_common_drop` (server, both 0 by
default, 1 in the pursuit profile) change pack steering, not solidity or
damage. On a long level approach, skip a sidestep into a pocket if the
current line still reaches the next route point but the side lane does not.
With `dismount`, a rider above the attack ring can look for a free landing
outside the front rank. If blocked directly over the victim, also try a
shorter exit between the other runners. Keep steering toward a selected
outer landing or `gate_release` exit for up to 0.9 s, rechecking clearance
and the goal. PMove still handles the fall. `om_botdebug 7` records CI_POS
every server tick; CI_FRAME retains its previous cadence. `common_pursuit.py`
also checks time above the melee ring and final floor height.

`om_survival_common_step_exit` (server, default 0, enabled only in the
pursuit profile) modifies `drop` near the target. A runner already leaving
the pile looks ahead from its own position rather than turning back to a
short landing around the victim. Directly above the victim it can also
seek a short exit while moving. If another shoulder blocks that exit by
at most one PMove step, test clearance up, across and down with the full
hull. Recheck on subsequent ticks; PMove still owns all movement.
`common_pursuit.py --step-exit` requires a raised sweep and checks the
time to regain floor height, separately from time above the attack ring.

`om_survival_common_descent` (server, default 0, enabled in pursuit)
changes the first unsupported tick near a dismount landing. If turning
back toward the victim would put a runner on another body, test the
current and projected landing columns and the intervening hull sweep.
With both floors clear, release movement input for that tick instead
of immediately reversing. PMove handles momentum, gravity and collision.
Use `common_pursuit.py --step-exit --descent` on the early escape log:
after CI_DESCENT the runner must reach floor height within 0.6 s without
climbing back up. Use the ordinary check for scenes without this event.

`om_survival_common_sill` (server, default 0, opt-in pursuit profile)
lets a slow runner caught on a teammate's shoulders under a lintel look
for a local dismount when the survivor is beyond the attack ring. The
upper hull must hit a wall that the lower runner can pass. Check the
near row first, then the far row, including the landing and walk back.
Only the steering changes; PMove still owns the fall and collisions.
`om_botdebug 8` adds CI_PREY for the first living survivor. Generate
the sprint with `game/src/bots/test/common_escape.py --scene east` or
`--scene south`. `--sill` checks the east entrance only; omit it to
require the whole horde to arrive within 20 s of the survivor stopping.

`om_survival_common_sill_rear` (server, default 0, pursuit profile only)
extends the low entrance check to a second rider behind one chasing the
same survivor. Probe one hull farther for the lintel. If the lower route
is blocked by the jamb, also test a walk one hull along the wall followed
by a passage under the lintel. The rider still needs an open landing and
a walk back. No teleport, collision mask override or extra jump. `om_botdebug 7`
logs CI_REAR on selection, not on landing. `common_escape.py --stack` tracks
both rows until grounded at floor height even after leaving the entrance. For artificial
backlog only, generate `--scene jam` and check `--release` from t59 instead.

`om_survival_common_sill_low` (server, default 0) lets a slow chaser use
the same lintel exit 32–40 units above the target when resting on a crouched
runner. Require zero vertical velocity, a grounded carrier chasing the same
target and at most one unit between the hulls. Keep the normal headroom,
landing and return checks. No PMove, hull or falling damage changes.
For the east test, `common_escape.py --low-rider` adds a low crossing to
`--stack` (two successive samples at Z 59–68, then grounded at floor height
within 2.5 s). Inspect CI_SILL and carrier positions for actual coverage;
a landing does not imply the runner made it through the queue.

`om_survival_common_spread` (server, default 0) lets a stopped common
infected use a short side path when the pack's partial search failed.
For a stationary target 120–240 units away, accept up to three existing
level steps that gain at least one hull width and end within 110 units
with a walkable approach. For up to 1.5 s the runner may keep its lane
to the near face of the target instead of steering back into the first
rank. This requires a clear hull sweep and a clear swipe line; movement
of the target cancels the steering. No change to reach, damage or timing.
`common_landing.py --flank` checks sustained lateral contact on the east
return. Without the flag it tests room occupancy, a separate open goal.

`om_survival_common_far_stairs` (server, default 0) extends the aligned
32-unit room search from 768 to 1024 horizontal units for a chase using
an approach waypoint more than 40 units above the runner and within 32
units of the survivor. It uses the existing search budget and hull walks.
`game/src/bots/test/common_return.py` checks that the runners who yielded
at the east corner actually leave through the doorway on an upstairs
return. Reaching the doorway does not imply reaching the upper room.

`om_survival_common_relay` (server, default 0) extends the pocket and
follow-gap manoeuvre to the next runner. A stopped follower within 8
units of the spot it filled can take a shorter second leg at the corner
if a stationary same-target bot that already yielded blocks the full
step. Require at least half a pitch and stop at hull contact. Allow up
to 12 units of lateral offset for the next waiting runner instead of 8.
The normal floor, clearance, one-yield and attack checks still apply.
Run `common_escape.py --relay` on the east sprint: require two linked
turns within 4 s, each with an actual follower reaching the vacated spot
and gaining 16 units in one second, plus at least 24 arrivals. This is
not a substitute for the unrestricted 50-runner pursuit test.

`om_survival_common_follow_gap` (server, default 0) lets the follower
identified by `om_survival_common_pocket` use the wall-side grid for
0.7 s while stopped behind the turning runner. With `om_survival_common_seam` enabled,
if no attack path exists, accept a short wall adjustment and a forward
step ending within 8 units of the vacated spot. Both steps must pass
the follower's own floor and hull checks. No extra search, change to
collision or attack range. On the east sprint with `om_botdebug 7`,
`common_escape.py --follow-gap` requires CI_SEAM on the named peer,
reaching the vacated spot and gaining at least 16 units in one second.
Check `--pocket` separately
for overall arrivals.

`om_survival_common_pocket` (server, default 0) allows a screened chaser
to turn aside and forward at the end of a narrow file. Only use two
already swept local cells after a failed approach, with a stationary
same-target follower whose side is blocked by a wall. Check a supported
return toward the stationary survivor. Shares the one-yield limit with
the wall step; no changes to collision, speed, attack reach or damage.
`om_botdebug 7` logs CI_POCKET. For `common_escape.py --pocket` on the
east sprint, require a follower to gain 16 units in one second while the
leader stays within 120 at that sample, and at least 24 arrivals within
256 in 20 s. Run the unrestricted 50-runner test separately.

`om_survival_common_side_release` (server, default 0) extends pocket to
a stopped row across the line of pursuit. If there is no rear follower,
check the adjacent shoulder for a stopped chaser of the same survivor.
Use the existing two swept cells only for a closer destination. This
uses the same one-yield limit but does not assign a wall gap to the peer.
With second_file and wide_file, a runner can also tuck behind a stationary
peer on the last sweep before the route timeout. An open turn still waits
for the normal deadline. Neither motion changes hulls or movement speed.
On the matched east return, `common_landing.py --release` checks CI_RELEASE,
the neighbour filling the spot, the fourth fighter and 18 grounded arrivals.
Run `--wide` with side_release off to isolate the original two wide turns.

`om_survival_common_sill_brake` (server, default 0) slows the last step
of a low-entrance dismount while the runner still stands on another client.
If current horizontal momentum would pass the checked landing in one tick,
request the remaining distance over that tick instead of a full sprint.
No change to airborne steering, PMove, damage or collision. `om_botdebug 7`
logs CI_SILL_BRAKE. On the east sprint `common_escape.py --rebound` adds
to `--stack` a check for a rise of 8 units or more between CI_SILL and
grounded arrival. Check subsequent corridor occupancy separately.

`om_survival_common_settle` (server, default 0) releases horizontal input
when a slow falling chaser is pressed against another grounded chaser of
the same target below it and the stationary hull two units lower is solid
world. Keep yielding on the lip only while that contact and obstruction
persist. A vertical sweep alone can miss a step that rejects the snapped
position (SPEC-314 §15). No origin, velocity, gravity or damage override.
`om_botdebug 7` logs CI_SETTLE on entry. On the east approach compare
`common_escape.py --ledge` (support in 0.5 s, lower floor in 5 s) with
`--settle` (lower floor in 0.5 s); the former is not immediate descent.

`om_survival_common_file_edge` (server, default 0, pursuit profile only)
lets blocked pursuers use the edge of a narrow approach when a stationary
survivor has a wall immediately behind them. Beyond 120 units, on the same
floor and with no remaining world route, the local search uses hull spacing
and accepts a short axial step to contact. With `common_tail` enabled a
stopped follower can take a gain over 16 units even inside 240. No change
to movement physics, attack range or retry rate. `om_botdebug 7` logs CI_EDGE.
`common_escape.py --corridor` adds a floor-height minimum of 20 runners
within 256 units at every tick from 70 to 80 s to the east entrance check.
It does not replace the full pursuit test; both can still fail in a packed hall.

`om_survival_common_seam` (server, default 0, pursuit profile only) lets a
stopped chaser in the `file_edge` case align with a static wall even when
the axial sweep stops less than half a grid step away. Only the first step
may be this short (minimum one unit). Keep the hull, floor, endpoint and
retry checks. `om_botdebug 7` logs CI_SEAM when the route is selected.
For `common_escape.py --scene east`, check `--seam` separately: at least
one such chaser must get 16 units closer within a second at floor height
after the player stops. This does not imply the rest of the queue moves.

`om_survival_common_yield_lane` (server, default 0, not in the menus)
is an experimental fallback for the `seam` search when it finds no route.
A stopped pursuer may take one swept side step to a wall to make room for
a stopped chaser of the same target directly behind. No shove or collision
change. The attempt resets when the target moves or is lost. `om_botdebug 7`
logs CI_YIELD with the follower ID. For the east sprint, `--yield-lane`
requires actual progress by at least one such follower (16 units within a
second) and no duplicate yield by a leader after the stop. Inspect the
per-pair results separately: a runner can reoccupy the gap too soon.

`om_survival_common_yield_finish` (server, default 0) gives only that
wall-side step one extra movement command if a grounded chaser is still
more than 1 but less than 15 units short on the same floor. No new search,
warp or hold. Ordinary waypoints keep the 15-unit tolerance. `om_botdebug 7`
logs CI_FINISH with the unrounded position gap printed to two decimals.
`common_escape.py --finish` checks the next two position samples and the
follower's progress separately. Integer CI_POS can hide sub-unit differences;
no qualifying short step is not a pass. Keep disabled in the pursuit profile.

`+exec menus/om_survival_defense.cfg` is an opt-in combination of this
behavior, the equipment shop, sentry, break music and infected options.
Wave members travel toward the base until alerted (`om_survival_common_wander 0`);
free roaming remains a separate option. The profile chains to the usual
preview, not vice versa. `common_defense.py` checks the same sentry across
two ordinary waves, including target reacquisition and ammo carry-over.

The Zombie Survive preview menu now requests the private horde and common
navigation/pack options before loading the map, waits for the WRS graph and
uses `om_survival_spawn_limit 0`. The old 12 was a whole-match test cap,
not a per-wave limit: it left only three spawns after waves of three and six.
Positive test caps still work outside this profile. The HUD counts live plus
pending enemies. `om_survival_common_join 1` (default 0, enabled in the
preview) allows a supported walk of up to 384 instead of 192 units to join
a complete shared base route from a side spawn. Survivor pursuit retains
the shorter limit. See game/src/bots/test/common_waves.py for the menu test.

`om_survival_common_fork 1` (experimental, default 0) lets an independent
second group try a different middle section of the unalerted base march
within its existing search budget. Keep the checked start and end, reject
incomplete paths and detours adding over 40%, and let followers prefer
different leaders. On distant bends retain the turn until the outgoing walk
clears the hull and count progress on the current step when enabled. No
change to target acquisition or melee. See game/src/bots/test/common_fork.py.

`om_survival_common_fork_side 1` (experimental, default 0, requires `fork`)
chooses the opposite side of the first route's middle third and requires
extra hull clearance before cutting flat fine-grid turns on the distant
march. The actual collision hull stays unchanged. Not enabled in Preview:
`common_fork.py --mass` still detects east-to-west reversals in crowds.

`om_survival_common_rooms 1` (default 0; Zombie Survive preview only)
continues an unalerted approach from the courtyard to a nearby higher
defending-team spawn waypoint. This uses map data, not the unseen survivor's
position. Short climbs use a map-aligned 32-unit search grid with the first
walk tested from the actual actor origin. See game/src/bots/test/common_upper.py
for natural contact upstairs on dm/nycctf1.

`om_survival_common_approach 1` (default 0; preview) lets a distant pursuer retain
its current checked approach when the survivor is upstairs within 512 units
of that destination. It still targets the survivor and switches to local
pathfinding within 768 horizontal units. For a crowd test use the preview
with `om_survival_test_zombies 50` instead of 3 before map load, protect the
stationary player as in common_upper.py and run to t80. Use common_horde.py
with `--min-base 50` to distinguish actual arrivals from spawn capacity.

`om_survival_common_share 1` (default 0, requires pack) enables the route
sharing part of rally without extra melee calls. With approach and join,
a distant listener can rejoin the march to the same building after a path
timeout, including routes from peers that have not heard the shriek yet.
The survivor remains the target. The local chase still takes over within
768 horizontal units or when the survivor leaves the building.

`om_survival_common_second_file 1` (default 0, requires pack) lets a
stopped pursuer on the target floor use up to three already swept cells
when the attack ring is full. Require a flat detour, at least one hull
width of forward progress, a shorter distance to the survivor and a
walkable connection to the route. No relocation or change to melee reach.
Check `CI_FILE` with `om_botdebug 4` and compare both options off, share
alone and both on using `game/src/bots/test/common_waves.py --pursuit
--upstairs`. Arrival near the base alone can hide a queue on the stairs.

`om_survival_common_wide_file 1` (default 0, requires pack and second_file)
lets a stalled pursuer try a wider turn when the search found only one
lateral cell and no way forward. With the survivor standing still, sweep
up to 1.5 hull widths sideways, then forward on the same floor. Allow a
shorter advance (at least 0.75 hull width) only behind a stopped peer
chasing the same target. Both legs must be walkable, leave a route onward
and bring the runner closer to the survivor. No change to collision or
swipe range. On the matched east return use `om_botdebug 8`, `g3_debug 1`,
contact and spread. `game/src/bots/test/common_landing.py --wide` checks
two consecutive followers actually gain the floor and keep the flanker.
Run without options separately for the 18-runner occupancy target.

`om_survival_common_pressure 1` (default 0; preview, requires common pack)
allows an attacker pinned against a survivor beside a wall to take one
short step across the contact while facing the survivor. Requires another
infected with the same target behind it and a free, walkable side. This
opens the entrance for followers without continuous circling. Test with
`common_waves.py --upstairs` (third wave), `common_floors.py` (both ways)
and `common_horde.py --min-yard-front 4` (open approach). For the separate
50-infected starting-room run, `--min-upper` counts arrivals at floor height
and `--min-recent` counts distinct attackers in the last second, not damage.
Use `--min-recent 4 --hold 10` to check each of the last ten one-second
windows. Repeat with the survivor moving to the yard (below): more attackers
in the room must not cost the horde its pursuit after a floor change.

`om_survival_common_rally 1` (default 0; requires common pack) allows a
melee attacker to shriek again for idle infected that missed the initial
call. Only listeners without prey within 1200 units (15 m) join. A live
caller suppresses further melee calls for the same prey for six seconds.
With common approach enabled, a distant listener can rejoin a checked
route to the same building after a failed search, not to a previous player
position. `om_survival_common_landing 1` (default 0; requires common rooms)
also uses the 32-unit stair grid for short level and downhill pursuits.
For the 50-infected room test above, enable both before map load, add
`+om_after t55 'cmd omsetpos 168 1566 32 180 0'` before `+exec`, then run
`game/src/bots/test/common_rally.py` on stdout. Count target acquisition
before the move and actual arrivals within 384 units afterwards separately.
`detours >768` counts bots whose distance from the yard target grows by
more than 768 units relative to the first sample after the move, before
arrival or t80. Repeat with `t45` instead of `t55` while the queue is forming.
Use `common_rally.py --no-detours` to fail even if the stragglers catch up.

`om_survival_common_progress 1` (experimental, default 0) gives a pursuer
another second on the same leg if it closed at least 16 units toward that
step, the hull can still reach it and the survivor is within 32 units of the
planned goal. This does not extend the idle base route or override a target
change. `om_botdebug 4` logs these extensions as `CI_PROGRESS`. Check both
arrival time and detours; reaching the yard by t80 does not prove a good route.

For the 50-bot yard move run `common_rally.py --no-detours --max-travel 20`.
Travel starts at the first logged frame after `omsetpos`, not the scheduled
command time. At `om_botdebug 5`, `CI_BLOCK` records near-stationary pairs
in close contact on pursuit routes. The checker reports reciprocal contacts
on consecutive server ticks before arrival. A contact alone is not a failure:
compare the following `CI_NAV` lengths and the actual time to reach the yard.

`om_survival_common_reserve 1` (experimental, default 0, requires pack
navigation) lets a grounded pursuer yield forward input for one tick before
a tight bend. Both actors must chase the same target along the same two
steps. The leader must be within 48 horizontal units of the bend and moving
toward it at over 40 units/s. No reservation is stored. This does not apply
to the base march or the last 384 units of the pursuit. `om_botdebug 4`
logs each yield as `CI_RESERVE`. Test with progress, tight and rally enabled.
Repeat the yard move at t45, t48, t50, t52, t55 and t58. Add `--max-stall 4`
to the rally checker to reject a pursuer remaining within 16 units of a fixed
sample for over four seconds before arrival (reset on gaps over 0.5 s).
Reaching the yard on time can still hide a queue at the next corner.

`om_survival_common_partial 1` (experimental, default 0, requires pack)
lets a stopped pursuer use part of a route when the local search finds no
free swipe lane. With no world steps left, speed below 10 horizontally and
target distance in (120, 360], it picks the closest already checked cell
that saves more than 64 units. Both start and endpoint must be within 18
vertical units of the target. Existing path expiry and melee checks apply.
`om_botdebug 4` logs `CI_PARTIAL`. Repeat the six moves above with reserve
enabled and `common_rally.py --no-detours --max-travel 20 --max-stall 4
--arrival-radius 256`. Also compare `--min-attackers 6` for t55: this counts
distinct active attackers at t70–80, not damage or simultaneous hits.
Keep off by default: earlier arrivals can still reduce that count.

`om_survival_common_split 1` (experimental, default 0, requires pack and
pressure) lets a centred attacker take the existing one-time shoulder
step away from a stalled follower chasing the same stationary survivor.
The follower must be grounded, in contact and without a pending route.
Check floor support on both sides and sweep the moving body at actual
height so that a client standing on it does not invalidate the probe.
This does not bypass the swipe trace or change attack cadence. `om_botdebug 4`
reports the pair as `CI_SHOULDER ... split 1 follower ...`.
Repeat the yard pursuit above with partial enabled. Add `--min-surround 6`
to `common_rally.py` to require six active attackers in every one-second
window from t70 to t80 and no empty semicircle. Angles use the closest
position sample within 0.2 s of each swipe. Check t45 and t55 separately
from t52: one successful surround is not representative of every approach.

`om_survival_common_near_sight 1` (experimental, default 0) checks
eye-to-eye visibility even within 64 units before an idle infected can
spot a survivor. Brightness still bypasses the cone, not opaque geometry.
No extra PVS test at close range. Hearing and pursuit are independent.
Run `game/src/bots/test/common_sight.cfg` and check stdout with
`common_sight.py` (`--control` with the cvar off). At `om_botdebug 5`,
`CI_NEAR` reports each near candidate that passed the angle/light check.

`om_survival_common_alert_ticks 1` (experimental, default 0) schedules
the first shriek on the third server tick after sight or noise detection.
The old float addition can miss this tick (12.90 → 13.30 instead of
13.20). No change to sound ranges or the immediate chase on hearing a
shriek. With `om_botdebug 4`, `CI_NOISE` records the initial stimulus
(1 shot, 2 footstep), `CI_HEARD` records the caller and shared prey.
Run `game/src/bots/test/common_alert.py` and `common_floors.py` on the
same `common_floors.cfg` log. Test the menu navigation settings (join,
approach, rooms and pressure enabled) as well as the experimental crowd
settings: changed arrival order can expose a blocked stair or melee lane.

`om_survival_common_shove 1` (server, default 0) lets a living survivor
use `cmd omshove` to interrupt one grounded common infected in chase or
attack. The first player-solid hit along the sight line must be within
56 units (origin separation at most 64). Cancel any pending swing, play
the available arm reaction and a flesh impact, and apply a horizontal
impulse through PMove. Steering resumes after five server ticks. Cooldown
per survivor: 16 ticks on contact, four on a miss. No damage, immunity,
refund of earlier hits or change to +use. No default key assignment.
Compare two unprotected logs with `game/src/bots/test/common_shove.py`;
align the command to the server windup, not the screenshot number.

`om_survival_common_shove_grip 1` (server, default 0) keeps both bot
PMove velocity snapshots in sync with the horizontal shove. A velocity-only
InitialSnap could lift the hull by 1/8 above the ground probe's reach and
skip friction for the first 100 ms at the nycctf1 base. No origin, vertical
velocity, world friction or survivor prediction changes. Test with
`common_shove.py --grip DOOR BASE` on two successful interrupts.

`om_survival_common_shove_focus 1` (server, default 0) prevents the
current living prey's step or shot from restarting the alert while a
common infected is staggered by a shove. Include the release tick: player
noise may precede the bot's think. Other listeners, pack calls, target
validation, the five-tick recovery and melee contact tests are unchanged.
Compare the same running step with `common_shove_hearing.py OFF ON`.

`om_survival_common_arm_wound 1` (server, default 0) selects the other
arm at windup while G3 reports exactly one active arm injury on a common
infected. With neither or both injured, or the required clip missing, use
the normal selection. No new wound timer, severing rule or damage change.
Use `om_survival_common_claws 1` on the client for distinct left/right
poses. Compare paired logs with `game/src/bots/test/common_arm_wound.py`.

`om_survival_common_leg_wound 1` (experimental, default 0) starts the
six-second horde limp only when a surviving common infected loses health
and G3 reports a newly wounded leg. A low torso hit, a box hit without a
leg wound or another hit while the same leg injury is active does not
restart it. The height rule remains for other zombies and actors without
a G3 body. No changes to damage multipliers. Compare the body, thigh and
shin shots in `game/src/bots/test/common_leg.py` with the switch off/on.
Zombie Survive Preview opts in with the standing run and low-arm wounded
walk. Verify a low torso hit against a thigh hit in the full preview via
`game/src/bots/test/common_preview_wounds.py` (matched G3 entry and exit).

`om_survival_common_dismount 1` (experimental, default 0; requires common
pack navigation) lets a chaser standing on a client near a lower target
run off the group toward a hull-checked landing on the target floor.
No teleport, change to PMove or extension of vertical melee range.
Use `common_steps.py resume` with the late stops and `om_botdebug 5`
to compare `CI_DISMOUNT`, `CI_POS` and actual `CI_HIT` events.

`om_survival_common_step_hearing 1` (experimental, default 0) filters the
zero-cycle event on stopping from common infected hearing. Preserve the
stock footstep event and ordinary bot noise record (SPEC-780 §11.7).
Actual steps still wake infected within 400 units. With `om_botdebug 5`
compare `CI_STEP` (input) against `CI_NOISE` kind 2 (wake); see
`game/src/bots/test/common_steps.py` for stop, resume and edge cases.

`om_survival_common_no_pickup 1` (experimental, default 0) in Zombie
Survive with common infected prevents incidental item pickups by the
infected. Both sides pass through the base flag without collecting it
as equipment or triggering a respawn each tick. Check the equipment type
rather than the position in the expanded item table. Other survivor
pickups are unchanged. See `common_voice.py --no-pickup`.

`om_survival_common_voice 1` (experimental, default 0) replaces dog sounds
for common infected. Stagger local idle and pursuit voices and
leave room for the alert shriek. Play claw contact on the attacker's
weapon channel rather than overriding the survivor's voice. Let G3 voice
wounds without a second yelp; suppress G3 voice overrides during alert
and the first two seconds of a call. Death can still interrupt the call:
anchor the last gasp at the death position before recycling the bot.
Keep the same gameplay RNG draws and mood timers. Mixer regressions:
`game/src/bots/test/common_voice.py` (also `--shot`) and
`game/src/bots/test/common_wound_voice.py` (also `--early`, `--clear`).

`om_survival_common_focus 1` (experimental, default 0) keeps the current
valid survivor when another survivor makes noise, draws a shriek or deals
damage. Damage still causes a stumble. Uncommitted infected still answer
the call; once the target becomes invalid normal acquisition resumes.
Two-client regression: `game/src/bots/test/common_focus.py`.

`om_survival_common_shamble 1` (experimental, default 0) makes even the
runner slots walk in CI_IDLE. Limit the length of the final forward/side
command to 170 after avoidance and clear BUTTON_RUN. This is a command
limit, not a velocity clamp. The survival base remains the wave objective.
Check `game/src/bots/test/common_shamble.py` with the t20 floor change and
alert_ticks. Also run `common_floors.py`, `common_waves.py --upstairs` and
`common_rally.py`: the later arrival can still jam the melee line or the
lower stair entrance. Do not enable this in the menu preset yet.

`om_survival_common_plant 1` (experimental, default 0) stops a grounded
walker once when sight or noise takes it out of idle. A zero command alone
allows sliding. Cancel only horizontal velocity matching the last PMove,
including its velocity snapshots to avoid a spurious InitialSnap. Do not
brake on damage, during the hold, or when joining a shriek. With alert_ticks
and `om_botdebug 5`, run `common_alert.py --plant` and repeat with `--shot`.
`CI_HOLD` logs positions and horizontal speeds on each alert tick, including
the caller's final tick before the shriek.

`om_survival_common_hurt_alert 1` (experimental, default 0) treats a hit
by a survivor as an initial alert only while idle. Further hits during the
freeze leave the original deadline intact. Once chasing or attacking, the
infected stumbles for two server ticks from the last hit. Ordinary noise
(including the shot reported after damage) cannot restart the freeze or
change its target during the stumble. A horde call still starts chase.
Use `om_survival_common_alert_ticks 1` for the three-tick initial freeze.
With `om_botdebug 4`, `CI_HURT` records the state before damage; check
`game/src/bots/test/common_hurt.py` for the four single-shot scenarios.

`om_survival_common_riser 1` (experimental, default 0, requires common nav)
keeps a reachable stair entrance on a sharp turn if the next rising cell
cannot yet be walked from the pursuer's position. Use the incoming path
segment, or actual velocity on a borrowed route. Applying the same guard
on straight ascents can jam a column. `om_botdebug 5` logs `CI_RISER`.
`common_floors.py` rejects repeated returns to the foot before landing.

`om_survival_common_walk_ramp 1` (experimental, default 0) suppresses a
new jump request during routed pursuit if the next uphill cell is within
144 units and the body can walk to it. A short forward probe alone may
misclassify a ramp during a turn. Test alongside `riser` with `common_ascent.py`
at t15.5 through t15.8. Keep the four-attacker floor test separate.

`om_survival_common_wall_shoulder 1` (experimental, default 0, requires
pack and pressure) lets the front attacker take the existing one-time
step away from a wall when a grounded pursuer is stuck directly behind
it and the survivor is stationary. The open side still needs a clear
hull sweep and floor support. No change to swipe visibility or timing.
Compare both flags off, riser only and both on in `common_floors.cfg`
with alert_ticks, approach, rooms and pressure enabled. Check both with
and without join. Recheck `common_rally.py` after moving the survivor:
50 arrivals do not guarantee a full surround or a stall-free route.

`om_survival_common_anticipate 1` (experimental, default 0, requires pack
and partial) lets a running pursuer use the existing partial route before
it stops. A hull sweep towards the target over one search interval must
hit another chaser of the same survivor not already flanking. No extra
grid search or change to stair paths or melee checks. `om_botdebug 4`
marks these choices with `CI_PARTIAL ... early 1`. Compare the six moves
using `common_rally.py --no-detours --max-travel 20 --max-stall 4
--arrival-radius 256`. Measure continuous stops from every sampled position
until arrival; slow sliding can leave one 16-unit radius but not the next.
Check `--min-surround 6` separately: arrival is not a successful attack.

`om_survival_common_refine 1` (experimental, default 0, common nav) checks
a coarse pursuit path longer than both 1536 units and four times the direct
distance before the pack can borrow it. Try the aligned 32-unit stair grid
using the remaining cells of the same search. Keep the shorter complete,
hull-checked path that fits the route buffer. No second pass for the base
march or for an already aligned search. `om_botdebug 4` logs `CI_REFINE`
and the final `CI_NAV` includes both passes. For the t45 reproduction in
`common_rally.py`, use `--max-yard-path 64 --no-detours --max-travel 20
--arrival-radius 256 --max-stall 4`. Test with anticipate on and off: a
shorter path can still leave a queue at the entrance to the yard. Recheck
`common_horde.py --min-base 50 --min-upper 13 --min-recent 4 --hold 10`
separately; it matches attacks to the nearest position at swing time.

`om_survival_common_windup 1` (default 0): begin the common infected's
melee animation and rally at swing start, without clearing its movement
command. Recheck the same target, attack state, melee range, height and
unobstructed strike line one server tick later (0.1 s). A miss still
consumes the eight-tick swing interval. Damage uses the existing attack.
Alternate the slash with a standing swipe, falling back to a running
swipe, then to the slash if the model has neither. This is not a pair of
authored left/right clips. `om_botdebug 4` logs `CI_WIND`, `CI_MISS` and
`CI_HIT` (check the health delta; godmode contacts do no damage).
Run `game/src/bots/test/common_swipe.py` alongside `common_floors.py`.
`--timing-only` isolates cadence from missing clips; `--damage --dodge`
checks moving out during windup without godmode. Check rally times at
the start of the swing, not impact, with `common_rally.py`.

`om_survival_common_contact 1` (server, default 0) keeps the 120-unit
attack approach but requires the survivor within 48 units at impact.
For a delayed swing, the attacker may start one server tick early if
its current velocity would close that gap. The prediction never grants
damage. Contact uses actor origins, not a per-finger mesh collision.
A shriek naming the current victim no longer resets an active attack
to chase mid-swing. A new target never inherits a pending strike.
With navigation disabled, close to strike range before circling.
Compare paired g3_debug logs with `game/src/bots/test/common_contact.py`.

`om_survival_common_rake 1` (experimental, default 0) lets a lone common
follow its first swipe with one short PMove step along a stationary
survivor's shoulder. Requires pack navigation and melee series. Only try
once per approach, after forward contact stalls, with free space and
floor support. Reserve the shoulder for pack movement if another live
infected is within 144 units of the survivor. Re-arm on target loss or
separation beyond 120 units. No change to hit tests, damage or timers.
Compare paired defense logs with `game/src/bots/test/common_rake.py`;
use `--pack` on the stationary doorway and third-wave fixtures.

`om_survival_common_series 1` (experimental, default 0) includes the
one-tick windup above. Group uninterrupted contacts against the same
survivor into pairs and triples. Space swings eight server ticks apart
within a string and nine across strings, so the slot and contact tick
select different lengths without drawing from the game RNG. Return to
chase on the last contact, not when the next swing is ready. Keep the
front-rank slot while still in reach; losing the strike line, changing
target or staggering breaks the string. This changes attack cadence,
not per-hit damage, reach, voice or clip selection. Check the four-bot
`common_floors.cfg` scenario with `common_swipe.py --series` and
`common_floors.py --front`, including the early dodge at t12.5. Move
quit from t53 to t53.3 to observe the last pending contact.

`om_survival_shop 1` (server, read at Survival map setup, default 0) enables
personal wallets and replaces the base quick-buy with a catalogue. Use or
`cmd ombuy` lists the offers; `cmd ombuy <name>` requests a purchase. Nearby
sentry reloads normally take priority on Use (see `om_survival_armory_aim`). Each purchase requires a living
survivor within 96 units of the base, a clear trace and an active wave break.
Prices and quantities come from the server. Partial packs cost the accepted
fraction rounded up to a whole dollar, capped by the available balance. No
charge for a duplicate weapon, a full inventory or an invalid key. The
default catalogue is text-only. Regression:
`game/src/bots/test/common_shop.cfg` and `common_shop.py`.

`om_survival_shop_lm 1` (server, before map load, default 0; enabled in the
defense profile) adds LM immediately after C4 in Equipment. One trip mine
costs $150. The panel and `cmd ombuy lm` grant the same separate LM item.
With the switch off neither catalogue lists LM and direct requests are
rejected. Regression: `common_shop_lm.cfg` and `common_shop_lm.py`.

`om_shop_ui 1` (client userinfo, off by default) requests an interactive
catalogue when both `om_survival_shop` and `om_survival_wave_hud` are on.
After the normal Use checks the server privately prints an `@shop1` record
with the anchor and `category:key:quantity:price` entries instead of listing
the offers. Left/right changes category, up/down or the wheel selects, Enter
requests `cmd ombuy <key>`. Prices, inventory and permission checks remain
server-side. Escape dismisses the panel without pausing; leaving the area or
starting the next wave closes it too. While the panel is visible, overhead
player labels are hidden so they cannot cover the tabs. Regression:
`common_shop_ui.cfg` and `common_shop_ui.py`, including `--text` and `--peer`.

`om_shop_tab 1` (client, default 1) makes Tab advance like Right while the
catalogue is open. Outside it, the key keeps its normal binding. Set 0 for
arrows only. Regression: `common_shop_tab.cfg` and `common_shop_ui.py --tab`.

`om_survival_shop_wait 1` (server, default 0, before map load) resets the
10-second ready countdown while any living survivor has the panel open.
Only the original break deadline runs during shopping. After the last Escape,
automatic close, death or disconnect, all living survivors must be in the
ready zone for a fresh 10 seconds, never past that deadline. The server adds
`wait:<id>` after the private `@shop1` coordinates; `cmd ombuy close:<id>`
releases only that player's matching panel. Text listings and purchases do
not open a panel. Regression: `common_shop_wait.cfg` and `common_shop_wait.py`
(`--control` for the default and `--deadline` for a panel left open).

`om_survival_wave_vote 1` (server, default 0, before map load, requires
Survival progression) replaces automatic zone readiness. During the break
each living human can hold F1 for two seconds anywhere. The HUD lists names
and readiness; votes persist for this break only. The last approval starts
the next wave immediately, even away from the shop. Otherwise the original
`om_survival_wave_pause` deadline (60 seconds in Zombie-Survive) still applies.
Outside the break F1 retains its binding. Regression: `common_wave_vote.cfg`
and `common_wave_vote.py`.

`om_survival_shop_sound 1` (server, default 0, before map load) uses the
regular armor and pickup cues for successful Survival purchases and the
pickup cue for sentry resupply instead of the missing `Items/Pick-ups/Ammo.wav`.
No cue on refusal. Check with `common_shop_ui.py --sound`.

`om_survival_crate 1` (server, default 0, set before loading the map with
`om_survival_shop 1`) marks this shop with a non-solid box during breaks.
It reuses one entity at the base, independent of the floor ring, with no
pickup, inventory or collision trigger. If the model or a suitable floor
is unavailable, the catalogue still works at the base. Compare two breaks
and the following pursuit with `game/src/bots/test/common_crate.py`.

`om_survival_armory 1` (server, default 0, set before loading the map with
the shop and crate enabled) replaces the ammo box with an open equipment
rack on GL3/GLES3. A low ceiling or obstructed footprint keeps the small
marker. The weapons and ammo are display models, not pickups. Shop range,
collision and wave visibility are unchanged. Test with `common_crate.py --armory`.

`om_survival_armory_aim 1` (server, read at map setup, default 0) selects
the object under the crosshair within 128 units of a visible full-size rack.
Use on the rack opens the catalogue within the usual 96-unit buy radius;
Use on a sentry reloads only that gun. A miss does neither. The rack remains
non-solid; a wall, player or sentry in front blocks the ray. The small box,
remote sentries and direct `ombuy` requests keep their old rules. Test with
`common_armory_use.cfg` and `common_armory_use.py`.

`om_survival_personal_wallet 1` (server, read at Survival map setup, default 0)
opens a separate $200 wallet on each human's first active spawn, even when
the wave has already started. Reusing a client slot starts a new wallet;
respawning in the same connection preserves the balance, including zero.
Prices, bounties, wave bonuses and the wave start trigger are unchanged.

`om_survival_bounty` (server, read at map setup, $0–100, default $100)
pays the survivor for each zombie bot killed directly or by their sentry.
The old $50 award was unreachable after the scoring hook returned. Set 50
for that intended rate or 0 for the previous no-payout behavior. Starting
cash ($200), the wave bonus ($100) and prices are separate. See `common_bounty.py`.

`om_survival_wave_hud 1` (server, experimental, default 0) appends preparation
seconds and an early-start flag to the wave and remaining count in configstring
3551. This selects a top HUD strip instead of wave centre prints. The server
reports the earlier of the normal and all-ready deadlines; leaving the zone
restores the original deadline. No change to wave timing, bonuses or purchases.
See `game/src/bots/test/common_wave_hud.py`.

Both Survival layouts use the per-player meter slot (11, unsigned, display
capped at $65535) for the balance. Index 16 is outside the 16-element SoF
stats array and overwrote the rank bytes. Other modes retain their meters.

`om_survival_hidden_spawn 1` (server, experimental, default 0) vetoes
final Survival spawn positions with an unobstructed sight line from any
living human survivor to the centre or corners at chest, head or foot
level. Only solid cover counts, even behind the viewer. Rejected slots
stay in the wave quota for a later attempt; if every site is exposed, the
wave waits for cover instead of forcing a spawn. This samples the hull,
not every vertex of the animated mesh. See `game/src/bots/test/common_hidden.py`.

`om_survival_common_pace 1` (server, experimental, default 0) gives each
new common infected a ground sprint tier of 90–100% in 2% steps. A
separate repeatable random stream keeps the AI's idle route choices intact.
The limit applies to the combined run command in chase and moving attacks,
not to jumping, injured legs or idle movement. It does not scale animation
or damage clocks. See `game/src/bots/test/common_pace.py --wave OFF ON`.

`om_survival_common_balance 1` (server, experimental, default 0) reduces
direct Zombie Survive swipes from 30 to 21 before body modifiers. Untraced
swipes previously bypassed armour on multiplayer bodies. After protection
checks, armour now absorbs 40% rounded up (9 of 21), one point per HP,
limited by remaining armour. No change to traced bites, PvP, knockback or
attack timing. Use `g3_debug 1` and `common_balance.py` with and without
armour, including depletion, god mode and the switch-off control.

`om_survival_clear_map 1` (server, experimental, default 0; set before
loading the map) removes BSP pickups and CTF base triggers in Zombie
Survive only. Flag positions become inert server-only team anchors; the
intro and shop no longer direct players to flags. Starting inventory,
runtime grants and ordinary CTF are unaffected. Check `MAP_PICKUPS` with
`g_om_spawntime 1` and `game/src/bots/test/common_clear_map.py`.

`om_survival_ground_ring 1` (server, experimental, default 0) replaces
the between-wave debug boxes with a pulsing shop-centre marker. The server
fits the rim to a supporting plane at the break and publishes `shop` via
`CS_SURVIVAL_ZONE` until play resumes. The matching client draws directly
on that plane with a one-second pulse. Unsupported rims are omitted. This
does not resize the purchase or ready checks. See `common_shop_ring.py`.

`om_player_feet 1` (server, default 1) binds living multiplayer models
(players, bots and common infected) to the evaluated `quake_ground` at the
hull bottom, including for Ghoul mesh hits. With `om_player_feet 0` the
legacy `om_survival_common_feet 1` (default 0) opts only common infected
back in. For two-client Deathmatch use `om_player_feet_debug 1` and
`game/test/player_feet.py` on the host log.
Sampling the lift once at the start of a blend used the previous pose and
could bury the legs after a crouch. PMove retains its own origin. Release
the pivot before seating a corpse. Run `common_feet.py` on the flat opening
of the four-bot scenario above with `om_botdebug 5` and inspect the blend.
For the menu launch use `common_feet.py --preview` and `common_upper.py`
on the same three-infected run, without overriding the feet setting.

`om_bot_airaim 1` (experimental, default 0) keeps a fighting bot in its
aim locomotion on fast airborne steps, as on slower ones. The jump clip
turns the muzzle away; correcting that pose rotated the body into the floor
on landing. Test `game/test/player_feet.py --landing`. The shot still starts
at the flash bolt, so its origin and combat outcomes can change. This does
not change human jumps or the existing airborne infected branch.

`om_survival_common_corpse 1` (experimental, default 0) keeps the common
infected's Ghoul model visible after transfer to the body queue. Restore
the model flag after roster setup and release the live foot pivot once.
Let the corpse's mesh contacts set its height without also replanting the
heels every tick. Queue capacity, reuse and wave timing are unchanged.
Check `common_corpse.py` against client dumps for gun kills and wave clear.

`om_survival_common_corpse_hits 1` (server, default 0) routes bullets and
shotgun pellets hitting these queued common bodies to the posed Ghoul
wound logic. One wound per body per blast. Do not enable general damage
on a queue slot: no second death, knockback or change to player collision.
See `common_corpse_hits.py` for the shot and walk-through comparison.

The Zombie Survive preview selects common voice (stock gasps, shrieks and
grunts instead of dog sounds), corpse fitting, tick-based alert with a
grounded stop, moving melee strings and the short overarm recovery.
It also enables route sharing and the second file described above so
the rear of the wave can reach the upper landing. Unlike the old immediate
hit, each swing checks contact again one server tick after windup.
`om_survival_common_resume_run 1` (preview only, engine default 0) ends
the full-body swing when a moving common returns to pursuit outside
contact. A pause between strings at the target keeps its follow-through.
This does not change damage, attack cooldowns or normal player animations.
Check `common_preview.py` with and without `--breakaway`.

`om_survival_common_hold_pose 1` (preview, default 0 elsewhere) pauses
grounded stationary/move playback once during the alert stop. Braking
alone left a FINISH_CYCLE run moving through the 300 ms freeze. The call
or a state change releases this pause. `om_survival_common_run_phase 1`
(experimental, off even in preview) offsets entry into the chase run by
gait, not each repeat. Check `common_stride.py` against a matched control.
The preview requests the optional bank below. Run `common_preview.py
--vocals` with the bank installed and without that flag for stock fallback.

`om_survival_common_sprint` (default 0, preview 2) replaces the one-shot
trun with a low looping run for common infected. A blocked pursuer settles
into a low stance instead of playing the stationary arm gesture. Mode 1
keeps the usual playback speed; mode 2 uses Ghoul class 4 for movement
before the alarm and class 1 for pursuit. Attacks and actual ducking
keep their normal playback speed. No change to PMove or the
attack clock. Compare the doorway approach with `common_sprint.py`.

`om_survival_common_sprint_phase` (experimental, default 0, sprint 2)
separates the three gait profiles at sprint entry by a fraction of a stride
(0 < fraction <= 0.5; test 0.4). It changes neither the loop rate nor the
server movement commands. Compare against sprint 2 without an offset using
`common_sprint.py --independent` and recheck the upper room separately.

`om_survival_common_motion 1` (experimental client option, default 0,
feral sprint) gives each runner a leading shoulder and a forward lean
based on the replicated instance handle. Knee separation drives torso
motion and elbow spread without a second clock or per-frame randomness.
This changes the rendered upper body, not PMove, hitboxes or attack times.
Compare matching captures with `game/src/bots/test/common_motion.py --side`.

`om_survival_common_weight 1` (experimental client option, default 0)
adds an uneven forward dip over the supporting foot to motion-enabled
sprints with a replicated gaze target. The blended heel heights drive the
chest, so the effect needs no new clock and leaves foot placement, server
movement and combat unchanged. Compare off/on with `game/src/bots/test/common_weight.py`;
use `--sweep` for sparse 10 Hz captures.

`om_survival_common_launch 1` (experimental client option, default 0)
drives the first arm swing from the incoming sprint's knee positions, not
the held pose being faded out. The rendered legs, shoulder pivots and
torso still use the normal Ghoul blend. No new animation clock. Check the
first two cycles with `game/src/bots/test/common_launch.py` and the full
side view with `common_arm_cycle.py`.

`om_survival_common_plant_clock 1` (client, default 0, requires the infected
run clock) holds the replicated pose when a running loop is paused without
a sequence change. A network correction to the start time no longer blends
in a later draw sample that can survive into the first sprint step. Real
clip switches still blend. Compare repeated starts with `common_plant_clock.py`.

`om_survival_common_feral 1` (experimental, default 0, sprint 2) gives
common infected a low sweep, an upright asymmetric sprint or a bent,
reaching run. Sprint arms swing with the opposite knee, not a separate
oscillator: the loops do not all start on the same foot. Actual ducking
takes priority over the taller loops.
Healthy runners skip the armed posture transition; attacks still use
the normal melee clock. The server sends the gait in renderfx bits 26–27
(zero for ordinary actors). The matching client reposes the arms and
lifted knee on the rendered mesh, not the hit geometry. Use both updated
modules: an older client would show the underlying aiming poses.
Compare `common_feral.py --heights --arms` at the doorway and `--waves` after
two wave clears. This is not foot locking or a change to PMove.

The Zombie Survive preview menu opts into `om_survival_common_feral 1`,
`om_survival_common_sprint_phase 0.4`, `om_survival_common_bent_cadence 1`,
`om_survival_common_low_step 1` and `om_survival_common_run_clock 1`.
Sprint mode 2 alone gave every runner the same low loop. The preview
also sets `om_survival_common_march_gaits 1` (server, default 0) to use
the same three silhouettes on the approach before detection. Keep the
slower approach cadence and the low fallback for a real crouch. At 0
the taller variants apply only during pursuit and attack movement.
Check the packed menu with `common_march_gaits.py` and `common_menu_gaits.py`
without forcing any of these cvars on the command line.

`om_survival_common_upright 1` (listen server and client, default 0) gives
all three feral runners the full-height stride unless actually ducking or
limping. Keep the gait IDs, entry phases and knee variation. Match foot
correction to the standing clip and swing both arms low from the opposite
knee; use a standing rest between attacks. No PMove or damage clock change.
The local playable preview overlay opts in alongside the assault pursuit,
claw, pace and balance settings. Compare `common_menu_gaits.py --upright
--before OFF ON` with identical gameplay switches, not an older pack.

`om_survival_common_arm_drive 1` (client, default 0) folds the elbow on
the forward swing and opens it behind the hip during the upright feral
run. The slower approach follows the same opposite knee with less effort.
No new animation clock or server movement change. Compare matched runs
with `game/src/bots/test/common_arm_drive.py OFF ON`; use `--march` for
the approach and `--shot` for the leg wound control.

`om_survival_common_wounded_pose 1` (server, default 0) keeps living feral
common infected on the low-arm walk/rest loops during a limp instead of
switching to the tactical run and aiming shuffle. Real duck commands still
select crouched movement. Leave the G3 hit reaction, speed cap, limp timer
and attack logic unchanged. Compare matched nonlethal shots with
`game/src/bots/test/common_wounded_pose.py OFF ON` on a matching client.

`om_survival_common_wander 1` (server, default 0) replaces the unalerted
Survival assault march with short local walks and independent 1–3 second
pauses. A walker picks a supported destination without consulting a survivor
or consuming the combat random stream. Perception still runs during pauses.
With `common_approach` enabled, a distant wake-up can route via the base
entrance while the survivor remains near it. The target is the survivor,
not the base. Keep this opt-in: a silent team out of sight may have to leave
cover or fire to draw the wave. Test both triggers with `common_wander.py`;
use `common_waves.py --upstairs --pursuit` for the unchanged menu assault.

`om_survival_common_slouch 1` (server, default 0; use matching clients)
selects standing idle instead of crouched aim for grounded, non-ducking
common infected with `common_sprint 2` and `common_feral 1`. During passive
`common_wander` walks it selects a walk instead of a sprint. The client
lowers the arms and leans the upper body on these tagged loops; the sway
uses the paused animation clock during alert. No collision hull changes.
Compare matched off/on sight runs with `common_slouch.py` at `om_botdebug 6`.

`om_survival_common_head_snap 1` (client, default 0) holds the torso at
the previous snapshot yaw during the common infected's alert pause and
turns the head towards the replicated aim, limited to 65 degrees either
side. The torso catches up on release. Cosmetic only, not a change to
hit detection or the network protocol. See `common_head_snap.py`.

`om_survival_common_run_clock 1` (client experiment, default 0) samples
the three feral sprint loops at the interpolated snapshot time used for
movement, instead of letting a Ghoul clock correction rewind a running
pose. For these loops the client crossfade starts no later than the
replicated Play time, even if the first bounds query happens much later.
The phase offset is not part of that timestamp. The shared clock, server
movement, animation notes and melee timing are unchanged. Test the first
wave with `common_run_clock.py`, `common_arm_cycle.py` and `om_botdebug 6`.
A missed render frame can still
leave a gap in both position and pose; this does not generate extra frames.

`om_survival_common_low_step 1` (client experiment, default 0) shifts the
shoes of the low feral runner along the model's forward axis by up to three
units, blending into the shin. Only the fast `cch_r_n_pk_n` loop on near-flat
ground uses it. Landing and recovery follow the existing loop phase. No
change to the server, heel bolts, other gaits, melee or player collision.
Use `common_low_step.py` on a pair of side-view runs with `om_botdebug 6`.
It estimates longitudinal slide from low heel pairs and the measured shoe
vertex displacement, not from server feet alone. This is not a foot lock.

`om_survival_common_step_grip 1` (client, default 0) applies separate
left/right landing and toe-off curves to `std_raim_n_mrs_2` (gait 2) and
`cch_raim_fwd_mrs_2` (gait 3). The same flat-ground speed gate and three-unit
limit apply. It does not require or replace `om_survival_common_low_step`
for gait 1. No server movement, hit geometry or animation clock changes.
Run `common_step_grip.py OFF_LOG ON_LOG` in the northbound side view with
`om_botdebug 6` through t24.4. A sparse capture may miss a foot entirely.

`om_survival_common_bent_cadence 1` (experimental, default 0) changes
only the feral bent sprint loop `cch_raim_fwd_mrs_2` from speed index 1
to 0. The shorter cycle reduces forward heel drift at pursuit speed.
The low fallback, upright loop and swipe clock keep their rates. Test
`common_feral.py --bent-contact` with two feral runs (off/on), `om_botdebug 6`
and a side view of the straight yard. Sparse captures cannot prove contact.

`om_survival_common_rise_run 1` (preview, default 0) lets a grounded
common in pursuit resume its run as soon as PMove has cleared the crouch
and horizontal speed exceeds 180. It skips the stationary posture tail,
not the duck under the obstacle. Normal players, collision, steering and
attack timing are unchanged. Compare paired runs with `common_rise.py`.

`om_survival_common_vocals 1` (default 0, before map load, requires
`om_survival_common_voice 1`) selects an optional synthesized bank for idle,
alarm/rally, pursuit, melee windup and death. Generate it with
`/usr/bin/python3 tools/infected_voices.py <staging-base>` on server and clients.
If any file is absent on the server the entire map uses the stock voice set.
Each slot keeps one timbre. From alert through the first 1.5 s of the call,
nearby bots suppress new incidental voices, not impacts or death sounds.
Windup efforts share the local chorus limiter;
they do not trigger damage, draw random numbers or alert nearby bots.

`om_survival_common_pack_voices 1` (default 0, before map load, requires the
two voice switches above) uses a per-life voice instead of slot modulo three.
Run `/usr/bin/python3 tools/infected_voices.py --pack <staging-base>` on server
and clients for the extra `sound/infected/pack` bank. If incomplete on the
server, try the three basic voices, then the stock fallback. A private random
stream picks among the least used of twelve voices at spawn. Two effort takes
alternate only after windups pass the chorus gate. Final breaths have lower
peaks. When more than two start within 1200 units on the same server tick,
each plays at 2 / local count gain. No change to hearing, cry timing or attack
cadence. Check `game/src/bots/test/common_pack_voices.py` with OpenAL captures.

`om_survival_common_reactions 1` (server, default 0, before map load; requires
`om_survival_common_voice 1` and `om_survival_common_vocals 1`) selects an
optional sampled voice bank instead of the synthesized voices. Audio:
[Zombie Pack v1 by Cyber Apps](https://cyberofficial.itch.io/sfx-pack).
Run `/usr/bin/python3 tools/zombie_sfx.py sfx-pack-zombie_sfx.zip <staging-base>`
with ffmpeg and provide `sound/infected/react/` including credits on server
and clients. A missing server clip restores the previous bank selection.
The same runner rotates takes within one register. Hearing a step or a shot
uses a warning rather than the sight/rally scream. Existing pack answers
(`om_survival_common_answers 1`) get their own short calls. A surviving HP
drop can interrupt an effort, never the caller's protected shriek. Space
wounds by eight ticks per actor and two locally, in place of human G3 lines.
Only damaging claw hits add a short body sound. Death remains positioned.
No changes to AI perception or damage. See `game/src/bots/test/common_reactions.py`.

`om_survival_common_claws 1` (client, default 0, requires feral gait and
run_clock) drives a single right (MSLASH) or left (TKNIFE) rake from the
interpolated snapshot clock. The striking arm extends by 80 ms, holds through
120 ms and drops by 350 ms. Both arms follow the moving shoulders. This does
not choose the attack, change server hits or replace the clip's footwork.
Compare `CI_CLAW` with `game/src/bots/test/common_claws.py` at botdebug 6.

`om_survival_common_coil 1` (client, default 0, requires claws) carries the
upper body forward, down and toward the striking hand. The shoulder peaks at
80–120 ms and unloads by 240 ms, before the shorter clip ends. With gaze
enabled the neck tracks from the displaced pivot with up to 14 degrees of
extra upward travel during the lunge. No root motion, collision, damage or
network changes. Compare rendered doorway runs with `om_botdebug 6`, gaze
and claws enabled in both: `game/src/bots/test/common_coil.py OFF.log ON.log`.

`om_survival_common_strike_clock 1` (client, default 0, requires claws and
run_clock) samples the forward one-shot MSLASH and TKNIFE base poses on the
same interpolated snapshot clock as the striking arm. This prevents a render
clock correction from rewinding the body mid-swing. No new clip, root motion,
server damage or changes to sprint timing. Compare independent `om_botdebug 6`
doorway runs with `game/src/bots/test/common_strike_clock.py A.log B.log`.

`om_survival_common_push_off 1` (client, default 0, requires run_clock)
caps the outgoing claw blend during the first 100 ms of interpolated
travel into a forward sprint. Apply the cap before the ground bolt transform
for both mesh and shadow. No change to the alert launch, server movement,
hit timing or network format. Check the missed strike in the nycctf1 yard
with `game/src/bots/test/common_push_off.py stdout.log`.

`om_survival_common_cut_turn 1` (client, default 0, requires run_clock
and a replicated gaze target) turns a sprinter up to 45 degrees toward
actual flat-ground travel when it faces the prey more closely than the
steering direction. Blend adjacent snapshot corrections only; no changes
to server navigation, damage, attack clips or alert timing. See
`game/src/bots/test/common_cut_turn.py` for the nycctf1 wall pass.

`om_survival_common_pivot 1` (client, default 0) turns the runner earlier
in the first 100 ms sprint snapshot after a claw when facing reverses by
at least 120 degrees and level travel already points at the replicated
prey. Requires run_clock and push_off. With low_step (gait 1) or step_grip
(gaits 2/3), hold the lower foot back through the turn and release it as
the heels pass. Neither snapshot endpoint nor server movement changes.
Check `game/src/bots/test/common_pivot.py` on the nycctf1 courtyard route.

`om_survival_common_answers 1` (server, default 0, requires pack voices)
lets up to two newly recruited idle runners answer a shriek or rally with
their own short rush clips at 0.5–0.7 and 1.1–1.2 s. Only runners still
chasing can answer; different timbres are required. These voices can overlap
the lead cry but obey the local chorus limit. A played answer replaces that
runner's queued first rush. It does not broadcast noise, relay the call or
delay the attack. Test `game/src/bots/test/common_answers.py`
against the matching pack run with answers disabled.

`om_survival_common_near_answers 1` (server, default 0, requires answers)
prefers two distinct voices near the pursued survivor over the first two
eligible client slots. A small per-life timbre bias breaks close contests.
Only the two pending reply timers change; all listeners are recruited on
the call tick. No change to attenuation, voice gain, or the AI random stream.
Compare `game/src/bots/test/common_near_answers.py` on the upstairs defense
wave with `common_answers.py` for the small sight encounter. The new switch
is not required on the client.

`om_survival_common_gaze 1` (server, default 0, feral sprint) identifies the
current survivor in the high byte of the infected Ghoul player's skin number
during chase, attack and stagger. The low byte stays the player slot. Clients
aim the animated face at that survivor only with a current snapshot, limiting
yaw and pitch and releasing behind the back. The preceding alert head snap is
separate. This changes drawn vertices, not collision or damage zones. Test:
`game/src/bots/test/common_gaze.py`.

`om_survival_common_stagger_stride 1` (experimental, default 0; requires
`om_survival_common_mobile 1`) preserves the pursuit command if a wound
interrupts a swipe while the attack clip still owns the body. The two
stagger ticks still cancel a pending strike; the leg speed cap, climbing
and collision checks still apply. Test with `common_stagger.py` and `--fit`.
Known exception: `--crowd` (later shot) catches a runner pinned between
another infected and a jamb. Keep the feature off by default.

`om_survival_common_mobile 1` (experimental, default 0) lets common
infected keep their pursuit input during a swing and its recovery instead
of planting for the entire clip. Climbing, collision avoidance, the alert
freeze and hit timing are unchanged. Use `common_swipe.py --series --stride`
on the standard t20 move, then `--series --dodge` on the t12.5 move.

`om_survival_common_alt_swipe 1` (experimental, default 0; requires
`om_survival_common_windup 1`) adds a fallback only when both standing
and running swipes are unavailable. Use the overarm motion from
`std_tknife_n_k_a` with an empty hand, not a thrown weapon. At four
server ticks return to locomotion, or hunch (`cch_a_fwd_p_2`) while
planted until motion or the next swing. Do not truncate a replacement
hit reaction. This varies the stroke, not the anatomical striking hand.
Repeat the early-move wedge test with `common_swipe.py --dodge --alt-swipe`:
Princess (61) should alternate slash/overarm and recover without pistol
aim. The other three keep slash/running swipe. Compare `CI_POS`, `CI_HIT`
and `CI_MISS` to the same test with the switch off.

`om_survival_common_bypass 1` (experiment only, default 0, requires
`common_pack` and `common_tight` with the `om_survival_` prefix): a
stopped chaser screened by a stationary attacker on the same target
can search beside the front rank. Probe 48 units on the first axial
step, then a hull width plus one position quantum. Axial steps may
end at a client contact, not behind it. Keep the same search limits,
floor tests, movement commands, swipe obstruction and collision rules.
Do not enable in the preview: on nycctf1 this opens a fourth attack
angle but can send part of the pack upstairs again during the exit.
Check `common_rally.py --min-room-front 4 --no-reclimb --no-detours
--max-stall 4 --max-travel 20 --arrival-radius 256` on one continuous
run. Reaching the yard eventually does not rule out a wrong-floor loop.

### Common infected: single-file thresholds and stuck rear rank (opt-in)

`om_survival_common_gate 1` measures the usable width just inside a raised
step on a distant same-floor pursuit with pack navigation. When two hulls
cannot fit abreast, yield for one tick to a closer pursuing peer at the
entry. Recheck occupancy each tick. `om_survival_common_tail 1` allows a
stopped rear pursuer beyond 240 units without a remaining route to accept
more than 16 rather than 64 units of progress on an already swept partial
pack path. `om_survival_common_resample 1` retries an exhausted 48-unit
search on the aligned 32-unit grid once for same-floor pursuit, retaining
the original start and sharing the search budget. All three default to 0.
No change to spawn, movement physics or melee.

`om_survival_common_gate_clear 1` (default 0, requires `gate`) checks
the nearest eligible pursuer before yielding at a one-body step. If both
are stopped, the pursuer is behind us and its hull trace to the entry
hits us first, keep moving along the existing approach. This avoids
waiting for someone who cannot pass. No teleport, collision override
or extra path search. With `shamble` and `plant` enabled, repeat the
yard moves below; `--max-mutual-ticks` now includes a gate yield and a
reverse block on the same server tick.

`om_survival_common_course 1` (default 0; requires nav) keeps a routed
idle common infected's planned sidemove instead of adding the wave
shambler's sinusoidal steering. It does not set a target or force a
sighting. Free walking, ordinary wave zombies and chase are unaffected.
Check the four-bot sighting with `common_alert.py --plant` before the
first floor move; repeat the t52 yard test with course off and on.

`om_survival_common_weave_guard 1` (default 0) keeps the sway on safe
ground. With course off, a grounded idle common following a hull route
checks the projected sideways drift three ticks ahead. Skip the added
sway if the hull would lose support or enter a hazard and the straight
approach is walkable. No change to the path, chase, or player physics.
Check `common_base_room.py --lower --bridge` on `dm/gerctf1`.

`om_survival_common_long_march 1` (default 0; requires nav) lets an idle
common infected retain a complete base approach longer than its path buffer.
Only on overflow, collapse pairs of straight grid edges after a new supported
hull walk. Keep the first step, turns, search budget and capacity; reject a
route that still does not fit. No change to target selection or pursuit.
`common_base_room.py --march` on `dm/sudctf2` checks arrival at the foot of
the ramp, not the subsequent climb or contact with the survivor.

`om_survival_common_gallery 1` (server, default 0; inner room and long
march) checks for a climb when the route ends at an unsupported landing.
Require a ladder, clearance through the shaft and a supported exit. Follow
the approach and climb through normal movement; do not snap to the waypoint.
`common_base_room.py --gallery` checks the ascent and first hits on `dm/sudctf2`.

`om_survival_common_rejoin 1` (default 0; requires nav, pack and progress)
lets a grounded chase leader keep a shared level route instead of sampling
a new grid at a crowded corner. A reachable packmate route still wins.
The survivor must remain near the old goal, the leader must have closed
on its next cell and the remaining chain must stay on the same floor.
Check the next shortcut, the current step and, after substantial progress,
both legs of a missed turn with the full hull. No change to PMove, the
search budget or the idle approach. With fan, shamble, plant and gate_clear
on, repeat the yard moves below with `--no-reclimb --max-yard-cells 1024
--arrival-radius 256 --max-travel 20 --max-stall 4`. Count cells generated
by the search separately from the length of the resulting route.

`om_survival_common_gate_close 1` (default 0, requires gate and gate_clear)
lets a stopped follower more than two body widths to the side of a narrow
opening advance parallel to the sill while another pursuer enters. The
next body width must be unoccupied and supported. Check `CI_CLOSE` against
subsequent `CI_POS` samples, not just the absence of `CI_GATE` messages.

`om_survival_common_retry_grid 1` (default 0) starts a same-floor chase
replan on the fine grid if it produced the previous private route to the
same goal (within 32 units). This avoids repeating an expensive coarse
miss while a doorway is crowded. A borrowed route does not supply a grid
preference. Both attempts still share the original cell budget. Compare
the t58 exit with wrap enabled, retry_grid off/on, `--max-yard-cells 1024`
and `--min-room-front 4`. Check the number of cells in CI_NAV, not just
the path length, which can be identical in both runs.

On dm/nycctf1 use the 50-bot upper-room preview test, `om_botdebug 5`,
landing off and these additional `om_survival_common_` flags on: rally,
alert_ticks, windup, alt_swipe, wedge, refine, anticipate, wall_shoulder,
riser, split, partial, reserve, progress, tight, bypass, gate, tail and
resample. Move the survivor to the yard at t45/48/50/52/55/58. Add
`--max-gate-ticks 15 --max-mutual-ticks 15 --max-door-pair 1.5
--no-yard-misses --max-yard-path 64 --min-surround 5` to the combined
`common_rally.py` room/exit check. The t50 stop drops from 4.2 to 3.9 s,
but the last arrival takes 16.0 instead of 12.4 s. Keep opt-in: with
landing enabled only three of the required four attack upstairs.

## Zombie Survive wave bots (2026-12-18; survival mode, om_survival_zombie_bots 1)

Wave zombies are **bot clients** (`Bot_SurvivalZombieSpawn`), not monster
entities.  They run the stock bot pipeline (`Bot_Think`): waypoint march with
doors, jumps, ladders, corner recovery and sidesteps; `EnemyUpdate` acquires a
visible survivor (no facing cone for zombies, 1600u sense range, never other
bots); the fight code swings the knife — bare-handed, the weapon model is
never bolted on (`SF_SURVIVAL_ZOMBIE` skips `SetRightHand`, the stab anim
reads as a claw swipe); last-sighting chase and noise hunting are unchanged.
With no enemy they shamble at walk speed (~145 u/s) and sprint only at prey.
The only mode-specific glue: with no enemy, `dest_wp` is armed to the
survivor-base waypoint (`Bot_WaypointSurvivalBaseNode`), and item goals are
skipped (the knife is the whole kit).  Zombies are the blue side
(`resp.team = 1`, re-forced after `GM_UserinfoChanged` which pulls every
survival client to the red survivor side — without the re-force the horde is
a teammate of its prey and never attacks); survivors stay red.  A dead zombie
never respawns (see below).  Survivor scans skip `pers.isbot`, and
living-zombie scans cover the client range (not only monster slots).

Waves: sizes double every wave (initial × 2^n, cap 64), the spawner fills
every free client slot back to back (0.5s pacing), `om_survival_spawn_limit`
default is 0 = no match cap.  Zombies are mobs: their playerskin configstring
is empty (`PlayerInfoConfigstring` gates on the flag), so no scoreboard row
and no overhead name/team label.  The HUD shows wave and zombies left
(`CS_SURVIVAL_WAVE` 3551, drawn top-centre).  Voice: a snarl on acquiring
prey (`enemy/ra1|sk1/*/Wake*.wav`), low grunts while shambling, a death
scream from the `Enemy/Dth/*` families.

Zombie horde rules on top of the stock pipeline (all gated on
`survival_zombie`): zombies never damage or retaliate against each other
(`G_Damage` guard plus `Bot_Damaged` guard — team damage in this mode is
MOD_FRIENDLY_FIRE at full strength, one stray swing used to cascade into a
knife fight inside the horde); a knife is swung only within 96u (they used to
slash air from half a map away); prey on a ledge above (>40u) is hunted to a
node on the prey's floor, never direct-chased into the wall under it (the
BodyBlocked gate flip-flopped there), prey below is charged directly off the
ledge (L4D drop); the wall-wedge escape fires after 0.6s instead of 1.2s, a
jumpable curb is hopped at full run at once and never side-shuffled (the
sidestep loop read as running circles at the curb); at an empty base the
horde mills around the anchor in short hops after 10 s of calm instead of
orbiting one node or roaming back across the map; a zombie with no prey and
no progress for 15 s is lifted onto the assault route near the base (one
straggler never stalls a wave).

Common-infected presentation (4 states, verified against `playmoves.gsq` —
the actual sequence inventory of the player models): idle is the hunched
`cch_a_fwd_p_2`, the walk is `std_ashuffle_n_p_a` (the shuffle), the charge
is `std_trun_n_a_n` (weaponless tactical run), the attack is the G3 melee
slash `std_mslash_n_kp_n`; the run button is dropped while shambling (the
anim lists key off the button, not the speed — without it the shamble played
the run cycle at 145 u/s).  Hands are bare (`SF_SURVIVAL_ZOMBIE` skips the
right-hand weapon bolt-on).

Death and corpses: a wave zombie never respawns (`respawn()` is gated out for
`SF_SURVIVAL_ZOMBIE` — the attack latch and dmflags 0x200 used to respawn the
body within a second, which is why corpses "vanished instantly" and a
"fresh" zombie appeared on a random match spawn, sometimes the survivors'
base).  On death the reaper immediately moves the ghoul into a body-queue
corpse (`CopyToBodyQue`, match-long lifetime for zombies, stock 10s), the
dead client stops thinking entirely (before this the corpse kept running
`Bot_Think` and slid across the floor), and the client is removed immediately
(a dead client lingering connected for 4s destabilized the pmove trace —
flaky SIGSEGV in SVPM_Trace/Manage; fixed by removing at death).  The body
queue stays at the stock 8 slots: larger queues (16/32/48) crashed
intermittently; eight most-recent corpses stay visible and the oldest
recycle.

The defense-zone pad and the base-breach defeat were retired (owner call
2026-12-19): no HUD text, no configstring, no projection, and a zombie
standing on the base no longer ends the match — the only defeat is every
survivor dead.  `om_survival_zombie_bots 0` restores the monster-entity wave
path (kept for comparison and for the test cvars).

Verified dynamically on dm/nycctf1: bot wave marches the graph (stairs
included) across the whole map, an 8-bot wave with slot rotation, a
chase at full run (std_raim anims) ending in knife kills + ALL SURVIVORS ARE
DOWN + ZOMBIE WINS, wave 1 -> wave 2 progression after a clear, zero
zombie-on-zombie kills in a stair pileup, and a platform-camping survivor
hunted via the stairs route (dest flips to the platform-floor node, the
zombie walks the west stairs around the whole map).  New test cvar:
`om_survival_test_player_spot "x y z yaw"` (place the survivor on the assault
route from a listen server).

Later horde additions (2026-12-20): L4D wall climb — a wall 48-128u high with
a walkable lip is scaled (`ClimbableWall`; the zombie plays
`std_xladder_up_a_a` at the wall and pops onto the checked lip, cvar
`om_survival_climb` default 1); leg shots slow the charge for 6 s (a hit
below origin+14 clamps the drive to 80 u/s — the limp pain anim is stock);
headshots work through the stock G3 zone system (`GZ_HEAD_*`,
`stat_headshots`); a turret/trap that damages a zombie becomes its target
(`survival_prop`, grudge 20 s — approached and clawed down; deployables are
not clients so `Bot_Damaged` used to ignore them).  Stability hardening:
`Info_RemoveKey` now uses memmove (the overlapping strcpy was UB in the
userinfo path — caught by ASan), and the weapon attack accessors clamp
out-of-range ids instead of reading past the table.

Sentry and shop (2026-12-20): between waves the base flag shows a flat
blinking green ground ring (radius 160u, TE boxes, 0.5s pulse); the wave
pause is 60s (`om_survival_wave_pause`), and all living survivors standing in
the ring for 10s start the next wave at once.  The sentry gun is an equipment
item (`IT_TURRET`, bought duck+use in the ring, deployed with the equipment
use key): it hunts only the horde, carries a 200-round 9mm pool, beeps when
empty, and is reloaded by hand at the gun (use = +50 from the player's 9mm
stock).  Horde presentation: the charge is the looping run-swipe
`std_rswipe_n_k_n`, attacks alternate `std_mslash`/`std_mswipe`, a leg-shot
zombie visibly limps (`std_plimp`), chasers roar every 2.5-4s and wounded
ones gurgle.  While a full-body action plays (swing, pain, climb) the feet
plant — a zombie never glides through an animation (the drive clamps to 0
while the attack/pain sequence holds).
