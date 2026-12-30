// drip as an Audio Unit, for Logic, GarageBand and the other hosts on a Mac.
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if __has_include(<AudioToolbox/AudioToolbox.h>)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#else
#include "mac/audio.h" // for building on another system, which has no Mac headers
#endif

#include "au.h"
#include "inner.h"
#include "drip.h"
#include "version.h"

enum {
    KIND_APART = 'drpd', // the one where each drum has an output of its own
    PRESET = 39,         // drip's parameter for which sound it is
    PRESETS_MOST = 1023, // what its value of 1 stands for
    EVENTS = 4096, PLANS = EVENTS * 2, WATCHERS = 32, GROUPS = 32,
    RAMP_STEP = 64,
};

typedef struct Happens {
    enum { MIDI, TURN, RAMP } kind;
    int at, length; // the length of a ramp
    unsigned char midi[3];
    uint32_t id;
    double from, to;
} Happens;

struct Au {
    AudioComponentPlugInInterface calls; // the host sees only this
    AudioComponentInstance unit;
    Inner inner;
    OSType kind;
    int outs, frames; // the most a block may have
    double rate;
    atomic_bool running, hush;
    void *holder;
    HostCallbackInfo host;
    char groups[GROUPS][INNER_NAME];
    int group_count;
    atomic_int preset; // which of drip's own sounds was picked, or -1 for one with the name `called`
    char called[INNER_NAME];
    OSStatus trouble;

    // What the host sends comes from any thread. The next block takes all of it.
    atomic_flag busy;
    Happens events[2][EVENTS];
    int event_count, side;
    Happens plan[PLANS]; // the block's events in their order, with each ramp as a row of turns
    int plan_count;

    // One block has all outputs, while a host asks for them one by one.
    float *sound, *channels[INNER_OUTS * 2];
    double made_at;
    int made_frames;
    unsigned made, listening; // a bit for each output

    struct Watcher { AudioUnitPropertyID id; AudioUnitPropertyListenerProc proc; void *who; } *watchers;
    int watcher_count, watcher_room;
    struct Notify { AURenderCallback proc; void *who; } notify[WATCHERS];
    int notify_count;
};

static void lock(Au *au) { while (atomic_flag_test_and_set_explicit(&au->busy, memory_order_acquire)) {} }
static void unlock(Au *au) { atomic_flag_clear_explicit(&au->busy, memory_order_release); }

// The host lets go of what these return.
static CFStringRef string(const char *text) { return CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8); }

// ---- values. A parameter with steps counts them.

static double to_plain(Au *au, uint32_t id, double value) {
    int steps = inner_steps(&au->inner, id);
    return steps ? floor(value * steps + 0.5) : value;
}
static double from_plain(Au *au, uint32_t id, double value) {
    int steps = inner_steps(&au->inner, id);
    value = steps ? floor(value + 0.5) / steps : value;
    return value >= 0 ? value > 1 ? 1 : value : 0;
}

// ---- telling the host

static void tell_watchers(Au *au, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element) {
    for (int i = 0; i < au->watcher_count; i++) {
        struct Watcher w = au->watchers[i];
        if (w.id == id) w.proc(w.who, au->unit, id, scope, element);
    }
}

static void tell(Au *au, int type, uint32_t id) {
    AudioUnitEvent e;
    memset(&e, 0, sizeof e);
    e.mEventType = (__typeof__(e.mEventType))type;
    e.mArgument.mParameter = (AudioUnitParameter){au->unit, id, kAudioUnitScope_Global, 0};
    AUEventListenerNotify(NULL, NULL, &e);
}

static void name_of_sound(Au *au, char *out, size_t room) {
    int preset = atomic_load(&au->preset);
    if (preset < 0) snprintf(out, room, "%s", au->called);
    else inner_text(&au->inner, PRESET, preset / (double)PRESETS_MOST, out, room);
}

// Which sound it is now. One from the user's own library has no number that a host knows.
static void sound_is(Au *au, double value) {
    int n = (int)(value * PRESETS_MOST + 0.5);
    if (n >= drip_preset_count()) {
        inner_text(&au->inner, PRESET, value, au->called, sizeof au->called);
        n = -1;
    }
    atomic_store(&au->preset, n);
}

static void on_begin(void *who, uint32_t id) { if (id != PRESET) tell(who, kAudioUnitEvent_BeginParameterChangeGesture, id); }
static void on_move(void *who, uint32_t id, double value) {
    if (id != PRESET) return tell(who, kAudioUnitEvent_ParameterValueChange, id);
    sound_is(who, value);
    tell_watchers(who, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0);
}
static void on_end(void *who, uint32_t id) { if (id != PRESET) tell(who, kAudioUnitEvent_EndParameterChangeGesture, id); }
static void on_changed(void *who) { tell_watchers(who, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0); }
static void on_resize(void *who, int width, int height) {
    Au *au = who;
    if (au->holder) au_holder_resize(au->holder, width, height);
}
static void on_heard(void *who, int at, uint32_t id, double value) {
    (void)at;
    if (id == PRESET) sound_is(who, value);
    else tell(who, kAudioUnitEvent_ParameterValueChange, id);
}
static const Outer OUTER = {on_begin, on_move, on_end, on_changed, on_resize, on_heard};

