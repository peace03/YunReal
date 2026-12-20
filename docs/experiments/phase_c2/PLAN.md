# Phase C 묶음 2 (항목 195) 계획 — 우프실론 해저 기지 에셋·기계/케이블·다이제틱 단말기·실사 마감·시선 설계

- 기준: `origin/main` `eadd0f9`(묶음 1 병합본). 설계 참고: 2026 시스템·물리·기계 적용안 2절(강체 계층·유압 피스톤·XPBD 케이블)·3절.
- 원본 게임의 이름·에셋·레벨·문구는 쓰지 않는다. 해저 기지의 공간 문법(압력 격벽·밸브실·단말기 방)과 메커니즘만 자체 절차 생성 에셋으로 재현한다.
- 모든 새 기능은 **기본 꺼짐**이다. 새 컴포넌트·필드가 없는 장면은 기존과 비트 동일해야 한다(경로 D 0픽셀 비교로 확인).

## 1. 설계

| 축 | 위치(레이어) | 내용 |
| :--- | :--- | :--- |
| Asset Conditioner | `yr_asset`(L2) `asset_conditioner.hpp`, MCP `asset.condition` | glTF/레시피 입력 → 단위 스케일(cm/inch 휴리스틱 + 목표 크기), 피벗(바닥·중심·원점·지정 점 = 기계 힌지 축), LOD 체인(meshoptimizer, 오차 기록), 콜리전 프록시(박스·볼록 껍질 정점 상한), 머티리얼 정규화(알베도 휘도 0.02~0.9, 금속도 0/1 스냅, 러프니스 ≥ 0.045, 발광 상한). **라이선스 허용 목록**(CC0-1.0·CC-BY-4.0·MIT·Apache-2.0·OFL-1.1·self-generated) 밖이면 거부, 출처 사이드카 `*.provenance.json` + 장부 `ASSET_SOURCES.md` |
| 해저 기지 에셋 세트 | `samples/upsilon/assets/recipes/*.json`(manifold CSG) + `tools/gen_textures.py`(절차 텍스처) | 압력 격벽 프레임·문짝·유압 피스톤·파이프 직관/엘보·밸브 휠·리브 패널·바닥 그레이팅·단말기 콘솔·모니터 베젤·케이블 소켓·램프 케이지·경고등. 전부 자체 생성(CC0 상당, 출처 `self-generated`) |
| 기계 강체 계층 | `yr_physics`(L2) 힌지/슬라이더 **모터**(위치 모터·최대 힘), `yr_physics_interact` `MechRig`(피스톤 LookAt + 거리, 순수 함수) | 압력 문 = 슬라이더 2장 + 잠금 볼트(키네마틱 자식) + 유압 피스톤 2개. 스켈레탈 스키닝 없이 엔티티 Transform 계층 |
| 압력 문 연출(C1-c) | ECS `PressureDoor`(L1), 런타임 시퀀서(L4) | 잠김 → (트리거: 밸브 완료) 압력 평형(증기 `ParticleEmitter`, 경고등 깜빡임, 쉭 소리) → 볼트 해제 → 모터 개방 → 열림. 증기·스파크는 기존 GPU 파티클 |
| XPBD 케이블(C1-b) | `yr_physics_interact` `XpbdCable`(L2, 물리 무관 순수 솔버 + 충돌 콜백), ECS `Cable` | 입자 16~32개, 거리 컴플라이언스·굽힘·감쇠, 양끝 고정(앵커·플러그 바디), Jolt 레이캐스트 CCD 충돌. 렌더 = `procedural://cylinder` 세그먼트 + 관절 구 인스턴싱(엔티티 추가 없음, 장면 저장 불변) |
| 손 IK·HUD | 런타임 2본 IK(어깨→팔꿈치→손, 해석해), `Interactor.show_hand`; 플레이어 HUD 손 아이콘 | 잡는 중 손이 잡은 점을 따라감. HUD: 조준 점 → 잡을 수 있음(열린 손) → 잡는 중(쥔 손) |
| 다이제틱 RTT 단말기 | `yr_asset` MSDF 생성(stb_truetype 윤곽 → 에지 색칠 → 채널별 부호 거리 + 충돌 보정), `yr_render` 컴퓨트 `diegetic_screen.slang`, ECS `DiegeticScreen` | 고정폭 셀 격자 텍스트를 컴퓨트로 화면 텍스처(RGBA8)에 그림(스캔라인·커서·상태 막대). 재질 텍스처 경로 `rtt://<엔티티>`가 그 텍스처를 가리킴. 줄 템플릿 `{Entity.value}`로 메커니즘 상태를 실시간 표시. 내용이 바뀐 프레임만 디스패치 |
| ECS 델타 세이브 | `yr_scene`/`yr_ecs` `scene_delta`, MCP `scene.save_delta`·`scene.load_delta` | 로드한 기준 장면 JSON과 현재 월드 직렬화를 엔티티·컴포넌트 단위로 비교 → 바뀐 컴포넌트·추가/삭제 엔티티만 저장. 로드 = 기준 + 델타. 지표: 바이트·시간·왕복 동일성 |
| 실사 마감 | 기존 `surface_detail`·`Decal`(water_stain·grime + `stain_color` 녹물)·`SurfaceWetness`(결로 막) 재사용, 절차 텍스처(패널 노멀·녹 마스크) | 새 셰이더 경로 없음(필요 시 재질 스칼라만) |
| 시선 설계 디버그 뷰 | `PostProcessVolume.debug_view`(톤맵 끝: 1 = 흑백 휘도 Value Check, 2 = 채도 히트맵, 3 = 5단 휘도 존) + 분석 도구 | 우프실론 시점마다 목표/주변 휘도 대비(Weber)·채도 대비·상태등 채도 순위를 캡처에서 계산, 묶음 1 `level.sightline` 재사용 |

