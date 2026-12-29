/**
 * @file krkr_egl_context.cpp
 * @brief Headless EGL context manager using ANGLE.
 */

#include "krkr_egl_context.h"
#include "krkr_gl.h"

#include <GLES2/gl2.h>
#include <GLES3/gl3.h>
#include <spdlog/spdlog.h>
#include <string>
#if defined(__linux__) && !defined(__ANDROID__)
#include <EGL/eglext.h>
#include <vector>
#endif

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <IOSurface/IOSurface.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>
#endif // TARGET_OS_OSX
#if TARGET_OS_IPHONE
#include <CoreFoundation/CoreFoundation.h>
#endif
#endif // __APPLE__

// Platforms where the frames can go straight into a window of the host app.
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define KRKR_HAS_NATIVE_WINDOW 1
#endif

#if defined(__ANDROID__)
#include <EGL/eglext.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#define EGL_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "krkr2-egl", __VA_ARGS__)
#define EGL_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "krkr2-egl", __VA_ARGS__)
#else
#define EGL_LOGI(...) ((void)0)
#define EGL_LOGE(...) ((void)0)
#endif // __ANDROID__

#if defined(KRKR_HAS_NATIVE_WINDOW)
// The window is an ANativeWindow on Android and a CALayer on iOS.
static EGLNativeWindowType AcquireWindow(void* window) {
#if defined(__ANDROID__)
    auto* native = static_cast<ANativeWindow*>(window);
    ANativeWindow_acquire(native);
    return native;
#else
    CFRetain(window);
    return reinterpret_cast<EGLNativeWindowType>(window);
#endif
}

static void ReleaseWindow(void* window) {
#if defined(__ANDROID__)
    ANativeWindow_release(static_cast<ANativeWindow*>(window));
#else
    CFRelease(window);
#endif
}
#endif

