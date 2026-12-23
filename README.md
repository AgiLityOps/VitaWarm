# VitaWarm

**VitaWarm** is an **f.lux-like warm color temperature plugin** for the PlayStation Vita and a **replacement for Vitabright**. It combines a hardware warm color filter (including a pure **Red Light** mode), controlled from a native Quick Menu widget, with Vitabright's LCD lower-brightness features for the PS Vita Slim, all in one plugin pair.

It is made of two taiHEN plugins:

- `VitaWarm-v1.5.skprx`: the `*KERNEL` plugin that applies the warm filter and the LCD brightness features.
- `VitaWarmMenu-v1.5.suprx`: the `*main` plugin that adds the VitaWarm widget to the PS Vita Quick Menu.

---

## Warning

> [!WARNING]
> **Hardware and firmware compatibility**
>
> VitaWarm v1.5 has **only been tested on a PS Vita 2000 (Slim, LCD) running firmware 3.65 HENkaku/Ensō (version-spoofed to 3.74)**.
>
> It has **not** been tested on the PS Vita 1000 (OLED), the PlayStation TV, or any other firmware version. This is a kernel plugin that writes display-controller (IFTU) registers directly and patches the LCD brightness table inside `SceLcd` in RAM. **Use it at your own risk.**
>
> **If the console does not boot normally:** hold **L** while powering on. taiHEN then skips all plugins for that boot, and you can remove VitaWarm from `ur0:tai/config.txt`.

---

## Features

### Hardware Warm Color Filter: `1500K`–`6300K` + `Red Light`
**From:** original VitaWarm feature, inspired by **f.lux**.

- 25 Planckian color temperature steps from **`1500K`** to **`6300K`** in 200 K steps. The default is **`2700K`**.
- **`Red Light`** mode: red = 100%, green = 0%, blue = 0%, for the darkest nights.
- Implemented by writing the green and blue gain registers of the hardware **IFTU** color matrix (CSC). The display hardware does the tinting, so there is **no FPS impact**, and it works in both games/apps and the system UI.
- The filter **starts OFF** after every boot. While it is on, a 1-second watchdog re-applies the tint if the system resets the registers (for example after sleep/wake).

### Quick Menu Integration (`VitaWarmMenu`)
**From:** original VitaWarm feature, following the Quick Menu plugin pattern popularized by **PSVshellPlus** and **QuickMenuPlus**.

- A native PS Vita Quick Menu widget with a Sunset Horizon icon, an ON/OFF checkbox, and a `-` / `+` stepper with the current Kelvin value (or `Red Light`) centered between the buttons.
- Designed to coexist cleanly alongside PSVshellPlus and QuickMenuPlus.
- The menu plugin only talks to the kernel plugin through its `VitaWarmKernel` syscalls. It never touches display registers itself.

### Lower LCD Minimum Brightness (PS Vita Slim, PCH-2000)
**From:** **Vitabright** (`devnoname120/vitabright` v2.0).

- Replaces Sony's stock 17-step LCD brightness table (`31..255`) in `SceLcd` RAM with Vitabright's curve (`1..255`). The lowest value is `1`, so the screen never goes completely dark.
- Always active while the plugin is loaded on supported LCD consoles (firmware 3.60 and 3.65–3.70), after strict runtime checks. On other hardware or firmware it is skipped and only the warm filter runs.

### Idle-Dim Protection (`ksceLcdSetBrightness` hook)
**From:** **Vitabright** (`devnoname120/vitabright`).

- When the Vita sits idle, Sony dims the screen to level `25`. If you had lowered the brightness below `25` with the lower-brightness curve, that "dim" would actually make the screen brighter.
- This hook keeps your current darker level instead. Normal slider changes, sleep, and wake pass through untouched.

### 100% Max Brightness Unlock (`kscePowerSetDisplayMaxBrightness` hook)
**From:** **Vitabright** (`devnoname120/vitabright`).

- Some games and apps cap the maximum brightness at about 77%. This hook keeps the cap at 100% (`0x10000`) so the full brightness range stays available.
- Unlike the original Vitabright, VitaWarm releases this hook when it is unloaded.

### Optional Diagnostic Logging
**From:** original VitaWarm feature.

