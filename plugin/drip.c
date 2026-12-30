// The VST3 side of drip. All the sound and every pixel come from the Blood core; this file only
// speaks the host's language: it passes on notes, parameters and time, and asks for samples.
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "drip.h"
#include "vst3_c_api.h"
#include "window.h"

#if defined(__SSE__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

#define CALL SMTG_STDMETHODCALLTYPE
#define OK Steinberg_kResultOk
#define NO Steinberg_kResultFalse
#define OF(type, field, p) ((type *)((char *)(p) - offsetof(type, field)))

typedef Steinberg_tresult Result;
typedef Steinberg_int32 i32;

enum {
    PARAMS = 74, OLD_PARAMS = 58, P_PRESET = 39,
    // These only carry MIDI controllers to the sound, so hosts hide them.
    MIDI_BEND = 100, MIDI_PEDAL, MIDI_OFF, MIDI_PROGRAM, MIDI_END,
    // Then one for each controller of each channel.
    CC_FIRST = 1000, CCS = 131, CC_END = CC_FIRST + 16 * CCS, CC_BEND = 129, CC_PROGRAM = 130,
    EARLY_PARAMS = PARAMS + (MIDI_END - MIDI_BEND), ALL_PARAMS = EARLY_PARAMS + 16 * CCS,
    SETTINGS = 144, S_CHANNEL = 0, QUEUES = 128,
    TELEMETRY = 392, RECTS = 512, NOTES = 64,
    WIDTH = 1200, HEIGHT = 820,
};

static const Steinberg_TUID DRIP_ID = SMTG_INLINE_UID(0x6472E9A1, 0x51D84C0B, 0xB1D0D1A5, 0x7A5E0D01);

static bool same(const char *a, const char *b) { return memcmp(a, b, 16) == 0; }

static void wide(Steinberg_char16 *out, const char *text, int room) {
    int i = 0;
    for (; text[i] && i < room - 1; i++) out[i] = (Steinberg_char16)(unsigned char)text[i];
    out[i] = 0;
}

static float clean(double v) { return v >= 0.0 ? (v > 1.0 ? 1.0f : (float)v) : 0.0f; }

// ---- the plugin

typedef struct Drip {
    // What the host holds is a pointer to one of these.
    Steinberg_Vst_IComponentVtbl *component;
    Steinberg_Vst_IAudioProcessorVtbl *processor;
    Steinberg_Vst_IEditControllerVtbl *controller;
    Steinberg_Vst_IMidiMappingVtbl *midi;
    Steinberg_Vst_IProcessContextRequirementsVtbl *needs;
    Steinberg_Vst_IUnitInfoVtbl *units;
    atomic_uint refs;

    drip_Engine *engine;
    double rate;
    drip_Midi *ears;             // what MIDI means; only the audio thread touches it
    uint32_t moved[CCS * 16 / 32 + 1]; // controllers the host has moved so far
    uint32_t since;              // samples since the last telemetry

    _Atomic float values[PARAMS];
    atomic_bool dirty[PARAMS]; // changed on the panel or by a loaded project
    atomic_bool active;
    atomic_int skin; // how the panel looks; the sound never sees it

    // The settings, on their way to the sound and, when a knob was taught, back to the panel.
    atomic_int rules[SETTINGS];
    atomic_bool ruled[SETTINGS], any_ruled;
    atomic_bool taught[SETTINGS], any_taught;
    atomic_int learn; // the parameter that waits for a knob, -1 for none, -2 for nothing new
    atomic_uint heard;
    atomic_bool turned[PARAMS], any_turned; // moved by a knob, for the panel to show

    // Notes played on the panel, on their way to the sound.
    struct { int note; float velocity; } notes[NOTES];
    atomic_uint note_in, note_out;

    atomic_flag looking; // guards `telemetry`; the audio thread never waits for it
    float telemetry[TELEMETRY];

    Steinberg_Vst_IComponentHandler *handler;
    Editor *editor;
    int width, height; // how big the window was last time
} Drip;

static void look(Drip *d) {
    if (atomic_flag_test_and_set_explicit(&d->looking, memory_order_acquire)) return;
    drip_telemetry(d->engine, d->telemetry, TELEMETRY);
    atomic_flag_clear_explicit(&d->looking, memory_order_release);
}

// Does what MIDI came to mean, and tells the panel and the host of the knobs that moved.
static void hear(Drip *d, struct Steinberg_Vst_ProcessData *data, i32 at) {
    float out[2];
    for (int kind; (kind = drip_midi_poll(d->ears, out, 2)) != 0;) {
        int id = (int)out[0];
        if (kind == 11) {
            atomic_store(&d->rules[id], (int)out[1]);
            atomic_store(&d->taught[id], true);
            atomic_store(&d->any_taught, true);
            continue;
        }
        drip_midi_apply(d->engine, kind, id, out[1]);
        if (kind != 1 && kind != 10) continue;
        atomic_store_explicit(&d->values[id], out[1], memory_order_relaxed);
        atomic_store(&d->turned[id], true);
        atomic_store(&d->any_turned, true);
        struct Steinberg_Vst_IParameterChanges *c = data ? data->outputParameterChanges : NULL;
        Steinberg_Vst_ParamID tag = (uint32_t)id;
        i32 index = 0;
        struct Steinberg_Vst_IParamValueQueue *q = c ? c->lpVtbl->addParameterData(c, &tag, &index) : NULL;
        if (q) q->lpVtbl->addPoint(q, at, out[1], &index);
    }
}

static void wake(Drip *d) {
    memset(d->engine, 0, sizeof *d->engine);
    drip_engine_init(d->engine, (float)d->rate);
    memset(d->ears, 0, sizeof *d->ears);
    drip_midi_init(d->ears);
    memset(d->moved, 0, sizeof d->moved);
    for (int i = 0; i < SETTINGS; i++) {
        atomic_store(&d->ruled[i], false);
        drip_midi_set(d->ears, i, atomic_load(&d->rules[i]));
    }
    for (int i = 0; i < PARAMS; i++) {
        atomic_store(&d->dirty[i], false);
        drip_param(d->engine, i, atomic_load(&d->values[i]));
        drip_midi_param(d->ears, i, atomic_load(&d->values[i]));
    }
    hear(d, NULL, 0);
    atomic_store(&d->note_out, atomic_load(&d->note_in));
    d->since = 0;
    look(d);
}

// What the panel changed since the last block.
static void catch_up(Drip *d) {
    for (int i = 0; i < PARAMS; i++) {
        if (atomic_exchange_explicit(&d->dirty[i], false, memory_order_acquire)) {
            float v = atomic_load_explicit(&d->values[i], memory_order_relaxed);
            drip_param(d->engine, i, v);
            drip_midi_param(d->ears, i, v);
        }
    }
    if (atomic_exchange(&d->any_ruled, false)) {
        for (int i = 0; i < SETTINGS; i++) {
            if (atomic_exchange(&d->ruled[i], false)) drip_midi_set(d->ears, i, atomic_load(&d->rules[i]));
        }
    }
    int learn = atomic_exchange(&d->learn, -2);
    if (learn != -2) drip_midi_learn(d->ears, learn);
    unsigned out = atomic_load_explicit(&d->note_out, memory_order_relaxed);
    unsigned in = atomic_load_explicit(&d->note_in, memory_order_acquire);
    for (; out != in; out++) drip_note(d->engine, d->notes[out % NOTES].note, d->notes[out % NOTES].velocity);
    atomic_store_explicit(&d->note_out, out, memory_order_release);
}

