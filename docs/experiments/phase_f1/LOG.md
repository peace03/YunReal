# Phase F1(항목 219) 결과 — 절차적 SFX v2(물리 기반 모달·3층 레이어·비선형 체인)

- 기준: `origin/main` `75af849`(E5 + 항목 217). 계획: [`PLAN.md`](PLAN.md). 미달·불가: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 장비: AMD Ryzen 7 5800H(8코어 16스레드) 노트북, RTX 3070 Laptop. 모든 측정은 릴리스 `-DYR_ENABLE_AUDIO_GEN=ON` 빌드의 `yunreal_player --mcp`에서 엔진 MCP 도구로만 했다. 시간 측정(생성·모달 벤치·perf_gate)은 다른 엔진·컴파일러·시험 프로세스가 없을 때 쟀다.
- 순수 C++23 DSP다. ML 모델·외부 샘플·녹음·새 외부 의존성은 없다. 모든 파라미터는 공개 물리 수식(오일러-베르누이 보, 단순 지지 판, 링 휨 모드, 손실 계수 감쇠, 헤르츠 접촉 시간, 스트리벡 마찰, 스트로할 수, 제트 소음 속도 법칙, 상자 방 이미지 소스)과 자체 합성음의 분석(Analysis-by-Synthesis)에서만 얻었다.

## 1. 결론

| 지표 | 목표 | 결과 |
| :--- | :--- | :--- |
| E5 WAV 게이트 | v2 100% 통과 | v2 프리셋 22종 × 시드 5 = **110/110 통과, 110개 모두 첫 시도 통과**(클리핑·무음·과레벨·클릭 0). v1 75/75도 그대로 |
| 오프라인 클립 생성 | p50 ≤ 50 ms | v2 `generate_sfx`(게이트·WAV 쓰기 포함) 클라이언트 p50 **47.3 ms**, 엔진 `generate_ms` p50 37.5 ms(v1 같은 조건 클라이언트 23.4 ms) |
| 모달 실시간 1회 | ≤ 0.2 ms | 스트리밍 이벤트(보이스 생성 + 첫 512프레임) p50 **0.009~0.022 ms**(7재질 기본 모드), 512프레임 블록 p99 ≤ 0.0043 ms. 클립 전체 1회 합성은 6재질 통과, **금속만 0.33 ms로 미달**(IMPOSSIBLE 1) |
| 모달 32~128 공진기 | 재질별 | 엔진은 8~128을 받는다. AbS 표는 metal 62, glass 32, stone 34, wood 99, concrete 102, casing 14, bell_bar 5(대역 안 물리 모드 수, IMPOSSIBLE 2) |
| 기존 15종 v2 + 새 효과음 | 전부 | v1 15종 모두 v2 프리셋 + 새 7종(문 삐걱임·유리 깨짐·탄피 낙하·유압 문·총성·금속 긁힘·증기) |
| 객관 지표 전/후 | 표 | 3절. 15종 평균: 유효 대역 2849 → 4383 Hz, 피크 수 11.9 → 13.9, 엔트로피 0.472 → 0.492, T20 0.93 → 1.34 s, 반복 상관 0.274 → 0.247(중앙값 0.203 → 0.165). 시드 간 거리는 평균 4.53 → 4.14 dB로 줄었고 중앙값은 3.29 → 3.56 dB로 늘었다. 레시피별로 좋아진 수: 대역 11/15, 피크 11/15, 시드 간 거리 10/15, 반복 상관 9/15, 엔트로피 9/15 |
| 기능 끔 = 비트 동일 | 0픽셀·0바이트 | 렌더 7장면 14시점 × (기준 대 새, 새 대 새 재실행, 기준 대 OFF 빌드) = **42쌍 모두 0픽셀**, v1 효과음 45개 + `proc:impact` 2개 PCM **47/47 바이트 동일** |
| perf_gate · 검증 오류 · 디버그 시험 · 경고 | 가드레일 | 6절. perf_gate PASS(player p50 13.60, review_cam 13.53 ms), 검증 오류 0, 디버그 전체 982건 중 981 통과·1 건너뜀(TTS 모델 없음), `/W4 /WX` 경고 0 |

## 2. 구현 요약

