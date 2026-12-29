#include "../PerfSwitch.h"
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#include "krkr_texture2d.h"
#include "krkr_gl.h"
#include "ogl_common.h"
#include "tjsCommHead.h"
#include "../RenderManager.h"
#include "WindowImpl.h"
#include "MsgIntf.h"
#include <string>
#include "../tvpgl.h"
#include "SysInitIntf.h"
#include <assert.h>
#include <cstdarg>
#include <set>
#include <sstream>
#include "Platform.h"
#include "ConfigManager/IndividualConfigManager.h"
#include "opencv2/opencv.hpp"
#include <deque>
#include <algorithm>
#include <unordered_set>
#include "ConfigManager/LocaleConfigManager.h"
#include "etcpak.h"
#include "pvrtc.h"
#include "pvr.h"

// #define TEST_SHADER_ENABLED
#ifndef GL_ETC1_RGB8_OES
#define GL_ETC1_RGB8_OES 0x8D64
#endif
#ifndef GL_COMPRESSED_RGBA8_ETC2_EAC
#define GL_COMPRESSED_RGB8_ETC2 0x9274
#define GL_COMPRESSED_RGBA8_ETC2_EAC 0x9278
#define GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2 0x9276
#endif
#ifndef GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG
#define GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG 0x8C00
#define GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG 0x8C01
#define GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG 0x8C02
#define GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG 0x8C03
#endif
#ifndef GL_COMPRESSED_RGBA_PVRTC_2BPPV2_IMG
#define GL_COMPRESSED_RGBA_PVRTC_2BPPV2_IMG 0x9137
#define GL_COMPRESSED_RGBA_PVRTC_4BPPV2_IMG 0x9138
#endif

namespace TJS {
    void TVPConsoleLog(const ttstr &str);
} // namespace TJS
static void ShowInMessageBox(const char *format, ...) {
    va_list args;
    va_start(args, format);
    char buf[256];
    vsnprintf(buf, 256 - 3, format, args);
    const char *btnText = "OK";
    TVPShowSimpleMessageBox(buf, "Log", 1, &btnText);

    va_end(args);
}

#if 0
#undef CHECK_GL_ERROR_DEBUG
#define CHECK_GL_ERROR_DEBUG()                                                 \
    do {                                                                       \
        GLenum __error = glGetError();                                         \
        if(__error) {                                                          \
            ShowInMessageBox("OpenGL error 0x%04X in %s %s %d\n", __error,     \
                             __FILE__, __FUNCTION__, __LINE__);                \
        }                                                                      \
    } while(false)
#define CHECK_GL_ERROR_DEBUG_WITH_FMT(fmt, ...)                                \
    do {                                                                       \
        GLenum __error = glGetError();                                         \
        if(__error) {                                                          \
            ShowInMessageBox("OpenGL error 0x%04X in %s %s %d\n" fmt, __error, \
                             __FILE__, __FUNCTION__, __LINE__, __VA_ARGS__);   \
        }                                                                      \
    } while(false)
#endif

struct _UsedGLExtInfo {
    _UsedGLExtInfo() {}
    const char *NameBegin = nullptr;
#define _DEFEXT(name) #name
#define DEFEXT(name) const char *GLEXT_##name = _DEFEXT(GL_##name)
    DEFEXT(EXT_unpack_subimage);
    DEFEXT(EXT_shader_framebuffer_fetch);
    DEFEXT(ARM_shader_framebuffer_fetch);
    DEFEXT(NV_shader_framebuffer_fetch);
    DEFEXT(EXT_copy_image);
    DEFEXT(OES_copy_image);
    DEFEXT(ARB_copy_image);
    DEFEXT(NV_copy_image);
    DEFEXT(EXT_clear_texture);
    DEFEXT(ARB_clear_texture);
    DEFEXT(QCOM_alpha_test);
#undef DEFEXT
    const char *NameEnd = nullptr;
};
static const _UsedGLExtInfo UsedGLExtInfo;

static std::unordered_set<std::string> sTVPGLExtensions;
// some quick check flags
static bool GL_CHECK_unpack_subimage;
static bool GL_CHECK_shader_framebuffer_fetch;
static bool TVPFramebufferFetchESSL3 = false;
static bool TVPTestFramebufferFetchESSL3();
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
static bool TVPTestFramebufferFetchDraws();
#endif

bool TVPCheckGLExtension(const std::string &extname) {
    return sTVPGLExtensions.find(extname) != sTVPGLExtensions.end();
}
static bool TVPGLExtensionInfoInited = false;
static void TVPInitGLExtensionInfo() {
    if(TVPGLExtensionInfoInited)
        return;
    TVPGLExtensionInfoInited = true;
    const char *ext_str = (const char *)glGetString(GL_EXTENSIONS);
    if(!ext_str) return; // No GL context (e.g. Flutter mode without EGL surface)
    std::string gl_extensions = ext_str;
    const char *p = gl_extensions.c_str();
    for(char &c : gl_extensions) {
        if(c == ' ') {
            c = 0;
            sTVPGLExtensions.emplace(p);
            p = &c;
            ++p;
        }
    }
    if(*p)
        sTVPGLExtensions.emplace(p);
    IndividualConfigManager *cfgMgr = IndividualConfigManager::GetInstance();
    for(const char *const *name = (&UsedGLExtInfo.NameBegin) + 1; *name;
        ++name) {
        if(!cfgMgr->GetValue<int>(*name, 1)) {
#ifndef _MSC_VER
            sTVPGLExtensions.erase(*name);
#endif
        }
    }
#ifdef WIN32
    sTVPGLExtensions.erase("GL_EXT_unpack_subimage");
#endif
#ifdef TEST_SHADER_ENABLED
    for(const std::string &line : sTVPGLExtensions) {
        spdlog::info("{}", line.c_str());
    }
#endif
}

namespace GL { // independ from global gl functions
#ifndef GLAPIENTRY
#define GLAPIENTRY
#endif
#ifdef _MSC_VER
    typedef PROC(WINAPI fGetProcAddress)(LPCSTR);
#elif defined(__APPLE__) || defined(TARGET_OS_IPHONE) || defined(IOS)
    typedef void *(fGetProcAddress)(const char *);
#elif defined(__ANDROID__)
    typedef void *(EGLAPIENTRY fGetProcAddress)(const char *);
#elif defined(LINUX)
    typedef void *(GLAPIENTRY fGetProcAddress)(const char *);
#else
    typedef void *(fGetProcAddress)(const char *);
#endif
    static fGetProcAddress *glGetProcAddress = nullptr;

    typedef void(GLAPIENTRY fCopyImageSubData)(
        GLuint srcName, GLenum srcTarget, GLint srcLevel, GLint srcX,
        GLint srcY, GLint srcZ, GLuint dstName, GLenum dstTarget,
        GLint dstLevel, GLint dstX, GLint dstY, GLint dstZ, GLsizei width,
        GLsizei height, GLsizei depth);
    static fCopyImageSubData *glCopyImageSubData;
    typedef void(GLAPIENTRY fClearTexImage)(uint texture, int level,
                                            GLenum format, GLenum type,
                                            const void *data);
    static fClearTexImage *glClearTexImage;
    typedef void(GLAPIENTRY fClearTexSubImage)(uint texture, int level,
                                               int xoffset, int yoffset,
                                               int zoffset, GLsizei width,
                                               GLsizei height, GLsizei depth,
                                               GLenum format, GLenum type,
                                               const void *data);
    static fClearTexSubImage *glClearTexSubImage;

#ifdef _MSC_VER
    typedef void(GLAPIENTRY fGetTextureImage)(GLuint texture, GLint level,
                                              GLenum format, GLenum type,
                                              GLsizei bufSize, void *pixels);
    static fGetTextureImage *glGetTextureImage;
#endif

    typedef void(GLAPIENTRY fAlphaFunc)(GLenum func, GLclampf ref);
    static fAlphaFunc *glAlphaFunc;
} // namespace GL

static std::set<GLenum> TVPTextureFormats;
void TVPInitTextureFormatList() {
    if(TVPTextureFormats.empty()) {
        GLint nTexFormats;
        glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &nTexFormats);
        std::vector<GLint> texFormats;
        texFormats.resize(nTexFormats);
        glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, &texFormats.front());
        for(GLint f : texFormats) {
            TVPTextureFormats.insert(f);
        }
    }
}
bool TVPIsSupportTextureFormat(GLenum fmt) {
    return TVPTextureFormats.end() != TVPTextureFormats.find(fmt);
}

static void TVPInitGLExtensionFunc() {
#ifdef _MSC_VER
    GL::glGetProcAddress = wglGetProcAddress;
#elif defined(EGLAPI)
    GL::glGetProcAddress = (GL::fGetProcAddress *)eglGetProcAddress;
#endif

    GL_CHECK_unpack_subimage = TVPCheckGLExtension("GL_EXT_unpack_subimage");
    GL_CHECK_shader_framebuffer_fetch =
        TVPCheckGLExtension("GL_EXT_shader_framebuffer_fetch") ||
        TVPCheckGLExtension("GL_ARM_shader_framebuffer_fetch") ||
        TVPCheckGLExtension("GL_NV_shader_framebuffer_fetch");
    // ANGLE on Metal knows framebuffer fetch only in the form of ESSL 3.00.
    if(const char *renderer = (const char *)glGetString(GL_RENDERER))
        TVPFramebufferFetchESSL3 = strstr(renderer, "ANGLE Metal") != nullptr;
    if(GL_CHECK_shader_framebuffer_fetch && TVPFramebufferFetchESSL3 &&
       !TVPTestFramebufferFetchESSL3())
        GL_CHECK_shader_framebuffer_fetch = false;
#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
    if(GL_CHECK_shader_framebuffer_fetch && !(PERF_SWITCH("fetch", 1) && TVPTestFramebufferFetchDraws()))
        GL_CHECK_shader_framebuffer_fetch = false;
#endif
    spdlog::info("framebuffer fetch: {}{}", GL_CHECK_shader_framebuffer_fetch,
                 TVPFramebufferFetchESSL3 ? " (ESSL 3.00)" : "");

    if(GL::glGetProcAddress) {
#ifdef _MSC_VER
        GL::glGetTextureImage =
            (GL::fGetTextureImage *)GL::glGetProcAddress("glGetTextureImage");
#endif
        if(!GL::glCopyImageSubData &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_EXT_copy_image))
            GL::glCopyImageSubData =
                (GL::fCopyImageSubData *)GL::glGetProcAddress(
                    "glCopyImageSubDataEXT");
        if(!GL::glCopyImageSubData &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_OES_copy_image))
            GL::glCopyImageSubData =
                (GL::fCopyImageSubData *)GL::glGetProcAddress(
                    "glCopyImageSubDataOES");
        if(!GL::glCopyImageSubData &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_NV_copy_image))
            GL::glCopyImageSubData =
                (GL::fCopyImageSubData *)GL::glGetProcAddress(
                    "glCopyImageSubDataNV");
        if(!GL::glCopyImageSubData &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_ARB_copy_image))
            GL::glCopyImageSubData =
                (GL::fCopyImageSubData *)GL::glGetProcAddress(
                    "glCopyImageSubData");

        if(!GL::glClearTexImage &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_EXT_clear_texture)) {
            GL::glClearTexImage = (GL::fClearTexImage *)GL::glGetProcAddress(
                "glClearTexImageEXT");
            GL::glClearTexSubImage =
                (GL::fClearTexSubImage *)GL::glGetProcAddress(
                    "glClearTexSubImageEXT");
        }
        if(!GL::glClearTexImage &&
           TVPCheckGLExtension(UsedGLExtInfo.GLEXT_ARB_clear_texture)) {
            GL::glClearTexImage =
                (GL::fClearTexImage *)GL::glGetProcAddress("glClearTexImage");
            GL::glClearTexSubImage =
                (GL::fClearTexSubImage *)GL::glGetProcAddress(
                    "glClearTexSubImage");
        }
    }
#ifdef GL_ALPHA_TEST
    GL::glAlphaFunc = glAlphaFunc;
#else
#define GL_ALPHA_TEST 0x0BC0
#endif
    if(!GL::glAlphaFunc &&
       TVPCheckGLExtension(UsedGLExtInfo.GLEXT_QCOM_alpha_test))
        GL::glAlphaFunc =
            (GL::fAlphaFunc *)GL::glGetProcAddress("glAlphaFuncQCOM");
}

std::string TVPGetOpenGLInfo() {
    //	TVPInitGLExtensionInfo();
    std::unordered_set<std::string> Extensions;
    const char *ext_raw = (const char *)glGetString(GL_EXTENSIONS);
    if(ext_raw) {
        std::string gl_extensions = ext_raw;
        const char *p = gl_extensions.c_str();
        for(char &c : gl_extensions) {
            if(c == ' ') {
                c = 0;
                Extensions.emplace(p);
                p = &c;
                ++p;
            }
        }
        if(*p)
            Extensions.emplace(p);
    }

    auto safe_gl_str = [](GLenum name) -> const char * {
        const char *s = (const char *)glGetString(name);
        return s ? s : "(unavailable)";
    };
    std::stringstream ret;
    ret << "Renderer : ";
    ret << safe_gl_str(GL_RENDERER);
    ret << "\n";
    ret << "Vendor : ";
    ret << safe_gl_str(GL_VENDOR);
    ret << "\n";
    ret << "Version : ";
    ret << safe_gl_str(GL_VERSION);
    ret << "\n";
    GLint maxTextSize;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextSize);
    ret << "MaxTexureSize : ";
    ret << int(maxTextSize);
    ret << "\n";
    ret << LocaleConfigManager::GetInstance()->GetText(
        "supported_opengl_extension");
    for(const char *const *name = (&UsedGLExtInfo.NameBegin) + 1; *name;
        ++name) {
        if(Extensions.find(*name) != Extensions.end()) {
            ret << "\n";
            ret << *name;
        }
    }

    TVPInitTextureFormatList();
    if(!TVPTextureFormats.empty()) {
        ret << "\n\n";
        ret << "Support texture formats:\n";
        std::map<GLenum, const char *> mapFormatName({
            { 0x87EE, "ATC_RGBA_INTERPOLATED_ALPHA_AMD" },

            { 0x87F9, "3DC_X_AMD" },
            { 0x87FA, "3DC_XY_AMD" },

            { 0x83F0, "S3TC_DXT1_RGB" },
            { 0x83F1, "S3TC_DXT1_RGBA" },
            { 0x83F2, "S3TC_DXT3_RGBA" },
            { 0x83F3, "S3TC_DXT5_RGBA" },

            { 0x8B90, "PALETTE4_RGB8_OES" },
            { 0x8B91, "PALETTE4_RGBA8_OES" },
            { 0x8B92, "PALETTE4_R5_G6_B5_OES" },
            { 0x8B93, "PALETTE4_RGBA4_OES" },
            { 0x8B94, "PALETTE4_RGB5_A1_OES" },
            { 0x8B95, "PALETTE8_RGB8_OES" },
            { 0x8B96, "PALETTE8_RGBA8_OES" },
            { 0x8B97, "PALETTE8_R5_G6_B5_OES" },
            { 0x8B98, "PALETTE8_RGBA4_OES" },
            { 0x8B99, "PALETTE8_RGB5_A1_OES" },

            { 0x8C00, "PVRTC_RGB_4BPPV1" },
            { 0x8C01, "PVRTC_RGB_2BPPV1" },
            { 0x8C02, "PVRTC_RGBA_4BPPV1" },
            { 0x8C03, "PVRTC_RGBA_2BPPV1" },

            { 0x8C92, "ATC_RGB_AMD" },
            { 0x8C93, "ATC_RGBA_EXPLICIT_ALPHA_AMD" },

            { 0x8D64, "ETC1_RGB8" },

            { 0x9137, "PVRTC_2BPPV2" },
            { 0x9138, "PVRTC_4BPPV2" },

            { 0x9270, "EAC_R11" },
            { 0x9271, "EAC_SIGNED_R11" },
            { 0x9272, "EAC_RG11" },
            { 0x9273, "EAC_SIGNED_RG11" },
            { 0x9274, "ETC2_RGB8" },
            { 0x9275, "ETC2_SRGB8" },
            { 0x9276, "ETC2_RGB8_PUNCHTHROUGH_ALPHA1" },
            { 0x9277, "ETC2_SRGB8_PUNCHTHROUGH_ALPHA1" },
            { 0x9278, "ETC2_RGBA8_EAC" },
            { 0x9279, "ETC2_SRGB8_ALPHA8_EAC" },

            { 0x93B0, "ASTC_RGBA_4x4" },
            { 0x93B1, "ASTC_RGBA_5x4" },
            { 0x93B2, "ASTC_RGBA_5x5" },
            { 0x93B3, "ASTC_RGBA_6x5" },
            { 0x93B4, "ASTC_RGBA_6x6" },
            { 0x93B5, "ASTC_RGBA_8x5" },
            { 0x93B6, "ASTC_RGBA_8x6" },
            { 0x93B7, "ASTC_RGBA_8x8" },
            { 0x93B8, "ASTC_RGBA_10x5" },
            { 0x93B9, "ASTC_RGBA_10x6" },
            { 0x93BA, "ASTC_RGBA_10x8" },
            { 0x93BB, "ASTC_RGBA_10x10" },
            { 0x93BC, "ASTC_RGBA_12x10" },
            { 0x93BD, "ASTC_RGBA_12x12" },

            { 0x93C0, "ASTC_RGBA_3x3x3" },
            { 0x93C1, "ASTC_RGBA_4x3x3" },
            { 0x93C2, "ASTC_RGBA_4x4x3" },
            { 0x93C3, "ASTC_RGBA_4x4x4" },
            { 0x93C4, "ASTC_RGBA_5x4x4" },
            { 0x93C5, "ASTC_RGBA_5x5x4" },
            { 0x93C6, "ASTC_RGBA_5x5x5" },
            { 0x93C7, "ASTC_RGBA_6x5x5" },
            { 0x93C8, "ASTC_RGBA_6x6x5" },
            { 0x93C9, "ASTC_RGBA_6x6x6" },

            { 0x93D0, "ASTC_SRGB8_ALPHA8_4x4" },
            { 0x93D1, "ASTC_SRGB8_ALPHA8_5x4" },
            { 0x93D2, "ASTC_SRGB8_ALPHA8_5x5" },
            { 0x93D3, "ASTC_SRGB8_ALPHA8_6x5" },
            { 0x93D4, "ASTC_SRGB8_ALPHA8_6x6" },
            { 0x93D5, "ASTC_SRGB8_ALPHA8_8x5" },
            { 0x93D6, "ASTC_SRGB8_ALPHA8_8x6" },
            { 0x93D7, "ASTC_SRGB8_ALPHA8_8x8" },
            { 0x93D8, "ASTC_SRGB8_ALPHA8_10x5" },
            { 0x93D9, "ASTC_SRGB8_ALPHA8_10x6" },
            { 0x93DA, "ASTC_SRGB8_ALPHA8_10x8" },
            { 0x93DB, "ASTC_SRGB8_ALPHA8_10x10" },
            { 0x93DC, "ASTC_SRGB8_ALPHA8_12x10" },
            { 0x93DD, "ASTC_SRGB8_ALPHA8_12x12" },

            { 0x93E0, "ASTC_SRGB8_ALPHA8_3x3x3" },
            { 0x93E1, "ASTC_SRGB8_ALPHA8_4x3x3" },
            { 0x93E2, "ASTC_SRGB8_ALPHA8_4x4x3" },
            { 0x93E3, "ASTC_SRGB8_ALPHA8_4x4x4" },
            { 0x93E4, "ASTC_SRGB8_ALPHA8_5x4x4" },
            { 0x93E5, "ASTC_SRGB8_ALPHA8_5x5x4" },
            { 0x93E6, "ASTC_SRGB8_ALPHA8_5x5x5" },
            { 0x93E7, "ASTC_SRGB8_ALPHA8_6x5x5" },
            { 0x93E8, "ASTC_SRGB8_ALPHA8_6x6x5" },
            { 0x93E9, "ASTC_SRGB8_ALPHA8_6x6x6" },
        });
        for(GLenum f : TVPTextureFormats) {
            auto it = mapFormatName.find(f);
            if(mapFormatName.end() != it) {
                ret << it->second;
                ret << "\n";
            } else {
                ret << "TexFormat[";
                ret << (int)f;
                ret << "]\n";
            }
        }
    }

    return ret.str();
}

// bool TVPOnOpenGLRendererSelected(bool forceNotice) {
// 	if (!strstr((const char*)glGetString(GL_RENDERER), "Adreno")) {
// 		return false;
// 	}
// //	TVPInitGLExtensionInfo();
// 	bool ret = false;
// 	if (strstr((const char*)glGetString(GL_EXTENSIONS),
// "GL_EXT_shader_framebuffer_fetch")) { 		ret = true; if
// (forceNotice ||
// GlobalConfigManager::GetInstance()->GetValue<int>("noticed_adreno_issue",
// 0) < 1) { 			const char *btnText[2] = {
// 				LocaleConfigManager::GetInstance()->GetText("msgbox_ok").c_str(),
// 				LocaleConfigManager::GetInstance()->GetText("msgbox_nerver_notice").c_str(),
// 			};
// 			int n =
// TVPShowSimpleMessageBox(LocaleConfigManager::GetInstance()->GetText
// 				("issue_GL_EXT_shader_framebuffer_fetch").c_str(),
// "Info", forceNotice ? 1 : 2, btnText); 			if (n == 1) {
// 				GlobalConfigManager::GetInstance()->SetValueInt("noticed_adreno_issue",
// 1); GlobalConfigManager::GetInstance()->SaveToFile();
// 			}
// 		}
// 	}
// //	TVPGLExtensionInfoInited = false;
// 	return ret;
// }

class tTVPOGLTexture2D;
struct GLVertexInfo {
    tTVPOGLTexture2D *tex;
    std::vector<GLfloat> vtx;
};

static bool _CurrentFBOValid = false;
// Every render target keeps its own framebuffer object. Attaching textures to
// one shared framebuffer in turn makes tile-based GPUs submit all pending work
// at each change of the attachment, which costs milliseconds per frame.
static std::unordered_map<GLuint, GLuint> _targetFBOs;
static GLuint _stencilTarget = 0; // texture between BeginStencil and EndStencil
static GLuint _stencil_FBO;
static GLuint _CurrentRenderTarget = 0;
static GLenum _glCompressedTexFormat = GL_RGBA;
unsigned int TVPMaxTextureSize;
static uint64_t _totalVMemSize = 0;
static unsigned int GetMaxTextureWidth() { return TVPMaxTextureSize; }
static unsigned int GetMaxTextureHeight() { return TVPMaxTextureSize; }
// Once rounded up to powers of two for old GPUs. A phone's GPU loads and stores
// the whole texture with every render pass, and a 1280x720 layer took up
// 2048x1024: more than half of that work was for nothing.
static unsigned int texture_size(unsigned int input, unsigned int minimum = 32) {
    return std::max(minimum, (input + 15u) & ~15u);
}

static void _glBindTexture2D(GLuint t) {
    krkr::gl::ActiveTexture(GL_TEXTURE0);
    krkr::gl::BindTexture2D(t);
}

// Clearing a texture is postponed until it is drawn to or read. Scripts clear a
// layer long before drawing on it; doing both in one render pass saves the GPU
// a pass, and phones spend most of the frame on starting and ending passes.
struct tClearColor {
    GLfloat r, g, b, a;
};
static std::unordered_map<GLuint, tClearColor> _pendingClears;

static GLint _prevRenderBuffer;
static GLint _screenFrameBuffer = 0;
unsigned int TVPRenderTargetChanges = 0; // for performance statistics
unsigned int TVPDrawCalls = 0;
unsigned long long TVPUploadedBytes = 0;
unsigned long long TVPVertexBytes = 0;
// Time spent handing frames to the screen; long when the GPU is behind.
double TVPPresentMs = 0;
static unsigned int _stencilBufferW = 0, _stencilBufferH = 0;
void TVPSetRenderTarget(GLuint t) {
    if(t) {
        if(!_CurrentFBOValid) {
            _CurrentFBOValid = true;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &_screenFrameBuffer);
        }
        if(!_CurrentRenderTarget || _CurrentRenderTarget != t) {
            ++TVPRenderTargetChanges;
            GLuint &fbo = _targetFBOs[t];
            if(fbo) {
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            } else {
                glGenFramebuffers(1, &fbo);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                       GL_TEXTURE_2D, t, 0);
            }
        }
        const auto clear = _pendingClears.find(t);
        if(clear != _pendingClears.end()) {
            const tClearColor &c = clear->second;
            glClearColor(c.r, c.g, c.b, c.a);
            glClear(GL_COLOR_BUFFER_BIT);
            _pendingClears.erase(clear);
        }
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER, _screenFrameBuffer);
        _CurrentFBOValid = false;
    }
    _CurrentRenderTarget = t;
}

// Must be called before the content of a texture is used in any other way than
// through TVPSetRenderTarget().
static void _ResolveClear(GLuint t) {
    if(_pendingClears.empty() || !_pendingClears.count(t))
        return;
    const bool wasValid = _CurrentFBOValid;
    TVPSetRenderTarget(t);
    if(!wasValid)
        TVPSetRenderTarget(0);
}

// Every texture owned by the render manager must be deleted through here. GL
// may hand a deleted texture's name to the next one created. If the framebuffer
// of the old texture were still remembered, drawing to the new texture would be
// silently lost, leaving whatever its memory held before (e.g. the previous
// character's outline behind a line of text).
static void _DeleteTexture(GLuint t);

