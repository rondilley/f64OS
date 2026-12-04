/*
 * llm.c - Bare-Metal Llama 2 Transformer Inference Engine for f64OS.
 *
 * Based on Andrej Karpathy's llama2.c (run.c / runq.c, MIT license),
 * ported to freestanding x86-64 bare metal on f64OS with:
 *   - Support for both Q8_0 quantized (v2 "ak42") and FP32 (v0) models
 *   - Full SentencePiece BPE tokenizer (tokenizer.bin)
 *   - SSE2 / self-contained freestanding math (zero libm/libc dependencies)
 *   - 80x25 VGA text console with word wrapping (preserves Row 0 status bar)
 *   - Interactive prompt loop, ESC mid-generation abort, /temp, /steps, /quit
 */
#include <stdint.h>
#include <stddef.h>

extern char __bss_start[], __bss_end[];

/* ---- f64OS Boot Block & Kernel Services -------------------------------- */

struct f64_ksvc {
    uint64_t          version;
    volatile uint64_t *ticks;      /* PIT 18.2065 Hz ticks since boot */
    volatile uint8_t  *scan_ring;
    volatile uint8_t  *scan_wpos;
    volatile uint8_t  *kbd_wpos;
    volatile uint8_t  *kbd_rpos;   /* ring_buffer follows immediately at +1 */
    volatile uint8_t  *mouse_ring;
    volatile uint8_t  *mouse_wpos;
};

struct llm_boot {
    uint64_t         version;      /* 1 */
    struct f64_ksvc *ksvc;
    uint8_t         *model;
    uint64_t         model_size;
    uint8_t         *tok;
    uint64_t         tok_size;
    const char      *model_name;
    uint64_t         model_name_len;
    uint8_t         *heap_start;
    uint8_t         *heap_end;
    uint8_t         *image_limit;
};

static struct f64_ksvc *g_ksvc;

/* ---- Minimal Freestanding Memory & String Primitives ------------------- */

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    while (n--)
        *d++ = v;
    return dst;
}

static size_t c_strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

