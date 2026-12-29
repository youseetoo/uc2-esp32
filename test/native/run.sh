#!/usr/bin/env sh
# Host-side tests for pure firmware headers (no PlatformIO env needed).
set -e
cd "$(dirname "$0")"
out="${TMPDIR:-/tmp}/uc2_native_tests"
mkdir -p "$out"
for t in test_stage_scan_order test_sync_filter test_strobe_timing test_strobe_sweep \
         test_joystick_axis test_hard_limit_direction test_ledpanel_logic test_ota_image \
         test_motion; do
    c++ -std=c++11 -Wall -Wextra -o "$out/$t" "$t.cpp"
    "$out/$t"
done

# Two ends of CANopenNode. Of FreeRTOS its driver header wants a mutex, of Arduino nothing.
co=../../lib/ESP32_CanOpenNode/src
mkdir -p "$out/freertos"
: > "$out/Arduino.h"
: > "$out/freertos/queue.h"
: > "$out/freertos/task.h"
cat > "$out/freertos/FreeRTOS.h" <<'EOF'
typedef void *SemaphoreHandle_t;
#define xSemaphoreTake(mutex, wait) ((void)(mutex))
#define xSemaphoreGive(mutex) ((void)(mutex))
EOF
for c in CO_SDOclient CO_SDOserver CO_ODinterface CO_fifo crc16-ccitt; do
    cc -I"$out" -I$co -c -o "$out/$c.o" $co/301/$c.c
done
c++ -std=c++11 -Wall -Wextra -I"$out" -I$co -o "$out/test_sdo_block" test_sdo_block.cpp \
    "$out"/CO_*.o "$out/crc16-ccitt.o"
"$out/test_sdo_block"
