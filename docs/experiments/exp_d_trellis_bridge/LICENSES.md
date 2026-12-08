# TRELLIS / TRELLIS.2 의존 구성 요소 라이선스 확인표

- 확인일: 2026-12-09. 출처는 각 항목의 공식 저장소·모델 카드 원문(`main` 브랜치 기준)입니다.
- 법률 자문이 아닙니다. 상업 출시 전에 고정한 커밋의 원문을 다시 확인하십시오.
- YunReal 저장소와 배포물에는 아래 코드·가중치가 **하나도 포함되지 않습니다.** 브리지는 산출 파일(GLB/PNG)만 읽습니다.

## 1. 결론

| 판정 | 내용 |
| --- | --- |
| 그대로 상업 이용 가능 | TRELLIS.2·TRELLIS 본체 코드와 가중치(MIT) |
| **상업 파이프라인에서 그대로 쓰면 안 됨** | `nvdiffrast`, `nvdiffrec`(연구·평가 전용), `briaai/RMBG-2.0`(비상업, 상업은 BRIA 계약), TRELLIS 1의 `diffoctreerast`·`mip-splatting` 래스터라이저(연구·평가 전용) |
| 조건 확인 후 사용 | DINOv3(자체 라이선스, 게이트 승인, 사용 제한 조항), SDXL(OpenRAIL++-M 사용 제한) |

**"TRELLIS.2는 MIT"만으로는 상업 이용이 성립하지 않습니다.** 공개 `pipeline.json`은 배경 제거에 비상업 모델 `briaai/RMBG-2.0`을, 설치 스크립트는 비상업 라이선스의 `nvdiffrast`·`nvdiffrec`을 사용합니다.

## 2. 본체

