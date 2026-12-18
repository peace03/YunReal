# 2026 차세대 사운드 · 공간 오디오 (항목 175)

시작점 `origin/main` c842b2e. 기존 `yr_audio`(miniaudio 0.11.25, 버스 그래프, 물리 광선 차폐, Freeverb 구역, `AmbientLayer`) 위에 세 갈래를 더했습니다. 세 기능 모두 `AudioListener` 옵션으로 **기본 꺼짐**이고, 꺼져 있으면 이전 동기 경로·같은 믹스입니다. 측정은 릴리스 빌드, 헤드리스 null 백엔드(`render_pcm`/`render_into`), 노트북 CPU. 킬·미달 경로: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).

## 결론

| 목표 | 결과 | 판정 |
|---|---|---|
| 1. 비동기 단일 파이프라인 + 지연 핸들 | 게임 스레드는 ECS → 스냅샷만, SPSC 링 → 전용 오디오 스레드가 보이스·경로·잔향 갱신. 들리지 않는 루프는 가상 음원(보이스 없음), `play_clip`은 즉시 지연 핸들 | 충족 |
| 2. 청취자 중심 광선 음향 + HRTF | 정적 박스 콜라이더 BVH, 광선 누적(256 표본) → 방 추정·Eyring RT60(해석값 대비 최대 오차 **1.5%**), 6축 초기 반사, 가장자리 회절(Maekawa) + 투과, Brown-Duda 구조적 HRTF(ITD ±625 µs, 고역 ILD 최대 19 dB) | 충족(박스 콜라이더만, 아래 "남은 문제") |
| 3. 형식 독립 절차적 DSP 그래프 | `proc:` 클립 6종(바람·잎·파도·비·폭포·발소리), WAV 0개, ECS 구동(`WindSettings`, `WaterSurface`, `SurfaceWetness`, `Waterfall`, 이동 속도), MCP 도구 4개 | 충족 |
| 가드레일: 메인 스레드 ≤ 0.1 ms | 64 음원 + 음향 + HRTF, 비동기: update 평균 **0.032~0.037 ms**, p99 0.057~0.073 ms(3회). 같은 조건 동기는 평균 0.82 ms, p99 3.2 ms | 충족(비동기) |
| 가드레일: GPU 프레임 영향 0 | GPU 사용 없음(음향 광선은 CPU BVH, 렌더 코드 변경 없음) | 충족 |
| 가드레일: 64+ 음원 xrun 0 | 64 음원 전 기능 0/601 × 3회, **128 음원 전 기능 0/601 × 3회**(블록 평균 6.0 ms, 최대 8.3 ms / 예산 10 ms). 192 음원 전 기능은 과부하(66~96 xrun) | 충족(128까지) |
| 가드레일: 헤드리스 null 백엔드 테스트 유지·확장 | 기존 `[audio]` 24케이스 그대로 통과 + 새 `[175]` 11케이스 + MCP 도구 테스트 | 충족 |

## 구조

