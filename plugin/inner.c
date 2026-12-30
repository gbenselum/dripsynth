#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "inner.h"

#define CALL SMTG_STDMETHODCALLTYPE
#define OK Steinberg_kResultOk
#define NO Steinberg_kResultFalse
#define OF(type, field, p) ((type *)((char *)(p) - offsetof(type, field)))
#define DO(object, method, ...) (object)->lpVtbl->method(object __VA_OPT__(,) __VA_ARGS__)

struct Steinberg_IPluginFactory *SMTG_STDMETHODCALLTYPE GetPluginFactory(void); // drip.c has it

typedef Steinberg_tresult Result;
typedef Steinberg_int32 i32;

static bool same(const char *a, const char *b) { return memcmp(a, b, 16) == 0; }

static void narrow(char *out, const Steinberg_char16 *text, size_t room) {
    size_t i = 0;
    for (; text[i] && i + 1 < room; i++) out[i] = text[i] < 127 ? (char)text[i] : '?';
    out[i] = 0;
}

// ---- what drip sees of its host. All of it lives as long as `Inner`, so there is nothing to count.

static Steinberg_uint32 CALL one(void *p) { (void)p; return 1; }
static Result CALL nothing_more(void *p, const Steinberg_TUID iid, void **out) {
    *out = same(iid, Steinberg_FUnknown_iid) ? p : NULL;
    return *out ? OK : Steinberg_kNoInterface;
}

static Result handler_find(Inner *in, const Steinberg_TUID iid, void **out) {
    *out = NULL;
    if (same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_Vst_IComponentHandler_iid)) *out = &in->handler;
    if (same(iid, Steinberg_Vst_IComponentHandler2_iid)) *out = &in->handler2;
    return *out ? OK : Steinberg_kNoInterface;
}
static Result CALL handler_query(void *p, const Steinberg_TUID iid, void **out) { return handler_find(OF(Inner, handler, p), iid, out); }
static Result CALL handler_begin(void *p, Steinberg_Vst_ParamID id) { Inner *in = OF(Inner, handler, p); in->outer->begin(in->who, id); return OK; }
static Result CALL handler_move(void *p, Steinberg_Vst_ParamID id, double v) { Inner *in = OF(Inner, handler, p); in->outer->move(in->who, id, v); return OK; }
static Result CALL handler_end(void *p, Steinberg_Vst_ParamID id) { Inner *in = OF(Inner, handler, p); in->outer->end(in->who, id); return OK; }
static Result CALL handler_restart(void *p, i32 flags) { (void)p, (void)flags; return NO; }
static Steinberg_Vst_IComponentHandlerVtbl HANDLER = {handler_query, one, one, handler_begin, handler_move, handler_end, handler_restart};

static Result CALL handler2_query(void *p, const Steinberg_TUID iid, void **out) { return handler_find(OF(Inner, handler2, p), iid, out); }
static Result CALL handler2_dirty(void *p, Steinberg_TBool on) { Inner *in = OF(Inner, handler2, p); if (on) in->outer->changed(in->who); return OK; }
static Result CALL handler2_open(void *p, Steinberg_FIDString name) { (void)p, (void)name; return NO; }
static Result CALL handler2_group(void *p) { (void)p; return OK; }
static Steinberg_Vst_IComponentHandler2Vtbl HANDLER2 = {handler2_query, one, one, handler2_dirty, handler2_open, handler2_group, handler2_group};

static Result CALL frame_query(void *p, const Steinberg_TUID iid, void **out) {
    Inner *in = OF(Inner, frame, p);
    *out = same(iid, Steinberg_FUnknown_iid) || same(iid, Steinberg_IPlugFrame_iid) ? p : NULL;
#ifdef __linux__
    if (same(iid, Steinberg_Linux_IRunLoop_iid)) *out = in->run_loop;
#endif
    (void)in;
    return *out ? OK : Steinberg_kNoInterface;
}
static Result CALL frame_resize(void *p, struct Steinberg_IPlugView *view, struct Steinberg_ViewRect *r) {
    (void)view;
    Inner *in = OF(Inner, frame, p);
    in->outer->resize(in->who, r->right - r->left, r->bottom - r->top);
    return OK;
}
static Steinberg_IPlugFrameVtbl FRAME = {frame_query, one, one, frame_resize};

