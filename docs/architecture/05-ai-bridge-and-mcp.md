# 05. AI Bridge, Headless AOV Capture & MCP Protocol

`yr_ai_bridge` makes YunReal **observable, measurable, and deterministically testable** by AI agents without requiring human GUI clicks.

## 1. Dual Transport, Single Protocol
Both `yunreal_cli --mcp` (stdio JSON-RPC 2.0) and a running `yunreal_editor` / `yunreal_player` (local IPC/stdio pipe) dispatch into the exact same `yr::ai_bridge::IMcpToolRegistry`.

## 2. Core MCP Tools (Validated by `schemas/mcp.protocol.schema.json`)

| Tool Name | Input Highlights | Output Highlights |
| :--- | :--- | :--- |
| `scene.load` | `scene_path` | Entity count, load duration (ms), validation status |
| `scene.inspect` | Optional `query` (Flecs DSL), `entity_id` | Matching entities + JSON component snapshots |
| `scene.patch` | RFC 6902 JSON Patch array + `atomic` flag | Patched diff summary or schema/path error details |
| `scene.save` | `scene_path` (`.json`) | 라이브 씬을 저장하고 다시 파싱해 검증. `entity_count` 반환. 스크립트·에셋 경로는 씬에 적힌 상대 경로 그대로 저장 |
| `render.capture_aov` | optional `camera_entity`, `width`, `height`, `aovs[]`, `out_dir` | File paths to PNG/EXR captures + frame metrics |
| `render.profile_frame` | optional `frames`(기본 1, ≤600), `camera_entity`, `warmup_frames`(기본 24, ≤600, 0 = 로드 직후 첫 사용 프레임), `include_samples`, `trace_path` | 패스별 GPU 시간(ms), 드로·삼각형·메시렛, VRAM MB, `foliage`(ECR-G03 카운터), `frames_sampled`·`p50_ms`·`p95_ms`·`p99_ms`·`max_ms`·`hitch_count`(>16.6ms). 항목 180: 프레임당 힙 할당(`heap_allocs_p50/p99/max`, `heap_bytes_p99/max`, `heap_tracking_active`), 측정 중 만든 파이프라인(`pipelines_created`·`pipeline_create_ms`)과 누적값(`pipelines_created_total`·`pipeline_create_total_ms`·`pipeline_create_max_ms`), 파이프라인 캐시(`pipeline_cache_enabled`·`pipeline_cache_loaded_bytes`). `include_samples`면 프레임별 배열(`frame_ms`·`frame_cpu_ms`·`frame_heap_allocs`·`frame_pipelines`·`frame_model_uploads`), `trace_path`면 측정 프레임의 프로파일 구역을 Chrome trace JSON(`chrome://tracing`·Perfetto)으로 써서 `trace_zones`를 반환 |
| `scene.prewarm` | optional `frames`(기본 2, 0~16) | 항목 180: 모델 프리로드(플레이어 로딩 화면과 같은 비동기 로더)를 끝낸 뒤 화면 밖 프레임을 그려 지형·식생 산포·임포스터 굽기와 모든 파이프라인을 미리 만든다(TAA·노출 이력은 초기화). `frames` 0은 프리로드만. 파이프라인 캐시를 저장하고 `pipelines_created`·`elapsed_ms`를 반환 |
| `render.compare_golden` | `candidate_path`, `golden_path`, `flip_threshold` | NVIDIA FLIP mean/max/95th error, SSIM, PSNR, `passed` boolean |
| `shader.recompile` | `shader_path` (or `"all"`) | Success or structured Slang diagnostics (`file`, `line`, `message`) |
| `script.reload` | `module_path` (or `"all"`) | Compile duration (ms), success or TypeScript/QuickJS diagnostics |
| `sim.step` | `steps`, `fixed_dt`, `seed` | Deterministic post-step entity diffs, physics contacts, console logs |
| `render.capture_review_pack` | `bounds_min/max`, `views[]` (최대 12), `output_dir`, optional `camera_transform_pointer`, `frames`(기본 16) | 6방위(hero·4방위 궤도·top_down) 캡처 + Rec.709 노출/암부/클리핑 자동 경고(`review_report.json`), 카메라 RAII 복구 |
| `scene.place_grounded` | `entity_id`, `x`, `z`, `avoid_overlap`, optional `support_entity_id`, `pivot`(`center`/`base`), `ground_radius_m`, `sink_m` | 지지체 상단면 자동 접지 + 겹침 나선 회피 배치 후 라이브 월드 반영. `pivot: "base"`는 바닥 피벗 메시(스캔·나무·소품)의 피벗을 지지면에 놓고, `ground_radius_m`은 중심과 원 위 8점 중 가장 낮은 지형을 쓰며(비탈 발자국), `sink_m`만큼 묻는다(음수면 띄움). 안개·젖음·폭포·VFX·데칼·소리 영역 같은 볼륨 엔티티는 지지체로 보지 않는다 |
| `scene.add_decals` | `kind`(`crack`/`water_stain`/`moss`/`grime`), `center`, optional `normal`, `wrap_half_extents`, `count`, `radius_m`, `size_m`, `depth_m`, `size_jitter`, `min/max_slope_deg`, `opacity`, `color`, `pattern_scale_m`, `fade_distance_m`, `seed`, `id_prefix` | 항목 176 절차 데칼(텍스처 없음) 배치. 모드는 셋입니다. `count` > 1 또는 `radius_m` > 0이면 지형 산포(경사 필터, 법선은 지형 중앙 차분), `wrap_half_extents`면 바위·벽 상자 4면 + 윗면 감싸기, 둘 다 아니면 `center`에 하나(`normal` 생략 시 지형 법선, 지형도 없으면 위)입니다. 상자 로컬 +Y = 표면 법선, +Z = 위쪽을 면에 투영한 방향이라 물 얼룩이 아래로 흐릅니다. 결정론적 시드, `id_prefix_N` 고유 id를 돌려줍니다 |
| `weather.set` | `state`(`clear`/`fog`/`rain`/`wind`/`storm`), optional `intensity`(0~1), `transition_s`(0~3600, 0 = 즉시), `particles`, `particle_density`(0~1), `audio_beds`, `enabled` | 항목 181 동적 날씨. 장면의 첫 `Weather`를 바꾸고(없으면 `Weather` 엔티티를 만듦) 하늘·해·안개·바람·바다·젖음·입자·소리를 함께 움직입니다. `audio_beds: true`면 `proc:rain`·`proc:wind` `AmbientLayer`(파라미터 `weather.rain`/`weather.wind`)를 없을 때만 추가합니다. 입자 파이프라인은 이 호출에서 만들어 날씨가 시작되는 프레임에 끊김이 없습니다. 응답은 `weather.get`과 같고 `frame_pending: true`(파생 값은 다음 프레임부터 새 날씨) |
| `weather.get` | 없음 | `exists`, `entity`, `weather`(목표 + 실시간 가중치 `fog`/`rain`/`wind`/`wetness`), 마지막 렌더 프레임의 파생 값 `fog_density`·`wind_strength`·`sun_scale`·`water_wind_mps`, 그린 입자 수 `rain/mote/leaf_particles`·`particle_capacity`, `audio_beds`, `frame_pending` |
| `grass.set` | optional `preset`(`meadow`/`autumn_gold`/`dry_steppe`/`swamp_reed`), `preset_path`(`.yun.grass.json`), `params`(부분 `GrassField`), `visible`, `reset` | Phase H-b. 그려지는 지형(첫 `Terrain`)의 풀 룩을 라이브로 바꿉니다. 프리셋을 먼저 덮고 `params`를 그 위에 덮습니다. 모르는 키·범위 밖 값은 오류이고 아무것도 바꾸지 않습니다. 응답은 `grass.get`과 같습니다 |
| `grass.get` | 없음 | `exists`, `entity`, `field`(라이브 `GrassField`), `presets`(이름·설명), 마지막 프레임의 `near_blades`·`far_blades`·`dropped` |
| `camera.lens` | optional `enabled`, `amount`, `size`, `refraction`, `blur`, `highlight`, `trickle`, `evaporation_s`, `clear` | Phase H-b 렌즈 물방울의 스위치·룩·상태(`wet`·`splash`·`dust`·`indoor`·`exposure`). 매개변수가 없으면 읽기만 합니다. `PostProcessVolume`이 없으면 기본값으로 하나 만듭니다 |
| `camera.splash` | `kind`(`water`/`dust`), `intensity`(0~1), `uv`(왼쪽 위 0,0), optional `enable` | Phase H-b 이벤트: 렌즈에 물보라·먼지를 뿌립니다. 렌즈 물방울이 꺼져 있으면 아무것도 보이지 않고 `note`로 알립니다. 시퀀스 이벤트 트랙에서도 쓸 수 있습니다 |
| `fx.presets` | 없음 | Phase I-4 셰이더 효과 프리셋 목록(이름, 대상 `surface`/`screen`, 용도, 매개변수 JSON). 브리프에 맞는 것을 고르는 출발점입니다 |
| `surface_fx.set` | `entity`, optional `preset`, `dissolve{}`, `fluid{}`, `see_through{}`, `animate_to`, `duration_s`, `remove` | 메시·캐릭터 하나의 `SurfaceFx`. 준 키만 바뀌고, 모르는 키와 범위 밖 값은 오류이며 라이브 값을 바꾸지 않습니다. `animate_to`는 게임 시간으로 디졸브를 진행합니다 |
| `surface_fx.get` | optional `entity` | 효과 상태. `entity`를 빼면 모든 `SurfaceFx`와 유체 텍스처 수·GPU 바이트 |
| `screen_fx.set` | optional `preset`, `reveal{}`, `distortion{}`, `backdrop{}`, `transition{}`, `animate_to`, `duration_s`, `snapshot`, `remove` | 화면·UI 레이어의 `ScreenFx`. 엔티티가 없으면 만듭니다. `snapshot`은 지금 화면을 얼려 `reveal.cover = "snapshot"`에 씁니다 |
| `screen_fx.get` | 없음 | 설정, 실제로 돈 패스, 링 수, 전환 진행도, 홀드 값 |
| `screen_fx.shockwave` | optional `uv` 또는 `position`/`entity`, `strength`, `radius`, `width`, `duration_s`, `dispersion`, `glow`, `progress`, `clear` | 한 번 퍼지는 굴절 링(동시 8개). 월드 중심이면 `radius`는 미터 |
| `screen_fx.transition` | optional `duration_s`, `mask`, `refraction`, `center`, `progress`, `cancel` | 지금 화면을 얼린 뒤 새 화면이 굴절 리빌로 나타납니다. 호출 → 장면/모드 교체 → 계속 스텝 |
| `screen_fx.hold` | `progress`(0~1) | 홀드 충전 값. 1에서 충격파 한 번. 창 모드 플레이어는 `transition.hold_action`의 Hold 입력에서 자동으로 넣습니다 |
| `render.set_style_preset` | optional `preset`, `strength`, `outline`, `pattern_scale`, `pixel_height`, `levels`, `ink`, `paper` | 3D 화면 전체의 그림체(`RenderStyle`). 프리셋을 바꾸면 조정값은 그 프리셋 기본으로 돌아가고, 같은 프리셋에서는 준 키만 바뀝니다. 모르는 키·범위 밖 값은 오류 |
| `render.set_debug_view` | `view`: `off`, `clay`, `wireframe` | 최종 화면 옆에 클레이·와이어프레임 화면을 매 프레임 함께 그립니다(에디터 분할 비교, 성능 측정). 최종 화면은 바뀌지 않고 기본값 `off`는 비용이 없습니다. 한 번 찍을 때는 이 도구 대신 `render.capture_aov`의 `aovs`에 `lit`, `clay`, `wireframe`을 함께 넣으십시오 |
| `render.get_style_preset` | 없음 | 현재 그림체, 큰 픽셀 크기, 프리셋 목록과 용도 |
| `camera.set_projection` | optional `camera_entity`, `mode`(`perspective`/`orthographic`/`isometric`), `ortho_height_m`, `yaw_deg`, `pitch_deg`, `distance_m`, `target`, `focus` | 카메라 투영. `isometric`은 `target`을 따라가고 `Transform`은 그대로 둡니다. 응답 `position`은 실제 촬영 위치 |
| `interact.input` | `grab_held`, `grab_pressed`, `throw_pressed`, `drag_dx`, `drag_dy`(px), `steps`(0~10000), `fixed_dt` | 항목 194. 장면 `Interactor`의 한 프레임 마우스 입력. `steps > 0`이면 그만큼 고정 스텝을 바로 돌립니다. 응답은 `interact.status`(지난 호출 이후 이벤트 포함) |
| `interact.status` | optional `take_events`(기본 true) | `interactor`·`hovered`(+`hovered_kind`)·`grabbed`·`captures_mouse`·`mechanisms`·`hand`·잡기 분리/힘·충돌음 재생/제한 수·상호작용과 충돌음 CPU ms·렌더 보간 상태·`events`(`grab_begin`/`grab_end`/`thrown`/`grab_broke`/`opened`/`closed`/`valve_done`/`plugged`/`unplugged`) |
| `physics.stats` | 없음 | 강체(동적/깨어 있음)·관절 수, 최대 선/각속도, 비유한 수, 마지막 스텝 충돌 수·버린 수, 마지막 sim 호출의 `PhysicsWorld::step` CPU ms |
| `level.sightline` | `from`+`target` 또는 `pairs[]`(`label`, `from`, `target`, `look_at`, `min_visible` 0.5, `min_occupancy` 0.002), `width`/`height`(1920×1080), `fov_deg`(0 = 시점 `Camera`), `lattice`(2~8, 기본 4) | 항목 194 헤드리스 레벨 검증. 시점 엔티티의 눈·시선(또는 `look_at`)에서 대상 콜라이더 경계 안 격자점으로 물리 광선을 쏴 `visible_fraction`·`first_blocker`, 투영 경계 사각형의 `screen_occupancy`, 중심 위치·`center_offset`·삼등분점 거리·`framing`(`centered`/`thirds`/`free`/`edge`/`off_screen`)과 `pass`를 JSON으로 돌려줍니다. 가림은 콜라이더만 봅니다(메시만 있는 물체는 가리지 않음). 동적 문은 현재 물리 자세로 판정합니다. 항목 195: 각 쌍에 투영 경계의 `screen_rect`(x0, y0, x1, y1; 0~1, y 아래 방향)를 더해 캡처 화면의 대상 영역 대비·채도를 잴 수 있습니다 |
| `scene.save_delta` | `path`(`.json`, 활성 장면 폴더 기준) | 항목 195 ECS 델타 세이브. 활성 장면 파일을 다시 읽은 기준 문서와 라이브 월드를 비교해 엔티티별 merge patch만 담은 `yun.scene.delta` 1.0 파일을 씁니다. `changed`·`added`·`removed`·`settings_changed`·`delta_bytes`·`full_bytes`·`baseline_bytes`·`ms` 반환 |
| `scene.load_delta` | `path` | 기준 장면에 델타를 적용해 장면 파서로 검증한 뒤 활성화합니다. 실패하면 이전 상태를 유지합니다(없는 엔티티 패치·중복 추가·잘못된 format은 오류) |
| `ai.status` | optional `take_events`(기본 true) | 항목 196. AI 활성·실패, 디렉터 `director_phase`·`tension`·`hints`, AI가 쓴 플레이어 발 위치 `player`, 추적자별 `state`·`position`·`target`·`last_heard_db`·`awareness`·`heard`·`catches`, NavMesh 타일·폴리곤·비활성 폴리곤·장애물·빌드 ms·누적 재빌드 타일, 음향 박스·재빌드 수, 마지막 스텝 비용(장면·nav 갱신·디렉터·두뇌·청각·시각·군중 ms), 최근 4,096스텝 비용 p50/p95/p99/최대·nav 갱신 최대, `events`(`phase`/`state`/`heard`/`suppressed`/`seen`/`caught`) |
| `ai.noise` | `position`, `level_db`(70), `kind`, `steps`(0~10000), `fixed_dt`, optional `direct_only` | 항목 196. 소음 하나를 다음 AI 스텝에 넣고 `steps`만큼 시뮬을 돌린 뒤 `ai.status`를 돌려줍니다. `direct_only`는 청각을 거리 감쇠만으로 바꾸는 비교 스위치 |
| `character.status` | 없음 | 항목 202. 캐릭터 상태 활성·실패, 캐릭터·VAT 군중·인스턴스 수, 이번 프레임 스키닝 디스패치·정점 수, CPU `animate_ms`(경로·애니메이터·팔레트, 로드·VAT 굽기 제외)·최대, `load_ms`, `vat_bake_ms`, 메시 LOD 삼각형 수, `rt_mode`, 입력 오류·로드 실패로 이번 프레임에 건너뛴 수 `skipped`·`skip_error`(항목 207), 캐릭터별 `state`·`position`·URO `lod_interval`·`clip_time`·`rate`·`stride_scale`·`lean_deg`·`pelvis_drop_m`·`ik_error_m`. 항목 204: `soft_ms`·`soft_dispatches`·`soft_vertices`·`soft_bench`, 캐릭터별 `soft_active`·`soft`(부위별 사면체·노드·임베드 수, `step_ms`, `max_offset_m`, `rms_rel_speed`, `volume_ratio`·`lbs_volume_ratio`, `activation`, 코어 접촉, 뒤집힌 사면체, 잠듦, 폭발 수). Phase J-2b: 전체 `correctives_ms`, 캐릭터별 `corrective_units`·`corrective_max_offset_m`·`correctives_ms`·`limited_joints`·`arm_depth_m`·`arm_residual_m`·`arm_turn_deg`·`self_collision_ms` |
| `character.drive` | optional `entity`(없으면 전부), `enabled`, `speed_mps`, `path`, `loop`, `lod`, `ik_solver`, `twist`, `foot_ik`, `rt_mode`(`refit`·`rebuild`·`off`), 항목 204 `soft_tissue`·`soft_activation`(0~1)·`soft_substeps`(1~16)·`soft_bench`(전체: 매 프레임 dt 1/60, 잠재우기 끔), Phase I-1b `garments`(의복 파일 쉼표 목록, 빈 문자열 = 벗기), Phase J-1 `hair`(`.hair.json` 경로·`auto`, 빈 문자열 = 끔), Phase J-3 `skin`(`.skin.json` 경로, 빈 문자열 = 원래 재질), Phase J-4 `face`(`.face.json` 경로, 빈 문자열 = 원래 얼굴), Phase J-2b `pose_correctives`(0~1)·`joint_limits`·`self_collision` | 항목 202. `SkinnedCharacter` 필드를 바꾸는 비교 스위치. 비유한 속도, 웨이포인트 1024개 초과, 1e5 m 밖 좌표는 요청 전체를 거부합니다(항목 207). 상태를 돌려줍니다 |
| `forensics.status` | 없음 | 항목 205. 포렌식 상태 활성·렌더러 준비·실패, MSDF 아틀라스·초기화 ms, 이번 프레임 스캔 대상·드러난 대상·홀로그램·선분·글리프·사각형 수, 타임라인(키프레임·용량·트랙·관절·바이트·처음/끝 시각·스크럽/녹화 CPU µs·포즈 해시), Destructible별 조각 수·사전 분할 여부·깨짐·살아 있는 조각·분할/파괴 ms·부피, 파편 CPU ms |
| `forensics.scan` | optional `active`, `restart`, `origin_camera`, `origin`, `wave_speed_mps`, `range_m`, `outline_px`, `xray`, `mask`(`id`·`jittered`) | 항목 205. 모든 `ForensicScan` 변경(시작·`restart`는 파동을 0부터, 대상 다시 숨김). 상태를 돌려줍니다 |
| `forensics.timeline` | optional `enabled`, `mode`(`record`·`scrub`), `time_s`, `record_hz`, `duration_s`, `hash_times` | 항목 205. 타임라인 녹화·스크럽. `hash_times`(첫 키프레임 기준 초)마다 포즈 상태 해시를 돌려줍니다(앞뒤 반복 결정론 확인) |
| `forensics.break` | optional `entity`, `impact`, `direction`, `fracture`(`prefracture`·`runtime`), `reset`, `defer` | 항목 205. Destructible 파괴(즉시, `defer`면 다음 렌더 프레임 안에서)·복구. `last_break_ms`(분할 + 업로드 + 바디 CPU)를 돌려줍니다 |
| `narrative.status` | optional `take_events`(기본 true: 읽은 이벤트 비움) | 항목 208. `NarrativeDirector` 그래프 상태: 활성·로드 오류, 노드·사실 수, 발화된 노드, 지금 가능한 노드, 미터, 엔딩, 상태 해시, 힌트(단계 0~3·대상·장소·문구·유휴 초·유휴 스캔·실패·승급 수), 강조된 단서 엔티티, 이벤트(`fired:`·`rejected:`·`hint:`), CPU ms |
| `narrative.act` | optional `node`, `fail`, `idle_scan`, `quiet`, `reset` | 항목 208. 노드 발화(대화 선택·추론·이벤트). 잠긴 노드는 오류가 아니라 `accepted: false`(+ 힌트 실패 신호, `quiet`이면 생략), 없는 노드는 오류. `reset`은 처음 상태로 |
| `narrative.hint` | optional `seconds`(0~1e5) | 항목 208. 유휴 시간을 더해 힌트 에스컬레이션을 진행(3단계: 넛지 → 장소 → 정답). 2단계부터 대상 단서 엔티티에 `Highlight` |
| `narrative.export_ink` | optional `graph`(장면 폴더 상대, `..`·절대 경로 거부), `path`(`.ink`만) | 항목 208. 단서·추론 DAG를 Ink 호환 스크립트로 내보냄(사실·미터 VAR, 허브 선택지 조건, 노드 knot). 원본은 JSON |
| `camera.status` | 없음 | 항목 208. `CameraDirector`별 모드(`stack`·`fsm`), 요청 스택, 활성 샷, 포즈, 스프링 암 길이, 통계(프레임, 관통 프레임, 암 충돌, 가림, 전환, 컷, 팝, 최대 이동 m·°, CPU ms) |
| `camera.director` | optional `entity`, `push`(`explore`·`scan`·`dialogue`·`cutscene`), `priority`, `shot_entity`, `position`, `look_at`, `fov_deg`, `pop`, `pop_kind`, `clear`, `mode`, `target`, `partner`, `focus`, `probe_radius`, `blend_s`, `enabled`, `reset_stats` | 항목 208. 우선순위 스택 카메라 디렉터 조작. 알 수 없는 샷·비유한 좌표는 거부 |
| `camera.rig` | optional `entity`, `enabled`, `clock`(`game`/`real`), `move`(`locked`/`handheld`/`steadicam`/`crane`), `move_strength`, `dutch_deg`, `head_bob`, `walker`, `vibration_deg`, `vibration_hz`, `dash_fov_deg`, `dash_speed_mps`, `aim`, `aim_fov_deg`, `shake_*`, `lens` | Phase K. 카메라를 드는 방식(`CameraRig`). 렌더 직전 오프셋에만 더하고 `Transform`(조준)은 그대로 둔다. 값이 없으면 상태(trauma, 오프셋, 화각, 페이드) |
| `camera.impulse` | optional `trauma`(0~1), `rotation_deg`, `position_m`, `fov_deg`, `omega`, `from`, `strength_deg` | 타격·반동 한 번. 진폭은 trauma³, `from`을 주면 맞은 쪽 반대로 민다. 전투 이벤트는 `combat::camera_impulse`가 이 형태로 바꾼다 |
| `camera.optics` | optional `entity`, `enabled`, `focal_mm`, `f_stop`, `focus_m`, `focus_entity`, `focus_pull_s`, `shutter_angle_deg`, `depth_of_field` | 풀프레임(36×24 mm) 렌즈. 화각·선명한 범위·과초점 거리를 돌려준다 |
| `camera.comfort` | optional `shake`, `head_bob`, `horizon_lock`, `reticle`, `speed_vignette`, `fov_deg`, `fov_kick_cap_deg` | 플레이어의 멀미 방지 설정. 환경 설정 화면이 쓰는 값과 같다 |
| `camera.look` | optional `entity`, `yaw_delta_deg`, `pitch_delta_deg`, `recenter` | Phase G1.5. 플레이어 시점 입력(explore·scan 궤도). 대화·컷신 샷이나 타임라인 스크럽 중에는 `accepted=false`로 버린다 |
| `camera.telemetry` | optional `reset`, `route`(기본 true), `path`(`.json`만) | 항목 208. `GreyboxTelemetry` 보고서(격자, 시간, 표본, 동선 길이, 체류·시선 히트맵 초, 엔티티별 시선, 장소별 시간, 동선) |
| `character.condition` | `source_path`(`.source.json`), `output_dir`, optional `name`, `target_height_m`, `arm_angle_deg`, `max_influences`(1~8), `min_weight`, `twist_joints`, Phase J-2b `twists_per_bone`(1~3, 기본 1), `clips`, `qa`, `base_color`, `skinned_lods`(항목 211, 기본 false), Phase J-1 `hair`(머리카락 레시피 객체), Phase J-2 `retarget`(배열: `source_path` `.glb`/`.gltf`, `clips`, `prefix` 기본 `rt_`, `joint_map`, `plant_feet`) | 항목 208(D1-a 잔여). 캐릭터 컨디셔너(SPDX 허용 목록, 단위·축, 키, A-포즈, 영향 상한·재정규화, 트위스트 관절, 클립, 극단 포즈·리그 QA)를 MCP로. 두 경로 모두 제한, 원본은 읽기만. `hair`가 있으면 두피에 심어 검사(`report.hair`)한 뒤 `<name>.hair.json`을 쓰고 `*.character.json`에 연결합니다(`SkinnedCharacter.hair = "auto"`). `skinned_lods`면 보고서 `skinned_lod`(위치만 LOD vs 극단 포즈 변위 가중 스킨드 LOD의 단면 손실 증가, 통과 기준 +0.05). `retarget`은 다른 휴머노이드의 클립을 이 몸의 다리 길이 비율과 발목 IK로 맞춰 넣고 ozz 샘플로 잰 오차를 `report.retargeted`에 남깁니다. `target_height_m`을 생략하면 1.78 m이고, 소스에 `body_measurements`가 있으면(`pack:body`) 원래 키를 유지하며 `<name>.body_measurements.json`도 씁니다. 소스에 `uvs`·`uv_triangles`가 있으면 TEXCOORD_0을, `pose_correctives`가 있으면 `<name>.correctives.bin`을 씁니다(Phase J-2b) |
| `nav.path` | `from`, `to` | 항목 196. 현재 NavMesh(장애물 반영)에서 경로: `found`·`complete`(목표 폴리곤까지 닿는지)·`length_m`·`corners` |
| `scene.scatter_grounded` | `id_prefix`, `count`, `min/max_x/z`, `min_spacing`, `seed` | 결정론적 시드 기반 다중 엔티티 바닥 접지 산포 배치 |
| `world.transition` | `scene_path`, optional `cover`(`fade`·`door`·`none`), `fade_s`, `cover_after_load`, `door`·`arrival_door`(PressureDoor), `anchor`, `carry`, `upload_budget_ms`(기본 2), `min_warm_frames`(기본 3), `wait`(기본 true), `max_frames`, `settle_frames`, `trace_path` | 항목 236. 은폐 비동기 씬 전환. `wait`이면 끝까지 진행하고 단계별 프레임 ms(최대·p50·p99), 교체 비용, 프로세스·VRAM·객체 수, 검증 오류 수를 반환 |
| `world.transition_status` | optional `after_sequence`, `cancel` | 항목 236. 진행률·은폐 정도·이벤트(커서 이후)·비용·메모리. `cancel`은 교체 전까지만 가능 |
| `world.persistent` | optional `progress`, `add_items`, `mixer`, `settings`, `refs{level, entity}`, `load_json`, `clear` | 항목 236. 레벨 전환 뒤에도 남는 상태를 읽고 고침. 잘못된 값이 하나라도 있으면 아무것도 바꾸지 않음 |
| `scene.checkpoint` | `label` | 현재 씬 JSON 스냅샷 저장(최대 32 FIFO) 및 체크포인트 목록 반환 |
| `scene.rollback` | optional `id` (생략 시 최신) | 지정/최신 체크포인트로 원자적 롤백(적용 실패 시 스택 보존) |
| `asset.import` | `dest_dir`, `source_path` 또는 `data_base64`+`file_name`(텍스처), `generate_prefab`, `target_height_meters`, `process{}`(모델 가공, 2.2 참조) | 텍스처(`.png/.jpg/.jpeg/.tga/.bmp`)·환경맵(`.hdr`)·모델(`.gltf/.glb` + 버퍼·이미지) 임포트. 씬 폴더 기준 `path`, `written[]`, `prefab_path`, `uv_tangent_primitives`·`texture_transform_primitives`, `process`를 주면 `processed_mesh_path`·`processed_triangle_count`·`cards_before/after`·`alpha_maps_merged`·`materials_made_mask`·`warnings[]` 반환 |
| `asset.convert_generated` | `source_path`(.glb), `dest_dir`, `name`, `max_triangles`(기본 30000), `textures`(슬롯별 PNG/JPEG 대체), `generate_prefab`, `target_height_meters`, `overwrite` | 생성 모델(TRELLIS.2 등) 산출물의 오프라인 변환: 감면 GLB + BC5/BC7 DDS + `.yun.mat.json` + 프리팹. 씬 폴더 기준 `mesh`·`material`·`prefab`과 `report` 반환. 네트워크 호출 없음 |
| `material.write` | `material_path`(`.yun.mat.json`), `textures{}`(8슬롯, `height` 포함), `base_color_factor`, `metallic_factor`, `roughness_factor`, `emissive_factor`, `double_sided`, `alpha_mode`(`OPAQUE`/`MASK`/`BLEND`, 대소문자 무관, `""`은 지움), `alpha_cutoff`((0, 1], 음수는 지움), `uv_transform{offset, scale, rotation}`(라디안), `reset_uv_transform`, `scalars`, `vectors`, `merge`(기본 true) | 재질 생성·갱신. 그 파일을 쓰는 라이브 엔티티 목록(`entities`)을 반환하고 다음 프레임부터 반영. `alpha_mode`·`uv_transform`의 뜻은 문서 03 "Material" |
| `asset.apply` | `entity_id`, `mesh`, `material`(`""`는 해제) | 라이브 엔티티의 `MeshRenderer`에 즉시 바인딩(씬 재구성 없음) |
| `mesh.generate` | `output_path`(`.glb`), `recipe`(인라인 JSON 연산 트리) 또는 `recipe_path`(`.json`), `strict`(기본 false), `overwrite`(기본 false), `lint{}`(옵션 덮어쓰기) | 클린룸 JSON 연산 트리를 elalish/manifold로 평가해 기계 Lint 후 watertight `.glb`를 원자적으로 저장. `strict`이면 결함이 있을 때 쓰지 않음(`exported:false`). `build_ms`·`lint_ms`·`export_ms`·`total_ms`, `triangle_count`, `part_count`, `lint{defects[]}` 반환 |
| `terrain.generate` | `heightmap_path`(`.r16`, 필수), `recipe`(인라인) 또는 `recipe_path`(`.json`), `splatmap_paths`(`.png` 0~2), `macro_albedo_path`·`macro_normal_path`·`preview_path`(`.png`), `preview_size`(기본 512), `overwrite`(기본 false) | 지형 레시피(높이 연산 + 스플랫 규칙)로 `Terrain` 하이트맵·스플랫·원경 매크로 색·캐노피 디테일 노멀·음영 미리보기를 원자적으로 저장. `heightmap_width/height`·`sample_spacing_m`·`height_offset`·`height_scale`·`transform_position`(Terrain에 그대로 넣을 값), `min/max_height_m`, `layer_coverage`, `heights_ms`·`maps_ms` 반환. 2.4절 |
| `mesh.lint` | `recipe` / `recipe_path` / `glb_path` 중 하나, `lint{}` | 쓰기 없이 Lint만 실행. 결함 `{type, part, other_part, value, unit, hint, parts}` 목록(`non_manifold`, `empty_volume`, `penetration`, `thin_wall`, `floating`, `disconnected`) |
| `mesh.optimize` | `source_path`(`.glb`/`.gltf`), optional `ratios`([0.5, 0.25]), `max_error`(0 = 비율 모드), `runs`(5), `cache_path`(`.yrscene`), `quantize_cache`, `lod_glb_dir`, `quality`(false)와 `max_errors`([0.01, 0.024])·`normal_weight`·`uv_weight`·`crease_deg`·`protect_creases`·`lock_border`·`prune` | `quality`는 LOD마다 자기 정점을 갖는 오프라인 LOD를 만든다(정점 병합 → UV 심·모서리 보호 → 위치·노멀·UV를 함께 옮김 → 경계 반지름 기준 오차 상한에서 정지). 결과를 glTF `MSFT_lod` 노드로 넣으면 로더가 로드 시 LOD 대신 쓴다. 항목 211(Phase E1). meshoptimizer 보고: 메시별 ACMR·ATVR·오버드로우·overfetch(파일 순서 vs 로더 뒤), 속성 가중 자동 LOD(삼각형·비율·meshopt 오차·독립 표면 거리, `max_error`면 경계 반지름 대비 오차 상한), meshlet 수·콘 제거율(최적화 전/후), 코덱 크기(무손실·16비트 양자화)·디코드 GB/s, glTF 로드 vs `.yrscene` 디코드·파일 읽기 ms. 요청한 파일만 씀(`<stem>_lod0/1/2.glb`) |
| `noise.generate` | optional `seed`, `frequency`, `type`, `fractal`, `octaves`, `lacunarity`, `gain`, `weighted_strength`, `ping_pong_strength`, `cellular_*`, `width`/`height`(≤ 8192), `origin`, `step`, `threads`(1~64), `runs`, `png_path` | 항목 211. FastNoise Lite v1.1.1 2D 격자: 최소·최대·평균·표준편차·FNV 해시, `runs` 중앙값 ms, 선택적 회색조 PNG(−1 검정 ~ 1 흰색). 같은 설정의 Slang 포트(`GpuNoiseField`)는 CPU와 1e-4 안 |
| `material.graph_bake` | `graph_path`(`.yrmatgraph.json` 또는 Material Maker `.ptex`), `output_dir`, `name`, optional `size`(≤ 4096), `threads`, `runs`, `gpu`, `condition`, `slang_path` | 항목 214(Phase E4). 자체 절차적 재질 그래프(노이즈·워프·블렌드·레벨·노멀 등, `yr::noise` 기반)를 CPU로 굽고 albedo/normal/ORM/height PNG를 씀. 타일링 이음새 ΔE(CIELAB 76, 초과분), 컨디셔너 결과, 그래프·맵 해시, `runs` 중앙값 ms 반환. `gpu`면 같은 그래프의 생성 Slang을 컴퓨트로 구워 CPU와 최대·평균 오차(`gpu`)를 붙임. `.ptex`는 포맷만 읽고 지원 밖 노드는 `warnings` |
| `vfx.convert_efkefc` | `source_path`(`.efkefc`), `output_path`(`.vfx.json`), optional `name` | 항목 214. Effekseer 프로젝트의 `EDIT` 청크(zlib + 키 사전 트리)를 읽어 스프라이트·리본·궤적 노드를 엔진 `VfxRecipe` 레이어로 옮김. 레이어별 예상 생존 수·수명·색과 옮기지 못한 필드(`dropped`)를 보고 |
| `vfx.effekseer_status` | 없음 | 항목 214. `YR_ENABLE_EFFEKSEER` 빌드의 Effekseer 상태: 재생·인스턴스 수, 파이프라인(프리웜 직후 / 현재), 그리기 호출·정점, CPU `update_ms`·`record_ms`(그중 Effekseer `draw_sets_ms`·`draw_wait_ms`), 힙. 옵션을 끈 빌드는 `available:false` |
| `sim.playtest` | `max_steps`, `fixed_dt`, `seed`, `tracked_entity_id`, `replay` / `replay_path` | 헤드리스 초고속 자동 플레이테스트 성적표(이동 거리·끼임 감지·목표 달성, `replay_path` 루트 검증) |

