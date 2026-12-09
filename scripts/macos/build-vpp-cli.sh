#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
source "$root/scripts/build-vpp-progress.sh"
out=${1:-"$root/build-pure-vpp"}
full=${2:-"$root/bootstrap/macos-arm64/vpp-native"}
i32=${3:-"$root/bootstrap/macos-arm64/vpp-i32"}
prepared=${4:-}
pinned_stage1=${5:-OFF}
case "$pinned_stage1" in
  ON|TRUE|YES|1) pinned_stage1=ON ;;
  OFF|FALSE|NO|0) pinned_stage1=OFF ;;
  *) echo "Unknown pinned Stage 1 mode: $pinned_stage1" >&2; exit 2 ;;
esac
if [[ "$pinned_stage1" == ON && -z "$prepared" ]]; then
  echo "Pinned Stage 1 requires a prepared i32 runtime" >&2; exit 2
fi
if [[ $(uname -s)-$(uname -m) != Darwin-arm64 ]]; then
  echo 'V++: quá trình tự biên dịch hoàn chỉnh hiện yêu cầu macOS ARM64.' >&2
  exit 2
fi
# Percentages are completed build milestones, not estimates of elapsed time.
build_start=$SECONDS
progress() {
  printf '[Biên dịch V++ %3d%% | %ds] %s\n' "$1" "$((SECONDS - build_start))" "$2" >&2
}
progress 0 'Kiểm tra bộ biên dịch khởi tạo và các phụ thuộc bản địa'
(cd "$root/bootstrap/macos-arm64" && shasum -a 256 -c SHA256SUMS)
audit() {
  local seed=$1 libs symbols
  test -x "$seed"
  file "$seed" | grep -q 'Mach-O 64-bit executable arm64'
  /usr/bin/codesign --verify "$seed"
  libs=$(/usr/bin/otool -L "$seed" | tail -n +2 | awk '{print $1}')
  test "$libs" = /usr/lib/libSystem.B.dylib
  symbols=$(/usr/bin/nm -g "$seed")
  # These two symbols are generated from the current V++ runtime, not the
  # retired host dispatcher. Keep rejecting every other legacy match.
  symbols=$(sed -E '/[[:space:]]T[[:space:]]+_vpp_fn_vm_step(_body)?$/d' <<< "$symbols")
  if grep -Eq '__cxa_|__Z[0-9NSt]|ffi_|vm_step|linkedBytecodeRun|executeVpp|bytecode_dispatch' <<< "$symbols"; then
    echo "V++: phát hiện ký hiệu của môi trường chủ cũ trong $seed" >&2
    grep -E '__cxa_|__Z[0-9NSt]|ffi_|vm_step|linkedBytecodeRun|executeVpp|bytecode_dispatch' <<< "$symbols" >&2
    return 1
  fi
}
audit "$full"
audit "$i32"
mkdir -p "$out/bin"
out=$(cd "$out" && pwd)
export VPP_HOME="$root" VPP_NATIVE_NO_CACHE=1 VPP_NATIVE_BUILD_PROGRESS="${VPP_NATIVE_BUILD_PROGRESS:-1}"
runtime="$out/native-vpp-runtime"
bootstrap_runtime="$out/bootstrap-runtime"
mkdir -p "$runtime"
# Compile the i32 compiler and runtime from current V++ sources.
if [[ -n "$prepared" ]]; then
  # The preceding native CI job prepared these files from the same checkout.
  mkdir -p "$bootstrap_runtime"
  for part in vpp-i32 runtime.o platform.o dynamic-bridge.o; do
    test -s "$prepared/$part"
    cp -p "$prepared/$part" "$bootstrap_runtime/$part"
  done
  progress 50 'Sử dụng bộ biên dịch i32 và runtime từ giai đoạn trước'
else
  VPP_NATIVE_MACHO_REL_LINK=0 bash "$root/scripts/build-vpp-aot-runtime.sh" "$bootstrap_runtime" "$i32" cli
