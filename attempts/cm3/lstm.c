/*
 * lstm.c - cm3 step 2: a small recurrent neural network (LSTM) that predicts
 * the next byte, learning as it goes. Included by cm3.c, so cm3 stays one
 * self-contained program.
 *
 * The context models in cm3.c count what followed an exact context. The LSTM
 * is a different kind of predictor: it keeps a vector of LSTM_CELLS numbers
 * per layer (its memory of everything read so far), updates it with each
 * byte, and turns it into a probability for each of the 256 possible next
 * bytes. It can pick up patterns that no fixed context captures, so its
 * mistakes differ from the other models' and the mixer gains from both.
 *
 * Per byte:
 *   1. forward: new memory = f(old memory, the byte just seen); probabilities
 *      for the next byte = softmax(output weights x memory).
 *   2. cm3 codes the next byte bit by bit. For each bit, the probability that
 *      it is 1 is read off a sum tree over the 256 byte probabilities.
 *   3. every LSTM_HORIZON bytes: backward. The error of each prediction in
 *      that stretch (predicted probabilities minus what really came) is sent
 *      back through the steps (truncated backpropagation through time) and
 *      the weights move with Adam.
 *
 * Nothing is trained in advance and no weights are stored: the decompressor
 * starts from the same fixed pseudo-random weights and repeats exactly the
 * same arithmetic on the same bytes, so it follows the compressor step for
 * step. That requires both to be the same binary on the same kind of CPU,
 * which the contest guarantees.
 *
 * The cell: three gates per layer (forget f, candidate g, output o); the input
 * gate is tied to 1 - f.
 *     c = f * c_prev + (1 - f) * g        h = o * tanh(c)
 * A layer's input is the byte just seen (one weight column per byte value),
 * its own h from the previous byte and, above the first layer, the h of the
 * layer below at this byte.
 *
 * Speed: the inner loops are AVX2 + FMA, which every x86-64 CPU since 2015
 * has. LSTM_CELLS must be a multiple of 8.
 */
#include <immintrin.h>
#include <math.h>

#ifndef LSTM_CELLS
#define LSTM_CELLS 64
#endif
#ifndef LSTM_LAYERS
#define LSTM_LAYERS 1
#endif
#ifndef LSTM_HORIZON
#define LSTM_HORIZON 16       /* bytes per training stretch */
#endif
#ifndef LSTM_LR
#define LSTM_LR 200           /* Adam step size, in units of 1e-5 */
#endif
#ifndef LSTM_DECAY
#define LSTM_DECAY 0          /* 0 = constant step; n = halve it after n thousand stretches, and so on (1/(1+t/n)) */
#endif
#ifndef LSTM_LRMIN
#define LSTM_LRMIN 20         /* floor for the decayed step, in units of 1e-5 */
#endif
#ifndef LSTM_B1
#define LSTM_B1 90            /* Adam momentum, percent */
#endif
#ifndef LSTM_CLIP
#define LSTM_CLIP 10          /* backpropagated values are clamped to +-this */
#endif

#define LN LSTM_CELLS
#define LL LSTM_LAYERS
#define LH LSTM_HORIZON
#define LHN (LL * LN)         /* inputs of the output layer: every layer's h */

#pragma GCC push_options
#pragma GCC target("avx2,fma")
#pragma GCC optimize("O3")

typedef struct {
  int ni;                           /* dense inputs: own h (+ h of the layer below) */
  float *W[3], *E[3], *b[3];        /* weights per gate: [LN][ni], [256][LN], [LN] */
  float *mW[3], *vW[3], *mE[3], *vE[3], *mb[3], *vb[3]; /* Adam averages */
  float *gW[3], *gE[3], *gb[3];     /* gradients of the current stretch */
  float *h, *c, *f, *g, *o, *tc;    /* per step 0..LH: [LH + 1][LN]; step 0 is carried over */
} LLayer;

