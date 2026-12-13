// macOS services: Finder service, menu key handling, title bar, clipboard, memory pressure.
#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#include <wx/app.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/toplevel.h>

#include "Platform.h"

namespace {
std::function<void(const std::vector<wxString> &)> gEncodeFiles;

wxString fromNS(NSString *s) { return s ? wxString::FromUTF8(s.UTF8String) : wxString(); }
NSString *toNS(const wxString &s) { return [NSString stringWithUTF8String:s.utf8_str().data()]; }

NSWindow *nsWindow(wxTopLevelWindow *w) { return w ? (NSWindow *)w->GetWXWindow() : nil; }
} // namespace

@interface TPServiceProvider : NSObject
- (void)encodeFiles:(NSPasteboard *)pboard userData:(NSString *)userData error:(NSString **)error;
@end

@implementation TPServiceProvider
- (void)encodeFiles:(NSPasteboard *)pboard userData:(NSString *)userData error:(NSString **)error {
    (void)userData;
    NSArray<NSURL *> *urls = [pboard readObjectsForClasses:@[ NSURL.class ]
                                                   options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    std::vector<wxString> files;
    for (NSURL *u in urls) files.push_back(fromNS(u.path));
    id legacy = [pboard propertyListForType:@"NSFilenamesPboardType"];
    if ([legacy isKindOfClass:NSArray.class])
        for (id p in (NSArray *)legacy)
            if ([p isKindOfClass:NSString.class] && [(NSString *)p isAbsolutePath]) {
                wxString s = fromNS(p);
                if (std::find(files.begin(), files.end(), s) == files.end()) files.push_back(s);
            }
    if (files.empty()) {
        if (error) *error = @"Select video files or folders to encode.";
        return;
    }
    wxTheApp->CallAfter([files] {
        if (gEncodeFiles) gEncodeFiles(files);
    });
}
@end

// Menus list single-key shortcuts (Space, arrows, letters) like IINA, but those keys belong to the
// player window, where they arrive as key events with repeat information ("never run ahead of the
// screen"), and to text fields while editing. Only Command / Control combinations are menu key
// equivalents.
static IMP gMenuPerformKeyEquivalent = nullptr;

static BOOL tpPerformKeyEquivalent(id self, SEL _cmd, NSEvent *event) {
    if ((event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) == 0) return NO;
    return ((BOOL(*)(id, SEL, NSEvent *))gMenuPerformKeyEquivalent)(self, _cmd, event);
}

static void installMenuKeyFilter() {
    SEL sel = @selector(performKeyEquivalent:);
    Method base = class_getInstanceMethod(NSMenu.class, sel);
    gMenuPerformKeyEquivalent = method_getImplementation(base);
    // wxWidgets' menus are a subclass (wxNSMenu); patch NSMenu itself so every menu is covered.
    method_setImplementation(base, (IMP)tpPerformKeyEquivalent);
}

namespace tp::platform {

void initialize(std::function<void(const std::vector<wxString> &)> encodeFiles) {
    gEncodeFiles = std::move(encodeFiles);
    static TPServiceProvider *provider = [TPServiceProvider new];
    NSApp.servicesProvider = provider;
    NSUpdateDynamicServices();
    installMenuKeyFilter();
    // One window per video: no tabs.
    NSWindow.allowsAutomaticWindowTabbing = NO;
}

void setUpPlayerWindow(wxTopLevelWindow *w) {
    NSWindow *win = nsWindow(w);
    if (!win) return;
    win.styleMask |= NSWindowStyleMaskFullSizeContentView;
    win.titlebarAppearsTransparent = YES;
    win.backgroundColor = NSColor.blackColor;
    win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    win.collectionBehavior |= NSWindowCollectionBehaviorFullScreenPrimary;
    win.tabbingMode = NSWindowTabbingModeDisallowed;
    win.acceptsMouseMovedEvents = YES;
}

void setUpWelcomeWindow(wxTopLevelWindow *w) {
    NSWindow *win = nsWindow(w);
    if (!win) return;
    win.styleMask |= NSWindowStyleMaskFullSizeContentView;
    win.titlebarAppearsTransparent = YES;
    win.titleVisibility = NSWindowTitleHidden;
    win.movableByWindowBackground = YES;
    win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    win.tabbingMode = NSWindowTabbingModeDisallowed;
}

void setTitlebarAlpha(wxTopLevelWindow *w, double alpha) {
    NSWindow *win = nsWindow(w);
    if (!win || (win.styleMask & NSWindowStyleMaskFullScreen)) return;
    NSView *container = [win standardWindowButton:NSWindowCloseButton].superview.superview;
    container.alphaValue = alpha;
}

int titlebarOverlayHeight(wxTopLevelWindow *w) {
    NSWindow *win = nsWindow(w);
    if (!win || !(win.styleMask & NSWindowStyleMaskFullSizeContentView) || (win.styleMask & NSWindowStyleMaskFullScreen))
        return 0;
    CGFloat h = win.frame.size.height - win.contentLayoutRect.size.height;
    return h > 0 ? int(std::lround(h)) : 28;
}

void setContentAspectRatio(wxTopLevelWindow *w, double width, double height) {
    NSWindow *win = nsWindow(w);
    if (!win) return;
    if (width > 0 && height > 0) win.contentAspectRatio = NSMakeSize(width, height);
    else win.contentResizeIncrements = NSMakeSize(1, 1); // AppKit's documented way to clear contentAspectRatio
}

bool beginWindowDrag(wxTopLevelWindow *w) {
    NSWindow *win = nsWindow(w);
    NSEvent *e = NSApp.currentEvent;
    if (!win || !e || (win.styleMask & NSWindowStyleMaskFullScreen)) return false;
    if (e.type != NSEventTypeLeftMouseDown && e.type != NSEventTypeLeftMouseDragged) return false;
    [win performWindowDragWithEvent:e];
    return true;
}

void revealInFileManager(const std::vector<wxString> &paths) {
    NSMutableArray<NSURL *> *urls = [NSMutableArray array];
    for (const wxString &p : paths) [urls addObject:[NSURL fileURLWithPath:toNS(p)]];
    if (urls.count) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:urls];
}

bool copyImageToClipboard(const RGBImage &img) {
    if (img.empty()) return false;
    std::vector<uint8_t> png = encodePNG(img);
    if (png.empty()) return false;
    NSData *pngData = [NSData dataWithBytes:png.data() length:png.size()];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithData:pngData];
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    [pb clearContents];
    [pb declareTypes:@[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ] owner:nil];
    [pb setData:pngData forType:NSPasteboardTypePNG];
    if (NSData *tiff = rep.TIFFRepresentation) [pb setData:tiff forType:NSPasteboardTypeTIFF];
    return true;
}

