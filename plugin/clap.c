// drip as a CLAP plugin.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clap/entry.h"
#include "clap/ext/audio-ports-activation.h"
#include "clap/ext/audio-ports-config.h"
#include "clap/ext/audio-ports.h"
#include "clap/ext/gui.h"
#include "clap/ext/note-ports.h"
#include "clap/ext/params.h"
#include "clap/ext/posix-fd-support.h"
#include "clap/ext/state.h"
#include "clap/ext/tail.h"
#include "clap/ext/timer-support.h"
#include "clap/factory/plugin-factory.h"
#include "clap/plugin.h"

#include "inner.h"
#include "version.h"

#define CALL SMTG_STDMETHODCALLTYPE
#define OF(type, field, p) ((type *)((char *)(p) - offsetof(type, field)))
#define DRIP(p) ((Clap *)(p)->plugin_data)

#if defined(_WIN32)
#define WINDOW CLAP_WINDOW_API_WIN32
#elif defined(__APPLE__)
#define WINDOW CLAP_WINDOW_API_COCOA
#else
#define WINDOW CLAP_WINDOW_API_X11
#endif

enum { NEWS = 1 << 14, LOOPS = 4 }; // picking a sound turns every knob at once

typedef struct Clap {
    clap_plugin_t plugin;
    Inner inner;
    const clap_host_t *host;
    const clap_host_params_t *host_params;
    const clap_host_state_t *host_state;
    const clap_host_gui_t *host_gui;
    const clap_host_timer_support_t *host_timer;
    const clap_host_posix_fd_support_t *host_fd;
    bool active, apart; // each drum has an output of its own
    bool side_open, side_used;
    uint32_t closed;    // outputs the host doesn't want
    uint32_t held[16][4];
    const clap_output_events_t *out;

    // What hands did on the panel, on its way to the host.
    struct News { uint16_t type; uint32_t id; double value; } news[NEWS];
    atomic_uint news_in, news_out;

#ifdef __linux__
    Steinberg_Linux_IRunLoopVtbl *loop;
    struct { Steinberg_Linux_ITimerHandler *handler; clap_id id; } timers[LOOPS];
    struct { Steinberg_Linux_IEventHandler *handler; int fd; } fds[LOOPS];
#endif
} Clap;

// ---- values. A CLAP parameter with steps counts them.

static double to_plain(Clap *c, uint32_t id, double value) {
    int steps = inner_steps(&c->inner, id);
    return steps ? (double)(int)(value * steps + 0.5) : value;
}

static double from_plain(Clap *c, uint32_t id, double value) {
    int steps = inner_steps(&c->inner, id);
    value = steps ? value / steps : value;
    return value >= 0 ? value > 1 ? 1 : value : 0;
}

// ---- what drip tells the host

static bool tell(Clap *c, uint32_t at, struct News n) {
    if (n.type == CLAP_EVENT_PARAM_VALUE) {
        clap_event_param_value_t e = {
            .header = {sizeof e, at, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0},
            .param_id = n.id, .note_id = -1, .port_index = -1, .channel = -1, .key = -1, .value = n.value,
        };
        return c->out->try_push(c->out, &e.header);
    }
    clap_event_param_gesture_t e = {.header = {sizeof e, at, CLAP_CORE_EVENT_SPACE_ID, n.type, 0}, .param_id = n.id};
    return c->out->try_push(c->out, &e.header);
}

static void tell_news(Clap *c) {
    unsigned out = atomic_load_explicit(&c->news_out, memory_order_relaxed);
    unsigned in = atomic_load_explicit(&c->news_in, memory_order_acquire);
    while (c->out && out != in && tell(c, 0, c->news[out % NEWS])) out++;
    atomic_store_explicit(&c->news_out, out, memory_order_release);
}

static void add_news(Clap *c, uint16_t type, uint32_t id, double value) {
    unsigned in = atomic_load_explicit(&c->news_in, memory_order_relaxed);
    if (in - atomic_load_explicit(&c->news_out, memory_order_acquire) < NEWS) {
        c->news[in % NEWS] = (struct News){type, id, value};
        atomic_store_explicit(&c->news_in, in + 1, memory_order_release);
    }
    if (c->host_params && c->host_params->request_flush) c->host_params->request_flush(c->host);
}

