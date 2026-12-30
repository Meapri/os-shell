. /tmp/tests/helpers.sh; echo "os-settings: pictures"
away
picture() { settings --section "$1" ${3:-}; SETTLE=2; shot "$2"; quit; }
SETTLE=2
picture appearance settings-light-appearance --light
picture network settings-network --light
picture input settings-input --light
picture power light-power --light
picture lumen light-lumen --light
picture bluetooth light-bluetooth --light
echo dark > ~/.local/state/system-theme
picture appearance settings-dark-appearance
picture agent settings-agent
picture network dark-network
picture input dark-input
picture sound dark-sound
picture windows dark-windows
picture power dark-power
picture trackpad dark-trackpad
picture about dark-about
