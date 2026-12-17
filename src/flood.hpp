#pragma once
#include "basin.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

#ifndef BASIN_FLOOD_NEON
#if defined(__aarch64__) || defined(_M_ARM64)
#define BASIN_FLOOD_NEON 1
#else
#define BASIN_FLOOD_NEON 0
#endif
#endif
#if BASIN_FLOOD_NEON
#include <arm_neon.h>
#endif

#ifndef BASIN_FLOOD_GCD
#if defined(__APPLE__)
#define BASIN_FLOOD_GCD 1
#else
#define BASIN_FLOOD_GCD 0
#endif
#endif
#if BASIN_FLOOD_GCD
#include <dispatch/dispatch.h>
#else
#include <thread>
#endif

namespace basin {
struct Water {
  double h = 0, mx = 0, mz = 0;
};
struct EventBalance {
  double seconds = 0, rain = 0, inflow = 0, ocean = 0, residual = 0;
};
class Flood {
  static constexpr double gravity = 9.81;
  static constexpr double dryEps = 1.e-7;
  int nx, nz, shore, inletStart, inletCells;
  double dx, rainRate, flow, manning, initialVolume;
  double maxSpeed = 0;
  Climate climate;
  std::vector<Sample> surface;
  std::vector<Water> state;
  std::vector<float> elev;
  std::vector<double> hCur, mxCur, mzCur;
  std::vector<double> hNxt, mxNxt, mzNxt;
  std::vector<int> wetMinCur, wetMaxCur, wetMinNxt, wetMaxNxt;
  std::vector<int> actMin, actMax;
  EventBalance budget;

  struct Flux {
    double mass, mx, mz, p;
  };

  struct RowScratch {
    std::vector<double> uCur, vCur, cCur;
    std::vector<double> uBot, vBot, cBot;
    std::vector<double> zMass, zMx, zMz, zP;
    void ensure(int n) {
      size_t need = size_t(n) + 4;
      if (uCur.size() < need) {
        uCur.assign(need, 0.);
        vCur.assign(need, 0.);
        cCur.assign(need, 0.);
        uBot.assign(need, 0.);
        vBot.assign(need, 0.);
        cBot.assign(need, 0.);
        zMass.assign(need, 0.);
        zMx.assign(need, 0.);
        zMz.assign(need, 0.);
        zP.assign(need, 0.);
      }
    }
  };

  static RowScratch &scratch() {
    thread_local RowScratch buf;
    return buf;
  }

  static inline double inverse(double depth) {
    return depth > dryEps ? 1. / depth : 0.;
  }

  static inline double invCbrtScalar(double x) {
    uint64_t ix = std::bit_cast<uint64_t>(x);
    uint32_t hi = uint32_t(ix >> 32);
    uint32_t q = uint32_t((uint64_t(hi) * 0x55555556ULL) >> 32);
    double r = std::bit_cast<double>(uint64_t(0x553ec000u - q) << 32);
    constexpr double c1 = 1. / 3., c2 = 2. / 9., c3 = 14. / 81.;
    for (int it = 0; it < 2; it++) {
      double e = 1. - x * (r * r) * r;
      r += r * e * (c1 + e * (c2 + e * c3));
    }
    return r;
  }

#if BASIN_FLOOD_NEON
  static inline float64x2_t invCbrtVec(float64x2_t x) {
    uint32x4_t bits = vreinterpretq_u32_f64(x);
    uint32x2_t hi = vuzp2_u32(vget_low_u32(bits), vget_high_u32(bits));
    uint64x2_t prod = vmull_u32(hi, vdup_n_u32(0x55555556u));
    uint32x2_t q = vshrn_n_u64(prod, 32);
    uint32x2_t rhi = vsub_u32(vdup_n_u32(0x553ec000u), q);
    float64x2_t r = vreinterpretq_f64_u64(vshll_n_u32(rhi, 32));
    const float64x2_t one = vdupq_n_f64(1.);
    const float64x2_t c1 = vdupq_n_f64(1. / 3.);
    const float64x2_t c2 = vdupq_n_f64(2. / 9.);
    const float64x2_t c3 = vdupq_n_f64(14. / 81.);
    float64x2_t r2 = vmulq_f64(r, r);
    float64x2_t e = vfmsq_f64(one, vmulq_f64(x, r2), r);
    float64x2_t p = vfmaq_f64(c1, e, vfmaq_f64(c2, e, c3));
    r = vfmaq_f64(r, vmulq_f64(r, e), p);
    r2 = vmulq_f64(r, r);
    e = vfmsq_f64(one, vmulq_f64(x, r2), r);
    p = vfmaq_f64(c1, e, vfmaq_f64(c2, e, c3));
    r = vfmaq_f64(r, vmulq_f64(r, e), p);
    return r;
  }

  static inline void faceVec(float64x2_t hlIn, float64x2_t hrIn, float64x2_t a,
                             float64x2_t b, float64x2_t ul, float64x2_t vl,
                             float64x2_t clIn, float64x2_t ur, float64x2_t vr,
                             float64x2_t crIn, bool alongZ,
                             float64x2_t halfRatio, float64x2_t qtrGRatio,
                             float64x2_t &mass, float64x2_t &fmx,
                             float64x2_t &fmz, float64x2_t &press) {
    const float64x2_t zero = vdupq_n_f64(0.);
    const float64x2_t g = vdupq_n_f64(gravity);
    uint64x2_t aGeB = vcgeq_f64(a, b);
    float64x2_t diff = vabdq_f64(a, b);
    float64x2_t hLow = vbslq_f64(aGeB, hrIn, hlIn);
    float64x2_t hOther = vmaxq_f64(zero, vsubq_f64(hLow, diff));
    float64x2_t cOther = vsqrtq_f64(vmulq_f64(g, hOther));
    float64x2_t hl = vbslq_f64(aGeB, hlIn, hOther);
    float64x2_t hr = vbslq_f64(aGeB, hOther, hrIn);
    float64x2_t cl = vbslq_f64(aGeB, clIn, cOther);
    float64x2_t cr = vbslq_f64(aGeB, cOther, crIn);
    float64x2_t un = alongZ ? vl : ul;
    float64x2_t vn = alongZ ? vr : ur;
    float64x2_t wave = vmaxq_f64(vaddq_f64(vabsq_f64(un), cl),
                                 vaddq_f64(vabsq_f64(vn), cr));
    float64x2_t outgoing =
        vmulq_f64(vmulq_f64(halfRatio, hl), vaddq_f64(un, wave));
    float64x2_t incoming =
        vmulq_f64(vmulq_f64(halfRatio, hr), vsubq_f64(vn, wave));
    mass = vaddq_f64(outgoing, incoming);
    fmx = vfmaq_f64(vmulq_f64(outgoing, ul), incoming, ur);
    fmz = vfmaq_f64(vmulq_f64(outgoing, vl), incoming, vr);
    press =
        vmulq_f64(qtrGRatio, vsubq_f64(vmulq_f64(hl, hl), vmulq_f64(hr, hr)));
  }
#endif

