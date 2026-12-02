#ifndef ENGINE_BYTES_H
#define ENGINE_BYTES_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Packing numbers into bytes and reading them back, for network messages and save files.
//
// Every value is written little-endian one byte at a time, so the result is the same on
// every machine whatever its own byte order. Nothing ever writes or reads past the buffer:
// the first overflow clears 'ok' and every later call does nothing. So you can write or read
// a whole message, then check 'ok' once at the end instead of after every field.

typedef struct {
    uint8_t *buf;
    int      cap;    // bytes available
    int      len;    // bytes written so far
    bool     ok;     // false after any overflow
} ByteWriter;

typedef struct {
    const uint8_t *buf;
    int            len;   // bytes available
    int            pos;   // bytes read so far
    bool           ok;    // false after any attempt to read past the end
} ByteReader;

static inline ByteWriter Bytes_Writer(void *buf, int cap) {
    ByteWriter w = { (uint8_t *)buf, cap, 0, true };
    return w;
}

static inline ByteReader Bytes_Reader(const void *buf, int len) {
    ByteReader r = { (const uint8_t *)buf, len, 0, true };
    return r;
}

// ---------- Writing ----------

static inline void Bytes_PutU8(ByteWriter *w, uint8_t v) {
    if (!w->ok || w->len + 1 > w->cap) { w->ok = false; return; }
    w->buf[w->len++] = v;
}

static inline void Bytes_PutU16(ByteWriter *w, uint16_t v) {
    Bytes_PutU8(w, (uint8_t)(v & 0xFF));
    Bytes_PutU8(w, (uint8_t)(v >> 8));
}

static inline void Bytes_PutU32(ByteWriter *w, uint32_t v) {
    Bytes_PutU16(w, (uint16_t)(v & 0xFFFF));
    Bytes_PutU16(w, (uint16_t)(v >> 16));
}

static inline void Bytes_PutI32(ByteWriter *w, int32_t v) { Bytes_PutU32(w, (uint32_t)v); }

static inline void Bytes_PutF32(ByteWriter *w, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);          // the float's bit pattern, sent as a plain number
    Bytes_PutU32(w, u);
}

static inline void Bytes_PutBytes(ByteWriter *w, const void *data, int n) {
    if (!w->ok || n < 0 || w->len + n > w->cap) { w->ok = false; return; }
    memcpy(w->buf + w->len, data, (size_t)n);
    w->len += n;
}

// A short string: one length byte, then the characters (no terminating zero)
static inline void Bytes_PutString(ByteWriter *w, const char *s) {
    size_t n = strlen(s);
    if (n > 255) { w->ok = false; return; }
    Bytes_PutU8(w, (uint8_t)n);
    Bytes_PutBytes(w, s, (int)n);
}

// ---------- Reading ----------

static inline uint8_t Bytes_U8(ByteReader *r) {
    if (!r->ok || r->pos + 1 > r->len) { r->ok = false; return 0; }
    return r->buf[r->pos++];
}

static inline uint16_t Bytes_U16(ByteReader *r) {
    uint16_t lo = Bytes_U8(r);
    uint16_t hi = Bytes_U8(r);
    return (uint16_t)(lo | (hi << 8));
}

static inline uint32_t Bytes_U32(ByteReader *r) {
    uint32_t lo = Bytes_U16(r);
    uint32_t hi = Bytes_U16(r);
    return lo | (hi << 16);
}

static inline int32_t Bytes_I32(ByteReader *r) { return (int32_t)Bytes_U32(r); }

static inline float Bytes_F32(ByteReader *r) {
    uint32_t u = Bytes_U32(r);
    float v;
    memcpy(&v, &u, 4);
    return v;                   // may be NaN or infinite: callers check what they accept
}

static inline void Bytes_Get(ByteReader *r, void *out, int n) {
    if (!r->ok || n < 0 || r->pos + n > r->len) { r->ok = false; return; }
    memcpy(out, r->buf + r->pos, (size_t)n);
    r->pos += n;
}

// Reads a string written by Bytes_PutString into out (always zero-terminated).
// Fails (ok = false) if it does not fit in out_cap - 1 characters.
static inline void Bytes_String(ByteReader *r, char *out, int out_cap) {
    int n = Bytes_U8(r);
    if (!r->ok || n >= out_cap) { r->ok = false; out[0] = '\0'; return; }
    Bytes_Get(r, out, n);
    out[r->ok ? n : 0] = '\0';
}

// True if everything was read correctly and nothing is left over: a well-formed message
static inline bool Bytes_Done(const ByteReader *r) { return r->ok && r->pos == r->len; }

#endif
