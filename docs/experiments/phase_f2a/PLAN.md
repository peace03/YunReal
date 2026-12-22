# Phase F2-a(항목 221) 계획 — C++23 코루틴·52 블렌드셰이프 얼굴 재생기·립싱크 팩

- 기준: `origin/main` `1ebfba3`(F1 병합본). 결과: [`LOG.md`](LOG.md), 미달·불가: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 병렬 워커 F2-b가 `packs.json` 매니페스트를 만든다. 이 작업은 그 전까지 `packs/lipsync/pack.json` 자체 초안 스키마를 쓰고, F2-b 병합 뒤 `packs.json`에 항목을 더하고 rebase한다.

## 1. `engine/coro`(`yr_coro`, Layer 1, `yr_core`만 참조)

ue5coro(MIT)의 **패턴만** 참고한다(코드 복사 없음. 복사가 생기면 `THIRD_PARTY_LICENSES.md`에 고지).

- `yr::coro::Task<T>`: 지연 시작, 대칭 전이로 중첩 `co_await`, 결과는 `Result<T>`(예외 없음).
- `Scheduler`(게임 스레드 하나가 소유, `tick(dt)` 한 번에 깨울 것만 깨움): `next_frame(n)`, `seconds(t)`(게임 시간·`time_scale`), `until(pred)`, `async(job)`(`yr::JobSystem` 워커에서 실행 → 다음 tick에 게임 스레드로 복귀), `when_all`, 첫 완료 `race`(대화 입력 대기 + 시간 제한).
- 취소·수명: `CancelToken`(소스 공유), 소유자 생존 확인(`Lifetime` 앵커 또는 술어). 취소/소유자 소멸 시 최상위 프레임을 파괴해 모든 지역 변수 RAII가 풀리고, 비동기 작업 결과는 버린다. 스케줄러 소멸 시 남은 프레임 전부 파괴.
- 시험(`tests/unit/coro`): 프레임·시간 대기 정확도, 중첩·반환값, 취소 시 소멸자 호출, 소유자 소멸, 비동기 로딩 복귀 스레드, 스케줄러 소멸 누수 0, 1만 개 동시 대기 비용.
- 노출: 런타임 MCP `coro.status`·`coro.cancel`·`coro.demo`, 스크립트 `yr.coro.wait(seconds)`·`yr.coro.nextFrame(n)`(Promise, 같은 스케줄러). 최소 데모 = 컷신(카메라 이동) + 대화 줄(립싱크 클립 + 음성) + 타이머 + 비동기 클립 로딩.
- 비용: 대기 중 코루틴 N(1·100·1만)개의 tick ms, 재개 1회 ns, 프레임 p50 영향.

## 2. `engine/facial`(`yr_facial`, Layer 2, `yr_core`만 참조)

- ARKit 52 이름 표(애플 문서 순서), 희소 블렌드셰이프 집합(정점 인덱스 + 위치 델타), 키프레임 클립(채널별 키, 선형/Catmull-Rom, JSON `*.yfacial.json`), 재생기(레이어: 립싱크·감정·깜빡임, 채널 마스크·가중 합·클램프, 페이드), 희소 누적 적용.
- 52 셰이프 절차 생성기: D1-a 캐릭터(MPFB2 CC0)에는 블렌드셰이프가 없으므로 머리 메시의 경계 루프(입·눈 구멍)에서 랜드마크를 찾아 셰이프 52개를 변위장으로 만든다(외부 에셋 복사 없음).
- 스키닝 연결: 모프 델타(바인드 공간)를 정점의 LBS 선형부(Σ wⱼ Mⱼ)로 돌려 D1-b 소프트 조직 임베딩 경로(`set_soft_offsets`)에 넣는다 = 스키닝 전 모프와 수학적으로 같다. 렌더러·셰이더 변경 없음. 얼굴을 켜지 않으면 임베딩을 만들지 않는다(기본 꺼짐).
- 런타임 MCP `facial.play`·`facial.set`·`facial.status`, 장면 스키마는 바꾸지 않음(런타임 상태).
- 시험: 이름 표, 클립 보간·왕복, 레이어 합성, 적용 결과 = 밀집 기준, 셰이프 생성기(좌우 대칭·국소성).

## 3. `pack:lipsync`(`packs/lipsync`, 오프라인 베이크)

- 1순위 NVIDIA Audio2Face-3D: SDK(MIT, GitHub `NVIDIA/Audio2Face-3D-SDK`)의 후처리·블렌드셰이프 솔버를 참고한 자체 Python 베이크 도구 + ONNX Runtime(MIT). 가중치는 HF `nvidia/Audio2Face-3D-v2.3-Mark`(회귀, 76 MB) / `-v3.0`(확산, 725 MB), NVIDIA Open Model License. 가중치는 `%LOCALAPPDATA%\YunReal\models`에만, Git 금지. 게이트(로그인·약관)가 걸린 것(Audio2Emotion)은 받지 않고 URL·절차만 보고.
- 실측: 라이선스 요지, RTX 3070 8 GB VRAM 최대치, 초당 베이크 시간, 품질.
- 폴백(자체 구현, C++ `yr_facial`): Kokoro G2P 음소 → 비짐 → ARKit 가중치, 음소 시간은 오디오 에너지·유성음 특징과 자체 DP 정렬로 추정, 동시조음 평활.
- 정량 비교(A2F를 기준으로): 입 벌림(jawOpen 등) 곡선 상관·MAE, 양순음(p/b/m) 입 닫힘 적중률, 립 간격(우리 메시에 적용한 윗·아랫입술 거리) 상관, 베이크 시간.
- 결과물: 문장별 `*.yfacial.json`(52채널 키프레임) + 감정 키, 런타임 부하 = 키프레임 샘플링뿐.

## 4. 가드레일·마감

- perf_gate PASS(1080p p50 ≤ 15.0 ms, 경로 D 13.2~13.7 ms), Vulkan 검증 오류 0, 디버그 전체 시험(지형 G-Buffer 2.0 ms 제외), `/W4 /WX` 0, 새 기능 끔 = 기존 결과 비트 동일(렌더 0픽셀).
- 시각 확인: 중립 vs 발화/감정 전/후 캡처 → `C:\Users\yph20\AppData\Local\YunReal\phase_f2_shots\`(승인 전 삭제 금지), 사본 `shots/`.
- 라이선스: 새 코드 의존성은 MIT/Apache/BSD만, `THIRD_PARTY_LICENSES.md` + `scripts/check_third_party_licenses.py`. GPL(espeak-ng 등) 금지.
- 끝나면 build·임시·가중치 캐시 삭제(정션은 rmdir 먼저), 미달은 IMPOSSIBLE.md에 정량 근거.
