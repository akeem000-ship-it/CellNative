# CellNative - included at the top of a copy of ps3recomp's templates/project.
#
# The converter rewrites the template's add_executable(${PROJECT_NAME} ...) to
# cellnative_game_target(${PROJECT_NAME} ...). Off Android that is the same
# executable as before; on Android the title becomes libmain.so, the library
# SDLActivity loads, with the template's main() renamed and called from
# android_entry.cpp's SDL_main.

set(CELLNATIVE_NATIVE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(cellnative_game_target name)
    # The renderer's tables of render targets, for this one file only (a flag for every
    # file would recompile the whole translated game): 64 colour targets is fewer than
    # one SSX gameplay frame draws into, and a target without a slot is not drawn.
    if(TARGET ps3recomp_runtime AND PS3RECOMP_DIR)
        set_property(SOURCE "${PS3RECOMP_DIR}/libs/video/rsx_draw_engine.c"
                     TARGET_DIRECTORY ps3recomp_runtime APPEND PROPERTY
                     COMPILE_DEFINITIONS RSX_DRAW_ENGINE_SURFACES=256 RSX_DRAW_ENGINE_ZDEPTHS=128 RSX_DRAW_ENGINE_NONE_TARGET=1)
    endif()
    if(ANDROID)
        add_library(${name} SHARED ${ARGN} "${CELLNATIVE_NATIVE_DIR}/android_entry.cpp"
                                           "${CELLNATIVE_NATIVE_DIR}/apkfs.cpp"
                                           "${CELLNATIVE_NATIVE_DIR}/env_cache.c")
        set_target_properties(${name} PROPERTIES OUTPUT_NAME main)
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/main.cpp" PROPERTIES
            COMPILE_DEFINITIONS "main=cellnative_port_main")
        target_link_libraries(${name} PRIVATE log android)
        # Everything the title needs is inside libmain.so except libSDL2.so;
        # an unresolved symbol must fail the build, not the app launch.
        target_link_options(${name} PRIVATE "-Wl,--no-undefined" "-Wl,--wrap=exit" "-Wl,--wrap=_exit")
        # Bind the library's own symbols to themselves. Every call between lifted
        # functions in different files (and into the runtime: ps3_hle_call, the
        # SPU channel calls) otherwise goes through a PLT stub, and every global
        # through the GOT, because a default-visibility symbol in a shared library
        # could be replaced by another library. Nothing replaces ours (the C++
        # runtime is linked in statically; SDL finds SDL_main and ART the JNI
        # entry points by name), so they become direct branches and addresses.
        target_link_options(${name} PRIVATE "-Wl,-Bsymbolic")
        # The game's files are served from the APK (apkfs.cpp): every file call
        # the runtime makes inside libmain.so goes through these first.
        # getenv answers are cached (env_cache.c): the runtime checks debug switches
        # with getenv on hot paths, and each call walks the whole environment.
        foreach(fn fopen fdopen open __open_2 close fileno fstat stat lstat access
                   opendir readdir closedir rewinddir getenv setenv unsetenv putenv)
            target_link_options(${name} PRIVATE "-Wl,--wrap=${fn}")
        endforeach()
    else()
        add_executable(${name} ${ARGN})
    endif()
    # The game's raw SPU job programs, translated by the converter (spu_raw_modules.py)
    # before this configure: one C file per program and their registration. Built like the
    # template builds the lifted SPU images (its own include path and -O2).
    if(CELLNATIVE_SPU_MODULES AND EXISTS "${CELLNATIVE_SPU_MODULES}/sources.cmake")
        include("${CELLNATIVE_SPU_MODULES}/sources.cmake")
        if(SPU_MODULE_SOURCES)
            # (spu_dispatch_mt.c, which these call into, is already in the target: the
            # converter passes this folder only together with the title's SPU images.)
            target_sources(${name} PRIVATE ${SPU_MODULE_SOURCES})
            set_source_files_properties(${SPU_MODULE_SOURCES} PROPERTIES
                INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
                COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT
                COMPILE_OPTIONS "-O2;-w")
            list(LENGTH SPU_MODULE_SOURCES _n)
            message(STATUS "CellNative: ${_n} SPU job program file(s)")
        endif()
    endif()
endfunction()
