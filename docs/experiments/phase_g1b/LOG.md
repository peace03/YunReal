# Phase G1-b(항목 235) 기록 — 게임 흐름 스택(`engine/flow`) & 프론트엔드 UI(`engine/ui`, `IUIBackend`)

- 한계·조건부 제약: [`IMPOSSIBLE.md`](IMPOSSIBLE.md)
- 검증 스크립트·원본 결과: [`verify_g1b.py`](verify_g1b.py), [`results/verify_g1b.json`](results/verify_g1b.json), [`results/perf_gate.txt`](results/perf_gate.txt), [`results/perf_gate_summary.json`](results/perf_gate_summary.json)
- 화면별 캡처 보관 경로(오너 승인 전 삭제 금지): `C:\Users\yph20\AppData\Local\YunReal\phase_g1_shots\g1b_*.png` (9장, 1280×720)
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 2026(`/W4 /WX`, C++23), Vulkan SDK 1.4.363.1(`VK_LAYER_KHRONOS_validation` 활성).

## 결론 요약

| 영역 | 판정 | 핵심 정량 수치 |
| :--- | :---: | :--- |
| `engine/ui` (`yr_ui`, Layer 2, `IUIBackend`) | 채택 | RmlUi 6.3(MIT, `RMLUI_FONT_ENGINE=none`, FreeType 미사용), `yr::asset::build_msdf_atlas` + `stb_truetype`(MIT) 커스텀 MSDF 폰트 엔진, 순수 `yr::rhi` MSDF 셰이더(`shaders/ui/rmlui_msdf.slang`). `var()`/폴백/사이클 감지(`var_cycle_warnings >= 1`), CSS 트랜지션, 데이터 바인딩, 공간 내비게이션, 비주얼 디버거, Vulkan 헤드리스 렌더링 검증 오류 `0` (`yr_ui_tests`: 6/6 케이스, 65 assertions 통과) |
| `engine/flow` (`yr_flow`, Layer 3) | 채택 | 7개 화면 Push/Pop 스택(`Title → Save/Load → Loading → Gameplay → Pause → Settings → Ending`). G1-a `InputActionSystem` 우선순위 컨텍스트 스택(`kUi > kMovement`, `block_lower=true`)과 `AudioSnapshotController`를 `OnFocusLost`/`OnPop`에서 2단계 트랜잭션으로 원자 복원(장애 주입 롤백 2회 포함 검증, `yr_flow_tests`: 2/2 케이스, 90 assertions 통과) |
| 키보드·패드 단독 완주 & 오버플로우 QA | 통과 | 7개 화면 × 4개 언어(`ko`/`en`/`ja`/`de`) 총 **332개 요소** 자동 감사 결과 텍스트/박스 오버플로우 **0건**, 키보드·게임패드(D-Pad/A/B/Start)만으로 타이틀→델타 세이브(339 B)→로드→로딩→플레이→일시정지→설정→엔딩→타이틀 완주, 트랜잭션 커밋 17회 / 롤백 0회, MSDF 캐시 글리프 375개 |
| 가드레일(0픽셀·Vulkan·`perf_gate`·디버그 시험) | 통과 | 기본 꺼짐 0픽셀(SHA-256 `8c1105f5...` 비트 동일), Vulkan 검증 오류 `0`, 1080p `perf_gate --runs 3` **5/5 PASS**(p50 `1.98~8.82 ms` ≤ 15.0 ms, hitch `0.00%`, `pipelines_steady 0`), 최신 `origin/main`(G1-a + G1-c) rebase 후 디버그 전체 시험 **1027/1027(100%)** 통과, `third_party_licenses_check` 통과 |

## 1. 아키텍처 및 라이선스 준수