  static inline Flux interiorFaceScalar(double lh, double rh, double a,
                                        double b, double ul, double vl,
                                        double clIn, double ur, double vr,
                                        double crIn, bool alongZ,
                                        double halfRatio, double qtrGRatio) {
    if (lh == 0. && rh == 0.)
      return {0., 0., 0., 0.};
    double crest = std::max(a, b);
    double hl = std::max(0., lh + (a - crest));
    double hr = std::max(0., rh + (b - crest));
    double cl = a >= b ? clIn : std::sqrt(gravity * hl);
    double cr = a >= b ? std::sqrt(gravity * hr) : crIn;
    double un = alongZ ? vl : ul, vn = alongZ ? vr : ur;
    double wave = std::max(std::abs(un) + cl, std::abs(vn) + cr);
    double outgoing = halfRatio * hl * (un + wave);
    double incoming = halfRatio * hr * (vn - wave);
    return {outgoing + incoming, outgoing * ul + incoming * ur,
            outgoing * vl + incoming * vr, qtrGRatio * (hl * hl - hr * hr)};
  }

  inline Flux exteriorFace(bool leftExt, bool open, bool alongZ, double a,
                           double ih, double imx, double imz, double halfRatio,
                           double qtrGRatio, double sea) const {
    double lh = ih, lmx = imx, lmz = imz;
    double rh = ih, rmx = imx, rmz = imz;
    auto setGhost = [&](double &gh, double &gmx, double &gmz) {
      if (open) {
        gh = std::max(0., sea - a);
        gmx = gh * climate.currentMS;
        gmz = 0.;
      } else if (alongZ) {
        gmz = -gmz;
      } else {
        gmx = -gmx;
      }
    };
    if (leftExt)
      setGhost(lh, lmx, lmz);
    else
      setGhost(rh, rmx, rmz);
    if (lh == 0. && rh == 0.)
      return {0., 0., 0., 0.};
    double invL = inverse(lh), invR = inverse(rh);
    double ul = lmx * invL, vl = lmz * invL;
    double ur = rmx * invR, vr = rmz * invR;
    double un = alongZ ? vl : ul, vn = alongZ ? vr : ur;
    double wave = std::max(std::abs(un) + std::sqrt(gravity * lh),
                           std::abs(vn) + std::sqrt(gravity * rh));
    double outgoing = halfRatio * lh * (un + wave);
    double incoming = halfRatio * rh * (vn - wave);
    return {outgoing + incoming, outgoing * ul + incoming * ur,
            outgoing * vl + incoming * vr, qtrGRatio * (lh * lh - rh * rh)};
  }

  inline void fillRowUVC(int z, int x0, int x1, double *__restrict u,
                         double *__restrict v, double *__restrict c) const {
    const size_t row = size_t(z) * nx;
    const double *__restrict hp = hCur.data() + row;
    const double *__restrict mxp = mxCur.data() + row;
    const double *__restrict mzp = mzCur.data() + row;
    int x = x0;
#if BASIN_FLOOD_NEON
    const float64x2_t zero = vdupq_n_f64(0.);
    const float64x2_t one = vdupq_n_f64(1.);
    const float64x2_t eps = vdupq_n_f64(dryEps);
    const float64x2_t g = vdupq_n_f64(gravity);
    for (; x + 3 <= x1; x += 4) {
      float64x2_t hv0 = vld1q_f64(hp + x);
      float64x2_t hv1 = vld1q_f64(hp + x + 2);
      uint64x2_t wet0 = vcgtq_f64(hv0, eps);
      uint64x2_t wet1 = vcgtq_f64(hv1, eps);
      float64x2_t inv0 =
          vbslq_f64(wet0, vdivq_f64(one, vbslq_f64(wet0, hv0, one)), zero);
      float64x2_t inv1 =
          vbslq_f64(wet1, vdivq_f64(one, vbslq_f64(wet1, hv1, one)), zero);
      vst1q_f64(u + x, vmulq_f64(vld1q_f64(mxp + x), inv0));
      vst1q_f64(u + x + 2, vmulq_f64(vld1q_f64(mxp + x + 2), inv1));
      vst1q_f64(v + x, vmulq_f64(vld1q_f64(mzp + x), inv0));
      vst1q_f64(v + x + 2, vmulq_f64(vld1q_f64(mzp + x + 2), inv1));
      vst1q_f64(c + x, vsqrtq_f64(vmulq_f64(g, hv0)));
      vst1q_f64(c + x + 2, vsqrtq_f64(vmulq_f64(g, hv1)));
    }
    for (; x + 1 <= x1; x += 2) {
      float64x2_t hv0 = vld1q_f64(hp + x);
      uint64x2_t wet0 = vcgtq_f64(hv0, eps);
      float64x2_t inv0 =
          vbslq_f64(wet0, vdivq_f64(one, vbslq_f64(wet0, hv0, one)), zero);
      vst1q_f64(u + x, vmulq_f64(vld1q_f64(mxp + x), inv0));
      vst1q_f64(v + x, vmulq_f64(vld1q_f64(mzp + x), inv0));
      vst1q_f64(c + x, vsqrtq_f64(vmulq_f64(g, hv0)));
    }
#endif
    for (; x <= x1; x++) {
      double h = hp[x];
      if (h == 0.) {
        u[x] = 0.;
        v[x] = 0.;
        c[x] = 0.;
      } else {
        double invH = inverse(h);
        u[x] = mxp[x] * invH;
        v[x] = mzp[x] * invH;
        c[x] = std::sqrt(gravity * h);
      }
    }
  }

