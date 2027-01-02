#!/bin/bash
# Files: core tests, then the app driven by taps on a scratch "card".
cd "$(dirname "$0")"; bad=0; T=$(mktemp -d); C=$T/card; mkdir -p $C/Music/Sub $C/Photos $T/fs
gcc -g -O1 -fsanitize=address,undefined -w -I../src test_files.c ../src/files.c ../src/music.c ../src/organizer.c ../src/photos.c ../src/mp4.c -lm -o /tmp/tf && ASAN_OPTIONS=detect_leaks=0 /tmp/tf $T/fs || bad=1
ffmpeg -v error -y -f lavfi -i "sine=f=300:d=60" -b:a 64k -metadata title="Test Tune" $C/Music/tune.mp3; ffmpeg -v error -y -f lavfi -i "testsrc2=s=1600x900:d=1" -frames:v 1 $C/Photos/beach.jpg
printf 'Milk\nEggs\n' > $C/list.txt; head -c 5000 /dev/urandom > $C/data.bin; for n in $(seq 1 120); do echo $n > "$C/Music/Sub/note $n.txt"; done
export SIM_CARD=$C
r() { timeout 90 ./anastasia_sim run "$1" || bad=1; }
ok() { eval "$1" || { echo "FAIL check: $1"; bad=1; }; }
i() { printf "$1"; }; UP=$(i '\xef\x81\xb7')
SIM_CARD= r "open Files;wait 1;see microSD card;see 28.4 GB free" >/dev/null
r "open Files;see microSD card;see 4 items;see 28.4 GB free;see Photos;fits;shot f_root;tap Music;see tune.mp3;tap Sub;see Music/Sub;see note 2.txt;at 600,600:600,150;not note 2.txt;fits;tap $UP;see tune.mp3;tap $UP;see microSD card"
# create a folder and a text file, write in it, turning half way
r "open Files;tap   New;fits;shot f_new;tap Folder;see New folder;tap Create;see Type a name;key Trip/1;tap Create;see can't contain;key Trip;tilt 0;see New folder;fits;shot f_name;tap Create;see Created Trip;tilt 3;tap Trip;see This folder is empty;tap   New;tap Text file;key plan;tap Create;see plan.txt;tap plan.txt;at 600,300;type day one;tilt 0;see day one;see Save;fits;shot f_edit;tap Save;see Saved plan.txt"
ok '[ "$(cat $C/Trip/plan.txt)" = "day one" ]'
# select, copy, paste, paste again, cut and move, rename, delete
r "open Files;hold list.txt;see Done;see Rename;fits;shot f_sel;tap Copy;see 1 item copied;tap Trip;shot f_paste;tap Paste here;see Copied 1 item;see list.txt;tap Paste here;see list (2).txt;tap Clear;not Paste here;hold list (2);tap Cut;tap $UP;tap Photos;tap Move here;see Moved 1;see list (2).txt;hold list (2);tap Rename;see Rename;key food.txt;tap   Rename" >/dev/null
r "open Files;tap Photos;hold list (2);tap Rename;key food.txt;at 830,287;see Renamed to food.txt;see food.txt;hold food;tap Delete;see can't be undone;fits;shot f_del;at 830,257;see Deleted 1 item;not food.txt"
ok '[ -f $C/list.txt ] && [ -f $C/Trip/list.txt ] && [ ! -e "$C/Trip/list (2).txt" ] && [ ! -e $C/Photos/food.txt ]'
# folder into itself is refused; select all; cancel a delete
r "open Files;hold Trip;tap Copy;tap Trip;tap Paste here;see inside itself;tap Clear;tap Select;tap All;tap Delete;see Delete 2 items;tap Cancel;tap Done;see plan.txt"
# picture, unknown type, song opens the player, and deleting a playing song is safe
r "open Files;tap Photos;tap beach;wait 1;fits;shot f_img;tilt 0;wait 1;fits;shot f_imgp;tap Files;see beach.jpg;tap $UP;tap data.bin;see no preview;tap Files;see data.bin;tap Music;tap tune.mp3;see Test Tune;music 1;tap Home;open Files;see tune.mp3;hold tune;tap Delete;at 520,258;listen 1;not tune.mp3;music 0;tap Home;open Music;see No MP3"
# no card; rotation while selecting
SIM_CARD=/nonexistent r "open Files;fits" >/dev/null
r "open Files;hold list.txt;tilt 0;see Done;fits;tap Copy;see 1 item copied;tilt 3;see 1 item copied;fits;tap Home;see Calendar"
rm -rf $T; [ $bad = 0 ] && echo "files app: ALL PASS"
