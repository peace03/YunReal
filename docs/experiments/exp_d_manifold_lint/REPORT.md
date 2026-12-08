# 실험 D 2단계 마일스톤 2 — manifold CSG, 클린룸 JSON 연산 트리, 부유·관통·연결성 Lint, MCP

- 브랜치: `peace03/exp-d-m2-manifold-lint` (기준 커밋 `5297c55`)
- 측정일: 2026-12-09
- 환경: Windows 11, MSVC 14.51 (VS 18), Vulkan SDK 1.4.363.1, Release `yunreal_player` 헤드리스 MCP
- 원본 수치: `docs/experiments/exp_d_manifold_lint/results.json` (`measure.py`의 출력 그대로)

## 1. 요약

| 목표 | 결과 | 판정 |
| --- | --- | --- |
| `elalish/manifold` v3.5.5 (Apache-2.0) 정적 링크 | CPM, 직렬·바인딩/테스트/Clipper2 제외, `/W0`로 격리. 프로젝트 코드 경고 0건 | 달성 |
| 클린룸 JSON 연산 트리 | 프리미티브 4종, 변환 3종, 불리언 3종, 멀티파트·재질 | 달성 |
| watertight `.glb` (하드 엣지 법선·박스 UV·TANGENT·PBR) | 소품 3종 모두 Lint 0건, `.glb`를 다시 읽어 용접해도 Lint 0건 | 달성 |
| 주입 결함 5종 탐지 + 수정본 0건 | 6개 시나리오(1 mm는 2종) 모두 정확한 부품·수치로 탐지, 수정본 0건 | 달성 |
| MCP `mesh.generate` / `mesh.lint` | 경로 가둠·확장자·원자적 쓰기·DoS 상한, `strict` 거부 | 달성 |
| 소품 3종 임포트·렌더, Vulkan 검증 에러 0건 | 0건 / 0건 / 0건, 씬 경고 0건 | 달성 |
| Debug 전체 테스트 / Release 빌드 / `/W4 /WX` | 606/606 통과, Release 성공, 프로젝트 경고 0건 | 달성 |

## 2. 의존성과 라이선스

| 항목 | 내용 | 위치 |
| --- | --- | --- |
| CPM 패키지 | `elalish/manifold` `v3.5.5`, `BUILD_SHARED_LIBS/MANIFOLD_PYBIND/JSBIND/CBIND/TEST/FUZZ/CROSS_SECTION/EXPORT/PAR/DEBUG/DOWNLOADS/STRICT` 모두 OFF, `manifold` 타깃 `/W0` | `cmake/Dependencies.cmake` (YR_ENABLE_ASSETS 블록 끝) |
| 링크 | `yr_asset`의 PRIVATE 의존성. 공개 헤더에는 manifold 타입이 없음 | `engine/asset/CMakeLists.txt` |
| 고지 | Apache-2.0 전문과 저작권 고지 | `THIRD_PARTY_LICENSES.md` |
| ADR | 선택 매트릭스 8a 행 추가 | `docs/adr/0001-library-stack.md` |
| 클린룸 | 레시피 형식과 Lint는 이 저장소에서 새로 설계했습니다. sculta(GPL-3.0)의 코드·DSL 문법은 참조하지 않았습니다 | `engine/asset/include/yunreal/asset/mesh_recipe.hpp:1-21` |

manifold가 `/W0`를 받으면서 MSVC가 `D9025`(`/W4`를 `/W0`로 재정의) 명령줄 안내를 출력합니다. Jolt·quickjs·imgui에도 같은 방식이 이미 쓰이며 프로젝트 타깃의 경고·오류와는 무관합니다.

## 3. 구현

### 3.1 `yr_asset` (L2)