static int c_strcmp(const char *a, const char *b)
{
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static int c_strncmp(const char *a, const char *b, size_t n)
{
    while (n--) {
        if (*a != *b || *a == 0)
            return (int)(uint8_t)*a - (int)(uint8_t)*b;
        a++;
        b++;
    }
    return 0;
}

/* ---- Arena Allocator (backed by heap_start..heap_end) ------------------ */

static uint8_t *g_arena_cur;
static uint8_t *g_arena_end;

static void arena_init(uint8_t *start, uint8_t *end)
{
    g_arena_cur = (uint8_t *)(((uintptr_t)start + 15) & ~(uintptr_t)15);
    g_arena_end = (uint8_t *)((uintptr_t)end & ~(uintptr_t)15);
}

static void *arena_alloc(size_t bytes)
{
    size_t sz = (bytes + 15) & ~(size_t)15;
    if (g_arena_cur + sz > g_arena_end)
        return NULL;
    void *p = g_arena_cur;
    g_arena_cur += sz;
    memset(p, 0, sz);
    return p;
}

/* ---- Low-Level Hardware I/O & VGA 80x25 Text Console ------------------- */

#define VRAM_ADDR  ((volatile uint16_t *)0xB8000)
#define VGA_W      80
#define VGA_H      25

#define ATTR_WHITE  0x0F
#define ATTR_GRAY   0x07
#define ATTR_CYAN   0x0B
#define ATTR_YELLOW 0x0E
#define ATTR_GREEN  0x0A
#define ATTR_RED    0x0C

static int g_vx = 0;
static int g_vy = 1;
static uint8_t g_attr = ATTR_WHITE;

static inline void outb(uint16_t port, uint8_t v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline void cpu_hlt(void)
{
    __asm__ volatile("hlt");
}

static void vga_update_cursor(void)
{
    uint16_t pos = (uint16_t)(g_vy * VGA_W + g_vx);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

static void vga_clear(void)
{
    volatile uint16_t *vram = VRAM_ADDR;
    uint16_t blank = ((uint16_t)ATTR_WHITE << 8) | ' ';
    for (int i = VGA_W; i < VGA_W * VGA_H; i++)
        vram[i] = blank;
    g_vx = 0;
    g_vy = 1;
    vga_update_cursor();
}

static void vga_scroll(void)
{
    volatile uint16_t *vram = VRAM_ADDR;
    /* Keep Row 0 (f64OS kernel status bar); scroll Rows 2..24 -> Rows 1..23 */
    for (int i = VGA_W; i < VGA_W * (VGA_H - 1); i++)
        vram[i] = vram[i + VGA_W];
    uint16_t blank = ((uint16_t)ATTR_WHITE << 8) | ' ';
    for (int i = VGA_W * (VGA_H - 1); i < VGA_W * VGA_H; i++)
        vram[i] = blank;
}

static void vga_putc(char c)
{
    volatile uint16_t *vram = VRAM_ADDR;
    if (c == '\r')
        return;
    if (c == '\n') {
        g_vx = 0;
        g_vy++;
        if (g_vy >= VGA_H) {
            vga_scroll();
            g_vy = VGA_H - 1;
        }
        vga_update_cursor();
        return;
    }
    if (c == '\b') {
        if (g_vx > 0) {
            g_vx--;
        } else if (g_vy > 1) {
            g_vy--;
            g_vx = VGA_W - 1;
        }
        vram[g_vy * VGA_W + g_vx] = ((uint16_t)ATTR_WHITE << 8) | ' ';
        vga_update_cursor();
        return;
    }
    if ((uint8_t)c < 32 || (uint8_t)c > 126)
        c = ' ';
    vram[g_vy * VGA_W + g_vx] = ((uint16_t)g_attr << 8) | (uint8_t)c;
    g_vx++;
    if (g_vx >= VGA_W) {
        g_vx = 0;
        g_vy++;
        if (g_vy >= VGA_H) {
            vga_scroll();
            g_vy = VGA_H - 1;
        }
    }
    vga_update_cursor();
}

static void vga_puts(const char *s)
{
    while (*s)
        vga_putc(*s++);
}

static void vga_put_int(int64_t v)
{
    char buf[32];
    int i = 0;
    if (v < 0) {
        vga_putc('-');
        v = -v;
    }
    if (v == 0) {
        vga_putc('0');
        return;
    }
    while (v > 0 && i < 31) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0)
        vga_putc(buf[--i]);
}

static void vga_put_fixed1(int64_t tenths)
{
    if (tenths < 0) {
        vga_putc('-');
        tenths = -tenths;
    }
    vga_put_int(tenths / 10);
    vga_putc('.');
    vga_putc((char)('0' + (tenths % 10)));
}

/* Word-wrapped output helper for generated story pieces */
static void vga_puts_wrap(const char *s)
{
    /* If a token starts with a word that won't fit on the current line, wrap first */
    const char *p = s;
    while (*p) {
        if (*p == '\n') {
            vga_putc('\n');
            p++;
            continue;
        }
        if (*p == ' ') {
            if (g_vx == 0) {
                p++;
                continue;
            }
            /* Look ahead to the next word length */
            int wlen = 0;
            const char *q = p + 1;
            while (q[wlen] && q[wlen] != ' ' && q[wlen] != '\n')
                wlen++;
            if (g_vx + 1 + wlen >= VGA_W && wlen < VGA_W - 1) {
                vga_putc('\n');
                p++;
                continue;
            }
            vga_putc(' ');
            p++;
            continue;
        }
        /* Measure contiguous word */
        int wlen = 0;
        while (p[wlen] && p[wlen] != ' ' && p[wlen] != '\n')
            wlen++;
        if (g_vx > 0 && g_vx + wlen >= VGA_W && wlen < VGA_W - 1)
            vga_putc('\n');
        for (int i = 0; i < wlen; i++)
            vga_putc(p[i]);
        p += wlen;
    }
}

/* ---- Keyboard Input (from f64OS ISR ASCII ring buffer) ----------------- */

static int kbd_poll_char(void)
{
    uint8_t r = *g_ksvc->kbd_rpos;
    if (r == *g_ksvc->kbd_wpos)
        return -1;
    uint8_t ch = *(g_ksvc->kbd_rpos + 1 + r);
    *g_ksvc->kbd_rpos = (uint8_t)(r + 1);
    return (int)ch;
}

static int kbd_get_char(void)
{
    int ch;
    while ((ch = kbd_poll_char()) < 0)
        cpu_hlt();
    return ch;
}

static int read_prompt_line(char *buf, int maxlen)
{
    int len = 0;
    for (;;) {
        int ch = kbd_get_char();
        if (ch == 27) {
            /* ESC on empty line exits */
            if (len == 0)
                return -1;
            continue;
        }
        if (ch == '\n' || ch == '\r') {
            vga_putc('\n');
            buf[len] = '\0';
            return len;
        }
        if (ch == 8 || ch == 127) {
            if (len > 0) {
                len--;
                vga_putc('\b');
            }
            continue;
        }
        if (ch >= 32 && ch <= 126 && len < maxlen - 1) {
            buf[len++] = (char)ch;
            vga_putc((char)ch);
        }
    }
}

/* ---- Self-Contained Freestanding Single-Precision Math ----------------- */

static inline float m_sqrtf(float x)
{
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static inline float m_fabsf(float x)
{
    return x < 0.0f ? -x : x;
}

static inline int m_roundf(float x)
{
    return x >= 0.0f ? (int)(x + 0.5f) : (int)(x - 0.5f);
}

static float m_expf(float x)
{
    if (x < -87.0f) return 0.0f;
    if (x > 88.0f)  return 3.4e38f;
    /* Range reduction: x = k * ln(2) + r, |r| <= ln(2)/2 */
    const float inv_ln2 = 1.4426950408889634f;
    const float ln2_hi  = 0.693145751953125f;
    const float ln2_lo  = 1.428606765330187e-6f;
    int k = m_roundf(x * inv_ln2);
    float fk = (float)k;
    float r = (x - fk * ln2_hi) - fk * ln2_lo;
    /* 6th-order Horner polynomial for exp(r) */
    float p = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f +
              r * (0.041666668f + r * (0.008333334f + r * 0.001388889f)))));
    /* Multiply by 2^k via IEEE 754 exponent bits */
    union { uint32_t u; float f; } scale;
    scale.u = (uint32_t)(k + 127) << 23;
    return p * scale.f;
}

static void m_sincosf(float x, float *s_out, float *c_out)
{
    const float two_pi = 6.2831853071795865f;
    const float pi     = 3.1415926535897932f;
    const float half_pi = 1.5707963267948966f;
    /* Reduce to [-pi, pi] */
    int q = m_roundf(x / two_pi);
    x -= (float)q * two_pi;
    /* Fold into [-pi/2, pi/2] tracking cosine sign */
    float csign = 1.0f;
    if (x > half_pi) {
        x = pi - x;
        csign = -1.0f;
    } else if (x < -half_pi) {
        x = -pi - x;
        csign = -1.0f;
    }
    float x2 = x * x;
    /* 9th-order Taylor for sin(x) and 8th-order Taylor for cos(x) */
    float s = x * (1.0f + x2 * (-0.16666667f + x2 * (0.008333334f +
              x2 * (-0.0001984127f + x2 * 2.755732e-6f))));
    float c = 1.0f + x2 * (-0.5f + x2 * (0.041666668f +
              x2 * (-0.001388889f + x2 * 2.480159e-5f)));
    *s_out = s;
    *c_out = c * csign;
}