- Writes nothing to the SD card unless the folder `ux0:data/VitaWarm/` exists.
- If that folder exists, the kernel plugin appends short lines to `ux0:data/VitaWarm/vitawarm_v1_5_0.txt` (the LCD startup result, `ON`/`OFF`, and rare re-applies). There are no background writes while it runs normally.
- The boot-time check for that folder is capped at 30 seconds (new in v1.5), so the plugin stops checking if the folder does not exist.

---

## Installation & Guide

### Install

1. Download `VitaWarm-v1.5.skprx` and `VitaWarmMenu-v1.5.suprx` from the [v1.5 release](https://github.com/AgiLityOps/VitaWarm/releases/tag/v1.5).
2. Copy both files to `ur0:tai/` with VitaShell.
3. If Vitabright is installed, remove (or comment out) its line in `ur0:tai/config.txt`. VitaWarm replaces Vitabright on LCD models, and VitaWarm skips its brightness features if it detects Vitabright.
4. Open `ur0:tai/config.txt` and add the kernel plugin under `*KERNEL` and the menu plugin under `*main`:

   ```text
   *KERNEL
   ur0:tai/VitaWarm-v1.5.skprx
   *main
   ur0:tai/VitaWarmMenu-v1.5.suprx
   ```

5. Save the file and reboot.

### Where VitaWarm shows up in the Quick Menu

**Where you put the menu plugin under `*main` decides where it appears in the Quick Menu.**

- Put `ur0:tai/VitaWarmMenu-v1.5.suprx` **above** your other Quick Menu plugins, and VitaWarm shows up **near the top**.
- Put it **below** them, and VitaWarm shows up **near the bottom**.

VitaWarm near the top:

```text
*main
ur0:tai/VitaWarmMenu-v1.5.suprx
ur0:tai/PSVshellPlus.suprx
```

VitaWarm near the bottom:

```text
*main
ur0:tai/PSVshellPlus.suprx
ur0:tai/VitaWarmMenu-v1.5.suprx
```

### How to use

1. Hold the **PS** button to open the Quick Menu.
2. Tap the VitaWarm checkbox to turn the warm filter **ON** or **OFF**.
3. Use `-` and `+` to move between **`Red Light`** and **`1500K`**–**`6300K`**.
4. On a PS Vita Slim, the normal brightness slider now goes much dimmer at the bottom.

### Removal and recovery

- **If the console does not boot normally:** hold **L** while powering on to disable taiHEN plugins for that boot, then remove the VitaWarm lines from `ur0:tai/config.txt`.
- **To uninstall:** delete both VitaWarm lines from `ur0:tai/config.txt`, delete the files, and reboot. The tint and the brightness table only live in memory, so a reboot restores Sony's defaults.

---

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
        [WRT]  = written by VitaWarm: the selected color table value when ON, restored to 0x200 when OFF
        [keep] = never written by VitaWarm (red stays at 100%)
```

Before every write, VitaWarm checks that the display is powered and ready, that the plane's `+0x100` enable flag is 1, and that the six off-diagonal entries are 0. It waits for vblank before writing. When the filter is turned off, a gain is restored only if it still holds one of VitaWarm's own values.

### LCD brightness: table patch and hooks

On startup, the kernel plugin applies the LCD brightness features only if **all** of these checks pass:

1. The real firmware is 3.60 (table offset `0x1B00`) or 3.65–3.70 (table offset `0x1B48`). It reads the real version, so version spoofing does not matter.
2. The console is an LCD model (PS Vita Slim).
3. `vitabright`, `VitaBright`, or `VitaBrightEX` is not loaded.
4. The 17 bytes at the table offset in `SceLcd` match Sony's exact stock table (`31, 37, 43, …, 255`).

If any check fails, nothing is patched and the warm filter still works. If all pass, VitaWarm writes Vitabright's `1..255` curve with `taiInjectDataForKernel`. This changes `SceLcd` only in RAM, never on disk. It then re-applies the current brightness and installs the `ksceLcdSetBrightness` and `kscePowerSetDisplayMaxBrightness` export hooks. When the plugin is unloaded, both hooks are released and the table injection is released, which restores Sony's original 17 bytes.

---

## Credits & Inspiration

- [devnoname120/vitabright](https://github.com/devnoname120/vitabright) by **devnoname120**: the LCD lower-brightness curve, the idle-dim protection, and the max-brightness unlock.
- [f.lux](https://justgetflux.com/): the inspiration for a warm, eye-friendly night-time screen.
- [PSVshellPlus](https://github.com/GrapheneCt/PSVshellPlus) by **GrapheneCt**: popularized the Quick Menu plugin layout that VitaWarmMenu follows.
- [QuickMenuPlus](https://github.com/Cuevavirus/quickmenuplus) by **Cuevavirus**: further Quick Menu plugin work that inspired the menu integration.
- **VitaSDK**, **taiHEN**, **HENkaku**, **vita-headers**, and the **Vita Development Wiki** community, whose tools and documentation made this possible.

---

## How This Project Was Built

VitaWarm was built from scratch with a strict rule: **change only one variable per test build**, prove it safely in a normal test app first, and never ship guesswork to the kernel. It was built with AI assistance, with every hardware step checked on a real console.

### Prior art and why we chose the IFTU color matrix

Before writing any code, we studied existing PS Vita display plugins and ruled out riskier or heavier paths:

- **CPU framebuffer overlays** were too slow for real-time gameplay.
- **User-mode GPU frame tinting** glitched under heavy GPU load.
- **`sceLcdSetDisplayColorSpaceMode`** crashed the console.
- **`devnoname120/vitabright`** adjusts the LCD backlight PWM table (`SceLcd` brightness) and never touches the IFTU display controller, so it solves brightness rather than color temperature.
- **`VitaBrightEX`** does touch the IFTU, and **`originalflava/vitaflux`** is another community project tackling warm tinting on Vita. Rather than forking an existing plugin, we chose to build a minimal plugin from the ground up so every register write could be verified directly on hardware.

### Step-by-step hardware reverse engineering

All probing and verification were done on a **PS Vita 2000 (Slim, LCD)** running **3.65 HENkaku/Ensō (spoofing 3.74)**:

1. **Stage 0: read-only IFTU probes (no writes).** Mapped the IFTU physical pages read-only to observe what the system already does. This confirmed the hardware color matrix was already enabled (`+0x100 == 1`) and set to neutral (`0x200` on the three diagonals, `0x000` on all six off-diagonals).
2. **Stage 1: single-register write proof (`+0x158`).** Changed only `+0x158` from `0x200` to `0x1B3` (about 85%), verified it held, and restored it to `0x200`. The warm tint on Plane A proved the diagonal order is **Red (`+0x138`), Green (`+0x148`), Blue (`+0x158`)** and that **Plane A** carries games and apps.
3. **Stage 2: 30-second persistence and discovering Plane B.** Held the change for 30 seconds while switching through the Home screen, Control Panel, and lock screen. Those screens stayed untinted, which proved **Plane B (`0xE5021000`)** is the system UI layer, so both planes must be written.
4. **Stage 3: isolating every channel, then tuning about 2700 K.** Tested each diagonal gain one at a time on both planes, then combined Green and Blue while leaving Red at 100% for a clean **about 2700 K** tint.
5. **Stage 4: standalone `*KERNEL` plugin (beta).** Moved only the proven writes into a kernel plugin toggled with Select + L + R, with vblank-synchronized writes, pre-write state checks, and a 1-second watchdog.

### From beta to v1.5

- **v1.1–v1.3: Quick Menu.** Added the `VitaWarmMenu` Quick Menu widget, then the color temperature stepper from `1500K` to `6300K` plus `Red Light`, with the value centered between the `-` and `+` buttons. Each build was tested on hardware before the next step.
- **v1.4 Stage 1: read-only LCD probe.** A separate read-only plugin logged the real firmware, the LCD flag, whether Vitabright was loaded, and the 17 bytes at `0x1B48`. The first probe did not load because it imported a `SceModulemgrForKernel` function whose NID changed on 3.65. The second probe used `taihenModuleUtils` (`module_get_offset`), like Vitabright, and confirmed real firmware 3.65, an LCD console, no Vitabright, and Sony's exact stock table.
- **v1.4 Stage 2: guarded RAM-only table write.** A separate standalone plugin with no hooks applied Vitabright's `1..255` curve only after all four checks passed, and the log confirmed the write and read-back.
- **v1.4.2: merge.** Merged the proven table patch plus the idle-dim and max-brightness hooks into VitaWarm. Hardware testing confirmed the idle-dim protection and a clean startup log.
- **v1.5: final polish.** Capped the boot-time log folder check at 30 seconds and published this repository.
