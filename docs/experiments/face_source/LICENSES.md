# 무료 얼굴 원본 — 약관 확인과 내려받은 파일

- 확인일: **2026-12-28** (아래 모든 URL 공통)
- 범위(1~7절, 1단계): 약관과 공개 메타데이터만 읽었습니다. 1단계에서는 에셋을 내려받지 않았고, 설치·로그인·약관 동의·계정 생성도 하지 않았습니다.
- 재배포 판정 기준: 이 저장소 `peace03/YunReal`은 **PUBLIC**입니다. 원본이나 변형본을 커밋하면 누구나 받을 수 있는 재배포가 됩니다.
- 법률 자문이 아니라 원문을 읽은 기록입니다.

## 1. 결론

| 순위 | 후보 | 라이선스 | 상업 | 수정 | 공개 GitHub 재배포 | 상태 |
|---|---|---|---|---|---|---|
| 1 | ICT-FaceKit (ICT Face Model Light) | MIT | 가능 | 가능 | 가능(저작권·허가 고지 포함) | **사용 가능** |
| 2 | Google GNM Head v4 | Apache-2.0 | 가능 | 가능 | 가능(라이선스 사본·변경 표시 포함) | **사용 가능** |
| 3 | Blender Studio Human Base Meshes v1.4.1 | CC0(공식 커밋 문구로 확인) | 가능 | 가능 | 가능 | **조건부**: 배포 페이지 원문은 403이라 못 읽음(2.3) |
| 보조 | MakeHuman/MPFB 스킨·치아·속눈썹 팩 | CC0 | 가능 | 가능 | 가능 | **사용 가능**(피부·부속용) |

- MetaHuman은 EULA 원문을 읽지 못해 **미확인이며 후보에서 뺐습니다**(3절).
- **가장 큰 빈틈은 피부 텍스처입니다.** 1·2위에는 사람 피부 색 텍스처가 없고, 3위도 확인하지 못했습니다. 상업 이용과 공개 재배포가 모두 되는 스캔급(8K 이상, 모공 수준) 얼굴 텍스처는 이번 조사에서 찾지 못했습니다. 원본 메시만 바꿔서는 실사 피부가 나오지 않습니다.

순위 이유:

1. **ICT-FaceKit**은 J-4에서 빠졌던 치아·잇몸·혀·속눈썹·눈물막을 모두 갖췄고 OBJ라 블렌더에서 바로 열립니다. 표정도 `eyeBlink_L`처럼 ARKit과 비슷한 이름입니다.
2. **GNM Head**는 더 최신이고 얼굴형을 정하는 성분이 많습니다(253개). 다만 `.npz`라 추출 스크립트가 필요하고 속눈썹 설명이 없습니다.
3. **Human Base Meshes**는 사실적 에셋에 멀티레졸루션 디테일이 있다고 공식 문서에 적힌 유일한 후보라 근접 형태 비교에 가치가 있습니다.

## 2. 후보 상세

### 2.1 ICT-FaceKit (ICT Face Model Light) — 1순위

- 출처: <https://github.com/ICT-VGL/ICT-FaceKit> (커밋 `da5f95a607f5e6b37755b38d3385d7f2853732e5`)
- 라이선스 원문: <https://raw.githubusercontent.com/ICT-VGL/ICT-FaceKit/master/LICENSE>
  - "Copyright (c) 2020 USC Institute for Creative Technologies"
  - "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software"
  - 조건: "The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software."
- 모델 데이터 적용 근거: README에 "ICT-FaceKit is released under the MIT license."라고 적혀 있고, 모델 OBJ가 같은 저장소의 `FaceXModel/`에 있습니다. 데이터에만 붙은 별도 라이선스 파일은 없습니다.
- 용량: 파일 합계 약 417 MB(GitHub 표시 저장소 크기 약 228 MB). OBJ 하나는 약 2.6 MB라 필요한 파일만 받을 수 있습니다.
- 메시: 정점 26,719개, 면 26,384개. 얼굴 영역은 정점 9,409개, 면 9,230개입니다.
- 형태: 신원 성분 100개, 표정 셰이프 53개. 라이트 스테이지 스캔을 주성분으로 만든 통계 모델입니다.

| UV | 텍스처 | 눈 | 치아·잇몸·혀 | 속눈썹 | 눈물막·눈 가림 메시 |
|---|---|---|---|---|---|
| 있음 | **없음**(README 표: Light의 albedo 성분 0) | 있음(공막·홍채) | 있음 | 있음(폴리 스트립) | 있음 |

주의:

- **Full 모델은 쓰지 않습니다.** README에 "will be released under a different USC specific license"라고 적혀 있습니다.
- README는 추가 눈 메시가 언리얼 Digital Human의 "style"을 따랐다고 설명합니다. Epic 파일을 넣었다는 말은 없지만, 언리얼 EULA 에셋 금지 규칙을 엄격히 적용하려면 눈물막·눈 혼합·눈 가림 메시를 빼고 써도 됩니다.
- 실존 인물: 배포물은 여러 스캔의 평균과 주성분이며 특정인의 원본 스캔이 아닙니다. README와 LICENSE에 피촬영자 모델 릴리스 언급은 없습니다(**미확인**). 특정인을 닮게 맞추는 데 쓰지 않습니다.

### 2.2 Google GNM Head v4 — 2순위

- 출처: <https://github.com/google/GNM> (커밋 `69a73d4e70c0daacdb2af9e71cc8e52260868781`)
- 가중치: <https://huggingface.co/google/gnm-v4> (리비전 `8d61589a34a9d2edbaf29a36bf280421f3aab632`). 게이트가 없는 저장소(`gated: false`)라 동의나 토큰이 필요 없습니다.
- 라이선스 원문: <https://raw.githubusercontent.com/google/GNM/main/LICENSE> (Apache-2.0)
  - 가중치 적용 근거는 모델 카드입니다: "This project and model weights are licensed under the Apache License, Version 2.0"
  - 상업 이용: "suitable for both academic research and commercial applications"
- 재배포 조건(Apache-2.0 4절): 라이선스 사본 동봉, 바꾼 파일에 변경 표시, 저작권 고지 유지. 저장소 파일 목록에 `NOTICE`는 없었습니다.
- 용량: `v4_0/gnm_head.npz` 53.8 MB. Body(78.7 MB)와 OpenXR(33.6 MB) 파일은 필요 없습니다.
- 메시: 정점 17,821개. 면 수는 문서에 없어 받은 뒤 셉니다.
- 형태: 신원 성분 253개(머리 170, 눈 3, 치아 80), 표정 성분 383개, 관절 4개.

| UV | 텍스처 | 눈 | 치아·잇몸·혀 | 속눈썹 |
|---|---|---|---|---|
| 있음(UDIM 1001–1007) | **사람 피부 없음**(에지 흐름 확인용 4K만 있음) | 있음(각막 분리) | 있음 | 문서에 언급 없음 |

주의:

