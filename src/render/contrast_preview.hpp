#pragma once

#include <Geode/Geode.hpp>

class ContrastPreview {
public:
    static ContrastPreview* get();

    void enable(float contrast, float saturation, float temperature);
    void disable();
    void setParams(float contrast, float saturation, float temperature);
    bool isActive() const { return m_active; }

private:
    cocos2d::CCRenderTexture* m_texture = nullptr;
    bool m_active = false;
};