// A parameter or a controller reaches the sound.
static void turn(Drip *d, uint32_t id, double value) {
    if (id < PARAMS) {
        atomic_store_explicit(&d->values[id], clean(value), memory_order_relaxed);
        drip_param(d->engine, (int)id, clean(value));
        drip_midi_param(d->ears, (int)id, clean(value));
        return;
    }
    if (id >= CC_FIRST && id < CC_END) {
        uint32_t which = id - CC_FIRST, bit = 1u << (which % 32), *moved = &d->moved[which / 32];
        int cc = (int)(which % CCS);
        // Some hosts begin by sending every parameter where it already rests. That is no hand on a knob.
        if (!(*moved & bit) && cc != CC_PROGRAM && (cc < 120 || cc > 127) && value == (cc == CC_BEND ? 0.5 : 0.0)) return;
        *moved |= bit;
        drip_midi_control(d->ears, (int)which / CCS, cc, clean(value));
        return;
    }
    // These have no channel, so they come from one that is heard.
    int only = drip_midi_get(d->ears, S_CHANNEL), channel = only > 0 ? only - 1 : 0;
    if (id == MIDI_BEND) drip_midi_control(d->ears, channel, CC_BEND, clean(value));
    if (id == MIDI_PROGRAM) drip_midi_control(d->ears, channel, CC_PROGRAM, clean(value));
    for (int c = 0; id == MIDI_PEDAL && c < 16; c++) drip_midi_control(d->ears, c, 64, clean(value));
    if (id == MIDI_OFF && value > 0) drip_midi_control(d->ears, channel, 120, 0);
}

static Result drip_query(Drip *d, const Steinberg_TUID iid, void **out) {
    if (!out) return Steinberg_kInvalidArgument;
    *out = NULL;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPluginBase_iid) || same(iid, Steinberg_Vst_IComponent_iid)) *out = &d->component;
    else if (same(iid, Steinberg_Vst_IAudioProcessor_iid)) *out = &d->processor;
    else if (same(iid, Steinberg_Vst_IEditController_iid)) *out = &d->controller;
    else if (same(iid, Steinberg_Vst_IMidiMapping_iid)) *out = &d->midi;
    else if (same(iid, Steinberg_Vst_IProcessContextRequirements_iid)) *out = &d->needs;
    else if (same(iid, Steinberg_Vst_IUnitInfo_iid)) *out = &d->units;
    if (!*out) return Steinberg_kNoInterface;
    atomic_fetch_add(&d->refs, 1);
    return OK;
}

static void let_go_of_handler(Drip *d) {
    if (d->handler) d->handler->lpVtbl->release(d->handler);
    d->handler = NULL;
}

static uint32_t drip_release(Drip *d) {
    uint32_t left = atomic_fetch_sub(&d->refs, 1) - 1;
    if (left == 0) {
        let_go_of_handler(d);
        free(d->engine);
        free(d->ears);
        free(d);
    }
    return left;
}

#define UNKNOWN(name, field) \
    static Result CALL name##_query(void *p, const Steinberg_TUID iid, void **out) { return drip_query(OF(Drip, field, p), iid, out); } \
    static Steinberg_uint32 CALL name##_add(void *p) { return atomic_fetch_add(&OF(Drip, field, p)->refs, 1) + 1; } \
    static Steinberg_uint32 CALL name##_release(void *p) { return drip_release(OF(Drip, field, p)); }

UNKNOWN(component, component)
UNKNOWN(processor, processor)
UNKNOWN(controller, controller)
UNKNOWN(midi, midi)
UNKNOWN(needs, needs)
UNKNOWN(units, units)

// ---- component

static Result CALL component_initialize(void *p, struct Steinberg_FUnknown *host) { (void)p, (void)host; return OK; }
static Result CALL component_terminate(void *p) { let_go_of_handler(OF(Drip, component, p)); return OK; }
static Result CALL component_controller_id(void *p, Steinberg_TUID id) { (void)p, (void)id; return Steinberg_kNotImplemented; }
static Result CALL component_io_mode(void *p, Steinberg_Vst_IoMode mode) { (void)p, (void)mode; return Steinberg_kNotImplemented; }

static bool has_bus(Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir) {
    return (type == Steinberg_Vst_MediaTypes_kAudio && dir == Steinberg_Vst_BusDirections_kOutput)
        || (type == Steinberg_Vst_MediaTypes_kEvent && dir == Steinberg_Vst_BusDirections_kInput);
}

static i32 CALL component_bus_count(void *p, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir) { (void)p; return has_bus(type, dir); }

static Result CALL component_bus_info(void *p, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir, i32 index, struct Steinberg_Vst_BusInfo *bus) {
    (void)p;
    if (!bus || index != 0 || !has_bus(type, dir)) return Steinberg_kInvalidArgument;
    bool audio = type == Steinberg_Vst_MediaTypes_kAudio;
    bus->mediaType = type;
    bus->direction = dir;
    bus->channelCount = audio ? 2 : 16;
    wide(bus->name, audio ? "out" : "notes", 128);
    bus->busType = Steinberg_Vst_BusTypes_kMain;
    bus->flags = Steinberg_Vst_BusInfo_BusFlags_kDefaultActive;
    return OK;
}

static Result CALL component_routing(void *p, struct Steinberg_Vst_RoutingInfo *in, struct Steinberg_Vst_RoutingInfo *out) { (void)p, (void)in, (void)out; return Steinberg_kNotImplemented; }

static Result CALL component_activate_bus(void *p, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir, i32 index, Steinberg_TBool on) {
    (void)p, (void)on;
    return index == 0 && has_bus(type, dir) ? OK : Steinberg_kInvalidArgument;
}

static Result CALL component_active(void *p, Steinberg_TBool on) {
    Drip *d = OF(Drip, component, p);
    atomic_store(&d->active, false);
    wake(d);
    atomic_store(&d->active, on != 0);
    return OK;
}

// A saved sound is "drip", the number of values, then each value as a little-endian float.
static bool move_all(struct Steinberg_IBStream *s, unsigned char *bytes, i32 n, bool write) {
    while (n > 0) {
        i32 done = 0;
        Result r = write ? s->lpVtbl->write(s, bytes, n, &done) : s->lpVtbl->read(s, bytes, n, &done);
        if (r != OK || done <= 0 || done > n) return false;
        bytes += done;
        n -= done;
    }
    return true;
}

static void put32(unsigned char *out, uint32_t v) { for (int i = 0; i < 4; i++) out[i] = (unsigned char)(v >> (8 * i)); }
static uint32_t get32(const unsigned char *in) { return in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24; }

