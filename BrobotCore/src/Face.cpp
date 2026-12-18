#include "Face.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

struct ExpressionShape {
    float openFactor;   // 1.0 = fully open eye, smaller = more squinted/closed
    int gapDelta;        // added to the gap between eyes
    int verticalShift;   // added to the eyes' vertical position
};

ExpressionShape shapeFor(Expression expression) {
    switch (expression) {
        // Full height, because drawEyeCaret replaces the shape entirely (see
        // Face::render). It used to be {0.55f, 0, -2} — a plain rectangle at
        // 55% height, which put it squarely on the same "how shut is the eye"
        // scale as SLEEPY (0.75) and SLEEPING (0.20) and so read as drowsy
        // rather than as an emotion. A caret's apex sits at the top with the
        // strokes falling away to the sides, which is what a smiling eye
        // actually does when the cheek pushes the lower lid up.
        case Expression::HAPPY:  return {1.00f, 0, 0};
        case Expression::SAD:    return {0.45f, 0, 6};
        case Expression::ANGRY:  return {0.40f, -6, -2};
        case Expression::SLEEPING: return {0.20f, 0, 4};
        case Expression::SLEEPY: return {0.75f, 0, 2}; // near-NEUTRAL, just a light squint — the slow blink (see Personality.cpp) carries most of the "getting sleepy" read
        case Expression::MUSIC:  return {1.00f, 0, 0}; // eyes open — the dance bounce carries the expression
        case Expression::WATCHING: return {1.00f, 0, 0}; // eyes open and still — the play icon carries the expression
        case Expression::READING: return {1.00f, 0, 0}; // eyes open — the reading sweep carries the expression
        case Expression::PLAYING: return {1.00f, 0, 0}; // eyes open — the gamepad icon carries the expression
        case Expression::COFFEE: return {1.00f, 0, 0}; // eyes open — Face::render shrinks/repositions them separately, the cup carries the rest
        case Expression::BYE: return {1.00f, 0, 0}; // eyes open — the waving hands carry the expression
        case Expression::FINISHED: return {1.00f, 0, 0}; // eyes open — drawEyeCaret replaces the shape entirely
        case Expression::THINKING: return {1.00f, 0, 0}; // eyes open — drawEyeGlitch replaces the shape entirely
        case Expression::SWEATING: return {1.00f, 0, 2}; // full height, slightly lowered — drawEyeWorried slants the tops, the sweat drop carries the rest
        case Expression::NEUTRAL:
        default:                 return {1.00f, 0, 0};
    }
}

constexpr uint8_t EYE_R = 0, EYE_G = 200, EYE_B = 190;
constexpr uint8_t MSG_R = 255, MSG_G = 255, MSG_B = 255;
constexpr uint8_t MSG_BOX_R = 40, MSG_BOX_G = 40, MSG_BOX_B = 40;
constexpr uint8_t BG_R = 0, BG_G = 0, BG_B = 0;

// How dim the whole frame reads while SLEEPING (see Face::render) — this
// board's ST7735 clone ties its backlight LED straight to 3.3V with no GPIO
// broken out to it, so there's no real PWM backlight to dim; scaling every
// drawn color down instead works identically on the physical panel, the WPF
// simulator, and the native build, with no hardware change needed.
constexpr float SLEEP_DIM_FACTOR = 0.35f;

// Forwards every draw call to another IDisplay with r/g/b scaled down by a
// fixed factor — a decorator, not a real display of its own. width/height/
// present pass straight through since they don't carry color.
class DimmingDisplay : public IDisplay {
public:
    DimmingDisplay(IDisplay& inner, float factor) : _inner(inner), _factor(factor) {}

    int width() const override { return _inner.width(); }
    int height() const override { return _inner.height(); }

    void clear(uint8_t r, uint8_t g, uint8_t b) override { _inner.clear(dim(r), dim(g), dim(b)); }
    void drawPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawPixel(x, y, dim(r), dim(g), dim(b)); }
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawRect(x, y, w, h, dim(r), dim(g), dim(b)); }
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { _inner.fillRect(x, y, w, h, dim(r), dim(g), dim(b)); }
    void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawRoundedRect(x, y, w, h, radius, dim(r), dim(g), dim(b)); }
    void drawText(const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont font = TextFont::LATIN) override { _inner.drawText(text, x, y, dim(r), dim(g), dim(b), font); }
    void present() override { _inner.present(); }

private:
    IDisplay& _inner;
    float _factor;

    uint8_t dim(uint8_t c) const { return (uint8_t)((float)c * _factor); }
};

// GAMEBOY: the four shades of the original DMG screen, lightest to darkest.
// Every other function keeps drawing in its usual colors; GameBoyDisplay
// (below) maps each one onto the nearest of these by brightness, inverted —
// black (the ground, and every "cut a gap" punch-out) becomes the lightest
// shade, bright content the darkest ink.
constexpr uint8_t GB_SHADES[4][3] = {{155, 188, 15}, {139, 172, 15}, {48, 98, 48}, {15, 56, 15}};

class GameBoyDisplay : public IDisplay {
public:
    explicit GameBoyDisplay(IDisplay& inner) : _inner(inner) {}

    int width() const override { return _inner.width(); }
    int height() const override { return _inner.height(); }

    void clear(uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = shade(r, g, b); _inner.clear(c[0], c[1], c[2]); }
    void drawPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = shade(r, g, b); _inner.drawPixel(x, y, c[0], c[1], c[2]); }
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = shade(r, g, b); _inner.drawRect(x, y, w, h, c[0], c[1], c[2]); }
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = shade(r, g, b); _inner.fillRect(x, y, w, h, c[0], c[1], c[2]); }
    void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = shade(r, g, b); _inner.drawRoundedRect(x, y, w, h, radius, c[0], c[1], c[2]); }
    void drawText(const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont font = TextFont::LATIN) override { const uint8_t* c = shade(r, g, b); _inner.drawText(text, x, y, c[0], c[1], c[2], font); }
    void present() override { _inner.present(); }

private:
    IDisplay& _inner;

    static const uint8_t* shade(uint8_t r, uint8_t g, uint8_t b) {
        int lum = (r * 30 + g * 59 + b * 11) / 100;
        if (lum == 0) return GB_SHADES[0];
        if (lum < 100) return GB_SHADES[1];
        if (lum < 230) return GB_SHADES[2];
        return GB_SHADES[3];
    }
};

constexpr uint8_t MATRIX_R = 40, MATRIX_G = 255, MATRIX_B = 90;

// P2M2 renders the whole frame as a close-up of R2D2's dome plate rather
// than a face on black: an off-white plate covering the screen, navy inset
// panels, the big black photoreceptor lens, and — off to its right — the
// pink logic display and a silver vent, laid out after a reference photo of
// the real dome. This is why it needs a palette of its own rather than
// CLASSIC's single EYE_R/G/B: nothing here is "the eye color".
constexpr uint8_t P2M2_PLATE_R = 226, P2M2_PLATE_G = 227, P2M2_PLATE_B = 231;
constexpr uint8_t P2M2_SEAM_R = 198, P2M2_SEAM_G = 200, P2M2_SEAM_B = 206;
constexpr uint8_t P2M2_NAVY_R = 26, P2M2_NAVY_G = 42, P2M2_NAVY_B = 96;
constexpr uint8_t P2M2_LENS_R = 12, P2M2_LENS_G = 12, P2M2_LENS_B = 16;
constexpr uint8_t P2M2_GLINT_R = 245, P2M2_GLINT_G = 245, P2M2_GLINT_B = 250;
constexpr uint8_t P2M2_SILVER_R = 150, P2M2_SILVER_G = 152, P2M2_SILVER_B = 158;
constexpr uint8_t P2M2_SLAT_R = 74, P2M2_SLAT_G = 78, P2M2_SLAT_B = 86;

// The logic display — the small round lamp right of the lens. In P2M2
// this, not the eye, is what carries every expression: the real R2 emotes
// by flashing its logic panels, not by moving its (fixed, black) eye, and
// following that turned out to look far more like the character than a
// glowing red cyclops eye did. The ordinary blink lives here too — the
// lamp switches off and back on, since the lens itself is a fixed black
// disc with no light to close. FINISHED/FAILED swap the color (see below);
// THINKING/SLEEPING drive brightness instead.
constexpr uint8_t P2M2_LOGIC_R = 235, P2M2_LOGIC_G = 20, P2M2_LOGIC_B = 20;
// FINISHED turns the lamp green — the one expression that reads instantly
// without needing the flash pattern FAILED uses to distinguish itself from
// the (also red) resting lamp.
constexpr uint8_t P2M2_DONE_R = 40, P2M2_DONE_G = 215, P2M2_DONE_B = 75;
// Message text while still in its Aurebesh phase (see
// drawWrappedMessageP2M2): red, turning white as each character resolves
// into Latin. Lifted a little off the lamp's own P2M2_LOGIC red — at 5x7
// against the dark message box, the lamp's deeper red loses too much of
// the thin strokes.
constexpr uint8_t P2M2_MSG_ALIEN_R = 240, P2M2_MSG_ALIEN_G = 55, P2M2_MSG_ALIEN_B = 50;

// FAILED flashes a more vivid red than the resting lamp, three times, then
// holds lit (see p2m2ErrorDim).
constexpr uint8_t P2M2_ERROR_R = 255, P2M2_ERROR_G = 40, P2M2_ERROR_B = 35;

// Weather/clock badges: navy, since P2M2's plate is light — CLASSIC's
// teal (and the red an earlier version of this theme used) both wash out
// against it.
constexpr uint8_t P2M2_BADGE_R = 26, P2M2_BADGE_G = 42, P2M2_BADGE_B = 96;

// Forwards every draw call to another IDisplay, replacing any non-black
// color with a fixed one — used by MATRIX (see Face::render) to reskin
// every shape green without touching the dozen functions below that draw
// them. Pure black (0,0,0) passes through unchanged rather than also
// becoming green: every "cut a gap" background-colored punch-out (rounded
// eye corners, the book's spine gap, the gamepad's buttons, ...) relies on
// that gap staying the actual background color, or the cutout effect
// disappears and the shape reads as solid instead of hollow.
class RecoloringDisplay : public IDisplay {
public:
    RecoloringDisplay(IDisplay& inner, uint8_t r, uint8_t g, uint8_t b) : _inner(inner), _r(r), _g(g), _b(b) {}

    int width() const override { return _inner.width(); }
    int height() const override { return _inner.height(); }

    void clear(uint8_t r, uint8_t g, uint8_t b) override { _inner.clear(r, g, b); } // background clear stays whatever it was
    void drawPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawPixel(x, y, ro(r,g,b), go(r,g,b), bo(r,g,b)); }
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawRect(x, y, w, h, ro(r,g,b), go(r,g,b), bo(r,g,b)); }
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { _inner.fillRect(x, y, w, h, ro(r,g,b), go(r,g,b), bo(r,g,b)); }
    void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t r, uint8_t g, uint8_t b) override { _inner.drawRoundedRect(x, y, w, h, radius, ro(r,g,b), go(r,g,b), bo(r,g,b)); }
    void drawText(const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont font = TextFont::LATIN) override { _inner.drawText(text, x, y, ro(r,g,b), go(r,g,b), bo(r,g,b), font); }
    void present() override { _inner.present(); }

private:
    IDisplay& _inner;
    uint8_t _r, _g, _b;

    bool isBackground(uint8_t r, uint8_t g, uint8_t b) const { return r == 0 && g == 0 && b == 0; }
    uint8_t ro(uint8_t r, uint8_t g, uint8_t b) const { return isBackground(r, g, b) ? 0 : _r; }
    uint8_t go(uint8_t r, uint8_t g, uint8_t b) const { return isBackground(r, g, b) ? 0 : _g; }
    uint8_t bo(uint8_t r, uint8_t g, uint8_t b) const { return isBackground(r, g, b) ? 0 : _b; }
};


// Corner rounding: a small 2-row "staircase" cut (2px, then 1px) instead of
// one flat diagonal chamfer. It approximates a quarter-circle of radius ~4,
// which reads as a soft round corner rather than a cut-off corner — closer
// to the reference eyes, and much subtler than a single big chamfer.
constexpr int CORNER_ROWS = 2;
constexpr int CORNER_CUT_WIDTH[CORNER_ROWS] = {2, 1};
constexpr int CORNER_MIN_SIZE = CORNER_ROWS * 3;

// Tuned for a 160x128 landscape frame. Eyes stay this size whether or not a
// message is showing — the message area is bottom-anchored and grows
// upward independently (see drawWrappedMessage), so there's no need to
// shrink the eyes to make room for it.
constexpr int EYE_SIZE = 42;
constexpr int EYE_GAP = 16;
constexpr int EYE_Y = 24;

// COFFEE overrides the normal centered eye geometry entirely: smaller-than-
// normal eyes, pinned to the left edge instead of centered, so the coffee
// cup (see drawCoffeeCup, COFFEE_CUP_X=116) has the right side of the frame
// to itself. Sized to leave a clear ~25px gap before the cup/saucer at
// COFFEE_EYES_X=10 — right eye now ends at 10+32+10+32=84, well short of
// the cup's saucer at 113 (COFFEE_CUP_X - 3).
constexpr int COFFEE_EYE_SIZE = 32;
constexpr int COFFEE_EYE_GAP = 10;
// EYE_Y (24) was tuned for the full 42px eyes; at the smaller COFFEE size
// that top-anchored position reads as sitting too high, especially next to
// the cup (COFFEE_CUP_Y=58). Shifted down so the eyes' vertical center
// roughly lines up with the cup's top edge instead of floating near the
// weather/clock badge strip.
constexpr int COFFEE_EYE_Y = 42;
constexpr int COFFEE_EYES_X = 10;

// P2M2's dome-plate layout, laid out after a reference photo of R2D2's
// dome (see the palette above for why this theme is a plate rather than a
// face). Everything lives below P2M2_CONTENT_TOP_Y so the weather/clock
// badges keep their usual strip at the very top of the frame, and above
// the message box's own top edge (y=89), so neither ever overlaps.
constexpr int P2M2_CONTENT_TOP_Y = 14;

// Left column: a stack of navy inset panels, the plainest part of the
// reference crop and what stops the frame reading as one big empty plate.
constexpr int P2M2_LEFT_PANEL_X = 4;
constexpr int P2M2_LEFT_PANEL_W = 13;
constexpr int P2M2_LEFT_SMALL_X = 21;
constexpr int P2M2_LEFT_SMALL_W = 10;

// The big navy panel the photoreceptor lens is set into.
constexpr int P2M2_EYE_PANEL_X = 36;
constexpr int P2M2_EYE_PANEL_Y = P2M2_CONTENT_TOP_Y;
constexpr int P2M2_EYE_PANEL_W = 64;
constexpr int P2M2_EYE_PANEL_H = 72;

// The lens itself: a black disc centered in that panel. P2M2_EYE_SIZE is
// its full diameter — blinking squashes this vertically (see Face::render),
// revealing the navy panel behind, since a black lens has no light of its
// own to switch off the way the old red eye did.
constexpr int P2M2_EYE_SIZE = 54;
constexpr int P2M2_EYE_CX = P2M2_EYE_PANEL_X + P2M2_EYE_PANEL_W / 2;
constexpr int P2M2_EYE_CY = P2M2_EYE_PANEL_Y + P2M2_EYE_PANEL_H / 2;

// The white glint on the lens. It sits up and left of center at rest and
// slides with the look-around offset — a reflection travelling across the
// glass is what sells "the lens just turned", since the lens is otherwise
// featureless black.
constexpr int P2M2_GLINT_SIZE = 4;
constexpr int P2M2_GLINT_REST_DX = -12;
constexpr int P2M2_GLINT_REST_DY = -16;
constexpr float P2M2_GLINT_SHIFT_SCALE = 0.45f;

// The logic display (expression lamp) and the silver vent, side by side to
// the right of the lens panel.
constexpr int P2M2_LOGIC_CX = 118;
constexpr int P2M2_LOGIC_CY = 38;
constexpr int P2M2_LOGIC_RADIUS = 10;
constexpr int P2M2_VENT_CX = 140;
constexpr int P2M2_VENT_CY = 40;
constexpr int P2M2_VENT_R = 11;

// Navy strips filling the plate below the lamp/vent pair.
constexpr int P2M2_STRIP_X = 106;

// MATRIX pins the (centered) eyes to the bottom of the frame instead of the
// usual upper-middle spot, freeing up the top of the screen for the console
// log (see below). Margin keeps them clear of the very bottom edge, same
// reasoning BOOT_FALL_START_OFFSET_Y_PX's comment in Personality.cpp gives
// for the top edge. Sized ~36% smaller than the normal EYE_SIZE/EYE_GAP (two
// successive ~20% reductions) — at full size, pinned to the bottom edge,
// they read as too large/heavy for this theme.
constexpr int MATRIX_EYE_SIZE = 27;
constexpr int MATRIX_EYE_GAP = 10;
constexpr int MATRIX_EYE_BOTTOM_MARGIN = 8;
// The weather/clock badges occupy a fixed strip at the very top of the frame
// (see TOP_BADGE_MARGIN's comment) and stay on in MATRIX same as CLASSIC —
// the log starts below that strip (matches CORNER_ICON_Y_SHIFT, the same
// clearance the expression icons use) instead of overlapping it.
constexpr int MATRIX_LOG_TOP_Y = 14;
// How much clearance the log's last visible line keeps above the (pinned)
// eyes — computed from MATRIX_EYE_SIZE/MATRIX_EYE_BOTTOM_MARGIN rather than
// the live, look-around-adjusted eyeY, so the log's own visible-line count
// doesn't flicker as the eyes glance around.
constexpr int MATRIX_LOG_BOTTOM_GAP = 2;
constexpr int MATRIX_LOG_X = 4;

// MATRIX shows the media/activity icons beside the (bottom-pinned) eyes
// rather than in the top-left corner the other themes use — that corner is
// the console log's here. The eyes are centered and 27px wide with a 10px
// gap, so their right edge sits at x=112; this leaves a clear gap after it,
// and centers the icons on the eyes' own vertical middle.
constexpr int MATRIX_ICON_CENTER_X = 132;
constexpr int MATRIX_ICON_CENTER_Y = 106;

// Each icon draws a different extent around the origin it's handed — the
// music note hangs its stem *above* the origin, the play triangle builds
// entirely *below* it, and the book/gamepad straddle it. Handing them all
// one shared origin therefore does NOT line them up: it left the play
// triangle sitting ~6px lower than the others. So each icon's own drawn
// box is described here (offset of its top edge from the origin, and its
// height), and its origin is derived so that box lands centered on
// MATRIX_ICON_CENTER_X/Y. Only one icon is ever on screen at a time, so
// what this really buys is each of them being centered on the same spot
// relative to the eyes, rather than agreeing with each other.
constexpr int MATRIX_ICON_MUSIC_TOP = -14, MATRIX_ICON_MUSIC_H = 18;
constexpr int MATRIX_ICON_PLAY_TOP = 0,    MATRIX_ICON_PLAY_H = 18;
constexpr int MATRIX_ICON_BOOK_TOP = -1,   MATRIX_ICON_BOOK_H = 10;
constexpr int MATRIX_ICON_GAMEPAD_TOP = 0, MATRIX_ICON_GAMEPAD_H = 8;

constexpr int MATRIX_ICON_MUSIC_LEFT = 0,  MATRIX_ICON_MUSIC_W = 10;
constexpr int MATRIX_ICON_PLAY_LEFT = 0,   MATRIX_ICON_PLAY_W = 8;
constexpr int MATRIX_ICON_BOOK_LEFT = 0,   MATRIX_ICON_BOOK_W = 13;
constexpr int MATRIX_ICON_GAMEPAD_LEFT = -2, MATRIX_ICON_GAMEPAD_W = 18;
constexpr int MATRIX_ICON_MEETING_TOP = 0, MATRIX_ICON_MEETING_H = 8;
constexpr int MATRIX_ICON_MEETING_LEFT = -1, MATRIX_ICON_MEETING_W = 15;
// drawHammerIcon's origin is the grip, with the hammer extending upward
// (and slightly sideways at the strike) from it, unlike every sibling icon
// here whose box sits below/around its own origin — hence the negative TOP.
constexpr int MATRIX_ICON_BUILDING_TOP = -12, MATRIX_ICON_BUILDING_H = 14;
constexpr int MATRIX_ICON_BUILDING_LEFT = -6, MATRIX_ICON_BUILDING_W = 12;

// origin = center - (where the box's own middle sits relative to origin)
constexpr int matrixIconBaseY(int topOffset, int height) {
    return MATRIX_ICON_CENTER_Y - (topOffset + height / 2);
}
constexpr int matrixIconBaseX(int leftOffset, int width) {
    return MATRIX_ICON_CENTER_X - (leftOffset + width / 2);
}

// Instead of the corner bob, MATRIX's icons hold still and pulse in
// brightness — a slow breathing status lamp, matching this theme's
// terminal-readout feel rather than the friendlier bouncing icon.
constexpr unsigned long MATRIX_ICON_PULSE_PERIOD_MS = 2200;
constexpr float MATRIX_ICON_PULSE_MIN = 0.30f;

float matrixIconPulse(unsigned long nowMs) {
    float phase = (float)(nowMs % MATRIX_ICON_PULSE_PERIOD_MS) / (float)MATRIX_ICON_PULSE_PERIOD_MS;
    float wave = 0.5f + 0.5f * sin(phase * 6.2832f); // 0..1
    return MATRIX_ICON_PULSE_MIN + (1.0f - MATRIX_ICON_PULSE_MIN) * wave;
}

constexpr int MESSAGE_LINE_HEIGHT = 9;    // 7px glyph + 2px between lines
// The display area is a fixed 3-line window. Once the (still-typing) text
// wraps past that, older lines scroll off the top instead of the block
// growing forever — MESSAGE_COMPUTE_LINES just bounds how many lines we're
// willing to wrap the full revealed text into before taking the last few.
constexpr int MESSAGE_VISIBLE_LINES = 3;
constexpr int MESSAGE_COMPUTE_LINES = 16;
constexpr int MESSAGE_MAX_LINE_CHARS = 32; // cap for the local line buffer
// Must match the renderer's per-character advance (Font5x7 on the PC side)
// so lines break where the text will actually fit.
constexpr int CHAR_ADVANCE_PX = 6;

// P2M2's "translation" effect: how long a character stays drawn in
// AUREBESH after being revealed by the normal typewriter (see
// TYPING_CHAR_INTERVAL_MS in Face.h) before flipping to LATIN. ~16 char
// intervals, so a handful of trailing characters are always mid-"decode"
// right behind the typing cursor rather than the whole message flashing
// over to Latin in lockstep.
constexpr unsigned long AUREBESH_HOLD_MS = 650;

// The message sits inside a speech-bubble-style box: a fixed-size rounded
// rect (sized for the full 3-line window, not just however much text is
// currently showing) with the text inset inside it.
constexpr int MESSAGE_BOX_MARGIN_X = 4;
#if BROBOT_CYD
constexpr int MESSAGE_BOX_MARGIN_BOTTOM = 11;  // espaco para o botao de menu
#else
constexpr int MESSAGE_BOX_MARGIN_BOTTOM = 4;
#endif
constexpr int MESSAGE_BOX_PADDING_Y = 4;
constexpr int MESSAGE_BOX_HEIGHT = MESSAGE_VISIBLE_LINES * MESSAGE_LINE_HEIGHT + 2 * MESSAGE_BOX_PADDING_Y;
constexpr int MESSAGE_MARGIN_X = MESSAGE_BOX_MARGIN_X + 4; // text inset from the box's edge

// --- XP --------------------------------------------------------------------
//
// A Windows XP desktop on Core's display: the Bliss sky and hill as the
// ground, the blue taskbar with a green start button along the bottom, a
// yellow notification balloon for messages, and a boot screen with the four
// colored squares and the sliding blue progress blocks. Drawn in true color,
// no decorator: eyes stay white, and the balloon text is black.
constexpr unsigned long XP_BOOT_END_MS = 3200;
constexpr int XP_TASKBAR_H = 11;
constexpr int XP_BALLOON_LIFT_PX = 5; // the balloon rides this far above the usual message box
constexpr int XP_TRAY_W = 36; // fits the HH:MM clock (5 chars x 6px) with a 3px margin each side
constexpr int XP_EYE_SIZE = 14;
constexpr int XP_EYE_GAP = 8;
constexpr int XP_EYE_GAP_BELOW_BATTERY = 10;
// Mood battery sits at y = 3 (TOP_BADGE_MARGIN + 1) and is 9px tall.
constexpr int XP_EYE_Y = 3 + 9 + XP_EYE_GAP_BELOW_BATTERY;

void drawXpBoot(IDisplay& display, unsigned long elapsed) {
    int w = display.width();
    display.clear(0, 0, 0);
    // Four-square logo, centered.
    const int cell = 16, gap = 2;
    int x0 = w / 2 - cell - gap / 2, y0 = 20;
    display.fillRect(x0, y0, cell, cell, 241, 80, 32);
    display.fillRect(x0 + cell + gap, y0, cell, cell, 127, 186, 0);
    display.fillRect(x0, y0 + cell + gap, cell, cell, 0, 164, 239);
    display.fillRect(x0 + cell + gap, y0 + cell + gap, cell, cell, 255, 185, 0);
    display.drawText("Peemo XP", (w - 8 * 6) / 2, 64, 255, 255, 255);
    // Progress bar: three blue blocks sliding through the track.
    const int barW = 80, barH = 10, blocks = 7;
    int bx = (w - barW) / 2, by = 88;
    display.drawRoundedRect(bx, by, barW, barH, 3, 190, 190, 190);
    int head = (int)((elapsed / 110) % (blocks + 3));
    for (int k = 0; k < 3; k++) {
        int idx = head - k;
        if (idx >= 0 && idx < blocks) {
            display.fillRect(bx + 3 + idx * 11, by + 3, 8, barH - 6, 38, 100, 230);
        }
    }
}

// Desktop icons, left side. Labels get a 1px black shadow like Windows draws them.
void drawXpLabel(IDisplay& display, const char* text, int cx, int y) {
    int x = cx - (int)strlen(text) * CHAR_ADVANCE_PX / 2;
    display.drawText(text, x + 1, y + 1, 0, 0, 0);
    display.drawText(text, x, y, 255, 255, 255);
}

void drawXpFolderIcon(IDisplay& display, int x, int y) {
    display.fillRect(x, y, 5, 2, 214, 160, 36);        // tab
    display.fillRect(x, y + 1, 13, 9, 244, 200, 70);   // back
    display.fillRect(x, y + 4, 13, 6, 255, 226, 120);  // front flap
    display.fillRect(x, y + 4, 13, 1, 255, 244, 190);  // flap highlight
    display.fillRect(x, y + 9, 13, 1, 190, 140, 30);   // bottom edge
}

void drawXpRecycleBinIcon(IDisplay& display, int x, int y) {
    display.fillRect(x + 4, y, 3, 1, 150, 160, 175);      // lid handle
    display.fillRect(x, y + 1, 11, 2, 170, 178, 190);     // lid
    display.fillRect(x + 1, y + 3, 9, 9, 206, 216, 228);  // bin body
    display.fillRect(x + 2, y + 12, 7, 1, 170, 180, 195); // tapered base
    display.fillRect(x + 1, y + 3, 1, 9, 150, 162, 180);  // left edge
    display.fillRect(x + 9, y + 3, 1, 9, 150, 162, 180);  // right edge
    display.fillRect(x + 3, y + 5, 1, 6, 140, 152, 170);  // slats
    display.fillRect(x + 5, y + 5, 1, 6, 140, 152, 170);
    display.fillRect(x + 7, y + 5, 1, 6, 140, 152, 170);
}

// "Windows is shutting down": the dark-blue shutdown screen, with the logo,
// the product name and a "Desligando" whose dots count up. The art stops above
// the notification text area (y < NOTIFICATION_TEXT_TOP_Y); the band under it
// carries the goodbye line when this is the NOTIFY form.
void drawXpShutdown(IDisplay& display, unsigned long nowMs) {
    int w = display.width(), h = display.height();
    display.clear(0, 51, 153);
    display.fillRect(0, 0, w, 7, 0, 32, 105);
    display.fillRect(0, 7, w, 1, 255, 153, 51);
    display.fillRect(0, 88, w, h - 88, 0, 32, 105);
    display.fillRect(0, 88, w, 1, 255, 153, 51);
    const int cell = 12, gap = 2;
    int x0 = w / 2 - cell - gap / 2, y0 = 18;
    display.fillRect(x0, y0, cell, cell, 241, 80, 32);
    display.fillRect(x0 + cell + gap, y0, cell, cell, 127, 186, 0);
    display.fillRect(x0, y0 + cell + gap, cell, cell, 0, 164, 239);
    display.fillRect(x0 + cell + gap, y0 + cell + gap, cell, cell, 255, 185, 0);
    display.drawText("Peemo XP", (w - 8 * 6) / 2, 52, 255, 255, 255);
    // Fixed start so the dots appearing don't shift the word.
    display.drawText("Desligando", (w - 13 * 6) / 2, 68, 255, 255, 255);
    int dots = (int)((nowMs / 400) % 4);
    for (int i = 0; i < dots; i++) {
        display.drawText(".", (w - 13 * 6) / 2 + (10 + i) * 6, 68, 255, 255, 255);
    }
}

// Bliss, reduced to pixel art: six bands of sky and a rolling green hill.
enum class XpSky { DAY, DUSK, NIGHT };

// Day until 16:00, dusk from 16:00, night from 19:00 until 06:00. No clock
// reading yet (or an unparseable one) draws the day sky.
XpSky xpSkyFor(const char* timeText) {
    if (timeText == nullptr || timeText[0] < '0' || timeText[0] > '9' || timeText[1] < '0' || timeText[1] > '9') {
        return XpSky::DAY;
    }
    int hour = (timeText[0] - '0') * 10 + (timeText[1] - '0');
    if (hour >= 19 || hour < 6) return XpSky::NIGHT;
    if (hour >= 16) return XpSky::DUSK;
    return XpSky::DAY;
}

void drawXpBackground(IDisplay& display, XpSky sky) {
    int w = display.width(), h = display.height();
    static const uint8_t SKY_DAY[6][3] = {{36, 100, 214}, {60, 128, 228}, {88, 156, 238},
                                          {120, 182, 244}, {156, 206, 248}, {190, 226, 250}};
    static const uint8_t SKY_DUSK[6][3] = {{52, 60, 140}, {110, 80, 160}, {190, 100, 120},
                                           {236, 128, 80}, {250, 168, 70}, {255, 206, 110}};
    static const uint8_t SKY_NIGHT[6][3] = {{8, 12, 40}, {12, 20, 56}, {16, 28, 72},
                                            {22, 38, 88}, {28, 48, 100}, {36, 60, 110}};
    // Hill: light, highlight line, shaded foreground.
    static const uint8_t HILL_DAY[3][3] = {{84, 170, 38}, {126, 204, 64}, {62, 146, 30}};
    static const uint8_t HILL_DUSK[3][3] = {{74, 128, 40}, {128, 168, 64}, {52, 100, 30}};
    static const uint8_t HILL_NIGHT[3][3] = {{24, 70, 40}, {44, 104, 64}, {16, 52, 30}};
    const uint8_t (*bands)[3] = sky == XpSky::NIGHT ? SKY_NIGHT : (sky == XpSky::DUSK ? SKY_DUSK : SKY_DAY);
    const uint8_t (*hill)[3] = sky == XpSky::NIGHT ? HILL_NIGHT : (sky == XpSky::DUSK ? HILL_DUSK : HILL_DAY);
    const int bandH = 16;
    for (int i = 0; i < 6; i++) {
        int bh = (i == 5) ? h - i * bandH : bandH;
        display.fillRect(0, i * bandH, w, bh, bands[i][0], bands[i][1], bands[i][2]);
    }
    if (sky == XpSky::NIGHT) {
        // Stars, kept clear of the eyes and the desktop icons.
        static const uint8_t STARS[][2] = {{56, 6}, {70, 14}, {104, 8}, {120, 18}, {140, 30}, {92, 44},
                                          {130, 52}, {110, 64}, {58, 40}, {150, 66}, {78, 58}};
        for (const auto& star : STARS) {
            display.fillRect(star[0], star[1], 1, 1, 255, 255, 255);
        }
        // Crescent moon: a pale disc with a night-sky disc biting into it.
        static const int8_t MOON[][3] = {{3, 0, 4}, {1, 1, 8}, {0, 2, 10}, {0, 3, 10}, {1, 4, 8}, {3, 5, 4}}; // x offset, row, width
        for (const auto& row : MOON) {
            display.fillRect(122 + row[0], 36 + row[1], row[2], 1, 250, 240, 190);
        }
        for (const auto& row : MOON) {
            display.fillRect(125 + row[0], 35 + row[1], row[2], 1, bands[2][0], bands[2][1], bands[2][2]);
        }
    }
    for (int x = 0; x < w; x += 4) {
        int dx = x + 2 - 70;
        int top = 82 + (dx * dx) / 320;
        display.fillRect(x, top, 4, h - top, hill[0][0], hill[0][1], hill[0][2]);
        display.fillRect(x, top, 4, 1, hill[1][0], hill[1][1], hill[1][2]);
        display.fillRect(x, top + 16, 4, h - top - 16, hill[2][0], hill[2][1], hill[2][2]);
    }
    // Desktop icons down the left side.
    drawXpFolderIcon(display, 18, 34);
    drawXpLabel(display, "Pasta", 24, 46);
    drawXpRecycleBinIcon(display, 19, 58);
    drawXpLabel(display, "Lixeira", 24, 73);
    // Taskbar with the green start button and the tray.
    int y = h - XP_TASKBAR_H;
    display.fillRect(0, y, w, XP_TASKBAR_H, 36, 94, 220);
    display.fillRect(0, y, w, 1, 84, 140, 240);
    display.fillRect(0, y + 1, 34, XP_TASKBAR_H - 1, 58, 140, 58);
    display.drawText("start", 3, y + 2, 255, 255, 255);
    display.fillRect(w - XP_TRAY_W, y + 1, XP_TRAY_W, XP_TASKBAR_H - 1, 24, 126, 230);
}

// The notification balloon: pale yellow, black border, a tail toward the face.
void drawXpBalloon(IDisplay& display) {
    int boxX = MESSAGE_BOX_MARGIN_X;
    int boxW = display.width() - 2 * MESSAGE_BOX_MARGIN_X;
    int boxH = MESSAGE_BOX_HEIGHT;
    int boxY = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - boxH - XP_BALLOON_LIFT_PX;
    display.fillRect(boxX, boxY, boxW, boxH, 255, 255, 225);
    display.drawRect(boxX, boxY, boxW, boxH, 0, 0, 0);
    int cx = display.width() / 2;
    for (int i = 0; i < 5; i++) {
        display.drawPixel(cx - i, boxY - 5 + i, 0, 0, 0);
        display.drawPixel(cx + i, boxY - 5 + i, 0, 0, 0);
    }
    display.fillRect(cx - 3, boxY, 7, 1, 255, 255, 225); // open the border under the tail
}

// --- TAMAGOTCHI ------------------------------------------------------------
//
// A 1997 virtual-pet LCD: pale grey-green ground, near-black ink, and a faint
// "ghost" tone for unlit segments. TamaDisplay maps every draw color onto
// those three by brightness (black/ground -> LCD, dim -> ghost, bright ->
// ink). The identity is the dot-matrix look (eyes built from square cells
// with a 1px gap), the status-icon columns down both sides, an egg-hatching
// boot, a speech bubble with a tail, and a thought cloud for THINKING.
constexpr uint8_t TAMA_BG[3] = {196, 204, 184};
constexpr uint8_t TAMA_GHOST[3] = {164, 172, 152};
constexpr uint8_t TAMA_INK[3] = {34, 36, 30};
// Lights off (LIGHT OFF): the same LCD in the dark — a dim ground with
// light-ish ink, so everything stays readable, just dimmed.
constexpr uint8_t TAMA_DARK_BG[3] = {44, 50, 42};
constexpr uint8_t TAMA_DARK_GHOST[3] = {76, 86, 72};
constexpr uint8_t TAMA_DARK_INK[3] = {176, 190, 164};

class TamaDisplay : public IDisplay {
public:
    TamaDisplay(IDisplay& inner, bool dark) : _inner(inner), _dark(dark) {}

    int width() const override { return _inner.width(); }
    int height() const override { return _inner.height(); }

    void clear(uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = tone(r, g, b); _inner.clear(c[0], c[1], c[2]); }
    void drawPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = tone(r, g, b); _inner.drawPixel(x, y, c[0], c[1], c[2]); }
    void drawRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = tone(r, g, b); _inner.drawRect(x, y, w, h, c[0], c[1], c[2]); }
    void fillRect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = tone(r, g, b); _inner.fillRect(x, y, w, h, c[0], c[1], c[2]); }
    void drawRoundedRect(int x, int y, int w, int h, int radius, uint8_t r, uint8_t g, uint8_t b) override { const uint8_t* c = tone(r, g, b); _inner.drawRoundedRect(x, y, w, h, radius, c[0], c[1], c[2]); }
    void drawText(const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b, TextFont font = TextFont::LATIN) override { const uint8_t* c = tone(r, g, b); _inner.drawText(text, x, y, c[0], c[1], c[2], font); }
    void present() override { _inner.present(); }

private:
    IDisplay& _inner;
    bool _dark;

    const uint8_t* tone(uint8_t r, uint8_t g, uint8_t b) const {
        int lum = (r * 30 + g * 59 + b * 11) / 100;
        if (lum == 0) return _dark ? TAMA_DARK_BG : TAMA_BG;
        if (lum < 100) return _dark ? TAMA_DARK_GHOST : TAMA_GHOST;
        return _dark ? TAMA_DARK_INK : TAMA_INK;
    }
};

// A bitmap as rows of bitmasks (MSB = leftmost column), each set bit drawn
// as a `cell`-px square on a `pitch`-px grid. pitch == cell is a solid
// bitmap (the icons); pitch > cell leaves the LCD's pixel gap (the eyes).
void drawTamaBitmap(IDisplay& display, int x, int y, const uint16_t* rows, int rowCount, int cols,
                    int pitch, int cell, uint8_t r, uint8_t g, uint8_t b) {
    for (int row = 0; row < rowCount; row++) {
        for (int col = 0; col < cols; col++) {
            if (rows[row] & (1 << (cols - 1 - col))) {
                display.fillRect(x + col * pitch, y + row * pitch, cell, cell, r, g, b);
            }
        }
    }
}

// The pet: the classic hollow-outline blob (9x8 cells) with eyes and a mouth
// as loose cells inside. The face changes per expression; the eyes alone
// also nudge a cell toward the look-around direction.
constexpr uint16_t TAMA_PET_BODY[8] = {0x7C, 0x82, 0x101, 0x101, 0x101, 0x101, 0x82, 0xFE};
constexpr int TAMA_PET_COLS = 9;
constexpr int TAMA_PET_ROWS = 8;
constexpr int TAMA_PET_DROP_PX = 20;         // standing pet sits this far below the eye pair's center
constexpr int TAMA_PET_MESSAGE_RISE_PX = 10; // ...and climbs back this much while a message shows

