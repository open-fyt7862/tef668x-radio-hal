# tef668x-radio-hal

An open userspace driver for the NXP TEF668x (TEF6686 and relatives) car radio tuner on Linux and Android, and an
AIDL `broadcastradio` HAL on top of it. Written for the FYT UIS7862 head units, where the tuner sits at
address 0x64 on `/dev/i2c-4`, but nothing in the core library is board-specific.

Status: **early, untested on hardware.** The core library builds on macOS and Linux and for Android arm64, and its
unit tests pass against a simulated chip. The AIDL HAL in `android/` has **not been built in an AOSP tree**; see
[`android/README.md`](android/README.md). The bench test on a real unit has not run yet.

## What is here

| Path | What |
|---|---|
| `include/tef668x/transport.h`, `src/transport.cpp` | I2C transport. The Linux backend opens an i2c-dev node, sets the address **0x64 once**, and uses only `I2C_FUNCS`, `I2C_SLAVE`, plain `write()` and plain `read()` |
| `include/tef668x/commands.h`, `src/commands.cpp` | Command encoding: `[module, command, 1, 16-bit big-endian parameters]`, queries, raw start-up writes |
| `include/tef668x/radio_control.h`, `src/radio_control.cpp` | Power, reset and antenna lines through a board driver's sysfs files (`power`, `antenna`, `reset`, values `0`/`1`). The library never drives GPIOs itself |
| `include/tef668x/patch.h` | Start-up patch input (`PatchProvider`) and version selection |
| `include/tef668x/file_patch.h`, `src/file_patch.cpp` | `DirectoryPatchProvider`: reads `<version>.patch` and optional `<version>.lut` from a directory the user supplies (64 KiB limit per file) |
| `include/tef668x/elf_patch.h`, `src/elf_patch.cpp` | `ModulePatchProvider`: reads the patch and lookup table of set 1.02 or 2.05 from the stock tuner kernel module file, by symbol name, at runtime. The file is opened read-only as data (never loaded or mapped executable); a 64-bit little-endian relocatable ELF reader refuses a symbol that is missing, not unique, not a data object, outside its section, larger than 64 KiB or overlapping a relocation |
| `tools/tefctl.cpp`, `tools/cli.*` | `tefctl` bench tool: runs a sequence of commands (power-up, tune, seek, quality, RDS, mute, volume, power-down) in one process and stops at the first failure |
| `include/tef668x/tuner.h`, `src/tuner.cpp` | Power-up, patch upload, reference clock, activate, region settings, tune, step, seek, quality, RDS read, mute, volume, recovery, power-down |
| `include/tef668x/rds.h`, `src/rds.cpp` | RDS/RBDS decoder: PI, PTY, TP, TA, music/speech, PS, RadioText (A and B), AF (method A codes), clock time, RadioText+ title/artist/album |
| `include/tef668x/radio_core.h`, `src/radio_core.cpp` | `RadioCore`: the HAL's behaviour without Android types. Lazy power-up on the first tune, region presets, frequency checks, seek and step, RDS and signal polling with change-only reports, keep-alive and idle power-down, vendor parameters `tef668x.power`, `tef668x.status`, `tef668x.region` |
| `android/` | AIDL `IBroadcastRadio/amfm` service (a thin adapter around `RadioCore` on one worker thread), init `.rc`, VINTF fragment, feature XML, SELinux policy. Built by `Android.bp` in an AOSP tree only |
| `tests/` | Host unit tests with googletest against a simulated chip, fake lines, a fake clock and a fake syscall layer |

Reading the module's boot settings table is not implemented: the HAL applies its own settings
(`Tuner::setBootSettings`).

## Bench tool

```sh
tefctl --patch-dir /sdcard/tef up tune 98.1 quality rds 20 wait 30 down
tefctl --patch-module /mnt/vendor/socko/nxp685x_fm.ko up id   # patch read from the stock module file
tefctl --control none attach quality      # lines held by another driver, chip already running
tefctl --timing reset_hold=500 up id      # correct a power-up wait without rebuilding
```

`tefctl --help` lists every option and command. There is no option for an I2C address. `--control none` skips the
line commands, for a unit where another driver holds the tuner lines; on such a unit stop that driver's user first,
since two programs must not drive the tuner at once. Exit status: 0 all commands passed, 1 a command failed (the
line says which and why), 2 bad arguments or the I2C device could not be opened.

## No vendor bytes

This repository contains **only original code and text**. It ships no NXP or FYT patch, lookup table or settings
table, and no decompiled code. The start-up patch is NXP's and must come from the device at runtime (for example the
stock tuner module file on a read-only partition) or from a file the user supplies. Tests use synthetic bytes. The
module's table names (`PatchByteValues`, `LutByteValues`, `PatchByteValues205`, `LutByteValues205`) appear in the code
only so the reader can find the tables. One optional test reads a real module when `TEF668X_TEST_MODULE` names its
path; it checks sizes only and prints no bytes.

## Safety rules the code enforces

- One I2C address (0x64) as a constant; no API takes an address. No `I2C_RDWR`, `I2C_SLAVE_FORCE` or SMBus ioctls.
  A test fails on any other ioctl or a second `I2C_SLAVE`.
- A read is a write of `[module, command, 1]`, a STOP, then a plain read. Whether every TEF668x accepts the STOP
  is to be confirmed on the bench.
- No I2C traffic before the power and reset lines are set.
- All waits are parameters (`PowerTimings`), not constants.

## Build and test (host)

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/tef668x_tests
```

googletest v1.15.2 is downloaded by CMake (pinned by SHA-256).

## Build for Android (NDK)

```sh
cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DTEF668X_BUILD_TESTS=OFF
cmake --build build-android
```

## Assumptions to confirm on hardware

These come from the public TEF668x interface as used by open receiver firmware, not from tests on our board:

- Operation status 0 means boot state (needs the patch); non-zero after the start command.
- The chip may answer Get_Identification before the patch; if it does not, version 1.02 is assumed.
- Get_RDS_Data status bit 15 means "new group"; the error word holds 2 bits per block, A in bits 15-14.
- Quality data scaling: level 0.1 dBuV, USN and WAM 0.1 %, offset and bandwidth 0.1 kHz.
- Reference clock 4 MHz, type 0, on the FYT UIS7862 board.

## Licence

Apache-2.0, see `LICENSE`.