static void editor_param(Editor *e, int id, float value);
static void editor_skin(Editor *e, int skin);
static void editor_rule(Editor *e, int id, int value);

static void rule(Drip *d, int id, int value) {
    atomic_store(&d->rules[id], value);
    atomic_store(&d->ruled[id], true);
    atomic_store(&d->any_ruled, true);
}

// A project keeps "drip", how many parameters follow, those, the skin, how many settings follow,
// and those.
static Result CALL component_get_state(void *p, struct Steinberg_IBStream *s) {
    Drip *d = OF(Drip, component, p);
    if (!s) return Steinberg_kInvalidArgument;
    unsigned char bytes[8 + PARAMS * 4 + 8 + SETTINGS * 4] = "drip";
    put32(bytes + 4, PARAMS);
    for (int i = 0; i < PARAMS; i++) {
        float v = atomic_load(&d->values[i]);
        uint32_t bits;
        memcpy(&bits, &v, 4);
        put32(bytes + 8 + i * 4, bits);
    }
    unsigned char *rest = bytes + 8 + PARAMS * 4;
    put32(rest, (uint32_t)atomic_load(&d->skin));
    put32(rest + 4, SETTINGS);
    for (int i = 0; i < SETTINGS; i++) put32(rest + 8 + i * 4, (uint32_t)atomic_load(&d->rules[i]));
    return move_all(s, bytes, sizeof bytes, true) ? OK : NO;
}

static Result CALL component_set_state(void *p, struct Steinberg_IBStream *s) {
    Drip *d = OF(Drip, component, p);
    if (!s) return Steinberg_kInvalidArgument;
    unsigned char bytes[8 + PARAMS * 4];
    if (!move_all(s, bytes, 8, false) || memcmp(bytes, "drip", 4) != 0) return NO;
    uint32_t all = get32(bytes + 4), n = all > PARAMS ? PARAMS : all; // a later drip may save more
    if (!move_all(s, bytes + 8, (i32)n * 4, false)) return NO;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t bits = get32(bytes + 8 + i * 4);
        float v;
        memcpy(&v, &bits, 4);
        atomic_store(&d->values[i], clean(v));
        atomic_store(&d->dirty[i], true);
        editor_param(d->editor, (int)i, clean(v));
    }
    if (all == OLD_PARAMS) {
        // Before the library there were 16 sounds and fewer parameters. The new ones rest.
        float rest[PARAMS];
        drip_preset(0, rest, PARAMS);
        rest[P_PRESET] = floorf(atomic_load(&d->values[P_PRESET]) * 15 + 0.5f) / 1023;
        for (int i = P_PRESET; i < PARAMS; i = i < OLD_PARAMS ? OLD_PARAMS : i + 1) {
            atomic_store(&d->values[i], rest[i]);
            atomic_store(&d->dirty[i], true);
            editor_param(d->editor, i, rest[i]);
        }
    }
    // The first drip had no skins, so its projects end here.
    unsigned char skin[4], more[SETTINGS * 4];
    bool goes_on = all == n && move_all(s, skin, 4, false) && get32(skin) < 64;
    if (goes_on) {
        atomic_store(&d->skin, (int)get32(skin));
        editor_skin(d->editor, (int)get32(skin));
    }
    // The settings came after that. Without them, they rest.
    uint32_t kept = goes_on && move_all(s, skin, 4, false) ? get32(skin) : 0;
    if (kept > SETTINGS) kept = SETTINGS;
    if (kept && !move_all(s, more, (i32)kept * 4, false)) kept = 0;
    for (int i = 0; i < SETTINGS; i++) {
        int v = (uint32_t)i < kept ? (int)get32(more + i * 4) : drip_setting_rest(i);
        rule(d, i, v);
        editor_rule(d->editor, i, v);
    }
    return OK;
}

static Steinberg_Vst_IComponentVtbl COMPONENT = {
    component_query, component_add, component_release, component_initialize, component_terminate,
    component_controller_id, component_io_mode, component_bus_count, component_bus_info, component_routing,
    component_activate_bus, component_active, component_set_state, component_get_state,
};

// ---- processor

static Result CALL processor_set_buses(void *p, Steinberg_Vst_SpeakerArrangement *in, i32 ins, Steinberg_Vst_SpeakerArrangement *out, i32 outs) {
    (void)p, (void)in;
    return ins == 0 && outs == 1 && out && out[0] == Steinberg_Vst_SpeakerArr_kStereo ? OK : NO;
}

static Result CALL processor_get_bus(void *p, Steinberg_Vst_BusDirection dir, i32 index, Steinberg_Vst_SpeakerArrangement *arr) {
    (void)p;
    if (!arr || dir != Steinberg_Vst_BusDirections_kOutput || index != 0) return Steinberg_kInvalidArgument;
    *arr = Steinberg_Vst_SpeakerArr_kStereo;
    return OK;
}

static Result CALL processor_sample_size(void *p, i32 size) { (void)p; return size == Steinberg_Vst_SymbolicSampleSizes_kSample32 ? OK : NO; }
static Steinberg_uint32 CALL processor_latency(void *p) { (void)p; return 0; }

static Result CALL processor_setup(void *p, struct Steinberg_Vst_ProcessSetup *setup) {
    Drip *d = OF(Drip, processor, p);
    if (!setup || atomic_load(&d->active) || !(setup->sampleRate >= 8000 && setup->sampleRate <= 384000)) return NO;
    if (setup->symbolicSampleSize != Steinberg_Vst_SymbolicSampleSizes_kSample32) return NO;
    d->rate = setup->sampleRate;
    return OK;
}

static Result CALL processor_processing(void *p, Steinberg_TBool on) { (void)p, (void)on; return OK; }

static void time_passes(Drip *d, const struct Steinberg_Vst_ProcessContext *t) {
    if (!t) return;
    bool tempo = t->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid;
    bool place = t->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid;
    bool playing = t->state & Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying;
    float bpm = tempo && t->tempo > 1 ? (float)t->tempo : 0;
    drip_transport(d->engine, bpm, playing && place, place ? t->projectTimeMusic : 0);
}

