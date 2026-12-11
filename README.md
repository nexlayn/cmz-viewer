# cmz-viewer

A standalone native Linux tool for inspecting and viewing **CastleMiner Z**
game assets: an XNB content parser library plus an OpenGL 3.3 model viewer.

- **Language/standard:** C++20
- **Rendering:** OpenGL 3.3 core (immediate-mode debug overlay, VAO/VBO draw path)
- **UI:** vendored Dear ImGui 1.91.8 (GLFW + OpenGL3 backends)
- **Platform:** Linux (developed and tested on Arch; works with any distro
  providing GLFW 3.3+, OpenGL 3.3+ drivers, CMake, Ninja)

The parsing library is independent of rendering: everything in `src/parsing`
can be used (and is exercised by `xnb_dump`) without touching a GL context.

## Building

```sh
cmake -B build -G Ninja -DCMZ_BUILD_VIEWER=ON
cmake --build build
```

Dependencies (all found via CMake / system packages):

| Dependency | Role | How obtained |
|---|---|---|
| CMake ≥ 3.20, Ninja (or any generator) | build | system |
| GLFW ≥ 3.3 | window/input | system (`find_package(glfw3)`) |
| OpenGL (libGL) + `GL/glcorearb.h` | rendering | system (`find_package(OpenGL)`) |
| zlib | PNG writer for `--screenshot` mode | system (`find_package(ZLIB)`) |
| Dear ImGui 1.91.8 | UI | vendored in `third_party/imgui` |
| stb_image.h | (vendored, currently unused; reserved for future non-XNB image loading) | `third_party/stb_image.h` |

## Usage

Run from the game directory (the viewer locates `Content/` relative to the
asset path or the working directory):

```sh
# Interactive viewer (asset browser, stats, display toggles)
./cmz-viewer/build/src/viewer/cmz_viewer [path/to/Asset.xnb]

# Headless verification: load + render one frame, write PNG, exit
./cmz-viewer/build/src/viewer/cmz_viewer path/to/Asset.xnb --screenshot out.png
```

Viewer controls:

- **Mouse:** left-drag orbit, right-drag (or middle) pan, scroll zoom
- **F:** re-frame the loaded asset
- **Asset Browser panel:** directory tree + path field; double-click a `.xnb`
  to load it
- **Model Stats panel:** vertices/triangles/meshes/bones, skin summary,
  per-mesh visibility checkboxes
- **Display panel:** grid, axes, wireframe toggles

The CLI parse tester:

```sh
./cmz-viewer/build/xnb_dump --scan Content --quiet   # parse every .xnb
./cmz-viewer/build/xnb_dump <file.xnb>               # dump one asset
./cmz-viewer/build/xnb_dump <file.xnb> --payload     # decompressed payload hex
```

## Layout

```
src/parsing/     XNB container + content-graph reader library (no GL deps)
  XnbFile.*        container: header parse, LZX/LZ4/raw payload decompression
  Lzx.*            LZX decoder (port of MonoGame's LzxDecoder.cs)
  XnbContentReader.*  type-reader table + object-graph reader (XNA 4.0 semantics)
  XnbTypes.h       plain data structs (Model, Texture2D, Effect, SpriteFont, ...)
  ModelLoader.*    loadAsset()/loadAssetTree()/verifyAsset(), path resolution
src/viewer/      OpenGL viewer app
  main.cpp         window, ImGui panels, debug overlay, screenshot mode
  Camera.*         orbit/pan/zoom camera with frameSphere()
  ModelRenderer.*  shared-buffer upload, per-part VAOs, diffuse-texture resolve
  TextureCache.*   DXT1/3/5 + uncompressed format upload with caching
src/tools/       xnb_dump CLI
third_party/     vendored ImGui (+ stb_image.h)
```

## Format notes (CastleMiner Z / XNA 4.0 XNB)

Decisions verified empirically against the game's assets (912 `.xnb` files,
all parse with 0 failures and 0 warnings) and cross-checked against the
open-source MonoGame content readers:

- Container: `"XNB"` magic, platform byte `0x77`, format version 5, flags byte
  (`0x80` = LZX, `0x40` = LZ4, `0x01` = HiDef), payload size, and — when
  compressed — the decompressed size. Payload starts at offset 14.
- LZX is block-framed (per-frame headers + sliding-window state carried
  across frames). LZ4 is a continuous block stream.
- Asset layout: type-reader table → 7-bit shared-resource count → primary
  object (7-bit reader index, 0 = null) → shared resources.
- XNA `ReadChar` decodes **variable-width UTF-8** (1–4 bytes), not a fixed
  u16 — verified on 32/32 font assets.
- String = 7-bit length prefix + raw bytes; bool = 1 byte; enums inline as
  their underlying type; `TimeSpan` = int64 ticks.
- List/Dictionary counts are Int32, Array counts are UInt32. Value-type
  arrays/lists have **no** per-element type-reader reference; reference-type
  ones do (7-bit objref).
- `DictionaryReader` interleaves per entry: key objref + key data, value
  objref + value data.
- DNA custom readers are matched by full nested name (`Outer+Reader`),
  standard readers by simple class name. Dispatch is bracket-depth-aware.
- `DNAEffect` value parameters: count == 0 means one scalar inline, not empty.
- `ReflectiveReader` member order: base-class members first, then derived;
  reference-type members via 7-bit objref.
- `SkinedAnimationData` is a MODEL-level shared tag (not per-mesh).
- XNA reference paths use backslashes; they are normalized to `/` before
  filesystem resolution. Relative refs resolve against the owning asset's
  directory; the loader pulls referenced assets into the load tree
  (`loadAssetTree`), so textures/effects ship with their models.

## Current status

**Parsing (complete):** all 912 `.xnb` assets parse cleanly, covering Model,
Texture2D (incl. mip arrays, e.g. Terrain/Textures), TextureCube, Effect,
BasicEffect, SpriteFont, SpriteManager, ParticleEffect, SkinedAnimationData,
and the generic reflective/DNA types.

**Viewer (working):** asset browser, orbit camera with auto-framing, textured
mesh rendering (DXT1/3/5 compressed + 16/32-bit uncompressed surfaces,
vertex colors, DNAEffect diffuse tint), wireframe toggle, per-mesh visibility,
grid/axes overlay, model stats, headless screenshot mode.

**Not yet implemented:** GPU skinning/animation playback (skinned meshes draw
in bind pose), particle systems, font/sprite rendering, per-effect material
features beyond diffuse texture + tint (normals/specular maps are parsed but
not applied).

## Tested on

- Arch Linux, Hyprland (Wayland, XWayland), NVIDIA proprietary driver
  620.85.02, OpenGL 3.3 core context.
- Note: on that driver `glGetString(GL_EXTENSIONS)` returns null; the texture
  cache therefore enumerates extensions with `glGetStringi(GL_EXTENSIONS, i)`
  (the core-profile API) instead.

## License

Code written for this project: see source headers. Third-party components and
their licenses are listed in `THIRD_PARTY_NOTICES.md`. CastleMiner Z asset
files are the property of the game's author and are not redistributed here.