| 묶음 | 내용 | 파일 |
| :--- | :--- | :--- |
| ① 모달 합성 | 재질 7종(metal 판, glass 링, stone·concrete 슬래브 판, wood 판, casing 링+보, bell_bar 자유-자유 보). 모드 주파수 = 형상 공식 × 크기 스케일(f ∝ 1/L 또는 1/L²), 감쇠 = 바닥 + π f η + 공기 항 (f/10 kHz)², 이득 = 접촉 위치 모드 형상 × 기울기. 헤르츠 접촉 시간 τ = τ₀·(m/m₀)^0.4·v^-0.2로 모드 이득을 1/(1+(fτ)²) 저역 통과, 세기 = log(충격량/0.5)/log(120). 커널은 모드마다 8샘플 복소 페이저 회전(시간 축 벡터화), AVX2+FMA 전용 번역 단위(CPUID 확인, 아니면 스칼라), 4모드 교차 배치로 FMA 지연을 숨기고 −70 dB 아래 모드는 끝냄 | `engine/audio_gen/src/sfx2_modal.cpp`, `sfx2_modal_avx2.cpp` |
| ① 물리 연결 | `ImpactAudio.clip = "modal:<재질>"`이면 Jolt 접촉의 충격량·법선 속도·무거운 쪽 질량·콜라이더 크기(구 2r, 캡슐 h+2r, 상자 2·최대 반폭)를 **연속값**으로 넘기고 볼륨 = 0.35 + 0.65·세기. 오디오 엔진에 스킴별 합성 보이스 확장점(`AudioEngine::set_clip_synthesizer`, `SynthVoice`)을 더해 믹싱 스레드에서 256프레임씩 스트리밍(`ModalVoice`, 한 번에 만든 클립과 샘플 단위로 같음 — 시험). 등록하지 않으면 기존 경로 그대로 | `engine/audio`, `engine/runtime/src/runtime_interact.cpp`·`engine_runtime.cpp`(`YR_RUNTIME_HAS_AUDIO_GEN`일 때만) |
| ② 3층 레이어 | Transient(0~15 ms 고역 잡음 버스트 + 피치 드롭 클릭) / Body(모달 타격·서브 펀치·포먼트 대역통과 잡음·PolyBLEP 톤) / Tail(포아송 그래뉼러: 모달 파편·잡음 자갈·불꽃·물방울). 레이어마다 자기 피크 = `level`로 정규화해 섞음 | `sfx2_layers.cpp`, `sfx2_dsp.hpp` |
| ③ 비선형·공간 | 서브하모닉(옥타브 아래 플립플롭 + 저역 통과), tanh 소프트 클립(드라이브·바이어스), 3밴드 압축(크로스오버 2개, 3 ms/90 ms), 상자 방 1·2차 이미지 소스 초기 반사(탭별 흡수 저역 통과), 끝 60 ms 코사인 페이드 | `sfx2_fx.cpp`, `sfx2_render.cpp` |
| ④ 마찰·도파관·유동 | 스틱-슬립(스트리벡 μ(v) = μd + (μs−μd)e^(−v/vs), 질량-스프링 2배 부분 스텝) → 모드 공진기 뱅크 + 디지털 도파관 공진관(녹슨 문 삐걱임). 금속 긁힘 = 거칠기 잡음(속도/파장 대역) + 버(burr) 계단 → 도파관 + 판 모드. 증기·강풍 = 스트로할 f = St·U/D 다중 대역통과, 레벨 ∝ U^(law/2), 난류 랜덤 워크 변조 | `sfx2_friction.cpp`(PLAN의 `sfx2_flow.cpp`는 같은 파일에 넣음) |
| ⑤ JSON 프리셋 | 재질 7개(`presets/materials`, 각 0.8~5.8 KB) + 효과음 22개(`presets/sfx`, 레이어·FX 파라미터). 구성 단계에 실행 파일로 내장(CMake `file(CONFIGURE)`, 원시 문자열), 실행 때 `load_sfx_v2_preset_json`·`_dir`로 덮어쓰기. glaze 엄격 파싱(모르는 키 거부). 레시피는 C++ 코드가 아니라 이 JSON이다(PLAN의 `sfx2_recipes.cpp` 대신) | `engine/audio_gen/presets/`, `sfx2_preset.cpp`, `engine/audio_gen/CMakeLists.txt` |
| ⑤ AbS | 조밀 기준음(형상 공식 256모드, 축퇴 쌍 분리) 렌더 → Blackman-Harris 8192 창(4배 0 덧붙임) FFT 피크 + 포물선 보간 → STFT(2048/512) 창 DFT로 모드별 dB 궤적 직선 맞춤(감쇠) → 시작점 진폭 → 기준 타격의 접촉 필터를 되돌린 이득 표. 분석 바닥 아래 높은 모드는 같은 공식으로 채움(IMPOSSIBLE 2) | `sfx2_analysis.cpp` |
| 선택 플래그 | `generate_sfx_v2`·MCP `audio.generate_sfx {"version":2}`(기본 1 = v1 그대로), v2 결과 캐시 키 분리(`f1v2|…`, 프리셋·재질 JSON 포함). 프롬프트 수식어 short/long/big/small/low/high, 재질 단어, indoor/hall/tunnel(초기 반사) | `generate.cpp`, `engine/ai_bridge/src/mcp_audio_gen_tools.cpp` |
| MCP | `audio.modal_impact`(재질·충격량·속도·질량·크기 → WAV·게이트·벤치), `audio.modal_fit`(AbS → 프리셋 JSON, 기준·맞춤 WAV), `audio.gen_status`에 `sfx_v2_presets`·`modal_materials` | `mcp_audio_gen_v2_tools.cpp` |
| 시험 | `[sfx_v2]` 8사례 514단언: 프리셋 범위, 22종 × 시드 3 게이트(첫 시도), 결정성·시드 변이·수식어, 모달 물리 경향(크기↑ → 주파수↓, 세기·접촉 시간), 종막대 비율 2.7565/5.4039, 클립 문법, 스트리밍 = 원샷(블록 333), AbS 감쇠 ±25%·JSON 왕복·잘못된 JSON 거부 | `tests/unit/audio_gen/test_sfx_v2.cpp` |

