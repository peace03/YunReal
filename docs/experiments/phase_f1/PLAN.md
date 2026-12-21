# Phase F1(항목 219) 세부 계획 — 절차적 SFX v2(물리 기반 모달·레이어링·비선형 체인)

- 기준: `origin/main` `75af849`(E5 `d2032b4` + 항목 217 후속). 앞선 기록: [`../phase_e5/PLAN.md`](../phase_e5/PLAN.md)·[`LOG.md`](../phase_e5/LOG.md)·[`IMPOSSIBLE.md`](../phase_e5/IMPOSSIBLE.md).
- 제약: 순수 C++23 DSP. ML 모델·외부 샘플·녹음 에셋 없음. 파라미터는 공개 물리 수식(오일러-베르누이 보, 판, 링·원통 셸 모드, 손실 계수 감쇠, 헤르츠 접촉 시간, 스트로할 수, 라이트힐 제트 소음 법칙, 상자 방 이미지 소스)과 자체 합성 결과 분석(Analysis-by-Synthesis)에서만 얻는다. 새 외부 의존성 없음.

## 1. 설계

| 묶음 | 구현 | 위치 |
| :--- | :--- | :--- |
| ① 모달 합성 | 재질 6종(금속·유리·돌·목재·콘크리트·탄피) × 모드 32~128개 감쇠 공진기 뱅크. 모드 주파수 = 형상 계열(보·판·링/원통 셸) × 크기 스케일, 감쇠율 = 손실 계수 σ = π f η + 공기 복사 항, 이득 = 접촉 위치 모드 형상 × 지터. Exciter = 헤르츠 접촉 반파 사인(접촉 시간 ∝ v^-1/5) 스펙트럼으로 모드 이득을 거르고 접촉 잡음을 더함. 렌더는 모드마다 시간 축 8샘플 벡터 페이저 회전 + -70 dB 컷오프(죽은 모드 제거) | `engine/audio_gen/src/sfx2_modal.cpp` |
| ① 물리 연결 | `ImpactAudio.clip = "modal:<재질>"`이면 런타임이 `ContactImpact`(충격량·법선 속도)·질량·콜라이더 크기를 **연속 값** 그대로 넘김(v1 `proc:impact`는 1/12·1/8 양자화). 오디오 엔진에 외부 음성 팩토리 확장점(등록 안 하면 동작 그대로) | `engine/audio`(확장점), `engine/runtime/src/runtime_interact.cpp`(`YR_HAS_AUDIO_GEN`일 때만) |
| ② 3계층 레이어링 | Transient(0~15 ms 고역 잡음 버스트 + 피치 드롭 클릭) / Body(15~300 ms 모달·서브 펀치·포먼트 대역통과) / Tail(300 ms~ 포아송 그래뉼러: 파편·자갈·불꽃·빗방울) | `sfx2_layers.cpp` |
| ③ 비선형·다이내믹스·공간 | tanh 소프트 클립(드라이브·바이어스), 서브하모닉(옥타브 아래 플립플롭), 3밴드 멀티밴드 컴프레서(LR 크로스오버, 밴드별 엔벨로프 추종), 상자 방 1·2차 이미지 소스 초기 반사 IR(희소 탭, 탭별 흡수 저역 통과) | `sfx2_fx.cpp` |
| ④ 마찰·도파관·유동 | 스틱-슬립(스트리벡 마찰 곡선 μ(v) = μd + (μs-μd)e^-v/vs, 질량-스프링 반암시적 적분) → 모드 뱅크 + 공진관(디지털 도파관 왕복 지연·손실 필터). 금속 긁힘 = 표면 거칠기 잡음(속도 비례 대역) → 도파관 + 판 모드. 고압 증기·강풍 = 스트로할 f = St·U/D 다중 대역통과 + 유속 변조(난류 랜덤 워크), 레벨 ∝ U^8(제트) | `sfx2_friction.cpp`·`sfx2_flow.cpp` |
| ⑤ JSON 프리셋 | 재질·레시피 프리셋(모드 비율·감쇠·이득·엔벨로프·레이어 파라미터)을 파일당 수 KB JSON으로 분리. 빌드 때 바이너리에 내장, 실행 때 경로·문자열로 덮어쓰기 가능. 프리셋 도출 도구는 고해상도 물리 모델 합성 → STFT 피크·감쇠 기울기 추정 → 모드 표(Analysis-by-Synthesis, 왕복 오차를 시험) | `engine/audio_gen/presets/*.json`, `sfx2_preset.cpp`, `sfx2_analysis.cpp` |
| 레시피 v2 | 기존 15종(laser·coin·jump·powerup·explosion·hit·click·beep·alarm·whoosh·chime·footstep·wind·rain·impact) 전부 v2 레시피 + 새 키워드(문 삐걱임·유리 깨짐·탄피 낙하·유압 문·총성·금속 긁힘·증기). 음조 계열은 대역 제한(PolyBLEP) 발진기·모달 금속으로 바꿈 | `sfx2_recipes.cpp` |
| 선택 플래그 | `GenerateOptions::sfx_version`(기본 1 = v1 그대로, 비트 동일). MCP `audio.generate_sfx`의 `version: 2`, 새 MCP `audio.modal_impact`. v2는 결과 캐시 키도 분리 | `generate.cpp`, `mcp_audio_gen_tools.cpp` |

