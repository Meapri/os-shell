. /tmp/tests/e2e/session-helpers.sh
echo "the real lock, opened by a face"
/tmp/bin/uiui-record 60 390 340 200 3 $O/film-lock > $O/film-lock-summary.txt & recorder=$!; sleep .3
session "locks" --mock-password secret --mock-lumen-id matched --stats
yes_ "a match unlocks it" '(( $(locked) == 0 ))'; left 0 "os-lock ends"; wait $recorder
[ -e $O/KEEP_FILMS ] || rm -f $O/film-lock.raw
session "locks again" --mock-password secret --mock-lumen-id not-recognized --stats
says 'lumenId=not_recognized' "another face does not"; sleep 1.6
expect "still locked" "$(locked) == 1"; away; still "waiting"
inject type 'secret<Enter>'; yes_ "the password still does" '(( $(locked) == 0 ))'; left 0 "ends"
from[probe]=0; never probe "failed|rror|warning" "without errors"
