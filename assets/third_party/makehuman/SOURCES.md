# MakeHuman CC0 표면 자료

`seorin.yhuman`·`kian.yhuman`의 `yr_albedo`(1024×1024 RGBA8)는 아래 자료를 `tools/gnm_human/surface.py`로 GNM Head UV에 옮겨 구운 것입니다. 원본 텍스처·메시는 저장소에 없습니다. HM08 UV의 머리 섬만 읽었고 몸의 다른 부위는 읽지 않습니다.

| 파일 | 쓰는 곳 | 출처 | SHA-256 |
|---|---|---|---|
| `young_lightskinned_female_diffuse3.png` (`young_asian_female`) | seorin | `makehuman_system_assets_cc0.zip` | `1d82f782b7d2da732229633bd2d14754d873fff53cdb1d088977bcf67ae19dde` |
| `young_lightskinned_male_diffuse.png` (`young_caucasian_male`) | kian | `makehuman_system_assets_cc0.zip` | `862a26e335e958b70534cb5f0d7c47ef30ab148a56c42b3e9da969cf76f12963` |
| `base.obj` (HM08, 로컬 이름 `hm08_base.obj`) | 정합용 메시·UV | https://raw.githubusercontent.com/makehumancommunity/mpfb2/master/src/mpfb/data/3dobjs/base.obj | `8e761e6624b8f54536409135d1636da63b32486a90d4897f84e121d144f6fb4c` |

- 자료 묶음 페이지: https://static.makehumancommunity.org/assets/assetpacks/makehuman_system_assets.html
- 라이선스: CC0 1.0 (`CC0-1.0.txt`). 확인 근거: 두 `.mhmat`과 `base.obj`의 머리글이 "This asset was explicitly released as CC0 in september 2020"이라고 적고 있고, MPFB2 `LICENSE.md` C절이 번들 자산(기본 메시·텍스처)을 CC0 1.0으로 명시합니다. 확인일 2027-01-02.
- 저작권자(CC0 공개 시점, 머리글 표기): Data Collection AB, Joel Palmius, Jonas Hauquier.
- MakeHuman·MPFB2의 **코드**(AGPL/GPL)는 쓰거나 복사하지 않았습니다.
- `tools/gnm_human/data/hm08_landmarks.json`은 `base.obj`의 정면 그림에서 직접 고른 3D 점입니다.
