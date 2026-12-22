# Phase F1.5(항목 226) 결과 — SFX v2.1

- 계획: [`PLAN.md`](PLAN.md). 한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 앞선 기록: [`../phase_f1/LOG.md`](../phase_f1/LOG.md).
- 장비: Ryzen 7 5800H, RTX 3070 Laptop, 릴리스 `-DYR_ENABLE_AUDIO_GEN=ON`. 새 외부 의존성·ML 모델·샘플 없음.
- 선택 옵션(기본 꺼짐): MCP `audio.generate_sfx {"version":2,"v21":true}`, `audio.modal_impact {"v21":true}`, 클립 `modal:metal?v21=1`, C++ `GenerateOptions::sfx_v21`·`ModalImpact::v21`·`render_sfx_v2(..., v21)`.

## 1. F1 IMPOSSIBLE 3건

| 항목 | F1(v2) | v2.1 | 판정 |
| :--- | :--- | :--- | :--- |
| ① 금속 1회 전체 합성 p50 | 0.325 ms | **0.185~0.194 ms**(MCP 3회), 하네스 5회 중앙값 0.199 | 통과(여유 작음, IMPOSSIBLE 1) |
| ② 탄피·종막대 모드 | 14 · 5 | 28 · 10(맥놀이 쌍) + 어택·바운스·디퓨저 | 탄피 개선, 종막대는 시간 변화만(IMPOSSIBLE 2) |
| ③ 반복 상관 hit / explosion / gunshot | 0.406 / 0.337 / 0.489 | **0.162 / 0.120 / 0.148** (v1 0.204 / 0.149 / 0.149) | 통과(음색 변화, IMPOSSIBLE 3) |

## 2. 구현

- ① `sfx2_v21.cpp`·`sfx2_modal_avx2.cpp`: 900 Hz 미만 모드는 1/8, 2.4 kHz 미만은 1/4 레이트 → 8탭 Kaiser 폴리페이즈 보간(×4는 위상별 FIR + 4×8 전치). 저속 페이저는 t<0부터 돌려 시작이 정확하다. ERB 척도 마스킹(-20 dB, 아래 25 dB/ERB·위 10 dB/ERB)으로 영구히 가려지는 모드는 일찍 끝내고 짧게 페이드. 커널은 2차 점화식 4모드 인터리브.
- v2.1 대 v2 파형 SNR: metal 52.1, wood 67.2, glass 70.5, concrete 37.6 dB(충격량 8, 3 m/s).
- ② 모드 16개 미만의 표 재질만: 0.5~6 Hz 분리 쌍, 첫 15 ms 교차 FM·비대칭 tanh, 2~4회 미세 바운스와 광대역 클릭, 3단 올패스, DC·저역 차단 고역 통과.
- ③ Kronecker 저불일치 변주(피치·밀도·필터 중심·크기 ±12~15%), 레이어 시작 0.3~3 ms, 서브 위상·흔들림, 레이어별 올패스 3단, 테일 피킹/노치, 초기 반사 탭 ±0.2~1.5 ms·극성. `sub` 층이 있는 타격형은 노이즈 바디 비중을 키움(IMPOSSIBLE 3).

## 3. 지표(시드 1~5, 정의는 F1 `f1_analyze.py`, [`results/f1b_metrics.json`](results/f1b_metrics.json))

반복 상관(작을수록 다양), v1 → v2 → v2.1:

| 레시피 | 상관 | 레시피 | 상관 |
| :--- | :--- | :--- | :--- |
| hit | 0.204 → 0.406 → 0.162 | footstep | 0.873 → 0.352 → 0.220 |
| explosion | 0.149 → 0.337 → 0.120 | impact | 0.236 → 0.148 → 0.048 |
| gunshot | — → 0.489 → 0.148 | click | 0.489 → 0.534 → 0.334 |
| powerup | 0.208 → 0.286 → 0.233 | jump | 0.538 → 0.498 → 0.334 |

powerup은 v1(0.208)보다 여전히 높다(이번 대상 아님). 풍부도: casing_drop 피크 9.0 → 15.6·엔트로피 0.54 → 0.62, chime 플럭스 0.008 → 0.024, hit 피크 11.8 → 22.4·엔트로피 0.42 → 0.65.

## 4. 속도([`results/`](results))

- 생성(22종 × 시드 5, MCP 엔진 `generate_ms` p50, 3회): v2 35.0~37.1 ms, v2.1 **39.5~41.9 ms**(p99 121~146). 부하가 큰 실행 1회는 49.5 ms. 하네스(WAV 쓰기 포함) 중앙값은 v2 45.8, v2.1 50.2 ms.

## 5. 가드레일

- 끔 = 비트 동일: 변경 전 HEAD에서 뜬 float PCM 해시(v2 22종 × 시드 3, 모달 7재질, v1 15종) 111/111 동일. 시험 `dump PCM hashes`.
- E5 WAV 게이트: v2.1 22종 × 시드 5 = 110/110 첫 시도 통과(MCP 110/110). `yr_audio_gen_tests` 17사례 1052단언 통과(릴리스).
- perf_gate `pathd_ms1`(player·review_cam, 3회): **PASS**, p50 13.29 / 13.39 ms, p99 16.62 / 16.12, 새 파이프라인 0, 검증 오류 0([`results/perf_gate.txt`](results/perf_gate.txt)). 렌더 코드는 바꾸지 않았다.
- MCP 세션 검증 오류 0. 스킬 린트 0건, 라이선스 검사 OK.
- 디버그 전체 시험(`-DYR_ENABLE_AUDIO_GEN=ON`, 1006건, 6387 s): 1004 통과, 1 건너뜀(Kokoro 모델 없음), 1 실패 — `194 upsilon: a dropped crate plays proc:impact`. 이 시험은 v1 `proc:` 경로라 이번 변경과 무관하고, 단독 3회 재실행은 모두 통과했다(병렬 워커 부하 중의 플래키). 지형 G-Buffer 시험은 이번에는 통과했다.

## 6. 청취 파일(저장소 밖, 승인 전 삭제 금지)

`C:\Users\yph20\AppData\Local\YunReal\phase_f1b_shots\`

- `v1_<레시피>_s<1~5>.wav`, `v2_<프리셋>_s<1~5>.wav`, `v21_<프리셋>_s<1~5>.wav`, `v2_modal_<재질>.wav`, `v21_modal_<재질>.wav`
- `f1b_repeat_v2_v21.png`, `f1b_sparse_metal_v2_v21.png`(저장소 [`shots/`](shots)와 같음)

## 7. 재현

```powershell
# cmake --preset windows-msvc-release -DYR_ENABLE_AUDIO_GEN=ON 뒤 yr_audio_gen_tests·yunreal_player 빌드
$env:YR_SFX_OUT="<폴더>"; yr_audio_gen_tests "f1b measure"
python -P docs/experiments/phase_f1b/tools/f1b_analyze.py --wav <폴더>
python -P docs/experiments/phase_f1b/tools/f1b_mcp_check.py
```
