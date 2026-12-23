# Phase G3-c — 선택 한국어 TTS 팩 `pack:tts-ko` (2026-12-23~24)

RTX 3070 Laptop 8 GB, Windows 11. 다른 G3 작업자 2명이 같은 PC에서 동시에 빌드·시험·GPU를 쓰고 있었습니다.
원시 수치는 [`results/`](results), 재현 도구는 [`tools/`](tools), 사용법은 [`packs/tts_ko/README.md`](../../../packs/tts_ko/README.md).

## 1. 결론

- 기본 모델은 **Fun-CosyVoice3-0.5B-2512**입니다. 한 모델로 음성 복제와 감정 지시를 모두 하고, 중립 대사 CER 중앙값 0입니다.
  단, **감정 지시문은 영어·중국어만** 받습니다(한국어는 소리 내어 읽음 — 도구가 거부).
- Qwen3-TTS 3종은 `--with-optional` 비교용으로 둡니다.
- 정렬은 MFA·WhisperX 대신 torchaudio CTC `forced_align` + `kresnik/wav2vec2-large-xlsr-korean`(Apache-2.0)입니다.

## 2. 요청한 이름·버전과 실제 차이

| 요청 | 실제 확인 |
| :--- | :--- |
| Qwen3-TTS 0.6B VoiceDesign | **없음.** VoiceDesign은 1.7B뿐(`Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign`). 1.7B로 측정 |
| Qwen3-TTS 0.6B CustomVoice의 지시 제어(모델 카드) | **공식 코드가 버림**(`qwen3_tts_model.py`, `tts_model_size "0b6"` → `instruct = None`). 같은 시드에서 지시 유무 WAV가 바이트까지 동일([`custom_instruct_ignored.json`](results/custom_instruct_ignored.json)) |
| Qwen3-TTS 0.6B 3초 복제 | `…-0.6B-Base`로 확인. 참조 3.36 s·3.44 s |
| CosyVoice 3.0 | `FunAudioLLM/Fun-CosyVoice3-0.5B-2512`(`29e01c4`), 코드 `06becc8`. 업스트림 요구 목록의 torch 2.3.1은 쓰지 않고 2.8.0+cu126 |
| WhisperX / MFA | 쓰지 않음. MFA 한국어는 mecab-ko·Kaldi conda 환경, WhisperX는 pyannote 등 의존이 커서 CTC 정렬로 대체 |
| `qwen-tts` 0.1.1의 의존성 | `transformers==4.57.3`·`accelerate==1.12.0`은 그대로, `librosa`·`soundfile`·`sox`·`gradio`는 설치하지 않음 |

라이선스·리비전은 Hub API로 확인했고 4개 가중치 저장소 모두 게이트가 아니었습니다. 약관 동의가 필요한 항목은 없습니다.

## 3. 의존성 감사

- 업스트림 목록 그대로면 `librosa → soxr`(LGPL-2.1), `soundfile → libsndfile`(LGPL), `x-transformers → einx → frozendict`(**LGPL-3.0**)가 들어옵니다.
  셋 다 설치하지 않고 [`compat.py`](../../../packs/tts_ko/tools/compat.py)의 자체 구현으로 대신했습니다. 원본과 수치를 비교했습니다:
  RoPE 주파수·회전 오차 0, mel 필터 뱅크 오차 ≤ 4e-9(4개 설정).
- espeak-ng·phonemizer·Unidecode는 설치 목록에 없습니다. 두 venv 모두 잠금 파일 + `--no-deps`입니다.
- 남는 비허용 요소: PyTorch cu126 휠의 NVIDIA CUDA 런타임, `certifi`·`tqdm`의 MPL-2.0(`THIRD_PARTY_LICENSES.md`).

## 4. A/B 측정

### 4.1 받아쓰기 왕복(Whisper large-v3-turbo, 평가 전용)

