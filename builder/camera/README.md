# Camera source candidates

Patch `0006-softisp-cpu-nv12.patch` adds optional NV12 output to the pinned libcamera 0.7.2 CPU SoftISP when libyuv is available. It uses full-range sYCC conversion and validates the known output plane layout. This is an unreleased source candidate; a successful NDK build does not establish Android preview or capture.

Android gralloc import and preview plus JPEG capture still require device validation. Patch 0015 replaces tightly packed NV12 assumptions with gralloc layout queries and adds a narrowly selected minigbm BLOB path. Host tests and compilation do not establish correct mapping or photography on the target.

Patch `0007-jpeg-bounds-and-stride.patch` bounds the libjpeg destination, checks JPEG BLOB trailer capacity, and uses the configured source stride. Patch `0008-native-buffer-safety.patch` rejects missing plane descriptors and invalid capacities, and handles descriptor duplication failures without terminating the HAL. These patches passed a full Android NDK build. They do not establish correct Android buffer import, camera enumeration, preview or photo capture. Patch `0009-thumbnail-stride.patch` uses the configured NV12 stride for thumbnails, clears stale output on invalid input, and bounds geometry and plane access. Its host ASan/UBSan checks and full NDK build passed; actual Android buffer mapping remains unverified.

Patch `0010-camera-init-diagnostics.patch` reports the failing initialization stage, return value and, when available, stream format and size. It preserves the existing return values and release paths and does not log images. The patched source passed a full Android NDK build; the resulting HAL contains the diagnostic messages. It was exercised on KANO; camera initialization failed and this patch adds diagnostics rather than a camera fix.

## Focused host tests

Run the tests against an already-patched libcamera source tree and a host-built libyuv static library:

```sh
python3 tests/builder/camera-softisp-test.py \
  --source /path/to/libcamera-v0.7.2 \
  --libyuv-include /path/to/libyuv/include \
  --libyuv-library /path/to/libyuv-build/libyuv.a
```

Python 3 and a host C++17 compiler (`c++`) are required. The supplied libyuv must be compatible with the host compiler and the libcamera builder's pinned revision. Supply a library whose transitive dependencies do not require extra linker flags. The test does not download dependencies or verify their revision.

The script compiles the actual `configure`, stride and `process` method bodies with test stubs. It checks invalid and valid layouts, RGB smoke behavior, NV12 processing and errors; it also tests real libyuv color values, U/V order and padding guards. Temporary compiler outputs are removed on exit. These focused host tests do not replace a full Android NDK build, actual allocator integration, or device acceptance tests.

The JPEG and native-buffer checks also accept a patched libcamera source tree:

```sh
python3 tests/builder/camera-jpeg-test.py --source /path/to/libcamera-v0.7.2
python3 tests/builder/camera-native-buffer-test.py --source /path/to/libcamera-v0.7.2
python3 tests/builder/camera-thumbnail-test.py --source /path/to/libcamera-v0.7.2
```

The JPEG check requires an installed host libjpeg and `pkg-config`. It exercises the extracted encoder methods with padded NV12 input, real JPEG decoding, output canaries and capacity boundaries. The native-buffer check exercises extracted methods with backend stubs, including descriptor shortages, closed descriptors, duplication failures and ownership cleanup. Neither test downloads dependencies. They do not exercise the complete BLOB postprocessor or a real Android mapper.

The thumbnail check compiles extracted methods with buffer stubs and requires a host compiler with AddressSanitizer and UndefinedBehaviorSanitizer support. It checks padded NV12 input, scaling, invalid reconfiguration, dimensions and plane capacity. Sources and targets are limited to even dimensions of at most 8192 pixels per side.

Patch `0011-config-diagnostics.patch` logs the failed stream configuration (including color space, stride, frame size and buffer count) and the NV12 color-space rejection values. It changes diagnostics only. On KANO 0011 it reported NV12 320x240 rejected with RAW/Linear/Rec601/Full instead of sYCC; it does not itself fix the camera.

Patch `0012-camera-probe-colorspace.patch` clears stale color space when Android HAL probes a different pixel format, so pipeline validation can select an appropriate default. The CPU NV12 sYCC guard remains intact. The full Android NDK build and independent readback of all eight output files passed on 2026-11-08. Preview and capture remain unverified.

Patch `0013-fixed-sensor-duration.patch` adds an experimental fixed-duration mode for the KANO OV2740 sensor. It selects timing from the active sensor controls and reports the timing derived from those controls to Android. The Android NDK build and independent readback of all eight output files passed on 2026-11-08; the built source also includes patches 0011 and 0012. Camera preview and photography remain unverified.

Patch `0014-hal-buffer-probe.patch` resolves unspecified buffer counts in a separate Android HAL configuration before validating the requested streams. It keeps the generic pipeline unchanged and still rejects adjustments to the final configuration. The full Android NDK build and independent readback of eight output files passed on 2026-11-09. The 0014 image subsequently booted on KANO and reached the desktop without a PIN. Camera preview remained black: the HAL requested two NV12 streams, which the CPU debayer rejected. `tests/builder/camera-buffer-probe-test.py`, included in the builder test runner, checks mixed stream adjustments, patch application, repeat application, and incompatible or modified patch rejection.

