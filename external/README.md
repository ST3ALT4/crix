# External libraries

Empty by default: CRIX builds with the libraries installed on the system. Where the system has no package for one of these, clone it here, and `CMakeLists.txt` builds and links it instead:

```bash
git clone --depth 1 --recurse-submodules --shallow-submodules https://github.com/google/cppdap external/cppdap
git clone --depth 1 https://github.com/open-source-parsers/jsoncpp external/jsoncpp
```

- **cppdap:** the Debug Adapter Protocol
- **jsoncpp:** JSON
