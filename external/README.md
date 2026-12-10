# External Dependencies (`external/`)

This directory is **empty by default** — CRIX builds against system-installed packages. No submodules are registered in this repository.

Optionally, you can vendor any of the libraries below here (as a git submodule or a plain checkout). If one is present, `CMakeLists.txt` builds and links it instead of the system package.

## Supported Vendored Libraries

| Directory | Repository | Purpose |
|-----------|------------|---------|
| `external/imgui` | `https://github.com/ocornut/imgui.git` | Immediate-mode GUI + SDL3/Vulkan backends |
| `external/SDL` | `https://github.com/libsdl-org/SDL.git` | SDL3 windowing and Vulkan surface |
| `external/cppdap` | `https://github.com/google/cppdap.git` | Debug Adapter Protocol C++ library |
| `external/jsoncpp` | `https://github.com/open-source-parsers/jsoncpp.git` | JSON-RPC serialization |

## Vendoring a Library

To add any of them as a git submodule:

```bash
git submodule add https://github.com/ocornut/imgui.git external/imgui
git submodule add https://github.com/libsdl-org/SDL.git external/SDL
git submodule add https://github.com/google/cppdap.git external/cppdap
git submodule add https://github.com/open-source-parsers/jsoncpp.git external/jsoncpp
```

If you have registered submodules in your clone, initialize them with:

```bash
git submodule update --init --recursive
```
