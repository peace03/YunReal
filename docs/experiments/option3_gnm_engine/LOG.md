# 옵션 3: GNM Head 커스터마이저와 엔진 통합

브랜치 `feature/option3-gnm-engine`(origin/main 기준). main 반영과 PR은 오너 승인 전까지 하지 않습니다.

## 계획 (2026-01-02 착수, 구현 전 작성)

| 단계 | 방법 |
|---|---|
| 코드 이식 | `experiment/mv-surface`에서 렌더러·셰이더·RHI 확장·GNM 포장 도구만 가져옴. AI 참조 초상에서 뽑은 `virtual29*`와 초상 추출 도구는 제외 |
| 커스터마이저 | GNM semantic sampler(성별·계통 one-hot + 시드) → 정체성 253, 표정 디코더 → 입 벌림. 피부 멜라닌·혈액, 홍채, 가닥 길이·색은 파라미터 |
| 표면 층 | Nobody의 `adam58.yhuman`(MIT)을 바탕으로 `skin_stats.py`의 설계값 통계를 덮고, 58세 전용 상수는 `person_settings`로 끔 |
| 입안 | GNM 치아·잇몸·혀를 별도 전방 패스로 그림. 입 벌림은 기존 `shift_vectors` 버퍼 |
| 전신 | MHR v1.2.2 LOD1 몸 + 몸 표면에서 만든 긴소매·바지, GNM 목 하단 경계와 삼각형 띠로 봉합 |
| ECS | `VirtualHuman` 컴포넌트, `DirectionalLight` → 주 LTC 광원 |

알려진 한계(착수 시점): `adam58.yhuman`의 피부·가닥 표는 원작자가 생성형 AI 초상에서 잰 값입니다. 이번 작업은 사진을 입력으로 쓰지 않지만, 이 사실은 남습니다.

## 라이선스 확인

| 에셋 | 출처 | 라이선스 | 확인 방법 |
|---|---|---|---|
| GNM Head v4 `gnm_head.npz` | huggingface `google/gnm-v4` @ `8d61589a` | Apache-2.0, 게이트 없음 | 저장소 API의 `license`·`gated`, README, `checksums.sha256` 일치 |
| GNM semantic sampler 디코더 2개 | github `google/GNM` @ `aa3c1150` | Apache-2.0 | 저장소 `LICENSE`와 소스 머리말 |
| Nobody 코드·`adam58.yhuman` | github `EddizEge/nobody` @ `285b40c` | MIT | 저장소 `LICENSE` |