struct TamaFace {
    int8_t eyes[6][2];
    uint8_t eyeCount;
    int8_t mouth[5][2];
    uint8_t mouthCount;
};
enum TamaFaceId { TAMA_NEUTRAL, TAMA_HAPPY, TAMA_SAD, TAMA_ANGRY, TAMA_SLEEP, TAMA_BLINK, TAMA_THINK };
constexpr TamaFace TAMA_FACES[] = {
    /* NEUTRAL */ {{{3, 2}, {3, 6}}, 2, {{5, 3}, {5, 4}, {5, 5}}, 3},
    /* HAPPY   */ {{{3, 1}, {2, 2}, {3, 3}, {3, 5}, {2, 6}, {3, 7}}, 6, {{5, 2}, {5, 6}, {6, 3}, {6, 4}, {6, 5}}, 5},
    /* SAD     */ {{{3, 2}, {3, 6}}, 2, {{6, 2}, {5, 3}, {5, 4}, {5, 5}, {6, 6}}, 5},
    /* ANGRY   */ {{{2, 2}, {3, 3}, {2, 6}, {3, 5}}, 4, {{5, 3}, {5, 4}, {5, 5}}, 3},
    /* SLEEP   */ {{{3, 1}, {3, 2}, {3, 3}, {3, 5}, {3, 6}, {3, 7}}, 6, {{5, 4}}, 1},
    /* BLINK   */ {{{3, 1}, {3, 2}, {3, 3}, {3, 5}, {3, 6}, {3, 7}}, 6, {{5, 3}, {5, 4}, {5, 5}}, 3},
    /* THINK   */ {{{2, 3}, {2, 6}}, 2, {{5, 4}, {5, 5}}, 2},
};

void drawTamaPet(IDisplay& display, int cx, int cy, int pitch, TamaFaceId face, int eyeDx, int eyeDy,
                 uint8_t r, uint8_t g, uint8_t b) {
    int cell = pitch - 1;
    int left = cx - (TAMA_PET_COLS * pitch) / 2;
    int top = cy - (TAMA_PET_ROWS * pitch) / 2;
    drawTamaBitmap(display, left, top, TAMA_PET_BODY, TAMA_PET_ROWS, TAMA_PET_COLS, pitch, cell, r, g, b);
    const TamaFace& f = TAMA_FACES[face];
    for (int i = 0; i < f.eyeCount; i++) {
        int row = f.eyes[i][0] + eyeDy, col = f.eyes[i][1] + eyeDx;
        if (row < 1) row = 1;
        if (row > 5) row = 5;
        if (col < 1) col = 1;
        if (col > 7) col = 7;
        display.fillRect(left + col * pitch, top + row * pitch, cell, cell, r, g, b);
    }
    for (int i = 0; i < f.mouthCount; i++) {
        display.fillRect(left + f.mouth[i][1] * pitch, top + f.mouth[i][0] * pitch, cell, cell, r, g, b);
    }
}

// Sleeping pose (lights off): the pet lying down, a flattened 10x6 mound with
// closed-eye dashes, and a small z plus a bigger Z drifting up to its right,
// like the real toy. Drawn from the same hollow-outline cells as the
// standing pet.
constexpr uint16_t TAMA_SLEEP_BODY[6] = {0x0FC, 0x102, 0x201, 0x201, 0x102, 0x1FE};
constexpr uint16_t TAMA_SLEEP_EYES[6] = {0x000, 0x000, 0x000, 0x0CC, 0x000, 0x000}; // two dashes, row 3
constexpr uint16_t TAMA_Z_SMALL[4] = {0xF, 0x2, 0x4, 0xF};
constexpr uint16_t TAMA_Z_BIG[5] = {0x1F, 0x02, 0x04, 0x08, 0x1F};

void drawTamaSleepPose(IDisplay& display, int cx, int cy, int pitch, uint32_t nowMs, uint8_t r, uint8_t g, uint8_t b) {
    int cell = pitch - 1;
    int pz = pitch - 2;
    if (pz < 2) pz = 2;
    int left = cx - (10 * pitch) / 2;
    int anchorTop = cy - (6 * pitch) / 2;
    // The Zs are anchored to where the pet's head would be; the pet itself sits
    // lower, just enough that the small z clears its top-right corner.
    int top = anchorTop + 2 * pz + 2;
    drawTamaBitmap(display, left, top, TAMA_SLEEP_BODY, 6, 10, pitch, cell, r, g, b);
    drawTamaBitmap(display, left, top, TAMA_SLEEP_EYES, 6, 10, pitch, cell, r, g, b);
    // The Zs take turns (small z, then big Z, every 500ms); the sleeping pet
    // itself stays still.
    bool smallTurn = (nowMs / 500) % 2 == 0;
    int right = left + 10 * pitch;
    int bigX = right + 1;
    int bigY = anchorTop - 4 * pz;
    if (smallTurn) {
        drawTamaBitmap(display, bigX - 5 * pz, bigY + 2 * pz, TAMA_Z_SMALL, 4, 4, pz, pz, r, g, b);
    } else {
        drawTamaBitmap(display, bigX, bigY, TAMA_Z_BIG, 5, 5, pz, pz, r, g, b);
    }
}

// Status icons, 9 wide, down both sides: food, play, light on the left;
// medicine, bath, attention on the right. The one the current mood/state
// calls for blinks in ink; the rest sit in the ghost tone like unlit
// segments.
constexpr uint16_t TAMA_ICON_FOOD[8]  = {0x7C, 0xFE, 0x1FF, 0x000, 0x1FF, 0x000, 0xFE, 0x7C};
constexpr uint16_t TAMA_ICON_PLAY[9]  = {0x7C, 0xC6, 0x183, 0x183, 0x1FF, 0x183, 0x183, 0xC6, 0x7C};
constexpr uint16_t TAMA_ICON_LIGHT[9] = {0x7C, 0xC6, 0x183, 0x183, 0xC6, 0x7C, 0x7C, 0x38, 0x10};
constexpr uint16_t TAMA_ICON_MED[9]   = {0x38, 0x38, 0x38, 0x1FF, 0x1FF, 0x1FF, 0x38, 0x38, 0x38};
constexpr uint16_t TAMA_ICON_BATH[9]  = {0x10, 0x38, 0x7C, 0xFE, 0x1FF, 0x1FF, 0x1FF, 0xFE, 0x7C};
constexpr uint16_t TAMA_ICON_ATTN[9]  = {0x38, 0x38, 0x38, 0x38, 0x38, 0x000, 0x000, 0x38, 0x38};
constexpr int TAMA_ICON_SIZE = 9;
constexpr int TAMA_ICON_X_LEFT = 1;
constexpr int TAMA_ICON_TOP_Y = 22;
constexpr int TAMA_ICON_STEP_Y = 24;

void drawTamaIcons(IDisplay& display, const FaceState& state) {
    bool blink = (state.nowMs / 400) % 2 == 0;
    bool active[6] = {
        state.mood == Mood::FIM_DE_DIA || state.expression == Expression::COFFEE,                                           // food
        state.expression == Expression::PLAYING || state.expression == Expression::MUSIC,                                  // play
        state.mood == Mood::CANSADO || state.expression == Expression::SLEEPING || state.expression == Expression::SLEEPY, // light
        state.expression == Expression::SWEATING || state.expression == Expression::FAILED,                                // medicine
        state.expression == Expression::BUILDING,                                                                          // bath
        state.expression == Expression::THINKING,                                                                          // attention
    };
    const uint16_t* bitmaps[6] = {TAMA_ICON_FOOD, TAMA_ICON_PLAY, TAMA_ICON_LIGHT, TAMA_ICON_MED, TAMA_ICON_BATH, TAMA_ICON_ATTN};
    int heights[6] = {8, 9, 9, 9, 9, 9};
    int xs[2] = {TAMA_ICON_X_LEFT, display.width() - TAMA_ICON_SIZE - 1};
    for (int i = 0; i < 6; i++) {
        int x = xs[i / 3];
        int y = TAMA_ICON_TOP_Y + (i % 3) * TAMA_ICON_STEP_Y;
        // With the lights off the light icon stays lit and steady.
        bool lit = (i == 2 && state.lightOff) || (active[i] && blink);
        uint8_t level = lit ? 255 : 60;
        drawTamaBitmap(display, x, y, bitmaps[i], heights[i], TAMA_ICON_SIZE, 1, 1, level, level, level);
    }
}

// Boot: an egg wobbles, cracks, flashes and hatches into a hopping blob with
// hearts. Drawn straight on the raw display with real LCD tones.
constexpr uint16_t TAMA_EGG_ROWS[11] = {0x38, 0x7C, 0xFE, 0xFE, 0x1FF, 0x1FF, 0x1FF, 0x1FF, 0xFE, 0xFE, 0x7C};
constexpr int TAMA_CRACK_ROW[6] = {3, 4, 5, 6, 7, 8};
constexpr int TAMA_CRACK_COL[6] = {4, 3, 4, 3, 4, 3};
constexpr uint16_t TAMA_HEART_ROWS[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};
constexpr int TAMA_BOOT_PITCH = 5;
constexpr unsigned long TAMA_BOOT_WOBBLE_END_MS = 1300;
constexpr unsigned long TAMA_BOOT_CRACK_END_MS = 2000;
constexpr unsigned long TAMA_BOOT_FLASH_END_MS = 2200;
constexpr unsigned long TAMA_BOOT_END_MS = 3600;

void drawTamaBoot(IDisplay& display, unsigned long elapsed) {
    bool flash = elapsed >= TAMA_BOOT_CRACK_END_MS && elapsed < TAMA_BOOT_FLASH_END_MS && ((elapsed / 70) % 2 == 0);
    display.clear(flash ? TAMA_INK[0] : TAMA_BG[0], flash ? TAMA_INK[1] : TAMA_BG[1], flash ? TAMA_INK[2] : TAMA_BG[2]);
    int cx = display.width() / 2;
    int pitch = TAMA_BOOT_PITCH;

    if (elapsed < TAMA_BOOT_CRACK_END_MS) {
        int wobble = 0;
        if (elapsed >= 400) {
            unsigned long phase = (elapsed / 160) % 4;
            wobble = (phase == 1) ? -3 : (phase == 3 ? 3 : 0);
        }
        int x = cx - (9 * pitch) / 2 + wobble;
        int y = (display.height() - 11 * pitch) / 2;
        drawTamaBitmap(display, x, y, TAMA_EGG_ROWS, 11, 9, pitch, pitch - 1, TAMA_INK[0], TAMA_INK[1], TAMA_INK[2]);
        if (elapsed >= TAMA_BOOT_WOBBLE_END_MS) {
            int shown = (int)(6 * (elapsed - TAMA_BOOT_WOBBLE_END_MS) / (TAMA_BOOT_CRACK_END_MS - TAMA_BOOT_WOBBLE_END_MS)) + 1;
            if (shown > 6) shown = 6;
            for (int i = 0; i < shown; i++) {
                display.fillRect(x + TAMA_CRACK_COL[i] * pitch, y + TAMA_CRACK_ROW[i] * pitch, pitch - 1, pitch - 1,
                                 TAMA_BG[0], TAMA_BG[1], TAMA_BG[2]);
            }
        }
        return;
    }
    if (elapsed < TAMA_BOOT_FLASH_END_MS) {
        return;
    }

    // Hatched: the blob hops, hearts float up beside it.
    unsigned long t = elapsed - TAMA_BOOT_FLASH_END_MS;
    int hop = ((t / 350) % 2 == 1) ? 8 : 0;
    int x = cx - (9 * pitch) / 2;
    int y = (display.height() - 8 * pitch) / 2 + 6 - hop;
    drawTamaPet(display, cx, y + (8 * pitch) / 2, pitch, TAMA_HAPPY, 0, 0, TAMA_INK[0], TAMA_INK[1], TAMA_INK[2]);
    if (t > 500) {
        int rise = (int)((t - 500) / 60);
        if (rise > 14) rise = 14;
        drawTamaBitmap(display, x - 18, y + 4 - rise, TAMA_HEART_ROWS, 6, 7, 3, 2, TAMA_INK[0], TAMA_INK[1], TAMA_INK[2]);
        drawTamaBitmap(display, x + 9 * pitch + 6, y - rise, TAMA_HEART_ROWS, 6, 7, 3, 2, TAMA_INK[0], TAMA_INK[1], TAMA_INK[2]);
    }
}

// Speech bubble: bordered box with a small tail pointing up at the face.
void drawTamaDialogBox(IDisplay& display) {
    int boxX = MESSAGE_BOX_MARGIN_X;
    int boxW = display.width() - 2 * MESSAGE_BOX_MARGIN_X;
    int boxH = MESSAGE_BOX_HEIGHT;
    int boxY = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - boxH;
    display.fillRect(boxX, boxY, boxW, boxH, 0, 0, 0);
    display.drawRect(boxX, boxY, boxW, boxH, 255, 255, 255);
    // Notch the corners for a softer bubble.
    display.drawPixel(boxX, boxY, 0, 0, 0);
    display.drawPixel(boxX + boxW - 1, boxY, 0, 0, 0);
    display.drawPixel(boxX, boxY + boxH - 1, 0, 0, 0);
    display.drawPixel(boxX + boxW - 1, boxY + boxH - 1, 0, 0, 0);
    // Tail.
    int cx = display.width() / 2;
    for (int i = 0; i < 5; i++) {
        display.drawPixel(cx - i, boxY - 5 + i, 255, 255, 255);
        display.drawPixel(cx + i, boxY - 5 + i, 255, 255, 255);
    }
    display.fillRect(cx - 3, boxY, 7, 1, 0, 0, 0); // open the border under the tail
}

// THINKING: a thought cloud beside the small left-pinned eyes, trailing two
// bubbles back to the pet, with three dots lighting up in turn.
constexpr int TAMA_CLOUD_X = 98;
constexpr int TAMA_CLOUD_Y = 24;
constexpr int TAMA_CLOUD_W = 34;
constexpr int TAMA_CLOUD_H = 20;
// Eye layout while thinking: smaller than COFFEE's and pulled in from the
// edges so neither the eyes nor the cloud crowd the status-icon columns.
constexpr int TAMA_THINK_EYE_SIZE = 28;
constexpr int TAMA_THINK_EYE_GAP = 8;
constexpr int TAMA_THINK_EYE_Y = 44;
constexpr int TAMA_THINK_EYES_X = 24;

void drawTamaThinking(IDisplay& display, unsigned long nowMs) {
    display.fillRect(TAMA_CLOUD_X, TAMA_CLOUD_Y, TAMA_CLOUD_W, TAMA_CLOUD_H, 255, 255, 255);
    display.fillRect(TAMA_CLOUD_X + 2, TAMA_CLOUD_Y + 2, TAMA_CLOUD_W - 4, TAMA_CLOUD_H - 4, 0, 0, 0);
    // Rounded corners.
    const int cxs[2] = {TAMA_CLOUD_X, TAMA_CLOUD_X + TAMA_CLOUD_W - 2};
    const int cys[2] = {TAMA_CLOUD_Y, TAMA_CLOUD_Y + TAMA_CLOUD_H - 2};
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            display.fillRect(cxs[i], cys[j], 2, 2, 0, 0, 0);
        }
    }
    // Trail bubbles.
    display.fillRect(92, 49, 3, 3, 255, 255, 255);
    display.fillRect(89, 55, 2, 2, 255, 255, 255);
    int lit = 1 + (int)((nowMs / 450) % 3);
    for (int i = 0; i < 3; i++) {
        uint8_t level = (i < lit) ? 255 : 60;
        display.fillRect(TAMA_CLOUD_X + 6 + i * 9, TAMA_CLOUD_Y + 7, 5, 5, level, level, level);
    }
}


// --- GAMEBOY's own touches --------------------------------------------------
//
// Colors below are real DMG shades handed straight to rawDisplay (the boot
// screen) or ordinary white/black passed through GameBoyDisplay (everything
// else), exactly like the rest of the file.

// Boot: "PEEMO" drops in from the top in chunky 4x pixel letters, settles at
// mid-screen and holds, like the DMG's logo scroll. Played on every THEME
// command (same reasoning as PEEMO84's boot, see drawPeemo84Boot).
constexpr uint8_t GB_BOOT_GLYPHS[4][7] = {
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, // P
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // E
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, // M
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, // O
};
constexpr int GB_BOOT_LETTERS[5] = {0, 1, 1, 2, 3}; // P E E M O
constexpr int GB_BOOT_SCALE = 4;
constexpr int GB_BOOT_LETTER_W = 5 * GB_BOOT_SCALE + GB_BOOT_SCALE; // glyph + 1px(scaled) gap
constexpr unsigned long GB_BOOT_DROP_MS = 1100;
constexpr unsigned long GB_BOOT_END_MS = GB_BOOT_DROP_MS + 1100;

void drawGameBoyBoot(IDisplay& display, unsigned long elapsed) {
    display.clear(GB_SHADES[0][0], GB_SHADES[0][1], GB_SHADES[0][2]);
    int glyphH = 7 * GB_BOOT_SCALE;
    int totalW = 5 * GB_BOOT_LETTER_W - GB_BOOT_SCALE;
    int x0 = (display.width() - totalW) / 2;
    int restY = (display.height() - glyphH) / 2 - 6;
    int y = restY;
    if (elapsed < GB_BOOT_DROP_MS) {
        // Linear fall, like the real thing — no easing.
        y = -glyphH + (int)((long)(restY + glyphH) * (long)elapsed / (long)GB_BOOT_DROP_MS);
    }
    for (int i = 0; i < 5; i++) {
        const uint8_t* rows = GB_BOOT_GLYPHS[GB_BOOT_LETTERS[i]];
        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 5; col++) {
                if (rows[row] & (0x10 >> col)) {
                    display.fillRect(x0 + i * GB_BOOT_LETTER_W + col * GB_BOOT_SCALE, y + row * GB_BOOT_SCALE,
                                     GB_BOOT_SCALE, GB_BOOT_SCALE,
                                     GB_SHADES[3][0], GB_SHADES[3][1], GB_SHADES[3][2]);
                }
            }
        }
    }
    if (elapsed >= GB_BOOT_DROP_MS) {
        const char* sub = "PEEMO(TM) 1989";
        int w = (int)strlen(sub) * CHAR_ADVANCE_PX;
        display.drawText(sub, (display.width() - w) / 2, restY + glyphH + 10,
                         GB_SHADES[2][0], GB_SHADES[2][1], GB_SHADES[2][2]);
    }
}

// Pixel-sprite eye: a hard-edged block with a light 3x3 glint and a mid-tone
// 2px shadow on the lower/right edge — the chunky shading of a DMG sprite
// rather than CLASSIC's soft rounded square. Collapses to a plain bar once
// blinking leaves too little height for the shading to read.
void drawGameBoyEye(IDisplay& display, int x, int y, int w, int h) {
    display.fillRect(x, y, w, h, 255, 255, 255);
    if (h >= 14 && w >= 14) {
        display.fillRect(x + w - 3, y + 2, 3, h - 2, 150, 150, 150);   // right shadow
        display.fillRect(x + 2, y + h - 3, w - 2, 3, 150, 150, 150);   // bottom shadow
        display.fillRect(x + 4, y + 4, 4, 4, 0, 0, 0);                  // glint
    }
}

// THINKING in GAMEBOY: a capture attempt. A ball under the eyes wobbles
// three times, then clicks shut with a sparkle, rests a beat and starts over.
// Stateless, driven purely off nowMs, like drawEyeGlitch. The ball is a
// 16px disc: dark top half, hollow bottom half, a dark band, and a button.
void drawEyeCircle(IDisplay& display, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b);

constexpr int GB_BALL_SIZE = 40;
constexpr int GB_BALL_CX = 80;
// The grass sits right on the dialog box's top edge (160x128 frame), so the
// scene reads as standing on the text box.
constexpr int GB_GROUND_Y = 128 - MESSAGE_BOX_MARGIN_BOTTOM - MESSAGE_BOX_HEIGHT;
constexpr int GB_BALL_Y = GB_GROUND_Y - GB_BALL_SIZE - 6;
constexpr unsigned long GB_BALL_REST_MS = 500;
constexpr unsigned long GB_BALL_WOBBLE_MS = 600;
constexpr unsigned long GB_BALL_WOBBLE_GAP_MS = 280;
constexpr int GB_BALL_WOBBLE_COUNT = 3;
constexpr int GB_BALL_WOBBLE_PX = 10;
constexpr unsigned long GB_BALL_CLICK_MS = 900;
constexpr unsigned long GB_BALL_CYCLE_MS =
    GB_BALL_REST_MS + GB_BALL_WOBBLE_COUNT * (GB_BALL_WOBBLE_MS + GB_BALL_WOBBLE_GAP_MS) + GB_BALL_CLICK_MS;

void drawGameBoyBall(IDisplay& display, int x, int y, bool buttonLit) {
    const int size = GB_BALL_SIZE;
    const int rim = size / 8;
    const int band = size / 8;
    const float r = size / 2.0f;
    for (int row = 0; row < size; row++) {
        float dy = row - (r - 0.5f);
        float t = 1.0f - (dy * dy) / (r * r);
        if (t < 0.0f) continue;
        int half = (int)(r * sqrtf(t));
        display.fillRect(x + size / 2 - half, y + row, half * 2, 1, 255, 255, 255);
        // Hollow lower half, leaving a rim.
        if (row > size / 2) {
            float ir = r - rim;
            float it = 1.0f - (dy * dy) / (ir * ir);
            if (it > 0.0f) {
                int ihalf = (int)(ir * sqrtf(it));
                display.fillRect(x + size / 2 - ihalf, y + row, ihalf * 2, 1, 0, 0, 0);
            }
        }
    }
    // Band across the middle (kept dark through the hollow half).
    display.fillRect(x, y + size / 2 - band / 2, size, band, 255, 255, 255);
    // Button: dark ring in a light gap, hole filled (lit) on the click.
    int bd = size / 4;
    int bx = x + size / 2 - bd / 2, by = y + size / 2 - bd / 2;
    drawEyeCircle(display, bx, by, bd, bd, 0, 0, 0);
    drawEyeCircle(display, bx + 2, by + 2, bd - 4, bd - 4, 255, 255, 255);
    if (!buttonLit) {
        int hole = bd / 3;
        drawEyeCircle(display, bx + (bd - hole) / 2, by + (bd - hole) / 2, hole, hole, 0, 0, 0);
    }
}

// The ball's horizontal offset this frame — also what the shadow follows.
int gameBoyBallDx(unsigned long nowMs) {
    unsigned long t = nowMs % GB_BALL_CYCLE_MS;
    if (t < GB_BALL_REST_MS) return 0;
    t -= GB_BALL_REST_MS;
    unsigned long wobblesEnd = GB_BALL_WOBBLE_COUNT * (GB_BALL_WOBBLE_MS + GB_BALL_WOBBLE_GAP_MS);
    if (t >= wobblesEnd) return 0;
    unsigned long inWobble = t % (GB_BALL_WOBBLE_MS + GB_BALL_WOBBLE_GAP_MS);
    if (inWobble >= GB_BALL_WOBBLE_MS) return 0;
    // One full left-right-back swing, a touch quantized like a sprite.
    float u = (float)inWobble / (float)GB_BALL_WOBBLE_MS;
    return (int)lroundf(GB_BALL_WOBBLE_PX * sinf(u * 6.2831853f));
}

void drawGameBoyThinkingBall(IDisplay& display, unsigned long nowMs) {
    unsigned long t = nowMs % GB_BALL_CYCLE_MS;
    int x = GB_BALL_CX - GB_BALL_SIZE / 2;
    int dx = gameBoyBallDx(nowMs);
    bool clicked = false;
    unsigned long clickT = 0;

    if (t >= GB_BALL_REST_MS) {
        t -= GB_BALL_REST_MS;
        unsigned long wobblesEnd = GB_BALL_WOBBLE_COUNT * (GB_BALL_WOBBLE_MS + GB_BALL_WOBBLE_GAP_MS);
        if (t >= wobblesEnd) {
            clicked = true;
            clickT = t - wobblesEnd;
        }
    }

    drawGameBoyBall(display, x + dx, GB_BALL_Y, clicked && (clickT / 150) % 2 == 0);

    if (clicked && clickT < 600) {
        // Sparkles: two small plus shapes either side, alternating.
        bool a = (clickT / 150) % 2 == 0;
        int sx = a ? x - 4 : x + GB_BALL_SIZE - 2;
        int sy = GB_BALL_Y + (a ? 4 : GB_BALL_SIZE - 14);
        display.fillRect(sx - 4, sy + 4, 9, 1, 255, 255, 255);
        display.fillRect(sx, sy, 1, 9, 255, 255, 255);
    }
}

// A tuft of grass: three blades, the tips swaying a pixel left/right on a
// slow per-tuft phase so the field isn't in lockstep.
void drawGameBoyGrassTuft(IDisplay& display, int x, int groundY, int h, unsigned long nowMs, int phase, bool dark) {
    uint8_t c = dark ? 255 : 150;
    int sway = (int)(((nowMs / 450) + (unsigned long)phase) % 2);
    const int offs[3] = {-4, -1, 2};
    const int hs[3] = {h - 3, h, h - 2};
    for (int i = 0; i < 3; i++) {
        int bh = hs[i];
        display.fillRect(x + offs[i], groundY - bh + 2, 2, bh - 2, c, c, c);          // stem
        display.fillRect(x + offs[i] + (i == 1 ? 0 : (sway ? 1 : -1)), groundY - bh, 2, 2, c, c, c); // swaying tip
    }
}

// THINKING's whole scene: grass in the corners and along the ground under
// the ball, and a soft shadow beside it.
void drawGameBoyThinkingScene(IDisplay& display, unsigned long nowMs) {
    int w = display.width();
    int h = display.height();

    // Shadow: a flat mid-tone ellipse on the ground, shifted to the ball's
    // lower right (the light comes from the upper left, like the eye glint).
    int sw = GB_BALL_SIZE - 4;
    int sx = GB_BALL_CX - sw / 2 + 8 + gameBoyBallDx(nowMs);
    int sy = GB_BALL_Y + GB_BALL_SIZE - 6;
    drawEyeCircle(display, sx, sy, sw, 10, 150, 150, 150);

    // Ground-level tufts: under the ball and out to either side.
    for (int i = 0; i < 7; i++) {
        int x = GB_BALL_CX - 36 + i * 12;
        drawGameBoyGrassTuft(display, x, GB_GROUND_Y, (i % 2) ? 7 : 9, nowMs, i, i % 3 == 0);
    }
    // Side and bottom corners.
    drawGameBoyGrassTuft(display, 6, GB_GROUND_Y, 10, nowMs, 1, true);
    drawGameBoyGrassTuft(display, 18, GB_GROUND_Y, 7, nowMs, 0, false);
    drawGameBoyGrassTuft(display, w - 7, GB_GROUND_Y, 10, nowMs, 0, true);
    drawGameBoyGrassTuft(display, w - 19, GB_GROUND_Y, 7, nowMs, 1, false);
    drawGameBoyGrassTuft(display, 8, h - 4, 11, nowMs, 0, true);
    drawGameBoyGrassTuft(display, 22, h - 3, 8, nowMs, 1, false);
    drawGameBoyGrassTuft(display, 36, h - 2, 6, nowMs, 0, false);
    drawGameBoyGrassTuft(display, w - 9, h - 4, 11, nowMs, 1, true);
    drawGameBoyGrassTuft(display, w - 23, h - 3, 8, nowMs, 0, false);
    drawGameBoyGrassTuft(display, w - 37, h - 2, 6, nowMs, 1, false);

    drawGameBoyThinkingBall(display, nowMs);
}

// Dialog box: double-line frame around the usual box area, blinking "more"
// arrow at the bottom-right — the RPG text box, instead of CLASSIC's
// solid rounded panel.
void drawGameBoyDialogBox(IDisplay& display, unsigned long nowMs) {
    int boxX = MESSAGE_BOX_MARGIN_X;
    int boxW = display.width() - 2 * MESSAGE_BOX_MARGIN_X;
    int boxH = MESSAGE_BOX_HEIGHT;
    int boxY = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - boxH;
    display.fillRect(boxX, boxY, boxW, boxH, 0, 0, 0);
    display.drawRect(boxX, boxY, boxW, boxH, 255, 255, 255);
    display.drawRect(boxX + 2, boxY + 2, boxW - 4, boxH - 4, 150, 150, 150);
    if ((nowMs / 450) % 2 == 0) {
        int ax = boxX + boxW - 11;
        int ay = boxY + boxH - 9;
        display.fillRect(ax, ay, 5, 1, 255, 255, 255);
        display.fillRect(ax + 1, ay + 1, 3, 1, 255, 255, 255);
        display.fillRect(ax + 2, ay + 2, 1, 1, 255, 255, 255);
    }
}


// Game Mode grows the message box so each reading gets a line of its own,
// the way MATRIX's monitor tab already lists them, and so a game's name has
// room to wrap instead of being cut off mid-word.
//
// The two themes get different heights for a physical reason, not a stylistic
// one. CLASSIC is free to take the space because its eyes move out of the way
// (see GAME_EYE_* below). P2M2 can't: its lens is a fixed disc ending at
// y=77 (P2M2_EYE_CY + P2M2_EYE_SIZE/2), and a five-line box would start
// at y=71 and cover the bottom of R2's eye. Four lines start at 80 and clear
// it — that's the most this theme can grow without redrawing the plate.
constexpr int STATS_BOX_LINES_CLASSIC = 5;
constexpr int STATS_BOX_LINES_P2M2 = 4;
// The stat rows always sit at the bottom of whichever box, so the numbers
// stay at fixed positions and the name gets whatever is left above.
// P2M2 lists CPU/GPU/RAM one per row (STATS_ROWS) exactly as before — no
// room to add FPS there without redrawing the plate (see above). CLASSIC
// instead packs all four readings into a 2x2 grid (STATS_GRID_ROWS), which
// both fits FPS and frees a row for the name versus one-per-row would; see
// drawStatsMessage's own note on why only CLASSIC gets this.
constexpr int STATS_ROWS = 3;
constexpr int STATS_GRID_ROWS = 2;
// Splits the box's usable text width (MESSAGE_MARGIN_X..width-MESSAGE_MARGIN_X,
// 144px) into two ~72px columns. Comfortable for every realistic reading
// ("CPU 45% 62C" is 66px); only a simultaneous 100%-and-100C+ pair on the
// left column runs a few px into the right one — an edge case rare enough
// not to cost either column real room.
constexpr int STATS_GRID_COL2_X = MESSAGE_MARGIN_X + 72;

// CLASSIC's Game Mode eyes: smaller, and pinned near the top instead of the
// usual EYE_Y, which is what frees the lower two thirds of the frame for the
// taller box. Below the weather/clock strip (see TOP_BADGE_MARGIN) so they
// never collide with it — the same reason CORNER_ICON_Y_SHIFT exists.
// Only CLASSIC does this: MATRIX has its own bottom-pinned layout and P2M2
// deliberately keeps its plate untouched.
constexpr int GAME_EYE_SIZE = 26;
constexpr int GAME_EYE_GAP = 12;
constexpr int GAME_EYE_Y = 18;

// Peemo's hand, which only ever appears for BYE. One hand — the right —
// waving, with his face beside it.
//
// Each of the four pieces (palm, thumb, two raised fingers) is a quad given
// by its four corners in *hand-local* coordinates: x right, y **up** from
// the wrist, so the shape reads the way it is drawn and only the renderer
// deals with the screen's downward y.
//
// The wave is a real rotation about the wrist, not a shear. A shear
// displaces each row sideways in proportion to its height, which leans the
// hand over — it topples rather than turns, and at this size that reads
// plainly as the wrong motion. Rotating instead means the four corners are
// transformed and the resulting quad is filled by scanline, which costs 16
// transformed points per frame rather than any per-pixel work.
struct HandQuad {
    float x[4], y[4]; // corners, counter-clockwise in local space
};

constexpr int BYE_HAND_QUAD_COUNT = 4;
const HandQuad BYE_HAND[BYE_HAND_QUAD_COUNT] = {
    // palm
    {{-18.0f, 10.0f, 11.0f, -17.0f}, {0.0f, 0.0f, 17.0f, 17.0f}},
    // thumb, angling out and tapering. Starts at x=14 rather than at the
    // palm's own right edge (x=10) for the same reason the fingers start
    // above it: the reference separates every piece, and pieces that touch
    // merge into one silhouette at this size.
    {{14.0f, 26.0f, 23.0f, 14.0f}, {5.0f, 7.0f, 13.0f, 14.0f}},
    // The two raised fingers, starting at y=23 rather than at the palm's own
    // top edge (y=17): the reference has a clear gap there, and butting them
    // straight onto the palm made the whole thing read as one solid blob.
    // left finger, leaning further left as it rises
    {{-16.0f, -6.0f, -10.0f, -20.0f}, {23.0f, 23.0f, 38.0f, 36.0f}},
    // right finger, leaning right — the two open into a V
    {{1.0f, 11.0f, 16.0f, 6.0f}, {23.0f, 23.0f, 37.0f, 39.0f}},
};

// Mirrored and shrunk at transform time rather than by rewriting the corner
// table: the quads stay readable as the hand that was drawn from the
// reference, and side and size become two numbers to tune instead of
// sixteen coordinates to recompute.
constexpr float BYE_HAND_SCALE = 0.70f;
// Not mirrored: which side of the frame the hand sits on is the pivot's job,
// and mirroring as well turned it into the other hand, with the thumb
// pointing away from the face instead of in.
constexpr float BYE_HAND_FLIP_X = 1.0f;

constexpr float BYE_WAVE_MAX_ANGLE = 0.46f;  // ~26 degrees each way
constexpr float BYE_WAVE_PERIOD_MS = 118.0f; // sin takes radians, so ~740ms per wave
constexpr float BYE_HALF_PI = 1.5708f;

// Fills one convex quad given in screen coordinates. For each scanline it
// collects where the four edges cross it and spans between the outermost
// two — the standard convex-polygon fill, and the only way to draw a shape
// at an arbitrary angle out of axis-aligned rectangles.
void fillQuad(IDisplay& display, const float* xs, const float* ys,
              uint8_t r, uint8_t g, uint8_t b) {
    float minYf = ys[0], maxYf = ys[0];
    for (int i = 1; i < 4; i++) {
        if (ys[i] < minYf) minYf = ys[i];
        if (ys[i] > maxYf) maxYf = ys[i];
    }

    int minY = (int)minYf;
    int maxY = (int)maxYf + 1;
    if (minY < 0) minY = 0;
    if (maxY > display.height()) maxY = display.height();

    for (int y = minY; y < maxY; y++) {
        float scan = (float)y + 0.5f;
        float lo = 0.0f, hi = 0.0f;
        bool any = false;

        for (int i = 0; i < 4; i++) {
            int j = (i + 1) & 3;
            float ay = ys[i], by = ys[j];
            // Half-open test, so a vertex shared by two edges is counted once
            // rather than twice or not at all.
            if ((ay <= scan && by > scan) || (by <= scan && ay > scan)) {
                float t = (scan - ay) / (by - ay);
                float x = xs[i] + t * (xs[j] - xs[i]);
                if (!any) {
                    lo = hi = x;
                    any = true;
                } else if (x < lo) {
                    lo = x;
                } else if (x > hi) {
                    hi = x;
                }
            }
        }

        if (!any || hi <= lo) {
            continue;
        }
        int x0 = (int)lo;
        int x1 = (int)hi + 1;
        if (x0 < 0) x0 = 0;
        if (x1 > display.width()) x1 = display.width();
        if (x1 > x0) {
            display.fillRect(x0, y, x1 - x0, 1, r, g, b);
        }
    }
}

// A rotating hand sweeps a much wider box than an upright one — at full
// swing its corners reach ~26px one way and ~29px the other from the wrist,
// so the pivot has to sit that far clear of both the frame edge and the
// face.
// One blink, partway through the wave, because a face that holds a fixed
// stare for the whole goodbye reads as frozen rather than as waving.
// BYE is on Personality's hold-still list (its eyes are pinned beside the
// hand, so an idle look-around offset would walk them into it), which also
// zeroes the ordinary blink — so this one is drawn here instead, off
// FaceState::expressionStartedMs. Same anchor P2M2's three-flash FAILED
// uses, and for the same reason: it happens once and stops, rather than
// looping off nowMs forever.
constexpr unsigned long BYE_BLINK_AT_MS = 1400;
constexpr unsigned long BYE_BLINK_MS = 240;

float byeBlinkAmount(unsigned long sinceStartMs) {
    if (sinceStartMs < BYE_BLINK_AT_MS) {
        return 0.0f;
    }
    unsigned long t = sinceStartMs - BYE_BLINK_AT_MS;
    if (t >= BYE_BLINK_MS) {
        return 0.0f;
    }
    // Shut and open again: a triangle peaking halfway through the window.
    float k = (float)t / (float)BYE_BLINK_MS;
    float d = 2.0f * k - 1.0f;
    return 1.0f - (d < 0.0f ? -d : d);
}

constexpr int BYE_HAND_PIVOT_X = 34;
constexpr int BYE_HAND_PIVOT_Y = 78; // the wrist; the hand stands above it

// pivotX/flipX default to BYE's own values, so the plain BYE call site below
// is untouched — FIRST_CONTACT's achievement notification (see
// drawAchievementNotification) is the one caller that overrides both, to
// mirror the same hand onto the right side of the screen instead of
// relocating its own eyes to BYE's own left-hand/right-eyes arrangement,
// which would have meant moving the trophy badge and every other
// achievement's shared eye position to match.
void drawByeHand(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b,
                 int pivotX = BYE_HAND_PIVOT_X, float flipX = BYE_HAND_FLIP_X) {
    float angle = BYE_WAVE_MAX_ANGLE * sin((float)nowMs / BYE_WAVE_PERIOD_MS);
    float sinA = sin(angle);
    float cosA = sin(angle + BYE_HALF_PI); // cos is not wired up in the native shim

    for (int q = 0; q < BYE_HAND_QUAD_COUNT; q++) {
        const HandQuad& quad = BYE_HAND[q];
        float sx[4], sy[4];
        for (int i = 0; i < 4; i++) {
            float lx = quad.x[i] * BYE_HAND_SCALE * flipX;
            float ly = quad.y[i] * BYE_HAND_SCALE;
            // Rotate about the wrist, then place on screen. The y negation is
            // what turns hand-local "up" into the display's downward axis.
            sx[i] = (float)pivotX + (lx * cosA - ly * sinA);
            sy[i] = (float)BYE_HAND_PIVOT_Y - (lx * sinA + ly * cosA);
        }
        fillQuad(display, sx, sy, r, g, b);
    }
}

// BYE puts the face beside the hand: hand on the left, eyes to its right and
// a little smaller than normal. Same rearrangement COFFEE and Game Mode
// already make for their own scenery.
constexpr int BYE_EYE_SIZE = 36;
constexpr int BYE_EYE_GAP = 12;
constexpr int BYE_EYE_Y = 26;
constexpr int BYE_EYES_CENTER_X = 112;


constexpr int MIN_EYE_HEIGHT = 2;

