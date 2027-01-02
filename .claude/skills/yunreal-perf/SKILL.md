---
name: yunreal-perf
stage: [qa]
triggers: [성능, perf, 프레임 시간, frame time, p50, p99, 히치, hitch, 예산, budget, profile, 프로파일, 느려, slow, fps, perf_gate, prewarm, 파이프라인 생성]
summary: 프레임 시간·히치·힙 할당·파이프라인 생성 프로파일링과 회귀 예산 판정
references: []
description: YunReal 성능 측정·회귀 판정 — render.profile_frame(패스별 GPU/CPU ms, p50/p99, 힙 할당, 파이프라인 생성), perf_gate.py 예산 판정, 프리웜, 경로 D 15 ms 가드레일. Use when frame time, hitches, budgets, profiling or fps are the question.
---

# yunreal-perf — 프레임 예산

## 언제

- "느리다", "히치", "몇 ms", "예산 초과", 변경 전후 성능 비교, 릴리스 전 회귀 판정.

## 절차

1. **릴리스 빌드로만 잰다**: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release`. 디버그 수치는 쓰지 않는다.
2. **단일 장면 프로파일**: `render.profile_frame {"frames":300}` → `p50_ms`·`p95_ms`·`p99_ms`·`validation_errors`·`vram_used_mb`. 패스 분해는 `{"frames":1}` 여러 회 호출의 `passes[].pass_name`/`gpu_time_ms` 중앙값 사용.
3. **회귀 판정**: `. .\scripts\vulkan_env.ps1; python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3`(종료 코드 0 통과, 1 초과, 2 실행 불가). 판정 로직만 점검할 때는 `--self-test`.
4. **첫 사용 히치**: 로드 직후 `scene.prewarm {"frames":2}`, 예산 `first_use.pipelines: 0`.
5. **물리 비용**: `physics.stats`(step ms, 바디 수).

## 가드레일·금지 게이트

- 경로 D D12 1080p p50 ≤ **15.0 ms**(현재 13.2~13.7 ms), 검증 오류 0, 정상 상태 새 파이프라인 0.
- 노트북 GPU는 `warmup_frames` 600 적용. 타 워커 GPU 경합 시 `tasklist` 확인 후 단독 재측정하고 구성 요소별 GPU 타임스탬프로 판정.
- CPU 비용이 큰 기능(Effekseer 인스턴스당 약 0.6 µs 등)은 GPU 시간과 함께 CPU ms를 반드시 본다.
- 지형 G-Buffer 2.0 ms 시험은 기존 실패로 제외한다.

## 연계

- 웹 기준 드로우·삼각형·텍스처 경고는 YunReal 예산이 아니다. 구분표는 `yunreal-asset-mesh`의 `references/lod-budgets.md`.
- 예산 초과 자동 보정: `yunreal-quality-loop`. LOD·압축: `yunreal-asset-mesh`. 시선 초점 60fps 배분: `yunreal-render-look`, `yunreal-scene`.
