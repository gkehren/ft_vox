# Third-party notices

This document lists the third-party assets, vendored libraries, and external
dependencies used or shipped by `ft_vox`. `CMakeLists.txt` installs both
`LICENSE` and `THIRD_PARTY_NOTICES.md` into `${CMAKE_INSTALL_DOCDIR}` under
`COMPONENT ft_vox`.

## Bundled resource pack (Minecraft assets)

`ressources/default-resource-pack.zip` (primary default pack resolved by the
engine when no pack override is given) and the loose textures under
`ressources/textures/` (secondary legacy fallback directory) are unmodified
assets taken from Mojang's Minecraft client (`assets/minecraft/...`). They are
**not** covered by this project's Apache License 2.0: they remain the property
of Mojang Studios / Microsoft and are subject to the
[Minecraft Usage Guidelines](https://www.minecraft.net/usage-guidelines).
They are bundled only as the development-time fallback so a fresh checkout
renders out of the box. Those guidelines do not authorize redistributing
vanilla assets inside other projects — point `FT_VOX_RESOURCE_PACK` (or the
`--resource-pack` CLI flag) at a pack you are allowed to use instead.

## NVIDIA FXAA 3.11

The spatial anti-aliasing pass (`ressources/shaders/vulkan/fxaa.frag.glsl`,
compiled to `fxaa.frag.spv`) is ported from NVIDIA's `FXAA3_11.h` reference
(`Fxaa3_11.h`, FXAA 3.11 by Timothy Lottes, NVIDIA Corporation; mirrored at
https://github.com/GameTechDev/CMAA2/blob/master/Projects/CMAA2/FXAA/Fxaa3_11.h).
The same notice is preserved in the shader source; it is reproduced here so
binary distributions that ship only the compiled SPIR-V remain compliant.

```text
// File:        FXAA\src/FXAA3_11.h
// SDK Version: v1.2
// Email:       gameworks@nvidia.com
// Site:        http://developer.nvidia.com/
//
// Copyright (c) 2014, NVIDIA CORPORATION. All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions
// are met:
//  * Redistributions of source code must retain the above copyright
//    notice, this list of conditions and the following disclaimer.
//  * Redistributions in binary form must reproduce the above copyright
//    notice, this list of conditions and the following disclaimer in the
//    documentation and/or other materials provided with the distribution.
//  * Neither the name of NVIDIA CORPORATION nor the names of its
//    contributors may be used to endorse or promote products derived
//    from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY
// EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
// PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
// CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
// EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
// PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
// OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Dear ImGui (vendored under `src/imgui/`)

Dear ImGui (v1.91.x) by Omar Cornut — MIT License. The upstream license text
ships in `src/imgui/LICENSE.txt`.

The pinned Dear ImGui 1.91.9 WIP source embeds ProggyClean.ttf, copyright (c) 2004, 2005
Tristan Grimmer and uses the MIT terms in `src/imgui/LICENSE.txt`. The font
attribution accompanies the compressed source in `src/imgui/imgui_draw.cpp`.
The player UI uses ProggyClean as a diagnosed emergency startup fallback.
The HUD, inventory and crafting component preview use the resource-pack
atlas described above.

## Source Sans 3 (player UI and visual-direction mockups)

The player UI, Phase A concept PNGs and Slate verification captures use
Source Sans 3 Regular and Semibold, release 3.052R. Copyright 2010–2022
Adobe, with Reserved Font Name “Source”.
The font is available under the SIL Open Font License 1.1. The mockups
contain rasterized text. The game distributes the unmodified TTFs and
[license](ressources/fonts/source-sans-3/OFL.txt) with its resources. [Source, hashes and license](docs/game-ui-visual-direction.md#asset-provenance-and-reproduction)

Slate closure contact sheets are readbacks of the native engine fixtures.
The visible block and item artwork uses the resource-pack attribution above.
[Capture provenance](docs/game-ui-visual-closure.md#visual-comparison)

## stb_image (vendored under `src/stb_image/stb_image.h`)

stb_image v2.28 by Sean Barrett — dual-licensed to the public domain or under
the MIT license; see the license block embedded at the top of the header.

## ImGuiFileDialog (vendored under `src/ImGuiFileDialog/`)

ImGuiFileDialog by Stéphane Cuillerdier (aiekick) — MIT License, see
`src/ImGuiFileDialog/LICENSE.txt`.

## External dependencies (vcpkg & FetchContent)

All external dependencies declared in `vcpkg.json` and `cmake/Dependencies.cmake`
are listed below with their pinned upstream version/commit (where FetchContent
pins a specific revision), license, upstream source, and shipping disposition.

| Dependency | Manifest / FetchContent | Version / Pinned Commit | License | Upstream | Disposition |
| --- | --- | --- | --- | --- | --- |
| **SDL3** | `sdl3` (`vulkan` feature) in `vcpkg.json`; `SDL3` FetchContent fallback | `release-3.2.10` (`877399b2b2cf21e67554ed9046410f268ce1d1b2`) | zlib License | https://github.com/libsdl-org/SDL | Runtime-linked (graphical client & GPU tests only; excluded from `ft_vox_core`, `ft_vox_headless`, `ft_vox_server`) |
| **GLM (OpenGL Mathematics)** | `glm` FetchContent | `1.0.0` (`33b0eb9fa336ffd8551024b1d2690e418014553b`) | MIT License (The Happy Bunny License / MIT dual) | https://github.com/g-truc/glm | Header-only math library (core and graphical targets) |
| **FastNoise2** | `FastNoise2` FetchContent | `v0.10.0-alpha` (`9b75083b87d5e391d43dc0c721d8a9fa51db735a`) | MIT License | https://github.com/Auburn/FastNoise2 | Statically linked procedural noise library (`ft_vox_core`, `ft_vox_headless`, `ft_vox_server`, `ft_vox`) |
| **volk** | `volk` in `vcpkg.json` & FetchContent fallback | `1.3.295` (`b465507a1720ea32d65163153a53ffa136ca835f`) | MIT License | https://github.com/zeux/volk | Runtime-linked Vulkan meta-loader (graphical client & GPU tests only) |
| **VulkanMemoryAllocator (VMA)** | `vulkan-memory-allocator` in `vcpkg.json`; `VulkanMemoryAllocator` FetchContent fallback | `v3.3.0` (`1d8f600fd424278486eade7ed3e877c99f0846b1`) | MIT License | https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator | Header-only / runtime-linked GPU memory allocator (graphical client & GPU tests only) |
| **miniz** | `miniz` in `vcpkg.json` & FetchContent fallback | `3.0.2` (`293d4db1b7d0ffee9756d035b9ac6f7431ef8492`) | MIT License | https://github.com/richgel999/miniz | Runtime-linked ZIP/CRC32 reader (graphical client resource packs & font verification; excluded from `ft_vox_core`) |
| **Vulkan-Headers** | `vulkan-headers` in `vcpkg.json` | vcpkg baseline / system SDK | Apache License 2.0 | https://github.com/KhronosGroup/Vulkan-Headers | Compile-time Vulkan C headers (graphical client & GPU tests only) |
| **Vulkan-Loader** | `vulkan-loader` in `vcpkg.json` | vcpkg baseline / system SDK | Apache License 2.0 | https://github.com/KhronosGroup/Vulkan-Loader | Runtime system Vulkan ICD loader (graphical client & GPU tests only) |
| **Boost (`boost-asio`, `boost-system`)** | `boost-asio`, `boost-system` in `vcpkg.json` | vcpkg baseline / system Boost | Boost Software License 1.0 (BSL-1.0) | https://www.boost.org/ | Optional, legacy `test_network` target only (not linked into `ft_vox_core`, `ft_vox_headless`, `ft_vox_server`, or `ft_vox`) |
| **glslang** (`glslangValidator`) | `glslang` (`tools` feature) in `vcpkg.json` | vcpkg baseline / system SDK | BSD 3-Clause / Apache-2.0 / MIT (mixed permissive) | https://github.com/KhronosGroup/glslang | **Build-only tool**: compiles GLSL shaders to SPIR-V offline; not linked into any shipped runtime binary |

### Packaging notes

- `CMakeLists.txt` installs `THIRD_PARTY_NOTICES.md` and `LICENSE` alongside
  the release binaries in `${CMAKE_INSTALL_DOCDIR}` (`COMPONENT ft_vox`).
- On CPU-only builds (`-DFT_VOX_GRAPHICS=OFF`), the graphical stack (`SDL3`,
  `Vulkan-Headers`, `Vulkan-Loader`, `volk`, `VulkanMemoryAllocator`, `miniz`,
  and SPIR-V compilers) is not discovered or linked.
- The `ressources/default-resource-pack.zip` and `ressources/textures/` entries
  above remain retained as-is for the moment while these dependency notices are
  kept complete.