| 파일 | 역할 |
| --- | --- |
| `include/yunreal/asset/mesh_recipe.hpp` | 레시피 형식(머리 주석), `MeshRecipeLimits`, `build_mesh_recipe`, `build_surface_mesh`, `write_recipe_glb`, `json_nesting_depth` |
| `include/yunreal/asset/mesh_lint.hpp` | `PartMesh`, `MeshLintOptions`, `MeshLintDefect`, `MeshLintReport`(Glaze 애그리게이트), `lint_parts`, `parse_mesh_lint_options`, `weld_part` |
| `src/mesh_recipe.cpp` | 루트·재질·부품 파싱, 깊이 사전 검사(`:222`) |
| `src/mesh_recipe_eval.cpp` | 노드 평가. 원기둥은 +Z로 만든 뒤 −90° 회전해 +Y로 세움(`:107`), 프리미티브마다 삼각형 예산 차감(`:89`, `:105`, `:118`), `BatchBoolean`(`:58`, `:165`) |
| `src/mesh_surface.cpp` | 하드 엣지 분할(`:117`), 박스 투영 UV(`:47`), 접선 Gram-Schmidt와 glTF 규약 w(`:173`) |
| `src/mesh_glb_writer.cpp` | 부품별 노드·메시·프리미티브, PBR 머티리얼, 4바이트 정렬, 출력 상한 |
| `src/mesh_lint.cpp` | 검사 순서와 접촉 그래프, BFS, 섬 분류 |
| `src/mesh_lint_geometry.cpp` | 모서리 쌍 검사, 레이 두께 프로브, 겹침 깊이, 거리 상한 |

### 3.2 Lint 규칙

| 결함 | 판정 | 위치 |
| --- | --- | --- |
| `non_manifold` | `Manifold::Status() != NoError` 또는 방향별 사용 횟수가 1이 아닌 모서리 수 > 0 | `mesh_lint.cpp:49` |
| `empty_volume` | `Volume() <= 1e-12 m³` | `mesh_lint.cpp:49` |
| `disconnected`(부품 내부) | `Decompose()`에서 체적이 양수인 조각이 2개 이상(내부 빈 공간은 음수라 제외) | `mesh_lint.cpp:72` |
| `thin_wall` | 바운딩 최소 치수 < `min_thickness`, 또는 삼각형 중심에서 내향 법선으로 `RayCast`한 두께가 기준 미만인 면적이 5% 이상(원뿔 끝·모서리 오탐 방지) | `mesh_lint.cpp:83` |
| `penetration` | `(A ^ B).Volume() > 0`이고 교집합 솔리드의 면적 가중 90% 두께가 `max_penetration` 초과. 바운딩 박스 최소 치수는 상한으로만 씀 | `mesh_lint.cpp:143` |
| 접촉 | 교집합 체적 > 0 또는 `MinGap ≤ contact_tolerance` | `mesh_lint.cpp:154` |
| `floating` / `disconnected`(섬) | 지면 접촉(`min_y ≤ ground_y + tol`)·`anchored_parts`에서 BFS. 도달 못 한 섬마다 한 번: 바로 아래(XZ 겹침) 지지면 간격이 가장 가까운 지지 부품 간격의 2배 이하이면 `floating`, 아니면 `disconnected` | `mesh_lint.cpp:212-300` |

기본값: `contact_tolerance` 0.2 mm, `max_penetration` 1 mm, `min_thickness` 4 mm, `require_ground` true, `single_assembly` false.

관통 깊이를 처음에는 교집합 바운딩 박스의 최소 치수로 쟀는데, 정낭 막대가 원형 구멍 바닥에 0.5 mm 얹힌 초승달 모양 겹침을 2.3 mm로 과대평가했습니다. 교집합 솔리드 자체의 두께 분포(면적 가중 90%)로 바꾼 뒤 판 모양 2 cm 겹침은 그대로 20.0 mm, 초승달 겹침은 1 mm 미만으로 측정됩니다.

### 3.3 `yr_ai_bridge` (L4)