namespace krkr {

// ---------------------------------------------------------------------------
// EGLContextManager
// ---------------------------------------------------------------------------

EGLContextManager::~EGLContextManager() {
    Destroy();
}

// ---------------------------------------------------------------------------
// AcquireAngleDisplay — shared EGL display acquisition logic
// ---------------------------------------------------------------------------

EGLDisplay EGLContextManager::AcquireAngleDisplay(AngleBackend& backend) {
#if defined(__ANDROID__)
    (void)backend;
    EGL_LOGI("AcquireAngleDisplay: using native Android eglGetDisplay(EGL_DEFAULT_DISPLAY)");
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGL_LOGI("AcquireAngleDisplay: eglGetDisplay returned %p", display);
    return display;
#else
    (void)backend;
    return eglGetDisplay(EGL_DEFAULT_DISPLAY);
#endif
}

// ---------------------------------------------------------------------------
// Initialize (Pbuffer mode)
// ---------------------------------------------------------------------------

bool EGLContextManager::Initialize(uint32_t width, uint32_t height,
                                   AngleBackend backend) {
#if defined(KRKR_SWITCH)
    // The Switch shell creates the SDL/Mesa EGL window + GLES context and
    // makes it current before engine_create(). Adopt that context and render
    // to its default framebuffer; the shell swaps after engine_tick().
    // Creating a second pbuffer context here would render off-screen.
    {
        EGLDisplay cur_display = eglGetCurrentDisplay();
        EGLContext cur_context = eglGetCurrentContext();
        EGLSurface cur_surface = eglGetCurrentSurface(EGL_DRAW);
        if (cur_display != EGL_NO_DISPLAY && cur_context != EGL_NO_CONTEXT &&
            cur_surface != EGL_NO_SURFACE) {
            if (context_ != EGL_NO_CONTEXT && !adopted_context_)
                Destroy();
            display_ = cur_display;
            context_ = cur_context;
            surface_ = cur_surface;
            window_surface_ = cur_surface;
            width_ = width;
            height_ = height;
            window_width_ = width;
            window_height_ = height;
            adopted_context_ = true;
            angle_backend_ = backend;
            MarkPictureLost();
            krkr::gl::InvalidateStateCache();
            spdlog::info("Switch EGL: adopted shell SDL/Mesa context {}x{}",
                         width, height);
            return true;
        }
        spdlog::warn("Switch EGL: no current shell context, falling back to pbuffer");
    }
#endif
    if (context_ != EGL_NO_CONTEXT) {
        spdlog::warn("EGLContextManager::Initialize called but context already exists, destroying first");
        Destroy();
    }

    angle_backend_ = backend;
    display_ = AcquireAngleDisplay(angle_backend_);
#if !defined(__linux__) || defined(__ANDROID__)
    if (display_ == EGL_NO_DISPLAY) {
        EGL_LOGE("eglGetDisplay failed: 0x%x", eglGetError());
        spdlog::error("eglGetDisplay failed: 0x{:x}", eglGetError());
        return false;
    }
#endif

    EGLint majorVersion, minorVersion;
    bool initialized = display_ != EGL_NO_DISPLAY && eglInitialize(display_, &majorVersion, &minorVersion) == EGL_TRUE;
#if defined(__linux__) && !defined(__ANDROID__)
    // Which way to the graphics card works differs from desktop to desktop. Nothing is shown with this context, so any of them will do.
    if (!initialized) {
        const char* offered = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
        spdlog::warn("the usual graphics display does not work: 0x{:x}; ANGLE offers: {}", eglGetError(), offered ? offered : "nothing");
        struct Way { const char* name; EGLint type, device, native; };
        // The values of eglext_angle.h and eglext.h
        constexpr EGLint kVulkan = 0x3450, kGL = 0x320D, kGLES = 0x320E, kHardware = 0x320A, kEGL = 0x348E, kSwift = 0x3487, kHeadless = 0x34A5, kSurfaceless = 0x31DD, kX11 = 0x31D5;
        constexpr Way ways[] = { { "Vulkan without a window", kVulkan, kHardware, kHeadless }, { "Vulkan, surfaceless", kVulkan, kHardware, kSurfaceless },
                                 { "Vulkan, X11", kVulkan, kHardware, kX11 }, { "OpenGL ES through EGL, surfaceless", kGLES, kEGL, kSurfaceless },
                                 { "OpenGL ES through EGL", kGLES, kEGL, 0 }, { "OpenGL through EGL", kGL, kEGL, 0 }, { "OpenGL", kGL, 0, 0 },
                                 { "Vulkan in software", kVulkan, kSwift, kHeadless } };
        const auto get = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        for (const Way& w : ways) {
            if (!get) break;
            std::vector<EGLint> attribs{ 0x3203 /* EGL_PLATFORM_ANGLE_TYPE_ANGLE */, w.type };
            if (w.device) attribs.insert(attribs.end(), { 0x3209 /* ..._DEVICE_TYPE_ANGLE */, w.device });
            if (w.native) attribs.insert(attribs.end(), { 0x348F /* ..._NATIVE_PLATFORM_TYPE_ANGLE */, w.native });
            attribs.push_back(EGL_NONE);
            const EGLDisplay display = get(0x3202 /* EGL_PLATFORM_ANGLE_ANGLE */, reinterpret_cast<void*>(EGL_DEFAULT_DISPLAY), attribs.data());
            if (display != EGL_NO_DISPLAY && eglInitialize(display, &majorVersion, &minorVersion)) {
                spdlog::info("graphics display: {}", w.name);
                display_ = display;
                initialized = true;
                break;
            }
            spdlog::warn("graphics display not usable: {} (0x{:x})", w.name, eglGetError());
        }
    }
#endif
    if (!initialized) {
        EGL_LOGE("eglInitialize failed: 0x%x", eglGetError());
        spdlog::error("eglInitialize failed: 0x{:x}", eglGetError());
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("EGL initialized: version %d.%d", majorVersion, minorVersion);
    spdlog::info("EGL initialized: version {}.{}", majorVersion, minorVersion);
    spdlog::info("EGL vendor: {}", eglQueryString(display_, EGL_VENDOR));
    spdlog::info("EGL version string: {}", eglQueryString(display_, EGL_VERSION));

    // Choose a config that supports Pbuffer + GLES2
    // Where frames can go into a window, the config must allow that as well
    EGLint configAttribs[] = {
#if defined(KRKR_HAS_NATIVE_WINDOW)
        EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT | EGL_WINDOW_BIT,
#else
        EGL_SURFACE_TYPE,    EGL_PBUFFER_BIT,
#endif
        EGL_RED_SIZE,        8,
        EGL_GREEN_SIZE,      8,
        EGL_BLUE_SIZE,       8,
        EGL_ALPHA_SIZE,      8,
        EGL_DEPTH_SIZE,      0,
        EGL_STENCIL_SIZE,    0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };

    EGLint numConfigs = 0;
    if (!eglChooseConfig(display_, configAttribs, &config_, 1, &numConfigs) ||
        numConfigs == 0) {
        EGL_LOGE("eglChooseConfig failed: 0x%x, numConfigs=%d", eglGetError(), numConfigs);
        spdlog::error("eglChooseConfig failed: 0x{:x}, numConfigs={}", eglGetError(), numConfigs);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("eglChooseConfig OK: numConfigs=%d", numConfigs);

    // Create the Pbuffer surface
    if (!CreateSurface(width, height)) {
        EGL_LOGE("CreateSurface(Pbuffer) failed for %ux%u", width, height);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("Pbuffer surface created: %ux%u", width, height);

    // Create GLES2 context
    EGLint contextAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, contextAttribs);
    if (context_ == EGL_NO_CONTEXT) {
        EGL_LOGE("eglCreateContext failed: 0x%x", eglGetError());
        spdlog::error("eglCreateContext failed: 0x{:x}", eglGetError());
        DestroySurface();
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("eglCreateContext OK");

    // Make current
    if (!MakeCurrent()) {
        EGL_LOGE("Initial MakeCurrent failed");
        spdlog::error("Initial MakeCurrent failed");
        Destroy();
        return false;
    }
    EGL_LOGI("MakeCurrent OK");

    spdlog::info("ANGLE EGL context created successfully: {}x{}", width, height);
    spdlog::default_logger()->flush();

    // glGetString may return nullptr if the context is not fully ready
    auto safeGlString = [](GLenum name) -> const char* {
        const char* s = reinterpret_cast<const char*>(glGetString(name));
        return s ? s : "(null)";
    };
    spdlog::info("GL_RENDERER: {}", safeGlString(GL_RENDERER));
    spdlog::info("GL_VERSION: {}", safeGlString(GL_VERSION));
    {
        // Software rendering is silent and looks exactly like "the game is
        // extremely laggy". Say so plainly in the log when it happens.
        const std::string renderer = safeGlString(GL_RENDERER);
        if (renderer.find("llvmpipe") != std::string::npos ||
            renderer.find("SwiftShader") != std::string::npos ||
            renderer.find("softpipe") != std::string::npos) {
            spdlog::warn("GL_RENDERER is software rendering ({}): no GPU is being used, frames will be slow. Check the graphics driver / EGL display.", renderer);
        }
    }
    spdlog::default_logger()->flush();

    // Check for GL errors after context creation
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        spdlog::warn("GL error after context creation: 0x{:x}", err);
    }

    // Invalidate the GL state cache since we have a fresh context
    krkr::gl::InvalidateStateCache();

    return true;
}

void EGLContextManager::Destroy() {
    if (adopted_context_) {
        // Shell owns display/context/surface; only drop our references.
        display_ = EGL_NO_DISPLAY;
        surface_ = EGL_NO_SURFACE;
        window_surface_ = EGL_NO_SURFACE;
        context_ = EGL_NO_CONTEXT;
        config_ = nullptr;
        width_ = 0;
        height_ = 0;
        window_width_ = 0;
        window_height_ = 0;
        adopted_context_ = false;
        return;
    }
    DestroyNativeWindowResources();
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

        if (context_ != EGL_NO_CONTEXT) {
            eglDestroyContext(display_, context_);
            context_ = EGL_NO_CONTEXT;
        }

        DestroySurface();

        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
    }
    config_ = nullptr;
    width_ = 0;
    height_ = 0;
}

bool EGLContextManager::MakeCurrent() {
    if (display_ == EGL_NO_DISPLAY || context_ == EGL_NO_CONTEXT) {
        return false;
    }
    if (adopted_context_) {
        // SDL makes a new surface each time the console is put into the dock or taken out: the one of before is gone. Whatever
        // it has made current on this thread is the window.
        const EGLSurface now = eglGetCurrentSurface(EGL_DRAW);
        if (eglGetCurrentContext() != context_ || now == EGL_NO_SURFACE) {
            spdlog::error("the graphics context of the shell is not current on this thread");
            return false;
        }
        if (now != window_surface_) {
            surface_ = window_surface_ = now;
            MarkPictureLost();
        }
        return true;
    }
    // Prefer WindowSurface if available, otherwise use Pbuffer
    EGLSurface target = (window_surface_ != EGL_NO_SURFACE) ? window_surface_ : surface_;
    if (target == EGL_NO_SURFACE) {
        return false;
    }
    if (!eglMakeCurrent(display_, target, target, context_)) {
        spdlog::error("eglMakeCurrent failed: 0x{:x}", eglGetError());
        return false;
    }
    return true;
}

bool EGLContextManager::ReleaseCurrent() {
    if (adopted_context_) return true; // shell keeps its context current
    if (display_ == EGL_NO_DISPLAY) return false;
    return eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE,
                          EGL_NO_CONTEXT) == EGL_TRUE;
}

bool EGLContextManager::Resize(uint32_t width, uint32_t height) {
    if (adopted_context_) {
        // SDL window was resized by the shell (dock/undock); surface follows.
        width_ = width;
        height_ = height;
        window_width_ = width;
        window_height_ = height;
        MarkPictureLost();
        return MakeCurrent();
    }
    if (width == width_ && height == height_) {
        return true; // No change needed
    }

    if (display_ == EGL_NO_DISPLAY || context_ == EGL_NO_CONTEXT) {
        spdlog::error("Cannot resize: EGL not initialized");
        return false;
    }

    // Release the current surface
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    DestroySurface();

    // Create new surface with updated size
    if (!CreateSurface(width, height)) {
        spdlog::error("Failed to create new surface during resize");
        return false;
    }

    // Re-make current
    if (!MakeCurrent()) {
        spdlog::error("MakeCurrent failed after resize");
        return false;
    }

    spdlog::info("EGL surface resized to {}x{}", width, height);
    return true;
}

// ---------------------------------------------------------------------------
// Private helpers
// ---------------------------------------------------------------------------

bool EGLContextManager::CreateSurface(uint32_t width, uint32_t height) {
    EGLint pbufferAttribs[] = {
        EGL_WIDTH,  static_cast<EGLint>(width),
        EGL_HEIGHT, static_cast<EGLint>(height),
        EGL_NONE
    };
    surface_ = eglCreatePbufferSurface(display_, config_, pbufferAttribs);
    if (surface_ == EGL_NO_SURFACE) {
        spdlog::error("eglCreatePbufferSurface failed: 0x{:x}", eglGetError());
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void EGLContextManager::DestroySurface() {
    if (display_ != EGL_NO_DISPLAY && surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
    }
}

// ---------------------------------------------------------------------------
// IOSurface FBO attachment (macOS zero-copy rendering)
// ---------------------------------------------------------------------------

bool EGLContextManager::AttachIOSurface(uint32_t iosurface_id,
                                         uint32_t width, uint32_t height) {
#if defined(__APPLE__) && TARGET_OS_OSX
    if (context_ == EGL_NO_CONTEXT) {
        spdlog::error("AttachIOSurface: EGL context not initialized");
        return false;
    }
    if (iosurface_id == 0 || width == 0 || height == 0) {
        spdlog::error("AttachIOSurface: invalid parameters (id={}, {}x{})",
                      iosurface_id, width, height);
        return false;
    }

    // Clean up previous IOSurface resources
    DestroyIOSurfaceResources();

    // Look up the IOSurface by ID
    IOSurfaceRef surface = IOSurfaceLookup(iosurface_id);
    if (!surface) {
        spdlog::error("AttachIOSurface: IOSurfaceLookup({}) failed", iosurface_id);
        return false;
    }

    // Query the texture target supported by this config
    EGLint textureTarget = 0;
    eglGetConfigAttrib(display_, config_, EGL_BIND_TO_TEXTURE_TARGET_ANGLE,
                       &textureTarget);
    if (textureTarget == 0) {
        // Fallback: try EGL_TEXTURE_RECTANGLE_ANGLE (common on Apple Metal)
        textureTarget = EGL_TEXTURE_RECTANGLE_ANGLE;
    }
    spdlog::info("AttachIOSurface: EGL_BIND_TO_TEXTURE_TARGET_ANGLE = 0x{:x}",
                 textureTarget);

    // Determine the corresponding GL texture target
    GLenum glTextureTarget = GL_TEXTURE_2D;
    if (textureTarget == EGL_TEXTURE_RECTANGLE_ANGLE) {
        glTextureTarget = GL_TEXTURE_RECTANGLE_ANGLE;
    }

    // Create a Pbuffer from the IOSurface using ANGLE's extension
    // EGL_ANGLE_iosurface_client_buffer
    const EGLint pbufferAttribs[] = {
        EGL_WIDTH,                         static_cast<EGLint>(width),
        EGL_HEIGHT,                        static_cast<EGLint>(height),
        EGL_IOSURFACE_PLANE_ANGLE,         0,
        EGL_TEXTURE_TARGET,                textureTarget,
        EGL_TEXTURE_INTERNAL_FORMAT_ANGLE, GL_BGRA_EXT,
        EGL_TEXTURE_FORMAT,                EGL_TEXTURE_RGBA,
        EGL_TEXTURE_TYPE_ANGLE,            GL_UNSIGNED_BYTE,
        EGL_NONE,                          EGL_NONE,
    };

    EGLSurface pbuffer = eglCreatePbufferFromClientBuffer(
        display_, EGL_IOSURFACE_ANGLE,
        static_cast<EGLClientBuffer>(surface),
        config_, pbufferAttribs);

    CFRelease(surface);

    if (pbuffer == EGL_NO_SURFACE) {
        spdlog::error("AttachIOSurface: eglCreatePbufferFromClientBuffer failed: 0x{:x}",
                      eglGetError());
        return false;
    }

    // Create a GL texture and bind the IOSurface pbuffer to it
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(glTextureTarget, tex);
    glTexParameteri(glTextureTarget, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(glTextureTarget, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    // Bind the pbuffer to the texture (this connects the IOSurface content)
    EGLBoolean bindResult = eglBindTexImage(display_, pbuffer, EGL_BACK_BUFFER);
    if (!bindResult) {
        spdlog::error("AttachIOSurface: eglBindTexImage failed: 0x{:x}",
                      eglGetError());
        glDeleteTextures(1, &tex);
        eglDestroySurface(display_, pbuffer);
        return false;
    }

    // Create FBO and attach the IOSurface-backed texture
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                            glTextureTarget, tex, 0);

    // Create stencil renderbuffer
    GLuint rbo = 0;
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8,
                          static_cast<GLsizei>(width),
                          static_cast<GLsizei>(height));
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                               GL_RENDERBUFFER, rbo);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        spdlog::error("AttachIOSurface: FBO incomplete: 0x{:x}", status);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        eglReleaseTexImage(display_, pbuffer, EGL_BACK_BUFFER);
        glDeleteTextures(1, &tex);
        glDeleteRenderbuffers(1, &rbo);
        eglDestroySurface(display_, pbuffer);
        return false;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    iosurface_pbuffer_ = pbuffer;
    iosurface_fbo_ = fbo;
    iosurface_texture_ = tex;
    iosurface_tex_target_ = glTextureTarget;
    iosurface_rbo_depth_ = rbo;
    iosurface_width_ = width;
    iosurface_height_ = height;
    iosurface_id_ = iosurface_id;

    spdlog::info("AttachIOSurface: success (id={}, {}x{}, fbo={}, tex={}, target=0x{:x})",
                 iosurface_id, width, height, fbo, tex, glTextureTarget);
    return true;
#else
    (void)iosurface_id;
    (void)width;
    (void)height;
    spdlog::error("AttachIOSurface: not supported on this platform");
    return false;
#endif // __APPLE__
}

void EGLContextManager::DetachIOSurface() {
    DestroyIOSurfaceResources();
    spdlog::info("DetachIOSurface: reverted to Pbuffer mode");
}

void EGLContextManager::BindRenderTarget() {
    if (iosurface_fbo_ != 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, iosurface_fbo_);
        glViewport(0, 0, static_cast<GLsizei>(iosurface_width_),
                   static_cast<GLsizei>(iosurface_height_));
    } else if ((adopted_context_ || native_window_ != nullptr) &&
               window_surface_ != EGL_NO_SURFACE) {
        // Android WindowSurface mode: render to default FBO (0)
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, static_cast<GLsizei>(window_width_),
                   static_cast<GLsizei>(window_height_));
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, static_cast<GLsizei>(width_),
                   static_cast<GLsizei>(height_));
    }
}