// Large empty textures are kept for the next one of the same size. Message pages
// and characters take a new one in nearly every frame, and creating and freeing
// it makes the system map and clear megabytes of memory each time.
struct tSpareTexture {
    GLuint name;
    unsigned int w, h;
};
static std::vector<tSpareTexture> _spareTextures; // oldest first, all RGBA
static const size_t kMaxSpareTextures = 10;
static const uint64_t kMaxSpareBytes = 48u << 20;

static bool _KeepSpare(GLuint t, unsigned int w, unsigned int h) {
    const uint64_t bytes = (uint64_t)w * h * 4;
    if(bytes < 256 * 256 * 4 || bytes > kMaxSpareBytes / 2 ||
       _stencilTarget == t)
        return false;
    if(_CurrentFBOValid && _CurrentRenderTarget == t)
        TVPSetRenderTarget(0);
    _pendingClears.erase(t);
    _spareTextures.push_back({ t, w, h });
    uint64_t total = 0;
    for(const auto &s : _spareTextures)
        total += (uint64_t)s.w * s.h * 4;
    while(_spareTextures.size() > kMaxSpareTextures || total > kMaxSpareBytes) {
        const tSpareTexture s = _spareTextures.front();
        _spareTextures.erase(_spareTextures.begin());
        total -= (uint64_t)s.w * s.h * 4;
        _DeleteTexture(s.name);
    }
    return true;
}

// 0 if there is none. The caller gets it transparent, like a new one.
static GLuint _TakeSpare(unsigned int w, unsigned int h) {
    for(size_t i = _spareTextures.size(); i-- > 0;) {
        if(_spareTextures[i].w != w || _spareTextures[i].h != h)
            continue;
        const GLuint t = _spareTextures[i].name;
        _spareTextures.erase(_spareTextures.begin() + i);
        _pendingClears[t] = { 0.f, 0.f, 0.f, 0.f };
        return t;
    }
    return 0;
}

static void _DeleteTexture(GLuint t) {
    if(_CurrentFBOValid && _CurrentRenderTarget == t)
        TVPSetRenderTarget(0);
    if(_stencilTarget == t)
        _stencilTarget = 0;
    _pendingClears.erase(t);
    const auto it = _targetFBOs.find(t);
    if(it != _targetFBOs.end()) {
        glDeleteFramebuffers(1, &it->second);
        _targetFBOs.erase(it);
    }
    krkr::gl::DeleteTexture(t);
}

static void _RestoreGLStatues() {
    if(GL_CHECK_unpack_subimage) {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    krkr::gl::BlendResetToCache();
    TVPSetRenderTarget(0);
    // viewport will be set by the host rendering system (Flutter)
}

static tjs_uint8 *TVPShrinkXYBy2(tjs_uint *dpitch, const tjs_uint8 *src,
                                 tjs_int spitch, tjs_uint srcw, tjs_uint srch) {
    tjs_uint dstw = (srcw + 1) / 2, dsth = (srch + 1) / 2;
    tjs_uint dp = *dpitch = (dstw * 4 + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * dsth], *dst = ret;
    tjs_uint wpitch = srcw / 2 * 4, h = srch / 2;
    bool xtail = srcw & 1;
    for(tjs_uint y = 0; y < h; y++) {
        const tjs_uint8 *sline = src, *sline2 = src + spitch;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[4] + sline2[0] + sline2[4];
            *dline++ = sum / 4;
            ++sline;
            ++sline2;
            sum = sline[0] + sline[4] + sline2[0] + sline2[4];
            *dline++ = sum / 4;
            ++sline;
            ++sline2;
            sum = sline[0] + sline[4] + sline2[0] + sline2[4];
            *dline++ = sum / 4;
            ++sline;
            ++sline2;
            sum = sline[0] + sline[4] + sline2[0] + sline2[4];
            *dline++ = sum / 4;
            ++sline;
            ++sline2;
            sline += 4;
            sline2 += 4;
        }
        if(xtail) {
            tjs_uint32 sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2; /*++sline; ++sline2;*/
        }
        dst += dp;
        src += spitch;
        src += spitch;
    }
    if(srch & 1 /*ytail*/) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sline += 4;
        }
        if(xtail) {
            tjs_uint32 sum = *(tjs_uint32 *)sline;
            *(tjs_uint32 *)dline = sum;
        }
    }
    return ret;
}

static tjs_uint8 *TVPShrinkXBy2(tjs_uint *dpitch, const tjs_uint8 *src,
                                tjs_int spitch, tjs_uint srcw, tjs_uint srch) {
    tjs_uint dstw = (srcw + 1) / 2;
    tjs_uint dp = *dpitch = (dstw * 4 + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * srch], *dst = ret;
    tjs_uint wpitch = srcw / 2 * 4;
    bool xtail = srcw & 1;
    for(tjs_uint y = 0; y < srch; y++) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sum = sline[0] + sline[4];
            *dline++ = sum / 2;
            ++sline;
            sline += 4;
        }
        if(xtail) {
            tjs_uint32 sum = *(tjs_uint32 *)sline;
            *(tjs_uint32 *)dline = sum;
        }
        dst += dp;
        src += spitch;
    }
    return ret;
}

static tjs_uint8 *TVPShrinkYBy2(tjs_uint *dpitch, const tjs_uint8 *src,
                                tjs_int spitch, tjs_uint srcw, tjs_uint srch) {
    tjs_uint dsth = (srch + 1) / 2;
    tjs_uint dp = *dpitch = (srcw * 4 + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * dsth], *dst = ret;
    tjs_uint wpitch = srcw * 4, h = srch / 2;
    for(tjs_uint y = 0; y < h; y++) {
        const tjs_uint8 *sline = src, *sline2 = src + spitch;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
            sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
        }
        dst += dp;
        src += spitch;
        src += spitch;
    }
    if(srch & 1 /*ytail*/) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = *(tjs_uint32 *)sline;
            *(tjs_uint32 *)dline = sum;
            dline += 4;
            sline += 4;
        }
    }
    return ret;
}

static tjs_uint8 *TVPShrinkXYBy2_8(tjs_uint *dpitch, const tjs_uint8 *src,
                                   tjs_int spitch, tjs_uint srcw,
                                   tjs_uint srch) {
    tjs_uint dstw = (srcw + 1) / 2, dsth = (srch + 1) / 2;
    tjs_uint dp = *dpitch = (dstw + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * dsth], *dst = ret;
    tjs_uint wpitch = srcw / 2, h = srch / 2;
    bool xtail = srcw & 1;
    for(tjs_uint y = 0; y < h; y++) {
        const tjs_uint8 *sline = src, *sline2 = src + spitch;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[1] + sline2[0] + sline2[1];
            *dline++ = sum / 4;
            ++sline;
            ++sline2;
            sline += 1;
            sline2 += 1;
        }
        if(xtail) {
            tjs_uint32 sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
        }
        dst += dp;
        src += spitch;
        src += spitch;
    }
    if(srch & 1 /*ytail*/) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[1];
            *dline++ = sum / 2;
            ++sline;
            ++sline;
        }
        if(xtail) {
            *dline = *sline;
        }
    }
    return ret;
}

static tjs_uint8 *TVPShrinkXBy2_8(tjs_uint *dpitch, const tjs_uint8 *src,
                                  tjs_int spitch, tjs_uint srcw,
                                  tjs_uint srch) {
    tjs_uint dstw = (srcw + 1) / 2;
    tjs_uint dp = *dpitch = (dstw + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * srch], *dst = ret;
    tjs_uint wpitch = srcw / 2;
    bool xtail = srcw & 1;
    for(tjs_uint y = 0; y < srch; y++) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline[1];
            *dline++ = sum / 2;
            ++sline;
            sline += 1;
        }
        if(xtail) {
            *dline = *sline;
        }
        dst += dp;
        src += spitch;
    }
    return ret;
}

static tjs_uint8 *TVPShrinkYBy2_8(tjs_uint *dpitch, const tjs_uint8 *src,
                                  tjs_int spitch, tjs_uint srcw,
                                  tjs_uint srch) {
    tjs_uint dsth = (srch + 1) / 2;
    tjs_uint dp = *dpitch = (srcw + 7) & ~7;
    tjs_uint8 *ret = new tjs_uint8[dp * dsth], *dst = ret;
    tjs_uint wpitch = srcw, h = srch / 2;
    for(tjs_uint y = 0; y < h; y++) {
        const tjs_uint8 *sline = src, *sline2 = src + spitch;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            tjs_uint32 sum = sline[0] + sline2[0];
            *dline++ = sum / 2;
            ++sline;
            ++sline2;
        }
        dst += dp;
        src += spitch;
        src += spitch;
    }
    if(srch & 1 /*ytail*/) {
        const tjs_uint8 *sline = src;
        tjs_uint8 *dline = dst, *lend = dline + wpitch;
        while(dline < lend) {
            *dline++ = *sline++;
        }
    }
    return ret;
}

static tjs_uint8 *TVPShrink(tjs_uint *dpitch, const tjs_uint8 *src,
                            tjs_int spitch, tjs_uint srcw, tjs_uint srch,
                            tjs_uint dstw, tjs_uint dsth) {
    if(srcw == dstw) {
        if((srch + 1) / 2 == dsth) {
            return TVPShrinkYBy2(dpitch, src, spitch, srcw, srch);
        }
    } else if((srcw + 1) / 2 == dstw) {
        if(srch == dsth) {
            return TVPShrinkXBy2(dpitch, src, spitch, srcw, srch);
        } else if((srch + 1) / 2 == dsth) {
            return TVPShrinkXYBy2(dpitch, src, spitch, srcw, srch);
        }
    }
    *dpitch = (dstw * 4 + 7) & ~7;
    tjs_uint8 *tmp = new tjs_uint8[*dpitch * dsth];
    cv::Size dsize(dstw, dsth);
    cv::Mat src_img(srch, srcw, CV_8UC4, (void *)src, spitch);
    cv::Mat dst_img(dsth, dstw, CV_8UC4, (void *)tmp, *dpitch);
    cv::resize(src_img, dst_img, dsize, 0, 0, cv::INTER_LINEAR);
    return tmp;
}

static tjs_uint8 *TVPShrink_8(tjs_uint *dpitch, const tjs_uint8 *src,
                              tjs_int spitch, tjs_uint srcw, tjs_uint srch,
                              tjs_uint dstw, tjs_uint dsth) {
    if(srcw == dstw) {
        if((srch + 1) / 2 == dsth) {
            return TVPShrinkYBy2_8(dpitch, src, spitch, srcw, srch);
        }
    } else if((srcw + 1) / 2 == dstw) {
        if(srch == dsth) {
            return TVPShrinkXBy2_8(dpitch, src, spitch, srcw, srch);
        } else if((srch + 1) / 2 == dsth) {
            return TVPShrinkXYBy2_8(dpitch, src, spitch, srcw, srch);
        }
    }
    *dpitch = (dstw + 7) & ~7;
    tjs_uint8 *tmp = new tjs_uint8[*dpitch * dsth];
    cv::Size dsize(dstw, dsth);
    cv::Mat src_img(srch, srcw, CV_8UC1, (void *)src, spitch);
    cv::Mat dst_img(dsth, dstw, CV_8UC1, (void *)tmp, *dpitch);
    cv::resize(src_img, dst_img, dsize, 0, 0, cv::INTER_LINEAR);
    return tmp;
}

static tjs_uint8 *TVPShrinkImage(TVPTextureFormat::e fmt, tjs_uint &dpitch,
                                 const tjs_uint8 *src, tjs_int spitch,
                                 tjs_uint srcw, tjs_uint srch, tjs_uint dstw,
                                 tjs_uint dsth) {
    if(srch == dsth && srcw == dstw)
        return nullptr;
    return (fmt == TVPTextureFormat::RGBA ? TVPShrink : TVPShrink_8)(
        &dpitch, src, spitch, srcw, srch, dstw, dsth);
}

static bool TVPCheckOpaqueRGBA(const tjs_uint8 *pixel, tjs_int pitch, tjs_int w,
                               tjs_int h) {
    const tjs_uint8 *p = pixel;
    for(int y = 0; y < h; ++y) {
        const tjs_uint8 *line = p;
        for(int x = 0; x < w; ++x) {
            if(line[3] != 0xFF) {
                return false;
            }
            line += 4;
        }
        p += pitch;
    }
    return true;
}

static bool TVPCheckSolidPixel(const tjs_uint8 *pixel, tjs_int pitch, tjs_int w,
                               tjs_int h) {
    const tjs_uint8 *p = pixel;
    tjs_uint32 clr = *(const tjs_uint32 *)p;
    for(int y = 0; y < h; ++y) {
        const tjs_uint32 *line = (const tjs_uint32 *)p;
        for(int x = 0; x < w; ++x) {
            if(line[x] != clr) {
                return false;
            }
        }
        p += pitch;
    }
    return true;
}

class tTVPOGLTexture2D : public iTVPTexture2D {
    friend class TVPRenderManager_OpenGL;

public:
    GLuint texture = 0;
    bool IsCompressed = false;

protected:
    TVPTextureFormat::e Format;
    unsigned int internalW;
    unsigned int internalH;
    unsigned char *PixelData = nullptr; // read only
    int PixelDataCounter = 0;
    float _scaleW = 1, _scaleH = 1;

    tTVPOGLTexture2D(unsigned int w, unsigned int h, TVPTextureFormat::e format,
                     GLint mode = GL_LINEAR) :
        iTVPTexture2D(w, h), Format(format) {
        if(mode) {
            glGenTextures(1, &texture);
            krkr::gl::BindTexture2D(texture);

            // glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mode);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mode);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }

    ~tTVPOGLTexture2D() override {
        _totalVMemSize -= internalW * internalH * getPixelSize();
        if(PixelData)
            delete[] PixelData;
        if(texture && !(Recyclable && _KeepSpare(texture, internalW, internalH)))
            _DeleteTexture(texture);
    }

    bool Recyclable = false; // made by InitEmpty()

    int getPixelSize() {
        switch(Format) {
            case TVPTextureFormat::Gray:
                return 1;
            case TVPTextureFormat::RGB:
                return 3;
            case TVPTextureFormat::RGBA:
                return 4;
            default:
                return (int)Format;
        }
    }

    void InternalInit(const void *pixel, unsigned int intw, unsigned int inth,
                      unsigned int pitch) {
        GLenum pixfmt = GL_RGBA;
        GLenum internalfmt = GL_RGBA;
        switch(Format) {
            case TVPTextureFormat::Gray:
                pixfmt = GL_LUMINANCE;
                internalfmt = GL_LUMINANCE;
                break;
            case TVPTextureFormat::RGB:
                pixfmt = GL_RGB;
                internalfmt = GL_RGB;
                break;
            case TVPTextureFormat::RGBA:
                pixfmt = GL_RGBA;
                internalfmt = GL_RGBA;
                break;
            default:
                break;
        }

        switch(pitch & 7) {
            case 0:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
                break;
            case 2:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            case 4:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                break;
            case 6:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            default:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                break;
        }

        TVPCheckMemory();
        _pendingClears.erase(texture);
        _glBindTexture2D(texture);
        if(pixel) TVPUploadedBytes += 4ull * intw * inth;
        glTexImage2D(GL_TEXTURE_2D, 0, internalfmt, intw, inth, 0, pixfmt,
                     GL_UNSIGNED_BYTE, pixel);

        internalW = intw;
        internalH = inth;
        _totalVMemSize += internalW * internalH * getPixelSize();
        CHECK_GL_ERROR_DEBUG();
    }

    void InternalUpdate(const void *pixel, int pitch, int x, int y, int w,
                        int h) {
        if(_scaleW != 1.f || _scaleH != 1.f) {
            RestoreNormalSize();
        }
        if(x == 0 && y == 0 && w >= (int)internalW && h >= (int)internalH)
            _pendingClears.erase(texture); // nothing of it would remain
        else
            _ResolveClear(texture);
        const unsigned char *src = (const unsigned char *)pixel;
        GLenum pixfmt;
        _glBindTexture2D(texture);
        // glBindTexture(GL_TEXTURE_2D, texture);
        unsigned int pixsize = Format & 0xF;
        switch(Format) {
            case TVPTextureFormat::Gray:
                pixfmt = GL_LUMINANCE;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                break;
            case TVPTextureFormat::RGB:
                pixfmt = GL_RGB;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                break;
            case TVPTextureFormat::RGBA:
                pixfmt = GL_RGBA;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                break;
            default:
                return;
        }
        bool rearranged = false;
        const bool use_unpack = GL_CHECK_unpack_subimage && pitch > 0 &&
            (pitch % (int)pixsize) == 0;
        if(use_unpack) {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / (int)pixsize);
        } else if(pitch != (int)(w * pixsize)) {
            rearranged = true;
            unsigned int arrpitch = w * pixsize;
            unsigned char *arr = new unsigned char[arrpitch * h], *p = arr;
            for(int i = 0; i < h; ++i, p += arrpitch, src += pitch)
                memcpy(p, src, arrpitch);
            src = arr;
        }
        TVPUploadedBytes += 4ull * w * h;
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, pixfmt, GL_UNSIGNED_BYTE,
                        src);
        if(use_unpack)
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        if(rearranged)
            delete[] src;
        CHECK_GL_ERROR_DEBUG();
    }

    bool RestoreNormalSize();

    TVPTextureFormat::e GetFormat() const override { return Format; }

    class AdapterTexture2D : public krkr::Texture2D {
    public:
        iTVPTexture2D *_owner;
        AdapterTexture2D(iTVPTexture2D *owner, GLuint name, int w, int h) {
            _name = name;
            _owner = owner;
            _owner->AddRef();
            _contentSize = krkr::Size(w, h);
            _maxS = 1;
            _maxT = 1;
            _pixelsWide = w;
            _pixelsHigh = h;
            _pixelFormat = krkr::PixelFormat::RGBA8888;
            _hasPremultipliedAlpha = false;
            _hasMipmaps = false;
            // Removed: setGLProgram() — no longer needed
        }

        ~AdapterTexture2D() override {
            _name = 0;
            _owner->Release();
        }

        void update(GLuint name) { _name = name; }
    };

    krkr::Texture2D *GetAdapterTexture(krkr::Texture2D *orig) override {
        _ResolveClear(texture);
        if(orig) {
            if(orig->getPixelsWide() == internalW &&
               orig->getPixelsHigh() == internalH) {
                static_cast<AdapterTexture2D *>(orig)->update(texture);
                return orig;
            }
        }
        AdapterTexture2D *ret =
            new AdapterTexture2D(this, texture, internalW, internalH);
        ret->autorelease();
        return ret;
    }

public:
    bool IsOpaque() override {
        switch(Format) {
            case TVPTextureFormat::Gray:
            case TVPTextureFormat::RGB:
                return true;
            case TVPTextureFormat::RGBA:
            case TVPTextureFormat::None:
                return false;
            case TVPTextureFormat::Compressed:
            case TVPTextureFormat::CompressedEnd:
                break;
        }
        return false;
    }

    bool GetScale(float &x, float &y) override {
        x = _scaleW;
        y = _scaleH;
        return true;
    }

    bool IsClearedTransparent() const override {
        const auto clear = _pendingClears.find(texture);
        return clear != _pendingClears.end() && clear->second.a == 0;
    }

    uint32_t GetNativeGLTextureId() const override {
        _ResolveClear(texture);
        return static_cast<uint32_t>(texture);
    }

    const void *GetScanLineForRead(tjs_uint l) override;

    tjs_uint32 GetPoint(int x, int y) override {
        if(PixelData)
            return *(uint32_t *)&PixelData[y * GetPitch() + x * 4];
        unsigned long clr = 0;
        TVPSetRenderTarget(texture);
        glViewport(0, 0, internalW, internalH);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(x * _scaleW, y * _scaleH, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                     &clr);
        return clr;
    }

    tjs_int GetPitch() const override {
        if(_scaleW == 1.f && _scaleH == 1.f)
            return internalW * 4;
        return tjs_int(internalW / _scaleW) * 4;
    }
    tjs_uint GetInternalWidth() const override { return internalW; }
    tjs_uint GetInternalHeight() const override { return internalH; }
    virtual void AsTarget() { assert(false); }
    virtual void SyncPixel() {
        if(PixelData && --PixelDataCounter <= 0) {
            delete[] PixelData;
            PixelData = nullptr;
        }
    }
    virtual void ApplyVertex(GLVertexInfo &vtx, const tTVPRect &rc) {
        vtx.tex = this;
        GLfloat sminu, smaxu, sminv, smaxv;
        sminu = (GLfloat)rc.left;
        smaxu = (GLfloat)rc.right;
        sminv = (GLfloat)rc.top;
        smaxv = (GLfloat)rc.bottom;
        float tw = _scaleW / internalW;
        float th = _scaleH / internalH;
        sminu *= tw;
        smaxu *= tw;
        sminv *= th;
        smaxv *= th;
        vtx.vtx.resize(6 * 2);
        GLfloat *pt = &vtx.vtx.front();
        pt[0] = sminu;
        pt[1] = sminv;
        pt[2] = smaxu;
        pt[3] = sminv;
        pt[4] = sminu;
        pt[5] = smaxv;

        pt[6] = smaxu;
        pt[7] = sminv;
        pt[8] = sminu;
        pt[9] = smaxv;
        pt[10] = smaxu;
        pt[11] = smaxv;
    }
    virtual void ApplyVertex(GLVertexInfo &vtx, const tTVPPointD *p, int n) {
        vtx.tex = this;
        vtx.vtx.resize(n * 2);
        GLfloat *pt = &vtx.vtx.front();
        float tw = _scaleW / internalW;
        float th = _scaleH / internalH;
        for(int i = 0; i < n; ++i) {
            pt[i * 2 + 0] = (float)p[i].x * tw;
            pt[i * 2 + 1] = (float)p[i].y * th;
        }
    }
    void Bind(unsigned int i) { krkr::gl::BindTexture2DN(i, texture); }
};

static TVPTextureFormat::e _GetTextureFormatFromBPP(int bpp) {
    switch(bpp) {
        case 8:
            return TVPTextureFormat::Gray;
        case 24:
            return TVPTextureFormat::RGB;
        case 32:
            return TVPTextureFormat::RGBA;
        default:
            return TVPTextureFormat::None;
    }
}

class tTVPOGLTexture2D_split : public tTVPOGLTexture2D {
    static constexpr size_t MAX_SPLIT_CACHE_ENTRIES = 8;

    struct GLTextureInfoPoint {
        uint16_t X, Y; // max to 65535 x 65535
    };

    union GLTextureInfoIndexer {
        uint32_t Index;
        GLTextureInfoPoint Point;
    };
    struct GLTextureInfo {
        GLuint Name = 0;
        //	uint32_t LastAccessTimeStamp;
        GLTextureInfoPoint Point;
        uint16_t Width = 0, Height = 0;
    };
    //	std::vector<GLuint> UnusedTextureName;
    std::map<uint32_t /*GLTextureInfoIndexer.Index*/, GLTextureInfo>
        CachedTexture;
    tTVPBitmap *Bitmap;
    uint64_t _cachedVMemBytes = 0;

    void ClearTextureCache() {
        for(auto &it : CachedTexture) {
            _DeleteTexture(it.second.Name);
        }
        _totalVMemSize -= _cachedVMemBytes;
        _cachedVMemBytes = 0;
        CachedTexture.clear();
        texture = 0;
    }

    GLuint FetchGLTexture() {
        // 		if (!UnusedTextureName.empty()) {
        // 			GLuint ret = UnusedTextureName.back();
        // 			UnusedTextureName.pop_back();
        // 			return ret;
        // 		}
        GLuint ret;
        glGenTextures(1, &ret);
        krkr::gl::BindTexture2D(ret);

        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return ret;
    }

public:
    tTVPOGLTexture2D_split(tTVPBitmap *bmp) :
        tTVPOGLTexture2D(
            bmp->GetWidth(), bmp->GetHeight(),
            _GetTextureFormatFromBPP(bmp->GetBPP()),
            0 /*don't generate texture*/) { // only accept from bitmap
        Bitmap = bmp;
        Bitmap->AddRef();
    }
    ~tTVPOGLTexture2D_split() override {
        ClearTextureCache();
        if(Bitmap) {
            internalW = 0;
            internalH = 0;
            Bitmap->Release();
        }
        // When Bitmap is null (single texture via AsSingleTexture),
        // keep internalW/H so base destructor correctly subtracts from _totalVMemSize
    }
    void CompactGPUCache() override {
        if(!CachedTexture.empty())
            ClearTextureCache();
    }

    const void *GetScanLineForRead(tjs_uint l) override {
        return Bitmap->GetScanLine(l);
    }
    tjs_int GetPitch() const override { return Bitmap->GetPitch(); }
    tjs_uint32 GetPoint(int x, int y) override {
        if(Bitmap->Is32bit()) {
            return ((uint32_t *)Bitmap->GetScanLine(y))[x];
        } else if(Bitmap->Is8bit()) {
            return ((uint8_t *)Bitmap->GetScanLine(y))[x];
        } else {
            TVPThrowExceptionMessage(
                TJS_W("Unsupported texture format[RGB] for getting "
                      "point color."));
            return 0;
        }
    }
    void Update(const void *pixel, TVPTextureFormat::e format, int pitch,
                const tTVPRect &rc) override {
        TVPThrowExceptionMessage(TJS_W("Static texture cannot update data."));
    }
    void SetPoint(int x, int y, uint32_t clr) override {
        TVPThrowExceptionMessage(
            TJS_W("Static texture cannot set point color."));
    }
    bool IsStatic() override { return true; }
    bool IsOpaque() override {
        if(Bitmap)
            return Bitmap->IsOpaque;
        return false;
    }
    void SyncPixel() override {
        // 		if (CachedTexture.size() > 1) {
        // 			;
        // 		}
    }