// Each move of a parameter is a queue of its own, with one point.
static Steinberg_Vst_ParamID CALL move_id(void *p) { return OF(struct Move, queue, p)->id; }
static i32 CALL move_points(void *p) { (void)p; return 1; }
static Result CALL move_point(void *p, i32 index, i32 *at, double *value) {
    struct Move *m = OF(struct Move, queue, p);
    if (index != 0) return Steinberg_kInvalidArgument;
    *at = m->at;
    *value = m->value;
    return OK;
}
static Result CALL move_add(void *p, i32 at, double value, i32 *index) { (void)p, (void)at, (void)value, (void)index; return NO; }
static Steinberg_Vst_IParamValueQueueVtbl MOVE = {nothing_more, one, one, move_id, move_points, move_point, move_add};

static i32 CALL changes_count(void *p) { return OF(Inner, changes, p)->move_count; }
static struct Steinberg_Vst_IParamValueQueue *CALL changes_get(void *p, i32 index) {
    Inner *in = OF(Inner, changes, p);
    return index >= 0 && index < in->move_count ? (struct Steinberg_Vst_IParamValueQueue *)&in->moves[index].queue : NULL;
}
static struct Steinberg_Vst_IParamValueQueue *CALL changes_add(void *p, const Steinberg_Vst_ParamID *id, i32 *index) { (void)p, (void)id, (void)index; return NULL; }
static Steinberg_Vst_IParameterChangesVtbl CHANGES = {nothing_more, one, one, changes_count, changes_get, changes_add};

// What drip tells us goes straight on.
static Steinberg_Vst_ParamID CALL telling_id(void *p) { return OF(Inner, telling, p)->telling_id; }
static i32 CALL telling_points(void *p) { (void)p; return 0; }
static Result CALL telling_point(void *p, i32 index, i32 *at, double *value) { (void)p, (void)index, (void)at, (void)value; return NO; }
static Result CALL telling_add(void *p, i32 at, double value, i32 *index) {
    Inner *in = OF(Inner, telling, p);
    in->outer->heard(in->who, in->done + at, in->telling_id, value);
    if (index) *index = 0;
    return OK;
}
static Steinberg_Vst_IParamValueQueueVtbl TELLING = {nothing_more, one, one, telling_id, telling_points, telling_point, telling_add};

static i32 CALL told_count(void *p) { (void)p; return 0; }
static struct Steinberg_Vst_IParamValueQueue *CALL told_get(void *p, i32 index) { (void)p, (void)index; return NULL; }
static struct Steinberg_Vst_IParamValueQueue *CALL told_add(void *p, const Steinberg_Vst_ParamID *id, i32 *index) {
    Inner *in = OF(Inner, told, p);
    in->telling_id = *id;
    if (index) *index = 0;
    return (struct Steinberg_Vst_IParamValueQueue *)&in->telling;
}
static Steinberg_Vst_IParameterChangesVtbl TOLD = {nothing_more, one, one, told_count, told_get, told_add};

static i32 CALL events_count(void *p) { return OF(Inner, events, p)->note_count; }
static Result CALL events_get(void *p, i32 index, struct Steinberg_Vst_Event *e) {
    Inner *in = OF(Inner, events, p);
    if (index < 0 || index >= in->note_count) return Steinberg_kInvalidArgument;
    *e = in->notes[index];
    return OK;
}
static Result CALL events_add(void *p, struct Steinberg_Vst_Event *e) { (void)p, (void)e; return NO; }
static Steinberg_Vst_IEventListVtbl EVENTS = {nothing_more, one, one, events_count, events_get, events_add};

// ---- opening and closing