// Fakes a filled rounded rect by cutting a small background-colored
// staircase from each corner. IDisplay only offers a rounded-rect *outline*,
// not a filled one, so this composes what's already there instead of adding
// a new primitive just for this.
// bgR/G/B is what the corner staircase is cut with. Defaulted to black
// because that is the ground in every theme but P2M2, whose notification
// screen draws on R2's light plate — there the cut has to be the plate, or
// each eye picks up four dark specks at its corners instead of looking
// rounded. Same class of bug as the coffee cup's punch-outs, one level
// down, and it only surfaced once notifications put twin eyes on a light
// ground for the first time.
void fillRoundedRect(IDisplay& display, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b,
                     uint8_t bgR = BG_R, uint8_t bgG = BG_G, uint8_t bgB = BG_B) {
    display.fillRect(x, y, w, h, r, g, b);

    if (h < CORNER_MIN_SIZE || w < CORNER_MIN_SIZE) {
        return; // too thin to bother rounding
    }

    for (int row = 0; row < CORNER_ROWS; row++) {
        int cut = CORNER_CUT_WIDTH[row];
        display.fillRect(x, y + row, cut, 1, bgR, bgG, bgB);                   // top-left
        display.fillRect(x + w - cut, y + row, cut, 1, bgR, bgG, bgB);         // top-right
        display.fillRect(x, y + h - 1 - row, cut, 1, bgR, bgG, bgB);           // bottom-left
        display.fillRect(x + w - cut, y + h - 1 - row, cut, 1, bgR, bgG, bgB); // bottom-right
    }
}

// The speech-bubble box behind the message text. Fixed size — sized for the
// full 3-line window regardless of how much text is currently showing —
// rather than shrinking to fit, so it doesn't hop around as text types in.
// `lines` is how many text rows the box has to hold — normally
// MESSAGE_VISIBLE_LINES, more in Game Mode (see STATS_BOX_LINES_*). The box
// always grows upward, since its bottom edge is what's anchored to the frame.
void drawMessageBox(IDisplay& display, uint8_t r, uint8_t g, uint8_t b, int lines = MESSAGE_VISIBLE_LINES) {
    int boxHeight = lines * MESSAGE_LINE_HEIGHT + 2 * MESSAGE_BOX_PADDING_Y;
    int boxX = MESSAGE_BOX_MARGIN_X;
    int boxW = display.width() - 2 * MESSAGE_BOX_MARGIN_X;
    int boxY = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - boxHeight;
    fillRoundedRect(display, boxX, boxY, boxW, boxHeight, r, g, b);
}

// Every greedy word-wrap loop below (drawWrappedMessage and its P2M2
// twin, drawMatrixLog, drawStatsMessage's own inline wrap, and
// drawNotificationText) computes its per-line budget in *columns* but
// cuts/copies the underlying C string by *byte* count. PT-BR accents
// (á é í ó ú ã õ â ê ç) are 2-byte UTF-8 sequences — a 0xC3 lead byte plus
// one continuation byte — that still occupy exactly one column on screen
// (see ST7735PhysicalDisplay.cpp's decodeNextCodepoint/drawText), so a
// forced line break landing precisely between the two leaves both
// fragments undecodable: neither half's byte maps to a glyph, and the
// whole character silently draws as nothing rather than a letter with (or
// even without) its accent. Nudging the cut back one byte whenever it
// would land right after a lone lead byte is enough to dodge that split —
// real continuation-byte scanning isn't needed since this codebase's only
// multi-byte sequences are these 2-byte accents. Backing up to a rescuing
// space (see each loop's own "don't cut a word in half" step) is already
// safe on its own and never needs this: a space can only ever follow a
// complete character in valid UTF-8, never a lone lead byte.
int utf8SafeTake(const char* text, int pos, int take, int remaining) {
    if (take < remaining && take > 0 && (unsigned char)text[pos + take - 1] == 0xC3) {
        take--;
    }
    return take;
}

// Greedy word-wrap into a fixed-height 3-line window, bottom-anchored inside
// the message box: the last line always sits just above the box's bottom
// padding, the block grows upward one line at a time as text is typed, and
// once a 4th line would be needed the oldest visible line scrolls off instead.
void drawWrappedMessage(IDisplay& display, const char* message, uint8_t r, uint8_t g, uint8_t b, int liftPx = 0) {
    int len = (int)strlen(message);
    if (len == 0) {
        return;
    }

    int maxCharsPerLine = (display.width() - 2 * MESSAGE_MARGIN_X) / CHAR_ADVANCE_PX;
    if (maxCharsPerLine > MESSAGE_MAX_LINE_CHARS) {
        maxCharsPerLine = MESSAGE_MAX_LINE_CHARS;
    }
    if (maxCharsPerLine < 1) {
        return;
    }

    int lineStart[MESSAGE_COMPUTE_LINES];
    int lineLength[MESSAGE_COMPUTE_LINES];
    int lineCount = 0;

    int pos = 0;
    while (pos < len && lineCount < MESSAGE_COMPUTE_LINES) {
        int remaining = len - pos;
        int take = (remaining <= maxCharsPerLine) ? remaining : maxCharsPerLine;

        if (take < remaining) {
            // Forced to break mid-window: back up to the last space in it
            // so we don't cut a word in half.
            int breakAt = -1;
            for (int k = take - 1; k >= 0; k--) {
                if (message[pos + k] == ' ') {
                    breakAt = k;
                    break;
                }
            }
            if (breakAt > 0) {
                take = breakAt;
            }
            take = utf8SafeTake(message, pos, take, remaining);
        }

        lineStart[lineCount] = pos;
        lineLength[lineCount] = take;
        lineCount++;

        pos += take;
        while (pos < len && message[pos] == ' ') {
            pos++;
        }
    }

    int visibleStart = (lineCount > MESSAGE_VISIBLE_LINES) ? (lineCount - MESSAGE_VISIBLE_LINES) : 0;
    int visibleCount = lineCount - visibleStart;
    int boxBottom = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - MESSAGE_BOX_PADDING_Y - liftPx;
    int startY = boxBottom - visibleCount * MESSAGE_LINE_HEIGHT;

    char lineBuffer[MESSAGE_MAX_LINE_CHARS + 1];
    for (int i = 0; i < visibleCount; i++) {
        int lineIndex = visibleStart + i;
        int n = lineLength[lineIndex];
        memcpy(lineBuffer, message + lineStart[lineIndex], n);
        lineBuffer[n] = '\0';
        display.drawText(lineBuffer, MESSAGE_MARGIN_X, startY + i * MESSAGE_LINE_HEIGHT, r, g, b);
    }
}

// P2M2's own message renderer: same greedy word-wrap/bottom-anchored/
// scroll-off-the-top layout as drawWrappedMessage above (duplicated rather
// than parameterized — the two draw loops diverge enough, one line at a
// time vs one glyph at a time, that sharing them would need more plumbing
// than just copying the wrap step), except the final draw happens one
// character at a time instead of one line at a time, since each character
// can be sitting at a different point in its own AUREBESH-to-LATIN "reveal
// age" (see AUREBESH_HOLD_MS) independent of its neighbors — and, since
// that same age also picks the character's color, at a different color
// from its neighbors too. lineStart[i]+k
// is that character's index into the *original* message string, which is
// exactly the index TYPING_CHAR_INTERVAL_MS-based reveal timing needs.
void drawWrappedMessageP2M2(IDisplay& display, const char* message,
                              uint8_t alienR, uint8_t alienG, uint8_t alienB,
                              uint8_t latinR, uint8_t latinG, uint8_t latinB,
                              unsigned long typingStartedMs, unsigned long nowMs) {
    int len = (int)strlen(message);
    if (len == 0) {
        return;
    }

    int maxCharsPerLine = (display.width() - 2 * MESSAGE_MARGIN_X) / CHAR_ADVANCE_PX;
    if (maxCharsPerLine > MESSAGE_MAX_LINE_CHARS) {
        maxCharsPerLine = MESSAGE_MAX_LINE_CHARS;
    }
    if (maxCharsPerLine < 1) {
        return;
    }

    int lineStart[MESSAGE_COMPUTE_LINES];
    int lineLength[MESSAGE_COMPUTE_LINES];
    int lineCount = 0;

    int pos = 0;
    while (pos < len && lineCount < MESSAGE_COMPUTE_LINES) {
        int remaining = len - pos;
        int take = (remaining <= maxCharsPerLine) ? remaining : maxCharsPerLine;

        if (take < remaining) {
            int breakAt = -1;
            for (int k = take - 1; k >= 0; k--) {
                if (message[pos + k] == ' ') {
                    breakAt = k;
                    break;
                }
            }
            if (breakAt > 0) {
                take = breakAt;
            }
            take = utf8SafeTake(message, pos, take, remaining);
        }

        lineStart[lineCount] = pos;
        lineLength[lineCount] = take;
        lineCount++;

        pos += take;
        while (pos < len && message[pos] == ' ') {
            pos++;
        }
    }

    int visibleStart = (lineCount > MESSAGE_VISIBLE_LINES) ? (lineCount - MESSAGE_VISIBLE_LINES) : 0;
    int visibleCount = lineCount - visibleStart;
    int boxBottom = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - MESSAGE_BOX_PADDING_Y;
    int startY = boxBottom - visibleCount * MESSAGE_LINE_HEIGHT;

    char glyph[2] = {0, 0};
    for (int i = 0; i < visibleCount; i++) {
        int lineIndex = visibleStart + i;
        int y = startY + i * MESSAGE_LINE_HEIGHT;
        int penX = MESSAGE_MARGIN_X;

        for (int k = 0; k < lineLength[lineIndex]; k++) {
            int globalIndex = lineStart[lineIndex] + k;
            unsigned long revealedAt = typingStartedMs + (unsigned long)globalIndex * TYPING_CHAR_INTERVAL_MS;
            unsigned long age = (nowMs >= revealedAt) ? (nowMs - revealedAt) : 0;
            bool stillAlien = age < AUREBESH_HOLD_MS;
            TextFont font = stillAlien ? TextFont::AUREBESH : TextFont::LATIN;

            // The color flips with the font, on the same per-character
            // clock: a character lands in red Aurebesh and turns white as
            // it resolves into Latin, so the color change reinforces the
            // decoding rather than being a separate effect to follow.
            glyph[0] = message[lineStart[lineIndex] + k];
            display.drawText(glyph, penX, y,
                             stillAlien ? alienR : latinR,
                             stillAlien ? alienG : latinG,
                             stillAlien ? alienB : latinB,
                             font);
            penX += CHAR_ADVANCE_PX;
        }
    }
}

void drawEye(IDisplay& display, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b,
             uint8_t bgR = BG_R, uint8_t bgG = BG_G, uint8_t bgB = BG_B) {
    fillRoundedRect(display, x, y, w, h, r, g, b, bgR, bgG, bgB);
}

// SWEATING's eye: the normal rounded square with its top edge slanted —
// high at the inner corner (nearest the other eye), dropping toward the
// outer one, the raised-inner-brow line that reads as worried. Cut out of
// the finished eye in background color, one row per pixel of slant (same
// "cut a gap from a filled block" trick as the corners), so it costs a
// handful of fillRects rather than one per column. The slant scales with
// the eye's current height, so a blink still closes cleanly to a line.
constexpr float WORRIED_SLANT_FACTOR = 0.24f;

void drawEyeWorried(IDisplay& display, int x, int y, int w, int h, bool isLeftEye,
                    uint8_t r, uint8_t g, uint8_t b,
                    uint8_t bgR = BG_R, uint8_t bgG = BG_G, uint8_t bgB = BG_B) {
    drawEye(display, x, y, w, h, r, g, b, bgR, bgG, bgB);

    int slant = (int)(h * WORRIED_SLANT_FACTOR);
    for (int row = 0; row < slant; row++) {
        // Row 0 is cut almost all the way to the inner edge, the last row
        // barely at all — a straight diagonal from inner-top to outer side.
        int cutW = (int)(w * (1.0f - (row + 0.5f) / slant));
        if (cutW <= 0) {
            continue;
        }
        int cutX = isLeftEye ? x : x + w - cutW; // the outer side is where the lid drops
        display.fillRect(cutX, y + row, cutW, 1, bgR, bgG, bgB);
    }
}

int worriedSlantPx(int h) {
    return (int)(h * WORRIED_SLANT_FACTOR);
}

// SWEATING's sweat drop: a teardrop (pointed top, round bottom) that
// appears beside the outer corner of the right eye and slides down with a
// gravity ease (slow start, speeding up), vanishes for a beat, then starts
// over. Off free-running nowMs rather than an expression start time — it's
// a loop with no "first frame" that matters.
constexpr unsigned long SWEAT_CYCLE_MS = 1900;
constexpr unsigned long SWEAT_SLIDE_MS = 1500; // the rest of the cycle it's hidden
constexpr int SWEAT_DROP_ROWS[] = {1, 1, 3, 3, 5, 5, 5, 5, 3};
constexpr int SWEAT_DROP_HEIGHT = (int)(sizeof(SWEAT_DROP_ROWS) / sizeof(SWEAT_DROP_ROWS[0]));
constexpr int SWEAT_DROP_WIDTH = 5;

// x is the drop's left edge; startY where its tip starts; travelPx how far
// it slides before disappearing.
void drawSweatDrop(IDisplay& display, int x, int startY, int travelPx, unsigned long nowMs,
                   uint8_t r, uint8_t g, uint8_t b) {
    unsigned long t = nowMs % SWEAT_CYCLE_MS;
    if (t >= SWEAT_SLIDE_MS) {
        return;
    }
    float k = (float)t / SWEAT_SLIDE_MS;
    int y = startY + (int)(travelPx * k * k);
    for (int row = 0; row < SWEAT_DROP_HEIGHT; row++) {
        int rowW = SWEAT_DROP_ROWS[row];
        display.fillRect(x + (SWEAT_DROP_WIDTH - rowW) / 2, y + row, rowW, 1, r, g, b);
    }
}

// P2M2's eye shape: a plain filled ellipse (a circle whenever w == h,
// i.e. fully open/not blinking) instead of the usual rounded square — drawn
// as horizontal scanline strips, same "compose it from fillRect" approach
// every other shape in this file already uses, rather than a new IDisplay
// primitive just for one theme. w/h independent (not a single radius) so it
// still squashes into a proper blinking ellipse under the same eyeHeight
// math every other expression already goes through.
void drawEyeCircle(IDisplay& display, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    if (w <= 0 || h <= 0) {
        return;
    }
    float rx = w / 2.0f;
    float ry = h / 2.0f;
    float cy = ry - 0.5f;
    for (int row = 0; row < h; row++) {
        float dy = row - cy;
        float t = 1.0f - (dy * dy) / (ry * ry);
        if (t < 0.0f) {
            continue;
        }
        int halfWidth = (int)(rx * sqrtf(t));
        int stripX = x + (w / 2) - halfWidth;
        int stripW = halfWidth * 2;
        if (stripW < 1) {
            stripW = 1;
        }
        display.fillRect(stripX, y + row, stripW, 1, r, g, b);
    }
}

// P2M2's dome plate: the off-white background, its navy inset panels,
// and the silver vent — everything that never changes with expression,
// blink or look. Drawn before the lens and logic display (see Face::render)
// so those paint on top of it, the same layering drawMessageBox and
// drawWrappedMessage already use.
void drawP2M2Plate(IDisplay& display) {
    display.clear(P2M2_PLATE_R, P2M2_PLATE_G, P2M2_PLATE_B);

    // Left column of navy panels.
    display.fillRect(P2M2_LEFT_PANEL_X, 16, P2M2_LEFT_PANEL_W, 30, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_LEFT_PANEL_X, 50, P2M2_LEFT_PANEL_W, 30, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_LEFT_SMALL_X, 16, P2M2_LEFT_SMALL_W, 14, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_LEFT_SMALL_X, 34, P2M2_LEFT_SMALL_W, 14, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_LEFT_SMALL_X, 52, P2M2_LEFT_SMALL_W, 28, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);

    // The lens's own navy panel, plus a seam down its right edge so it
    // reads as an inset plate rather than a floating rectangle.
    display.fillRect(P2M2_EYE_PANEL_X, P2M2_EYE_PANEL_Y, P2M2_EYE_PANEL_W, P2M2_EYE_PANEL_H, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_EYE_PANEL_X + P2M2_EYE_PANEL_W, P2M2_EYE_PANEL_Y + 6, 4, P2M2_EYE_PANEL_H - 12, P2M2_SEAM_R, P2M2_SEAM_G, P2M2_SEAM_B);

    // Silver vent: a disc with vertical slats cut across it.
    drawEyeCircle(display, P2M2_VENT_CX - P2M2_VENT_R, P2M2_VENT_CY - P2M2_VENT_R,
                  P2M2_VENT_R * 2, P2M2_VENT_R * 2, P2M2_SILVER_R, P2M2_SILVER_G, P2M2_SILVER_B);
    for (int k = -8; k <= 8; k += 3) {
        display.fillRect(P2M2_VENT_CX + k, P2M2_VENT_CY - 9, 1, 18, P2M2_SLAT_R, P2M2_SLAT_G, P2M2_SLAT_B);
    }

    // Navy strips filling the plate below the lamp/vent pair.
    display.fillRect(P2M2_STRIP_X, 58, 48, 9, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
    display.fillRect(P2M2_STRIP_X, 71, 30, 9, P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B);
}

// The photoreceptor lens: a fixed black disc, plus the white glint
// travelling across it. The disc never changes size, shape or color — it
// doesn't blink and it doesn't squint. Blinking lives in the logic display
// instead (see drawP2M2LogicDisplay), which matches the real R2: its eye
// is a static piece of glass, and everything expressive happens in the
// panels. So glintDx/Dy — a reflection sliding across otherwise
// featureless black glass — is the only thing that animates here, and the
// only cue that the lens has turned.
void drawP2M2Lens(IDisplay& display, int glintDx, int glintDy) {
    drawEyeCircle(display, P2M2_EYE_CX - P2M2_EYE_SIZE / 2, P2M2_EYE_CY - P2M2_EYE_SIZE / 2,
                  P2M2_EYE_SIZE, P2M2_EYE_SIZE, P2M2_LENS_R, P2M2_LENS_G, P2M2_LENS_B);

    display.fillRect(P2M2_EYE_CX + P2M2_GLINT_REST_DX + glintDx,
                     P2M2_EYE_CY + P2M2_GLINT_REST_DY + glintDy,
                     P2M2_GLINT_SIZE, P2M2_GLINT_SIZE,
                     P2M2_GLINT_R, P2M2_GLINT_G, P2M2_GLINT_B);
}

// The logic display: P2M2's expression lamp (see the palette comment on
// P2M2_LOGIC_R). A silver bezel with the lamp inside it, the lamp's color
// and brightness both chosen per expression by Face::render.
void drawP2M2LogicDisplay(IDisplay& display, uint8_t r, uint8_t g, uint8_t b, float dim) {
    drawEyeCircle(display, P2M2_LOGIC_CX - P2M2_LOGIC_RADIUS, P2M2_LOGIC_CY - P2M2_LOGIC_RADIUS,
                  P2M2_LOGIC_RADIUS * 2, P2M2_LOGIC_RADIUS * 2, P2M2_SEAM_R, P2M2_SEAM_G, P2M2_SEAM_B);

    int inner = P2M2_LOGIC_RADIUS - 2;
    drawEyeCircle(display, P2M2_LOGIC_CX - inner, P2M2_LOGIC_CY - inner, inner * 2, inner * 2,
                  (uint8_t)(r * dim), (uint8_t)(g * dim), (uint8_t)(b * dim));
}

// FAILED: the eye becomes an "X" instead of the usual rounded square —
// IDisplay has no line primitive, so each diagonal stroke is approximated
// as a row of small square blocks, the same "compose it from fillRect"
// approach the rounded corners already use. Step is half the block size —
// stepping by the full block (as a first pass did) leaves the two diagonals
// just missing each other for a row or two right where they cross in the
// middle, showing up as a thin gap straight through the center of the X.
// Halving the step means consecutive blocks in *each* diagonal overlap, so
// near the crossing the two diagonals always end up either exactly
// coincident or exactly touching — never gapped.
constexpr int EYE_X_BLOCK = 6;
constexpr int EYE_X_STEP = EYE_X_BLOCK / 2;

void drawEyeX(IDisplay& display, int x, int y, int size, uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i + EYE_X_BLOCK <= size; i += EYE_X_STEP) {
        display.fillRect(x + i, y + i, EYE_X_BLOCK, EYE_X_BLOCK, r, g, b);                          // top-left to bottom-right
        display.fillRect(x + size - i - EYE_X_BLOCK, y + i, EYE_X_BLOCK, EYE_X_BLOCK, r, g, b);     // top-right to bottom-left
    }
}

// FINISHED: a "^" per eye (a shallow upward chevron/caret) instead of
// squinting the normal eye shape — a squint alone read as closed/sleepy
// eyes, not a happy "^^". Built the same way as the X above: two short
// diagonal strokes meeting at a peak, each a row of overlapping blocks.
// Shallower and narrower than the full eye box (a real "^" is a low, wide
// peak, not a tall mountain), and self-centers vertically within the eye
// box rather than going through the normal openFactor/eyeTop squint math.
constexpr int EYE_CARET_HEIGHT = 18;
constexpr int EYE_CARET_BLOCK = 6;
constexpr int EYE_CARET_STEP = EYE_CARET_BLOCK / 2;

// scaleToSize shrinks the caret's height and stroke along with the eye
// (relative to the full EYE_SIZE): the fixed 18px/6px caret is drawn for 42px
// eyes and turns into a blob on a 14px one (XP's small eyes).
void drawEyeCaret(IDisplay& display, int x, int y, int size, uint8_t r, uint8_t g, uint8_t b, bool scaleToSize = false) {
    int halfWidth = size / 2;
    int height = EYE_CARET_HEIGHT;
    int block = EYE_CARET_BLOCK;
    if (scaleToSize) {
        height = EYE_CARET_HEIGHT * size / EYE_SIZE;
        block = EYE_CARET_BLOCK * size / EYE_SIZE;
        if (block < 2) block = 2;
    }
    int step = block / 2;
    int caretTop = y + (size - height) / 2;

    for (int dx = 0; dx <= halfWidth; dx += step) {
        int dy = (dx * height) / halfWidth;
        display.fillRect(x + halfWidth - dx - block / 2, caretTop + dy, block, block, r, g, b); // left stroke
        display.fillRect(x + halfWidth + dx - block / 2, caretTop + dy, block, block, r, g, b); // right stroke
    }
}

// THINKING: the eye keeps its normal rounded shape but is sliced into
// horizontal bands, each independently shifted left/right — a "signal
// interference" look, deliberately jarring instead of the eased smoothstep
// motion everything else uses. Face::render has no timers/state of its own
// (see Face.h), so the offsets are derived purely from nowMs and (band, eye)
// via a small hash rather than an evolving random() seed — same nowMs input,
// same picture, every time, which also means both eyes glitch independently
// of each other (their hashes differ) instead of moving in lockstep.
constexpr int GLITCH_BANDS = 5;
constexpr unsigned long GLITCH_INTERVAL_MS = 120; // how often the offsets re-roll
constexpr int GLITCH_MAX_OFFSET_PX = 3;

unsigned long glitchHash(unsigned long tick, int band, int eyeIndex) {
    unsigned long h = tick * 2654435761UL + (unsigned long)band * 40503UL + (unsigned long)eyeIndex * 374761393UL;
    h ^= (h >> 13);
    h *= 2246822519UL;
    h ^= (h >> 16);
    return h;
}

void drawEyeGlitch(IDisplay& display, int x, int y, int w, int h, unsigned long nowMs, int eyeIndex, uint8_t r, uint8_t g, uint8_t b) {
    unsigned long tick = nowMs / GLITCH_INTERVAL_MS;
    int bandHeight = (h + GLITCH_BANDS - 1) / GLITCH_BANDS; // ceil, so only the last band is short
    int drawn = 0;

    for (int band = 0; band < GLITCH_BANDS && drawn < h; band++) {
        int bh = bandHeight;
        if (drawn + bh > h) {
            bh = h - drawn;
        }

        int offset = (int)(glitchHash(tick, band, eyeIndex) % (2 * GLITCH_MAX_OFFSET_PX + 1)) - GLITCH_MAX_OFFSET_PX;
        display.fillRect(x + offset, y + drawn, w, bh, r, g, b);
        drawn += bh;
    }
}

// THINKING in P2M2 replaces the glitch-band eyes above (which lean on
// having two eyes to desync against each other anyway) with an irregular
// stutter of the single eye's own light — R2D2 chattering to itself while
// it works something out. Returns the same 0..1 brightness multiplier
// drawP2M2LogicDisplay's dim takes, so THINKING just feeds the lamp a
// flicker where the normal eased blink would go.
//
// Two nested time scales keep it from settling into one mechanical rhythm:
// a coarse "burst" picks the flicker rate, and within that burst each slot
// hashes to lit / nearly-out / half-lit. Same "no persistent state, derived
// purely from nowMs via a small hash" approach drawEyeGlitch just above and
// drawMatrixRain already use — there's no animation clock to start or stop
// as THINKING comes and goes.
constexpr unsigned long P2M2_THINK_BURST_MS = 700;

float p2m2ThinkingDim(unsigned long nowMs) {
    unsigned long burst = nowMs / P2M2_THINK_BURST_MS;
    unsigned long slotMs = 60 + (glitchHash(burst, 0, 7) % 90); // 60..149ms
    unsigned long pick = glitchHash(nowMs / slotMs, 1, 7) % 100;

    if (pick < 55) {
        return 1.0f;  // lit
    }
    if (pick < 80) {
        return 0.12f; // nearly out
    }
    return 0.5f;      // half-lit, so the stutter isn't a pure on/off square wave
}

// FAILED in P2M2: three hard on/off flashes, then hold lit. Unlike every
// other effect in this file — which loop off nowMs forever and so need no
// start time — this one has to run a fixed number of times and stop, hence
// FaceState::expressionStartedMs (see its comment). Holding lit afterward
// rather than going dark matters because FAILED outlives the flashes:
// Personality keeps it on screen for FACE_OVERRIDE_DURATION_MS (4s), and a
// dark eye for the remainder would read as "asleep", not "error".
constexpr int P2M2_ERROR_FLASH_COUNT = 3;
constexpr unsigned long P2M2_ERROR_FLASH_PERIOD_MS = 260; // one off+on cycle

float p2m2ErrorDim(unsigned long elapsedMs) {
    if (elapsedMs >= P2M2_ERROR_FLASH_COUNT * P2M2_ERROR_FLASH_PERIOD_MS) {
        return 1.0f;
    }
    // Starts dark so the very first frame of FAILED is already a visible
    // change — leading with the lit half would waste the first flash on
    // whatever was already showing.
    unsigned long phase = elapsedMs % P2M2_ERROR_FLASH_PERIOD_MS;
    return (phase < P2M2_ERROR_FLASH_PERIOD_MS / 2) ? 0.0f : 1.0f;
}

// Pushed down out of the fixed top strip the weather/clock badges live in
// (see drawWeatherBadge/drawClockBadge) — this corner's x-range (roughly
// 0-20px) sits to the left of both eyes regardless of expression, so
// there's no risk of colliding with them, only with the new top badges.
constexpr int CORNER_ICON_Y_SHIFT = 14;

// A small eighth note bobbing gently in the corner while the eyes dance.
// The eyes themselves sway together (not out of phase) along a left-up-right
// arc: s sweeps -1..1 left/right, and 1-s*s peaks at the center of that
// sweep and bottoms out at each extreme, so the path arcs upward through the
// middle every time regardless of which way it's currently swinging.
constexpr int DANCE_ARC_X_PX = 8;
constexpr int DANCE_ARC_Y_PX = 5;
constexpr float DANCE_ARC_PERIOD_MS = 250.0f;

// HAPPY borrows FINISHED's caret eyes, so something else has to tell the two
// apart: this gentle bob. Being pleased is an energetic state and being done
// is not, and motion separates them far more clearly at this resolution than
// two slightly different curve shapes ever could. Same "divide nowMs to get
// radians" idiom as DANCE_ARC_PERIOD_MS above — the real period is 2*pi times
// this, so ~440ms per bounce.
constexpr float HAPPY_BOUNCE_PERIOD_MS = 70.0f;
constexpr int HAPPY_BOUNCE_Y_PX = 4;

// The expression icons take an explicit origin rather than hardcoding one,
// because two themes place them very differently: CLASSIC/P2M2 put them
// in the top-left corner with a gentle bob, MATRIX parks them beside the
// eyes, static (see MATRIX_ICON_X/Y). Their own relative offsets are kept
// at the call sites via CORNER_ICON_*_DY so the icons stay aligned with
// each other wherever the group as a whole is placed.
constexpr int CORNER_ICON_X = 8;
constexpr int CORNER_ICON_BOOK_X = 7;
constexpr int CORNER_ICON_GAMEPAD_X = 7;
constexpr int CORNER_ICON_MEETING_X = 7;
constexpr int CORNER_ICON_MUSIC_DY = 18;
constexpr int CORNER_ICON_PLAY_DY = 10;
constexpr int CORNER_ICON_BOOK_DY = 13;
constexpr int CORNER_ICON_GAMEPAD_DY = 11;
constexpr int CORNER_ICON_MEETING_DY = 12;
// Same drawMeetingCameraIcon the MEETING notification uses (see its own
// definition below), just parameterized down to corner-icon scale rather
// than a second drawing function.
constexpr int CORNER_MEETING_CAM_BODY_W = 10;
constexpr int CORNER_MEETING_CAM_BODY_H = 8;
constexpr int CORNER_MEETING_CAM_LENS_W = 5;
// drawHammerIcon's origin is the grip, with the hammer itself extending
// *upward* from it (head held up at rest) — the opposite of BOOK/GAMEPAD/
// MEETING, whose drawn shape sits below their own origin — so this DY sits
// lower than theirs, leaving headroom above for the hammer without
// colliding with the weather/clock badge strip.
constexpr int CORNER_ICON_HAMMER_X = 10;
constexpr int CORNER_ICON_HAMMER_DY = 20;

// The gentle up-down bob CLASSIC/P2M2 give their corner icons. MATRIX
// deliberately doesn't use it — there the icons are steady status lamps
// that pulse in brightness instead (see matrixIconPulse).
int cornerIconBob(unsigned long nowMs, float periodMs, float amplitude) {
    return (int)(sin((float)nowMs / periodMs) * amplitude);
}

void drawMusicNote(IDisplay& display, int baseX, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    display.fillRect(baseX, baseY, 5, 4, r, g, b);          // notehead
    display.fillRect(baseX + 4, baseY - 14, 2, 16, r, g, b); // stem
    display.fillRect(baseX + 6, baseY - 14, 4, 3, r, g, b);  // flag
}

// A right-pointing play triangle in the same corner spot as the music note —
// same "staircase" scanline trick as the eye corners, just built out to a
// full triangle: each row's width traces a flat left edge and a point on the
// right, widest at the vertical middle.
constexpr int PLAY_ROWS = 9;
constexpr int PLAY_ROW_HEIGHT = 2;
constexpr int PLAY_ROW_WIDTH[PLAY_ROWS] = {1, 2, 4, 6, 8, 6, 4, 2, 1};

void drawPlayIcon(IDisplay& display, int baseX, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    for (int row = 0; row < PLAY_ROWS; row++) {
        display.fillRect(baseX, baseY + row * PLAY_ROW_HEIGHT, PLAY_ROW_WIDTH[row], PLAY_ROW_HEIGHT, r, g, b);
    }
}

// A small open book bobbing in the corner while READING — two "pages" with
// a thin background-colored cut down the middle for the spine, the same
// cut-a-gap trick the rounded eye corners use.
void drawBookIcon(IDisplay& display, int baseX, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    display.fillRect(baseX, baseY, 6, 8, r, g, b);      // left page
    display.fillRect(baseX + 7, baseY, 6, 8, r, g, b);  // right page
    display.fillRect(baseX + 6, baseY - 1, 1, 10, BG_R, BG_G, BG_B); // spine gap
}

// A small game controller bobbing in the corner while PLAYING — one solid
// body block with a d-pad cross and two face buttons cut out of it in
// background color, the same "cut a gap from a filled block" trick the eye
// corners and the book's spine gap use, instead of adding new shapes drawn
// on top.
void drawGamepadIcon(IDisplay& display, int baseX, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    display.fillRect(baseX, baseY, 14, 8, r, g, b);       // body
    display.fillRect(baseX - 2, baseY + 4, 3, 3, r, g, b); // left grip
    display.fillRect(baseX + 13, baseY + 4, 3, 3, r, g, b); // right grip

    display.fillRect(baseX + 3, baseY + 2, 1, 4, BG_R, BG_G, BG_B); // d-pad, vertical cut
    display.fillRect(baseX + 1, baseY + 4, 5, 1, BG_R, BG_G, BG_B); // d-pad, horizontal cut

    display.fillRect(baseX + 9, baseY + 2, 2, 2, BG_R, BG_G, BG_B); // face button
    display.fillRect(baseX + 11, baseY + 4, 2, 2, BG_R, BG_G, BG_B); // face button
}

// A hammer forging while a Gradle build runs — a real rotation about the
// grip (the pivot), same technique BYE's waving hand already established
// (see HandQuad/fillQuad above). Two earlier versions were tried and
// rejected on direct feedback: a plain vertical translation (the head
// sliding up and down onto a fixed nail) read as a piston, not a swing; a
// 0->90-degree rotation with the head hanging *down* at rest also read as
// pounding straight down. What was actually wanted: the head held **up** at
// rest (like actually holding a hammer), swinging down only partway to a
// diagonal for the strike, never past horizontal into "pointing down".
// Local coordinates now match BYE_HAND's own convention exactly (x right, y
// **up** from the grip), so angle 0 already holds the head straight up with
// no extra offset needed.
//
// A first attempt at matching the reference split the head into two thin
// tapered flanges (a claw and a poll) — rendered and previewed, it came out
// as a spindly disconnected "Y", not a hammer, since two 1-2px-wide slivers
// don't read as anything at this icon scale. Back to a single **solid**
// head block, like the reference's own thick silhouette, just skewed
// (wider on the poll side than the claw side) instead of a symmetric T, so
// the asymmetry the reference has still comes through without sacrificing
// legibility.
constexpr int HAMMER_QUAD_COUNT = 2;
const HandQuad HAMMER_SHAPE[HAMMER_QUAD_COUNT] = {
    // handle, running from the grip up toward the head — thinned back down
    // a bit from the earlier "thicker" pass, per direct feedback.
    {{-1.5f, 1.5f, 1.5f, -1.5f}, {0.0f, 0.0f, 12.0f, 12.0f}},
    // head — a plain axis-aligned bar, asymmetric left/right: a short claw
    // on one side, a longer striking face on the other. The previous three
    // passes all tried a *tapered* quad (near pair narrow, far pair wide)
    // and each one came out reading as a single wedge pointing at whichever
    // corner had the largest coordinates — verified by rendering the quad's
    // four corners in isolation, each in its own color, which is what
    // finally showed the near/far pairing was never what actually
    // determined the silhouette: a plain rectangle has no such ambiguity,
    // since both ends are flat regardless of which corner is which.
    // Mirrored in x — pairs with the negated angle in drawHammerIcon below;
    // mirroring only one of the two (tried both ways, each reported
    // directly) either left the swing direction wrong or the shape's own
    // asymmetry facing the wrong way relative to the swing.
    // y reverted to its original 11..15 (height/thickness) -- only x (reach)
    // and the overall HAMMER_SCALE below shrank from the oversized pass;
    // the y bump that snuck in alongside that shrink was the same "touched
    // height instead of the requested axis" mistake as before, reported
    // directly again.
    // x (reach) trimmed a bit further, then the claw side (the back, short
    // reach) given a bit more of its own back -- y still untouched.
    {{-5.0f, 7.0f, 7.0f, -5.0f}, {11.0f, 11.0f, 15.0f, 15.0f}},
};
// Reduced from 0.85 -- the rectangular head's reach, on top of that scale,
// read as way too big next to the eye, reported directly.
constexpr float HAMMER_SCALE = 0.65f;

// Unlike cornerIconBob's gentle sine, a real swing spends most of its time
// on a slow recovery back to raised and only an instant actually striking —
// the mirror image of a sine wave, so this gets its own piecewise easing.
// 0 = raised straight up (rest), max = tipped over to a diagonal (the
// strike) — deliberately less than 90 degrees, so the head is always
// somewhere between "straight up" and "sideways", never dipping toward
// "pointing down".
constexpr unsigned long HAMMER_STRIKE_PERIOD_MS = 900;
constexpr float HAMMER_STRIKE_RISE_FRACTION = 0.65f; // fraction of the cycle spent recovering upward, not striking
constexpr float HAMMER_SWING_MIN_ANGLE = 0.0f;     // straight up
constexpr float HAMMER_SWING_MAX_ANGLE = 0.7854f;  // 45 degrees off vertical -- the strike

float hammerSwingAngle(unsigned long nowMs) {
    unsigned long t = nowMs % HAMMER_STRIKE_PERIOD_MS;
    float phase = (float)t / (float)HAMMER_STRIKE_PERIOD_MS; // 0..1
    if (phase < HAMMER_STRIKE_RISE_FRACTION) {
        // Slow recovery: swing back up from the diagonal strike to raised.
        float riseProgress = phase / HAMMER_STRIKE_RISE_FRACTION;
        return HAMMER_SWING_MAX_ANGLE - (HAMMER_SWING_MAX_ANGLE - HAMMER_SWING_MIN_ANGLE) * riseProgress;
    }
    // Fast strike: swing down from raised to the diagonal.
    float strikeProgress = (phase - HAMMER_STRIKE_RISE_FRACTION) / (1.0f - HAMMER_STRIKE_RISE_FRACTION);
    return HAMMER_SWING_MIN_ANGLE + (HAMMER_SWING_MAX_ANGLE - HAMMER_SWING_MIN_ANGLE) * strikeProgress;
}

// pivotX/pivotY is the grip (the one fixed point — the hand holding the
// handle). No separate anvil/nail prop here — the earlier version's fixed
// strike target no longer matches what this motion actually depicts (a
// hammer being raised and dropped, not a piston hitting a point), so the
// swing itself carries the whole idea.
void drawHammerIcon(IDisplay& display, int pivotX, int pivotY, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    // Negated together with HAMMER_SHAPE's own x-mirror above — that pairing
    // is what actually produces a clean full mirror of the original swing
    // (verified algebraically, not just by eye): negating only the angle
    // flipped the swing but left the head's asymmetry facing the old way,
    // and mirroring only the shape while leaving the angle alone produced a
    // different, visibly wrong motion, not a mirror at all.
    float angle = -hammerSwingAngle(nowMs);
    float sinA = sin(angle);
    float cosA = sin(angle + 1.5708f); // cos is not wired up in the native shim, see drawByeHand

    for (int q = 0; q < HAMMER_QUAD_COUNT; q++) {
        const HandQuad& quad = HAMMER_SHAPE[q];
        float sx[4], sy[4];
        for (int i = 0; i < 4; i++) {
            float lx = quad.x[i] * HAMMER_SCALE;
            float ly = quad.y[i] * HAMMER_SCALE;
            sx[i] = (float)pivotX + (lx * cosA - ly * sinA);
            sy[i] = (float)pivotY - (lx * sinA + ly * cosA);
        }
        fillQuad(display, sx, sy, r, g, b);
    }
}

// COFFEE: a mug (saucer + hollowed-out body + a handle stub, same
// "cut a gap from a filled block" trick as the book/gamepad above) sitting
// in the right side of the frame — mirrors where the eyes shrink and pin to
// the left (see Face::render) — with three steam wisps that rise and sway
// on a continuous loop, unlike every other icon's bounded bob/sway, since
// this one has to keep animating for as long as the message stays up
// instead of settling back to a resting position.
constexpr int COFFEE_CUP_X = 116;
constexpr int COFFEE_CUP_Y = 58;
constexpr int COFFEE_CUP_WIDTH = 20;
constexpr int COFFEE_CUP_HEIGHT = 16;
constexpr int COFFEE_STEAM_COUNT = 3;
constexpr unsigned long COFFEE_STEAM_CYCLE_MS = 1400; // one wisp's full rise-and-loop
constexpr int COFFEE_STEAM_RISE_PX = 18;

