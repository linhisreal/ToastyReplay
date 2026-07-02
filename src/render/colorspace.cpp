#include "colorspace.hpp"

using namespace geode::prelude;

#ifdef GEODE_IS_WINDOWS
// fullscreen pass converting the captured RGB frame to NV12 planes on the GPU.
// The V flip is folded into the texture coordinate so readback rows come out
// top-down, and the matrix is BT.709 limited range applied to the gamma-encoded
// values, which is exactly what video YCbCr expects
static const char* kNv12VertSrc = R"(
attribute vec2 aPos;
varying vec2 vUV;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vUV = vec2(aPos.x * 0.5 + 0.5, 0.5 - aPos.y * 0.5);
}
)";

// used by passes that sample an already-correctly-oriented source (a prior pass's
// output), so no additional flip is needed here
static const char* kPassthroughVertSrc = R"(
attribute vec2 aPos;
varying vec2 vUV;
void main() {
    gl_Position = vec4(aPos, 0.0, 1.0);
    vUV = aPos * 0.5 + 0.5;
}
)";

static const char* kYPlaneFragSrc = R"(
uniform sampler2D tex;
varying vec2 vUV;
void main() {
    vec3 c = texture2D(tex, vUV).rgb;
    float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
    gl_FragColor = vec4(vec3(0.0627451 + 0.8588235 * y), 1.0);
}
)";

// rendered at half resolution, bilinear sampling at the texel corners makes
// each fragment the exact 2x2 average the 4:2:0 chroma plane needs
static const char* kUVPlaneFragSrc = R"(
uniform sampler2D tex;
varying vec2 vUV;
void main() {
    vec3 c = texture2D(tex, vUV).rgb;
    float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float u = 0.5019608 + 0.4733945 * (c.b - y);
    float v = 0.5019608 + 0.5578170 * (c.r - y);
    gl_FragColor = vec4(u, v, 0.0, 1.0);
}
)";

// simplified contrast-adaptive sharpen (own implementation, not a port of FFmpeg's
// or AMD's CAS): local min/max of a 4-neighbor cross gives an edge-strength estimate,
// which scales how hard we push the pixel away from its local blur
static const char* kLumaSharpenFragSrc = R"(
uniform sampler2D tex;
uniform vec2 texel;
uniform float amount;
varying vec2 vUV;
void main() {
    float c = texture2D(tex, vUV).r;
    float n = texture2D(tex, vUV + vec2(0.0, texel.y)).r;
    float s = texture2D(tex, vUV - vec2(0.0, texel.y)).r;
    float w = texture2D(tex, vUV - vec2(texel.x, 0.0)).r;
    float e = texture2D(tex, vUV + vec2(texel.x, 0.0)).r;
    float mn = min(c, min(min(n, s), min(w, e)));
    float mx = max(c, max(max(n, s), max(w, e)));
    float amp = clamp((mx - mn) * 8.0, 0.0, 1.0) * amount;
    float blur = (n + s + w + e) * 0.25;
    float result = clamp(c + (c - blur) * amp * 1.5, 0.0, 1.0);
    gl_FragColor = vec4(vec3(result), 1.0);
}
)";

static const char* kRgbSharpenFragSrc = R"(
uniform sampler2D tex;
uniform vec2 texel;
uniform float amount;
varying vec2 vUV;
void main() {
    vec3 c = texture2D(tex, vUV).rgb;
    vec3 n = texture2D(tex, vUV + vec2(0.0, texel.y)).rgb;
    vec3 s = texture2D(tex, vUV - vec2(0.0, texel.y)).rgb;
    vec3 w = texture2D(tex, vUV - vec2(texel.x, 0.0)).rgb;
    vec3 e = texture2D(tex, vUV + vec2(texel.x, 0.0)).rgb;
    vec3 mn = min(c, min(min(n, s), min(w, e)));
    vec3 mx = max(c, max(max(n, s), max(w, e)));
    vec3 amp = clamp((mx - mn) * 8.0, 0.0, 1.0) * amount;
    vec3 blur = (n + s + w + e) * 0.25;
    vec3 result = clamp(c + (c - blur) * amp * 1.5, 0.0, 1.0);
    gl_FragColor = vec4(result, 1.0);
}
)";

static const char* kChromaSharpenFragSrc = R"(
uniform sampler2D tex;
uniform vec2 texel;
uniform float amount;
varying vec2 vUV;
void main() {
    vec2 c = texture2D(tex, vUV).rg;
    vec2 n = texture2D(tex, vUV + vec2(0.0, texel.y)).rg;
    vec2 s = texture2D(tex, vUV - vec2(0.0, texel.y)).rg;
    vec2 w = texture2D(tex, vUV - vec2(texel.x, 0.0)).rg;
    vec2 e = texture2D(tex, vUV + vec2(texel.x, 0.0)).rg;
    vec2 mn = min(c, min(min(n, s), min(w, e)));
    vec2 mx = max(c, max(max(n, s), max(w, e)));
    vec2 amp = clamp((mx - mn) * 8.0, 0.0, 1.0) * amount;
    vec2 blur = (n + s + w + e) * 0.25;
    vec2 result = clamp(c + (c - blur) * amp * 1.5, 0.0, 1.0);
    gl_FragColor = vec4(result, 0.0, 1.0);
}
)";

