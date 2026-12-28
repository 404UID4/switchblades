// Companion floating Glass Studio HUD panel for Switchblade (macOS 26).
// Non-activating NSPanel: stays open beside the launcher so you can pick a preset and tune color,
// tint, frost and Liquid Glass at 120 Hz without stealing focus or dismissing Switchblade.
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <string.h>
#include "switchblade_internal.h"
#include "switchblade_mac_util.h"
#include "knobs_tables.h"

// Keep the macOS Color Panel above Switchblade's status-level window so live wheel spinning stays
// visible, and showing while Switchblade is not the active app: its panels never activate it.
static void knobs_float_color_panel(NSColorPanel *cp) {
    cp.hidesOnDeactivate = NO;
    cp.level = NSStatusWindowLevel + 1;
    cp.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
}

@interface Gui2KnobsFlippedView : NSView
@end

@implementation Gui2KnobsFlippedView
- (BOOL)isFlipped { return YES; }
@end

@interface Gui2KnobsPanel : NSPanel
@end

@implementation Gui2KnobsPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

@interface Gui2KnobsController : NSObject {
    NSSlider *_sliders[KNOB_SLIDER_COUNT];
    NSTextField *_valLabels[KNOB_SLIDER_COUNT];
    NSButton *_presetBtns[KNOB_THEME_COUNT + KNOB_CUSTOM_COUNT];
    CALayer *_presetDots[KNOB_THEME_COUNT];
    NSButton *_swatchBtns[KNOB_SWATCH_COUNT];
}
@property (nonatomic, strong) Gui2KnobsPanel *panel;
@property (nonatomic, strong) NSVisualEffectView *bgView;
@property (nonatomic, strong) Gui2KnobsFlippedView *rootView;
@property (nonatomic, strong) NSView *advContainer;
@property (nonatomic, strong) NSView *footerContainer;
@property (nonatomic, strong) NSButton *advToggleBtn;
@property (nonatomic, strong) NSSegmentedControl *styleSeg;
@property (nonatomic, strong) NSColorWell *colorWell;
@property (nonatomic, strong) NSSlider *hueSlider;
@property (nonatomic, strong) NSSlider *satSlider;
@property (nonatomic, strong) NSSlider *toneSlider;
@property (nonatomic, strong) NSTextField *hueValLabel;
@property (nonatomic, strong) NSTextField *satValLabel;
@property (nonatomic, strong) NSTextField *toneValLabel;
@property (nonatomic, assign) float colorHue;    // 0..360 deg
@property (nonatomic, assign) float colorSat;    // 0..1 tint strength
@property (nonatomic, assign) float colorVal;    // kToneMin..kToneMax glass base brightness
@property (nonatomic, assign) BOOL advExpanded;
@property (nonatomic, assign) CGFloat collapsedH;
@property (nonatomic, assign) CGFloat expandedH;
@property (nonatomic, assign) CGFloat advTopY;
@property (nonatomic, assign) CGFloat advHeight;
@property (nonatomic, assign) SwitchbladeGlassKnobs knobs;
@property (nonatomic, assign) Gui2KnobsCallback callback;
@property (nonatomic, assign) void *callbackCtx;
// A user drag is kept as an offset from the launcher card, so the panel follows the card to any screen.
@property (nonatomic, assign) BOOL hasUserOffset;
@property (nonatomic, assign) NSPoint userOffset;
@property (nonatomic, assign) NSRect lastCardRect;
@property (nonatomic, assign) BOOL positioning;
@property (nonatomic, assign) BOOL syncing;
- (instancetype)initWithCallback:(Gui2KnobsCallback)cb ctx:(void *)ctx;
- (void)syncFromKnobs:(const SwitchbladeGlassKnobs *)k;
- (void)positionBesideLauncherFrame:(NSRect)launcherCardScreenRect;
@end

@implementation Gui2KnobsController

static NSTextField *make_label(NSRect frame, NSString *text, CGFloat size, NSFontWeight weight, NSColor *color, NSTextAlignment align, BOOL mono) {
    NSTextField *tf = [NSTextField labelWithString:text];
    tf.frame = frame;
    tf.font = mono
        ? [NSFont monospacedDigitSystemFontOfSize:size weight:weight]
        : [NSFont systemFontOfSize:size weight:weight];
    tf.textColor = color;
    tf.alignment = align;
    tf.drawsBackground = NO;
    tf.bordered = NO;
    tf.editable = NO;
    tf.selectable = NO;
    return tf;
}