static Result process(Drip *d, struct Steinberg_Vst_ProcessData *data) {
    float *left = NULL, *right = NULL;
    if (data->numOutputs > 0 && data->outputs && data->outputs[0].numChannels >= 2 && data->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32) {
        left = data->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32[0];
        right = data->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32[1];
        data->outputs[0].silenceFlags = 0;
    }
    time_passes(d, data->processContext);

    catch_up(d);
    hear(d, data, 0);

    struct Steinberg_Vst_IParamValueQueue *queues[QUEUES];
    i32 points[QUEUES] = {0};
    int queue_count = 0;
    if (data->inputParameterChanges) {
        struct Steinberg_Vst_IParameterChanges *c = data->inputParameterChanges;
        i32 n = c->lpVtbl->getParameterCount(c);
        for (i32 i = 0; i < n && i < ALL_PARAMS; i++) {
            struct Steinberg_Vst_IParamValueQueue *q = c->lpVtbl->getParameterData(c, i);
            if (!q) continue;
            if (queue_count < QUEUES) {
                queues[queue_count++] = q;
                continue;
            }
            // More than anyone can turn at once: go straight to where these end up.
            i32 when;
            double value;
            if (q->lpVtbl->getPoint(q, q->lpVtbl->getPointCount(q) - 1, &when, &value) != OK) continue;
            turn(d, q->lpVtbl->getParameterId(q), value);
            hear(d, data, 0);
        }
    }
    struct Steinberg_Vst_IEventList *events = data->inputEvents;
    i32 event_count = events ? events->lpVtbl->getEventCount(events) : 0, event_at = 0;

    // Render up to the next thing that happens, let it happen, and go on.
    i32 total = data->numSamples > 0 ? data->numSamples : 0, at = 0;
    for (;;) {
        i32 next = total;
        for (int i = 0; i < queue_count; i++) {
            struct Steinberg_Vst_IParamValueQueue *q = queues[i];
            i32 when;
            double value;
            for (; points[i] < q->lpVtbl->getPointCount(q); points[i]++) {
                if (q->lpVtbl->getPoint(q, points[i], &when, &value) != OK) continue;
                if (when > at && at < total) {
                    if (when < next) next = when;
                    break;
                }
                turn(d, q->lpVtbl->getParameterId(q), value);
                hear(d, data, at);
            }
        }
        for (; event_at < event_count; event_at++) {
            struct Steinberg_Vst_Event e;
            if (events->lpVtbl->getEvent(events, event_at, &e) != OK) continue;
            if (e.sampleOffset > at && at < total) {
                if (e.sampleOffset < next) next = e.sampleOffset;
                break;
            }
            if (e.type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent) drip_midi_note(d->ears, e.Steinberg_Vst_Event_noteOn.channel, e.Steinberg_Vst_Event_noteOn.pitch, e.Steinberg_Vst_Event_noteOn.velocity);
            if (e.type == Steinberg_Vst_Event_EventTypes_kNoteOffEvent) drip_midi_note(d->ears, e.Steinberg_Vst_Event_noteOff.channel, e.Steinberg_Vst_Event_noteOff.pitch, 0);
            if (e.type == Steinberg_Vst_Event_EventTypes_kPolyPressureEvent) drip_midi_pressure(d->ears, e.Steinberg_Vst_Event_polyPressure.channel, e.Steinberg_Vst_Event_polyPressure.pitch, e.Steinberg_Vst_Event_polyPressure.pressure);
            hear(d, data, at);
        }
        if (at >= total) break;
        if (left && right) drip_render(d->engine, left + at, (size_t)(next - at), right + at, (size_t)(next - at));
        at = next;
    }

    atomic_store_explicit(&d->heard, drip_midi_last(d->ears), memory_order_relaxed);
    d->since += (uint32_t)total;
    if (d->since > d->rate / 90) {
        d->since = 0;
        look(d);
    }
    return OK;
}

static Result CALL processor_process(void *p, struct Steinberg_Vst_ProcessData *data) {
    Drip *d = OF(Drip, processor, p);
    if (!data || !atomic_load(&d->active)) return NO;
    // Tiny numbers at the end of an echo are slow to work with, so round them to nothing.
#if defined(__SSE__) || defined(_M_X64)
    unsigned before = _mm_getcsr();
    _mm_setcsr(before | 0x8040);
#elif defined(__aarch64__)
    uint64_t before;
    __asm__ volatile("mrs %0, fpcr" : "=r"(before));
    __asm__ volatile("msr fpcr, %0" : : "r"(before | (1ull << 24)));
#endif
    Result r = process(d, data);
#if defined(__SSE__) || defined(_M_X64)
    _mm_setcsr(before);
#elif defined(__aarch64__)
    __asm__ volatile("msr fpcr, %0" : : "r"(before));
#endif
    return r;
}

static Steinberg_uint32 CALL processor_tail(void *p) { return (Steinberg_uint32)(OF(Drip, processor, p)->rate * 12); }

static Steinberg_Vst_IAudioProcessorVtbl PROCESSOR = {
    processor_query, processor_add, processor_release, processor_set_buses, processor_get_bus, processor_sample_size,
    processor_latency, processor_setup, processor_processing, processor_process, processor_tail,
};

static Steinberg_uint32 CALL needs_get(void *p) {
    (void)p;
    return Steinberg_Vst_IProcessContextRequirements_Flags_kNeedTempo
        | Steinberg_Vst_IProcessContextRequirements_Flags_kNeedProjectTimeMusic
        | Steinberg_Vst_IProcessContextRequirements_Flags_kNeedTransportState;
}

static Steinberg_Vst_IProcessContextRequirementsVtbl NEEDS = {needs_query, needs_add, needs_release, needs_get};

static Result CALL midi_get(void *p, i32 bus, Steinberg_int16 channel, Steinberg_Vst_CtrlNumber cc, Steinberg_Vst_ParamID *id) {
    (void)p;
    if (bus != 0 || !id || channel < 0 || channel > 15 || cc < 0 || cc >= CCS) return NO;
    *id = (uint32_t)(CC_FIRST + channel * CCS + cc);
    return OK;
}

static Steinberg_Vst_IMidiMappingVtbl MIDI = {midi_query, midi_add, midi_release, midi_get};

// ---- units: only there because hosts want a list of programs before they pass on a program change

static i32 CALL units_count(void *p) { (void)p; return 1; }

