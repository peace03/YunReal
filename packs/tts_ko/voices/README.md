# 기본 참조 음성 (전부 합성)

`narrator_female.wav`, `narrator_male.wav`는 실제 사람의 녹음이 아닙니다. Qwen3-TTS 1.7B VoiceDesign(Apache-2.0)에
글 설명만 주어 만든 합성 음성입니다(`tools/tts_ko.py --model qwen3-design`, 여성 시드 2·남성 시드 1, 설명은
`docs/experiments/phase_g3c/tools/g3c_jobs.py`와 `LOG.md`). CosyVoice3는 내장 음성이 없어 이 파일을 복제해 말합니다.
`.txt`는 참조 음성의 대본입니다.

직접 참조 음성을 넣을 때는 합성 음성이나 복제 동의·라이선스가 있는 녹음만 쓰십시오.
