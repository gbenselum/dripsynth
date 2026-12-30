// The few parts of the Mac's own headers that window_mac.m uses, for building drip where
// Xcode isn't. On a Mac the real headers are used and this file is not.
#include <objc/objc.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef double CGFloat;
typedef struct CGPoint { CGFloat x, y; } CGPoint;
typedef struct CGSize { CGFloat width, height; } CGSize;
typedef struct CGRect { CGPoint origin; CGSize size; } CGRect;
typedef CGPoint NSPoint;
typedef CGSize NSSize;
typedef CGRect NSRect;
typedef unsigned long NSUInteger;
typedef long NSInteger;
typedef double NSTimeInterval;

static inline NSRect NSMakeRect(CGFloat x, CGFloat y, CGFloat w, CGFloat h) { return (NSRect){{x, y}, {w, h}}; }
static inline NSSize NSMakeSize(CGFloat w, CGFloat h) { return (NSSize){w, h}; }
#define NSZeroRect NSMakeRect(0, 0, 0, 0)

typedef struct CGColorSpace *CGColorSpaceRef;
typedef struct CGDataProvider *CGDataProviderRef;
typedef struct CGImage *CGImageRef;
typedef uint32_t CGBitmapInfo;
typedef const struct __CFString *CFStringRef;
enum { kCGImageAlphaNoneSkipLast = 5, kCGRenderingIntentDefault = 0 };
extern const CFStringRef kCGColorSpaceSRGB;
CGColorSpaceRef CGColorSpaceCreateWithName(CFStringRef name);
void CGColorSpaceRelease(CGColorSpaceRef space);
CGDataProviderRef CGDataProviderCreateWithData(void *info, const void *data, size_t size, void (*release)(void *, const void *, size_t));
void CGDataProviderRelease(CGDataProviderRef provider);
CGImageRef CGImageCreate(size_t width, size_t height, size_t bits, size_t bits_per_pixel, size_t row, CGColorSpaceRef space, CGBitmapInfo info, CGDataProviderRef data, const CGFloat *decode, bool smooth, int32_t intent);
void CGImageRelease(CGImageRef image);

enum {
    NSEventModifierFlagShift = 1 << 17,
    NSEventModifierFlagCommand = 1 << 20,
    NSTrackingMouseEnteredAndExited = 0x01,
    NSTrackingMouseMoved = 0x02,
    NSTrackingActiveAlways = 0x80,
    NSTrackingInVisibleRect = 0x200,
};

@class NSString, NSDictionary, NSWindow;
extern NSString *const NSRunLoopCommonModes;

__attribute__((objc_root_class))
@interface NSObject {
    Class isa;
}
+ (id)alloc;
- (id)init;
- (id)retain;
- (oneway void)release;
- (void)dealloc;
@end

@interface NSTimer : NSObject
+ (NSTimer *)timerWithTimeInterval:(NSTimeInterval)t target:(id)target selector:(SEL)selector userInfo:(id)info repeats:(BOOL)repeats;
- (void)invalidate;
@end

@interface NSRunLoop : NSObject
+ (NSRunLoop *)mainRunLoop;
- (void)addTimer:(NSTimer *)timer forMode:(NSString *)mode;
@end

@interface CALayer : NSObject
+ (id)layer;
- (void)setContents:(id)contents;
@end

@interface CATransaction : NSObject
+ (void)begin;
+ (void)commit;
+ (void)setDisableActions:(BOOL)disable;
@end

@interface NSCursor : NSObject
+ (NSCursor *)arrowCursor;
+ (NSCursor *)pointingHandCursor;
+ (NSCursor *)closedHandCursor;
- (void)set;
@end

@interface NSEvent : NSObject
+ (NSUInteger)pressedMouseButtons;
- (NSPoint)locationInWindow;
- (NSUInteger)modifierFlags;
- (CGFloat)scrollingDeltaY;
- (BOOL)hasPreciseScrollingDeltas;
@end

@interface NSTrackingArea : NSObject
- (id)initWithRect:(NSRect)rect options:(NSUInteger)options owner:(id)owner userInfo:(NSDictionary *)info;
@end

@interface NSResponder : NSObject
@end

@interface NSView : NSResponder
- (id)initWithFrame:(NSRect)frame;
- (NSRect)bounds;
- (NSWindow *)window;
- (void)setFrameSize:(NSSize)size;
- (void)addSubview:(NSView *)view;
- (void)removeFromSuperview;
- (NSPoint)convertPoint:(NSPoint)point fromView:(NSView *)view;
- (void)setLayer:(CALayer *)layer;
- (CALayer *)layer;
- (void)setWantsLayer:(BOOL)wants;
- (void)updateTrackingAreas;
- (void)addTrackingArea:(NSTrackingArea *)area;
- (void)removeTrackingArea:(NSTrackingArea *)area;
@end

@interface NSWindow : NSResponder
- (CGFloat)backingScaleFactor;
@end