  template <typename Fn> static void parallelFor(int count, Fn &&fn) {
    if (count <= 1) {
      if (count == 1)
        fn(0);
      return;
    }
#if BASIN_FLOOD_GCD
    struct Ctx {
      Fn *fn;
    } ctx{&fn};
    dispatch_apply_f(
        size_t(count),
        dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), &ctx,
        [](void *p, size_t idx) { (*static_cast<Ctx *>(p)->fn)(int(idx)); });
#else
    unsigned hw = std::thread::hardware_concurrency();
    int workers = std::min(count, int(hw ? hw : 1));
    if (workers <= 1) {
      for (int i = 0; i < count; i++)
        fn(i);
      return;
    }
    std::vector<std::thread> threads;
    threads.reserve(size_t(workers - 1));
    auto runWorker = [&](int tid) {
      for (int i = tid; i < count; i += workers)
        fn(i);
    };
    for (int t = 1; t < workers; t++)
      threads.emplace_back(runWorker, t);
    runWorker(0);
    for (auto &th : threads)
      th.join();
#endif
  }

  struct BandResult {
    long double ocean = 0;
    double maxSpeed = 0;
    bool invalid = false;
  };

#if BASIN_FLOOD_NEON
  // Sub-pass 1: Z-faces (z, z+1), overwrite zMass..zP in place, initialize nxt
  static inline void rowZPassNeon(int x0, int vecStop,
                                  const double *__restrict hc,
                                  const double *__restrict mxc,
                                  const double *__restrict mzc,
                                  const float *__restrict ec,
                                  const double *__restrict hb,
                                  const float *__restrict eb,
                                  const double *__restrict uCur,
                                  const double *__restrict vCur,
                                  const double *__restrict cCur,
                                  const double *__restrict uBot,
                                  const double *__restrict vBot,
                                  const double *__restrict cBot,
                                  double *__restrict zMass,
                                  double *__restrict zMx,
                                  double *__restrict zMz, double *__restrict zP,
                                  double *__restrict hn, double *__restrict mxn,
                                  double *__restrict mzn, double halfRatio,
                                  double qtrGRatio) {
    const float64x2_t halfRV = vdupq_n_f64(halfRatio);
    const float64x2_t qtrGRV = vdupq_n_f64(qtrGRatio);
    for (int x = x0; x < vecStop; x += 2) {
      float64x2_t h0 = vld1q_f64(hc + x);
      float64x2_t bm, bmx, bmz, bp;
      faceVec(h0, vld1q_f64(hb + x), vcvt_f64_f32(vld1_f32(ec + x)),
              vcvt_f64_f32(vld1_f32(eb + x)), vld1q_f64(uCur + x),
              vld1q_f64(vCur + x), vld1q_f64(cCur + x), vld1q_f64(uBot + x),
              vld1q_f64(vBot + x), vld1q_f64(cBot + x), true, halfRV, qtrGRV,
              bm, bmx, bmz, bp);

      float64x2_t tm = vld1q_f64(zMass + x);
      float64x2_t tmx = vld1q_f64(zMx + x);
      float64x2_t tmz = vld1q_f64(zMz + x);
      float64x2_t tp = vld1q_f64(zP + x);

      vst1q_f64(zMass + x, bm);
      vst1q_f64(zMx + x, bmx);
      vst1q_f64(zMz + x, bmz);
      vst1q_f64(zP + x, bp);

      vst1q_f64(hn + x, vaddq_f64(h0, vsubq_f64(tm, bm)));
      vst1q_f64(mxn + x, vaddq_f64(vld1q_f64(mxc + x), vsubq_f64(tmx, bmx)));
      vst1q_f64(mzn + x,
                vaddq_f64(vld1q_f64(mzc + x),
                          vaddq_f64(vsubq_f64(tmz, bmz), vaddq_f64(tp, bp))));
    }
  }

  // Sub-pass 2: X-faces (x, x+1), accumulate into L1-hot nxt + rain
  static inline void rowXPassNeon(int x0, int vecStop,
                                  const double *__restrict hc,
                                  const float *__restrict ec,
                                  const double *__restrict uCur,
                                  const double *__restrict vCur,
                                  const double *__restrict cCur,
                                  double *__restrict hn, double *__restrict mxn,
                                  double *__restrict mzn, double rainH,
                                  double halfRatio, double qtrGRatio,
                                  Flux &prevX) {
    const float64x2_t zero = vdupq_n_f64(0.);
    const float64x2_t halfRV = vdupq_n_f64(halfRatio);
    const float64x2_t qtrGRV = vdupq_n_f64(qtrGRatio);
    const float64x2_t rainV = vdupq_n_f64(rainH);
    float64x2_t pMass = vsetq_lane_f64(prevX.mass, zero, 1);
    float64x2_t pMx = vsetq_lane_f64(prevX.mx, zero, 1);
    float64x2_t pMz = vsetq_lane_f64(prevX.mz, zero, 1);
    float64x2_t pP = vsetq_lane_f64(prevX.p, zero, 1);

    for (int x = x0; x < vecStop; x += 2) {
      float64x2_t xm, xmx, xmz, xp;
      faceVec(vld1q_f64(hc + x), vld1q_f64(hc + x + 1),
              vcvt_f64_f32(vld1_f32(ec + x)),
              vcvt_f64_f32(vld1_f32(ec + x + 1)), vld1q_f64(uCur + x),
              vld1q_f64(vCur + x), vld1q_f64(cCur + x), vld1q_f64(uCur + x + 1),
              vld1q_f64(vCur + x + 1), vld1q_f64(cCur + x + 1), false, halfRV,
              qtrGRV, xm, xmx, xmz, xp);

      float64x2_t lm = vextq_f64(pMass, xm, 1);
      float64x2_t lmx = vextq_f64(pMx, xmx, 1);
      float64x2_t lmz = vextq_f64(pMz, xmz, 1);
      float64x2_t lp = vextq_f64(pP, xp, 1);
      pMass = xm;
      pMx = xmx;
      pMz = xmz;
      pP = xp;

      vst1q_f64(hn + x,
                vaddq_f64(vaddq_f64(vld1q_f64(hn + x), vsubq_f64(lm, xm)),
                          rainV));
      vst1q_f64(mxn + x,
                vaddq_f64(vld1q_f64(mxn + x),
                          vaddq_f64(vsubq_f64(lmx, xmx), vaddq_f64(lp, xp))));
      vst1q_f64(mzn + x, vaddq_f64(vld1q_f64(mzn + x), vsubq_f64(lmz, xmz)));
    }

    prevX = {vgetq_lane_f64(pMass, 1), vgetq_lane_f64(pMx, 1),
             vgetq_lane_f64(pMz, 1), vgetq_lane_f64(pP, 1)};
  }