// Geometry is parameterized rather than reading COFFEE_CUP_* directly
// because the notification screen draws this same cup at roughly double
// size in the middle of the frame (see drawCoffeeNotification). The corner
// call site passes exactly the constants this used to hardcode, so the
// in-frame icon is unchanged. Proportions that read as "a mug" — the rim
// inset, the handle, the wisp spacing — scale off the passed width/height
// instead of being fixed pixel counts.
// bgR/G/B is the color the hollow punch-outs are filled with. It's a
// parameter rather than BG_R/G/B because P2M2 doesn't draw on black: its
// ground is R2's off-white plate, and punching the mug's interior and the
// handle's gap in black there left two black holes in the cup instead of an
// open mug. A real bug, fixed once. Every other theme passes the black it
// already had.
void drawCoffeeCupAt(IDisplay& display, unsigned long nowMs, int cupX, int cupY, int cupW, int cupH,
                     int steamRisePx, uint8_t r, uint8_t g, uint8_t b,
                     uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int wall = (cupW >= 32) ? 4 : 2;        // rim/wall thickness
    int saucerH = (cupH >= 28) ? 3 : 2;
    int handleW = (cupW >= 32) ? 7 : 4;
    int handleH = (cupH >= 28) ? 16 : 8;

    // Saucer, then the cup body, hollowed out on top so it reads as an open
    // mug rather than a solid block.
    display.fillRect(cupX - wall, cupY + cupH, cupW + 2 * wall, saucerH, r, g, b);
    display.fillRect(cupX, cupY, cupW, cupH, r, g, b);
    display.fillRect(cupX + wall / 2, cupY + wall - 1, cupW - wall, cupH - wall, bgR, bgG, bgB);

    // Handle: a closed loop on the cup's right edge, hollowed out from the
    // top, bottom and right but left open where it meets the body.
    //
    // The inner cut used to start at cupX + cupW + 1 with width handleW - 1,
    // which put its right edge exactly on the outer block's right edge --
    // erasing the whole right wall, so the "handle" was really just a top
    // and a bottom prong with nothing joining them. A real bug, fixed once:
    // the cut is now inset by handleT on that side too, which is what
    // actually closes the loop.
    int handleT = (cupW >= 32) ? 3 : 2; // stroke thickness of the loop
    display.fillRect(cupX + cupW, cupY + wall - 1, handleW, handleH, r, g, b);
    display.fillRect(cupX + cupW, cupY + wall - 1 + handleT,
                     handleW - handleT, handleH - 2 * handleT, bgR, bgG, bgB);

    // Three wisps, evenly staggered in phase so they never all rise/fade in
    // lockstep, each drifting up and gently side to side as it climbs.
    int wispSize = (cupW >= 32) ? 3 : 2;
    int wispSpacing = cupW / (COFFEE_STEAM_COUNT + 1);
    for (int i = 0; i < COFFEE_STEAM_COUNT; i++) {
        unsigned long phaseOffset = (unsigned long)i * (COFFEE_STEAM_CYCLE_MS / COFFEE_STEAM_COUNT);
        unsigned long t = (nowMs + phaseOffset) % COFFEE_STEAM_CYCLE_MS;
        float progress = (float)t / (float)COFFEE_STEAM_CYCLE_MS; // 0..1 rise, then loops
        int riseY = (int)(progress * (float)steamRisePx);
        int sway = (int)(sin(progress * 6.2832f * 2.0f) * (cupW >= 32 ? 3.0f : 2.0f));
        int sx = cupX + wispSpacing * (i + 1) - wispSize / 2 + sway;
        int sy = cupY - 3 - riseY;
        display.fillRect(sx, sy, wispSize, wispSize, r, g, b);
    }
}

void drawCoffeeCup(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    drawCoffeeCupAt(display, nowMs, COFFEE_CUP_X, COFFEE_CUP_Y, COFFEE_CUP_WIDTH, COFFEE_CUP_HEIGHT,
                    COFFEE_STEAM_RISE_PX, r, g, b, BG_R, BG_G, BG_B);
}


// Persistent top-corner badges (weather top-left, clock top-right) — unlike
// every icon above, these don't depend on state.expression at all, so they
// live in their own fixed strip (roughly y=0-13) rather than the corner
// spot the expression icons use (which starts at CORNER_ICON_Y_SHIFT to
// stay clear of this strip). See PROTOCOL.md's WEATHER/TIME commands.
constexpr int TOP_BADGE_MARGIN = 2;

// Small cloud silhouette shared by every condition except CLEAR (no cloud —
// just a sun/moon) and FOG (just haze lines, no cloud outline).
void drawWeatherCloud(IDisplay& display, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    display.fillRect(x, y + 3, 10, 4, r, g, b);
    display.fillRect(x + 2, y + 1, 6, 3, r, g, b);
}

// CLEAR at night swaps the sun disc for a crescent: same filled disc, then a
// second disc cut out of it in background color, offset up-right so what's
// left reads as a crescent rather than a smaller sun.
void drawWeatherMoon(IDisplay& display, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    fillRoundedRect(display, x + 1, y + 1, 8, 8, r, g, b);
    fillRoundedRect(display, x + 3, y - 1, 8, 8, BG_R, BG_G, BG_B);
    // The cut leaves a sharp 90-degree reflex corner where the crescent's
    // two arms meet, reading as a blocky "L" rather than a curve — filling
    // the notch right at that corner (not floating in the cut's middle)
    // rounds it into a proper crescent silhouette.
    display.fillRect(x + 3, y + 5, 2, 2, r, g, b);
}

// True from 18:00 up to (not including) 06:00, based on the hour of the last
// TIME command Core received — see FaceState's comment on why Core has to be
// told rather than knowing the time itself. No TIME yet: default to day/sun.
bool isNightHour(const char* timeText) {
    if (timeText == nullptr || timeText[0] == '\0') {
        return false;
    }
    int hour = (int)strtol(timeText, nullptr, 10);
    return hour >= 18 || hour < 6;
}

void drawWeatherIcon(IDisplay& display, int x, int y, WeatherCondition condition, bool isNight, uint8_t r, uint8_t g, uint8_t b) {
    switch (condition) {
        case WeatherCondition::CLEAR:
            if (isNight) {
                drawWeatherMoon(display, x, y, r, g, b);
            } else {
                fillRoundedRect(display, x + 1, y + 1, 8, 8, r, g, b);
            }
            break;

        case WeatherCondition::CLOUDY:
            drawWeatherCloud(display, x, y + 1, r, g, b);
            break;

        case WeatherCondition::RAIN:
            drawWeatherCloud(display, x, y, r, g, b);
            display.fillRect(x + 1, y + 8, 1, 2, r, g, b);
            display.fillRect(x + 4, y + 8, 1, 2, r, g, b);
            display.fillRect(x + 7, y + 8, 1, 2, r, g, b);
            break;

        case WeatherCondition::STORM:
            drawWeatherCloud(display, x, y, r, g, b);
            display.fillRect(x + 3, y + 7, 2, 2, r, g, b);
            display.fillRect(x + 5, y + 9, 2, 2, r, g, b);
            break;

        case WeatherCondition::SNOW:
            drawWeatherCloud(display, x, y, r, g, b);
            display.fillRect(x + 1, y + 8, 2, 2, r, g, b);
            display.fillRect(x + 5, y + 9, 2, 2, r, g, b);
            display.fillRect(x + 8, y + 8, 2, 2, r, g, b);
            break;

        case WeatherCondition::FOG:
            display.fillRect(x, y + 1, 10, 2, r, g, b);
            display.fillRect(x + 1, y + 4, 8, 2, r, g, b);
            display.fillRect(x, y + 7, 10, 2, r, g, b);
            break;
    }
}

void drawWeatherBadge(IDisplay& display, int tempC, WeatherCondition condition, const char* timeText, uint8_t r, uint8_t g, uint8_t b) {
    drawWeatherIcon(display, TOP_BADGE_MARGIN, TOP_BADGE_MARGIN, condition, isNightHour(timeText), r, g, b);

    char buf[8];
    snprintf(buf, sizeof(buf), "%dC", tempC);
    display.drawText(buf, TOP_BADGE_MARGIN + 13, TOP_BADGE_MARGIN + 2, r, g, b);
}

void drawClockBadge(IDisplay& display, const char* timeText, uint8_t r, uint8_t g, uint8_t b) {
    int textWidth = (int)strlen(timeText) * CHAR_ADVANCE_PX;
    int x = display.width() - TOP_BADGE_MARGIN - textWidth;
    display.drawText(timeText, x, TOP_BADGE_MARGIN + 2, r, g, b);
}

// Mood badge (see Mood in Face.h): a little robot battery centred in the
// strip between the weather and clock badges — full (4 cells) while
// ANIMADO, half (2) at FIM_DE_DIA, one cell blinking slowly when CANSADO,
// like a battery asking for a charger. The outline is four rects rather
// than a fill hollowed out in background colour, so it works on P2M2's
// light plate too.
constexpr int MOOD_BATTERY_W = 20;
constexpr int MOOD_BATTERY_H = 9;
constexpr int MOOD_BATTERY_NUB_W = 2;
constexpr int MOOD_BATTERY_CELLS = 4;
constexpr unsigned long MOOD_LOW_BLINK_CYCLE_MS = 1600;
constexpr unsigned long MOOD_LOW_BLINK_ON_MS = 900;

constexpr int MOOD_BATTERY_TOTAL_W = MOOD_BATTERY_W + MOOD_BATTERY_NUB_W;

void drawMoodBattery(IDisplay& display, int x, int y, Mood mood, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    if (mood == Mood::NONE) {
        return;
    }

    display.fillRect(x, y, MOOD_BATTERY_W, 1, r, g, b);
    display.fillRect(x, y + MOOD_BATTERY_H - 1, MOOD_BATTERY_W, 1, r, g, b);
    display.fillRect(x, y, 1, MOOD_BATTERY_H, r, g, b);
    display.fillRect(x + MOOD_BATTERY_W - 1, y, 1, MOOD_BATTERY_H, r, g, b);
    display.fillRect(x + MOOD_BATTERY_W, y + 2, MOOD_BATTERY_NUB_W, MOOD_BATTERY_H - 4, r, g, b);

    int cells = MOOD_BATTERY_CELLS;
    if (mood == Mood::FIM_DE_DIA) {
        cells = 2;
    } else if (mood == Mood::CANSADO) {
        cells = (nowMs % MOOD_LOW_BLINK_CYCLE_MS) < MOOD_LOW_BLINK_ON_MS ? 1 : 0;
    }
    // 1px gap between the outline and the cells, 1px between cells.
    int cellW = (MOOD_BATTERY_W - 4 - (MOOD_BATTERY_CELLS - 1)) / MOOD_BATTERY_CELLS;
    for (int i = 0; i < cells; i++) {
        display.fillRect(x + 2 + i * (cellW + 1), y + 2, cellW, MOOD_BATTERY_H - 4, r, g, b);
    }
}

void drawMoodBadge(IDisplay& display, Mood mood, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    drawMoodBattery(display, (display.width() - MOOD_BATTERY_TOTAL_W) / 2, TOP_BADGE_MARGIN + 1,
                    mood, nowMs, r, g, b);
}

// READING: eyes sweep left-to-right slowly (tracking across a line of
// text), then snap back to the start quickly (jumping to the next line) —
// deliberately asymmetric, unlike the MUSIC dance's even side-to-side sway.
// s still ends up in -1..1, same as the dance arc, just via a sawtooth
// instead of a sine.
constexpr int READING_SWEEP_X_PX = 12;
// Durations are independent (not a period split into a fraction) so the
// sweep can be tuned slower without also dragging the snap-back out.
constexpr float READING_LINE_DURATION_MS = 1600.0f; // slow left-to-right sweep across the "line"
constexpr float READING_SNAP_DURATION_MS = 180.0f;  // fast return to the start, like jumping to the next line
constexpr float READING_SWEEP_PERIOD_MS = READING_LINE_DURATION_MS + READING_SNAP_DURATION_MS;

float readingSweep(unsigned long nowMs) {
    float t = fmodf((float)nowMs, READING_SWEEP_PERIOD_MS);

    if (t < READING_LINE_DURATION_MS) {
        float lineT = t / READING_LINE_DURATION_MS;          // 0..1 across the slow sweep
        float eased = lineT * lineT * (3.0f - 2.0f * lineT); // smoothstep: eases into and out of the sweep
        return -1.0f + 2.0f * eased;                          // -1 (left) -> 1 (right)
    }

    float snapT = (t - READING_LINE_DURATION_MS) / READING_SNAP_DURATION_MS; // 0..1 across the fast snap
    return 1.0f - 2.0f * snapT;                                               // 1 (right) -> -1 (left), abruptly
}

// Three "Z"s drifting up and to the right from the right eye, each gently
// bobbing out of phase with the others, while asleep.
void drawSleepZzz(IDisplay& display, int rightEyeX, int eyeSize, int eyeTop, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    constexpr int ZZZ_COUNT = 3;
    constexpr int ZZZ_STEP_X = 8;
    constexpr int ZZZ_STEP_Y = 8;

    for (int i = 0; i < ZZZ_COUNT; i++) {
        float phase = (float)nowMs / 300.0f + (float)i * 1.4f;
        int bob = (int)(sin(phase) * 2.0f);
        int zx = rightEyeX + eyeSize - 4 + i * ZZZ_STEP_X;
        int zy = eyeTop - 12 - i * ZZZ_STEP_Y + bob;
        display.drawText("Z", zx, zy, r, g, b);
    }
}

// THINKING/SLEEPING's rain: while MATRIX is active and Core is THINKING or
// SLEEPING, the console log's region is swapped for a "digital rain" of
// characters rising through it instead — messages come back the instant
// either one clears, since resolveExpression falls through to whatever's
// next (see Personality.cpp) and Face::render just goes back to calling
// drawMatrixLog every frame from then on, same as any other foreground
// expression's icon disappearing. There's no animation-start/stop state to
// track here at all: like drawEyeGlitch, this is driven purely off nowMs.
constexpr int MATRIX_RAIN_COLUMN_SPACING_PX = 12; // two glyph-widths apart, so columns read as distinct streams instead of smearing into a solid block
constexpr unsigned long MATRIX_RAIN_TICK_MS = 90; // base speed a column's head advances one row at — deliberately not GLITCH_INTERVAL_MS, so the eyes and the rain don't move in lockstep
constexpr int MATRIX_RAIN_TRAIL_LEN = 3; // characters drawn per column below the head, standing in for a fading trail — this display can't dim per-glyph once RecoloringDisplay has flattened every color to the same green
const char MATRIX_RAIN_CHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr int MATRIX_RAIN_CHAR_COUNT = sizeof(MATRIX_RAIN_CHARS) - 1; // - the string's own null terminator

// Same small hash shape as drawEyeGlitch's glitchHash, just taking two seeds
// instead of three — kept separate rather than reused so the rain's timing
// doesn't accidentally correlate with the eyes' glitch bands.
unsigned long matrixRainHash(unsigned long a, unsigned long b) {
    unsigned long h = a * 2654435761UL + b * 40503UL;
    h ^= (h >> 13);
    h *= 2246822519UL;
    h ^= (h >> 16);
    return h;
}

// topY/bottomY bound the same region drawMatrixLog would otherwise draw
// into (see Face::render's call site) — the rain replaces the log there,
// it doesn't add a new region of its own.
// r/g/b default to MSG_R/G/B (this call's original behavior, relying on
// MATRIX's own RecoloringDisplay to flatten it to green) — AI_OVERLOAD's
// achievement notification (see drawAchievementNotification) is the one
// caller that passes its own ink color explicitly, since that notification
// draws straight onto the raw display with no recoloring decorator to lean
// on.
void drawMatrixRain(IDisplay& display, unsigned long nowMs, int topY, int bottomY,
                    uint8_t r = MSG_R, uint8_t g = MSG_G, uint8_t b = MSG_B) {
    int rowCount = (bottomY - topY) / MESSAGE_LINE_HEIGHT;
    if (rowCount < 1) {
        return;
    }

    // A trailing MATRIX_RAIN_TRAIL_LEN rows of run-in space below the
    // visible bottom (and, symmetrically, run-out space above the visible
    // top once headRow goes negative) is what makes each column's trail
    // enter from the bottom edge and exit off the top instead of just
    // popping in/out at the region's boundary.
    unsigned long cycle = (unsigned long)(rowCount + MATRIX_RAIN_TRAIL_LEN);

    char glyph[2] = {0, 0};
    int columnCount = display.width() / MATRIX_RAIN_COLUMN_SPACING_PX;
    for (int col = 0; col < columnCount; col++) {
        unsigned long colSeed = matrixRainHash((unsigned long)col, 0);
        // Each column ticks at its own speed and phase (both hashed from
        // the column index) so columns don't all rise in lockstep.
        unsigned long tickMs = MATRIX_RAIN_TICK_MS + (colSeed % MATRIX_RAIN_TICK_MS);
        unsigned long tick = nowMs / tickMs;
        unsigned long phase = (tick + matrixRainHash((unsigned long)col, 1)) % cycle;
        // phase counts up over time; headRow counts down from it, so the
        // head rises (decreasing row = higher on screen) as time passes,
        // then wraps back below the bottom edge once phase resets to 0.
        int headRow = (int)cycle - 1 - (int)phase;

        for (int t = 0; t < MATRIX_RAIN_TRAIL_LEN; t++) {
            int row = headRow - t;
            if (row < 0 || row >= rowCount) {
                continue;
            }
            unsigned long charHash = matrixRainHash((unsigned long)col, phase - (unsigned long)t);
            glyph[0] = MATRIX_RAIN_CHARS[charHash % MATRIX_RAIN_CHAR_COUNT];
            int x = col * MATRIX_RAIN_COLUMN_SPACING_PX;
            int y = topY + row * MESSAGE_LINE_HEIGHT;
            display.drawText(glyph, x, y, r, g, b);
        }
    }
}

// "> " prompt prefix — only the first physical line of each raw log entry
// gets one; a wrapped continuation of the same entry is still the same
// message, not a new prompt, so it draws flush left with no prefix.
constexpr int MATRIX_LOG_LINE_PREFIX_CHARS = 2;

// Upper bound on physical (wrapped) lines a single raw entry can produce —
// MATRIX_LOG_LINE_CAPACITY chars can never wrap into more than this many
// lines at any width this display could plausibly have (sized for its
// intended 3, plus headroom for a pathological run of short space-separated
// words forcing extra early breaks), so a fixed-size local array (no heap,
// no dynamic growth — same constraint every other buffer in this file works
// under) is safe.
constexpr int MATRIX_LOG_MAX_WRAPPED_PER_ENTRY = 5;
constexpr int MATRIX_LOG_MAX_WRAPPED_LINES = MATRIX_LOG_LINES * MATRIX_LOG_MAX_WRAPPED_PER_ENTRY;

// MATRIX's scrolling console log — each raw entry from Personality's _log
// (capped at MATRIX_LOG_LINE_CAPACITY chars there) is greedy word-wrapped
// here to fit the screen width, same approach drawWrappedMessage already
// uses for the normal message box: this used to draw one raw entry per
// line unwrapped, which ran text for any message longer than a screen-width
// off the right edge — invisible, not just cut off — instead of showing it.
// Wrapping is purely a rendering concern (Personality doesn't need to know
// about it), so it happens here rather than changing what gets stored.
// Physical lines are top-anchored and oldest-first same as before; once
// there isn't room for all of them above maxBottomY (the eyes' pinned
// position), the oldest ones scroll off — same "oldest line drops off"
// idea drawWrappedMessage uses for a single message, just applied to the
// whole log instead of one entry.
// MATRIX's two log tabs (see Personality's _foregroundLog/_backgroundLog).
// The header names both and brackets whichever is live, so it's obvious at a
// glance that the other one still exists and is holding its own history —
// with only the active tab's lines on screen, a bare switch would otherwise
// look like the log had simply been wiped. Costs one of the log's visible
// lines, which is why MATRIX_LOG_FIRST_LINE_Y (not MATRIX_LOG_TOP_Y) is
// where the entries themselves start.
// Three tabs at 6px per character: the longest of these is 20 chars = 120px,
// comfortably inside the 160px frame.
constexpr const char* MATRIX_TAB_AI_ACTIVE = "[IA] MIDIA MONITOR";
constexpr const char* MATRIX_TAB_MEDIA_ACTIVE = "IA [MIDIA] MONITOR";
constexpr const char* MATRIX_TAB_MONITOR_ACTIVE = "IA MIDIA [MONITOR]";
constexpr int MATRIX_LOG_FIRST_LINE_Y = MATRIX_LOG_TOP_Y + MESSAGE_LINE_HEIGHT;

void drawMatrixTabHeader(IDisplay& display, LogTab tab) {
    const char* header = MATRIX_TAB_AI_ACTIVE;
    if (tab == LogTab::MEDIA) {
        header = MATRIX_TAB_MEDIA_ACTIVE;
    } else if (tab == LogTab::MONITOR) {
        header = MATRIX_TAB_MONITOR_ACTIVE;
    }
    display.drawText(header, MATRIX_LOG_X, MATRIX_LOG_TOP_Y, MSG_R, MSG_G, MSG_B);
}

// Game Mode's machine stats, laid out as two lines that fit the 160px frame
// at 6px per character: "CPU  25%  53C" is 13 chars = 78px, so even the
// widest realistic reading leaves room to spare.
//
// A field the PC app couldn't source arrives as -1 (see FaceState::hasStats)
// and prints as "--". That distinction is the whole point of carrying -1
// instead of 0: a CPU sitting at 0 C is a reading nobody should believe,
// while a dash plainly says "no source for this", which on most machines is
// what the CPU temperature genuinely is (see SystemStatsMonitor on the PC
// side for why that one is uniquely hard to get).
constexpr int STATS_LINE_CAPACITY = 24;

// suffix = '\0' means "just the number, no unit" — FPS is a plain count, not
// a load percentage or a temperature, so it gets neither '%' nor 'C'.
void formatStatValue(char* out, size_t size, int value, char suffix) {
    if (value < 0) {
        snprintf(out, size, "--");
    } else if (suffix == '\0') {
        snprintf(out, size, "%d", value);
    } else {
        snprintf(out, size, "%d%c", value, suffix);
    }
}

// Fills `line` with one "LABEL load temp" row. withTemp = false omits the
// temperature column entirely, which is how RAM — which has no temperature to
// show at all, as opposed to one that couldn't be read — shares this
// formatter with CPU and GPU. That's a different thing from a -1 temperature,
// which does print, as "--". loadSuffix defaults to '%' for CPU/GPU/RAM's own
// load percentage; FPS reuses this same formatter with loadSuffix = '\0' and
// withTemp = false, since it's neither a percentage nor paired with a
// temperature.
void formatStatsLine(char* line, size_t size, const char* label, int loadValue, int tempC, bool withTemp, char loadSuffix = '%') {
    char loadText[8];
    formatStatValue(loadText, sizeof(loadText), loadValue, loadSuffix);

    if (!withTemp) {
        snprintf(line, size, "%s %s", label, loadText);
        return;
    }

    char tempText[8];
    formatStatValue(tempText, sizeof(tempText), tempC, 'C');
    snprintf(line, size, "%s %s %s", label, loadText, tempText);
}

// Game Mode's stats for the themes that have no console log to put them in
// (CLASSIC and P2M2): the normal message box, but holding the game's name
// and the machine's load instead of a typed message.
//
// Drawn directly rather than routed through the message system on purpose.
// A message there types itself in one character at a time and then expires,
// which is right for something said once and wrong for a readout replaced
// every couple of seconds — it would retype the whole thing on every STATS,
// and the numbers would never sit still long enough to read. Bypassing that
// is also what keeps it permanently open with no expiry to fight.
//
// gridLayout picks which of the two stat layouts below this call draws —
// true for CLASSIC's 2x2 FPS/RAM-over-CPU/GPU grid, false for P2M2's
// original one-per-row CPU/GPU/RAM list (see the STATS_GRID_ROWS comment
// above for why only CLASSIC gets the grid).
void drawStatsMessage(IDisplay& display, const FaceState& state, int boxLines, bool gridLayout) {
    drawMessageBox(display, MSG_BOX_R, MSG_BOX_G, MSG_BOX_B, boxLines);

    int statsRows = gridLayout ? STATS_GRID_ROWS : STATS_ROWS;
    int boxBottom = display.height() - MESSAGE_BOX_MARGIN_BOTTOM - MESSAGE_BOX_PADDING_Y;
    // The readings are bottom-anchored so they never move as the game's name
    // wraps to a different height; the name fills whatever is left above them.
    int statsTop = boxBottom - statsRows * MESSAGE_LINE_HEIGHT;
    int nameLines = boxLines - statsRows;

    int maxChars = (display.width() - 2 * MESSAGE_MARGIN_X) / CHAR_ADVANCE_PX;
    if (maxChars > MESSAGE_MAX_LINE_CHARS) {
        maxChars = MESSAGE_MAX_LINE_CHARS;
    }

    // The game's name arrives as the background tier's own message
    // ("Jogando X"), so nothing extra had to be plumbed through for it. Same
    // greedy word-wrap the message box and the MATRIX log already use, capped
    // at the rows available above the numbers.
    char buffer[MESSAGE_MAX_LINE_CHARS + 1];
    if (state.message != nullptr && state.message[0] != '\0' && maxChars > 0) {
        int len = (int)strlen(state.message);
        int pos = 0;
        int y = boxBottom - boxLines * MESSAGE_LINE_HEIGHT;

        for (int line = 0; line < nameLines && pos < len; line++) {
            int remaining = len - pos;
            int take = (remaining <= maxChars) ? remaining : maxChars;

            if (take < remaining) {
                // Back up to the last space in the window so a word isn't cut
                // in half — unless there isn't one, in which case a hard break
                // beats dropping the rest of the name.
                int breakAt = -1;
                for (int k = take - 1; k >= 0; k--) {
                    if (state.message[pos + k] == ' ') {
                        breakAt = k;
                        break;
                    }
                }
                if (breakAt > 0) {
                    take = breakAt;
                }
                take = utf8SafeTake(state.message, pos, take, remaining);
            }

            memcpy(buffer, state.message + pos, take);
            buffer[take] = '\0';
            display.drawText(buffer, MESSAGE_MARGIN_X, y, MSG_R, MSG_G, MSG_B);
            y += MESSAGE_LINE_HEIGHT;

            pos += take;
            while (pos < len && state.message[pos] == ' ') {
                pos++;
            }
        }
    }

    char left[STATS_LINE_CAPACITY];
    if (gridLayout) {
        // CLASSIC's 2x2 grid — FPS/RAM over CPU/GPU. FPS and RAM share a row
        // (neither has a temperature to show), same as CPU and GPU do on the
        // row below. P2M2 never reaches this branch, so its own lack of
        // room for FPS is untouched.
        char right[STATS_LINE_CAPACITY];

        formatStatsLine(left, sizeof(left), "FPS", state.statsFps, 0, false, '\0');
        formatStatsLine(right, sizeof(right), "RAM", state.statsRamLoad, 0, false);
        display.drawText(left, MESSAGE_MARGIN_X, statsTop, MSG_R, MSG_G, MSG_B);
        display.drawText(right, STATS_GRID_COL2_X, statsTop, MSG_R, MSG_G, MSG_B);

        formatStatsLine(left, sizeof(left), "CPU", state.statsCpuLoad, state.statsCpuTempC, true);
        formatStatsLine(right, sizeof(right), "GPU", state.statsGpuLoad, state.statsGpuTempC, true);
        display.drawText(left, MESSAGE_MARGIN_X, statsTop + MESSAGE_LINE_HEIGHT, MSG_R, MSG_G, MSG_B);
        display.drawText(right, STATS_GRID_COL2_X, statsTop + MESSAGE_LINE_HEIGHT, MSG_R, MSG_G, MSG_B);
        return;
    }

    // P2M2: one reading per row, matching how MATRIX's monitor tab lists
    // them. No FPS row here — P2M2's box height can't grow without
    // covering the bottom of R2's lens (see STATS_BOX_LINES_P2M2 above),
    // so it keeps the original three-row CPU/GPU/RAM list instead of the
    // grid CLASSIC uses.
    for (int i = 0; i < STATS_ROWS; i++) {
        if (i == 0) {
            formatStatsLine(left, sizeof(left), "CPU", state.statsCpuLoad, state.statsCpuTempC, true);
        } else if (i == 1) {
            formatStatsLine(left, sizeof(left), "GPU", state.statsGpuLoad, state.statsGpuTempC, true);
        } else {
            formatStatsLine(left, sizeof(left), "RAM", state.statsRamLoad, 0, false);
        }
        display.drawText(left, MESSAGE_MARGIN_X, statsTop + i * MESSAGE_LINE_HEIGHT, MSG_R, MSG_G, MSG_B);
    }
}

// Returns the y the next line would occupy, so a caller can carry on below
// whatever the log actually drew — the monitor tab needs that because a
// game's name wraps to a height nobody knows in advance.
//
// Geometry and color are parameters rather than baked-in MATRIX_* constants
// because PEEMO84 renders the very same log (same FaceState::logLines, same
// "> " prompt, same wrap-and-scroll rules) at its own position in its own
// amber. Every MATRIX caller passes exactly the constants this used to read
// directly, so that theme's output is unchanged.
int drawMatrixLog(IDisplay& display, const FaceState& state, int firstLineY, int maxBottomY,
                  int logX, uint8_t r, uint8_t g, uint8_t b) {
    int maxCharsPerLine = (display.width() - 2 * logX) / CHAR_ADVANCE_PX;
    if (maxCharsPerLine > (int)MATRIX_LOG_LINE_CAPACITY) {
        maxCharsPerLine = (int)MATRIX_LOG_LINE_CAPACITY;
    }
    if (maxCharsPerLine <= MATRIX_LOG_LINE_PREFIX_CHARS) {
        return firstLineY;
    }

    const char* wrapEntry[MATRIX_LOG_MAX_WRAPPED_LINES];
    int wrapStart[MATRIX_LOG_MAX_WRAPPED_LINES];
    int wrapLen[MATRIX_LOG_MAX_WRAPPED_LINES];
    bool wrapIsFirst[MATRIX_LOG_MAX_WRAPPED_LINES];
    int wrapCount = 0;

    for (int e = 0; e < state.logLineCount; e++) {
        const char* entry = state.logLines[e];
        int len = (int)strlen(entry);
        int pos = 0;
        bool isFirst = true;
        while (pos < len && wrapCount < MATRIX_LOG_MAX_WRAPPED_LINES) {
            int budget = isFirst ? (maxCharsPerLine - MATRIX_LOG_LINE_PREFIX_CHARS) : maxCharsPerLine;
            int remaining = len - pos;
            int take = (remaining <= budget) ? remaining : budget;

            if (take < remaining) {
                // Forced to break mid-window: back up to the last space in
                // it so a word doesn't get cut in half.
                int breakAt = -1;
                for (int k = take - 1; k >= 0; k--) {
                    if (entry[pos + k] == ' ') {
                        breakAt = k;
                        break;
                    }
                }
                if (breakAt > 0) {
                    take = breakAt;
                }
                take = utf8SafeTake(entry, pos, take, remaining);
            }

            wrapEntry[wrapCount] = entry;
            wrapStart[wrapCount] = pos;
            wrapLen[wrapCount] = take;
            wrapIsFirst[wrapCount] = isFirst;
            wrapCount++;

            pos += take;
            while (pos < len && entry[pos] == ' ') {
                pos++;
            }
            isFirst = false;
        }
    }

    int maxVisibleLines = (maxBottomY - firstLineY) / MESSAGE_LINE_HEIGHT;
    if (maxVisibleLines < 1) {
        maxVisibleLines = 1;
    }
    int visibleStart = (wrapCount > maxVisibleLines) ? (wrapCount - maxVisibleLines) : 0;

    char lineBuffer[MATRIX_LOG_LINE_CAPACITY + MATRIX_LOG_LINE_PREFIX_CHARS + 1];
    int y = firstLineY;
    for (int i = visibleStart; i < wrapCount; i++) {
        int offset = 0;
        if (wrapIsFirst[i]) {
            lineBuffer[0] = '>';
            lineBuffer[1] = ' ';
            offset = MATRIX_LOG_LINE_PREFIX_CHARS;
        }
        memcpy(lineBuffer + offset, wrapEntry[i] + wrapStart[i], wrapLen[i]);
        lineBuffer[offset + wrapLen[i]] = '\0';
        display.drawText(lineBuffer, logX, y, r, g, b);
        y += MESSAGE_LINE_HEIGHT;
    }

    return y;
}

// CPU, GPU, RAM, FPS.
constexpr int MATRIX_MONITOR_ROWS = 4;

// The MONITOR tab: the game's name (drawn by the log above, so it keeps the
// same "> " prompt and wrapping every other entry gets) with the machine's
// load listed underneath it. Stats are drawn only as far as the room left
// above the eyes allows, so a long game name costs stat lines rather than
// overlapping them — which is also why a missing FPS row (no Afterburner
// running) costs nothing extra: formatStatsLine still prints "FPS --", same
// as any other unavailable reading.
void drawMatrixMonitor(IDisplay& display, const FaceState& state, int maxBottomY) {
    int y = drawMatrixLog(display, state, MATRIX_LOG_FIRST_LINE_Y, maxBottomY,
                          MATRIX_LOG_X, MSG_R, MSG_G, MSG_B);

    char line[STATS_LINE_CAPACITY];
    for (int i = 0; i < MATRIX_MONITOR_ROWS; i++) {
        if (y + MESSAGE_LINE_HEIGHT > maxBottomY) {
            return;
        }

        if (i == 0) {
            formatStatsLine(line, sizeof(line), "CPU", state.statsCpuLoad, state.statsCpuTempC, true);
        } else if (i == 1) {
            formatStatsLine(line, sizeof(line), "GPU", state.statsGpuLoad, state.statsGpuTempC, true);
        } else if (i == 2) {
            formatStatsLine(line, sizeof(line), "RAM", state.statsRamLoad, 0, false);
        } else {
            formatStatsLine(line, sizeof(line), "FPS", state.statsFps, 0, false, '\0');
        }

        display.drawText(line, MATRIX_LOG_X, y, MSG_R, MSG_G, MSG_B);
        y += MESSAGE_LINE_HEIGHT;
    }
}

// The AI tab's own readout — what the MONITOR tab's stat rows are to a game,
// these are to a Claude Code session (see FaceState::hasAiStats). Two rows,
// because that's what the AI tab can spare without starving the log it sits
// under, so the five figures are packed rather than given a row each:
//
//     Opus CTX 42%
//     $1.24 5H 31% 7D 12%
//
// Worst case widths at CHAR_ADVANCE_PX (6): row one is a 13-char model name
// plus " CTX 100%" = 22 chars = 132px, row two is "$99.99 5H 100% 7D 100%" =
// 22 chars — both inside the 160px frame from either theme's left margin.
// AI_MODEL_NAME_CAPACITY is what holds the first of those to 13.
//
// -1 prints as "--", same convention and same reasoning as the machine stats
// above: a session that has made no API call yet genuinely has no percentage,
// and rate limits are absent altogether on some plans. Shared by MATRIX and
// PEEMO84 rather than written twice, which is why it takes its position and
// color as parameters — the same treatment drawMatrixLog already got.
constexpr int AI_STATS_ROWS = 2;
constexpr int AI_STATS_LINE_CAPACITY = 32;

void formatAiPercent(char* out, size_t size, int percent) {
    if (percent < 0) {
        snprintf(out, size, "--");
    } else {
        snprintf(out, size, "%d%%", percent);
    }
}

// Cents travel on the wire (the protocol is integers only) and are printed
// back as dollars here, since "$1.24" is what anyone reads a session cost as.
void formatAiCost(char* out, size_t size, int cents) {
    if (cents < 0) {
        snprintf(out, size, "$--");
    } else {
        snprintf(out, size, "$%d.%02d", cents / 100, cents % 100);
    }
}

void drawAiStatsRows(IDisplay& display, const FaceState& state, int x, int y,
                     uint8_t r, uint8_t g, uint8_t b) {
    char line[AI_STATS_LINE_CAPACITY];
    char context[8];
    formatAiPercent(context, sizeof(context), state.aiContextPercent);

    // No model name (the status line had none to send) simply drops that
    // column rather than printing a placeholder for it: unlike a missing
    // percentage, a missing name isn't a reading anyone is waiting on.
    if (state.aiModelName != nullptr && state.aiModelName[0] != '\0') {
        snprintf(line, sizeof(line), "%s CTX %s", state.aiModelName, context);
    } else {
        snprintf(line, sizeof(line), "CTX %s", context);
    }
    display.drawText(line, x, y, r, g, b);

    char cost[10];
    char fiveHour[8];
    char sevenDay[8];
    formatAiCost(cost, sizeof(cost), state.aiCostCents);
    formatAiPercent(fiveHour, sizeof(fiveHour), state.aiRateFiveHour);
    formatAiPercent(sevenDay, sizeof(sevenDay), state.aiRateSevenDay);
    snprintf(line, sizeof(line), "%s 5H %s 7D %s", cost, fiveHour, sevenDay);
    display.drawText(line, x, y + MESSAGE_LINE_HEIGHT, r, g, b);
}

// ===========================================================================
// PEEMO84 — a 1984 amber-CRT terminal.
//
// Where MATRIX reskins a face, PEEMO84 reskins the *frame*: a fixed text
// chrome (header, status line, tab bar, rules) fills the top two thirds and
// MATRIX's own bottom-pinned eyes sit below it. It deliberately reuses
// MATRIX's entire log/tab machinery rather than growing a parallel one —
// same FaceState::logLines, same LogTab, same Personality-side push — so
// "which tab is live" and "what an AI message does to the log" are answered
// once, in Personality::currentState, for both themes.
//
// Unlike MATRIX it does *not* use RecoloringDisplay. That decorator
// flattens every non-black color to one value, and this theme needs two
// levels — bright ink for live content, dim for chrome (rules, labels,
// unlit bar cells) — so colors are passed explicitly, P2M2-style. The
// physical display's CRT post-FX (see ST7735PhysicalDisplay::present) does
// the rest; its warm phosphor tint happens to push amber exactly the right
// way, and its scanline dimming is deliberately light, which matters more
// here than anywhere else since this theme is almost entirely 7px text.
constexpr uint8_t PEEMO84_INK_R = 255, PEEMO84_INK_G = 191, PEEMO84_INK_B = 0;
constexpr uint8_t PEEMO84_DIM_R = 132, PEEMO84_DIM_G = 90, PEEMO84_DIM_B = 0;

// CLASSIC's own selectable primary color (see ClassicColor in Face.h and
// CLASSICCOLOR in PROTOCOL.md). RED/PINK/WHITE are new — no other theme has
// a red, pink, or white ink to borrow — but GREEN and AMBER deliberately
// reuse MATRIX_R/G/B and PEEMO84_INK_R/G/B rather than getting their own
// values, so picking "green" here reads as the same green Peemo already
// shows elsewhere rather than a third shade of it.
constexpr uint8_t CLASSIC_RED_R = 220, CLASSIC_RED_G = 45, CLASSIC_RED_B = 45;
constexpr uint8_t CLASSIC_PINK_R = 255, CLASSIC_PINK_G = 105, CLASSIC_PINK_B = 180;
constexpr uint8_t CLASSIC_WHITE_R = 255, CLASSIC_WHITE_G = 255, CLASSIC_WHITE_B = 255;

