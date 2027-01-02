#!/bin/bash
# Drive Calendar, Notes, Reminders and alarms with real taps. Each r = one power-on.
cd "$(dirname "$0")"; bad=0; export SIM_STORE=$(mktemp -d)
r() { timeout 90 ./anastasia_sim run "$1" || bad=1; }
# reminder: default time is the next full hour, rings on time, loops, snoozes, marks done
r "see Calendar;see Notes;open Reminders;see No reminders;tap   New;see New reminder;type Take out trash;shot ed_new;at 1215,690;shot ed_rem;see Today at 9:00 PM;tap Save;see Take out trash;see Today, 9:00 PM;tap Home;wait 3500;not Snooze;wait 105;see Snooze;see Take out trash;see Today, 9:00 PM;sound 2;shot alarm;tap Snooze;sound 0;not Snooze;wait 480;not Snooze;wait 125;see Snooze;sound 2;wait 310;see Snooze;sound 0;tap Mark done;not Snooze;open Reminders;see Take out trash;shot rem_done"
# calendar event on another day; survives a reboot
r "open Reminders;see Take out trash;tap Home;open Calendar;see January 2027;see Friday, Jan 1;see Take out trash;tap 15;see Friday, Jan 15;see Nothing planned;tap New event;type Dentist appointment;at 1215,690;see Jan 15 at 9:00 PM;tap Save;see Dentist;see 9:00 PM;shot cal;tap Today;not Dentist"
r "open Calendar;tap 15;see Dentist;tap Dentist;see Edit event;tap Delete;see Delete?;tap Delete?;see Nothing planned"
# month arithmetic and validation
r "open Calendar;tap 31;tap $(printf '\xef\x81\x94');see February 2027;see Sunday, Feb 28;tap New event;at 1215,690;tap Save;see Type a title;tap Cancel;see February 2027;tap Today;see January 2027"
# missed while switched off: shown once, no endless ringing
r "open Reminders;tap   New;type Call Mom;at 1215,690;tap Save;see Call Mom"
r "clock 2027-1-3 10:00;see Missed reminder;see Fri, Jan 1, 9:00 PM;sound 1;shot missed;tap Dismiss;open Reminders;see Overdue;shot rem_late"
# sound off is announced in the editor and the alarm stays silent but visible
r "at 640,10:640,120;see Control Center;see Volume;shot cc;tap $(printf '\xef\x80\xa8');at 640,700;see $(printf '\xef\x80\xa6');open Reminders;tap   New;type Quiet one;at 1215,690;see Sound is off;shot ed_mute;tap Save;clock 2027-1-1 21:00;see Quiet one;sound 0;tap Mark done"
# notes: typed, autosaved, two notes, reopened after reboot, deleted
r "open Notes;see No notes yet;tap   New;type Grocery list|milk|eggs;shot note_kb;wait 5;see Grocery list"
r "open Notes;see Grocery list;tap   New;type Ideas for Anastasia;tap Home;open Notes;see Ideas for;see Grocery;tap Grocery;see eggs;shot notes;tap Delete;tap Delete?;not Grocery;see Ideas"
r "open Notes;see Ideas;not Grocery;tap Home;open Settings;see Alarm sound;shot settings"
# alarm while typing a note: nothing is lost
r "open Reminders;tap   New;type Ping;at 1215,690;tap Save;tap Home;open Notes;tap   New;type half a thou;clock 2027-1-1 21:00;see Ping;tap Mark done;type ght;tap Home;open Notes;see half a thought"
rm -rf "$SIM_STORE"; [ $bad = 0 ] && echo "apps: ALL PASS"
