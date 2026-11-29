#include "nisaba/compositor/egl_context.hpp"
#include "nisaba/compositor/log.hpp"

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <cstdio>
#include <sstream>

namespace nisaba::compositor {

namespace {

#ifndef EGL_PLATFORM_GBM_KHR
#define EGL_PLATFORM_GBM_KHR 0x31D7
#endif

#ifndef EGL_PLATFORM_X11_KHR
#define EGL_PLATFORM_X11_KHR 0x31D5
#endif

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT 0x00000040
#endif

#ifndef EGL_CONTEXT_MAJOR_VERSION
#define EGL_CONTEXT_MAJOR_VERSION 0x3098
#endif

#ifndef EGL_CONTEXT_MINOR_VERSION
#define EGL_CONTEXT_MINOR_VERSION 0x30FB
#endif

#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION 0x821B
#endif

#ifndef GL_MINOR_VERSION
#define GL_MINOR_VERSION 0x821C
#endif

#ifndef GL_MAX_COLOR_ATTACHMENTS
#define GL_MAX_COLOR_ATTACHMENTS 0x8CDF
#endif

#ifndef GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS
#define GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS 0x90EB
#endif

#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif

#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif

#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif

typedef EGLDisplay (*PFNEGLGETPLATFORMDISPLAYEXTPROC)(EGLenum platform, void *native_display, const EGLint *attrib_list);

EGLConfig chooseBestEglConfig(EGLDisplay display, EGLint surfaceType) {
    const EGLint configAttribsEs3[] = {
        EGL_SURFACE_TYPE, surfaceType,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE,
    };

    EGLConfig config = nullptr;
    EGLint numConfigs = 0;
    if (eglChooseConfig(display, configAttribsEs3, &config, 1, &numConfigs) && numConfigs > 0) {
        return config;
    }

    const EGLint configAttribsEs2[] = {
        EGL_SURFACE_TYPE, surfaceType,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE,
    };
    if (eglChooseConfig(display, configAttribsEs2, &config, 1, &numConfigs) && numConfigs > 0) {
        return config;
    }

    return nullptr;
}

EGLContext createBestEglContext(EGLDisplay display, EGLConfig config) {
    struct VersionAttempt {
        EGLint major;
        EGLint minor;
        bool useMinor;
    };
    static constexpr VersionAttempt kAttempts[] = {
        {3, 2, true},
        {3, 1, true},
        {3, 0, true},
        {3, 0, false},
        {2, 0, false},
    };

    for (const auto& attempt : kAttempts) {
        EGLContext ctx = EGL_NO_CONTEXT;
        if (attempt.useMinor) {
            const EGLint attribs[] = {
                EGL_CONTEXT_MAJOR_VERSION, attempt.major,
                EGL_CONTEXT_MINOR_VERSION, attempt.minor,
                EGL_NONE,
            };
            ctx = eglCreateContext(display, config, EGL_NO_CONTEXT, attribs);
        } else {
            const EGLint attribs[] = {
                EGL_CONTEXT_CLIENT_VERSION, attempt.major,
                EGL_NONE,
            };
            ctx = eglCreateContext(display, config, EGL_NO_CONTEXT, attribs);
        }
        if (ctx != EGL_NO_CONTEXT) {
            logInfo("EglContext: Created OpenGL ES {}.{} context", attempt.major, attempt.minor);
            return ctx;
        }
    }
    return EGL_NO_CONTEXT;
}

bool testFloatColorAttachmentRenderable(GLint internalFormat, GLenum type) {
    while (glGetError() != GL_NO_ERROR) {}
    GLuint tex = 0;
    GLuint fbo = 0;
    glGenTextures(1, &tex);
    glGenFramebuffers(1, &fbo);
    if (!tex || !fbo) {
        if (tex) glDeleteTextures(1, &tex);
        if (fbo) glDeleteFramebuffers(1, &fbo);
        return false;
    }

    GLint prevTex = 0;
    GLint prevFbo = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, 4, 4, 0, GL_RGBA, type, nullptr);

