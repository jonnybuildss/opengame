# ADR 0005: OpenGL next to the software renderer

## Decision

Draw the world with OpenGL 3.3 Core on computers that have a graphics card. Keep the software renderer of [ADR 0002](0002-software-rendering.md) for all others, and use it as soon as OpenGL is missing or fails.

## Alternatives

- **Only the software renderer.** It takes most of a processor core, and light, shadows, reflections, and weather would need many times that.
- **Vulkan** needs several times as much code for the same picture, and macOS does not have it.
- **Direct3D on Windows and Metal on macOS** would each need their own shaders and tests, and Linux a third set.

## Rationale

One set of shaders runs on all three systems, without any library in the game: OpenGL comes with the system or the driver of the graphics card and is loaded when the game starts. Version 3.3 has everything the picture needs, and even computers from 2010 support it.

Both renderers show the same generated meshes, so gameplay code does not know which one is in use. Textures are computed when the game starts, as they always were.

## Consequences

- Apple calls OpenGL outdated but still ships it. If a future macOS leaves it out, the game keeps running with the software renderer.
- New kinds of surfaces must look right in both renderers. `test_graphics` draws the same places with both.
- A program that runs on the graphics card can hang or fail because of a driver. The game then changes to the software renderer instead of closing.
- Surfaces must not lie in exactly the same place, because a graphics card cannot tell which one is in front. A test searches the cities for such places.
