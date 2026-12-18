#pragma once
// The whole plugin without its window. Order: auto EQ -> squeak -> warmth -> guitar body -> tune -> width -> 12-string -> effect -> room, ducking, output.
#include "Warm.h"
#include "Warmth2.h"
#include "AutoEq.h"
#include "Effects.h"
#include "Room.h"

namespace gz
{
struct Params                                        // every knob 0..100
{
    float warmth = 60, smooth = 50, touch = 50, pluck = 40, squeak = 0, glue = 50, round = 50, air = 0, eqAmount = 100;
    float tune = 100, makeRoom = 0, distance = 0, width = 50, output = 50;
    int guitarBody = 0;                              // as recorded, small parlour, big dreadnought, soft nylon
    int twelve = 0;                                  // off, pick, strum
    float twAmount = 55, sparkle = 40, detune = 0, loose = 25, sense = 50, speed = 60, bass = 45, twAttack = 45, twRelease = 50, twGate = 40; int sparkleKind = 0;   // 0 bright, 1 natural (rougher, the highest overtones fade first)
    int fx = 0; float fxAmount = 50; float k[fxCount][4] = { { 50, 50, 50, 50 }, { 50, 50, 50, 50 }, { 38, 45, 50, 50 }, { 40, 60, 50, 50 }, { 45, 55, 35, 50 }, { 40, 40, 65, 50 }, { 55, 40, 50, 50 }, { 35, 20, 30, 50 } };
    bool compare = false, bypass = false;
    bool live = false;                               // for playing through it: no look-ahead, so almost no delay
};

class Engine
{
public:
    Warm warm; Listener ear; Warmth2 soft; int strumCount = 0;   // for the tests

    // the EQ the analyzer suggested (or you moved). Changes glide, so moving a point never clicks.
    void setEq (const EqBand* b) { for (int i = 0; i < AutoEq::maxBands; ++i) eqT[i] = b[i]; }

    void prepare (float sampleRate, int maxBlock)
    {
        sr = sampleRate; S = sr < 70000.0f ? 1 : (sr < 140000.0f ? 2 : 4); lat = 10240 * S; extra = (int) (sr * 2.2f);
        warm.prepare (sr); warm.prepareLoudness(); ear.prepare (sr); fx.prepare (sr, lat); bank.prepare (sr); room.prepare (sr, chunk + 8);
        soft.prepare (sr); pre = lat - warm.latencyA() - warm.latencyTune() - soft.latency();
        for (int c = 0; c < 2; ++c)
        {
            dry[c].prepare (lat + 64); slack[c].prepare (pre + 64); late[c].prepare (extra + lat + (int) sr); dryLate[c].prepare (extra + 64); breath[c].prepare (extra + (int) sr);
            anH[c].reset(); tw[c].prepare ((int) (sr * 0.05f)); twH[c].highPass (240.0f, 0.7f, sr);
        }
        anH[0].highPass (75, 0.7f, sr); anH[1].highShelf (2800, -3, sr); anB[0].peak (760, 0.75f, 5.5f, sr); anB[1].peak (430, 0.9f, 1.5f, sr);
        for (int k = 0; k < 3; ++k) { static const int d[3] = { 331, 557, 887 }; apz[k].assign ((size_t) (d[k] * S), 0.0f); }
        wdH.highPass (260, 0.7f, sr); wdL.lowPass (4500, 0.7f, sr); sideLate.prepare (lat + 64); scH.highPass (200, 0.7f, sr); scL.lowPass (4000, 0.7f, sr); for (int c = 0; c < 2; ++c) { duckB[c].bandPass (900, 0.6f, sr); brH[c].highPass (150, 0.7f, sr); brL[c].lowPass (3500, 0.7f, sr); }
        for (Smooth* s : { &gStr, &gTwin, &gFx, &gDry, &gWide, &gOut, &gMake, &gCmp, &gByp, &gMode, &gRoom, &gBreath, &gMatch }) s->setTime (0.03f, sr);
        gFx.setTime (0.012f, sr); gMode.setTime (0.008f, sr); gMatch.setTime (0.5f, sr); lastBody = -1; lastAir = lastSpark = lastStrK = -999.0f; (void) maxBlock; restart();
    }

