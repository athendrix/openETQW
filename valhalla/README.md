# openETQW on Valhalla

This folder builds openETQW, engine and game together, as one WebAssembly module for
Valhalla, a runtime for WebAssembly game ROMs. The
result is an *engine* ROM: it holds no game data. You bind your own copy of Enemy
Territory: QUAKE Wars 1.5 to it and get a `.hall` file for yourself. **Never share that
file**: it contains the retail game.

## State

| Part | State |
| --- | --- |
| Engine and game in one module, start-up, files, saves | works as far as it can without retail data |
| Renderer on WebGPU: 2D, lit surfaces, stencil shadows | checked by `test_render.sh` |
| Start-up and main menu with the retail game | reported working |
| Menu text, the player's name from Valhalla | checked by `test_render.sh`, not yet seen with the retail game |
| A map, terrain, effects, sound | built, **not yet run with the retail game** |
| Map loading | tells Valhalla that it is loading, so it has minutes, not 10 seconds; checked with a long test frame, not yet with the retail game |
| Server and client halves, for Valhalla's lobbies | packets, settings and names checked by `test_session.sh`; the server reads the bound game; **no match with the retail game yet** |
| Vibration, gyro, camera settings, on-screen keyboard | built, **not yet tried with a gamepad** |
| Ray tracing, intro movies in Bink, Discord | left out |

## Building

You need:
- this repository and openETQW-game, on the same branch, in folders next to each other;
- a Valhalla checkout beside them, and its `valhalla` command;
- wasi-sdk 33 or newer, unpacked in `/opt/wasi-sdk` or `../deps/`;
- CMake, Ninja, Python 3, curl, `glslangValidator`, and the OpenGL and Vulkan headers
  (Debian and Ubuntu: `glslang-tools libgl-dev libvulkan-dev`).

`OPENETQW_GAME_REPO`, `VALHALLA` and `WASI_SDK` name other places.

```bash
valhalla/build.sh openetqw_client
```

```bash
valhalla/pack.sh openetqw.hall
```

Then bind the game. The folder is the one that holds `base/` with the `.pk4` files, and it
needs at least one file beside `base/`: Valhalla skips a folder that is alone at the top.
A `valhalla.txt` there does it. The words in it are added to the command line, for example
`+set com_showFPS 1`; it may be empty.

```bash
touch /path/to/etqw/valhalla.txt
```

A map that loads too slowly from the menu can be loaded at start-up instead, with this in
`valhalla.txt`:

```
+set bot_minClients 8 +spawnServer valley
```

```bash
valhalla bind openetqw.hall /path/to/etqw --name "Enemy Territory: QUAKE Wars" -o etqw.hall
```

Or make a converter rune, which holds the engine and does this by itself: pick the game's folder
(or an archive of it) in the launcher, or give it to `valhalla convert`. It looks for
`pak000.pk4`, leaves out native programs, and gives the game the id the names here would, so saves
stay. `--session` after `--converter` makes the one for matches (below).

```sh
valhalla/pack.sh --converter etqw-installer.rune
valhalla convert etqw-installer.rune /path/to/etqw -o etqw.hall
```

## Testing

`test_render.sh` needs no retail data. It makes a small map and textures, draws them for a
few frames, and checks the picture (`check_render.py`). A software Vulkan driver is enough.

```bash
VALHALLA_CLI=/path/to/valhalla valhalla/test_render.sh
```

**Shadows are an open question.** The test sets `r_vkShadowFlipFaces 1`; without it the
test box casts no shadow, and native Vulkan draws the same shadowless picture. Whether the
retail models need it too has to be seen in the game: compare a map with
`+set r_vkShadowFlipFaces 1` in `valhalla.txt` and without. On the desktop also set
`r_rayTracing 0`, since ray-traced shadows don't use these volumes.

`test_session.sh` needs no retail data either. It runs both halves with two players and sends
packets from each to the server and back:

```bash
valhalla/build.sh openetqw_session_server openetqw_session_client
```

```bash
VALHALLA_CLI=/path/to/valhalla valhalla/test_session.sh
```

`openetqw_ded` with `rom-headless/` is the dedicated server's code without a picture, for
testing start-up.

## Two halves

The aim is a ROM of two modules (`rom-session/`): `openetqw_session_server`, the game's logic
without picture, sound or input, which runs on the host's device; and
`openetqw_session_client`, one per player. Valhalla's lobby then brings the players together
and shows the match's settings, alone or with others, and the server browser is not needed.

- The server half is the dedicated server's code; the engine's packets reach it through
  Valhalla (`vh_session.cpp`, `vh_packets.h`), so the game's own network code is unchanged.
- The server starts the engine and the game module, up to the first retail file it needs.
- The server reads the bound game (`server_reads = "rom"`) and loads the map as it starts. A
  `+spawnServer` in `valhalla.txt` is ignored: the lobby picks the map.
- Loading holds a half still for up to minutes, so both wait 360 seconds for each other; who
  left is known from Valhalla at once (`DropAbsentClients`).
- **Who runs the match:** whoever Valhalla gives rank 2 or more (`player_rank`; the owner of the
  hosting device has 4) may use the game's admin commands and menu for the match: change or restart the
  map, start, shuffle, bots, time limit, team damage and balance. There are no admin passwords, kicks or bans
  in a session, also not by vote or complaints: that is Valhalla's. On a relay nobody has a
  rank, so there the map changes by vote or in the lobby.
- **Still open:** when the server loads the next map, or a player on another device takes long
  to load, Valhalla itself may lose the connection.
- The lobby's settings (map, mode, time limit, team damage, bots, their difficulty) are in
  `rom-session/manifest.toml` and `vh_match.h`; `test_session.sh` checks that they reach the
  server. A match starts as soon as someone has joined. Campaigns are not among the modes yet.
- The client joins the server by itself, and again if it is dropped (`JoinSession`). Until
  there is a map it shows the splash screen instead of the main menu.

Pack it with `--session`, then bind the game to it as above, under another name:

```bash
valhalla/pack.sh --session openetqw-match.hall
```

`openetqw_client`, the single module that `pack.sh` packs without `--session`, stays the main
build until matches are known to work.

## Gamepad and player settings

- **Vibration**: shots, damage, hard landings, death, damage to your vehicle, and explosions near
  you. `in_gamepadRumble` is its strength, 0 to 1; Valhalla's own setting applies on top.
- **Gyro aiming**: off by default. `+set in_gamepadGyro 1` turns it on, and
  `+set in_gyro_zoomedOnly 1` limits it to aiming down sights.
- **Camera**: Valhalla's Settings > Camera (mouse and stick speed, inverted look, field of
  view) set the game's own settings. A later change in the game's menus stays until the one in
  Valhalla changes. The game limits its field of view, to about 106 to 125 degrees on a 16:9
  screen, so narrower settings give 106.
- **Text boxes** open Valhalla's keyboard if the last button pressed was the gamepad's.

## How it works

- `src/sys/valhalla/` is the platform layer; `vh_public.h` lists its files.
- `vh_vulkan.cpp` gives the Vulkan renderer the part of Vulkan it uses, on WebGPU.
- `build_shaders.py` compiles `base/vkprogs` ahead of time: a ROM can't run the compiler.
- `isolate_game.py` renames the game module's symbols, so that its idLib and the engine's
  stay apart as they do in two dynamic libraries.
- There is one thread. Work that has its own thread on the desktop runs in steps between
  frames.