// ---- the window

int au_view_open(Au *au, void *holder, int *width, int *height) {
    if (au->holder) {
        void *old = au->holder;
        inner_view_close(&au->inner);
        au->holder = NULL;
        au_holder_forget(old);
    }
    if (!inner_view_open(&au->inner)) return 0;
    if (!inner_view_attach(&au->inner, holder)) {
        inner_view_close(&au->inner);
        return 0;
    }
    au->holder = holder;
    inner_view_size(&au->inner, width, height);
    return 1;
}

void au_view_close(Au *au, void *holder) {
    if (au->holder != holder) return;
    au->holder = NULL;
    inner_view_close(&au->inner);
}

void au_view_resize(Au *au, void *holder, int width, int height) {
    if (au->holder != holder || width < 1 || height < 1) return;
    inner_view_fit(&au->inner, &width, &height);
    int w, h;
    inner_view_size(&au->inner, &w, &h);
    if (w != width || h != height) inner_view_resize(&au->inner, width, height);
}

// ---- opening and closing

static OSStatus au_open(void *self, AudioComponentInstance unit) {
    Au *au = self;
    au->unit = unit;
    if (!inner_open(&au->inner, &OUTER, au)) {
        inner_close(&au->inner);
        return kAudioUnitErr_FailedInitialization;
    }
    for (int i = 0; i < au->inner.param_count; i++) {
        Param param;
        int g = 0;
        if (!inner_param(&au->inner, i, &param) || !*param.group) continue;
        while (g < au->group_count && strcmp(au->groups[g], param.group) != 0) g++;
        if (g == au->group_count && g < GROUPS) memcpy(au->groups[au->group_count++], param.group, INNER_NAME);
    }
    return noErr;
}

static void stop(Au *au) {
    if (!atomic_exchange(&au->running, false)) return;
    inner_stop(&au->inner);
    free(au->sound);
    au->sound = NULL;
}

static OSStatus au_close(void *self) {
    Au *au = self;
    void *holder = au->holder;
    stop(au);
    inner_close(&au->inner); // its window too
    au->holder = NULL;
    if (holder) au_holder_forget(holder);
    free(au->watchers);
    free(au);
    return noErr;
}

static OSStatus au_initialize(void *self) {
    Au *au = self;
    if (atomic_load(&au->running)) return noErr;
    au->sound = calloc((size_t)au->outs * 2 * (size_t)au->frames, sizeof *au->sound);
    if (!au->sound || !inner_start(&au->inner, au->rate, au->frames)) {
        free(au->sound);
        au->sound = NULL;
        return kAudioUnitErr_FailedInitialization;
    }
    for (int i = 0; i < INNER_OUTS * 2; i++) au->channels[i] = i < au->outs * 2 ? au->sound + (size_t)i * (size_t)au->frames : NULL;
    // A drum stays in the main output until someone asks for its own.
    for (int i = 1; i < INNER_OUTS; i++) inner_use_out(&au->inner, i, false);
    au->listening = 1;
    au->made_frames = 0;
    atomic_store(&au->hush, false);
    lock(au);
    au->event_count = 0;
    unlock(au);
    atomic_store(&au->running, true);
    return noErr;
}

static OSStatus au_uninitialize(void *self) { stop(self); return noErr; }

// ---- properties

static bool format_fits(const AudioStreamBasicDescription *f) {
    return f->mFormatID == kAudioFormatLinearPCM && f->mChannelsPerFrame == 2 && f->mBitsPerChannel == 32
        && (f->mFormatFlags & (kAudioFormatFlagIsFloat | kAudioFormatFlagIsNonInterleaved)) == (kAudioFormatFlagIsFloat | kAudioFormatFlagIsNonInterleaved)
        && f->mBytesPerFrame == 4 && f->mFramesPerPacket == 1 && f->mBytesPerPacket == 4;
}
static bool rate_fits(double rate) { return rate >= 8000 && rate <= 384000; }

static int params_shown(Au *au, UInt32 *ids) {
    int n = 0;
    for (int i = 0; i < au->inner.param_count; i++) {
        Param param;
        if (!inner_param(&au->inner, i, &param) || param.hidden) continue;
        if (ids) ids[n] = param.id;
        n++;
    }
    return n;
}

static bool find_param(Au *au, uint32_t id, Param *out) {
    for (int i = 0; i < au->inner.param_count; i++) if (inner_param(&au->inner, i, out) && out->id == id) return !out->hidden;
    return false;
}