### 2.1 AI 대화형 제작 워크플로우 도구 (Phase 5+)
- **공간 접지 배치 & 체크포인트 (`yr_scene`: `scene_authoring.hpp`)**: `SceneCheckpointStack`(최대 32 깊이 FIFO 스냅샷·ID/최신 롤백), `place_grounded`(지지체 상단면 자동 접지 + `avoid_overlap` 나선 회피), `scatter_grounded`(시드 결정론·최소 간격 산포).
  - **지형 접지**: 런타임에 연결하면 `Terrain` 하이트맵(원점·`sample_spacing_m`·`height_scale`·`height_offset`·`holes`)을 샘플합니다. 렌더러·Jolt와 같은 셀당 삼각형 2개(대각선 (0,0)-(1,1)) 보간이라 바이리니어가 아닙니다. 지형 높이와 박스 지지체 상단 중 높은 쪽에 놓고, 둘 다 없을 때만 `default_ground_y`를 씁니다. 카메라·조명처럼 메시와 콜라이더가 없는 환경 엔티티는 지지체가 아닙니다. 하이트맵을 읽지 못하면 오류를 반환합니다. 경사면에서는 바닥면 중심만 닿습니다.
- **멀티뷰 자가-비평 팩 (`yr_ai_bridge`: `review_pack.hpp`, MCP `render.capture_review_pack`)**: 바운딩 박스 기준 6방위 카메라 포즈 자동 생성, Rec.709 휘도 백분위·암부 크러시·하이라이트 클리핑 진단(`near_black_frame`/`underexposed`/`overexposed`/`flat_contrast`), 중간 실패 시 부분 보고서 기록 및 라이브 카메라 RAII 복구. `camera_transform_pointer`를 생략하면 라이브 씬의 primary 카메라(없으면 첫 카메라)를 찾아 포즈를 바꾸고, 보고서의 `camera_entity`에 남깁니다. 대상은 엔티티 id로 추적합니다. 끝나면 라이브 엔티티 전체(값과 배열 순서)를 호출 전과 비교해, 다르면 호출 전 `entities` 배열로 한 번 더 되돌리고, 그래도 다르면 `camera_restored=false`를 반환합니다. 호출 전 스냅샷을 만들지 못하면 카메라를 패치하지 않고 오류를 반환합니다.
- **캡처 카메라와 워밍업 (`render.capture_aov`)**: `camera_entity`(씬 id, 잎 이름 또는 `Name`)를 주면 그 카메라로 찍고, 없는 이름이면 `NotFound`입니다. `frames > 1`이거나 `camera_entity`를 주면 TAA·자동 노출·구름 이력을 버리고 시작하며, 끝난 뒤에도 버립니다. 워밍업 프레임마다 노출 적응 시간을 0.25초씩 진행합니다. `yunreal_cli --mcp` 자체 헤드리스 렌더러는 `camera_entity`를 아직 쓰지 않습니다.
- **헤드리스 자동 플레이테스트 (`yr_runtime`: `playtest_runner.hpp`)**: `.yun.replay.json` 입력 타임라인 기반 결정론적 고속 시뮬레이션(`run_headless_playtest`), 추적 엔티티 이동 거리·정체(끼임) 자동 감지, 목표 로그 달성 시 조기 종료, 스레드 안전 영구 `spdlog` 콜백 싱크.
- **원스톱 glTF 애셋 임포터 (`yr_asset`: `asset_importer.hpp`, CLI `yunreal_cli asset import`)**: 미터 단위 스케일 정규화(`--target-height`), 바닥 피벗(`min_y = 0`) 정렬, 수직 중심 정렬된 자식 `Collider` 포함 `.yun.prefab.json` 및 `import_report.json` 자동 생성(`prefab_name` 경로 탈출 차단). 사진 스캔 식생을 그대로 받는 가공 옵션(`AssetProcessOptions`, 아래 "모델 가공")이 있습니다. CLI 플래그: `--node`, `--card-keep`, `--card-count`, `--card-grow`, `--card-seed`, `--card-material`, `--simplify`, `--exclude-material`, `--vertex-colors`, `--alpha-to-mask`, `--alpha-cutoff`, `--alpha-map <재질>=<경로>`, `--auto-alpha-maps`, `--alpha-mode <재질>=OPAQUE|MASK|BLEND`, `--uv-transform <재질>=<ou>,<ov>,<su>,<sv>[,<회전 라디안>]`.
- **수면(먼바다 FFT) 파라미터 조정 (`scene.patch`)**: `WaterSurface`의 `wave_mode`(`"fft"`), `wave_spectrum`(`"manual"`/`"jonswap"`/`"phillips"`), `wind_speed_mps`, `wind_dir_deg`, `wind_spread`, `fetch_km`, `choppiness`, `detiling`(0~1), `shallow_depth_m`, `crest_foam_*`, `shore_foam_*`를 JSON Patch로 바꾸면 다음 프레임부터 반영됩니다(스펙트럼 h0는 해상 상태 파라미터가 바뀔 때만 다시 올림). 예: `[{"op":"replace","path":"/entities/<i>/components/WaterSurface/wave_spectrum","value":"jonswap"},{"op":"replace","path":"/entities/<i>/components/WaterSurface/detiling","value":1.0}]`. 의미·기본값은 문서 03 §5, 비용·전후 비교 절차는 `docs/experiments/fft_ocean/REPORT.md`.

