<p align="center"><a href="README.md">rsBase</a> &nbsp;/&nbsp; Third-party notices</p>

# Third-party notices

rsBase is GPL-3.0-or-later (see `LICENSE`). It contains or links the following work by others. All of it is under
licenses that allow use in a GPL-3.0 program.

## Fonts (in the app)

- **Source Sans 3** (`app/native/assets/fonts/ss3-*.ttf`, subsets renamed to "rsBase Sans"), Adobe, SIL Open Font License 1.1 (`app/native/assets/fonts/OFL.txt`).
- **Noto Sans Math** subset with the chess annotation signs (`noto-math-symbols.ttf`), The Noto Project Authors,
  SIL Open Font License 1.1.
- **Noto Sans Devanagari** subsets for the Hindi interface (`noto-devanagari-*.ttf`), The Noto Project Authors,
  SIL Open Font License 1.1.

- **egui's built-in fonts**: Hack (MIT and Bitstream Vera), Ubuntu Light (Ubuntu Font License), Noto Emoji (SIL Open Font
  License 1.1) and emoji-icon-font (MIT). Their texts are in `licenses/egui-fonts` in the packages.

## Data in the app

- **Opening names** (`app/native/assets/data/openings.tsv`): lichess-org/chess-openings, CC0 1.0.
- **Board sounds** (`app/native/assets/sounds/`): made for rsBase by its author; under the same license as the code.

## Data that ships next to the app

The titled players' games (CC BY-SA 4.0), the opening book (CC BY-SA 4.0), the Lichess puzzle set (CC0) and the
Syzygy endgame tables are described with their sources and licenses in `databases/README.md`,
`engine/books/README.md` and `tablebases/README.md`. The nets are listed in `engine/NETS.md`.

## rsengine (C++)

rsengine is written for this project. The Syzygy probing code (`engine/src/tb/syzygy.cpp`) follows the published
decoding algorithm of Ronald de Man's table format, as implemented in Stockfish's `tbprobe.cpp` (GPL-3.0-or-later,
the Stockfish developers) and in Fathom (MIT); both licenses allow use in rsBase. Some search ideas are known
techniques also used in Stockfish and other engines (named where they are used in `engine/src/search`).
The zstd library is not built in: rsengine loads the system's
libzstd at run time when it is present (zstd is BSD-3-Clause / GPL-2.0).

The Windows builds contain the MinGW-w64 runtime, winpthreads and the GCC runtime libraries (GPL-3.0 with the GCC Runtime
Library Exception). The notices of the first two are in the `licenses` folder of the Windows packages.

## Rust crates (in the app)

The notices of the Rust standard library are in `licenses/rust-standard-library.html` in the packages.

Generated from `app/native/Cargo.lock` (every crate the app can be built with, on all three systems), grouped by the
license the crate declares. Where a crate offers a choice ("MIT OR Apache-2.0"), rsBase uses it under one of
them. The license texts are in `app/native/LICENSES-crates.txt` and in the `licenses` folder of the packages.

