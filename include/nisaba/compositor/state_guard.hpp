#pragma once

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <EGL/egl.h>

namespace nisaba::compositor {

/**
 * @brief Sovereign RAII OpenGL State Guard.
 *
 * Captures and restores critical OpenGL ES 2.0/3.x pipeline state around
 * multi-pass effect renders, compute passes, 3D mesh passes, and canvas draws.
 */
class GlStateGuard {
public:
    static constexpr int kTrackedTextureUnits = 8;

    explicit GlStateGuard(bool trackTextureUnits = true) : m_trackTextureUnits(trackTextureUnits) {
        glGetIntegerv(GL_CURRENT_PROGRAM, &m_prevProgram);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m_prevVbo);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &m_prevEbo);

#ifndef GL_MAJOR_VERSION
#define GL_MAJOR_VERSION 0x821B
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_TEXTURE_BINDING_3D
#define GL_TEXTURE_BINDING_3D 0x806A
#endif
#ifndef GL_TEXTURE_3D
#define GL_TEXTURE_3D 0x806F
#endif
#ifndef GL_SAMPLER_BINDING
#define GL_SAMPLER_BINDING 0x8919
#endif
#ifndef GL_RASTERIZER_DISCARD
#define GL_RASTERIZER_DISCARD 0x8C89
#endif
#ifndef GL_UNIFORM_BUFFER_BINDING
#define GL_UNIFORM_BUFFER_BINDING 0x8A28
#endif
#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER 0x8A11
#endif

