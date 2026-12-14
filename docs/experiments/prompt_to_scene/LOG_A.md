# 경로 A 로그: 기존 AI 브리지·MCP로 직접 조립

헌장: [`CHARTER.md`](CHARTER.md). 장면 데이터·도구: [`scene_a/`](scene_a/).

## 결론 (한 줄)

걸어 다닐 수 있고, 빠르고(1080p 약 7 ms/프레임), 검증 오류 없는 해 질 녘 숲속 오두막 장면을 사람 손 없이 수십 분 만에 만들었다.
하지만 결과는 **로우폴리 양식화 장면**이고 사실감 기준 (d)에는 크게 못 미친다(6/14점). 실사에 막히는 이유는
엔진 렌더러가 아니라 **에셋 원천**(잎·바늘·유기체 메시, 사진 수준 텍스처를 만드는 수단이 경로 A에 없음)이다 → [`IMPOSSIBLE.md`](IMPOSSIBLE.md).

## 기준 충족 여부

| 기준 | 판정 | 근거 |
| --- | --- | --- |
| (a) 무인·시간 | **충족** | 사람 개입 0건. 첫 시각 기록 17:14, 처음부터 재생성 검증 17:32, 문서 포함 약 45분(릴리스 빌드는 ccache 적중으로 수 분). 처음부터 재생성은 에셋 스크립트 약 14초 + MCP 4.4초 |
| (b) 걸어 다님 | **부분 충족** | 헤드리스 `sim.step`(자동 걷기 prop)으로 이동·충돌 확인: 오두막 쪽으로 걸으면 벽(중심에서 약 2.5 m)에서 막혀 벽을 따라 미끄러짐(5초 이동 3 m, 기대 11 m). 나무 쪽은 캡슐에 걸려 경로가 꺾이고 5초 이동 7.9 m. 지형 위 높이 추종 정상. **창 모드 WASD는 미확인**(아래 "하지 않은 것") |
| (c) 60 FPS 초과 | **충족(헤드리스 기준)** | 1920×1080, 릴리스, `--no-validation`. 60/960프레임 벽시계 차 ÷ 900 = **6.96 / 7.06 ms**(≈142 FPS, 두 번 측정). GPU 평균 4.2~4.6 ms. MCP `render.profile_frame` 300프레임: p50 5.6 ms, p95 12.8 ms, 최대 17.5 ms, 16.6 ms 초과 1회. 창 모드(프레젠트 포함) FPS는 미측정 |
| (d) 사실감 | **미충족 (6/14, 사진 착각 아니오)** | 아래 채점표, 비교 이미지 [`shots/a_compare_concept_vs_result.jpg`](shots/a_compare_concept_vs_result.jpg) |
| (e) 검증 오류 0 | **충족** | 검증 레이어를 **실제로 로드한** 상태(로더 로그로 확인)에서 1080p 240프레임 헤드리스 `validation_errors: 0`, `Validation Error`/`VUID` 0줄. MCP 전체 재생성 세션도 0줄. 단, 기본 환경에서는 레이어가 꺼져 있었다(막힌 곳 1) |

측정 시각 GPU 상태: 다른 작업이 같은 GPU를 쓰는 중이었고, 보고된 VRAM 사용량(8018 MB)은 장치 전체 값이다.

### (d) 사실감 채점 (시안 대비, 에이전트 채점, 오너 재검토 대상)

| 항목 | 점수 | 메모 |
| --- | --- | --- |
| 1. 구도·실루엣 | 1 | 오른쪽 오두막, 왼쪽 호수, 뒤 산, 굴뚝 연기까지 대응. 산이 각진 다면체, 오두막 비례가 단순 |
| 2. 재질 디테일 | 1 | 판자 결·자갈·지붕 이음매는 보이나 절차 노이즈 티가 남. 이끼·얼룩·풍화 없음 |
| 3. 식생 | 0 | 원뿔을 쌓은 나무, 별 모양 고사리, 공 모양 덤불. 잎·바늘·알파 카드가 없어 실사와 가장 먼 항목 |
| 4. 조명 | 1 | 낮은 해의 역광·주황 노을·빛기둥은 맞음. 하늘이 시안보다 파랗고 분홍 기운 약함, 식생에 산란광 없음 |
| 5. 대기 | 1 | 볼류메트릭 빛기둥, 연기 VFX 있음. 원경 산의 푸른 안개(공기 원근)는 약함 |
| 6. 접지 | 1 | 그림자·AO 정상. 현관 디딤판이 떠 보임, 굴뚝이 길게 튀어나옴 |
| 7. 무결함 | 1 | 깜박임 없음, 반복 타일 거의 안 보임. 다면체 지형, 떠 있는 디딤판 |
| **합계** | **6/14** | 기준 12점 이상 + 사진 착각 "예" → **미충족** |