void noteRecentDocument(const wxString &path) {
    [NSDocumentController.sharedDocumentController noteNewRecentDocumentURL:[NSURL fileURLWithPath:toNS(path)]];
}

std::vector<wxString> systemRecentDocuments() {
    std::vector<wxString> out;
    for (NSURL *u in NSDocumentController.sharedDocumentController.recentDocumentURLs)
        if (u.isFileURL) out.push_back(fromNS(u.path));
    return out;
}

void clearSystemRecentDocuments() { [NSDocumentController.sharedDocumentController clearRecentDocuments:nil]; }

ScrollInfo currentScrollEvent() {
    ScrollInfo i;
    NSEvent *e = NSApp.currentEvent;
    if (!e || e.type != NSEventTypeScrollWheel) return i;
    i.valid = true;
    i.precise = e.hasPreciseScrollingDeltas;
    i.momentum = e.momentumPhase != NSEventPhaseNone;
    i.began = e.phase == NSEventPhaseBegan;
    i.dx = e.scrollingDeltaX;
    i.dy = e.scrollingDeltaY;
    return i;
}

double doubleClickInterval() { return NSEvent.doubleClickInterval; }

void hideCursorUntilMouseMoves() { [NSCursor setHiddenUntilMouseMoves:YES]; }

void startMemoryPressureMonitor(std::function<void(double)> f) {
    static dispatch_source_t source;
    if (source) return;
    source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                    DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN |
                                        DISPATCH_MEMORYPRESSURE_CRITICAL,
                                    dispatch_get_main_queue());
    auto fn = std::make_shared<std::function<void(double)>>(std::move(f));
    dispatch_source_set_event_handler(source, ^{
      unsigned long e = dispatch_source_get_data(source);
      double factor = (e & DISPATCH_MEMORYPRESSURE_CRITICAL) ? 0.25 : (e & DISPATCH_MEMORYPRESSURE_WARN) ? 0.5 : 1.0;
      (*fn)(factor);
    });
    dispatch_resume(source);
}