## 3. 전/후 비교(같은 레시피, 시드 1~5)

`tools/f1_analyze.py`(numpy + Pillow): 엔트로피 = 평균 파워 스펙트럼의 정규화 엔트로피(1 = 평탄), 유효 대역 = 에너지 5~95% 구간 폭, 피크 수 = 최강 대비 30 dB 안 1/6옥타브 이상 떨어진 국소 최대, T20 = 슈뢰더 역적분 −5~−25 dB × 3, 시드 간 거리 = 1/3옥타브 대역 dB의 시드 쌍 RMS 평균(클수록 변이 큼), 반복 상관 = 시드 쌍 파형의 최대 정규화 상호상관 평균(작을수록 "같은 소리 반복"이 덜함). 결과 [`results/f1_metrics.json`](results/f1_metrics.json).

| 레시피 | 엔트로피 v1 → v2 | 유효 대역 Hz | 피크 수 | T20 s | 시드 간 거리 dB | 반복 상관 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| laser | 0.70 → 0.65 | 5203 → 4434 | 22.2 → 15.6 | 0.24 → 0.24 | 2.5 → 3.7 | 0.51 → 0.41 |
| coin | 0.38 → 0.40 | 3483 → 6277 | 7.8 → 8.6 | 0.35 → 1.03 | 5.7 → 5.0 | 0.17 → 0.15 |
| jump | 0.44 → 0.56 | 1612 → 2198 | 9.2 → 12.2 | 0.21 → 0.24 | 4.7 → 2.1 | 0.54 → 0.50 |
| powerup | 0.52 → 0.55 | 722 → 2100 | 5.6 → 11.2 | 0.55 → 0.54 | 3.3 → 3.5 | 0.21 → 0.29 |
| explosion | 0.59 → 0.50 | 4252 → 3291 | 22.4 → 21.2 | 1.33 → 3.40 | 0.9 → 2.0 | 0.15 → 0.34 |
| hit | 0.68 → 0.42 | 9380 → 820 | 30.0 → 11.8 | 0.20 → 0.31 | 2.6 → 3.6 | 0.20 → 0.41 |
| click | 0.44 → 0.30 | 403 → 1809 | 1.0 → 3.4 | 0.04 → 0.06 | 6.4 → 5.7 | 0.49 → 0.53 |
| beep | 0.21 → 0.15 | 84 → 47 | 1.0 → 2.0 | 0.14 → 0.14 | 5.6 → 6.3 | 0.20 → 0.16 |
| alarm | 0.48 → 0.60 | 2297 → 3727 | 8.8 → 13.0 | 1.17 → 1.13 | 6.6 → 5.6 | 0.14 → 0.15 |
| whoosh | 0.68 → 0.76 | 4439 → 18511 | 28.4 → 29.8 | 0.49 → 0.29 | 1.0 → 1.9 | 0.12 → 0.13 |
| chime | 0.26 → 0.26 | 698 → 2836 | 2.0 → 6.0 | 1.18 → 4.22 | 8.2 → 12.6 | 0.11 → 0.03 |
| footstep | 0.37 → 0.42 | 3347 → 4730 | 12.0 → 17.6 | 1.55 → 0.22 | 1.6 → 1.7 | 0.87 → 0.35 |
| wind | 0.26 → 0.54 | 159 → 3633 | 0.4 → 14.4 | 3.13 → 2.08 | 0.6 → 1.8 | 0.14 → 0.09 |
| rain | 0.80 → 0.83 | 4673 → 7172 | 24.8 → 23.2 | 2.94 → 3.03 | 0.5 → 0.8 | 0.02 → 0.02 |
| impact | 0.27 → 0.44 | 1978 → 4162 | 3.6 → 18.2 | 0.45 → 3.13 | 17.8 → 6.0 | 0.24 → 0.15 |
| **15종 평균** | 0.472 → 0.492 | 2849 → 4383 | 11.9 → 13.9 | 0.93 → 1.34 | 4.53 → 4.14 | 0.274 → 0.247 |
| 15종 중앙값 | 0.437 → 0.503 | 2297 → 3633 | 8.8 → 13.0 | 0.49 → 0.54 | 3.29 → 3.56 | 0.203 → 0.165 |

