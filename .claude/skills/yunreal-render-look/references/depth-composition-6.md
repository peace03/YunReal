# 깊이감 6대 어휘 체크리스트

같은 카메라 위치·렌즈·노출에서 `clay`, `depth`, `lit`을 비교한다. 이동하는 카메라는 경로의 시작·가림 전환·끝에서 비교한다.

- [ ] **다중 스크롤·패럴랙스.** 카메라를 옆으로 움직였을 때 전경이 원경보다 화면에서 더 크게 이동하는지 확인한다. 2D 다중 스크롤 전용 컴포넌트는 없으므로 필요하면 레이어마다 월드 깊이나 스크립트 이동률을 지정한다. POM은 있음. 높이 텍스처와 재질의 `parallax_depth_m`·`parallax_steps`로 표면 요철을 표현하고 외곽은 메시로 확보한다. 인테리어 패럴랙스는 있음. 창 재질의 `interior_depth`·`interior_room_size`로 방 깊이와 UV 창 칸을 맞춘다. [POM 셰이더](../../../../shaders/pbr/gbuffer_surface.slang) · [인테리어 매핑](../../../../shaders/pbr/interior_mapping.slang).
- [ ] **흐림.** 배경 DoF는 있음. `camera.optics`의 `depth_of_field`, `focus_m` 또는 `focus_entity`, `f_stop`으로 관심 피사체에 초점을 두고 윤곽을 확인한다. 깊이를 쓰지 않는 투명 파티클은 뒤 배경 깊이로 흐려질 수 있다. 인게임 UI의 배경 블러는 없음. [DoF 구현](../../../../engine/render/postfx/src/postfx_cinema.cpp) · [UI 적용 규칙](../../ui-layout-spec/references/depth-composition-6.md).
- [ ] **접촉·투사 그림자.** 두 기능 모두 있음. 지면과 닿는 곳은 카메라의 `contact_shadows_enabled`로, 태양 방향의 긴 그림자는 캐스터와 방향광의 `cast_shadows`로 검증한다. 광원을 움직여 표면 접점과 투사 방향을 각각 확인한다. [접촉 그림자 셰이더](../../../../shaders/pbr/deferred_lighting.slang) · [CSM 패스](../../../../engine/render/pbr/src/pbr_passes.cpp).
- [ ] **크기의 원근.** 미터 단위 크기를 고정한 반복 소품을 서로 다른 깊이에 배치해 원근 카메라에서 화면상 크기가 줄어드는지 확인한다. 직교 카메라에서는 겹침과 색 분리로 거리 단서를 유지한다. 메시 LOD·임포스터 전환에서도 화면상 실루엣과 스케일을 보존한다.
- [ ] **색의 옅어짐.** 대기 원근은 있음. `SkyAtmosphere`의 `aerial_perspective_strength`로 원경 대비가 완만하게 낮아지게 조절한다. 필요한 공간에만 `LocalFogVolume`을 배치하고 중경 목표물이 읽히는지 확인한다. [대기 원근 셰이더](../../../../shaders/postfx/sky_atmosphere.slang).
- [ ] **전경·중경·원경 겹침.** 명확한 가림 순서와 목표 실루엣을 확보한다. 불투명 깊이 결과부터 확인한 뒤 유리·반투명 레이어를 점검한다. 서로 가리는 인스턴스 유리는 드로 단위 정렬이 가능하게 분리한다. [투명 패스](../../../../engine/render/pbr/src/pbr_transparent.cpp).
