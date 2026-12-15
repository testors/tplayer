#if defined(__linux__)
#define GL_GLEXT_PROTOTYPES 1
#endif
#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION 1
#define GL_DO_NOT_WARN_IF_MULTI_GL_VERSION_HEADERS_INCLUDED 1
#endif

#include "VideoCanvas.h"

#include <wx/dcbuffer.h>
#include <wx/glcanvas.h>
#include <wx/toplevel.h>
#include <wx/window.h>

#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#elif defined(_WIN32)
#include <GL/gl.h>
#include <GL/glext.h>
#else
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>

#include "FrameExport.h"
#include "Platform.h"
#include "Util.h"

extern "C" {
#include <libavutil/pixfmt.h>
}

#ifndef GL_LUMINANCE
#define GL_LUMINANCE 0x1909
#define GL_LUMINANCE_ALPHA 0x190A
#endif
#ifndef GL_LUMINANCE16
#define GL_LUMINANCE16 0x8042
#define GL_LUMINANCE16_ALPHA16 0x8048
#define GL_LUMINANCE8 0x8040
#define GL_LUMINANCE8_ALPHA8 0x8045
#endif

// OpenGL 2.0+ entry points: loaded at run time on Windows (opengl32.dll exports 1.1 only).
#if defined(_WIN32)
#define TP_GL_FUNCS(X)                                                                                                 \
    X(PFNGLCREATESHADERPROC, CreateShader)                                                                             \
    X(PFNGLSHADERSOURCEPROC, ShaderSource)                                                                             \
    X(PFNGLCOMPILESHADERPROC, CompileShader)                                                                           \
    X(PFNGLGETSHADERIVPROC, GetShaderiv)                                                                               \
    X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog)                                                                     \
    X(PFNGLDELETESHADERPROC, DeleteShader)                                                                             \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram)                                                                           \
    X(PFNGLATTACHSHADERPROC, AttachShader)                                                                             \
    X(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation)                                                                 \
    X(PFNGLLINKPROGRAMPROC, LinkProgram)                                                                               \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv)                                                                             \
    X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog)                                                                   \
    X(PFNGLUSEPROGRAMPROC, UseProgram)                                                                                 \
    X(PFNGLDELETEPROGRAMPROC, DeleteProgram)                                                                           \
    X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation)                                                                 \
    X(PFNGLUNIFORM1IPROC, Uniform1i)                                                                                   \
    X(PFNGLUNIFORM4FPROC, Uniform4f)                                                                                   \
    X(PFNGLGENBUFFERSPROC, GenBuffers)                                                                                 \
    X(PFNGLBINDBUFFERPROC, BindBuffer)                                                                                 \
    X(PFNGLBUFFERDATAPROC, BufferData)                                                                                 \
    X(PFNGLDELETEBUFFERSPROC, DeleteBuffers)                                                                           \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray)                                                       \
    X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)                                                               \
    X(PFNGLACTIVETEXTUREPROC, ActiveTexture)