static GLuint compileGlShader(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[512] = {};
        glGetShaderInfoLog(sh, sizeof(buf), nullptr, buf);
        log::warn("Capture shader compile failed: {}", buf);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint linkGlProgram(const char* vertSrc, const char* fragSrc) {
    GLuint vs = compileGlShader(GL_VERTEX_SHADER, vertSrc);
    GLuint fs = compileGlShader(GL_FRAGMENT_SHADER, fragSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPos");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[512] = {};
        glGetProgramInfoLog(prog, sizeof(buf), nullptr, buf);
        log::warn("Capture program link failed: {}", buf);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static GLuint linkNv12Program(const char* fragSrc) {
    return linkGlProgram(kNv12VertSrc, fragSrc);
}

// compiles a passthrough-vert sharpen program and primes its constant uniforms
// (texel size and strength never change for the lifetime of a render)
static GLuint linkSharpenProgram(const char* fragSrc, unsigned w, unsigned h, float strength) {
    GLuint prog = linkGlProgram(kPassthroughVertSrc, fragSrc);
    if (!prog) return 0;
    GLint prevProg = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glUseProgram(prog);
    glUniform1i(glGetUniformLocation(prog, "tex"), 0);
    glUniform2f(glGetUniformLocation(prog, "texel"), 1.0f / static_cast<float>(w), 1.0f / static_cast<float>(h));
    glUniform1f(glGetUniformLocation(prog, "amount"), strength);
    glUseProgram(static_cast<GLuint>(prevProg));
    return prog;
}

// runs a single fullscreen-triangle pass: samples `srcTex` with `prog`, writes into
// `dstFbo` sized `dstW`x`dstH`. Saves/restores the GL state cocos relies on, same as
// the NV12 conversion pass below.
static void runFullscreenPass(GLuint prog, GLuint srcTex, GLuint dstFbo, unsigned dstW, unsigned dstH) {
    GLint prevProg = 0, prevArrayBuf = 0, prevActiveTex = 0, prevTex0 = 0, prevVao = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArrayBuf);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0);
    GLboolean blendOn   = glIsEnabled(GL_BLEND);
    GLboolean scissorOn = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean depthOn   = glIsEnabled(GL_DEPTH_TEST);
    GLint attrib0On = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attrib0On);

    if (prevVao) glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, srcTex);
    if (!attrib0On) glEnableVertexAttribArray(0);

    static const GLfloat kFullscreenTri[] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kFullscreenTri);
    glUseProgram(prog);
    glBindFramebuffer(GL_FRAMEBUFFER, dstFbo);
    glViewport(0, 0, static_cast<GLsizei>(dstW), static_cast<GLsizei>(dstH));
    glDrawArrays(GL_TRIANGLES, 0, 3);

    if (!attrib0On) glDisableVertexAttribArray(0);
    glUseProgram(static_cast<GLuint>(prevProg));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuf));
    if (prevVao) glBindVertexArray(static_cast<GLuint>(prevVao));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0));
    glActiveTexture(static_cast<GLenum>(prevActiveTex));
    if (blendOn)   glEnable(GL_BLEND);
    if (scissorOn) glEnable(GL_SCISSOR_TEST);
    if (depthOn)   glEnable(GL_DEPTH_TEST);

    ccGLInvalidateStateCache();
}

static bool createPlaneTarget(unsigned w, unsigned h, GLint internalFmt, GLenum fmt,
                               GLuint& outFbo, GLuint& outTex) {
    glGenTextures(1, &outTex);
    glBindTexture(GL_TEXTURE_2D, outTex);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0,
                 fmt, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &outFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, outFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glDeleteFramebuffers(1, &outFbo); outFbo = 0;
        glDeleteTextures(1, &outTex);     outTex = 0;
        return false;
    }
    return true;
}

static bool createRgbTarget(unsigned w, unsigned h, GLuint& outFbo, GLuint& outTex) {
    return createPlaneTarget(w, h, GL_RGB8, GL_RGB, outFbo, outTex);
}
#endif

