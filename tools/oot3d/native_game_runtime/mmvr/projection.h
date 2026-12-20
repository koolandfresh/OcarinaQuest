#pragma once
// Majora's Mask VR's row-vector matrix (its projection.h), reduced to what the vendored gesture
// headers use: no OpenXR types here.
#include <cmath>
namespace mmvr {
struct Matrix {
    float m[4][4]{};
};
inline Matrix Multiply(const Matrix& a, const Matrix& b) {
    Matrix out;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k)
                out.m[i][j] += a.m[i][k] * b.m[k][j];
    return out;
}
} // namespace mmvr
