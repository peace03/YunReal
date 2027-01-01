---
name: yunreal-audio
stage: [art, dev]
triggers: [오디오, audio, 소리, sound, 사운드, 음성, voice, tts, 낭독, 대사, 효과음, sfx, wav, 발소리, footstep, 앰비언스, ambience, 리버브, reverb, 클리핑, clipping, bgm]
summary: 절차 사운드·음성 합성(TTS)·효과음/BGM 생성·SoundCue·WAV 품질 게이트
references: [references/audio-details.md]
description: YunReal 오디오 — 절차 사운드 프리셋(바람·비·파도·발소리·충돌), 청취자 옵션(음향 레이·HRTF), 영어 TTS(Kokoro-82M ONNX), 절차 효과음 생성(v2 모달 합성), WAV 품질 게이트. Use for sounds, ambience, speech / voice lines, sound effects and WAV checks.
---

# yunreal-audio — 소리·음성·효과음

TTS 옵션(영어·한국어), SFX v2/v2.1, BGM(ACE-Step 1.5), SoundCue·Steam Audio 세부 옵션은 [`references/audio-details.md`](references/audio-details.md)를 읽는다.

## 언제

- 장면에 절차·파일 소리를 붙이거나, 대사 음성·효과음·BGM 루프를 생성하거나, WAV 품질(무음·클리핑·과레벨·루프 이음매)을 검사할 때.

## 절차

1. **절차 사운드(파일 없음)**: `audio.list_procedural_presets` → `audio.add_procedural_sound` → 미리 듣기 `audio.preview_procedural`.
2. **청취자·공간 음향**: `audio.configure_listener`(async, acoustics, binaural, rays, `steam_audio`, `steam_reverb`). 정적 방은 `audio.bake_reverb`.
3. **음성(TTS)**: `YR_ENABLE_AUDIO_GEN=ON`에서 `audio.gen_status` → 영어 `audio.tts`(Kokoro-82M, 오프라인 `yunreal setup --packs tts`). 한국어는 오프라인 `pack:tts-ko`(`packs/tts_ko/tools/tts_ko.py --align`).
4. **효과음·충돌음·보컬**: `audio.generate_sfx`(v1/v2/v2.1), `audio.modal_impact`·`audio.modal_fit`, `audio.generate_vocal`. 장면 충돌음은 `ImpactAudio.clip`에 `modal:<재질>`.
5. **큐·믹서·BGM**: SoundCue는 `audio.cue_render`로 확인 후 `audio.cue_play`·`audio.mixer`·`audio.music`. 오프라인 BGM 루프는 `scripts/bgm_gen.py`.
6. **WAV 품질 게이트(필수)**: `audio.verify_wav {"path":"...wav","tonal":true}`로 `failures`(silent, clipped, overs, over_level, dc_offset, clicks, loop_seam 등)와 트루 피크·LUFS를 확인한다. 반복 재생 파일은 `"loop":true`로 이음매까지 검사한다.

## 금지 게이트

- 생성 WAV·모델 가중치를 git 저장소에 커밋하지 않는다(결과 보고에는 WAV **절대 경로** 기록).
- 상업 이용 라이선스가 확인되지 않은 ML 효과음 모델을 프로젝트에 쓰지 않는다.
- GPL 의존성(espeak-ng 폴백 등)을 연결하거나, 동의 없는 실존 인물 음성 복제를 하지 않는다.

## 연계

- 비·바람 효과 자체: `yunreal-world`(`weather.set`). 공간 음향 간접 통제·충돌 컴포넌트: `yunreal-scene`. 립싱크 베이크: `yunreal-character-anim`.
