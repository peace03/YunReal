# YunReal 경량 룩 프리셋 사전 및 조회 도구

YunReal 엔진의 기존 룩 프리셋 체계(`yr::scene::LookPresetPack`, `look.list_presets`, `scene.apply_look_preset`)에 그대로 호환되는 실사·시네마틱 룩 프리셋 팩(17종)과 통합 검색 도구입니다.

## 구성 파일

- `cinematic_looks.pack.json`: 엔진 `look_pack_path`에 바로 전달할 수 있는 순수 `LookPresetPack` JSON (실사·시네마틱 17종: 렌더 검증 4종 + 미검증 13종).
- `look_catalog.json`: 엔진 내장 8종 + 시네마틱 팩 17종(총 25종)의 검색용 메타데이터·패싯·미지원 기능 주석 사전.
- `look_query.py`: 표준 라이브러리 전용 읽기 전용 CLI (`find`, `show`, `related`, `facets`, `validate`).
- `LICENSE`, `SOURCE.md`: 원본 `petergpt/cpp-3d-styles` (MIT) 고지 및 선별 감사 내역.

## 사용법

```powershell
# 한국어/영어 키워드 및 패싯 검색
python -P tools/look_presets/look_query.py find 계곡 황금빛
python -P tools/look_presets/look_query.py find --light daylight --source pack
python -P tools/look_presets/look_query.py facets

# 상세 파라미터·미지원 항목·MCP 호출 예시 확인
python -P tools/look_presets/look_query.py show golden_valley_haze
python -P tools/look_presets/look_query.py related bleach_bypass

# 엔진 C++ 헤더(components.hpp, look_preset.hpp, look_builtin.hpp)와 정적 스키마 검증
python -P tools/look_presets/look_query.py validate
```

## 엔진 MCP 적용

`look_pack_path`는 현재 로드된 **씬 파일이 있는 폴더 기준 상대 경로**로 해석됩니다(프로젝트 안에 팩을 복사해 두거나 씬 폴더 기준 상대 경로를 전달).

```json
{
  "tool": "scene.apply_look_preset",
  "arguments": {
    "look_preset": "golden_valley_haze",
    "look_pack_path": "../../../../tools/look_presets/cinematic_looks.pack.json"
  }
}
```

## 검증 상태 구분

- **내장(`builtin`, 8종)**: 엔진 바이너리(`engine/scene/src/look_builtin.hpp`)에 포함된 기존 기본 프리셋.
- **검증(`verified`, 4종)**: `forest_cabin_d12` 및 `arena`에서 실제 MCP 렌더 확인을 마친 프리셋(`hard_sunlight_day` 양호, `golden_valley_haze` 우수, `bleach_bypass` 우수, `monochrome_pushed_35mm` 조건부 양호).
- **미검증(`unverified`, 13종)**: C++ 컴포넌트 스키마·값 범위 정적 검증은 통과했으나, GPU 렌더 캡처(`render.capture_aov`)는 아직 거치지 않은 출발 프리셋입니다.
- 야간 프리셋 7종은 실용광 없는 야외 씬에서 암부 클리핑·칠흑이 발생하고 실용광 배치와 날씨 연동이 필수여서 팩에서 제외했습니다.
