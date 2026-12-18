#pragma once
// AUTO EQ: listens to the track while it plays, compares its tone with a goal sound and suggests a few EQ bands
// (a low cut against rumble, shelves and bells), like an engineer would set them. After that the EQ stays put.
#include "Fourier.h"
#include <array>
#include <atomic>

namespace gz
{
struct EqBand { int type = 0; float hz = 1000.0f, db = 0.0f, q = 0.7f; bool on = false; };   // type 0 low cut, 1 low shelf, 2 bell, 3 high shelf

class AutoEq
{
public:
    static constexpr int nb = 60, maxBands = 7;      // tone measured in sixth-octaves from 20 Hz
    static float bandHz (int i) { return 20.0f * std::exp2 ((float) i / 6.0f); }
    // built-in goal: a warm, clear backing guitar (measured from a fingerpicked recording the plugin was made with)
    static const float* builtInGoal()
    {
        static const float g[nb] = { -62.5f, -63.4f, -63.8f, -62.9f, -63.2f, -64.5f, -60.9f, -60.1f, -58.4f, -56.8f, -55.8f, -51.9f, -47.7f, -40.0f, -21.8f, -11.8f, -32.8f, -31.1f, -22.5f, -8.2f, -7.4f, -6.8f, -8.9f, -15.4f, -12.4f, -19.2f, -20.6f, -19.1f, -13.9f, -23.3f,
                                     -19.3f, -21.8f, -20.3f, -23.4f, -16.6f, -20.0f, -21.1f, -30.4f, -26.3f, -30.0f, -26.2f, -27.8f, -32.2f, -33.6f, -35.8f, -37.3f, -33.7f, -40.5f, -42.1f, -43.6f, -43.2f, -45.6f, -42.9f, -45.7f, -47.5f, -48.9f, -52.0f, -56.0f, -53.3f, -61.9f };
        // a little more presence and air than the recording it was measured from: from 1.5 kHz up to +3 dB at 10 kHz
        static float b[nb]; static bool done = false; if (! done) { for (int i = 0; i < nb; ++i) { const float f = bandHz (i); b[i] = g[i] + (f <= 1500.0f ? 0.0f : std::min (3.0f, 3.0f * std::log2 (f / 1500.0f) / std::log2 (10000.0f / 1500.0f))); } done = true; }
        return b;
    }

    // the goal: tone of a guitar you like, in dB per sixth-octave (set from a recording, see shapeOf)
    float goal[nb] {}; bool hasGoal = false;
    EqBand band[maxBands];
    float shape[nb] {}, diff[nb] {}, curveDb[nb] {};

    void prepare (float sampleRate)
    {
        frames.reserve (4000);   // the audio thread never has to make room
        sr = sampleRate; N = sr < 70000.0f ? 16384 : 32768; fft.prepare (N); buf.assign ((size_t) N, 0.0f); work.resize ((size_t) N); win.resize ((size_t) N);
        for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (kTwoPi * (float) i / (float) N);
        binBand.assign ((size_t) N / 2, -1); for (int k = 1; k < N / 2; ++k) { const float f = (float) k * sr / (float) N; const int b = (int) std::floor (6.0f * std::log2 (f / 20.0f) + 0.5f); binBand[(size_t) k] = b >= 0 && b < nb ? b : -1; }
        reset();
    }
    void reset() { frames.clear(); fill = 0; for (auto& b : band) b = EqBand(); listening = false; heard = 0.0f; }
    float wantSeconds = 30.0f;                       // listening stops by itself after this much playing (silence does not count)

    // ---- listening (audio thread). Cheap: one transform every N/2 samples.
    void start() { frames.clear(); fill = 0; heard = 0.0f; listening = true; }
    bool isListening() const { return listening; }
    void cancel() { listening = false; }
    float progress() const { return std::min (1.0f, heard.load() / wantSeconds); }
    void push (const float* L, const float* R, int n)
    {
        if (! listening) return;
        for (int i = 0; i < n; ++i)
        {
            buf[(size_t) fill++] = 0.5f * (L[i] + R[i]);
            if (fill == N) { if (frame()) heard = heard.load() + 0.5f * (float) N / sr; std::copy (buf.begin() + N / 2, buf.end(), buf.begin()); fill = N / 2; if (heard.load() >= wantSeconds) { listening = false; return; } }
        }
    }
    // ---- when enough was heard: measure and suggest (message thread)
    bool finish() { listening = false; float m[nb]; if (! measure (m)) return false; return suggestFrom (m); }
    // a new suggestion for a tone measured earlier (when you choose another goal)
    bool suggestFrom (const float* measured)
    {
        std::copy (measured, measured + nb, shape); for (int i = 0; i < nb; ++i) diff[i] = 0.0f; if (! hasGoal) return false;
        // only the broad tone counts (about an octave wide), never the notes a particular song happens to use
        float g[nb], s[nb]; broad (goal, g); broad (shape, s); for (int i = 0; i < nb; ++i) diff[i] = clampf (g[i] - s[i], -15.0f, 8.0f);
        suggest(); return true;
    }
    // the tone of a whole recording, for the goal
    bool shapeOf (const float* L, const float* R, size_t n, float* out) { wantSeconds = 1.0e9f; start(); for (size_t i = 0; i < n; i += 4096) push (L + i, R + i, (int) std::min<size_t> (4096, n - i)); return measureNow (out); }
    bool measureNow (float* out) { listening = false; return measure (out); }