static Result CALL units_info(void *p, i32 index, struct Steinberg_Vst_UnitInfo *info) {
    (void)p;
    if (index != 0 || !info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    info->id = Steinberg_Vst_kRootUnitId;
    info->parentUnitId = Steinberg_Vst_kNoParentUnitId;
    wide(info->name, "drip", 128);
    info->programListId = MIDI_PROGRAM;
    return OK;
}

static Result CALL units_list(void *p, i32 index, struct Steinberg_Vst_ProgramListInfo *info) {
    (void)p;
    if (index != 0 || !info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    info->id = MIDI_PROGRAM;
    wide(info->name, "sounds", 128);
    info->programCount = 128;
    return OK;
}

// The names of the first bank and on. After a bank select the numbers mean other sounds.
static Result CALL units_program(void *p, Steinberg_Vst_ProgramListID list, i32 index, Steinberg_Vst_String128 name) {
    (void)p;
    if (list != MIDI_PROGRAM || index < 0 || index > 127 || !name) return Steinberg_kInvalidArgument;
    char text[64];
    text[drip_param_text(P_PRESET, (float)index / 1023, (uint8_t *)text, sizeof text - 1)] = 0;
    wide(name, text, 128);
    return OK;
}

static Result CALL units_attribute(void *p, Steinberg_Vst_ProgramListID list, i32 index, Steinberg_Vst_CString key, Steinberg_Vst_String128 out) { (void)p, (void)list, (void)index, (void)key, (void)out; return NO; }
static Result CALL units_has_names(void *p, Steinberg_Vst_ProgramListID list, i32 index) { (void)p, (void)list, (void)index; return NO; }
static Result CALL units_pitch_name(void *p, Steinberg_Vst_ProgramListID list, i32 index, Steinberg_int16 pitch, Steinberg_Vst_String128 out) { (void)p, (void)list, (void)index, (void)pitch, (void)out; return NO; }
static Steinberg_Vst_UnitID CALL units_selected(void *p) { (void)p; return Steinberg_Vst_kRootUnitId; }
static Result CALL units_select(void *p, Steinberg_Vst_UnitID id) { (void)p; return id == Steinberg_Vst_kRootUnitId ? OK : NO; }

static Result CALL units_by_bus(void *p, Steinberg_Vst_MediaType type, Steinberg_Vst_BusDirection dir, i32 bus, i32 channel, Steinberg_Vst_UnitID *id) {
    (void)p, (void)channel;
    if (!id || bus != 0 || !has_bus(type, dir)) return NO;
    *id = Steinberg_Vst_kRootUnitId;
    return OK;
}

static Result CALL units_data(void *p, i32 id, i32 index, struct Steinberg_IBStream *s) { (void)p, (void)id, (void)index, (void)s; return Steinberg_kNotImplemented; }

static Steinberg_Vst_IUnitInfoVtbl UNITS = {
    units_query, units_add, units_release, units_count, units_info, units_count, units_list, units_program,
    units_attribute, units_has_names, units_pitch_name, units_selected, units_select, units_by_bus, units_data,
};

// ---- controller

static Result CALL controller_initialize(void *p, struct Steinberg_FUnknown *host) { (void)p, (void)host; return OK; }
static Result CALL controller_terminate(void *p) { let_go_of_handler(OF(Drip, controller, p)); return OK; }
// The component has already saved and loaded everything there is.
static Result CALL controller_nothing(void *p, struct Steinberg_IBStream *s) { (void)p, (void)s; return OK; }
static i32 CALL controller_count(void *p) { (void)p; return ALL_PARAMS; }

static Result CALL controller_info(void *p, i32 index, struct Steinberg_Vst_ParameterInfo *info) {
    (void)p;
    if (!info || index < 0 || index >= ALL_PARAMS) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    if (index >= EARLY_PARAMS) {
        int which = index - EARLY_PARAMS, cc = which % CCS;
        char name[] = "midi 00 cc 000";
        name[5] = (char)('0' + (which / CCS + 1) / 10);
        name[6] = (char)('0' + (which / CCS + 1) % 10);
        name[11] = (char)('0' + cc / 100);
        name[12] = (char)('0' + cc / 10 % 10);
        name[13] = (char)('0' + cc % 10);
        info->id = (uint32_t)(CC_FIRST + which);
        wide(info->title, name, 128);
        info->defaultNormalizedValue = cc == CC_BEND ? 0.5 : 0;
        info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
        return OK;
    }
    if (index >= PARAMS) {
        static const char *const names[] = {"pitch bend", "pedal", "all notes off", "program"};
        info->id = (uint32_t)(MIDI_BEND + index - PARAMS);
        wide(info->title, names[index - PARAMS], 128);
        info->defaultNormalizedValue = info->id == MIDI_BEND ? 0.5 : 0;
        info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
        if (info->id == MIDI_PROGRAM) {
            info->stepCount = 127;
            info->flags |= Steinberg_Vst_ParameterInfo_ParameterFlags_kIsProgramChange | Steinberg_Vst_ParameterInfo_ParameterFlags_kIsList;
        }
        return OK;
    }
    char name[64] = "", *end = name;
    // Both halves of drip have an attack, a decay and a release.
    if (index >= 7 && index <= 9) end = strcpy(name, "glass ") + 6;
    if (index >= 19 && index <= 22) end = strcpy(name, "velvet ") + 7;
    end[drip_param_name(index, (uint8_t *)end, 40)] = 0;
    float row[PARAMS];
    drip_preset(0, row, PARAMS);
    int choices = drip_param_choices(index);
    info->id = (uint32_t)index;
    wide(info->title, name, 128);
    wide(info->shortTitle, name, 128);
    info->stepCount = choices > 0 ? choices - 1 : 0;
    info->defaultNormalizedValue = row[index];
    // "sound" only says which sound was picked. Its knobs are what a host should record.
    info->flags = index == P_PRESET ? Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden : Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;
    if (choices > 2) info->flags |= Steinberg_Vst_ParameterInfo_ParameterFlags_kIsList;
    return OK;
}

// Whether this only carries MIDI.
static bool is_midi(Steinberg_Vst_ParamID id) { return (id >= MIDI_BEND && id < MIDI_END) || (id >= CC_FIRST && id < CC_END); }

static Result CALL controller_text(void *p, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue value, Steinberg_Vst_String128 out) {
    (void)p;
    if (!out) return Steinberg_kInvalidArgument;
    char text[64];
    if (id == MIDI_PROGRAM) return units_program(p, MIDI_PROGRAM, (int)(clean(value) * 127 + 0.5f), out);
    if (is_midi(id)) {
        int n = (int)(clean(value) * 100 + 0.5f), i = 0;
        if (n >= 100) text[i++] = '1';
        if (n >= 10) text[i++] = (char)('0' + n / 10 % 10);
        text[i++] = (char)('0' + n % 10);
        text[i] = 0;
    } else if (id < PARAMS) {
        text[drip_param_text((int)id, clean(value), (uint8_t *)text, sizeof text - 1)] = 0;
    } else {
        return Steinberg_kInvalidArgument;
    }
    wide(out, text, 128);
    return OK;
}

// Finds the value whose text is what was typed.
static Result CALL controller_value(void *p, Steinberg_Vst_ParamID id, Steinberg_Vst_TChar *typed, Steinberg_Vst_ParamValue *out) {
    if (!typed || !out || (id >= PARAMS && !is_midi(id))) return NO;
    if (is_midi(id) && id != MIDI_PROGRAM) {
        int n = 0, i = 0;
        for (; typed[i] >= '0' && typed[i] <= '9' && n <= 100; i++) n = n * 10 + typed[i] - '0';
        if (i == 0 || typed[i] || n > 100) return NO;
        *out = n / 100.0;
        return OK;
    }
    int choices = id == MIDI_PROGRAM ? 128 : drip_param_choices((int)id), steps = choices > 0 ? choices - 1 : 1000;
    Steinberg_Vst_String128 text;
    for (int i = 0; i <= steps; i++) {
        controller_text(p, id, (double)i / steps, text);
        int k = 0;
        while (text[k] && text[k] == typed[k]) k++;
        if (text[k] == typed[k]) {
            *out = (double)i / steps;
            return OK;
        }
    }
    return NO;
}

static Steinberg_Vst_ParamValue CALL controller_plain(void *p, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) {
    (void)p;
    int choices = id == MIDI_PROGRAM ? 128 : id < PARAMS ? drip_param_choices((int)id) : 0;
    return choices > 1 ? floor(clean(v) * (choices - 1) + 0.5) : v;
}

static Steinberg_Vst_ParamValue CALL controller_normal(void *p, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) {
    (void)p;
    int choices = id == MIDI_PROGRAM ? 128 : id < PARAMS ? drip_param_choices((int)id) : 0;
    return choices > 1 ? v / (choices - 1) : v;
}

static Steinberg_Vst_ParamValue CALL controller_get(void *p, Steinberg_Vst_ParamID id) {
    if (id < PARAMS) return atomic_load(&OF(Drip, controller, p)->values[id]);
    return id == MIDI_BEND || (id >= CC_FIRST && id < CC_END && (id - CC_FIRST) % CCS == CC_BEND) ? 0.5 : 0;
}

static Result CALL controller_set(void *p, Steinberg_Vst_ParamID id, Steinberg_Vst_ParamValue v) {
    Drip *d = OF(Drip, controller, p);
    if (is_midi(id)) return OK;
    if (id >= PARAMS) return Steinberg_kInvalidArgument;
    atomic_store(&d->values[id], clean(v)); // the sound hears of it in `process`
    editor_param(d->editor, (int)id, clean(v));
    return OK;
}

static Result CALL controller_handler(void *p, struct Steinberg_Vst_IComponentHandler *h) {
    Drip *d = OF(Drip, controller, p);
    if (h) h->lpVtbl->addRef(h);
    let_go_of_handler(d);
    d->handler = h;
    return OK;
}

static struct Steinberg_IPlugView *CALL controller_view(void *p, Steinberg_FIDString name);

static Steinberg_Vst_IEditControllerVtbl CONTROLLER = {
    controller_query, controller_add, controller_release, controller_initialize, controller_terminate,
    controller_nothing, controller_nothing, controller_nothing, controller_count, controller_info, controller_text,
    controller_value, controller_plain, controller_normal, controller_get, controller_set, controller_handler, controller_view,
};

// ---- the window

struct Editor {
    Steinberg_IPlugViewVtbl *view;
    Steinberg_IPlugViewContentScaleSupportVtbl *scale;
    atomic_uint refs;
    Drip *drip;
    Steinberg_IPlugFrame *frame;
    Pane *window;
    drip_Panel panel;
    int width, height;  // what the host gave us
    double density;     // pixels for each of the host's units, 2 on a Mac with a sharp screen
    int w, h;           // the picture's size in pixels
    uint32_t *front, *back;
    int32_t rects[RECTS];
    float telemetry[TELEMETRY];
    double last, down_at, x, y;
    uint32_t held[(PARAMS + 31) / 32]; // parameters between a begin and an end
};

static void editor_param(Editor *e, int id, float value) {
    if (e) drip_panel_param(&e->panel, id, value);
}

static void editor_skin(Editor *e, int skin) {
    if (e) drip_panel_skin(&e->panel, skin);
}

static void editor_rule(Editor *e, int id, int value) {
    if (e) drip_panel_setting(&e->panel, id, value);
}

// Another skin or setting is a change to the project, though not one a host can automate.
static void unsaved(Steinberg_Vst_IComponentHandler *h) {
    Steinberg_Vst_IComponentHandler2 *more = NULL;
    if (!h || h->lpVtbl->queryInterface(h, Steinberg_Vst_IComponentHandler2_iid, (void **)&more) != OK || !more) return;
    more->lpVtbl->setDirty(more, 1);
    more->lpVtbl->release(more);
}

// Passes what happened on the panel to the host and to the sound.
static void editor_drain(Editor *e) {
    Drip *d = e->drip;
    Steinberg_Vst_IComponentHandler *h = d->handler;
    float out[2];
    for (int kind; (kind = drip_panel_poll(&e->panel, out, 2)) != 0;) {
        int id = (int)out[0];
        if (kind == 2 || kind == 3) {
            unsigned in = atomic_load(&d->note_in);
            if (!atomic_load(&d->active) || in - atomic_load(&d->note_out) >= NOTES) continue;
            d->notes[in % NOTES].note = id;
            d->notes[in % NOTES].velocity = kind == 2 ? out[1] : 0;
            atomic_store_explicit(&d->note_in, in + 1, memory_order_release);
            continue;
        }
        if (kind == 6) {
            atomic_store(&d->skin, id);
            unsaved(h);
            continue;
        }
        if (kind == 7 && id >= 0 && id < SETTINGS) {
            rule(d, id, (int)out[1]);
            unsaved(h);
            continue;
        }
        if (kind == 8) {
            atomic_store(&d->learn, id);
            continue;
        }
        if (kind > 5 || id < 0 || id >= PARAMS) continue;
        uint32_t bit = 1u << (id % 32), *held = &e->held[id / 32];
        if (kind == 4 && !(*held & bit)) {
            *held |= bit;
            if (h) h->lpVtbl->beginEdit(h, (uint32_t)id);
        } else if (kind == 5 && (*held & bit)) {
            *held &= ~bit;
            if (h) h->lpVtbl->endEdit(h, (uint32_t)id);
        } else if (kind == 1) {
            atomic_store(&d->values[id], out[1]);
            atomic_store_explicit(&d->dirty[id], true, memory_order_release);
            if (!h) continue;
            if (!(*held & bit)) h->lpVtbl->beginEdit(h, (uint32_t)id);
            h->lpVtbl->performEdit(h, (uint32_t)id, out[1]);
            if (!(*held & bit)) h->lpVtbl->endEdit(h, (uint32_t)id);
        }
    }
}

static void editor_fit(Editor *e) {
    int w = (int)(e->width * e->density + 0.5), h = (int)(e->height * e->density + 0.5);
    if (w > 3000) { h = (int)((double)h * 3000 / w); w = 3000; }
    if (h > 2050) { w = (int)((double)w * 2050 / h); h = 2050; }
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    if (e->front && w == e->w && h == e->h) return;
    uint32_t *front = calloc((size_t)w * (size_t)h, 4), *back = calloc((size_t)w * (size_t)h, 4);
    if (!front || !back) { free(front); free(back); return; }
    free(e->front);
    free(e->back);
    e->front = front, e->back = back, e->w = w, e->h = h;
}

void editor_density(Editor *e, double density) {
    if (density < 0.5 || density > 4) density = 1;
    e->density = density;
    editor_fit(e);
}

// Shows what came in by MIDI.
static void editor_hear(Editor *e) {
    Drip *d = e->drip;
    drip_panel_heard(&e->panel, atomic_load(&d->heard));
    if (atomic_exchange(&d->any_turned, false)) {
        for (int i = 0; i < PARAMS; i++) {
            if (atomic_exchange(&d->turned[i], false)) drip_panel_param(&e->panel, i, atomic_load(&d->values[i]));
        }
    }
    if (atomic_exchange(&d->any_taught, false)) {
        for (int i = 0; i < SETTINGS; i++) {
            if (atomic_exchange(&d->taught[i], false)) editor_rule(e, i, atomic_load(&d->rules[i]));
        }
        unsaved(d->handler);
    }
}

Picture editor_tick(Editor *e) {
    if (!e->front) return (Picture){0};
    double now = window_seconds(), dt = now - e->last;
    e->last = now;
    Drip *d = e->drip;
    if (!atomic_flag_test_and_set_explicit(&d->looking, memory_order_acquire)) {
        memcpy(e->telemetry, d->telemetry, sizeof e->telemetry);
        atomic_flag_clear_explicit(&d->looking, memory_order_release);
    }
    editor_hear(e);
    size_t n = (size_t)e->w * (size_t)e->h;
    int count = drip_panel_frame(&e->panel, e->front, n, e->back, n, e->w, e->h, (float)(dt > 0.05 ? 0.05 : dt < 0 ? 0 : dt), e->telemetry, TELEMETRY, e->rects, RECTS);
    if (e->window) window_cursor(e->window, drip_panel_cursor(&e->panel));
    editor_drain(e);
    return (Picture){e->front, e->w, e->h, e->rects, count};
}

Picture editor_picture(const Editor *e) {
    static const int32_t all[4] = {0, 0, 1 << 16, 1 << 16};
    return e->front ? (Picture){e->front, e->w, e->h, all, 1} : (Picture){0};
}

void editor_pointer(Editor *e, int kind, double x, double y, double delta, int fine) {
    x *= WIDTH, y *= HEIGHT;
    if (kind == POINTER_DOWN) {
        double now = window_seconds();
        bool again = now - e->down_at < 0.32 && fabs(x - e->x) + fabs(y - e->y) < 14;
        e->down_at = again ? 0 : now;
        e->x = x, e->y = y;
        if (again) kind = POINTER_DOUBLE;
    }
    drip_panel_pointer(&e->panel, kind, (float)x, (float)y, (float)delta, fine);
    editor_drain(e);
}

void editor_blur(Editor *e) {
    drip_panel_blur(&e->panel);
    editor_drain(e);
}

static Result editor_query(Editor *e, const Steinberg_TUID iid, void **out) {
    if (!out) return Steinberg_kInvalidArgument;
    *out = NULL;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPlugView_iid)) *out = &e->view;
#ifndef __APPLE__
    else if (same(iid, Steinberg_IPlugViewContentScaleSupport_iid)) *out = &e->scale;
#endif
    if (!*out) return Steinberg_kNoInterface;
    atomic_fetch_add(&e->refs, 1);
    return OK;
}