| 모델 / 조건 | 문장 | 평균 CER | 지시 누출 |
| :--- | ---: | ---: | ---: |
| cosyvoice3 중립(복제) | 16 | 0.000 | 0 |
| cosyvoice3 감정, 영어 / 중국어 지시 | 20 / 20 | 0.003 / 0.003 | **0** |
| cosyvoice3 감정, 영어 / 중국어 지시(추가 문장) | 20 / 20 | 0.041 / 0.063 | **0** |
| cosyvoice3 감정, **한국어** 지시(수정 전 측정) | 20 | 0.848 | **17** |
| qwen3-base 중립(복제) | 16 | 0.000 | 0 |
| qwen3-custom 중립 / 감정(ko·en·zh 60) | 8 / 60 | 0.000 / 0.009 | 0 / 0(지시가 무시됨) |
| qwen3-design 중립 | 8 | 0.000 | 0 |
| qwen3-design 감정(ko / en / zh) | 20 / 20 / 20 | 0.103 / 0.006 / 0.009 | 1 / 0 / 0 |

- 누출 판정: 받아쓰기에 지시어·외국 문자가 있거나 길이가 대본의 1.3배를 넘으면 누출. 원문은 [`asr_eval.json`](results/asr_eval.json),
  클리핑 수정 전(한국어 지시 누출 포함)은 [`asr_eval_before_fix.json`](results/asr_eval_before_fix.json).
- 도구는 이제 CosyVoice3의 한글 지시문을 거부하므로 한국어 누출 수치는 다시 나오지 않습니다.
- qwen3-design 1건(`sad-ko_l1`)은 지시문이 아니라 대사 뒤 **뜻 없는 말**이 이어진 것입니다.
- `llm.rl.pt`는 수정 전 중립 CER 0.018(기본 0.014)로 이점이 없어 팩에서 뺐습니다.
- 그림: [`shots/g3c_instruction_leakage.jpg`](shots/g3c_instruction_leakage.jpg)

### 4.2 감정 지시가 말투를 바꾸는가([`prosody.json`](results/prosody.json))

CosyVoice3, 중립 F0 192 Hz·3.04 s·−16.3 dB 기준: angry 249/258 Hz(en/zh), sad 229/261 Hz·4.51/3.55 s, whisper(en) 181 Hz·−17.2 dB.
무언가 달라진다는 것은 확인했지만 **그 감정처럼 들리는지는 사람이 들어야** 합니다.
그림: [`shots/g3c_emotion_spectrograms.jpg`](shots/g3c_emotion_spectrograms.jpg)

### 4.3 VRAM·RTF

같은 6문장([`bench.json`](results/bench.json), 측정 시작 시 GPU 210 MiB, CPU 중앙 부하 52~74%). RTF는 첫 문장을 뺀 값입니다.

| 모델 | torch 최대 예약 VRAM | 장치 전체 증가분 | RTF(워밍 후) | 로드 |
| :--- | ---: | ---: | ---: | ---: |
| cosyvoice3 | 3,664 MiB | 3,791 MiB | **1.66** | 24.8 s |
| qwen3-base 0.6B | 3,424 MiB | 3,591 MiB | 5.12 | 13.9 s |
| qwen3-custom 0.6B | 3,326 MiB | 3,491 MiB | 4.95 | 13.8 s |
| qwen3-design 1.7B | 5,042 MiB | 5,207 MiB | 5.06 | 12.8 s |

- 모두 8 GB에 들어가지만 **RTF가 1보다 커서 실시간 합성은 안 됩니다.** 대사를 미리 구워 쓰는 용도입니다.
- Qwen의 VRAM은 코덱 디코더를 float32로 바꾼 뒤 값입니다(아래 4.4).
- CPU가 다른 작업으로 바쁘면 더 느립니다(부하 66~88%에서 cosyvoice3 2.09, qwen3 6.2~8.2).

### 4.4 E5 WAV 게이트

`audio.verify_wav`(릴리스 player, `-DYR_ENABLE_AUDIO_GEN=ON`)로 **252개 전부 통과**([`wav_gate.json`](results/wav_gate.json)).

처음에는 288개 중 94개가 `clipped`였고 원인이 두 가지였습니다.

1. CosyVoice `hift` 디코더가 출력을 ±0.99에서 잘라 실제 클리핑 → `audio_limit`을 8.0으로 풀고 후처리에서 −3 dBFS로 정규화.
2. Qwen 코덱 디코더가 bf16이라 파형이 계단 모양 → 디코더만 float32.

