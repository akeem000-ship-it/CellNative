# Frame generation (Lossless Scaling) in the CellNative phone app

`player/lib/liblsfg-vk.so` is lsfg-vk (MIT) from FrankBarretta/lsfg-vk-android at the
commit in `UPSTREAM_COMMIT`, with `lsfg-vk-android-cellnative.patch` applied (on Android a
failed shader extraction turns frame generation off instead of ending the game). Its dxbc
submodule came from GameNative/dxbc at the same commit the tree pins (the original repo is gone).

Built with the NDK (r28c, arm64-v8a, android-31):

    cmake -S lsfg-vk-android -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<ndk>/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-31 -DCMAKE_BUILD_TYPE=Release -DLSFGVK_ANDROID_WINE=ON \
      -DCMAKE_CXX_FLAGS="-I<vulkan-headers>/include -DVK_USE_PLATFORM_ANDROID_KHR" \
      -DCMAKE_C_FLAGS="-I<vulkan-headers>/include -DVK_USE_PLATFORM_ANDROID_KHR"
    ninja -C build lsfg-vk && llvm-strip build/liblsfg-vk.so

`libVkLayer_LS_frame_generation.so` is `android_layer_shim.cpp`: the entry points Android's
Vulkan loader looks for in an app's own layer libraries.

No Lossless Scaling code or shaders are included: the shaders come from the user's own
Lossless.dll, chosen in the app.
