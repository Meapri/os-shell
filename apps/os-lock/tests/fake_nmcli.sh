#!/bin/sh
# Connected while /tmp/fake/wifi exists
case "$*" in
    "radio wifi") echo enabled ;;
    *"wifi list"*) [ -e /tmp/fake/wifi ] && echo "yes:82:WPA2:집_5G" ;;
esac
exit 0