  // Sub-pass 3: Branchless validity + Manning friction + maxSpeed on L1-hot nxt
  static void rowFricPassNeon(int x0, int vecStop, const double *__restrict hn,
                              double *__restrict mxn, double *__restrict mzn,
                              double cFric, bool trackWet,
                              double &bandMaxSpeed, bool &bandInvalid,
                              int &rowNewMin, int &rowNewMax) {
    const float64x2_t zero = vdupq_n_f64(0.);
    const float64x2_t one = vdupq_n_f64(1.);
    const float64x2_t eps = vdupq_n_f64(dryEps);
    const float64x2_t g = vdupq_n_f64(gravity);
    const float64x2_t cFricV = vdupq_n_f64(cFric);
    float64x2_t maxSpdV = vdupq_n_f64(bandMaxSpeed);
    uint64x2_t validAcc = vdupq_n_u64(~uint64_t(0));
    const bool hasFric = (cFric > 0.);

    if (!trackWet && hasFric) {
      int x = x0;
      for (; x + 3 < vecStop; x += 4) {
        float64x2_t nh0 = vld1q_f64(hn + x);
        float64x2_t nmx0 = vld1q_f64(mxn + x);
        float64x2_t nmz0 = vld1q_f64(mzn + x);
        float64x2_t nh1 = vld1q_f64(hn + x + 2);
        float64x2_t nmx1 = vld1q_f64(mxn + x + 2);
        float64x2_t nmz1 = vld1q_f64(mzn + x + 2);

        float64x2_t s0 = vaddq_f64(vaddq_f64(nh0, nmx0), nmz0);
        float64x2_t s1 = vaddq_f64(vaddq_f64(nh1, nmx1), nmz1);
        uint64x2_t ok0 = vandq_u64(vcgeq_f64(nh0, zero),
                                   vceqq_f64(vsubq_f64(s0, s0), zero));
        uint64x2_t ok1 = vandq_u64(vcgeq_f64(nh1, zero),
                                   vceqq_f64(vsubq_f64(s1, s1), zero));
        validAcc = vandq_u64(validAcc, vandq_u64(ok0, ok1));

        uint64x2_t wet0 = vcgtq_f64(nh0, eps);
        uint64x2_t wet1 = vcgtq_f64(nh1, eps);
        float64x2_t hs0 = vbslq_f64(wet0, nh0, one);
        float64x2_t hs1 = vbslq_f64(wet1, nh1, one);

        float64x2_t r0 = invCbrtVec(hs0);
        float64x2_t r1 = invCbrtVec(hs1);
        float64x2_t invH0 = vmulq_f64(vmulq_f64(r0, r0), r0);
        float64x2_t invH1 = vmulq_f64(vmulq_f64(r1, r1), r1);
        float64x2_t invH73_0 = vmulq_f64(vmulq_f64(invH0, invH0), r0);
        float64x2_t invH73_1 = vmulq_f64(vmulq_f64(invH1, invH1), r1);

        float64x2_t m2_0 = vfmaq_f64(vmulq_f64(nmx0, nmx0), nmz0, nmz0);
        float64x2_t m2_1 = vfmaq_f64(vmulq_f64(nmx1, nmx1), nmz1, nmz1);
        float64x2_t fric0 =
            vfmaq_f64(one, vmulq_f64(cFricV, vsqrtq_f64(m2_0)), invH73_0);
        float64x2_t fric1 =
            vfmaq_f64(one, vmulq_f64(cFricV, vsqrtq_f64(m2_1)), invH73_1);
        float64x2_t invF0 = vdivq_f64(one, fric0);
        float64x2_t invF1 = vdivq_f64(one, fric1);

        nmx0 = vbslq_f64(wet0, vmulq_f64(nmx0, invF0), zero);
        nmz0 = vbslq_f64(wet0, vmulq_f64(nmz0, invF0), zero);
        nmx1 = vbslq_f64(wet1, vmulq_f64(nmx1, invF1), zero);
        nmz1 = vbslq_f64(wet1, vmulq_f64(nmz1, invF1), zero);

        vst1q_f64(mxn + x, nmx0);
        vst1q_f64(mzn + x, nmz0);
        vst1q_f64(mxn + x + 2, nmx1);
        vst1q_f64(mzn + x + 2, nmz1);

        float64x2_t uMax0 = vmaxq_f64(vabsq_f64(nmx0), vabsq_f64(nmz0));
        float64x2_t uMax1 = vmaxq_f64(vabsq_f64(nmx1), vabsq_f64(nmz1));
        float64x2_t spd0 = vbslq_f64(
            wet0, vfmaq_f64(vsqrtq_f64(vmulq_f64(g, hs0)), uMax0, invH0), zero);
        float64x2_t spd1 = vbslq_f64(
            wet1, vfmaq_f64(vsqrtq_f64(vmulq_f64(g, hs1)), uMax1, invH1), zero);
        maxSpdV = vmaxq_f64(maxSpdV, vmaxq_f64(spd0, spd1));
      }
      for (; x < vecStop; x += 2) {
        float64x2_t nh = vld1q_f64(hn + x);
        float64x2_t nmx = vld1q_f64(mxn + x);
        float64x2_t nmz = vld1q_f64(mzn + x);
        float64x2_t s = vaddq_f64(vaddq_f64(nh, nmx), nmz);
        validAcc = vandq_u64(
            validAcc,
            vandq_u64(vcgeq_f64(nh, zero), vceqq_f64(vsubq_f64(s, s), zero)));
        uint64x2_t wet = vcgtq_f64(nh, eps);
        float64x2_t hs = vbslq_f64(wet, nh, one);
        float64x2_t r = invCbrtVec(hs);
        float64x2_t invH = vmulq_f64(vmulq_f64(r, r), r);
        float64x2_t invH73 = vmulq_f64(vmulq_f64(invH, invH), r);
        float64x2_t m2 = vfmaq_f64(vmulq_f64(nmx, nmx), nmz, nmz);
        float64x2_t fric =
            vfmaq_f64(one, vmulq_f64(cFricV, vsqrtq_f64(m2)), invH73);
        float64x2_t invF = vdivq_f64(one, fric);
        nmx = vbslq_f64(wet, vmulq_f64(nmx, invF), zero);
        nmz = vbslq_f64(wet, vmulq_f64(nmz, invF), zero);
        vst1q_f64(mxn + x, nmx);
        vst1q_f64(mzn + x, nmz);
        float64x2_t uMax = vmaxq_f64(vabsq_f64(nmx), vabsq_f64(nmz));
        float64x2_t spd = vbslq_f64(
            wet, vfmaq_f64(vsqrtq_f64(vmulq_f64(g, hs)), uMax, invH), zero);
        maxSpdV = vmaxq_f64(maxSpdV, spd);
      }
    } else {
      for (int x = x0; x < vecStop; x += 2) {
        float64x2_t nh = vld1q_f64(hn + x);
        float64x2_t nmx = vld1q_f64(mxn + x);
        float64x2_t nmz = vld1q_f64(mzn + x);
        float64x2_t s = vaddq_f64(vaddq_f64(nh, nmx), nmz);
        validAcc = vandq_u64(
            validAcc,
            vandq_u64(vcgeq_f64(nh, zero), vceqq_f64(vsubq_f64(s, s), zero)));
        uint64x2_t wet = vcgtq_f64(nh, eps);
        float64x2_t hs = vbslq_f64(wet, nh, one);
        float64x2_t invH;
        if (hasFric) {
          float64x2_t r = invCbrtVec(hs);
          invH = vmulq_f64(vmulq_f64(r, r), r);
          float64x2_t invH73 = vmulq_f64(vmulq_f64(invH, invH), r);
          float64x2_t m2 = vfmaq_f64(vmulq_f64(nmx, nmx), nmz, nmz);
          float64x2_t fric =
              vfmaq_f64(one, vmulq_f64(cFricV, vsqrtq_f64(m2)), invH73);
          float64x2_t invF = vdivq_f64(one, fric);
          nmx = vbslq_f64(wet, vmulq_f64(nmx, invF), zero);
          nmz = vbslq_f64(wet, vmulq_f64(nmz, invF), zero);
        } else {
          invH = vdivq_f64(one, hs);
          nmx = vbslq_f64(wet, nmx, zero);
          nmz = vbslq_f64(wet, nmz, zero);
        }
        vst1q_f64(mxn + x, nmx);
        vst1q_f64(mzn + x, nmz);
        float64x2_t uMax = vmaxq_f64(vabsq_f64(nmx), vabsq_f64(nmz));
        float64x2_t spd = vbslq_f64(
            wet, vfmaq_f64(vsqrtq_f64(vmulq_f64(g, hs)), uMax, invH), zero);
        maxSpdV = vmaxq_f64(maxSpdV, spd);

        if (trackWet) {
          uint64x2_t posH = vcgtq_f64(nh, zero);
          if (vgetq_lane_u64(posH, 0)) {
            if (x < rowNewMin)
              rowNewMin = x;
            rowNewMax = x;
          }
          if (vgetq_lane_u64(posH, 1)) {
            if (x + 1 < rowNewMin)
              rowNewMin = x + 1;
            rowNewMax = x + 1;
          }
        }
      }
    }

    bandMaxSpeed = std::max(bandMaxSpeed, vmaxvq_f64(maxSpdV));
    if (vminvq_u32(vreinterpretq_u32_u64(validAcc)) == 0)
      bandInvalid = true;
  }
#endif

