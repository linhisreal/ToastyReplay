#include "contrast_preview.hpp"

using namespace geode::prelude;
using namespace cocos2d;

namespace {

// reuses cocos2d's stock position/texture/color vertex shader unchanged (see
// cocos/shaders/ccShader_PositionTextureColor_vert.h) - only the fragment shader
// differs, so the grade is a straightforward color transform.
const char* kPreviewVertSrc = R"(
attribute vec4 a_position;
attribute vec2 a_texCoord;
attribute vec4 a_color;

#ifdef GL_ES
varying lowp vec4 v_fragmentColor;
varying mediump vec2 v_texCoord;
#else
varying vec4 v_fragmentColor;
varying vec2 v_texCoord;
#endif

void main() {
    gl_Position = CC_MVPMatrix * a_position;
    v_fragmentColor = a_color;
    v_texCoord = a_texCoord;
}
)";

// matches RenderConfig::resolve()'s gradeFilter math exactly for contrast/saturation
// (FFmpeg's eq filter), and approximates colorbalance's midtone-weighted rm/bm shift
// for temperature (u_temperature is pre-scaled by 0.3 on the CPU side, same as resolve()).
// Always outputs alpha=1: this sprite is meant to fully replace whatever cocos2d drew
// underneath it that frame, not blend with it.
const char* kPreviewFragSrc = R"(
#ifdef GL_ES
precision lowp float;
#endif

varying vec4 v_fragmentColor;
varying vec2 v_texCoord;
uniform sampler2D CC_Texture0;
uniform float u_contrast;
uniform float u_saturation;
uniform float u_temperature;

void main() {
    vec4 c = texture2D(CC_Texture0, v_texCoord);
    vec3 rgb = c.rgb;

    rgb = (rgb - 0.5) * u_contrast + 0.5;

    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    rgb = mix(vec3(luma), rgb, u_saturation);

    float w = 1.0 - abs(luma * 2.0 - 1.0);
    rgb.r += u_temperature * w * 0.5;
    rgb.b -= u_temperature * w * 0.5;

    gl_FragColor = v_fragmentColor * vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

} // namespace

// Drives its own per-frame recapture via CCNode's scheduleUpdate(); everything else
// (drawing the result on screen) is handled by CCRenderTexture's own visit()/draw(),
// same as any other scene child, once it's added to the running scene.
class ContrastPreviewTexture : public CCRenderTexture {
public:
    static ContrastPreviewTexture* create(int w, int h) {
        auto* tex = new ContrastPreviewTexture();
        if (tex && tex->initWithWidthAndHeight(w, h, kCCTexture2DPixelFormat_RGBA8888)) {
            tex->autorelease();
            tex->setupShader();
            return tex;
        }
        delete tex;
        return nullptr;
    }

    void setupShader() {
        auto* prog = new CCGLProgram();
        prog->initWithVertexShaderByteArray(kPreviewVertSrc, kPreviewFragSrc);
        prog->addAttribute(kCCAttributeNamePosition, kCCVertexAttrib_Position);
        prog->addAttribute(kCCAttributeNameColor, kCCVertexAttrib_Color);
        prog->addAttribute(kCCAttributeNameTexCoord, kCCVertexAttrib_TexCoords);
        prog->link();
        prog->updateUniforms();
        m_contrastLoc    = prog->getUniformLocationForName("u_contrast");
        m_saturationLoc  = prog->getUniformLocationForName("u_saturation");
        m_temperatureLoc = prog->getUniformLocationForName("u_temperature");
        getSprite()->setShaderProgram(prog);
        prog->release();
        // fully replace whatever's beneath instead of alpha-blending with it - the
        // redundant normal draw pass under this overlay must not bleed through
        getSprite()->setBlendFunc({GL_ONE, GL_ZERO});
        setParams(1.f, 1.f, 0.f);
    }

    void setParams(float contrast, float saturation, float temperature) {
        auto* prog = getSprite()->getShaderProgram();
        if (!prog) return;
        prog->use();
        if (m_contrastLoc >= 0)    prog->setUniformLocationWith1f(m_contrastLoc, contrast);
        if (m_saturationLoc >= 0)  prog->setUniformLocationWith1f(m_saturationLoc, saturation);
        if (m_temperatureLoc >= 0) prog->setUniformLocationWith1f(m_temperatureLoc, temperature * 0.3f);
    }

    void update(float) override {
        setVisible(false);
        beginWithClear(0.f, 0.f, 0.f, 1.f);
        if (auto* scene = CCDirector::sharedDirector()->getRunningScene())
            scene->visit();
        end();
        setVisible(true);
    }

private:
    GLint m_contrastLoc    = -1;
    GLint m_saturationLoc  = -1;
    GLint m_temperatureLoc = -1;
};

ContrastPreview* ContrastPreview::get() {
    static ContrastPreview* instance = new ContrastPreview();
    return instance;
}

void ContrastPreview::enable(float contrast, float saturation, float temperature) {
    CCSize winSize = CCDirector::sharedDirector()->getWinSize();

    if (!m_texture) {
        auto* tex = ContrastPreviewTexture::create(static_cast<int>(winSize.width), static_cast<int>(winSize.height));
        if (!tex) return;
        // kept alive for the mod's lifetime; enable()/disable() just show/hide it
        // rather than recreate it each time (avoids recompiling the shader and
        // re-touching the scene graph every single preview session)
        tex->retain();
        m_texture = tex;
    }

    // a level change since the last session may have detached us from the old scene
    if (!m_texture->getParent()) {
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene) return;
        m_texture->setPosition(winSize.width / 2.f, winSize.height / 2.f);
        scene->addChild(m_texture, 10000);
    }

    static_cast<ContrastPreviewTexture*>(m_texture)->setParams(contrast, saturation, temperature);
    m_texture->setVisible(true);
    m_texture->scheduleUpdate();
    m_active = true;
}

void ContrastPreview::disable() {
    m_active = false;
    if (!m_texture) return;
    m_texture->unscheduleUpdate();
    m_texture->setVisible(false);
}

void ContrastPreview::setParams(float contrast, float saturation, float temperature) {
    if (!m_texture) return;
    static_cast<ContrastPreviewTexture*>(m_texture)->setParams(contrast, saturation, temperature);
}