/* ---- Llama 2 Transformer Data Structures (FP32 & Q8_0) ----------------- */

typedef struct {
    int32_t dim;
    int32_t hidden_dim;
    int32_t n_layers;
    int32_t n_heads;
    int32_t n_kv_heads;
    int32_t vocab_size;
    int32_t seq_len;
} Config;

typedef struct {
    int8_t *q;
    float  *s;
} QTensor;

typedef struct {
    int is_q8;
    int group_size;
    /* Shared FP32 RMSNorm weights */
    float *rms_att_weight;
    float *rms_ffn_weight;
    float *rms_final_weight;
    /* FP32 mode weights */
    float *token_embedding_table;
    float *wq, *wk, *wv, *wo;
    float *w1, *w2, *w3;
    float *wcls;
    /* Q8_0 mode weights */
    QTensor q_tokens;
    QTensor *q_wq, *q_wk, *q_wv, *q_wo;
    QTensor *q_w1, *q_w2, *q_w3;
    QTensor q_wcls;
} Weights;

typedef struct {
    float *x;
    float *xb;
    float *xb2;
    float *hb;
    float *hb2;
    QTensor xq;
    QTensor hq;
    float *q;
    float *k;
    float *v;
    float *att;
    float *logits;
    float *key_cache;
    float *value_cache;
} RunState;

typedef struct {
    Config   config;
    Weights  weights;
    RunState state;
} Transformer;

/* ---- Model Loader (auto-detects Q8_0 v2 "ak42" vs FP32 v0) ------------- */

static void *read_qtensor_array(uint8_t **ptr, int count, int size_each, int gs)
{
    QTensor *arr = (QTensor *)arena_alloc((size_t)count * sizeof(QTensor));
    if (!arr) return NULL;
    for (int i = 0; i < count; i++) {
        arr[i].q = (int8_t *)(*ptr);
        *ptr += (size_t)size_each;
        arr[i].s = (float *)(*ptr);
        *ptr += (size_t)(size_each / gs) * sizeof(float);
    }
    return arr;
}