static void view_shut(Editor *e) {
    if (!e->window) return;
    editor_blur(e);
    window_close(e->window);
    e->window = NULL;
    atomic_store(&e->drip->learn, -1); // nobody is left to see it
}

static uint32_t editor_release(Editor *e) {
    uint32_t left = atomic_fetch_sub(&e->refs, 1) - 1;
    if (left == 0) {
        view_shut(e);
        if (e->drip->editor == e) e->drip->editor = NULL;
        drip_release(e->drip);
        free(e->front);
        free(e->back);
        free(e);
    }
    return left;
}

static Result CALL view_query(void *p, const Steinberg_TUID iid, void **out) { return editor_query(OF(Editor, view, p), iid, out); }
static Steinberg_uint32 CALL view_add(void *p) { return atomic_fetch_add(&OF(Editor, view, p)->refs, 1) + 1; }
static Steinberg_uint32 CALL view_release(void *p) { return editor_release(OF(Editor, view, p)); }
static Result CALL view_supports(void *p, Steinberg_FIDString type) { (void)p; return type && strcmp(type, WINDOW_TYPE) == 0 ? OK : NO; }

static Result CALL view_attached(void *p, void *parent, Steinberg_FIDString type) {
    Editor *e = OF(Editor, view, p);
    if (!parent || e->window || view_supports(p, type) != OK) return NO;
    void *loop = NULL;
#ifdef __linux__
    if (e->frame) e->frame->lpVtbl->queryInterface(e->frame, Steinberg_Linux_IRunLoop_iid, &loop);
#endif
    editor_fit(e);
    e->last = window_seconds();
    e->window = window_open(e, parent, loop, e->width, e->height);
    return e->window ? OK : NO;
}

