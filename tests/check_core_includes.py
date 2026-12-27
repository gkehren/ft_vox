#!/usr/bin/env python3
"""Forbidden-include-chain guard for the CPU-only core (issues #205/#206/#208, Epic #204 A/B/D;
issue #224, Epic #223 A adds the Items/ item domain; issue #226, Epic #223 C adds ItemEntitySystem).

The authoritative simulation / persistence library `ft_vox_core` and its public
contracts (src/Core/SimContracts.hpp) must stay render-independent: they may
depend on glm, FastNoise2, the C++ standard library and platform headers, but
NEVER on the render / platform side (Renderer/, Vulkan/, Camera/, Engine/,
ImGui/, SDL3, volk, VMA, ...).

This script walks the transitive #include closure of the core public headers and
translation units and fails if any forbidden header is reachable. Chunk/ headers
are classified by an explicit allowlist: CPU-only allowed, render-coupled never,
render-derived (bridge-owned visual work) never; any unclassified Chunk/ header
fails closed. It is wired as the CTest `CoreIncludeGuard` so the boundary cannot
silently regress.

Usage:
    python tests/check_core_includes.py [--verbose]

Exit code 0 = clean, 1 = at least one forbidden include chain.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SRC = REPO_ROOT / "src"

# Roots of the walk: the contracts header plus every ft_vox_core translation
# unit and the public headers consumers are allowed to include. Walking the
# .cpp files also catches a direct forbidden include added to an implementation.
ROOTS = [
    "Core/SimContracts.hpp",
    "Core/ThreadPool.hpp",
    "Core/WorkloadTelemetry.hpp",
    "Sim/GameSimulation.hpp",
    "Sim/GameSimulation.cpp",
    "Sim/PlayerId.hpp",
    "World/WorldSave.cpp",
    "World/WorldCheckpoint.cpp",
    "World/WorldPersistence.cpp",
    "World/WorldChunk.cpp",
    "World/VoxelWorld.cpp",
    "World/VoxelWorldPlayerStreaming.cpp",
    "World/WorldChunk.hpp",
    "World/VoxelWorld.hpp",
    "World/WorldCollisionView.hpp",
    "World/WorldMobView.hpp",
    "Sim/Expedition.cpp",
    "Chunk/TerrainGenerator.cpp",
    "Chunk/TerrainVegetation.cpp",
    "Chunk/VoxelPool.cpp",
    "Chunk/ChunkBorders.cpp",
    "Entities/MobSystem.cpp",
    "Entities/MobModel.cpp",
    "Items/ItemTypes.hpp",
    "Items/ItemRegistry.hpp",
    "Items/ItemRegistry.cpp",
    "Items/ItemStack.hpp",
    "Items/ItemStack.cpp",
    "Items/Inventory.hpp",
    "Items/Inventory.cpp",
    "Items/ItemEntitySystem.hpp",
    "Items/ItemEntitySystem.cpp",
    "Physics/VoxelCollision.hpp",
    "Physics/PlayerController.hpp",
    "Physics/BlockPhysics.hpp",
    "Entities/MobTypes.hpp",
    "Entities/MobSystem.hpp",
    "Entities/MobModel.hpp",
    "World/WorldSave.hpp",
    "World/WorldPersistence.hpp",
    "Chunk/TerrainGenerator.hpp",
    "Chunk/LightSample.hpp",
]

# Project directories (relative to src/) that belong to the render / platform
# side. Any header reached under one of these is a forbidden dependency.
FORBIDDEN_DIRS = {
    "Renderer",
    "Vulkan",
    "Camera",
    "Engine",
    "ImGui",
    "ImGuiFileDialog",
    "Network",
}

# Chunk/ mixes CPU-only and render-side headers, so it is classified by an
# explicit ALLOWLIST (fail-closed): any Chunk/ header not listed below is a
# violation until someone classifies it. A denylist would let a future
# render-coupled header (e.g. ChunkRenderBridge.hpp) slip through unnoticed.

# CPU-only headers (std / glm / utils.hpp includes only) the core closure may
# reach. ChunkBorders is already included by TerrainGenerator.hpp. VoxelPool
# was lifted into the core by Phase B (#206): the authoritative world owns
# the voxel backing pools.
CHUNK_CPU_ALLOWED = {
    "LightSample.hpp",
    "ChunkBorders.hpp",
    "ColumnPool.hpp",
    "VoxelPool.hpp",
    "StreamHelpers.hpp",
    "BiomeRegionGrid.hpp",
    "TerrainGenerator.hpp",
    "TerrainProfiles.hpp",
    "TerrainEcology.hpp",
    "Drainage.hpp",
    "DrainageSamples.hpp",
    "Geology.hpp",
    "Vegetation.hpp",
}

# Render-coupled — NEVER allowed from the core, in any phase: these pull
# Vulkan/VMA/Camera/Engine/Renderer headers (transitively). Phase D (#208)
# removed ChunkMobWorld.hpp entirely (mobs moved behind GameSimulation; the
# CPU seam is World/WorldMobView.hpp).
CHUNK_RENDER_COUPLED = {
    "Chunk.hpp",               # Vulkan/VkBuffer, Vulkan/MeshArena, Camera, Engine, Renderer
    "ChunkGpuSlotPool.hpp",    # Vulkan/MeshArena, VkDrawIndexedIndirectCommand
}

# Derived render payloads — CPU-only (std / glm / utils.hpp includes only) but
# owned by the render-side RenderWorldBridge (issue #207, Phase C). Forbidden
# from the core NOT because of GPU coupling but because meshing / light caches
# / draw visibility are visual-only work: a headless world never schedules
# them. Phase B (#206) lifted the authoritative storage (VoxelPool) into the
# sim world; Phase C (#207) re-homed these derived payloads under the bridge,
# so they are classified here permanently rather than "not yet migrated".
CHUNK_RENDER_DERIVED = {
    "ChunkLightPool.hpp",
    "ChunkLightHalo.hpp",
    "ChunkPool.hpp",
    "ChunkMeshResult.hpp",
    "ChunkMeshScratch.hpp",
}

# External (non-project) headers that signal a render / platform dependency.
FORBIDDEN_EXTERNAL = [
    re.compile(r"(^|/)SDL3?/"),
    re.compile(r"(^|/)SDL\.h$"),
    re.compile(r"(^|/)vulkan/"),
    re.compile(r"(^|/)volk\.h$"),
    re.compile(r"(^|/)vk_mem_alloc\.h$"),
    re.compile(r"(^|/)imgui"),
    re.compile(r"(^|/)glad/"),
    re.compile(r"(^|/)GL/"),
    re.compile(r"(^|/)GLFW/"),
    re.compile(r"(^|/)boost/"),
    re.compile(r"(^|/)miniz"),
]

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)


def is_forbidden_external(raw: str) -> bool:
    return any(pat.search(raw) for pat in FORBIDDEN_EXTERNAL)


def project_violation(path: Path) -> str | None:
    """Return a reason if a resolved project header is forbidden, else None."""
    rel = path.relative_to(SRC)
    parts = rel.parts
    if parts and parts[0] in FORBIDDEN_DIRS:
        return f"render/platform directory '{parts[0]}/'"
    if parts and parts[0] == "Chunk":
        name = path.name
        if name in CHUNK_CPU_ALLOWED:
            return None
        if name in CHUNK_RENDER_COUPLED:
            return f"render-coupled Chunk header '{name}' (never allowed from the core)"
        if name in CHUNK_RENDER_DERIVED:
            return (f"render-derived Chunk header '{name}' "
                    "(CPU-only but bridge-owned visual work; never allowed from the core)")
        return f"unclassified Chunk header '{name}' (classify it in check_core_includes.py)"
    return None


def resolve(raw: str, delim: str, including: Path) -> Path | None:
    """Resolve an include to a project file under src/, or None if external."""
    candidates = []
    if delim == '"':
        candidates.append(including.parent / raw)
    candidates.append(SRC / raw)
    for cand in candidates:
        try:
            resolved = cand.resolve()
        except OSError:
            continue
        if resolved.is_file() and SRC in resolved.parents:
            return resolved
    return None


def walk(verbose: bool) -> list[str]:
    violations: list[str] = []
    visited: set[Path] = set()

    def visit(path: Path, chain: list[Path]) -> None:
        if path in visited:
            return
        visited.add(path)
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            violations.append(f"cannot read {path}: {exc}")
            return
        for match in INCLUDE_RE.finditer(text):
            delim, raw = match.group(1), match.group(2)
            new_chain = chain + [path]
            if is_forbidden_external(raw):
                violations.append(format_chain(new_chain, raw, "forbidden external header"))
                continue
            resolved = resolve(raw, delim, path)
            if resolved is None:
                continue  # external, allowed (glm / FastNoise / std / platform)
            reason = project_violation(resolved)
            if reason is not None:
                violations.append(format_chain(new_chain, str(resolved.relative_to(SRC)), reason))
                continue
            visit(resolved, new_chain)

    for root in ROOTS:
        root_path = (SRC / root).resolve()
        if not root_path.is_file():
            violations.append(f"missing root header/source: src/{root}")
            continue
        visit(root_path, [])

    if verbose:
        print(f"Visited {len(visited)} project headers/sources:")
        for path in sorted(visited):
            print(f"  src/{path.relative_to(SRC).as_posix()}")
    return violations


def format_chain(chain: list[Path], final: str, reason: str) -> str:
    steps = [f"src/{p.relative_to(SRC).as_posix()}" for p in chain]
    steps.append(final)
    return f"{reason}:\n    " + "\n    -> ".join(steps)


def check_cmake_core_sources_covered() -> list[str]:
    """Fail closed if any .cpp in FT_VOX_CORE_SOURCES is omitted from ROOTS (#509)."""
    cmake_path = REPO_ROOT / "CMakeLists.txt"
    text = cmake_path.read_text(encoding="utf-8", errors="replace")

    def extract_list(name: str) -> list[str]:
        m = re.search(rf"set\(\s*{re.escape(name)}\s*(.*?)\)", text, re.DOTALL)
        if not m:
            return []
        return re.findall(r"\S+", m.group(1))

    expanded: list[str] = []
    seen_vars: set[str] = set()

    def expand(name: str) -> None:
        if name in seen_vars:
            return
        seen_vars.add(name)
        for token in extract_list(name):
            var_m = re.fullmatch(r"\$\{([A-Z0-9_]+)\}", token)
            if var_m:
                expand(var_m.group(1))
            elif token.endswith(".cpp"):
                rel = token.replace("${CMAKE_SOURCE_DIR}/src/", "").replace("\\", "/")
                expanded.append(rel)

    expand("FT_VOX_CORE_SOURCES")
    root_set = set(ROOTS)
    missing = [src for src in expanded if src not in root_set]
    return [f"FT_VOX_CORE_SOURCES unit missing from ROOTS in check_core_includes.py: src/{src}"
            for src in missing]


def check_chunk_header_no_sdl() -> list[str]:
    """Pin that src/Chunk/Chunk.hpp does not pull SDL3 transitively (#509)."""
    start = (SRC / "Chunk" / "Chunk.hpp").resolve()
    visited: set[Path] = set()
    violations: list[str] = []

    def visit(path: Path, chain: list[Path]) -> None:
        if path in visited:
            return
        visited.add(path)
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return
        for match in INCLUDE_RE.finditer(text):
            delim, raw = match.group(1), match.group(2)
            if re.search(r"(^|/)SDL3?/", raw) or re.search(r"(^|/)SDL\.h$", raw):
                violations.append(format_chain(chain + [path], raw,
                                               "Chunk.hpp must not reach SDL3 headers"))
                continue
            resolved = resolve(raw, delim, path)
            if resolved is not None:
                visit(resolved, chain + [path])

    visit(start, [])
    return violations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verbose", action="store_true", help="print the visited header set")
    args = parser.parse_args()

    violations = walk(args.verbose)
    violations.extend(check_cmake_core_sources_covered())
    violations.extend(check_chunk_header_no_sdl())
    if violations:
        print(f"FAIL: {len(violations)} forbidden include chain(s) reachable from ft_vox_core:\n")
        for violation in violations:
            print(violation)
            print()
        print("The CPU-only core must depend on glm + FastNoise2 + std + platform only.")
        print("See docs/simulation-render-contracts.md (dependency rule).")
        return 1
    print("OK: ft_vox_core public headers have no forbidden include chain.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
