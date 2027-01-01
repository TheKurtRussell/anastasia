#!/bin/bash
# Press real calculator keys in the simulator; check answers and display layout.
cd "$(dirname "$0")"; bad=0
t() { ./anastasia_sim calc "$1" "$2" || bad=1; }
t "2 * 8 + 7 ="                23
t "2 + 3 * 4 ="                14
t "2 * 8 +"                    ""
t "sin 3 0 ) ="                0.5
t "sin 3 0 ="                  0.5
t "sqrt 9 ) + 2 ^ 3 ="         11
t "2 ^ 3 ^ 2 ="                512
t "- 2 ^ 2 ="                 -4
t "4 - 8 = ^ 2 ="             16
t "5 0 % ="                    0.5
t "5 0 = % ="                  0.5
t "8 / 0 ="                    Error
t "DEG sin pi / 2 ) ="         1
t "1 + sin BK 2 ="             3
t "2 + 3 = * 4 ="              20
t "2 + 3 = 7"                  7
t "C"                          0
t "9 9 9 9 9 9 9 * 9 9 9 9 9 9 9 * 9 9 9 9 9 9 9 ="
t "sin 1 ) + cos 2 ) + tan 3 ) + asin 1 ) + acos 1 ) + atan 1 ) + sqrt 2 ) + log 5 ) + ln 7 ) + sin 1 ) + cos 2 ) + tan 3 ) + sqrt 2 ) ="
t "2 pi ="                     6.283185307
t "2 ( 3 + 1 ) ( 2 ) ="        16
t "2 e + 3 ="                  8.436563657
t "0 x"                        "f(x)"
t "1 / 2 ( 4 ) ="              2
t "- - 3 ="                    3
t "2 - - 3 ="                  5
t "2 x +"                      ""
t "2 x ^ 2 - 1"                "f(x)"
t "x Graph Calculator + 1"     "f(x)"
t "x ^ 2 = Calculator C 3 + 4 =" 7
t "$(printf '( %.0s' {1..30}) 1 =" Error
t "9 9 9 9 9 9 9 9 9 ^ 3 = / 1 0 ="  9.99999997E+25
[ $bad = 0 ] && echo "ALL PASS" || { echo "FAILURES"; exit 1; }