static OSStatus au_property_info(void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32 *size_out, Boolean *writable_out) {
    Au *au = self;
    UInt32 size = 0;
    bool writable = false, output = false;
    switch (id) {
        case kAudioUnitProperty_ClassInfo: size = sizeof(CFPropertyListRef), writable = true; break;
        case kAudioUnitProperty_ParameterList: size = scope == kAudioUnitScope_Global ? (UInt32)params_shown(au, NULL) * sizeof(AudioUnitParameterID) : 0; break;
        case kAudioUnitProperty_ParameterInfo: size = sizeof(AudioUnitParameterInfo); break;
        case kAudioUnitProperty_SampleRate: size = sizeof(Float64), writable = output = true; break;
        case kAudioUnitProperty_StreamFormat: size = sizeof(AudioStreamBasicDescription), writable = output = true; break;
        case kAudioUnitProperty_ElementName: size = sizeof(CFStringRef), output = true; break;
        case kAudioUnitProperty_ElementCount: size = sizeof(UInt32); break;
        case kAudioUnitProperty_Latency: case kAudioUnitProperty_TailTime: size = sizeof(Float64); break;
        case kAudioUnitProperty_SupportedNumChannels: size = sizeof(AUChannelInfo); break;
        case kAudioUnitProperty_MaximumFramesPerSlice: size = sizeof(UInt32), writable = true; break;
        case kAudioUnitProperty_ParameterValueStrings: size = sizeof(CFArrayRef); break;
        case kAudioUnitProperty_LastRenderError: size = sizeof(OSStatus); break;
        case kAudioUnitProperty_FactoryPresets: size = sizeof(CFArrayRef); break;
        case kAudioUnitProperty_HostCallbacks: size = sizeof(HostCallbackInfo), writable = true; break;
        case kAudioUnitProperty_CocoaUI: size = sizeof(AudioUnitCocoaViewInfo); break;
        case kAudioUnitProperty_ParameterStringFromValue: size = sizeof(AudioUnitParameterStringFromValue); break;
        case kAudioUnitProperty_ParameterClumpName: size = sizeof(AudioUnitParameterNameInfo); break;
        case kAudioUnitProperty_PresentPreset: size = sizeof(AUPreset), writable = true; break;
        case kAudioUnitProperty_ParameterValueFromString: size = sizeof(AudioUnitParameterValueFromString); break;
        case kMusicDeviceProperty_InstrumentCount: case kMusicDeviceProperty_SupportsStartStopNote: size = sizeof(UInt32); break;
        case AU_ITSELF: size = sizeof(void *); break;
        default: return kAudioUnitErr_InvalidProperty;
    }
    // Most of them are about the whole. Some are about an output, and two take any scope.
    bool any = id == kAudioUnitProperty_ElementCount || id == kAudioUnitProperty_ParameterList;
    if (scope > kAudioUnitScope_Output) return kAudioUnitErr_InvalidScope;
    if (output ? scope == kAudioUnitScope_Input : !any && scope != kAudioUnitScope_Global) return output ? kAudioUnitErr_InvalidElement : kAudioUnitErr_InvalidScope;
    if (output && element >= (scope == kAudioUnitScope_Output ? (UInt32)au->outs : 1)) return kAudioUnitErr_InvalidElement;
    if (id == kAudioUnitProperty_ElementName && scope != kAudioUnitScope_Output) return kAudioUnitErr_InvalidProperty;
    if (id == kAudioUnitProperty_ParameterInfo || id == kAudioUnitProperty_ParameterValueStrings) {
        Param param;
        if (!find_param(au, element, &param)) return kAudioUnitErr_InvalidParameter;
        if (id == kAudioUnitProperty_ParameterValueStrings && param.steps < 2) return kAudioUnitErr_InvalidProperty;
    }
    if (size_out) *size_out = size;
    if (writable_out) *writable_out = writable;
    return noErr;
}

static void parameter_info(Au *au, uint32_t id, AudioUnitParameterInfo *info) {
    Param param;
    if (!find_param(au, id, &param)) return;
    snprintf(info->name, sizeof info->name, "%s", param.name);
    info->cfNameString = string(param.name);
    info->unit = param.steps == 0 ? kAudioUnitParameterUnit_Generic : param.steps == 1 ? kAudioUnitParameterUnit_Boolean : kAudioUnitParameterUnit_Indexed;
    info->maxValue = param.steps ? (Float32)param.steps : 1;
    info->defaultValue = (Float32)to_plain(au, id, param.rest);
    UInt32 flags = kAudioUnitParameterFlag_HasCFNameString | kAudioUnitParameterFlag_CFNameRelease | kAudioUnitParameterFlag_ValuesHaveStrings
        | (UInt32)kAudioUnitParameterFlag_IsReadable | (UInt32)kAudioUnitParameterFlag_IsWritable;
    if (!param.steps) flags |= kAudioUnitParameterFlag_IsHighResolution | kAudioUnitParameterFlag_CanRamp;
    for (int g = 0; g < au->group_count; g++) {
        if (strcmp(au->groups[g], param.group) != 0) continue;
        info->clumpID = (UInt32)g + 1; // 0 is the system's
        flags |= kAudioUnitParameterFlag_HasClump;
    }
    info->flags = (__typeof__(info->flags))flags;
}

static CFArrayRef value_strings(Au *au, uint32_t id) {
    int count = inner_steps(&au->inner, id) + 1;
    const void **all = calloc((size_t)count, sizeof *all);
    if (!all) return NULL;
    for (int i = 0; i < count; i++) {
        char text[INNER_NAME] = "";
        inner_text(&au->inner, id, (double)i / (count - 1), text, sizeof text);
        all[i] = string(text);
    }
    CFArrayRef list = CFArrayCreate(NULL, all, count, &kCFTypeArrayCallBacks);
    for (int i = 0; i < count; i++) CFRelease(all[i]);
    free(all);
    return list;
}

