#### `~Should I Stay or Should I Go`

| Worick B. — Ren'Py Suite |
| :--- |
| Sexy Android toolkit for unpacking, packing, optimizing, and managing Ren'Py game assets directly on-device. |

## ✨ Features

| Feature | What it does |
| :--- | :--- |
| **Native UI & Performance** | Built with `NativeActivity`, OpenGL ES 3.0, `NanoVG`, and `KiraThorneUI`, running tasks asynchronously on efficiency cores (`nice 15`) with automatic screen wake-lock. |
| **RPA Archive Engine** | Unpacks and packs `RPA-3.0` archives (`audio.rpa`, `video.rpa`, `images.rpa`, `font.rpa`, `script.rpa`, `archive.rpa`) using native `zlib` compression and a custom C++ Pickle reader/serializer. |
| **Video Optimization** | In-memory transcoding (`FFmpeg 8.1 FOSS` + `libvpx` + `libopus`) to VP9 (`CRF 38`, capped at 1080p / 30fps) + Opus audio (`32 kbps`), skipping already-optimized `.webm` files. |
| **Image & Audio Tools** | Batch WebP conversion/restoration (`libwebp`), PNG/JPG optimization (`libimagequant` + `libjpeg-turbo`), and native audio transcoding (`libopus` / `libmp3lame`). |
| **Project Maintenance** | Lists file extensions, batch-renames `.rpy` scripts, cleans empty directories, and deletes files by category (`.rpy`, `.rpyc`, audio, or video). |
| **Architectures** | Compiled for `arm64-v8a` and `armeabi-v7a` (Android API 29+ / Target SDK 34). |
| **Disclaimer** | `A personal project, don't expect a dev master blaster (12" Version)`. |
