#pragma once

#include <Geode/Geode.hpp>

class ICaptureColorspace {
public:
    virtual ~ICaptureColorspace() = default;
    virtual bool init(unsigned width, unsigned height, unsigned sceneW, unsigned sceneH,
                       GLuint fallbackReadFbo, float sharpenStrength) = 0;
    virtual void destroy() = 0;

    virtual void convert(GLuint sceneTex, GLuint sceneFbo, unsigned sceneW, unsigned sceneH) = 0;
    virtual void readPixels(unsigned width, unsigned height, uint8_t* dst) = 0;

    virtual size_t bytesPerFrame(unsigned width, unsigned height) const = 0;
    virtual bool isPlanar() const = 0;    // true = NV12
    virtual bool handlesFlip() const = 0; // true = convert()/readPixels() already deliver top-down rows
};

class Nv12Colorspace : public ICaptureColorspace {
public:
    bool init(unsigned width, unsigned height, unsigned sceneW, unsigned sceneH,
               GLuint fallbackReadFbo, float sharpenStrength) override;
    void destroy() override;
    void convert(GLuint sceneTex, GLuint sceneFbo, unsigned sceneW, unsigned sceneH) override;
    void readPixels(unsigned width, unsigned height, uint8_t* dst) override;
    size_t bytesPerFrame(unsigned width, unsigned height) const override;
    bool isPlanar() const override { return true; }
    bool handlesFlip() const override { return true; } // shader folds the flip into UVs

private:
    unsigned m_width = 0, m_height = 0;
    float m_sharpenStrength = 0.f;
    // NV12 pass: [0] = Y plane (R8, w×h), [1] = UV plane (RG8, w/2×h/2)
    GLuint m_prog[2]     = {};
    GLuint m_planeFbo[2] = {};
    GLuint m_planeTex[2] = {};
    // optional CAS sharpen passes, applied after each plane is produced (which sharpens Y+U+V, not luma-only)
    GLuint m_sharpProg   = 0; // luma (Y)
    GLuint m_sharpYFbo   = 0;
    GLuint m_sharpYTex   = 0;
    GLuint m_sharpUVProg = 0; // chroma (UV)
    GLuint m_sharpUVFbo  = 0;
    GLuint m_sharpUVTex  = 0;
};

class Rgb24Colorspace : public ICaptureColorspace {
public:
    bool init(unsigned width, unsigned height, unsigned sceneW, unsigned sceneH,
               GLuint fallbackReadFbo, float sharpenStrength) override;
    void destroy() override;
    void convert(GLuint sceneTex, GLuint sceneFbo, unsigned sceneW, unsigned sceneH) override;
    void readPixels(unsigned width, unsigned height, uint8_t* dst) override;
    size_t bytesPerFrame(unsigned width, unsigned height) const override;
    bool isPlanar() const override { return false; }
    // false only if the GPU flip/downscale target failed to allocate (FBO incomplete);
    // the caller should clamp scene size back down to width/height in that case.
    bool handlesFlip() const override { return m_dsFbo != 0; }

private:
    unsigned m_width = 0, m_height = 0;
    float m_sharpenStrength = 0.f;
    GLuint m_fallbackFbo = 0;
    GLuint m_dsFbo = 0;
    GLuint m_dsTex = 0;
    GLuint m_sharpProg = 0;
    GLuint m_sharpFbo  = 0;
    GLuint m_sharpTex  = 0;
};
