cmake_minimum_required(VERSION 3.10)

project(chdr C)

# libchdr : rtissera/libchdr 72db197 (CHD zlib, lzma, flac, zstd), compilee en
# une seule unite, unity.c, comme le fait le port libretro.
# Ce fichier remplace le CMakeLists.txt de la bibliotheque d'origine.
add_library(chdr-static STATIC unity.c)
target_include_directories(chdr-static PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/include/libchdr)
if(MSVC)
  target_compile_definitions(chdr-static PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# zlib : libchdr n'en a plus besoin (miniz), mais Kronos s'en sert toujours
# pour les images zippees et les jeux ST-V.
add_subdirectory(deps/zlib-1.2.11 EXCLUDE_FROM_ALL)