        GLint glMajor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &glMajor);
        if (glGetError() != GL_NO_ERROR) {
            glMajor = 2;
        }
        m_isEs3 = (glMajor >= 3);

        if (m_isEs3) {
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &m_prevDrawFbo);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_prevReadFbo);
            m_prevRasterizerDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
            glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &m_prevUbo);
        } else {
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_prevDrawFbo);
            m_prevReadFbo = m_prevDrawFbo;
        }

        if (auto pfnBindVao = resolveBindVertexArray()) {
            (void)pfnBindVao;
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &m_prevVao);
        }

        glGetIntegerv(GL_BLEND_SRC_RGB, &m_prevBlendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &m_prevBlendDstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &m_prevBlendSrcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &m_prevBlendDstAlpha);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &m_prevBlendEqRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &m_prevBlendEqAlpha);
        m_prevBlend = glIsEnabled(GL_BLEND);

        m_prevScissor = glIsEnabled(GL_SCISSOR_TEST);
        glGetIntegerv(GL_SCISSOR_BOX, m_prevScissorBox);

        m_prevDepth = glIsEnabled(GL_DEPTH_TEST);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &m_prevDepthMask);
        glGetIntegerv(GL_DEPTH_FUNC, &m_prevDepthFunc);
        glGetFloatv(GL_DEPTH_RANGE, m_prevDepthRange);

        m_prevStencil = glIsEnabled(GL_STENCIL_TEST);
        m_prevCull = glIsEnabled(GL_CULL_FACE);
        glGetIntegerv(GL_CULL_FACE_MODE, &m_prevCullMode);
        glGetIntegerv(GL_FRONT_FACE, &m_prevFrontFace);

        glGetIntegerv(GL_VIEWPORT, m_prevViewport);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &m_prevActiveTexture);
        glGetBooleanv(GL_COLOR_WRITEMASK, m_prevColorMask);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &m_prevUnpackAlignment);

        if (m_trackTextureUnits) {
            auto pfnBindSampler = m_isEs3 ? resolveBindSampler() : nullptr;
            for (int i = 0; i < kTrackedTextureUnits; ++i) {
                glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + i));
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &m_prevTex2D[i]);
                if (m_isEs3) {
                    glGetIntegerv(GL_TEXTURE_BINDING_3D, &m_prevTex3D[i]);
                    if (pfnBindSampler) {
                        glGetIntegerv(GL_SAMPLER_BINDING, &m_prevSamplers[i]);
                        if (m_prevSamplers[i] != 0) {
                            pfnBindSampler(static_cast<GLuint>(i), 0);
                        }
                    }
                }
            }
            glActiveTexture(static_cast<GLenum>(m_prevActiveTexture));
        }
    }

    ~GlStateGuard() {
        restore();
    }

    GlStateGuard(const GlStateGuard&) = delete;
    GlStateGuard& operator=(const GlStateGuard&) = delete;

    void restore() noexcept {
        if (m_restored) return;
        m_restored = true;

        if (m_isEs3) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(m_prevDrawFbo));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(m_prevReadFbo));
            if (m_prevRasterizerDiscard) glEnable(GL_RASTERIZER_DISCARD); else glDisable(GL_RASTERIZER_DISCARD);
            glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(m_prevUbo));
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m_prevDrawFbo));
        }

        glUseProgram(static_cast<GLuint>(m_prevProgram));

        if (auto pfnBindVao = resolveBindVertexArray()) {
            pfnBindVao(static_cast<GLuint>(m_prevVao));
        }

        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m_prevVbo));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(m_prevEbo));

        if (m_prevBlend) {
            glEnable(GL_BLEND);
        } else {
            glDisable(GL_BLEND);
        }
        glBlendFuncSeparate(m_prevBlendSrcRgb, m_prevBlendDstRgb,
                            m_prevBlendSrcAlpha, m_prevBlendDstAlpha);
        glBlendEquationSeparate(m_prevBlendEqRgb, m_prevBlendEqAlpha);

        if (m_prevScissor) {
            glEnable(GL_SCISSOR_TEST);
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
        glScissor(m_prevScissorBox[0], m_prevScissorBox[1],
                  m_prevScissorBox[2], m_prevScissorBox[3]);

        if (m_prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        glDepthMask(m_prevDepthMask);
        glDepthFunc(static_cast<GLenum>(m_prevDepthFunc));
        glDepthRangef(m_prevDepthRange[0], m_prevDepthRange[1]);

        if (m_prevStencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);

        if (m_prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        glCullFace(static_cast<GLenum>(m_prevCullMode));
        glFrontFace(static_cast<GLenum>(m_prevFrontFace));

        glViewport(m_prevViewport[0], m_prevViewport[1],
                   m_prevViewport[2], m_prevViewport[3]);
        glColorMask(m_prevColorMask[0], m_prevColorMask[1],
                    m_prevColorMask[2], m_prevColorMask[3]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, m_prevUnpackAlignment);

        if (m_trackTextureUnits) {
            auto pfnBindSampler = m_isEs3 ? resolveBindSampler() : nullptr;
            for (int i = 0; i < kTrackedTextureUnits; ++i) {
                glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + i));
                glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m_prevTex2D[i]));
                if (m_isEs3) {
                    glBindTexture(GL_TEXTURE_3D, static_cast<GLuint>(m_prevTex3D[i]));
                    if (pfnBindSampler) {
                        pfnBindSampler(static_cast<GLuint>(i), static_cast<GLuint>(m_prevSamplers[i]));
                    }
                }
            }
        }
        glActiveTexture(static_cast<GLenum>(m_prevActiveTexture));
    }

private:
    typedef void (*PFNGLBINDVERTEXARRAYPROC_LOCAL)(GLuint array);
    typedef void (*PFNGLBINDSAMPLERPROC_LOCAL)(GLuint unit, GLuint sampler);

    static PFNGLBINDVERTEXARRAYPROC_LOCAL resolveBindVertexArray() noexcept {
        static auto pfn = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArray"));
        if (!pfn) {
            pfn = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArrayOES"));
        }
        return pfn;
    }

    static PFNGLBINDSAMPLERPROC_LOCAL resolveBindSampler() noexcept {
        static auto pfn = reinterpret_cast<PFNGLBINDSAMPLERPROC_LOCAL>(eglGetProcAddress("glBindSampler"));
        return pfn;
    }

    bool m_trackTextureUnits{true};
    bool m_isEs3{false};
    GLint m_prevProgram{0};
    GLint m_prevVao{0};
    GLint m_prevVbo{0};
    GLint m_prevEbo{0};
    GLint m_prevUbo{0};
    GLint m_prevDrawFbo{0};
    GLint m_prevReadFbo{0};
    GLint m_prevBlendSrcRgb{GL_ONE};
    GLint m_prevBlendDstRgb{GL_ZERO};
    GLint m_prevBlendSrcAlpha{GL_ONE};
    GLint m_prevBlendDstAlpha{GL_ZERO};
    GLint m_prevBlendEqRgb{GL_FUNC_ADD};
    GLint m_prevBlendEqAlpha{GL_FUNC_ADD};
    GLboolean m_prevBlend{GL_FALSE};
    GLboolean m_prevScissor{GL_FALSE};
    GLint m_prevScissorBox[4]{0, 0, 0, 0};
    GLboolean m_prevDepth{GL_FALSE};
    GLboolean m_prevDepthMask{GL_TRUE};
    GLint m_prevDepthFunc{GL_LESS};
    GLfloat m_prevDepthRange[2]{0.0f, 1.0f};
    GLboolean m_prevStencil{GL_FALSE};
    GLboolean m_prevCull{GL_FALSE};
    GLint m_prevCullMode{GL_BACK};
    GLint m_prevFrontFace{GL_CCW};
    GLboolean m_prevRasterizerDiscard{GL_FALSE};
    GLint m_prevViewport[4]{0, 0, 0, 0};
    GLint m_prevActiveTexture{GL_TEXTURE0};
    GLboolean m_prevColorMask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLint m_prevUnpackAlignment{4};
    GLint m_prevTex2D[kTrackedTextureUnits]{};
    GLint m_prevTex3D[kTrackedTextureUnits]{};
    GLint m_prevSamplers[kTrackedTextureUnits]{};
    bool m_restored{false};
};

