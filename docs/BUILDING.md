# OpenGame developer guide

OpenGame is a native, open-source, decentralized open-world city metaverse written in C17. Players can explore a modern city, drive cars, visit businesses, talk to residents, complete jobs, and host multiplayer worlds directly from their own computers.

This release implements the foundation described by milestones 0–5 of the [roadmap](../ROADMAP.md), along with initial city gameplay. The engine, renderer, physics, audio mixer, interface, world generation, persistence, and networking are implemented by this project.

## Build from source

Building is only necessary for developers. Requirements: a C17 compiler and CMake 3.16 or newer. Ninja is optional. No external libraries need to be installed to build the game.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

With a single-configuration generator such as Ninja or Make, the executable is `build/opengame` (`build/opengame.exe` on Windows). Visual Studio places it in `build/Release/opengame.exe`.

- **Windows:** Use Visual Studio 2019 or newer, or MinGW-w64 with GCC or Clang.
- **Linux/Ubuntu:** Install a compiler and CMake, for example `sudo apt install build-essential cmake`. The game loads X11, ALSA, and libcurl at runtime. Wayland desktops can run it through XWayland.
- **macOS:** Install the Xcode command line tools and CMake.

To enable signed updates, configure the build with the official release public key:

```sh
cmake -S . -B build -DOG_UPDATE_PUBLIC_KEY=<64-character-hex-ed25519-public-key>
```

Without a configured key, the game runs on the development network and refuses to install updates. Keep the corresponding private signing key offline and outside the repository.

This key also identifies the multiplayer network, so builds with different keys cannot play together. The public desktop downloads use another key that only verifies updates and leaves the network unchanged:

```sh
cmake -S . -B build "-DOG_DESKTOP_UPDATE_PUBLIC_KEY=$(cat tools/desktop-update.pub)"
```

Set only one of the two keys. A game built this way installs and starts the latest public release when it is newer than `OG_VERSION`. Run it with `--no-relaunch` to test the build itself.

Independent forks should configure their own network:

```sh
cmake -S . -B build -DOG_NETWORK_NAME=myfork \
  -DOG_UPDATE_PUBLIC_KEY=<fork-public-key> \
  -DOG_UPDATE_URL=https://example.org/myfork/releases
```

Set `OG_VERSION` to the release version being built.

For development checks on Linux or macOS:

```sh
cmake -S . -B build-sanitize -DCMAKE_BUILD_TYPE=Debug -DOG_SANITIZE=ON -DOG_WERROR=ON
cmake --build build-sanitize --parallel
ctest --test-dir build-sanitize --output-on-failure
```

## Play

```sh
./build/opengame
```

Choose **Play** or **Continue** from the main menu. Single-player works offline and does not require an account.

| Action | Default control |
| --- | --- |
| Walk / drive | W, A, S, D |
| Look | Mouse |
| Jump / sprint | Space / Shift |
| Talk, shop, or deliver | E |
| Enter or exit a car | F |
| Switch camera | V |
| Map / phone | M / Tab or P |
| World overview | O |
| Jobs / markets / news | J / K / N |
| Chat | T or Enter |
| Diagnostics | F3 |
| Save | F5 |
| Pause menu | Escape |
| Build mode | B |
| Place building block / use block | G |
| Break, dig or collect | X |
| Rotate block | R |
| Pick targeted block | Q |
| Undo last build | Z |
| Building, crafting, chest, claim and blueprint menu | C |
| Select hotbar block / cycle blocks | 1-9 / mouse wheel |

Custom key bindings take priority over shortcuts. Restore the default controls to free a shortcut you've reassigned.

### Hand building and crafting

Press **B** on foot to enter build mode. A see-through preview shows where the selected block will go; **G** places it (or uses a targeted door, switch, chest, workbench, lift, machine or chassis), **X** breaks it, **R** rotates it and **Z** undoes the last placement or removal. **C** opens the building menu for the 24 structural blocks, crafting recipes, creative/survival mode, nearby chest storage, land claims and blueprints.

Survival players gather wood, stone, ore and plant fibre from trees, rocks, grass and flowers with **X**; tools and workbenches unlock better yields and recipes. Creative mode ignores material costs and lets you hover with gravity off while in build mode: hold **Space** to go up and **Shift** to go down (release both to hover). Buildable parts include connected walls, floors, stairs, roofs, doors, trapdoors, windows, furniture, beds, toggleable lights, fences, paths, switches, lifts and machines; a chassis with nearby wheels, a motor and a seat assembles into a working vehicle platform whose engine can be toggled on and off with **G**.

Blueprints capture up to 256 blocks in a 32-block selection, can be rotated and placed again, and export/import as checksummed `.ogbp` files (default `blueprints/blueprint.ogbp` in the data directory). Claims protect builds from other players, and worlds now allow up to 24,576 edits. Building state lives in an optional extension record of the existing extensible save format and in replicated deltas, so saves from version 0.2.0 continue to open.

Create a downloadable desktop package with:

```sh
cmake --build build --config Release --target package-game
```

## Publish a desktop release

After reviewing and testing the commit on `main`, the repository owner can push
a new tag in the form `vMAJOR.MINOR.PATCH`. For example, to release 0.3.0 from
the current commit on `main`, run