- **단방향 레이어 구조**:
  - `engine/ui` (`yr_ui`, Layer 2): 공개 헤더(`ui_backend.hpp`, `localization.hpp`, `msdf_font_engine.hpp`, `rmlui_backend.hpp`)는 `yr::core`와 `yr::rhi`만 참조하며 RmlUi 헤더를 일절 노출하지 않는다.
  - `engine/flow` (`yr_flow`, Layer 3): `yr::ui`(`IUIBackend`만), `yr::platform`(G1-a `InputActionSystem`), `yr::ecs`(`scene_delta`), `yr::audio`(`AudioEngine`)를 조합해 7개 화면 스택과 트랜잭션을 구성한다.
  - `engine/runtime` (`runtime_flow_ui.cpp`) 및 `apps/yunreal_player` (`--frontend-ui`): 기본 꺼짐(`flow_ui_rt == nullptr`, `opts.frontend_ui == false`)으로 미사용 시 0픽셀·0비용을 보장한다.
- **라이선스 확인(허용 라이선스만 사용)**:
  - `mikke89/RmlUi` 6.3(태그 `6.3`, 커밋 `ba95ffe`): **MIT License**.
  - `RMLUI_FONT_ENGINE=none`, `RMLUI_THIRDPARTY_CONTAINERS=OFF`, `RMLUI_LUA_BINDINGS=OFF`, `RMLUI_SVG_PLUGIN=OFF`, `RMLUI_LOTTIE_PLUGIN=OFF`로 빌드해 **FreeType(FTL/GPLv2) 의존을 완전히 제거**했다.
  - 글꼴은 기존 `yr::asset::build_msdf_atlas`(자체 clean-room 구현)와 `stb_truetype`(MIT/Public Domain)만으로 동적 비례 MSDF 아틀라스를 생성한다(`THIRD_PARTY_LICENSES.md` 고지 반영 및 `scripts/check_third_party_licenses.py` 통과).

## 2. 핵심 기능 검증 결과

### 2.1 RmlUi 6.3 + MSDF + 자동 오버플로우 QA (`tests/unit/ui/test_ui.cpp`)
- `IUIBackend` 계약: `NullUiBackend`와 `RmlUiBackend` 모두 동일 인터페이스로 동작.
- RCSS `var()` / 폴백 / 사이클 감지: `--primary` 실시간 테마 변경, 미정의 변수 `--undefined-token` 폴백 색 해석, `--cyc-a ↔ --cyc-b` 순환 참조 감지 및 경고 카운트(`var_cycle_warnings >= 1`) 확인.
- 트랜지션·데이터 바인딩·디버거: `transition: width 0.2s linear-in-out`의 중간/종료 보간, `DataModel` 문자열/정수/부울/배열 갱신, `Rml::Debugger::Initialise`/`SetVisible` 토글 확인.
- 2D 공간 내비게이션: 화면 좌표 기반 방향 원뿔 점수(`primary + 2.5 * perp`)로 2×2 그리드 상하좌우 포커스 이동 및 `Confirm` 이벤트 발행 확인.
- 오버플로우 QA: 의도적 40dp 협소 박스(`#overflow_box`)를 자동 검출하고, 7개 프론트엔드 화면 × 4개 언어(`ko`/`en`/`ja`/`de`) 332개 요소에서는 **오버플로우 0건**을 확인.
- 순수 `yr::rhi` Vulkan 헤드리스 렌더링: `shaders/ui/rmlui_msdf.slang`(premultiplied alpha, 0.5-texel 인셋 MSDF 샘플링)으로 한글/영문 MSDF 텍스트 렌더링 및 `validation_error_count() == 0` 확인.

