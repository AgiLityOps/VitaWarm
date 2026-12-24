# Building and testing

## Host tests

These need `bash` and `gcc` or `clang`, plus a C++ compiler for the menu tests. VitaSDK is not needed.

```sh
tests/host/run_tests.sh
tests/host/run_menu_tests.sh
```

See [tests/README.md](../tests/README.md) for what the results mean.

## Requirements for the plugins

- [VitaSDK](https://vitasdk.org/) with its `taihen` package, and `VITASDK` set to the install folder
- CMake 3.18 or newer, `make`, `patch`, and Python 3
- An internet connection for the first menu build, which downloads a pinned copy of ScePaf-RE

Add the SDK tools to `PATH`, then run all commands from the repository root:

```sh
export PATH="$VITASDK/bin:$PATH"
```

## Kernel plugin

```sh
cmake -S kernel -B kernel/build -DCMAKE_BUILD_TYPE=Release
cmake --build kernel/build
```

Output:

- `kernel/build/VitaWarm-v1.5.4.skprx`
- `kernel/build/libVitaWarmKernel_stub.a`, the import library that the menu plugin links against. VitaSDK generates it from `kernel/exports.yml`.

A copy of the import library is committed in `menu/lib/`. Replace it only when the kernel exports change:

```sh
cp kernel/build/libVitaWarmKernel_stub.a menu/lib/
```

## Menu plugin

```sh
cmake -S menu -B menu/build -DCMAKE_BUILD_TYPE=Release
cmake --build menu/build
```

Output: `menu/build/VitaWarmMenu-v1.5.4.suprx`.

Both plugins use the same version number in their file and log names. The version field inside each plugin file holds only a major and a minor number, so it reads 1.5.

**`CMAKE_BUILD_TYPE=Release` is required** to reproduce the released menu file. Other build types produce a different file.

For an offline build, add `-DPAF_SOURCE_ARCHIVE=/path/to/ScePaf-RE-<sha>.tar.gz`.

## Menu resource file

The compiled `menu/resource/vitawarm.rco` is committed, so this step is needed only after editing `vitawarm.xml` or its images. Install [psp2cxml-tool](https://github.com/Princess-of-Sleeping/psp2cxml-tool), then run:

```sh
menu/tools/build_rco.sh
```

The script looks for `psp2cxml-tool` or `psp2cxml` on `PATH`. To use another location, set `PSP2CXML_TOOL` to the full path of the program.

## Comparing with the v1.5 release

Check out the `v1.5` tag first. Its menu build is named `VitaWarmMenu-v1.3.0.suprx` and was released as `VitaWarmMenu-v1.5.suprx`. A matching compiler and SDK version then reproduce the released files exactly. These builds were checked with VitaSDK GCC 15.2.0. A different SDK version can produce different bytes from the same source.

| File | SHA-256 |
|---|---|
| `VitaWarm-v1.5.skprx` | `c533578539266912c43f180a34a9b3c6f3c0a919f585d5d1aba158f9212b1f49` |
| `VitaWarmMenu-v1.5.suprx` | `f0c067acf9bb38d380c805f92af4e509a86718319316f8b1796ba96dad841e80` |