```sh
git tag v0.3.0
git push origin v0.3.0
```

The Release workflow takes the version from the tag, builds and tests all
three platforms, then signs the universal Mac app on a separate runner. It
waits for Apple to accept the app, staples the ticket and verifies the final
ZIP after extraction. It then signs an update manifest for each platform.
Publication requires all checks to pass. If Apple is temporarily unavailable,
the owner can rerun the failed jobs for the same tag. Ordinary pushes to `main`
run CI without publishing.

GitHub also stops a job that has waited 15 minutes for a free machine, which
happens often with Macs. The workflow only accepts restarts by the repository
owner, so this script restarts such jobs from the owner's computer until the
release is public. It needs the [GitHub CLI](https://cli.github.com):

```sh
tools/watch-release.sh v0.3.0
```

The README and release notes link to three player downloads. The Windows
executable and both ZIP archives include signed update information. ZIP entries
are stored uncompressed so a missing chunk can be requested by its byte range.

Keep the separately labeled automatic update files on the latest release.
Launchers from 0.2.1 use those files to install the newest version directly,
even if several releases have passed. On each platform, the workflow checks
both a build with a lower version number and the original 0.2.1 download,
whose checksum is pinned before it is run. Once both paths pass for all
three platforms, the workflow removes the files it labeled for automatic
updates on the previous release. The three player downloads stay available.

The `macos-signing` and `desktop-updates` GitHub Actions environments should
allow release tags matching `v*.*.*`. Only trusted maintainers should be able to
create those tags. Store these values as environment secrets and keep all key
files outside Git.

| Secret in `macos-signing` | Value |
| --- | --- |
| `MACOS_CERTIFICATE_P12_BASE64` | Base64 of the encrypted Developer ID Application certificate and private key, including the Apple intermediate certificate |
| `MACOS_CERTIFICATE_PASSWORD` | Password for that PKCS#12 export |
| `APPLE_TEAM_ID` | Team that owns the signing identity |
| `APPLE_API_KEY_BASE64` | Base64 of the App Store Connect team API key file used by the notary service |
| `APPLE_API_KEY_ID`, `APPLE_API_ISSUER_ID` | Key ID and issuer ID for that key |

To check a signing credential change, manually run **Release** on a release
tag containing this workflow. A manual run produces test artifacts and skips
publishing and update signing. To test before the first such tag, temporarily
allow `main` in the environment and run the workflow there. That test uses
version `0.0.0`. Remove the temporary branch rule after testing.

| Secret in `desktop-updates` | Value |
| --- | --- |
| `DESKTOP_UPDATE_KEY_BASE64` | Base64 of the private key that matches `tools/desktop-update.pub`, created with `og-release keygen` |

Keep a backup of the update key offline. GitHub never shows a stored secret
again, and installed copies accept updates from this key only. If it is lost,
every player has to download the game again. Anyone who obtains it can sign
software that players' computers install.

The [update guide](architecture/updates.md) describes the manifests.
`tools/create-updates.sh` lets players update from any earlier version, even
after a change to the network protocol or save format. A release must still be
able to read the saves that earlier versions wrote.

## Multiplayer

Open a world and use the multiplayer menu to host it and create an invitation. Send the invitation privately to another player, who can paste it into the join screen.

```sh
./build/opengame --dedicated --create Meadow --seed 42 --port 27840 --print-invite
./build/opengame --data-dir ./guest-data --join <invitation>
```

The game asks the host's router to let friends on the internet in. Most home routers do this if UPnP or NAT-PMP is turned on. Otherwise, forward the UDP port to the host's computer and add the internet address to invitations with `--internet-address 203.0.113.5:27840`, or enter it in the network settings.

Allow the game's UDP port through the operating system firewall if prompted. There is no need to disable the firewall. Networks that prevent direct connections can use an independently operated relay:

```sh
./build/opengame --relay-server --port 27842
./build/opengame --load Meadow --host --relay 203.0.113.10:27842 --print-invite
```

Enable storage contribution on another player's machine if that player should retain a persistent replica. Computing, storage, relaying, and update sharing are voluntary and disabled by default.

Run `./build/opengame --help` for all command-line options.

## Documentation

- [Architecture overview](architecture/README.md)
- [Client, controls, and asset formats](architecture/client.md)
- [Platform layer](architecture/platform.md)
- [Persistence](architecture/persistence.md)
- [Distributed simulation and authority](architecture/distributed.md)
- [Network protocol](protocols/network.md)
- [Updates and release tooling](architecture/updates.md)
- [Networks, compatibility, and upgrades](architecture/compatibility.md)
- [Threat model](security/threat-model.md)
- [Dependencies](dependencies.md)
- [Architectural decisions](decisions)
- [Contributing](../CONTRIBUTING.md) and [coding standards](architecture/coding-standards.md)
- [Security reporting](../SECURITY.md)

## Privacy and licensing

The game has no mandatory telemetry. It contacts the configured update source when automatic update checks are enabled; these checks can be disabled in the settings or with `--no-updates`.

Original project code and generated content are dedicated to the public domain under [CC0 1.0 Universal](../LICENSE). You may use, modify, and distribute them for any purpose. Community forks should use their own branding, network name, and release-signing keys.