bool inner_open(Inner *in, const Outer *outer, void *who) {
    memset(in, 0, sizeof *in);
    in->outer = outer;
    in->who = who;
    in->rate = 48000;
    in->handler = &HANDLER, in->handler2 = &HANDLER2, in->frame = &FRAME;
    in->changes = &CHANGES, in->told = &TOLD, in->telling = &TELLING, in->events = &EVENTS;
    for (int i = 0; i < INNER_ROOM; i++) in->moves[i].queue = &MOVE;
    struct Steinberg_IPluginFactory *factory = GetPluginFactory();
    struct Steinberg_PClassInfo drip;
    if (DO(factory, getClassInfo, 0, &drip) != OK) return false;
    if (DO(factory, createInstance, drip.cid, Steinberg_Vst_IComponent_iid, (void **)&in->component) != OK) return false;
    DO(in->component, initialize, NULL);
    DO(in->component, queryInterface, Steinberg_Vst_IAudioProcessor_iid, (void **)&in->processor);
    DO(in->component, queryInterface, Steinberg_Vst_IEditController_iid, (void **)&in->controller);
    drip_is_inner(in->component);
    int all = DO(in->controller, getParameterCount);
    in->params = malloc((size_t)all * sizeof *in->params);
    if (!in->params) return false;
    for (int i = 0; i < all; i++) {
        struct Steinberg_Vst_ParameterInfo info;
        if (DO(in->controller, getParameterInfo, i, &info) == OK && !drip_carries_midi(info.id)) in->params[in->param_count++] = i;
    }
    DO(in->controller, setComponentHandler, (Steinberg_Vst_IComponentHandler *)&in->handler);
    return true;
}

void inner_close(Inner *in) {
    inner_view_close(in);
    if (in->controller) {
        DO(in->controller, setComponentHandler, NULL);
        DO(in->controller, release);
    }
    if (in->processor) DO(in->processor, release);
    if (in->component) {
        DO(in->component, terminate);
        DO(in->component, release);
    }
    free(in->params);
    in->component = NULL, in->processor = NULL, in->controller = NULL, in->params = NULL;
}

// ---- parameters

bool inner_param(Inner *in, int index, Param *out) {
    struct Steinberg_Vst_ParameterInfo info;
    if (index < 0 || index >= in->param_count || DO(in->controller, getParameterInfo, in->params[index], &info) != OK) return false;
    memset(out, 0, sizeof *out);
    out->id = info.id;
    out->steps = info.stepCount;
    out->rest = info.defaultNormalizedValue;
    out->hidden = info.flags & Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
    out->automates = info.flags & Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;
    narrow(out->name, info.title, sizeof out->name);
    Steinberg_Vst_IUnitInfo *units;
    if (DO(in->controller, queryInterface, Steinberg_Vst_IUnitInfo_iid, (void **)&units) == OK) {
        struct Steinberg_Vst_UnitInfo unit;
        if (info.unitId > 0 && DO(units, getUnitInfo, info.unitId, &unit) == OK) narrow(out->group, unit.name, sizeof out->group);
        DO(units, release);
    }
    return true;
}

double inner_get(Inner *in, uint32_t id) { return DO(in->controller, getParamNormalized, id); }
void inner_set(Inner *in, uint32_t id, double value) { DO(in->controller, setParamNormalized, id, value); }

// A smooth value stays as it is, and the plain value of 1 is the number of steps.
int inner_steps(Inner *in, uint32_t id) {
    return DO(in->controller, normalizedParamToPlain, id, 0.5) == 0.5 ? 0 : (int)DO(in->controller, normalizedParamToPlain, id, 1);
}

bool inner_text(Inner *in, uint32_t id, double value, char *out, size_t room) {
    Steinberg_Vst_String128 text;
    if (!room || DO(in->controller, getParamStringByValue, id, value, text) != OK) return false;
    narrow(out, text, room);
    return true;
}

bool inner_known(Inner *in, uint32_t id) {
    char text[4];
    return !drip_carries_midi(id) && inner_text(in, id, 0, text, sizeof text);
}

bool inner_value(Inner *in, uint32_t id, const char *text, double *out) {
    Steinberg_Vst_String128 wide;
    int i = 0;
    for (; text[i] && i < 127; i++) wide[i] = (unsigned char)text[i];
    wide[i] = 0;
    return !drip_carries_midi(id) && DO(in->controller, getParamValueByString, id, wide, out) == OK;
}