    // everything starts from silence (playback start). What was learned about the guitar stays.
    void restart()
    {
        warm.clear(); soft.clear(); snapEq(); ear.clear(); if (warm.profile.learned) ear.remember (warm.profile.cents); wasLearned = warm.profile.learned;
        for (Smooth* s : { &gStr, &gTwin, &gFx, &gDry, &gWide, &gMake, &gCmp, &gMode, &gRoom, &gBreath }) s->reset (0.0f); gMatch.reset (1.0f); gDry.reset (1.0f); gMake.reset (1.0f); fx.clear(); bank.clear(); room.restart(); rng = Rng (4711u);
        for (int c = 0; c < 2; ++c) { dry[c].clear(); slack[c].clear(); late[c].clear(); dryLate[c].clear(); breath[c].clear(); tw[c].clear(); twH[c].reset(); duckB[c].reset(); brH[c].reset(); brL[c].reset(); anH[c].reset(); anB[c].reset(); airF[c].reset(); farF[c].reset(); for (auto& b : gb[c]) b.reset(); for (auto& b : se[c]) b.reset(); }
        for (auto& z : apz) std::fill (z.begin(), z.end(), 0.0f); for (int& q : apw) q = 0; resetMatch(); sideLate.clear(); wdH.reset(); wdL.reset(); scH.reset(); scL.reset(); env = 0.0f;
        now = tp = 0; twP[0] = twP[1] = 0.0; twS[0] = 0.006f; twS[1] = 0.008f; sc = want = 0.0f; fxNow = -1; modeNow = 0; nRef = 0; strMax = 0.0f; lvMax = 0.0f; lvAt = 0; brN = 0; brSeen = 0; brLast = -1000000; brSide = 0; mIn = mOut = 1.0e-9f; first = true; pulse = 0.0f;
    }

    int latency (bool backwards, bool live = false) const { return live ? 0 : lat + (backwards ? extra : 0); }
    float pluckPulse() const { return pulse; }
    float duckAmount() const { return env; }
    Profile& profile() { return warm.profile; }
    Profile snapshot() const { Profile q = warm.profile; if (! q.learned) for (int k = 0; k < Listener::nn; ++k) q.cents[k] = ear.offTune (k); return q; }
    void setProfile (const Profile& q) { warm.profile = q; wasLearned = q.learned; ear.remember (q.cents); }

    void process (const float* inL, const float* inR, const float* scInL, const float* scInR, float* outL, float* outR, int n, const Params& p0)
    {
        // switching Live: fade out, start again from silence, fade in
        fadeDown = p0.live != liveNow; if (fadeDown && jump <= 0.0f) { liveNow = p0.live; restart(); jump = 0.0f; fadeDown = false; }
        Params p = p0; if (liveNow) { if (p.fx == fxBackwards || p.fx == fxMusicBox) p.fx = fxOff; p.tune = 0.0f; }
        int at = 0; while (at < n) { const int m = std::min (chunk, n - at); part (inL + at, inR + at, scInL ? scInL + at : nullptr, scInR ? scInR + at : nullptr, outL + at, outR + at, m, p); at += m; }
    }

private:
    static constexpr int chunk = 32;

    static float amountGain (float v, float centre) { return v <= 0.01f ? 0.0f : dbToGain ((v - centre) * 0.28f) * std::min (1.0f, v / 12.0f); }