static void add_slider_row(
    NSView *parent,
    CGFloat W,
    CGFloat y,
    NSString *title,
    float minV,
    float maxV,
    NSInteger tag,
    id target,
    SEL action,
    NSColor *midText,
    NSColor *hiText,
    NSSlider * __strong *outSlider,
    NSTextField * __strong *outVal
) {
    [parent addSubview:make_label(NSMakeRect(16, y + 1, 92, 16), title, 11.0, NSFontWeightRegular, midText, NSTextAlignmentLeft, NO)];
    NSSlider *sl = [NSSlider sliderWithValue:minV minValue:minV maxValue:maxV target:target action:action];
    sl.frame = NSMakeRect(110, y, 138, 18);
    sl.controlSize = NSControlSizeMini;
    sl.continuous = YES;
    sl.tag = tag;
    [parent addSubview:sl];
    NSTextField *vl = make_label(NSMakeRect(W - 64, y + 1, 48, 16), @"0", 10.5, NSFontWeightMedium, hiText, NSTextAlignmentRight, YES);
    [parent addSubview:vl];
    if (outSlider) *outSlider = sl;
    if (outVal) *outVal = vl;
}

- (instancetype)initWithCallback:(Gui2KnobsCallback)cb ctx:(void *)ctx {
    self = [super init];
    if (!self) return nil;
    _callback = cb;
    _callbackCtx = ctx;
    _colorHue = 30.0f;
    _colorSat = 0.0f;
    _colorVal = 14.0f / 255.0f;
    _advExpanded = NO;
    memset(&_knobs, 0, sizeof(_knobs));

    const CGFloat W = 316.0;
    const CGFloat footerH = 48.0;

    NSWindowStyleMask mask = NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel;
    Gui2KnobsPanel *p = [[Gui2KnobsPanel alloc] initWithContentRect:NSMakeRect(0, 0, W, 480.0)
                                                          styleMask:mask
                                                            backing:NSBackingStoreBuffered
                                                              defer:NO];
    g2_hud_panel_configure(p, NSStatusWindowLevel, YES);
    p.hasShadow = YES;
    p.movableByWindowBackground = YES;
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onPanelMoved:) name:NSWindowDidMoveNotification object:p];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onColorPanelShown:) name:NSWindowDidBecomeKeyNotification object:nil];
    [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onColorPanelClosed:) name:NSWindowWillCloseNotification object:nil];
    self.panel = p;

    NSVisualEffectView *bg = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, W, 480.0)];
    bg.material = NSVisualEffectMaterialHUDWindow;
    bg.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    bg.state = NSVisualEffectStateActive;
    bg.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
    bg.wantsLayer = YES;
    bg.layer.cornerRadius = 18.0;
    bg.layer.cornerCurve = kCACornerCurveContinuous;
    bg.layer.masksToBounds = YES;
    bg.layer.borderWidth = 1.0;
    bg.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.13] CGColor];
    bg.layer.backgroundColor = [[NSColor colorWithWhite:0.08 alpha:0.74] CGColor];
    self.bgView = bg;

    Gui2KnobsFlippedView *root = [[Gui2KnobsFlippedView alloc] initWithFrame:NSMakeRect(0, 0, W, 480.0)];
    [bg addSubview:root];
    self.rootView = root;
    p.contentView = bg;

    CGFloat y = 12.0;
    NSColor *hiText = [NSColor colorWithWhite:0.94 alpha:1.0];
    NSColor *midText = [NSColor colorWithWhite:0.74 alpha:1.0];
    NSColor *dimText = [NSColor colorWithWhite:0.50 alpha:1.0];

    [root addSubview:make_label(NSMakeRect(16, y, 160, 18), @"Glass Studio", 12.5, NSFontWeightSemibold, hiText, NSTextAlignmentLeft, NO)];
    [root addSubview:make_label(NSMakeRect(W - 76, y + 1, 36, 16), @"⌘,", 11.0, NSFontWeightMedium, dimText, NSTextAlignmentRight, YES)];

    NSButton *closeBtn = [NSButton buttonWithTitle:@"×" target:self action:@selector(onClose:)];
    closeBtn.frame = NSMakeRect(W - 34, y - 2, 22, 22);
    closeBtn.bordered = NO;
    closeBtn.font = [NSFont systemFontOfSize:15.0 weight:NSFontWeightRegular];
    closeBtn.contentTintColor = midText;
    [root addSubview:closeBtn];
    y += 28.0;

    // PRESETS: the five neutral built-ins, airiest to densest, three to a row, each named beside a
    // dot of how dense it is in the current appearance; then the six persistent Custom slots.
    const CGFloat presetRowsH = (CGFloat)((KNOB_THEME_COUNT + 2) / 3) * 25.0 + 6.0;
    [root addSubview:make_label(NSMakeRect(16, y, 200, 14), @"PRESETS", 9.5, NSFontWeightSemibold, dimText, NSTextAlignmentLeft, NO)];
    y += 18.0;
    CGFloat btnW = (W - 32.0 - 10.0) / 3.0;
    for (int i = 0; i < KNOB_THEME_COUNT + KNOB_CUSTOM_COUNT; i++) {
        BOOL custom = i >= KNOB_THEME_COUNT;
        int cell = custom ? i - KNOB_THEME_COUNT : i;
        CGFloat top = y + (custom ? presetRowsH : 0.0) + (CGFloat)(cell / 3) * 25.0;
        NSString *title = custom ? @"" : [NSString stringWithUTF8String:kGlassThemes[i].name];
        NSButton *b = [NSButton buttonWithTitle:title target:self action:@selector(onPreset:)];
        b.tag = custom ? KNOB_CUSTOM_ID_BASE + cell : (NSInteger)kGlassThemes[i].preset_id;
        b.frame = NSMakeRect(16.0 + (CGFloat)(cell % 3) * (btnW + 5.0), top, btnW, 21.0);
        b.bordered = NO;
        b.wantsLayer = YES;
        b.layer.cornerRadius = 6.0;
        b.layer.cornerCurve = kCACornerCurveContinuous;
        b.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium];
        b.contentTintColor = hiText;
        if (!custom) {
            CALayer *dot = [CALayer layer];
            dot.frame = CGRectMake(7.0, 5.5, 10.0, 10.0);
            dot.cornerRadius = 5.0;
            dot.borderWidth = 1.0;
            [b.layer addSublayer:dot];
            _presetDots[i] = dot;
        }
        [root addSubview:b];
        _presetBtns[i] = b;
    }
    y += presetRowsH + 56.0;
    // COLOR & TINT section: 7 curated tint swatches + live macOS Color Well + Hue / Tint / Base sliders.
    [root addSubview:make_label(NSMakeRect(16, y, 200, 14), @"COLOR & TINT", 9.5, NSFontWeightSemibold, dimText, NSTextAlignmentLeft, NO)];
    y += 18.0;

    CGFloat swX = 16.0;
    for (int i = 0; i < KNOB_SWATCH_COUNT; i++) {
        NSButton *sb = [NSButton buttonWithTitle:@"" target:self action:@selector(onSwatch:)];
        sb.tag = i;
        sb.frame = NSMakeRect(swX, y, 24.0, 24.0);
        sb.bordered = NO;
        sb.wantsLayer = YES;
        sb.layer.cornerRadius = 12.0;
        sb.layer.backgroundColor = [nscolor_from_rgb24(kTintSwatches[i].dot_rgb) CGColor];
        sb.layer.borderWidth = 1.0;
        sb.layer.borderColor = [[NSColor colorWithWhite:1.0 alpha:0.22] CGColor];
        sb.toolTip = [NSString stringWithUTF8String:kTintSwatches[i].name];
        [root addSubview:sb];
        _swatchBtns[i] = sb;
        swX += 31.0;
    }

    NSColorWell *well = [[NSColorWell alloc] initWithFrame:NSMakeRect(W - 56.0, y, 40.0, 24.0)];
    if (@available(macOS 13.0, *)) {
        well.colorWellStyle = NSColorWellStyleMinimal;
    }
    well.color = nscolor_from_rgb24(0x0E0E0Eu);
    well.target = self;
    well.action = @selector(onColorWell:);
    well.toolTip = @"Pick any custom glass color";
    [root addSubview:well];
    self.colorWell = well;
    y += 32.0;

    // Subtle hue spectrum bar right behind the Hue slider so picking warm/cool hues is instant.
    NSView *hueTrack = [[NSView alloc] initWithFrame:NSMakeRect(112, y + 6, 134, 5)];
    hueTrack.wantsLayer = YES;
    hueTrack.layer.cornerRadius = 2.5;
    hueTrack.layer.masksToBounds = YES;
    CAGradientLayer *grad = [CAGradientLayer layer];
    grad.frame = hueTrack.bounds;
    grad.startPoint = CGPointMake(0.0, 0.5);
    grad.endPoint = CGPointMake(1.0, 0.5);
    grad.colors = @[
        (id)[NSColor colorWithSRGBRed:0.85 green:0.32 blue:0.32 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.86 green:0.68 blue:0.28 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.32 green:0.76 blue:0.46 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.28 green:0.70 blue:0.84 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.36 green:0.48 blue:0.88 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.74 green:0.36 blue:0.80 alpha:0.55].CGColor,
        (id)[NSColor colorWithSRGBRed:0.85 green:0.32 blue:0.32 alpha:0.55].CGColor,
    ];
    [hueTrack.layer addSublayer:grad];
    [root addSubview:hueTrack];

    NSSlider *hsl = nil; NSTextField *hvl = nil;
    add_slider_row(root, W, y, @"Hue", 0.0f, 360.0f, 1000, self, @selector(onColorSlider:), midText, hiText, &hsl, &hvl);
    self.hueSlider = hsl; self.hueValLabel = hvl;
    y += 23.0;

    NSSlider *ssl = nil; NSTextField *svl = nil;
    add_slider_row(root, W, y, @"Color Tint", 0.0f, 1.0f, 1001, self, @selector(onColorSlider:), midText, hiText, &ssl, &svl);
    self.satSlider = ssl; self.satValLabel = svl;
    y += 23.0;

    NSSlider *tsl = nil; NSTextField *tvl = nil;
    add_slider_row(root, W, y, @"Base Tone", 0.0f, 1.0f, 1002, self, @selector(onColorSlider:), midText, hiText, &tsl, &tvl);
    self.toneSlider = tsl; self.toneValLabel = tvl;
    y += 28.0;

    // LOOK section: 5 everyday Liquid Glass sliders.
    [root addSubview:make_label(NSMakeRect(16, y, 200, 14), @"GLASS & SURFACE", 9.5, NSFontWeightSemibold, dimText, NSTextAlignmentLeft, NO)];
    y += 17.0;

    for (int i = 0; i < KNOB_PRIMARY_COUNT; i++) {
        const KnobRowSpec *sp = &kKnobSpecs[i];
        add_slider_row(root, W, y, [NSString stringWithUTF8String:sp->label],
                       sp->min_v, sp->max_v, i, self, @selector(onSlider:),
                       midText, hiText, &_sliders[i], &_valLabels[i]);
        y += 23.0;
    }

    y += 4.0;
    // Collapsible Fine-tune Shader disclosure toggle.
    NSButton *advBtn = [NSButton buttonWithTitle:@"▸  Fine-tune Shader" target:self action:@selector(onToggleAdvanced:)];
    advBtn.frame = NSMakeRect(14, y, W - 28, 22);
    advBtn.bordered = NO;
    advBtn.alignment = NSTextAlignmentLeft;
    advBtn.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium];
    advBtn.contentTintColor = midText;
    [root addSubview:advBtn];
    self.advToggleBtn = advBtn;
    y += 24.0;

    self.advTopY = y;

    // Build collapsible advanced container (hidden by default).
    CGFloat advY = 4.0;
    CGFloat advH = 28.0 + (CGFloat)(KNOB_SLIDER_COUNT - KNOB_PRIMARY_COUNT) * 23.0 + 6.0;
    self.advHeight = advH;
    Gui2KnobsFlippedView *adv = [[Gui2KnobsFlippedView alloc] initWithFrame:NSMakeRect(0, y, W, advH)];
    adv.hidden = YES;

    [adv addSubview:make_label(NSMakeRect(16, advY + 3, 110, 16), @"Liquid Glass", 11.0, NSFontWeightRegular, midText, NSTextAlignmentLeft, NO)];
    NSSegmentedControl *seg = [NSSegmentedControl segmentedControlWithLabels:@[@"Regular", @"Clear"]
                                                                trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                      target:self
                                                                      action:@selector(onStyleChanged:)];
    seg.frame = NSMakeRect(W - 156, advY, 140, 21);
    seg.controlSize = NSControlSizeSmall;
    seg.selectedSegment = 0;
    [adv addSubview:seg];
    self.styleSeg = seg;
    advY += 28.0;

    for (int i = KNOB_PRIMARY_COUNT; i < KNOB_SLIDER_COUNT; i++) {
        const KnobRowSpec *sp = &kKnobSpecs[i];
        add_slider_row(adv, W, advY, [NSString stringWithUTF8String:sp->label],
                       sp->min_v, sp->max_v, i, self, @selector(onSlider:),
                       midText, hiText, &_sliders[i], &_valLabels[i]);
        advY += 23.0;
    }
    [root addSubview:adv];
    self.advContainer = adv;

    // Footer container: divider + Reset | Copy | Save.
    Gui2KnobsFlippedView *foot = [[Gui2KnobsFlippedView alloc] initWithFrame:NSMakeRect(0, y, W, footerH)];
    NSView *div = [[NSView alloc] initWithFrame:NSMakeRect(16, 4, W - 32, 0.75)];
    div.wantsLayer = YES;
    div.layer.backgroundColor = [[NSColor colorWithWhite:1.0 alpha:0.10] CGColor];
    [foot addSubview:div];

    CGFloat fw = (W - 32.0 - 12.0) / 3.0;
    static NSString *const kFootTitles[3] = { @"Reset", @"Copy", @"Save" };
    SEL footSels[3] = { @selector(onReset:), @selector(onCopy:), @selector(onSave:) };
    for (int i = 0; i < 3; i++) {
        NSButton *b = [NSButton buttonWithTitle:kFootTitles[i] target:self action:footSels[i]];
        b.frame = NSMakeRect(16.0 + (CGFloat)i * (fw + 6.0), 14, fw, 26.0);
        b.bordered = NO;
        b.wantsLayer = YES;
        b.layer.cornerRadius = 7.0;
        b.layer.cornerCurve = kCACornerCurveContinuous;
        b.layer.backgroundColor = [[NSColor colorWithWhite:1.0 alpha:(i == 2 ? 0.16 : 0.08)] CGColor];
        b.font = [NSFont systemFontOfSize:11.5 weight:(i == 2 ? NSFontWeightSemibold : NSFontWeightMedium)];
        b.contentTintColor = hiText;
        [foot addSubview:b];
    }
    [root addSubview:foot];
    self.footerContainer = foot;

    self.collapsedH = y + footerH;
    self.expandedH = y + advH + footerH;
    [self applyLayoutHeight:NO];

    return self;
}

