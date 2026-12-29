---
name: yunreal-asset-mesh
description: YunReal 에셋 파이프라인 — glTF/GLB 가져오기, Asset Conditioner(콜라이더 프록시·provenance), 생성 메시 변환(TRELLIS 등), 절차 메시, meshoptimizer LOD·압축·meshlet, mesh.lint 다양체 검사, 형태 차이. Use for importing assets, generating or optimizing meshes, LODs, compression and mesh lint.
---

# yunreal-asset-mesh — 에셋·메시

## 언제

외부 모델을 장면에 넣거나, 메시를 생성·단순화·압축하거나, 메시 결함(열린 모서리·비다양체)을 검사할 때.

## 절차

1. 가져오기: `asset.import`(glTF/GLB, 텍스처 검사, 프리팹 생성) → `asset.apply`로 엔티티에 연결. 생성 모델(TRELLIS 등)은 `asset.convert_generated`.
2. 정리: `asset.condition`(Asset Conditioner: 단위·피벗·PBR 검사, 충돌 프록시 `*.collision.glb`, provenance). 캐릭터는 `character.condition`(→ `yunreal-character-anim`).
3. 절차 메시: `mesh.generate`.
4. 최적화: `mesh.optimize`(정점 캐시·오버드로우·fetch, 자동 LOD `target_ratio` 또는 오차 상한 `max_error`, 정점·인덱스 코덱 압축·양자화).
5. 검사: `mesh.lint`(`output_mode:"gate"`), 형태 비교 `mesh.shape_diff`.

## 무료 에셋: game-assets MCP

저장소와 새 프로젝트의 `.mcp.json`에 `uvx game-assets==0.65.0`(MIT, 버전 고정)이 있습니다. `uv`가 없으면 이 서버만 연결에 실패하고 `yunreal` 서버는 그대로입니다. 버전은 소유자 승인 없이 올리지 않습니다.

흐름: **game-assets 검색·다운로드 → YunReal Asset Conditioner → YunReal MCP 배치**

1. `project_style` → `asset_search` → `asset_preview`(눈으로 확인) → `asset_place`(게임 프로젝트 폴더의 `assets/`). 룩은 실사(realistic)를 권장합니다. 3D는 GLB/glTF를 고릅니다.
2. `asset.import` → `asset.condition` → `asset.apply`, 배치는 `yunreal-scene`.
3. 라이선스: **기본은 CC0만**. CC-BY는 소유자가 승인한 때에만 `project_style(credit=true)`를 켭니다. `game-assets.json`·`ASSET_CREDITS.md`를 커밋하고 게임 크레딧 화면에 그 문구를 넣습니다(Conditioner가 고친 파일은 "수정함" 표기). 변환본을 쓰는 동안 원본을 `asset_remove` 하지 않습니다(크레딧 줄이 함께 빠집니다).
4. Sketchfab·Objaverse·SimReady·ABO 결과는 라이선스와 별개로 **상표·저작권을 눈으로 확인**합니다(실제 브랜드 로고·포장, 알려진 게임·영화를 닮은 캐릭터·소품). 의심되면 쓰지 않습니다.
5. 작업이 끝나면 캐시 `~/.game-assets/cache`(`GAME_ASSETS_HOME`을 바꿨다면 그 아래 `cache`)를 지웁니다. 상위 폴더는 지우지 않습니다.

## 캐릭터: opengame-gcd MCP

저장소와 새 프로젝트의 `.mcp.json`에 `https://characters.opengame.io/mcp`(원격 HTTP, 키·로그인 없음)가 있습니다. 도구: `search_characters`, `get_character`, `list_animations`, `get_animation`, `list_types`. `get_my_library`는 계정 토큰이 필요하므로 쓰지 않습니다.

선택 기준:

| 대상 | 쓸 것 |
| :--- | :--- |
| 환경·소품·텍스처 | `game-assets` |
| 리깅된 NPC·적군·메카·프로토타입 캐릭터 | `opengame-gcd` → Character Conditioner |
| 실사 주인공 | GNM 파이프라인 |

현재 엔진 상태(2026-12-29 확인):

- Character Conditioner(`character.condition`)는 있지만 `.source.json`만 받고, 라이선스 허용 목록에 GCD 라이선스가 없습니다(`asset.condition`도 같음). **GCD GLB를 직접 넣는 경로는 없음**. `asset.import`(GLB)·`anim.import`(클립)를 씁니다. 게이트를 통과시키려고 `spdx`를 `self-generated`·`CC0-1.0` 등으로 꾸미지 않습니다.
- GNM 파이프라인은 main에 **없음**(`docs/CHARACTER_ROADMAP.md`의 계획, 실험 브랜치 `experiment/face-source`).

