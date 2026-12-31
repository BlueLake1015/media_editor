#!/usr/bin/env bash
# Runs the engine tests with ThreadSanitizer, and with AddressSanitizer and UBSan.
#   tests/sanitizers.sh [thread|address]     default: both
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
clips=${XV_TEST_MEDIA:-$root/build/tests/media}
[ -f "$clips/a.mp4" ] || bash "$root/tests/make_media.sh" "$clips" ffmpeg
failed=0
[ $# -gt 0 ] || set -- thread address
for kind in "$@"; do
  build="$root/build-$kind"
  flags="-g -O1 -fno-omit-frame-pointer -fsanitize=$kind"
  [ "$kind" = address ] && flags="$flags,undefined"
  cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=None -DCMAKE_CXX_FLAGS="$flags" -DXV_BUILD_APP=OFF >/dev/null &&
    cmake --build "$build" >/dev/null || exit 1
  # setarch: ThreadSanitizer cannot cope with the random addresses of newer kernels.
  # FFmpeg, its encoders and VLC are not built for this and synchronize in ways that it cannot see
  export TSAN_OPTIONS="suppressions=$root/tests/tsan.supp ignore_noninstrumented_modules=1 exitcode=66"
  export ASAN_OPTIONS="detect_leaks=1 detect_odr_violation=0" LSAN_OPTIONS="suppressions=$root/tests/lsan.supp print_suppressions=0" UBSAN_OPTIONS="print_stacktrace=1 halt_on_error=1"
  printf '%s\n' probe copy tracks crop resize deinterlace logo join sync combine rates odd old encodings finish midi raw player capture audio hdr preview errors vlc |
    xargs -P 6 -I{} setarch -R sh -c "'$build/bin/test_media' {} '$clips' > '$build/{}.log' 2>&1 && echo '$kind {}: passed' || { echo '$kind {}: FAILED, see $build/{}.log'; exit 1; }" || failed=1
done
exit $failed