### 2.2 에셋·재질 팩토리 도구
- **호출 순서**: `asset.import` → `material.write` → `asset.apply` → `render.capture_aov` / `render.capture_review_pack`. 외부 파일 작업 없이 MCP 호출만으로 끝납니다.
- **경로 기준**: 세 도구의 상대 경로는 **로드된 씬 폴더** 기준이며, 씬·재질 파일에 그 문자열이 그대로 저장됩니다.
- **재질 텍스처 해석**: 런타임은 `.yun.mat.json`의 텍스처 경로를 씬 폴더(→ 상위 폴더 → 저장소) 기준으로 찾고, 어디에도 없을 때만 **재질 파일 폴더** 기준으로 찾습니다. `asset.convert_generated`가 만드는 재질은 같은 폴더의 `.dds`를 파일 이름으로 가리키므로 폴더째 옮겨도 동작합니다.
- **쓰기 범위**: `allowed_path_roots`가 있으면 그 안, 없으면 `writable_roots`(플레이어 `--project` 폴더), 현재 작업 디렉터리, 씬 폴더 안입니다. 링크·junction을 해석한 뒤 판정하고 확장자 화이트리스트를 해석 전후에 모두 확인합니다. 각 파일은 임시 파일 + 이름 변경으로 씁니다.
- **덮어쓰기 금지**: `asset.import`는 내용이 다른 기존 파일을 덮어쓰지 않습니다(`AlreadyExists`). GPU에 캐시된 에셋과 손으로 고친 파일이 유지됩니다. 같은 내용의 재요청은 성공이며 아무것도 쓰지 않습니다. 중간에 실패하면 이번 호출이 만든 파일을 지웁니다.
- **텍스처 형식**: `material.write` 슬롯과 `asset.import` 텍스처는 런타임 로더가 읽는 LDR 형식(`.png/.jpg/.jpeg/.tga/.bmp`)만 받고, 내용까지 디코딩해 확인합니다. 확장자를 바꾼 HDR도 거부합니다.
- **인라인 데이터**: `data_base64`는 공백 없는 RFC 4648 형식(패딩 필수, 남는 비트 0)만 받습니다. 파일당 256 MiB 상한을 디코딩 전에 검사하며, 한 번의 임포트는 합계 512 MiB까지입니다.
- **glTF 의존 파일**: 외부 URI는 원본 폴더 아래의 `.bin/.png/.jpg/.jpeg`만 허용합니다. `..`, 절대 경로, 스킴은 거부합니다.
- **로더가 자동으로 하는 일**: `TANGENT` 없는 프리미티브는 UV 탄젠트(glTF 규약, MikkTSpace류)를 받고, `KHR_texture_transform`은 `TEXCOORD_0`에 구워집니다(문서 02 §6). 응답의 `uv_tangent_primitives`·`texture_transform_primitives`·`warnings`로 확인합니다.
- **모델 가공 (`process`, 모델 + `generate_prefab`일 때만)**: 무엇이든 주면 `<stem>.processed.glb`(지오메트리·탄젠트·구운 UV·재질, 텍스처는 원본을 상대 경로로 참조)와 필요한 RGBA 텍스처를 쓰고 프리팹이 그 메시를 가리킵니다. 결정론적입니다(같은 입력·시드 → 같은 바이트). 프리팹이 이미 있으면 아무것도 가공하지 않고 `warnings`에 알립니다.
  - `include_nodes`: 이 이름의 glTF 노드만 남깁니다(한 파일에 변형 여러 그루가 든 스캔에서 한 그루 고르기).
  - **잎 카드 솎기**: `card_keep_ratio`(0~1, 남길 비율) 또는 `card_target_count`(정확한 개수). 카드 = 위치를 용접한 연결 삼각형 섬. 모델 전체 카드에 시드(`card_seed`) 해시 순위를 매겨 정확히 그 수만 남기고, 남긴 카드를 제 중심 기준으로 `card_grow`배(0 = 자동 `sqrt(전체/남김)`, 최대 3) 키워 수관 덮임을 유지합니다. 카드 재질은 `card_materials`, 비우면 알파 단계 뒤 MASK인 재질 전부.
  - `simplify_ratio`(0~1): 카드가 아닌 프리미티브(줄기·가지·바위)를 meshoptimizer로 그 비율까지 줄입니다(법선·UV 오차 가중, 막히면 이음매 허용). 목표의 1.25배 위에서 멈추면 경고. `exclude_materials`: 그 재질 프리미티브를 뺍니다(원거리 LOD의 죽은 가지 등).
  - **정점색 `vertex_colors`**: 식생은 `COLOR_0`을 바람 가중치(R 가지 흔들림, G 잎 떨림, B 위상, A 두께)로 읽으므로 스캔의 AO·변이색이 그대로 들어오면 엉뚱하게 흔들립니다. `keep`(기본), `drop`(지움 → 식생의 절차 가중치: 높이·축 거리), `wind_tree`(카드: R=축 거리/최대 반경, G=0.7, B=카드마다 시드 위상, A=0.3 / 나무: R=0.6×축 거리, G=0, A=1), `wind_plant`(R=높이 비율, G=0.5, A=카드 0.3). 축은 가장 낮은 5% 정점의 XZ 평균입니다.
  - **잎 알파**: `alpha_maps{재질: 이미지}`(원본 폴더 기준) 또는 `auto_alpha_maps`(기본 색 이미지 이름의 `diff/diffuse/basecolor/albedo/color/col`을 `alpha/opacity`로 바꾼 형제 파일, 예 `x_diff_2k.jpg` → `x_alpha_2k.png`)를 기본 색에 합쳐 RGBA PNG(`<이름>_<재질>_basecolor.png`)로 쓰고 재질을 MASK로 바꿉니다. `alpha_to_mask`는 BLEND 재질을 MASK로(반투명 전방 패스 대신 식생 G-버퍼 + TAA 알파 투 커버리지). `alpha_cutoff`(기본 0.5)가 0.5가 아니면 컷오프가 0.5에 오도록 알파를 구간 선형으로 다시 매겨 텍스처에 굽고 재질은 0.5로 둡니다. 로더 밉의 커버리지 보존과 식생 알파 투 커버리지가 모두 0.5 기준이라, 이렇게 해야 원경·밉에서도 같은 잎 면적이 남습니다. MCP는 지정·탐지된 알파 맵도 모델과 함께 `dest_dir`로 복사합니다(같은 경로 규칙).
  - **재질 알파 모드·UV 변환**: `material_alpha_modes{재질: "OPAQUE"|"MASK"|"BLEND"}`는 위 잎 알파 단계 뒤에 가공된 glTF의 `alphaMode`를 정합니다(MASK에 컷오프가 없으면 `alpha_cutoff`). `material_uv_transforms{재질: {offset, scale, rotation}}`은 glTF `KHR_texture_transform`과 같은 순서(T·R·S)로 그 재질 프리미티브의 `TEXCOORD_0`에 굽고 탄젠트도 새 U 방향으로 돌립니다. 다른 재질과 공유된 정점은 복제해서 그 재질만 움직입니다. 아틀라스의 한 영역을 카드 메시에 고정할 때 씁니다. 굽지 않고 재질에 두려면 `material.write`의 `uv_transform`을 씁니다(런타임 변환, 이미 구운 변환 위에 한 번 더 적용). 굽는 변환은 `texture_transform_primitives`에 더해집니다.
  - 보고: `import_report.json`의 `processed_mesh_path`, `processed_triangle_count`, `cards_before/after`, `card_grow`, `alpha_maps_merged`, `materials_made_mask`, `written_files`, `warnings`.
  - 예(경로 C 전나무 한 그루 LOD0): `{"source_path":"…/fir_tree_01_2k.gltf","dest_dir":"…","process":{"include_nodes":["fir_tree_01_c_LOD0"],"card_keep_ratio":0.45,"vertex_colors":"wind_tree","auto_alpha_maps":true,"alpha_cutoff":0.45}}`. 한계: UV 없는 프리미티브(예 `trunk_c`)에 투영 UV를 만들지 않고, 정점색을 바람 가중치로 바꾸면 원래 AO는 버립니다.