    void part (const float* inL, const float* inR, const float* scL_, const float* scR_, float* outL, float* outR, int n, const Params& p)
    {
        float L[chunk], R[chunk], a[chunk]; const bool back = p.fx == fxBackwards;
        for (int i = 0; i < n; ++i) { L[i] = sanitize (inL[i]); R[i] = sanitize (inR[i]); dry[0].write (now + i, L[i]); dry[1].write (now + i, R[i]); }
        warm.measure (L, R, n); if (warm.profile.learned && ! wasLearned) for (int k = 0; k < Listener::nn; ++k) warm.profile.cents[k] = ear.offTune (k); wasLearned = warm.profile.learned; const float g = dbToGain (warm.profile.gainDb), gl = g * 0.794f;
        // 1) the listener hears the raw guitar, independent of every knob
        for (int i = 0; i < n; ++i) a[i] = anH[1].process (anB[1].process (anB[0].process (anH[0].process (0.5f * (L[i] + R[i]) * gl))));
        ear.strumming = p.twelve == 2; ear.gate = clampf (p.twGate, 0.0f, 100.0f) * 0.01f; ear.sensitivity = p.twelve == 1 ? around50 (p.sense, 1.0f) : 1.0f; ear.boxSensitivity = around50 (p.k[fxMusicBox][0], 1.2f); ear.push (a, n);
        // 2) auto EQ, squeak, then warmth (sharp moments, attacks, glue, roundness)
        applyEq (L, R, n, clampf (p.eqAmount, 0.0f, 150.0f) * 0.01f);
        dlNow = liveNow ? 0 : lat; WarmParams wp; wp.smooth = wp.touch = wp.body = wp.boom = wp.round = 0.0f; wp.squeak = p.squeak / 50.0f; if (! liveNow) warm.process (L, R, n, wp);
        const float w = clampf (p.warmth, 0.0f, 100.0f) / 60.0f; soft.use[0] = 0.0f; soft.use[1] = soft.use[2] = p.smooth / 50.0f; soft.use[3] = p.touch / 50.0f; soft.use[4] = p.glue / 50.0f; soft.use[5] = p.round / 50.0f; soft.pluck = p.pluck * 0.01f;
        soft.process (L, R, n, w, liveNow); guitarBody (L, R, n, p.guitarBody);
        if (! liveNow)
        {
            for (int i = 0; i < n; ++i) { slack[0].write (now + i, L[i]); slack[1].write (now + i, R[i]); L[i] = slack[0].at (now + i - pre); R[i] = slack[1].at (now + i - pre); }
            warm.tune (L, R, n, ear, warm.latencyA() + pre, p.tune * 0.01f);
        }
        now += n; const int64_t o = now - n - lat; const float off = ear.offAll() * (1.0f - p.tune * 0.01f), ig = 1.0f / std::max (1.0e-4f, gl);
        // 3) switch effect or mode softly
        if (fxNow < 0) { fxNow = p.fx; modeNow = p.twelve; } const bool fxSwap = fxNow != p.fx, modeSwap = modeNow != p.twelve;
        if (fxSwap && gFx.v < 0.002f) { fxNow = p.fx; fx.typeChanged(); } if (modeSwap && gMode.v < 0.01f) { modeNow = p.twelve; bank.clear(); }
        // 4) plucks
        inGain = ig; Pluck e; while (ear.nextPluck (e)) { const int wait = (int) std::max<int64_t> (0, e.at - o); pulse = std::max (pulse, 0.6f); fx.pluck (e, wait, fxNow, p.k[clampi (fxNow)], off); if (liveNow) continue; if (modeNow == 1 && e.count) pick (e, wait, p, off); else if (modeNow == 2 && e.strings) strum (e, wait, p, off); }
        pulse *= 1.0f - 0.0006f * (float) n; if (modeNow == 1 && o / ear.hop() != (o - n) / ear.hop()) letGo (o);
        // 5) the guitar itself, its twin and the extra strings
        float gm[chunk], sl[chunk], srr[chunk], tl[chunk], tr[chunk], fl[chunk], fr[chunk]; for (int i = 0; i < n; ++i) { sl[i] = srr[i] = 0.0f; gm[i] = 0.5f * (L[i] + R[i]); tl[i] = L[i] * gl; tr[i] = R[i] * gl; }
        fx.process (fxNow, p.k[clampi (fxNow)], tl, tr, fl, fr, n, o, ear, off); if (modeNow) { bank.render (sl, srr, n, modeNow == 2 ? 0.05f : 0.10f, rng); stringTone (sl, srr, n, p, gm); }
        static const float dryDb[fxCount] = { 0, -3, -1, -2, -2, -2, -2, -10 }, wetDb[fxCount] = { 0, -4, -5, -3, -2, -4, -1, 0 };
        const int f = clampi (fxNow); const float amt = f == fxOff ? 0.0f : amountGain (p.fxAmount, 50.0f), wet = amt * dbToGain (wetDb[f]), dg = dbToGain (dryDb[f] * (f == fxTape ? std::min (1.0f, p.fxAmount / 50.0f) * (p.fxAmount > 50.0f ? p.fxAmount / 40.0f : 1.0f) : std::min (1.0f, p.fxAmount / 50.0f))), norm = 1.0f / std::sqrt (dg * dg + std::min (wet * wet, 4.0f));
        const float fxT = fxSwap ? 0.0f : wet * norm * fxLevel[f] * ig, dryT = f == fxOff || fxSwap ? 1.0f : dg * norm, tw12 = modeNow && ! modeSwap ? amountGain (p.twAmount, 55.0f) : 0.0f, make = 1.0f, wide = 0.32f * p.width / 50.0f;
        const float detWide = 1.0f + p.detune * 0.03f, airDb = p.air * 0.08f, dist = p.distance * 0.01f;
        if (std::abs (airDb - lastAir) > 0.02f) { lastAir = airDb; Biquad b; b.highShelf (7000, airDb, sr); for (auto& q : airF) q.copyCoefs (b); } if (std::abs (dist - lastFar) > 0.004f) { lastFar = dist; Biquad b; b.highShelf (4500, -5.0f * dist, sr); for (auto& q : farF) q.copyCoefs (b); }
        for (int i = 0; i < n; ++i)
        {
            const float s = wdL.process (wdH.process (diffuse (gm[i]))) * gWide.next (wide), m12 = gMode.next (modeSwap ? 0.0f : 1.0f);
            const float h = twH[0].process (gm[i]); tw[0].write (tp, h); const float gt = gTwin.next (tw12 > 0.0f ? (modeNow == 2 ? 0.45f : 0.40f) * std::min (1.8f, tw12) : 0.0f) * m12; const float t1 = twin (0, modeNow == 2 ? 2.5f : 2.0f, 4, 9, 0.3f, detWide), t2 = twin (1, modeNow == 2 ? 2.0f : 1.6f, 6, modeNow == 2 ? 12.0f : 11.0f, 0.8f, detWide); ++tp;
            const float gs = gStr.next (tw12 * (modeNow == 2 ? strumLevel : pickLevel) * ig) * m12, d = gDry.next (dryT), x = gFx.next (fxT), mk = gMake.next (make);
            L[i] = ((L[i] + s + gt * t2) * d * mk + gs * sl[i] * d + x * fl[i]); R[i] = ((R[i] - s + gt * t1) * d * mk + gs * srr[i] * d + x * fr[i]);
        }
        // 6) air, distance, make room
        for (int i = 0; i < n; ++i) { L[i] = farF[0].process (airF[0].process (L[i])); R[i] = farF[1].process (airF[1].process (R[i])); }
        if (dist > 0.001f || gRoom.v > 0.001f) { Reverb::Params rp; rp.mix = gRoom.next (0.62f * dist); rp.size = 0.30f + 0.15f * dist; rp.damp = 0.80f; rp.decay = 0.8f; rp.predelayMs = 9.0f; room.process (L, R, n, rp); const float c = 1.0f - 0.25f * dist; for (int i = 0; i < n; ++i) { L[i] *= c; R[i] *= c; } }
        makeRoom (L, R, scL_, scR_, n, p.makeRoom * 0.01f);
        // 7) backwards breath needs to know the future, so everything else waits for it
        for (int i = 0; i < n; ++i) { const int64_t t = now - n + i; late[0].write (t, L[i]); late[1].write (t, R[i]); dryLate[0].write (t, dry[0].at (t - dlNow)); dryLate[1].write (t, dry[1].at (t - dlNow)); if (back || brN) { const float m = 0.5f * (L[i] + R[i]); breath[0].write (t, brL[0].process (brH[0].process (m))); } else breath[0].write (t, 0.0f); }
        const int hold = back ? extra : 0; if (hold != lastHold) { if (! first) jump = 0.0f; lastHold = hold; } first = false;
        if (back) findPhrases (p); else { brN = 0; brSeen = ear.energyFrames(); }
        for (int i = 0; i < n; ++i)
        {
            const int64_t t = now - n + i - hold; float l = late[0].at (t), r = late[1].at (t); const float dl = dryLate[0].at (t), dr = dryLate[1].at (t);
            if (back) { float bl = 0.0f, br = 0.0f; reversed (t - lat, p, bl, br); const float gB = gBreath.next (fxNow == fxBackwards ? wet * norm * breathLevel : 0.0f); l += bl * gB; r += br * gB; } else gBreath.reset (0.0f);
            // compare: before and after at the same loudness
            mIn += loudC * (0.5f * (dl * dl + dr * dr) - mIn); mOut += loudC * (0.5f * (l * l + r * r) - mOut); const float match = clampf (std::sqrt ((mOut + 1.0e-10f) / (mIn + 1.0e-10f)), 0.25f, 4.0f), mt = gMatch.next (match), c = gCmp.next (p.compare ? 1.0f : 0.0f), go = gOut.next (dbToGain ((p.output - 50.0f) * 0.36f));
            l = (l * (1.0f - c) + dl * mt * c) * go; r = (r * (1.0f - c) + dr * mt * c) * go; const float b = gByp.next (p.bypass ? 1.0f : 0.0f); jump = fadeDown ? std::max (0.0f, jump - 1.0f / (0.01f * sr)) : std::min (1.0f, jump + 1.0f / (0.03f * sr));
            outL[i] = sanitize ((safe (l) * (1.0f - b) + dl * b) * jump); outR[i] = sanitize ((safe (r) * (1.0f - b) + dr * b) * jump);
        }
    }