static void on_begin(void *who, uint32_t id) { add_news(who, CLAP_EVENT_PARAM_GESTURE_BEGIN, id, 0); }
static void on_move(void *who, uint32_t id, double value) { add_news(who, CLAP_EVENT_PARAM_VALUE, id, to_plain(who, id, value)); }
static void on_end(void *who, uint32_t id) { add_news(who, CLAP_EVENT_PARAM_GESTURE_END, id, 0); }
static void on_changed(void *who) {
    Clap *c = who;
    if (c->host_state) c->host_state->mark_dirty(c->host);
}
static void on_resize(void *who, int width, int height) {
    Clap *c = who;
    if (c->host_gui) c->host_gui->request_resize(c->host, (uint32_t)width, (uint32_t)height);
}
static void on_heard(void *who, int at, uint32_t id, double value) {
    Clap *c = who;
    if (c->out) tell(c, (uint32_t)at, (struct News){CLAP_EVENT_PARAM_VALUE, id, to_plain(c, id, value)});
}
static const Outer OUTER = {on_begin, on_move, on_end, on_changed, on_resize, on_heard};

// ---- the ports

enum { PORT_SIDE = 100, CONFIG_STEREO = 0, CONFIG_DRUMS = 1 };

static uint32_t ports_of(bool apart, bool is_input) { return is_input ? 1 : apart ? INNER_OUTS : 1; }

static bool port_info(Clap *c, bool apart, uint32_t index, bool is_input, clap_audio_port_info_t *info) {
    if (index >= ports_of(apart, is_input)) return false;
    memset(info, 0, sizeof *info);
    info->id = is_input ? PORT_SIDE : index;
    if (is_input) snprintf(info->name, sizeof info->name, "sidechain");
    else inner_out_name(&c->inner, (int)index, info->name);
    info->flags = !is_input && index == 0 ? CLAP_AUDIO_PORT_IS_MAIN : 0;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}

static uint32_t CLAP_ABI ports_count(const clap_plugin_t *p, bool is_input) { return ports_of(DRIP(p)->apart, is_input); }
static bool CLAP_ABI ports_get(const clap_plugin_t *p, uint32_t index, bool is_input, clap_audio_port_info_t *info) {
    return port_info(DRIP(p), DRIP(p)->apart, index, is_input, info);
}
static const clap_plugin_audio_ports_t PORTS = {ports_count, ports_get};

static uint32_t CLAP_ABI configs_count(const clap_plugin_t *p) { (void)p; return 2; }
static bool CLAP_ABI configs_get(const clap_plugin_t *p, uint32_t index, clap_audio_ports_config_t *config) {
    (void)p;
    if (index > 1) return false;
    memset(config, 0, sizeof *config);
    config->id = index;
    snprintf(config->name, sizeof config->name, "%s", index == CONFIG_DRUMS ? "each drum apart" : "stereo");
    config->input_port_count = 1;
    config->output_port_count = ports_of(index == CONFIG_DRUMS, false);
    config->has_main_output = true;
    config->main_output_channel_count = 2;
    config->main_output_port_type = CLAP_PORT_STEREO;
    return true;
}

// A drum with its own output leaves the main one, so that happens only if someone listens there.
static void use_outs(Clap *c) {
    for (int i = 1; i < INNER_OUTS; i++) inner_use_out(&c->inner, i, c->apart && !(c->closed & 1u << i));
}

static bool CLAP_ABI configs_select(const clap_plugin_t *p, clap_id id) {
    if (id > CONFIG_DRUMS || DRIP(p)->active) return false;
    DRIP(p)->apart = id == CONFIG_DRUMS;
    DRIP(p)->closed = 0;
    use_outs(DRIP(p));
    return true;
}
static const clap_plugin_audio_ports_config_t CONFIGS = {configs_count, configs_get, configs_select};

