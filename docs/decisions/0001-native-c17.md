# ADR 0001: Portable C17 and minimal dependencies

## Decision

Implement the engine in portable C17, with operating-system code isolated in `src/platform/`. macOS window integration uses Objective-C because Cocoa is an Objective-C API.

The only vendored third-party library is Monocypher, used for cryptography. CMake builds the project. Python is not required to build or run the game.

## Rationale

C provides explicit memory management, predictable performance, and broad support for x86-64 and ARM64. A small dependency set reduces installation size and simplifies building from source.

## Consequences

The project implements its own engine systems. Platform backends must be maintained for Windows, Linux, and macOS.