// The list only points at the presets, so those stay for good.
static CFArrayRef factory_presets(Au *au) {
    static AUPreset presets[PRESETS_MOST + 1];
    static const void *all[PRESETS_MOST + 1];
    static atomic_flag making = ATOMIC_FLAG_INIT;
    static bool made;
    int count = drip_preset_count();
    while (atomic_flag_test_and_set(&making)) {}
    for (int i = 0; !made && i < count; i++) {
        char name[INNER_NAME] = "";
        inner_text(&au->inner, PRESET, i / (double)PRESETS_MOST, name, sizeof name);
        presets[i] = (AUPreset){i, string(name)};
        all[i] = &presets[i];
    }
    made = true;
    atomic_flag_clear(&making);
    return CFArrayCreate(NULL, all, count, NULL);
}

static void put(CFMutableDictionaryRef all, const char *key, CFTypeRef value) {
    CFStringRef name = string(key);
    if (value) CFDictionarySetValue(all, name, value);
    CFRelease(name);
    if (value) CFRelease(value);
}
static CFNumberRef number(OSType value) {
    SInt32 n = (SInt32)value;
    return CFNumberCreate(NULL, kCFNumberSInt32Type, &n);
}

// What a project keeps, in the dictionary that every Audio Unit has.
static CFPropertyListRef save(Au *au) {
    size_t length = 0;
    unsigned char *bytes = inner_save(&au->inner, &length);
    if (!bytes) return NULL;
    char name[INNER_NAME] = "";
    name_of_sound(au, name, sizeof name);
    CFMutableDictionaryRef all = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    put(all, "version", number(0));
    put(all, "type", number(kAudioUnitType_MusicDevice));
    put(all, "subtype", number(au->kind));
    put(all, "manufacturer", number('Drip'));
    put(all, "name", string(name));
    put(all, "data", CFDataCreate(NULL, bytes, (CFIndex)length));
    free(bytes);
    return all;
}

static CFTypeRef get(CFDictionaryRef all, const char *key, CFTypeID type) {
    CFStringRef name = string(key);
    CFTypeRef value = CFDictionaryGetValue(all, name);
    CFRelease(name);
    return value && CFGetTypeID(value) == type ? value : NULL;
}

static OSStatus load(Au *au, CFPropertyListRef list) {
    if (!list || CFGetTypeID(list) != CFDictionaryGetTypeID()) return kAudioUnitErr_InvalidPropertyValue;
    CFNumberRef maker = get(list, "manufacturer", CFNumberGetTypeID());
    SInt32 who = 0;
    if (!maker || !CFNumberGetValue(maker, kCFNumberSInt32Type, &who) || who != 'Drip') return kAudioUnitErr_InvalidPropertyValue;
    CFDataRef data = get(list, "data", CFDataGetTypeID());
    if (!data || !inner_load(&au->inner, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data))) return kAudioUnitErr_InvalidPropertyValue;
    CFStringRef name = get(list, "name", CFStringGetTypeID());
    if (!name || !CFStringGetCString(name, au->called, sizeof au->called, kCFStringEncodingUTF8)) snprintf(au->called, sizeof au->called, "drip");
    atomic_store(&au->preset, -1);
    tell_watchers(au, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0);
    tell(au, kAudioUnitEvent_ParameterValueChange, kAUParameterListener_AnyParameter);
    return noErr;
}