## 스크린샷

- 시안 대비: [`shots/a_compare_concept_vs_result.jpg`](shots/a_compare_concept_vs_result.jpg)
- 최종(1920×1080): 플레이어 시작 시점 [`shots/a_final_player_1080p.jpg`](shots/a_final_player_1080p.jpg), 시안 구도 [`shots/a_final_close_1080p.jpg`](shots/a_final_close_1080p.jpg), 전경 [`shots/a_final_overview_1080p.jpg`](shots/a_final_overview_1080p.jpg)
- 반복 과정 6컷: [`shots/a_iterations.jpg`](shots/a_iterations.jpg)

## 에이전트 루프 (생성 → 캡처 → 비판 → 수정)

| 반복 | 비판 | 수정 |
| --- | --- | --- |
| it01 | 거의 검은 화면, 나무가 원반 모양, 시점 방향 틀림 | 원뿔 겹침 레시피, 노출 범위, 시점 yaw |
| it02 | 자동 노출이 노을을 대낮처럼 밝힘, 안개 과다, 고사리 하얗게 반사 | 자동 노출 끄고 수동 노출, 안개 축소 |
| it03 | 태양 방위 4개 비교 → 방위 180이 시안처럼 역광 | `cine_golden_hour` + 고도 5°, 방위 180 고정 |
| it04 | 산이 512 m 지형 끝에 붙어 벽처럼 보임 | 지형을 2 m 간격 2 km로 확장, 호수 반경 200 m, 산은 호수 건너편 |
| it05 | 산 경사가 급해 밝은 바위색, 근경 나무 밑면이 평평 | 산 경사 완화, 바위 임계·색 조정, 원뿔을 지면 가까이부터 |
| it06 | 근경 나무가 호수 시야를 막음 | 오두막 왼쪽 시야 통로(나무 배제 영역), 근경 나무 축소 |

각 캡처는 MCP 세션 하나에 3~6초(씬 로드 0.2초, 캡처 1~2초). GPU는 회당 수 초만 썼다.

## 재현 방법 (사람 손 없이)

```powershell
python docs/experiments/prompt_to_scene/scene_a/tools/gen_assets.py          # 하이트맵·스플랫·마스크·텍스처·레시피·씬 JSON
. .\scripts\vulkan_env.ps1; $env:VK_ADD_LAYER_PATH = "$env:VULKAN_SDK\Bin"   # 검증 레이어를 실제로 켜려면 필요
python docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/prompt_to_scene/scene_a/steps/build_all.json
# → meshes/*.glb(mesh.generate), materials/*.yun.mat.json(material.write), forest_cabin_final.yun.scene.json(scene.save), out/rebuild/lit.png
```

빌드는 `scripts/build.ps1 -Preset windows-msvc-release`. 생성물은 `scene_a/.gitignore`로 저장소에서 뺐다. 같은 입력이면 결과 이미지가 같다(재생성 전후 평균 픽셀값 일치).

## 사람이 손댄 지점

- 없음. 시안 이미지 선택·내려받기, 프롬프트 문장, 성공 기준 수치도 에이전트가 정했다(오너가 정한 것은 작업 지시서의 장면 주제·기준 항목뿐).
- 주의: 채점(d)은 에이전트 자기 채점이라 후하게 기울 수 있다. 오너 재검토 필요.

## 하지 않은 것

- **창 모드 WASD·창 모드 FPS**: `--bg-input` 창을 새로 띄우면 포커스를 가져가고 스크립트가 마우스를 잠가(`setMouseLocked`) 같은 PC에서 진행 중인 실플레이 녹화를 방해할 수 있어 하지 않았다. 키 입력은 헤드리스와 같은 `moveCharacter` 경로를 탄다.
- 엔진 소스 수정: 없음.

## 막힌 곳 (다음 개선 후보, 우선순위 순)

