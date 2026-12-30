// WSmacOS © 2026 Marek Wesołowski - wesmar
// The windows of single applications of macOS, for Windows. It runs in the session of the person who is logged in.
//   WindowAgent <port>
// WSmacOS.exe waits for a connection at that port of the host (AF_VSOCK). Both sides send JSON documents, a line each.
//
// The windows of the chosen applications lie beside each other on a second display that nobody sees. WSmacOS.exe cuts them
// out of its picture and shows each one in a window of Windows. This program says where they are, and does with them what
// the person does with those of Windows. It hears of every change from the window server and from the applications; it asks
// nobody on a timer.
//
// To Windows:
//   {"ready": times}                                  the second display may come; it is asked for again when it does not
//   {"desk": {"width", "height", "scale"}}            the second display, in pixels; without it, it is not there (yet)
//   {"windows": [...], "front": pid}                  all of them, the front one first, after each change
//       id, pid, app, name, title, x, y, width, height (pixels of the display), kind: "window" | "popup",
//       layer: 0 for a document, more for a palette or a question of an application, which lie above its documents
//       sizable, placed (it lies in its place), away (minimized or hidden), done (the number of the last "size" carried out),
//       zoom, mini: [x, y, width, height] of its green and its yellow button, where it has one that works
//       corner: the radius of its corners, where macOS says it (26 and later)
//       held: it is not on the display for a moment, and the rest is as it was
//       middle: a popup that belongs in the middle of the window below it, wherever it lies
//       full: it is in the full screen of macOS; when it is not held too, it is all there is on the display
//     "covered": a window that Windows does not show lies on the display for now
//     "full": the display shows the full screen of macOS. Windows says "fit" then, and again afterwards
//     "menu": [left, right, height]                    the part of the menu bar with the menus of the front application
//   {"zoom": id}                                      it wants all the room there is
//   {"backed": [id, color]}                           see below
//   {"deaf": id}                                      it was to close, and its application does not answer
//   {"awake": true}                                   a film plays, and its screen is to stay on; false: no more
//   {"locked": true}                                  the screen of macOS; false: no more
//   {"carries": [...]}                                the person has begun to drag these files, in whatever program
//   {"drag": "ready" | "felt" | "begun" | "taken" | "opened" | "refused"}   see "drop"
// From Windows:
//   {"open": id of an application}      its windows come to the second display, those it has and those it will have
//   {"most": [width, height]}           no new window is larger, in pixels
//   {"scale": 1 | 2}                    pixels of a point
//   {"fit": [width, height]}            the display gets the size of the monitor where a program is in full screen, so that a film is
//                                       as large as the screen it is seen on; [0, 0]: all it can have
//   {"size": [id, width, height, number]}   in pixels
//   {"front": id}, {"close": id}, {"home": id}, {"settle": id}
//   {"whole": id}                       into the full screen of macOS, or out of it
//   {"end": id}                         its application ends at once
//   {"drop": {"at": [x, y], "files": [...], "app": id}}   the person has let files of Windows go there; with "of": [width, height]
//                                       instead of "app", on the first display, which has that size. macOS gives files to a window
//                                       only out of a drag, so this program begins one. Its sheet lies there when it says "ready", and
//                                       Windows moves the mouse over it until it is "felt", and presses the button. "begun": Windows moves
//                                       it a little for a moment and lets it go. An application that does not take them there opens those
//                                       it can show. false: it takes too long
//   {"back": [id, color]}               a black (0) or white (1) sheet under the window and around it, or none: from both
//                                       pictures follows how much of each pixel the window and its shadow cover
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dlfcn.h>
#include <notify.h>
#include <sys/socket.h>
#include <sys/vsock.h>

extern int SLSMainConnectionID(void);
extern CGError SLSRegisterNotifyProc(void (*heard)(uint32_t event, void *data, size_t length, void *context), uint32_t event, void *context);
extern CGError SLSRequestNotificationsForWindows(int connection, const uint32_t *windows, int count);
extern CFTypeRef SLSWindowQueryWindows(int connection, CFArrayRef windows, int count);
extern CFTypeRef SLSWindowQueryResultCopyWindows(CFTypeRef query);
extern bool SLSWindowIteratorAdvance(CFTypeRef iterator);
extern uint32_t SLSWindowIteratorGetWindowID(CFTypeRef iterator);
extern CFArrayRef SLSCopySpacesForWindows(int connection, int which, CFArrayRef windows);  // all of them together
extern uint64_t SLSManagedDisplayGetCurrentSpace(int connection, CFStringRef display);
extern int SLSSpaceGetType(int connection, uint64_t space);  // 0: that of a desktop
extern AXError _AXUIElementGetWindow(AXUIElementRef element, uint32_t *window);
extern OSStatus CoreDragCreateWithPasteboardRef(PasteboardRef pasteboard, void **drag);
extern OSStatus CoreDragDispose(void *drag);

static const CGFloat kGap = 80;          // around each window, in points: its shadow lies there; between two windows there is room for both shadows
static const CGFloat kMenuRadius = 14, kMenuInset = 1;  // of the sheet under a menu, which is not to be seen beside it
static const float kPatience = 2;        // seconds, for an application that does not answer
static const int kDeaf = 2;              // so often in a row it does not when its window is to close: then it is said
static const double kAskLater = 0.3;     // seconds, when it did not: it starts, or is busy
static const double kIdle = 300;         // seconds without any window, then the second display goes: it costs memory of the card
static const double kLogin = 60;         // seconds: what was started so shortly before this program came with the login
static const CGSize kMenus = {1400, 1000};  // where the menus of the menu bar open, from the corner of the display: over a window they would be in its picture
static const CGFloat kMenuBar = 30;      // its height
static const double kSettle = 0.5;       // seconds, until a window that has been moved belongs to the display where it is
static const unsigned kSends = 6;        // so often at most, and each time it gets twice as long
static const double
    kHold = 0.2,
    kElsewhere = 10,
    kBack = 3;  // seconds: between two looks while macOS goes from one space to another, for all of it, and until the lists are right again afterwards
static const int kLaid = 20;              // so often at most: macOS has the last word
static const int kAwaited = 300;           // pictures of the screen that a drag waits for its sheet; right after the login macOS is that slow
static const CGFloat kCarrier = 32;       // points, the sheet that a drag begins on
static const int kEmpty = 10;              // steps of the mouse, until a drag without files is taken for one
static const float kBusy = 10, kBusyNow = 3;  // seconds, for the program that is to take files: before the drag, and once it has begun
static const CGFloat kShelf = 128 / 255.0;  // the grey under the menu bar
static const uint32_t kEvents[] = {804, 806,  807,  808, 815,
                                   816, 1325, 1326, 1401};  // closed, moved, resized, ordered, shown, hidden, made, destroyed, another space

@interface Window : NSObject
@property uint32_t number;
@property(strong) id element;            // AXUIElementRef; nil: the application does not say that this is a window
@property(copy) NSString *title, *subrole;
@property BOOL sizable, sheet, away, full;
@property CGRect frame;                  // of the last look, in points of the whole desktop
@property CGPoint home;                  // its place on the second display
@property BOOL placed, moving;
@property BOOL back, returning;  // the display was as small as a monitor, and macOS may have made the window smaller: it gets its size again; and it does now
@property CGSize wished;                 // zero: none
@property CGSize good, limit;            // the last size that Windows has room for, and the one it has asked for
@property CGRect zoom, mini;             // the green and the yellow button, from the corner of the window
@property BOOL words;                    // see Belongs
@property CGSize left;                   // the size it had when Windows asked for another one, until it has given it up
@property BOOL grown;                    // Windows has been told that it wants all the room
@property(copy) NSDictionary *facts;     // what was told of it last
@property unsigned long asked, done;   // of the last question for a size, and of the last one carried out
@end
@implementation Window
@end

@interface Application : NSObject
@property pid_t pid;
@property(copy) NSString *identifier, *name;
@property(strong) id element, observer;
@property(strong) dispatch_queue_t queue;  // everything that waits for an answer of the application
@property(strong) NSMutableSet<NSString *> *unheard;  // only there: what it is still to tell us of,
@property(strong) NSMutableSet<NSNumber *> *heard;    // and the windows that it does tell us of
@property(strong) NSMutableDictionary<NSNumber *, Window *> *windows;
@property BOOL asking, again;
@property CGFloat menuFrom, menuTo;       // its part of the menu bar, from the left edge of the display
@property(strong) NSSet<NSNumber *> *strange;  // on the screen, but none of its windows: menus and the like
@property(strong) NSMutableSet<NSNumber *> *past;  // that have been its windows: one that closes stays on the screen for a moment
@end
@implementation Application
@end

static int gHost = -1, gConnection;
static NSMutableSet<NSString *> *gChosen;
static NSMutableSet<NSNumber *> *gRestored;  // processes that macOS has started again by itself as the person logged in, until they have been in front once
static pid_t gInFront;            // the chosen application that was in front last
static NSMutableDictionary<NSNumber *, Application *> *gApplications;
static NSWindow *gGround, *gPlate;
static NSWindow *gShelf;          // under the menu bar
static int gLaid;                 // how often these two have been laid again since the display came
static NSMutableDictionary<NSNumber *, NSWindow *> *gUnder;  // the sheets under menus
static double gElsewhere;        // when macOS showed another space for the last time
static NSArray<NSDictionary *> *gTold;  // the windows, as they were told last
static NSMutableDictionary<NSNumber *, NSDictionary *> *gSeen;  // what the last look has told, by number
static NSCountedSet<NSNumber *> *gSent;  // windows that were sent to the display that they belong to
static NSMutableDictionary<NSNumber *, NSNumber *> *gStray;  // since when windows are drawn on another display than the one where they are
static CGDirectDisplayID gDesk;
static BOOL gLocked;             // the screen of macOS
static CGRect gRoom;             // of the second display, in points of the whole desktop
static CGSize gWhole;            // of that display while nothing is in full screen, in pixels
static CGFloat gScale = 1, gBar;  // pixels of a point; the height of the menu bar
static int gWantedScale;
static CGSize gFit;              // zero: all the pixels of the display
static CGSize gMost;             // in pixels; zero: not told
static BOOL gIdle = YES, gResting;  // the display has been given back, or was never needed; that is near
static BOOL gShown;             // there is a window on it
static double gUsed;             // when there was one, or was wanted, for the last time
static dispatch_source_t gChanged;
static NSData *gLast;
static NSArray<NSNumber *> *gFollowed;