void classicColorRGB(ClassicColor color, uint8_t& r, uint8_t& g, uint8_t& b) {
    switch (color) {
        case ClassicColor::GREEN: r = MATRIX_R; g = MATRIX_G; b = MATRIX_B; return;
        case ClassicColor::AMBER: r = PEEMO84_INK_R; g = PEEMO84_INK_G; b = PEEMO84_INK_B; return;
        case ClassicColor::RED:   r = CLASSIC_RED_R; g = CLASSIC_RED_G; b = CLASSIC_RED_B; return;
        case ClassicColor::PINK:  r = CLASSIC_PINK_R; g = CLASSIC_PINK_G; b = CLASSIC_PINK_B; return;
        case ClassicColor::WHITE: r = CLASSIC_WHITE_R; g = CLASSIC_WHITE_G; b = CLASSIC_WHITE_B; return;
        case ClassicColor::BLUE:
        default: r = EYE_R; g = EYE_G; b = EYE_B; return;
    }
}

// Vertical budget, in a 128px frame at MESSAGE_LINE_HEIGHT (9px) per row.
// The eyes reuse MATRIX_EYE_SIZE/GAP/BOTTOM_MARGIN, so they occupy y=93..120
// and the chrome plus content has to live above that. There's deliberately
// no rule drawn under the content: a full upward look-around lifts the eyes
// by LOOK_OFFSET_Y_PX (16px), which would carry them across a line drawn
// there — the eyes themselves close the region well enough.
constexpr int PEEMO84_X = 4;
constexpr int PEEMO84_HEADER_Y = 1;
constexpr int PEEMO84_STATUS_Y = 11;
constexpr int PEEMO84_RULE_TOP_Y = 21;
constexpr int PEEMO84_TAB_Y = 25;
constexpr int PEEMO84_RULE_MID_Y = 35;
constexpr int PEEMO84_CONTENT_TOP_Y = 39;
constexpr int PEEMO84_CONTENT_BOTTOM_Y = 84; // 5 content rows: 39,48,57,66,75
constexpr const char* PEEMO84_HEADER_TEXT = "PEEMO SYSTEM v2.6";

void drawPeemo84Rule(IDisplay& display, int y) {
    display.fillRect(PEEMO84_X, y, display.width() - 2 * PEEMO84_X, 1, PEEMO84_DIM_R, PEEMO84_DIM_G, PEEMO84_DIM_B);
}

// Deliberately the same words as the wire protocol's own WEATHER tokens
// (see PROTOCOL.md): Core has no condition *names* anywhere else — every
// other theme draws a pictogram straight from the enum — so rather than
// invent a second vocabulary that could drift from the commands being sent,
// the terminal prints the token.
const char* peemo84WeatherName(WeatherCondition condition) {
    switch (condition) {
        case WeatherCondition::CLOUDY: return "CLOUDY";
        case WeatherCondition::RAIN:   return "RAIN";
        case WeatherCondition::STORM:  return "STORM";
        case WeatherCondition::SNOW:   return "SNOW";
        case WeatherCondition::FOG:    return "FOG";
        case WeatherCondition::CLEAR:
        default:                       return "CLEAR";
    }
}

