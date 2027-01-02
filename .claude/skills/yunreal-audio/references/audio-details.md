# 오디오 생성·SoundCue·BGM·Steam Audio 상세

## 1. 절차 사운드 및 청취자

- 프리셋 목록: `audio.list_procedural_presets` → `audio.add_procedural_sound {"preset":"wind","bed":true}` 등. 고정하지 않은 매개변수는 엔진(바람·젖음·물·이동)이 구동한다.
- 미리 듣기: `audio.preview_procedural {"clip":"proc:rain?intensity=0.7","output_path":"out/rain.wav"}`.
- 청취자: `audio.configure_listener`(async, acoustics, binaural, rays — 모두 기본 꺼짐).
- Steam Audio(`YR_ENABLE_STEAM_AUDIO` 빌드): `audio.configure_listener {"binaural":true,"steam_audio":true,"steam_reverb":"trace"}`. 정적인 방은 `audio.bake_reverb`로 구워 그 파일을 `steam_reverb`에 준다.

## 2. 음성 합성 (TTS)

- **영어 TTS (`YR_ENABLE_AUDIO_GEN=ON`)**: `audio.gen_status` 확인 후 `audio.tts {"text":"...","voice":"af_heart","output_path":"out/line.wav"}`.
  - 첫 호출에 Kokoro(약 100 MB, Apache-2.0)를 `%LOCALAPPDATA%\YunReal\models`로 다운로드(SHA-256 고정).
  - 오프라인 준비: `yunreal setup --packs tts`(`packs/packs.json`의 `pack:tts`) 후 `audio.tts`에 `"download": false`. 정리: `yunreal setup --clean-cache tts`(결과 캐시 포함 `--clean-cache all`).
  - **영어 전용**. 사전에 없는 단어는 거부되므로(espeak-ng 폴백 없음, GPL) 문장을 바꾸거나 `spell_unknown:true`를 쓴다.
- **한국어 대사(오프라인 선택 `pack:tts-ko`, 엔진 MCP 아님)**:
  - 설치: `yunreal setup --packs tts-ko`(약 6.7 GB + venv, `uv`·`git` 필요, NVIDIA GPU).
  - 실행: `python packs/tts_ko/tools/tts_ko.py --text "..." --out line.wav --align` (`.srt`·`.align.json`·`.yfacial.json` 동시 출력).
  - 감정 지시는 `--instruct "Speak in a very angry tone."`(**영어·중국어만**), 음성 복제는 `--ref <합성/동의 WAV> --ref-text "..."`. 생성 후 `audio.verify_wav` 검사 및 청취. 한계: `packs/tts_ko/README.md`.

## 3. 효과음 생성 (SFX v1 / v2 / v2.1 / 모달 / 보컬)

- **v1**: `audio.generate_sfx {"prompt":"retro laser zap","seed":3,"output_path":"out/laser.wav"}` (키워드: laser, coin, jump, power up, explosion, hit, click, beep, alarm, whoosh, chime, footstep, wind, rain, impact + short/long/low/high/retro; `recipe` 직접 지정 가능).
- **v2 (항목 219)**: `audio.generate_sfx {"version":2,"prompt":"rusty door creak","seed":2,"output_path":"out/door.wav"}`. 재질 모달 + 3층(트랜지언트·바디·테일 그레인) + 서브하모닉·tanh·3밴드 압축·초기 반사. 추가 프리셋: door_creak, glass_break, casing_drop, hydraulic_door, gunshot, metal_scrape, steam. 수식어: short/long/big/small/low/high, 재질(metal·wood·glass·stone·concrete·brass), indoor/hall/tunnel.
- **v2.1 (항목 226, 선택)**: `version:2`에 `"v21":true`(모달은 `audio.modal_impact {"v21":true}`, 클립 문법 `v21=1`). 시드 반복감 감소, 금속 합성 가속. 실시간 충돌음은 v2 스트리밍 유지.
- **충돌음 한 발**: `audio.modal_impact {"material":"glass","impulse":8,"speed":3,"output_path":"out/g.wav","bench_runs":100}`, 재질 맞춤 `audio.modal_fit {"material":"wood"}`, 장면 충돌음 `ImpactAudio.clip`에 `modal:metal`.
- **생물 소리**: `audio.generate_vocal {"clip":"formant:beast_roar?tract=30&growl=0.8","output_path":"out/roar.wav"}`(grunt·pain·death·scream·beast_growl·beast_roar·goblin·creature_hiss·breath).
- **재시도 게이트**: `generate_sfx`·`modal_impact` 모두 WAV 게이트로 판정하고 실패 시 최대 `max_attempts`회 변형 재생성(`attempts[]` 확인).