static void Ask(Application *application);
static void Follow(NSRunningApplication *running);
static void WantDesk(int times);

#ifdef TRACE  // clang -DTRACE: what happens and when, for a look from outside
static void Trace(NSString *format, ...) {
    static FILE *trace;
    if (!trace) trace = fopen("/tmp/WindowAgent.trace", "w");
    va_list more;
    va_start(more, format);
    if (trace) {
        fprintf(trace, "%.3f %s\n", CACurrentMediaTime(), [[NSString alloc] initWithFormat:format arguments:more].UTF8String);
        fflush(trace);
    }
    va_end(more);
}
#else
#define Trace(...) ((void)0)
#endif

static void Send(NSDictionary *what) {
    NSMutableData *line = [[NSJSONSerialization dataWithJSONObject:what options:NSJSONWritingSortedKeys error:nil] mutableCopy];
    Trace(@"says %.*s", (int)line.length, (const char *)line.bytes);
    [line appendBytes:"\n" length:1];
    const char *bytes = line.bytes;
    for (size_t left = line.length; left;) {
        const ssize_t sent = write(gHost, bytes, left);
        if (sent <= 0) exit(0);  // Windows has let go of us
        bytes += sent;
        left -= sent;
    }
}

static void Changed(void) { dispatch_source_merge_data(gChanged, 1); }

// The attributes of an element that is asked in the queue of its application.
static BOOL Answers(id element) {
    CFIndex count = 0;
    return AXUIElementGetAttributeValueCount((__bridge AXUIElementRef)element, kAXWindowsAttribute, &count) != kAXErrorCannotComplete;
}
static id Attribute(id element, CFStringRef name) {
    CFTypeRef value = NULL;
    return AXUIElementCopyAttributeValue((__bridge AXUIElementRef)element, name, &value) ? nil : CFBridgingRelease(value);
}
static BOOL Yes(id value) { return [value respondsToSelector:@selector(boolValue)] && [value boolValue]; }
static void Press(id window, CFStringRef button) {
    id found = Attribute(window, button);
    if (found) AXUIElementPerformAction((__bridge AXUIElementRef)found, kAXPressAction);
}
static BOOL Frame(id element, CGRect *frame) {
    id place = Attribute(element, kAXPositionAttribute), size = Attribute(element, kAXSizeAttribute);
    return place && size && AXValueGetValue((__bridge AXValueRef)place, kAXValueCGPointType, &frame->origin) &&
           AXValueGetValue((__bridge AXValueRef)size, kAXValueCGSizeType, &frame->size);
}
// Where a button of the window is, from its corner; nothing for one that is not there or does not work now.
static CGRect Button(id window, id button) {
    CGRect whole, part;
    return button && Yes(Attribute(button, kAXEnabledAttribute)) && Frame(window, &whole) && Frame(button, &part)
               ? CGRectOffset(part, -whole.origin.x, -whole.origin.y)
               : CGRectZero;
}
static void SetPlace(id window, CGPoint place) {
    id value = CFBridgingRelease(AXValueCreate(kAXValueCGPointType, &place));
    AXUIElementSetAttributeValue((__bridge AXUIElementRef)window, kAXPositionAttribute, (__bridge CFTypeRef)value);
}
static void SetSize(id window, CGSize size) {
    id value = CFBridgingRelease(AXValueCreate(kAXValueCGSizeType, &size));
    AXUIElementSetAttributeValue((__bridge AXUIElementRef)window, kAXSizeAttribute, (__bridge CFTypeRef)value);
}

// The second display and the ground on it: black, so that what the picture shows beside a window is its shadow alone.

static CGDirectDisplayID FindDesk(void) {
    CGDirectDisplayID displays[8];
    uint32_t count = 0;
    CGGetActiveDisplayList(8, displays, &count);
    for (uint32_t i = 0; i < count; ++i)
        if (displays[i] != CGMainDisplayID() && !CGDisplayIsInMirrorSet(displays[i])) return displays[i];
    return 0;
}

// The mode with all pixels of the display, or as many as fit, and this many of them to a point.
static void SetMode(CGDirectDisplayID display, int scale, CGSize fit) {
    NSArray *modes = CFBridgingRelease(CGDisplayCopyAllDisplayModes(display, (__bridge CFDictionaryRef)@{(id)kCGDisplayShowDuplicateLowResolutionModes: @YES}));
    CGDisplayModeRef best = NULL;
    for (id each in modes) {
        CGDisplayModeRef mode = (__bridge CGDisplayModeRef)each;
        const size_t width = CGDisplayModeGetPixelWidth(mode), height = CGDisplayModeGetPixelHeight(mode);
        if (width != CGDisplayModeGetWidth(mode) * scale || !CGDisplayModeIsUsableForDesktopGUI(mode)) continue;
        if (fit.width > 0 && (width > fit.width || height > fit.height)) continue;
        if (!best || width * height > CGDisplayModeGetPixelWidth(best) * CGDisplayModeGetPixelHeight(best)) best = mode;
    }
    id now = CFBridgingRelease(CGDisplayCopyDisplayMode(display));
    if (!best || CFEqual(best, (__bridge CGDisplayModeRef)now)) return;
    CGDisplayConfigRef change;
    if (CGBeginDisplayConfiguration(&change)) return;
    CGConfigureDisplayWithDisplayMode(change, display, best, NULL);
    CGCompleteDisplayConfiguration(change, kCGConfigureForSession);
}

static NSRect Flipped(CGRect frame) {
    frame.origin.y = CGDisplayBounds(CGMainDisplayID()).size.height - CGRectGetMaxY(frame);
    return frame;
}

static NSWindow *Sheet(NSColor *color, NSWindowLevel level) {
    NSWindow *window = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 8, 8)
                                                  styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    window.backgroundColor = color;
    window.level = level;
    window.hidesOnDeactivate = NO;
    window.hasShadow = NO;
    window.releasedWhenClosed = NO;
    window.animationBehavior = NSWindowAnimationBehaviorNone;
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    return window;
}

static CGRect Shelf(void) { return (CGRect){gRoom.origin, {gRoom.size.width, gBar}}; }

static void LaySheets(void) {
    [gGround setFrame:Flipped(gRoom) display:YES];
    [gGround orderFrontRegardless];
    [gShelf setFrame:Flipped(Shelf()) display:YES];
    [gShelf orderFrontRegardless];
    [CATransaction flush];
}

// The space that a display shows now.
static uint64_t SpaceOf(CGDirectDisplayID display) {
    const CFUUIDRef own = CGDisplayCreateUUIDFromDisplayID(display);
    if (!own) return 0;
    NSString *name = CFBridgingRelease(CFUUIDCreateString(NULL, own));
    CFRelease(own);
    return SLSManagedDisplayGetCurrentSpace(gConnection, (__bridge CFStringRef)name);
}

static BOOL Close(CGRect one, CGRect other) {
    return fabs(one.origin.x - other.origin.x) < 1 && fabs(one.origin.y - other.origin.y) < 1 && fabs(one.size.width - other.size.width) < 1 &&
           fabs(one.size.height - other.size.height) < 1;
}

// While a display comes, macOS may put them elsewhere. Then the shelf lies across the windows, and no edge of one can be weighed.
// True: they are where they should be, and it only looks as if they were not, since macOS slides from one space to another.
static BOOL KeepSheets(void) {
    BOOL slides = NO;
    const void *numbers[] = {(void *)gGround.windowNumber, (void *)gShelf.windowNumber};
    const CFArrayRef both = CFArrayCreate(NULL, numbers, 2, NULL);
    for (NSDictionary *each in CFBridgingRelease(CGWindowListCreateDescriptionFromArray(both))) {
        const BOOL shelf = [each[(id)kCGWindowNumber] integerValue] == gShelf.windowNumber;
        CGRect frame;
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)each[(id)kCGWindowBounds], &frame) || Close(frame, shelf ? Shelf() : gRoom))
            continue;
        if ((slides = Close((shelf ? gShelf : gGround).frame, Flipped(shelf ? Shelf() : gRoom)))) break;
        Trace(
            @"finds %@ at %@, for AppKit at %@", shelf ? @"the shelf" : @"the ground", NSStringFromRect(frame),
            NSStringFromRect(shelf ? gShelf.frame : gGround.frame));
        if (++gLaid <= kLaid) LaySheets();
        break;
    }
    CFRelease(both);
    return slides;
}