typedef struct {
  LLayer L[LL];
  float *Wo, *mWo, *vWo, *gWo;      /* output layer [256][LHN] */
  float bo[256], mbo[256], vbo[256], gbo[256];
  float *p;                         /* [LH + 1][256] predictions per step */
  U8 x[LH + 1], y[LH + 1];          /* per step: the byte fed in, the byte that came next */
  U8 touched[256];
  int t;                            /* steps done in this stretch */
  double b1t, b2t;                  /* Adam bias-correction products */
  U64 stretches;
  float tree[512];                  /* sum tree over the current prediction */
  int top;                          /* most likely next byte */
#ifdef LSTM_STATS
  double cost;                      /* bits the LSTM alone would have spent */
#endif
} Lstm;

/* ---------- kernels ---------- */

static inline float l_dot(const float *a, const float *b, int n) {
  __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s0);
    s1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), s1);
  }
  for (; i < n; i += 8) s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s0);
  s0 = _mm256_add_ps(s0, s1);
  __m128 q = _mm_add_ps(_mm256_castps256_ps128(s0), _mm256_extractf128_ps(s0, 1));
  q = _mm_add_ps(q, _mm_movehl_ps(q, q));
  q = _mm_add_ss(q, _mm_shuffle_ps(q, q, 1));
  return _mm_cvtss_f32(q);
}

static inline void l_axpy(float *y, const float *x, float a, int n) { /* y += a * x */
  __m256 va = _mm256_set1_ps(a);
  for (int i = 0; i < n; i += 8)
    _mm256_storeu_ps(y + i, _mm256_fmadd_ps(va, _mm256_loadu_ps(x + i), _mm256_loadu_ps(y + i)));
}

/* e^x, good to about 1e-6 relative; plain arithmetic so it is the same everywhere */
static inline float l_exp(float x) {
  x = x < -30.f ? -30.f : x > 30.f ? 30.f : x;
  float fl = __builtin_floorf(x * 1.44269504f);
  float r = x - fl * 0.693147181f;
  float p = 1.f + r * (1.f + r * (0.5f + r * (0.16666667f + r * (0.041666667f + r * (0.0083333333f + r * (0.0013888889f + r * 0.000198412698f))))));
  union { U32 u; float f; } s;
  s.u = (U32)((int)fl + 127) << 23;
  return p * s.f;
}
static inline float l_sig(float x) { return 1.f / (1.f + l_exp(-x)); }
static inline float l_tanh(float x) { float e = l_exp(2.f * x); return (e - 1.f) / (e + 1.f); }

/* One Adam step on n weights (n a multiple of 8); clears the gradient. */
static void l_adam(float *w, float *m, float *v, float *g, int n, float lr) {
  const __m256 b1 = _mm256_set1_ps(LSTM_B1 / 100.f), c1 = _mm256_set1_ps(1.f - LSTM_B1 / 100.f);
  const __m256 b2 = _mm256_set1_ps(0.999f), c2 = _mm256_set1_ps(0.001f);
  const __m256 eps = _mm256_set1_ps(1e-6f), vlr = _mm256_set1_ps(lr);
  for (int i = 0; i < n; i += 8) {
    __m256 gi = _mm256_loadu_ps(g + i);
    __m256 mi = _mm256_add_ps(_mm256_mul_ps(b1, _mm256_loadu_ps(m + i)), _mm256_mul_ps(c1, gi));
    __m256 vi = _mm256_add_ps(_mm256_mul_ps(b2, _mm256_loadu_ps(v + i)), _mm256_mul_ps(c2, _mm256_mul_ps(gi, gi)));
    _mm256_storeu_ps(m + i, mi);
    _mm256_storeu_ps(v + i, vi);
    __m256 step = _mm256_div_ps(_mm256_mul_ps(vlr, mi), _mm256_add_ps(_mm256_sqrt_ps(vi), eps));
    _mm256_storeu_ps(w + i, _mm256_sub_ps(_mm256_loadu_ps(w + i), step));
    _mm256_storeu_ps(g + i, _mm256_setzero_ps());
  }
}

