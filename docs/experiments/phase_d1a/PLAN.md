# Phase D1-a(항목 202) 세부 계획 — 캐릭터 코어

- 기준: `origin/main` `cb91241`(Phase D 1차 계획). 상위 계획: [`../phase_d1/PLAN.md`](../phase_d1/PLAN.md) D1-a 절. 오너 결정: 캐릭터 베이스 = MPFB2/MakeHuman CC0, 슬라이스 = 오리지널 `Skyline 42`.
- 범위는 D1-a뿐이다. 연체·얼굴(D1-b), 포렌식(D1-c), 내러티브·카메라(D1-d)는 건드리지 않는다.
- 모든 새 기능은 **기본 꺼짐**이다. 새 컴포넌트(`SkinnedCharacter`·`VatCrowd`)가 없는 장면은 새 코드 경로를 타지 않고, 기준 릴리스와 0픽셀 차이여야 한다.

## 1. 설계

| 축 | 위치(레이어) | 내용 |
| :--- | :--- | :--- |
| 원본 추출 | `tools/character_conditioner/mpfb_extract.py` | MPFB2 `base.obj`·`rig.game_engine.json`·`weights.game_engine.json`(커밋 고정, CC0)을 읽어 몸통 정점·삼각형, 관절 머리/꼬리(조인트 큐브 평균), 희소 가중치를 중간 JSON으로 쓴다. 원본은 작업 트리 밖(`%LOCALAPPDATA%\YunReal\phase_d1a_src`) |
| Character Conditioner | `yr_animation`(L2) `character_conditioner.hpp` + MCP `character.condition` | ① 단위·축 정규화(데시미터 Y-up → m, 발바닥 y=0) ② **A-포즈 정규화**(팔 체인을 목표 각도로 돌려 LBS로 메시를 옮긴 뒤 바인드 다시 굽기, T-포즈 입력도 같은 결과) ③ **정점당 4본·합 1**(상위 4개, 버린 가중치 통계) ④ **이중 레이어**: 애니메이션 골격(53본) + 디폼 골격(루트 제외 + 트위스트 본 6개: 상완·전완·대퇴 좌우), 트위스트 본 가중치는 뼈 축 위치로 부모 가중치를 나눔 ⑤ **극단 포즈 3종 자동 검수**(팔 머리 위 + 손목 회전, 깊은 스쿼트, 상체 비틀기 + 팔 교차): 전완 단면 부피 손실·뒤집힌 삼각형·모서리 늘어남 + 기존 `analyze_rig` ⑥ 절차 클립(대기·걷기·제자리 회전·손 뻗기 이벤트) ⑦ GLB + `*.character.json`(레이어·트위스트 정의) + `*.provenance.json` + 보고서 |
| 디폼 레이어 | `yr_animation` `character_rig.hpp` | 애니메이션 골격 모델 행렬 → 디폼 행렬(스윙·트위스트 분해로 트위스트 비율 분배) → 팔레트. CPU 순수 함수, LBS/DQS 기준 구현 포함(비교용) |
| 이동 보정 | `yr_animation` `locomotion.hpp` | 보폭 워핑(재생 속도 + 보폭 비율), 오리엔테이션 워핑(하체 회전 + 척추 역회전 분배), 거리 매칭(누적 루트 거리 곡선으로 클립 시간 선택), 타임 워핑(이벤트 프레임을 상호작용 시각에 맞추는 구간 선형 재매핑), 발 IK(해석해 2본 기본, FABRIK 비교) |
| 애니메이션 LOD | `yr_animation` `anim_lod.hpp` | URO(화면 크기 → 갱신 간격 1/2/4프레임, 건너뛴 프레임은 직전 팔레트), LOD 단계별로 IK·트위스트 생략 |
| VAT | `yr_animation` `vat_bake.hpp` + `yr_render` | 클립을 프레임별 위치·법선(oct)으로 굽기(`StructuredBuffer`, 정점·프레임당 16 B), G-버퍼·CSM 전용 VS(`gbuffer_vat.slang`·`shadow_vat.slang`), 인스턴스마다 위상·속도 |
| GPU 스키닝 통합 | `yr_render` `character_skinning.hpp` | 컴퓨트 LBS가 `asset::Vertex` 배치(위치·법선·탄젠트·UV)의 정점 버퍼에 직접 쓴다 → 기존 CSM·G-버퍼가 그대로 읽는다. 직전 위치 버퍼로 **변형 모션 벡터**(G-버퍼 스킨 전용 VS `gbuffer_skinned.slang`, 처음 쓸 때 PSO 생성). RDG 패스 `character_skinning`은 `shadow_cascades` 앞 |
| RT | `yr_rhi` `BlasDesc::allow_update` + `build_bottom_level_as(blas, update)`, `RtDrawItem::dynamic` | 스킨드 BLAS는 매 프레임 refit(대안: 매 프레임 재빌드). `rt_accel_build`는 스킨 토큰을 읽어 스키닝 뒤에 돈다 |
| ECS·런타임 | `yr_ecs` `SkinnedCharacter`·`VatCrowd`, `yr_runtime` `runtime_character.cpp`, MCP `character.status`·`character.drive` | 고정 스텝마다 애니메이션 평가(URO), 이동·IK는 물리 레이캐스트 지면, 렌더는 extra draw 경로 |