static clap_id CLAP_ABI config_now(const clap_plugin_t *p) { return DRIP(p)->apart ? CONFIG_DRUMS : CONFIG_STEREO; }
static bool CLAP_ABI config_port(const clap_plugin_t *p, clap_id id, uint32_t index, bool is_input, clap_audio_port_info_t *info) {
    return id <= CONFIG_DRUMS && port_info(DRIP(p), id == CONFIG_DRUMS, index, is_input, info);
}
static const clap_plugin_audio_ports_config_info_t CONFIG_INFO = {config_now, config_port};

static bool CLAP_ABI activation_any_time(const clap_plugin_t *p) { (void)p; return true; }
static bool CLAP_ABI activation_set(const clap_plugin_t *p, bool is_input, uint32_t index, bool on, uint32_t sample_size) {
    (void)sample_size;
    Clap *c = DRIP(p);
    if (index >= ports_of(c->apart, is_input)) return false;
    if (is_input) {
        c->side_open = on;
        if (!on) inner_use_side(&c->inner, c->side_used = false);
        return true;
    }
    c->closed = on ? c->closed & ~(1u << index) : c->closed | 1u << index;
    use_outs(c);
    return true;
}
static const clap_plugin_audio_ports_activation_t ACTIVATION = {activation_any_time, activation_set};

static uint32_t CLAP_ABI notes_count(const clap_plugin_t *p, bool is_input) { (void)p; return is_input; }
static bool CLAP_ABI notes_get(const clap_plugin_t *p, uint32_t index, bool is_input, clap_note_port_info_t *info) {
    (void)p;
    if (index > 0 || !is_input) return false;
    memset(info, 0, sizeof *info);
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
    info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI; // bends, wheels and pedals only come that way
    snprintf(info->name, sizeof info->name, "notes");
    return true;
}
static const clap_plugin_note_ports_t NOTE_PORTS = {notes_count, notes_get};

// ---- parameters

static void take(Clap *c, const clap_event_header_t *h);

static uint32_t CLAP_ABI params_count(const clap_plugin_t *p) { return (uint32_t)DRIP(p)->inner.param_count; }

static bool CLAP_ABI params_info(const clap_plugin_t *p, uint32_t index, clap_param_info_t *info) {
    Param param;
    if (index >= params_count(p) || !inner_param(&DRIP(p)->inner, (int)index, &param)) return false;
    memset(info, 0, sizeof *info);
    info->id = param.id;
    info->flags = (param.steps ? CLAP_PARAM_IS_STEPPED : 0) | (param.steps > 1 ? CLAP_PARAM_IS_ENUM : 0)
        | (param.hidden ? CLAP_PARAM_IS_HIDDEN : 0) | (param.automates ? CLAP_PARAM_IS_AUTOMATABLE : 0);
    snprintf(info->name, sizeof info->name, "%s", param.name);
    snprintf(info->module, sizeof info->module, "%s", param.group);
    info->max_value = param.steps ? param.steps : 1;
    info->default_value = to_plain(DRIP(p), param.id, param.rest);
    return true;
}

static bool CLAP_ABI params_value(const clap_plugin_t *p, clap_id id, double *out) {
    Clap *c = DRIP(p);
    if (!inner_known(&c->inner, id)) return false;
    *out = to_plain(c, id, inner_get(&c->inner, id));
    return true;
}

static bool CLAP_ABI params_text(const clap_plugin_t *p, clap_id id, double value, char *out, uint32_t room) {
    Clap *c = DRIP(p);
    return inner_known(&c->inner, id) && inner_text(&c->inner, id, from_plain(c, id, value), out, room);
}

static bool CLAP_ABI params_typed(const clap_plugin_t *p, clap_id id, const char *text, double *out) {
    Clap *c = DRIP(p);
    double value;
    if (!inner_known(&c->inner, id) || !inner_value(&c->inner, id, text, &value)) return false;
    *out = to_plain(c, id, value);
    return true;
}