  void processBand(int zBegin, int zEnd, double dt, double ratio, double sea,
                   double cFric, double area, double baseSpeed, bool hasRain,
                   BandResult &res) {
    const double halfRatio = .5 * ratio;
    const double qtrGRatio = .25 * gravity * ratio;
    RowScratch &sc = scratch();
    sc.ensure(nx);
    double *uCur = sc.uCur.data(), *vCur = sc.vCur.data(),
           *cCur = sc.cCur.data();
    double *uBot = sc.uBot.data(), *vBot = sc.vBot.data(),
           *cBot = sc.cBot.data();
    double *zMass = sc.zMass.data(), *zMx = sc.zMx.data(), *zMz = sc.zMz.data(),
           *zP = sc.zP.data();

    const bool bandAllFull = hasRain || (zBegin >= shore);
    if (!bandAllFull) {
      std::memset(uCur, 0, size_t(nx) * sizeof(double));
      std::memset(vCur, 0, size_t(nx) * sizeof(double));
      std::memset(cCur, 0, size_t(nx) * sizeof(double));
      std::memset(uBot, 0, size_t(nx) * sizeof(double));
      std::memset(vBot, 0, size_t(nx) * sizeof(double));
      std::memset(cBot, 0, size_t(nx) * sizeof(double));
      std::memset(zMass, 0, size_t(nx) * sizeof(double));
      std::memset(zMx, 0, size_t(nx) * sizeof(double));
      std::memset(zMz, 0, size_t(nx) * sizeof(double));
      std::memset(zP, 0, size_t(nx) * sizeof(double));
    } else if (wetMinCur[zBegin] > 0 || wetMaxCur[zBegin] < nx - 1) {
      std::memset(uCur, 0, size_t(nx) * sizeof(double));
      std::memset(vCur, 0, size_t(nx) * sizeof(double));
      std::memset(cCur, 0, size_t(nx) * sizeof(double));
    }

    long double bandOcean = 0;
    double bandMaxSpeed = baseSpeed;
    bool bandInvalid = false;

    if (wetMinCur[zBegin] <= wetMaxCur[zBegin])
      fillRowUVC(zBegin, wetMinCur[zBegin], wetMaxCur[zBegin], uCur, vCur,
                 cCur);

    if (zBegin == 0) {
      bool openTop = (0 >= shore);
      int x0 = actMin[0], x1 = actMax[0];
      if (x0 <= x1) {
        const double *hp = hCur.data();
        const double *mxp = mxCur.data();
        const double *mzp = mzCur.data();
        const float *ep = elev.data();
        for (int x = x0; x <= x1; x++) {
          Flux f = exteriorFace(true, openTop, true, double(ep[x]), hp[x],
                                mxp[x], mzp[x], halfRatio, qtrGRatio, sea);
          zMass[x] = f.mass;
          zMx[x] = f.mx;
          zMz[x] = f.mz;
          zP[x] = f.p;
          if (openTop)
            bandOcean += f.mass * area;
        }
      }
    } else {
      int zp = zBegin - 1;
      int w0 = bandAllFull ? 0 : std::min(wetMinCur[zp], wetMinCur[zBegin]);
      int w1 = bandAllFull ? nx - 1 : std::max(wetMaxCur[zp], wetMaxCur[zBegin]);
      if (w0 <= w1) {
        if (bandAllFull && (wetMinCur[zp] > 0 || wetMaxCur[zp] < nx - 1)) {
          std::memset(uBot, 0, size_t(nx) * sizeof(double));
          std::memset(vBot, 0, size_t(nx) * sizeof(double));
          std::memset(cBot, 0, size_t(nx) * sizeof(double));
        }
        if (wetMinCur[zp] <= wetMaxCur[zp])
          fillRowUVC(zp, wetMinCur[zp], wetMaxCur[zp], uBot, vBot, cBot);
        const size_t rTop = size_t(zp) * nx, rCur = size_t(zBegin) * nx;
        const double *ht = hCur.data() + rTop, *hc = hCur.data() + rCur;
        const float *et = elev.data() + rTop, *ec = elev.data() + rCur;
        for (int x = w0; x <= w1; x++) {
          Flux f = interiorFaceScalar(ht[x], hc[x], double(et[x]),
                                      double(ec[x]), uBot[x], vBot[x], cBot[x],
                                      uCur[x], vCur[x], cCur[x], true,
                                      halfRatio, qtrGRatio);
          zMass[x] = f.mass;
          zMx[x] = f.mx;
          zMz[x] = f.mz;
          zP[x] = f.p;
        }
        if (!bandAllFull && wetMinCur[zp] <= wetMaxCur[zp]) {
          int c0 = wetMinCur[zp], c1 = wetMaxCur[zp];
          size_t bytes = size_t(c1 - c0 + 1) * sizeof(double);
          std::memset(uBot + c0, 0, bytes);
          std::memset(vBot + c0, 0, bytes);
          std::memset(cBot + c0, 0, bytes);
        }
      }
    }

    const double inletDelta =
        flow > 0. ? flow * dt / (area * inletCells) : 0.;

    auto clearRange = [](double *a, double *b, double *c, int lo, int hi) {
      if (lo <= hi) {
        size_t bytes = size_t(hi - lo + 1) * sizeof(double);
        std::memset(a + lo, 0, bytes);
        std::memset(b + lo, 0, bytes);
        std::memset(c + lo, 0, bytes);
      }
    };

    for (int z = zBegin; z < zEnd; z++) {
      const size_t row = size_t(z) * nx;
      const int x0 = actMin[z], x1 = actMax[z];
      const bool hasBot = (z + 1 < nz);

      int prevCurW0 = wetMinCur[z], prevCurW1 = wetMaxCur[z];
      if (hasBot) {
        if (bandAllFull && (wetMinCur[z + 1] > 0 || wetMaxCur[z + 1] < nx - 1)) {
          std::memset(uBot, 0, size_t(nx) * sizeof(double));
          std::memset(vBot, 0, size_t(nx) * sizeof(double));
          std::memset(cBot, 0, size_t(nx) * sizeof(double));
        }
        if (wetMinCur[z + 1] <= wetMaxCur[z + 1])
          fillRowUVC(z + 1, wetMinCur[z + 1], wetMaxCur[z + 1], uBot, vBot,
                     cBot);
      }

      if (x0 > x1) {
        clearRange(hNxt.data() + row, mxNxt.data() + row, mzNxt.data() + row,
                   wetMinNxt[z], wetMaxNxt[z]);
        wetMinNxt[z] = nx;
        wetMaxNxt[z] = -1;
        if (!bandAllFull && prevCurW0 <= prevCurW1)
          clearRange(uCur, vCur, cCur, prevCurW0, prevCurW1);
        std::swap(uCur, uBot);
        std::swap(vCur, vBot);
        std::swap(cCur, cBot);
        continue;
      }

      if (wetMinNxt[z] <= wetMaxNxt[z]) {
        if (wetMinNxt[z] < x0)
          clearRange(hNxt.data() + row, mxNxt.data() + row, mzNxt.data() + row,
                     wetMinNxt[z], std::min(wetMaxNxt[z], x0 - 1));
        if (wetMaxNxt[z] > x1)
          clearRange(hNxt.data() + row, mxNxt.data() + row, mzNxt.data() + row,
                     std::max(wetMinNxt[z], x1 + 1), wetMaxNxt[z]);
      }

      const double rainH = (z < shore) ? rainRate * dt : 0.;
      const bool openRow = (z >= shore);
      const bool applyInlet = (z == 0 && inletDelta > 0.);
      const bool fullNoTrack = hasRain || (z > shore);
      const double *hc = hCur.data() + row;
      const double *mxc = mxCur.data() + row;
      const double *mzc = mzCur.data() + row;
      const float *ec = elev.data() + row;
      double *hn = hNxt.data() + row;
      double *mxn = mxNxt.data() + row;
      double *mzn = mzNxt.data() + row;

      Flux prevX{0., 0., 0., 0.};
      if (x0 == 0) {
        prevX = exteriorFace(true, openRow, false, double(ec[0]), hc[0],
                             mxc[0], mzc[0], halfRatio, qtrGRatio, sea);
        if (openRow)
          bandOcean += prevX.mass * area;
      }

      int rowNewMin = fullNoTrack ? 0 : nx;
      int rowNewMax = fullNoTrack ? nx - 1 : -1;
      int x = x0;

#if BASIN_FLOOD_NEON
      if (hasBot && !applyInlet && x0 + 2 <= x1 && x1 <= nx - 1) {
        const size_t rowBot = size_t(z + 1) * nx;
        const double *hb = hCur.data() + rowBot;
        const float *eb = elev.data() + rowBot;
        const int vecEnd = std::min(x1 - 1, nx - 3);
        const int vecStop = x0 + ((vecEnd - x0) / 2 + 1) * 2;
        if (vecStop > x0) {
          rowZPassNeon(x0, vecStop, hc, mxc, mzc, ec, hb, eb, uCur, vCur, cCur,
                       uBot, vBot, cBot, zMass, zMx, zMz, zP, hn, mxn, mzn,
                       halfRatio, qtrGRatio);
          rowXPassNeon(x0, vecStop, hc, ec, uCur, vCur, cCur, hn, mxn, mzn,
                       rainH, halfRatio, qtrGRatio, prevX);
          rowFricPassNeon(x0, vecStop, hn, mxn, mzn, cFric, !fullNoTrack,
                          bandMaxSpeed, bandInvalid, rowNewMin, rowNewMax);
          x = vecStop;
        }
      }
#endif

      const double *hb = hasBot ? (hCur.data() + size_t(z + 1) * nx) : nullptr;
      const float *eb = hasBot ? (elev.data() + size_t(z + 1) * nx) : nullptr;
      for (; x <= x1; x++) {
        Flux rightX{0., 0., 0., 0.};
        if (x == nx - 1) {
          rightX = exteriorFace(false, openRow, false, double(ec[x]), hc[x],
                                mxc[x], mzc[x], halfRatio, qtrGRatio, sea);
          if (openRow)
            bandOcean -= rightX.mass * area;
        } else {
          rightX = interiorFaceScalar(
              hc[x], hc[x + 1], double(ec[x]), double(ec[x + 1]), uCur[x],
              vCur[x], cCur[x], uCur[x + 1], vCur[x + 1], cCur[x + 1], false,
              halfRatio, qtrGRatio);
        }

        double tm = zMass[x], tmx = zMx[x], tmz = zMz[x], tp = zP[x];
        Flux botZ;
        if (hasBot) {
          botZ = interiorFaceScalar(hc[x], hb[x], double(ec[x]), double(eb[x]),
                                    uCur[x], vCur[x], cCur[x], uBot[x], vBot[x],
                                    cBot[x], true, halfRatio, qtrGRatio);
          zMass[x] = botZ.mass;
          zMx[x] = botZ.mx;
          zMz[x] = botZ.mz;
          zP[x] = botZ.p;
        } else {
          botZ = exteriorFace(false, openRow, true, double(ec[x]), hc[x],
                              mxc[x], mzc[x], halfRatio, qtrGRatio, sea);
          if (openRow)
            bandOcean -= botZ.mass * area;
        }

        double nh = hc[x] + (prevX.mass - rightX.mass) + (tm - botZ.mass) +
                    rainH;
        if (applyInlet && x >= inletStart && x < inletStart + inletCells)
          nh += inletDelta;
        double nmx = mxc[x] + (prevX.mx - rightX.mx) + (prevX.p + rightX.p) +
                     (tmx - botZ.mx);
        double nmz = mzc[x] + (prevX.mz - rightX.mz) + (tmz - botZ.mz) +
                     (tp + botZ.p);
        prevX = rightX;

        if (!(nh >= 0. && std::isfinite(nh + nmx + nmz))) {
          bandInvalid = true;
        }
        if (nh <= dryEps) {
          nmx = 0.;
          nmz = 0.;
        } else {
          double m2 = nmx * nmx + nmz * nmz;
          if (m2 > 0.) {
            double invH = 1. / nh;
            if (cFric > 0.) {
              double fric =
                  1. + cFric * std::sqrt(m2) * invH * invH * invCbrtScalar(nh);
              double invF = 1. / fric;
              nmx *= invF;
              nmz *= invF;
            }
            bandMaxSpeed =
                std::max(bandMaxSpeed,
                         std::max(std::abs(nmx), std::abs(nmz)) * invH +
                             std::sqrt(gravity * nh));
          } else {
            bandMaxSpeed = std::max(bandMaxSpeed, std::sqrt(gravity * nh));
          }
        }

        hn[x] = nh;
        mxn[x] = nmx;
        mzn[x] = nmz;
        if (!fullNoTrack && nh > 0.) {
          if (x < rowNewMin)
            rowNewMin = x;
          rowNewMax = x;
        }
      }

      wetMinNxt[z] = rowNewMin;
      wetMaxNxt[z] = rowNewMax;

      if (!bandAllFull && prevCurW0 <= prevCurW1)
        clearRange(uCur, vCur, cCur, prevCurW0, prevCurW1);
      std::swap(uCur, uBot);
      std::swap(vCur, vBot);
      std::swap(cCur, cBot);
    }

    res.ocean = bandOcean;
    res.maxSpeed = bandMaxSpeed;
    res.invalid = bandInvalid;
  }

