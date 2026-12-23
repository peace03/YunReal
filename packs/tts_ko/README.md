# pack:tts-ko — 한국어 TTS + 강제 정렬 (오프라인, 선택)

게임 실행 중에는 아무것도 돌지 않습니다. 대사 WAV, 자막, 립싱크 클립을 **미리** 만드는 도구입니다.

## 설치

필요: NVIDIA GPU(8 GB에서 확인), `uv`, `git`, 디스크 약 12 GB(선택 구성까지 약 25 GB).

```powershell
.\yunreal.cmd setup --packs tts-ko                  # CosyVoice3 + 정렬 모델, venv 1개
.\yunreal.cmd setup --packs tts-ko --with-optional  # Qwen3-TTS 3종과 venv 추가
.\yunreal.cmd setup --clean-cache tts-ko            # 가중치·venv·받은 코드 모두 삭제
```

가중치는 `%LOCALAPPDATA%\YunReal\models\tts-ko`(또는 `%YR_MODEL_CACHE%`)에 URL·SHA-256 고정으로 받습니다.
추론 코드는 고정 커밋으로, Python 패키지는 `requirements-*.txt` 목록만 `--no-deps`로 설치합니다.

## 사용

```powershell
python packs/tts_ko/tools/tts_ko.py --text "문을 열어 주세요." --out line.wav --align
python packs/tts_ko/tools/tts_ko.py --text "저리 가!" --instruct "Speak in a very angry tone." --out angry.wav
python packs/tts_ko/tools/tts_ko.py --ref myvoice.wav --ref-text "참조 음성 대본" --text "..." --out clone.wav
python packs/tts_ko/tools/align_ko.py recorded.wav --text "녹음한 대사"
```

| `--model` | 음성 | 감정 지시 | 필요 구성 |
| :--- | :--- | :--- | :--- |
| `cosyvoice3`(기본) | 참조 음성 복제(기본값 `voices/narrator_female.wav`) | 영어·중국어만 | 기본 |
| `qwen3-base` | 참조 음성 복제 | 없음 | `--with-optional` |
| `qwen3-custom` | 내장 화자(한국어 `sohee`) | **무시됨**(0.6B 코드가 버림) | `--with-optional` |
| `qwen3-design` | 글로 설명한 음성(`--instruct`) | 한국어 가능 | `--with-optional` |

`--align`(또는 `align_ko.py`)은 WAV 옆에 다음을 씁니다.

- `<이름>.srt` — 자막 큐(문장 부호·길이로 나눔)
- `<이름>.align.json` — 단어·음절별 시작/끝(초)과 점수
- `<이름>.yfacial.json` — ARKit 52 립싱크 클립. 엔진에서 `facial.play {"entity": "...", "clip": "..."}`

## 주의

- 참조 음성은 **합성 음성이나 복제 동의·라이선스가 있는 녹음만** 쓰십시오. 실제 사람 목소리를 동의 없이 복제하지 마십시오.
- CosyVoice3는 한국어 지시문을 **소리 내어 읽습니다**(A/B 20문장 중 17문장). 도구가 한글 `--instruct`를 거부합니다.
- 생성 음성은 반드시 들어 보고 `audio.verify_wav`로 검사하십시오. 자동 누출 검사는 도구에 없습니다.
- 숫자는 한자어로 읽어 정렬합니다. "세 시" 같은 고유어 수는 대본에 한글로 쓰십시오. 영문·기호는 타임스탬프에서 빠집니다(경고 출력).
- 측정값과 한계: `docs/experiments/phase_g3c/LOG.md`, `IMPOSSIBLE.md`. 라이선스: `THIRD_PARTY_LICENSES.md`.