### 1. 비동기 파이프라인 (`audio_gather.cpp`, `audio_async.cpp`, `audio_ecs.cpp`)
- `update(world, dt)` = **gather**(호출 스레드: ECS → `FrameInput`) + **apply**(`FrameInput` → 보이스). 동기 모드는 같은 스레드에서 바로 apply하고, 비동기 모드(`AudioListener.async_pipeline`)는 스냅샷 풀 4개를 SPSC 링 두 개(to_audio, to_game)로 돌려 전용 오디오 스레드(`std::atomic::wait/notify`)가 apply합니다. 두 모드가 같은 apply 코드를 쓰므로 믹스가 같습니다(`[175][async]` 테스트가 샘플 단위로 비교).
- 스냅샷은 "일시"(청취자·음원 위치·구역·레이어 값, 매 프레임 새로)와 "지속"(음원 설정 추가·삭제, 명령, 기하) 두 부분입니다. 링이 차면 다음 스냅샷에 지속 부분을 합쳐(coalesce) 잃지 않습니다.
- gather 비용 절감: flecs `world.each(lambda)`는 호출마다 쿼리를 만들어 느려서 `each<T>` + `try_get`으로 바꿨고, 프리셋 종류는 문자열 비교 대신 등록 시 1바이트 종류로 캐시합니다. 96 음원 성능 테스트에서 0.1 ms를 넘던(0.106 ms) 게임 스레드 비용이 기준 아래로 내려갔습니다.
- **지연 핸들**: 비동기에서 `play_clip/play_tone/play_file`은 오디오 스레드를 기다리지 않고 `index | 0x80000000` 핸들을 돌려주고, 오디오 스레드가 실제 보이스에 매핑합니다(`lazy_map`, 4096 넘으면 죽은 것 정리). `stop`/`set_position`도 명령으로 갑니다.
- **지연 등록(가상 음원)**: 루프 음원이 `max_distance` 밖이면 보이스를 만들지 않고, ×1.1 이력으로 멀어지면 보이스를 풉니다. 다시 들어오면 경과 시간으로 루프 위상을 맞춰(seek) 만듭니다. 들리지 않는 원샷은 버립니다. 실시간 벤치에서 64 음원 중 8개가 가상(56 보이스).
- 물리 차폐 질의(`OcclusionQuery`, Jolt 광선)는 물리 월드가 게임 스레드 소유라 비동기에서도 gather에서 프레임당 8개씩(음원당 0.1 s) 돌리고 결과만 넘깁니다.
- `render_pcm`·`stats()`·`set_options`는 먼저 `flush()`로 오디오 스레드를 따라잡아 테스트가 결정적입니다.

### 2. 광선 음향 (`acoustics.hpp/.cpp`, `audio_acoustics.cpp`, `audio_graph.cpp`)
- **기하**: 정적 박스 `Collider`(트리거·동적 강체 제외)를 월드 행렬로 삼각형 12개씩 BVH에 넣습니다. 30 gather마다 FNV 해시로 바뀐 때만 다시 보냅니다.
- **청취자 광선**: 피보나치 구면 광선 `acoustic_rays`개(기본 16)를 프레임마다 무작위 회전해 쏘고 256 표본 고리에 누적합니다(적은 광선을 시간에 걸쳐 누적). 거리 d, 입사각 θ에서 부피 V = (4π/3)·E[d³], 표면적 S = 4π·E[d²/cos θ], 열린 광선(80 m 이상)은 흡음 1로 세어 둘러싸임 정도와 평균 흡음률 → Eyring RT60 = 0.161 V / (−S ln(1 − ᾱ)).
- **동적 잔향**: `ReverbZone`가 덮지 않은 가중치 몫을 기하 추정으로 채웁니다. 젖음 = 0.5 × 둘러싸임^1.5, 감쇠 = RT60, 고역 감쇠 = 흡음률(12 kHz → 2.5 kHz). 기존 Freeverb 버스를 그대로 씁니다.
- **초기 반사**: 거의 정반사로 돌아오는 광선을 법선 6축 칸에 모아 탭(지연 = 왕복 경로 / 343.3 m/s, 이득 = √(1 − 흡음) × 2/(2 + 2·거리) × 칸 점유율)을 만들고, 버스의 다중 탭 노드(`EarlyReflectionNode`, 시퀀스 잠금으로 오디오 콜백과 공유, 약 3~4 kHz 1극 저역 통과로 벽 흡음 근사)가 청취자 오른쪽 축 기준으로 좌우에 나눠 더합니다.
- **음원 경로** (`find_sound_path`): 직선이 막히면 (a) 투과: 박스당 −30 dB, 저역 통과 1200/n Hz, (b) 회절: 막은 박스의 가장자리 중 1개, 또는 같은 면 2개를 지나는 최단 우회 경로(삼분 탐색, 가시성 검사 최대 24회, 짧은 것부터) 중 큰 쪽을 씁니다. 회절 이득은 Maekawa(250 Hz 기준 Fresnel 수), 저역 통과는 이득이 6 dB 더 깊어지는 주파수입니다. 겉보기 위치를 회절 가장자리 너머로 옮겨 방향도 바뀝니다. 음원당 0.1 s 간격, 프레임당 16개, 80 ms 평활.
- 음향이 켜져 있고 기하가 있으면 단순 물리 광선 차폐(`AudioSource.occlusion`)는 쉬고 이 경로가 대신합니다.