**MIT OR Apache-2.0** (177): accesskit 0.25.2, accesskit_atspi_common 0.21.2, accesskit_consumer 0.39.3, accesskit_ios 0.3.0, accesskit_macos 0.27.3, accesskit_unix 0.24.2, accesskit_windows 0.35.3, ahash 0.8.17, android-activity 0.6.1, arboard 3.7.0, arrayvec 0.7.9, as-raw-xcb-connection 1.0.1, async-broadcast 0.7.2, async-recursion 1.2.0, async-trait 0.1.92, bitflags 2.13.2, bumpalo 3.20.4, cc 1.14.0, cfg-if 1.0.5, core-foundation 0.9.4, core-foundation-sys 0.8.7, core-graphics 0.23.2, core-graphics-types 0.1.3, crc32fast 1.5.6, crossbeam-utils 0.8.23, dasp_sample 0.11.0, data-url 0.3.2, document-features 0.2.12, ecolor 0.38.0, eframe 0.38.0, egui 0.38.0, egui-wgpu 0.38.0, egui-winit 0.38.0, egui_glow 0.38.0, either 1.19.0, emath 0.38.0, enumflags2 0.7.12, enumflags2_derive 0.7.12, epaint 0.38.0, errno 0.3.15, euclid 0.22.14, fdeflate 0.3.7, find-msvc-tools 0.1.18, fixedbitset 0.5.9, flate2 1.1.11, font-types 0.12.7, futures-core 0.3.34, futures-io 0.3.34, futures-macro 0.3.34, futures-task 0.3.34, futures-util 0.3.34, getrandom 0.4.4, half 2.7.1, hashbrown 0.15.5, hashbrown 0.17.2, hermit-abi 0.5.3, hex 0.4.3, image 0.25.10, itertools 0.15.0, itoa 1.0.19, jni 0.22.4, jni-macros 0.22.4, jni-sys 0.3.1, jni-sys 0.4.1, jni-sys-macros 0.4.1, jobserver 0.1.35, js-sys 0.3.107, lazy_static 1.5.1, libc 0.2.191, litrs 1.1.0, lock_api 0.4.14, log 0.4.35, memmap2 0.9.12, naga 30.0.2, naga-types 30.0.2, ndk 0.9.0, ndk-context 0.1.1, ndk-sys 0.6.0+11769913, num-bigint 0.4.8, num-derive 0.4.2, num-integer 0.1.47, num-rational 0.4.2, num-traits 0.2.19, once_cell 1.21.4, ordered-stream 0.2.0, parking_lot 0.12.5, parking_lot_core 0.9.12, percent-encoding 2.3.2, petgraph 0.8.3, piper 0.2.5, pkg-config 0.3.34, png 0.18.1, pollster 1.0.3, polycool 0.4.0, proc-macro-crate 3.5.0, proc-macro2 1.0.107, profiling 1.0.18, quote 1.0.47, read-fonts 0.46.0, renderdoc-sys 1.1.0, rodio 0.23.0, roxmltree 0.21.2, rustc_version 0.4.1, rustversion 1.0.23, scopeguard 1.2.0, semver 1.0.28, serde 1.0.230, serde_core 1.0.230, serde_derive 1.0.230, serde_json 1.0.157, serde_repr 0.1.21, serde_spanned 1.1.3, shlex 2.0.1, signal-hook-registry 1.4.9, simdutf8 0.1.5, siphasher 1.0.5, skrifa 0.49.0, smallvec 1.16.6, smol_str 0.2.2, stable_deref_trait 1.2.1, static_assertions 1.1.0, syn 2.0.119, syn 3.0.10, tempfile 3.27.0, thiserror 1.0.69, thiserror 2.0.21, thiserror-impl 1.0.69, thiserror-impl 2.0.21, toml 1.2.3+spec-1.1.0, toml_datetime 1.1.3+spec-1.1.0, toml_edit 0.25.21+spec-1.1.0, toml_parser 1.1.7+spec-1.1.0, toml_writer 1.2.0+spec-1.1.0, unicode-segmentation 1.14.0, unicode-width 0.2.3, wasm-bindgen 0.2.130, wasm-bindgen-futures 0.4.80, wasm-bindgen-macro 0.2.130, wasm-bindgen-macro-support 0.2.130, wasm-bindgen-shared 0.2.130, web-sys 0.3.107, web-time 1.1.0, weezl 0.1.12, wgpu 30.0.2, wgpu-core 30.0.2, wgpu-core-deps-windows-linux-android 30.0.2, wgpu-hal 30.0.2, wgpu-naga-bridge 30.0.2, wgpu-types 30.0.2, windows 0.62.2, windows-collections 0.3.2, windows-core 0.62.2, windows-future 0.3.2, windows-implement 0.60.2, windows-interface 0.59.3, windows-link 0.101.0, windows-link 0.2.1, windows-numerics 0.3.1, windows-result 0.4.1, windows-strings 0.5.1, windows-sys 0.101.0, windows-sys 0.52.0, windows-sys 0.59.0, windows-sys 0.61.2, windows-targets 0.52.6, windows-threading 0.2.1, windows_aarch64_gnullvm 0.52.6, windows_aarch64_msvc 0.52.6, windows_i686_gnu 0.52.6, windows_i686_gnullvm 0.52.6, windows_i686_msvc 0.52.6, windows_x86_64_gnu 0.52.6, windows_x86_64_gnullvm 0.52.6, windows_x86_64_msvc 0.52.6, wl-clipboard-rs 0.9.5, x11rb 0.13.2, x11rb-protocol 0.13.2