새 7종(v1 대응 없음): casing_drop 대역 7852 Hz·반복 상관 0.07, door_creak 764 Hz·0.14, glass_break 13416 Hz·피크 23.8·0.05, gunshot 1467 Hz·0.49, hydraulic_door 7875 Hz·0.17, metal_scrape 2906 Hz·피크 16·0.14, steam 15052 Hz·0.08. 22종 전체 평균 반복 상관 0.220.

- 해석: 바람(대역 159 → 3633 Hz, 피크 0.4 → 14.4: 스트로할 다중 대역), 충돌(피크 3.6 → 18.2, T20 0.45 → 3.13 s: 모달 울림 + 파편 꼬리), 발소리(반복 상관 0.87 → 0.35: 재질 모달 + 자갈 그레인), 차임(대역·피크 ×3~4, T20 1.2 → 4.2 s: 종막대 모드)이 크게 바뀌었다.
- 나빠진 것(그대로 기록): hit·explosion·gunshot은 서브 펀치(감쇠하는 사인 스윕)가 에너지를 지배해서 대역이 좁아지고 시드 간 파형이 비슷하다. 첫 측정에서 hit 반복 상관 0.20 → 0.51, explosion 0.15 → 0.41이어서 시드 지터를 0.08 → 0.14(폭발·jump 0.12)로 키우고 스윕 시간도 지터에 넣고 서브 레벨을 낮췄다(hit 0.8 → 0.5, 폭발 1.0 → 0.7, 총성 0.8 → 0.6). 표가 그 뒤 값이다(hit 0.51 → 0.41, explosion 0.41 → 0.34, gunshot 0.53 → 0.49). 서브 사인은 지연을 바꿔도 모양이 같아서 상호상관 지표로는 구조적으로 높게 나온다. jump의 시드 간 거리(4.7 → 2.1)는 v2가 음정 스윕을 고정 비율로 두기 때문이다. laser·click·beep·hit은 엔트로피가 내려갔는데, v2가 대역 제한(PolyBLEP) 발진기로 바꿔 v1의 에일리어싱 잡음이 빠진 몫이 섞여 있다.
- 스펙트로그램(로그 주파수 40 Hz~20 kHz, 80 dB, 시드 1, 같은 행은 같은 시간축):
  - [`shots/f1_spectrogram_v1_v2_a.png`](shots/f1_spectrogram_v1_v2_a.png)(laser~beep 8종), [`shots/f1_spectrogram_v1_v2_b.png`](shots/f1_spectrogram_v1_v2_b.png)(alarm~impact 7종)
  - [`shots/f1_spectrogram_v2_new.png`](shots/f1_spectrogram_v2_new.png)(새 7종, 시드 1·2 — v1에는 해당 키워드가 없음)
  - [`shots/f1_spectrogram_modal.png`](shots/f1_spectrogram_modal.png)(재질 7종, 가벼운 물체 3 N·s vs 무거운 물체 30 kg)
  - [`shots/f1_spectrogram_abs_fit.png`](shots/f1_spectrogram_abs_fit.png)(AbS 기준음 256모드 vs 맞춤 표)