### 3. HRTF 바이노럴 (`audio_nodes.cpp`)
- Brown & Duda(1998) 구조적 모델: 귀별 Woodworth ITD(머리 반지름 0.0875 m, 귀 위치 ±100°), 머리 그림자 1극 1영점 필터(쌍선형 변환), 귓바퀴 에코 5개(표 1의 ρ/A/B/D, 고도 의존). 블록마다 지연을 선형 램프해 움직일 때 지퍼 잡음이 없습니다.
- 보이스는 모노로 공간화(miniaudio: 거리 감쇠·도플러)된 뒤 `HrtfNode`(1 → 2채널)로 갑니다. miniaudio 모노 공간화는 단일 채널 안에서도 방향 감쇠를 걸어 좌우 음량이 최대 13 dB 달랐으므로(측정 중 발견, 수정) 바이노럴 보이스는 `directional_attenuation_factor = 0`입니다. 회귀 테스트가 좌우 거울상 음량 차 < 1 dB를 검사합니다.
- Steam Audio(Apache 2.0)는 바이너리 SDK 의존이 커서 쓰지 않았습니다(IMPOSSIBLE.md).

### 4. 절차적 DSP 그래프 (`procedural.hpp`, `procedural_dsp.cpp`, `procedural_presets.cpp`, `audio_proc_source.cpp`)
- 평탄한 노드 목록(위상 정렬된 배열), 64프레임 블록. 연산: Const/Param/White/Pink/Brown/Sine/SmoothNoise/Dust(포아송 임펄스)/Ping(감쇠 공진)/LP·BP·HP(TPT SVF)/Env/Trig/Mul/Add/Map/Pow/Tanh/Clamp. 입력이 모두 상수·파라미터·느린 노드면 "제어율"로 분류해 블록당 한 번만 계산합니다.
- 형식 독립: 그래프는 출력 형식을 모르고, 재생 시점에 `ma_data_source`(`audio_proc_source.cpp`)가 채널 수를 정합니다(공간 음원 모노, 침대는 엔진 채널, 스테레오 침대는 시드가 다른 두 번째 사슬로 비상관).
- 클립 문법 `proc:<preset>?k=v&gain=&seed=`. 클립에 적은 값은 고정, 나머지는 ECS 구동: 바람·잎 ← `WindSettings`(나무 Pivot 바람과 같은 값), 파도 ← `WaterSurface`(FFT 바다 `wind_speed_mps`, 파고·파장, 흰 물결), 비 ← `SurfaceWetness`(`rain_intensity`, 젖음, 웅덩이), 폭포 ← 같은 엔티티의 `Waterfall`(유속, 경로 낙차 → 충돌 속도 √(v₀² + 2g·h), 폭), 발소리 ← `CharacterState.velocity` 또는 `Transform` 이동량(보폭마다 트리거) + 표면 경도·젖음.
- MCP(`05-ai-bridge-and-mcp.md` 10절): `audio.list_procedural_presets`, `audio.add_procedural_sound`, `audio.configure_listener`, `audio.preview_procedural`(오프라인 렌더 + RMS·스펙트럼 무게중심, 선택적 WAV).

## 측정

