"""고정 메시 대응점과 카메라를 사용하는 얼굴 형상 게이트."""

from hashlib import sha256
from pathlib import Path

import numpy as np


def file_digest(path):
    return sha256(Path(path).read_bytes()).hexdigest()


def read_locked(path, expected_digest):
    content = Path(path).read_bytes()
    if sha256(content).hexdigest() != expected_digest:
        raise ValueError("잠긴 입력의 SHA-256이 다릅니다.")
    return content


def surface_points(vertices, triangles, face_indices, weights):
    """형상 수정 이후에도 동일한 토폴로지와 삼각형 내부 좌표를 사용한다."""
    weights = np.asarray(weights, dtype=float)
    if (weights.ndim != 2 or weights.shape[1] != 3
            or not np.all(np.isfinite(weights)) or np.any(weights < -1e-8)
            or not np.allclose(weights.sum(axis=1), 1, rtol=0, atol=1e-8)):
        raise ValueError("삼각형 내부 좌표가 유효하지 않습니다.")
    samples = np.asarray(vertices)[np.asarray(triangles)[face_indices]]
    return np.einsum("ni,nij->nj", weights, samples)


def bind_surface(matrix, vertices, triangles, pixels):
    """정방향 광선에 처음 맞는 삼각형을 선택한다. 윤곽 밖 표시는 검토가 필요하다."""
    matrix = np.asarray(matrix, dtype=float)
    pixels = np.asarray(pixels, dtype=float)
    if pixels.ndim != 2 or pixels.shape[1] != 2 or not len(pixels) or not np.all(np.isfinite(pixels)):
        raise ValueError("유효한 화면 좌표가 필요합니다.")
    samples = np.asarray(vertices, dtype=float)[triangles]
    center = -np.linalg.solve(matrix[:, :3], matrix[:, 3])
    directions = np.linalg.solve(matrix[:, :3], np.c_[pixels, np.ones(len(pixels))].T).T
    first = samples[:, 1] - samples[:, 0]
    second = samples[:, 2] - samples[:, 0]
    offset = center - samples[:, 0]
    cross_offset = np.cross(offset, first)
    faces, weights = [], []
    for ray in directions:
        cross_ray = np.cross(ray, second)
        determinant = np.einsum("ij,ij->i", first, cross_ray)
        inverse = np.divide(1., determinant, out=np.zeros_like(determinant),
                            where=np.abs(determinant) > 1e-12)
        u = np.einsum("ij,ij->i", offset, cross_ray) * inverse
        v = (cross_offset @ ray) * inverse
        depth = np.einsum("ij,ij->i", second, cross_offset) * inverse
        hits = np.flatnonzero((depth > 0) & (u >= 0) & (v >= 0) & (u + v <= 1))
        if not hits.size:
            raise ValueError("광선과 맞닿는 메시 표면이 없습니다.")
        index = hits[np.argmin(depth[hits])]
        faces.append(int(index))
        weights.append((1 - u[index] - v[index], u[index], v[index]))
    return np.array(faces, dtype=int), np.array(weights, dtype=float)


def project(matrix, points):
    """정방향 깊이가 양수인 3×4 핀홀 카메라로 투영한다."""
    matrix = np.asarray(matrix, dtype=float)
    points = np.asarray(points, dtype=float)
    projected = points @ matrix[:, :3].T + matrix[:, 3]
    if not np.all(np.isfinite(projected)) or np.any(projected[..., 2] <= 0):
        raise ValueError("투영할 점이 카메라 앞에 있어야 합니다.")
    return projected[..., :2] / projected[..., 2, None]


def errors(reference, observed, mm_per_px):
    reference = np.asarray(reference, dtype=float)
    observed = np.asarray(observed, dtype=float)
    if (reference.shape != observed.shape or reference.ndim != 2
            or reference.shape[1] != 2 or not len(reference)
            or not np.all(np.isfinite(reference)) or not np.all(np.isfinite(observed))
            or not np.isfinite(mm_per_px) or mm_per_px <= 0):
        raise ValueError("같은 순서의 유효한 기준점과 양의 환산 비율이 필요합니다.")
    offsets = np.linalg.norm(reference - observed, axis=1)
    rms, peak = float(np.sqrt(np.mean(offsets**2))), float(offsets.max())
    return {
        "distances_px": offsets.tolist(),
        "rms_px": rms, "max_px": peak,
        "rms_mm": rms * mm_per_px, "max_mm": peak * mm_per_px,
        "limit_px": 1 / mm_per_px, "passed": peak <= 1 / mm_per_px,
    }