static int load_transformer(Transformer *t, uint8_t *data, uint64_t size)
{
    if (size < 256)
        return 0;
    uint32_t magic;
    memcpy(&magic, data, 4);
    Config *p = &t->config;
    Weights *w = &t->weights;
    memset(w, 0, sizeof(*w));

    if (magic == 0x616B3432u) {
        /* Version 2 Q8_0 quantized format */
        int32_t ver;
        memcpy(&ver, data + 4, 4);
        if (ver != 2)
            return 0;
        memcpy(p, data + 8, sizeof(Config));
        uint8_t shared = data[8 + sizeof(Config)];
        int32_t gs;
        memcpy(&gs, data + 8 + sizeof(Config) + 1, 4);
        w->is_q8 = 1;
        w->group_size = gs;

        uint8_t *ptr = data + 256;
        int head_size = p->dim / p->n_heads;
        int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;

        w->rms_att_weight = (float *)ptr; ptr += (size_t)p->n_layers * p->dim * 4;
        w->rms_ffn_weight = (float *)ptr; ptr += (size_t)p->n_layers * p->dim * 4;
        w->rms_final_weight = (float *)ptr; ptr += (size_t)p->dim * 4;

        /* Single contiguous QTensor for token embeddings */
        w->q_tokens.q = (int8_t *)ptr; ptr += (size_t)p->vocab_size * p->dim;
        w->q_tokens.s = (float *)ptr;  ptr += (size_t)((size_t)p->vocab_size * p->dim / gs) * 4;

        /* Layer tensors stored as one flat QTensor per matrix type across layers:
         * Note: download_model.py writes q[n_layers * size_each] followed by s[n_layers * size_each / gs]! */
        int wq_sz = p->dim * (p->n_heads * head_size);
        int wk_sz = p->dim * kv_dim;
        int wo_sz = (p->n_heads * head_size) * p->dim;
        int w1_sz = p->dim * p->hidden_dim;
        int w2_sz = p->hidden_dim * p->dim;

        w->q_wq = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_wk = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_wv = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_wo = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_w1 = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_w2 = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        w->q_w3 = (QTensor *)arena_alloc((size_t)p->n_layers * sizeof(QTensor));
        if (!w->q_wq || !w->q_wk || !w->q_wv || !w->q_wo || !w->q_w1 || !w->q_w2 || !w->q_w3)
            return 0;

        #define BIND_LAYER_QTENSOR(arr, sz) do { \
            int8_t *qb = (int8_t *)ptr; \
            ptr += (size_t)p->n_layers * (size_t)(sz); \
            float *sb = (float *)ptr; \
            ptr += (size_t)p->n_layers * (size_t)((sz) / gs) * 4; \
            for (int l = 0; l < p->n_layers; l++) { \
                (arr)[l].q = qb + (size_t)l * (size_t)(sz); \
                (arr)[l].s = sb + (size_t)l * (size_t)((sz) / gs); \
            } \
        } while (0)

        BIND_LAYER_QTENSOR(w->q_wq, wq_sz);
        BIND_LAYER_QTENSOR(w->q_wk, wk_sz);
        BIND_LAYER_QTENSOR(w->q_wv, wk_sz);
        BIND_LAYER_QTENSOR(w->q_wo, wo_sz);
        BIND_LAYER_QTENSOR(w->q_w1, w1_sz);
        BIND_LAYER_QTENSOR(w->q_w2, w2_sz);
        BIND_LAYER_QTENSOR(w->q_w3, w1_sz);
        #undef BIND_LAYER_QTENSOR

        if (shared) {
            w->q_wcls = w->q_tokens;
        } else {
            w->q_wcls.q = (int8_t *)ptr; ptr += (size_t)p->vocab_size * p->dim;
            w->q_wcls.s = (float *)ptr;  ptr += (size_t)((size_t)p->vocab_size * p->dim / gs) * 4;
        }
        (void)read_qtensor_array;
    } else {
        /* Version 0 FP32 format */
        memcpy(p, data, sizeof(Config));
        int shared = p->vocab_size > 0 ? 1 : 0;
        if (p->vocab_size < 0)
            p->vocab_size = -p->vocab_size;
        w->is_q8 = 0;
        w->group_size = 32;

        float *ptr = (float *)(data + sizeof(Config));
        uint64_t head_size = (uint64_t)(p->dim / p->n_heads);
        uint64_t kv_dim = (uint64_t)((p->dim * p->n_kv_heads) / p->n_heads);
        uint64_t nl = (uint64_t)p->n_layers;

        w->token_embedding_table = ptr; ptr += (uint64_t)p->vocab_size * p->dim;
        w->rms_att_weight = ptr;        ptr += nl * p->dim;
        w->wq = ptr;                    ptr += nl * p->dim * (p->n_heads * head_size);
        w->wk = ptr;                    ptr += nl * p->dim * kv_dim;
        w->wv = ptr;                    ptr += nl * p->dim * kv_dim;
        w->wo = ptr;                    ptr += nl * (p->n_heads * head_size) * p->dim;
        w->rms_ffn_weight = ptr;        ptr += nl * p->dim;
        w->w1 = ptr;                    ptr += nl * p->dim * p->hidden_dim;
        w->w2 = ptr;                    ptr += nl * p->hidden_dim * p->dim;
        w->w3 = ptr;                    ptr += nl * p->dim * p->hidden_dim;
        w->rms_final_weight = ptr;      ptr += p->dim;
        ptr += (uint64_t)p->seq_len * head_size / 2; /* skip freq_cis_real */
        ptr += (uint64_t)p->seq_len * head_size / 2; /* skip freq_cis_imag */
        w->wcls = shared ? w->token_embedding_table : ptr;
    }

    /* Allocate RunState activation buffers */
    RunState *s = &t->state;
    int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;
    int gs = w->group_size > 0 ? w->group_size : 32;
    s->x   = (float *)arena_alloc((size_t)p->dim * sizeof(float));
    s->xb  = (float *)arena_alloc((size_t)p->dim * sizeof(float));
    s->xb2 = (float *)arena_alloc((size_t)p->dim * sizeof(float));
    s->hb  = (float *)arena_alloc((size_t)p->hidden_dim * sizeof(float));
    s->hb2 = (float *)arena_alloc((size_t)p->hidden_dim * sizeof(float));
    s->xq.q = (int8_t *)arena_alloc((size_t)p->dim);
    s->xq.s = (float *)arena_alloc((size_t)(p->dim / gs + 1) * sizeof(float));
    s->hq.q = (int8_t *)arena_alloc((size_t)p->hidden_dim);
    s->hq.s = (float *)arena_alloc((size_t)(p->hidden_dim / gs + 1) * sizeof(float));
    s->q   = (float *)arena_alloc((size_t)p->dim * sizeof(float));
    s->att = (float *)arena_alloc((size_t)p->n_heads * p->seq_len * sizeof(float));
    s->logits = (float *)arena_alloc((size_t)p->vocab_size * sizeof(float));
    s->key_cache   = (float *)arena_alloc((size_t)p->n_layers * p->seq_len * kv_dim * sizeof(float));
    s->value_cache = (float *)arena_alloc((size_t)p->n_layers * p->seq_len * kv_dim * sizeof(float));

    return (s->x && s->xb && s->xb2 && s->hb && s->hb2 && s->q &&
            s->att && s->logits && s->key_cache && s->value_cache);
}

/* ---- Neural Net Math Kernels ------------------------------------------- */

static void rmsnorm(float *o, const float *x, const float *weight, int size)
{
    float ss = 0.0f;
    for (int j = 0; j < size; j++)
        ss += x[j] * x[j];
    ss /= (float)size;
    ss += 1e-5f;
    ss = 1.0f / m_sqrtf(ss);
    for (int j = 0; j < size; j++)
        o[j] = weight[j] * (ss * x[j]);
}

static void softmax(float *x, int size)
{
    float max_val = x[0];
    for (int i = 1; i < size; i++) {
        if (x[i] > max_val) max_val = x[i];
    }
    float sum = 0.0f;
    for (int i = 0; i < size; i++) {
        x[i] = m_expf(x[i] - max_val);
        sum += x[i];
    }
    float inv = 1.0f / sum;
    for (int i = 0; i < size; i++)
        x[i] *= inv;
}

static void matmul_fp32(float *xout, const float *x, const float *w, int n, int d)
{
    for (int i = 0; i < d; i++) {
        float val = 0.0f;
        const float *row = w + (size_t)i * (size_t)n;
        for (int j = 0; j < n; j++)
            val += row[j] * x[j];
        xout[i] = val;
    }
}

static void quantize_vec(QTensor *qx, const float *x, int n, int gs)
{
    int num_groups = n / gs;
    for (int g = 0; g < num_groups; g++) {
        const float *xg = x + g * gs;
        int8_t *qg = qx->q + g * gs;
        float wmax = 0.0f;
        for (int i = 0; i < gs; i++) {
            float v = m_fabsf(xg[i]);
            if (v > wmax) wmax = v;
        }
        float scale = wmax / 127.0f;
        qx->s[g] = scale;
        float inv = scale > 0.0f ? (1.0f / scale) : 0.0f;
        for (int i = 0; i < gs; i++) {
            int iv = m_roundf(xg[i] * inv);
            if (iv < -127) iv = -127;
            if (iv > 127) iv = 127;
            qg[i] = (int8_t)iv;
        }
    }
}