### 파이프라인 (`results/audio_bench_175_run{1,2,3}.json`, 그래프 `shots/pipeline_bench.png`)
재현: `yr_physics_audio_tests "[bench175]"`(환경 변수 `YR_AUDIO_BENCH_OUT`). 장면: 음원 n개(절차적 6종 + 톤 2종 반복, 반경 6~60 m, `max_distance` 50 m), 음향 행은 오두막 + 바위 박스 8개. 실시간 행은 게임 스레드 60 Hz(청취자가 반경 12 m 원을 돌며 회전) + 장치 모델 스레드(10 ms 블록, 이중 버퍼, 높은 우선순위 = 실제 장치 콜백과 같음)를 6 s 돌립니다.

메인 스레드 update(음향·HRTF 끔, 300프레임, run 3, ms 평균/p99):

| 음원 | 동기 | 비동기 |
|---|---|---|
| 16 | 0.005 / 0.012 | 0.005 / 0.015 |
| 64 | 0.012 / 0.026 | 0.013 / 0.045 |
| 128 | 0.022 / 0.052 | 0.019 / 0.038 |
| 256 | 0.063 / 0.180 | 0.043 / 0.116 |

실시간 6 s(3회, 메인 update 평균·p99는 3회 범위, xrun은 회차별):

| 구성 | 메인 update 평균 / p99 (ms) | 오디오 스레드 apply 평균 / p99 (ms) | 믹스 블록 평균 / 최대 (ms, 예산 10) | xrun |
|---|---|---|---|---|
| 64 동기, 기본 | 0.042~0.043 / 0.081~0.123 | (메인에서) | 1.8~1.9 / 2.6~3.4 | 0·0·0 |
| 64 비동기, 기본 | 0.032~0.034 / 0.046~0.062 | 0.02 / 0.05 | 1.6 / 2.3~2.4 | 0·0·0 |
| 64 동기, 음향 + HRTF | **0.82~0.84 / 3.1~3.2** | (메인에서) | 3.4~3.5 / 4.8~5.3 | 0·0·0 |
| 64 비동기, 음향 + HRTF | **0.032~0.037 / 0.057~0.073** | 0.67~0.68 / 2.8 | 3.0 / 4.3~4.5 | 0·0·0 |
| 128 비동기, 음향 + HRTF | 0.045~0.067 / 0.083~0.118 | 1.33~1.35 / 2.9~3.5 | 5.9~6.0 / 8.2~8.3 | 0·0·0 |
| 192 비동기, 음향 + HRTF | 0.057~0.062 / 0.084~0.126 | 1.30~1.36 / 2.9~3.1 | 8.8~9.0 / 12.2 | 96·66·69 |

- 음향(경로 탐색 + 광선)은 apply에서 0.7 ms(64 음원)~1.3 ms(128)를 씁니다. 동기 모드에서는 그대로 게임 스레드 비용이 되고(평균 0.82 ms), 비동기에서는 오디오 스레드로 가서 게임 스레드는 0.03 ms대로 남습니다. **음향을 켜려면 비동기를 같이 켜는 것이 전제**입니다.
- 첫 측정은 장치 모델 스레드가 보통 우선순위여서 64·128 음원에서 1~2 xrun(블록 하나가 16 ms, 평균 1.8 ms인 행에서)이 나왔습니다. OS 선점이고, 실제 장치 콜백처럼 높은 우선순위로 두자 3회 모두 0이었습니다. xrun 블록 번호는 JSON `xrun_blocks`에 남깁니다.
- 프리셋별 DSP 비용(모노 10 ms 렌더, `[bench175dsp]`): 바람 0.027, 잎 0.018, 파도 0.038, 비 0.027, 폭포 0.023, 발소리 0.033 ms. 128 보이스 믹스 블록 6 ms의 대부분은 miniaudio 보이스(리샘플·공간화·LPF) + HRTF 노드입니다.