### 2.3 절차적 하드서페이스 메시 도구 (`mesh.generate`, `mesh.lint`)
- **레시피 형식 (클린룸)**: `{"segments", "hard_angle_deg", "uv_scale", "materials":{이름:{base_color, metallic, roughness, emissive}}, "lint":{...}, "parts":[{"name","material","shape":노드}]}`. 노드는 `box`·`cylinder`(`radius_top`로 테이퍼)·`cone`·`sphere`, `translate`·`rotate`(도, X→Y→Z 순)·`scale`, `union`·`difference`(첫 자식 − 나머지)·`intersection`입니다. 단위는 미터, +Y가 위이며 프리미티브는 기본적으로 원점 중심입니다(`"center": false`면 y = 0에서 시작). 형식 전체는 `engine/asset/include/yunreal/asset/mesh_recipe.hpp` 머리 주석에 있습니다.
- **출력**: 부품마다 노드·메시·프리미티브 1개, 부품 재질의 PBR 기본 머티리얼. `hard_angle_deg`를 넘는 모서리는 정점을 나누고 그 밖은 각도 가중 평균 법선, 박스 투영 UV(`uv_scale` 미터당 1타일), 노멀과 직교하는 단위 `TANGENT`(w = ±1, glTF 규약: 녹색 +Y가 이미지 위쪽)를 씁니다.
- **Lint 항목**: `non_manifold`(열린/비다양체 모서리 수), `empty_volume`, `disconnected`(한 부품 안의 분리된 솔리드 또는 지지 부품과 떨어진 섬), `penetration`(교집합 솔리드의 면적 가중 90% 두께가 `max_penetration` 초과), `thin_wall`(바운딩 최소 치수 또는 내향 레이 두께가 `min_thickness` 미만인 면적이 5% 이상), `floating`(바로 아래 지지면이 가장 가까운 섬). 접촉 그래프는 교집합 체적 > 0 또는 `MinGap ≤ contact_tolerance`로 만들고 지면(`ground_y`) 접촉 부품과 `anchored_parts`에서 BFS합니다. 도달하지 못한 섬은 한 번만 보고하고 `parts[]`에 섬 전체를 담습니다.
- **기본 공차**: `contact_tolerance` 0.2 mm, `max_penetration` 1 mm, `min_thickness` 4 mm. `allowed_overlaps`로 의도한 끼움(장부 등) 쌍을 허용하고, `single_assembly: true`면 지면에 따로 선 섬도 `disconnected`입니다.
- **DoS 상한**: 요청 1 MiB + 64 KiB, JSON 중첩 깊이(파싱 전 검사), 노드 4,096개, 노드 깊이 32, 원 세그먼트 3~128, 부품 128개, 불리언 입력 프리미티브 삼각형 합계 1,000,000개, 출력 128 MiB, `glb_path` 입력 64 MiB.
- **경로**: 2.2와 같은 규칙(씬 폴더 기준, 링크 해석 후 가둠, 해석 전후 확장자 `.glb`/`.json` 검사, 임시 파일 + 이름 변경). `mesh.generate`는 기존 파일을 `overwrite: true`일 때만 바꿉니다.

### 2.3.1 에셋 조건화 (`asset.condition`, 항목 195)
- **인자**: `source_path`(`.glb`), `dest_dir`, `name`, `target_height_m`(0 = 단위 추정: 최대 변 > 300이면 mm, > 30이면 cm), `pivot` `bottom`|`center`|`origin`, `motion` `static`|`dynamic`, `collider` `auto`|`box`|`sphere`|`capsule`|`convex`|`decompose`|`mesh`, `max_hulls` 8, `max_hull_vertices` 32, `mass_kg`(0 = 밀도 400 kg/m³ × 프록시 부피), `license{spdx, author, source_url, title}`.
- **라이선스 게이트**: SPDX가 CC0-1.0, CC-BY-4.0(`author` 필수), MIT, Apache-2.0, BSD-3-Clause, BSD-2-Clause, OFL-1.1, `self-generated`가 아니면 아무것도 쓰지 않고 오류입니다.
- **콜라이더 게이트**: 동적 바디에 삼각형 `mesh`를 요청하면 오류입니다. `auto`는 기준 부피(닫힌 메시면 부호 있는 사면체 부피, 아니면 V-HACD 단일 hull)에 대해 box/capsule/sphere 중 부피비 1.6 이하인 가장 작은 기본 도형을 고르고, 없으면 동적은 V-HACD hull 컴파운드(`decompose`), 정적은 삼각형 메시(`enhanced_edges` 켬)를 씁니다.
- **출력**(`dest_dir`): 원본 `.glb`는 다시 쓰지 않습니다. 단위·피벗은 `<name>.entity.json`(Transform 위치·배율 + 원본을 가리키는 MeshRenderer·Collider·RigidBody 조각)에 담기고, LOD 3단은 meshoptimizer로 계산해 삼각형 수·오차만 보고합니다(런타임 LOD가 같은 방식으로 만듦). 그 밖에 `<name>.collision.glb`(hull일 때만, hull마다 `UCX_` 파트, `Collider.mesh`로 참조), `<name>.provenance.json`, `<name>.condition_report.json`(경로는 `reference_dir` 기준 상대). PBR 범위(알베도 0.02~0.9, 금속 0/1, 러프니스 ≥ 0.045, 발광 ≤ 16)를 검사해 `material_fixes`·경고로 보고하고, 텍스처 없는 단일 재질 메시면 보정한 값으로 `<name>.yun.mat.json`을 씁니다. 응답은 보고서 JSON(`collider_shape`, `hull_count`, `fit_ratio`, `mesh_volume_m3`, `lods[]`, `decompose_ms` 등)입니다.
- **자동 LOD**(항목 211, `auto_lod` 기본 false): 켜면 보고서에 `auto_lod`(메시별 법선·UV 속성 가중 50%·25% LOD의 삼각형·비율·meshopt 오차·독립 측정 오차)가 붙습니다. 끄면 보고서 JSON은 이전과 같습니다.
- **경로**: 2.2와 같은 가둠 규칙(장면 폴더 기준).

### 2.4 지형 생성 도구 (`terrain.generate`)
- **목적**: 프롬프트 수준에서 지형을 만든다. 숲 바닥의 완만한 굴곡, 호수 분지와 기슭 경사, 침식된 산 능선, 지평선을 닫는 원경 산맥까지 한 레시피로 만들어 HDRI 사진 한 장에 원경을 맡기지 않게 한다. 출력은 기존 `Terrain` 컴포넌트가 그대로 읽는 파일이라 렌더러·콜라이더·식생 산란·접지 도구가 바뀌지 않는다.
- **레시피** (`yr::asset::TerrainGenSpec`, `engine/asset/include/yunreal/asset/terrain_gen.hpp`): `width`·`height`(샘플 2~8193), `sample_spacing_m`, `origin`(샘플 (0, 0)의 월드 XZ = Terrain `Transform.position` XZ), `seed`, `base_height_m`, `ops[]`(순서대로), `layers[]`(스플랫·색 규칙), `center`(규칙 거리 창의 기준점), `map_size`(0 = min(width, 4096)), `ao_strength`·`ao_radius_m`·`ao_depth_m`. 좌표는 모두 월드 XZ 미터.
- **높이 연산** (`ops[].type`): `noise`(fBm, `ridged` 0~1 능선, `warp_m` 도메인 왜곡, `center`+`inner_m`/`outer_m` 거리 램프), `mountain`(`center` 또는 `points` 폴리라인 산맥, `radius_m`·`height_m`, `ridged` 능선 노이즈), `erode`(물방울 수력 침식: `droplets`·`erosion`·`deposition`·`evaporation`·`inertia`·`capacity`·`max_steps`·`radius_m` 브러시, 흐름 기록), `thermal`(`talus_deg` 이상 경사 완화, 질량 보존), `smooth`, `flatten`(다각형 또는 원 안을 `height_m`으로, `falloff_m` 바깥 혼합), `basin`(호수: 안쪽은 `height_m - depth_m`까지 `falloff_m`에 걸쳐 내려가고 바깥 `width_m` 띠는 수면 높이로 혼합), `path`(폴리라인 위 높이를 그 선의 높이로 다지고 `depth_m` 낮춤). `noise`·`mountain`의 `outside`(다각형 목록)+`outside_blend_m`은 호수 안에서 0이 되고 기슭에서 서서히 커지는 마스크라, 산이 호수에서 완만하게 솟는다(분지로 잘라 낸 절벽이 생기지 않음).
- **스플랫·색 규칙** (`layers[]`): 레이어 `layer`(0~7), `weight`, 높이·경사(도)·거리 창(`min/max_*`, `*_blend`), `flow`(-1~1, 침식 골짜기), `noise`, `inside`/`outside` 다각형(길·빈터·시야 통로를 칠해 `FoliageSpecies.splat_layer`가 피하게 함), 원경 매크로 색 `color`(sRGB)와 `color_noise`, 캐노피 굴곡 `bump_m`/`bump_size_m`(매크로 노멀). 규칙 가중치는 텍셀마다 정규화되고, 레이어 4~7이 쓰이면 스플랫이 2장 필요하다. `ao_strength`는 주변 평균보다 낮은 골을 매크로 색에서 어둡게 한다(원경은 CSM 그림자 범위 밖이라 굴곡이 AO로만 읽힌다).
- **출력**: `.r16`(최솟값~최댓값 정규화, 응답의 `height_offset`·`height_scale`), 스플랫 RGBA8, 매크로 알베도(sRGB), 매크로 노멀(문서 03의 규격: R=+X, G=+Z, B=위), 미리보기(매크로 색 × 북서광 음영, 위쪽 = −Z). 텍스처 UV는 `Terrain.splatmaps`와 같다.
- **상한·경로**: 요청·레시피 파일 4 MiB, 연산 64개, 규칙 16개, 다각형 16개 × 256점, 폴리라인 1024점, 물방울 400만 개, 반복 1000. 경로는 2.2와 같은 규칙(씬 폴더 기준, 링크 해석 후 가둠, 확장자 `.r16`/`.png`/`.json`, 임시 파일 + 이름 변경), 모든 출력 경로를 작업 전에 검사하고 기존 파일은 `overwrite: true`일 때만 바꾼다. 결정적(같은 레시피·시드 → 같은 파일). 지형 파일 내용이 바뀌면 런타임이 다음 프레임에 지형·식생을 다시 만든다.
- **쓸 때 주의**: 상대 경로의 기준은 로드된 씬 폴더다. 씬을 로드하지 않은 세션(`--scene` 없이 띄운 MCP)에서는 작업 디렉터리 기준이라 다른 곳에 써진다. 캐노피 굴곡(`bump_m`)은 매크로 노멀이라 가까운 곳에서도 적용되므로, 몇 m 크기 굴곡은 `min_distance_m`으로 원경에만 두고 근경 규칙은 굴곡 없이 따로 둔다(근경 숲 바닥이 검은·주황 얼룩이 된다). 산 지형은 렌더러의 절벽 전환(`Terrain.cliff_slope_threshold`, 기본 0.82 ≈ 35°)이 숲 사면까지 바위로 바꾸므로 0.6(≈ 53°) 정도로 낮춰 규칙의 바위 경사와 맞춘다. 응답의 `height_offset`·`height_scale`은 레시피를 바꿀 때마다 달라지므로 장면 `Terrain`에 다시 넣는다.
- **예**(경로 D3 호숫가 계곡, 4097² · 1 m): [`docs/experiments/prompt_to_scene/scene_d/steps/terrain_d3.json`](../experiments/prompt_to_scene/scene_d/steps/terrain_d3.json).

## 3. Supported AOV Channels (`yr::rhi::AovKind`)
- `Lit`: Final tonemapped LDR beauty frame
- `HdrLit`: Linear HDR scene color (EXR)
- `Albedo`: Base color buffer (G-Buffer 알파는 머티리얼 occlusion이며, PNG 캡처의 알파는 이전처럼 커버리지(형상 255, 배경 0)입니다)
- `Normal`: World-space normal visualization
- `RoughnessMetallic`: PBR surface channels (`R=AO, G=Roughness, B=Metallic`)
- `Depth`: Normalized linearized depth
- `Wireframe`: Triangle/edge overlay
- `MeshletId`: Per-meshlet false-color debug view (Phase 3)
- `Overdraw`: Pixel overdraw heatmap
- `GiIrradiance`: Indirect diffuse lighting isolation (Phase 3)
- `PhysicsColliders`: Wireframe Jolt collider overlay (Phase 3)

## 4. Visual Regression Gate
Every rendering milestone saves golden reference PNGs under `tests/visual_golden/`. CI / local verification runs headless captures and rejects regressions exceeding the configured **NVIDIA FLIP** perceptual error budget.

## 5. 신뢰 모델과 입력 상한
- **신뢰 모델 및 허용 루트 제한**: MCP 전송은 로컬 stdio / 로컬 파이프만 지원합니다. `RuntimeConfig::allowed_path_roots` / `McpEngineHooks::allowed_path_roots` 및 `yunreal_cli --mcp --allowed-root <dir>`(반복 지정 가능)를 설정하면 `scene.load`, `scene.save`, `scene.patch`, `render.capture_aov`(`scene_path`·`output_dir`), `render.compare_golden`(`candidate_path`·`golden_path`), `shader.recompile`, `script.reload`(`"all"` 제외)의 모든 경로 인자를 `yr::validate_path_within_roots()`로 검증해 루트 밖 접근(`..`·심볼릭 링크·임의 절대 경로)을 `InvalidArgument`로 차단합니다. 미지정(빈 목록)이면 하위 호환을 위해 제한 없이 동작합니다. 단, `scene.save`는 파일을 덮어쓰므로 항상 `.json`만 허용하고, 루트가 없어도 `writable_roots`(플레이어 `--project` 폴더, 상대 경로의 기준), 현재 작업 디렉터리, 로드된 씬 폴더 안으로 제한합니다(`..`·심볼릭 링크·junction을 해석한 경로로 판정하고 그 경로에 씁니다). 저장은 고유 이름의 임시 파일에 쓴 뒤 이름을 바꾸며, 어느 단계에서 실패해도 임시 파일을 지우고 기존 파일을 유지합니다. (범위 외: 씬 JSON 내부 에셋/스크립트 경로, 셰이더 `#include`/`import`, 검증 후 링크 교체 TOCTOU.)
- **AOV 파일명**: 출력 파일명은 알려진 AOV 이름에서만 만들어지므로 경로 조작이 불가능합니다.
- **작업량 상한**: 도구는 호출 스레드(에디터 UI 포함)에서 동기 실행되므로 `sim.step.steps` ≤ 10000, `render.profile_frame.frames` / `render.capture_aov.frames` ≤ 600, 캡처 해상도는 축당 ≤ 8192로 제한합니다. 초과 요청은 `InvalidArgument`로 거부됩니다.
- **해상도 복원**: `render.capture_aov`가 요청한 해상도는 캡처 동안에만 적용되며, 종료 시 라이브 렌더 해상도로 복원됩니다.
- **결정론**: `sim.step.seed`와 씬 `settings.seed`는 스크립트의 `Math.random`을 결정론적 PRNG(sfc32)로 시드합니다. seed가 바뀔 때만 재시드하므로 연속된 `sim.step` 호출은 하나의 난수열을 이어 씁니다.

