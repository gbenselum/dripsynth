// The few parts of the Mac's CoreFoundation and AudioToolbox that au.c uses, for building drip where
// Xcode isn't. On a Mac the real headers are used and this file is not.
#ifndef DRIP_MAC_AUDIO_H
#define DRIP_MAC_AUDIO_H

#include <stdint.h>

typedef unsigned char Boolean;
typedef uint8_t UInt8;
typedef int16_t SInt16;
typedef int32_t SInt32;
typedef uint32_t UInt32;
typedef uint64_t UInt64;
typedef float Float32;
typedef double Float64;
typedef SInt32 OSStatus;
typedef UInt32 OSType;
enum { noErr = 0, kAudio_ParamError = -50 };

typedef long CFIndex;
typedef unsigned long CFTypeID;
typedef const void *CFTypeRef;
typedef CFTypeRef CFPropertyListRef;
typedef const struct __CFAllocator *CFAllocatorRef;
typedef const struct __CFString *CFStringRef;
typedef const struct __CFArray *CFArrayRef;
typedef const struct __CFNumber *CFNumberRef;
typedef const struct __CFData *CFDataRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef struct __CFDictionary *CFMutableDictionaryRef;
typedef const struct __CFURL *CFURLRef;
typedef struct __CFBundle *CFBundleRef;
enum { kCFStringEncodingUTF8 = 0x08000100, kCFNumberSInt32Type = 3 };
typedef struct { CFIndex version; const void *(*retain)(CFAllocatorRef, const void *); void (*release)(CFAllocatorRef, const void *); CFStringRef (*describe)(const void *); Boolean (*equal)(const void *, const void *); } CFArrayCallBacks;
typedef struct { CFIndex version; const void *(*retain)(CFAllocatorRef, const void *); void (*release)(CFAllocatorRef, const void *); CFStringRef (*describe)(const void *); Boolean (*equal)(const void *, const void *); unsigned long (*hash)(const void *); } CFDictionaryKeyCallBacks;
typedef struct { CFIndex version; const void *(*retain)(CFAllocatorRef, const void *); void (*release)(CFAllocatorRef, const void *); CFStringRef (*describe)(const void *); Boolean (*equal)(const void *, const void *); } CFDictionaryValueCallBacks;
extern const CFArrayCallBacks kCFTypeArrayCallBacks;
extern const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks;
extern const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks;
CFTypeRef CFRetain(CFTypeRef thing);
void CFRelease(CFTypeRef thing);
CFTypeID CFGetTypeID(CFTypeRef thing);
CFTypeID CFStringGetTypeID(void);
CFTypeID CFNumberGetTypeID(void);
CFTypeID CFDataGetTypeID(void);
CFTypeID CFDictionaryGetTypeID(void);
CFStringRef CFStringCreateWithCString(CFAllocatorRef allocator, const char *text, UInt32 encoding);
Boolean CFStringGetCString(CFStringRef text, char *out, CFIndex room, UInt32 encoding);
CFNumberRef CFNumberCreate(CFAllocatorRef allocator, CFIndex type, const void *value);
Boolean CFNumberGetValue(CFNumberRef number, CFIndex type, void *out);
CFDataRef CFDataCreate(CFAllocatorRef allocator, const UInt8 *bytes, CFIndex length);
const UInt8 *CFDataGetBytePtr(CFDataRef data);
CFIndex CFDataGetLength(CFDataRef data);
CFArrayRef CFArrayCreate(CFAllocatorRef allocator, const void **values, CFIndex count, const CFArrayCallBacks *calls);
CFMutableDictionaryRef CFDictionaryCreateMutable(CFAllocatorRef allocator, CFIndex room, const CFDictionaryKeyCallBacks *keys, const CFDictionaryValueCallBacks *values);
void CFDictionarySetValue(CFMutableDictionaryRef dictionary, const void *key, const void *value);
const void *CFDictionaryGetValue(CFDictionaryRef dictionary, const void *key);
CFBundleRef CFBundleGetBundleWithIdentifier(CFStringRef id);
CFURLRef CFBundleCopyBundleURL(CFBundleRef bundle);