void inner_out_name(Inner *in, int out, char name[INNER_NAME]) {
    struct Steinberg_Vst_BusInfo bus;
    name[0] = 0;
    if (DO(in->component, getBusInfo, Steinberg_Vst_MediaTypes_kAudio, Steinberg_Vst_BusDirections_kOutput, out, &bus) == OK) narrow(name, bus.name, INNER_NAME);
}

// ---- what a project keeps

typedef struct Memory {
    Steinberg_IBStreamVtbl *stream;
    unsigned char *bytes;
    size_t length, at;
} Memory;

static Result CALL memory_read(void *p, void *out, i32 n, i32 *done) {
    Memory *m = OF(Memory, stream, p);
    size_t left = m->length - m->at, take = n < 0 ? 0 : (size_t)n < left ? (size_t)n : left;
    if (take) memcpy(out, m->bytes + m->at, take);
    m->at += take;
    if (done) *done = (i32)take;
    return OK;
}
static Result CALL memory_write(void *p, void *from, i32 n, i32 *done) {
    Memory *m = OF(Memory, stream, p);
    unsigned char *more = n > 0 ? realloc(m->bytes, m->length + (size_t)n) : NULL;
    if (done) *done = more ? n : 0;
    if (!more) return NO;
    memcpy(more + m->length, from, (size_t)n);
    m->bytes = more;
    m->length += (size_t)n;
    return OK;
}
static Result CALL memory_seek(void *p, Steinberg_int64 to, i32 mode, Steinberg_int64 *result) { (void)p, (void)to, (void)mode, (void)result; return NO; }
static Result CALL memory_tell(void *p, Steinberg_int64 *at) { (void)p, (void)at; return NO; }
static Steinberg_IBStreamVtbl MEMORY = {nothing_more, one, one, memory_read, memory_write, memory_seek, memory_tell};

unsigned char *inner_save(Inner *in, size_t *length) {
    Memory m = {.stream = &MEMORY};
    if (DO(in->component, getState, (Steinberg_IBStream *)&m.stream) != OK) {
        free(m.bytes);
        return NULL;
    }
    *length = m.length;
    return m.bytes;
}

bool inner_load(Inner *in, const void *bytes, size_t length) {
    Memory m = {.stream = &MEMORY, .bytes = (unsigned char *)bytes, .length = length};
    return DO(in->component, setState, (Steinberg_IBStream *)&m.stream) == OK;
}

// ---- sound

bool inner_start(Inner *in, double rate, int most) {
    struct Steinberg_Vst_ProcessSetup setup = {Steinberg_Vst_ProcessModes_kRealtime, Steinberg_Vst_SymbolicSampleSizes_kSample32, most, rate};
    if (DO(in->processor, setupProcessing, &setup) != OK) return false;
    in->rate = rate;
    DO(in->component, setActive, 1);
    return true;
}

void inner_stop(Inner *in) { DO(in->component, setActive, 0); }
void inner_hush(Inner *in) { drip_hush(in->component); }
void inner_use_out(Inner *in, int out, bool on) { DO(in->component, activateBus, Steinberg_Vst_MediaTypes_kAudio, Steinberg_Vst_BusDirections_kOutput, out, on); }
void inner_use_side(Inner *in, bool on) { DO(in->component, activateBus, Steinberg_Vst_MediaTypes_kAudio, Steinberg_Vst_BusDirections_kInput, 0, on); }

void inner_block(Inner *in, float *const outs[INNER_OUTS * 2], float *const side[2], int frames) {
    memcpy(in->outs, outs, sizeof in->outs);
    in->side[0] = side ? side[0] : NULL;
    in->side[1] = side ? side[1] : NULL;
    in->frames = frames;
    in->done = in->move_count = in->note_count = 0;
    memset(&in->time, 0, sizeof in->time);
    in->time.sampleRate = in->rate;
}

void inner_time(Inner *in, double tempo, bool knows_beat, double beat, bool playing) {
    in->time.tempo = tempo;
    in->time.projectTimeMusic = beat;
    in->time.state = (tempo > 0 ? Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid : 0)
        | (knows_beat ? Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid : 0)
        | (playing ? Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying : 0);
}