static void LookAtDesk(void) {
    CGDirectDisplayID desk = FindDesk();
    if (desk && gWantedScale) SetMode(desk, gWantedScale, gFit);
    const CGRect room = desk ? CGDisplayBounds(desk) : CGRectZero;
    id mode = desk ? CFBridgingRelease(CGDisplayCopyDisplayMode(desk)) : nil;
    const CGFloat scale = mode ? (CGFloat)CGDisplayModeGetPixelWidth((__bridge CGDisplayModeRef)mode) /
                                     MAX(1, CGDisplayModeGetWidth((__bridge CGDisplayModeRef)mode))
                               : 0;
    if (CGRectIsEmpty(room) || scale == 0) desk = 0;  // it is there, but has no mode: it comes or goes
    if (desk == gDesk && (!desk || (CGRectEqualToRect(room, gRoom) && scale == gScale))) return;
    gDesk = desk;
    gRoom = room;
    gScale = scale;
    const BOOL narrow = desk && room.size.width * scale < gWhole.width;
    if (desk && !narrow) gWhole = CGSizeMake(room.size.width * scale, room.size.height * scale);
    for (Application *application in gApplications.allValues)
        for (Window *window in application.windows.allValues) {
            window.placed = NO;
            window.back |= narrow;
        }
    if (!desk) {
        [gGround orderOut:nil];
        [gShelf orderOut:nil];
        for (NSWindow *under in gUnder.allValues) [under orderOut:nil];
        [gUnder removeAllObjects];
        Send(@{@"desk": @{}});
        if (!gIdle) WantDesk(0);  // a window has come while the display was going
        return;
    }
    gBar = 40;  // more than any menu bar has
    // One above the shade that macOS lays under its menu bar. What is written there may be white or black: against grey,
    // Windows can tell how much of it covers a pixel, whichever it is.
    if (!gGround) gGround = Sheet(NSColor.blackColor, CGWindowLevelForKey(kCGDesktopIconWindowLevelKey) + 2);
    if (!gShelf) gShelf = Sheet([NSColor colorWithSRGBRed:kShelf green:kShelf blue:kShelf alpha:1], CGWindowLevelForKey(kCGDesktopIconWindowLevelKey) + 3);
    gLaid = 0;
    [gSent removeAllObjects];
    [gStray removeAllObjects];
    LaySheets();
    Send(@{@"desk": @{@"width": @(room.size.width * scale), @"height": @(room.size.height * scale), @"scale": @(scale)}});
    Changed();
}

// A place where a window of this size covers no other one, as far up and left as there is one.
static CGPoint FindHome(Window *window, CGSize size) {
    NSMutableArray<NSValue *> *taken = [NSMutableArray array];
    for (Application *application in gApplications.allValues)
        for (Window *other in application.windows.allValues)
            if (other != window && other.placed) [taken addObject:[NSValue valueWithRect:(CGRect){other.home, other.frame.size}]];
    const CGFloat left = gRoom.origin.x + kGap, top = gRoom.origin.y + gBar + kGap;
    [taken addObject:[NSValue valueWithRect:(CGRect){gRoom.origin, {kMenus.width - kGap, kMenus.height - kGap}}]];
    for (int way = 0; way < 4; ++way) {  // on a crowded display the shadows lie over each other, and then also the menus over windows
        const CGFloat gap = way % 2 ? kGap : 2 * kGap;
        if (way == 2) [taken removeLastObject];
        NSMutableSet<NSNumber *> *columns = [NSMutableSet setWithObject:@(left)], *rows = [NSMutableSet setWithObject:@(top)];
        for (NSValue *value in taken) {
            [columns addObject:@(NSMaxX(value.rectValue) + gap)];
            [rows addObject:@(NSMaxY(value.rectValue) + gap)];
        }
        for (NSNumber *y in [rows.allObjects sortedArrayUsingSelector:@selector(compare:)])
            for (NSNumber *x in [columns.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
                const CGRect place = {{x.doubleValue, y.doubleValue}, size};
                if (CGRectGetMaxX(place) + kGap > CGRectGetMaxX(gRoom) || CGRectGetMaxY(place) + kGap > CGRectGetMaxY(gRoom)) continue;
                BOOL free = YES;
                for (NSValue *value in taken) free = free && !CGRectIntersectsRect(CGRectInset(value.rectValue, 1 - gap, 1 - gap), place);
                if (free) return place.origin;
            }
    }
    return CGPointMake(left, top);  // the display is full: it covers another one, which keeps its last picture
}

// The window goes home, with the size that Windows wants. One request at a time for each window: the size that counts is the last one.
static void Move(Application *application, Window *window) {
    if (window.moving || !window.element) return;
    const CGSize wished = window.wished, now = window.frame.size;
    const BOOL sized = wished.width > 0 && !CGSizeEqualToSize(wished, now);
    window.wished = CGSizeZero;
    const CGPoint home = window.home;
    const BOOL astray = !CGPointEqualToPoint(home, window.frame.origin);
    const unsigned long asked = window.asked;
    if (!sized && !astray) {
        window.done = asked;
        return;
    }
    window.moving = YES;
    id element = window.element;
    dispatch_async(application.queue, ^{
        Trace(@"moves %u", window.number);
        if (astray) SetPlace(element, home);
        if (sized) {
            SetSize(element, wished);
            if (astray) SetPlace(element, home);  // macOS holds a window on the screen where it was, and that may have been too small
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            window.moving = NO;
            window.done = asked;
            if (window.wished.width > 0) Move(application, window);
            Changed();
        });
    });
}

// Documents, and above them palettes and the questions that an application waits for. Menus, the Dock and the rest of the shell are higher.
static BOOL Ordinary(int layer) { return layer >= 0 && layer < CGWindowLevelForKey(kCGDockWindowLevelKey); }

static BOOL ButtonHeld(void) { return CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, kCGMouseButtonLeft); }

// Windows of Apple's shell on every display, which belong to no application.
static BOOL OfTheShell(NSString *owner) {
    static NSSet *shell;
    if (!shell)
        shell = [NSSet setWithObjects:@"com.apple.dock", @"com.apple.controlcenter", @"com.apple.notificationcenterui", @"com.apple.systemuiserver",
                                      @"com.apple.WindowManager", @"com.apple.wallpaper.agent", nil];
    return !owner || [shell containsObject:owner];
}

static Window *Find(uint32_t number, Application **owner) {
    for (Application *application in gApplications.allValues) {
        Window *window = application.windows[@(number)];
        if (!window) continue;
        if (owner) *owner = application;
        return window;
    }
    return nil;
}

// Without a button or a size to change it is no window to people, though the application lists it as one. It belongs to the one it
// lies on, as "Restore pages?" of Chrome does. Or it is a few words for a moment, as "Hold ⌘Q to Quit": these lie in the middle
// of the display, which is far away from what the person sees.
static BOOL Belongs(Application *application, Window *window) {
    BOOL (^const bare)(Window *) = ^BOOL(Window *one) {
        return !one.sizable && one.zoom.size.width == 0 && one.mini.size.width == 0 && [one.subrole isEqualToString:(__bridge NSString *)kAXUnknownSubrole];
    };
    if (!bare(window)) return NO;
    BOOL beside = NO;
    for (Window *other in application.windows.allValues) {
        if (other == window || other.sheet || other.away || bare(other)) continue;
        if (CGRectIntersectsRect(other.frame, window.frame)) return YES;
        beside = YES;
    }
    return window.words = beside && !window.title.length;
}

// A menu is of glass, and behind it there would be black where it leaves its window. A sheet with the color of a window lies under it.
static void Underlay(NSNumber *number, CGRect frame, int level) {
    NSWindow *under = gUnder[number];
    const NSRect place = Flipped(CGRectInset(frame, kMenuInset, kMenuInset));
    if (under && NSEqualRects(under.frame, place)) return;
    if (!under) {
        under = gUnder[number] = Sheet(NSColor.clearColor, level);
        under.opaque = NO;
        under.ignoresMouseEvents = YES;
        NSBox *box = [[NSBox alloc] initWithFrame:NSZeroRect];
        box.boxType = NSBoxCustom;
        box.borderWidth = 0;
        box.cornerRadius = kMenuRadius;
        box.fillColor = NSColor.windowBackgroundColor;
        under.contentView = box;
    }
    [under setFrame:place display:YES];
    [under orderWindow:NSWindowBelow relativeTo:number.integerValue];
}

// A window of an application that Windows does not show, on the display that nobody sees: back to the first one with it.
static void SendAway(pid_t pid, NSNumber *number, CGRect frame) {
    const BOOL here = CGRectContainsPoint(gRoom, CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame)));
    if ([gSent countForObject:number] >= (here ? 1 : kSends)) return;
    [gSent addObject:number];
    const CGPoint corner = {CGRectGetMaxX(gRoom) - frame.size.width, CGRectGetMaxY(gRoom) - frame.size.height};
    const CGRect room = CGDisplayBounds(CGMainDisplayID());
    const CGPoint place = {
        CGRectGetMidX(room) - MIN(frame.size.width, room.size.width) / 2, CGRectGetMidY(room) - MIN(frame.size.height, room.size.height - 2 * gBar) / 2};
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        id application = CFBridgingRelease(AXUIElementCreateApplication(pid));
        for (id element in Attribute(application, kAXWindowsAttribute)) {
            uint32_t own = 0;
            if (!_AXUIElementGetWindow((__bridge AXUIElementRef)element, &own) && own == number.unsignedIntValue) {
                if (!here) SetPlace(element, corner);  // it is there already, and only a way from one display to the other makes it belong there
                return SetPlace(element, place);
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{ [gSent removeObject:number]; });  // the application is not ready yet
    });
}

static NSArray *Pixels(CGRect part) {
    return @[@(part.origin.x * gScale), @(part.origin.y * gScale), @(part.size.width * gScale), @(part.size.height * gScale)];
}

// Once, until it has a size again that Windows has room for.
static void Grow(Window *window) {
    if (window.grown) return;
    window.grown = YES;
    Send(@{@"zoom": @(window.number)});
}

