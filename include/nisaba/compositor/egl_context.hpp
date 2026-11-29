#pragma once

#include "nisaba/compositor/gbm_device.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>

namespace nisaba::compositor {

/**
 * @brief Probed OpenGL ES runtime capabilities for the active EGLContext.
 */
struct GlCapabilities {
    int glMajor{0};
    int glMinor{0};
    bool hasComputeShaders{false};
    bool hasColorBufferHalfFloat{false};
    bool hasColorBufferFloat{false};
    bool hasIndexedDrawBuffers{false};
    bool hasTransformFeedback{false};
    bool hasTexture3D{false};
    bool hasDrawBuffers{false};
    bool hasVertexArrayObject{false};
    int maxColorAttachments{1};
    int maxTextureSize{0};
    int maxComputeWorkGroupInvocations{0};
    bool probed{false};
};

/**
 * @brief Sovereign EGL Context & Display manager for GPU acceleration.
 */
class EglContext {
public:
    static std::shared_ptr<EglContext> create(std::shared_ptr<GbmDevice> device);
    static std::shared_ptr<EglContext> createAuto();
    static std::shared_ptr<EglContext> createForX11(void* x11Display);
    static std::shared_ptr<EglContext> createSurfaceless();

    EglContext(std::shared_ptr<GbmDevice> device, EGLDisplay display, EGLContext context, EGLConfig config);
    ~EglContext();

    EglContext(const EglContext&) = delete;
    EglContext& operator=(const EglContext&) = delete;

    [[nodiscard]] EGLDisplay display() const noexcept { return m_display; }
    [[nodiscard]] EGLContext context() const noexcept { return m_context; }
    [[nodiscard]] EGLConfig config() const noexcept { return m_config; }
    [[nodiscard]] const std::shared_ptr<GbmDevice>& device() const noexcept { return m_device; }

    bool makeCurrent(EGLSurface drawSurface = EGL_NO_SURFACE);
    void clearCurrent();
    void swapBuffers(EGLSurface surface);
    void setSwapInterval(int interval);

    EGLSurface createWindowSurface(uintptr_t nativeWindow);
    void destroySurface(EGLSurface surface);

    [[nodiscard]] bool hasExtension(std::string_view extension) const noexcept;
    [[nodiscard]] bool hasGlExtension(std::string_view extension) const noexcept;
    [[nodiscard]] void* getProcAddress(const char* name) const noexcept;

    /**
     * @brief Probes OpenGL ES version, extensions, and GPU capabilities (requires context current).
     */
    const GlCapabilities& probeGlCapabilities();
    [[nodiscard]] const GlCapabilities& capabilities() const noexcept { return m_caps; }
    [[nodiscard]] int glMajor() const noexcept { return m_caps.glMajor; }
    [[nodiscard]] int glMinor() const noexcept { return m_caps.glMinor; }

private:
    std::shared_ptr<GbmDevice> m_device;
    EGLDisplay m_display{EGL_NO_DISPLAY};
    EGLContext m_context{EGL_NO_CONTEXT};
    EGLConfig m_config{nullptr};
    std::unordered_set<std::string> m_extensions;
    std::unordered_set<std::string> m_glExtensions;
    GlCapabilities m_caps;
};

} // namespace nisaba::compositor