## 4. 속도

- 오프라인 생성([`results/f1_measure.json`](results/f1_measure.json), 캐시 끔, 클라이언트 왕복 = MCP 호출 시간, 엔진 = `generate_ms`): v1 15종 × 5 = 75개 클라이언트 p50 23.4 / p99 94.5 ms. v2 22종 × 5 = 110개 클라이언트 p50 **47.3** / p99 136.3 / 최대 137.4 ms, 엔진 p50 37.5 / 최대 123.5 ms. 긴 클립(비 3.07 s 엔진 118.8 ms, 유압 문 3.08 s 102.5 ms, 바람 2.99 s 100.0 ms)이 위쪽을 차지한다. 시간은 클립 길이에 거의 비례하고(약 35 ms/s), 같은 3 s 바람의 v1도 91.5 ms라 게이트(LUFS·트루 피크 4배 오버샘플)·WAV 쓰기 몫이 크다. v2 110개의 통합 라우드니스 −31.0 ~ −16.0 LUFS, 트루 피크 −9.6 ~ −2.2 dBTP, 클릭·오버 0.
- 모달 1회(`audio.modal_impact` `bench_runs` 300, 충격량 8 N·s, 3 m/s, 기본 크기). 1회 전체 = 클립 전체를 한 번에, 이벤트 = 보이스 생성 + 첫 512프레임(게임 경로), 블록 = 이후 512프레임:

  | 재질 | 모드 | 길이 s | 1회 전체 p50 / p99 ms | 이벤트 p50 / p99 ms | 블록 p99 ms |
  | :--- | ---: | ---: | :--- | :--- | ---: |
  | metal | 62 | 2.2 | **0.325** / 0.535 | 0.022 / 0.066 | 0.0042 |
  | metal(모드 32 요청) | 32 | 2.2 | 0.282 / 0.527 | 0.020 / 0.035 | 0.0024 |
  | glass | 32 | 1.6 | 0.149 / 0.288 | 0.022 / 0.036 | 0.0023 |
  | stone | 34 | 0.30 | 0.033 / 0.058 | 0.014 / 0.025 | 0.0018 |
  | wood | 40 | 0.44 | 0.044 / 0.070 | 0.016 / 0.030 | 0.0023 |
  | concrete | 32 | 0.24 | 0.042 / 0.113 | 0.014 / 0.035 | 0.0022 |
  | casing | 14 | 0.69 | 0.059 / 0.099 | 0.015 / 0.034 | 0.0014 |
  | bell_bar | 5 | 2.6 | 0.121 / 0.179 | 0.009 / 0.016 | 0.0006 |
  | wood(모드 128 요청) | 98 | 0.44 | 0.059 / 0.163 | 0.030 / 0.085 | 0.0033 |
  | concrete(모드 128 요청) | 101 | 0.25 | 0.051 / 0.112 | 0.038 / 0.073 | 0.0036 |

  커널 개선 경과(metal 64모드 1회 전체 p50): 스칼라 시간 벡터 1.66 ms → AVX2 0.59 ms → 블록 범위 + 상태 되쓰기(스트리밍용) 1.05 ms(`__m256&` 참조 전달로 레지스터 유지가 깨짐) → 값 전달 구조체 + 4모드 교차 0.69 ms → AbS 표 정리(가짜 모드 제거, 62모드) 0.33 ms.
- AbS 맞춤([`results/modal_fit.json`](results/modal_fit.json)): 기준음 렌더 0.18~0.92 ms, 분석·맞춤 6.6~58.6 ms, 재실행해도 재질 JSON이 바이트 단위로 같다(결정적).

## 5. AbS 왕복 오차

같은 재질의 기준음(형상 공식 256모드)과 맞춤 표 렌더를 비교한다([`results/f1_metrics.json`](results/f1_metrics.json) `abs_roundtrip`). 대역 오차 = 1/3옥타브 대역(100 Hz~16 kHz) dB 차 RMS(−60 dB 아래는 −60), 상위 30 dB = 기준음 최강 대역 대비 30 dB 안 대역만.