## 6. 백그라운드 입력 (실제 마우스·키보드를 뺏지 않는 UI 제어)
에이전트가 사용자의 마우스·키보드·포커스를 가져가지 않고 에디터·플레이어 창을 조작하는 경로입니다.
- **사용**: 앱을 `--bg-input`(또는 환경 변수 `YR_BG_INPUT=1`, `scripts/run.ps1 -BgInput`)으로 실행한 뒤 `scripts/bg_input.ps1`로 입력을 보냅니다.
  - 클릭: `bg_input.ps1 -Action click -Process yunreal_editor -X 315 -Y 578` (창 클라이언트 좌표)
  - 키: `bg_input.ps1 -Action key -Process yunreal_player -Key w -HoldMs 800` (`-Action keys -Keys w,a`로 동시 입력)
- **왜 평범한 `PostMessage(WM_MOUSEMOVE/WM_KEYDOWN)`이 아닌가**: SDL3 + Dear ImGui는 앱이 포커스를 가졌다고 믿는 동안 매 프레임 실제 커서 위치(`SDL_GetGlobalMouseState`)를 읽어 ImGui 마우스 위치를 덮어씁니다. 그래서 포스트한 이동이 무시되고 클릭이 엉뚱한 곳에 들어갑니다(실측: 위치가 실제 커서와 주입 위치 사이를 프레임마다 오갔음).
- **구현**: 전용 창 메시지 `WM_APP+0x11`(마우스 상태: wParam=버튼 비트, lParam=x|y<<16)과 `WM_APP+0x12`(키: wParam=VK, lParam=1/0)를 `SDL_SetWindowsMessageHook`에서 가로채 `IWindow::poll_injected_input()`으로 전달합니다. 에디터는 ImGui 입력 큐의 대기 중인 위치 이벤트를 주입 위치로 덮어써 실제 커서가 어느 프레임에도 보이지 않게 하고, 플레이어는 키를 스크립트의 `ctx.isKeyDown()`과 종료(Esc)에 연결합니다.
- **범위·안전**: 기본은 꺼져 있고(플래그나 환경 변수가 있어야 함), 같은 PC의 로컬 프로세스만 창에 메시지를 보낼 수 있으며, 주입은 마우스 위치·버튼·키 입력에 한정됩니다. 마지막 마우스 메시지 후 1.5초가 지나면 제어권이 실제 입력으로 돌아갑니다.

- **협조하지 않는 외부 앱**: `--bg-input` 같은 앱 협조가 불가능한 타사 앱(메모장·계산기·브라우저·Electron 등)은 CDP·UIA 패턴·`PostMessage`로 제어하며, 조사 결과·의사결정 표·프로토타입(`scripts/bg_external.ps1`: `uia-snapshot`·`win-capture -Annotate`·`-CoordSpace` 포함) 사용법, 격리 입력(Sandbox·자식 세션·가상 데스크톱) 실측과 데스크톱 에이전트 오픈소스 비교는 [`docs/research/background-input-external-apps.md`](../research/background-input-external-apps.md)를 참고합니다.