- (void)applyLayoutHeight:(BOOL)keepTopEdge {
    CGFloat W = 316.0;
    CGFloat H = self.advExpanded ? self.expandedH : self.collapsedH;
    self.advContainer.hidden = !self.advExpanded;
    self.advToggleBtn.title = self.advExpanded ? @"▾  Fine-tune Shader" : @"▸  Fine-tune Shader";
    CGFloat footY = self.advExpanded ? (self.advTopY + self.advHeight) : self.advTopY;
    self.footerContainer.frame = NSMakeRect(0, footY, W, 48.0);
    self.bgView.frame = NSMakeRect(0, 0, W, H);
    self.rootView.frame = NSMakeRect(0, 0, W, H);
    NSRect pf = self.panel.frame;
    if (keepTopEdge) {
        CGFloat top = NSMaxY(pf);
        pf.size = NSMakeSize(W, H);
        pf.origin.y = top - H;
    } else {
        pf.size = NSMakeSize(W, H);
    }
    self.positioning = YES;
    [self.panel setFrame:pf display:YES];
    self.positioning = NO;
}

- (void)refreshPresetButtons {
    uint32_t active_id = _knobs.preset_id & 0xFu;
    uint32_t saved_mask = (_knobs.preset_id >> 4u) & 0x3Fu;
    BOOL light = (_knobs.preset_id & KNOB_LIGHT_APPEARANCE_BIT) != 0u;
    NSColor *hiText = [NSColor colorWithWhite:0.94 alpha:1.0];
    NSColor *dimText = [NSColor colorWithWhite:0.50 alpha:1.0];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    for (int i = 0; i < KNOB_THEME_COUNT; i++) {
        _presetDots[i].backgroundColor = [nscolor_from_rgb24(light ? kGlassThemes[i].light_rgb : kGlassThemes[i].dark_rgb) CGColor];
        _presetDots[i].borderColor = [[nscolor_from_rgb24(light ? kGlassThemes[i].light_rim_rgb : kGlassThemes[i].dark_rim_rgb) colorWithAlphaComponent:light ? 0.80 : 0.50] CGColor];
    }
    [CATransaction commit];
    for (int i = 0; i < KNOB_THEME_COUNT + KNOB_CUSTOM_COUNT; i++) {
        int slot = i - KNOB_THEME_COUNT;
        BOOL hasSaved = slot < 0 || ((saved_mask & (1u << (uint32_t)slot)) != 0u);
        if (slot >= 0) {
            _presetBtns[i].title = [NSString stringWithFormat:(hasSaved ? @"Custom %d" : @"+ Slot %d"), slot + 1];
            _presetBtns[i].contentTintColor = hasSaved ? hiText : dimText;
        }
        BOOL active = (active_id == (uint32_t)_presetBtns[i].tag);
        CGFloat bgA = active ? 0.22 : (hasSaved ? 0.08 : 0.035);
        _presetBtns[i].layer.backgroundColor = [[NSColor colorWithWhite:1.0 alpha:bgA] CGColor];
        _presetBtns[i].layer.borderWidth = active ? 1.0 : 0.0;
        _presetBtns[i].layer.borderColor = active ? [[NSColor colorWithWhite:1.0 alpha:0.28] CGColor] : nil;
    }
}
- (void)refreshSwatchRings {
    for (int i = 0; i < KNOB_SWATCH_COUNT; i++) {
        BOOL match = (_knobs.fill_rgb == kTintSwatches[i].fill_rgb);
        if (i == 0 && _colorSat < 0.02f) match = YES;
        _swatchBtns[i].layer.borderWidth = match ? 2.0 : 1.0;
        _swatchBtns[i].layer.borderColor = match
            ? [[NSColor colorWithWhite:1.0 alpha:0.92] CGColor]
            : [[NSColor colorWithWhite:1.0 alpha:0.22] CGColor];
    }
}