// A window that is moved while the person logs in, or a display comes, may still belong to the display where it was. Then macOS
// draws it there, whatever its place is. These are the ones of `windows` for which that has been so for a while.
static NSArray<NSNumber *> *Strays(NSArray<NSNumber *> *windows, BOOL onDesk, uint64_t space, NSMutableSet<NSNumber *> *stray) {
    NSMutableArray<NSNumber *> *found = [NSMutableArray array];
    BOOL (^const wrong)(NSArray *) = ^BOOL(NSArray *some) {
        NSArray<NSNumber *> *spaces = CFBridgingRelease(SLSCopySpacesForWindows(gConnection, 7, (__bridge CFArrayRef)some));
        const BOOL there = [spaces containsObject:@(space)];
        return onDesk ? spaces.count && (!there || (some.count > 1 && spaces.count > 1)) : there;
    };
    if (!space || !windows.count || !wrong(windows)) return found;
    const double now = CFAbsoluteTimeGetCurrent();
    for (NSNumber *number in windows) {
        if (!wrong(@[number])) continue;
        [stray addObject:number];
        const NSUInteger sent = [gSent countForObject:number];
        const double settle = kSettle * (1 << MIN(sent, kSends));
        if (!gStray[number]) {
            gStray[number] = @(now);
            if (sent < kSends) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(settle * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ Changed(); });
        } else if (now - gStray[number].doubleValue >= settle * 0.9) {
            Trace(@"finds %@ astray, %@, sent %lu times", number, onDesk ? @"not on the second display" : @"on the second display", sent);
            [gStray removeObjectForKey:number];  // it gets as much time again
            [found addObject:number];
        }
    }
    return found;
}

// The radius of the corners of each window in points, as the window server has it.
static NSDictionary<NSNumber *, NSNumber *> *Corners(NSArray<NSDictionary *> *windows) {
    static CFArrayRef (*radii)(CFTypeRef iterator);
    static dispatch_once_t once;
    dispatch_once(&once, ^{ radii = dlsym(RTLD_DEFAULT, "SLSWindowIteratorGetCornerRadii"); });
    NSMutableArray<NSNumber *> *numbers = [NSMutableArray array];
    for (NSDictionary *each in windows)
        if (Ordinary([each[(id)kCGWindowLayer] intValue])) [numbers addObject:each[(id)kCGWindowNumber]];
    if (!radii || !numbers.count) return @{};
    NSMutableDictionary<NSNumber *, NSNumber *> *corners = [NSMutableDictionary dictionary];
    const CFTypeRef query = SLSWindowQueryWindows(gConnection, (__bridge CFArrayRef)numbers, (int)numbers.count);
    const CFTypeRef found = query ? SLSWindowQueryResultCopyWindows(query) : NULL;
    while (found && SLSWindowIteratorAdvance(found)) {
        NSArray<NSNumber *> *all = (__bridge NSArray *)radii(found);
        if (all.count && all[0].doubleValue > 0) corners[@(SLSWindowIteratorGetWindowID(found))] = all[0];
    }
    if (found) CFRelease(found);
    if (query) CFRelease(query);
    return corners;
}

// The second display goes when nothing has been on it for a while, and comes back with the next window, whoever opens it.
static void Rest(void) {
    if (gResting) return;
    gResting = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(MAX(1, gUsed + kIdle - CFAbsoluteTimeGetCurrent()) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        gResting = NO;
        if (gShown) return;
        if (CFAbsoluteTimeGetCurrent() < gUsed + kIdle) return Rest();
        gIdle = YES;
        Send(@{@"idle": @YES});
    });
}
static void Wake(void) {
    gUsed = CFAbsoluteTimeGetCurrent();
    if (!gIdle) return;
    gIdle = NO;
    WantDesk(0);
}
static BOOL AnyWindow(void) {
    for (NSDictionary *each in CFBridgingRelease(
             CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID)))
        if (Ordinary([each[(id)kCGWindowLayer] intValue]) && [each[(id)kCGWindowAlpha] doubleValue] > 0 && gApplications[each[(id)kCGWindowOwnerPID]])
            return YES;
    return NO;
}

// Windows that stand on the desktop of Windows are behind its lock. A screen saver of macOS, and its own lock after it, would
// only take them away from somebody who works beside them.
static void StayAwake(BOOL wanted) {
    static IOPMAssertionID held = kIOPMNullAssertionID;
    if (wanted == (held != kIOPMNullAssertionID)) return;
    if (wanted) IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR("Windows on the desktop of Windows"), &held);
    else {
        IOPMAssertionRelease(held);
        held = kIOPMNullAssertionID;
    }
}

// What is on the screen now. Everything else follows from this look: nothing is counted along with the events.
static void Tell(NSDictionary *state) {
    StayAwake([state[@"windows"] count] > 0);
    NSData *line = [NSJSONSerialization dataWithJSONObject:state options:NSJSONWritingSortedKeys error:nil];
    if ([line isEqualToData:gLast]) return;
    gLast = line;
    Send(state);
}

// The window that covers the display in the full screen of macOS: that of a program, or the one in which a browser shows a film.
// `last`: the one that did so far. On the way out, a picture of it covers the display for a moment, and that is no window.
static NSDictionary *Covering(NSNumber *last) {
    const BOOL known = last && Find(last.unsignedIntValue, NULL).full;
    for (NSDictionary *each in CFBridgingRelease(
             CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID))) {
        Application *application = gApplications[each[(id)kCGWindowOwnerPID]];
        CGRect frame;
        if (!application || ![each[(id)kCGWindowLayer] isEqual:@0] ||
            !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)each[(id)kCGWindowBounds], &frame))
            continue;
        if (!CGRectContainsRect(CGRectInset(frame, -2, -kMenuBar), gRoom)) continue;
        NSNumber *number = each[(id)kCGWindowNumber];
        if (known && ![number isEqual:last] && !application.windows[number].full) continue;
        return @{
            @"id": number,
            @"pid": @(application.pid),
            @"app": application.identifier,
            @"name": application.name,
            @"title": application.windows[number].title ?: @"",
            @"layer": @0,
            @"kind": @"window",
            @"placed": @YES,
            @"full": @YES,
            @"x": @0,
            @"y": @0,
            @"width": @(gRoom.size.width * gScale),
            @"height": @(gRoom.size.height * gScale)
        };
    }
    return nil;
}

// As it was told last, and not on the display now.
static NSDictionary *Held(NSDictionary *facts, Window *window) {
    NSMutableDictionary *held = [facts mutableCopy];
    held[@"held"] = @YES;
    held[@"full"] = window.full ? @YES : nil;
    return held;
}

static BOOL Exists(NSNumber *number) {
    const void *one = (const void *)(uintptr_t)number.unsignedIntValue;
    NSArray *numbers = CFBridgingRelease(CFArrayCreate(NULL, &one, 1, NULL));
    return [CFBridgingRelease(CGWindowListCreateDescriptionFromArray((__bridge CFArrayRef)numbers)) count] > 0;
}

// Full screen of macOS is a space of its own, which covers all windows of the display, and the way there and back takes a second.
// Meanwhile no place and no list of windows can be relied on. In Windows, all of them keep their last picture, and the one in
// full screen covers the monitor. Afterwards the display needs a moment to become as large as it was.
static BOOL Elsewhere(void) {
    static double since, last;       // it was in full screen for the last time
    static NSNumber *coverer;        // the window that was
    static BOOL waits, was;
    const double now = CFAbsoluteTimeGetCurrent();
    const uint64_t space = SpaceOf(gDesk);
    const BOOL slides = KeepSheets(), there = space && SLSSpaceGetType(gConnection, space) != 0;
    if (was && !there)
        for (Application *application in gApplications.allValues) Ask(application);  // which of them are still in full screen?
    was = there;
    NSDictionary *covering = there ? Covering(coverer) : nil;
    if (covering) coverer = covering[@"id"];
    if (there) last = now;
    // A display that gets another size is gone for a second or two, and its full screen with it. Has it really ended?
    Window *known = coverer ? Find(coverer.unsignedIntValue, NULL) : nil;
    if (!there && coverer && (now - last > kBack || (known && !known.full) || !Exists(coverer))) coverer = nil;
    const BOOL full = there || coverer, narrow = !full && gRoom.size.width * gScale < gWhole.width;
    if (!slides && !full && !narrow) {
        since = 0;
        return NO;
    }
    gElsewhere = now;
    if (!since) Trace(@"is elsewhere, %@", full ? @"full screen" : narrow ? @"the display is small" : @"it slides");
    if (!since || covering) since = now;
    if (!full && now - since > kElsewhere) {  // it stays as small as it is
        gWhole = CGSizeZero;
        return NO;
    }
    NSMutableArray *held = [NSMutableArray array];
    if (covering) [held addObject:covering];
    for (NSDictionary *each in gTold) {
        if ([each[@"kind"] isEqual:@"popup"] || [each[@"id"] isEqual:covering[@"id"]]) continue;
        [held addObject:each[@"away"] ? each : Held(each, Find([each[@"id"] unsignedIntValue], NULL))];
    }
    Tell(@{@"windows": held, @"front": @(NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier), @"covered": @YES, @"full": @(full)});
    // The window server tells when the film is over.
    if (!waits && !(covering && !slides) && now - since <= kElsewhere) {
        waits = YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kHold * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            waits = NO;
            Changed();
        });
    }
    return YES;
}

