# Tests

Host regression tests for the VitaWarm kernel plugin. They need `bash` and `gcc` or `clang` on Linux or macOS. VitaSDK and a Vita are not needed.

```sh
tests/host/run_tests.sh
CC=clang tests/host/run_tests.sh
```

## How they work

`run_tests.sh` compiles the real `kernel/src/vitawarm_v1_5_3.c` for the computer it runs on. It copies the source to a temporary folder without its 10 ARM memory-barrier lines (`asm volatile`). `test_v1_5.c` then runs the plugin's own functions against mocked display registers, system calls, and taiHEN calls. The repository source is not changed, and the temporary folder is deleted afterwards.

These tests check logic only. They do not prove anything about real hardware timing, register behavior, or safety on a console.

## Reading the output

| Label | Meaning |
|---|---|
| `[PASS]` | Correct behavior that must not change. |
| `[KNOWN-V1.5-BUG]` | A documented v1.5 bug or limitation that is not fixed yet and still reproduces exactly. |
| `[FAIL]` | The result differs from the v1.5 baseline. The run exits with an error. |

A run with only `[PASS]` and `[KNOWN-V1.5-BUG]` lines exits with `0`.

**When a version fixes a known bug, that line becomes `[FAIL]`.** Change its `KNOWN()` check into a `PASS()` check for the corrected behavior in the same commit.

## Must stay correct

- All 26 selectable settings round-trip, and 15,000 integer inputs stay inside the color table.
- Normal ON and OFF at 2700K, stopping while ON, and the watchdog.
- No writes when the display is already off, a plane is inactive, or red gain is not `512`.
- Fixed in v1.5.1 (H2): no writes when the display powers off, the plane changes, or another writer changes green or blue during the vblank wait. No mapped page is left open, and a skipped ON is applied by the watchdog.
- Fixed in v1.5.2 (H1): an OFF that cannot finish because the display is asleep or a plane is inactive stays pending and is retried about once per second until it is done.
- Fixed in v1.5.2 (ownership): OFF restores each plane's exact original gains, never touches a plane VitaWarm did not tint, and leaves a plane alone if another writer has changed it. The watchdog still reapplies the tint after a system reset.
- Fixed in v1.5.3 (color): both planes get the same color in every pass. A change that arrives during a pass waits for the next one. `vitawarmSetKelvin` accepts only `0` and `1500` to `6300`, and returns `-1` for anything else.
- Fixed in v1.5.3 (M2 and LCD startup): both brightness hooks survive a null hook reference. If either hook fails to install, the table and the other hook are rolled back. The log names a missing brightness getter or setter instead of saying `ok`.
- Fixed in v1.5.3 (startup): if the worker cannot be created or started, the LCD patches are rolled back and `module_start` returns `SCE_KERNEL_START_FAILED`. If a hook cannot be released, the plugin stays loaded and refuses ON.
- Fixed in v1.5.3 (M1 and unload): `module_stop` returns `SCE_KERNEL_STOP_FAIL` if the worker has not ended or an LCD patch cannot be released. Handles are kept, so stop can be called again. The current brightness is re-applied once the stock table is back, unless the display is asleep.
- Fixed in v1.5.3 (M3): the same mismatch is logged as `REAPPLY` once until it is fixed or changes. Each start logs at most 16,384 bytes, and `REAPPLY` lines stop at half of that. Every start appends to the same file, so the file can still grow across reboots.
- The LCD startup checks, idle-dim protection, max-brightness hook, and clean unload.

## Known v1.5 bugs

None are left. v1.5.3 fixed the last 11, and their checks are now `[PASS]` checks. If you find another bug, add a `KNOWN()` check for it.