static void matmul_q8(float *xout, const QTensor *x, const QTensor *w, int n, int d, int gs)
{
    int groups_per_row = n / gs;
    for (int i = 0; i < d; i++) {
        float val = 0.0f;
        size_t in = (size_t)i * (size_t)n;
        size_t sn = (size_t)i * (size_t)groups_per_row;
        for (int g = 0; g < groups_per_row; g++) {
            const int8_t *xq = x->q + g * gs;
            const int8_t *wq = w->q + in + g * gs;
            int32_t ival = 0;
            for (int k = 0; k < gs; k++)
                ival += (int32_t)xq[k] * (int32_t)wq[k];
            val += (float)ival * w->s[sn + g] * x->s[g];
        }
        xout[i] = val;
    }
}

static float *forward(Transformer *transformer, int token, int pos)
{
    Config *p = &transformer->config;
    Weights *w = &transformer->weights;
    RunState *s = &transformer->state;
    float *x = s->x;
    int dim = p->dim;
    int kv_dim = (p->dim * p->n_kv_heads) / p->n_heads;
    int kv_mul = p->n_heads / p->n_kv_heads;
    int hidden_dim = p->hidden_dim;
    int head_size = dim / p->n_heads;
    int gs = w->group_size;

    /* Copy / dequantize token embedding row into x */
    if (w->is_q8) {
        size_t base = (size_t)token * (size_t)dim;
        for (int i = 0; i < dim; i++) {
            size_t idx = base + (size_t)i;
            x[i] = (float)w->q_tokens.q[idx] * w->q_tokens.s[idx / (size_t)gs];
        }
    } else {
        memcpy(x, w->token_embedding_table + (size_t)token * (size_t)dim, (size_t)dim * sizeof(float));
    }

    for (int l = 0; l < p->n_layers; l++) {
        /* Attention RMSNorm */
        rmsnorm(s->xb, x, w->rms_att_weight + l * dim, dim);

        /* KV cache pointers for current layer and position */
        int loff = l * p->seq_len * kv_dim;
        s->k = s->key_cache + loff + pos * kv_dim;
        s->v = s->value_cache + loff + pos * kv_dim;

        /* QKV projections */
        if (w->is_q8) {
            quantize_vec(&s->xq, s->xb, dim, gs);
            matmul_q8(s->q, &s->xq, &w->q_wq[l], dim, dim, gs);
            matmul_q8(s->k, &s->xq, &w->q_wk[l], dim, kv_dim, gs);
            matmul_q8(s->v, &s->xq, &w->q_wv[l], dim, kv_dim, gs);
        } else {
            matmul_fp32(s->q, s->xb, w->wq + (size_t)l * dim * dim, dim, dim);
            matmul_fp32(s->k, s->xb, w->wk + (size_t)l * dim * kv_dim, dim, kv_dim);
            matmul_fp32(s->v, s->xb, w->wv + (size_t)l * dim * kv_dim, dim, kv_dim);
        }

        /* RoPE relative positional encoding */
        for (int i = 0; i < dim; i += 2) {
            int head_dim = i % head_size;
            /* 1 / 10000^(head_dim/head_size) = exp(-ln(10000) * head_dim / head_size) */
            float freq = m_expf(-9.210340371976184f * (float)head_dim / (float)head_size);
            float val = (float)pos * freq;
            float fci, fcr;
            m_sincosf(val, &fci, &fcr);
            int rotn = i < kv_dim ? 2 : 1;
            for (int v = 0; v < rotn; v++) {
                float *vec = (v == 0) ? s->q : s->k;
                float v0 = vec[i];
                float v1 = vec[i + 1];
                vec[i]     = v0 * fcr - v1 * fci;
                vec[i + 1] = v0 * fci + v1 * fcr;
            }
        }

        /* Multi-head causal self-attention */
        float inv_sqrt_hs = 1.0f / m_sqrtf((float)head_size);
        for (int h = 0; h < p->n_heads; h++) {
            float *q = s->q + h * head_size;
            float *att = s->att + h * p->seq_len;
            int kvh = (h / kv_mul) * head_size;
            for (int t = 0; t <= pos; t++) {
                float *k = s->key_cache + loff + t * kv_dim + kvh;
                float score = 0.0f;
                for (int i = 0; i < head_size; i++)
                    score += q[i] * k[i];
                att[t] = score * inv_sqrt_hs;
            }
            softmax(att, pos + 1);
            float *xb = s->xb + h * head_size;
            memset(xb, 0, (size_t)head_size * sizeof(float));
            for (int t = 0; t <= pos; t++) {
                float *v = s->value_cache + loff + t * kv_dim + kvh;
                float a = att[t];
                for (int i = 0; i < head_size; i++)
                    xb[i] += a * v[i];
            }
        }

        /* Output projection & residual */
        if (w->is_q8) {
            quantize_vec(&s->xq, s->xb, dim, gs);
            matmul_q8(s->xb2, &s->xq, &w->q_wo[l], dim, dim, gs);
        } else {
            matmul_fp32(s->xb2, s->xb, w->wo + (size_t)l * dim * dim, dim, dim);
        }
        for (int i = 0; i < dim; i++)
            x[i] += s->xb2[i];

        /* FFN RMSNorm + SwiGLU */
        rmsnorm(s->xb, x, w->rms_ffn_weight + l * dim, dim);
        if (w->is_q8) {
            quantize_vec(&s->xq, s->xb, dim, gs);
            matmul_q8(s->hb,  &s->xq, &w->q_w1[l], dim, hidden_dim, gs);
            matmul_q8(s->hb2, &s->xq, &w->q_w3[l], dim, hidden_dim, gs);
        } else {
            matmul_fp32(s->hb,  s->xb, w->w1 + (size_t)l * dim * hidden_dim, dim, hidden_dim);
            matmul_fp32(s->hb2, s->xb, w->w3 + (size_t)l * dim * hidden_dim, dim, hidden_dim);
        }
        for (int i = 0; i < hidden_dim; i++) {
            float val = s->hb[i];
            val *= (1.0f / (1.0f + m_expf(-val))); /* SiLU */
            s->hb[i] = val * s->hb2[i];
        }
        if (w->is_q8) {
            quantize_vec(&s->hq, s->hb, hidden_dim, gs);
            matmul_q8(s->xb, &s->hq, &w->q_w2[l], hidden_dim, dim, gs);
        } else {
            matmul_fp32(s->xb, s->hb, w->w2 + (size_t)l * hidden_dim * dim, hidden_dim, dim);
        }
        for (int i = 0; i < dim; i++)
            x[i] += s->xb[i];
    }

    /* Final RMSNorm & classifier logits */
    rmsnorm(x, x, w->rms_final_weight, dim);
    if (w->is_q8) {
        quantize_vec(&s->xq, x, dim, gs);
        matmul_q8(s->logits, &s->xq, &w->q_wcls, dim, p->vocab_size, gs);
    } else {
        matmul_fp32(s->logits, x, w->wcls, dim, p->vocab_size);
    }
    return s->logits;
}