static void CLAP_ABI params_flush(const clap_plugin_t *p, const clap_input_events_t *in, const clap_output_events_t *out) {
    Clap *c = DRIP(p);
    float *none[INNER_OUTS * 2] = {0};
    c->out = out;
    tell_news(c);
    if (c->active) inner_block(&c->inner, none, NULL, 0);
    for (uint32_t i = 0, n = in->size(in); i < n; i++) {
        const clap_event_header_t *h = in->get(in, i);
        if (c->active) {
            take(c, h);
        } else if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE) {
            const clap_event_param_value_t *e = (const clap_event_param_value_t *)h;
            if (inner_known(&c->inner, e->param_id)) inner_set(&c->inner, e->param_id, from_plain(c, e->param_id, e->value));
        }
    }
    if (c->active) inner_finish(&c->inner);
    c->out = NULL;
}
static const clap_plugin_params_t PARAMETERS = {params_count, params_info, params_value, params_text, params_typed, params_flush};

// ---- what a project keeps

static bool CLAP_ABI state_save(const clap_plugin_t *p, const clap_ostream_t *stream) {
    size_t length = 0, at = 0;
    unsigned char *bytes = inner_save(&DRIP(p)->inner, &length);
    while (bytes && at < length) {
        int64_t n = stream->write(stream, bytes + at, length - at);
        if (n <= 0) break;
        at += (size_t)n;
    }
    free(bytes);
    return length > 0 && at == length;
}

static bool CLAP_ABI state_load(const clap_plugin_t *p, const clap_istream_t *stream) {
    Clap *c = DRIP(p);
    unsigned char *bytes = NULL;
    size_t length = 0, room = 0;
    for (;;) {
        if (length == room) {
            unsigned char *more = room < 1 << 24 ? realloc(bytes, room = room ? room * 2 : 1 << 14) : NULL;
            if (!more) {
                free(bytes);
                return false;
            }
            bytes = more;
        }
        int64_t n = stream->read(stream, bytes + length, room - length);
        if (n == 0) break;
        if (n < 0) {
            free(bytes);
            return false;
        }
        length += (size_t)n;
    }
    bool fine = inner_load(&c->inner, bytes, length);
    free(bytes);
    if (fine && c->host_params) c->host_params->rescan(c->host, CLAP_PARAM_RESCAN_VALUES);
    return fine;
}
static const clap_plugin_state_t STATE = {state_save, state_load};

static uint32_t CLAP_ABI tail_get(const clap_plugin_t *p) { return (uint32_t)(DRIP(p)->inner.rate * 12); }
static const clap_plugin_tail_t TAIL = {tail_get};

// ---- the window

#ifdef __linux__
// The window wants VST3's loop. This is one, on top of the timers and files of a CLAP host.
static Steinberg_uint32 CALL one(void *p) { (void)p; return 1; }
static Steinberg_tresult CALL loop_query(void *p, const Steinberg_TUID iid, void **out) {
    bool mine = memcmp(iid, Steinberg_FUnknown_iid, 16) == 0 || memcmp(iid, Steinberg_Linux_IRunLoop_iid, 16) == 0;
    *out = mine ? p : NULL;
    return mine ? Steinberg_kResultOk : Steinberg_kNoInterface;
}
static Steinberg_tresult CALL loop_add_fd(void *p, Steinberg_Linux_IEventHandler *handler, Steinberg_Linux_FileDescriptor fd) {
    Clap *c = OF(Clap, loop, p);
    // A host without this still has the timer, which looks for events too.
    if (!c->host_fd) return Steinberg_kResultOk;
    for (int i = 0; i < LOOPS; i++) {
        if (c->fds[i].handler) continue;
        if (!c->host_fd->register_fd(c->host, fd, CLAP_POSIX_FD_READ)) return Steinberg_kResultOk;
        c->fds[i].handler = handler;
        c->fds[i].fd = fd;
        return Steinberg_kResultOk;
    }
    return Steinberg_kResultFalse;
}
static Steinberg_tresult CALL loop_drop_fd(void *p, Steinberg_Linux_IEventHandler *handler) {
    Clap *c = OF(Clap, loop, p);
    for (int i = 0; i < LOOPS; i++) {
        if (c->fds[i].handler != handler) continue;
        c->host_fd->unregister_fd(c->host, c->fds[i].fd);
        c->fds[i].handler = NULL;
    }
    return Steinberg_kResultOk;
}
static Steinberg_tresult CALL loop_add_timer(void *p, Steinberg_Linux_ITimerHandler *handler, Steinberg_Linux_TimerInterval every) {
    Clap *c = OF(Clap, loop, p);
    for (int i = 0; i < LOOPS; i++) {
        if (c->timers[i].handler) continue;
        if (!c->host_timer || !c->host_timer->register_timer(c->host, (uint32_t)every, &c->timers[i].id)) break;
        c->timers[i].handler = handler;
        return Steinberg_kResultOk;
    }
    return Steinberg_kResultFalse;
}
static Steinberg_tresult CALL loop_drop_timer(void *p, Steinberg_Linux_ITimerHandler *handler) {
    Clap *c = OF(Clap, loop, p);
    for (int i = 0; i < LOOPS; i++) {
        if (c->timers[i].handler != handler) continue;
        c->host_timer->unregister_timer(c->host, c->timers[i].id);
        c->timers[i].handler = NULL;
    }
    return Steinberg_kResultOk;
}
static Steinberg_Linux_IRunLoopVtbl LOOP = {loop_query, one, one, loop_add_fd, loop_drop_fd, loop_add_timer, loop_drop_timer};