    // response of the suggested EQ, at 'amount' (1 = as suggested)
    float responseDb (float hz, float amount) const { float s = 0.0f; for (auto& b : band) if (b.on) s += bandDb (b, hz, amount); return s; }
    Biquad makeFilter (const EqBand& b, float amount) const
    {
        Biquad q; const float g = b.db * amount;
        if (b.type == 0) q.highPass (std::exp (std::log (10.0f) + std::min (1.0f, amount) * (std::log (std::max (10.0f, b.hz)) - std::log (10.0f))), b.q, sr); /* same as the sound engine */ else if (b.type == 1) q.lowShelf (b.hz, g, sr); else if (b.type == 3) q.highShelf (b.hz, g, sr); else q.peak (b.hz, b.q, g, sr);
        return q;
    }

private:
    bool frame()
    {
        double e = 0.0; for (int i = 0; i < N; ++i) e += (double) buf[(size_t) i] * buf[(size_t) i]; if (e / N < 1.0e-9) return false;   // quieter than -90 dB: silence
        for (int i = 0; i < N; ++i) work[(size_t) i] = Cf (buf[(size_t) i] * win[(size_t) i], 0.0f);
        fft.run (work.data(), false); std::array<float, nb + 1> p {}; float tot = 0.0f;
        for (int k = 1; k < N / 2; ++k) { const float q = std::norm (work[(size_t) k]); tot += q; const int b = binBand[(size_t) k]; if (b >= 0) p[(size_t) b] += q; }
        p[nb] = tot; if (tot > 1.0e-12f && frames.size() < 4000) frames.push_back (p); return true;
    }
    bool measure (float* out) const
    {
        if (frames.size() < 8) return false;
        std::vector<float> lv; for (auto& f : frames) lv.push_back (10.0f * std::log10 (f[nb])); std::vector<float> s = lv; std::sort (s.begin(), s.end()); const float gate = s[s.size() / 2] - 10.0f;
        double acc[nb] = {}; for (size_t j = 0; j < frames.size(); ++j) if (lv[j] >= gate) for (int b = 0; b < nb; ++b) acc[b] += frames[j][(size_t) b];
        // bands without a bin of their own (the deepest ones) take their neighbour's value
        for (int b = 0; b < nb; ++b) if (acc[b] <= 0.0) { int u = b; while (u < nb - 1 && acc[u] <= 0.0) ++u; acc[b] = acc[u] * 0.5; }
        double ref = 0.0; for (int b = 0; b < nb; ++b) if (bandHz (b) >= 100.0f && bandHz (b) <= 5000.0f) ref += acc[b];
        for (int b = 0; b < nb; ++b) out[b] = (float) (10.0 * std::log10 (acc[b] / ref + 1.0e-14));
        return true;
    }
    float bandDb (const EqBand& b, float hz, float amount) const
    {
        const Biquad q = makeFilter (b, amount); const float w = kTwoPi * hz / sr; const Cf z = std::polar (1.0f, -w), z2 = z * z;
        return 10.0f * std::log10 (std::norm (q.b0 + q.b1 * z + q.b2 * z2) / std::norm (1.0f + q.a1 * z + q.a2 * z2) + 1.0e-12f);
    }
    static void broad (const float* in, float* out)
    {
        for (int i = 0; i < nb; ++i) { double s = 0.0, w = 0.0; for (int j = -4; j <= 4; ++j) { const int k = i + j; if (k < 0 || k >= nb) continue; const double q = 5 - std::abs (j); s += q * std::pow (10.0, in[k] * 0.1); w += q; } out[i] = (float) (10.0 * std::log10 (s / w + 1.0e-14)); }
    }
    float weight (int i) const { const float f = bandHz (i); return f < 30.0f ? 0.3f : f < 50.0f ? 0.6f : f > 12000.0f ? 0.3f : f > 8000.0f ? 0.6f : 1.0f; }
    float error (const float* c) const { float e = 0.0f; for (int i = 0; i < nb; ++i) { const float r = diff[i] - c[i]; e += weight (i) * r * r * (r > 0.0f && c[i] < 0.0f ? 1.5f : 1.0f); } return e; }   // cutting too much is worse than too little
    void curveOf (float* c) const { for (int i = 0; i < nb; ++i) c[i] = responseDb (bandHz (i), 1.0f); }