static OSStatus au_get_property(void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void *out, UInt32 *size) {
    Au *au = self;
    UInt32 needs;
    if (!size) return kAudio_ParamError;
    OSStatus wrong = au_property_info(self, id, scope, element, &needs, NULL);
    if (wrong) return wrong;
    UInt32 room = *size;
    *size = needs;
    if (!out) return noErr;
    bool part = id == kAudioUnitProperty_ParameterList; // as many as there is room for
    if (room < needs && !part) return kAudio_ParamError;
    // These three come with a question in them.
    bool asks = id == kAudioUnitProperty_ParameterStringFromValue || id == kAudioUnitProperty_ParameterValueFromString || id == kAudioUnitProperty_ParameterClumpName;
    if (!part && !asks) memset(out, 0, needs);
    switch (id) {
        case kAudioUnitProperty_ClassInfo:
            *(CFPropertyListRef *)out = save(au);
            return *(CFPropertyListRef *)out ? noErr : kAudioUnitErr_InvalidPropertyValue;
        case kAudioUnitProperty_ParameterList: {
            UInt32 *ids = needs ? malloc(needs) : NULL;
            if (!ids) return noErr;
            params_shown(au, ids);
            *size = room < needs ? room / sizeof *ids * sizeof *ids : needs;
            memcpy(out, ids, *size);
            free(ids);
            return noErr;
        }
        case kAudioUnitProperty_ParameterInfo: parameter_info(au, element, out); return noErr;
        case kAudioUnitProperty_SampleRate: *(Float64 *)out = au->rate; return noErr;
        case kAudioUnitProperty_StreamFormat:
            *(AudioStreamBasicDescription *)out = (AudioStreamBasicDescription){
                .mSampleRate = au->rate, .mFormatID = kAudioFormatLinearPCM, .mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved,
                .mBytesPerPacket = 4, .mFramesPerPacket = 1, .mBytesPerFrame = 4, .mChannelsPerFrame = 2, .mBitsPerChannel = 32,
            };
            return noErr;
        case kAudioUnitProperty_ElementName: {
            char name[INNER_NAME];
            inner_out_name(&au->inner, (int)element, name);
            *(CFStringRef *)out = string(name);
            return noErr;
        }
        case kAudioUnitProperty_ElementCount: *(UInt32 *)out = scope == kAudioUnitScope_Output ? (UInt32)au->outs : scope == kAudioUnitScope_Global; return noErr;
        case kAudioUnitProperty_TailTime: *(Float64 *)out = 12; return noErr;
        case kAudioUnitProperty_SupportedNumChannels: *(AUChannelInfo *)out = (AUChannelInfo){0, 2}; return noErr;
        case kAudioUnitProperty_MaximumFramesPerSlice: *(UInt32 *)out = (UInt32)au->frames; return noErr;
        case kAudioUnitProperty_ParameterValueStrings: *(CFArrayRef *)out = value_strings(au, element); return noErr;
        case kAudioUnitProperty_LastRenderError: *(OSStatus *)out = au->trouble; au->trouble = noErr; return noErr;
        case kAudioUnitProperty_FactoryPresets: *(CFArrayRef *)out = factory_presets(au); return noErr;
        case kAudioUnitProperty_HostCallbacks: *(HostCallbackInfo *)out = au->host; return noErr;
        case kAudioUnitProperty_CocoaUI: {
            CFStringRef name = string("synth.drip.au");
            CFBundleRef bundle = CFBundleGetBundleWithIdentifier(name);
            CFRelease(name);
            if (!bundle) return kAudioUnitErr_InvalidProperty;
            AudioUnitCocoaViewInfo *view = out;
            view->mCocoaAUViewBundleLocation = CFBundleCopyBundleURL(bundle);
            view->mCocoaAUViewClass[0] = string(AU_VIEW_FACTORY);
            return noErr;
        }
        case kAudioUnitProperty_ParameterStringFromValue: {
            AudioUnitParameterStringFromValue *ask = out;
            char text[INNER_NAME];
            Param param;
            if (!find_param(au, ask->inParamID, &param)) return kAudioUnitErr_InvalidParameter;
            double value = ask->inValue ? from_plain(au, param.id, *ask->inValue) : inner_get(&au->inner, param.id);
            ask->outString = inner_text(&au->inner, param.id, value, text, sizeof text) ? string(text) : NULL;
            return noErr;
        }
        case kAudioUnitProperty_ParameterValueFromString: {
            AudioUnitParameterValueFromString *ask = out;
            char text[INNER_NAME];
            Param param;
            double value;
            if (!find_param(au, ask->inParamID, &param)) return kAudioUnitErr_InvalidParameter;
            if (!ask->inString || !CFStringGetCString(ask->inString, text, sizeof text, kCFStringEncodingUTF8)) return kAudioUnitErr_InvalidPropertyValue;
            if (!inner_value(&au->inner, param.id, text, &value)) return kAudioUnitErr_InvalidPropertyValue;
            ask->outValue = (Float32)to_plain(au, param.id, value);
            return noErr;
        }
        case kAudioUnitProperty_ParameterClumpName: {
            AudioUnitParameterNameInfo *ask = out;
            if (ask->inID < 1 || ask->inID > (UInt32)au->group_count) return kAudioUnitErr_InvalidPropertyValue;
            ask->outName = string(au->groups[ask->inID - 1]);
            return noErr;
        }
        case kAudioUnitProperty_PresentPreset: {
            char name[INNER_NAME] = "";
            name_of_sound(au, name, sizeof name);
            *(AUPreset *)out = (AUPreset){atomic_load(&au->preset), string(name)};
            return noErr;
        }
        case kMusicDeviceProperty_SupportsStartStopNote: *(UInt32 *)out = 1; return noErr;
        case AU_ITSELF: *(void **)out = au; return noErr;
        default: return noErr; // the ones that are 0
    }
}

static void happen(Au *au, Happens e) {
    if (!atomic_load(&au->running)) return;
    lock(au);
    if (au->event_count < EVENTS) au->events[au->side][au->event_count++] = e;
    unlock(au);
}

static OSStatus set_rate(Au *au, double rate) {
    if (!rate_fits(rate)) return kAudioUnitErr_FormatNotSupported;
    if (rate == au->rate) return noErr;
    if (atomic_load(&au->running)) return kAudioUnitErr_Initialized;
    au->rate = rate;
    // All outputs share it.
    for (int i = 0; i < au->outs; i++) {
        tell_watchers(au, kAudioUnitProperty_SampleRate, kAudioUnitScope_Output, (UInt32)i);
        tell_watchers(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, (UInt32)i);
    }
    return noErr;
}