## 4. BGM 루프·SoundCue·코어 텍스처

- **BGM 루프(오프라인 ACE-Step 1.5)**: `python -P scripts/yunreal.py setup --packs pack:bgm` → `python -P scripts/bgm_gen.py --build` → `python -P scripts/bgm_gen.py --prompt "..." --bpm 90 --seconds 30 --out <경로>.wav`. 게임·타 GPU 작업과 동시 실행 금지. 기본 `hq`(XL SFT 4B, ~35초/5GB), 빠른 `--quality turbo`(~10~15초/2.4GB). 옵션: `--source <기존.wav>`, `--master`(-16 LUFS, -1 dBTP). 결과는 `audio.verify_wav` `loop:true` 검사.
- **SoundCue·버스 믹서(Phase G3-b)**: 큐 JSON은 `samples/audio/cues/*.cue.json` 참고(layer·random·switch·blend·sequence, `envelope_ms`는 loop와 동시 사용 불가). `AudioSource.clip`·`audio.cue_play`에 `cue:<경로>.cue.json?speed=8&material=metal`. 사전 확인 `audio.cue_render`, 스냅샷·RTPC·버스 볼륨 `audio.mixer`, 구간 음악 전환 `audio.music`.
- **코어 텍스처(`pack:sfx-core`)**: `python -P scripts/sfx_core_gen.py --model-dir <가중치>` 출력 WAV를 큐에서 `sfxcore:<이름>|<대체 클립>`으로 참조.

## 5. 오프라인 절차 오디오(Python `numpy`/`scipy`) 작성 규칙

원본 참고: NVlabs/nanolize `nano-code2video/skill/references/audio.md`(Apache-2.0) 압축 규칙. 엔진 MCP로 충분할 때는 엔진 도구를 우선하며, 오프라인 Python 합성 WAV도 **git 커밋 금지** 및 **`audio.verify_wav` 통과 필수**(YunReal 규칙 우선).

- **단일 헬퍼·벡터화**: `lp`/`hp`/`bp`를 따로 만들지 말고 `filt(x, fc, btype='low')` 1개로 통합하고, 시간축은 `span(d) = np.arange(round(d * SR)) / SR`로 재사용한다. 음고는 문자열 사전 대신 MIDI 정수와 코드 테이블을 쓴다.
- **경계 클램핑 믹스**: `put(x, t0, g, pan)`에서 쓰기 인덱스를 `[0, N_SAMPLES)` 안으로 클램핑하고 리버브 테일은 `[:N_SAMPLES]`로 자른다.
- **출력 직전 불변식 검사**: 저장 직전 `peak = float(np.max(np.abs(mix)))`에 대해 `assert np.isfinite(peak) and peak > 1e-3 and mix.shape == (2, N_SAMPLES)`로 NaN/Inf·무음·길이 불일치를 즉시 실패 처리한다(피크 정규화 0.88 기준).
- **A/V 길이 정확 일치**: `N_FRAMES = round(DUR * FPS)`와 `N_SAMPLES = round(DUR * SR)`을 정확히 맞추고 muxer 자르기 플래그로 오차를 숨기지 않는다.
