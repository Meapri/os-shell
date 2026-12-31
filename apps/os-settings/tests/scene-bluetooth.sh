. /tmp/tests/helpers.sh; echo "os-settings: the codec of a headset"
settings --section bluetooth --light; sleep .5; away; shot bluetooth-codecs
yes_ "the codec in use cannot be chosen again" '[ -n "$(where 코덱/LDAC)" ]'; press "코덱/LDAC"; uncalled "set-card-profile" "and does nothing"
press "코덱/SBC-XQ"; called "pactl set-card-profile bluez_card.AA_BB_CC_00_00_01 a2dp-sink-sbc_xq" "switches the codec"; shot bluetooth-switching; sleep 1; away; shot bluetooth-switched
press "코덱/LE Audio (LC3)"; called "pactl set-card-profile bluez_card.AA_BB_CC_00_00_01 bap-duplex" "to LE Audio"; sleep 1
press "코덱/핸즈프리"; called "pactl set-card-profile bluez_card.AA_BB_CC_00_00_01 headset-head-unit" "to the best hands-free codec"; sleep 1
echo a2dp-sink > /tmp/fake/codec; echo "Event 'change' on card #60" >> /tmp/fake/events; sleep .6; away; shot bluetooth-codec-from-outside
press "코덱/AAC"; called "pactl set-card-profile bluez_card.AA_BB_CC_00_00_01 a2dp-sink-aac" "asks for a codec the headset refuses"; sleep 8.3; away; shot bluetooth-refused
rest probe "idle after all this" 2
quit; never probe "failed|rror" "without errors"
yes_ "nothing listens any more" '! pgrep -f "tail -n0 -f"'
