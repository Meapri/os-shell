#!/bin/sh
# Speaks Claude Code's stream-json. A prompt with 기다려 keeps it running until it is cancelled.
prompt=$(cat)
echo '{"type":"system","subtype":"init","session_id":"s-1"}'
echo '{"type":"stream_event","event":{"type":"message_start","message":{"id":"m1"}}}'
text() { printf '{"type":"stream_event","event":{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"%s"}}}\n' "$1"; }
text '안녕'
echo '{"type":"assistant","message":{"content":[{"type":"tool_use","name":"Bash","input":{"command":"ls -l"}}]}}'
case $prompt in *기다려*) exec sleep 30;; esac
sleep 0.1
text '하세요'
echo '{"type":"result","session_id":"s-1","result":"안녕하세요"}'