- (void)refreshColorControls {
    self.hueSlider.floatValue = _colorHue;
    self.satSlider.floatValue = _colorSat;
    self.toneSlider.floatValue = tone_to_slider(_colorVal);
    self.hueValLabel.stringValue = [NSString stringWithFormat:@"%.0f°", _colorHue];
    self.satValLabel.stringValue = [NSString stringWithFormat:@"%.0f%%", _colorSat * 100.0f];
    self.toneValLabel.stringValue = [NSString stringWithFormat:@"%.0f%%", _colorVal * 100.0f];
    self.colorWell.color = nscolor_from_rgb24(_knobs.fill_rgb ? _knobs.fill_rgb : 0x0E0E0Eu);
    [self refreshSwatchRings];
}

// Reads the Hue, Color Tint and Base Tone the controls show from a fill color.
- (void)adoptColorFromFill:(uint32_t)rgb neutral:(BOOL)neutral {
    float h = _colorHue, s = 0.0f, v = 14.0f / 255.0f;
    rgb24_to_hsv(rgb, &h, &s, &v);
    _colorHue = h;
    _colorVal = fminf(fmaxf(v, kToneMin), kToneMax);
    _colorSat = neutral ? 0.0f : fminf(s / glass_tint_gain(_colorVal), 1.0f);
}