/* ---------- setup ---------- */

static U32 l_rng = 0x9E3779B9u;
static float l_rand(float r) { /* uniform in [-r, r], the same sequence every run */
  l_rng ^= l_rng << 13; l_rng ^= l_rng >> 17; l_rng ^= l_rng << 5;
  return ((float)(l_rng >> 8) * (1.f / 8388608.f) - 1.f) * r;
}
static float *l_alloc(size_t n, float r) {
  float *p = xcalloc(n + 8, sizeof *p);
  if (r > 0) for (size_t i = 0; i < n; ++i) p[i] = l_rand(r);
  return p;
}

static Lstm *lstm_new(void) {
  Lstm *S = xcalloc(1, sizeof *S);
  for (int l = 0; l < LL; ++l) {
    LLayer *Y = &S->L[l];
    Y->ni = l ? 2 * LN : LN;
    float rw = sqrtf(6.f / (float)(Y->ni + LN));
    for (int q = 0; q < 3; ++q) {
      Y->W[q] = l_alloc((size_t)LN * Y->ni, rw);
      Y->E[q] = l_alloc((size_t)256 * LN, 0.2f);
      Y->b[q] = l_alloc(LN, 0);
      Y->mW[q] = l_alloc((size_t)LN * Y->ni, 0); Y->vW[q] = l_alloc((size_t)LN * Y->ni, 0); Y->gW[q] = l_alloc((size_t)LN * Y->ni, 0);
      Y->mE[q] = l_alloc((size_t)256 * LN, 0); Y->vE[q] = l_alloc((size_t)256 * LN, 0); Y->gE[q] = l_alloc((size_t)256 * LN, 0);
      Y->mb[q] = l_alloc(LN, 0); Y->vb[q] = l_alloc(LN, 0); Y->gb[q] = l_alloc(LN, 0);
    }
    for (int j = 0; j < LN; ++j) Y->b[0][j] = 1.f; /* start by remembering */
    Y->h = l_alloc((size_t)(LH + 1) * LN, 0); Y->c = l_alloc((size_t)(LH + 1) * LN, 0);
    Y->f = l_alloc((size_t)(LH + 1) * LN, 0); Y->g = l_alloc((size_t)(LH + 1) * LN, 0);
    Y->o = l_alloc((size_t)(LH + 1) * LN, 0); Y->tc = l_alloc((size_t)(LH + 1) * LN, 0);
  }
  S->Wo = l_alloc((size_t)256 * LHN, sqrtf(6.f / (float)(LHN + 256)));
  S->mWo = l_alloc((size_t)256 * LHN, 0); S->vWo = l_alloc((size_t)256 * LHN, 0); S->gWo = l_alloc((size_t)256 * LHN, 0);
  S->p = l_alloc((size_t)(LH + 1) * 256, 0);
  S->b1t = S->b2t = 1;
  for (int i = 0; i < 256; ++i) S->tree[256 + i] = 1.f / 256;
  for (int i = 255; i >= 1; --i) S->tree[i] = S->tree[2 * i] + S->tree[2 * i + 1];
  return S;
}

/* ---------- forward: one byte ---------- */