    void UpdateTextureData(GLTextureInfo &texinfo, const tTVPRect &rc) {
        unsigned int pixsize = Format & 0xF;
        GLenum pixfmt = GL_RGBA;
        GLenum internalfmt = GL_RGBA;
        switch(Format) {
            case TVPTextureFormat::Gray:
                pixfmt = GL_LUMINANCE;
                internalfmt = GL_LUMINANCE;
                break;
            case TVPTextureFormat::RGB:
                pixfmt = GL_RGB;
                internalfmt = GL_RGB;
                break;
            case TVPTextureFormat::RGBA:
                pixfmt = GL_RGBA;
                internalfmt = GL_RGBA;
                break;
            default:
                break;
        }

        unsigned int pitch = Bitmap->GetPitch();
        switch(pitch & 7) {
            case 0:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
                break;
            case 2:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            case 4:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                break;
            case 6:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            default:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                break;
        }

        uint64_t oldBytes = (uint64_t)texinfo.Width * texinfo.Height * pixsize;

        TVPCheckMemory();
        _glBindTexture2D(texinfo.Name);
        texinfo.Width = pitch / pixsize;
        texinfo.Height = rc.get_height();
        if(texinfo.Width > GetMaxTextureWidth()) {
            texinfo.Width = rc.get_width();
            assert(texinfo.Width <= GetMaxTextureWidth());
            glTexImage2D(GL_TEXTURE_2D, 0, internalfmt, texinfo.Width,
                         texinfo.Height, 0, pixfmt, GL_UNSIGNED_BYTE, nullptr);
            unsigned char *pix = nullptr;
            if(GL_CHECK_unpack_subimage) {
                pix = (unsigned char *)Bitmap->GetScanLine(rc.top);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / pixsize);
            } else {
                pix =
                    new unsigned char[texinfo.Width * texinfo.Height * pixsize];
                unsigned char *src =
                    (unsigned char *)Bitmap->GetScanLine(rc.top);
                unsigned char *dst = pix;
                int dpitch = texinfo.Width * pixsize;
                for(int y = 0; y < texinfo.Height; ++y) {
                    memcpy(dst, src, dpitch);
                    src += pitch;
                    dst += dpitch;
                }
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            }
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, texinfo.Width,
                            texinfo.Height, pixfmt, GL_UNSIGNED_BYTE, pix);
            if(GL_CHECK_unpack_subimage) {
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            } else {
                delete[] pix;
            }
        } else {
            glTexImage2D(GL_TEXTURE_2D, 0, internalfmt, texinfo.Width,
                         texinfo.Height, 0, pixfmt, GL_UNSIGNED_BYTE,
                         Bitmap->GetScanLine(rc.top));
        }

        uint64_t newBytes = (uint64_t)texinfo.Width * texinfo.Height * pixsize;
        _cachedVMemBytes += newBytes - oldBytes;
        _totalVMemSize += newBytes - oldBytes;

        CHECK_GL_ERROR_DEBUG();
    }

    void AsSingleTexture() {
        ClearTextureCache();
        internalW = Bitmap->GetWidth(), internalH = Bitmap->GetHeight();
        if(internalW > GetMaxTextureWidth()) {
            _scaleW = (float)GetMaxTextureWidth() / internalW;
            internalW = GetMaxTextureWidth();
        }
        if(internalH > GetMaxTextureHeight()) {
            _scaleH = (float)GetMaxTextureHeight() / internalH;
            internalH = GetMaxTextureHeight();
        }

        unsigned char *tmp = new unsigned char[internalW * internalH * 4];
        cv::Size dsize(internalW, internalH);
        cv::Mat src_img(Bitmap->GetHeight(), Bitmap->GetWidth(), CV_8UC4,
                        (void *)Bitmap->GetBits(), Bitmap->GetPitch());
        cv::Mat dst_img(internalH, internalW, CV_8UC4, (void *)tmp,
                        internalW * 4);
        cv::resize(src_img, dst_img, dsize, 0, 0, cv::INTER_LINEAR);

        Bitmap->Release(); // release here to relieve memory peak
        Bitmap = nullptr;

        unsigned int pixsize = Format & 0xF;
        GLenum pixfmt = GL_RGBA;
        GLenum internalfmt = GL_RGBA;
        switch(Format) {
            case TVPTextureFormat::Gray:
                pixfmt = GL_LUMINANCE;
                internalfmt = GL_LUMINANCE;
                break;
            case TVPTextureFormat::RGB:
                pixfmt = GL_RGB;
                internalfmt = GL_RGB;
                break;
            case TVPTextureFormat::RGBA:
                pixfmt = GL_RGBA;
                internalfmt = GL_RGBA;
                break;
            default:
                break;
        }

        unsigned int pitch = internalW * 4;
        switch(pitch & 7) {
            case 0:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
                break;
            case 4:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                break;
        }

        TVPCheckMemory();
        texture = FetchGLTexture();
        glTexImage2D(GL_TEXTURE_2D, 0, internalfmt, internalW, internalH, 0,
                     pixfmt, GL_UNSIGNED_BYTE, tmp);
        _totalVMemSize += (uint64_t)internalW * internalH * getPixelSize();

        delete[] tmp;
    }

    void ApplyVertex(GLVertexInfo &vtx, const tTVPPointD *p, int n) override {
        if(!Bitmap) { // route of downscaled single texture
            vtx.tex = this;
            vtx.vtx.resize(n * 2);
            GLfloat *pt = &vtx.vtx.front();
            float tw = _scaleW / internalW;
            float th = _scaleH / internalH;
            for(int i = 0; i < n; ++i) {
                pt[i * 2 + 0] = (float)p[i].x * tw;
                pt[i * 2 + 1] = (float)p[i].y * th;
            }
            return;
        }

        double l = Bitmap->GetWidth(), t = Bitmap->GetHeight(), r = 0, b = 0;
        for(int i = 0; i < n; ++i) {
            const tTVPPointD &pt = p[i];
            if(pt.x < l)
                l = pt.x;
            if(pt.y < t)
                t = pt.y;
            if(pt.x > r)
                r = pt.x;
            if(pt.y > b)
                b = pt.y;
        }
        tTVPRect rc(std::floor(l), std::floor(t), std::ceil(r), std::ceil(b));
        tjs_uint w = rc.get_width(), h = rc.get_height();
        if(w > GetMaxTextureWidth() || h > GetMaxTextureHeight()) {
            AsSingleTexture();
            return ApplyVertex(vtx, p, n);
        }

        vtx.tex = this;
        GLTextureInfoIndexer indexer;
        indexer.Point.X = rc.left;
        indexer.Point.Y = rc.top;
        GLTextureInfo *texinfo;
        auto it = CachedTexture.find(indexer.Index);
        if(it != CachedTexture.end()) {
            texinfo = &it->second;
            texture = texinfo->Name;
            w = std::min(w, Bitmap->GetWidth());
            h = std::min(h, Bitmap->GetHeight());
            if(texinfo->Width < w || texinfo->Height < h) {
                UpdateTextureData(*texinfo, rc);
            }
        } else {
            if(CachedTexture.size() >= MAX_SPLIT_CACHE_ENTRIES)
                ClearTextureCache();
            texture = FetchGLTexture();
            texinfo = &CachedTexture[indexer.Index];
            texinfo->Name = texture;
            texinfo->Point = indexer.Point;
            UpdateTextureData(*texinfo, rc);
        }

        vtx.vtx.resize(n * 2);
        GLfloat *pt = &vtx.vtx.front();
        for(int i = 0; i < n; ++i) {
            pt[i * 2 + 0] = p[i].x - rc.left;
            pt[i * 2 + 1] = p[i].y - rc.top;
        }
    }

    void ApplyVertex(GLVertexInfo &vtx, const tTVPRect &rc) override {
        if(!Bitmap) {
            vtx.tex = this;
            GLfloat sminu, smaxu, sminv, smaxv;
            sminu = (GLfloat)rc.left;
            smaxu = (GLfloat)rc.right;
            sminv = (GLfloat)rc.top;
            smaxv = (GLfloat)rc.bottom;
            float tw = _scaleW / internalW;
            float th = _scaleH / internalH;
            sminu *= tw;
            smaxu *= tw;
            sminv *= th;
            smaxv *= th;
            vtx.vtx.resize(6 * 2);
            GLfloat *pt = &vtx.vtx.front();
            pt[0] = sminu;
            pt[1] = sminv;
            pt[2] = smaxu;
            pt[3] = sminv;
            pt[4] = sminu;
            pt[5] = smaxv;

            pt[6] = smaxu;
            pt[7] = sminv;
            pt[8] = sminu;
            pt[9] = smaxv;
            pt[10] = smaxu;
            pt[11] = smaxv;
            return;
        }
        tjs_uint w = rc.get_width(), h = rc.get_height();
        if(w > GetMaxTextureWidth() || h > GetMaxTextureHeight()) {
            AsSingleTexture();
            return ApplyVertex(vtx, rc);
        }
        vtx.tex = this;
        GLTextureInfoIndexer indexer;
        indexer.Point.X = rc.left;
        indexer.Point.Y = rc.top;
        GLTextureInfo *texinfo;
        auto it = CachedTexture.find(indexer.Index);
        if(it != CachedTexture.end()) {
            texinfo = &it->second;
            texture = texinfo->Name;
            w = std::min(w, Bitmap->GetWidth());
            h = std::min(h, Bitmap->GetHeight());
            if(texinfo->Width < w || texinfo->Height < h) {
                UpdateTextureData(*texinfo, rc);
            }
            //	it->second.LastAccessTimeStamp = 120; // max to 120
            // frames ?
        } else {
            if(CachedTexture.size() >= MAX_SPLIT_CACHE_ENTRIES)
                ClearTextureCache();
            texture = FetchGLTexture();
            texinfo = &CachedTexture[indexer.Index];
            texinfo->Name = texture;
            texinfo->Point = indexer.Point;
            UpdateTextureData(*texinfo, rc);
        }

        vtx.vtx.resize(6 * 2);
        GLfloat *pt = &vtx.vtx.front();
        GLfloat sminu, smaxu, sminv, smaxv;
        sminu = (GLfloat)0;
        smaxu = (GLfloat)w / texinfo->Width;
        sminv = (GLfloat)0;
        smaxv = (GLfloat)h / texinfo->Height;

        pt[0] = sminu;
        pt[1] = sminv;
        pt[2] = smaxu;
        pt[3] = sminv;
        pt[4] = sminu;
        pt[5] = smaxv;

        pt[6] = smaxu;
        pt[7] = sminv;
        pt[8] = sminu;
        pt[9] = smaxv;
        pt[10] = smaxu;
        pt[11] = smaxv;
    }
};

class tTVPOGLTexture2D_static : public tTVPOGLTexture2D {
public:
    // for manual init
    tTVPOGLTexture2D_static(TVPTextureFormat::e format, unsigned int tw,
                            unsigned int th, float sw, float sh,
                            GLint mode = GL_LINEAR) :
        tTVPOGLTexture2D(tw, th, format, mode) {
        _scaleW = sw;
        _scaleH = sh;
    }

    tTVPOGLTexture2D_static(const void *pixel, int pitch, unsigned int iw,
                            unsigned int ih, TVPTextureFormat::e format,
                            unsigned int tw, unsigned int th, float sw,
                            float sh, GLint mode = GL_LINEAR) :
        tTVPOGLTexture2D(tw, th, format, mode) {
        _scaleW = sw;
        _scaleH = sh;
        //	assert(pixel); // pixel must be exist
        int pixsize = getPixelSize();
        if(pitch == iw * pixsize ||
           ((pitch & 7) == 0 && pitch - iw * pixsize < 8)) {
            InternalInit(pixel, iw, ih, pitch);
        } else if(GL_CHECK_unpack_subimage && pitch > 0 && (pitch % pixsize) == 0) {
            InternalInit(nullptr, iw, ih, 0);
            InternalUpdate(pixel, pitch, 0, 0, iw, ih);
        } else { // rearrange
            InternalInit(nullptr, iw, ih, 0);
            int linesize = internalW * pixsize, dstpitch = internalW * pixsize;
            PixelData = new unsigned char[dstpitch * internalH];
            unsigned char *src = (unsigned char *)pixel;
            unsigned char *dst = (unsigned char *)PixelData;
            for(unsigned int y = 0; y < internalH; ++y) {
                memcpy(dst, src, linesize);
                src += pitch;
                dst += dstpitch;
            }
            InternalUpdate(PixelData, dstpitch, 0, 0, internalW, internalH);
            delete[] PixelData;
            PixelData = nullptr;
        }
        //_totalVMemSize += internalW * internalH * pixsize;
    }

    // for compressed texture format
    tTVPOGLTexture2D_static(const void *data, int len, GLenum format,
                            unsigned int tw, unsigned int th, unsigned int iw,
                            unsigned int ih, float sw, float sh) :
        tTVPOGLTexture2D(tw, th, TVPTextureFormat::RGBA, GL_LINEAR) {
        _scaleW = sw;
        _scaleH = sh;
        InitCompressedPixel(data, len, format, iw, ih);
    }

    void InitCompressedPixel(const void *data, unsigned int len, GLenum format,
                             unsigned int width, unsigned int height) {
        TVPCheckMemory();
        _glBindTexture2D(texture);
        glCompressedTexImage2D(GL_TEXTURE_2D, 0, format /*GL_ETC1_RGB8_OES*/,
                               width, height, 0, len, data);
        IsCompressed = true;
        internalW = width;
        internalH = height;
        _totalVMemSize += internalW * internalH * getPixelSize() /*len*/;
        CHECK_GL_ERROR_DEBUG();
    }

    void InitPixel(const void *pixel, unsigned int pitch, GLenum format,
                   GLenum pixfmt, unsigned int intw, unsigned int inth) {
        TVPCheckMemory();
        _glBindTexture2D(texture);
        glTexImage2D(GL_TEXTURE_2D, 0, format, intw, inth, 0, pixfmt,
                     GL_UNSIGNED_BYTE, pixel);

        switch(pitch & 7) {
            case 0:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
                break;
            case 2:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            case 4:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                break;
            case 6:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
                break;
            default:
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                break;
        }

        internalW = intw;
        internalH = inth;
        _totalVMemSize += internalW * internalH * getPixelSize();
        CHECK_GL_ERROR_DEBUG();
    }

    void Update(const void *pixel, TVPTextureFormat::e format, int pitch,
                const tTVPRect &rc) override {
        if(PixelData) {
            delete[] PixelData;
            PixelData = nullptr;
        }
        InternalUpdate(pixel, pitch, rc.left, rc.top, rc.get_width(),
                       rc.get_height());
    };

    void *GetScanLineForWrite(tjs_uint l) override {
        assert(false);
        return nullptr;
    }

    void SetPoint(int x, int y, uint32_t clr) override {
        if(texture) {
            _glBindTexture2D(texture);
            // glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, 1, 1, GL_RGBA,
                            GL_UNSIGNED_BYTE, &clr);
        }
    }

    void SetSize(unsigned int w, unsigned int h) override { assert(false); }

    bool IsStatic() override { return true; }
};

class tTVPOGLTexture2D_mutatble : public tTVPOGLTexture2D {
    bool IsTextureDirty;

    // InternalInit() without pixels, with a kept texture if there is one
    void InitEmpty(unsigned int intw, unsigned int inth) {
        if(Format == TVPTextureFormat::RGBA) {
            Recyclable = true;
            if(const GLuint spare = _TakeSpare(intw, inth)) {
                _DeleteTexture(texture); // no more than a name so far
                texture = spare;
                internalW = intw;
                internalH = inth;
                _totalVMemSize += internalW * internalH * getPixelSize();
                return;
            }
        }
        InternalInit(nullptr, intw, inth, 0);
    }

public:
    tTVPOGLTexture2D_mutatble(const void *pixel, int pitch, unsigned int w,
                              unsigned int h, TVPTextureFormat::e format,
                              float sw, float sh) :
        tTVPOGLTexture2D(
            w, h,
            format == TVPTextureFormat::RGB ? TVPTextureFormat::RGBA : format,
            GL_LINEAR) {
        if(!pixel) {
            _scaleW = sw;
            _scaleH = sh;
            unsigned int intw = texture_size(w * sw),
                         inth = texture_size(h * sh);
            if(intw < w)
                _scaleW = (float)intw / w; // use entire texture if possible
            if(inth < h)
                _scaleH = (float)inth / h;
            InitEmpty(intw, inth);
            IsTextureDirty = false;
            return;
        }
        assert(sw == 1.f && sh == 1.f);

        int pixsize = getPixelSize();
        int intw = w, inth = h;
        if(pixel)
            intw = pitch / pixsize;
        intw = texture_size(intw), inth = texture_size(inth);
        if(!pixel || pitch == intw * pixsize) {
            if(inth == h) {
                InternalInit(pixel, intw, inth, pitch);
                IsTextureDirty = false;
            } else {
                InitEmpty(intw, inth);
                IsTextureDirty = false;
                if(pixel)
                    Update(pixel, Format, pitch, tTVPRect(0, 0, w, h));
            }
        } else if(w == Width) {
            InitEmpty(intw, inth);
            Update(pixel, Format, pitch, tTVPRect(0, 0, pitch / pixsize, h));
        } else if(GL_CHECK_unpack_subimage || pitch == w * pixsize) {
            InitEmpty(intw, inth);
            Update(pixel, Format, pitch, tTVPRect(0, 0, w, h));
        } else {
            InitEmpty(intw, inth);
            PixelData = new unsigned char[internalW * internalH * 4];
            int linesize = w * pixsize, dstpitch = internalW * 4;
            unsigned char *src = (unsigned char *)pixel;
            unsigned char *dst = (unsigned char *)PixelData;
            for(unsigned int y = 0; y < h; ++y) {
                memcpy(dst, src, linesize);
                src += pitch;
                dst += dstpitch;
            }
            IsTextureDirty = true;
        }
    }

    void SyncPixel() override {
        if(PixelData) {
            if(IsTextureDirty) {
                InternalUpdate(PixelData, internalW * 4, 0, 0, internalW,
                               internalH);
                IsTextureDirty = false;
                delete[] PixelData;
                PixelData = nullptr;
            } else if(--PixelDataCounter <= 0) {
                IsTextureDirty = false;
                delete[] PixelData;
                PixelData = nullptr;
            }
        }
        _ResolveClear(texture);
    }

    void Update(const void *pixel, TVPTextureFormat::e format, int pitch,
                const tTVPRect &rc) override {
        if(PixelData) {
            if(rc.left > 0 || rc.top > 0 || rc.bottom < Height ||
               rc.right < Width) {
                unsigned char *src = (unsigned char *)pixel,
                              *dst = (unsigned char *)PixelData;
                int dpitch = internalW * 4;
                for(int y = 0; y < Height; ++y) {
                    memcpy(dst, src, dpitch);
                    src += pitch;
                    dst += dpitch;
                }
                pixel = PixelData;
                pitch = internalW * 4;
                PixelDataCounter = 5;
            } else {
                delete[] PixelData;
                PixelData = nullptr;
            }
            IsTextureDirty = false;
        }
        InternalUpdate(pixel, pitch, rc.left, rc.top, rc.get_width(),
                       rc.get_height());
    }

    void *GetScanLineForWrite(tjs_uint l) override {
        IsTextureDirty = true;
        return (void *)GetScanLineForRead(l);
    }

    void SetPoint(int x, int y, tjs_uint32 clr) override {
        if(texture) {
            SyncPixel();
            _ResolveClear(texture);
            _glBindTexture2D(texture);
            // glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, 1, 1, GL_RGBA,
                            GL_UNSIGNED_BYTE, &clr);
        }
    }

    void SetSize(unsigned int w, unsigned int h) override {
        if(w > internalW || h > internalH) {
            if(PixelData) {
                delete[] PixelData;
                PixelData = nullptr;
            }
            InternalInit(nullptr, texture_size(w), texture_size(h), 0);
        }
        Width = w;
        Height = h;
    }

    bool IsStatic() override { return false; }

    void InvalidatePixelCache() override {
        if (PixelData) { delete[] PixelData; PixelData = nullptr; }
        IsTextureDirty = false;
    }

    void AsTarget() override {
        SyncPixel();
        // The GPU is about to change the content, so a CPU copy kept alive by
        // PixelDataCounter would be stale for the next GetScanLineForRead().
        InvalidatePixelCache();
        TVPSetRenderTarget(texture);
    }
};

class tTVPOGLRenderMethod : public iTVPRenderMethod {
protected:
    friend class TVPRenderManager_OpenGL;
    GLint pos_attr_location;
    std::vector<GLint> tex_coord_attr_location;
    GLenum program;
    int BlendFunc = 0, BlendSrcRGB, BlendDstRGB, BlendSrcA, BlendDstA;
    // 	typedef
    // bool(tTVPOGLRenderMethod::*FCustomProc)(tTVPOGLTexture2D *,
    // const tTVPRect&, const std::vector<GLVertexInfo>&); FCustomProc
    // CustomProc;
    bool tar_as_src;
    bool fetch_tar = false;

public:
    tTVPOGLRenderMethod() : tar_as_src(false) /*, CustomProc(nullptr)*/ {}
    GLint GetPosAttr() const { return pos_attr_location; }
    GLint GetTexCoordAttr(unsigned int n) {
        if(n >= tex_coord_attr_location.size())
            return -1;
        return tex_coord_attr_location[n];
    }
    virtual void Rebuild() = 0;
    virtual void Apply() = 0;
    virtual void onFinish() {}
    tTVPOGLRenderMethod *SetTargetAsSrc() {
        tar_as_src = true;
        return this;
    }
    tTVPOGLRenderMethod *SetBlendFuncSeparate(int func, int srcRGB, int dstRGB,
                                              int srcAlpha,
                                              int dstAlpha) override {
        BlendFunc = func;
        BlendSrcRGB = srcRGB;
        BlendDstRGB = dstRGB;
        BlendSrcA = srcAlpha;
        BlendDstA = dstAlpha;
        return this;
    }
    // The shader reads the target itself (framebuffer fetch).
    tTVPOGLRenderMethod *SetFetchTarget() {
        fetch_tar = true;
        return this;
    }
    // Whether the result depends on what the target texture itself holds. If it
    // does, a bitmap that shares its texture must copy it before drawing.
    bool IsBlendTarget() override { return BlendFunc || fetch_tar; }
    virtual void ApplyTexture(unsigned int i, const GLVertexInfo &info) {
        info.tex->Bind(i);
        glVertexAttribPointer(GetTexCoordAttr(i), 2, GL_FLOAT, GL_FALSE, 0,
                              &info.vtx.front());
    }

    bool (*CustomProc)(tTVPOGLRenderMethod *_method, tTVPOGLTexture2D *_tar,
                       tTVPOGLTexture2D *reftar, const tTVPRect *rctar,
                       const tRenderTexRectArray &textures) = nullptr;
};

static GLenum CompileShader(GLint shadertype, const std::string &src) {
    GLenum shader = glCreateShader(shadertype);
    GLint status;
    const char *pszSource = src.c_str();

    glShaderSource(shader, 1, &pszSource, nullptr);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if(status == 0) {
        GLint length;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        char *info = new char[length + 1];
        info[length] = 0;
        glGetShaderInfoLog(shader, length, nullptr, info);
        ttstr _info(info);
        delete[] info;
        TVPThrowExceptionMessage(TJS_W("Failed to compile shader: %1"), _info);
        return 0;
    } else {
        return shader;
    }
}

static GLenum CombineProgram(GLenum vert, GLenum frag) {
    /* Create one program object to rule them all */
    GLenum program = glCreateProgram();
    /* ... and in the darkness bind them */
    glAttachShader(program, vert);
    glAttachShader(program, frag);
    glLinkProgram(program);

    GLint linkSuccessful;
    glGetProgramiv(program, GL_LINK_STATUS, &linkSuccessful);
    if(!linkSuccessful) {
        GLint length = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        char *info = new char[length + 1];
        info[length] = 0;
        glGetProgramInfoLog(program, length, nullptr, info);
        TVPThrowExceptionMessage(TJS_W("Failed to link shader program:\n%1"),
                                 info);
        delete[] info;
        return -1;
    }

    return program;
}

// Turns the shaders, which are written in ESSL 1.00, into ESSL 3.00.
static const char *const ESSL3VertexPrefix =
    "#version 300 es\n"
    "#define attribute in\n"
    "#define varying out\n";
static const char *const ESSL3FetchPrefix =
    "#version 300 es\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require\n"
    "#define varying in\n"
    "#define texture2D texture\n"
    "layout(location = 0) inout mediump vec4 TVPTargetColor;\n"
    "#define gl_FragColor TVPTargetColor\n"
    "#define gl_LastFragColor TVPTargetColor\n";