참조 음성 2개와 비교 WAV를 전부 다시 만들었습니다. 수정 전 WAV는 `phase_g3_shots\g3c_before_fix\`에 남겼습니다.

## 5. 강제 정렬·립싱크

- 방법: 음절 CTC(20 ms 프레임). 150 ms 이상 무음에는 음절을 놓지 않고, 단어 안에 쉼이 생기면 잘못 놓인 음절로 보고 당깁니다.
- 손 라벨이 없어, 두 WAV를 1.0 s 무음으로 이은 28쌍에서 경계 오차를 쟀습니다([`align_check.json`](results/align_check.json)):
  문장 **시작** 중앙값 9 ms · p90 23 ms · 최대 58 ms, 문장 **끝** 중앙값 0 ms · p90 10 ms · 최대 30 ms.
- 개발 중 끝 오차 p90이 1.2 s였습니다(확신 0인 마지막 음절이 무음·다음 문장에 배치). 위 두 규칙으로 고쳤습니다.
- 그 뒤에도 CTC가 마지막 음절 "요"를 확신 0.999로 음성이 끝난 뒤에 내보낸 사례가 있었습니다(간격 100 ms).
  소리가 없는 구간에 놓인 음절도 앞 음절 끝으로 당기게 했습니다.
- 립싱크: 음절 → 자모(연음·받침 중화) → 엔진 비짐 표(`viseme_tables.cpp`)와 같은 자세·지배 함수. 결과는 `.yfacial.json`.

엔진 확인([`engine.json`](results/engine.json)): `facial.play`가 정렬 클립(2.945 s)을 캐릭터 1개에 적용했고 Vulkan 검증 오류 0.
정지 자세 캡처 [`shots/g3c_engine_lipsync.jpg`](shots/g3c_engine_lipsync.jpg), 파형·음절 [`shots/g3c_align_lipsync.jpg`](shots/g3c_align_lipsync.jpg).

## 6. `yunreal setup --packs tts-ko`

- 빈 상태에서 받기: 52개 파일 18.3 GB, SHA-256 일치(당시에는 뒤에 뺀 `llm.rl.pt` 포함). `setup_env.py --with-optional`이 venv 2개를 39 s에 만듭니다(uv 캐시 있음).
- 최종 매니페스트: `setup --packs tts-ko --with-optional`과 `--verify` 모두 51개 16.2 GB, 누락 0·불일치 0. 환경 포함 디스크 24 GB.
- 설치 뒤 `tts_ko.py --text ... --align`이 3.36 s 음성과 `.align.json`·`.srt`·`.yfacial.json`을 만듭니다(RTF 1.69, 모델 로드 포함 32 s).
- `yunreal.py`에는 `x_post_setup`(저장소 안 스크립트만 실행)과 `--weights-only`를 더했고 자체 시험에 넣었습니다.

## 6.1 회귀 확인

| 항목 | 결과 |
| :--- | :--- |
| debug 전체 시험(G3-b를 포함한 `1c722a0` 위 리베이스) | 1111개 중 실패 0, 건너뜀 3(Steam Audio 선택 런타임) |
| `/W4 /WX` 빌드 | 통과(엔진·셰이더 코드 변경 없음) |
| 픽셀 차이·오디오 드롭·은신 청각 0/81 | 엔진·셰이더 diff가 없어 영향 없음, 관련 시험 통과 |
| `perf_gate` pathd_ms1 3회, G3-b 리베이스 전 `536e539` 기준([`perf_gate.txt`](results/perf_gate.txt)) | 5개 장면 모두 PASS, p50 최대 13.11 ms(≤ 15.0), 검증 오류 0 |
| `check_packs`·라이선스 검사·`skills_lint` | 통과 |

## 7. 산출물

- 듣기용 WAV(A/B 전부): `%LOCALAPPDATA%\YunReal\phase_g3_shots\g3c_*.wav` — `g3c_<모델>_<neutral|emotion|emotion2>_<키>_l<문장>.wav`,
  참조 음성 `g3c_ref_*.wav`. 소유자가 삭제를 승인할 때까지 보관합니다.
- 문장·지시문 표: [`tools/g3c_jobs_data.py`](tools/g3c_jobs_data.py).