### 음향 데이터 (`results/acoustics_175.json`, 재현 `"[data175]"` + `YR_AUDIO_DATA_DIR`)
- **HRTF** (`shots/hrtf_ild_itd.png`): 3 m 거리 광대역 잡음을 15° 간격으로 돌림. ITD는 교차상관 지연 0 → ±30표본(±625 µs, 90° 근처 최대, 앞뒤에서 0), 4 kHz 이상 ILD는 최대 ±19 dB(105°), 광대역 ILD는 ±3.2 dB(저역은 머리를 돌아가므로 작음). 좌우 거울상.
- **회절** (`shots/diffraction_walk.png`): 음원 (0, 1.5, −8), 벽 z = −4(12 m × 4 m, 지면 슬래브 위), 청취자 z = 0에서 x = −10 → 10. 벽 가운데 뒤에서 이득 −16.8 dB / 저역 통과 1045 Hz(위 가장자리 넘는 경로, 추가 경로 1.5 m), 벽 끝으로 갈수록 옆 가장자리 경로가 짧아져 −7.7 dB / 1757 Hz로 연속적으로 풀립니다.
- **RT60** (`shots/rt60_estimate.png`): 상자 방 4개(52~4800 m³) × 흡음률 3개. 청취자 광선 추정(16광선 × 16프레임) 대 실제 V·S의 Eyring: 최대 오차 1.5%.
- **벽 뒤 걷기** (`shots/walk_acoustics_off_on.jpg`): 8 m 벽 뒤로 폭포 음원을 지나 8 s 걷기, HRTF는 양쪽 다 켬. 벽 가운데 뒤(3.5~4.5 s)에서 음향 켬은 끔 대비 2~8 kHz **−32.7 dB**, 50~500 Hz **−15.7 dB**: 회절은 고역을 훨씬 많이 깎아 "벽 너머로 웅웅거리는" 소리가 됩니다. 벽이 가리지 않는 처음 0.5 s는 두 대역 다 ±1.5 dB 안.

### 절차적 소리 (`shots/procedural_spectrograms.jpg`)
같은 프리셋에 구동값만 바꾼 6 s 렌더(48 kHz, 전체 RMS / 스펙트럼 무게중심):

| 소리 | 낮은 구동 | 높은 구동 |
|---|---|---|
| 바람 (strength 0.4 → 2.6) | −27.1 dBFS / 31 Hz | −5.8 dBFS / 121 Hz, 2~3 kHz 휘파람 |
| 비 (intensity 0.15 → 0.95) | −30.2 dBFS / 3.6 kHz | −21.0 dBFS / 3.1 kHz(웅덩이 첨벙 저역 증가) |
| 파도 (바람 3 → 22 m/s, 파고 0.4 → 4 m) | −20.5 dBFS / 70 Hz, 주기 약 3.6 s 쇄파 | −13.1 dBFS / 286 Hz, 흰 물결 쉿 소리 |
| 폭포 (유속 1 → 3 m/s, 낙차 2 → 40 m) | −16.5 dBFS / 276 Hz | −8.0 dBFS / 539 Hz |
| 발소리 (풀 → 젖은 돌) | −26.7 dBFS / 219 Hz | −29.8 dBFS / 2.4 kHz |

파도 쇄파 주기는 심해파 분산 T = √(2πL/g)(L = 20 m → 3.6 s)를 그대로 씁니다. 모든 값은 `[175][procedural]` 테스트가 방향(바람 세지면 커지고 밝아짐 등)을 검사합니다.

## 테스트