class tTVPOGLRenderMethod_Script : public tTVPOGLRenderMethod {
protected:
    std::string m_strScript;
    int m_nTex;
    bool m_bESSL3 = false;

public:
    int GetValidTex() { return m_nTex - tar_as_src; }
    bool init(const std::string &body, int nTex, const char *prefix = nullptr) {
        m_nTex = nTex;
        std::ostringstream str;
        // the only prefix in use enables gl_LastFragColor
        m_bESSL3 = prefix && TVPFramebufferFetchESSL3;
        if(m_bESSL3)
            prefix = ESSL3FetchPrefix;
        if(prefix)
            str << prefix;
        str << "#ifdef GL_ES\n"
               "precision highp float;\n"
               "#endif\n";
        std::ostringstream unif;
        for(int i = 0; i < nTex; ++i) {
            str << "varying vec2 v_texCoord";
            str << i;
            str << ";\n";

            unif << "uniform sampler2D tex";
            unif << i;
            unif << ";\n";
        }
        str << unif.str();
        str << body;
        m_strScript = str.str();
        Rebuild();
        return true;
    }
    void SetParameterColor4B(int id, unsigned int clr) override {
        krkr::gl::UseProgram(program);
        glUniform4f(id, (clr & 0xFF) / 255.0f, ((clr >> 8) & 0xFF) / 255.0f,
                    ((clr >> 16) & 0xFF) / 255.0f, (clr >> 24) / 255.0f);
    };
    std::vector<std::pair<std::string, int>> uniforms; // of the program uniformsOf
    GLuint uniformsOf = 0;
    int EnumParameterID(const char *name) override {
        // Asked for at every draw, and the driver has to look it up or even waits for the GPU.
        if(uniformsOf != program) {
            uniforms.clear();
            uniformsOf = program;
        }
        for(const auto &known : uniforms) {
            if(known.first == name) return known.second;
        }
        int ret = glGetUniformLocation(program, name);
        uniforms.emplace_back(name, ret);
#ifdef _DEBUG
        // assert(ret >= 0);
#endif
        return ret;
    }
    float GetParameterFloat(int id) override {
        GLfloat v = 0.f;
        if(id >= 0) glGetUniformfv(program, id, &v);
        return v;
    }
    void SetParameterOpa(int id, int Value) override {
        krkr::gl::UseProgram(program);
        glUniform1f(id, Value / 255.f);
    };
    void SetParameterFloat(int id, float Value) override {
        krkr::gl::UseProgram(program);
        glUniform1f(id, Value);
    }
    void SetParameterFloatArray(int id, float *Value, int nElem) override {
        krkr::gl::UseProgram(program);
        switch(nElem) {
            case 2:
                glUniform2f(id, Value[0], Value[1]);
                break;
            case 3:
                glUniform3f(id, Value[0], Value[1], Value[2]);
                break;
            case 4:
                glUniform4f(id, Value[0], Value[1], Value[2], Value[3]);
                break;
        }
    }

    static std::vector<GLenum> m_cachedSahder;
    static void ClearCache() { m_cachedSahder.clear(); }
    static GLenum GetVertShader(unsigned int nTex, bool essl3 = false) {
        const unsigned int slot = nTex * 2 + essl3;
        if(slot >= m_cachedSahder.size()) {
            m_cachedSahder.resize(slot + 1);
        }
        if(!m_cachedSahder[slot]) {
            std::ostringstream shader;
            if(essl3)
                shader << ESSL3VertexPrefix;
            shader << "#ifdef GL_ES\n"
                      "precision highp float;\n"
                      "#endif\n";
            shader << "attribute vec2 a_position;\n";
            std::ostringstream body;
            body << "void main() {\n"
                    "    gl_Position = vec4(a_position, 0.0, 1.0);\n";
            std::ostringstream vary;
            for(unsigned int i = 0; i < nTex; ++i) {
                shader << "attribute vec2 a_texCoord";
                shader << i;
                shader << ";\n"; // attribute vec2 a_texCoord0;
                vary << "varying vec2 v_texCoord";
                vary << i;
                vary << ";\n"; // varying vec2 v_texCoord0;
                body << "    v_texCoord";
                body << i;
                body << " = a_texCoord";
                body << i;
                body << ";\n"; // v_texCoord0 = a_texCoord0;
            }
            shader << vary.str();
            shader << body.str();
            shader << "}";
            m_cachedSahder[slot] =
                CompileShader(GL_VERTEX_SHADER, shader.str());
        }
        return m_cachedSahder[slot];
    }

    void Rebuild() override {
        uniformsOf = 0;
        try {
            program =
                CombineProgram(GetVertShader(m_nTex, m_bESSL3),
                               CompileShader(GL_FRAGMENT_SHADER, m_strScript));
        } catch(eTJSError &e) {
            e.AppendMessage("\n");
            e.AppendMessage(Name);
            throw;
        }
        krkr::gl::UseProgram(program);
        std::string tex("tex");
        std::string coord("a_texCoord");
        for(int i = 0; i < m_nTex; ++i) {
            char sCounter[8];
            sprintf(sCounter, "%d", i);
            int loc = glGetUniformLocation(program, (tex + sCounter).c_str());
            glUniform1i(loc, i);
            loc = glGetAttribLocation(program, (coord + sCounter).c_str());
            tex_coord_attr_location.push_back(loc);
        }
        pos_attr_location = glGetAttribLocation(program, "a_position");
    }
    void Apply() override {
        krkr::gl::UseProgram(program);
        if(BlendFunc) {
            glEnable(GL_BLEND);
            glBlendEquation(BlendFunc);
            glBlendFuncSeparate(BlendSrcRGB, BlendDstRGB, BlendSrcA, BlendDstA);
        } else {
            glDisable(GL_BLEND);
        }
    }
    const std::string &GetScript() { return m_strScript; }
};
std::vector<GLenum> tTVPOGLRenderMethod_Script::m_cachedSahder;

static const char *const FramebufferFetchPrefix =
    "#if defined(GL_ARM_shader_framebuffer_fetch)"
    "\n"
    "#extension GL_ARM_shader_framebuffer_fetch : require"
    "\n"
    "#define gl_LastFragColor gl_LastFragColorARM"
    "\n"
    "#elif defined(GL_EXT_shader_framebuffer_fetch)"
    "\n"
    "#extension GL_EXT_shader_framebuffer_fetch : require"
    "\n"
    "#define gl_LastFragColor gl_LastFragData[0]"
    "\n"
    "#elif defined(GL_NV_shader_framebuffer_fetch)"
    "\n"
    "#extension GL_NV_shader_framebuffer_fetch : require"
    "\n"
    "#else"
    "\n"
    "#error noy any framebuffer fetch extension available"
    "\n"
    "#endif"
    "\n";

#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)
// Some drivers of computers say that they know framebuffer fetch and then draw nothing with it: Mesa below ANGLE does. So it is tried, two draws one upon the other.
static bool TVPTestFramebufferFetchDraws() {
    GLint before = 0, view[4] = {};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &before);
    glGetIntegerv(GL_VIEWPORT, view);
    GLuint textures[2] = {}, fbo = 0;
    unsigned char got[4] = {};
    bool right = false;
    try {
        tTVPOGLRenderMethod_Script method;
        method.init("void main() {\n"
                    "    vec4 s = texture2D(tex0, v_texCoord0);\n"
                    "    vec4 d = gl_LastFragColor;\n"
                    "    gl_FragColor = vec4(d.gbr, d.a) * 0.5 + s * 0.25;\n"
                    "}",
                    1, FramebufferFetchPrefix);
        const std::vector<unsigned char> white(16 * 16 * 4, 255);
        glGenTextures(2, textures);
        for(GLuint t : textures) {
            krkr::gl::BindTexture2D(t);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
        glViewport(0, 0, 16, 16);
        glClearColor(0.2f, 0.4f, 0.6f, 0.8f);
        glClear(GL_COLOR_BUFFER_BIT);
        static const GLfloat corners[12] = { -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, 1, 1 };
        method.Apply();
        krkr::gl::BindTexture2D(textures[0]);
        krkr::gl::EnableVertexAttribs(1 << method.GetPosAttr() | 1 << method.GetTexCoordAttr(0));
        glVertexAttribPointer(method.GetPosAttr(), 2, GL_FLOAT, GL_FALSE, 0, corners);
        glVertexAttribPointer(method.GetTexCoordAttr(0), 2, GL_FLOAT, GL_FALSE, 0, corners);
        for(int i = 0; i < 2; ++i) glDrawArrays(GL_TRIANGLES, 0, 6);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, got);
        const int want[4] = { 134, 108, 121, 147 }; // (0.2, 0.4, 0.6, 0.8), twice through the shader
        right = glGetError() == GL_NO_ERROR;
        for(int i = 0; i < 4; ++i) right = right && std::abs(got[i] - want[i]) <= 3;
    } catch(eTJSError &e) {
        spdlog::warn("framebuffer fetch: {}", e.GetMessage().AsStdString());
    }
    if(!right) spdlog::warn("this driver offers framebuffer fetch, but draws {},{},{},{} with it and not 134,108,121,147: the target is copied instead", got[0], got[1], got[2], got[3]);
    glBindFramebuffer(GL_FRAMEBUFFER, before);
    glViewport(view[0], view[1], view[2], view[3]);
    glDeleteFramebuffers(1, &fbo);
    for(GLuint t : textures) krkr::gl::DeleteTexture(t);
    while(glGetError() != GL_NO_ERROR) {}
    return right;
}
#endif

// Without fetch the engine copies the target instead, which is slower but works.
static bool TVPTestFramebufferFetchESSL3() {
    try {
        tTVPOGLRenderMethod_Script method;
        method.init("void main() {\n"
                    "    vec4 s = texture2D(tex0, v_texCoord0);\n"
                    "    vec4 d = gl_LastFragColor;\n"
                    "    gl_FragColor = mix(d, s, s.a);\n"
                    "}",
                    1, "");
        return true;
    } catch(eTJSError &e) {
        spdlog::warn("framebuffer fetch does not work: {}",
                     e.GetMessage().AsStdString());
        return false;
    }
}

class tTVPOGLRenderMethod_FillARGB : public tTVPOGLRenderMethod_Script {
    typedef tTVPOGLRenderMethod_Script inherit;
    uint32_t m_color;

public:
    tTVPOGLRenderMethod_FillARGB() {
        CustomProc = &tTVPOGLRenderMethod_FillARGB::DoFill;
    }

    int EnumParameterID(const char *name) override { return 0; }
    void SetParameterColor4B(int id, unsigned int clr) override {
        m_color = clr;
        // DoFill() may leave the work to the shader
        inherit::SetParameterColor4B(id, clr);
    };

    static bool DoFill(tTVPOGLRenderMethod *method, tTVPOGLTexture2D *tar,
                       tTVPOGLTexture2D *, const tTVPRect *rctar,
                       const tRenderTexRectArray &) {
        uint32_t c =
            static_cast<tTVPOGLRenderMethod_FillARGB *>(method)->m_color;
        uint8_t clr[4] = { (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16),
                           (uint8_t)(c >> 24) };
        const bool full = rctar->left <= 0 && rctar->top <= 0 &&
            rctar->get_width() >= tar->GetWidth() &&
            rctar->get_height() >= tar->GetHeight();
        float sw, sh;
        tar->GetScale(sw, sh);
        if(!tar->IsStatic() && static_cast<iTVPTexture2D *>(tar)->GetFormat() == TVPTextureFormat::RGBA) {
            // Clearing the render target is part of the normal drawing, while
            // glClearTexImage is a separate job for the GPU.
            if(!full && (sw != 1.f || sh != 1.f))
                return false;
            const tClearColor color = { clr[0] / 255.f, clr[1] / 255.f,
                                        clr[2] / 255.f, clr[3] / 255.f };
            if(full) {
                tar->InvalidatePixelCache();
                _pendingClears[tar->texture] = color;
                return true;
            }
            if(rctar->get_width() <= 0 || rctar->get_height() <= 0)
                return true;
            tar->AsTarget();
            glClearColor(color.r, color.g, color.b, color.a);
            glEnable(GL_SCISSOR_TEST);
            glScissor(rctar->left, rctar->top, rctar->get_width(),
                      rctar->get_height());
            glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
            CHECK_GL_ERROR_DEBUG();
            return true;
        }
        if(!GL::glClearTexImage || !GL::glClearTexSubImage)
            return false;
        if(full) {
            GL::glClearTexImage(tar->texture, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                                clr);
        } else {
            if(sw != 1.f && sh != 1.f)
                return false;
            GL::glClearTexSubImage(tar->texture, 0, rctar->left, rctar->top, 0,
                                   rctar->get_width(), rctar->get_height(), 1,
                                   GL_RGBA, GL_UNSIGNED_BYTE, clr);
        }
        CHECK_GL_ERROR_DEBUG();
        // #ifdef _DEBUG
        //         static bool check = false;
        //         if(check) {
        //             cv::Mat _src(tar->GetInternalHeight(),
        //             tar->GetInternalWidth(),
        //                          CV_8UC4);
        //             GL::glGetTextureImage(tar->texture, 0, GL_BGRA,
        //             GL_UNSIGNED_BYTE,
        //                                   tar->GetInternalHeight() *
        //                                       tar->GetInternalWidth() * 4,
        //                                   _src.ptr(0, 0));
        //         }
        // #endif
        return true;
#if 0
		tar->AsTarget();
		glViewport(rctar.left, rctar.top, rctar.get_width(), rctar.get_height());
		glClearColor(
			(m_color & 0xFF) / 255.0f,
			((m_color >> 8) & 0xFF) / 255.0f,
			((m_color >> 16) & 0xFF) / 255.0f,
			(m_color >> 24) / 255.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		return true;
#endif
    }
};

class tTVPOGLRenderMethod_AlphaTest : public tTVPOGLRenderMethod_Script {
    typedef tTVPOGLRenderMethod_Script inherit;

public:
    int EnumParameterID(const char *name) override {
        if(!strcmp("alpha_threshold", name)) {
            return 0xA19A1E21;
        } else {
            return inherit::EnumParameterID(name);
        }
    }

    void SetParameterOpa(int id, int Value) override {
        if(id == 0xA19A1E21) {
            //	glEnable(GL_ALPHA_TEST);
            GL::glAlphaFunc(GL_GREATER, Value / 255.f);
        } else {
            return inherit::SetParameterOpa(id, Value);
        }
    }

    void Apply() override {
        inherit::Apply();
        glEnable(GL_ALPHA_TEST);
    }

    void onFinish() override { glDisable(GL_ALPHA_TEST); }
};

// The opacity always goes through the shader. The constant colour of blending (glBlendColor) must not be used: on the GPU of a Pixel 6 (Mali)
// what was mixed by it did not show at all.
class tTVPOGLRenderMethod_AdjustGamma : public tTVPOGLRenderMethod_Script {
    typedef tTVPOGLRenderMethod_Script inherit;
    int EnumParameterID(const char *name) override {
        if(!strcmp(name, "gammaAdjustData")) {
            return 0x3a33aad6;
        }
        return inherit::EnumParameterID(name);
    }
    void SetParameterPtr(int id, const void *v) override {
        if(id == 0x3a33aad6) {
            const tTVPGLGammaAdjustData &data =
                *(const tTVPGLGammaAdjustData *)v;
            static int id_gamma = EnumParameterID("u_gamma"),
                       id_floor = EnumParameterID("u_floor"),
                       id_amp = EnumParameterID("u_amp");
            krkr::gl::UseProgram(program);
            glUniform3f(id_gamma, 1.0f / data.RGamma, 1.0f / data.GGamma,
                        1.0f / data.BGamma);
            glUniform3f(id_floor, data.RFloor / 255.0f, data.GFloor / 255.0f,
                        data.BFloor / 255.0f);
            glUniform3f(id_amp, (data.RCeil - data.RFloor) / 255.0f,
                        (data.GCeil - data.GFloor) / 255.0f,
                        (data.BCeil - data.BFloor) / 255.0f);
        } else {
            inherit::SetParameterPtr(id, v);
        }
    }
};

class tTVPOGLRenderMethod_UnivTrans : public tTVPOGLRenderMethod_Script {
    typedef tTVPOGLRenderMethod_Script inherit;
    int u_phase, u_vague;
    int EnumParameterID(const char *name) override {
        int ret = inherit::EnumParameterID(name);
        if(!strcmp(name, "phase")) {
            u_phase = ret;
        } else if(!strcmp(name, "vague")) {
            u_vague = ret;
        }
        return ret;
    }
    int m_vague;
    void SetParameterInt(int id, int Value) override {
        krkr::gl::UseProgram(program);
        if(id == u_vague) {
            m_vague = Value;
            glUniform1f(id, Value / 255.f);
        } else if(id == u_phase) {
            Value -= m_vague;
            glUniform1f(id, Value / 255.f);
        } else {
            return inherit::SetParameterInt(id, Value);
        }
    }
};

class tTVPOGLRenderMethod_BoxBlur : public tTVPOGLRenderMethod_Script {
    typedef tTVPOGLRenderMethod_Script inherit;
    enum eArea {
        eAreaLeft = 1,
        eAreaTop,
        eAreaRight,
        eAreaBottom,
    };
    tTVPRect area;
    int EnumParameterID(const char *name) override {
        if(!strcmp(name, "area_left")) {
            return eAreaLeft;
        } else if(!strcmp(name, "area_top")) {
            return eAreaTop;
        } else if(!strcmp(name, "area_right")) {
            return eAreaRight;
        } else if(!strcmp(name, "area_bottom")) {
            return eAreaBottom;
        }
        return inherit::EnumParameterID(name);
        ;
    }

    void SetParameterInt(int id, int Value) override {
        switch(id) {
            case eAreaLeft:
                area.left = Value;
                break;
            case eAreaTop:
                area.top = Value;
                break;
            case eAreaRight:
                area.right = Value;
                break;
            case eAreaBottom:
                area.bottom = Value;
                break;
        }
    }

    void ApplyTexture(unsigned int i, const GLVertexInfo &info) override {
        if(i == 0) {
            static GLint u_pos = glGetUniformLocation(program, "u_sample");
            float w, h;
            info.tex[0].GetScale(w, h);
            w *= info.tex[0].GetInternalWidth();
            h *= info.tex[0].GetInternalHeight();
            float pos[8 * 2];
            float l = area.left / w, t = area.top / h, r = area.right / w,
                  b = area.bottom / h;
            pos[0] = l;
            pos[1] = t;
            pos[2] = 0;
            pos[3] = t;
            pos[4] = r;
            pos[5] = t;
            pos[6] = l;
            pos[7] = 0;
            pos[8] = r;
            pos[9] = 0;
            pos[10] = l;
            pos[11] = b;
            pos[12] = 0;
            pos[13] = b;
            pos[14] = r;
            pos[15] = b;
            glUniform2fv(u_pos, 8, pos);
        }
        inherit::ApplyTexture(i, info);
    }
};

bool tTVPOGLTexture2D::RestoreNormalSize() {
    _ResolveClear(texture);
    tjs_uint w = internalW / _scaleW, h = internalH / _scaleH;
    if(w < GetMaxTextureWidth() && h < GetMaxTextureHeight()) {
        GLuint newtex;
        glGenTextures(1, &newtex);
        krkr::gl::BindTexture2D(newtex);
        tjs_int intw = texture_size(w), inth = texture_size(h);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, intw, inth, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        GLfloat minx = -1, maxx = 1, miny = -1, maxy = 1;
        static const GLfloat vertices[12] = { minx, miny, maxx,
                                              miny, minx, maxy,

                                              maxx, miny, minx,
                                              maxy, maxx, maxy };
        static tTVPOGLRenderMethod *method =
            (tTVPOGLRenderMethod *)TVPGetRenderManager()->GetRenderMethod(
                "Copy");
        method->Apply();
        TVPSetRenderTarget(newtex);
        glViewport(0, 0, w, h);
        int VA_flag = 1 << method->GetPosAttr();
        for(unsigned int i = 0; i < 1; ++i) {
            VA_flag |= 1 << method->GetTexCoordAttr(i);
        }
        krkr::gl::EnableVertexAttribs(VA_flag);
        glVertexAttribPointer(method->GetPosAttr(), 2, GL_FLOAT, GL_FALSE, 0,
                              vertices);

        GLVertexInfo vtx;
        ApplyVertex(vtx, tTVPRect(0, 0, w, h));
        krkr::gl::BindTexture2D(texture);
        glVertexAttribPointer(method->GetTexCoordAttr(0), 2, GL_FLOAT, GL_FALSE,
                              0, &vtx.vtx.front());
        ++TVPDrawCalls;
        glDrawArrays(GL_TRIANGLES, 0, 6);
        CHECK_GL_ERROR_DEBUG();

        _totalVMemSize -= internalW * internalH * getPixelSize();
        _DeleteTexture(texture);

        texture = newtex;
        Recyclable = false;
        internalW = intw;
        internalH = inth;
        _totalVMemSize += internalW * internalH * getPixelSize();
        _scaleW = _scaleH = 1;
        return true;
    } else {
        TVPShowSimpleMessageBox(
            ttstr(TJS_W("Too large texture is not accessable by GPU.")),
            TJS_W("Please use software renderer"));
        return false;
    }
}

const void *tTVPOGLTexture2D::GetScanLineForRead(tjs_uint l) {
    PixelDataCounter = 5;
    if(_scaleW == 1.f && _scaleH == 1.f) {
        if(!PixelData) {
            PixelData = new unsigned char[internalW * internalH * 4];
#ifdef _MSC_VER
            if(GL::glGetTextureImage) {
                GL::glGetTextureImage(texture, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                                      internalH * internalW * 4, PixelData);
                return &PixelData[l * internalW * 4];
            }
#endif
            TVPSetRenderTarget(texture);
            glViewport(0, 0, internalW, internalH);
            glPixelStorei(GL_PACK_ALIGNMENT,
                          4); // always dword aligned
            glReadPixels(0, 0, internalW, internalH, GL_RGBA, GL_UNSIGNED_BYTE,
                         PixelData);
        }
        return &PixelData[l * internalW * 4];
    } else {
        if(!PixelData) {
            if(RestoreNormalSize())
                return GetScanLineForRead(l); // route of 1:1 size
            return nullptr;
        }
        tjs_int w = internalW / _scaleW;
        return &PixelData[l * w * 4];
    }
}

#ifdef TEST_SHADER_ENABLED
#include "RenderManager_ogl_test.hpp"
#else
#define TEST_SHADER(...)
#define TEST_SHADER_IGNORE_ALPHA(...)
#endif

void TVPSetPostUpdateEvent(void (*f)());
static iTVPTexture2D *(*_CreateStaticTexture2D)(const void *dib, tjs_uint tw,
                                                tjs_uint th, tjs_int pitch,
                                                TVPTextureFormat::e fmt,
                                                bool isOpaque);
static iTVPTexture2D *(*_CreateMutableTexture2D)(const void *pixel, int pitch,
                                                 unsigned int w, unsigned int h,
                                                 TVPTextureFormat::e format);
static const char *_glExtensions = nullptr;
// static bool _duplicateTargetTexture = true;
class TVPRenderManager_OpenGL : public iTVPRenderManager {
protected:
    const char *const common_shader_framebuffer_fetch_prefix = FramebufferFetchPrefix;

    // A script that reads the target as its last texture, at the place that it draws to: where the graphics card can tell what lies there, nothing has to be
    // copied for it. Each copy took two passes more. nullptr: not here, or the script reads it in another way.
    tTVPOGLRenderMethod_Script *FetchingMethod(std::string script, int nTex) {
        if(!GL_CHECK_shader_framebuffer_fetch || !PERF_SWITCH("fetch", 1) || nTex < 1) return nullptr;
        const std::string last = std::to_string(nTex - 1), read = "texture2D(tex" + last + ", v_texCoord" + last + ")";
        const size_t at = script.find(read);
        if(at == std::string::npos) return nullptr;
        script.replace(at, read.size(), "TVPBelow()");
        if(script.find("tex" + last) != std::string::npos || script.find("v_texCoord" + last) != std::string::npos) return nullptr;
        // It may come with less precision than a texture; these are the 8 bits again.
        script = "vec4 TVPBelow() { return floor(gl_LastFragColor * 255.0 + 0.5) / 255.0; }\n" + script;
        auto *method = new tTVPOGLRenderMethod_Script();
        try {
            method->init(script, nTex - 1, common_shader_framebuffer_fetch_prefix);
        } catch(eTJSError &e) {
            spdlog::warn("a blend cannot read the target by itself: {}", e.GetMessage().AsStdString());
            delete method;
            return nullptr;
        }
        method->SetFetchTarget();
        return method;
    }
    tTVPOGLRenderMethod_Script *
    GetRenderMethodFromScript(const char *script, int nTex,
                              unsigned int flags) override {
        if(auto *method = flags & RENDER_METHOD_FLAG_TARGET_AS_INPUT ? FetchingMethod(script, nTex) : nullptr) return method;
        tTVPOGLRenderMethod_Script *method = new tTVPOGLRenderMethod_Script();
        method->init(script, nTex);
        if(flags & RENDER_METHOD_FLAG_TARGET_AS_INPUT) {
            method->SetTargetAsSrc();
        }
        return method;
    }

    template <typename T>
    T *CompileAndRegScript(const char *name, const std::string &script,
                           int nTex, const char *prefix = nullptr) {
        T *method = new T();
        method->init(script, nTex, prefix);
        // the only prefix in use enables gl_LastFragColor
        if(prefix)
            method->SetFetchTarget();
        RegisterRenderMethod(name, method);
        return method;
    }


    const std::string ScriptCommonPrefix =
        "void main() {\n"
        "    vec4 s = texture2D(tex0, v_texCoord0);\n";
    const std::string ScriptCommonBltPrefix =
        ScriptCommonPrefix + "    vec4 d = texture2D(tex1, v_texCoord1);\n";
    const std::string ScriptCommonFBFBltPrefix =
        ScriptCommonPrefix + "    vec4 d = gl_LastFragColor;\n";

