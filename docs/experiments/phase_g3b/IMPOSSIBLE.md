# Phase G3-b 한계·미달·생략 기록

## 1. RTNeural 기반 DDSP/RAVE: 생략

조건은 "허용 라이선스의 사전 학습 가중치가 있을 때만"이었고, 효과음에 쓸 수 있는 것을 찾지 못했다. RTNeural 자체는 BSD-3로 문제없다.

| 후보 | 라이선스 | 못 쓰는 이유 |
| :--- | :--- | :--- |
| acids-ircam/RAVE 및 Intelligent-Instruments-Lab·AEmotionStudio·anira-project의 rave 모델 | CC-BY-NC-4.0 | 비상업 |
| lancelotblanchard/rave_percussion, milex-info/rave-percussion | 없음 / unknown | 권리 불명 |
| shuoyang-zheng/jaspers-rave-models, memepottaboah/rave | other / openrail | 허용 라이선스 아님 |
| teamup-tech/MIDI-DDSP-weights | Apache-2.0 | 악기 전용 |
| nzxyin/sparc-ddsp-24k | MIT | 음성 보코더 |

조사에 없는 가중치가 있을 수는 있다.

## 2. 코어 텍스처 모델
- 제외: Stable Audio(게이트·별도 약관), AudioGen/MusicGen·TangoFlux(비상업), HunyuanVideo-Foley(별도 약관), Dasheng-AudioGen(16 kHz).
- 품질 흠: `door_creak`은 끝에 문 닫히는 소리가 붙고, `footstep_gravel`에는 두 번째 걸음이 섞였으며, `explosion_core`는 감쇠 없는 저음에 가깝다. 폭발음은 `envelope_ms`와 총성 트랜지언트로 보완했다.
- 생성한 WAV는 커밋하지 않는다. 팩을 만들지 않은 PC에서는 절차 클립이 대신 난다.

## 3. Steam Audio
- 부하가 큰 순간의 콜백 사용률이 주기의 **0.48~0.97**이다. 드롭은 0이었지만 여유가 얇다. 이보다 느린 CPU에서는 잔향을 구운 데이터로 쓰는 편이 안전하다.
- 최근접 HRTF는 방향이 격자 단위로 바뀐다. 블록 경계의 불연속은 측정되지 않았다.
- 충격 응답 길이를 1.0 s로 고정해, 더 긴 잔향은 거기서 끊긴다.
- 음질 우열은 수치와 스펙트로그램으로만 봤다. **사람의 청취 평가는 하지 않았다.** 그래서 기본은 꺼짐이다.
- CIPIC HRTF는 고지를 지키면 어떤 용도로도 쓸 수 있으나, 상용 제품에는 서면 표시를 요청한다(`THIRD_PARTY_LICENSES.md`).

## 4. 트루 피크 리미터
- 8배 검출기 기준 -1 dBTP를 지킨다. 백색 잡음을 더 촘촘한 16배·64탭 계측으로 재면 최대 약 **-0.50 dBTP**가 나온다. 0 dBTP는 넘지 않는다.
- 선행 버퍼 때문에 믹서 경로의 지연이 88프레임(1.8 ms) 늘었다.

## 5. 측정 조건
- `perf_gate`는 모두 네 번 돌렸다. 앞의 세 번은 다른 작업자가 GPU를 쓰던 중이라 실패가 나왔다(셋째 회차는 canyon·meadow의 p99/p50이 2.61·2.24로 1.8 초과). 기록한 값은 GPU 배경 부하 0~1%에서 다시 잰 넷째 회차다.
- `[bench175]`의 192음원 단계(음향+HRTF)는 10 ms 블록을 맞추지 못한다. 이번 변경의 영향인지 보려고 기준 커밋과 번갈아 3회씩 쟀다. 드롭은 기준 225/333/385, 이번 441/324/239이고 128음원 블록 평균은 기준 6.28~6.65 ms, 이번 6.30~6.54 ms로 같은 수준이다. 128음원에서는 기준 2/3/3회, 이번 0/1/0회 드롭이 났다. 다른 작업자의 시험이 CPU를 쓰던 때이며, 조용할 때의 과거 기록은 128음원 0회, 192음원 66~96회다
- MS1 장면(coast·canyon·meadow)은 이전 단계와 같이 생성 에셋 없이 쟀다.
- "기능 끔 0픽셀"은 렌더 코드·셰이더 변경이 없다는 근거이고, 이미지 비교는 하지 않았다.
- Kokoro 실제 합성 시험 2개는 모델이 캐시에 없어 건너뛰었다
