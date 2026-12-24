# Tests

Host regression tests for the VitaWarm kernel plugin. They need `bash` and `gcc` or `clang` on Linux or macOS. VitaSDK and a Vita are not needed.

```sh
tests/host/run_tests.sh
CC=clang tests/host/run_tests.sh
```

## How they work

`run_tests.sh` compiles the real `kernel/src/vitawarm_v1_5_2.c` for the computer it runs on. It copies the source to a temporary folder without its 10 ARM memory-barrier lines (`asm volatile`). `test_v1_5.c` then runs the plugin's own functions against mocked display registers, system calls, and taiHEN calls. The repository source is not changed, and the temporary folder is deleted afterwards.

These tests check logic only. They do not prove anything about real hardware timing, register behavior, or safety on a console.

## Reading the output

| Label | Meaning |
|---|---|
| `[PASS]` | Correct behavior that must not change. |
| `[KNOWN-V1.5-BUG]` | A documented v1.5 bug or limitation that is not fixed yet and still reproduces exactly. |
| `[FAIL]` | The result differs from the v1.5 baseline. The run exits with an error. |

A run with only `[PASS]` and `[KNOWN-V1.5-BUG]` lines exits with `0`.

**When a later version fixes a known bug, that line becomes `[FAIL]`.** Change its `KNOWN()` check into a `PASS()` check for the corrected behavior in the same commit.

## Must stay correct

- 15,000 integer inputs stay inside the color table, and all 26 selectable settings round-trip.
- Normal ON and OFF at 2700K, stopping while ON, and the watchdog.
- No writes when the display is already off, a plane is inactive, or red gain is not `512`.
- Fixed in v1.5.1 (H2): no writes when the display powers off, the plane changes, or another writer changes green or blue during the vblank wait. No mapped page is left open, and a skipped ON is applied by the watchdog.
- Fixed in v1.5.2 (H1): an OFF that cannot finish because the display is asleep or a plane is inactive stays pending and is retried about once per second until it is done.
- Fixed in v1.5.2 (ownership): OFF restores each plane's exact original gains, never touches a plane VitaWarm did not tint, and leaves a plane alone if another writer has changed it. The watchdog still reapplies the tint after a system reset.
- The LCD startup checks, idle-dim protection, max-brightness hook, and clean unload.

## Known v1.5 bugs

| Area | Baseline |
|---|---|
| M1: unload | `module_stop` returns `0` when the worker wait times out. |
| Startup failure | `module_start` returns `0` when the worker cannot be created or started. |
| M2: null reference | The brightness hook crashes if its hook reference is null. |
| M3: log growth | An unwritable plane adds 60 `REAPPLY` lines per minute when logging is on. |
| Smaller issues | Invalid Kelvin input selects Red Light, planes can mismatch for one pass, brightness-hook failures are not rolled back or fully reported, failed hook releases lose their handles, and unload does not re-apply brightness. |