static OSStatus au_set_property(void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void *in, UInt32 size) {
    Au *au = self;
    UInt32 needs;
    Boolean writable;
    OSStatus wrong = au_property_info(self, id, scope, element, &needs, &writable);
    if (wrong) return wrong;
    if (!writable) return kAudioUnitErr_PropertyNotWritable;
    if (id == kAudioUnitProperty_HostCallbacks) { // older hosts have a shorter one, and nothing takes it back
        memset(&au->host, 0, sizeof au->host);
        if (in) memcpy(&au->host, in, size < sizeof au->host ? size : sizeof au->host);
        return noErr;
    }
    if (!in || size < needs) return kAudioUnitErr_InvalidPropertyValue;
    switch (id) {
        case kAudioUnitProperty_ClassInfo: return load(au, *(const CFPropertyListRef *)in);
        case kAudioUnitProperty_SampleRate: return set_rate(au, *(const Float64 *)in);
        case kAudioUnitProperty_StreamFormat: {
            const AudioStreamBasicDescription *f = in;
            return format_fits(f) ? set_rate(au, f->mSampleRate) : kAudioUnitErr_FormatNotSupported;
        }
        case kAudioUnitProperty_MaximumFramesPerSlice: {
            UInt32 frames = *(const UInt32 *)in;
            if (frames < 1 || frames > 1 << 20) return kAudioUnitErr_InvalidPropertyValue;
            if ((int)frames == au->frames) return noErr;
            if (atomic_load(&au->running)) return kAudioUnitErr_Initialized;
            au->frames = (int)frames;
            tell_watchers(au, id, kAudioUnitScope_Global, 0);
            return noErr;
        }
        case kAudioUnitProperty_PresentPreset: {
            const AUPreset *p = in;
            if (p->presetNumber >= drip_preset_count()) return kAudioUnitErr_InvalidPropertyValue;
            if (p->presetNumber < 0) { // only a name for what is there
                if (!p->presetName || !CFStringGetCString(p->presetName, au->called, sizeof au->called, kCFStringEncodingUTF8)) return kAudioUnitErr_InvalidPropertyValue;
                atomic_store(&au->preset, -1);
            } else {
                double value = p->presetNumber / (double)PRESETS_MOST;
                atomic_store(&au->preset, p->presetNumber);
                if (atomic_load(&au->running)) happen(au, (Happens){.kind = TURN, .id = DRIP_PICK, .to = value});
                else drip_pick(au->inner.component, value);
                tell(au, kAudioUnitEvent_ParameterValueChange, kAUParameterListener_AnyParameter);
            }
            tell_watchers(au, id, kAudioUnitScope_Global, 0);
            return noErr;
        }
        default: return kAudioUnitErr_PropertyNotWritable;
    }
}

static OSStatus au_add_listener(void *self, AudioUnitPropertyID id, AudioUnitPropertyListenerProc proc, void *who) {
    Au *au = self;
    if (au->watcher_count == au->watcher_room) {
        int room = au->watcher_room ? au->watcher_room * 2 : WATCHERS;
        struct Watcher *more = realloc(au->watchers, (size_t)room * sizeof *more);
        if (!more) return kAudio_ParamError;
        au->watchers = more;
        au->watcher_room = room;
    }
    au->watchers[au->watcher_count++] = (struct Watcher){id, proc, who};
    return noErr;
}
static void drop_listener(Au *au, AudioUnitPropertyID id, AudioUnitPropertyListenerProc proc, void *who, bool of_who) {
    int n = 0;
    for (int i = 0; i < au->watcher_count; i++) {
        struct Watcher w = au->watchers[i];
        if (w.id != id || w.proc != proc || (of_who && w.who != who)) au->watchers[n++] = w;
    }
    au->watcher_count = n;
}
static OSStatus au_drop_listener(void *self, AudioUnitPropertyID id, AudioUnitPropertyListenerProc proc) { drop_listener(self, id, proc, NULL, false); return noErr; }
static OSStatus au_drop_listener_of(void *self, AudioUnitPropertyID id, AudioUnitPropertyListenerProc proc, void *who) { drop_listener(self, id, proc, who, true); return noErr; }

// ---- parameters

static OSStatus param_wrong(Au *au, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element) {
    if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
    if (element != 0) return kAudioUnitErr_InvalidElement;
    return id != PRESET && inner_known(&au->inner, id) ? noErr : kAudioUnitErr_InvalidParameter;
}

static OSStatus au_get_parameter(void *self, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue *out) {
    Au *au = self;
    OSStatus wrong = param_wrong(au, id, scope, element);
    if (!wrong) *out = (Float32)to_plain(au, id, inner_get(&au->inner, id));
    return wrong;
}

static OSStatus au_set_parameter(void *self, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 at) {
    Au *au = self;
    OSStatus wrong = param_wrong(au, id, scope, element);
    if (wrong) return wrong;
    if (at && atomic_load(&au->running)) happen(au, (Happens){.kind = TURN, .at = (int)at, .id = id, .to = from_plain(au, id, value)});
    else drip_put(au->inner.component, id, from_plain(au, id, value));
    return noErr;
}

static OSStatus au_schedule(void *self, const AudioUnitParameterEvent *events, UInt32 count) {
    Au *au = self;
    for (UInt32 i = 0; i < count; i++) {
        const AudioUnitParameterEvent *e = &events[i];
        OSStatus wrong = param_wrong(au, e->parameter, e->scope, e->element);
        if (wrong) return wrong;
        if (e->eventType == kParameterEvent_Ramped) {
            happen(au, (Happens){.kind = RAMP, .at = e->eventValues.ramp.startBufferOffset, .length = (int)e->eventValues.ramp.durationInFrames, .id = e->parameter,
                                 .from = from_plain(au, e->parameter, e->eventValues.ramp.startValue), .to = from_plain(au, e->parameter, e->eventValues.ramp.endValue)});
        } else {
            happen(au, (Happens){.kind = TURN, .at = (int)e->eventValues.immediate.bufferOffset, .id = e->parameter, .to = from_plain(au, e->parameter, e->eventValues.immediate.value)});
        }
    }
    return noErr;
}

