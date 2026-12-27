# Coding standards

- Write portable C17. Use C++ only with a documented, substantial justification. Do not add assembly without profiling evidence and a portable fallback.
- Keep operating-system calls in `src/platform/`.
- Use the `og_` prefix for public functions and `Og` for public types. Mark internal functions `static`.
- Indent with four spaces. Prefer clear, direct code over unnecessary abstractions.
- Use fixed-width integers for serialized data. Encode every field explicitly in little-endian order through `OgWriter` and `OgReader`. Never serialize native structures or pointers directly.
- Treat network packets, save files, and asset files as untrusted. Check lengths, ranges, and enum values before use.
- Use tracked allocation functions from `include/og/core.h`. Document which component owns each allocation and when it is released. Avoid allocations in per-frame inner loops where practical.
- Check allocation failures and arithmetic overflow when computing sizes.
- Use `og_copy` and other bounded operations. Do not use `gets`, `strcpy`, `strcat`, or `sprintf`.
- Wipe secret material with `og_wipe`. Never log private keys or invitation secrets.
- Keep simulation independent of rendering frequency.
- Build with warnings enabled. Run tests under AddressSanitizer and UndefinedBehaviorSanitizer on supported platforms before submitting changes to parsers or simulation code.
- Measure performance before optimizing, and record the hardware and operating system with benchmark results.