    bool ok = (glGetError() == GL_NO_ERROR);
    if (ok) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        ok = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &tex);
    while (glGetError() != GL_NO_ERROR) {}
    return ok;
}

} // namespace

std::shared_ptr<EglContext> EglContext::create(std::shared_ptr<GbmDevice> device) {
    if (!device || !device->raw()) {
        logError("EglContext::create: Invalid GbmDevice");
        return nullptr;
    }

    EGLDisplay display = EGL_NO_DISPLAY;
    auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));

    if (getPlatformDisplay) {
        display = getPlatformDisplay(EGL_PLATFORM_GBM_KHR, device->raw(), nullptr);
    }
    if (display == EGL_NO_DISPLAY) {
        display = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(device->raw()));
    }

    if (display == EGL_NO_DISPLAY) {
        logError("EglContext::create: Failed to get EGLDisplay from GBM device");
        return nullptr;
    }

    EGLint major = 0, minor = 0;
    if (!eglInitialize(display, &major, &minor)) {
        logError("EglContext::create: Failed to initialize EGLDisplay (error 0x{:04x})", eglGetError());
        return nullptr;
    }

    logInfo("EGL initialized: version {}.{}", major, minor);

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        logError("EglContext::create: Failed to bind OpenGL ES API");
        eglTerminate(display);
        return nullptr;
    }

    EGLConfig config = chooseBestEglConfig(display, EGL_WINDOW_BIT);
    if (!config) {
        logError("EglContext::create: Failed to choose EGLConfig");
        eglTerminate(display);
        return nullptr;
    }

    EGLContext context = createBestEglContext(display, config);
    if (context == EGL_NO_CONTEXT) {
        logError("EglContext::create: Failed to create EGLContext (error 0x{:04x})", eglGetError());
        eglTerminate(display);
        return nullptr;
    }

    auto eglCtx = std::make_shared<EglContext>(std::move(device), display, context, config);
    logInfo("Sovereign EGLContext created successfully!");
    return eglCtx;
}

std::shared_ptr<EglContext> EglContext::createAuto() {
    auto device = GbmDevice::createAuto();
    if (!device) return nullptr;
    return create(std::move(device));
}

std::shared_ptr<EglContext> EglContext::createForX11(void* x11Display) {
    if (!x11Display) return nullptr;

    EGLDisplay display = EGL_NO_DISPLAY;
    auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));

    if (getPlatformDisplay) {
        display = getPlatformDisplay(EGL_PLATFORM_X11_KHR, x11Display, nullptr);
    }
    if (display == EGL_NO_DISPLAY) {
        display = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(x11Display));
    }

    if (display == EGL_NO_DISPLAY) {
        logError("EglContext::createForX11: Failed to get EGLDisplay from X11 display");
        return nullptr;
    }

    EGLint major = 0, minor = 0;
    if (!eglInitialize(display, &major, &minor)) {
        logError("EglContext::createForX11: Failed to initialize EGLDisplay (error 0x{:04x})", eglGetError());
        return nullptr;
    }

    logInfo("EGL (X11) initialized: version {}.{}", major, minor);

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        logError("EglContext::createForX11: Failed to bind OpenGL ES API");
        eglTerminate(display);
        return nullptr;
    }

    EGLConfig config = chooseBestEglConfig(display, EGL_WINDOW_BIT);
    if (!config) {
        logError("EglContext::createForX11: Failed to choose EGLConfig");
        eglTerminate(display);
        return nullptr;
    }

    EGLContext context = createBestEglContext(display, config);
    if (context == EGL_NO_CONTEXT) {
        logError("EglContext::createForX11: Failed to create EGLContext (error 0x{:04x})", eglGetError());
        eglTerminate(display);
        return nullptr;
    }

    auto eglCtx = std::make_shared<EglContext>(nullptr, display, context, config);
    logInfo("Sovereign X11 EGLContext created successfully!");
    return eglCtx;
}