Patch `0015-camera-multistream.patch` uses one internal NV12 source for compatible preview/JPEG combinations, with centered chroma-aligned preview scaling and shared-buffer lifetime management. It queries gralloc for NV12 plane layout and the logical JPEG BLOB capacity, and drains capture preparation and post-processing during flush. The BLOB query uses a private minigbm API only for the selected loaded module/dependency build IDs; the KANO vendor hook separately verifies both complete binary hashes before installing the overlay. A different vendor build is rejected until its ABI is examined. Build IDs select an ABI and are not cryptographic authentication.

The final 0015 patch passed a full Android NDK build on 2026-11-09. The 19 compiled simulation cases and the existing native-buffer, JPEG and thumbnail checks also passed.

Run `python3 tests/builder/camera-multistream-test.py` for patch application and compiled simulations of stream sharing, allocator failures, layout, fences and flush. This entry is included in the builder test runner. At the November 9 build, Android preview, photo capture and real flush timing still needed a device test. The camera overlay is disabled by default.

## Android 17 request metadata

On November 21, KANO booted the 0015 USB update in slot B. The stock Camera app opened one camera, showed a black preview and a current-user MediaStore query found no new image after a shutter press. The provider aborted while cloning the incoming capture request in `append_camera_metadata`. It failed again after suspend and resume. The crash report did not identify the rejected tag.

The 0016 build uses the paired tag definitions and type table from Android 17 r1. Independent binary comparison found all 348 standard tag IDs, names and types matched the target platform. The previous HAL contained 235. A native regression sends the same valid metadata packet through both catalogs. The old validator rejects its newer standard tag, and the 0016 implementation validates and clones it. Patch 0016 retains structural validation and logs the tag ID and expected and actual types on a type mismatch. Device acceptance for 0016 remains pending.

## Buffer descriptors, source stride, controls and black level (0017-0021)

On November 24 the 0016 HAL opened the camera on KANO, then failed every capture request before queueing (`-12`). The minigbm allocator on lapis returns one file descriptor per plane, plus an optional descriptor for its reserved region, and libcamera's generic Android buffer code accepted only a single descriptor. Patches 0017 (internal source buffers) and 0019 (Android output buffers) accept a handle when every plane descriptor refers to the same dma-buf, compared by device and inode with `fstat`; buffers whose planes really are separate are still rejected. Patch 0018 lays internal NV12 source buffers out with the stride the pipeline was configured with, after checking that this layout fits in the allocated buffer, because the allocator's stride (64-byte aligned rows) differed from the pipeline's configured NV12 stride (1928 bytes for 1924 pixels before 0023). Patch 0020 passes `ScalerCrop`, `FaceDetectMode` and `TestPatternMode` only when the camera supports them; otherwise `ControlList::set()` logs an error for each of them on every request (about 60 lines per second while previewing). Patch 0021 sets the OV2740 black level to the KANO sensor's measured pedestal: 16 at 10 bits (16.14, 15.99 and 15.90 at analogue gain 1, 2.8 and 11.4 in complete darkness). The tuning file's 0x40 came from a different module and clipped dark scenes to black.

The OV2740 sensor colour bars were reproduced on the KANO in preview and in a 1924×1092 JPEG on November 24. On November 27 the stock Camera on the signed 0023 test USB captured a recognizable room scene, a 1080p recording and a new photograph after suspend and resume. See [hardware verification](../../docs/VERIFICATION-v0.3.3.md) for test conditions and the remaining motion and stability checks.

Patch 0022 covers NV12 streams the pipeline writes into the app's buffers directly, which is any stream set without a JPEG stream to share an internal source, such as the Camera app's video mode. Three things broke them. The HAL assumed a packed layout instead of asking gralloc for it. It duplicated each plane descriptor separately. The software ISP then compared those descriptors by number and dropped every frame. With 0022, the HAL takes the NV12 layout from gralloc (`lock_ycbcr`) and refuses a buffer gralloc cannot describe. The ISP compares planes as buffers and writes with the buffer's own stride. A same-size JPEG (or a scaled YUV stream) is then made from that buffer, and its readers use the configured pitch. Patch 0023 therefore pads the pipeline's NV12 rows to 64 bytes like minigbm. On KANO minigbm gives 1984 bytes for 1924 pixels, and an app-style client (NDK camera2, YUV plus same-size JPEG) got a skewed 1924x1092 JPEG before 0023, with the colour bars shifted by 531 pixels between the top and bottom rows. On KANO, video mode went from 0 frames on all three 1920x1080 streams to a working preview, and a recording saved a 1920x1080 H.264 file with the colour bars. Patching now always starts from a fresh source tree: 0017-0023 change hunks of 0015, so the builder can no longer re-check a tree it has already patched.
