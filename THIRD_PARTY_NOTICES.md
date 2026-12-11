# Third-Party Notices

This project embeds or derives from the components below. CastleMiner Z
itself (game code and `.xnb` assets) is **not** redistributed with this
tool; the viewer only reads assets from a local game installation.

## Vendored

### Dear ImGui 1.91.8 — `third_party/imgui/`

- License: MIT (see `third_party/imgui/LICENSE.txt`)
- Copyright (c) 2014-2025 Omar Cornut and ImGui contributors
- Used unmodified (ImGui core + GLFW and OpenGL3 backends).

### stb_image.h v2.34 — `third_party/stb_image.h`

- License: public domain / The Unlicense (see file header)
- Vendored for future use; **currently unused** by any source file.

## Derived code

### LZX decompression — `src/parsing/Lzx.cpp`, `Lzx.h`

Faithful C++20 port of MonoGame's `LzxDecoder.cs`, which is itself derived
from Carl Strongin's `lzxd.c` in the libmspack project. Upstream code is
distributed under LGPL 2.1 / MS-PL terms; this port preserves the original
attribution and follows the same algorithm. Full upstream license texts:

- MonoGame: https://github.com/MonoGame/MonoGame
- libmspack: https://github.com/kyz/libmspack

### LZ4 block-stream decoding — `src/parsing/XnbFile.cpp`

Small decoder following the LZ4 block format as implemented by MonoGame's
`Lz4DecoderStream` (LZ4 is BSD-licensed; no LZ4 source code is copied, only
the wire-format interpretation).

- LZ4: https://github.com/lz4/lz4 (BSD 2-Clause)

## Format references (no code copied verbatim)

The XNB content-graph semantics implemented in `src/parsing/` were verified
against the open-source MonoGame content readers, which are the authoritative
specification for XNA 4.0 `.xnb` files:

- MonoGame (MIT): https://github.com/MonoGame/MonoGame
  (`MonoGame.Content.Builder` / `MonoGame.Framework.Content.Pipeline`
  readers: ModelReader, Texture2DReader, SpriteFontReader, DNAEffect, etc.)
- libcna / cna-dotnet (second reference):
  https://github.com/libcna/cna-dotnet — see upstream repository for terms.

All C++ code in this project is an independent implementation written for
this tool; the references above informed the format decisions documented in
`README.md` and were validated empirically against the game's assets.

## System dependencies (not vendored)

| Library | License | Use |
|---|---|---|
| GLFW 3.3+ | zlib/libpng-style | windowing/input |
| zlib | zlib license | PNG output for `--screenshot` |
| OpenGL libGL | (system driver) | rendering |

These are linked dynamically against system packages and are not
redistributed by this project.