라이선스([원문](https://github.com/opengamehq/game-character-database/blob/main/LICENSE.md), 2026-12-26 발효, 2026-12-29 확인. 새로 받기 전에 바뀌었는지 봅니다):

- 상용 게임에 쓰고 빌드에 넣어 배포·판매할 수 있습니다. 표기 의무는 없고, OpenGame이 만들었거나 보증한 것처럼 보이게 하지 않습니다. 배포물은 **완성된 게임**이어야 하며 캐릭터 파일 자체를 제공하는 것이면 안 됩니다.
- 파일 재배포 금지(무료·수정본 포함): 커밋·업로드·공유, 에셋 팩·라이브러리·플러그인·템플릿·스타터 킷·게임 엔진·도구·데이터셋 수록 금지. 엔진 저장소의 샘플·템플릿에 넣지 않고 `game-assets` 라이브러리에도 등록하지 않습니다.

검수 규칙:

1. 받은 GLB/FBX/zip·그림과 변환본(`.processed.glb`, `.yrclip.json` 등)은 게임 프로젝트의 `assets/opengame_gcd/`에만 둡니다(`dest_dir`도 이 안). `.gitignore`의 `opengame_gcd/`가 막습니다. `git add -f`를 하지 않습니다.
2. 커밋 전에 `python -P scripts/check_opengame_gcd.py <프로젝트 폴더>`(종료 코드 0이어야 함). 폴더 밖으로 복사하거나 이름을 바꾼 파일은 잡지 못하므로 `git status`도 눈으로 봅니다.
3. 게임 빌드(`dist/`)를 공개 git 저장소에 커밋하지 않습니다.
4. 실제 작품을 닮은 캐릭터는 쓰기 전에 눈으로 확인합니다(제공자는 무보증).

## Blender headless 규칙

Blender로 메시·장면·프레임을 만들 때는 같은 폴더의 `blender_shots.py`(SHOTS·PROPS 표 + 공용 팩토리)에서 시작합니다.

1. 실행은 항상 `blender -b --factory-startup --python-exit-code 1 -P <script.py> -- --out <dir>`. `--python-exit-code 1`은 `-P`보다 앞에 둡니다(없으면 스크립트가 예외로 죽어도 종료 코드 0). 창을 띄우지 않습니다.
2. PRNG 시드는 상수로 고정합니다(`random.Random(SEED)`, Cycles `seed`). 시각·프로세스 상태에서 시드를 만들지 않습니다. 같은 표는 같은 픽셀이어야 합니다.
3. 물체와 컷은 표(PROPS·SHOTS)의 행으로만 추가합니다. 물체마다 따로 쓴 생성 코드를 늘리지 않습니다.
4. 시험용 스위치(`--test`, 환경 변수 분기, 디버그 플래그)를 커밋하지 않습니다.
5. 프레임 확인은 일회용 `-f`로 합니다: `blender -b --factory-startup --python-exit-code 1 <scene.blend> -o <임시 폴더>/f_#### -f <n>`. 본 뒤 임시 폴더를 지웁니다.
6. 여러 컷은 `scripts/contact_sheet.py`로 한 장에 모아 봅니다.

## E1 교훈(정량)

- 평면 셰이딩 하드 서피스 메시는 ACMR ≤ 0.75가 수학적으로 불가능하다(정점/삼각형 하한 1.15~1.94). **ATVR ≤ 1.05**로 판정한다.
- 저폴리 하드 서피스 LOD는 비율 모드가 형태를 무너뜨린다 → `max_error`(예: 1%) 상한 모드를 쓰고, 줄지 않는 메시는 임포스터·컬링 거리로 다룬다.
- 가까이서 LOD가 깨지면 `mesh.optimize`의 `quality:true`로 LOD를 미리 만들어 glTF `MSFT_lod` 노드로 넣는다(예: `docs/experiments/simready/tools/finish_prop.py`). 로더는 이 LOD가 있으면 로드 시 LOD를 만들지 않는다.
- 작은 에셋(≈13 KB)은 디코드 처리량보다 고정 비용이 지배한다. 로드 시간으로 판정한다.

## 라이선스

- 에셋 출처·라이선스는 provenance에 남긴다. 별도 라이선스 샘플 에셋(AC03 샘플, Wicked `Content/`, Effekseer 샘플, Material Maker 커뮤니티 재질)은 복사 금지.

## 연계

- 장면 배치: `yunreal-scene`. 성능 영향: `yunreal-perf`. 콜라이더 누락 자동 보정: `yunreal-quality-loop`.