    static int clampi (int f) { return f < 0 || f >= fxCount ? 0 : f; }
    static float safe (float x) { const float a = std::abs (x); if (a <= 0.85f) return x; const float y = 0.85f + 0.14f * std::tanh ((a - 0.85f) / 0.14f); return x < 0.0f ? -y : y; }
    float diffuse (float s) { for (int k = 0; k < 3; ++k) { float& z = apz[k][(size_t) apw[k]]; const float d = z, u = s + 0.6f * d; z = u; s = d - 0.6f * u; if (++apw[k] >= (int) apz[k].size()) apw[k] = 0; } return s; }
    float twin (int c, float cents, float lo, float hi, float phase, float wide) { const float sp = cents * wide / 1731.0f, T = (hi - lo) * 0.001f / sp; twP[c] += 1.0 / (sr * 2.0 * T); if (twP[c] >= 1.0) twP[c] -= 1.0; float q = (float) twP[c] + phase; q -= std::floor (q); const float tri = q < 0.5f ? 2.0f * q : 2.0f - 2.0f * q, d = (lo + (hi - lo) * tri) * 0.001f; twS[c] += 0.0002f * (d - twS[c]); return tw[0].read ((double) tp - 3.0 - sr * (double) twS[c]); }

    void pick (const Pluck& e, int wait, const Params& p, float off)
    {
        refs[nRef++ % 48] = e.amp[0]; if (nRef > 100000) nRef = 48 + nRef % 48; float v[48]; const int m = std::min (nRef, 48); std::copy (refs, refs + m, v); std::nth_element (v, v + m * 8 / 10, v + m); const float ref = m > 5 ? v[m * 8 / 10] : std::max (0.10f, v[m * 8 / 10]);
        const float lz = p.loose / 25.0f, cents = p.detune * 0.12f, bright = (p.sparkle - 40.0f) * 0.01f, at = attackSec (p); relNow = releaseCoef (p);
        for (int i = 0; i < e.count; ++i)
        {
            const int note = e.note[i]; const bool low = note < 65; const float a = std::pow (clampf (e.amp[i] / ref, 0.08f, 1.5f), 0.65f), nt = (float) note + (low ? 12.0f : 0.0f);
            const int w1 = wait + (int) (sr * (0.004f + 0.005f * lz * rng.uni())); bank.quiet (nt, w1, 2.5f, false, 0);
            bank.pluck (hzOf (nt + 0.02f + (off + cents) / 100.0f), a, nt, w1, spot (nt), bright, at, 2.5f, p.sparkleKind ? 1.0f : 0.0f).heard = note - Listener::lo;
            if (low && note > 52) { const int w2 = wait + (int) (sr * (0.007f + 0.005f * lz * rng.uni())); bank.quiet ((float) note, w2, 2.5f, false, 0); bank.pluck (hzOf ((float) note - 0.02f + (off - cents) / 100.0f), 0.3f * a, (float) note, w2, spot ((float) note), bright, at, 2.5f, p.sparkleKind ? 1.0f : 0.0f).heard = note - Listener::lo; }
        }
    }
    static float attackSec (const Params& p) { return 0.0005f * std::exp2 (clampf (p.twAttack, 0.0f, 100.0f) * 0.07f); }          // 0.5 .. 64 ms
    float releaseCoef (const Params& p) const { return std::exp (-1.0f / (0.08f * std::exp2 (clampf (p.twRelease, 0.0f, 100.0f) * 0.05f) * sr)); }   // 0.08 .. 2.6 s
    static float spot (float note) { return 0.35f + 0.3f * (float) ((int) std::lround (note) % 5) / 4.0f; }
    // an extra string stops when your own note stops
    void letGo (int64_t o)
    {
        const int64_t t = o / ear.hop(); for (auto& v : bank.voice) if (v.on && v.wait <= 0 && v.heard >= 0 && v.stopIn == 0) { const float q = std::max (ear.ring (v.heard, t), std::max (ear.ring (v.heard, t + 1), ear.ring (v.heard, t + 2))); if (v.age < 12 * ear.hop()) v.peak = std::max (v.peak, q); else if (v.age > 28 * ear.hop() && q < 0.03f * v.peak) { v.stopIn = 1; v.relC = relNow; } }
    }
    void strum (const Pluck& e, int wait, const Params& p, float off)
    {
        // too quiet against how hard you have been strumming lately: a knock or a brushed string, not a strum. The chord rings on.
        { const float t = (float) (e.at - lvAt) / sr; const float lv = e.strumLevel * inGain; lvMax = std::max (lv, lvMax * std::pow (0.5f, std::max (0.0f, t) / 6.0f)); lvAt = e.at; DBGSTRUM ("  strum level %.4f, recent %.4f\n", lv, lvMax); if (lv < 0.2f * lvMax) return; }      // too weak to be a real strum: let the chord ring on
        ++strumCount; strMax = std::max (e.strumAmp, strMax * 0.985f); const float a = std::pow (e.strumAmp / std::max (1.0e-5f, strMax), 0.4f), step = 0.005f * std::exp2 ((60.0f - p.speed) / 25.0f), cents = p.detune * 0.12f, bright = (p.sparkle - 40.0f) * 0.01f;
        for (auto& v : bank.voice) if (v.on) { v.stopIn = wait + (int) (sr * 0.012f) + 1; v.relC = std::exp (-1.0f / (0.07f * sr)); }
        for (int q = 0; q < e.strings; ++q)
        {
            const bool oct = q < e.strings - 2 || e.strings < 3; const float am = a * (oct ? 1.0f : 0.8f) * (q < 2 ? std::min (1.4f, clampf (e.bass / 0.4f, 0.15f, 1.0f) * (p.bass / 45.0f)) : 1.0f) * (0.85f + 0.3f * rng.uni()), nt = (float) e.string[q] + (oct ? 12.0f : 0.0f);
            bank.pluck (hzOf (nt + 0.03f + (off + cents * (q & 1 ? 1.0f : 0.6f)) / 100.0f), am, nt, wait + (int) (sr * (0.002f + (float) q * step + 0.002f * rng.uni())), 0.3f + 0.4f * (float) ((int) nt % 5) / 4.0f, bright, attackSec (p), 2.0f, p.sparkleKind ? 1.0f : 0.0f).heard = -1;
        }
    }
    void stringTone (float* L, float* R, int n, const Params& p, const float* guitar)
    {
        const float key = p.sparkle + 1000.0f * (float) modeNow; if (std::abs (key - lastSpark) > 0.2f) { lastSpark = key; Biquad a, b, c, d; a.highPass (modeNow == 2 ? 180.0f : 130.0f, 0.7f, sr); b.peak (420, 1, modeNow == 2 ? 0.0f : 2.0f, sr); c.peak (1500, 0.8f, -3, sr); d.highShelf (7000.0f - 25.0f * std::max (0.0f, p.sparkle - 40.0f), -5.0f + (p.sparkle - 40.0f) * 0.2f, sr); for (auto& q : se) { q[0].copyCoefs (a); q[1].copyCoefs (b); q[2].copyCoefs (c); q[3].copyCoefs (d); } }
        for (int i = 0; i < n; ++i) { for (auto& b : se[0]) L[i] = b.process (L[i]); for (auto& b : se[1]) R[i] = b.process (R[i]); }
        // the extra strings take on the tone of your own guitar and room: compare both in six bands and slowly match the shape
        const float k = 1.0f - std::exp (-(float) n / (1.5f * sr));
        for (int b = 0; b < mb; ++b) { float sg = 0.0f, ss = 0.0f; for (int i = 0; i < n; ++i) { const float g = mG[b].process (guitar[i]), s = mS[b].process (0.5f * (L[i] + R[i])); sg += g * g; ss += s * s; } eG[b] += k * (sg / (float) n - eG[b]); eS[b] += k * (ss / (float) n - eS[b]); }
        float tg = 0.0f, ts = 0.0f; for (int b = 0; b < mb; ++b) { tg += eG[b]; ts += eS[b]; }
        if (tg > 1.0e-12f && ts > 1.0e-12f)
        {
            static const float brighter[mb] = { 0, 0, 0, 0.5f, 1.0f, 1.0f };   // octave strings may sparkle a tiny bit more
            float d[mb], mean = 0.0f; for (int b = 0; b < mb; ++b) { d[b] = 10.0f * std::log10 ((eG[std::max (0, b - 1)] / tg + 1.0e-9f) / (eS[b] / ts + 1.0e-9f)) + brighter[b]; /* most extra strings are an octave above yours */ mean += d[b] / mb; }
            for (int b = 0; b < mb; ++b) { const float want = clampf (0.8f * (d[b] - mean), -12.0f, 6.0f); mDb[b] += 0.03f * (want - mDb[b]); if (std::abs (mDb[b] - setDb[b]) > 0.25f) { setDb[b] = mDb[b]; Biquad q; q.peak (matchHz[b], 0.9f, setDb[b], sr); mEq[0][b].copyCoefs (q); mEq[1][b].copyCoefs (q); } }
        }
        for (int i = 0; i < n; ++i) for (int b = 0; b < mb; ++b) { L[i] = mEq[0][b].process (L[i]); R[i] = mEq[1][b].process (R[i]); }
    }
    static constexpr int mb = 6; static constexpr float matchHz[mb] = { 200, 400, 800, 1600, 3200, 6400 };
    // ---- auto EQ
    EqBand eqT[AutoEq::maxBands], eqC[AutoEq::maxBands]; Biquad eqF[2][AutoEq::maxBands]; float eqAmt = 1.0f;
    static bool neutral (const EqBand& c) { return c.type == 0 ? c.hz <= 10.5f : std::abs (c.db) < 0.02f; }
    static EqBand aim (const EqBand& t, float amt) { EqBand a = t; if (t.type == 0) a.hz = std::exp (std::log (10.0f) + std::min (1.0f, amt) * (std::log (std::max (10.0f, t.hz)) - std::log (10.0f))); else a.db = t.db * amt; return a; }
    void coefs (int i) { const EqBand& c = eqC[i]; Biquad q; if (c.type == 0) q.highPass (c.hz, c.q, sr); else if (c.type == 1) q.lowShelf (c.hz, c.db, sr); else if (c.type == 3) q.highShelf (c.hz, c.db, sr); else q.peak (c.hz, c.q, c.db, sr); eqF[0][i].copyCoefs (q); eqF[1][i].copyCoefs (q); }
    void snapEq() { for (int i = 0; i < AutoEq::maxBands; ++i) { eqC[i] = eqT[i].on ? aim (eqT[i], eqAmt) : EqBand(); eqF[0][i].reset(); eqF[1][i].reset(); if (eqC[i].on) coefs (i); } }
    void applyEq (float* L, float* R, int n, float amt)
    {
        eqAmt = amt; const float k = 1.0f - std::exp (-(float) n / (0.07f * sr));
        for (int i = 0; i < AutoEq::maxBands; ++i)
        {
            EqBand& c = eqC[i]; const EqBand& t = eqT[i]; EqBand goalNow;
            if (t.on != c.on || (t.on && t.type != c.type))
            {
                if (! c.on || neutral (c)) { c = t; if (t.type == 0) c.hz = 10.0f; else c.db = 0.0f; eqF[0][i].reset(); eqF[1][i].reset(); if (! c.on) continue; }
                goalNow = c; if (c.type == 0) goalNow.hz = 10.0f; else goalNow.db = 0.0f;     // first fade the old band out
                if (t.on != c.on || t.type != c.type) { if (neutral (c)) { c.on = false; continue; } }
            }
            else { if (! c.on) continue; goalNow = aim (t, amt); }
            const float h0 = c.hz, d0 = c.db, q0 = c.q;
            c.db += k * (goalNow.db - c.db); c.hz = std::exp (std::log (c.hz) + k * (std::log (goalNow.hz) - std::log (c.hz))); c.q += k * (goalNow.q - c.q);
            if (std::abs (c.db - goalNow.db) < 0.005f) c.db = goalNow.db; if (std::abs (c.hz / goalNow.hz - 1.0f) < 0.0005f) c.hz = goalNow.hz;
            if (c.db != d0 || c.hz != h0 || c.q != q0) coefs (i);
            if (c.type != 0 && std::abs (c.db) < 0.01f) continue;
            for (int j = 0; j < n; ++j) { L[j] = eqF[0][i].process (L[j]); R[j] = eqF[1][i].process (R[j]); }
        }
    }
    Biquad mG[mb], mS[mb], mEq[2][mb]; float eG[mb] {}, eS[mb] {}, mDb[mb] {}, setDb[mb] {};
    void resetMatch() { for (int b = 0; b < mb; ++b) { mG[b].bandPass (matchHz[b], 1.4f, sr); mS[b].bandPass (matchHz[b], 1.4f, sr); eG[b] = eS[b] = mDb[b] = setDb[b] = 0.0f; Biquad q; q.peak (matchHz[b], 0.9f, 0.0f, sr); mEq[0][b] = q; mEq[1][b] = q; } }

