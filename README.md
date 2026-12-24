# VitaWarm

**VitaWarm** is a **warm color temperature plugin** for the PlayStation Vita and **includes features from Vitabright** 

> [!WARNING]
>
> VitaWarm has **only been tested on a PS Vita 2000 (Slim, LCD) running firmware 3.65 HENkaku/Enso**.
>
> **Please use it at your own risk with other Models and Firmwares**
>
> If the console does not boot normally: hold **L** while powering on. taiHEN then skips all plugins for that boot, and you can remove VitaWarm from `ur0:tai/config.txt`.

## Features

- Warm screen color filter (inspired by f.lux)
- 1500K to 6300K temperature range (approximate)
- Red Light mode
- No per-frame pixel processing (hardware filter, works in games and system UI)
- Quick Menu widget (inspired by PSVshellPlus & QuickMenuPlus)
- Lower LCD minimum brightness on Vita Slim (from Vitabright)
- Idle-dim protection (from Vitabright)
- 100% max brightness unlock (from Vitabright)
- Does not affect screenshots or screen recording

<p align="center">
  <img src="images/vitawarm-fez.gif" width="100%" alt="VitaWarm FEZ" />
</p>
<p align="center">
  <img src="images/vitawarm-quickmenu.gif" width="100%" alt="VitaWarm Quick Menu" />
</p>

## Installation & Guide

### Install

