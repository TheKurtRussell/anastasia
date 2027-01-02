#!/bin/bash
# Camera and camera roll. Makes its own pictures, including rotated and broken ones.
cd "$(dirname "$0")"; bad=0; T=$(mktemp -d); C=$T/card; mkdir -p $C/Photos/sub $C/DCIM $C/Music
convert -size 200x150 xc:red \( -size 200x150 xc:lime \) +append \( \( -size 200x150 xc:blue \) \( -size 200x150 xc:yellow \) +append \) -append $T/up.png
# Orientation tag via a hand-made EXIF block: pixels stored turned, tag says how to undo it
python3 - $T $C <<'PY'
import sys,subprocess,struct,os,time
T,C=sys.argv[1:3]
for o,rot in ((1,0),(3,180),(6,270),(8,90)):
    subprocess.run(['convert',f'{T}/up.png','-rotate',str(rot),'-quality','92',f'{T}/r.jpg'],check=True)
    d=open(f'{T}/r.jpg','rb').read(); tiff=b'II*\0\x08\0\0\0'+struct.pack('<HHHIHHI',1,0x112,3,1,o,0,0)
    a=b'Exif\0\0'+tiff; p=f'{C}/Photos/o{o}.jpg'; open(p,'wb').write(d[:2]+b'\xff\xe1'+struct.pack('>H',len(a)+2)+a+d[2:]); t=time.time()-86400*o; os.utime(p,(t,t))
