#!/bin/bash
# Music: core tests, then the app driven by taps. Makes its own MP3s with ffmpeg.
cd "$(dirname "$0")"; bad=0; T=$(mktemp -d); mkdir -p "$T/Music/Alpha Band" $T/Music/Zed "$T/Music/.hidden" $T/empty; M=$T/Music
ffmpeg -v error -y -f lavfi -i "testsrc2=s=600x600:d=1" -frames:v 1 $T/art.jpg; ffmpeg -v error -y -f lavfi -i "testsrc=s=400x700:d=1" -frames:v 1 $T/art.png
g(){ ffmpeg -v error -y -f lavfi -i "sine=f=$1:d=$2:r=$5" -i "$T/$6" -map 0 -map 1 -c:v copy -disposition:v attached_pic $4 -id3v2_version $7 -metadata title="$8" -metadata artist="$9" -metadata album="${10}" -metadata track="${11}" "$M/$3"; }
g 440 30 "Alpha Band/b.mp3" "-b:a 320k" 44100 art.jpg 3 "Second Song" "Alpha Band" "First Album" 2
g 550 25 "Alpha Band/a.mp3" "-q:a 4" 44100 art.png 4 "Café del Mar – “Live”" "Alpha Band" "First Album" 1
g 660 12 "Zed/mono22k.mp3" "-b:a 64k -ac 1" 22050 art.jpg 3 "Low Rate" "Zed" "" ""
ffmpeg -v error -y -f lavfi -i "sine=f=330:d=10" -b:a 128k -write_xing 0 -map_metadata -1 -id3v2_version 0 -write_id3v1 0 "$M/Zed/No Tags Here.mp3"
head -c 9000 /dev/urandom > $M/Zed/broken.mp3; : > $M/Zed/empty.mp3; printf 'ID3\x03\x00\x00\x7f\x7f\x7f\x7fAPIC\xff\xff\xff\xff' > $M/Zed/evil.mp3
cp $T/art.jpg $M/._junk.mp3; cp "$M/Zed/No Tags Here.mp3" $M/.hidden/x.mp3
gcc -g -O1 -fsanitize=address,undefined -w -I../src test_music.c ../src/music.c -lm -o /tmp/tm && ASAN_OPTIONS=detect_leaks=0 /tmp/tm $T | grep -vE "^  " || bad=1
r() { timeout 90 ./anastasia_sim run "$1" || bad=1; }
i() { printf "$1"; }; PLAY=$(i '\xef\x81\x8b'); PAUSE=$(i '\xef\x81\x8c'); NEXT=$(i '\xef\x81\x91'); PREV=$(i '\xef\x81\x88'); UP=$(i '\xef\x80\xa8')
r "open Music;see Can't read"
SIM_CARD=$T/empty r "open Music;see No MP3 files;fits"
export SIM_CARD=$T
r "open Music;see 7 songs;see Nothing playing;fits;shot m_idle;tap Cafe;see First Album;music 1;see 0:25;see $PAUSE;fits;shot m_play;tap $PAUSE;music 0;tap $PLAY;music 1;tap $NEXT;see 0:30;listen 4;tap $PREV;see 0:30;tap $PREV;see 0:25"
mkdir -p $T/long/Music; for n in 1 2; do ffmpeg -v error -y -f lavfi -i "sine=f=300:d=600" -b:a 64k -metadata title="Long Song $n" -metadata artist=Me $T/long/Music/$n.mp3; done
# turning keeps playing; leaving keeps playing; Control Center drives it
SIM_CARD=$T/long r "open Music;tap Long Song 1;wait 3;tilt 0;music 1;see 10:00;fits;shot m_port;tap Home;music 1;at 360,10:360,140;see Control Center;see Long Song 1;fits;shot m_cc;tap $PAUSE;music 0;tap $PLAY;music 1;tap $NEXT;see Long Song 2"
# seek by dragging the bar; the list rolls on to the next song by itself
r "open Music;tap Cafe;listen 1;at 700,453:1150,453;listen 1;see 0:2;listen 8;see 0:30;music 1"
# an alarm takes over, then the music comes back; Sound off pauses it
SIM_CARD=$T/long r "open Music;tap Long Song 1;tap Home;open Reminders;tap   New;type Ping;at 1215,690;tap Save;clock 2027-1-1 21:00;see Ping;sound 2;music 0;tap Mark done;sound 0;music 1;at 640,10:640,120;tap $UP;music 0;at 640,700;tap Home;open Music;see Sound is off"
# volume slider: no blip over a playing song, and it matches Control Center
SIM_CARD=$T/long r "open Music;tap Long Song 1;at 1050,670:900,670;sound 0;music 1;shot m_vol;at 640,10:640,120;shot m_volcc;at 640,700;fits;tilt 0;fits;shot m_volp"
# a broken file says so and doesn't hang
r "open Music;tap evil;see Couldn't play;fits"
# long library: scrolling reuses the rows
mkdir -p $T/big/Music; for n in $(seq -w 1 300); do cp "$M/Zed/No Tags Here.mp3" "$T/big/Music/Track $n.mp3"; done
SIM_CARD=$T/big r "open Music;see 300 songs;see Track 001;at 300,600:300,120;not Track 001;see Track 010;fits;shot m_big;tap Track 012;music 1;tap Home;open Music;see Track 012;see Track 014"
rm -rf $T; [ $bad = 0 ] && echo "music app: ALL PASS"
