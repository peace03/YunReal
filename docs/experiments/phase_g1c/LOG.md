# Phase G1-c(항목 236) 기록 — 멀티 씬 전환·스트리밍

- 계획: [`PLAN.md`](PLAN.md), 한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md), 수치 원본: [`results/`](results/)
- 환경: RTX 3070 Laptop 8 GB, 1920×1080, 릴리스 빌드, 측정 직전·직후 GPU 배경 부하 0%

## 1. 결과

| 항목 | 결과 |
| --- | --- |
| CPU 누수(살아 있는 힙) | 엘리베이터 60회 `-0.31 KiB/전환`, 무거운 쌍 80회 `-0.42 KiB/전환` → 증가 없음 |
| GPU 누수 | 버퍼·텍스처·파이프라인 수가 처음과 끝에서 같음. 엘리베이터 VRAM `420.43 MiB` 고정, 무거운 쌍 `444~450 MiB` 사이 왕복 |
| 지연 파괴 큐 | 넣은 수 = 파괴한 수, 대기 0 |
| Vulkan 검증 오류 | `0`(레이어 활성 확인) |
| 전환 중 최대 프레임 | 엘리베이터 12회 `14.92 ms`, 무거운 쌍 12회 `264.07 ms`(은폐된 교체 한 프레임) |
| 컴퓨트·RT 예열 | 드라이버 캐시가 비었을 때 교체 프레임 중앙값 `6,809 → 348 ms`(각 3회) |
| 기능을 쓰지 않을 때 | 3개 장면 921,600픽셀 중 차이 `0`, PNG 바이트 동일 |
| `perf_gate` | 5/5 PASS. 경로 D p50 `9.29 / 9.23 ms`(기준 빌드 `9.29 / 9.16 ms`) |

## 2. 측정 방법

`tools/measure_transitions.py`가 `yunreal_player --mcp`의 `world.transition`을 호출한다. 한 프레임 시간은 고정 스텝 1회 + `render_frame()`의 실제 경과 시간이고, 단계별로 나눠 집계한다.

- **누수**: A→B→A 왕복마다 A가 안정된 뒤 잰다. 살아 있는 힙은 모든 프로세스 힙의 `HeapSummary::cbAllocated` 합, 커밋은 `PrivateUsage`, VRAM은 `VK_EXT_memory_budget`, 객체 수는 RHI 풀이다. 앞 1/3을 버리고 최소제곱 기울기를 구한다.
- **정지**: 검증 레이어 없이, 플레이어 시동 비용을 빼려고 먼저 90프레임을 그린 뒤 잰다.
- **예열**: `YR_PIPELINE_CACHE_DIR`를 빈 폴더로, `__GL_SHADER_DISK_CACHE=0`으로 두고 매번 `.yrpc`를 지운다. 저널을 켠 실행과 끈 실행을 번갈아 3회 돌렸다. 목적지는 프로브 GI·다중 광원을 켠 `lighting_lab`이다.

## 3. 단계별 최대 프레임(ms, 1080p, 두 번째 왕복 이후)

| 단계 | 엘리베이터 | 무거운 쌍 |
| --- | --- | --- |
| loading | 7.49 | 10.34 |
| covering | 6.51 | 9.73 |
| swapping | 14.92 | 264.07 |
| warming | 9.24 | 24.36 |
| revealing | 4.80 | 11.37 |

전환이 끝난 뒤 60프레임을 더 그린 구간에서는 엘리베이터 `15.64 ms`, 무거운 쌍 `9.14 ms`가 최대였다. 교체 비용 중앙값(엘리베이터): 검증 `7.06`, 스냅샷 `1.77`, 이전 레벨 정리 `0.03`, 활성화 `2.95 ms`.

## 4. 컴퓨트·RT 예열(교체 프레임, ms)

| 조건 | 3회 값 |
| --- | --- |
| 캐시 없음, 저널 없음 | 5,466 / 6,809 / 17,392 |
| 캐시 없음, 저널 재생 | 348 / 1,408 / 206 |
| 캐시·저널 모두 있음(1회) | 155 |

저널 38개 중 24개는 이미 만들어져 있어 건너뛰고, 레이 쿼리 파이프라인 14개를 워커가 4.6~7.1초에 컴파일했다. 전환 전체 시간은 줄지 않고(중앙값 `7.9 → 7.7초`), 멈춤이 로딩 중 진행으로 바뀐다.

## 5. 만들면서 찾은 문제

- **교체 프레임 1,867 ms → 28.9 ms(upsilon_v2)**: 추적해 보니 `DiegeticScreen`의 MSDF 글꼴 아틀라스를 렌더 스레드가 새로 굽고 있었다. 프로세스 공용 캐시로 옮기고 로딩 워커가 미리 만든다.
- **문이 닫혀도 벽 색이 바뀜**: 그림자 없는 점광이 차량 안까지 닿았다. 시연 씬의 조명 반경을 잘라, 닫힌 화면끼리의 평균 차이를 `4.22 → 1.97/255`로 줄였다.
- **PrivateUsage만으로는 누수를 판정할 수 없음**: 커밋이 늘어 누수처럼 보였으나 살아 있는 힙은 평평했다. 그래서 `HeapSummary` 값을 도구 출력에 추가했다.

## 6. 시험

- 신규 12건: `yr_world_stream_tests` 8건, `test_runtime_world_stream.cpp` 4건(교체·앵커 이월·이벤트 순서, 실패·취소·끼어든 로드, A↔B 12회 자원 수, 저널 기록·재생·손상).
- 디버그 전체 1,019건 통과. 첫 실행의 실패 33건은 워크트리에 `sdk/ts/node_modules`(esbuild)가 없어서였고, `npm ci` 뒤 모두 통과했다. 기존에 알려진 지형 G-Buffer 2.0 ms 항목도 이번에는 통과했다.

## 7. 캡처

원본(1080p)은 `C:\Users\yph20\AppData\Local\YunReal\phase_g1_shots\g1c_*.png`에 있다.

| 전환 전(덱 A) | 도착, 문 닫힘(덱 B) | 전환 후(덱 B) |
| --- | --- | --- |
| ![](shots/1_deck_a_open.jpg) | ![](shots/2_deck_b_arrival_shut.jpg) | ![](shots/3_deck_b_open.jpg) |

## 8. 재현

```
python docs/experiments/phase_g1c/tools/make_elevator_decks.py
python -P docs/experiments/phase_g1c/tools/measure_transitions.py --out <폴더> --mode leak,hitch --trips 12
```
