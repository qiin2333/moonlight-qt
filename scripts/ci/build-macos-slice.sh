#!/usr/bin/env bash

set -euo pipefail

ARCH=${1:?architecture is required}
BUILD_ROOT=${2:?build root is required}
SOURCE_ROOT=${GITHUB_WORKSPACE}

case "${ARCH}" in
  arm64|x86_64) ;;
  *) echo "Unsupported macOS architecture: ${ARCH}" >&2; exit 1 ;;
esac

export MOONLIGHT_ARCH="${ARCH}" MOONLIGHT_BUILD_ROOT="${BUILD_ROOT}" PYROWAVE_ARCH="${ARCH}"
host_arch=$(uname -m)
if [[ "${ARCH}" == "${host_arch}" ]]; then
  mode="Native build and runtime tests"
else
  mode="Cross-build and architecture checks only (target runtime tests not executed)"
  echo "::notice::${mode}"
fi
echo "macOS target: ${ARCH}; runner: ${host_arch}; ${mode}" >> "${GITHUB_STEP_SUMMARY}"

ccache --zero-stats
SECONDS=0

configure_test() {
  qmake "$@" QMAKE_APPLE_DEVICE_ARCHS="${ARCH}" -after 'QMAKE_CC~=s/^/ccache /' 'QMAKE_CXX~=s/^/ccache /'
}

run_qmake_test() {
  local test_name=$1
  local test_dir=$2
  local run_test=${3:-run}
  if [[ $# -ge 3 ]]; then shift 3; else shift 2; fi
  mkdir -p "${RUNNER_TEMP}/${test_dir}-${ARCH}"
  pushd "${RUNNER_TEMP}/${test_dir}-${ARCH}" >/dev/null
  configure_test "${SOURCE_ROOT}/tests/${test_name}/${test_name}.pro" "$@"
  make -j"$(sysctl -n hw.ncpu)"
  lipo "./${test_name}" -verify_arch "${ARCH}"
  if [[ "${run_test}" == "run" && "${ARCH}" == "${host_arch}" ]]; then "./${test_name}"; fi
  popd >/dev/null
}

mkdir -p "${RUNNER_TEMP}/overlay_button_native_wake-${ARCH}"
pushd "${RUNNER_TEMP}/overlay_button_native_wake-${ARCH}" >/dev/null
configure_test "${SOURCE_ROOT}/tests/overlay_button_native_wake/overlay_button_native_wake.pro"
make -j"$(sysctl -n hw.ncpu)"
lipo ./overlay_button_native_wake -verify_arch "${ARCH}"
if [[ "${ARCH}" == "${host_arch}" ]]; then DYLD_LIBRARY_PATH="${SOURCE_ROOT}/libs/mac/lib" ./overlay_button_native_wake; fi
popd >/dev/null

if [[ "${ARCH}" == "${host_arch}" ]]; then
  mkdir -p "${RUNNER_TEMP}/overlay_stats_bar-${ARCH}"
  pushd "${RUNNER_TEMP}/overlay_stats_bar-${ARCH}" >/dev/null
  configure_test "${SOURCE_ROOT}/tests/overlay_stats_bar/overlay_stats_bar.pro"
  make -j"$(sysctl -n hw.ncpu)"
  for scale in 1 1.5 2; do QT_QPA_PLATFORM=offscreen QT_SCALE_FACTOR="${scale}" ./overlay_stats_bar; done
  popd >/dev/null
fi

for test_name in clipboard_payload_routing file_materializer; do run_qmake_test "${test_name}" "${test_name}"; done
for test_name in clipboard_helper_finder_mock clipboard_helper_inbound_mock; do
  if [[ "${test_name}" == clipboard_helper_inbound_mock ]]; then
    run_qmake_test "${test_name}" "${test_name}" build-only
  else
    run_qmake_test "${test_name}" "${test_name}"
  fi
  if [[ "${ARCH}" == "${host_arch}" ]]; then python3 "${SOURCE_ROOT}/tests/${test_name}/smoke.py" "${RUNNER_TEMP}/${test_name}-${ARCH}/${test_name}"; fi
done

python3 "${SOURCE_ROOT}/tests/awdl_guard/test_guard.py"
mkdir -p "${RUNNER_TEMP}/Frameworks"
cp "${SOURCE_ROOT}/libs/mac/lib/libssl.3.dylib" "${SOURCE_ROOT}/libs/mac/lib/libcrypto.3.dylib" "${RUNNER_TEMP}/Frameworks/"
for test_name in update_manifest update_feed host_routes; do run_qmake_test "${test_name}" "${test_name}"; done

test_seconds=$SECONDS
version=$(python3 "${SOURCE_ROOT}/scripts/derive-version.py" --field artifact)
echo "version=${version}" >> "${GITHUB_OUTPUT}"
export MOONLIGHT_SKIP_DEPS=1 MOONLIGHT_USE_CCACHE=1 MOONLIGHT_THINLTO_CACHE="${RUNNER_TEMP}/moonlight-thinlto-${ARCH}"
"${SOURCE_ROOT}/scripts/generate-dmg.sh" Release --prepare-app

app_seconds=$((SECONDS - test_seconds))
app="${BUILD_ROOT}/build-Release/app/Moonlight.app"
lipo "${app}/Contents/MacOS/Moonlight" -verify_arch "${ARCH}"
easytier_test_dir="${RUNNER_TEMP}/easytier-test-${ARCH}"
mkdir -p "${easytier_test_dir}/MacOS"
ln -s "${app}/Contents/Frameworks" "${easytier_test_dir}/Frameworks"
pushd "${easytier_test_dir}/MacOS" >/dev/null
configure_test "${SOURCE_ROOT}/tests/easytier_macos/easytier_macos.pro"
make -j"$(sysctl -n hw.ncpu)"
if [[ "${ARCH}" == "${host_arch}" ]]; then ./easytier_macos; fi
popd >/dev/null

helper="${app}/Contents/MacOS/moonlight-usbd"
test -x "${helper}"
if otool -L "${helper}" | grep -q libusb; then otool -L "${helper}"; echo "helper dynamically links libusb!" >&2; exit 1; fi
lipo "${helper}" -verify_arch "${ARCH}"
if [[ "${ARCH}" == "${host_arch}" ]]; then
  codesign --verify "${helper}" 2>/dev/null || codesign --force --sign - "${helper}"
  "${helper}" --version
  "${helper}" list --json | python3 -c 'import json,sys; d=json.load(sys.stdin); assert isinstance(d, list)'
fi
{
  echo "### ${ARCH} on ${host_arch}"
  echo "Tests: ${test_seconds}s · App build and staging: ${app_seconds}s · Total slice: ${SECONDS}s"
  echo
  echo '```'
  ccache --show-stats
  echo '```'
} | tee -a "${GITHUB_STEP_SUMMARY}"
