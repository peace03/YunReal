---
name: yunreal-audio
description: YunReal 오디오 — 절차 사운드 프리셋(바람·비·파도·발소리·충돌), 청취자 옵션(음향 레이·HRTF), 영어 TTS(Kokoro-82M ONNX, misaki G2P), 절차 효과음 생성(v2 모달 합성), WAV 품질 게이트(무음·클리핑·과레벨). Use for sounds, ambience, speech / voice lines, sound effects and WAV checks.
---

# yunreal-audio — 소리·음성·효과음

## 언제

장면에 소리를 붙이거나, 대사 음성·효과음 파일을 만들거나, WAV가 쓸 만한지(무음·클리핑·과레벨) 검사할 때.

## 절차

1. 절차 사운드(파일 없음): `audio.list_procedural_presets` → `audio.add_procedural_sound {"preset":"wind","bed":true}` 등. 값을 고정하지 않은 매개변수는 엔진(바람·젖음·물·이동)이 구동한다. 미리 듣기: `audio.preview_procedural {"clip":"proc:rain?intensity=0.7","output_path":"out/rain.wav"}`.
2. 청취자: `audio.configure_listener`(async, acoustics, binaural, rays). 모두 기본 꺼짐.
3. **생성(빌드 옵션 `YR_ENABLE_AUDIO_GEN=ON`일 때만 도구가 있다)**:
   - 상태: `audio.gen_status`(ONNX Runtime 로드 경로·버전, 모델 캐시 여부).
   - 음성: `audio.tts {"text":"...","voice":"af_heart","output_path":"out/line.wav"}`. 첫 호출에 Kokoro 파일(약 100 MB, Apache-2.0)을 `%LOCALAPPDATA%\YunReal\models`로 받는다(SHA-256 고정). 미리 받거나 오프라인에서 쓰려면 `yunreal setup --packs tts`(`packs/packs.json`의 `pack:tts` = 엔진과 같은 파일·해시·캐시 폴더, 검증 도장을 써서 엔진이 다시 해시하지 않음)를 쓰고 `audio.tts`에 `"download": false`를 준다. 정리는 `yunreal setup --clean-cache tts`(결과 캐시까지는 `--clean-cache all`). **영어만** 된다. 한국어는 Kokoro에 음성이 없어 오류다. 사전에 없는 단어는 거부되므로(espeak-ng 폴백 없음, GPL) 문장을 바꾸거나 `spell_unknown:true`(철자 읽기)를 쓴다.
   - 효과음: `audio.generate_sfx {"prompt":"retro laser zap","seed":3,"output_path":"out/laser.wav"}`. 키워드: laser, coin, jump, power up, explosion, hit, click, beep, alarm, whoosh, chime, footstep, wind, rain, impact(+ short/long/low/high/retro). 세밀하게는 `recipe` 객체를 직접 준다.
   - 효과음 v2(항목 219): `audio.generate_sfx {"version":2,"prompt":"rusty door creak","seed":2,"output_path":"out/door.wav"}` (프롬프트는 프리셋 이름·키워드, 예: "glass break", 세밀하게는 `preset` 객체를 직접 준다). 재질 모달 합성 + 3층(트랜지언트·바디·테일 그레인) + 서브하모닉·tanh·3밴드 압축·초기 반사. v1 15종 + door_creak, glass_break, casing_drop, hydraulic_door, gunshot, metal_scrape, steam. 수식어 short/long/big/small/low/high, 재질 단어(metal·wood·glass·stone·concrete·brass), indoor/hall/tunnel.
   - v2.1(항목 226, 선택): `version:2`에 `"v21":true`를 더한다(모달은 `audio.modal_impact {"v21":true}`, 클립 문법 `v21=1`). 시드 반복감이 줄고 탄피·종막대가 풍부해지며 금속 1회 합성이 빨라진다. 타격형(hit·explosion·gunshot)은 노이즈 바디가 길고 밝아진다. 게임 안 실시간 충돌음은 v2 스트리밍을 그대로 쓴다.
   - 충돌음 한 발: `audio.modal_impact {"material":"glass","impulse":8,"speed":3,"output_path":"out/g.wav","bench_runs":100}`(재질 metal·glass·stone·wood·concrete·casing·bell_bar, 합성 ms 측정). 재질 표 맞춤: `audio.modal_fit {"material":"wood"}`. 장면 충돌음을 모달로: `ImpactAudio.clip`을 `modal:metal` 등으로.
   - 두 도구 모두 WAV 게이트로 원시·완성 출력을 판정하고 실패하면 변형(시드·속도)을 바꿔 최대 `max_attempts`회 다시 만든다. 응답 `attempts[]`에 회차별 판정이 있다.
4. 검사: `audio.verify_wav {"path":"...wav","tonal":true}` → `failures`(silent, mostly_silent, clipped, overs, over_level, too_loud, dc_offset, clicks, noisy_tone, loop_seam)와 트루 피크·LUFS. 반복 재생할 파일은 `"loop":true`로 끝→처음 이음매도 검사한다.
5. BGM 루프(오프라인, ACE-Step 1.5, 엔진 MCP 아님): `python -P scripts/yunreal.py setup --packs pack:bgm` → `python -P scripts/bgm_gen.py --build` → `python -P scripts/bgm_gen.py --prompt "..." --bpm 90 --seconds 30 --out <경로>.wav`. 게임·다른 GPU 추론이 도는 동안에는 돌리지 않는다. 선택 옵션(항목 232, 기본 turbo 유지): `--quality hq`(XL SFT 4B, 50스텝+CFG, `setup --packs pack:bgm --with-optional` 필요, 8GB에서 곡당 약 35초·VRAM 약 5GB, 같은 시드라도 선율이 turbo와 다름), `--source <기존.wav>`(기존 곡의 선율을 따라 음색만 다시 렌더), `--master`(30Hz 컷·9kHz +2dB·좌우 균형·-16 LUFS·-1 dBTP 리미터). 결과는 `audio.verify_wav`의 `loop:true`로 검사한다.

## 주의

- 생성 WAV·모델 가중치는 저장소에 커밋하지 않는다. 결과 보고에는 WAV **절대 경로**를 적는다.
- ML 효과음 모델은 상업 이용 라이선스가 확인되지 않으면 쓰지 않는다(로컬 실증 전용).

## 연계

- 비·바람 효과 자체: `yunreal-world`(`weather.set`). 충돌음: 장면의 `ImpactAudio`(`yunreal-scene`).