static void Look(void) {
    if (!gDesk) {
        if (gIdle && AnyWindow()) Wake();
        return;
    }
    if (Elsewhere()) return;
    NSArray<NSDictionary *> *all = CFBridgingRelease(
        CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    NSMutableArray *told = [NSMutableArray array];
    NSMutableArray<NSNumber *> *followed = [NSMutableArray arrayWithObjects:@(gGround.windowNumber), @(gShelf.windowNumber), nil];
    NSMutableDictionary<NSNumber *, NSDictionary *> *seen = [NSMutableDictionary dictionary];
    const pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    const BOOL held = ButtonHeld();
    BOOL covered = NO;
    NSDictionary<NSNumber *, NSNumber *> *corners = Corners(all);
    NSMutableDictionary<NSNumber *, NSDictionary *> *others = [NSMutableDictionary dictionary];
    NSMutableArray<NSNumber *> *home = [NSMutableArray array];
    for (NSDictionary *each in all) {  // first of all, for the front ones are looked at before those that they lie on
        CGRect frame;
        Window *window = gApplications[each[(id)kCGWindowOwnerPID]].windows[each[(id)kCGWindowNumber]];
        if (window && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)each[(id)kCGWindowBounds], &frame)) window.frame = frame;
    }
    for (NSDictionary *each in all) {
        const pid_t pid = [each[(id)kCGWindowOwnerPID] intValue];
        const int layer = [each[(id)kCGWindowLayer] intValue];
        NSNumber *number = each[(id)kCGWindowNumber];
        if (pid == getpid() || [each[(id)kCGWindowAlpha] doubleValue] == 0) continue;
        CGRect frame;
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)each[(id)kCGWindowBounds], &frame)) continue;
        Application *application = gApplications[@(pid)];
        const BOOL here = CGRectContainsPoint(gRoom, CGPointMake(CGRectGetMidX(frame), CGRectGetMidY(frame)));
        if (!application && !here) {
            if (layer == 0) others[number] = each;
            continue;
        }
        [followed addObject:number];
        Window *window = application.windows[number];
        if (!window && [application.past containsObject:number]) continue;
        if (application && !window && Ordinary(layer) && ![application.strange containsObject:number]) {  // it is new: what does the application say about it?
            Ask(application);
            continue;
        }
        if (!window && frame.size.width > gRoom.size.width && frame.size.height >= gRoom.size.height) continue;  // files fly back over all displays
        if (window && here && frame.size.width >= gRoom.size.width && frame.size.height >= gRoom.size.height) {
            gElsewhere = CFAbsoluteTimeGetCurrent();  // the picture with which macOS leaves full screen; the window itself comes after it
            continue;
        }
        if (window && !window.placed && !window.sheet && Belongs(application, window)) window.sheet = YES;
        if (window && !window.sheet && Ordinary(layer)) {
            if (window.full) continue;  // it is in full screen, and macOS shows another space for now; or it comes back, see Elsewhere
            const CGSize most = CGSizeMake(MAX(gMost.width / gScale, window.limit.width), MAX(gMost.height / gScale, window.limit.height));
            const BOOL large = gMost.width > 0 && (frame.size.width > most.width + 1 || frame.size.height > most.height + 1);
            if (!CGSizeEqualToSize(window.left, frame.size)) window.left = CGSizeZero;
            if (window.back) {
                if (!window.moving && !window.returning && window.good.width > 0 && !CGSizeEqualToSize(window.good, frame.size)) {
                    window.home = FindHome(window, window.good);
                    window.placed = window.returning = YES;
                    window.wished = window.good;
                    Move(application, window);
                }
                if (!window.moving) window.back = window.returning = NO;  // once is enough: macOS has the last word
            }
            if (window.back && window.facts) {
                [told addObject:Held(window.facts, window)];
                seen[number] = @{@"frame": [NSValue valueWithRect:frame], @"layer": @(layer)};
                continue;
            }
            if (!window.placed) {
                const CGSize size = large ? CGSizeMake(MIN(frame.size.width, most.width), MIN(frame.size.height, most.height)) : frame.size;
                window.home = FindHome(window, size);
                window.placed = YES;
                if (large) window.wished = size;
            } else if (
                large && !window.moving && window.wished.width == 0 &&
                window.left.width == 0) {  // it fills the display, as after a double click on its title: Windows has a screen for that
                window.wished = window.good.width > 0 ? window.good : CGSizeMake(MIN(frame.size.width, most.width), MIN(frame.size.height, most.height));
                Grow(window);
            }
            if (!large) {
                window.good = frame.size;
                window.grown = NO;
            }
            // The person drags it: Windows takes over and says when it is to go home.
            if (!held) Move(application, window);
        }
        if (!here) continue;
        NSRunningApplication *owner = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if ([owner.bundleIdentifier isEqualToString:@"com.apple.loginwindow"]) {  // as the person logs in
            covered = YES;
            continue;
        }
        if (OfTheShell(owner.bundleIdentifier)) continue;
        if (!application) {
            if (layer == 0) {
                if (owner.activationPolicy != NSApplicationActivationPolicyRegular) continue;
                if (pid != front || [gRestored containsObject:@(pid)]) {
                    covered = YES;
                    SendAway(pid, number, frame);
                } else {  // opened by one of those that Windows shows
                    [gChosen addObject:owner.bundleIdentifier];
                    Follow(owner);
                }
                continue;
            }
            if (owner.activationPolicy == NSApplicationActivationPolicyRegular) continue;  // else a helper of one of them: suggestions, characters
        }
        const BOOL proper = window && !window.sheet && layer < CGWindowLevelForKey(kCGPopUpMenuWindowLevelKey);
        const BOOL placed = window.placed && CGPointEqualToPoint(window.home, frame.origin);
        NSMutableDictionary *facts = [@{
            @"id": number,
            @"pid": @(pid),
            @"app": owner.bundleIdentifier ?: @"",
            @"name": owner.localizedName ?: @"",
            @"title": window.title ?: @"",
            @"layer": @(layer),
            @"kind": proper ? @"window" : @"popup",
            @"sizable": @(window.sizable),
            @"done": @(window.done),
            @"placed": @(placed),
            @"x": @((frame.origin.x - gRoom.origin.x) * gScale),
            @"y": @((frame.origin.y - gRoom.origin.y) * gScale),
            @"width": @(frame.size.width * gScale),
            @"height": @(frame.size.height * gScale)
        } mutableCopy];
        if (proper && corners[number]) facts[@"corner"] = @(corners[number].doubleValue * gScale);
        if (proper && window.zoom.size.width > 0) facts[@"zoom"] = Pixels(window.zoom);
        if (window.words) facts[@"middle"] = @YES;
        if (proper && window.mini.size.width > 0) facts[@"mini"] = Pixels(window.mini);
        [told addObject:facts];
        if (proper) window.facts = facts;
        if (proper && placed && !held) [home addObject:number];
        seen[number] = @{@"frame": [NSValue valueWithRect:frame], @"layer": @(layer)};
        if (!proper && layer == CGWindowLevelForKey(kCGPopUpMenuWindowLevelKey)) Underlay(number, frame, layer);
    }
    const uint64_t space = SpaceOf(gDesk);
    NSMutableSet<NSNumber *> *stray = [NSMutableSet set];
    for (NSNumber *number in Strays(others.allKeys, NO, space, stray)) {
        CGRect frame;
        if (CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)others[number][(id)kCGWindowBounds], &frame))
            SendAway([others[number][(id)kCGWindowOwnerPID] intValue], number, frame);
    }
    if (stray.count) covered = YES;
    for (NSNumber *number in Strays(home, YES, space, stray)) {
        Application *application = nil;
        Window *window = Find(number.unsignedIntValue, &application);
        if (!window || window.moving || [gSent countForObject:number] >= kSends) continue;
        [gSent addObject:number];
        id element = window.element;
        const CGPoint away = CGDisplayBounds(CGMainDisplayID()).origin, back = window.home;
        dispatch_async(application.queue, ^{ SetPlace(element, away); SetPlace(element, back); });
    }
    for (NSNumber *number in gStray.allKeys)
        if (![stray containsObject:number]) [gStray removeObjectForKey:number];
    for (Application *application in gApplications.allValues)  // minimized, or hidden with their application
        for (Window *window in application.windows.allValues)
            if (window.away && !seen[@(window.number)])
                [told addObject:@{
                    @"id": @(window.number),
                    @"pid": @(application.pid),
                    @"app": application.identifier,
                    @"name": application.name,
                    @"title": window.title ?: @"",
                    @"away": @YES
                }];
            else if (window.facts && !seen[@(window.number)]) {  // on its way: from full screen, or while the display changes
                [told addObject:Held(window.facts, window)];
            }
    gSeen = seen;
    if (told.count || gShown) gUsed = CFAbsoluteTimeGetCurrent();
    gShown = told.count > 0;
    if (!gShown) Rest();
    for (NSNumber *number in gUnder.allKeys)
        if (!seen[number]) {
            [gUnder[number] orderOut:nil];
            [gUnder removeObjectForKey:number];
        }
    if (![followed isEqualToArray:gFollowed ?: @[]]) {
        gFollowed = followed;
        uint32_t *numbers = calloc(followed.count + 1, sizeof *numbers);
        for (NSUInteger i = 0; i < followed.count; ++i) numbers[i] = followed[i].unsignedIntValue;
        SLSRequestNotificationsForWindows(gConnection, numbers, (int)followed.count);
        free(numbers);
    }
    NSMutableDictionary *state = [@{@"windows": told, @"front": @(front), @"covered": @(covered)} mutableCopy];
    Application *first = gApplications[@(front)];
    if (first.menuTo > first.menuFrom) state[@"menu"] = @[@(first.menuFrom * gScale), @(first.menuTo * gScale), @(kMenuBar * gScale)];
    gTold = told;
    Tell(state);
}

// Has the application tell what happens to its windows. False: it did not answer, and is to be asked again. In its own queue, as
// everything that waits for an application: one that is busy must not keep the windows of the others waiting.
static BOOL Listen(Application *application) {
    for (NSString *name in application.unheard.allObjects) {
        if (AXObserverAddNotification(
                (__bridge AXObserverRef)application.observer, (__bridge AXUIElementRef)application.element, (__bridge CFStringRef)name,
                (__bridge void *)application) == kAXErrorCannotComplete)
            return NO;
        [application.unheard removeObject:name];
    }
    return YES;
}