typedef struct { Float64 mSampleRate; UInt32 mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket, mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved; } AudioStreamBasicDescription;
enum { kAudioFormatLinearPCM = 'lpcm', kAudioFormatFlagIsFloat = 1, kAudioFormatFlagIsPacked = 8, kAudioFormatFlagIsNonInterleaved = 32, kAudioFormatFlagsNativeFloatPacked = 9 };
typedef struct { UInt32 mNumberChannels, mDataByteSize; void *mData; } AudioBuffer;
typedef struct { UInt32 mNumberBuffers; AudioBuffer mBuffers[1]; } AudioBufferList;
typedef struct { SInt16 mSubframes, mSubframeDivisor; UInt32 mCounter, mType, mFlags; SInt16 mHours, mMinutes, mSeconds, mFrames; } SMPTETime;
typedef struct { Float64 mSampleTime; UInt64 mHostTime; Float64 mRateScalar; UInt64 mWordClockTime; SMPTETime mSMPTETime; UInt32 mFlags, mReserved; } AudioTimeStamp;
enum { kAudioTimeStampSampleTimeValid = 1 };

typedef struct OpaqueAudioComponentInstance *AudioComponentInstance;
typedef AudioComponentInstance AudioUnit;
typedef struct { OSType componentType, componentSubType, componentManufacturer; UInt32 componentFlags, componentFlagsMask; } AudioComponentDescription;
typedef OSStatus (*AudioComponentMethod)(void *self, ...);
typedef struct AudioComponentPlugInInterface {
    OSStatus (*Open)(void *self, AudioComponentInstance instance);
    OSStatus (*Close)(void *self);
    AudioComponentMethod (*Lookup)(SInt16 selector);
    void *reserved;
} AudioComponentPlugInInterface;

typedef UInt32 AudioUnitPropertyID, AudioUnitScope, AudioUnitElement, AudioUnitParameterID, AudioUnitRenderActionFlags, MusicDeviceInstrumentID, MusicDeviceGroupID, NoteInstanceID;
typedef Float32 AudioUnitParameterValue;
typedef void (*AudioUnitPropertyListenerProc)(void *who, AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element);
typedef OSStatus (*AURenderCallback)(void *who, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 frames, AudioBufferList *data);
typedef struct { char name[52]; CFStringRef unitName; UInt32 clumpID; CFStringRef cfNameString; UInt32 unit; AudioUnitParameterValue minValue, maxValue, defaultValue; UInt32 flags; } AudioUnitParameterInfo;
typedef struct { UInt32 inID; SInt32 inDesiredLength; CFStringRef outName; } AudioUnitParameterNameInfo;
typedef struct { AudioUnitParameterID inParamID; const AudioUnitParameterValue *inValue; CFStringRef outString; } AudioUnitParameterStringFromValue;
typedef struct { AudioUnitParameterID inParamID; CFStringRef inString; AudioUnitParameterValue outValue; } AudioUnitParameterValueFromString;
typedef struct { SInt32 presetNumber; CFStringRef presetName; } AUPreset;
typedef struct { SInt16 inChannels, outChannels; } AUChannelInfo;
typedef struct { CFURLRef mCocoaAUViewBundleLocation; CFStringRef mCocoaAUViewClass[1]; } AudioUnitCocoaViewInfo;
typedef struct {
    void *hostUserData;
    OSStatus (*beatAndTempoProc)(void *who, Float64 *beat, Float64 *tempo);
    OSStatus (*musicalTimeLocationProc)(void *who, UInt32 *to_beat, Float32 *over, UInt32 *under, Float64 *bar);
    OSStatus (*transportStateProc)(void *who, Boolean *playing, Boolean *changed, Float64 *sample, Boolean *cycling, Float64 *from, Float64 *to);
    OSStatus (*transportStateProc2)(void *who, Boolean *playing, Boolean *recording, Boolean *changed, Float64 *sample, Boolean *cycling, Float64 *from, Float64 *to);
} HostCallbackInfo;
typedef struct {
    AudioUnitScope scope;
    AudioUnitElement element;
    AudioUnitParameterID parameter;
    UInt32 eventType;
    union {
        struct { SInt32 startBufferOffset; UInt32 durationInFrames; AudioUnitParameterValue startValue, endValue; } ramp;
        struct { UInt32 bufferOffset; AudioUnitParameterValue value; } immediate;
    } eventValues;
} AudioUnitParameterEvent;
typedef struct { UInt32 argCount; Float32 mPitch, mVelocity; struct { AudioUnitParameterID mID; AudioUnitParameterValue mValue; } mControls[1]; } MusicDeviceNoteParams;
typedef struct { AudioUnit mAudioUnit; AudioUnitParameterID mParameterID; AudioUnitScope mScope; AudioUnitElement mElement; } AudioUnitParameter;
typedef struct { AudioUnit mAudioUnit; AudioUnitPropertyID mPropertyID; AudioUnitScope mScope; AudioUnitElement mElement; } AudioUnitProperty;
typedef struct { UInt32 mEventType; union { AudioUnitParameter mParameter; AudioUnitProperty mProperty; } mArgument; } AudioUnitEvent;
OSStatus AUEventListenerNotify(void *listener, void *object, const AudioUnitEvent *event);
OSStatus AudioUnitGetProperty(AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void *out, UInt32 *size);