std::optional<std::vector<wxString>> chooseFilesAndFolders(wxWindow *, const wxString &message) {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = YES;
    panel.allowsMultipleSelection = YES;
    panel.prompt = @"Choose";
    panel.message = toNS(message);
    std::vector<wxString> out;
    if ([panel runModal] == NSModalResponseOK)
        for (NSURL *u in panel.URLs) out.push_back(fromNS(u.path));
    return out;
}

void updateWindowsMenu() {
    for (NSMenuItem *item in NSApp.mainMenu.itemArray)
        if (item.submenu && [item.submenu.title isEqualToString:@"Window"]) {
            if (NSApp.windowsMenu != item.submenu) NSApp.windowsMenu = item.submenu;
            return;
        }
}

void arrangeInFront() { [NSApp arrangeInFront:nil]; }

void activateApp() { [NSApp activateIgnoringOtherApps:YES]; }

bool commandForSystemWindow(WindowCommand c) {
    NSWindow *key = NSApp.keyWindow;
    if (!key) return false;
    for (wxWindow *w : wxTopLevelWindows)
        if (nsWindow(dynamic_cast<wxTopLevelWindow *>(w)) == key) return false;
    switch (c) {
    case WindowCommand::Close: [key performClose:nil]; break;
    case WindowCommand::Minimize: [key performMiniaturize:nil]; break;
    case WindowCommand::Zoom: [key performZoom:nil]; break;
    }
    return true;
}

void setWindowFrame(wxTopLevelWindow *w, const wxRect &r, bool animate) {
    NSWindow *win = nsWindow(w);
    if (!win || !animate) {
        w->SetSize(r);
        return;
    }
    // wx coordinates start at the top of the main screen; Cocoa's at its bottom.
    NSRect main = NSScreen.screens.firstObject.frame;
    NSRect f = NSMakeRect(r.x, NSMaxY(main) - r.y - r.height, r.width, r.height);
    [win setFrame:f display:YES animate:YES];
}

bool showStandardAboutPanel(const wxString &credits) {
    NSDictionary *attrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:NSFont.smallSystemFontSize],
        NSForegroundColorAttributeName : NSColor.secondaryLabelColor,
    };
    NSMutableParagraphStyle *para = [NSMutableParagraphStyle new];
    para.alignment = NSTextAlignmentCenter;
    NSMutableDictionary *a = [attrs mutableCopy];
    a[NSParagraphStyleAttributeName] = para;
    NSAttributedString *text = [[NSAttributedString alloc] initWithString:toNS(credits) attributes:a];
    [NSApp orderFrontStandardAboutPanelWithOptions:@{NSAboutPanelOptionCredits : text}];
    [NSApp activateIgnoringOtherApps:YES];
    return true;
}

void setChoiceItemTooltips(wxChoice *c, const std::vector<wxString> &tips) {
    if (!c) return;
    id view = (id)c->GetHandle();
    if (![view isKindOfClass:NSPopUpButton.class]) return;
    NSPopUpButton *popup = view;
    for (NSInteger i = 0; i < popup.numberOfItems && size_t(i) < tips.size(); i++)
        [popup itemAtIndex:i].toolTip = tips[size_t(i)].empty() ? nil : toNS(tips[size_t(i)]);
}

