# Phase G3-b 기록 — 버스 믹서·SoundCue·하이브리드 효과음·Steam Audio

- 기준 커밋: `origin/main` `536e539`(G3-a 포함)에 리베이스. 한계·미달·생략은 [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC, 출력 장치 512프레임(10.7 ms) 주기.
- 귀로 확인할 WAV와 원본 PNG: `%LOCALAPPDATA%\YunReal\phase_g3_shots\g3b_*`(오너 승인 전 삭제 금지). 대표 그림 4장은 [`shots/`](shots/).
- **모든 기능은 기본 꺼짐**이다. 믹서는 `cue:` 클립이나 `audio.mixer`가 처음 쓰일 때 켜지고, Steam Audio는 별도 빌드 옵션이다.

## 1. 결과 요약

| 항목 | 판정 | 수치 |
| :--- | :--- | :--- |
| 버전 확인 | 요청 버전 존재 | miniaudio **0.11.26**(이전 0.11.25), Steam Audio **4.8.1** |
| 디버그 전체 시험 | 통과 | 리베이스한 트리(`89738c9`)에서 1140개 등록, **실패 0**, 건너뜀 3(Steam 미포함 빌드용 1, Kokoro 모델 미캐시 2). 2543 s |
| 경고 | 통과 | 옵션을 켠 디버그·릴리스와 모두 끈 릴리스에서 엔진 경고 0(남은 경고는 서드파티 `simdutf` 등) |
| 오디오 드롭 | **0** | 실제 장치 12 s, 반복음 24개 + 큐(최대 43보이스): 믹서 0, + Brown-Duda 0, + Steam HRTF·실시간 잔향 10회 모두 0. `[bench175]`는 128음원·HRTF까지 0~1회, 192음원은 과부하(`IMPOSSIBLE.md` 5절) |
| 은신 청각 오탐 | 통과 | **0/81**(BVH), 직선 거리 방식은 81/81 |
| `perf_gate` | **5/5 PASS** | p50/p99: 경로 D player 13.21/14.77 ms, review_cam 13.20/14.23, coast 4.38/5.92, canyon 1.94/3.08, meadow 2.55/4.08. 검증 오류 0, 정상 상태 새 파이프라인 0([`results/perf_gate.txt`](results/perf_gate.txt)) |
| 기능 끔 = 0픽셀 차이 | 코드 근거만 | `engine/render`·`engine/rhi`·셰이더 변경 0줄. 이미지 비교는 하지 않았다 |

## 2. 구현

### 2.1 백엔드와 버스 믹서 (`engine/audio`)
- `IAudioBackend`(`backend.hpp`)로 장치 계층을 분리했다. 기본 구현은 miniaudio이고, 시험은 캡처 백엔드를 끼워 쓴다.
- 버스 Master/BGM/SFX/Voice/Ambient. 덕킹은 대사 -6 dB, 큰 폭발 -8 dB이며(실측 일치) 동시에 걸리면 깊은 쪽만 적용한다.
- 스냅샷 explore/tension/pause는 dB와 로그 Hz로 보간한다. pause는 로패스를 건다.
- BGM은 마디 경계에서 구간을 바꾸는 수평 전환과, RTPC로 스템을 섞는 수직 전환을 지원한다.
- 라우드니스 정규화(LUFS)는 로딩 때 한다. 버스 합에는 소프트 클리퍼(끌 수 있음)와 8배 오버샘플·1.5 ms 선행의 트루 피크 리미터(-1 dBTP)를 차례로 건다.
- 렌더 스레드에는 할당·뮤텍스·파일 I/O·JSON 파싱이 없다. 보이스 풀은 미리 잡고, 명령은 SPSC 링으로 보내며, 큐는 불변 구조체를 원자 포인터로 바꾼다. 재생 중인 보이스는 이전 큐를 끝까지 쓴다.

### 2.2 SoundCue
- Layer/Random/Switch/Blend/Sequence 재귀 트리(형식은 `sound_cue.hpp`와 `docs/architecture/03-ecs-and-scene-schema.md`). 지터는 콜백 안에서 샘플 단위로 적용한다.
- 레이어별 시드·볼륨·피치·필터, RTPC 평활, 그룹 상한·쿨다운, 우선순위·거리·음량 기준 보이스 뺏기, 안 들리는 반복음의 가상화, 뺏기·정지·점프 때 마이크로 페이드를 넣었다.
- 서브 펀치(`role: sub`)가 있으면 코어와 테일에 하이패스를 걸어 저역이 겹치지 않는다.
- `envelope_ms: [어택, 홀드, 감쇠]`는 로딩 때 PCM에 굽는다. 렌더 비용이 없다.

### 2.3 3단 하이브리드 효과음
1. **포먼트 성도 모델**(`formant:`): 유성·무성·숨 음원, F1~F3, 성도 길이, 지터·시머, 서브하모닉. 프리셋 9종, 0.3~2.4 s 클립 하나에 1.2~8.8 ms(릴리스).
2. **코어 텍스처**(`pack:sfx-core`): `OpenMOSS-Team/MOSS-SoundEffect-v2.0`(가중치 Apache-2.0, 게이트 없음)으로 오프라인에서 12종을 만들어 SoundCue의 DSP 엔벨로프와 겹친다. 파일이 없으면 절차 클립으로 대체된다.
3. **RTNeural/RAVE**: 조건을 만족하는 가중치가 없어 넣지 않았다(`IMPOSSIBLE.md` 1절).

MOSS 실행(50스텝, cfg 4): 텍스처당 42~44.5 s, 텍스트 인코딩은 CPU 212 s, 최대 VRAM은 DiT 2958 MiB·VAE 788 MiB. 다른 작업자가 GPU를 20~40% 쓰던 때라 시간은 실제보다 길 수 있다.

### 2.4 Steam Audio (`YR_ENABLE_STEAM_AUDIO`)
- 소스에서 직접 빌드한다. 공식 DLL에 든 Intel IPP는 오픈소스 라이선스가 아니므로 PFFFT로 대신했다. Embree·Radeon Rays·MKL도 뺐다.
- 기존 BVH 차폐·회절 위에 HRTF, 추적 잔향, 구운 잔향(`audio.bake_reverb`)을 얹었다.

## 3. Steam Audio A/B

| 방식(32보이스) | 보이스당 | 코어 점유 | 오른쪽 음원의 R-L | 궤도 음량 |
| :--- | :--- | :--- | :--- | :--- |
| 패닝 | 4.1 µs | 5.9% | 20.6 dB | -24.0 LUFS |
| Brown-Duda(기존) | 10.0 µs | 13.1% | 9.8 dB | -17.4 LUFS |
| Steam 최근접(**채택**) | 8.2 µs | 10.8% | 5.1 dB | -22.0 LUFS |
| Steam 쌍선형 | 20.2 µs | 25.3% | 5.2 dB | -22.1 LUFS |

- 쌍선형 + 실시간 잔향은 실제 장치에서 1143회 중 127회 드롭이 나서 버렸다. 최근접으로 바꾸고 시뮬레이션 스레드를 낮은 우선순위 1개로 줄인 뒤 10회 연속 0이다.
- 잔향 합성곱(128프레임 블록): 차수 0/1/2가 46/175/413 µs(코어 1.7/6.6/15.5%). 추적 한 번 48 ms(1스레드), 구운 데이터 조회 2.7 ms.
- 홀 굽기: 프로브 35개, 1.76 s, 169,568바이트. 총성 300 ms 뒤 꼬리: 무잔향 -105 dB, Freeverb -52, 추적 -42, 구움 -41.

## 4. 도중에 고친 문제

- **공간음 앞부분 손실**: 장치가 480프레임보다 긴 주기를 요구하면(이 PC는 512) 직접음과 잔향 경로가 보이스를 따로 당겨 앞부분이 사라졌다. 이전 버전에도 있던 버그다. 항상 480프레임 단위로 읽게 고치고 회귀 시험을 넣었다.
- **Steam Audio 릴리스 충돌**: 업스트림의 비정렬 분기가 정렬 읽기 명령을 써서 죽었다. 빌드 때 그 한 줄만 고친 사본을 만든다.
- **밋밋한 폭발음**: 모델 텍스처에 타격감이 없어 최대 음량이 약 1 s 뒤에 나왔다. `envelope_ms`를 넣은 뒤 첫 50 ms의 최댓값이 -2.8~-4.2 dBFS, 0.4 s 뒤 -15~-18 dBFS다.

## 5. 써 보는 법

```powershell
cmake --preset windows-msvc-release -DYR_ENABLE_AUDIO_GEN=ON -DYR_ENABLE_STEAM_AUDIO=ON
cmake --build --preset windows-msvc-release
# 장면으로 듣기: samples/audio/sound_cues.yun.scene.json 을 yunreal_player 로 연다
```

- MCP 도구: `audio.cue_render {"clip":"cues/gunshot.cue.json","count":8,"spacing_s":0.2,"output_path":"out/shots.wav"}`, `audio.cue_play`, `audio.mixer`(스냅샷·버스·RTPC·통계), `audio.music`, `audio.generate_vocal`, `audio.bake_reverb`.
- HRTF: `audio.configure_listener {"binaural":true,"steam_audio":true,"steam_reverb":"trace"}`.
- 코어 텍스처: `python -P scripts/sfx_core_gen.py --model-dir <가중치 폴더>`.
- A/B 청취: `g3b_hrtf_ab_0..3`, `g3b_reverb_ab_0..3`(헤드폰), `g3b_hybrid_ab_dsp_texture_cue`, `g3b_ducking_voice_then_explosion`, `g3b_music_explore_tension_pause`.
