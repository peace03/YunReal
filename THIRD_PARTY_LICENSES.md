# 서드파티 라이선스 고지

YunReal 엔진은 아래 서드파티 소스를 정적으로 링크해 배포합니다. 라이브러리 선정 근거와 전체 의존성 목록은 `docs/adr/0001-library-stack.md`, 고정 버전은 `cmake/Dependencies.cmake`에 있습니다. 이 문서는 바이너리와 함께 배포해야 하는 고지를 모읍니다. 실험 장면(`docs/experiments/prompt_to_scene/`)에서 쓰는 CC0 에셋(Poly Haven·ambientCG)은 엔진 바이너리에 포함되지 않으며, 출처와 라이선스는 [`docs/experiments/prompt_to_scene/scene_d/ASSETS.md`](docs/experiments/prompt_to_scene/scene_d/ASSETS.md)와 [`docs/experiments/prompt_to_scene/stage3/ASSETS.md`](docs/experiments/prompt_to_scene/stage3/ASSETS.md)(3단계 장면)에 있습니다.

## elalish/manifold v3.5.5 — Apache License 2.0

- 저장소: https://github.com/elalish/manifold (태그 `v3.5.5`)
- 저작권: Copyright 2021 The Manifold Authors (Emmett Lalish, Chun Kit LAM, Geoff deRosenroll, Google LLC 외 기여자)
- 사용 범위: `yr_asset`(L2)의 절차적 메시 레시피 평가(`engine/asset/src/mesh_recipe*.cpp`)와 기계 Lint(`engine/asset/src/mesh_lint*.cpp`), 항목 205 `yr_forensics`(L2)의 보로노이 사전 분할(`engine/forensics/src/fracture.cpp`, PRIVATE 링크). 직렬 백엔드(TBB 없음), Clipper2·C/Python/JS 바인딩·테스트 제외, 소스 수정 없음.
- 업스트림에 NOTICE 파일은 없습니다.
- 레시피 형식은 YunReal이 독자적으로 정의한 JSON 연산 트리입니다. GPL 계열 도구(예: sculta, GPL-3.0)의 코드나 DSL 문법을 가져오지 않았습니다.

아래는 manifold 저장소의 `LICENSE` 전문입니다.

```text
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

## NVlabs/nanolize — Apache License 2.0 (선별 파생 구현 및 설계 참고)

- 저장소: https://github.com/NVlabs/nanolize (최신 확인 커밋 `7971439b6313599fa9c301d46d97ddc61fea6276`, 기존 설계 참고 커밋 `3622910`·`b922c40d`)
- 저작권: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved. 라이선스: <https://github.com/NVlabs/nanolize/blob/main/LICENSE>(Apache License 2.0, 전문 사본 `tools/nanolize_guard/LICENSE` 및 본 문서 상단 `elalish/manifold` 항목과 동일).
- 선별 파생 구현(수정 사실 표기, Apache-2.0 Section 4(b)):
  - `tools/nanolize_guard/baseline_guard.py`: 원본 `nanolize/baseline_guard.py`의 입력 지문(`complete`/`unmeasured`) 패턴을 YunReal `perf_gate`/`quality_gate` JSON 회귀 차단용으로 수정·경량 구현(원본 job/interpreter probe 제거).
  - `tools/nanolize_guard/assertion_feedback.py`: 원본 `nanolize/assertion_feedback.py`의 4대 상한(`MAX_CASES`/`MAX_LINE`/`MAX_DETAIL`) 및 정화·`from_difference` 패턴을 pytest/unittest/Catch2 로그용으로 수정·경량 구현.
  - `tools/nanolize_guard/author_selfcheck.py`: 원본 `nanolize/author_selfcheck.py`의 정적 구문·비전달 경로·긴 줄 경고 패턴을 수정·경량 구현하고 공개 저장소 로컬 경로/비밀키 점검을 추가(원본 `subprocess`/Node `tsc`/파일 삭제 로직 제거).
  - 상세 변경 내역은 `tools/nanolize_guard/SOURCE.md`에 기록했습니다.
- 스킬 레퍼런스 압축 참고: `nano-code2video/skill/references/{cpp.md,blender.md,audio.md}`에서 YunReal 규칙과 충돌하지 않는 항목만 압축 반영(`.agents/skills/yunreal-expert/references/cpp-batch-rules.md`, `yunreal-asset-mesh/references/asset-sources-and-blender.md`, `yunreal-audio/references/audio-details.md`, `yunreal-quality-loop/references/nanolize-guard.md`).
- 기존 설계 참고(코드 미포함): 라벨 붙은 컨택트 시트(`scripts/contact_sheet.py`), SHOTS·PROPS 선언 표와 공용 팩토리(`tools/long_qa/props.py`, `.claude/skills/yunreal-asset-mesh/blender_shots.py`), 분할 비교(`apps/yunreal_editor/src/editor_split_view.cpp`, `engine/asset/src/split_compare.cpp`).
- NOTICE 및 미도입 자산: 루트에는 `NOTICE` 파일이 없습니다. `nano-code2video/harness/NOTICE`에 기재된 제3자 모션 캡처(CMU)·글꼴(Barlow, SIL OFL)·인체(MakeHuman, CC0)·사진(Poly Haven, CC0) 자산은 가져오지 않았습니다.

## petergpt/cpp-3d-styles — MIT License (선별 참고 및 경량 조회 패턴)

- 저장소: https://github.com/petergpt/cpp-3d-styles (커밋 `21d98c164488e72c8a36d21b4824247d39ea9118`)
- 저작권: Copyright (c) 2026 petergpt and contributors
- 사용 범위:
  - `tools/look_presets/look_query.py`: 원본 `skills/code-to-video-cpp/scripts/styles.py`의 인덱스·검색 패턴(토큰 정규화, 별칭 확장, 1-편집거리 오타 보정, IDF+구문 가중치, 패싯 필터, 유사 항목 추천)을 참고해 YunReal 전용 경량 JSON 조회 도구(표준 라이브러리, 읽기 전용)로 새로 구현했습니다. 원본의 파일 추출·ZIP 해제·`shutil.rmtree` 파일 삭제 로직은 제외했습니다.
  - `tools/look_presets/cinematic_looks.pack.json`, `tools/look_presets/look_catalog.json`, `.agents/skills/yunreal-render-look/references/cinematic-look-presets.md`: 보편적인 실사·시네마틱 촬영·조명·대기·색보정 기법 17종만 영감 자료로 삼아 YunReal의 실제 `LookPresetPack`(`DirectionalLight`, `SkyAtmosphere`, `PostProcessVolume`) 파라미터로 새로 재구성했습니다.
  - 미도입 자산: `films/` 아래 제3자 참조 영상·오디오(OpenAI Sora, Apple WWDC24), 모든 바이너리·이미지·텍스처 타일·SQLite DB, 그리고 타 작품·브랜드·작가 이름을 모사하는 스타일은 도입하지 않았습니다. 상세 감사 기록은 `tools/look_presets/SOURCE.md`에 있습니다.

아래는 그 저장소의 `LICENSE` 전문입니다(사본: `tools/look_presets/LICENSE`).

```text
MIT License

Copyright (c) 2026 petergpt and contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Pluh Inc. Godot 4 VFX 애드온(2026) — MIT License (설계 참고, 코드 미포함)

- 저작권: Copyright (c) 2026 Pluh Inc.
- 사용 범위: 코드·셰이더·텍스처·문서를 복사하지 않았습니다. VFX 레시피 v0 P4(`engine/render/vfx/src/vfx_palette.cpp`, `shaders/vfx/vfx_review.slang`의 늘림 스프라이트·마스크·지면, 환경 모티프)를 설계할 때 그 공개 문서의 아이디어(이름 붙은 팔레트 색, 속도 방향 스프라이트, 지면 충돌, 환경 이펙트 층 구성)를 참고했고, 수식·프리셋 값은 새로 정했습니다. 평가 기록: `docs/experiments/exp_e_vfx_spec_eval/REPORT.md`.
- 그 제품의 이름과 로고는 상표이며 MIT 범위 밖이므로 이 저장소에서 쓰지 않습니다. 함께 배포되던 글꼴(SIL OFL)·CC0 모델·게임 화면 자산도 쓰지 않았습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
MIT License

Copyright (c) 2026 Pluh Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## jrouwe/JoltPhysics v5.6.0 — MIT License

- 저장소: https://github.com/jrouwe/JoltPhysics (태그 `v5.6.0`, 항목 194에서 v5.5.0 → v5.6.0)
- 저작권: Copyright 2021 Jorrit Rouwe
- 사용 범위: `yr_physics`가 강체·캐릭터·쿼리·관절(Hinge/Slider/Fixed/Point/Distance/SixDOF)·접촉 리스너로 정적으로 링크합니다(`CROSS_PLATFORM_DETERMINISTIC`). 소스 수정은 없습니다. `yr_physics_interact`(항목 194)는 `yr_physics` 공개 API만 씁니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
Copyright 2021 Jorrit Rouwe

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## wolfpld/tracy v0.12.2 — BSD 3-Clause License (선택 빌드 옵션)