| 재질 | 첫 분석기(Hann) 대역 오차 dB | 최종 대역 오차 dB | 최종 상위 30 dB 오차 | 파형 상관 | T20 기준 → 맞춤 s |
| :--- | ---: | ---: | ---: | ---: | :--- |
| metal | 12.97 | **0.12** | 0.06 | 0.9996 | 3.242 → 3.242 |
| bell_bar | 11.67 | **0.016** | 0.014 | 1.000 | 4.070 → 4.070 |
| wood | 2.65 | 1.71 | 0.26 | 0.989 | 0.364 → 0.363 |
| stone | 6.01 | 4.08 | 0.67 | 0.948 | 0.244 → 0.244 |
| glass | 2.51 | 1.65 | 2.29 | 0.460 | 1.236 → 1.328 |
| concrete | 5.27 | 5.89 | 1.97 | 0.785 | 0.206 → 0.212 |
| casing | 0.27 | 1.10 | 2.05 | 0.671 | 0.516 → 0.531 |

- 첫 분석기는 Hann 창 옆엽(−31 dB)을 모드로 집어 큰 모드 옆에 가짜 모드를 만들었다(종막대 표 48개 중 대부분이 1.00±0.03 비율, 커밋 `c7606ae` 표, [`results/abs_roundtrip_hann_c7606ae.json`](results/abs_roundtrip_hann_c7606ae.json)). 스펙트로그램에서 맞춤음이 맥놀이로 거칠게 보인 것으로 찾았다. Blackman-Harris로 바꾼 뒤 금속·종막대는 사실상 같은 소리가 됐다.
- glass·casing은 축퇴 모드 쌍(맥놀이 쌍, 간격 0.4%)이 8192 창 분해능(약 23 Hz) 안에 들어 한 모드로 합쳐지므로 맥놀이 위상이 달라지고(파형 상관 0.46·0.67) 감쇠가 조금 길게 맞춰진다(glass T20 +7%). concrete의 전 대역 오차는 분석 바닥 아래 고역을 공식으로 채운 부분(상위 30 dB 밖)에서 온다.

## 6. 가드레일

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), [`tools/f1_bit_identity.py`](tools/f1_bit_identity.py)): 기준 `75af849` 릴리스(오디오 생성 켬) 대 새 릴리스(오디오 생성 켬: 런타임에 `yr_audio_gen` 링크, `modal` 합성기 등록, 장면은 쓰지 않음)와 새 코드의 **오디오 생성 끈(기본) 릴리스**.
  - 렌더(1080p `lit` 48프레임, 캡처마다 새 세션): 경로 D D12(player·review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c·D1-d 각 2시점 = 14시점 × 3쌍(기준 대 새, 새 대 새 재실행, 기준 대 OFF) = **42쌍 모두 0픽셀**(E5에서 흔들리던 경로 D player도 이번에는 0).
  - 오디오: v1 `audio.generate_sfx`(15종 × 시드 3, 캐시 끔)와 `audio.preview_procedural proc:impact` 2개의 PCM = **47/47 바이트 동일**. 두 세션 검증 오류 0.
  - 옵션을 끄면 `engine/audio_gen`·MCP 도구·런타임 `modal` 합성기가 빌드되지 않는다(`if(TARGET yr::audio_gen)`, `#ifdef YR_RUNTIME_HAS_AUDIO_GEN`). 오디오 엔진의 확장점은 합성기가 하나도 등록되지 않으면 원자 플래그 하나만 읽고 기존 경로로 간다.
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회, 검증 레이어 켬): 새 player p50 **13.60** / p99 16.22, review_cam **13.53** / 16.38 ms, 정상 상태 새 파이프라인 0, 검증 오류 0, **PASS**([`results/perf_gate_new.txt`](results/perf_gate_new.txt)). 같은 시각 기준 `75af849` player 13.68 / 17.39, review_cam 13.41 / 15.69 ms, PASS([`results/perf_gate_base.txt`](results/perf_gate_base.txt)). 경로 D 에셋은 `fetch_assets.ps1`(3목록) + `scene_b/tools/gen_assets.py` + `prepare_path_d.ps1` + D7~D12 장면 체인으로 git 제외 폴더에 다시 만들어 쟀고 지웠다. 체인이 다시 저장한 장면 파일 8개는 되돌렸다.
- 검증 오류: 모든 측정 세션(생성·벤치·비트 동일) **0**.
- 경고 없는 빌드(`/W4 /WX`): 릴리스(켬·끔)·디버그(켬) 프로젝트 코드 경고 0.
- 시험: 릴리스 `yr_audio_gen_tests` 16사례(TTS 1사례는 모델이 없어 건너뜀) 691단언 통과. 디버그 전체(`scripts/build.ps1 -Preset windows-msvc-debug -Test`, 오디오 생성 켬, 6085 s): 982건 중 949 통과, 1 건너뜀(Kokoro TTS — 모델 캐시 없음), 32 실패. 실패 32건은 모두 스크립트(QuickJS/TS) 시험의 `REQUIRE(!sdk_dir.empty())`로, 새 작업 트리에 `sdk/ts/node_modules`가 없어서였다(E5와 같은 환경 조건). `sdk/ts`에서 `npm ci` 뒤 `ctest --rerun-failed`로 **32/32 통과**. 지형 G-Buffer 2.0 ms 시험도 이번에는 통과했다. 디버그 실행 뒤 바꾼 것은 효과음 프리셋 3개의 레벨·지터뿐이고, 릴리스 `yr_audio_gen_tests`(22종 × 시드 3 게이트 포함)를 다시 돌려 통과했다.
- 라이선스: 새 의존성 없음. `python -P scripts/check_third_party_licenses.py` OK(CPM 29 + 추가 4, 고지 39). 스킬 린트 `10 skills, 79 tools referenced / 83 registered, 0 findings`.