    // other kinds of guitar: the resonances of their wood
    void guitarBody (float* L, float* R, int n, int type)
    {
        if (type != lastBody)
        {
            struct Q { float f, q, db; }; static const Q t[4][6] = { { { 100, 1, 0 }, { 200, 1, 0 }, { 400, 1, 0 }, { 800, 1, 0 }, { 1600, 1, 0 }, { 5000, 0, 0 } }, { { 95, 0.8f, -6 }, { 215, 1.6f, -2 }, { 330, 1.3f, 2.5f }, { 620, 1.1f, 3 }, { 1250, 1.2f, 1.5f }, { 5000, 0, -2 } }, { { 102, 1.6f, 5 }, { 205, 1.5f, 2 }, { 400, 0.9f, -3 }, { 760, 0.9f, -1.5f }, { 1800, 0.8f, 1 }, { 5000, 0, 1.5f } }, { { 98, 1.2f, 2 }, { 190, 1.0f, 2 }, { 420, 0.9f, 2.5f }, { 1100, 0.9f, -1.5f }, { 2300, 0.7f, -5 }, { 4200, 0, -9 } } };
            lastBody = type; for (int j = 0; j < 6; ++j) { Biquad b; const Q& q = t[type & 3][j]; if (j == 5) b.highShelf (q.f, q.db, sr); else b.peak (q.f, q.q, q.db, sr); goal[j] = b; } if (first) for (auto& c : gb) for (int j = 0; j < 6; ++j) c[j].copyCoefs (goal[j]); glide = first ? 0 : (int) (sr * 0.1f);
        }
        if (glide > 0) { glide -= n; for (auto& c : gb) for (int j = 0; j < 6; ++j) { Biquad& b = c[j]; const Biquad& q = goal[j]; const float u = glide <= 0 ? 1.0f : 0.02f; b.b0 += u * (q.b0 - b.b0); b.b1 += u * (q.b1 - b.b1); b.b2 += u * (q.b2 - b.b2); b.a1 += u * (q.a1 - b.a1); b.a2 += u * (q.a2 - b.a2); } }
        for (int i = 0; i < n; ++i) { for (auto& b : gb[0]) L[i] = b.process (L[i]); for (auto& b : gb[1]) R[i] = b.process (R[i]); }
    }

