#!/bin/bash
# A scripted engine that speaks Claude Code's stream-json, for os-agentd in the tests.
#   기다려   keeps running until it is cancelled
#   실패     fails
#   왜 실패  a short answer with a diff
#   길게     a long answer, word by word
prompt=$(cat)
resumed=; for a in "$@"; do [ "$last" = --resume ] && resumed=$a; last=$a; done
session=${resumed:-s-$$}
[ -n "$FAKE_ENGINE_LOG" ] && printf '%s\n----\n' "resume=$resumed ${prompt}" >> "$FAKE_ENGINE_LOG"
echo "{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"$session\"}"
echo '{"type":"stream_event","event":{"type":"message_start","message":{"id":"m1"}}}'
text() { printf '{"type":"stream_event","event":{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"%s"}}}\n' "$1"; }
use() { echo "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"name\":\"$1\",\"input\":{\"command\":\"$2\"}}]}}"; }
result() { echo "{\"type\":\"result\",\"session_id\":\"$session\",\"is_error\":${2:-false},\"result\":\"$1\"}"; }
case $prompt in
*왜*실패*)
    use Read 'src/tile_cache.cpp'; sleep .1; use Bash 'cmake --build build --target tile_cache 2>&1 | tail -n 40'; sleep .1
    text 'tile_cache.cpp가 std::mutex를 쓰는데 헤더가 빠져 있어요. 4번째 줄을 추가하면 돼요.\n\n```diff\n@@ -3,2 +3,3 @@\n #include <memory>\n+#include <mutex>\n #include <vector>\n```'
    result '' ;;
*실패*) use Bash 'false'; result '엔진이 작업을 끝내지 못했어요' true; exit 1 ;;
*기다려*) text '확인하고 '; use Bash 'hyprctl clients -j'; exec sleep 60 ;;
*길게*)
    use Read '~/Projects/os-shell/src/agent/README.md'; sleep .1
    use Bash 'hyprctl -j workspaces'; sleep .1
    use Bash 'cmake --build build'; sleep .1
    answer='## 현재 화면 요약\n\n지금 열려 있는 창은 **세 개**이고, 그중 하나가 `Space 91`에서 돌아가고 있어요.\n\n- **편집기**: `agent_hub_panel.cpp`를 수정하는 중이에요\n- **터미널**: 마지막 빌드가 경고 없이 끝났어요\n- **브라우저**: Wayland 프로토콜 문서를 보고 있어요\n\n```\ncmake --build build\nctest --test-dir build\n```\n\n### 다음에 할 일\n\n1. 미리보기가 닫힐 때 캡처가 멈추는지 확인하기\n2. 조합 중인 한글이 유지되는지 확인하기\n\n필요하면 제가 이어서 테스트를 돌리고 결과를 정리해 드릴게요.'
    while [ -n "$answer" ]; do
        piece=${answer:0:6}; [ "${piece: -1}" = "\\" ] && piece=${answer:0:7}
        text "$piece"; answer=${answer:${#piece}}; sleep "${FAKE_ENGINE_PACE:-.03}"
    done
    result '' ;;
*) text '안녕'; use Bash 'ls -l'; sleep .1; text '하세요'; result '안녕하세요' ;;
esac