static void CLAP_ABI on_timer(const clap_plugin_t *p, clap_id id) {
    for (int i = 0; i < LOOPS; i++) {
        Steinberg_Linux_ITimerHandler *h = DRIP(p)->timers[i].handler;
        if (h && DRIP(p)->timers[i].id == id) h->lpVtbl->onTimer(h);
    }
}
static const clap_plugin_timer_support_t TIMERS = {on_timer};

static void CLAP_ABI on_fd(const clap_plugin_t *p, int fd, clap_posix_fd_flags_t flags) {
    (void)flags;
    for (int i = 0; i < LOOPS; i++) {
        Steinberg_Linux_IEventHandler *h = DRIP(p)->fds[i].handler;
        if (h && DRIP(p)->fds[i].fd == fd) h->lpVtbl->onFDIsSet(h, fd);
    }
}
static const clap_plugin_posix_fd_support_t FDS = {on_fd};
#endif

static bool CLAP_ABI gui_supports(const clap_plugin_t *p, const char *api, bool floating) {
#ifdef __linux__
    if (!DRIP(p)->host_timer) return false; // nothing would ever move
#endif
    (void)p;
    return !floating && strcmp(api, WINDOW) == 0;
}
static bool CLAP_ABI gui_prefers(const clap_plugin_t *p, const char **api, bool *floating) {
    (void)p;
    *api = WINDOW;
    *floating = false;
    return true;
}
static bool CLAP_ABI gui_create(const clap_plugin_t *p, const char *api, bool floating) { return gui_supports(p, api, floating) && inner_view_open(&DRIP(p)->inner); }
static void CLAP_ABI gui_destroy(const clap_plugin_t *p) { inner_view_close(&DRIP(p)->inner); }
static bool CLAP_ABI gui_scale(const clap_plugin_t *p, double scale) {
#ifdef __APPLE__
    (void)p, (void)scale;
    return false; // a Mac's own points do it
#else
    inner_view_scale(&DRIP(p)->inner, scale);
    return true;
#endif
}
static bool CLAP_ABI gui_size(const clap_plugin_t *p, uint32_t *width, uint32_t *height) {
    int w, h;
    inner_view_size(&DRIP(p)->inner, &w, &h);
    *width = (uint32_t)w, *height = (uint32_t)h;
    return w > 0;
}
static bool CLAP_ABI gui_can_resize(const clap_plugin_t *p) { (void)p; return true; }
static bool CLAP_ABI gui_hints(const clap_plugin_t *p, clap_gui_resize_hints_t *hints) {
    (void)p;
    *hints = (clap_gui_resize_hints_t){true, true, true, INNER_WIDTH, INNER_HEIGHT};
    return true;
}
static bool CLAP_ABI gui_adjust(const clap_plugin_t *p, uint32_t *width, uint32_t *height) {
    int w = *width < 1 << 15 ? (int)*width : 1 << 15, h = *height < 1 << 15 ? (int)*height : 1 << 15;
    inner_view_fit(&DRIP(p)->inner, &w, &h);
    *width = (uint32_t)w, *height = (uint32_t)h;
    return DRIP(p)->inner.view != NULL;
}
static bool CLAP_ABI gui_resize(const clap_plugin_t *p, uint32_t width, uint32_t height) {
    if (!DRIP(p)->inner.view || !width || !height || width > 1 << 15 || height > 1 << 15) return false;
    inner_view_resize(&DRIP(p)->inner, (int)width, (int)height);
    return true;
}
static bool CLAP_ABI gui_parent(const clap_plugin_t *p, const clap_window_t *window) {
    if (strcmp(window->api, WINDOW) != 0) return false;
#ifdef __linux__
    return inner_view_attach(&DRIP(p)->inner, (void *)(uintptr_t)window->x11);
#else
    return inner_view_attach(&DRIP(p)->inner, window->ptr);
#endif
}
static bool CLAP_ABI gui_transient(const clap_plugin_t *p, const clap_window_t *window) { (void)p, (void)window; return false; }
static void CLAP_ABI gui_title(const clap_plugin_t *p, const char *title) { (void)p, (void)title; }
static bool CLAP_ABI gui_show(const clap_plugin_t *p) { return DRIP(p)->inner.view != NULL; }
static bool CLAP_ABI gui_hide(const clap_plugin_t *p) { return DRIP(p)->inner.view != NULL; }
static const clap_plugin_gui_t GUI = {
    gui_supports, gui_prefers, gui_create, gui_destroy, gui_scale, gui_size, gui_can_resize, gui_hints,
    gui_adjust, gui_resize, gui_parent, gui_transient, gui_title, gui_show, gui_hide,
};

