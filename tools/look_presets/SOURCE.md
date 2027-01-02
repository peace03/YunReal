# 원본 출처 및 선별 감사 기록

- 원본 저장소: [petergpt/cpp-3d-styles](https://github.com/petergpt/cpp-3d-styles/tree/21d98c164488e72c8a36d21b4824247d39ea9118)
- 확인한 커밋: `21d98c164488e72c8a36d21b4824247d39ea9118`
- 라이선스: [MIT License](LICENSE) (`Copyright (c) 2026 petergpt and contributors`)

## 라이선스 및 콘텐츠 감사 결과

1. **루트 라이선스 확인**: 저장소 루트 `LICENSE`는 표준 MIT License입니다.
2. **제3자 영상·미디어 제외**: 원본 `README.md`의 Licence 절에 따라 `films/` 아래 제3자 참조 영상·오디오(OpenAI Sora 원본 영상, Apple WWDC24 영상·오디오)는 MIT 범위에서 제외됩니다. 본 선별 적용에서는 `films/`, `clips/`, `.mp4`, `.webp`, `.sqlite`, 텍스처 타일 등 바이너리·미디어를 일절 도입하지 않았습니다.
3. **타 작품·브랜드·작가 모사 스타일 제외**: 원본 630개 스타일을 점검해 특정 작가·브랜드·상표·작품 이름을 모사하는 항목(예: `Three-strip Technicolor`, `Hopper salt`, `Play-Doh stop motion`, `Vertigo dolly zoom`, `Petzval portrait` 및 메타데이터에 `Picasso`/`Mucha`/`Klimt`/`Monet`/`Caravaggio`/`Warhol`/`ARRI`/`Tron`/`Matrix`/`Dune` 등이 언급된 스타일)을 모두 제외했습니다.
4. **선별 범위**: 보편적인 실사·시네마틱 촬영·조명·대기·색보정 기법 17종만 영감 자료로 삼아, YunReal 엔진의 실제 `LookPresetPack`(`DirectionalLight`, `SkyAtmosphere`, `PostProcessVolume`) 파라미터로 새로 재구성했습니다. (초기 후보에 포함했던 야간 7종은 실제 MCP 렌더 비교에서 실용광 없는 씬 칠흑 및 실용광·날씨 의존성 문제로 제외했습니다.)

## 코드 안전성 및 파생 내역

- `look_query.py`: 원본 `skills/code-to-video-cpp/scripts/styles.py`의 인덱스·검색 패턴(토큰 정규화, 동의어/별칭 확장, 1-편집거리 오타 보정, IDF+구문 가중치, 패싯 필터, 유사 항목 추천)만 참고해 Python 표준 라이브러리 기반 경량 JSON 조회 도구로 새로 작성했습니다.
- 원본 `styles.py`의 `extract()`/`sample()`에 있던 파일 복사·ZIP 해제·`shutil.rmtree` 파일 삭제·실행 권한 변경 로직은 모두 제외했습니다.
- 본 도구는 완전 읽기 전용이며 네트워크 요청, LLM API 호출, 외부 프로세스 실행(`subprocess`), 파일 삭제를 수행하지 않습니다.