namespace {
struct GLFuncs {
#define TP_DECLARE(t, n) t n = nullptr;
    TP_GL_FUNCS(TP_DECLARE)
#undef TP_DECLARE
    bool load() {
        bool ok = true;
#define TP_LOAD(t, n)                                                                                                  \
    n = reinterpret_cast<t>(wglGetProcAddress("gl" #n));                                                               \
    if (!n) ok = false;
        TP_GL_FUNCS(TP_LOAD)
#undef TP_LOAD
        return ok;
    }
} g_gl;
} // namespace
#define GLF(n) g_gl.n
#else
#define GLF(n) gl##n
#endif

namespace tp {

namespace {
const double kZoomSteps[] = {0.0625, 0.125, 0.25, 0.5, 0.75, 1, 1.5, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
const float kBackground = 0.07f;
const float kDimmed = 0.45f;

/// Y'CbCr -> R'G'B' coefficients (Cr->R, Cb->G, Cr->G, Cb->B) for an AVColorSpace.
void matrixFor(int cs, float out[4]) {
    double kr = 0.299, kb = 0.114; // BT.601
    switch (cs) {
    case AVCOL_SPC_BT709: kr = 0.2126; kb = 0.0722; break;
    case AVCOL_SPC_FCC: kr = 0.30; kb = 0.11; break;
    case AVCOL_SPC_SMPTE240M: kr = 0.212; kb = 0.087; break;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: kr = 0.2627; kb = 0.0593; break;
    default: break;
    }
    double kg = 1 - kr - kb;
    out[0] = float(2 * (1 - kr));
    out[1] = float(-2 * kb * (1 - kb) / kg);
    out[2] = float(-2 * kr * (1 - kr) / kg);
    out[3] = float(2 * (1 - kb));
}

const char *kVertex = R"(
ATTR vec2 position;
VARY_OUT vec2 vUV;
uniform vec4 rect; // x, y (bottom-left), w, h in normalised device coordinates
void main() {
    vUV = vec2(position.x, 1.0 - position.y); // texture row 0 is the top of the picture
    gl_Position = vec4(rect.x + position.x * rect.z, rect.y + position.y * rect.w, 0.0, 1.0);
}
)";

const char *kFragment = R"(
VARY_IN vec2 vUV;
uniform sampler2D texY; // luma (R8 / R16 / L8 / L16), the BGRA picture, or a premultiplied overlay
uniform sampler2D texC; // interleaved Cb Cr (RG8 / RG16 / LA8 / LA16)
uniform vec4 range;     // code scale, luma offset (code), luma scale, chroma scale
uniform vec4 matrix;    // Cr->R, Cb->G, Cr->G, Cb->B
uniform vec4 mode;      // x: 0 Y'CbCr, 1 RGB, 2 premultiplied overlay; y: brightness / opacity;
                        // z: chroma offset (code); w: 1 = Cr in the alpha channel (LA textures)
uniform vec4 snap;      // x: 1 = magnified pixels (nearest luma); y, z: luma size in pixels
void main() {
    if (mode.x > 1.5) {
        FRAG_COLOR = TEX(texY, vUV) * mode.y;
        return;
    }
    vec3 rgb;
    if (mode.x > 0.5) {
        rgb = TEX(texY, vUV).rgb;
    } else {
        float code = range.x;
        float y = (TEX(texY, vUV).r * code - range.y) * range.z;
        // Magnified, every picture pixel is one flat colour: chroma interpolated at the pixel's centre.
        vec2 uvC = snap.x > 0.5 ? (floor(vUV * snap.yz) + 0.5) / snap.yz : vUV;
        vec4 cc = TEX(texC, uvC);
        float cb = (cc.r * code - mode.z) * range.w;
        float cr = (mix(cc.g, cc.a, mode.w) * code - mode.z) * range.w;
        rgb = vec3(y + matrix.x * cr, y + matrix.y * cb + matrix.z * cr, y + matrix.w * cb);
    }
    FRAG_COLOR = vec4(clamp(rgb, 0.0, 1.0) * mode.y, 1.0);
}
)";

wxGLAttributes displayAttributes() {
    wxGLAttributes a;
    a.PlatformDefaults().RGBA().DoubleBuffer().EndList();
    return a;
}

bool softwareRequested() {
    if (const char *s = std::getenv("TPLAYER_SOFTWARE"); s && *s && std::strcmp(s, "0") != 0) return true;
#if defined(_WIN32)
    if (GetSystemMetrics(SM_REMOTESESSION)) return true; // the RDP GL is OpenGL 1.1 in software
#endif
    return false;
}

class GLWidget : public wxGLCanvas {
public:
    GLWidget(wxWindow *parent, VideoCanvas *owner)
        : wxGLCanvas(parent, displayAttributes(), wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          owner_(owner) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent &) { owner_->paintGL(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
            owner_->handleSize();
            e.Skip();
        });
        // Moved to a screen of another pixel density: same pixels change size (subtitles, zoom %).
        Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent &e) {
            owner_->handleSize();
            e.Skip();
        });
    }

private:
    VideoCanvas *owner_;
};

class SoftWidget : public wxWindow {
public:
    SoftWidget(wxWindow *parent, VideoCanvas *owner)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
          owner_(owner) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent &) {
            wxPaintDC dc(this);
            owner_->paintSoftware(dc);
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
            owner_->handleSize();
            e.Skip();
        });
        // Moved to a screen of another pixel density: same pixels change size (subtitles, zoom %).
        Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent &e) {
            owner_->handleSize();
            e.Skip();
        });
    }

private:
    VideoCanvas *owner_;
};

} // namespace

struct VideoCanvas::GL {
    std::unique_ptr<wxGLContext> context;
    bool initialized = false, core = false, rgTextures = true;
    GLuint program = 0, vbo = 0, vao = 0;
    GLint uRect = -1, uRange = -1, uMatrix = -1, uMode = -1, uSnap = -1, uTexY = -1, uTexC = -1;
    GLuint texY = 0, texC = 0, texSub = 0;
    GLuint texBlank = 0; // complete 1x1 texture for samplers a draw does not use (macOS validates them all)
    int fmt = -1, bits = 0, w = 0, h = 0, cw = 0, ch = 0;
    struct OverlayTex {
        GLuint tex = 0;
        uint64_t version = 0;
        int w = 0, h = 0;
    };
    std::map<Overlay *, OverlayTex> overlayTex;
    wxString description;
};

VideoCanvas::VideoCanvas(wxWindow *parent) {
    if (!softwareRequested() && wxGLCanvas::IsDisplaySupported(displayAttributes())) {
        auto *w = new GLWidget(parent, this);
        gl_ = std::make_unique<GL>();
        widget_ = w;
    } else {
        widget_ = new SoftWidget(parent, this);
    }
    widget_->SetBackgroundColour(*wxBLACK);
    widget_->SetMinSize(wxSize(1, 1));
    widget_->Bind(wxEVT_DESTROY, [this](wxWindowDestroyEvent &e) {
        if (e.GetEventObject() == widget_) {
            animTimer_.Stop();
            widget_ = nullptr;
        }
        e.Skip();
    });
    for (auto type : {wxEVT_LEFT_DOWN, wxEVT_LEFT_UP, wxEVT_LEFT_DCLICK, wxEVT_MOTION, wxEVT_MOUSEWHEEL,
                      wxEVT_LEAVE_WINDOW, wxEVT_ENTER_WINDOW, wxEVT_RIGHT_DOWN, wxEVT_RIGHT_UP, wxEVT_MAGNIFY})
        widget_->Bind(type, [this](wxMouseEvent &e) { handleMouse(e); });
    widget_->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent &) {
        pressed_ = false;
        overlayDrag_ = false;
        if (onCaptureLost) onCaptureLost();
    });
    animTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        if (!animate()) animTimer_.Stop();
        if (onAnimationStep) onAnimationStep();
        refresh();
    });
}

