---
name: yunreal-perf
description: YunReal 성능 측정·회귀 판정 — render.profile_frame(패스별 GPU/CPU ms, p50/p99, 힙 할당, 파이프라인 생성), perf_gate.py 예산 판정, 프리웜, 경로 D 15 ms 가드레일, 공유 GPU 잡음 대처. Use when frame time, hitches, budgets, profiling or fps are the question.
---

# yunreal-perf — 프레임 예산

## 언제

"느리다", "히치", "몇 ms", "예산 초과", 변경 전후 성능 비교, 릴리스 전 회귀 판정.

## 절차

1. **릴리스 빌드로만 잰다**: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release`. 디버그 수치는 쓰지 않는다.
2. 장면 하나: MCP `render.profile_frame {"frames":300}` → `p50_ms`·`p95_ms`·`p99_ms`·`validation_errors`·`vram_used_mb`. 패스 분해는 `{"frames":1}`을 여러 번 불러 `passes[].pass_name`/`gpu_time_ms`의 중앙값을 쓴다(E4 `e4_measure.py`의 `profile()`).
3. 회귀 판정: `. .\scripts\vulkan_env.ps1; python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3`(종료 코드 0 통과, 1 초과, 2 실행 불가). 경로 D 에셋이 필요하다(E3 LOG 5절 절차로 git 제외 폴더에 생성 후 삭제). 판정 로직만: `--self-test`.
4. 첫 사용 히치: 로드 직후 `scene.prewarm {"frames":2}`, 예산 `first_use.pipelines: 0`.
5. 물리: `physics.stats`(step ms, 바디 수).

## 가드레일·함정

- 경로 D D12 1080p p50 ≤ **15.0 ms**(현재 13.2~13.7 ms), 검증 오류 0, 정상 상태 새 파이프라인 0.
- 노트북 GPU: `warmup_frames` 600. 다른 워커의 GPU 작업이 겹치면 p50이 수 ms 튄다 → `tasklist`로 다른 엔진·컴파일러가 없을 때 다시 재고, 판정은 구성 요소별 GPU 타임스탬프로 한다(D1-b·E3·E4 LOG).
- 지형 G-Buffer 2.0 ms 시험은 기존 실패로 제외한다.
- CPU 비용이 큰 기능(Effekseer 인스턴스당 약 0.6 µs, E4 IMPOSSIBLE 1)은 GPU 시간만 보지 말고 CPU ms도 본다.

## 연계

- 예산 초과를 자동으로 고치기: `yunreal-quality-loop`(가장 비싼 패스 → 대응 설정을 낮추는 규칙). LOD·압축: `yunreal-asset-mesh`.
