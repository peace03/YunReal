# 기본 참조 음성 (전부 합성)

`narrator_female.wav`, `narrator_male.wav`는 실제 사람의 녹음이 아니며, 다른 음성을 복제하거나 참조로 넣지 않고
글 설명만으로 만든 합성 음성입니다. CosyVoice3는 내장 음성이 없어 이 파일을 복제해 말합니다. `.txt`는 대본입니다.

## 출처와 라이선스

| 항목 | 값 |
| :--- | :--- |
| 생성 도구 | `packs/tts_ko/tools/tts_ko.py --model qwen3-design` (커밋 `582b726`, 코덱 디코더 float32) |
| 모델 | [`Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign`](https://huggingface.co/Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign), 리비전 `5ecdb67327fd37bb2e042aab12ff7391903235d3` |
| 라이선스 | Apache-2.0 (Hugging Face 모델 카드, 게이트·별도 약관 동의 없음) |
| 추론 코드 | [QwenLM/Qwen3-TTS](https://github.com/QwenLM/Qwen3-TTS) `022e286b98fbec7e1e916cb940cdf532cd9f488e`, Apache-2.0 |
| 대본 | `안녕하세요. 오늘도 좋은 하루예요.` (이 프로젝트에서 작성) |

| 파일 | 시드 | 음성 설명(`instruct`) |
| :--- | ---: | :--- |
| `narrator_female.wav` | 2 | `A calm adult woman, warm clear voice, standard Seoul Korean, studio recording, neutral tone.` |
| `narrator_male.wav` | 1 | `A calm adult man with a low, clear voice, standard Seoul Korean, studio recording, neutral tone.` |

## 생성 명령

`yunreal setup --packs tts-ko --with-optional` 뒤, 아래 내용을 `refs.json`(UTF-8)으로 저장합니다.

```json
[
 {"id": "ref_female_s2", "text": "안녕하세요. 오늘도 좋은 하루예요.", "seed": 2, "out": "narrator_female.wav",
  "instruct": "A calm adult woman, warm clear voice, standard Seoul Korean, studio recording, neutral tone."},
 {"id": "ref_male_s1", "text": "안녕하세요. 오늘도 좋은 하루예요.", "seed": 1, "out": "narrator_male.wav",
  "instruct": "A calm adult man with a low, clear voice, standard Seoul Korean, studio recording, neutral tone."}
]
```

```sh
python packs/tts_ko/tools/tts_ko.py --model qwen3-design --jobs refs.json
```

위 설정은 당시 작업 기록에서 옮긴 것입니다(원래 작업 파일은 시드 1·2 네 개를 만들고 둘을 골랐습니다).
이 문서를 쓰며 다시 생성해 바이트가 같은지 확인하지는 않았습니다. GPU·라이브러리에 따라 파형이 달라질 수 있습니다.

## 직접 참조 음성을 넣을 때

합성 음성이나 복제 동의·라이선스가 있는 녹음만 쓰십시오.
