#pragma once
// Generic clip-space depth fitting and constant-buffer ViewProj/Proj matrix decomposition.
// Header-only so unit tests can verify math directly without RenderDoc or GPU replay.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace rdc::cam {

// Fits z_c = outA * w_c + outB over finite samples with w_c > 1e-3.
// Performs one trimmed refit when outliers are present, requiring >= 80% inliers.
inline bool fitDepthLine(const std::vector<std::pair<float, float>> &samples,
                         double &outA, double &outB, double &outMaxRelErr) {
    std::vector<std::pair<double, double>> pts;
    pts.reserve(samples.size());
    for (auto &[wf, zf] : samples) {
        if (std::isfinite(wf) && std::isfinite(zf) && wf > 1e-3f)
            pts.emplace_back(double(wf), double(zf));
    }
    if (pts.size() < 8) return false;

    auto ols = [](const std::vector<std::pair<double, double>> &v, double &a, double &b) -> bool {
        if (v.size() < 6) return false;
        double sw = 0, sz = 0, sww = 0, swz = 0;
        double minW = v[0].first, maxW = v[0].first;
        for (auto &[w, z] : v) {
            sw += w; sz += z; sww += w * w; swz += w * z;
            minW = std::min(minW, w); maxW = std::max(maxW, w);
        }
        if (maxW <= minW * 1.01) return false;
        double n = double(v.size());
        double det = n * sww - sw * sw;
        if (std::abs(det) <= 1e-12 * sww * n) return false;
        a = (n * swz - sw * sz) / det;
        b = (sz - a * sw) / n;
        return std::isfinite(a) && std::isfinite(b);
    };

    auto relErr = [&](double w, double z, double pa, double pb) {
        double denom = std::max({1e-4, std::abs(z), std::abs(pb)});
        return std::abs(z - (pa * w + pb)) / denom;
    };

    double a = 0, b = 0;
    if (!ols(pts, a, b)) return false;

    double maxErr = 0.0;
    for (auto &[w, z] : pts) maxErr = std::max(maxErr, relErr(w, z, a, b));

    if (maxErr > 1e-3) {
        // Robust initial estimate via split-half median slope + median intercept.
        auto sortedPts = pts;
        std::sort(sortedPts.begin(), sortedPts.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
        size_t half = sortedPts.size() / 2;
        std::vector<double> slopes;
        for (size_t i = 0; i + half < sortedPts.size(); ++i) {
            double dw = sortedPts[i + half].first - sortedPts[i].first;
            if (dw > 1e-4) slopes.push_back((sortedPts[i + half].second - sortedPts[i].second) / dw);
        }
        if (!slopes.empty()) {
            std::nth_element(slopes.begin(), slopes.begin() + slopes.size() / 2, slopes.end());
            double ra = slopes[slopes.size() / 2];
            std::vector<double> intercepts;
            intercepts.reserve(sortedPts.size());
            for (auto &[w, z] : sortedPts) intercepts.push_back(z - ra * w);
            std::nth_element(intercepts.begin(), intercepts.begin() + intercepts.size() / 2, intercepts.end());
            double rb = intercepts[intercepts.size() / 2];

            std::vector<std::pair<double, double>> inliers;
            inliers.reserve(pts.size());
            for (auto &[w, z] : pts) {
                if (relErr(w, z, ra, rb) <= 5e-3) inliers.emplace_back(w, z);
            }
            if (inliers.size() * 10 >= pts.size() * 8 && ols(inliers, a, b)) {
                maxErr = 0.0;
                for (auto &[w, z] : inliers) maxErr = std::max(maxErr, relErr(w, z, a, b));
            }
        }
    }

    if (maxErr > 1e-3 || b <= 1e-4) return false;
    outA = a;
    outB = b;
    outMaxRelErr = maxErr;
    return true;
}

inline void fallbackProjection(double aspect, double fitP22, double fitP32, float outProj6[6]) {
    double py = 1.7320508075688772; // 60 deg vertical FOV
    double px = py / std::max(0.1, aspect);
    outProj6[0] = float(px);
    outProj6[1] = float(py);
    outProj6[2] = 0.f;
    outProj6[3] = 0.f;
    outProj6[4] = float(fitP22);
    outProj6[5] = float(fitP32);
}

// Scans a raw constant-buffer byte block at 16-byte offsets for a perspective
// Proj or composite ViewProj matrix matching (aspect, fitP22, fitP32).
// If reverseZFlipped is true, the raw captured matrix maps near=0..far=1 while
// fitP22/fitP32 are in flipped Reverse-Z space (z_flipped = w - z_raw).
inline bool decomposeProjectionFromCBuffer(const uint8_t *bytes, size_t byteLen,
                                         double aspect, double fitP22, double fitP32,
                                         bool reverseZFlipped,
                                         float outProj6[6], float outWorldBasis9[9],
                                         bool &outHasWorldBasis) {
    if (!bytes || byteLen < 64 || aspect <= 0.05 || fitP32 <= 1e-4) return false;
    double bestScore = 1e30;
    bool found = false;
    float bestProj[6]{};
    float bestBasis[9]{};
    bool bestHasBasis = false;

    auto dot3 = [](const double a[3], const double b[3]) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    auto norm3 = [&](const double a[3]) { return std::sqrt(dot3(a, a)); };

    auto evalCandidate = [&](const double c0[3], const double c1[3], const double c2[3], const double c3[3],
                             double zConst, bool hasBasisCandidate) {
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(c0[i]) || !std::isfinite(c1[i]) || !std::isfinite(c2[i]) || !std::isfinite(c3[i]))
                return;
        if (!std::isfinite(zConst)) return;

        double len3 = norm3(c3);
        if (len3 < 0.995 || len3 > 1.005) return;
        double f[3] = {c3[0] / len3, c3[1] / len3, c3[2] / len3};

        double p20 = dot3(c0, f);
        double ux[3] = {c0[0] - p20 * f[0], c0[1] - p20 * f[1], c0[2] - p20 * f[2]};
        double p00 = norm3(ux);

        double p21 = dot3(c1, f);
        double uy[3] = {c1[0] - p21 * f[0], c1[1] - p21 * f[1], c1[2] - p21 * f[2]};
        double p11 = norm3(uy);

        if (p00 <= 0.1 || p00 > 50.0 || p11 <= 0.1 || p11 > 50.0) return;
        if (std::abs(p00 * aspect / p11 - 1.0) > 0.10) return;
        if (std::abs(p20) >= 0.35 || std::abs(p21) >= 0.35) return;

        double rx[3] = {ux[0] / p00, ux[1] / p00, ux[2] / p00};
        double ry[3] = {uy[0] / p11, uy[1] / p11, uy[2] / p11};
        double orthoErr = std::abs(dot3(rx, ry));
        if (orthoErr > 2e-3) return;

        double c2p[3] = {
            reverseZFlipped ? (c3[0] - c2[0]) : c2[0],
            reverseZFlipped ? (c3[1] - c2[1]) : c2[1],
            reverseZFlipped ? (c3[2] - c2[2]) : c2[2]
        };
        double p22Mat = dot3(c2p, f);
        double rem2[3] = {c2p[0] - p22Mat * f[0], c2p[1] - p22Mat * f[1], c2p[2] - p22Mat * f[2]};
        double depthVecErr = norm3(rem2);
        double p22Err = std::abs(p22Mat - fitP22);
        if (p22Err > std::max(0.02, 0.05 * std::abs(fitP22)) || depthVecErr > 0.02) return;

        // For pure perspective (no world rotation), also verify zConst agrees with fitP32.
        double pureZErr = 0.0;
        if (!hasBasisCandidate) {
            double p32Mat = reverseZFlipped ? -zConst : zConst;
            if (p32Mat <= 1e-4) return;
            pureZErr = std::abs(p32Mat - fitP32) / std::max(1e-4, std::abs(fitP32));
            if (pureZErr > 0.05) return;
        }

        double score = p22Err + depthVecErr + orthoErr + pureZErr + (hasBasisCandidate ? 0.0 : 0.005);
        if (score < bestScore) {
            bestScore = score;
            found = true;
            bestProj[0] = float(p00);
            bestProj[1] = float(p11);
            bestProj[2] = float(p20);
            bestProj[3] = float(p21);
            bestProj[4] = float(fitP22);
            bestProj[5] = float(fitP32);
            bestHasBasis = hasBasisCandidate;
            if (hasBasisCandidate) {
                // World axes (X, Y, Z) expressed in camera coordinates.
                bestBasis[0] = float(rx[0]); bestBasis[1] = float(ry[0]); bestBasis[2] = float(f[0]);
                bestBasis[3] = float(rx[1]); bestBasis[4] = float(ry[1]); bestBasis[5] = float(f[1]);
                bestBasis[6] = float(rx[2]); bestBasis[7] = float(ry[2]); bestBasis[8] = float(f[2]);
            }
        }
    };

    for (size_t off = 0; off + 64 <= byteLen; off += 16) {
        float m[16];
        std::memcpy(m, bytes + off, 64);

        // Convention 1: Row-major (clip = float4(pos, 1) * M) -> columns 0..3
        {
            double c0[3] = {m[0], m[4], m[8]};
            double c1[3] = {m[1], m[5], m[9]};
            double c2[3] = {m[2], m[6], m[10]};
            double c3[3] = {m[3], m[7], m[11]};
            bool isPureProj = std::abs(c3[0]) < 1e-5 && std::abs(c3[1]) < 1e-5 &&
                              std::abs(c3[2] - 1.0) < 1e-5 &&
                              std::abs(c0[1]) < 1e-5 && std::abs(c1[0]) < 1e-5 &&
                              std::abs(m[12]) < 1e-5 && std::abs(m[13]) < 1e-5 && std::abs(m[15]) < 1e-5;
            evalCandidate(c0, c1, c2, c3, double(m[14]), !isPureProj);
        }

        // Convention 2: Column-major (clip = M * float4(pos, 1)) -> rows 0..3
        {
            double c0[3] = {m[0], m[1], m[2]};
            double c1[3] = {m[4], m[5], m[6]};
            double c2[3] = {m[8], m[9], m[10]};
            double c3[3] = {m[12], m[13], m[14]};
            bool isPureProj = std::abs(c3[0]) < 1e-5 && std::abs(c3[1]) < 1e-5 &&
                              std::abs(c3[2] - 1.0) < 1e-5 &&
                              std::abs(c0[1]) < 1e-5 && std::abs(c1[0]) < 1e-5 &&
                              std::abs(m[3]) < 1e-5 && std::abs(m[7]) < 1e-5 && std::abs(m[15]) < 1e-5;
            evalCandidate(c0, c1, c2, c3, double(m[11]), !isPureProj);
        }
    }

    if (!found) return false;
    std::memcpy(outProj6, bestProj, sizeof(bestProj));
    outHasWorldBasis = bestHasBasis;
    if (bestHasBasis) std::memcpy(outWorldBasis9, bestBasis, sizeof(bestBasis));
    return true;
}

} // namespace rdc::cam
