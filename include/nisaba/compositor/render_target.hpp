#pragma once

#include "nisaba/compositor/egl_context.hpp"
#include "nisaba/compositor/egl_image.hpp"
#include "nisaba/compositor/gbm_buffer.hpp"
#include "nisaba/compositor/texture.hpp"
#include "nisaba/compositor/texture_interface.hpp"

#include <GLES2/gl2.h>
#include <memory>
#include <span>
#include <vector>

namespace nisaba::compositor {

/**
 * @brief Sovereign abstract render target interface decoupled from any specific graphics API.
 */
class IRenderTarget {
public:
    virtual ~IRenderTarget() = default;

    [[nodiscard]] virtual int width() const noexcept = 0;
    [[nodiscard]] virtual int height() const noexcept = 0;
    [[nodiscard]] virtual RenderBackendType backendType() const noexcept = 0;
    virtual void bind() const noexcept = 0;
    [[nodiscard]] virtual void* nativeHandle() const noexcept = 0;
};

/**
 * @brief Sovereign RenderTarget wrapping OpenGL ES Framebuffer Objects (FBO)
 * backed by hardware scanout buffers (GBM/DMA-BUF) or GPU textures.
 */
class RenderTarget : public IRenderTarget {
public:
    static std::shared_ptr<RenderTarget> createDefault(int width, int height);

    static std::shared_ptr<RenderTarget> fromTexture(std::shared_ptr<Texture> texture);

    /**
     * @brief Allocates a self-contained offscreen FBO backed by a GPU Texture (8-bit RGBA or 16-bit FP16).
     */
    static std::shared_ptr<RenderTarget> createOffscreen(int width, int height, bool preferFp16 = false);

    /**
     * @brief Allocates an offscreen FBO with explicit TextureFormat and optional depth buffer.
     */
    static std::shared_ptr<RenderTarget> createOffscreenFormat(
        int width,
        int height,
        TextureFormat format,
        bool withDepth = false,
        TextureFilter filter = TextureFilter::Linear,
        TextureWrap wrap = TextureWrap::ClampToEdge,
        bool immutableStorage = false);

    /**
     * @brief Creates a Multiple Render Target (MRT) FBO attached to 1..4 color textures and optional depth RBO.
     */
    static std::shared_ptr<RenderTarget> createMrt(
        std::span<const std::shared_ptr<Texture>> colorTextures,
        bool withDepth = false);

    static std::shared_ptr<RenderTarget> fromGbmBuffer(
        std::shared_ptr<EglContext> context,
        std::shared_ptr<GbmBuffer> buffer);

    RenderTarget(
        int width,
        int height,
        GLuint fbo,
        GLuint rbo = 0,
        bool ownsResources = true,
        std::shared_ptr<EglImage> image = nullptr,
        std::shared_ptr<GbmBuffer> buffer = nullptr,
        std::shared_ptr<Texture> texture = nullptr,
        bool isFp16 = false);

    ~RenderTarget() override;

    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    [[nodiscard]] int width() const noexcept override { return m_width; }
    [[nodiscard]] int height() const noexcept override { return m_height; }
    [[nodiscard]] RenderBackendType backendType() const noexcept override { return RenderBackendType::OpenGL; }
    [[nodiscard]] void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(static_cast<uintptr_t>(m_fbo));
    }
    [[nodiscard]] GLuint fbo() const noexcept { return m_fbo; }
    [[nodiscard]] GLuint rbo() const noexcept { return m_rbo; }
    [[nodiscard]] GLuint depthRbo() const noexcept { return m_depthRbo; }
    [[nodiscard]] bool isFp16() const noexcept { return m_isFp16; }

    [[nodiscard]] const std::shared_ptr<GbmBuffer>& buffer() const noexcept { return m_buffer; }
    [[nodiscard]] const std::shared_ptr<EglImage>& image() const noexcept { return m_image; }
    [[nodiscard]] const std::shared_ptr<Texture>& texture() const noexcept { return m_texture; }
    [[nodiscard]] const std::shared_ptr<Texture>& mirrorTexture() const noexcept { return m_mirrorTexture; }
    [[nodiscard]] const std::shared_ptr<Texture>& depthTexture() const noexcept { return m_depthTexture; }
    [[nodiscard]] const std::vector<std::shared_ptr<Texture>>& colorTextures() const noexcept { return m_colorTextures; }

    /**
     * @brief Attaches a secondary texture to COLOR_ATTACHMENT1 for single-pass display mirroring (MRT).
     */
    bool attachMirrorTexture(std::shared_ptr<Texture> mirrorTex);
    void detachMirrorTexture() noexcept;

    /**
     * @brief Attaches a 24-bit (fallback 16-bit) depth renderbuffer to this FBO for 3D effect passes.
     */
    bool attachDepthRenderbuffer();
    bool attachDepthTexture(std::shared_ptr<Texture> depthTex);

    void bind() const noexcept override;
    static void unbind() noexcept;

private:
    int m_width{0};
    int m_height{0};
    GLuint m_fbo{0};
    GLuint m_rbo{0};
    GLuint m_depthRbo{0};
    bool m_ownsResources{true};
    bool m_isFp16{false};
    std::shared_ptr<EglImage> m_image;
    std::shared_ptr<GbmBuffer> m_buffer;
    std::shared_ptr<Texture> m_texture;
    std::shared_ptr<Texture> m_mirrorTexture;
    std::shared_ptr<Texture> m_depthTexture;
    std::vector<std::shared_ptr<Texture>> m_colorTextures;
};

} // namespace nisaba::compositor