시선 설계 5원칙 적용(우프실론 v2): ① 어두운 복도에 목표만 밝힌 빛 웅덩이(휘도 대비) ② 천장 케이블 트레이·파이프가 문으로 수렴, 압력 문 프레임이 단말기를 액자처럼(유도선·프레이밍) ③ 저채도 강철 위 고채도 상태등(빨강 잠김 → 초록 열림, 주황 경고) ④ 원형 압력 문·밸브 휠의 랜드마크 실루엣 ⑤ 경고등 깜빡임·증기·BVH 음향 단서(쉭 소리·모터음).

## 1b. 물리 보강 기준(오너 추가, 2026-12-20)

| 기준 | 구현 | 시험·지표 |
|---|---|---|
| ① 콜라이더 게이트 | Asset Conditioner가 동적 바디에 삼각형 메시를 거부하고 기본 도형(박스/구/캡슐 적합) 또는 볼록 껍질 컴파운드를 자동 생성. V-HACD(BSD-3)는 라이선스 확인 후 허용 시에만 쓰고 NOTICE 갱신 | 적합 오차(부피 비), 생성 시간 |
| ② 내부 모서리 제거 | `Collider.enhanced_edges`(정적 바닥·벽 메시, Jolt Enhanced Internal Edge Removal) | 이음매 위 미끄럼 시험: 수직 튐·속도 손실 전/후 |
| ③ CCD 2계층·레이어 | 기본 Discrete + Speculative contacts, 투척체·빠른 격벽 문만 LinearCast(`RigidBody.ccd`). ObjectLayer 6종 STATIC/DYNAMIC_PROP/INTERACTABLE/PLAYER/AI_SENSOR/DEBRIS(`Collider.group`, 기본 자동 = 기존과 같은 행렬), 충돌 매트릭스 문서화, Island Sleep 유지 | 얇은 벽 터널링 횟수(Discrete vs LinearCast), 잠든 바디 수 |
| ③' 서브스텝 broad phase 재사용 | 케이블 서브스텝: 스텝당 broad phase 1회(AABB 후보 캐시) + 서브스텝마다 후보만 좁은 단계 레이캐스트. Jolt 강체 충돌 스텝 재사용은 API 가능 여부를 시험 | 스텝 시간 전/후, 접촉 결과 동일성 |
| ④ 케이블 미세 진동 | 서브스텝 + 앵커를 Jolt 바디 자세에 클램핑(서브스텝 보간) + 정지 판정 잠재우기. Jolt SoftBody 로프와 비교 후 채택 | 정지 상태 입자 속도 RMS, 늘어남, 스텝 시간 |

각 항목의 진동·끼임·터널링 수치와 p50 영향(≤ 15.0 ms)은 LOG.md에 남긴다.

## 2. 대안 비교(LOG.md에 수치, 미달은 IMPOSSIBLE.md)

1. 케이블 렌더: 세그먼트 인스턴싱(채택 후보) vs 매 프레임 튜브 메시 업로드. 지표: CPU·GPU 시간, 굽힘 품질.
2. 케이블 솔버: XPBD(서브스텝) vs Jolt 거리 제약 체인(강체 사슬). 지표: 늘어남 오차, 폭발, 스텝 시간.
3. 단말기 텍스트: GPU 컴퓨트 RTT(채택 후보) vs CPU 래스터 + 업로드. 지표: 갱신 비용, 선명도.
4. MSDF vs 단일 채널 SDF: 모서리 선명도(확대 시 둥글어짐) 정량 비교.
5. 델타 세이브 vs 전체 저장: 바이트·시간.
6. 에셋: 절차 생성(채택) vs CC0 다운로드 텍스처(작업 트리 밖 정션, 비교용).

## 3. 가드레일과 검증

- 1080p p50 ≤ 15.0 ms(경로 D, 조용한 상태), perf_gate P99 통과, 검증 오류 0, 물리 폭발 0, 기존 테스트 통과(지형 G-Buffer 2.0 ms 기존 실패 제외).
- 끈 상태 비트 동일: 기준 `eadd0f9` 릴리스 vs 새 릴리스, 경로 D 0픽셀 차이.
- 우프실론 v2 자체 프레임 시간·패스 비용(케이블·단말기·파티클·디버그 뷰)을 따로 기록.

## 4. 리스크

- **범위가 넓다**: 각 축은 "동작하는 최소 + 측정"까지만. 남는 것은 IMPOSSIBLE.md에 미룸으로 기록.
- **공용 계약 헤더**(`components.hpp`, `constraints.hpp`): 작업 명세가 요구하는 새 컴포넌트·필드만 추가하고 기존 필드 순서·기본값은 바꾸지 않는다(`PostProcessVolume.lut_texture`는 마지막 유지).
- **RTT 텍스처 동기화**: 컴퓨트가 쓰고 G-버퍼가 읽는다 → nvrhi 자동 배리어, 검증 레이어로 확인.
- **경로 D 측정 에셋**: 묶음 1처럼 작업 트리 안 git 제외 폴더에서 체인을 다시 돌리고 측정 뒤 삭제(정션은 MCP 경로 가드에 막힘).
- **폰트 라이선스**: 시스템 폰트(`consola.ttf`)는 런타임에 읽기만 하고 아틀라스를 커밋하지 않는다(재배포 없음).
