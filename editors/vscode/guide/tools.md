CRIX does not bring compilers: it uses those you have. For the language you write in, that is:

| | |
|---|---|
| C, C++ | clang, clangd, lldb (GCC can stay beside them) |
| Python | python3 |
| Rust | rust, lldb 20 |
| Go (experimental) | go, delve |

If one is missing, CRIX tells you and shows how to install it, step by step. It can also do that for you.

**Windows:** CRIX runs in WSL, a part of Windows. If yours is not turned on yet, CRIX shows how.
**Mac:** Apple's command line tools have all that C, C++ and Python need.