static Result CALL view_removed(void *p) { view_shut(OF(Editor, view, p)); return OK; }
static Result CALL view_wheel(void *p, float by) { (void)p, (void)by; return NO; }

// Letters play the panel's keyboard. The space bar stays with the host, which starts its song.
static Result view_key(Editor *e, Steinberg_char16 key, Steinberg_int16 modifiers, int down) {
    if (modifiers & ~1) return NO; // anything but shift is a shortcut
    int c = key >= 'A' && key <= 'Z' ? key + 32 : key;
    if (!(c >= 'a' && c <= 'z') && c != ';' && c != '\'') return NO;
    int used = drip_panel_key(&e->panel, c, down);
    editor_drain(e);
    return used ? OK : NO;
}

static Result CALL view_key_down(void *p, Steinberg_char16 key, Steinberg_int16 code, Steinberg_int16 mods) { (void)code; return view_key(OF(Editor, view, p), key, mods, 1); }
static Result CALL view_key_up(void *p, Steinberg_char16 key, Steinberg_int16 code, Steinberg_int16 mods) { (void)code; return view_key(OF(Editor, view, p), key, mods, 0); }

static Result CALL view_size(void *p, struct Steinberg_ViewRect *r) {
    Editor *e = OF(Editor, view, p);
    if (!r) return Steinberg_kInvalidArgument;
    *r = (struct Steinberg_ViewRect){0, 0, e->width, e->height};
    return OK;
}

static Result CALL view_on_size(void *p, struct Steinberg_ViewRect *r) {
    Editor *e = OF(Editor, view, p);
    if (!r || r->right <= r->left || r->bottom <= r->top) return Steinberg_kInvalidArgument;
    e->drip->width = e->width = r->right - r->left;
    e->drip->height = e->height = r->bottom - r->top;
    editor_fit(e);
    if (e->window) window_resize(e->window, e->width, e->height);
    return OK;
}

static Result CALL view_focus(void *p, Steinberg_TBool on) {
    if (!on) editor_blur(OF(Editor, view, p));
    return OK;
}

static Result CALL view_frame(void *p, struct Steinberg_IPlugFrame *frame) { OF(Editor, view, p)->frame = frame; return OK; }
static Result CALL view_can_resize(void *p) { (void)p; return OK; }

static Result CALL view_constrain(void *p, struct Steinberg_ViewRect *r) {
    (void)p;
    if (!r) return Steinberg_kInvalidArgument;
    int w = r->right - r->left, h = r->bottom - r->top;
    if (w > h * WIDTH / HEIGHT) w = h * WIDTH / HEIGHT;
    if (w < 600) w = 600;
    if (w > 3000) w = 3000;
    r->right = r->left + w;
    r->bottom = r->top + (w * HEIGHT + WIDTH / 2) / WIDTH;
    return OK;
}

static Steinberg_IPlugViewVtbl VIEW = {
    view_query, view_add, view_release, view_supports, view_attached, view_removed, view_wheel, view_key_down, view_key_up,
    view_size, view_on_size, view_focus, view_frame, view_can_resize, view_constrain,
};

