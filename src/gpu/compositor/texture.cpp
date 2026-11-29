#include "nisaba/compositor/texture.hpp"
#include "nisaba/compositor/drm_formats.hpp"
#include "nisaba/compositor/log.hpp"

#include <EGL/egl.h>

namespace nisaba::compositor {

namespace {

#ifndef GL_TEXTURE_3D
#define GL_TEXTURE_3D 0x806F
#endif
#ifndef GL_TEXTURE_WRAP_R
#define GL_TEXTURE_WRAP_R 0x8072
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_RG8
#define GL_RG8 0x822B
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_R32I
#define GL_R32I 0x8235
#endif
#ifndef GL_RGBA32I
#define GL_RGBA32I 0x8D82
#endif
#ifndef GL_R32UI
#define GL_R32UI 0x8236
#endif
#ifndef GL_RGBA32UI
#define GL_RGBA32UI 0x8D70
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_RED_INTEGER
#define GL_RED_INTEGER 0x8D94
#endif
#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER 0x8D99
#endif
#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8 0x84FA
#endif

struct GlFormatDesc {
    GLenum internalFormat;
    GLenum format;
    GLenum type;
    uint32_t drmFormat;
    bool hasAlpha;
};

GlFormatDesc describeFormat(TextureFormat fmt) noexcept {
    switch (fmt) {
        case TextureFormat::R8:
            return {GL_R8, GL_RED, GL_UNSIGNED_BYTE, DRM_FORMAT_R8, false};
        case TextureFormat::RG8:
            return {GL_RG8, GL_RG, GL_UNSIGNED_BYTE, DRM_FORMAT_GR88, false};
        case TextureFormat::RGBA8:
            return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, DRM_FORMAT_ABGR8888, true};
        case TextureFormat::R16F:
            return {GL_R16F, GL_RED, GL_HALF_FLOAT, DRM_FORMAT_R16, false};
        case TextureFormat::RG16F:
            return {GL_RG16F, GL_RG, GL_HALF_FLOAT, DRM_FORMAT_GR1616, false};
        case TextureFormat::RGBA16F:
            return {GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, DRM_FORMAT_ABGR16161616F, true};
        case TextureFormat::R32F:
            return {GL_R32F, GL_RED, GL_FLOAT, DRM_FORMAT_R16, false};
        case TextureFormat::RG32F:
            return {GL_RG32F, GL_RG, GL_FLOAT, DRM_FORMAT_GR1616, false};
        case TextureFormat::RGBA32F:
            return {GL_RGBA32F, GL_RGBA, GL_FLOAT, DRM_FORMAT_ABGR16161616F, true};
        case TextureFormat::R32I:
            return {GL_R32I, GL_RED_INTEGER, GL_INT, 0, false};
        case TextureFormat::RGBA32I:
            return {GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, 0, true};
        case TextureFormat::R32UI:
            return {GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, 0, false};
        case TextureFormat::RGBA32UI:
            return {GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, 0, true};
        case TextureFormat::Depth24:
            return {GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, 0, false};
        case TextureFormat::Depth24Stencil8:
            return {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 0, false};
    }
    return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, DRM_FORMAT_ABGR8888, true};
}

} // namespace

bool Texture::isIntegerFormat(TextureFormat format) noexcept {
    return format == TextureFormat::R32I || format == TextureFormat::RGBA32I ||
           format == TextureFormat::R32UI || format == TextureFormat::RGBA32UI;
}

bool Texture::isFloatFormat(TextureFormat format) noexcept {
    return format == TextureFormat::R16F || format == TextureFormat::RG16F ||
           format == TextureFormat::RGBA16F || format == TextureFormat::R32F ||
           format == TextureFormat::RG32F || format == TextureFormat::RGBA32F;
}

bool Texture::isDepthFormat(TextureFormat format) noexcept {
    return format == TextureFormat::Depth24 || format == TextureFormat::Depth24Stencil8;
}

GLenum Texture::glInternalFormat(TextureFormat format) noexcept {
    return describeFormat(format).internalFormat;
}

