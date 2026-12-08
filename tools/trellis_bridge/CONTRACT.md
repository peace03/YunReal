# TRELLIS.2 원격 워커 계약 v1

YunReal 저장소에는 워커(서버) 구현이 없습니다. 이 문서는 워커를 만들거나 외부 서비스를 감싸는 쪽이 지켜야 하는 HTTP/JSON 계약입니다. 클라이언트는 `trellis_client.py`(Python 표준 라이브러리만 사용)입니다.

## 1. 네트워크 원칙

- 기본 동작은 오프라인입니다. `unpack`과 `yunreal_cli trellis import`, MCP `asset.convert_generated`는 네트워크를 쓰지 않습니다.
- `generate`만 요청을 보내며, `--url` 인자나 `YUNREAL_TRELLIS_URL` 환경변수가 없으면 아무것도 보내지 않고 실패합니다.
- URL은 `https`만 허용합니다. 평문 `http`는 `127.0.0.1`·`localhost`·`::1`에만 허용합니다. URL에 자격 증명을 넣을 수 없습니다.
- 인증이 필요하면 `YUNREAL_TRELLIS_TOKEN`을 `Authorization: Bearer`로 보냅니다. 토큰은 출력하거나 파일에 쓰지 않습니다.
- 리다이렉트는 따라가지 않습니다.
- 로컬 파일 이름은 보내지 않습니다(`image_name`은 `input.png` 또는 `input.jpg`).

## 2. 요청

`POST {url}/v1/trellis2/generations`, `Content-Type: application/json`

```json
{
  "schema_version": "1",
  "image_name": "input.png",
  "image_base64": "<PNG 또는 JPEG, 32 MiB 이하>",
  "options": {
    "seed": 0,
    "resolution": 1024,
    "decimation_target": 1000000,
    "texture_size": 2048,
    "texture_format": "png"
  }
}
```

| 필드 | 의미 |
| --- | --- |
| `resolution` | 512, 1024, 1536 중 하나 |
| `decimation_target` | 워커의 `o_voxel.postprocess.to_glb` 감면 목표. 최종 예산 감면은 YunReal이 수행 |
| `texture_size` | 워커 베이크 텍스처 한 변. YunReal 상한은 8192 |
| `texture_format` | 항상 `png`. 워커는 `glb.export(path, extension_webp=False)`로 내보내야 함 |

TRELLIS.2 공식 예제는 `extension_webp=True`로 내보냅니다. YunReal은 WebP를 받지 않으므로 워커에서 반드시 끄십시오.

## 3. 응답

동기 응답 하나입니다(폴링 없음). HTTP 200:

```json
{
  "schema_version": "1",
  "status": "succeeded",
  "artifacts": [
    {
      "role": "model",
      "file_name": "model.glb",
      "size_bytes": 123,
      "sha256": "<16진수 64자>",
      "data_base64": "..."
    }
  ]
}
```

실패는 `{"schema_version":"1","status":"failed","error":"..."}` 입니다.

| `role` | 확장자 | 필수 |
| --- | --- | --- |
| `model` | `.glb` | 예 |
| `albedo`, `normal`, `metallic_roughness`, `emissive`, `occlusion` | `.png`, `.jpg`, `.jpeg` | 아니요. 있으면 GLB 내장 텍스처를 대체 |

클라이언트 검증: 아티팩트 6개 이하, 역할·파일명 중복 금지, `file_name`은 `[A-Za-z0-9_.-]`(선행 `.`·`..` 금지), 아티팩트당 256 MiB·응답 512 MiB 상한, `size_bytes`와 `sha256` 일치. 모든 항목을 검증한 뒤에 쓰며, 기존 파일은 덮어쓰지 않고, 중간에 실패하면 이번에 만든 파일을 지웁니다.

## 4. 모델 GLB 요구 사항

- 자체 완결 바이너리 glTF 2.0(외부 버퍼 금지). 이미지는 내장 또는 같은 폴더 아래의 PNG/JPEG.
- 재질은 하나. 여러 재질은 거부합니다.
- 삼각형 4,000,000개 이하, 파일 256 MiB 이하.
- `NORMAL`·`TANGENT`가 없으면 YunReal이 생성합니다. `COLOR_0`은 버리고 경고합니다.

## 5. 사용 예

```powershell
# 저장해 둔 워커 응답에서 (네트워크 없음)
python tools/trellis_bridge/trellis_client.py unpack --response response.json --download-dir raw --import-to assets/rock --cli build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe

# 로컬 GLB를 바로 변환
yunreal_cli trellis import model.glb --out assets/rock --max-triangles 30000

# 원격 워커 (URL을 명시한 경우에만 호출)
python tools/trellis_bridge/trellis_client.py generate --image concept.png --url https://worker.example --download-dir raw --import-to assets/rock
```

`--download-dir`은 비어 있는 폴더를 쓰십시오. `--import-to`는 다운로드 폴더와 다른 폴더여야 원본 GLB가 보존됩니다.