// What the application says about its windows, asked in its own queue. An answer may be old when it comes: then it is asked again.
static void Ask(Application *application) {
    if (gLocked) return;  // then macOS says of every window that it is none; see TellLocked
    if (application.asking) {
        application.again = YES;
        return;
    }
    application.asking = YES;
    application.again = NO;
    NSMutableSet<NSNumber *> *there = [NSMutableSet set];
    for (NSDictionary *each in CFBridgingRelease(
             CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID)))
        if ([each[(id)kCGWindowOwnerPID] intValue] == application.pid) [there addObject:each[(id)kCGWindowNumber]];
    dispatch_async(application.queue, ^{
        NSMutableArray<Window *> *found = [NSMutableArray array];
        Trace(@"asks %@", application.name);
        if (!Listen(application) || !Answers(application.element)) {
            Trace(@"%@ does not answer", application.name);
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kAskLater * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                application.asking = NO;
                if (gApplications[@(application.pid)] == application) Ask(application);
            });
            return;
        }
        NSArray *elements = Attribute(application.element, kAXWindowsAttribute);
        const BOOL hidden = Yes(Attribute(application.element, kAXHiddenAttribute));
        for (id element in elements) {
            Window *window = [Window new];
            uint32_t number = 0;
            if (_AXUIElementGetWindow((__bridge AXUIElementRef)element, &number) || !number) continue;
            window.number = number;
            window.element = element;
            window.title = Attribute(element, kAXTitleAttribute);
            window.subrole = Attribute(element, kAXSubroleAttribute);
            window.sheet = [Attribute(element, kAXRoleAttribute) isEqual:(__bridge id)kAXSheetRole];
            Boolean sizable = NO;
            AXUIElementIsAttributeSettable((__bridge AXUIElementRef)element, kAXSizeAttribute, &sizable);
            window.sizable = sizable;
            window.away = hidden || Yes(Attribute(element, kAXMinimizedAttribute));
            window.zoom = Button(element, Attribute(element, CFSTR("AXFullScreenButton")) ?: Attribute(element, kAXZoomButtonAttribute));
            window.mini = Button(element, Attribute(element, kAXMinimizeButtonAttribute));
            window.full = Yes(Attribute(element, CFSTR("AXFullScreen")));
            [found addObject:window];
            if ([application.heard containsObject:@(number)]) continue;
            Trace(@"new %u %@ sizable %d buttons %d", number, window.subrole, sizable, window.zoom.size.width > 0 || window.mini.size.width > 0);
            BOOL told = YES;
            for (NSString *name in @[
                     (__bridge id)kAXTitleChangedNotification, (__bridge id)kAXWindowMiniaturizedNotification, (__bridge id)kAXWindowDeminiaturizedNotification,
                     (__bridge id)kAXUIElementDestroyedNotification
                 ])
                told = told && AXObserverAddNotification(
                                   (__bridge AXObserverRef)application.observer, (__bridge AXUIElementRef)element, (__bridge CFStringRef)name,
                                   (__bridge void *)application) != kAXErrorCannotComplete;
            if (told) [application.heard addObject:@(number)];
        }
        // From the menu with its name to the last one. The first one, Apple's, turns the whole Mac off, among other things.
        NSArray *menus = Attribute(Attribute(application.element, kAXMenuBarAttribute), kAXChildrenAttribute);
        CGRect first = CGRectZero, last = CGRectZero;
        CGDirectDisplayID display = 0;
        uint32_t displays = 0;
        if (menus.count > 1 && Frame(menus[1], &first) && Frame(menus.lastObject, &last))
            CGGetDisplaysWithPoint(CGPointMake(CGRectGetMidX(first), CGRectGetMidY(first)), 1, &display, &displays);
        const CGFloat edge = displays ? CGDisplayBounds(display).origin.x : 0;
        Trace(@"%@ says %lu of %lu windows, %lu are there", application.name, found.count, elements.count, there.count);
        dispatch_async(dispatch_get_main_queue(), ^{
            application.asking = NO;
            application.menuFrom = displays ? first.origin.x - edge : 0;
            application.menuTo = displays ? CGRectGetMaxX(last) - edge : 0;
            NSMutableDictionary<NSNumber *, Window *> *windows = [NSMutableDictionary dictionary];
            for (Window *window in found) {
                Window *known = application.windows[@(window.number)];
                if (known) {
                    known.title = window.title;
                    known.sizable = window.sizable;
                    known.away = window.away;
                    known.full = window.full;
                    known.zoom = window.zoom;
                    known.mini = window.mini;
                }
                windows[@(window.number)] = known ?: window;
            }
            // Only those of the spaces that are shown are in the list, and on the way from one to another not all of them. What is
            // missing for that reason is not closed.
            const BOOL settles = CFAbsoluteTimeGetCurrent() - gElsewhere < kBack;
            BOOL missing = NO;
            for (NSNumber *number in application.windows) {
                if (windows[number]) continue;
                NSArray<NSNumber *> *spaces = CFBridgingRelease(SLSCopySpacesForWindows(gConnection, 7, (__bridge CFArrayRef)@[number]));
                if (!settles && (!spaces.count || [spaces containsObject:@(SpaceOf(gDesk))] || [spaces containsObject:@(SpaceOf(CGMainDisplayID()))])) continue;
                windows[number] = application.windows[number];
                missing = settles;
            }
            if (missing)
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kAskLater * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                    if (gApplications[@(application.pid)] == application) Ask(application);
                });
            application.windows = windows;
            [application.past addObjectsFromArray:windows.allKeys];
            [there minusSet:[NSSet setWithArray:windows.allKeys]];
            application.strange = there;
            if (application.again) Ask(application);
            Changed();
        });
    });
}

static void Heard(AXObserverRef observer, AXUIElementRef element, CFStringRef name, void *context) {
    Ask((__bridge Application *)context);
}

// Follows an application whose windows Windows shows.
static void Follow(NSRunningApplication *running) {
    if (!running.bundleIdentifier || running.terminated || ![gChosen containsObject:running.bundleIdentifier] || gApplications[@(running.processIdentifier)])
        return;
    Application *application = [Application new];
    application.pid = running.processIdentifier;
    application.identifier = running.bundleIdentifier;
    application.name = running.localizedName ?: running.bundleIdentifier;
    application.element = CFBridgingRelease(AXUIElementCreateApplication(application.pid));
    application.heard = [NSMutableSet set];
    application.queue = dispatch_queue_create("WSmacOS.application", DISPATCH_QUEUE_SERIAL);
    application.windows = [NSMutableDictionary dictionary];
    application.past = [NSMutableSet set];
    AXObserverRef observer = NULL;
    if (AXObserverCreate(application.pid, Heard, &observer)) return;
    application.observer = CFBridgingRelease(observer);
    application.unheard = [NSMutableSet setWithArray:@[
        (__bridge id)kAXWindowCreatedNotification, (__bridge id)kAXFocusedWindowChangedNotification, (__bridge id)kAXApplicationHiddenNotification,
        (__bridge id)kAXApplicationShownNotification
    ]];
    CFRunLoopAddSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer), kCFRunLoopCommonModes);
    gApplications[@(application.pid)] = application;
    Trace(@"follows %@", application.name);
    Ask(application);
}

static void Open(NSString *identifier) {
    [gChosen addObject:identifier];
    Wake();
    for (NSRunningApplication *running in [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier]) Follow(running);
    NSURL *place = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:identifier];
    if (!place) return Send(@{@"missing": identifier});
    NSWorkspaceOpenConfiguration
        *how = [NSWorkspaceOpenConfiguration configuration];  // as from the Dock: a window comes, also when the application runs without one
    [NSWorkspace.sharedWorkspace openApplicationAtURL:place configuration:how completionHandler:^(NSRunningApplication *running, NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (running) Follow(running);
            else Send(@{@"missing": identifier});
        });
    }];
}

static void Front(uint32_t number) {
    Application *application = nil;
    Window *window = Find(number, &application);
    if (!window) return;
    const BOOL away = window.away;
    dispatch_async(application.queue, ^{
        AXUIElementRef element = (__bridge AXUIElementRef)window.element, whole = (__bridge AXUIElementRef)application.element;
        if (away) {
            AXUIElementSetAttributeValue(whole, kAXHiddenAttribute, kCFBooleanFalse);
            AXUIElementSetAttributeValue(element, kAXMinimizedAttribute, kCFBooleanFalse);
        }
        AXUIElementSetAttributeValue(element, kAXMainAttribute, kCFBooleanTrue);
        AXUIElementPerformAction(element, kAXRaiseAction);
        AXUIElementSetAttributeValue(whole, kAXFrontmostAttribute, kCFBooleanTrue);
    });
}

// Black (0) or white (1) under one window and as far around it as its shadow reaches: from the difference Windows knows how
// much of each pixel the window and its shadow cover. Without a color the sheet goes away.
static void Back(uint32_t number, id color) {
    NSDictionary *seen = gSeen[@(number)];
    if (!seen || !color) {
        [gPlate orderOut:nil];
        return;
    }
    const int level = [seen[@"layer"] intValue];
    if (!gPlate) {
        gPlate = Sheet(NSColor.blackColor, level);
        gPlate.ignoresMouseEvents = YES;
    }
    gPlate.level = level;
    gPlate.backgroundColor = [color intValue] ? NSColor.whiteColor : NSColor.blackColor;
    [gPlate setFrame:Flipped(CGRectInset([seen[@"frame"] rectValue], -kGap, -kGap)) display:YES];
    NSWindow *under = gUnder[@(number)];
    [gPlate orderWindow:NSWindowBelow relativeTo:under ? under.windowNumber : (NSInteger)number];
    [gPlate displayIfNeeded];
    [CATransaction flush];
    Send(@{@"backed": @[@(number), color]});
}

static NSString *const kFinder = @"com.apple.finder";