// ---- notes

static OSStatus au_midi(void *self, UInt32 status, UInt32 first, UInt32 second, UInt32 at) {
    if (!atomic_load(&((Au *)self)->running)) return kAudioUnitErr_Uninitialized;
    happen(self, (Happens){.kind = MIDI, .at = (int)at, .midi = {(unsigned char)status, first & 127, second & 127}});
    return noErr;
}
static OSStatus au_sysex(void *self, const UInt8 *bytes, UInt32 length) { (void)self, (void)bytes, (void)length; return noErr; }
static OSStatus au_instrument(void *self, MusicDeviceInstrumentID id) { (void)self, (void)id; return noErr; }
static OSStatus au_start_note(void *self, MusicDeviceInstrumentID instrument, MusicDeviceGroupID group, NoteInstanceID *note, UInt32 at, const MusicDeviceNoteParams *params) {
    (void)instrument;
    if (!params || !note || params->argCount < 2) return kAudio_ParamError;
    int key = params->mPitch < 0 ? 0 : params->mPitch > 127 ? 127 : (int)(params->mPitch + 0.5f), loud = (int)(params->mVelocity + 0.5f);
    *note = (UInt32)key;
    return au_midi(self, 0x90 | (group & 15), (UInt32)key, loud < 1 ? 1 : loud > 127 ? 127 : (UInt32)loud, at);
}
static OSStatus au_stop_note(void *self, MusicDeviceGroupID group, NoteInstanceID note, UInt32 at) { return au_midi(self, 0x80 | (group & 15), note, 0, at); }

// ---- sound

static OSStatus au_add_notify(void *self, AURenderCallback proc, void *who) {
    Au *au = self;
    lock(au);
    bool room = au->notify_count < WATCHERS;
    if (room) au->notify[au->notify_count++] = (struct Notify){proc, who};
    unlock(au);
    return room ? noErr : kAudio_ParamError;
}
static OSStatus au_drop_notify(void *self, AURenderCallback proc, void *who) {
    Au *au = self;
    int n = 0;
    lock(au);
    for (int i = 0; i < au->notify_count; i++) if (au->notify[i].proc != proc || au->notify[i].who != who) au->notify[n++] = au->notify[i];
    au->notify_count = n;
    unlock(au);
    return noErr;
}

// Only the audio thread notifies, but what listens may come and go while it does.
static void notify(Au *au, AudioUnitRenderActionFlags flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    struct Notify all[WATCHERS];
    lock(au);
    int count = au->notify_count;
    memcpy(all, au->notify, (size_t)count * sizeof *all);
    unlock(au);
    for (int i = 0; i < count; i++) {
        AudioUnitRenderActionFlags f = flags;
        all[i].proc(all[i].who, &f, time, bus, frames, data);
    }
}

static OSStatus au_reset(void *self, AudioUnitScope scope, AudioUnitElement element) {
    (void)scope, (void)element;
    Au *au = self;
    if (!atomic_load(&au->running)) return noErr;
    lock(au);
    au->event_count = 0;
    unlock(au);
    atomic_store(&au->hush, true); // the audio thread may be at work
    return noErr;
}

// Most of them come in order, so this rarely moves any.
static void plan(Au *au, Happens e) {
    if (au->plan_count == PLANS) return;
    int i = au->plan_count++;
    for (; i > 0 && au->plan[i - 1].at > e.at; i--) au->plan[i] = au->plan[i - 1];
    au->plan[i] = e;
}

static void ramp(Au *au, const Happens *e, int frames) {
    int from = e->at > 0 ? e->at : 0, end = e->at + e->length < frames ? e->at + e->length : frames - 1;
    if (end < from) return;
    for (int at = from;; at = at + RAMP_STEP < end ? at + RAMP_STEP : end) {
        double done = e->length > 0 ? (double)(at - e->at) / e->length : 1;
        plan(au, (Happens){.kind = TURN, .at = at, .id = e->id, .to = e->from + (e->to - e->from) * (done < 1 ? done : 1)});
        if (at == end) return;
    }
}

static bool make(Au *au, int frames) {
    if (atomic_exchange(&au->hush, false)) inner_hush(&au->inner);
    lock(au);
    const Happens *all = au->events[au->side];
    int count = au->event_count;
    au->side = !au->side;
    au->event_count = 0;
    unlock(au);

    inner_block(&au->inner, au->channels, NULL, frames);
    Float64 beat = 0, tempo = 0, sample = 0, from = 0, to = 0;
    Boolean playing = 0, changed = 0, cycling = 0;
    void *who = au->host.hostUserData;
    bool knows = au->host.beatAndTempoProc && au->host.beatAndTempoProc(who, &beat, &tempo) == noErr;
    if (au->host.transportStateProc && au->host.transportStateProc(who, &playing, &changed, &sample, &cycling, &from, &to) != noErr) playing = 0;
    inner_time(&au->inner, knows ? tempo : 0, knows, beat, playing);
    au->plan_count = 0;
    for (int i = 0; i < count; i++) {
        if (all[i].kind == RAMP) ramp(au, &all[i], frames);
        else plan(au, all[i]);
    }
    for (int i = 0; i < au->plan_count; i++) {
        const Happens *e = &au->plan[i];
        if (e->kind == MIDI) inner_midi(&au->inner, e->at, e->midi[0], e->midi[1], e->midi[2]);
        else inner_turn(&au->inner, e->at, e->id, e->to);
    }
    return inner_finish(&au->inner);
}

