# third_party/paf

Private ScePaf component so this plugin can drive the Quick Menu directly.

## Why

Upstream VitaSDK only exposes a tiny slice of `ScePaf` (123 symbols: `sce_paf_*` string helpers,
resource getters, `scePafWidgetSetFontSize`). The Quick Menu needs the C++ side of `ScePaf`
(`paf::Plugin::Find`, `paf::Plugin::TemplateOpen`, `paf::ui::Widget`, `paf::ui::Text`, ...), which
VitaSDK does not ship, and the older `ScePafToplevel`/`ScePafWidget` stub packages that
`QuickMenuPlus` linked against no longer exist in current `vdpm`.

## What is generated

| Step | Input | Output |
|---|---|---|
| fetch + patch | `GrapheneCt/ScePaf-RE` @ `b76d6ae00516b107d37e7e8a1a16211e3b729a07` | patched headers |
| `tools/emd2yml.py` | `lib/*.emd` | `ScePaf.yml` (NID database, ~4300 entries) |
| `vita-libs-gen` + `make` | `ScePaf.yml` | `libScePaf_stub_weak.a` (~3700 symbols) |

The ScePaf-RE tarball is pinned by SHA-256 and cached in `${CMAKE_BINARY_DIR}/_deps/paf`.
Set `-DPAF_SOURCE_ARCHIVE=/path/to/ScePaf-RE-<sha>.tar.gz` for offline builds.

## Vendored files

* `patches/scepaf-re-vitasdk.patch` — from
  [Princess-of-Sleeping/vitasdk-paf-component](https://github.com/Princess-of-Sleeping/vitasdk-paf-component)
  (`vitasdk_2.patch`, MIT — see [`LICENSE`](LICENSE)). Adapts ScePaf-RE headers from the official SDK to VitaSDK.
* `overrides/paf/std/map`, `overrides/paf/math/math.h`, `overrides/psp2/paf.h` — same upstream
  project; the first two replace ScePaf-RE headers that require official-SDK includes, the third
  makes `<psp2/paf.h>` resolve to the C++ header set.
* `tools/emd2yml.py` — reimplementation of upstream `libpaf/emd2yml` (Sony's `armlibgen` NID hash:
  first four SHA-1 bytes of `<mangled name><nidsuffix>`, little endian). Verified to produce an
  entry-identical database to upstream's C++ tool.

## Notes

* `vita-libs-gen` needs `arm-vita-eabi-*` on `PATH`; the custom command adds `$ENV{VITASDK}/bin`.
* ~170 entries in the database carry a `# wrong name` comment: ScePaf-RE still has a few symbol names
  mismatched with their known NID. They only matter if we call exactly those exports.