bool Nv12Colorspace::init(unsigned width, unsigned height, unsigned, unsigned, GLuint, float sharpenStrength) {
#ifdef GEODE_IS_WINDOWS
    if (!glBindVertexArray || width < 2 || height < 2) return false;
    m_width = width;
    m_height = height;
    m_sharpenStrength = sharpenStrength;
    while (glGetError() != GL_NO_ERROR) {}

    m_prog[0] = linkNv12Program(kYPlaneFragSrc);
    m_prog[1] = linkNv12Program(kUVPlaneFragSrc);
    if (!m_prog[0] || !m_prog[1]) { destroy(); return false; }

    GLint prevProg = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    for (GLuint prog : m_prog) {
        glUseProgram(prog);
        glUniform1i(glGetUniformLocation(prog, "tex"), 0);
    }
    glUseProgram(static_cast<GLuint>(prevProg));

    const GLint    internalFmt[2] = { GL_R8, GL_RG8 };
    const GLenum   fmt[2]         = { GL_RED, GL_RG };
    const unsigned planeW[2]      = { width, width / 2 };
    const unsigned planeH[2]      = { height, height / 2 };
    glGenTextures(2, m_planeTex);
    glGenFramebuffers(2, m_planeFbo);
    for (int p = 0; p < 2; ++p) {
        glBindTexture(GL_TEXTURE_2D, m_planeTex[p]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, internalFmt[p], planeW[p], planeH[p], 0,
                     fmt[p], GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, m_planeFbo[p]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_planeTex[p], 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindTexture(GL_TEXTURE_2D, 0);
            destroy();
            return false;
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    if (glGetError() != GL_NO_ERROR) { destroy(); return false; }

    if (sharpenStrength > 0.f) {
        m_sharpProg = linkSharpenProgram(kLumaSharpenFragSrc, width, height, sharpenStrength);
        if (m_sharpProg && !createRgbTarget(width, height, m_sharpYFbo, m_sharpYTex)) {
            glDeleteProgram(m_sharpProg);
            m_sharpProg = 0;
        }
        m_sharpUVProg = linkSharpenProgram(kChromaSharpenFragSrc, width / 2, height / 2, sharpenStrength);
        if (m_sharpUVProg && !createPlaneTarget(width / 2, height / 2, GL_RG8, GL_RG, m_sharpUVFbo, m_sharpUVTex)) {
            glDeleteProgram(m_sharpUVProg);
            m_sharpUVProg = 0;
        }
    }
    return true;
#else
    return false;
#endif
}

void Nv12Colorspace::destroy() {
#ifdef GEODE_IS_WINDOWS
    for (GLuint& p : m_prog)     { if (p) glDeleteProgram(p); p = 0; }
    for (GLuint& f : m_planeFbo) { if (f) glDeleteFramebuffers(1, &f); f = 0; }
    for (GLuint& t : m_planeTex) { if (t) glDeleteTextures(1, &t); t = 0; }
    if (m_sharpProg)   { glDeleteProgram(m_sharpProg); m_sharpProg = 0; }
    if (m_sharpYFbo)   { glDeleteFramebuffers(1, &m_sharpYFbo); m_sharpYFbo = 0; }
    if (m_sharpYTex)   { glDeleteTextures(1, &m_sharpYTex);     m_sharpYTex = 0; }
    if (m_sharpUVProg) { glDeleteProgram(m_sharpUVProg); m_sharpUVProg = 0; }
    if (m_sharpUVFbo)  { glDeleteFramebuffers(1, &m_sharpUVFbo); m_sharpUVFbo = 0; }
    if (m_sharpUVTex)  { glDeleteTextures(1, &m_sharpUVTex);     m_sharpUVTex = 0; }
#endif
}

void Nv12Colorspace::convert(GLuint sceneTex, GLuint, unsigned, unsigned) {
#ifdef GEODE_IS_WINDOWS
    GLint prevProg = 0, prevArrayBuf = 0, prevActiveTex = 0, prevTex0 = 0, prevVao = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevArrayBuf);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex0);
    GLboolean blendOn   = glIsEnabled(GL_BLEND);
    GLboolean scissorOn = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean depthOn   = glIsEnabled(GL_DEPTH_TEST);
    GLint attrib0On = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attrib0On);

    if (prevVao) glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, sceneTex);
    if (!attrib0On) glEnableVertexAttribArray(0);

    static const GLfloat kFullscreenTri[] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kFullscreenTri);
    for (int p = 0; p < 2; ++p) {
        glUseProgram(m_prog[p]);
        glBindFramebuffer(GL_FRAMEBUFFER, m_planeFbo[p]);
        glViewport(0, 0, p ? m_width / 2 : m_width, p ? m_height / 2 : m_height);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    if (!attrib0On) glDisableVertexAttribArray(0);
    glUseProgram(static_cast<GLuint>(prevProg));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prevArrayBuf));
    if (prevVao) glBindVertexArray(static_cast<GLuint>(prevVao));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex0));
    glActiveTexture(static_cast<GLenum>(prevActiveTex));
    if (blendOn)   glEnable(GL_BLEND);
    if (scissorOn) glEnable(GL_SCISSOR_TEST);
    if (depthOn)   glEnable(GL_DEPTH_TEST);

    // We drove GL directly above, cocos still believes its own cached program,
    // texture, blend and attrib bindings are current. Drop that cache so the
    // next onscreen draw re-establishes them instead of rendering with stale
    // state (otherwise the live scene desaturates mid-render)
    ccGLInvalidateStateCache();

    if (m_sharpProg)
        runFullscreenPass(m_sharpProg, m_planeTex[0], m_sharpYFbo, m_width, m_height);
    if (m_sharpUVProg)
        runFullscreenPass(m_sharpUVProg, m_planeTex[1], m_sharpUVFbo, m_width / 2, m_height / 2);