1. **검증 레이어가 조용히 꺼짐**: 사용자 폴더 Vulkan SDK(`%LOCALAPPDATA%\YunReal\VulkanSDK`)는 로더에 등록되지 않는데 `scripts/vulkan_env.ps1`이 `VK_ADD_LAYER_PATH`를 설정하지 않는다. vk-bootstrap `request_validation_layers`는 레이어가 없으면 그냥 넘어가므로 `validation_errors: 0`이 **거짓 음성**이 된다. 측정 환경 전체에 영향(다른 작업의 "검증 오류 0" 주장도 재확인 필요). 후보: `vulkan_env.ps1`에서 SDK `Bin`을 레이어 경로로 추가, 검증을 요청했는데 레이어가 없으면 경고 로그.
2. **에셋 원천 부재**: 텍스처·하이트맵·스플랫을 만드는 MCP 도구가 없어 Python(numpy)으로 생성. `mesh.generate`는 CSG 하드서페이스 전용이라 잎·바늘·알파 카드·유기체를 못 만든다 → 사실감의 결정적 한계([`IMPOSSIBLE.md`](IMPOSSIBLE.md)).
3. **식생 인스턴스에 충돌체 없음**: `FoliageField`로 뿌린 나무는 통과된다. 근경 나무 70그루를 `placements`로 명시 배치하고 같은 위치에 캡슐 충돌 엔티티를 따로 둬 우회.
4. **`MeshRenderer`는 재질 하나만 덮어씀**(부품별 덮어쓰기는 `FoliageSpecies.part_materials`만): 오두막을 재질별 glb 3개(벽·지붕·장식)로 나눠 우회.
5. **문서·구현 불일치**: 문서의 `scene.inspect`는 `entity_id`를 받는다고 하지만 구현은 `query`만 받아 파싱 오류. `sim.step` 결과의 `diffs`로 대체.
6. **`scene.save` 응답에 절대 경로**(사용자 홈 경로 포함)가 들어간다. 에이전트 로그를 그대로 커밋하면 개인정보가 샌다.
7. **포커스를 뺏지 않는 창 실행 옵션 없음**: 창 모드 키 입력·FPS 자동 검증을 다른 작업과 동시에 할 수 없다.
8. 단일 지형 2 km 한계: 원경 산을 멀리 두려면 하이트맵 간격을 2 m로 키워야 했다(근경 해상도와 맞바꿈).

## B·C 인계 메모

**재사용할 장면 뼈대** (`scene_a/tools/gen_assets.py`의 `build_scene`): 플레이어(`Camera` + `CharacterController` + `scripts/fp_walker.ts`), 태양 + `SkyAtmosphere`(dynamic_sky, 구름) + `PostProcessVolume`, 2 km `Terrain`(4층: 숲바닥·자갈·바위·진흙, 스플랫·매크로·안티타일링·BC 압축) + `FoliageField`(나무 마스크 R, 하층 마스크 G), 호수 `WaterSurface`(bounds_xz), 오두막 3분할 엔티티(메시 충돌), 굴뚝 연기 `VfxEffect`, 근경 나무 충돌 캡슐. 경로 B·C는 **메시·텍스처만 교체**하면 된다: `FoliageSpecies.mesh`, `Terrain.layers[*]`, `cabin_*` 엔티티의 `MeshRenderer`.

**명령**: `gen_assets.py`(결정론, 시드 고정) → `mcp_run.py steps/build_all.json`. 반복 루프는 `steps/s0*.json` 형식(씬 로드 → 룩 프리셋 → 캡처)을 복사해 쓴다. 성능은 헤드리스 60/960프레임 차분 + `render.profile_frame` 300프레임.

**함정**:
- Git Bash에서 플레이어를 직접 실행하면 DLL 로드 실패 → PowerShell에서 `scripts/vulkan_env.ps1`을 dot-source한 뒤 실행.
- 검증 레이어를 켜려면 `VK_ADD_LAYER_PATH=$env:VULKAN_SDK\Bin`(막힌 곳 1).
- 자동 노출은 노을을 대낮으로 만든다 → `auto_exposure_enabled: false`, `exposure_ev` 약 1.0.
- `scene.apply_look_preset`의 `sun_azimuth_deg` 180 = 태양이 −Z 쪽(이 장면에서 시안 같은 역광). yaw 0 = −Z를 봄, +yaw = 왼쪽으로 회전.
- 스크립트가 `onInit`에서 읽은 시점을 계속 쓰므로, 로드 후 `scene.patch`로 플레이어 회전을 바꿔도 되돌아간다 → 시험용 씬 파일을 따로 만들어 로드.
- `mesh.generate` Lint의 `disconnected`/`floating`은 의도한 분리 부품(교각·연통)에서도 뜬다. `strict: false`면 그대로 출력된다.
- 창 모드 검증은 포커스·마우스 잠금 때문에 다른 GPU 작업과 동시에 하지 말 것.
