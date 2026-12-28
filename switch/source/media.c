// The NDK's media library. There is no codec: creating one answers NULL, as
// AMediaCodec does for a type the device lacks, and every other codec call then
// has no object to work on. AMediaFormat is only a dictionary, and works.
#include "witchbrew.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { INVALID_OBJECT = -10003 };

static void* no_codec(const char* mime) {
    logf_("no media codec for %s", mime ? mime : "(null)");
    return NULL;
}
static int64_t no_object(void) { return INVALID_OBJECT; }
static void* no_buffer(void) { return NULL; }
static int codec_delete(void* c) { return c ? INVALID_OBJECT : 0; }

// Video frames come from a codec, so there is no reader for them, no image and
// no buffer behind one.
static int no_reader(int w, int h, int format, uint64_t usage, int most, void** out) {
    logf_("no image reader for %dx%d", w, h);
    if (out) *out = NULL;
    return -10002;  // AMEDIA_ERROR_UNSUPPORTED
}
static void no_release(void* p) {}

typedef struct Entry {
    struct Entry* next;
    enum { INT32, FLOAT, STRING, BUFFER } type;
    int32_t i;
    float f;
    size_t size;
    void* data;
    char key[];
} Entry;
typedef struct { Entry* first; char* text; } Format;

static void entry_free(Entry* e) { free(e->data), free(e); }
static Entry** find(Format* f, const char* key) {
    Entry** e = &f->first;
    while (*e && strcmp((*e)->key, key)) e = &(*e)->next;
    return e;
}
static void put(Format* f, const char* key, int type, int32_t i, float v, const void* data, size_t size) {
    if (!f || !key) return;
    size_t n = strlen(key) + 1;
    Entry* e = calloc(1, sizeof *e + n);
    void* copy = data ? malloc(size ? size : 1) : NULL;
    if (!e || (data && !copy)) fatal_("no memory for a media format");
    memcpy(e->key, key, n);
    if (data) memcpy(copy, data, size);
    e->type = type, e->i = i, e->f = v, e->data = copy, e->size = size;
    Entry **at = find(f, key), *old = *at;
    e->next = old ? old->next : NULL;
    *at = e;
    if (old) entry_free(old);
}
static void* f_new(void) { return calloc(1, sizeof(Format)); }
static int f_delete(Format* f) {
    if (!f) return 0;
    for (Entry *e = f->first, *next; e; e = next) next = e->next, entry_free(e);
    free(f->text), free(f);
    return 0;
}
static void f_set_int(Format* f, const char* k, int32_t v) { put(f, k, INT32, v, 0, NULL, 0); }
static void f_set_float(Format* f, const char* k, float v) { put(f, k, FLOAT, 0, v, NULL, 0); }
static void f_set_string(Format* f, const char* k, const char* v) { put(f, k, STRING, 0, 0, v ? v : "", v ? strlen(v) + 1 : 1); }
static void f_set_buffer(Format* f, const char* k, const void* p, size_t n) { put(f, k, BUFFER, 0, 0, p ? p : "", p ? n : 0); }
static bool f_get_int(Format* f, const char* k, int32_t* out) {
    Entry* e = f && k ? *find(f, k) : NULL;
    return e && e->type == INT32 && (out ? *out = e->i : 0, true);
}
static bool f_get_buffer(Format* f, const char* k, void** p, size_t* n) {
    Entry* e = f && k ? *find(f, k) : NULL;
    return e && e->type == BUFFER && (*p = e->data, *n = e->size, true);
}
static const char* f_string(Format* f) {
    if (!f) return NULL;
    size_t cap = 1, n = 0;
    for (Entry* e = f->first; e; e = e->next) cap += strlen(e->key) + 64 + (e->type == STRING ? e->size : 0);
    free(f->text);
    if (!(f->text = malloc(cap))) return NULL;
    f->text[0] = 0;
    for (Entry* e = f->first; e; e = e->next) {
        n += snprintf(f->text + n, cap - n, "%s%s: ", n ? ", " : "", e->key);
        n += e->type == INT32   ? snprintf(f->text + n, cap - n, "int32(%d)", (int)e->i)
             : e->type == FLOAT ? snprintf(f->text + n, cap - n, "float(%g)", (double)e->f)
             : e->type == STRING ? snprintf(f->text + n, cap - n, "string(%s)", (char*)e->data)
                                 : snprintf(f->text + n, cap - n, "data(%zu bytes)", e->size);
    }
    return f->text;
}

