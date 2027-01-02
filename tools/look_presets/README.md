# YunReal 경량 룩 프리셋 사전 및 조회 도구

YunReal 엔진의 기존 룩 프리셋 체계(`yr::scene::LookPresetPack`, `look.list_presets`, `scene.apply_look_preset`)에 그대로 호환되는 실사·시네마틱 룩 프리셋 팩(24종)과 통합 검색 도구입니다.

## 구성 파일

- `cinematic_looks.pack.json`: 엔진 `look_pack_path`에 바로 전달할 수 있는 순수 `LookPresetPack` JSON (실사·시네마틱 24종, 모두 **미검증** 표기).
- `look_catalog.json`: 엔진 내장 8종 + 시네마틱 팩 24종(총 32종)의 검색용 메타데이터·패싯·미지원 기능 주석 사전.
- `look_query.py`: 표준 라이브러리 전용 읽기 전용 CLI (`find`, `show`, `related`, `facets`, `validate`).
- `LICENSE`, `SOURCE.md`: 원본 `petergpt/cpp-3d-styles` (MIT) 고지 및 선별 감사 내역.

## 사용법

```powershell
# 한국어/영어 키워드 및 패싯 검색
python -P tools/look_presets/look_query.py find 야간 비 반사
python -P tools/look_presets/look_query.py find --light night --mood tense
python -P tools/look_presets/look_query.py facets

# 상세 파라미터·미지원 항목·MCP 호출 예시 확인
python -P tools/look_presets/look_query.py show wet_street_night
python -P tools/look_presets/look_query.py related wet_street_night

# 엔진 C++ 헤더(components.hpp, look_preset.hpp, look_builtin.hpp)와 정적 스키마 검증
python -P tools/look_presets/look_query.py validate
```

## 엔진 MCP 적용

`look_pack_path`는 현재 로드된 **씬 파일이 있는 폴더 기준 상대 경로**로 해석됩니다(프로젝트 안에 팩을 복사해 두거나 씬 폴더 기준 상대 경로를 전달).

```json
{
  "tool": "scene.apply_look_preset",
  "arguments": {
    "look_preset": "wet_street_night",
    "look_pack_path": "tools/look_presets/cinematic_looks.pack.json"
  }
}
```

## 검증 상태 구분

- **내장(`builtin`, 8종)**: 엔진 바이너리(`engine/scene/src/look_builtin.hpp`)에 포함된 기존 기본 프리셋.
- **미검증(`unverified`, 24종)**: C++ 컴포넌트 스키마·값 범위 정적 검증은 통과했으나, GPU 렌더 캡처(`render.capture_aov`)와 노출 게이트로 시각 검수를 아직 거치지 않은 출발 프리셋입니다. 실제 씬 적용 후 `PostProcessVolume` 노출·안개·채도를 씬에 맞게 미세 보정하십시오.