static void lstm_forward(Lstm *S, int t) {
  int x = S->x[t];
  float hc[LHN];
  for (int l = 0; l < LL; ++l) {
    LLayer *Y = &S->L[l];
    float in[2 * LN], z[3][LN];
    memcpy(in, Y->h + (size_t)(t - 1) * LN, LN * sizeof(float));
    if (l) memcpy(in + LN, S->L[l - 1].h + (size_t)t * LN, LN * sizeof(float));
    for (int q = 0; q < 3; ++q) {
      const float *e = Y->E[q] + (size_t)x * LN, *b = Y->b[q], *w = Y->W[q];
      for (int j = 0; j < LN; ++j) z[q][j] = e[j] + b[j] + l_dot(w + (size_t)j * Y->ni, in, Y->ni);
    }
    float *f = Y->f + (size_t)t * LN, *g = Y->g + (size_t)t * LN, *o = Y->o + (size_t)t * LN;
    float *c = Y->c + (size_t)t * LN, *tc = Y->tc + (size_t)t * LN, *h = Y->h + (size_t)t * LN;
    const float *cp = Y->c + (size_t)(t - 1) * LN;
    for (int j = 0; j < LN; ++j) {
      f[j] = l_sig(z[0][j]); g[j] = l_tanh(z[1][j]); o[j] = l_sig(z[2][j]);
      c[j] = f[j] * cp[j] + (1.f - f[j]) * g[j];
      tc[j] = l_tanh(c[j]);
      h[j] = o[j] * tc[j];
    }
    memcpy(hc + l * LN, h, LN * sizeof(float));
  }
  float *p = S->p + (size_t)t * 256, mx = -1e30f, sum = 0;
  for (int k = 0; k < 256; ++k) {
    p[k] = S->bo[k] + l_dot(S->Wo + (size_t)k * LHN, hc, LHN);
    if (p[k] > mx) { mx = p[k]; S->top = k; }
  }
  for (int k = 0; k < 256; ++k) { p[k] = l_exp(p[k] - mx); sum += p[k]; }
  float inv = 1.f / sum;
  for (int k = 0; k < 256; ++k) { p[k] *= inv; S->tree[256 + k] = p[k] + 1e-6f; }
  for (int i = 255; i >= 1; --i) S->tree[i] = S->tree[2 * i] + S->tree[2 * i + 1];
}

/* ---------- backward: one stretch of LH bytes, then the weight update ---------- */

static inline float l_clip(float v) { return v < -(float)LSTM_CLIP ? -(float)LSTM_CLIP : v > (float)LSTM_CLIP ? (float)LSTM_CLIP : v; }

