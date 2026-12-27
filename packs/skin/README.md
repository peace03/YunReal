# pack:skin — 피부 지도 굽기

`SkinnedCharacter.skin`이 읽는 `*.skin.json` 레시피와, 레시피가 쓰는 반복 피부 지도 3장을 다룹니다. **가중치도 상주 프로세스도 없습니다.**

```powershell
# 원본 3장 내려받기(SHA-256 고정) → 이음매 없는 1024 px 타일
python -P packs/skin/tools/porcelain_tiles.py --out samples/skyline42/skin/soft_porcelain_v1
# 엔진에서 보기
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -Preset windows-msvc-release -- --scene samples/skyline42/skyline42_j3_skin.yun.scene.json
```

- 원본: "Soft Porcelain v1"의 `color.png`, `gray.png`, `normal.png` (MIT, Copyright (c) 2026 Avetis Zakharyan and Humanoit contributors). 이 세 장만 받습니다. 참고 사진과 캐릭터 모델은 MIT 범위 밖이라 받지 않습니다.
- 적용: 장면의 `SkinnedCharacter.skin`에 장면 기준 경로를 적거나 MCP `character.drive {"skin": "skin/j3_natural.skin.json"}`을 씁니다. 빈 문자열이면 끕니다(기본값, 비용 0).
- UV가 필요 없습니다. 지도는 바인드 공간 세 축으로 투영되고, 입술·눈썹·눈꺼풀 가장자리는 얼굴 랜드마크로 칠합니다.
- 다른 피부색은 `tone.color`(선형 반사율)만 바꾸면 됩니다. 지도는 평균값 대비 비율로만 쓰입니다.
- 레시피의 모든 값과 범위: `engine/animation/include/yunreal/animation/skin_look.hpp`, `validate_skin_recipe`.

- 표정 주름·속눈썹·반해상도 번짐(Phase J-3b)은 `skin/j3b_expressive.skin.json`이 예입니다. `wrinkles.strength`(0~2), `lashes.enabled`·`count`(30~60), `scatter.half_res`. 모두 기본 꺼짐입니다.
- 인물 룩(Phase J-4)은 `skin/j4_youth.skin.json`이 예입니다. `portrait`(혈색·눈꺼풀·입술·눈빛)와 `brow_strands`(눈썹 가닥)를 켭니다. 모두 기본 꺼짐이고 새 그림 파일은 없습니다.

측정·한계: `docs/experiments/phase_j3/`, `docs/experiments/phase_j3b/`, `docs/experiments/phase_j4/`.
