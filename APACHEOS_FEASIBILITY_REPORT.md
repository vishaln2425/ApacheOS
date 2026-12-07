# ApacheOS Feasibility Report: Porting Cheip OS to Lenovo Tab M7 LTE (`TB-7305X`)

**Project:** ApacheOS (Dedicated Motorcycle Infotainment Interface)  
**Target Device:** Lenovo Tab M7 LTE (`TB-7305X` / `7305X`)  
**Host:** MacBook Air M2  
**Target OS:** [Cheip OS](https://github.com/cheipstudio-cmyk/cheip-os) (Rust + Slint shell on postmarketOS & mainline Linux)  
**Investigation Mode:** Read-only (no device storage writes, flashing, or partition modifications performed)  
**Date:** December 7, 2026  

---

## Executive Summary & Go / No-Go Recommendation

> **RECOMMENDATION: NO-GO for porting Cheip OS / mainline Linux to the Lenovo `TB-7305X`.**

Direct read-only hardware inspection of the connected tablet (`HA1AD60G`) uncovered a critical hardware discrepancy compared to generic online spec sheets: **the tablet does not have an ARM Mali-T720 GPU.** Its actual GPU is an **Imagination Technologies PowerVR Rogue GE8100** (`OpenGL ES 3.2 build 1.10@5051533`).

Combined with the **MediaTek MT8765WB / MT6739** SoC having **zero mainline Linux kernel support** and Cheip OS's hard requirement for a **mainline kernel with DRM/KMS and a Mesa GPU driver**, porting Cheip OS to this tablet would require writing an entire SoC BSP (clocks, power domains, display controller, CONSYS Wi-Fi/BT/GPS) and reverse-engineering an unsupported PowerVR Series 8XE GPU driver from scratch.

**Recommended Path Forward:** Keep the stock **Android 9 Go + Linux 4.4.146+** kernel (which already provides hardware-accelerated PowerVR GE8100 OpenGL ES 3.2, `OMX.MTK.VIDEO.DECODER.AVC`, working Wi-Fi/BT/GPS/touch/audio) and build the ApacheOS motorcycle infotainment interface directly as a lightweight **Android Kiosk/Launcher** or **Open Headunit** receiver on the already-debloated tablet.

---

## 1. Hardware Identification (Confirmed via ADB)

All hardware values below were directly observed via read-only `adb shell` inspection on device `HA1AD60G`, and compared against the project assumptions:

| Component | Assumed / Online Spec | Confirmed On Device (`HA1AD60G`) | Verification Source |
| :--- | :--- | :--- | :--- |
| **Model / Product** | Lenovo Tab M7 LTE (`TB-7305X`) | `Lenovo TB-7305X` (`7305X`) | `getprop` (`ro.product.model`) |
| **SoC / Hardware** | MediaTek MT8765B | `MT8765WB` (`ro.hardware: mt8765`, `ro.board.platform: mt6739`) | `/proc/cpuinfo`, `getprop` |
| **CPU** | ARM Cortex-A53 | 4x ARM Cortex-A53 (`ARMv7 Processor rev 4 (v7l)`, `0xd03`) | `/proc/cpuinfo` |
| **GPU** | Mali-T720 MP1 | **Imagination Technologies PowerVR Rogue GE8100** (`OpenGL ES 3.2 build 1.10@5051533`) | `dumpsys SurfaceFlinger` |
| **Kernel** | Android 9 Go | `Linux 4.4.146+ #1 SMP PREEMPT Mon Dec 19 20:14:58 CST 2022 armv7l` | `uname -a` |
| **Userspace ABI** | `armeabi-v7a` | `armeabi-v7a, armeabi` (`ro.product.cpu.abilist64 = []`) | `getprop` |
| **RAM** | 1 GB | `927,608 kB` (~905 MB) physical + `695 MB` ZRAM (`ro.config.low_ram = true`) | `/proc/meminfo` |
| **Storage** | 16 GB | `12 GB` `/data` (`7.5 GB` free), `1.9 GB` `/`, `290 MB` `/vendor` | `df` |
| **Display** | 7" 1024x600 | `1024 x 600` @ 160 dpi (`mtkfb`) | `dumpsys` / `/sys/class/graphics/fb0` |
| **Build ID** | `TB-7305X_S100100_221219_ROW` | `Lenovo/LenovoTB-7305X/7305X:9/PPR1.180610.011/S100100_221219_ROW:user/release-keys` | `getprop` |

---

## 2. Kernel Compatibility

### Cheip OS Requirement
Per [PORTING.md](https://github.com/cheipstudio-cmyk/cheip-os/blob/main/docs/PORTING.md), Cheip OS strictly requires a **mainline Linux kernel** under postmarketOS:
> *"Downstream (vendor) kernels can't run the shell: it needs DRM/KMS and a Mesa GPU driver."*

### Mainline Linux & postmarketOS Status (MT8765B / MT6739)
- **Upstream Linux:** **Not supported.** Neither `mt6739` nor `mt8765` has an upstream device tree (`.dts`/`.dtsi`) or SoC driver suite in `arch/arm64/boot/dts/mediatek/` or `arch/arm/boot/dts/mediatek/`.
- **postmarketOS:** **Not supported.** The `TB-7305X` / `TB-7305F` has no port in postmarketOS. Other MT6739 devices in postmarketOS (e.g., Nokia 1 Plus) have only been attempted with downstream vendor 4.4 kernels (`testing`/archived), not mainline.
- **Vendor 4.4 Kernel Sources:**
  - Lenovo provides GPL kernel tarballs on the **Lenovo Open Source Portal** (`support.lenovo.com/solutions/ht511330`).
  - Community MediaTek `kernel-4.4` trees for MT6739 exist on GitHub (e.g., `Hadenix/android_kernel_alps-4.4`, `fukehan/kernel-4.4`, `mt6739/android_kernel_alcatel_macau`, `iscle/OrangePi_4G-IOT_Android_8.1_BSP`).
  - **Limitation:** These 4.4 trees are heavily patched MediaTek Android BSPs using `mtkfb` (not DRM/KMS), proprietary `pvrsrvkm` GPU modules, and out-of-tree `wmt_drv` connectivity drivers. They cannot run Cheip OS's Wayland/Slint stack.

---

## 3. Bootloader Compatibility & Partition Layout

### Confirmed Boot State
- **Bootloader Status:** **Already Unlocked** (`ro.boot.flash.locked = 0`, `ro.boot.verifiedbootstate = orange`, `sys.oem_unlock_allowed = 1`).
- **Boot Chain:** MediaTek `preloader_a` / `preloader_b` (`mmcblk0boot0`/`boot1`) → `lk` / `lk2` (MediaTek Little Kernel) + `tee1` / `tee2` (Trusty TEE) → `boot` (`mmcblk0p23`) + `dtbo` (`mmcblk0p25`).
- **Partition Scheme:** Non-A/B Android layout (`system` on `mmcblk0p29`, `vendor` on `mmcblk0p28`, `userdata` on `mmcblk0p31`, `recovery` on `mmcblk0p2`, `cache` on `mmcblk0p30`, `seccfg` on `mmcblk0p11`). No separate `vbmeta` partition is present in `by-name`, though `ro.boot.veritymode = enforcing` is active.

### Cheip OS Bootloader (`lk2nd`) Compatibility
- **`lk2nd` is NOT compatible.** `lk2nd` is built specifically for Qualcomm Snapdragon platforms and does not support MediaTek SoCs.
- Per Cheip OS `PORT-WITH-CLAUDE.md`, non-Qualcomm Android devices must boot Linux directly from the vendor `boot` partition (`fastboot flash boot boot.img`), without `lk2nd` or microSD dual-boot menus.
- **Recovery / Backup Tooling:** Unofficial TWRP exists (`mlm-games/twrp_lenovo_7305x_m7_mt8765_P`, with known `/data` decryption limitations), and MediaTek's BootROM (`BROM`) + `mtkclient` provides hardware-level backup and recovery capability.

---

## 4. GPU Compatibility

- **Expected (from prompt):** Mali-T720 MP1 → supported by mainline `panfrost` DRM + Mesa Gallium.
- **Actual (confirmed on device):** **PowerVR Rogue GE8100** (Series 8XE).
- **Mainline DRM & Mesa Status:** **Unsupported.**
  - The upstream Linux `drm/imagination` driver and Mesa `pvr` Vulkan driver only support select newer Rogue/Volcanic GPUs (e.g., AXE-1-16M, BXM-4-64, BXS-4-64).
  - PowerVR GE8100 has **no mainline Linux kernel driver** and **no Mesa OpenGL/Vulkan driver**.
- **Impact on Cheip OS:** Cheip OS's Slint shell (`shell/src/`) relies on GPU rendering (Skia/FemtoVG over DRM/KMS + Mesa) and Smithay Wayland composition. Without a Mesa driver, it is forced into CPU software rendering, which cannot deliver smooth 60 FPS infotainment UI on a 1.3 GHz quad-core Cortex-A53.

---

## 5. Driver Availability Audit

Evidence gathered from `/proc/device-tree/`, `/sys/bus/i2c/drivers/`, `/proc/modules`, and `/sys/class/power_supply/` on `HA1AD60G`:

| Subsystem | Observed Hardware / Driver on `TB-7305X` | Mainline Linux Driver Status |
| :--- | :--- | :--- |
| **Display** | `mtkfb` (MediaTek proprietary display pipeline) | **Missing.** No `mediatek-drm` / `mtk_disp` support for MT6739/MT8765. |
| **Touchscreen** | Goodix `gt9xx` (`0-005d` in `/sys/bus/i2c/drivers/gt9xx`) | **Partial.** Mainline `goodix_ts` exists, but requires custom DT bindings & GPIO/regulator setup. |
| **Wi-Fi / BT / GPS / FM** | MediaTek CONSYS (`consys@18070000`, `wifi@180f0000`) via out-of-tree `wmt_drv`, `wlan_drv_gen2`, `bt_drv`, `gps_drv`, `fmradio_drv` | **Missing.** Proprietary WMT/CONSYS combo architecture has no mainline `mt76` or upstream driver. |
| **Battery / Charger** | TI `bq2560x-charger` (`1-006b`) + MediaTek `battery` / `auxadc` | **Partial.** `bq256xx` charger driver exists upstream; MediaTek PMIC fuel gauge does not. |
| **Audio** | `audio@11220000` (`mt_soc_*_pcm`), I2C `speaker_amp`, `accdet` | **Missing.** No mainline ASoC platform/codec driver for MT6739. |
| **Sensors** | `MC34XX` accelerometer, `sx9310` SAR/cap sensor | **Partial.** `sx9310` exists in mainline IIO; `MC34XX` requires adaptation. |

---

## 6. 32-Bit Userspace vs. 64-Bit Linux Feasibility

- **Hardware Capability:** ARM Cortex-A53 is an ARMv8-A 64-bit core, **however**, Lenovo shipped `TB-7305X` with a **32-bit kernel (`armv7l`)** and **32-bit Android userspace (`armeabi-v7a`)**.
- **Hypothesis on 64-bit Boot:** On MediaTek MT6739/MT8765 Go devices, `preloader` and `tee1`/`tee2` (ATF/Trusty) often initialize the CPU in AArch32 (`SVC32`) mode, which would prevent booting a 64-bit (`aarch64`) Linux kernel without replacing/patching `preloader` and ATF (high brick risk).
- **Cheip OS Impact:** **Not a blocker by itself.** Cheip OS natively targets and builds `armv7` packages (used by the Lumia 735 and `lenovo-lxf-p5100`), and 32-bit `armv7` consumes less RAM than `aarch64` on a 1 GB device.

---

## 7. Memory Feasibility (1 GB RAM)

- **Usable RAM:** `927,608 kB` (~905 MB) + `695 MB` ZRAM.
- **Cheip OS Fit:** Cheip OS's Rust + Slint shell is explicitly engineered for 1 GB RAM devices (e.g., Lumia 735 and Lenovo Yoga Tab 3 `lenovo-lxf-p5100` both run on 1 GB RAM).
- **The Caveat:** That 1 GB feasibility assumes **GPU-accelerated rendering** via Mesa/DRM. On the `TB-7305X` without PowerVR GE8100 acceleration, CPU software rendering + Wayland compositor + navigation/Waydroid would overwhelm both CPU and memory.

---

## 8. Existing Related Projects

- **Cheip OS Supported Lenovo Device:** `devices/lenovo-lxf-p5100` (Lenovo Yoga Tab 3) is in Cheip OS, **but** it uses a Qualcomm **Snapdragon 210 (`msm8909`)** with **Adreno 304** (Freedreno Mesa driver) and `linux-postmarketos-qcom-msm8916` mainline kernel—completely different silicon from the Tab M7.
- **TB-7305X Community Projects:** Limited to TWRP (`twrp_lenovo_7305x_m7_mt8765_P`), Magisk root, and experimental Project Treble GSIs on XDA/GitHub. No mainline Linux or postmarketOS port exists.

---

## 9. Major Technical Blockers

1. **Blocker 1 (Critical): PowerVR GE8100 GPU.** No mainline Linux DRM driver and no Mesa OpenGL/Vulkan driver exist. Cheip OS requires Mesa + DRM/KMS.
2. **Blocker 2 (Critical): No Mainline SoC Support for MT6739 / MT8765WB.** No upstream DTS, clock, pinctrl, PMIC, or `mediatek-drm` display drivers exist. Vendor `4.4.146` kernel cannot run Cheip OS.
3. **Blocker 3 (High): Proprietary MediaTek CONSYS (`wmt_drv`).** Wi-Fi, Bluetooth, and GPS rely on out-of-tree binary-coupled 4.4 kernel modules with no mainline equivalent.

---

## 10. Recommended Technical Architecture

Given the hardware reality of the `TB-7305X`:

1. **For ApacheOS on this Lenovo Tab M7 (`TB-7305X`) — Recommended:**
   - **Keep the stock Linux `4.4.146+` kernel and Android 9 Go base** (already debloated and bootloader-unlocked).
   - **Leverage working hardware acceleration:** PowerVR GE8100 OpenGL ES 3.2, `OMX.MTK.VIDEO.DECODER.AVC` hardware video decoding, Wi-Fi/BT/GPS/touch/audio all work out of the box.
   - **Build the ApacheOS Infotainment UI as a dedicated Android Home/Launcher app** (Jetpack Compose / OpenGL / custom motorcycle dashboard + Open Headunit integration), which gives you full-screen motorcycle telemetry, maps, media, and zero e-waste without fighting missing Linux drivers.
2. **If you specifically want to run Cheip OS:**
   - Acquire a device with an **existing mainline kernel and Mesa GPU driver** (e.g., Qualcomm Snapdragon 400/410/210 like the Lenovo Yoga Tab 3 `lenovo-lxf-p5100` or Lumia 735 listed in Cheip OS).