    // the guitar steps back a little while the side input plays
    void makeRoom (float* L, float* R, const float* a, const float* b, int n, float amount)
    {
        const float at = onePoleCoef (0.03f, sr), rl = onePoleCoef (0.35f, sr); const int d = std::max (0, dlNow - (int) (sr * 0.03f));
        for (int i = 0; i < n; ++i)
        {
            const int64_t t = now - n + i; const float s = a ? scL.process (scH.process (0.5f * (a[i] + (b ? b[i] : a[i])))) : 0.0f; sideLate.write (t, s); const float h = std::abs (sideLate.at (t - d)); sc += (h > sc ? 0.05f : 0.0005f) * (h - sc);
            if ((t & 15) == 0) want = clampf ((gainToDb (sc + 1.0e-7f) + 48.0f) / 24.0f, 0.0f, 1.0f) * amount; env += (want > env ? at : rl) * (want - env);
            if (env > 1.0e-5f) { const float g = 1.0f - 0.35f * env, m = 0.62f * env; L[i] = (L[i] - m * duckB[0].process (L[i])) * g; R[i] = (R[i] - m * duckB[1].process (R[i])) * g; } else { duckB[0].process (L[i]); duckB[1].process (R[i]); }
        }
    }

    void findPhrases (const Params& p)
    {
        const int64_t have = ear.energyFrames(); const float gap = 1.5f / around50 (p.k[fxBackwards][1] + 10.0f, 1.6f); if (brSeen < have - 200) brSeen = have - 200;
        while (brSeen < have - 2) { const int64_t at = brSeen * ear.energyHop(); if (ear.rises (brSeen, 6.0f) && (float) (at - brLast) > gap * sr) { brLast = at; brAt[brN & 15] = at; ++brN; if (brN > 100000) brN = 16 + (brN & 15); } ++brSeen; }
    }
    void reversed (int64_t o, const Params& p, float& l, float& r)
    {
        const float D = sr * 1.08f * clampf (0.25f + p.k[fxBackwards][0] * 0.0136f, 0.25f, 1.0f), fo = 0.02f * sr, wide = p.k[fxBackwards][3] / 50.0f;
        if (std::abs (p.k[fxBackwards][2] - lastStrK) > 0.2f) { lastStrK = p.k[fxBackwards][2]; Biquad b; b.lowPass (3500.0f * around50 (lastStrK, 1.2f), 0.7f, sr); for (auto& q : brL) q.copyCoefs (b); }
        for (int j = std::max (0, brN - 8); j < brN; ++j) { const int64_t k = brAt[j & 15] - o; if (k < 1 || (float) k >= D) continue; const float w = std::pow (1.0f - (float) k / D, 1.1f) * std::min (1.0f, (float) k / fo), s = breath[0].at (brAt[j & 15] + k + lat) * w, q = (j & 1 ? 0.175f : -0.175f) * wide; l += s * (0.625f + q); r += s * (0.625f - q); }
    }