// A program that is busy does not look at files before they are let go, and so it takes none. It is asked something first.
static void WhenAwake(NSString *identifier, float most, dispatch_block_t then) {
    const pid_t process = [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier].firstObject.processIdentifier;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        id program = CFBridgingRelease(AXUIElementCreateApplication(process));
        AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)program, most);
        const BOOL awake __unused = Answers(program);  // for the trace
        Trace(@"%@ %@", identifier, awake ? @"is awake" : @"does not answer");
        dispatch_async(dispatch_get_main_queue(), then);
    });
}

// The program whose window is there. The desktop is Finder's, also while something of the system still lies in its place, and in the Dock.
static NSString *OwnerAt(NSPoint at, NSInteger below) {
    const NSInteger number = [NSWindow windowNumberAtPoint:at belowWindowWithWindowNumber:below];
    NSArray *one = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)number));
    NSRunningApplication *owner = [NSRunningApplication
        runningApplicationWithProcessIdentifier:[[one.firstObject objectForKey:(id)kCGWindowOwnerPID] intValue]];
    Trace(@"files over %@", owner);
    return owner.activationPolicy == NSApplicationActivationPolicyRegular && owner.bundleIdentifier ? owner.bundleIdentifier : kFinder;
}

// Finder knows a drag by its number alone, and copies the files of the last one again when the number is the same. Each program
// counts its own drags. So ours go on from the count of the clipboard that all drags share: no other program has got that far.
static void NumberDrags(void) {
    static PasteboardRef empty;
    static NSInteger number;
    if (!empty && PasteboardCreate(kPasteboardUniqueName, &empty)) return;
    for (const NSInteger all = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag].changeCount; number <= all; ++number) {
        void *drag = NULL;
        if (!CoreDragCreateWithPasteboardRef(empty, &drag)) CoreDragDispose(drag);
    }
}

@interface Carrier : NSView <NSDraggingSource>
@property(copy) NSArray<NSURL *> *files;
@property(copy) NSString *application;   // its identifier
@property BOOL anybody;                  // it is not known whose window is there
@property BOOL felt;
@end
static NSWindow *gCarrier;

@implementation Carrier
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
// A new sheet lies there before macOS gives it the mouse. Pressed in between, the button is for the desktop, which moves all windows aside.
- (void)mouseMoved:(NSEvent *)event {
    if (self.felt || CGEventGetIntegerValueField(event.CGEvent, kCGMouseEventWindowUnderMousePointerThatCanHandleThisEvent) != self.window.windowNumber) return;
    self.felt = YES;
    Send(@{@"drag": @"felt"});
}
- (void)mouseDown:(NSEvent *)event {
    if (self.anybody) self.application = OwnerAt(NSEvent.mouseLocation, self.window.windowNumber);  // others come and go right after the login
    NSMutableArray<NSDraggingItem *> *items = [NSMutableArray array];
    for (NSURL *file in self.files) {
        NSDraggingItem *item = [[NSDraggingItem alloc] initWithPasteboardWriter:file];
        [item setDraggingFrame:self.bounds contents:[NSWorkspace.sharedWorkspace iconForFile:file.path]];
        [items addObject:item];
    }
    [self beginDraggingSessionWithItems:items event:event source:self].animatesToStartingPositionsOnCancelOrFail = NO;
}
- (NSDragOperation)draggingSession:(NSDraggingSession *)session sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    // Terminal takes nothing that may only be copied. Finder would move a file within a shared folder. No links: Finder would make one instead of a copy.
    return [self.application isEqual:kFinder] ? NSDragOperationCopy : NSDragOperationCopy | NSDragOperationGeneric;
}
- (void)draggingSession:(NSDraggingSession *)session willBeginAtPoint:(NSPoint)point {
    Trace(@"drag number %ld, count %ld", (long)session.draggingSequenceNumber, (long)session.draggingPasteboard.changeCount);
    NSWindow *sheet = self.window;
    sheet.ignoresMouseEvents = YES;  // the window under it is meant
    WhenAwake(self.application, kBusyNow, ^{ if (sheet == gCarrier) Send(@{@"drag": @"begun"}); });
}
- (void)draggingSession:(NSDraggingSession *)session endedAtPoint:(NSPoint)point operation:(NSDragOperation)operation {
    [gCarrier orderOut:nil];
    if (operation == NSDragOperationNone) [self open];
    else Send(@{@"drag": @"taken"});
}
// Only what it shows or changes: a terminal would run a script, and Finder was to copy.
- (void)open {
    NSURL *program = [self.application isEqual:kFinder] ? nil : [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:self.application];
    NSMutableArray<NSURL *> *known = [NSMutableArray array];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"  // what came after it does not tell the roles apart
    for (NSURL *file in self.files)
        if (program && [CFBridgingRelease(LSCopyApplicationURLsForURL((__bridge CFURLRef)file, kLSRolesViewer | kLSRolesEditor)) containsObject:program])
            [known addObject:file];
#pragma clang diagnostic pop
    if (known.count)
        [NSWorkspace.sharedWorkspace openURLs:known
                         withApplicationAtURL:program
                                configuration:[NSWorkspaceOpenConfiguration configuration]
                            completionHandler:nil];
    Send(@{@"drag": known.count ? @"opened" : @"refused"});
}
@end

// macOS puts a window up with one of its next pictures. Pressed before that, the button would be for the window below.
static void Await(NSWindow *sheet, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 30), dispatch_get_main_queue(), ^{
        if (sheet != gCarrier) return;
        const NSPoint middle = {NSMidX(sheet.frame), NSMidY(sheet.frame)};
        if ([NSWindow windowNumberAtPoint:middle belowWindowWithWindowNumber:0] == sheet.windowNumber) return Send(@{@"drag": @"ready"});
        if (tries) return Await(sheet, tries - 1);
        [sheet orderOut:nil];
        [(Carrier *)sheet.contentView open];
    });
}

// Right after the login a program of macOS still covers the desktop, and files would be for that one.
static bool Covered(dispatch_block_t then) {
    static dispatch_source_t end;
    if (end) dispatch_source_cancel(end);
    end = nil;
    const pid_t cover = then ? [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.Installer-Progress"].firstObject.processIdentifier : 0;
    if (cover <= 0) return false;
    end = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)cover, DISPATCH_PROC_EXIT, dispatch_get_main_queue());
    dispatch_source_set_event_handler(end, then);
    dispatch_resume(end);
    return true;
}

static void Drop(NSDictionary *what) {
    [gCarrier orderOut:nil];
    gCarrier = nil;
    const bool wanted = [what isKindOfClass:NSDictionary.class];
    if (Covered(wanted && what[@"of"] ? ^{ Drop(what); } : nil) || !wanted) return;
    NumberDrags();
    gCarrier = Sheet([NSColor colorWithWhite:0 alpha:0.02], NSPopUpMenuWindowLevel + 1);
    gCarrier.opaque = NO;
    Carrier *carrier = [Carrier new];
    gCarrier.contentView = carrier;
    [carrier addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect
                                                          options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                            owner:carrier
                                                         userInfo:nil]];
    NSMutableArray<NSURL *> *files = [NSMutableArray array];
    for (NSString *file in what[@"files"]) [files addObject:[NSURL fileURLWithPath:file]];
    carrier.files = files;
    CGPoint at = {[what[@"at"][0] doubleValue], [what[@"at"][1] doubleValue]};
    NSArray *size = what[@"of"];
    if (size) {
        const CGRect all = CGDisplayBounds(CGMainDisplayID());
        at = CGPointMake(
            all.origin.x + at.x / MAX(1, [size[0] doubleValue]) * all.size.width, all.origin.y + at.y / MAX(1, [size[1] doubleValue]) * all.size.height);
    } else at = CGPointMake(gRoom.origin.x + at.x / gScale, gRoom.origin.y + at.y / gScale);
    carrier.anybody = size != nil;
    carrier.application = what[@"app"] ?: OwnerAt(Flipped((CGRect){at, CGSizeZero}).origin, 0);
    NSWindow *sheet = gCarrier;
    WhenAwake(carrier.application, kBusy, ^{
        if (sheet != gCarrier) return;
        sheet.ignoresMouseEvents = NO;  // said aloud: also where it is as good as clear
        [sheet setFrame:Flipped(CGRectMake(at.x - kCarrier / 2, at.y - kCarrier / 2, kCarrier, kCarrier)) display:YES];
        [sheet orderFrontRegardless];
        [CATransaction flush];
        Await(sheet, kAwaited);
    });
}

// Whoever leaves a window with files goes on in Windows, see DragOut.h there. A program that begins a drag puts what it drags on
// the clipboard of all drags; nobody else is told, but the mouse is seen here too, and its next step comes after that.
static void FollowDrags(void) {
    static NSInteger known;
    static int empty;
    NSPasteboard *drag = [NSPasteboard pasteboardWithName:NSPasteboardNameDrag];
    known = drag.changeCount;
    [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskLeftMouseDragged handler:^(NSEvent *event) {
        const NSInteger now = drag.changeCount;
        if (now == known) return;
        NSMutableArray<NSString *> *files = [NSMutableArray array];
        if (event.type == NSEventTypeLeftMouseDragged)
            for (NSURL *file in [drag readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}])
                if (file.filePathURL.path) [files addObject:file.filePathURL.path];
        if (!files.count && event.type == NSEventTypeLeftMouseDragged && ++empty < kEmpty) return;  // it may still be writing
        known = now;
        empty = 0;
        if (files.count) Send(@{@"carries": files});
    }];
}

static uint32_t First(id value) { return [value isKindOfClass:NSArray.class] ? [[value firstObject] unsignedIntValue] : [value unsignedIntValue]; }

