# AIDL broadcastradio HAL

`android.hardware.broadcastradio-service.tef668x` serves `android.hardware.broadcastradio.IBroadcastRadio/amfm`
(Android 14 and later look up only `amfm` and `dab`).

**Status: not built.** These files need an AOSP tree; nothing here has been compiled against the real generated
AIDL headers, run on a device or checked by the SELinux compiler. The behaviour is in `RadioCore`
(`src/radio_core.cpp`), which the host tests cover. The adapter was only compile-checked on a Mac against
hand-written stand-ins for the AIDL types.

## Files

| File | What |
|---|---|
| `hal/BroadcastRadio.{h,cpp}` | The AIDL service. Converts types and runs `RadioCore` on one worker thread; polls RDS and signal every 100 ms while powered |
| `hal/main.cpp` | Registers the service first, then opens `/dev/i2c-4` on the worker thread. Errors reach clients through `onTuneFailed` and `tef668x.status`; the service never exits on them |
| `android.hardware.broadcastradio-service.tef668x.rc` | Init service `vendor.broadcastradio-tef668x`, user and group `vendor_fmradio`, no capabilities |
| `android.hardware.broadcastradio-service.tef668x.xml` | VINTF fragment, instance `amfm`. Set `<version>` to the newest frozen version in the pinned tree |
| `android.hardware.broadcastradio.xml` | Feature flag, installed to `/vendor/etc/permissions/` |
| `sepolicy/vendor/` | Domain `hal_broadcastradio_tef668x` and the binary's label. Uses the board types `i2c4_device`, `sysfs_fyt_radio`, `fyt_socko_file`, which the board policy declares |
| `../Android.bp` | `libtef668x`, the service, the feature XML, and `tefctl` |

## Inputs

| Input | Path |
|---|---|
| Tuner bus | `/dev/i2c-4`, address 0x64 only (enforced in `LinuxI2cTransport`) |
| Control lines | `/sys/devices/platform/fyt-ioctrl/radio/{power,antenna,reset}` |
| Start-up patch | `/mnt/vendor/socko/nxp685x_fm.ko`, read as data. Or a directory set in `ro.vendor.tef668x.patch_dir` holding `<version>.patch` and `<version>.lut` |

## What the HAL does and does not do

| AIDL call | Behaviour |
|---|---|
| `tune` | AM/FM frequency selectors only (`AMFM_FREQUENCY_KHZ`, primary or secondary). Frequencies outside the region give `NOT_SUPPORTED`, off the channel raster `INVALID_ARGUMENTS`. Powers the chip up on first use |
| `seek`, `step` | Search or step in the current band. A seek that finds nothing reports `onTuneFailed(TIMEOUT)` and returns to the start frequency |
| `cancel` | Drops queued requests with `CANCELED`. A seek already running finishes |
| `getAmFmRegionConfig` | The current region (both `full` values) |
| `setParameters` / `getParameters` | `tef668x.power` (`1` keep-alive, `0` power down), `tef668x.status` (read-only), `tef668x.region` (`EUROPE`, `AMERICAS`, `JAPAN`, `ITU1`, `ITU2`). A region change while powered boots the chip again |
| `ProgramInfo` | PI as a secondary id, PS, RadioText, RT+ title/artist/album, PTY (RDS or RBDS), TP/TA flags, signal quality 0-100 from the level, RDS clock in vendorInfo `tef668x.rds.ct` |
| Program list, config flags, announcements, DAB, images | `NOT_SUPPORTED` or empty |
| Audio, mute, focus | Never. Audio source and mute belong to LibreHU-service |

Power-down happens on `tef668x.power=0`, on `unsetTunerCallback`, or after 180 s without a keep-alive or tune.

## Not done yet

- Watching the kernel's `power` attribute (`POLLPRI`) to notice a power drop the HAL did not make. Today the HAL
  notices on the next I2C error and recovers.
- Stereo indicator (`FLAG_STEREO`): the quality status bits are not decoded yet.
- `getParameters` and `getAmFmRegionConfig` wait for a running seek to finish (up to a few seconds).
- To check in the pinned tree: the `service_contexts` entry for `IBroadcastRadio/amfm`, the
  `latest_android_hardware_broadcastradio_ndk_static` defaults name, and the policy compiling with the board types.