static Result CALL scale_query(void *p, const Steinberg_TUID iid, void **out) { return editor_query(OF(Editor, scale, p), iid, out); }
static Steinberg_uint32 CALL scale_add(void *p) { return atomic_fetch_add(&OF(Editor, scale, p)->refs, 1) + 1; }
static Steinberg_uint32 CALL scale_release(void *p) { return editor_release(OF(Editor, scale, p)); }

static Result CALL scale_set(void *p, float factor) {
    Editor *e = OF(Editor, scale, p);
    if (!(factor >= 0.5f && factor <= 4)) return NO;
    if (e->drip->width) return OK; // the person has already picked a size
    e->width = (int)(1080 * factor);
    e->height = (int)(738 * factor);
    editor_fit(e);
    if (e->window && e->frame) {
        struct Steinberg_ViewRect r = {0, 0, e->width, e->height};
        e->frame->lpVtbl->resizeView(e->frame, (struct Steinberg_IPlugView *)&e->view, &r);
    }
    return OK;
}

static Steinberg_IPlugViewContentScaleSupportVtbl SCALE = {scale_query, scale_add, scale_release, scale_set};

static struct Steinberg_IPlugView *CALL controller_view(void *p, Steinberg_FIDString name) {
    Drip *d = OF(Drip, controller, p);
    if (!name || strcmp(name, "editor") != 0) return NULL;
    Editor *e = calloc(1, sizeof *e);
    if (!e) return NULL;
    e->view = &VIEW;
    e->scale = &SCALE;
    atomic_init(&e->refs, 1);
    e->drip = d;
    atomic_fetch_add(&d->refs, 1);
    e->density = 1;
    e->width = d->width ? d->width : 1080;
    e->height = d->height ? d->height : 738;
    drip_panel_init(&e->panel);
    for (int i = 0; i < PARAMS; i++) drip_panel_param(&e->panel, i, atomic_load(&d->values[i]));
    editor_skin(e, atomic_load(&d->skin));
    for (int i = 0; i < SETTINGS; i++) editor_rule(e, i, atomic_load(&d->rules[i]));
    drip_panel_link(&e->panel, 0, 0, 0);
    d->editor = e;
    return (struct Steinberg_IPlugView *)&e->view;
}

// ---- the factory

static Result CALL factory_query(void *p, const Steinberg_TUID iid, void **out) {
    if (!out) return Steinberg_kInvalidArgument;
    bool mine = same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPluginFactory_iid) || same(iid, Steinberg_IPluginFactory2_iid) || same(iid, Steinberg_IPluginFactory3_iid);
    *out = mine ? p : NULL;
    return mine ? OK : Steinberg_kNoInterface;
}
static Steinberg_uint32 CALL factory_count(void *p) { (void)p; return 1; }

static Result CALL factory_info(void *p, struct Steinberg_PFactoryInfo *info) {
    (void)p;
    if (!info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    strcpy(info->vendor, "drip");
    info->flags = Steinberg_PFactoryInfo_FactoryFlags_kUnicode;
    return OK;
}

static i32 CALL factory_classes(void *p) { (void)p; return 1; }

static Result CALL factory_class(void *p, i32 index, struct Steinberg_PClassInfo *info) {
    (void)p;
    if (index != 0 || !info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    memcpy(info->cid, DRIP_ID, 16);
    info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
    strcpy(info->category, "Audio Module Class");
    strcpy(info->name, "drip");
    return OK;
}

static Result CALL factory_class2(void *p, i32 index, struct Steinberg_PClassInfo2 *info) {
    (void)p;
    if (index != 0 || !info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    memcpy(info->cid, DRIP_ID, 16);
    info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
    strcpy(info->category, "Audio Module Class");
    strcpy(info->name, "drip");
    strcpy(info->subCategories, "Instrument|Synth");
    strcpy(info->vendor, "drip");
    strcpy(info->version, "1.0.0");
    strcpy(info->sdkVersion, "VST 3.7.9");
    return OK;
}

static Result CALL factory_class_wide(void *p, i32 index, struct Steinberg_PClassInfoW *info) {
    (void)p;
    if (index != 0 || !info) return Steinberg_kInvalidArgument;
    memset(info, 0, sizeof *info);
    memcpy(info->cid, DRIP_ID, 16);
    info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
    strcpy(info->category, "Audio Module Class");
    wide(info->name, "drip", 64);
    strcpy(info->subCategories, "Instrument|Synth");
    wide(info->vendor, "drip", 64);
    wide(info->version, "1.0.0", 64);
    wide(info->sdkVersion, "VST 3.7.9", 64);
    return OK;
}

static Result CALL factory_create(void *p, Steinberg_FIDString cid, Steinberg_FIDString iid, void **out) {
    (void)p;
    if (!out) return Steinberg_kInvalidArgument;
    *out = NULL;
    if (!cid || !iid || !same(cid, DRIP_ID)) return Steinberg_kNoInterface;
    Drip *d = calloc(1, sizeof *d);
    if (!d) return Steinberg_kOutOfMemory;
    d->engine = calloc(1, sizeof *d->engine);
    d->ears = calloc(1, sizeof *d->ears);
    if (!d->engine || !d->ears) { free(d->engine); free(d->ears); free(d); return Steinberg_kOutOfMemory; }
    d->component = &COMPONENT;
    d->processor = &PROCESSOR;
    d->controller = &CONTROLLER;
    d->midi = &MIDI;
    d->needs = &NEEDS;
    d->units = &UNITS;
    atomic_init(&d->refs, 1);
    atomic_flag_clear(&d->looking);
    d->rate = 48000;
    float row[PARAMS];
    drip_preset(0, row, PARAMS);
    for (int i = 0; i < PARAMS; i++) atomic_init(&d->values[i], row[i]);
    for (int i = 0; i < SETTINGS; i++) atomic_init(&d->rules[i], drip_setting_rest(i));
    atomic_init(&d->learn, -2);
    wake(d);
    Result r = drip_query(d, iid, out);
    drip_release(d);
    return r;
}

static Result CALL factory_host(void *p, struct Steinberg_FUnknown *host) { (void)p, (void)host; return OK; }

static Steinberg_IPluginFactory3Vtbl FACTORY = {
    factory_query, factory_count, factory_count, factory_info, factory_classes, factory_class,
    factory_create, factory_class2, factory_class_wide, factory_host,
};
static struct Steinberg_IPluginFactory3 the_factory = {&FACTORY};

EXPORT struct Steinberg_IPluginFactory *CALL GetPluginFactory(void) { return (struct Steinberg_IPluginFactory *)&the_factory; }

#if defined(_WIN32)
EXPORT bool InitDll(void) { return true; }
EXPORT bool ExitDll(void) { return true; }
#elif defined(__APPLE__)
EXPORT bool bundleEntry(void *bundle) { (void)bundle; return true; }
EXPORT bool bundleExit(void) { return true; }
#else
EXPORT bool ModuleEntry(void *module) { (void)module; return true; }
EXPORT bool ModuleExit(void) { return true; }
#endif
