# Initial verification

The initial implementation was built on Windows x86-64 with Clang 23.1.8 and CMake, with compiler warnings treated as errors. All eight CTest tests passed in the Release build. The complete game also cross-compiled and linked for Linux x86-64. Linux and macOS were not executed in this environment.

A graphical Windows session verified creating a world, moving, jumping, collecting resources, placing and removing blocks, saving, loading, changing settings, hosting, and exiting. Two separate headless processes connected using an invitation, and the remaining player became coordinator after the host exited.

## Internet verification

`test_router` plays a home router. It speaks NAT-PMP and UPnP in the ways that real
routers differ: other link styles, name prefixes, chunked or slow answers, taken
ports, permanent entries, missing leases, and no answer at all. It also feeds
random and damaged answers to the game and checks every request that follows.
`test_internet` lets a friend join from another home, where the host's home address
leads to nobody or to a neighbor's game, changes the host's address during play,
and interrupts the connection. Both use only this computer; no test contacts a real
router.

`test_homes` is about the time after the host leaves or crashes. Six players in three
homes, their routers, the lines in between, and the clock are simulated in one program:
the network code is built a second time with other system functions. A hundred minutes
of play take about a second, and each run is the same. The scenes contain players in
the same and in different homes, visitors, routers that change ports, hosts that leave
one after another or return, old invitations, broken lines, and lines that lose every
twentieth packet. `test_homes NUMBER` plays them with other random numbers.

`tools/check-internet.sh` plays the same between two simulated homes on Linux, with
the complete game and with `miniupnpd`, the router software that many home routers
contain. A friend joins through NAT-PMP, through UPnP, over a slow line, while a second
player at home hosts on the same port, and after a crash of the host. The check also
covers routers and providers that let nobody in, and that the port is closed
afterwards. The workflow `internet.yml` runs it when a pull request changes the
network code.

## Compatibility verification

`test_compat` covers network separation between official and fork networks,
rejection of unsigned, forged, insecure, revoked, and incompatible releases,
play between different release versions, security policy forwarding,
coordinated upgrades, host migration across a restart, save conversion for
rollback, and selection among installed releases. Two separate processes of a
signed build also connected to each other, and a build without its manifest
was limited to single-player.

## Update verification

`test_launch` opens the complete game against a local update server. It replaces
only the window functions and the trusted key, so it also runs without a display.
It checks which version draws the first frame when an update is available,
already installed, damaged, or unreachable, when the server answers late or never,
when a low download limit is set, when a newer version saved the choice to turn
updates off, and when the player skips or closes the update window. The offered
release uses a newer network protocol and save format than the game.

After publishing, the release workflow runs `tools/check-update.sh` on Windows,
Linux, and macOS. It opens a copy built as version 0.0.1 and checks that the
public release on GitHub replaces it and starts.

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
