#pragma once
// WARMTH: learns each track and only steps in where that track gets sharper than it usually is. At 0 it is exactly the recording.
//  1) balance  - a gentle, capped nudge of the whole track towards a warm, clear backing-guitar balance (too boomy -> less low end, too dark -> a little more clarity)
//  2) ringing  - narrow dips on tones that keep ringing out of their surroundings
//  3) sharp    - moments that are brighter than this track usually is (pick bursts, squeaks) are held back for a moment
//  4) touch    - only the first milliseconds of a hard attack are softened
//  5) glue     - slow, gentle levelling of the loudest notes, so the guitar sits behind the mix
//  6) round    - a little even/odd saturation of the lows and mids, set by the track's own level
#include "Fourier.h"

namespace gz
{
class Warmth2
{
public:
    static constexpr int nb = 8;
    float target[nb] = { -36.0f, -7.0f, -2.0f, -11.0f, -12.5f, -20.5f, -29.0f, -37.0f };
    float maxUp[nb] = { 0.0f, 0.0f, 2.0f, 2.0f, 2.0f, 2.0f, 1.5f, 1.0f };                   // never adds boom, adds only a little clarity   // octave bands 63..8k Hz, dB of the whole (set from a recording you like)
    float lastBroad[nb] {}, sharpNow = 0.0f, glueNow = 0.0f, pluckNow = 0.0f;
    float use[6] = { 1, 1, 1, 1, 1, 1 };
    float pluck = 0.0f;                  // 0..1.5: softens plucks that jump out (the first ~30 ms), independent of the warmth amount. No swells: only the start is lowered.   // balance, ringing, sharp, touch, glue, round (for testing)

    void prepare (float sampleRate)
    {
        sr = sampleRate; S = sr < 70000.0f ? 1 : (sr < 140000.0f ? 2 : 4); N = 2048 * S; B = N / 2 + 1; H = N / 4;
        stft.prepare (N, H, false);
        for (auto* v : { &lt, &ltd, &lts, &cum, &gain, &sharp, &lf }) v->assign ((size_t) B + 1, 0.0f);
        for (int k = 0; k < B; ++k) lf[(size_t) k] = std::log2 (std::max (10.0f, (float) k * sr / (float) N));
        la = (int) (sr * 0.002f); for (int c = 0; c < 2; ++c) { look[c].prepare (la + 8); lp1[c].setLP (3000.0f, sr); lp2[c].setLP (3000.0f, sr); dlp1[c].setLP (3000.0f, sr); dlp2[c].setLP (3000.0f, sr); spl[c].setLP (1200.0f, sr); dc[c].prepare (sr); }
        detH.highPass (100.0f, 0.7f, sr); fa = onePoleCoef (0.0005f, sr); fr = onePoleCoef (0.015f, sr); sa = onePoleCoef (0.09f, sr); sr2 = onePoleCoef (0.2f, sr); ga = onePoleCoef (0.0012f, sr); gr = onePoleCoef (0.04f, sr);
        pfa = onePoleCoef (0.0007f, sr); pfr = onePoleCoef (0.012f, sr); lfr = onePoleCoef (0.03f, sr); lsa = onePoleCoef (0.09f, sr); ler = onePoleCoef (0.07f, sr); for (int c = 0; c < 2; ++c) { plS1[c].setLP (450.0f, sr); plS2[c].setLP (450.0f, sr); } plD1.setLP (450.0f, sr); plD2.setLP (450.0f, sr); psa = onePoleCoef (0.04f, sr); psr = onePoleCoef (0.25f, sr); pea = onePoleCoef (0.0006f, sr); per = onePoleCoef (0.05f, sr); ca = onePoleCoef (0.008f, sr); cr = onePoleCoef (0.25f, sr); rmsC = onePoleCoef (0.005f, sr); slowC = onePoleCoef (3.0f, sr);
        clear();
    }
    void clear()
    {
        stft.clear(); std::fill (lt.begin(), lt.end(), 0.0f); std::fill (gain.begin(), gain.end(), 0.0f); std::fill (sharp.begin(), sharp.end(), 0.0f); frames = 0; ltLevel = -100.0f;
        for (int c = 0; c < 2; ++c) { look[c].clear(); lp1[c].reset(); lp2[c].reset(); dlp1[c].reset(); dlp2[c].reset(); spl[c].reset(); dc[c].reset(); } detH.reset();
        w = 0; pf = ps = pe = lf_ = ls = le = 0.0f; plD1.reset(); plD2.reset(); for (int c = 0; c < 2; ++c) { plS1[c].reset(); plS2[c].reset(); } fast = slow = 0.0f; tg = 1.0f; rms = 0.0f; env = 0.0f; gl = 1.0f; slowLev = 1.0e-4f; inL = outL = 1.0e-8f; make = 1.0f;
    }
    int latency() const { return N + la; }