// ---- sound

static void time_is(Clap *c, const clap_event_transport_t *t) {
    if (!t) return;
    double tempo = t->flags & CLAP_TRANSPORT_HAS_TEMPO ? t->tempo : 0;
    bool knows = t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
    inner_time(&c->inner, tempo, knows, knows ? (double)t->song_pos_beats / CLAP_BEATTIME_FACTOR : 0, t->flags & CLAP_TRANSPORT_IS_PLAYING);
}

static void let_go(Clap *c, int at, int channel, int key) {
    // Less than zero stands for all of them.
    for (int ch = channel < 0 ? 0 : channel; ch < (channel < 0 ? 16 : channel + 1); ch++) {
        for (int k = key < 0 ? 0 : key; k < (key < 0 ? 128 : key + 1); k++) {
            uint32_t bit = 1u << k % 32, *held = &c->held[ch][k / 32];
            if ((channel < 0 || key < 0) && !(*held & bit)) continue;
            *held &= ~bit;
            inner_note(&c->inner, at, ch, k, 0);
        }
    }
}

static void take(Clap *c, const clap_event_header_t *h) {
    if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
    int at = h->time > INT32_MAX ? INT32_MAX : (int)h->time;
    switch (h->type) {
        case CLAP_EVENT_NOTE_ON:
        case CLAP_EVENT_NOTE_OFF:
        case CLAP_EVENT_NOTE_CHOKE: {
            const clap_event_note_t *e = (const clap_event_note_t *)h;
            if (e->channel > 15 || e->key > 127) return;
            if (h->type != CLAP_EVENT_NOTE_ON) {
                let_go(c, at, e->channel, e->key);
            } else if (e->key >= 0) {
                int channel = e->channel < 0 ? 0 : e->channel;
                c->held[channel][e->key / 32] |= 1u << e->key % 32;
                inner_note(&c->inner, at, channel, e->key, e->velocity > 0.008 ? e->velocity : 0.008);
            }
            return;
        }
        case CLAP_EVENT_NOTE_EXPRESSION: {
            const clap_event_note_expression_t *e = (const clap_event_note_expression_t *)h;
            if (e->expression_id != CLAP_NOTE_EXPRESSION_PRESSURE || e->channel > 15 || e->key < 0 || e->key > 127) return;
            inner_pressure(&c->inner, at, e->channel < 0 ? 0 : e->channel, e->key, e->value);
            return;
        }
        case CLAP_EVENT_PARAM_VALUE: {
            const clap_event_param_value_t *e = (const clap_event_param_value_t *)h;
            if (inner_known(&c->inner, e->param_id)) inner_turn(&c->inner, at, e->param_id, from_plain(c, e->param_id, e->value));
            return;
        }
        case CLAP_EVENT_MIDI: {
            const clap_event_midi_t *e = (const clap_event_midi_t *)h;
            inner_midi(&c->inner, at, e->data[0], e->data[1], e->data[2]);
            return;
        }
        case CLAP_EVENT_TRANSPORT:
            inner_until(&c->inner, at);
            time_is(c, (const clap_event_transport_t *)h);
            return;
    }
}