VideoCanvas::~VideoCanvas() {
    animTimer_.Stop();
    // The widget's handlers point here: it goes first (unless its parent already destroyed it), then
    // the GL context with the textures and buffers.
    if (widget_) widget_->Destroy();
    if (gl_) gl_->context.reset();
}

wxString VideoCanvas::rendererDescription() const {
    if (gl_ && !glFailed_) return gl_->description.empty() ? wxString("OpenGL") : gl_->description;
    return "software";
}

// MARK: Geometry (physical pixels, origin top-left)

wxSize VideoCanvas::physicalSize() const {
    wxSize s = widget_->ToPhys(widget_->GetClientSize());
    return {std::max(1, s.x), std::max(1, s.y)};
}

double VideoCanvas::dipScale() const {
    wxSize d = widget_->ToPhys(widget_->FromDIP(wxSize(1000, 1000)));
    return d.x > 0 ? d.x / 1000.0 : 1.0;
}

SizeD VideoCanvas::sizeDIP() const {
    wxSize p = physicalSize();
    double k = dipScale();
    return {p.x / k, p.y / k};
}

double VideoCanvas::effectiveScale() const {
    if (videoSize_.x <= 0 || videoSize_.y <= 0) return 1;
    if (!fit_) return scale_;
    wxSize d = physicalSize();
    double w = videoSize_.x * sampleAspect_, h = videoSize_.y;
    return std::min(d.x / w, d.y / h);
}

wxRect2DDouble VideoCanvas::imageRect() const {
    wxSize d = physicalSize();
    double s = effectiveScale();
    double w = videoSize_.x * sampleAspect_ * s, h = videoSize_.y * s;
    double x = (d.x - w) / 2 + pan_.m_x, y = (d.y - h) / 2 + pan_.m_y;
    if (!fit_) { // keep the pixel grid crisp
        x = std::round(x);
        y = std::round(y);
    }
    return {x, y, w, h};
}

wxRect2DDouble VideoCanvas::fitRect() const {
    wxSize d = physicalSize();
    if (videoSize_.x <= 0 || videoSize_.y <= 0 || d.x <= 1) return {};
    double w = videoSize_.x * sampleAspect_, h = videoSize_.y;
    double s = std::min(d.x / w, d.y / h);
    double fw = std::round(w * s), fh = std::round(h * s);
    return {std::round((d.x - fw) / 2), std::round((d.y - fh) / 2), fw, fh};
}

wxSize VideoCanvas::subtitleCanvasSize() const {
    wxRect2DDouble r = fitRect();
    return {int(r.m_width), int(r.m_height)};
}

void VideoCanvas::clampPan() {
    if (fit_) {
        pan_ = {0, 0};
        return;
    }
    wxSize d = physicalSize();
    double s = effectiveScale();
    double w = videoSize_.x * sampleAspect_ * s, h = videoSize_.y * s;
    double maxX = std::max(0.0, (w - d.x) / 2 + 40), maxY = std::max(0.0, (h - d.y) / 2 + 40);
    pan_.m_x = std::clamp(pan_.m_x, -maxX, maxX);
    pan_.m_y = std::clamp(pan_.m_y, -maxY, maxY);
}

std::optional<wxPoint> VideoCanvas::videoPixel(double x, double y) const {
    if (videoSize_.x <= 0 || videoSize_.y <= 0) return std::nullopt;
    double k = dipScale();
    wxRect2DDouble r = imageRect();
    double s = effectiveScale();
    double dx = (x * k - r.m_x) / (s * sampleAspect_), dy = (y * k - r.m_y) / s;
    int px = int(std::floor(dx)), py = int(std::floor(dy));
    if (px < 0 || py < 0 || px >= videoSize_.x || py >= videoSize_.y) return std::nullopt;
    return wxPoint(px, py);
}

void VideoCanvas::reportPointer() {
    if (!onPointer) return;
    if (!lastPointer_) {
        onPointer(std::nullopt);
        return;
    }
    onPointer(videoPixel(lastPointer_->m_x, lastPointer_->m_y));
}

void VideoCanvas::handleSize() {
    clampPan();
    if (onResize) onResize();
    if (onZoomChanged) onZoomChanged();
    if (onCanvasChanged) onCanvasChanged();
    refresh();
}

// MARK: State

void VideoCanvas::refresh() {
    if (widget_) widget_->Refresh(false);
}

void VideoCanvas::setFrame(FramePtr f) {
    if (f && f == frame_) return;
    frame_ = std::move(f);
    if (frame_) {
        wxSize s(frame_->image->width, frame_->image->height);
        if (s != videoSize_) {
            videoSize_ = s;
            clampPan();
            if (onZoomChanged) onZoomChanged();
            if (onCanvasChanged) onCanvasChanged();
        }
    }
    frameDirty_ = true;
    refresh();
}

