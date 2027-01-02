# tools/lod_qa — LOD 시각 검사와 GPU 비용 추정

Rare-Works/game-assets(MIT, 커밋 `95e644cd25d22a3aa1d060efeed2322267bb769b`)의 LOD 색·실루엣 휴리스틱과 텍스처 메모리 추정을 numpy·pillow CPU 래스터라이저로 다시 썼다. 원본 `scripts/lod_quality/measure.py`(Blender·Node·`gltf-transform` 필요)는 실행하지 않았고 코드도 복사하지 않았다. 네트워크·외부 프로세스·파일 삭제가 없다.

```powershell
python -X utf8 -B tools/lod_qa/lod_qa.py original.glb lod1.glb
python -X utf8 -B tools/lod_qa/tests/test_lod_qa.py            # 단위 시험
python -X utf8 -B tools/lod_qa/tests/test_lod_qa.py --report   # 자체 시험 메시 수치
```

## 자체 시험 메시 실측 (2027-01-03)

허리선 색 경계가 있는 두 색 격자를 한 줄 걸러 줄인 LOD(삼각형 1/4). 모든 경우 실루엣 차이 0.

| 격자 n | 경계 이동 % | 색 패치 픽셀(≥20이면 경고) | 결과 |
|---|---|---|---|
| 6 | 8.333 | 81 | 잡음 |
| 10 | 5.000 | 81 | 잡음 |
| 14 | 3.571 | 81 | 잡음 |
| 18 | 2.778 | 63 | 잡음 |
| 26 | 1.923 | 36 | 잡음 |
| 34 | 1.471 | 27 | 잡음 |
| 50 | 1.000 | 9 | **놓침** |
| 16(대조, 이동 0) | 0.000 | 0 | 정상 |

구(원본 4,096삼각형, 실루엣 ≥2%이면 경고): 32×16(1,024) 0.56% 정상, 16×8(256) 2.98%, 8×4(64) 13.10%, 6×3(36) 18.99%, 앞면에 구멍(3,982) 16.06% 경고. 원본 비용: draws 1, 삼각형 4,096, 정점 2,145, 텍스처 0.333 MiB(밉 포함).

이 시험 메시는 합성이며 LOD도 meshoptimizer가 아니라 행 제거로 만들었다. 업스트림 표(8개 격자 9,008삼각형, 검출 9·놓침 2)와 직접 비교할 수 없다.

## 한계

삼각형 리스트, 정지 자세, 조명 없는 기본색, 임베디드 이미지만. Draco·meshopt 압축과 sparse accessor는 오류. 경고 기준은 YunReal 예산이 아니다.