#endif
}

void Nv12Colorspace::readPixels(unsigned width, unsigned height, uint8_t* dst) {
#ifdef GEODE_IS_WINDOWS
    glBindFramebuffer(GL_FRAMEBUFFER, m_sharpProg ? m_sharpYFbo : m_planeFbo[0]);
    glReadPixels(0, 0, width, height, GL_RED, GL_UNSIGNED_BYTE, dst);
    glBindFramebuffer(GL_FRAMEBUFFER, m_sharpUVProg ? m_sharpUVFbo : m_planeFbo[1]);
    size_t uvOffset = static_cast<size_t>(width) * height;
    glReadPixels(0, 0, width / 2, height / 2, GL_RG, GL_UNSIGNED_BYTE,
        dst ? static_cast<void*>(dst + uvOffset) : reinterpret_cast<void*>(uvOffset));
#endif
}

size_t Nv12Colorspace::bytesPerFrame(unsigned width, unsigned height) const {
    return static_cast<size_t>(width) * height * 3 / 2;
}

bool Rgb24Colorspace::init(unsigned width, unsigned height, unsigned sceneW, unsigned sceneH,
                            GLuint fallbackReadFbo, float sharpenStrength) {
    m_width = width;
    m_height = height;
    m_sharpenStrength = sharpenStrength;
    m_fallbackFbo = fallbackReadFbo;
#ifdef GEODE_IS_WINDOWS
    (void)sceneW; (void)sceneH;
    if (!createRgbTarget(width, height, m_dsFbo, m_dsTex)) {
        log::warn("RGB capture target FBO incomplete; falling back to unflipped direct readback");
        return false;
    }
    if (sharpenStrength > 0.f) {
        m_sharpProg = linkSharpenProgram(kRgbSharpenFragSrc, width, height, sharpenStrength);
        if (m_sharpProg && !createRgbTarget(width, height, m_sharpFbo, m_sharpTex)) {
            glDeleteProgram(m_sharpProg);
            m_sharpProg = 0;
        }
    }
    return true;
#else
    return false;
#endif
}

void Rgb24Colorspace::destroy() {
    if (m_dsFbo) { glDeleteFramebuffers(1, &m_dsFbo); m_dsFbo = 0; }
    if (m_dsTex) { glDeleteTextures(1, &m_dsTex);     m_dsTex = 0; }
    if (m_sharpProg) { glDeleteProgram(m_sharpProg); m_sharpProg = 0; }
    if (m_sharpFbo)  { glDeleteFramebuffers(1, &m_sharpFbo); m_sharpFbo = 0; }
    if (m_sharpTex)  { glDeleteTextures(1, &m_sharpTex);     m_sharpTex = 0; }
}

void Rgb24Colorspace::convert(GLuint, GLuint sceneFbo, unsigned sceneW, unsigned sceneH) {
#ifdef GEODE_IS_WINDOWS
    if (!m_dsFbo) return;
    // GPU downscale (if SS is active) + vertical flip in one blit: reversing the
    // destination Y range cancels out glReadPixels' bottom-up delivery, so the CPU
    // no longer needs to flip rows after readback (see RenderTexture::capture()).
    glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_dsFbo);
    glBlitFramebuffer(0, 0, static_cast<GLint>(sceneW), static_cast<GLint>(sceneH),
                      0, static_cast<GLint>(m_height), static_cast<GLint>(m_width), 0,
                      GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo);

    if (m_sharpProg)
        runFullscreenPass(m_sharpProg, m_dsTex, m_sharpFbo, m_width, m_height);
#endif
}

void Rgb24Colorspace::readPixels(unsigned width, unsigned height, uint8_t* dst) {
#ifdef GEODE_IS_WINDOWS
    GLuint src = m_sharpProg ? m_sharpFbo : (m_dsFbo ? m_dsFbo : m_fallbackFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, src);
    glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, dst);
#endif
}

size_t Rgb24Colorspace::bytesPerFrame(unsigned width, unsigned height) const {
    return static_cast<size_t>(width) * height * 3;
}