## 7. 오너 청취용 파일(저장소 밖, 승인 전 삭제 금지)

`C:\Users\yph20\AppData\Local\YunReal\phase_f1_shots\`

- `v1_<레시피>_s<시드>.wav` 75개, `v2_<프리셋>_s<시드>.wav` 110개(같은 레시피·시드끼리 비교, 16비트 48 kHz 모노, 완성 출력: 피크 정규화·LUFS 게이트 통과본)
- `modal_<재질>_<soft|hard|heavy|light>.wav` 28개(soft 1 N·s 0.8 m/s, hard 40 N·s 6 m/s, heavy 30 kg 25 N·s, light 0.05 kg 3 N·s)
- 스펙트로그램 PNG 5장(저장소 `shots/`와 같은 파일)

## 8. 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release   # 먼저 cmake --preset windows-msvc-release -DYR_ENABLE_AUDIO_GEN=ON
python -P docs/experiments/phase_f1/tools/f1_measure.py fit        # 재질 표 다시 맞춤(presets/materials에 씀 → 다시 빌드)
python -P docs/experiments/phase_f1/tools/f1_measure.py measure --copy-to "$env:LOCALAPPDATA\YunReal\phase_f1_shots"
python -P docs/experiments/phase_f1/tools/f1_analyze.py            # results/f1_metrics.json, shots/*.png
# 경로 D 에셋 준비 뒤(6절)
python -P docs/experiments/phase_f1/tools/f1_bit_identity.py --base <75af849 yunreal_player.exe> --off <오디오 생성 끈 yunreal_player.exe>
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --only pathd_d12_player,pathd_d12_review_cam --runs 3
```

## 9. 남은 문제

1. 금속 클립 전체 1회 합성 0.33 ms(IMPOSSIBLE 1). 게임 경로는 스트리밍이라 문제없지만, 오프라인으로 금속 클립을 대량으로 미리 굽는 도구는 이 비용을 낸다.
2. 서브 펀치가 지배하는 hit·explosion·gunshot은 시드 간 반복 상관이 v1보다 높다(3절). 서브 위상·스윕 곡선 자체를 시드로 바꾸는 변이가 다음 후보다.
3. glass·casing의 맥놀이 쌍은 분석 창 분해능 안이라 AbS가 한 모드로 합친다(5절). 더 긴 창(32768)이나 쌍 모델 맞춤이 필요하다.
4. 모드 런을 −70 dB에서 끊는 순간의 계단(진폭 최대 3.2e-4)은 80 dB 스펙트로그램에서 희미한 세로줄로 보인다. 청취·게이트에는 걸리지 않았다.
5. 청취 평가는 오너 몫이다. 이 LOG의 지표는 객관 지표일 뿐 "더 좋게 들린다"를 보장하지 않는다.