    template <typename T = tTVPOGLRenderMethod_Script>
    T *CompileAndRegRegularBlendMethod(const char *name,
                                       const std::string &prefix,
                                       const std::string &code) {
        if(GL_CHECK_shader_framebuffer_fetch) {
            return CompileAndRegScript<T>(
                name, prefix + ScriptCommonFBFBltPrefix + code, 1,
                common_shader_framebuffer_fetch_prefix);
        } else {
            T *method = CompileAndRegScript<T>(
                name, prefix + ScriptCommonBltPrefix + code, 2);
            method->SetTargetAsSrc();
            return method;
        }
    }

#ifdef WIN32
    static bool glew_dynamic_binding() {
        const char *gl_extensions = (const char *)glGetString(GL_EXTENSIONS);
        // If the current opengl driver doesn't have framebuffers
        // methods, check if an extension exists
        if(glGenFramebuffers == nullptr) {
            TVPConsoleLog("OpenGL: glGenFramebuffers is nullptr, try to detect "
                          "an extension");
            if(strstr(gl_extensions, "ARB_framebuffer_object")) {
                TVPConsoleLog("OpenGL: ARB_framebuffer_object is supported");

                glIsRenderbuffer = (PFNGLISRENDERBUFFERPROC)wglGetProcAddress(
                    "glIsRenderbuffer");
                glBindRenderbuffer =
                    (PFNGLBINDRENDERBUFFERPROC)wglGetProcAddress(
                        "glBindRenderbuffer");
                glDeleteRenderbuffers =
                    (PFNGLDELETERENDERBUFFERSPROC)wglGetProcAddress(
                        "glDeleteRenderbuffers");
                glGenRenderbuffers =
                    (PFNGLGENRENDERBUFFERSPROC)wglGetProcAddress(
                        "glGenRenderbuffers");
                glRenderbufferStorage =
                    (PFNGLRENDERBUFFERSTORAGEPROC)wglGetProcAddress(
                        "glRenderbufferStorage");
                glGetRenderbufferParameteriv =
                    (PFNGLGETRENDERBUFFERPARAMETERIVPROC)wglGetProcAddress(
                        "glGetRenderbufferParameteriv");
                glIsFramebuffer = (PFNGLISFRAMEBUFFERPROC)wglGetProcAddress(
                    "glIsFramebuffer");
                glBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)wglGetProcAddress(
                    "glBindFramebuffer");
                glDeleteFramebuffers =
                    (PFNGLDELETEFRAMEBUFFERSPROC)wglGetProcAddress(
                        "glDeleteFramebuffers");
                glGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)wglGetProcAddress(
                    "glGenFramebuffers");
                glCheckFramebufferStatus =
                    (PFNGLCHECKFRAMEBUFFERSTATUSPROC)wglGetProcAddress(
                        "glCheckFramebufferStatus");
                glFramebufferTexture1D =
                    (PFNGLFRAMEBUFFERTEXTURE1DPROC)wglGetProcAddress(
                        "glFramebufferTexture1D");
                glFramebufferTexture2D =
                    (PFNGLFRAMEBUFFERTEXTURE2DPROC)wglGetProcAddress(
                        "glFramebufferTexture2D");
                glFramebufferTexture3D =
                    (PFNGLFRAMEBUFFERTEXTURE3DPROC)wglGetProcAddress(
                        "glFramebufferTexture3D");
                glFramebufferRenderbuffer =
                    (PFNGLFRAMEBUFFERRENDERBUFFERPROC)wglGetProcAddress(
                        "glFramebufferRenderbuffer");
                glGetFramebufferAttachmentParameteriv =
                    (PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC)
                        wglGetProcAddress(
                            "glGetFramebufferAttachmentParameteriv");
                glGenerateMipmap = (PFNGLGENERATEMIPMAPPROC)wglGetProcAddress(
                    "glGenerateMipmap");
            } else if(strstr(gl_extensions, "EXT_framebuffer_object")) {
                TVPConsoleLog("OpenGL: EXT_framebuffer_object is supported");
                glIsRenderbuffer = (PFNGLISRENDERBUFFERPROC)wglGetProcAddress(
                    "glIsRenderbufferEXT");
                glBindRenderbuffer =
                    (PFNGLBINDRENDERBUFFERPROC)wglGetProcAddress(
                        "glBindRenderbufferEXT");
                glDeleteRenderbuffers =
                    (PFNGLDELETERENDERBUFFERSPROC)wglGetProcAddress(
                        "glDeleteRenderbuffersEXT");
                glGenRenderbuffers =
                    (PFNGLGENRENDERBUFFERSPROC)wglGetProcAddress(
                        "glGenRenderbuffersEXT");
                glRenderbufferStorage =
                    (PFNGLRENDERBUFFERSTORAGEPROC)wglGetProcAddress(
                        "glRenderbufferStorageEXT");
                glGetRenderbufferParameteriv =
                    (PFNGLGETRENDERBUFFERPARAMETERIVPROC)wglGetProcAddress(
                        "glGetRenderbufferParameterivEXT");
                glIsFramebuffer = (PFNGLISFRAMEBUFFERPROC)wglGetProcAddress(
                    "glIsFramebufferEXT");
                glBindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)wglGetProcAddress(
                    "glBindFramebufferEXT");
                glDeleteFramebuffers =
                    (PFNGLDELETEFRAMEBUFFERSPROC)wglGetProcAddress(
                        "glDeleteFramebuffersEXT");
                glGenFramebuffers = (PFNGLGENFRAMEBUFFERSPROC)wglGetProcAddress(
                    "glGenFramebuffersEXT");
                glCheckFramebufferStatus =
                    (PFNGLCHECKFRAMEBUFFERSTATUSPROC)wglGetProcAddress(
                        "glCheckFramebufferStatusEXT");
                glFramebufferTexture1D =
                    (PFNGLFRAMEBUFFERTEXTURE1DPROC)wglGetProcAddress(
                        "glFramebufferTexture1DEXT");
                glFramebufferTexture2D =
                    (PFNGLFRAMEBUFFERTEXTURE2DPROC)wglGetProcAddress(
                        "glFramebufferTexture2DEXT");
                glFramebufferTexture3D =
                    (PFNGLFRAMEBUFFERTEXTURE3DPROC)wglGetProcAddress(
                        "glFramebufferTexture3DEXT");
                glFramebufferRenderbuffer =
                    (PFNGLFRAMEBUFFERRENDERBUFFERPROC)wglGetProcAddress(
                        "glFramebufferRenderbufferEXT");
                glGetFramebufferAttachmentParameteriv =
                    (PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC)
                        wglGetProcAddress("glGetFramebufferAttachment"
                                          "ParameterivEXT");
                glGenerateMipmap = (PFNGLGENERATEMIPMAPPROC)wglGetProcAddress(
                    "glGenerateMipmapEXT");
            } else {
                TVPConsoleLog("OpenGL: No framebuffers extension is supported");
                TVPConsoleLog("OpenGL: Any call to Fbo will crash!");
                return false;
            }
        }
        return true;
    }
#endif

    static iTVPTexture2D *CreateStaticTexture2D(const void *dib, tjs_uint tw,
                                                tjs_uint th, tjs_int pitch,
                                                TVPTextureFormat::e fmt,
                                                tjs_uint dstw, tjs_uint dsth,
                                                bool isOpaque) {
        const tjs_uint8 *pixel = (const tjs_uint8 *)dib;
        tjs_uint8 *tmp = nullptr;
        tjs_uint w = tw, h = th;
        float sw = 1.f, sh = 1.f;
        if(dstw != tw || dsth != th) {
            tjs_uint dpitch;
            tmp = (fmt == TVPTextureFormat::RGBA ? TVPShrink : TVPShrink_8)(
                &dpitch, pixel, pitch, tw, th, dstw, dsth);
            pixel = tmp;
            h = dsth;
            w = dstw;
            pitch = dpitch;
            sw = (float)(dstw - (tw & 1)) / tw;
            sh = (float)(dsth - (th & 1)) / th;
            if(!isOpaque) {
                isOpaque = TVPCheckOpaqueRGBA(pixel, dpitch, w, h);
            }
        }
        if(fmt == TVPTextureFormat::RGBA && isOpaque) {
            int dpitch = (w * 3 + 7) & ~7;
            tjs_uint8 *rgb = new tjs_uint8[dpitch * h + 16];
            tjs_uint8 *dst = (tjs_uint8 *)(((intptr_t)rgb + 7) & ~7);
            const tjs_uint8 *src = (const tjs_uint8 *)pixel;
            pixel = dst;
            for(int y = 0; y < h; ++y) {
                TVPConvert32BitTo24Bit(dst, src, pitch);
                src += pitch;
                dst += dpitch;
            }
            if(tmp)
                delete[] tmp;
            tmp = rgb;
            fmt = TVPTextureFormat::RGB;
            pitch = dpitch;
        }
        tTVPOGLTexture2D_static *ret = new tTVPOGLTexture2D_static(
            pixel, pitch, w, h, fmt, tw, th, sw, sh);
        if(tmp)
            delete[] tmp;
        return ret;
    }

    static iTVPTexture2D *CreateStaticTexture2D_normal(const void *dib,
                                                       tjs_uint w, tjs_uint h,
                                                       tjs_int pitch,
                                                       TVPTextureFormat::e fmt,
                                                       bool isOpaque) {
        int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
        int tw = (w + n - 1) / n;
        n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
        int th = (h + n - 1) / n;
        return CreateStaticTexture2D(dib, w, h, pitch, fmt, tw, th, isOpaque);
    }

    static iTVPTexture2D *CreateStaticTexture2D_solid(const void *dib,
                                                      tjs_uint w, tjs_uint h,
                                                      tjs_int pitch,
                                                      TVPTextureFormat::e fmt) {
        if(TVPCheckSolidPixel((const tjs_uint8 *)dib, pitch, w, h)) {
            tTVPOGLTexture2D_static *ret = new tTVPOGLTexture2D_static(
                dib, 4, 1, 1, fmt, w, h, 1.0f / w, 1.0f / h, GL_NEAREST);
            return ret;
        }
        return nullptr;
    }

    static iTVPTexture2D *CreateStaticTexture2D_half(const void *dib,
                                                     tjs_uint w, tjs_uint h,
                                                     tjs_int pitch,
                                                     TVPTextureFormat::e fmt,
                                                     bool isOpaque) {
        iTVPTexture2D *ret = CreateStaticTexture2D_solid(dib, w, h, pitch, fmt);
        if(ret)
            return ret;
        int tw = w, th = h;
        if(w > GetMaxTextureWidth()) {
            int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
            tw = (w + n - 1) / n;
        } else if(w > 64) {
            tw = (w + 1) / 2;
        }
        if(h > GetMaxTextureHeight()) {
            int n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
            th = (h + n - 1) / n;
        } else if(h > 64) {
            th = (h + 1) / 2;
        }
        return CreateStaticTexture2D(dib, w, h, pitch, fmt, tw, th, isOpaque);
    }

    static iTVPTexture2D *CreateStaticTexture2D_ETC2(const void *dib,
                                                     tjs_uint w, tjs_uint h,
                                                     tjs_int pitch,
                                                     TVPTextureFormat::e fmt,
                                                     bool isOpaque) {
        iTVPTexture2D *ret = CreateStaticTexture2D_solid(dib, w, h, pitch, fmt);
        if(ret)
            return ret;
        if(w > GetMaxTextureWidth() || h > GetMaxTextureHeight()) {
            int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
            int tw = (w + n - 1) / n;
            n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
            int th = (h + n - 1) / n;
            return CreateStaticTexture2D(dib, w, h, pitch, fmt, tw, th,
                                         isOpaque);
        }
        if(w * h < 16 * 16) {
            return CreateStaticTexture2D(dib, w, h, pitch, fmt, w, h, isOpaque);
        }
        if(!isOpaque) {
            isOpaque = TVPCheckOpaqueRGBA((const tjs_uint8 *)dib, pitch, w, h);
        }
        uint8_t *pixel = nullptr;
        int tw, th;
        size_t pvrsize;
        GLenum texfmt;
        tw = (w + 3) & ~3;
        th = (h + 3) & ~3;
        if(isOpaque) {
            pixel =
                (uint8_t *)ETCPacker::convert(dib, w, h, pitch, true, pvrsize);
            texfmt = GL_COMPRESSED_RGB8_ETC2;
        } else {
            pixel = (uint8_t *)ETCPacker::convertWithAlpha(dib, w, h, pitch,
                                                           pvrsize);
            texfmt = GL_COMPRESSED_RGBA8_ETC2_EAC;
        }

        ret = new tTVPOGLTexture2D_static(pixel, pvrsize, texfmt, w, h, tw, th,
                                          1, 1);
        if(pixel)
            delete[] pixel;
        return ret;
    }

    static iTVPTexture2D *CreateStaticTexture2D_PVRTC(const void *dib,
                                                      tjs_uint w, tjs_uint h,
                                                      tjs_int pitch,
                                                      TVPTextureFormat::e fmt,
                                                      bool isOpaque) {
        iTVPTexture2D *ret = CreateStaticTexture2D_solid(dib, w, h, pitch, fmt);
        if(ret)
            return ret;
        if(w > GetMaxTextureWidth() || h > GetMaxTextureHeight()) {
            int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
            int tw = (w + n - 1) / n;
            n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
            int th = (h + n - 1) / n;
            return CreateStaticTexture2D(dib, w, h, pitch, fmt, tw, th,
                                         isOpaque);
        }
        if(w * h < 16 * 16) {
            return CreateStaticTexture2D(dib, w, h, pitch, fmt, w, h, isOpaque);
        }

        // 4bpp / 4x4 -> 64bit, ratio = 1/8
        // square only
        tjs_uint totalPixel = w * h;
        // this format does need powers of two
        tjs_uint pw = 16, ph = 16;
        while(pw < w)
            pw <<= 1;
        while(ph < h)
            ph <<= 1;
        tjs_uint texsize = std::max(pw, ph);
        tjs_uint pvrPixels = texsize * texsize;
        if(totalPixel / 8 >= pvrPixels) {
            return CreateStaticTexture2D(dib, w, h, pitch, fmt, w, h, isOpaque);
        }
        tjs_uint pvrSize = pvrPixels / 2;
        tjs_uint32 *inBuf =
            (tjs_uint32 *)TJSAlignedAlloc(pvrPixels * sizeof(tjs_uint32), 4);
        tjs_uint8 *outBuf = (tjs_uint8 *)TJSAlignedAlloc(pvrSize, 4);

        const tjs_uint8 *src = (const tjs_uint8 *)dib;
        tjs_uint8 *dst = (tjs_uint8 *)inBuf;
        tjs_uint dpitch = pw * 4;
        for(tjs_uint y = 0; y < h; ++y) {
            memcpy(dst, src, w * 4);
            src += pitch;
            dst += dpitch;
        }
        if(w < pw) {
            dst = (tjs_uint8 *)inBuf;
            dst += w * 4;
            tjs_uint remain = (pw - w) * 4;
            for(tjs_uint y = 0; y < h; ++y) {
                memset(dst, 0xFF, remain);
                dst += dpitch;
            }
        }
        if(h < ph) {
            dst = (tjs_uint8 *)inBuf;
            memset(dst + dpitch * h, 0xFF, dpitch * (ph - h));
        }

        PvrTcEncoder::EncodeRgba4Bpp(inBuf, outBuf, texsize, texsize, isOpaque);
        TJSAlignedDealloc(inBuf);
        ret = new tTVPOGLTexture2D_static(
            outBuf, pvrSize,
            isOpaque ? GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG
                     : GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG,
            w, h, texsize, texsize, 1, 1);
        TJSAlignedDealloc(outBuf);
        return ret;
    }

    static iTVPTexture2D *CreateStaticTexture2D(tTVPBitmap *bmp) {
        tjs_uint w = bmp->GetWidth(), h = bmp->GetHeight();
        if(w > GetMaxTextureWidth()) {
            if(w > GetMaxTextureWidth() * 2 && GL_CHECK_unpack_subimage) {
                return new tTVPOGLTexture2D_split(bmp);
            }
        } else if(h > GetMaxTextureHeight() * 2) {
            return new tTVPOGLTexture2D_split(bmp);
        }
        return _CreateStaticTexture2D(
            bmp->GetBits(), bmp->GetWidth(), bmp->GetHeight(), bmp->GetPitch(),
            bmp->Is32bit() ? TVPTextureFormat::RGBA : TVPTextureFormat::Gray,
            bmp->IsOpaque);
    }

    static iTVPTexture2D *CreateMutableTexture2D(const void *pixel, int pitch,
                                                 unsigned int w, unsigned int h,
                                                 float sw, float sh,
                                                 TVPTextureFormat::e fmt) {
        return new tTVPOGLTexture2D_mutatble(pixel, pitch, w, h, fmt, sw, sh);
    }

    static iTVPTexture2D *
    CreateMutableTexture2D_normal(const void *pixel, int pitch, unsigned int w,
                                  unsigned int h, TVPTextureFormat::e fmt) {
        float sw = 1.f, sh = 1.f;

        if(!pixel) {
            if(w > GetMaxTextureWidth()) {
                int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
                sw = 1.0f / n;
            }
            if(h > GetMaxTextureHeight()) {
                int n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
                sh = 1.0f / n;
            }
        }

        return CreateMutableTexture2D(pixel, pitch, w, h, sw, sh, fmt);
    }

    static iTVPTexture2D *CreateMutableTexture2D_half(const void *pixel,
                                                      int pitch, unsigned int w,
                                                      unsigned int h,
                                                      TVPTextureFormat::e fmt) {
        float sw = 1.f, sh = 1.f;
        if(!pixel) {
            if(w > GetMaxTextureWidth()) {
                int n = (w + GetMaxTextureWidth() - 1) / GetMaxTextureWidth();
                sw = 1.0f / n;
            } else if(w > 64) {
                sw = 0.5f;
            }
            if(h > GetMaxTextureHeight()) {
                int n = (h + GetMaxTextureHeight() - 1) / GetMaxTextureHeight();
                sh = 1.0f / n;
            } else if(h > 64) {
                sh = 0.5f;
            }
        }

        return CreateMutableTexture2D(pixel, pitch, w, h, sw, sh, fmt);
    }

    void InitGL() {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &_screenFrameBuffer);
        TVPInitTextureFormatList();

        _CreateStaticTexture2D = CreateStaticTexture2D_normal;
        _CreateMutableTexture2D = CreateMutableTexture2D_normal;
        std::string compTexMethod =
            IndividualConfigManager::GetInstance()->GetValue<std::string>(
                "ogl_compress_tex", "none");
        if(compTexMethod == "half") {
            _CreateStaticTexture2D = CreateStaticTexture2D_half;
            //	_CreateMutableTexture2D = CreateMutableTexture2D_half;
        } else if(compTexMethod == "etc2") {
            if(TVPIsSupportTextureFormat(GL_COMPRESSED_RGB8_ETC2)) {
                _CreateStaticTexture2D = CreateStaticTexture2D_ETC2;
            }
        } else if(compTexMethod == "pvrtc") {
            if(TVPIsSupportTextureFormat(GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG)) {
                _CreateStaticTexture2D = CreateStaticTexture2D_PVRTC;
            }
        }
        GLint maxTextSize;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextSize);
        TVPMaxTextureSize = maxTextSize;
        maxTextSize = IndividualConfigManager::GetInstance()->GetValue<int>(
            "ogl_max_texsize", 0);
        if(maxTextSize > 0 &&
           (maxTextSize < TVPMaxTextureSize || TVPMaxTextureSize < 1024)) {
            TVPMaxTextureSize = maxTextSize; // override by user config
        }
        GLint _maxTextureUnits;
        glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &_maxTextureUnits);

        TVPInitGLExtensionInfo();
        TVPInitGLExtensionFunc();

        GLuint testFBO = 0;
        glGenFramebuffers(1, &testFBO);
        glGenRenderbuffers(1, &_stencil_FBO);
        if(testFBO) {
            glDeleteFramebuffers(1, &testFBO);
        } else {
            TVPConsoleLog("Fail to create FBO");
            const char *reason = nullptr;
            GLenum errcode = glCheckFramebufferStatus(GL_FRAMEBUFFER);
#define SATATUE_CASE(x)                                                        \
    case x:                                                                    \
        reason = #x;                                                           \
        break;
            switch(errcode) {
                SATATUE_CASE(GL_FRAMEBUFFER_COMPLETE);
                SATATUE_CASE(GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT);
                SATATUE_CASE(GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
                SATATUE_CASE(GL_FRAMEBUFFER_UNSUPPORTED);
                default: {
                    char tmp[16];
                    sprintf(tmp, "0x%X", errcode);
                    TVPConsoleLog(
                        (std::string("glCheckFramebufferStatus = ") + tmp)
                            .c_str());
                } break;
            }
            if(reason) {
                TVPConsoleLog(
                    (std::string("glCheckFramebufferStatus = ") + reason)
                        .c_str());
            }
        }
        // 		if (TVPCheckGLExtension(GL_CHECK_ETC1_texture)) {
        // 			_glCompressedTexFormat = GL_ETC1_RGB8_OES;
        // 		}
        // glDisable(GL_DEPTH_TEST);
        // glDisable(GL_SCISSOR_TEST);

        //		_duplicateTargetTexture =
        // IndividualConfigManager::GetInstance()->GetValueBool("ogl_dup_target",
        // true);

        // Renderer recreated callback.
        // On Android, this rebuilds all shaders after GL context loss.
        krkr::gl::OnRendererRecreated([this]() {
            tTVPOGLRenderMethod_Script::ClearCache();
            for(auto it : AllMethods) {
                tTVPOGLRenderMethod *method =
                    static_cast<tTVPOGLRenderMethod *>(it.second);
                method->Rebuild();
            }
        });
        TVPSetPostUpdateEvent(_RestoreGLStatues);
    }

    tjs_uint _drawCount;

public:
    TVPRenderManager_OpenGL() : tempTexture(nullptr), _drawCount(0) {
        InitGL();
#ifdef TEST_SHADER_ENABLED
        TVPInitTVPGL();
#endif

        const std::string opacityPrefix("uniform float opacity;\n");
        const std::string alpha_thresholdPrefix(
            "uniform float alpha_threshold;\n");
        const std::string colorPrefix("uniform vec4 color;\n");
        const std::string copyShader(
            "void main(){\n"
            "    gl_FragColor = texture2D(tex0, v_texCoord0);"
            "}");
        CompileRenderMethod("Copy", copyShader.c_str(), 1);

        // ---------- ApplyColorMap ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ApplyColorMap",
            opacityPrefix + colorPrefix + ScriptCommonPrefix +
                "    gl_FragColor = vec4(color.rgb, s.r * opacity);\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        TEST_SHADER(ApplyColorMap,
                    TVPApplyColorMap_HDA_o(testdest, testrule, 256 * 256,
                                           TEST_SHADER_COLOR, TEST_SHADER_OPA),
                    src_tex[0].first = texdata[2]);

        CompileAndRegRegularBlendMethod(
            "ApplyColorMap_d", opacityPrefix + colorPrefix,
            "    s.r *= opacity;\n"
            "    d.a = s.r + d.a - s.r * d.a;\n"
            "    d.rgb = mix(d.rgb, color.rgb, s.r / (d.a + "
            "0.0001));\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER(ApplyColorMap_d,
                    TVPApplyColorMap_do(testdest, testrule, 256 * 256,
                                        TEST_SHADER_COLOR, TEST_SHADER_OPA),
                    src_tex[0].first = texdata[2]);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ApplyColorMap_a",
            opacityPrefix + colorPrefix + ScriptCommonPrefix +
                "    s.a = s.r * opacity;\n"
                "    s.rgb = color.rgb;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(ApplyColorMap_a,
                    TVPApplyColorMap_ao(testdest, testrule, 256 * 256,
                                        TEST_SHADER_COLOR, TEST_SHADER_OPA),
                    src_tex[0].first = texdata[2]);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "RemoveOpacity",
            opacityPrefix + colorPrefix + ScriptCommonPrefix +
                "    s.a = s.r * opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ZERO,
                                   GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(
            RemoveOpacity,
            TVPRemoveOpacity_o(testdest, testrule, 256 * 256, TEST_SHADER_OPA),
            src_tex[0].first = texdata[2]);

        // ---------- Fill ----------
        std::string fillColorShader(colorPrefix +
                                    "void main(){\n"
                                    "    gl_FragColor = color;"
                                    "}");
        CompileAndRegScript<tTVPOGLRenderMethod_FillARGB>("FillARGB",
                                                          fillColorShader, 0);
        TEST_SHADER(FillARGB,
                    TVPFillARGB(testdest, 256 * 256, TEST_SHADER_COLOR));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>("FillColor",
                                                        fillColorShader, 0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ZERO, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER(FillColor,
                    TVPFillColor(testdest, 256 * 256, TEST_SHADER_COLOR));
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "FillMask",
            opacityPrefix +
                "void main(){gl_FragColor = vec4(0.0, 0.0, 0.0, opacity);}",
            0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ONE,
                                   GL_ZERO);
        TEST_SHADER(FillMask,
                    TVPFillMask(testdest, 256 * 256, TEST_SHADER_OPA));

        // ---------- ConstColorAlphaBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ConstColorAlphaBlend",
            opacityPrefix + colorPrefix +
                "void main(){gl_FragColor = vec4(color.rgb, opacity);}",
            0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER(ConstColorAlphaBlend,
                    TVPConstColorAlphaBlend(testdest, 256 * 256,
                                            TEST_SHADER_COLOR,
                                            TEST_SHADER_OPA));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ConstColorAlphaBlend_a",
            opacityPrefix + colorPrefix +
                "void main(){gl_FragColor = vec4(color.rgb, opacity);}",
            0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(ConstColorAlphaBlend_a,
                    TVPConstColorAlphaBlend_a(testdest, 256 * 256,
                                              TEST_SHADER_COLOR,
                                              TEST_SHADER_OPA));

        const char *shader_ConstColorAlphaBlend_d =
            "    d.a = opacity + d.a - opacity * d.a;\n"
            "    d.rgb = mix(d.rgb, color.rgb, opacity / (d.a + "
            "0.0001));\n"
            "    gl_FragColor = d;\n"
            "}";
        if(GL_CHECK_shader_framebuffer_fetch) {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "ConstColorAlphaBlend_d",
                opacityPrefix + colorPrefix +
                    "void main(){\n"
                    "    vec4 d = gl_LastFragColor;\n" +
                    shader_ConstColorAlphaBlend_d,
                0, common_shader_framebuffer_fetch_prefix);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "ConstColorAlphaBlend_d",
                opacityPrefix + colorPrefix +
                    "void main(){\n"
                    "    vec4 d = texture2D(tex0, v_texCoord0);\n" +
                    shader_ConstColorAlphaBlend_d,
                1)
                ->SetTargetAsSrc();
        }
        TEST_SHADER(
            ConstColorAlphaBlend_d, memcpy(testdest, testred, 256 * 256 * 4),
            texdest->Update(testred, TVPTextureFormat::RGBA, 256 * 4,
                            tTVPRect(0, 0, 256, 256)),
            TVPConstColorAlphaBlend_d(testdest, 256 * 256, TEST_SHADER_COLOR,
                                      TEST_SHADER_OPA));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "RemoveConstOpacity",
            opacityPrefix +
                "void main(){\n"
                "    gl_FragColor = vec4(0,0,0,opacity);\n"
                "}",
            0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ZERO,
                                   GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(
            RemoveConstOpacity,
            TVPRemoveConstOpacity(testdest, 256 * 256, TEST_SHADER_OPA));

        // ---------- Copy ----------
        CompileRenderMethod("CopyOpaqueImage",
                            "void main(){\n"
                            "    vec4 s = texture2D(tex0, v_texCoord0);\n"
                            "    s.a = 1.0;\n"
                            "    gl_FragColor = s;\n"
                            "}",
                            1);
        TEST_SHADER(CopyOpaqueImage,
                    TVPCopyOpaqueImage(testdest, testdata1, 256 * 256));
        CompileAndRegScript<tTVPOGLRenderMethod_Script>("CopyColor", copyShader,
                                                        1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ZERO, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER(CopyColor, TVPCopyColor(testdest, testdata1, 256 * 256));
        CompileAndRegScript<tTVPOGLRenderMethod_Script>("CopyMask", copyShader,
                                                        1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ONE,
                                   GL_ZERO);
        TEST_SHADER(CopyMask, TVPCopyMask(testdest, testdata1, 256 * 256));

        // ---------- ConstAlphaBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ConstAlphaBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    gl_FragColor = vec4(s.rgb, opacity);\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER(ConstAlphaBlend,
                    TVPConstAlphaBlend_HDA(testdest, testdata1, 256 * 256,
                                           TEST_SHADER_OPA));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ConstAlphaBlend_a",
            opacityPrefix + ScriptCommonPrefix +
                "    s.a = opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA,
                                   GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(ConstAlphaBlend_a,
                    TVPConstAlphaBlend_a(testdest, testdata1, 256 * 256,
                                         TEST_SHADER_OPA));

        CompileAndRegRegularBlendMethod(
            "ConstAlphaBlend_d", opacityPrefix,
            "    d.a = opacity + d.a - opacity * d.a;\n"
            "    d.rgb = mix(d.rgb, s.rgb, opacity / (d.a + "
            "0.0001));\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER(ConstAlphaBlend_d,
                    TVPConstAlphaBlend_d(testdest, testdata1, 256 * 256,
                                         TEST_SHADER_OPA));

        // ---------- AdjustGamma ----------
        CompileAndRegScript<tTVPOGLRenderMethod_AdjustGamma>(
            "AdjustGamma",
            "uniform vec3 u_gamma;\n" // rgb
            "uniform vec3 u_floor;\n" // rgb
            "uniform vec3 u_amp;\n" // rgb
            "void main()\n"
            "{\n"
            "    vec4 s = texture2D(tex0, v_texCoord0);\n"
            "    s.rgb = clamp(pow(s.rgb, u_gamma) * u_amp + "
            "u_floor, 0.0, "
            "1.0);\n"
            "    gl_FragColor = s;\n"
            "}",
            1)
            ->SetTargetAsSrc();