| 구성 요소 | 라이선스 | 상업 산출물 | 비고 |
| --- | --- | --- | --- |
| [microsoft/TRELLIS.2](https://github.com/microsoft/TRELLIS.2) 코드 | MIT | 가능 | README가 `nvdiffrast`·`nvdiffrec`은 별도 라이선스라고 명시 |
| [microsoft/TRELLIS.2-4B](https://huggingface.co/microsoft/TRELLIS.2-4B) 가중치 | MIT | 가능 | |
| O-Voxel (`o-voxel/`) | 저장소 내부 패키지, 개별 라이선스 필드 없음 | 저장소 MIT로 보이나 **도입 전 공식 저장소 원문 재확인 필요** | |
| [microsoft/TRELLIS](https://github.com/microsoft/TRELLIS) 코드 | 대부분 MIT | 가능(하위 모듈 예외) | 4절 참조 |
| [microsoft/TRELLIS-image-large](https://huggingface.co/microsoft/TRELLIS-image-large) 가중치 | MIT | 가능 | TRELLIS.2도 sparse structure decoder를 여기서 가져옴 |

## 3. 백본·보조 모델

| 모델 | 쓰는 곳 | 라이선스 | 상업 이용 | 대체 경로 |
| --- | --- | --- | --- | --- |
| [DINOv3 ViT-L/16](https://huggingface.co/facebook/dinov3-vitl16-pretrain-lvd1689m) | TRELLIS.2 이미지 조건 | [DINOv3 License](https://github.com/facebookresearch/dinov3/blob/main/LICENSE.md) (게이트) | 원문에 비상업 조항 없음. 재배포 시 계약서 동봉, 군사·핵·첩보 등 사용 금지, 면책(indemnify) 의무, 종료 시 삭제 | 가중치를 게임에 넣지 말고 서버에서만 사용. 대체 백본은 재학습이 필요해 현실적 대체 없음 |
| [DINOv2](https://github.com/facebookresearch/dinov2) | TRELLIS 1 이미지 조건 | Apache-2.0 | 가능 | |
| [briaai/RMBG-2.0](https://huggingface.co/briaai/RMBG-2.0) | TRELLIS.2 배경 제거 | 비상업(CC BY-NC 4.0로 공개, 게이트). 원문이 게이트 뒤에 있어 **도입 전 공식 저장소 원문 재확인 필요** | **BRIA와 상업 계약 없이는 불가** | (1) 배경을 미리 제거한 RGBA 입력을 넣고 이 모델을 로드하지 않음, (2) MIT인 BiRefNet 또는 BEN2로 교체 |
| [ZhengPeng7/BiRefNet](https://huggingface.co/ZhengPeng7/BiRefNet) | RMBG 대체 후보 | MIT | 가능 | 학습 데이터 조건은 **도입 전 공식 저장소 원문 재확인 필요** |
| [PramaLLC/BEN2](https://huggingface.co/PramaLLC/BEN2) | RMBG 대체 후보 | MIT | 가능 | |
| [rembg](https://github.com/danielgatis/rembg) 도구 | TRELLIS 1 배경 제거 | MIT | 가능(도구) | 내려받는 세그멘테이션 가중치는 모델마다 다르므로 **도입 전 공식 저장소 원문 재확인 필요** |
| [CLIP ViT-L/14](https://github.com/openai/CLIP) | TRELLIS 1 text-to-3D | 코드 MIT. HF 모델 카드에는 라이선스 표시 없음 | 가중치 조건은 **도입 전 공식 저장소 원문 재확인 필요** | image-to-3D만 사용 |
| [FLUX.1 [dev]](https://huggingface.co/black-forest-labs/FLUX.1-dev) | 필수 아님. 입력 이미지 생성에 흔히 연결 | FLUX.1 [dev] Non-Commercial License | 모델 사용은 비상업. 모델 카드는 산출물의 상업 이용을 라이선스 조건 안에서 허용한다고 적음. **조건은 원문 재확인 필요** | FLUX.1 [schnell] 또는 직접 그린 콘셉트 |
| [FLUX.1 [schnell]](https://huggingface.co/black-forest-labs/FLUX.1-schnell) | 위 대체 | Apache-2.0 | 가능 | |
| [SDXL base 1.0](https://huggingface.co/stabilityai/stable-diffusion-xl-base-1.0) | 필수 아님 | CreativeML Open RAIL++-M | 가능하나 사용 제한 조항 준수 | |

## 4. 런타임 스택

| 패키지 | TRELLIS.2 | TRELLIS 1 | 라이선스 | 상업 이용 | 대체 경로 |
| --- | --- | --- | --- | --- | --- |
| [nvdiffrast](https://github.com/NVlabs/nvdiffrast/blob/main/LICENSE.txt) | 설치(렌더·텍스처 베이크) | 설치 | NVIDIA Source Code License (1-Way Commercial) | **불가**: 연구·평가 목적만(NVIDIA는 예외) | NVIDIA 상업 라이선스를 받거나, 베이크를 허용 라이선스 래스터라이저(예: PyTorch3D BSD, 자체 CUDA/Vulkan)로 교체. 교체 가능성은 미검증 |
| [nvdiffrec](https://github.com/JeffreyXiang/nvdiffrec/blob/renderutils/LICENSE.txt) (`renderutils` 포크) | 설치(PBR split-sum 미리보기) | — | NVIDIA Source Code License for nvdiffrec | **불가**: 연구·평가 목적만 | 미리보기 렌더를 빼고 GLB만 내보냄(YunReal이 렌더) |
| [CuMesh](https://github.com/JeffreyXiang/CuMesh), [FlexGEMM](https://github.com/JeffreyXiang/FlexGEMM) | 설치 | — | MIT | 가능 | |
| [diffoctreerast](https://github.com/JeffreyXiang/diffoctreerast) | — | 설치 | Gaussian-Splatting 파생 | **불가**: 연구·평가 목적만 | radiance field 렌더를 쓰지 않음 |
| [mip-splatting `diff-gaussian-rasterization`](https://github.com/autonomousvision/mip-splatting) | — | 설치 | Gaussian-Splatting License | **불가**: 연구·평가 목적만 | Gaussian 출력·베이크 경로를 쓰지 않음 |
| [FlexiCubes](https://github.com/nv-tlabs/FlexiCubes) (수정본) | — | 하위 모듈 | Apache-2.0 | 가능 | |
| [Kaolin](https://github.com/NVIDIAGameWorks/kaolin) | — | 설치 | Apache-2.0 (루트 LICENSE) | 가능 | 하위 `non_commercial` 모듈 사용 여부는 **도입 전 공식 저장소 원문 재확인 필요** |
| [spconv](https://github.com/traveller59/spconv) | — | 설치 | Apache-2.0 | 가능 | |
| [PyTorch](https://github.com/pytorch/pytorch) | 설치 | 설치 | BSD 계열 | 가능 | |
| [flash-attn](https://github.com/Dao-AILab/flash-attention), [xformers](https://github.com/facebookresearch/xformers) | flash-attn | 둘 중 하나 | BSD-3-Clause | 가능 | |
| [utils3d](https://github.com/EasternJournalist/utils3d) | 설치 | 설치 | MIT | 가능 | |
| CUDA Toolkit | 필요 | 필요 | NVIDIA EULA | **도입 전 EULA 원문 재확인 필요** | |
| 기타 pip 패키지(`transformers`, `trimesh`, `timm`, `kornia`, `gradio`, `pymeshfix`, `open3d`, `pyvista`, `igraph` 등) | 일부 | 일부 | 개별 확인하지 않음 | **도입 전 공식 저장소 원문 재확인 필요**. 특히 `pymeshfix`·`igraph`는 GPL 계열로 알려져 있어 배포 형태를 확인해야 함 | 서버 내부 실행만 하고 배포하지 않거나 대체 |

## 5. 산출물(게임 에셋)에 대해

- MIT는 모델 산출물에 별도 제한을 걸지 않습니다.
- 비상업 도구가 산출 과정에 참여하면(예: `nvdiffrast`로 텍스처를 베이크) 그 도구의 사용 자체가 라이선스 위반이 됩니다. 산출물만 가져오는 YunReal 쪽에서는 이를 검사할 수 없습니다.
- 외부 API 서비스를 쓰면 서비스 약관이 위 표와 별개로 산출물 권리를 정합니다.
- 입력 이미지의 저작권·상표, 학습 데이터에서 오는 유사성 위험은 라이선스 표로 해소되지 않습니다.

## 6. 상업 배포용 권장 구성

1. TRELLIS.2 코드·가중치(MIT) + DINOv3(약관 동의, 서버 전용).
2. 배경이 제거된 RGBA 입력을 강제하고 `RMBG-2.0`을 로드하지 않음(필요하면 BiRefNet/BEN2).
3. `nvdiffrast`·`nvdiffrec`을 대체하거나 라이선스를 확보하기 전에는 **평가 용도로만** 사용.
4. 사용한 커밋·가중치 해시·라이선스 사본을 에셋 생성 기록에 남김.