static void Obey(NSDictionary *said) {
    Trace(@"hears %@", [[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:said options:0 error:nil] encoding:NSUTF8StringEncoding]);
    Application *application = nil;
    id value;
    if ((value = said[@"open"])) Open(value);
    if ((value = said[@"drop"])) Drop(value);
    if ((value = said[@"most"])) gMost = CGSizeMake([value[0] doubleValue], [value[1] doubleValue]);
    if ((value = said[@"scale"])) {
        gWantedScale = [value intValue];
        LookAtDesk();
    }
    if ((value = said[@"fit"])) {
        gFit = CGSizeMake([value[0] doubleValue], [value[1] doubleValue]);
        LookAtDesk();
    }
    if ((value = said[@"front"])) Front(First(value));
    if ((value = said[@"back"])) Back(First(value), [value count] > 1 ? value[1] : nil);
    if ((value = said[@"size"])) {
        Window *window = Find(First(value), &application);
        window.wished = CGSizeMake(round([value[1] doubleValue] / gScale), round([value[2] doubleValue] / gScale));
        window.limit = window.wished;
        window.left = window.frame.size;  // some change it only a little after they have agreed
        window.asked = [value[3] unsignedLongValue];
        if (window) {
            Move(application, window);
            Changed();
        }
    }
    if ((value = said[@"home"])) {
        Window *window = Find(First(value), &application);
        if (window) Move(application, window);
    }
    if ((value = said[@"settle"])) {  // its size will stay: does it still have its place for itself?
        Window *window = Find(First(value), &application);
        if (window) {
            window.home = FindHome(window, window.frame.size);
            Move(application, window);
        }
    }
    if ((value = said[@"end"])) {
        if (Find(First(value), &application)) [[NSRunningApplication runningApplicationWithProcessIdentifier:application.pid] forceTerminate];
    }
    if ((value = said[@"whole"])) {
        Window *window = Find(First(value), &application);
        if (window) dispatch_async(application.queue, ^{
            const BOOL full = Yes(Attribute(window.element, CFSTR("AXFullScreen")));
            AXUIElementSetAttributeValue((__bridge AXUIElementRef)window.element, CFSTR("AXFullScreen"), full ? kCFBooleanFalse : kCFBooleanTrue);
        });
    }
    if ((value = said[@"close"])) {
        Window *window = Find(First(value), &application);
        if (window) dispatch_async(application.queue, ^{
            Press(window.element, kAXCloseButtonAttribute);
            for (int tries = 0; tries < kDeaf; ++tries)
                if (Answers(application.element)) return;
            Send(@{@"deaf": @(window.number)});
        });
    }
}

static void Reconfigured(CGDirectDisplayID display, CGDisplayChangeSummaryFlags flags, void *context) {
    if (!(flags & kCGDisplayBeginConfigurationFlag)) dispatch_async(dispatch_get_main_queue(), ^{ LookAtDesk(); });
}

static void Told(uint32_t event, void *data, size_t length, void *context) { Changed(); }

// A program that plays a film asks macOS to leave the display on. The screen is that of Windows, so Windows is asked too.
static const char kAssertions[] = "com.apple.system.powermanagement.assertions.anychange";
static void TellAwake(void) {
    static BOOL told;
    CFDictionaryRef all = NULL;
    if (IOPMCopyAssertionsByProcess(&all) != kIOReturnSuccess) return;
    NSDictionary<NSNumber *, NSArray<NSDictionary *> *> *asked = CFBridgingRelease(all);
    NSSet *display = [NSSet setWithObjects:(__bridge id)kIOPMAssertPreventUserIdleDisplaySleep, (__bridge id)kIOPMAssertionTypeNoDisplaySleep, nil];
    BOOL awake = NO;
    for (NSNumber *process in asked) {
        if (process.intValue == getpid()) continue;  // see StayAwake: that is only for macOS
        for (NSDictionary *one in asked[process])
            awake |= [display containsObject:one[(__bridge id)kIOPMAssertionTypeKey]] && [one[(__bridge id)kIOPMAssertionLevelKey] intValue];
    }
    if (awake == told) return;
    told = awake;
    Send(@{@"awake": @(awake)});
}

// Behind a locked screen no program shows a window. Then the whole picture of macOS has to ask for the password.
static void TellLocked(void) {
    NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    const BOOL locked = [session[@"CGSSessionScreenIsLocked"] boolValue];
    if (locked == gLocked) return;
    gLocked = locked;
    Send(@{@"locked": @(locked)});
    if (!locked)
        for (Application *application in gApplications.allValues) Ask(application);
}

// While a person logs in, macOS may miss that a display has been plugged in.
static void WantDesk(int times) {
    static unsigned wishes;  // only the last one is repeated
    if (gDesk || times == 5) return;
    const unsigned wish = times ? wishes : ++wishes;
    Send(@{@"ready": @(times)});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (wish == wishes) WantDesk(times + 1);
    });
}

int Notices(void);  // Notices.m

int main(int count, char **words) {
    @autoreleasepool {
        if (count == 2 && !strcmp(words[1], "notices")) return Notices();
        if (count != 2) return 64;
        struct sockaddr_vm host = {
            .svm_len = sizeof host, .svm_family = AF_VSOCK, .svm_port = (uint32_t)strtoul(words[1], NULL, 10), .svm_cid = VMADDR_CID_HOST};
        gHost = socket(AF_VSOCK, SOCK_STREAM, 0);
        if (gHost < 0 || connect(gHost, (struct sockaddr *)&host, sizeof host)) return 69;
        signal(SIGPIPE, SIG_IGN);

        [NSApplication sharedApplication];
        NSApp.activationPolicy = NSApplicationActivationPolicyAccessory;
        gConnection = SLSMainConnectionID();
        gChosen = [NSMutableSet set];
        gRestored = [NSMutableSet set];
        for (NSRunningApplication *running in NSWorkspace.sharedWorkspace.runningApplications)
            if (running.activationPolicy == NSApplicationActivationPolicyRegular && running.launchDate.timeIntervalSinceNow > -kLogin)
                [gRestored addObject:@(running.processIdentifier)];
        gApplications = [NSMutableDictionary dictionary];
        gUnder = [NSMutableDictionary dictionary];
        gSent = [NSCountedSet set];
        gStray = [NSMutableDictionary dictionary];
        AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)CFBridgingRelease(AXUIElementCreateSystemWide()), kPatience);  // for all of them
        if (!AXIsProcessTrusted()) Send(@{@"trouble": @"Accessibility"});

        gChanged = dispatch_source_create(DISPATCH_SOURCE_TYPE_DATA_OR, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(gChanged, ^{ Look(); });
        dispatch_resume(gChanged);
        for (size_t i = 0; i < sizeof kEvents / sizeof *kEvents; ++i) SLSRegisterNotifyProc(Told, kEvents[i], NULL);
        CGDisplayRegisterReconfigurationCallback(Reconfigured, NULL);
        NSNotificationCenter *news = NSWorkspace.sharedWorkspace.notificationCenter;
        [news addObserverForName:NSWorkspaceDidLaunchApplicationNotification
                          object:nil
                           queue:nil
                      usingBlock:^(NSNotification *note) { Follow(note.userInfo[NSWorkspaceApplicationKey]); }];
        [news addObserverForName:NSWorkspaceDidActivateApplicationNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            NSRunningApplication *running = note.userInfo[NSWorkspaceApplicationKey];
            Application *application = gApplications[@(running.processIdentifier)];
            if (application) {  // its menus may be others by now
                gInFront = application.pid;
                Ask(application);
            } else if ([gRestored containsObject:@(running.processIdentifier)])
                [[NSRunningApplication runningApplicationWithProcessIdentifier:gInFront] activateWithOptions:0];  // nobody has asked for it
            Changed();
        }];
        [news addObserverForName:NSWorkspaceDidDeactivateApplicationNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            [gRestored removeObject:@([note.userInfo[NSWorkspaceApplicationKey] processIdentifier])];
        }];
        [news addObserverForName:NSWorkspaceDidTerminateApplicationNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
            [gApplications removeObjectForKey:@([note.userInfo[NSWorkspaceApplicationKey] processIdentifier])];
            Changed();
        }];
        // The end of a drag: what was moved goes home.
        [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseUp handler:^(NSEvent *event) { Changed(); }];
        FollowDrags();
        int changes;
        // It is posted only while somebody has asked for it, which "pmset -g assertionslog" does in this way too.
        IOReturn (*ask)(const char *name, int request) = dlsym(RTLD_DEFAULT, "IOPMAssertionNotify");
        if (ask) ask(kAssertions, 1);
        notify_register_dispatch(kAssertions, &changes, dispatch_get_main_queue(), ^(int token) { TellAwake(); });
        TellAwake();
        for (NSString *news in @[@"com.apple.screenIsLocked", @"com.apple.screenIsUnlocked"])
            [NSDistributedNotificationCenter.defaultCenter addObserverForName:news object:nil queue:nil usingBlock:^(NSNotification *note) { TellLocked(); }];
        TellLocked();
        LookAtDesk();

        NSMutableData *heard = [NSMutableData data];
        dispatch_source_t input = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, gHost, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(input, ^{
            char bytes[4096];
            const ssize_t size = read(gHost, bytes, sizeof bytes);
            if (size <= 0) exit(0);
            [heard appendBytes:bytes length:size];
            for (const char *end; (end = memchr(heard.bytes, '\n', heard.length));) {
                const NSUInteger length = end - (const char *)heard.bytes;
                NSDictionary *said = [NSJSONSerialization JSONObjectWithData:[heard subdataWithRange:NSMakeRange(0, length)] options:0 error:nil];
                [heard replaceBytesInRange:NSMakeRange(0, length + 1) withBytes:NULL length:0];
                if ([said isKindOfClass:NSDictionary.class]) Obey(said);
            }
        });
        dispatch_resume(input);
        [NSApp run];
    }
    return 0;
}