bool makeLabelSelectable(wxStaticText *label) {
    id view = label ? (id)label->GetHandle() : nil;
    if (![view isKindOfClass:NSTextField.class]) return false;
    ((NSTextField *)view).selectable = YES;
    return true;
}

bool copySelectedLabelText(wxTopLevelWindow *w) {
    NSWindow *win = nsWindow(w);
    id fr = win.firstResponder;
    if (![fr isKindOfClass:NSTextView.class]) return false;
    NSTextView *tv = fr;
    // Only labels: editable fields are wxTextCtrls and handled by the toolkit.
    if (tv.isEditable || tv.selectedRange.length == 0) return false;
    [tv copy:nil];
    return true;
}

} // namespace tp::platform

// MARK: Accessibility of drawn controls

@interface TPAccessibleItem : NSAccessibilityElement {
@public
    tp::platform::AccessibleItem item;
}
@property(weak) NSView *hostView;
@end

/// The item's rectangle in its view's coordinates (nullopt: not shown).
static std::optional<NSRect> itemViewRect(TPAccessibleItem *e) {
    NSView *v = e.hostView;
    if (!v || !e->item.rect) return std::nullopt;
    std::optional<wxRect> r = e->item.rect();
    if (!r) return std::nullopt;
    CGFloat y = v.isFlipped ? r->y : v.bounds.size.height - r->y - r->height;
    return NSMakeRect(r->x, y, r->width, r->height);
}

@implementation TPAccessibleItem
- (BOOL)isAccessibilityElement {
    return YES;
}
- (BOOL)isAccessibilityHidden {
    return !itemViewRect(self);
}
- (NSRect)accessibilityFrame {
    NSView *v = self.hostView;
    std::optional<NSRect> r = itemViewRect(self);
    if (!v || !v.window || !r) return NSZeroRect;
    return [v.window convertRectToScreen:[v convertRect:*r toView:nil]];
}
- (id)accessibilityParent {
    return self.hostView;
}
- (NSAccessibilityRole)accessibilityRole {
    using R = tp::platform::AccessibleItem;
    switch (item.role) {
    case R::Button: return NSAccessibilityButtonRole;
    case R::Slider: return NSAccessibilitySliderRole;
    case R::Text: return NSAccessibilityStaticTextRole;
    case R::PopUp: return NSAccessibilityPopUpButtonRole;
    case R::Radio: return NSAccessibilityRadioButtonRole;
    }
    return NSAccessibilityButtonRole;
}
- (NSString *)accessibilityLabel {
    return item.label ? toNS(item.label()) : nil;
}
- (id)accessibilityValue {
    if (item.role == tp::platform::AccessibleItem::Radio) return @(item.selected && item.selected() ? 1 : 0);
    return item.value ? toNS(item.value()) : nil;
}
- (BOOL)isAccessibilityEnabled {
    return !item.enabled || item.enabled();
}
- (BOOL)isAccessibilitySelected {
    return item.selected && item.selected();
}
- (BOOL)accessibilityPerformPress {
    if (!item.press || ![self isAccessibilityEnabled]) return NO;
    item.press();
    return YES;
}
- (BOOL)accessibilityPerformIncrement {
    if (!item.adjust) return NO;
    item.adjust(1);
    return YES;
}
- (BOOL)accessibilityPerformDecrement {
    if (!item.adjust) return NO;
    item.adjust(-1);
    return YES;
}
@end

namespace tp::platform {

void setAccessibleItems(wxWindow *w, std::vector<AccessibleItem> items) {
    NSView *view = w ? (NSView *)w->GetHandle() : nil;
    if (!view) return;
    NSMutableArray *elements = [NSMutableArray array];
    for (AccessibleItem &i : items) {
        TPAccessibleItem *e = [TPAccessibleItem new];
        e->item = std::move(i);
        e.hostView = view;
        [elements addObject:e];
    }
    view.accessibilityChildren = elements; // the view keeps them
}

} // namespace tp::platform