### 6.1 텍스트·한글(IME)·글꼴 규약
- **전송**: `bg_input.ps1 -Action type -Process yunreal_editor -Text "한글 abc 123"`. 문자열(UTF-16)을 유니코드 코드포인트로 분해(서로게이트 쌍은 하나로 합침)해 `WM_APP+0x14`(`kInjectedTextMessage`, wParam = UTF-32 코드포인트 하나)를 순서대로 보냅니다. 짝이 맞지 않는 서로게이트는 스크립트가 거부하고, 앱은 0·서로게이트·0x10FFFF 초과 값을 버립니다. 플랫폼은 `InjectedInput::text`(`std::u32string`)에 순서대로 쌓고, 에디터는 느린 프레임에도 연결해서 보존한 뒤 `io.AddInputCharacter`로 코드포인트마다 주입합니다.
- **기존 키 주입과의 관계**: `-Action key`의 영숫자 키는 여전히 키 이벤트 + ASCII 문자를 만듭니다(게임 조작용). 입력창에 글자를 넣을 때는 `type`을 쓰십시오(키 이벤트 없이 문자만 들어가므로 중복되지 않음). Enter·Backspace 등은 `-Action key`로 보냅니다.
- **IME 모델 = 확정 텍스트**: 주입 경로는 조합 중(preedit) 상태가 없고 확정된 글자만 넣습니다. 실제 IME(TSF/IMM32)는 키보드 포커스를 가진 창에서만 동작하며(SDL3 `SDL_windowskeyboard.c`가 `SDL_GetKeyboardFocus` 창의 `WM_IME_*`를 처리), 포커스 없는 창에 조합을 주입하는 공개 방법이 없습니다. 또한 SDL의 `WM_CHAR` 경로는 `SDL_TextInputActive`일 때만 글자를 받으므로 입력창 활성 여부에 의존합니다. 확정 텍스트를 직접 넣는 쪽이 포커스·활성 상태에 독립적이라 이 모델을 채택했습니다. 조합 도중 마지막 글자 깜박임, 후보창 같은 IME UI는 주입에는 존재하지 않습니다.
- **사용자가 직접 칠 때**: ImGui SDL3 백엔드가 입력창 활성 시 `SDL_StartTextInput`/`SDL_SetTextInputArea`(`ImGuiPlatformImeData`)를 호출하고 `SDL_EVENT_TEXT_INPUT`을 `AddInputCharactersUTF8`로 넘깁니다. 백엔드 주석대로 후보창 위치는 SDL3에서 부정확할 수 있고 `SDL_HINT_IME_IMPLEMENTED_UI`는 설정하지 않았습니다(OS 기본 후보창 사용). 실제 한글 키보드 조합 입력은 이 작업에서 사람 손으로 검증하지 못했습니다(사용자 입력 장치를 가로채지 않는 제약).
- **유니코드 범위**: imgui 빌드에 `IMGUI_USE_WCHAR32`(`cmake/Dependencies.cmake`, PUBLIC 정의)를 켜 `ImWchar`가 32비트입니다. 이모지(U+1F600 등) 코드포인트가 입력창 문자열에 4바이트 UTF-8로 그대로 보존됩니다(테스트로 검증). 화면 표시는 `merge_emoji_font`가 처리합니다. FreeType 2.13.3(CPM, `IMGUI_ENABLE_FREETYPE`, PNG/zlib 비활성)으로 글꼴을 래스터화하고 `C:\Windows\Fonts\seguiemj.ttf`(Segoe UI Emoji, COLRv0)를 `MergeMode` + `ImGuiFreeTypeBuilderFlags_LoadColor`로 병합하며 글리프 범위는 U+2600–27BF, U+1F300–1FAFF만 굽습니다. 파일이 없으면 조용히 건너뛰어 기존 글꼴로 폴백합니다(테스트는 글꼴 파일에 의존하지 않음). 컬러 글리프는 RGBA 아틀라스이며, ImGui 1.91.9의 `RenderText`/`RenderChar`(`imgui_draw.cpp:4124,4289`)가 `glyph->Colored`일 때 정점 RGB를 자동으로 흰색(`0x00FFFFFF`)으로 두고 알파만 보존하므로 텍스트 색이 곱해져 틴트되지 않습니다(`tests/unit/editor/test_emoji_tint.cpp`로 회귀 검증). FreeType은 FTL 라이선스를 선택해 정적 링크하며 seguiemj는 시스템 글꼴이라 재배포하지 않습니다. 대안인 Noto Color Emoji(OFL)는 CBDT/COLRv1이라 PNG 지원 빌드와 10MB 이상 파일이 필요해 채택하지 않았습니다. 실측 비용(FreeType ON vs OFF): `yunreal_editor.exe` 크기 Debug +1,306,624 B(+1.25 MB, 38.0→39.3 MB), RelWithDebInfo +726,528 B(+710 KB, 21.7→22.5 MB); `freetype` 타깃 클린 빌드(12 논리 CPU) Debug 0.91~0.99 s, Rel 1.77~2.38 s(`imgui_freetype.obj` 0.54 s / 2.08 s); `ImFontGlyphRangesBuilder` 사용 비트맵 139 KB.
- **글꼴**(Phase I-3에서 바뀜): 저장소의 `assets/fonts/noto_sans_kr/NotoSansKR-Regular.otf`(Noto Sans KR 2.004, SIL OFL 1.1, 원본 그대로)를 줄 높이 20px로 읽습니다. 없으면 시스템 `C:\Windows\Fonts\malgun.ttf`, 그것도 없으면 ImGui 기본 글꼴(한글은 `?`)입니다. 에디터는 `GetGlyphRangesKorean()`(기본 라틴 + 자모 + 완성형 11172자)을 시작할 때 굽고, 게임 안 오버레이는 `ImGuiBackendFlags_RendererHasTextures`로 처음 쓰는 글자만 굽습니다. 간격·행 높이·색 토큰은 두 화면이 `engine/editor_overlay`의 `tool_style.hpp`를 함께 씁니다([Phase I-3 로그](../experiments/phase_i3/LOG.md)).
- **IME 실입력 예상 동작과 위험(코드 경로 분석, 실제 키보드로는 시험하지 않음)**: 입력창이 활성화되면 ImGui가 `Platform_SetImeDataFn`(`WantVisible`)을 호출하고, SDL3 백엔드(1.91.9)는 `SDL_SetTextInputArea` + `SDL_StartTextInput`을 부릅니다. SDL3 Windows 구현은 `WM_IME_COMPOSITION`(IMM32)에서 조합 중 글자를 `SDL_EVENT_TEXT_EDITING`으로, 확정 글자를 `SDL_EVENT_TEXT_INPUT`으로 보내고 ImGui 백엔드는 후자만 `AddInputCharactersUTF8`로 넘깁니다. `SDL_HINT_IME_IMPLEMENTED_UI`는 기본값(`none`)이라 조합 중 글자와 후보창은 OS 기본 UI가 그리고 ImGui 입력창에는 확정된 글자만 들어갑니다(조합 중 글자가 입력창 안에 보이지 않을 수 있음). 위험: ① 조합 중 글자가 입력창에 안 보이는 것은 설계상 예상 동작 ② SDL 3.2.x/최근 패치에 한국어 IME 캐럿 위치 수정이 있어(2026-05 SDL 포럼) 후보창·조합창 위치가 어긋날 수 있음 ③ 조합 중에는 키 이벤트가 ImGui에 안 가는 것이 ImGui 의도(imgui PR #8529 메인테이너 답변). 수동 점검표: (1) 에디터를 `-BgInput` 없이 실행하고 한글 키보드로 전환 (2) 씬 검색창을 클릭하고 '드론'을 입력해 글자가 확정될 때 입력창에 들어가는지 (3) 조합창/후보창이 입력창 근처에 뜨는지(어긋나면 위치 이슈) (4) 조합 중 Backspace·Enter·Esc가 중복·유실 없이 동작하는지 (5) MCP 콘솔 입력창에서도 동일 확인.
- **조사 근거(2026-12 조회)**:
  - SDL3 `SDL_HINT_IME_IMPLEMENTED_UI`(SDL 3.2.0+, 값 none/composition/candidates, 기본은 OS 네이티브 UI, 초기화 전에 설정): https://wiki.libsdl.org/SDL3/SDL_HINT_IME_IMPLEMENTED_UI
  - SDL3 텍스트 입력 튜토리얼·`SDL_SetTextInputArea`(후보창 위치)·`SDL_StartTextInput`: https://wiki.libsdl.org/SDL3/Tutorials/TextInput , https://wiki.libsdl.org/SDL3/SDL_SetTextInputArea , https://wiki.libsdl.org/SDL3/SDL_StartTextInput (튜토리얼 페이지는 직접 조회에 실패해 검색 요약만 참고)
  - SDL 한국어 IME 캐럿 수정 논의: https://discourse.libsdl.org/t/sdl-fix-korean-caret-position/67996 , https://discourse.libsdl.org/t/sdl-properly-fix-cursor-position-in-korean-ime/68013
  - ImGui SDL3 백엔드 IME 처리(`SDL_SetTextInputArea`/`SDL_StartTextInput` 재활성화, 커밋 fab96a6): https://skia.googlesource.com/external/github.com/ocornut/imgui/+/fab96a6e59302fcaba2a17ea8d5a257a4fcf0d4f%5E%21 (우리 소스: cpm-cache imgui v1.91.9-docking `backends/imgui_impl_sdl3.cpp`, 파일 머리 주석에 'IME 위치가 SDL3에서 불안정, SDL_HINT_IME_SHOW_UI 필요' 기재)
  - imgui 이슈 #7979 '한글 입력 불가'(원인: Win32 백엔드의 보조 뷰포트 창이 ANSI로 생성됨, 1.91.3에서 수정, SDL3 백엔드와 무관): https://github.com/ocornut/imgui/issues/7979 ; PR #8529(IME 중 VK_PROCESSKEY, 미병합, '조합 중 키 이벤트를 ImGui가 안 받는 것은 의도'): https://github.com/ocornut/imgui/pull/8529 ; 'Korean IME' 검색: https://github.com/ocornut/imgui/issues?q=Korean+IME
  - imgui v1.91.9 `docs/FONTS.md`(이모지는 `IMGUI_USE_WCHAR32` 필요, 컬러 이모지는 imgui_freetype + FreeType 2.10+ `LoadColor`, 비ASCII는 명시적 글리프 범위 필요): https://github.com/ocornut/imgui/blob/v1.91.9/docs/FONTS.md ; v1.91.9 CHANGELOG에는 IME 관련 1.91.2~1.91.9 항목이 없음: https://github.com/ocornut/imgui/blob/v1.91.9/docs/CHANGELOG.txt (1.91.0~1.91.1에 `PlatformSetImeDataFn`→`Platform_SetImeDataFn` 이동은 요약으로만 확인)
  - 글꼴 라이선스: Pretendard(OFL 1.1, 단독 판매만 금지, 예약 글꼴명 'Pretendard') https://github.com/orioncactus/pretendard ; D2Coding 1.4.0(OFL 1.1, 완성형 11,172자 포함, 고정폭) https://github.com/naver/d2-coding-font ; Noto Sans KR(OFL, 가변 TTF `NotoSansKR[wght].ttf`) https://github.com/google/fonts/tree/main/ofl/notosanskr ; OFL 본문 https://opensource.org/license/ofl/ . 파일 크기는 페이지에서 확인하지 못했습니다(한글 전체 글리프 TTF는 보통 수 MB~10MB대로 알려져 있으나 실측 아님). 맑은 고딕은 Microsoft 글꼴이라 OFL이 아니며 저장소 재배포는 부적절하므로 시스템 설치본을 읽기만 합니다.
  - **설계 영향**: 조사 결과 확정 텍스트 모델·malgun 폴백 설계를 바꿀 필요가 없었습니다(SDL 기본 IME UI 사용, ImGui는 확정 글자만 수신이 정상 경로).
- **실측 검증(2026-12)**: 한글 이름 임시 씬(`%TEMP%`, 저장소에 없음)을 `--scene`으로 연 에디터에 `-Action type -Text "드론"`을 주입하자 계층 창 목록이 17개에서 `hero_drone (히어로 드론)` 1개로 줄었습니다. 커서·전경 창을 100ms 간격으로 폴링한 결과 주입 구간(2초) 동안 값이 불변이었고, 변화는 모두 주입 전후의 사람 손 움직임(연속 궤적)이었습니다.

### 6.2 드래그·휠·수정키 (추가 규약)
| 메시지 | id | wParam | lParam |
|---|---|---|---|
| 마우스 상태 | `WM_APP+0x11` | 버튼 비트(1 왼쪽, 2 오른쪽, **4 가운데**) | `x \| y<<16` (클라이언트 좌표, i16) |
| 키 | `WM_APP+0x12` | VK 코드 | 1 누름 / 0 뗌 |
| 휠 | `WM_APP+0x13` | 델타 `i16`, **노치×120**(`WHEEL_DELTA`), +120 = 위/앞 | bit0 = 1이면 가로 휠 |

`WM_APP+0x14` 이후는 텍스트 입력 전용으로 예약되어 있습니다.
- **좌표계**: 창 클라이언트 영역 픽셀(제목 표시줄·테두리 제외, `bg_input.ps1 -Action info`로 확인). 휠은 마지막 마우스 메시지의 위치에서 일어납니다(먼저 이동 메시지가 있어야 호버된 패널이 스크롤됨).
- **단일 이벤트 스트림(순서 보장)**: 플랫폼 `InjectedInputBuffer`는 마우스·휠·키·수정키·텍스트를 **하나의 도착 순서 목록** `InjectedInput::events`(`InjectedEvent`: Mouse/Key/Text)로 쌓습니다(`keys`/`mouse_samples`/`text`는 같은 목록의 파생 뷰). 소비자는 `platform::InjectedReplayer`(에디터·플레이어 공용)로 프레임마다 다음 규칙대로 재생합니다.
  - 이벤트를 큐 앞에서부터 순서대로 꺼내 **첫 마우스 이벤트(그 이벤트 포함)까지**를 한 프레임에 적용합니다. 즉 프레임당 마우스 위치/버튼/휠 변화는 최대 1개이고, 키·텍스트는 도착 순서를 지킨 채 앞뒤 마우스 이벤트와의 상대 위치를 보존합니다. 마우스 이벤트가 없는 큐는 한 프레임에 전부 비워집니다.
  - 결과: "Ctrl 누름 → 클릭(누름·뗌) → Ctrl 뗌"이 한 폴링에 몰려도 Ctrl 누름은 누름 프레임보다 늦지 않고 Ctrl 뗌은 클릭 뗌보다 앞서지 않습니다. 느린 프레임에서도 "누름 → 이동들 → 뗌"이 합쳐지지 않아 ImGui 드래그(`IsMouseDragging`, `DragFloat`, ImGuizmo)가 성립합니다. 휠은 한 번만 적용됩니다(재생 후 현재 상태의 휠은 0).
  - 에디터는 프레임마다 위치 이벤트를 먼저, 이어서 키/버튼/텍스트를 도착 순서대로 `io.Add*Event`에 넣습니다. ImGui 1.91.9 `UpdateInputEvents`(트리클 켜짐)의 규칙을 원문에서 확인했습니다: ①위치 이벤트는 이미 버튼·휠·키·텍스트가 처리됐으면 중단, ②버튼 변경은 같은 버튼이 이미 바뀌었거나 휠이 처리됐으면 중단, ③키 변경은 같은 키가 이미 바뀌었거나 버튼이 바뀐 뒤면 중단, ④텍스트는 마우스 변화 뒤면 중단. 이 순서에서는 `Ctrl 누름`과 `버튼 누름`이 한 프레임에 함께 처리되어 `io.KeyCtrl`이 참인 채 클릭되고, 순서가 어긋날 이벤트는 ImGui가 큐 순서 그대로 다음 프레임으로 넘깁니다.
- **수정키**: 별도 메시지 없이 키 메시지의 VK_SHIFT(0x10)/VK_CONTROL(0x11)/VK_MENU(0x12)(좌우 0xA0~0xA5 포함)로 보냅니다. 플랫폼은 현재 상태를 `InjectedInput::modifiers`(`kInjectedMod*`)로 노출하고, 에디터는 `ImGuiMod_*`와 Left/Right 키 이벤트를 함께 주입합니다(`io.KeyCtrl` 등은 `ImGuiMod_*`에서 유도됨). Ctrl/Alt가 눌려 있으면 영문·숫자 키를 문자 입력으로 보내지 않아 `Ctrl+A/C/V`가 단축키로 동작하고, Shift는 영문을 대문자로 입력합니다. Home/End/PageUp/PageDown/Insert/Delete/F1~F12도 매핑됩니다.
- **스크립트**: `bg_input.ps1`
  - 드래그: `-Action drag -X 1052 -Y 178 -ToX 1112 -ToY 178 -Steps 12 -StepMs 60` (시작점 호버 → 누름 → 보간 경로 `-Steps`개 → 뗌, `-Button left|right|middle`)
  - 휠: `-Action scroll -X 1092 -Y 369 -Notches -4` (음수 = 아래, `-Horizontal`로 가로)
  - 더블클릭: `-Action doubleclick -X 100 -Y 300`
  - 좌표 옵션 `-CoordSpace client|screenshot|window`(기본 `client`, 하위 호환): 에이전트가 스크린샷에서 읽은 좌표를 그대로 넘기면 자동 변환합니다. `screenshot` = 창 전체(제목 표시줄 포함) 캡처의 물리 픽셀 좌표, `window` = `GetWindowRect` 왼쪽 위 기준 DPI 독립 포인트. 변환식은 `client = (shot × (창폭px ÷ ShotWidth) − Off) ÷ Scale`(`-ShotWidth`는 캡처를 축소했을 때만, 생략하면 배율 1), `Off`는 `ClientToScreen`과 `GetWindowRect`의 차이(보통 (8,31) = 보이지 않는 8px 프레임 + 제목 표시줄 31px), `Scale = GetDpiForWindow ÷ 96`. PowerShell은 기본이 DPI 비인식이라 스크립트가 시작할 때 `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`를 호출해 물리 픽셀 값을 얻습니다. `-Action info`가 오프셋·DPI·배율과 위 변환식을 출력합니다. 예: `-Action click -CoordSpace screenshot -X 660 -Y 71`.
  - 수정키: `click/doubleclick/drag/scroll/key/keys`에 `-Modifiers ctrl,shift,alt`, 또는 `-Action keys -Keys ctrl,a` (수정키는 먼저 눌리고 나중에 떼짐)
- **조사 근거(2026-12 조회)**:
  - ImGui 1.91.9 `imgui.cpp`(cpm-cache 소스 실측): `UpdateInputEvents`는 위치·버튼·휠 이벤트를 큐에서 한 프레임에 하나의 동작씩 트리클하고, `EndFrame`에서 `io.MouseWheel`을 0으로 지웁니다. `io.KeyCtrl`는 `IsKeyDown(ImGuiMod_Ctrl)`에서 유도되므로 `ImGuiMod_*` 이벤트가 필요합니다.
  - Dear ImGui FAQ v1.91.9 (활성 위젯 추적은 ID 스택 해시 기반, 같은 레이블은 `##`·`###`·`PushID`로 구분): https://github.com/ocornut/imgui/blob/v1.91.9/docs/FAQ.md (FAQ는 ID가 프레임 사이에 바뀔 때의 동작을 명시하지 않음).
  - Dear ImGui Test Engine(`ocornut/imgui_test_engine` main `6a22f206d1`, 2026-12-01) `imgui_te_context.cpp`(4695줄)·`imgui_te_engine.cpp`(2767줄) **전체 원문 확인**(`gh api repos/ocornut/imgui_test_engine/contents/imgui_test_engine/<파일> -H "Accept: application/vnd.github.raw"`, 열람 방법 비교는 `docs/research/web-reading-tools.md`). 이전 "io.Add*Event가 아니라 엔진 입력 상태를 쓴다"는 요약은 **절반만 맞았습니다**: `MouseMoveToPos`(2277행)/`MouseDown`(2401행)/`MouseUp`/`MouseWheel`(2711행)은 `Inputs->MousePosValue`·`MouseButtonsValue`·`MouseWheel` 상태만 바꾸고 `Yield()`로 프레임을 넘기며, 이 상태는 `NewFramePre` 훅의 `ImGuiTestEngine_ApplyInputToImGuiContext`(`te_engine.cpp` 568행)가 **매 프레임** `io.AddMousePosEvent`(위치) → 버튼 전부 `io.AddMouseButtonEvent` → `io.AddMouseWheelEvent`(비0일 때만, 적용 후 0으로 리셋) 순서로 ImGui 이벤트 큐에 넣습니다(백엔드가 넣은 이벤트는 삭제). 즉 엔진은 "프레임당 현재 상태 스냅샷 1개"이고 우리는 "프레임당 큐 샘플 1개"로 같은 모델입니다. 세부: 이동은 시작·끝 사이 베지어(곡선 2점, 코사인 가감속, `MouseSpeed`×`DeltaTime`로 전진)이며 도착 후 `Yield` **2회**로 호버를 안정화(`Fast` 모드는 한 번에 순간이동+`Yield` 2회); 이미 목적지인데 네비게이션 하이라이트가 켜져 있으면 +1px 이동 후 `Yield`; `MouseDown`은 `IO.MouseClickedTime[button] = -FLT_MAX`로 **의도치 않은 더블클릭을 차단**하고 `MouseClick`은 시작 전 버튼이 모두 떼어져 있음을 `IM_ASSERT`하고 한 번 `Yield`; `MouseDragWithDelta`는 `MouseDown`→`MouseMoveToPos(현재+delta)`→`MouseUp`뿐(드래그 임계값 전용 처리 없음, 이동이 곧 드래그); `MouseWheel`은 `Fast`면 한 번에, 아니면 `15 단위/초`로 `ImFloor` 분할해 프레임마다 나눠 전달. **개선점**: ① 우리 `doubleclick`은 의도된 더블클릭이므로 영향 없으나, 일반 `click` 연타가 의도치 않게 더블클릭이 되는지 점검할 만함(엔진은 `MouseClickedTime`을 리셋하는 방식으로 방지) ② 도착 후 2프레임 정지 샘플을 `drag` 끝에 덧붙이면 호버/드롭 타깃 안정화에 유리 ③ 큰 휠 델타는 프레임 분할(이미 `-Notches` 단위로 샘플 분할 시 동일). 위키 `Test-Engine-Reference-Functions`는 `imgui_test_engine.wiki.git`에 존재하지 않아 **원문 없음**(저장소 위키 페이지는 `Automation-API`·`Overview`·`Setting-Up` 등 9개, 함수 레퍼런스는 `imgui_te_context.h` 주석이 원본).
  - (보강, `gh api` 원문 열람) Dear ImGui Test Engine `imgui_te_engine.cpp`·`imgui_te_context.cpp`(main): 마우스는 연속 상태값(`Inputs.MousePosValue`/`MouseButtonsValue`/`MouseWheel`)을 프레임마다 `io.AddMousePosEvent`/`AddMouseButtonEvent`/`AddMouseWheelEvent`로 적용하고, 키는 `Inputs.Queue`에 쌓아 프레임마다 비웁니다(수정키는 `ImGuiMod_*`와 Left 키를 함께 `AddKeyEvent`). `MouseDown`/`KeyDown`/`KeyUp`/`MouseWheel`은 동작마다 `Yield()`로 프레임을 넘겨 한 번에 하나씩만 보냅니다. 즉 "동작 하나 = 프레임 하나, 키 큐는 순서대로"이며 `InjectedReplayer`는 같은 보장을 이벤트 스트림으로 일반화한 것입니다. https://raw.githubusercontent.com/ocornut/imgui_test_engine/main/imgui_test_engine/imgui_te_engine.cpp
  - Playwright v1.65.2 `server/chromium/crInput.ts`(`gh api`): `Input.dispatchMouseEvent`의 `move/down/up/wheel`마다 `modifiers: toModifiersMask(modifiers)`를 같은 이벤트에 실어 보냅니다. Puppeteer `cdp/Input.ts`도 키보드가 `_modifiers` 비트를 유지해 모든 마우스 이벤트에 `modifiers: this.#keyboard._modifiers`를 싣습니다. 즉 CDP 모델은 수정키 상태를 이벤트에 동봉해 순서 문제를 없애고, 우리는 메시지 규약을 바꾸지 않는 대신 단일 스트림 순서로 같은 보장을 얻습니다.
  - 스크린샷 좌표 변환 조사: `trycua/cua`의 `libs/cua-driver/rust/crates/platform-windows/src/dpi.rs`는 캡처·입력 스레드를 `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2`로 올려 "물리 픽셀 좌표" 계약을 지키고(가상화되면 진행하지 않음), `CursorTouch/Windows-MCP`의 `tools/display.py`는 디스플레이별 effective DPI·scale을 노출합니다. `UI-TARS-desktop`·`microsoft/UFO`는 코드 검색(`gh api search/code`)에서 해당 변환 소스를 찾지 못해 미확인입니다. 반영: `bg_input.ps1`이 PMv2를 선언하고 물리 픽셀로 계산한 뒤 `Scale`로 나눕니다.
  - Playwright `Mouse` API: `mouse.move(x, y, {steps})`는 현재 위치에서 목적지까지 `steps`개의 보간 mousemove를 보내고(기본 1), `down`/`up`/`wheel(deltaX, deltaY)`는 각각 별도 이벤트(`wheel`은 스크롤 완료를 기다리지 않음, v1.15~): https://playwright.dev/docs/api/class-mouse
  - SDL3: `SDL_SetWindowsMessageHook`은 TranslateMessage 이전에 모든 Windows 메시지에 콜백을 호출하고 false를 돌려주면 처리를 중단(SDL 3.2.0+, 메인 스레드): https://wiki.libsdl.org/SDL3/SDL_SetWindowsMessageHook ; 휠 이벤트는 `SDL_EVENT_MOUSE_WHEEL`/`SDL_MouseWheelEvent`: https://wiki.libsdl.org/SDL3/SDL_EventType
  - `WM_MOUSEWHEEL`: 델타는 `WHEEL_DELTA`(120)의 배수, 양수 = 사용자 반대(앞) 방향, `GET_WHEEL_DELTA_WPARAM`: https://learn.microsoft.com/en-us/windows/win32/inputdev/wm-mousewheel (2025-07). 우리 `WM_APP+0x13`은 같은 단위를 따릅니다.
- **드래그 유실 원인과 수정(실측)**: 빠른 드래그가 일부만 반영되던 원인은 에디터의 `scene.patch` 재구성이 아니라 **플랫폼의 활동 판정 버그**였습니다. `mouse_active = now - ticks < 1500`에서 `ticks = GetTicks()|1`이 짝수 ms에 `now`보다 1 커지면 unsigned 언더플로로 "활동 종료"가 되어, 에디터가 드래그 도중 버튼을 뗌→다음 프레임 다시 누름(`MouseClicked`)으로 처리했습니다(프레임별 로그로 `clk=1`과 `ActiveId` 0 복귀를 확인). 같은 프레임 내 `ImGui` 활성 ID는 레이블 기반 ID 스택이라 `scene.patch`의 엔티티 재생성에 영향을 받지 않습니다. 수정 후 인스펙터 Position X를 `-Steps 20`으로 +200px(0.05/px) 드래그하면 정확히 10.000이 되고(live-sync 20회), 헤드리스 테스트가 40px → 2.0±0.15를 검증합니다. 부수적으로 편집 직후 죽은 엔티티 핸들 접근(abort)도 고쳤습니다.
- **한계**: (1) (해결됨: 단일 이벤트 스트림) 예전에는 키와 마우스가 별도 목록이라 수정키를 먼저 떼면 뒤늦게 재생되는 클릭이 수정키 없이 보였습니다. (2) 값이 바뀔 때마다 `scene.patch`가 월드를 다시 만들어 프레임당 약 20ms가 추가됩니다(드래그 정확도에는 영향 없음, 미최적화). (3) 계층 패널은 다중 선택이 없어 수정키+클릭은 다른 위젯으로 검증: Ctrl+클릭으로 `DragFloat`가 텍스트 입력으로 바뀜, 검색창에서 Shift+←×4 텍스트 범위 선택 후 치환 확인. (4) (해결됨) 플레이어는 마우스 위치·버튼·휠을 스크립트에 노출합니다(6.3). (5) 좌표 변환은 창 사각형과 캡처 이미지의 원점이 같다고 가정합니다(이 환경에서 스크린샷 1296×759 = `GetWindowRect` 크기로 실측, DPI 96). 다른 캡처 도구가 그림자·프레임을 잘라내면 `-CoordSpace window`와 오프셋을 직접 조정해야 합니다. 배율 125% 이상은 이 환경에서 실측하지 못했습니다(식은 `Scale`로 나눔).

### 6.3 플레이어 마우스 (스크립트 API)
`ctx.getMouse()` → `{x, y, buttons, wheelX, wheelY}`(창 클라이언트 좌표, `buttons` 비트 1 왼쪽·2 오른쪽·4 가운데, 휠은 이번 업데이트의 노치, +y = 위/앞), `ctx.isMouseDown(0|1|2|"left"|"right"|"middle")`, `ctx.getWheel()` → `{x, y}`. 선언은 `sdk/ts/yunreal.d.ts`·`dts_generator.cpp`, 바인딩은 `quickjs_bindings.cpp`, 호스트 입력은 `IScriptEngine::set_mouse_state()`입니다(스크립트 API 일반은 `04-scripting-and-hotreload.md`).
- 실제 SDL 이벤트(이동·버튼·`SDL_EVENT_MOUSE_WHEEL`)와 주입 이벤트를 모두 반영합니다. 주입 제스처가 활성(마지막 마우스 메시지 후 1.5초 이내이거나 재생 대기 중)인 동안은 에디터와 같은 규칙으로 **주입 위치·버튼만** 쓰고 실제 커서는 무시하며, 끝나면 실제 상태로 돌아갑니다.
- 휠은 누적되어 다음 `step_update` 한 번에만 보이고 그 뒤 0이 됩니다(프레임에 고정 스텝이 0개든 여러 개든 한 번만 소비). 헤드리스·MCP `sim.step`은 `set_mouse_state`를 호출하지 않으므로 항상 x=y=0, 버튼 0, 휠 0이라 결정론적입니다.
- 실측(플레이어, `%TEMP%` 씬의 로그 스크립트): 클릭 → `btn=1`이 약 100ms, 드래그 5스텝 → 프레임당 (20,12)px씩 `x=320…400`, 휠 +3노치 → `wheel=0,1`, 휠 −2노치 → `wheel=0,-1`, 1.5초 후 `x=0,y=0`(실제 커서 미이동).

## 7. AI UX P0: 룩 프리셋 · `camera.frame_qa` · 도구 조회와 QA 게이트 규약

클린룸 구현입니다(외부 AGPL 코드·스키마를 열람하거나 이식하지 않았고, 값과 스키마는 YunReal 컴포넌트 필드에 맞춰 새로 정했습니다). 실측 수치는 `docs/experiments/exp_ff_p0_ai_ux/REPORT.md`에 있습니다.

### 7.1 룩 프리셋 (`yr_scene` `look_preset.hpp`)
- `LookPresetRegistry::with_builtins()`가 8종(`studio_pbr`, `cinematic_agx`, `daylight_exterior`, `cine_golden_hour`, `cine_storm`, `jeju_morning_haze`, `jeju_overcast_wind`, `jeju_golden_coast`)을 담습니다. 각 프리셋은 `PostProcessVolume`·`SkyAtmosphere`·`DirectionalLight` 필드의 **부분 델타**와 태양 각도(`sun_elevation_deg` = 라이트 피치의 부호 반전, `sun_azimuth_deg` = 라이트 요)입니다.
- 병합 규칙: 기존 컴포넌트 ⊕ 프리셋 델타 ⊕ 호출자 `look_overrides`(객체는 재귀 병합, 그 외 값은 교체). 알 수 없는 필드·잘못된 타입은 `InvalidArgument`입니다.
- 선택적 JSON 프리셋 팩: `{"presets":[{"name","description","look":{...}}]}`(최대 256 KiB·64개, 이름 `[a-z0-9_]{1,48}`, 내장 이름 덮어쓰기 금지, 전부 성공하거나 전부 실패). 경로는 `mesh.*`와 같은 경로 정책(`allowed_path_roots` 또는 작업 폴더·씬 폴더로 제한, `.json`만)을 따릅니다.
- MCP: `look.list_presets`, `scene.apply_look_preset`(라이브 씬에 남김), `render.capture_aov`·`render.capture_review_pack`의 `look_preset`/`look_overrides`/`look_pack_path`. 캡처용 룩은 `/entities` 교체 패치로 적용하고 캡처 뒤(실패 포함) 스냅샷으로 되돌려 같은지 검증합니다(`ReviewPackReport.look_restored`).

### 7.2 `camera.frame_qa` (`yr_scene` `camera_frame_qa.hpp`)
- 렌더 0회의 CPU 진단입니다. 대상 AABB(Transform 스케일의 단위 상자 또는 Collider, 회전 반영)를 핀홀 카메라(YXZ 오일러, -Z 전방, 수직 FOV)로 투영해 `screen_coverage`·`headroom`·가장자리 여백을 계산하고, 근평면 앞 클리핑을 처리합니다. 카메라 구체(`near_clearance`)는 지형 높이(`terrain_height_fn` 훅)와 모든 엔티티 AABB에 대해 검사하며, `horizon_roll_deg`는 카메라 오른쪽 벡터의 수평 기울기입니다.
- 씬을 수정하지 않습니다. 실패한 샷마다 "대상 합집합 중심을 보며 여백·점유율 한도를 만족하는 최소 거리 → 지형/상자 밖으로 밀어내기"를 반복해 포즈를 제안하고, 제안 포즈가 다시 검사를 통과해야 `resolved`로 표시합니다. 패치는 RFC 6902(`/entities/<n>/components/Transform/…` 또는 `/camera_keys/<i>/…`)입니다.
- 한계: 부모 Transform과 임의 메시 경계는 반영하지 않습니다(`scene.place_grounded`와 같은 단위 상자 가정). 지형이 없는 씬은 지형 검사를 건너뜁니다.

### 7.3 QA 게이트 응답 규약과 도구 조회
- `output_mode:"gate"`(`camera.frame_qa`, `mesh.lint`): `{passed,status,failures[{code,metric,value,limit,target?,fix?}],omitted_count,suggested_patches}`를 **1,800 바이트 이하**로 만듭니다. 초과하면 실패 목록을 절반씩 줄이고(그다음 패치를 줄임) `omitted_count`(패치가 잘리면 `omitted_patches`)에 기록합니다. `compact:true`는 full 응답에서 힌트·통과 샷을 뺍니다. 기본값(`full`)은 기존 응답과 같습니다.
- `mesh.lint`의 `suggested_patches`는 요청 본문 기준 RFC 6902 패치로, 의도된 겹침(`/lint/allowed_overlaps`)·고정 부품(`/lint/anchored_parts`) 면제만 제안합니다(기하 수정은 제안하지 않음).
- `tools.index` → `tools.domain` → `tools.describe`(`fields` 발췌) → `tools.template`는 호출 시점의 레지스트리를 조회하므로 나중에 등록된 도구도 포함합니다. 도메인은 도구 이름의 `.` 앞부분입니다.

## 8. AI UX P1: 메시 품질 지표 · `mesh.shape_diff` · `batch.run` 조건부 DAG

클린룸 구현입니다(외부 AGPL 코드·스키마를 열람하거나 이식하지 않았고, 표준 기하·영상처리·그래프 알고리즘으로 새로 설계했습니다). 실측 수치는 `docs/experiments/exp_ff_p1_qa_dag/REPORT.md`에 있습니다.

### 8.1 렌더 품질 지표 (`yr_asset` `mesh_quality.hpp`, MCP `mesh.lint`의 `quality`)
- `quality` 객체를 주면 기계 Lint 결과에 다음 지표를 더합니다(주지 않으면 응답은 기존과 같음). 결함 유형과 게이트 `metric` 이름: `razor_edge`(`razor_edge_ratio`, 볼록 에지 중 면 법선이 `razor_angle_deg`=100° 넘게 꺾이는 에지의 **길이 비율**, 한도 0.02), `shading_pinch`(`shading_pinch_count`, `pinch_angle_deg`=12° 미만 모서리가 6개 이상 모이고 그 법선이 10° 넘게 퍼진 정점 수 — 평면 캡 팬은 제외, 한도 0), `sliver`(`sliver_ratio`, 최장 변² / (2·면적) > 100인 삼각형 비율, 한도 0.05), `uv_overlap`(`uv_overlap_ratio`, 부품별 UV 래스터에서 2회 이상 덮인 셀 / 덮인 셀, top-left 채움 규칙, 한도 0.01), `texel_density`(`texel_density_cv`, 삼각형별 √(UV 면적/표면 면적)의 면적 가중 변동계수, 한도 0.35).
- 위상 지표는 위치가 비트 단위로 같은 정점을 용접한 메시에서, UV 지표는 렌더 정점(하드 에지·UV 이음 분리)에서 잽니다. 레시피는 내보낼 렌더 메시(박스 투영 UV)를 그대로 쓰며, 박스 투영 UV는 의도적으로 타일링되므로 `check_uv_overlap` 기본값이 레시피는 `false`, `.glb`는 `true`입니다.
- 게이트의 `suggested_patches`는 위반한 한도를 측정값으로 올리는 면제 패치(`add /quality/max_*`)입니다.

### 8.2 `mesh.shape_diff` (`yr_asset` `mesh_shape_diff.hpp`)
- 레시피·`.glb` 메시를 `front`(+Z에서, 오른쪽 +X)·`side`(+X에서, 오른쪽 −Z)·`top`(+Y에서, 오른쪽 +X·위 −Z) 직교 투영으로 CPU 래스터화(픽셀 중심 샘플)합니다. 레퍼런스 `.png`는 `bg_mode:"alpha"`(α ≥ 128) 또는 `"corner_color"`(네 귀퉁이 평균색과 채널 차 > `bg_tolerance`)로 전경을 분리하고, 작업 해상도(`resolution`, 긴 변 기본 256)로 다수결 축소한 뒤 사방에 긴 변의 1/4만큼 여백을 둡니다.
- 등방 정렬: 높이 맞춤(가로 중심) 후보와 너비 맞춤(아래·위·중앙 고정) 후보 중 IoU 최대를 고르되, 너비 맞춤은 IoU를 0.02 넘게 올릴 때만 채택합니다(가로 늘어남은 "모든 슬라이스가 넓음"으로, 상단이 잘린 메시는 남은 부분에 맞춰 "상단 슬라이스 누락"으로 읽히게 하기 위함).
- 지표: `silhouette_iou`, `contour_chamfer_px`(두 외곽선 사이 평균 거리, 정확한 유클리드 거리 변환), `aspect_ratio_err_pct`(투영 경계 vs 레퍼런스 원본 해상도 경계), `slice_errors[]`(두 실루엣이 덮는 행을 위에서부터 N등분: 평균 폭, `width_err_pct`, `scale_x_hint`, `offset_x_m`, `status` ok·too_wide·too_narrow·missing·extra·empty), 모든 슬라이스가 같은 배율을 원하면 `global_scale_x_hint`.
- 읽기 전용입니다. `diff_overlay_out`은 확장자 `.png`·경로 가둠·링크 해석·레퍼런스 자체 덮어쓰기 금지·`overwrite` 없이는 기존 파일 보존 규칙으로 원자적 저장합니다(초록 일치, 빨강 메시만, 파랑 레퍼런스만, 어두운 배경). 레퍼런스는 32 MiB·한 변 8192px 이하입니다.

### 8.3 `batch.run` 조건부 DAG
- `{steps:[{id, tool, params, only_if_pass?}], dry_run, output_mode, include_outputs}`. `06-orchestration-dag.md`(워커 DAG: 소유 범위를 나눠 충돌 없이 병렬 실행하고 게이트에서 통합)와 같은 원칙으로, **실행 전에 계획 전체를 검증**하고 실패를 격리합니다: 스텝 1~32개, id `[A-Za-z0-9_-]{1,64}` 중복 금지, 등록된 도구만, `batch.run` 중첩 금지, `params`는 객체, `@id…` 참조와 `only_if_pass` 대상 존재, 순환 없음(칸 알고리즘, 준비된 스텝은 선언 순). 검증 실패는 `dry_run`과 실제 실행 모두 오류로 거부합니다.
- `params` 안의 문자열 `"@step.a.0.b"`는 그 스텝 출력 JSON의 값(타입 유지)으로 바뀝니다. `"@@…"`는 `@`로 시작하는 리터럴입니다. 참조는 암묵적 의존성입니다.
- 스텝의 `passed`는 출력의 `passed` 불리언, 없으면 `ok` 불리언, 둘 다 없으면 참입니다. `only_if_pass` 대상이 실행되지 않았거나 통과하지 않으면 `skipped`, 읽는 스텝이 `failed`/`skipped`면 역시 `skipped`, 도구 오류는 `failed`(독립 스텝은 계속 실행).
- 영수증: `status`(`ok` = 실패한 스텝 없음, `failed`, dry_run은 `valid`), `passed`(전 스텝 실행·통과), `order`, 스텝별 `status`·`duration_ms`·`passed`·`summary`(최상위 스칼라 최대 8개)·`output`(full 모드). `output_mode:"gate"`는 통과하지 못한 스텝만 실패 목록으로 담은 1,800 바이트 이하 게이트 응답입니다.

## 9. AI UX P2: GPU 스키닝 · 클립 임포트/편집 · 모션 QA (`anim.*`)

클린룸 구현입니다(외부 AGPL 코드·스키마를 열람하거나 이식하지 않았고, 표준 스키닝·수치 미분·계산 기하 알고리즘으로 새로 설계했습니다). 실측 수치는 `docs/experiments/exp_ff_p2_motion/REPORT.md`에 있습니다.

### 9.1 glTF 리그와 GPU 스키닝
- `yr_animation` `gltf_rig.hpp`: `load_gltf_rig()`가 스킨 관절(부모를 스킨 안으로 재매핑, 관절이 아닌 조상 노드 변환은 루트 관절에 접음)·IBM·TRS 애니메이션(LINEAR, STEP은 다음 키 직전 복제 키, CUBICSPLINE은 값만)·스킨 메시(POSITION·NORMAL·JOINTS_0·WEIGHTS_0, 가중치 정규화)를 읽습니다. 트랙 순서 = 스킨 관절 순서 = 팔레트 순서. `skin_vertices_lbs()`는 CPU 기준 LBS입니다.
- `AnimationSystem::sample_pose()`는 ozz SamplingJob + LocalToModelJob 결과(로컬 TRS, 모델 행렬)를 돌려줍니다.
- `yr_render_skin` `SkinnedMeshRenderer`(`shaders/skin/skinning.slang`): 컴퓨트 `cs_skin`이 본 팔레트(StructuredBuffer `float4x4`, 열 우선)로 정점별 4-본 LBS를 계산해 스키닝 버퍼(위치·법선)에 쓰고, 래스터 패스가 그 버퍼를 `SV_VertexID`로 읽어 깊이 시험·램버트로 그립니다. 메인 렌더 그래프와 독립입니다(본편 PBR 경로·ECS 연결은 다음 단계).

### 9.2 클립 편집 (`yr_animation` `clip_edit.hpp`, MCP `anim.import`·`anim.edit`)
- `ClipEditOp{op, joint, t0, t1, ...}`: `smooth`(창을 `fps` 격자로 재샘플 후 [1 2 1]/4 필터 `passes`회, 창 끝 키 고정), `bridge`(창 안쪽을 양 끝 값과 창 바깥 한 프레임 차분 기울기로 정한 3차 Hermite 곡선으로 교체 — 스파이크·점프 제거, 회전은 시작 키 기준 회전 벡터로 보간), `rotate_delta`(부모 공간 축·각도, `rotation' = delta(w·angle)·rotation`), `translate_delta`(부모 공간 오프셋), `retime`(구간 재생 속도 `speed`, 뒤 키 이동·길이 변경). 블렌드 `w(t)`: `bump`(smoothstep 진입·이탈 `blend_sec`), `ramp_hold`(구간에서 0→1, 이후 1 유지), `step`. 편집 창은 원 곡선 샘플로 조밀화하므로 창 밖 곡선은 변하지 않습니다. 잘못된 연산은 전부 거부(원자적).
- 파일 `.yrclip.json`(`format:"yunreal.anim_clip.v1"`): 스켈레톤 바인드 포즈 + 관절별 `[time,x,y,z(,w)]` 키. `anim.import`는 glTF 애니메이션마다 하나를 쓰고(`overwrite` 없이는 덮어쓰지 않음, 전부 검증 후 기록), `anim.edit`는 `ops`를 순서대로 적용해 ozz로 빌드 검증 후 원자적으로 씁니다. 경로 규칙은 다른 MCP 파일 도구와 같습니다.

### 9.3 모션 QA (`yr_animation` `motion_qa.hpp`, MCP `anim.qa`)
- `sample_motion()`(ozz 샘플링) → `analyze_motion()`(순수 함수). 검사: `popping`(로컬 회전의 각가속도 = 쿼터니언 로그 각속도의 차분, 접지 전환 ±`contact_guard_sec` 밖), `jerk`(관절 모델 위치의 3차 차분; 조상 관절의 팝핑으로 설명되는 구간은 생략), `foot_slide`(접지 중인 접촉점의 수평 속도·이동 거리), `com_drift`(뼈 길이 가중 질량 중심의 지면 투영이 접지 접촉점 사각형들의 볼록 껍질에서 `support_margin_m` 넘게 벗어난 구간). 접지는 접촉점별 최저 높이 + `contact_height_m`. `impacts`(의도된 타격) 창과 겹치는 구간은 면제(`exempt`).
- `suggested_edits`는 9.2 연산입니다: 팝핑 → 해당 관절 `smooth`(초과 비율로 통과 수·여유 프레임 결정), 저크 → 전 관절 `smooth`, 미끄러짐 → 루트 `translate_delta`(`ramp_hold`, 미끄러진 거리 상쇄), 드리프트 → 상체 균형 관절 `rotate_delta`(지지 다각형 쪽으로 기울임, 각가속도 한도의 절반을 넘지 않는 블렌드).
- `anim.qa`는 `edits`를 먼저 적용한 뒤 분석합니다. `output_mode:"gate"`의 `suggested_patches`는 `{"op":"add","path":"/edits/-","value":<편집 연산>}`이라 같은 요청에 적용해 재실행하면 재검사가 되고, 같은 값을 `anim.edit`의 `ops`로 쓰면 고친 클립이 저장됩니다. `batch.run`에서 `anim.import → anim.qa(gate) → anim.edit(only_if_pass)`로 묶을 수 있습니다.

## 10. 사운드 도구 (`audio.*`, 항목 175)
`engine/ai_bridge/src/mcp_audio_tools.cpp`, 도메인 `audio`(`tools.list_domains`). 장면 편집 도구는 `on_live_sync`로 실행 중인 에디터·플레이어에 바로 반영됩니다. 컴포넌트·클립 규약은 `03-ecs-and-scene-schema.md`의 "2026 사운드" 절.
- `audio.list_procedural_presets`: WAV 없는 절차적 프리셋(`wind`, `leaves`, `waves`, `rain`, `waterfall`, `footsteps`)과 파라미터 기본값·범위·ECS 바인딩(`WindSettings.strength` 등).
- `audio.add_procedural_sound`: `preset`, `params`(파라미터 이름 → 수), `name`(있으면 그 엔티티를 갱신), `position`, `bed`(true면 `AmbientLayer` 침대, 아니면 공간 루프 `AudioSource`), `volume`, `max_distance`, `gain`, `occlusion`. 응답의 `engine_driven`은 `params`에 적지 않아 장면 컴포넌트가 구동할 파라미터 목록입니다(적은 값은 클립에 고정).
- `audio.configure_listener`: 첫 활성 `AudioListener`의 `async_pipeline`, `acoustics`, `binaural`, `acoustic_rays`(4~64로 자름)를 바꿉니다. 활성 청취자가 없으면 `NotFound`.
- `audio.preview_procedural`: 장치 없이 `clip`을 `seconds`(≤ 30) 동안 렌더해 `rms`·`rms_dbfs`·`peak`·`spectral_centroid_hz`(와 저장했으면 `wav` 경로)를 돌려줍니다. `drive`(슬롯 값), `trigger_hz`(발소리 등), `output_path`(장면 폴더 안 `.wav`, 다른 파일 도구와 같은 경로 규칙)를 받습니다. 에이전트가 "더 거친 바람" 같은 요청을 수치로 확인하고 파라미터를 고르는 용도입니다.

### 10.1 오디오 생성 도구 (항목 215, `YR_ENABLE_AUDIO_GEN`)

`engine/ai_bridge/src/mcp_audio_gen_tools.cpp`. CMake 옵션 `YR_ENABLE_AUDIO_GEN`(기본 꺼짐)을 켠 빌드에만 등록됩니다. 출력 경로는 다른 파일 도구와 같은 규칙(장면 폴더 안 `.wav`)입니다.
- `audio.gen_status`: ONNX Runtime 로드 상태·경로·버전, 모델 캐시 위치와 Kokoro 파일별 존재·해시 확인 여부, 생성 결과 캐시 위치.
- `audio.tts`: `text`(영어; 한글이 섞이면 거부 — Kokoro-82M에 한국어 음성 없음), optional `voice`(`af_heart`·`af_bella`·`am_michael`·`am_adam`), `speed`, `output_path`, `threads`, `download`(기본 true: 모델이 없으면 고정 URL에서 받아 SHA-256 확인), `spell_unknown`(사전에 없는 단어를 철자로 읽기, 기본은 거부), `max_attempts`, `use_cache`, `inject_faults`(시험용 `silence`·`clip`·`over_level`). 음소열·토큰 수·청크 수·G2P/추론 ms·RTF·게이트 시도 내역·WAV 경로와 음소별 구간 `spans`를 돌려줍니다. 결과 캐시는 `<key>.wav` + `<key>.tts.json`(음소·구간·버전) 묶음이라 적중 때도 음소가 그대로 옵니다. 사이드카가 없거나 맞지 않으면 합성 없이 G2P와 강제 정렬만 다시 하고 `realigned: true`로 알립니다(항목 225).
- `audio.generate_sfx`: `prompt`(키워드 → 레시피, 예: "short retro laser", "heavy explosion") 또는 `recipe`, optional `seed`, `output_path`, `max_attempts`, `use_cache`, `inject_faults`. 원시 출력·완성 출력 게이트 결과와 시도별 시드를 돌려줍니다.
- `audio.verify_wav`: `path`, optional `tonal`, `loop`(기본 false. 끝→처음 이음매의 샘플 점프·레벨 단차를 파일 내부 분포와 비교, 실패 코드 `loop_seam`), `limits`(`WavGateLimits` 필드 덮어쓰기). 판정(`pass`·`verdict`·`failures`)과 측정값(라우드니스 LUFS, 트루 피크 dBTP, 클리핑 구간·오버 수, 무음 비율, DC, 클릭 수, 스펙트럼 평탄도)을 돌려줍니다.

절차적 SFX v2(항목 219, `engine/ai_bridge/src/mcp_audio_gen_v2_tools.cpp`, 같은 빌드 옵션). v1 응답·출력은 그대로이고, `version: 2`를 준 호출만 새 경로를 탑니다.
- `audio.generate_sfx`에 optional `version`(기본 1)과 `preset`(v2 프리셋 객체를 직접 줄 때; 없으면 `prompt` 키워드로 내장 프리셋을 고름)을 더했습니다. v2 응답에는 `version`, `preset`(이름·설명·레이어 수), `generate_ms`가 붙습니다. v2 프리셋은 `engine/audio_gen/presets/sfx/*.json`(빌드 때 실행 파일에 넣음): v1 15종 + `door_creak`, `glass_break`, `casing_drop`, `hydraulic_door`, `gunshot`, `metal_scrape`, `steam`. 프롬프트 수식어 short/long/big/small/low/high, 재질 단어(metal·wood·glass·stone·concrete·brass), indoor/hall/tunnel(초기 반사 켬)을 받습니다.
- `audio.gen_status`에 `sfx_v2_presets`, `modal_materials`를 더했습니다.
- `audio.modal_impact`: `material`(metal·glass·stone·wood·concrete·casing·bell_bar), `impulse`(N·s), `speed`(m/s), `mass`(kg, 0이면 크기에서), `size`(m), `position`, `strength`(−1이면 임펄스에서), `modes`(0이면 재질 기본), `seed`, `output_path`, `bench_runs`. 모드 수·길이·접촉 시간·최저 모드 Hz·세기·WAV 게이트·AVX2 사용 여부와, `bench_runs`>0이면 원샷 전체 합성 ms(p50/p99/max)·이벤트 비용(보이스 생성 + 첫 512프레임)·512프레임 블록 ms를 돌려줍니다.
- `audio.modal_fit`: 합성에 의한 분석(Analysis-by-Synthesis). `material`의 공식 모드 `reference_modes`개(기본 256, 갈라진 쌍 포함)로 조밀 기준음을 렌더하고 FFT 피크 + STFT 감쇠 직선 맞춤으로 `max_modes`개 표(비율·감쇠·이득)를 뽑습니다. `apply: true`면 실행 중 재질 표를 바꾸고, 응답 `json`을 `presets/materials/<재질>.json`에 넣으면 다음 빌드부터 기본값이 됩니다. `reference_wav`/`fitted_wav`로 왕복 비교 WAV를 씁니다.
- 런타임: `ImpactAudio.clip`이 `modal:<재질>`이면 Jolt 접촉의 임펄스·법선 속도·무거운 쪽 질량·콜라이더 크기를 연속값으로 붙여 믹싱 스레드 스트리밍 보이스(`ModalVoice`, 256프레임 블록)로 재생합니다(`AudioEngine::set_clip_synthesizer`). `YR_ENABLE_AUDIO_GEN`을 끈 빌드에서는 등록되지 않아 기존 동작 그대로입니다.

### 10.2 버스 믹서·SoundCue·성도 합성·Steam Audio (Phase G3-b)

앞의 다섯은 실행 중인 엔진이 있어야 하는 런타임 도구(`engine/runtime/src/runtime_audio_mcp.cpp`)이고 장면 파일은 바꾸지 않습니다. 컴포넌트·파일 규약은 `03-ecs-and-scene-schema.md`의 "버스 믹서와 SoundCue" 절, 기록은 `docs/experiments/phase_g3b/LOG.md`.
- `audio.mixer`: `enable`, `config`(믹서 JSON 파일), `snapshot`(`explore`·`tension`·`pause`)과 `fade_s`, `rtpc`(이름 → 수), `state`(이름 → 단어), `bus_volume`(버스 → 0~1). 버스 레벨·덕킹 dB·보이스·가상 보이스·빼앗김·드롭·리미터 감쇠와 장치 끊김 수, Steam Audio 시뮬레이션 시간을 돌려줍니다. 한 번 켠 믹서는 엔진을 다시 시작할 때까지 켜져 있습니다.
- `audio.cue_play`: `clip`(`cue:<장면 기준 경로>.cue.json[?param=값&switch=단어]`), `position`, `volume`, `pitch`, `seed`, `params`, `switches`. 처음 쓸 때 큐를 컴파일하고 믹서를 켭니다.
- `audio.cue_render`: 같은 인자에 `output_path`, `seconds`, `count`, `spacing_s`. 별도 믹서로 오프라인 렌더해 WAV·트루 피크·LUFS를 돌려줍니다(게임 소리는 그대로).
- `audio.music`: `load`(음악 JSON), `play`, `go_to`(전환 표에 따라 박·마디·구간 끝에 맞춤), `stop`, `fade_ms`, `rtpc`.
- `audio.bake_reverb`: 실행 중 장면의 음향 지오메트리에서 바닥 격자 프로브의 잔향을 구워 `output_path`에 씁니다(`YR_ENABLE_STEAM_AUDIO` 빌드). 그 파일을 `AudioListener.steam_reverb`에 적습니다.
- `audio.configure_listener`에 `steam_audio`, `steam_reverb`(`""`·`"trace"`·파일)를 더했습니다.
- `audio.generate_vocal`(`YR_ENABLE_AUDIO_GEN`): 성도 포먼트 모델로 으르렁·비명·신음 등을 만듭니다. `clip`은 키워드나 `formant:<프리셋>?seed=&pitch=&tract=<cm>&seconds=&growl=&breath=&jitter=&shimmer=&sub=`, 또는 `preset` 객체. WAV 게이트로 판정합니다.

## 11. 복셀 도구 (`voxel.*`, 항목 213)

`VoxelVolume`(03 문서)이 있는 실행 중인 플레이어에서만 쓰는 훅 도구입니다. 볼륨이 없으면 `NotFound`.

- `voxel.status`: 청크 수(LOD별 표시·대기), 삼각형·정점, SDF 표본·메시·GPU 바이트(예약 포함), 세트 교체 횟수, 편집 수, 바디 수·실패, 콜라이더 삼각형(단순화 전/후), 워커 ms 통계(`generate`, `edit`, `mesh`, `collider`, 편집 청크당·편집 전체), 메인 스레드 ms 통계(`update`, `main`, `upload`, `body`)와 가장 느린 프레임 내역(`worst_frame`), 메인 스레드 0.5 ms 초과 프레임 수(`hitches`)를 돌려줍니다. `reset_timings: true`면 통계를 비우고, `seam_audit: true`면 표시 중인 모든 청크 메시를 합쳐 열린 모서리·비다양체 모서리·방향 불일치(영역 경계·퇴화 삼각형 제외)를 셉니다.
- `voxel.edit`: `op`(`add`/`remove`), `center`(월드 m), `radius_m`. `snap_to_surface: true`면 카메라에서 `center` 쪽으로 물리 레이캐스트해 맞은 점을 중심으로 씁니다(LOD0 콜라이더가 있는 곳만). 편집은 다음 프레임 워커에서 영향 청크만 다시 메싱되고, 메인 스레드는 완성된 청크를 교체만 합니다. `wait: true`면 커밋될 때까지(`timeout_ms`, 기본 2000) 렌더하며 기다린 뒤 `voxel.status`와 같은 내용을 돌려줍니다.

## 12. 컷신·트리거 도구 (`sequence.*`, `trigger.*`, 항목 239)

실행 중인 플레이어의 훅 도구입니다. 형식과 규칙은 03 문서의 "컷신 시퀀스"·"공간 트리거"를 봅니다.

- `sequence.validate`: `path`. 구조·시간, 그리고 실행 중인 장면 기준으로 엔티티·클립·파일·이벤트 도구를 검사해 문제마다 JSON 경로를 돌려줍니다. 파일을 고친 뒤 먼저 부릅니다.
- `sequence.play`: `path`, optional `start_s`, `paused`(시뮬레이션을 멈춘 채 열기), `watch`(파일이 바뀌면 시각을 유지하고 다시 읽기). 이미 재생 중이면 오류입니다.
- `sequence.control`: `action`(`pause`/`resume`/`seek`/`skip`/`stop`), `time_s`.
- `sequence.status`: 시각, 상태 해시, 샷·카메라, `locale` 자막, 끝난·도는 이벤트, 대기열, 갱신 비용, `after` 이후 기록(최근 256개, 읽어도 지워지지 않음).
- `trigger.status`: 지금 겹친 쌍, 카운터, `after` 이후 Enter/Exit와 이유.
- `trigger.teleport`: `entity`, `position`, optional `yaw_deg`. 열린 쌍에 Exit(teleport)를 먼저 냅니다.

AI가 만들고 사람이 고치는 순서: 파일 작성 → `sequence.validate` → `sequence.play {paused, watch}` → `sequence.control seek`와 `render.capture_aov`로 확인 → 파일 저장(자동 반영) → 사람은 `director.luau`에서 스크럽.

## 13. AnimGraph·노티파이 도구 (`anim_graph.*`, Phase G3-a)

`engine/runtime/src/runtime_anim_graph.cpp` (`yr_anim`, `ozz-animation v0.17.0`). 기본 꺼짐(연결하지 않은 `SkinnedCharacter`는 기존 `CharacterAnimator` 경로를 그대로 실행해 0비용·0픽셀 차이). 스키마는 `schemas/yun.anim_graph.schema.json`.

- `anim_graph.attach`: `entity`(비우면 모든 활성 캐릭터), optional `graph_json`(비우면 휴머노이드 기본 1D/2D·상체 마스크·IK·노티파이 그래프), `iframe_interval_sec`(기본 `0.5`), `extract_root_motion`(기본 `true`), `root_motion_enabled`(기본 `false`), `optimize`.
- `anim_graph.set`: `entity`, optional `state`, `transition_sec`, `transition_mode`(`quintic`/`spring`/`crossfade`), `speed`, `strafe_x`, `strafe_y`, `upper_weight`, `seek_time_s`, `seek_emit_notifies`, `root_motion_enabled`, `two_bone_ik`(`name`/`enabled`/`target`/`pole`/`weight`/`soften`), `aim_ik`(`name`/`enabled`/`target`/`weight`), `clear_notifies`.
- `anim_graph.status`: `entity`, optional `after_serial`. 활성 상태, 시각/비율, 이너셜라이제이션 진행률·최대 관절 회전 변화(deg/frame), IK 도달 여부·오차(m·deg), 루트 모션 델타/누적 이동량, `hit_window_active` 상태, `after_serial` 이후 발생한 상승/하강 에지 노티파이 목록(`footstep`/`vfx`/`hit_window`/`audio`/`custom`)을 반환합니다.
- `anim_graph.detach`: `entity`에서 AnimGraph를 분리하고 기본 `CharacterAnimator`로 복귀합니다.