| 항목 | 내용 | 위치 |
| --- | --- | --- |
| 등록 | `register_default_tools`가 `register_asset_tools` 다음에 호출. 런타임(`yr_runtime`)은 기존 경로로 그대로 노출 | `engine/ai_bridge/src/mcp_default_tools.cpp`, `mcp_tool_paths.hpp` |
| `mesh.generate` | `recipe`/`recipe_path` 중 하나, `output_path`(.glb), `strict`, `overwrite`, `lint{}`. `strict`이고 결함이 있으면 쓰지 않고 `exported:false` | `mcp_mesh_tools.cpp:203` |
| `mesh.lint` | `recipe`/`recipe_path`/`glb_path` 중 하나. `.glb`는 인스턴스 월드 변환을 적용하고 위치로 용접해 부품별로 검사 | `mcp_mesh_tools.cpp` |
| 경로 | `checked_path`(씬 폴더 기준, 링크·junction 해석 후 가둠, 해석 전후 확장자 검사), `write_file_atomic`(임시 파일 + 이름 변경, 실패 시 임시 파일 삭제) | `mcp_mesh_tools.cpp:217` |
| 외부 URI | `glb_path`가 외부 버퍼·이미지 URI를 참조하면 거부(가둠 밖 파일 읽기 차단) | `mcp_mesh_tools.cpp:129` |
| DoS | 요청 크기·JSON 중첩을 파싱 전에 검사(`:286`), 노드 4,096 / 깊이 32 / 세그먼트 3~128 / 부품 128 / 프리미티브 삼각형 합계 1,000,000 / 출력 128 MiB / `glb_path` 64 MiB | `mesh_recipe.hpp` `MeshRecipeLimits` |
| 문서 | 도구 표와 2.3절 | `docs/architecture/05-ai-bridge-and-mcp.md` |

## 4. 주입 결함 탐지 (Release 플레이어 MCP `mesh.lint`)

단위 테스트 `tests/unit/asset/test_mesh_lint.cpp`와 같은 형상을 `measure.py`가 MCP로 다시 실행한 값입니다.

| 시나리오 | 결함 | 부품 / 상대 | 측정값 | Lint ms | 수정본 결함 |
| --- | --- | --- | --- | --- | --- |
| 상자 두 개 2 cm 관통 | `penetration` | crate_a / crate_b | 20.0 mm | 0.34 | 0 |
| 2 mm 벽 랜턴 유리(속 빈 상자) | `thin_wall` | glass | 2.0 mm | 0.12 | 0 (10 mm 벽) |
| 테이블 위 4 cm 부유 화병 | `floating` | vase / top | 40.0 mm | 1.07 | 0 |
| 테이블 위 1 mm 부유 컵 | `floating` | cup / top | 1.0 mm | 0.77 | 0 |
| 테이블 전체 1 mm 부유 | `floating` (섬 5개 부품을 1건으로) | leg0 / ground | 1.0 mm | 1.19 | 0 |
| 기둥 옆 5 cm 떨어진 램프(수평 외딴 부품) | `disconnected` | lamp / post | 50.0 mm | 0.12 | 0 |

추가로 단위 테스트에서 확인한 것: 2 mm 판재(바운딩 기준 `thin_wall`), `allowed_overlaps`로 의도한 관통 허용, `single_assembly`에서 따로 선 상자를 `disconnected`(1.377 m)로 보고, 삼각형 하나를 뺀 열린 메시 `non_manifold`(열린 모서리 3), `anchored_parts`로 벽걸이 부품 지지, 원뿔·구는 끝부분 때문에 `thin_wall`이 나지 않음.

## 5. 실전 소품 3종

레시피는 `make_recipes.py`가 고정 시드로 만든 `recipes/*.json`입니다(손으로 고칠 수 있는 JSON). 시간은 Release 플레이어 안에서 `mesh.generate`(`strict: true`, `overwrite: true`)를 5회 실행한 중앙값입니다.

| 소품 | 부품 | 삼각형 | 정점 | .glb 바이트 | 평가 ms | Lint ms | 내보내기 ms | 합계 ms | Lint 결함 | 접촉 쌍 / 접지 부품 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ① 제주 정낭 + 돌담 | 7 | 6,958 | 8,339 | 490,716 | 171.70 | 639.77 | 12.13 | 845.56 | 0 | 8 / 4 |
| ② 실내 테이블 + 벤치 | 13 | 308 | 488 | 38,996 | 2.77 | 4.12 | 5.54 | 15.43 | 0 | 20 / 6 |
| ③ 해안 등대 랜턴 | 19 | 3,580 | 3,750 | 240,660 | 19.63 | 104.87 | 7.62 | 137.49 | 0 | 25 / 1 |