std::shared_ptr<EglContext> EglContext::createSurfaceless() {
    auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));

    EGLDisplay display = EGL_NO_DISPLAY;
    if (getPlatformDisplay) {
        display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    }
    if (display == EGL_NO_DISPLAY) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    }
    if (display == EGL_NO_DISPLAY) {
        logError("EglContext::createSurfaceless: Failed to get surfaceless EGLDisplay");
        return nullptr;
    }

    EGLint major = 0, minor = 0;
    if (!eglInitialize(display, &major, &minor)) {
        logError("EglContext::createSurfaceless: eglInitialize failed (0x{:04x})", eglGetError());
        return nullptr;
    }

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        eglTerminate(display);
        return nullptr;
    }

    EGLConfig config = chooseBestEglConfig(display, EGL_PBUFFER_BIT);
    if (!config) {
        config = chooseBestEglConfig(display, EGL_WINDOW_BIT);
    }
    EGLContext context = createBestEglContext(display, config);
    if (context == EGL_NO_CONTEXT) {
        eglTerminate(display);
        return nullptr;
    }

    return std::make_shared<EglContext>(nullptr, display, context, config);
}

EglContext::EglContext(std::shared_ptr<GbmDevice> device, EGLDisplay display, EGLContext context, EGLConfig config)
    : m_device(std::move(device)), m_display(display), m_context(context), m_config(config) {
    const char* extStr = eglQueryString(m_display, EGL_EXTENSIONS);
    if (extStr) {
        std::istringstream stream(extStr);
        std::string ext;
        while (stream >> ext) {
            m_extensions.insert(ext);
        }
    }
}

EglContext::~EglContext() {
    if (m_display != EGL_NO_DISPLAY) {
        eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (m_context != EGL_NO_CONTEXT) {
            eglDestroyContext(m_display, m_context);
            m_context = EGL_NO_CONTEXT;
        }
        eglTerminate(m_display);
        m_display = EGL_NO_DISPLAY;
    }
}

bool EglContext::makeCurrent(EGLSurface drawSurface) {
    if (m_display == EGL_NO_DISPLAY || m_context == EGL_NO_CONTEXT) return false;
    EGLSurface surf = (drawSurface != EGL_NO_SURFACE) ? drawSurface : EGL_NO_SURFACE;
    if (eglMakeCurrent(m_display, surf, surf, m_context) != EGL_TRUE) {
        return false;
    }
    if (!m_caps.probed) {
        probeGlCapabilities();
    }
    return true;
}

