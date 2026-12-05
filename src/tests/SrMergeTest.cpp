#include "SrMerge.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

bool approx(double a, double b, double eps = 1e-4)
{
    return std::abs(a - b) <= eps;
}

bool testChannelModesAndGains()
{
    // 4x2 synthetic CFA diamond:
    //   Row 0: G(3), B(2), G(3), B(2)
    //   Row 1: R(0), G(1), R(0), G(1)
    // Left half (cols 0..1) is dark/midtone S (below merge start);
    // Right half (cols 2..3) is clipped S (fully into R).
    const int width = 4;
    const int height = 2;
    const std::vector<uint8_t> channels = {
        3, 2, 3, 2,
        0, 1, 0, 1
    };
    const std::vector<uint16_t> sCfa = {
        2000, 2000, 10000, 10000,
        2000, 2000, 10000, 10000
    };
    const std::vector<float> projectedR = {
        100.0f, 100.0f, 1500.0f, 1500.0f,
        100.0f, 100.0f, 1500.0f, 1500.0f
    };

    superccd::SrCalibration cal;
    cal.gain[0] = 20.0;
    cal.gain[1] = 16.0;
    cal.gain[2] = 15.0;
    cal.intercept[0] = 0.0;
    cal.intercept[1] = 0.0;
    cal.intercept[2] = 0.0;
    cal.sClip[0] = cal.sClip[1] = cal.sClip[2] = 10000.0;
    cal.rClip[0] = cal.rClip[1] = cal.rClip[2] = 5000.0;
    const double nominalWhite = 10000.0;

    // 1. SOnly ignores R completely, even when S is clipped and R gains are non-default.
    {
        superccd::SrMergeParams params;
        params.channelMode = superccd::SrChannelMode::SOnly;
        params.rExposureEv = 1.5;
        params.rRedGain = 1.4;
        params.rBlueGain = 0.7;

        std::vector<float> out;
        const auto stats = superccd::mergeSr(
            sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
        if (stats.blendedSites != 0 || stats.replacedSites != 0) {
            std::fprintf(stderr, "SOnly should not blend/replace any sites\n");
            return false;
        }
        for (size_t i = 0; i < out.size(); ++i) {
            if (!approx(out[i], sCfa[i] / nominalWhite)) {
                std::fprintf(stderr, "SOnly mismatch at %zu: got %.5f expected %.5f\n",
                             i, out[i], sCfa[i] / nominalWhite);
                return false;
            }
        }
    }

    // 2. ROnly outputs pure calibrated R scaled by rExposureEv, rRedGain, rBlueGain.
    {
        superccd::SrMergeParams params;
        params.channelMode = superccd::SrChannelMode::ROnly;
        params.rExposureEv = 1.0; // x2
        params.rRedGain = 1.25;
        params.rBlueGain = 0.80;

        std::vector<float> out;
        const auto stats = superccd::mergeSr(
            sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
        if (stats.replacedSites != static_cast<size_t>(width * height)) {
            std::fprintf(stderr, "ROnly expected %d replaced sites, got %zu\n",
                         width * height, stats.replacedSites);
            return false;
        }
        // Check (row=1, col=2) -> R(0): 1500 * 20 * 2 * 1.25 / 10000 = 7.5
        if (!approx(out[6], 7.5)) {
            std::fprintf(stderr, "ROnly red highlight mismatch: got %.5f expected 7.5\n", out[6]);
            return false;
        }
        // Check (row=1, col=3) -> G(1): 1500 * 16 * 2 * 1.0 / 10000 = 4.8
        if (!approx(out[7], 4.8)) {
            std::fprintf(stderr, "ROnly green highlight mismatch: got %.5f expected 4.8\n", out[7]);
            return false;
        }
        // Check (row=0, col=3) -> B(2): 1500 * 15 * 2 * 0.8 / 10000 = 3.6
        if (!approx(out[3], 3.6)) {
            std::fprintf(stderr, "ROnly blue highlight mismatch: got %.5f expected 3.6\n", out[3]);
            return false;
        }
    }

    // 3. Merged mode: rMixStrength caps highlight handoff, while dark S stays untouched.
    {
        superccd::SrMergeParams params;
        params.channelMode = superccd::SrChannelMode::Merged;
        params.start = 0.70;
        params.width = 0.50;
        params.smoothness = 0.0;
        params.rMixStrength = 0.50;
        params.rExposureEv = -1.0; // x0.5
        params.rRedGain = 1.2;
        params.rBlueGain = 0.8;

        std::vector<float> out;
        const auto stats = superccd::mergeSr(
            sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
        if (stats.blendedSites != 4 || stats.replacedSites != 0) {
            std::fprintf(stderr, "Merged (mix=0.5) expected 4 blended / 0 replaced, got %zu / %zu\n",
                         stats.blendedSites, stats.replacedSites);
            return false;
        }
        // Dark pixels (cols 0..1) must remain pure S = 2000 / 10000 = 0.2
        if (!approx(out[0], 0.2) || !approx(out[1], 0.2) ||
            !approx(out[4], 0.2) || !approx(out[5], 0.2)) {
            std::fprintf(stderr, "Merged mode modified dark S pixels\n");
            return false;
        }
        // Clipped R site (idx 6): S=10000, R_eff = 1500 * 20 * 0.5 * 1.2 = 18000
        // mix=0.5 -> (10000 + 18000) * 0.5 / 10000 = 1.4
        if (!approx(out[6], 1.4)) {
            std::fprintf(stderr, "Merged red highlight mismatch: got %.5f expected 1.4\n", out[6]);
            return false;
        }
        // Clipped G site (idx 7): S=10000, R_eff = 1500 * 16 * 0.5 = 12000
        // mix=0.5 -> (10000 + 12000) * 0.5 / 10000 = 1.1
        if (!approx(out[7], 1.1)) {
            std::fprintf(stderr, "Merged green highlight mismatch: got %.5f expected 1.1\n", out[7]);
            return false;
        }
    }

    // 4. Merged mode with rMixStrength = 0.0 behaves identically to pure S.
    {
        superccd::SrMergeParams params;
        params.channelMode = superccd::SrChannelMode::Merged;
        params.start = 0.5;
        params.width = 0.5;
        params.rMixStrength = 0.0;

        std::vector<float> out;
        const auto stats = superccd::mergeSr(
            sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
        if (stats.blendedSites != 0 || stats.replacedSites != 0) {
            std::fprintf(stderr, "rMixStrength=0 should not blend any sites\n");
            return false;
        }
        if (!approx(out[6], 1.0)) {
            std::fprintf(stderr, "rMixStrength=0 should keep S=1.0, got %.5f\n", out[6]);
            return false;
        }
    }

    // 5. Independent S exposure and color balance affect S without altering R-only pixels.
    {
        superccd::SrMergeParams params;
        params.channelMode = superccd::SrChannelMode::Merged;
        params.start = 0.70;
        params.width = 0.50;
        params.smoothness = 0.0;
        params.rMixStrength = 1.0;
        params.sExposureEv = 1.0; // x2 on S
        params.sRedGain = 1.25;
        params.sBlueGain = 0.75;
        params.rExposureEv = 0.0;

        std::vector<float> out;
        superccd::mergeSr(
            sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
        // Dark S pixels:
        // idx 4 (row=1, col=0 -> R): 2000 * 2 * 1.25 / 10000 = 0.5
        // idx 5 (row=1, col=1 -> G): 2000 * 2 * 1.00 / 10000 = 0.4
        // idx 1 (row=0, col=1 -> B): 2000 * 2 * 0.75 / 10000 = 0.3
        if (!approx(out[4], 0.5) || !approx(out[5], 0.4) || !approx(out[1], 0.3)) {
            std::fprintf(stderr, "Independent S gain mismatch: R=%.4f G=%.4f B=%.4f\n",
                         out[4], out[5], out[1]);
            return false;
        }
        // Clipped R-replaced highlight (idx 6 -> R): 1500 * 20 / 10000 = 3.0 (unchanged by S gains)
        if (!approx(out[6], 3.0)) {
            std::fprintf(stderr, "S gains unexpectedly altered R highlight: got %.4f expected 3.0\n",
                         out[6]);
            return false;
        }
    }

    // 6. All 5 classic s7raw blend formulas (Simple, Type 1, Type 2, Easy, Linear).
    {
        const double m = 0.5;
        const double g = 2.0;
        const double n = 1.0;
        // idx 0: sCfa=2000 -> vs=0.2, projectedR=100 -> vr=0.01, vr^(1/2)=0.1
        // idx 2: sCfa=10000 -> vs=1.0, projectedR=1500 -> vr=0.15, vr^(1/2)=sqrt(0.15)
        const double vr0 = 0.01;
        const double vr2 = 0.15;
        const double vrG0 = std::pow(vr0, 1.0 / g);
        const double vrG2 = std::pow(vr2, 1.0 / g);

        struct FormulaCase {
            superccd::SrBlendFormula formula;
            double expect0;
            double expect2;
            const char *name;
        };
        const FormulaCase cases[] = {
            {superccd::SrBlendFormula::S7Simple,
             (1.0 - m) * 0.2 + m * vrG0,
             (1.0 - m) * 1.0 + m * vrG2,
             "S7Simple"},
            {superccd::SrBlendFormula::S7Type1,
             (1.0 - 2.0 * m * 0.2) * 0.2 + (8.0 * m * 0.2) * vrG0,
             (1.0 - 1.0) * 1.0 + (8.0 * m * 1.0) * vrG2,
             "S7Type1"},
            {superccd::SrBlendFormula::S7Type2,
             (1.0 - m) * 0.2 + vrG0 * n,
             (1.0 - m) * 1.0 + vrG2 * n,
             "S7Type2"},
            {superccd::SrBlendFormula::S7Easy,
             (1.0 - 2.0 * m * 0.2) * 0.2 + (2.0 * m * 0.2) * std::min(1.0, 2.0 * vrG0),
             std::min(1.0, 2.0 * vrG2),
             "S7Easy"},
            {superccd::SrBlendFormula::S7Linear,
             0.2,
             vr2 * 16.0 * n,
             "S7Linear"},
        };

        for (const auto &tc : cases) {
            superccd::SrMergeParams params;
            params.channelMode = superccd::SrChannelMode::Merged;
            params.blendFormula = tc.formula;
            params.s7Mix = m;
            params.s7Gamma = g;
            params.s7Power = n;
            std::vector<float> out;
            superccd::mergeSr(
                sCfa, projectedR, channels, width, height, cal, params, nominalWhite, out);
            if (!approx(out[0], tc.expect0, 2e-3) || !approx(out[2], tc.expect2, 2e-3)) {
                std::fprintf(stderr, "%s mismatch: got (%.5f, %.5f) expected (%.5f, %.5f)\n",
                             tc.name, out[0], out[2], tc.expect0, tc.expect2);
                return false;
            }
        }
    }

    std::printf("All SrMerge S/R channel control tests passed.\n");
    return true;
}

bool testNewBlendCurvesAndAutoBlend()
{
    // 1. Verify monotonicity, bounds, and endpoints of the 3 new curve formulas.
    const superccd::SrBlendFormula curveFormulas[] = {
        superccd::SrBlendFormula::FilmicSoftKnee,
        superccd::SrBlendFormula::HighlightPriority,
        superccd::SrBlendFormula::SnrOptimal
    };
    for (auto f : curveFormulas) {
        superccd::SrMergeParams p;
        p.blendFormula = f;
        p.start = 0.70;
        p.width = 0.50;
        p.smoothness = 0.50;
        p.rMixStrength = 1.0;

        if (!approx(superccd::srBlendWeight(0.0, p), 0.0) ||
            !approx(superccd::srBlendWeight(0.70, p), 0.0) ||
            !approx(superccd::srBlendWeight(1.0, p), 1.0)) {
            std::fprintf(stderr, "Curve formula %d failed endpoint check\n", static_cast<int>(f));
            return false;
        }
        double prev = 0.0;
        for (int i = 0; i <= 200; ++i) {
            const double s = static_cast<double>(i) / 200.0;
            const double w = superccd::srBlendWeight(s, p);
            if (w < prev - 1e-9 || w < 0.0 || w > 1.0) {
                std::fprintf(stderr, "Curve formula %d not monotonic/bounded at s=%.3f (w=%.5f prev=%.5f)\n",
                             static_cast<int>(f), s, w, prev);
                return false;
            }
            prev = w;
        }
    }

    // Verify FilmicSoftKnee and HighlightPriority actually produce distinct shapes.
    {
        superccd::SrMergeParams pFilmic, pHighlight;
        pFilmic.blendFormula = superccd::SrBlendFormula::FilmicSoftKnee;
        pHighlight.blendFormula = superccd::SrBlendFormula::HighlightPriority;
        pFilmic.start = pHighlight.start = 0.75;
        pFilmic.width = pHighlight.width = 0.50;
        pFilmic.smoothness = pHighlight.smoothness = 0.50;
        const double wFilmic = superccd::srBlendWeight(0.86, pFilmic);
        const double wHigh = superccd::srBlendWeight(0.86, pHighlight);
        if (std::abs(wFilmic - wHigh) < 0.05) {
            std::fprintf(stderr, "Expected FilmicSoftKnee (%.4f) and HighlightPriority (%.4f) to differ\n",
                         wFilmic, wHigh);
            return false;
        }
    }

    // 2. Verify recommendAutoBlend across 5 representative real-world scenarios.
    constexpr int W = 64, H = 64;
    const size_t N = static_cast<size_t>(W) * static_cast<size_t>(H);
    std::vector<uint8_t> channels(N, 1);
    superccd::SrCalibration cal;
    cal.gain[0] = cal.gain[1] = cal.gain[2] = 16.0;
    cal.sClip[0] = cal.sClip[1] = cal.sClip[2] = 10000.0;
    cal.rClip[0] = cal.rClip[1] = cal.rClip[2] = 5000.0;

    // 2a. Unclipped dark/midtone frame -> SnrOptimal keeping pure S (low rMixStrength)
    {
        std::vector<uint16_t> s(N, 3000);
        std::vector<float> r(N, 180.0f);
        const auto rec = superccd::recommendAutoBlend(s, r, channels, W, H, cal, 100.0);
        if (rec.formula != superccd::SrBlendFormula::SnrOptimal || rec.rMixStrength > 0.6) {
            std::fprintf(stderr, "AutoBlend unclipped case failed: formula=%d mix=%.2f (%s)\n",
                         static_cast<int>(rec.formula), rec.rMixStrength, rec.summary.c_str());
            return false;
        }
    }

    // 2b. High ISO (ISO 1600) with clipped highlights -> SnrOptimal with full R recovery
    {
        std::vector<uint16_t> s(N, 3000);
        std::vector<float> r(N, 180.0f);
        for (size_t i = 0; i < N / 10; ++i) {
            s[i] = 10000;
            r[i] = 1800.0f; // 1800*16 = 28800 -> +1.5 EV headroom
        }
        const auto rec = superccd::recommendAutoBlend(s, r, channels, W, H, cal, 1600.0);
        if (rec.formula != superccd::SrBlendFormula::SnrOptimal || rec.rMixStrength < 0.99 || rec.start < 0.85) {
            std::fprintf(stderr, "AutoBlend high-ISO case failed: formula=%d start=%.2f (%s)\n",
                         static_cast<int>(rec.formula), rec.start, rec.summary.c_str());
            return false;
        }
    }

    // 2c. Heavy highlight clipping at ISO 100 -> HighlightPriority
    {
        std::vector<uint16_t> s(N, 3000);
        std::vector<float> r(N, 180.0f);
        for (size_t i = 0; i < N / 8; ++i) {
            s[i] = 10000;
            r[i] = 3000.0f; // +2.26 EV headroom
        }
        const auto rec = superccd::recommendAutoBlend(s, r, channels, W, H, cal, 100.0);
        if (rec.formula != superccd::SrBlendFormula::HighlightPriority || rec.rHeadroomEv < 2.0) {
            std::fprintf(stderr, "AutoBlend heavy-HDR case failed: formula=%d ev=%.2f (%s)\n",
                         static_cast<int>(rec.formula), rec.rHeadroomEv, rec.summary.c_str());
            return false;
        }
    }

    // 2d. Broad bright portrait/sky tones at ISO 100 -> FilmicSoftKnee
    {
        std::vector<uint16_t> s(N, 3000);
        std::vector<float> r(N, 180.0f);
        for (size_t i = 0; i < N / 4; ++i) {
            s[i] = 8500; // Near-clip bright region (25%)
            r[i] = 530.0f;
        }
        for (size_t i = 0; i < N / 100; ++i) {
            s[i] = 9800; // 1% clipped
            r[i] = 1100.0f; // +0.8 EV headroom
        }
        const auto rec = superccd::recommendAutoBlend(s, r, channels, W, H, cal, 100.0);
        if (rec.formula != superccd::SrBlendFormula::FilmicSoftKnee) {
            std::fprintf(stderr, "AutoBlend portrait/sky case failed: formula=%d (%s)\n",
                         static_cast<int>(rec.formula), rec.summary.c_str());
            return false;
        }
    }

    // 2e. Balanced scene at ISO 200 -> SmoothCurve
    {
        std::vector<uint16_t> s(N, 3000);
        std::vector<float> r(N, 180.0f);
        for (size_t i = 0; i < N / 100; ++i) {
            s[i] = 9800;
            r[i] = 1200.0f; // +0.94 EV headroom
        }
        const auto rec = superccd::recommendAutoBlend(s, r, channels, W, H, cal, 200.0);
        if (rec.formula != superccd::SrBlendFormula::SmoothCurve) {
            std::fprintf(stderr, "AutoBlend balanced case failed: formula=%d (%s)\n",
                         static_cast<int>(rec.formula), rec.summary.c_str());
            return false;
        }
    }

    std::printf("All new blend curves & Auto Blend tests passed.\n");
    return true;
}

} // namespace

int main()
{
    return (testChannelModesAndGains() && testNewBlendCurvesAndAutoBlend()) ? 0 : 1;
}