  double volume() const {
    long double sum = 0;
    for (double h : hCur)
      sum += h;
    return double(sum) * dx * dx;
  }

  void syncOutputsAndVolume(double &outVolume) {
    const int n = nx * nz;
    const int numBands = (n >= 32768) ? std::min(nz, 24) : 1;
    std::vector<long double> partialVol(size_t(numBands), 0);
    parallelFor(numBands, [&](int b) {
      int z0 = (b * nz) / numBands;
      int z1 = ((b + 1) * nz) / numBands;
      size_t i0 = size_t(z0) * nx, i1 = size_t(z1) * nx;
      long double vSum = 0;
      const double *hp = hCur.data(), *mxp = mxCur.data(), *mzp = mzCur.data();
      Water *wp = state.data();
      Sample *sp = surface.data();
      for (size_t i = i0; i < i1; i++) {
        double h = hp[i], mx = mxp[i], mz = mzp[i];
        vSum += h;
        wp[i] = {h, mx, mz};
        sp[i].depth = float(h);
        sp[i].discharge =
            (h > dryEps && (mx != 0. || mz != 0.))
                ? float(std::sqrt(mx * mx + mz * mz) / h)
                : 0.f;
      }
      partialVol[size_t(b)] = vSum;
    });
    long double total = 0;
    for (long double v : partialVol)
      total += v;
    outVolume = double(total) * dx * dx;
  }

public:
  Flood(const std::vector<Sample> &terrain, Climate forcing, double stormMmHour,
        double inlet, double roughness = .031, int columns = width,
        int lines = rows, int shoreRow = coast, double spacingM = spacing)
      : nx(columns), nz(lines), shore(shoreRow),
        inletStart(0), inletCells(1), dx(spacingM),
        rainRate(stormMmHour / 3600000.), flow(inlet), manning(roughness),
        climate(forcing), surface(terrain), state(terrain.size()),
        elev(terrain.size()), hCur(terrain.size(), 0.),
        mxCur(terrain.size(), 0.), mzCur(terrain.size(), 0.),
        hNxt(terrain.size(), 0.), mxNxt(terrain.size(), 0.),
        mzNxt(terrain.size(), 0.), wetMinCur(size_t(std::max(0, lines)), columns),
        wetMaxCur(size_t(std::max(0, lines)), -1),
        wetMinNxt(size_t(std::max(0, lines)), columns),
        wetMaxNxt(size_t(std::max(0, lines)), -1),
        actMin(size_t(std::max(0, lines)), columns),
        actMax(size_t(std::max(0, lines)), -1) {
    if (!(nx >= 5 && nz > 0 && shore >= 0 && shore <= nz && dx > 0 &&
          terrain.size() == size_t(nx) * nz && stormMmHour >= 0 &&
          stormMmHour <= 500 && inlet >= 0))
      throw std::invalid_argument(
          "Invalid flood domain or storm (0..500 mm/h)");
    inletCells = std::clamp(int(std::round(250. / dx)), 1, nx);
    inletStart = (nx - inletCells + 1) / 2;

    double initMaxSpeed = 0;
    long double initVol = 0;
    const int initBands = (nx * nz >= 32768) ? std::min(nz, 24) : 1;
    std::vector<double> partSpeed(size_t(initBands), 0.);
    std::vector<long double> partVol(size_t(initBands), 0);
    parallelFor(initBands, [&](int b) {
      int z0 = (b * nz) / initBands;
      int z1 = ((b + 1) * nz) / initBands;
      double bSpeed = 0;
      long double bVol = 0;
      for (int z = z0; z < z1; z++) {
        const bool isOcean = (z >= shore);
        int wMin = nx, wMax = -1;
        const size_t row = size_t(z) * nx;
        for (int x = 0; x < nx; x++) {
          size_t i = row + x;
          auto &v = surface[i];
          elev[i] = v.elevation;
          double h =
              isOcean ? std::max(0., -double(v.elevation)) : double(v.depth);
          double mx = isOcean ? h * climate.currentMS : 0.;
          hCur[i] = h;
          mxCur[i] = mx;
          mzCur[i] = 0.;
          state[i] = {h, mx, 0.};
          v.depth = float(h);
          double invH = inverse(h);
          v.discharge = float(std::abs(mx) * invH);
          bVol += h;
          if (h > 0.) {
            if (x < wMin)
              wMin = x;
            wMax = x;
            bSpeed =
                std::max(bSpeed, std::abs(mx) * invH + std::sqrt(gravity * h));
          }
        }
        wetMinCur[z] = wMin;
        wetMaxCur[z] = wMax;
      }
      partSpeed[size_t(b)] = bSpeed;
      partVol[size_t(b)] = bVol;
    });
    for (int b = 0; b < initBands; b++) {
      initMaxSpeed = std::max(initMaxSpeed, partSpeed[size_t(b)]);
      initVol += partVol[size_t(b)];
    }
    maxSpeed = initMaxSpeed;
    initialVolume = double(initVol) * dx * dx;
  }

