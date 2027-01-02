# 원본 출처

- 원본 [paseriINU/reference-score](https://github.com/paseriINU/reference-score/tree/377e1a7c1068c4adbd468542b9ea42e24543e771)
- 가져온 커밋 `377e1a7c1068c4adbd468542b9ea42e24543e771`
- 라이선스 [MIT](LICENSE)

`score.py`, `refscore/`, 의존성 목록, `view/pick.html`과 필요한 CSS/JS를 가져왔다. 샘플 이미지 및 이를 내장한 `view/sample.js`는 제외했다. NumPy FFT 축을 명시하고, YunReal 래퍼에서 기존 검사·기록 API를 재사용할 수 있게 했다. `--depth`는 고정 리비전의 로컬 safetensors 캐시만 읽도록 바꿨다.

원본 채점 경로는 외부 프로세스를 실행하지 않는다. 원본 테스트 일부는 Python과 Node를 실행한다. 원본 `--depth`는 Hugging Face에 접속할 수 있었다. 스냅샷 교체 및 보고서 재생성 중 도구가 생성한 파일을 지우며, `--back`은 호출자가 지정한 파일을 교체하고 이전 내용을 `undone/`에 남긴다.

`refscore/optimize.py`는 YunReal의 Phase 2 좌표 탐색 코드다. 기존 채점 계산과 Vulkan 캡처를 연결하는 실행기는 `scripts/ref_score_optimize.py`에 있다.
