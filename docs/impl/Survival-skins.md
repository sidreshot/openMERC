# Common infected: optional Ghoul skins

Zombie Survive Preview sets `om_survival_common_skins 1` before loading the map. The module default remains `0`. For a manual start, set it alongside `om_survival_common_infected 1` **before loading a map**. For the original roster, set `om_survival_common_skins 0` and reload the map without re-running Preview. Keep the game module and `zz_openmerc.pak` together; every rendering client needs the art. No change to the player menu, roster or saved settings. An explicit `om_survival_test_skin` takes precedence. Missing files on the server keep the ordinary roster for the map.

`omzi1`–`omzi6` reuse `meso_player`, its part switches, animations and hit zones. These are skins, not six new meshes. Faces and sleeves use mirrored UVs. Each client slot gets a stable outfit, so a small first wave need not show all six. The optional records follow the public list and are not userinfo choices. Do not prebuild extra temporary bodies: random head-cap selection affects the wave. The base actor still determines voice and whether face updates run. `custom/` is part of each Ghoul skin name; the files live in `ghoul/custom/`. Each set has arm and body atlases, head and four face states (normal, blink, pain, dead).

## Art sources

The portraits and garment references were generated locally with [Z-Image-Turbo](https://huggingface.co/Tongyi-MAI/Z-Image-Turbo). Each face was fitted to the shared Ghoul UVs at the brow, eyes, nose and jaw, with matching scalp edges and four expression maps. Clothing panels, sleeves and waist were fitted separately. The runtime uses only the baked RGB textures, not the generator or the reference images. No original game textures are included. By slot:

1. Road worker — orange canvas, reflective sleeves and cargo trousers.
2. Bearded man — red plaid flannel and worn jeans.
3. Office worker — stained white shirt, dark tie and dress trousers.
4. Veteran — olive field jacket, khakis and boots.
5. Biker — black leather and a burgundy shirt.
6. Denim jacket — bloodstained undershirt and faded jeans.

## Regression

Run `game/src/bots/test/common_skins.py OFF.log ON.log` as described in its header. Check the six actors on screen as well: a valid Ghoul handle alone cannot detect a fallback material. Inspect the run, swing, wound, collapse and the settled bodies, including a separate live-fire pass with `om_shotdebug 1` and `g3_debug 1`.
