# External Dependencies (`external/`)

This directory holds optional `git submodule` dependencies for building CRIX without relying on system-installed C++ packages.

If a submodule is present, `CMakeLists.txt` will automatically build and link it. Otherwise, CMake falls back to system-installed packages.

## Supported Submodules

| Directory | Repository | Purpose |
|-----------|------------|---------|
| `external/imgui` | `https://github.com/ocornut/imgui.git` | Immediate-mode GUI + SDL3/Vulkan backends |
| `external/SDL` | `https://github.com/libsdl-org/SDL.git` | SDL3 windowing and Vulkan surface |
| `external/cppdap` | `https://github.com/google/cppdap.git` | Debug Adapter Protocol C++ library |
| `external/jsoncpp` | `https://github.com/open-source-parsers/jsoncpp.git` | JSON-RPC serialization |

## Adding / Initializing Submodules

To add these as git submodules in a fresh clone:

```bash
git submodule add https://github.com/ocornut/imgui.git external/imgui
git submodule add https://github.com/libsdl-org/SDL.git external/SDL
git submodule add https://github.com/google/cppdap.git external/cppdap
git submodule add https://github.com/open-source-parsers/jsoncpp.git external/jsoncpp
```

For users cloning the repository once submodules are registered:

```bash
git submodule update --init --recursive
```