// A color control changed the glass: it is a Custom tuning now, and the launcher hears about it.
- (void)commitColorChange {
    _knobs.preset_id &= ~0xFu;
    [self refreshColorControls];
    [self refreshPresetButtons];
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_CHANGED, 98, &_knobs);
}

- (void)commitColorFromHSV {
    uint32_t fill = 0, rim = 0;
    glass_colors_from_hsv(_colorHue, fminf(fmaxf(_colorSat, 0.0f), 1.0f), fminf(fmaxf(_colorVal, kToneMin), kToneMax), &fill, &rim);
    _knobs.fill_rgb = fill;
    _knobs.rim_rgb = rim;
    [self commitColorChange];
}

- (void)syncFromKnobs:(const SwitchbladeGlassKnobs *)k {
    if (!k) return;
    _syncing = YES;
    _knobs = *k;
    self.styleSeg.selectedSegment = (k->native_style >= 0.5f) ? 1 : 0;
    [self adoptColorFromFill:(k->fill_rgb ? k->fill_rgb : 0x0E0E0Eu) neutral:NO];
    [self refreshColorControls];
    for (int i = 0; i < KNOB_SLIDER_COUNT; i++) {
        float fv = get_knob_field(k, i);
        _sliders[i].floatValue = fv;
        _valLabels[i].stringValue = format_knob_value(fv, kKnobSpecs[i].fmt_kind);
    }
    [self refreshPresetButtons];
    _syncing = NO;
}
- (void)positionBesideLauncherFrame:(NSRect)cardRect {
    if (NSIsEmptyRect(cardRect)) return;
    self.lastCardRect = cardRect;
    NSSize ps = self.panel.frame.size;
    NSScreen *scr = [NSScreen mainScreen];
    for (NSScreen *s in [NSScreen screens]) {
        if (NSIntersectsRect(s.frame, cardRect)) { scr = s; break; }
    }
    NSRect vf = scr ? scr.visibleFrame : NSMakeRect(0, 0, 1440, 900);
    CGFloat x, y;
    if (self.hasUserOffset) {
        x = cardRect.origin.x + self.userOffset.x;
        y = cardRect.origin.y + self.userOffset.y;
        if (x + ps.width > NSMaxX(vf) - 10.0) x = NSMaxX(vf) - 10.0 - ps.width;
        if (y + ps.height > NSMaxY(vf)) y = NSMaxY(vf) - ps.height;
    } else {
        x = NSMaxX(cardRect) + 14.0;
        if (x + ps.width > NSMaxX(vf) - 10.0) {
            x = NSMinX(cardRect) - ps.width - 14.0;
        }
        y = NSMaxY(cardRect) - ps.height;
    }
    if (x < NSMinX(vf) + 10.0) x = NSMinX(vf) + 10.0;
    if (y < NSMinY(vf) + 10.0) y = NSMinY(vf) + 10.0;
    self.positioning = YES;
    [self.panel setFrameOrigin:NSMakePoint(floor(x), floor(y))];
    self.positioning = NO;
}