- 원본은 Google이 직접 촬영한 스캔과 아티스트 제작 표본입니다. [기술 보고서](https://arxiv.org/html/2607.23687)에서 "consent"를 찾았으나 나오지 않아 피촬영자 동의 조건은 **미확인**입니다. 배포물은 통계 모델입니다.
- 저장소의 `gnm/prediction/.../sample_data`에는 얼굴 사진·영상이 있습니다. 받거나 쓰지 않습니다. 사진 맞춤 기능도 특정인을 닮게 만들 수 있어 쓰지 않습니다.

### 2.3 Blender Studio Human Base Meshes v1.4.1 — 3순위(조건부)

- 배포 파일: <https://download.blender.org/demo/asset-bundles/human-base-meshes/> 의 `human-base-meshes-bundle-v1.4.1.zip`, 50,643,039바이트(약 51 MB), 2026-01-20
- 읽은 공식 원문:
  - Blender 저장소 커밋 <https://projects.blender.org/blender/blender/commit/4c4293010c2e21122b54681cd22556b727efbb11>: "Five bodies and hands from Blender Studio's **CC0 Human Base Meshes bundle**, plus its sculpting head as a sculpt base."
  - 제작 스레드 <https://devtalk.blender.org/t/asset-bundle-base-meshes/21535>: "downloaded via the official Blender website **under a CC0 licence**"
  - CC0 전문 <https://creativecommons.org/publicdomain/zero/1.0/legalcode.en>
- **못 읽은 원문**: 배포 페이지 <https://www.blender.org/download/demo-files/>는 자동 접근에 403(브라우저 확인 화면)을 돌려줬고 우회하지 않았습니다. 같은 커밋의 `SOURCES.md`도 403이었습니다. 검색 결과 요약에는 "v1.4.1, 49 MB, CC0"로 나오지만 2차 자료라 근거로 쓰지 않습니다.
- **2단계 전 조건**: 오너나 PM이 배포 페이지를 브라우저로 열어 v1.4.1의 CC0 표기를 확인합니다. 받은 뒤에는 쓰려는 에셋의 라이선스·작성자 메타데이터도 확인하고, CC0가 아니면 제외합니다.
- 내용([3.6](https://developer.blender.org/docs/release_notes/3.6/asset_bundles/)·[4.0](https://developer.blender.org/docs/release_notes/4.0/asset_bundles/) 릴리스 노트): 쿼드 토폴로지, UV(UDIM 포함), "Multi-resoluton details for realistic assets"(원문 철자), 여러 머리형 셰이프 키가 있는 Generic Head Topology.

| UV | 텍스처 | 눈 | 치아 | 속눈썹 | 폴리곤 |
|---|---|---|---|---|---|
| 있음 | 문서에 언급 없음 | 있음(별도 에셋) | 턱 에셋(Jaw)이 따로 있음. 치아 포함은 미확인 | 문서에 언급 없음 | 문서에 없음(파일을 열어야 확인) |

주의:

- **비슷한 파일과 혼동하지 않습니다.** Blender Studio 강좌의 [`realistic_human_base.blend`](https://studio.blender.org/training/realistic-human-research/use-of-base-meshes/)(14.9 MB)는 CC0가 아니라 **CC-BY**입니다.
- 4.0에서 바뀐 사실적 남성 전신은 "Based on scan data"입니다. 피촬영자 릴리스는 미확인입니다. 머리 에셋이 스캔 기반인지는 문서에 없습니다.

### 2.4 보조: MakeHuman/MPFB CC0 에셋 팩

- 라이선스 원문: <https://static.makehumancommunity.org/about/license.html>, <https://raw.githubusercontent.com/makehumancommunity/mpfb2/HEAD/LICENSE.ASSETS.md> (CC0 1.0 전문)
  - "All core assets are shared under Creative Commons, CC0" / "You do not need to pay anything, include any copyright notices nor give attribution."
- J-4b의 기준 머리가 이미 MPFB2라서 **새 얼굴 형태 후보는 아닙니다**. 부족한 부분을 채우는 용도입니다.

| 팩(파일별 CC0 표기 확인) | 용량 | 쓸 내용 |
|---|---|---|
| [`makehuman_system_assets`](https://static.makehumancommunity.org/assets/assetpacks/makehuman_system_assets.html) | 280.7 MB | 치아 6종, 혀, 속눈썹 4종, 눈썹, 눈, 연령·인종별 피부(젊은 아시아 여성 포함) |
| [`skins01`](https://static.makehumancommunity.org/assets/assetpacks/skins01.html) | 104.2 MB | 여성 피부 |
| [`skins02`](https://static.makehumancommunity.org/assets/assetpacks/skins02.html) | 76.1 MB | 남성 피부 |

- UV가 MakeHuman용이라 다른 후보에 쓰려면 블렌더에서 옮겨 구워야 합니다.
- 피부는 전신 한 장입니다. skins02의 일부는 2048×2048로 확인했고, 얼굴에 쓰이는 면적이 작아 모공 표현은 기대하기 어렵습니다.
- skins 팩은 사용자 제출물이고 원본 사진의 출처는 적혀 있지 않습니다. 배포에 쓸 파일은 개별 출처를 한 번 더 봅니다. 애드온 코드(GPL)는 쓰지 않습니다.

## 3. MetaHuman — 미확인, 후보 제외

| 페이지 | 결과 |
|---|---|
| <https://www.unrealengine.com/eula/unreal> | 403 |
| <https://www.unrealengine.com/eula/mhc> | 403 |
| <https://www.unrealengine.com/eula/content> | 403 |
| <https://www.metahuman.com/license> | 200(이번에는 로그인 이동 없음). 공식 안내와 FAQ이며 **계약 원문은 아님** |

공식 FAQ에서 읽은 내용입니다. FAQ 스스로 자세한 조건은 EULA를 따른다고 적고 있어 최종 근거로 쓰지 않습니다.

| 질문 | FAQ 문구 | 판정 |
|---|---|---|
| (a) 자체 엔진 게임 | "to be used across all engines and creative software, **subject to applicable terms**" / 다른 엔진의 게임에도 로열티 의무 없음 | 허용으로 안내됨. EULA 미확인 |
| (b) AI 도구 편집 | "You can use MetaHuman characters and animation in workflows that incorporate artificial intelligence technology." 단 AI 학습·시험과 데이터베이스 구축·강화는 금지 | 워크플로 사용은 허용으로 안내됨. 세부 경계 미확인 |
| (c) 공개 저장소 | FAQ에서 답을 찾지 못함 | **미확인**. 공개 저장소라 결정적인 항목 |
| (d) 무료 조건 | 연 매출 100만 달러 미만은 무료. 초과 상태에서 언리얼 밖에서 렌더링하면 시트 라이선스 필요 | 안내 확인. EULA 미확인 |

- 다시 검토하려면 오너가 브라우저로 언리얼 EULA의 MetaHuman 조항을 직접 읽고 (c)를 확인해야 합니다. 기존 금지 목록의 "Unreal Engine EULA 캐릭터/릭/DNA"도 함께 풀어야 합니다.
- 언리얼 설치 용량: [공식 사양 페이지](https://dev.epicgames.com/documentation/en-us/unreal-engine/hardware-and-software-specifications-for-unreal-engine)에 디스크 용량이 없어 **미확인**입니다. 이 PC의 설치 프로그램 목록에서 언리얼·Epic 항목은 나오지 않았습니다.

## 4. 오너 승인 필요 (CC-BY)

| 후보 | 근거 | 용량·내용 | 주의 |
|---|---|---|---|
| LeePerrySmith 머리 스캔 | [three.js 동봉 라이선스](https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/models/gltf/LeePerrySmith/LeePerrySmith_License.txt): "Creative Commons Attribution 3.0 Unported License" | 약 2.1 MB, 색·스페큘러·노멀·변위 맵 | **이름이 알려진 실존 인물**. 모델 릴리스 미확인, 원 배포 페이지 404. 얼굴이 그대로 남는 용도에는 부적합 |
| [NumoScan Head scan](https://sketchfab.com/3d-models/head-scan-d9d2b05238cb4d71935f190d4be4224d) | Sketchfab API: CC BY 4.0 | 면 50,778개, 텍스처 1장 | 실존 인물 스캔, 모델 릴리스 언급 없음. 내려받기에 로그인 필요 |
| [Human Materials 1](https://sketchfab.com/3d-models/human-materials-1-cc0-be48a7526b304914b7c9f45c289b2ecf) | 설명은 "CC0", **라이선스 칸은 CC BY 4.0** | 2K 반복 피부 재질(색·AO·거칠기·노멀·변위) | 표기가 서로 달라 엄격한 쪽인 CC BY로 취급. 내려받기에 로그인 필요 |

추천은 셋 다 보류입니다. 1·2위와 CC0 보조 팩으로 먼저 비교할 수 있습니다.

## 5. 제외

| 항목 | 이유 |
|---|---|
| Digital Reality Lab 무료 머리 샘플(16K PBR, 870 MB 등) | 품질은 가장 유망하나 [공식 FAQ](https://www.digitalrealitylab.com/faq/)가 "personal and commercial use with credit, **without resale or redistribution of the files**"로 제한. 공개 저장소에 올릴 수 없음 |
| 같은 회사의 [Sketchfab "Marcus"](https://sketchfab.com/3d-models/marcus-free-3d-head-sample-model-scan-1aef740047ba4214998f068355a5f034) | 표기는 CC BY 4.0이지만 위 FAQ의 재배포 금지와 충돌. 서면 확인 전에는 제외 |
| [3D Scan Store 무료 머리](https://www.3dscanstore.com/blog/Free-3D-Head-Model)(8K, 1.9 GB) | "Personal use only" |
| [Microsoft Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox) | [MIT](https://raw.githubusercontent.com/microsoft/Microsoft-Rocketbox/master/LICENSE.md)라 조건은 통과. README가 "relatively low-poly"라고 설명해 실사 근접 목적에 맞지 않음. 저장소 약 4.1 GB |
| [Meta MHR](https://github.com/facebookresearch/MHR) | Apache-2.0. 이미 쓰고 있고 눈·입이 뚫려 있지 않아 [J-4에서 얼굴 분석이 실패](../phase_j4/IMPOSSIBLE.md) |
| [Poly Haven](https://polyhaven.com/license), [ambientCG](https://docs.ambientcg.com/license/) | 둘 다 CC0. ambientCG에서 "skin" 검색 결과는 가죽 1건뿐. Poly Haven은 라이선스만 확인했고 사람 피부 에셋 유무는 조사하지 않음 |
| Sketchfab CC0 머리 스캔 | "head scan", "human face", "realistic head"로 CC0 검색한 결과는 조각상·유물 등으로, 쓸 만한 실제 사람 머리가 없었음 |
| aitextured.com 피부 텍스처 | 검색 결과로만 봤고 약관 원문을 읽지 않음(**미확인**) |

기존 금지 목록(Hunyuan3D, SAFE-Hair, NeDO, humanoit 계열 언리얼 릭 등)은 그대로 제외이며 다시 조사하지 않았습니다.

## 6. 블렌더

- **설치되어 있습니다.** Blender 5.2.2 LTS (빌드 2026-09-15, 해시 `d13f752e3b9c`)
- 경로: `C:\Program Files\Blender Foundation\Blender 5.2\blender.exe` (폴더 약 914 MB, PATH에는 없음)
- `--background --version`이 창 없이 실행되는 것을 확인했습니다. 추가 설치는 필요 없습니다.

## 7. 2단계 제안

1. ICT-FaceKit 중립 메시와 GNM Head 중립 메시를 같은 카메라·조명·피부 재질로 렌더해 형태만 비교합니다. Human Base Meshes는 2.3의 CC0 표기를 확인한 뒤 추가합니다.
2. 최소 다운로드는 ICT의 필요한 OBJ(개당 약 2.6 MB)와 GNM `gnm_head.npz`(53.8 MB)입니다. 원본은 저장소 밖에 두고 SHA-256을 기록합니다.
3. 이긴 메시에 CC0 피부를 옮겨 굽고 절차적 모공을 더해 피부를 따로 판정합니다. 여기서 막히면 스캔급 텍스처를 어떻게 구할지 오너 결정이 필요합니다.
4. 채택한 원본을 저장소에 넣을 때 `THIRD_PARTY_LICENSES.md`에 고지를 추가합니다. 이번에는 넣은 에셋이 없어 고치지 않았습니다.

## 8. 2단계에서 내려받은 파일 (2026-12-28)

모두 로그인·약관 동의·토큰 없이 받았습니다. 원본은 `%LOCALAPPDATA%\YunReal\face_source\`에만 있고 **저장소에는 넣지 않았습니다**.

| 파일 | 크기(B) | SHA-256 | 라이선스 | 렌더에 사용 |
|---|---|---|---|---|
| `ict/LICENSE` | 1096 | `b20a78d8fc51657e14f3e00c8abb538d786ad00aa63210328c22565e583167e1` | MIT | 고지 |
| `ict/README.md` | 15029 | `614116987854431bbdadbf7772f7352edeeca55580f62021dccb78aaf76febf6` | MIT | 참고 |
| `gnm/LICENSE` | 12823 | `ba12fffb7f905c67daa3e0d9656e8638d3a0d0eee70862ec17da7db429be19f0` | Apache-2.0 | 고지 |
| `gnm/gnm_head.npz` | 53838789 | `89bfb586614cf9baf7afbbe552877d6e96ea9d1877117fb8d01ebca0b0a2fc44` | Apache-2.0 | 사용 |
| `gnm/identity_decoder_model.npz` | 1232418 | `8fea40438bcf168a4e921964900576f45b480fad5bb7bd73601aab6f7b2ea309` | Apache-2.0 | 사용(모델 가중치, 커밋 금지) |
| `gnm/head_sparse_68.txt` | 2293 | `d8b6066a87ca37c48bcf4d0834542db841709b65cb983e873fa1e441a22219d0` | Apache-2.0 | 사용 |
| `gnm/semantic_sampler.py.txt` | 27443 | `57e960ea75722f9be201f29c9d1c4d6eda02dd22d81388c74cdd76d8a7f1b064` | Apache-2.0 | 읽기만, 실행 안 함 |
| `gnm/gnm_numpy.py.txt` | 58211 | `b6c8a244313b2faa03148d4bcdec31954b36b3cf7fd83ed8dd7e19cf19b4bcdf` | Apache-2.0 | 읽기만, 실행 안 함 |
| `gnm/checksums.sha256` | 244 | `5f37f5b2cb510ac2ac1d59df78c61e1de4684ef9573a0fe456580bba041ad297` | Apache-2.0 | 대조용 |
| `mpfb/repo/LICENSE.md` | 3188 | `5cefb60680cb9efd4550a2e65d719021cfbec9dad3658481d11d48ae863ce04d` | - | 고지 |
| `mpfb/repo/LICENSE.ASSETS.md` | 6962 | `f6089cba01cb570a24712b41ab8a586ccd3cc5ef53dc266ca50b95c288956d2c` | - | 고지 |
| `mpfb/repo/base.obj` | 1749303 | `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c` | CC0 | 사용 |
| `mpfb/makehuman_system_assets_cc0.zip` | 280737770 | `b542127a8e25547c7c29c19f2d1d2adb9a664c80396ecd694095dbc8028a0107` | CC0 | 목록만 확인, 미사용 |
| `mpfb/skins01_cc0.zip` | 104227958 | `7495ab99287053bd19ff1636114e64b608994d9f7437fea6cc75ea387f96dba9` | CC0 | 목록만 확인, 미사용 |

파일이 많은 폴더는 묶음 해시로 적습니다. 각 폴더의 상위(`face_source`)에서 `find <폴더> -type f | LC_ALL=C sort | xargs -d '\n' sha256sum | sha256sum`으로 계산했습니다.

| 폴더 | 파일 수 | 크기(B) | 묶음 SHA-256 | 라이선스 |
|---|---|---|---|---|
| `ict/FaceXModel` | 160 | 404773303 | `ad73832af39a6c9a97c26616f13459472aa6505cf5528320995bd24df8fd916c` | MIT |
| `mpfb/repo/targets` | 303 | 1706572 | `f12c2c4f786ac3815201c41243e23537926280b2edd846c65c53c1f9d5b22e1c` | CC0 |

- ICT 출처: `ICT-VGL/ICT-FaceKit` 커밋 `da5f95a607f5e6b37755b38d3385d7f2853732e5`.
- GNM 출처: Hugging Face `google/gnm-v4` 리비전 `8d61589a34a9d2edbaf29a36bf280421f3aab632`(게이트 없음), GitHub 커밋 `69a73d4e70c0daacdb2af9e71cc8e52260868781`. `gnm_head.npz`의 해시는 공식 `checksums.sha256`과 일치합니다.
- MPFB 출처: `makehumancommunity/mpfb2` 커밋 `232321450cb8f1090efb30dd70465c6749dc94d6`. `LICENSE.ASSETS.md` 원문이 "The base mesh and proxies", "Targets and modifiers", "Textures"를 CC0 1.0 Universal로 명시해 **메시까지 CC0임을 확인**했습니다.
- **ICT 후보는 순수 MIT 결과물이 아닙니다.** 얼굴형을 GNM의 동아시아 여성 평균에 맞췄기 때문에, 이 형태를 채택하면 Apache-2.0 고지도 함께 넣는 것이 안전합니다.
- 렌더의 피부·눈·머리카락 무늬는 전부 절차적 노드이며 외부 텍스처를 쓰지 않았습니다.

## 9. v2 추가 확인 (2026-12-29)

**새로 내려받아 쓴 에셋은 없습니다.** v2의 피부·머리·눈·속눈썹은 직접 만든 절차적 결과이고, 형태는 GNM Head v4(Apache-2.0)에서 나왔습니다.

| 후보 | 확인 내용 | 판정 |
|---|---|---|
| [3dtextures.me](https://3dtextures.me/about/) 피부 재질 | 원문: "All textures on this site are licensed as CC0", "You can redistribute them" | 라이선스는 통과. 얼굴 스캔이 아닌 일반 반복 재질이라 쓰지 않음 |
| [ShareTextures](https://www.sharetextures.com/p/license) | 원문: "custom CC0-based license", "No asset redistribution on other websites, in plugins, or as part of collections without our written permission" | **제외**. 이름은 CC0지만 재배포 제한 |
| [Ten24 무료 여성 머리 스캔](https://www.cgchannel.com/2023/09/download-ten24s-free-hi-res-3d-scan-of-a-female-human-head/) | 검색 결과에 비상업용으로 안내됨. 원문은 읽지 않음 | 제외 |
| [TextureCan 얼굴 피부](https://www.texturecan.com/details/574/) | 페이지가 406으로 열리지 않음. 우회하지 않음 | 미확인, 쓰지 않음 |
| MakeHuman CC0 스킨 팩(이미 받은 것) | 열어 보니 전신 2048 색 맵뿐이고 노멀·변위 맵이 없음 | 얼굴 해상도가 부족해 쓰지 않음 |

저장소에 넣은 것은 직접 만든 `maps_v2/skin_micro_normal.png`와 `maps_v2/lash_cards.png`뿐입니다. GNM UV에 구운 4096 맵과 GNM 형태가 든 `v2_parts.glb`는 크기 때문에 `%LOCALAPPDATA%\YunReal\face_source\`에만 두었습니다. 이 둘을 배포할 때는 Apache-2.0 고지와 변경 표시가 필요합니다.

| 로컬 산출물 | SHA-256 |
|---|---|
| `v2_maps/lash_cards.png` | `401f4515bec73a9afca1120a6e71f560eb41113d1751601c1267927178003b90` |
| `v2_maps/skin_albedo.png` | `f32bff888f7525376faae744967ee63677df4ca81db30b7ff41e6cdc440c0426` |
| `v2_maps/skin_micro_normal.png` | `8911836d2eacf0c4634c392b3de58c815e4032c26ceb68b36d1da1a793800a4f` |
| `v2_maps/skin_normal.png` | `8c7683fbb87bc8740fbe6cc8ff6f62618d2a9d61f6abe5e8379ad1f3150e94e3` |
| `v2_maps/skin_rsc.png` | `ae59dddbea636fe9ed1a2f2f2d6d79caa402da7a4680371ec531857fe95393eb` |
| `v2_maps/skin_zones.png` | `748df5c6d19ba792aeabf14af233e8a0e77b9bb52787fc3fd26a393a1e1b51de` |
| `v2_parts.glb` | `cbc0dc55014d4bc01b3dee505e5cd0d9b105e36f276a707127d0a283022188c2` |

## 10. v3: GNM Head Prediction과 AnyHair (2026-12-29)

원문(LICENSE, README, 모델 카드, 매니페스트)을 읽고 정리했습니다. 로그인·약관 동의·토큰이 필요한 것은 없었고, 비상업 조건도 나오지 않았습니다.

| 항목 | 원문에서 확인한 것 | 판정 |
|---|---|---|
| [GNM Head Prediction](https://github.com/google/GNM) 코드, 커밋 `69a73d4e70c0daacdb2af9e71cc8e52260868781` | Apache-2.0. LICENSE 안에 혀 메시(Salvador Medina)의 MIT 고지가 함께 있음 | 사용 가능. 배포 시 두 고지 모두 필요 |
| 가중치 [gmr-v4](https://huggingface.co/google/gmr-v4), [glr-v4](https://huggingface.co/google/glr-v4) | 모델 카드 Apache-2.0, 게이트 없음 | 사용 가능. **커밋 금지** |
| 학습 데이터 | README: "consented and synthetic data only" | 제작사 설명이며 독립적으로 검증할 수 없음 |
| 백본 TIPSv2 | 소프트웨어 Apache-2.0, 그 밖의 자료 CC-BY 4.0 | 사용 가능. 배포 시 출처 표시 |
| 파이썬 의존성(ai-edge-litert, jax, optax, chex, opencv, mitsuba 등) | Apache-2.0 / MIT / BSD | 통과. 로컬 도구로만 쓰고 배포하지 않음 |
| [AnyHair](https://github.com/baitouwuya/any-hair) v1.4.3, 커밋 `cfd680dd1da5a62a3569797bcbf784ca81d98ef0` | README·매니페스트·pyproject 모두 Apache-2.0. 필수 의존성은 numpy뿐 | 사용 가능. 아래 주의 참고 |
| AnyHair 가중치 | **없음**. 기하 알고리즘만으로 가닥을 만듦. 선택 기능인 ONNX "neural flow"는 배포되지 않으며 쓰지 않음 | 해당 없음 |
| AnyHair 예제 머리 메시 27개 | 작성자·라이선스 표기가 없음 | **쓰지 않음**. 1개로 빌드 검증만 했고 결과물에는 들어가지 않음 |

**AnyHair LICENSE 주의**: 파일 문구가 Apache-2.0 표준문과 조금 다릅니다(4(d)의 NOTICE 문단, 6·7·9조). GitHub도 자동으로 Apache-2.0이라고 판정하지 않습니다. 권리를 주는 2조와 3조는 표준문과 같아 Apache-2.0으로 봤습니다. 제품에 넣기 전에 제작자에게 확인하는 편이 안전합니다. 법률 검토는 아닙니다.

| 로컬 파일(`%LOCALAPPDATA%\YunReal\face_source\`) | 크기(B) | SHA-256 |
|---|---|---|
| `gnm_prediction/gmr/model.tflite` | 1872660656 | `6ad55f8ce0404940b7ac1da758ec7a663f7b433de20f6d3146c41506ddf7e877` |
| `gnm_prediction/glr/model.tflite` | 1587717808 | `78a9d416fa61f290d0c1a22be8a60626e0b6ce4befab048b8f8ba0e5039459cc` |
| `gnm_prediction/glr_small/model.tflite` | 33359088 | `3bc19356b095dd4973e9781c771eb0838787f7dc5c3e1544b56c7670d01cb174` |
| `anyhair/src/LICENSE` | - | `9baf1e4d186096d8bb4e4b45391d883c403dd07b93e3f3e68129021b71136a1b` |

모델 세 개의 해시는 제작사의 `checksums.sha256`과 일치합니다.

## 11. v4 헤어 에셋 조사 (2026-12-29)

**v4에 새로 쓴 외부 에셋은 없습니다.** 머리 덩어리는 직접 만들었고 가닥은 AnyHair로 뽑았습니다.

| 후보 | 확인 내용 | 판정 |
|---|---|---|
| MakeHuman `bob01`, `bob02`(이미 받은 CC0 팩) | 파일 머리말 원문: "explicitly released as CC0 in september 2020" | 라이선스 통과. 미리보기에서 두꺼운 판 모양의 단순한 머리라 직접 만든 덩어리보다 나을 것이 없어 쓰지 않음 |
| [HairCS](https://huggingface.co/datasets/HairCS2027/HairCS) 가닥 5만 3천 벌 | 원문: "CC BY-NC 4.0. Non-commercial use only." | **제외**(비상업) |
| [Hair20K / USC-HairSalon](https://zhouyisjtu.github.io/project_hair/hair20k.html) | 검색 결과에 비상업 연구용으로 나옴. 원문은 열지 않음 | 제외 |
| [DiffLocks](https://difflocks.is.tue.mpg.de/index.html) | 검색 결과에 가입 후 다운로드, 상업 이용은 별도 문의로 나옴. 가입하지 않음 | 제외(게이트) |
| [Cem Yuksel HAIR 파일](https://cemyuksel.com/research/hairmodels/) | 검색 결과에 개인·연구용으로 나옴. 상업 이용 허가를 찾지 못함 | 제외 |

CC-BY처럼 출처 표시만 하면 되는 단발 가닥 에셋은 이번 검색에서 찾지 못했습니다. 검색은 세 번이었으므로 전수 조사는 아닙니다.

## 12. v5 얼굴 정렬 도구와 ID 유사도 가중치 (2026-12-29)

| 항목 | 확인 내용 | 판정 |
|---|---|---|
| MediaPipe 패키지 1.5.0 | Apache-2.0 | 사용. 로컬 도구로만 쓰고 배포하지 않음 |
| MediaPipe FaceLandmarker 모델(float16 `.task`, 3,758,596 B, SHA-256 `64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff`) | Apache-2.0, 게이트 없음 | 사용. 기준점 검출만 함. 커밋하지 않음 |
| InsightFace ArcFace 사전학습 가중치 | 비상업 연구용 | **제외**(작업 지시로도 금지) |
| OpenCV SFace 가중치 | 가중치 표기는 Apache-2.0. 그러나 학습 자료가 CASIA-WebFace, VGGFace2, MS-Celeb-1M이고 원저자 저장소에 라이선스 파일이 없음 | **쓰지 않음**. 상업 이용 허용이 명확하지 않음 |
| dlib 얼굴 인식 ResNet | 퍼블릭 도메인 표기. 그러나 학습 자료가 FaceScrub, VGG와 웹 수집 사진임 | **쓰지 않음**. 같은 이유 |

상업 이용이 분명한 얼굴 인식 가중치를 찾지 못해 ID 손실 없이 진행했습니다. 법률 검토는 아닙니다.

v5의 머리카락, 눈, 피부 재질, 조명은 모두 직접 만든 스크립트이며 새로 받은 에셋은 없습니다.

## 13. v6 (2026-12-29)

새로 받은 에셋, 가중치, 패키지는 없습니다. 랜드마크 검출은 12절의 MediaPipe를 그대로 씁니다. 참조 시트는 오너가 준 AI 생성 이미지이며 로컬 전용입니다.

## 14. v7 (2026-12-29)

새로 받은 에셋, 가중치, 패키지는 없습니다. 조형, 재질, 머리카락은 모두 직접 만든 스크립트입니다.

## 15. v8 (2026-12-30)

새로 받은 에셋, 가중치, 패키지는 없습니다. 메이크업 마스크와 속눈썹도 직접 만든 스크립트(`makeup.py`)로 생성합니다.

## 16. v9 법선 추정과 정점 최적화 (2026-12-30)

| 항목 | 확인 내용 | 판정 |
|---|---|---|
| DAViD 법선 모델(Microsoft, ICCV 2025) ViT-L/16 384, `normal-model-vitl16_384.onnx`, 1,377,959,705 B, SHA-256 `759cdfe092befb0ef3358caa346b581e03d454906c57c21d657022db99e461d3` | 코드와 가중치 모두 MIT. 게이트와 약관 동의 없음. 학습 자료는 합성 인물(SynthHuman, CDLA-2.0). 모델 카드에 "Pretrained backbone: True"라고만 있어 백본의 사전학습 자료까지는 추적하지 못함 | 사용. 로컬 CPU 실행만 하고 가중치는 커밋하지 않으며 작업 뒤 삭제. 배포물에 넣지 않음 |
| onnxruntime | MIT | 사용(로컬 도구) |
| nvdiffrast(미분 렌더러) | 라이선스 3.3절이 비상업(연구·평가) 용도로 제한 | **제외**. 미분 렌더러 없이 numpy·scipy 희소 가우스-뉴턴으로 직접 구현 |

솔버(`gnm_vertex_fit.py`), 윤곽 스냅(`contour_snap.py`), 정밀 변위(`normal_detail.py`)와 검사 도구는 모두 직접 만든 스크립트입니다. 법률 검토는 아닙니다.

## 17. v10 (2026-12-30)

새로 받은 에셋, 가중치, 패키지는 없습니다. 메시 정리 도구(`gnm_mend.py`, `untangle.py`)는 직접 만든 스크립트이며, 교차 검사는 블렌더에 들어 있는 BVH를 씁니다.

## 18. v11 (2026-12-30)

새로 받은 에셋, 가중치, 패키지는 없습니다. 새 형상·화장 레이어는 직접 만든 스크립트의 옵션입니다.

## 19. v12~v16 유사도 지표 (2026-12-30)

모두 게이트와 약관 동의 없이 받았고 로컬에서만 실행했습니다. 가중치는 커밋하지 않고 작업 뒤 삭제합니다. 결과 에셋에는 들어가지 않습니다.

| 항목 | 확인 내용 | 판정 |
|---|---|---|
| FLIP(`flip-evaluator` 1.7, NVIDIA) | BSD-3-Clause. 학습 가중치 없음 | 사용(로컬 측정) |
| DINOv2-small(`facebook/dinov2-small`), ONNX 변환본 `onnx-community/dinov2-small` rev `8b1f705a3a7f6f062f6bdd21986c1583d3ef105d`, `model.onnx` 88,532,934 B, SHA-256 `f22797eabf810a75e41de68d378541ebea372122b25c4ce3ef25ff618250c20a` | Apache-2.0 | 사용(로컬 측정) |
| MediaPipe `selfie_multiclass_256x256` 16,371,837 B, SHA-256 `c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0` | Apache-2.0 | 사용(머리카락과 얼굴 영역) |
| MediaPipe Face Landmarker | Apache-2.0. 앞 버전에서 이미 사용 | 사용(랜드마크) |
| onnxruntime 1.32 | MIT | 사용(로컬 도구) |
| opencv-contrib-python 5.1 | Apache-2.0 | 사용(로컬 도구) |

LPIPS와 ArcFace 계열은 쓰지 않았습니다. 머리와 화장의 새 옵션은 모두 직접 만든 스크립트입니다. 법률 검토는 아닙니다.