void VideoCanvas::setDimmed(bool d) {
    if (d == dimmed_) return;
    dimmed_ = d;
    refresh();
}

void VideoCanvas::setSampleAspect(double a) {
    sampleAspect_ = a > 0 ? a : 1;
    refresh();
    if (onCanvasChanged) onCanvasChanged();
}

void VideoCanvas::setZoomFit() {
    fit_ = true;
    pan_ = {0, 0};
    refresh();
    if (onZoomChanged) onZoomChanged();
    reportPointer();
}

void VideoCanvas::setZoomScale(double s, std::optional<wxPoint2DDouble> anchor) {
    double oldScale = effectiveScale();
    wxRect2DDouble oldRect = imageRect();
    fit_ = false;
    scale_ = s;
    // Keep the video point under the anchor (default: the view centre) fixed.
    wxSize d = physicalSize();
    double k = dipScale();
    wxPoint2DDouble a = anchor ? wxPoint2DDouble(anchor->m_x * k, anchor->m_y * k) : wxPoint2DDouble(d.x / 2.0, d.y / 2.0);
    double vx = (a.m_x - oldRect.m_x) / oldScale, vy = (a.m_y - oldRect.m_y) / oldScale;
    double w = videoSize_.x * sampleAspect_ * s, h = videoSize_.y * s;
    double minX = a.m_x - vx * s, minY = a.m_y - vy * s;
    pan_ = {minX - (d.x - w) / 2, minY - (d.y - h) / 2};
    clampPan();
    refresh();
    if (onZoomChanged) onZoomChanged();
    reportPointer();
}

void VideoCanvas::zoomIn(std::optional<wxPoint2DDouble> anchor) {
    double cur = effectiveScale();
    double next = kZoomSteps[std::size(kZoomSteps) - 1];
    for (double z : kZoomSteps)
        if (z > cur * 1.001) {
            next = z;
            break;
        }
    setZoomScale(next, anchor);
}

void VideoCanvas::zoomOut(std::optional<wxPoint2DDouble> anchor) {
    double cur = effectiveScale();
    double next = kZoomSteps[0];
    for (double z : kZoomSteps)
        if (z < cur * 0.999) next = z;
    setZoomScale(next, anchor);
}

void VideoCanvas::setSubtitle(const SubtitleTrack::Rendered &r) {
    sub_ = r;
    subVisible_ = r.kind == SubtitleTrack::Rendered::Image;
    subDirty_ = subVisible_;
    refresh();
}

void VideoCanvas::clearSubtitle() {
    if (!subVisible_) return;
    subVisible_ = false;
    sub_ = {};
    refresh();
}

bool VideoCanvas::animate() {
    double now = monotonicSeconds();
    bool running = false;
    for (Overlay *o : overlays_)
        if (o->animate(now)) running = true;
    return running;
}

void VideoCanvas::overlaysChanged() {
    bool any = false;
    for (Overlay *o : overlays_)
        if (o->isAnimating()) any = true;
    if (any && !animTimer_.IsRunning()) animTimer_.Start(15);
    refresh();
}

// MARK: Mouse

bool VideoCanvas::canPan() const {
    if (fit_) return false;
    wxSize d = physicalSize();
    double s = effectiveScale();
    return s * videoSize_.x * sampleAspect_ > d.x * 0.98 || s * videoSize_.y > d.y * 0.98;
}