static bool any_sound(const float *s, uint32_t n) {
    for (uint32_t i = 0; s && i < n; i++) if (s[i] != 0) return true;
    return false;
}

static clap_process_status CLAP_ABI plugin_process(const clap_plugin_t *p, const clap_process_t *data) {
    Clap *c = DRIP(p);
    if (!c->active) return CLAP_PROCESS_ERROR;
    float *outs[INNER_OUTS * 2] = {0}, *side[2] = {0};
    for (uint32_t i = 0; i < data->audio_outputs_count && i < ports_of(c->apart, false); i++) {
        clap_audio_buffer_t *b = &data->audio_outputs[i];
        if (!b->data32 || b->channel_count < 2) continue;
        outs[i * 2] = b->data32[0], outs[i * 2 + 1] = b->data32[1];
        b->constant_mask = 0;
    }
    if (c->side_open && data->audio_inputs_count) {
        const clap_audio_buffer_t *b = &data->audio_inputs[0];
        for (uint32_t i = 0; b->data32 && i < 2 && i < b->channel_count; i++) side[i] = b->data32[i];
        // Every port counts as open, so only what comes in tells whether something is plugged in.
        if (!c->side_used && (any_sound(side[0], data->frames_count) || any_sound(side[1], data->frames_count))) inner_use_side(&c->inner, c->side_used = true);
    }
    c->out = data->out_events;
    tell_news(c);
    inner_block(&c->inner, outs, side, (int)data->frames_count);
    time_is(c, data->transport);
    for (uint32_t i = 0, n = data->in_events->size(data->in_events); i < n; i++) take(c, data->in_events->get(data->in_events, i));
    bool fine = inner_finish(&c->inner);
    c->out = NULL;
    return fine ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_ERROR; // its sequencer and its keyboard may play at any time
}

// ---- the plugin

static bool CLAP_ABI plugin_init(const clap_plugin_t *p) {
    Clap *c = DRIP(p);
    c->host_params = c->host->get_extension(c->host, CLAP_EXT_PARAMS);
    c->host_state = c->host->get_extension(c->host, CLAP_EXT_STATE);
    c->host_gui = c->host->get_extension(c->host, CLAP_EXT_GUI);
#ifdef __linux__
    c->host_timer = c->host->get_extension(c->host, CLAP_EXT_TIMER_SUPPORT);
    c->host_fd = c->host->get_extension(c->host, CLAP_EXT_POSIX_FD_SUPPORT);
#endif
    if (!inner_open(&c->inner, &OUTER, c)) return false;
#ifdef __linux__
    c->loop = &LOOP;
    c->inner.run_loop = &c->loop;
#endif
    return true;
}

static void CLAP_ABI plugin_destroy(const clap_plugin_t *p) {
    inner_close(&DRIP(p)->inner);
    free(DRIP(p));
}

