#!/usr/bin/env bash
# Builds Sonica's own small FFmpeg: audio only, the decoders and file formats a music library has, no network
# code (the engine downloads songs itself), no external libraries, LGPL. A few MB instead of the usual 60+, and
# the same FFmpeg version on every platform: lossless formats decode identically everywhere; lossy ones (MP3, AAC,
# Opus, Vorbis) to within float rounding, since FFmpeg uses each CPU's own SIMD code for them.
# On x86-64 Linux/Intel Macs it needs nasm (FFmpeg's assembly).
#
#   cmake/ffmpeg/build-ffmpeg.sh <platform> <install dir>
#
# platforms: linux | macos | ios | ios-simulator | android-arm64 | android-armv7 | android-x86_64 | wasm
#   android-*: needs ANDROID_NDK_HOME (or ANDROID_NDK_ROOT)
#   ios*, macos: run on a Mac with Xcode
#   wasm: needs Emscripten (emcc) on the PATH
#
# Then configure Sonica with -DFFMPEG_ROOT=<install dir>.
set -euo pipefail

FFMPEG_VERSION="${FFMPEG_VERSION:-8.1.3}"
platform="${1:?platform}"
prefix="$(mkdir -p "${2:?install dir}" && cd "$2" && pwd)"
jobs="${JOBS:-2}"
work="${FFMPEG_WORK:-${TMPDIR:-/tmp}/sonica-ffmpeg-$platform}"

mkdir -p "$work"
cd "$work"
if [ ! -d "ffmpeg-$FFMPEG_VERSION" ]; then
    curl -sSfL -o ffmpeg.tar.xz "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz"
    tar xf ffmpeg.tar.xz
fi
cd "ffmpeg-$FFMPEG_VERSION"
make distclean >/dev/null 2>&1 || true

# What a music library holds. Float decoders only where FFmpeg has both (mp3float, aac), as the desktop app uses.
decoders="flac,alac,mp3float,mp2float,aac,aac_latm,opus,vorbis,ape,wavpack,tta,wmav1,wmav2,wmapro,wmalossless,\
ac3,eac3,dca,truehd,mlp,mpc7,mpc8,tak,dsd_lsbf,dsd_msbf,dsd_lsbf_planar,dsd_msbf_planar,\
pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_s32be,pcm_f32le,pcm_f32be,pcm_f64le,pcm_f64be,\
pcm_u8,pcm_s8,pcm_alaw,pcm_mulaw,pcm_s16le_planar,pcm_s24le_planar,pcm_s32le_planar,pcm_bluray,pcm_dvd"
demuxers="flac,mp3,aac,mov,ogg,matroska,wav,w64,aiff,ape,wv,tta,asf,dsf,iff,caf,ac3,eac3,dts,truehd,mlp,mpc,mpc8,tak,loas,\
pcm_s16le,pcm_s16be,pcm_s24le,pcm_f32le"
parsers="flac,mpegaudio,aac,aac_latm,opus,vorbis,ac3,dca,mlp,mpc,tak"

common=(
    --prefix="$prefix"
    --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-debug
    --disable-network --disable-avdevice --disable-avfilter --disable-swscale
    --enable-avcodec --enable-avformat --enable-swresample
    --enable-protocol=file,pipe
    --enable-demuxer="$demuxers" --enable-decoder="$decoders" --enable-parser="$parsers"
    --enable-static --disable-shared --enable-pic
)

case "$platform" in
    linux)
        ./configure "${common[@]}"
        ;;
    macos)
        ./configure "${common[@]}" --extra-cflags="-mmacosx-version-min=11.0" --extra-ldflags="-mmacosx-version-min=11.0"
        ;;
    ios | ios-simulator)
        sdk=iphoneos; target=arm64-apple-ios15.0
        [ "$platform" = ios-simulator ] && sdk=iphonesimulator && target=arm64-apple-ios15.0-simulator
        sysroot="$(xcrun -sdk $sdk --show-sdk-path)"
        ./configure "${common[@]}" --enable-cross-compile --target-os=darwin --arch=arm64 \
            --cc="$(xcrun -sdk $sdk -f clang)" --sysroot="$sysroot" \
            --extra-cflags="-target $target" --extra-ldflags="-target $target"
        ;;
    android-arm64 | android-armv7 | android-x86_64)
        ndk="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:?set ANDROID_NDK_HOME}}"
        host="$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64"
        bin="$ndk/toolchains/llvm/prebuilt/$host/bin"
        api=24
        case "$platform" in
            android-arm64) arch=aarch64; cc="$bin/aarch64-linux-android$api-clang"; extra=() ;;
            android-armv7) arch=arm; cc="$bin/armv7a-linux-androideabi$api-clang"; extra=(--cpu=armv7-a --enable-neon) ;;
            android-x86_64) arch=x86_64; cc="$bin/x86_64-linux-android$api-clang"; extra=(--disable-asm) ;;
        esac
        ./configure "${common[@]}" "${extra[@]}" --enable-cross-compile --target-os=android --arch=$arch \
            --cc="$cc" --cxx="$cc++" --nm="$bin/llvm-nm" --ar="$bin/llvm-ar" --ranlib="$bin/llvm-ranlib" \
            --strip="$bin/llvm-strip" --extra-cflags="-O2"
        ;;
    wasm)
        # No threads (the Jellyfin page isn't cross-origin isolated) and no assembly.
        emconfigure ./configure "${common[@]}" --enable-cross-compile --target-os=none --arch=x86_32 \
            --disable-asm --disable-pthreads --disable-w32threads --disable-os2threads --disable-runtime-cpudetect \
            --cc=emcc --cxx=em++ --ar=emar --ranlib=emranlib --nm=emnm --dep-cc=emcc --extra-cflags="-O3"
        ;;
    *)
        echo "unknown platform $platform" >&2
        exit 2
        ;;
esac

make -j"$jobs" >/dev/null
make install >/dev/null
echo "FFmpeg $FFMPEG_VERSION for $platform is in $prefix"
