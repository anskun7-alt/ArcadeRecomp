// SPDX-License-Identifier: GPL-3.0-only
// The steps of "Clean lines", from a game's picture to one four times as large each way. Taken in twice by ag_lines_draw.h, each time
// in a namespace of its own: with 16 bytes at once, which every PC can, and with 32 for processors that have AVX2. Both draw the same.
//
// A step goes over the picture row by row, and only needs the rows of the step before down to a few below its own (its `reach`).
// So the picture is cut into pieces of a few rows, each step's a little higher than the one's before; a hand (a thread) takes a
// piece through all steps, right behind the one above it. What it needs is still at hand then, and nobody waits for long.
#ifndef AG_LINES_BYTES
#error "ag_lines_draw.h takes this file in"
#endif
namespace ag::lines { namespace AG_LINES_NAME {

class Maker {
public:
    static constexpr int kHands = 8;
    Maker() = default;
    Maker(const Maker &) = delete;
    Maker &operator=(const Maker &) = delete;
    ~Maker() { std::free(room_); }
    // `from`: w x h points of four bytes, `pitch` points from row to row; `out`: 4w x 4h. False: there is no memory for it
    bool draw(const uint32_t *from, int w, int h, int pitch, int hands, uint32_t *out)
    {
        if (!sizes(w, h)) return false;
        from_ = from; pitch_ = pitch; out_ = out;
        for (auto &a : along_) a.store(0, std::memory_order_relaxed);
        turn_.store(0, std::memory_order_relaxed);
        together(std::clamp(hands, 1, kHands), [](void *me, int k) { static_cast<Maker *>(me)->work(k); }, this);
        return true;
    }
    int tall_ = 8;   // rows of a piece

private:
    typedef int16_t V __attribute__((vector_size(AG_LINES_BYTES)));   // so many points, one colour of them
    typedef uint32_t W __attribute__((vector_size(AG_LINES_BYTES)));
    static constexpr int N = AG_LINES_BYTES / 2;
    static V load(const int16_t *p) { V v; std::memcpy(&v, p, sizeof v); return v; }
    static void store(int16_t *p, V v) { std::memcpy(p, &v, sizeof v); }
    static V least(V a, V b) { return a < b ? a : b; }
    static V most(V a, V b) { return a > b ? a : b; }
    static V size(V v) { return most(v, -v); }
    static V within(V v, V lo, V hi) { return least(most(v, lo), hi); }
    static V all(int v) { return V{} + (int16_t)v; }
#if AG_LINES_BYTES == 32
    typedef __m256i I;
    static bool none(V v) { return _mm256_testz_si256((I)v, (I)v); }
    static unsigned which(V mask) { const unsigned m = (unsigned)_mm256_movemask_epi8(_mm256_packs_epi16((I)mask, _mm256_setzero_si256())); return (m & 255) | (m >> 8 & 0xff00); }   // a bit for each point
    static V times(V v, int w) { return (V)_mm256_mulhi_epi16((I)v, _mm256_set1_epi16((int16_t)w)); }   // v * w / 65536
    static V high(V a, V b) { return (V)_mm256_mulhi_epu16((I)a, (I)b); }                               // the same of two without a sign
    static V first_half(V a, V b) { return __builtin_shuffle(a, b, V{ 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23 }); }
    static V last_half(V a, V b) { return __builtin_shuffle(a, b, V{ 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31 }); }
    static W first_half(W a, W b) { return __builtin_shuffle(a, b, W{ 0, 8, 1, 9, 2, 10, 3, 11 }); }
    static W last_half(W a, W b) { return __builtin_shuffle(a, b, W{ 4, 12, 5, 13, 6, 14, 7, 15 }); }
    static V left_of(V before, V v) { return (V)_mm256_alignr_epi8((I)v, _mm256_permute2x128_si256((I)before, (I)v, 0x21), 14); }   // each one's neighbour at the left
    static V right_of(V v, V after) { return (V)_mm256_alignr_epi8(_mm256_permute2x128_si256((I)v, (I)after, 0x21), (I)v, 2); }
    // top / (d + more), cut off, in two halves of 16 bits
    static void parts(float top, V d, int more, V &hi, V &lo)
    {
        const I zero = _mm256_setzero_si256(), v = _mm256_add_epi16((I)d, _mm256_set1_epi16((int16_t)more));
        const I a = _mm256_cvttps_epi32(_mm256_div_ps(_mm256_set1_ps(top), _mm256_cvtepi32_ps(_mm256_unpacklo_epi16(v, zero)))), b = _mm256_cvttps_epi32(_mm256_div_ps(_mm256_set1_ps(top), _mm256_cvtepi32_ps(_mm256_unpackhi_epi16(v, zero))));
        hi = (V)_mm256_packs_epi32(_mm256_srai_epi32(a, 16), _mm256_srai_epi32(b, 16));
        lo = (V)_mm256_packs_epi32(_mm256_srai_epi32(_mm256_slli_epi32(a, 16), 16), _mm256_srai_epi32(_mm256_slli_epi32(b, 16), 16));
    }
    // points of red, green, blue and how much of them counts (of 64), over what is there already
    static void lay_over(uint32_t *to, W points)
    {
        const I zero = _mm256_setzero_si256(), n = (I)points, was = _mm256_loadu_si256((const I *)to);
        auto half = [&](I a, I b) { const I much = _mm256_shufflehi_epi16(_mm256_shufflelo_epi16(a, 0xff), 0xff); return _mm256_add_epi16(b, _mm256_srai_epi16(_mm256_add_epi16(_mm256_mullo_epi16(_mm256_sub_epi16(a, b), much), _mm256_set1_epi16(32)), 6)); };
        _mm256_storeu_si256((I *)to, _mm256_or_si256(_mm256_packus_epi16(half(_mm256_unpacklo_epi8(n, zero), _mm256_unpacklo_epi8(was, zero)), half(_mm256_unpackhi_epi8(n, zero), _mm256_unpackhi_epi8(was, zero))), _mm256_set1_epi32((int)0xff000000u)));
    }
#else
    typedef __m128i I;
    static bool none(V v) { return _mm_movemask_epi8(_mm_cmpeq_epi8((I)v, _mm_setzero_si128())) == 0xffff; }
    static unsigned which(V mask) { return (unsigned)_mm_movemask_epi8(_mm_packs_epi16((I)mask, _mm_setzero_si128())) & 255; }
    static V times(V v, int w) { return (V)_mm_mulhi_epi16((I)v, _mm_set1_epi16((int16_t)w)); }
    static V high(V a, V b) { return (V)_mm_mulhi_epu16((I)a, (I)b); }
    static V first_half(V a, V b) { return (V)_mm_unpacklo_epi16((I)a, (I)b); }
    static V last_half(V a, V b) { return (V)_mm_unpackhi_epi16((I)a, (I)b); }
    static W first_half(W a, W b) { return (W)_mm_unpacklo_epi32((I)a, (I)b); }
    static W last_half(W a, W b) { return (W)_mm_unpackhi_epi32((I)a, (I)b); }
    static V left_of(V before, V v) { return (V)_mm_or_si128(_mm_slli_si128((I)v, 2), _mm_srli_si128((I)before, 14)); }
    static V right_of(V v, V after) { return (V)_mm_or_si128(_mm_srli_si128((I)v, 2), _mm_slli_si128((I)after, 14)); }
    static void parts(float top, V d, int more, V &hi, V &lo)
    {
        const I zero = _mm_setzero_si128(), v = _mm_add_epi16((I)d, _mm_set1_epi16((int16_t)more));
        const I a = _mm_cvttps_epi32(_mm_div_ps(_mm_set1_ps(top), _mm_cvtepi32_ps(_mm_unpacklo_epi16(v, zero)))), b = _mm_cvttps_epi32(_mm_div_ps(_mm_set1_ps(top), _mm_cvtepi32_ps(_mm_unpackhi_epi16(v, zero))));
        hi = (V)_mm_packs_epi32(_mm_srai_epi32(a, 16), _mm_srai_epi32(b, 16));
        lo = (V)_mm_packs_epi32(_mm_srai_epi32(_mm_slli_epi32(a, 16), 16), _mm_srai_epi32(_mm_slli_epi32(b, 16), 16));
    }
    static void lay_over(uint32_t *to, W points)
    {
        const I zero = _mm_setzero_si128(), n = (I)points, was = _mm_loadu_si128((const I *)to);
        auto half = [&](I a, I b) { const I much = _mm_shufflehi_epi16(_mm_shufflelo_epi16(a, 0xff), 0xff); return _mm_add_epi16(b, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_sub_epi16(a, b), much), _mm_set1_epi16(32)), 6)); };
        _mm_storeu_si128((I *)to, _mm_or_si128(_mm_packus_epi16(half(_mm_unpacklo_epi8(n, zero), _mm_unpacklo_epi8(was, zero)), half(_mm_unpackhi_epi8(n, zero), _mm_unpackhi_epi8(was, zero))), _mm_set1_epi32((int)0xff000000u)));
    }