1. Download `VitaWarm-v1.5.4.skprx` and `VitaWarmMenu-v1.5.4.suprx` from the [v1.5.4 release](https://github.com/AgiLityOps/VitaWarm/releases/tag/v1.5.4).
2. Copy both files to `ur0:tai/` with VitaShell.
3. If Vitabright is installed, remove (or comment out) its line in `ur0:tai/config.txt`. VitaWarm replaces Vitabright on LCD models, and VitaWarm skips its brightness features if it detects Vitabright.
4. Open `ur0:tai/config.txt` and add the kernel plugin under `*KERNEL` and the menu plugin under `*main`:

   ```text
   *KERNEL
   ur0:tai/VitaWarm-v1.5.4.skprx
   *main
   ur0:tai/VitaWarmMenu-v1.5.4.suprx
   ```

5. Save the file and reboot.

### Where VitaWarm shows up in the Quick Menu

**Where you put the menu plugin under `*main` decides where it appears in the Quick Menu.**

- Put `ur0:tai/VitaWarmMenu-v1.5.4.suprx` **above** your other Quick Menu plugins, and VitaWarm shows up **near the top**.
- Put it **below** them, and VitaWarm shows up **near the bottom**.

VitaWarm near the top:

```text
*main
ur0:tai/VitaWarmMenu-v1.5.4.suprx
ur0:tai/PSVshellPlus.suprx
```

VitaWarm near the bottom:

```text
*main
ur0:tai/PSVshellPlus.suprx
ur0:tai/VitaWarmMenu-v1.5.4.suprx
```

### How to use

1. Hold the **PS** button to open the Quick Menu.
2. Tap the VitaWarm checkbox to turn the warm filter **ON** or **OFF**.
3. Use `-` and `+` to move between **`Red Light`** and **`1500K`**–**`6300K`**. Kelvin values are approximate because they have not been measured on a panel.
4. On a PS Vita Slim, the normal brightness slider now goes much dimmer at the bottom.

VitaWarm always starts **OFF** at **`2700K`** after a reboot. Settings are not saved.

### Removal and recovery

- **If the console does not boot normally:** hold **L** while powering on to disable taiHEN plugins for that boot, then remove the VitaWarm lines from `ur0:tai/config.txt`.
- **To uninstall:** delete both VitaWarm lines from `ur0:tai/config.txt`, delete the files, and reboot. The tint and the brightness table only live in memory, so a reboot restores Sony's defaults.

## How It Works & IFTU Registers

### Warm filter: IFTU Plane A and Plane B

The IFTU is the Vita's display/image controller. It has a color-conversion (CSC, color matrix) stage for each display plane. **Plane A (`0xE5020000`)** carries games and apps, and **Plane B (`0xE5021000`)** carries the system UI (Home screen, Quick Menu, lock screen), so VitaWarm programs both planes to tint the whole screen.

Each plane holds a 3×3 color matrix. The three **diagonal** entries are the red, green and blue gains: `+0x138` (R), `+0x148` (G) and `+0x158` (B). The gains are fixed-point numbers where `0x200` = 100%. VitaWarm writes only the green and blue gains from its color table and leaves the red gain at `0x200` (100%). In `Red Light` mode, green and blue are set to `0x000`.

```text
                 IFTU color matrix, one plane (offsets from the plane base)
        ┌────────────────────────────────────────────────────────────────────┐
        │  +0x100  plane/CSC enable flag  (must read 1 before any write)     │
        ├───────────────────┬───────────────────┬────────────────────────────┤
        │                   │  from R in        │  from G in   │  from B in   │
        ├───────────────────┼───────────────────┼──────────────┼──────────────┤
        │  to R out         │  +0x138  R gain   │  +0x13C      │  +0x140      │
        │  to G out         │  +0x144           │  +0x148  G   │  +0x14C      │
        │  to B out         │  +0x150           │  +0x154      │  +0x158  B   │
        └───────────────────┴───────────────────┴──────────────┴──────────────┘

  Plane A base 0xE5020000                      Plane B base 0xE5021000
  +-------------------------------+            +-------------------------------+
  | +0x138  R gain   0x200  [keep]|            | +0x138  R gain   0x200  [keep]|
  | +0x148  G gain   table  [WRT] |            | +0x148  G gain   table  [WRT] |
  | +0x158  B gain   table  [WRT] |            | +0x158  B gain   table  [WRT] |
  | +0x13C +0x140 +0x144          |            | +0x13C +0x140 +0x144          |
  | +0x14C +0x150 +0x154  (off-   |            | +0x14C +0x150 +0x154  (off-   |
  |   diagonal, read-only check)  |            |   diagonal, read-only check)  |
  +-------------------------------+            +-------------------------------+
        [WRT]  = written by VitaWarm: the selected color table value when ON, restored to the plane's saved original value (typically 0x200) when OFF
        [keep] = never written by VitaWarm (red stays at 100%)
```

Before updating each plane, VitaWarm checks that the display is powered and ready, that the plane's `+0x100` enable flag is 1, that the red gain is `0x200`, and that the six off-diagonal entries are 0. It then waits for vblank, repeats these checks, confirms that green and blue did not change during the wait, and writes. The original green and blue gains of each plane are saved before the first write and put back when the filter is turned off. If the display is asleep or a plane is inactive at that moment, the restore is retried about once per second until it is done. A plane that another plugin has changed is left alone.

### LCD brightness: table patch and hooks

On startup, the kernel plugin applies the LCD brightness features only if **all** of these checks pass:

1. The real firmware is 3.60 (table offset `0x1B00`) or 3.65–3.70 (table offset `0x1B48`). It reads the real version, so version spoofing does not matter.
2. The console is an LCD model (PS Vita Slim).
3. `vitabright`, `VitaBright`, or `VitaBrightEX` is not loaded.
4. The 17 bytes at the table offset in `SceLcd` match Sony's exact stock table (`31, 37, 43, …, 255`).

If any check fails, nothing is patched and the warm filter still works. If all pass, VitaWarm writes Vitabright's `1..255` curve with `taiInjectDataForKernel`. This changes `SceLcd` only in RAM, never on disk. It then re-applies the current brightness and installs the `ksceLcdSetBrightness` and `kscePowerSetDisplayMaxBrightness` export hooks. When the plugin is unloaded, both hooks are released and the table injection is released, which restores Sony's original 17 bytes. The current brightness is then applied again if the display is on.

## Credits & Inspiration

- [devnoname120/vitabright](https://github.com/devnoname120/vitabright) by **devnoname120**: the LCD lower-brightness curve, the idle-dim protection, and the max-brightness unlock.
- [f.lux](https://justgetflux.com/): the inspiration for a warm, eye-friendly night-time screen.
- [PSVshellPlus](https://github.com/GrapheneCt/PSVshellPlus) by **GrapheneCt**: popularized the Quick Menu plugin layout that VitaWarmMenu follows.
- [QuickMenuPlus](https://github.com/PsArchive/QuickMenuPlus) by **Cuevavirus**: further Quick Menu plugin work that inspired the menu integration.
- **VitaSDK**, **taiHEN**, **HENkaku**, **vita-headers**, and the **Vita Development Wiki** community, whose tools and documentation made this possible.

## How This Project Was Built

This project was developed from scratch with one strict rule: **change only one variable per test build**, prove each step safely in a normal test app first, and never ship untested assumptions to the kernel. Development was AI-assisted, with every hardware step verified on a real console. Build and test instructions are in [docs/BUILDING.md](docs/BUILDING.md).

### Prior art and choosing the IFTU color matrix

Before writing any code, existing PS Vita display plugins were reviewed to rule out riskier or heavier paths:

- **CPU framebuffer overlays** were too slow for real-time gameplay.
- **User-mode GPU frame tinting** glitched under heavy GPU load.
- **`sceLcdSetDisplayColorSpaceMode`** crashed the console.
- **`devnoname120/vitabright`** adjusts the LCD backlight PWM table (`SceLcd` brightness) without touching the IFTU display controller, solving brightness rather than color temperature.
- **`VitaBrightEX`** touches the IFTU, and **`originalflava/vitaflux`** is another community project for warm tinting on Vita. Rather than forking an existing plugin, a minimal implementation was written from the ground up so every register write could be verified directly on hardware.

### Step-by-step hardware reverse engineering

All probing and verification took place on a **PS Vita 2000 (Slim, LCD)** running **3.65 HENkaku/Ensō (spoofing 3.74)**:

1. **Stage 0: read-only IFTU probes (no writes).** The IFTU physical pages were mapped read-only to observe the default system state. This confirmed the hardware color matrix was already enabled (`+0x100 == 1`) and set to neutral (`0x200` on the three diagonals, `0x000` on all six off-diagonals).
2. **Stage 1: single-register write proof (`+0x158`).** Only `+0x158` was changed from `0x200` to `0x1B3` (about 85%), verified to hold, and restored to `0x200`. The resulting warm tint on Plane A confirmed the diagonal order is **Red (`+0x138`), Green (`+0x148`), Blue (`+0x158`)** and that **Plane A** carries games and apps.
3. **Stage 2: 30-second persistence and discovering Plane B.** The change was held for 30 seconds while switching through the Home screen, Control Panel, and lock screen. Those screens stayed untinted, confirming **Plane B (`0xE5021000`)** is the system UI layer and both planes must be written.
4. **Stage 3: isolating every channel, then tuning ~2700K.** Each diagonal gain was tested one at a time on both planes, then Green and Blue were combined with Red left at 100% for a clean **~2700K** tint.
5. **Stage 4: standalone `*KERNEL` plugin (beta).** Only the proven writes were moved into a kernel plugin toggled with Select + L + R, with vblank-synchronized writes, pre-write state checks, and a 1-second watchdog.

### From beta to v1.5

- **v1.1–v1.3: Quick Menu.** Added the `VitaWarmMenu` Quick Menu widget, followed by the `1500K`–`6300K` color temperature stepper and `Red Light` mode with the value centered between `-` and `+`. Each build was tested on hardware before the next step.
- **v1.4 Stage 1: read-only LCD probe.** A standalone read-only plugin logged the real firmware, LCD flag, whether Vitabright was loaded, and the 17 bytes at `0x1B48`. The first probe did not load because it imported a `SceModulemgrForKernel` function whose NID changed on 3.65. The second probe switched to `taihenModuleUtils` (`module_get_offset`), matching Vitabright, and confirmed real firmware 3.65, an LCD console, no Vitabright, and Sony's exact stock table.
- **v1.4 Stage 2: guarded RAM-only table write.** A standalone plugin with no hooks applied Vitabright's `1..255` curve only after all four checks passed, and the log confirmed the write and read-back.
- **v1.4.2: merge.** Combined the proven table patch with the idle-dim and max-brightness hooks into VitaWarm. Hardware testing confirmed idle-dim protection and a clean startup log.
- **v1.5: final polish.** Capped the boot-time log folder check at 30 seconds and published this repository.

### From v1.5 to v1.5.4

- **v1.5.1: recheck before every write.** After the vblank wait, display power, the plane enable flag, the red gain (`+0x138`), the six off-diagonals, and the green and blue values read before the wait are all checked again. If anything changed, the write is skipped.
- **v1.5.2: exact restore.** Each plane's original green and blue gains are saved and put back on OFF, including when a system reset is caught halfway. An OFF that cannot finish because the display is asleep or a plane is inactive is retried about once per second. The 1-second watchdog leaves a plane alone after another plugin changes it, until the next ON, OFF, or color change.
- **v1.5.3: kernel hardening.** Both planes always get the same color from a single table index, and `vitawarmSetKelvin` accepts only `0` and `1500`–`6300`. The brightness hooks handle a hook reference that is not set yet, a partial LCD hook install is rolled back, and the `LCD_INIT` log line reports the real result. Worker thread failures return `SCE_KERNEL_START_FAILED` or `SCE_KERNEL_STOP_FAIL`, and brightness is applied again on unload. Repeated `REAPPLY` lines are logged once, and the log is limited to 16,384 bytes per boot.
- **v1.5.4: menu reliability and uniform names.** Both plugins, their logs, and the documentation now use `v1.5.4` (the version field inside each plugin file holds only major and minor, so it reads `1.5`). All menu log file access moved from the Quick Menu UI thread to a background thread, with the same 16,384-byte limit and a 30-second folder check at boot. Startup is marked done only when the UI is ready, and incomplete menu rows are removed. The menu plugin refuses to unload if cleanup fails or if another plugin, such as PSVshellPlus, is first in the hook chain. Menu host tests were added to CI.

v1.5.1 passed sleep and wake on the PS Vita 2000, with the tint returning instantly on wake. v1.5.2, v1.5.3, and v1.5.4 were each run on the PS Vita 2000 (Slim, 3.65). The delayed OFF restore, startup failure, rollback, and live unload paths were checked only with host tests.
