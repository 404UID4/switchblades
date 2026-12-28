#pragma once

// assets/switchblade-mark.svg, on a 24 pt grid. Draw with the caller's
// current fill so the same path serves the template and both icon atlases.
#ifdef __APPLE__
static inline void switchblade_mark(CGContextRef ctx, CGFloat w, CGFloat h) {
    const CGFloat s = (w < h ? w : h) / 24.0;
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, w / 2 + 0.16 * s, h / 2 + 0.16 * s);
    CGContextScaleCTM(ctx, s, -s);
    CGContextRotateCTM(ctx, -M_PI_4);
    CGContextBeginPath(ctx);
#define SB_MOVE(...) CGContextMoveToPoint(ctx, __VA_ARGS__)
#define SB_LINE(...) CGContextAddLineToPoint(ctx, __VA_ARGS__)
#define SB_CURVE(...) CGContextAddCurveToPoint(ctx, __VA_ARGS__)
#define SB_CLOSE() CGContextClosePath(ctx)
#else
static inline void switchblade_mark(cairo_t *ctx) {
    cairo_save(ctx);
    cairo_translate(ctx, 12.16, 11.84);
    cairo_rotate(ctx, -0.7853981633974483);
    cairo_set_fill_rule(ctx, CAIRO_FILL_RULE_EVEN_ODD);
#define SB_MOVE(...) cairo_move_to(ctx, __VA_ARGS__)
#define SB_LINE(...) cairo_line_to(ctx, __VA_ARGS__)
#define SB_CURVE(...) cairo_curve_to(ctx, __VA_ARGS__)
#define SB_CLOSE() cairo_close_path(ctx)
#endif
    SB_MOVE(-12.5, -1.78);
    SB_LINE(-11.82, -2.46);
    SB_LINE(-3.78, -2.46);
    SB_LINE(-3.11, -3.07);
    SB_LINE(-0.52, -3.07);
    SB_LINE(0.1, -2.46);
    SB_LINE(0.1, 1.78);
    SB_LINE(-0.58, 2.46);
    SB_LINE(-11.82, 2.46);
    SB_LINE(-12.5, 1.78);
    SB_CLOSE();
    SB_MOVE(1.42, -1.99);
    SB_LINE(3.58, -1.99);
    SB_CURVE(3.926667, -0.916667, 4.6, -0.38, 5.6, -0.38);
    SB_CURVE(6.6, -0.38, 7.273333, -0.916667, 7.62, -1.99);
    SB_LINE(8, -1.99);
    SB_CURVE(10.35, -1.99, 12.35, -1.05, 14.1, 0);
    SB_CURVE(12.35, 1.05, 10.35, 1.99, 7.8, 1.99);
    SB_LINE(1.42, 1.99);
    SB_CLOSE();
#undef SB_MOVE
#undef SB_LINE
#undef SB_CURVE
#undef SB_CLOSE
#ifdef __APPLE__
    CGContextEOFillPath(ctx);
    CGContextRestoreGState(ctx);
#else
    cairo_fill(ctx);
    cairo_restore(ctx);
#endif
}
