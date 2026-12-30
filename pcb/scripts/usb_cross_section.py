"""Quasi-static odd mode of the uniform ROCO USB cross sections (microns)."""

import itertools

import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.linalg import spsolve


def differential(inner, width, gap, mesh=3):
    # Symmetry plane at x=0 is virtual ground in odd mode. The line is at 1 V.
    # Conformal grid includes all material and conductor boundaries exactly.
    h = 99.4
    copper = 15.2 if inner else 35

    def axis(points):
        return np.unique(
            np.concatenate(
                [
                    np.linspace(a, b, int(np.ceil((b - a) / mesh)) + 1)
                    for a, b in itertools.pairwise(points)
                ]
            )
        )

    x = axis([0, gap / 2, gap / 2 + width, 900])
    y = axis(
        [-h, 0, copper, copper + 200] if inner else [-h, 0, copper, copper + 10, 800]
    )
    X, Y = np.meshgrid(x, y)
    signal = (X >= gap / 2) & (X <= gap / 2 + width) & (Y >= 0) & (Y <= copper)
    fixed = (X == 0) | (Y == -h) | signal
    if inner:
        fixed[-1, :] = True
    # Cell permittivity. Mask over and around outer traces approximated by
    # a planar mask surface 10 um above the copper.
    cy = (Y[1:, 1:] + Y[:-1, :-1]) / 2
    eps = np.where(cy < 0, 4.05, 4.6 if inner else np.where(cy < copper + 10, 3.5, 1.0))
    dx, dy = np.diff(x)[None, :], np.diff(y)[:, None]
    ids = np.arange(X.size).reshape(X.shape)

    def cap(er):
        horizontal = np.pad(er * dy / dx / 2, ((1, 1), (0, 0)))
        vertical = np.pad(er * dx / dy / 2, ((0, 0), (1, 1)))
        g = np.r_[
            (horizontal[1:] + horizontal[:-1]).ravel(),
            (vertical[:, 1:] + vertical[:, :-1]).ravel(),
        ]
        i = np.r_[ids[:, :-1].ravel(), ids[:-1, :].ravel()]
        j = np.r_[ids[:, 1:].ravel(), ids[1:, :].ravel()]
        A = coo_matrix(
            (np.r_[g, g, -g, -g], (np.r_[i, j, i, j], np.r_[i, j, j, i]))
        ).tocsr()
        free = ~fixed.ravel()
        v = signal.ravel().astype(float)
        v[free] = spsolve(A[free, :][:, free], -(A @ v)[free])
        return np.dot(g, (v[i] - v[j]) ** 2) * 8.8541878128e-12

    return 2 / (299792458 * np.sqrt(cap(eps) * cap(1)))


for inner, w in [(True, 115), (False, 135.6)]:
    for offset in (-10, 0, 10):
        print(
            "inner" if inner else "outer",
            w + offset,
            165 - offset,
            round(differential(inner, w + offset, 165 - offset), 2),
            flush=True,
        )