enum { kAudioUnitType_MusicDevice = 'aumu', kAudioUnitScope_Global = 0, kAudioUnitScope_Input = 1, kAudioUnitScope_Output = 2 };
enum {
    kAudioUnitInitializeSelect = 1, kAudioUnitUninitializeSelect, kAudioUnitGetPropertyInfoSelect, kAudioUnitGetPropertySelect,
    kAudioUnitSetPropertySelect, kAudioUnitGetParameterSelect, kAudioUnitSetParameterSelect, kAudioUnitResetSelect = 9,
    kAudioUnitAddPropertyListenerSelect, kAudioUnitRemovePropertyListenerSelect, kAudioUnitRenderSelect = 14,
    kAudioUnitAddRenderNotifySelect, kAudioUnitRemoveRenderNotifySelect, kAudioUnitScheduleParametersSelect,
    kAudioUnitRemovePropertyListenerWithUserDataSelect,
    kMusicDeviceMIDIEventSelect = 0x101, kMusicDeviceSysExSelect, kMusicDevicePrepareInstrumentSelect,
    kMusicDeviceReleaseInstrumentSelect, kMusicDeviceStartNoteSelect, kMusicDeviceStopNoteSelect,
};
enum {
    kAudioUnitProperty_ClassInfo = 0, kAudioUnitProperty_SampleRate = 2, kAudioUnitProperty_ParameterList = 3,
    kAudioUnitProperty_ParameterInfo = 4, kAudioUnitProperty_StreamFormat = 8, kAudioUnitProperty_ElementCount = 11,
    kAudioUnitProperty_Latency = 12, kAudioUnitProperty_SupportedNumChannels = 13, kAudioUnitProperty_MaximumFramesPerSlice = 14,
    kAudioUnitProperty_ParameterValueStrings = 16, kAudioUnitProperty_TailTime = 20, kAudioUnitProperty_LastRenderError = 22,
    kAudioUnitProperty_FactoryPresets = 24, kAudioUnitProperty_HostCallbacks = 27, kAudioUnitProperty_ElementName = 30,
    kAudioUnitProperty_CocoaUI = 31, kAudioUnitProperty_ParameterStringFromValue = 33, kAudioUnitProperty_ParameterClumpName = 35,
    kAudioUnitProperty_PresentPreset = 36, kAudioUnitProperty_ParameterValueFromString = 38,
    kMusicDeviceProperty_InstrumentCount = 1000, kMusicDeviceProperty_SupportsStartStopNote = 1014,
};
enum {
    kAudioUnitErr_InvalidProperty = -10879, kAudioUnitErr_InvalidParameter = -10878, kAudioUnitErr_InvalidElement = -10877,
    kAudioUnitErr_FailedInitialization = -10875, kAudioUnitErr_TooManyFramesToProcess = -10874, kAudioUnitErr_FormatNotSupported = -10868,
    kAudioUnitErr_Uninitialized = -10867, kAudioUnitErr_InvalidScope = -10866, kAudioUnitErr_PropertyNotWritable = -10865,
    kAudioUnitErr_InvalidPropertyValue = -10851, kAudioUnitErr_Initialized = -10849,
};
enum { kAudioUnitParameterUnit_Generic = 0, kAudioUnitParameterUnit_Indexed = 1, kAudioUnitParameterUnit_Boolean = 2 };
#define kAudioUnitParameterFlag_CFNameRelease (1u << 4)
#define kAudioUnitParameterFlag_HasClump (1u << 20)
#define kAudioUnitParameterFlag_ValuesHaveStrings (1u << 21)
#define kAudioUnitParameterFlag_IsHighResolution (1u << 23)
#define kAudioUnitParameterFlag_CanRamp (1u << 25)
#define kAudioUnitParameterFlag_HasCFNameString (1u << 27)
#define kAudioUnitParameterFlag_IsReadable (1u << 30)
#define kAudioUnitParameterFlag_IsWritable (1u << 31)
#define kAUParameterListener_AnyParameter 0xFFFFFFFFu
enum { kAudioUnitRenderAction_PreRender = 1 << 2, kAudioUnitRenderAction_PostRender = 1 << 3, kAudioUnitRenderAction_OutputIsSilence = 1 << 4 };
enum { kAudioUnitEvent_ParameterValueChange, kAudioUnitEvent_BeginParameterChangeGesture, kAudioUnitEvent_EndParameterChangeGesture, kAudioUnitEvent_PropertyChange };
enum { kParameterEvent_Immediate = 1, kParameterEvent_Ramped = 2 };

#endif