static OSStatus render(Au *au, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    if (!atomic_load(&au->running)) return kAudioUnitErr_Uninitialized;
    if (!data || !time) return kAudio_ParamError;
    if (bus >= (UInt32)au->outs) return kAudioUnitErr_InvalidElement;
    if (frames > (UInt32)au->frames) return kAudioUnitErr_TooManyFramesToProcess;
    if (data->mNumberBuffers != 2) return kAudio_ParamError;
    for (UInt32 i = 0; i < 2; i++) if (data->mBuffers[i].mData && data->mBuffers[i].mDataByteSize < frames * 4) return kAudio_ParamError;
    unsigned bit = 1u << bus;
    if (!(au->listening & bit)) {
        au->listening |= bit;
        inner_use_out(&au->inner, (int)bus, true); // from the next block on, as the others may have this one
    }
    if (frames && (au->made & bit || au->made_at != time->mSampleTime || au->made_frames != (int)frames)) {
        if (!make(au, (int)frames)) return kAudioUnitErr_FormatNotSupported;
        au->made = 0;
        au->made_at = time->mSampleTime;
        au->made_frames = (int)frames;
    }
    au->made |= bit;
    for (UInt32 i = 0; i < 2; i++) {
        AudioBuffer *b = &data->mBuffers[i];
        if (b->mData) memcpy(b->mData, au->channels[bus * 2 + i], frames * 4);
        else b->mData = au->channels[bus * 2 + i];
        b->mNumberChannels = 1;
        b->mDataByteSize = frames * 4;
    }
    if (flags) *flags &= ~(AudioUnitRenderActionFlags)kAudioUnitRenderAction_OutputIsSilence;
    return noErr;
}

static OSStatus au_render(void *self, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    Au *au = self;
    AudioUnitRenderActionFlags given = flags ? *flags : 0;
    notify(au, given | kAudioUnitRenderAction_PreRender, time, bus, frames, data);
    OSStatus wrong = render(au, flags, time, bus, frames, data);
    if (wrong && !au->trouble) au->trouble = wrong;
    notify(au, given | kAudioUnitRenderAction_PostRender, time, bus, frames, data);
    return wrong;
}

// ---- the plugin

static AudioComponentMethod au_lookup(SInt16 selector) {
    switch (selector) {
#define IS(what, function) case what: return (AudioComponentMethod)(void (*)(void))function
        IS(kAudioUnitInitializeSelect, au_initialize);
        IS(kAudioUnitUninitializeSelect, au_uninitialize);
        IS(kAudioUnitGetPropertyInfoSelect, au_property_info);
        IS(kAudioUnitGetPropertySelect, au_get_property);
        IS(kAudioUnitSetPropertySelect, au_set_property);
        IS(kAudioUnitAddPropertyListenerSelect, au_add_listener);
        IS(kAudioUnitRemovePropertyListenerSelect, au_drop_listener);
        IS(kAudioUnitRemovePropertyListenerWithUserDataSelect, au_drop_listener_of);
        IS(kAudioUnitAddRenderNotifySelect, au_add_notify);
        IS(kAudioUnitRemoveRenderNotifySelect, au_drop_notify);
        IS(kAudioUnitGetParameterSelect, au_get_parameter);
        IS(kAudioUnitSetParameterSelect, au_set_parameter);
        IS(kAudioUnitScheduleParametersSelect, au_schedule);
        IS(kAudioUnitRenderSelect, au_render);
        IS(kAudioUnitResetSelect, au_reset);
        IS(kMusicDeviceMIDIEventSelect, au_midi);
        IS(kMusicDeviceSysExSelect, au_sysex);
        IS(kMusicDevicePrepareInstrumentSelect, au_instrument);
        IS(kMusicDeviceReleaseInstrumentSelect, au_instrument);
        IS(kMusicDeviceStartNoteSelect, au_start_note);
        IS(kMusicDeviceStopNoteSelect, au_stop_note);
#undef IS
    }
    return NULL;
}

// Info.plist names this one.
__attribute__((visibility("default"))) void *DripAudioUnit(const AudioComponentDescription *about) {
    Au *au = calloc(1, sizeof *au);
    if (!au) return NULL;
    au->calls = (AudioComponentPlugInInterface){au_open, au_close, au_lookup, NULL};
    au->kind = about->componentSubType;
    au->outs = au->kind == KIND_APART ? INNER_OUTS : 1;
    au->frames = 1156; // what a host that doesn't say may ask for
    au->rate = 44100;
    atomic_flag_clear(&au->busy);
    return au;
}