def alignment(reference, observed, eligible, mm_per_px):
    """얼굴 내부에 사전 지정한 점만으로 배율 및 평행이동 경고를 계산한다.

    허용 오차는 실제 투영 오차와 제안 보정량에 각각 적용된다.
    """
    reference = np.asarray(reference, dtype=float)[eligible]
    observed = np.asarray(observed, dtype=float)[eligible]
    raw = errors(reference, observed, mm_per_px)
    centered = observed - observed.mean(axis=0)
    spread = np.sum(centered**2)
    if spread <= 0:
        raise ValueError("얼굴 정렬에는 서로 다른 위치의 점이 필요합니다.")
    scale = float(np.sum(centered * (reference - reference.mean(axis=0))) / spread)
    if scale <= 0:
        raise ValueError("얼굴 정렬의 배율이 양수여야 합니다.")
    translation = reference.mean(axis=0) - scale * observed.mean(axis=0)
    aligned = scale * observed + translation
    return {
        "scale": scale, "translation_px": translation.tolist(),
        "raw": raw,
        "correction": errors(observed, aligned, mm_per_px),
        "residual": errors(reference, aligned, mm_per_px),
    }


def triangulate(matrices, pixels):
    """실행 가능한 3D 점의 재투영 오차를 구한다. 잔차는 하한이 아니다."""
    matrices = np.asarray(matrices, dtype=float)
    pixels = np.asarray(pixels, dtype=float)
    if matrices.shape != (len(pixels), 3, 4) or pixels.shape != (len(matrices), 2) or len(pixels) < 2:
        raise ValueError("서로 대응하는 두 시점 이상이 필요합니다.")
    constraints = matrices[:, :2] - pixels[:, :, None] * matrices[:, 2, None]
    rows = constraints.reshape(-1, 4)
    point, _, rank, _ = np.linalg.lstsq(rows[:, :3], -rows[:, 3], rcond=None)
    if rank < 3:
        raise ValueError("시점에서 3D 점을 결정할 수 없습니다.")
    for _ in range(12):
        projections = np.array([project(camera, point) for camera in matrices])
        depths = matrices[:, 2, :3] @ point + matrices[:, 2, 3]
        jacobian = (matrices[:, :2, :3] - projections[:, :, None] * matrices[:, 2, None, :3])
        step = np.linalg.lstsq(
            (jacobian / depths[:, None, None]).reshape(-1, 3),
            (pixels - projections).ravel(), rcond=None,
        )[0]
        point += step
        if np.linalg.norm(step) < 1e-10:
            break
    return point, np.array([project(camera, point) for camera in matrices])


def epipolar_bound(first, second, a, b):
    """두 관측점을 하나의 3D 점으로 설명하는 최대 픽셀 오차의 보수적 하한."""
    first = np.asarray(first, dtype=float)
    second = np.asarray(second, dtype=float)
    a, b = np.append(a, 1), np.append(b, 1)
    center = -np.linalg.solve(first[:, :3], first[:, 3])
    x, y, z = second @ np.append(center, 1)
    cross = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    fundamental = cross @ np.linalg.solve(first[:, :3].T, second[:, :3].T).T
    line_b, line_a = fundamental @ a, fundamental.T @ b
    offset = abs(float(b @ line_b))
    linear = np.linalg.norm(line_a[:2]) + np.linalg.norm(line_b[:2])
    quadratic = np.linalg.norm(fundamental[:2, :2], ord=2)
    # |bᵀFa| ≤ r (||(Fa)xy|| + ||(Fᵀb)xy||) + r² ||Fxy||.
    denominator = linear + np.sqrt(linear**2 + 4 * quadratic * offset)
    return float(2 * offset / denominator) if denominator else 0.0