**MIT** (101): alsa-sys 0.4.0, android-properties 0.2.2, block2 0.5.1, block2 0.6.2, bytes 1.12.2, calloop 0.13.0, calloop 0.14.5, calloop-wayland-source 0.3.0, calloop-wayland-source 0.4.2, cfg_aliases 0.2.2, combine 4.6.10, crunchy 0.2.4, dispatch 0.2.0, dlib 0.5.3, endi 1.1.1, extended 0.1.0, fax 0.2.7, float-cmp 0.9.0, glutin-winit 0.5.0, harfrust 0.15.0, imagesize 0.15.0, libm 0.2.16, libredox 0.1.25, memoffset 0.9.1, nom 8.0.0, objc-sys 0.3.5, objc2 0.5.3, objc2 0.6.5, objc2-app-kit 0.2.2, objc2-cloud-kit 0.2.2, objc2-contacts 0.2.2, objc2-core-data 0.2.2, objc2-core-image 0.2.2, objc2-core-location 0.2.2, objc2-encode 4.1.0, objc2-foundation 0.2.2, objc2-foundation 0.3.2, objc2-link-presentation 0.2.2, objc2-metal 0.2.2, objc2-quartz-core 0.2.2, objc2-symbols 0.2.2, objc2-ui-kit 0.2.2, objc2-uniform-type-identifiers 0.2.2, objc2-user-notifications 0.2.2, orbclient 0.3.55, os_pipe 1.2.4, phf 0.14.0, phf_generator 0.14.0, phf_macros 0.14.0, phf_shared 0.14.0, pico-args 0.5.0, quick-xml 0.41.0, redox_syscall 0.4.1, redox_syscall 0.5.18, redox_syscall 0.9.5, rfd 0.18.0, rgb 0.8.53, ruzstd 0.9.1, simd-adler32 0.3.10, slab 0.4.12, smithay-client-toolkit 0.19.2, smithay-client-toolkit 0.20.0, smithay-clipboard 0.7.3, strict-num 0.1.1, synstructure 0.14.0, tiff 0.11.3, tokio 1.54.1, tracing 0.1.44, tracing-attributes 0.1.32, tracing-core 0.1.37, tree_magic_mini 3.2.2, twox-hash 2.1.5, uds_windows 1.2.1, wayland-backend 0.3.17, wayland-client 0.31.15, wayland-csd-frame 0.3.0, wayland-cursor 0.31.14, wayland-protocols 0.32.13, wayland-protocols-experimental 20250721.0.1, wayland-protocols-misc 0.3.12, wayland-protocols-plasma 0.3.12, wayland-protocols-wlr 0.3.12, wayland-scanner 0.31.11, wayland-sys 0.31.11, winnow 1.0.5, winresource 0.1.34, x11-dl 2.21.0, xcursor 0.3.12, xkbcommon-dl 0.4.2, xml-rs 0.8.29, zbus 5.19.0, zbus-lockstep 0.5.2, zbus-lockstep-macros 0.5.2, zbus_macros 5.19.0, zbus_names 4.3.5, zbus_xml 5.2.1, zcheapstr 1.4.0, zmij 1.0.23, zvariant 5.15.1, zvariant_derive 5.15.1, zvariant_utils 4.2.0

**Apache-2.0 OR MIT** (51): async-channel 2.5.0, async-executor 1.14.1, async-io 2.6.0, async-lock 3.5.0, async-process 2.6.0, async-signal 0.2.15, async-task 4.8.0, atomic-waker 1.1.2, atspi 0.29.0, atspi-common 0.13.0, atspi-proxies 0.13.0, autocfg 1.5.1, bit-set 0.10.0, bit-vec 0.9.1, blocking 1.7.0, color 0.3.3, concurrent-queue 2.5.0, equivalent 1.0.3, event-listener 5.4.2, event-listener-strategy 0.5.4, fastrand 2.5.0, fearless_simd 1.3.0, fearless_simd_macros 0.1.0, filtra 0.1.1, filtra_core 0.1.1, filtra_kernels 0.1.1, filtra_types 0.1.1, futures-lite 2.7.0, glifo 0.5.0, indexmap 2.14.2, kurbo 0.13.1, linebender_resource_handle 0.1.1, multiversion_no_op 1.0.0, nohash-hasher 0.2.0, parking 2.2.1, peniko 0.6.1, pin-project 1.2.0, pin-project-internal 1.2.0, pin-project-lite 0.2.19, polling 3.12.0, portable-atomic 1.15.0, portable-atomic-util 0.2.8, resvg 0.51.0, rustc-hash 2.1.4, simd_cesu8 1.2.1, simplecss 0.2.2, svgtypes 0.16.2, usvg 0.51.0, uuid 1.29.3, vello_common 0.4.0, vello_cpu 0.4.0

