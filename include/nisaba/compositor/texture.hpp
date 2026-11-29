#pragma once

#include "nisaba/compositor/geometry.hpp"
#include "nisaba/compositor/texture_interface.hpp"

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <cstdint>
#include <memory>

namespace nisaba::compositor {

enum class TextureFormat : uint8_t {
    R8,
    RG8,
    RGBA8,
    R16F,
    RG16F,
    RGBA16F,
    R32F,
    RG32F,
    RGBA32F,
    R32I,
    RGBA32I,
    R32UI,
    RGBA32UI,
    Depth24,
    Depth24Stencil8,
};

enum class TextureFilter : uint8_t {
    Nearest,
    Linear,
};

enum class TextureWrap : uint8_t {
    ClampToEdge,
    Repeat,
};

/**
 * @brief Base GPU texture abstraction for compositor, implementing ITexture for OpenGL ES.
 */
class Texture : public ITexture {
public:
    static std::shared_ptr<Texture> create2D(
        uint32_t width,
        uint32_t height,
        TextureFormat format,
        TextureFilter filter = TextureFilter::Linear,
        TextureWrap wrap = TextureWrap::ClampToEdge,
        const void* initialData = nullptr,
        bool immutableStorage = false);

    static std::shared_ptr<Texture> create3D(
        uint32_t width,
        uint32_t height,
        uint32_t depth,
        TextureFormat format,
        TextureFilter filter = TextureFilter::Linear,
        TextureWrap wrap = TextureWrap::Repeat,
        const void* initialData = nullptr);

    static bool isIntegerFormat(TextureFormat format) noexcept;
    static bool isFloatFormat(TextureFormat format) noexcept;
    static bool isDepthFormat(TextureFormat format) noexcept;
    static GLenum glInternalFormat(TextureFormat format) noexcept;

    Texture(GLuint id, GLenum target, uint32_t width, uint32_t height, uint32_t format, bool hasAlpha);
    Texture(GLuint id, GLenum target, uint32_t width, uint32_t height, uint32_t depth,
            uint32_t drmFormat, bool hasAlpha, TextureFormat texFormat, bool immutableStorage);
    ~Texture() override;

    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    [[nodiscard]] GLuint id() const noexcept { return m_id; }
    [[nodiscard]] GLenum target() const noexcept { return m_target; }
    [[nodiscard]] uint32_t width() const noexcept override { return m_width; }
    [[nodiscard]] uint32_t height() const noexcept override { return m_height; }
    [[nodiscard]] uint32_t depth() const noexcept { return m_depth; }
    [[nodiscard]] uint32_t format() const noexcept override { return m_format; }
    [[nodiscard]] TextureFormat textureFormat() const noexcept { return m_textureFormat; }
    [[nodiscard]] bool isImmutable() const noexcept { return m_immutableStorage; }
    [[nodiscard]] bool hasAlpha() const noexcept override { return m_hasAlpha; }
    [[nodiscard]] RenderBackendType backendType() const noexcept override { return RenderBackendType::OpenGL; }
    [[nodiscard]] void* nativeHandle() const noexcept override {
        return reinterpret_cast<void*>(static_cast<uintptr_t>(m_id));
    }

    void bind(uint32_t textureUnit = 0) const;
    void unbind(uint32_t textureUnit = 0) const;

protected:
    GLuint m_id{0};
    GLenum m_target{GL_TEXTURE_2D};
    uint32_t m_width{0};
    uint32_t m_height{0};
    uint32_t m_depth{1};
    uint32_t m_format{0};
    bool m_hasAlpha{false};
    TextureFormat m_textureFormat{TextureFormat::RGBA8};
    bool m_immutableStorage{false};
};

} // namespace nisaba::compositor
