# ADR 0002: Initial software rendering backend

Since [ADR 0005](0005-opengl-rendering.md), this renderer is the one for computers without a usable graphics card.

## Decision

Use one custom software rasterizer that presents frames through native window APIs.

## Alternatives

- **Vulkan** offers low-level GPU control but requires substantial initialization, synchronization, and resource-management code. macOS does not provide native Vulkan support.
- **OpenGL** is simpler and widely available, but driver behavior and context creation differ across platforms. macOS deprecates OpenGL.
- **Direct3D and Metal** are platform-specific.

## Rationale

A software rasterizer runs without a dedicated GPU, uses no GPU memory, and allows the same rendering code to produce screenshots in headless tests. Stylized low-polygon graphics and adjustable internal resolution keep its cost manageable.

## Consequences

Rendering consumes CPU time, and high resolutions or long view distances are more expensive than with GPU rendering. The renderer should be profiled before adding a GPU backend. A future GPU backend can consume the same generated meshes.