- (void)onPanelMoved:(NSNotification *)n {
    (void)n;
    if (!self.positioning && self.panel.isVisible && !NSIsEmptyRect(self.lastCardRect)) {
        NSPoint o = self.panel.frame.origin;
        self.userOffset = NSMakePoint(o.x - self.lastCardRect.origin.x, o.y - self.lastCardRect.origin.y);
        self.hasUserOffset = YES;
    }
}

- (void)onColorPanelShown:(NSNotification *)n {
    if (!self.panel.isVisible) return;
    if ([n.object isKindOfClass:[NSColorPanel class]]) knobs_float_color_panel((NSColorPanel *)n.object);
}

// The launcher takes key back whether or not Switchblade is the active app: its panel is non-activating.
- (void)onColorPanelClosed:(NSNotification *)n {
    if (!self.panel.isVisible) return;
    if ([n.object isKindOfClass:[NSColorPanel class]]) {
        for (NSWindow *w in [NSApp windows]) {
            if (w != self.panel && w != n.object && w.isVisible && w.canBecomeKeyWindow) {
                [w makeKeyAndOrderFront:nil];
                break;
            }
        }
    }
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (void)onSwatch:(NSButton *)sender {
    if (_syncing) return;
    NSInteger idx = sender.tag;
    if (idx < 0 || idx >= KNOB_SWATCH_COUNT) return;
    _knobs.fill_rgb = kTintSwatches[idx].fill_rgb;
    _knobs.rim_rgb = kTintSwatches[idx].rim_rgb;
    [self adoptColorFromFill:_knobs.fill_rgb neutral:(idx == 0)];
    [self commitColorChange];
}

- (void)onColorWell:(NSColorWell *)sender {
    if (_syncing) return;
    if ([NSColorPanel sharedColorPanelExists]) knobs_float_color_panel([NSColorPanel sharedColorPanel]);
    uint32_t rgb = rgb24_from_nscolor(sender.color);
    float h = _colorHue, s = 0.0f, v = 0.10f;
    rgb24_to_hsv(rgb, &h, &s, &v);
    float picked_s = fminf(fmaxf(s, 0.0f), 1.0f);
    uint32_t unused_fill = 0, rim = 0;
    glass_colors_from_hsv(h, picked_s, v, &unused_fill, &rim);
    _knobs.fill_rgb = rgb;
    _knobs.rim_rgb = rim;
    [self adoptColorFromFill:rgb neutral:(picked_s < 0.015f)];
    [self commitColorChange];
}

- (void)onColorSlider:(NSSlider *)sender {
    if (_syncing) return;
    if (sender.tag == 1000) {
        _colorHue = sender.floatValue;
        // Dragging Hue from pure neutral automatically engages a subtle tint so you see the color shift live.
        if (_colorSat < 0.04f) _colorSat = 0.30f;
    } else if (sender.tag == 1001) {
        _colorSat = sender.floatValue;
    } else if (sender.tag == 1002) {
        _colorVal = tone_from_slider(sender.floatValue);
    }
    [self commitColorFromHSV];
}
- (void)onToggleAdvanced:(id)sender {
    (void)sender;
    self.advExpanded = !self.advExpanded;
    [self applyLayoutHeight:YES];
}

- (void)onSlider:(NSSlider *)sender {
    if (_syncing) return;
    int idx = (int)sender.tag;
    if (idx < 0 || idx >= KNOB_SLIDER_COUNT) return;
    float v = sender.floatValue;
    set_knob_field(&_knobs, idx, v);
    _knobs.preset_id &= ~0xFu;
    _valLabels[idx].stringValue = format_knob_value(v, kKnobSpecs[idx].fmt_kind);
    [self refreshPresetButtons];
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_CHANGED, idx, &_knobs);
}