/**
 * @brief Sovereign RAII OpenGL ES Vertex Array Object (VAO) wrapper.
 */
class VertexArray {
public:
    VertexArray() = default;
    ~VertexArray() { destroy(); }

    VertexArray(const VertexArray&) = delete;
    VertexArray& operator=(const VertexArray&) = delete;
    VertexArray(VertexArray&& other) noexcept : m_vao(other.m_vao) { other.m_vao = 0; }
    VertexArray& operator=(VertexArray&& other) noexcept {
        if (this != &other) {
            destroy();
            m_vao = other.m_vao;
            other.m_vao = 0;
        }
        return *this;
    }

    bool create() noexcept {
        if (m_vao != 0) return true;
        typedef void (*PFNGLGENVERTEXARRAYSPROC_LOCAL)(GLsizei, GLuint*);
        static auto pfnGen = reinterpret_cast<PFNGLGENVERTEXARRAYSPROC_LOCAL>(eglGetProcAddress("glGenVertexArrays"));
        if (!pfnGen) {
            pfnGen = reinterpret_cast<PFNGLGENVERTEXARRAYSPROC_LOCAL>(eglGetProcAddress("glGenVertexArraysOES"));
        }
        if (!pfnGen) return false;
        pfnGen(1, &m_vao);
        return m_vao != 0;
    }

    void bind() const noexcept {
        if (!m_vao) return;
        typedef void (*PFNGLBINDVERTEXARRAYPROC_LOCAL)(GLuint);
        static auto pfnBind = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArray"));
        if (!pfnBind) {
            pfnBind = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArrayOES"));
        }
        if (pfnBind) pfnBind(m_vao);
    }

    static void unbind() noexcept {
        typedef void (*PFNGLBINDVERTEXARRAYPROC_LOCAL)(GLuint);
        static auto pfnBind = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArray"));
        if (!pfnBind) {
            pfnBind = reinterpret_cast<PFNGLBINDVERTEXARRAYPROC_LOCAL>(eglGetProcAddress("glBindVertexArrayOES"));
        }
        if (pfnBind) pfnBind(0);
    }

    void destroy() noexcept {
        if (m_vao == 0) return;
        typedef void (*PFNGLDELETEVERTEXARRAYSPROC_LOCAL)(GLsizei, const GLuint*);
        static auto pfnDel = reinterpret_cast<PFNGLDELETEVERTEXARRAYSPROC_LOCAL>(eglGetProcAddress("glDeleteVertexArrays"));
        if (!pfnDel) {
            pfnDel = reinterpret_cast<PFNGLDELETEVERTEXARRAYSPROC_LOCAL>(eglGetProcAddress("glDeleteVertexArraysOES"));
        }
        if (pfnDel) pfnDel(1, &m_vao);
        m_vao = 0;
    }

    [[nodiscard]] GLuint id() const noexcept { return m_vao; }
    [[nodiscard]] bool valid() const noexcept { return m_vao != 0; }

private:
    GLuint m_vao{0};
};

} // namespace nisaba::compositor