- ① 돌담은 둥근 돌(상자 ∩ 구) 약 40개를 기울여 쌓아 `union`한 뒤 상자와 `intersection`해 바닥과 끝면을 평평하게 잘랐습니다. 정주석 2개에 지름 11 cm 구멍 3개씩, 정낭(지름 9 cm) 3개는 구멍 바닥에 0.5 mm 얹혀 양쪽 기둥과 접촉합니다. Lint 시간의 대부분은 돌담 부품(정점 수천 개)의 두께 프로브와 `MinGap`입니다.
- ② 테이블(모따기 상판, 위로 넓어지는 사각 다리 4, 에이프런 4)과 벤치(상판, 아치를 뚫은 다리판 2, 가로대)는 서로 닿지 않는 두 개의 지면 조립체입니다.
- ③ 탑 기단, 갤러리 데크, 난간 기둥 8, 상단 난간 링, 파라펫, 랜턴 프레임(링 2 + 멀리언 6을 하나로 `union`), 유리(2 cm), 렌즈 받침, 렌즈(발광), 지붕(잘린 원뿔), 환기 기둥, 환기 구. 접지 부품은 탑 하나이고 나머지 18개는 접촉 그래프로 도달합니다. 처음에는 멀리언이 링과 면으로만 닿아 `union` 후에도 별도 솔리드로 남았고, Lint가 이를 부품 내부 `disconnected`(2조각)로 잡았습니다. 멀리언을 링 안으로 2 cm 넣어 고쳤습니다.

### 5.1 임포트·렌더 검증

`.glb` 세 개를 참조하는 새 씬을 Vulkan 검증 레이어를 켜고 처음부터 로드했습니다(1280x720, 소품마다 카메라 1대).

| 소품 | `mesh.lint glb_path` 결함 | 법선 길이 오차 최대 | 접선 길이 오차 최대 | max \|N·T\| | w ≠ ±1 | UV 비유한 | 크기 (m) X×Y×Z | 높이 기대값 | 검증 에러 | GPU ms | 알베도 커버리지 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ① | 0 (7부품) | 4.5e-8 | 4.1e-8 | 4.3e-8 | 0 | 0 | 6.2 × 1.3 × 0.617 | 1.3 | 0 | 1.155 | 57.4% |
| ② | 0 (13부품) | 2.9e-8 | 1.2e-12 | 0 | 0 | 0 | 1.6 × 0.75 × 1.325 | 0.75 | 0 | 1.151 | 77.1% |
| ③ | 0 (19부품) | 3.2e-8 | 3.5e-8 | 3.1e-8 | 0 | 0 | 2.4 × 3.59 × 2.4 | 3.59 | 0 | 3.433 | 51.7% |

- 씬 로드 경고(`scene.inspect` `warnings`): 0건.
- 노멀 AOV: 덮인 픽셀을 8픽셀 간격으로 샘플한 법선 길이 중앙값 1.0 (세 소품 모두).
- 알베도 커버리지는 지면 포함 값입니다.
- 접선 방향: 런타임 테스트 `tests/unit/runtime/test_runtime_mesh_recipe.cpp`에서 MCP로 만든 패널에 +X(빨강)·+Y(초록)로 기운 노멀맵을 입혀 렌더한 G-Buffer 법선이 평면 (0.004, 0.004, 1.0), X 기울임 (0.498, 0.004, 0.867), Y 기울임 (0.004, 0.498, 0.867)로 기대값 (0.5, 0, 0.866)과 일치했습니다. 같은 테스트의 검증 에러는 0건입니다. 처음 구현은 w 부호가 반대였습니다(glTF의 V축이 이미지 아래쪽이므로 B = −dP/dV). 이 테스트로 고쳤습니다.

![제주 정낭 + 돌담](jeju_jeongnang_wall.png)
![테이블 + 벤치](table_bench.png)
![등대 랜턴](lighthouse_lantern.png)

## 6. 테스트

신규 테스트 16개:

- `tests/unit/asset/test_mesh_recipe.cpp` (4): 프리미티브·변환·불리언 치수, 잘못된 입력과 DoS 상한(중첩 5,000단계, 노드·삼각형·부품·바이트 상한), 하드 엣지·접선, GLB 왕복(엔진 로더로 읽어 용접 후 Lint 0건)
- `tests/unit/asset/test_mesh_lint.cpp` (8): 정상 테이블, 주입 결함 5종(1 mm는 2종)과 수정본, 열린 메시·고정 부품·옵션 검증, 소품 레시피 3종 Lint 0건과 GLB 내보내기
- `tests/unit/ai_bridge/test_mesh_tools.cpp` (3): 생성·덮어쓰기 금지·`.glb` 재검사·레시피 파일, `strict` 거부와 Lint 덮어쓰기, 경로 탈출(`..`, junction, 확장자, 외부 URI)·중첩·크기 상한
- `tests/unit/runtime/test_runtime_mesh_recipe.cpp` (1): 라이브 런타임에서 생성 → 적용 → 법선·접선 렌더 → 검증 에러 0건

## 7. 빌드와 전체 테스트

| 항목 | 결과 |
| --- | --- |
| Debug 전체 테스트 | 606 통과 / 0 실패 (2,771.81초, 기존 590 + 신규 16) |
| Release 빌드 | 성공 (`scripts/build.ps1 -Preset windows-msvc-release`) |
| 프로젝트 코드 `/W4 /WX` 경고 | 0건 (Release 로그의 C4xxx 경고 22줄은 모두 기존 fastgltf·quickjs 소스, manifold 0건) |
| Vulkan 검증 에러 | 0건 (§5.1, 런타임 테스트) |

## 8. 한계와 잔여 리스크

- **Debug 속도**: manifold가 Debug에서는 최적화 없이 빌드되어, 소품 레시피 3종 테스트가 Debug에서 약 17초 걸립니다(Release 플레이어에서 돌담 소품 생성 0.85초). Debug 플레이어로 큰 레시피를 만들면 MCP 응답이 느립니다.
- **부유 판정의 근사**: "바로 아래" 지지면은 바운딩 박스 XZ 겹침과 바운딩 높이로 찾습니다. 경사면 위나 바운딩이 겹치지 않는 비스듬한 지지는 `disconnected`로 분류될 수 있습니다(탐지는 되지만 유형이 다를 수 있음).
- **한쪽 다리만 짧은 경우**: 다른 다리로 지지되는 부품의 한 다리가 1 mm 떠 있는 것은 접촉 그래프상 연결되어 있어 결함으로 보고하지 않습니다. 이번 1 mm 기준은 부품(또는 조립체 전체)이 지지면 위에 떠 있는 경우입니다.
- **두께 프로브**: 삼각형 최대 2,048개를 균등 간격으로 샘플합니다. 매우 큰 메시의 작은 얇은 지느러미는 놓칠 수 있습니다. 바운딩 최소 치수 검사는 항상 수행됩니다.
- **접촉 공차**: 0.2 mm보다 작은 간극은 접촉으로 봅니다. 더 작은 간극을 잡으려면 `contact_tolerance`를 낮추면 됩니다.
- **곡면 끼움**: 원형 막대를 원형 구멍에 얹히려면 0.5 mm 정도 겹쳐야 접촉이 안정적입니다(다각형 근사 차이). 1 mm 공차 안이라 결함은 아닙니다.
- **UV**: 박스 투영이라 곡면에서는 투영 축이 바뀌는 곳에 이음새가 생깁니다. 텍스처 아틀라스나 언랩은 하지 않습니다.
- **재질**: 기본 PBR 계수만 씁니다(텍스처 없음). 유리는 불투명 재질로 내보내므로 등대 렌즈는 바깥에서 보이지 않습니다.
- **덮어쓰기와 캐시**: `overwrite: true`로 이미 로드된 `.glb`를 바꾸면 런타임이 캐시한 GPU 메시를 다시 읽는지는 이번에 확인하지 않았습니다.

## 9. 재현

```powershell
python docs/experiments/exp_d_manifold_lint/make_recipes.py
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
python docs/experiments/exp_d_manifold_lint/measure.py build/exp_d_work 5
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```