### 2.2 게임 흐름 Push/Pop 스택 & 원자 트랜잭션 (`tests/unit/flow/test_flow.cpp`)
- **G1-a 입력 컨텍스트 스택 재사용**: 중복 스택 구현 없이 `yr::platform::InputActionSystem::push_context(ctx, priority, block_lower)`/`pop_context`/`context_stack`을 직접 호출한다. 일시정지(`ui_pause`, `kUi`, `block_lower=true`)가 게임플레이 위에 올라가면 `move_x` 입력이 차단되고, `pop()` 직후 즉시 복구된다.
- **원자 트랜잭션(`AtomicFlowTransaction`)**: `push`/`pop`/`OnFocusLost`/`OnFocusGained`에서 입력 컨텍스트와 `AudioSnapshotController`(마스터 스케일·덕킹·로패스·음소거)를 단일 2단계 트랜잭션으로 갱신·복원한다. 오디오 적용 실패를 주입하면 입력 컨텍스트가 변경 전 스냅샷으로 즉시 롤백(`rollbacks` 증가, 상태 불일치 0)됨을 검증했다.
- **기존 델타 세이브 슬롯 연동**: `yr::ecs::make_scene_delta` / `apply_scene_delta`와 `yr::platform::UserStore`(CRC-32 + 원자 쓰기)를 직접 연결해 `slot_1` 저장(실측 339 B 델타, 변경 엔티티 3건) 및 불러오기 후 엔티티 좌표 복원을 확인했다.

### 2.3 화면별 캡처 (`C:\Users\yph20\AppData\Local\YunReal\phase_g1_shots\`)

| 파일명 | 화면 / 상태 | 검증 내용 |
| :--- | :--- | :--- |
| `g1b_01_title_ko.png` | Title (`ko`) | MSDF 한글·영문 타이틀 카드, 포커스 강조, 오버플로우 0 |
| `g1b_02_saveload_ko.png` | Save/Load (`ko`) | 패드 조작으로 `slot_1` 델타 세이브(`339 B`, `3 chg`) 기록 상태 |
| `g1b_03_loading_ko.png` | Loading (`ko`) | 진행률 `67%` 데이터 바인딩 프로그레스 바 및 안내 문구 |
| `g1b_04_gameplay_ko.png` | Gameplay (`ko`) | 3D Vulkan PBR 씬 위 HUD(`Preset: High \| Audio: 85%`) + 하단 자막 |
| `g1b_05_pause_ko.png` | Pause (`ko`) | 반투명 일시정지 오버레이, `Input: ui_pause \| Audio: pause (25%)` |
| `g1b_06_settings_ko.png` | Settings (`ko`) | 해상도·화면 모드·그래픽 프리셋·마스터/배경음·자막·언어(뒤 카드 비침 없음) |
| `g1b_07_settings_de.png` | Settings (`de`) | 실시간 테마 `--accent: #f59e0b` + 독일어 전환, 움라우트 포함 오버플로우 0 |
| `g1b_08_ending_ko.png` | Ending (`ko`) | 임무 완료 요약 및 트랜잭션 커밋/롤백 통계 |
| `g1b_09_debugger.png` | RmlUi 6.3 Debugger | 상단 `Event Log / Element Info / Outlines / Data Models` (`RmlUi 6.3`) 활성 확인 |

## 3. 성능(`perf_gate`) 및 전체 회귀 시험

### `perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3` (1080p, 릴리스, 3회 중앙값)

| 장면 | 판정 | `p50_ms` (≤15.0) | `p99_ms` (≤25.0) | `p99/p50` (≤1.8) | `hitch_pct` | `heap_allocs_p99` (≤9000) | `pipelines_steady` | `validation_errors` |
| :--- | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `pathd_d12_player` | **PASS** | `8.54` | `12.85` | `1.57` | `0.00%` | `2905` | `0` | `0` |
| `pathd_d12_review_cam` | **PASS** | `8.82` | `12.14` | `1.41` | `0.00%` | `2926` | `0` | `0` |
| `ms1_coast_player` | **PASS** | `4.44` | `5.88` | `1.33` | `0.00%` | `1944` | `0` | `0` |
| `ms1_canyon_player` | **PASS** | `1.98` | `2.71` | `1.37` | `0.00%` | `1758` | `0` | `0` |
| `ms1_meadow_player` | **PASS** | `2.58` | `3.71` | `1.45` | `0.00%` | `1807` | `0` | `0` |

- **디버그 전체 시험(`windows-msvc-debug`, 최신 `origin/main` rebase 후)**: **1027/1027 통과 (100%, 실패 0건)**.
