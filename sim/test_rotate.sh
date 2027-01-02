#!/bin/bash
# Turn the device on every screen: layouts must fit, and nothing in progress may be lost.
cd "$(dirname "$0")"; bad=0; export SIM_STORE=$(mktemp -d)
r() { timeout 90 ./anastasia_sim run "$1" || bad=1; }
UP=$(printf '\xef\x80\xa8')
# all four directions, flat = stay put, back again
r "fits;tilt 0;rot 0;fits;shot p_home;tilt -1;rot 0;tilt 2;rot 2;see Calendar;tilt 1;rot 1;see Calendar;tilt 3;rot 3;fits"
# every screen, both ways
for a in Clock Calendar Notes Reminders Calculator Settings; do
  r "open $a;fits;tilt 0;see Home;fits;shot p_$a;tilt 3;see Home;fits;tap Home;see Reminders;tilt 0;open $a;see Home;fits"
done
r "tilt 0;open Settings;at 600,672;see Save;fits;shot p_settime;tilt 3;see Save;fits"
r "tilt 0;open Settings;tap Setup;wait 3;see HomeNetwork;fits;shot p_wifi;tilt 3;wait 2;see HomeNetwork;fits;tap HomeNetwork;see Connect;type hunter2;tilt 0;see HomeNetwork;see Connect;fits;shot p_wifipass"
r "tilt 0;open Settings;at 360,1000:360,300;tap View;see Battery;fits;shot p_device"
# editor: typed title, switches and pickers survive; saving works after a turn
r "open Reminders;tap   New;fits;type Water plants;tilt 0;see Water plants;fits;shot p_edkb;at 340,1250;see Today at 9:00 PM;fits;shot p_ed;tilt 3;see Today at 9:00 PM;fits;tap Save;see Water plants;tilt 0;see Water plants;tap Water;see Edit reminder;see Delete;fits;shot p_ededit"
# note: turned mid-sentence, before the autosave
r "open Notes;tap   New;tilt 0;type Half a ;fits;shot p_notekb;tilt 3;type thought;tilt 0;see Half a thought;tap Home;open Notes;see Half a thought;fits;shot p_note"
# calculator and graph keep their place
r "open Calculator;tap x;tap ^;tap 2;tilt 0;see x^2;fits;tap Graph;see y = x^2;fits;at 400,700;see x =;shot p_graph;tilt 3;see x =;fits;tilt 0;see x =;tap Calculator;see x^2"
# calendar: selected day kept; Control Center stays open
r "open Calendar;tap 15;tilt 0;see Friday, Jan 15;fits;at 360,10:360,140;see Control Center;fits;shot p_cc;tilt 3;see Control Center;fits"
# alarm: popup follows, keeps ringing, buttons work
r "clock 2027-1-1 21:00;see Snooze;sound 2;tilt 0;see Mark done;sound 2;fits;shot p_alarm;tilt 3;see Mark done;sound 2;tap Mark done;not Snooze;sound 0"
# Rotate Lock holds in any direction, and lets go again
r "tilt 0;at 360,10:360,140;tap $(printf '\xef\x81\xb9');at 360,1100;not Control Center;tilt 3;rot 0;tilt 1;rot 0;at 360,10:360,140;tap $(printf '\xef\x81\xb9');tilt 3;rot 3"
# never while a finger is down
SIM_TILT=0 r "rot 0;fits"
rm -rf "$SIM_STORE"; [ $bad = 0 ] && echo "rotate: ALL PASS"