/* ---- BPE Tokenizer (tokenizer.bin) ------------------------------------- */

typedef struct {
    char *str;
    int   id;
} TokenIndex;

typedef struct {
    char      **vocab;
    float      *vocab_scores;
    TokenIndex *sorted_vocab;
    int         vocab_size;
    uint32_t    max_token_length;
    uint8_t     byte_pieces[512];
} Tokenizer;

static void sort_vocab(TokenIndex *arr, int n)
{
    /* In-place heapsort (O(n log n) worst-case, zero recursion stack) */
    for (int i = n / 2 - 1; i >= 0; i--) {
        int root = i;
        while (root * 2 + 1 < n) {
            int child = root * 2 + 1;
            if (child + 1 < n && c_strcmp(arr[child].str, arr[child + 1].str) < 0)
                child++;
            if (c_strcmp(arr[root].str, arr[child].str) < 0) {
                TokenIndex tmp = arr[root]; arr[root] = arr[child]; arr[child] = tmp;
                root = child;
            } else {
                break;
            }
        }
    }
    for (int end = n - 1; end > 0; end--) {
        TokenIndex tmp = arr[0]; arr[0] = arr[end]; arr[end] = tmp;
        int root = 0;
        while (root * 2 + 1 < end) {
            int child = root * 2 + 1;
            if (child + 1 < end && c_strcmp(arr[child].str, arr[child + 1].str) < 0)
                child++;
            if (c_strcmp(arr[root].str, arr[child].str) < 0) {
                TokenIndex t2 = arr[root]; arr[root] = arr[child]; arr[child] = t2;
                root = child;
            } else {
                break;
            }
        }
    }
}

static int build_tokenizer(Tokenizer *t, uint8_t *data, uint64_t size, int vocab_size)
{
    if (size < 4) return 0;
    t->vocab_size = vocab_size;
    t->vocab = (char **)arena_alloc((size_t)vocab_size * sizeof(char *));
    t->vocab_scores = (float *)arena_alloc((size_t)vocab_size * sizeof(float));
    t->sorted_vocab = (TokenIndex *)arena_alloc((size_t)vocab_size * sizeof(TokenIndex));
    if (!t->vocab || !t->vocab_scores || !t->sorted_vocab)
        return 0;

    for (int i = 0; i < 256; i++) {
        t->byte_pieces[i * 2] = (uint8_t)i;
        t->byte_pieces[i * 2 + 1] = 0;
    }

    uint8_t *ptr = data;
    uint8_t *end = data + size;
    memcpy(&t->max_token_length, ptr, 4);
    ptr += 4;

    /* Allocate one flat string pool for all vocab entries */
    char *pool = (char *)arena_alloc((size_t)size + (size_t)vocab_size + 64);
    if (!pool) return 0;
    char *pcur = pool;

    for (int i = 0; i < vocab_size; i++) {
        if (ptr + 8 > end) return 0;
        memcpy(&t->vocab_scores[i], ptr, 4); ptr += 4;
        int32_t len;
        memcpy(&len, ptr, 4); ptr += 4;
        if (len < 0 || ptr + len > end) return 0;
        t->vocab[i] = pcur;
        memcpy(pcur, ptr, (size_t)len);
        pcur[len] = '\0';
        pcur += len + 1;
        ptr += len;
        t->sorted_vocab[i].str = t->vocab[i];
        t->sorted_vocab[i].id = i;
    }

    sort_vocab(t->sorted_vocab, vocab_size);
    return 1;
}

