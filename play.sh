#!/bin/zsh
# Start Call of Duty 2 Multiplayer (native Apple Silicon port).
#   ./play.sh                       -> main menu
#   ./play.sh 37.44.215.192:28960   -> connect straight to a server
#   ./play.sh +set name Foo ...     -> any other game arguments pass through
# Window mode: COD2_FULLSCREEN=0 ./play.sh   (Cmd-Return toggles in game)
# Cmd-P in game: 20 s profile capture -> prof/
set -e
here=${0:A:h}
cd "$here"
root=${COD2_ROOT:-$here/game}   # Mac game folder (default: ./game)
make -s >/dev/null            # rebuild only if sources changed
if ! defaults read com.aspyr.callofduty2 codkey >/dev/null 2>&1; then
    echo "No CD key set. Set it with: defaults write com.aspyr.callofduty2 codkey XXXXXXXXXXXXXXXXXXXX"
fi
log="$here/last_run.log"
if [[ $# -ge 1 && $1 == *:* && $1 != +* ]]; then
    server=$1; shift
    set -- +connect "$server" "$@"
fi
echo "Starting CoD2 (log: $log)"
exec ./cod2 --root "$root" "$@" >"$log" 2>&1