static void lstm_backward(Lstm *S) {
  float dhn[LL][LN], dcn[LL][LN];
  memset(dhn, 0, sizeof dhn);
  memset(dcn, 0, sizeof dcn);
  for (int t = LH; t >= 1; --t) {
    int x = S->x[t];
    float dlog[256], hc[LHN], dhc[LHN], dbelow[LN];
    memcpy(dlog, S->p + (size_t)t * 256, sizeof dlog);
    dlog[S->y[t]] -= 1.f;
    for (int l = 0; l < LL; ++l) memcpy(hc + l * LN, S->L[l].h + (size_t)t * LN, LN * sizeof(float));
    memset(dhc, 0, sizeof dhc);
    for (int k = 0; k < 256; ++k) {
      float d = dlog[k];
      S->gbo[k] += d;
      l_axpy(S->gWo + (size_t)k * LHN, hc, d, LHN);
      l_axpy(dhc, S->Wo + (size_t)k * LHN, d, LHN);
    }
    memset(dbelow, 0, sizeof dbelow);
    for (int l = LL - 1; l >= 0; --l) {
      LLayer *Y = &S->L[l];
      const float *f = Y->f + (size_t)t * LN, *g = Y->g + (size_t)t * LN, *o = Y->o + (size_t)t * LN;
      const float *tc = Y->tc + (size_t)t * LN, *cp = Y->c + (size_t)(t - 1) * LN;
      float dz[3][LN], in[2 * LN], din[2 * LN];
      for (int j = 0; j < LN; ++j) {
        float dh = l_clip(dhc[l * LN + j] + dhn[l][j] + dbelow[j]);
        float dc = l_clip(dh * o[j] * (1.f - tc[j] * tc[j]) + dcn[l][j]);
        dz[2][j] = dh * tc[j] * o[j] * (1.f - o[j]);
        dz[0][j] = dc * (cp[j] - g[j]) * f[j] * (1.f - f[j]);
        dz[1][j] = dc * (1.f - f[j]) * (1.f - g[j] * g[j]);
        dcn[l][j] = dc * f[j];
      }
      memcpy(in, Y->h + (size_t)(t - 1) * LN, LN * sizeof(float));
      if (l) memcpy(in + LN, S->L[l - 1].h + (size_t)t * LN, LN * sizeof(float));
      memset(din, 0, sizeof din);
      for (int q = 0; q < 3; ++q) {
        float *ge = Y->gE[q] + (size_t)x * LN, *gb = Y->gb[q];
        for (int j = 0; j < LN; ++j) {
          float d = dz[q][j];
          ge[j] += d; gb[j] += d;
          l_axpy(Y->gW[q] + (size_t)j * Y->ni, in, d, Y->ni);
          l_axpy(din, Y->W[q] + (size_t)j * Y->ni, d, Y->ni);
        }
      }
      memcpy(dhn[l], din, LN * sizeof(float));
      if (l) memcpy(dbelow, din + LN, LN * sizeof(float));
    }
    S->touched[x] = 1;
  }

  /* Adam, with the usual correction for its averages starting at zero */
  S->b1t *= LSTM_B1 / 100.0; S->b2t *= 0.999;
  double lr0 = LSTM_LR * 1e-5;
#if LSTM_DECAY
  lr0 /= 1.0 + (double)S->stretches / (LSTM_DECAY * 1000.0);
  if (lr0 < LSTM_LRMIN * 1e-5) lr0 = LSTM_LRMIN * 1e-5;
#endif
  float lr = (float)(lr0 * sqrt(1.0 - S->b2t) / (1.0 - S->b1t));
  S->stretches++;
  for (int l = 0; l < LL; ++l) {
    LLayer *Y = &S->L[l];
    for (int q = 0; q < 3; ++q) {
      l_adam(Y->W[q], Y->mW[q], Y->vW[q], Y->gW[q], LN * Y->ni, lr);
      l_adam(Y->b[q], Y->mb[q], Y->vb[q], Y->gb[q], LN, lr);
      /* byte columns: only those seen in this stretch move */
      for (int k = 0; k < 256; ++k)
        if (S->touched[k])
          l_adam(Y->E[q] + (size_t)k * LN, Y->mE[q] + (size_t)k * LN, Y->vE[q] + (size_t)k * LN, Y->gE[q] + (size_t)k * LN, LN, lr);
    }
  }
  memset(S->touched, 0, sizeof S->touched);
  l_adam(S->Wo, S->mWo, S->vWo, S->gWo, 256 * LHN, lr);
  l_adam(S->bo, S->mbo, S->vbo, S->gbo, 256, lr);
}

/* ---------- interface ---------- */

/* Call after every coded byte c: learns from it and predicts the next one. */
static void lstm_step(Lstm *S, int c) {
  if (S->t > 0) S->y[S->t] = (U8)c;
  if (S->t == LH) {
    lstm_backward(S);
    for (int l = 0; l < LL; ++l) {
      memcpy(S->L[l].h, S->L[l].h + (size_t)LH * LN, LN * sizeof(float));
      memcpy(S->L[l].c, S->L[l].c + (size_t)LH * LN, LN * sizeof(float));
    }
    S->t = 0;
  }
  S->t++;
  S->x[S->t] = (U8)c;
  lstm_forward(S, S->t);
}

/* P(next bit = 1) given the bits of the byte so far (c0 = those bits behind a leading 1) */
static inline float lstm_p1(const Lstm *S, U32 c0) {
  float p = S->tree[2 * c0 + 1] / S->tree[c0];
  return p < 0.0004f ? 0.0004f : p > 0.9996f ? 0.9996f : p;
}

/* the same in the mixer's units: 256 * ln(p / (1 - p)) */
static inline int lstm_stretch(const Lstm *S, U32 c0) {
  float p = lstm_p1(S, c0);
  int d = (int)(256.f * logf(p / (1.f - p)));
  return d > 2047 ? 2047 : d < -2047 ? -2047 : d;
}

#pragma GCC pop_options