- (void)onStyleChanged:(NSSegmentedControl *)sender {
    if (_syncing) return;
    _knobs.native_style = (sender.selectedSegment == 1) ? 1.0f : 0.0f;
    _knobs.preset_id &= ~0xFu;
    [self refreshPresetButtons];
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_CHANGED, 99, &_knobs);
}

- (void)onPreset:(NSButton *)sender {
    if (_syncing) return;
    int32_t pid = (int32_t)sender.tag;
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_PRESET, pid, &_knobs);
}

- (void)onReset:(id)sender {
    (void)sender;
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_PRESET, 1, &_knobs);
}

- (void)onCopy:(id)sender {
    (void)sender;
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_COPY, 0, &_knobs);
}

- (void)onSave:(id)sender {
    (void)sender;
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_GLASS_SAVE, 0, &_knobs);
}

- (void)onClose:(id)sender {
    (void)sender;
    if ([NSColorPanel sharedColorPanelExists] && [[NSColorPanel sharedColorPanel] isVisible]) {
        [[NSColorPanel sharedColorPanel] orderOut:nil];
    }
    [self.panel orderOut:nil];
    if (_callback) _callback(_callbackCtx, SWITCHBLADE_MENU_KNOBS_CLOSED, 0, &_knobs);
}

@end