## 2. 대안 비교(LOG.md 수치, 미달은 IMPOSSIBLE.md)

1. **스키닝 통합**: (A) 컴퓨트 사전 스키닝(채택 후보) vs (B) 정점 셰이더 스키닝(패스마다 재계산). 지표: 1/8/32체 GPU ms(CSM 4캐스케이드 포함).
2. **변형 품질**: LBS / LBS + 트위스트 본(채택 후보) / DQS. 지표: 손목 90°·150° 회전 시 전완 단면 부피 손실, CPU·GPU 비용. 보정 셰이프는 조형 데이터가 없어 비교 대상에서 뺄 수 있다(그 경우 IMPOSSIBLE).
3. **BLAS 갱신**: refit vs 재빌드. 지표: GPU ms, RT 그림자 품질(refit은 큰 포즈 변화에서 BVH가 느슨해짐).
4. **발 IK**: 해석해 2본(채택 후보) vs FABRIK. 지표: 경사 10°·20°·회전 시험의 발 미끄러짐(`motion_qa`), 무릎 튐(각가속도), 비용.
5. **URO**: 끔 / 거리 기반 1·2·4프레임. 지표: CPU ms, 팔레트 오차.

## 3. 가드레일과 검증

- 1080p 경로 D D12 p50 ≤ 15.0 ms(조용한 상태), perf_gate P99 통과, 검증 오류 0, 물리 폭발 0, 기존 테스트 통과(지형 G-Buffer 2.0 ms 기존 실패 제외).
- 끈 상태 비트 동일: 기준 `cb91241` 릴리스 vs 새 릴리스, 경로 D D12 player·review_cam + 우프실론 v1·v2·v3 시점 0픽셀.
- D1-a Done 수치: 스키닝 + 워핑 합계 ≤ 0.3 ms(1체), 발 미끄러짐 `motion_qa` 0건(경사·회전), VAT 200 인스턴스 ≤ 0.5 ms, **N체 비용 1/8/32체 ms**.
- 시각 결정: 전/후 캡처 절대 경로 보고(사본 `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\`).

## 4. 리스크와 후퇴

| 리스크 | 대응 | 킬·후퇴 |
| :--- | :--- | :--- |
| BLAS refit 비용(8 GB 노트북) | 주인공만 RT, VAT 군중은 래스터 전용 | refit > 0.5 ms면 스킨드는 RT 제외(LOG·IMPOSSIBLE) |
| 범위 과대 | 통합 → 디폼 레이어 → IK·워핑 → URO → VAT 순, 각 단계 측정 후 다음 | 통합만 성공해도 Done(상위 계획) |
| MPFB2 원본 토폴로지(헬퍼 정점, 쿼드) | 몸통 그룹만 추출, 삼각형화, 쓰지 않는 정점 제거 | — |
| 공개 헤더 변경(`components.hpp`·`pbr_passes.hpp`·`rhi_types.hpp`) | 새 필드·새 컴포넌트만 추가, 기본값 = 이전 동작 | 비트 동일 실패 시 해당 변경 되돌림 |
| 절차 클립 품질 | 걷기는 발 위치를 IK로 고정해 만든다(미끄러짐 0이 정의상 보장) | 실사 모캡 수준은 IMPOSSIBLE(CMU 모캡 연결은 다음) |