static int str_lookup(const char *str, const TokenIndex *sorted_vocab, int vocab_size)
{
    int lo = 0, hi = vocab_size - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int cmp = c_strcmp(str, sorted_vocab[mid].str);
        if (cmp == 0) return sorted_vocab[mid].id;
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return -1;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static const char *decode_token(Tokenizer *t, int prev_token, int token)
{
    const char *piece = t->vocab[token];
    if (prev_token == 1 && piece[0] == ' ')
        piece++;
    /* Handle raw byte fallback tokens like "<0x0A>" */
    if (piece[0] == '<' && piece[1] == '0' && piece[2] == 'x' &&
        piece[5] == '>' && piece[6] == '\0') {
        int h = hex_val(piece[3]);
        int l = hex_val(piece[4]);
        if (h >= 0 && l >= 0) {
            uint8_t byte_val = (uint8_t)((h << 4) | l);
            return (const char *)&t->byte_pieces[byte_val * 2];
        }
    }
    return piece;
}

static void encode_prompt(Tokenizer *t, const char *text, int *tokens, int *n_tokens, int max_toks)
{
    static char str_buf[256];
    int nt = 0;

    if (nt < max_toks)
        tokens[nt++] = 1; /* BOS */

    if (text[0] != '\0') {
        int dummy = str_lookup(" ", t->sorted_vocab, t->vocab_size);
        if (dummy != -1 && nt < max_toks)
            tokens[nt++] = dummy;
    }

    for (const char *c = text; *c && nt < max_toks; c++) {
        str_buf[0] = *c;
        str_buf[1] = '\0';
        int id = str_lookup(str_buf, t->sorted_vocab, t->vocab_size);
        if (id != -1) {
            tokens[nt++] = id;
        } else {
            tokens[nt++] = (uint8_t)(*c) + 3;
        }
    }

    /* Iteratively merge best-scoring adjacent token pairs */
    for (;;) {
        float best_score = -1e10f;
        int best_id = -1;
        int best_idx = -1;
        for (int i = 0; i < nt - 1; i++) {
            const char *s1 = t->vocab[tokens[i]];
            const char *s2 = t->vocab[tokens[i + 1]];
            size_t l1 = c_strlen(s1), l2 = c_strlen(s2);
            if (l1 + l2 + 1 >= sizeof(str_buf))
                continue;
            memcpy(str_buf, s1, l1);
            memcpy(str_buf + l1, s2, l2);
            str_buf[l1 + l2] = '\0';
            int id = str_lookup(str_buf, t->sorted_vocab, t->vocab_size);
            if (id != -1 && t->vocab_scores[id] > best_score) {
                best_score = t->vocab_scores[id];
                best_id = id;
                best_idx = i;
            }
        }
        if (best_idx == -1)
            break;
        tokens[best_idx] = best_id;
        for (int i = best_idx + 1; i < nt - 1; i++)
            tokens[i] = tokens[i + 1];
        nt--;
    }

    *n_tokens = nt;
}

/* ---- Sampler (Greedy / Temperature + Top-P Nucleus Sampling) ----------- */

typedef struct {
    float prob;
    int   index;
} ProbIndex;

static uint64_t g_rng_state = 123456789ULL;

static uint32_t rng_u32(void)
{
    g_rng_state ^= g_rng_state >> 12;
    g_rng_state ^= g_rng_state << 25;
    g_rng_state ^= g_rng_state >> 27;
    return (uint32_t)((g_rng_state * 0x2545F4914F6CDD1DULL) >> 32);
}

static float rng_f32(void)
{
    return (float)(rng_u32() >> 8) / 16777216.0f;
}

static int sample_argmax(const float *probs, int n)
{
    int max_i = 0;
    float max_p = probs[0];
    for (int i = 1; i < n; i++) {
        if (probs[i] > max_p) {
            max_i = i;
            max_p = probs[i];
        }
    }
    return max_i;
}

static int sample_topp(const float *probs, int n, float topp, ProbIndex *pi, float coin)
{
    int n0 = 0;
    float cutoff = (1.0f - topp) / (float)(n - 1);
    for (int i = 0; i < n; i++) {
        if (probs[i] >= cutoff) {
            pi[n0].index = i;
            pi[n0].prob = probs[i];
            n0++;
        }
    }
    /* Sort top candidates descending (usually very few items pass cutoff!) */
    for (int i = 1; i < n0; i++) {
        ProbIndex key = pi[i];
        int j = i - 1;
        while (j >= 0 && pi[j].prob < key.prob) {
            pi[j + 1] = pi[j];
            j--;
        }
        pi[j + 1] = key;
    }
    float cum = 0.0f;
    int last_idx = n0 - 1;
    for (int i = 0; i < n0; i++) {
        cum += pi[i].prob;
        if (cum > topp) {
            last_idx = i;
            break;
        }
    }
    float r = coin * cum;
    float cdf = 0.0f;
    for (int i = 0; i <= last_idx; i++) {
        cdf += pi[i].prob;
        if (r < cdf)
            return pi[i].index;
    }
    return pi[last_idx].index;
}

static int sample_token(float *logits, int vocab_size, float temp, float topp, ProbIndex *pi)
{
    if (temp <= 0.0f)
        return sample_argmax(logits, vocab_size);
    float inv_t = 1.0f / temp;
    for (int q = 0; q < vocab_size; q++)
        logits[q] *= inv_t;
    softmax(logits, vocab_size);
    float coin = rng_f32();
    return sample_topp(logits, vocab_size, topp, pi, coin);
}

/* ---- Interactive Argument Parsing Helpers ------------------------------ */

static int parse_int(const char *s)
{
    while (*s == ' ') s++;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static float parse_float(const char *s)
{
    while (*s == ' ') s++;
    float v = 0.0f;
    while (*s >= '0' && *s <= '9') {
        v = v * 10.0f + (float)(*s - '0');
        s++;
    }
    if (*s == '.') {
        s++;
        float place = 0.1f;
        while (*s >= '0' && *s <= '9') {
            v += (float)(*s - '0') * place;
            place *= 0.1f;
            s++;
        }
    }
    return v;
}

/* ---- Main Entry Point (called from llm.f via CALL-NATIVE) -------------- */

static Transformer g_transformer;
static Tokenizer   g_tokenizer;
static int         g_prompt_tokens[256];
static char        g_line_buf[200];

__attribute__((section(".entry"), used, noinline))
const char *f64_main(struct llm_boot *boot)
{
    for (volatile char *p = __bss_start; p < __bss_end; p++)
        *p = 0;

    if (boot->version != 1)
        return "LLM: boot block version is not 1.";
    if ((uint8_t *)__bss_end > boot->image_limit)
        return "LLM: llm.bin + BSS exceeds image limit.";

    g_ksvc = boot->ksvc;
    arena_init(boot->heap_start, boot->heap_end);

    if (!load_transformer(&g_transformer, boot->model, boot->model_size))
        return "LLM: failed to load transformer model (check format/RAM).";

    if (!build_tokenizer(&g_tokenizer, boot->tok, boot->tok_size, g_transformer.config.vocab_size))
        return "LLM: failed to load tokenizer.bin.";

    ProbIndex *probindex = (ProbIndex *)arena_alloc((size_t)g_transformer.config.vocab_size * sizeof(ProbIndex));
    if (!probindex)
        return "LLM: out of heap memory for sampler.";

    /* Seed RNG from PIT ticks */
    g_rng_state = (*g_ksvc->ticks) * 6364136223846793005ULL + 1442695040888963407ULL;
    if (g_rng_state == 0) g_rng_state = 123456789ULL;

    float temp = 0.8f;
    float topp = 0.9f;
    int max_steps = g_transformer.config.seq_len;
    if (max_steps > 256) max_steps = 256;

    vga_clear();
    g_attr = ATTR_CYAN;
    vga_puts("=== f64OS Bare-Metal Llama 2 Transformer Engine ===\n");
    g_attr = ATTR_GRAY;
    vga_puts("Model: ");
    for (uint64_t i = 0; i < boot->model_name_len; i++)
        vga_putc(boot->model_name[i]);
    vga_puts(g_transformer.weights.is_q8 ? " [Q8_0]" : " [FP32]");
    vga_puts("  dim="); vga_put_int(g_transformer.config.dim);
    vga_puts(" layers="); vga_put_int(g_transformer.config.n_layers);
    vga_puts(" heads="); vga_put_int(g_transformer.config.n_heads);
    vga_puts(" vocab="); vga_put_int(g_transformer.config.vocab_size);
    vga_putc('\n');
    vga_puts("Commands: /temp <0.0..1.5>  /steps <16..256>  /clear  /quit  (ESC stops gen)\n\n");

    for (;;) {
        g_attr = ATTR_YELLOW;
        vga_puts("Prompt> ");
        g_attr = ATTR_WHITE;

        int n = read_prompt_line(g_line_buf, sizeof(g_line_buf));
        if (n < 0)
            break;
        if (n == 0)
            continue;

        if (c_strcmp(g_line_buf, "/quit") == 0 || c_strcmp(g_line_buf, "quit") == 0)
            break;
        if (c_strcmp(g_line_buf, "/clear") == 0) {
            vga_clear();
            continue;
        }
        if (c_strncmp(g_line_buf, "/temp ", 6) == 0) {
            temp = parse_float(g_line_buf + 6);
            if (temp < 0.0f) temp = 0.0f;
            if (temp > 2.0f) temp = 2.0f;
            g_attr = ATTR_GRAY;
            vga_puts("Temperature set to ");
            vga_put_fixed1(m_roundf(temp * 10.0f));
            vga_putc('\n');
            continue;
        }
        if (c_strncmp(g_line_buf, "/steps ", 7) == 0) {
            int st = parse_int(g_line_buf + 7);
            if (st < 8) st = 8;
            if (st > g_transformer.config.seq_len) st = g_transformer.config.seq_len;
            max_steps = st;
            g_attr = ATTR_GRAY;
            vga_puts("Max steps set to ");
            vga_put_int(max_steps);
            vga_putc('\n');
            continue;
        }

        /* Encode prompt and run autoregressive generation */
        int num_prompt = 0;
        encode_prompt(&g_tokenizer, g_line_buf, g_prompt_tokens, &num_prompt, 250);
        if (num_prompt < 1)
            continue;

        /* Re-seed lightly per prompt */
        g_rng_state ^= (*g_ksvc->ticks) + 0x9E3779B97F4A7C15ULL;

        int token = g_prompt_tokens[0];
        int pos = 0;
        int next = 0;
        int aborted = 0;
        uint64_t t_start = *g_ksvc->ticks;

        g_attr = ATTR_WHITE;
        while (pos < max_steps) {
            float *logits = forward(&g_transformer, token, pos);

            if (pos < num_prompt - 1) {
                next = g_prompt_tokens[pos + 1];
            } else {
                next = sample_token(logits, g_transformer.config.vocab_size, temp, topp, probindex);
            }
            pos++;

            /* Stop on BOS (1) or EOS (2) after prompt finishes */
            if (pos >= num_prompt && (next == 1 || next == 2))
                break;

            const char *piece = decode_token(&g_tokenizer, token, next);
            vga_puts_wrap(piece);
            token = next;

            /* Allow ESC to interrupt generation immediately */
            int ch = kbd_poll_char();
            if (ch == 27) {
                aborted = 1;
                break;
            }
        }

        uint64_t dt_ticks = (*g_ksvc->ticks) - t_start;
        if (dt_ticks == 0) dt_ticks = 1;
        /* PIT runs at 18.2065 Hz (~54.925 ms/tick) */
        int64_t tenths_sec = (int64_t)((dt_ticks * 10000ULL) / 18207ULL);
        int64_t tok_s_tenths = (int64_t)(((uint64_t)pos * 182065ULL) / (dt_ticks * 1000ULL));

        vga_putc('\n');
        g_attr = aborted ? ATTR_RED : ATTR_GREEN;
        vga_puts(aborted ? "[Stopped: " : "[");
        vga_put_int(pos);
        vga_puts(" tokens in ");
        vga_put_fixed1(tenths_sec);
        vga_puts("s = ");
        vga_put_fixed1(tok_s_tenths);
        vga_puts(" tok/s]\n\n");
    }

    g_attr = ATTR_WHITE;
    vga_clear();
    return NULL;
}
