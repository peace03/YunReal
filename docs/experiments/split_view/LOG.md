# 분할 비교 — 에디터 뷰포트 슬라이더와 오프라인 비교 페이지

기준 `252528d`. 참고한 아이디어: NVlabs/nanolize 의 nano-code2video(Apache-2.0, `THIRD_PARTY_LICENSES.md`). 코드는 새로 썼습니다.
캡처: `%LOCALAPPDATA%\YunReal\split_view_shots\`(오너 승인 전 삭제 금지). 못 한 것과 한계: [IMPOSSIBLE.md](IMPOSSIBLE.md).

## 구조

| 부분 | 내용 |
|---|---|
| 화면 만들기 | `EngineRuntime::set_debug_view(Off·Clay·Wireframe)`. 클레이·와이어프레임을 새 RGBA8 텍스처 `clay`·`wireframe`에 그림. `final_ldr`은 읽지도 쓰지도 않으므로 오른쪽은 항상 원래 최종 렌더. 꺼져 있으면 패스·파이프라인·텍스처를 만들지 않음 |
| 에디터 | 툴바 `분할 비교` 버튼에서 왼쪽 화면을 고름(기본 끔). 뷰포트의 구분선을 끌거나 화살표 키로 옮김. 왼쪽 텍스처를 같은 사각형에 자르기 영역만 줄여 겹쳐 그림 |
| 비교 페이지 | `분할 비교 → HTML 내보내기`, 또는 `yunreal_cli compare-html <왼쪽> <오른쪽> --out <파일>`. 그림과 Noto Sans KR 을 내장한 파일 하나. CSP `default-src 'none'`이라 외부 요청이 없음. `#pos=25`로 처음 위치 지정 |
| 창 없는 실행 | `yunreal_editor --headless --split clay --split-pos 45 --split-html <파일>` |
| MCP | `render.set_debug_view`, `render.capture_aov`의 `clay`·`wireframe` |

## 확인 결과 (2026-12-26, RTX 3070 Laptop, 전부 창 없이)

| 확인 | 결과 |
|---|---|
| 끔: 기준 빌드 ↔ 새 빌드, 1080p | 네 장면(arena·spheres·fx·경로 D) 모두 픽셀 차이 0. 클레이·와이어프레임을 함께 그린 프레임의 `lit`도 차이 0 |
| 에디터 뷰포트, 끔 | 건드리지 않은 에디터와 차이 0. 켰다가 끈 뒤에도 0 |
| 에디터 뷰포트, 켬 | 위치 0·25·50·75·100 %에서 구분선 오른쪽 차이 0(클레이·와이어프레임 모두) |
| 비교 페이지(Chrome headless) | 다섯 위치, 끌기, 화살표·End 키, 초점 테두리, 가운데 버튼, 실제 크기, 1920×1080·2560×1080·600×800·360×740 넘침 없음, 네트워크 요청 0, 스크립트·CSP 오류 0 |
| Vulkan 검증 오류 | 0(캡처 전부, 경로 D 에디터 24프레임, 성능 게이트) |
| 디버그 전체 시험 | 1223개 중 실패 0, 건너뜀 4(Steam Audio 3, VFX 플립북 1). 그 뒤 페이지의 초점 테두리만 고치고 `[split_compare]`·`[split_view]`를 다시 통과 |
| `d20c35c` 위로 리베이스한 뒤 | 디버그 빌드 경고 0, 전체 시험 재실행: 1225개 중 실패 0, 건너뜀 4(같은 항목). 새로 들어온 엔진 변경은 물리 기구 복원뿐이라 성능과 릴리스 캡처는 다시 재지 않음 |
| 빌드 | 디버그·릴리스 모두 엔진 코드 경고 0(`/W4 /WX`) |

![에디터](shots/sheet_editor.jpg)
![비교 페이지](shots/sheet_html.jpg)

## 성능 (경로 D, 1080p, GPU 단독 잠금)

끔 상태의 정식 게이트(`perf_gate.py`, 3회):

| 카메라 | p50 ms | p99 ms | 판정 |
|---|---|---|---|
| player | 13.33 | 15.11 | 통과 |
| review_cam | 13.27 | 14.37 | 통과 |

기준 빌드와 번갈아 3회씩 잰 p50:

| 카메라 | 기준 | 새 빌드 |
|---|---|---|
| player | 13.29 / 13.26 / 13.27 | 13.26 / 13.30 / 13.30 |
| review_cam | 13.27 / 13.29 / 13.26 | 13.30 / 13.30 / 13.28 |

맨 처음 게이트 실행은 player p99 34.85 ms(비율 2.66)로 **실패**했습니다(p50 13.22). 3회 중 2회에 튄 프레임이 있었고 원인은 찾지 못했습니다. 위의 교차 측정 6회와 마지막 게이트에서는 다시 나오지 않았습니다.

화면을 켰을 때:

| 화면 | p50 ms | p99 ms | 15 ms |
|---|---|---|---|
| 끔 | 13.28 | 14.92 | 안 |
| 클레이 | 13.33 | 14.45 | 안(패스 0.077 ms) |
| 와이어프레임 | 34.55 | 36.73 | **초과** |

## 다시 돌리기

```
python -P docs/experiments/split_view/tools/split_view.py shots --exe <player.exe> --out <폴더> --aovs lit,clay,wireframe
python -P docs/experiments/split_view/tools/split_view.py diff <폴더A> <폴더B>
python -P docs/experiments/split_view/tools/split_view.py bench --exe <player.exe>
node docs/experiments/split_view/tools/check_page.mjs <chrome.exe> <페이지.html> <캡처 접두어>
```
