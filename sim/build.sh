#!/bin/bash
# Build and run the Anastasia UI simulator, producing PNGs of each screen.
# Uses the SAME lv_conf.h (../include) and UI source (../src) as the firmware,
# so what renders here is what the Tab5 renders.
set -e
cd "$(dirname "$0")"
SIM="$(pwd)"

SRCS=$(find lvgl/src -name '*.c')
rm -f anastasia_sim
gcc -O2 -w \
    -I lvgl -I "$SIM" -I ../src -I ../include \
    -DLV_CONF_PATH="\"$SIM/../include/lv_conf.h\"" \
    $SRCS ../src/*.c sim_main.c -lm -o anastasia_sim

for screen in home clock settings settime wifi dashboard cc calc calendar notes reminders; do
    ./anastasia_sim "$screen"
    convert "out_${screen}.ppm" "anastasia_${screen}.png"
done
rm -f out_*.ppm
echo "Rendered: $(ls anastasia_*.png)"