#endif

    // ---- the planes: a number of 16 bits for each point, kPad more of them at each side of the picture (its outermost ones again) ----
    static constexpr int kPad = 21;
    struct Plane {
        int16_t *p = nullptr;
#ifdef AG_LINES_CHECK
        size_t n = 0;
        int16_t &operator[](size_t i) const { if (i >= n) { std::fprintf(stderr, "out of a plane: %lld of %lld\n", (long long)i, (long long)n); std::abort(); } return p[i]; }
#else
        int16_t &operator[](size_t i) const { return p[i]; }
#endif
    };
    using Colours = Plane[4];
    // how far apart two points are (0 to 4590): the same shade; nearly the same; two mixed by dots, by teeth; two very different ones, and how apart
    // apart what each of them stands for may be then
    static constexpr int kSame = 120, kNearly = 500, kMixed = 2800, kTeeth = 1000, kStrong = 2400, kWithin = 1000;
    static constexpr int kDeep = 180, kGrain = 12;   // (a fold this deep is drawn on purpose; so many points of grain of 49 are none yet)
    // a point and the one at its right, below it, right below it; the one at its right and the one below it; the second at its right, below it
    enum { BESIDE, BELOW, ACROSS, BACK, BESIDE2, BELOW2, WAYS };
    Plane raw_[3], gap_[WAYS], found_, strong_, lone_, dots_, teeth_;   // the picture (0 to 255); from here on eight times that
    Colours now_, tone_;                     // red, green, blue, light (0 to 1020); each one's part of the light (of 1024), and the light's logarithm
    Colours plain_;                          // the picture after dots, gaps and tiny spots
    Colours alike_, slope_;                  // for the four ways through a point: shades of one material (0 to 8); how much of it is a slope
    Colours next_, third_, mid_, two_, mid2_;// smoothed shades; the points in the middle of four; twice as large; the middle ones there
    Plane dark_[3], step_[3];                // for the square between four points: its darkest one, how apart to its lightest
    Plane middle_, half_, steep_, much_;     // ... the light between the two, half the step, 32768 / the step, how sharp (of 128)
    Plane grain_, rough_;                    // a point of grain (of a wall, a floor, a crowd); how much grain is around a point (0 to 16)
    Colours far_, say_, line_kind_;          // how far apart two neighbours are, for the four ways (0 to 8160); what an in-between colour says of the
                                             // borders at its right, left, below, above; a line's own point, for the four ways: 1 dark, 2 bright
    Plane soft_, kind_, ridge_, mid_held_, held_, hard_;   // softened points of a line; dark or bright line of any way, faint or clear; lines the
                                             // first way draws, and round them; points drawn along the hard edges
    Plane up_on_, flat_on_;                  // is there a border at a point's right, below it (-1 yes)
    Colours up_at_, flat_at_;                // how apart it lies beside its place, at four spots along it, of 1024 to a point
    struct Move { float x, y; };
    float *sf_ = nullptr, *su_ = nullptr; Move *mf_ = nullptr, *mu_ = nullptr;   // a border below a point (f), at its right (u): what the steps beside it make of it; its course
    int8_t (*pass_)[4] = nullptr;            // at the corner above and left of a point: from which side to which (right, down, left, up), -1 it ends
    struct Fix { uint32_t p; int16_t c[3]; };
    struct Speck { int16_t x; int8_t n, dx[3], dy[3]; int16_t c[3], around[3]; };
    Fix *fixes_ = nullptr; Speck *specks_ = nullptr; int *fix_count_ = nullptr, *speck_count_ = nullptr; uint8_t *again_ = nullptr;   // for each row
    void *room_ = nullptr;
    int w_ = 0, h_ = 0, row_ = 0, rows_ = 0, pitch_ = 0;
    const uint32_t *from_ = nullptr; uint32_t *out_ = nullptr;

    struct Cell { V v[4][3][4]; };           // eight or sixteen points: the shades inside them, at four by four places
    struct Edge { V v[3][4]; int of; };      // ... only their first or last row of places; of which row of points
    struct Hand { Plane line[3], line2[3], rough2, sums; Edge *last = nullptr, *first[2] = {}; };
    Hand hand_[kHands];

    bool sizes(int w, int h)
    {
        if (room_ && w == w_ && h == h_) return true;
        std::free(room_); room_ = nullptr; w_ = w; h_ = h; row_ = (w + 2 * kPad + 15) & ~15; rows_ = h + 2 * kPad;
        const size_t points = (size_t)row_ * (size_t)rows_ + 64, wide = 2 * (size_t)row_ + 64, blocks = (size_t)row_ / N + 3;
        unsigned char *base = nullptr;
        for (int round = 0; round < 2; round++) {   // (first how much, then where)
            size_t used = 0; int many = 0;
            auto take = [&](size_t bytes) { unsigned char *p = base + used; used += ((bytes + 63) & ~(size_t)63) + 64 * (size_t)(1 + many++ * 11 % 61); return base ? p : nullptr; };   // (no two at the same place in a page)
            auto plane = [&](Plane &p, size_t n) {
                p.p = reinterpret_cast<int16_t *>(take(2 * n));
#ifdef AG_LINES_CHECK
                p.n = n;
#endif
            };
            for (Plane *p : { &found_, &strong_, &lone_, &dots_, &teeth_, &middle_, &half_, &steep_, &much_, &grain_, &rough_, &soft_, &kind_, &ridge_, &mid_held_, &held_, &hard_, &up_on_, &flat_on_ }) plane(*p, points);
            for (auto *g : { &raw_, &dark_, &step_ }) for (Plane &p : *g) plane(p, points);
            for (Plane &p : gap_) plane(p, points);
            for (auto *g : { &now_, &tone_, &plain_, &alike_, &slope_, &next_, &third_, &mid_, &far_, &say_, &line_kind_, &up_at_, &flat_at_ }) for (Plane &p : *g) plane(p, points);
            for (auto *g : { &two_, &mid2_ }) for (Plane &p : *g) plane(p, 4 * points);
            sf_ = reinterpret_cast<float *>(take(4 * points)); su_ = reinterpret_cast<float *>(take(4 * points));
            mf_ = reinterpret_cast<Move *>(take(8 * points)); mu_ = reinterpret_cast<Move *>(take(8 * points));
            pass_ = reinterpret_cast<int8_t (*)[4]>(take(4 * points));
            fixes_ = reinterpret_cast<Fix *>(take(sizeof(Fix) * points)); specks_ = reinterpret_cast<Speck *>(take(sizeof(Speck) * points));
            fix_count_ = reinterpret_cast<int *>(take(4 * (size_t)rows_)); speck_count_ = reinterpret_cast<int *>(take(4 * (size_t)rows_)); again_ = take((size_t)rows_);
            for (Hand &m : hand_) {
                for (int c = 0; c < 3; c++) { plane(m.line[c], wide); plane(m.line2[c], wide); }
                plane(m.rough2, wide); plane(m.sums, wide);
                m.last = reinterpret_cast<Edge *>(take(sizeof(Edge) * blocks)); for (Edge *&e : m.first) e = reinterpret_cast<Edge *>(take(sizeof(Edge) * blocks));
            }
            if (round == 0) {
                room_ = std::calloc(used + 64, 1); if (!room_) { w_ = 0; return false; }
                base = reinterpret_cast<unsigned char *>(((uintptr_t)room_ + 63) & ~(uintptr_t)63);
            }
        }
        std::memset(pass_, -1, 4 * points);
        return true;
    }
    size_t at(int x, int j) const { return (size_t)j * (size_t)row_ + (size_t)(x + kPad); }

    // ---- who does what ----
    static constexpr int kPieces = 160;
    std::atomic<int> along_[kPieces] = {}, turn_{0};   // how many steps are done, in each piece and all above it; the next piece

    void work(int hand)
    {
        Hand &me = hand_[hand]; for (int b = 0; b < row_ / N + 3; b++) me.last[b].of = me.first[0][b].of = me.first[1][b].of = -9;
        const int tall = std::max(tall_, (rows_ + kReach + kPieces - 1) / kPieces), pieces = (rows_ + kReach + tall - 1) / tall;
        for (int k; (k = turn_.fetch_add(1, std::memory_order_relaxed)) < pieces;) piece(me, k, k * tall, k + 1 < pieces ? (k + 1) * tall : 1 << 20);
    }
    void wait(int k, int steps) const
    {
        for (int n = 0; along_[k].load(std::memory_order_acquire) < steps; n++) { if (n < 2000) _mm_pause(); else std::this_thread::yield(); }
    }
    static constexpr int kReach = 80;   // (all together)
    void piece(Hand &me, int k, int low, int up)
    {
        const int rows = rows_, top = kPad, end = kPad + h_; int step = 0;
        auto each = [&](int from, int to, int reach, auto f, int behind = 0) {   // `reach`: so many rows below its own of what is done before
            low -= reach; up -= reach; if (k) wait(k - 1, step + behind);
            along_[k].store(step, std::memory_order_release);   // (only now: the steps before are done here, and in all pieces above)
            for (int j = std::max(from, low), e = std::min(to, up); j < e; j++) f(j);
            step++;
        };
        each(0, rows, 0, [&](int j) { take_row(j); });
        // the dots
        each(0, rows - 2, 2, [&](int j) { measure(j); });
        each(2, rows - 2, 0, [&](int j) { find_dots(j); });
        each(3, rows - 3, 1, [&](int j) { keep_dots(j); });
        each(4, rows - 4, 1, [&](int j) { mix_dots(j); tones(j); });
        // a line's gaps, and the tiny spots
        each(6, rows - 6, 1, [&](int j) { find_bridges(j); });
        each(6, rows - 6, 1, [&](int j) { build_bridges(j); });
        each(6, rows - 6, 2, [&](int j) { find_specks(j); });
        each(6, rows - 6, 3, [&](int j) { take_specks(j); }, 1);
        each(4, rows - 4, 1, [&](int j) { if (again_[j]) tones(j); const size_t n = (size_t)j * (size_t)row_; for (int c = 0; c < 4; c++) std::memcpy(&plain_[c][n], &now_[c][n], (size_t)row_ * 2); });
        // the slopes
        each(5, rows - 5, 1, [&](int j) { look_alike(j); });
        each(9, rows - 9, 4, [&](int j) { find_slopes(j, true); });
        each(12, rows - 12, 3, [&](int j) { find_grain(me, j); });
        each(13, rows - 13, 0, [&](int j) { smooth(j, plain_, next_); });
        each(14, rows - 14, 1, [&](int j) { smooth(j, next_, third_); });
        each(15, rows - 15, 1, [&](int j) { smooth(j, third_, now_); tones(j); });
        // twice as large, and once more, straight into the picture
        each(top, end, 1, [&](int j) { squares(j); });
        each(top - 4, end + 3, 1, [&](int j) { middles(j); });
        each(top - 2, end + 2, 1, [&](int j) { twice(me, j); });
        each(top - 1, end + 1, 1, [&](int j) { middles2(me, 2 * j); middles2(me, 2 * j + 1); });
        each(top, end, 1, [&](int j) { four_times(me, 2 * j); four_times(me, 2 * j + 1); });
        // hard edges once more, along their course
        each(4, rows - 4, 0, [&](int j) { distances(j, plain_, true); });
        each(4, rows - 4, 0, [&](int j) { sides(j, j >= 13 && j < rows - 13); tones(j); });
        each(5, rows - 5, 1, [&](int j) { look_alike(j); distances(j, now_, false); });
        each(9, rows - 9, 4, [&](int j) { find_slopes(j, false); borders(j); lines(j); });
        each(13, rows - 13, 0, [&](int j) { smooth(j, now_, next_); });
        each(14, rows - 14, 1, [&](int j) { smooth(j, next_, third_); });
        each(15, rows - 15, 1, [&](int j) { smooth(j, third_, next_); });
        each(12, rows - 12, 0, [&](int j) { run_on(j); hold(j); });
        each(13, rows - 13, 1, [&](int j) { hold_round(j); });
        each(14, rows - 14, 0, [&](int j) { harden(j); });
        each(top - 9, end + 10, 0, [&](int j) { corners(j); });
        each(top - 8, end + 9, 25, [&](int j) { slants(j); });
        each(top - 2, end + 2, 8, [&](int j) { courses(me, j); });
        each(top - 1, end + 1, 1, [&](int j) { ends(me, j); });
        each(top, end, 0, [&](int j) { paint(me, j); });
        each(top, end, 2, [&](int j) { specks_back(j); });
        along_[k].store(step, std::memory_order_release);
    }

    // ---- the picture ----
    void take_row(int j)
    {
        const uint32_t *in = from_ + (size_t)std::clamp(j - kPad, 0, h_ - 1) * (size_t)pitch_;
        int16_t *r = &raw_[0][at(0, j)], *g = &raw_[1][at(0, j)], *b = &raw_[2][at(0, j)];
        for (int x = 0; x < w_; x++) { r[x] = (int16_t)(in[x] & 255); g[x] = (int16_t)(in[x] >> 8 & 255); b[x] = (int16_t)(in[x] >> 16 & 255); }
        for (int16_t *c : { r, g, b }) { for (int i = 1; i <= kPad; i++) c[-i] = c[0]; for (int i = w_; i < row_ - kPad; i++) c[i] = c[w_ - 1]; }
    }
    void measure(int j)
    {
        const int from[WAYS] = { 0, 0, 0, 1, 0, 0 }, to[WAYS] = { 1, row_, row_ + 1, row_, 2, 2 * row_ };
        const size_t n = (size_t)j * (size_t)row_;
        for (size_t k = 0; k < WAYS; k++)
            for (int x = 0; x < row_; x += N) {
                const size_t p = n + (size_t)(x + from[k]), q = n + (size_t)(x + to[k]);
                const V r = load(&raw_[0][p]) - load(&raw_[0][q]), g = load(&raw_[1][p]) - load(&raw_[1][q]), b = load(&raw_[2][p]) - load(&raw_[2][q]);
                store(&gap_[k][n + (size_t)x], 4 * size(r + 2 * g + b) + size(r - g) + size(b - g));
            }
    }
    // Two colours by turns, dot by dot: the four beside a point are alike, and the four across are as the point itself. One of
    // the two may be a picture of its own (what is seen through the dots of a bar)
    void find_dots(int j)
    {
        const int16_t *side = gap_[BESIDE].p, *down = gap_[BELOW].p, *m = gap_[ACROSS].p, *a = gap_[BACK].p, *side2 = gap_[BESIDE2].p, *down2 = gap_[BELOW2].p;
        for (int x = 0; x < row_; x += N) {
            const size_t n = (size_t)j * (size_t)row_ + (size_t)x, s = (size_t)row_;
            const V b1 = load(a + n - s - 1), b2 = load(m + n - s), b3 = load(m + n - 1), b4 = load(a + n);
            const V c1 = load(m + n - s - 1), c2 = load(a + n - s), c3 = load(a + n - 1), c4 = load(m + n);
            auto beside = [&](int16_t t) { return (V)(b1 < t) & (V)(b2 < t) & (V)(b3 < t) & (V)(b4 < t); };
            auto across = [&](int16_t t) { return (V)((V)(c1 < t) + (V)(c2 < t) + (V)(c3 < t) + (V)(c4 < t) <= -3); };
            const V step = load(down + n - s);
            const V found = ((beside(kSame) & across(kNearly)) | (beside(kNearly) & across(kSame))) & (V)(step >= kSame);
            // ... or by turns along the edge between the two, like the teeth of a comb: 1 a row of them, 2 a column
            const V r = load(side + n), d = load(down + n), l = load(side + n - 1), like_l = (V)(l < kSame), like_r = (V)(r < kSame), like_u = (V)(step < kSame), like_d = (V)(d < kSame);
            store(&lone_[n], (V)(c1 < kSame) & (V)(c2 < kSame) & (V)(c3 < kSame) & (V)(c4 < kSame) & ~(like_l | like_r | like_u | like_d));
            store(&strong_[n], found | (beside(kWithin) & across(kWithin) & (V)(step >= kStrong)));
            store(&found_[n], found & (V)(step < kMixed));
            const V rd = (V)(load(a + n) < kSame), ru = (V)(load(m + n - s) < kSame), ld = (V)(load(m + n - 1) < kSame);
            const V row = (V)(load(side2 + n - 1) < kSame) & ((V)(load(side2 + n - 2) < kSame) | (V)(load(side2 + n) < kSame)) & (V)(r >= kSame) & (V)(r < kTeeth) & ((like_u & rd) | (like_d & ru));
            const V column = (V)(load(down2 + n - s) < kSame) & ((V)(load(down2 + n - 2 * s) < kSame) | (V)(load(down2 + n) < kSame)) & (V)(d >= kSame) & (V)(d < kTeeth) & ((like_l & rd) | (like_r & ld));
            store(&teeth_[n], (row & 1) | (column & ~row & 2));
        }
    }
    // One alone is none of them: the middle of a letter's x. Two very different colours (a dark box one sees through) only where there are many.
    // And a point like its four neighbours across and unlike the four beside it, and three of those four again; or the other colour between them
    void keep_dots(int j)
    {
        const size_t s = (size_t)row_;
        for (int x = 0; x < row_; x += N) {
            const size_t n = (size_t)j * s + (size_t)x; const int16_t *f = &found_[n], *q = &strong_[n], *o = &lone_[n];
            const V around = load(f - s - 1) | load(f - s) | load(f - s + 1) | load(f - 1) | load(f + 1) | load(f + s - 1) | load(f + s) | load(f + s + 1);
            const V many = load(q - s - 1) + load(q - s) + load(q - s + 1) + load(q - 1) + load(q + 1) + load(q + s - 1) + load(q + s) + load(q + s + 1);
            const V cross = load(o - s - 1) + load(o - s + 1) + load(o + s - 1) + load(o + s + 1), next = load(o - s) + load(o - 1) + load(o + 1) + load(o + s);
            store(&dots_[n], (load(f) & around) | (load(q) & (V)(many <= -4)) | (load(o) & (V)(cross <= -2)) | (V)(next <= -3));
        }
    }
    // Such dots become the colour between the two
    void mix_dots(int j)
    {
        const int16_t *dots = dots_.p; const size_t s = (size_t)row_;
        for (int x = 0; x < row_; x += N) {
            const size_t n = (size_t)j * s + (size_t)x;
            const V here = load(dots + n), dl = load(dots + n - 1), dr = load(dots + n + 1), du = load(dots + n - s), dd = load(dots + n + s);
            const V nowhere = ~(here | dl | dr | du | dd), teeth = load(&teeth_[n]);
            const V up = ~here & du & ~(dl | dr), left = ~here & dl, right = (~here & ~dl & dr) | (nowhere & (V)(teeth == 1)), below = (dd & ~(here | dl | dr | du)) | (nowhere & (V)(teeth == 2));
            for (int c = 0; c < 3; c++) {
                const int16_t *q = &raw_[c][n];
                const V p = load(q), L = load(q - 1) - p, R = load(q + 1) - p, U = load(q - s) - p, D = load(q + s) - p;
                store(&now_[c][n], 8 * p + ((L + R + U + D) & here) + 4 * ((U & up) + (L & left) + (R & right) + (D & below)));
            }
        }
    }
    void tones(int j)
    {
        static const std::array<int16_t, 1024> logs = [] { std::array<int16_t, 1024> t{}; for (size_t i = 0; i < t.size(); i++) t[i] = (int16_t)std::lround(128 * std::log2((double)i + 40)); return t; }();
        const int16_t *lg = logs.data();
        for (int x = 0; x < row_; x += N) {
            const size_t p = (size_t)j * (size_t)row_ + (size_t)x;
            const V r = load(&now_[0][p]), g = load(&now_[1][p]), b = load(&now_[2][p]), l = within((r + 2 * g + b + 4) >> 3, all(0), all(1020));
            V hi, lo; parts(8388608.f, l, 40, hi, lo);
            auto part = [&](V c) { c += 80; return c * hi + high(c, lo); };
            int16_t *light = &now_[3][p], *to = &tone_[3][p]; store(light, l); store(&tone_[0][p], part(r)); store(&tone_[1][p], part(g)); store(&tone_[2][p], part(b));
            for (int i = 0; i < N; i++) to[i] = lg[light[i]];
        }
    }
    static void lights(Colours &c, size_t n, int count)
    {
        for (int x = 0; x < count; x += N) { const size_t p = n + (size_t)x; store(&c[3][p], within((load(&c[0][p]) + 2 * load(&c[1][p]) + load(&c[2][p]) + 4) >> 3, all(0), all(1020))); }
    }

    // ---- a line whose two ends touch one paler point between them, and nowhere else, goes on through it: that point takes most of the line's shade ----
    static constexpr int kPale = 90, kOneColour = 600;
    static int gap1(const Colours &c, size_t p, size_t q) { return std::abs(c[0][p] - c[0][q]) + 2 * std::abs(c[1][p] - c[1][q]) + std::abs(c[2][p] - c[2][q]); }
    // which of the eight around a point may be the ends of such a line: two or three of them, in two pieces, on opposite sides
    static const std::array<uint8_t, 256> &two_ends()
    {
        static const std::array<uint8_t, 256> all = [] {
            std::array<uint8_t, 256> t{};
            for (int m = 0; m < 256; m++) {
                int is[8], many = 0, n = 0, apart = 0; for (int k = 0; k < 8; k++) { is[k] = m >> k & 1 ? k : -1; n += m >> k & 1; }
                for (int turn = 0; turn < 8; turn++) for (int a = 0; a < 8; a++) for (int d = 1; d < 3; d++) {
                    const int b = (a + d) & 7; if (is[a] < 0 || is[b] < 0 || (d == 2 && (a & 1))) continue;   // (next to each other, or two of the straight ones)
                    is[a] = is[b] = std::min(is[a], is[b]);
                }
                for (int k = 0; k < 8; k++) many += is[k] == k;
                for (int a = 0; a < 8; a++) for (int b = a + 1; b < 8; b++) if (m >> a & m >> b & 1) apart = std::max(apart, std::min(b - a, 8 - b + a));
                t[(size_t)m] = (n == 2 || n == 3) && many == 2 && apart >= 3;
            }
            return t;
        }();
        return all;
    }
    void find_bridges(int j)
    {
        const std::array<uint8_t, 256> &ends = two_ends();
        const ptrdiff_t s = row_, ring[8] = { -s, 1 - s, 1, s + 1, s, s - 1, -1, -s - 1 }; Fix *to = fixes_ + (size_t)j * (size_t)row_; int count = 0; again_[j] = 0;
        for (int x = -8; x < w_ + 8; x += N) {
            const size_t p = at(x, j); const V me = load(&now_[3][p]); V l[8], lo = me, hi = me;
            for (int k = 0; k < 8; k++) { l[k] = load(&now_[3][(size_t)((ptrdiff_t)p + ring[k])]); lo = least(lo, l[k]); hi = most(hi, l[k]); }
            for (int side = 0; side < 2; side++) {
                const V end = side ? hi : lo, off = side ? hi - me : me - lo, apart = (V)(off >= kPale); if (none(apart)) continue;
                V set{}; for (int k = 0; k < 8; k++) set |= (V)(3 * (side ? end - l[k] : l[k] - end) <= off) & (int16_t)(1 << k);
                for (unsigned m = which(apart); m; m &= m - 1) { const int i = __builtin_ctz(m), of = set[i]; if (ends[(size_t)of] && x + i < w_ + 8) count = bridge(p + (size_t)i, side, of, ring, to, count); }
            }
        }
        fix_count_[j] = count;
    }
    int bridge(size_t p, int side, int set, const ptrdiff_t *ring, Fix *to, int count) const
    {
        size_t q[8]; const int me = now_[3][p]; int end = me, n = 0, rest = 0, line = 0, like = 0, first = -1;
        for (int k = 0; k < 8; k++) { q[k] = (size_t)((ptrdiff_t)p + ring[k]); const int l = now_[3][q[k]]; end = side ? std::max(end, l) : std::min(end, l); if (set >> k & 1) { n++; line += l; } else rest += l; }
        line /= n; rest /= 8 - n; if ((side ? line - rest : rest - line) < std::abs(me - end) * 4 / 3) return count;   // (it is as pale as what is around the line)
        for (int k = 0; k < 8; k++) like += gap1(now_, p, q[k]) < 224;
        if (like > 1 || (count && to[count - 1].p == p)) return count;
        for (int k = 0; k < 8; k++) if (set >> k & 1) { if (first < 0) first = k; else if (gap1(now_, q[first], q[k]) > kOneColour) return count; }   // (the two ends are of one colour)
        Fix &f = to[count]; f.p = (uint32_t)p;
        for (int c = 0; c < 3; c++) { int sum = 0; for (int k = 0; k < 8; k++) if (set >> k & 1) sum += now_[c][q[k]]; f.c[c] = (int16_t)((now_[c][p] * 3 + sum / n * 5) / 8); }
        return count + 1;
    }
    void build_bridges(int j)
    {
        const Fix *f = fixes_ + (size_t)j * (size_t)row_; const int n = fix_count_[j]; if (!n) return;
        for (int i = 0; i < n; i++) for (int c = 0; c < 3; c++) now_[c][f[i].p] = f[i].c[c];
        tones(j);
    }

    // ---- tiny spots: one to three points with one shade all round them (a rivet, a star, a speck on a wall). Nothing says which way they
    // go on, so every rule for lines makes a hook or a dash of them. They are put aside, and drawn last as small round spots ----
    static constexpr int kStands = 190, kFaint = 100;
    void find_specks(int j)
    {
        const ptrdiff_t s = row_; speck_count_[j] = 0;
        for (int x = 0; x < w_; x += N) {
            const size_t p = at(x, j); const int16_t *q = &now_[3][p]; const V me = load(q); V low = all(2000), high_{};
            for (ptrdiff_t y = -2; y <= 2; y++) for (ptrdiff_t z = -2; z <= 2; z += (y == -2 || y == 2) ? 1 : 4) { const V l = load(q + y * s + z); low = least(low, l); high_ = most(high_, l); }
            // (clearly darker or brighter than all of it; in the dark half as light says as much. Between two materials it is a piece of the line between them)
            const V u = low - me, d = me - high_, dark = (V)(u > kStands) | ((V)(u > kFaint) & (V)(2 * me < low)), bright = (V)(d > kStands) | ((V)(d > kFaint) & (V)(me > 2 * high_));
            const V spread = high_ - low, on = (dark & (V)(spread <= 3 * u)) | (bright & (V)(spread <= 3 * d));
            for (unsigned m = which(on), dm = which(dark); m; m &= m - 1) { const int i = __builtin_ctz(m); if (x + i < w_) speck(x + i, j, dm >> i & 1, low[i], high_[i]); }
        }
    }
    void speck(int x, int j, bool dark, int low, int high_)
    {
        const size_t p = at(x, j); const ptrdiff_t s = row_; const int me = now_[3][p], stands = std::min((int)kStands, dark ? low - me : me - high_);
        Speck q{ (int16_t)x, 0, {}, {}, {}, {} }; int mean[3] = {}, rest = 0, lo = 1 << 20, hi = 0;
        for (int y = -1; y <= 1; y++) for (int z = -1; z <= 1; z++) {
            const size_t o = (size_t)((ptrdiff_t)p + y * s + z); const int l = now_[3][o];
            if (std::abs(l - me) < stands / 2) { if (q.n == 3) return; q.dx[q.n] = (int8_t)z; q.dy[q.n++] = (int8_t)y; continue; }
            for (int c = 0; c < 3; c++) mean[c] += now_[c][o];
            rest++; lo = std::min(lo, l); hi = std::max(hi, l);
        }
        if (rest < 6 || (dark ? lo < me + stands * 3 / 4 : hi > me - stands * 3 / 4)) return;
        for (int c = 0; c < 3; c++) { q.c[c] = now_[c][p]; q.around[c] = (int16_t)(mean[c] / rest); }
        specks_[(size_t)j * (size_t)row_ + (size_t)speck_count_[j]++] = q;
    }
    void take_specks(int j)
    {
        Speck *of = specks_ + (size_t)j * (size_t)row_; int kept = 0;
        for (int i = 0, n = speck_count_[j]; i < n; i++) {
            const Speck q = of[i]; const size_t p = at(q.x, j); if (now_[0][p] != q.c[0] || now_[1][p] != q.c[1] || now_[2][p] != q.c[2]) continue;   // (the other half of one taken already)
            for (int k = 0; k < q.n; k++) { again_[j + q.dy[k]] = 1; for (int c = 0; c < 3; c++) now_[c][(size_t)((ptrdiff_t)p + q.dy[k] * row_ + q.dx[k])] = q.around[c]; }
            of[kept++] = q;
        }
        speck_count_[j] = kept;
    }
    void specks_back(int j)
    {
        const Speck *of = specks_ + (size_t)j * (size_t)row_;
        for (int i = 0, n = speck_count_[j]; i < n; i++) { const Speck &q = of[i]; for (int y = -8; y < 12; y++) for (int z = -8; z < 12; z++) {
            const int row = 4 * (j - kPad) + y, col = 4 * q.x + z;
            if (row < 0 || row >= 4 * h_ || col < 0 || col >= 4 * w_) continue;
            const float px = ((float)z + .5f) / 4 - .5f, py = ((float)y + .5f) / 4 - .5f; float d = 9;
            for (int a = 0; a < q.n; a++) for (int b = a; b < q.n; b++) {   // (points that touch: a short rounded piece)
                const float ax = (float)q.dx[a], ay = (float)q.dy[a], bx = (float)q.dx[b] - ax, by = (float)q.dy[b] - ay, len = bx * bx + by * by;
                if (len > 2.1f) continue;
                const float along = len > 0 ? std::clamp(((px - ax) * bx + (py - ay) * by) / len, 0.f, 1.f) : 0.f, ex = px - ax - along * bx, ey = py - ay - along * by;
                d = std::min(d, std::sqrt(ex * ex + ey * ey));
            }
            const float cover = std::clamp((.52f - d) / .3f + .5f, 0.f, 1.f);
            if (cover <= 0) continue;
            uint32_t &there = out_[(size_t)row * 4 * (size_t)w_ + (size_t)col]; uint32_t v = 0xff000000u;
            for (int c = 0; c < 3; c++) v |= (uint32_t)std::clamp((int)((float)(there >> (8 * c) & 255) * (1 - cover) + (float)q.c[c] / 8 * cover + .5f), 0, 255) << (8 * c);
            there = v;
        } }
    }

    // ---- the slopes ----
    // Two shades of one material: 8 surely, 0 not. Its colour is the same, and the one is not more than twice as light as the other
    static V same(const V *p, const V *q)
    {
        const V hue = size(p[0] - q[0]) + 2 * size(p[1] - q[1]) + size(p[2] - q[2]), light = size(p[3] - q[3]);
        const V a = least((most(246 - hue, all(0)) * 25) >> 8, all(8)), b = least((most(128 - light, all(0)) * 43) >> 8, all(8));
        return (a * b) >> 3;
    }
    std::array<ptrdiff_t, 4> ways() const { return { 1, row_, row_ + 1, 1 - (ptrdiff_t)row_ }; }
    void look_alike(int j)
    {
        const auto way = ways();
        for (int x = 0; x < row_; x += N) {
            const ptrdiff_t n = (ptrdiff_t)j * row_ + x;
            const V p[4] = { load(&tone_[0][(size_t)n]), load(&tone_[1][(size_t)n]), load(&tone_[2][(size_t)n]), load(&tone_[3][(size_t)n]) };
            for (size_t k = 0; k < 4; k++) {
                const size_t o = (size_t)(n + way[k]);
                const V q[4] = { load(&tone_[0][o]), load(&tone_[1][o]), load(&tone_[2][o]), load(&tone_[3][o]) };
                store(&alike_[k][(size_t)n], same(p, q));
            }
        }
    }
    // Not where it is darker or lighter than at both sides: a fold, a line. And only between bands of shade: the border of a
    // wide even area (a frame, a wall, a drawn face) is one step, and stays one
    void find_slopes(int j, bool grain)
    {
        const auto way = ways();
        for (int x = 0; x < row_; x += N) {
            const ptrdiff_t n = (ptrdiff_t)j * row_ + x;
            const int16_t *l = &now_[3][(size_t)n];
            const V here = load(l);
            V folds{}, deep{};
            for (size_t k = 0; k < 4; k++) {
                const ptrdiff_t o = way[k];
                // (the first other shade in that direction: beside the point or one further, and as apart as a band of shade is wide)
                auto next = [&](ptrdiff_t by, int from, int to, V so) { for (int i = to; i >= from; i--) { const V a = load(l + i * by) - here; so = (V)(size(a) >= 12) ? a : so; } return so; };
                const V back = next(-o, 1, 2, V{}), on = next(o, 1, 2, V{});
                const V fold = ((V)(back > 0) & (V)(on > 0)) | ((V)(back < 0) & (V)(on < 0));
                const int wide = k < 2 ? 5 : 3;
                const V band = ((V)(back != 0) | (V)(next(-o, 3, wide, V{}) != 0)) & ((V)(on != 0) | (V)(next(o, 3, wide, V{}) != 0));
                store(&slope_[k][(size_t)n], least(load(&alike_[k][(size_t)n]), load(&alike_[k][(size_t)(n - o)])) & band & ~fold);
                folds -= fold; deep = most(deep, least(size(back), size(on)) & fold);
            }
            if (grain) store(&grain_[(size_t)n], ((V)(folds >= 2) & (V)(deep < kDeep) & 1) - ((V)(deep >= kDeep) & 1));
        }
    }
    // Where it goes up and down everywhere, a little, there is no shape to be drawn: that is grain, and stays as it is
    void find_grain(Hand &me, int j)
    {
        const ptrdiff_t s = row_; int16_t *sums = &me.sums[8];
        for (int x = -3; x < row_ + 3; x += N) { const int16_t *g = &grain_[(size_t)((ptrdiff_t)j * s + x)]; store(sums + x, load(g - 3 * s) + load(g - 2 * s) + load(g - s) + load(g) + load(g + s) + load(g + 2 * s) + load(g + 3 * s)); }
        for (int x = 0; x < row_; x += N) {
            const int16_t *g = sums + x; const V sum = load(g - 3) + load(g - 2) + load(g - 1) + load(g) + load(g + 1) + load(g + 2) + load(g + 3);
            store(&rough_[(size_t)j * (size_t)s + (size_t)x], within(((sum - kGrain) * 3) >> 1, all(0), all(16)));
        }
    }
    void smooth(int j, const Colours &from, Colours &to)
    {
        const auto way = ways();
        for (int x = 0; x < row_; x += N) {
            const size_t n = (size_t)j * (size_t)row_ + (size_t)x;
            const V plain = 16 - load(&rough_[n]);
            const V k0 = (load(&slope_[0][n]) * plain) >> 4, k1 = (load(&slope_[1][n]) * plain) >> 4, k2 = (load(&slope_[2][n]) * plain) >> 4, k3 = (load(&slope_[3][n]) * plain) >> 4;
            for (int c = 0; c < 3; c++) {
                const int16_t *q = &from[c][n];
                const V p = load(q);
                auto both = [&](ptrdiff_t o) { return load(q - o) + load(q + o) - 2 * p; };
                const V sum = ((both(way[0]) * k0 + 2) >> 2) + ((both(way[1]) * k1 + 2) >> 2) + ((both(way[2]) * k2 + 4) >> 3) + ((both(way[3]) * k3 + 4) >> 3);
                store(&to[c][n], within(p + ((sum + 8) >> 4), all(0), all(2040)));
            }
        }
    }

    // ---- twice as large, two times: each new point along the edge there ----
    // The sixteen points around a new one: on the known points, or on those in the middle of four of them
    struct Spot { bool mid; int8_t x, y; };
    enum Place { MIDDLE, SIDE, BELOW_IT };
    static constexpr Spot kSpots[3][16] = {
        { { 0, -1, -1 }, { 0, 0, -1 }, { 0, 1, -1 }, { 0, 2, -1 }, { 0, -1, 0 }, { 0, 0, 0 }, { 0, 1, 0 }, { 0, 2, 0 }, { 0, -1, 1 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 2, 1 }, { 0, -1, 2 }, { 0, 0, 2 }, { 0, 1, 2 }, { 0, 2, 2 } },
        { { 0, -1, 0 }, { 1, -1, -1 }, { 0, 0, -1 }, { 1, 0, -2 }, { 1, -1, 0 }, { 0, 0, 0 }, { 1, 0, -1 }, { 0, 1, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1, 1, -1 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 0 }, { 0, 2, 0 } },
        { { 1, -2, 0 }, { 0, -1, 0 }, { 1, -1, -1 }, { 0, 0, -1 }, { 0, -1, 1 }, { 1, -1, 0 }, { 0, 0, 0 }, { 1, 0, -1 }, { 1, -1, 1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 2 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 0 } },
    };
    // New points, `count` of them in a row from place n on: along the edge between the four around each, a little of both ways where there is none.
    // The last time straight between two points: most points are made then, and the first time has made them smooth
    template <Place P, bool Last = false> static void between(const Colours &known, const Colours &mid, ptrdiff_t row, size_t n, int count, const int16_t *rough, int16_t *const to[3])
    {
        const int16_t *from[4][16];
        for (int c = 0; c < 4; c++) for (int i = 0; i < 16; i++) from[c][i] = (kSpots[P][i].mid ? mid : known)[c].p + (ptrdiff_t)n + kSpots[P][i].x + kSpots[P][i].y * row;
        for (int x = 0; x < count; x += N) {
            V l[16];
            for (int i = 0; i < 16; i++) l[i] = load(from[3][i] + x);
            auto d = [&](int a, int b) { return size(l[a] - l[b]); };
            V one = 2 * (d(2, 5) + d(5, 8) + d(7, 10) + d(10, 13)), two = 2 * (d(1, 6) + d(6, 11) + d(4, 9) + d(9, 14));
            if constexpr (P == MIDDLE && !Last) {
                one += d(3, 6) + d(9, 12) - d(3, 9) - d(6, 12) + 4 * d(6, 9) - d(2, 8) - d(7, 13) + d(1, 4) + d(11, 14);
                two += d(0, 5) + d(10, 15) - d(0, 10) - d(5, 15) + 4 * d(5, 10) - d(4, 14) - d(1, 11) + d(2, 7) + d(8, 13);
            }
            const V part = ((within(one - two, all(-60), all(60)) * (16 - load(rough + x)) * 17 + 1024) >> 11) + 8;
            for (int c = 0; c < 3; c++) {
                const V a = load(from[c][5] + x), b = load(from[c][6] + x), e = load(from[c][9] + x), f = load(from[c][10] + x);
                if constexpr (Last) {
                    const V up = b + e, down = a + f;
                    store(to[c] + x, (up + (((((down - up) >> 1) * part + 4) >> 3)) + 1) >> 1);
                } else {
                    const V up = within((5 * (b + e) - load(from[c][3] + x) - load(from[c][12] + x) + 4) >> 3, all(0), all(2040));
                    const V down = within((5 * (a + f) - load(from[c][0] + x) - load(from[c][15] + x) + 4) >> 3, all(0), all(2040));
                    store(to[c] + x, within(up + (((down - up) * part + 8) >> 4), least(least(a, b), least(e, f)), most(most(a, b), most(e, f))));
                }
            }
        }
    }
    static void by_turns(const int16_t *a, const int16_t *b, int16_t *to, int count)
    {
        for (int x = 0; x < count; x += N) { const V p = load(a + x), q = load(b + x); store(to + 2 * x, first_half(p, q)); store(to + 2 * x + N, last_half(p, q)); }
    }
    void middles(int j)
    {
        const size_t a = at(-8, j); int16_t *to[3] = { &mid_[0][a], &mid_[1][a], &mid_[2][a] };
        between<MIDDLE>(now_, now_, row_, a, w_ + 16, &rough_[a], to); lights(mid_, a, w_ + 16);
    }
    void twice(Hand &me, int j)
    {
        const size_t row2 = 2 * (size_t)row_, a = at(-8, j), a2 = (size_t)(2 * j) * row2 + 2 * (size_t)(kPad - 8);
        int16_t *side[3] = { me.line[0].p, me.line[1].p, me.line[2].p }, *below[3] = { me.line2[0].p, me.line2[1].p, me.line2[2].p };
        between<SIDE>(now_, mid_, row_, a, w_ + 16, &rough_[a], side); between<BELOW_IT>(now_, mid_, row_, a, w_ + 16, &rough_[a], below);
        for (int c = 0; c < 3; c++) { by_turns(&now_[c][a], side[c], &two_[c][a2], w_ + 16); by_turns(below[c], &mid_[c][a], &two_[c][a2 + row2], w_ + 16); }
        lights(two_, a2, 2 * w_ + 32); lights(two_, a2 + row2, 2 * w_ + 32);
    }
    void middles2(Hand &me, int j)
    {
        by_turns(&rough_[at(-4, j / 2)], &rough_[at(-4, j / 2)], me.rough2.p, w_ + 8);
        const size_t row2 = 2 * (size_t)row_, a = (size_t)j * row2 + 2 * (size_t)kPad - 8; int16_t *to[3] = { &mid2_[0][a], &mid2_[1][a], &mid2_[2][a] };
        between<MIDDLE, true>(two_, two_, (ptrdiff_t)row2, a, 2 * w_ + 16, me.rough2.p, to); lights(mid2_, a, 2 * w_ + 16);
    }
    void four_times(Hand &me, int j)
    {
        const size_t row2 = 2 * (size_t)row_, a = (size_t)j * row2 + 2 * (size_t)kPad, cell = at(0, j / 2);
        int16_t *side[3] = { me.line[0].p, me.line[1].p, me.line[2].p }, *below[3] = { me.line2[0].p, me.line2[1].p, me.line2[2].p };
        by_turns(&rough_[cell], &rough_[cell], me.rough2.p, w_ + 8);
        between<SIDE, true>(two_, mid2_, (ptrdiff_t)row2, a, 2 * w_, me.rough2.p, side); between<BELOW_IT, true>(two_, mid2_, (ptrdiff_t)row2, a, 2 * w_, me.rough2.p, below);
        uint32_t *to = out_ + (size_t)(j - 2 * kPad) * 2 * (size_t)w_ * 4;
        const int16_t *here[3] = { &two_[0][a], &two_[1][a], &two_[2][a] }, *middle[3] = { &mid2_[0][a], &mid2_[1][a], &mid2_[2][a] };
        write(cell, here, side, to); write(cell, below, middle, to + (size_t)w_ * 4);
    }

    static constexpr int kStep = 60;
    // The square between a point, the one at its right and the two below them: where its darkest and its lightest are not one material, a line goes through it
    void squares(int j)
    {
        const size_t s = (size_t)row_;
        for (int x = 0; x < w_; x += N) {
            const size_t n = at(x, j);
            V lo[8], hi[8];
            auto get = [&](size_t o, V *v) { for (int c = 0; c < 4; c++) { v[c] = load(&tone_[c][o]); v[4 + c] = load(&now_[c][o]); } };
            get(n, lo); for (int c = 0; c < 8; c++) hi[c] = lo[c];
            for (size_t o : { n + 1, n + s, n + s + 1 }) {
                V v[8]; get(o, v);
                const V less = (V)(v[7] < lo[7]), more = (V)(v[7] > hi[7]);
                for (int c = 0; c < 8; c++) { lo[c] = less ? v[c] : lo[c]; hi[c] = more ? v[c] : hi[c]; }
            }
            const V step = hi[7] - lo[7], on = (V)(step >= kStep);
            store(&much_[n], (V)((8 - same(lo, hi)) * (16 - (load(&rough_[n]) >> 1))) & on);
            store(&middle_[n], (lo[7] + hi[7]) >> 1); store(&half_[n], step >> 1);
            for (int c = 0; c < 3; c++) { const V d = (lo[4 + c] + 4) >> 3; store(&dark_[c][n], d); store(&step_[c][n], ((hi[4 + c] + 4) >> 3) - d); }
            V up, steep; parts(32768.f, most(step, all(kStep)), 0, up, steep); store(&steep_[n], steep & on);
        }
    }
    struct Square { V dark[3], step[3], middle, half, steep, much; };
    // A point's colour as it is shown. On a line: nearer to the side it is on; a third colour between the two stays
    static void ink(const Square &q, V *c)
    {
        const V light = (c[0] + 2 * c[1] + c[2] + 4) >> 3;
        for (int i = 0; i < 3; i++) c[i] = (c[i] + 4) >> 3;
        if (none(q.much)) return;
        const V way = (within(light - q.middle, -q.half, q.half) * q.steep) >> 8, on = way + 64, sharp = within(((way * 115) >> 6) + 64, all(0), all(128));
        V off{}, to[3];
        for (int i = 0; i < 3; i++) { off += size(c[i] - q.dark[i] - ((q.step[i] * on + 64) >> 7)); to[i] = q.dark[i] + ((q.step[i] * sharp + 64) >> 7); }
        const V much = (q.much * within(22 - ((off * 23) >> 7), all(0), all(16))) >> 4;
        for (int i = 0; i < 3; i++) c[i] += ((to[i] - c[i]) * much + 64) >> 7;
    }
    // A row of the picture: points of `a` and of `b` by turns, 2 * w_ of each
    void write(size_t cell, const int16_t *const a[3], const int16_t *const b[3], uint32_t *to) const
    {
        for (int x = 0; x < w_; x += N) {
            Square q[2];
            auto both = [&](const Plane &p, V &left, V &right) { const V v = load(&p[cell + (size_t)x]); left = first_half(v, v); right = last_half(v, v); };
            for (int c = 0; c < 3; c++) { both(dark_[c], q[0].dark[c], q[1].dark[c]); both(step_[c], q[0].step[c], q[1].step[c]); }
            both(middle_, q[0].middle, q[1].middle); both(half_, q[0].half, q[1].half); both(steep_, q[0].steep, q[1].steep); both(much_, q[0].much, q[1].much);
            uint32_t row[4 * N], *t = x + N <= w_ ? to + 4 * x : row;
            for (int k = 0; k < 2; k++) {
                const int o = 2 * x + N * k;
                V p[2][3] = { { load(a[0] + o), load(a[1] + o), load(a[2] + o) }, { load(b[0] + o), load(b[1] + o), load(b[2] + o) } };
                W four[2][2];
                for (int i = 0; i < 2; i++) {
                    ink(q[k], p[i]);
                    const V rg = p[i][0] | p[i][1] << 8, ba = p[i][2] | (int16_t)-256;
                    four[i][0] = (W)first_half(rg, ba); four[i][1] = (W)last_half(rg, ba);
                }
                for (int i = 0; i < 2; i++) {
                    const W l = first_half(four[0][i], four[1][i]), r = last_half(four[0][i], four[1][i]);
                    std::memcpy(t + 2 * N * k + N * i, &l, sizeof l); std::memcpy(t + 2 * N * k + N * i + N / 2, &r, sizeof r);
                }
            }
            if (t == row) std::memcpy(to + 4 * x, row, (size_t)(w_ - x) * 16);
        }
    }

    // ---- hard edges, along their course ----
    static constexpr int kDx[4] = { 1, 0, -1, 0 }, kDy[4] = { 0, 1, 0, -1 };
    static constexpr int kLike = 1, kFar = 24, kLong = 7, kHard = 2, kRidge = 160, kFaintLine = 40, kSoft = 2;
    static constexpr float kRound = .2f;

    static V gap(const Colours &c, size_t p, size_t q) { return size(load(&c[0][p]) - load(&c[0][q])) + 2 * size(load(&c[1][p]) - load(&c[1][q])) + size(load(&c[2][p]) - load(&c[2][q])); }
    void distances(int j, const Colours &c, bool all4)
    {
        const std::array<ptrdiff_t, 4> way = { 1, row_, row_ + 1, row_ - 1 };
        for (int x = 0; x < row_; x += N) { const size_t p = (size_t)j * (size_t)row_ + (size_t)x; for (size_t k = 0; k < (all4 ? 4u : 2u); k++) store(&far_[k][p], gap(c, p, (size_t)((ptrdiff_t)p + way[k]))); }
    }
    // A point alone between two materials whose colour lies between theirs: the edge goes through it. It becomes the nearer of the two, and
    // its shade says how apart beside it the border lies
    void sides(int j, bool look)
    {
        const size_t n = (size_t)j * (size_t)row_;
        for (int c = 0; c < 3; c++) std::memcpy(&now_[c][n], &plain_[c][n], (size_t)row_ * 2);
        std::memset(&soft_[n], 0, (size_t)row_ * 2); for (auto &s : say_) std::memset(&s[n], 0, (size_t)row_ * 2);
        if (!look) return;
        const std::array<ptrdiff_t, 4> way = { 1, row_, row_ + 1, row_ - 1 };
        for (int x = 0; x < row_; x += N) {
            const size_t p = n + (size_t)x; V like{}, any{}, drawn{};
            for (size_t k = 0; k < 4; k++) like -= (V)(load(&far_[k][p]) < 224) + (V)(load(&far_[k][(size_t)((ptrdiff_t)p - way[k])]) < 224);
            const V fit = (V)(like <= kLike) & (V)(load(&rough_[p]) <= 6); if (none(fit)) continue;
            const V me = load(&plain_[3][p]);
            for (size_t k = 0; k < 4; k++) {
                const size_t a = (size_t)((ptrdiff_t)p - way[k]), b = (size_t)((ptrdiff_t)p + way[k]);
                const V ab = gap(plain_, a, b), am = load(&far_[k][a]), mb = load(&far_[k][p]), tenth = high(ab, all(6554));
                any |= (V)(ab >= 1536) & (V)(am >= tenth) & (V)(mb >= tenth) & (V)(am + mb - ab <= high(ab, all(7864)));
                const V u = load(&plain_[3][a]) - me, d = load(&plain_[3][b]) - me; drawn |= (V)(least(u, d) > kFaintLine) | (V)(most(u, d) < -kFaintLine);
            }
            any &= fit; store(&soft_[p], any & drawn & 1);
            for (unsigned m = which(any & ~drawn); m; m &= m - 1) side(p + (size_t)__builtin_ctz(m), way);
        }
    }
    void side(size_t p, const std::array<ptrdiff_t, 4> &way)
    {
        float strong[4] = {}, part[4] = {}, best = 0; int k0 = -1;
        for (int k = 0; k < 4; k++) {
            const size_t a = (size_t)((ptrdiff_t)p - way[(size_t)k]), b = (size_t)((ptrdiff_t)p + way[(size_t)k]);
            const float ab = (float)gap1(plain_, a, b) / 32, am = (float)far_[k][a] / 32, mb = (float)far_[k][p] / 32;
            if (ab < 48 || am < .1f * ab || mb < .1f * ab || am + mb > 1.12f * ab) continue;
            strong[k] = ab * (k > 1 ? .7f : 1.f); part[k] = am / (am + mb); if (strong[k] > best) { best = strong[k]; k0 = k; }
        }
        if (k0 < 0) return;
        const size_t to = (size_t)((ptrdiff_t)p + (part[k0] < .5f ? -way[(size_t)k0] : way[(size_t)k0]));
        for (int c = 0; c < 3; c++) now_[c][p] = plain_[c][to];
        enum { RIGHT, LEFT, UNDER, OVER }; auto say = [&](int s, float v) { say_[s][p] = (int16_t)(say_[s][p] + (int)(v * 1024)); };
        const float across = strong[0] + strong[1];
        for (int k = 0; k < 2; k++) if (strong[k] > 0) { const float w = strong[k] / across; if (part[k] < .5f) say(k ? UNDER : RIGHT, -part[k] * w); else say(k ? OVER : LEFT, (1 - part[k]) * w); }
        if (across == 0) {   // only cornerwise
            const float f = part[k0] < .5f ? -part[k0] : 1 - part[k0], half = f * .5f;
            say(f < 0 ? RIGHT : LEFT, half);
            if (k0 == 2) say(f < 0 ? UNDER : OVER, half); else say(f < 0 ? OVER : UNDER, -half);
        }
    }
    void borders(int j)
    {
        const size_t n = (size_t)j * (size_t)row_;
        if (j < kPad - 10 || j >= kPad + h_ + 10) { std::memset(&up_on_[n], 0, (size_t)row_ * 2); std::memset(&flat_on_[n], 0, (size_t)row_ * 2); return; }
        for (int x = 0; x < row_; x += N) {
            const size_t p = n + (size_t)x;
            store(&up_on_[p], (V)(load(&alike_[0][p]) <= 6) & (V)(load(&far_[0][p]) >= 160)); store(&flat_on_[p], (V)(load(&alike_[1][p]) <= 6) & (V)(load(&far_[1][p]) >= 160));
        }
        for (int x = 0; x < kPad - 10; x++) up_on_[n + (size_t)x] = flat_on_[n + (size_t)x] = 0;
        for (int x = kPad + w_ + 10; x < row_; x++) up_on_[n + (size_t)x] = flat_on_[n + (size_t)x] = 0;
    }
    // which points are a drawn line's own: darker or brighter than both sides
    void lines(int j)
    {
        const auto way = ways();
        for (int x = 0; x < row_; x += N) {
            const size_t p = (size_t)j * (size_t)row_ + (size_t)x; const V me = load(&now_[3][p]); V kind{}, ridge{};
            for (size_t k = 0; k < 4; k++) {
                const V a = load(&now_[3][(size_t)((ptrdiff_t)p - way[k])]) - me, b = load(&now_[3][(size_t)((ptrdiff_t)p + way[k])]) - me, lo = least(a, b), hi = most(a, b);
                const V is = ((V)(lo > kFaintLine) & 1) | ((V)(hi < -kFaintLine) & 2); store(&line_kind_[k][p], is); kind |= is; ridge |= ((V)(lo > kRidge) & 1) | ((V)(hi < -kRidge) & 2);
            }
            store(&kind_[p], kind); store(&ridge_[p], ridge);
        }
    }
    // along a drawn line its shades run into each other
    void run_on(int j)
    {
        const auto way = ways(); const size_t cross[4] = { 1, 0, 3, 2 };
        for (int x = 0; x < row_; x += N) {
            const size_t p = (size_t)j * (size_t)row_ + (size_t)x;
            for (size_t k = 0; k < 4; k++) { const V a = load(&line_kind_[cross[k]][p]), b = load(&line_kind_[cross[k]][(size_t)((ptrdiff_t)p + way[k])]), on = (V)(a > 0) & (V)(a == b); store(&alike_[k][p], (load(&alike_[k][p]) & ~on) | (on & 8)); }
        }
    }
    // a line one point thin with points softened by hand in it or beside it: the first way draws it whole
    void hold(int j)
    {
        const ptrdiff_t s = row_;
        for (int x = 0; x < row_; x += N) {
            const size_t p = (size_t)j * (size_t)row_ + (size_t)x; const V ridge = load(&ridge_[p]); if (none(ridge)) { store(&mid_held_[p], V{}); continue; }
            V dark{}, bright{};
            for (ptrdiff_t y = -2; y <= 2; y++) for (ptrdiff_t z = -2; z <= 2; z++) { const size_t q = (size_t)((ptrdiff_t)p + y * s + z); const V k = load(&kind_[q]) & (V)(load(&soft_[q]) != 0); dark += k & 1; bright += k & 2; }
            store(&mid_held_[p], (V)((dark & (V)((ridge & 1) != 0)) + ((bright >> 1) & (V)((ridge & 2) != 0)) >= kSoft));
        }
    }
    static V around(const int16_t *q, ptrdiff_t s) { return load(q - s - 1) | load(q - s) | load(q - s + 1) | load(q - 1) | load(q) | load(q + 1) | load(q + s - 1) | load(q + s) | load(q + s + 1); }
    void hold_round(int j)
    {
        for (int x = 0; x < row_; x += N) { const size_t p = (size_t)j * (size_t)row_ + (size_t)x; store(&held_[p], around(&mid_held_[p], row_)); }
    }
    // the points drawn here: all round a hard corner or beside a hard edge
    void harden(int j)
    {
        const ptrdiff_t s = row_;
        for (int x = 0; x < row_; x += N) {
            const ptrdiff_t p = (ptrdiff_t)j * row_ + x;
            auto up = [&](ptrdiff_t o) { return load(&up_on_[(size_t)(p + o)]) & (V)(load(&alike_[0][(size_t)(p + o)]) <= kHard); };
            auto flat = [&](ptrdiff_t o) { return load(&flat_on_[(size_t)(p + o)]) & (V)(load(&alike_[1][(size_t)(p + o)]) <= kHard); };
            const V any = up(-s - 1) | up(-s) | up(-1) | up(0) | up(s - 1) | up(s) | flat(-s - 1) | flat(-s) | flat(-s + 1) | flat(-1) | flat(0) | flat(1);
            store(&hard_[(size_t)p], any & (V)(load(&soft_[(size_t)p]) == 0) & ~load(&held_[(size_t)p]) & 1);
        }
    }
    // where borders meet: which goes on as which
    void corners(int j)
    {
        static const std::array<std::array<int8_t, 4>, 16> two = [] {
            std::array<std::array<int8_t, 4>, 16> t{};
            for (int m = 0; m < 16; m++) { t[(size_t)m] = { -1, -1, -1, -1 }; if (__builtin_popcount((unsigned)m) != 2) continue; int k = 0; while (!(m >> k & 1)) k++; int l = k + 1; while (!(m >> l & 1)) l++; t[(size_t)m][(size_t)k] = (int8_t)l; t[(size_t)m][(size_t)l] = (int8_t)k; }
            return t;
        }();
        const size_t s = (size_t)row_;
        for (int x = -9; x < w_ + 10; x += N) {
            const size_t v0 = at(x, j); const V met = (load(&flat_on_[v0 - s]) & 1) | (load(&up_on_[v0 - 1]) & 2) | (load(&flat_on_[v0 - s - 1]) & 4) | (load(&up_on_[v0 - s - 1]) & 8); const int many = std::min((int)N, w_ + 10 - x);
            if (none(met)) { std::memset(pass_[v0], -1, 4 * (size_t)many); continue; }
            int16_t which_[N]; store(which_, met);
            for (int i = 0; i < many; i++) { const int m = which_[i]; const size_t v = v0 + (size_t)i; std::memcpy(pass_[v], two[(size_t)m].data(), 4); if (m >= 7 && (m == 7 || m == 11 || m > 12)) corner(v, m); }
        }
    }
    void corner(size_t v, int m)
    {
        const size_t s = (size_t)row_; int8_t *to = pass_[v]; auto join = [&](int k, int l) { to[k] = (int8_t)l; to[l] = (int8_t)k; };
        const size_t a = v - s - 1, b = v - s, c = v - 1, d = v;   // a b / c d
        if (m != 15) {   // three: the weakest ends there
            const int str[4] = { far_[1][b], far_[0][c], far_[1][a], far_[0][a] };
            int gone = 0; while (m >> gone & 1) gone++;
            const int stem = (gone + 2) & 3, l = (gone + 1) & 3, r = (gone + 3) & 3;
            int weak = stem; for (int k : { l, r }) if (str[k] < str[weak]) weak = k;
            int next = 1 << 20; for (int k : { stem, l, r }) if (k != weak) next = std::min(next, str[k]);
            if (weak == stem || 5 * str[weak] > 3 * next) join(l, r); else join(stem, weak == l ? r : l);
        } else {
            // four: a with d, or b with c? The two that stand out from what is around them are the drawn line
            int sum = 0; for (int y = -2; y < 2; y++) for (int z = -2; z < 2; z++) sum += now_[3][(size_t)((ptrdiff_t)v + y * (ptrdiff_t)s + z)];
            const float mean = (float)sum / 16, ad = (float)gap1(now_, a, d) / 32, bc = (float)gap1(now_, b, c) / 32, la = .5f * (float)(now_[3][a] + now_[3][d]), lb = .5f * (float)(now_[3][b] + now_[3][c]);
            if (std::abs(la - mean) / 4 - .5f * ad > std::abs(lb - mean) / 4 - .5f * bc) { join(3, 0); join(2, 1); } else { join(3, 2); join(0, 1); }
        }
    }
    // a run between two steps of one point, the one up and the other down: a flat slope, straight from the middle of the one to the middle of the other
    float slant(size_t p, bool flat) const
    {
        const int on = flat ? 0 : 1; const ptrdiff_t s = row_, by = flat ? 1 : s; int len[2]; float turn[2];
        for (int side = 0; side < 2; side++) {
            const int dir = on + 2 * side; size_t v = side ? (flat ? p + (size_t)s : p + 1) : p + (size_t)s + 1; int k = 0, l = 0;
            while ((k = pass_[v][(dir + 2) & 3]) == dir && l < kFar) { l++; v = (size_t)((ptrdiff_t)v + (side ? -by : by)); }
            if (k < 0 || k == dir) return 0;
            const size_t w = (size_t)((ptrdiff_t)v + kDx[k] + kDy[k] * s); if (pass_[w][(k + 2) & 3] != dir) return 0;
            len[side] = l; turn[side] = (float)(flat ? kDy[k] : kDx[k]);
        }
        if (turn[0] == turn[1]) return 0;
        const float t = ((float)len[1] + .5f) / (float)(len[0] + len[1] + 1);
        return turn[1] * .5f * (1 - t) + turn[0] * .5f * t;
    }
    void slants(int j)
    {
        const size_t s = (size_t)row_;
        for (int x = -9; x < w_ + 9; x += N) {
            const size_t p0 = at(x, j);
            for (unsigned m = which(load(&flat_on_[p0])); m; m &= m - 1) { const int i = __builtin_ctz(m); if (x + i >= w_ + 9) break; const size_t p = p0 + (size_t)i; float v = slant(p, true); if (v == 0) v = std::clamp((float)(say_[2][p] + say_[3][p + s]) / 1024, -.5f, .5f); sf_[p] = v; }
            for (unsigned m = which(load(&up_on_[p0])); m; m &= m - 1) { const int i = __builtin_ctz(m); if (x + i >= w_ + 9) break; const size_t p = p0 + (size_t)i; float v = slant(p, false); if (v == 0) v = std::clamp((float)(say_[0][p] + say_[1][p + 1]) / 1024, -.5f, .5f); su_[p] = v; }
        }
    }
    // which borders are needed at all: those close a point that is drawn here (hard_), `back` rows and points before it, `on` after it
    void wanted(Hand &me, int j, int back, int on)
    {
        const ptrdiff_t s = row_; int16_t *sums = &me.sums[8], *to = &me.rough2[8];
        for (int x = -16; x < w_ + 16; x += N) { V v{}; for (int y = -back; y <= on; y++) v |= load(&hard_[(size_t)((ptrdiff_t)at(x, j) + y * s)]); store(sums + 16 + x, v); }
        for (int x = -8; x < w_ + 8; x += N) { V v{}; for (int y = -back; y <= on; y++) v |= load(sums + 16 + x + y); store(to + 8 + x, (V)(v != 0)); }
    }
    // the course of each border: the mean of so many pieces before and after it as belong to one line or curve
    void courses(Hand &me, int j)
    {
        wanted(me, j, 2, 3); const int16_t *want = &me.rough2[16];
        for (int x = -2; x < w_ + 2; x += N) {
            const size_t p0 = at(x, j); const V close = load(want + x); const unsigned in = x + N > w_ + 2 ? (1u << (w_ + 2 - x)) - 1 : ~0u;
            for (unsigned m = which(load(&flat_on_[p0]) & close) & in; m; m &= m - 1) { const size_t p = p0 + (size_t)__builtin_ctz(m); mf_[p] = course(p, true); }
            for (unsigned m = which(load(&up_on_[p0]) & close) & in; m; m &= m - 1) { const size_t p = p0 + (size_t)__builtin_ctz(m); mu_[p] = course(p, false); }
        }
    }
    Move course(size_t p, bool flat) const
    {
        const size_t s = (size_t)row_; size_t vf = p + s + 1, vb = flat ? p + s : p + 1;
        const int own = flat ? 0 : 1; int df = own, db = own + 2, dirs = 1 << own, runs = 0, lf = own, lb = own, got = 0;
        const float o0 = flat ? sf_[p] : su_[p], mx = flat ? 0 : o0, my = flat ? o0 : 0;
        float xf = 0, yf = 0, xb = 0, yb = 0, sx = 0, sy = 0, tx = 0, ty = 0;
        for (int k = 1; k <= kLong; k++) {
            const int nf = pass_[vf][(df + 2) & 3], nb = pass_[vb][(db + 2) & 3];
            if (nf < 0 || nb < 0) break;
            const int of = nf, ob = (nb + 2) & 3;   // both as one travels on from the one behind to the one ahead
            const int m = dirs | 1 << of | 1 << ob, r = runs | (of == lf ? 1 << of : 0) | (ob == lb ? 1 << ob : 0);
            if ((m & 5) == 5 || (m & 10) == 10 || ((r & 5) && (r & 10))) break;
            dirs = m; runs = r; lf = of; lb = ob;
            xf += .5f * (float)(kDx[df] + kDx[nf]); yf += .5f * (float)(kDy[df] + kDy[nf]); xb += .5f * (float)(kDx[db] + kDx[nb]); yb += .5f * (float)(kDy[db] + kDy[nb]);
            vf = (size_t)((ptrdiff_t)vf + kDx[nf] + kDy[nf] * row_); vb = (size_t)((ptrdiff_t)vb + kDx[nb] + kDy[nb] * row_); df = nf; db = nb;
            const size_t qf = nf < 2 ? vf - s - 1 : nf == 2 ? vf - s : vf - 1, qb = nb < 2 ? vb - s - 1 : nb == 2 ? vb - s : vb - 1;   // (the pieces just walked)
            const float af = nf & 1 ? su_[qf] : sf_[qf], ab = nb & 1 ? su_[qb] : sf_[qb];
            sx += xf + xb + (nf & 1 ? af : 0) + (nb & 1 ? ab : 0) - 2 * mx; sy += yf + yb + (nf & 1 ? 0 : af) + (nb & 1 ? 0 : ab) - 2 * my; tx += sx; ty += sy; got = k;
        }
        const float by = 1.f / (float)((got + 1) * (got + 1));
        return Move{ std::clamp(mx + tx * by, -.5f, .5f), std::clamp(my + ty * by, -.5f, .5f) };
    }
    // each border as a line from its one end over its middle to the other
    float end(size_t p, bool flat, bool ahead) const
    {
        const size_t s = (size_t)row_; const Move me = flat ? mf_[p] : mu_[p]; const float m = flat ? me.y : me.x, along = (flat ? me.x : me.y) * (ahead ? 1.f : -1.f);
        const size_t v = ahead ? p + s + 1 : flat ? p + s : p + 1; const int out = (flat ? 0 : 1) + (ahead ? 0 : 2), k = pass_[v][(out + 2) & 3];
        if (k < 0) return m;
        const size_t q = k == 0 ? v - s : k == 1 ? v - 1 : v - s - 1;
        const bool qflat = !(k & 1); const Move it = qflat ? mf_[q] : mu_[q];
        if (qflat == flat) return .5f * (m + (flat ? it.y : it.x));
        const float turn = (float)(flat ? kDy[k] : kDx[k]);   // to which side it goes away
        // a corner drawn as one stays one: both arms at least two long
        const size_t w1 = (size_t)((ptrdiff_t)v + kDx[k] + kDy[k] * row_); const int k2 = pass_[w1][(k + 2) & 3];
        const size_t w0 = ahead ? (flat ? p + s : p + 1) : p + s + 1; const int k0 = pass_[w0][out];
        const bool steps = k2 == out || (k0 >= 0 && ((k0 + 2) & 3) == k);
        const float qx = .5f + (flat ? it.x : it.y) * (ahead ? 1.f : -1.f), qy = .5f * turn + (flat ? it.y : it.x), t = std::clamp((.5f - along) / std::max(qx - along, .05f), 0.f, 1.f);
        const float e = std::clamp(m + t * (qy - m), -.5f, .5f);
        return steps ? e : std::clamp(e, -kRound, kRound);
    }
    void ends(Hand &me, int j)
    {
        const size_t n = (size_t)j * (size_t)row_; for (int i = 0; i < 4; i++) { std::memset(&up_at_[i][n], 0, (size_t)row_ * 2); std::memset(&flat_at_[i][n], 0, (size_t)row_ * 2); }
        wanted(me, j, 1, 2); const int16_t *want = &me.rough2[16];
        for (int x = -1; x < w_ + 1; x += N) {
            const size_t p0 = at(x, j); const V close = load(want + x); const unsigned in = x + N > w_ + 1 ? (1u << (w_ + 1 - x)) - 1 : ~0u;
            for (int f = 0; f < 2; f++) for (unsigned m_ = which(load(&(f ? flat_on_ : up_on_)[p0]) & (V)(load(&alike_[f][p0]) <= 6) & close) & in; m_; m_ &= m_ - 1) {
                const size_t p = p0 + (size_t)__builtin_ctz(m_); const float m = f ? mf_[p].y : mu_[p].x, e0 = end(p, f, false), e1 = end(p, f, true); Colours &to = f ? flat_at_ : up_at_;
                to[0][p] = (int16_t)(1024 * (e0 + (m - e0) * .25f)); to[1][p] = (int16_t)(1024 * (e0 + (m - e0) * .75f)); to[2][p] = (int16_t)(1024 * (m + (e1 - m) * .25f)); to[3][p] = (int16_t)(1024 * (m + (e1 - m) * .75f));
            }
        }
    }
    // Inside a point: from shade to shade, at four by four places (0 to 255); rows of places from `from` to `until`, into v[from] and on
    void inside(size_t p, int from, int until, V (*to)[3][4]) const
    {
        const ptrdiff_t s = row_; auto al = [&](int k, ptrdiff_t o) { return load(&alike_[k][(size_t)((ptrdiff_t)p + o)]); };
        const V r = al(0, 0), l = al(0, -1), d = al(1, 0), u = al(1, -s), rd = al(2, 0), lu = al(2, -s - 1), ru = al(3, 0), ld = al(3, s - 1);
        for (int c = 0; c < 3; c++) {
            const int16_t *q = &next_[c][p]; const V h = load(q); auto to_ = [&](ptrdiff_t o, V a) { return (load(q + o) - h) * a; };
            const V side[2] = { to_(-1, l), to_(1, r) }, over[2] = { to_(-s, u), to_(s, d) }, across[2][2] = { { to_(-s - 1, lu), to_(-s + 1, ru) }, { to_(s - 1, ld), to_(s + 1, rd) } };
            for (int y = from; y < until; y++) { const int ey = y == 0 || y == 3 ? 3 : 1; for (int x = 0; x < 4; x++) {
                const int ex = x == 0 || x == 3 ? 3 : 1;
                to[y][c][x] = (h + times(side[x > 1], ex * (8 - ey) * 128) + times(over[y > 1], (8 - ex) * ey * 128) + times(across[y > 1][x > 1], ex * ey * 128) + 5) >> 3;
            } }
        }
    }
    // ... and the borders drawn over it
    void paint(Hand &me, int j)
    {
        const size_t s = (size_t)row_; Cell ring[3]; int of[3] = { -9, -9, -9 };
        auto cell = [&](int b) -> const Cell & {   // the shades of the points from N * b on
            Cell &c = ring[(b + 3) % 3]; if (of[(b + 3) % 3] == b) return c;
            const size_t p = at(N * b, j); const Edge &f = me.first[j & 1][b + 1];
            if (f.of == j) { std::memcpy(c.v[0], f.v, sizeof f.v); inside(p, 1, 4, c.v); } else inside(p, 0, 4, c.v);
            of[(b + 3) % 3] = b; return c;
        };
        for (int x = 0, b = 0; x < w_; x += N, b++) {
            const size_t p = at(x, j); const int16_t *hq = &hard_[p]; V H[3][3], any{}, every = all(-1);
            for (int y = 0; y < 3; y++) for (int z = 0; z < 3; z++) { H[y][z] = load(hq + (y - 1) * (ptrdiff_t)s + z - 1); any |= H[y][z]; every &= (V)(H[y][z] > 0); }
            if (none(any)) continue;
            const bool full = none(~every);
            const Cell &before = cell(b - 1), &own = cell(b), &after = cell(b + 1); Edge &over = me.last[b + 1], &under = me.first[(j + 1) & 1][b + 1];
            if (over.of != j - 1) { V e[4][3][4]; inside(p - s, 3, 4, e); std::memcpy(over.v, e[3], sizeof over.v); over.of = j - 1; }
            if (under.of != j + 1) { V e[4][3][4]; inside(p + s, 0, 1, e); std::memcpy(under.v, e[0], sizeof under.v); under.of = j + 1; }
            for (int r = 0; r < 4; r++) {
                const int ey = r == 0 || r == 3 ? 3 : 1, hy = r < 2 ? 0 : 2; V mix[4];
                if (full) mix[0] = mix[1] = mix[2] = mix[3] = all(64);
                else for (int a = 0; a < 4; a++) { const int ex = a == 0 || a == 3 ? 3 : 1, hx = a < 2 ? 0 : 2; mix[a] = H[1][1] * (int16_t)((8 - ex) * (8 - ey)) + H[1][hx] * (int16_t)(ex * (8 - ey)) + H[hy][1] * (int16_t)((8 - ex) * ey) + H[hy][hx] * (int16_t)(ex * ey); }
                if (none(mix[0] | mix[1] | mix[2] | mix[3])) continue;
                const V right = load(&up_at_[r][p]), left = load(&up_at_[r][p - 1]); W four[2][4];
                for (int a = 0; a < 4; a++) {
                    const V dx = a < 2 ? left : -right, dy = r < 2 ? load(&flat_at_[a][p - s]) : -load(&flat_at_[a][p]);
                    auto reach = [](V d, bool edge) { return edge ? within(d >> 2, all(0), all(64)) : most((d >> 2) - 64, all(0)); };
                    const V cx = reach(dx, a == 0 || a == 3), cy = reach(dy, r == 0 || r == 3), both = (cx * cy + 127) >> 7, wx = cx - both, wy = cy - both; const bool plain = none(cx | cy);
                    V col[3];
                    for (int c = 0; c < 3; c++) {
                        const V q = own.v[r][c][a]; if (plain) { col[c] = q; continue; }
                        const V tx = a < 2 ? left_of(before.v[r][c][3], own.v[r][c][3]) : right_of(own.v[r][c][0], after.v[r][c][0]), ty = (r < 2 ? over : under).v[c][a];
                        col[c] = q + (((tx - q) * wx + (ty - q) * wy + 32) >> 6);
                    }
                    const V rg = col[0] | col[1] << 8, bm = col[2] | mix[a] << 8;
                    four[0][a] = (W)first_half(rg, bm); four[1][a] = (W)last_half(rg, bm);
                }
                uint32_t *to = out_ + ((size_t)(4 * (j - kPad) + r) * (size_t)w_ + (size_t)x) * 4, spare[4 * N]; const bool cut = x + N > w_;
                if (cut) { std::memset(spare, 0, sizeof spare); std::memcpy(spare, to, (size_t)(w_ - x) * 16); }
                uint32_t *t = cut ? spare : to;
                for (int k = 0; k < 2; k++) {
                    const W ac = first_half(four[k][0], four[k][2]), bd = first_half(four[k][1], four[k][3]), ac2 = last_half(four[k][0], four[k][2]), bd2 = last_half(four[k][1], four[k][3]);
                    uint32_t *o = t + 2 * N * k; lay_over(o, first_half(ac, bd)); lay_over(o + N / 2, last_half(ac, bd)); lay_over(o + N, first_half(ac2, bd2)); lay_over(o + N + N / 2, last_half(ac2, bd2));
                }
                if (cut) std::memcpy(to, spare, (size_t)(w_ - x) * 16);
            }
            std::memcpy(over.v, own.v[3], sizeof over.v); over.of = j;   // (for the row below)
        }
    }
};

} }   // namespace
