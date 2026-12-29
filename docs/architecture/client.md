# Native game client

The client is written in C17 and uses only the platform, world, physics, session
and update interfaces in `include/og/`. Single-player and multiplayer use the
same session and simulation.

## Building and running

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/opengame
```

The test rules are in `tests/client.cmake`; include that file from the combined
test build. Benchmarks are defined in `benchmarks/CMakeLists.txt`.

```sh
./build/opengame --help
./build/opengame --data-dir ./game-data --create Meadow --seed 42
./build/opengame --data-dir ./game-data --load Meadow
./build/opengame --data-dir ./game-data --headless --load Meadow --screenshot view.bmp
./build/opengame --data-dir ./game-data --dedicated --load Meadow --port 27840 --print-invite
./build/opengame --data-dir ./guest-data --join INVITATION
./build/opengame --data-dir ./guest-data --join-public 192.168.1.20:27840
./build/opengame --relay-server --port 27840 --relay-clients 64 --relay-bandwidth 8192
```

Arguments are parsed strictly. Unknown, duplicate, conflicting and out-of-range
arguments exit with status 2. `--headless` runs without a window or audio;
`--dedicated` also hosts the selected world. `--frames` and `--seconds` bound a
run. Ctrl+C or SIGTERM requests a save and exit.

Identity backup and restore read the passphrase from standard input:

```sh
opengame --data-dir ./game-data --identity-backup ./player.ogidentity
opengame --data-dir ./restored-data --identity-restore ./player.ogidentity
```

Restoring over an existing identity requires `--force`.

## Controls

The main menu's **Play** button creates a city automatically. **Continue** opens
the most recently played world.

| Action | Default |
| --- | --- |
| Walk / accelerate, brake and reverse | W, A, S, D |
| Look | Mouse |
| Jump / car handbrake | Space |
| Sprint | Shift |
| Talk, shop, deliver, rest / car horn | E |
| Enter / exit car | F |
| Previous / next radio station, in a car | Q / R |
| Switch third-person / first-person camera | V |
| City map | M |
| Phone | Tab or P |
| Chat | T or Enter |
| Diagnostics | F3 |
| Save | F5 |
| Return to starting point | H |
| Fullscreen | F11 |
| Pause | Escape |

Movement, interaction, vehicle, radio, chat and other main controls can be changed
in Settings > Controls. Menus support mouse, arrow keys, Tab, Enter and Escape.

Settings > Audio and interface has separate volumes for effects, music and ambient
sound. The radio, music and sounds are described in [sound](sound.md).

### Controllers

Controllers can be connected at any time and need no setup. These are the names on
an Xbox controller. PlayStation and Nintendo controllers use the buttons in the
same places, and the game shows the names that are printed on them.

| Action | Controller |
| --- | --- |
| Walk / steer | Left stick |
| Accelerate / brake and reverse | Right trigger / left trigger |
| Look | Right stick |
| Jump / car handbrake | A |
| Sprint | Press the left stick |
| Talk, shop, deliver, rest / car horn | X |
| Enter / exit car | Y |
| Previous / next radio station, in a car | D-pad left / D-pad right |
| Start / stop building | Right shoulder button |
| Choose blocks, craft | Left shoulder button |
| Place or use / break or collect | Right trigger / left trigger |
| Previous / next block, while building | D-pad left / D-pad right |
| Rotate / undo / pick block, while building | B / X / Y |
| Fly up / down, while building in creative mode | A / press the left stick |
| Switch camera | Press the right stick |
| City map / pause | View / Menu |
| Phone / chat | D-pad up / D-pad down |

`app_controller` in `src/gameplay/pad.c` reads the controller once per frame, before
the game looks at its input. `cl_pad_update` in `src/input/controller.c` then
presses the keys from the settings and fills in the sticks and triggers as numbers.
Menus, text fields and new features that use these keys therefore work without code
of their own.

- A button that is down while the screen changes is ignored until it is released.
- In a text field, A opens a keyboard on the screen. On the map, the left stick
  moves a pointer.
- Hints show the buttons while the controller is in use, and the keys as soon as
  the keyboard or mouse is used again.
- If the controller in use is disconnected during play, the game pauses.
- Settings has the speed of looking and vibration. Inverted look applies to both
  the mouse and the controller.

## City life

Each world contains a continuous city of 64 blocks, 640 meters across, surrounded
by countryside. The city has four-lane streets with parking lanes, sidewalks,
apartments, offices, shops, cafes, restaurants and parks. Businesses and some
apartment lobbies can be entered through their open doors.

Players start with $150. Enter a business and talk to its shopkeeper to buy food,
coffee or flowers. Food and coffee restore energy; flowers can be given to
pedestrians. Complete deliveries to earn money. Accept deliveries from the phone,
shopkeepers or pedestrians, then follow the yellow marker to the destination.
Resting in an apartment lobby restores energy.

The phone contains the map, contacts and chat, activities and belongings. Click
the full map to set a waypoint. A full day and night cycle lasts 48 minutes.

Up to 32 pedestrians and 16 traffic cars are simulated near each client. These
ambient characters are local to each client; player characters and player-driven
cars are replicated.

## Rendering

The functions `cl_renderer_*` in `include/og/client.h` draw with OpenGL 3.3 or with
the processor. `cl_renderer_attach_window` chooses OpenGL; if it fails, everything
continues with the processor. **Use the graphics card** in the settings changes
between them while the game runs. If the graphics card fails later, the game changes
to the processor by itself.

In both cases the processor draws the interface into `pixels`, at the full resolution
of the window. All positions are relative to the camera, so they stay exact far away
from the center of the world.

### With OpenGL

`gl_render.c` collects what the game draws in a frame and then goes through these steps:

1. **The view from above.** It shows what lies under a roof: no rain falls there, and it
   is darker. It is only drawn again when chunks were loaded or the player has moved on.
2. **Shadows** of the sun or the moon, in up to three pictures from fine to coarse, and
   of the nearest street lamps.
3. **The mirrored world** that water reflects, only while water can be seen.
4. **The world** from near to far, then the distant landscape and the sky.
5. **Water, previews** of what would be built, rain or snow, and lightning.
6. **The finish:** darker corners, the glow of bright places, sunbeams, colors, and
   smooth edges.
7. **The interface** on top.

| File | Contents |
| --- | --- |
| `gl_render.c` | The order above, quality, weather, and time of day |
| `gl_shaders.c` | The programs that run on the graphics card |
| `gl_mesh.c` | Meshes in the memory of the graphics card, and the lamps in them |
| `gl_textures.c` | All surfaces, computed by several threads when the renderer starts |
| `gl_landscape.c` | Hills, sea, and cities beyond the loaded chunks |
| `gl_loader.c`, `gl_procs.h` | The functions of OpenGL, taken from the system |

The table `qualities` lists what **Graphics quality** changes. With **Dynamic
resolution**, the 3D picture becomes smaller when the graphics card needs more time than
60 frames per second allow. If it is far too slow even then, the game lowers the quality
once and says so. OpenGL that runs on the processor is not used, because the game's own
renderer is faster there.

To look at a scene without playing or touching your worlds, use for example:

```text
opengame --data-dir pictures --create Test --seed 7 --preview street --weather rain --screenshot street.ppm
```

### With the processor

The software renderer clips triangles against the near, far and side planes, tests
depth using reciprocal camera depth, and culls back faces and chunks outside the view
frustum. It applies distance fog, directional lighting, generated textures and
translucent water. The 3D image is scaled to the window before the interface is drawn.

## Streaming

Chunks are requested nearest first through `og_session_terrain`. Nearby chunks
fall back to local deterministic generation after 150 ms; other chunks fall back
after 750 ms. Screenshot mode generates all required chunks immediately if the
session has no result. Chunk meshes are cached and rebuilt only when relevant
world edits or assets change. Chunks outside the render distance are unloaded.

City buildings, furniture and street furniture use collision boxes derived from
the same deterministic city layout used for rendering. Countryside tree trunks
and rocks use `og_object_boxes`. Foliage and decorative details do not add
collision.

## Data directory

The default data directory comes from `og_data_dir`; `--data-dir` overrides it.

```text
<data>/settings.cfg          persisted user settings
<data>/identity.key          local player identity
<data>/worlds/<id>/          local worlds
<data>/replicas/<id>/        joined multiplayer replicas
<data>/backups/              exported backups
<data>/cache/assets-v1/      generated asset cache
<data>/install/              default managed update installation
<data>/live/                 user hot-reload overrides
```

## Hot reloading

Every second, the client checks these sources, in increasing priority:

1. Built-in procedural assets, loaded from the generated cache when available.
2. The active managed release, as resolved by `og_update_active_release`:
   - `<release>/assets/` for assets and localization;
   - `<release>/config/client.cfg` for configuration.
3. `<data>/live/` for user overrides:
   - asset files listed below;
   - `client.cfg`;
   - `locale-en.txt`, `locale-es.txt`, or `locale-fr.txt`.

`<data>/settings.cfg` is also watched. At startup, managed defaults are loaded
first, then user settings, then live overrides. During play, a changed file is
applied when detected. Removing an asset override restores the lower-priority
asset. Removing a configuration file retains the current settings.

An invalid `client.cfg` is rejected as a whole. In `settings.cfg`, only the lines
that this version cannot use are skipped, because a newer version may have saved
the file before a rollback.

Managed release content is enabled when a managed installation is detected or
when `--install-dir` is specified. Managed files are verified against their
signed manifest before they are applied.

Generate editable examples with:

```sh
opengame --data-dir ./game-data --export-assets ./game-data/live
```

Asset files:

- `materials.ogmat`
- `canopy.ogmesh`, `grass.ogmesh`, `flower.ogmesh`, `vehicle.ogmesh`
- `step.ogsnd`, `jump.ogsnd`, `land.ogsnd`, `place.ogsnd`, `collect.ogsnd`,
  `dig.ogsnd`, `click.ogsnd`, `ambient.ogsnd`, `error.ogsnd`, `crash.ogsnd`,
  `door.ogsnd`

An invalid override is rejected and the previous asset remains active. Only
data is hot-reloaded; executable updates require a restart.

Localization files contain `English text=translation` lines.

## Asset format

All fields are little-endian. The 52-byte header contains:

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 4 | `OGCA` |
| 4 | 2 | Format version, currently 1 |
| 6 | 1 | Type: 1 mesh, 2 materials, 3 sound |
| 7 | 1 | Flags: bit 0 indicates compression |
| 8 | 4 | Content version |
| 12 | 4 | Uncompressed payload length |
| 16 | 4 | Stored payload length |
| 20 | 32 | BLAKE2b-256 hash of uncompressed payload |

The payload is limited to 4 MiB.

- Mesh: uint32 vertex count, uint32 triangle count; vertices are three int16
  coordinates in units of 1/64 meter; triangles are three uint16 indices followed
  by material, shade, tint and flags bytes.
- Materials: material count, texture size, then for each material a uint32 RGB
  color, opacity byte and 16-by-16 RGB texture.
- Sound: uint32 sample rate, uint32 sample count, then signed 16-bit mono samples.

## Updates and managed launching

Opening the game brings it up to date first. `app_launch_update` checks for a
newer release, downloads and installs it, and the managed launch described below
then starts it. A small window shows the progress of a download, or of a check
that takes longer than two seconds. The version that is already there starts
instead if:

- the check takes longer than 8 seconds
- a download makes no progress for 8 seconds or takes longer than 60 seconds
- the release fails verification or cannot be installed
- the player presses Escape, Enter or Space

An unfinished download continues in the background. The default download limit
applies only there, to keep play smooth. A limit that the player changed always
applies.

This step is skipped when automatic checks or downloads are turned off, and with
`--no-updates`, `--no-relaunch`, `--headless`, `--screenshot` or
`--managed-child`.

While the game runs, each loop calls `og_update_poll`, which schedules periodic
checks with the updater's jitter and backoff. An update found this way is
installed at the main menu, or the next time the game is opened. The Updates menu
provides manual checks. When a multiplayer session reports incompatibility, the
client requests a forced update check. A subsequent connection attempt after an
incompatibility also checks first.

The trusted update key is compiled in as `OG_UPDATE_PUBLIC_KEY` or, for the
public desktop downloads, `OG_DESKTOP_UPDATE_PUBLIC_KEY`. Configuration files
cannot replace this key.

The managed installation defaults to `<data>/install` and can be changed with
`--install-dir`. The client also inspects parent directories of its executable
to recognize a custom managed installation.

- If the executable is inside a managed installation and differs from the active
  verified executable, it launches the active executable with the original
  arguments and `--managed-child <install-dir>`.
- A process launched with `--managed-child` never forwards again.
- `--no-relaunch` disables forwarding.
- A standalone executable forwards to `<data>/install` when that installation
  holds a release at least as new as the executable, or a rollback from one.
  Otherwise it runs directly.
- If forwarding fails, the current executable continues.
- The downloaded copy never changes. It stays on its original version and starts
  the newest installed one. An installed version can also be opened directly, for
  example from a Dock or taskbar shortcut.
- Restarting from the Updates menu saves and closes the world, then launches the
  active version and reopens the local world or rejoins the multiplayer world.

## Peer-to-peer updates

`src/gameplay/peer_updates.c` connects each session to the updater through
`include/og/session_updates.h`. Serving returns only chunks provided by
`og_update_get_chunk`. Both peers must enable peer update sharing. The bridge is
detached before the session or updater is destroyed. An alternative adapter can
be registered with `cl_peer_bridge_register`.

## Playing over the internet

Hosting asks the router to let friends in unless the setting "Let friends join over
the internet" is off or hosting is limited to this computer. The multiplayer menu
shows the result, but not the address, so that streams and screenshots do not
reveal it. A host without a window writes the same text to the terminal. "Create
invitation" and `--print-invite` wait up to eight seconds for the router, so that the
invitation contains the way through it.

The setting also applies to a player who takes over a world: that game then asks its
own router.

Players who forward the port themselves enter their internet address in the
network settings or with `--internet-address`. When hosting, the game then leaves the
router alone. See [the network protocol](../protocols/network.md#reaching-a-host-over-the-internet).

## Resource limits and diagnostics

The RAM setting limits tracked engine allocations. Streaming pauses before
memory is exhausted, preserving the last eighth of that budget. Disk usage is
accounted across saved worlds, replicas, backups and asset cache when opening a
world. Contribution settings are passed to the session, and computing, storage,
relaying and peer updates are disabled by default.

Diagnostics show the time that the graphics card needs for a frame, and in detail its
name and the size of the 3D picture. OpenGL does not tell how much video memory is used.

## Limitations

- The software renderer is single-threaded and has no occlusion culling or terrain
  level-of-detail system.
- Beyond the loaded chunks, forests are a pattern on the ground, not single trees.
- Vegetation and other decorative geometry may differ from collision geometry.
- The built-in bitmap font folds accented Latin characters to base letters;
  other scripts are displayed as question marks.
- Ambient pedestrians and traffic are simulated locally and are not shared between players.
- Each player retains one moved car; taking a different car returns the previous one to its original parking space.
