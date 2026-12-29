# Initial verification

The initial implementation was built on Windows x86-64 with Clang 23.1.8 and CMake, with compiler warnings treated as errors. All eight CTest tests passed in the Release build. The complete game also cross-compiled and linked for Linux x86-64. Linux and macOS were not executed in this environment.

A graphical Windows session verified creating a world, moving, jumping, collecting resources, placing and removing blocks, saving, loading, changing settings, hosting, and exiting. Two separate headless processes connected using an invitation, and the remaining player became coordinator after the host exited.

## Compatibility verification

`test_compat` covers network separation between official and fork networks,
rejection of unsigned, forged, insecure, revoked, and incompatible releases,
play between different release versions, security policy forwarding,
coordinated upgrades, host migration across a restart, save conversion for
rollback, and selection among installed releases. Two separate processes of a
signed build also connected to each other, and a build without its manifest
was limited to single-player.

## Host verification

`test_hosts` plays scenes with up to four players whose connections it can cut. In
the honest ones, computers sleep, games crash, groups lose each other, and the owner
opens an old copy. In the dishonest ones, a modified game claims a running world,
sends a forged one, or takes the ownership. Each scene checks that one coordinator
remains, whose version that is, and what everybody finally sees. Run a single scene
with `test_hosts NAME`.

## Update verification

`test_launch` opens the complete game against a local update server. It replaces
only the window functions and the trusted key, so it also runs without a display.
It checks which version draws the first frame when an update is available,
already installed, damaged, or unreachable, when the server answers late or never,
when a low download limit is set, when a newer version saved the choice to turn
updates off, and when the player skips or closes the update window. It also damages
or deletes parts of the installed version and expects that opening the game repairs
them. The offered release uses a newer network protocol and save format than the game.

After publishing, the release workflow runs `tools/check-update.sh` on Windows,
Linux, and macOS. It opens a copy built as version 0.0.1 and checks that the
public release on GitHub replaces it and starts.

## Picture verification

`test_graphics` draws a street, a lake, and the interface with OpenGL into a hidden
window and looks at the pixels. Drivers differ a little, so it checks what must be true
for all of them. A night is darker than the day, a red box appears where the game expects
it, its shadow falls away from the sun, and every quality shows the same scene. It also
resizes the picture, changes between both renderers, and expects that OpenGL reports no
errors. Opaque parts of the interface must stay exact to the pixel.

The machines of the continuous integration have no graphics card. On Linux, the test uses
Mesa, which runs the same programs on the processor. On Windows, it first checks that the
game falls back to its own renderer. Then Mesa is registered as a driver and translates
OpenGL into Direct3D 12, which is also how computers with ARM processors run it. Intel Macs
without a graphics card need minutes for a single street, so only the menu is drawn there.
Set `OG_TEST_PICTURES` to a directory to keep every picture; the continuous integration
stores those from Linux and Windows.

The same test searches the cities of all countries for surfaces that lie in the same
place and would flicker.

## Damaged files and dishonest players

`test_hostile_data` damages what the game reads from disk or downloads, such as
saved worlds, settings, and updates. It expects that nothing crashes and that a
world still opens when one of its files is damaged.

`test_hostile_net` takes the role of a player, a host, or a helper with a modified
game. It sends valid, impossible, and damaged messages to a real session. After each
one it checks that the world is still valid, that nobody changed more than their role
allows, and that people outside the world learned nothing about it. That includes
buildings, chests, protected areas, and what others own in the economy. It also damages
packets and handshakes, and joins a world over a connection that loses, damages,
repeats, and reorders packets.

`test_civ` lets honest worlds live for thousands of days. The attack tests carry out every
operation of the economy, also where every number is as high as it may be, and check that
the world stays valid and that everything it refers to exists.

`test_hostile_play` runs the game without a window. It opens the menus, the map, and the
view in well-formed worlds full of odd numbers, which a dishonest host can send, and
presses any keys there.

These tests repeat the same cases every time. To search longer or try other cases, run
`test_hostile_net SECONDS SEED PART` in a build with `OG_SANITIZE=ON`; the arguments
are optional.

## Benchmark

Run with `og_client_bench --iterations 30` from a Release build.

| Measurement | Result |
| --- | --- |
| Operating system | Windows 10.0.20348, x86-64 |
| CPU | Intel Xeon Platinum 8488C, 4 logical CPUs |
| Framebuffer | 1280 × 720, 3D rendering at 75% resolution |
| Render distance | 4 chunks, 69 chunks loaded |
| Initial streaming | 11.16 ms |
| Mean chunk generation and meshing | 0.147 ms |
| Mean rendered frame | 11.15 ms |
| Mean simulation tick | 0.0078 ms |
| Peak tracked memory | 11,952,824 bytes |

These measurements describe one local scene and do not establish performance for large multiplayer worlds.
