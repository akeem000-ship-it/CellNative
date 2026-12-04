# Third-party components

| Component | License | Where |
|-----------|---------|-------|
| [ps3recomp](https://github.com/sp00nznet/ps3recomp) (Ned Heller / sp00nznet) | MIT | changes in `patches/`; built into `bundle/ps3recomp` |
| [SDL 2](https://github.com/libsdl-org/SDL) | zlib | Android Java glue in `player/java/org/libsdl/app`; `bundle/sdl-android` |
| [glslang](https://github.com/KhronosGroup/glslang) | BSD-3-Clause and others (see its LICENSE.txt) | `bundle/glslang-android` |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | Apache-2.0 / MIT | `bundle/vulkan-headers` |
| [lsfg-vk](https://github.com/PancakeTAS/lsfg-vk) (Android port by FrankBarretta) | MIT, see `lsfg/LICENSE-lsfg-vk.md` | patch in `lsfg/`; optional `player/lib` |
| Python 3.12 (Windows installer only) | PSF | packed by the installer |
| Pillow (Windows installer only) | MIT-CMU | packed by the installer |

Downloaded by `cellnative.py setup` under their own licenses, not redistributed here: the Android NDK and
SDK build tools (Android SDK license), Eclipse Temurin JRE (GPLv2 with Classpath Exception), CMake (BSD-3),
Ninja (Apache-2.0). RPCS3 (GPLv2) is used, if present, only as an external program to decrypt EBOOT files.

No Lossless Scaling code or shaders are included: frame generation uses the user's own Lossless.dll.