// Makes the sound up to `end`, with all that was to happen until then.
static bool advance(Inner *in, int end) {
    struct Steinberg_Vst_AudioBusBuffers outs[INNER_OUTS], side;
    float *channels[INNER_OUTS * 2], *sides[2];
    memset(outs, 0, sizeof outs);
    memset(&side, 0, sizeof side);
    for (int i = 0; i < INNER_OUTS * 2; i++) channels[i] = in->outs[i] ? in->outs[i] + in->done : NULL;
    for (int i = 0; i < INNER_OUTS; i++) {
        outs[i].numChannels = channels[i * 2] && channels[i * 2 + 1] ? 2 : 0;
        outs[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = &channels[i * 2];
    }
    for (int i = 0; i < 2; i++) sides[i] = in->side[i] ? in->side[i] + in->done : NULL;
    side.numChannels = !sides[0] ? 0 : sides[1] ? 2 : 1;
    side.Steinberg_Vst_AudioBusBuffers_channelBuffers32 = sides;
    struct Steinberg_Vst_ProcessData data = {
        .processMode = Steinberg_Vst_ProcessModes_kRealtime, .symbolicSampleSize = Steinberg_Vst_SymbolicSampleSizes_kSample32,
        .numSamples = end - in->done, .numInputs = 1, .numOutputs = INNER_OUTS, .inputs = &side, .outputs = outs,
        .inputParameterChanges = (struct Steinberg_Vst_IParameterChanges *)&in->changes,
        .outputParameterChanges = (struct Steinberg_Vst_IParameterChanges *)&in->told,
        .inputEvents = (struct Steinberg_Vst_IEventList *)&in->events, .processContext = &in->time,
    };
    for (int i = 0; i < in->move_count; i++) in->moves[i].at = in->moves[i].at > in->done ? in->moves[i].at - in->done : 0;
    for (int i = 0; i < in->note_count; i++) in->notes[i].sampleOffset = in->notes[i].sampleOffset > in->done ? in->notes[i].sampleOffset - in->done : 0;
    bool fine = DO(in->processor, process, &data) == OK;
    if (in->time.state & Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying) in->time.projectTimeMusic += (end - in->done) * in->time.tempo / 60 / in->rate;
    in->done = end;
    in->move_count = in->note_count = 0;
    return fine;
}

// When something happens, inside the block. Makes room for it too.
static int moment(Inner *in, int at) {
    if (at > in->frames - 1) at = in->frames - 1;
    if (at < in->done) at = in->done;
    if (in->move_count == INNER_ROOM || in->note_count == INNER_ROOM) advance(in, at);
    return at;
}

void inner_turn(Inner *in, int at, uint32_t id, double value) {
    at = moment(in, at);
    struct Move *m = &in->moves[in->move_count++];
    m->id = id, m->at = at, m->value = value;
}

// Not every host has them in order.
static void happen(Inner *in, struct Steinberg_Vst_Event e, int at) {
    e.sampleOffset = moment(in, at);
    int i = in->note_count++;
    for (; i > 0 && in->notes[i - 1].sampleOffset > e.sampleOffset; i--) in->notes[i] = in->notes[i - 1];
    in->notes[i] = e;
}

void inner_note(Inner *in, int at, int channel, int key, double velocity) {
    struct Steinberg_Vst_Event e;
    memset(&e, 0, sizeof e);
    if (velocity > 0) {
        e.type = Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
        e.Steinberg_Vst_Event_noteOn.channel = (Steinberg_int16)channel;
        e.Steinberg_Vst_Event_noteOn.pitch = (Steinberg_int16)key;
        e.Steinberg_Vst_Event_noteOn.velocity = (float)velocity;
        e.Steinberg_Vst_Event_noteOn.noteId = -1;
    } else {
        e.type = Steinberg_Vst_Event_EventTypes_kNoteOffEvent;
        e.Steinberg_Vst_Event_noteOff.channel = (Steinberg_int16)channel;
        e.Steinberg_Vst_Event_noteOff.pitch = (Steinberg_int16)key;
        e.Steinberg_Vst_Event_noteOff.noteId = -1;
    }
    happen(in, e, at);
}

void inner_pressure(Inner *in, int at, int channel, int key, double value) {
    struct Steinberg_Vst_Event e;
    memset(&e, 0, sizeof e);
    e.type = Steinberg_Vst_Event_EventTypes_kPolyPressureEvent;
    e.Steinberg_Vst_Event_polyPressure.channel = (Steinberg_int16)channel;
    e.Steinberg_Vst_Event_polyPressure.pitch = (Steinberg_int16)key;
    e.Steinberg_Vst_Event_polyPressure.pressure = (float)value;
    e.Steinberg_Vst_Event_polyPressure.noteId = -1;
    happen(in, e, at);
}

void inner_midi(Inner *in, int at, int status, int first, int second) {
    enum { PRESSURE = 128, BEND = 129, PROGRAM = 130 }; // VST3's numbers for what isn't a controller
    int channel = status & 15, which = -1;
    double value = 0;
    first &= 127, second &= 127;
    switch (status & 0xF0) {
        case 0x80: inner_note(in, at, channel, first, 0); return;
        case 0x90: inner_note(in, at, channel, first, second / 127.0); return;
        case 0xA0: inner_pressure(in, at, channel, first, second / 127.0); return;
        case 0xB0: which = first, value = second / 127.0; break;
        case 0xC0: which = PROGRAM, value = first / 127.0; break;
        case 0xD0: which = PRESSURE, value = first / 127.0; break;
        case 0xE0: {
            int bend = first | second << 7; // 8192 is the middle, with one step less above it
            which = BEND, value = bend <= 8192 ? bend / 16384.0 : 0.5 + (bend - 8192) / 16382.0;
            break;
        }
    }
    Steinberg_Vst_IMidiMapping *map;
    Steinberg_Vst_ParamID id;
    if (which < 0 || DO(in->controller, queryInterface, Steinberg_Vst_IMidiMapping_iid, (void **)&map) != OK) return;
    if (DO(map, getMidiControllerAssignment, 0, (Steinberg_int16)channel, (Steinberg_Vst_CtrlNumber)which, &id) == OK) inner_turn(in, at, id, value);
    DO(map, release);
}

void inner_until(Inner *in, int at) {
    if (at > in->done && at <= in->frames) advance(in, at);
}

bool inner_finish(Inner *in) { return advance(in, in->frames); }

// ---- the window

bool inner_view_open(Inner *in) {
    if (in->view) return false;
    in->view = DO(in->controller, createView, "editor");
    if (in->view) DO(in->view, setFrame, (Steinberg_IPlugFrame *)&in->frame);
    return in->view != NULL;
}

void inner_view_close(Inner *in) {
    Steinberg_IPlugView *view = in->view;
    if (!view) return;
    in->view = NULL;
    DO(view, setFrame, NULL);
    DO(view, removed);
    DO(view, release);
}

bool inner_view_attach(Inner *in, void *parent) {
#if defined(_WIN32)
    const char *type = "HWND";
#elif defined(__APPLE__)
    const char *type = "NSView";
#else
    const char *type = "X11EmbedWindowID";
#endif
    return in->view && DO(in->view, attached, parent, type) == OK;
}

void inner_view_size(Inner *in, int *width, int *height) {
    struct Steinberg_ViewRect r = {0, 0, 0, 0};
    if (in->view) DO(in->view, getSize, &r);
    *width = r.right, *height = r.bottom;
}

void inner_view_fit(Inner *in, int *width, int *height) {
    struct Steinberg_ViewRect r = {0, 0, *width, *height};
    if (in->view) DO(in->view, checkSizeConstraint, &r);
    *width = r.right, *height = r.bottom;
}

void inner_view_resize(Inner *in, int width, int height) {
    struct Steinberg_ViewRect r = {0, 0, width, height};
    if (in->view) DO(in->view, onSize, &r);
}

void inner_view_scale(Inner *in, double scale) {
    Steinberg_IPlugViewContentScaleSupport *s;
    if (!in->view || DO(in->view, queryInterface, Steinberg_IPlugViewContentScaleSupport_iid, (void **)&s) != OK) return;
    DO(s, setContentScaleFactor, (float)scale);
    DO(s, release);
}