**MIT/Apache-2.0** (14): bitflags 1.3.2, core_detect 1.0.0, coreaudio-rs 0.14.2, downcast-rs 1.2.1, foreign-types 0.5.0, foreign-types-macros 0.2.4, foreign-types-shared 0.3.1, guillotiere 0.7.0, plain 0.2.3, quick-error 2.0.1, scoped-tls 1.0.1, send_wrapper 0.6.0, type-map 0.5.1, version_check 0.9.5

**Zlib OR Apache-2.0 OR MIT** (13): bytemuck 1.25.2, bytemuck_derive 1.12.1, dispatch2 0.3.1, objc2-app-kit 0.3.2, objc2-audio-toolbox 0.3.2, objc2-avf-audio 0.3.2, objc2-core-audio 0.3.2, objc2-core-audio-types 0.3.2, objc2-core-foundation 0.3.2, objc2-core-graphics 0.3.2, objc2-io-surface 0.3.2, objc2-ui-kit 0.3.2, objc2-uniform-type-identifiers 0.3.2

**Apache-2.0** (12): accesskit_winit 0.34.3, codespan-reporting 0.13.1, cpal 0.18.2, gethostname 1.1.0, gl_generator 0.14.0, glutin 0.32.3, glutin_egl_sys 0.7.1, glutin_glx_sys 0.6.1, glutin_wgl_sys 0.6.1, khronos_api 3.1.0, unicode-general-category 1.1.0, winit 0.30.13

**MIT OR Apache-2.0 OR Zlib** (6): cursor-icon 1.2.0, glow 0.17.0, raw-window-handle 0.6.2, xkeysym 0.2.1, zune-core 0.5.4, zune-jpeg 0.5.15

**MPL-2.0** (5): symphonia 0.5.5, symphonia-codec-pcm 0.5.5, symphonia-core 0.5.5, symphonia-format-riff 0.5.5, symphonia-metadata 0.5.5

**Apache-2.0 WITH LLVM-exception OR Apache-2.0 OR MIT** (4): linux-raw-sys 0.12.1, linux-raw-sys 0.4.15, rustix 0.38.44, rustix 1.1.6

**Unicode-3.0** (4): yoke 0.8.4, yoke-derive 0.8.4, zerofrom 0.1.8, zerofrom-derive 0.1.8

**Zlib** (4): foldhash 0.1.5, foldhash 0.2.0, slotmap 1.1.1, zlib-rs 0.6.9

**Unlicense OR MIT** (3): byteorder-lite 0.1.0, memchr 2.8.4, winapi-util 0.1.11

**(MIT OR Apache-2.0) AND Unicode-3.0** (2): unicode-ident 1.0.27, unicode-properties 0.1.5

**Apache-2.0/MIT** (2): alsa 0.11.0, rustc-hash 1.1.0

**BSD-2-Clause OR Apache-2.0 OR MIT** (2): zerocopy 0.8.66, zerocopy-derive 0.8.66

**BSD-3-Clause** (2): tiny-skia 0.12.0, tiny-skia-path 0.12.0

**BSD-3-Clause OR Apache-2.0** (2): moxcms 0.8.2, pxfm 0.2.1

**BSD-3-Clause OR MIT OR Apache-2.0** (2): num_enum 0.7.6, num_enum_derive 0.7.6

**BSL-1.0** (2): clipboard-win 5.5.0, error-code 3.4.0

**MIT OR Zlib OR Apache-2.0** (2): miniz_oxide 0.8.9, miniz_oxide 0.9.1

**Unlicense/MIT** (2): same-file 1.0.6, walkdir 2.5.1

**(Apache-2.0 OR MIT) AND BSD-3-Clause** (1): encoding_rs 0.8.44

**(MIT OR Apache-2.0) AND OFL-1.1 AND Ubuntu-font-1.0** (1): epaint_default_fonts 0.38.0

**0BSD OR MIT OR Apache-2.0** (1): adler2 2.0.1

**Apache-2.0 AND MIT** (1): dpi 0.1.2

**Apache-2.0 OR GPL-2.0-only** (1): self_cell 1.3.0

**BSD-2-Clause** (1): arrayref 0.3.9

**BSD-2-Clause OR MIT OR Apache-2.0** (1): mach2 0.6.0

**ISC** (1): libloading 0.8.9

**MIT / Apache-2.0** (1): cgl 0.3.2

**MIT OR Apache-2.0 OR LGPL-2.1-or-later** (1): r-efi 7.2.0
