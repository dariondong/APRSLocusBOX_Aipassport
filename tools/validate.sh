#!/usr/bin/env bash
set -euo pipefail

mode="${1:---all}"
repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

usage() {
    echo "Usage: $0 [--all|--static|--firmware|--firmware-en]" >&2
}

run_static_checks() {
    local actionlint_bin
    local test_dir
    local dead_strip_flag

    # Apple ld does not accept --gc-sections; -dead_strip is the equivalent.
    dead_strip_flag="-Wl,--gc-sections"
    if [[ "$(uname -s)" == "Darwin" ]]; then
        dead_strip_flag="-Wl,-dead_strip"
    fi

    python3 tools/check_repo.py

    actionlint_bin="${ACTIONLINT_BIN:-}"
    if [[ -z "${actionlint_bin}" ]]; then
        actionlint_bin="$(command -v actionlint || true)"
    fi
    if [[ -z "${actionlint_bin}" || ! -x "${actionlint_bin}" ]]; then
        actionlint_bin="$(./tools/install-actionlint.sh)"
    fi
    "${actionlint_bin}" -color .github/workflows/*.yml

    test_dir="$(mktemp -d /tmp/ai-passport-host-tests.XXXXXX)"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_ui_pixel_math.c main/ui_pixel_math.c \
        -o "${test_dir}/test_ui_pixel_math"
    "${test_dir}/test_ui_pixel_math"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_demo_navigation.c main/demo_navigation.c \
        -o "${test_dir}/test_demo_navigation"
    "${test_dir}/test_demo_navigation"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_key_guard.c -o "${test_dir}/test_key_guard"
    "${test_dir}/test_key_guard"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Icomponents/bsp/src \
        tests/test_bsp_display_rounding.c components/bsp/src/bsp_display_rounding.c \
        -o "${test_dir}/test_bsp_display_rounding"
    "${test_dir}/test_bsp_display_rounding"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Icomponents/bsp/src \
        tests/test_bsp_es8311_sleep_check.c components/bsp/src/bsp_es8311_sleep_check.c \
        -o "${test_dir}/test_bsp_es8311_sleep_check"
    "${test_dir}/test_bsp_es8311_sleep_check"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
        -Itests/battery_stubs -Itests/bsp_stubs -Icomponents/bsp/include \
        tests/test_bsp_battery.c -o "${test_dir}/test_bsp_battery"
    "${test_dir}/test_bsp_battery"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
        -Itests/bsp_stubs -Icomponents/bsp/include \
        tests/test_bsp_button.c -o "${test_dir}/test_bsp_button"
    "${test_dir}/test_bsp_button"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
        -Itests/bsp_stubs -Icomponents/bsp/include \
        tests/test_bsp_lvgl_init.c components/bsp/src/bsp_display_rounding.c \
        -o "${test_dir}/test_bsp_lvgl_init"
    "${test_dir}/test_bsp_lvgl_init"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
        -Itests/audio_stubs -Icomponents/bsp/include -Icomponents/bsp/src \
        tests/test_bsp_audio_recovery.c components/bsp/src/bsp_es8311_sleep_check.c \
        -o "${test_dir}/test_bsp_audio_recovery"
    "${test_dir}/test_bsp_audio_recovery"
    # APRSlocusBOX：协议/配置/状态/字体覆盖的纯逻辑测试
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_utf8.c main/box_utf8.c \
        -o "${test_dir}/test_box_utf8"
    "${test_dir}/test_box_utf8"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_cfg.c main/box_cfg.c main/box_utf8.c \
        -o "${test_dir}/test_box_cfg"
    "${test_dir}/test_box_cfg"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_state.c main/box_state.c main/box_utf8.c -lm \
        -o "${test_dir}/test_box_state"
    "${test_dir}/test_box_state"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_proto.c main/box_proto.c main/box_cfg.c main/box_state.c \
        main/box_utf8.c main/box_ui_strings.c -lm \
        -o "${test_dir}/test_box_proto"
    "${test_dir}/test_box_proto"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_font_coverage.c main/box_text.c main/box_utf8.c \
        main/box_ui_strings.c main/box_font_coverage.c \
        -o "${test_dir}/test_box_font_coverage"
    "${test_dir}/test_box_font_coverage"
    # 英文默认构建用同一套字体与覆盖表，单独核对英文文案的字形覆盖。
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_font_coverage.c main/box_text.c main/box_utf8.c \
        main/box_ui_strings_en.c main/box_font_coverage.c \
        -DBOX_UI_LANG_EN \
        -o "${test_dir}/test_box_font_coverage_en"
    "${test_dir}/test_box_font_coverage_en"
    # 仪表页倒计时：本地逐秒递减 + 带 next 的 TEL 才更新校准锚点。
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Imain \
        tests/test_box_countdown.c main/box_text.c main/box_state.c \
        main/box_utf8.c main/box_ui_strings.c main/box_font_coverage.c -lm \
        -o "${test_dir}/test_box_countdown"
    "${test_dir}/test_box_countdown"
    # 固定文案的实际像素宽度核对（中英双语，含格式化样例）。
    PYTHONDONTWRITEBYTECODE=1 python3 tools/check_ui_text_fit.py

    for demo in audio low_power ble wifi; do
        "${CC:-cc}" -std=c11 -Wall -Wextra -Werror \
            -ffunction-sections -fdata-sections -Itests/demo_stubs -Imain \
            "tests/test_demo_${demo}_runtime.c" "${dead_strip_flag}" \
            -o "${test_dir}/test_demo_${demo}_runtime"
        "${test_dir}/test_demo_${demo}_runtime"
    done
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_battery_profile.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_deep_sleep_contract.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_key_wake_contract.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_check_repo.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_verify_firmware.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_archive_firmware.py
    PYTHONDONTWRITEBYTECODE=1 python3 tests/test_install_passport_skills.py
    rm -rf "${test_dir}"
    echo "Host tests: PASS"
}

run_firmware_checks() (
    local validation_build_dir

    if ! command -v idf.py >/dev/null 2>&1; then
        echo "ERROR: idf.py is not available; activate ESP-IDF 5.5.3 first." >&2
        return 1
    fi

    validation_build_dir="$(mktemp -d /tmp/ai-passport-firmware.XXXXXX)"
    trap 'case "${validation_build_dir}" in /tmp/ai-passport-firmware.*) rm -rf -- "${validation_build_dir}" ;; esac' EXIT

    SDKCONFIG_DEFAULTS="${repo_root}/sdkconfig.defaults" \
        idf.py -B "${validation_build_dir}" \
        -D "SDKCONFIG=${validation_build_dir}/sdkconfig" build
    idf.py -B "${validation_build_dir}" merge-bin \
        -o "${validation_build_dir}/APRSlocusBOX-full.bin"
    python3 tools/verify_firmware.py "${validation_build_dir}"
    PYTHONDONTWRITEBYTECODE=1 python3 tools/archive_firmware.py create \
        "${validation_build_dir}" --archive-root "${repo_root}/build/firmware"
    mkdir -p "${repo_root}/build"
    install -m 0644 \
        "${validation_build_dir}/APRSlocusBOX-full.bin" \
        "${repo_root}/build/APRSlocusBOX-full.bin"
    echo "Firmware build: PASS"
)

# English-default build for the overseas profile: same source/fonts/protocol,
# only the UI/event string table is swapped via -D BOX_UI_LANG_EN=ON. The Chinese
# build above is untouched (separate build directory and output folder).
run_firmware_checks_en() (
    local validation_build_dir

    if ! command -v idf.py >/dev/null 2>&1; then
        echo "ERROR: idf.py is not available; activate ESP-IDF 5.5.3 first." >&2
        return 1
    fi

    validation_build_dir="$(mktemp -d /tmp/ai-passport-firmware-en.XXXXXX)"
    trap 'case "${validation_build_dir}" in /tmp/ai-passport-firmware-en.*) rm -rf -- "${validation_build_dir}" ;; esac' EXIT

    SDKCONFIG_DEFAULTS="${repo_root}/sdkconfig.defaults" \
        idf.py -B "${validation_build_dir}" \
        -D "SDKCONFIG=${validation_build_dir}/sdkconfig" \
        -D "BOX_UI_LANG_EN=ON" build
    idf.py -B "${validation_build_dir}" merge-bin \
        -o "${validation_build_dir}/APRSlocusBOX-full.bin"
    python3 tools/verify_firmware.py "${validation_build_dir}"
    PYTHONDONTWRITEBYTECODE=1 python3 tools/archive_firmware.py create \
        "${validation_build_dir}" --archive-root "${repo_root}/build-en/firmware"
    mkdir -p "${repo_root}/build-en"
    install -m 0644 \
        "${validation_build_dir}/APRSlocusBOX-full.bin" \
        "${repo_root}/build-en/APRSlocusBOX-full.bin"
    echo "Firmware build (English UI): PASS"
)

cd "${repo_root}"
case "${mode}" in
    --all)
        run_static_checks
        run_firmware_checks
        ;;
    --static)
        run_static_checks
        ;;
    --firmware)
        run_firmware_checks
        ;;
    --firmware-en)
        run_firmware_checks_en
        ;;
    *)
        usage
        exit 2
        ;;
esac
