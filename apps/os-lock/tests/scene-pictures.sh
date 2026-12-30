echo "pictures"
lock --delay 300
away; settle_minute 45; shot lock-dark
theme light; says 'light=1 .*wallpapers=2' "follows the theme to light, painting once more"; sleep .8; shot lock-light
theme dark; says 'light=0' "and back to dark"; play; says 'media=1' "a player appears"; sleep 1; shot lock-dark-media
kill $PLAYER; says 'media=0' "and its card goes with it"; sleep .6
inject type 'wrong'; inject hold 58 40; says 'caps=1' "Caps Lock is noticed"
inject hold 28 30; says 'checking=0 .*failures=1 .*message=\[비밀번호가 올바르지 않습니다\]' "a wrong password is refused"
# A connected keyboard of its own per injector: Caps Lock is told with every key it presses
inject hold 58 40 type 'abcdefghi'; sleep .9; says 'caps=1 .*failures=1 dots=9' "typing goes on, the message stays"; shot lock-dark-error
theme light; sleep .9; play; says 'media=1' "a player appears"; sleep .8; shot lock-light-error-media
never probe "failed|rror" "without errors"
