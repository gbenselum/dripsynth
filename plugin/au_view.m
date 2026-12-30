// The window of the Audio Unit: a view that the host puts where it wants, with drip's own in it.
#include "au.h"

#if __has_include(<AudioToolbox/AudioToolbox.h>)
#import <AudioToolbox/AudioToolbox.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <Cocoa/Cocoa.h>
#else
#include "mac/audio.h"
#include "mac/declarations.h"
@protocol AUCocoaUIBase
- (unsigned)interfaceVersion;
- (NSView *)uiViewForAudioUnit:(AudioUnit)unit withSize:(NSSize)size;
@end
#endif

// Every plugin in a host shares one list of class names. The host finds the second by the name in au.h.
@interface DripSynthAUView_1 : NSView {
@public
    Au *au;
}
@end

@implementation DripSynthAUView_1
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    if (au) au_view_resize(au, self, (int)size.width, (int)size.height);
}
- (void)dealloc {
    if (au) au_view_close(au, self);
    [super dealloc];
}
@end

void au_holder_resize(void *holder, int width, int height) { [(DripSynthAUView_1 *)holder setFrameSize:NSMakeSize(width, height)]; }
void au_holder_forget(void *holder) { ((DripSynthAUView_1 *)holder)->au = NULL; }

@interface DripSynthAUViewFactory_1 : NSObject <AUCocoaUIBase>
@end

@implementation DripSynthAUViewFactory_1
- (unsigned)interfaceVersion { return 0; }
- (NSView *)uiViewForAudioUnit:(AudioUnit)unit withSize:(NSSize)size {
    (void)size;
    Au *au = NULL;
    UInt32 room = sizeof au;
    if (AudioUnitGetProperty(unit, AU_ITSELF, kAudioUnitScope_Global, 0, &au, &room) != noErr || !au) return nil;
    DripSynthAUView_1 *view = [[DripSynthAUView_1 alloc] initWithFrame:NSZeroRect];
    int width, height;
    if (!au_view_open(au, view, &width, &height)) {
        [view release];
        return nil;
    }
    view->au = au;
    [view setFrameSize:NSMakeSize(width, height)];
    return [view autorelease];
}
@end
