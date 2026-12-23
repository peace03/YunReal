# Phase G3-c — 되지 않은 것과 한계

| 항목 | 수치·근거 | 대응 |
| :--- | :--- | :--- |
| CosyVoice3 한국어 감정 지시 | 20문장 중 17문장에서 지시문을 소리 내어 읽음(평균 CER 0.848) | 도구가 한글 지시문을 거부. 영어·중국어만 |
| Qwen3-TTS 0.6B VoiceDesign | 모델 자체가 없음 | 1.7B VoiceDesign으로 측정 |
| Qwen3-TTS 0.6B CustomVoice 지시 제어 | 공식 코드가 지시를 버림(같은 시드에서 WAV 바이트 동일) | 화자 선택 용도로만 |
| VoiceDesign 안정성 | 한국어 지시 20문장 중 1문장에서 대사 뒤 뜻 없는 말(15 s, CER 2.06) | 선택 구성으로만. 결과를 들어 볼 것 |
| 실시간 합성(RTF < 1) | 워밍 RTF cosyvoice3 1.66, qwen3 4.95~5.12. CPU가 바쁘면 2.09 / 6.2~8.2 | 오프라인 굽기 전용 |
| 정렬 정답 | 손 라벨 없음. 1.0 s 무음 접합 28쌍의 문장 경계만 측정(끝 최대 30 ms, 시작 최대 58 ms). **음절 내부 경계는 검증 안 됨** | 손 라벨 표본이 있으면 다시 측정 |
| 연음 음절의 CTC 점수 | "갇" 등에서 점수 0.0 — 위치가 추정치 | `.align.json`의 `score`로 확인 |
| 감정의 청감 품질 | F0·길이·레벨 변화만 측정, 사람 청취 평가 없음 | `phase_g3_shots`의 WAV로 청취 필요 |
| 자동 누출 검사 | 팩 도구에는 없음(Whisper 평가는 실험 도구) | 새 지시문은 들어서 확인 |
| 숫자·영문 | 숫자는 한자어 읽기만, 로마자는 타임스탬프에서 빠짐(`skipped`에 보고) | 대본을 한글로 |
| 실행 환경 | CUDA GPU 전용, `uv`·`git` 필요. CosyVoice의 onnxruntime 부분은 CPU | — |
| 정렬 API | torchaudio `forced_align`은 지원 종료 예고(2.9에서 제거) | torch·torchaudio 2.8.0 고정 |
| 남는 비허용 요소 | cu126 휠의 NVIDIA CUDA 런타임, `certifi`·`tqdm` MPL-2.0, numpy/scipy의 GCC 런타임 예외 | `THIRD_PARTY_LICENSES.md`에 기록 |
