# Phase F3-B — 오프라인 BGM 선택 팩 `pack:bgm` (ACE-Step 1.5) (항목 230)

- 장비: AMD Ryzen 7 5800H 노트북, RTX 3070 Laptop 8GB (Vulkan). 2026-12-22.
- 산출물(WAV, 저장소 미포함): `%LOCALAPPDATA%\YunReal\phase_f3_shots\bgm\`

## 1. 라이선스 (다운로드 전 원문 확인)

| 대상 | 확인한 원문 | 결과 |
|---|---|---|
| ACE-Step 1.5 코드 | `ACE-Music/ACE-Step-1.5`의 `LICENSE`(Copyright (c) 2026 ACEStep) | MIT (전달받은 내용과 같음) |
| 가중치 | `ACE-Music/Ace-Step1.5` 모델카드 `license: mit` | MIT |
| GGUF 변환본 | `Serveurperso/ACE-Step-1.5-GGUF` 카드와 `LICENSE` | MIT |
| 런타임 | `ACE-Music/acestep.cpp`·ggml `LICENSE` | MIT (vendor: yyjson MIT, minimp3 CC0-1.0) |
| 참고 SDK | `NVIDIA/game-agent-sdk` | Apache-2.0 (설계 참고만) |

`ace-step/…` 주소는 현재 `ACE-Music/…`으로 이전되어 있다. 지시의 "ACE Game Agent SDK"는 `NVIDIA/game-agent-sdk`로 해석했다.

## 2. 구성

- 팩: DiT turbo Q8_0(2.55 GB) + Qwen3-Embedding Q8_0(0.78 GB) + VAE BF16(0.34 GB) = 3671.1 MB, 리비전 고정 + SHA-256.
- 공식 Python 파이프라인 대신 `acestep.cpp`를 쓴다(torch 의존성 없음). LM 플래너 가중치는 받지 않는다. 생성 경로에 LLM이 없다(텍스트 인코더는 임베딩 모델).
- `scripts/bgm_gen.py --build`가 고정 커밋을 `models\ace-step-1.5\runtime`에 받아 Vulkan으로 빌드(처음 약 3분 30초).
- 루프: 마디 수에 맞춘 길이를 ±반 박 범위에서 조정(음량 포락선 상관) → 루프 끝 너머 2초를 앞머리에 등전력 크로스페이드 → DC 제거, -16 LUFS 목표의 선형 게인(피크 -1.5 dBFS 상한).
- 게이트: E5 WAV 게이트에는 루프 이음매 검사가 없어 `WavGateOptions::loop`(기본 꺼짐)를 추가. 이음매 샘플 점프가 파일 내부 99.9백분위를 넘거나, 50 ms 레벨 단차가 max(내부 99백분위, 6 dB)를 넘으면 `loop_seam`. MCP `audio.verify_wav`의 `loop` 인자.

## 3. 실측

GPU에 다른 추론·렌더 프로세스가 없을 때(기준 463 MiB). VRAM은 `nvidia-smi` 전체 사용량을 0.1초 간격으로 폴링한 값(WDDM은 프로세스별 값을 주지 않음). 생성 시간은 모델 적재를 포함한 `ace-synth` 프로세스 벽시계 시간이고, 파이썬 후처리는 포함하지 않는다.

| 곡 | 루프 길이 | 생성 시간 | VRAM 피크 | LUFS | 피크 dBFS | 이음매 점프 비 / 레벨 단차 | 게이트 |
|---|---|---|---|---|---|---|---|
| forest_calm (90 BPM) | 29.33 s | 8.41 s | 2380 MiB | -19.68 | -1.5 | 0.022 / 6.25 dB | pass |
| battle_drive (140 BPM) | 30.85 s | 8.59 s | 2380 MiB | -16.00 | -3.5 | 0.054 / 3.18 dB | pass |
| town_cozy (100 BPM) | 28.80 s | 9.06 s | 2380 MiB | -18.42 | -1.5 | 0.053 / 2.16 dB | pass |
| cave_tension (70 BPM) | 61.98 s | 11.34 s | 2380 MiB | -24.12 | -1.5 | 0.003 / 0.00 dB | pass |

VRAM 순증 약 1917 MiB. 4곡 모두 무음·클리핑·오버·클릭·루프 이음매 통과.

## 4. 막혔던 점

1. VAE 디코드 기본 타일(1024)이 8.5 GB를 요청해 8 GB에서 OOM → `--vae-chunk 256`.
2. 런타임의 16비트 출력은 상위 0.001%를 하드 클리핑한다. 첫 게이트에서 2곡이 `clipped`(평탄 꼭대기 3~4곳) → float(`wav32`)로 받아 게인을 후처리에서만 적용 → 4곡 모두 `flat_runs` 0.

## 5. 검증

- 팩: 다운로드 112.6 s, `--verify` 통과, `--clean-cache bgm`이 가중치·런타임 4236.8 MB 삭제, 삭제 후 `not_installed` 안내, `setup --self-test`·`check_packs.py` 통과([`results/setup_clean.log`](results/setup_clean.log)).
- 디버그 테스트(`YR_ENABLE_AUDIO_GEN=ON`, 1015개): 실패는 기존 terrain G-Buffer 2.0 ms(#944) 1건. 모델이 캐시에 없어 Kokoro 2건은 skip. 첫 실행의 다른 실패는 `sdk/ts` npm 미설치와 고지 목록 누락이 원인이었고, 해결 후 해당 테스트를 다시 돌려 통과. 실행이 2시간 제한으로 끊겨 두 번에 나눠 돌렸다.
- 픽셀 동일성: 바꾼 C++는 `YR_ENABLE_AUDIO_GEN`(기본 OFF)일 때만 컴파일되는 파일뿐이라 기본 빌드의 렌더 바이너리 소스는 기준선과 같다(골든 이미지 비교는 따로 하지 않음).
- 검증 오류·perf_gate: 아래 6절.

## 6. perf_gate

릴리스(기본 옵션) `yunreal_player`, `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회). 다른 GPU 작업이 끝난 뒤 측정했다.

| 장면 | p50 | p99 | 새 파이프라인 | 검증 오류 | 판정 |
|---|---|---|---|---|---|
| pathd_d12_player | 11.12 ms | 14.60 ms | 0 | 0 | PASS |
| pathd_d12_review_cam | 11.24 ms | 14.64 ms | 0 | 0 | PASS |

원문은 [`results/perf_gate.txt`](results/perf_gate.txt). 경로 D 생성 에셋은 새로 만들지 않고 다른 워크트리의 git 무시 폴더를 읽어 복사해 쓴 뒤 삭제했다. 다른 `pathd_ms1` 장면과 `pathd_weather`는 재지 않았다.