#ifdef TEST_SHADER_ENABLED
        tTVPGLGammaAdjustTempData temp;
        tTVPGLGammaAdjustData data;
        data.BCeil = 220;
        data.BFloor = 20;
        data.BGamma = 0.5;
        data.RCeil = 210;
        data.RFloor = 10;
        data.RGamma = 1.5;
        data.GCeil = 240;
        data.GFloor = 50;
        data.GGamma = 6.0;
        TVPInitGammaAdjustTempData(&temp, &data);
#endif
        TEST_SHADER(AdjustGamma, TVPAdjustGamma(testdest, 256 * 256, &temp),
                    method->SetParameterPtr(
                        method->EnumParameterID("gammaAdjustData"), &data));

        std::string shader_AdjustGamma_a_1 = "uniform vec3 u_gamma;\n" // rgb
                                             "uniform vec3 u_floor;\n" // rgb
                                             "uniform vec3 u_amp;\n" // rgb
                                             "void main() {\n";
        std::string shader_AdjustGamma_a_2 =
            "    vec3 t = (s.rgb / (s.a + 0.001) - 1.0) * "
            "step(s.rgb, s.aaa + "
            "0.001) + 1.0;\n"
            "    t = clamp(pow(t, u_gamma) * u_amp + u_floor, 0.0, "
            "1.0);\n"
            "    s.rgb = t * s.a + clamp(s.rgb - s.a, 0.0, 1.0);\n"
            "    gl_FragColor = s;\n"
            "}";
        if(GL_CHECK_shader_framebuffer_fetch) {
            CompileAndRegScript<tTVPOGLRenderMethod_AdjustGamma>(
                "AdjustGamma_a",
                shader_AdjustGamma_a_1 + "    vec4 s = gl_LastFragColor;\n" +
                    shader_AdjustGamma_a_2,
                0, common_shader_framebuffer_fetch_prefix);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_AdjustGamma>(
                "AdjustGamma_a",
                shader_AdjustGamma_a_1 +
                    "    vec4 s = texture2D(tex0, v_texCoord0);\n" +
                    shader_AdjustGamma_a_2,
                1)
                ->SetTargetAsSrc();
        }
        // 		TEST_SHADER(AdjustGamma_a,
        // 			TVPAdjustGamma_a(testdest, 256 * 256, &temp),
        // 			method->SetParameterPtr(method->EnumParameterID("gammaAdjustData"),
        // &data)); pass

        // --------- ConstAlphaBlend_SD ----------
        tTVPOGLRenderMethod_Script *method;
        method = CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ConstAlphaBlend_SD",
            opacityPrefix + ScriptCommonBltPrefix +
                "    gl_FragColor = mix(s, d, opacity);\n"
                "}",
            2);
        TEST_SHADER_IGNORE_ALPHA(ConstAlphaBlend_SD,
                                 TVPConstAlphaBlend_SD(testdest, testdata1,
                                                       testdata2, 256 * 256,
                                                       TEST_SHADER_OPA));
        RegisterRenderMethod("ConstAlphaBlend_SD_a", method);
        TEST_SHADER(ConstAlphaBlend_SD_a,
                    TVPConstAlphaBlend_SD_a(testdest, testdata1, testdata2,
                                            256 * 256, TEST_SHADER_OPA));
        CompileRenderMethod(
            "ConstAlphaBlend_SD_d",
            (opacityPrefix + ScriptCommonBltPrefix +
             "    s.rgb = mix(s.rgb, d.rgb, d.a * opacity / (s.a * "
             "(1.0 - opacity) * (1.0 - d.a * opacity) + d.a * "
             "opacity + 0.0001));\n" // mix(x,y,a)=x*(1-a)+y*a
             "    s.a = mix(s.a, d.a, opacity);\n"
             "    gl_FragColor = s;\n"
             "}")
                .c_str(),
            2);
        TEST_SHADER(ConstAlphaBlend_SD_d,
                    TVPConstAlphaBlend_SD_d(testdest, testdata1, testdata2,
                                            256 * 256, TEST_SHADER_OPA));
        // ConstAlphaBlend_SD = ConstAlphaBlend
        // --------- UnivTransBlend ----------
        method = CompileAndRegScript<tTVPOGLRenderMethod_UnivTrans>(
            "UnivTransBlend",
            "uniform float phase;\n" // = phase - vague
            "uniform float vague;\n"
            "void main()\n"
            "{\n"
            "    vec4 s1 = texture2D(tex0, v_texCoord0);\n"
            "    vec4 s2 = texture2D(tex1, v_texCoord1);\n"
            "    vec4 rule = texture2D(tex2, v_texCoord2);\n"
            "    float opa = clamp((rule.r - phase) / vague, 0.0, "
            "1.0);\n"
            "    s1.rgb = mix(s2.rgb, s1.rgb, opa);\n"
            "    gl_FragColor = s1;\n"
            "}",
            3);
        TEST_SHADER_IGNORE_ALPHA(
            UnivTransBlend, TVPInitUnivTransBlendTable(testtable, 64, 128),
            TVPUnivTransBlend(testdest, testdata1, testdata2, testrule,
                              testtable, 256 * 256),
            method->SetParameterInt(method->EnumParameterID("vague"), 128),
            method->SetParameterInt(method->EnumParameterID("phase"), 64));
        TEST_SHADER_IGNORE_ALPHA(
            UnivTransBlend, TVPInitUnivTransBlendTable(testtable, 192, 128),
            TVPUnivTransBlend(testdest, testdata1, testdata2, testrule,
                              testtable, 256 * 256),
            method->SetParameterInt(method->EnumParameterID("phase"), 192));
        TEST_SHADER_IGNORE_ALPHA(
            UnivTransBlend,
            TVPInitUnivTransBlendTable(testtable, 64 + 600, 600),
            TVPUnivTransBlend_switch(testdest, testdata1, testdata2, testrule,
                                     testtable, 256 * 256, 64 + 600, 64),
            method->SetParameterInt(method->EnumParameterID("vague"), 600),
            method->SetParameterInt(method->EnumParameterID("phase"),
                                    64 + 600));

        method = CompileAndRegScript<tTVPOGLRenderMethod_UnivTrans>(
            "UnivTransBlend_d",
            "uniform float phase;\n" // = phase -
                                     // vague
            "uniform float vague;\n"
            "void main()\n"
            "{\n"
            "    vec4 s1 = texture2D(tex0, "
            "v_texCoord0);\n"
            "    vec4 s2 = texture2D(tex1, "
            "v_texCoord1);\n"
            "    vec4 rule = texture2D(tex2, "
            "v_texCoord2);\n"
            "    float opa = clamp((rule.r - phase) "
            "/ vague, 0.0, 1.0);\n"
            "    s1.rgb = mix(s1.rgb, s2.rgb, s2.a "
            "* (1.0 - opa) / (s2.a * (1.0 - opa) * "
            "(1.0 - s1.a * opa) + s1.a * opa + "
            "0.0001));\n" // mix(x,y,a)=x*(1-a)+y*a
            "    s1.a = mix(s2.a, s1.a, opa);\n"
            "    gl_FragColor = s1;\n"
            "}",
            3);
        TEST_SHADER(
            UnivTransBlend_d, TVPInitUnivTransBlendTable(testtable, 215, 128),
            TVPUnivTransBlend_d(testdest, testdata1, testdata2, testrule,
                                testtable, 256 * 256),
            method->SetParameterInt(method->EnumParameterID("vague"), 128),
            method->SetParameterInt(method->EnumParameterID("phase"), 215));
        TEST_SHADER(
            UnivTransBlend_d,
            (TVPInitUnivTransBlendTable(testtable, 215 + 600, 600),
             TVPUnivTransBlend_switch_d(testdest, testdata1, testdata2,
                                        testrule, testtable, 256 * 256,
                                        215 + 600, 215)),
            method->SetParameterInt(method->EnumParameterID("vague"), 600),
            method->SetParameterInt(method->EnumParameterID("phase"),
                                    215 + 600));

        method = CompileAndRegScript<tTVPOGLRenderMethod_UnivTrans>(
            "UnivTransBlend_a",
            "uniform float phase;\n" // = phase - vague
            "uniform float vague;\n"
            "void main()\n"
            "{\n"
            "    vec4 s1 = texture2D(tex0, v_texCoord0);\n"
            "    vec4 s2 = texture2D(tex1, v_texCoord1);\n"
            "    vec4 rule = texture2D(tex2, v_texCoord2);\n"
            "    float opa = clamp((rule.r - phase) / vague, 0.0, "
            "1.0);\n"
            "    gl_FragColor = mix(s2, s1, opa);\n"
            "}",
            3);
        TEST_SHADER(
            UnivTransBlend_a,
            (TVPInitUnivTransBlendTable(testtable, 215, 128),
             TVPUnivTransBlend_a(testdest, testdata1, testdata2, testrule,
                                 testtable, 256 * 256)),
            method->SetParameterInt(method->EnumParameterID("vague"), 128),
            method->SetParameterInt(method->EnumParameterID("phase"), 215));
        TEST_SHADER(
            UnivTransBlend_a,
            (TVPInitUnivTransBlendTable(testtable, 215, 600),
             TVPUnivTransBlend_a(testdest, testdata1, testdata2, testrule,
                                 testtable, 256 * 256)),
            method->SetParameterInt(method->EnumParameterID("vague"), 600),
            method->SetParameterInt(method->EnumParameterID("phase"), 215));

        // --------- AlphaBlend ----------