    // greedy, like an engineer: first the rumble, then the biggest problem, then the next one...
    void suggest()
    {
        for (auto& b : band) b = EqBand(); float c[nb];
        // 1) low cut, only if there is clearly too much deep low end
        float low = 0.0f; int nl = 0; for (int i = 0; i < nb; ++i) if (bandHz (i) >= 30.0f && bandHz (i) <= 90.0f) { low -= diff[i]; ++nl; }
        if (low / (float) std::max (1, nl) > 3.0f)
        {
            float best = 1.0e30f, bestHz = 0.0f; for (float hz = 30.0f; hz <= 130.0f; hz *= 1.12f) { band[0] = { 0, hz, 0.0f, 0.71f, true }; curveOf (c); const float e = error (c); if (e < best) { best = e; bestHz = hz; } }
            band[0] = { 0, bestHz, 0.0f, 0.71f, true }; curveOf (c); band[0].on = error (c) < [&] { EqBand keep = band[0]; band[0].on = false; float z[nb]; curveOf (z); const float e = error (z); band[0] = keep; return e; }();
        }
        // 2) up to six shelves and bells on what is left
        bool done[nb] = {}; int tries = 0;
        for (int n = 1; n < maxBands && ++tries < 30; ++n)
        {
            curveOf (c); int at = -1; float big = 1.0f;
            for (int i = 0; i < nb; ++i) { const float f = bandHz (i); if (f < 50.0f || f > 14000.0f || done[i]) continue; const float r = (diff[i] - c[i]) * weight (i); if (std::abs (r) > big) { big = std::abs (r); at = i; } }
            big = 1.0f;
            if (at < 0) break;
            if (std::abs (diff[at] - c[at]) < 1.5f) break;
            const float r = diff[at] - c[at]; int a = at, z = at; while (a > 0 && (diff[a - 1] - c[a - 1]) * r > 0.0f && std::abs (diff[a - 1] - c[a - 1]) > 0.5f * std::abs (r)) --a; while (z < nb - 1 && (diff[z + 1] - c[z + 1]) * r > 0.0f && std::abs (diff[z + 1] - c[z + 1]) > 0.5f * std::abs (r)) ++z;
            const float bw = std::max (1.0f, (float) (z - a + 1)) / 6.0f; float q = clampf (1.0f / (2.0f * std::sinh (0.3466f * bw)), 0.5f, 1.4f);
            EqBand t; t.on = true; t.type = 2; t.hz = bandHz (at); t.q = q;
            if (bandHz (a) <= 60.0f && bandHz (at) < 200.0f) { t.type = 1; t.hz = bandHz (std::min (nb - 1, z)); }
            else if (bandHz (z) >= 9000.0f && bandHz (at) > 3500.0f) { t.type = 3; t.hz = bandHz (a); }
            const float up = 4.0f, down = t.hz > 2500.0f ? -3.5f : t.hz > 1200.0f ? -5.0f : (t.hz < 160.0f ? -9.0f : -8.0f);   // highs are only ever cut a little: they carry the detail
            // a band close to one already there makes that one stronger instead of stacking a second
            int same = -1; for (int j = 1; j < n; ++j) if (band[j].on && band[j].type == t.type && std::abs (std::log2 (band[j].hz / t.hz)) < (t.type == 2 ? 0.5f : 1.2f)) same = j;
            const int slot = same > 0 ? same : n; const EqBand old = band[slot]; float bestE = 1.0e30f, bestG = 0.0f;
            for (float m = 0.3f; m <= 1.3f; m += 0.1f) { EqBand u = same > 0 ? old : t; u.db = clampf ((same > 0 ? old.db : 0.0f) + r * m, down, up); band[slot] = u; curveOf (c); const float e = error (c); if (e < bestE) { bestE = e; bestG = u.db; } }
            band[slot] = same > 0 ? old : t; band[slot].db = bestG;
            if (same > 0) { if (std::abs (bestG - old.db) < 0.3f) for (int j = std::max (0, at - 4); j <= std::min (nb - 1, at + 4); ++j) done[j] = true; --n; continue; }
            if (std::abs (bestG) < 1.0f) { band[n].on = false; for (int j = std::max (0, at - 4); j <= std::min (nb - 1, at + 4); ++j) done[j] = true; --n; continue; }
        }
        // tidy: drop bands that hardly do anything, low cut first, then from low to high
        std::vector<EqBand> keep; for (int i = 0; i < maxBands; ++i) if (band[i].on && (band[i].type == 0 || std::abs (band[i].db) >= 1.0f)) keep.push_back (band[i]);
        std::sort (keep.begin(), keep.end(), [] (const EqBand& a, const EqBand& b) { return a.type == 0 ? b.type != 0 : (b.type == 0 ? false : a.hz < b.hz); });
        for (int i = 0; i < maxBands; ++i) band[i] = i < (int) keep.size() ? keep[(size_t) i] : EqBand();
        curveOf (curveDb);
    }

    float sr = 48000.0f; int N = 16384, fill = 0; Fft fft; std::vector<float> buf, win; std::vector<Cf> work; std::vector<int> binBand;
    std::vector<std::array<float, nb + 1>> frames; std::atomic<bool> listening { false }; std::atomic<float> heard { 0.0f };
};
} // namespace gz