void EglContext::clearCurrent() {
    if (m_display != EGL_NO_DISPLAY) {
        eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
}

void EglContext::swapBuffers(EGLSurface surface) {
    if (m_display != EGL_NO_DISPLAY && surface != EGL_NO_SURFACE) {
        if (!eglSwapBuffers(m_display, surface)) {
            logError("eglSwapBuffers failed: 0x{:04x}", eglGetError());
        }
    }
}

void EglContext::setSwapInterval(int interval) {
    if (m_display != EGL_NO_DISPLAY) {
        eglSwapInterval(m_display, interval);
    }
}

EGLSurface EglContext::createWindowSurface(uintptr_t nativeWindow) {
    if (m_display == EGL_NO_DISPLAY || !m_config) return EGL_NO_SURFACE;
    return eglCreateWindowSurface(m_display, m_config, reinterpret_cast<EGLNativeWindowType>(nativeWindow), nullptr);
}

void EglContext::destroySurface(EGLSurface surface) {
    if (m_display != EGL_NO_DISPLAY && surface != EGL_NO_SURFACE) {
        eglDestroySurface(m_display, surface);
    }
}

bool EglContext::hasExtension(std::string_view extension) const noexcept {
    return m_extensions.contains(std::string(extension));
}

bool EglContext::hasGlExtension(std::string_view extension) const noexcept {
    return m_glExtensions.contains(std::string(extension));
}

void* EglContext::getProcAddress(const char* name) const noexcept {
    return reinterpret_cast<void*>(eglGetProcAddress(name));
}

const GlCapabilities& EglContext::probeGlCapabilities() {
    if (m_caps.probed) return m_caps;

    while (glGetError() != GL_NO_ERROR) {}
    GLint maj = 0, min = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &maj);
    glGetIntegerv(GL_MINOR_VERSION, &min);
    if (glGetError() != GL_NO_ERROR || maj <= 0) {
        const char* verStr = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        if (verStr) {
            std::sscanf(verStr, "OpenGL ES %d.%d", &maj, &min);
        }
        if (maj <= 0) {
            maj = 2;
            min = 0;
        }
    }

    m_caps.glMajor = maj;
    m_caps.glMinor = min;

    m_glExtensions.clear();
    const char* glExts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (glExts) {
        std::istringstream stream(glExts);
        std::string ext;
        while (stream >> ext) {
            m_glExtensions.insert(ext);
        }
    }

    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m_caps.maxTextureSize);
    if (maj >= 3) {
        glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &m_caps.maxColorAttachments);
    } else {
        m_caps.maxColorAttachments = 1;
    }

    m_caps.hasTransformFeedback = (maj >= 3);
    m_caps.hasTexture3D = (maj >= 3) || hasGlExtension("GL_OES_texture_3D");
    m_caps.hasDrawBuffers = (maj >= 3) || hasGlExtension("GL_EXT_draw_buffers");
    m_caps.hasVertexArrayObject = (maj >= 3) || hasGlExtension("GL_OES_vertex_array_object");
    m_caps.hasIndexedDrawBuffers = (maj > 3 || (maj == 3 && min >= 2)) ||
                                   hasGlExtension("GL_OES_draw_buffers_indexed") ||
                                   hasGlExtension("GL_EXT_draw_buffers_indexed");

    const bool hasComputeProcs =
        (eglGetProcAddress("glDispatchCompute") != nullptr) &&
        (eglGetProcAddress("glBindImageTexture") != nullptr) &&
        (eglGetProcAddress("glMemoryBarrier") != nullptr);
    m_caps.hasComputeShaders = ((maj > 3) || (maj == 3 && min >= 1)) && hasComputeProcs;
    if (m_caps.hasComputeShaders) {
        glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &m_caps.maxComputeWorkGroupInvocations);
    }

    const bool halfFloatExt = hasGlExtension("GL_EXT_color_buffer_half_float") ||
                              hasGlExtension("GL_EXT_color_buffer_float");
    const bool floatExt = hasGlExtension("GL_EXT_color_buffer_float");
    m_caps.hasColorBufferHalfFloat = (maj >= 3 && halfFloatExt) &&
                                     testFloatColorAttachmentRenderable(GL_RGBA16F, GL_HALF_FLOAT);
    m_caps.hasColorBufferFloat = (maj >= 3 && floatExt) &&
                                 testFloatColorAttachmentRenderable(GL_RGBA32F, GL_FLOAT);

    while (glGetError() != GL_NO_ERROR) {}
    m_caps.probed = true;

    logInfo("EglContext GL capabilities: ES {}.{}, compute={}, fp16={}, fp32={}, indexedBlend={}, maxMRT={}, maxTex={}",
            m_caps.glMajor, m_caps.glMinor, m_caps.hasComputeShaders,
            m_caps.hasColorBufferHalfFloat, m_caps.hasColorBufferFloat,
            m_caps.hasIndexedDrawBuffers, m_caps.maxColorAttachments, m_caps.maxTextureSize);
    return m_caps;
}

} // namespace nisaba::compositor