- `tests/unit/physics_audio/test_audio_2026.cpp` `[175]`: 비동기 = 동기 믹스, 지연 핸들·가상 음원, 96 음원 성능(릴리스만 수치 검사), 벽 회절·저역 통과, 닫힌 방 기하 잔향·초기 반사, 바이노럴 ILD/ITD·좌우 대칭.
- `tests/unit/physics_audio/test_audio_procedural.cpp` `[175]`: 클립 문법, 프리셋 파라미터 반응, 형식 독립(모노 44.1 kHz·스테레오·4채널 48 kHz, 스테레오 좌우 비상관), ECS 구동(바람, 발소리 이동), BVH·회절 경로 길이, Eyring.
- `tests/unit/ai_bridge/test_audio_tools.cpp`: MCP 도구 4개(장면 저장 후 컴포넌트 확인, 미리 듣기 분석).
- 숨김 `[bench175]`, `[bench175dsp]`, `[data175]`: 위 수치와 그래프 데이터.
- 전체: `scripts/build.ps1 -Preset windows-msvc-debug -Test` → 801개 중 800개 통과, `/W4 /WX` 경고 0. 첫 실행의 스크립트·런타임 52개 실패는 이 작업 트리에 `sdk/ts/node_modules`(tsc·esbuild)가 없던 환경 문제로, `npm ci` 뒤 `ctest --rerun-failed`에서 모두 통과했습니다. 남은 1개는 기존부터 실패하던 "Terrain G-Buffer pass fits the 1080p budget"(GPU 시간 한도, `lighting_2026/LOG.md`·`prompt_to_scene/LOG_D11.md` 기록)이고 이 항목은 렌더 코드를 바꾸지 않았습니다.
- 그래프: `tools/plot_audio_175.py <data_dir> results shots`(numpy + matplotlib). WAV는 커밋하지 않습니다.

## 포트폴리오 반영

| 컷 | 파일 | 한 줄 |
|---|---|---|
| 벽 뒤 걷기 스펙트로그램 | [`shots/walk_acoustics_off_on.jpg`](shots/walk_acoustics_off_on.jpg) | 가장자리 회절로 벽 뒤 고역 −33 dB, 저역 −16 dB. "벽 너머로 웅웅거리는" 소리를 굽기 없이 |
| 절차적 소리 11종 | [`shots/procedural_spectrograms.jpg`](shots/procedural_spectrograms.jpg) | WAV 0개, 바람·비·파도·폭포·발소리가 장면 컴포넌트 값을 따라 변함 |
| 파이프라인 측정 | [`shots/pipeline_bench.png`](shots/pipeline_bench.png) | 64 음원 + 음향 + HRTF에서 게임 스레드 0.82 → 0.03 ms, 128 음원 xrun 0 |
| HRTF | [`shots/hrtf_ild_itd.png`](shots/hrtf_ild_itd.png) | ITD ±625 µs, 고역 ILD ±19 dB, 좌우 거울상 |
| 회절 | [`shots/diffraction_walk.png`](shots/diffraction_walk.png) | 벽 가장자리로 갈수록 이득·차단 주파수가 연속으로 풀림 |
| 잔향 시간 | [`shots/rt60_estimate.png`](shots/rt60_estimate.png) | 청취자 광선 256개로 Eyring RT60 최대 오차 1.5% |

## 라이선스

새 외부 의존 없음. miniaudio(기존, MIT-0/퍼블릭 도메인). HRTF는 Brown & Duda 1998 논문의 모델(코드 아님)을 직접 구현, 회절은 Maekawa 1968 경험식, 잔향 시간은 Eyring 식. Wwise·MetaSounds는 공개된 원리(가상 보이스, 절차적 그래프)만 참고했습니다.

## 남은 문제

- 음향 기하는 정적 **박스 콜라이더만** 봅니다(메시·지형 높이장·구·캡슐 없음). 박스 흡음률 0.1·투과 −30 dB 고정이고 콜라이더별 음향 재질이 없습니다.
- 음원 쪽 광선(음원별 반사·잔향)은 없고, 잔향·초기 반사는 청취자 하나 기준입니다(음원이 다른 방에 있어도 청취자 방 잔향).
- 192 음원 전 기능은 오디오 스레드 한 개로 10 ms 블록을 못 맞춥니다(IMPOSSIBLE.md).
- 런타임 실기(WASAPI) 청취 평가는 하지 않았습니다. 수치는 헤드리스 렌더 기준입니다.