void VideoCanvas::handleMouse(wxMouseEvent &e) {
    const double k = dipScale();
    wxPoint lp = e.GetPosition();
    wxPoint pp = widget_->ToPhys(lp);
    const double x = pp.x / k, y = pp.y / k;
    const wxEventType t = e.GetEventType();

    if (t == wxEVT_LEAVE_WINDOW) {
        if (overlayMouse) overlayMouse(e, x, y);
        lastPointer_.reset();
        if (onPointer) onPointer(std::nullopt);
        if (onMouseLeft) onMouseLeft();
        return;
    }
    if (t == wxEVT_MOTION || t == wxEVT_ENTER_WINDOW) {
        if (onMouseActivity) onMouseActivity();
    }
    // Overlays (controller, panels) first, and for the whole of a drag that started on one.
    if (overlayMouse) {
        if (overlayDrag_ || !pressed_) {
            bool used = overlayMouse(e, x, y);
            if ((t == wxEVT_LEFT_DOWN || t == wxEVT_LEFT_DCLICK) && used) {
                overlayDrag_ = true;
                if (!widget_->HasCapture()) widget_->CaptureMouse();
            }
            if ((t == wxEVT_LEFT_UP) && overlayDrag_) {
                overlayDrag_ = false;
                if (widget_->HasCapture()) widget_->ReleaseMouse();
                return;
            }
            if (overlayDrag_ || used) {
                if (t == wxEVT_MOTION) {
                    lastPointer_ = wxPoint2DDouble(x, y);
                    reportPointer();
                }
                return;
            }
        }
    }

    if (t == wxEVT_LEFT_DOWN) {
        widget_->SetFocus();
        pressed_ = true;
        didDrag_ = false;
        pressPos_ = {x, y};
        lastPointer_ = wxPoint2DDouble(x, y);
        return;
    }
    if (t == wxEVT_LEFT_DCLICK) {
        swallowUp_ = true;
        pressed_ = false;
        if (onDoubleClick) onDoubleClick();
        return;
    }
    if (t == wxEVT_MOTION) {
        if (pressed_ && e.LeftIsDown()) {
            if (canPan()) {
                if (!didDrag_ && !widget_->HasCapture()) widget_->CaptureMouse();
                didDrag_ = true;
                if (lastPointer_) {
                    pan_.m_x += (x - lastPointer_->m_x) * k;
                    pan_.m_y += (y - lastPointer_->m_y) * k;
                }
                clampPan();
                refresh();
            } else if (!didDrag_ && std::abs(x - pressPos_.m_x) + std::abs(y - pressPos_.m_y) > 3) {
                // IINA: dragging the (unzoomed) video moves the window.
                didDrag_ = true;
                pressed_ = false;
                if (widget_->HasCapture()) widget_->ReleaseMouse();
                platform::beginWindowDrag(dynamic_cast<wxTopLevelWindow *>(wxGetTopLevelParent(widget_)));
            }
        }
        lastPointer_ = wxPoint2DDouble(x, y);
        reportPointer();
        return;
    }
    if (t == wxEVT_LEFT_UP) {
        if (widget_->HasCapture()) widget_->ReleaseMouse();
        bool click = pressed_ && !didDrag_;
        pressed_ = false;
        if (swallowUp_) {
            swallowUp_ = false;
            return;
        }
        if (click && onSingleClick) onSingleClick();
        return;
    }
    if (t == wxEVT_MAGNIFY) {
        double s = std::clamp(effectiveScale() * (1 + e.GetMagnification()), 0.05, 64.0);
        setZoomScale(s, wxPoint2DDouble(x, y));
        return;
    }
    if (t == wxEVT_MOUSEWHEEL) {
        platform::ScrollInfo si = platform::currentScrollEvent();
        double dx = 0, dy = 0;
        bool precise = false;
        if (si.valid) {
            dx = si.dx;
            dy = si.dy;
            precise = si.precise;
        } else {
            double lines = double(e.GetWheelRotation()) / std::max(1, e.GetWheelDelta());
            if (e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL) dx = -lines;
            else dy = lines;
        }
        if (e.CmdDown() || e.AltDown()) {
            // ⌥ / ⌘ (Ctrl / Alt) scroll zooms around the pointer.
            double d = precise ? dy / 40 : dy;
            if (d == 0) d = precise ? dx / 40 : dx; // Alt turns the wheel horizontal on some systems
            if (d == 0) return;
            double s = std::clamp(effectiveScale() * std::pow(1.15, d), 0.05, 64.0);
            setZoomScale(s, wxPoint2DDouble(x, y));
            return;
        }
        if (fit_) {
            // Not zoomed: the wheel steps frames (trackpad momentum ignored: it stops with the fingers).
            if (si.valid && si.momentum) return;
            if (si.valid && si.began) scrollAccum_ = 0;
            double d = std::fabs(dx) > std::fabs(dy) ? -dx : -dy;
            scrollAccum_ += precise ? d / 8 : d;
            int n = int(scrollAccum_);
            if (n != 0) {
                scrollAccum_ -= n;
                if (onScrollStep) onScrollStep(n);
            }
            return;
        }
        // A mouse wheel notch: 10 points per line (wx elsewhere reports notches).
        double m = precise ? 1 : si.valid ? 10 : 10.0 * std::max(1, e.GetLinesPerAction());
        pan_.m_x += dx * k * m;
        pan_.m_y += dy * k * m;
        clampPan();
        refresh();
        lastPointer_ = wxPoint2DDouble(x, y);
        reportPointer();
        return;
    }
    e.Skip();
}

// MARK: OpenGL

static void setTexParams(GLint filter) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static GLuint compileShader(GLenum type, const std::string &src, wxString *log) {
    GLuint s = GLF(CreateShader)(type);
    const char *p = src.c_str();
    GLF(ShaderSource)(s, 1, &p, nullptr);
    GLF(CompileShader)(s);
    GLint ok = 0;
    GLF(GetShaderiv)(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048] = {0};
        GLF(GetShaderInfoLog)(s, sizeof buf, nullptr, buf);
        if (log) *log = buf;
        GLF(DeleteShader)(s);
        return 0;
    }
    return s;
}