std::shared_ptr<Texture> Texture::create2D(
    uint32_t width,
    uint32_t height,
    TextureFormat format,
    TextureFilter filter,
    TextureWrap wrap,
    const void* initialData,
    bool immutableStorage) {
    if (width == 0 || height == 0) return nullptr;

    while (glGetError() != GL_NO_ERROR) {}

    GLuint texId = 0;
    glGenTextures(1, &texId);
    if (!texId) return nullptr;

    GLint prevTex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glBindTexture(GL_TEXTURE_2D, texId);

    const bool forceNearest = isIntegerFormat(format) || isDepthFormat(format);
    const GLint glFilter = (forceNearest || filter == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
    const GLint glWrap = (wrap == TextureWrap::Repeat) ? GL_REPEAT : GL_CLAMP_TO_EDGE;

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, glFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, glFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, glWrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, glWrap);

    const auto desc = describeFormat(format);
    bool usedImmutable = false;

    if (immutableStorage) {
        typedef void (*PFNGLTEXSTORAGE2DPROC)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
        static auto pfnTexStorage2D = reinterpret_cast<PFNGLTEXSTORAGE2DPROC>(
            eglGetProcAddress("glTexStorage2D"));
        if (pfnTexStorage2D) {
            pfnTexStorage2D(GL_TEXTURE_2D, 1, desc.internalFormat,
                            static_cast<GLsizei>(width), static_cast<GLsizei>(height));
            if (glGetError() == GL_NO_ERROR) {
                usedImmutable = true;
                if (initialData) {
                    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                                    static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                                    desc.format, desc.type, initialData);
                }
            }
        }
    }

    if (!usedImmutable) {
        if (initialData) {
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        }
        glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(desc.internalFormat),
                     static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                     0, desc.format, desc.type, initialData);
    }

    const GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

    if (err != GL_NO_ERROR) {
        logError("Texture::create2D failed (fmt={}, {}x{}, err=0x{:x})",
                 static_cast<int>(format), width, height, err);
        glDeleteTextures(1, &texId);
        return nullptr;
    }

    return std::make_shared<Texture>(
        texId, GL_TEXTURE_2D, width, height, 1, desc.drmFormat, desc.hasAlpha, format, usedImmutable);
}

std::shared_ptr<Texture> Texture::create3D(
    uint32_t width,
    uint32_t height,
    uint32_t depth,
    TextureFormat format,
    TextureFilter filter,
    TextureWrap wrap,
    const void* initialData) {
    if (width == 0 || height == 0 || depth == 0) return nullptr;

    typedef void (*PFNGLTEXIMAGE3DPROC)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    static auto pfnTexImage3D = reinterpret_cast<PFNGLTEXIMAGE3DPROC>(
        eglGetProcAddress("glTexImage3D"));
    if (!pfnTexImage3D) {
        logError("Texture::create3D: glTexImage3D unavailable");
        return nullptr;
    }

    while (glGetError() != GL_NO_ERROR) {}

    GLuint texId = 0;
    glGenTextures(1, &texId);
    if (!texId) return nullptr;

    glBindTexture(GL_TEXTURE_3D, texId);

    const bool forceNearest = isIntegerFormat(format) || isDepthFormat(format);
    const GLint glFilter = (forceNearest || filter == TextureFilter::Nearest) ? GL_NEAREST : GL_LINEAR;
    const GLint glWrap = (wrap == TextureWrap::Repeat) ? GL_REPEAT : GL_CLAMP_TO_EDGE;

    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, glFilter);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, glFilter);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, glWrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, glWrap);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, glWrap);

    const auto desc = describeFormat(format);
    if (initialData) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    }
    pfnTexImage3D(GL_TEXTURE_3D, 0, static_cast<GLint>(desc.internalFormat),
                  static_cast<GLsizei>(width), static_cast<GLsizei>(height), static_cast<GLsizei>(depth),
                  0, desc.format, desc.type, initialData);

    const GLenum err = glGetError();
    glBindTexture(GL_TEXTURE_3D, 0);

    if (err != GL_NO_ERROR) {
        logError("Texture::create3D failed (fmt={}, {}x{}x{}, err=0x{:x})",
                 static_cast<int>(format), width, height, depth, err);
        glDeleteTextures(1, &texId);
        return nullptr;
    }

    return std::make_shared<Texture>(
        texId, GL_TEXTURE_3D, width, height, depth, desc.drmFormat, desc.hasAlpha, format, false);
}

Texture::Texture(GLuint id, GLenum target, uint32_t width, uint32_t height, uint32_t format, bool hasAlpha)
    : m_id(id), m_target(target), m_width(width), m_height(height), m_format(format), m_hasAlpha(hasAlpha) {}

Texture::Texture(GLuint id, GLenum target, uint32_t width, uint32_t height, uint32_t depth,
                 uint32_t drmFormat, bool hasAlpha, TextureFormat texFormat, bool immutableStorage)
    : m_id(id),
      m_target(target),
      m_width(width),
      m_height(height),
      m_depth(depth),
      m_format(drmFormat),
      m_hasAlpha(hasAlpha),
      m_textureFormat(texFormat),
      m_immutableStorage(immutableStorage) {}

Texture::~Texture() {
    if (m_id != 0) {
        glDeleteTextures(1, &m_id);
        m_id = 0;
    }
}

void Texture::bind(uint32_t textureUnit) const {
    if (m_id != 0) {
        glActiveTexture(GL_TEXTURE0 + textureUnit);
        glBindTexture(m_target, m_id);
    }
}

void Texture::unbind(uint32_t textureUnit) const {
    glActiveTexture(GL_TEXTURE0 + textureUnit);
    glBindTexture(m_target, 0);
}

} // namespace nisaba::compositor
