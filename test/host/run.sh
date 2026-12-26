#!/bin/sh
# Builds and runs all host tests in parallel, with memory checks:
#   test/host/run.sh
set -u
cd "$(dirname "$0")/../.." || exit 1
out=$(mktemp -d) || exit 1
trap 'rm -rf "$out"' EXIT

# run <name> <compiler arguments>
run() {
  name=$1
  shift
  {
    if cc -Wall -Wextra -Werror -fsanitize=address,undefined \
      -fno-sanitize-recover=undefined -Iinclude "$@" -lm -o "$out/$name" &&
      "$out/$name"; then
      touch "$out/$name.ok"
    fi
  } >"$out/$name.log" 2>&1 &
  names="$names $name"
}

names=
t=test/host
run gps_parse src/gps_parse.c src/nmea_gsa.c src/nmea_gsv.c $t/test_gps_parse.c
run nmea_gsa src/nmea_gsa.c $t/test_nmea_gsa.c
run nmea_gsv src/nmea_gsv.c $t/test_nmea_gsv.c
run timezone src/timezone.c $t/test_timezone.c
run mac_prefix src/mac_prefix.c $t/test_mac_prefix.c
run prefix_list src/prefix_list.c $t/test_prefix_list.c
run web_form src/web_form.c $t/test_web_form.c
run config -I$t/stubs src/config.c src/timezone.c src/mac_prefix.c \
  $t/test_config.c
run sony_adv src/sony_adv.c $t/test_sony_adv.c
run ble_client -I$t/stubs src/ble_client.c src/sony_adv.c src/gps_parse.c \
  src/nmea_gsa.c src/nmea_gsv.c src/location_payload.c src/timezone.c \
  src/prefix_list.c \
  $t/test_ble_client.c
run ble_scan $t/test_ble_scan.c
run location_payload src/location_payload.c $t/test_location_payload.c
run battery_low src/battery_low.c $t/test_battery_low.c
run button_press src/button_press.c $t/test_button_press.c
run track_log src/track_log.c $t/test_track_log.c
for display in SSD1315 SSD1306 SSD1351; do
  run "display_$display" "-DALPHALOC_DISPLAY_$display=1" \
    src/display_render.c $t/test_display.c
  run "display_power_$display" -I$t/stubs "-DALPHALOC_DISPLAY_$display=1" \
    src/display.c src/display_render.c $t/test_display_power.c
done
wait

failed=0
for name in $names; do
  if [ -e "$out/$name.ok" ]; then
    echo "ok   $name"
  else
    echo "FAIL $name"
    cat "$out/$name.log"
    failed=1
  fi
done
# Every test has to be in the list above.
for file in $t/test_*.c; do
  if ! grep -q "/$(basename "$file")" "$t/run.sh"; then
    echo "FAIL $file is not in $t/run.sh"
    failed=1
  fi
done
exit $failed