static bool CLAP_ABI plugin_activate(const clap_plugin_t *p, double rate, uint32_t least, uint32_t most) {
    (void)least;
    Clap *c = DRIP(p);
    memset(c->held, 0, sizeof c->held);
    c->side_used = false;
    inner_use_side(&c->inner, false);
    return c->active = inner_start(&c->inner, rate, (int)most);
}
static void CLAP_ABI plugin_deactivate(const clap_plugin_t *p) {
    DRIP(p)->active = false;
    inner_stop(&DRIP(p)->inner);
}
static bool CLAP_ABI plugin_start(const clap_plugin_t *p) { (void)p; return true; }
static void CLAP_ABI plugin_stop(const clap_plugin_t *p) { (void)p; }
static void CLAP_ABI plugin_reset(const clap_plugin_t *p) {
    memset(DRIP(p)->held, 0, sizeof DRIP(p)->held);
    inner_hush(&DRIP(p)->inner);
}
static void CLAP_ABI plugin_main_thread(const clap_plugin_t *p) { (void)p; }

static const void *CLAP_ABI plugin_extension(const clap_plugin_t *p, const char *id) {
    (void)p;
    static const struct { const char *id; const void *what; } all[] = {
        {CLAP_EXT_AUDIO_PORTS, &PORTS}, {CLAP_EXT_AUDIO_PORTS_CONFIG, &CONFIGS},
        {CLAP_EXT_AUDIO_PORTS_CONFIG_INFO, &CONFIG_INFO}, {CLAP_EXT_AUDIO_PORTS_CONFIG_INFO_COMPAT, &CONFIG_INFO},
        {CLAP_EXT_AUDIO_PORTS_ACTIVATION, &ACTIVATION}, {CLAP_EXT_AUDIO_PORTS_ACTIVATION_COMPAT, &ACTIVATION},
        {CLAP_EXT_NOTE_PORTS, &NOTE_PORTS}, {CLAP_EXT_PARAMS, &PARAMETERS}, {CLAP_EXT_STATE, &STATE},
        {CLAP_EXT_TAIL, &TAIL}, {CLAP_EXT_GUI, &GUI},
#ifdef __linux__
        {CLAP_EXT_TIMER_SUPPORT, &TIMERS}, {CLAP_EXT_POSIX_FD_SUPPORT, &FDS},
#endif
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (strcmp(id, all[i].id) == 0) return all[i].what;
    return NULL;
}

static const char *const FEATURES[] = {
    CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER, CLAP_PLUGIN_FEATURE_DRUM_MACHINE, CLAP_PLUGIN_FEATURE_STEREO, NULL,
};
static const clap_plugin_descriptor_t DESCRIPTOR = {
    .clap_version = CLAP_VERSION_INIT, .id = "synth.drip.drip", .name = "drip", .vendor = "drip",
    .url = "https://github.com/jondot/dripsynth", .manual_url = "", .support_url = "https://github.com/jondot/dripsynth/issues",
    .version = DRIP_VERSION, .description = "A cute synthesizer and drum machine", .features = FEATURES,
};

static uint32_t CLAP_ABI factory_count(const clap_plugin_factory_t *f) { (void)f; return 1; }
static const clap_plugin_descriptor_t *CLAP_ABI factory_descriptor(const clap_plugin_factory_t *f, uint32_t index) { (void)f; return index == 0 ? &DESCRIPTOR : NULL; }
static const clap_plugin_t *CLAP_ABI factory_create(const clap_plugin_factory_t *f, const clap_host_t *host, const char *id) {
    (void)f;
    if (!clap_version_is_compatible(host->clap_version) || strcmp(id, DESCRIPTOR.id) != 0) return NULL;
    Clap *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->host = host;
    c->side_open = true;
    c->plugin = (clap_plugin_t){
        &DESCRIPTOR, c, plugin_init, plugin_destroy, plugin_activate, plugin_deactivate, plugin_start, plugin_stop,
        plugin_reset, plugin_process, plugin_extension, plugin_main_thread,
    };
    return &c->plugin;
}
static const clap_plugin_factory_t FACTORY = {factory_count, factory_descriptor, factory_create};

static atomic_int users;
static bool CLAP_ABI entry_init(const char *path) { (void)path; atomic_fetch_add(&users, 1); return true; }
static void CLAP_ABI entry_deinit(void) { if (atomic_fetch_sub(&users, 1) == 1) drip_unload(); }
static const void *CLAP_ABI entry_factory(const char *id) { return strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &FACTORY : NULL; }

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {CLAP_VERSION_INIT, entry_init, entry_deinit, entry_factory};