  void advance(double duration) {
    if (!(duration >= 0 && std::isfinite(duration)))
      throw std::invalid_argument("Invalid event duration");
    const double end = budget.seconds + duration;
    const double baseSpeed =
        std::abs(climate.currentMS) + std::sqrt(gravity * climate.tideM);
    const double area = dx * dx;
    const bool hasRain = (rainRate > 0.);
    const bool hasInlet = (flow > 0.);

    constexpr int maxBands = 32;
    int bandStart[maxBands + 1];
    BandResult bandRes[maxBands];

    bool stepped = false;
    while (budget.seconds < end) {
      stepped = true;
      double speed = std::max(baseSpeed, maxSpeed);
      double dt =
          std::min({end - budget.seconds, 1., .22 * dx / std::max(.01, speed)});
      double sea = climate.tideM *
                   std::sin(6.283185307179586 * (budget.seconds + .5 * dt) /
                            (12.4206 * 3600));
      double ratio = dt / dx;
      double cFric = dt * gravity * manning * manning;

      int64_t totalCells = 0, totalWeight = 0;
      for (int z = 0; z < nz; z++) {
        if ((z < shore && hasRain) || z >= shore) {
          actMin[z] = 0;
          actMax[z] = nx - 1;
          totalCells += nx;
          totalWeight += nx + 24;
          continue;
        }
        int lo = nx, hi = -1;
        if (wetMinCur[z] <= wetMaxCur[z]) {
          lo = std::max(0, wetMinCur[z] - 1);
          hi = std::min(nx - 1, wetMaxCur[z] + 1);
        }
        if (z > 0 && wetMinCur[z - 1] <= wetMaxCur[z - 1]) {
          lo = std::min(lo, wetMinCur[z - 1]);
          hi = std::max(hi, wetMaxCur[z - 1]);
        }
        if (z + 1 < nz && wetMinCur[z + 1] <= wetMaxCur[z + 1]) {
          lo = std::min(lo, wetMinCur[z + 1]);
          hi = std::max(hi, wetMaxCur[z + 1]);
        }
        if (z == 0 && hasInlet) {
          lo = std::min(lo, inletStart);
          hi = std::max(hi, inletStart + inletCells - 1);
        }
        actMin[z] = lo;
        actMax[z] = hi;
        if (lo <= hi) {
          int w = hi - lo + 1;
          totalCells += w;
          totalWeight += w + 24;
        } else {
          totalWeight += 2;
        }
      }

      int numBands = 1;
      if (totalCells >= 16384 && nz >= 8) {
        numBands = std::min({maxBands, nz / 4, int(totalCells / 4096)});
        if (numBands < 1)
          numBands = 1;
      }

      bandStart[0] = 0;
      if (numBands == 1) {
        bandStart[1] = nz;
      } else {
        int b = 1;
        int64_t acc = 0;
        for (int z = 0; z < nz && b < numBands; z++) {
          int w = (actMin[z] <= actMax[z]) ? (actMax[z] - actMin[z] + 25) : 2;
          acc += w;
          int64_t target = (totalWeight * b) / numBands;
          if (acc >= target && z + 1 < nz) {
            bandStart[b++] = z + 1;
          }
        }
        while (b <= numBands)
          bandStart[b++] = nz;
        while (numBands > 1 && bandStart[numBands - 1] >= nz)
          numBands--;
      }

      parallelFor(numBands, [&](int b) {
        int z0 = bandStart[b], z1 = bandStart[b + 1];
        if (z0 < z1)
          processBand(z0, z1, dt, ratio, sea, cFric, area, baseSpeed, hasRain,
                      bandRes[b]);
        else
          bandRes[b] = {};
      });

      double nextMaxSpeed = 0;
      long double stepOcean = 0;
      for (int b = 0; b < numBands; b++) {
        if (bandRes[b].invalid)
          throw std::runtime_error("Invalid flood state");
        stepOcean += bandRes[b].ocean;
        nextMaxSpeed = std::max(nextMaxSpeed, bandRes[b].maxSpeed);
      }

      budget.ocean += double(stepOcean);
      budget.inflow += flow * dt;
      budget.rain += rainRate * dt * area * nx * shore;
      maxSpeed = nextMaxSpeed;

      hCur.swap(hNxt);
      mxCur.swap(mxNxt);
      mzCur.swap(mzNxt);
      wetMinCur.swap(wetMinNxt);
      wetMaxCur.swap(wetMaxNxt);
      budget.seconds += dt;
    }

    if (stepped) {
      double vol = 0;
      syncOutputsAndVolume(vol);
      budget.residual =
          vol - initialVolume - budget.inflow - budget.rain - budget.ocean;
    } else {
      budget.residual =
          volume() - initialVolume - budget.inflow - budget.rain - budget.ocean;
    }
  }

  const auto &map() const { return surface; }
  const auto &balance() const { return budget; }
  const auto &water() const { return state; }
};
} // namespace basin
