# Release binaries load only macOS system libraries, so dependencies link from static archives.
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig ON)

# Normal variables take precedence over the find modules' cache entries.
function(static_library var include_var name)
    find_library(path NAMES "lib${name}.a" ${ARGN} REQUIRED NO_CACHE)
    cmake_path(GET path PARENT_PATH lib_dir)
    cmake_path(GET lib_dir PARENT_PATH prefix)
    set(${var} "${path}" PARENT_SCOPE)
    set(${include_var} "${prefix}/include" PARENT_SCOPE)
endfunction()

static_library(OPENSSL_SSL_LIBRARY OPENSSL_INCLUDE_DIR ssl PATHS "${OPENSSL_ROOT_DIR}/lib" NO_DEFAULT_PATH)
static_library(OPENSSL_CRYPTO_LIBRARY OPENSSL_INCLUDE_DIR crypto PATHS "${OPENSSL_ROOT_DIR}/lib" NO_DEFAULT_PATH)
static_library(NGHTTP2_LIBRARY NGHTTP2_INCLUDE_DIR nghttp2)
static_library(BROTLIDEC_LIBRARY BROTLI_INCLUDE_DIR brotlidec)
static_library(BROTLICOMMON_LIBRARY BROTLI_INCLUDE_DIR brotlicommon)
static_library(ZSTD_LIBRARY ZSTD_INCLUDE_DIR zstd)
static_library(LIBLZMA_LIBRARY LIBLZMA_INCLUDE_DIR lzma)

# minizip reads result variables, not the cache variables above.
find_package(LibLZMA REQUIRED)
set(ZSTD_FOUND TRUE)
set(ZSTD_INCLUDE_DIRS "${ZSTD_INCLUDE_DIR}")
set(ZSTD_LIBRARIES "${ZSTD_LIBRARY}")

# minizip falls back to CommonCrypto.
set(MZ_OPENSSL OFF)
set(USE_APPLE_SECTRUST ON)
set(USE_APPLE_IDN ON)
