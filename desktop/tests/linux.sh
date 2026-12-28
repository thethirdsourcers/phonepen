#!/bin/bash
# Runs the Linux app on a virtual screen and plays the phone. Usage: linux.sh path/to/phonepen folder-for-pictures
set -eu
app=$(realpath "$1") out=$2 here=$(dirname "$(realpath "$0")")
work=$(mktemp -d)
mkdir -p "$out"
export HOME=$work XDG_DATA_HOME=$work/data PHONE_FILE=$work/phone.json PHONEPEN_PORT=${PHONEPEN_PORT:-45999} NO_AT_BRIDGE=1 DISPLAY=:97
unset WAYLAND_DISPLAY
trap 'kill $(jobs -p) 2>/dev/null || true' EXIT
phone() { python3 "$here/phone.py" "$@"; }
picture() { import -window root "$out/$1.png"; }

echo "update check: $("$app" --updates)" # no check: the website may be down
Xvfb :97 -screen 0 1600x1000x24 +extension Composite >/dev/null 2>&1 &
sleep 1
openbox 2>/dev/null &
picom --backend xrender >/dev/null 2>&1 &
xsetroot -solid '#3a6ea5' 2>/dev/null || true
xterm -title Editor -geometry 90x30+300+200 &
sleep 1
"$app" 2>"$out/log.txt" &
pid=$!
sleep 2
picture 1-pairing
code=$(zbarimg -q --raw "$out/1-pairing.png") # the code on screen has to be readable by a camera
phone pair "$code"
phone run "p 1 30" "sleep 1.2" & sleep 0.8; picture 2-page; wait $! # with signal bars
phone run "c mode screen d0" "sleep 0.5" "wave 400 300 1500 300" "h 1300 900" "state mode=screen" "sleep 0.3" print & sleep 2.2; picture 3-screen; wait $!
xdotool mousemove 700 400 click 1 # goes through the ink to the window below
[ "$(xdotool getactivewindow getwindowname)" = Editor ]
phone run "c targets" "app screen Editor" "sleep 0.5" "wave 400 300 1500 300" "sleep 1" "c mode mouse d0" "sleep 0.3" "h 1300 600" "sleep 0.2" & sleep 1.6; picture 4-window; wait $!
eval "$(xdotool getmouselocation --shell)"
[ $((X - 800)) -lt 3 ] && [ $((800 - X)) -lt 3 ] && [ $((Y - 500)) -lt 3 ] && [ $((500 - Y)) -lt 3 ]
phone run "c mode page" "c next" "sleep 1.6" "state prev=true"
kill -TERM $pid; wait $pid
python3 - "$XDG_DATA_HOME/phonepen/notes.json" <<'P'
import json, sys
book = json.load(open(sys.argv[1]))
assert len(book["pages"]) == 2 and len(book["pages"][0]["strokes"]) == 5, [len(p["strokes"]) for p in book["pages"]]
P
grep -iE 'critical|error|sanitizer' "$out/log.txt" && exit 1
echo "linux ok"