// C bridge called by shell_mac.m
void *gui2_knobs_create(Gui2KnobsCallback cb, void *ctx) {
    Gui2KnobsController *ctrl = [[Gui2KnobsController alloc] initWithCallback:cb ctx:ctx];
    return (__bridge_retained void *)ctrl;
}

void gui2_knobs_sync(void *handle, const SwitchbladeGlassKnobs *knobs) {
    if (!handle || !knobs) return;
    Gui2KnobsController *ctrl = (__bridge Gui2KnobsController *)handle;
    [ctrl syncFromKnobs:knobs];
}

void gui2_knobs_set_visible(void *handle, bool visible, NSRect launcherCardScreenRect) {
    if (!handle) return;
    Gui2KnobsController *ctrl = (__bridge Gui2KnobsController *)handle;
    if (visible) {
        [ctrl positionBesideLauncherFrame:launcherCardScreenRect];
        [ctrl.panel orderFrontRegardless];
        // Before the color well first opens it, and off the summon path: the first call builds the panel.
        dispatch_async(dispatch_get_main_queue(), ^{ knobs_float_color_panel([NSColorPanel sharedColorPanel]); });
    } else {
        if ([NSColorPanel sharedColorPanelExists] && [[NSColorPanel sharedColorPanel] isVisible]) {
            [[NSColorPanel sharedColorPanel] orderOut:nil];
        }
        [ctrl.panel orderOut:nil];
    }
}

void gui2_knobs_destroy(void *handle) {
    if (!handle) return;
    Gui2KnobsController *ctrl = (__bridge_transfer Gui2KnobsController *)handle;
    [ctrl.panel close];
    ctrl = nil;
}
