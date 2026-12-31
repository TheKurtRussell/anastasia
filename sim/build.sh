#!/bin/bash
# Build and run the Anastasia UI simulator, producing PNGs of each screen.
set -e
cd "$(dirname "$0")"
SIM="$(pwd)"

SRCS=$(find lvgl/src -name '*.c')
gcc -O2 -w \
    -I lvgl -I "$SIM" -I ../main \
    -DLV_CONF_PATH="\"$SIM/lv_conf.h\"" \
    $SRCS ../main/anastasia_ui.c sim_main.c -lm -o anastasia_sim

for screen in home clock settings; do
    ./anastasia_sim "$screen"
    convert "out_${screen}.ppm" "anastasia_${screen}.png"
done
rm -f out_*.ppm
echo "Rendered: $(ls anastasia_*.png)"