#define TEST_SHADER_BLTO(x)                                                    \
    TEST_SHADER(                                                               \
        x, TVP##x##_HDA_o(testdest, testdata1, 256 * 256, TEST_SHADER_OPA));
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AlphaBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    s.a *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(AlphaBlend);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AlphaBlend_color",
            colorPrefix + ScriptCommonPrefix +
                "    s *= color;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

        if(GL::glAlphaFunc) {
            CompileAndRegScript<tTVPOGLRenderMethod_AlphaTest>(
                "AlphaBlend_color_AlphaTest",
                colorPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                       GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            CompileAndRegScript<tTVPOGLRenderMethod_AlphaTest>(
                "AlphaTest",
                ScriptCommonPrefix +
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ZERO,
                                       GL_ONE);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "AlphaBlend_color_AlphaTest",
                colorPrefix + alpha_thresholdPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    if(s.a < alpha_threshold) discard;\n"
                    "    else gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                       GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "AlphaTest",
                alpha_thresholdPrefix + ScriptCommonPrefix +
                    "    if(s.a < alpha_threshold) discard;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE, GL_ZERO,
                                       GL_ONE);
        }

        // AlphaBlend_d of tex1 on tex0, then AlphaBlend of the result
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AlphaBlend_pair",
            opacityPrefix +
                "void main() {\n"
                "    vec4 d = texture2D(tex0, v_texCoord0);\n"
                "    vec4 s = texture2D(tex1, v_texCoord1);\n"
                "    d.a = s.a + d.a - s.a * d.a;\n"
                "    d.rgb = mix(d.rgb, s.rgb, s.a / (d.a + 0.0001));\n"
                "    d.a *= opacity;\n"
                "    gl_FragColor = d;\n"
                "}",
            2)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

        CompileAndRegRegularBlendMethod(
            "AlphaBlend_SD", opacityPrefix,
            "    gl_FragColor = mix(d, s, opacity);\n"
            "}");
        TEST_SHADER_BLTO(AlphaBlend);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "PsAlphaBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    s.a *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(PsAlphaBlend);

        CompileAndRegScript<tTVPOGLRenderMethod_Perspective>(
            "PerspectiveAlphaBlend_a",
            opacityPrefix +
                "uniform mat3 M;\n"
                "void main() {\n"
                "    vec3 S = vec3(gl_FragCoord.xy, 1) * M;\n"
                "    vec4 s = texture2D(tex0, S.xy / S.z);\n"
                "    s.a *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AlphaBlend_a",
            opacityPrefix + ScriptCommonPrefix +
                "    s.a *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(
            AlphaBlend_a,
            TVPAlphaBlend_ao(testdest, testdata1, 256 * 256, TEST_SHADER_OPA));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AlphaBlend_color_a",
            colorPrefix + ScriptCommonPrefix +
                "    s *= color;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                   GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                   GL_ONE_MINUS_SRC_ALPHA);

        if(GL::glAlphaFunc) {
            CompileAndRegScript<tTVPOGLRenderMethod_AlphaTest>(
                "AlphaBlend_color_a_AlphaTest",
                colorPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                       GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                       GL_ONE_MINUS_SRC_ALPHA);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "AlphaBlend_color_a_AlphaTest",
                colorPrefix + alpha_thresholdPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    if(s.a < alpha_threshold) discard;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_SRC_ALPHA,
                                       GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                                       GL_ONE_MINUS_SRC_ALPHA);
        }

        const char *shader_AlphaBlend_d =
            "    s.a *= opacity;\n"
            "    d.a = s.a + d.a - s.a * d.a;\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a / (d.a + 0.0001));\n"
            "    gl_FragColor = d;\n"
            "}";
        CompileAndRegRegularBlendMethod("AlphaBlend_d", opacityPrefix,
                                        shader_AlphaBlend_d);
        TEST_SHADER(
            AlphaBlend_d,
            TVPAlphaBlend_do(testdest, testdata1, 256 * 256, TEST_SHADER_OPA));

        shader_AlphaBlend_d =
            "    s *= color;\n"
            "    d.a = s.a + d.a - s.a * d.a;\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a / (d.a + 0.0001));\n"
            "    gl_FragColor = d;\n"
            "}";
        CompileAndRegRegularBlendMethod("AlphaBlend_color_d", colorPrefix,
                                        shader_AlphaBlend_d);
        if(GL::glAlphaFunc) {
            CompileAndRegRegularBlendMethod<tTVPOGLRenderMethod_AlphaTest>(
                "AlphaBlend_color_d_AlphaTest", colorPrefix,
                shader_AlphaBlend_d);
        } else {
            CompileAndRegRegularBlendMethod(
                "AlphaBlend_color_d_AlphaTest",
                colorPrefix + alpha_thresholdPrefix,
                "    s *= color;\n"
                "    if(s.a < alpha_threshold) discard;\n"
                "    d.a = s.a + d.a - s.a * d.a;\n"
                "    d.rgb = mix(d.rgb, s.rgb, s.a / (d.a + "
                "0.0001));\n"
                "    gl_FragColor = d;\n"
                "}");
        }

        // --------- AddBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AddBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    gl_FragColor = vec4(s.rgb * opacity, s.a);\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ONE, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER_BLTO(AddBlend);

        // --------- SubBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "SubBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    s.rgb = (1.0 - s.rgb) * opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_ONE, GL_ONE,
                                   GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(SubBlend);

        // --------- MulBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "MulBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    s.rgb = (1.0 - s.rgb) * opacity;\n"
                "    s.a = 0.0;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE_MINUS_SRC_COLOR,
                                   GL_ZERO, GL_ONE);
        // TEST_SHADER_BLTO(MulBlend);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "MulBlend_HDA",
            opacityPrefix + ScriptCommonPrefix +
                "    s.rgb = (1.0 - s.rgb) * opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_ONE_MINUS_SRC_COLOR,
                                   GL_ZERO, GL_ONE);
        // TEST_SHADER_BLTO(MulBlend_HDA);

        // --------- AdditiveAlpha ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AdditiveAlphaBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    gl_FragColor = s * opacity;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA,
                                   GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(AdditiveAlphaBlend);

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "AdditiveAlphaBlend_a",
            opacityPrefix + ScriptCommonPrefix +
                "    s *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_ALPHA,
                                   GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        TEST_SHADER(AdditiveAlphaBlend_a,
                    TVPAdditiveAlphaBlend_ao(testdest, testdata1, 256 * 256,
                                             TEST_SHADER_OPA));

        // --------- ColorDodgeBlend ----------
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ColorDodgeBlend",
            opacityPrefix + ScriptCommonBltPrefix +
                //"    d.rgb /= (1.0 - s.rgb * opacity);\n"
                //"    gl_FragColor = d;\n"
                "    s.rgb = 1.0 / (1.0 - s.rgb * opacity);"
                "    gl_FragColor = s;\n"
                "}",
            2)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_SRC_COLOR, GL_ZERO,
                                   GL_ONE);
        // TEST_SHADER_BLTO(ColorDodgeBlend); pass it

        CompileAndRegRegularBlendMethod(
            "DarkenBlend", opacityPrefix,
            "    d.rgb = mix(d.rgb, min(s.rgb, d.rgb), opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(DarkenBlend);

        CompileAndRegRegularBlendMethod(
            "LightenBlend", opacityPrefix,
            "    d.rgb = mix(d.rgb, max(s.rgb, d.rgb), opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER(LightenBlend,
                    TVPLightenBlend_HDA_o(testdest, testdata1, 256 * 256,
                                          TEST_SHADER_OPA));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "ScreenBlend",
            opacityPrefix + ScriptCommonPrefix +
                "    s.rgb *= opacity;\n"
                "    gl_FragColor = s;\n"
                "}",
            1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE, GL_ONE_MINUS_SRC_COLOR,
                                   GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(ScreenBlend);

        // --------- PsXxxBlend ----------
        const char *shader_PsAddBlend = "    d.rgb = mix(d.rgb, clamp(s.rgb + "
                                        "d.rgb, 0.0, 1.0), s.a * opacity);\n"
                                        "    gl_FragColor = d;\n"
                                        "}";
        CompileAndRegRegularBlendMethod("PsAddBlend", opacityPrefix,
                                        shader_PsAddBlend);
        TEST_SHADER_BLTO(PsAddBlend);

        shader_PsAddBlend = "    s *= color;\n"
                            "    d.rgb = mix(d.rgb, clamp(s.rgb + "
                            "d.rgb, 0.0, 1.0), s.a);\n"
                            "    gl_FragColor = d;\n"
                            "}";
        CompileAndRegRegularBlendMethod("PsAddBlend_color", colorPrefix,
                                        shader_PsAddBlend);
        if(GL::glAlphaFunc) {
            CompileAndRegRegularBlendMethod<tTVPOGLRenderMethod_AlphaTest>(
                "PsAddBlend_color_AlphaTest", colorPrefix, shader_PsAddBlend);
        } else {
            CompileAndRegRegularBlendMethod(
                "PsAddBlend_color_AlphaTest",
                colorPrefix + alpha_thresholdPrefix,
                "    s *= color;\n"
                "    if(s.a < alpha_threshold) discard;\n"
                "    d.rgb = mix(d.rgb, clamp(s.rgb + d.rgb, 0.0, "
                "1.0), s.a);\n"
                "    gl_FragColor = d;\n"
                "}");
        }

        const char *shader_PsSubBlend =
            "    d.rgb = mix(d.rgb, clamp(d.rgb + "
            "s.rgb - 1.0, 0.0, 1.0), s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}";
        CompileAndRegRegularBlendMethod("PsSubBlend", opacityPrefix,
                                        shader_PsSubBlend);
        TEST_SHADER_BLTO(PsSubBlend);

        shader_PsSubBlend = "    s *= color;\n"
                            "    d.rgb = mix(d.rgb, clamp(d.rgb + s.rgb - 1.0, "
                            "0.0, 1.0), s.a);\n"
                            "    gl_FragColor = d;\n"
                            "}";
        CompileAndRegRegularBlendMethod("PsSubBlend_color", colorPrefix,
                                        shader_PsSubBlend);
        if(GL::glAlphaFunc) {
            CompileAndRegRegularBlendMethod<tTVPOGLRenderMethod_AlphaTest>(
                "PsSubBlend_color_AlphaTest", colorPrefix, shader_PsSubBlend);
        } else {
            CompileAndRegRegularBlendMethod(
                "PsSubBlend_color_AlphaTest",
                colorPrefix + alpha_thresholdPrefix,
                "    s *= color;\n"
                "    if(s.a < alpha_threshold) discard;\n"
                "    d.rgb = mix(d.rgb, clamp(d.rgb + s.rgb - 1.0, "
                "0.0, 1.0), "
                "s.a);\n"
                "    gl_FragColor = d;\n"
                "}");
        }

        const char *shader_PsMulBlend = "    s.a *= opacity;\n"
                                        "    s.rgb *= s.a;\n"
                                        "    s.rgb += 1.0 - s.a;\n"
                                        "    gl_FragColor = s;\n"
                                        "}";
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "PsMulBlend",
            opacityPrefix + ScriptCommonPrefix + shader_PsMulBlend, 1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_SRC_COLOR, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER_BLTO(PsMulBlend);

        shader_PsMulBlend = "    s *= color;\n"
                            "    s.rgb *= s.a;\n"
                            "    s.rgb += 1.0 - s.a;\n"
                            "    gl_FragColor = s;\n"
                            "}";
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "PsMulBlend_color",
            colorPrefix + ScriptCommonPrefix + shader_PsMulBlend, 1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_SRC_COLOR, GL_ZERO,
                                   GL_ONE);
        if(GL::glAlphaFunc) {
            CompileAndRegScript<tTVPOGLRenderMethod_AlphaTest>(
                "PsMulBlend_color_AlphaTest",
                colorPrefix + ScriptCommonPrefix + shader_PsMulBlend, 1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_SRC_COLOR,
                                       GL_ZERO, GL_ONE);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "PsMulBlend_color_AlphaTest",
                colorPrefix + alpha_thresholdPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    if(s.a < alpha_threshold) discard;\n"
                    "    s.rgb *= s.a;\n"
                    "    s.rgb += 1.0 - s.a;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_SRC_COLOR,
                                       GL_ZERO, GL_ONE);
        }

        CompileAndRegRegularBlendMethod(
            "PsOverlayBlend", opacityPrefix,
            "    vec3 sd = s.rgb * d.rgb;\n"
            "    s.rgb = step(0.5, d.rgb) * ((s.rgb + d.rgb) * 2.0 - "
            "sd * 4.0 "
            "- "
            "1.0) + sd * 2.0;\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsOverlayBlend);

        CompileAndRegRegularBlendMethod(
            "PsHardLightBlend", opacityPrefix,
            "    vec3 sd = s.rgb * d.rgb;\n"
            "    s.rgb = step(0.5, s.rgb) * ((s.rgb + d.rgb) * 2.0 - "
            "sd * 4.0 "
            "- "
            "1.0) + sd * 2.0;\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsHardLightBlend);

        CompileAndRegRegularBlendMethod(
            "PsSoftLightBlend", opacityPrefix,
            "    vec3 t = 0.5 / (s.rgb + 0.001);\n" // avoid n / 0
            "    s.rgb = pow(d.rgb, (1.0 - step(0.5, s.rgb)) * ((1.0 "
            "- s.rgb) "
            "* "
            "2.0 - t) + t);\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsSoftLightBlend);

        CompileAndRegRegularBlendMethod(
            "PsColorDodgeBlend", opacityPrefix,
            "    s.rgb -= 0.001;\n" // avoid n / 0
            "    s.rgb = d.rgb / max(1.0 - s.rgb, d.rgb);\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        // TEST_SHADER_BLTO(PsColorDodgeBlend);
        // pass

        CompileAndRegRegularBlendMethod(
            "PsColorDodge5Blend", opacityPrefix,
            "    s.rgb = s.rgb * s.a * opacity - 0.001;\n"
            "    d.rgb = d.rgb / max(1.0 - s.rgb, d.rgb);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsColorDodge5Blend);

        CompileAndRegRegularBlendMethod(
            "PsColorBurnBlend", opacityPrefix,
            "    s.rgb += 0.001;\n"
            "    s.rgb = 1.0 - min(1.0 - d.rgb, s.rgb) / s.rgb;\n"
            "    d.rgb = mix(d.rgb, s.rgb, s.a * opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        // TEST_SHADER_BLTO(PsColorBurnBlend);
        // pass

        CompileAndRegRegularBlendMethod(
            "PsLightenBlend", opacityPrefix,
            "    d.rgb = mix(d.rgb, max(s.rgb, d.rgb), s.a * "
            "opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsLightenBlend);

        CompileAndRegRegularBlendMethod(
            "PsDarkenBlend", opacityPrefix,
            "    d.rgb = mix(d.rgb, min(s.rgb, d.rgb), s.a * "
            "opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsDarkenBlend);

        CompileAndRegRegularBlendMethod(
            "PsDiffBlend", opacityPrefix,
            "    d.rgb = mix(d.rgb, abs(s.rgb - d.rgb), s.a * "
            "opacity);\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsDiffBlend);

        CompileAndRegRegularBlendMethod("PsDiff5Blend", opacityPrefix,
                                        "    s.rgb *= s.a * opacity;\n"
                                        "    d.rgb = abs(s.rgb - d.rgb);\n"
                                        "    gl_FragColor = d;\n"
                                        "}");
        TEST_SHADER_BLTO(PsDiff5Blend);

        CompileAndRegRegularBlendMethod(
            "PsExclusionBlend", opacityPrefix,
            "    d.rgb += (s.rgb - (s.rgb * d.rgb * 2.0)) * s.a * "
            "opacity;\n"
            "    gl_FragColor = d;\n"
            "}");
        TEST_SHADER_BLTO(PsExclusionBlend);

        const char *shader_PsScreenBlend = "    s.rgb *= opacity * s.a;\n"
                                           "    gl_FragColor = s;\n"
                                           "}";
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "PsScreenBlend",
            opacityPrefix + ScriptCommonPrefix + shader_PsScreenBlend, 1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE_MINUS_DST_COLOR, GL_ONE,
                                   GL_ZERO, GL_ONE);
        TEST_SHADER_BLTO(PsScreenBlend);

        shader_PsScreenBlend = "    s *= color;\n"
                               "    s.rgb *= s.a;\n"
                               "    gl_FragColor = s;\n"
                               "}";
        CompileAndRegScript<tTVPOGLRenderMethod_Script>(
            "PsScreenBlend_color",
            colorPrefix + ScriptCommonPrefix + shader_PsScreenBlend, 1)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE_MINUS_DST_COLOR, GL_ONE,
                                   GL_ZERO, GL_ONE);
        if(GL::glAlphaFunc) {
            CompileAndRegScript<tTVPOGLRenderMethod_AlphaTest>(
                "PsScreenBlend_color_AlphaTest",
                colorPrefix + ScriptCommonPrefix + shader_PsScreenBlend, 1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE_MINUS_DST_COLOR,
                                       GL_ONE, GL_ZERO, GL_ONE);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "PsScreenBlend_color_AlphaTest",
                colorPrefix + alpha_thresholdPrefix + ScriptCommonPrefix +
                    "    s *= color;\n"
                    "    if(s.a < alpha_threshold) discard;\n"
                    "    s.rgb *= s.a;\n"
                    "    gl_FragColor = s;\n"
                    "}",
                1)
                ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ONE_MINUS_DST_COLOR,
                                       GL_ONE, GL_ZERO, GL_ONE);
        }
        // AdditiveAlpha <-> Alpha
        const char *shader_AdditiveAlphaToAlpha =
            "    gl_FragColor = vec4(s.rgb / s.a, s.a);"
            "}";
        if(GL_CHECK_shader_framebuffer_fetch) {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "AdditiveAlphaToAlpha",
                std::string() +
                    "void main() {\n"
                    "    vec4 s = gl_LastFragColor;\n" +
                    shader_AdditiveAlphaToAlpha,
                0, common_shader_framebuffer_fetch_prefix);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "AdditiveAlphaToAlpha",
                ScriptCommonPrefix + shader_AdditiveAlphaToAlpha, 1)
                ->SetTargetAsSrc();
        }
        TEST_SHADER(AdditiveAlphaToAlpha,
                    TVPConvertAdditiveAlphaToAlpha(testdest, 256 * 256));

        CompileAndRegScript<tTVPOGLRenderMethod_Script>("AlphaToAdditiveAlpha",
                                                        "void main(){}", 0)
            ->SetBlendFuncSeparate(GL_FUNC_ADD, GL_ZERO, GL_DST_ALPHA, GL_ZERO,
                                   GL_ONE);
        TEST_SHADER(AlphaToAdditiveAlpha,
                    TVPConvertAlphaToAdditiveAlpha(testdest, 256 * 256));

        // DoGrayScale
        const char *shader_DoGrayScale =
            "    float c = s.r * 0.0743 + s.g * 0.7148 + s.b * "
            "0.2109;\n"
            "    s.r = c; s.g = c; s.b = c;\n"
            "    gl_FragColor = s;\n"
            "}";
        if(GL_CHECK_shader_framebuffer_fetch) {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "DoGrayScale",
                std::string() +
                    "void main() {\n"
                    "    vec4 s = gl_LastFragColor;\n" +
                    shader_DoGrayScale,
                0, common_shader_framebuffer_fetch_prefix);
        } else {
            CompileAndRegScript<tTVPOGLRenderMethod_Script>(
                "DoGrayScale", ScriptCommonPrefix + shader_DoGrayScale, 1)
                ->SetTargetAsSrc();
        }
        TEST_SHADER(DoGrayScale, TVPDoGrayScale(testdest, 256 * 256));

        CompileAndRegScript<tTVPOGLRenderMethod_BoxBlur>(
            "BoxBlur",
            "uniform vec2 u_sample[8];\n"
            "void main()\n"
            "{\n"
            "    vec4 s = texture2D(tex0, v_texCoord0);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[0]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[1]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[2]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[3]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[4]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[5]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[6]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[7]);\n"
            "    gl_FragColor = s / vec4(9, 9, 9, 9);\n"
            "}",
            1) /*->SetTargetAsSrc()*/;
        CompileAndRegScript<tTVPOGLRenderMethod_BoxBlur>(
            "BoxBlurAlpha",
            "uniform vec2 u_sample[8];\n"
            "void main()\n"
            "{\n"
            "    vec4 s = texture2D(tex0, v_texCoord0);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[0]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[1]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[2]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[3]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[4]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[5]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[6]);\n"
            "    s += texture2D(tex0, v_texCoord0 + u_sample[7]);\n"
            "    gl_FragColor = s / vec4(9, 9, 9, 9);\n"
            "}",
            1) /*->SetTargetAsSrc()*/;
        // TEST_SHADER(BoxBlur, TVPDoGrayScale(testdest, 256 * 256));
        // let it pass
#if 0
		// GL_EXT_shader_framebuffer_fetch issue in some adreno GPUs
		if (TVPCheckGLExtension("GL_EXT_shader_framebuffer_fetch")) {
			tTVPBitmap *testbmp1 = new tTVPBitmap(256, 256, 32);
			tTVPBitmap *testbmp2 = new tTVPBitmap(256, 256, 32);
			for (int y = 0; y < 256; ++y) {
				uint8_t *pix1 = (uint8_t *)testbmp1->GetScanLine(y);
				uint8_t *pix2 = (uint8_t *)testbmp2->GetScanLine(y);
				for (int x = 0; x < 256; ++x) {
					pix2[2] = pix1[0] = 255 - x;
					pix2[3] = pix1[1] = x;
					pix2[1] = pix1[2] = y;
					pix2[0] = pix1[3] = 255 - y;
					pix1 += 4;
					pix2 += 4;
				}
			}
			tTVPRect rc(0, 0, 256, 256);
			iTVPTexture2D *testtex1 = CreateTexture2D(nullptr, 0, 256, 256, TVPTextureFormat::RGBA, 0);
			testtex1->Update(testbmp1->GetScanLine(0), TVPTextureFormat::RGBA, testbmp1->GetPitch(), rc);
			iTVPTexture2D *testtex2 = CreateTexture2D(testbmp2);
			// test GL_EXT_shader_framebuffer_fetch
			TVPPsAddBlend_HDA((tjs_uint32*)testbmp1->GetScanLine(0), (tjs_uint32*)testbmp2->GetScanLine(0),
				testbmp1->GetPitch() * 256 / 4);

			tTVPOGLRenderMethod_Script *method = (tTVPOGLRenderMethod_Script *)GetRenderMethod("PsAddBlend");
			method->SetParameterOpa(method->EnumParameterID("opacity"), 255);
			std::vector<tRenderTexRectArray::Element> src_tex;
			src_tex.emplace_back(testtex2, rc);
			OperateRect(method, testtex1, testtex1, rc, tRenderTexRectArray(&src_tex[0], src_tex.size()));

			uint8_t *pix1 = (uint8_t *)testbmp1->GetScanLine(0);
			uint8_t *pix2 = (uint8_t *)testtex1->GetScanLineForRead(0);
			for (int i = 0; i < 256 * 256 * 4; ++i) {
				if (std::abs(pix1[i] - pix2[i]) > 2) {
					const char *btnText = "OK";
					TVPShowSimpleMessageBox(LocaleConfigManager::GetInstance()->GetText
						("issue_GL_EXT_shader_framebuffer_fetch").c_str(), "Info", 1, &btnText);
					break;
				}
			}
			
			delete testbmp1;
			delete testbmp2;
			delete testtex1;
			delete testtex2;
		}
#endif
    }

    tTVPOGLTexture2D *tempTexture;
    tTVPOGLTexture2D *GetTempTexture2D(tTVPOGLTexture2D *src,
                                       const tTVPRect &rcsrc) {
        unsigned int w = rcsrc.get_width(), h = rcsrc.get_height();
        if(!tempTexture || tempTexture->internalW < w ||
           tempTexture->internalH < h) {
            if(tempTexture)
                tempTexture->Release();
            tempTexture = new tTVPOGLTexture2D_mutatble(
                nullptr, 0, w, h, TVPTextureFormat::RGBA, 1.f, 1.f);
            // tempTexture = (tTVPOGLTexture2D
            // *)CreateTexture2D(nullptr, 0, w, h,
            // TVPTextureFormat::RGBA);
        }
        tempTexture->Width = w;
        tempTexture->Height = h;
        CopyTexture(tempTexture, src, rcsrc);
        return tempTexture;
    }

    iTVPTexture2D *CreateTexture2D(const void *pixel, int pitch, unsigned int w,
                                   unsigned int h, TVPTextureFormat::e format,
                                   int flags) override {
        if(format > TVPTextureFormat::Compressed) {
            int block_width = pitch;
            int block_height = ((unsigned int)pitch) >> 16;
            if(!block_height)
                block_height = block_width;
            int blkw = (w + block_width - 1) / block_width;
            int blkh = (h + block_height - 1) / block_height;
            int blksize = 0;
            if(format == TVPTextureFormat::Compressed + 0x93B0) { // ASTC 4x4, as the card reads it; the caller has asked whether it can
                if(w > GetMaxTextureWidth() || h > GetMaxTextureHeight()) return nullptr;
                return new tTVPOGLTexture2D_static(pixel, blkw * blkh * 16, 0x93B0, w, h, w, h, 1, 1);
            }
            switch(format) {
                case TVPTextureFormat::Compressed + GL_COMPRESSED_RGB8_ETC2:
                    blksize = 8;
                    break;
                case TVPTextureFormat::Compressed +
                    GL_COMPRESSED_RGBA8_ETC2_EAC:
                    blksize = 16;
                    break;
                default:
                    TVPThrowExceptionMessage(
                        TJS_W("Unsupported compressed texture format "
                              "[%1]"),
                        (tjs_int)(format - TVPTextureFormat::Compressed));
                    break;
            }
            if(w <= GetMaxTextureWidth() && h <= GetMaxTextureHeight()) {
                return new tTVPOGLTexture2D_static(
                    pixel, blkw * blkh * blksize,
                    format - TVPTextureFormat::Compressed, w, h, w, h, 1, 1);
            }
            // too large texture, decompress and resize through
            // default route
            pitch = blkw * block_width * 4;
            tjs_uint32 *pixeldata =
                (tjs_uint32 *)TJSAlignedAlloc(pitch * blkh * block_height, 4);
            bool opaque = false;
            switch(format) {
                case TVPTextureFormat::Compressed + GL_COMPRESSED_RGB8_ETC2:
                    ETCPacker::decode(pixel, pixeldata, pitch, h, blkw, blkh);
                    opaque = true;
                    break;
                case TVPTextureFormat::Compressed +
                    GL_COMPRESSED_RGBA8_ETC2_EAC:
                    ETCPacker::decodeWithAlpha(pixel, pixeldata, pitch, h, blkw,
                                               blkh);
                    break;
                default:
                    TVPThrowExceptionMessage(
                        TJS_W("Unsupported compressed texture format "
                              "[%1]"),
                        (tjs_int)(format - TVPTextureFormat::Compressed));
                    break;
            }

            iTVPTexture2D *ret = _CreateStaticTexture2D(
                pixeldata, w, h, pitch, TVPTextureFormat::RGBA, opaque);
            TJSAlignedDealloc(pixeldata);
            return ret;
        }
        if(pixel || (flags & RENDER_CREATE_TEXTURE_FLAG_STATIC)) {
            if(!pixel || (flags & RENDER_CREATE_TEXTURE_FLAG_NO_COMPRESS)) {
                return CreateStaticTexture2D(pixel, w, h, pitch, format, w, h,
                                             false);
            }
            return _CreateStaticTexture2D(pixel, w, h, pitch, format, false);
        }
        return _CreateMutableTexture2D(pixel, pitch, w, h, format);
    }

    iTVPTexture2D *CreateTexture2D(tTVPBitmap *bmp) override {
        tjs_uint w = bmp->GetWidth(), h = bmp->GetHeight();
        if(w > GetMaxTextureWidth()) {
            if(w > GetMaxTextureWidth() * 2 && GL_CHECK_unpack_subimage) {
                return new tTVPOGLTexture2D_split(bmp);
            }
        } else if(h > GetMaxTextureHeight() * 2) {
            return new tTVPOGLTexture2D_split(bmp);
        }
        return _CreateStaticTexture2D(
            bmp->GetBits(), bmp->GetWidth(), bmp->GetHeight(), bmp->GetPitch(),
            bmp->Is32bit() ? TVPTextureFormat::RGBA : TVPTextureFormat::Gray,
            bmp->IsOpaque);
    }

    iTVPTexture2D *CreateTexture2D(unsigned int neww, unsigned int newh,
                                   iTVPTexture2D *tex) override {
        tTVPOGLTexture2D *newtex = static_cast<tTVPOGLTexture2D *>(
            _CreateMutableTexture2D(nullptr, 0, neww, newh, tex->GetFormat()));
        CopyTexture(newtex, static_cast<tTVPOGLTexture2D *>(tex),
                    tTVPRect(0, 0, tex->GetWidth(), tex->GetHeight()));
        return newtex;
    }

    iTVPTexture2D *CreateTexture2D(tTJSBinaryStream *src) override {
        // support PVRv3 only so far
        PVRv3Header header;
        if(src->Read(&header, sizeof(header)) != sizeof(header)) {
            return nullptr;
        }

        if(memcmp(&header, "PVR\3", 4)) {
            return nullptr;
        }

        if(header.width > GetMaxTextureWidth() ||
           header.height > GetMaxTextureHeight() || header.width == 0 || header.height == 0) {
            return nullptr;
        }
        const tjs_uint64 filesize = src->GetSize(); // no memory is taken for more than is there

        // skip metainfo
        src->SetPosition(src->GetPosition() + header.metadataLength);

        // normal texture
        TVPTextureFormat::e texfmt = TVPTextureFormat::RGBA;
        GLenum fmt = 0, pixtype = 0;
        tjs_uint pixsize = 0;
        switch((PVR3TexturePixelFormat)header.pixelFormat) {
            case PVR3TexturePixelFormat::BGRA8888:
                texfmt = TVPTextureFormat::RGBA;
                fmt = GL_BGRA_EXT;
                pixsize = 4;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            case PVR3TexturePixelFormat::RGBA8888:
                texfmt = TVPTextureFormat::RGBA;
                fmt = GL_RGBA;
                pixsize = 4;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            case PVR3TexturePixelFormat::RGBA4444:
                texfmt = TVPTextureFormat::RGBA;
                fmt = GL_RGBA;
                pixsize = 2;
                pixtype = GL_UNSIGNED_SHORT_4_4_4_4;
                break;
            case PVR3TexturePixelFormat::RGBA5551:
                texfmt = TVPTextureFormat::RGBA;
                fmt = GL_RGBA;
                pixsize = 2;
                pixtype = GL_UNSIGNED_SHORT_5_5_5_1;
                break;
            case PVR3TexturePixelFormat::RGB565:
                texfmt = TVPTextureFormat::RGB;
                fmt = GL_RGB;
                pixsize = 2;
                pixtype = GL_UNSIGNED_SHORT_5_6_5;
                break;
            case PVR3TexturePixelFormat::RGB888:
                texfmt = TVPTextureFormat::RGB;
                fmt = GL_RGB;
                pixsize = 3;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            case PVR3TexturePixelFormat::A8:
                texfmt = TVPTextureFormat::Gray;
                fmt = GL_ALPHA;
                pixsize = 1;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            case PVR3TexturePixelFormat::L8:
                texfmt = TVPTextureFormat::Gray;
                fmt = GL_LUMINANCE;
                pixsize = 1;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            case PVR3TexturePixelFormat::LA88:
                texfmt = TVPTextureFormat::RGBA;
                fmt = GL_LUMINANCE_ALPHA;
                pixsize = 2;
                pixtype = GL_UNSIGNED_BYTE;
                break;
            default:
                break;
        }

        if(fmt) {
            tjs_uint pitch = header.width * pixsize;
            pixsize = pitch * header.height;
            if(static_cast<tjs_uint64>(pitch) * header.height > filesize)
                return nullptr;
            std::vector<unsigned char> buf;
            buf.resize(pixsize);
            if(src->Read(&buf.front(), pixsize) != pixsize)
                return nullptr;
            if(fmt == GL_BGRA_EXT &&
               !TVPCheckGLExtension("GL_EXT_texture_format_BGRA8888") &&
               !TVPCheckGLExtension("GL_EXT_bgra")) {
                TVPReverseRGB((tjs_uint32 *)&buf.front(),
                              (tjs_uint32 *)&buf.front(), pixsize / 4);
            }
            tTVPOGLTexture2D_static *ret = new tTVPOGLTexture2D_static(
                texfmt, header.width, header.height, 1, 1);
            ret->InitPixel(&buf.front(), pitch, fmt, pixtype, header.width,
                           header.height);
            return ret;
        }

        // compressed texture
        fmt = 0;
        unsigned int eachblkw, eachblkh, blksize;
        switch((PVR3TexturePixelFormat)header.pixelFormat) {
            case PVR3TexturePixelFormat::PVRTC2BPP_RGB:
                fmt = GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG;
                eachblkw = 8;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::PVRTC2BPP_RGBA:
                fmt = GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG;
                eachblkw = 8;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::PVRTC4BPP_RGB:
                fmt = GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::PVRTC4BPP_RGBA:
                fmt = GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::PVRTC2_2BPP_RGBA:
                fmt = GL_COMPRESSED_RGBA_PVRTC_2BPPV2_IMG;
                eachblkw = 8;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::PVRTC2_4BPP_RGBA:
                fmt = GL_COMPRESSED_RGBA_PVRTC_4BPPV2_IMG;
                eachblkw = 8;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::ETC1:
                fmt = GL_ETC1_RGB8_OES;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::ETC2_RGB:
                fmt = GL_COMPRESSED_RGB8_ETC2;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 8;
                break;
            case PVR3TexturePixelFormat::ETC2_RGBA:
                fmt = GL_COMPRESSED_RGBA8_ETC2_EAC;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 16;
                break;
            case PVR3TexturePixelFormat::ETC2_RGBA1:
                fmt = GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2;
                eachblkw = 4;
                eachblkh = 4;
                blksize = 8;
                break;
            // TODO ASTC
            default:
                return nullptr;
        }

        if(TVPIsSupportTextureFormat(fmt)) {
            unsigned int blkw = (header.width + eachblkw - 1) / eachblkw;
            unsigned int blkh = (header.height + eachblkh - 1) / eachblkh;
            unsigned int size = blkw * blkh * blksize;
            if(size > filesize)
                return nullptr;
            std::vector<unsigned char> buf;
            buf.resize(size);
            if(src->Read(&buf.front(), size) != size) // pixsize is 0 here: nothing was read at all
                return nullptr;
            tTVPOGLTexture2D_static *ret = new tTVPOGLTexture2D_static(
                texfmt, header.width, header.height, 1, 1);
            ret->InitCompressedPixel(&buf.front(), size, fmt, blkw * eachblkw,
                                     blkh * eachblkh);
            return ret;
        }

        return nullptr;
    }

    void CopyTexture(tTVPOGLTexture2D *dst, tTVPOGLTexture2D *src,
                     const tTVPRect &rcsrc) {
        // RGBA textures are copied by drawing (below). The copy_image extension
        // cannot be relied on for them: on some GLES drivers the copy silently
        // does nothing, so the new texture shows whatever its memory held
        // before. Other formats cannot be a render target and still need it.
        if(dst->Format != TVPTextureFormat::RGBA && GL::glCopyImageSubData &&
           !src->IsCompressed && src->_scaleW == dst->_scaleW && src->_scaleH == dst->_scaleH &&
           src->Format == dst->Format) {
            tTVPRect rc;
            rc.left = rcsrc.left * src->_scaleW + 0.5f;
            rc.right = rcsrc.right * src->_scaleW;
            rc.top = rcsrc.top * src->_scaleH + 0.5f;
            rc.bottom = rcsrc.bottom * src->_scaleH;
            tTVPRect rcsrc;
            rcsrc.left = 0;
            rcsrc.top = 0;
            rcsrc.right = src->GetInternalWidth();
            rcsrc.bottom = src->GetInternalHeight();
            TVPIntersectRect(&rc, rc, rcsrc);
            if(dst->GetInternalWidth() < rc.get_width()) {
                rc.set_width(dst->GetInternalWidth());
            }
            if(dst->GetInternalHeight() < rc.get_height()) {
                rc.set_height(dst->GetInternalHeight());
            }
            if(rc.get_width() == 0 || rc.get_height() == 0)
                return;
            GL::glCopyImageSubData(src->texture, GL_TEXTURE_2D, 0, rc.left,
                                   rc.top, 0, dst->texture, GL_TEXTURE_2D, 0, 0,
                                   0, 0, rc.get_width(), rc.get_height(), 1);
            CHECK_GL_ERROR_DEBUG();
            // #ifdef _DEBUG
            //             static bool check = false;
            //             if(check) {
            //                 cv::Mat _src(src->internalH, src->internalW,
            //                 CV_8UC4); cv::Mat _dst(dst->internalH,
            //                 dst->internalW, CV_8UC4); GL::glGetTextureImage(
            //                     src->texture, 0, GL_BGRA, GL_UNSIGNED_BYTE,
            //                     src->internalH * src->internalW * 4,
            //                     _src.ptr(0, 0));
            //                 GL::glGetTextureImage(
            //                     dst->texture, 0, GL_BGRA, GL_UNSIGNED_BYTE,
            //                     dst->internalH * dst->internalW * 4,
            //                     _dst.ptr(0, 0));
            //                 dst = dst;
            //             }
            // #endif
            return;
        }

        static tTVPOGLRenderMethod *method =
            (tTVPOGLRenderMethod *)GetRenderMethod("Copy");
        static const GLfloat minx = -1, maxx = 1, miny = -1, maxy = 1;
        static const GLfloat vertices[12] = { minx, miny, maxx,
                                              miny, minx, maxy,

                                              maxx, miny, minx,
                                              maxy, maxx, maxy };
        CHECK_GL_ERROR_DEBUG();
        src->SyncPixel();
        method->Apply();
        dst->AsTarget();
        float sw, sh;
        dst->GetScale(sw, sh);
        glViewport(0, 0, rcsrc.get_width() * sw, rcsrc.get_height() * sh);
        CHECK_GL_ERROR_DEBUG();
        int VA_flag = 1 << method->GetPosAttr();
        for(unsigned int i = 0; i < 1; ++i) {
            VA_flag |= 1 << method->GetTexCoordAttr(i);
        }
        krkr::gl::EnableVertexAttribs(VA_flag);
        glVertexAttribPointer(method->GetPosAttr(), 2, GL_FLOAT, GL_FALSE, 0,
                              vertices);

        GLVertexInfo vtx;
        src->ApplyVertex(vtx, rcsrc);
        krkr::gl::BindTexture2D(src->texture);

        glVertexAttribPointer(method->GetTexCoordAttr(0), 2, GL_FLOAT, GL_FALSE,
                              0, &vtx.vtx.front());
        ++TVPDrawCalls;
        glDrawArrays(GL_TRIANGLES, 0, 6);
        method->onFinish();
        CHECK_GL_ERROR_DEBUG();
        // #ifdef _DEBUG
        //         static bool check = false;
        //         if(check) {
        //             cv::Mat _src(src->internalH, src->internalW, CV_8UC4);
        //             cv::Mat _dst(dst->internalH, dst->internalW, CV_8UC4);
        //             GL::glGetTextureImage(src->texture, 0, GL_BGRA,
        //             GL_UNSIGNED_BYTE,
        //                                   src->internalH * src->internalW *
        //                                   4, _src.ptr(0, 0));
        //             GL::glGetTextureImage(dst->texture, 0, GL_BGRA,
        //             GL_UNSIGNED_BYTE,
        //                                   dst->internalH * dst->internalW *
        //                                   4, _dst.ptr(0, 0));
        //             dst = dst;
        //         }
        // #endif
    }

    const char *GetName() override { return "OpenGL"; }
    bool IsSoftware() override { return false; }
    bool GetRenderStat(unsigned int &drawCount, uint64_t &vmemsize) override {
        drawCount = _drawCount;
        _drawCount = 0;
        vmemsize = _totalVMemSize;

        return true;
    }

    bool GetTextureStat(iTVPTexture2D *texture, uint64_t &vmemsize) override {
        if(!texture) {
            vmemsize = 0;
            return false;
        }
        vmemsize =
            texture->GetInternalWidth() * texture->GetInternalHeight() * 4;
        return true;
    }

    // dst x Tex1 x ... x TexN -> dst
    // For a look at a driver that draws nothing (KRKR2_glcheck=1): what GL says after a draw that reads a copy of its target
    static void _TellDraw(tTVPOGLRenderMethod *method, tTVPOGLTexture2D *tar, const std::vector<GLVertexInfo> &from, const tTVPRect &rc) {
        const GLenum error = glGetError(), whole = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        GLint program = 0, fbo = 0, view[4] = {};
        glGetIntegerv(GL_CURRENT_PROGRAM, &program), glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo), glGetIntegerv(GL_VIEWPORT, view);
        unsigned char middle[4] = {};
        glReadPixels(view[0] + view[2] / 2, view[1] + view[3] / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, middle);
        std::string more;
        for(size_t i = 0; i < from.size(); ++i) {
            GLint bound = 0;
            glActiveTexture(GL_TEXTURE0 + (GLenum)i), glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
            more += fmt::format(" [{}: texture {} bound {} attribute {} size {}x{} from {:.3f},{:.3f} to {:.3f},{:.3f}]", i, from[i].tex->texture, bound, method->GetTexCoordAttr((unsigned int)i),
                                from[i].tex->internalW, from[i].tex->internalH, from[i].vtx[0], from[i].vtx[1], from[i].vtx[10], from[i].vtx[11]);
        }
        spdlog::info("glcheck: {} error 0x{:x} framebuffer 0x{:x} program {} of {} fbo {} target {} view {},{} {}x{} rect {},{} {}x{} middle {},{},{},{} position {}{}", method->GetName(), error, whole, program,
                     method->program, fbo, tar->texture, view[0], view[1], view[2], view[3], rc.left, rc.top, rc.get_width(), rc.get_height(), middle[0], middle[1], middle[2], middle[3], method->GetPosAttr(), more);
    }

    void OperateRect(iTVPRenderMethod *_method, iTVPTexture2D *_tar,
                     iTVPTexture2D *reftar, const tTVPRect &rctar,
                     const tRenderTexRectArray &textures) override {
        ++_drawCount;
        tTVPOGLRenderMethod *method = (tTVPOGLRenderMethod *)_method;
        tTVPOGLTexture2D *tar = (tTVPOGLTexture2D *)_tar;
        if(reftar == _tar)
            reftar = nullptr;
        if(method->CustomProc &&
           method->CustomProc(method, tar, (tTVPOGLTexture2D *)reftar, &rctar,
                              textures)) {
            return;
        }
        if(reftar)
            static_cast<tTVPOGLTexture2D *>(reftar)->SyncPixel();

        std::vector<GLVertexInfo> texlist;
        texlist.resize(textures.size() + (method->tar_as_src ? 1 : 0));
        for(unsigned int i = 0; i < textures.size(); ++i) {
            tTVPOGLTexture2D *tex = (tTVPOGLTexture2D *)(textures[i].first);
            tex->SyncPixel();
            GLVertexInfo &texitem = texlist[i];
            if(/*_duplicateTargetTexture &&*/ tex == tar) {
                tTVPOGLTexture2D *newtex;
                tTVPRect rc = textures[i].second;
                if(reftar) {
                    newtex = (tTVPOGLTexture2D *)reftar;
                } else if(rc.get_width() >= 0 && rc.get_height() >= 0) {
                    newtex = GetTempTexture2D(tex, rc);
                    rc.set_offsets(0, 0);
                } else {
                    tTVPRect rcsrc(rc);
                    tjs_int w = rc.get_width(), h = rc.get_height();
                    if(w < 0) {
                        std::swap(rcsrc.left, rcsrc.right);
                        rc.right = 0;
                        rc.left = -w;
                    }
                    if(h < 0) {
                        std::swap(rcsrc.top, rcsrc.bottom);
                        rc.bottom = 0;
                        rc.top = -h;
                    }
                    newtex = GetTempTexture2D(tex, rcsrc);
                }
                newtex->ApplyVertex(texitem, rc);
            } else {
                tex->ApplyVertex(texitem, textures[i].second);
            }
        }
        tar->SyncPixel();
        if(method->tar_as_src) {
            tTVPOGLTexture2D *tex = tar;
            GLVertexInfo &texitem = texlist.back();
            //		if (_duplicateTargetTexture)
            {
                tTVPOGLTexture2D *newtex;
                tTVPRect rc = rctar;
                if(reftar) {
                    newtex = (tTVPOGLTexture2D *)reftar;
                } else {
                    newtex = GetTempTexture2D(tex, rc);
#ifdef _DEBUG
                    if(!newtex) {
                        tex->GetScanLineForRead(0);
                        tex = newtex;
                        tex->GetScanLineForRead(0);
                    }
#endif
                    rc.set_offsets(0, 0);
                }
                newtex->ApplyVertex(texitem, rc);
                // 			} else {
                // 				tex->ApplyVertex(texitem,
                // rctar);
            }
        }
        // if (!method->CustomProc ||
        // !(method->*(method->CustomProc))(tar, rctar, texlist)) {
        // float tw = (float)tar->internalW, th =
        // (float)tar->internalH;
        static const GLfloat minx = -1, //(GLfloat)rctar.left / tw,
            maxx = 1, //(GLfloat)rctar.right / tw,
            miny = -1, //(GLfloat)rctar.top / th,
            maxy = 1; //(GLfloat)rctar.bottom / th;
        static const GLfloat vertices[12] = { minx, miny, maxx,
                                              miny, minx, maxy,

                                              maxx, miny, minx,
                                              maxy, maxx, maxy };
        method->Apply();
        tar->AsTarget();
        glViewport(rctar.left * tar->_scaleW, rctar.top * tar->_scaleH,
                   rctar.get_width() * tar->_scaleW,
                   rctar.get_height() * tar->_scaleH);
        int VA_flag = 1 << method->GetPosAttr();
        for(unsigned int i = 0; i < texlist.size(); ++i) {
            VA_flag |= 1 << method->GetTexCoordAttr(i);
        }
        krkr::gl::EnableVertexAttribs(VA_flag);
        glVertexAttribPointer(method->GetPosAttr(), 2, GL_FLOAT, GL_FALSE, 0,
                              vertices);
        for(unsigned int i = 0; i < texlist.size(); ++i) {
            method->ApplyTexture(i, texlist[i]);
        }
        ++TVPDrawCalls;
        glDrawArrays(GL_TRIANGLES, 0, 6);
        //}
        if(method->tar_as_src && PERF_SWITCH("glcheck", 0)) _TellDraw(method, tar, texlist, rctar);
        method->onFinish();
        CHECK_GL_ERROR_DEBUG();
        // #ifdef _DEBUG
        //         static bool check = false;
        //         if(check) {
        //             cv::Mat *_src[3] = { nullptr };
        //             for(unsigned int i = 0; i < texlist.size(); ++i) {
        //                 _src[i] = new cv::Mat(texlist[i].tex->internalH,
        //                                       texlist[i].tex->internalW,
        //                                       CV_8UC4);
        //                 GL::glGetTextureImage(
        //                     texlist[i].tex->texture, 0, GL_BGRA,
        //                     GL_UNSIGNED_BYTE, texlist[i].tex->internalH *
        //                     texlist[i].tex->internalW * 4, _src[i]->ptr(0,
        //                     0));
        //             }
        //             cv::Mat _tar(tar->internalH, tar->internalW, CV_8UC4);
        //             cv::Mat _stencil(tar->internalH, tar->internalW, CV_8U);
        //             GL::glGetTextureImage(tar->texture, 0, GL_BGRA,
        //             GL_UNSIGNED_BYTE,
        //                                   tar->internalH * tar->internalW *
        //                                   4, _tar.ptr(0, 0));
        //             if(glIsEnabled(GL_STENCIL_TEST)) {
        //                 glReadPixels(0, 0, tar->internalW, tar->internalH,
        //                              GL_STENCIL_INDEX, GL_UNSIGNED_BYTE,
        //                              _stencil.ptr(0, 0));
        //             }
        //             tar = tar;
        //             for(unsigned int i = 0; i < texlist.size(); ++i) {
        //                 delete _src[i];
        //             }
        //         }
        // #endif
    }

    // src x dst -> tar todo: OperateTriangles
    void OperateTriangles(iTVPRenderMethod *_method, int nTriangles,
                          iTVPTexture2D *_tar, iTVPTexture2D *reftar,
                          const tTVPRect &rcclip, const tTVPPointD *_pttar,
                          const tRenderTexQuadArray &textures) override {
        DrawTriangles(_method, nTriangles * 3, nullptr, 0, _tar, reftar, rcclip, _pttar, textures);
    }
    void OperateIndexedTriangles(iTVPRenderMethod *_method, int nPoints, const tjs_uint16 *index, int nIndex,
                                 iTVPTexture2D *_tar, iTVPTexture2D *reftar, const tTVPRect &rcclip,
                                 const tTVPPointD *_pttar, const tRenderTexQuadArray &textures) override {
        DrawTriangles(_method, nPoints, index, nIndex, _tar, reftar, rcclip, _pttar, textures);
    }

    // index: which of the points make the triangles, three for each. Without it they lie in this order.
    void DrawTriangles(iTVPRenderMethod *_method, int ptcount, const tjs_uint16 *index, int nIndex,
                       iTVPTexture2D *_tar, iTVPTexture2D *reftar, const tTVPRect &rcclip,
                       const tTVPPointD *_pttar, const tRenderTexQuadArray &textures) {
        ++_drawCount;
        tTVPOGLRenderMethod *method = (tTVPOGLRenderMethod *)_method;
        tTVPOGLTexture2D *tar = (tTVPOGLTexture2D *)_tar;
        if(_tar == reftar)
            reftar = nullptr;
        if(reftar)
            static_cast<tTVPOGLTexture2D *>(reftar)->SyncPixel();

        // kept, so that the memory of the last call is used again
        static std::vector<GLVertexInfo> texlist;
        static std::vector<GLfloat> pttar;
        texlist.resize(textures.size() + (method->tar_as_src ? 1 : 0));
        for(unsigned int i = 0; i < textures.size(); ++i) {
            tTVPOGLTexture2D *tex = (tTVPOGLTexture2D *)(textures[i].first);
            tex->SyncPixel();
            GLVertexInfo &texitem = texlist[i];
            if(/*_duplicateTargetTexture &&*/ tex == tar) {
                tTVPOGLTexture2D *newtex;
                if(reftar)
                    newtex = (tTVPOGLTexture2D *)reftar;
                else {
                    newtex = GetTempTexture2D(
                        tex, tTVPRect(0, 0, tex->GetWidth(), tex->GetHeight()));
                }
                newtex->ApplyVertex(texitem, textures[i].second, ptcount);
            } else {
                tex->ApplyVertex(texitem, textures[i].second, ptcount);
            }
        }
        if(method->tar_as_src) {
            tTVPOGLTexture2D *tex = tar;
            GLVertexInfo &texitem = texlist.back();
            {
                if(reftar) {
                    static_cast<tTVPOGLTexture2D *>(reftar)->ApplyVertex(
                        texitem, _pttar, ptcount);
                } else {
                    double l = rcclip.right, t = rcclip.bottom, r = rcclip.left,
                           b = rcclip.top;
                    for(int i = 0; i < ptcount; ++i) {
                        const tTVPPointD &pt = _pttar[i];
                        if(pt.x < l)
                            l = pt.x;
                        if(pt.x > r)
                            r = pt.x;
                        if(pt.y < t)
                            t = pt.y;
                        if(pt.y > b)
                            b = pt.y;
                    }
                    tTVPRect rc(l, t, std::ceil(r), std::ceil(b));
                    if(!TVPIntersectRect(&rc, rcclip, rc)) {
                        // nothing to draw
                        return;
                    }
                    l = rc.left;
                    t = rc.top;
                    tTVPOGLTexture2D *newtex = GetTempTexture2D(tex, rc);
                    std::vector<tTVPPointD> pttar;
                    pttar.reserve(ptcount);
                    for(int i = 0; i < ptcount; ++i) {
                        pttar.emplace_back(
                            tTVPPointD{ _pttar[i].x - l, _pttar[i].y - t });
                    }
                    newtex->ApplyVertex(texitem, &pttar.front(), ptcount);
                }
            }
        }
        float rcw = rcclip.get_width(), rch = rcclip.get_height();
        float rcl = rcclip.left, rct = rcclip.top;
        pttar.resize(ptcount * 2);
        for(int i = 0; i < ptcount; ++i) {
            pttar[i * 2 + 0] =
                (((GLfloat)_pttar[i].x - rcl) / rcw - 0.5f) * 2.f;
            pttar[i * 2 + 1] =
                (((GLfloat)_pttar[i].y - rct) / rch - 0.5f) * 2.f;
        }
        rcw *= tar->_scaleW;
        rch *= tar->_scaleH;
        rcl *= tar->_scaleW;
        rct *= tar->_scaleH;
        tar->AsTarget();
        glViewport(rcl, rct, rcw, rch);
        CHECK_GL_ERROR_DEBUG();
        //		if (tar->GetWidth() == rcclip.get_width() &&
        // tar->GetHeight() == rcclip.get_height()) {
        // 			GLfloat oldClearColor[4] = { 0.0f };
        // 			glGetFloatv(GL_COLOR_CLEAR_VALUE,
        // oldClearColor); 			glClearColor(0.f, 0.f, 0.f,
        // 0.f); 			glClear(GL_COLOR_BUFFER_BIT);
        // glClearColor(oldClearColor[0], oldClearColor[1],
        // oldClearColor[2], oldClearColor[3]); 		} else {
        // static tTVPOGLRenderMethod* _method =
        // static_cast<tTVPOGLRenderMethod*>(GetRenderMethod("FillARGB"));
        // static int _id = _method->EnumParameterID("color");
        // 			_method->SetParameterColor4B(_id, 0);
        // 			krkr::gl::EnableVertexAttribs(1 <<
        // _method->GetPosAttr()); 			_method->Apply();
        // static const GLfloat 				minx = -1,
        // maxx = 1, 				miny = -1,
        // maxy = 1; 			static const GLfloat vertices[8] = {
        // minx, miny, 				maxx, miny,
        // minx, maxy, 				maxx, maxy
        // 			};
        // 			glVertexAttribPointer(method->GetPosAttr(), 2,
        // GL_FLOAT, GL_FALSE, 0, vertices);
        // glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        // CHECK_GL_ERROR_DEBUG();
        // 		}

        method->Apply();
        int VA_flag = 1 << method->GetPosAttr();
        for(unsigned int i = 0; i < texlist.size(); ++i) {
            VA_flag |= 1 << method->GetTexCoordAttr(i);
        }
        krkr::gl::EnableVertexAttribs(VA_flag);
        glVertexAttribPointer(method->GetPosAttr(), 2, GL_FLOAT, GL_FALSE, 0,
                              &pttar.front());
        CHECK_GL_ERROR_DEBUG();

        for(unsigned int i = 0; i < texlist.size(); ++i) {
            // tex->SyncPixel();
            method->ApplyTexture(i, texlist[i]);
        }
        ++TVPDrawCalls;
        TVPVertexBytes += 8ull * ptcount * (1 + texlist.size()) + 2ull * nIndex;
        if(index)
            glDrawElements(GL_TRIANGLES, nIndex, GL_UNSIGNED_SHORT, index);
        else
            glDrawArrays(GL_TRIANGLES, 0, ptcount);
        method->onFinish();
        CHECK_GL_ERROR_DEBUG();
        // #ifdef _DEBUG
        //         static bool check = false;
        //         if(check) {
        //             cv::Mat *_src[3] = { nullptr };
        //             for(unsigned int i = 0; i < texlist.size(); ++i) {
        //                 _src[i] = new cv::Mat(texlist[i].tex->internalH,
        //                                       texlist[i].tex->internalW,
        //                                       CV_8UC4);
        //                 GL::glGetTextureImage(
        //                     texlist[i].tex->texture, 0, GL_BGRA,
        //                     GL_UNSIGNED_BYTE, texlist[i].tex->internalH *
        //                     texlist[i].tex->internalW * 4, _src[i]->ptr(0,
        //                     0));
        //             }
        //             cv::Mat _tar(tar->internalH, tar->internalW, CV_8UC4);
        //             cv::Mat _stencil(tar->internalH, tar->internalW, CV_8U);
        //             GL::glGetTextureImage(tar->texture, 0, GL_BGRA,
        //             GL_UNSIGNED_BYTE,
        //                                   tar->internalH * tar->internalW *
        //                                   4, _tar.ptr(0, 0));
        //             if(glIsEnabled(GL_STENCIL_TEST)) {
        //                 glReadPixels(0, 0, tar->internalW, tar->internalH,
        //                              GL_STENCIL_INDEX, GL_UNSIGNED_BYTE,
        //                              _stencil.ptr(0, 0));
        //             }
        //             tar = tar;
        //             for(unsigned int i = 0; i < texlist.size(); ++i) {
        //                 delete _src[i];
        //             }
        //         }
        // #endif
    }

    class tTVPOGLRenderMethod_Perspective : public tTVPOGLRenderMethod_Script {
    public:
        int id_Matrix;

        void Rebuild() override {
        uniformsOf = 0;
            program =
                CombineProgram(GetVertShader(m_nTex, m_bESSL3),
                               CompileShader(GL_FRAGMENT_SHADER, m_strScript));
            krkr::gl::UseProgram(program);
            std::string tex("tex");
            std::string coord("a_texCoord");
            for(int i = 0; i < m_nTex; ++i) {
                char sCounter[8];
                sprintf(sCounter, "%d", i);
                int loc =
                    glGetUniformLocation(program, (tex + sCounter).c_str());
                glUniform1i(loc, i);
                loc = glGetAttribLocation(program, (coord + sCounter).c_str());
                tex_coord_attr_location.push_back(loc);
            }
            pos_attr_location = glGetAttribLocation(program, "a_position");
            id_Matrix = EnumParameterID("M");
        }

        void ApplyTexture(unsigned int i, const GLVertexInfo &info) override {
            info.tex->Bind(i);
            // glVertexAttribPointer(GetTexCoordAttr(i), 2, GL_FLOAT,
            // GL_FALSE, 0, &info.vtx.front());
        }

        void ApplyMatrix(const float *mtx /*3x3*/) {
            krkr::gl::UseProgram(program);
            glUniformMatrix3fv(id_Matrix, 1, GL_FALSE, mtx);
        }
    };

    void OperatePerspective(iTVPRenderMethod *_method, int nQuads,
                            iTVPTexture2D *_tar, iTVPTexture2D *reftar,
                            const tTVPRect &rcclip,
                            const tTVPPointD *_pttar /*quad{lt,rt,lb,rb}*/,
                            const tRenderTexQuadArray &textures) override {
        ++_drawCount;
        tTVPOGLTexture2D *tar = (tTVPOGLTexture2D *)_tar;

        tTVPOGLRenderMethod_Perspective *method =
            (tTVPOGLRenderMethod_Perspective *)_method;

        const tTVPPointD *dstpt = _pttar;
        const tTVPPointD *srcpt = textures[0].second;
        float tw = textures[0].first->GetInternalWidth(),
              th = textures[0].first->GetInternalHeight();
        float dw = _tar->GetInternalWidth(), dh = _tar->GetInternalHeight();

        for(int i = 0; i < nQuads; ++i) {
            cv::Point2f pts_src[] = {
                cv::Point2f(srcpt[0].x / tw, srcpt[0].y / th),
                cv::Point2f((srcpt[1].x + 1) / tw, srcpt[1].y / th),
                cv::Point2f((srcpt[3].x + 1) / tw, (srcpt[3].y + 1) / th),
                cv::Point2f(srcpt[2].x / tw, (srcpt[2].y + 1) / th)
            };
            cv::Point2f pts_dst[] = { cv::Point2f(dstpt[0].x * tar->_scaleW,
                                                  dstpt[0].y * tar->_scaleH),
                                      cv::Point2f(dstpt[1].x * tar->_scaleW,
                                                  dstpt[1].y * tar->_scaleH),
                                      cv::Point2f(dstpt[3].x * tar->_scaleW,
                                                  dstpt[3].y * tar->_scaleH),
                                      cv::Point2f(dstpt[2].x * tar->_scaleW,
                                                  dstpt[2].y * tar->_scaleH) };

            cv::Mat perspective_matrix =
                cv::getPerspectiveTransform(pts_dst, pts_src);
            if(perspective_matrix.elemSize1() == 4) { // float
                method->ApplyMatrix((float *)perspective_matrix.ptr());
            } else {
                float mtx[9];
                double *ptr = perspective_matrix.ptr<double>();
                for(int i = 0; i < 9; ++i) {
                    mtx[i] = ptr[i];
                }
                method->ApplyMatrix(mtx);
            }

            // pass to OperateTriangles
            tTVPPointD pttar[6] =
                {
                    dstpt[0], // 左上
                    dstpt[1], // 右上
                    dstpt[2], // 左下

                    dstpt[1], // 右上
                    dstpt[2], // 左下
                    dstpt[3], // 右下
                },
                       pttex[6] = {srcpt[0], srcpt[1], srcpt[2],

                                   srcpt[1], srcpt[2], srcpt[3]};

            *(tTVPPointD **)&textures[0].second = &pttex[0];

            dstpt += 4;
            srcpt += 4;

            OperateTriangles(method, nQuads * 2, _tar, reftar, rcclip,
                             &pttar[0], textures);
        }
    }

    void BeginStencil(iTVPTexture2D *reftex) override {
        if(_CurrentFBOValid && _CurrentRenderTarget) {
            _stencilTarget = _CurrentRenderTarget;
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &_prevRenderBuffer);
            glBindRenderbuffer(GL_RENDERBUFFER, _stencil_FBO);
            bool recreateRenderBuffer = false;
            unsigned int w = reftex->GetInternalWidth(),
                         h = reftex->GetInternalHeight();
            if(_stencilBufferW != w) {
                _stencilBufferW = w;
                recreateRenderBuffer = true;
            }
            if(_stencilBufferH != h) {
                _stencilBufferH = h;
                recreateRenderBuffer = true;
            }
            if(recreateRenderBuffer) {
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
                                      _stencilBufferW, _stencilBufferH);
            }
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                      GL_RENDERBUFFER, _stencil_FBO);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                                      GL_RENDERBUFFER, _stencil_FBO);
            CHECK_GL_ERROR_DEBUG();
        }
    }

    void EndStencil() override {
        glDisable(GL_STENCIL_TEST);
        if(!_stencilTarget)
            return;
        TVPSetRenderTarget(_stencilTarget);
        _stencilTarget = 0;
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                  GL_RENDERBUFFER, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, 0);
        glBindRenderbuffer(GL_RENDERBUFFER, _prevRenderBuffer);
        CHECK_GL_ERROR_DEBUG();
    }

    void SetRenderTarget(iTVPTexture2D *target) override {
        static_cast<tTVPOGLTexture2D *>(target)->AsTarget();
    }
};

REGISTER_RENDERMANAGER(TVPRenderManager_OpenGL, opengl);

// Explicit registration function to force linker to include this translation unit
// (static library dead-stripping would otherwise discard the auto-register global)
void TVPForceRegisterOpenGLRenderManager() {
    // intentionally empty – the REGISTER_RENDERMANAGER static initializer above
    // does the real work; this function just needs to be referenced from another TU.
}