void EGLContextManager::DestroyIOSurfaceResources() {
    if (iosurface_fbo_ != 0) {
        glDeleteFramebuffers(1, &iosurface_fbo_);
        iosurface_fbo_ = 0;
    }
    if (iosurface_rbo_depth_ != 0) {
        glDeleteRenderbuffers(1, &iosurface_rbo_depth_);
        iosurface_rbo_depth_ = 0;
    }
    if (iosurface_texture_ != 0) {
        // Release the texture image binding before deleting
        if (iosurface_pbuffer_ != EGL_NO_SURFACE && display_ != EGL_NO_DISPLAY) {
            eglReleaseTexImage(display_, iosurface_pbuffer_, EGL_BACK_BUFFER);
        }
        glDeleteTextures(1, &iosurface_texture_);
        iosurface_texture_ = 0;
    }
    if (iosurface_pbuffer_ != EGL_NO_SURFACE && display_ != EGL_NO_DISPLAY) {
        eglDestroySurface(display_, iosurface_pbuffer_);
        iosurface_pbuffer_ = EGL_NO_SURFACE;
    }
    iosurface_tex_target_ = 0;
    iosurface_width_ = 0;
    iosurface_height_ = 0;
    iosurface_id_ = 0;
}

// ---------------------------------------------------------------------------
// Android: Initialize EGL directly with a WindowSurface (no Pbuffer)
// ---------------------------------------------------------------------------