// Hora and Clima share one row instead of getting a line each — at 6px per
// character "TIME 17:42  RAIN 18C" is 20 chars (120px) and fits easily,
// while two rows would cost a content line for no gain. Either half is
// simply omitted when its own card is switched off, exactly as the badges
// they replace already do. No degree symbol: Font5x7 has none, and
// drawWeatherBadge already prints a bare "18C" for the same reason.
void drawPeemo84StatusLine(IDisplay& display, const FaceState& state) {
    char line[40];
    int len = 0;
    line[0] = '\0';

    if (state.timeText != nullptr && state.timeText[0] != '\0') {
        len = snprintf(line, sizeof(line), "TIME %s", state.timeText);
        if (len < 0 || len >= (int)sizeof(line)) {
            len = (int)sizeof(line) - 1;
        }
    }
    if (state.hasWeather) {
        int written = snprintf(line + len, sizeof(line) - (size_t)len, "%s%s %dC",
                               len > 0 ? "  " : "",
                               peemo84WeatherName(state.weatherCondition), state.weatherTempC);
        if (written > 0) {
            len += written;
        }
    }

    if (line[0] != '\0') {
        display.drawText(line, PEEMO84_X, PEEMO84_STATUS_Y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    }
}

// Reuses MATRIX's own tab strings (18 chars, 108px) rather than the SDD's
// original "[ IA ] [ MIDIA ] [ MONITOR ]", which is 28 chars — 168px, wider
// than the whole 160px frame.
void drawPeemo84TabHeader(IDisplay& display, LogTab tab) {
    const char* header = MATRIX_TAB_AI_ACTIVE;
    if (tab == LogTab::MEDIA) {
        header = MATRIX_TAB_MEDIA_ACTIVE;
    } else if (tab == LogTab::MONITOR) {
        header = MATRIX_TAB_MONITOR_ACTIVE;
    }
    display.drawText(header, PEEMO84_X, PEEMO84_TAB_Y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
}

// A terminal prompt row that types its text out one character at a time,
// holds it, erases it and starts over, with a cursor blinking on its own
// clock. Driven purely off nowMs with no state to start or stop — the same
// approach drawMatrixRain and drawEyeGlitch already use — so it simply
// stops existing the frame its expression clears.
//
// Written once and shared by the two expressions that use it, THINKING and
// the sleep states, which differ only in their text and their pacing: the
// AI is busy and types briskly, a sleeping machine drawls. Both occupy
// only the *last* content row, with the log still drawn above. For THINKING
// that's what keeps the PreToolUse tool labels ("Executando comando...",
// see AiThoughtsListener) visible — they keep scrolling in the log the way
// they do in MATRIX, while the prompt line underneath shows the machine is
// still working. Letting the animation claim the whole region would have
// hidden them.
constexpr unsigned long PEEMO84_CURSOR_HALF_PERIOD_MS = 450;
// Bounds the local buffer: '>' + text + '_' + NUL.
constexpr int PEEMO84_PROMPT_TEXT_MAX = 24;

void drawPeemo84TypedPrompt(IDisplay& display, unsigned long nowMs, int y, const char* text,
                         unsigned long charMs, unsigned long holdMs, unsigned long blankMs) {
    int textLen = (int)strlen(text);
    if (textLen > PEEMO84_PROMPT_TEXT_MAX) {
        textLen = PEEMO84_PROMPT_TEXT_MAX;
    }
    // One extra char-slot so the run actually reaches the full text before
    // the hold begins — without it the last character would never be shown.
    unsigned long typeMs = (unsigned long)(textLen + 1) * charMs;
    unsigned long cycle = typeMs + holdMs + blankMs;
    unsigned long t = nowMs % cycle;

    int revealed;
    if (t < typeMs) {
        revealed = (int)(t / charMs);
        if (revealed > textLen) {
            revealed = textLen;
        }
    } else if (t < typeMs + holdMs) {
        revealed = textLen;
    } else {
        revealed = 0; // erased, just before the next pass starts
    }

    char buffer[PEEMO84_PROMPT_TEXT_MAX + 3];
    int len = 0;
    buffer[len++] = '>';
    memcpy(buffer + len, text, (size_t)revealed);
    len += revealed;
    if (((nowMs / PEEMO84_CURSOR_HALF_PERIOD_MS) % 2) == 0) {
        buffer[len++] = '_';
    }
    buffer[len] = '\0';

    display.drawText(buffer, PEEMO84_X, y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
}

constexpr const char* PEEMO84_THINKING_TEXT = "THINKING";
constexpr unsigned long PEEMO84_THINK_CHAR_MS = 110;
constexpr unsigned long PEEMO84_THINK_HOLD_MS = 700;
constexpr unsigned long PEEMO84_THINK_BLANK_MS = 300;

// The sleep counterpart. Deliberately much slower than THINKING's — the
// whole point of the effect is that the machine has gone drowsy, and typing
// "Z..Z..Z...Z.." at the AI's brisk pace would read as busy, not asleep.
// The uneven run of dots is the text itself rather than variable timing:
// pauses of different lengths fall out of it for free, and a single string
// keeps this on exactly the same code path as THINKING.
constexpr const char* PEEMO84_SLEEP_TEXT = "Z..Z..Z...Z..";
constexpr unsigned long PEEMO84_SLEEP_CHAR_MS = 210;
constexpr unsigned long PEEMO84_SLEEP_HOLD_MS = 1200;
constexpr unsigned long PEEMO84_SLEEP_BLANK_MS = 600;

void drawPeemo84ThinkingPrompt(IDisplay& display, unsigned long nowMs, int y) {
    drawPeemo84TypedPrompt(display, nowMs, y, PEEMO84_THINKING_TEXT,
                        PEEMO84_THINK_CHAR_MS, PEEMO84_THINK_HOLD_MS, PEEMO84_THINK_BLANK_MS);
}

void drawPeemo84SleepPrompt(IDisplay& display, unsigned long nowMs, int y) {
    drawPeemo84TypedPrompt(display, nowMs, y, PEEMO84_SLEEP_TEXT,
                        PEEMO84_SLEEP_CHAR_MS, PEEMO84_SLEEP_HOLD_MS, PEEMO84_SLEEP_BLANK_MS);
}

// The MEDIA tab. With playback status and track position deliberately out
// of scope (neither is on the wire — WindowsMediaMonitor sends one
// "artist - title" MSG and nothing else), this is the label plus whatever
// the media log holds, drawn by the shared log renderer.
void drawPeemo84Media(IDisplay& display, const FaceState& state) {
    display.drawText("NOW PLAYING", PEEMO84_X, PEEMO84_CONTENT_TOP_Y, PEEMO84_DIM_R, PEEMO84_DIM_G, PEEMO84_DIM_B);
    drawMatrixLog(display, state, PEEMO84_CONTENT_TOP_Y + MESSAGE_LINE_HEIGHT * 2,
                  PEEMO84_CONTENT_BOTTOM_Y, PEEMO84_X, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
}

// Bar cells are fillRects rather than block characters: Font5x7 has no
// block glyph, and at this size a drawn rectangle is both sharper and
// cheaper than a glyph lookup would be. Ten cells of 5px on a 1px gap span
// exactly 60px, ending well clear of the value column.
constexpr int PEEMO84_BAR_X = 28;
constexpr int PEEMO84_BAR_H = 5;
constexpr int PEEMO84_BAR_CELLS = 10;
constexpr int PEEMO84_BAR_CELL_W = 5;
constexpr int PEEMO84_VALUE_X = 94;
constexpr int PEEMO84_TEMP_X = 124;
// CPU, GPU, RAM, FPS.
constexpr int PEEMO84_MONITOR_ROWS = 4;

void drawPeemo84Bar(IDisplay& display, int y, int percent) {
    // A field with no source arrives as -1 (see FaceState::hasStats) and
    // simply lights no cells — the "--" printed beside it is what says why.
    int filled = (percent > 0) ? ((percent * PEEMO84_BAR_CELLS + 50) / 100) : 0;
    if (filled > PEEMO84_BAR_CELLS) {
        filled = PEEMO84_BAR_CELLS;
    }

    for (int i = 0; i < PEEMO84_BAR_CELLS; i++) {
        int x = PEEMO84_BAR_X + i * (PEEMO84_BAR_CELL_W + 1);
        if (i < filled) {
            display.fillRect(x, y, PEEMO84_BAR_CELL_W, PEEMO84_BAR_H, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
        } else {
            // An unlit cell is a dim baseline, not a hollow outline: at 5px
            // square an outlined box and a filled one read almost alike.
            display.fillRect(x, y + PEEMO84_BAR_H - 1, PEEMO84_BAR_CELL_W, 1, PEEMO84_DIM_R, PEEMO84_DIM_G, PEEMO84_DIM_B);
        }
    }
}

// The MONITOR tab: the game's name (via the shared log renderer, so it
// keeps the same "> " prompt and wrapping) with one bar per reading under
// it. The rows sit at a fixed y rather than continuing from wherever the
// name stopped wrapping — same reasoning drawStatsMessage bottom-anchors
// its own numbers: a readout replaced every couple of seconds has to hold
// still to be readable, so a name that wraps to two lines must not shift
// the figures down.
//
// The name gets one row here (not two, as it used to) to free the row FPS
// now occupies below RAM — CONTENT_TOP_Y..CONTENT_BOTTOM_Y is exactly 5
// content rows, and 1 for the name plus 4 stat rows fills them precisely,
// same as the previous 2-plus-3 split did. FPS has no bar: unlike a
// load/temperature reading it isn't bounded to 0-100 (a 144Hz+ monitor
// routinely clears that), so a filled-bar gauge would misrepresent it —
// it gets the value column only, with formatStatValue's suffix-less form
// (see Face.cpp's own note there) instead of the usual '%'.
void drawPeemo84Monitor(IDisplay& display, const FaceState& state) {
    int rowY = PEEMO84_CONTENT_TOP_Y + MESSAGE_LINE_HEIGHT;
    drawMatrixLog(display, state, PEEMO84_CONTENT_TOP_Y, rowY, PEEMO84_X,
                  PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);

    for (int i = 0; i < PEEMO84_MONITOR_ROWS; i++) {
        const char* label = "RAM";
        int load = state.statsRamLoad;
        int tempC = -1;
        bool withTemp = false;
        bool withBar = true;
        char loadSuffix = '%';

        if (i == 0) {
            label = "CPU"; load = state.statsCpuLoad; tempC = state.statsCpuTempC; withTemp = true;
        } else if (i == 1) {
            label = "GPU"; load = state.statsGpuLoad; tempC = state.statsGpuTempC; withTemp = true;
        } else if (i == 3) {
            label = "FPS"; load = state.statsFps; withBar = false; loadSuffix = '\0';
        }

        display.drawText(label, PEEMO84_X, rowY, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
        if (withBar) {
            drawPeemo84Bar(display, rowY + 1, load);
        }

        char value[8];
        formatStatValue(value, sizeof(value), load, loadSuffix);
        display.drawText(value, PEEMO84_VALUE_X, rowY, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);

        if (withTemp) {
            char temp[8];
            formatStatValue(temp, sizeof(temp), tempC, 'C');
            display.drawText(temp, PEEMO84_TEMP_X, rowY, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
        }

        rowY += MESSAGE_LINE_HEIGHT;
    }
}

// SLEEPY (the clock-driven bedtime nudge, not the idle SLEEPING) gets the
// terminal's own way of saying it: a system notice. The actual phrase is
// still Personality's — one of its ten PT-BR BEDTIME_MESSAGES, which
// already reaches the AI log through pushLogLine — so it's drawn by the
// same shared log renderer as everything else rather than plumbed
// separately. English chrome, Portuguese content, the same split the rest
// of this theme uses.
void drawPeemo84SleepNotice(IDisplay& display, const FaceState& state) {
    int y = PEEMO84_CONTENT_TOP_Y;
    display.drawText("SYSTEM NOTICE", PEEMO84_X, y, PEEMO84_DIM_R, PEEMO84_DIM_G, PEEMO84_DIM_B);
    y += MESSAGE_LINE_HEIGHT;
    display.drawText("HUMAN ACTIVITY: LOW", PEEMO84_X, y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    y += MESSAGE_LINE_HEIGHT;

    // The bedtime phrase gets the rows between the header and the prompt.
    // "RECOMMENDATION:" used to sit here as a third chrome line, and was
    // dropped to buy the room: the phrase underneath already reads as the
    // recommendation, so the label was spending a scarce row restating the
    // line below it.
    int promptY = PEEMO84_CONTENT_BOTTOM_Y - MESSAGE_LINE_HEIGHT;
    drawMatrixLog(display, state, y, promptY, PEEMO84_X,
                  PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    drawPeemo84SleepPrompt(display, state.nowMs, promptY);
}

void drawPeemo84Chrome(IDisplay& display, const FaceState& state) {
    display.drawText(PEEMO84_HEADER_TEXT, PEEMO84_X, PEEMO84_HEADER_Y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    // PEEMO84 has no pictogram badges (see drawPeemo84StatusLine), and its status
    // row is already near full width with a long weather name — but the
    // header row ends at x=100, so the mood battery sits right-aligned there,
    // like a system tray on a terminal's title bar.
    drawMoodBattery(display, display.width() - PEEMO84_X - MOOD_BATTERY_TOTAL_W, PEEMO84_HEADER_Y - 1,
                    state.mood, state.nowMs, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    drawPeemo84StatusLine(display, state);
    drawPeemo84Rule(display, PEEMO84_RULE_TOP_Y);
    drawPeemo84TabHeader(display, state.logTab);
    drawPeemo84Rule(display, PEEMO84_RULE_MID_Y);
}

// Which of the three tabs is live is decided in Personality::currentState
// and arrives as state.logTab — identical to MATRIX, and the reason "AI
// activity always wins the tab" needed no new logic in either theme:
// foreground beating background in resolveExpression already produces it.
void drawPeemo84Content(IDisplay& display, const FaceState& state) {
    if (state.expression == Expression::SLEEPY) {
        drawPeemo84SleepNotice(display, state);
        return;
    }
    if (state.logTab == LogTab::MONITOR && state.hasStats) {
        drawPeemo84Monitor(display, state);
        return;
    }
    if (state.logTab == LogTab::MEDIA) {
        drawPeemo84Media(display, state);
        return;
    }

    // AI tab. THINKING and SLEEPING each claim the bottom row for their own
    // prompt animation, leaving the log one row less; everything else gets
    // the whole content area. SLEEPING is the idle deep sleep (10 min with
    // nothing happening), as opposed to SLEEPY's clock-driven bedtime
    // notice above — both type a prompt, so this theme says "asleep" the
    // same way in either state, and the whole frame is already dimmed for
    // SLEEPING by the DimmingDisplay wrapping `display`.
    bool thinking = state.expression == Expression::THINKING;
    bool sleeping = state.expression == Expression::SLEEPING;
    bool hasPrompt = thinking || sleeping;
    int promptY = PEEMO84_CONTENT_BOTTOM_Y - MESSAGE_LINE_HEIGHT;
    // The session readout claims the two rows directly above whatever the
    // bottom of the content area currently is — under the prompt row when
    // one is up, at the very bottom otherwise — leaving the log the rest.
    // Same bottom-anchoring, and the same shared renderer, as MATRIX.
    int contentBottom = hasPrompt ? promptY : PEEMO84_CONTENT_BOTTOM_Y;
    int statsY = contentBottom - AI_STATS_ROWS * MESSAGE_LINE_HEIGHT;
    drawMatrixLog(display, state, PEEMO84_CONTENT_TOP_Y,
                  state.hasAiStats ? statsY : contentBottom, PEEMO84_X,
                  PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    if (state.hasAiStats) {
        drawAiStatsRows(display, state, PEEMO84_X, statsY,
                        PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    }
    if (thinking) {
        drawPeemo84ThinkingPrompt(display, state.nowMs, promptY);
    } else if (sleeping) {
        drawPeemo84SleepPrompt(display, state.nowMs, promptY);
    }
}

// --- Boot sequence ---------------------------------------------------------
//
// Played once per THEME command rather than once per power-on, and that is
// the point: Core has no "a PC app just connected" signal to hang this on,
// but Brobot.Sender announces the theme as the first thing it sends over a
// fresh link and re-announces it on every reconnect (see
// Personality::onThemeCommand for the full reasoning). So the sequence runs
// exactly when Peemo comes back into contact with the PC.
//
// Bounded, unlike almost every other animation in this file — it runs once
// and stops instead of looping off nowMs — which is why it measures from
// FaceState::themeStartedMs. Same class of animation as P2M2's
// three-flash FAILED, and the second one to need such an anchor.
constexpr const char* PEEMO84_BOOT_CHECKS[] = {
    "MEMORY ........ OK",
    "DISPLAY ....... OK",
    "AI CORE ....... OK",
    "AUDIO ......... OK",
};
constexpr int PEEMO84_BOOT_CHECK_COUNT = (int)(sizeof(PEEMO84_BOOT_CHECKS) / sizeof(PEEMO84_BOOT_CHECKS[0]));
constexpr int PEEMO84_BOOT_TOP_Y = 6;
constexpr unsigned long PEEMO84_BOOT_FIRST_CHECK_MS = 320;
constexpr unsigned long PEEMO84_BOOT_CHECK_INTERVAL_MS = 430; // slow enough to read as a machine testing itself
constexpr unsigned long PEEMO84_BOOT_READY_MS =
    PEEMO84_BOOT_FIRST_CHECK_MS + PEEMO84_BOOT_CHECK_INTERVAL_MS * PEEMO84_BOOT_CHECK_COUNT + 260;
constexpr unsigned long PEEMO84_BOOT_BANNER_MS = PEEMO84_BOOT_READY_MS + 900; // POST log gives way to the banner
constexpr unsigned long PEEMO84_BOOT_END_MS = PEEMO84_BOOT_BANNER_MS + 950;   // banner gives way to the interface

void drawPeemo84Boot(IDisplay& display, unsigned long elapsed) {
    if (elapsed >= PEEMO84_BOOT_BANNER_MS) {
        int textWidth = (int)strlen(PEEMO84_HEADER_TEXT) * CHAR_ADVANCE_PX;
        display.drawText(PEEMO84_HEADER_TEXT, (display.width() - textWidth) / 2,
                         (display.height() - MESSAGE_LINE_HEIGHT) / 2,
                         PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
        return;
    }

    int y = PEEMO84_BOOT_TOP_Y;
    display.drawText("PEEMO-84 BIOS", PEEMO84_X, y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    y += MESSAGE_LINE_HEIGHT * 2;

    for (int i = 0; i < PEEMO84_BOOT_CHECK_COUNT; i++) {
        if (elapsed < PEEMO84_BOOT_FIRST_CHECK_MS + PEEMO84_BOOT_CHECK_INTERVAL_MS * (unsigned long)i) {
            break;
        }
        display.drawText(PEEMO84_BOOT_CHECKS[i], PEEMO84_X, y, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
        y += MESSAGE_LINE_HEIGHT;
    }

    if (elapsed >= PEEMO84_BOOT_READY_MS) {
        display.drawText("SYSTEM READY", PEEMO84_X, y + MESSAGE_LINE_HEIGHT,
                         PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B);
    }
}

// The eyes striking like an old lamp once the boot text clears: dark, two
// failed strikes that flare and die back, then a climb to full brightness.
// A breakpoint table rather than a curve on purpose — the misfires *are*
// the effect, and no easing function expresses "it nearly caught, then
// dropped". Same declarative-table shape BEDTIME_MESSAGES and Buzzer's own
// SoundSegment arrays already use.
struct Peemo84LampStep {
    unsigned long atMs;
    float level;
};
constexpr Peemo84LampStep PEEMO84_LAMP_STEPS[] = {
    {0,    0.00f}, {90,   0.85f}, {170,  0.04f},
    {340,  0.00f}, {410,  0.70f}, {480,  0.10f},
    {570,  0.38f}, {640,  0.08f},
    {770,  0.58f}, {840,  0.32f},
    {960,  0.78f}, {1030, 0.52f},
    {1160, 0.92f}, {1240, 0.72f},
    {1350, 1.00f},
};
constexpr int PEEMO84_LAMP_STEP_COUNT = (int)(sizeof(PEEMO84_LAMP_STEPS) / sizeof(PEEMO84_LAMP_STEPS[0]));
constexpr unsigned long PEEMO84_LAMP_WARMUP_MS = 1350;

float peemo84LampLevel(unsigned long sinceMs) {
    if (sinceMs >= PEEMO84_LAMP_WARMUP_MS) {
        return 1.0f;
    }
    float level = 0.0f;
    for (int i = 0; i < PEEMO84_LAMP_STEP_COUNT; i++) {
        if (sinceMs < PEEMO84_LAMP_STEPS[i].atMs) {
            break;
        }
        level = PEEMO84_LAMP_STEPS[i].level;
    }
    return level;
}

// ===========================================================================
// Notification screens.
//
// A notification is the top priority tier (see Personality::Tier) and the
// one thing that takes the entire frame: no eyes, no badges, no log, no
// message box. Face::render short-circuits to here and returns, so there is
// nothing to hide or restore — when the tier expires the very next frame
// draws whatever was underneath, untouched.
//
// Drawn straight onto the raw display rather than through the theme
// decorators. MATRIX's RecoloringDisplay flattens every non-black color to
// one value, and these screens want a distinct ink and text color, so each
// theme's palette is resolved explicitly instead — the same reason PEEMO84 and
// P2M2 already thread their colors through by hand.
struct NotificationPalette {
    uint8_t bgR, bgG, bgB;
    uint8_t inkR, inkG, inkB;    // the artwork
    uint8_t textR, textG, textB; // the message
};

NotificationPalette notificationPalette(const FaceState& state) {
    switch (state.theme) {
        case Theme::MATRIX:
            return {BG_R, BG_G, BG_B, MATRIX_R, MATRIX_G, MATRIX_B, MATRIX_R, MATRIX_G, MATRIX_B};
        case Theme::PEEMO84:
            return {BG_R, BG_G, BG_B, PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B,
                    PEEMO84_INK_R, PEEMO84_INK_G, PEEMO84_INK_B};
        case Theme::XP:
            return {0, 51, 153, 255, 255, 255, 255, 255, 255};
        case Theme::TAMAGOTCHI:
            if (state.lightOff) {
                return {TAMA_DARK_BG[0], TAMA_DARK_BG[1], TAMA_DARK_BG[2],
                        TAMA_DARK_INK[0], TAMA_DARK_INK[1], TAMA_DARK_INK[2],
                        TAMA_DARK_INK[0], TAMA_DARK_INK[1], TAMA_DARK_INK[2]};
            }
            return {TAMA_BG[0], TAMA_BG[1], TAMA_BG[2],
                    TAMA_INK[0], TAMA_INK[1], TAMA_INK[2],
                    TAMA_INK[0], TAMA_INK[1], TAMA_INK[2]};
        case Theme::GAMEBOY:
            return {GB_SHADES[0][0], GB_SHADES[0][1], GB_SHADES[0][2],
                    GB_SHADES[3][0], GB_SHADES[3][1], GB_SHADES[3][2],
                    GB_SHADES[3][0], GB_SHADES[3][1], GB_SHADES[3][2]};
        case Theme::P2M2:
            // The one theme whose ground isn't black: R2's plate fills the
            // frame everywhere else, so a notification dropping to black
            // would read as the screen having switched off rather than as
            // Peemo saying something.
            return {P2M2_PLATE_R, P2M2_PLATE_G, P2M2_PLATE_B,
                    P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B,
                    P2M2_NAVY_R, P2M2_NAVY_G, P2M2_NAVY_B};
        case Theme::CLASSIC:
        default: {
            // The ink follows the user's chosen CLASSICCOLOR (see Face.h);
            // the message text stays plain white regardless — same "message
            // box/text never change with the theme" rule the ordinary
            // (non-notification) message box already follows.
            uint8_t r, g, b;
            classicColorRGB(state.classicColor, r, g, b);
            return {BG_R, BG_G, BG_B, r, g, b, MSG_R, MSG_G, MSG_B};
        }
    }
}

constexpr int NOTIFICATION_TEXT_LINES = 3;
constexpr int NOTIFICATION_TEXT_TOP_Y = 95; // bottom third; the face owns everything above
constexpr int NOTIFICATION_TEXT_MAX_CHARS = 26; // 160px / CHAR_ADVANCE_PX

// Greedy word-wrap, centered per line — centering, and a fixed top-anchored
// Y, are what make this its own function rather than a call to
// drawWrappedMessage: that one is left-aligned and bottom-anchored inside a
// box that grows upward, which is right for a speech bubble and wrong for a
// full-screen announcement with no box of its own.
//
// Two passes, same shape as drawWrappedMessage: first wrap the *whole*
// string (up to MESSAGE_COMPUTE_LINES, the same generous cap that function
// uses) into lines, then draw only the last `lines` of them (every caller
// but REPORT passes NOTIFICATION_TEXT_LINES; REPORT passes its own smaller
// NOTIF_REPORT_TEXT_LINES, since its nine stat lines leave no room for the
// usual three). A single pass that stopped after the first N lines used to
// mean a message that wrapped past that limit silently lost everything
// past it — never shown, not even once — instead of scrolling. Since
// `text` here is TypedMessage's own *typed-so-far* substring, recomputing
// "the last N lines" fresh every frame is what makes the oldest line
// disappear as the typewriter keeps revealing more text, the same "oldest
// visible line scrolls off, like a terminal" behavior the message box
// already has — no separate scroll-position state to track here either.
void drawNotificationText(IDisplay& display, const char* text, int topY, int lines, uint8_t r, uint8_t g, uint8_t b) {
    if (text == nullptr || text[0] == '\0') {
        return;
    }

    int len = (int)strlen(text);

    int lineStart[MESSAGE_COMPUTE_LINES];
    int lineLength[MESSAGE_COMPUTE_LINES];
    int lineCount = 0;

    int pos = 0;
    while (pos < len && lineCount < MESSAGE_COMPUTE_LINES) {
        int remaining = len - pos;
        int take = (remaining <= NOTIFICATION_TEXT_MAX_CHARS) ? remaining : NOTIFICATION_TEXT_MAX_CHARS;

        if (take < remaining) {
            // Back up to the last space in the window so a word isn't cut in
            // half — unless there isn't one, in which case a hard break beats
            // dropping the rest.
            int breakAt = -1;
            for (int k = take - 1; k >= 0; k--) {
                if (text[pos + k] == ' ') {
                    breakAt = k;
                    break;
                }
            }
            if (breakAt > 0) {
                take = breakAt;
            }
            take = utf8SafeTake(text, pos, take, remaining);
        }

        lineStart[lineCount] = pos;
        lineLength[lineCount] = take;
        lineCount++;

        pos += take;
        while (pos < len && text[pos] == ' ') {
            pos++;
        }
    }

    int visibleStart = (lineCount > lines) ? (lineCount - lines) : 0;
    int visibleCount = lineCount - visibleStart;

    char buffer[NOTIFICATION_TEXT_MAX_CHARS + 1];
    int y = topY;
    for (int i = 0; i < visibleCount; i++) {
        int lineIndex = visibleStart + i;
        int take = lineLength[lineIndex];
        memcpy(buffer, text + lineStart[lineIndex], (size_t)take);
        buffer[take] = '\0';
        int x = (display.width() - take * CHAR_ADVANCE_PX) / 2;
        if (x < 0) {
            x = 0;
        }
        display.drawText(buffer, x, y, r, g, b);
        y += MESSAGE_LINE_HEIGHT;
    }
}

// Peemo's face stays on screen for *every* notification. An earlier version
// gave the whole frame to the artwork, which meant a notification with no
// dedicated illustration of its own fell back to an empty framed card —
// unreadable, because it wasn't meant to depict anything. Making the eyes
// the constant and the artwork the optional extra removed the need for a
// placeholder at all.
constexpr int NOTIF_EYE_SIZE = 40;
constexpr int NOTIF_EYE_GAP = 16;
constexpr int NOTIF_EYE_Y = 30;

void drawNotificationEyes(IDisplay& display, int centerX, int topY, int size, int gap,
                          float openFactor, uint8_t r, uint8_t g, uint8_t b,
                          uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int h = (int)(size * openFactor);
    if (h < MIN_EYE_HEIGHT) {
        h = MIN_EYE_HEIGHT;
    }
    int totalWidth = size * 2 + gap;
    int leftX = centerX - totalWidth / 2;
    // Grows and shrinks about its own middle, so a blink closes toward the
    // centre line instead of sliding the eye up the screen.
    int top = topY + (size - h) / 2;
    drawEye(display, leftX, top, size, h, r, g, b, bgR, bgG, bgB);
    drawEye(display, leftX + size + gap, top, size, h, r, g, b, bgR, bgG, bgB);
}

// SLEEPY's animation, and the reason this notification needs no icon: the
// eyes *are* the message. They sag slowly shut as if nodding off, hang
// nearly closed for a moment, snap wide open with a start, and then blink
// three times quickly before it all begins again.
//
// Measured from FaceState::notificationStartedMs rather than raw nowMs so
// the cycle always begins at "wide awake" when the notification appears —
// off a free-running clock it could open mid-droop, which reads as a
// glitch rather than as falling asleep.
constexpr unsigned long SLEEPY_NOTIF_CYCLE_MS = 3600;
constexpr unsigned long SLEEPY_NOTIF_DROOP_END_MS = 1800; // lids sagging shut
constexpr unsigned long SLEEPY_NOTIF_NOD_END_MS = 2100;   // held nearly closed
constexpr unsigned long SLEEPY_NOTIF_SNAP_END_MS = 2200;  // startled awake
constexpr float SLEEPY_NOTIF_NEARLY_SHUT = 0.12f;
constexpr float SLEEPY_NOTIF_STARTLED_OPEN = 1.25f; // overshoots past normal, eyes wide
constexpr float SLEEPY_NOTIF_ALERT_OPEN = 1.10f;    // still a little wide from the fright
// Three quick blinks after the start, as {from, to} windows inside the cycle.
constexpr int SLEEPY_NOTIF_BLINK_COUNT = 3;
constexpr unsigned long SLEEPY_NOTIF_BLINKS[SLEEPY_NOTIF_BLINK_COUNT][2] = {
    {2380, 2540}, {2700, 2860}, {3020, 3180},
};

float sleepyNotificationOpen(unsigned long sinceStartMs) {
    unsigned long t = sinceStartMs % SLEEPY_NOTIF_CYCLE_MS;

    if (t < SLEEPY_NOTIF_DROOP_END_MS) {
        // Squared rather than linear: the lids barely move at first and then
        // give way, which is what dozing off actually looks like.
        float k = (float)t / (float)SLEEPY_NOTIF_DROOP_END_MS;
        return 1.0f - (k * k) * (1.0f - SLEEPY_NOTIF_NEARLY_SHUT);
    }
    if (t < SLEEPY_NOTIF_NOD_END_MS) {
        return SLEEPY_NOTIF_NEARLY_SHUT;
    }
    if (t < SLEEPY_NOTIF_SNAP_END_MS) {
        float k = (float)(t - SLEEPY_NOTIF_NOD_END_MS)
                / (float)(SLEEPY_NOTIF_SNAP_END_MS - SLEEPY_NOTIF_NOD_END_MS);
        return SLEEPY_NOTIF_NEARLY_SHUT + k * (SLEEPY_NOTIF_STARTLED_OPEN - SLEEPY_NOTIF_NEARLY_SHUT);
    }

    for (int i = 0; i < SLEEPY_NOTIF_BLINK_COUNT; i++) {
        unsigned long from = SLEEPY_NOTIF_BLINKS[i][0];
        unsigned long to = SLEEPY_NOTIF_BLINKS[i][1];
        if (t >= from && t < to) {
            // Shut and open again inside the window: 1 -> 0 -> 1.
            float k = (float)(t - from) / (float)(to - from);
            float triangle = 1.0f - 2.0f * ((k < 0.5f) ? k : (1.0f - k));
            return 0.08f + triangle * 0.92f;
        }
    }
    return SLEEPY_NOTIF_ALERT_OPEN;
}

// Pausa's break reminder: eyes pinned left, cup on the right. Same division
// of the frame CLASSIC's own COFFEE expression already makes (see
// COFFEE_EYES_X), just at notification scale — it's a layout that was
// already proven to read well with a cup beside a face.
constexpr int NOTIF_COFFEE_EYE_SIZE = 28;
constexpr int NOTIF_COFFEE_EYE_GAP = 10;
// The eyes sit above the cup's resting line rather than level with it, so
// the cup has somewhere to travel *up to* when it lifts -- the raise only
// reads as drinking if it ends near the face.
constexpr int NOTIF_COFFEE_EYE_Y = 28;
constexpr int NOTIF_COFFEE_EYES_CENTER_X = 46;
constexpr int NOTIF_COFFEE_CUP_X = 96;
constexpr int NOTIF_COFFEE_CUP_W = 36;
constexpr int NOTIF_COFFEE_CUP_H = 28;
constexpr int NOTIF_COFFEE_CUP_Y = 48;
constexpr int NOTIF_COFFEE_STEAM_RISE_PX = 26;

// Relatório do dia: unlike every other notification above, which shrinks
// the eyes to one side to make room for a side illustration, REPORT needs
// the frame below the eyes for stacked stat lines — so the eyes shrink
// further still and move to the top-center instead, freeing everything
// below them rather than everything beside them. Nine stat lines no longer
// fit comfortably on one screen (that was the previous design — cramped
// eyes, a 2-line message with almost no margin), so REPORT now splits
// across two pages of up to NOTIF_REPORT_PAGE_ITEMS lines each, back to
// the same roomy layout the very first (6-line) version of this screen
// had. See drawReportNotification for the actual paging logic.
constexpr int NOTIF_REPORT_EYE_SIZE = 18;
constexpr int NOTIF_REPORT_EYE_GAP = 8;
constexpr int NOTIF_REPORT_EYE_Y = 3;
// Left margin for the stat list — tighter than the ordinary message box's
// MESSAGE_MARGIN_X, since "Desempenho: Questionavel" is already right at
// the char-per-line budget this margin leaves (24 chars at CHAR_ADVANCE_PX).
constexpr int NOTIF_REPORT_STATS_X = 4;
constexpr int NOTIF_REPORT_STATS_TOP_Y = NOTIF_REPORT_EYE_Y + NOTIF_REPORT_EYE_SIZE + 5;
// Back to the usual NOTIFICATION_TEXT_LINES-equivalent (3) — with only up
// to 6 stat lines per page now, there's room for a full 3-line message
// again, no longer the pinched 2 the nine-line single-page version needed.
constexpr int NOTIF_REPORT_TEXT_LINES = 3;
// Max stat items and the max shown per page — 9 items over 2 pages of
// up to 6 means the full split is 6 + 3, not an even 6 + 6; the
// second page's message simply gets extra breathing room rather than
// padding out empty lines to look "full". With the Builds/Commits lines
// omitted (Sender sent -1, see reportItemCount) only 6 remain, and those
// fit one page held for the whole REPORT window instead.
constexpr int NOTIF_REPORT_ITEM_COUNT = 9;
constexpr int NOTIF_REPORT_PAGE_ITEMS = 6;

// Peemo taking a sip: the cup rises and drifts toward the face, is held
// there for a beat, and comes back down to the saucer line. Purely
// positional -- there is no rotation available at this resolution, and a
// tilted mug composed of fillRects reads as a broken mug rather than a
// tipped one, so the travel itself carries the gesture.
//
// Driven off nowMs like the steam it moves with, not off the notification's
// start: unlike SLEEPY's doze, there is no "wrong" phase to open on, and
// keeping it on the free clock means the sip and the wisps stay in the same
// relationship no matter when the notification appears.
constexpr unsigned long COFFEE_SIP_CYCLE_MS = 2800;
constexpr unsigned long COFFEE_SIP_RAISE_END_MS = 600;
constexpr unsigned long COFFEE_SIP_HOLD_END_MS = 1250;
constexpr unsigned long COFFEE_SIP_LOWER_END_MS = 1850;
constexpr int COFFEE_SIP_LIFT_PX = 17; // up toward the eyes
constexpr int COFFEE_SIP_DRAW_PX = 11; // and inward, toward the face

// Smoothstep, hand-written for the same reason Personality.cpp writes its
// own easing: this file also has to compile against the native build's
// minimal Arduino.h, which wires up no <math.h> helpers beyond sin.
float coffeeSipEase(float k) {
    return k * k * (3.0f - 2.0f * k);
}

void coffeeSipOffset(unsigned long nowMs, int* outDx, int* outDy) {
    unsigned long t = nowMs % COFFEE_SIP_CYCLE_MS;
    float lift;

    if (t < COFFEE_SIP_RAISE_END_MS) {
        lift = coffeeSipEase((float)t / (float)COFFEE_SIP_RAISE_END_MS);
    } else if (t < COFFEE_SIP_HOLD_END_MS) {
        lift = 1.0f;
    } else if (t < COFFEE_SIP_LOWER_END_MS) {
        float k = (float)(t - COFFEE_SIP_HOLD_END_MS)
                / (float)(COFFEE_SIP_LOWER_END_MS - COFFEE_SIP_HOLD_END_MS);
        lift = 1.0f - coffeeSipEase(k);
    } else {
        lift = 0.0f; // resting on the saucer between sips
    }

    *outDx = -(int)(lift * (float)COFFEE_SIP_DRAW_PX);
    *outDy = -(int)(lift * (float)COFFEE_SIP_LIFT_PX);
}

// New-email alert (Brobot.Sender's Notificações card, once
// NotificationClassifier decides a Windows toast is an email -- see
// PROTOCOL.md). Same left-pinned-eyes-plus-artwork layout COFFEE's own
// notification already uses (NOTIF_COFFEE_* constants, reused directly
// rather than retuned), an envelope standing in for COFFEE's cup.
constexpr int NOTIF_EMAIL_EYES_CENTER_X = NOTIF_COFFEE_EYES_CENTER_X;
constexpr int NOTIF_EMAIL_EYE_Y = NOTIF_COFFEE_EYE_Y;
constexpr int NOTIF_EMAIL_EYE_SIZE = NOTIF_COFFEE_EYE_SIZE;
constexpr int NOTIF_EMAIL_EYE_GAP = NOTIF_COFFEE_EYE_GAP;

// Sized down from an original 46x32 -- big enough to hollow out and still
// read as an envelope at 46x32, but noticeably too large next to COFFEE's
// own 36x28 cup in the same spot; this keeps the same centre point rather
// than just shrinking from the top-left corner, so the icon didn't also
// drift toward the eyes.
constexpr int NOTIF_EMAIL_ENVELOPE_X = 98;
constexpr int NOTIF_EMAIL_ENVELOPE_Y = 48;
constexpr int NOTIF_EMAIL_ENVELOPE_W = 34;
constexpr int NOTIF_EMAIL_ENVELOPE_H = 24;
// Unread dot in the envelope's top-right corner, in the same spot a real
// mail icon's badge count would sit -- see emailDotOn below for why it
// blinks rather than sitting on solid the whole 10s.
constexpr int NOTIF_EMAIL_DOT_SIZE = 5;

// Hollowed rectangle (fill, then cut the middle back out to background —
// the same wall-thickness idiom drawCoffeeCupAt already uses to read as an
// open mug rather than a solid block) plus a pair of diagonal flap-fold
// lines meeting at the horizontal centre, drawn as thick stepped diagonals
// inside the hollow body. A first version cut the flap as a background
// triangle from the top of an otherwise-solid block instead — at row 0 that
// cut removed the *entire* top edge (both corners' cuts met in the middle),
// so the icon read as a rounded blob, not an envelope, until it was rebuilt
// this way. A hollow outline plus visible fold lines is what an envelope
// actually needs to read as one at this resolution: an icon is its lines,
// not its silhouette alone.
void drawEnvelopeIcon(IDisplay& display, int x, int y, int w, int h,
                      uint8_t inkR, uint8_t inkG, uint8_t inkB,
                      uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int wall = 2; // 3 at the original 46x32 size left too little hollow interior once the icon shrank to 34x24
    display.fillRect(x, y, w, h, inkR, inkG, inkB);
    display.fillRect(x + wall, y + wall, w - 2 * wall, h - 2 * wall, bgR, bgG, bgB);

    // The flap's crease lines, apex at half height -- envelope flaps in
    // practice fold somewhere between a third and half of the envelope's
    // own height, and half reads unambiguously at this size where a
    // shallower fold could get lost against the border.
    int centerX = x + w / 2;
    int apexY = y + h / 2;
    int rows = apexY - y;
    for (int row = 0; row <= rows; row++) {
        int leftX = x + (int)((long)row * (long)(centerX - x) / (long)rows);
        int rightX = (x + w) - (int)((long)row * (long)((x + w) - centerX) / (long)rows);
        display.fillRect(leftX, y + row, wall, 1, inkR, inkG, inkB);
        display.fillRect(rightX - wall, y + row, wall, 1, inkR, inkG, inkB);
    }
}

// A slow on/off blink (not a fade -- there's no alpha at this bit depth)
// for a small attention dot, so an otherwise-static icon reads as "something
// is live/waiting" rather than a badge that looks painted on. 1s period,
// mostly on: deliberately closer to a heartbeat than a strobe, since this
// sits next to Peemo's own face for the whole 10s notification. Shared by
// EMAIL's unread dot and MEETING's own call-is-live dot below rather than
// each keeping a copy -- same clock, same reasoning, two different spots.
bool notifBlinkDotOn(unsigned long nowMs) {
    return (nowMs % 1000) < 550;
}

void drawEmailNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                           float openFactor) {
    drawNotificationEyes(display, NOTIF_EMAIL_EYES_CENTER_X, NOTIF_EMAIL_EYE_Y,
                         NOTIF_EMAIL_EYE_SIZE, NOTIF_EMAIL_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    drawEnvelopeIcon(display, NOTIF_EMAIL_ENVELOPE_X, NOTIF_EMAIL_ENVELOPE_Y,
                     NOTIF_EMAIL_ENVELOPE_W, NOTIF_EMAIL_ENVELOPE_H,
                     p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    if (notifBlinkDotOn(state.nowMs)) {
        int dotX = NOTIF_EMAIL_ENVELOPE_X + NOTIF_EMAIL_ENVELOPE_W - NOTIF_EMAIL_DOT_SIZE + 2;
        int dotY = NOTIF_EMAIL_ENVELOPE_Y - NOTIF_EMAIL_DOT_SIZE + 2;
        display.fillRect(dotX, dotY, NOTIF_EMAIL_DOT_SIZE, NOTIF_EMAIL_DOT_SIZE, p.inkR, p.inkG, p.inkB);
    }
}

// Calendar reminder for a Teams/video meeting (Notificações, once
// NotificationClassifier decides an Outlook toast is a meeting rather than
// a plain email -- see PROTOCOL.md). Same left-pinned-eyes layout as
// COFFEE/EMAIL; the icon is a video camera -- a body with a lens flap
// jutting out its right side, apex touching the body and widening to a
// flat edge at the outer tip -- modeled directly on the reference glyph
// the feature was asked for with (a filled camera-body-plus-viewfinder
// silhouette, the same shape video-call apps use for their own icon).
constexpr int NOTIF_MEETING_EYES_CENTER_X = NOTIF_COFFEE_EYES_CENTER_X;
constexpr int NOTIF_MEETING_EYE_Y = NOTIF_COFFEE_EYE_Y;
constexpr int NOTIF_MEETING_EYE_SIZE = NOTIF_COFFEE_EYE_SIZE;
constexpr int NOTIF_MEETING_EYE_GAP = NOTIF_COFFEE_EYE_GAP;

constexpr int NOTIF_MEETING_CAM_X = 96;
constexpr int NOTIF_MEETING_CAM_Y = 50;
constexpr int NOTIF_MEETING_CAM_BODY_W = 26;
constexpr int NOTIF_MEETING_CAM_BODY_H = 22;
constexpr int NOTIF_MEETING_CAM_LENS_W = 12;
constexpr int NOTIF_MEETING_DOT_SIZE = 5;

// Filled body, then a lens flap grown column by column to its right: each
// column's fill height increases from a sliver near the body (the flap's
// apex) to the body's own height at the outer tip (the flap's flat base) --
// the reverse of drawEnvelopeIcon's row-by-row shrink, same stepped-fill
// idiom applied along the other axis. A pure fillRect body rather than
// drawCoffeeCupAt's hollow-wall treatment: unlike a bare rectangle (the
// envelope's own first, failed attempt), a box with a triangular flap
// already has a distinctive multi-part silhouette, so it reads as "camera"
// solid the same way the reference icon itself is a solid glyph, not an
// outline.
void drawMeetingCameraIcon(IDisplay& display, int x, int y, int bodyW, int bodyH, int lensW,
                           uint8_t inkR, uint8_t inkG, uint8_t inkB) {
    display.fillRect(x, y, bodyW, bodyH, inkR, inkG, inkB);

    int centerY = y + bodyH / 2;
    int maxHalfH = bodyH / 2 - 2; // the lens tip sits a touch shorter than the body, matching the reference proportions
    for (int col = 0; col < lensW; col++) {
        int halfH = 1 + (maxHalfH - 1) * col / (lensW - 1);
        display.fillRect(x + bodyW + col, centerY - halfH, 1, 2 * halfH, inkR, inkG, inkB);
    }
}

void drawMeetingNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                             float openFactor) {
    drawNotificationEyes(display, NOTIF_MEETING_EYES_CENTER_X, NOTIF_MEETING_EYE_Y,
                         NOTIF_MEETING_EYE_SIZE, NOTIF_MEETING_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    drawMeetingCameraIcon(display, NOTIF_MEETING_CAM_X, NOTIF_MEETING_CAM_Y,
                          NOTIF_MEETING_CAM_BODY_W, NOTIF_MEETING_CAM_BODY_H, NOTIF_MEETING_CAM_LENS_W,
                          p.inkR, p.inkG, p.inkB);

    // "The call is starting" dot, same clock as EMAIL's own, now sitting
    // *on* the camera body's top-right corner rather than floating above
    // it in the background strip -- and drawn in solid black rather than
    // the ink colour, since ink-on-ink over the body would be invisible
    // exactly when it's meant to be lit. Nothing is drawn for the "off"
    // half of the cycle: the body's own ink is already there underneath,
    // so skipping the draw is what reveals it again.
    int dotX = NOTIF_MEETING_CAM_X + NOTIF_MEETING_CAM_BODY_W - NOTIF_MEETING_DOT_SIZE - 2;
    int dotY = NOTIF_MEETING_CAM_Y + 3;
    if (notifBlinkDotOn(state.nowMs)) {
        display.fillRect(dotX, dotY, NOTIF_MEETING_DOT_SIZE, NOTIF_MEETING_DOT_SIZE, 0, 0, 0);
    }
}

void drawCoffeeNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                            float openFactor) {
    drawNotificationEyes(display, NOTIF_COFFEE_EYES_CENTER_X, NOTIF_COFFEE_EYE_Y,
                         NOTIF_COFFEE_EYE_SIZE, NOTIF_COFFEE_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    int sipDx = 0, sipDy = 0;
    coffeeSipOffset(state.nowMs, &sipDx, &sipDy);
    drawCoffeeCupAt(display, state.nowMs,
                    NOTIF_COFFEE_CUP_X + sipDx, NOTIF_COFFEE_CUP_Y + sipDy,
                    NOTIF_COFFEE_CUP_W, NOTIF_COFFEE_CUP_H, NOTIF_COFFEE_STEAM_RISE_PX,
                    p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
}

// "Xh20"/"45min" — same shape the PC side used to format these in before
// REPORT existed, now owned by Core like everything else a notification
// draws. Unlike formatStatValue there's no -1/"unknown" case: Sender always
// has a real accumulated number here, even if it's 0.
void formatReportMinutes(char* out, size_t size, int totalMinutes) {
    if (totalMinutes < 0) {
        totalMinutes = 0;
    }
    int hours = totalMinutes / 60;
    int remainder = totalMinutes % 60;
    if (hours > 0) {
        snprintf(out, size, "%dh%02d", hours, remainder);
    } else {
        snprintf(out, size, "%dmin", totalMinutes);
    }
}

// No accents — same convention every other Core-hardcoded PT-BR string
// follows (BEDTIME_MESSAGES in Personality.cpp, the MATRIX/PEEMO84 log tabs),
// unlike the free-form text a PC app sends over the wire.
const char* dailyRatingLabel(DailyRating rating) {
    switch (rating) {
        case DailyRating::PESSIMO:      return "Pessimo";
        case DailyRating::RUIM:         return "Ruim";
        case DailyRating::QUESTIONAVEL: return "Questionavel";
        case DailyRating::BOM:          return "Bom";
        case DailyRating::EXCELENTE:    return "Excelente";
        default:                        return "Medio";
    }
}

// True for the second half of REPORT's own longer notification window (see
// NOTIF_REPORT_PAGE_DURATION_MS in Face.h) — shared between
// drawReportNotification (which uses it to pick which stat lines to draw)
// and drawNotificationScreen (which needs the same answer to know where
// the casual phrase should start, since that depends on how many stat
// lines the current page actually has).
bool reportOnSecondPage(unsigned long sinceStart) {
    return sinceStart >= NOTIF_REPORT_PAGE_DURATION_MS;
}

// Sender sends -1 for Builds OK/Builds Falha/Commits when its "Ferramentas
// de Dev" card is off (no build/git monitoring at all, so a 0 would be a
// lie) — those three lines are then left out rather than drawn as 0.
bool reportHasDevTools(const FaceState& state) {
    return state.reportBuildOk >= 0;
}

int reportItemCount(const FaceState& state) {
    return reportHasDevTools(state) ? NOTIF_REPORT_ITEM_COUNT : NOTIF_REPORT_ITEM_COUNT - 3;
}

// Whether the given half of the REPORT window shows the overflow page —
// only when there *is* overflow; a list that fits one page just stays on
// it for both halves.
bool reportShowsOverflowPage(const FaceState& state, bool secondPage) {
    return secondPage && reportItemCount(state) > NOTIF_REPORT_PAGE_ITEMS;
}

// How many stat lines the given REPORT page actually shows — page 0 is up
// to a full NOTIF_REPORT_PAGE_ITEMS, page 1 is whatever's left over (3
// with all 9 items, since they don't split evenly across two 6-item
// pages), or the same single page again when everything fit on page 0.
int reportItemsOnPage(const FaceState& state, bool secondPage) {
    int count = reportItemCount(state);
    if (reportShowsOverflowPage(state, secondPage)) {
        return count - NOTIF_REPORT_PAGE_ITEMS;
    }
    return count < NOTIF_REPORT_PAGE_ITEMS ? count : NOTIF_REPORT_PAGE_ITEMS;
}

// Relatório do dia (see REPORT in PROTOCOL.md): small eyes at top-center
// (NOTIF_REPORT_*, see their own comment above), then up to
// NOTIF_REPORT_PAGE_ITEMS left-aligned lines stacked at MESSAGE_LINE_HEIGHT
// pitch — one stat per line, unlike every other notification's single
// wrapped message, because the whole point of this screen is that each
// number reads on its own instead of running together in prose. Nine
// items total don't fit one screen this way (a previous single-page
// version tried, and needed cramped eyes plus a pinched 2-line message to
// just barely fit) — REPORT now spans two pages instead, flipping halfway
// through its own longer notification window (see NOTIF_REPORT_PAGE_
// DURATION_MS/reportOnSecondPage). None of these lines type in: they're
// data, not speech, same as the coffee cup or trophy badge never do
// either — only the casual phrase drawNotificationScreen draws afterward
// (state.message, at a page-dependent Y — see its own textTopY comment)
// uses the typewriter, and reads the same on both pages since it's
// already fully typed well within the first page's 10s.
void drawReportNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                            float openFactor) {
    drawNotificationEyes(display, display.width() / 2, NOTIF_REPORT_EYE_Y,
                         NOTIF_REPORT_EYE_SIZE, NOTIF_REPORT_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    char items[NOTIF_REPORT_ITEM_COUNT][32];
    char value[12];
    int n = 0;

    if (reportHasDevTools(state)) {
        snprintf(items[n++], sizeof(items[0]), "Builds OK: %d", state.reportBuildOk);
        snprintf(items[n++], sizeof(items[0]), "Builds Falha: %d", state.reportBuildFail);
        snprintf(items[n++], sizeof(items[0]), "Commits: %d", state.reportCommits);
    }
    formatReportMinutes(value, sizeof(value), state.reportMeetingMin);
    snprintf(items[n++], sizeof(items[0]), "Reuniao: %s", value);
    formatReportMinutes(value, sizeof(value), state.reportMediaMin);
    snprintf(items[n++], sizeof(items[0]), "Midia: %s", value);
    formatReportMinutes(value, sizeof(value), state.reportVideoMin);
    snprintf(items[n++], sizeof(items[0]), "Youtube: %s", value);
    formatReportMinutes(value, sizeof(value), state.reportSocialMin);
    snprintf(items[n++], sizeof(items[0]), "Rede Social: %s", value);
    formatReportMinutes(value, sizeof(value), state.reportGameMin);
    snprintf(items[n++], sizeof(items[0]), "Jogo: %s", value);
    snprintf(items[n++], sizeof(items[0]), "Desempenho: %s", dailyRatingLabel(state.reportRating));

    unsigned long sinceStart = state.nowMs - state.notificationStartedMs;
    bool secondPage = reportOnSecondPage(sinceStart);
    int startIndex = reportShowsOverflowPage(state, secondPage) ? NOTIF_REPORT_PAGE_ITEMS : 0;
    int endIndex = startIndex + reportItemsOnPage(state, secondPage);

    int y = NOTIF_REPORT_STATS_TOP_Y;
    for (int i = startIndex; i < endIndex; i++) {
        display.drawText(items[i], NOTIF_REPORT_STATS_X, y, p.textR, p.textG, p.textB);
        y += MESSAGE_LINE_HEIGHT;
    }
}

// The Sender-triggered "Peemo says hi/bye" notification (see PROTOCOL.md's
// NOTIFY and GreetingMessages.cs on the PC side, which picks the text by
// time of day) reuses BYE's own established layout wholesale — the plain
// foreground BYE_EYES_CENTER_X/EYE_Y/EYE_SIZE/EYE_GAP and drawByeHand's
// default (unmirrored) pivot — rather than inventing a NOTIF_BYE_* set like
// every other icon above: that layout was already sized for the full
// 160x128 frame, and both eyes and the hand's full swing already sit well
// inside the notification's own y<NOTIFICATION_TEXT_TOP_Y art area, so
// there was nothing to retune. Blink comes from the ordinary openFactor
// parameter (state.blinkAmount), exactly like every other icon notification
// here -- unlike a *foreground* BYE, raising a notification never touches
// _renderExpression (see Personality::raiseNotification), so the hold-still
// branch that normally zeroes BYE's blink never engages here.
void drawByeNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                         float openFactor) {
    if (state.theme == Theme::XP) {
        drawXpShutdown(display, state.nowMs);
        return;
    }
    drawNotificationEyes(display, BYE_EYES_CENTER_X, BYE_EYE_Y,
                         BYE_EYE_SIZE, BYE_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
    drawByeHand(display, state.nowMs, p.inkR, p.inkG, p.inkB);
}

// Weather alerts. One notification screen serves every condition: the token
// on the wire is just WEATHER, and which artwork gets drawn comes from
// FaceState::weatherCondition — the same value the WEATHER command already
// keeps current for the top-left badge. That keeps the alert and the badge
// incapable of disagreeing, and means a new condition is a `case` here
// rather than a new command.
//
// Peemo stands to the left of an umbrella with rain falling behind both. The
// rain is drawn first so the canopy and the eyes paint over it: drops that
// would fall through the umbrella simply never show, which reads as the
// umbrella sheltering him without any per-drop collision test.
constexpr int NOTIF_RAIN_COLUMNS = 18;
constexpr int NOTIF_RAIN_TOP_Y = 4;
constexpr int NOTIF_RAIN_BOTTOM_Y = 90;
constexpr int NOTIF_RAIN_DROP_H = 6;
constexpr unsigned long NOTIF_RAIN_BASE_FALL_MS = 820;
constexpr unsigned long NOTIF_RAIN_FALL_SPREAD_MS = 420; // per-column speed variation

void drawRainfall(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    int span = NOTIF_RAIN_BOTTOM_Y - NOTIF_RAIN_TOP_Y;
    int colSpacing = display.width() / NOTIF_RAIN_COLUMNS;
    if (colSpacing < 1) {
        return;
    }

    for (int i = 0; i < NOTIF_RAIN_COLUMNS; i++) {
        // Same stateless approach the Matrix rain and the eye glitch use: a
        // hash of the column index stands in for stored per-drop state, so
        // every column gets its own x jitter, speed and phase without
        // Face::render having to remember anything between frames.
        unsigned long h = glitchHash((unsigned long)i, 3, 11);
        int x = i * colSpacing + (int)(h % (unsigned long)colSpacing);
        unsigned long fallMs = NOTIF_RAIN_BASE_FALL_MS + (h % NOTIF_RAIN_FALL_SPREAD_MS);
        unsigned long t = (nowMs + (h % fallMs)) % fallMs;

        int travel = span + NOTIF_RAIN_DROP_H;
        int y = NOTIF_RAIN_TOP_Y + (int)((unsigned long)travel * t / fallMs) - NOTIF_RAIN_DROP_H;

        int top = y < NOTIF_RAIN_TOP_Y ? NOTIF_RAIN_TOP_Y : y;
        int bottom = y + NOTIF_RAIN_DROP_H;
        if (bottom > NOTIF_RAIN_BOTTOM_Y) {
            bottom = NOTIF_RAIN_BOTTOM_Y;
        }
        if (bottom > top) {
            display.fillRect(x, top, 1, bottom - top, r, g, b);
        }
    }
}

// The umbrella: a stepped dome, a shaft, and a hooked handle. Built from
// stacked fillRects like every other shape here rather than a real arc —
// at this size the steps read as a curve, and it keeps the same
// composition style as the coffee cup and the eyes.
constexpr int NOTIF_UMBRELLA_CX = 114;
constexpr int NOTIF_UMBRELLA_TOP_Y = 28;
constexpr int NOTIF_UMBRELLA_SHAFT_BOTTOM_Y = 74;
constexpr int NOTIF_UMBRELLA_ROWS = 7;
// Half-widths, top row first — doubled when drawn, so the dome stays
// symmetric about NOTIF_UMBRELLA_CX no matter what these are tuned to.
constexpr int NOTIF_UMBRELLA_HALF_W[NOTIF_UMBRELLA_ROWS] = {4, 8, 13, 17, 20, 22, 23};
constexpr int NOTIF_UMBRELLA_ROW_H = 3;

void drawUmbrella(IDisplay& display, uint8_t r, uint8_t g, uint8_t b) {
    int y = NOTIF_UMBRELLA_TOP_Y;
    for (int row = 0; row < NOTIF_UMBRELLA_ROWS; row++) {
        int halfW = NOTIF_UMBRELLA_HALF_W[row];
        display.fillRect(NOTIF_UMBRELLA_CX - halfW, y, halfW * 2, NOTIF_UMBRELLA_ROW_H, r, g, b);
        y += NOTIF_UMBRELLA_ROW_H;
    }

    // Shaft, from just under the canopy down to the handle.
    int shaftTop = y - NOTIF_UMBRELLA_ROW_H;
    display.fillRect(NOTIF_UMBRELLA_CX - 1, shaftTop, 2,
                     NOTIF_UMBRELLA_SHAFT_BOTTOM_Y - shaftTop, r, g, b);

    // Hooked handle: a "J" curling left off the bottom of the shaft.
    display.fillRect(NOTIF_UMBRELLA_CX - 8, NOTIF_UMBRELLA_SHAFT_BOTTOM_Y - 2, 9, 2, r, g, b);
    display.fillRect(NOTIF_UMBRELLA_CX - 8, NOTIF_UMBRELLA_SHAFT_BOTTOM_Y - 6, 2, 5, r, g, b);
}

// CLEAR's artwork: a small sun turning slowly in the top-right corner.
//
// Only sinf is used, with the cosine taken as sin(theta + pi/2), because
// this file also compiles against BrobotCore/native's minimal Arduino.h,
// which never wires up <math.h> — sin already reaches it transitively on
// the MSVC build, cos is not worth betting on. Same caution that made
// Personality.cpp hand-write its own easing curves.
constexpr int SUN_CX = 134;
constexpr int SUN_CY = 26;
constexpr int SUN_DISC_R = 13;
// Half-width of the disc for each |dy| from 0 to SUN_DISC_R, so the body is
// a stepped circle rather than a square — same composition style as the
// umbrella's dome, mirrored on both axes instead of one.
constexpr int SUN_DISC_HALF_W[SUN_DISC_R + 1] = {13, 13, 13, 13, 12, 12, 11, 11, 10, 9, 8, 7, 5, 2};

constexpr int SUN_RAY_COUNT = 8;
constexpr int SUN_RAY_INNER_R = 17;   // first block clears the disc
constexpr int SUN_RAY_STEP_PX = 4;
constexpr int SUN_RAY_BLOCKS = 2;
constexpr int SUN_RAY_BLOCK_PX = 2;
constexpr unsigned long SUN_SPIN_PERIOD_MS = 6000; // one full turn
constexpr float SUN_TWO_PI = 6.2832f;
constexpr float SUN_HALF_PI = 1.5708f;

// cx/cy default to CLEAR's own fixed corner spot, so that call site (and
// every other existing one) is untouched; EARLY_BIRD's achievement
// notification (see drawAchievementNotification) is the one caller that
// overrides both, to animate the same sun rising up the frame instead of
// sitting still in the corner.
void drawSun(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b,
            int cx = SUN_CX, int cy = SUN_CY) {
    for (int dy = -SUN_DISC_R; dy <= SUN_DISC_R; dy++) {
        int halfW = SUN_DISC_HALF_W[dy < 0 ? -dy : dy];
        display.fillRect(cx - halfW, cy + dy, halfW * 2, 1, r, g, b);
    }

    // Rays are blocks stepping outward along each angle rather than drawn
    // lines: every primitive here is axis-aligned, so a diagonal has to be
    // approximated, and a couple of spaced blocks read as a ray while a
    // dense run of them would just read as a fat wedge.
    float spin = SUN_TWO_PI * (float)(nowMs % SUN_SPIN_PERIOD_MS) / (float)SUN_SPIN_PERIOD_MS;
    for (int i = 0; i < SUN_RAY_COUNT; i++) {
        float theta = spin + SUN_TWO_PI * (float)i / (float)SUN_RAY_COUNT;
        float sinT = sin(theta);
        float cosT = sin(theta + SUN_HALF_PI);

        for (int k = 0; k < SUN_RAY_BLOCKS; k++) {
            float radius = (float)(SUN_RAY_INNER_R + k * SUN_RAY_STEP_PX);
            int x = cx + (int)(radius * cosT) - SUN_RAY_BLOCK_PX / 2;
            int y = cy + (int)(radius * sinT) - SUN_RAY_BLOCK_PX / 2;
            display.fillRect(x, y, SUN_RAY_BLOCK_PX, SUN_RAY_BLOCK_PX, r, g, b);
        }
    }
}

// STORM is RAIN plus lightning: a bolt struck behind the scene, and the
// whole frame flashing.
//
// The flash is done by *swapping* the palette's ink and background for those
// few frames rather than painting a bright rectangle over everything. Every
// piece of notification art already takes both colours as parameters (see
// the note on drawCoffeeCupAt), so one swap silhouettes the entire scene —
// rain, umbrella, eyes and message all at once — which is what a real
// lightning flash does to anything in front of it. Painting over the top
// would instead have hidden the scene completely.
constexpr unsigned long STORM_CYCLE_MS = 2600;
constexpr unsigned long STORM_BOLT_MS = 300;       // how long the bolt itself stays struck
constexpr unsigned long STORM_FLASH_A_END_MS = 70; // lightning flickers rather than flashing once,
constexpr unsigned long STORM_FLASH_B_BEGIN_MS = 130;
constexpr unsigned long STORM_FLASH_B_END_MS = 195; // so this is a double blink, not a single pulse

bool stormFlashActive(unsigned long nowMs) {
    unsigned long t = nowMs % STORM_CYCLE_MS;
    return t < STORM_FLASH_A_END_MS
        || (t >= STORM_FLASH_B_BEGIN_MS && t < STORM_FLASH_B_END_MS);
}

bool stormBoltStruck(unsigned long nowMs) {
    return (nowMs % STORM_CYCLE_MS) < STORM_BOLT_MS;
}

// The bolt: two slanted strokes that kink into each other, drawn with the
// same convex-quad fill the waving hand uses (see fillQuad) — the only way
// to get a diagonal out of axis-aligned rectangles.
constexpr int STORM_BOLT_QUADS = 2;
const HandQuad STORM_BOLT[STORM_BOLT_QUADS] = {
    // Kept entirely above the eyes (which start at NOTIF_WEATHER_EYE_Y=44):
    // being drawn behind them counts for nothing when both are the same
    // colour, so an overlapping bolt simply fused into the eye instead of
    // passing behind it. Lightning belongs in the sky anyway.
    // upper stroke, falling down and to the left
    {{86.0f, 98.0f, 76.0f, 64.0f}, {2.0f, 2.0f, 24.0f, 24.0f}},
    // lower stroke, kicking back to the right and tapering to a point
    {{68.0f, 84.0f, 77.0f, 70.0f}, {20.0f, 20.0f, 42.0f, 42.0f}},
};

void drawLightningBolt(IDisplay& display, uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < STORM_BOLT_QUADS; i++) {
        // Already in screen coordinates — unlike the hand this never rotates,
        // so there is no local space to transform out of.
        fillQuad(display, STORM_BOLT[i].x, STORM_BOLT[i].y, r, g, b);
    }
}

// FOG. The hard part is that fog is an *absence of contrast* and this
// display has two colours, so it has to be suggested rather than shaded.
//
// The trick is drawing bands in both colours: half of them in ink, behind
// Peemo, so something is visibly rolling past; and half in the background
// colour, in front of him, so he is eaten into and comes back. Neither half
// works alone — ink-only reads as stripes on the screen, background-only as
// a rendering fault. Together they read as air thick enough to lose him in.
//
// Deliberately very slow: a band takes 15-25s to cross, which is far slower
// than anything else in this file. Fog that scrolls at a readable speed
// looks like a wipe transition; fog that barely moves is unsettling, which
// is the intent.
constexpr int FOG_BAND_COUNT = 9;
constexpr int FOG_TOP_Y = 6;
constexpr int FOG_BOTTOM_Y = 90;
constexpr unsigned long FOG_DRIFT_MIN_MS_PER_PX = 95;
constexpr unsigned long FOG_DRIFT_SPREAD_MS = 65;

// Bands wrap around the frame, so one can need drawing as two pieces.
void drawFogBand(IDisplay& display, int y, int h, int len, int offset,
                 uint8_t r, uint8_t g, uint8_t b) {
    int w = display.width();
    int x = offset % w;
    if (x < 0) {
        x += w;
    }

    int firstPiece = (x + len > w) ? (w - x) : len;
    display.fillRect(x, y, firstPiece, h, r, g, b);
    if (firstPiece < len) {
        display.fillRect(0, y, len - firstPiece, h, r, g, b);
    }
}

// frontPass picks which half gets drawn: the caller runs this once before
// the eyes with the ink colour, and once after them with the background,
// which is what puts some bands behind Peemo and some in front.
void drawFogBands(IDisplay& display, unsigned long nowMs, bool frontPass,
                  uint8_t r, uint8_t g, uint8_t b) {
    int span = FOG_BOTTOM_Y - FOG_TOP_Y;
    int step = span / FOG_BAND_COUNT;

    for (int i = 0; i < FOG_BAND_COUNT; i++) {
        // Alternating rather than random, so the two passes always interleave
        // vertically instead of occasionally stacking all of one colour.
        if (((i & 1) != 0) != frontPass) {
            continue;
        }

        // Same stateless hash-per-index approach the rain columns use: each
        // band gets its own thickness, length, speed and direction with
        // nothing stored between frames.
        unsigned long h = glitchHash((unsigned long)i, 5, 13);
        int y = FOG_TOP_Y + i * step + (int)(h % 3);
        // The front bands are deliberately thinner than the back ones. They
        // are the ones that erase, and at equal thickness four of them took
        // roughly three quarters of Peemo with them — which reads as him
        // being deleted rather than as fog drifting past. Thick banks
        // behind, thin wisps in front.
        int thickness = frontPass ? (2 + (int)((h >> 8) % 2))   // 2..3px
                                  : (3 + (int)((h >> 8) % 4));  // 3..6px
        int len = 44 + (int)((h >> 16) % 72);           // 44..115px
        unsigned long msPerPx = FOG_DRIFT_MIN_MS_PER_PX + ((h >> 4) % FOG_DRIFT_SPREAD_MS);
        int drift = (int)((nowMs / msPerPx) % (unsigned long)display.width());
        if ((h & 1) != 0) {
            drift = -drift; // half the bands drift the other way
        }

        drawFogBand(display, y, thickness, len, drift, r, g, b);
    }
}

// CLOUDY: a few clouds drifting across the sky above Peemo.
//
// Deliberately *not* a cloud sliding over the sun, which was the obvious
// idea. Both would be drawn in the theme's ink, so the cloud would not cover
// the sun — the two would fuse into one blob, the same trap that had the
// lightning bolt merging into the eyes. Covering one ink shape with another
// needs a background-coloured outline cut around it, which is a lot of
// machinery for a story the clouds already tell on their own.
//
// A cloud is a flat-bottomed slab with two humps on top. The flat bottom is
// what does most of the work: without it the shape reads as a blob, and with
// it as a cloud. It also keeps clouds clearly distinct from FOG's bands,
// which matters when both are the same colour — bands cross *through* Peemo,
// clouds are objects sitting above him.
struct CloudRect {
    int dx, dy, w, h;
};

constexpr int CLOUD_W = 60;
constexpr int CLOUD_H = 14;
constexpr int CLOUD_RECT_COUNT = 8;
constexpr CloudRect CLOUD_SHAPE[CLOUD_RECT_COUNT] = {
    {10,  0, 12, 3},  // left hump, crown
    {28,  1, 11, 2},  // middle hump, crown (lower, so they aren't triplets)
    {44,  0, 10, 3},  // right hump, crown
    { 6,  3, 20, 3},  // left hump, shoulders
    {25,  3, 18, 3},  // middle hump, shoulders
    {40,  3, 18, 3},  // right hump, shoulders
    { 3,  6, 54, 4},  // body
    { 0, 10, 60, 4},  // flat bottom
};

// Two rows rather than three, of longer clouds: fewer, wider shapes read as
// overcast sky, where three short ones read as three separate puffs.
constexpr int CLOUD_COUNT = 2;
constexpr int CLOUD_TOP_Y = 6;
constexpr int CLOUD_ROW_SPACING = 18;
// Faster than fog (which takes 15-25s to cross) and slower than anything
// else here: clouds move, mist hangs.
constexpr unsigned long CLOUD_DRIFT_MIN_MS_PER_PX = 55;
constexpr unsigned long CLOUD_DRIFT_SPREAD_MS = 42;

// Wraps around the frame like the fog bands do, so a cloud leaving one edge
// is already entering the other.
void drawCloudRect(IDisplay& display, int x, int y, int w, int h,
                   uint8_t r, uint8_t g, uint8_t b) {
    int frameW = display.width();
    int wrapped = x % frameW;
    if (wrapped < 0) {
        wrapped += frameW;
    }

    int firstPiece = (wrapped + w > frameW) ? (frameW - wrapped) : w;
    display.fillRect(wrapped, y, firstPiece, h, r, g, b);
    if (firstPiece < w) {
        display.fillRect(0, y, w - firstPiece, h, r, g, b);
    }
}

void drawClouds(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < CLOUD_COUNT; i++) {
        unsigned long hash = glitchHash((unsigned long)i, 7, 17);

        // Rows are laid out rather than hashed, so the clouds never stack on
        // one another; only the drift, the start offset and the flip vary.
        int y = CLOUD_TOP_Y + i * CLOUD_ROW_SPACING;
        unsigned long msPerPx = CLOUD_DRIFT_MIN_MS_PER_PX + ((hash >> 4) % CLOUD_DRIFT_SPREAD_MS);
        int drift = (int)((nowMs / msPerPx) % (unsigned long)display.width());
        int x = (int)((hash >> 12) % (unsigned long)display.width()) + drift;
        bool flipped = (hash & 1) != 0;

        for (int k = 0; k < CLOUD_RECT_COUNT; k++) {
            const CloudRect& piece = CLOUD_SHAPE[k];
            // Mirroring every other cloud is free variety — with one shape
            // and three copies on screen, the repetition is otherwise
            // obvious.
            int dx = flipped ? (CLOUD_W - piece.dx - piece.w) : piece.dx;
            drawCloudRect(display, x + dx, y + piece.dy, piece.w, piece.h, r, g, b);
        }
    }
}

constexpr int NOTIF_WEATHER_EYE_SIZE = 28;
constexpr int NOTIF_WEATHER_EYE_GAP = 10;
constexpr int NOTIF_WEATHER_EYE_Y = 44;
constexpr int NOTIF_WEATHER_EYES_CENTER_X = 44;
// CLEAR's sun only claims the top-right corner, not a whole column, so he
// shifts left far less than the umbrella asks for — just enough to leave a
// readable gap before the outermost ray.
constexpr int NOTIF_WEATHER_SUNNY_EYES_CENTER_X = 70;

void drawWeatherNotification(IDisplay& display, const FaceState& state,
                             const NotificationPalette& p, float openFactor) {
    // Each condition brings its own scenery; the ones with none yet fall
    // back to Peemo on his own with the message below, which is the honest
    // thing to show — an umbrella standing next to a "clear skies" alert
    // would actively contradict it.
    bool wet = state.weatherCondition == WeatherCondition::RAIN
            || state.weatherCondition == WeatherCondition::STORM;
    bool sunny = state.weatherCondition == WeatherCondition::CLEAR;
    bool foggy = state.weatherCondition == WeatherCondition::FOG;
    bool cloudy = state.weatherCondition == WeatherCondition::CLOUDY;

    // The bolt is furthest back of all — behind even the rain, so the drops
    // fall in front of it.
    if (state.weatherCondition == WeatherCondition::STORM && stormBoltStruck(state.nowMs)) {
        drawLightningBolt(display, p.inkR, p.inkG, p.inkB);
    }

    // Rain next, so the canopy and the eyes paint over it.
    if (wet) {
        drawRainfall(display, state.nowMs, p.inkR, p.inkG, p.inkB);
    }

    // Fog's back half, in ink, before the eyes.
    if (foggy) {
        drawFogBands(display, state.nowMs, false, p.inkR, p.inkG, p.inkB);
    }

    // Pushed left whenever there is scenery to make room for. CLEAR needs
    // it too, though less: centred, his right eye ends at x=113 and the
    // sun's leftmost ray starts at 114 — technically not overlapping, but
    // one pixel apart reads as cramped on the real panel.
    int eyesCenterX = display.width() / 2;
    if (wet) {
        eyesCenterX = NOTIF_WEATHER_EYES_CENTER_X;
    } else if (sunny) {
        eyesCenterX = NOTIF_WEATHER_SUNNY_EYES_CENTER_X;
    }
    drawNotificationEyes(display, eyesCenterX, NOTIF_WEATHER_EYE_Y,
                         NOTIF_WEATHER_EYE_SIZE, NOTIF_WEATHER_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);

    if (wet) {
        drawUmbrella(display, p.inkR, p.inkG, p.inkB);
    } else if (sunny) {
        drawSun(display, state.nowMs, p.inkR, p.inkG, p.inkB);
    } else if (foggy) {
        // Fog's front half, in the background colour, *after* the eyes — this
        // is the pass that eats into him.
        drawFogBands(display, state.nowMs, true, p.bgR, p.bgG, p.bgB);
    } else if (cloudy) {
        // Clouds sit above the eyes and never reach them, so unlike the
        // umbrella or the sun this needs no rearranging of the face.
        drawClouds(display, state.nowMs, p.inkR, p.inkG, p.inkB);
    }
}

// Achievements (see ACHIEVEMENT in PROTOCOL.md): each of the 10 gets its own
// full-size main artwork — a moon, a sunrise, a gamepad, and so on — with a
// small trophy badge tucked in the top-right corner as the one constant that
// says "this is an achievement" across all 10, the way a game's toast always
// carries *a* trophy icon alongside whatever you actually earned. The
// trophy is deliberately the small, secondary element here, not the star of
// the show — a first pass had this backwards (one big bouncing trophy with a
// tiny accent on it), which buried the very thing meant to make each
// achievement feel distinct. Eyes stay small and to the left, same "eyes are
// the constant, artwork is the extra" layout COFFEE's own notification
// already uses — reusing its exact eye geometry rather than retuning a
// second set of constants for what would look identical on screen.
constexpr int NOTIF_ACHV_EYES_CENTER_X = NOTIF_COFFEE_EYES_CENTER_X;
constexpr int NOTIF_ACHV_EYE_Y = NOTIF_COFFEE_EYE_Y;
constexpr int NOTIF_ACHV_EYE_SIZE = NOTIF_COFFEE_EYE_SIZE;
constexpr int NOTIF_ACHV_EYE_GAP = NOTIF_COFFEE_EYE_GAP;

// Where the main artwork sits — same general area COFFEE's cup and WEATHER's
// umbrella occupy, bottom-anchored so every icon's "ground" lines up
// regardless of how tall it is.
constexpr int ACHV_ART_CX = 114;
constexpr int ACHV_ART_BASE_Y = 82;

// A small triangle-wave sway/bob, reused by several of the icons below — the
// same "no persistent state, driven purely off nowMs" approach every other
// looping animation in this file already uses, just parameterized by
// period/amplitude instead of hardcoded per caller.
int achvSwayPx(unsigned long nowMs, unsigned long periodMs, int amplitude) {
    unsigned long t = nowMs % periodMs;
    unsigned long half = periodMs / 2;
    if (t < half) {
        return -amplitude + (int)((unsigned long)(2 * amplitude) * t / half);
    }
    return amplitude - (int)((unsigned long)(2 * amplitude) * (t - half) / half);
}

// The trophy badge's entrance: a breakpoint table rather than a curve (same
// idiom peemo84LampLevel already uses for its own lamp-strike animation) — a
// sharp rise, an overshoot past the resting spot, a small undershoot
// settling back, then still. Bounded (see FaceState::notificationStartedMs),
// unlike the idle bob below which loops for as long as the notification
// stays up. Written for the *badge's* small scale directly — a first pass
// reused a big trophy's own keyframes scaled down, which was more indirect
// than just picking small numbers to begin with.
struct TrophyKeyframe { unsigned long t; int y; };
constexpr TrophyKeyframe TROPHY_BADGE_KEYFRAMES[] = {
    {0, 14}, {250, -2}, {400, 1}, {550, 0},
};
constexpr int TROPHY_BADGE_KEYFRAME_COUNT = 4;

int trophyBadgeBounceOffset(unsigned long sinceStart) {
    if (sinceStart >= TROPHY_BADGE_KEYFRAMES[TROPHY_BADGE_KEYFRAME_COUNT - 1].t) {
        return 0;
    }
    for (int i = 0; i < TROPHY_BADGE_KEYFRAME_COUNT - 1; i++) {
        if (sinceStart >= TROPHY_BADGE_KEYFRAMES[i].t && sinceStart < TROPHY_BADGE_KEYFRAMES[i + 1].t) {
            unsigned long span = TROPHY_BADGE_KEYFRAMES[i + 1].t - TROPHY_BADGE_KEYFRAMES[i].t;
            unsigned long into = sinceStart - TROPHY_BADGE_KEYFRAMES[i].t;
            int delta = TROPHY_BADGE_KEYFRAMES[i + 1].y - TROPHY_BADGE_KEYFRAMES[i].y;
            return TROPHY_BADGE_KEYFRAMES[i].y + (int)((long)delta * (long)into / (long)span);
        }
    }
    return 0;
}

// A tiny continuous bob once the entrance settles, so the badge doesn't just
// sit dead still for the rest of the notification's 10s — same reasoning
// COFFEE's steam keeps looping instead of playing once.
int trophyBadgeIdleBobPx(unsigned long nowMs) {
    return achvSwayPx(nowMs, 1400, 1);
}

// Tucked in the top-right corner — every notification screen leaves that
// strip empty (the persistent WEATHER/TIME badges that normally live there
// don't draw while a notification owns the frame), and it stays clear of
// every achievement's own main artwork below, which all sit lower and more
// central.
constexpr int TROPHY_BADGE_CX = 146;
constexpr int TROPHY_BADGE_TOP_Y = 8;
// EARLY_BIRD's own spot for the badge (see drawAchievementNotification) —
// its sun rises into the usual top-right corner, so the badge sits just
// above the message text instead (badge height is ~14px; the 22px margin
// leaves some breathing room above NOTIFICATION_TEXT_TOP_Y).
constexpr int TROPHY_BADGE_BOTTOM_Y = NOTIFICATION_TEXT_TOP_Y - 22;
constexpr int TROPHY_BADGE_ROW_H = 2;
constexpr int TROPHY_BADGE_BOWL_ROWS = 4;
constexpr int TROPHY_BADGE_BOWL_HALF_W[TROPHY_BADGE_BOWL_ROWS] = {6, 5, 4, 3};
constexpr int TROPHY_BADGE_HANDLE_ROW = 1;
constexpr int TROPHY_BADGE_HANDLE_W = 2;
constexpr int TROPHY_BADGE_HANDLE_H = 3;
constexpr int TROPHY_BADGE_HANDLE_GAP = 2;
constexpr int TROPHY_BADGE_STEM_W = 2;
constexpr int TROPHY_BADGE_STEM_H = 4;
constexpr int TROPHY_BADGE_FOOT_W = 8;
constexpr int TROPHY_BADGE_FOOT_H = 2;

void drawTrophyBadge(IDisplay& display, int cx, int topY, uint8_t r, uint8_t g, uint8_t b) {
    int y = topY;
    for (int row = 0; row < TROPHY_BADGE_BOWL_ROWS; row++) {
        int halfW = TROPHY_BADGE_BOWL_HALF_W[row];
        display.fillRect(cx - halfW, y, halfW * 2, TROPHY_BADGE_ROW_H, r, g, b);

        if (row == TROPHY_BADGE_HANDLE_ROW) {
            int handleY = y - 1;
            display.fillRect(cx - halfW - TROPHY_BADGE_HANDLE_GAP - TROPHY_BADGE_HANDLE_W, handleY,
                             TROPHY_BADGE_HANDLE_W, TROPHY_BADGE_HANDLE_H, r, g, b);
            display.fillRect(cx + halfW + TROPHY_BADGE_HANDLE_GAP, handleY,
                             TROPHY_BADGE_HANDLE_W, TROPHY_BADGE_HANDLE_H, r, g, b);
        }

        y += TROPHY_BADGE_ROW_H;
    }

    display.fillRect(cx - TROPHY_BADGE_STEM_W / 2, y, TROPHY_BADGE_STEM_W, TROPHY_BADGE_STEM_H, r, g, b);
    y += TROPHY_BADGE_STEM_H;

    display.fillRect(cx - TROPHY_BADGE_FOOT_W / 2, y, TROPHY_BADGE_FOOT_W, TROPHY_BADGE_FOOT_H, r, g, b);
}

// NIGHT_OWL: a real stepped circle — same technique CLEAR's own sun uses
// (SUN_DISC_HALF_W above), not drawWeatherMoon's rounded-square cut, which
// only reads as round at that badge's tiny 8px size; scaled up to this
// notification's size it came out looking like a square with clipped
// corners. Two discs of the same radius, one in ink and one offset up-right
// in background colour to bite a crescent out of it — with two actual
// circles (rather than two rounded squares) the bite comes out smoothly
// curved on its own, no separate notch-fill needed the way
// drawWeatherMoon's square-based cut requires. Stars twinkle in and out via
// glitchHash across the *whole* frame, not just around the moon — a
// dedicated eyeIndex (50) so their flicker never correlates with the eyes'
// own glitch elsewhere in this file. Landing on the eyes or the trophy badge
// is harmless (same ink colour as the eyes, and the badge is small enough
// that an occasional star behind it goes unnoticed); staying above the text
// zone (y >= NOTIFICATION_TEXT_TOP_Y) is the one boundary that matters, so a
// star never reads as stray noise behind the message.
constexpr int NIGHT_OWL_MOON_R = 20;
// Half-width per |dy| from the centre, 0..NIGHT_OWL_MOON_R — a real
// sqrt(r^2 - dy^2) circle, not hand-tuned like SUN_DISC_HALF_W's is.
constexpr int NIGHT_OWL_MOON_HALF_W[NIGHT_OWL_MOON_R + 1] = {
    20, 20, 20, 20, 20, 19, 19, 19, 18, 18, 17, 17, 16, 15, 14, 13, 12, 11, 9, 6, 0,
};
constexpr int NIGHT_OWL_MOON_CUT_OFFSET = 10;
constexpr int NIGHT_OWL_STAR_COUNT = 14;

void drawAchvMoonDisc(IDisplay& display, int cx, int cy, uint8_t r, uint8_t g, uint8_t b) {
    for (int dy = -NIGHT_OWL_MOON_R; dy <= NIGHT_OWL_MOON_R; dy++) {
        int halfW = NIGHT_OWL_MOON_HALF_W[dy < 0 ? -dy : dy];
        if (halfW <= 0) {
            continue;
        }
        display.fillRect(cx - halfW, cy + dy, halfW * 2, 1, r, g, b);
    }
}

void drawAchvNightOwl(IDisplay& display, unsigned long nowMs, int cx,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int moonCy = 18 + NIGHT_OWL_MOON_R;
    drawAchvMoonDisc(display, cx, moonCy, r, g, b);
    drawAchvMoonDisc(display, cx + NIGHT_OWL_MOON_CUT_OFFSET, moonCy - NIGHT_OWL_MOON_CUT_OFFSET, bgR, bgG, bgB);

    for (int i = 0; i < NIGHT_OWL_STAR_COUNT; i++) {
        unsigned long h = glitchHash(nowMs / 400, i, 50);
        if (h % 3 != 0) {
            continue;
        }
        int sx = (int)(h % (unsigned long)display.width());
        int sy = 4 + (int)((h >> 5) % (unsigned long)(NOTIFICATION_TEXT_TOP_Y - 8));
        display.fillRect(sx, sy, 1, 1, r, g, b);
    }
}

// ONE_MORE_GAME: the same body/grip/d-pad/button composition PLAYING's own
// corner gamepad uses, just twice the scale for this notification's own art
// area — bgR/G/B is a parameter (unlike the corner icon's own hardcoded
// black cuts) since P2M2's notification ground is navy on a light plate,
// not black.
void drawAchvGamepad(IDisplay& display, int cx, int cy, uint8_t r, uint8_t g, uint8_t b,
                     uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int baseX = cx - 14, baseY = cy - 8;
    display.fillRect(baseX, baseY, 28, 16, r, g, b);
    display.fillRect(baseX - 4, baseY + 8, 6, 6, r, g, b);
    display.fillRect(baseX + 26, baseY + 8, 6, 6, r, g, b);

    display.fillRect(baseX + 6, baseY + 4, 2, 8, bgR, bgG, bgB);
    display.fillRect(baseX + 2, baseY + 8, 10, 2, bgR, bgG, bgB);
    display.fillRect(baseX + 18, baseY + 4, 4, 4, bgR, bgG, bgB);
    display.fillRect(baseX + 22, baseY + 8, 4, 4, bgR, bgG, bgB);
}

// VICTORY_ROYALE: one plain upright sword — two rotated crossed swords built
// from fillQuad kept coming out illegible at this resolution no matter how
// the blade/guard were reshaped, so this drops rotation entirely and goes
// back to the same "stack plain fillRects, top to bottom" composition every
// other icon here already uses (the trophy badge, the gamepad, the coffee
// cup): a tapering tip, a straight blade, a wide guard bar, a grip, a
// pommel, all axis-aligned. Plainer than the two-sword idea, but actually
// reads as a sword instead of an ambiguous blob.
constexpr int ACHV_SWORD_BLADE_HALF_W = 3;
constexpr int ACHV_SWORD_BLADE_H = 26;
constexpr int ACHV_SWORD_TIP_ROWS = 4;
constexpr int ACHV_SWORD_TIP_ROW_H = 2;
constexpr int ACHV_SWORD_TIP_HALF_W[ACHV_SWORD_TIP_ROWS] = {3, 2, 1, 0};
constexpr int ACHV_SWORD_GUARD_HALF_W = 10;
constexpr int ACHV_SWORD_GUARD_H = 3;
constexpr int ACHV_SWORD_GRIP_HALF_W = 2;
constexpr int ACHV_SWORD_GRIP_H = 8;
constexpr int ACHV_SWORD_POMMEL_HALF_W = 4;
constexpr int ACHV_SWORD_POMMEL_H = 4;

// baseY is the pommel's own bottom edge — everything else stacks upward
// from there, same bottom-anchored convention the other achievement icons
// use against ACHV_ART_BASE_Y.
void drawAchvSword(IDisplay& display, int cx, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    int y = baseY;

    y -= ACHV_SWORD_POMMEL_H;
    display.fillRect(cx - ACHV_SWORD_POMMEL_HALF_W, y, ACHV_SWORD_POMMEL_HALF_W * 2, ACHV_SWORD_POMMEL_H, r, g, b);

    y -= ACHV_SWORD_GRIP_H;
    display.fillRect(cx - ACHV_SWORD_GRIP_HALF_W, y, ACHV_SWORD_GRIP_HALF_W * 2, ACHV_SWORD_GRIP_H, r, g, b);

    y -= ACHV_SWORD_GUARD_H;
    display.fillRect(cx - ACHV_SWORD_GUARD_HALF_W, y, ACHV_SWORD_GUARD_HALF_W * 2, ACHV_SWORD_GUARD_H, r, g, b);

    y -= ACHV_SWORD_BLADE_H;
    display.fillRect(cx - ACHV_SWORD_BLADE_HALF_W, y, ACHV_SWORD_BLADE_HALF_W * 2, ACHV_SWORD_BLADE_H, r, g, b);

    for (int i = 0; i < ACHV_SWORD_TIP_ROWS; i++) {
        y -= ACHV_SWORD_TIP_ROW_H;
        int halfW = ACHV_SWORD_TIP_HALF_W[i];
        if (halfW > 0) {
            display.fillRect(cx - halfW, y, halfW * 2, ACHV_SWORD_TIP_ROW_H, r, g, b);
        }
    }
}

// AUDIOPHILE: four of MUSIC's own corner notes, staggered in x and bobbing
// out of phase (different periods, and a nowMs offset per note) so they read
// as an equalizer rather than four copies moving in lockstep.
void drawAchvNotes(IDisplay& display, unsigned long nowMs, int cx, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    constexpr int count = 4;
    constexpr int xOffsets[count] = {-18, -6, 6, 18};
    constexpr unsigned long periods[count] = {700, 850, 620, 780};
    constexpr unsigned long phaseOffsets[count] = {0, 137, 274, 411};
    for (int i = 0; i < count; i++) {
        int bob = achvSwayPx(nowMs + phaseOffsets[i], periods[i], 8);
        drawMusicNote(display, cx + xOffsets[i] - 2, baseY - 4 + bob, r, g, b);
    }
}

// BREAK_TAKER: a stick figure with arms raised in a stretch, bobbing gently
// — the one main visual that's a little person rather than an object,
// matching what this achievement is actually about.
void drawAchvStretch(IDisplay& display, unsigned long nowMs, int cx, int baseY, uint8_t r, uint8_t g, uint8_t b) {
    int bob = achvSwayPx(nowMs, 1600, 4);
    int headY = baseY - 34 + bob;
    display.fillRect(cx - 4, headY, 8, 8, r, g, b);
    display.fillRect(cx - 2, headY + 8, 4, 16, r, g, b);
    for (int i = 0; i < 12; i++) {
        display.fillRect(cx - 2 - i, headY + 8 - i, 2, 2, r, g, b);
        display.fillRect(cx + 2 + i, headY + 8 - i, 2, 2, r, g, b);
    }
    display.fillRect(cx - 6, headY + 24, 3, 10, r, g, b);
    display.fillRect(cx + 3, headY + 24, 3, 10, r, g, b);
}

// AI_OVERLOAD's main visual is the notification's own eyes, sliced into the
// same jittering horizontal bands THINKING already uses — reproducing
// drawNotificationEyes' geometry by hand (rather than adding a "glitch"
// flag to that shared function) so every other notification's eyes stay
// exactly as simple as they already are.
void drawAchvEyesGlitch(IDisplay& display, int centerX, int topY, int size, int gap,
                        float openFactor, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b) {
    int h = (int)(size * openFactor);
    if (h < MIN_EYE_HEIGHT) {
        h = MIN_EYE_HEIGHT;
    }
    int totalWidth = size * 2 + gap;
    int leftX = centerX - totalWidth / 2;
    int top = topY + (size - h) / 2;
    drawEyeGlitch(display, leftX, top, size, h, nowMs, 0, r, g, b);
    drawEyeGlitch(display, leftX + size + gap, top, size, h, nowMs, 1, r, g, b);
}

// IDENTITY_CRISIS's main visual is the notification's own eye color cycling
// through a stand-in for each theme's own palette — "which Peemo are we
// today" applied to the one thing that's supposed to look the same every
// time. Deliberately independent of the *actual* active theme (state.theme):
// this is celebrating having tried all of them, not showing whichever one
// happens to be current.
void achvIdentityCrisisColor(unsigned long nowMs, uint8_t& r, uint8_t& g, uint8_t& b) {
    constexpr unsigned long cycleMs = 450;
    int index = (int)((nowMs / cycleMs) % 4);
    switch (index) {
        case 0: r = 0;   g = 200; b = 190; break; // Peemo Classic's teal
        case 1: r = MATRIX_R; g = MATRIX_G; b = MATRIX_B; break;
        case 2: r = PEEMO84_INK_R; g = PEEMO84_INK_G; b = PEEMO84_INK_B; break;
        default: r = 220; g = 40; b = 60; break;  // stands in for P2M2's red lamp
    }
}

// Shared by COFFEE_MACHINE (see that case's own comment) — the exact same
// mug drawCoffeeNotification draws for a plain COFFEE notification, at that
// same position, since this notification's eye layout is identical to
// COFFEE's own and the cup fits without retuning a single constant.
void drawAchvCoffeeCup(IDisplay& display, unsigned long nowMs, uint8_t r, uint8_t g, uint8_t b,
                       uint8_t bgR, uint8_t bgG, uint8_t bgB) {
    int sipDx = 0, sipDy = 0;
    coffeeSipOffset(nowMs, &sipDx, &sipDy);
    drawCoffeeCupAt(display, nowMs, NOTIF_COFFEE_CUP_X + sipDx, NOTIF_COFFEE_CUP_Y + sipDy,
                    NOTIF_COFFEE_CUP_W, NOTIF_COFFEE_CUP_H, NOTIF_COFFEE_STEAM_RISE_PX,
                    r, g, b, bgR, bgG, bgB);
}

// EARLY_BIRD: CLEAR's own turning sun (see drawSun above), risen up from
// below the frame into the top of the screen instead of sitting fixed in
// the corner — the sunrise itself is the animation, so the trophy badge
// moves down to the bottom for this one achievement (see
// drawAchievementNotification) rather than sharing the top with it.
// Smoothstep-eased (same t*t*(3-2t) curve used elsewhere in this file) over
// a bounded window anchored on notificationStartedMs, then holds at rest —
// CLEAR's own spin keeps running throughout regardless of position, since
// that part of drawSun is driven by nowMs alone.
constexpr unsigned long ACHV_SUNRISE_DURATION_MS = 1400;
constexpr int ACHV_SUNRISE_REST_Y = 34;

int achvSunriseY(unsigned long sinceStart, int startY, int restY) {
    if (sinceStart >= ACHV_SUNRISE_DURATION_MS) {
        return restY;
    }
    float k = (float)sinceStart / (float)ACHV_SUNRISE_DURATION_MS;
    float eased = k * k * (3.0f - 2.0f * k);
    return startY - (int)((float)(startY - restY) * eased);
}

void drawAchievementNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p, float eyeOpenFactor) {
    unsigned long sinceStart = state.nowMs - state.notificationStartedMs;

    uint8_t r = p.inkR, g = p.inkG, b = p.inkB;
    if (state.achievementIcon == AchievementIcon::IDENTITY_CRISIS) {
        achvIdentityCrisisColor(state.nowMs, r, g, b);
    }

    if (state.achievementIcon == AchievementIcon::AI_OVERLOAD) {
        // MATRIX's own digital-rain effect (see drawMatrixRain above),
        // filling the whole frame behind everything else rather than the
        // bounded log region it normally replaces — drawn first so the
        // glitching eyes and the trophy badge both land on top of it,
        // instead of rain characters cutting through either.
        drawMatrixRain(display, state.nowMs, 0, NOTIFICATION_TEXT_TOP_Y, r, g, b);
        drawAchvEyesGlitch(display, NOTIF_ACHV_EYES_CENTER_X, NOTIF_ACHV_EYE_Y,
                          NOTIF_ACHV_EYE_SIZE, NOTIF_ACHV_EYE_GAP, eyeOpenFactor,
                          state.nowMs, r, g, b);
    } else {
        drawNotificationEyes(display, NOTIF_ACHV_EYES_CENTER_X, NOTIF_ACHV_EYE_Y,
                             NOTIF_ACHV_EYE_SIZE, NOTIF_ACHV_EYE_GAP, eyeOpenFactor,
                             r, g, b, p.bgR, p.bgG, p.bgB);
    }

    switch (state.achievementIcon) {
        case AchievementIcon::FIRST_CONTACT:
            // The exact same waving hand BYE uses, mirrored onto the right
            // side of the screen (see drawByeHand's own comment) rather than
            // a hand drawn from scratch.
            drawByeHand(display, state.nowMs, r, g, b, display.width() - BYE_HAND_PIVOT_X, -BYE_HAND_FLIP_X);
            break;
        case AchievementIcon::EARLY_BIRD: {
            int startY = display.height() + SUN_DISC_R + SUN_RAY_INNER_R + SUN_RAY_STEP_PX;
            int sunY = achvSunriseY(sinceStart, startY, ACHV_SUNRISE_REST_Y);
            drawSun(display, state.nowMs, r, g, b, ACHV_ART_CX, sunY);
            break;
        }
        case AchievementIcon::NIGHT_OWL:
            drawAchvNightOwl(display, state.nowMs, ACHV_ART_CX, r, g, b, p.bgR, p.bgG, p.bgB);
            break;
        case AchievementIcon::COFFEE_MACHINE:
            drawAchvCoffeeCup(display, state.nowMs, r, g, b, p.bgR, p.bgG, p.bgB);
            break;
        case AchievementIcon::ONE_MORE_GAME:
            drawAchvGamepad(display, ACHV_ART_CX, ACHV_ART_BASE_Y - 8, r, g, b, p.bgR, p.bgG, p.bgB);
            break;
        case AchievementIcon::VICTORY_ROYALE:
            drawAchvSword(display, ACHV_ART_CX, ACHV_ART_BASE_Y, r, g, b);
            break;
        case AchievementIcon::AI_OVERLOAD:
            // The glitching eyes above are this one's whole main visual.
            break;
        case AchievementIcon::AUDIOPHILE:
            drawAchvNotes(display, state.nowMs, ACHV_ART_CX, ACHV_ART_BASE_Y, r, g, b);
            break;
        case AchievementIcon::BREAK_TAKER:
            drawAchvStretch(display, state.nowMs, ACHV_ART_CX, ACHV_ART_BASE_Y, r, g, b);
            break;
        case AchievementIcon::IDENTITY_CRISIS:
            // The cycling eye color above is this one's whole main visual.
            break;
    }

    // The trophy badge is always the notification's own ink color, never
    // IDENTITY_CRISIS's cycling one above — it staying put in one steady
    // color is what makes it read as a fixed "achievement" emblem rather
    // than one more moving part of that particular achievement's effect.
    // EARLY_BIRD is the one exception to the badge's usual top-right spot:
    // its sun rises up into that exact corner, so the badge moves down to
    // sit just above the message text instead of colliding with it.
    int badgeTopY = (state.achievementIcon == AchievementIcon::EARLY_BIRD)
        ? TROPHY_BADGE_BOTTOM_Y
        : TROPHY_BADGE_TOP_Y;
    int badgeOffset = trophyBadgeBounceOffset(sinceStart) + trophyBadgeIdleBobPx(state.nowMs);
    drawTrophyBadge(display, TROPHY_BADGE_CX, badgeTopY + badgeOffset, p.inkR, p.inkG, p.inkB);
}

// SWEATING as a notification (Brobot.Sender's Alertas de desempenho): the
// usual centered notification eyes, but worried-slanted, with the sweat
// drop sliding down beside the right one. Its travel stops well short of
// NOTIFICATION_TEXT_TOP_Y, so it never runs into the message.
void drawSweatingNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                              float eyeOpenFactor) {
    int h = (int)(NOTIF_EYE_SIZE * eyeOpenFactor);
    if (h < MIN_EYE_HEIGHT) {
        h = MIN_EYE_HEIGHT;
    }
    int leftX = display.width() / 2 - (NOTIF_EYE_SIZE * 2 + NOTIF_EYE_GAP) / 2;
    int rightX = leftX + NOTIF_EYE_SIZE + NOTIF_EYE_GAP;
    int top = NOTIF_EYE_Y + (NOTIF_EYE_SIZE - h) / 2;
    drawEyeWorried(display, leftX, top, NOTIF_EYE_SIZE, h, true, p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
    drawEyeWorried(display, rightX, top, NOTIF_EYE_SIZE, h, false, p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
    // The message's own color: plain white in CLASSIC (distinct from the
    // eyes' ink whatever CLASSICCOLOR is), the theme ink elsewhere.
    drawSweatDrop(display, rightX + NOTIF_EYE_SIZE + 3, top + worriedSlantPx(h), 28, state.nowMs,
                  p.textR, p.textG, p.textB);
}

// SATELLITE (a famous satellite crossing the user's sky) and SPACE (the
// same scene minus the satellite, for any other space remark): Peemo's eyes, ~20%
// smaller than the usual notification eyes so the sky around them reads as
// sky, under a starry backdrop, with a satellite — tilted ~30deg, right
// wing up, so it reads as something flying rather than a flat icon —
// gliding across the top left to right along a shallow arc (higher in the
// middle, like a real pass rising and setting) and the eyes sliding
// sideways to follow it. Drawn from primitives like every other icon here
// rather than a bitmap: IDisplay has no blit, and on the virtual display
// every pixel would be its own wire command.
constexpr unsigned long SPACE_PASS_CYCLE_MS = 5000; // ~2 passes inside the 10s notification
constexpr unsigned long SPACE_PASS_TRAVEL_MS = 4200; // the rest is the gap before it comes round again
constexpr int SPACE_SAT_RADIUS = 21;  // bounding half-size of the tilted satellite (wing tip to centre)
constexpr int SPACE_SAT_TOP_Y = 10;   // arc apex (centre line), mid-pass
constexpr int SPACE_SAT_EDGE_Y = 19;  // centre line at the frame edges
// 30deg, as plain constants: the native build's Arduino.h shim doesn't wire
// up <math.h>, so cos isn't safe to call (see the CLEAR sun's note).
constexpr float SPACE_SAT_COS = 0.8660254f;
constexpr float SPACE_SAT_SIN = 0.5f;
constexpr int SPACE_EYE_SIZE = 32; // NOTIF_EYE_SIZE * 0.8
constexpr int SPACE_EYE_GAP = 13;
constexpr int SPACE_EYE_Y = NOTIF_EYE_Y + (NOTIF_EYE_SIZE - SPACE_EYE_SIZE) / 2; // same centre line as the usual eyes
constexpr int SPACE_EYE_FOLLOW_PX = 8;

// Kept out of the eyes' box (x ~27-133 once they slide, y 34-66) and above
// the message.
constexpr int SPACE_STAR_COUNT = 12;
constexpr int SPACE_STARS[SPACE_STAR_COUNT][2] = {
    {6, 6}, {24, 22}, {52, 3}, {96, 14}, {124, 4}, {150, 24},
    {10, 44}, {148, 48}, {16, 74}, {140, 82}, {60, 84}, {104, 80},
};

// What the untilted satellite has at local point (lx, ly), centre at 0,0:
// a body, two solar-panel wings on short arms with background cell
// dividers (a plain bar would read as a stick, not as panels), and an
// antenna whose tip is the beacon.
enum class SatPixel : uint8_t { NONE, INK, GAP, BEACON };

SatPixel satellitePixelAt(float lx, float ly) {
    float ax = lx < 0 ? -lx : lx;
    float ay = ly < 0 ? -ly : ly;
    if (ax < 4.0f && ay < 4.0f) return SatPixel::INK;                    // body
    if (ax < 7.0f && ay < 1.0f) return SatPixel::INK;                    // arms
    if (ax >= 7.0f && ax < 18.0f && ay < 3.0f) {                         // wings
        float cell = ax - 7.0f;
        if ((cell >= 3.0f && cell < 4.0f) || (cell >= 7.0f && cell < 8.0f)) return SatPixel::GAP;
        return SatPixel::INK;
    }
    if (lx >= 0.0f && lx < 1.0f && ly >= -8.0f && ly < -4.0f) return SatPixel::INK; // antenna
    if (lx >= -1.0f && lx < 2.0f && ly >= -10.0f && ly < -8.0f) return SatPixel::BEACON;
    return SatPixel::NONE;
}

// Rasterized by inverse mapping: every screen pixel in the bounding box is
// rotated back into the satellite's own frame and looked up there, which
// can't leave holes the way rotating each shape pixel forward would. Each
// row is emitted as horizontal runs of one colour, so a frame costs a few
// dozen fillRects rather than one per pixel.
void drawSatellite(IDisplay& display, int cx, int cy, unsigned long nowMs, const NotificationPalette& p) {
    bool beaconOn = notifBlinkDotOn(nowMs);
    for (int y = cy - SPACE_SAT_RADIUS; y <= cy + SPACE_SAT_RADIUS; y++) {
        int runStart = 0;
        SatPixel runKind = SatPixel::NONE;
        for (int x = cx - SPACE_SAT_RADIUS; x <= cx + SPACE_SAT_RADIUS + 1; x++) {
            SatPixel kind = SatPixel::NONE;
            if (x <= cx + SPACE_SAT_RADIUS) {
                float dx = (float)x + 0.5f - (float)cx;
                float dy = (float)y + 0.5f - (float)cy;
                // Inverse of a counter-clockwise (right wing up) screen tilt.
                float lx = dx * SPACE_SAT_COS - dy * SPACE_SAT_SIN;
                float ly = dx * SPACE_SAT_SIN + dy * SPACE_SAT_COS;
                kind = satellitePixelAt(lx, ly);
                if (kind == SatPixel::BEACON && !beaconOn) kind = SatPixel::NONE;
            }
            if (kind != runKind) {
                if (runKind == SatPixel::INK) {
                    display.fillRect(runStart, y, x - runStart, 1, p.inkR, p.inkG, p.inkB);
                } else if (runKind == SatPixel::GAP) {
                    display.fillRect(runStart, y, x - runStart, 1, p.bgR, p.bgG, p.bgB);
                } else if (runKind == SatPixel::BEACON) {
                    display.fillRect(runStart, y, x - runStart, 1, p.textR, p.textG, p.textB);
                }
                runStart = x;
                runKind = kind;
            }
        }
    }
}

void drawSpaceNotification(IDisplay& display, const FaceState& state, const NotificationPalette& p,
                           float openFactor, bool withSatellite) {
    // Each star blinks off briefly on its own period, so the sky twinkles
    // unevenly instead of pulsing as one; every third one is a small cross.
    for (int i = 0; i < SPACE_STAR_COUNT; i++) {
        unsigned long period = 1300 + (unsigned long)i * 170;
        if ((state.nowMs + (unsigned long)i * 577) % period < 160) {
            continue;
        }
        int sx = SPACE_STARS[i][0];
        int sy = SPACE_STARS[i][1];
        display.fillRect(sx, sy, 1, 1, p.textR, p.textG, p.textB);
        if (i % 3 == 0) {
            display.fillRect(sx - 1, sy, 3, 1, p.textR, p.textG, p.textB);
            display.fillRect(sx, sy - 1, 1, 3, p.textR, p.textG, p.textB);
        }
    }

    // From the notification's own start, so the first pass always enters
    // from the left edge instead of popping up mid-sky.
    unsigned long t = (state.nowMs - state.notificationStartedMs) % SPACE_PASS_CYCLE_MS;
    int eyeDx;
    if (!withSatellite) {
        eyeDx = 0; // SPACE: just the starry sky, nothing to follow
    } else if (t < SPACE_PASS_TRAVEL_MS) {
        float u = (float)t / (float)SPACE_PASS_TRAVEL_MS;
        int startX = -SPACE_SAT_RADIUS;
        int endX = display.width() + SPACE_SAT_RADIUS;
        int satX = startX + (int)(u * (float)(endX - startX));
        float edge = 2.0f * u - 1.0f;
        int satY = SPACE_SAT_TOP_Y + (int)((float)(SPACE_SAT_EDGE_Y - SPACE_SAT_TOP_Y) * edge * edge);
        drawSatellite(display, satX, satY, state.nowMs, p);

        eyeDx = (satX - display.width() / 2) / 8;
    } else {
        // Satellite gone: the eyes drift back to the left edge, where the
        // next pass will come in, rather than snapping there.
        float u = (float)(t - SPACE_PASS_TRAVEL_MS) / (float)(SPACE_PASS_CYCLE_MS - SPACE_PASS_TRAVEL_MS);
        eyeDx = SPACE_EYE_FOLLOW_PX - (int)(u * 2.0f * SPACE_EYE_FOLLOW_PX);
    }
    if (eyeDx > SPACE_EYE_FOLLOW_PX) eyeDx = SPACE_EYE_FOLLOW_PX;
    if (eyeDx < -SPACE_EYE_FOLLOW_PX) eyeDx = -SPACE_EYE_FOLLOW_PX;

    drawNotificationEyes(display, display.width() / 2 + eyeDx, SPACE_EYE_Y,
                         SPACE_EYE_SIZE, SPACE_EYE_GAP, openFactor,
                         p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
}

void drawNotificationScreen(IDisplay& display, const FaceState& state) {
    NotificationPalette p = notificationPalette(state);

    // A storm's flash inverts the whole palette for a few frames: the ground
    // becomes the theme's own colour and everything drawn on it becomes the
    // ground. Done here, before the clear, so every later draw inherits it
    // without knowing anything about lightning.
    if (state.expression == Expression::WEATHER
        && state.weatherCondition == WeatherCondition::STORM
        && stormFlashActive(state.nowMs)) {
        NotificationPalette lit = p;
        lit.bgR = p.inkR; lit.bgG = p.inkG; lit.bgB = p.inkB;
        lit.inkR = p.bgR; lit.inkG = p.bgG; lit.inkB = p.bgB;
        lit.textR = p.bgR; lit.textG = p.bgG; lit.textB = p.bgB;
        p = lit;
    }

    display.clear(p.bgR, p.bgG, p.bgB);

    unsigned long sinceStart = state.nowMs - state.notificationStartedMs;

    if (state.expression == Expression::COFFEE) {
        // Ordinary blinking, straight off Personality's own blink clock —
        // no separate animation needed for a face that's simply awake.
        drawCoffeeNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::WEATHER) {
        drawWeatherNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::SLEEPY) {
        drawNotificationEyes(display, display.width() / 2, NOTIF_EYE_Y,
                             NOTIF_EYE_SIZE, NOTIF_EYE_GAP,
                             sleepyNotificationOpen(sinceStart),
                             p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
    } else if (state.expression == Expression::ACHIEVEMENT) {
        drawAchievementNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::EMAIL) {
        drawEmailNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::MEETING) {
        drawMeetingNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::BYE) {
        drawByeNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::REPORT) {
        drawReportNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::SWEATING) {
        drawSweatingNotification(display, state, p, 1.0f - state.blinkAmount);
    } else if (state.expression == Expression::SATELLITE) {
        drawSpaceNotification(display, state, p, 1.0f - state.blinkAmount, true);
    } else if (state.expression == Expression::SPACE) {
        drawSpaceNotification(display, state, p, 1.0f - state.blinkAmount, false);
    } else {
        // Any notification without artwork of its own: just Peemo, blinking,
        // with the message below. There is deliberately no placeholder
        // graphic — an empty frame said nothing and only raised the
        // question of what it was supposed to be.
        drawNotificationEyes(display, display.width() / 2, NOTIF_EYE_Y,
                             NOTIF_EYE_SIZE, NOTIF_EYE_GAP, 1.0f - state.blinkAmount,
                             p.inkR, p.inkG, p.inkB, p.bgR, p.bgG, p.bgB);
    }

    // REPORT's stat lines occupy the top of the frame — the casual phrase
    // below them needs a lower, page-dependent start than every other
    // notification's fixed bottom-third spot (page 1 has more stat lines
    // than page 2, so its message starts further down), or it would
    // collide with the last stat line drawn.
    bool isReport = state.expression == Expression::REPORT;
    int textTopY = NOTIFICATION_TEXT_TOP_Y;
    int textLines = NOTIFICATION_TEXT_LINES;
    if (isReport) {
        int itemsThisPage = reportItemsOnPage(state, reportOnSecondPage(sinceStart));
        textTopY = NOTIF_REPORT_STATS_TOP_Y + itemsThisPage * MESSAGE_LINE_HEIGHT + 4;
        textLines = NOTIF_REPORT_TEXT_LINES;
    }
    drawNotificationText(display, state.message, textTopY, textLines, p.textR, p.textG, p.textB);
}

} // namespace

namespace {

// Linha de 1 px (IDisplay nao tem drawLine).
void catLine(IDisplay& d, int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int steps = dx > dy ? dx : dy;
    for (int i = 0; i <= steps; i++) {
        d.drawPixel(x0 + (x1 - x0) * i / (steps ? steps : 1), y0 + (y1 - y0) * i / (steps ? steps : 1), r, g, b);
    }
}

// Tema GATINHO: o rosto CLASSIC com orelhas, focinho e bigodes por cima. Fica
// entre os olhos (y 24..66) e a caixa de mensagem (y >= 89), e abaixo dos selos
// de clima/hora nos cantos.
void drawCatOverlay(IDisplay& d, const FaceState& state) {
    switch (state.expression) {
        // Telas que mudam a posicao dos olhos ou ocupam o quadro inteiro.
        case Expression::COFFEE: case Expression::WEATHER: case Expression::REPORT:
        case Expression::EMAIL: case Expression::BYE: case Expression::SPACE:
        case Expression::SATELLITE: case Expression::ACHIEVEMENT:
            return;
        default: break;
    }
    uint8_t r, g, b;
    classicColorRGB(state.classicColor, r, g, b);
    if (state.expression == Expression::SLEEPING) { r /= 3; g /= 3; b /= 3; }

    // Orelhas: triangulo de fora (cor do tema) e miolo rosa.
    for (int side = 0; side < 2; side++) {
        int cx = side == 0 ? 49 : 111;
        for (int i = 0; i < 17; i++) {
            int half = i * 11 / 16;
            d.fillRect(cx - half, 4 + i, 2 * half + 1, 1, r, g, b);
            if (i >= 7) d.fillRect(cx - (half - 4), 4 + i, 2 * (half - 4) + 1, 1, 255, 120, 160);
        }
    }

    // Focinho e boca acompanham o olhar.
    int cx = 80 + state.lookOffsetX / 2;
    for (int i = 0; i < 5; i++) d.fillRect(cx - (4 - i), 70 + i, 2 * (4 - i) + 1, 1, 255, 120, 160);
    catLine(d, cx, 75, cx, 78, r, g, b);
    catLine(d, cx, 78, cx - 4, 81, r, g, b);
    catLine(d, cx - 4, 81, cx - 8, 78, r, g, b);
    catLine(d, cx, 78, cx + 4, 81, r, g, b);
    catLine(d, cx + 4, 81, cx + 8, 78, r, g, b);

    // Bigodes: tres de cada lado.
    for (int i = -1; i <= 1; i++) {
        catLine(d, cx - 15, 74 + i * 3, cx - 45, 74 + i * 6, r, g, b);
        catLine(d, cx + 15, 74 + i * 3, cx + 45, 74 + i * 6, r, g, b);
    }
}

}  // namespace

void Face::render(IDisplay& rawDisplay, const FaceState& state) {
    if (state.theme == Theme::CAT) {
        FaceState base = state;
        base.theme = Theme::CLASSIC;
        render(rawDisplay, base);
        if (!state.isNotification) drawCatOverlay(rawDisplay, state);
        return;
    }
    // Everything below draws through `display`, composed from whichever of
    // these two decorators actually apply — recolor first (innermost), so a
    // simultaneous SLEEPING dims the theme's own green rather than dimming
    // straight past it back to the normal teal.
    bool isMatrix = state.theme == Theme::MATRIX;
    bool isP2M2 = state.theme == Theme::P2M2;
    bool isPeemo84 = state.theme == Theme::PEEMO84;
    bool isGameBoy = state.theme == Theme::GAMEBOY;
    bool isTama = state.theme == Theme::TAMAGOTCHI;
    bool isXp = state.theme == Theme::XP;

    // A notification owns the entire frame and outranks everything, PEEMO84's
    // boot sequence included — it is the top tier by definition (see
    // Personality::Tier), so it short-circuits before any of the normal
    // face/theme composition below. Nothing needs restoring afterwards:
    // no lower tier was disturbed to make room for it, so the frame after
    // it expires simply draws what was always there.
    if (state.isNotification) {
        drawNotificationScreen(rawDisplay, state);
        return;
    }

    // PEEMO84's boot sequence owns the whole frame while it runs, so it
    // short-circuits everything below rather than being layered over it.
    // Drawn on rawDisplay: none of the decorators apply to a POST screen.
    unsigned long peemo84Elapsed = state.nowMs - state.themeStartedMs;
    if (isPeemo84 && peemo84Elapsed < PEEMO84_BOOT_END_MS) {
        drawPeemo84Boot(rawDisplay, peemo84Elapsed);
        return;
    }

    if (isGameBoy && state.nowMs - state.themeStartedMs < GB_BOOT_END_MS) {
        drawGameBoyBoot(rawDisplay, state.nowMs - state.themeStartedMs);
        return;
    }

    if (isTama && state.nowMs - state.themeStartedMs < TAMA_BOOT_END_MS) {
        drawTamaBoot(rawDisplay, state.nowMs - state.themeStartedMs);
        return;
    }

    if (isXp && state.expression == Expression::BYE) {
        drawXpShutdown(rawDisplay, state.nowMs);
        return;
    }

    if (isXp && state.nowMs - state.themeStartedMs < XP_BOOT_END_MS) {
        drawXpBoot(rawDisplay, state.nowMs - state.themeStartedMs);
        return;
    }

    RecoloringDisplay recolored(rawDisplay, MATRIX_R, MATRIX_G, MATRIX_B);
    TamaDisplay tama(rawDisplay, state.lightOff);
    GameBoyDisplay gameBoy(rawDisplay);
    IDisplay& themed = isMatrix ? static_cast<IDisplay&>(recolored)
        : (isGameBoy ? static_cast<IDisplay&>(gameBoy)
                     : (isTama ? static_cast<IDisplay&>(tama) : rawDisplay));
    // P2M2 opts out of the whole-frame sleep dimming: there, SLEEPING is
    // specifically "the eye's light goes out" (see p2m2BlinkDim below)
    // with the blue plate, badges and message staying at full strength —
    // dimming everything would blur that into a generic faded frame.
    DimmingDisplay dimmed(themed, SLEEP_DIM_FACTOR);
    IDisplay& display = (state.expression == Expression::SLEEPING && !isP2M2) ? static_cast<IDisplay&>(dimmed) : themed;

    // The only light ground besides P2M2: re-clear through the shade mapper
    // so black becomes the LCD's lightest green instead of staying black.
    if (isGameBoy || isTama) {
        themed.clear(0, 0, 0);
    }
    if (isXp) {
        drawXpBackground(display, xpSkyFor(state.timeText));
    }

    // CLASSIC's own primary color (see ClassicColor in Face.h) — resolved
    // once here and threaded into the same places EYE_R/G/B used to be
    // hardcoded, exactly like P2M2/PEEMO84's own inks just below. Harmless
    // to resolve even outside CLASSIC: isP2M2/isPeemo84 always win the
    // ternaries there, so this is simply unused on every other theme.
    uint8_t classicR, classicG, classicB;
    classicColorRGB(state.classicColor, classicR, classicG, classicB);

    // P2M2 doesn't get a global RecoloringDisplay like MATRIX — only the
    // eyes and the message text change color, everything else (badges,
    // corner icons, message box) stays exactly CLASSIC — so the eye color
    // is just a plain variable threaded into the eye-drawing calls below.
    // GAMEBOY draws white so GameBoyDisplay maps it to the darkest ink.
    uint8_t eyeR = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_BADGE_R : (isPeemo84 ? PEEMO84_INK_R : classicR));
    uint8_t eyeG = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_BADGE_G : (isPeemo84 ? PEEMO84_INK_G : classicG));
    uint8_t eyeB = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_BADGE_B : (isPeemo84 ? PEEMO84_INK_B : classicB));

    // PEEMO84 keeps MATRIX's eye geometry and shapes but carries two things in
    // *brightness* that the other themes express some other way: the lamp
    // striking to life in the moments after the boot sequence, and - in
    // place of MATRIX's glitch bands - an irregular THINKING flicker
    // borrowed wholesale from P2M2's logic-display lamp. Reusing
    // p2m2ThinkingDim rather than writing a second stutter is deliberate:
    // it isn't really P2M2-specific, just the one place that needed it
    // first, and both themes want exactly the same restless rhythm.
    if (isPeemo84) {
        // Safe unsigned arithmetic: the boot early-return above guarantees
        // peemo84Elapsed >= PEEMO84_BOOT_END_MS by the time execution gets here.
        float lamp = (state.expression == Expression::THINKING)
            ? p2m2ThinkingDim(state.nowMs)
            : peemo84LampLevel(peemo84Elapsed - PEEMO84_BOOT_END_MS);
        eyeR = (uint8_t)(eyeR * lamp);
        eyeG = (uint8_t)(eyeG * lamp);
        eyeB = (uint8_t)(eyeB * lamp);
    }

    // The expression corner icons (music note, play triangle, book,
    // gamepad, coffee cup, sleeping "Z Z Z") get their own color rather
    // than sharing the badges' — in P2M2 the weather/clock badges are
    // navy so they read as printed onto the plate, while these icons are
    // transient status lights and stay the theme's red, matching the logic
    // display. Every other theme uses one color for both, as before.
    // PEEMO84 suppresses every one of these except COFFEE's cup (see the icon
    // block further down), so in practice this only colors that cup - but
    // it has to be the theme's amber all the same: left on CLASSIC's teal,
    // the one icon this theme does draw came out as the single non-amber
    // thing on an otherwise monochrome terminal.
    uint8_t iconR = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_LOGIC_R : (isPeemo84 ? PEEMO84_INK_R : classicR));
    uint8_t iconG = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_LOGIC_G : (isPeemo84 ? PEEMO84_INK_G : classicG));
    uint8_t iconB = (isGameBoy || isTama || isXp) ? 255 : (isP2M2 ? P2M2_LOGIC_B : (isPeemo84 ? PEEMO84_INK_B : classicB));

    bool hasMessage = state.message != nullptr && state.message[0] != '\0' && !isMatrix && !isPeemo84;

    bool isCoffee = state.expression == Expression::COFFEE;
    // TAMAGOTCHI's THINKING borrows COFFEE's small left-pinned eyes to leave
    // room for the thought cloud.
    bool tamaThinking = isTama && state.expression == Expression::THINKING;
    bool leftEyes = isCoffee || tamaThinking;

    // Game Mode: the stats panel replaces the message box in the themes with
    // no console log of their own. MATRIX doesn't come through here — its
    // MONITOR tab already shows the same figures (see drawMatrixMonitor).
    // Resolved before the geometry below because CLASSIC's eyes have to move
    // out of the way of the taller box, so both need the same answer.
    // PEEMO84 is excluded for the same reason MATRIX is: its MONITOR tab
    // already shows these figures, as bars (see drawPeemo84Monitor).
    bool showStatsBox = state.hasStats && state.expression == Expression::PLAYING && !isMatrix && !isPeemo84;
    // Only CLASSIC rearranges: P2M2 keeps its plate exactly as it is and
    // simply gets a shorter box that clears the lens (see STATS_BOX_LINES_*).
    bool gameEyes = showStatsBox && !isP2M2;

    // PEEMO84 shares MATRIX's small bottom-pinned eyes exactly - same
    // constants, not a copy - which is also why Personality filters its
    // look-around pool with the same LOOK_DIRECTIONS_NO_DOWN.
    bool bottomPinnedEyes = isMatrix || isPeemo84;
    // BYE needs the lower half of the frame for the hands, so it lifts and
    // shrinks the eyes — but only where the theme has not already claimed
    // that decision (MATRIX/PEEMO84 pin them to the bottom; COFFEE pins them
    // left), same precedence order the geometry below already follows.
    bool byeEyes = state.expression == Expression::BYE && !isCoffee && !bottomPinnedEyes;
    // XP: small eyes up top, XP_EYE_GAP_BELOW_BATTERY px under the mood battery,
    // leaving the Bliss hill and sky open instead of two big white blocks.
    bool xpEyes = isXp && !leftEyes && !byeEyes && !gameEyes;
    int eyeSize = xpEyes ? XP_EYE_SIZE : tamaThinking ? TAMA_THINK_EYE_SIZE : leftEyes ? COFFEE_EYE_SIZE
        : (bottomPinnedEyes ? MATRIX_EYE_SIZE
                            : (byeEyes ? BYE_EYE_SIZE : (gameEyes ? GAME_EYE_SIZE : EYE_SIZE)));
    int eyeGap = xpEyes ? XP_EYE_GAP : tamaThinking ? TAMA_THINK_EYE_GAP : leftEyes ? COFFEE_EYE_GAP
        : (bottomPinnedEyes ? MATRIX_EYE_GAP
                            : (byeEyes ? BYE_EYE_GAP : (gameEyes ? GAME_EYE_GAP : EYE_GAP)));
    int eyeY = xpEyes ? XP_EYE_Y : tamaThinking ? TAMA_THINK_EYE_Y : leftEyes ? COFFEE_EYE_Y
        : (bottomPinnedEyes ? (display.height() - eyeSize - MATRIX_EYE_BOTTOM_MARGIN)
                            : (byeEyes ? BYE_EYE_Y : (gameEyes ? GAME_EYE_Y : EYE_Y)));

    ExpressionShape shape = shapeFor(state.expression);
    eyeGap += shape.gapDelta;
    eyeY += shape.verticalShift + state.lookOffsetY;

    int totalWidth = eyeSize * 2 + eyeGap;
    int leftX = tamaThinking ? TAMA_THINK_EYES_X : leftEyes ? COFFEE_EYES_X
        : (byeEyes ? (BYE_EYES_CENTER_X - totalWidth / 2 + state.lookOffsetX)
                   : ((display.width() - totalWidth) / 2 + state.lookOffsetX));
    int rightX = leftX + eyeSize + eyeGap;

    float openFactor = shape.openFactor * (1.0f - state.blinkAmount);
    if (state.expression == Expression::BYE) {
        openFactor *= 1.0f - byeBlinkAmount(state.nowMs - state.expressionStartedMs);
    }
    int eyeHeight = (int)(eyeSize * openFactor);
    if (eyeHeight < MIN_EYE_HEIGHT) {
        eyeHeight = MIN_EYE_HEIGHT;
    }
    int eyeTop = eyeY + (eyeSize - eyeHeight) / 2;

    // P2M2's lens and logic display. Unlike every other theme, the eye
    // here is a fixed black lens that carries no expression at all: it only
    // blinks (squashing vertically, revealing the navy panel behind) and
    // shows a travelling glint for look-around. Everything expressive —
    // THINKING, FAILED, FINISHED, SLEEPING — lives in the logic display
    // lamp beside it, which is how the real R2 emotes. Computed here rather
    // than in the dispatch below because the values are read in two places.
    //
    // The glint slides with the look-around offset, at a fraction of the
    // normal throw (see Personality.cpp's LOOK_OFFSET_X/Y_PX) — the full
    // throw is tuned for sliding whole eyes across a 160x128 frame and
    // would carry the reflection clean off the lens.
    int p2m2GlintDx = (int)(state.lookOffsetX * P2M2_GLINT_SHIFT_SCALE);
    int p2m2GlintDy = (int)(state.lookOffsetY * P2M2_GLINT_SHIFT_SCALE);

    //   THINKING  lamp stutters irregularly (p2m2ThinkingDim)
    //   FAILED    three vivid-red flashes, then holds lit (p2m2ErrorDim)
    //   FINISHED  lamp turns green
    //   SLEEPING  lamp off
    //   everything else: resting red, blinking off and back on
    // The ordinary blink is the lamp's baseline brightness, since the lens
    // is a fixed black disc that can't close (see drawP2M2Lens). THINKING,
    // FAILED and SLEEPING each replace that baseline outright rather than
    // multiplying into it — their own timing is the whole point, and a
    // blink cutting across it would just read as a dropped frame.
    float p2m2LampDim = 1.0f - state.blinkAmount;
    uint8_t p2m2LampR = P2M2_LOGIC_R, p2m2LampG = P2M2_LOGIC_G, p2m2LampB = P2M2_LOGIC_B;

    if (state.expression == Expression::THINKING) {
        p2m2LampDim = p2m2ThinkingDim(state.nowMs);
    } else if (state.expression == Expression::FAILED) {
        p2m2LampDim = p2m2ErrorDim(state.nowMs - state.expressionStartedMs);
        p2m2LampR = P2M2_ERROR_R; p2m2LampG = P2M2_ERROR_G; p2m2LampB = P2M2_ERROR_B;
    } else if (state.expression == Expression::FINISHED) {
        p2m2LampR = P2M2_DONE_R; p2m2LampG = P2M2_DONE_G; p2m2LampB = P2M2_DONE_B;
    } else if (state.expression == Expression::SLEEPING) {
        p2m2LampDim = 0.0f;
    }

    // Dancing to the music: both eyes sway together through a left-up-right
    // arc instead of sitting still.
    if (state.expression == Expression::MUSIC) {
        float s = sin((float)state.nowMs / DANCE_ARC_PERIOD_MS);
        leftX += (int)(DANCE_ARC_X_PX * s);
        rightX += (int)(DANCE_ARC_X_PX * s);
        eyeTop -= (int)(DANCE_ARC_Y_PX * (1.0f - s * s));
    } else if (state.expression == Expression::HAPPY) {
        // XP's eyes are a third the size, so the bounce shrinks with them.
        eyeTop += (int)((xpEyes ? 2 : HAPPY_BOUNCE_Y_PX) * sin((float)state.nowMs / HAPPY_BOUNCE_PERIOD_MS));
    } else if (state.expression == Expression::READING) {
        float s = readingSweep(state.nowMs);
        leftX += (int)(READING_SWEEP_X_PX * s);
        rightX += (int)(READING_SWEEP_X_PX * s);
    }

    if (isTama) {
        // The pet replaces the eyes for every expression. Same center as the
        // eye pair would have had, but ignoring the look-around pixel offset
        // (that nudges only the pet's eye cells, below).
        int groupW = eyeSize * 2 + eyeGap;
        int petCx = leftEyes ? (leftX + groupW / 2) : (display.width() / 2);
        int pitch = (eyeSize + 6) / 8;
        if (pitch < 3) pitch = 3;
        TamaFaceId face = TAMA_NEUTRAL;
        switch (state.expression) {
            case Expression::HAPPY: case Expression::FINISHED: case Expression::MUSIC: case Expression::ACHIEVEMENT:
                face = TAMA_HAPPY; break;
            case Expression::SAD: case Expression::FAILED: case Expression::SWEATING:
                face = TAMA_SAD; break;
            case Expression::ANGRY: face = TAMA_ANGRY; break;
            case Expression::SLEEPING: case Expression::SLEEPY: face = TAMA_SLEEP; break;
            case Expression::THINKING: face = TAMA_THINK; break;
            default: break;
        }
        if (state.lightOff) {
            face = TAMA_SLEEP; // lights off: asleep whatever the expression
        } else if ((face == TAMA_NEUTRAL || face == TAMA_THINK) && state.blinkAmount > 0.5f) {
            face = TAMA_BLINK;
        }
        int lookDx = (face == TAMA_NEUTRAL) ? (state.lookOffsetX > 2 ? 1 : (state.lookOffsetX < -2 ? -1 : 0)) : 0;
        int lookDy = (face == TAMA_NEUTRAL) ? (state.lookOffsetY > 2 ? 1 : (state.lookOffsetY < -2 ? -1 : 0)) : 0;
        // Idle life: the pet shuffles a cell left/right and hops, like the
        // real thing's two-frame walk. Still while asleep or thinking.
        bool still = face == TAMA_SLEEP || state.expression == Expression::THINKING;
        int step = (int)((state.nowMs / 500) % 4);
        const int walk[4] = {0, 1, 0, -1};
        int walkX = still ? 0 : walk[step] * pitch;
        int hopY = (!still && (step % 2 == 1)) ? -pitch / 2 : 0;
        int petCy = eyeY + eyeSize / 2 + hopY;
        // The standing pet sits lower than the eyes would; with a message up
        // it rises 10px back, clear of the dialog box and its tail.
        if (!tamaThinking && !isCoffee) {
            petCy += hasMessage ? TAMA_PET_DROP_PX - TAMA_PET_MESSAGE_RISE_PX : TAMA_PET_DROP_PX;
        }
        if (state.lightOff) {
            // Asleep means *still*: pin the pet to fixed coordinates instead of
            // the eye pair's, which drift with look-around offsets and with each
            // expression's own shift/bounce. Smaller too, with a Z..Z.. over it.
            int baseSize = tamaThinking ? TAMA_THINK_EYE_SIZE : (isCoffee ? COFFEE_EYE_SIZE : EYE_SIZE);
            int baseY = tamaThinking ? TAMA_THINK_EYE_Y : (isCoffee ? COFFEE_EYE_Y : EYE_Y);
            if (tamaThinking) {
                petCx = TAMA_THINK_EYES_X + (2 * baseSize + TAMA_THINK_EYE_GAP) / 2;
            } else if (isCoffee) {
                petCx = COFFEE_EYES_X + (2 * baseSize + COFFEE_EYE_GAP) / 2;
            } else {
                petCx = display.width() / 2;
            }
            walkX = 0;
            pitch = (baseSize + 6) / 8 - 1;
            if (pitch < 3) pitch = 3;
            petCy = baseY + baseSize / 2;
            if (!tamaThinking && !isCoffee) {
                petCy += hasMessage ? TAMA_PET_DROP_PX - TAMA_PET_MESSAGE_RISE_PX : TAMA_PET_DROP_PX;
            }
        }
        if (state.lightOff) {
            drawTamaSleepPose(display, petCx, petCy + pitch / 2, pitch, (uint32_t)state.nowMs, eyeR, eyeG, eyeB);
        } else {
            drawTamaPet(display, petCx + walkX, petCy, pitch, face, lookDx, lookDy, eyeR, eyeG, eyeB);
        }
    } else if (isP2M2) {
        // P2M2 draws the same three things for every expression — plate,
        // lens, logic display — in that back-to-front order. There's
        // deliberately no per-expression eye *shape* here (no X, no caret,
        // no glitch bands): those all assume a pair of eyes, and this theme
        // has one fixed black lens. What varies per expression is only the
        // logic display's color and brightness, resolved above. None of the
        // twin-eye leftX/rightX/eyeTop geometry is touched by this branch.
        drawP2M2Plate(display);
        drawP2M2Lens(display, p2m2GlintDx, p2m2GlintDy);
        drawP2M2LogicDisplay(display, p2m2LampR, p2m2LampG, p2m2LampB, p2m2LampDim);
    } else if (state.expression == Expression::FAILED) {
        drawEyeX(display, leftX, eyeTop, eyeSize, eyeR, eyeG, eyeB);
        drawEyeX(display, rightX, eyeTop, eyeSize, eyeR, eyeG, eyeB);
    } else if (state.expression == Expression::FINISHED || state.expression == Expression::HAPPY) {
        // Same shape for both: a smile and a job well done look alike. What
        // separates them is that HAPPY bounces (see above) and FINISHED holds
        // still.
        drawEyeCaret(display, leftX, eyeTop, eyeSize, eyeR, eyeG, eyeB, xpEyes);
        drawEyeCaret(display, rightX, eyeTop, eyeSize, eyeR, eyeG, eyeB, xpEyes);
    } else if (state.expression == Expression::THINKING && !isPeemo84 && !isGameBoy && !isTama) {
        // PEEMO84 deliberately falls through to the plain drawEye below: there,
        // THINKING is carried by the eyes' flicker (see the lamp block
        // above) and the ">THINKING_" prompt line, so glitch bands on top
        // would be a third simultaneous signal for one state.
        drawEyeGlitch(display, leftX, eyeTop, eyeSize, eyeHeight, state.nowMs, 0, eyeR, eyeG, eyeB);
        drawEyeGlitch(display, rightX, eyeTop, eyeSize, eyeHeight, state.nowMs, 1, eyeR, eyeG, eyeB);
    } else if (state.expression == Expression::SWEATING) {
        drawEyeWorried(display, leftX, eyeTop, eyeSize, eyeHeight, true, eyeR, eyeG, eyeB);
        drawEyeWorried(display, rightX, eyeTop, eyeSize, eyeHeight, false, eyeR, eyeG, eyeB);
        // White in CLASSIC so it stands apart from the eyes whatever
        // CLASSICCOLOR is (blue eyes + a blue drop would merge); the
        // theme's own single ink everywhere else (MATRIX's recolor would
        // flatten it to green regardless). Not in P2M2 — that branch
        // above owns the whole face and has no twin eyes to sweat beside.
        uint8_t dropR = isPeemo84 ? eyeR : MSG_R;
        uint8_t dropG = isPeemo84 ? eyeG : MSG_G;
        uint8_t dropB = isPeemo84 ? eyeB : MSG_B;
        drawSweatDrop(display, rightX + eyeSize + 3, eyeTop + worriedSlantPx(eyeHeight),
                      (int)(eyeSize * 0.7f), state.nowMs, dropR, dropG, dropB);
    } else if (isGameBoy && state.expression == Expression::THINKING) {
        // No eyes here: the whole frame is the capture scene.
        drawGameBoyThinkingScene(display, state.nowMs);
    } else if (isGameBoy) {
        drawGameBoyEye(display, leftX, eyeTop, eyeSize, eyeHeight);
        drawGameBoyEye(display, rightX, eyeTop, eyeSize, eyeHeight);
    } else {
        drawEye(display, leftX, eyeTop, eyeSize, eyeHeight, eyeR, eyeG, eyeB);
        drawEye(display, rightX, eyeTop, eyeSize, eyeHeight, eyeR, eyeG, eyeB);
    }

    if (isTama) {
        drawTamaIcons(display, state);
        if (state.expression == Expression::THINKING) {
            drawTamaThinking(display, state.nowMs);
        }
    }

    // MATRIX drops every corner icon EXCEPT the coffee cup — their info
    // already lives in the console log below (see
    // Personality::update/onMessageCommand), and the icons' usual Y range
    // (roughly 14-70px down) would otherwise collide with the log's own
    // top-anchored lines. COFFEE is the odd one out: unlike every other
    // expression, it already repositions the eyes themselves (see
    // isCoffee above, which takes precedence over Matrix's own bottom-pin
    // regardless of theme) specifically to clear room for this cup — hiding
    // just the cup while still applying that repositioning left the eyes
    // shrunk into the top-left corner for no visible reason, a real bug,
    // fixed once. The weather/clock badges are a separate fixed strip above
    // this range and stay on below, same as CLASSIC.
    // P2M2 drops two of these icons: SLEEPING's "Z Z Z" (there, sleeping
    // is just the eye's light going out — a snoring cartoon on top of that
    // fights the "powered down" read) and COFFEE's cup (a break reminder
    // there is message-only, no animation). Both per an explicit design
    // call, not a layout constraint. Its remaining icons — music note, play
    // triangle, book, gamepad — still draw, in the theme's red.
    bool p2m2SuppressesIcon = isP2M2
        && (state.expression == Expression::SLEEPING || state.expression == Expression::COFFEE);

    // PEEMO84 suppresses these on the same grounds MATRIX does - the
    // information is already in its log, and the icons' Y range collides
    // with the content area - with the same COFFEE exception, for the same
    // reason: COFFEE repositions the eyes for its cup regardless of theme.
    if (((!isMatrix && !isPeemo84 && !isTama) || state.expression == Expression::COFFEE) && !p2m2SuppressesIcon) {
        if (state.expression == Expression::SLEEPING) {
            drawSleepZzz(display, rightX, eyeSize, eyeTop, state.nowMs, iconR, iconG, iconB);
        } else if (state.expression == Expression::MUSIC) {
            drawMusicNote(display, CORNER_ICON_X,
                          CORNER_ICON_MUSIC_DY + CORNER_ICON_Y_SHIFT + cornerIconBob(state.nowMs, 400.0f, 2.0f),
                          iconR, iconG, iconB);
        } else if (state.expression == Expression::WATCHING) {
            drawPlayIcon(display, CORNER_ICON_X,
                         CORNER_ICON_PLAY_DY + CORNER_ICON_Y_SHIFT + cornerIconBob(state.nowMs, 400.0f, 2.0f),
                         iconR, iconG, iconB);
        } else if (state.expression == Expression::READING) {
            drawBookIcon(display, CORNER_ICON_BOOK_X,
                         CORNER_ICON_BOOK_DY + CORNER_ICON_Y_SHIFT + cornerIconBob(state.nowMs, 500.0f, 1.5f),
                         iconR, iconG, iconB);
        } else if (state.expression == Expression::PLAYING) {
            drawGamepadIcon(display, CORNER_ICON_GAMEPAD_X,
                            CORNER_ICON_GAMEPAD_DY + CORNER_ICON_Y_SHIFT + cornerIconBob(state.nowMs, 400.0f, 2.0f),
                            iconR, iconG, iconB);
        } else if (state.expression == Expression::MEETING) {
            drawMeetingCameraIcon(display, CORNER_ICON_MEETING_X,
                                  CORNER_ICON_MEETING_DY + CORNER_ICON_Y_SHIFT + cornerIconBob(state.nowMs, 400.0f, 2.0f),
                                  CORNER_MEETING_CAM_BODY_W, CORNER_MEETING_CAM_BODY_H, CORNER_MEETING_CAM_LENS_W,
                                  iconR, iconG, iconB);
        } else if (state.expression == Expression::COFFEE) {
            drawCoffeeCup(display, state.nowMs, iconR, iconG, iconB);
        } else if (state.expression == Expression::BUILDING) {
            drawHammerIcon(display, CORNER_ICON_HAMMER_X,
                           CORNER_ICON_HAMMER_DY + CORNER_ICON_Y_SHIFT, state.nowMs,
                           iconR, iconG, iconB);
        }
    }

    // The hand, in whatever colour the active theme gives the eyes — teal in
    // CLASSIC, green in MATRIX, navy in P2M2, amber in PEEMO84. Drawn after
    // the eyes so a wave that swings wide passes in front of them rather
    // than being clipped by them.
    if (state.expression == Expression::BYE) {
        drawByeHand(display, state.nowMs, eyeR, eyeG, eyeB);
    }

    if (showStatsBox) {
        drawStatsMessage(display, state, isP2M2 ? STATS_BOX_LINES_P2M2 : STATS_BOX_LINES_CLASSIC, !isP2M2);
    } else if (hasMessage) {
        if (isP2M2) {
            // Same dark box / light text as CLASSIC: P2M2's plate is
            // already light, so the earlier near-white bubble blended
            // straight into it. Only the Aurebesh typing effect is
            // P2M2's own here (see drawWrappedMessageP2M2).
            drawMessageBox(display, MSG_BOX_R, MSG_BOX_G, MSG_BOX_B);
            drawWrappedMessageP2M2(display, state.message,
                                     P2M2_MSG_ALIEN_R, P2M2_MSG_ALIEN_G, P2M2_MSG_ALIEN_B,
                                     MSG_R, MSG_G, MSG_B,
                                     state.messageTypingStartedMs, state.nowMs);
        } else {
            if (isTama) {
                drawTamaDialogBox(display);
            } else if (isGameBoy) {
                drawGameBoyDialogBox(display, state.nowMs);
            } else if (isXp) {
                drawXpBalloon(display);
            } else {
                drawMessageBox(display, MSG_BOX_R, MSG_BOX_G, MSG_BOX_B);
            }
            drawWrappedMessage(display, state.message, isXp ? 0 : MSG_R, isXp ? 0 : MSG_G, isXp ? 0 : MSG_B,
                               isXp ? XP_BALLOON_LIFT_PX : 0);
        }
    }

    // MATRIX used to drop these icons entirely; they're back, but beside
    // the bottom-pinned eyes instead of in the top-left corner (which
    // belongs to the console log here), holding still and pulsing in
    // brightness rather than bobbing (see MATRIX_ICON_X/Y, matrixIconPulse).
    //
    // Drawn on rawDisplay, deliberately bypassing the RecoloringDisplay
    // every other MATRIX draw goes through: that decorator flattens every
    // non-black color to one fixed green, so a dimmed green handed to it
    // comes out full green again and the pulse would vanish. Supplying the
    // already-pulsed green straight to the raw display is what makes
    // per-element brightness possible at all in this theme. Black cut-outs
    // (the book's spine, the gamepad's d-pad) still read correctly, since
    // they're background-colored either way.
    if (isMatrix && state.expression != Expression::COFFEE) {
        float pulse = matrixIconPulse(state.nowMs);
        uint8_t pulseR = (uint8_t)(MATRIX_R * pulse);
        uint8_t pulseG = (uint8_t)(MATRIX_G * pulse);
        uint8_t pulseB = (uint8_t)(MATRIX_B * pulse);

        if (state.expression == Expression::MUSIC) {
            drawMusicNote(rawDisplay,
                          matrixIconBaseX(MATRIX_ICON_MUSIC_LEFT, MATRIX_ICON_MUSIC_W),
                          matrixIconBaseY(MATRIX_ICON_MUSIC_TOP, MATRIX_ICON_MUSIC_H),
                          pulseR, pulseG, pulseB);
        } else if (state.expression == Expression::WATCHING) {
            drawPlayIcon(rawDisplay,
                         matrixIconBaseX(MATRIX_ICON_PLAY_LEFT, MATRIX_ICON_PLAY_W),
                         matrixIconBaseY(MATRIX_ICON_PLAY_TOP, MATRIX_ICON_PLAY_H),
                         pulseR, pulseG, pulseB);
        } else if (state.expression == Expression::READING) {
            drawBookIcon(rawDisplay,
                         matrixIconBaseX(MATRIX_ICON_BOOK_LEFT, MATRIX_ICON_BOOK_W),
                         matrixIconBaseY(MATRIX_ICON_BOOK_TOP, MATRIX_ICON_BOOK_H),
                         pulseR, pulseG, pulseB);
        } else if (state.expression == Expression::PLAYING) {
            drawGamepadIcon(rawDisplay,
                            matrixIconBaseX(MATRIX_ICON_GAMEPAD_LEFT, MATRIX_ICON_GAMEPAD_W),
                            matrixIconBaseY(MATRIX_ICON_GAMEPAD_TOP, MATRIX_ICON_GAMEPAD_H),
                            pulseR, pulseG, pulseB);
        } else if (state.expression == Expression::MEETING) {
            drawMeetingCameraIcon(rawDisplay,
                                  matrixIconBaseX(MATRIX_ICON_MEETING_LEFT, MATRIX_ICON_MEETING_W),
                                  matrixIconBaseY(MATRIX_ICON_MEETING_TOP, MATRIX_ICON_MEETING_H),
                                  CORNER_MEETING_CAM_BODY_W, CORNER_MEETING_CAM_BODY_H, CORNER_MEETING_CAM_LENS_W,
                                  pulseR, pulseG, pulseB);
        } else if (state.expression == Expression::BUILDING) {
            // The strike motion itself already reads clearly against the
            // log's scrolling text, so this is the one icon that keeps
            // moving (via drawHammerIcon's own nowMs) rather than holding
            // still and only pulsing brightness like its MATRIX siblings.
            drawHammerIcon(rawDisplay,
                           matrixIconBaseX(MATRIX_ICON_BUILDING_LEFT, MATRIX_ICON_BUILDING_W),
                           matrixIconBaseY(MATRIX_ICON_BUILDING_TOP, MATRIX_ICON_BUILDING_H),
                           state.nowMs, pulseR, pulseG, pulseB);
        }
    }

    // Persistent overlays: drawn last (on top), always in the same two
    // corners regardless of expression, message, or theme — see the badge
    // functions' comment above for why they don't share the expression
    // icons' spot. Unlike those icons, MATRIX doesn't suppress these: Hora/
    // Clima stay fixed at the top exactly as in CLASSIC.
    // PEEMO84 is the one theme that suppresses both: it prints the same two
    // readings as a text status row instead (see drawPeemo84StatusLine), which
    // is what a terminal would do, and drawing the pictogram badges as well
    // would double them up in a strip its own header already occupies.
    if (!isPeemo84) {
        if (state.hasWeather) {
            drawWeatherBadge(display, state.weatherTempC, state.weatherCondition, state.timeText, eyeR, eyeG, eyeB);
        }
        if (state.timeText != nullptr && state.timeText[0] != '\0') {
            if (isXp) {
                // XP: the clock lives in the taskbar tray, bottom right, like Windows.
                int trayTextX = display.width() - XP_TRAY_W + (XP_TRAY_W - (int)strlen(state.timeText) * CHAR_ADVANCE_PX) / 2;
                display.drawText(state.timeText, trayTextX, display.height() - XP_TASKBAR_H + 2, 255, 255, 255);
            } else {
                drawClockBadge(display, state.timeText, eyeR, eyeG, eyeB);
            }
        }
        if (isXp) {
            // XP: the battery takes the top-right corner the clock left empty.
            drawMoodBattery(display, display.width() - TOP_BADGE_MARGIN - MOOD_BATTERY_TOTAL_W, TOP_BADGE_MARGIN + 1,
                            state.mood, state.nowMs, eyeR, eyeG, eyeB);
        } else {
            drawMoodBadge(display, state.mood, state.nowMs, eyeR, eyeG, eyeB);
        }
    }

    // COFFEE's own eyes+cup layout (see isCoffee above) sits well inside the
    // log's usual region (roughly x:4-156, y:14-86) rather than tucked below
    // it like every other expression, so — same as THINKING swapping the
    // log for the rain — the log is skipped entirely here instead of
    // drawing on top of (or getting drawn over by) the cup; it comes back
    // on its own the instant COFFEE clears, no extra state needed, exactly
    // like THINKING's rain.
    if (isMatrix && state.expression != Expression::COFFEE && state.expression != Expression::BYE) {
        int logBottomY = display.height() - MATRIX_EYE_SIZE - MATRIX_EYE_BOTTOM_MARGIN - MATRIX_LOG_BOTTOM_GAP;
        // SLEEPING gets the same rain as THINKING — already dimmed for free
        // by the DimmingDisplay decorator wrapping `display` above, so it
        // reads as the same digital rain just faded down for sleep instead
        // of a second animation to maintain.
        if (state.expression == Expression::THINKING || state.expression == Expression::SLEEPING) {
            // The rain takes over the whole region, header included: it
            // replaces the log outright rather than scrolling inside it,
            // and a tab header sitting above an animation with no list
            // under it would be labelling nothing.
            drawMatrixRain(display, state.nowMs, MATRIX_LOG_TOP_Y, logBottomY);
        } else {
            drawMatrixTabHeader(display, state.logTab);
            if (state.logTab == LogTab::MONITOR && state.hasStats) {
                drawMatrixMonitor(display, state, logBottomY);
            } else {
                // The AI tab's session readout takes the bottom two rows of
                // the region, so the log gets what's left above it — exactly
                // the arrangement MONITOR already has, just anchored the
                // other way round: the game's stats follow its name down the
                // screen, while these are pinned to the bottom so the figures
                // hold still while the log scrolls behind them.
                bool aiStats = (state.logTab == LogTab::AI) && state.hasAiStats;
                int logBottom = aiStats
                    ? (logBottomY - AI_STATS_ROWS * MESSAGE_LINE_HEIGHT)
                    : logBottomY;
                drawMatrixLog(display, state, MATRIX_LOG_FIRST_LINE_Y, logBottom,
                              MATRIX_LOG_X, MSG_R, MSG_G, MSG_B);
                if (aiStats) {
                    drawAiStatsRows(display, state, MATRIX_LOG_X, logBottom, MSG_R, MSG_G, MSG_B);
                }
            }
        }
    }

    // PEEMO84's terminal chrome and its tab content, drawn last (on top) for
    // the same reason MATRIX's log is. COFFEE and BYE both skip the content
    // area — BYE's raised hands occupy y=58..90, which runs straight through
    // it, and since this block draws last the log would otherwise print over
    // the hands. Same reasoning, same fix: its own eyes+cup layout (see isCoffee above)
    // takes precedence over the bottom-pinned eyes regardless of theme and
    // sits right across that region, so - exactly as MATRIX does with its
    // log - the content is left out for as long as the cup is up and comes
    // back on its own the instant COFFEE clears, with no state to track.
    // The header/status/tab rows sit above the cup and stay on throughout.
    if (isPeemo84) {
        drawPeemo84Chrome(display, state);
        if (state.expression != Expression::COFFEE && state.expression != Expression::BYE) {
            drawPeemo84Content(display, state);
        }
    }
}

void cydThemeColor(ClassicColor color, uint8_t& r, uint8_t& g, uint8_t& b) {
    classicColorRGB(color, r, g, b);
}