## 2. 성공 기준

| 지표 | 목표 |
| :--- | :--- |
| E5 WAV 품질 게이트 | v2 전 레시피 × 시드 표본 100% 통과(클리핑·무음·과레벨 0), 첫 시도 기준도 기록 |
| 오프라인 클립 생성 | v2 `generate_sfx`(게이트 포함) p50 ≤ 50 ms(릴리스) |
| 모달 실시간 1회 합성 | 충돌 1회 전체(Exciter + 모드 뱅크, 48 kHz) ≤ 0.2 ms(릴리스, 재질별 p50, 기본 모드 수). 128모드도 같이 기록 |
| 가드레일 | perf_gate PASS(경로 D 1080p p50 ≤ 15.0 ms, 실측 13.2~13.7 ms 대), 검증 오류 0, 디버그 전체 시험 통과(지형 G-Buffer 2.0 ms 기존 실패 제외), `/W4 /WX` 경고 0, 기능 기본 꺼짐·끄면 비트 동일 |

## 3. 측정 계획

- 시험: `yr_audio_gen_tests`에 v2 사례 추가(전 레시피 게이트, 결정성, 모달 모드 수·감쇠 물리 검증, AbS 왕복, 프리셋 JSON 왕복, 1회 합성 시간 상한은 릴리스에서만 기록).
- 속도: `tools/f1_measure.py` → 플레이어 `--mcp`의 `audio.generate_sfx`(v1·v2, 캐시 끔) 시간과 `audio.modal_impact` 벤치(재질 6종 × 모드 32/64/128 × 반복) p50·p99.
- 전/후 비교: 같은 레시피·시드의 `v1_*.wav`·`v2_*.wav`를 `C:\Users\yph20\AppData\Local\YunReal\phase_f1_shots\`에 두고, 스펙트로그램 비교 PNG(numpy + Pillow, 새 의존성 없음)를 `shots/`에 커밋한다. 객관 지표(스펙트럼 풍부도: 유효 대역·스펙트럼 엔트로피·피크 수, 감쇠 곡선: 슈뢰더 EDT·T20, 변이 다양성: 시드 간 스펙트럼 거리, 반복 클립 상관: 시드 간 최대 정규화 상호상관)를 LOG 표로 남긴다.
- 가드레일: 기준 `75af849` 릴리스 대 새 릴리스(오디오 생성 끔 = 기본) 비트 동일 캡처, perf_gate `pathd_ms1 --only pathd_d12_player,pathd_d12_review_cam --runs 3`(경로 D 에셋은 git 제외 폴더에 만들고 측정 뒤 삭제), 디버그 전체 시험.
- 산출물: `docs/experiments/phase_f1/{LOG,IMPOSSIBLE}.md`, `results/`(JSON), `shots/`(스펙트로그램 PNG). WAV는 저장소 밖에만 둔다.