bool EGLContextManager::InitializeWithWindow(void* window,
                                              uint32_t width, uint32_t height,
                                              AngleBackend backend) {
#if defined(__ANDROID__)
    if (!window || width == 0 || height == 0) {
        EGL_LOGE("InitializeWithWindow: invalid parameters (window=%p, %ux%u)",
                 window, width, height);
        return false;
    }

    if (context_ != EGL_NO_CONTEXT) {
        EGL_LOGI("InitializeWithWindow: context already exists, destroying first");
        Destroy();
    }

    angle_backend_ = backend;

    // 1. Get EGL display — shared logic with Vulkan → OpenGLES fallback
    display_ = AcquireAngleDisplay(angle_backend_);
    if (display_ == EGL_NO_DISPLAY) {
        EGL_LOGE("InitializeWithWindow: AcquireAngleDisplay failed: 0x%x", eglGetError());
        return false;
    }

    // 2. Initialize EGL
    EGLint majorVersion, minorVersion;
    if (!eglInitialize(display_, &majorVersion, &minorVersion)) {
        EGL_LOGE("InitializeWithWindow: eglInitialize failed: 0x%x", eglGetError());
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("InitializeWithWindow: EGL %d.%d vendor=%s",
             majorVersion, minorVersion,
             eglQueryString(display_, EGL_VENDOR));

    // 3. Choose config — only need EGL_WINDOW_BIT (no Pbuffer)
    EGLint configAttribs[] = {
        EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
        EGL_RED_SIZE,        8,
        EGL_GREEN_SIZE,      8,
        EGL_BLUE_SIZE,       8,
        EGL_ALPHA_SIZE,      8,
        EGL_DEPTH_SIZE,      0,
        EGL_STENCIL_SIZE,    0,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };

    EGLint numConfigs = 0;
    if (!eglChooseConfig(display_, configAttribs, &config_, 1, &numConfigs) ||
        numConfigs == 0) {
        EGL_LOGE("InitializeWithWindow: eglChooseConfig failed: 0x%x numConfigs=%d",
                 eglGetError(), numConfigs);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("InitializeWithWindow: eglChooseConfig OK numConfigs=%d", numConfigs);

    // 4. Create WindowSurface from ANativeWindow
    auto* nativeWindow = static_cast<ANativeWindow*>(window);
    ANativeWindow_acquire(nativeWindow);

    EGLint surfAttribs[] = { EGL_NONE };
    window_surface_ = eglCreateWindowSurface(display_, config_, nativeWindow, surfAttribs);
    if (window_surface_ == EGL_NO_SURFACE) {
        EGL_LOGE("InitializeWithWindow: eglCreateWindowSurface failed: 0x%x", eglGetError());
        ANativeWindow_release(nativeWindow);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("InitializeWithWindow: WindowSurface created %ux%u", width, height);

    // 5. Create GLES2 context
    EGLint contextAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, contextAttribs);
    if (context_ == EGL_NO_CONTEXT) {
        EGL_LOGE("InitializeWithWindow: eglCreateContext failed: 0x%x", eglGetError());
        eglDestroySurface(display_, window_surface_);
        window_surface_ = EGL_NO_SURFACE;
        ANativeWindow_release(nativeWindow);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("InitializeWithWindow: context created");

    // 6. Make current with WindowSurface
    if (!eglMakeCurrent(display_, window_surface_, window_surface_, context_)) {
        EGL_LOGE("InitializeWithWindow: eglMakeCurrent failed: 0x%x", eglGetError());
        eglDestroyContext(display_, context_);
        context_ = EGL_NO_CONTEXT;
        eglDestroySurface(display_, window_surface_);
        window_surface_ = EGL_NO_SURFACE;
        ANativeWindow_release(nativeWindow);
        eglTerminate(display_);
        display_ = EGL_NO_DISPLAY;
        return false;
    }
    EGL_LOGI("InitializeWithWindow: MakeCurrent OK");

    // Disable VSync wait — Flutter already controls frame pacing via its own
    // Choreographer / VSync signal.  Without this, eglSwapBuffers blocks for
    // one VSync period which desynchronises from Flutter's tick and causes
    // visible flicker.
    eglSwapInterval(display_, 0);

    // Store state — no Pbuffer surface_ is created; window_surface_ is primary
    native_window_ = nativeWindow;
    MarkPictureLost();
    window_width_ = width;
    window_height_ = height;
    width_ = width;
    height_ = height;
    // surface_ remains EGL_NO_SURFACE (no Pbuffer fallback)

    // Log GL info
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    EGL_LOGI("InitializeWithWindow: GL_RENDERER=%s GL_VERSION=%s",
             renderer ? renderer : "(null)",
             version ? version : "(null)");

    // Invalidate GL state cache
    krkr::gl::InvalidateStateCache();

    EGL_LOGI("InitializeWithWindow: success %ux%u", width, height);
    return true;
#else
    (void)window;
    (void)width;
    (void)height;
    spdlog::error("InitializeWithWindow: not supported on this platform");
    return false;
#endif
}

// ---------------------------------------------------------------------------
// Android WindowSurface attachment (SurfaceTexture zero-copy rendering)
// ---------------------------------------------------------------------------

bool EGLContextManager::AttachNativeWindow(void* window,
                                            uint32_t width, uint32_t height) {
#if defined(KRKR_HAS_NATIVE_WINDOW)
    if (!window || width == 0 || height == 0) {
        spdlog::error("AttachNativeWindow: invalid parameters (window={}, {}x{})",
                      window != nullptr, width, height);
        return false;
    }
    if (context_ == EGL_NO_CONTEXT) {
        spdlog::error("AttachNativeWindow: EGL context not initialized");
        return false;
    }

    // Clean up previous WindowSurface resources
    DestroyNativeWindowResources();

    const EGLNativeWindowType nativeWindow = AcquireWindow(window);

    EGLint attribs[] = { EGL_NONE };
    window_surface_ = eglCreateWindowSurface(display_, config_,
                                              nativeWindow, attribs);
    if (window_surface_ == EGL_NO_SURFACE) {
        spdlog::error("AttachNativeWindow: eglCreateWindowSurface failed: 0x{:x}",
                      eglGetError());
        ReleaseWindow(window);
        return false;
    }

    // Switch context to WindowSurface
    if (!eglMakeCurrent(display_, window_surface_, window_surface_, context_)) {
        spdlog::error("AttachNativeWindow: eglMakeCurrent(WindowSurface) failed: 0x{:x}",
                      eglGetError());
        eglDestroySurface(display_, window_surface_);
        window_surface_ = EGL_NO_SURFACE;
        ReleaseWindow(window);
        return false;
    }

    // Disable VSync wait — the host controls frame pacing
    eglSwapInterval(display_, 0);

    native_window_ = window;
    MarkPictureLost();
    window_width_ = width;
    window_height_ = height;

    spdlog::info("AttachNativeWindow: success {}x{}", width, height);
    return true;
#else
    (void)window;
    (void)width;
    (void)height;
    spdlog::error("AttachNativeWindow: not supported on this platform");
    return false;
#endif
}

void EGLContextManager::DetachNativeWindow() {
    DestroyNativeWindowResources();
    spdlog::info("DetachNativeWindow: reverted to Pbuffer mode");
}

void EGLContextManager::DestroyNativeWindowResources() {
#if defined(KRKR_HAS_NATIVE_WINDOW)
    if (native_window_) {
        // Revert to Pbuffer surface if available
        if (surface_ != EGL_NO_SURFACE && display_ != EGL_NO_DISPLAY && context_ != EGL_NO_CONTEXT) {
            eglMakeCurrent(display_, surface_, surface_, context_);
        } else if (display_ != EGL_NO_DISPLAY) {
            // No Pbuffer — just unbind
            eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
        if (window_surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(display_, window_surface_);
            window_surface_ = EGL_NO_SURFACE;
        }
        ReleaseWindow(native_window_);
        native_window_ = nullptr;
        window_width_ = 0;
        window_height_ = 0;
    }
#endif
}

// ---------------------------------------------------------------------------
// Global singleton
// ---------------------------------------------------------------------------

EGLContextManager& GetEngineEGLContext() {
    static EGLContextManager instance;
    return instance;
}

} // namespace krkr
