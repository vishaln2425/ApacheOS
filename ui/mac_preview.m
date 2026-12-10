/*
 * macOS Cocoa/CoreGraphics live preview backend for ApacheOS UI
 * Displays the exact 1024x600 backbuf and maps mouse clicks/drags to touch events.
 */
#import <Cocoa/Cocoa.h>
#include <stdint.h>
#include <string.h>

@interface PreviewView : NSView
@property (nonatomic, assign) int fbW;
@property (nonatomic, assign) int fbH;
@property (nonatomic, assign) uint32_t *pixels;
@property (nonatomic, assign) int touchX;
@property (nonatomic, assign) int touchY;
@property (nonatomic, assign) int touchDown;
@end

@implementation PreviewView
- (BOOL)isFlipped { return NO; }

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!self.pixels) return;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        self.pixels, (size_t)self.fbW, (size_t)self.fbH, 8, (size_t)self.fbW * 4, cs,
        kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst);
    if (ctx) {
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        if (img) {
            CGContextRef nsctx = [[NSGraphicsContext currentContext] CGContext];
            CGContextSetInterpolationQuality(nsctx, kCGInterpolationNone);
            CGContextDrawImage(nsctx, CGRectMake(0, 0, self.bounds.size.width, self.bounds.size.height), img);
            CGImageRelease(img);
        }
        CGContextRelease(ctx);
    }
    CGColorSpaceRelease(cs);
}

- (void)updateTouch:(NSEvent *)ev down:(int)down {
    NSPoint p = [self convertPoint:[ev locationInWindow] fromView:nil];
    self.touchX = (int)p.x;
    self.touchY = (int)(self.bounds.size.height - p.y);
    self.touchDown = down;
}

- (void)mouseDown:(NSEvent *)ev    { [self updateTouch:ev down:1]; }
- (void)mouseDragged:(NSEvent *)ev { [self updateTouch:ev down:1]; }
- (void)mouseUp:(NSEvent *)ev      { [self updateTouch:ev down:0]; }
@end

static NSWindow *g_win = nil;
static PreviewView *g_view = nil;
static uint32_t *g_pix = NULL;

int mac_init_window(int w, int h, int pw, int ph, const char *title) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

        NSRect rect = NSMakeRect(0, 0, w, h);
        g_win = [[NSWindow alloc]
            initWithContentRect:rect
                      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable)
                        backing:NSBackingStoreBuffered
                          defer:NO];
        [g_win setTitle:[NSString stringWithUTF8String:title]];
        [g_win center];

        g_pix = (uint32_t *)calloc((size_t)(pw * ph), sizeof(uint32_t));
        g_view = [[PreviewView alloc] initWithFrame:rect];
        g_view.fbW = pw;
        g_view.fbH = ph;
        g_view.pixels = g_pix;
        [g_win setContentView:g_view];
        [g_win makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
    }
    return 0;
}

int mac_power_key = 0;

void mac_poll_inputs(int *tx, int *ty, int *tdown, int *running_flag) {
    @autoreleasepool {
        NSEvent *ev;
        while ((ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                        untilDate:[NSDate distantPast]
                                           inMode:NSDefaultRunLoopMode
                                          dequeue:YES]) != nil) {
            if (ev.type == NSEventTypeKeyDown && ev.keyCode == 53) { /* Esc */
                *running_flag = 0;
            }
            if (ev.type == NSEventTypeKeyDown && ev.keyCode == 37 && !ev.isARepeat) mac_power_key = 1; /* L = power key */
            [NSApp sendEvent:ev];
        }
        [NSApp updateWindows];
        if (![g_win isVisible]) *running_flag = 0;
        *tx = g_view.touchX;
        *ty = g_view.touchY;
        *tdown = g_view.touchDown;
    }
}

void mac_present_fb(const uint32_t *buf, int w, int h) {
    @autoreleasepool {
        if (g_pix && buf) {
            memcpy(g_pix, buf, (size_t)(w * h) * sizeof(uint32_t));
            [g_view setNeedsDisplay:YES];
            [g_view displayIfNeeded];
        }
    }
}