    // live: no look-ahead and no spectral part (sharp moments, ringing), so no delay at all
    void process (float* L, float* R, int n, float amount, bool live = false)
    {
        amt = clampf (amount, 0.0f, 1.7f);
        for (int i = 0; i < n; ++i) { inL += slowC * (0.5f * (L[i] * L[i] + R[i] * R[i]) - inL); }
        if (! live) stft.process (L, R, n, [this] (Cf* a) { frame (a); });
        for (int i = 0; i < n; ++i)
        {
            float x[2] = { L[i], R[i] }, h = 0.0f;
            for (int c = 0; c < 2; ++c) { const float lo = lp2[c].lp (lp1[c].lp (x[c])); h = std::max (h, std::abs (x[c] - lo)); look[c].write (w, x[c]); }
            // TOUCH: the first moment of a hard attack, measured against the guitar's own recent highs
            fast += (h > fast ? fa : fr) * (h - fast); slow += (h > slow ? sa : sr2) * (h - slow);
            const float over = 20.0f * std::log10 ((fast + 1.0e-7f) / (slow + 1.0e-6f)) - 6.0f, t = over > 0.0f ? dbToGain (-std::min (6.0f, over * 0.6f) * amt * use[3]) : 1.0f; tg += (t < tg ? ga : gr) * (t - tg);
            float y[2]; for (int c = 0; c < 2; ++c) { const float d = live ? x[c] : look[c].at (w - la), l2 = dlp2[c].lp (dlp1[c].lp (d)); y[c] = l2 + (d - l2) * tg; }
            ++w;
            // PLUCK: hears the pluck coming (the look-ahead) and lowers just its start, then lets go within ~50 ms
            { const float k = clampf (pluck, 0.0f, 1.5f), m0 = 0.5f * (x[0] + x[1]), ml = plD2.lp (plD1.lp (m0)), q = m0 * m0, ql = ml * ml;
              pf += (q > pf ? pfa : pfr) * (q - pf); ps += (q > ps ? psa : psr) * (q - ps); lf_ += (ql > lf_ ? pfa : lfr) * (ql - lf_); ls += (ql > ls ? lsa : psr) * (ql - ls);
              auto amountFor = [k] (float f, float s, float thr, float ratio, float most) { const float j = 10.0f * std::log10 ((f + 1.0e-12f) / (s + 1.0e-12f)) - thr; return j > 0.0f && k > 0.0f ? std::min (most * k, j * ratio * k) : 0.0f; };
              const float wAll = amountFor (pf, ps, 4.0f, 0.7f, 8.0f), wLow = amountFor (lf_, ls, 2.0f, 1.3f, 12.0f);
              pe += (wAll > pe ? pea : per) * (wAll - pe); le += (wLow > le ? pea : ler) * (wLow - le); if (pe < 1.0e-5f && wAll <= 0.0f) pe = 0.0f; if (le < 1.0e-5f && wLow <= 0.0f) le = 0.0f;
              if (pe > 0.0f || le > 0.0f) { const float ga_ = dbToGain (-pe), gl_ = dbToGain (-le); for (int c = 0; c < 2; ++c) { const float lo = plS2[c].lp (plS1[c].lp (y[c])); y[c] = (lo * gl_ + (y[c] - lo)) * ga_; } }
              else for (int c = 0; c < 2; ++c) plS2[c].lp (plS1[c].lp (y[c]));
              pluckNow = std::max (pe, le); }
            // GLUE: only notes clearly louder than this guitar usually plays are levelled, gently
            const float m = detH.process (0.5f * (y[0] + y[1])); rms += rmsC * (m * m - rms); slowLev += slowC * (rms - slowLev);
            const float over2 = 10.0f * std::log10 ((rms + 1.0e-12f) / (slowLev + 1.0e-12f)) - 3.0f, want = over2 > 0.0f ? std::min (5.0f, over2 * 0.5f) * amt * use[4] : 0.0f; env += (want > env ? ca : cr) * (want - env); gl = dbToGain (-env); glueNow = env;
            // ROUND: soft saturation of lows and mids, driven by the track's own level so quiet and loud recordings get the same amount
            const float drive = std::min (2000.0f, 0.22f / std::sqrt (slowLev + 1.0e-9f)), mix = std::min (1.0f, 0.55f * amt) * use[5];
            for (int c = 0; c < 2; ++c)
            {
                float z = y[c] * gl; const float l2 = spl[c].lp (z);
                const float b = 0.12f, tb = 0.119427f, v = (std::tanh (l2 * drive + b) - tb) / drive / (1.0f - tb * tb);
                y[c] = z + dc[c].process (mix * (v - l2));          // only the added warmth goes through the DC filter, so 0 stays untouched
            }
            outL += slowC * (0.5f * (y[0] * y[0] + y[1] * y[1]) - outL);
            make += 0.0001f * (clampf (std::sqrt ((inL + 1.0e-12f) / (outL + 1.0e-12f)), 0.5f, 2.0f) - make);    // same loudness as it came in
            const float mk = 1.0f + (make - 1.0f) * std::min (1.0f, amt * 4.0f); L[i] = y[0] * mk; R[i] = y[1] * mk;
        }
    }

private:
    float ltTot0() const { float s = 0.0f; for (int k = 0; k < B; ++k) s += lt[(size_t) k]; return s; }
    void frame (Cf* a)
    {
        const float hz = sr / (float) N; float tot = 0.0f;
        for (int k = 0; k < B; ++k) { const float p = 0.5f * (std::norm (a[k]) + std::norm (a[(N - k) & (N - 1)])); cum[(size_t) k] = p; tot += p; }
        const float fl = 10.0f * std::log10 (tot + 1.0e-20f);
        // what this track usually sounds like (loud moments only)
        if (fl > ltLevel - 12.0f || frames < 4)
        {
            ++frames; const float c = std::max ((float) H / (sr * 6.0f), 1.0f / (float) frames);
            for (int k = 0; k < B; ++k) lt[(size_t) k] += c * (cum[(size_t) k] - lt[(size_t) k]);
            float s = 0.0f; for (int k = 0; k < B; ++k) s += lt[(size_t) k]; ltLevel = 10.0f * std::log10 (s + 1.0e-20f);
        }
        if (frames < 8 || ltTot0() < 1.0e-14f) return;      // nothing heard yet (silence)
        float ltTot = 0.0f; for (int k = 0; k < B; ++k) { ltd[(size_t) k] = 10.0f * std::log10 (lt[(size_t) k] + 1.0e-20f); ltTot += lt[(size_t) k]; }
        // 1) balance, octave bands of the long-term sound against the target
        float bandDb[nb], corr[nb], centre[nb], wsum = 0.0f, mean = 0.0f;
        for (int b = 0; b < nb; ++b) { centre[b] = 62.5f * std::exp2 ((float) b); float s = 0.0f; for (int k = (int) (centre[b] * 0.7071f / hz); k < std::min (B, (int) (centre[b] * 1.4142f / hz) + 1); ++k) s += lt[(size_t) k]; bandDb[b] = 10.0f * std::log10 (s / (ltTot + 1.0e-20f) + 1.0e-12f); corr[b] = clampf (0.5f * (target[b] - bandDb[b]), -4.0f, maxUp[b]); const float wt = std::pow (10.0f, target[b] * 0.1f); wsum += wt; mean += wt * corr[b]; }
        mean /= wsum; for (int b = 0; b < nb; ++b) lastBroad[b] = corr[b] - mean;
        // 2) ringing: smooth the long-term spectrum over half an octave and find what sticks out
        float run = 0.0f; std::vector<float>& cs = lts; cs[0] = 0.0f; for (int k = 0; k < B; ++k) { run += ltd[(size_t) k]; cs[(size_t) k + 1] = run; }
        // 3) sharp moments: the shape of this frame against the usual shape, from 1.2 kHz up
        const float shapeNow = fl, shapeLt = ltLevel; float sh = 0.0f;
        for (int k = 1; k < B; ++k)
        {
            const float f = (float) k * hz, x = lf[(size_t) k];
            float broad; { const float bpos = x - std::log2 (62.5f); const int i = (int) clampf (std::floor (bpos), 0.0f, (float) nb - 2.0f); const float u = clampf (bpos - (float) i, 0.0f, 1.0f); broad = lastBroad[i] + u * (lastBroad[i + 1] - lastBroad[i]); }
            float ring = 0.0f; if (f > 900.0f && f < 9000.0f) { const int a0 = std::max (1, (int) ((float) k * 0.84f)), a1 = std::min (B - 1, (int) ((float) k * 1.19f)); const float around = (cs[(size_t) a1 + 1] - cs[(size_t) a0]) / (float) (a1 - a0 + 1); ring = -std::min (3.0f, 0.3f * std::max (0.0f, ltd[(size_t) k] - around - 9.0f)); }
            float spike = 0.0f; if (f > 1200.0f) { const float cur = 10.0f * std::log10 (cum[(size_t) k] + 1.0e-20f) - shapeNow, usual = ltd[(size_t) k] - shapeLt; spike = std::max (0.0f, cur - usual - 6.0f); }
            sharp[(size_t) k] = std::max (spike, sharp[(size_t) k] * 0.72f);
            gain[(size_t) k] = (broad * use[0] + ring * use[1] - std::min (6.0f, 0.5f * sharp[(size_t) k]) * use[2]) * amt;
            if (f > 1500.0f && f < 8000.0f) sh += std::min (8.0f, 0.6f * sharp[(size_t) k]);
        }
        sharpNow = sh / (float) std::max (1, (int) (6500.0f / hz));
        // smooth across neighbours and apply
        for (int k = 1; k < B; ++k)
        {
            const float g = 0.25f * gain[(size_t) std::max (1, k - 1)] + 0.5f * gain[(size_t) k] + 0.25f * gain[(size_t) std::min (B - 1, k + 1)], m = dbToGain (g);
            a[k] *= m; if (k < N / 2) a[N - k] *= m;
        }
    }

    float sr = 48000.0f, amt = 1.0f; int S = 1, N = 2048, B = 1025, H = 512, la = 96, frames = 0; float ltLevel = -100.0f;
    Stft stft; std::vector<float> lt, ltd, lts, cum, gain, sharp, lf;
    History look[2]; OnePole lp1[2], lp2[2], dlp1[2], dlp2[2], spl[2]; DcBlock dc[2]; Biquad detH;
    OnePole plS1[2], plS2[2], plD1, plD2; float lf_ = 0, ls = 0, le = 0, lfr = 0, lsa = 0, ler = 0; int64_t w = 0; float pf = 0, ps = 0, pe = 0, pfa = 0, pfr = 0, psa = 0, psr = 0, pea = 0, per = 0; float fast = 0, slow = 0, tg = 1, fa = 0, fr = 0, sa = 0, sr2 = 0, ga = 0, gr = 0, ca = 0, cr = 0, rmsC = 0, slowC = 0, rms = 0, env = 0, gl = 1, slowLev = 1e-4f, inL = 1e-8f, outL = 1e-8f, make = 1;
};
} // namespace gz