#define KEY(n, v) static const char* const KEY_##n = v
KEY(BIT_RATE, "bitrate");
KEY(CHANNEL_COUNT, "channel-count");
KEY(COLOR_FORMAT, "color-format");
KEY(FRAME_RATE, "frame-rate");
KEY(HEIGHT, "height");
KEY(I_FRAME_INTERVAL, "i-frame-interval");
KEY(MIME, "mime");
KEY(SAMPLE_RATE, "sample-rate");
KEY(STRIDE, "stride");
KEY(WIDTH, "width");

#define A(name, f) {name, (const void*)(f)}
static const struct { const char* name; const void* p; } g_table[] = {
    A("AMediaCodec_createDecoderByType", no_codec), A("AMediaCodec_createEncoderByType", no_codec),
    A("AMediaCodec_createCodecByName", no_codec), A("AImageReader_newWithUsage", no_reader),
    A("AImageReader_getWindow", no_object), A("AImageReader_acquireNextImage", no_object),
    A("AImageReader_delete", no_release), A("AImage_getTimestamp", no_object), A("AImage_getHardwareBuffer", no_object),
    A("AImage_delete", no_release), A("AHardwareBuffer_acquire", no_release), A("AHardwareBuffer_release", no_release),
    A("AMediaCodec_configure", no_object), A("AMediaCodec_start", no_object), A("AMediaCodec_stop", no_object),
    A("AMediaCodec_flush", no_object), A("AMediaCodec_delete", codec_delete),
    A("AMediaCodec_dequeueInputBuffer", no_object), A("AMediaCodec_dequeueOutputBuffer", no_object),
    A("AMediaCodec_queueInputBuffer", no_object), A("AMediaCodec_releaseOutputBuffer", no_object),
    A("AMediaCodec_getInputBuffer", no_buffer), A("AMediaCodec_getOutputBuffer", no_buffer),
    A("AMediaCodec_getOutputFormat", no_buffer),
    A("AMediaFormat_new", f_new), A("AMediaFormat_delete", f_delete), A("AMediaFormat_toString", f_string),
    A("AMediaFormat_setInt32", f_set_int), A("AMediaFormat_setFloat", f_set_float),
    A("AMediaFormat_setString", f_set_string), A("AMediaFormat_setBuffer", f_set_buffer),
    A("AMediaFormat_getInt32", f_get_int), A("AMediaFormat_getBuffer", f_get_buffer),
    A("AMEDIAFORMAT_KEY_BIT_RATE", &KEY_BIT_RATE), A("AMEDIAFORMAT_KEY_CHANNEL_COUNT", &KEY_CHANNEL_COUNT),
    A("AMEDIAFORMAT_KEY_COLOR_FORMAT", &KEY_COLOR_FORMAT), A("AMEDIAFORMAT_KEY_FRAME_RATE", &KEY_FRAME_RATE),
    A("AMEDIAFORMAT_KEY_HEIGHT", &KEY_HEIGHT), A("AMEDIAFORMAT_KEY_I_FRAME_INTERVAL", &KEY_I_FRAME_INTERVAL),
    A("AMEDIAFORMAT_KEY_MIME", &KEY_MIME), A("AMEDIAFORMAT_KEY_SAMPLE_RATE", &KEY_SAMPLE_RATE),
    A("AMEDIAFORMAT_KEY_STRIDE", &KEY_STRIDE), A("AMEDIAFORMAT_KEY_WIDTH", &KEY_WIDTH),
};
void* media_lookup(const char* name) {
    for (size_t i = 0; i < sizeof g_table / sizeof *g_table; i++)
        if (!strcmp(g_table[i].name, name)) return (void*)g_table[i].p;
    return NULL;
}
