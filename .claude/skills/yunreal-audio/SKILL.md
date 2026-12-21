---
name: yunreal-audio
description: YunReal 오디오 — 절차 사운드 프리셋(바람·비·파도·발소리·충돌), 청취자 옵션(음향 레이·HRTF), 영어 TTS(Kokoro-82M ONNX, misaki G2P), 절차 효과음 생성, WAV 품질 게이트(무음·클리핑·과레벨). Use for sounds, ambience, speech / voice lines, sound effects and WAV checks.
---

# yunreal-audio — 소리·음성·효과음

## 언제

장면에 소리를 붙이거나, 대사 음성·효과음 파일을 만들거나, WAV가 쓸 만한지(무음·클리핑·과레벨) 검사할 때.

## 절차

1. 절차 사운드(파일 없음): `audio.list_procedural_presets` → `audio.add_procedural_sound {"preset":"wind","bed":true}` 등. 값을 고정하지 않은 매개변수는 엔진(바람·젖음·물·이동)이 구동한다. 미리 듣기: `audio.preview_procedural {"clip":"proc:rain?intensity=0.7","output_path":"out/rain.wav"}`.
2. 청취자: `audio.configure_listener`(async, acoustics, binaural, rays). 모두 기본 꺼짐.
3. **생성(빌드 옵션 `YR_ENABLE_AUDIO_GEN=ON`일 때만 도구가 있다)**:
   - 상태: `audio.gen_status`(ONNX Runtime 로드 경로·버전, 모델 캐시 여부).
   - 음성: `audio.tts {"text":"...","voice":"af_heart","output_path":"out/line.wav"}`. 첫 호출에 Kokoro 파일(약 100 MB, Apache-2.0)을 `%LOCALAPPDATA%\YunReal\models`로 받는다(SHA-256 고정). **영어만** 된다. 한국어는 Kokoro에 음성이 없어 오류다. 사전에 없는 단어는 거부되므로(espeak-ng 폴백 없음, GPL) 문장을 바꾸거나 `spell_unknown:true`(철자 읽기)를 쓴다.
   - 효과음: `audio.generate_sfx {"prompt":"retro laser zap","seed":3,"output_path":"out/laser.wav"}`. 키워드: laser, coin, jump, power up, explosion, hit, click, beep, alarm, whoosh, chime, footstep, wind, rain, impact(+ short/long/low/high/retro). 세밀하게는 `recipe` 객체를 직접 준다.
   - 두 도구 모두 WAV 게이트로 원시·완성 출력을 판정하고 실패하면 변형(시드·속도)을 바꿔 최대 `max_attempts`회 다시 만든다. 응답 `attempts[]`에 회차별 판정이 있다.
4. 검사: `audio.verify_wav {"path":"...wav","tonal":true}` → `failures`(silent, mostly_silent, clipped, overs, over_level, too_loud, dc_offset, clicks, noisy_tone)와 트루 피크·LUFS.

## 주의

- 생성 WAV·모델 가중치는 저장소에 커밋하지 않는다. 결과 보고에는 WAV **절대 경로**를 적는다.
- ML 효과음 모델은 상업 이용 라이선스가 확인되지 않으면 쓰지 않는다(로컬 실증 전용).

## 연계

- 비·바람 효과 자체: `yunreal-world`(`weather.set`). 충돌음: 장면의 `ImpactAudio`(`yunreal-scene`).