d=open(f'{T}/r.jpg','rb').read(); open(f'{C}/Photos/broken.jpg','wb').write(d[:2]+b'\xff\xe1\x00\x40Exif\0\0II*\0\xff\xff\xff\xff'+os.urandom(3000))
for n in ('broken.jpg',): os.utime(f'{C}/Photos/{n}',(1.6e9,1.6e9))
PY
cp $T/up.png $C/Photos/sub/deep.png; cp $T/up.png $C/DCIM/shot.png; touch -d 2020-01-01 $C/Photos/sub/deep.png $C/DCIM/shot.png; echo hi > $C/Photos/notes.txt; echo junk > $C/Photos/._junk.jpg
convert $T/up.png -resize 1280x720! $T/src.jpg; convert $T/up.png -resize 160x96! -strip $T/small.jpg; cp -r $C $T/card2
gcc -g -O1 -fsanitize=address,undefined -w -I../src test_clean.c ../src/photo_clean.c -lm -o /tmp/tc && ASAN_OPTIONS=detect_leaks=0 /tmp/tc || bad=1
gcc -g -fsanitize=address,undefined -w -DVIDEO_SLOT_TEST -Ivfsstub -I../src test_video_slot.c ../src/video_slot.c -o /tmp/tv && /tmp/tv || bad=1
gcc -g -O1 -fsanitize=address,undefined -w -I../src test_photos.c ../src/photos.c ../src/mp4.c ../src/files.c ../src/music.c ../src/organizer.c -lm -o /tmp/tp && ASAN_OPTIONS=detect_leaks=0 timeout 120 /tmp/tp $C $T || bad=1
# the apps (test card: 7 pictures, one broken)
export SIM_STORE=$(mktemp -d) SIM_CARD=$T/card2
r() { timeout 120 ./anastasia_sim run "$1" || { bad=1; echo "  ^ in: ${1:0:70}"; }; }
H="at 90,84"
r "open Camera;see Starting;listen 1;camera 1;not Starting;fits;at 84,360;listen 1;not saved;$H;listen 1;camera 0;see Calendar;open Photos;listen 2;see 8 photos;fits"
# turning keeps the camera running; upside down too; leaving stops it
r "open Camera;listen 1;tilt 0;opened 1;camera 1;fits;tilt 2;opened 1;tilt 3;opened 1;fits;at 360,10:360,140;see Control Center;camera 1;at 640,700;$H;listen 1;camera 0"
# the shutter is opposite the lens in all four directions, and works there
r "open Camera;listen 1;tilt 0;listen 1;fits;tilt 1;listen 1;fits;tilt 2;listen 1;fits;tap Timer off;at 360,130;see 3;at 360,130;tilt 0;listen 1;at 360,1184;see 3;at 360,1184;tilt 1;listen 1;at 1196,360;see 3;at 1196,360;tilt 3;listen 1;at 84,360;see 3;at 84,360;opened 1"
# timer: counts down, second tap cancels
r "open Camera;listen 1;tap Timer off;see Timer 3s;at 84,360;see 3;listen 1;at 84,360;listen 4;$H;open Photos;listen 2;see 8 photos;tap Home;open Camera;listen 1;tap Timer 3s;see Timer 10s;tap Timer 10s;see Timer off;tap Timer off;at 84,360;listen 5;$H;open Photos;listen 2;see 9 photos"
SIM_NOCAM=1 r "open Camera;listen 1;see didn't start;see finding the sensor;fits;shot f1;tap Try again;opened 2;listen 1;see Try again;$H;camera 0"
cp -r $T/card2 $T/card3; cp /tmp/o.mp4 /tmp/o.mp4 2>/dev/null
SIM_CARD=$T/card3 r "open Camera;listen 1;tap Photo;see Video;at 84,360;listen 1;see 0:0;not Home;not Timer;tilt 0;rot 3;listen 2;at 84,360;listen 2;see Home;tilt 0;listen 1;fits;tilt 2;listen 1;fits;tap Timer off;at 360,130;see 3;listen 4;not Home;fits;at 360,130;listen 2;see Home;tap Video;see Photo;at 90,84;tilt 3;listen 1;camera 0;open Photos;listen 2;see 0:23;fits;at 100,220;listen 1"
SIM_CARD= r "open Camera;listen 1;tap Photo;at 84,360;listen 1;see No microSD card;see Home"
SIM_CRASH=1 r "see Restarted after;fits;shot f2;tilt 0;see Restarted after;fits;tap OK;not Restarted;open Camera;listen 1;camera 1"
SIM_CARD= r "open Photos;listen 1;see Insert;fits;tap Camera;listen 1;see Insert a microSD;at 84,360;listen 1;see Not saved;$H;listen 1;camera 0"
mkdir $T/empty; SIM_CARD=$T/empty r "open Photos;listen 1;see No photos yet;fits;tilt 0;see No photos yet;fits;at 620,100;listen 1;camera 1;at 360,1184;listen 2;at 80,1184;listen 1;see 1 of 1;tap Delete;tap Delete it;listen 1;see No photos yet"
# viewer: swipe both ways, ends, tap hides controls, zoom and pan, turn keeps the place, slideshow, delete
r "open Photos;listen 2;at 100,220;listen 1;see 1 of 9;fits;at 900,360:300,360;listen 1;see 2 of 9;at 300,360:900,360;listen 1;see 1 of 9;at 300,360:900,360;listen 1;see 1 of 9;at 900,360:300,360;listen 1;at 640,400;listen 1;not 2 of 9;at 640,400;listen 1;see 2 of 9;tilt 0;listen 1;see 2 of 9;fits;tilt 3;listen 1;see 2 of 9"
r "open Photos;listen 2;at 100,220;listen 1;dbl 300,300;listen 2;see 1 of 9;shot z1;at 300,300:900,500;see 1 of 9;dbl 300,300;listen 1;at 900,360:300,360;listen 1;see 2 of 9;tap Delete;see from the card;tap Cancel;see 2 of 9;tap Delete;tap Delete it;listen 1;see 2 of 8;tap Slideshow;not Slideshow;listen 5;at 640,360;listen 1;see 3 of 8;tap Stop;listen 6;see of 8;tap Photos;listen 1;see 8 photos"
r "open Photos;listen 2;at 100,220;listen 1;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;at 900,360:300,360;listen 2;see 8 of 8;fits"
rm -rf "$T" "$SIM_STORE"; [ $bad = 0 ] && echo "photos app: ALL PASS" || echo "photos app: FAILED"