    // measured once, so that the middle of every Amount knob is the level that was approved
    static constexpr float pickLevel = 0.05f, strumLevel = 0.034f, breathLevel = 6.6f;
    static constexpr float fxLevel[fxCount] = { 0, 0.776f, 0.513f, 0.556f, 2.11f, 26.9f, 0, 1.10f };

    bool liveNow = false, fadeDown = false; int dlNow = 10240;
    float sr = 48000.0f; int S = 1, lat = 10240, extra = 105600, pre = 0; int64_t now = 0, tp = 0;
    Effects fx; StringBank bank; Reverb room; Rng rng { 4711u };
    History dry[2], slack[2], late[2], dryLate[2], breath[2], tw[2], sideLate;
    Biquad anH[2], anB[2], twH[2], wdH, wdL, scH, scL, duckB[2], brH[2], brL[2], airF[2], farF[2], gb[2][6], goal[6], se[2][4];
    std::vector<float> apz[3]; int apw[3] {};
    Smooth gStr, gTwin, gFx, gDry, gWide, gOut, gMake, gCmp, gByp, gMode, gRoom, gBreath, gMatch;
    int fxNow = -1, modeNow = 0, lastBody = -1, glide = 0, lastHold = 0; float lastAir = -999, lastFar = -999, lastSpark = -999, lastStrK = -999, env = 0, want = 0, sc = 0, jump = 1.0f, pulse = 0; bool first = true, wasLearned = false;
    double twP[2] {}; float twS[2] { 0.006f, 0.008f };
    float lvMax = 0.0f, inGain = 1.0f; int64_t lvAt = 0; float refs[48] {}, strMax = 0, relNow = 0.0f; int nRef = 0;
    int64_t brAt[16] {}, brLast = 0, brSeen = 0; int brN = 0, brSide = 0; float mIn = 0, mOut = 0; static constexpr float loudC = 0.00001f;
};
} // namespace gz
