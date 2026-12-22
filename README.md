# OnePlus Ace 5 Pro UEFI

Target: hummer, PKR110, board 24811, SM8750-AB, 16 GB RAM.

Install build dependencies, then build the firmware and Android boot image:

```sh
./setup_env.sh -p apt
python3 build_uefi.py -d hummer -r RELEASE
```

The output is `hummer.img`. The Boot Menu lists General, EFR, Mass, USB, FFU and Exit. General starts Windows. EFR starts the embedded Linux payload, including REC when packaged with `build.py -ow`. The matching device firmware files are required under `Binaries/hummer`.

## Windows ADSP firmware and quiet boot

WindowsBoot reads the Windows SYSTEM registry hive to locate the audio, GPU and NPU packages registered for the next normal boot. It uses `Select\Default` (or `Select\Current` when Default is absent), then the `ImagePath` values of the `sia9177`, `qcom_gpu` and `qcom_npu` services. Package paths are resolved on the same Windows volume; DriverStore is not enumerated and INF versions are not compared. Install the complete driver packages before booting.

The reader supports modern hive cells and HvLE transactions from `SYSTEM.LOG1` and `SYSTEM.LOG2`. Clean hives are read by cell; dirty hives are recovered in memory after log hash and sequence validation. Windows files are never modified. A damaged hive without usable logs or a missing service path leaves the corresponding firmware unavailable. Registry tests run with `python3 Platforms/OnePlus/hummerPkg/Applications/WindowsBoot/tests/run-registry.py`.

ADSP firmware is loaded from the registered audio package's `ADSP` subdirectory. Both DTB and main-image authentication metadata remain allocated until main-image authentication completes.

WindowsBoot has no console or serial debug output. The Boot Menu footer is `Vol Move`.

After rebuilding UEFI, create the combined boot image without regenerating rootfs:

```sh
cd /home/fuck/uefi_oneplus_ace5_pro
python3 build_uefi.py -d hummer -r RELEASE
cd /home/fuck/linux_oneplus_ace5_pro
python3 build.py -nr
```

The second command packages the already-built UEFI. Running only `build.py -nr` does not compile changed UEFI source.

When no boot option succeeds, the firmware enters Mass Storage. Exiting Mass Storage returns to Boot Menu; the volume-down shortcut still opens Boot Menu directly.

WindowsBoot connects internal storage controllers, loads the Windows EFI image once, then initializes PCIe and firmware. Missing boot files skip hardware initialization. GPU and CDSP share one ACPI table handle, and successful firmware starts are reused within the same UEFI session. SYSTEM hive queries use a 1 KB read cache with transaction-log recovery. Firmware boot options use direct device paths without reading and decompressing application images during registration.

WindowsBoot preserves the splash image already displayed by the Android bootloader. SimpleFbDxe saves the framebuffer before registering the console, and WindowsBoot restores that screen before starting the EFI loader and publishes its visible image through BGRT. The screen copy lives in RAM; no splash bitmap is embedded in the firmware. If the incoming framebuffer is black, Windows keeps its default boot logo. The behavior still needs verification on the phone.

## Windows sensors

ACPI enumerates the sensor HID bridge as `ACPI\HMRS0001`, native SensorsCx devices as `ACPI\HMRS0002`, and the AK09970 Hall sensor as `ACPI\HMRS0003`. Install both matching WoA sensor INFs with DISM before booting. No ROOT device creation or startup script is required. Sensor data still depends on the audio driver and `QcomSensors` service.

## Windows GPU firmware

The Windows GPU driver package installs the device-matched `gen80000_zap.mbn` through its INF into DriverStore. WindowsBoot reads ZAP from the directory containing the `qcom_gpu` service's registered driver binary. Install the complete GPU package with DISM or PnPUtil before booting this UEFI.

WindowsBoot uses the shared PIL loader to authenticate ZAP through PAS 13 in the reserved `0x9B09A000` / `0x2000` region. Only successful authentication enables `ACPI\HMRG0830`; a failed or missing image leaves the GPU node hidden and Windows boot continues. The node delivers the GPU/GMU/GPUCC/SMMU aperture and all GPU, GMU and SMMU interrupts. Repeat Windows boot attempts reuse successful authentication within the same UEFI session.

## Windows CDSP / NPU firmware

The `ACPI\HMRN8750` node exposes the SM8750 CDSP transport to `qcom_npu`. WindowsBoot locates that service's actual DriverStore package through the SYSTEM hive, shares `global_sync_mem` at `0x82600000` with HLOS and CDSP VMID 30, then authenticates split `CDSP/cdsp_dtb.*` through PAS `0x25` and `CDSP/cdsp.*` through PAS 18. Firmware regions are `0x9EB00000` / `0x80000` and `0x9D200000` / `0x1900000`, within the existing PIL reservation. Firmware is sourced from the PKR110 stock package, with provenance and hashes maintained in WoA's `fw/cdsp/source.json`.

The node remains visible for initial driver installation; `QSTA` reports successful authentication and the DSP ready state; `QERR` returns the firmware initialization error code used by the Windows driver. Missing or invalid firmware does not prevent Windows boot and does not report NPU readiness. APSS SMP2P and GLINK shared objects are prepared before PAS releases CDSP. The XO proxy clock and CO0 NSP interconnect are voted before boot, and authentication metadata is retained until DSP publishes ready. This provides the CDSP/FastRPC hardware channel; model inference requires an additional runtime.

## NTFS driver

`Binaries/hummer/External/NtfsDxe/NtfsDxe.efi` is built from [EfiFs](https://github.com/pbatard/efifs) at `0f1b63b92f61f23fe17697d24df7164f1d13fa1f`, GRUB at `f10ad08fa2a02dce95774c1b5caee38254b30531`, and gnu-efi at `3cf072ace613e4459a0308b06309f4072cf4aa36`. Apply EfiFs's `0001-GRUB-fixes.patch` and `0001-gnu-efi-fixes.patch` to their submodules, then apply `Binaries/hummer/External/NtfsDxe/ntfs-minimal.patch` with `patch -p1` from the EfiFs root. Build from a clean tree with:

```sh
make ARCH=aa64 CROSS_COMPILE=aarch64-linux-gnu- -j12 FILESYSTEMS=ntfs
```

Copy `src/ntfs_aa64.efi` to `Binaries/hummer/External/NtfsDxe/NtfsDxe.efi` before building UEFI. The patch retains the extension MFT record fix and NTFS compression support. It removes logging, progress callbacks, cache statistics and unused generic helpers, and links only the functions needed by this ARM64 NTFS driver.

Boot Menu and the graphics console share Inconsolata Regular from the AOSP Recovery 12 × 22 font atlas. The build embeds only the required 8-bit grayscale glyphs. A shared bitmap-font service blends their alpha values with text foreground/background colors, preserving antialiasing without a TTF or outline-font engine. Source attribution and the SIL OFL license are under `Resources/Fonts/Inconsolata`.

Keep Markdown documentation at the repository root.

## Windows Apps SMMU

ACPI enumerates Apps SMMU as `ACPI\HMRI8750` with its `0x15000000` / `0x100000` register resource. The standard `qcom_smmu` INF binds this System device and registers its boot-start service, including when injected offline with DISM. Windows `qcom_smmu` owns Apps SMMU stream routing and translation contexts. The NPU ACPI node exposes only SMEM, hardware mutex and IPCC resources. WindowsBoot no longer creates camera identity routes, and PlatformSec no longer creates video bypass routes. UFS and boot display routes remain firmware-owned; Windows device drivers request translated routes after the SMMU service starts.
