# Phase H-a: 못 한 것과 한계

| 항목 | 실제 | 원인 / 대안 |
|---|---|---|
| 해가 있는 HDRI에서 사실적인 재질 | `kloofendal_48d_partly_cloudy_puresky`에서 바위가 젖은 듯 반짝이고 흰 점이 생김. 같은 재질이 `rogland_overcast`에서는 매트함 | 재질(ARM 거칠기 평균 약 0.87, 금속 0)은 정상이라 IBL 스펙큘러의 작은 태양 샘플링 문제로 판단(추정, 프리필터 코드는 고치지 않음). 흐린 HDRI를 쓰거나 `ibl_intensity`를 낮춤 |
| HDRI 배경 선명도 | 배경 산이 흐림 | 엔진이 HDRI를 512px 큐브맵 면으로 다시 뽑아 그림(`pbr_ibl.cpp`). 2k를 받아도 같음 |
| HDRI와 태양 방향 일치 | 자동으로 맞추지 않음 | `DirectionalLight` 회전·세기는 장면에서 따로 조정 |
| 지면 | 평평한 상자 1장. 타일 반복이 멀리서 보이고 지형(Terrain) 레이어로는 넣지 않음 | 지형에 쓰려면 받은 맵을 지형 재질에 직접 연결 |
| 시차(변위) | POM만. 실제 지오메트리 변위 아님 | 엔진의 `height` 슬롯 기능 범위 |
| 16비트 변위·EXR 맵 | 텍스처는 8비트 JPG/PNG만 | 런타임 텍스처 로더가 8비트 |
| 바위 세트 | `rock_moss_set_01`은 6개 바위가 8 m에 흩어진 한 엔티티 | 개별 바위 분리는 `asset.import`의 `process.include_nodes`로 가능하지만 fetch 도구에는 노출하지 않음 |
| LOD·압축 | 받은 모델(4~7만 삼각형)은 그대로. BC 압축(DDS) 변환 안 함 | 예제 장면 재질 텍스처 약 291 MB. 필요하면 `mesh.optimize`, `yunreal_cli texture compress` |
| 오프라인 | 캐시가 있어도 fetch는 `/info`·`/files`를 다시 호출 | 완전 오프라인 재사용은 없음. 받은 프로젝트 파일은 네트워크 없이 열림 |
| 다운로드 무결성 | MD5(API가 주는 값) | API가 MD5만 제공. 전송은 TLS |
| 플랫폼 | Windows만(WinHTTP) | 엔진 대상 플랫폼 |
| EXR 해상도 | 8192×4096까지, 단일 파트 | 도구는 4k까지만 받음 |