- 저장소: https://github.com/wolfpld/tracy (태그 `v0.12.2`)
- 저작권: Copyright (c) 2017-2025, Bartosz Taudul
- 사용 범위: `-DYR_ENABLE_TRACY=ON`으로 설정할 때만 `TracyClient`(TRACY_ON_DEMAND)를 정적으로 링크합니다. 기본 빌드(`OFF`)에는 포함되지 않습니다. 엔진 쪽 사용처는 `engine/core/src/profile.cpp` 하나이며(항목 180 `YR_PROFILE_SCOPE` 백엔드), 소스 수정은 없습니다. 이 옵션으로 만든 바이너리를 배포할 때는 아래 고지를 함께 넣어야 합니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
Tracy Profiler (https://github.com/wolfpld/tracy) is licensed under the
3-clause BSD license.

Copyright (c) 2017-2025, Bartosz Taudul <wolf@nereid.pl>
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:
    * Redistributions of source code must retain the above copyright
      notice, this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above copyright
      notice, this list of conditions and the following disclaimer in the
      documentation and/or other materials provided with the distribution.
    * Neither the name of the <organization> nor the
      names of its contributors may be used to endorse or promote products
      derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL <COPYRIGHT HOLDER> BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## kmammou/v-hacd v4.1.0 — BSD 3-Clause License

- 저장소: https://github.com/kmammou/v-hacd (태그 `v4.1.0`)
- 저작권: Copyright (c) 2011, Khaled Mamou
- 사용 범위: 항목 195 Asset Conditioner(`engine/asset/src/asset_conditioner.cpp`)가 동적 바디용 볼록 hull 컴파운드를 만들 때 헤더 전용 `include/VHACD.h`를 `engine/asset/src/vhacd_impl.cpp` 한 곳에서 `ENABLE_VHACD_IMPLEMENTATION`으로 정적 포함합니다. 소스 수정은 없고, CPM으로 받아(`DOWNLOAD_ONLY`) 빌드 시에만 씁니다. 라이선스 확인: BSD-3-Clause는 허용 라이선스이므로 채택했습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
BSD 3-Clause License

Copyright (c) 2011, Khaled Mamou (kmamou at gmail dot com)
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## recastnavigation v1.6.0 (Recast·Detour·DetourCrowd) — zlib License

- 저장소: https://github.com/recastnavigation/recastnavigation (태그 `v1.6.0`)
- 저작권: Copyright (c) 2009 Mikko Mononen
- 사용 범위: 항목 196 `yr_navigation`(L2)이 정적 라이브러리 `yr_recast`(Recast·Detour·DetourCrowd 소스, CPM `DOWNLOAD_ONLY`)를 PRIVATE로 링크합니다. 타일 NavMesh 빌드·장애물 타일 재빌드(`engine/navigation/src/navmesh.cpp`), 경로·표면 이동 질의(`navmesh_query.cpp`), DetourCrowd는 군중 회피 비교 모드(`crowd.cpp`)에서만 씁니다. 소스 수정은 없습니다(DebugUtils·DetourTileCache·RecastDemo·Tests 제외).

아래는 그 저장소의 `License.txt` 전문입니다.

```text
Copyright (c) 2009 Mikko Mononen memon@inside.org

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
claim that you wrote the original software. If you use this software
in a product, an acknowledgment in the product documentation would be
appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

## snape/RVO2 v2.0.2 — Apache License 2.0

- 저장소: https://github.com/snape/RVO2 (태그 `v2.0.2`)
- 저작권: Copyright 2008 University of North Carolina at Chapel Hill (Jur van den Berg, Stephen J. Guy, Jamie Snape, Ming C. Lin, Dinesh Manocha)
- 사용 범위: 항목 196 `yr_navigation`의 군중 회피 기본 모드(ORCA, `engine/navigation/src/crowd.cpp`)가 정적 라이브러리 `yr_rvo2`(`src/*.cpp`, CPM `DOWNLOAD_ONLY`)를 PRIVATE로 링크합니다. 소스 수정은 없습니다(예제·문서 제외).
- 업스트림에 NOTICE 파일은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text

                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

## MakeHuman MPFB2 시스템 에셋(hm08 기본 메시·game_engine 리그·가중치) — CC0 1.0

- 저장소: https://github.com/makehumancommunity/mpfb2 (커밋 `232321450cb8f1090efb30dd70465c6749dc94d6`, `src/mpfb/data`)
- 저작권: MakeHuman 팀. 데이터 파일(`3dobjs/base.obj`, `rigs/standard/rig.game_engine.json`, `rigs/standard/weights.game_engine.json`)은 CC0 1.0(퍼블릭 도메인 헌정)이다. MPFB2 애드온 코드(GPL)는 쓰지 않고 포함하지도 않는다.
- 사용 범위: 항목 202 Character Conditioner(`tools/character_conditioner/mpfb_extract.py` → `yr::animation::condition_character`)가 몸통 그룹을 삼각형화하고 A-포즈·4본 가중치·트위스트 본을 더해 `samples/skyline42/characters/skyline_android.glb`를 만든다. 원본 파일의 SHA-256과 수정 내역은 `skyline_android.provenance.json`에 기록했다. 원본은 저장소에 넣지 않는다.
- CC0 1.0 전문: https://creativecommons.org/publicdomain/zero/1.0/legalcode

---

**항목 211(Phase E1)에서 보강한 기존·신규 의존성 고지**

아래 절은 `cmake/Dependencies.cmake`가 정적으로 링크하거나 헤더로 쓰는데 이 문서에 빠져 있던 의존성과, 항목 211에서 새로 들인 FastNoise Lite의 고지입니다. 전문은 각 고정 버전의 저장소 파일을 그대로 옮겼습니다. 누락 여부는 `scripts/check_third_party_licenses.py`가 점검합니다(Catch2는 시험 전용이라 배포물에 들어가지 않아 제외).

## g-truc/glm 1.0.3 — MIT License(Happy Bunny License와 이중 라이선스, MIT 선택)

- 저장소: https://github.com/g-truc/glm (태그 `1.0.3`)
- 저작권: Copyright (c) 2005 - G-Truc Creation
- 사용 범위: `yr_core`가 헤더 전용 수학 라이브러리로 씁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `copying.txt` 전문입니다.

```text
================================================================================
OpenGL Mathematics (GLM)
--------------------------------------------------------------------------------
GLM is licensed under The Happy Bunny License or MIT License

================================================================================
The Happy Bunny License (Modified MIT License)
--------------------------------------------------------------------------------
Copyright (c) 2005 - G-Truc Creation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

Restrictions:
 By making use of the Software for military purposes, you choose to make a
 Bunny unhappy.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

================================================================================
The MIT License
--------------------------------------------------------------------------------
Copyright (c) 2005 - G-Truc Creation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## gabime/spdlog v1.17.0 — MIT License

- 저장소: https://github.com/gabime/spdlog (태그 `v1.17.0`)
- 저작권: Copyright (c) 2016 - present, Gabi Melman and spdlog contributors
- 사용 범위: `yr_core` 로깅 백엔드로 정적으로 링크합니다. spdlog에 포함된 {fmt}의 고지는 아래 전문에 들어 있습니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
The MIT License (MIT)

Copyright (c) 2016 - present, Gabi Melman and spdlog contributors.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

-- NOTE: Third party dependency used by this software --
This software depends on the fmt lib (MIT License),
and users must comply to its license: https://raw.githubusercontent.com/fmtlib/fmt/master/LICENSE
```

## SanderMertens/flecs v4.2.0 — MIT License

- 저장소: https://github.com/SanderMertens/flecs (태그 `v4.2.0`)
- 저작권: Copyright (c) 2025 Sander Mertens, Portions Copyright (c) Meta Platforms, Inc. and affiliates
- 사용 범위: `yr_ecs`가 ECS 월드로 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
MIT License

Copyright (c) 2025 Sander Mertens

Portions Copyright (c) Meta Platforms, Inc. and affiliates

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## stephenberry/glaze v7.3.1 — MIT License

- 저장소: https://github.com/stephenberry/glaze (태그 `v7.3.1`)
- 저작권: Copyright (c) 2019 - present, Stephen Berry
- 사용 범위: JSON 직렬화(헤더 전용)로 `yr_ecs`·`yr_asset`·`yr_ai_bridge` 등 여러 모듈이 씁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
MIT License

Copyright (c) 2019 - present, Stephen Berry

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## taskflow/taskflow v3.9.0 — MIT License

- 저장소: https://github.com/taskflow/taskflow (태그 `v3.9.0`)
- 저작권: Copyright (c) 2018-2024 Dr. Tsung-Wei Huang
- 사용 범위: `yr_core` 작업 그래프 실행기(헤더 전용)로 씁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
TASKFLOW MIT LICENSE

Copyright (c) 2018-2024 Dr. Tsung-Wei Huang

The University of Wisconsin at Madison

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---------------------------------
The file cmake/CheckAtomic.cmake has the following license conditions.

University of Illinois/NCSA Open Source License

Copyright (c) 2003-2018 University of Illinois at Urbana-Champaign. All rights
reserved.

Developed by:

LLVM Team

University of Illinois at Urbana-Champaign

http://llvm.org

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
with the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimers.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimers in the documentation
  and/or other materials provided with the distribution.

* Neither the names of the LLVM Team, University of Illinois at
  Urbana-Champaign, nor the names of its contributors may be used to endorse
  or promote products derived from this Software without specific prior
  written permission.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
CONTRIBUTORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS WITH
THE SOFTWARE.
```

## charles-lunarg/vk-bootstrap v1.4.369 — MIT License

- 저장소: https://github.com/charles-lunarg/vk-bootstrap (태그 `v1.4.369`)
- 저작권: Copyright © 2020 Charles Giessen
- 사용 범위: `yr_rhi`가 Vulkan 인스턴스·장치 선택에 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
Copyright © 2020 Charles Giessen (charles@lunarg.com)

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the “Software”), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## NVIDIA-RTX/NVRHI (커밋 648f745) — MIT License

- 저장소: https://github.com/NVIDIA-RTX/NVRHI (커밋 `648f745142a929a1a61c91799a3be1f6969bbcf8`)
- 저작권: Copyright (c) 2014-2021, NVIDIA CORPORATION
- 사용 범위: `yr_rhi`가 Vulkan 백엔드만(`NVRHI_WITH_VULKAN ON`, DX12 끔) 정적으로 링크합니다. `NVRHI_FETCH_VULKAN_HEADERS OFF`라 NVRHI가 내려받는 Vulkan-Headers 사본은 쓰지 않고 Vulkan SDK 헤더를 씁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

## libsdl-org/SDL release-3.4.20 — zlib License

- 저장소: https://github.com/libsdl-org/SDL (태그 `release-3.4.20`)
- 저작권: Copyright (C) 1997-2026 Sam Lantinga
- 사용 범위: `yr_platform`이 창·입력에 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

## spnda/fastgltf v1.0.2 — MIT License

- 저장소: https://github.com/spnda/fastgltf (태그 `v1.0.2`)
- 저작권: Copyright (c) 2022 - 2026 Sean Apeler
- 사용 범위: `yr_asset`·`yr_animation`이 glTF 2.0 로더로 정적으로 링크합니다. 소스 수정은 없습니다. fastgltf는 설정 시점에 simdjson 단일 파일 배포본을 내려받아 함께 빌드합니다(아래 simdjson 절).

아래는 그 저장소의 `LICENSE.md` 전문입니다.

```text
The MIT License

Copyright (c) 2022 - 2026 Sean Apeler.
All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## GPUOpen-Effects/FidelityFX-FSR 1.0 — MIT License

- 쓰임: 공간 업스케일러 EASU·RCAS를 `shaders/postfx/fsr1.slang`으로 이식했습니다(Phase G4-c). 원본 파일은 저장소에 넣지 않았고 라이브러리도 링크하지 않습니다.

```text
Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
associated documentation files (the "Software"), to deal in the Software without restriction,
including without limitation the rights to use, copy, modify, merge, publish, distribute,
sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or
substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT
OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## zeux/meshoptimizer v1.3 — MIT License

- 저장소: https://github.com/zeux/meshoptimizer (태그 `v1.3`)
- 저작권: Copyright (c) 2016-2026 Arseny Kapoulkine
- 사용 범위: `yr_asset`(정점 캐시·오버드로우·페치 최적화, 메시렛, 속성 가중 LOD 단순화, 정점·인덱스 코덱 — 항목 211 Phase E1)·`yr_render_meshlet`·`yunreal_cli`가 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.md` 전문입니다.

```text
MIT License

Copyright (c) 2016-2026 Arseny Kapoulkine

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## nothings/stb (커밋 6b5799b) — MIT License(퍼블릭 도메인과 이중 라이선스, MIT 선택)

- 저장소: https://github.com/nothings/stb (커밋 `6b5799bae8a1fe3792691ef4b72ae26434c3e799`)
- 저작권: Copyright (c) 2017 Sean Barrett
- 사용 범위: `yr_asset`이 이미지 디코드·인코드(`stb_image`, `stb_image_write`)에 씁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
The software libraries in this repository are in the public domain. Most
of them are also available under the MIT license -- choose whichever you prefer.
------------------------------------------------------------------------------
ALTERNATIVE A - MIT License
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
------------------------------------------------------------------------------
ALTERNATIVE B - Public Domain (www.unlicense.org)
This is free and unencumbered software released into the public domain.
Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.
In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## luau-lang/luau 0.751 — MIT License

- 저장소: https://github.com/luau-lang/luau (태그 `0.751`)
- 용도: 게임플레이 스크립트 샌드박스(`engine/script`, VM·컴파일러만 링크, 항목 234)

```text
MIT License

Copyright (c) 2019-2026 Roblox Corporation
Copyright (c) 1994–2019 Lua.org, PUC-Rio.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## quickjs-ng/quickjs v0.9.0 — MIT License

- 저장소: https://github.com/quickjs-ng/quickjs (태그 `v0.9.0`)
- 저작권: Copyright (c) 2017-2024 Fabrice Bellard, Charlie Gordon, quickjs-ng contributors
- 사용 범위: `yr_script`가 JavaScript 엔진으로 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
The MIT License (MIT)

Copyright (c) 2017-2024 Fabrice Bellard
Copyright (c) 2017-2024 Charlie Gordon
Copyright (c) 2023-2025 Ben Noordhuis
Copyright (c) 2023-2025 Saúl Ibarra Corretgé

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## NVlabs/flip (커밋 d3ab02a) — BSD 3-Clause License

- 저장소: https://github.com/NVlabs/flip (커밋 `d3ab02a4425eb167d8a4021b382a2bafc6e6c838`)
- 저작권: Copyright (c) 2020-2025, NVIDIA CORPORATION & AFFILIATES
- 사용 범위: `yr_ai_bridge`의 이미지 비교 도구(FLIP 오차)가 CPU 구현을 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
BSD 3-Clause License

Copyright (c) 2020-2025, NVIDIA CORPORATION & AFFILIATES. All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation
and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

SPDX-FileCopyrightText: Copyright (c) 2020-2025 NVIDIA CORPORATION & AFFILIATES
SPDX-License-Identifier: BSD-3-Clause
```

## guillaumeblanc/ozz-animation 0.17.0 — MIT License

- 저장소: https://github.com/guillaumeblanc/ozz-animation (태그 `0.17.0`, Phase G3-a에서 `0.16.0` → `0.17.0` 업그레이드)
- 저작권: Copyright (c) 2020 Guillaume Blanc
- 사용 범위: `yr_animation`과 `yr_anim`(Phase G3-a)이 스켈레톤·애니메이션 샘플링(IFrame 탐색)·블렌딩·본 마스크·루트 모션 추출/블렌딩(`MotionExtractor`/`MotionBlendingJob`)·모델 공간 IK(`IKTwoBoneJob`/`IKAimJob`)·트랙 샘플링/에지 노티파이(`TrackSamplingJob`/`TrackTriggeringJob`)에 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.md` 전문입니다.

```text
ozz-animation is hosted at http://github.com/guillaumeblanc/ozz-animation and
distributed under the MIT License (MIT).

---

Copyright (c) 2020 Guillaume Blanc

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## mackron/miniaudio 0.11.26 — MIT No Attribution(퍼블릭 도메인과 이중 라이선스)

- 저장소: https://github.com/mackron/miniaudio (태그 `0.11.26`)
- 저작권: Copyright 2025 David Reid
- 사용 범위: `yr_audio`가 단일 헤더 오디오 백엔드로 씁니다. 고지 의무는 없지만 출처를 남깁니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
This software is available as a choice of the following licenses. Choose
whichever you prefer.

===============================================================================
ALTERNATIVE 1 - Public Domain (www.unlicense.org)
===============================================================================
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.

In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>

===============================================================================
ALTERNATIVE 2 - MIT No Attribution
===============================================================================
Copyright 2025 David Reid

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## ValveSoftware/steam-audio v4.8.1 — Apache License 2.0 (빌드 옵션 `YR_ENABLE_STEAM_AUDIO`, 기본 꺼짐)

- 저장소: https://github.com/ValveSoftware/steam-audio (태그 `v4.8.1`, `core/`만 사용). Copyright 2017-2023 Valve Corporation. 라이선스 전문: https://github.com/ValveSoftware/steam-audio/blob/v4.8.1/LICENSE.md 와 https://www.apache.org/licenses/LICENSE-2.0
- 사용 범위: Phase G3-b. `cmake/SteamAudio.cmake`가 `core/`를 **소스에서** 정적 라이브러리로 빌드하고 `yr_audio`가 PRIVATE로 링크합니다. 소스 수정 1곳: `array_math.cpp`의 `multiplyAccumulate`에서 정렬되지 않은 누산기를 정렬 로드로 읽던 것을 `loadu`로 바꿉니다(구성 때 빌드 폴더에 고친 사본을 만들고, 사본 첫 줄에 수정 표시를 둡니다). 배포되는 공식 `phonon.dll`은 Intel IPP(Intel Simplified Software License, OSI 승인 라이선스 아님)를 포함하므로 쓰지 않습니다. IPP·Embree·RadeonRays·TrueAudio Next·MKL·FFTS·MySOFA는 컴파일도 링크도 하지 않습니다(`cmake/steam_audio/mysofa.h`는 우리가 쓴 빈 대체 헤더).
- 상표: "Steam Audio"는 Valve의 상표이며 이 고지는 출처 표시만을 위한 것입니다.

### 함께 들어가는 CIPIC HRTF Database (내장 기본 HRTF, 피험자 124)

상업 이용을 포함한 모든 용도로 쓸 수 있고, 아래 고지를 유지해야 합니다.

```text
Sponsorship

  This work was supported by the National Science Foundation under Grants
  IRI-9619339 and ITR-0086075. Any opinions, findings and conclusions or
  recommendations expressed in this material are those of the authors, and
  do not necessarily reflect the views of the National Science Foundation.

Copyright

Copyright (c) 2001 The Regents of the University of California. All Rights Reserved

Disclaimer

THE REGENTS OF THE UNIVERSITY OF CALIFORNIA MAKE NO REPRESENTATION OR
WARRANTIES WITH RESPECT TO THE CONTENTS HEREOF AND SPECIFICALLY DISCLAIM ANY
IMPLIED WARRANTIES OR MERCHANTABILITY OR FITNESS FOR ANY PARTICULAR PURPOSE.

Further, the Regents of the University of California reserve the right to
revise this software and/or documentation and to make changes from time to
time in the content hereof without obligation of the Regents of the University
of California to notify any person of such revision or change.

Use of Materials

The Regents of the University of California hereby grant users permission to
reproduce and/or use materials available therein for any purpose- educational,
research or commercial. However, each reproduction of any part of the
materials must include the copyright notice, if it is present.

In addition, as a courtesy, if these materials are used in published research,
this use should be acknowledged in the publication. If these materials are
used in the development of commercial products, the Regents of the University
of California request that written acknowledgment of such use be sent to:

     CIPIC- Center for Image Processing and Integrated Computing
     University of California
     1 Shields Avenue
     Davis, CA 95616-8553
```

### 함께 들어가는 Google Spherical Harmonics Library — Apache License 2.0

```text
Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

## marton78/pffft (커밋 e0bf595c98ded55cc457a371c1b29c8cab552628) — BSD 유사(FFTPACK 라이선스)

- 저장소: https://github.com/marton78/pffft
- 사용 범위: Phase G3-b, `YR_ENABLE_STEAM_AUDIO`일 때 Steam Audio의 FFT. 단정밀도 `pffft.c`·`pffft_common.c`만 컴파일합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
Copyright (c) 2020  Dario Mambro ( dario.mambro@gmail.com )
Copyright (c) 2019  Hayati Ayguen ( h_ayguen@web.de )
Copyright (c) 2013  Julien Pommier ( pommier@modartt.com )

Copyright (c) 2004 the University Corporation for Atmospheric
Research ("UCAR"). All rights reserved. Developed by NCAR's
Computational and Information Systems Laboratory, UCAR,
www.cisl.ucar.edu.

Redistribution and use of the Software in source and binary forms,
with or without modification, is permitted provided that the
following conditions are met:

- Neither the names of NCAR's Computational and Information Systems
Laboratory, the University Corporation for Atmospheric Research,
nor the names of its sponsors or contributors may be used to
endorse or promote products derived from this Software without
specific prior written permission.  

- Redistributions of source code must retain the above copyright
notices, this list of conditions, and the disclaimer below.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions, and the disclaimer below in the
documentation and/or other materials provided with the
distribution.

THIS SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING, BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE CONTRIBUTORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS WITH THE
SOFTWARE.
```

## google/flatbuffers v1.12.0 — Apache License 2.0

- 저장소: https://github.com/google/flatbuffers (태그 `v1.12.0`). 라이선스 전문: https://github.com/google/flatbuffers/blob/v1.12.0/LICENSE.txt
- 사용 범위: Phase G3-b, `YR_ENABLE_STEAM_AUDIO`일 때 Steam Audio의 직렬화. `flatc`는 빌드 때만 실행하고 배포물에는 헤더 전용 런타임만 들어갑니다. 소스 수정은 없습니다.

## freetype/freetype VER-2-13-3 — FreeType License(FTL, GPLv2와 이중 라이선스, FTL 선택)

- 저장소: https://github.com/freetype/freetype (태그 `VER-2-13-3`)
- 저작권: Copyright (C) 2006-2024 by David Turner, Robert Wilhelm, and Werner Lemberg (The FreeType Project)
- 사용 범위: ImGui 글꼴 렌더러(`imgui_freetype`, 컬러 이모지)로 에디터·플레이어에 정적으로 링크합니다. zlib·bzip2·PNG·HarfBuzz·Brotli는 끕니다. 소스 수정은 없습니다. FTL 3조에 따라 배포 문서에 "Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org). All rights reserved."를 밝힙니다.

아래는 그 저장소의 `docs/FTL.TXT` 전문입니다.

```text
                    The FreeType Project LICENSE
                    ----------------------------

                            2006-Jan-27

                    Copyright 1996-2002, 2006 by
          David Turner, Robert Wilhelm, and Werner Lemberg



Introduction
============

  The FreeType  Project is distributed in  several archive packages;
  some of them may contain, in addition to the FreeType font engine,
  various tools and  contributions which rely on, or  relate to, the
  FreeType Project.

  This  license applies  to all  files found  in such  packages, and
  which do not  fall under their own explicit  license.  The license
  affects  thus  the  FreeType   font  engine,  the  test  programs,
  documentation and makefiles, at the very least.

  This  license   was  inspired  by  the  BSD,   Artistic,  and  IJG
  (Independent JPEG  Group) licenses, which  all encourage inclusion
  and  use of  free  software in  commercial  and freeware  products
  alike.  As a consequence, its main points are that:

    o We don't promise that this software works. However, we will be
      interested in any kind of bug reports. (`as is' distribution)

    o You can  use this software for whatever you  want, in parts or
      full form, without having to pay us. (`royalty-free' usage)

    o You may not pretend that  you wrote this software.  If you use
      it, or  only parts of it,  in a program,  you must acknowledge
      somewhere  in  your  documentation  that  you  have  used  the
      FreeType code. (`credits')

  We  specifically  permit  and  encourage  the  inclusion  of  this
  software, with  or without modifications,  in commercial products.
  We  disclaim  all warranties  covering  The  FreeType Project  and
  assume no liability related to The FreeType Project.


  Finally,  many  people  asked  us  for  a  preferred  form  for  a
  credit/disclaimer to use in compliance with this license.  We thus
  encourage you to use the following text:

   """
    Portions of this software are copyright © <year> The FreeType
    Project (www.freetype.org).  All rights reserved.
   """

  Please replace <year> with the value from the FreeType version you
  actually use.


Legal Terms
===========

0. Definitions
--------------

  Throughout this license,  the terms `package', `FreeType Project',
  and  `FreeType  archive' refer  to  the  set  of files  originally
  distributed  by the  authors  (David Turner,  Robert Wilhelm,  and
  Werner Lemberg) as the `FreeType Project', be they named as alpha,
  beta or final release.

  `You' refers to  the licensee, or person using  the project, where
  `using' is a generic term including compiling the project's source
  code as  well as linking it  to form a  `program' or `executable'.
  This  program is  referred to  as  `a program  using the  FreeType
  engine'.

  This  license applies  to all  files distributed  in  the original
  FreeType  Project,   including  all  source   code,  binaries  and
  documentation,  unless  otherwise  stated   in  the  file  in  its
  original, unmodified form as  distributed in the original archive.
  If you are  unsure whether or not a particular  file is covered by
  this license, you must contact us to verify this.

  The FreeType  Project is copyright (C) 1996-2000  by David Turner,
  Robert Wilhelm, and Werner Lemberg.  All rights reserved except as
  specified below.

1. No Warranty
--------------

  THE FREETYPE PROJECT  IS PROVIDED `AS IS' WITHOUT  WARRANTY OF ANY
  KIND, EITHER  EXPRESS OR IMPLIED,  INCLUDING, BUT NOT  LIMITED TO,
  WARRANTIES  OF  MERCHANTABILITY   AND  FITNESS  FOR  A  PARTICULAR
  PURPOSE.  IN NO EVENT WILL ANY OF THE AUTHORS OR COPYRIGHT HOLDERS
  BE LIABLE  FOR ANY DAMAGES CAUSED  BY THE USE OR  THE INABILITY TO
  USE, OF THE FREETYPE PROJECT.

2. Redistribution
-----------------

  This  license  grants  a  worldwide, royalty-free,  perpetual  and
  irrevocable right  and license to use,  execute, perform, compile,
  display,  copy,   create  derivative  works   of,  distribute  and
  sublicense the  FreeType Project (in  both source and  object code
  forms)  and  derivative works  thereof  for  any  purpose; and  to
  authorize others  to exercise  some or all  of the  rights granted
  herein, subject to the following conditions:

    o Redistribution of  source code  must retain this  license file
      (`FTL.TXT') unaltered; any  additions, deletions or changes to
      the original  files must be clearly  indicated in accompanying
      documentation.   The  copyright   notices  of  the  unaltered,
      original  files must  be  preserved in  all  copies of  source
      files.

    o Redistribution in binary form must provide a  disclaimer  that
      states  that  the software is based in part of the work of the
      FreeType Team,  in  the  distribution  documentation.  We also
      encourage you to put an URL to the FreeType web page  in  your
      documentation, though this isn't mandatory.

  These conditions  apply to any  software derived from or  based on
  the FreeType Project,  not just the unmodified files.   If you use
  our work, you  must acknowledge us.  However, no  fee need be paid
  to us.

3. Advertising
--------------

  Neither the  FreeType authors and  contributors nor you  shall use
  the name of the  other for commercial, advertising, or promotional
  purposes without specific prior written permission.

  We suggest,  but do not require, that  you use one or  more of the
  following phrases to refer  to this software in your documentation
  or advertising  materials: `FreeType Project',  `FreeType Engine',
  `FreeType library', or `FreeType Distribution'.

  As  you have  not signed  this license,  you are  not  required to
  accept  it.   However,  as  the FreeType  Project  is  copyrighted
  material, only  this license, or  another one contracted  with the
  authors, grants you  the right to use, distribute,  and modify it.
  Therefore,  by  using,  distributing,  or modifying  the  FreeType
  Project, you indicate that you understand and accept all the terms
  of this license.

4. Contacts
-----------

  There are two mailing lists related to FreeType:

    o freetype@nongnu.org

      Discusses general use and applications of FreeType, as well as
      future and  wanted additions to the  library and distribution.
      If  you are looking  for support,  start in  this list  if you
      haven't found anything to help you in the documentation.

    o freetype-devel@nongnu.org

      Discusses bugs,  as well  as engine internals,  design issues,
      specific licenses, porting, etc.

  Our home page can be found at

    https://www.freetype.org


--- end of FTL.TXT ---
```

## ocornut/imgui v1.93.1-docking — MIT License

- 저장소: https://github.com/ocornut/imgui (태그 `v1.93.1-docking`, Phase G2-a에서 `v1.91.9-docking` → `v1.93.1-docking` 갱신)
- 저작권: Copyright (c) 2014-2026 Omar Cornut
- 사용 범위: `yunreal_editor`·`yunreal_player`·`yr_editor_overlay`의 디버그·편집 UI로 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
The MIT License (MIT)

Copyright (c) 2014-2026 Omar Cornut

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## BrutPitt/imGuIZMO.quat v4.0 — BSD 2-Clause License

- 저장소: https://github.com/BrutPitt/imGuIZMO.quat (태그 `v4.0`, 커밋 `f0328f070263c4e7f945e912319457db8e883ca2`)
- 저작권: Copyright (c) 2018-2024 Michele Morrone
- 사용 범위: Phase G2-a `yr_editor_overlay`(도구·디버그 오버레이 전용, 기본 꺼짐)가 3D 쿼터니언 회전·광원 방향 기즈모로 정적으로 링크합니다. 소스 수정은 없습니다.
- 비고: BSD 2-Clause 라이선스(허용 라이선스)입니다.

아래는 그 저장소의 `license.txt` 전문입니다.

```text
BSD 2-Clause License

Copyright (c) 2018-2024 Michele Morrone
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## CedricGuillemet/ImGuizmo (커밋 5b473bc) — MIT License

- 저장소: https://github.com/CedricGuillemet/ImGuizmo (커밋 `5b473bc30438dc128520b90b688745bca85c4a91`)
- 저작권: Copyright (c) 2016 Cedric Guillemet
- 사용 범위: `yunreal_editor`의 변환 기즈모로 정적으로 링크합니다. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
The MIT License (MIT)

Copyright (c) 2016 Cedric Guillemet

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Auburn/FastNoiseLite v1.1.1 — MIT License

- 저장소: https://github.com/Auburn/FastNoiseLite (태그 `v1.1.1` = 커밋 `7ccfbc16eb1c932568f177d63a9ba51d89bbe516`)
- 저작권: Copyright (c) 2020 Jordan Peck, Copyright (c) 2020 Contributors
- 사용 범위: 항목 211(Phase E1) 공용 노이즈 유틸. C++ 단일 헤더(`Cpp/FastNoiseLite.h`)를 `yr_core`(`engine/core/src/noise.cpp`)가 내려받기 전용(CPM `DOWNLOAD_ONLY`)으로 씁니다. 같은 커밋의 HLSL 포트(`HLSL/FastNoiseLite.hlsl`)를 수정 없이 `shaders/third_party/FastNoiseLite.hlsl`로 들여와 `shaders/vfx/noise_field.slang`이 GPU 노이즈 필드에 씁니다. 설정 시점에 두 HLSL 사본의 SHA-256(줄바꿈 정규화 후)이 같은지 `cmake/Dependencies.cmake`가 확인합니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
MIT License

Copyright(c) 2020 Jordan Peck (jordan.me2@gmail.com)
Copyright(c) 2020 Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## simdjson/simdjson 5.3.0(fastgltf가 내려받는 단일 파일 배포본) — Apache License 2.0

- 저장소: https://github.com/simdjson/simdjson
- 저작권: Copyright 2018-2025 The simdjson authors
- 사용 범위: fastgltf v1.0.2가 `FASTGLTF_DOWNLOAD_SIMDJSON ON`(기본값)으로 설정 시점에 단일 파일 배포본(`simdjson.h`/`simdjson.cpp`)을 내려받아 `fastgltf` 정적 라이브러리에 함께 빌드합니다. 이 문서 작성 시점에 받은 판은 5.3.0입니다. 소스 수정은 없습니다. Apache License 2.0 전문은 이 문서 맨 위 manifold 절에 있습니다.

## shader-slang/slang(Vulkan SDK 1.4.363.1 동봉) — Apache License 2.0 with LLVM Exceptions

- 저장소: https://github.com/shader-slang/slang
- 저작권: Copyright (c) the Slang project contributors
- 사용 범위: 셰이더 컴파일러. `yr_asset`(셰이더 컴파일)이 Vulkan SDK의 `slang.lib`/`slang.dll`(SDK 1.4.363.1, Slang 2026.17)을 동적으로 링크해 런타임에 `.slang` 셰이더를 SPIR-V로 컴파일합니다. `slang.dll`을 바이너리와 함께 배포할 때는 이 고지와 Apache License 2.0 전문(manifold 절), LLVM 예외 조항(https://github.com/shader-slang/slang/blob/master/LICENSE)을 함께 넣어야 합니다. Vulkan SDK 구성 요소별 라이선스 목록은 SDK의 `Licenses/LICENSE.txt`가 가리키는 LunarG 라이선스 레지스트리에 있습니다.

## ycwdjb599-hub/ThreadFit (커밋 86bfe66) — MIT License (C++ 코어 일부 이식)

- 저장소: https://github.com/ycwdjb599-hub/ThreadFit (확인 커밋 `86bfe66`, 2026-12-20 생성·커밋 4개·단일 계정. 원저작 여부는 확인할 수 없어 출처 리스크로 기록한다: `docs/experiments/phase_e2/LOG.md`)
- 저작권: Copyright (c) 2026 ThreadFit contributors
- 사용 범위: 항목 212(Phase E2) 의복 솔버 비교. `ThreadFit/runtime/src`의 스칼라 경로(`Dynamics.h` `System::advance`·`project`·`solve`, `Inertia.inl` `FrameMotion`, `Contact.inl` `ContactSet`, `SweepBounds.inl`, `Flow.cpp` `collide`·층 지지 평면, `threadfit_materials/codec.py`·`materials.json`의 패널 파라미터 배치와 면 재질 값)를 C++23으로 옮겨 `engine/animation/src/garment_threadfit.cpp`·`garment_threadfit_part.inl`·`garment_internal.hpp`(`SweepBox`)에 두었다. 원본 파일·바이너리(`Cut.wasm`·DLL)·예제 에셋(`examples/ac03/sample/`, 재배포·상업 이용 금지)·파이썬 도구는 저장소에 넣지 않았다. 기능은 기본 꺼짐(라이브러리 API와 시험만)이다.

아래는 그 저장소 루트 `LICENSE`(그리고 같은 내용의 `ThreadFit/LICENSE`) 전문입니다.

```text
MIT License

Copyright (c) 2026 ThreadFit contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## EricLengyel/Transvoxel (커밋 51a494f) — MIT License

- 저장소: https://github.com/EricLengyel/Transvoxel (커밋 `51a494f03c5b024cd153b596bcc7152eb3cc93a6`), 출처: https://transvoxel.org/
- 저작권: Copyright (c) 2009 Eric Lengyel
- 사용 범위: 항목 213(Phase E3) 복셀 메싱. 표만 들어 있는 `Transvoxel.cpp`를 CPM `DOWNLOAD_ONLY`로 커밋 고정해 내려받고, `engine/voxel/src/transvoxel_tables.cpp`가 그 파일을 `#include`합니다(저장소에 사본 없음). 메셔(`engine/voxel/src/transvoxel_mesher.cpp`)는 자체 코드입니다. godot_voxel 저장소에 들어 있는 Transvoxel 표 사본은 쓰지 않습니다.

아래는 그 저장소의 `LICENSE` 전문입니다.

```text
MIT License

Copyright (c) 2009 Eric Lengyel

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## TokisanGames/Terrain3D (커밋 ea9067b) — MIT License (설계 참고, 코드 미포함)

- 저장소: https://github.com/TokisanGames/Terrain3D (커밋 `ea9067b`), 라이선스: https://github.com/TokisanGames/Terrain3D/blob/main/LICENSE.txt
- 사용 범위: 소스·셰이더·텍스처를 받거나 복사하지 않았습니다. 항목 213의 32레이어 컨트롤 맵(`shaders/pbr/terrain_material.slang`의 `YR_TERRAIN_CONTROL` 경로, `engine/runtime/src/runtime_terrain_control.cpp`)을 설계할 때 공개 문서의 방식(텍셀당 32비트에 기본/덧칠 재질 id·블렌드·구멍 비트를 담고 텍셀 4개를 쌍선형으로 섞는 구조)만 참고해 자체 코드로 새로 썼습니다.

## Zylann/godot_voxel (커밋 5c13111) — MIT License (설계 참고, 코드 미포함)

- 저장소: https://github.com/Zylann/godot_voxel (커밋 `5c13111`), 라이선스: https://github.com/Zylann/godot_voxel/blob/master/LICENSE.md
- 사용 범위: 코드·표·`thirdparty/` 내용을 받거나 복사하지 않았습니다. 항목 213의 `yr_voxel`(`engine/voxel`)을 설계할 때 청크 + LOD 링 + 워커 메싱 + 편집 재메싱 구조만 참고했습니다. 이 저장소의 Transvoxel 표 파일은 복제 제한 머리말이 있어 쓰지 않고, 위 EricLengyel/Transvoxel 원본을 씁니다.

## effekseer/Effekseer 1.80.8(릴리스 `1808`, C++ 런타임 패키지) — MIT License (선택 빌드 옵션)

- 저장소: https://github.com/effekseer/Effekseer (릴리스 `1808`, 커밋 `b570008`). 받는 파일: `EffekseerForCpp1.80.8.zip`(SHA-256 `4206c2b3704fee9f84331e18c7f80d061f7989910b1fada82c7857b2b5efc035`, CMake `URL_HASH`로 고정)
- 저작권: Copyright (c) 2011 Effekseer Project
- 사용 범위: 항목 214(Phase E4) 런타임 스파이크. CMake 옵션 `YR_ENABLE_EFFEKSEER`(기본 꺼짐)를 켤 때만 `src/Effekseer`·`EffekseerRendererCommon`·`EffekseerRendererLLGI`·`EffekseerRendererVulkan`과 그 안의 `3rdParty/LLGI`를 정적 링크합니다. glslang은 빌드하지 않습니다(`BUILD_VULKAN_COMPILER` 꺼짐, 패키지에 든 미리 컴파일된 SPIR-V만 씀). 패키지의 예제·샘플 이펙트(`Examples/`)는 쓰지 않습니다. `EffekseerRendererCommon`의 PNG 로더가 포함하는 `3rdParty/stb_effekseer/stb_image_effekseer.h`는 stb_image v2.25 개조본이며 nothings/stb 절과 같은 MIT(퍼블릭 도메인 이중) 조건입니다.

아래는 패키지의 `LICENSE.txt` 전문입니다.

```text
The MIT License (MIT)

Copyright (c) 2011 Effekseer Project

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### LLGI(Effekseer 패키지 `src/3rdParty/LLGI`) — zlib License

Effekseer의 Vulkan 렌더러가 쓰는 그래픽 추상화 계층입니다. 아래는 `src/3rdParty/LLGI/LICENSE` 전문입니다.

```text
Copyright (c) 2019 Altseed

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

   1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.

   2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.

   3. This notice may not be removed or altered from any source
   distribution.
```

### Effekseer Vulkan 런타임 고지(`LICENSE_RUNTIME_VULKAN.txt`)

Effekseer가 Vulkan 런타임 배포에 붙이라고 요구하는 고지 전문입니다. 이 안의 glslang 라이선스들은 glslang을 함께 빌드하는 배포를 위한 것이고, 이 저장소의 빌드에는 glslang 코드가 들어가지 않지만 원문 그대로 둡니다.

```text
The MIT License (MIT)

Copyright (c) 2011 Effekseer Project

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

glslang
========

Here, glslang proper means core GLSL parsing, HLSL parsing, and SPIR-V code
generation. Glslang proper requires use of a number of licenses, one that covers
preprocessing and others that covers non-preprocessing.

Bison was removed long ago. You can build glslang from the source grammar,
using tools of your choice, without using bison or any bison files.

Other parts, outside of glslang proper, include:

- gl_types.h, only needed for OpenGL-like reflection, and can be left out of
  a parse and codegen project.  See it for its license.

- update_glslang_sources.py, which is not part of the project proper and does
  not need to be used.

- the SPIR-V "remapper", which is optional, but has the same license as
  glslang proper

- Google tests and SPIR-V tools, and anything in the external subdirectory
  are external and optional; see them for their respective licenses.

--------------------------------------------------------------------------------

The core of glslang-proper, minus the preprocessor is licenced as follows:

--------------------------------------------------------------------------------
3-Clause BSD License
--------------------------------------------------------------------------------

//
// Copyright (C) 2015-2018 Google, Inc.
// Copyright (C) <various other dates and companies>
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions
// are met:
//
//    Redistributions of source code must retain the above copyright
//    notice, this list of conditions and the following disclaimer.
//
//    Redistributions in binary form must reproduce the above
//    copyright notice, this list of conditions and the following
//    disclaimer in the documentation and/or other materials provided
//    with the distribution.
//
//    Neither the name of 3Dlabs Inc. Ltd. nor the names of its
//    contributors may be used to endorse or promote products derived
//    from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
// FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
// COPYRIGHT HOLDERS OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
// INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
// BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
// LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
// LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
// ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//


--------------------------------------------------------------------------------
2-Clause BSD License
--------------------------------------------------------------------------------

Copyright 2020 The Khronos Group Inc

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.


--------------------------------------------------------------------------------
The MIT License
--------------------------------------------------------------------------------

Copyright 2020 The Khronos Group Inc

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.


--------------------------------------------------------------------------------
APACHE LICENSE, VERSION 2.0
--------------------------------------------------------------------------------

                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.


--------------------------------------------------------------------------------
GPL 3 with special bison exception
--------------------------------------------------------------------------------

   Bison implementation for Yacc-like parsers in C

   Copyright (C) 1984, 1989-1990, 2000-2015 Free Software Foundation, Inc.

   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <http://www.gnu.org/licenses/>.

   As a special exception, you may create a larger work that contains
   part or all of the Bison parser skeleton and distribute that work
   under terms of your choice, so long as that work isn't itself a
   parser generator using the skeleton or a modified version thereof
   as a parser skeleton.  Alternatively, if you modify or redistribute
   the parser skeleton itself, you may (at your option) remove this
   special exception, which will cause the skeleton and the resulting
   Bison output files to be licensed under the GNU General Public
   License without this special exception.

   This special exception was added by the Free Software Foundation in
   version 2.2 of Bison.

--------------------------------------------------------------------------------
================================================================================
--------------------------------------------------------------------------------

The preprocessor has the core licenses stated above, plus an additional licence:

/****************************************************************************\
Copyright (c) 2002, NVIDIA Corporation.

NVIDIA Corporation("NVIDIA") supplies this software to you in
consideration of your agreement to the following terms, and your use,
installation, modification or redistribution of this NVIDIA software
constitutes acceptance of these terms.  If you do not agree with these
terms, please do not use, install, modify or redistribute this NVIDIA
software.

In consideration of your agreement to abide by the following terms, and
subject to these terms, NVIDIA grants you a personal, non-exclusive
license, under NVIDIA's copyrights in this original NVIDIA software (the
"NVIDIA Software"), to use, reproduce, modify and redistribute the
NVIDIA Software, with or without modifications, in source and/or binary
forms; provided that if you redistribute the NVIDIA Software, you must
retain the copyright notice of NVIDIA, this notice and the following
text and disclaimers in all such redistributions of the NVIDIA Software.
Neither the name, trademarks, service marks nor logos of NVIDIA
Corporation may be used to endorse or promote products derived from the
NVIDIA Software without specific prior written permission from NVIDIA.
Except as expressly stated in this notice, no other rights or licenses
express or implied, are granted by NVIDIA herein, including but not
limited to any patent rights that may be infringed by your derivative
works or by other works in which the NVIDIA Software may be
incorporated. No hardware is licensed hereunder.

THE NVIDIA SOFTWARE IS BEING PROVIDED ON AN "AS IS" BASIS, WITHOUT
WARRANTIES OR CONDITIONS OF ANY KIND, EITHER EXPRESS OR IMPLIED,
INCLUDING WITHOUT LIMITATION, WARRANTIES OR CONDITIONS OF TITLE,
NON-INFRINGEMENT, MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, OR
ITS USE AND OPERATION EITHER ALONE OR IN COMBINATION WITH OTHER
PRODUCTS.

IN NO EVENT SHALL NVIDIA BE LIABLE FOR ANY SPECIAL, INDIRECT,
INCIDENTAL, EXEMPLARY, CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
TO, LOST PROFITS; PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF
USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) OR ARISING IN ANY WAY
OUT OF THE USE, REPRODUCTION, MODIFICATION AND/OR DISTRIBUTION OF THE
NVIDIA SOFTWARE, HOWEVER CAUSED AND WHETHER UNDER THEORY OF CONTRACT,
TORT (INCLUDING NEGLIGENCE), STRICT LIABILITY OR OTHERWISE, EVEN IF
NVIDIA HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
\****************************************************************************/
```

## microsoft/onnxruntime 1.32.0(Windows x64 릴리스 바이너리) — MIT License (선택 빌드 옵션)

- 저장소: https://github.com/microsoft/onnxruntime (릴리스 `v1.32.0`). 받는 파일: `onnxruntime-win-x64-1.32.0.zip`(SHA-256 `aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127`, CMake `URL_HASH`로 고정, `DOWNLOAD_ONLY`)
- 저작권: Copyright (c) Microsoft Corporation
- 사용 범위: 항목 215(Phase E5) `yr_audio_gen`의 음성 합성 추론. CMake 옵션 `YR_ENABLE_AUDIO_GEN`(기본 꺼짐)을 켤 때만 헤더를 쓰고, 빌드 산출물 옆 `onnxruntime/` 폴더에 `onnxruntime.dll`·`onnxruntime_providers_shared.dll`과 함께 패키지의 `LICENSE`·`ThirdPartyNotices.txt`를 배치합니다(`cmake/RuntimeDlls.cmake` `yr_deploy_onnxruntime`, `ThirdPartyNotices.txt`가 없으면 설정 오류). 링크 시점 의존은 없고 C API를 전체 경로로 동적 로드합니다. 바이너리를 배포할 때는 이 고지와 함께 패키지의 `ThirdPartyNotices.txt`(ONNX Runtime이 정적으로 포함한 제3자 구성 요소 고지, 약 341 KB)를 반드시 동봉해야 합니다.

아래는 패키지의 `LICENSE` 전문입니다.

```text
MIT License

Copyright (c) Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## hexgrad/Kokoro-82M(가중치, onnx-community/Kokoro-82M-v1.0-ONNX 변환본) — Apache License 2.0 (온디맨드 다운로드, 저장소·배포물 미포함)

- 모델: https://huggingface.co/hexgrad/Kokoro-82M (커밋 `f3ff357`), ONNX 변환본: https://huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX (커밋 `1939ad2`, `onnx/model_quantized.onnx` SHA-256 `fbae9257e1e05ffc727e951ef9b9c98418e6d79f1c9b6b13bd59f5c9028a1478`, 92,361,116 B)
- 사용 범위: 항목 215 `audio.tts`. 가중치·음성 팩(`af_heart`·`af_bella`·`am_michael`·`am_adam`)·`config.json`은 사용자가 처음 부를 때 `%LOCALAPPDATA%\YunReal\models`로 내려받아 SHA-256을 확인한 뒤 로컬에서만 씁니다. 저장소·빌드 산출물에는 넣지 않습니다. 항목 222부터 같은 파일 목록(URL·SHA-256·크기)이 `packs/packs.json`의 `pack:tts`에 있고, `yunreal setup --packs tts`로 미리 받을 수 있습니다(`scripts/check_packs.py`가 엔진 목록과 어긋나지 않는지 검사). **한국어 음성은 없습니다**(영어 음성만 사용, 한국어 입력은 거부). Apache License 2.0 전문은 이 문서 맨 위 manifold 절에 있습니다.

## hexgrad/misaki (커밋 fba1236) — Apache License 2.0 (G2P 규칙 C++ 이식, 사전은 온디맨드 다운로드)

- 저장소: https://github.com/hexgrad/misaki (커밋 `fba1236`)
- 저작권: Copyright hexgrad
- 사용 범위: 항목 215 `engine/audio_gen/src/g2p*.cpp`. 영어 G2P 규칙(`apply_stress`, 어간 `-s`·`-ed`·`-ing`, 고유명사 철자 읽기, 사전 확장, 숫자 읽기)을 C++23으로 다시 썼습니다(파생 저작물, 수정 사항: 파이썬 원본의 spaCy 품사 태깅과 espeak-ng 대체 경로를 쓰지 않고 미등록 단어는 거부하거나 철자로 읽음). 사전 `us_gold.json`(SHA-256 `dc414872…`)·`us_silver.json`(`de8f67be…`)은 커밋 고정 URL에서 로컬 캐시로 내려받고 저장소에 넣지 않습니다. espeak-ng(GPL-3.0)는 쓰지 않습니다. Apache License 2.0 전문은 manifold 절에 있습니다.

## mirli-ai/soundbox (커밋 6f5e0f9) — MIT License (설계 참고, 코드 미포함)

- 저장소: https://github.com/mirli-ai/soundbox
- 사용 범위: 항목 215 WAV 품질 게이트(`engine/audio_gen/src/wav_gate.cpp`·`generate.cpp`)가 "원시 출력과 후처리 출력을 따로 판정하고 실패하면 새 시드로 다시 생성" 패턴만 참고했습니다. 코드·모델 가중치는 가져오지 않았습니다(가중치는 저장소 `MODEL-WEIGHTS.md`에 따라 별도 라이선스).

## stabilityai/stable-audio-open-1.0(가중치, 커밋 f21265c) — Stability AI Community License (로컬 실험 전용, 저장소·엔진·배포물 미포함)

- 모델: https://huggingface.co/stabilityai/stable-audio-open-1.0 (게이트 저장소, 약관: https://huggingface.co/stabilityai/stable-audio-open-1.0/blob/main/LICENSE.md, 2024-07-05판)
- 사용 범위: 항목 217 로컬 실증(`docs/experiments/phase_e5/tools/e5_sao_generate.py`·`e5_sao_gate.py`)만. 오너가 약관에 동의한 계정으로 저장소 밖 임시 폴더에 받아 격리 venv(PyTorch·diffusers)에서 돌렸고, 측정이 끝난 뒤 지웠습니다. 엔진 코드·빌드 산출물·배포 번들에는 가중치도, 이 모델을 부르는 코드도 없습니다.
- 약관 요지: 연구·비상업 이용은 무료입니다. 상업 이용은 연 매출(계열사 합산) 미화 100만 달러 미만일 때만 무료이며 https://stability.ai/community-license 등록 의무가 있고, 넘으면 라이선스가 종료됩니다. 모델을 배포하면 약관 사본과 "This Stability AI Model is licensed under the Stability AI Community License, Copyright © Stability AI Ltd. All Rights Reserved" Notice, "Powered by Stability AI" 표시가 필요합니다. 출력물은 사용자 소유이며, 출력으로 다른 기반 생성 모델을 학습하는 것은 금지입니다. 결론과 수치는 `docs/experiments/phase_e5/LOG.md` 9절·`IMPOSSIBLE.md` 2-1에 있습니다(엔진 백엔드로 채택하지 않음).

## Donchitos/Claude-Code-Game-Studios (커밋 abc0de7) — MIT License (설계 참고, 코드·문구 미포함)

- 저장소: https://github.com/Donchitos/Claude-Code-Game-Studios
- 사용 범위: 항목 222 `yunreal-game-brief` 스킬(`.claude/skills/yunreal-game-brief/`)과 `scripts/brief_to_slice.py`가 "질문 한 라운드 → 한 페이지 게임 브리프(사용자 원문 보존, 추정 값 표시) → 첫 빌드" 흐름만 참고했습니다. 에이전트·스킬·템플릿 파일과 문구는 가져오지 않았고 설치하지도 않았습니다. 브리프 템플릿과 스킬 본문은 자체 작성입니다.

## landelare/ue5coro (커밋 d57fa1c) — BSD 3-Clause Clear License (설계 참고, 코드 미포함)

- 저장소: https://github.com/landelare/ue5coro (라이선스: https://github.com/landelare/ue5coro/blob/master/LICENSE.md)
- 사용 범위: 항목 221 `engine/coro`(C++23 코루틴 스케줄러)가 "게임 스레드에서만 재개, 잠재 액션(프레임·시간 대기), 취소 시 코루틴 프레임 파괴로 RAII 해제, 소유자 수명이 끝나면 자동 취소" 설계 패턴만 참고했습니다. Unreal 의존 코드는 가져오지 않았고 구현은 모두 자체 작성입니다. (작업 지시에는 MIT로 적혀 있었으나 저장소 라이선스는 BSD-3-Clause-Clear로 확인했습니다. 코드를 복사하지 않았으므로 고지 의무는 없지만 기록으로 남깁니다.)

## NVIDIA/Audio2Face-3D-SDK (커밋 1ca0f02) — MIT License (알고리즘 참고, 코드 미포함)

- 저장소: https://github.com/NVIDIA/Audio2Face-3D-SDK (라이선스: https://github.com/NVIDIA/Audio2Face-3D-SDK/blob/main/LICENSE.txt)
- 사용 범위: 항목 221 `packs/lipsync/tools/a2f_bake.py`가 SDK의 회귀 모델 파이프라인(오디오 창 배치, 스킨 애니메이터의 2단 지수 평활·얼굴 마스크, 블렌드셰이프 솔버의 정규화 행렬·BVLS)을 읽고 Python으로 다시 구현했습니다. SDK 코드는 복사하지 않았고 엔진 바이너리에 SDK가 들어가지 않습니다.

## nvidia/Audio2Face-3D-v2.3-Mark(가중치, 커밋 5451728) — NVIDIA Open Model License (온디맨드·로컬 전용, 저장소·엔진·배포물 미포함)

- 모델: https://huggingface.co/nvidia/Audio2Face-3D-v2.3-Mark (약관: https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/)
- 사용 범위: 항목 221 pack:lipsync 오프라인 베이크 도구만 로컬 모델 캐시(`%LOCALAPPDATA%/YunReal/models/a2f3d_v2.3_mark`)에서 읽습니다. 가중치는 Git에 커밋하지 않고 엔진·배포 번들에 넣지 않습니다. 베이크 결과(`*.yfacial.json` 키프레임)만 게임 데이터가 됩니다.
- 약관 요지: 상업·비상업 이용 가능, 파생 모델 생성 가능, 배포 시 약관 사본과 "Licensed by NVIDIA Corporation under the NVIDIA Open Model License" 고지 필요, 안전장치 우회 시 라이선스 종료. MIT/Apache/BSD가 아니므로 팩 매니페스트에서 `class: terms`, `requires_acceptance: true`로 둡니다.

## nvidia/Audio2Face-3D-v3.0(가중치, 커밋 b741327) — NVIDIA Open Model License (게이트, 로컬 전용, 저장소·엔진·배포물 미포함)

- 모델: https://huggingface.co/nvidia/Audio2Face-3D-v3.0 (약관: https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/)
- 사용 범위: 항목 225 `packs/lipsync/tools/a2f_bake.py --model v3.0`만 로컬 모델 캐시(`%LOCALAPPDATA%/YunReal/models/a2f3d_v3.0`)에서 읽습니다. 약관에 동의한 사용자가 본인 계정으로 직접 받으며 `yunreal setup`은 받지 않습니다. 가중치는 Git에 커밋하지 않고 엔진·배포 번들에 넣지 않습니다. 베이크 결과(`*.yfacial.json` 키프레임)만 게임 데이터가 됩니다.

## nvidia/Audio2Emotion-v2.2(가중치, 커밋 ce13583) — License Agreement for NVIDIA Audio2Emotion Model for Use with Audio2Face Project (게이트, 로컬 전용, 저장소·엔진·배포물 미포함)

- 모델: https://huggingface.co/nvidia/Audio2Emotion-v2.2 (약관은 저장소의 `LICENSE`)
- 사용 범위: 항목 225 `a2f_bake.py --emotion-auto`만 로컬 모델 캐시(`%LOCALAPPDATA%/YunReal/models/a2e_v2.2`)에서 읽고, 추정값은 Audio2Face-3D 네트워크의 감정 입력으로만 씁니다. Audio2Face와 함께 쓰는 용도로 한정되고 감정 인식 용도가 금지되어 있어 폴백 경로와 게임 로직에는 쓰지 않습니다.

## BenPyton/ProceduralDungeon — MIT License (설계 참고, 코드 미포함)

- 저장소: https://github.com/BenPyton/ProceduralDungeon
- 사용 범위: 항목 229 `engine/level_gen`(`yr_level_gen`)이 "정수 그리드 방 청크, 경계 문 소켓 타입 매칭, 점유 그리드 겹침 방지, 백트래킹 조립, 미연결 문 실벽 마감" 설계 패턴만 참고해 C++23으로 처음부터 구현했습니다. Unreal 의존 코드·에셋은 가져오지 않았습니다.

## aquanox/SubsystemBrowserPlugin — MIT License (설계 참고, 코드 미포함)

- 저장소: https://github.com/aquanox/SubsystemBrowserPlugin
- 사용 범위: 항목 229 `engine/inspector`(`yr_inspector`)가 "카테고리별 서브시스템 레지스트리, 타입 메타데이터(읽기/쓰기·범위·열거형) 기반 실시간 속성 조회/수정" 설계 패턴만 참고해 C++23으로 처음부터 구현했습니다. Unreal 의존 코드는 가져오지 않았습니다.

## OpenMOSS-Team/MOSS-SoundEffect-v2.0 — Apache License 2.0 (온디맨드 다운로드, 저장소·배포물 미포함)

- 가중치: https://huggingface.co/OpenMOSS-Team/MOSS-SoundEffect-v2.0 (`license: apache-2.0`, 게이트 없음, 커밋 `517659da401f2702565ddafda9379efc7ccfc6ab`). 코드: https://github.com/OpenMOSS/MOSS-TTS (Apache-2.0, 커밋 `6d24d68d3cb785c9ce8b627e18e1ae83c162c7f0`)
- 사용 범위: Phase G3-b `pack:sfx-core`. `scripts/sfx_core_gen.py`가 오프라인에서만 효과음 코어 텍스처를 만듭니다. 엔진은 가중치를 읽지 않습니다. 학습 데이터는 모델카드 설명만 확인했고 독립 검증하지 않았습니다.

## ACE-Step 1.5(코드 ACE-Music/ACE-Step-1.5, 가중치 GGUF 변환본 Serveurperso/ACE-Step-1.5-GGUF 커밋 666ac70) — MIT License (온디맨드 다운로드, 저장소·배포물 미포함)

- 원본: https://github.com/ACE-Music/ACE-Step-1.5 (`LICENSE`: MIT, Copyright (c) 2026 ACEStep), 모델카드 https://huggingface.co/ACE-Music/Ace-Step1.5 (`license: mit`). 변환본: https://huggingface.co/Serveurperso/ACE-Step-1.5-GGUF (`license: mit`, 같은 저작권 표시의 `LICENSE` 포함)
- 사용 범위: 항목 230 `pack:bgm`. DiT(XL SFT Q8_0 기본, turbo Q8_0 빠른 선택)·VAE·텍스트 인코더(Qwen3-Embedding-0.6B Q8_0 GGUF, 원 모델 https://huggingface.co/Qwen/Qwen3-Embedding-0.6B 은 Apache-2.0)를 로컬 모델 캐시에 받아 `scripts/bgm_gen.py`가 오프라인으로만 씁니다. LM 플래너 가중치는 받지 않습니다. 항목 232/233: 기본 품질 XL SFT DiT(`acestep-v15-xl-sft-Q8_0.gguf`, 원 모델 https://huggingface.co/ACE-Music/acestep-v15-xl-sft, `license: mit`)는 팩 설치에 포함됩니다. 학습 데이터는 모델카드의 설명(라이선스·저작권 없음·합성 데이터)만 확인했고 독립 검증하지 않았습니다.

## ACE-Music/acestep.cpp (커밋 ed53caf) + ServeurpersoCom/ggml (커밋 f3bc650) — MIT License (BGM 런타임, 모델 캐시에서 빌드, 저장소·엔진 바이너리 미포함)

- 저장소: https://github.com/ACE-Music/acestep.cpp (Copyright (c) 2023-2026 The acestep.cpp authors), https://github.com/ServeurpersoCom/ggml (Copyright (c) 2023-2026 The ggml authors)
- 사용 범위: 항목 230 `scripts/bgm_gen.py --build`가 고정 커밋을 받아 `ace-synth`만 Vulkan 백엔드로 빌드합니다. 함께 컴파일되는 vendor 코드는 yyjson(MIT), minimp3(CC0-1.0), 저장소 자체 MP3 인코더(MIT)이고, 소스 트리에 있는 cpp-httplib(MIT)는 `ace-synth`에 링크되지 않습니다.

## NVIDIA/game-agent-sdk — Apache License 2.0 (설계 참고, 코드 미포함)

- 저장소: https://github.com/NVIDIA/game-agent-sdk
- 사용 범위: 항목 230 `scripts/bgm_gen.py`의 호출 형태(생성 → 요청 → 결과 코드 → close)만 참고했습니다. 코드·모델은 가져오지 않았습니다.

## mikke89/RmlUi 6.3 — MIT License

- 저장소: https://github.com/mikke89/RmlUi (태그 `6.3`, 커밋 `ba95ffe8bfb6370efb2cdcca927eaad4710c5413`)
- 저작권: Copyright (c) 2008-2014 CodePoint Ltd, Shift Technology Ltd, and contributors; Copyright (c) 2019-2026 The RmlUi Team, and contributors
- 사용 범위: 항목 235 `yr_ui`(L2)가 정적 라이브러리(`rmlui_core`, `rmlui_debugger`)로 PRIVATE 링크합니다. `RMLUI_FONT_ENGINE=none`(FreeType 미사용, `yr::asset::build_msdf_atlas` + `stb_truetype` MIT 기반 커스텀 `Rml::FontEngineInterface` 사용), `RMLUI_THIRDPARTY_CONTAINERS=OFF`(표준 라이브러리 컨테이너만 사용), Lua·SVG·Lottie·샘플·테스트 비활성. 소스 수정은 없습니다.

아래는 그 저장소의 `LICENSE.txt` 전문입니다.

```text
MIT License

Copyright (c) 2008-2014 CodePoint Ltd, Shift Technology Ltd, and contributors
Copyright (c) 2019-2026 The RmlUi Team, and contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## FunAudioLLM/CosyVoice (커밋 06becc8) + Fun-CosyVoice3-0.5B-2512 가중치(커밋 29e01c4) — Apache License 2.0 (온디맨드·로컬 전용, 저장소·엔진·배포물 미포함)

- 코드: https://github.com/FunAudioLLM/CosyVoice (라이선스: https://github.com/FunAudioLLM/CosyVoice/blob/main/LICENSE), 가중치: https://huggingface.co/FunAudioLLM/Fun-CosyVoice3-0.5B-2512 (`license: apache-2.0`)
- 사용 범위: Phase G3-c `pack:tts-ko`. `yunreal setup`이 고정 커밋을 모델 캐시에 받아 오프라인 합성에만 씁니다. 코드를 저장소에 복사하지 않았습니다. `modelscope`·학습 파이프라인·`librosa`·`x-transformers`는 설치하지 않고 `packs/tts_ko/tools/compat.py`의 자체 구현·스텁으로 대신합니다. `ttsfrd`(비공개)·`wetext`는 쓰지 않습니다.

## shivammehta25/Matcha-TTS (커밋 dd9105b) — MIT License (CosyVoice 서브모듈, 모델 캐시 전용)

- 저장소: https://github.com/shivammehta25/Matcha-TTS (라이선스: https://github.com/shivammehta25/Matcha-TTS/blob/main/LICENSE)
- 사용 범위: CosyVoice가 디코더·flow matching·mel 계산 모듈만 가져다 씁니다. Matcha의 영어 텍스트 프런트엔드(`phonemizer` → espeak-ng, GPL-3.0)는 import하지 않고 설치하지도 않습니다.

## QwenLM/Qwen3-TTS (커밋 022e286) + Qwen3-TTS-12Hz 가중치 — Apache License 2.0 (선택 구성, 온디맨드·로컬 전용)

- 코드: https://github.com/QwenLM/Qwen3-TTS (라이선스: https://github.com/QwenLM/Qwen3-TTS/blob/main/LICENSE), 가중치: https://huggingface.co/Qwen/Qwen3-TTS-12Hz-0.6B-Base (`5d83992`), https://huggingface.co/Qwen/Qwen3-TTS-12Hz-0.6B-CustomVoice (`85e237c`), https://huggingface.co/Qwen/Qwen3-TTS-12Hz-1.7B-VoiceDesign (`5ecdb67`) — 모두 `license: apache-2.0`
- 사용 범위: `pack:tts-ko --with-optional`. 저장소의 `packs/tts_ko/voices/*.wav`는 VoiceDesign이 만든 합성 음성입니다. `librosa`·`soundfile`·`sox`·`gradio`는 설치하지 않고 자체 스텁을 씁니다.

## kresnik/wav2vec2-large-xlsr-korean (커밋 629c9a3) — Apache License 2.0 (강제 정렬 가중치, 온디맨드·로컬 전용)

- 모델: https://huggingface.co/kresnik/wav2vec2-large-xlsr-korean (`license: apache-2.0`). 학습 데이터 Zeroth-Korean은 CC BY 4.0(https://openslr.org/40/)이며 데이터는 받지 않습니다. 기반 모델 facebook/wav2vec2-large-xlsr-53도 Apache-2.0입니다.
- 사용 범위: `pack:tts-ko`의 `align_ko.py`(자막·립싱크 시각). CTC 정렬은 torchaudio `forced_align`(BSD-2)을 씁니다. MFA·WhisperX·MMS_FA(CC BY-NC)는 쓰지 않습니다.

## pack:tts-ko Python 환경 (모델 캐시의 venv, 저장소·배포물 미포함)

- 전체 고정 목록: https://github.com/peace03/YunReal/tree/main/packs/tts_ko (`requirements-cosyvoice3.txt`, `requirements-qwen3.txt`, `--no-deps` 설치)
- 대부분 MIT·BSD·Apache-2.0입니다. 예외: `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT), `regex`(Apache-2.0 AND CNRI-Python), `pillow`(MIT-CMU), `typing-extensions`(PSF-2.0), `llvmlite`(BSD-2 + LLVM Apache-2.0 WITH LLVM-exception). PyTorch cu126 휠(BSD-3)은 NVIDIA CUDA·cuDNN 런타임 라이브러리를 NVIDIA 약관으로 함께 담습니다(허용 라이선스 아님, GPU 추론에 필요). NumPy·SciPy 휠은 OpenBLAS(BSD)와 GCC 런타임(GPL-3.0 WITH GCC-exception)을 담습니다. GPL 라이브러리(espeak-ng 등)와 LGPL 파이썬 패키지(soxr·libsndfile·frozendict)는 설치하지 않습니다.


## facebook/zstd v1.6.0 — BSD-3-Clause License

- 저장소: https://github.com/facebook/zstd (태그 `v1.6.0`, 커밋 `916e8e70b33317d469a41ee837e47317807815c8`)
- 저작권: Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.
- 라이선스 선택: Zstandard는 BSD-3-Clause와 GPLv2 이중 라이선스로 배포되며, YunReal은 **BSD-3-Clause** 라이선스를 선택해 정적 라이브러리(`libzstd_static`)로 `yr_vfs`에 PRIVATE 링크합니다.
- 보안 고정: `CVE-2026-124851`(v1.5.1–v1.5.7 스트리밍 압축 해제 정보 유출 취약점, v1.6.0에서 수정) 대응을 위해 `cmake/CheckZstdVersion.cmake`와 `static_assert(ZSTD_VERSION_NUMBER >= 10600)`로 1.6.0 미만 버전을 거부합니다.

```text
BSD License

For Zstandard software

Copyright (c) Meta Platforms, Inc. and affiliates. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

 * Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

 * Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

 * Neither the name Facebook, nor Meta, nor the names of its contributors may
   be used to endorse or promote products derived from this software without
   specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## NVIDIA/libdeflate (커밋 8ba9502) — MIT License / Apache License 2.0

- 저장소: https://github.com/NVIDIA/libdeflate (커밋 `8ba9502fb30d2bf728592d121f0d402e40c8cb05`, Microsoft DirectStorage GDeflate 참조 서브모듈)
- 저작권: Copyright 2016 Eric Biggers (MIT); Copyright (c) 2020-2022 NVIDIA CORPORATION & AFFILIATES (Apache-2.0, GDeflate 확장)
- 사용 범위: Phase G4-a `yr_vfs`(L2)의 GDeflate 1.0(64 KiB 타일, 32 병렬 비트스트림) CPU 압축·참조 압축 해제(`yr_libdeflate_gdeflate` 정적 링크).

```text
Copyright 2016 Eric Biggers

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

SPDX-FileCopyrightText: Copyright (c) 2020, 2021, 2022 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
SPDX-License-Identifier: Apache-2.0
```

## microsoft/DirectStorage GDeflate Shader (커밋 1a68f63) — Apache License 2.0

- 저장소: https://github.com/microsoft/DirectStorage (`GDeflate/shaders/GDeflate.hlsl`, `tilestream.hlsl`, 커밋 `1a68f632f0c88cb69d393b02343d0f5bddc932a7`)
- 저작권: Copyright (c) 2020, 2021, 2022 NVIDIA CORPORATION & AFFILIATES; Copyright (c) Microsoft Corporation. All rights reserved.
- 사용 범위: Phase G4-a 벤더 중립 Vulkan 컴퓨트 셰이더 폴백(`shaders/vfs/gdeflate_decompress.slang`)으로 포팅·배치화(단일 디스패치, 압축 크기 내림차순 정렬, 벤더별 wave intrinsic 미의존). Apache-2.0 원문은 상단 `elalish/manifold` 항목과 동일합니다.
- 라이선스 원문: https://github.com/microsoft/DirectStorage/blob/main/GDeflate/GDeflate/LICENSE

## LoupVaillant/Monocypher 4.0.3 — BSD-2-Clause / CC0-1.0

- 저장소: https://github.com/LoupVaillant/Monocypher (태그 `4.0.3`, 커밋 `ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f`)
- 저작권: Copyright (c) 2017-2023 Loup Vaillant; Copyright (c) 2017-2019 Michael Savage; Copyright (c) 2017-2023 Fabio Scotoni
- 사용 범위: Phase G4-a `yr_vfs`(L2)의 `.pak` 매니페스트 Ed25519 전자서명·검증 및 엔트리 BLAKE2b-256 무결성 해시(`yr_monocypher` 정적 링크, BSD-2-Clause 선택).

```text
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## getsentry/crashpad (b4466c07) — Apache License 2.0

- 저장소: https://github.com/getsentry/crashpad (커밋 `b4466c079d6031223049b12f481d9d32c467c235`, Sentry Native 0.17.8이 고정한 커밋)
- 저작권: Copyright The Crashpad Authors
- 사용 범위: Phase G4-b `engine/crash`(클라이언트 라이브러리와 별도 프로세스 `yr_crash_handler.exe`). 업로드 URL 없이 시작하고 데이터베이스 업로드를 끕니다. Sentry SDK는 쓰지 않습니다. 소스 수정 없음.
- 함께 컴파일되는 구성 요소: mini_chromium(BSD-3-Clause), zlib(zlib), mpack(MIT), getopt(퍼블릭 도메인).

```text
Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

### mini_chromium — BSD-3-Clause

```text
// Copyright 2006-2008 The Chromium Authors
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//    * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//    * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//    * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### zlib — zlib License

```text
version 1.2.12, March 27th, 2022

Copyright (C) 1995-2022 Jean-loup Gailly and Mark Adler

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

### mpack — MIT

```text
The MIT License (MIT)

Copyright (c) 2015-2021 Nicholas Fraser and the MPack authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### getopt — Public domain

```text
Copyright (C) 1997 Gregory Pietsch

[These files] are hereby placed in the public domain without restrictions. Just
give the author credit, don't claim you wrote it or prevent anyone else from
using it.
```

## nv-tlabs/kimodo v1.2 (커밋 0c967d38) — Apache License 2.0 (모델 캐시 전용)

- 저장소: https://github.com/nv-tlabs/kimodo (태그 `v1.2`, 라이선스: https://github.com/nv-tlabs/kimodo/blob/v1.2/LICENSE)
- 사용 범위: Phase H-c `pack:motion`. `yunreal setup --packs motion`이 고정 커밋을 모델 캐시(`src/kimodo`)에 받아 오프라인 텍스트→모션 생성에만 씁니다. 저장소에 코드를 복사하지 않았습니다. 업스트림 선택 의존성 중 `av`(FFmpeg LGPL/GPL), `MotionCorrection`(Eigen MPL-2.0), `gradio`, `gradio_client`, `boto3`, `trimesh`, `scenepic`, `bvhio`, `viser`, `py-soma-x`는 설치하지 않습니다.

## nvidia/Kimodo-SOMA-RP-v1.2 (커밋 0e3c8902) — NVIDIA Open Model License (가중치, 온디맨드·로컬 전용)

- 모델: https://huggingface.co/nvidia/Kimodo-SOMA-RP-v1.2 (약관: https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/)
- 사용 범위: `pack:motion` 오프라인 확산 모델 가중치(1.13 GB, 게이트 없음). 상업 이용과 파생 모델이 허용되며 NVIDIA는 생성 출력물의 소유권을 주장하지 않습니다. MIT·Apache·BSD가 아니므로 `packs/packs.json`에서 대화형 동의(`requires_acceptance: true`)를 요구하고 로컬 캐시에만 두며 Git·배포 번들에 넣지 않습니다.

## meta-llama/Meta-Llama-3-8B-Instruct (커밋 8afb486c) — Meta Llama 3 Community License (2024-04-18) + Acceptable Use Policy (게이트, 로컬 전용)

Meta Llama 3 is licensed under the Meta Llama 3 Community License, Copyright © Meta Platforms, Inc. All Rights Reserved.

**Built with Meta Llama 3**

- 모델: https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct (라이선스: https://raw.githubusercontent.com/meta-llama/llama3/main/LICENSE, 사용 정책: https://raw.githubusercontent.com/meta-llama/llama3/main/USE_POLICY.md)
- 사용 범위: Phase H-c2 `pack:motion`의 공식 텍스트 인코더 기반 모델. 소유자가 모델 페이지에서 Meta 약관을 직접 승인받은 뒤 `packs/motion/tools/fetch_text_encoder.py`로만 받습니다(미러·재업로드 사용 금지). 저장소·배포물에 포함하지 않습니다.
- 의무(요약, 원문이 우선): Llama Materials나 파생물을 배포하면 라이선스 사본을 함께 주고 관련 웹사이트·UI·제품 문서에 "Built with Meta Llama 3"를 눈에 띄게 표시하며 위 Notice 문구를 보관합니다. Llama 3로 학습·개선해 배포하는 모델 이름은 "Llama 3"로 시작해야 합니다. 사용 정책과 관련 법을 지키고, 자료나 그 출력으로 다른 대규모 언어 모델을 개선하지 않습니다. 2024-04-18 기준 월간 활성 사용자 7억 명을 넘으면 Meta의 별도 라이선스가 필요합니다.

## McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp (커밋 31474e39) · -mntp-supervised (커밋 baa8ebf0) — MIT License (LoRA 어댑터, 온디맨드·로컬 전용)

- 모델: https://huggingface.co/McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp , https://huggingface.co/McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp-supervised (`license: mit`, 코드 https://github.com/McGill-NLP/llm2vec `LICENSE`: MIT, Copyright (c) 2024 McGill NLP)
- 사용 범위: `pack:motion` 텍스트 인코더의 LoRA 어댑터(각 168 MB). 위 Llama 3 위에서만 동작하므로 Llama 3 약관이 함께 적용됩니다. 학습 데이터는 모델 카드에 설명이 없어 검증하지 못했습니다.

## bitsandbytes 0.51.0 — MIT License (선택, `--with-optional`, 모델 캐시 venv)

- 저장소: https://github.com/bitsandbytes-foundation/bitsandbytes (`LICENSE`: MIT, Copyright (c) Facebook, Inc. and its affiliates.)
- 사용 범위: `motion_gen.py --quant int8|nf4`의 CPU 양자화. 저장소·배포물 미포함.

## pack:motion Python 환경 (모델 캐시의 venv, 저장소·배포물 미포함)

- 전체 고정 목록: `packs/motion/requirements.txt` (`--no-deps` 설치, 라이선스 감사: `docs/experiments/phase_h_c/LOG.md`, 참고 URL: https://github.com/nv-tlabs/kimodo)
- 대부분 MIT·BSD·Apache-2.0입니다. 예외: `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT), `regex`(Apache-2.0 AND CNRI-Python), `typing-extensions`(PSF-2.0). PyTorch `cu126` 휠(BSD-3)은 NVIDIA CUDA·cuDNN 런타임 라이브러리를 NVIDIA 약관으로 함께 담습니다. NumPy·SciPy 휠은 OpenBLAS(BSD)와 GCC 런타임(GPL-3.0 WITH GCC-exception)을 담습니다. `av`(FFmpeg LGPL/GPL)와 `MotionCorrection`(Eigen MPL-2.0)은 설치하지 않습니다.

## syoyo/tinyexr v1.0.13 — BSD 3-Clause License

- 저장소: https://github.com/syoyo/tinyexr (태그 `v1.0.13`, 커밋 `4946b5d92e13bcc8102ac2c8efd129596a90bf75`)
- 사용 범위: Phase H-a. Poly Haven EXR HDRI를 `.hdr`로 바꿀 때만 씁니다(`engine/asset/src/polyhaven_exr.cpp`). `tinyexr.cc`와 `deps/miniz/miniz.c`(MIT)를 정적 링크하며 소스 수정은 없습니다. 최신 v3.5.0(C11 재작성)은 이 MSVC에서 빌드되지 않아(`safec.h` 구문 오류, `cl.exe` 내부 컴파일러 오류) 1.x 마지막 태그를 씁니다.

아래는 `tinyexr.h`의 라이선스 고지(내장 OpenEXR 코드 BSD-3-Clause 포함)와 `deps/miniz/LICENSE` 전문입니다.

```text
/*
Copyright (c) 2014 - 2021, Syoyo Fujita and many contributors.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:
    * Redistributions of source code must retain the above copyright
      notice, this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above copyright
      notice, this list of conditions and the following disclaimer in the
      documentation and/or other materials provided with the distribution.
    * Neither the name of the Syoyo Fujita nor the
      names of its contributors may be used to endorse or promote products
      derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL <COPYRIGHT HOLDER> BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

// TinyEXR contains some OpenEXR code, which is licensed under ------------

///////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2002, Industrial Light & Magic, a division of Lucas
// Digital Ltd. LLC
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
// *       Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
// *       Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
// *       Neither the name of Industrial Light & Magic nor the names of
// its contributors may be used to endorse or promote products derived
// from this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
///////////////////////////////////////////////////////////////////////////

// End of OpenEXR license
```

```text
Copyright 2013-2014 RAD Game Tools and Valve Software
Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC

All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## notofonts/noto-cjk — Noto Sans KR Regular 2.004 (커밋 f8d15753) — SIL Open Font License 1.1 (글꼴)

- 저작권: © 2014-2021 Adobe (http://www.adobe.com/). Noto는 Google Inc.의 상표입니다. 글꼴 파일에 Reserved Font Name 선언은 없습니다.
- 파일: `assets/fonts/noto_sans_kr/NotoSansKR-Regular.otf` (4,644,748바이트, SHA-256 `69975a0ac8472717870aefeab0a4d52739308d90856b9955313b2ad5e0148d68`). 업스트림 `Sans/SubsetOTF/KR/NotoSansKR-Regular.otf`(커밋 `f8d157532fbfaeda587e826d4cd5b21a49186f7c`)를 **수정하지 않고** 담았습니다. 라이선스 원문은 같은 폴더의 `OFL.txt`입니다.
- 사용 범위: Dear ImGui 도구 화면(`engine/editor_overlay`, `apps/yunreal_editor`)의 한글 글꼴로 쓰고(Phase I-3), 오프라인 비교 페이지(`engine/asset/src/split_compare.cpp`)에 수정하지 않은 파일을 저작권·OFL 표시와 함께 내장합니다. 게임 화면(RmlUi·플레이어 HUD)은 쓰지 않습니다.
- OFL 1.1 의무: 글꼴만 따로 팔지 않고, 재배포할 때 저작권 표시와 라이선스 전문을 함께 둡니다. 글꼴을 고치면 같은 OFL로 배포해야 합니다. 이 글꼴로 만든 화면·문서에는 OFL이 적용되지 않습니다.

```text
This Font Software is licensed under the SIL Open Font License,
Version 1.1.

This license is copied below, and is also available with a FAQ at:
http://scripts.sil.org/OFL

-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font
creation efforts of academic and linguistic communities, and to
provide a free and open framework in which fonts may be shared and
improved in partnership with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded,
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply to
any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software
components as distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to,
deleting, or substituting -- in part or in whole -- any of the
components of the Original Version, by changing formats or by porting
the Font Software to a new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed,
modify, redistribute, and sell modified and unmodified copies of the
Font Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components, in
Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the
corresponding Copyright Holder. This restriction only applies to the
primary font name as presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created using
the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```

## VAST-AI-Research/UniRig (커밋 6793c664) · VAST-AI/UniRig (리비전 36842e2b) — MIT License (pack:autorig, 온디맨드·로컬 전용)

자동 리깅 코드와 가중치. `src/model/michelangelo/`(GPL-3.0)는 sparse checkout에서 제외해 받지 않습니다. 저장소·배포물에 업스트림 코드나 가중치는 없습니다. 함께 쓰는 `src/model/pointcept`는 MIT입니다.

## maria-korosteleva/GarmentCode (커밋 3b3c23cf) — MIT License (pack:garment, 로컬 전용)

`samples/skyline42/garments/*.garment.json`은 이 프로그램에 우리 캐릭터의 치수를 넣어 만든 패턴 데이터입니다(코드 미포함). 재봉 패턴 프로그램만 씁니다. Warp 포크·CGAL(GPL)·CairoSVG(LGPL)·libigl·SMPL 기반 몸 메시는 설치·다운로드하지 않습니다.

## microsoft/TRELLIS (커밋 193e0502) · TRELLIS-image-large (리비전 25e0d31f) — MIT License (pack:mesh-gen, 로컬 전용)

메시 경로만 씁니다. nvdiffrast·nvdiffrec·diff-gaussian-rasterization·diffoctreerast(연구용 조건)와 easydict(LGPL-3.0)는 설치하지 않습니다. Inria 비상업 조건의 Gaussian Splatting 코드가 있는 `trellis/representations/gaussian`(과 `trellis/renderers`)은 체크아웃에서 제외합니다.

## facebookresearch/dinov2 (커밋 7764ea0f) — Apache-2.0 (pack:mesh-gen 조건 인코더, 로컬 전용)

백본 코드와 ViT-L/14 reg4 가중치. https://github.com/facebookresearch/dinov2/blob/main/LICENSE

같은 저장소에는 비상업 조건의 Cell-DINO 코드(CC BY-NC)와 X-Ray DINO 코드(연구 전용)도 있습니다. 이 코드는 Apache-2.0이 아니므로 `cell_dino`·`xray_dino` 폴더, 이들을 import하는 `hubconf.py`, CC BY-NC 파일이 있는 `dinov2/utils`를 체크아웃에서 제외하고 `dinov2.hub.backbones`를 직접 import합니다.

## MaxtirError/FlexiCubes (커밋 815e075a) — Apache-2.0 (pack:mesh-gen, 로컬 전용)

메시 추출기. 저장소·배포물 미포함.

## pack:autorig · pack:mesh-gen · pack:garment Python 환경 (모델 캐시의 venv, 저장소·배포물 미포함)

버전은 각 `packs/<pack>/requirements.txt`에 고정합니다. torch 2.4.1(BSD-3, CUDA DLL은 NVIDIA EULA), spconv(Apache-2.0), torch_scatter(MIT), transformers(Apache-2.0), numpy·scipy(BSD-3), trimesh(MIT), xatlas(MIT), fast-simplification(MIT), svgpathtools·svgwrite(MIT), pillow(MIT-CMU), pywin32(PSF) 등. 전이 의존성 중 `certifi`(MPL-2.0)와 `tqdm`(MPL-2.0 AND MIT)은 허용 목록 밖의 파일 단위 카피레프트이며, 사용자 캐시에만 설치하고 재배포하지 않습니다.

## Rare-Works/game-assets 0.65.0 — MIT License (개발용 MCP, 저장소·배포물 미포함)

`.mcp.json`과 새 프로젝트 템플릿이 `uvx game-assets==0.65.0`으로 실행합니다. 코드를 복사하지 않았습니다. 이 도구로 내려받는 에셋은 에셋마다 라이선스가 따로 있습니다(기본 CC0, CC-BY는 승인 시 크레딧 표시). https://github.com/Rare-Works/game-assets/blob/v0.65.0/LICENSE

## thekesslereffect/groomlab v0.55.0 (커밋 0f6bf2f3) — Apache License 2.0

- 저장소: https://github.com/thekesslereffect/groomlab (태그 `v0.55.0`, 커밋 `0f6bf2f3435fe94e5572fac576a6fb38233905d1`)
- 저작권: Copyright 2026 Nick Rutlinh
- 사용 범위: Phase J-1 가닥 머리카락의 컬 수식. `engine/animation/src/hair_curl.hpp`·`hair_curl.cpp`가 업스트림 `engine/core`의 컬 연산자·위상·프레임 코드를 C++23/glm으로 고쳐 옮긴 것입니다(수정한 파일이며, 바꾼 내용은 파일 머리말에 있습니다).
- 가져오지 않은 것: GPL-3.0-or-later인 Blender 애드온(`hosts/blender/addon/`), CC BY 4.0 샘플 에셋, 이름·로고 상표. 파일은 Apache-2.0인 것만 하나씩 받았습니다.
- 라이선스 본문은 표준 Apache License 2.0과 같습니다. 전문은 이 문서 맨 위 manifold 절에 있습니다.

아래는 업스트림 `NOTICE` 전문입니다.

```text
GroomLab
Copyright 2026 Nick Rutlinh

This product is licensed under the Apache License, Version 2.0 (see LICENSE), except for the
Blender add-on in hosts/blender/addon/, which is licensed under the GNU General Public License,
version 3 or (at your option) any later version (see hosts/blender/addon/LICENSE). Sample assets
published as such (for example the wolf sample groom) carry their own license, stated beside them
(CC BY 4.0 for the wolf).

GroomLab includes or builds against third-party software, each under its own license. See
THIRD_PARTY_NOTICES.md (the source tree) and THIRD_PARTY_NOTICES.txt (the notices shipped with
GroomLab's binaries).

Trademarks: GroomLab and the GroomLab logo are trademarks of Nick Rutlinh; the Apache License does
not grant permission to use them (see its section 6 and https://getgroomlab.com/press). Autodesk, Maya and Arnold are trademarks of Autodesk, Inc. RenderMan is a trademark
of Pixar. Unreal Engine is a trademark of Epic Games, Inc. Blender is a trademark of the Blender
Foundation. Unity is a trademark of Unity Technologies. The Arnold and RenderMan logos on
GroomLab's website belong to their owners and are used only to say that GroomLab works with those
renderers; they are not covered by GroomLab's license. GroomLab is not affiliated with or endorsed
by any of these companies.
```

## baitouwuya/any-hair v1.3.0 (커밋 77e1a58f) — Apache License 2.0

- 저장소: https://github.com/baitouwuya/any-hair (AnyHair, 태그 `v1.3.0`, 커밋 `77e1a58f20c695d42f1124364e97740c1180e09f`)
- 저작권: Copyright 2026 baitouwuya
- 사용 범위: Phase J-1 가닥 머리카락의 두피 결 방향(가마 소용돌이·가르마)과 머리 표면에서 띄우는 방식. `engine/animation/src/hair_growth.cpp`의 일부가 업스트림 `native/src/geodesic_and_clumps.cpp`·`spatial_and_manifold.cpp`를 고쳐 옮긴 것입니다(수정한 파일이며, 바꾼 내용은 파일 머리말에 있습니다).
- 업스트림에 NOTICE 파일은 없습니다.
- **라이선스 본문 차이**: README와 `blender_manifest.toml`은 Apache-2.0(`SPDX:Apache-2.0`)이라고 선언하지만, 저장소의 `LICENSE` 본문은 표준 문구와 조금 다릅니다(4(d)항, 6항 끝, 7항 끝, 9항을 바꿔 씀). GitHub도 이 파일을 Apache-2.0으로 인식하지 못합니다(`NOASSERTION`). 허용 범위를 좁히는 조항은 보이지 않았습니다. 그대로 확인할 수 있도록 업스트림 전문을 싣습니다.

```text
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the NOTICE file, excluding those
          notices that do not pertain to any part of the NOTICE file,
          in at least one of the following places: within a NOTICE file
          distributed as part of the Derivative Works; within the Source
          form or documentation, if provided along with the Derivative
          Works; or, within a display generated by the Derivative Works,
          if and wherever such third-party notices normally appear. The
          contents of the NOTICE file are for informational purposes only
          and do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE file from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the Work.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      origin of the Work and assume any risks associated with your use of
      the Work.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Liability. While redistributing the Work or
      Derivative Works thereof, You may choose to offer, and charge a
      fee for, acceptance of support, warranty, or liability obligations
      and/or rights consistent with this License. However, in accepting
      such obligations, You may act only on Your own behalf and on Your
      sole responsibility, and not on behalf of any other Contributor,
      and only if You agree to indemnify, defend, and hold each
      Contributor harmless for any liability incurred by, or claims
      against, such Contributor by reason of your acceptance of any such
      warranty or liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright 2026 baitouwuya

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
```

## facebookresearch/MHR v1.2.2 (커밋 137525d1f27011afe65e475b9b3071518d43f954) — Apache License 2.0 (pack:body, 코드와 모델 데이터)

- 저장소: https://github.com/facebookresearch/MHR (Momentum Human Rig)
- 저작권 고지(소스 머리말 그대로): `Copyright (c) Meta Platforms, Inc. and affiliates.`
- 코드: `mhr/_torch_rig.py`·`mhr/_rig_schema.py`의 뼈대 계산과 스키닝을 PyTorch에서 NumPy로 고쳐 `packs/body/tools/mhr_rig.py`에 옮겼습니다. 바꾼 점은 그 파일 머리말에 적었습니다.
- 모델 데이터: v1.2.2 릴리스의 `mhr-assets-v1-common.zip`, `mhr-assets-v1-lod1.zip`, `mhr-assets-v1-lod3.zip`. `yunreal setup --packs body`가 로컬 모델 캐시에만 받으며 저장소에는 없습니다. **데이터 묶음마다 `LICENSE.txt`가 들어 있고, 저장소 `LICENSE`와 SHA-256이 같습니다**(`cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30`, 2026-12-26 확인). 로그인·약관 동의 없이 받습니다.
- Phase J-2b: 자세 보정 네트워크(`mhr/mhr.py`의 pose correctives)의 계산을 NumPy로 고쳐 `packs/body/tools/mhr_correctives.py`에 옮겼습니다. 가중치는 저장소에 없고, `--correctives`가 만드는 `.correctives.bin`은 모델 데이터의 파생물입니다. `packs/body/data/mhr_lod1_uv.txt`는 MHR LOD 1의 면 구성에 맞춰 YunReal이 새로 만든 UV 배치이며 정점 위치는 들어 있지 않습니다.
- 업스트림에 NOTICE 파일은 없습니다(2026-12-26 확인). 그래서 4(d)항으로 옮길 고지는 없고, 위 저작권 고지와 아래 전문을 유지합니다.
- `mhr_body.py`가 만든 `.source.json`과 그것으로 만든 캐릭터(`.glb`)는 이 모델 데이터의 파생물입니다. 게임에 넣어 배포할 때 이 절(저작권 고지, 라이선스 전문, 변경 사실)을 함께 넣으십시오. Conditioner가 쓰는 `<이름>.provenance.json`에 출처·라이선스·변경 내용이 남습니다.
- 받거나 쓰지 않은 것: SMPL / SMPL-X 모델과 `tools/mhr_smpl_conversion`(SMPL은 별도 비상업 라이선스), PyMomentum, SAM 3D Body.

아래는 MHR 저장소와 데이터 묶음의 `LICENSE` 전문입니다.

```text
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

   Copyright [yyyy] [name of copyright owner]

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.

## Prithvi-Web/cinematic-city-blender (커밋 2ccee28e) — MIT License

- 저장소: https://github.com/Prithvi-Web/cinematic-city-blender (커밋 `2ccee28e9e1f2a609a56d9a3f1ad071a34b1f010`)
- 저작권: Copyright (c) 2026 the Cinematic City Blender contributors
- 사용 범위: `tools/matchmove/photo_match.py`(lens·level·sun 계산법을 numpy로 재작성)와 `yunreal-quality-loop`의 `references/photo-match.md`(3·8·9·14장 요점). 원본 파일·미디어·장면 데이터는 포함하지 않으며 엔진 바이너리에 링크되지 않습니다.

```text
MIT License

Copyright (c) 2026 the Cinematic City Blender contributors

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## Rare-Works/game-assets — LOD 검사·텍스처 추정 (커밋 95e644cd) — MIT License

- 저장소: https://github.com/Rare-Works/game-assets (커밋 `95e644cd25d22a3aa1d060efeed2322267bb769b`)
- 저작권: Copyright (c) 2026 RareWorks
- 사용 범위: `tools/lod_qa/`(LOD 색·실루엣 경고 기준과 텍스처 밉 추정을 재구현)와 `yunreal-asset-mesh`의 `references/lod-budgets.md`. 업스트림 코드·자산은 포함하지 않습니다.

```text
MIT License

Copyright (c) 2026 RareWorks

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## azakhary/humanoit — 스킬·문서 텍스트 (커밋 95906574) — MIT License

- 저장소: https://github.com/azakhary/humanoit (커밋 `959065747c8c8a414a30b73dd648870ffa357086`)
- 저작권: Copyright (c) 2026 Avetis Zakharyan and Humanoit contributors
- 사용 범위: `yunreal-character-anim`의 `references/humanoit-character-qa.md`(점검 방법을 한국어로 재작성). 캐릭터·리그·DNA·모델·텍스처·도구는 포함하지 않습니다.

```text
MIT License

Copyright (c) 2026 Avetis Zakharyan and Humanoit contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## azakhary/humanoit — Soft Porcelain v1 피부 지도 3장 (커밋 31ebd492) — MIT License (Phase J-3)

- 출처: https://github.com/azakhary/humanoit (커밋 `31ebd492d41543327421d4ff33850549b15a675b`), 파일은 프로젝트 공개 라이브러리에서 SHA-256 고정으로 받습니다.
- 받은 것: `color.png`, `gray.png`, `normal.png` 세 장뿐입니다. 업스트림 `LICENSES.md`는 이 세 장에만 MIT를 적용하고 참고 사진과 캐릭터 모델은 제외한다고 명시합니다. 사진·캐릭터·리그·DNA·코드는 받지 않았습니다.
- 저장소에 넣은 것: 수정본 `samples/skyline42/skin/soft_porcelain_v1/{color,gray,normal}.jpg` (이음매 제거, 저주파 대비 축소, 1024 px, JPEG 재인코딩). 도구: `packs/skin/tools/porcelain_tiles.py`.

```
MIT License

Copyright (c) 2026 Avetis Zakharyan and Humanoit contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## dxu/wobble-fx — realistic-water (커밋 d5b1d662) — MIT License

- 저장소: https://github.com/dxu/wobble-fx (커밋 `d5b1d662859a0cbd421bcb8e885ae4158655eb4d`)
- 저작권: Copyright (c) 2026 dxu
- 사용 범위: 상호작용 물(물체 파문·물결 자국·연동 빛무늬·물 튐). `shaders/pbr/water_ripple.slang`과 `engine/render/pbr/src/water_ripple.cpp`가 업스트림 `realistic-water`의 `wave-grid.mjs`(9점 라플라시안 파동 격자와 접촉 힘), `wave-light.mjs`(바닥 빛), `waves.js`를 Slang·C++23으로 고쳐 옮긴 것입니다(수정한 파일).
- 물 튐: `engine/render/pbr/src/water_splash.cpp`와 `shaders/pbr/water_splash.slang`이 업스트림 `sheets.mjs`(찢어지는 막)와 `spray.mjs`(물방울)를 C++23·Slang으로 고쳐 옮긴 것입니다(수정한 파일).
- 가져오지 않은 것: 에셋 전부. 메니스커스는 업스트림(`pond.mjs`)이 공 하나의 위치로 계산하는 방식을 쓰지 않고, 깊이 버퍼로 새로 만들었습니다. 업스트림이 함께 쓰는 Hash without Sine(David Hoskins, MIT)은 이번에 옮긴 코드에 들어 있지 않습니다.
- 바닥 빛의 2패스 계산법은 논문을 따릅니다: C. Yuksel, J. Keyser, "Fast Real-time Caustics from Height Fields", The Visual Computer 25 (2009). 논문의 코드는 쓰지 않았습니다.

```text
MIT License

Copyright (c) 2026 dxu

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## google/GNM Head v4 (커밋 69a73d4) — Apache License 2.0 (오프라인 도구 입력, 저장소·엔진·배포물 미포함)

- 코드: https://github.com/google/GNM , 가중치: https://huggingface.co/google/gnm-v4 (리비전 `8d61589a34a9d2edbaf29a36bf280421f3aab632`, 게이트 없음)
- 사용 범위: `tools/uncanny_head/`가 사용자가 직접 받은 `gnm_head.npz`와 `head_sparse_68.txt`를 읽습니다. GNM 코드와 데이터는 저장소에 넣지 않았습니다. 이 도구로 만든 머리는 GNM 파생물이므로 배포할 때 Apache-2.0 사본과 변경 표시를 함께 넣어야 합니다.

## microsoft/DAViD 법선 모델 — MIT License (오프라인 도구 입력, 저장소·엔진·배포물 미포함)

- 가중치: `normal-model-vitl16_384.onnx`(SHA-256 `759cdfe092befb0ef3358caa346b581e03d454906c57c21d657022db99e461d3`), 코드와 가중치 모두 MIT. 백본의 사전학습 자료는 확인하지 못했습니다.
- 사용 범위: `tools/uncanny_head/normals_david.py`가 로컬 CPU에서 사진의 표면 법선을 추정할 때만 씁니다.

## google-ai-edge/mediapipe Face Landmarker — Apache License 2.0 (오프라인 도구 입력, 저장소·엔진·배포물 미포함)

- 모델: `face_landmarker.task`(float16, SHA-256 `64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff`)
- 사용 범위: `tools/uncanny_head/landmarks.py`가 로컬에서 얼굴 기준점을 찾을 때만 씁니다. 신원 식별에는 쓰지 않습니다.

## paseriINU/reference-score (커밋 377e1a7c1068c4adbd468542b9ea42e24543e771) — MIT License

- Copyright (c) 2026 ぱせりいぬ (paseriINU)
- [원본 MIT 라이선스](https://github.com/paseriINU/reference-score/blob/377e1a7c1068c4adbd468542b9ea42e24543e771/LICENSE) 사본을 [tools/reference_score/LICENSE](tools/reference_score/LICENSE)에 포함합니다.
- 사용 범위는 오프라인 시각 QA 채점기와 영역 편집 도구입니다.

## EL4CTEO/blender-skills (커밋 b41afe28b202d88502666979493aaf093e3fccef) — MIT License

- 저장소: https://github.com/EL4CTEO/blender-skills (커밋 `b41afe28b202d88502666979493aaf093e3fccef`)
- 저작권: Copyright (c) 2026 EL4CTEO
- [원본 MIT 라이선스](https://github.com/EL4CTEO/blender-skills/blob/b41afe28b202d88502666979493aaf093e3fccef/LICENSE) 사본을 [tools/blender_qa/LICENSE](tools/blender_qa/LICENSE)에 포함합니다.
- 사용 범위: `tools/blender_qa/`의 오프라인 Blender QA 스크립트 10종(`qa_check.py`, `review_shots.py`, `make_lods.py`, `mesh_stats.py`, `texel_density.py`, `uv_pack.py`, `rig_check.py`, `stress_poses.py`, `loop_check.py`, `retarget.py`)과 최소 공통 헬퍼 `_bpyx.py`, 및 스킬 레퍼런스의 물리·조명·날씨·검증 기준값 정리. 엔진 바이너리에는 링크되지 않습니다.

```text
MIT License

Copyright (c) 2026 EL4CTEO

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## MengTo/Skills (커밋 e822e1e038c94172ed35ecf986c81249795bb7a8) — MIT License

- 저장소: https://github.com/MengTo/Skills (커밋 `e822e1e038c94172ed35ecf986c81249795bb7a8`)
- 저작권: Copyright (c) 2026 Meng To
- 사본: [tools/design_audit/LICENSE](tools/design_audit/LICENSE)
- 사용 범위: 스킬 문서의 원리를 한국어로 요약해 `yunreal-world`·`yunreal-scene`·`ui-layout-spec`·`yunreal-vfx-material`·`yunreal-expert` 스킬 레퍼런스에 옮겼고, 감사 절차를 `tools/design_audit/`의 검사기로 새로 구현했습니다. 원본의 코드·이미지·글꼴·소리·데모 자산(three.js, Poly Haven 텍스처 포함)은 가져오지 않았습니다. 엔진 바이너리에 포함되지 않습니다.

```text
MIT License

Copyright (c) 2026 Meng To

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