fi
audit "$bootstrap_runtime/vpp-i32"
export VPP_AOT_VPP_OBJECT="$bootstrap_runtime/runtime.o" VPP_AOT_PLATFORM_OBJECT="$bootstrap_runtime/platform.o" VPP_AOT_DYNAMIC_BRIDGE_OBJECT="$bootstrap_runtime/dynamic-bridge.o"
# A previous-generation seed can emit ASM rather than direct Mach-O.
# Permit the system assembler/linker for this bootstrap step only.
export VPP_AOT_NATIVE_MACHO_LINK=0 VPP_AOT_NATIVE_ARM64_OBJECT=0
export VPP_AOT_ASSEMBLER=/usr/bin/clang
# CI follows the same two current-source self-builds as Linux and Windows.
# Normal developer builds still compile the current full source here.
# Relink the bundled compiler code with this checkout's runtime, just as
# Linux/Windows do. A copied executable embeds an obsolete heap/host ABI.
if [[ "$full" == "$root/bootstrap/macos-arm64/vpp-native" ]]; then
  progress 50 'Liên kết seed V++ với runtime hiện tại'
  gzip -dc "$root/bootstrap/macos-arm64/vpp-full.S.gz" > "$bootstrap_runtime/full-seed.S"
  /usr/bin/clang -c "$bootstrap_runtime/full-seed.S" -o "$bootstrap_runtime/full-seed.o"
  /usr/bin/clang "$bootstrap_runtime/full-seed.o" "$bootstrap_runtime/runtime.o" \
    "$bootstrap_runtime/platform.o" -o "$bootstrap_runtime/full-seed"
  full="$bootstrap_runtime/full-seed"
  audit "$full"
fi
if [[ "$pinned_stage1" == ON ]]; then
  progress 50 'Sử dụng seed V++ đầy đủ đã kiểm tra cho Stage 1'
  cp "$full" "$out/bin/vpp-native.new"
  chmod 755 "$out/bin/vpp-native.new"
  printf 'Stage 1: audited seed; current-source builds follow in Stages 2/3.\n' > "$out/full-compiler-profile.log"
else
  progress 50 'Biên dịch và kiểm tra bộ biên dịch V++ đầy đủ'
  # Report completed compiler phases without flooding the build log.
  vpp_profile_command "$out/full-compiler-profile.log" \
    "$full" build "$root/gói/biên dịch/dòng lệnh AOT tự chủ.vi" -o "$out/bin/vpp-native.new"
fi
audit "$out/bin/vpp-native.new"
# Apple ld -r adds N_NO_DEAD_STRIP to the bootstrap runtime.
# The direct V++ linker needs the canonical V++ object.
progress 75 'Biên dịch và kiểm tra tệp đối tượng bộ thực thi V++ chuẩn'
VPP_NATIVE_MACHO_REL_LINK=1 vpp_timed_command "$bootstrap_runtime/vpp-i32" runtime-object \
  "$root/gói/máy ảo/môi trường chạy biên dịch trước.vi" -o "$runtime/runtime-direct.o"
test -s "$runtime/runtime-direct.o"
file "$runtime/runtime-direct.o" | grep -q 'Mach-O 64-bit object arm64'
progress 90 'Hoàn thiện bộ biên dịch, các tệp đối tượng và trình khởi chạy'
cp "$bootstrap_runtime/platform.o" "$bootstrap_runtime/dynamic-bridge.o" "$runtime/"
mv -f "$runtime/runtime-direct.o" "$runtime/runtime.o"
mv -f "$out/bin/vpp-native.new" "$out/bin/vpp-native"
cp "$bootstrap_runtime/vpp-i32" "$out/bin/vpp-i32"
quoted_root=$(printf '%q' "$root")
escaped_root=$(printf '%s' "$quoted_root" | sed 's/[\\&|]/\\&/g')
sed "s|@VPP_SOURCE_ROOT@|$escaped_root|g" "$root/scripts/macos/vpp-native-launcher.sh.in" > "$out/bin/vpp"
chmod 755 "$out/bin/vpp"
progress 100 'Biên dịch hoàn tất'