bool VideoCanvas::initGL() {
    GL &g = *gl_;
    if (g.initialized) return !glFailed_;
    g.initialized = true;
    auto *canvas = static_cast<wxGLCanvas *>(widget_);
    wxGLContextAttrs attrs;
#if defined(__APPLE__)
    attrs.PlatformDefaults().CoreProfile().OGLVersion(3, 2).EndList();
    g.core = true;
#else
    attrs.PlatformDefaults().EndList();
#endif
    g.context = std::make_unique<wxGLContext>(canvas, nullptr, &attrs);
    if (!g.context->IsOK() || !canvas->SetCurrent(*g.context)) {
        glFailed_ = true;
        return false;
    }
    const char *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    int major = version ? std::atoi(version) : 0;
    g.description = wxString::Format("OpenGL %s (%s)", version ? version : "?", renderer ? renderer : "?");
    if (major < 2) {
        glFailed_ = true;
        return false;
    }
#if defined(_WIN32)
    if (!g_gl.load()) {
        glFailed_ = true;
        return false;
    }
#endif
    g.rgTextures = g.core || major >= 3;
    std::string head = g.core ? "#version 150\n#define ATTR in\n#define VARY_OUT out\n#define VARY_IN in\n"
                                "#define TEX texture\nout vec4 fragOut;\n#define FRAG_COLOR fragOut\n"
                              : "#version 120\n#define ATTR attribute\n#define VARY_OUT varying\n#define VARY_IN varying\n"
                                "#define TEX texture2D\n#define FRAG_COLOR gl_FragColor\n";
    wxString log;
    GLuint vs = compileShader(GL_VERTEX_SHADER, head + kVertex, &log);
    GLuint fs = vs ? compileShader(GL_FRAGMENT_SHADER, head + kFragment, &log) : 0;
    if (!vs || !fs) {
        wxLogDebug("TPlayer: shader error: %s", log);
        glFailed_ = true;
        return false;
    }
    g.program = GLF(CreateProgram)();
    GLF(AttachShader)(g.program, vs);
    GLF(AttachShader)(g.program, fs);
    GLF(BindAttribLocation)(g.program, 0, "position");
    GLF(LinkProgram)(g.program);
    GLint ok = 0;
    GLF(GetProgramiv)(g.program, GL_LINK_STATUS, &ok);
    GLF(DeleteShader)(vs);
    GLF(DeleteShader)(fs);
    if (!ok) {
        glFailed_ = true;
        return false;
    }
    g.uRect = GLF(GetUniformLocation)(g.program, "rect");
    g.uRange = GLF(GetUniformLocation)(g.program, "range");
    g.uMatrix = GLF(GetUniformLocation)(g.program, "matrix");
    g.uMode = GLF(GetUniformLocation)(g.program, "mode");
    g.uSnap = GLF(GetUniformLocation)(g.program, "snap");
    g.uTexY = GLF(GetUniformLocation)(g.program, "texY");
    g.uTexC = GLF(GetUniformLocation)(g.program, "texC");
#if defined(__APPLE__)
    glGenVertexArrays(1, &g.vao);
    glBindVertexArray(g.vao);
#endif
    static const float quad[] = {0, 0, 1, 0, 0, 1, 1, 1};
    GLF(GenBuffers)(1, &g.vbo);
    GLF(BindBuffer)(GL_ARRAY_BUFFER, g.vbo);
    GLF(BufferData)(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    GLF(EnableVertexAttribArray)(0);
    GLF(VertexAttribPointer)(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    static const unsigned char blank[4] = {0, 0, 0, 0};
    glGenTextures(1, &g.texBlank);
    for (GLenum unit : {GL_TEXTURE1, GL_TEXTURE0}) {
        GLF(ActiveTexture)(unit);
        glBindTexture(GL_TEXTURE_2D, g.texBlank);
    }
    setTexParams(GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, blank);
    return true;
}

void VideoCanvas::drawGL(bool present) {
    GL &g = *gl_;
    auto *canvas = static_cast<wxGLCanvas *>(widget_);
    canvas->SetCurrent(*g.context);
    const wxSize px = physicalSize();
    glViewport(0, 0, px.x, px.y);
    glClearColor(kBackground, kBackground, kBackground, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    GLF(UseProgram)(g.program);
#if defined(__APPLE__)
    glBindVertexArray(g.vao);
#endif
    GLF(BindBuffer)(GL_ARRAY_BUFFER, g.vbo);
    GLF(VertexAttribPointer)(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    GLF(Uniform1i)(g.uTexY, 0);
    GLF(Uniform1i)(g.uTexC, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    auto ndc = [&](double x, double y, double w, double h) {
        GLF(Uniform4f)(g.uRect, float(x / px.x * 2 - 1), float(1 - (y + h) / px.y * 2), float(w / px.x * 2),
                       float(h / px.y * 2));
    };
    const VDImage *img = frame_ ? frame_->image : nullptr;
    const bool nearest = !fit_ && effectiveScale() > 1.0001;

    if (img && frameDirty_) {
        bool biplanar = img->format == VD_IMG_BIPLANAR;
        bool wide = img->bits > 8;
        int cw = biplanar ? (img->width + (1 << img->shift_x) - 1) >> img->shift_x : 0;
        int ch = biplanar ? (img->height + (1 << img->shift_y) - 1) >> img->shift_y : 0;
        GLint yInternal, cInternal;
        GLenum yFormat, cFormat;
        if (g.rgTextures) {
            yInternal = wide ? GL_R16 : GL_R8;
            yFormat = GL_RED;
            cInternal = wide ? GL_RG16 : GL_RG8;
            cFormat = GL_RG;
        } else {
            yInternal = wide ? GL_LUMINANCE16 : GL_LUMINANCE8;
            yFormat = GL_LUMINANCE;
            cInternal = wide ? GL_LUMINANCE16_ALPHA16 : GL_LUMINANCE8_ALPHA8;
            cFormat = GL_LUMINANCE_ALPHA;
        }
        GLenum type = wide ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
        bool realloc = g.fmt != img->format || g.bits != img->bits || g.w != img->width || g.h != img->height ||
                       g.cw != cw || g.ch != ch;
        if (!g.texY) glGenTextures(1, &g.texY);
        if (biplanar && !g.texC) glGenTextures(1, &g.texC);
        GLF(ActiveTexture)(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g.texY);
        if (biplanar) {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, img->linesize[0] / (wide ? 2 : 1));
            if (realloc) glTexImage2D(GL_TEXTURE_2D, 0, yInternal, img->width, img->height, 0, yFormat, type, img->data[0]);
            else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img->width, img->height, yFormat, type, img->data[0]);
            glBindTexture(GL_TEXTURE_2D, g.texC);
            setTexParams(GL_LINEAR);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, img->linesize[1] / (wide ? 4 : 2));
            if (realloc) glTexImage2D(GL_TEXTURE_2D, 0, cInternal, cw, ch, 0, cFormat, type, img->data[1]);
            else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, cFormat, type, img->data[1]);
        } else {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, img->linesize[0] / 4);
            if (realloc)
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img->width, img->height, 0, GL_BGRA, GL_UNSIGNED_BYTE, img->data[0]);
            else
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img->width, img->height, GL_BGRA, GL_UNSIGNED_BYTE, img->data[0]);
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        g.fmt = img->format;
        g.bits = img->bits;
        g.w = img->width;
        g.h = img->height;
        g.cw = cw;
        g.ch = ch;
        frameDirty_ = false;
    }
    glDisable(GL_BLEND);
    if (img && g.texY && g.fmt >= 0) {
        GLF(ActiveTexture)(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g.texY);
        setTexParams(nearest ? GL_NEAREST : GL_LINEAR);
        GLF(ActiveTexture)(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g.texC && img->format == VD_IMG_BIPLANAR ? g.texC : g.texBlank);
        GLF(ActiveTexture)(GL_TEXTURE0);
        wxRect2DDouble r = imageRect();
        ndc(r.m_x, r.m_y, r.m_width, r.m_height);
        float brightness = dimmed_ ? kDimmed : 1.0f;
        if (img->format == VD_IMG_BIPLANAR) {
            double kk = img->bits > 8 ? 4 : 1; // 10 bit codes are 4x the 8 bit ones
            double maxCode = img->bits > 8 ? 1023 : 255;
            float code = float(img->bits > 8 ? 65535.0 / 64.0 : 255.0);
            float m[4];
            matrixFor(img->matrix, m);
            if (img->full_range)
                GLF(Uniform4f)(g.uRange, code, 0, float(1 / maxCode), float(1 / maxCode));
            else
                GLF(Uniform4f)(g.uRange, code, float(16 * kk), float(1 / (219 * kk)), float(1 / (224 * kk)));
            GLF(Uniform4f)(g.uMatrix, m[0], m[1], m[2], m[3]);
            GLF(Uniform4f)(g.uMode, 0, brightness, float(128 * kk), g.rgTextures ? 0.0f : 1.0f);
            GLF(Uniform4f)(g.uSnap, nearest ? 1.0f : 0.0f, float(img->width), float(img->height), 0);
        } else {
            GLF(Uniform4f)(g.uMode, 1, brightness, 0, 0);
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    // Premultiplied layers: subtitles, then the overlays.
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    GLF(ActiveTexture)(GL_TEXTURE0);
    if (subVisible_ && sub_.pixels && videoSize_.x > 0) { // also over a frame that cannot be decoded
        if (!g.texSub) glGenTextures(1, &g.texSub);
        glBindTexture(GL_TEXTURE_2D, g.texSub);
        setTexParams(GL_LINEAR);
        if (subDirty_) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, sub_.w, sub_.h, 0, GL_BGRA, GL_UNSIGNED_BYTE, sub_.pixels.get());
            subDirty_ = false;
        }
        wxRect2DDouble f = fitRect();
        ndc(f.m_x + sub_.x, f.m_y + sub_.y, sub_.w, sub_.h);
        GLF(Uniform4f)(g.uMode, 2, 1, 0, 0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    const double k = dipScale();
    for (Overlay *o : overlays_) {
        if (o->opacity() <= 0.001) continue;
        o->render(k);
        if (o->pixels.empty()) continue;
        GL::OverlayTex &t = g.overlayTex[o];
        if (!t.tex) glGenTextures(1, &t.tex);
        glBindTexture(GL_TEXTURE_2D, t.tex);
        setTexParams(GL_LINEAR);
        if (t.version != o->version || t.w != o->pixelWidth || t.h != o->pixelHeight) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, o->pixelWidth, o->pixelHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         o->pixels.data());
            t.version = o->version;
            t.w = o->pixelWidth;
            t.h = o->pixelHeight;
        }
        ndc(std::round(o->rect.x * k), std::round(o->rect.y * k), o->pixelWidth, o->pixelHeight);
        GLF(Uniform4f)(g.uMode, 2, float(o->opacity()), 0, 0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glDisable(GL_BLEND);
    if (present) canvas->SwapBuffers();
}

void VideoCanvas::paintGL() {
    wxPaintDC dc(widget_); // validates the update region
    if (!gl_ || glFailed_ || !initGL()) {
        paintSoftware(dc);
        return;
    }
    drawGL(true);
}

// MARK: Software

namespace {
/// Blends premultiplied pixels (src in RGBA or BGRA order) into a BGRA buffer.
void blendPremultiplied(uint8_t *dst, int dw, int dh, const uint8_t *src, int sw, int sh, int sstride, int x0, int y0,
                        double opacity, bool srcIsBGRA) {
    int o = int(std::lround(std::clamp(opacity, 0.0, 1.0) * 256));
    for (int y = 0; y < sh; y++) {
        int ty = y0 + y;
        if (ty < 0 || ty >= dh) continue;
        const uint8_t *s = src + size_t(y) * size_t(sstride);
        uint8_t *d = dst + size_t(ty) * size_t(dw) * 4;
        for (int x = 0; x < sw; x++) {
            int tx = x0 + x;
            if (tx < 0 || tx >= dw) continue;
            const uint8_t *p = s + size_t(x) * 4;
            int a = (p[3] * o) >> 8;
            if (a == 0) continue;
            int b = srcIsBGRA ? p[0] : p[2], g = p[1], r = srcIsBGRA ? p[2] : p[0];
            b = (b * o) >> 8;
            g = (g * o) >> 8;
            r = (r * o) >> 8;
            uint8_t *q = d + size_t(tx) * 4;
            int inv = 255 - a;
            q[0] = uint8_t(std::min(255, b + (q[0] * inv + 127) / 255));
            q[1] = uint8_t(std::min(255, g + (q[1] * inv + 127) / 255));
            q[2] = uint8_t(std::min(255, r + (q[2] * inv + 127) / 255));
        }
    }
}
} // namespace

std::vector<uint8_t> VideoCanvas::composeSoftware(int w, int h) {
    std::vector<uint8_t> buf(size_t(w) * size_t(h) * 4);
    const uint8_t bg = uint8_t(std::lround(kBackground * 255));
    for (size_t i = 0; i < buf.size(); i += 4) {
        buf[i] = buf[i + 1] = buf[i + 2] = bg;
        buf[i + 3] = 255;
    }
    if (frame_) {
        wxRect2DDouble r = imageRect();
        scaleFrameToBGRA(*frame_->image, buf.data(), w, h, w * 4, r.m_x, r.m_y, r.m_width, r.m_height,
                         !fit_ && effectiveScale() > 1.0001, dimmed_ ? kDimmed : 1.0f);
    }
    if (subVisible_ && sub_.pixels && videoSize_.x > 0) {
        wxRect2DDouble f = fitRect();
        blendPremultiplied(buf.data(), w, h, sub_.pixels.get(), sub_.w, sub_.h, sub_.w * 4, int(f.m_x) + sub_.x,
                           int(f.m_y) + sub_.y, 1, true);
    }
    const double k = dipScale();
    for (Overlay *o : overlays_) {
        if (o->opacity() <= 0.001) continue;
        o->render(k);
        if (o->pixels.empty()) continue;
        blendPremultiplied(buf.data(), w, h, o->pixels.data(), o->pixelWidth, o->pixelHeight, o->pixelWidth * 4,
                           int(std::lround(o->rect.x * k)), int(std::lround(o->rect.y * k)), o->opacity(), false);
    }
    return buf;
}

static wxImage bgraToImage(const std::vector<uint8_t> &buf, int w, int h) {
    wxImage img(w, h, false);
    unsigned char *d = img.GetData();
    for (size_t i = 0, n = size_t(w) * size_t(h); i < n; i++) {
        d[i * 3] = buf[i * 4 + 2];
        d[i * 3 + 1] = buf[i * 4 + 1];
        d[i * 3 + 2] = buf[i * 4];
    }
    return img;
}

void VideoCanvas::paintSoftware(wxDC &dc) {
    wxSize px = physicalSize();
    std::vector<uint8_t> buf = composeSoftware(px.x, px.y);
    wxBitmap bmp(bgraToImage(buf, px.x, px.y));
    double k = widget_->ToPhys(wxSize(1000, 1000)).x / 1000.0; // physical pixels per logical unit
    bmp.SetScaleFactor(k);
    dc.DrawBitmap(bmp, 0, 0);
}

wxImage VideoCanvas::capture() {
    wxSize px = physicalSize();
    if (gl_ && !glFailed_ && initGL()) {
        drawGL(false);
        std::vector<uint8_t> rgba(size_t(px.x) * size_t(px.y) * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadBuffer(GL_BACK);
        glReadPixels(0, 0, px.x, px.y, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        wxImage img(px.x, px.y, false);
        unsigned char *d = img.GetData();
        for (int y = 0; y < px.y; y++) {
            const uint8_t *s = rgba.data() + size_t(px.y - 1 - y) * size_t(px.x) * 4;
            unsigned char *o = d + size_t(y) * size_t(px.x) * 3;
            for (int x = 0; x < px.x; x++) {
                o[x * 3] = s[x * 4];
                o[x * 3 + 1] = s[x * 4 + 1];
                o[x * 3 + 2] = s[x * 4 + 2];
            }
        }
        refresh();
        return img;
    }
    return bgraToImage(composeSoftware(px.x, px.y), px.x, px.y);
}

} // namespace tp
